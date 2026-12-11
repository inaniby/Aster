// ZIP reading with a self-written inflate (RFC 1950/1951 raw deflate).
// No zlib: the compiler stays self-contained. Stored and deflate
// entries, data descriptors (sizes come from the central directory),
// and ZIP64 extra fields for entry sizes/offsets are supported.
#include "binding/binding_internal.h"

#include <algorithm>
#include <array>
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
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i)
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// --- inflate ---------------------------------------------------------------

struct BitReader {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;    // byte position
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    const std::string& origin;

    int bits(int need) {
        while (bitcnt < need) {
            if (pos >= size) fail(origin, "deflate stream ends early");
            bitbuf |= uint32_t(data[pos++]) << bitcnt;
            bitcnt += 8;
        }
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
    // Canonical Huffman decoding via per-length counts + sorted symbols.
    std::array<int, 16> counts{};
    std::vector<int> symbols;
    bool empty = true;

    void build(const std::vector<int>& lengths, const std::string& origin) {
        counts.fill(0);
        for (int len : lengths) {
            if (len < 0 || len > 15) fail(origin, "bad deflate code length");
            counts[size_t(len)]++;
        }
        if (counts[0] == int(lengths.size())) {
            empty = true;
            return;
        }
        empty = false;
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
        symbols.assign(lengths.size() - size_t(counts[0]), 0);
        for (size_t i = 0; i < lengths.size(); ++i)
            if (lengths[i] != 0)
                symbols[size_t(offs[size_t(lengths[i])]++)] = int(i);
    }

    int decode(BitReader& br) const {
        if (empty) fail(br.origin, "deflate code used but not defined");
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

std::vector<uint8_t> inflate(const uint8_t* data, size_t size,
                             size_t expectedSize, const std::string& origin) {
    BitReader br{data, size, 0, 0, 0, origin};
    std::vector<uint8_t> out;
    out.reserve(expectedSize);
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
            for (int i = 0; i < len; ++i) out.push_back(uint8_t(nextByte()));
        } else {
            Huffman lit, dist;
            if (type == 1) {
                std::vector<int> litLen(288), distLen(32, 5);
                for (int i = 0; i < 144; ++i) litLen[size_t(i)] = 8;
                for (int i = 144; i < 256; ++i) litLen[size_t(i)] = 9;
                for (int i = 256; i < 280; ++i) litLen[size_t(i)] = 7;
                for (int i = 280; i < 288; ++i) litLen[size_t(i)] = 8;
                lit.build(litLen, origin);
                dist.build(distLen, origin);
            } else if (type == 2) {
                int hlit = br.bits(5) + 257;
                int hdist = br.bits(5) + 1;
                int hclen = br.bits(4) + 4;
                static const int kOrder[] = {16, 17, 18, 0, 8,  7, 9,  6,
                                             10, 5,  11, 4, 12, 3, 13, 2,
                                             14, 1,  15};
                std::vector<int> codeLen(19, 0);
                for (int i = 0; i < hclen; ++i)
                    codeLen[size_t(kOrder[i])] = br.bits(3);
                Huffman codeHuff;
                codeHuff.build(codeLen, origin);
                std::vector<int> lengths(size_t(hlit + hdist), 0);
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
                lit.build(std::vector<int>(lengths.begin(),
                                           lengths.begin() + hlit),
                          origin);
                dist.build(std::vector<int>(lengths.begin() + hlit,
                                            lengths.end()),
                           origin);
            } else {
                fail(origin, "reserved deflate block type");
            }
            for (;;) {
                int sym = lit.decode(br);
                if (sym < 256) {
                    out.push_back(uint8_t(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int idx = sym - 257;
                    if (idx >= 29) fail(origin, "bad deflate length symbol");
                    int length = kLengthBase[idx] +
                                 (kLengthExtra[idx] ? br.bits(kLengthExtra[idx]) : 0);
                    int dsym = dist.decode(br);
                    if (dsym >= 30) fail(origin, "bad deflate distance symbol");
                    int distance = kDistBase[dsym] +
                                   (kDistExtra[dsym] ? br.bits(kDistExtra[dsym]) : 0);
                    if (size_t(distance) > out.size())
                        fail(origin, "deflate distance reaches before output start");
                    size_t from = out.size() - size_t(distance);
                    for (int i = 0; i < length; ++i)
                        out.push_back(out[from + size_t(i)]);
                }
                if (out.size() > expectedSize)
                    fail(origin, "inflated entry larger than declared size");
            }
        }
        if (finalBlock) break;
    }
    if (out.size() != expectedSize)
        fail(origin, "inflated entry size " + std::to_string(out.size()) +
                         " != declared " + std::to_string(expectedSize));
    return out;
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

std::vector<ZipEntry> readZip(const std::vector<uint8_t>& bytes,
                              const std::string& origin) {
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

    std::vector<ZipEntry> entries;
    size_t pos = size_t(cdOffset);
    for (uint64_t e = 0; e < entryCount; ++e) {
        if (pos + 46 > bytes.size() || u32(&bytes[pos]) != 0x02014b50u)
            fail(origin, "central directory entry malformed");
        uint16_t method = u16(&bytes[pos + 10]);
        uint32_t crc = u32(&bytes[pos + 16]);
        uint64_t compSize = u32(&bytes[pos + 20]);
        uint64_t plainSize = u32(&bytes[pos + 24]);
        uint16_t nameLen = u16(&bytes[pos + 28]);
        uint16_t extraLen = u16(&bytes[pos + 30]);
        uint16_t commentLen = u16(&bytes[pos + 32]);
        uint64_t localOffset = u32(&bytes[pos + 42]);
        if (pos + 46 + nameLen + extraLen + commentLen > bytes.size())
            fail(origin, "central directory entry overflows archive");
        std::string name(reinterpret_cast<const char*>(&bytes[pos + 46]),
                         nameLen);
        // ZIP64 extra field (0x0001): values appear in fixed order
        // for whichever fixed fields hold the 0xFF.. sentinel.
        size_t extra = pos + 46 + nameLen;
        size_t extraEnd = extra + extraLen;
        while (extra + 4 <= extraEnd) {
            uint16_t tag = u16(&bytes[extra]);
            uint16_t len = u16(&bytes[extra + 2]);
            if (extra + 4 + len > extraEnd)
                fail(origin, "ZIP extra field overflows entry " + name);
            if (tag == 0x0001) {
                size_t p = extra + 4;
                auto take = [&]() -> uint64_t {
                    if (p + 8 > extra + 4 + len)
                        fail(origin, "ZIP64 extra field truncated for " + name);
                    uint64_t v = u64(&bytes[p]);
                    p += 8;
                    return v;
                };
                if (plainSize == 0xFFFFFFFFull) plainSize = take();
                if (compSize == 0xFFFFFFFFull) compSize = take();
                if (localOffset == 0xFFFFFFFFull) localOffset = take();
            }
            extra += 4 + len;
        }
        pos += 46 + nameLen + extraLen + commentLen;

        if (!name.empty() && name.back() == '/') {
            entries.push_back({name, {}});
            continue;
        }
        // Local header: locate the data start.
        if (localOffset + 30 > bytes.size() ||
            u32(&bytes[size_t(localOffset)]) != 0x04034b50u)
            fail(origin, "local header malformed for entry " + name);
        size_t dataStart = size_t(localOffset) + 30 +
                           u16(&bytes[size_t(localOffset) + 26]) +
                           u16(&bytes[size_t(localOffset) + 28]);
        if (dataStart + compSize > bytes.size())
            fail(origin, "entry data out of bounds: " + name);
        std::vector<uint8_t> plain;
        if (method == 0) {
            if (compSize != plainSize)
                fail(origin, "stored entry size mismatch: " + name);
            plain.assign(bytes.begin() + dataStart,
                         bytes.begin() + dataStart + size_t(compSize));
        } else if (method == 8) {
            plain = inflate(&bytes[dataStart], size_t(compSize),
                            size_t(plainSize), origin + "!" + name);
        } else {
            fail(origin, "unsupported ZIP compression method " +
                             std::to_string(method) + " for entry " + name);
        }
        if (crc32(plain.data(), plain.size()) != crc)
            fail(origin, "CRC mismatch for entry " + name);
        entries.push_back({name, std::move(plain)});
    }
    return entries;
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
