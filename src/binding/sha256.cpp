// SHA-256 (FIPS 180-4), self-written for duplicate-class identity.
//
// Cold archive-load (2026-12-16 cold-archive2): every archive
// class is hashed on a cache miss (~30 MB of android.jar class
// bytes); the scalar rounds ran ~150 MB/s and were roughly
// two thirds of class-parse time. On x86-64 with the SHA
// extension (runtime CPUID dispatch, scalar fallback) the
// compression uses SHA-NI; digests are identical either way.
// ASTER_SHA256_SCALAR=1 forces the scalar path (the
// cold-archive2 suite asserts byte-identical packages
// between the two).
#include "binding/binding_internal.h"

#include <array>
#include <cstdlib>
#include <cstring>

#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#define ASTER_SHA_NI 1
#endif

namespace aster::binding::detail {
namespace {

uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

const uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
    0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
    0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
    0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

void compressScalar(uint32_t h[8], const uint8_t* src) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = (uint32_t(src[4 * i]) << 24) |
               (uint32_t(src[4 * i + 1]) << 16) |
               (uint32_t(src[4 * i + 2]) << 8) |
               uint32_t(src[4 * i + 3]);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^
                      (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^
                      (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4],
             f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + s1 + ch + kK[i] + w[i];
        uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        hh = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

#ifdef ASTER_SHA_NI
// SHA-NI compression over `blocks` whole 64-byte blocks.
// State registers hold (A,B,E,F) and (C,D,G,H) lane-packed
// as the SHA256RNDS2 instruction expects; the shuffles at
// entry/exit convert to and from the h[0..7] layout.
__attribute__((target("sha,ssse3,sse4.1")))
void compressShaNi(uint32_t h[8], const uint8_t* data,
                   size_t blocks) {
    __m128i state0 = _mm_loadu_si128(
        reinterpret_cast<const __m128i*>(h));
    __m128i state1 = _mm_loadu_si128(
        reinterpret_cast<const __m128i*>(h + 4));
    __m128i tmp = _mm_shuffle_epi32(state0, 0xB1);
    state1 = _mm_shuffle_epi32(state1, 0x1B);
    state0 = _mm_alignr_epi8(tmp, state1, 8);
    state1 = _mm_blend_epi16(state1, tmp, 0xF0);
    const __m128i byteSwap = _mm_set_epi64x(
        0x0c0d0e0f08090a0bLL, 0x0405060700010203LL);
    for (size_t block = 0; block < blocks; ++block) {
        const uint8_t* src = data + block * 64;
        __m128i abefSave = state0;
        __m128i cdghSave = state1;
        __m128i m[4];
        for (int i = 0; i < 4; ++i)
            m[i] = _mm_shuffle_epi8(
                _mm_loadu_si128(reinterpret_cast<const __m128i*>(
                    src + 16 * i)),
                byteSwap);
        for (int g = 0; g < 16; ++g) {
            int i = g & 3;
            if (g >= 4) {
                // Complete W[4g..4g+3]: add the W[t-7]
                // words, then sigma1 via SHA256MSG2.
                __m128i w7 = _mm_alignr_epi8(
                    m[(i + 3) & 3], m[(i + 2) & 3], 4);
                m[i] = _mm_add_epi32(m[i], w7);
                m[i] = _mm_sha256msg2_epu32(m[i], m[(i + 3) & 3]);
            }
            __m128i msg = _mm_add_epi32(
                m[i], _mm_loadu_si128(
                          reinterpret_cast<const __m128i*>(
                              kK + 4 * g)));
            state1 = _mm_sha256rnds2_epu32(state1, state0, msg);
            msg = _mm_shuffle_epi32(msg, 0x0E);
            state0 = _mm_sha256rnds2_epu32(state0, state1, msg);
            // Message-schedule partial for W[16..27]: the
            // just-consumed vector gains sigma0 of the
            // following words (after its rounds, or the
            // partial would overwrite W[4g..4g+3]).
            if (g < 2) {
                m[g] = _mm_sha256msg1_epu32(m[g], m[g + 1]);
            } else if (g >= 4 && g <= 13) {
                // Partial for the vector completed two
                // groups from now; only now are its original
                // words dead (this group's W[t-7] alignr
                // still read them in original form).
                m[(i + 2) & 3] = _mm_sha256msg1_epu32(
                    m[(i + 2) & 3], m[(i + 3) & 3]);
            }
        }
        state0 = _mm_add_epi32(state0, abefSave);
        state1 = _mm_add_epi32(state1, cdghSave);
    }
    tmp = _mm_shuffle_epi32(state0, 0x1B);
    state1 = _mm_shuffle_epi32(state1, 0xB1);
    state0 = _mm_alignr_epi8(state1, tmp, 8);
    state1 = _mm_blend_epi16(tmp, state1, 0xF0);
    // After the exit shuffles state1 holds (A,B,C,D) and
    // state0 holds (E,F,G,H).
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h), state1);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h + 4), state0);
}

bool shaNiAvailable() {
    static const bool available = [] {
        if (const char* e = std::getenv("ASTER_SHA256_SCALAR"))
            if (e[0] == '1') return false;
        __builtin_cpu_init();
        return __builtin_cpu_supports("sha") &&
               __builtin_cpu_supports("ssse3") &&
               __builtin_cpu_supports("sse4.1");
    }();
    return available;
}
#endif

}  // namespace

void sha256Compress(uint32_t h[8], const uint8_t* data,
                    size_t blocks) {
#ifdef ASTER_SHA_NI
    if (blocks > 0 && shaNiAvailable()) {
        compressShaNi(h, data, blocks);
        return;
    }
#endif
    for (size_t block = 0; block < blocks; ++block)
        compressScalar(h, data + block * 64);
}

void sha256RawInto(const uint8_t* data, size_t size,
                   uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    // No whole-message copy (2026-12-15 cache phase 2): full
    // blocks read in place; only the padded tail is materialised.
    uint64_t bitLen = uint64_t(size) * 8;
    uint8_t tail[128];
    size_t tailLen = size % 64;
    if (tailLen) std::memcpy(tail, data + size - tailLen, tailLen);
    tail[tailLen++] = 0x80;
    size_t tailTotal = tailLen <= 56 ? 64 : 128;
    while (tailLen < tailTotal - 8) tail[tailLen++] = 0;
    for (int i = 7; i >= 0; --i)
        tail[tailLen++] = uint8_t(bitLen >> (8 * i));
    sha256Compress(h, data, size / 64);
    for (size_t at = 0; at < tailTotal; at += 64)
        compressScalar(h, tail + at);
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 4; ++j)
            out[size_t(i * 4 + j)] =
                uint8_t((h[i] >> (24 - 8 * j)) & 0xFF);
}

std::string sha256Raw(const uint8_t* data, size_t size) {
    std::string out;
    out.resize(32);
    sha256RawInto(data, size,
                  reinterpret_cast<uint8_t*>(out.data()));
    return out;
}

std::string sha256Hex(const uint8_t* data, size_t size) {
    std::string raw = sha256Raw(data, size);
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.resize(64);
    for (size_t i = 0; i < raw.size(); ++i) {
        unsigned char b = static_cast<unsigned char>(raw[i]);
        out[2 * i] = hex[b >> 4];
        out[2 * i + 1] = hex[b & 0xF];
    }
    return out;
}

}  // namespace aster::binding::detail
