// P4 carrier external-reference check: every method/field/type the
// carrier DEX classes reference outside themselves must exist in
// android.jar with the exact descriptor. A wrong descriptor
// compiles and verifies fine on host and throws NoSuchMethodError
// on device (fourth round, 安卓原生窗口: Window.takeSurface was
// declared (Landroid/view/Surface;)V instead of
// (Landroid/view/SurfaceHolder$Callback2;)V, takeInputQueue
// likewise). Resolution walks superclasses and interfaces via the
// binding module's class-file parser, matching JVM resolution.
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "backend-dex/carrier.h"
#include "binding/binding.h"

using namespace aster;

static int g_failures = 0;
static int g_checks = 0;

static void fail(const std::string& msg) {
    ++g_failures;
    std::printf("FAIL %s\n", msg.c_str());
}

// "Landroid/view/Window;" -> "android/view/Window"; "" if not a
// class descriptor.
static std::string binaryOf(const std::string& descriptor) {
    if (descriptor.size() >= 3 && descriptor.front() == 'L' &&
        descriptor.back() == ';')
        return descriptor.substr(1, descriptor.size() - 2);
    return "";
}

int main(int argc, char** argv) {
    std::string jarPath;
    try {
        jarPath = binding::findAndroidJar(argc > 1 ? argv[1] : "", 26);
    } catch (const std::exception& e) {
        std::printf("FAIL android.jar discovery: %s\n", e.what());
        return 1;
    }
    binding::BindingTable table;
    try {
        table.addArchive(binding::readArchive(jarPath, false));
    } catch (const std::exception& e) {
        std::printf("FAIL reading %s: %s\n", jarPath.c_str(), e.what());
        return 1;
    }
    std::printf("android.jar: %s (%zu classes)\n", jarPath.c_str(),
                table.classes().size());

    struct Variant {
        const char* label;
        CarrierKind kind;
        bool receiver;
    };
    const Variant variants[] = {
        {"安卓窗口", CarrierKind::Activity, false},
        {"安卓窗口+receiver", CarrierKind::Activity, true},
        {"安卓原生窗口", CarrierKind::NativeActivity, false},
        {"安卓原生窗口+receiver", CarrierKind::NativeActivity, true},
    };
    for (const Variant& v : variants) {
        dex::CarrierOptions options;
        options.packageName = "com.example.greeting";
        options.soName = "greeting";
        options.carrierKind = v.kind;
        options.includeReceiver = v.receiver;
        std::vector<dex::DexClass> classes =
            dex::buildCarrierClasses(options);
        std::set<std::string> own;
        for (const dex::DexClass& cls : classes) own.insert(cls.binaryName);

        auto checkClass = [&](const std::string& binary,
                              const std::string& what) {
            ++g_checks;
            if (own.count(binary)) return;
            if (!table.findClass(binary))
                fail(std::string(v.label) + ": " + what + " class " +
                     binary + " not in android.jar");
        };

        for (const dex::DexClass& cls : classes) {
            if (!cls.superName.empty())
                checkClass(cls.superName,
                           "superclass of " + cls.binaryName);
            for (const std::string& iface : cls.interfaces)
                checkClass(iface, "interface of " + cls.binaryName);
            for (const dex::DexMethod& method : cls.methods) {
                for (const dex::DexRefFixup& fix : method.fixups) {
                    if (fix.kind == dex::DexRefFixup::Kind::Method) {
                        std::string owner = binaryOf(fix.owner);
                        ++g_checks;
                        if (own.count(owner)) continue;
                        if (!table.findMethod(owner, fix.name,
                                              fix.descriptor))
                            fail(std::string(v.label) + ": method " +
                                 fix.owner + "->" + fix.name +
                                 fix.descriptor +
                                 " not in android.jar (referenced from " +
                                 cls.binaryName + "." + method.name + ")");
                    } else if (fix.kind == dex::DexRefFixup::Kind::Field) {
                        std::string owner = binaryOf(fix.owner);
                        ++g_checks;
                        if (own.count(owner)) continue;
                        const binding::ClassField* field =
                            table.findField(owner, fix.name);
                        if (!field || field->descriptor != fix.descriptor)
                            fail(std::string(v.label) + ": field " +
                                 fix.owner + "->" + fix.name + ":" +
                                 fix.descriptor +
                                 " not in android.jar (referenced from " +
                                 cls.binaryName + "." + method.name + ")");
                    } else if (fix.kind == dex::DexRefFixup::Kind::Type) {
                        std::string binary = binaryOf(fix.descriptor);
                        if (!binary.empty())
                            checkClass(binary, "type reference");
                    }
                }
            }
        }
    }

    std::printf("check-p4-carrier-refs: %d checks, %d failure(s)\n",
                g_checks, g_failures);
    return g_failures ? 1 : 0;
}
