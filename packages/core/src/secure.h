// Keys and sealed packets. All primitives come from Monocypher (X25519, BLAKE2b, XChaCha20-Poly1305).
#pragma once
#include "../vendor/monocypher/monocypher.h"
#include "platform.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <initializer_list>

namespace ena {

using Key = std::array<uint8_t, 32>;
struct Bytes { const void *data; size_t size; };

inline void hash(uint8_t *out, size_t size, std::initializer_list<Bytes> parts) {
    crypto_blake2b_ctx c; crypto_blake2b_init(&c, size);
    for (auto &p : parts) crypto_blake2b_update(&c, static_cast<const uint8_t *>(p.data), p.size);
    crypto_blake2b_final(&c, out);
}
inline Bytes label(const char *text) { return {text, std::strlen(text)}; }

struct KeyPair {
    Key secret, open;
    KeyPair() { randomBytes(secret.data(), 32); crypto_x25519_public_key(open.data(), secret.data()); }
    ~KeyPair() { crypto_wipe(secret.data(), 32); }
    KeyPair(const KeyPair &) = default;
    KeyPair &operator=(const KeyPair &) = default;
    // False for the few public keys that lead to a shared secret everybody knows.
    [[nodiscard]] bool with(const Key &theirs, Key &shared) const { static constexpr uint8_t zero[32] = {}; crypto_x25519(shared.data(), secret.data(), theirs.data()); return crypto_verify32(shared.data(), zero) != 0; }
};

// One direction pair of keys, a send counter, and a window that refuses repeated packets.
class Session {
  public:
    static constexpr size_t kHeader = 14, kTag = 16; // 2 bytes type, 4 bytes receiver's tag, 8 bytes counter
    uint32_t localTag = 0, remoteTag = 0;
    explicit operator bool() const { return localTag != 0; }
    Session() = default; Session(const Session &) = default; Session &operator=(const Session &) = default;
    ~Session() { crypto_wipe(sending.data(), 32); crypto_wipe(receiving.data(), 32); }

    static Session agree(const Key &pair, const KeyPair &mine, const Key &theirs, bool initiator, uint32_t localTag, uint32_t remoteTag) {
        Key shared; uint8_t keys[64]; if (!mine.with(theirs, shared)) return {};
        const Key &first = initiator ? mine.open : theirs, &second = initiator ? theirs : mine.open;
        hash(keys, 64, {label("ena2 session"), {pair.data(), 32}, {shared.data(), 32}, {first.data(), 32}, {second.data(), 32}});
        Session s; s.localTag = localTag; s.remoteTag = remoteTag;
        std::memcpy(s.sending.data(), keys + (initiator ? 0 : 32), 32); std::memcpy(s.receiving.data(), keys + (initiator ? 32 : 0), 32);
        crypto_wipe(keys, 64); crypto_wipe(shared.data(), 32);
        return s;
    }
    // `out` needs size + kHeader + kTag bytes. Returns the packet's length.
    size_t seal(uint8_t *out, const void *plain, size_t size, uint8_t magic, uint8_t type) {
        out[0] = magic; out[1] = type; std::memcpy(out + 2, &remoteTag, 4); const uint64_t n = counter++; std::memcpy(out + 6, &n, 8);
        uint8_t nonce[24] = {}; std::memcpy(nonce, &n, 8);
        crypto_aead_lock(out + kHeader + kTag, out + kHeader, sending.data(), nonce, out, kHeader, static_cast<const uint8_t *>(plain), size);
        return size + kHeader + kTag;
    }
    bool open(uint8_t *plain, const uint8_t *packet, size_t size) {
        if (size <= kHeader + kTag) return false;
        uint64_t n; std::memcpy(&n, packet + 6, 8);
        if (n == UINT64_MAX || n + kWindow <= newest || (n < newest && (seen[(n / 64) % kWords] >> (n % 64) & 1))) return false;
        uint8_t nonce[24] = {}; std::memcpy(nonce, &n, 8);
        if (crypto_aead_unlock(plain, packet + kHeader, receiving.data(), nonce, packet, kHeader, packet + kHeader + kTag, size - kHeader - kTag) != 0) return false;
        if (n >= newest) {
            const uint64_t word = newest ? (newest - 1) / 64 : 0, steps = std::min(n / 64 - word, kWords);
            for (uint64_t i = 1; i <= steps; ++i) seen[(word + i) % kWords] = 0;
            newest = n + 1;
        }
        seen[(n / 64) % kWords] |= 1ull << (n % 64);
        return true;
    }

  private:
    static constexpr uint64_t kWords = 32, kWindow = (kWords - 1) * 64;
    Key sending{}, receiving{};
    uint64_t counter = 0, newest = 0; // newest: one past the highest counter seen
    uint64_t seen[kWords] = {};
};

} // namespace ena
