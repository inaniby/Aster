// P4 binding + D8 subset test. Run via tools/check-p4-binding.sh.
// Asserts the measured 48-archive baseline (3,591 classes / 30,761
// methods / 29,016 with Code), full conversion of all 3,591
// classes (the 8 invokedynamic classes / 21 LambdaMetafactory
// sites desugar to 21 synthetic lambda classes, none excluded),
// structural DEX validity of every converted
// method (instruction walk, branch targets, fixups, tries), R.txt,
// dependency expansion, record consumption, the binding table,
// android.jar signatures, and subset-violation errors.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "binding/binding.h"
#include "binding/d8_convert.h"

namespace fs = std::filesystem;
using namespace aster::binding;

static int failures = 0;
static int checks = 0;

#define CHECK(cond, ...)                                       \
    do {                                                       \
        ++checks;                                              \
        if (!(cond)) {                                         \
            ++failures;                                        \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            std::printf(__VA_ARGS__);                          \
            std::printf("\n");                                 \
        }                                                      \
    } while (0)

template <typename F>
bool throwsWith(F&& f, const std::string& needle) {
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(needle) != std::string::npos)
            return true;
        std::printf("  (threw, but without '%s': %s)\n", needle.c_str(),
                    e.what());
        return false;
    }
    return false;
}

// --- DEX structural walk -------------------------------------------------------

int dexInstrLength(uint16_t unit) {
    uint8_t op = uint8_t(unit & 0xFF);
    if (op == 0x00) return 1;  // nop (payloads handled by caller)
    if (op >= 0x01 && op <= 0x09) return (op - 1) % 3 + 1;
    if (op >= 0x0a && op <= 0x12) return 1;
    if (op == 0x13 || op == 0x15 || op == 0x16 || op == 0x19 ||
        op == 0x1a || op == 0x1c || op == 0x1f || op == 0x20 ||
        op == 0x22 || op == 0x23)
        return 2;
    if (op == 0x14 || op == 0x17 || op == 0x1b || op == 0x24 ||
        op == 0x25 || op == 0x26 || op == 0x2a || op == 0x2b ||
        op == 0x2c)
        return 3;
    if (op == 0x18) return 5;
    if (op == 0x1d || op == 0x1e || op == 0x21 || op == 0x27 ||
        op == 0x28)
        return 1;
    if (op == 0x29) return 2;
    if (op >= 0x2d && op <= 0x3d) return 2;
    if (op >= 0x44 && op <= 0x6d) return 2;
    if (op >= 0x6e && op <= 0x72) return 3;
    if (op >= 0x74 && op <= 0x78) return 3;
    if (op >= 0x7b && op <= 0x8f) return 1;
    if (op >= 0x90 && op <= 0xaf) return 2;
    if (op >= 0xb0 && op <= 0xcf) return 1;
    if (op >= 0xd0 && op <= 0xe2) return 2;
    return -1;  // unused opcode
}

bool checkDexMethod(const aster::dex::DexClass& cls,
                    const aster::dex::DexMethod& m, std::string& why) {
    if (m.code.empty()) {
        if (m.registersSize != 0) { why = "no code but registers"; return false; }
        return true;
    }
    if (m.insSize > m.registersSize || m.outsSize > m.registersSize) {
        why = "ins/outs exceed registers";
        return false;
    }
    std::set<uint32_t> boundaries;
    uint32_t addr = 0;
    while (addr < m.code.size()) {
        boundaries.insert(addr);
        uint16_t unit = m.code[addr];
        if (unit == 0x0100) {  // packed-switch payload
            if (addr + 1 >= m.code.size()) { why = "truncated payload"; return false; }
            addr += 4 + 2u * m.code[addr + 1];
        } else if (unit == 0x0200) {  // sparse-switch payload
            if (addr + 1 >= m.code.size()) { why = "truncated payload"; return false; }
            addr += 2 + 4u * m.code[addr + 1];
        } else {
            int len = dexInstrLength(unit);
            if (len < 0) {
                why = "unused DEX opcode 0x" +
                      std::to_string(unit & 0xFF) + " at " +
                      std::to_string(addr);
                return false;
            }
            addr += uint32_t(len);
        }
    }
    if (addr != m.code.size()) { why = "code walk overruns"; return false; }
    // Branch / switch targets land on boundaries.
    addr = 0;
    while (addr < m.code.size()) {
        uint16_t unit = m.code[addr];
        uint8_t op = uint8_t(unit & 0xFF);
        auto targetOk = [&](int32_t target) {
            return target >= 0 && uint32_t(target) < m.code.size() &&
                   boundaries.count(uint32_t(target));
        };
        if (unit == 0x0100) {
            addr += 4 + 2u * m.code[addr + 1];
            continue;
        }
        if (unit == 0x0200) {
            addr += 2 + 4u * m.code[addr + 1];
            continue;
        }
        if (op == 0x28) {  // goto 10t
            if (!targetOk(int32_t(addr) + int8_t(unit >> 8))) {
                why = "goto target not a boundary";
                return false;
            }
        } else if (op == 0x29) {  // goto/16
            if (!targetOk(int32_t(addr) + int16_t(m.code[addr + 1]))) {
                why = "goto/16 target not a boundary";
                return false;
            }
        } else if (op == 0x2a) {  // goto/32
            int32_t off = int32_t(uint32_t(m.code[addr + 1]) |
                                  (uint32_t(m.code[addr + 2]) << 16));
            if (!targetOk(int32_t(addr) + off)) {
                why = "goto/32 target not a boundary";
                return false;
            }
        } else if (op >= 0x32 && op <= 0x3d) {  // if-test(z)
            if (!targetOk(int32_t(addr) + int16_t(m.code[addr + 1]))) {
                why = "conditional branch target not a boundary";
                return false;
            }
        } else if (op == 0x2b || op == 0x2c) {  // switch
            int32_t off = int32_t(uint32_t(m.code[addr + 1]) |
                                  (uint32_t(m.code[addr + 2]) << 16));
            uint32_t payload = uint32_t(int32_t(addr) + off);
            if (payload >= m.code.size() ||
                (m.code[payload] != 0x0100 && m.code[payload] != 0x0200)) {
                why = "switch payload missing";
                return false;
            }
            uint32_t count = m.code[payload + 1];
            uint32_t targetsAt = payload + (op == 0x2b ? 4 : 2 + 2 * count);
            for (uint32_t i = 0; i < count; ++i) {
                int32_t rel = int32_t(
                    uint32_t(m.code[targetsAt + 2 * i]) |
                    (uint32_t(m.code[targetsAt + 2 * i + 1]) << 16));
                if (!targetOk(int32_t(addr) + rel)) {
                    why = "switch case target not a boundary";
                    return false;
                }
            }
        }
        addr += uint32_t(dexInstrLength(unit));
    }
    for (const auto& fixup : m.fixups) {
        if (fixup.codeUnitOffset >= m.code.size() ||
            m.code[fixup.codeUnitOffset] != 0) {
            why = "fixup does not point at a zero index unit";
            return false;
        }
    }
    for (const auto& t : m.tries) {
        if (t.startAddress >= t.endAddress ||
            t.endAddress > m.code.size()) {
            why = "try range out of bounds";
            return false;
        }
        for (auto& h : t.handlers)
            if (h.second >= m.code.size() || !boundaries.count(h.second)) {
                why = "handler address not a boundary";
                return false;
            }
        if (t.catchAllAddress &&
            (*t.catchAllAddress >= m.code.size() ||
             !boundaries.count(*t.catchAllAddress))) {
            why = "catch-all address not a boundary";
            return false;
        }
    }
    (void)cls;
    return true;
}

// --- synthetic class-file builder ------------------------------------------------

struct ClassBuilder {
    std::vector<std::vector<uint8_t>> cp;  // 1-based entries
    ClassBuilder() { cp.push_back({}); }
    int addUtf8(const std::string& s) {
        std::vector<uint8_t> e{1, uint8_t(s.size() >> 8), uint8_t(s.size())};
        e.insert(e.end(), s.begin(), s.end());
        cp.push_back(e);
        return int(cp.size()) - 1;
    }
    int addClass(int nameIndex) {
        cp.push_back({7, uint8_t(nameIndex >> 8), uint8_t(nameIndex)});
        return int(cp.size()) - 1;
    }
    int addNameAndType(int name, int desc) {
        cp.push_back({12, uint8_t(name >> 8), uint8_t(name),
                      uint8_t(desc >> 8), uint8_t(desc)});
        return int(cp.size()) - 1;
    }
    int addInvokeDynamic(int nat) { return addInvokeDynamic(0, nat); }
    int addInvokeDynamic(int bsm, int nat) {
        cp.push_back({18, uint8_t(bsm >> 8), uint8_t(bsm),
                      uint8_t(nat >> 8), uint8_t(nat)});
        return int(cp.size()) - 1;
    }
    int addRef(int tag, int classIndex, int nat) {
        cp.push_back({uint8_t(tag), uint8_t(classIndex >> 8),
                      uint8_t(classIndex), uint8_t(nat >> 8),
                      uint8_t(nat)});
        return int(cp.size()) - 1;
    }
    int addMethodRef(const std::string& owner, const std::string& name,
                     const std::string& descriptor, int tag = 10) {
        return addRef(tag, addClass(addUtf8(owner)),
                      addNameAndType(addUtf8(name), addUtf8(descriptor)));
    }
    int addMethodHandle(int kind, int ref) {
        cp.push_back({15, uint8_t(kind), uint8_t(ref >> 8),
                      uint8_t(ref)});
        return int(cp.size()) - 1;
    }
    int addMethodType(const std::string& descriptor) {
        int utf = addUtf8(descriptor);
        cp.push_back({16, uint8_t(utf >> 8), uint8_t(utf)});
        return int(cp.size()) - 1;
    }
    int addString(const std::string& value) {
        int utf = addUtf8(value);
        cp.push_back({8, uint8_t(utf >> 8), uint8_t(utf)});
        return int(cp.size()) - 1;
    }
    int addInt(int32_t value) {
        cp.push_back({3, uint8_t(uint32_t(value) >> 24),
                      uint8_t(uint32_t(value) >> 16),
                      uint8_t(uint32_t(value) >> 8),
                      uint8_t(uint32_t(value))});
        return int(cp.size()) - 1;
    }
    // LambdaMetafactory bootstrap entry; returns its index.
    int addLambdaBootstrap(int implKind, const std::string& implOwner,
                           const std::string& implName,
                           const std::string& implDescriptor,
                           const std::string& samDescriptor,
                           int implTag = 10,
                           const std::string& instantiated = "") {
        int metafactory = addMethodHandle(
            6, addMethodRef(
                   "java/lang/invoke/LambdaMetafactory", "metafactory",
                   "(Ljava/lang/invoke/MethodHandles$Lookup;"
                   "Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                   "Ljava/lang/invoke/MethodType;"
                   "Ljava/lang/invoke/MethodHandle;"
                   "Ljava/lang/invoke/MethodType;)"
                   "Ljava/lang/invoke/CallSite;"));
        int impl = addMethodHandle(
            implKind,
            addMethodRef(implOwner, implName, implDescriptor, implTag));
        bootstrapMethods.push_back(
            {metafactory,
             {addMethodType(samDescriptor), impl,
              addMethodType(instantiated.empty() ? samDescriptor
                                                 : instantiated)}});
        return int(bootstrapMethods.size()) - 1;
    }
    struct ExtraMethod {
        int access;
        std::string name, descriptor;
        std::vector<uint8_t> code;
        int maxStack, maxLocals;
    };
    std::vector<ExtraMethod> extraMethods;
    std::vector<std::pair<int, std::vector<int>>> bootstrapMethods;
    static void u2(std::vector<uint8_t>& out, int v) {
        out.push_back(uint8_t(v >> 8));
        out.push_back(uint8_t(v));
    }
    static void u4(std::vector<uint8_t>& out, uint32_t v) {
        out.push_back(uint8_t(v >> 24));
        out.push_back(uint8_t(v >> 16));
        out.push_back(uint8_t(v >> 8));
        out.push_back(uint8_t(v));
    }
    // One method with the given code, plus extraMethods and a
    // BootstrapMethods attribute when bootstrapMethods is non-empty.
    std::vector<uint8_t> build(const std::string& className,
                               const std::string& methodName,
                               const std::string& descriptor,
                               const std::vector<uint8_t>& code,
                               int maxStack, int maxLocals,
                               int methodAccess = 0x0009,
                               const std::string& superName =
                                   "java/lang/Object") {
        int thisClass = addClass(addUtf8(className));
        int superClass = addClass(addUtf8(superName));
        int nameIndex = addUtf8(methodName);
        int descIndex = addUtf8(descriptor);
        int codeIndex = addUtf8("Code");
        int bootstrapIndex =
            bootstrapMethods.empty() ? 0 : addUtf8("BootstrapMethods");
        std::vector<std::pair<int, int>> extraNameDesc;
        for (const auto& extra : extraMethods)
            extraNameDesc.emplace_back(addUtf8(extra.name),
                                       addUtf8(extra.descriptor));
        std::vector<uint8_t> out{0xCA, 0xFE, 0xBA, 0xBE, 0, 0, 0, 52};
        u2(out, int(cp.size()));
        for (size_t i = 1; i < cp.size(); ++i)
            out.insert(out.end(), cp[i].begin(), cp[i].end());
        u2(out, 0x0021);  // public super
        u2(out, thisClass);
        u2(out, superClass);
        u2(out, 0);  // interfaces
        u2(out, 0);  // fields
        auto writeMethod = [&](int access, int name, int desc,
                               const std::vector<uint8_t>& body,
                               int stack, int locals) {
            u2(out, access);
            u2(out, name);
            u2(out, desc);
            u2(out, 1);  // attributes
            u2(out, codeIndex);
            u4(out, uint32_t(2 + 2 + 4 + body.size() + 2 + 2));
            u2(out, stack);
            u2(out, locals);
            u4(out, uint32_t(body.size()));
            out.insert(out.end(), body.begin(), body.end());
            u2(out, 0);  // exceptions
            u2(out, 0);  // code attributes
        };
        u2(out, 1 + int(extraMethods.size()));  // methods
        writeMethod(methodAccess, nameIndex, descIndex, code, maxStack,
                    maxLocals);
        for (size_t i = 0; i < extraMethods.size(); ++i) {
            const auto& extra = extraMethods[i];
            writeMethod(extra.access, extraNameDesc[i].first,
                        extraNameDesc[i].second, extra.code,
                        extra.maxStack, extra.maxLocals);
        }
        if (bootstrapMethods.empty()) {
            u2(out, 0);  // class attributes
        } else {
            u2(out, 1);
            u2(out, bootstrapIndex);
            uint32_t length = 2;
            for (const auto& bsm : bootstrapMethods)
                length += 4 + 2 * uint32_t(bsm.second.size());
            u4(out, length);
            u2(out, int(bootstrapMethods.size()));
            for (const auto& bsm : bootstrapMethods) {
                u2(out, bsm.first);
                u2(out, int(bsm.second.size()));
                for (int arg : bsm.second) u2(out, arg);
            }
        }
        return out;
    }
};

int main(int argc, char** argv) {
    std::string root = argc > 1
        ? argv[1]
        : std::string(std::getenv("HOME") ? std::getenv("HOME") : "") +
              "/workspace/tiecode-compiler-public/stdlibs/安卓基本库/依赖库";

    // 1. The 48 target archives: read + convert.
    std::vector<std::string> files;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        std::string p = entry.path().string();
        if (p.size() > 4 &&
            (p.substr(p.size() - 4) == ".jar" ||
             p.substr(p.size() - 4) == ".aar"))
            files.push_back(p);
    }
    std::sort(files.begin(), files.end());
    CHECK(files.size() == 48, "expected 48 archives, found %zu", files.size());
    std::vector<Archive> archives;
    size_t classes = 0, methods = 0, withCode = 0;
    std::set<int> majors;
    for (const std::string& f : files) {
        Archive a = readArchive(f);
        classes += a.classes.size();
        for (const ClassFile& c : a.classes) {
            majors.insert(c.major);
            methods += c.methods.size();
            for (const ClassMethod& m : c.methods)
                if (m.code) ++withCode;
        }
        archives.push_back(std::move(a));
    }
    std::printf("archives=%zu classes=%zu methods=%zu withCode=%zu\n",
                files.size(), classes, methods, withCode);
    CHECK(classes == 3591, "classes %zu != 3591", classes);
    CHECK(methods == 30761, "methods %zu != 30761", methods);
    CHECK(withCode == 29016, "methods with Code %zu != 29016", withCode);
    CHECK(majors == std::set<int>({51, 52}), "unexpected major versions");

    D8Result converted = convertArchivesToDex(archives);
    std::printf("input %u classes/%u methods, converted %u/%u, "
                "excluded %u/%u\n",
                converted.stats.inputClasses, converted.stats.inputMethods,
                converted.stats.convertedClasses,
                converted.stats.convertedMethods,
                converted.stats.excludedClasses,
                converted.stats.excludedMethods);
    CHECK(converted.stats.inputClasses == 3591, "input classes");
    CHECK(converted.stats.convertedClasses == 3591,
          "converted classes %u != 3591", converted.stats.convertedClasses);
    CHECK(converted.stats.excludedClasses == 0, "excluded classes");
    CHECK(converted.stats.syntheticClasses == 21,
          "synthetic lambda classes %u != 21",
          converted.stats.syntheticClasses);
    CHECK(converted.stats.invokedynamicSites == 21,
          "invokedynamic sites %u != 21",
          converted.stats.invokedynamicSites);
    CHECK(converted.classes.size() == 3591 + 21,
          "classes out %zu != 3612", converted.classes.size());
    CHECK(converted.stats.convertedMethods +
                  converted.stats.excludedMethods ==
              converted.stats.inputMethods,
          "converted+excluded methods != input");
    {
        // The 8 formerly excluded invokedynamic classes convert,
        // each with its synthetic lambda classes beside it.
        std::set<std::string> defined;
        for (const auto& cls : converted.classes)
            defined.insert(cls.binaryName);
        CHECK(defined.size() == converted.classes.size(),
              "duplicate class definitions in converted output");
        const std::pair<const char*, int> hosts[] = {
            {"androidx/constraintlayout/core/motion/parse/KeyParser", 2},
            {"androidx/constraintlayout/core/state/Transition", 8},
            {"androidx/constraintlayout/helper/widget/Carousel", 1},
            {"androidx/constraintlayout/motion/widget/ViewTransition", 1},
            {"androidx/core/widget/ContentLoadingProgressBar", 4},
            {"androidx/drawerlayout/widget/DrawerLayout", 3},
            {"androidx/drawerlayout/widget/DrawerLayout$Api33Impl", 1},
            {"androidx/drawerlayout/widget/DrawerLayout$ViewDragCallback",
             1},
        };
        for (const auto& [host, lambdas] : hosts) {
            CHECK(defined.count(host), "invokedynamic host %s missing",
                  host);
            for (int i = 0; i < lambdas; ++i) {
                std::string synthetic =
                    std::string(host) + "$$ExternalSyntheticLambda" +
                    std::to_string(i);
                CHECK(defined.count(synthetic),
                      "synthetic lambda %s missing", synthetic.c_str());
            }
            std::printf("converted %s (+%d synthetic lambdas)\n", host,
                        lambdas);
        }
    }
    size_t walked = 0;
    for (const auto& cls : converted.classes)
        for (const auto& m : cls.methods) {
            std::string why;
            if (!checkDexMethod(cls, m, why)) {
                CHECK(false, "DEX structure %s.%s%s: %s",
                      cls.binaryName.c_str(), m.name.c_str(),
                      m.descriptor.c_str(), why.c_str());
                goto walkedDone;
            }
            ++walked;
        }
walkedDone:
    std::printf("dex-walked methods=%zu\n", walked);
    {
        size_t totalMethods = 0;
        for (const auto& cls : converted.classes)
            totalMethods += cls.methods.size();
        // Converted methods + synthetic ctor/SAM pairs (2 per lambda).
        CHECK(totalMethods ==
                  converted.stats.convertedMethods + 2 * 21,
              "total methods %zu", totalMethods);
        CHECK(walked == totalMethods, "walked count");
    }

    // Compile-only archives count as input, never convert.
    {
        std::vector<Archive> compileOnly = archives;
        for (auto& a : compileOnly) a.packaged = false;
        D8Result r = convertArchivesToDex(compileOnly);
        CHECK(r.stats.inputClasses == 3591 && r.stats.convertedClasses == 0 &&
                  r.stats.excludedClasses == 0,
              "compile-only archives must not convert");
    }

    // 2. R.txt.
    {
        std::string sample =
            "int attr colorPrimary 0x7f030001\n"
            "int[] styleable ActionBar { 0x7f030002, 0x7f030003 }\n"
            "int[] styleable Empty {  }\n"
            "int string app_name 2131755000\n";
        auto entries = parseRText(
            std::vector<uint8_t>(sample.begin(), sample.end()), "sample.aar");
        CHECK(entries.size() == 4, "R.txt entries %zu", entries.size());
        CHECK(entries[0].kind == "int" && entries[0].type == "attr" &&
                  entries[0].values[0] == 0x7f030001u,
              "R.txt int entry");
        CHECK(entries[1].values.size() == 2 &&
                  entries[1].values[1] == 0x7f030003u,
              "R.txt int[] entry");
        CHECK(entries[2].values.empty(), "R.txt empty int[]");
        CHECK(throwsWith(
                  [] {
                      std::string bad = "int attr broken\n";
                      parseRText(std::vector<uint8_t>(bad.begin(), bad.end()),
                                 "bad.aar");
                  },
                  "R.txt line 1"),
              "malformed R.txt line must throw");
        CHECK(throwsWith(
                  [] {
                      std::string bad = "float attr x 1\n";
                      parseRText(std::vector<uint8_t>(bad.begin(), bad.end()),
                                 "bad.aar");
                  },
                  "R.txt line 1"),
              "unknown R.txt kind must throw");
    }

    // 3. Dependency expansion.
    {
        fs::path tmp = fs::temp_directory_path() / "p4-binding-test-deps";
        fs::remove_all(tmp);
        fs::create_directories(tmp / "sub");
        for (const char* name : {"b.aar", "a.jar", "c.txt", "sub/d.jar"}) {
            std::FILE* f = std::fopen((tmp / name).string().c_str(), "w");
            if (f) std::fclose(f);
        }
        auto expanded = expandDependencies({{tmp.string(), "", true, {}}});
        CHECK(expanded.size() == 2, "directory expands to direct jar/aar "
              "children, got %zu", expanded.size());
        CHECK(expanded.size() == 2 &&
                  expanded[0].resolvedPath < expanded[1].resolvedPath,
              "directory children sorted");
        auto deduped = expandDependencies(
            {{(tmp / "a.jar").string(), "", true, {"x/A"}},
             {(tmp / "a.jar").string(), "", true, {"x/B"}}});
        CHECK(deduped.size() == 1 && deduped[0].exclusions.size() == 2,
              "duplicates deduped, exclusions unioned");
        CHECK(throwsWith(
                  [&] {
                      expandDependencies(
                          {{(tmp / "a.jar").string(), "", true, {}},
                           {(tmp / "a.jar").string(), "", false, {}}});
                  },
                  "both packaged and compile-only"),
              "packaged conflict must throw");
        CHECK(throwsWith(
                  [&] {
                      expandDependencies(
                          {{(tmp / "missing.jar").string(), "", true, {}}});
                  },
                  "dependency not found"),
              "missing dependency must throw");
        fs::remove_all(tmp);
    }

    // 4. Record consumption.
    {
        std::vector<Record> records = {
            {"binding:外部依赖库", "", "", "libs/a.aar", 1, 1},
            {"binding:外部依赖库", "", "", "libs/b.jar.仅编译", 2, 1},
            {"binding:外部依赖库", "", "", "libs/c.jar [不打包=真]", 3, 1},
            {"binding:外部依赖库", "", "",
             "libs/d.jar [排除=com.example.Foo,com/example/Bar]", 4, 1},
            {"binding:外部依赖库", "", "", "libs/e.jar.排除(com.example.Baz)",
             5, 1},
            {"binding:指代类", "窗口", "", "android.app.Activity", 6, 1},
            {"binding:导入Java", "", "", "java.util.List", 7, 1},
            {"binding:值输出规则", "颜色", "", "@android:color", 8, 1},
            {"interface-relation", "我的类", "", "extends 基础类", 9, 1},
            {"binding:code", "我的类", "方法", "return 1;", 10, 1},
            {"manifest:附加权限", "", "", "android.permission.INTERNET", 11, 1},
            {"binding:外部Java文件", "", "", "x.java", 12, 1},
        };
        Consumption c = consumeRecords(records, "/base");
        CHECK(c.dependencies.size() == 5, "dependencies %zu",
              c.dependencies.size());
        CHECK(c.dependencies[0].packaged &&
                  c.dependencies[0].resolvedPath == "/base/libs/a.aar",
              "plain dependency");
        CHECK(!c.dependencies[1].packaged &&
                  c.dependencies[1].rawPath == "libs/b.jar",
              ".仅编译 dependency");
        CHECK(!c.dependencies[2].packaged, "[不打包=真] dependency");
        CHECK(c.dependencies[3].exclusions.size() == 2 &&
                  c.dependencies[3].exclusions[0] == "com/example/Foo",
              "[排除=...] dependency");
        CHECK(c.dependencies[4].exclusions.size() == 1 &&
                  c.dependencies[4].exclusions[0] == "com/example/Baz",
              ".排除(...) dependency");
        CHECK(c.proxyTargets["窗口"] == "android/app/Activity", "指代类");
        CHECK(c.javaImports.size() == 1, "导入Java");
        CHECK(c.valueRules["颜色"] == "@android:color", "值输出规则");
        CHECK(c.interfaceRelations.size() == 1, "interface-relation");
        CHECK(c.codeBlocks.size() == 1, "binding:code");
        CHECK(c.other.size() == 2, "other records kept, got %zu",
              c.other.size());
    }

    // 5. Binding table.
    {
        BindingTable table;
        size_t before = 0;
        for (const Archive& a : archives) {
            table.addArchive(Archive(a));
            before = table.classes().size();
        }
        CHECK(before == 3591, "table classes %zu", before);
        // Re-adding an identical archive merges.
        table.addArchive(Archive(archives[0]));
        CHECK(table.classes().size() == 3591, "identical duplicate merges");
        const ClassFile* activity =
            table.findClass("androidx/appcompat/app/AppCompatActivity");
        CHECK(activity != nullptr, "findClass AppCompatActivity");
        CHECK(table.isSubtypeOf("androidx/appcompat/app/AppCompatActivity",
                                "androidx/activity/ComponentActivity"),
              "isSubtypeOf through superclass chain");
        CHECK(table.isSubtypeOf("androidx/appcompat/app/AppCompatActivity",
                                "java/lang/Object"),
              "isSubtypeOf Object");
        CHECK(!table.isSubtypeOf("androidx/activity/ComponentActivity",
                                 "androidx/appcompat/app/AppCompatActivity"),
              "isSubtypeOf is directional");
        CHECK(table.findMethod("androidx/appcompat/app/AppCompatActivity",
                               "onCreate", "(Landroid/os/Bundle;)V") !=
                  nullptr,
              "findMethod onCreate");
        CHECK(table.findField("androidx/appcompat/app/AppCompatActivity",
                              "mDelegate") != nullptr ||
                  table.findField("androidx/appcompat/app/AppCompatActivity",
                                  "DEBUG") != nullptr,
              "findField");
        CHECK(!table.mergedREntries().empty(), "merged R entries");
        // Different bytes under the same name are an error naming origins.
        ClassFile mutated = *activity;
        mutated.sha256.fill(0);
        mutated.hasSha256 = true;
        mutated.origin = shareString(
            "elsewhere.jar!AppCompatActivity.class");
        mutated.originDerived = false;
        CHECK(throwsWith([&] { table.addClass(mutated); },
                         "different bytes"),
              "duplicate class with different bytes must throw");
    }

    // 6. android.jar signatures (SKIP when unavailable).
    {
        std::string jar;
        try {
            jar = findAndroidJar("", 26);
        } catch (const std::exception& e) {
            std::printf("SKIP android.jar: %s\n", e.what());
        }
        if (!jar.empty()) {
            std::printf("android.jar=%s\n", jar.c_str());
            Archive platform = readArchive(jar, false);
            BindingTable table;
            table.addArchive(std::move(platform));
            CHECK(table.findClass("android/app/Activity") != nullptr,
                  "android/app/Activity present");
            CHECK(table.findMethod("android/app/Activity", "onCreate",
                                   "(Landroid/os/Bundle;)V") != nullptr,
                  "Activity.onCreate(Bundle)");
            CHECK(table.findMethod("android/app/Activity", "setContentView",
                                   "(I)V") != nullptr,
                  "Activity.setContentView(int)");
            CHECK(table.findMethod("android/app/Activity", "setContentView",
                                   "(Landroid/view/View;)V") != nullptr,
                  "Activity.setContentView(View)");
            CHECK(table.findMethod("android/widget/TextView", "setText",
                                   "(Ljava/lang/CharSequence;)V") != nullptr,
                  "TextView.setText(CharSequence)");
            CHECK(table.findMethod("android/widget/TextView", "getText",
                                   "()Ljava/lang/CharSequence;") != nullptr,
                  "TextView.getText()");
            D8Result r = convertArchivesToDex({platform});
            CHECK(r.stats.convertedClasses == 0 &&
                      r.stats.inputClasses == platform.classes.size(),
                  "platform jar is compile-only");
        }
        CHECK(throwsWith([] { findAndroidJar("/nonexistent/android.jar", 26); },
                         "does not exist"),
              "explicit missing android.jar must throw");
    }

    // 7. Synthetic encoding locks + subset negatives.
    {
        ClassBuilder b;
        auto bytes = b.build("test/Answer", "answer", "()I",
                             {0x10, 42, 0xAC}, 1, 0);  // bipush 42; ireturn
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        CHECK(r.classes.size() == 1 && r.classes[0].methods.size() == 1,
              "synthetic class converts");
        const auto& code = r.classes[0].methods[0].code;
        CHECK(code.size() == 3 && code[0] == 0x0813 && code[1] == 42 &&
                  code[2] == 0x080F,
              "const/16 v8,42; return v8 encoding (%04x %04x %04x)",
              code.size() > 0 ? code[0] : 0, code.size() > 1 ? code[1] : 0,
              code.size() > 2 ? code[2] : 0);
    }
    {
        ClassBuilder b;
        auto bytes = b.build("test/Id", "id", "(I)I",
                             {0x1A, 0xAC}, 1, 1);  // iload_0; ireturn
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto& m = r.classes[0].methods[0];
        CHECK(m.code.size() == 2 && m.code[0] == 0x9801 &&
                  m.code[1] == 0x080F,
              "move v8,v9; return v8 encoding (%04x %04x)",
              m.code.size() > 0 ? m.code[0] : 0,
              m.code.size() > 1 ? m.code[1] : 0);
        CHECK(m.registersSize == 10 && m.insSize == 1, "id layout");
    }
    {
        ClassBuilder b;
        int nat = b.addNameAndType(b.addUtf8("run"), b.addUtf8("()V"));
        int indy = b.addInvokeDynamic(nat);
        auto bytes = b.build("test/Indy", "m", "()V",
                             {0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0,
                              0xB1},
                             1, 0);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        CHECK(throwsWith([&] { convertClassesToDex({cls}); },
                         "test/Indy.m()V"),
              "invokedynamic error names class/method");
        CHECK(throwsWith([&] { convertClassesToDex({cls}); },
                         "invokedynamic"),
              "invokedynamic without BootstrapMethods names the opcode");
        // Excluding it by name converts cleanly (zero classes out).
        D8Options options;
        options.excludedClasses = {"test/Indy"};
        D8Result r = convertClassesToDex({cls}, options);
        CHECK(r.stats.excludedClasses == 1 && r.classes.empty(),
              "named exclusion");
    }
    // invokedynamic desugar fixtures.
    auto findClass = [](const D8Result& r, const std::string& name) {
        for (const auto& cls : r.classes)
            if (cls.binaryName == name) return &cls;
        return static_cast<const aster::dex::DexClass*>(nullptr);
    };
    auto findMethod = [](const aster::dex::DexClass& cls,
                         const std::string& name,
                         const std::string& descriptor) {
        for (const auto& m : cls.methods)
            if (m.name == name && m.descriptor == descriptor) return &m;
        return static_cast<const aster::dex::DexMethod*>(nullptr);
    };
    auto hasFixup = [](const aster::dex::DexMethod& m,
                       const std::string& owner, const std::string& name) {
        for (const auto& f : m.fixups)
            if (f.owner == owner && f.name == name) return true;
        return false;
    };
    auto walkOk = [&](const aster::dex::DexClass& cls) {
        for (const auto& m : cls.methods) {
            std::string why;
            if (!checkDexMethod(cls, m, why)) {
                std::printf("  walk %s.%s%s: %s\n",
                            cls.binaryName.c_str(), m.name.c_str(),
                            m.descriptor.c_str(), why.c_str());
                return false;
            }
        }
        return true;
    };
    {
        // Capturing static lambda: make(I)Ltest/Op; impl is a
        // private static lambda$ method (widened for the synthetic).
        ClassBuilder b;
        int bsm = b.addLambdaBootstrap(6, "test/Host",
                                       "lambda$make$0", "(II)I",
                                       "(I)I");
        int indy = b.addInvokeDynamic(
            bsm, b.addNameAndType(b.addUtf8("apply"),
                                  b.addUtf8("(I)Ltest/Op;")));
        b.extraMethods.push_back(
            {0x100a, "lambda$make$0", "(II)I",
             {0x1A, 0x1B, 0x60, 0xAC}, 2, 2});  // iload_0 iload_1 iadd
        auto bytes = b.build(
            "test/Host", "make", "(I)Ltest/Op;",
            {0x1A, 0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0,
             0xB0},
            1, 1);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        CHECK(r.classes.size() == 2 && r.stats.syntheticClasses == 1 &&
                  r.stats.invokedynamicSites == 1,
              "capturing lambda desugars to one synthetic class");
        const auto* synthetic =
            findClass(r, "test/Host$$ExternalSyntheticLambda0");
        CHECK(synthetic != nullptr, "synthetic lambda class present");
        if (synthetic) {
            CHECK(synthetic->interfaces ==
                      std::vector<std::string>{"test/Op"},
                  "synthetic implements the functional interface");
            CHECK(synthetic->fields.size() == 1 &&
                      synthetic->fields[0].name == "f$0" &&
                      synthetic->fields[0].type == "I",
                  "capture field f$0:I");
            const auto* sam = findMethod(*synthetic, "apply", "(I)I");
            CHECK(sam != nullptr &&
                      hasFixup(*sam, "Ltest/Host;", "lambda$make$0"),
                  "SAM forwards to the impl");
            CHECK(walkOk(*synthetic), "synthetic DEX walk");
        }
        const auto* host = findClass(r, "test/Host");
        const auto* impl =
            host ? findMethod(*host, "lambda$make$0", "(II)I") : nullptr;
        CHECK(impl != nullptr && !(impl->accessFlags & 0x0002) &&
                  (impl->accessFlags & 0x1000),
              "private static impl widened to package synthetic");
        const auto* make =
            host ? findMethod(*host, "make", "(I)Ltest/Op;") : nullptr;
        CHECK(make != nullptr &&
                  hasFixup(*make,
                           "Ltest/Host$$ExternalSyntheticLambda0;",
                           "<init>"),
              "call site constructs the synthetic lambda");
    }
    {
        // Bound private instance method reference (this::lambda$).
        ClassBuilder b;
        int bsm = b.addLambdaBootstrap(7, "test/Host2",
                                       "lambda$new$0", "()V", "()V");
        int indy = b.addInvokeDynamic(
            bsm, b.addNameAndType(
                     b.addUtf8("run"),
                     b.addUtf8("(Ltest/Host2;)Ljava/lang/Runnable;")));
        b.extraMethods.push_back(
            {0x1002, "lambda$new$0", "()V", {0xB1}, 0, 1});
        auto bytes = b.build(
            "test/Host2", "make", "()Ljava/lang/Runnable;",
            {0x2A, 0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0,
             0xB0},
            1, 1, 0x0001);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto* host = findClass(r, "test/Host2");
        const auto* impl =
            host ? findMethod(*host, "lambda$new$0", "()V") : nullptr;
        CHECK(impl != nullptr && !(impl->accessFlags & 0x0002) &&
                  (impl->accessFlags & 0x0010) &&
                  (impl->accessFlags & 0x1000),
              "private instance impl widened to package final synthetic");
        const auto* synthetic =
            findClass(r, "test/Host2$$ExternalSyntheticLambda0");
        const auto* sam =
            synthetic ? findMethod(*synthetic, "run", "()V") : nullptr;
        bool virtualCall = false;
        if (sam)
            for (uint16_t unit : sam->code)
                if ((unit & 0xFF) == 0x74) virtualCall = true;
        CHECK(sam != nullptr && virtualCall &&
                  hasFixup(*sam, "Ltest/Host2;", "lambda$new$0"),
              "SAM invoke-virtuals the widened impl");
        if (synthetic) CHECK(walkOk(*synthetic), "bound lambda walk");
    }
    {
        // Constructor reference Thing::new.
        ClassBuilder b;
        int bsm = b.addLambdaBootstrap(8, "test/Thing", "<init>",
                                       "()V", "()Ltest/Thing;");
        int indy = b.addInvokeDynamic(
            bsm, b.addNameAndType(b.addUtf8("create"),
                                  b.addUtf8("()Ltest/Factory;")));
        auto bytes = b.build(
            "test/Host3", "make", "()Ltest/Factory;",
            {0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0, 0xB0},
            1, 0);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto* synthetic =
            findClass(r, "test/Host3$$ExternalSyntheticLambda0");
        const auto* sam = synthetic
                              ? findMethod(*synthetic, "create",
                                           "()Ltest/Thing;")
                              : nullptr;
        CHECK(sam != nullptr &&
                  hasFixup(*sam, "Ltest/Thing;", "<init>"),
              "constructor reference SAM constructs the target");
        if (synthetic) CHECK(walkOk(*synthetic), "ctor lambda walk");
    }
    {
        // Unbound interface method reference Runnable::run.
        ClassBuilder b;
        int bsm = b.addLambdaBootstrap(9, "java/lang/Runnable", "run",
                                       "()V", "(Ljava/lang/Runnable;)V",
                                       11);
        int indy = b.addInvokeDynamic(
            bsm, b.addNameAndType(b.addUtf8("apply"),
                                  b.addUtf8("()Ltest/Op2;")));
        auto bytes = b.build(
            "test/Host4", "make", "()Ltest/Op2;",
            {0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0, 0xB0},
            1, 0);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto* synthetic =
            findClass(r, "test/Host4$$ExternalSyntheticLambda0");
        const auto* sam =
            synthetic ? findMethod(*synthetic, "apply",
                                   "(Ljava/lang/Runnable;)V")
                      : nullptr;
        bool interfaceCall = false;
        if (sam)
            for (uint16_t unit : sam->code)
                if ((unit & 0xFF) == 0x78) interfaceCall = true;
        CHECK(sam != nullptr && interfaceCall,
              "interface method reference SAM invoke-interfaces");
        if (synthetic) CHECK(walkOk(*synthetic), "interface lambda walk");
    }
    {
        // Boxing/unboxing adaptation: SAM (Integer)Integer, impl (I)I.
        ClassBuilder b;
        int bsm = b.addLambdaBootstrap(
            6, "test/Host5", "twice", "(I)I",
            "(Ljava/lang/Integer;)Ljava/lang/Integer;");
        int indy = b.addInvokeDynamic(
            bsm, b.addNameAndType(b.addUtf8("apply"),
                                  b.addUtf8("()Ltest/Op3;")));
        b.extraMethods.push_back(
            {0x0009, "twice", "(I)I", {0x1A, 0x1A, 0x60, 0xAC}, 2, 1});
        auto bytes = b.build(
            "test/Host5", "make", "()Ltest/Op3;",
            {0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0, 0xB0},
            1, 0);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto* synthetic =
            findClass(r, "test/Host5$$ExternalSyntheticLambda0");
        const auto* sam =
            synthetic ? findMethod(
                            *synthetic, "apply",
                            "(Ljava/lang/Integer;)Ljava/lang/Integer;")
                      : nullptr;
        CHECK(sam != nullptr &&
                  hasFixup(*sam, "Ljava/lang/Integer;", "intValue") &&
                  hasFixup(*sam, "Ljava/lang/Integer;", "valueOf"),
              "SAM unboxes the argument and boxes the result");
        if (synthetic) CHECK(walkOk(*synthetic), "boxing lambda walk");
    }
    {
        // Super-method reference: routes through a host accessor
        // issuing invoke-super.
        ClassBuilder b;
        int bsm = b.addLambdaBootstrap(7, "test/Base", "m", "()V",
                                       "()V");
        int indy = b.addInvokeDynamic(
            bsm, b.addNameAndType(
                     b.addUtf8("run"),
                     b.addUtf8("(Ltest/Host6;)Ljava/lang/Runnable;")));
        auto bytes = b.build(
            "test/Host6", "make", "()Ljava/lang/Runnable;",
            {0x2A, 0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0,
             0xB0},
            1, 1, 0x0001, "test/Base");
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto* host = findClass(r, "test/Host6");
        const auto* accessor =
            host ? findMethod(*host, "access$lambda$0",
                              "(Ltest/Host6;)V")
                 : nullptr;
        bool superCall = false;
        if (accessor)
            for (uint16_t unit : accessor->code)
                if ((unit & 0xFF) == 0x75) superCall = true;
        CHECK(accessor != nullptr && superCall &&
                  hasFixup(*accessor, "Ltest/Base;", "m"),
              "super impl routes through host accessor invoke-super");
        const auto* synthetic =
            findClass(r, "test/Host6$$ExternalSyntheticLambda0");
        const auto* sam =
            synthetic ? findMethod(*synthetic, "run", "()V") : nullptr;
        CHECK(sam != nullptr &&
                  hasFixup(*sam, "Ltest/Host6;", "access$lambda$0"),
              "SAM calls the host accessor");
        if (host) CHECK(walkOk(*host), "accessor host walk");
        if (synthetic) CHECK(walkOk(*synthetic), "super lambda walk");
    }
    {
        // String concat with recipe + constant.
        ClassBuilder b;
        int factory = b.addMethodHandle(
            6, b.addMethodRef(
                   "java/lang/invoke/StringConcatFactory",
                   "makeConcatWithConstants",
                   "(Ljava/lang/invoke/MethodHandles$Lookup;"
                   "Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                   "Ljava/lang/String;[Ljava/lang/Object;)"
                   "Ljava/lang/invoke/CallSite;"));
        std::string recipe = "hi \x01 n=\x01 const=\x02";
        b.bootstrapMethods.push_back(
            {factory, {b.addString(recipe), b.addString("x")}});
        int indy = b.addInvokeDynamic(
            0, b.addNameAndType(
                   b.addUtf8("makeConcatWithConstants"),
                   b.addUtf8("(Ljava/lang/String;I)Ljava/lang/String;")));
        auto bytes = b.build(
            "test/Concat", "greet",
            "(Ljava/lang/String;I)Ljava/lang/String;",
            {0x2A, 0x1B, 0xBA, uint8_t(indy >> 8), uint8_t(indy), 0,
             0, 0xB0},
            2, 2);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        CHECK(r.classes.size() == 1 && r.stats.syntheticClasses == 0 &&
                  r.stats.invokedynamicSites == 1,
              "string concat desugars inline, no synthetic class");
        const auto* host = findClass(r, "test/Concat");
        const auto* greet =
            host ? findMethod(*host, "greet",
                              "(Ljava/lang/String;I)Ljava/lang/String;")
                 : nullptr;
        bool appendString = false, appendInt = false, toString = false;
        if (greet)
            for (const auto& f : greet->fixups) {
                if (f.owner != "Ljava/lang/StringBuilder;") continue;
                if (f.name == "append" &&
                    f.descriptor ==
                        "(Ljava/lang/String;)Ljava/lang/StringBuilder;")
                    appendString = true;
                if (f.name == "append" &&
                    f.descriptor == "(I)Ljava/lang/StringBuilder;")
                    appendInt = true;
                if (f.name == "toString") toString = true;
            }
        CHECK(greet != nullptr && appendString && appendInt && toString,
              "concat emits StringBuilder append chain + toString");
        if (host) CHECK(walkOk(*host), "concat host walk");
    }
    {
        // Unknown bootstrap: named error, never a silent drop.
        ClassBuilder b;
        int boot = b.addMethodHandle(
            6, b.addMethodRef("test/Boot", "boot",
                              "()Ljava/lang/invoke/CallSite;"));
        b.bootstrapMethods.push_back({boot, {}});
        int indy = b.addInvokeDynamic(
            0, b.addNameAndType(b.addUtf8("run"),
                                b.addUtf8("()Ljava/lang/Runnable;")));
        auto bytes = b.build(
            "test/UnknownBoot", "m", "()Ljava/lang/Runnable;",
            {0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0, 0xB0},
            1, 0);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        CHECK(throwsWith([&] { convertClassesToDex({cls}); },
                         "test/Boot.boot"),
              "unknown bootstrap error names the bootstrap");
        CHECK(throwsWith([&] { convertClassesToDex({cls}); },
                         "outside the D8 subset"),
              "unknown bootstrap is outside the subset");
    }
    {
        // Serializable lambda (altMetafactory FLAG_SERIALIZABLE):
        // named error.
        ClassBuilder b;
        int alt = b.addMethodHandle(
            6, b.addMethodRef(
                   "java/lang/invoke/LambdaMetafactory",
                   "altMetafactory",
                   "(Ljava/lang/invoke/MethodHandles$Lookup;"
                   "Ljava/lang/String;Ljava/lang/invoke/MethodType;"
                   "[Ljava/lang/Object;)Ljava/lang/invoke/CallSite;"));
        int impl = b.addMethodHandle(
            6, b.addMethodRef("test/Ser", "lambda$m$0", "()V"));
        b.bootstrapMethods.push_back(
            {alt,
             {b.addMethodType("()V"), impl, b.addMethodType("()V"),
              b.addInt(1)}});
        int indy = b.addInvokeDynamic(
            0, b.addNameAndType(b.addUtf8("run"),
                                b.addUtf8("()Ljava/lang/Runnable;")));
        b.extraMethods.push_back(
            {0x100a, "lambda$m$0", "()V", {0xB1}, 0, 0});
        auto bytes = b.build(
            "test/Ser", "m", "()Ljava/lang/Runnable;",
            {0xBA, uint8_t(indy >> 8), uint8_t(indy), 0, 0, 0xB0},
            1, 0);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        CHECK(throwsWith([&] { convertClassesToDex({cls}); },
                         "serializable lambda"),
              "serializable lambda is a named error");
    }
    {
        // Synchronized methods: DEX ACC_SYNCHRONIZED (0x20) is
        // native-only; a non-native synchronized method must
        // become declared-synchronized (0x20000) with an explicit
        // monitor-enter / monitor-exit pair and a catch-all
        // handler that releases the lock on abrupt exit (the D8
        // shape). Regression for the all-dependencies package:
        // 33 such methods shipped with the bare JVM flag and no
        // monitor code, so the lock was silently lost.
        ClassBuilder b;
        b.extraMethods.push_back(
            {0x0029, "two", "()I", {0x05, 0xAC}, 1, 0});
        auto bytes = b.build("test/Sync", "inc", "()I",
                             {0x04, 0xAC}, 1, 1, 0x0021);
        ClassFile cls = parseClassFile(bytes, "synthetic");
        D8Result r = convertClassesToDex({cls});
        const auto* host = findClass(r, "test/Sync");
        auto countOp = [](const aster::dex::DexMethod& m, uint8_t op) {
            int n = 0;
            uint32_t addr = 0;
            while (addr < m.code.size()) {
                uint16_t unit = m.code[addr];
                if (unit == 0x0100) { addr += 4 + 2u * m.code[addr + 1]; continue; }
                if (unit == 0x0200) { addr += 2 + 4u * m.code[addr + 1]; continue; }
                if (unit == 0x0300) {
                    uint32_t w = m.code[addr + 1];
                    uint32_t sz = m.code[addr + 2] |
                                  (uint32_t(m.code[addr + 3]) << 16);
                    addr += 4 + (sz * w + 1) / 2;
                    continue;
                }
                if ((unit & 0xFF) == op) ++n;
                int len = dexInstrLength(unit);
                if (len < 0) break;
                addr += uint32_t(len);
            }
            return n;
        };
        for (const char* name : {"inc", "two"}) {
            const auto* m =
                host ? findMethod(*host, name, "()I") : nullptr;
            CHECK(m != nullptr && !(m->accessFlags & 0x0020) &&
                      (m->accessFlags & 0x20000),
                  "synchronized %s is declared-synchronized, "
                  "not bare ACC_SYNCHRONIZED",
                  name);
            CHECK(m != nullptr && countOp(*m, 0x1d) == 1 &&
                      countOp(*m, 0x1e) >= 2,
                  "synchronized %s emits monitor-enter and "
                  "monitor-exit on return + abrupt paths",
                  name);
            CHECK(m != nullptr && m->tries.size() == 1 &&
                      m->tries[0].catchAllAddress.has_value(),
                  "synchronized %s has a catch-all lock-release "
                  "handler",
                  name);
        }
        if (host) CHECK(walkOk(*host), "synchronized host walk");
    }
    {
        ClassBuilder b;
        auto bytes = b.build("test/Jsr", "m", "()V",
                             {0xA8, 0, 3, 0xB1}, 1, 0);  // jsr +3; return
        ClassFile cls = parseClassFile(bytes, "synthetic");
        CHECK(throwsWith([&] { convertClassesToDex({cls}); }, "jsr"),
              "jsr is outside the subset");
    }

    std::printf("%s checks=%d failures=%d\n",
                failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
