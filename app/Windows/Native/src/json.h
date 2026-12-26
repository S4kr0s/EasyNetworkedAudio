// Just enough JSON for settings.json and the state that computers tell each other. Unknown and wrong values read as defaults.
#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ena {

class Json {
  public:
    enum Type { Null, Bool, Number, Text, List, Object } type = Null;
    Json() = default;
    Json(bool v) : type(Bool), number(v) {}
    Json(int v) : type(Number), number(v) {}
    Json(double v) : type(Number), number(v) {}
    Json(std::string v) : type(Text), text(std::move(v)) {}
    Json(const char *v) : type(Text), text(v) {}
    static Json list() { Json j; j.type = List; return j; }
    static Json object() { Json j; j.type = Object; return j; }

    std::vector<std::pair<std::string, Json>> items; // the names stay empty in a list
    Json &set(std::string name, Json value) { items.emplace_back(std::move(name), std::move(value)); return *this; }
    Json &add(Json value) { return set({}, std::move(value)); }
    const Json &operator[](std::string_view name) const { static const Json none; if (type == Object) for (auto &[n, v] : items) if (n == name) return v; return none; }
    explicit operator bool() const { return type != Null; }

    std::string str(std::string other = {}) const { return type == Text ? text : other; }
    double num(double other = 0) const { return type == Number ? number : other; }
    int whole(int other = 0) const { return type == Number && std::fabs(number) < 2e9 ? int(number) : other; }
    bool yes(bool other = false) const { return type == Bool ? number != 0 : other; }

    std::string dump() const { std::string out; write(out); return out; }
    static std::optional<Json> parse(std::string_view text) { Parser p{text}; Json j; if (!p.value(j, 0)) return {}; p.space(); if (p.at != text.size()) return {}; return j; }

  private:
    double number = 0;
    std::string text;

    static void quote(std::string &out, const std::string &s) {
        out += '"';
        for (char c : s) {
            if (c == '"' || c == '\\') { out += '\\'; out += c; }
            else if (uint8_t(c) < 32) { constexpr char digits[] = "0123456789abcdef"; out += "\\u00"; out += digits[c >> 4]; out += digits[c & 15]; }
            else out += c;
        }
        out += '"';
    }
    void write(std::string &out) const {
        switch (type) {
        case Null: out += "null"; break;
        case Bool: out += number != 0 ? "true" : "false"; break;
        case Number: {
            if (!std::isfinite(number)) { out += '0'; break; }
            char b[40]; const bool integer = std::fabs(number) < 9e15 && number == std::floor(number);
            const auto r = integer ? std::to_chars(b, b + sizeof b, int64_t(number)) : std::to_chars(b, b + sizeof b, number);
            out.append(b, r.ptr); break;
        }
        case Text: quote(out, text); break;
        case List: case Object: {
            out += type == List ? '[' : '{'; bool first = true;
            for (auto &[name, value] : items) { if (!first) out += ','; first = false; if (type == Object) { quote(out, name); out += ':'; } value.write(out); }
            out += type == List ? ']' : '}'; break;
        }
        }
    }

    struct Parser {
        std::string_view s; size_t at = 0;
        void space() { while (at < s.size() && (s[at] == ' ' || s[at] == '\n' || s[at] == '\r' || s[at] == '\t')) ++at; }
        bool take(char c) { space(); if (at < s.size() && s[at] == c) { ++at; return true; } return false; }
        bool word(std::string_view w) { if (s.substr(at, w.size()) != w) return false; at += w.size(); return true; }
        bool hex4(uint32_t &v) { if (at + 4 > s.size()) return false; const auto r = std::from_chars(s.data() + at, s.data() + at + 4, v, 16); at += 4; return r.ptr == s.data() + at; }
        static void utf8(std::string &out, uint32_t c) {
            if (c < 0x80) out += char(c);
            else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
            else if (c < 0x10000) { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
            else { out += char(0xF0 | c >> 18); out += char(0x80 | (c >> 12 & 63)); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
        }
        // Bytes that are no UTF-8 become a question mark in a diamond, as on macOS. They can only come from another computer.
        static std::string whole(const std::string &in) {
            std::string out; out.reserve(in.size());
            for (size_t i = 0; i < in.size();) {
                const auto c = uint8_t(in[i]); const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0; bool good = n && i + n <= in.size();
                for (size_t k = 1; good && k < n; ++k) good = (uint8_t(in[i + k]) & 0xC0) == 0x80;
                if (good && n > 2) { const auto d = uint8_t(in[i + 1]); good = !(c == 0xE0 && d < 0xA0) && !(c == 0xED && d >= 0xA0) && !(c == 0xF0 && d < 0x90) && !(c == 0xF4 && d >= 0x90); }
                if (good) out.append(in, i, n); else out += "\xEF\xBF\xBD"; i += good ? n : 1;
            }
            return out;
        }
        bool string(std::string &out) {
            if (!take('"')) return false;
            while (at < s.size()) {
                const char c = s[at++]; if (c == '"') { out = whole(out); return true; } if (c != '\\') { out += c; continue; }
                if (at >= s.size()) return false;
                switch (const char e = s[at++]) {
                case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break; case 'b': out += '\b'; break; case 'f': out += '\f'; break;
                case 'u': {
                    uint32_t v = 0, low = 0; if (!hex4(v)) return false;
                    if (const size_t next = at; v >= 0xD800 && v < 0xDC00 && word("\\u")) { if (!hex4(low)) return false; if (low >= 0xDC00 && low < 0xE000) v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00); else { v = 0xFFFD; at = next; } } // half a letter: what follows counts for itself
                    else if (v >= 0xD800 && v < 0xE000) v = 0xFFFD;
                    utf8(out, v); break;
                }
                default: out += e;
                }
            }
            return false;
        }
        bool value(Json &out, int depth) {
            if (depth > 32) return false; // a peer's text must not exhaust the stack
            space(); if (at >= s.size()) return false;
            const char c = s[at];
            if (c == '"') { out.type = Text; return string(out.text); }
            if (c == '{' || c == '[') {
                ++at; out.type = c == '{' ? Object : List; const char end = c == '{' ? '}' : ']'; if (take(end)) return true;
                do { std::string name; Json v; if (out.type == Object && !(string(name) && take(':'))) return false; if (!value(v, depth + 1)) return false; out.set(std::move(name), std::move(v)); } while (take(','));
                return take(end);
            }
            if (word("true")) { out = Json(true); return true; } if (word("false")) { out = Json(false); return true; } if (word("null")) return true;
            if (c != '-' && (c < '0' || c > '9')) return false; // from_chars also knows "nan" and "inf"
            const auto r = std::from_chars(s.data() + at, s.data() + s.size(), out.number); if (r.ec != std::errc() || !std::isfinite(out.number)) return false;
            out.type = Number; at = size_t(r.ptr - s.data()); return true;
        }
    };
};

} // namespace ena
