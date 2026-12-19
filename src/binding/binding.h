// P4 binding: jar/aar archive reading, JVM class-file parsing, the
// binding table, R.txt pipeline, dependency expansion, and consumption
// of the binding records P3 lowering registers. Written from the JVMS
// class-file format and the AAR/JAR layouts; tiecc's binding module is
// a behavioural reference only.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "backend-dex/dex_model.h"
#include "common/common.h"

namespace aster::binding {

struct Constant {
    uint8_t tag = 0;
    std::string utf8;      // tag 1
    uint16_t a = 0, b = 0; // class/string/method-type/name-and-type/ref indexes
    uint64_t bits = 0;     // numeric constants, raw
};

struct CodeException {
    uint16_t startPc = 0, endPc = 0, handlerPc = 0, catchType = 0;
};

struct MethodCode {
    uint16_t maxStack = 0, maxLocals = 0;
    std::vector<uint8_t> bytes;
    std::vector<CodeException> exceptions;
    std::vector<std::pair<uint16_t, uint16_t>> lineNumbers;  // pc, line
};

struct ClassField {
    std::string name, descriptor, signature;
    uint16_t accessFlags = 0;
    std::optional<dex::DexValue> constantValue;
    std::vector<dex::DexAnnotation> annotations;
};

struct ClassMethod {
    std::string name, descriptor, signature;
    uint16_t accessFlags = 0;
    std::vector<std::string> exceptions;  // binary names
    std::vector<dex::DexAnnotation> annotations;
    std::vector<std::vector<dex::DexAnnotation>> parameterAnnotations;
    std::optional<dex::DexValue> annotationDefault;
    std::optional<MethodCode> code;
};

// One BootstrapMethods attribute entry (JVMS §4.7.23): a
// MethodHandle constant-pool index plus loadable-constant
// argument indexes. Consumed by the D8 invokedynamic desugar.
struct BootstrapMethod {
    uint16_t methodRef = 0;
    std::vector<uint16_t> arguments;
};

struct InnerClass {
    std::string innerName, outerName, simpleName;  // binary names; may be empty
    uint16_t accessFlags = 0;
};

struct ClassFile {
    std::string binaryName, superName, sourceFile, signature;
    std::vector<std::string> interfaces;
    uint16_t accessFlags = 0, major = 0, minor = 0;
    std::vector<Constant> constants;  // 1-based; constants[0] unused
    std::vector<ClassField> fields;
    std::vector<ClassMethod> methods;
    std::vector<dex::DexAnnotation> annotations;
    std::vector<InnerClass> innerClasses;
    std::vector<BootstrapMethod> bootstrapMethods;
    // EnclosingMethod attribute, when present (anonymous/local classes).
    std::string enclosingClass, enclosingMethodName, enclosingMethodDescriptor;
    // Raw 32-byte SHA-256 digest of the .class bytes
    // (2026-12-20 perf-energy6-archive: was 64-char hex;
    // every consumer only compares digests for equality
    // -- duplicate-class and body-materialise checks).
    // Fixed array + presence flag (perf-energy7-archive):
    // the std::string form allocated 32 bytes per class
    // on every shell deserialisation and cold parse
    // (~8k allocations a build) for a value that is
    // never resized, appended or owned variably.
    // hasSha256 is false for synthesised shells
    // (extra-java), exactly the old empty-string state.
    std::array<uint8_t, 32> sha256{};
    bool hasSha256 = false;
    std::string_view shaView() const {
        return hasSha256
            ? std::string_view(
                  reinterpret_cast<const char*>(
                      sha256.data()),
                  sha256.size())
            : std::string_view();
    }
    // Origin / archive path (perf-energy7-archive):
    // both were a long std::string copied per class --
    // archivePath is the same path for every class in
    // an archive, and origin is "<archive>!<entry>"
    // where the entry is "<binaryName>.class" for
    // practically every class. They are now shared
    // strings: archivePath points at one allocation
    // per archive, and a derived origin points at the
    // shared "<archive>" prefix with the entry name
    // reconstructed from binaryName on demand
    // (originText(), diagnostics only). A non-derived
    // origin (extra-java source file, an entry whose
    // name is not the binary name) holds the full
    // text. The shell payload stores the prefix table
    // once per archive instead of ~100 bytes of origin
    // plus the path per class.
    std::shared_ptr<const std::string> origin;
    bool originDerived = false;
    bool packaged = true;     // false = compile-only (仅编译/不打包/platform)
    std::shared_ptr<const std::string> archivePath;
    std::string originText() const {
        if (!origin) return {};
        if (!originDerived) return *origin;
        return *origin + "!" + binaryName + ".class";
    }
    std::string_view archivePathView() const {
        return archivePath ? std::string_view(*archivePath)
                           : std::string_view();
    }
};

// One shared allocation for a string many ClassFiles
// point at (archive path, origin prefix).
inline std::shared_ptr<const std::string> shareString(
        std::string text) {
    return std::make_shared<const std::string>(
        std::move(text));
}

// Parse one .class file. Throws aster::Error with the origin named.
ClassFile parseClassFile(const std::vector<uint8_t>& bytes,
                         const std::string& origin);
// Span form for the fused zip reader: parses in place from
// the inflate scratch buffer, copying only what the model
// keeps.
ClassFile parseClassFile(const uint8_t* data, size_t size,
                         const std::string& origin);
// Archive-entry form: originPrefix is the shared
// "<archive>" (or "<aar>!classes.jar") prefix and
// entryName the zip entry; the class origin is the
// derived shared form when the entry is the binary
// name, and error messages name prefix!entry exactly
// as the string form did, without building that
// string per class on the success path.
ClassFile parseClassFileEntry(
    const uint8_t* data, size_t size,
    const std::shared_ptr<const std::string>& originPrefix,
    const std::string& entryName);

struct REntry {
    std::string kind;  // int / int[]
    std::string type, name;
    std::vector<uint32_t> values;
    std::string sourceAar;
};

struct Archive {
    std::string path;
    bool packaged = true;
    std::vector<ClassFile> classes;
    std::vector<REntry> rEntries;
    std::vector<uint8_t> manifestBytes;  // AAR AndroidManifest.xml, if any
    // AAR payload entries the resource merger consumes:
    // res/**, assets/**, jni/** (name as in the AAR). Before
    // feature-aar-resources these inflated into scratch and
    // dropped, so a packaged AAR's resources never reached
    // the APK (P7 deviation, S4-AT-49 demand-triggered).
    struct PayloadEntry {
        std::string name;
        std::vector<uint8_t> bytes;
    };
    std::vector<PayloadEntry> payloadEntries;
    // No entryNames list (2026-12-20
    // perf-energy5-archive): the ZIP entry names had no
    // consumer, yet every archive shell serialised and
    // deserialised them on every build.
    // META-INF/services provider class names (dotted, as written):
    // ServiceLoader instantiates these by name, so dex-gc roots
    // them even though no static reference names them.
    std::vector<std::string> serviceProviders;
};

namespace detail {
// Per-thread cap on the large-archive internal fan-out, for
// background prefetch threads (the driver's platform-shell
// prefetch overlaps the serial lower-t; an uncapped fan-out
// stretched lower-t by ~200 ms in the cold timing). 0 = no cap.
void setArchiveJobsCap(int cap);
}  // namespace detail

// Read one .jar/.aar (ZIP stored/deflate; AAR classes.jar + libs/*.jar,
// R.txt, AndroidManifest.xml). Throws on malformed input.
Archive readArchive(const std::string& path, bool packaged = true);

// Parse R.txt bytes; a malformed line is an error, never skipped.
std::vector<REntry> parseRText(const std::vector<uint8_t>& bytes,
                               const std::string& sourceAar);

struct Dependency {
    std::string rawPath;
    std::string resolvedPath;
    bool packaged = true;  // false for .仅编译 / 不打包=真
    std::vector<std::string> exclusions;  // binary names
};

// Expand dependencies: directories to their direct .jar/.aar children
// in sorted order, duplicates deduped, packaged-flag conflicts and
// missing paths are errors.
std::vector<Dependency> expandDependencies(
    const std::vector<Dependency>& dependencies);

// One P3 lowering binding record, copied by the driver so this module
// does not depend on the lowering headers.
struct Record {
    std::string kind, owner, name, value;
    unsigned line = 0, column = 0;
};

struct Consumption {
    std::vector<Dependency> dependencies;
    std::map<std::string, std::string> proxyTargets;   // owner -> Java class
    std::vector<std::string> javaImports;
    std::map<std::string, std::string> valueRules;     // owner -> rule
    std::vector<std::string> interfaceRelations;       // raw relation text
    std::vector<Record> codeBlocks;                    // @code, P7 lowering
    std::vector<Record> other;                         // recorded, not dropped
};

// Consume P3 records: @外部依赖库/@指代类/@导入Java/@值输出规则/
// interface relations/@code. baseDir resolves dependency paths.
Consumption consumeRecords(const std::vector<Record>& records,
                           const std::string& baseDir);

class BindingTable {
  public:
    // Load archives into the table. Duplicate classes with identical
    // bytes merge; different bytes are an error naming both origins.
    // Phase 2: the archive is consumed -- its classes move into the
    // table (no deep copy of every ClassFile) and archives() keeps
    // only the metadata shell (path/packaged/R entries/manifest/
    // entry names/service providers, classes empty). Callers that
    // need the classes afterwards read classes().
    void addArchive(Archive&& archive);
    void addClass(ClassFile cls);
    // Size the class vector + name table for `classCount`
    // classes up front (2026-12-20 perf-energy5-archive):
    // archive-by-archive growth rehashed the name table
    // and refreshed every name view on each of the ~21
    // dependency insertions.
    void reserve(size_t classCount);
    // App-priority insert (P7g extra_java): when the binary name
    // is already defined, the new definition replaces it in
    // place and the replaced origin is returned; otherwise the
    // class is added and "" is returned. The caller logs the
    // exclusion by name and keeps the replaced archive class out
    // of the packaged dex — never a silent shadow.
    std::string replaceClass(ClassFile cls);

    const ClassFile* findClass(const std::string& binaryName) const;
    // Mutable lookup for lazy archive-body materialisation
    // (build-t-apk phase 3): fills constant pool / method code
    // into a shell class loaded from cache.
    ClassFile* findClassMutable(const std::string& binaryName);
    const ClassMethod* findMethod(const std::string& binaryName,
                                  const std::string& name,
                                  const std::string& descriptor) const;
    const ClassField* findField(const std::string& binaryName,
                                const std::string& name) const;
    bool isSubtypeOf(const std::string& binaryName,
                     const std::string& ancestorBinaryName) const;

    const std::vector<ClassFile>& classes() const { return classes_; }
    const std::vector<Archive>& archives() const { return archives_; }
    // Merged R entries: first archive wins per (type, name).
    std::vector<REntry> mergedREntries() const;

  private:
    std::vector<ClassFile> classes_;
    std::vector<Archive> archives_;
    // Lookup only (never iterated): flat open-addressing
    // table keyed by views into classes_[i].binaryName
    // (2026-12-19 perf-energy4-archive). The unordered_map
    // form allocated a node and copied the binary name for
    // every one of the ~8k archive classes on every build,
    // and every findClass chased that node. Views stay
    // valid because every classes_ growth path refreshes
    // them after a reallocation (refreshNameViews), and
    // the two in-place class replacements refresh their
    // own slot. Slot value ~0 = empty.
    struct NameSlot {
        std::string_view name;
        size_t index = ~size_t(0);
    };
    std::vector<NameSlot> byName_;
    size_t byNameCount_ = 0;
    const size_t* findNameSlot(std::string_view name) const;
    // Single probe (2026-12-20 perf-energy5-archive):
    // returns the slot holding `name`, or the first
    // empty slot on its probe chain when absent (the
    // caller distinguishes by slot.index). Insertion
    // used to hash + probe twice per class (find, then
    // insert); the table must be grown before probing
    // for an insertion.
    size_t probeNameSlot(std::string_view name) const;
    void growNameTable(size_t wantCount);
    void refreshNameViews();
    // Reserve room for one more class, refreshing name
    // views if classes_ reallocates.
    void ensureClassCapacity();
};

// Discover android.jar: explicit path > ASTER_ANDROID_JAR >
// $ANDROID_HOME/platforms/android-<minSdk>/android.jar > the workspace
// fallback. An authoritative path that does not exist is an error.
std::string findAndroidJar(const std::string& explicitPath, int minSdk);

}  // namespace aster::binding
