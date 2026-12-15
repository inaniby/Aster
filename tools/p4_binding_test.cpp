// P4 binding + D8 subset test. Run via tools/check-p4-binding.sh.
// Asserts the measured 48-archive baseline (3,591 classes / 30,761
// methods / 29,016 with Code), full conversion of the 3,583
// non-excluded classes, structural DEX validity of every converted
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
    int addInvokeDynamic(int nat) {
        cp.push_back({18, 0, 0, uint8_t(nat >> 8), uint8_t(nat)});
        return int(cp.size()) - 1;
    }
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
    // One public static method with the given code.
    std::vector<uint8_t> build(const std::string& className,
                               const std::string& methodName,
                               const std::string& descriptor,
                               const std::vector<uint8_t>& code,
                               int maxStack, int maxLocals) {
        int thisClass = addClass(addUtf8(className));
        int superClass = addClass(addUtf8("java/lang/Object"));
        int nameIndex = addUtf8(methodName);
        int descIndex = addUtf8(descriptor);
        int codeIndex = addUtf8("Code");
        std::vector<uint8_t> out{0xCA, 0xFE, 0xBA, 0xBE, 0, 0, 0, 52};
        u2(out, int(cp.size()));
        for (size_t i = 1; i < cp.size(); ++i)
            out.insert(out.end(), cp[i].begin(), cp[i].end());
        u2(out, 0x0021);  // public super
        u2(out, thisClass);
        u2(out, superClass);
        u2(out, 0);  // interfaces
        u2(out, 0);  // fields
        u2(out, 1);  // methods
        u2(out, 0x0009);  // public static
        u2(out, nameIndex);
        u2(out, descIndex);
        u2(out, 1);  // attributes
        u2(out, codeIndex);
        u4(out, uint32_t(2 + 2 + 4 + code.size() + 2 + 2));
        u2(out, maxStack);
        u2(out, maxLocals);
        u4(out, uint32_t(code.size()));
        out.insert(out.end(), code.begin(), code.end());
        u2(out, 0);  // exceptions
        u2(out, 0);  // code attributes
        u2(out, 0);  // class attributes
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
    CHECK(converted.stats.convertedClasses == 3583,
          "converted classes %u != 3583", converted.stats.convertedClasses);
    CHECK(converted.stats.excludedClasses == 8, "excluded classes");
    CHECK(converted.stats.convertedMethods +
                  converted.stats.excludedMethods ==
              converted.stats.inputMethods,
          "converted+excluded methods != input");
    {
        std::set<std::string> excluded(converted.excludedClassNames.begin(),
                                       converted.excludedClassNames.end());
        std::vector<std::string> expected = defaultInvokedynamicExclusions();
        CHECK(expected.size() == 8, "default exclusions != 8");
        CHECK(excluded ==
                  std::set<std::string>(expected.begin(), expected.end()),
              "excluded class set != the 8 invokedynamic classes");
        for (const std::string& name : expected)
            std::printf("excluded %s\n", name.c_str());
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
    CHECK(walked == converted.stats.convertedMethods, "walked count");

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
        mutated.sha256 = "0000";
        mutated.origin = "elsewhere.jar!AppCompatActivity.class";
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
              "invokedynamic error names the opcode");
        // Excluding it by name converts cleanly (zero classes out).
        D8Options options;
        options.excludedClasses = {"test/Indy"};
        D8Result r = convertClassesToDex({cls}, options);
        CHECK(r.stats.excludedClasses == 1 && r.classes.empty(),
              "named exclusion");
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
