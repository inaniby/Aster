// ZIP reading with a self-written inflate (RFC 1950/1951 raw deflate).
// No zlib: the compiler stays self-contained. Stored and deflate
// entries, data descriptors (sizes come from the central directory),
// and ZIP64 extra fields for entry sizes/offsets are supported.
#include "binding/binding_internal.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace aster::binding::detail {
namespace {

[[noreturn]] void fail(const std::string& origin, const std::string& msg) {
    throw Error("binding: " + origin + ": " + msg);
}

uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}
uint64_t u64(const uint8_t* p) {
    return uint64_t(u32(p)) | (uint64_t(u32(p + 4)) << 32);
}

uint32_t crc32(const uint8_t* data, size_t size) {
    // Slicing-by-8: eight tables, one 8-byte step per iteration.
    // The byte-at-a-time loop over ~30 MB of android.jar entries
    // (twice, before the single-readZip fix) was a visible slice
    // of the cold archive-load stage.
    static const std::array<std::array<uint32_t, 256>, 8> tables = [] {
        std::array<std::array<uint32_t, 256>, 8> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[0][i] = c;
        }
        for (int k = 1; k < 8; ++k)
            for (uint32_t i = 0; i < 256; ++i)
                t[size_t(k)][i] =
                    (t[size_t(k - 1)][i] >> 8) ^
                    t[0][t[size_t(k - 1)][i] & 0xFF];
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        uint32_t lo = crc ^ u32(data + i);
        uint32_t hi = u32(data + i + 4);
        crc = tables[7][lo & 0xFF] ^ tables[6][(lo >> 8) & 0xFF] ^
              tables[5][(lo >> 16) & 0xFF] ^ tables[4][lo >> 24] ^
              tables[3][hi & 0xFF] ^ tables[2][(hi >> 8) & 0xFF] ^
              tables[1][(hi >> 16) & 0xFF] ^ tables[0][hi >> 24];
    }
    for (; i < size; ++i)
        crc = tables[0][(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// --- inflate ---------------------------------------------------------------

// 64-bit LSB-first bit reader. fill() loads every available
// byte; peeked bits past the end of the stream read as zero,
// and consuming more bits than the stream holds is the
// truncation error (a valid stream's last code is whole).
struct BitReader {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;    // byte position
    uint64_t bitbuf = 0;
    int bitcnt = 0;
    const std::string& origin;

    void fill() {
        // Whole-word refill: load 8 bytes at once and take
        // only the bytes that fit above bitcnt.
        if (bitcnt <= 56 && size - pos >= 8) {
            uint64_t v;
            std::memcpy(&v, data + pos, 8);
            int take = (64 - bitcnt) / 8;
            if (take < 8) v &= (uint64_t(1) << (take * 8)) - 1;
            bitbuf |= v << bitcnt;
            pos += size_t(take);
            bitcnt += take * 8;
            return;
        }
        while (bitcnt <= 56 && pos < size) {
            bitbuf |= uint64_t(data[pos++]) << bitcnt;
            bitcnt += 8;
        }
    }
    int bits(int need) {
        if (bitcnt < need) fill();
        if (bitcnt < need) fail(origin, "deflate stream ends early");
        int v = int(bitbuf & ((1u << need) - 1u));
        bitbuf >>= need;
        bitcnt -= need;
        return v;
    }
    void alignByte() {
        int drop = bitcnt % 8;
        bitbuf >>= drop;
        bitcnt -= drop;
    }
};

struct Huffman {
    // Canonical Huffman decoding. The cold path inflated
    // ~30 MB of android.jar entries bit by bit (one bits(1)
    // call per code bit); a primary table now resolves the
    // common codes in one lookup, indexed by the next stream
    // bits (codes are stored bit-reversed, matching the
    // LSB-first stream). Codes longer than the table and
    // undefined paths (incomplete codes) fall back to the
    // per-length counts + sorted symbols walk, which reports
    // the same errors as before.
    //
    // Table width adapts to the longest code (2026-12-16
    // cold-archive2): thousands of small entries each build
    // three tables per dynamic block, and filling a flat
    // 512-entry table for the 19-symbol code-length code
    // (max 7 bits) and the distance code (often <= 7 bits)
    // was pure zeroing. Entries pack symbol | length<<16
    // (length 0 = slow path) in one word.
    static constexpr int kMaxTableBits = 9;
    std::array<int, 16> counts{};
    std::vector<int> symbols;
    std::array<uint32_t, 1 << kMaxTableBits> table{};
    int tableBits = 0;
    uint32_t tableMask = 0;
    bool empty = true;

    void build(const int* lengths, size_t count,
               const std::string& origin) {
        counts.fill(0);
        int maxLen = 0;
        for (size_t i = 0; i < count; ++i) {
            int len = lengths[i];
            if (len < 0 || len > 15) fail(origin, "bad deflate code length");
            counts[size_t(len)]++;
            if (len > maxLen) maxLen = len;
        }
        if (counts[0] == int(count)) {
            empty = true;
            tableBits = 0;
            tableMask = 0;
            symbols.clear();
            return;
        }
        empty = false;
        tableBits = maxLen < kMaxTableBits ? maxLen : kMaxTableBits;
        tableMask = (1u << tableBits) - 1u;
        std::fill(table.begin(), table.begin() + (1 << tableBits),
                  uint32_t(0));
        // Over-subscription check (incomplete codes are allowed only
        // for the single-code distance case, handled by the caller
        // through decode() failing on an unused path).
        int left = 1;
        for (int len = 1; len <= 15; ++len) {
            left <<= 1;
            left -= counts[size_t(len)];
            if (left < 0) fail(origin, "over-subscribed deflate code");
        }
        std::array<int, 16> offs{};
        offs[1] = 0;
        for (int len = 1; len < 15; ++len)
            offs[size_t(len + 1)] = offs[size_t(len)] + counts[size_t(len)];
        symbols.assign(count - size_t(counts[0]), 0);
        for (size_t i = 0; i < count; ++i)
            if (lengths[i] != 0)
                symbols[size_t(offs[size_t(lengths[i])]++)] = int(i);
        // Canonical codes, then the primary table.
        std::array<int, 16> nextCode{};
        int code = 0;
        for (int len = 1; len <= 15; ++len) {
            code = (code + (len == 1 ? 0 : counts[size_t(len - 1)])) << 1;
            nextCode[size_t(len)] = code;
        }
        for (size_t i = 0; i < count; ++i) {
            int len = lengths[i];
            if (len == 0) continue;
            int c = nextCode[size_t(len)]++;
            if (len > tableBits) continue;
            int reversed = 0;
            for (int b = 0; b < len; ++b)
                reversed = (reversed << 1) | ((c >> b) & 1);
            uint32_t entry =
                uint32_t(i) | (uint32_t(len) << 16);
            for (int at = reversed; at < (1 << tableBits);
                 at += 1 << len)
                table[size_t(at)] = entry;
        }
    }

    int decode(BitReader& br) const {
        if (empty) fail(br.origin, "deflate code used but not defined");
        if (br.bitcnt < tableBits) br.fill();
        uint32_t entry =
            table[size_t(br.bitbuf & tableMask)];
        int length = int(entry >> 16);
        if (length != 0) {
            if (length > br.bitcnt)
                fail(br.origin, "deflate stream ends early");
            br.bitbuf >>= length;
            br.bitcnt -= length;
            return int(entry & 0xFFFFu);
        }
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= br.bits(1);
            int count = counts[size_t(len)];
            if (code - first < count)
                return symbols[size_t(index + (code - first))];
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        fail(br.origin, "invalid deflate code");
    }
};

// Fixed Huffman tables (RFC 1951 3.2.6), built once: rebuilding
// them (plus two length vectors) per fixed block was pure waste
// on archives with thousands of small entries.
const Huffman& fixedLit() {
    static const Huffman h = [] {
        std::array<int, 288> len{};
        for (int i = 0; i < 144; ++i) len[size_t(i)] = 8;
        for (int i = 144; i < 256; ++i) len[size_t(i)] = 9;
        for (int i = 256; i < 280; ++i) len[size_t(i)] = 7;
        for (int i = 280; i < 288; ++i) len[size_t(i)] = 8;
        Huffman out;
        out.build(len.data(), len.size(), "fixed deflate table");
        return out;
    }();
    return h;
}
const Huffman& fixedDist() {
    static const Huffman h = [] {
        std::array<int, 32> len{};
        len.fill(5);
        Huffman out;
        out.build(len.data(), len.size(), "fixed deflate table");
        return out;
    }();
    return h;
}

const int kLengthBase[] = {3,  4,  5,  6,  7,  8,  9,  10, 11, 13, 15,
                           17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83,
                           99, 115, 131, 163, 195, 227, 258};
const int kLengthExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                            2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const int kDistBase[] = {1,    2,    3,    4,    5,    7,    9,    13,
                         17,   25,   33,   49,   65,   97,   129,  193,
                         257,  385,  513,  769,  1025, 1537, 2049, 3073,
                         4097, 6145, 8193, 12289, 16385, 24577};
const int kDistExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                          6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void inflate(const uint8_t* data, size_t size,
             size_t expectedSize, const std::string& origin,
             std::vector<uint8_t>& out) {
    BitReader br{data, size, 0, 0, 0, origin};
    // Pre-sized output with an index cursor: push_back bounds
    // checks per byte and byte-at-a-time match copies were the
    // other half of the bit-by-bit decode cost. The buffer is
    // the caller's per-thread scratch (cold-archive2 fused
    // reader), so its capacity survives across entries.
    out.resize(expectedSize);
    size_t outPos = 0;
    // Reused across blocks: build() refills the tables and
    // symbols.assign keeps the capacity, so a multi-block
    // entry does not realloc the symbol vectors per block.
    Huffman dynamicLit, dynamicDist, codeHuff;
    std::vector<int> lengths;
    for (;;) {
        int finalBlock = br.bits(1);
        int type = br.bits(2);
        if (type == 0) {
            br.alignByte();
            // Stored block: LEN/NLEN then raw bytes. bitbuf may hold
            // whole bytes already read; drain them first.
            auto nextByte = [&]() -> int {
                if (br.bitcnt >= 8) {
                    int v = int(br.bitbuf & 0xFF);
                    br.bitbuf >>= 8;
                    br.bitcnt -= 8;
                    return v;
                }
                if (br.pos >= br.size)
                    fail(origin, "stored deflate block ends early");
                return br.data[br.pos++];
            };
            int len = nextByte() | (nextByte() << 8);
            int nlen = nextByte() | (nextByte() << 8);
            if (len != (~nlen & 0xFFFF))
                fail(origin, "stored deflate block length check failed");
            if (size_t(len) > expectedSize - outPos)
                fail(origin, "inflated entry larger than declared size");
            int remaining = len;
            while (remaining > 0 && br.bitcnt >= 8) {
                out[outPos++] = uint8_t(nextByte());
                --remaining;
            }
            if (remaining > 0) {
                if (size_t(remaining) > br.size - br.pos)
                    fail(origin, "stored deflate block ends early");
                std::memcpy(&out[outPos], &br.data[br.pos],
                            size_t(remaining));
                br.pos += size_t(remaining);
                outPos += size_t(remaining);
            }
        } else {
            const Huffman* lit = nullptr;
            const Huffman* dist = nullptr;
            if (type == 1) {
                lit = &fixedLit();
                dist = &fixedDist();
            } else if (type == 2) {
                int hlit = br.bits(5) + 257;
                int hdist = br.bits(5) + 1;
                int hclen = br.bits(4) + 4;
                static const int kOrder[] = {16, 17, 18, 0, 8,  7, 9,  6,
                                             10, 5,  11, 4, 12, 3, 13, 2,
                                             14, 1,  15};
                std::array<int, 19> codeLen{};
                codeLen.fill(0);
                for (int i = 0; i < hclen; ++i)
                    codeLen[size_t(kOrder[i])] = br.bits(3);
                codeHuff.build(codeLen.data(), codeLen.size(), origin);
                lengths.assign(size_t(hlit + hdist), 0);
                size_t i = 0;
                while (i < lengths.size()) {
                    int sym = codeHuff.decode(br);
                    if (sym < 16) {
                        lengths[i++] = sym;
                    } else if (sym == 16) {
                        if (i == 0)
                            fail(origin, "deflate repeat with no previous length");
                        int prev = lengths[i - 1];
                        int repeat = 3 + br.bits(2);
                        if (i + size_t(repeat) > lengths.size())
                            fail(origin, "deflate length repeat overflows");
                        while (repeat-- > 0) lengths[i++] = prev;
                    } else if (sym == 17) {
                        int repeat = 3 + br.bits(3);
                        if (i + size_t(repeat) > lengths.size())
                            fail(origin, "deflate length repeat overflows");
                        i += size_t(repeat);
                    } else {
                        int repeat = 11 + br.bits(7);
                        if (i + size_t(repeat) > lengths.size())
                            fail(origin, "deflate length repeat overflows");
                        i += size_t(repeat);
                    }
                }
                if (lengths[256] == 0)
                    fail(origin, "deflate block has no end-of-block code");
                dynamicLit.build(lengths.data(), size_t(hlit), origin);
                dynamicDist.build(lengths.data() + hlit, size_t(hdist),
                                  origin);
                lit = &dynamicLit;
                dist = &dynamicDist;
            } else {
                fail(origin, "reserved deflate block type");
            }
            for (;;) {
                int sym = lit->decode(br);
                if (sym < 256) {
                    if (outPos >= expectedSize)
                        fail(origin,
                             "inflated entry larger than declared size");
                    out[outPos++] = uint8_t(sym);
                } else if (sym == 256) {
                    break;
                } else {
                    int idx = sym - 257;
                    if (idx >= 29) fail(origin, "bad deflate length symbol");
                    int length = kLengthBase[idx] +
                                 (kLengthExtra[idx] ? br.bits(kLengthExtra[idx]) : 0);
                    int dsym = dist->decode(br);
                    if (dsym >= 30) fail(origin, "bad deflate distance symbol");
                    int distance = kDistBase[dsym] +
                                   (kDistExtra[dsym] ? br.bits(kDistExtra[dsym]) : 0);
                    if (size_t(distance) > outPos)
                        fail(origin, "deflate distance reaches before output start");
                    if (size_t(length) > expectedSize - outPos)
                        fail(origin,
                             "inflated entry larger than declared size");
                    // Match copy (2026-12-19 energy3): the
                    // old form called memmove once per
                    // `distance` bytes -- a distance-1 run of
                    // 258 was 258 one-byte memmoves, and short
                    // overlapping matches paid a call per few
                    // bytes. Distance 1 is a memset; short
                    // matches copy inline; longer overlapping
                    // matches store a word at a time (for
                    // distance >= 8 each load reads only
                    // bytes already final; for distance < 8
                    // the period pattern is pre-expanded into
                    // one word per phase). The bytes produced
                    // are exactly the periodic extension
                    // either way.
                    uint8_t* dst = &out[outPos];
                    const uint8_t* src =
                        &out[outPos - size_t(distance)];
                    if (distance == 1) {
                        std::memset(dst, src[0], size_t(length));
                    } else if (distance >= length) {
                        std::memcpy(dst, src, size_t(length));
                    } else if (length <= 32) {
                        for (int k = 0; k < length; ++k)
                            dst[k] = src[k];
                    } else if (distance >= 8) {
                        int k = 0;
                        for (; k + 8 <= length; k += 8) {
                            uint64_t w;
                            std::memcpy(&w, src + k, 8);
                            std::memcpy(dst + k, &w, 8);
                        }
                        if (k < length) {
                            uint64_t w;
                            std::memcpy(&w, src + length - 8, 8);
                            std::memcpy(dst + length - 8, &w, 8);
                        }
                    } else {
                        uint64_t pat[7];
                        for (int phase = 0; phase < distance;
                             ++phase) {
                            uint8_t bytes[8];
                            for (int j = 0; j < 8; ++j)
                                bytes[j] = src[(phase + j) %
                                               distance];
                            std::memcpy(&pat[phase], bytes, 8);
                        }
                        int k = 0;
                        for (; k + 8 <= length; k += 8) {
                            uint64_t w = pat[k % distance];
                            std::memcpy(dst + k, &w, 8);
                        }
                        for (; k < length; ++k)
                            dst[k] = src[k % distance];
                    }
                    outPos += size_t(length);
                }
            }
        }
        if (finalBlock) break;
    }
    if (outPos != expectedSize)
        fail(origin, "inflated entry size " + std::to_string(outPos) +
                         " != declared " + std::to_string(expectedSize));
}

}  // namespace

std::vector<uint8_t> readFileBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw Error("binding: cannot open file: " + path);
    in.seekg(0, std::ios::end);
    std::streamoff size = in.tellg();
    if (size < 0) throw Error("binding: cannot stat file: " + path);
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (size > 0 && !in.read(reinterpret_cast<char*>(bytes.data()), size))
        throw Error("binding: cannot read file: " + path);
    return bytes;
}

namespace {
thread_local int archiveJobsCap = 0;
}  // namespace

void setArchiveJobsCap(int cap) { archiveJobsCap = cap; }

int archiveJobs() {
    static int jobs = [] {
        if (const char* e = std::getenv("ASTER_T_JOBS")) {
            int v = std::atoi(e);
            if (v >= 1) return v > 16 ? 16 : v;
        }
        unsigned hc = std::thread::hardware_concurrency();
        if (hc == 0) return 1;
        return hc > 8 ? 8 : static_cast<int>(hc);
    }();
    if (archiveJobsCap > 0 && jobs > archiveJobsCap)
        return archiveJobsCap;
    return jobs;
}

namespace {

struct ZipDescriptor {
    std::string name;
    uint16_t method = 0;
    uint32_t crc = 0;
    uint64_t compSize = 0;
    uint64_t plainSize = 0;
    size_t dataStart = 0;
    bool directory = false;
};

// Central directory first (serial): collect one descriptor
// per entry. Decompression then runs in parallel into index
// slots. A malformed-directory error is recorded and
// rethrown only after the entries before it had their
// chance to fail, so the first reported error is the one
// the old interleaved loop reported.
std::vector<ZipDescriptor> parseZipDirectory(
        const std::vector<uint8_t>& bytes,
        const std::string& origin,
        std::exception_ptr& directoryError) {
    if (bytes.size() < 22) fail(origin, "not a ZIP archive (too small)");
    // Locate the End Of Central Directory record.
    size_t eocd = SIZE_MAX;
    size_t scanStart = bytes.size() > (22 + 65535)
                           ? bytes.size() - (22 + 65535)
                           : 0;
    for (size_t i = bytes.size() - 22 + 1; i-- > scanStart;) {
        if (u32(&bytes[i]) == 0x06054b50u &&
            i + 22 + u16(&bytes[i + 20]) == bytes.size()) {
            eocd = i;
            break;
        }
    }
    if (eocd == SIZE_MAX) fail(origin, "not a ZIP archive (no end record)");
    uint64_t entryCount = u16(&bytes[eocd + 10]);
    uint64_t cdSize = u32(&bytes[eocd + 12]);
    uint64_t cdOffset = u32(&bytes[eocd + 16]);
    if (entryCount == 0xFFFF || cdSize == 0xFFFFFFFFull ||
        cdOffset == 0xFFFFFFFFull) {
        // ZIP64 end record sits just before the locator, which sits
        // just before the EOCD.
        if (eocd < 20 || u32(&bytes[eocd - 20]) != 0x07064b50u)
            fail(origin, "ZIP64 locator missing");
        uint64_t z64off = u64(&bytes[eocd - 20 + 8]);
        if (z64off + 56 > bytes.size() || u32(&bytes[size_t(z64off)]) != 0x06064b50u)
            fail(origin, "ZIP64 end record malformed");
        entryCount = u64(&bytes[size_t(z64off) + 32]);
        cdSize = u64(&bytes[size_t(z64off) + 40]);
        cdOffset = u64(&bytes[size_t(z64off) + 48]);
    }
    if (cdOffset + cdSize > bytes.size())
        fail(origin, "central directory out of bounds");

    std::vector<ZipDescriptor> descriptors;
    descriptors.reserve(size_t(std::min<uint64_t>(
        entryCount, bytes.size() / 46 + 1)));
    size_t pos = size_t(cdOffset);
    for (uint64_t e = 0; e < entryCount; ++e) {
        try {
            if (pos + 46 > bytes.size() || u32(&bytes[pos]) != 0x02014b50u)
                fail(origin, "central directory entry malformed");
            ZipDescriptor d;
            d.method = u16(&bytes[pos + 10]);
            d.crc = u32(&bytes[pos + 16]);
            d.compSize = u32(&bytes[pos + 20]);
            d.plainSize = u32(&bytes[pos + 24]);
            uint16_t nameLen = u16(&bytes[pos + 28]);
            uint16_t extraLen = u16(&bytes[pos + 30]);
            uint16_t commentLen = u16(&bytes[pos + 32]);
            uint64_t localOffset = u32(&bytes[pos + 42]);
            if (pos + 46 + nameLen + extraLen + commentLen > bytes.size())
                fail(origin, "central directory entry overflows archive");
            d.name.assign(reinterpret_cast<const char*>(&bytes[pos + 46]),
                          nameLen);
            // ZIP64 extra field (0x0001): values appear in fixed order
            // for whichever fixed fields hold the 0xFF.. sentinel.
            size_t extra = pos + 46 + nameLen;
            size_t extraEnd = extra + extraLen;
            while (extra + 4 <= extraEnd) {
                uint16_t tag = u16(&bytes[extra]);
                uint16_t len = u16(&bytes[extra + 2]);
                if (extra + 4 + len > extraEnd)
                    fail(origin, "ZIP extra field overflows entry " + d.name);
                if (tag == 0x0001) {
                    size_t at = extra + 4;
                    auto take = [&]() -> uint64_t {
                        if (at + 8 > extra + 4 + len)
                            fail(origin,
                                 "ZIP64 extra field truncated for " + d.name);
                        uint64_t v = u64(&bytes[at]);
                        at += 8;
                        return v;
                    };
                    if (d.plainSize == 0xFFFFFFFFull) d.plainSize = take();
                    if (d.compSize == 0xFFFFFFFFull) d.compSize = take();
                    if (localOffset == 0xFFFFFFFFull) localOffset = take();
                }
                extra += 4 + len;
            }
            pos += 46 + nameLen + extraLen + commentLen;

            if (!d.name.empty() && d.name.back() == '/') {
                d.directory = true;
                descriptors.push_back(std::move(d));
                continue;
            }
            // Local header: locate the data start.
            if (localOffset + 30 > bytes.size() ||
                u32(&bytes[size_t(localOffset)]) != 0x04034b50u)
                fail(origin, "local header malformed for entry " + d.name);
            d.dataStart = size_t(localOffset) + 30 +
                          u16(&bytes[size_t(localOffset) + 26]) +
                          u16(&bytes[size_t(localOffset) + 28]);
            if (d.dataStart + d.compSize > bytes.size())
                fail(origin, "entry data out of bounds: " + d.name);
            descriptors.push_back(std::move(d));
        } catch (...) {
            directoryError = std::current_exception();
            break;
        }
    }

    return descriptors;
}

// Inflate (or copy, stored) one entry into `plain` and
// CRC-check it. Throws aster::Error naming the entry.
void inflateEntry(const std::vector<uint8_t>& bytes,
                  const ZipDescriptor& d,
                  const std::string& origin,
                  std::vector<uint8_t>& plain) {
    if (d.method == 0) {
        if (d.compSize != d.plainSize)
            fail(origin, "stored entry size mismatch: " + d.name);
        plain.assign(bytes.begin() + d.dataStart,
                     bytes.begin() + d.dataStart +
                         size_t(d.compSize));
    } else if (d.method == 8) {
        inflate(&bytes[d.dataStart], size_t(d.compSize),
                size_t(d.plainSize), origin + "!" + d.name, plain);
    } else {
        fail(origin, "unsupported ZIP compression method " +
                         std::to_string(d.method) + " for entry " +
                         d.name);
    }
    if (crc32(plain.data(), plain.size()) != d.crc)
        fail(origin, "CRC mismatch for entry " + d.name);
}

}  // namespace

std::vector<ZipEntry> readZip(const std::vector<uint8_t>& bytes,
                              const std::string& origin, int jobs) {
    std::exception_ptr directoryError;
    std::vector<ZipDescriptor> descriptors =
        parseZipDirectory(bytes, origin, directoryError);
    std::vector<ZipEntry> entries(descriptors.size());
    parallelForItems(descriptors.size(), jobs, [&](size_t i) {
        const ZipDescriptor& d = descriptors[i];
        entries[i].name = d.name;
        if (d.directory) return;
        inflateEntry(bytes, d, origin, entries[i].bytes);
    });
    if (directoryError) std::rethrow_exception(directoryError);
    return entries;
}

ZipEachResult readZipEach(
        const std::vector<uint8_t>& bytes,
        const std::string& origin, int jobs,
        const std::function<void(size_t, const std::string&,
                                 const uint8_t*, size_t, bool)>&
            handler,
        const std::function<void(size_t)>& onCount) {
    ZipEachResult result;
    std::vector<ZipDescriptor> descriptors = parseZipDirectory(
        bytes, origin, result.directoryError);
    result.names.resize(descriptors.size());
    result.zipErrors.assign(descriptors.size(), nullptr);
    if (onCount) onCount(descriptors.size());
    parallelForItems(descriptors.size(), jobs, [&](size_t i) {
        const ZipDescriptor& d = descriptors[i];
        if (d.directory) {
            handler(i, d.name, nullptr, 0, true);
            return;
        }
        // Per-thread scratch: capacity survives across
        // entries (and archives), so the fused reader pays
        // no per-entry allocation.
        thread_local std::vector<uint8_t> scratch;
        try {
            inflateEntry(bytes, d, origin, scratch);
        } catch (...) {
            result.zipErrors[i] = std::current_exception();
            return;
        }
        handler(i, d.name, scratch.data(), scratch.size(),
                false);
    });
    for (size_t i = 0; i < descriptors.size(); ++i)
        result.names[i] = std::move(descriptors[i].name);
    return result;
}

// --- small shared helpers ---------------------------------------------------

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string toLowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

bool endsWithNoCase(const std::string& s, const std::string& suffix) {
    return endsWith(toLowerAscii(s), toLowerAscii(suffix));
}

std::string descriptorOf(const std::string& binaryName) {
    if (binaryName.empty()) return binaryName;
    if (binaryName[0] == '[') return binaryName;
    if (binaryName.size() == 1 &&
        std::string("ZBCSIFJD").find(binaryName[0]) != std::string::npos)
        return binaryName;
    return "L" + binaryName + ";";
}

int descriptorWidth(const std::string& descriptor, size_t& pos,
                    const std::string& context) {
    if (pos >= descriptor.size())
        throw Error("binding: malformed descriptor '" + descriptor + "' (" +
                    context + ")");
    char c = descriptor[pos++];
    switch (c) {
        case 'Z': case 'B': case 'C': case 'S': case 'I': case 'F':
            return 1;
        case 'J': case 'D':
            return 2;
        case 'L': {
            size_t semi = descriptor.find(';', pos);
            if (semi == std::string::npos)
                throw Error("binding: malformed descriptor '" + descriptor +
                            "' (" + context + ")");
            pos = semi + 1;
            return 1;
        }
        case '[':
            (void)descriptorWidth(descriptor, pos, context);
            return 1;
        default:
            throw Error("binding: malformed descriptor '" + descriptor +
                        "' (" + context + ")");
    }
}

int methodParamWords(const std::string& descriptor,
                     const std::string& context) {
    if (descriptor.empty() || descriptor[0] != '(')
        throw Error("binding: malformed method descriptor '" + descriptor +
                    "' (" + context + ")");
    size_t pos = 1;
    int words = 0;
    while (pos < descriptor.size() && descriptor[pos] != ')')
        words += descriptorWidth(descriptor, pos, context);
    if (pos >= descriptor.size())
        throw Error("binding: malformed method descriptor '" + descriptor +
                    "' (" + context + ")");
    return words;
}

std::string methodReturnType(const std::string& descriptor,
                             const std::string& context) {
    size_t close = descriptor.rfind(')');
    if (close == std::string::npos || close + 1 >= descriptor.size())
        throw Error("binding: malformed method descriptor '" + descriptor +
                    "' (" + context + ")");
    return descriptor.substr(close + 1);
}

}  // namespace aster::binding::detail
