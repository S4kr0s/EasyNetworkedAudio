// What both apps must agree on, checked against text written by the Swift side.
#include "../../../../packages/core/tests/test.h"
#include "../src/settings.h"
#include "../src/timeline.h"
#include <cstring>
#include <thread>
#include <windows.h>
#include <aclapi.h> // needs windows.h before it

using namespace ena;

namespace {
// As JSONEncoder writes it: sorted keys, pretty printed, escaped slashes.
const char *kSwift = R"({
  "answered" : { "0011223344556677:1" : 1766700000.123456 },
  "computer" : "00a1b2c3d4e5f607",
  "mode" : "balanced",
  "peers" : [ { "address" : "192.168.1.20:49382", "computer" : "00000000000000b2", "key" : "BwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyAhIiMkJSY=", "name" : "B\u00fcro \"Mac\" \ud83c\udfa7" } ],
  "port" : 49382,
  "receives" : [ { "on" : true, "output" : "default", "pair" : 0, "peer" : "0011223344556677", "stream" : 3, "volume" : 0.5 } ],
  "resume" : true,
  "sends" : [ { "id" : 0, "left" : 0, "mute" : false, "on" : true, "right" : 1, "source" : "app:com.apple\/Music", "targets" : [ "0011223344556677" ] } ],
  "visible" : false
})";
} // namespace

TEST(settings_from_macos_are_read_completely) {
    const auto j = Json::parse(kSwift); CHECK(j, 0); const Settings s = Settings::read(*j);
    CHECK(s.computer == "00a1b2c3d4e5f607" && s.mode == ENA_BALANCED && !s.visible && s.port == 49382, s.port); CHECK(s.peers.size() == 1 && s.peers[0].key[0] == 7 && s.peers[0].key[31] == 38, s.peers.size());
    CHECK(s.peers[0].name == "B\xC3\xBCro \"Mac\" \xF0\x9F\x8E\xA7", 0); CHECK(s.receives[0].stream == 3 && s.receives[0].volume == 0.5, s.receives[0].volume); CHECK(s.sends[0].source == "app:com.apple/Music" && s.sends[0].targets.size() == 1, 0);
    CHECK(s.answered.at("0011223344556677:1") == 1766700000.123456, 0); const auto again = Json::parse(s.json().dump()); CHECK(again && Settings::read(*again) == s, 0); return {};
}
TEST(settings_keep_every_field_the_swift_side_requires) {
    Settings s; Peer p; p.name = "x"; s.peers = {p}; s.sends = {SendRoute{}}; s.receives = {ReceiveRoute{}}; const Json j = s.json();
    for (const char *k : {"key", "computer", "name", "address"}) CHECK(bool(j["peers"].items[0].second[k]), 0);
    for (const char *k : {"id", "source", "left", "right", "mute", "targets", "on"}) CHECK(bool(j["sends"].items[0].second[k]), 0);
    for (const char *k : {"peer", "stream", "output", "pair", "volume", "on"}) CHECK(bool(j["receives"].items[0].second[k]), 0);
    CHECK(j["peers"].items[0].second["key"].str().size() == 44, 0); CHECK(s.computer.size() == 16, s.computer.size()); return {};
}
TEST(paused_is_optional_and_kept) {
    CHECK(!Settings::read(*Json::parse("{}")).paused, 0); Settings s; s.paused = true; CHECK(Settings::read(*Json::parse(s.json().dump())).paused, 0); return {};
}
TEST(heard_times_are_smooth_and_jump_only_when_the_device_skips) {
    // A cable that reports in 10 ms steps, with a clock 200 ppm slow, and that skips 20 ms after three seconds.
    HeardClock c; constexpr double ms = 1e6; double before = 0, biggest = 0, jump = 0;
    for (int i = 1; i < 2400; ++i) {
        const double t = i * 2.5 * ms + 1e12, skipped = i > 1200 ? 20 * ms : 0, played = (i * 2.5 * ms - skipped) * 0.9998, reported = std::floor(played / (10 * ms)) * 10 * ms;
        c.report(int64_t(t), int64_t(t - reported)); const double truth = t - played, error = double(c.of(0, 48000)) - truth, step = double(c.of(0, 48000)) - before; before = double(c.of(0, 48000));
        if (i > 60 && i < 1200) { CHECK(std::fabs(error) < 2.6 * ms, error / ms); biggest = std::max(biggest, std::fabs(step)); } if (i > 1200) jump = std::max(jump, step); if (i > 1240) CHECK(std::fabs(error) < 2.6 * ms, error / ms);
    }
    CHECK(biggest < 0.06 * ms, biggest / ms); CHECK(jump > 17 * ms && jump < 23 * ms, jump / ms); return {};
}
TEST(blocks_are_handed_over_just_in_time) {
    constexpr int64_t ms = 1'000'000, block = 10 * ms; Handover h(block, 1'500'000); int64_t t = 1000 * ms, at = 0;
    for (int i = 0; i < 100; ++i, t += block) { at = h.asked(t + (i % 7 == 3 ? 400'000 : 0)); CHECK(std::llabs(at - (t + block - h.spare())) < 20'000 || i < 1, double(at - t) / ms); h.wrote(at + 200'000); }
    CHECK(h.spare() == 1'500'000 && !h.cushion(), double(h.spare()) / ms);
    h.asked(t); h.wrote(h.asked(t) + 3 * ms); h.missed(t + block); t += block; CHECK(h.spare() == 3'800'000, double(h.spare()) / ms); // woken 3 ms late: keep more in hand
    for (int i = 0; i < 13000; ++i, t += block) h.wrote(h.asked(t));
    CHECK(h.spare() == 1'500'000, double(h.spare()) / ms); // and forget it after two minutes
    for (int i = 0; i < 40; ++i) { t += block; h.missed(t); }
    CHECK(h.spare() == 2 * block && h.cushion() == block, double(h.spare()) / ms); at = h.asked(t); CHECK(at == t, double(at - t) / ms); return {};
}
TEST(an_uneven_device_gets_more_in_hand_but_one_hiccup_does_not_count) {
    constexpr int64_t ms = 1'000'000, block = 10 * ms; const auto play = [&](Handover &h, int blocks, int every, int64_t t) { for (int i = 0; i < blocks; ++i, t += block) { h.wrote(h.asked(t) + (i % 3 ? 0 : 1 * ms)); if (i % every == 0) h.missed(t); } return t; };
    Handover h(block, 2'500'000); const int64_t t = play(h, 10, 1, 1000 * ms); CHECK(h.spare() == 2'500'000, double(h.spare()) / ms); // ten in a row, then never again
    play(h, 1000, 10, t + 10'000 * ms); CHECK(h.spare() == 2 * block, double(h.spare()) / ms); return {}; // ten every second
}
TEST(marks_of_a_driver_are_no_sound) {
    std::vector<float> x(2 * 4800); for (size_t i = 0; i < 4800; ++i) x[2 * i] = x[2 * i + 1] = float(std::sin(double(i) * 0.05)); CHECK(!loneSpikes(x.data(), 4800, 2), 0); // loud, but music
    for (size_t i = 703; i < 4800; i += 1440) x[2 * i] = x[2 * i] > 0 ? -1.f : 1.f; const int n = loneSpikes(x.data(), 4800, 2); CHECK(n == 3, n); return {};
}
TEST(a_block_that_came_too_late_is_noticed) {
    HeardClock c; constexpr int64_t block = 2'900'000; int found = 0;
    for (int i = 1; i < 1000; ++i) found += c.report(int64_t(1e12) + i * block, int64_t(1e12) + (i % 5) * 60'000 + (i > 500 ? block : 0), block);
    CHECK(found == 1, found); return {};
}
TEST(damaged_text_is_refused_or_read_as_defaults) {
    for (const char *t : {"", "{", "[1,", "{\"a\":}", "\"\\u12", "{} x", "nul", "{\"a\" 1}"}) CHECK(!Json::parse(t), 0);
    CHECK(!Json::parse(std::string(100000, '[')), 0); const Settings s = Settings::read(*Json::parse(R"({"port":"x","peers":[{"key":"AAAA"}],"sends":[{"id":99}],"mode":7,"computer":"zz"})"));
    CHECK(s.port == ENA_PORT && s.peers.empty() && s.sends.empty() && s.mode == ENA_BALANCED && unhex(s.computer), s.port); return {};
}
TEST(numbers_and_letters_from_outside_are_real_ones) {
    for (const char *t : {"nan", "inf", "-inf", "[1,nan]", "1e999", "+1"}) CHECK(!Json::parse(t), 0); CHECK(Json::parse("-1.5e3")->num() == -1500, 0);
    const char *u = "\xEF\xBF\xBD"; auto read = [](const std::string &t) { return Json::parse("\"" + t + "\"")->str(); };
    CHECK(read("a\xFF\xFE") == std::string("a") + u + u, 0); CHECK(read("\xC3") == u && read("\xC0\xAF") == std::string(u) + u && read("\xED\xA0\x80") == std::string(u) + u + u, 0); CHECK(read("\\ud83c\\u0041") == std::string(u) + "A" && read("\\ud83c\\ud83c\\udfa7") == std::string(u) + "\xF0\x9F\x8E\xA7", 0); CHECK(read("\xC3\xBC\xE2\x82\xAC\xF0\x9F\x8E\xA7") == "\xC3\xBC\xE2\x82\xAC\xF0\x9F\x8E\xA7", 0); return {};
}
TEST(a_settings_file_that_is_in_use_is_not_taken_for_a_missing_one) {
    const std::string profile = "test-" + hex(randomID()); const std::wstring folder = Settings::directory(profile), path = folder + L"\\settings.json"; CHECK(!Settings::load(profile), 0); Settings s; s.save(profile);
    HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); bool refused = false; try { Settings::load(profile); } catch (const Issue &) { refused = true; }
    std::thread later([&] { Sleep(400); CloseHandle(held); }); bool same = false; try { const auto again = Settings::load(profile); same = again && *again == s; } catch (const Issue &) {} later.join();
    DeleteFileW(path.c_str()); RemoveDirectoryW(folder.c_str()); CHECK(refused, 0); CHECK(same, 0); return {};
}
// "D:P..." with one entry: nothing is inherited and nobody else is named.
bool onlyMine(const std::wstring &path) {
    PSECURITY_DESCRIPTOR d = nullptr; ACL *list = nullptr; if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &d)) return false;
    SECURITY_DESCRIPTOR_CONTROL how = 0; DWORD version = 0; GetSecurityDescriptorControl(d, &how, &version); const bool mine = list && list->AceCount == 1 && (how & SE_DACL_PROTECTED); LocalFree(d); return mine;
}
TEST(nobody_else_can_read_the_keys) {
    const std::string profile = "test-" + hex(randomID()); const std::wstring folder = Settings::directory(profile), path = folder + L"\\settings.json", damaged = path + L".damaged";
    CreateDirectoryW(folder.c_str(), nullptr); Settings s; s.save(profile); const bool closed = onlyMine(folder), file = onlyMine(path); // the folder was there before, open to more
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr); DWORD n = 0; WriteFile(f, "?", 1, &n, nullptr); CloseHandle(f); const bool gone = !Settings::load(profile), copy = onlyMine(damaged);
    DeleteFileW(path.c_str()); DeleteFileW(damaged.c_str()); RemoveDirectoryW(folder.c_str()); CHECK(closed, 0); CHECK(file, 0); CHECK(gone, 0); CHECK(copy, 0); return {};
}
TEST(peer_state_survives_the_trip) {
    PeerState s; s.name = "PC"; s.os = "windows"; s.kind = "laptop"; s.app = "2.0.0"; s.streams = {{0, "System audio", "system", {"app", "Discord", "Headphones"}}, {1, "Mic", "input"}}; s.outputs = {{"{0.0.0.00000000}.{ab}", "Speakers (A\\B)", "speaker"}}; s.playing = {{1, "default", 4.5}}; s.muted = {2}; s.asks = {{1, "x", 1766700000.25}};
    const auto j = Json::parse(s.json().dump()); CHECK(j && PeerState::read(*j) == s, 0); CHECK(s.json().dump().find("slow") == s.json().dump().rfind("slow"), 0); return {}; // only the slow one says so
}
TEST(each_wish_counts_once_and_only_for_its_stream) {
    Settings s; CHECK(s.answer("a", {0, "x", 10}), 0); CHECK(!s.answer("a", {0, "x", 10}), 0); // the same text comes again with every other change
    CHECK(s.answer("a", {1, "x", 11}) && !s.answer("a", {0, "x", 10}) && s.answer("b", {0, "x", 5}) && s.answer("a", {0, "y", 12}), 0); CHECK(!s.answer("a", {2, "x", 0}) && !s.answer("a", {2, "x", unixTime() + 100000}) && !s.answered.count("a:2"), 0);
    Peer p; p.key[0] = 1; Settings old, app; app.peers = {p}; old.answer(p.id(), {0, "x", 7}); old.answer("gone", {0, "x", 7}); app.keepAnswers(old); CHECK(!app.answer(p.id(), {0, "x", 7}) && app.answered.size() == 1, app.answered.size()); return {};
}
TEST(what_a_peer_says_is_cleaned) {
    PeerState s; s.name = "a\nb\xC2\x85" + std::string(60, 'x') + "\xC3\xBC"; s.streams = {{0, "A\tB", "app"}, {0, "again", "app"}, {-1, "", ""}, {ENA_MAX_STREAMS, "", ""}}; s.playing = {{1, "default", 1e9}, {2, "default", -5}}; s.muted = {3, 3, 99}; s.asks = {{1, "x", 1}, {1, "y", 2}};
    for (int i = 0; i < 40; ++i) s.outputs.push_back({std::to_string(i), "o", "speaker"});
    const auto c = s.cleaned(); CHECK(c.name == "ab" + std::string(60, 'x'), c.name.size()); CHECK(c.streams.size() == 1 && c.streams[0].name == "AB" && c.outputs.size() == 32, c.streams.size());
    CHECK(c.playing[0].ms == 10000 && c.playing[1].ms == 0 && c.muted == std::vector{3} && c.asks.size() == 1 && c.asks[0].output == "x", 0);
    PeerState l; l.streams = {{0, "A", "a\np" + std::string(100, 'p')}}; const std::string endless(300, 'x'); l.outputs = {{endless, "o", "s"}, {"real", "o", "s\n"}}; l.playing = {{1, endless, 1}}; l.asks = {{1, endless, 1}}; const auto d = l.cleaned();
    CHECK(d.streams[0].kind.size() == 63 && d.outputs.size() == 1 && d.outputs[0].kind == "s" && d.playing.empty() && d.asks.empty(), d.outputs.size()); return {};
}
TEST(pairing_again_moves_the_routes) {
    Settings s; Peer a; a.computer = "00000000000000b2"; a.key[0] = 1; s.add(a); SendRoute r; r.targets = {a.id()}; s.sends = {r}; ReceiveRoute v; v.peer = a.id(); s.receives = {v};
    Peer b = a; b.key[0] = 2; s.add(b); CHECK(s.peers.size() == 1 && s.sends[0].targets[0] == b.id() && s.receives[0].peer == b.id(), s.peers.size()); return {};
}
TEST(long_names_are_cut_between_letters) {
    Peer p; for (int i = 0; i < 40; ++i) p.name += "\xC3\xBC"; const ena_peer n = p.native(); CHECK(std::strlen(n.name) == 62, std::strlen(n.name)); return {};
}
TEST(a_capture_stays_continuous_over_silence_and_holes) {
    Timeline t(48000); constexpr int64_t ms = 1'000'000, start = 1000 * ms; int64_t frames = 0; auto packet = [&](int64_t at) { const int m = t.before(at, 480); frames += m + 480; return m; };
    for (int i = 0; i < 10; ++i) CHECK(packet(start + i * 10 * ms + (i % 3 - 1) * ms) == 0, i); // jitter alone adds nothing
    const int hole = packet(start + 120 * ms); CHECK(hole > 900 && hole < 1010, hole);
    for (int64_t now = start + 130 * ms; now < start + 1130 * ms; now += 10 * ms) frames += t.idle(now, 25 * ms);
    packet(start + 1130 * ms); const double wrote = double(frames) / 48, real = 1140; CHECK(std::fabs(wrote - real) < 3, wrote); // frame numbers still match the clock
    CHECK(t.before(start + 2000 * ms, 480) == -1, 0); CHECK(t.before(start, 480) == -1, 0); return {};
}
