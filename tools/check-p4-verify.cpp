// P4 independent-verifier test driver (tools/check-p4-verify.sh).
//
// Cases:
//   1. The P1 sample APK (native carrier, no DEX) passes structural
//      verification and reports no DEX.
//   2. A minimal valid DEX, hand-assembled byte by byte here (no
//      emitter involved), passes verifyDexBytes and defines exactly
//      the class Test.
//   3. Corrupted variants of that DEX (bad magic, bad checksum,
//      truncated, class_def index out of range) each FAIL and name
//      the broken check.
//
// Usage: check-p4-verify <sample.apk>
#include "../src/verify/apk_dex_verify.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0;
void expect(bool cond, const std::string& what) {
    std::printf("%s %s\n", cond ? "PASS" : "FAIL", what.c_str());
    if (!cond) failures++;
}
bool anyLineContains(const aster::verify::Report& r, const std::string& s) {
    for (auto& l : r.lines)
        if (l.find(s) != std::string::npos) return true;
    return false;
}
void dump(const aster::verify::Report& r) {
    for (auto& l : r.lines) std::printf("  %s\n", l.c_str());
}

// --- checksum helpers, duplicated in the test so the fixture DEX is
// built without touching verifier or emitter internals. ---
uint32_t adler32(const uint8_t* p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (a + p[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}
void sha1(const uint8_t* p, size_t n, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u,
                     0xc3d2e1f0u};
    std::vector<uint8_t> msg(p, p + n);
    uint64_t bits = uint64_t(n) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; i--) msg.push_back(uint8_t(bits >> (8 * i)));
    auto rol = [](uint32_t v, int s) { return (v << s) | (v >> (32 - s)); };
    for (size_t base = 0; base < msg.size(); base += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t(msg[base + 4 * i]) << 24) |
                   (uint32_t(msg[base + 4 * i + 1]) << 16) |
                   (uint32_t(msg[base + 4 * i + 2]) << 8) |
                   uint32_t(msg[base + 4 * i + 3]);
        for (int i = 16; i < 80; i++)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5a827999u; }
            else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ed9eba1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdcu; }
            else             { f = b ^ c ^ d;                   k = 0xca62c1d6u; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 4; j++)
            out[4 * i + j] = uint8_t(h[i] >> (24 - 8 * j));
}
void fixHeader(std::vector<uint8_t>& dex) {
    uint8_t digest[20];
    sha1(dex.data() + 32, dex.size() - 32, digest);
    std::memcpy(dex.data() + 12, digest, 20);
    uint32_t sum = adler32(dex.data() + 12, dex.size() - 12);
    for (int i = 0; i < 4; i++) dex[8 + i] = uint8_t(sum >> (8 * i));
}

// Hand-assembled minimal DEX defining: public class Test extends
// Object { public Test() { return; } }
//
// Strings (sorted): 0 "<init>", 1 "LTest;", 2 "Ljava/lang/Object;",
//                   3 "V"
// Types (by descriptor index): 0 LTest;, 1 Ljava/lang/Object;, 2 V
// Proto 0: shorty "V", returns V, no params
// Method 0: LTest;.<init>()V
// Class def 0: LTest;, public, superclass Ljava/lang/Object;
// Code: registers=1 ins=1 outs=0, one insn: return-void
std::vector<uint8_t> buildMinimalDex() {
    std::vector<uint8_t> d;
    auto u16 = [&](uint16_t v) {
        d.push_back(uint8_t(v));
        d.push_back(uint8_t(v >> 8));
    };
    auto u32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) d.push_back(uint8_t(v >> (8 * i)));
    };
    auto patch32 = [&](size_t off, uint32_t v) {
        for (int i = 0; i < 4; i++) d[off + i] = uint8_t(v >> (8 * i));
    };
    auto align4 = [&] { while (d.size() % 4) d.push_back(0); };

    d.resize(112, 0);  // header, filled at the end
    const uint32_t stringIdsOff = uint32_t(d.size());
    for (int i = 0; i < 4; i++) u32(0);  // patched below
    const uint32_t typeIdsOff = uint32_t(d.size());
    u32(1); u32(2); u32(3);
    const uint32_t protoIdsOff = uint32_t(d.size());
    u32(3); u32(2); u32(0);  // shorty "V", return type V, no params
    const uint32_t methodIdsOff = uint32_t(d.size());
    u16(0); u16(0); u32(0);  // class LTest;, proto 0, name "<init>"
    const uint32_t classDefsOff = uint32_t(d.size());
    u32(0);            // class_idx LTest;
    u32(0x0001);       // access_flags public
    u32(1);            // superclass Ljava/lang/Object;
    u32(0);            // interfaces_off
    u32(0xffffffffu);  // source_file_idx NO_INDEX
    u32(0);            // annotations_off
    const size_t classDataOffPos = d.size();
    u32(0);            // class_data_off, patched
    u32(0);            // static_values_off
    const uint32_t dataOff = uint32_t(d.size());

    // string_data items
    const char* strings[4] = {"<init>", "LTest;", "Ljava/lang/Object;",
                              "V"};
    for (int i = 0; i < 4; i++) {
        patch32(stringIdsOff + 4 * i, uint32_t(d.size()));
        size_t len = std::strlen(strings[i]);
        d.push_back(uint8_t(len));  // utf16_size uleb128 (all < 128)
        d.insert(d.end(), strings[i], strings[i] + len + 1);
    }
    align4();
    // class_data: 0 static fields, 0 instance fields, 1 direct
    // method, 0 virtual methods; method idx diff 0, access
    // public|constructor (0x10001), code_off patched below.
    patch32(classDataOffPos, uint32_t(d.size()));
    const uint32_t classDataOff = uint32_t(d.size());
    d.push_back(0); d.push_back(0); d.push_back(1); d.push_back(0);
    d.push_back(0);                    // method_idx_diff
    d.push_back(0x81); d.push_back(0x80); d.push_back(0x04);  // 0x10001
    const size_t codeOffPos = d.size();
    // code_off as fixed 3-byte uleb128 placeholder (patched in place)
    d.push_back(0); d.push_back(0); d.push_back(0);
    align4();
    const uint32_t codeOff = uint32_t(d.size());
    {
        uint32_t v = codeOff;
        d[codeOffPos] = uint8_t((v & 0x7f) | 0x80);
        d[codeOffPos + 1] = uint8_t(((v >> 7) & 0x7f) | 0x80);
        d[codeOffPos + 2] = uint8_t(v >> 14);
    }
    u16(1); u16(1); u16(0); u16(0);  // registers, ins, outs, tries
    u32(0);                          // debug_info_off
    u32(1);                          // insns_size
    u16(0x000e);                     // return-void
    align4();
    // map_list, entries sorted by offset.
    const uint32_t mapOff = uint32_t(d.size());
    struct MapEntry { uint16_t type; uint32_t size; uint32_t off; };
    // string_data items start right at dataOff.
    std::vector<MapEntry> map = {
        {0x0000, 1, 0},              // header_item
        {0x0001, 4, stringIdsOff},   // string_id_item
        {0x0002, 3, typeIdsOff},     // type_id_item
        {0x0003, 1, protoIdsOff},    // proto_id_item
        {0x0005, 1, methodIdsOff},   // method_id_item
        {0x0006, 1, classDefsOff},   // class_def_item
        {0x2002, 4, dataOff},        // string_data_item
        {0x2000, 1, classDataOff},   // class_data_item
        {0x2001, 1, codeOff},        // code_item
        {0x1000, 1, mapOff},         // map_list
    };
    u32(uint32_t(map.size()));
    for (auto& m : map) {
        u16(m.type); u16(0); u32(m.size); u32(m.off);
    }

    // Header.
    std::memcpy(d.data(), "dex\n038\0", 8);
    patch32(32, uint32_t(d.size()));  // file_size
    patch32(36, 112);                 // header_size
    patch32(40, 0x12345678u);         // endian_tag
    patch32(52, mapOff);
    patch32(56, 4); patch32(60, stringIdsOff);
    patch32(64, 3); patch32(68, typeIdsOff);
    patch32(72, 1); patch32(76, protoIdsOff);
    // field_ids: count 0, offset 0 (already zero)
    patch32(88, 1); patch32(92, methodIdsOff);
    patch32(96, 1); patch32(100, classDefsOff);
    patch32(104, uint32_t(d.size()) - dataOff);  // data_size
    patch32(108, dataOff);
    fixHeader(d);
    return d;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: check-p4-verify <sample.apk>\n");
        return 2;
    }
    // 1. Sample APK: native carrier, no DEX.
    auto apk = aster::verify::verifyApk(argv[1]);
    dump(apk);
    expect(apk.ok, "sample APK passes structural verification");
    expect(apk.dexClassNames.empty(), "sample APK defines no DEX classes");
    expect(anyLineContains(apk, "no DEX entries"),
           "sample APK reported as having no DEX");
    expect(!apk.packageName.empty(), "sample APK package extracted: " +
                                         apk.packageName);
    expect(!apk.mainActivity.empty(),
           "sample APK main activity extracted: " + apk.mainActivity);
    expect(!apk.entryNames.empty(), "sample APK entry order recorded");

    // 2. Hand-built minimal DEX passes.
    std::vector<uint8_t> dex = buildMinimalDex();
    auto good = aster::verify::verifyDexBytes(dex, "minimal");
    dump(good);
    expect(good.ok, "hand-built minimal DEX passes");
    expect(good.dexClassNames.size() == 1 &&
               good.dexClassNames[0] == "Test",
           "minimal DEX defines exactly class Test");

    // 3a. Bad magic.
    {
        auto bad = dex;
        bad[0] = 'X';
        auto r = aster::verify::verifyDexBytes(bad, "bad-magic");
        expect(!r.ok && anyLineContains(r, "FAIL dex[bad-magic] magic"),
               "corrupt magic FAILs and names magic check");
    }
    // 3b. Bad checksum (flip a body byte, leave header stale).
    {
        auto bad = dex;
        bad[bad.size() - 1] ^= 0xff;
        auto r = aster::verify::verifyDexBytes(bad, "bad-checksum");
        expect(!r.ok && anyLineContains(r, "FAIL dex[bad-checksum] checksum"),
               "corrupt body FAILs and names checksum check");
    }
    // 3c. Truncated.
    {
        std::vector<uint8_t> bad(dex.begin(), dex.begin() + 60);
        auto r = aster::verify::verifyDexBytes(bad, "truncated");
        expect(!r.ok && anyLineContains(r, "FAIL"),
               "truncated DEX FAILs");
        std::vector<uint8_t> bad2(dex.begin(), dex.end() - 8);
        auto r2 = aster::verify::verifyDexBytes(bad2, "truncated2");
        expect(!r2.ok && anyLineContains(r2, "FAIL"),
               "DEX truncated by 8 bytes FAILs");
    }
    // 3d. class_def class_idx out of range (header re-fixed so only
    // the class check can fail).
    {
        auto bad = dex;
        // class_defs_off is header field at 100; class_idx is first u32.
        uint32_t classDefsOff = uint32_t(bad[100]) |
                                (uint32_t(bad[101]) << 8) |
                                (uint32_t(bad[102]) << 16) |
                                (uint32_t(bad[103]) << 24);
        bad[classDefsOff] = 99;  // class_idx = 99, only 3 types exist
        fixHeader(bad);
        auto r = aster::verify::verifyDexBytes(bad, "bad-class-idx");
        expect(!r.ok &&
                   anyLineContains(r, "class_idx out of range"),
               "class_def index out of range FAILs and names it");
        expect(anyLineContains(r, "PASS dex[bad-class-idx] checksum"),
               "re-fixed header still passes checksum (isolated fault)");
    }
    // 3e. Instruction reference out of range: replace return-void
    // with const-string v0, string@99 (needs 2 code units; grow
    // insns and rebuild header sizes is overkill -- instead flip the
    // single insn to move-result v0, which must FAIL sequencing).
    {
        auto bad = dex;
        // Find return-void (0x000e) as the last code unit before map.
        for (size_t i = bad.size() - 2; i > 112; i--) {
            if (bad[i] == 0x0e && bad[i + 1] == 0x00) {
                bad[i] = 0x0a;  // move-result v0
                break;
            }
        }
        fixHeader(bad);
        auto r = aster::verify::verifyDexBytes(bad, "bad-seq");
        expect(!r.ok && anyLineContains(r, "move-result"),
               "move-result without invoke FAILs and names it");
    }

    std::printf("%s check-p4-verify (%d failure(s))\n",
                failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
