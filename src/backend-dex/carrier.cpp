// P4 backend-dex: carrier classes. TieDirectActivity is the only
// application-facing class in the DEX (安卓窗口: superclass
// android.app.Activity; 安卓原生窗口: superclass
// android.app.NativeActivity); TieDirectReceiver is added for static
// broadcast receivers. Method bodies are hand-written Dalvik code
// units with reference fixups; every lifecycle/input/permission/
// result/broadcast event forwards to a private static native method
// implemented in the packaged .so, passing the native handle stored
// in mNativeHandle. Written against the carrier contract; tiecc's
// carrier templates are a behavioural reference only (S4-AT-19 (a)).
#include "backend-dex/carrier.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "backend-dex/dex_internal.h"

namespace aster::dex {
namespace {

constexpr uint32_t kPublic = 0x0001;
constexpr uint32_t kPrivate = 0x0002;
constexpr uint32_t kProtected = 0x0004;
constexpr uint32_t kStatic = 0x0008;
constexpr uint32_t kDeclaredSynchronized = 0x20000;
constexpr uint32_t kNative = 0x0100;
constexpr uint32_t kConstructor = 0x10000;

// Dalvik opcodes used by the carrier bodies.
constexpr uint16_t kMoveResult = 0x0A;
constexpr uint16_t kMoveResultObject = 0x0C;
constexpr uint16_t kMoveException = 0x0D;
constexpr uint16_t kReturnVoid = 0x0E;
constexpr uint16_t kReturn = 0x0F;
constexpr uint16_t kReturnObject = 0x11;
constexpr uint16_t kConst4 = 0x12;
constexpr uint16_t kConstStringJumbo = 0x1B;
constexpr uint16_t kMonitorEnter = 0x1D;
constexpr uint16_t kMonitorExit = 0x1E;
constexpr uint16_t kConstClass = 0x1C;
constexpr uint16_t kNewInstance = 0x22;
constexpr uint16_t kThrow = 0x27;
constexpr uint16_t kGoto16 = 0x29;
constexpr uint16_t kGoto = 0x28;
constexpr uint16_t kIfEqz = 0x38;
constexpr uint16_t kIfNez = 0x39;
constexpr uint16_t kIgetWide = 0x53;
constexpr uint16_t kSgetBoolean = 0x63;
constexpr uint16_t kSputBoolean = 0x6A;
constexpr uint16_t kInvokeVirtual = 0x6E;
constexpr uint16_t kInvokeSuper = 0x6F;
constexpr uint16_t kInvokeDirect = 0x70;
constexpr uint16_t kInvokeStatic = 0x71;

// Small builder for one method body: code units plus fixups. The
// emitter back-fills the u16 (or u32 for const-string/jumbo) index
// operands recorded here.
struct Body {
    std::vector<uint16_t> code;
    std::vector<DexRefFixup> fixups;

    void unit(uint16_t u) { code.push_back(u); }
    uint32_t here() const { return static_cast<uint32_t>(code.size()); }

    void invoke(uint16_t opcode, const std::string& owner,
                const std::string& name, const std::string& descriptor,
                const std::vector<uint16_t>& regs) {
        if (regs.size() > 5)
            detail::fail("carrier invoke with more than 5 registers");
        // 35c first unit is A|G|op: A (bits 12-15) is the argument
        // count, G (bits 8-11) is the fifth register.
        uint16_t first = opcode;
        first |= static_cast<uint16_t>(regs.size() << 12);
        if (regs.size() == 5)
            first |= static_cast<uint16_t>(regs[4] << 8);
        unit(first);
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::Method;
        fixup.codeUnitOffset = here();
        fixup.owner = owner;
        fixup.name = name;
        fixup.descriptor = descriptor;
        fixups.push_back(fixup);
        unit(0);  // method index operand
        uint16_t packed = 0;
        for (size_t i = 0; i < regs.size() && i < 4; ++i)
            packed |= static_cast<uint16_t>(regs[i] << (i * 4));
        unit(packed);
    }
    void igetWide(uint16_t dest, uint16_t object, const std::string& owner) {
        unit(static_cast<uint16_t>(kIgetWide | (dest << 8) | (object << 12)));
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::Field;
        fixup.codeUnitOffset = here();
        fixup.owner = owner;
        fixup.name = "mNativeHandle";
        fixup.descriptor = "J";
        fixups.push_back(fixup);
        unit(0);  // field index operand
    }
    void constStringJumbo(uint16_t dest, const std::string& value) {
        unit(static_cast<uint16_t>(kConstStringJumbo | (dest << 8)));
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::String;
        fixup.codeUnitOffset = here();
        fixup.name = value;
        fixups.push_back(fixup);
        unit(0);  // string index, low half
        unit(0);  // string index, high half
    }
    void constZero(uint16_t dest) {
        unit(static_cast<uint16_t>(kConst4 | (dest << 8)));
    }
    void moveResult(uint16_t dest) {
        unit(static_cast<uint16_t>(kMoveResult | (dest << 8)));
    }
    void moveResultObject(uint16_t dest) {
        unit(static_cast<uint16_t>(kMoveResultObject | (dest << 8)));
    }
    void returnVoid() { unit(kReturnVoid); }
    void returnReg(uint16_t reg) {
        unit(static_cast<uint16_t>(kReturn | (reg << 8)));
    }
    void returnObjectReg(uint16_t reg) {
        unit(static_cast<uint16_t>(kReturnObject | (reg << 8)));
    }
    // if-nez reg, +offset (offset in code units from this instruction)
    void ifNez(uint16_t reg, int16_t offset) {
        unit(static_cast<uint16_t>(kIfNez | (reg << 8)));
        unit(static_cast<uint16_t>(offset));
    }
    // Branch placeholders for the dev hot-patch loader body:
    // emit the branch, patch its offset once the target is known.
    uint32_t ifEqzBranch(uint16_t reg) {
        uint32_t at = here();
        unit(static_cast<uint16_t>(kIfEqz | (reg << 8)));
        unit(0);
        return at;
    }
    uint32_t ifNezBranch(uint16_t reg) {
        uint32_t at = here();
        unit(static_cast<uint16_t>(kIfNez | (reg << 8)));
        unit(0);
        return at;
    }
    void patchBranch(uint32_t at) {
        int32_t offset = static_cast<int32_t>(here()) -
                         static_cast<int32_t>(at);
        if (offset < -32768 || offset > 32767)
            detail::fail("carrier branch offset out of range");
        code[at + 1] = static_cast<uint16_t>(offset);
    }
    void gotoTo(uint32_t target) {
        int32_t offset = static_cast<int32_t>(target) -
                         static_cast<int32_t>(here());
        if (offset < -128 || offset > 127)
            detail::fail("carrier goto offset out of range");
        unit(static_cast<uint16_t>(
            kGoto | ((static_cast<uint16_t>(offset) & 0xFF) << 8)));
    }
    // sget-boolean / sput-boolean (21c) on a named static field.
    void staticBoolean(uint16_t opcode, uint16_t reg,
                       const std::string& owner,
                       const std::string& name) {
        unit(static_cast<uint16_t>(opcode | (reg << 8)));
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::Field;
        fixup.codeUnitOffset = here();
        fixup.owner = owner;
        fixup.name = name;
        fixup.descriptor = "Z";
        fixups.push_back(fixup);
        unit(0);  // field index operand
    }
    // new-instance reg, type (21c).
    void newInstance(uint16_t reg, const std::string& typeDesc) {
        unit(static_cast<uint16_t>(kNewInstance | (reg << 8)));
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::Type;
        fixup.codeUnitOffset = here();
        fixup.descriptor = typeDesc;
        fixups.push_back(fixup);
        unit(0);  // type index operand
    }
    void moveException(uint16_t reg) {
        unit(static_cast<uint16_t>(kMoveException | (reg << 8)));
    }
    // const-class reg, type (21c).
    void constClass(uint16_t reg, const std::string& typeDesc) {
        unit(static_cast<uint16_t>(kConstClass | (reg << 8)));
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::Type;
        fixup.codeUnitOffset = here();
        fixup.descriptor = typeDesc;
        fixups.push_back(fixup);
        unit(0);  // type index operand
    }
    void monitorEnter(uint16_t reg) {
        unit(static_cast<uint16_t>(kMonitorEnter | (reg << 8)));
    }
    void monitorExit(uint16_t reg) {
        unit(static_cast<uint16_t>(kMonitorExit | (reg << 8)));
    }
    void throwReg(uint16_t reg) {
        unit(static_cast<uint16_t>(kThrow | (reg << 8)));
    }
    // goto/16 placeholder, patched with patchBranch.
    uint32_t goto16Branch() {
        uint32_t at = here();
        unit(kGoto16);
        unit(0);
        return at;
    }
};

DexMethod method(std::string name, std::string descriptor, uint32_t access,
                 uint16_t registers, uint16_t ins, uint16_t outs, Body body) {
    DexMethod m;
    m.name = std::move(name);
    m.descriptor = std::move(descriptor);
    m.accessFlags = access;
    m.registersSize = registers;
    m.insSize = ins;
    m.outsSize = outs;
    m.code = std::move(body.code);
    m.fixups = std::move(body.fixups);
    return m;
}

DexMethod nativeMethod(std::string name, std::string descriptor) {
    DexMethod m;
    m.name = std::move(name);
    m.descriptor = std::move(descriptor);
    m.accessFlags = kPrivate | kStatic | kNative;
    return m;
}

DexField nativeHandleField() {
    DexField field;
    field.name = "mNativeHandle";
    field.type = "J";
    field.accessFlags = kPrivate;
    return field;
}

std::string dottedToBinary(const std::string& packageName) {
    if (packageName.empty())
        detail::fail("carrier package name is empty");
    std::string binary = packageName;
    for (char& c : binary)
        if (c == '.') c = '/';
    detail::validateBinaryName(binary, "carrier package");
    return binary;
}

}  // namespace

std::vector<DexClass> buildCarrierClasses(const CarrierOptions& options) {
    if (options.soName.empty())
        detail::fail("carrier .so name is empty");
    detail::decodeUtf8(options.soName, "carrier .so name");
    const std::string packageBinary = dottedToBinary(options.packageName);
    const bool nativeWindow = options.carrierKind == CarrierKind::NativeActivity;
    const std::string superBinary =
        nativeWindow ? "android/app/NativeActivity" : "android/app/Activity";
    const std::string superDesc = detail::classDescriptorOf(superBinary);
    const std::string activityBinary = packageBinary + "/TieDirectActivity";
    const std::string activityDesc = detail::classDescriptorOf(activityBinary);

    DexClass activity;
    activity.binaryName = activityBinary;
    activity.superName = superBinary;
    activity.accessFlags = kPublic;
    activity.carrier = true;
    // P5c HAL: Runnable is what the runtime's Handler.post(activity)
    // UI wake-up already assumed; Choreographer$FrameCallback is
    // the 安卓窗口 frame-presentation path (doFrame -> native).
    activity.interfaces.push_back("java/lang/Runnable");
    activity.interfaces.push_back(
        "android/view/Choreographer$FrameCallback");
    // Root-layout insets (2026-12-23 title-bar overlap): the
    // carrier is the OnApplyWindowInsetsListener installed on
    // the root layout view by the set_root primitive; nk pads
    // the root below the status/title bars under Android 15+
    // edge-to-edge enforcement (targetSdk 35), where the
    // framework ActionBar overlays setContentView content.
    activity.interfaces.push_back(
        "android/view/View$OnApplyWindowInsetsListener");
    activity.fields.push_back(nativeHandleField());

    if (options.devHotpatch && nativeWindow)
        detail::fail(
            "dev hot-patch needs the activity carrier "
            "(安卓窗口): the native carrier's library is loaded "
            "by the framework from the manifest lib_name "
            "meta-data before our code runs, so a patch load "
            "would double-copy the runtime");
    if (options.devHotpatch) {
        // Dev hot-patch loader. The patch path is baked from
        // the package name so peer <clinit> prologues (which
        // have no Context) reach the same file the carrier
        // would: /data/data/<pkg> is the primary user's view
        // of the app-private files dir a debuggable build's
        // run-as push writes to. hpLoaded is set before the
        // load attempt and the method is synchronized, so
        // concurrent first touches (carrier onCreate, a
        // framework-first peer, the receiver) load exactly
        // one copy; any failure logs and falls back to the
        // packaged library -- a bad patch can never brick the
        // dev install, deleting the file restores it fully.
        DexField loaded;
        loaded.name = "hpLoaded";
        loaded.type = "Z";
        loaded.accessFlags = kPrivate | kStatic;
        activity.fields.push_back(loaded);
        const std::string patchPath =
            "/data/data/" + options.packageName +
            "/files/hotpatch/lib" + options.soName + ".so";
        // v0/v1 scratch, v2 caught throwable, v3 lock Class.
        // No ins. DEX ACC_SYNCHRONIZED (0x20) is native-only:
        // ART strips it on a bodied method and the lock
        // silently disappears (the verifier names it since
        // the @code degrade fix). Desugar like D8, as
        // tj_lower does for declared-synchronized @code:
        // monitor-enter on the declaring Class object,
        // monitor-exit on the single exit path, catch-all
        // monitor-exit + rethrow, flag rewritten to
        // ACC_DECLARED_SYNCHRONIZED (0x20000).
        Body b;
        b.constClass(3, activityDesc);
        b.monitorEnter(3);
        uint32_t syncStart = b.here();
        b.staticBoolean(kSgetBoolean, 0, activityDesc, "hpLoaded");
        uint32_t doneBranch = b.ifNezBranch(0);
        b.constZero(0);
        // const/4 v0, 1 (constZero emitted the 0 form; patch
        // the literal nibble in place).
        b.code[b.here() - 1] =
            static_cast<uint16_t>(kConst4 | (0 << 8) | (1 << 12));
        b.staticBoolean(kSputBoolean, 0, activityDesc, "hpLoaded");
        uint32_t tryStart = b.here();
        b.newInstance(0, "Ljava/io/File;");
        b.constStringJumbo(1, patchPath);
        b.invoke(kInvokeDirect, "Ljava/io/File;", "<init>",
                 "(Ljava/lang/String;)V", {0, 1});
        b.invoke(kInvokeVirtual, "Ljava/io/File;", "exists",
                 "()Z", {0});
        b.moveResult(1);
        uint32_t fallbackBranch = b.ifEqzBranch(1);
        b.invoke(kInvokeVirtual, "Ljava/io/File;",
                 "getAbsolutePath", "()Ljava/lang/String;", {0});
        b.moveResultObject(1);
        b.invoke(kInvokeStatic, "Ljava/lang/System;", "load",
                 "(Ljava/lang/String;)V", {1});
        uint32_t loadedBranch = b.goto16Branch();
        uint32_t tryEnd = b.here();
        b.patchBranch(fallbackBranch);
        uint32_t fallbackAt = b.here();
        b.constStringJumbo(0, options.soName);
        b.invoke(kInvokeStatic, "Ljava/lang/System;",
                 "loadLibrary", "(Ljava/lang/String;)V", {0});
        uint32_t exitAt = b.here();
        b.patchBranch(doneBranch);
        b.patchBranch(loadedBranch);
        b.monitorExit(3);
        b.returnVoid();
        uint32_t handlerAt = b.here();
        b.moveException(2);
        b.constStringJumbo(0, "AsterHotPatch");
        b.constStringJumbo(
            1, "patch load failed, using packaged library");
        b.invoke(kInvokeStatic, "Landroid/util/Log;", "w",
                 "(Ljava/lang/String;Ljava/lang/String;"
                 "Ljava/lang/Throwable;)I",
                 {0, 1, 2});
        b.gotoTo(fallbackAt);
        uint32_t syncHandlerAt = b.here();
        b.moveException(2);
        b.monitorExit(3);
        b.throwReg(2);
        DexMethod hpLoad = method(
            "hpLoad", "()V",
            kPublic | kStatic | kDeclaredSynchronized, 4, 0, 3,
            std::move(b));
        DexTry range;
        range.startAddress = tryStart;
        range.endAddress = tryEnd;
        range.handlers.push_back(
            {"Ljava/lang/Throwable;", handlerAt});
        hpLoad.tries.push_back(range);
        DexTry syncRange;
        syncRange.startAddress = syncStart;
        syncRange.endAddress = exitAt;
        syncRange.catchAllAddress = syncHandlerAt;
        hpLoad.tries.push_back(syncRange);
        activity.methods.push_back(std::move(hpLoad));
    }

    {  // <init>()V
        Body b;
        b.invoke(kInvokeDirect, superDesc, "<init>", "()V", {0});
        b.returnVoid();
        activity.methods.push_back(method("<init>", "()V",
                                          kPublic | kConstructor, 1, 1, 1,
                                          std::move(b)));
    }
    if (!nativeWindow) {
        // 安卓窗口 onCreate: loadLibrary -> nr -> super ->
        // native. nr is the single Java_ export; it binds
        // every other carrier native (n0..nj) with
        // RegisterNatives before super/onInit/n0 can reach
        // one (size-20261219d: nineteen long Java_ export
        // names in .dynstr/.dynsym collapse to one).
        // v0 scratch, v1 this, v2 savedInstanceState. Dev
        // hot-patch builds call hpLoad (patch .so if pushed,
        // packaged library otherwise) at the same point, so
        // nr binds the patch library's handlers when a patch
        // is loaded and the packaged ones otherwise.
        Body b;
        if (options.devHotpatch) {
            b.invoke(kInvokeStatic, activityDesc, "hpLoad",
                     "()V", {});
        } else {
            b.constStringJumbo(0, options.soName);
            b.invoke(kInvokeStatic, "Ljava/lang/System;",
                     "loadLibrary", "(Ljava/lang/String;)V", {0});
        }
        b.invoke(kInvokeStatic, activityDesc, "nr", "()V", {});
        b.invoke(kInvokeSuper, superDesc, "onCreate",
                 "(Landroid/os/Bundle;)V", {1, 2});
        // 结绳 窗口.onCreate order: super -> onInit ->
        // 创建完毕 (the native half runs in n0/p4_on_create,
        // which dispatches the entry window's onInit handler
        // between 即将创建 and 创建完毕; the carrier call
        // records that the platform reached onInit).
        b.invoke(kInvokeVirtual, activityDesc, "onInit", "()V",
                 {1});
        b.invoke(kInvokeStatic, activityDesc, "n0",
                 "(Landroid/app/Activity;)V", {1});
        b.returnVoid();
        activity.methods.push_back(
            method("onCreate", "(Landroid/os/Bundle;)V", kProtected, 3, 2, 2,
                   std::move(b)));
    } else {
        // 安卓原生窗口 onCreate: super -> takeSurface(null) ->
        // takeInputQueue(null) -> loadLibrary -> native, so the
        // framework does not create its own surface/input queue for
        // the native window. v0 window, v1 scratch, v2 this, v3 bundle.
        // Native-surface channel (options.nativeSurface, HUI):
        // both take*(null) calls are omitted, so NativeActivity
        // delivers onNativeWindowCreated / onInputQueueCreated
        // to the runtime callbacks and drawing/touch never enter
        // the Java View/Canvas channel. The DEX carrier class
        // itself stays (lifecycle/permission dispatch).
        Body b;
        b.invoke(kInvokeSuper, superDesc, "onCreate",
                 "(Landroid/os/Bundle;)V", {2, 3});
        if (!options.nativeSurface) {
            b.invoke(kInvokeVirtual, "Landroid/app/Activity;",
                     "getWindow", "()Landroid/view/Window;", {2});
            b.moveResultObject(0);
            b.constZero(1);
            b.invoke(kInvokeVirtual, "Landroid/view/Window;",
                     "takeSurface",
                     "(Landroid/view/SurfaceHolder$Callback2;)V",
                     {0, 1});
            b.invoke(kInvokeVirtual, "Landroid/view/Window;",
                     "takeInputQueue",
                     "(Landroid/view/InputQueue$Callback;)V",
                     {0, 1});
        }
        b.constStringJumbo(1, options.soName);
        b.invoke(kInvokeStatic, "Ljava/lang/System;", "loadLibrary",
                 "(Ljava/lang/String;)V", {1});
        // nr binds n0..nj (see the 安卓窗口 onCreate); the
        // framework already loaded the library for
        // ANativeActivity_onCreate, this loadLibrary is the
        // JNI_OnLoad point and nr the registration point,
        // both before onInit/n0.
        b.invoke(kInvokeStatic, activityDesc, "nr", "()V", {});
        b.invoke(kInvokeVirtual, activityDesc, "onInit", "()V",
                 {2});
        b.invoke(kInvokeStatic, activityDesc, "n0",
                 "(Landroid/app/Activity;)V", {2});
        b.returnVoid();
        activity.methods.push_back(
            method("onCreate", "(Landroid/os/Bundle;)V", kProtected, 4, 2, 2,
                   std::move(b)));
    }
    {  // onStart()V: super -> n1(mNativeHandle)
        // v0/v1 handle pair, v2 this.
        Body b;
        b.invoke(kInvokeSuper, superDesc, "onStart", "()V", {2});
        b.igetWide(0, 2, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, "n1", "(J)V",
                 {0, 1});
        b.returnVoid();
        activity.methods.push_back(
            method("onStart", "()V", kProtected, 3, 1, 2, std::move(b)));
    }
    // Default window events (2026-12-15 audit): the 结绳 窗口
    // class overrides the full Activity lifecycle surface and
    // the framework dispatches to it because the user window IS
    // the Activity. Here the carrier is the Activity and the
    // window peer is a separate object, so every default event
    // the carrier does not override is silently lost (onResume/
    // onPause/onStop/onRestart/onConfigurationChanged/menu/
    // onBackPressed were missing; only onCreate/onStart/
    // onDestroy/dispatch*/permission/activity-result existed).
    // Restore the whole surface: super first (the 结绳 @code
    // order), then native, which dispatches to the entry
    // window's event handler when one is defined and is a no-op
    // otherwise -- trimming must never remove a default event.
    auto lifecycle = [&](const std::string& name,
                         const std::string& nativeName) {
        Body b;
        b.invoke(kInvokeSuper, superDesc, name, "()V", {2});
        b.igetWide(0, 2, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, nativeName, "(J)V",
                 {0, 1});
        b.returnVoid();
        activity.methods.push_back(
            method(name, "()V", kProtected, 3, 1, 2, std::move(b)));
    };
    lifecycle("onResume", "nb");
    lifecycle("onPause", "nc");
    lifecycle("onStop", "nd");
    lifecycle("onRestart", "ne");
    {  // onDestroy()V: super -> n2(this)
        Body b;
        b.invoke(kInvokeSuper, superDesc, "onDestroy", "()V", {0});
        b.invoke(kInvokeStatic, activityDesc, "n2",
                 "(Landroid/app/Activity;)V", {0});
        b.returnVoid();
        activity.methods.push_back(
            method("onDestroy", "()V", kProtected, 1, 1, 1, std::move(b)));
    }
    // dispatchTouchEvent / dispatchKeyEvent: native first; a
    // non-zero result means handled and is returned as-is, a
    // zero result falls through to super (the platform default:
    // BACK reaches onKeyDown/onBackPressed, touch reaches the
    // view tree). The pre-2026-12-15 shape was inverted (zero
    // returned, non-zero fell to super), so an unhandled BACK
    // never reached the default and a handled event was
    // dispatched twice.
    // v0/v1 handle pair, v2 result, v3 this, v4 event.
    auto dispatch = [&](const std::string& name,
                        const std::string& eventDesc,
                        const std::string& nativeName) {
        Body b;
        b.igetWide(0, 3, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, nativeName,
                 "(J" + eventDesc + ")Z", {0, 1, 4});
        b.moveResult(2);
        uint32_t branchAt = b.here();
        b.ifNez(2, 0);  // patched below: handled -> return
        b.invoke(kInvokeSuper, superDesc, name, "(" + eventDesc + ")Z",
                 {3, 4});
        b.moveResult(2);
        uint32_t returnAt = b.here();
        b.code[branchAt + 1] =
            static_cast<uint16_t>(returnAt - branchAt);
        b.returnReg(2);
        activity.methods.push_back(method(name, "(" + eventDesc + ")Z",
                                          kPublic, 5, 2, 3, std::move(b)));
    };
    dispatch("dispatchTouchEvent", "Landroid/view/MotionEvent;",
             "n3");
    dispatch("dispatchKeyEvent", "Landroid/view/KeyEvent;",
             "n4");
    {  // onRequestPermissionsResult: super -> native(handle, ...)
        // v0/v1 handle pair, v2 this, v3 code, v4 permissions, v5 results.
        Body b;
        b.invoke(kInvokeSuper, superDesc, "onRequestPermissionsResult",
                 "(I[Ljava/lang/String;[I)V", {2, 3, 4, 5});
        b.igetWide(0, 2, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, "n5",
                 "(JI[Ljava/lang/String;[I)V", {0, 1, 3, 4, 5});
        b.returnVoid();
        activity.methods.push_back(method(
            "onRequestPermissionsResult", "(I[Ljava/lang/String;[I)V",
            kPublic, 6, 4, 5, std::move(b)));
    }
    {  // onActivityResult: super -> native(handle, ...)
        // v0/v1 handle pair, v2 this, v3 request, v4 result, v5 intent.
        Body b;
        b.invoke(kInvokeSuper, superDesc, "onActivityResult",
                 "(IILandroid/content/Intent;)V", {2, 3, 4, 5});
        b.igetWide(0, 2, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, "n6",
                 "(JIILandroid/content/Intent;)V", {0, 1, 3, 4, 5});
        b.returnVoid();
        activity.methods.push_back(method(
            "onActivityResult", "(IILandroid/content/Intent;)V", kProtected,
            6, 4, 5, std::move(b)));
    }
    {  // onBackPressed()V: native first (the entry window's
        // 返回键被按下 handler when defined); unhandled falls to
        // super, the platform default finish. v0/v1 handle pair,
        // v2 result, v3 this.
        Body b;
        b.igetWide(0, 3, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, "nf",
                 "(J)Z", {0, 1});
        b.moveResult(2);
        uint32_t branchAt = b.here();
        b.ifNez(2, 0);  // handled -> return
        b.invoke(kInvokeSuper, superDesc, "onBackPressed", "()V", {3});
        uint32_t returnAt = b.here();
        b.code[branchAt + 1] =
            static_cast<uint16_t>(returnAt - branchAt);
        b.returnVoid();
        activity.methods.push_back(method("onBackPressed", "()V",
                                          kPublic, 4, 1, 2,
                                          std::move(b)));
    }
    {  // onConfigurationChanged: super -> native(handle, config).
        // v0/v1 handle pair, v2 this, v3 config.
        Body b;
        b.invoke(kInvokeSuper, superDesc, "onConfigurationChanged",
                 "(Landroid/content/res/Configuration;)V", {2, 3});
        b.igetWide(0, 2, activityDesc);
        b.invoke(kInvokeStatic, activityDesc,
                 "ng",
                 "(JLandroid/content/res/Configuration;)V",
                 {0, 1, 3});
        b.returnVoid();
        activity.methods.push_back(method(
            "onConfigurationChanged",
            "(Landroid/content/res/Configuration;)V", kPublic, 4, 2, 3,
            std::move(b)));
    }
    // Menu defaults: native dispatch first （标题栏返回键被单击
    // for the home item), then super's result -- the 结绳 @code
    // order. v0/v1 handle pair, v2 result, v3 this, v4 arg.
    auto menuDispatch = [&](const std::string& name,
                            const std::string& argDesc,
                            const std::string& nativeName) {
        Body b;
        b.igetWide(0, 3, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, nativeName,
                 "(J" + argDesc + ")Z", {0, 1, 4});
        b.moveResult(2);
        uint32_t branchAt = b.here();
        b.ifNez(2, 0);  // handled -> return native result
        b.invoke(kInvokeSuper, superDesc, name, "(" + argDesc + ")Z",
                 {3, 4});
        b.moveResult(2);
        uint32_t returnAt = b.here();
        b.code[branchAt + 1] =
            static_cast<uint16_t>(returnAt - branchAt);
        b.returnReg(2);
        activity.methods.push_back(method(name, "(" + argDesc + ")Z",
                                          kPublic, 5, 2, 3,
                                          std::move(b)));
    };
    menuDispatch("onCreateOptionsMenu", "Landroid/view/Menu;",
                 "nh");
    menuDispatch("onOptionsItemSelected", "Landroid/view/MenuItem;",
                 "ni");
    {  // onInit()V: the 结绳 窗口 default init hook (public,
        // empty in the base class, called from onCreate between
        // super and 创建完毕). The carrier forwards to nj; the
        // bootstrap dispatches the entry window's onInit
        // handler (方法 onInit override or @code member) once
        // the native self exists, or records it pending when
        // onCreate reaches it first. v0/v1 handle pair, v2 this.
        Body b;
        b.igetWide(0, 2, activityDesc);
        b.invoke(kInvokeStatic, activityDesc, "nj", "(J)V",
                 {0, 1});
        b.returnVoid();
        activity.methods.push_back(
            method("onInit", "()V", kPublic, 3, 1, 2, std::move(b)));
    }
    // Volume3: carrier native methods carry short names
    // (n0..ni); the long nativeOn* spellings repeated in the
    // DEX string pool, every Java_ export in .dynstr and the
    // RegisterNatives tables. Mapping: n0 ActivityCreate,
    // n1 Start, n2 Destroy, n3 TouchEvent, n4 KeyEvent,
    // n5 PermissionResult, n6 ActivityResult, n7 TaskEvent,
    // n8 Broadcast (receiver), n9 UiResume, na Frame,
    // nb Resume, nc Pause, nd Stop, ne Restart,
    // nf BackPressed, ng ConfigurationChanged,
    // nh CreateOptionsMenu, ni OptionsItemSelected,
    // nj Init (onInit), nk ApplyWindowInsets (root layout
    // title/status-bar avoidance), nr RegisterNatives
    // bootstrap (the
    // only Java_ export; onCreate calls it right after
    // loadLibrary and it binds n0..nj, so no other carrier
    // native needs a platform lookup name). The Java
    // lifecycle overrides (onCreate/onResume/...) keep their
    // platform names; only the private native half shrank.
    activity.methods.push_back(nativeMethod("nr", "()V"));
    activity.methods.push_back(
        nativeMethod("n0", "(Landroid/app/Activity;)V"));
    activity.methods.push_back(nativeMethod("n1", "(J)V"));
    activity.methods.push_back(
        nativeMethod("n2", "(Landroid/app/Activity;)V"));
    activity.methods.push_back(nativeMethod(
        "n3", "(JLandroid/view/MotionEvent;)Z"));
    activity.methods.push_back(
        nativeMethod("n4", "(JLandroid/view/KeyEvent;)Z"));
    activity.methods.push_back(nativeMethod(
        "n5", "(JI[Ljava/lang/String;[I)V"));
    activity.methods.push_back(nativeMethod(
        "n6", "(JIILandroid/content/Intent;)V"));
    {  // run()V (Runnable): forward to n9.
        Body b;
        b.invoke(kInvokeStatic, activityDesc, "n9", "()V",
                 {});
        b.returnVoid();
        activity.methods.push_back(
            method("run", "()V", kPublic, 1, 1, 0, std::move(b)));
    }
    {  // doFrame(J)V (Choreographer$FrameCallback): forward the
        // frame time to na. v0 this, v1/v2 frame time.
        Body b;
        b.invoke(kInvokeStatic, activityDesc, "na", "(J)V",
                 {1, 2});
        b.returnVoid();
        activity.methods.push_back(
            method("doFrame", "(J)V", kPublic, 3, 3, 2, std::move(b)));
    }
    activity.methods.push_back(
        nativeMethod("n7", "(JIJ)V"));
    activity.methods.push_back(nativeMethod("n9", "()V"));
    activity.methods.push_back(nativeMethod("na", "(J)V"));
    activity.methods.push_back(nativeMethod("nb", "(J)V"));
    activity.methods.push_back(nativeMethod("nc", "(J)V"));
    activity.methods.push_back(nativeMethod("nd", "(J)V"));
    activity.methods.push_back(nativeMethod("ne", "(J)V"));
    activity.methods.push_back(
        nativeMethod("nf", "(J)Z"));
    activity.methods.push_back(nativeMethod(
        "ng",
        "(JLandroid/content/res/Configuration;)V"));
    activity.methods.push_back(nativeMethod(
        "nh", "(JLandroid/view/Menu;)Z"));
    activity.methods.push_back(nativeMethod(
        "ni", "(JLandroid/view/MenuItem;)Z"));
    activity.methods.push_back(nativeMethod("nj", "(J)V"));
    {  // onApplyWindowInsets(View, WindowInsets)WindowInsets:
        // forward to nk(this, view, insets) and return its
        // result (the insets, unconsumed, so children still
        // receive them). v0 result, v1 this, v2 view, v3 insets.
        Body b;
        b.invoke(kInvokeStatic, activityDesc, "nk",
                 "(Landroid/app/Activity;Landroid/view/View;"
                 "Landroid/view/WindowInsets;)"
                 "Landroid/view/WindowInsets;",
                 {1, 2, 3});
        b.moveResultObject(0);
        b.returnObjectReg(0);
        activity.methods.push_back(method(
            "onApplyWindowInsets",
            "(Landroid/view/View;Landroid/view/WindowInsets;)"
            "Landroid/view/WindowInsets;",
            kPublic, 4, 3, 3, std::move(b)));
    }
    activity.methods.push_back(nativeMethod(
        "nk",
        "(Landroid/app/Activity;Landroid/view/View;"
        "Landroid/view/WindowInsets;)"
        "Landroid/view/WindowInsets;"));

    std::vector<DexClass> classes;
    classes.push_back(std::move(activity));

    if (options.includeReceiver) {
        const std::string receiverBinary =
            packageBinary + "/TieDirectReceiver";
        const std::string receiverDesc =
            detail::classDescriptorOf(receiverBinary);
        DexClass receiver;
        receiver.binaryName = receiverBinary;
        receiver.superName = "android/content/BroadcastReceiver";
        receiver.accessFlags = kPublic;
        receiver.carrier = true;
        receiver.fields.push_back(nativeHandleField());
        {
            Body b;
            b.invoke(kInvokeDirect,
                     "Landroid/content/BroadcastReceiver;", "<init>", "()V",
                     {0});
            b.returnVoid();
            receiver.methods.push_back(method("<init>", "()V",
                                              kPublic | kConstructor, 1, 1, 1,
                                              std::move(b)));
        }
        {  // onReceive: n8(handle, intent.getAction(),
            // intent) -- runtime contract (JLjava/lang/String;
            // Landroid/content/Intent;)V, same as the C reference
            // table. v0/v1 handle pair, v2 action, v3 this,
            // v4 context, v5 intent.
            Body b;
            if (options.devHotpatch)
                // A broadcast can be the process entry point:
                // load (patch or packaged) before the native
                // forward, exactly as the carrier onCreate does.
                b.invoke(kInvokeStatic, activityDesc, "hpLoad",
                         "()V", {});
            b.igetWide(0, 3, receiverDesc);
            b.invoke(kInvokeVirtual, "Landroid/content/Intent;",
                     "getAction", "()Ljava/lang/String;", {5});
            b.moveResultObject(2);
            b.invoke(kInvokeStatic, receiverDesc, "n8",
                     "(JLjava/lang/String;Landroid/content/Intent;)V",
                     {0, 1, 2, 5});
            b.returnVoid();
            receiver.methods.push_back(method(
                "onReceive",
                "(Landroid/content/Context;Landroid/content/Intent;)V",
                kPublic, 6, 3, 4, std::move(b)));
        }
        receiver.methods.push_back(nativeMethod(
            "n8",
            "(JLjava/lang/String;Landroid/content/Intent;)V"));
        classes.push_back(std::move(receiver));
    }
    return classes;
}

namespace {

// JNI name mangling for one component: '_' -> _1, '.'/'/' -> '_',
// ';' -> _2, '[' -> _3, any other non-alphanumeric character ->
// _0xxxx per UTF-16 code unit (hex, lower case, zero padded).
std::string jniEscape(const std::string& component) {
    std::string out;
    for (uint16_t unit : detail::utf16Units(component, "jni name")) {
        char c = static_cast<char>(unit);
        if ((unit >= 'A' && unit <= 'Z') || (unit >= 'a' && unit <= 'z') ||
            (unit >= '0' && unit <= '9')) {
            out += c;
        } else if (unit == '_') {
            out += "_1";
        } else if (unit == '.' || unit == '/') {
            out += '_';
        } else if (unit == ';') {
            out += "_2";
        } else if (unit == '[') {
            out += "_3";
        } else {
            const char* hex = "0123456789abcdef";
            out += "_0";
            out += hex[(unit >> 12) & 0xF];
            out += hex[(unit >> 8) & 0xF];
            out += hex[(unit >> 4) & 0xF];
            out += hex[unit & 0xF];
        }
    }
    return out;
}

}  // namespace

std::string jniExportName(const std::string& packageName,
                          const std::string& classSimpleName,
                          const std::string& methodName) {
    if (classSimpleName.empty() || methodName.empty())
        detail::fail("jni export name needs a class and method name");
    std::string out = "Java_";
    if (!packageName.empty()) out += jniEscape(packageName) + "_";
    out += jniEscape(classSimpleName) + "_" + jniEscape(methodName);
    return out;
}

std::string jniExportNameForBinary(const std::string& binaryName,
                                   const std::string& methodName) {
    if (binaryName.empty() || methodName.empty())
        detail::fail("jni export name needs a class and method name");
    return "Java_" + jniEscape(binaryName) + "_" +
           jniEscape(methodName);
}

}  // namespace aster::dex
