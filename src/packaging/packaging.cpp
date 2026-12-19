// P1: APK packaging, moved verbatim out of src/aster.cpp (no semantic change).
// SHA-256 + bignum RSA/ECDSA P-256, DER/PEM keys, PNG, resources.arsc, AXML,
// ManifestCaps, store-method ZIP, APK v1+v2+v3 signing + self-verification,
// buildApk, sha256Hex, the project file and the incremental cache.
#include "packaging/packaging.h"

#include "common/common.h"
#include "backend-aarch64/linker.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>

// SHA-256 block compression from the binding module
// (SHA-NI dispatch, scalar fallback, identical digests).
// Declared here instead of including binding_internal.h:
// packaging needs only this one entry point.
namespace aster::binding::detail {
void sha256Compress(uint32_t h[8], const uint8_t* data,
                    size_t blocks);
}  // namespace aster::binding::detail

namespace aster {

const char* kUsage="Aster bootstrap compiler v" ASTER_VERSION_STRING "\n"
    "Usage: aster build-elf|build-pie [-g] <source.ast|input.o> [more...] -o <output>\n"
    "       aster build-obj [--pic] [-g] <source.ast> -o <output.o>\n"
    "       aster build-cn-obj [--language zh|en] [--project FILE] [--module-dir DIR] [-g] [--bounds-check] [--no-count-check] <source.ast> -o <output.o>\n"
    "       aster build-so  [--soname NAME] [--needed LIB] <source.ast|input.o> [more...] -o <output.so>\n"
"       aster new [--apk] <dir>              scaffold a program or APK project\n"
"       aster add <source.ast>              append a source to aster.proj\n"
"       aster build|run [-g] [--bounds-check] [--module-dir DIR] [--page-size N] [-o OUT] [--no-cache] [--timeout SECONDS] [--max-nesting-depth N] [--max-lowering-depth N] [--verbose] [--jobs N] [--no-gc-sections] [--no-strip] [--gc-keep NAME[,NAME...]] [--daemon] [--no-daemon] [--socket-dir DIR] [--decl-invalidation] [--no-decl-invalidation] [--registry-sharing] [--no-registry-sharing] [-- args]\n"
"       aster serve [--project DIR] [--socket-dir DIR]   start the build daemon for one project\n"
"       aster serve stop|status [--project DIR] [--socket-dir DIR]\n"
"       aster diagnose [--project DIR] [--socket-dir DIR] [--format json|text] [--decl-invalidation] [--no-decl-invalidation]\n"
"       aster diagnose-t [--format text|json] [--dump] <file.t>...   parse .t (Tiecode) files with the .t frontend\n"
"       aster lower-t [--dump] <file.t>...   lower .t files to classic AST (lowering summary)\n"
"       aster build-t [--linux] [--so] [--strict] <file.t>... -o <output>   compile .t files to an AArch64 ELF/.so\n"
"       aster build-t-apk [--carrier activity|native] --package <pkg> <file.t>... -o <output.apk>   build a .t APK (DEX carrier)\n"
"       aster serve-t-apk --socket <path>|--stdio [--cache-dir <dir>]   resident build-t-apk daemon (build-t-apk --daemon-socket <path> is its client)\n"
"       aster test  [-g] [--bounds-check] [--module-dir DIR] [--page-size N] [--no-cache] [--timeout SECONDS] [--max-nesting-depth N] [--max-lowering-depth N] [filter]\n"
"       aster doctor [--strict]             check the host and the project it is run in\n"
"       aster deps <source.ast> [...] [-o OBJ]   make rules for include/@embed inputs\n"
"       aster fmt [--language zh|en] [--check|--write] <source.ast>\n"
"       aster pack [--src-dir DIR] [--out DIR] [--check DIR]   build the standard-library package\n"
"       aster complete [--language zh|en] [--format json|text] [--project DIR]\n"
"           [--cursor LINE:COL] [--stdin] [--socket-dir DIR] <package-dir|manifest.json> [file.ast]\n"
"       aster pkg install <source> [--project DIR] | upgrade <package> [--project DIR] | list [--project DIR] | remove <package> [--project DIR]\n"
    "       aster link-obj|link-pie [--gc-sections] <input.o> [input2.o ...] -o <output>\n"
    "       aster link-so   [--soname NAME] [--needed LIB] [--gc-sections] [--gc-keep NAME[,NAME...]] [--gc-weak NAME[,NAME...]] [--export-only NAME[,NAME...]] [--strip] [--verbose] <input.o> [input2.o ...] -o <output.so>\n"
    "       aster keygen [--dir DIR] [--bits 256] [--force]\n"
    "       aster verify-apk [--expect-sha256 <hex>] <app.apk>\n"
"  中文别名（选项仍使用英文）：帮助=help、新建=new、添加源码=add、依赖=deps、\n"
"    构建项目=build、运行=run、测试=test、环境检查=doctor、编译双语对象=build-cn-obj、\n"
"    编译对象=build-obj、构建可执行文件=build-elf、构建PIE=build-pie、编译共享库=build-so、\n"
"    构建APK=build-apk、链接可执行文件=link-obj、链接PIE=link-pie、链接共享库=link-so、\n"
"    服务=serve\n"
"    格式化源码=fmt、生成密钥=keygen、验证APK=verify-apk、打包=pack、补全=complete、诊断=diagnose、包=pkg（英文命令仍可照常使用）\n"
    "  build-elf  fixed-address AArch64 ET_EXEC executable (link base 0x400000)\n"
    "  build-pie  static PIE: AArch64 ET_DYN executable, no interpreter (link base 0)\n"
    "  build-obj  relocatable AArch64 ET_REL object (--pic: position-independent, for link-so)\n"
    "  build-so   shared object: AArch64 ET_DYN with SysV DT_HASH + GNU DT_GNU_HASH (link base 0)\n"
    "  link-obj   link ET_REL objects into a fixed-address ET_EXEC\n"
    "  link-pie   link ET_REL objects into a static PIE (ET_DYN)\n"
    "  --gc-sections  drop functions and data unreachable from the entry\n"
    "                 (link-obj/link-pie: _start; link-so: ANativeActivity_onCreate /\n"
    "                 main / JNI_OnLoad; every __aster_init is always a root, so a\n"
    "                 foreign TU's runtime-initialized globals survive). An APK\n"
    "                 project build enables this by default (--no-gc-sections turns\n"
    "                 it off there). With -g the pass does nothing, so the DWARF\n"
    "                 mapping stays valid. Never pass it when linking a library\n"
    "                 .so whose API is many entry points.\n"
    "  --gc-keep NAME[,NAME...]  extra GC roots (repeatable): keep the named symbols\n"
    "                 even when unreachable from the entry. For dlopen/dlsym entry\n"
    "                 points such as a headless test harness (headless_init,\n"
    "                 aui_headless_render, aui_debug_rect), which GC would otherwise\n"
    "                 drop from a .so. Unknown names are ignored.\n"
    "  --gc-weak NAME[,NAME...]  weak GC symbols (repeatable): address-taken\n"
    "                 references do not root them; if nothing strong reaches\n"
    "                 one it is pruned and its address sites patch to null.\n"
    "                 The caller must prove the null is never dereferenced.\n"
    "  --strip      omit the source-level .symtab/.strtab from a shared object\n"
    "                 (link-so; build-apk strips by default, --no-strip keeps it).\n"
    "  --verbose    one line per build step with its time: per-file compile times,\n"
    "                 key/link/package/sign times, and a size summary (build,\n"
    "                 build-apk, link-so, link-obj/link-pie).\n"
    "  --jobs N     compile sources in parallel with N forked workers\n"
    "                 (default: online CPUs, max 32; --jobs 1 is the serial\n"
    "                 build). Per-file .o bytes, link order, cache counts and\n"
    "                 error text are identical to the serial build.\n"
    "  link-so    link ET_REL PIC objects into one shared object (cross-.so imports via PLT/GOT)\n"
    "  --page-size N  load-segment page size for build*/link* (4096 default; 16384 for\n"
    "               Android 15+ 16 KB-page devices, required when targetSdk >= 35)\n"
    "  build-apk  <input.so|input.ast> -o <app.apk> --package PKG [--libname NAME] [--abi ABI]\n"
    "            [--label TXT] [--string NAME=VALUE] [--min-sdk N] [--target-sdk N] [--version-code N] [--version-name T]\n"
    "            [--icon PNG] (a PNG file to use as the launcher icon instead of the built-in one)\n"
    "            [--emit-so PATH] (keep the .so compiled from .ast input)\n"
    "            [--sign-mode debug|release] [--keystore KEY] [--cert CRT]\n"
    "            [--keystore-dir DIR] [--key-bits N] [--no-verify] [--debuggable] [--sign-schemes 1,2,3]\n"
    "            [--strip|--no-strip] [--verbose] (strip is the default: the packaged\n"
    "            .so ships without its source-level .symtab/.strtab)\n"
    "            [--capability NAME] (repeatable: notify | wifi-scan | tts | webview —\n"
    "            declares the manifest <uses-permission>/<queries> entries the feature needs)\n"
    "  keygen     generate the project's EC P-256 debug key + self-signed certificate\n"
    "  verify-apk check an APK's own v1/v2/v3 signatures (structure, digests, certificate)\n"
    "  build-apk signs with one of two keys, never with a key baked into aster:\n"
    "    --sign-mode debug   (default) the project's own key in <keystore-dir>/.aster/\n"
    "                        debug.key.pem + debug.crt.pem, generated on first use\n"
    "    --sign-mode release your key: --keystore <key.pem> --cert <cert.pem>, both required;\n"
    "                        without them the build stops instead of signing with a debug key\n"
    "    --keystore-dir DIR  where debug keys live (default: $ASTER_KEY_DIR, else the nearest\n"
    "                        ancestor of the working directory holding .git/ or .aster/, else cwd)\n"
    "    --key-bits N        debug key generated on first use: 256 = EC P-256 (default),\n"
    "                        2048/3072/4096 = RSA\n"
    "  -g / --debug-line  emit DWARF v4 .debug_line and .debug_info sections so a debugger\n"
    "                     can map an instruction back to the .ast line that produced it and\n"
    "                     print variables by name (build-elf/build-pie/build-obj/build-so;\n"
    "                     a link carries whatever its input objects have). Off by default,\n"
    "                     and an ordinary build emits byte-for-byte what it always did.\n"
    "  --label TXT is stored once, as string/app_name in resources.arsc, and android:label\n"
"    points at it; --string NAME=VALUE (repeatable) adds further string resources. The\n"
"    launcher icon is drawable/ic_launcher; --icon PNG replaces the built-in icon\n"
"    with the given PNG file (a missing file or a non-PNG is an error), and without\n"
"    it the built-in icon is used. Every resource id comes from the table\n"
"    itself, so the manifest cannot name one the table does not hold.\n"
"  Keys are read as PEM or DER: PKCS#8, PKCS#1 (RSA) or SEC1 (EC P-256) private\n"
    "  keys (unencrypted) and X.509 certificates, so anything openssl/keytool wrote\n"
    "  can be used directly.\n"
    "  build-apk re-verifies the APK in memory before writing it (--no-verify skips that).\n"
    "  Signing schemes default to v1+v2+v3 (full triple sign, user decision\n"
    "  2026-12-15; each scheme carries its own certificate + signature copy);\n"
    "  --sign-schemes overrides with a subset, and a subset missing a scheme some device in\n"
    "  the minSdk range requires is refused. android:debuggable is false in the\n"
    "  manifest unless --debuggable is given, so a release build is never debuggable."
    "  --soname NAME   DT_SONAME for the shared object (default: the output file name);\n"
    "                 for build-apk with .ast input, the library's DT_SONAME\n"
"  --bounds-check  trap on out-of-bounds array indexes at run time (off by default):\n"
"                 every dynamic index into a fixed-size array is compared against the\n"
"                 array's length and raises BRK #1 (SIGTRAP) when it is out of range.\n"
"                 Constant indexes are still rejected at compile time either way.\n"
"  --daemon / --no-daemon  route `aster build` through the daemon (`aster serve`,\n"
"                 opt-in: ASTER_DAEMON=1). The daemon only accelerates: any\n"
"                 daemon failure falls back to a cold build, and `aster serve\n"
"                 stop` / `aster serve status` manage it per project.\n"
"  --decl-invalidation  decide per-TU reuse from declaration content hashes\n"
"                 instead of whole-file hashes (comment edits recompile\n"
"                 nothing; a method-body edit recompiles only its defining\n"
"                 TU and direct callers). On by default (since the user\n"
"                 decision of 2026-11-27); --no-decl-invalidation opts out\n"
"                 to the file-hash path. The index lives in\n"
"                 build/.cache/decl-index.json and is never a correctness\n"
"                 input — any doubt falls back to the file-hash path.\n"
"  --registry-sharing  reuse one built declaration registry across the\n"
"                 build's TUs instead of rebuilding it per TU\n"
"                 (on by default; --no-registry-sharing opts out). Serial,\n"
"                 parallel and daemon builds all share it inside the\n"
"                 build's worker process; the daemon also keeps the\n"
"                 built table for the next request with the same\n"
"                 program. --no-registry-sharing always\n"
"                 wins and is the permanent escape hatch back to\n"
"                 per-TU registration.\n"
"  --timeout SECONDS  how long `aster run`/`aster test` wait for the child before\n"
"                 killing it (SIGTERM, then SIGKILL after 5s): default 60, 0 disables;\n"
"                 --timeout wins over $ASTER_RUN_TIMEOUT.\n"
"  --max-nesting-depth N  parser nesting cap (default 256, like Clang's\n"
"                 -fbracket-depth; 16..2048): how deep parentheses, nested\n"
"                 `if` and nested expressions may nest before the compiler\n"
"                 refuses the input with a diagnostic instead of dying on\n"
"                 the C stack. Accepted by build-obj/build-elf/build-pie/\n"
"                 build-so/build-apk/build-cn-obj/build/run/test.\n"
"  --max-lowering-depth N  sema/codegen/lowering walk cap (default 2048,\n"
"                 64..3072); the effective cap is max(N, --max-nesting-depth),\n"
"                 so a tree the parser accepted is never refused by a later\n"
"                 walk. `aster build`/`run`/`test` record both caps in the\n"
"                 object-cache key, so a cached object is never reused\n"
"                 across different caps.\n"
"  @embed(\"PATH\")   the address of a file's bytes, which the compiler reads and puts\n"
"                 in rodata; @embed_len(\"PATH\") is how many bytes there are. PATH is\n"
"                 relative to the source file's own directory, or to --embed-dir DIR\n"
"                 when given. The same file embedded twice is embedded once.\n"
"  include \"PATH\"; another file's declarations, brought into this one. PATH is\n"
"                 relative to the file that writes it, or to --include-dir DIR.\n"
"                 Declarations only: a body and an initializer stay in the file\n"
"                 that owns them, so the declaration cannot drift from it.\n"
    "  --needed LIB    add DT_NEEDED LIB (repeatable) so the loader loads that .so first\n"
    "  build-apk emits a self-contained, signed NativeActivity APK with NO external\n"
    "  toolchain (aapt/d8/jarsigner/keytool/apksigner are not invoked); --libname defaults to the\n"
    "  output file base name; the v2 signature lives in an APK Signing Block (P2.1)\n"
    "  build-apk accepts .ast directly (compiled with the build-so pipeline first) — the\n"
    "    .so remains a first-class artifact: build-so it yourself, or pass --emit-so\n";
// ===================== Aster APK packager (Phase 1) =====================
// Self-contained APK v1 (JAR) signing for NativeActivity apps built by Aster.
// No external toolchain (aapt / d8 / jarsigner / keytool / openssl) is invoked:
// every byte of the APK is emitted by hand below.
// Modules: CRC32, SHA-256, bignum mod-exp (Knuth Algo D), RSA PKCS#1 v1.5,
//          DER + PKCS#7 SignedData, store-method ZIP, binary AXML manifest.

static std::string b64(const std::vector<uint8_t>& d) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((d.size() + 2) / 3 * 4);
    for (size_t i = 0; i < d.size(); i += 3) {
        // A trailing group of one or two bytes still has to be emitted; dropping
        // it silently would truncate the DER (and only show up when something
        // else tries to read the file back).
        const bool has1 = i + 1 < d.size(), has2 = i + 2 < d.size();
        const uint32_t v = (uint32_t)d[i] << 16
                         | (has1 ? (uint32_t)d[i + 1] << 8 : 0u)
                         | (has2 ? (uint32_t)d[i + 2]      : 0u);
        o.push_back(t[(v >> 18) & 63]);
        o.push_back(t[(v >> 12) & 63]);
        o.push_back(has1 ? t[(v >> 6) & 63] : '=');
        o.push_back(has2 ? t[v & 63] : '=');
    }
    return o;
}
static std::vector<uint8_t> concat(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    std::vector<uint8_t> o; o.reserve(a.size() + b.size());
    o.insert(o.end(), a.begin(), a.end()); o.insert(o.end(), b.begin(), b.end()); return o;
}

// ---------------------------------------------------------------- CRC32
static uint32_t crc32(const uint8_t* p, size_t n) {
    // Slicing-by-8 (2026-12-19 energy3; same construction as
    // the binding zip reader): the byte-at-a-time loop ran
    // over every packaged entry on cold/change builds.
    static const std::array<std::array<uint32_t, 256>, 8> tab = [] {
        std::array<std::array<uint32_t, 256>, 8> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[0][i] = c;
        }
        for (int k = 1; k < 8; ++k)
            for (uint32_t i = 0; i < 256; ++i)
                t[size_t(k)][i] = (t[size_t(k - 1)][i] >> 8) ^
                                  t[0][t[size_t(k - 1)][i] & 0xFF];
        return t;
    }();
    auto rd32 = [](const uint8_t* q) {
        return uint32_t(q[0]) | (uint32_t(q[1]) << 8) |
               (uint32_t(q[2]) << 16) | (uint32_t(q[3]) << 24);
    };
    uint32_t c = 0xFFFFFFFFu;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint32_t lo = c ^ rd32(p + i);
        uint32_t hi = rd32(p + i + 4);
        c = tab[7][lo & 0xFF] ^ tab[6][(lo >> 8) & 0xFF] ^
            tab[5][(lo >> 16) & 0xFF] ^ tab[4][lo >> 24] ^
            tab[3][hi & 0xFF] ^ tab[2][(hi >> 8) & 0xFF] ^
            tab[1][(hi >> 16) & 0xFF] ^ tab[0][hi >> 24];
    }
    for (; i < n; ++i) c = tab[0][(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------- SHA-256
struct SHA256 {
    uint32_t h[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
    uint64_t len = 0; uint8_t buf[64]; int blen = 0;
    // Block compression is the binding module's (2026-12-19
    // energy3): SHA-NI where available instead of this
    // struct's former scalar rounds, which hashed every
    // package-cache payload and entry digest at ~150 MB/s
    // on cold/change builds. Digests are identical;
    // ASTER_SHA256_SCALAR=1 still forces the scalar path.
    void block(const uint8_t* src) {
        binding::detail::sha256Compress(h, src, 1);
    }
    void upd(const uint8_t* p, size_t n) {
        // Block-at-a-time (2026-12-15 cache phase 2): the cache
        // hashes tens of MB of payloads per hot build; the old
        // byte-at-a-time loop dominated several stage timings.
        len += n;
        if (blen) {
            size_t take = 64 - (size_t)blen;
            if (take > n) take = n;
            std::memcpy(buf + blen, p, take);
            blen += (int)take; p += take; n -= take;
            if (blen == 64) { block(buf); blen = 0; }
        }
        if (n >= 64) {
            size_t blocks = n / 64;
            binding::detail::sha256Compress(h, p, blocks);
            p += blocks * 64; n -= blocks * 64;
        }
        if (n) { std::memcpy(buf, p, n); blen = (int)n; }
    }
    std::vector<uint8_t> fin() {
        uint64_t bits = len * 8; uint8_t pad = (len % 64 < 56) ? 56 - (uint8_t)(len % 64) : 120 - (uint8_t)(len % 64);
        uint8_t z = 0x80; upd(&z, 1); uint8_t zero = 0; for (uint8_t i = 0; i < pad - 1; ++i) upd(&zero, 1);
        for (int i = 7; i >= 0; --i) { uint8_t b = (bits >> (i*8)) & 0xFF; upd(&b, 1); }
        std::vector<uint8_t> o;
        for (int i = 0; i < 8; ++i) for (int j = 3; j >= 0; --j) o.push_back((h[i] >> (j*8)) & 0xFF);
        return o;
    }
};

// ---------------------------------------------------------------- BigInt (base 2^32, LE)
struct Big {
    std::vector<uint32_t> v;
    Big() { v = {0}; }
    Big(std::vector<uint32_t> w) : v(std::move(w)) { trim(); }
    void trim() { while (v.size() > 1 && v.back() == 0) v.pop_back(); if (v.empty()) v = {0}; }
    static Big fromBE(const uint8_t* p, size_t n) {
        std::vector<uint32_t> w((n + 3) / 4, 0);
        for (size_t i = 0; i < n; ++i) w[(n - 1 - i) / 4] |= (uint32_t)p[i] << (8 * ((n - 1 - i) % 4));
        Big b; b.v = w; b.trim(); return b;
    }
    std::vector<uint8_t> toBE() const {
        size_t n = v.size() * 4; std::vector<uint8_t> o(n, 0);
        for (size_t i = 0; i < n; ++i) o[n - 1 - i] = (v[i / 4] >> (8 * (i % 4))) & 0xFF;
        size_t z = 0; while (z < o.size() - 1 && o[z] == 0) ++z;
        return std::vector<uint8_t>(o.begin() + z, o.end());
    }
};
static int cmp(const Big& a, const Big& b) {
    if (a.v.size() != b.v.size()) return a.v.size() < b.v.size() ? -1 : 1;
    for (int i = (int)a.v.size() - 1; i >= 0; --i) if (a.v[i] != b.v[i]) return a.v[i] < b.v[i] ? -1 : 1;
    return 0;
}
[[maybe_unused]] static Big add(const Big& a, const Big& b) {
    std::vector<uint32_t> w; uint64_t c = 0; size_t n = std::max(a.v.size(), b.v.size());
    for (size_t i = 0; i < n || c; ++i) { uint64_t s = c + (i < a.v.size()?a.v[i]:0) + (i < b.v.size()?b.v[i]:0); w.push_back((uint32_t)s); c = s >> 32; }
    Big r; r.v = w; r.trim(); return r;
}
[[maybe_unused]] static Big sub(const Big& a, const Big& b) {
    std::vector<uint32_t> w; int64_t c = 0;
    for (size_t i = 0; i < a.v.size(); ++i) { int64_t s = (int64_t)a.v[i] - (i < b.v.size()?(int64_t)b.v[i]:0) - c; if (s < 0) { s += (1LL<<32); c = 1; } else c = 0; w.push_back((uint32_t)s); }
    Big r; r.v = w; r.trim(); return r;
}
static Big mul(const Big& a, const Big& b) {
    std::vector<uint32_t> w(a.v.size() + b.v.size(), 0);
    for (size_t i = 0; i < a.v.size(); ++i) { uint64_t c = 0; for (size_t j = 0; j < b.v.size() || c; ++j) { uint64_t s = (uint64_t)w[i+j] + (uint64_t)a.v[i] * (j < b.v.size()?b.v[j]:0) + c; w[i+j]=(uint32_t)s; c = s >> 32; } }
    Big r; r.v = w; r.trim(); return r;
}
// Knuth Algorithm D (base 2^32)
static std::pair<Big,Big> divmod(const Big& A, const Big& B) {
    if (cmp(B, Big()) == 0) return {Big(), Big()};
    if (cmp(A, B) < 0) return {Big(), A};
    // A one-limb divisor is the common case in prime trial division and was
    // the one Knuth's loop could not express: v.v[n-2] read v.v[-1] (ASan).
    if (B.v.size() == 1) {
        const uint64_t d = B.v[0];
        std::vector<uint32_t> qv(A.v.size(), 0);
        uint64_t rem = 0;
        for (int i = (int)A.v.size() - 1; i >= 0; --i) {
            const uint64_t cur = (rem << 32) | A.v[i];
            qv[(size_t)i] = (uint32_t)(cur / d);
            rem = cur % d;
        }
        Big q; q.v = qv; q.trim();
        Big r; r.v = {(uint32_t)rem}; r.trim();
        return {q, r};
    }
    size_t n = B.v.size(), m = A.v.size() - n;
    uint32_t shift = 0; { uint32_t hi = B.v.back(); while (!(hi & 0x80000000u)) { hi <<= 1; ++shift; } }
    auto shl = [&](const Big& x) -> Big {
        std::vector<uint32_t> w; w.reserve(x.v.size() + 1);
        uint64_t c = 0;
        for (size_t i = 0; i < x.v.size(); ++i) { uint64_t s = c + ((uint64_t)x.v[i] << shift); w.push_back((uint32_t)s); c = s >> 32; }
        w.push_back((uint32_t)c);
        Big r; r.v = w; r.trim(); return r;
    };
    Big u = shl(A), v = shl(B);
    u.v.push_back(0);
    std::vector<uint32_t> q(m + 1, 0);
    for (int j = (int)m; j >= 0; --j) {
        uint64_t num = ((uint64_t)u.v[j + n] << 32) | u.v[j + n - 1];
        uint64_t den = v.v[n - 1];
        uint64_t qhat = num / den, rhat = num % den;
        if (qhat >= (1ULL << 32)) { qhat = (1ULL << 32) - 1; rhat = num - qhat * den; }
        while (qhat * v.v[n - 2] > ((rhat << 32) | u.v[j + n - 2])) { --qhat; rhat += den; if (rhat >= (1ULL << 32)) break; }
        int64_t borrow = 0; uint64_t carry = 0;
        for (size_t i = 0; i < n; ++i) {
            uint64_t p = qhat * v.v[i] + carry; carry = p >> 32;
            int64_t subv = (int64_t)u.v[j + i] - (int64_t)(p & 0xFFFFFFFFu) - borrow;
            if (subv < 0) { subv += (1LL<<32); borrow = 1; } else borrow = 0;
            u.v[j + i] = (uint32_t)subv;
        }
        int64_t sb = (int64_t)u.v[j + n] - (int64_t)carry - borrow; u.v[j + n] = (uint32_t)sb;
        if (sb < 0) { --qhat; uint64_t c2 = 0; for (size_t i = 0; i < n; ++i) { c2 += (uint64_t)u.v[j + i] + v.v[i]; u.v[j + i] = (uint32_t)c2; c2 >>= 32; } u.v[j + n] += (uint32_t)c2; }
        q[j] = (uint32_t)qhat;
    }
    std::vector<uint32_t> rlimbs(n, 0); for (size_t i = 0; i < n; ++i) rlimbs[i] = u.v[i];
    std::vector<uint32_t> w = rlimbs;
    // shift == 0 is already normalized; shifting by 32 would be undefined.
    if (shift != 0) {
        for (size_t i = 0; i < w.size(); ++i) {
            uint32_t low = w[i] >> shift;
            uint32_t fromHigh = (i + 1 < w.size()) ? (w[i + 1] & ((1u << shift) - 1)) : 0;
            w[i] = low | (fromHigh << (32 - shift));
        }
    }
    Big r; r.v = w; r.trim();
    std::vector<uint32_t> qw(q.begin(), q.end()); Big qq; qq.v = qw; qq.trim();
    return {qq, r};
}
static Big mod(const Big& a, const Big& m) { return divmod(a, m).second; }
// Halving a nonnegative BigInt. This is only "divide by two", but modExp does
// it once per exponent bit, so it sits in the hot path of every RSA operation
// and of prime search: going through Knuth Algorithm D here costs more than
// the modular multiply it is paired with.
static Big halve(const Big& a) {
    std::vector<uint32_t> w(a.v.size(), 0);
    for (size_t i = 0; i + 1 < a.v.size(); ++i) w[i] = (a.v[i] >> 1) | (a.v[i + 1] << 31);
    w[a.v.size() - 1] = a.v[a.v.size() - 1] >> 1;
    Big r; r.v = w; r.trim(); return r;
}
// Montgomery multiplication (2026-12-16): RSA signing and
// verification spent most of their time in Knuth division
// inside mod(mul(...), m) -- one division per multiply.
// Montgomery REDC replaces the division with a multiply by
// the modulus, exact same residues, so signatures are
// byte-identical. a, b must be residues (< m), m odd.
static uint32_t montMinv(uint32_t m0) {
    // -m^{-1} mod 2^32 by Newton iteration (m0 odd).
    uint32_t inv = 1;
    for (int i = 0; i < 5; ++i) inv = inv * (2 - m0 * inv);
    return 0 - inv;
}
static Big montMul(const Big& a, const Big& b, const Big& m,
                   uint32_t minv) {
    const size_t n = m.v.size();
    std::vector<uint32_t> t(2 * n + 2, 0);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t ai = i < a.v.size() ? a.v[i] : 0;
        if (!ai) continue;
        uint64_t carry = 0;
        for (size_t j = 0; j < n; ++j) {
            const uint64_t cur = (uint64_t)t[i + j] +
                (uint64_t)ai * (j < b.v.size() ? b.v[j] : 0) + carry;
            t[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        size_t k = i + n;
        while (carry) {
            const uint64_t cur = (uint64_t)t[k] + carry;
            t[k] = (uint32_t)cur;
            carry = cur >> 32;
            ++k;
        }
    }
    for (size_t i = 0; i < n; ++i) {
        const uint32_t u = t[i] * minv;
        if (!u) continue;
        uint64_t carry = 0;
        for (size_t j = 0; j < n; ++j) {
            const uint64_t cur = (uint64_t)t[i + j] +
                (uint64_t)u * m.v[j] + carry;
            t[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        size_t k = i + n;
        while (carry) {
            const uint64_t cur = (uint64_t)t[k] + carry;
            t[k] = (uint32_t)cur;
            carry = cur >> 32;
            ++k;
        }
    }
    Big r;
    r.v.assign(t.begin() + (long)n, t.begin() + (long)(2 * n + 1));
    r.trim();
    if (cmp(r, m) >= 0) r = sub(r, m);
    return r;
}
static Big modExp(const Big& base, const Big& exp, const Big& m) {
    // v0.23.61-dev: a zero modulus would divide by zero inside divmod, and an
    // attacker-supplied key with a huge modulus/exponent would otherwise turn
    // verify-apk into a memory/CPU sink. RSA-8192 is the largest key Aster
    // accepts, so anything much wider than that is rejected here as well.
    if (cmp(m, Big()) == 0) throw Error("modular exponentiation with a zero modulus");
    if (m.v.size() > 512 || exp.v.size() > 512)
        throw Error("modular exponentiation operand is too large");
    if (cmp(m, Big(std::vector<uint32_t>{1})) == 0) return Big();
    if ((m.v[0] & 1u) == 0) {
        // Even modulus: Montgomery needs an odd modulus;
        // keep the schoolbook path (no caller signs with an
        // even modulus, but modExp stays total).
        Big result; result.v = {1}; Big b = mod(base, m), e = exp;
        while (cmp(e, Big()) > 0) {
            if (e.v[0] & 1) result = mod(mul(result, b), m);
            e = halve(e);
            if (cmp(e, Big()) > 0) b = mod(mul(b, b), m);
        }
        return result;
    }
    const size_t n = m.v.size();
    const uint32_t minv = montMinv(m.v[0]);
    // R = 2^(32n); R^2 mod m converts into Montgomery form.
    Big r2;
    r2.v.assign(2 * n + 1, 0);
    r2.v[2 * n] = 1;
    r2 = mod(r2, m);
    const Big one(std::vector<uint32_t>{1});
    Big result = montMul(one, r2, m, minv);
    const Big b = montMul(mod(base, m), r2, m, minv);
    // Square-and-multiply from the top exponent bit.
    int topBit = -1;
    for (size_t i = exp.v.size(); i-- > 0 && topBit < 0;)
        for (int bit = 31; bit >= 0; --bit)
            if ((exp.v[i] >> bit) & 1u) {
                topBit = (int)(i * 32) + bit;
                break;
            }
    for (int bit = topBit; bit >= 0; --bit) {
        result = montMul(result, result, m, minv);
        if ((exp.v[size_t(bit) / 32] >> (bit % 32)) & 1u)
            result = montMul(result, b, m, minv);
    }
    return montMul(result, one, m, minv);
}
// ---------------------------------------------------------------- signing keys
// Up to v0.23.3 every APK Aster produced was signed with one RSA-2048 key
// compiled into the binary, so all Aster-built APKs in the world shared a
// signature and any Aster user could sign a replacement for anybody's app.
// From v0.23.4 the key is data, not a constant: it is either loaded from a
// developer-supplied PEM/DER file (release) or generated once and cached per
// project (debug). Nothing downstream is allowed to assume a particular key.

static Big bigFromBE(const std::vector<uint8_t>& b) { return Big::fromBE(b.data(), b.size()); }
// Render to exactly k bytes, left-padding. toBE() strips leading zero bytes,
// which is right for a minimal integer encoding but wrong wherever the width
// is part of the format (PKCS#1 block size, signature length).
static std::vector<uint8_t> bigToFixedBE(const Big& a, size_t k) {
    std::vector<uint8_t> s = a.toBE();
    if (s.size() > k) throw Error("internal: integer wider than " + std::to_string(k) + " bytes");
    if (s.size() < k) s.insert(s.begin(), k - s.size(), 0x00);
    return s;
}

// DigestInfo prefix for SHA-256 (PKCS#1 v1.5); shared by signing and verifying
// so the two can never drift apart.
static const uint8_t kSha256DigestInfo[] = {
    0x30,0x31,0x30,0x0d,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20
};

// Packaging-side parallelism (2026-12-16 change-parallel):
// independent halves of a signature / deflate trial run on a
// second thread; results are byte-identical for any thread
// count (deterministic PKCS#1 v1.5, same trial selection).
// ASTER_T_JOBS=1 (the build-t-apk serial control) keeps the
// single-thread shape here too.
static bool pkgParallel() {
    static const bool on = [] {
        if (const char* e = std::getenv("ASTER_T_JOBS")) {
            if (std::atoi(e) <= 1) return false;
        }
        return std::thread::hardware_concurrency() > 1;
    }();
    return on;
}

// ---------------------------------------------------------------- RSA PKCS#1 v1.5 sign (private exponent D)
static std::vector<uint8_t> rsaSign(const std::vector<uint8_t>& hash, const SigningKey& key) {
    Big N = bigFromBE(key.n);
    Big D = bigFromBE(key.d);
    size_t k = N.toBE().size();
    size_t tlen = sizeof(kSha256DigestInfo) + hash.size();
    if (k < tlen + 11) throw Error("signing key is too small for a PKCS#1 v1.5 SHA-256 signature");
    std::vector<uint8_t> em(k, 0xFF);
    em[0] = 0x00; em[1] = 0x01; em[k - tlen - 1] = 0x00;
    size_t p = k - tlen;
    memcpy(&em[p], kSha256DigestInfo, sizeof(kSha256DigestInfo));
    memcpy(&em[p + sizeof(kSha256DigestInfo)], hash.data(), hash.size());
    Big mm = Big::fromBE(em.data(), em.size());
    // RSA CRT (phase 2): with p/q/dp/dq/qinv present (the debug
    // key and any full PKCS#1 private key), two half-size
    // exponentiations replace the full-size one (~4x less work;
    // signing was most of the packaging stage). The result is
    // the same integer modExp(mm, D, N) returns; buildApk's
    // self-verification checks every signature regardless.
    Big s;
    bool crt = !key.p.empty() && !key.q.empty() && !key.dp.empty() &&
               !key.dq.empty() && !key.qinv.empty();
    if (crt) {
        Big P = bigFromBE(key.p), Q = bigFromBE(key.q);
        // The two half-size exponentiations are independent;
        // run them concurrently (same integers either way).
        Big m1, m2;
        std::exception_ptr crtError;
        std::thread crtWorker;
        bool crtSpawned = false;
        if (pkgParallel()) {
            try {
                crtWorker = std::thread([&] {
                    try {
                        m2 = modExp(mod(mm, Q),
                                    bigFromBE(key.dq), Q);
                    } catch (...) {
                        crtError = std::current_exception();
                    }
                });
                crtSpawned = true;
            } catch (...) {
                crtSpawned = false;
            }
        }
        m1 = modExp(mod(mm, P), bigFromBE(key.dp), P);
        if (crtSpawned) {
            crtWorker.join();
            if (crtError) std::rethrow_exception(crtError);
        } else {
            m2 = modExp(mod(mm, Q), bigFromBE(key.dq), Q);
        }
        // h = qinv * (m1 - m2) mod p, with m2 reduced mod p first
        // so the subtraction stays nonnegative.
        Big m2p = mod(m2, P);
        Big diff = cmp(m1, m2p) >= 0 ? sub(m1, m2p)
                                      : sub(add(m1, P), m2p);
        Big h = mod(mul(bigFromBE(key.qinv), diff), P);
        s = add(m2, mul(h, Q));
    } else {
        s = modExp(mm, D, N);
    }
    std::vector<uint8_t> sig = s.toBE();
    // PKCS#1 v1.5 signatures are fixed-width: exactly k (the modulus size in
    // bytes), left zero-padded. A bare BigInt rendering strips leading zero
    // bytes, so whenever the signature integer's top byte(s) are zero (~1/256
    // of all signatures) the embedded signature came out shorter than the
    // modulus and every PKCS#7 verifier (openssl, Android's package verifier)
    // rejects the APK with "wrong signature length". Pad to k.
    if (sig.size() < k) sig.insert(sig.begin(), k - sig.size(), 0x00);
    return sig;
}

// ---------------------------------------------------------------- RSA PKCS#1 v1.5 verify (public exponent)
// Recomputes the whole EMSA-PKCS1-v1_5 block from the hash and compares, rather
// than only looking for the digest at the end: a verifier that tolerates a
// malformed padding block accepts forgeries.
static bool rsaVerify(const std::vector<uint8_t>& hash, const std::vector<uint8_t>& sig,
                      const std::vector<uint8_t>& nBytes, const std::vector<uint8_t>& eBytes) {
    if (nBytes.empty() || eBytes.empty()) return false;
    Big N = bigFromBE(nBytes), E = bigFromBE(eBytes);
    const size_t k = N.toBE().size();
    if (sig.size() != k) return false;                 // a v1.5 signature is exactly k bytes
    if (cmp(bigFromBE(sig), N) >= 0) return false;     // s must be a residue mod n
    const size_t tlen = sizeof(kSha256DigestInfo) + hash.size();
    if (k < tlen + 11) return false;
    std::vector<uint8_t> want(k, 0xFF);
    want[0] = 0x00; want[1] = 0x01; want[k - tlen - 1] = 0x00;
    size_t p = k - tlen;
    memcpy(&want[p], kSha256DigestInfo, sizeof(kSha256DigestInfo));
    memcpy(&want[p + sizeof(kSha256DigestInfo)], hash.data(), hash.size());
    const std::vector<uint8_t> got = bigToFixedBE(modExp(bigFromBE(sig), E, N), k);
    uint8_t diff = 0;
    for (size_t i = 0; i < k; ++i) diff = (uint8_t)(diff | (got[i] ^ want[i]));
    return diff == 0;
}

// ---------------------------------------------------------------- DER helpers
static std::vector<uint8_t> derLen(size_t n) {
    if (n < 0x80) return {(uint8_t)n};
    std::vector<uint8_t> b; while (n) { b.insert(b.begin(), (uint8_t)(n & 0xFF)); n >>= 8; }
    std::vector<uint8_t> o; o.push_back((uint8_t)(0x80 | b.size())); o.insert(o.end(), b.begin(), b.end()); return o;
}
static std::vector<uint8_t> derWrap(uint8_t tag, const std::vector<uint8_t>& c) {
    auto l = derLen(c.size()); std::vector<uint8_t> o; o.push_back(tag); o.insert(o.end(), l.begin(), l.end()); o.insert(o.end(), c.begin(), c.end()); return o;
}
static void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
}
static void put32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x & 0xFF)); v.push_back((uint8_t)((x >> 8) & 0xFF));
    v.push_back((uint8_t)((x >> 16) & 0xFF)); v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static std::vector<uint8_t> derSeq(const std::vector<uint8_t>& c) { return derWrap(0x30, c); }
static std::vector<uint8_t> derSet(const std::vector<uint8_t>& c) { return derWrap(0x31, c); }
static std::vector<uint8_t> derOctet(const std::vector<uint8_t>& c) { return derWrap(0x04, c); }
static std::vector<uint8_t> derOID(const std::vector<uint8_t>& oid) { return derWrap(0x06, oid); }
static std::vector<uint8_t> derInt(const std::vector<uint8_t>& b) { std::vector<uint8_t> bb = b; if (!bb.empty() && (bb[0] & 0x80)) bb.insert(bb.begin(), 0x00); return derWrap(0x02, bb); }
// ---------------------------------------------------------------- minimal DER reader
// Enough structure to lift fields out of a certificate or a PKCS#7 blob. Tag,
// header offset and length only: contents are never re-encoded, because DER
// SET OF ordering and length re-computation are where hand-rolled re-encoders
// break. Verifiers here always hash the original bytes.
struct DerNode { uint8_t tag = 0; size_t pos = 0, hdr = 0, len = 0; };
static bool derAt(const std::vector<uint8_t>& b, size_t p, DerNode& d) {
    if (p + 2 > b.size()) return false;
    d.pos = p; d.tag = b[p];
    size_t q = p + 1;
    if (b[q] & 0x80) {
        unsigned n = unsigned(b[q] & 0x7fu);
        if (n == 0 || n > 4 || q + 1 + n > b.size()) return false;
        uint64_t l = 0;
        for (unsigned i = 0; i < n; ++i) l = (l << 8) | b[q + 1 + i];
        q += 1 + n;
        if (l > (uint64_t)b.size()) return false;
        d.len = (size_t)l;
    } else { d.len = b[q]; q += 1; }
    d.hdr = q;
    return d.hdr + d.len <= b.size();
}
// The node's full encoding, tag and length included.
static std::vector<uint8_t> derSlice(const std::vector<uint8_t>& b, const DerNode& d) {
    return std::vector<uint8_t>(b.begin() + (long)d.pos, b.begin() + (long)(d.hdr + d.len));
}
// The immediate children of a constructed node.
static std::vector<DerNode> derChildren(const std::vector<uint8_t>& b, const DerNode& d) {
    std::vector<DerNode> out;
    size_t p = d.hdr, end = d.hdr + d.len;
    while (p + 2 <= end) {
        DerNode c;
        if (!derAt(b, p, c)) break;
        out.push_back(c);
        p = c.hdr + c.len;
    }
    return out;
}

// --- certificate fields, read out of the DER rather than assumed
// The v1 (PKCS#7) signature identifies its signer by issuer + serial number, so
// both have to come from the certificate actually in use. Hardcoding them was
// only possible while there was exactly one certificate.
static std::vector<uint8_t> certSubjectPublicKeyInfo(const std::vector<uint8_t>& cert) {
    DerNode certSeq, tbs;
    if (!derAt(cert, 0, certSeq) || certSeq.tag != 0x30 || !derAt(cert, certSeq.hdr, tbs) || tbs.tag != 0x30)
        throw Error("certificate is not a DER SEQUENCE of tbsCertificate");
    for (const DerNode& el : derChildren(cert, tbs)) {
        // SubjectPublicKeyInfo is the only tbsCertificate child that is a
        // SEQUENCE whose first child is a SEQUENCE (AlgorithmIdentifier) and
        // whose second is a BIT STRING. version is a context tag, serial an
        // INTEGER, issuer/subject hold SETs, validity holds UTCTimes.
        if (el.tag != 0x30) continue;
        std::vector<DerNode> kids = derChildren(cert, el);
        if (kids.size() == 2 && kids[0].tag == 0x30 && kids[1].tag == 0x03) return derSlice(cert, el);
    }
    throw Error("cannot find SubjectPublicKeyInfo in the certificate");
}
static void certIdentity(const std::vector<uint8_t>& cert, std::vector<uint8_t>& serial,
                         std::vector<uint8_t>& issuer, const std::string& what) {
    DerNode certSeq, tbs;
    if (!derAt(cert, 0, certSeq) || certSeq.tag != 0x30 || !derAt(cert, certSeq.hdr, tbs) || tbs.tag != 0x30)
        throw Error(what + " is not a DER SEQUENCE of tbsCertificate");
    std::vector<DerNode> kids = derChildren(cert, tbs);
    size_t i = 0;
    if (!kids.empty() && kids[i].tag == 0xA0) ++i;                 // [0] version, optional
    if (i >= kids.size() || kids[i].tag != 0x02) throw Error(what + ": no serialNumber");
    // The value bytes only: callers re-wrap them with derInt().
    serial.assign(cert.begin() + (long)kids[i].hdr, cert.begin() + (long)(kids[i].hdr + kids[i].len));
    ++i;
    if (i >= kids.size() || kids[i].tag != 0x30) throw Error(what + ": no signature algorithm");
    ++i;                                                            // signature AlgorithmIdentifier
    if (i >= kids.size() || kids[i].tag != 0x30) throw Error(what + ": no issuer Name");
    issuer = derSlice(cert, kids[i]);
}
// A DER INTEGER carries a leading 0x00 whenever the top bit of the value is
// set, so the same modulus is 256 bytes in a PKCS#1 key and 257 inside a
// certificate. Everything that compares or hashes key material works on the
// minimal big-endian form.
static std::vector<uint8_t> minimalBE(const std::vector<uint8_t>& v) {
    size_t z = 0;
    while (z + 1 < v.size() && v[z] == 0) ++z;
    return std::vector<uint8_t>(v.begin() + (long)z, v.end());
}

static bool modInverse(const Big& aIn, const Big& m, Big& out);

// ---------------------------------------------------------------- EC P-256 (secp256r1)
// User decision 2026-12-16: EC P-256 replaces RSA-2048 as the generated
// signing key (still v1+v2+v3 full triple sign). ~128-bit security (vs
// ~112 for RSA-2048) and each scheme's certificate + signature copy shrinks
// by roughly 800 B. RSA keys remain readable (release keys, existing debug
// keys, explicit --key-bits 2048/3072/4096); only generation defaults to EC.
// Jacobian coordinates throughout: affine addition needs a modular inverse
// per step, which with this BigInt would make signing slower than RSA CRT.
// ECDSA nonces are RFC 6979 deterministic, so builds stay reproducible.
static Big bigFromHex(const char* hex) {
    std::vector<uint8_t> b;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
        auto nib = [](char c) -> uint8_t {
            return (uint8_t)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
        };
        b.push_back((uint8_t)((nib(hex[i]) << 4) | nib(hex[i + 1])));
    }
    return Big::fromBE(b.data(), b.size());
}
static const Big& ecP() { static const Big v = bigFromHex("ffffffff00000001000000000000000000000000ffffffffffffffffffffffff"); return v; }
static const Big& ecB() { static const Big v = bigFromHex("5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b"); return v; }
static const Big& ecGx() { static const Big v = bigFromHex("6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296"); return v; }
static const Big& ecGy() { static const Big v = bigFromHex("4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5"); return v; }
static const Big& ecN() { static const Big v = bigFromHex("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551"); return v; }
static Big addMod(const Big& a, const Big& b, const Big& m) {
    Big s = add(a, b);
    return cmp(s, m) >= 0 ? sub(s, m) : s;
}
static Big mulMod(const Big& a, const Big& b, const Big& m) { return mod(mul(a, b), m); }
// P-256 field arithmetic in Montgomery form on fixed
// 8-limb arrays (2026-12-16). The BigInt form allocated a
// vector per multiply and ran Knuth division per reduction:
// ~4,800 mulMods per scalar multiplication made EC signing
// ~8 ms and verification (two scalar multiplications per
// scheme) the largest remaining package-stage cost. The
// Jacobian formulas below are unchanged and Montgomery
// residues are exact, so signatures stay byte-identical;
// only the representation is cheaper. Values are kept in
// Montgomery form (x*R mod p, R = 2^256) throughout a
// scalar multiplication; conversion happens at the edges.
struct Fe { uint32_t v[8] = {}; };
static const Fe& feP() {
    static const Fe p = [] {
        Fe f;
        for (size_t i = 0; i < 8 && i < ecP().v.size(); ++i)
            f.v[i] = ecP().v[i];
        return f;
    }();
    return p;
}
#if !defined(__SIZEOF_INT128__)
static uint32_t feMinv() {
    static const uint32_t v = montMinv(feP().v[0]);
    return v;
}
#endif
static bool feIsZero(const Fe& a) {
    uint32_t any = 0;
    for (int i = 0; i < 8; ++i) any |= a.v[i];
    return any == 0;
}
static int feCmp(const Fe& a, const Fe& b) {
    for (int i = 7; i >= 0; --i)
        if (a.v[i] != b.v[i]) return a.v[i] < b.v[i] ? -1 : 1;
    return 0;
}
static Fe feAddRaw(const Fe& a, const Fe& b, uint32_t& carryOut) {
    Fe r;
    uint64_t carry = 0;
    for (int i = 0; i < 8; ++i) {
        const uint64_t cur = (uint64_t)a.v[i] + b.v[i] + carry;
        r.v[i] = (uint32_t)cur;
        carry = cur >> 32;
    }
    carryOut = (uint32_t)carry;
    return r;
}
static Fe feSubRaw(const Fe& a, const Fe& b) {
    Fe r;
    int64_t borrow = 0;
    for (int i = 0; i < 8; ++i) {
        const int64_t cur = (int64_t)a.v[i] - b.v[i] - borrow;
        r.v[i] = (uint32_t)cur;
        borrow = cur < 0 ? 1 : 0;
    }
    return r;
}
#if defined(__SIZEOF_INT128__)
__extension__ typedef unsigned __int128 FeU128;
// a, b in Montgomery form, both < p; result (a*b*R^-1) < p.
// 64-bit limbs internally (perf-energy5-joint): the same
// Montgomery reduction with R = 2^256, but 4x4 limb products
// instead of 8x8 -- ECDSA sign/verify (v1+v2+v3 signing plus
// the self-verify) is a per-change-build cost, and the
// residues are exact, so signatures stay byte-identical.
static Fe feMul(const Fe& a, const Fe& b) {
    const Fe& p = feP();
    uint64_t av[4], bv[4], pv[4];
    for (int i = 0; i < 4; ++i) {
        av[i] = (uint64_t)a.v[2 * i] |
                ((uint64_t)a.v[2 * i + 1] << 32);
        bv[i] = (uint64_t)b.v[2 * i] |
                ((uint64_t)b.v[2 * i + 1] << 32);
        pv[i] = (uint64_t)p.v[2 * i] |
                ((uint64_t)p.v[2 * i + 1] << 32);
    }
    uint64_t t[10] = {};
    for (int i = 0; i < 4; ++i) {
        if (!av[i]) continue;
        FeU128 carry = 0;
        for (int j = 0; j < 4; ++j) {
            const FeU128 cur =
                (FeU128)t[i + j] +
                (FeU128)av[i] * bv[j] + carry;
            t[i + j] = (uint64_t)cur;
            carry = cur >> 64;
        }
        int k = i + 4;
        while (carry) {
            const FeU128 cur =
                (FeU128)t[k] + carry;
            t[k] = (uint64_t)cur;
            carry = cur >> 64;
            ++k;
        }
    }
    // -p^-1 mod 2^64 by Newton iteration (p odd), computed
    // once; feMinv() above is the 32-bit form other callers
    // still use.
    static const uint64_t minv = [] {
        const Fe& pp = feP();
        const uint64_t p0 = (uint64_t)pp.v[0] |
                            ((uint64_t)pp.v[1] << 32);
        uint64_t inv = 1;
        for (int i = 0; i < 6; ++i) inv = inv * (2 - p0 * inv);
        return uint64_t(0) - inv;
    }();
    for (int i = 0; i < 4; ++i) {
        const uint64_t u = t[i] * minv;
        if (!u) continue;
        FeU128 carry = 0;
        for (int j = 0; j < 4; ++j) {
            const FeU128 cur =
                (FeU128)t[i + j] +
                (FeU128)u * pv[j] + carry;
            t[i + j] = (uint64_t)cur;
            carry = cur >> 64;
        }
        int k = i + 4;
        while (carry) {
            const FeU128 cur =
                (FeU128)t[k] + carry;
            t[k] = (uint64_t)cur;
            carry = cur >> 64;
            ++k;
        }
    }
    Fe r;
    for (int i = 0; i < 4; ++i) {
        r.v[2 * i] = (uint32_t)t[4 + i];
        r.v[2 * i + 1] = (uint32_t)(t[4 + i] >> 32);
    }
    if (t[8] || feCmp(r, p) >= 0) r = feSubRaw(r, p);
    return r;
}
#else
// a, b in Montgomery form, both < p; result (a*b*R^-1) < p.
static Fe feMul(const Fe& a, const Fe& b) {
    const Fe& p = feP();
    uint32_t t[18] = {};
    for (int i = 0; i < 8; ++i) {
        if (!a.v[i]) continue;
        uint64_t carry = 0;
        for (int j = 0; j < 8; ++j) {
            const uint64_t cur = (uint64_t)t[i + j] +
                (uint64_t)a.v[i] * b.v[j] + carry;
            t[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        int k = i + 8;
        while (carry) {
            const uint64_t cur = (uint64_t)t[k] + carry;
            t[k] = (uint32_t)cur;
            carry = cur >> 32;
            ++k;
        }
    }
    const uint32_t minv = feMinv();
    for (int i = 0; i < 8; ++i) {
        const uint32_t u = t[i] * minv;
        if (!u) continue;
        uint64_t carry = 0;
        for (int j = 0; j < 8; ++j) {
            const uint64_t cur = (uint64_t)t[i + j] +
                (uint64_t)u * p.v[j] + carry;
            t[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        int k = i + 8;
        while (carry) {
            const uint64_t cur = (uint64_t)t[k] + carry;
            t[k] = (uint32_t)cur;
            carry = cur >> 32;
            ++k;
        }
    }
    Fe r;
    for (int i = 0; i < 8; ++i) r.v[i] = t[8 + i];
    if (t[16] || feCmp(r, p) >= 0) r = feSubRaw(r, p);
    return r;
}
#endif
static Fe feToMont(const Fe& a) {
    // Multiply by R^2 mod p (precomputed once via BigInt).
    static const Fe r2 = [] {
        Big v;
        v.v.assign(17, 0);
        v.v[16] = 1;  // 2^512
        v = mod(v, ecP());
        Fe f;
        for (size_t i = 0; i < 8 && i < v.v.size(); ++i) f.v[i] = v.v[i];
        return f;
    }();
    return feMul(a, r2);
}
static Fe feFromMont(const Fe& a) {
    Fe one;
    one.v[0] = 1;
    return feMul(a, one);
}
static Fe feFromBig(const Big& a) {
    Fe f;
    for (size_t i = 0; i < 8 && i < a.v.size(); ++i) f.v[i] = a.v[i];
    return feToMont(f);
}
static Big feToBig(const Fe& a) {
    const Fe plain = feFromMont(a);
    Big r;
    r.v.assign(plain.v, plain.v + 8);
    r.trim();
    return r;
}
static Fe feSmall(uint32_t x) {
    // The Jacobian formulas use 1/2/3/4/8 constantly; cache
    // their Montgomery forms instead of converting per call.
    static const Fe c1 = feToMont(Fe{{1}});
    static const Fe c2 = feToMont(Fe{{2}});
    static const Fe c3 = feToMont(Fe{{3}});
    static const Fe c4 = feToMont(Fe{{4}});
    static const Fe c8 = feToMont(Fe{{8}});
    switch (x) {
        case 1: return c1;
        case 2: return c2;
        case 3: return c3;
        case 4: return c4;
        case 8: return c8;
        default: {
            Fe f;
            f.v[0] = x;
            return feToMont(f);
        }
    }
}
static Fe feAdd(const Fe& a, const Fe& b) {
    uint32_t carry = 0;
    Fe r = feAddRaw(a, b, carry);
    if (carry || feCmp(r, feP()) >= 0) r = feSubRaw(r, feP());
    return r;
}
static Fe feSub(const Fe& a, const Fe& b) {
    if (feCmp(a, b) >= 0) return feSubRaw(a, b);
    uint32_t carry = 0;
    return feSubRaw(feAddRaw(a, feP(), carry), b);
}
// Small multiples by addition (perf-energy7-joint): the
// Jacobian formulas multiply by 2/3/4/8 nine times per
// point operation; a full Montgomery multiply for a
// constant that is three additions is the largest single
// waste in ECDSA sign/verify. Residues are exact, so
// signatures stay byte-identical.
static Fe feMul2(const Fe& a) { return feAdd(a, a); }
static Fe feMul3(const Fe& a) { return feAdd(feMul2(a), a); }
static Fe feMul4(const Fe& a) { return feMul2(feMul2(a)); }
static Fe feMul8(const Fe& a) { return feMul2(feMul4(a)); }
struct EcJac { Fe x, y, z; bool inf = true; };
static EcJac ecDouble(const EcJac& P) {
    if (P.inf || feIsZero(P.y)) return EcJac();
    const Fe delta = feMul(P.z, P.z);
    const Fe gamma = feMul(P.y, P.y);
    const Fe beta = feMul(P.x, gamma);
    const Fe alpha = feMul3(
        feMul(feSub(P.x, delta), feAdd(P.x, delta)));
    EcJac R; R.inf = false;
    R.x = feSub(feMul(alpha, alpha), feMul8(beta));
    const Fe yz = feAdd(P.y, P.z);
    R.z = feSub(feSub(feMul(yz, yz), gamma), delta);
    R.y = feSub(feMul(alpha, feSub(feMul4(beta), R.x)),
                feMul8(feMul(gamma, gamma)));
    return R;
}
// Jacobian P + affine Q (mixed addition); Q in Montgomery form.
static EcJac ecAddAffineFe(const EcJac& P, const Fe& qx, const Fe& qy) {
    if (P.inf) {
        EcJac R; R.inf = false; R.x = qx; R.y = qy; R.z = feSmall(1);
        return R;
    }
    const Fe z1z1 = feMul(P.z, P.z);
    const Fe u2 = feMul(qx, z1z1);
    const Fe s2 = feMul(qy, feMul(P.z, z1z1));
    const Fe h = feSub(u2, P.x);
    if (feIsZero(h)) {
        if (feCmp(s2, P.y) == 0) return ecDouble(P);
        return EcJac();                                     // P + (-P)
    }
    const Fe hh = feMul(h, h);
    const Fe i = feMul4(hh);
    const Fe j = feMul(h, i);
    const Fe r = feMul2(feSub(s2, P.y));
    const Fe v = feMul(P.x, i);
    EcJac R; R.inf = false;
    R.x = feSub(feSub(feMul(r, r), j), feMul2(v));
    R.y = feSub(feMul(r, feSub(v, R.x)),
                feMul2(feMul(P.y, j)));
    R.z = feMul(feMul2(P.z), h);
    return R;
}
static bool ecToAffine(const EcJac& P, Big& x, Big& y) {
    if (P.inf) return false;
    Big zinv;
    if (!modInverse(feToBig(P.z), ecP(), zinv)) return false;
    const Fe zi = feFromBig(zinv);
    const Fe zinv2 = feMul(zi, zi);
    x = feToBig(feMul(P.x, zinv2));
    y = feToBig(feMul(P.y, feMul(zinv2, zi)));
    return true;
}
static EcJac ecScalarMult(const Big& k, const Big& qx, const Big& qy) {
    EcJac R;
    const Fe fx = feFromBig(qx), fy = feFromBig(qy);
    const std::vector<uint8_t> kb = k.toBE();
    for (size_t i = 0; i < kb.size() * 8; ++i) {
        R = ecDouble(R);
        if ((kb[i / 8] >> (7 - (i % 8))) & 1)
            R = ecAddAffineFe(R, fx, fy);
    }
    return R;
}
// u1*G + u2*Q by Shamir's trick (perf-energy7-joint):
// ECDSA verification ran two independent scalar
// multiplications (512 doublings) plus two affine
// conversions; sharing the doublings and converting once
// removes roughly a third of the point operations. The
// table is {G, Q, G+Q} in affine form; G+Q = infinity
// (Q = -G) makes the 11 entry a no-op, which is exactly
// what the sum requires. Result point is identical.
static EcJac ecDoubleScalarMult(const Big& u1, const Big& u2,
                                const Big& qx, const Big& qy) {
    const Fe gx = feFromBig(ecGx()), gy = feFromBig(ecGy());
    const Fe fx = feFromBig(qx), fy = feFromBig(qy);
    EcJac gJac; gJac.inf = false;
    gJac.x = gx; gJac.y = gy; gJac.z = feSmall(1);
    Big sumX, sumY;
    const bool haveSum =
        ecToAffine(ecAddAffineFe(gJac, fx, fy), sumX, sumY);
    const Fe sx = haveSum ? feFromBig(sumX) : Fe{};
    const Fe sy = haveSum ? feFromBig(sumY) : Fe{};
    const std::vector<uint8_t> b1 = u1.toBE(), b2 = u2.toBE();
    const size_t bits = std::max(b1.size(), b2.size()) * 8;
    auto bitOf = [](const std::vector<uint8_t>& b, size_t total,
                    size_t i) {
        const size_t skip = total - b.size() * 8;
        if (i < skip) return 0;
        const size_t j = i - skip;
        return (b[j / 8] >> (7 - (j % 8))) & 1;
    };
    EcJac R;
    for (size_t i = 0; i < bits; ++i) {
        R = ecDouble(R);
        const int sel = bitOf(b1, bits, i) * 2 +
                        bitOf(b2, bits, i);
        if (sel == 2) R = ecAddAffineFe(R, gx, gy);
        else if (sel == 1) R = ecAddAffineFe(R, fx, fy);
        else if (sel == 3 && haveSum)
            R = ecAddAffineFe(R, sx, sy);
    }
    return R;
}
static bool ecPointValid(const std::vector<uint8_t>& point) {
    if (point.size() != 65 || point[0] != 0x04) return false;
    const Big x = Big::fromBE(point.data() + 1, 32);
    const Big y = Big::fromBE(point.data() + 33, 32);
    if (cmp(x, ecP()) >= 0 || cmp(y, ecP()) >= 0) return false;
    // Curve equation in Montgomery form (perf-energy7-joint):
    // the BigInt form ran five Knuth divisions per verify.
    static const Fe bMont = feFromBig(ecB());
    const Fe fx = feFromBig(x), fy = feFromBig(y);
    const Fe lhs = feMul(fy, fy);
    const Fe rhs = feAdd(
        feSub(feMul(feMul(fx, fx), fx), feMul3(fx)), bMont);
    return feCmp(lhs, rhs) == 0;
}
static std::vector<uint8_t> ecPublicPoint(const std::vector<uint8_t>& priv) {
    Big x, y;
    if (!ecToAffine(ecScalarMult(bigFromBE(priv), ecGx(), ecGy()), x, y))
        throw Error("internal: EC public key derivation hit the point at infinity");
    std::vector<uint8_t> out{0x04};
    const std::vector<uint8_t> xb = bigToFixedBE(x, 32), yb = bigToFixedBE(y, 32);
    out.insert(out.end(), xb.begin(), xb.end());
    out.insert(out.end(), yb.begin(), yb.end());
    return out;
}
static std::vector<uint8_t> hmacSha256(const std::vector<uint8_t>& key,
                                       const std::vector<uint8_t>& msg) {
    std::vector<uint8_t> k = key;
    if (k.size() > 64) { SHA256 md; md.upd(k.data(), k.size()); k = md.fin(); }
    k.resize(64, 0);
    std::vector<uint8_t> inner(64), outer(64);
    for (int i = 0; i < 64; ++i) {
        inner[i] = (uint8_t)(k[i] ^ 0x36);
        outer[i] = (uint8_t)(k[i] ^ 0x5c);
    }
    SHA256 md; md.upd(inner.data(), inner.size()); md.upd(msg.data(), msg.size());
    const std::vector<uint8_t> ih = md.fin();
    SHA256 md2; md2.upd(outer.data(), outer.size()); md2.upd(ih.data(), ih.size());
    return md2.fin();
}
// ECDSA over a SHA-256 digest, DER SEQUENCE of (r, s) -- the encoding
// apksig/Android expect in v1 PKCS#7 and in the v2/v3 signature pairs
// (algorithm 0x0201, verified against apksigner output 2026-12-16).
static std::vector<uint8_t> ecdsaSign(const std::vector<uint8_t>& hash,
                                      const std::vector<uint8_t>& priv) {
    const Big d = bigFromBE(priv);
    const Big z = mod(bigFromBE(hash), ecN());
    // RFC 6979 deterministic nonce generation (HMAC-SHA256).
    const std::vector<uint8_t> bx = concat(bigToFixedBE(d, 32), bigToFixedBE(z, 32));
    std::vector<uint8_t> v(32, 0x01), k(32, 0x00);
    k = hmacSha256(k, concat(concat(v, std::vector<uint8_t>{0x00}), bx));
    v = hmacSha256(k, v);
    k = hmacSha256(k, concat(concat(v, std::vector<uint8_t>{0x01}), bx));
    v = hmacSha256(k, v);
    for (;;) {
        v = hmacSha256(k, v);
        const Big nonce = bigFromBE(v);
        if (cmp(nonce, Big()) > 0 && cmp(nonce, ecN()) < 0) {
            Big px, py;
            if (ecToAffine(ecScalarMult(nonce, ecGx(), ecGy()), px, py)) {
                const Big r = mod(px, ecN());
                Big nonceInv;
                if (cmp(r, Big()) != 0 && modInverse(nonce, ecN(), nonceInv)) {
                    Big s = mulMod(nonceInv, addMod(z, mulMod(r, d, ecN()), ecN()), ecN());
                    if (cmp(s, Big()) != 0) {
                        const Big halfN = halve(ecN());
                        if (cmp(s, halfN) > 0) s = sub(ecN(), s);   // low-s form
                        return derSeq(concat(derInt(r.toBE()), derInt(s.toBE())));
                    }
                }
            }
        }
        k = hmacSha256(k, concat(v, std::vector<uint8_t>{0x00}));
        v = hmacSha256(k, v);
    }
}
static bool ecdsaVerify(const std::vector<uint8_t>& hash,
                        const std::vector<uint8_t>& sig,
                        const std::vector<uint8_t>& point) {
    if (!ecPointValid(point)) return false;
    DerNode seq;
    if (!derAt(sig, 0, seq) || seq.tag != 0x30 || seq.hdr + seq.len != sig.size())
        return false;
    const std::vector<DerNode> kids = derChildren(sig, seq);
    if (kids.size() != 2 || kids[0].tag != 0x02 || kids[1].tag != 0x02) return false;
    auto intVal = [&](const DerNode& nd) {
        return bigFromBE(minimalBE(std::vector<uint8_t>(
            sig.begin() + (long)nd.hdr, sig.begin() + (long)(nd.hdr + nd.len))));
    };
    const Big r = intVal(kids[0]), s = intVal(kids[1]);
    if (cmp(r, Big()) <= 0 || cmp(r, ecN()) >= 0 ||
        cmp(s, Big()) <= 0 || cmp(s, ecN()) >= 0) return false;
    Big w;
    if (!modInverse(s, ecN(), w)) return false;
    const Big z = mod(bigFromBE(hash), ecN());
    const Big u1 = mulMod(z, w, ecN()), u2 = mulMod(r, w, ecN());
    const Big qx = Big::fromBE(point.data() + 1, 32);
    const Big qy = Big::fromBE(point.data() + 33, 32);
    Big px, py;
    if (!ecToAffine(ecDoubleScalarMult(u1, u2, qx, qy), px, py))
        return false;
    return cmp(mod(px, ecN()), r) == 0;
}
static std::vector<uint8_t> signHash(const SigningKey& key,
                                     const std::vector<uint8_t>& hash) {
    return key.ec ? ecdsaSign(hash, key.ecPriv) : rsaSign(hash, key);
}

// ---------------------------------------------------------------------------
// Incremental packaging cache (2026-12-16).
//
// A one-line edit used to repay the whole package+sign stage
// (~360-520 ms on the template): deflating every entry with
// the optimal-parse encoder, three deterministic signatures
// (v1/v2/v3 -- any content change moves all three signed
// digests, so re-signing changed content is mandatory), and
// the full self-verify. What can be reused exactly, with
// byte-identical output, is everything keyed by content that
// did not change:
//
//   * per-entry stored bytes + CRC, keyed by the entry's
//     SHA-256 (the same digest MANIFEST.MF carries, computed
//     once and shared). An unchanged manifest/dex/resource
//     skips deflate and its inflate round-trip; the changed
//     entry still deflates from scratch, because the optimal
//     parse is a global function of the entry bytes and a
//     block-reuse stream would not be the one-shot stream.
//   * signatures, keyed by certificate + signed digest.
//     Signing is deterministic (RSA PKCS#1 v1.5, RFC 6979
//     ECDSA), so a repeated signed digest (revert, rebuild
//     after the whole-APK package cache was evicted) reuses
//     the exact signature bytes instead of re-signing.
//   * the ZIP file itself: the assembled APK is diffed
//     against the file already at the output path and only
//     the changed ranges are written (see
//     writeApkIncremental below).
//
// Entries live in the caller's cache directory as
// pkg-entry-<key>.bin / pkg-sig-<key>.bin next to the other
// build-t-apk cache units. The key mixes in a caller salt
// (the compiler binary hash) so a deflate/signing change
// orphans old entries instead of trusting them. Every file
// carries a SHA-256 tag of its payload; a missing, corrupt
// or mismatched entry is a miss and the unit recomputes --
// the cache is an accelerator, never a correctness input.
// The full self-verify still runs on the assembled APK, so
// even a forged-but-tagged entry cannot ship unverified.
struct PkgCache {
    std::string dir;   // empty = disabled (one-shot callers)
    std::string salt;  // compiler identity, mixed into keys
    int entryHits = 0, entryMisses = 0;
    int sigHits = 0, sigMisses = 0;
    bool enabled() const { return !dir.empty(); }
};

static std::string pkgHex(const std::vector<uint8_t>& d) {
    static const char* hex = "0123456789abcdef";
    std::string s;
    s.reserve(d.size() * 2);
    for (uint8_t b : d) { s.push_back(hex[b >> 4]); s.push_back(hex[b & 15]); }
    return s;
}
static std::vector<uint8_t> pkgSha256(const uint8_t* p, size_t n) {
    SHA256 md;
    md.upd(p, n);
    return md.fin();
}
static std::vector<uint8_t> pkgSha256(const std::string& s) {
    return pkgSha256(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

// Cache file: "ASTER-PKG-CACHE-1\n" + 64-hex payload tag +
// "\n" + payload. Returns false on any doubt (missing,
// truncated, bad magic, tag mismatch): the caller recomputes.
static bool pkgCacheLoad(const std::string& path,
                         std::vector<uint8_t>& payload) {
    std::FILE* in = std::fopen(path.c_str(), "rb");
    if (!in) return false;
    std::vector<uint8_t> all;
    uint8_t chunk[65536];
    size_t got;
    while ((got = std::fread(chunk, 1, sizeof(chunk), in)) > 0)
        all.insert(all.end(), chunk, chunk + got);
    const bool ok = std::feof(in) != 0;
    std::fclose(in);
    static const char kMagic[] = "ASTER-PKG-CACHE-1\n";
    const size_t headerLen = sizeof(kMagic) - 1 + 65;
    if (!ok || all.size() < headerLen ||
        std::memcmp(all.data(), kMagic, sizeof(kMagic) - 1) != 0 ||
        all[headerLen - 1] != '\n')
        return false;
    payload.assign(all.begin() + (long)headerLen, all.end());
    const std::string tag(
        reinterpret_cast<const char*>(all.data()) + sizeof(kMagic) - 1, 64);
    if (pkgHex(pkgSha256(payload.data(), payload.size())) != tag) {
        payload.clear();
        return false;
    }
    return true;
}
static void pkgCacheStore(const std::string& dir, const std::string& path,
                          const std::vector<uint8_t>& payload) {
    if (!makeDirs(dir)) return;
    const std::string tmp =
        path + ".tmp" + std::to_string((long)::getpid());
    {
        std::FILE* out = std::fopen(tmp.c_str(), "wb");
        if (!out) return;
        const std::string header = "ASTER-PKG-CACHE-1\n" +
            pkgHex(pkgSha256(payload.data(), payload.size())) + "\n";
        bool ok = std::fwrite(header.data(), 1, header.size(), out) ==
                      header.size() &&
                  (payload.empty() ||
                   std::fwrite(payload.data(), 1, payload.size(), out) ==
                       payload.size());
        if (std::fclose(out) != 0) ok = false;
        if (!ok) { std::remove(tmp.c_str()); return; }
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0)
        std::remove(tmp.c_str());
}

// signHash through the signature cache. The key covers the
// certificate (which fixes the public key; a private key
// that does not match it produces signatures the self-verify
// rejects either way) and the exact digest being signed, so
// a hit is byte-identical to re-signing deterministically.
static std::vector<uint8_t> signHashCached(PkgCache& cache,
                                           const SigningKey& key,
                                           const std::vector<uint8_t>& hash) {
    if (!cache.enabled()) return signHash(key, hash);
    std::string material = "pkg-sig-v1|" + cache.salt + "|" +
        std::string(kVersion) + "|" + (key.ec ? "ec" : "rsa") + "|";
    material.append(reinterpret_cast<const char*>(key.certDER.data()),
                    key.certDER.size());
    material.push_back('|');
    material.append(reinterpret_cast<const char*>(hash.data()), hash.size());
    const std::string path = cache.dir + "/pkg-sig-" +
        pkgHex(pkgSha256(material)) + ".bin";
    std::vector<uint8_t> sig;
    if (pkgCacheLoad(path, sig) && !sig.empty() && sig.size() <= 8192) {
        ++cache.sigHits;
        return sig;
    }
    ++cache.sigMisses;
    sig = signHash(key, hash);
    pkgCacheStore(cache.dir, path, sig);
    return sig;
}

// RSA modulus and public exponent out of a SubjectPublicKeyInfo.
static void rsaPublicKey(const std::vector<uint8_t>& spki, std::vector<uint8_t>& n,
                         std::vector<uint8_t>& e, const std::string& what) {
    DerNode spkiSeq, alg, bits;
    if (!derAt(spki, 0, spkiSeq) || spkiSeq.tag != 0x30) throw Error(what + ": malformed public key");
    std::vector<DerNode> kids = derChildren(spki, spkiSeq);
    if (kids.size() != 2 || kids[0].tag != 0x30 || kids[1].tag != 0x03)
        throw Error(what + ": malformed public key");
    alg = kids[0]; bits = kids[1];
    static const uint8_t kRsaEncryption[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
    bool isRsa = false;
    for (const DerNode& k : derChildren(spki, alg))
        if (k.tag == 0x06 && derSlice(spki, k).size() == 2 + sizeof(kRsaEncryption) &&
            memcmp(spki.data() + k.hdr, kRsaEncryption, sizeof(kRsaEncryption)) == 0) isRsa = true;
    if (!isRsa) throw Error(what + ": only RSA and EC P-256 signing keys are supported");
    if (bits.len < 2 || spki[bits.hdr] != 0x00) throw Error(what + ": malformed public key bit string");
    DerNode pk;                                                     // skip the unused-bits byte
    if (!derAt(spki, bits.hdr + 1, pk) || pk.tag != 0x30) throw Error(what + ": malformed public key");
    std::vector<DerNode> pkc = derChildren(spki, pk);
    if (pkc.size() != 2 || pkc[0].tag != 0x02 || pkc[1].tag != 0x02)
        throw Error(what + ": malformed RSA public key");
    n = minimalBE(std::vector<uint8_t>(spki.begin() + (long)pkc[0].hdr, spki.begin() + (long)(pkc[0].hdr + pkc[0].len)));
    e = minimalBE(std::vector<uint8_t>(spki.begin() + (long)pkc[1].hdr, spki.begin() + (long)(pkc[1].hdr + pkc[1].len)));
    // v0.23.61-dev: RSA-2048 is the floor for anything Aster signs or trusts,
    // and RSA-8192 the ceiling (see modExp). The exponent is bounded because it
    // drives the number of modular squarings during verification.
    if (n.size() < 256)
        throw Error(what + ": RSA modulus is " + std::to_string(n.size() * 8) +
                    " bits; at least 2048 is required");
    if (n.size() > 1024)
        throw Error(what + ": RSA modulus is " + std::to_string(n.size() * 8) +
                    " bits; at most 8192 is supported");
    if ((n.back() & 1u) == 0) throw Error(what + ": RSA modulus is even");
    if (e.empty() || e.size() > 8)
        throw Error(what + ": RSA public exponent is missing or larger than 64 bits");
    if ((e.back() & 1u) == 0 || (e.size() == 1 && e[0] < 3))
        throw Error(what + ": RSA public exponent must be an odd integer >= 3");
}

struct PublicKeyInfo {
    bool ec = false;
    std::vector<uint8_t> n, e;       // RSA
    std::vector<uint8_t> ecPoint;    // EC P-256 uncompressed point
};
// Public key out of a SubjectPublicKeyInfo, either algorithm. EC is
// P-256 only: the curve OID must be prime256v1 and the point must be an
// uncompressed on-curve point, so a certificate for another curve fails
// here by name instead of at install time.
static PublicKeyInfo publicKeyInfo(const std::vector<uint8_t>& spki,
                                   const std::string& what) {
    DerNode spkiSeq;
    if (!derAt(spki, 0, spkiSeq) || spkiSeq.tag != 0x30)
        throw Error(what + ": malformed public key");
    const std::vector<DerNode> kids = derChildren(spki, spkiSeq);
    if (kids.size() != 2 || kids[0].tag != 0x30 || kids[1].tag != 0x03)
        throw Error(what + ": malformed public key");
    static const uint8_t kEcPublicKey[] = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
    static const uint8_t kPrime256v1[] = {0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07};
    bool isEc = false, isP256 = false;
    for (const DerNode& k : derChildren(spki, kids[0])) {
        if (k.tag != 0x06) continue;
        if (k.len == sizeof(kEcPublicKey) &&
            memcmp(spki.data() + k.hdr, kEcPublicKey, sizeof(kEcPublicKey)) == 0) isEc = true;
        if (k.len == sizeof(kPrime256v1) &&
            memcmp(spki.data() + k.hdr, kPrime256v1, sizeof(kPrime256v1)) == 0) isP256 = true;
    }
    PublicKeyInfo out;
    if (!isEc) {
        rsaPublicKey(spki, out.n, out.e, what);
        return out;
    }
    if (!isP256)
        throw Error(what + ": only EC P-256 (prime256v1) signing keys are supported");
    const DerNode& bits = kids[1];
    if (bits.len != 66 || spki[bits.hdr] != 0x00)
        throw Error(what + ": EC public key is not an uncompressed P-256 point");
    out.ec = true;
    out.ecPoint.assign(spki.begin() + (long)bits.hdr + 1,
                       spki.begin() + (long)(bits.hdr + bits.len));
    if (!ecPointValid(out.ecPoint))
        throw Error(what + ": EC public key point is not on the P-256 curve");
    return out;
}
static bool verifyHash(const PublicKeyInfo& pub, const std::vector<uint8_t>& hash,
                       const std::vector<uint8_t>& sig) {
    return pub.ec ? ecdsaVerify(hash, sig, pub.ecPoint)
                  : rsaVerify(hash, sig, pub.n, pub.e);
}
static const char* signAlgName(bool ec) {
    return ec ? "ECDSA P-256 / SHA-256" : "RSASSA-PKCS1-v1_5 / SHA-256";
}

// A key that is internally inconsistent signs APKs that every verifier rejects,
// and the failure surfaces far away from the cause. This checks the two things
// that can go wrong silently: that the certificate's public key really is the
// public half of the private key, and that our own verify accepts what our own
// sign produces. keygen runs it before writing anything to disk.
static void keySelfCheck(const SigningKey& k, const std::string& what) {
    const PublicKeyInfo pub = publicKeyInfo(k.spki, what);
    if (pub.ec != k.ec ||
        (k.ec ? pub.ecPoint != k.ecPub
              : (pub.n.empty() || pub.n != minimalBE(k.n) ||
                 pub.e != minimalBE(k.e))))
        throw Error(what + ": the certificate's public key does not match the private key");
    SHA256 md;
    static const char kProbe[] = "aster signing key self-check";
    md.upd((const uint8_t*)kProbe, sizeof(kProbe) - 1);
    const std::vector<uint8_t> hash = md.fin();
    if (!verifyHash(pub, hash, signHash(k, hash)))
        throw Error(what + ": sign/verify self-check failed");
}
// Load-time half of the self-check (perf-energy5-joint): the
// certificate/private-key public-half match, which is cheap.
// The sign/verify probe is a full ECDSA (or RSA) sign+verify
// and used to run on every key load -- including hot builds
// whose package cache hits and which never sign at all. It
// now runs only where its result is not already proven:
// keygen (finishGeneratedKey, full keySelfCheck above) and
// buildApk without self-verify. With self-verify on, the
// assembled APK's v1/v2/v3 signatures are verified against
// the certificate before anything is written, which proves
// strictly more than the probe; a private key inconsistent
// with its public half still fails closed there, before any
// output file is written.
static void keyMatchCheck(const SigningKey& k, const std::string& what) {
    const PublicKeyInfo pub = publicKeyInfo(k.spki, what);
    if (pub.ec != k.ec ||
        (k.ec ? pub.ecPoint != k.ecPub
              : (pub.n.empty() || pub.n != minimalBE(k.n) ||
                 pub.e != minimalBE(k.e))))
        throw Error(what + ": the certificate's public key does not match the private key");
}

// ---------------------------------------------------------------- PEM / DER input and output
// Aster has to read key material that ordinary tools produced, not only what it
// writes itself, so PEM (base64 between -----BEGIN/-----END lines) and raw DER
// are both accepted and told apart by content rather than by file extension.
static int b64val(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;                          // '=' padding, CR, LF, anything else
}
static std::vector<uint8_t> b64decode(const std::string& s) {
    std::vector<uint8_t> out;
    uint32_t acc = 0; int bits = 0;
    for (char ch : s) {
        int v = b64val((uint8_t)ch);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v; bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back((uint8_t)((acc >> bits) & 0xFF)); }
    }
    return out;
}
static std::string pemEncode(const char* label, const std::vector<uint8_t>& der) {
    const std::string b = b64(der);
    std::string o = "-----BEGIN "; o += label; o += "-----\n";
    for (size_t i = 0; i < b.size(); i += 64) o += b.substr(i, 64) + "\n";
    o += "-----END "; o += label; o += "-----\n";
    return o;
}
struct PemBlock { std::string label; std::vector<uint8_t> der; };
static std::vector<PemBlock> pemBlocks(const std::string& text) {
    std::vector<PemBlock> out;
    size_t p = 0;
    for (;;) {
        size_t b = text.find("-----BEGIN ", p);
        if (b == std::string::npos) break;
        size_t eol = text.find("-----", b + 11);
        if (eol == std::string::npos) break;
        std::string label = text.substr(b + 11, eol - (b + 11));
        while (!label.empty() && (label.back() == ' ' || label.back() == '\t' || label.back() == '\r')) label.pop_back();
        size_t end = text.find("-----END " + label, eol);
        if (end == std::string::npos) break;
        out.push_back({label, b64decode(text.substr(eol + 5, end - (eol + 5)))});
        p = end + 9 + label.size();
    }
    return out;
}
// DER bytes for one logical object: the whole file when it is already DER, or
// the body of the first PEM block carrying one of the accepted labels.
static std::vector<uint8_t> derFromMaybePem(const std::string& path, const std::vector<std::string>& labels,
                                            const std::string& what) {
    const std::string text = readFile(path);
    if (!text.empty() && (uint8_t)text[0] == 0x30)
        return std::vector<uint8_t>(text.begin(), text.end());
    std::vector<std::string> seen;
    for (const PemBlock& b : pemBlocks(text)) {
        for (const std::string& want : labels)
            if (b.label == want) return b.der;
        seen.push_back(b.label);
    }
    std::string msg = what + " " + path + ": expected a PEM block labelled ";
    for (size_t i = 0; i < labels.size(); ++i) msg += (i ? " or " : "") + labels[i];
    if (!seen.empty()) {
        msg += ", found";
        for (const std::string& l : seen) msg += " " + l;
    } else if (!text.empty()) {
        msg += ", but the file is neither DER nor PEM";
    }
    throw Error(msg);
}

// PKCS#1 RSAPrivateKey: SEQUENCE of nine INTEGERs
// (version, n, e, d, p, q, dP, dQ, qInv).
static void parsePkcs1(const std::vector<uint8_t>& der, SigningKey& k, const std::string& what) {
    DerNode seq;
    if (!derAt(der, 0, seq) || seq.tag != 0x30) throw Error(what + ": not a DER SEQUENCE");
    const std::vector<DerNode> kids = derChildren(der, seq);
    if (kids.size() != 9) throw Error(what + ": expected 9 RSAPrivateKey fields, found " + std::to_string(kids.size()));
    for (const DerNode& c : kids)
        if (c.tag != 0x02) throw Error(what + ": an RSAPrivateKey field is not an INTEGER");
    auto val = [&](size_t i) {
        return minimalBE(std::vector<uint8_t>(der.begin() + (long)kids[i].hdr,
                                              der.begin() + (long)(kids[i].hdr + kids[i].len)));
    };
    k.n = val(1); k.e = val(2); k.d = val(3);
    k.p = val(4); k.q = val(5); k.dp = val(6); k.dq = val(7); k.qinv = val(8);
}
// SEC1 ECPrivateKey: SEQUENCE { INTEGER 1, OCTET STRING privateKey,
// [0] parameters (optional), [1] publicKey BIT STRING (optional) }.
// The public point is always re-derived from the scalar; an embedded
// [1] that disagrees is a corrupt key, not a second opinion.
static void parseSec1(const std::vector<uint8_t>& der, SigningKey& k,
                      const std::string& what) {
    DerNode seq;
    if (!derAt(der, 0, seq) || seq.tag != 0x30)
        throw Error(what + ": not a DER SEQUENCE");
    const std::vector<DerNode> kids = derChildren(der, seq);
    if (kids.size() < 2 || kids[0].tag != 0x02 || kids[1].tag != 0x04)
        throw Error(what + ": malformed ECPrivateKey");
    if (kids[1].len != 32)
        throw Error(what + ": EC private key is not a 32-byte P-256 scalar");
    k.ecPriv.assign(der.begin() + (long)kids[1].hdr,
                    der.begin() + (long)(kids[1].hdr + kids[1].len));
    const Big d = bigFromBE(k.ecPriv);
    if (cmp(d, Big()) == 0 || cmp(d, ecN()) >= 0)
        throw Error(what + ": EC private scalar is out of range");
    k.ec = true;
    k.ecPub = ecPublicPoint(k.ecPriv);
    for (size_t i = 2; i < kids.size(); ++i) {
        if (kids[i].tag != 0xA1) continue;
        DerNode bits;
        if (!derAt(der, kids[i].hdr, bits) || bits.tag != 0x03 ||
            bits.len != 66 || der[bits.hdr] != 0x00 ||
            std::vector<uint8_t>(der.begin() + (long)bits.hdr + 1,
                                 der.begin() + (long)(bits.hdr + bits.len)) != k.ecPub)
            throw Error(what + ": embedded EC public key does not match the private scalar");
    }
}
static void loadPrivateKey(const std::string& path, SigningKey& k) {
    const std::string what = "private key";
    const std::vector<uint8_t> der = derFromMaybePem(
        path, {"PRIVATE KEY", "RSA PRIVATE KEY", "EC PRIVATE KEY"}, what);
    DerNode outer;
    if (!derAt(der, 0, outer) || outer.tag != 0x30) throw Error(what + " " + path + ": not a DER SEQUENCE");
    const std::vector<DerNode> kids = derChildren(der, outer);
    if (kids.size() == 2 && kids[0].tag == 0x30 && kids[1].tag == 0x04)
        throw Error(what + " " + path + ": is encrypted; Aster reads unencrypted PEM keys only "
                    "(decrypt it first, e.g. openssl pkcs8 -in enc.pem -out plain.pem)");
    if (kids.size() == 3 && kids[0].tag == 0x02 && kids[1].tag == 0x30 && kids[2].tag == 0x04) {
        // PKCS#8 PrivateKeyInfo: the inner OCTET STRING holds the
        // PKCS#1 (RSA) or SEC1 (EC) key, per the algorithm OID.
        static const uint8_t kRsaOid[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
        static const uint8_t kEcOid[] = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
        static const uint8_t kP256Oid[] = {0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07};
        bool isRsa = false, isEc = false, isP256 = false;
        for (const DerNode& c : derChildren(der, kids[1])) {
            if (c.tag != 0x06) continue;
            if (c.len == sizeof(kRsaOid) &&
                memcmp(der.data() + c.hdr, kRsaOid, sizeof(kRsaOid)) == 0) isRsa = true;
            if (c.len == sizeof(kEcOid) &&
                memcmp(der.data() + c.hdr, kEcOid, sizeof(kEcOid)) == 0) isEc = true;
            if (c.len == sizeof(kP256Oid) &&
                memcmp(der.data() + c.hdr, kP256Oid, sizeof(kP256Oid)) == 0) isP256 = true;
        }
        const std::vector<uint8_t> inner(der.begin() + (long)kids[2].hdr, der.begin() + (long)(kids[2].hdr + kids[2].len));
        if (isRsa) { parsePkcs1(inner, k, what + " " + path); return; }
        if (isEc && isP256) { parseSec1(inner, k, what + " " + path); return; }
        if (isEc)
            throw Error(what + " " + path + ": only EC P-256 (prime256v1) signing keys are supported");
        throw Error(what + " " + path + ": only RSA and EC P-256 signing keys are supported");
    }
    // Bare key: PKCS#1 has nine INTEGERs; SEC1 has INTEGER + OCTET STRING.
    if (kids.size() >= 2 && kids[0].tag == 0x02 && kids[1].tag == 0x04) {
        parseSec1(der, k, what + " " + path);
        return;
    }
    parsePkcs1(der, k, what + " " + path);      // bare PKCS#1 RSAPrivateKey
}
static void loadCertificate(const std::string& path, SigningKey& k) {
    const std::string what = "certificate";
    k.certDER = derFromMaybePem(path, {"CERTIFICATE", "X509 CERTIFICATE"}, what);
    k.spki = certSubjectPublicKeyInfo(k.certDER);
    certIdentity(k.certDER, k.serial, k.issuerDER, what + " " + path);
}
// A key is only usable as a pair: the private key signs, the certificate is
// what Android sees. Loading them together lets us prove right here that the
// certificate really carries this key's public half -- a mismatched pair would
// otherwise produce an APK that installs nowhere and says only "invalid".
static void loadSigningKey(const std::string& keyPath, const std::string& certPath, SigningKey& k) {
    k = SigningKey();
    loadPrivateKey(keyPath, k);
    loadCertificate(certPath, k);
    k.source = keyPath;
    keyMatchCheck(k, "signing key " + keyPath);
}
static SigningKey loadSigningKey(const std::string& keyPath, const std::string& certPath) {
    SigningKey k;
    loadSigningKey(keyPath, certPath, k);
    return k;
}
// ---------------------------------------------------------------- random bytes
static std::vector<uint8_t> randomBytes(size_t n) {
    std::vector<uint8_t> out(n, 0);
    if (n == 0) return out;
    std::ifstream f("/dev/urandom", std::ios::binary);
    if (!f) throw Error("cannot open /dev/urandom: key generation needs a random source");
    f.read((char*)out.data(), (std::streamsize)n);
    if ((size_t)f.gcount() != n) throw Error("/dev/urandom returned fewer bytes than asked for");
    return out;
}

// ---------------------------------------------------------------- number theory
static Big gcd(const Big& a, const Big& b) {
    Big x = a, y = b;
    while (cmp(y, Big()) > 0) { Big t = mod(x, y); x = y; y = t; }
    return x;
}
// Modular inverse by extended Euclid. Coefficients are kept as residues mod m
// so that no intermediate value ever has to be represented as negative.
static bool modInverse(const Big& aIn, const Big& m, Big& out) {
    if (cmp(m, Big({1})) <= 0) return false;
    Big a = mod(aIn, m), g = m;
    Big x0, x1(std::vector<uint32_t>{1});   // x0 tracks g, x1 tracks a
    while (cmp(a, Big({1})) > 0) {
        if (cmp(a, Big()) == 0) return false;           // gcd(a, m) != 1
        const std::pair<Big, Big> dm = divmod(g, a);
        const Big q = dm.first;
        const Big qx1 = mod(mul(q, x1), m);
        Big t = (cmp(x0, qx1) >= 0) ? sub(x0, qx1) : add(x0, sub(m, qx1));
        t = mod(t, m);
        x0 = x1; x1 = t;
        g = a; a = dm.second;
    }
    if (cmp(a, Big({1})) != 0) return false;
    out = mod(x1, m);
    return true;
}
// Miller-Rabin. n-1 = d*2^s with d odd; a is a witness of compositeness when
// a^d != 1 and no a^(d*2^r) reaches n-1.
static bool millerRabin(const Big& n, size_t rounds) {
    const Big one(std::vector<uint32_t>{1});
    const Big nMinus1 = sub(n, one);
    Big d = nMinus1;
    int s = 0;
    while ((d.v[0] & 1u) == 0) { d = halve(d); ++s; }
    for (size_t r = 0; r < rounds; ++r) {
        Big a;
        if (r == 0) {
            // One round with base 2 rejects almost every composite for the
            // price of a single modexp; random bases come after it.
            a = Big(std::vector<uint32_t>{2});
            if (cmp(a, nMinus1) >= 0) continue;
        } else {
            const Big span = sub(n, Big(std::vector<uint32_t>{3}));
            for (;;) {
                const std::vector<uint8_t> rb = randomBytes((n.v.size() + 1) * 4);
                a = mod(add(Big::fromBE(rb.data(), rb.size()), Big(std::vector<uint32_t>{2})), span);
                a = add(a, Big(std::vector<uint32_t>{2}));
                if (cmp(a, one) > 0 && cmp(a, nMinus1) < 0) break;
            }
        }
        Big x = modExp(a, d, n);
        if (cmp(x, one) == 0 || cmp(x, nMinus1) == 0) continue;
        bool composite = true;
        for (int i = 1; i < s; ++i) {
            x = mod(mul(x, x), n);
            if (cmp(x, nMinus1) == 0) { composite = false; break; }
        }
        if (composite) return false;
    }
    return true;
}
static std::vector<uint32_t> smallPrimes(uint32_t limit) {
    std::vector<bool> composite(limit + 1, false);
    std::vector<uint32_t> out;
    for (uint32_t i = 2; i <= limit; ++i) {
        if (composite[i]) continue;
        out.push_back(i);
        if ((uint64_t)i * i <= limit)
            for (uint64_t j = (uint64_t)i * i; j <= limit; j += i) composite[(size_t)j] = true;
    }
    return out;
}
// The top two bits are forced set so that the number is at least 1.5*2^(bits-1):
// the product of two such primes then exceeds 2^(2*bits-1), which is what keeps
// the modulus exactly 2*bits wide. A modulus one byte short would silently
// shrink every PKCS#1 signature block and produce APKs that fail to verify.
static Big randomOddCandidate(size_t bits) {
    std::vector<uint8_t> b = randomBytes(bits / 8);
    b[0] |= 0xC0;
    b[b.size() - 1] |= 0x01;
    return Big::fromBE(b.data(), b.size());
}
static Big generatePrime(size_t bits, const std::vector<uint32_t>& sieve, size_t rounds) {
    for (;;) {
        const Big c = randomOddCandidate(bits);
        bool divisible = false;
        for (uint32_t p : sieve)
            if (cmp(mod(c, Big(std::vector<uint32_t>{p})), Big()) == 0) { divisible = true; break; }
        if (divisible) continue;
        if (millerRabin(c, rounds)) return c;
    }
}

// ---------------------------------------------------------------- key generation
static std::vector<uint8_t> algIdOf(const std::vector<uint8_t>& oid) {
    return derSeq(concat(derOID(oid), std::vector<uint8_t>{0x05, 0x00}));
}
static std::vector<uint8_t> derUtf8(const std::string& s) {
    return derWrap(0x0C, std::vector<uint8_t>(s.begin(), s.end()));
}
static std::vector<uint8_t> derUtcTime(const std::string& s) {
    return derWrap(0x17, std::vector<uint8_t>(s.begin(), s.end()));
}
// X.690 11.8 UTCTime: YYMMDDHHMMSSZ, two digits per field, always UTC.
static std::string utcStamp(time_t t) {
    struct tm parts;
    gmtime_r(&t, &parts);
    const unsigned f[6] = {
        (unsigned)(parts.tm_year % 100), (unsigned)(parts.tm_mon + 1), (unsigned)parts.tm_mday,
        (unsigned)parts.tm_hour,         (unsigned)parts.tm_min,       (unsigned)parts.tm_sec };
    std::string s;
    for (int i = 0; i < 6; ++i) {
        const unsigned v = f[i] % 100u;          // a malformed tm must not widen the field
        s.push_back((char)('0' + v / 10));
        s.push_back((char)('0' + v % 10));
    }
    s.push_back('Z');
    return s;
}
// Self-signed certificate, matching the shape Aster has always emitted: v3 with
// a critical basicConstraints, issuer == subject, signed with the key's own
// algorithm (sha256WithRSAEncryption, or ecdsa-with-SHA256 whose parameters
// RFC 5758 requires to be absent).
static std::vector<uint8_t> selfSignedCert(const SigningKey& k, const std::vector<uint8_t>& serial) {
    const std::vector<uint8_t> oidSha256Rsa = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b};
    const std::vector<uint8_t> oidRsaEnc    = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
    const std::vector<uint8_t> oidEcdsaSha256 = {0x2a,0x86,0x48,0xce,0x3d,0x04,0x03,0x02};
    const std::vector<uint8_t> oidEcPubKey  = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
    const std::vector<uint8_t> oidPrime256v1 = {0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07};
    const std::vector<uint8_t> sigAlg = k.ec
        ? derSeq(derOID(oidEcdsaSha256)) : algIdOf(oidSha256Rsa);
    const std::vector<uint8_t> oidCn        = {0x55,0x04,0x03};
    const std::vector<uint8_t> oidBasicC    = {0x55,0x1d,0x13};
    // CN stays "Aster Dev Signing Key": tests and on-device notes identify the
    // debug certificate by it, and two debug keys are meant to be interchangeable.
    // Volume3 (2026-12-16): the O RDN is gone. The certificate is copied
    // into every signing scheme (v1 PKCS#7, v2 block, v3 block) and the
    // issuer name repeats again in the PKCS#7 SignerInfo, so each name
    // byte is paid seven times per package; the CN alone carries the
    // identity. Existing stored keys keep their old certificate (and
    // signer identity) until rekeyed.
    const std::vector<uint8_t> rdnCn = derSet(derSeq(concat(derOID(oidCn), derUtf8("Aster Dev Signing Key"))));
    const std::vector<uint8_t> name  = derSeq(rdnCn);
    const std::vector<uint8_t> spki  = k.ec
        ? derSeq(concat(derSeq(concat(derOID(oidEcPubKey), derOID(oidPrime256v1))),
                        derWrap(0x03, concat(std::vector<uint8_t>{0x00}, k.ecPub))))
        : derSeq(concat(algIdOf(oidRsaEnc),
            derWrap(0x03, concat(std::vector<uint8_t>{0x00}, derSeq(concat(derInt(k.n), derInt(k.e)))))));
    const std::vector<uint8_t> basicConstraints =
        derWrap(0xA3, derSeq(derSeq(concat(concat(derOID(oidBasicC), derWrap(0x01, std::vector<uint8_t>{0xff})),
                                           derOctet(derSeq(derWrap(0x01, std::vector<uint8_t>{0xff})))))));
    const std::vector<uint8_t> validity = derSeq(concat(
        // Backdate by a day so a skewed device clock does not reject it outright.
        derUtcTime(utcStamp(time(nullptr) - 24 * 3600)),
        // UTCTime cannot express past 2049; clamping here avoids GeneralizedTime.
        derUtcTime("491231235959Z")));
    static const uint8_t kVersion3[] = {0x02, 0x01, 0x02};      // INTEGER 2
    const std::vector<uint8_t> tbs = derSeq(concat(concat(
        concat(derWrap(0xA0, std::vector<uint8_t>(kVersion3, kVersion3 + 3)), derInt(serial)),
        concat(sigAlg, name)),
        concat(concat(validity, name), concat(spki, basicConstraints))));
    SHA256 md; md.upd(tbs.data(), tbs.size());
    const std::vector<uint8_t> sig = signHash(k, md.fin());
    return derSeq(concat(concat(tbs, sigAlg),
                         derWrap(0x03, concat(std::vector<uint8_t>{0x00}, sig))));
}
static std::vector<uint8_t> randomSerial() {
    // Volume3: 8 random bytes (63 bits after the sign mask) keep
    // regenerated debug certificates distinct; 16 bought nothing
    // for a self-signed key and the serial repeats in the v1
    // SignerInfo issuerAndSerialNumber as well as every cert copy.
    std::vector<uint8_t> serial = randomBytes(8);
    serial[0] &= 0x7F;                              // positive INTEGER
    // DER INTEGER is minimal: a leading 0x00 is allowed only to keep a
    // high-bit byte positive.  A random serial that starts 00/00..7F would
    // otherwise be legal BER but rejected by OpenSSL ("illegal padding").
    while (serial.size() > 1 && serial[0] == 0) serial.erase(serial.begin());
    return serial;
}
static SigningKey finishGeneratedKey(SigningKey k) {
    k.certDER = selfSignedCert(k, randomSerial());
    k.spki = certSubjectPublicKeyInfo(k.certDER);
    certIdentity(k.certDER, k.serial, k.issuerDER, "the generated certificate");
    k.source = "generated debug key";
    keySelfCheck(k, "the generated key");
    return k;
}
static SigningKey generateKey(int bits) {
    if (bits == 256) {
        // EC P-256, the default since 2026-12-16 (user decision).
        for (;;) {
            SigningKey k;
            k.ec = true;
            k.ecPriv = randomBytes(32);
            const Big d = bigFromBE(k.ecPriv);
            if (cmp(d, Big()) == 0 || cmp(d, ecN()) >= 0) continue;
            k.ecPub = ecPublicPoint(k.ecPriv);
            return finishGeneratedKey(k);
        }
    }
    if (bits != 2048 && bits != 3072 && bits != 4096)
        throw Error("keygen: unsupported size " + std::to_string(bits) +
                    " (use 256 for EC P-256, or 2048, 3072 or 4096 for RSA)");
    const size_t half = (size_t)bits / 2;
    const std::vector<uint32_t> sieve = smallPrimes(65536);
    const Big e(std::vector<uint32_t>{65537});
    const Big one(std::vector<uint32_t>{1});
    // 32 random bases on top of the base-2 pre-filter: a composite surviving
    // that has probability at most 4^-32, far below the chance of a hardware
    // fault, and the cost is one modexp per candidate that reaches this point.
    const size_t kRounds = 33;
    for (;;) {
        const Big p = generatePrime(half, sieve, kRounds);
        Big q = generatePrime(half, sieve, kRounds);
        if (cmp(p, q) == 0) continue;
        const Big p1 = sub(p, one), q1 = sub(q, one);
        if (cmp(gcd(e, p1), one) != 0 || cmp(gcd(e, q1), one) != 0) continue;   // e must invert
        const Big n = mul(p, q);
        if (n.toBE().size() != (size_t)bits / 8)
            continue;                                   // modulus lost its top byte; resample
        Big lambda = divmod(mul(p1, q1), gcd(p1, q1)).first;   // lcm(p-1, q-1)
        Big d;
        if (!modInverse(e, lambda, d) || cmp(d, one) <= 0) continue;
        Big qinv;
        if (!modInverse(q, p, qinv)) continue;
        SigningKey k;
        k.n = n.toBE();
        k.e = e.toBE();
        k.d = bigToFixedBE(d, k.n.size());
        k.p = p.toBE();
        k.q = q.toBE();
        k.dp = mod(d, p1).toBE();
        k.dq = mod(d, q1).toBE();
        k.qinv = bigToFixedBE(qinv, k.p.size());
        // keySelfCheck (in finishGeneratedKey) is the real correctness
        // gate: it signs and then verifies, which only succeeds if d
        // really inverts e modulo lambda.
        return finishGeneratedKey(k);
    }
}

// ---------------------------------------------------------------- key material on disk
template <class... Ts> static std::vector<uint8_t> catAll(const Ts&... vs) {
    std::vector<uint8_t> o;
    (void)std::initializer_list<int>{(o.insert(o.end(), vs.begin(), vs.end()), 0)...};
    return o;
}
static std::vector<uint8_t> pkcs1Der(const SigningKey& k) {
    return derSeq(catAll(derWrap(0x02, std::vector<uint8_t>{0x00}), derInt(k.n), derInt(k.e), derInt(k.d),
                         derInt(k.p), derInt(k.q), derInt(k.dp), derInt(k.dq), derInt(k.qinv)));
}
static std::vector<uint8_t> pkcs8Der(const SigningKey& k) {
    if (k.ec) {
        const std::vector<uint8_t> oidEcPubKey = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
        const std::vector<uint8_t> oidPrime256v1 = {0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07};
        const std::vector<uint8_t> sec1 = derSeq(catAll(
            derWrap(0x02, std::vector<uint8_t>{0x01}), derOctet(k.ecPriv),
            derWrap(0xA1, derWrap(0x03, concat(std::vector<uint8_t>{0x00}, k.ecPub)))));
        return derSeq(catAll(derWrap(0x02, std::vector<uint8_t>{0x00}),
                             derSeq(concat(derOID(oidEcPubKey), derOID(oidPrime256v1))),
                             derOctet(sec1)));
    }
    const std::vector<uint8_t> oidRsaEnc = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
    return derSeq(catAll(derWrap(0x02, std::vector<uint8_t>{0x00}), algIdOf(oidRsaEnc), derOctet(pkcs1Der(k))));
}
bool dirExists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool fileExists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
std::string parentDir(const std::string& p) {
    const size_t s = p.find_last_of('/');
    if (s == std::string::npos) return std::string(".");
    return s == 0 ? std::string("/") : p.substr(0, s);
}
// Where a project's debug key lives. --keystore-dir wins, then $ASTER_KEY_DIR,
// then the nearest ancestor of the working directory that looks like a project
// root, then the working directory itself. Anchoring on the working directory
// rather than on the input file matters: a build may read its .so from build/
// and its .ast from src/, and one app must not end up with two debug keys.
std::string projectKeyDir(const std::string& explicitDir) {
    if (!explicitDir.empty()) return explicitDir;
    if (const char* env = getenv("ASTER_KEY_DIR")) if (*env) return std::string(env);
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd))) return std::string(".");
    std::string dir(cwd);
    for (;;) {
        if (dirExists(dir + "/.git") || dirExists(dir + "/.aster")) return dir;
        const std::string up = parentDir(dir);
        if (up == dir) break;
        dir = up;
    }
    return std::string(cwd);
}
static std::string keyDirOf(const std::string& projectDir) { return projectDir + "/.aster"; }
std::string debugKeyPath(const std::string& projectDir) { return keyDirOf(projectDir) + "/debug.key.pem"; }
std::string debugCertPath(const std::string& projectDir) { return keyDirOf(projectDir) + "/debug.crt.pem"; }
void writeFileAtomic(const std::string& path, const std::string& data, bool durable) {
    // v0.23.61-dev: a key file is written through a unique mkstemp file (0600,
    // O_EXCL semantics, symlinks cannot be followed) and fsynced before the
    // rename, so a crash or a same-directory attacker never yields a short key
    // or a write through a planted link.
    // Step 4 (ms-compile): `durable` defaults to true (keys, locks, scaffold
    // and user files keep the v0.23.61 guarantee). The build-cache .meta
    // writers pass false: a cache entry is already non-durable (the .o is
    // published by plain rename, no fsync), and a crash that tears either
    // file only loses the entry — reuse is gated on the meta's recorded
    // sha256 of the actual object bytes plus the source hash
    // (readProjectCacheMetaForReuse fails closed on any mismatch), so
    // correctness never depends on the meta reaching disk. Measured on this
    // filesystem: file+dir fsync ≈ 17.6 ms per meta write vs ≈ 0.4 ms
    // without. Restore the old behaviour by passing true (or dropping the
    // argument) at the four cache call sites.
    std::string tmpl = path + ".tmp.XXXXXX";
    std::vector<char> name(tmpl.begin(), tmpl.end()); name.push_back('\0');
    const int fd = ::mkstemp(name.data());
    if (fd < 0)
        throw Error("cannot create a temporary file next to " + path + ": " + std::strerror(errno));
    const std::string tmp(name.data());
    bool ok = true; int saved = 0;
    size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0) { if (errno == EINTR) continue; ok = false; saved = errno; break; }
        if (n == 0) { ok = false; saved = EIO; break; }
        off += (size_t)n;
    }
    if (ok && ::fchmod(fd, 0600) != 0) { ok = false; saved = errno; }
    if (ok && durable && ::fsync(fd) != 0) { ok = false; saved = errno; }
    if (::close(fd) != 0 && ok) { ok = false; saved = errno; }
    if (!ok) { ::unlink(tmp.c_str()); throw Error("cannot write " + tmp + ": " + std::strerror(saved)); }
    // Write-then-rename: two builds racing in one project must never observe a
    // half-written key.
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        saved = errno; ::unlink(tmp.c_str());
        throw Error("cannot move " + tmp + " into place: " + std::strerror(saved));
    }
    // The rename itself is only durable once the directory entry is on disk.
    // Step 4: skipped for non-durable (cache) writes — see the header comment.
    if (!durable) return;
    const std::string dir = dirNameOf(path);
    const int dfd = ::open(dir.empty() ? "." : dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
}
// v0.23.80-dev (P1-12): a unique, O_EXCL-created scratch path in `dir`.
// The build cache used to write objects to a predictable `tmp-<key>.o`
// name through ofstream, so a pre-planted symlink there redirected the
// object bytes into an arbitrary file. The name returned here is created
// by mkstemp (0600, never follows a link) and used immediately.
std::string mkTempPath(const std::string& dir,const std::string& prefix){
    std::string tmpl=dir+"/"+prefix+".XXXXXX";
    std::vector<char> name(tmpl.begin(),tmpl.end());name.push_back('\0');
    const int fd=::mkstemp(name.data());
    if(fd<0)throw Error("cannot create a temporary file in "+dir+": "+std::strerror(errno));
    ::close(fd);
    return std::string(name.data());
}
static void writeKeyPair(const std::string& projectDir, const SigningKey& k) {
    const std::string kd = keyDirOf(projectDir);
    if (!dirExists(kd) && mkdir(kd.c_str(), 0700) != 0 && !dirExists(kd))
        throw Error("cannot create " + kd);
    // Refuse a symlinked .aster: writing keys through it would put them (or
    // overwrite files) wherever the link points. Then make sure the directory
    // really is private, whether we just made it or not.
    struct stat st;
    if (::lstat(kd.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
        throw Error("cannot use " + kd + ": not a real directory");
    if (::chmod(kd.c_str(), 0700) != 0)
        throw Error("cannot make " + kd + " private: " + std::strerror(errno));
    writeFileAtomic(debugKeyPath(projectDir), pemEncode("PRIVATE KEY", pkcs8Der(k)));
    writeFileAtomic(debugCertPath(projectDir), pemEncode("CERTIFICATE", k.certDER));
    // Both files are derived artifacts and the private key must never be
    // committed, so the directory ignores itself.
    writeFileAtomic(kd + "/.gitignore", "*\n");
}
// --sign-mode debug: reuse the project's key, generating one on first use.
SigningKey debugKeyFor(const std::string& projectDir, int bits) {
    const std::string kp = debugKeyPath(projectDir), cp = debugCertPath(projectDir);
    if (fileExists(kp) && fileExists(cp)) return loadSigningKey(kp, cp);
    SigningKey k = generateKey(bits);
    writeKeyPair(projectDir, k);
    k.source = kp;      // once it is on disk, name the file -- that is what a rebuild will reuse
    std::cerr << "aster: generated a " << (k.ec ? "EC P-256" : std::to_string(bits) + "-bit RSA")
              << " debug key for this project: " << kp << "\n"
              << "aster: it is for development only -- sign releases with --sign-mode release --keystore ... --cert ...\n";
    return k;
}
int keygenCommand(const std::string& projectDir, int bits, bool force) {
    const std::string kp = debugKeyPath(projectDir), cp = debugCertPath(projectDir);
    if (!force && (fileExists(kp) || fileExists(cp))) {
        std::cerr << "aster: keygen: " << kp << " already exists; pass --force to replace it\n";
        return 1;
    }
    const SigningKey k = generateKey(bits);
    writeKeyPair(projectDir, k);
    std::cout << "Aster v" << kVersion << ": generated a "
              << (k.ec ? "256-bit EC P-256" : std::to_string(bits) + "-bit RSA")
              << " debug key\n"
              << "  private key: " << kp << "\n"
              << "  certificate: " << cp << "\n"
              << "  self-signed, CN=Aster Dev Signing Key\n"
              << "  development only -- do not publish with this key\n";
    return 0;
}
// --sign-mode release: fail closed. A release build that quietly fell back to a
// generated key would look exactly like a correctly signed one.
SigningKey releaseKey(const std::string& keystore, const std::string& cert) {
    if (keystore.empty() || cert.empty()) {
        std::cerr << "aster: build-apk: --sign-mode release requires both --keystore <key.pem> and --cert <cert.pem>\n"
                  << "aster: build-apk: a release key must be yours; Aster will not invent one for you\n";
        throw Error("release signing key not provided");
    }
    return loadSigningKey(keystore, cert);
}

static std::vector<uint8_t> derInt(uint32_t v) { std::vector<uint8_t> b; for (int i = 3; i >= 0; --i) b.push_back((v >> (i*8)) & 0xFF); while (b.size() > 1 && b[0] == 0) b.erase(b.begin()); return derWrap(0x02, b); }

// ---------------------------------------------------------------- PNG (minimal 32-bit RGBA encoder)
// A launcher icon has to be a real PNG: Android decodes it with its own image
// decoder, so a hand-rolled bitmap is not an option. None of this needs a
// library — a deflate stream may consist of *stored* (verbatim) blocks, which
// PNG explicitly permits, and the only checksums are ones Aster already has.
namespace PNG {
static uint32_t adler32(const uint8_t* p, size_t n) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < n; ++i) {
        a += p[i];               if (a >= 65521u) a -= 65521u;
        b += a;                  if (b >= 65521u) b -= 65521u;
    }
    return (b << 16) | a;
}
static void put32be(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)((x >> 24) & 0xFF)); v.push_back((uint8_t)((x >> 16) & 0xFF));
    v.push_back((uint8_t)((x >> 8) & 0xFF));  v.push_back((uint8_t)(x & 0xFF));
}
// One stored block per <=65535 bytes: three header bits (BFINAL, then BTYPE=00)
// left-aligned in a byte, the rest of that byte being the pad to the byte
// boundary, then LEN, its complement, and the bytes themselves.
static void deflateStored(std::vector<uint8_t>& o, const uint8_t* p, size_t n) {
    size_t pos = 0;
    do {
        size_t chunk = n - pos; if (chunk > 65535) chunk = 65535;
        bool last = (pos + chunk >= n);
        o.push_back((uint8_t)(last ? 0x01 : 0x00));
        uint16_t len = (uint16_t)chunk;
        o.push_back((uint8_t)(len & 0xFF));        o.push_back((uint8_t)(len >> 8));
        o.push_back((uint8_t)((~len) & 0xFF));     o.push_back((uint8_t)((~len) >> 8));
        o.insert(o.end(), p + pos, p + pos + chunk);
        pos += chunk;
    } while (pos < n);
}
static void chunk(std::vector<uint8_t>& o, const char type[4], const std::vector<uint8_t>& data) {
    put32be(o, (uint32_t)data.size());
    o.insert(o.end(), type, type + 4);
    o.insert(o.end(), data.begin(), data.end());
    std::vector<uint8_t> t(type, type + 4); t.insert(t.end(), data.begin(), data.end());
    put32be(o, crc32(t.data(), t.size()));
}
// The plate is transparent outside its corners, which is what makes it read as
// an icon rather than as a filled square. Three states are enough — plate,
// glyph, transparent — so the image is stored as a 2-bit palette with the
// transparent entry carrying an alpha of 0 through tRNS: that is 9 KB instead
// of the 147 KB a 32-bit RGBA encoding of the same picture would cost, and it
// still has a real alpha channel, which is what a launcher icon requires.
static std::vector<uint8_t> indices(int w, int h) {
    static const char* g[8] = {
        "..####..", ".##..##.", "##....##", "##....##",
        "########", "##....##", "##....##", "##....##" };
    const int pad = w / 8, cell = (w - 2 * pad) / 8, r = w / 6;
    std::vector<uint8_t> idx;
    for (int y = 0; y < h; ++y) {
        for (int b = 0; b < (w + 3) / 4; ++b) {          // four 2-bit samples per byte
            uint8_t byte = 0;
            for (int s = 0; s < 4; ++s) {
                int x = b * 4 + s;
                uint8_t v = 2;                            // outside the image row: transparent
                if (x < w) {
                    int cx = std::min(std::max(x, r), w - 1 - r), cy = std::min(std::max(y, r), h - 1 - r);
                    int dx = x - cx, dy = y - cy;
                    if (dx * dx + dy * dy <= r * r) {
                        // C++ truncates towards zero, so (x - pad) / cell is 0 for
                        // every x in [pad - cell + 1, pad] — the left edge of the
                        // grid would stretch 17px further left than the right edge
                        // does right, and the glyph would sit off-centre. Guard it.
                        int gx = (x >= pad) ? (x - pad) / cell : -1;
                        int gy = (y >= pad) ? (y - pad) / cell : -1;
                        v = (gx >= 0 && gx < 8 && gy >= 0 && gy < 8 && g[gy][gx] == '#') ? 1 : 0;
                    }
                }
                byte |= (uint8_t)(v << (6 - 2 * s));
            }
            idx.push_back(byte);
        }
    }
    return idx;
}
static std::vector<uint8_t> build(int w, int h) {
    std::vector<uint8_t> idx = indices(w, h);
    const size_t stride = (size_t)((w + 3) / 4);
    // Every scanline is prefixed with a filter byte. Filter 0 (None) is the one
    // that needs no neighbour arithmetic, so it is also the one that cannot be
    // gotten subtly wrong.
    std::vector<uint8_t> raw;
    raw.reserve((size_t)h * (1 + stride));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), idx.begin() + (size_t)y * stride, idx.begin() + ((size_t)y + 1) * stride);
    }
    std::vector<uint8_t> z;
    z.push_back(0x78); z.push_back(0x01);   // zlib: deflate, 32 KiB window, fastest
    deflateStored(z, raw.data(), raw.size());
    put32be(z, adler32(raw.data(), raw.size()));
    std::vector<uint8_t> ihdr;
    put32be(ihdr, (uint32_t)w); put32be(ihdr, (uint32_t)h);
    ihdr.push_back(2);   // bit depth
    ihdr.push_back(3);   // colour type 3 = indexed
    ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
    std::vector<uint8_t> plte = {0x28,0x35,0x93, 0xFF,0xFF,0xFF, 0x00,0x00,0x00};
    std::vector<uint8_t> trns = {0xFF, 0xFF, 0x00};   // the third entry is the transparent one
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    chunk(out, "IHDR", ihdr); chunk(out, "PLTE", plte); chunk(out, "tRNS", trns);
    chunk(out, "IDAT", z); chunk(out, "IEND", std::vector<uint8_t>());
    return out;
}
// Validate a user-supplied launcher icon: it has to be a real PNG, or the
// launcher shows nothing and the build has silently shipped a broken icon.
// The checks are structural — signature, IHDR fields, every chunk's CRC,
// at least one IDAT, IEND last — which is what catches a truncated file, a
// JPEG renamed to .png, or a corrupted download. The pixel data itself is
// not inflated here; Android's decoder is the final judge of that, and a
// structurally valid PNG whose chunk CRCs all check out is a correctly
// written file. Returns the image size (width, height) for the build log.
static std::pair<int,int> validate(const std::vector<uint8_t>& png, const std::string& what) {
    static const uint8_t sig[8] = {0x89,'P','N','G',0x0D,0x0A,0x1A,0x0A};
    auto fail = [&](const std::string& why) -> void { throw Error(what + ": not a valid PNG (" + why + ")"); };
    if (png.size() < 8 || std::memcmp(png.data(), sig, 8) != 0)
        fail("missing PNG signature");
    auto u32be = [&](size_t o) -> uint32_t {
        return ((uint32_t)png[o] << 24) | ((uint32_t)png[o+1] << 16) |
               ((uint32_t)png[o+2] << 8) | (uint32_t)png[o+3];
    };
    size_t pos = 8; bool seenIHDR = false, seenIDAT = false, seenIEND = false;
    int w = 0, h = 0;
    while (pos < png.size()) {
        if (pos + 8 > png.size()) fail("truncated chunk header");
        const uint32_t len = u32be(pos);
        if (pos + 12 > png.size() || (uint64_t)len > (uint64_t)(png.size() - pos - 12))
            fail("truncated chunk");
        const std::string type((const char*)png.data() + pos + 4, 4);
        // The CRC covers the chunk type plus its data.
        std::vector<uint8_t> crcData(png.begin() + (long)(pos + 4), png.begin() + (long)(pos + 8 + len));
        if (crc32(crcData.data(), crcData.size()) != u32be(pos + 8 + len))
            fail(type + " chunk CRC mismatch");
        if (!seenIHDR) {
            if (type != "IHDR") fail("first chunk is not IHDR");
            if (len != 13) fail("IHDR must be 13 bytes");
            w = (int)u32be(pos + 8); h = (int)u32be(pos + 12);
            const uint8_t bitDepth = png[pos + 16], colorType = png[pos + 17];
            const uint8_t comp = png[pos + 18], filter = png[pos + 19], interlace = png[pos + 20];
            if (w <= 0 || h <= 0) fail("IHDR has zero width or height");
            if (comp != 0 || filter != 0 || (interlace != 0 && interlace != 1))
                fail("IHDR has unsupported compression, filter or interlace method");
            // Legal (colour type, bit depth) pairs from the PNG spec: 0, 2, 4
            // and 6 take 8/16 (0 also 1/2/4), 3 takes 1/2/4/8; 1, 5 and 7 are
            // not colour types at all.
            bool legal = false;
            switch (colorType) {
                case 0: legal = bitDepth==1||bitDepth==2||bitDepth==4||bitDepth==8||bitDepth==16; break;
                case 2: legal = bitDepth==8||bitDepth==16; break;
                case 3: legal = bitDepth==1||bitDepth==2||bitDepth==4||bitDepth==8; break;
                case 4: legal = bitDepth==8||bitDepth==16; break;
                case 6: legal = bitDepth==8||bitDepth==16; break;
                default: legal = false;
            }
            if (!legal) fail("IHDR has illegal colour type / bit depth");
            seenIHDR = true;
        }
        if (type == "IDAT") seenIDAT = true;
        if (type == "IEND") {
            if (len != 0) fail("IEND must be empty");
            seenIEND = true;
            pos += 12 + len;
            break;
        }
        pos += 12 + len;
    }
    if (!seenIHDR) fail("missing IHDR");
    if (!seenIDAT) fail("missing IDAT");
    if (!seenIEND) fail("missing IEND");
    if (pos != png.size()) fail("trailing bytes after IEND");
    return {w, h};
}
} // namespace PNG

// ---------------------------------------------------------------- resources.arsc (binary resource table)
// ResStringPool's UTF-8 encoding stores two lengths ahead of each string: the
// length in UTF-16 code units (what the framework counts characters with) and
// the length in bytes. Both are one or two bytes, high bits first, and 0x7FFF
// is the format's ceiling — a longer string is rejected rather than silently
// truncated into something a reader would mis-slice.
static size_t utf16CodeUnits(const std::string& s) {
    size_t units = 0;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0; size_t n = 0;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1Fu; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0Fu; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07u; n = 4; }
        else throw Error("resource string is not valid UTF-8 (bad lead byte)");
        if (n > s.size() - i) throw Error("resource string is not valid UTF-8 (truncated sequence)");
        for (size_t k = 1; k < n; ++k) {
            const unsigned char cc = (unsigned char)s[i + k];
            if ((cc & 0xC0) != 0x80) throw Error("resource string is not valid UTF-8 (bad continuation byte)");
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if ((n == 2 && cp < 0x80) || (n == 3 && cp < 0x800) || (n == 4 && cp < 0x10000))
            throw Error("resource string is not valid UTF-8 (overlong sequence)");
        if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            throw Error("resource string is not valid UTF-8 (invalid code point)");
        units += (cp >= 0x10000) ? 2 : 1;
        i += n;
    }
    return units;
}
static void encPoolLen(std::vector<uint8_t>& o, size_t n) {
    if (n > 0x7FFFu) throw Error("resource string is too long for ResStringPool (max 32767)");
    if (n < 0x80) o.push_back((uint8_t)n);
    else { o.push_back((uint8_t)(0x80 | ((n >> 8) & 0x7Fu))); o.push_back((uint8_t)(n & 0xFFu)); }
}
static void encPoolStr(std::vector<uint8_t>& o, const std::string& s) {
    const size_t units = utf16CodeUnits(s);
    encPoolLen(o, units); encPoolLen(o, s.size());   // character count, then byte count
    o.insert(o.end(), s.begin(), s.end()); o.push_back(0x00);
}
namespace ARSC {
static void encStr(std::vector<uint8_t>& o, const std::string& s) { encPoolStr(o, s); }
static std::vector<uint8_t> stringPool(const std::vector<std::string>& strings) {
    std::vector<uint8_t> offs, data; size_t pos = 0;
    for (const std::string& s : strings) {
        put32(offs, (uint32_t)pos);
        size_t before = data.size(); encStr(data, s); pos += data.size() - before;
    }
    size_t count = strings.size(), stringsStart = 28 + 4 * count;
    while (((stringsStart + data.size()) & 3) != 0) data.push_back(0x00);
    std::vector<uint8_t> sp;
    put16(sp, 0x0001); put16(sp, 28); put32(sp, (uint32_t)(stringsStart + data.size()));
    put32(sp, (uint32_t)count); put32(sp, 0);
    put32(sp, 0x00000100u);                     // UTF8_FLAG — same encoding as the AXML pool
    put32(sp, (uint32_t)stringsStart); put32(sp, 0);
    sp.insert(sp.end(), offs.begin(), offs.end()); sp.insert(sp.end(), data.begin(), data.end());
    return sp;
}
static void patchSize(std::vector<uint8_t>& c, uint32_t size) {
    c[4] = (uint8_t)(size & 0xFF);         c[5] = (uint8_t)((size >> 8) & 0xFF);
    c[6] = (uint8_t)((size >> 16) & 0xFF); c[7] = (uint8_t)((size >> 24) & 0xFF);
}
// A resource table entry: one (type, name) pair and the value the framework
// reads for it.
//
// v0.23.7-dev: the table used to be one drawable written by a function with
// three string arguments, which is to say it was not a table at all — it could
// not hold a second resource of any kind. It now holds an ordered list, and
// two kinds of value, because the framework reads them differently:
//
//   File   — TYPE_STRING whose data indexes the global pool, which holds a path
//            *inside the APK*. The AssetManager opens that path.
//   Inline — TYPE_STRING whose data indexes the global pool, which holds the
//            string itself. Nothing is opened: the table is the value. This is
//            what a string resource is, and it is why a label belongs in here
//            rather than spelled out in the manifest.
//
// The two are the same on the wire. The difference is what the string in the
// pool happens to name.
struct MapItem {
    uint32_t key = 0;
    uint8_t valueType = 0x03;
    uint32_t data = 0;
    std::string stringValue;
    bool hasString = false;
};
// One configuration variant of a resource. config is the
// 56-byte ResTable_config (empty = default configuration,
// emitted as all-zero). Simple values carry a Res_value
// (type + data, or a global-pool string); complex values
// (style/attr/array bags) carry a parent id + map items.
struct ConfigValue {
    std::vector<uint8_t> config;
    uint8_t valueType = 0x03;
    uint32_t data = 0;
    std::string stringValue;
    bool hasString = false;
    bool isComplex = false;
    uint32_t parentId = 0;
    std::vector<MapItem> mapItems;
    uint16_t entryFlags = 0;
};
struct Entry {
    std::string type;      // "drawable", "string", ...
    std::string name;      // "ic_launcher", "app_name", ...
    std::vector<ConfigValue> configs;  // at least the default
};
struct Table {
    std::vector<Entry> entries;
    std::vector<std::string> types;   // distinct type names, in type-id order
    void add(const Entry& e) {
        // A second entry with the same type and name would get a different id
        // but resId() would keep returning the first, so one of them could
        // never be reached. Refuse rather than build an ambiguous table.
        for (const auto& x : entries)
            if (x.type == e.type && x.name == e.name)
                throw Error("duplicate resource " + e.type + "/" + e.name);
        if (e.configs.empty())
            throw Error("resource " + e.type + "/" + e.name +
                        " has no configuration variant");
        bool known = false;
        for (const auto& t : types) if (t == e.type) known = true;
        if (!known) types.push_back(e.type);
        entries.push_back(e);
    }
    // 0xPPTTEEEE. Type ids start at 1 (0 is reserved) and are handed out in
    // order of first appearance, so the order resources are added in is the
    // order they appear in the table and the order their ids come out in.
    // Returns 0 when the pair is not in the table: the caller is asking for an
    // id it did not put there.
    uint32_t resId(const std::string& type, const std::string& name) const {
        size_t ti = 0; bool found = false;
        for (size_t i = 0; i < types.size(); ++i) if (types[i] == type) { ti = i; found = true; break; }
        if (!found) return 0;
        uint32_t idx = 0;
        for (const auto& e : entries) {
            if (e.type != type) continue;
            if (e.name == name) return (0x7fu << 24) | ((uint32_t)(ti + 1) << 16) | idx;
            ++idx;
        }
        return 0;
    }
};
// One type's worth of a table: the entries whose type is `t`, in id order.
static std::vector<const Entry*> entriesOfType(const Table& tb, const std::string& t) {
    std::vector<const Entry*> v;
    for (const auto& e : tb.entries) if (e.type == t) v.push_back(&e);
    return v;
}
// ResTable_config field -> ResTable_typeSpec config-mask bit
// (frameworks/base ResourceTypes.h CONFIG_*; verified against
// aapt2 output: a night variant sets UI_MODE|VERSION = 0x1400,
// a -v21 variant sets VERSION = 0x0400). The mask tells the
// runtime which configuration axes an entry varies by.
static uint32_t configMaskDiff(const std::vector<uint8_t>& a,
                               const std::vector<uint8_t>& b) {
    auto byteAt = [](const std::vector<uint8_t>& c, size_t i) -> uint32_t {
        return i < c.size() ? c[i] : 0;
    };
    auto u16At = [&](const std::vector<uint8_t>& c, size_t i) -> uint32_t {
        return byteAt(c, i) | (byteAt(c, i + 1) << 8);
    };
    uint32_t mask = 0;
    if (u16At(a, 4) != u16At(b, 4)) mask |= 0x0001;    // MCC
    if (u16At(a, 6) != u16At(b, 6)) mask |= 0x0002;    // MNC
    bool locale = false;
    for (size_t i = 8; i < 12; ++i) locale |= byteAt(a, i) != byteAt(b, i);
    for (size_t i = 36; i < 48; ++i) locale |= byteAt(a, i) != byteAt(b, i);
    if (locale) mask |= 0x0004;                        // LOCALE
    if (byteAt(a, 13) != byteAt(b, 13)) mask |= 0x0008;   // TOUCHSCREEN
    if (byteAt(a, 16) != byteAt(b, 16)) mask |= 0x0010;   // KEYBOARD
    if (byteAt(a, 18) & 0x03) { /* inputFlags low bits: keyboardHidden */ }
    if ((byteAt(a, 18) & 0x03) != (byteAt(b, 18) & 0x03))
        mask |= 0x0020;                                // KEYBOARD_HIDDEN
    if (byteAt(a, 17) != byteAt(b, 17)) mask |= 0x0040;   // NAVIGATION
    if (byteAt(a, 12) != byteAt(b, 12)) mask |= 0x0080;   // ORIENTATION
    if (u16At(a, 14) != u16At(b, 14)) mask |= 0x0100;     // DENSITY
    if (u16At(a, 20) != u16At(b, 20) || u16At(a, 22) != u16At(b, 22) ||
        u16At(a, 32) != u16At(b, 32) || u16At(a, 34) != u16At(b, 34))
        mask |= 0x0200;                                // SCREEN_SIZE
    if (u16At(a, 24) != u16At(b, 24) || u16At(a, 26) != u16At(b, 26))
        mask |= 0x0400;                                // VERSION
    if (byteAt(a, 28) != byteAt(b, 28) || byteAt(a, 48) != byteAt(b, 48))
        mask |= 0x0800;                                // SCREEN_LAYOUT
    if (byteAt(a, 29) != byteAt(b, 29)) mask |= 1u << 12;  // UI_MODE
    if (u16At(a, 30) != u16At(b, 30)) mask |= 0x2000;     // SMALLEST_SCREEN_SIZE
    if ((byteAt(a, 28) & 0xC0) != (byteAt(b, 28) & 0xC0))
        mask |= 0x4000;                                // LAYOUTDIR
    if (byteAt(a, 49) != byteAt(b, 49)) mask |= 0x10000;  // COLOR_MODE
    return mask;
}
static std::vector<uint8_t> build(const std::string& pkgName, const Table& table) {
    // Global string pool: every string value in the table, whether it names
    // a file or *is* the value. Interned, because two resources may share one.
    std::vector<std::string> gstrings;
    std::map<std::string, uint32_t> gindex;
    auto gintern = [&](const std::string& s) -> uint32_t {
        auto it = gindex.find(s);
        if (it != gindex.end()) return it->second;
        uint32_t i = (uint32_t)gstrings.size();
        gstrings.push_back(s); gindex[s] = i; return i;
    };
    std::vector<std::string> knames;
    std::map<std::string, uint32_t> kindex;
    auto kintern = [&](const std::string& s) -> uint32_t {
        auto it = kindex.find(s);
        if (it != kindex.end()) return it->second;
        uint32_t i = (uint32_t)knames.size();
        knames.push_back(s); kindex[s] = i; return i;
    };
    const std::vector<uint8_t> defaultConfig(56, 0);
    auto configOf = [&](const ConfigValue& cv) {
        std::vector<uint8_t> cfg =
            cv.config.empty() ? defaultConfig : cv.config;
        if (cfg.size() >= 4) cfg[0] = cfg[1] = cfg[2] = cfg[3] = 0;
        return cfg;
    };
    // Walk the types in id order so the pool, the key pool and the chunks all
    // agree on which entry is which.
    std::vector<std::vector<const Entry*>> byType;
    for (const auto& t : table.types) {
        std::vector<const Entry*> es = entriesOfType(table, t);
        for (const auto* e : es) {
            for (const auto& cv : e->configs) {
                if (cv.hasString) gintern(cv.stringValue);
                for (const auto& item : cv.mapItems)
                    if (item.hasString) gintern(item.stringValue);
            }
            kintern(e->name);
        }
        byType.push_back(std::move(es));
    }
    std::vector<uint8_t> gsp = stringPool(gstrings);
    std::vector<uint8_t> tsp = stringPool(table.types);
    std::vector<uint8_t> ksp = stringPool(knames);

    // One typeSpec + one type chunk per (type, config), in
    // type-id order with a type's configs together: a reader
    // walks this package's chunks in order and the ids have
    // to ascend (the consumer binary-searches type ids, then
    // entry offsets within a chunk). The default config
    // chunk comes first, the rest in config-byte order, so
    // the table is deterministic for a given input set.
    std::vector<uint8_t> chunks;
    for (size_t ti = 0; ti < table.types.size(); ++ti) {
        const uint32_t typeId = (uint32_t)(ti + 1);
        const std::vector<const Entry*>& es = byType[ti];
        const uint32_t n = (uint32_t)es.size();

        std::vector<std::vector<uint8_t>> configs;
        for (const auto* e : es)
            for (const auto& cv : e->configs) {
                std::vector<uint8_t> cfg = configOf(cv);
                if (cfg.size() != 56)
                    throw Error("resource " + e->type + "/" + e->name +
                                " config is " +
                                std::to_string(cfg.size()) +
                                " bytes, not a 56-byte ResTable_config");
                if (std::find(configs.begin(), configs.end(), cfg) ==
                    configs.end())
                    configs.push_back(cfg);
            }
        std::sort(configs.begin(), configs.end(),
                  [&](const std::vector<uint8_t>& a,
                      const std::vector<uint8_t>& b) {
                      bool aDef = a == defaultConfig;
                      bool bDef = b == defaultConfig;
                      if (aDef != bDef) return aDef;
                      return a < b;
                  });

        std::vector<uint8_t> spec;                  // ResTable_typeSpec
        put16(spec, 0x0202); put16(spec, 16); put32(spec, 16 + 4 * n);
        spec.push_back((uint8_t)typeId); spec.push_back(0); put16(spec, 0);
        put32(spec, n);
        for (const auto* e : es) {
            uint32_t mask = 0;
            for (size_t i = 1; i < e->configs.size(); ++i)
                mask |= configMaskDiff(configOf(e->configs[0]),
                                       configOf(e->configs[i]));
            put32(spec, mask);
        }
        chunks.insert(chunks.end(), spec.begin(), spec.end());

        for (const auto& cfg : configs) {
            // ResTable_type: header is 8 (chunk) + 4
            // (id/res0/res1) + 4 (entryCount) + 4
            // (entriesStart) + config, and the entry offsets
            // follow the header. Entries absent in this
            // config carry NO_ENTRY (0xFFFFFFFF) offsets;
            // present offsets ascend by entry id.
            const uint32_t kConfigSize = 56;
            const uint32_t headerSize = 20 + kConfigSize;
            const uint32_t entriesStart = headerSize + 4 * n;
            std::vector<const ConfigValue*> present(n, nullptr);
            for (uint32_t i = 0; i < n; ++i)
                for (const auto& cv : es[i]->configs)
                    if (configOf(cv) == cfg) present[i] = &cv;
            std::vector<uint8_t> type;
            put16(type, 0x0201); put16(type, (uint16_t)headerSize);
            put32(type, 0);
            type.push_back((uint8_t)typeId); type.push_back(0);
            put16(type, 0);
            put32(type, n);
            put32(type, entriesStart);
            std::vector<uint8_t> cfgBytes = cfg;
            cfgBytes[0] = (uint8_t)kConfigSize;
            cfgBytes[1] = cfgBytes[2] = cfgBytes[3] = 0;
            type.insert(type.end(), cfgBytes.begin(), cfgBytes.end());
            uint32_t run = 0;
            for (uint32_t i = 0; i < n; ++i) {
                if (!present[i]) {
                    put32(type, 0xFFFFFFFFu);  // NO_ENTRY
                    continue;
                }
                put32(type, run);
                run += present[i]->isComplex
                           ? 16 + 12 * (uint32_t)present[i]->mapItems.size()
                           : 8 + 8;
            }
            for (uint32_t i = 0; i < n; ++i) {
                if (!present[i]) continue;
                const ConfigValue& cv = *present[i];
                const Entry& e = *es[i];
                if (cv.isComplex) {
                    // ResTable_entry size=16, FLAG_COMPLEX,
                    // then parent + count, then maps sorted
                    // by key id ascending: Android
                    // binary-searches the map by name id, so
                    // an out-of-order item reads as absent.
                    std::vector<MapItem> items = cv.mapItems;
                    std::sort(items.begin(), items.end(),
                              [](const MapItem& a, const MapItem& b) {
                                  return a.key < b.key;
                              });
                    for (size_t k = 1; k < items.size(); ++k)
                        if (items[k].key == items[k - 1].key)
                            throw Error(
                                "duplicate map key in resource " +
                                e.type + "/" + e.name);
                    put16(type, 16);
                    put16(type, (uint16_t)(0x0001 | cv.entryFlags));
                    put32(type, kintern(e.name));
                    put32(type, cv.parentId);
                    put32(type, (uint32_t)items.size());
                    for (const auto& item : items) {
                        put32(type, item.key);
                        put16(type, 8); type.push_back(0);
                        type.push_back(item.valueType);
                        put32(type, item.hasString
                                        ? gintern(item.stringValue)
                                        : item.data);
                    }
                    continue;
                }
                put16(type, 8); put16(type, cv.entryFlags);
                put32(type, kintern(e.name));
                put16(type, 8); type.push_back(0);
                type.push_back(cv.valueType);
                put32(type, cv.hasString ? gintern(cv.stringValue)
                                         : cv.data);
            }
            patchSize(type, (uint32_t)type.size());
            chunks.insert(chunks.end(), type.begin(), type.end());
        }
    }

    std::vector<uint8_t> pkg;
    put16(pkg, 0x0200); put16(pkg, 288); put32(pkg, 0);
    put32(pkg, 0x7f);                               // application package id
    for (int i = 0; i < 128; ++i) put16(pkg, (uint16_t)((size_t)i < pkgName.size() ? pkgName[i] : 0));
    put32(pkg, 288);                                // typeStrings
    put32(pkg, (uint32_t)table.types.size());       // lastPublicType
    put32(pkg, 288 + (uint32_t)tsp.size());         // keyStrings
    put32(pkg, (uint32_t)knames.size());            // lastPublicKey
    put32(pkg, 0);                                  // typeIdOffset
    pkg.insert(pkg.end(), tsp.begin(), tsp.end());
    pkg.insert(pkg.end(), ksp.begin(), ksp.end());
    pkg.insert(pkg.end(), chunks.begin(), chunks.end());
    patchSize(pkg, (uint32_t)pkg.size());

    std::vector<uint8_t> out;
    put16(out, 0x0002); put16(out, 12); put32(out, 0);
    put32(out, 1);                                  // packageCount
    out.insert(out.end(), gsp.begin(), gsp.end());
    out.insert(out.end(), pkg.begin(), pkg.end());
    patchSize(out, (uint32_t)out.size());
    return out;
}
} // namespace ARSC

// ---------------------------------------------------------------- AXML (binary AndroidManifest)
namespace AXML {
static uint32_t ATTRID(const std::string& n) {
    if (n=="package") return 0u;              // 非 android:* 属性，无资源 ID —— 框架按字符串名匹配
    if (n=="versionCode") return 0x0101021Bu;
    if (n=="versionName") return 0x0101021Cu;
    if (n=="minSdkVersion") return 0x0101020Cu;
    if (n=="targetSdkVersion") return 0x01010270u;
    if (n=="label") return 0x01010001u;
    if (n=="hasCode") return 0x0101000Cu;
    if (n=="debuggable") return 0x0101000Fu;
    if (n=="name") return 0x01010003u;
    if (n=="exported") return 0x01010010u;
    if (n=="configChanges") return 0x0101001Fu;
    if (n=="value") return 0x01010024u;
    if (n=="theme") return 0x01010000u;
    if (n=="icon") return 0x01010002u;
    if (n=="extractNativeLibs") return 0x010104EAu;
    return 0;
}
struct Builder {
    std::vector<std::string> attrNames, others;
    std::vector<uint32_t> attrResids;
    std::map<std::string,int> idxMap;
    int nsUriIdx = -1, nsPrefixIdx = -1;
    int strIdx(const std::string& s, bool isAttr) {
        if (idxMap.count(s)) return idxMap[s];
        if (isAttr) { attrNames.push_back(s); attrResids.push_back(ATTRID(s)); }
        else others.push_back(s);
        int off = isAttr ? 0 : (int)attrNames.size();
        int i = off + (int)(isAttr ? attrNames.size()-1 : others.size()-1);
        idxMap[s] = i; return i;
    }
    void encLen(std::vector<uint8_t>& o, size_t n) { encPoolLen(o, n); }
    void encStr(std::vector<uint8_t>& o, const std::string& s) { encPoolStr(o, s); }
    struct Node { std::string name; std::vector<std::vector<std::string>> attrs; std::vector<Node> children; };
    std::vector<uint8_t> attrBytes(const std::string& aname, const std::string& kind, const std::string& val) {
        int nameIdx = strIdx(aname, true);
        std::vector<uint8_t> a;
        uint32_t ns = (aname=="package") ? 0xFFFFFFFFu : (uint32_t)nsUriIdx;
        uint32_t rawVal = 0xFFFFFFFFu; uint8_t dtype; uint32_t data = 0;
        if (kind=="str") { int vi = strIdx(val, false); rawVal = (uint32_t)vi; dtype=0x03; data=(uint32_t)vi; }
        else if (kind=="int") { dtype=0x10; data=(uint32_t)std::stoul(val); }
        else if (kind=="hex") { dtype=0x11; data=(uint32_t)std::stoul(val, nullptr, 0); }
        // TYPE_REFERENCE: the value is a resource id, not a number. Writing it
        // as TYPE_INT_HEX would make the id look right in a hex dump and still
        // resolve to nothing at runtime.
        else if (kind=="ref") { dtype=0x01; data=(uint32_t)std::stoul(val, nullptr, 0); }
        else { dtype=0x12; data=(val=="true")?0xFFFFFFFFu:0; }
        put32(a, ns); put32(a, (uint32_t)nameIdx); put32(a, rawVal);
        put16(a, 8); a.push_back(0x00); a.push_back(dtype); put32(a, data);
        return a;
    }
    std::vector<uint8_t> element(const Node& n) {
        int nameIdx = strIdx(n.name, false);
        // Attributes in ascending resource-id order: Android's
        // attribute lookup binary-searches the id sequence, so an
        // out-of-order attribute reads as absent (P6 demo4 round
        // 2: exported after configChanges -> installer reported
        // exported missing). No-id attributes (package) sort
        // first with id 0, as in aapt2 output; stable sort keeps
        // their relative order.
        std::vector<std::vector<std::string>> attrs = n.attrs;
        std::stable_sort(attrs.begin(), attrs.end(),
                         [](const std::vector<std::string>& x,
                            const std::vector<std::string>& y) {
                             return ATTRID(x[0]) < ATTRID(y[0]);
                         });
        std::vector<uint8_t> ab;
        for (auto& a : attrs) { auto x = attrBytes(a[0], a[1], a[2]); ab.insert(ab.end(), x.begin(), x.end()); }
        size_t acount = n.attrs.size();
        std::vector<uint8_t> start;
        put16(start, 0x0102); put16(start, 16); put32(start, (uint32_t)(36 + ab.size()));
        put32(start, 0); put32(start, 0xFFFFFFFFu); put32(start, 0xFFFFFFFFu); put32(start, (uint32_t)nameIdx);
        put16(start, 20); put16(start, 20); put16(start, (uint16_t)acount); put16(start, 0); put16(start, 0); put16(start, 0);
        std::vector<uint8_t> inner; for (auto& c : n.children) { std::vector<uint8_t> ec = element(c); inner.insert(inner.end(), ec.begin(), ec.end()); }
        std::vector<uint8_t> end;
        put16(end, 0x0103); put16(end, 16); put32(end, 24); put32(end, 0); put32(end, 0xFFFFFFFFu);
        put32(end, 0xFFFFFFFFu); put32(end, (uint32_t)nameIdx);
        std::vector<uint8_t> out; out.insert(out.end(), start.begin(), start.end()); out.insert(out.end(), ab.begin(), ab.end());
        out.insert(out.end(), inner.begin(), inner.end()); out.insert(out.end(), end.begin(), end.end());
        return out;
    }
    std::vector<uint8_t> build(const Node& root) {
        std::function<void(const Node&)> pre = [&](const Node& n){ for (auto& a : n.attrs) strIdx(a[0], true); for (auto& c : n.children) pre(c); };
        pre(root);
        nsUriIdx = strIdx("http://schemas.android.com/apk/res/android", false);
        nsPrefixIdx = strIdx("android", false);
        std::vector<uint8_t> body = element(root);
        std::vector<std::string> all = attrNames; all.insert(all.end(), others.begin(), others.end());
        std::vector<uint8_t> offs, data; size_t pos = 0;
        for (auto& s : all) {
            put32(offs, (uint32_t)pos);
            size_t before=data.size(); encStr(data, s); pos += (data.size()-before);
        }
        size_t count = all.size(); size_t stringsStart = 28 + 4*count;
        while (((stringsStart + data.size()) & 3) != 0) data.push_back(0x00);
        size_t spSize = stringsStart + data.size();
        std::vector<uint8_t> sp;
        put16(sp, 0x0001); put16(sp, 28); put32(sp, (uint32_t)spSize); put32(sp, (uint32_t)count);
        put32(sp, 0); put32(sp, 0x00000100); put32(sp, (uint32_t)stringsStart); put32(sp, 0);
        sp.insert(sp.end(), offs.begin(), offs.end()); sp.insert(sp.end(), data.begin(), data.end());
        std::vector<uint8_t> rm;
        put16(rm, 0x0180); put16(rm, 8); put32(rm, (uint32_t)(8 + 4*attrResids.size()));
        for (auto r : attrResids) put32(rm, r);
        auto nsChunk=[&](uint16_t t){ std::vector<uint8_t> c; put16(c, t); put16(c, 16); put32(c, 24); put32(c, 0); put32(c, 0xFFFFFFFFu); put32(c, (uint32_t)nsPrefixIdx); put32(c, (uint32_t)nsUriIdx); return c; };
        std::vector<uint8_t> nsStart = nsChunk(0x0100), nsEnd = nsChunk(0x0101);
        size_t total = 8 + sp.size() + rm.size() + nsStart.size() + body.size() + nsEnd.size();
        std::vector<uint8_t> hdr; put16(hdr, 0x0003); put16(hdr, 8); put32(hdr, (uint32_t)total);
        std::vector<uint8_t> out; out.insert(out.end(), hdr.begin(), hdr.end()); out.insert(out.end(), sp.begin(), sp.end());
        out.insert(out.end(), rm.begin(), rm.end()); out.insert(out.end(), nsStart.begin(), nsStart.end());
        out.insert(out.end(), body.begin(), body.end()); out.insert(out.end(), nsEnd.begin(), nsEnd.end());
        return out;
    }
};
// How the app name is spelled in the manifest (v0.23.7-dev).
//
// The aapt way is a resource id: `android:label` is a TYPE_REFERENCE into
// resources.arsc, so the name lives in exactly one place next to the icon. The
// framework resolves it, so an installed app shows the name either way.
//
// The default here is the *other* spelling, TYPE_STRING, because a reference is
// only a promise to go open the table, and a third-party APK viewer that parses
// the binary manifest and stops there never opens it — it shows a blank name
// for an app that is perfectly fine on the device. Both spellings are valid
// AXML; the literal is the one every consumer can read.
//
// `--label-as-reference` asks for the aapt spelling back. The table still holds
// string/app_name either way, and validate_apk.py [4d] checks that the two
// spellings agree, so they cannot drift apart unnoticed.
static std::vector<uint8_t> nativeActivity(const std::string& pkg, int verCode,
                                           const std::string& verName, int minSdk, int targetSdk,
                                           const std::string& libName, uint32_t iconResId,
                                           uint32_t labelResId,
                                           const std::string& labelLiteral,
                                           bool debuggable = false,
                                           const std::vector<std::string>& permissions = {},
                                           const std::vector<std::string>& queryIntents = {},
                                           bool extractNativeLibs = false) {
    char labelId[32]; std::snprintf(labelId, sizeof labelId, "0x%08X", labelResId);
    Builder b; Builder::Node activity; activity.name="activity";
    // v0.23.81-dev (H-1): 0x1F90 = KEYBOARD|ORIENTATION|SCREEN_LAYOUT|UI_MODE|
    // SCREEN_SIZE|SMALLEST_SCREEN_SIZE|DENSITY. AsterUI handles all of these
    // in onConfigurationChanged/onNativeWindowResized, so the Activity must
    // not be recreated (and lose its navigation/text state) for them.
    activity.attrs={{"name","str","android.app.NativeActivity"},{"label","ref",labelId},{"exported","bool","true"},{"configChanges","hex","0x1F90"}};
    if(!labelLiteral.empty()) activity.attrs[1]={"label","str",labelLiteral};
    Builder::Node metadata; metadata.name="meta-data";
    metadata.attrs={{"name","str","android.app.lib_name"},{"value","str",libName}};
    Builder::Node itfilter; itfilter.name="intent-filter";
    Builder::Node action; action.name="action"; action.attrs={{"name","str","android.intent.action.MAIN"}};
    Builder::Node category; category.name="category"; category.attrs={{"name","str","android.intent.category.LAUNCHER"}};
    itfilter.children={action,category}; activity.children={metadata,itfilter};
    Builder::Node application; application.name="application";
    // v0.23.61-dev: a shipped APK must not be debuggable; the flag is opt-in.
    application.attrs={{"label","ref",labelId},{"hasCode","bool","false"},
                       {"debuggable","bool",debuggable ? "true" : "false"}};
    // Compressed packaging: the .so is deflated in the archive, so
    // the installer must extract it (extractNativeLibs=true).
    // Attribute order in the emitted table is by resource ID
    // (Builder sorts), so appending here is safe.
    if (extractNativeLibs)
        application.attrs.push_back({"extractNativeLibs","bool","true"});
    if(!labelLiteral.empty()) application.attrs[0]={"label","str",labelLiteral};
    if (iconResId) {
        char id[32]; std::snprintf(id, sizeof id, "0x%08X", iconResId);
        application.attrs.insert(application.attrs.begin() + 1, {"icon","ref",id});
    }
    application.children={activity};
    Builder::Node usesSdk; usesSdk.name="uses-sdk";
    usesSdk.attrs={{"minSdkVersion","int",std::to_string(minSdk)},{"targetSdkVersion","int",std::to_string(targetSdk)}};
    Builder::Node manifest; manifest.name="manifest";
    manifest.attrs={{"package","str",pkg},{"versionCode","int",std::to_string(verCode)},{"versionName","str",verName}};
    // v0.23.82-dev: capability declarations go between uses-sdk and
    // application (the aapt order). One <queries> element holds one
    // <intent> per action. With no capabilities the tree is exactly the old
    // one, so an undeclared build is byte-for-byte unchanged.
    std::vector<Builder::Node> children;
    children.push_back(usesSdk);
    for (const auto& p : permissions) {
        Builder::Node perm; perm.name="uses-permission";
        perm.attrs={{"name","str",p}};
        children.push_back(perm);
    }
    if (!queryIntents.empty()) {
        Builder::Node queries; queries.name="queries";
        for (const auto& a : queryIntents) {
            Builder::Node intent; intent.name="intent";
            Builder::Node action; action.name="action";
            action.attrs={{"name","str",a}};
            intent.children={action};
            queries.children.push_back(intent);
        }
        children.push_back(queries);
    }
    children.push_back(application);
    manifest.children=children;
    return b.build(manifest);
}
} // namespace AXML

// ---------------------------------------------------------------- Manifest capabilities
// v0.23.82-dev: Manifest capability ticks (SYSTEM-CAPABILITIES-DESIGN.md §4
// item 8). A capability is a feature tick: `capability <name>` in aster.proj,
// or --capability on the build-apk command line. The compiler expands it
// into the <uses-permission> / <queries> declarations the feature needs, in
// first-seen order, deduped. The expansion is not trimmed by targetSdk:
// declaring a permission the runtime ignores is harmless, while trimming
// would make "ticked but absent" indistinguishable from a table bug — and
// the packaging self-check in buildApk exists to catch exactly that drift.
// The overlay window (SYSTEM_ALERT_WINDOW) has no tick: declaring it in
// the manifest does not authorise anything (the user grants it in
// Settings), so there is nothing for a tick to generate.
namespace ManifestCaps {
static const char* kNotifyPermission = "android.permission.POST_NOTIFICATIONS";
static const char* kWifiPermissions[] = {
    "android.permission.ACCESS_FINE_LOCATION",
    "android.permission.CHANGE_WIFI_STATE",
    "android.permission.ACCESS_WIFI_STATE",
};
static const char* kTtsAction = "android.intent.action.TTS_SERVICE";
static const char* kWebviewPermission = "android.permission.INTERNET";
bool isKnown(const std::string& cap) {
    return cap == "notify" || cap == "wifi-scan" || cap == "tts" || cap == "webview";
}
const char* knownList() { return "notify, wifi-scan, tts, webview"; }
static void append(const std::string& cap, std::vector<std::string>& perms,
                   std::vector<std::string>& intents) {
    if (cap == "notify") perms.push_back(kNotifyPermission);
    else if (cap == "wifi-scan") for (const char* p : kWifiPermissions) perms.push_back(p);
    else if (cap == "tts") intents.push_back(kTtsAction);
    else if (cap == "webview") perms.push_back(kWebviewPermission);
}
// Expand a capability list into ordered, deduped declarations (first-seen
// order). Callers validate unknown names before this is reached.
void resolve(const std::vector<std::string>& caps,
                    std::vector<std::string>& permsOut, std::vector<std::string>& intentsOut) {
    std::vector<std::string> perms, intents;
    for (const auto& c : caps) append(c, perms, intents);
    auto dedup = [](const std::vector<std::string>& in, std::vector<std::string>& out) {
        for (const auto& s : in) {
            bool seen = false;
            for (const auto& o : out) if (o == s) { seen = true; break; }
            if (!seen) out.push_back(s);
        }
    };
    dedup(perms, permsOut);
    dedup(intents, intentsOut);
}
} // namespace ManifestCaps

// ---------------------------------------------------------------- DEFLATE
// Self-written RFC 1951 deflate encoder + inflate decoder for ZIP
// entry compression (default packaging, 2026-12-14). No zlib: the
// compiler stays self-contained (no external toolchain or library
// dependency on the user's machine, static or dynamic). The
// encoder is LZ77 with hash chains and lazy matching, dynamic or
// fixed Huffman per block whichever is smaller; the decoder is
// the spec-shaped inflate the packaging self-verifier uses to
// recompute CRC/digests of compressed entries, and buildApk
// round-trips every compressed entry through it before signing,
// so an encoder defect is a named build error, never a silently
// corrupt package (fail-closed; no fallback to STORED on error --
// STORED is chosen only when deflate would not shrink the entry,
// or for resources.arsc, which the platform mmaps).
namespace Deflate {

struct BitWriter {
    std::vector<uint8_t> out;
    uint64_t bitbuf = 0;
    int bitcnt = 0;
    void bits(uint32_t value, int count) {
        // 64-bit accumulator (perf-energy6-joint): a code plus
        // its extra bits can be queued in two calls without
        // the byte-at-a-time drain forcing a push per call;
        // the emitted byte stream is unchanged.
        bitbuf |= uint64_t(value) << bitcnt;
        bitcnt += count;
        while (bitcnt >= 8) {
            out.push_back(uint8_t(bitbuf & 0xff));
            bitbuf >>= 8;
            bitcnt -= 8;
        }
    }
    void finish() {
        if (bitcnt > 0) {
            out.push_back(uint8_t(bitbuf & 0xff));
            bitbuf = 0;
            bitcnt = 0;
        }
    }
};

inline uint32_t reverseBits(uint32_t code, int len) {
    uint32_t r = 0;
    for (int i = 0; i < len; i++) {
        r = (r << 1) | (code & 1u);
        code >>= 1;
    }
    return r;
}

// Length-limited Huffman code lengths from frequencies, by
// package-merge (2026-12-16). The previous tree + overflow
// redistribution (zlib gen_bitlen shape) could emit an
// overfull code (Kraft sum > 1) for skewed frequencies once a
// block held many rare symbols -- the block-split trials in
// compress() exposed it on a 234 KB inspect .so (deflate
// round-trip mismatch, build refused). Package-merge yields
// an exact complete code whenever at least two symbols are
// used and used <= 2^maxLen (288 <= 2^15, 19 <= 2^7 here).
inline void codeLengths(const uint32_t* freq, int n, int maxLen,
                        uint8_t* lengths) {
    std::memset(lengths, 0, size_t(n));
    int used = 0, lastUsed = -1;
    for (int i = 0; i < n; i++)
        if (freq[i]) { used++; lastUsed = i; }
    if (used == 0) return;
    if (used == 1) { lengths[lastUsed] = 1; return; }
    // Leaves sorted by (frequency, symbol) for determinism.
    // Items are arena nodes (leaf symbol, or a package of two
    // earlier nodes): the previous form carried a symbol
    // vector per item and copied it on every merge round,
    // which made codeLengths -- called three times per
    // emitted block, and emit trials emit many blocks --
    // mostly allocation. The pairing, merge order and
    // tie-breaking below are unchanged, so the lengths are
    // identical; only the representation is cheaper.
    struct Node { uint64_t weight; int sym; int left; int right; };
    // Scratch reused across calls (perf-energy6-joint):
    // codeLengths runs three times per emitted/trial block
    // and the emit trials call it for every tree node, so
    // the arena/list vectors were allocation churn. The
    // function is not reentrant; thread_local keeps the
    // greedy-emit worker and the DP thread apart.
    thread_local std::vector<Node> arena;
    thread_local std::vector<int> leaves, cur, next, packages,
        stack;
    arena.clear();
    leaves.clear();
    arena.reserve(size_t(used) * size_t(maxLen));
    for (int i = 0; i < n; i++)
        if (freq[i]) {
            leaves.push_back((int)arena.size());
            arena.push_back({freq[i], i, -1, -1});
        }
    std::sort(leaves.begin(), leaves.end(),
              [&](int a, int b) {
                  if (arena[a].weight != arena[b].weight)
                      return arena[a].weight < arena[b].weight;
                  return arena[a].sym < arena[b].sym;
              });
    cur.assign(leaves.begin(), leaves.end());
    for (int iter = 1; iter < maxLen; iter++) {
        packages.clear();
        packages.reserve(cur.size() / 2);
        for (size_t i = 0; i + 1 < cur.size(); i += 2) {
            packages.push_back((int)arena.size());
            arena.push_back({arena[cur[i]].weight +
                                 arena[cur[i + 1]].weight,
                             -1, cur[i], cur[i + 1]});
        }
        // Merge leaves and packages by weight (leaves first on
        // ties, keeping the result deterministic).
        next.clear();
        next.reserve(leaves.size() + packages.size());
        size_t a = 0, b = 0;
        while (a < leaves.size() || b < packages.size()) {
            if (b == packages.size() ||
                (a < leaves.size() &&
                 arena[leaves[a]].weight <= arena[packages[b]].weight))
                next.push_back(leaves[a++]);
            else
                next.push_back(packages[b++]);
        }
        cur.swap(next);
    }
    // The first 2*used-2 items of the final list; each symbol's
    // code length is its occurrence count across them.
    size_t take = size_t(2 * used - 2);
    if (take > cur.size()) take = cur.size();
    stack.clear();
    for (size_t i = 0; i < take; i++) {
        stack.push_back(cur[i]);
        while (!stack.empty()) {
            const Node& node = arena[stack.back()];
            stack.pop_back();
            if (node.sym >= 0) {
                lengths[node.sym]++;
            } else {
                stack.push_back(node.left);
                stack.push_back(node.right);
            }
        }
    }
}

// Canonical codes (bit-reversed for the LSB-first writer).
inline void canonicalCodes(const uint8_t* lengths, int n,
                           uint32_t* codes) {
    uint32_t blCount[16] = {}, nextCode[16] = {};
    for (int i = 0; i < n; i++)
        if (lengths[i]) blCount[lengths[i]]++;
    uint32_t code = 0;
    for (int bits = 1; bits < 16; bits++) {
        code = (code + blCount[bits - 1]) << 1;
        nextCode[bits] = code;
    }
    for (int i = 0; i < n; i++) {
        if (lengths[i])
            codes[i] = reverseBits(nextCode[lengths[i]]++, lengths[i]);
        else
            codes[i] = 0;
    }
}

struct Symbol {
    uint16_t lit;   // literal byte, or 257..285 length code
    uint16_t dist;  // distance code 0..29 (matches only)
    uint16_t lenExtraVal;
    uint16_t distExtraVal;
};

inline const uint16_t kLenBase[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
inline const uint8_t kLenExtra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
inline const uint16_t kDistBase[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
    8193, 12289, 16385, 24577};
inline const uint8_t kDistExtra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

inline int lengthCode(int len, int& extraVal) {
    int code = 28;
    while (code > 0 && kLenBase[code] > len) code--;
    extraVal = len - kLenBase[code];
    return 257 + code;
}
inline int distCode(int dist, int& extraVal) {
    int code = 29;
    while (code > 0 && kDistBase[code] > dist) code--;
    extraVal = dist - kDistBase[code];
    return code;
}

// Block plan (perf-energy6-joint): everything emitBlock
// needs, computed once per segment -- frequencies, code
// lengths, the dynamic-header RLE and the exact total bit
// count of the cheaper (fixed vs dynamic) form. The
// block-split trial tree below used to emit every trial
// segment in full (bit-writing every symbol at every tree
// level, copying the bit writer per node, rescanning the
// symbols twice more for dataBits) just to compare byte
// counts; with the exact bit count it compares
// floor((inBitcnt + bits) / 8) instead and emits only the
// chosen partition, once. The choice rule is unchanged
// (split only when strictly smaller in bytes, whole wins
// ties, recursively), so the emitted stream is identical.
struct BlockRle { uint8_t sym; uint8_t extraBits; uint16_t extraVal; };
struct BlockPlan {
    uint8_t litLen[288];
    uint8_t distLen[30];
    uint8_t clLen[19];
    int hlit = 288, hdist = 30, hclen = 19;
    BlockRle rle[320];
    size_t rleCount = 0;
    uint64_t totalBits = 0;
    bool useFixed = false;
};
inline const uint8_t* fixedLitLengths() {
    static const uint8_t t[288] = {
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
        8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,8,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,
        9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,9,7,7,7,7,7,7,7,7,
        7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,7,8,8,8,8,8,8,8,8};
    return t;
}
inline void planBlockFreq(const uint32_t* litFreqIn,
                          const uint32_t* distFreqIn,
                          BlockPlan& plan) {
    uint32_t litFreq[288], distFreq[30];
    std::memcpy(litFreq, litFreqIn, sizeof(litFreq));
    std::memcpy(distFreq, distFreqIn, sizeof(distFreq));
    litFreq[256]++;
    bool anyDist = false;
    for (int i = 0; i < 30; i++)
        if (distFreq[i]) anyDist = true;
    if (!anyDist) distFreq[0] = 1;  // one distance code, unused
    codeLengths(litFreq, 288, 15, plan.litLen);
    codeLengths(distFreq, 30, 15, plan.distLen);
    if (!anyDist) distFreq[0] = 0;  // dataBits counts real uses
    // Data bits from the frequency tables (was two more
    // symbol scans): extra bits are a function of the
    // length/distance code alone.
    auto dataBits = [&](const uint8_t* ll, const uint8_t* dl) {
        uint64_t total = 0;
        for (int i = 0; i < 288; i++)
            if (litFreq[i])
                total += uint64_t(litFreq[i]) *
                         (ll[i] + (i >= 257 ? kLenExtra[i - 257] : 0));
        for (int i = 0; i < 30; i++)
            if (distFreq[i])
                total += uint64_t(distFreq[i]) *
                         (dl[i] + kDistExtra[i]);
        return total;
    };
    uint8_t fixedDist[30];
    for (int i = 0; i < 30; i++) fixedDist[i] = 5;
    int hlit = 288;
    while (hlit > 257 && plan.litLen[hlit - 1] == 0) hlit--;
    int hdist = 30;
    while (hdist > 1 && plan.distLen[hdist - 1] == 0) hdist--;
    plan.hlit = hlit;
    plan.hdist = hdist;
    // RLE of the length sequence, into the plan's fixed
    // array (at most one entry per sequence byte).
    plan.rleCount = 0;
    {
        uint8_t seq[288 + 30];
        std::memcpy(seq, plan.litLen, size_t(hlit));
        std::memcpy(seq + hlit, plan.distLen, size_t(hdist));
        const size_t seqLen = size_t(hlit + hdist);
        for (size_t i = 0; i < seqLen;) {
            uint8_t v = seq[i];
            size_t run = 1;
            while (i + run < seqLen && seq[i + run] == v) run++;
            if (v == 0) {
                size_t left = run;
                while (left >= 11) {
                    size_t take = std::min<size_t>(left, 138);
                    if (left - take > 0 && left - take < 11)
                        take = left - 11;
                    plan.rle[plan.rleCount++] =
                        {18, 7, uint16_t(take - 11)};
                    left -= take;
                }
                if (left >= 3) {
                    plan.rle[plan.rleCount++] =
                        {17, 3, uint16_t(left - 3)};
                    left = 0;
                }
                while (left--)
                    plan.rle[plan.rleCount++] = {0, 0, 0};
            } else {
                plan.rle[plan.rleCount++] = {v, 0, 0};
                size_t left = run - 1;
                while (left >= 3) {
                    size_t take = std::min<size_t>(left, 6);
                    plan.rle[plan.rleCount++] =
                        {16, 2, uint16_t(take - 3)};
                    left -= take;
                }
                while (left--)
                    plan.rle[plan.rleCount++] = {v, 0, 0};
            }
            i += run;
        }
    }
    uint32_t clFreq[19] = {};
    for (size_t i = 0; i < plan.rleCount; i++)
        clFreq[plan.rle[i].sym]++;
    codeLengths(clFreq, 19, 7, plan.clLen);
    static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6,
                                       10, 5, 11, 4, 12, 3, 13,
                                       2, 14, 1, 15};
    int hclen = 19;
    while (hclen > 4 && plan.clLen[kOrder[hclen - 1]] == 0) hclen--;
    plan.hclen = hclen;
    uint64_t dynBits = 3 + 5 + 5 + 4 + uint64_t(hclen) * 3;
    for (size_t i = 0; i < plan.rleCount; i++)
        dynBits += plan.clLen[plan.rle[i].sym] +
                   plan.rle[i].extraBits;
    dynBits += dataBits(plan.litLen, plan.distLen);
    uint64_t fixedBits =
        3 + dataBits(fixedLitLengths(), fixedDist);
    plan.useFixed = fixedBits <= dynBits;
    plan.totalBits = plan.useFixed ? fixedBits : dynBits;
}
inline void planBlock(const Symbol* syms, size_t symCount,
                      BlockPlan& plan) {
    uint32_t litFreq[288] = {}, distFreq[30] = {};
    for (size_t si = 0; si < symCount; ++si) {
        const Symbol& s = syms[si];
        litFreq[s.lit]++;
        if (s.lit >= 257) distFreq[s.dist]++;
    }
    planBlockFreq(litFreq, distFreq, plan);
}
inline void emitPlan(BitWriter& bw, const BlockPlan& plan,
                     const Symbol* syms, size_t symCount,
                     bool finalBlock) {
    static const uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6,
                                       10, 5, 11, 4, 12, 3, 13,
                                       2, 14, 1, 15};
    bw.bits(finalBlock ? 1 : 0, 1);
    if (plan.useFixed) {
        const uint8_t* fixedLit = fixedLitLengths();
        uint8_t fixedDist[30];
        for (int i = 0; i < 30; i++) fixedDist[i] = 5;
        bw.bits(1, 2);
        uint32_t litCode[288], distCodeArr[30];
        canonicalCodes(fixedLit, 288, litCode);
        canonicalCodes(fixedDist, 30, distCodeArr);
        for (size_t si = 0; si < symCount; ++si) {
            const Symbol& s = syms[si];
            bw.bits(litCode[s.lit], fixedLit[s.lit]);
            if (s.lit >= 257) {
                if (kLenExtra[s.lit - 257])
                    bw.bits(s.lenExtraVal, kLenExtra[s.lit - 257]);
                bw.bits(distCodeArr[s.dist], fixedDist[s.dist]);
                if (kDistExtra[s.dist])
                    bw.bits(s.distExtraVal, kDistExtra[s.dist]);
            }
        }
        bw.bits(litCode[256], fixedLit[256]);
        return;
    }
    bw.bits(2, 2);
    bw.bits(uint32_t(plan.hlit - 257), 5);
    bw.bits(uint32_t(plan.hdist - 1), 5);
    bw.bits(uint32_t(plan.hclen - 4), 4);
    for (int i = 0; i < plan.hclen; i++)
        bw.bits(plan.clLen[kOrder[i]], 3);
    uint32_t clCode[19];
    canonicalCodes(plan.clLen, 19, clCode);
    for (size_t i = 0; i < plan.rleCount; i++) {
        bw.bits(clCode[plan.rle[i].sym], plan.clLen[plan.rle[i].sym]);
        if (plan.rle[i].extraBits)
            bw.bits(plan.rle[i].extraVal, plan.rle[i].extraBits);
    }
    uint32_t litCode[288], distCodeArr[30];
    canonicalCodes(plan.litLen, 288, litCode);
    canonicalCodes(plan.distLen, 30, distCodeArr);
    for (size_t si = 0; si < symCount; ++si) {
        const Symbol& s = syms[si];
        bw.bits(litCode[s.lit], plan.litLen[s.lit]);
        if (s.lit >= 257) {
            if (kLenExtra[s.lit - 257])
                bw.bits(s.lenExtraVal, kLenExtra[s.lit - 257]);
            bw.bits(distCodeArr[s.dist], plan.distLen[s.dist]);
            if (kDistExtra[s.dist])
                bw.bits(s.distExtraVal, kDistExtra[s.dist]);
        }
    }
    bw.bits(litCode[256], plan.litLen[256]);
}
inline void emitBlock(BitWriter& bw, const Symbol* syms, size_t symCount,
                      bool finalBlock) {
    BlockPlan plan;
    planBlock(syms, symCount, plan);
    emitPlan(bw, plan, syms, symCount, finalBlock);
}

// Compress one entry's bytes. Throws Error on any internal
// inconsistency; the caller round-trips the result as well.
//
// Incremental parse reuse (2026-12-16): with a PkgCache, the
// previous raw bytes for this entry name plus its greedy
// symbol parse and per-position longest matches are cached
// (pkg-deflate-<key>.bin). On a one-line edit only the
// changed entry re-deflates, and its changed bytes sit in
// one place: every greedy decision and longest match whose
// lookahead (at most 258 bytes) ends before the first
// differing byte is provably the same decision a fresh
// parse of the new bytes makes, because findMatch reads
// only the window behind the position and 258 bytes ahead
// of it, and the hash chains at a symbol boundary are
// exactly the inserts of all earlier positions. So the
// greedy parse resumes at the last symbol boundary at
// least 260 bytes before the first difference (chains
// rebuilt by re-inserting the prefix, which is cheap), and
// longest matches before that limit are reused; the DP
// repricing and block-split emission still run over the
// whole entry, since Huffman lengths are global. The
// emitted stream is therefore byte-identical to a fresh
// compress() of the same bytes -- this is reuse of parse
// work, not a different (block-structured) stream. A
// missing/corrupt cache file is a fresh parse.
inline std::vector<uint8_t> compress(const uint8_t* p, size_t n,
                                     const std::string& what,
                                     PkgCache* cache = nullptr,
                                     size_t* reuseOut = nullptr) {
    if (n == 0) {
        // One final fixed block: end-of-block only.
        BitWriter bw;
        emitBlock(bw, nullptr, 0, true);
        bw.finish();
        return bw.out;
    }
    // ASTER_TIMING sub-step split for large entries
    // (diagnostic only, same shape as the archive laps).
    static const bool deflateTimingOn = [] {
        const char* e = std::getenv("ASTER_TIMING");
        return e && std::string(e) == "1";
    }();
    auto deflateStart = std::chrono::steady_clock::now();
    auto deflateLap = [&](const char* what2) {
        if (!deflateTimingOn || n < 16384) return;
        auto now = std::chrono::steady_clock::now();
        std::fprintf(stderr,
                     "aster timing-lap: deflate-%-18s %9.1f ms\n",
                     what2,
                     std::chrono::duration<double, std::milli>(
                         now - deflateStart)
                         .count());
        deflateStart = now;
    };
    const int kHashBits = 15;
    const int kHashSize = 1 << kHashBits;
    std::vector<int32_t> head(size_t(kHashSize), -1);
    std::vector<int32_t> prev(n, -1);
    // Hash of every position, computed once sequentially
    // (perf-energy6-joint): insert and findMatch each
    // recomputed it from three scattered byte loads, and a
    // position is hashed up to four times across the greedy
    // and optimal passes. Same hash function, same chains.
    std::vector<uint16_t> hashes;
    if (n >= 8192) {
        hashes.resize(n);
        for (size_t i = 0; i + 2 < n; i++) {
            uint32_t v = uint32_t(p[i]) |
                         (uint32_t(p[i + 1]) << 8) |
                         (uint32_t(p[i + 2]) << 16);
            hashes[i] = uint16_t(
                (v * 2654435761u) >> (32 - kHashBits));
        }
    }
    auto hash3 = [&](size_t i) {
        if (!hashes.empty()) return int(hashes[i]);
        uint32_t v = uint32_t(p[i]) | (uint32_t(p[i + 1]) << 8) |
                     (uint32_t(p[i + 2]) << 16);
        return int((v * 2654435761u) >> (32 - kHashBits));
    };
    auto insert = [&](size_t i) {
        if (i + 2 >= n) return;
        int h = hash3(i);
        prev[i] = head[size_t(h)];
        head[size_t(h)] = int32_t(i);
    };
    // Size squeeze (2026-12-19): the optimal-parse match search
    // walks a much deeper chain than the greedy parse and also
    // records the nearest match (first candidate with len >= 3,
    // i.e. smallest distance). The DP prices both: a shorter
    // match at a small distance can beat the longest match at a
    // far distance once distance-code + extra bits are counted,
    // a candidate the longest-only table could not express.
    // The greedy parse keeps the shallow chain (its stream is
    // only a candidate and the pricing seed; large entries keep
    // the bounded streaming shape).
    // Size-20261219b: the candidate set widens to a small
    // Pareto frontier -- nearest, longest within distance 256,
    // longest within distance 4096, beside the overall longest
    // (cand[0..2] below) -- because the distance code's extra
    // bits step at those ranges and the single nearest match
    // is often a 3-byte stub while a slightly farther one runs
    // long. The quick reject threshold drops to the bucket
    // best for near candidates (the byte past the overall
    // best would hide exactly the shorter-but-nearer matches
    // the frontier exists for), so the frontier is exact and
    // the overall-longest result is unchanged.
    // libdeflate-12 still beat this encoder by 122/212 B on
    // the template .so entries before the widening.
    auto findMatch = [&](size_t i, int& bestLen, int& bestDist,
                         int (*cand)[2] = nullptr,
                         int chainLimit = 128) {
        bestLen = 0;
        bestDist = 0;
        if (cand)
            for (int k = 0; k < 3; k++) cand[k][0] = cand[k][1] = 0;
        if (i + 2 >= n) return;
        int maxLen = int(std::min<size_t>(258, n - i));
        if (maxLen < 3) return;
        int chain = chainLimit;
        int32_t at = head[size_t(hash3(i))];
        size_t limit = i > 32768 ? i - 32768 : 0;
        while (at >= 0 && size_t(at) >= limit && chain-- > 0) {
            const int dist = int(i - size_t(at));
            // Quick reject on the byte past the length this
            // candidate would have to beat: the overall best,
            // and for frontier candidates also their distance
            // bucket's best (2 while the nearest slot is empty,
            // since any len >= 3 fills it). A mismatch there
            // proves len <= threshold, so the candidate can
            // refresh nothing; measuring every near candidate
            // in full tripled match-search time for the same
            // frontier.
            int thresh = bestLen;
            if (cand) {
                if (dist <= 256)
                    thresh = std::min(thresh, cand[1][0]);
                else if (dist <= 4096)
                    thresh = std::min(thresh, cand[2][0]);
                if (cand[0][0] == 0) thresh = std::min(thresh, 2);
            }
            if (thresh == 0 ||
                (thresh < maxLen &&
                 p[size_t(at) + size_t(thresh)] ==
                     p[i + size_t(thresh)])) {
                // Match length, a word at a time while a
                // whole word fits inside maxLen (both reads
                // then stay inside the entry: at < i, so
                // at+len+8 <= at+maxLen < i+maxLen <= n).
                // The measured length is exactly the byte
                // loop's; only the comparison width changes
                // (2026-12-19 energy3).
                int len = 0;
                while (len + 8 <= maxLen) {
                    uint64_t a, b;
                    std::memcpy(&a, p + size_t(at) + size_t(len), 8);
                    std::memcpy(&b, p + i + size_t(len), 8);
                    uint64_t x = a ^ b;
                    if (x) {
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                        len += __builtin_clzll(x) / 8;
#else
                        len += __builtin_ctzll(x) / 8;
#endif
                        break;
                    }
                    len += 8;
                }
                if (len + 8 > maxLen)
                    while (len < maxLen &&
                           p[size_t(at) + size_t(len)] ==
                               p[i + size_t(len)])
                        len++;
                if (len >= 3 && cand) {
                    if (cand[0][0] == 0) {
                        cand[0][0] = len;
                        cand[0][1] = dist;
                    }
                    if (dist <= 256 && len > cand[1][0]) {
                        cand[1][0] = len;
                        cand[1][1] = dist;
                    }
                    if (dist <= 4096 && len > cand[2][0]) {
                        cand[2][0] = len;
                        cand[2][1] = dist;
                    }
                }
                if (len >= 3 && len > bestLen) {
                    bestLen = len;
                    bestDist = dist;
                    if (len >= maxLen) break;
                    if (len >= 32 && chainLimit <= 128)
                        chain = std::min(chain, 16);
                }
            }
            at = prev[size_t(at)];
        }
    };
    // Data packing (2026-12-16): entries up to 256 KiB (every
    // template .so/dex/manifest) get an optimal-parse second
    // pass and block-split trials below; larger entries keep
    // the streaming greedy shape (bounded memory/time).
    const bool optimal = n <= 262144;
    BitWriter bw;
    std::vector<Symbol> syms;
    syms.reserve(65536);
    size_t i = 0;
    // Parse-cache state (see header comment). matchReuse
    // counts leading positions whose cached longest match
    // is reused in the optimal pass below.
    const bool parseCache = cache && cache->enabled() && optimal &&
                            n >= 8192;
    std::string parseCachePath;
    // One packed record per position (perf-energy5-joint):
    // lengths fit u16 (<=258) and distances fit u16 (<=32768),
    // so the cached frontier is 16 B/position, not the old
    // 8 x i32 = 32 B -- the payload is read, SHA-256-tagged,
    // deserialised, rebuilt and rewritten on every edit build,
    // and halving it halves all of that. Symbol end offsets
    // are cumulative lengths, recomputed on load instead of
    // stored. The v4 material orphans v3 payloads.
    struct MatchRec {
        uint16_t mLen, mDist, aLen, aDist, bLen, bDist, cLen, cDist;
    };
    std::vector<MatchRec> cachedMatches;
    size_t matchReuse = 0;
    if (reuseOut) *reuseOut = 0;
    if (parseCache) {
        const std::string material = "pkg-deflate-v4|" + cache->salt +
            "|" + std::string(kVersion) + "|" + what;
        parseCachePath = cache->dir + "/pkg-deflate-" +
            pkgHex(pkgSha256(material)) + ".bin";
        std::vector<uint8_t> payload;
        if (pkgCacheLoad(parseCachePath, payload)) {
            // Payload: u64 rawSize, raw, u64 symCount,
            // symCount x (lit,dist,lenExtra,distExtra u16),
            // u64 matchCount, matchCount x MatchRec (longest,
            // nearest, longest within 256, longest within
            // 4096; size-20261219b). All LE.
            auto rd64 = [&](size_t at) -> uint64_t {
                uint64_t v = 0;
                for (int k = 0; k < 8; ++k)
                    v |= (uint64_t)payload[at + k] << (8 * k);
                return v;
            };
            bool ok = payload.size() >= 16;
            uint64_t oldSize = 0, symCount = 0, matchCount = 0;
            size_t at = 0;
            if (ok) {
                oldSize = rd64(at); at += 8;
                ok = oldSize <= 262144 &&
                     payload.size() >= at + oldSize + 8;
            }
            const uint8_t* oldRaw = ok ? payload.data() + at : nullptr;
            if (ok) {
                at += (size_t)oldSize;
                symCount = rd64(at); at += 8;
                ok = symCount <= oldSize &&
                     payload.size() >= at + symCount * 8 + 8;
            }
            std::vector<Symbol> oldSyms;
            std::vector<uint32_t> oldEnds;
            if (ok) {
                oldSyms.resize((size_t)symCount);
                oldEnds.resize((size_t)symCount);
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                if (symCount)
                    std::memcpy(oldSyms.data(), payload.data() + at,
                                (size_t)symCount * sizeof(Symbol));
#else
                for (uint64_t k = 0; k < symCount; ++k) {
                    auto rd16 = [&](size_t o) -> uint16_t {
                        return (uint16_t)(payload[o] |
                                          (payload[o + 1] << 8));
                    };
                    oldSyms[(size_t)k] = Symbol{
                        rd16(at + k * 8), rd16(at + k * 8 + 2),
                        rd16(at + k * 8 + 4), rd16(at + k * 8 + 6)};
                }
#endif
                at += (size_t)symCount * 8;
                uint32_t prevEnd = 0;
                for (uint64_t k = 0; k < symCount && ok; ++k) {
                    const Symbol& sym = oldSyms[(size_t)k];
                    uint32_t len = 0;
                    if (sym.lit < 256) {
                        len = 1;
                        ok = prevEnd < oldSize &&
                             oldRaw[prevEnd] == sym.lit;
                    } else if (sym.lit >= 257 && sym.lit <= 285 &&
                               sym.dist <= 29) {
                        len = (uint32_t)kLenBase[sym.lit - 257] +
                              sym.lenExtraVal;
                        ok = len >= 3 && len <= 258;
                    } else {
                        ok = false;
                    }
                    const uint32_t end = prevEnd + len;
                    ok = ok && end <= oldSize;
                    prevEnd = end;
                    oldEnds[(size_t)k] = end;
                }
                ok = ok && prevEnd == oldSize;
            }
            if (ok) {
                matchCount = rd64(at); at += 8;
                ok = matchCount == oldSize &&
                     payload.size() ==
                         at + matchCount * sizeof(MatchRec);
            }
            if (ok) {
                cachedMatches.resize((size_t)matchCount);
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
                if (matchCount)
                    std::memcpy(cachedMatches.data(),
                                payload.data() + at,
                                (size_t)matchCount *
                                    sizeof(MatchRec));
#else
                for (uint64_t k = 0; k < matchCount; ++k) {
                    uint16_t* f = &cachedMatches[(size_t)k].mLen;
                    for (int j = 0; j < 8; ++j) {
                        const size_t o = at + k * 16 + j * 2;
                        f[j] = (uint16_t)(payload[o] |
                                          (payload[o + 1] << 8));
                    }
                }
#endif
                for (const MatchRec& rec : cachedMatches) {
                    const uint16_t v[8] = {rec.mLen, rec.mDist,
                                           rec.aLen, rec.aDist,
                                           rec.bLen, rec.bDist,
                                           rec.cLen, rec.cDist};
                    for (int f = 0; f < 8; f += 2)
                        ok = ok &&
                             (v[f] == 0 ||
                              (v[f] >= 3 && v[f] <= 258)) &&
                             v[f + 1] <= 32768 &&
                             (v[f] < 3 || v[f + 1] >= 1);
                    if (!ok) break;
                }
            }
            if (ok) {
                const size_t common =
                    std::min<size_t>(n, (size_t)oldSize);
                size_t diff = 0;
                while (diff + 8 <= common) {
                    uint64_t a, b;
                    std::memcpy(&a, oldRaw + diff, 8);
                    std::memcpy(&b, p + diff, 8);
                    const uint64_t x = a ^ b;
                    if (x) {
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                        diff += __builtin_clzll(x) / 8;
#else
                        diff += __builtin_ctzll(x) / 8;
#endif
                        break;
                    }
                    diff += 8;
                }
                while (diff < common && oldRaw[diff] == p[diff])
                    ++diff;
                const size_t limit = diff > 260 ? diff - 260 : 0;
                size_t resume = 0, resumeSyms = 0;
                while (resumeSyms < oldEnds.size() &&
                       oldEnds[resumeSyms] <= limit) {
                    resume = oldEnds[resumeSyms];
                    ++resumeSyms;
                }
                if (resume > 0) {
                    syms.assign(oldSyms.begin(),
                                oldSyms.begin() + (long)resumeSyms);
                    // Only the last window of positions can
                    // be a match candidate for i >= resume
                    // (distance <= 32768); older chain entries
                    // are never examined -- findMatch stops
                    // at the window limit before counting
                    // them -- so inserting them was pure work
                    // (perf-energy6-joint).
                    const size_t insertFrom =
                        resume > 32768 ? resume - 32768 : 0;
                    for (size_t pos = insertFrom; pos < resume;
                         ++pos)
                        insert(pos);
                    i = resume;
                    if (reuseOut) *reuseOut = resume;
                }
                matchReuse = std::min(limit, common);
            } else {
                cachedMatches.clear();
            }
        }
    }
    int pendingLen = 0, pendingDist = 0;
    bool havePending = false;
    auto flushBlock = [&](bool finalBlock) {
        if (optimal && !finalBlock) return;  // keep whole parse
        emitBlock(bw, syms.data(), syms.size(), finalBlock);
        syms.clear();
    };
    while (i < n) {
        int len = 0, dist = 0;
        if (havePending) {
            len = pendingLen;
            dist = pendingDist;
            havePending = false;
        } else {
            findMatch(i, len, dist);
        }
        if (len >= 3 && len < 258 && i + 1 < n) {
            // Lazy: a longer match one byte later wins.
            insert(i);
            int len2 = 0, dist2 = 0;
            findMatch(i + 1, len2, dist2);
            if (len2 > len) {
                syms.push_back({uint16_t(p[i]), 0, 0, 0});
                i++;
                pendingLen = len2;
                pendingDist = dist2;
                havePending = true;
                if (syms.size() >= 65536) flushBlock(false);
                continue;
            }
            // Match at i stands; i already inserted.
            int lev, dev;
            int lc = lengthCode(len, lev);
            int dc = distCode(dist, dev);
            syms.push_back({uint16_t(lc), uint16_t(dc),
                            uint16_t(lev), uint16_t(dev)});
            for (int k = 1; k < len; k++) insert(i + size_t(k));
            i += size_t(len);
        } else if (len >= 3) {
            int lev, dev;
            int lc = lengthCode(len, lev);
            int dc = distCode(dist, dev);
            syms.push_back({uint16_t(lc), uint16_t(dc),
                            uint16_t(lev), uint16_t(dev)});
            for (int k = 0; k < len; k++) insert(i + size_t(k));
            i += size_t(len);
        } else {
            syms.push_back({uint16_t(p[i]), 0, 0, 0});
            insert(i);
            i++;
        }
        if (syms.size() >= 65536) flushBlock(false);
    }
    if (!optimal) {
        flushBlock(true);
        bw.finish();
        if (bw.out.empty())
            throw Error("build-apk: deflate of " + what +
                        " produced no output");
        return bw.out;
    }
    deflateLap("greedy-parse");
    // Emit with block-split trials: a split pays a second
    // dynamic header but lets each half's Huffman lengths fit
    // its own symbol mix (.text vs .rodata/.data in a .so).
    // Depth-capped, whole wins ties. The trial tree is
    // planned once (BlockPlan per node: exact bit count of
    // the whole segment) and the whole-vs-split choice at
    // each node compares byte counts derived from those bit
    // counts and the incoming bit position -- exactly the
    // out.size() comparison the emitting trials made -- so
    // only the chosen partition is ever bit-written
    // (perf-energy6-joint). Trial parallelism went with the
    // emitting trials: planning is a frequency scan plus
    // codeLengths per node, and total CPU is the metric.
    struct EmitNode {
        const Symbol* s;
        size_t cnt;
        bool finalBlock;
        BlockPlan plan;
        int left = -1, right = -1;
        // Segment frequencies without the end-of-block
        // count, summed bottom-up (perf-energy7-joint):
        // planBlock scanned the segment at every tree
        // level (4x the symbols per emission); leaves scan
        // once and internal nodes add their children's
        // tables. The plan is a pure function of the
        // frequencies, so plans and bytes are unchanged.
        uint32_t litFreq[288] = {};
        uint32_t distFreq[30] = {};
    };
    std::function<int(std::vector<EmitNode>&, const Symbol*,
                      size_t, bool, int)>
        buildEmitTree = [&](std::vector<EmitNode>& nodes,
                            const Symbol* s, size_t cnt,
                            bool finalBlock, int depth) -> int {
            const int idx = int(nodes.size());
            nodes.push_back(EmitNode{s, cnt, finalBlock, {}, -1, -1});
            if (cnt >= 4096 && depth < 3) {
                const int left = buildEmitTree(
                    nodes, s, cnt / 2, false, depth + 1);
                const int right = buildEmitTree(
                    nodes, s + cnt / 2, cnt - cnt / 2,
                    finalBlock, depth + 1);
                EmitNode& node = nodes[size_t(idx)];
                node.left = left;
                node.right = right;
                for (int i = 0; i < 288; i++)
                    node.litFreq[i] =
                        nodes[size_t(left)].litFreq[i] +
                        nodes[size_t(right)].litFreq[i];
                for (int i = 0; i < 30; i++)
                    node.distFreq[i] =
                        nodes[size_t(left)].distFreq[i] +
                        nodes[size_t(right)].distFreq[i];
            } else {
                EmitNode& node = nodes[size_t(idx)];
                for (size_t si = 0; si < cnt; ++si) {
                    node.litFreq[s[si].lit]++;
                    if (s[si].lit >= 257)
                        node.distFreq[s[si].dist]++;
                }
            }
            EmitNode& node = nodes[size_t(idx)];
            planBlockFreq(node.litFreq, node.distFreq, node.plan);
            return idx;
        };
    // (bytes emitted, outgoing bit count) for a node given
    // the incoming bit count, under the same recursive
    // smaller-wins / whole-wins-ties choice.
    std::function<std::pair<uint64_t, int>(
        const std::vector<EmitNode>&, int, int)>
        emitCost = [&](const std::vector<EmitNode>& nodes,
                       int idx, int inBits)
            -> std::pair<uint64_t, int> {
            const EmitNode& node = nodes[size_t(idx)];
            const uint64_t wholeBits = node.plan.totalBits;
            const uint64_t wholeBytes =
                (uint64_t(inBits) + wholeBits) / 8;
            const int wholeOut =
                int((uint64_t(inBits) + wholeBits) % 8);
            if (node.left < 0) return {wholeBytes, wholeOut};
            const auto left =
                emitCost(nodes, node.left, inBits);
            const auto right =
                emitCost(nodes, node.right, left.second);
            const uint64_t splitBytes = left.first + right.first;
            if (splitBytes < wholeBytes)
                return {splitBytes, right.second};
            return {wholeBytes, wholeOut};
        };
    std::function<void(BitWriter&, const std::vector<EmitNode>&, int)>
        emitNode = [&](BitWriter& w,
                       const std::vector<EmitNode>& nodes, int idx) {
            const EmitNode& node = nodes[size_t(idx)];
            if (node.left >= 0) {
                const uint64_t wholeBytes =
                    (uint64_t(w.bitcnt) + node.plan.totalBits) / 8;
                const auto left =
                    emitCost(nodes, node.left, w.bitcnt);
                const auto right =
                    emitCost(nodes, node.right, left.second);
                if (left.first + right.first < wholeBytes) {
                    emitNode(w, nodes, node.left);
                    emitNode(w, nodes, node.right);
                    return;
                }
            }
            emitPlan(w, node.plan, node.s, node.cnt,
                     node.finalBlock);
        };
    auto emitAll = [&](const std::vector<Symbol>& v) {
        std::vector<EmitNode> nodes;
        nodes.reserve(31);
        buildEmitTree(nodes, v.data(), v.size(), true, 0);
        BitWriter w;
        w.out.reserve(v.size());
        emitNode(w, nodes, 0);
        w.finish();
        return w.out;
    };
    // The greedy emission is independent of the optimal
    // match search + DP below (which read only syms / the raw
    // bytes); overlap them and apply the same
    // strictly-smaller-replaces selection after the join.
    std::vector<uint8_t> best;
    std::vector<std::vector<uint8_t>> dpOuts;
    std::thread greedyWorker;
    std::exception_ptr greedyError;
    bool greedySpawned = false;
    if (pkgParallel() && n >= 16384) {
        try {
            greedyWorker = std::thread([&] {
                try {
                    best = emitAll(syms);
                } catch (...) {
                    greedyError = std::current_exception();
                }
            });
            greedySpawned = true;
        } catch (...) {
            greedySpawned = false;
        }
    }
    if (!greedySpawned) best = emitAll(syms);
    // Optimal parse: longest match per position (fresh hash
    // chains), then DP over literal vs match-of-any-length
    // priced with the greedy parse's Huffman lengths; two
    // reprice iterations with the DP parse's own lengths
    // (the second measured -1 B per .so entry this round). A
    // match truncated to a shorter length at the same distance
    // is always a legal candidate, so the DP explores every
    // length the longest match admits. Only a strictly smaller
    // emitted stream replaces the greedy one (fail-closed: the
    // caller also round-trips through inflate before signing).
    // The match frontier in its packed cache form
    // (perf-energy6-joint): eight separate int vectors were
    // zeroed, filled from the cache record by record, read
    // by the DP and converted back to records for the
    // payload store. One MatchRec array serves all four.
    std::vector<MatchRec> matches;
    {
        std::fill(head.begin(), head.end(), -1);
        matches.assign(n, MatchRec{});
        if (matchReuse > 0)
            std::memcpy(matches.data(), cachedMatches.data(),
                        matchReuse * sizeof(MatchRec));
        // Exact-trigram chains for the optimal search
        // (perf-energy7-joint). The hash-chain walk examined
        // ~111 candidates per position on the template .so
        // (7.5M examinations, 0.4M measurements): most chain
        // entries are hash collisions whose first three bytes
        // differ, so their match length is < 3 and they can
        // update neither the longest match nor any frontier
        // slot. Walking only the positions whose trigram
        // matches exactly visits every candidate that could
        // update anything, in the same newest-first order --
        // provided the walk stops where the old walk stopped:
        // after the first 1024 hash-chain entries at or past
        // the window limit. That stop position is maintained
        // per hash bucket in O(1) per insert: kth[h] is the
        // 1024th newest inserted position in bucket h (the
        // oldest entry once the bucket holds 1024, advanced
        // through the successor link on each later insert),
        // so the exact walk examines positions >=
        // max(limit, kth) -- exactly the updating subset of
        // the old examined set. The maxLen early break fires
        // at the same candidate, after the same frontier
        // updates. Frontier, parse and emitted bytes are
        // therefore unchanged; only collision examinations
        // disappear.
        std::vector<int32_t> bucketCount(size_t(kHashSize), 0);
        std::vector<int32_t> bucketKth(size_t(kHashSize), -1);
        std::vector<int32_t> bucketOldest(size_t(kHashSize), -1);
        std::vector<int32_t> hashNext(n, -1);
        std::vector<int32_t> prevExact(n, -1);
        size_t triSize = 1 << 15;
        while (triSize < 2 * n && triSize < (size_t(1) << 19))
            triSize <<= 1;
        std::vector<uint32_t> triKeys(triSize, 0xffffffffu);
        std::vector<int32_t> triHead(triSize, -1);
        const size_t triMask = triSize - 1;
        auto trigramAt = [&](size_t pos) -> uint32_t {
            return uint32_t(p[pos]) | (uint32_t(p[pos + 1]) << 8) |
                   (uint32_t(p[pos + 2]) << 16);
        };
        auto triSlot = [&](uint32_t tri) -> size_t {
            size_t at = (tri * 2654435761u) >> 13 & triMask;
            while (triKeys[at] != 0xffffffffu &&
                   triKeys[at] != tri)
                at = (at + 1) & triMask;
            return at;
        };
        auto insertOptimal = [&](size_t pos) {
            if (pos + 2 >= n) return;
            const int h = hash3(pos);
            const int32_t oldHead = head[size_t(h)];
            if (oldHead >= 0) hashNext[size_t(oldHead)] = int32_t(pos);
            head[size_t(h)] = int32_t(pos);
            if (bucketCount[size_t(h)] == 0)
                bucketOldest[size_t(h)] = int32_t(pos);
            if (++bucketCount[size_t(h)] == 1024)
                bucketKth[size_t(h)] = bucketOldest[size_t(h)];
            else if (bucketCount[size_t(h)] > 1024)
                bucketKth[size_t(h)] =
                    hashNext[size_t(bucketKth[size_t(h)])];
            const uint32_t tri = trigramAt(pos);
            const size_t slot = triSlot(tri);
            triKeys[slot] = tri;
            prevExact[pos] = triHead[slot];
            triHead[slot] = int32_t(pos);
        };
        // Rebuild only the chain window the first searched
        // position can reach (see the greedy resume above);
        // positions before it are neither searched (cached)
        // nor reachable candidates.
        const size_t insertFrom =
            matchReuse > 32768 ? matchReuse - 32768 : 0;
        for (size_t pos = insertFrom; pos < matchReuse; pos++)
            insertOptimal(pos);
        for (size_t pos = matchReuse; pos < n; pos++) {
            if (pos + 2 < n) {
                int cand[3][2] = {};
                int bestLen = 0, bestDist = 0;
                const int maxLen =
                    int(std::min<size_t>(258, n - pos));
                if (maxLen >= 3) {
                    const size_t limit =
                        pos > 32768 ? pos - 32768 : 0;
                    const int32_t kth =
                        bucketKth[size_t(hash3(pos))];
                    const size_t stop =
                        kth >= 0 && size_t(kth) > limit
                            ? size_t(kth)
                            : limit;
                    const size_t slot = triSlot(trigramAt(pos));
                    int32_t at = triKeys[slot] == 0xffffffffu
                                     ? -1
                                     : triHead[slot];
                    while (at >= 0 && size_t(at) >= stop) {
                        const int dist = int(pos - size_t(at));
                        int thresh = bestLen;
                        if (dist <= 256)
                            thresh = std::min(thresh, cand[1][0]);
                        else if (dist <= 4096)
                            thresh = std::min(thresh, cand[2][0]);
                        if (cand[0][0] == 0)
                            thresh = std::min(thresh, 2);
                        if (thresh == 0 ||
                            (thresh < maxLen &&
                             p[size_t(at) + size_t(thresh)] ==
                                 p[pos + size_t(thresh)])) {
                            int len = 0;
                            while (len + 8 <= maxLen) {
                                uint64_t a, b;
                                std::memcpy(&a, p + size_t(at) +
                                                    size_t(len), 8);
                                std::memcpy(&b, p + pos +
                                                    size_t(len), 8);
                                const uint64_t x = a ^ b;
                                if (x) {
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                                    len += __builtin_clzll(x) / 8;
#else
                                    len += __builtin_ctzll(x) / 8;
#endif
                                    break;
                                }
                                len += 8;
                            }
                            if (len + 8 > maxLen)
                                while (len < maxLen &&
                                       p[size_t(at) + size_t(len)] ==
                                           p[pos + size_t(len)])
                                    len++;
                            if (len >= 3) {
                                if (cand[0][0] == 0) {
                                    cand[0][0] = len;
                                    cand[0][1] = dist;
                                }
                                if (dist <= 256 && len > cand[1][0]) {
                                    cand[1][0] = len;
                                    cand[1][1] = dist;
                                }
                                if (dist <= 4096 &&
                                    len > cand[2][0]) {
                                    cand[2][0] = len;
                                    cand[2][1] = dist;
                                }
                                if (len > bestLen) {
                                    bestLen = len;
                                    bestDist = dist;
                                    if (len >= maxLen) break;
                                }
                            }
                        }
                        at = prevExact[size_t(at)];
                    }
                }
                matches[pos] = MatchRec{
                    uint16_t(bestLen), uint16_t(bestDist),
                    uint16_t(cand[0][0]), uint16_t(cand[0][1]),
                    uint16_t(cand[1][0]), uint16_t(cand[1][1]),
                    uint16_t(cand[2][0]), uint16_t(cand[2][1])};
            }
            insertOptimal(pos);
        }
        deflateLap("match-search");
        auto lengthsOf = [&](const std::vector<Symbol>& v,
                             uint8_t* litLen, uint8_t* distLen) {
            uint32_t litFreq[288] = {}, distFreq[30] = {};
            for (const Symbol& s : v) {
                litFreq[s.lit]++;
                if (s.lit >= 257) distFreq[s.dist]++;
            }
            litFreq[256]++;
            bool anyDist = false;
            for (int k = 0; k < 30; k++)
                if (distFreq[k]) anyDist = true;
            if (!anyDist) distFreq[0] = 1;
            codeLengths(litFreq, 288, 15, litLen);
            codeLengths(distFreq, 30, 15, distLen);
            // A symbol the greedy parse never used can still be
            // the DP's cheapest literal/match; price unused
            // symbols at the fixed-Huffman length so the DP
            // never sees a zero (free) cost.
            for (int k = 0; k < 288; k++)
                if (!litLen[k])
                    litLen[k] = uint8_t(k < 144 ? 8 : k < 256 ? 9
                                                : k < 280 ? 7 : 8);
            for (int k = 0; k < 30; k++)
                if (!distLen[k]) distLen[k] = 5;
        };
        std::vector<Symbol> cur = syms;
        std::vector<Symbol> prevDp;
        uint8_t prevLitLen[288] = {}, prevDistLen[30] = {};
        // DP scratch reused across reprice iterations instead
        // of three fresh zeroed n-int vectors per iteration.
        std::vector<int> cost(n + 1, 0), choiceLen(n, 0),
            choiceDist(n, 0);
        for (int iter = 0; iter < 3; iter++) {
            uint8_t litLen[288], distLen[30];
            lengthsOf(cur, litLen, distLen);
            // Same pricing lengths as the previous round:
            // the DP is deterministic in the lengths, so it
            // would reproduce the previous parse, whose
            // emission was already considered
            // (perf-energy6-joint).
            if (iter > 0 &&
                std::memcmp(litLen, prevLitLen, 288) == 0 &&
                std::memcmp(distLen, prevDistLen, 30) == 0)
                break;
            std::memcpy(prevLitLen, litLen, 288);
            std::memcpy(prevDistLen, distLen, 30);
            // Match cost by length, priced once per iteration
            // (the inner DP loop used to re-derive the length
            // code with a linear scan for every candidate).
            int lenCost[259];
            for (int len = 3; len <= 258; len++) {
                int lev;
                const int lc = lengthCode(len, lev);
                lenCost[len] = litLen[lc] + kLenExtra[lc - 257];
            }
            // Suffix minima of lenCost (perf-energy6-joint):
            // cost[] is non-negative, so once distCost plus
            // the cheapest remaining length cost reaches the
            // incumbent, no longer length (and, at len 3, no
            // part of this candidate) can strictly improve
            // it -- the exact tie behaviour is preserved
            // because only strict improvements ever update.
            int lenCostSuffix[260];
            lenCostSuffix[259] = 1 << 28;
            for (int len = 258; len >= 3; len--)
                lenCostSuffix[len] =
                    std::min(lenCost[len], lenCostSuffix[len + 1]);
            // Distance code by distance, tabled once: the
            // linear distCode scan ran per candidate per
            // position per reprice round.
            static const std::vector<uint8_t> distCodeTable = [] {
                std::vector<uint8_t> t(32769);
                for (int d = 1; d <= 32768; d++) {
                    int dev;
                    t[size_t(d)] = uint8_t(distCode(d, dev));
                }
                return t;
            }();
            const int* costData = cost.data();
            cost[n] = 0;
            for (size_t pos = n; pos-- > 0;) {
                int bestCost = litLen[p[pos]] + cost[pos + 1];
                int bestLen = 0, bestDist = 0;
                const MatchRec& rec = matches[pos];
                const int candLen[4] = {rec.mLen, rec.aLen,
                                        rec.bLen, rec.cLen};
                const int candDist[4] = {rec.mDist, rec.aDist,
                                         rec.bDist, rec.cDist};
                for (int cand = 0; cand < 4; cand++) {
                    int maxL = candLen[cand];
                    int dist = candDist[cand];
                    if (maxL < 3) continue;
                    bool dup = false;
                    for (int k = 0; k < cand; k++)
                        if (candDist[k] == dist &&
                            candLen[k] >= maxL)
                            dup = true;
                    if (dup) continue;
                    int dc = distCodeTable[size_t(dist)];
                    int distCost = distLen[dc] + kDistExtra[dc];
                    if (distCost + lenCostSuffix[3] >= bestCost)
                        continue;
                    // Min-reduction form (perf-energy7-joint):
                    // the sequential form updated the
                    // incumbent inside the length loop, which
                    // kept the loop scalar and branchy. The
                    // final choice is the first length
                    // achieving this candidate's minimum cost
                    // when that minimum strictly beats the
                    // incumbent -- lengths past the suffix
                    // break cannot beat (or tie-improve) the
                    // incumbent, exactly as the sequential
                    // break proved -- so reduce first, then
                    // rescan for the first attaining length
                    // only on an actual improvement.
                    int minV = 1 << 28;
                    int scanEnd = maxL;
                    for (int len = 3; len <= maxL; len++) {
                        if (distCost + lenCostSuffix[len] >=
                            bestCost) {
                            scanEnd = len - 1;
                            break;
                        }
                        const int v = lenCost[len] +
                                      costData[pos + size_t(len)];
                        if (v < minV) minV = v;
                    }
                    if (distCost + minV < bestCost) {
                        for (int len = 3; len <= scanEnd; len++) {
                            if (lenCost[len] +
                                    costData[pos + size_t(len)] ==
                                minV) {
                                bestCost = distCost + minV;
                                bestLen = len;
                                bestDist = dist;
                                break;
                            }
                        }
                    }
                }
                cost[pos] = bestCost;
                choiceLen[pos] = bestLen;
                choiceDist[pos] = bestDist;
            }
            std::vector<Symbol> dp;
            dp.reserve(cur.size());
            for (size_t pos = 0; pos < n;) {
                int len = choiceLen[pos];
                if (len >= 3) {
                    int lev, dev;
                    int lc = lengthCode(len, lev);
                    int dc = distCode(choiceDist[pos], dev);
                    dp.push_back({uint16_t(lc), uint16_t(dc),
                                  uint16_t(lev), uint16_t(dev)});
                    pos += size_t(len);
                } else {
                    dp.push_back({uint16_t(p[pos]), 0, 0, 0});
                    pos++;
                }
            }
            // Convergence / cycle stop (perf-energy5-joint):
            // the reprice map is deterministic, so a dp parse
            // equal to the parse that priced it (cur) repeats
            // forever, and one equal to the greedy parse or
            // the previous dp parse cycles through parses
            // whose emissions were already considered. The
            // strictly-smaller selection cannot change, so
            // the remaining DP + emit rounds are pure waste.
            auto sameParse = [](const std::vector<Symbol>& a,
                                const std::vector<Symbol>& b) {
                return a.size() == b.size() &&
                       (a.empty() ||
                        std::memcmp(a.data(), b.data(),
                                    a.size() * sizeof(Symbol)) == 0);
            };
            if (sameParse(dp, cur) || sameParse(dp, syms) ||
                sameParse(dp, prevDp))
                break;
            std::vector<uint8_t> out = emitAll(dp);
            if (greedySpawned)
                dpOuts.push_back(std::move(out));
            else if (out.size() < best.size())
                best = out;
            prevDp = dp;
            cur = std::move(dp);
        }
    }
    deflateLap("dp+emit");
    if (greedySpawned) {
        greedyWorker.join();
        if (greedyError) std::rethrow_exception(greedyError);
        for (auto& out : dpOuts)
            if (out.size() < best.size()) best = std::move(out);
    }
    if (best.empty())
        throw Error("build-apk: deflate of " + what +
                    " produced no output");
    if (parseCache) {
        // Record this parse for the next edit of the same
        // entry (format documented at the load site).
        std::vector<uint8_t> payload;
        payload.reserve(24 + n + syms.size() * sizeof(Symbol) +
                        matches.size() * sizeof(MatchRec));
        auto put64 = [&](uint64_t v) {
            for (int k = 0; k < 8; ++k)
                payload.push_back((uint8_t)(v >> (8 * k)));
        };
        auto putBytes = [&](const void* src, size_t bytes) {
            const uint8_t* b = reinterpret_cast<const uint8_t*>(src);
            payload.insert(payload.end(), b, b + bytes);
        };
        put64(n);
        payload.insert(payload.end(), p, p + n);
        put64(syms.size());
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (!syms.empty())
            putBytes(syms.data(), syms.size() * sizeof(Symbol));
#else
        for (const Symbol& sym : syms) {
            const uint16_t f[4] = {sym.lit, sym.dist,
                                   sym.lenExtraVal,
                                   sym.distExtraVal};
            for (uint16_t v : f) {
                payload.push_back((uint8_t)v);
                payload.push_back((uint8_t)(v >> 8));
            }
        }
#endif
        put64(matches.size());
        {
            const std::vector<MatchRec>& recs = matches;
#if defined(__BYTE_ORDER__) && \
    __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
            if (!recs.empty())
                putBytes(recs.data(), recs.size() * sizeof(MatchRec));
#else
            for (const MatchRec& rec : recs) {
                const uint16_t f[8] = {rec.mLen, rec.mDist, rec.aLen,
                                       rec.aDist, rec.bLen, rec.bDist,
                                       rec.cLen, rec.cDist};
                for (uint16_t v : f) {
                    payload.push_back((uint8_t)v);
                    payload.push_back((uint8_t)(v >> 8));
                }
            }
#endif
        }
        pkgCacheStore(cache->dir, parseCachePath, payload);
    }
    return best;
}

// Inflate (RFC 1951). Returns false on any malformed stream.
struct InflateBitReader {
    const uint8_t* p;
    size_t n, pos = 0;
    uint64_t bitbuf = 0;
    int bitcnt = 0;
    bool bits(int count, uint32_t& out) {
        while (bitcnt < count) {
            if (pos >= n) return false;
            bitbuf |= uint64_t(p[pos++]) << bitcnt;
            bitcnt += 8;
        }
        out = uint32_t(bitbuf & ((uint64_t(1) << count) - 1));
        bitbuf >>= count;
        bitcnt -= count;
        return true;
    }
    // Bits actually remaining in the stream (buffered plus
    // unread): the fast Huffman table peeks past the end
    // with zero padding, so it must check the code length
    // against this before accepting a symbol -- a truncated
    // stream still fails closed exactly as the bit-by-bit
    // decoder did (perf-energy6-joint).
    size_t bitsLeft() const {
        return size_t(bitcnt) + (n - pos) * 8;
    }
    void refill() {
        while (bitcnt <= 56 && pos < n) {
            bitbuf |= uint64_t(p[pos++]) << bitcnt;
            bitcnt += 8;
        }
    }
    void drop(int count) {
        bitbuf >>= count;
        bitcnt -= count;
    }
};
struct InflateHuffman {
    uint16_t count[16] = {};
    std::vector<uint16_t> symbols;
    // 9-bit primary lookup (perf-energy6-joint): the
    // round-trip inflate of every compressed entry decoded
    // symbol by symbol, one bit at a time. Entry len 0 =
    // no code with this prefix (malformed), len 16 = a
    // longer code lives here, fall back to the canonical
    // walk. Indexed by the next 9 stream bits (LSB-first,
    // i.e. the code bit-reversed in the low bits).
    static constexpr int kTableBits = 9;
    struct TableEntry { int16_t sym; uint8_t len; };
    TableEntry table[1 << kTableBits];
    bool build(const uint8_t* lengths, size_t n) {
        std::memset(count, 0, sizeof(count));
        for (size_t i = 0; i < n; i++) {
            if (lengths[i] > 15) return false;
            count[lengths[i]]++;
        }
        if (count[0] == n) return false;
        int left = 1;
        for (int len = 1; len <= 15; len++) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        uint16_t offs[16] = {};
        for (int len = 1; len < 15; len++)
            offs[len + 1] = uint16_t(offs[len] + count[len]);
        symbols.assign(n - count[0], 0);
        for (size_t i = 0; i < n; i++)
            if (lengths[i]) symbols[offs[lengths[i]]++] = uint16_t(i);
        for (auto& e : table) e = {-1, 0};
        // Canonical codes, assigned in (length, symbol)
        // order exactly as the walk below decodes them.
        uint32_t nextCode[16] = {};
        uint32_t code = 0;
        for (int len = 1; len < 16; len++) {
            code = (code + count[len - 1]) << 1;
            nextCode[len] = code;
        }
        for (size_t i = 0; i < n; i++) {
            const int len = lengths[i];
            if (!len) continue;
            const uint32_t c = nextCode[len]++;
            const uint32_t rev = reverseBits(c, len);
            if (len <= kTableBits) {
                const int step = 1 << len;
                for (int at = int(rev); at < (1 << kTableBits);
                     at += step)
                    table[at] = {int16_t(i), uint8_t(len)};
            } else {
                // Mark the 9-bit prefix (the low 9 bits of
                // the reversed code) for the slow walk.
                table[rev & ((1u << kTableBits) - 1)] = {-1, 16};
            }
        }
        return true;
    }
    bool decode(InflateBitReader& br, int& sym) const {
        br.refill();
        const TableEntry e =
            table[br.bitbuf & ((1u << kTableBits) - 1)];
        if (e.len >= 1 && e.len <= kTableBits) {
            if (size_t(e.len) > br.bitsLeft()) return false;
            br.drop(e.len);
            sym = e.sym;
            return true;
        }
        if (e.len == 0) return false;
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; len++) {
            uint32_t bit;
            if (!br.bits(1, bit)) return false;
            code |= int(bit);
            int cnt = count[len];
            if (code - first < cnt) {
                sym = symbols[size_t(index + (code - first))];
                return true;
            }
            index += cnt;
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return false;
    }
};
inline bool inflate(const uint8_t* p, size_t n,
                    std::vector<uint8_t>& out) {
    InflateBitReader br{p, n};
    for (;;) {
        uint32_t bfinal, btype;
        if (!br.bits(1, bfinal) || !br.bits(2, btype)) return false;
        if (btype == 0) {
            // Discard the padding bits of the current byte;
            // whole bytes the fast decoder buffered ahead
            // are unread (they are the stored header/data).
            br.pos -= size_t(br.bitcnt / 8);
            br.bitbuf = 0;
            br.bitcnt = 0;
            if (br.pos + 4 > n) return false;
            uint32_t len = p[br.pos] | (uint32_t(p[br.pos + 1]) << 8);
            uint32_t nlen =
                p[br.pos + 2] | (uint32_t(p[br.pos + 3]) << 8);
            br.pos += 4;
            if ((len ^ 0xffff) != nlen || br.pos + len > n) return false;
            out.insert(out.end(), p + br.pos, p + br.pos + len);
            br.pos += len;
        } else {
            InflateHuffman lit, dist;
            if (btype == 1) {
                uint8_t ll[288], dl[32];
                for (int i = 0; i < 288; i++)
                    ll[i] = uint8_t(i < 144 ? 8 : i < 256 ? 9
                                            : i < 280 ? 7 : 8);
                for (int i = 0; i < 32; i++) dl[i] = 5;
                if (!lit.build(ll, 288) || !dist.build(dl, 32))
                    return false;
            } else if (btype == 2) {
                uint32_t hlit, hdist, hclen;
                if (!br.bits(5, hlit) || !br.bits(5, hdist) ||
                    !br.bits(4, hclen))
                    return false;
                hlit += 257;
                hdist += 1;
                hclen += 4;
                if (hlit > 288 || hdist > 32) return false;
                static const uint8_t order[19] = {
                    16, 17, 18, 0, 8, 7, 9, 6, 10, 5,
                    11, 4, 12, 3, 13, 2, 14, 1, 15};
                uint8_t cl[19] = {};
                for (uint32_t i = 0; i < hclen; i++) {
                    uint32_t v;
                    if (!br.bits(3, v)) return false;
                    cl[order[i]] = uint8_t(v);
                }
                InflateHuffman ch;
                if (!ch.build(cl, 19)) return false;
                uint8_t lengths[288 + 32] = {};
                size_t total = hlit + hdist, i = 0;
                while (i < total) {
                    int sym;
                    if (!ch.decode(br, sym)) return false;
                    if (sym < 16) {
                        lengths[i++] = uint8_t(sym);
                    } else if (sym == 16) {
                        if (i == 0) return false;
                        uint32_t rep;
                        if (!br.bits(2, rep)) return false;
                        rep += 3;
                        if (i + rep > total) return false;
                        while (rep--) {
                            lengths[i] = lengths[i - 1];
                            i++;
                        }
                    } else {
                        uint32_t rep;
                        if (!br.bits(sym == 17 ? 3 : 7, rep))
                            return false;
                        rep += (sym == 17 ? 3 : 11);
                        if (i + rep > total) return false;
                        i += rep;
                    }
                }
                if (!lit.build(lengths, hlit) ||
                    !dist.build(lengths + hlit, hdist))
                    return false;
            } else {
                return false;
            }
            for (;;) {
                int sym;
                if (!lit.decode(br, sym)) return false;
                if (sym < 256) {
                    out.push_back(uint8_t(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    if (sym > 285) return false;
                    uint32_t extra, length = kLenBase[sym - 257];
                    if (kLenExtra[sym - 257]) {
                        if (!br.bits(kLenExtra[sym - 257], extra))
                            return false;
                        length += extra;
                    }
                    int dsym;
                    if (!dist.decode(br, dsym) || dsym > 29)
                        return false;
                    uint32_t distance = kDistBase[dsym];
                    if (kDistExtra[dsym]) {
                        if (!br.bits(kDistExtra[dsym], extra))
                            return false;
                        distance += extra;
                    }
                    if (distance > out.size()) return false;
                    size_t from = out.size() - distance;
                    if (distance >= length) {
                        const size_t at = out.size();
                        out.resize(at + length);
                        std::memcpy(out.data() + at,
                                    out.data() + from, length);
                    } else {
                        for (uint32_t k = 0; k < length; k++)
                            out.push_back(out[from + k]);
                    }
                }
            }
        }
        if (bfinal) return true;
    }
}

} // namespace Deflate

// ---------------------------------------------------------------- ZIP writer
namespace ZIP {
// v0.23.82-dev: an entry may carry an alignment pad in its local header's
// extra field (and the same bytes mirrored in its central directory record),
// the zipalign/apksigner layout. The pad is zero bytes: the extra field is
// opaque to every reader, and a zero-filled extra parses as a header id 0
// record of length 0, so no parser trips over it.
// Entry.data holds the bytes as stored in the archive (deflate
// stream when method==8); rawSize is the uncompressed size and crc
// covers the uncompressed bytes, per the ZIP specification.
struct Entry { std::string name; std::vector<uint8_t> data; uint32_t crc; size_t offset; std::vector<uint8_t> extra; uint16_t method = 0; size_t rawSize = 0; };
static std::vector<uint8_t> localHeader(const std::string& name, uint32_t crc, size_t compSize, size_t rawSize, uint16_t method, const std::vector<uint8_t>& extra = {}) {
    std::vector<uint8_t> h; auto u16=[&](uint16_t v){ h.push_back(v&0xFF); h.push_back((v>>8)&0xFF); };
    auto u32=[&](uint32_t v){ h.push_back(v&0xFF); h.push_back((v>>8)&0xFF); h.push_back((v>>16)&0xFF); h.push_back((v>>24)&0xFF); };
    u32(0x04034b50); u16(20); u16(0); u16(method); u16(0); u16(0); u32(crc); u32((uint32_t)compSize); u32((uint32_t)rawSize); u16((uint16_t)name.size()); u16((uint16_t)extra.size());
    h.insert(h.end(), name.begin(), name.end()); h.insert(h.end(), extra.begin(), extra.end()); return h;
}
static std::vector<uint8_t> centralHeader(const std::string& name, uint32_t crc, size_t compSize, size_t rawSize, uint16_t method, size_t offset, const std::vector<uint8_t>& extra = {}) {
    std::vector<uint8_t> h; auto u16=[&](uint16_t v){ h.push_back(v&0xFF); h.push_back((v>>8)&0xFF); };
    auto u32=[&](uint32_t v){ h.push_back(v&0xFF); h.push_back((v>>8)&0xFF); h.push_back((v>>16)&0xFF); h.push_back((v>>24)&0xFF); };
    u32(0x02014b50); u16(20); u16(20); u16(0); u16(method); u16(0); u16(0); u32(crc); u32((uint32_t)compSize); u32((uint32_t)rawSize);
    u16((uint16_t)name.size()); u16((uint16_t)extra.size()); u16(0); u16(0); u16(0); u32(0); u32((uint32_t)offset);
    h.insert(h.end(), name.begin(), name.end()); h.insert(h.end(), extra.begin(), extra.end()); return h;
}
}

// ---------------------------------------------------------------- APK Signature Scheme v2 (v0.23.3-dev, P2.1)
//
// A v2 signature lives in an "APK Signing Block" wedged between the last ZIP
// local entry and the ZIP Central Directory:
//
//   uint64   size of block (excluding this field)
//   pairs:   uint64 size (incl. the 4-byte ID) | uint32 ID | value
//   uint64   size of block (same as the first field)
//   uint128  magic "APK Sig Block 42"
//
// The v2 scheme's own ID is 0x7109871a. Everything inside is little-endian and
// uint32 length-prefixed, mirroring apksig:
//
//   signers:            lp(lp(signer))          -- outer length wraps the sequence
//   signer:             lp(signedData) lp(signatures) lp(publicKey)
//   signedData:         lp(digests) lp(certificates) lp(attributes) lp(<empty>)
//   digests:            each lp(lp(uint32 algID, digest))
//   signatures:         each lp(lp(uint32 algID, signature))
//
// The v3 pair (namespace APKv3, below) follows the v2 pair in the same block
// and reuses this content digest verbatim; see there for its layout.
//
// The content digest covers three segments -- the ZIP entry region, the Central
// Directory and the EOCD -- each split into 1 MiB chunks; every chunk is hashed
// as {0xa5, uint32 chunkLen, chunk} and the result as
// {0x5a, uint32 chunkCount, chunkDigests...}. For digesting, the EOCD's
// "offset of start of central directory" is rewritten to the offset at which
// the APK Signing Block starts, so the record that gets hashed is not the one
// that ends up in the file.
namespace APKv3 {
// Defined after APKv2: the v3 pair builder reuses APKv2's lp/lpseq/lppairs.
static std::vector<uint8_t> signingPair(const std::vector<uint8_t>& contentDigest,
                                        const SigningKey& key, uint32_t minSdk,
                                        PkgCache& cache);
} // namespace APKv3
namespace APKv2 {
static constexpr uint32_t kBlockId = 0x7109871a;
// RSASSA-PKCS1-v1_5 with SHA2-256, content digested with chunked SHA2-256.
// Chosen because PKCS#1 v1.5 is deterministic, so Aster's builds stay
// reproducible; the PSS variants (0x0101/0x0102) need a random salt.
static constexpr uint32_t kAlgRsaPkcs1Sha256 = 0x0103;
// ECDSA with SHA2-256 (apksig algorithm ID; DER signature, RFC 6979 nonce
// here so builds stay reproducible).
static constexpr uint32_t kAlgEcdsaSha256 = 0x0201;
static uint32_t signAlgId(const SigningKey& key) {
    return key.ec ? kAlgEcdsaSha256 : kAlgRsaPkcs1Sha256;
}
static constexpr size_t kChunk = 1024u * 1024u;

static void putU64(std::vector<uint8_t>& v, uint64_t x) {
    for (int k = 0; k < 8; ++k) v.push_back(uint8_t(x >> (k * 8)));
}
// length-prefixed bytes: uint32 length followed by that many bytes
static std::vector<uint8_t> lp(const std::vector<uint8_t>& d) {
    std::vector<uint8_t> o; put32(o, (uint32_t)d.size()); o.insert(o.end(), d.begin(), d.end()); return o;
}
// sequence of length-prefixed elements (no outer length -- callers wrap with lp() when needed)
static std::vector<uint8_t> lpseq(const std::vector<std::vector<uint8_t>>& es) {
    std::vector<uint8_t> o;
    for (const auto& e : es) { auto x = lp(e); o.insert(o.end(), x.begin(), x.end()); }
    return o;
}
// sequence of (uint32 key, length-prefixed bytes) pairs
static std::vector<uint8_t> lppairs(const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& ps) {
    std::vector<uint8_t> o;
    for (const auto& p : ps) { put32(o, (uint32_t)(8 + p.second.size())); put32(o, p.first); auto x = lp(p.second); o.insert(o.end(), x.begin(), x.end()); }
    return o;
}

struct Seg { const uint8_t* p; size_t n; };

// Chunked ("Merkle-ish") digest over the integrity-protected segments.
static std::vector<uint8_t> contentDigest(const std::vector<Seg>& segs) {
    uint64_t total = 0;
    for (const auto& s : segs) total += (s.n + kChunk - 1) / kChunk;
    if (total > 0xFFFFFFFFull) throw Error("build-apk: APK too large for a v2 signature");
    uint32_t chunkCount = (uint32_t)total;
    std::vector<uint8_t> top(5 + (size_t)chunkCount * 32, 0);
    top[0] = 0x5a;
    for (int k = 0; k < 4; ++k) top[1 + k] = uint8_t(chunkCount >> (k * 8));
    uint32_t idx = 0;
    uint8_t prefix[5] = {0xa5, 0, 0, 0, 0};
    for (const auto& s : segs) {
        size_t off = 0;
        while (off < s.n) {
            size_t sz = s.n - off < kChunk ? s.n - off : kChunk;
            for (int k = 0; k < 4; ++k) prefix[1 + k] = uint8_t((uint32_t)sz >> (k * 8));
            SHA256 md; md.upd(prefix, 5); md.upd(s.p + off, sz);
            std::vector<uint8_t> d = md.fin();
            memcpy(&top[5 + (size_t)idx * 32], d.data(), 32);
            ++idx; off += sz;
        }
    }
    SHA256 md; md.upd(top.data(), top.size()); return md.fin();
}

// Build the whole "APK Sig Block 42" carrying one v2 signer and, after it,
// one v3 signer (APKv3::signingPair) over the same content digest and the
// same certificate. The DER reader it uses to lift the public key out of the
// certificate is the shared one at file scope, so the v2 public key can never
// drift from the certificate.
static std::vector<uint8_t> signingBlock(const std::vector<uint8_t>& contentDigest,
                                         const SigningKey& key, uint32_t minSdk,
                                         bool includeV2, bool includeV3,
                                         PkgCache& cache) {
    const std::vector<uint8_t> digests = lppairs({{signAlgId(key), contentDigest}});
    const std::vector<uint8_t> certificates = lpseq({key.certDER});
    // v3 is now emitted alongside v2, so this is not "no v3" any more. The
    // stripping-protection attribute (0xbeeff00d) is still deliberately
    // omitted: its value format is not published, and a wrong guess would
    // make Android refuse the install. Stripping is detected by CERT.SF
    // declaring X-Android-APK-Signed: 2,3 instead.
    const std::vector<uint8_t> attributes;
    const std::vector<uint8_t> signedData = lpseq({digests, certificates, attributes, {}});
    SHA256 sd; sd.upd(signedData.data(), signedData.size());
    const std::vector<uint8_t> sig = signHashCached(cache, key, sd.fin());
    const std::vector<uint8_t> signatures = lppairs({{signAlgId(key), sig}});
    const std::vector<uint8_t> signer = lpseq({signedData, signatures, key.spki});
    const std::vector<uint8_t> v2 = lp(lpseq({signer}));

    std::vector<uint8_t> pair;
    if (includeV2) {
        putU64(pair, (uint64_t)(4 + v2.size()));
        put32(pair, kBlockId);
        pair.insert(pair.end(), v2.begin(), v2.end());
    }
    // v3 follows v2 in the same block (apksigner's order), carrying the same
    // content digest and certificate.
    if (includeV3) {
        const std::vector<uint8_t> v3pair = APKv3::signingPair(contentDigest, key, minSdk, cache);
        pair.insert(pair.end(), v3pair.begin(), v3pair.end());
    }

    std::vector<uint8_t> out;
    const uint64_t blockSize = (uint64_t)(pair.size() + 24);  // 8 size + pairs + 8 size + 16 magic
    putU64(out, blockSize);
    out.insert(out.end(), pair.begin(), pair.end());
    putU64(out, blockSize);
    static const char magic[16] = {'A','P','K',' ','S','i','g',' ','B','l','o','c','k',' ','4','2'};
    out.insert(out.end(), magic, magic + 16);
    return out;
}
} // namespace APKv2

// ---------------------------------------------------------------- APK Signature Scheme v3 (v0.23.82-dev)
//
// v3 rides in the same APK Signing Block as v2, as a second ID-value pair
// (0xf05368c0) after the v2 pair, and reuses the v2 content digest verbatim --
// the digest covers the same three segments, so a v3 signer is a v2 signer
// with two extra raw uint32 fields:
//
//   signers:            lp(lp(signer))
//   signer:             lp(signedData) minSDK maxSDK lp(signatures) lp(publicKey)
//   signedData:         lp(digests) lp(certificates) minSDK maxSDK lp(attributes)
//
// minSDK/maxSDK are raw little-endian uint32s in both places (NOT
// length-prefixed); the outer pair must equal the inner pair. minSDK is the
// APK's minSdkVersion, maxSDK is 0x7fffffff (INT_MAX, apksigner's default).
// additional attributes are empty: a single key, no rotation, so the
// proof-of-rotation attribute does not apply. The v2 stripping-protection
// attribute is deliberately not emitted either (see APKv2::signingBlock).
// v3.1 is not produced; a v3.1 pair stays an unknown ID and is ignored by
// the verifier, like any other unknown pair.
namespace APKv3 {
static constexpr uint32_t kBlockId = 0xf05368c0;
static constexpr uint32_t kMaxSdk = 0x7fffffff;

// Build one v3 ID-value pair (uint64 size | uint32 ID | value) for the same
// content digest the v2 pair carries. The signature algorithm is the same
// deterministic 0x0103 as v2, so builds stay reproducible.
static std::vector<uint8_t> signingPair(const std::vector<uint8_t>& contentDigest,
                                        const SigningKey& key, uint32_t minSdk,
                                        PkgCache& cache) {
    const std::vector<uint8_t> digests = APKv2::lppairs({{APKv2::signAlgId(key), contentDigest}});
    const std::vector<uint8_t> certificates = APKv2::lpseq({key.certDER});
    const std::vector<uint8_t> attributes;      // single key, no rotation
    std::vector<uint8_t> signedData;
    auto appendLp = [&](const std::vector<uint8_t>& d) {
        const std::vector<uint8_t> x = APKv2::lp(d);
        signedData.insert(signedData.end(), x.begin(), x.end());
    };
    appendLp(digests);
    appendLp(certificates);
    put32(signedData, minSdk);
    put32(signedData, kMaxSdk);
    appendLp(attributes);
    SHA256 sd; sd.upd(signedData.data(), signedData.size());
    const std::vector<uint8_t> sig = signHashCached(cache, key, sd.fin());
    const std::vector<uint8_t> signatures = APKv2::lppairs({{APKv2::signAlgId(key), sig}});
    std::vector<uint8_t> signer;
    auto appendSignerLp = [&](const std::vector<uint8_t>& d) {
        const std::vector<uint8_t> x = APKv2::lp(d);
        signer.insert(signer.end(), x.begin(), x.end());
    };
    appendSignerLp(signedData);
    put32(signer, minSdk);
    put32(signer, kMaxSdk);
    appendSignerLp(signatures);
    appendSignerLp(key.spki);
    const std::vector<uint8_t> v3 = APKv2::lp(APKv2::lpseq({signer}));

    std::vector<uint8_t> pair;
    APKv2::putU64(pair, (uint64_t)(4 + v3.size()));
    put32(pair, kBlockId);
    pair.insert(pair.end(), v3.begin(), v3.end());
    return pair;
}
} // namespace APKv3

// Entry names are paths inside the archive. A name that is absolute, carries a
// drive letter or a backslash, or has a "." / ".." component is a zip-slip
// waiting to happen for whoever extracts it, and no APK needs one; a trailing
// slash is the ordinary directory-entry spelling and is allowed. Both the
// reader and the builder use this, so a name Aster writes is one Aster accepts.
static bool zipNameSafe(const std::string& n) {
    if (n.empty() || n[0] == '/' || n.find('\\') != std::string::npos) return false;
    // A NUL would make different consumers disagree about where the name ends.
    if (n.find('\0') != std::string::npos) return false;
    if (n.size() >= 2 && std::isalpha((unsigned char)n[0]) && n[1] == ':') return false;
    size_t end = n.size();
    if (end && n[end - 1] == '/') --end;
    if (end == 0) return false;
    size_t p = 0;
    while (p <= end) {
        size_t e = n.find('/', p);
        if (e == std::string::npos || e > end) e = end;
        const std::string comp = n.substr(p, e - p);
        if (comp.empty() || comp == "." || comp == "..") return false;
        if (e == end) break;
        p = e + 1;
    }
    return true;
}

// ============================== APK verification ==============================
// build-apk signs and verify-apk checks. They share the constants and the
// chunked-digest code above and deliberately share nothing else: the verifier
// re-reads the file the way an independent consumer would instead of trusting
// the structures the builder still has in memory, because a builder checking its
// own in-memory state would happily confirm a file it never wrote correctly.
namespace Verify {

struct ZipEntry {
    std::string name;
    uint32_t crc = 0, compSize = 0, rawSize = 0;
    uint16_t method = 0;
    size_t dataOff = 0;
};
struct Zip {
    std::vector<ZipEntry> entries;
    size_t cdStart = 0, cdSize = 0, eocdOff = 0;
    uint16_t entryCount = 0;
};

static uint16_t rd16(const std::vector<uint8_t>& b, size_t p) { return (uint16_t)(b[p] | ((uint16_t)b[p + 1] << 8)); }
static uint32_t rd32(const std::vector<uint8_t>& b, size_t p) {
    return (uint32_t)b[p] | ((uint32_t)b[p + 1] << 8) | ((uint32_t)b[p + 2] << 16) | ((uint32_t)b[p + 3] << 24);
}
static uint64_t rd64(const std::vector<uint8_t>& b, size_t p) {
    uint64_t v = 0;
    for (int k = 7; k >= 0; --k) v = (v << 8) | b[p + k];
    return v;
}
static bool readZip(const std::vector<uint8_t>& b, Zip& z, std::string& err) {
    if (b.size() < 22) { err = "file is smaller than an End of Central Directory record"; return false; }
    const size_t minI = b.size() > 65557 + 22 ? b.size() - 65557 - 22 : 0;
    bool found = false;
    for (size_t i = b.size() - 22; ; --i) {
        if (rd32(b, i) == 0x06054b50u) { z.eocdOff = i; found = true; break; }
        if (i == minI) break;
    }
    if (!found) { err = "no End of Central Directory record"; return false; }
    z.entryCount = rd16(b, z.eocdOff + 10);
    z.cdSize = rd32(b, z.eocdOff + 12);
    z.cdStart = rd32(b, z.eocdOff + 16);
    if ((uint64_t)z.cdStart + z.cdSize > b.size() || z.cdStart + z.cdSize != z.eocdOff) {
        err = "the central directory does not end where the EOCD starts"; return false;
    }
    size_t p = z.cdStart;
    const size_t end = z.cdStart + z.cdSize;
    std::set<std::string> seenNames;
    while (p + 46 <= end) {
        if (rd32(b, p) != 0x02014b50u) { err = "a central directory entry has a bad signature"; return false; }
        ZipEntry ze;
        ze.method = rd16(b, p + 10);
        ze.crc = rd32(b, p + 16);
        ze.compSize = rd32(b, p + 20);
        ze.rawSize = rd32(b, p + 24);
        const uint16_t nameLen = rd16(b, p + 28), extraLen = rd16(b, p + 30), commentLen = rd16(b, p + 32);
        const size_t localOff = rd32(b, p + 42);
        // The fixed header is inside the directory, but its variable-length
        // tail may not be: bound name/extra/comment before touching the name.
        // Without this, a nameLen of 0xffff read past the file (ASan confirmed
        // a heap-buffer-overflow that also echoed about 64 KB of heap).
        const size_t nameAt = p + 46;
        if (nameAt > end || nameLen > end - nameAt) { err = "a central directory entry name runs past the directory"; return false; }
        if (extraLen > end - (nameAt + nameLen) || commentLen > end - (nameAt + nameLen + extraLen)) {
            err = "a central directory entry runs past the directory"; return false;
        }
        ze.name.assign(b.begin() + (long)nameAt, b.begin() + (long)(nameAt + nameLen));
        if (!zipNameSafe(ze.name)) { err = "entry name is not a safe archive path: " + ze.name; return false; }
        // Two entries with one name make "which bytes are signed?" ambiguous:
        // different consumers pick different copies. No real APK needs it.
        if (!seenNames.insert(ze.name).second) { err = "duplicate entry name: " + ze.name; return false; }
        if (localOff + 30 > b.size() || rd32(b, localOff) != 0x04034b50u) {
            err = "entry " + ze.name + " has a bad local header"; return false;
        }
        if (rd16(b, localOff + 26) != nameLen) { err = "entry " + ze.name + ": local header and central directory disagree on the name length"; return false; }
        // The two copies have to be byte-identical: a consumer that reads the
        // local header sees a different file than one that trusts the central
        // directory otherwise, and the signature only covers one of them.
        const size_t localNameAt = localOff + 30;
        if (nameLen > b.size() - localNameAt) { err = "entry " + ze.name + ": local header name runs past the end of the file"; return false; }
        // Byte-compare as unsigned bytes: ze.name is std::string (char is
        // signed on x86_64), so a mixed signed/unsigned comparison promoted
        // bytes >= 0x80 to negative ints and every non-ASCII (e.g. UTF-8
        // Chinese) entry name failed the comparison.
        if (std::memcmp(ze.name.data(), b.data() + localNameAt, nameLen) != 0) {
            err = "entry " + ze.name + ": local header and central directory disagree on the name"; return false;
        }
        if (rd32(b, localOff + 14) != ze.crc) { err = "entry " + ze.name + ": local header and central directory disagree on CRC-32"; return false; }
        if (rd16(b, localOff + 8) != ze.method) { err = "entry " + ze.name + ": local header and central directory disagree on compression method"; return false; }
        if (rd32(b, localOff + 18) != ze.compSize) { err = "entry " + ze.name + ": local header and central directory disagree on compressed size"; return false; }
        if (rd32(b, localOff + 22) != ze.rawSize) { err = "entry " + ze.name + ": local header and central directory disagree on uncompressed size"; return false; }
        if (ze.method != 0 && ze.method != 8) { err = "entry " + ze.name + ": unsupported compression method " + std::to_string(ze.method); return false; }
        if (ze.method == 0 && ze.compSize != ze.rawSize) { err = "entry " + ze.name + ": STORED entry compressed size differs from uncompressed size"; return false; }
        ze.dataOff = localOff + 30 + rd16(b, localOff + 26) + rd16(b, localOff + 28);
        if (ze.dataOff > b.size() || ze.compSize > b.size() - ze.dataOff) { err = "entry " + ze.name + " runs past the end of the file"; return false; }
        z.entries.push_back(ze);
        p += 46 + nameLen + extraLen + commentLen;
    }
    if (p != end) { err = "the central directory has a truncated entry"; return false; }
    if (z.entries.size() != z.entryCount) { err = "central directory entry count disagrees with the EOCD"; return false; }
    return true;
}
static const ZipEntry* findEntry(const Zip& z, const std::string& name) {
    for (const ZipEntry& e : z.entries) if (e.name == name) return &e;
    return nullptr;
}
// Uncompressed entry bytes (inflating method 8). Empty result on
// a malformed deflate stream or a size mismatch -- callers check
// the size/CRC, so a bad stream fails the digest comparisons.
static std::vector<uint8_t> entryData(const std::vector<uint8_t>& b, const ZipEntry& e) {
    if (e.method == 0)
        return std::vector<uint8_t>(b.begin() + (long)e.dataOff, b.begin() + (long)(e.dataOff + e.compSize));
    std::vector<uint8_t> out;
    if (!Deflate::inflate(b.data() + e.dataOff, e.compSize, out) ||
        out.size() != e.rawSize)
        return {};
    return out;
}

// --- JAR (v1) signature files
struct JarSection {
    std::string name;                                   // empty for the main section
    std::string raw;                                    // section text, blank-line terminator included
    std::map<std::string, std::string> attrs;
};
static std::vector<JarSection> parseJarFile(const std::string& text) {
    std::vector<JarSection> out;
    size_t p = 0;
    while (p < text.size()) {
        size_t e = text.find("\r\n\r\n", p);
        if (e == std::string::npos) { out.push_back({}); out.back().raw = text.substr(p); break; }
        out.push_back({});
        out.back().raw = text.substr(p, e - p + 2);     // keep the section's own trailing CRLF
        p = e + 4;
    }
    for (JarSection& s : out) {
        std::string line, lastKey;
        for (size_t i = 0; i <= s.raw.size(); ++i) {
            const bool atEnd = (i == s.raw.size());
            if (!atEnd && s.raw[i] != '\n') { line.push_back(s.raw[i]); continue; }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) {
                if (line[0] == ' ') { if (!lastKey.empty()) s.attrs[lastKey] += line.substr(1); }
                else {
                    const size_t colon = line.find(": ");
                    if (colon != std::string::npos) { lastKey = line.substr(0, colon); s.attrs[lastKey] = line.substr(colon + 2); }
                    else lastKey.clear();
                }
            }
            line.clear();
            if (atEnd) break;
        }
        auto it = s.attrs.find("Name");
        if (it != s.attrs.end()) s.name = it->second;
    }
    return out;
}

// --- PKCS#7 SignedData (v1)
static bool pkcs7Verify(const std::vector<uint8_t>& sf, const std::vector<uint8_t>& p7,
                        std::vector<uint8_t>& certOut, std::string& err) {
    static const uint8_t oidMsgDigest[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x09,0x04};
    static const uint8_t oidContentType[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x09,0x03};
    static const uint8_t oidIdData[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x07,0x01};
    DerNode ci;
    if (!derAt(p7, 0, ci) || ci.tag != 0x30) { err = "the v1 signature file is not a DER SEQUENCE"; return false; }
    const std::vector<DerNode> ciKids = derChildren(p7, ci);
    if (ciKids.size() != 2 || ciKids[1].tag != 0xA0) { err = "the v1 signature file is not a PKCS#7 ContentInfo"; return false; }
    DerNode sd;
    if (!derAt(p7, ciKids[1].hdr, sd) || sd.tag != 0x30) { err = "the v1 signature file has no SignedData"; return false; }
    const std::vector<DerNode> sdKids = derChildren(p7, sd);
    if (sdKids.size() < 5 || sdKids[3].tag != 0xA0 || sdKids[4].tag != 0x31) {
        err = "SignedData layout is not the one Aster emits"; return false;
    }
    DerNode cert0;
    if (!derAt(p7, sdKids[3].hdr, cert0) || cert0.tag != 0x30) { err = "SignedData carries no certificate"; return false; }
    certOut = derSlice(p7, cert0);
    DerNode si;
    if (!derAt(p7, sdKids[4].hdr, si) || si.tag != 0x30) { err = "SignedData carries no SignerInfo"; return false; }
    const std::vector<DerNode> siKids = derChildren(p7, si);
    if (siKids.size() != 5 && siKids.size() != 6) { err = "SignerInfo layout is unexpected"; return false; }
    const bool hasAttrs = (siKids.size() == 6);
    const DerNode& sigNode = hasAttrs ? siKids[5] : siKids[4];
    if (sigNode.tag != 0x04) { err = "the SignerInfo signature is not an OCTET STRING"; return false; }
    const std::vector<uint8_t> sig(p7.begin() + (long)sigNode.hdr, p7.begin() + (long)(sigNode.hdr + sigNode.len));

    std::vector<uint8_t> toHash;
    if (hasAttrs) {
        const DerNode& sa = siKids[3];
        if (sa.tag != 0xA0) { err = "signed attributes are not tagged [0]"; return false; }
        bool mdOk = false, ctOk = false;
        for (const DerNode& attr : derChildren(p7, sa)) {
            if (attr.tag != 0x30) continue;
            const std::vector<DerNode> ak = derChildren(p7, attr);
            if (ak.size() != 2 || ak[0].tag != 0x06 || ak[1].tag != 0x31) continue;
            const bool isMd = ak[0].len == sizeof(oidMsgDigest) &&
                              memcmp(p7.data() + ak[0].hdr, oidMsgDigest, sizeof(oidMsgDigest)) == 0;
            const bool isCt = ak[0].len == sizeof(oidContentType) &&
                              memcmp(p7.data() + ak[0].hdr, oidContentType, sizeof(oidContentType)) == 0;
            const std::vector<DerNode> vals = derChildren(p7, ak[1]);
            if (vals.size() != 1) continue;
            if (isMd && vals[0].tag == 0x04) {
                SHA256 md; md.upd(sf.data(), sf.size());
                mdOk = std::vector<uint8_t>(p7.begin() + (long)vals[0].hdr,
                                            p7.begin() + (long)(vals[0].hdr + vals[0].len)) == md.fin();
            }
            if (isCt && vals[0].tag == 0x06)
                ctOk = vals[0].len == sizeof(oidIdData) &&
                       memcmp(p7.data() + vals[0].hdr, oidIdData, sizeof(oidIdData)) == 0;
        }
        if (!mdOk) { err = "the signed message-digest attribute does not match SHA-256(CERT.SF)"; return false; }
        if (!ctOk) { err = "the signed content-type attribute is not id-data"; return false; }
        // RFC 5652 5.4: the bytes that were signed are the signed attributes
        // re-tagged from IMPLICIT [0] to SET OF. Length is unchanged, and the
        // attributes are never re-encoded -- DER SET OF ordering would be a
        // second, avoidable chance to get it wrong.
        toHash = derSlice(p7, sa);
        toHash[0] = 0x31;
    } else {
        toHash = sf;
    }
    // The SignerInfo signature-algorithm OID must be rsaEncryption or
    // id-ecPublicKey (the two apksigner emits), matching the certificate.
    {
        static const uint8_t oidRsaEnc[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01};
        static const uint8_t oidEcPub[] = {0x2a,0x86,0x48,0xce,0x3d,0x02,0x01};
        const DerNode& algNode = hasAttrs ? siKids[4] : siKids[3];
        bool algOk = false;
        if (algNode.tag == 0x30)
            for (const DerNode& c : derChildren(p7, algNode)) {
                if (c.tag != 0x06) continue;
                if (c.len == sizeof(oidRsaEnc) &&
                    memcmp(p7.data() + c.hdr, oidRsaEnc, sizeof(oidRsaEnc)) == 0) algOk = true;
                if (c.len == sizeof(oidEcPub) &&
                    memcmp(p7.data() + c.hdr, oidEcPub, sizeof(oidEcPub)) == 0) algOk = true;
            }
        if (!algOk) { err = "the SignerInfo signature algorithm is neither rsaEncryption nor id-ecPublicKey"; return false; }
    }
    const PublicKeyInfo pub = publicKeyInfo(certSubjectPublicKeyInfo(certOut),
                                            "the APK certificate");
    SHA256 md; md.upd(toHash.data(), toHash.size());
    if (!verifyHash(pub, md.fin(), sig)) { err = "the PKCS#7 signature did not verify"; return false; }
    return true;
}

// --- APK Signing Block (v2)
static bool findSigningBlock(const std::vector<uint8_t>& b, const Zip& z, size_t& sbStart, size_t& sbEnd,
                             std::string& err) {
    if (z.cdStart < 24) { err = "no APK Signing Block (the central directory starts too early)"; return false; }
    static const char magic[16] = {'A','P','K',' ','S','i','g',' ','B','l','o','c','k',' ','4','2'};
    if (memcmp(b.data() + z.cdStart - 16, magic, 16) != 0) { err = "no APK Signing Block magic"; return false; }
    const uint64_t size2 = rd64(b, z.cdStart - 24);
    if (size2 < 24 || size2 + 8 > z.cdStart) { err = "APK Signing Block size is out of range"; return false; }
    sbEnd = z.cdStart;
    sbStart = z.cdStart - (size_t)size2 - 8;
    if (rd64(b, sbStart) != size2) { err = "the two APK Signing Block size fields disagree"; return false; }
    return true;
}
static bool lpRead(const std::vector<uint8_t>& b, size_t p, size_t end, std::vector<uint8_t>& out, size_t& next) {
    if (p + 4 > end || p + 4 > b.size()) return false;
    const uint32_t n = rd32(b, p);
    if ((size_t)n > end - p - 4) return false;
    out.assign(b.begin() + (long)(p + 4), b.begin() + (long)(p + 4 + n));
    next = p + 4 + n;
    return true;
}
// Sequence of (uint64 length, uint32 ID, value) as the Signing Block writer
// emits it. The length prefix here is 64-bit -- unlike the uint32 one used for
// the pairs nested inside a v2 block -- and counts the ID plus the value.
static bool readPairs(const std::vector<uint8_t>& b,
                      std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& out) {
    size_t p = 0;
    while (p < b.size()) {
        if (b.size() - p < 12) return false;                 // need len + id, and a pair is never empty
        const uint64_t pairLen = rd64(b, p);
        if (pairLen < 4 || pairLen > 0xFFFFFFFFull) return false;
        const size_t total = 8 + (size_t)pairLen;            // the length counts the ID and the value, not itself
        if (total > b.size() - p) return false;
        const uint32_t id = rd32(b, p + 8);
        out.push_back({id, std::vector<uint8_t>(b.begin() + (long)(p + 12), b.begin() + (long)(p + total))});
        p += total;
    }
    return true;
}
// The same idea one level down: the pairs nested inside a v2 block (digests,
// signatures) carry a 32-bit length, and their value is itself length-prefixed.
static bool readPairs32(const std::vector<uint8_t>& b,
                        std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& out) {
    size_t p = 0;
    while (p < b.size()) {
        if (b.size() - p < 8) return false;
        const uint32_t len = rd32(b, p);
        if (len < 4 || (size_t)len > b.size() - p - 4) return false;
        out.push_back({rd32(b, p + 4),
                       std::vector<uint8_t>(b.begin() + (long)(p + 8), b.begin() + (long)(p + 4 + len))});
        p += 4 + (size_t)len;
    }
    return true;
}

struct Report {
    bool ok = true;
    std::ostream* log = nullptr;
    void pass(const std::string& m) { *log << "    OK:   " << m << "\n"; }
    void fail(const std::string& m) { ok = false; *log << "    FAIL: " << m << "\n"; }
};

// Every check, in order. Returns true only if all of them pass.
bool verify(const std::vector<uint8_t>& b, std::ostream& log) {
    Report r; r.log = &log;

    *r.log << "[1] ZIP structure\n";
    Zip z;
    std::string err;
    if (!readZip(b, z, err)) { r.fail(err); return false; }
    r.pass("EOCD at " + std::to_string(z.eocdOff) + ": " + std::to_string(z.entries.size()) +
           " entries, central directory at " + std::to_string(z.cdStart));
    bool crcOk = true;
    for (const ZipEntry& e : z.entries) {
        // CRC-32 covers the uncompressed bytes; a deflated entry
        // must inflate to exactly rawSize bytes with that CRC.
        std::vector<uint8_t> raw = entryData(b, e);
        if (raw.size() != e.rawSize) {
            crcOk = false;
            r.fail("entry " + e.name + ": deflate stream does not inflate to the recorded uncompressed size " +
                   std::to_string(e.rawSize));
            continue;
        }
        if (crc32(raw.data(), raw.size()) != e.crc) { crcOk = false; r.fail("entry " + e.name + ": CRC-32 mismatch"); }
    }
    if (crcOk) r.pass("every entry inflates to its recorded size and its CRC-32 matches its central directory record");
    // v0.23.82-dev: since API 30 the installer refuses an APK whose
    // resources.arsc is stored uncompressed but not 4-byte aligned
    // (INSTALL_FAILED_INVALID_APK, -124), and the manifest is binary XML
    // read in 4-byte words. Some devices do not enforce it, so an APK can
    // install on one phone and fail on another — which is how this shipped
    // unnoticed. The data offsets are already computed by readZip above.
    bool alignOk = true;
    {
        // resources.arsc is mmap'd by the platform: it must stay
        // STORED and 4-byte aligned even in a compressed package.
        const ZipEntry* e = findEntry(z, "resources.arsc");
        // Absent is valid (slim 2026-12-15): a package with no
        // app resources needs no table; a dangling app
        // reference is caught by the verify-t-apk axml
        // resource-reference check (and the installer).
        if (!e) { /* no resource table */ }
        else if (e->method != 0) { r.fail("resources.arsc is compressed; it must be STORED (the platform mmaps it)"); alignOk = false; }
        else if (e->dataOff % 4 != 0) { r.fail("resources.arsc data starts at " + std::to_string(e->dataOff) + " (not 4-byte aligned)"); alignOk = false; }
        // The manifest may be deflated (inflated before parsing);
        // stored, it is binary XML read in 4-byte words.
        const ZipEntry* m = findEntry(z, "AndroidManifest.xml");
        if (!m) { r.fail("missing AndroidManifest.xml"); alignOk = false; }
        else if (m->method == 0 && m->dataOff % 4 != 0) { r.fail("AndroidManifest.xml data starts at " + std::to_string(m->dataOff) + " (not 4-byte aligned)"); alignOk = false; }
    }
    if (alignOk) r.pass("resources.arsc absent or STORED and 4-byte aligned; AndroidManifest.xml is deflated or STORED 4-byte aligned");
    // v0.23.82-dev: the system installer scans local headers sequentially
    // from offset 0 (libziparchive/PackageParser) — it does not start from
    // the central directory the way zipfile, apksigner and this verifier do.
    // A raw gap before a local header makes the device parse fail while
    // every desktop check passes: a v2.8 Gallery built with pre-header
    // alignment padding was refused on a real device ("package parse
    // error") while the MT-re-signed copy of the same file installed fine.
    // Entries must tile [0, signing block start) with no gaps. The walk
    // ends at the signing block (found by findSigningBlock, the same
    // function section [3] uses) or at the central directory when there is
    // no block. A malformed block is section [3]'s error to report, so the
    // walk is skipped then; an entry with a data descriptor (flag bit 3)
    // hides its size from its header, so the walk cannot be trusted there
    // either — this writer never sets that flag.
    {
        size_t walkEnd = z.cdStart;
        bool skipWalk = false;
        {
            size_t sbS = 0, sbE = 0; std::string sbErr;
            if (findSigningBlock(b, z, sbS, sbE, sbErr)) {
                walkEnd = sbS;
            } else {
                static const char magic[16] = {'A','P','K',' ','S','i','g',' ','B','l','o','c','k',' ','4','2'};
                if (z.cdStart >= 16 && std::memcmp(b.data() + z.cdStart - 16, magic, 16) == 0)
                    skipWalk = true;
            }
        }
        size_t p = 0, walked = 0;
        bool walkOk = true, sawDescriptor = false;
        while (!skipWalk && p < walkEnd) {
            if (p + 30 > b.size() || rd32(b, p) != 0x04034b50u) { walkOk = false; break; }
            if (rd16(b, p + 6) & 0x08) { sawDescriptor = true; break; }
            const uint16_t nl = rd16(b, p + 26), el = rd16(b, p + 28);
            const size_t end = p + 30 + nl + el + rd32(b, p + 18);
            if (end > b.size()) { walkOk = false; break; }
            p = end;
            ++walked;
        }
        if (skipWalk) {
            r.pass("local-header walk skipped (a malformed signing block is section [3]'s error to report)");
        } else if (sawDescriptor) {
            r.pass("local-header walk skipped (a data descriptor hides an entry size)");
        } else if (!walkOk) {
            r.fail("local entries are not contiguous from offset 0 (a gap before a local header breaks the system installer)");
        } else if (walked != z.entries.size()) {
            r.fail("local-header walk found " + std::to_string(walked) + " entries but the central directory lists " + std::to_string(z.entries.size()));
        } else if (p != walkEnd) {
            r.fail("local entries end at " + std::to_string(p) + " but the " + (walkEnd == z.cdStart ? std::string("central directory") : std::string("signing block")) + " starts at " + std::to_string(walkEnd));
        } else {
            r.pass(std::string("local entries are contiguous from offset 0") + (walkEnd == z.cdStart ? ", no signing block" : ", signing block follows immediately"));
        }
    }

    *r.log << "[2] v1 (JAR) signature\n";
    const ZipEntry *mfE = findEntry(z, "META-INF/MANIFEST.MF"),
                   *sfE = findEntry(z, "META-INF/CERT.SF"),
                   *rsaE = findEntry(z, "META-INF/CERT.RSA"),
                   *ecE = findEntry(z, "META-INF/CERT.EC");
    const ZipEntry* sigE = rsaE ? rsaE : ecE;
    // Schemes present are verified; schemes absent are judged
    // against the manifest minSdk by the independent verifier
    // (verify-t-apk), which parses the AXML this section does not.
    // A partial v1 (some META-INF files, not all) is malformed in
    // every scheme combination.
    const bool v1Present = mfE && sfE && sigE && !(rsaE && ecE);
    std::vector<JarSection> sfSecs;
    std::vector<uint8_t> v1Cert;
    if (!v1Present && (mfE || sfE || sigE)) {
        r.fail("partial v1 signature: META-INF/MANIFEST.MF, CERT.SF and CERT.RSA/CERT.EC must appear together");
        return false;
    }
    if (!v1Present) r.pass("v1 absent (no META-INF signature files)");
    if (v1Present) {
    const std::vector<uint8_t> mf = entryData(b, *mfE), sf = entryData(b, *sfE), p7 = entryData(b, *sigE);
    if (mf.size() != mfE->rawSize || sf.size() != sfE->rawSize || p7.size() != sigE->rawSize) {
        r.fail("a META-INF signature file does not inflate to its recorded size");
        return false;
    }
    const std::string mfText(mf.begin(), mf.end()), sfText(sf.begin(), sf.end());
    const std::vector<JarSection> mfSecs = parseJarFile(mfText);
    sfSecs = parseJarFile(sfText);
    // A signature file with tens of thousands of tiny sections used to make the
    // SF x MANIFEST scan quadratic. Real APKs are far below this, and the scan
    // below now goes through a map anyway.
    if (mfSecs.size() > 20000 || sfSecs.size() > 20000) {
        r.fail("MANIFEST.MF or CERT.SF has too many sections");
        return false;
    }

    size_t checked = 0;
    for (const JarSection& s : mfSecs) {
        if (s.name.empty()) continue;
        const ZipEntry* target = findEntry(z, s.name);
        if (!target) { r.fail("MANIFEST.MF covers " + s.name + ", which is not in the archive"); continue; }
        auto it = s.attrs.find("SHA-256-Digest");
        if (it == s.attrs.end()) { r.fail("MANIFEST.MF section for " + s.name + " has no SHA-256-Digest"); continue; }
        // The v1 digest covers the uncompressed bytes, inflated
        // here; silently skipping a compressed entry would make a
        // v1 signature that covers nothing look complete.
        std::vector<uint8_t> raw = entryData(b, *target);
        if (raw.size() != target->rawSize) {
            r.fail("MANIFEST.MF digest for " + s.name + " cannot be verified: the entry does not inflate to its recorded size");
            continue;
        }
        SHA256 md; md.upd(raw.data(), raw.size());
        if (b64decode(it->second) != md.fin()) { r.fail("MANIFEST.MF digest for " + s.name + " does not match the entry"); continue; }
        ++checked;
    }
    if (checked) r.pass("MANIFEST.MF: " + std::to_string(checked) + " entries, every SHA-256-Digest matches");

    // v0.23.61-dev: v1 integrity means the manifest covers every payload
    // entry, not just that the entries it happens to mention are intact. An
    // extra entry no section names would otherwise ride along unsigned.
    std::set<std::string> mfCovered;
    for (const JarSection& s : mfSecs) if (!s.name.empty()) mfCovered.insert(s.name);
    for (const ZipEntry& e : z.entries) {
        if (e.name.rfind("META-INF/", 0) == 0) continue;   // signature files are the signer's own
        if (!e.name.empty() && e.name.back() == '/') continue;
        if (!mfCovered.count(e.name))
            r.fail("entry " + e.name + " is not covered by MANIFEST.MF");
    }

    bool manifestDigestOk = false;
    for (const JarSection& s : sfSecs)
        if (s.name.empty()) {
            auto it = s.attrs.find("SHA-256-Digest-Manifest");
            if (it != s.attrs.end()) {
                SHA256 md; md.upd(mf.data(), mf.size());
                manifestDigestOk = (b64decode(it->second) == md.fin());
            }
        }
    if (manifestDigestOk) r.pass("CERT.SF SHA-256-Digest-Manifest matches SHA-256(MANIFEST.MF)");
    else r.fail("CERT.SF has no SHA-256-Digest-Manifest matching SHA-256(MANIFEST.MF)");

    size_t sfChecked = 0;
    std::map<std::string, const JarSection*> mfByName;
    for (const JarSection& m : mfSecs) if (!m.name.empty()) mfByName[m.name] = &m;
    for (const JarSection& s : sfSecs) {
        if (s.name.empty()) continue;
        auto it = s.attrs.find("SHA-256-Digest");
        if (it == s.attrs.end()) continue;
        auto m = mfByName.find(s.name);
        if (m != mfByName.end()) {
            SHA256 md; md.upd((const uint8_t*)m->second->raw.data(), m->second->raw.size());
            if (b64decode(it->second) != md.fin()) r.fail("CERT.SF digest for " + s.name + " does not match MANIFEST.MF");
            else ++sfChecked;
        }
    }
    if (sfChecked) r.pass("CERT.SF: " + std::to_string(sfChecked) + " per-entry digests match MANIFEST.MF");

    if (pkcs7Verify(sf, p7, v1Cert, err))
            r.pass(std::string(sigE->name) + " PKCS#7 signature over CERT.SF verified (" +
                   signAlgName(ecE != nullptr) + ")");
    else r.fail(err);
    } // v1Present

    *r.log << "[3] v2 (APK Signing Block) signature\n";
    size_t sbStart = 0, sbEnd = 0;
    bool blockPresent = findSigningBlock(b, z, sbStart, sbEnd, err);
    if (!blockPresent) {
        // Magic present but malformed (size fields disagree / out of range)
        // is a broken v2/v3 signature, not a v1-only package: never let a
        // corrupted Signing Block downgrade verification to v1 alone.
        static const char magic[16] = {'A','P','K',' ','S','i','g',' ','B','l','o','c','k',' ','4','2'};
        if (z.cdStart >= 16 && memcmp(b.data() + z.cdStart - 16, magic, 16) == 0) {
            r.fail(err); return false;
        }
        if (!v1Present) { r.fail("no signature at all: " + err + ", and no v1 signature"); return false; }
        r.pass("no APK Signing Block (v1-only package)");
        return r.ok;
    }
    r.pass("Signing Block at [" + std::to_string(sbStart) + ", " + std::to_string(sbEnd) + "): " +
           std::to_string(sbEnd - sbStart) + " bytes, size fields agree, central directory follows immediately");
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> pairs;
    if (!readPairs(std::vector<uint8_t>(b.begin() + (long)(sbStart + 8), b.begin() + (long)(sbEnd - 24)), pairs)) {
        r.fail("the Signing Block's ID-value pairs are malformed"); return false;
    }
    // v0.23.81-dev: every Signing Block ID may appear at most once. The old
    // code silently kept the last v2 pair (0x7109871a) and ignored the first,
    // so two different v2 signatures verified differently depending on which
    // copy a verifier picked. Unknown IDs are still ignored (a single v3.1
    // pair verifies), but a repeated ID of any kind is now a hard failure.
    {
        std::set<uint32_t> seenIds;
        for (const auto& pr : pairs) {
            if (!seenIds.insert(pr.first).second) {
                char buf[16]; snprintf(buf, sizeof(buf), "%08x", pr.first);
                r.fail(std::string("the Signing Block has two pairs with ID 0x") + buf +
                       " (duplicate Signing Block ID)");
                return false;
            }
        }
    }
    std::string ids;
    for (const auto& pr : pairs)
        ids += (ids.empty() ? "" : ", ") + std::string("0x") + [&] {
            char buf[16]; snprintf(buf, sizeof(buf), "%08x", pr.first); return std::string(buf);
        }();
    r.pass("ID-value pairs: " + ids);
    const std::vector<uint8_t>* v2Blob = nullptr;
    for (const auto& pr : pairs) if (pr.first == APKv2::kBlockId) v2Blob = &pr.second;
    const std::vector<uint8_t>* v3BlobPre = nullptr;
    for (const auto& pr : pairs) if (pr.first == APKv3::kBlockId) v3BlobPre = &pr.second;
    if (!v2Blob && !v3BlobPre) {
        r.fail("the Signing Block carries neither a v2 (0x7109871a) nor a v3 (0xf05368c0) pair");
        return false;
    }
    if (!v2Blob) r.pass("v2 absent (no 0x7109871a pair)");
    // The content digest both schemes sign, recomputed once.
    std::vector<uint8_t> eocdForDigest(b.begin() + (long)z.eocdOff, b.end());
    for (int k = 0; k < 4; ++k) eocdForDigest[16 + k] = (uint8_t)((uint32_t)sbStart >> (k * 8));
    const std::vector<uint8_t> want = APKv2::contentDigest({
        {b.data(), sbStart},
        {b.data() + z.cdStart, z.cdSize},
        {eocdForDigest.data(), eocdForDigest.size()}});
    std::vector<uint8_t> v2Cert, v3Cert;
    auto unwrap = [](const std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& in,
                     std::vector<std::pair<uint32_t, std::vector<uint8_t>>>& out) {
        for (const auto& pr : in) {
            std::vector<uint8_t> v; size_t nx = 0;
            if (!lpRead(pr.second, 0, pr.second.size(), v, nx) || nx != pr.second.size()) return false;
            out.push_back({pr.first, v});
        }
        return true;
    };
    if (v2Blob) {
    std::vector<uint8_t> signersBlob, signer, signedData, signatures, publicKey, digests, certificates;
    size_t q = 0, signerFieldsEnd = 0, v2Used = 0;
    if (!lpRead(*v2Blob, 0, v2Blob->size(), signersBlob, v2Used) ||
        !lpRead(signersBlob, 0, signersBlob.size(), signer, q) ||
        !lpRead(signer, 0, signer.size(), signedData, q) ||
        !lpRead(signer, q, signer.size(), signatures, q) ||
        !lpRead(signer, q, signer.size(), publicKey, signerFieldsEnd) ||
        !lpRead(signedData, 0, signedData.size(), digests, q) ||
        !lpRead(signedData, q, signedData.size(), certificates, q)) {
        r.fail("the v2 signer does not parse"); return false;
    }
    // v0.23.61-dev: consume each sequence completely. Reading the first signer
    // and ignoring whatever follows would let a second signer (or trailing
    // garbage) ride along unverified while this report still says OK.
    if (v2Used != v2Blob->size()) {
        r.fail("the v2 block has trailing bytes after the signers sequence");
        return false;
    }
    if (signerFieldsEnd != signer.size()) {
        r.fail("the v2 signer has trailing bytes");
        return false;
    }
    // Standard v2 signed-data ends after the additional-attributes sequence.
    // Aster's writer has historically emitted one extra empty length-prefixed
    // field; both spellings are fully consumed here, and anything else is
    // still rejected as trailing bytes.
    {
        std::vector<uint8_t> extra;
        if (q < signedData.size() && !lpRead(signedData, q, signedData.size(), extra, q)) {
            r.fail("the v2 signed-data additional attributes do not parse");
            return false;
        }
        if (q < signedData.size()) {
            std::vector<uint8_t> trailing;
            if (!lpRead(signedData, q, signedData.size(), trailing, q) || !trailing.empty()) {
                r.fail("the v2 signed-data has unrecognized trailing bytes");
                return false;
            }
        }
    }
    if (q != signedData.size()) {
        r.fail("the v2 signed-data has trailing bytes this verifier does not understand");
        return false;
    }
    {
        size_t sq = 0; std::vector<uint8_t> tmp;
        if (!lpRead(signersBlob, sq, signersBlob.size(), tmp, sq) || sq != signersBlob.size()) {
            r.fail("the v2 block has more than one signer; this verifier handles exactly one");
            return false;
        }
    }
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> digestPairs, sigPairs, digestRaw, sigRaw;
    if (!readPairs32(digests, digestRaw) || !readPairs32(signatures, sigRaw) ||
        digestRaw.empty() || sigRaw.empty()) {
        r.fail("the v2 digests or signatures do not parse"); return false;
    }
    // Each pair's value is itself length-prefixed, so unwrap one layer before
    // comparing it with a digest or feeding it to the RSA verifier.
    if (!unwrap(digestRaw, digestPairs) || !unwrap(sigRaw, sigPairs)) {
        r.fail("the v2 digests or signatures are not length-prefixed properly"); return false;
    }
    std::vector<std::vector<uint8_t>> v2Certs;
    {
        size_t cq = 0;
        while (cq < certificates.size()) {
            std::vector<uint8_t> c;
            if (!lpRead(certificates, cq, certificates.size(), c, cq)) {
                r.fail("the v2 certificate list is malformed");
                return false;
            }
            if (c.empty()) { r.fail("the v2 certificate list contains an empty certificate"); return false; }
            v2Certs.push_back(std::move(c));
        }
    }
    if (v2Certs.empty()) { r.fail("the v2 signer carries no certificate"); return false; }
    v2Cert = v2Certs.front();
    r.pass("v2 block parses: signed-data " + std::to_string(signedData.size()) + " B, public key " +
           std::to_string(publicKey.size()) + " B, " + std::to_string(v2Certs.size()) + " certificate(s)");

    if (publicKey == certSubjectPublicKeyInfo(v2Cert))
        r.pass("the v2 public key is the certificate's SubjectPublicKeyInfo");
    else r.fail("the v2 public key does not match the certificate it carries");

    const PublicKeyInfo v2Pub = publicKeyInfo(publicKey, "the v2 public key");
    const uint32_t v2Alg = v2Pub.ec ? APKv2::kAlgEcdsaSha256
                                    : APKv2::kAlgRsaPkcs1Sha256;
    bool digestOk = false;
    for (const auto& pr : digestPairs) if (pr.first == v2Alg) digestOk = (pr.second == want);
    if (digestOk) r.pass("the v2 content digest recomputed over entries + central directory + EOCD matches");
    else r.fail("the v2 content digest does not match the APK as it stands on disk");

    SHA256 sdHash; sdHash.upd(signedData.data(), signedData.size());
    bool sigOk = false;
    for (const auto& pr : sigPairs)
        if (pr.first == v2Alg) sigOk = verifyHash(v2Pub, sdHash.fin(), pr.second);
    if (sigOk) r.pass(std::string("the v2 signature over signed-data verified (") +
                      signAlgName(v2Pub.ec) + ")");
    else r.fail("the v2 signature over signed-data did not verify");
    } // v2Blob

    // [3b] v3 (v0.23.82-dev). Same shape as v2, except the signer and the
    // signed-data each carry minSDK/maxSDK as raw little-endian uint32s
    // (not length-prefixed), and the signed-data has no trailing empty
    // field. The content digest is the v2 one, recomputed above as `want`.
    *r.log << "[3b] v3 (APK Signing Block) signature\n";
    const std::vector<uint8_t>* v3Blob = v3BlobPre;
    if (!v3Blob) r.pass("v3 absent (no 0xf05368c0 pair)");
    if (v3Blob) {
    std::vector<uint8_t> v3SignersBlob, v3Signer, v3SignedData, v3Signatures, v3PublicKey,
                         v3Digests, v3Certificates, v3Attributes;
    size_t v3Used = 0, v3SignerEnd = 0;
    if (!lpRead(*v3Blob, 0, v3Blob->size(), v3SignersBlob, v3Used) ||
        !lpRead(v3SignersBlob, 0, v3SignersBlob.size(), v3Signer, v3SignerEnd)) {
        r.fail("the v3 signer does not parse"); return false;
    }
    if (v3Used != v3Blob->size()) {
        r.fail("the v3 block has trailing bytes after the signers sequence");
        return false;
    }
    {
        size_t sq = 0; std::vector<uint8_t> tmp;
        if (!lpRead(v3SignersBlob, sq, v3SignersBlob.size(), tmp, sq) || sq != v3SignersBlob.size()) {
            r.fail("the v3 block has more than one signer; this verifier handles exactly one");
            return false;
        }
    }
    // signer: lp(signedData) u32 minSDK u32 maxSDK lp(signatures) lp(publicKey)
    size_t p = 0;
    if (!lpRead(v3Signer, 0, v3Signer.size(), v3SignedData, p)) {
        r.fail("the v3 signer does not parse"); return false;
    }
    if (v3Signer.size() - p < 8) {
        r.fail("the v3 signer is truncated at minSDK/maxSDK"); return false;
    }
    const uint32_t v3MinSdk = rd32(v3Signer, p), v3MaxSdk = rd32(v3Signer, p + 4);
    p += 8;
    if (!lpRead(v3Signer, p, v3Signer.size(), v3Signatures, p) ||
        !lpRead(v3Signer, p, v3Signer.size(), v3PublicKey, p)) {
        r.fail("the v3 signer does not parse"); return false;
    }
    if (p != v3Signer.size()) {
        r.fail("the v3 signer has trailing bytes");
        return false;
    }
    // signedData: lp(digests) lp(certificates) u32 minSDK u32 maxSDK lp(attributes)
    size_t sp = 0;
    if (!lpRead(v3SignedData, 0, v3SignedData.size(), v3Digests, sp) ||
        !lpRead(v3SignedData, sp, v3SignedData.size(), v3Certificates, sp)) {
        r.fail("the v3 signed-data does not parse"); return false;
    }
    if (v3SignedData.size() - sp < 8) {
        r.fail("the v3 signed-data is truncated at minSDK/maxSDK"); return false;
    }
    const uint32_t v3MinSdkInner = rd32(v3SignedData, sp), v3MaxSdkInner = rd32(v3SignedData, sp + 4);
    sp += 8;
    if (!lpRead(v3SignedData, sp, v3SignedData.size(), v3Attributes, sp)) {
        r.fail("the v3 signed-data does not parse"); return false;
    }
    if (sp != v3SignedData.size()) {
        r.fail("the v3 signed-data has trailing bytes");
        return false;
    }
    if (v3MinSdk != v3MinSdkInner || v3MaxSdk != v3MaxSdkInner) {
        r.fail("the v3 signer's minSDK/maxSDK do not match the ones in its signed-data");
        return false;
    }
    if (v3MinSdk < 1 || v3MinSdk > v3MaxSdk) {
        r.fail("the v3 minSDK/maxSDK range is invalid");
        return false;
    }
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> v3DigestPairs, v3SigPairs, v3DigestRaw, v3SigRaw;
    if (!readPairs32(v3Digests, v3DigestRaw) || !readPairs32(v3Signatures, v3SigRaw) ||
        v3DigestRaw.empty() || v3SigRaw.empty()) {
        r.fail("the v3 digests or signatures do not parse"); return false;
    }
    if (!unwrap(v3DigestRaw, v3DigestPairs) || !unwrap(v3SigRaw, v3SigPairs)) {
        r.fail("the v3 digests or signatures are not length-prefixed properly"); return false;
    }
    std::vector<std::vector<uint8_t>> v3Certs;
    {
        size_t cq = 0;
        while (cq < v3Certificates.size()) {
            std::vector<uint8_t> c;
            if (!lpRead(v3Certificates, cq, v3Certificates.size(), c, cq)) {
                r.fail("the v3 certificate list is malformed");
                return false;
            }
            if (c.empty()) { r.fail("the v3 certificate list contains an empty certificate"); return false; }
            v3Certs.push_back(std::move(c));
        }
    }
    if (v3Certs.empty()) { r.fail("the v3 signer carries no certificate"); return false; }
    v3Cert = v3Certs.front();
    r.pass("v3 block parses: signed-data " + std::to_string(v3SignedData.size()) + " B, minSDK " +
           std::to_string(v3MinSdk) + ", maxSDK " + std::to_string(v3MaxSdk) + ", public key " +
           std::to_string(v3PublicKey.size()) + " B, " + std::to_string(v3Certs.size()) + " certificate(s)");

    if (v3PublicKey == certSubjectPublicKeyInfo(v3Cert))
        r.pass("the v3 public key is the certificate's SubjectPublicKeyInfo");
    else r.fail("the v3 public key does not match the certificate it carries");

    const PublicKeyInfo v3Pub = publicKeyInfo(v3PublicKey, "the v3 public key");
    const uint32_t v3Alg = v3Pub.ec ? APKv2::kAlgEcdsaSha256
                                    : APKv2::kAlgRsaPkcs1Sha256;
    bool v3DigestOk = false;
    for (const auto& pr : v3DigestPairs) if (pr.first == v3Alg) v3DigestOk = (pr.second == want);
    if (v3DigestOk) r.pass("the v3 content digest recomputed over entries + central directory + EOCD matches");
    else r.fail("the v3 content digest does not match the APK as it stands on disk");

    SHA256 v3sdHash; v3sdHash.upd(v3SignedData.data(), v3SignedData.size());
    bool v3SigOk = false;
    for (const auto& pr : v3SigPairs)
        if (pr.first == v3Alg) v3SigOk = verifyHash(v3Pub, v3sdHash.fin(), pr.second);
    if (v3SigOk) r.pass(std::string("the v3 signature over signed-data verified (") +
                        signAlgName(v3Pub.ec) + ")");
    else r.fail("the v3 signature over signed-data did not verify");
    } // v3Blob

    *r.log << "[4] cross-scheme checks\n";
    {
        const std::vector<uint8_t>* certs[3] = {
            v1Present ? &v1Cert : nullptr, v2Blob ? &v2Cert : nullptr,
            v3Blob ? &v3Cert : nullptr};
        const char* names[3] = {"v1", "v2", "v3"};
        std::string present;
        bool same = true;
        const std::vector<uint8_t>* first = nullptr;
        for (int i = 0; i < 3; ++i) {
            if (!certs[i]) continue;
            present += (present.empty() ? "" : ", ") + std::string(names[i]);
            if (!first) first = certs[i];
            else if (*certs[i] != *first) same = false;
        }
        if (same) r.pass("present schemes (" + present + ") were made with the same certificate");
        else r.fail("present schemes (" + present + ") carry different certificates");
    }
    if (!v1Present) {
        // No v1 fallback exists to downgrade to: deleting the
        // Signing Block leaves an unsigned APK, which the
        // installer refuses, so no X-Android-APK-Signed
        // declaration is needed (or possible).
        r.pass("no v1 fallback: stripping the Signing Block leaves an unsigned APK");
        return r.ok;
    }
    std::string declared;
    for (const JarSection& s : sfSecs)
        if (s.name.empty()) { auto it = s.attrs.find("X-Android-APK-Signed"); if (it != s.attrs.end()) declared = it->second; }
    {
        bool has2 = false, has3 = false;
        size_t d = 0;
        while (d <= declared.size()) {
            size_t e = declared.find(',', d);
            if (e == std::string::npos) e = declared.size();
            std::string t = declared.substr(d, e - d);
            size_t b = t.find_first_not_of(" \t"), f = t.find_last_not_of(" \t");
            if (b != std::string::npos) t = t.substr(b, f - b + 1);
            if (t == "2") has2 = true;
            if (t == "3") has3 = true;
            d = e + 1;
        }
        if (has2 == (v2Blob != nullptr) && has3 == (v3Blob != nullptr))
            r.pass("CERT.SF X-Android-APK-Signed declaration (" +
                   (declared.empty() ? std::string("absent") : declared) +
                   ") matches the Signing Block pairs present");
        else r.fail("CERT.SF X-Android-APK-Signed declaration (" +
                    (declared.empty() ? std::string("absent") : declared) +
                    ") does not match the Signing Block pairs present, so a scheme could be stripped unnoticed");
    }
    return r.ok;
}
} // namespace Verify

// --string NAME=VALUE: an extra string resource for the table. The name has to
// be one the resource system accepts — it becomes a key in resources.arsc, and
// a key with a space or a slash in it is not one AssetManager will ever match.
static bool validResourceName(const std::string& s) {
    if (s.empty()) return false;
    unsigned char c0 = (unsigned char)s[0];
    if (!(std::isalpha(c0) || s[0] == '_')) return false;
    for (char c : s) {
        unsigned char u = (unsigned char)c;
        if (!(std::isalnum(u) || c == '_' || c == '.')) return false;
    }
    return true;
}
void addStringResource(const std::string& arg,
                              std::vector<std::pair<std::string,std::string>>& out,
                              const char* what) {
    size_t eq = arg.find('=');
    if (eq == std::string::npos || eq == 0)
        throw Error(std::string(what) + ": --string expects NAME=VALUE (got \"" + arg + "\")");
    std::string name = arg.substr(0, eq), value = arg.substr(eq + 1);
    if (!validResourceName(name))
        throw Error(std::string(what) + ": --string name is not a valid resource name (got \"" + name + "\"): "
                    "letters, digits, '_' and '.' only, starting with a letter or '_'");
    for (const auto& p : out) if (p.first == name)
        throw Error(std::string(what) + ": duplicate --string resource: " + name);
    out.push_back({name, value});
}
// --package, --abi and --libname end up in names that leave the build: the
// package in the manifest and resources.arsc, the other two inside the
// "lib/<abi>/lib<libname>.so" ZIP entry. They are restricted here so an option
// cannot inject a path separator, "..", a NUL or a name no Android build would
// load - and so the failure is a clear diagnostic rather than a ZIP entry that
// escapes lib/ once extracted.
bool validApkPackageName(const std::string& s) {
    if (s.empty() || s.size() > 127 || s.find('.') == std::string::npos) return false;
    bool atSegmentStart = true;
    for (char c : s) {
        const unsigned char u = (unsigned char)c;
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')) atSegmentStart = false;
        else if ((u >= '0' && u <= '9') || c == '_') { if (atSegmentStart) return false; }
        else if (c == '.') { if (atSegmentStart) return false; atSegmentStart = true; }
        else return false;
    }
    return !atSegmentStart;
}
// v0.23.81-dev (CLI-P2-13, project name vs package name): the project name
// is the directory name and may be Chinese; the Android package is derived
// from it, never equated with it. Map every byte that is not an ASCII letter,
// digit or '_' to '_' (each UTF-8 byte of a Chinese character becomes one),
// drop leading '_'s, prefix a leading digit with 'a' so the segment starts
// with a letter, fall back to "app" when nothing survives, and cap the suffix
// so "com.example." + suffix stays within the 127-byte package limit.
std::string packageSuffixFromProjectName(const std::string& n){
    std::string s;
    for(char c:n){
        const unsigned char u=(unsigned char)c;
        if((u>='a'&&u<='z')||(u>='A'&&u<='Z')||(u>='0'&&u<='9')||c=='_')s.push_back(c);
        else s.push_back('_');
    }
    const size_t b=s.find_first_not_of('_');
    if(b==std::string::npos)return "app";
    s=s.substr(b);
    if(s[0]>='0'&&s[0]<='9')s="a"+s;
    if(s.size()>115)s.resize(115);
    return s;
}
static bool validApkAbi(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) {
        const unsigned char u = (unsigned char)c;
        if (!(std::isalnum(u) || c == '_' || c == '-')) return false;
    }
    return true;
}
static bool validApkLibname(const std::string& s) {
    if (s.empty() || s.size() > 255 || s == "." || s == "..") return false;
    for (char c : s) {
        const unsigned char u = (unsigned char)c;
        if (!(std::isalnum(u) || c == '_' || c == '.' || c == '-')) return false;
    }
    return true;
}
bool validateApkInputs(const std::string& pkg, const std::string& abi,
                              const std::string& libname, std::string& err) {
    if (!validApkPackageName(pkg)) {
        err = "--package \"" + pkg + "\" is not a valid Android package name: dot-separated "
              "segments of ASCII letters, digits and '_', each starting with a letter, "
              "at most 127 bytes";
        return false;
    }
    if (!validApkAbi(abi)) {
        err = "--abi \"" + abi + "\" is not a valid ABI name: letters, digits, '_' and '-' "
              "only, 1 to 64 bytes";
        return false;
    }
    if (!validApkLibname(libname)) {
        err = "--libname \"" + libname + "\" is not a valid library name: letters, digits, "
              "'_', '.' and '-' only, 1 to 255 bytes, and not \".\" or \"..\"";
        return false;
    }
    if (("lib/" + abi + "/lib" + libname + ".so").size() > 65535) {
        err = "the library entry name would exceed the ZIP limit of 65535 bytes";
        return false;
    }
    return true;
}
// A project-supplied launcher icon: read the file and validate it as a PNG.
// The path is relative to the project directory (the working directory of
// `aster build`, like `keystore`/`cert`/sources). A missing file or a file
// that is not a valid PNG is a hard error — silently falling back to the
// built-in icon would ship the wrong icon without anyone noticing.
std::vector<uint8_t> loadIconBytes(const std::string& path, const std::string& what) {
    const std::string text = readFile(path);   // throws "cannot open input: <path>"
    std::vector<uint8_t> bytes(text.begin(), text.end());
    const auto size = PNG::validate(bytes, what + ": " + path);
    std::cout << "Aster: using launcher icon " << path << " (" << size.first << "x" << size.second << ")\n";
    return bytes;
}

// v0.23.82-dev (build transparency + slimming): drop the source-level
// .symtab and its .strtab from a shared object already on disk. The loader
// never reads them (.dynsym is the table it binds), so a packaged library
// ships without them; the result stays a valid ELF for every other reader
// because only non-alloc sections past the last PT_LOAD move, and the
// section header table is re-aligned to 8 after compaction (bionic
// rejects an unaligned shdr table). The shape is
// checked, not assumed: anything that does not look like the compiler's own
// layout (a kept section linking at a removed index, an alloc section past
// the removed bytes, a .symtab that is not SHT_SYMTAB) leaves the bytes
// untouched and reports 0 removed.
// Ehdr/Shdr are the canonical definitions from
// src/backend-aarch64/linker.h (same layout: every member is
// naturally aligned, so the packed backend structs and these
// read the same bytes). stripElfSymtab only reads them to drop
// .symtab/.strtab.
uint64_t stripElfSymtab(std::vector<uint8_t>& elf){
    if(elf.size()<sizeof(Ehdr))return 0;
    Ehdr h{};std::memcpy(&h,elf.data(),sizeof h);
    if(std::memcmp(h.ident,"\x7f""ELF",4)!=0||h.ident[4]!=2||h.ident[5]!=1||h.ident[6]!=1)return 0;
    if(h.shentsize!=sizeof(Shdr)||h.shnum==0||h.shoff==0)return 0;
    const uint64_t shBytes=uint64_t(h.shnum)*sizeof(Shdr);
    if(h.shoff>elf.size()||shBytes>elf.size()-h.shoff)return 0;
    std::vector<Shdr> sections(h.shnum);
    std::memcpy(sections.data(),elf.data()+h.shoff,(size_t)shBytes);
    int symIdx=-1;
    for(size_t i=0;i<sections.size();++i)if(sections[i].type==2){if(symIdx>=0)return 0;symIdx=(int)i;}
    if(symIdx<0)return 0;
    const uint32_t strLink=sections[symIdx].link;
    if(strLink>=sections.size()||sections[strLink].type!=3)return 0;
    const int strIdx=(int)strLink;
    for(size_t i=0;i<sections.size();++i){
        if((int)i==symIdx||(int)i==strIdx)continue;
        if(sections[i].link==(uint32_t)symIdx||sections[i].link==(uint32_t)strIdx)return 0;
        if(sections[i].info==(uint32_t)symIdx||sections[i].info==(uint32_t)strIdx)return 0;
    }
    if((sections[symIdx].flags&0x2u)||(sections[strIdx].flags&0x2u))return 0;
    const uint64_t symOff=sections[symIdx].offset,symSize=sections[symIdx].size;
    const uint64_t strOff=sections[strIdx].offset,strSize=sections[strIdx].size;
    if(symSize==0||strSize==0)return 0;
    if(symOff>elf.size()||symSize>elf.size()-symOff||strOff>elf.size()||strSize>elf.size()-strOff)return 0;
    std::vector<std::pair<uint64_t,uint64_t>> removed={{symOff,symOff+symSize},{strOff,strOff+strSize}};
    std::sort(removed.begin(),removed.end());
    if(removed[0].second>removed[1].first)return 0;
    auto removedBefore=[&](uint64_t off)->uint64_t{
        uint64_t n=0;
        if(off>removed[0].first)n+=std::min(removed[0].second-removed[0].first,off-removed[0].first);
        if(off>removed[1].first)n+=std::min(removed[1].second-removed[1].first,off-removed[1].first);
        return n;
    };
    for(size_t i=0;i<sections.size();++i){
        if((int)i==symIdx||(int)i==strIdx)continue;
        const auto& sh=sections[i];
        if((sh.flags&0x2u)&&removedBefore(sh.offset)>0)return 0;
        if(sh.type!=8&&sh.size>0){
            const uint64_t end=sh.offset+sh.size;
            if(end>elf.size())return 0;
            for(const auto& iv:removed)if(sh.offset<iv.second&&end>iv.first)return 0;
        }
    }
    std::vector<uint8_t> out;
    out.reserve(elf.size()-symSize-strSize);
    uint64_t pos=0;
    for(const auto& iv:removed){out.insert(out.end(),elf.begin()+pos,elf.begin()+iv.first);pos=iv.second;}
    out.insert(out.end(),elf.begin()+pos,elf.end());
    const uint64_t removedTotal=symSize+strSize;
    std::vector<Shdr> kept;
    for(size_t i=0;i<sections.size();++i){
        if((int)i==symIdx||(int)i==strIdx)continue;
        Shdr sh=sections[i];
        sh.offset-=removedBefore(sections[i].offset);
        auto shiftIndex=[&](uint32_t v)->uint32_t{
            uint32_t n=v;
            if((int)v>symIdx)n--;
            if((int)v>strIdx)n--;
            return n;
        };
        if(sh.link!=0)sh.link=shiftIndex(sh.link);
        if((sh.type==4||sh.type==9)&&sh.info!=0)sh.info=shiftIndex(sh.info);
        kept.push_back(sh);
    }
    Ehdr nh=h;
    nh.shoff=h.shoff-removedBefore(h.shoff);
    nh.shnum=(uint16_t)kept.size();
    if(h.shstrndx>=(uint32_t)symIdx&&h.shstrndx!=(uint32_t)symIdx)nh.shstrndx=h.shstrndx-1;
    if(h.shstrndx>=(uint32_t)strIdx&&h.shstrndx!=(uint32_t)strIdx)nh.shstrndx--;
    const uint64_t keptShBytes=uint64_t(kept.size())*sizeof(Shdr);
    if(nh.shoff+keptShBytes>out.size())return 0;
    // Compaction shifts the section header table by the removed byte
    // count, which is not a multiple of 8 in general. The linker wrote
    // e_shoff 8-aligned and bionic's loader rejects an unaligned shdr
    // table outright ("invalid shdr offset/size", seen on SDK 36), so
    // re-align: insert zero padding just before the table and shift
    // any kept section content that sits after it. A kept section
    // overlapping the table is not a layout this function understands;
    // leave the bytes untouched then.
    const uint64_t shPad=(8-(nh.shoff%8))%8;
    if(shPad>0){
        for(const auto& sh:kept){
            if(sh.type==8||sh.size==0)continue;
            if(sh.offset<nh.shoff+keptShBytes&&sh.offset+sh.size>nh.shoff)return 0;
        }
        out.insert(out.begin()+(std::ptrdiff_t)nh.shoff,(size_t)shPad,0);
        for(auto& sh:kept)if(sh.offset>=nh.shoff+keptShBytes)sh.offset+=shPad;
        nh.shoff+=shPad;
    }
    std::memcpy(out.data(),&nh,sizeof nh);
    std::memcpy(out.data()+nh.shoff,kept.data(),kept.size()*sizeof(Shdr));
    elf.swap(out);
    return removedTotal-shPad;
}

// ---------------------------------------------------------------- buildApk : assemble + sign the whole APK
// Which signature schemes a package carries (slim 2026-12-15).
// Platform facts the selection derives from: v1 (JAR) is the only
// scheme releases below API 24 verify; v2 is verified from API 24;
// v3 is verified from API 28 and is the only scheme carrying key
// rotation. A device verifies the newest scheme it knows and
// ignores the rest, so the minimal installable set for a declared
// [minSdk, ...) range could be minimal, but the user decision
// 2026-12-15 restored the full v1+v2+v3 triple sign as the
// default (matching Tiecode output); the minimal set is only
// reachable via an explicit --sign-schemes subset. An explicit
// subset must still cover
// every release in range: v1 below 24, v2 on 24..27 (v3-only does
// not install there), v2 or v3 from 28. One more platform rule:
// a package targeting API 30+ (Android 11) must carry v2 or v3 --
// v1-only packages are refused there however old minSdk is.
struct SignSchemes { bool v1 = false, v2 = false, v3 = false; };
static SignSchemes resolveSignSchemes(int minSdk, int targetSdk,
                                      const std::string& requested) {
    SignSchemes sc;
    if (requested.empty()) {
        sc.v1 = sc.v2 = sc.v3 = true;
        return sc;
    }
    size_t p = 0;
    while (p <= requested.size()) {
        size_t e = requested.find(',', p);
        if (e == std::string::npos) e = requested.size();
        const std::string tok = requested.substr(p, e - p);
        bool* slot = tok == "1" ? &sc.v1 : tok == "2" ? &sc.v2 : tok == "3" ? &sc.v3 : nullptr;
        if (!slot)
            throw Error("build-apk: --sign-schemes expects a comma list of 1, 2, 3 (got \"" +
                        requested + "\")");
        if (*slot)
            throw Error("build-apk: --sign-schemes lists scheme " + tok + " twice");
        *slot = true;
        if (e == requested.size()) break;
        p = e + 1;
    }
    if (minSdk < 24 && !sc.v1)
        throw Error("build-apk: --sign-schemes " + requested + " cannot install below API 24 "
                    "(minSdk " + std::to_string(minSdk) + "): releases below 24 verify v1 only, "
                    "so scheme 1 is required");
    if (minSdk >= 24 && minSdk < 28 && !sc.v2)
        throw Error("build-apk: --sign-schemes " + requested + " cannot install on API 24..27 "
                    "(minSdk " + std::to_string(minSdk) + "): those releases verify v2 and "
                    "ignore v3, so scheme 2 is required");
    if (minSdk >= 28 && !sc.v2 && !sc.v3)
        throw Error("build-apk: --sign-schemes " + requested + " cannot install on API 28+ "
                    "(minSdk " + std::to_string(minSdk) + "): scheme 2 or 3 is required");
    if (targetSdk >= 30 && !sc.v2 && !sc.v3)
        throw Error("build-apk: --sign-schemes " + requested + " is v1-only but targetSdk " +
                    std::to_string(targetSdk) + " targets API 30+ (Android 11), which "
                    "refuses v1-only packages: scheme 2 or 3 is required");
    return sc;
}
static std::string signSchemeList(const SignSchemes& sc) {
    std::string o;
    if (sc.v1) o += "v1";
    if (sc.v2) o += (o.empty() ? "v2" : "+v2");
    if (sc.v3) o += (o.empty() ? "v3" : "+v3");
    return o;
}

// Incremental ZIP update (2026-12-16): write the assembled
// APK over whatever already sits at the output path, but
// only the byte ranges that actually changed. A one-line
// edit rebuilds to the same output path in the edit loop;
// the unchanged prefix entries, central directory records
// for unchanged entries and most of the signing block are
// already on disk byte for byte, so rewriting the whole
// file is wasted I/O (and, on a large APK, the dominant
// write cost). The result is byte-identical to a whole-file
// write: ranges are computed by diffing against the current
// file contents, gaps of at most 4 KiB are coalesced into
// the neighbouring range (one pwrite beats two), and a size
// change ends in ftruncate. A missing output is the
// degenerate one-range case. Errors fail closed exactly
// like the old whole-file write (a full disk or /dev/full
// still returns false, never a truncated success); a crash
// mid-update can leave a torn file, as the old
// truncate-and-write could -- the next build diffs against
// whatever is there and repairs it.
static bool writeApkIncremental(const std::string& out,
                                const std::vector<uint8_t>& apk,
                                size_t& rangesOut, size_t& bytesOut) {
    rangesOut = 0;
    bytesOut = 0;
    const int fd = ::open(out.c_str(), O_RDWR | O_CREAT, 0666);
    if (fd < 0) return false;
    struct stat st;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        // Not a regular file (e.g. /dev/full): fall back to a
        // plain sequential write so the error surfaces the
        // same way it did before incremental writes.
        size_t done = 0;
        while (done < apk.size()) {
            const ssize_t w = ::write(fd, apk.data() + done,
                                      apk.size() - done);
            if (w <= 0) { ::close(fd); return false; }
            done += (size_t)w;
        }
        rangesOut = apk.empty() ? 0 : 1;
        bytesOut = apk.size();
        return ::close(fd) == 0;
    }
    const size_t oldSize = (size_t)st.st_size;
    const size_t overlap = std::min(oldSize, apk.size());
    std::vector<uint8_t> old(overlap);
    size_t readDone = 0;
    while (readDone < overlap) {
        const ssize_t r = ::pread(fd, old.data() + readDone,
                                  overlap - readDone, (off_t)readDone);
        if (r <= 0) { ::close(fd); return false; }
        readDone += (size_t)r;
    }
    // Diff ranges over the overlap, coalescing small gaps;
    // a grown tail is one final range.
    std::vector<std::pair<size_t, size_t>> ranges;
    size_t i = 0;
    while (i < overlap) {
        if (old[i] == apk[i]) { ++i; continue; }
        const size_t begin = i;
        size_t end = i + 1;
        size_t gap = 0;
        for (size_t j = i + 1; j < overlap; ++j) {
            if (old[j] != apk[j]) { end = j + 1; gap = 0; }
            else if (++gap > 4096) break;
        }
        ranges.emplace_back(begin, end);
        i = end;
    }
    if (apk.size() > overlap) {
        if (!ranges.empty() && ranges.back().second == overlap)
            ranges.back().second = apk.size();
        else
            ranges.emplace_back(overlap, apk.size());
    }
    for (const auto& range : ranges) {
        size_t done = range.first;
        while (done < range.second) {
            const ssize_t w = ::pwrite(fd, apk.data() + done,
                                       range.second - done, (off_t)done);
            if (w <= 0) { ::close(fd); return false; }
            done += (size_t)w;
        }
        bytesOut += range.second - range.first;
    }
    rangesOut = ranges.size();
    if (oldSize != apk.size() &&
        ::ftruncate(fd, (off_t)apk.size()) != 0) {
        ::close(fd);
        return false;
    }
    return ::close(fd) == 0;
}

int buildApk(const std::string& out, const std::string& pkg, const std::string& libname,
                    const std::string& abi, const std::vector<uint8_t>& so, int minSdk, int targetSdk,
                    const std::string& label, int verCode, const std::string& verName,
                    const std::vector<std::pair<std::string,std::string>>& extraStrings,
                    const SigningKey& key, bool selfVerify, bool labelAsReference,
                    bool debuggable, uint64_t pageSize,
                    const std::vector<uint8_t>& iconBytes,
                    // v0.23.82-dev: --strip (the default) drops the .so's
                    // source-level .symtab/.strtab before packaging; --verbose
                    // prints one line per phase with its time.
                    bool stripSymtab, bool verbose,
                    const std::vector<std::string>& capabilities,
                    const ApkExtras& extras) {
    // Sign/verify probe (see keyMatchCheck): with self-verify
    // on, the final APK verification proves the key; without
    // it, prove the key here before signing anything.
    if (!selfVerify)
        keySelfCheck(key, "signing key " + key.source);
    // v0.23.77-dev (audit A-14): --abi has to describe the library the APK
    // ships. It used to accept any ABI-shaped name, so building with
    // `--abi x86_64` around an AArch64 shared object produced an APK that no
    // device could install — PackageManager answers INSTALL_FAILED_NO_MATCHING_ABIS
    // because lib/x86_64/ holds an e_machine = AArch64 file — and nothing said so
    // at build time. The ELF header is right here, so say it here.
    {
        if (so.size() < 20 || so[0] != 0x7f || so[1] != 'E' || so[2] != 'L' || so[3] != 'F')
            throw Error("build-apk: the shared object to package is not an ELF file");
        const int cls = so[4];                                   // 1 = ELF32, 2 = ELF64
        const unsigned mach = (unsigned)so[18] | ((unsigned)so[19] << 8);
        struct AbiMachine { const char* abi; int cls; unsigned mach; const char* what; };
        static const AbiMachine known[] = {
            {"arm64-v8a",   2, 183, "AArch64"},
            {"arm64",       2, 183, "AArch64"},
            {"armeabi-v7a", 1,  40, "ARM"},
            {"armeabi",     1,  40, "ARM"},
            {"x86",         1,   3, "x86"},
            {"x86_64",      2,  62, "x86-64"},
            {"riscv64",     2, 243, "RISC-V"},
            {"mips",        1,   8, "MIPS"},
            {"mips64",      2,   8, "MIPS64"},
        };
        const AbiMachine* want = nullptr;
        for (const auto& k : known) if (abi == k.abi) { want = &k; break; }
        if (want == nullptr)
            throw Error("build-apk: unknown --abi '" + abi +
                        "' (known: arm64-v8a, armeabi-v7a, x86, x86_64, riscv64)");
        if (cls != want->cls || mach != want->mach)
            throw Error("build-apk: --abi " + abi + " expects an " + want->what +
                        " shared object, but the input is e_machine=" + std::to_string(mach) +
                        (cls == 2 ? " (ELF64)" : " (ELF32)"));
    }
    // v0.23.82-dev (§6.3 S-04): a prebuilt .so packaged with --page-size must
    // already satisfy that page size — every PT_LOAD needs p_align >= pageSize
    // and p_vaddr == p_offset (mod pageSize), or the .so cannot load on a
    // pageSize-page device. buildApk aligns the .so's ZIP entry to pageSize,
    // but that says nothing about the segments inside the file, and rewriting
    // p_align in place would be a lie: the vaddr/offset congruence was laid
    // out for the old page size, so only a rebuild lays it out right. Refuse
    // here — this is the one place every packaged .so passes through, whether
    // it was prebuilt or compiled from source just above — and tell the user
    // to rebuild the .so with the same --page-size. 32-bit libraries keep 4 KB
    // pages on a 16 KB device, so only ELF64 is checked. The header fields
    // are bounds-checked: a prebuilt .so is untrusted input, and a truncated
    // program-header table must fail closed, not read past the buffer.
    // (so.size() >= 20 here: the block above throws on anything shorter.)
    if (so[4] == 2) {
        auto u16 = [&](size_t o) -> uint64_t { return (uint64_t)so[o] | ((uint64_t)so[o + 1] << 8); };
        auto u32 = [&](size_t o) -> uint64_t { return u16(o) | (u16(o + 2) << 16); };
        auto u64 = [&](size_t o) -> uint64_t { uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= ((uint64_t)so[o + (size_t)i] << (8 * i)); return v; };
        if (so.size() < 64)
            throw Error("build-apk: the shared object to package has a truncated ELF header");
        const uint64_t phoff = u64(32), phentsize = u16(54), phnum = u16(56);
        if (phentsize < 56 || phnum == 0 || phoff > so.size() || phnum > (so.size() - phoff) / phentsize)
            throw Error("build-apk: the shared object to package has no readable program headers");
        bool anyLoad = false;
        for (uint64_t i = 0; i < phnum; ++i) {
            const size_t o = (size_t)(phoff + i * phentsize);
            if (u32(o) != 1) continue;              // PT_LOAD only: the loader maps these
            anyLoad = true;
            const uint64_t pOffset = u64(o + 8), pVaddr = u64(o + 16), pAlign = u64(o + 48);
            auto hex = [](uint64_t v) { std::ostringstream s; s << "0x" << std::hex << v; return s.str(); };
            if (pAlign != 0 && (pAlign & (pAlign - 1)) != 0)
                throw Error("build-apk: the shared object to package has PT_LOAD[" + std::to_string(i) +
                            "] with p_align " + hex(pAlign) + ", which is not a power of two");
            if (pAlign < pageSize)
                throw Error("build-apk: the shared object to package has PT_LOAD[" + std::to_string(i) +
                            "] with p_align " + hex(pAlign) + ", smaller than --page-size " + hex(pageSize) +
                            "; rebuild the .so with --page-size " + std::to_string(pageSize));
            if (pVaddr % pageSize != pOffset % pageSize)
                throw Error("build-apk: the shared object to package has PT_LOAD[" + std::to_string(i) +
                            "] with vaddr " + hex(pVaddr) + " and offset " + hex(pOffset) +
                            ", not congruent mod --page-size " + hex(pageSize) +
                            "; rebuild the .so with --page-size " + std::to_string(pageSize));
        }
        if (!anyLoad)
            throw Error("build-apk: the shared object to package has no PT_LOAD segment");
    }
    // v0.23.82-dev (--strip, the default): the packaged library does not
    // need its source-level .symtab/.strtab — the loader binds through
    // .dynsym — so drop them before the library becomes a ZIP entry. A
    // .so the link already stripped is left alone; --no-strip keeps the
    // table for on-device debugging.
    auto phaseStart=std::chrono::steady_clock::now();
    auto phaseLog=[&](const std::string& what){
        if(verbose)std::cout<<"aster: verbose: build-apk: "<<what<<" in "<<msSince(phaseStart)<<" ms\n"<<std::flush;
        phaseStart=std::chrono::steady_clock::now();
    };
    // ASTER_TIMING=1 package/sign split (2026-12-16): the
    // build-t-apk stage timer reports package+sign as one
    // number; these marks split it into prep / entries
    // (deflate) / v1 sign / v2+v3 sign / self-verify /
    // write, in the same format, totalled from buildApk
    // entry. Diagnostic only, off by default.
    const bool pkgTiming = [] {
        const char* e = std::getenv("ASTER_TIMING");
        return e && std::string(e) == "1";
    }();
    auto pkgStart = std::chrono::steady_clock::now();
    auto pkgLast = pkgStart;
    auto pkgMark = [&](const char* stage) {
        if (!pkgTiming) return;
        const auto now = std::chrono::steady_clock::now();
        const double ms =
            std::chrono::duration<double, std::milli>(now - pkgLast).count();
        const double tot =
            std::chrono::duration<double, std::milli>(now - pkgStart).count();
        std::fprintf(stderr, "aster timing: %-24s %9.1f ms (total %9.1f ms)\n",
                     stage, ms, tot);
        pkgLast = now;
    };
    PkgCache pkgCache;
    pkgCache.dir = extras.entryCacheDir;
    pkgCache.salt = extras.entryCacheSalt;
    // Entry SHA-256 digests, computed once in append() and
    // reused as the cache key and the MANIFEST.MF digest.
    std::map<std::string, std::vector<uint8_t>> entryDigests;
    std::vector<uint8_t> soBytes=so;
    uint64_t strippedBytes=0;
    if(stripSymtab)strippedBytes=stripElfSymtab(soBytes);
    if(stripSymtab&&strippedBytes>0)
        phaseLog("stripped .symtab/.strtab: .so "+std::to_string(so.size())+" -> "+std::to_string(soBytes.size())+" bytes");
    else if(stripSymtab)
        phaseLog("no .symtab/.strtab to strip (.so "+std::to_string(soBytes.size())+" bytes)");
    else
        phaseLog("kept .symtab/.strtab (--no-strip, .so "+std::to_string(soBytes.size())+" bytes)");
    const std::vector<uint8_t>& soPacked=soBytes;
    // The icon is part of the package rather than an option: a launcher entry
    // with no icon falls back to the system default, which is the thing this
    // exists to fix. res/drawable-nodpi keeps the bitmap exact — Android will
    // not pre-scale it for a density, and the launcher asks for the size it
    // wants anyway.
    //
    // The table is built by adding resources and asking it for the ids it gave
    // them, so the id a manifest attribute points at and the id in the table
    // cannot drift apart — there is only one place that assigns them.
    const std::string iconName = "ic_launcher";
    const std::string iconPath = "res/drawable-nodpi/" + iconName + ".png";
    ARSC::Table table;
    ARSC::Entry iconEntry; iconEntry.type="drawable"; iconEntry.name=iconName;
    { ARSC::ConfigValue cv; cv.stringValue=iconPath; cv.hasString=true;
      iconEntry.configs.push_back(cv); }  // a path the AssetManager opens
    table.add(iconEntry);
    ARSC::Entry nameEntry; nameEntry.type="string"; nameEntry.name="app_name";
    { ARSC::ConfigValue cv; cv.stringValue=label; cv.hasString=true;
      nameEntry.configs.push_back(cv); }  // the value itself, nothing to open
    table.add(nameEntry);
    for (const auto& s : extraStrings) {
        // app_name is what android:label points at, and ic_launcher is the
        // built-in drawable. Letting --string reuse either simple name would
        // make the table contain two resources a reader cannot tell apart.
        if (s.first == "app_name" || s.first == iconName)
            throw Error("build-apk: --string " + s.first + " collides with the built-in " +
                        (s.first == "app_name" ? "string/" : "drawable/") + s.first + " resource");
        ARSC::Entry e; e.type="string"; e.name=s.first;
        ARSC::ConfigValue cv; cv.stringValue=s.second; cv.hasString=true;
        e.configs.push_back(cv); table.add(e);
    }
    for (const auto& r : extras.resources) {
        ARSC::Entry e; e.type=r.type; e.name=r.name;
        if (!r.configs.empty()) {
            for (const auto& c : r.configs) {
                ARSC::ConfigValue cv;
                cv.config=c.config; cv.valueType=c.valueType;
                cv.data=c.data; cv.stringValue=c.stringValue;
                cv.hasString=c.hasString; cv.isComplex=c.isComplex;
                cv.parentId=c.parentId; cv.entryFlags=c.entryFlags;
                for (const auto& item : c.mapItems) {
                    ARSC::MapItem mi;
                    mi.key=item.key; mi.valueType=item.valueType;
                    mi.data=item.data; mi.stringValue=item.stringValue;
                    mi.hasString=item.hasString;
                    cv.mapItems.push_back(mi);
                }
                e.configs.push_back(cv);
            }
        } else if (r.isStyle) {
            ARSC::ConfigValue cv;
            cv.isComplex=true; cv.parentId=r.styleParentId;
            for (const auto& item : r.styleItems) {
                ARSC::MapItem mi;
                mi.key=item.first; mi.valueType=0x1c;
                mi.data=item.second;
                cv.mapItems.push_back(mi);
            }
            e.configs.push_back(cv);
        } else {
            ARSC::ConfigValue cv;
            cv.stringValue=r.path; cv.hasString=true;
            e.configs.push_back(cv);
        }
        table.add(e);
        uint32_t id = table.resId(r.type, r.name);
        if (r.expectedId != 0 && id != r.expectedId)
            throw Error("build-apk: resource " + r.type + "/" + r.name +
                        " id drift: manifest references " +
                        std::to_string(r.expectedId) +
                        " but resources.arsc assigns " +
                        std::to_string(id));
    }
    const uint32_t iconResId  = table.resId("drawable", iconName);    // 0x7f010000
    const uint32_t labelResId = table.resId("string",   "app_name");  // 0x7f020000
    // A project-supplied icon replaces the built-in one byte for byte: the
    // resource name, the table entry, the manifest reference and the ZIP
    // path are all unchanged, so only the pixels differ.
    std::vector<uint8_t> icon = extras.omitIcon ? std::vector<uint8_t>{}
        : iconBytes.empty() ? PNG::build(192, 192) : iconBytes;
    std::vector<uint8_t> arsc = ARSC::build(pkg, table);
    // v0.23.82-dev: expand the capability ticks into the manifest
    // declarations, then self-check them (SYSTEM-CAPABILITIES-DESIGN.md §4
    // item 8). A ticked capability whose declaration is missing fails
    // silently on the device — a dropped notification, a TTS service that
    // never becomes ready, an empty scan — so fail the build here, naming
    // the missing declaration, instead of writing a package that looks
    // fine. The check reads the resolved declaration lists, not the
    // manifest bytes: it guards the generation table against drift. It runs
    // on both paths (project build and bare build-apk) because both go
    // through buildApk. The targetSdk thresholds say when the check
    // applies, not when the declarations are generated.
    std::vector<std::string> manifestPermissions, manifestQueryIntents;
    ManifestCaps::resolve(capabilities, manifestPermissions, manifestQueryIntents);
    std::vector<uint8_t> manifest = AXML::nativeActivity(pkg, verCode, verName, minSdk, targetSdk,
                                                       libname, iconResId, labelResId,
                                                       labelAsReference ? std::string() : label,
                                                       debuggable, manifestPermissions, manifestQueryIntents,
                                                       extras.compress);
    // P4: a caller-generated manifest (src/manifest, carrier-aware)
    // replaces the built-in native-only one.
    if (!extras.manifestOverride.empty()) manifest = extras.manifestOverride;
    {
        auto ticked = [&](const std::string& c) {
            for (const auto& q : capabilities) if (q == c) return true;
            return false;
        };
        auto hasPerm = [&](const std::string& p) {
            for (const auto& q : manifestPermissions) if (q == p) return true;
            return false;
        };
        auto hasIntent = [&](const std::string& a) {
            for (const auto& q : manifestQueryIntents) if (q == a) return true;
            return false;
        };
        if (ticked("notify") && targetSdk >= 33 && !hasPerm(ManifestCaps::kNotifyPermission))
            throw Error("build-apk: capability 'notify' needs android.permission.POST_NOTIFICATIONS at targetSdk 33+, but it is not in the manifest");
        if (ticked("tts") && targetSdk >= 30 && !hasIntent(ManifestCaps::kTtsAction))
            throw Error("build-apk: capability 'tts' needs a <queries> intent for android.intent.action.TTS_SERVICE at targetSdk 30+, but it is not in the manifest");
        if (ticked("webview") && !hasPerm(ManifestCaps::kWebviewPermission))
            throw Error("build-apk: capability 'webview' needs android.permission.INTERNET, but it is not in the manifest");
    }
    std::vector<ZIP::Entry> entries; std::vector<uint8_t> apk;
    std::set<std::string> entryNames;
    auto append=[&](const std::string& name, const std::vector<uint8_t>& data, uint64_t alignment){
        // Everything above builds these names from validated options, but this
        // is the last point before they become bytes: reject anything that is
        // not a plain relative path or would make two entries share a name.
        if (name.size() > 65535 || !zipNameSafe(name))
            throw Error("build-apk: refusing to write an unsafe ZIP entry name: " + name);
        if (!entryNames.insert(name).second)
            throw Error("build-apk: refusing to write a duplicate ZIP entry: " + name);
        const auto entryStart = std::chrono::steady_clock::now();
        size_t off=apk.size();
        // The entry digest is computed once here and reused
        // as the incremental-cache key and (for content
        // entries) the MANIFEST.MF SHA-256-Digest, instead of
        // hashing every entry twice per build.
        const std::vector<uint8_t> digest =
            pkgSha256(data.data(), data.size());
        entryDigests[name] = digest;
        // Default compression: deflate every entry except
        // resources.arsc, which the platform mmaps from the APK
        // (a compressed arsc is refused at install). An entry
        // whose deflate stream would not shrink it (already
        // compressed data such as a PNG icon) stays STORED --
        // the standard per-entry choice, not an error fallback:
        // a compression failure or a round-trip mismatch is a
        // named build error and never silently stores.
        const bool deflateEligible =
            extras.compress && name != "resources.arsc" && !data.empty();
        std::vector<uint8_t> stored = data;
        uint16_t method = 0;
        uint32_t crc = 0;
        bool cacheHit = false;
        std::string cachePath;
        if (pkgCache.enabled()) {
            // Payload: method(1) crc32(4 LE) rawSize(8 LE)
            // digest(32) stored bytes. The key covers the
            // digest, the deflate eligibility (the same bytes
            // as resources.arsc stay STORED) and the caller
            // salt, so a hit is the exact stored form a fresh
            // deflate of these bytes would produce.
            const std::string material = "pkg-entry-v1|" + pkgCache.salt +
                "|" + std::string(kVersion) + "|" +
                (deflateEligible ? "deflate" : "stored") + "|" +
                pkgHex(digest);
            cachePath = pkgCache.dir + "/pkg-entry-" +
                pkgHex(pkgSha256(material)) + ".bin";
            std::vector<uint8_t> payload;
            if (pkgCacheLoad(cachePath, payload) && payload.size() >= 45) {
                const uint16_t m = payload[0];
                uint32_t c = 0;
                for (int k = 0; k < 4; ++k)
                    c |= (uint32_t)payload[1 + k] << (8 * k);
                uint64_t rawSize = 0;
                for (int k = 0; k < 8; ++k)
                    rawSize |= (uint64_t)payload[5 + k] << (8 * k);
                const bool digestOk =
                    std::memcmp(payload.data() + 13, digest.data(), 32) == 0;
                std::vector<uint8_t> bytes(payload.begin() + 45,
                                           payload.end());
                if (digestOk && rawSize == data.size() &&
                    ((m == 8 && deflateEligible &&
                      bytes.size() < data.size()) ||
                     (m == 0 && bytes == data))) {
                    stored = std::move(bytes);
                    method = m;
                    crc = c;
                    cacheHit = true;
                    ++pkgCache.entryHits;
                }
            }
            if (!cacheHit) ++pkgCache.entryMisses;
        }
        size_t deflateReuse = 0;
        if (!cacheHit) {
            crc = crc32(data.data(), data.size());
            if (deflateEligible) {
                std::vector<uint8_t> packed = Deflate::compress(
                    data.data(), data.size(), name,
                    pkgCache.enabled() ? &pkgCache : nullptr,
                    &deflateReuse);
                std::vector<uint8_t> round;
                if (!Deflate::inflate(packed.data(), packed.size(), round) ||
                    round != data)
                    throw Error("build-apk: deflate round-trip mismatch for entry " + name +
                                "; refusing to package");
                if (packed.size() < data.size()) {
                    stored = std::move(packed);
                    method = 8;
                }
            }
            if (pkgCache.enabled()) {
                std::vector<uint8_t> payload;
                payload.push_back((uint8_t)method);
                for (int k = 0; k < 4; ++k)
                    payload.push_back((uint8_t)(crc >> (8 * k)));
                for (int k = 0; k < 8; ++k)
                    payload.push_back(
                        (uint8_t)((uint64_t)data.size() >> (8 * k)));
                payload.insert(payload.end(), digest.begin(), digest.end());
                payload.insert(payload.end(), stored.begin(), stored.end());
                pkgCacheStore(pkgCache.dir, cachePath, payload);
            }
        }
        if (pkgTiming) {
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - entryStart).count();
            std::fprintf(stderr,
                         "aster timing: pkg-entry %-24s %9.1f ms %s"
                         " deflate-reuse %zu/%zu\n",
                         name.c_str(), ms,
                         pkgCache.enabled()
                             ? (cacheHit ? "cache-hit" : "cache-miss")
                             : "no-cache",
                         deflateReuse, data.size());
        }
        // v0.23.55-dev: the shared-object entry must be aligned to the page size
        // so Android's 16 KB-page loader can mmap it straight out of the APK. The
        // default 4096 keeps the historical byte-for-byte APK layout unchanged.
        // v0.23.82-dev: AndroidManifest.xml and resources.arsc need 4-byte
        // alignment too. Since API 30 the installer refuses an APK whose
        // resources.arsc is stored uncompressed but not 4-byte aligned
        // (INSTALL_FAILED_INVALID_APK, -124), and the manifest is binary XML
        // read in 4-byte words. The old comment said the resource table was
        // "4-byte aligned by construction" — true of the table's own bytes,
        // but the installer checks the ZIP data offset, which was 1 mod 4.
        // The padding goes INSIDE the local header's extra field (the
        // zipalign/apksigner layout), never before the header. The first
        // version of this fix padded with raw zero bytes ahead of the local
        // header, which left gaps between entries: the first header landed
        // at offset 3 and a 4339-byte gap sat ahead of the .so. zipfile,
        // apksigner and this verifier all walk the central directory, so
        // every check passed — but the system installer scans local headers
        // sequentially from offset 0 (libziparchive/PackageParser), and
        // leading zero bytes make that parse fail. A v2.8 Gallery built that
        // way was refused on a real device ("package parse error") while the
        // MT-re-signed copy of the same file installed fine. Entries stay
        // contiguous; the pad lives in the extra field, mirrored in the
        // central directory record.
        size_t pad = 0;
        // Alignment matters only for STORED entries (mmap); a
        // deflated entry is extracted/inflated, never mapped.
        if (alignment > 1 && method == 0) {
            size_t lh = 30 + name.size();
            pad = (size_t)((alignment - ((off + lh) % alignment)) % alignment);
            if (pad > 65535) throw Error("build-apk: alignment padding for " + name + " exceeds the ZIP extra-field limit");
        }
        std::vector<uint8_t> extra(pad, 0);
        auto lh=ZIP::localHeader(name, crc, stored.size(), data.size(), method, extra);
        apk.insert(apk.end(), lh.begin(), lh.end()); apk.insert(apk.end(), stored.begin(), stored.end());
        ZIP::Entry e; e.name=name; e.data=stored; e.crc=crc; e.offset=off; e.extra=extra; e.method=method; e.rawSize=data.size(); entries.push_back(e);
    };
    pkgMark("pkg-prep");
    if (extras.omitArsc &&
        (!extras.omitIcon || labelAsReference ||
         !extraStrings.empty() || !extras.resources.empty() ||
         extras.manifestOverride.empty()))
        throw Error("build-apk: omitArsc with a referencing input "
                    "(icon/label-as-reference/--string/declared "
                    "resources/built-in manifest); refusing to "
                    "omit a referenced resources.arsc");
    append("AndroidManifest.xml", manifest, 4);
    if (!extras.omitIcon) append(iconPath, icon, 0);
    if (!extras.omitArsc) append("resources.arsc", arsc, 4);
    for (const auto& r : extras.resources) {
        if (!r.path.empty()) append(r.path, r.bytes, 4);
        for (const auto& c : r.configs)
            if (!c.path.empty()) append(c.path, c.bytes, 4);
    }
    for (const auto& extra : extras.extraEntries)
        append(extra.path, extra.bytes, extra.alignment);
    std::string soname = "lib/" + abi + "/lib" + libname + ".so";
    append(soname, soPacked, pageSize);
    // P4: DEX files after the .so, STORED + 4-byte aligned like the
    // manifest/arsc (the runtime mmaps them from the APK).
    std::vector<std::string> dexNames;
    for (size_t i = 0; i < extras.dexFiles.size(); ++i) {
        std::string name = i == 0 ? "classes.dex"
                                  : "classes" + std::to_string(i + 1) + ".dex";
        append(name, extras.dexFiles[i], 4);
        dexNames.push_back(name);
    }
    pkgMark("pkg-entries");
    phaseLog("assembled "+std::to_string(entries.size())+" ZIP entries");
    const SignSchemes schemes = resolveSignSchemes(minSdk, targetSdk, extras.signSchemes);
    if (key.ec && schemes.v1 && minSdk < 18)
        throw Error("build-apk: EC P-256 v1 (JAR) signatures need minSdk >= 18 "
                    "(Android 4.3); use an RSA key (--key-bits 2048) for older devices");
    if (schemes.v1) {
    // Volume3: no Created-By attribute (optional in the JAR
    // manifest specification); it cost ~29 bytes in each of
    // MANIFEST.MF and CERT.SF and identifies nothing the
    // certificate does not.
    std::string mf = "Manifest-Version: 1.0\r\n\r\n";
    auto addMF=[&](const std::string& n, const std::vector<uint8_t>& d){
        // Reuse the digest append() computed (it is also the
        // incremental-cache key); only an entry that never
        // went through append() is hashed here.
        const auto it = entryDigests.find(n);
        const std::vector<uint8_t> h = it != entryDigests.end()
            ? it->second : pkgSha256(d.data(), d.size());
        mf += "Name: "+n+"\r\nSHA-256-Digest: "+b64(h)+"\r\n\r\n";
    };
    addMF("AndroidManifest.xml", manifest);
    if (!extras.omitIcon) addMF(iconPath, icon);
    if (!extras.omitArsc) addMF("resources.arsc", arsc);
    addMF(soname, soPacked);
    for (const auto& r : extras.resources) {
        if (!r.path.empty()) addMF(r.path, r.bytes);
        for (const auto& c : r.configs)
            if (!c.path.empty()) addMF(c.path, c.bytes);
    }
    for (const auto& extra : extras.extraEntries)
        addMF(extra.path, extra.bytes);
    for (size_t i = 0; i < dexNames.size(); ++i)
        addMF(dexNames[i], extras.dexFiles[i]);
    std::vector<uint8_t> mfBytes(mf.begin(), mf.end());
    std::string sf = "Signature-Version: 1.0\r\n";
    // Anti-stripping: Android rejects an APK whose v1 signature does not
    // declare the newer schemes it was also signed with, because otherwise a
    // v2/v3 block could simply be deleted and the APK downgraded to v1.
    if (schemes.v2 || schemes.v3)
        sf += "X-Android-APK-Signed: " +
              std::string(schemes.v2 && schemes.v3 ? "2,3" : schemes.v2 ? "2" : "3") + "\r\n";
    SHA256 dm; dm.upd(mfBytes.data(), mfBytes.size()); std::vector<uint8_t> dmh=dm.fin();
    sf += "SHA-256-Digest-Manifest: " + b64(dmh) + "\r\n\r\n";
    std::string mfStr=mf;
    for (auto& e : entries) {
        size_t p = mfStr.find("Name: " + e.name + "\r\n"); if (p==std::string::npos) continue;
        size_t end = mfStr.find("\r\n\r\n", p); std::string section = mfStr.substr(p, end - p + 2);
        SHA256 s; s.upd((const uint8_t*)section.data(), section.size()); std::vector<uint8_t> h=s.fin();
        sf += "Name: " + e.name + "\r\nSHA-256-Digest: " + b64(h) + "\r\n\r\n";
    }
    std::vector<uint8_t> sfBytes(sf.begin(), sf.end());
    // issuer + serial identify the signer inside the PKCS#7 blob, so they come
    // from the certificate actually in use instead of being constants.
    const std::vector<uint8_t>& cert = key.certDER;
    const std::vector<uint8_t>& issuer = key.issuerDER;
    const std::vector<uint8_t> serial = key.serial;
    const std::vector<uint8_t> sha256oid={0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01};
    const std::vector<uint8_t> rsaoid={0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x01,0x01};
    const std::vector<uint8_t> ecoid={0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01};
    const std::vector<uint8_t> dataoid={0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x07,0x01};
    const std::vector<uint8_t> signedoid={0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x07,0x02};
    const std::vector<uint8_t> ctoid={0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x09,0x03};
    const std::vector<uint8_t> mdoid={0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x09,0x04};
    auto algId=[&](const std::vector<uint8_t>& oid){ return derSeq(concat(derOID(oid), std::vector<uint8_t>{0x05,0x00})); };
    std::vector<uint8_t> ctAttr=derSeq(concat(derOID(ctoid), derSet(derOID(dataoid))));
    SHA256 sm; sm.upd(sfBytes.data(), sfBytes.size()); std::vector<uint8_t> sfHash=sm.fin();
    std::vector<uint8_t> mdAttr=derSeq(concat(derOID(mdoid), derSet(derOctet(sfHash))));
    std::vector<uint8_t> authContent; authContent.insert(authContent.end(), ctAttr.begin(), ctAttr.end()); authContent.insert(authContent.end(), mdAttr.begin(), mdAttr.end());
    std::vector<uint8_t> authSet=derSet(authContent);
    SHA256 sa; sa.upd(authSet.data(), authSet.size()); std::vector<uint8_t> authHash=sa.fin();
    std::vector<uint8_t> sig=signHashCached(pkgCache, key, authHash);
    std::vector<uint8_t> issuerSerial=derSeq(concat(issuer, derInt(serial)));
    std::vector<uint8_t> A1 = concat(concat(derInt(1), issuerSerial), algId(sha256oid));
    std::vector<uint8_t> B1 = concat(std::vector<uint8_t>{0xA0}, concat(derLen(authContent.size()), authContent));
    std::vector<uint8_t> C1 = concat(algId(key.ec ? ecoid : rsaoid), derOctet(sig));
    std::vector<uint8_t> signerInfo=derSeq(concat(concat(A1, B1), C1));
    std::vector<uint8_t> X1 = concat(derInt(1), derSet(algId(sha256oid)));
    std::vector<uint8_t> Y1 = derSeq(derOID(dataoid));
    std::vector<uint8_t> Z1 = concat(concat(std::vector<uint8_t>{0xA0}, concat(derLen(cert.size()), cert)), derSet(signerInfo));
    std::vector<uint8_t> signedData=derSeq(concat(concat(X1, Y1), Z1));
    std::vector<uint8_t> W1 = concat(concat(derOID(signedoid), std::vector<uint8_t>{0xA0}), concat(derLen(signedData.size()), signedData));
    std::vector<uint8_t> contentInfo=derSeq(W1);
    std::vector<uint8_t> certRsa=contentInfo;
    // The v1 signature files compress like any other entry
    // (through append(), so unchanged MF/SF/CERT bytes hit
    // the incremental entry cache); their digests cover the
    // uncompressed bytes (addMF above).
    // JAR naming: the PKCS#7 file's extension is the signature algorithm
    // (CERT.RSA / CERT.EC), which is how the v1 verifier finds it.
    const std::string sigName = key.ec ? "META-INF/CERT.EC" : "META-INF/CERT.RSA";
    append("META-INF/MANIFEST.MF", mfBytes, 0);
    append("META-INF/CERT.SF", sfBytes, 0);
    append(sigName, certRsa, 0);
    phaseLog("signed v1 (MANIFEST.MF/CERT.SF/" + sigName.substr(9) + ")");
    }
    pkgMark("pkg-sign-v1");
    std::vector<uint8_t> cd;
    for (auto& e : entries) { auto ch=ZIP::centralHeader(e.name, e.crc, e.data.size(), e.rawSize, e.method, e.offset, e.extra); cd.insert(cd.end(), ch.begin(), ch.end()); }
    size_t cdSize=cd.size();

    // The APK Signing Block sits between the last local entry and the Central
    // Directory, so the EOCD has to be built twice: once with its "offset of
    // start of central directory" field pointing at the Signing Block (that is
    // the record the v2 digest is computed over) and once with the offset the
    // Central Directory really lands at (that is what goes in the file).
    auto makeEocd=[&](uint32_t cdOffsetField){
        std::vector<uint8_t> e;
        auto u16e=[&](uint16_t v){ e.push_back(v&0xFF); e.push_back((v>>8)&0xFF); };
        auto u32e=[&](uint32_t v){ e.push_back(v&0xFF); e.push_back((v>>8)&0xFF); e.push_back((v>>16)&0xFF); e.push_back((v>>24)&0xFF); };
        u32e(0x06054b50); u16e(0); u16e(0);
        u16e((uint16_t)entries.size()); u16e((uint16_t)entries.size());
        u32e((uint32_t)cdSize); u32e(cdOffsetField); u16e(0);
        return e;
    };
    size_t sbStart = apk.size();
    std::vector<uint8_t> sb;
    if (schemes.v2 || schemes.v3) {
        std::vector<uint8_t> eocdForDigest = makeEocd((uint32_t)sbStart);
        std::vector<uint8_t> contentDigest = APKv2::contentDigest({
            {apk.data(), apk.size()}, {cd.data(), cd.size()}, {eocdForDigest.data(), eocdForDigest.size()}});
        sb = APKv2::signingBlock(contentDigest, key, (uint32_t)minSdk, schemes.v2, schemes.v3, pkgCache);
        apk.insert(apk.end(), sb.begin(), sb.end());
        phaseLog("signed " + signSchemeList({false, schemes.v2, schemes.v3}) +
                 " (APK Signing Block)");
    }
    pkgMark("pkg-sign-v23");
    std::vector<uint8_t> eocd = makeEocd((uint32_t)(sbStart + sb.size()));
    apk.insert(apk.end(), cd.begin(), cd.end());
    apk.insert(apk.end(), eocd.begin(), eocd.end());
    // Signing bugs are invisible until a device refuses to install, which is
    // the worst possible time to find out. Verify what is about to be written
    // and refuse to write it if the check fails: an APK we cannot verify is
    // never better than no APK. --no-verify is the escape hatch for the case
    // where the verifier itself is what is wrong.
    if (selfVerify) {
        std::ostringstream log;
        if (!Verify::verify(apk, log)) {
            std::cerr << "aster: build-apk: the APK failed its own signature check; nothing was written\n"
                      << log.str();
            return 1;
        }
        phaseLog("self-verified " + signSchemeList(schemes) + " signatures");
    } else {
        phaseLog("skipped self-verification (--no-verify)");
    }
    pkgMark("pkg-verify");
    // Incremental ZIP update: diff against the file already
    // at the output path and write only changed ranges
    // (byte-identical result; see writeApkIncremental).
    // v0.23.80-dev (P1-13): a full disk, or /dev/full as the
    // output, must still fail instead of exiting 0 with a
    // truncated or empty APK -- writeApkIncremental checks
    // every write and the close.
    size_t zipRanges = 0, zipBytes = 0;
    if (!writeApkIncremental(out, apk, zipRanges, zipBytes)) {
        std::cerr << "aster: build-apk: failed writing " << out << "\n";
        return 1;
    }
    pkgMark("pkg-write");
    if (pkgCache.enabled())
        std::cerr << "aster build-apk: incremental package entries "
                  << pkgCache.entryHits << " hit / "
                  << pkgCache.entryMisses << " miss, signatures "
                  << pkgCache.sigHits << " hit / "
                  << pkgCache.sigMisses << " miss, zip write "
                  << zipRanges << " ranges " << zipBytes << " bytes\n";
    phaseLog("wrote "+out+" ("+std::to_string(apk.size())+" bytes, zip write "+
             std::to_string(zipRanges)+" ranges "+
             std::to_string(zipBytes)+" bytes)");
    return 0;
}
std::string sha256Hex(const uint8_t* p,size_t n){
    static const char* hex="0123456789abcdef";
    SHA256 md; md.upd(p,n); std::vector<uint8_t> d=md.fin();
    std::string s; s.reserve(d.size()*2);
    for(uint8_t b:d){s.push_back(hex[b>>4]);s.push_back(hex[b&15]);}
    return s;
}
std::string sha256Hex(const std::string& s){return sha256Hex((const uint8_t*)s.data(),s.size());}
std::string sha256Hex(const std::vector<uint8_t>& v){return sha256Hex(v.data(),v.size());}
std::string trimWs(const std::string& s){
    size_t a=0,b=s.size();
    while(a<b&&(s[a]==' '||s[a]=='\t'||s[a]=='\r'))++a;
    while(b>a&&(s[b-1]==' '||s[b-1]=='\t'||s[b-1]=='\r'))--b;
    return s.substr(a,b-a);
}
// v0.23.80-dev (P1-10): a project name becomes a file name (`build/<name>`,
// `build/<name>.apk`, `lib<name>.so`), so it must be one plain component.
// A name carrying `/`, `..` or an absolute path would let an aster.proj
// write outside the project directory. The cwd fallback is sanitised
// instead of rejected — a directory may legitimately contain spaces.
std::string sanitizeFileName(const std::string& n){
    std::string s=n;
    for(char& c:s){if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'))c='_';}
    if(s.empty()||s=="."||s=="..")s="app";
    return s;
}
static bool validProjectName(const std::string& n){
    return !n.empty()&&n!="."&&n!=".."&&sanitizeFileName(n)==n;
}
// v0.23.81-dev (CLI-P2-3 / D-06): lexical normalisation of a project source
// path, so `src/util.ast`, `./src/util.ast` and `src/../src/util.ast` name
// the same source. Purely lexical — it never touches the filesystem, so it
// works whether or not the file exists. `.` segments and empty segments are
// dropped, a `..` pops the previous normal segment, and a leading `..` (or a
// leading `/` for an absolute path) is kept.
std::string normalizeProjPath(const std::string& p){
    const bool absolute=!p.empty()&&p[0]=='/';
    std::vector<std::string> parts;
    std::string cur;
    for(size_t i=0;i<=p.size();++i){
        if(i==p.size()||p[i]=='/'){
            if(cur.empty()||cur=="."){ /* dropped */ }
            else if(cur==".."){
                if(!parts.empty()&&parts.back()!="..")parts.pop_back();
                else if(!absolute)parts.push_back(cur);
            } else parts.push_back(cur);
            cur.clear();
        } else cur.push_back(p[i]);
    }
    std::string out;
    if(absolute)out="/";
    for(size_t i=0;i<parts.size();++i){
        if(i)out.push_back('/');
        out+=parts[i];
    }
    if(out.empty())return absolute?"/":".";
    return out;
}
// mkdir -p, returning false when the directory still is not there.
bool makeDirs(const std::string& path){
    if(dirExists(path))return true;
    std::string cur;
    for(size_t i=0;i<path.size();++i){
        cur.push_back(path[i]);
        if(path[i]=='/'&&cur.size()>1&&!dirExists(cur))::mkdir(cur.c_str(),0777);
    }
    if(!cur.empty()&&!dirExists(cur))::mkdir(cur.c_str(),0777);
    return dirExists(path);
}
// v0.23.77-dev: is a program on PATH? `aster doctor` asks this about the
// optional tools (cc, python3, openssl, readelf, objdump, llvm-dwarfdump) and
// about qemu-aarch64 when the host cannot run AArch64 itself.
bool haveProgram(const std::string& name){
    const char* path=std::getenv("PATH");
    if(!path)return false;
    const std::string p=path;
    size_t start=0;
    for(;;){
        const size_t end=p.find(':',start);
        const std::string dir=(end==std::string::npos)?p.substr(start):p.substr(start,end-start);
        if(!dir.empty()){
            const std::string full=dir+"/"+name;
            struct stat st{};
            if(::stat(full.c_str(),&st)==0&&S_ISREG(st.st_mode)&&(st.st_mode&0111))return true;
        }
        if(end==std::string::npos)break;
        start=end+1;
    }
    return false;
}
// v0.23.77-dev: aster.proj is line-oriented. `kind`, `package`, `name`, `abi`,
// v0.23.77-dev: aster.proj is line-oriented. `kind`, `package`, `name`, `abi`,
// `label`, `icon`, `version-code`, `version-name`, `min-sdk`, `target-sdk`,
// `page-size` and `capability` are settings; `test <path>` lines are test metadata and every
// other non-comment line is a source path, in link order. The language
// section may appear before either kind of path. A `[package]` section holds
// `name = "version"` lines; it is parsed here, while readProjectLanguage
// (cn_lexer.cpp) only reads `[language]` and skips every other section.
ProjectSpec parseProjectFile(const std::string& path){
    const std::string txt=readFile(path);
    ProjectSpec spec; std::string cur; bool inLanguage=false, inPackage=false;
    auto handle=[&](const std::string& raw){
        const std::string l=trimWs(raw);
        if(l.empty()||l[0]=='#')return;
        if(l.front()=='['&&l.back()==']'){
            const std::string section=trimWs(l.substr(1,l.size()-2));
            inLanguage=section=="language";
            inPackage=section=="package";
            return;
        }
        // [package] entries are `name = "version"`; a line without '=' ends
        // the section and falls through to the ordinary handling below.
        if(inPackage){
            const size_t eq=l.find('=');
            if(eq!=std::string::npos){
                const std::string pk=trimWs(l.substr(0,eq));
                std::string pv=trimWs(l.substr(eq+1));
                if(pv.size()>=2&&pv.front()=='"'&&pv.back()=='"')pv=pv.substr(1,pv.size()-2);
                if(pk.empty()||pv.empty())throw Error(path+": [package] entry needs `name = \"version\"` (got \""+l+"\")");
                for(const auto& p:spec.packages)if(p.first==pk)throw Error(path+": duplicate [package] entry for '"+pk+"'");
                spec.packages.emplace_back(pk,pv);
                return;
            }
            inPackage=false;
        }
        const size_t sp=l.find_first_of(" \t");
        const std::string k=sp==std::string::npos?l:l.substr(0,sp);
        const std::string v=sp==std::string::npos?std::string():trimWs(l.substr(sp+1));
        // Test entries are project metadata even when the language section
        // appears before them.  Keep reading language keys after a test line;
        // the first plain source path still closes the section as before.
        if(inLanguage && k=="test"){
            // Same normalise-and-dedupe as the main `test` branch below:
            // a `test` line after a trailing `[language]` section reaches
            // this branch, and a raw push here lets the same test run once
            // per spelling (identical and `./`-spelled duplicates alike).
            const std::string n=normalizeProjPath(v);
            bool seen=false;
            for(const auto& t:spec.tests)if(t==n){seen=true;break;}
            if(!seen)spec.tests.push_back(n);
            return;
        }
        // B-P1: a per-file language line (`"path/to/file.ast" = "en"`)
        // inside [language] is configuration, not a source: it carries
        // '=', which a source path never does. It must be skipped before
        // the source-path branch below, whose '/' test would otherwise
        // swallow it as a source path.
        if(inLanguage && l.find('=')!=std::string::npos)return;
        if(inLanguage && (l.find('/')!=std::string::npos ||
                          (l.size()>=4 && l.substr(l.size()-4)==".ast"))) {
            inLanguage=false;
            // Same normalise-and-dedupe as the main source branch below:
            // a source line after a trailing `[language]` section reaches
            // this branch, and a raw push here would compile and link the
            // same TU twice.
            const std::string n=normalizeProjPath(l);
            bool seen=false;
            for(const auto& s:spec.sources)if(s==n){seen=true;break;}
            if(!seen)spec.sources.push_back(n);
            return;
        }
        if(inLanguage&&(k=="default"||k=="allowed"))return;
        if(inLanguage)inLanguage=false;
        if(k=="kind"){
            if(v!="exe"&&v!="apk")throw Error(path+": kind must be exe or apk (got \""+v+"\")");
            spec.kind=v;
        } else if(k=="package") spec.package=v;
        else if(k=="sign-mode"){
            if(v!="debug"&&v!="release")throw Error(path+": sign-mode must be debug or release (got \""+v+"\")");
            spec.signMode=v;
        }
        else if(k=="keystore") spec.keystore=v;
        else if(k=="cert") spec.cert=v;
        else if(k=="key-bits"){
            char* end=nullptr; long n=std::strtol(v.c_str(),&end,10);
            if(!end||*end||(n!=256&&n!=2048&&n!=3072&&n!=4096))throw Error(path+": key-bits must be 256 (EC P-256) or 2048, 3072, 4096 (RSA) (got \""+v+"\")");
            spec.keyBits=(int)n;
        }
        else if(k=="test"){
            // v0.23.81-dev (P2-3 / D-06): a hand-edited aster.proj can
            // list the same test under different spellings
            // (`./tests/util_test.ast`, `tests/../tests/util_test.ast`);
            // keep only the first spelling, in order, so a duplicate line
            // can never run the same test twice. Same normalisation as
            // the sources lines below.
            const std::string n=normalizeProjPath(v);
            bool seen=false;
            for(const auto& t:spec.tests)if(t==n){seen=true;break;}
            if(!seen)spec.tests.push_back(n);
        }
        else if(k=="name"){
            if(!validProjectName(v))throw Error(path+": name must be a plain file name (letters, digits, '_', '-', '.') (got \""+v+"\")");
            spec.name=v;
        }
        else if(k=="abi") spec.abi=v;
        else if(k=="label") spec.label=v;
        else if(k=="icon"){
            if(v.empty())throw Error(path+": icon must name a PNG file (got empty)");
            spec.icon=normalizeProjPath(v);
        }
        else if(k=="version-code"){
            // v0.23.82-dev: an apk project has to carry its own version, or
            // `aster build` writes versionCode 1 / versionName "1.0" and a
            // rebuild of an existing app looks like a downgrade to the
            // installer. The range matches build-apk's --version-code
            // (1..2100000000); the default keeps old projects unchanged.
            char* end=nullptr; long n=std::strtol(v.c_str(),&end,10);
            if(!end||*end||n<1||n>2100000000L)throw Error(path+": version-code must be a decimal integer between 1 and 2100000000 (got \""+v+"\")");
            spec.versionCode=(int)n;
        }
        else if(k=="version-name"){
            if(v.empty())throw Error(path+": version-name must not be empty");
            spec.versionName=v;
        }
        else if(k=="min-sdk"||k=="target-sdk"){
            char* end=nullptr; long n=std::strtol(v.c_str(),&end,10);
            if(!end||*end||n<0||n>1000)throw Error(path+": "+k+" must be a small decimal integer (got \""+v+"\")");
            if(k=="min-sdk")spec.minSdk=(int)n; else spec.targetSdk=(int)n;
        } else if(k=="page-size"){
            char* end=nullptr; unsigned long n=std::strtoul(v.c_str(),&end,10);
            if(!end||*end||(n!=4096&&n!=16384))throw Error(path+": page-size must be 4096 or 16384 (got \""+v+"\")");
            spec.pageSize=(uint64_t)n;
        } else if(k=="capability"){
            // v0.23.82-dev: Manifest capability tick (SYSTEM-CAPABILITIES-
            // DESIGN.md §4 item 8). An unknown name fails here, naming the
            // name, so a typo never becomes a silently missing declaration.
            if(!ManifestCaps::isKnown(v))throw Error(path+": unknown capability '"+v+"' (known: "+ManifestCaps::knownList()+")");
            bool seen=false;
            for(const auto& c:spec.capabilities)if(c==v){seen=true;break;}
            if(!seen)spec.capabilities.push_back(v);
        } else {
            // v0.23.81-dev (CLI-P2-3 / D-06): a hand-edited aster.proj can
            // list the same source under different spellings
            // (`./src/util.ast`, `src/../src/util.ast`); keep only the
            // first spelling, in link order, so a duplicate line can never
            // make the build compile and link the same TU twice.
            const std::string n=normalizeProjPath(l);
            bool seen=false;
            for(const auto& s:spec.sources)if(s==n){seen=true;break;}
            if(!seen)spec.sources.push_back(n);
        }
    };
    for(char ch:txt){if(ch=='\n'){handle(cur);cur.clear();}else cur.push_back(ch);}
    handle(cur);
    return spec;
}
// Shared project-cache meta handling: the meta format and its fail-closed
// validation are identical for the mainline cache and the bilingual
// per-source cache (version/flags/src/obj lines, one dep line per input
// with a content hash). Both readers require sawSrc && sawObj: a tampered
// object, a missing src/obj line, or a stale dep recompiles instead of
// being trusted.
bool readProjectCacheMetaForReuse(const std::string& metaPath, const std::string& objPath,
                                         const std::string& flags, const std::string& sp,
                                         const std::string& srcHash, std::string* objHashOut,
                                         // Phase 2: when non-null, the canonical paths of
                                         // project sources whose dep lines the decl table
                                         // covers. For those lines the hash check is skipped
                                         // (the decl decision already cleared them) and the
                                         // src line is only required to be present, not to
                                         // match: a comment edit moves it by design. Every
                                         // other dep line (package/imported/embed) is still
                                         // hash-checked, and version/flags/object always are.
                                         const std::set<std::string>* declSkipDepFiles) {
    const std::string meta = readFile(metaPath);
    // v0.23.81-dev (CLI-P2-1): the cached object itself is hashed, so a
    // planted or damaged .o is never trusted on the meta alone. An
    // unreadable object fails closed (recompile) instead of aborting.
    std::string objHash;
    try { objHash = sha256Hex(readFile(objPath)); } catch (const std::exception&) { objHash.clear(); }
    bool ok = true, sawSrc = false, sawObj = false;
    std::string cur; std::vector<std::string> lines;
    for (char ch : meta) { if (ch == '\n') { lines.push_back(cur); cur.clear(); } else cur.push_back(ch); }
    if (!cur.empty()) lines.push_back(cur);
    for (const auto& ln : lines) {
        const std::string l = trimWs(ln);
        if (l.rfind("version ", 0) == 0) { if (l.substr(8) != kVersion) ok = false; }
        else if (l.rfind("flags ", 0) == 0) { if (trimWs(l.substr(6)) != flags) ok = false; }
        else if (l.rfind("src ", 0) == 0) {
            // v0.23.81-dev (CLI-P2-4/D-07): split at the LAST space, not
            // the first: the hash is a fixed 64-hex suffix, while the
            // path may contain spaces. The writer format is unchanged,
            // so .meta files written by older versions still read.
            // Phase 2: with a decl skip set the src hash is not compared
            // (a comment edit moves it by design); the line must still be
            // present and well-formed, so a corrupt meta cannot pass.
            const std::string rest = l.substr(4);
            const size_t cut = rest.rfind(' ');
            if (cut == std::string::npos) { ok = false; continue; }
            const std::string q = rest.substr(0, cut), h = rest.substr(cut + 1);
            if (h.size() != 64 || q != sp) { ok = false; continue; }
            if (!declSkipDepFiles && h != srcHash) ok = false;
            else sawSrc = true;
        } else if (l.rfind("obj ", 0) == 0) {
            const std::string h = trimWs(l.substr(4));
            if (objHash.empty() || h != objHash) ok = false; else sawObj = true;
        } else if (l.rfind("dep ", 0) == 0) {
            const std::string rest = l.substr(4);
            const size_t cut = rest.find(' ');
            if (cut == std::string::npos) { ok = false; continue; }
            const std::string h = rest.substr(0, cut), q = rest.substr(cut + 1);
            // Phase 2: a dep line for a project source is covered by the
            // decl decision and skips the hash check; anything else
            // (package/imported/embed) is still hash-checked. The set
            // holds both spellings of each source (as listed in
            // aster.proj and canonicalised), because dep paths are
            // recorded as the parser saw them.
            if (declSkipDepFiles && declSkipDepFiles->count(q)) continue;
            if (!fileExists(q) || sha256Hex(readFile(q)) != h) ok = false;
        }
    }
    // Phase 0 (no-change APK fast path): the reuse check already hashed the
    // object, so hand that hash back instead of making the caller re-read
    // the file. It is the hash of the actual bytes on disk, whether or not
    // the meta validated (the caller only uses it on the reuse path).
    if (objHashOut) *objHashOut = objHash;
    return ok && sawSrc && sawObj;
}

std::string projectCacheMetaText(const std::string& flags, const std::string& sp,
                                        const std::string& srcHash, const std::string& objHash,
                                        const std::map<std::string, std::string>& deps) {
    std::string meta = "version " + std::string(kVersion) + "\nflags " + flags + "\nsrc " + sp + " " +
        srcHash + "\nobj " + objHash + "\n";
    for (const auto& kv : deps) meta += "dep " + kv.second + " " + kv.first + "\n";
    return meta;
}

// ---------------------------------------------------------------------------
// Phase 0: no-change APK fast path (incremental-design §7.1, §3.2).
//
// `build` (and `build-apk`) compute a fingerprint of everything the
// link+package+sign steps consume, and compare it with
// `build/.cache/last-apk.json`. On a match — and only when the recorded APK
// is still on disk byte for byte — the link, packaging, signing and
// self-verification are skipped and the previous APK is reused.
//
// Safety: link and signing are deterministic functions of their inputs
// (fixed 1980 ZIP timestamps, deterministic ZIP order, deterministic RSA
// PKCS#1 v1.5 signatures), so identical inputs give an identical APK.
// The fast path is only an accelerator: any doubt (unknown sidecar
// version, corrupt sidecar, missing APK, hash mismatch, an input the
// fingerprint could not capture) fails closed to the normal path, and the
// sidecar is never a correctness dependency. When a new input type is
// added to the fingerprint, bump kApkFastPathVersion below and old
// sidecars are ignored instead of trusted.
static const int kApkFastPathVersion = 2;


static std::string apkFpEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else o += c;
    }
    return o;
}

// The canonical fingerprint text. Every input the link+package+sign steps
// consume appears here, one labelled line each; the fingerprint is the
// sha256 of this text. Values are escaped so no input can blur a line
// boundary (labels and paths come from aster.proj / argv, not all of them
// are newline-free by construction).
std::string apkFastPathCanonicalText(const ApkFastPathInputs& in) {
    std::string t = "apk-fast-path-v1\n";
    t += "compiler=" + std::string(kVersion) + "\n";
    t += "so=" + in.soSha256 + "\n";
    for (const auto& o : in.objects)
        t += "obj " + apkFpEscape(o.first) + " " + o.second + "\n";
    t += "link gc=" + std::string(in.gcSections ? "1" : "0") +
        " strip=" + std::string(in.stripSymtab ? "1" : "0") +
        " page=" + std::to_string(in.pageSize);
    for (const auto& k : in.gcKeep) t += " gc-keep=" + apkFpEscape(k);
    t += "\n";
    t += "key mode=" + apkFpEscape(in.signMode) + " cert=" + in.certSha256 + "\n";
    t += "manifest package=" + apkFpEscape(in.packageName) +
        " libname=" + apkFpEscape(in.libname) +
        " abi=" + apkFpEscape(in.abi) +
        " label=" + apkFpEscape(in.label) +
        " version-code=" + std::to_string(in.versionCode) +
        " version-name=" + apkFpEscape(in.versionName) +
        " min-sdk=" + std::to_string(in.minSdk) +
        " target-sdk=" + std::to_string(in.targetSdk) +
        " debuggable=" + std::string(in.debuggable ? "1" : "0") +
        " label-ref=" + std::string(in.labelAsReference ? "1" : "0") +
        " compress=" + std::string(in.compress ? "1" : "0") +
        " sign-schemes=" + (in.signSchemes.empty() ? std::string("default-1,2,3") : in.signSchemes) + "\n";
    for (const auto& p : in.manifestPermissions)
        t += "manifest uses-permission=" + apkFpEscape(p) + "\n";
    for (const auto& q : in.manifestQueryIntents)
        t += "manifest queries-intent=" + apkFpEscape(q) + "\n";
    for (const auto& kv : in.extraStrings)
        t += "string " + apkFpEscape(kv.first) + "=" + apkFpEscape(kv.second) + "\n";
    t += "icon=" + std::string(in.hasIcon ? in.iconSha256 : "none") + "\n";
    return t;
}

std::string apkFastPathFingerprint(const ApkFastPathInputs& in) {
    return sha256Hex(apkFastPathCanonicalText(in));
}

// Every fingerprint input must be present and well-formed, or the
// fingerprint is not trustworthy and the caller takes the normal path.
bool apkFastPathInputsReady(const ApkFastPathInputs& in) {
    if (in.certSha256.size() != 64) return false;
    if (in.objects.empty() && in.soSha256.empty()) return false;
    for (const auto& o : in.objects) if (o.second.size() != 64) return false;
    if (!in.soSha256.empty() && in.soSha256.size() != 64) return false;
    if (in.hasIcon && in.iconSha256.size() != 64) return false;
    return true;
}

// sha256 of a signing certificate's DER bytes, read straight from the cert
// file (PEM or DER) without loading the private key: loading the key parses
// RSA integers (~150 ms on this VM) and the fast path exists to skip that
// kind of cost. A private key swapped without its certificate cannot sign
// a usable APK anyway (loadSigningKey self-checks that the certificate
// carries this key's public half), so the certificate alone detects a key
// change. Returns false when the file is missing or undecodable — the
// caller then treats the fingerprint as unavailable and takes the normal
// path, which loads (or generates) the key and reports the real error.
bool apkFastPathCertSha256(const std::string& certPath, std::string& out) {
    try {
        if (!fileExists(certPath)) return false;
        const std::vector<uint8_t> der = derFromMaybePem(
            certPath, {"CERTIFICATE", "X509 CERTIFICATE"}, "certificate");
        out = sha256Hex(der);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// --- sidecar: build/.cache/last-apk.json (version 2) ---
// "inputs" names the fingerprint's input classes, so a future input type
// bumps the version and old sidecars are ignored instead of trusted.
std::string apkSidecarJsonEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') o += "\\r";
        else if (c == '\t') o += "\\t";
        else if ((unsigned char)c < 0x20) {
            const char* hex = "0123456789abcdef";
            o += "\\u00";
            o += hex[((unsigned char)c >> 4) & 0xF];
            o += hex[(unsigned char)c & 0xF];
        } else o += c;
    }
    return o;
}

static bool apkSidecarWrite(const std::string& path, const std::string& target,
                            const std::string& fingerprint, const std::string& apkSha256,
                            uint64_t apkSize) {
    try {
        std::string j = "{\n  \"version\": " + std::to_string(kApkFastPathVersion) + ",\n  \"inputs\": [\"objects\", \"so\", \"link\", \"key\", \"manifest\", \"icon\", \"strings\", \"compiler\", \"capabilities\"],\n";
        j += "  \"target\": \"" + apkSidecarJsonEscape(target) + "\",\n";
        j += "  \"fingerprint\": \"" + fingerprint + "\",\n";
        j += "  \"apk_sha256\": \"" + apkSha256 + "\",\n";
        j += "  \"apk_size\": " + std::to_string(apkSize) + "\n}\n";
        writeFileAtomic(path, j, false);  // cache entry, not durable (like .meta)
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

static bool apkSidecarJsonString(const std::string& json, const std::string& key, std::string& out) {
    const std::string pat = "\"" + key + "\"";
    size_t p = json.find(pat);
    if (p == std::string::npos) return false;
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\n' || json[p] == '\r')) ++p;
    if (p >= json.size() || json[p] != '"') return false;
    ++p;
    std::string o;
    for (; p < json.size(); ++p) {
        const char c = json[p];
        if (c == '"') { out = o; return true; }
        if (c == '\\' && p + 1 < json.size()) {
            const char e = json[++p];
            if (e == 'n') o += '\n';
            else if (e == 'r') o += '\r';
            else if (e == 't') o += '\t';
            else if (e == 'u' && p + 4 < json.size()) {
                auto hexVal = [](char h) -> int {
                    if (h >= '0' && h <= '9') return h - '0';
                    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                    return -1;
                };
                int v = 0;
                bool ok = true;
                for (int i = 1; i <= 4; ++i) {
                    const int d = hexVal(json[p + i]);
                    if (d < 0) { ok = false; break; }
                    v = v * 16 + d;
                }
                if (!ok || v > 0xFF) return false;
                o += (char)v;
                p += 4;
            } else o += e;
        } else o += c;
    }
    return false;
}

// Unknown version, missing field or malformed JSON: the sidecar is treated
// as absent (fail-closed), never an error.
static bool apkSidecarRead(const std::string& path, std::string& target, std::string& fingerprint,
                           std::string& apkSha256) {
    try {
        if (!fileExists(path)) return false;
        const std::string json = readFile(path);
        size_t p = json.find("\"version\"");
        if (p == std::string::npos) return false;
        p = json.find(':', p + 9);
        if (p == std::string::npos) return false;
        ++p;
        while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
        // Unknown version: the sidecar is from a newer (or older) schema
        // and is treated as absent, never trusted.
        long ver = 0;
        bool sawDigit = false;
        while (p < json.size() && json[p] >= '0' && json[p] <= '9') {
            ver = ver * 10 + (json[p] - '0');
            sawDigit = true;
            ++p;
            if (ver > 1000000) return false;
        }
        if (!sawDigit || ver != kApkFastPathVersion) return false;
        if (!apkSidecarJsonString(json, "target", target)) return false;
        if (!apkSidecarJsonString(json, "fingerprint", fingerprint)) return false;
        if (!apkSidecarJsonString(json, "apk_sha256", apkSha256)) return false;
        if (fingerprint.size() != 64 || apkSha256.size() != 64) return false;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// True when the sidecar matches this build and the recorded APK is still
// the file on disk, byte for byte. Anything unexpected is false, never an
// error: the caller then takes the normal link+sign path.
bool apkFastPathHit(const std::string& sidecarPath, const std::string& target,
                           const std::string& fingerprint) {
    std::string wantTarget, wantFp, wantApkSha;
    if (!apkSidecarRead(sidecarPath, wantTarget, wantFp, wantApkSha)) return false;
    if (wantTarget != target || wantFp != fingerprint) return false;
    try {
        if (!fileExists(target)) return false;
        return sha256Hex(readFile(target)) == wantApkSha;
    } catch (const std::exception&) {
        return false;
    }
}

// Record a freshly built APK in the sidecar. Best-effort: a cache write
// must never fail a build that already succeeded, so every failure here
// is swallowed (the next build simply misses the fast path).
void apkFastPathRecord(const std::string& sidecarPath, const std::string& target,
                              const std::string& fingerprint) {
    try {
        if (!fileExists(target)) return;
        const std::string bytes = readFile(target);
        std::error_code ec;
        const uint64_t size = std::filesystem::file_size(target, ec);
        apkSidecarWrite(sidecarPath, target, fingerprint, sha256Hex(bytes),
                        ec ? bytes.size() : size);
    } catch (const std::exception&) {
    }
}

} // namespace aster
