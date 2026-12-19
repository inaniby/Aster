// P4 backend-dex suite: carrier inventory for both carriers
// （安卓窗口 / 安卓原生窗口）, deterministic emission, header magic,
// independently recomputed checksum/signature, class_defs contents,
// multidex partitioning under a small reference limit, and model
// errors. The DEX parsing and hashing below are written for this
// test and share no code with the emitter.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "backend-dex/carrier.h"
#include "backend-dex/peer.h"
#include "backend-dex/dex_emit.h"

using namespace aster::dex;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            ++g_failures;                                               \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg);    \
        }                                                               \
    } while (0)

// ---- independent hash implementations -------------------------------
static uint32_t testAdler32(const uint8_t* data, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

static std::array<uint8_t, 20> testSha1(const uint8_t* data, size_t size) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u,
                     0xC3D2E1F0u};
    std::vector<uint8_t> msg(data, data + size);
    uint64_t bits = static_cast<uint64_t>(size) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i)
        msg.push_back(static_cast<uint8_t>(bits >> (i * 8)));
    auto rol = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(msg[chunk + 4 * i]) << 24) |
                   (uint32_t(msg[chunk + 4 * i + 1]) << 16) |
                   (uint32_t(msg[chunk + 4 * i + 2]) << 8) |
                   uint32_t(msg[chunk + 4 * i + 3]);
        for (int i = 16; i < 80; ++i)
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j)
            out[4 * i + j] = static_cast<uint8_t>(h[i] >> (24 - 8 * j));
    return out;
}

// ---- minimal DEX reader ---------------------------------------------
static uint32_t rd32(const std::vector<uint8_t>& b, size_t off) {
    return uint32_t(b[off]) | (uint32_t(b[off + 1]) << 8) |
           (uint32_t(b[off + 2]) << 16) | (uint32_t(b[off + 3]) << 24);
}

static std::string dexString(const std::vector<uint8_t>& b, uint32_t idx) {
    uint32_t stringIdsOff = rd32(b, 60);
    uint32_t dataOff = rd32(b, stringIdsOff + 4 * idx);
    size_t p = dataOff;
    while (b[p] & 0x80) ++p;  // utf16 size uleb128
    ++p;
    std::string out;
    while (b[p]) out += static_cast<char>(b[p++]);
    return out;
}
static std::string dexType(const std::vector<uint8_t>& b, uint32_t idx) {
    uint32_t typeIdsOff = rd32(b, 68);
    return dexString(b, rd32(b, typeIdsOff + 4 * idx));
}

static void checkDexBytes(const DexFile& file, const char* what) {
    const std::vector<uint8_t>& b = file.bytes;
    CHECK(b.size() > 0x70, what);
    CHECK(std::memcmp(b.data(), "dex\n038\0", 8) == 0, "magic dex 038");
    CHECK(rd32(b, 32) == b.size(), "file_size matches");
    CHECK(rd32(b, 36) == 0x70, "header_size 0x70");
    CHECK(rd32(b, 40) == 0x12345678u, "endian tag");
    CHECK(rd32(b, 8) == testAdler32(b.data() + 12, b.size() - 12),
          "checksum recomputed");
    std::array<uint8_t, 20> sig = testSha1(b.data() + 32, b.size() - 32);
    CHECK(std::memcmp(b.data() + 12, sig.data(), 20) == 0,
          "signature recomputed");
    // Header table counts agree with the emitter's own accounting.
    CHECK(rd32(b, 56) == file.refs.strings, "string count");
    CHECK(rd32(b, 64) == file.refs.types, "type count");
    CHECK(rd32(b, 72) == file.refs.protos, "proto count");
    CHECK(rd32(b, 80) == file.refs.fields, "field count");
    CHECK(rd32(b, 88) == file.refs.methods, "method count");
    CHECK(rd32(b, 96) == file.refs.classes, "class count");
    CHECK(rd32(b, 96) == file.classNames.size(), "classNames size");
    // Map list is present and sorted by offset (DEX spec; the
    // independent verifier caught type-code order in integration).
    uint32_t mapOff = rd32(b, 52);
    CHECK(mapOff > 0 && mapOff < b.size(), "map offset in file");
    uint32_t mapSize = rd32(b, mapOff);
    uint32_t prev = 0;
    bool sorted = true;
    for (uint32_t i = 0; i < mapSize; ++i) {
        uint32_t off = rd32(b, mapOff + 4 + 12 * i + 8);
        if (i && off <= prev) sorted = false;
        prev = off;
    }
    CHECK(sorted, "map entries sorted by offset");
}

static const DexMethod* findMethod(const DexClass& cls,
                                   const std::string& name,
                                   const std::string& descriptor) {
    for (const DexMethod& m : cls.methods)
        if (m.name == name && m.descriptor == descriptor) return &m;
    return nullptr;
}

static std::vector<std::string> fixupNames(const DexMethod& m) {
    std::vector<std::string> names;
    for (const DexRefFixup& f : m.fixups) names.push_back(f.name);
    return names;
}

static void checkCarrier(bool nativeWindow) {
    CarrierOptions options;
    options.packageName = "com.example.greeting";
    options.soName = "greeting";
    options.carrierKind =
        nativeWindow ? aster::CarrierKind::NativeActivity
                     : aster::CarrierKind::Activity;
    options.includeReceiver = true;
    std::vector<DexClass> classes = buildCarrierClasses(options);
    CHECK(classes.size() == 2, "activity + receiver");
    const DexClass& activity = classes[0];
    const DexClass& receiver = classes[1];
    CHECK(activity.binaryName == "com/example/greeting/TieDirectActivity",
          "activity binary name");
    CHECK(activity.superName == (nativeWindow ? "android/app/NativeActivity"
                                              : "android/app/Activity"),
          "activity superclass");
    CHECK(receiver.binaryName == "com/example/greeting/TieDirectReceiver",
          "receiver binary name");
    CHECK(receiver.superName == "android/content/BroadcastReceiver",
          "receiver superclass");
    CHECK(activity.fields.size() == 1 &&
              activity.fields[0].name == "mNativeHandle" &&
              activity.fields[0].type == "J" &&
              activity.fields[0].accessFlags == 0x0002,
          "mNativeHandle private J");

    struct Expected {
        const char* name;
        const char* descriptor;
    };
    const Expected expected[] = {
        {"<init>", "()V"},
        {"onCreate", "(Landroid/os/Bundle;)V"},
        {"onStart", "()V"},
        {"onDestroy", "()V"},
        {"dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z"},
        {"dispatchKeyEvent", "(Landroid/view/KeyEvent;)Z"},
        {"onRequestPermissionsResult", "(I[Ljava/lang/String;[I)V"},
        {"onActivityResult", "(IILandroid/content/Intent;)V"},
        {"nr", "()V"},
        {"n0", "(Landroid/app/Activity;)V"},
        {"n1", "(J)V"},
        {"n2", "(Landroid/app/Activity;)V"},
        {"n3", "(JLandroid/view/MotionEvent;)Z"},
        {"n4", "(JLandroid/view/KeyEvent;)Z"},
        {"n5", "(JI[Ljava/lang/String;[I)V"},
        {"n6", "(JIILandroid/content/Intent;)V"},
        {"run", "()V"},
        {"doFrame", "(J)V"},
        {"n7", "(JIJ)V"},
        {"n9", "()V"},
        {"na", "(J)V"},
        {"onResume", "()V"},
        {"onPause", "()V"},
        {"onStop", "()V"},
        {"onRestart", "()V"},
        {"onBackPressed", "()V"},
        {"onConfigurationChanged",
         "(Landroid/content/res/Configuration;)V"},
        {"onCreateOptionsMenu", "(Landroid/view/Menu;)Z"},
        {"onOptionsItemSelected", "(Landroid/view/MenuItem;)Z"},
        {"nb", "(J)V"},
        {"nc", "(J)V"},
        {"nd", "(J)V"},
        {"ne", "(J)V"},
        {"nf", "(J)Z"},
        {"ng",
         "(JLandroid/content/res/Configuration;)V"},
        {"nh", "(JLandroid/view/Menu;)Z"},
        {"ni",
         "(JLandroid/view/MenuItem;)Z"},
        {"onInit", "()V"},
        {"nj", "(J)V"},
    };
    CHECK(activity.methods.size() == 39, "activity method count");
    // nr (RegisterNatives bootstrap) runs in onCreate after
    // loadLibrary and before n0, on either carrier.
    const DexMethod* onCreate =
        findMethod(activity, "onCreate", "(Landroid/os/Bundle;)V");
    CHECK(onCreate != nullptr, "onCreate present");
    if (onCreate) {
        std::vector<std::string> names = fixupNames(*onCreate);
        size_t nrAt = names.size(), n0At = names.size();
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i] == "nr") nrAt = i;
            if (names[i] == "n0") n0At = i;
        }
        CHECK(nrAt < n0At, "onCreate calls nr before n0");
    }
    // P5c HAL: Runnable (Handler.post wake-up) + Choreographer
    // frame callback (安卓窗口 presentation), in that order.
    CHECK(activity.interfaces.size() == 2 &&
              activity.interfaces[0] == "java/lang/Runnable" &&
              activity.interfaces[1] ==
                  "android/view/Choreographer$FrameCallback",
          "activity interfaces");
    const DexMethod* run = findMethod(activity, "run", "()V");
    CHECK(run && fixupNames(*run) ==
                     std::vector<std::string>({"n9"}),
          "run forwards to n9");
    const DexMethod* doFrame = findMethod(activity, "doFrame", "(J)V");
    CHECK(doFrame && fixupNames(*doFrame) ==
                         std::vector<std::string>({"na"}),
          "doFrame forwards to na");
    CHECK(doFrame && doFrame->registersSize == 3 &&
              doFrame->insSize == 3 && doFrame->outsSize == 2,
          "doFrame registers");
    for (const Expected& e : expected)
        CHECK(findMethod(activity, e.name, e.descriptor) != nullptr,
              e.name);
    CHECK(receiver.methods.size() == 3, "receiver method count");
    CHECK(findMethod(receiver, "<init>", "()V") != nullptr, "receiver init");
    CHECK(findMethod(receiver, "onReceive",
                     "(Landroid/content/Context;Landroid/content/"
                     "Intent;)V") != nullptr,
          "receiver onReceive");
    // Runtime contract: action String extracted via Intent.getAction
    // in onReceive (R7 signature check caught the Context form).
    CHECK(findMethod(receiver, "n8",
                     "(JLjava/lang/String;Landroid/content/Intent;)V") !=
              nullptr,
          "receiver n8");

    // Native declarations are private static native with no code.
    const DexMethod* native = findMethod(activity, "n7",
                                         "(JIJ)V");
    CHECK(native && native->accessFlags == (0x0002 | 0x0008 | 0x0100) &&
              native->code.empty(),
          "native declaration shape");

    // onCreate call order per carrier.
    const DexMethod* onCreate =
        findMethod(activity, "onCreate", "(Landroid/os/Bundle;)V");
    std::vector<std::string> names = fixupNames(*onCreate);
    if (!nativeWindow) {
        CHECK(names == std::vector<std::string>(
                           {"greeting", "loadLibrary", "onCreate",
                            "onInit", "n0"}),
              "安卓窗口 onCreate order");
        CHECK(onCreate->registersSize == 3 && onCreate->insSize == 2 &&
                  onCreate->outsSize == 2,
              "安卓窗口 onCreate registers");
    } else {
        CHECK(names == std::vector<std::string>(
                           {"onCreate", "getWindow", "takeSurface",
                            "takeInputQueue", "greeting", "loadLibrary",
                            "onInit", "n0"}),
              "安卓原生窗口 onCreate order");
        CHECK(onCreate->registersSize == 4 && onCreate->insSize == 2 &&
                  onCreate->outsSize == 2,
              "安卓原生窗口 onCreate registers");
    }

    // dispatch: iget-wide, native, move-result, if-nez to return
    // (handled); unhandled falls through to super (2026-12-15:
    // the old layout returned unhandled and super-dispatched
    // handled, inverting the default-event chain).
    const DexMethod* dispatch = findMethod(
        activity, "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z");
    CHECK(dispatch->registersSize == 5 && dispatch->insSize == 2 &&
              dispatch->outsSize == 3,
          "dispatch registers");
    CHECK((dispatch->code[0] & 0xFF) == 0x53, "dispatch iget-wide");
    CHECK((dispatch->code[2] & 0xFF) == 0x71, "dispatch invoke-static");
    CHECK((dispatch->code[5] & 0xFF) == 0x0A, "dispatch move-result");
    CHECK((dispatch->code[6] & 0xFF) == 0x39, "dispatch if-nez");
    CHECK(dispatch->code[7] == 6, "dispatch handled branches to return");
    CHECK((dispatch->code[8] & 0xFF) == 0x6F, "dispatch invoke-super");
    CHECK((dispatch->code[11] & 0xFF) == 0x0A, "dispatch super result");
    CHECK((dispatch->code[12] & 0xFF) == 0x0F, "dispatch return");

    // Emission: deterministic, header sound, only carrier classes.
    DexFile first = emitDexFile(classes);
    DexFile second = emitDexFile(classes);
    CHECK(first.bytes == second.bytes, "deterministic emission");
    checkDexBytes(first, "carrier dex");
    CHECK(first.classNames ==
              std::vector<std::string>(
                  {"com/example/greeting/TieDirectActivity",
                   "com/example/greeting/TieDirectReceiver"}),
          "class_defs only carriers");
    DexRefCounts counted = countDexRefs(classes);
    CHECK(counted.strings == first.refs.strings &&
              counted.types == first.refs.types &&
              counted.protos == first.refs.protos &&
              counted.fields == first.refs.fields &&
              counted.methods == first.refs.methods &&
              counted.classes == first.refs.classes,
          "countDexRefs matches emission");
    // class_defs superclass resolves through the tables.
    uint32_t classDefsOff = rd32(first.bytes, 100);
    CHECK(dexType(first.bytes, rd32(first.bytes, classDefsOff)) ==
              "Lcom/example/greeting/TieDirectActivity;",
          "class_def[0] class");
    CHECK(dexType(first.bytes, rd32(first.bytes, classDefsOff + 8)) ==
              (nativeWindow ? "Landroid/app/NativeActivity;"
                            : "Landroid/app/Activity;"),
          "class_def[0] superclass");
    CHECK(rd32(first.bytes, classDefsOff + 24) != 0, "class_data present");
}

static DexClass syntheticClass(int index, int methodCount) {
    DexClass cls;
    cls.binaryName = "com/x/C" + std::to_string(index);
    cls.superName = "java/lang/Object";
    for (int j = 0; j < methodCount; ++j) {
        DexMethod m;
        m.name = "m" + std::to_string(index) + "_" + std::to_string(j);
        m.descriptor = "()V";
        m.accessFlags = 0x0001;
        m.registersSize = 1;
        m.insSize = 1;
        m.outsSize = 0;
        m.code = {0x000E};  // return-void
        cls.methods.push_back(m);
    }
    return cls;
}

template <typename F>
static bool throwsError(F&& f) {
    try {
        f();
    } catch (const aster::Error&) {
        return true;
    }
    return false;
}

int main() {
    checkCarrier(false);  // 安卓窗口
    checkCarrier(true);   // 安卓原生窗口

    // Receiver omitted by default; greeting dex has one class.
    {
        CarrierOptions options;
        options.packageName = "com.example.greeting";
        options.soName = "greeting";
        std::vector<DexClass> classes = buildCarrierClasses(options);
        CHECK(classes.size() == 1, "no receiver by default");
        DexFile file = emitDexFile(classes);
        checkDexBytes(file, "greeting dex");
        CHECK(file.classNames.size() == 1, "greeting one class_def");
    }

    // JNI export names and escaping.
    CHECK(jniExportName("com.example.greeting", "TieDirectActivity",
                        "n1") ==
              "Java_com_example_greeting_TieDirectActivity_n1",
          "jni name plain");
    CHECK(jniExportName("com.example.my_app", "Outer$Inner", "a_b") ==
              "Java_com_example_my_1app_Outer_00024Inner_a_1b",
          "jni name escapes");
    CHECK(jniExportName("com.example", "C", "\xE4\xB8\xAD") ==
              "Java_com_example_C__04e2d",
          "jni name non-ascii");
    CHECK(jniExportName("", "C", "m") == "Java_C_m", "jni name no package");

    // Multidex: synthetic overflow under a small limit.
    {
        CarrierOptions options;
        options.packageName = "com.example.greeting";
        options.soName = "greeting";
        options.includeReceiver = true;
        std::vector<DexClass> classes = buildCarrierClasses(options);
        for (int i = 0; i < 30; ++i) classes.push_back(syntheticClass(i, 5));
        // Carrier alone (36 methods with the default-event
        // surface) needs >40 method refs; 64 still forces the
        // 30 synthetic classes to split.
        const uint32_t kLimit = 64;
        std::vector<std::vector<DexClass>> groups = partitionDexClasses(
            classes, {"com/example/greeting/TieDirectActivity"}, kLimit);
        CHECK(groups.size() > 1, "multidex splits");
        size_t total = 0;
        bool carrierInMain = false;
        for (size_t g = 0; g < groups.size(); ++g) {
            total += groups[g].size();
            DexRefCounts refs = countDexRefs(groups[g]);
            CHECK(refs.types <= kLimit && refs.protos <= kLimit &&
                      refs.fields <= kLimit && refs.methods <= kLimit,
                  "group within limit");
            if (g == 0)
                for (const DexClass& cls : groups[g])
                    if (cls.binaryName ==
                        "com/example/greeting/TieDirectActivity")
                        carrierInMain = true;
        }
        CHECK(total == classes.size(), "multidex keeps every class");
        CHECK(carrierInMain, "carrier in main dex");
        // Deterministic partition.
        std::vector<std::vector<DexClass>> again = partitionDexClasses(
            classes, {"com/example/greeting/TieDirectActivity"}, kLimit);
        bool same = again.size() == groups.size();
        for (size_t g = 0; same && g < groups.size(); ++g) {
            same = again[g].size() == groups[g].size();
            for (size_t i = 0; same && i < groups[g].size(); ++i)
                same = again[g][i].binaryName == groups[g][i].binaryName;
        }
        CHECK(same, "multidex deterministic");
        // Emitted files line up with the groups.
        std::vector<DexFile> files = emitDexFiles(
            classes, {"com/example/greeting/TieDirectActivity"}, kLimit);
        CHECK(files.size() == groups.size(), "emitDexFiles count");
        for (const DexFile& file : files) checkDexBytes(file, "multidex dex");
        bool mainHasCarrier = false;
        for (const std::string& name : files[0].classNames)
            if (name == "com/example/greeting/TieDirectActivity")
                mainHasCarrier = true;
        CHECK(mainHasCarrier, "classes.dex contains carrier");
    }

    // Single class over the limit, and forced main set over the limit.
    {
        std::vector<DexClass> big{syntheticClass(0, 50)};
        CHECK(throwsError([&] { partitionDexClasses(big, {}, 40); }),
              "single class over limit throws");
        CarrierOptions options;
        options.packageName = "com.example.greeting";
        options.soName = "greeting";
        options.includeReceiver = true;
        std::vector<DexClass> carriers = buildCarrierClasses(options);
        DexRefCounts activityRefs = countDexRefs({carriers[0]});
        DexRefCounts receiverRefs = countDexRefs({carriers[1]});
        DexRefCounts bothRefs = countDexRefs(carriers);
        uint32_t limit = std::max(activityRefs.methods, receiverRefs.methods);
        CHECK(bothRefs.methods > limit, "main set setup exceeds");
        CHECK(throwsError([&] {
                  partitionDexClasses(
                      carriers,
                      {"com/example/greeting/TieDirectActivity",
                       "com/example/greeting/TieDirectReceiver"},
                      limit);
              }),
              "main set over limit throws");
        CHECK(throwsError([&] {
                  partitionDexClasses(carriers, {"com/example/Missing"}, 100);
              }),
              "missing main class throws");
    }

    // Rich model: annotations (class/field/method/parameter),
    // annotation default, static values, try/catch, debug info,
    // string/type fixups. Emission must stay consistent with counts.
    {
        DexClass ann;
        ann.binaryName = "com/x/Mark";
        ann.superName = "java/lang/Object";
        ann.interfaces = {"java/lang/annotation/Annotation"};
        ann.accessFlags = 0x0601;  // public abstract interface
        DexMethod value;
        value.name = "value";
        value.descriptor = "()I";
        value.accessFlags = 0x0401;  // public abstract
        value.annotationDefault = DexValue::integerValue(DexValue::Kind::Int, 7);
        ann.methods.push_back(value);

        DexClass rich;
        rich.binaryName = "com/x/Rich";
        rich.superName = "java/lang/Object";
        rich.sourceFile = "Rich.t";
        DexAnnotation classAnn;
        classAnn.type = "Lcom/x/Mark;";
        classAnn.elements.emplace_back(
            "value", DexValue::integerValue(DexValue::Kind::Int, 42));
        classAnn.elements.emplace_back("label", DexValue::string("hi"));
        rich.annotations.push_back(classAnn);
        DexField constant;
        constant.name = "ANSWER";
        constant.type = "I";
        constant.accessFlags = 0x0019;  // public static final
        constant.constantValue =
            DexValue::integerValue(DexValue::Kind::Int, 42);
        rich.fields.push_back(constant);
        DexField text;
        text.name = "GREETING";
        text.type = "Ljava/lang/String;";
        text.accessFlags = 0x0019;
        text.constantValue = DexValue::string("hello");
        rich.fields.push_back(text);
        DexMethod run;
        run.name = "run";
        run.descriptor = "(Ljava/lang/String;)V";
        run.accessFlags = 0x0001;
        run.registersSize = 3;
        run.insSize = 2;
        run.outsSize = 1;
        // const-string/jumbo v0, "hello"; return-void; handler: return-void
        run.code = {0x001B, 0, 0, 0x000E, 0x000E};
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::String;
        fixup.codeUnitOffset = 1;
        fixup.name = "hello";
        run.fixups.push_back(fixup);
        DexTry attempt;
        attempt.startAddress = 0;
        attempt.endAddress = 4;
        attempt.handlers.emplace_back("Ljava/lang/Exception;", 4);
        run.tries.push_back(attempt);
        run.debugPositions = {{0, 10}, {3, 11}};
        DexAnnotation methodAnn;
        methodAnn.type = "Lcom/x/Mark;";
        run.annotations.push_back(methodAnn);
        DexAnnotation paramAnn;
        paramAnn.type = "Lcom/x/Mark;";
        run.parameterAnnotations = {{paramAnn}};
        rich.methods.push_back(run);

        std::vector<DexClass> classes{ann, rich};
        DexFile file = emitDexFile(classes);
        checkDexBytes(file, "rich dex");
        DexRefCounts counted = countDexRefs(classes);
        CHECK(counted.methods == file.refs.methods &&
                  counted.types == file.refs.types &&
                  counted.strings == file.refs.strings,
              "rich count matches");
        CHECK(emitDexFile(classes).bytes == file.bytes,
              "rich deterministic");
        // Rich class_def carries annotations + static values.
        uint32_t classDefsOff = rd32(file.bytes, 100);
        bool sawRich = false;
        for (uint32_t i = 0; i < rd32(file.bytes, 96); ++i) {
            uint32_t at = classDefsOff + 32 * i;
            if (dexType(file.bytes, rd32(file.bytes, at)) == "Lcom/x/Rich;") {
                sawRich = true;
                CHECK(rd32(file.bytes, at + 20) != 0,
                      "rich annotations directory");
                CHECK(rd32(file.bytes, at + 28) != 0,
                      "rich static values");
            }
            if (dexType(file.bytes, rd32(file.bytes, at)) == "Lcom/x/Mark;")
                CHECK(rd32(file.bytes, at + 20) != 0,
                      "annotation default directory");
        }
        CHECK(sawRich, "rich class present");
    }


    // P7a peer class: true superclass, mNativeHandle, Java field,
    // lifecycle methods (release/finalize/nativeRelease), native
    // forwarding declarations; emission stays sound.
    {
        PeerSpec spec;
        spec.binaryName = "com/example/peer/PCounter";
        spec.superBinary = "android/os/Handler";
        spec.interfaces = {"java/lang/Runnable"};
        spec.fields.push_back({"javaValue", "I", 0x0002, std::nullopt});
        spec.nativeMethods.push_back(
            {"\xE5\xA2\x9E\xE5\x8A\xA0", "(I)I", 0x0001, false});
        spec.nativeMethods.push_back(
            {"nativeGet\xE5\x80\xBC", "()I", 0x0001, false});
        DexClass peer = buildPeerClass(spec);
        CHECK(peer.superName == "android/os/Handler",
              "peer true superclass");
        CHECK(peer.interfaces.size() == 1, "peer interface");
        bool sawHandle = false, sawJavaField = false;
        for (const DexField& f : peer.fields) {
            if (f.name == "mNativeHandle" && f.type == "J" &&
                f.accessFlags == 0x0002)
                sawHandle = true;
            if (f.name == "javaValue" && f.type == "I")
                sawJavaField = true;
        }
        CHECK(sawHandle, "peer mNativeHandle:J private");
        CHECK(sawJavaField, "peer Java field");
        std::set<std::string> methodNames;
        for (const DexMethod& m : peer.methods) {
            methodNames.insert(m.name + m.descriptor);
            if (m.name == "nativeRelease")
                CHECK(m.accessFlags == (0x0002 | 0x0008 | 0x0100) &&
                          m.code.empty(),
                      "peer nativeRelease private static native");
            if (m.name == "release" || m.name == "finalize" ||
                m.name == "<init>")
                CHECK(!m.code.empty(), "peer lifecycle method has code");
            if (m.name == "release" || m.name == "finalize") {
                // mNativeHandle:J is written with iput-wide
                // (0x5a), never iput-object (0x5b): the latter
                // VerifyErrors at class verification (P7a device
                // failure). First code unit low byte is opcode.
                bool sawIputWide = false, sawIputObject = false;
                for (uint16_t unit : m.code) {
                    if ((unit & 0xff) == 0x5a) sawIputWide = true;
                    if ((unit & 0xff) == 0x5b) sawIputObject = true;
                }
                CHECK(sawIputWide && !sawIputObject,
                      "peer release/finalize iput-wide not iput-object");
            }
        }
        CHECK(methodNames.count("<init>()V") == 1, "peer ctor");
        CHECK(methodNames.count("release()V") == 1, "peer release");
        CHECK(methodNames.count("finalize()V") == 1, "peer finalize");
        CHECK(methodNames.count("nativeRelease(J)V") == 1,
              "peer nativeRelease decl");
        DexFile file = emitDexFile({peer});
        checkDexBytes(file, "peer dex");
        CHECK(file.classNames.size() == 1 &&
                  file.classNames[0] == "com/example/peer/PCounter",
              "peer class_def");
        // Model errors fail closed.
        PeerSpec bad = spec;
        bad.fields.push_back({"mNativeHandle", "J", 0x0002, std::nullopt});
        CHECK(throwsError([&] { buildPeerClass(bad); }),
              "peer mNativeHandle collision throws");
        bad = spec;
        bad.nativeMethods.push_back({"release", "()V", 0x0001, false});
        CHECK(throwsError([&] { buildPeerClass(bad); }),
              "peer lifecycle name collision throws");
        bad = spec;
        bad.superBinary = bad.binaryName;
        CHECK(throwsError([&] { buildPeerClass(bad); }),
              "peer self-extend throws");
    }

    // Malformed models throw instead of truncating silently.
    {
        DexClass dup = syntheticClass(0, 1);
        CHECK(throwsError([&] { emitDexFile({dup, dup}); }),
              "duplicate class throws");
        DexClass bad = syntheticClass(1, 1);
        bad.methods[0].descriptor = "(Q)V";
        CHECK(throwsError([&] { emitDexFile({bad}); }),
              "bad descriptor throws");
        DexClass badIns = syntheticClass(2, 1);
        badIns.methods[0].insSize = 2;
        CHECK(throwsError([&] { emitDexFile({badIns}); }),
              "insSize mismatch throws");
        DexClass noSuper = syntheticClass(3, 1);
        noSuper.superName.clear();
        CHECK(throwsError([&] { emitDexFile({noSuper}); }),
              "missing superclass throws");
        CHECK(throwsError([&] { emitDexFile({syntheticClass(4, 1)}, 35); }),
              "unsupported dex version throws");
    }

    std::printf("%s p4-dex: %d checks, %d failures\n",
                g_failures ? "FAIL" : "PASS", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
