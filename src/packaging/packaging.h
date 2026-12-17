// APK packaging: declarations for src/packaging/packaging.cpp (P1: moved
// verbatim out of src/aster.cpp, no semantic change). Only the names other
// translation units use are declared here; SHA-256, the bignum, DER/PEM,
// PNG, resources.arsc, AXML, ZIP and the v1/v2/v3 signing internals stay
// inside packaging.cpp.
#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aster {

// The `aster` usage banner (also the `-h`/`--help` text of every command).
extern const char* kUsage;

// v0.23.77-dev: the content hash the build cache and `aster deps` are keyed on.
// Declared here because both the parser (inside the anonymous namespace) and
// main() use it; defined in packaging.cpp next to SHA256.
std::string sha256Hex(const uint8_t* p, size_t n);
std::string sha256Hex(const std::string& s);
std::string sha256Hex(const std::vector<uint8_t>& v);

// Small file helpers shared by the packager, the project cache and the CLI.
bool fileExists(const std::string& p);
bool dirExists(const std::string& p);
std::string parentDir(const std::string& p);
void writeFileAtomic(const std::string& path, const std::string& data, bool durable = true);
std::string mkTempPath(const std::string& dir, const std::string& prefix);

// Project-file and cache helpers.
std::string trimWs(const std::string& s);
std::string sanitizeFileName(const std::string& n);
std::string normalizeProjPath(const std::string& p);
bool makeDirs(const std::string& path);
bool haveProgram(const std::string& name);

struct ProjectSpec {
    std::string kind="exe";          // exe | apk
    std::string name, package, abi="arm64-v8a", label;
    int versionCode=1;               // apk only; 1..2100000000 like build-apk
    std::string versionName="1.0";   // apk only
    int minSdk=21, targetSdk=30;
    uint64_t pageSize=0;             // 0 = use the command line / default
    std::string signMode="debug";    // debug | release
    std::string keystore, cert;      // release signing material
    std::string icon;                // apk only; path to a PNG launcher icon, relative to the project dir; empty = built-in
    int keyBits=256;                 // generated debug key: 256 = EC P-256 (default), 2048/3072/4096 = RSA
    std::vector<std::string> capabilities;  // `capability <name>` lines: notify | wifi-scan | tts | webview
    std::vector<std::string> sources;
    std::vector<std::string> tests;  // `test <path>` lines
    // [package] section: (package name, expected version) pairs, e.g.
    // `standard = "0.23.82-dev"`. Empty when the project declares no package.
    std::vector<std::pair<std::string, std::string>> packages;
};

ProjectSpec parseProjectFile(const std::string& path);

bool readProjectCacheMetaForReuse(const std::string& metaPath, const std::string& objPath,
                                  const std::string& flags, const std::string& sp,
                                  const std::string& srcHash, std::string* objHashOut = nullptr,
                                  const std::set<std::string>* declSkipDepFiles = nullptr);
std::string projectCacheMetaText(const std::string& flags, const std::string& sp,
                                 const std::string& srcHash, const std::string& objHash,
                                 const std::map<std::string, std::string>& deps);

struct ApkFastPathInputs {
    // Link inputs, in aster.proj order: (source path, sha256 of the .o).
    // The hashes come out of the per-TU reuse check / fresh compile, never
    // from a second read of the objects.
    std::vector<std::pair<std::string, std::string>> objects;
    // The packaged library itself (build-apk only). Empty for `aster
    // build`, where the .o list + link flags determine the .so.
    std::string soSha256;
    bool gcSections = true;
    bool stripSymtab = true;
    uint64_t pageSize = 4096;
    std::vector<std::string> gcKeep;  // link order
    std::string signMode;             // "debug" | "release"
    std::string certSha256;           // sha256 of the signing certificate (DER)
    std::string packageName, libname, abi, label, versionName;
    int versionCode = 1, minSdk = 21, targetSdk = 30;
    bool debuggable = false, labelAsReference = false;
    bool compress = true;  // deflate entries (extractNativeLibs=true)
    std::string signSchemes;  // "" = v1+v2+v3 default; else explicit subset
    std::vector<std::pair<std::string, std::string>> extraStrings;  // build-apk --string k=v
    std::string iconSha256;  // "" when no icon
    bool hasIcon = false;
    // v0.23.82-dev: the resolved capability declarations (first-seen order,
    // deduped). The capability names themselves are not fingerprinted: the
    // resolution is deterministic for a given compiler version, and the
    // compiler version is already an input, so the declarations are the
    // canonical form.
    std::vector<std::string> manifestPermissions;
    std::vector<std::string> manifestQueryIntents;
};

std::string apkFastPathCanonicalText(const ApkFastPathInputs& in);
std::string apkFastPathFingerprint(const ApkFastPathInputs& in);
bool apkFastPathInputsReady(const ApkFastPathInputs& in);
bool apkFastPathCertSha256(const std::string& certPath, std::string& out);
bool apkFastPathHit(const std::string& sidecarPath, const std::string& target,
                    const std::string& fingerprint);
void apkFastPathRecord(const std::string& sidecarPath, const std::string& target,
                       const std::string& fingerprint);
std::string apkSidecarJsonEscape(const std::string& s);

struct SigningKey {
    bool ec = false;                 // false: RSA; true: EC P-256 (user decision 2026-12-16)
    // PKCS#1 RSAPrivateKey fields, big-endian, minimal width (RSA only).
    std::vector<uint8_t> n, e, d, p, q, dp, dq, qinv;
    // EC P-256 only: 32-byte private scalar, 65-byte uncompressed public point.
    std::vector<uint8_t> ecPriv, ecPub;
    std::vector<uint8_t> certDER;    // X.509 certificate carrying the public key
    std::vector<uint8_t> spki;       // SubjectPublicKeyInfo lifted out of certDER
    std::vector<uint8_t> serial;     // certificate serialNumber, for PKCS#7 issuerAndSerialNumber
    std::vector<uint8_t> issuerDER;  // certificate issuer Name, same purpose
    std::string source;              // where it came from, for diagnostics
};

// APK input validation and launcher-icon loading (used by build-apk and `aster build`).
bool validApkPackageName(const std::string& s);
bool validateApkInputs(const std::string& pkg, const std::string& abi,
                       const std::string& libname, std::string& err);
std::vector<uint8_t> loadIconBytes(const std::string& path, const std::string& what);
void addStringResource(const std::string& arg,
                       std::vector<std::pair<std::string, std::string>>& out,
                       const char* what);
std::string packageSuffixFromProjectName(const std::string& n);

// Debug/release signing keys.
std::string projectKeyDir(const std::string& explicitDir);
std::string debugKeyPath(const std::string& projectDir);
std::string debugCertPath(const std::string& projectDir);
SigningKey debugKeyFor(const std::string& projectDir, int bits);
SigningKey releaseKey(const std::string& keystore, const std::string& cert);
int keygenCommand(const std::string& projectDir, int bits, bool force);

// P4 extras for the DEX carriers (安卓窗口/安卓原生窗口 with carrier
// classes): DEX files packaged as classes.dex, classes2.dex, ...
// (STORED, 4-byte aligned, in the v1 manifest digest), and a manifest
// override generated by src/manifest. Both empty keeps the historical
// native-only APK byte-for-byte.
struct ApkExtras {
    std::vector<std::vector<uint8_t>> dexFiles;
    std::vector<uint8_t> manifestOverride;
    // Declared app resources (e.g. @安卓资源.XML): each becomes a
    // resources.arsc entry (type/name -> path) plus a ZIP entry at
    // path with the given bytes (binary AXML for xml resources).
    // expectedId is the id the manifest already references; the
    // packager asserts its table assigns exactly that id, so the
    // manifest and resources.arsc cannot drift apart. Id rule:
    // drawable=type 1, string=type 2 (built-ins), then resource
    // types in first-appearance order from 3, entry index per type
    // in declaration order.
    struct Resource {
        std::string type;  // "xml", "style", ...
        std::string name;  // "accessibility_config", "Blue"
        std::string path;  // "res/xml/accessibility_config.xml";
                           // empty for table-only resources
        std::vector<uint8_t> bytes;
        uint32_t expectedId = 0;
        // Style resources (@主题配置): a complex arsc entry
        // (ResTable_map_entry) with a parent style id and
        // colour items (android.R.attr id -> ARGB). No ZIP
        // entry: the table is the value. Items are emitted in
        // ascending attr-id order (the consumer binary-
        // searches the map).
        bool isStyle = false;
        uint32_t styleParentId = 0;
        std::vector<std::pair<uint32_t, uint32_t>> styleItems;
        // AAR-merged resources (feature-aar-resources): one
        // entry per configuration variant. When non-empty
        // these replace the single path/bytes/style value
        // above: the packager emits one ResTable_type chunk
        // per distinct config (type chunks ascend by type
        // id, configs of one type stay together, entry
        // offsets ascend by entry id with NO_ENTRY holes --
        // the consumer binary-searches all three), and each
        // variant's file (when path is set) becomes a ZIP
        // entry. config is the 56-byte ResTable_config
        // (empty = default configuration). Map items
        // (style/attr/array bags) are emitted in ascending
        // key order for the same binary-search reason.
        struct MapItem {
            uint32_t key = 0;
            uint8_t valueType = 0x03;  // Res_value dataType
            uint32_t data = 0;
            std::string stringValue;   // when hasString
            bool hasString = false;
        };
        struct ConfigValue {
            std::vector<uint8_t> config;
            uint8_t valueType = 0x03;
            uint32_t data = 0;
            std::string stringValue;
            bool hasString = false;
            bool isComplex = false;
            uint32_t parentId = 0;
            std::vector<MapItem> mapItems;
            uint16_t entryFlags = 0;  // e.g. FLAG_PUBLIC 0x0002
            std::string path;         // ZIP entry for file values
            std::vector<uint8_t> bytes;
        };
        std::vector<ConfigValue> configs;
    };
    std::vector<Resource> resources;
    // Plain ZIP entries merged from packaged AARs: assets/**
    // and jni/<abi>/*.so (as lib/<abi>/*.so). Signed in the
    // v1 manifest like every other entry; duplicate names
    // are refused by the packager, so the merger resolves
    // conflicts before handing them over.
    struct ExtraEntry {
        std::string path;
        std::vector<uint8_t> bytes;
        uint64_t alignment = 0;
    };
    std::vector<ExtraEntry> extraEntries;
    // R6 resource closure (2026-12-14): the caller proved nothing
    // references the built-in launcher icon (no android:icon, no
    // @drawable reference): omit the PNG ZIP entry and its v1
    // manifest line. The arsc drawable entry stays as the type-1
    // placeholder so string/extras resource ids do not renumber;
    // an unreferenced table entry naming a missing file is never
    // opened. Default false keeps every historical package.
    bool omitIcon = false;
    // Slim (2026-12-15): the caller proved nothing references
    // any app resource (icon omitted, no declared resources,
    // no @string/@drawable/... reference in the manifest
    // declaration): omit resources.arsc entirely instead of
    // shipping a table whose only entries (drawable/
    // ic_launcher, string/app_name) are unreferenced. The
    // label is a literal string in the manifest, so app_name
    // has no reader. buildApk refuses the combination when
    // any of its own inputs would reference the table
    // (label-as-reference, --string, declared resources, a
    // packaged icon, or the built-in manifest).
    bool omitArsc = false;
    // Default compression (2026-12-14, user decision; a 33,234 B
    // compressed sample installed and ran on device): ZIP entries
    // are deflated (self-written RFC 1951 encoder, no zlib
    // dependency) and the manifest declares
    // extractNativeLibs=true so the .so is extracted at install.
    // resources.arsc stays STORED + 4-byte aligned (the platform
    // mmaps it; a compressed arsc is refused), and an entry whose
    // deflate stream would not shrink it stays STORED. Signing
    // (v1+v2+v3) happens after compression, unchanged.
    // --no-compress restores the historical all-STORED layout.
    bool compress = true;
    // Signing schemes: "" defaults to the full v1+v2+v3 triple
    // sign (user decision 2026-12-15, matching Tiecode output;
    // the minSdk-minimal set was reverted). An explicit subset
    // ("2", "2,3", ...) via --sign-schemes still overrides;
    // buildApk refuses a subset missing a scheme some device
    // in [minSdk, ...) requires (v1 below 24, v2 on 24..27,
    // v2 or v3 from 28, v2/v3 when targetSdk >= 30).
    std::string signSchemes;
    // Incremental packaging (2026-12-16): content-addressed
    // per-entry cache directory (deflated bytes + CRC keyed by
    // the entry's SHA-256, which is also its v1 manifest
    // digest) plus a signature cache keyed by certificate +
    // signed digest. Empty disables both (one-shot callers);
    // build-t-apk passes its cache dir when the cache is on.
    // A hit reuses bytes a previous build produced and
    // self-verified; the assembled APK is byte-identical to a
    // cache-free build, and a corrupt entry is a miss, never
    // a wrong package. entryCacheSalt must change whenever
    // the deflate/signing code changes (build-t-apk passes
    // the compiler binary hash, like every other cache unit).
    std::string entryCacheDir;
    std::string entryCacheSalt;
};

// Drop .symtab/.strtab from a shared object's bytes in place
// (the exact transform buildApk applies to the packaged
// library; returns bytes removed, 0 = left untouched). The
// dev hot-patch patch-.so path applies it too so a patch .so
// is byte-identical to the library the same inputs would
// package into an APK.
uint64_t stripElfSymtab(std::vector<uint8_t>& elf);

// Assemble + sign a whole APK from one shared object (bytes in, APK out).
int buildApk(const std::string& out, const std::string& pkg, const std::string& libname,
             const std::string& abi, const std::vector<uint8_t>& so, int minSdk, int targetSdk,
             const std::string& label, int verCode, const std::string& verName,
             const std::vector<std::pair<std::string, std::string>>& extraStrings,
             const SigningKey& key, bool selfVerify, bool labelAsReference,
             bool debuggable = false, uint64_t pageSize = 4096,
             const std::vector<uint8_t>& iconBytes = {},
             bool stripSymtab = true, bool verbose = false,
             const std::vector<std::string>& capabilities = {},
             const ApkExtras& extras = {});

// Manifest capability declarations (notify | wifi-scan | tts | webview).
namespace ManifestCaps {
bool isKnown(const std::string& cap);
const char* knownList();
void resolve(const std::vector<std::string>& caps,
             std::vector<std::string>& permsOut, std::vector<std::string>& intentsOut);
} // namespace ManifestCaps

// APK self-verification (the v1/v2/v3 signatures present, structure, digests, certificate).
namespace Verify {
bool verify(const std::vector<uint8_t>& b, std::ostream& log);
} // namespace Verify

} // namespace aster
