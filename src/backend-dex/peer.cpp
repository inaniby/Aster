// P7a peer class generation; see peer.h for the contract. Method
// bodies are hand-written Dalvik code units with reference fixups,
// in the carrier style. Opcodes/formats per the DEX instruction
// reference: invoke-* 35c, iget-wide/iput-wide 22c,
// const-wide/16 21s, cmp-long 23x, if-eqz 21t, return-void 10x.
// The handle zero test must go through cmp-long: if-eqz takes a
// single (int/reference) register, so testing the low half of the
// wide handle pair directly is a VerifyError (second P7a device
// failure; javac+d8 emit const-wide/16 + cmp-long + if-eqz on the
// int result for `if (handle != 0)`).
#include "backend-dex/peer.h"

#include <set>
#include <utility>

#include "backend-dex/dex_internal.h"

namespace aster::dex {
namespace {

constexpr uint32_t kPublic = 0x0001;
constexpr uint32_t kPrivate = 0x0002;
constexpr uint32_t kProtected = 0x0004;
constexpr uint32_t kStatic = 0x0008;
constexpr uint32_t kNative = 0x0100;
constexpr uint32_t kConstructor = 0x10000;

constexpr uint16_t kReturnVoid = 0x0E;
constexpr uint16_t kConstWide16 = 0x16;
constexpr uint16_t kCmpLong = 0x31;
constexpr uint16_t kIfEqz = 0x38;
constexpr uint16_t kIgetWide = 0x53;
constexpr uint16_t kIputWide = 0x5A;  // 0x5B is iput-object
constexpr uint16_t kInvokeSuper = 0x6F;
constexpr uint16_t kInvokeDirect = 0x70;
constexpr uint16_t kInvokeStatic = 0x71;
constexpr uint16_t kConstStringJumbo = 0x1B;  // 31c

struct Body {
    std::vector<uint16_t> code;
    std::vector<DexRefFixup> fixups;

    void unit(uint16_t u) { code.push_back(u); }
    uint32_t here() const { return static_cast<uint32_t>(code.size()); }

    void invoke(uint16_t opcode, const std::string& owner,
                const std::string& name, const std::string& descriptor,
                const std::vector<uint16_t>& regs) {
        if (regs.size() > 5)
            detail::fail("peer invoke with more than 5 registers");
        // 35c: A (bits 12-15) = argument count, G (bits 8-11) =
        // fifth register.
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
    void fieldWide(uint16_t opcode, uint16_t reg, uint16_t object,
                   const std::string& owner) {
        unit(static_cast<uint16_t>(opcode | (reg << 8) |
                                   (object << 12)));
        DexRefFixup fixup;
        fixup.kind = DexRefFixup::Kind::Field;
        fixup.codeUnitOffset = here();
        fixup.owner = owner;
        fixup.name = "mNativeHandle";
        fixup.descriptor = "J";
        fixups.push_back(fixup);
        unit(0);  // field index operand
    }
    void constWideZero(uint16_t reg) {
        unit(static_cast<uint16_t>(kConstWide16 | (reg << 8)));
        unit(0);  // sign-extended 16-bit literal 0
    }
    // cmp-long dest, src1, src2 (23x): dest is a single int
    // register (-1/0/1), src1/src2 are wide register pairs.
    void cmpLong(uint16_t dest, uint16_t src1, uint16_t src2) {
        unit(static_cast<uint16_t>(kCmpLong | (dest << 8)));
        unit(static_cast<uint16_t>(src1 | (src2 << 8)));
    }
    // if-eqz reg, +offset (code units from this instruction);
    // returns the branch position for patching.
    uint32_t ifEqz(uint16_t reg) {
        uint32_t at = here();
        unit(static_cast<uint16_t>(kIfEqz | (reg << 8)));
        unit(0);
        return at;
    }
    void patchBranch(uint32_t at) {
        int32_t offset = static_cast<int32_t>(here()) -
                         static_cast<int32_t>(at);
        if (offset < -32768 || offset > 32767)
            detail::fail("peer branch offset out of range");
        code[at + 1] = static_cast<uint16_t>(offset);
    }
    void returnVoid() { unit(kReturnVoid); }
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
};

DexMethod method(std::string name, std::string descriptor,
                 uint32_t access, uint16_t registers, uint16_t ins,
                 uint16_t outs, Body body) {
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

}  // namespace

DexClass buildPeerClass(const PeerSpec& spec) {
    detail::validateBinaryName(spec.binaryName, "peer class");
    const std::string superBinary = spec.superBinary.empty()
                                        ? "java/lang/Object"
                                        : spec.superBinary;
    detail::validateBinaryName(superBinary, "peer superclass");
    if (superBinary == spec.binaryName)
        detail::fail("peer class " + spec.binaryName +
                     " cannot extend itself");
    const std::string selfDesc = detail::classDescriptorOf(spec.binaryName);
    const std::string superDesc = detail::classDescriptorOf(superBinary);

    DexClass cls;
    cls.binaryName = spec.binaryName;
    cls.superName = superBinary;
    cls.accessFlags = spec.accessFlags;
    cls.carrier = false;
    for (const std::string& iface : spec.interfaces) {
        detail::validateBinaryName(iface, "peer interface");
        cls.interfaces.push_back(iface);
    }

    std::set<std::string> fieldNames;
    if (!spec.staticHolder) {
        DexField handle;
        handle.name = "mNativeHandle";
        handle.type = "J";
        handle.accessFlags = kPrivate;
        cls.fields.push_back(handle);
        fieldNames.insert(handle.name);
    }
    for (const PeerFieldSpec& f : spec.fields) {
        if (f.name.empty())
            detail::fail("peer " + spec.binaryName + " field with no name");
        if (!fieldNames.insert(f.name).second)
            detail::fail("peer " + spec.binaryName +
                         " duplicate field " + f.name);
        detail::validateTypeDescriptor(f.descriptor, false,
                                       "peer field " + f.name);
        DexField field;
        field.name = f.name;
        field.type = f.descriptor;
        field.accessFlags = f.accessFlags;
        field.constantValue = f.constantValue;
        cls.fields.push_back(field);
    }

    std::set<std::pair<std::string, std::string>> methodKeys;
    auto addMethod = [&](DexMethod m) {
        if (!methodKeys.insert({m.name, m.descriptor}).second)
            detail::fail("peer " + spec.binaryName +
                         " duplicate method " + m.name + m.descriptor);
        cls.methods.push_back(std::move(m));
    };

    bool hasInjectedNoArgCtor = false;
    for (const DexMethod& extra : spec.extraMethods)
        if (extra.name == "<init>" && extra.descriptor == "()V" &&
            !extra.code.empty())
            hasInjectedNoArgCtor = true;
    if (!hasInjectedNoArgCtor) {
        // <init>()V: super chain only; the native half is
        // attached by the creator (slot handle + global ref)
        // right after NewObject, before the peer escapes. An
        // injected @code constructor (P7d, field/instance
        // initializers included) replaces this default.
        Body b;
        b.invoke(kInvokeDirect, superDesc, "<init>", "()V", {0});
        b.returnVoid();
        addMethod(method("<init>", "()V", kPublic | kConstructor, 1,
                         1, 1, std::move(b)));
    }
    if (!spec.staticHolder) {
    // Shared release path for release()/finalize(): idempotent,
    // a zero handle skips nativeRelease; the field is zeroed
    // either way so a stale peer reads handle 0. Register map
    // mirrors javac+d8 for the equivalent Java: v0/v1 handle
    // pair, v2/v3 zero pair, v4 cmp-long int result, v5 this.
    auto releaseBody = [&]() {
        Body b;
        b.fieldWide(kIgetWide, 0, 5, selfDesc);
        b.constWideZero(2);
        b.cmpLong(4, 0, 2);
        uint32_t branch = b.ifEqz(4);
        b.invoke(kInvokeStatic, selfDesc, "nativeRelease", "(J)V",
                 {0, 1});
        b.patchBranch(branch);
        b.fieldWide(kIputWide, 2, 5, selfDesc);
        return b;
    };
    {  // release()V: explicit release (S4-AT-32).
        Body b = releaseBody();
        b.returnVoid();
        addMethod(method("release", "()V", kPublic, 6, 1, 2,
                         std::move(b)));
    }
    {  // finalize()V: 终结兜底, same release path, then super.
        Body b = releaseBody();
        b.invoke(kInvokeSuper, superDesc, "finalize", "()V", {5});
        b.returnVoid();
        addMethod(method("finalize", "()V", kProtected, 6, 1, 2,
                         std::move(b)));
    }
    {  // private static native nativeRelease(J)V
        DexMethod m;
        m.name = "nativeRelease";
        m.descriptor = "(J)V";
        m.accessFlags = kPrivate | kStatic | kNative;
        addMethod(std::move(m));
    }
    }
    const bool lazyRegister = !spec.nativeLibName.empty();
    if (lazyRegister && !spec.staticHolder) {
        // private static native nativeRegister()V, bound by the
        // Java_<binary>_nativeRegister export (JNI name lookup),
        // not by the RegisterNatives table it installs.
        DexMethod m;
        m.name = "nativeRegister";
        m.descriptor = "()V";
        m.accessFlags = kPrivate | kStatic | kNative;
        addMethod(std::move(m));
    }
    // Lazy-registration prologue for <clinit>: load the library
    // (a no-op once loaded; makes a framework-first peer
    // instantiation work before the carrier runs), then bind the
    // RegisterNatives table. Register v0 is scratch: a coded
    // @code <clinit> body follows with its own allocation, and
    // branch offsets inside it are relative, so prepending only
    // shifts fixup/try/debug addresses by the prologue size.
    auto lazyPrologue = [&]() {
        Body b;
        if (!spec.devHotpatchCarrier.empty()) {
            // Dev hot-patch: the carrier's hpLoad picks the
            // pushed patch .so or the packaged library, once,
            // whichever entry point (carrier, receiver, peer)
            // touches native first.
            b.invoke(kInvokeStatic,
                     detail::classDescriptorOf(
                         spec.devHotpatchCarrier),
                     "hpLoad", "()V", {});
        } else {
            b.constStringJumbo(0, spec.nativeLibName);
            b.invoke(kInvokeStatic, "Ljava/lang/System;",
                     "loadLibrary", "(Ljava/lang/String;)V", {0});
        }
        if (!spec.staticHolder)
            b.invoke(kInvokeStatic, selfDesc, "nativeRegister", "()V",
                     {});
        return b;
    };
    bool hasCodedClinit = false;
    if (lazyRegister)
        for (const DexMethod& extra : spec.extraMethods)
            if (extra.name == "<clinit>" &&
                extra.descriptor == "()V" && !extra.code.empty())
                hasCodedClinit = true;
    if (lazyRegister && !hasCodedClinit) {
        Body b = lazyPrologue();
        b.returnVoid();
        addMethod(method("<clinit>", "()V",
                         kStatic | kConstructor, 1, 0, 1,
                         std::move(b)));
    }
    for (const DexMethod& extra : spec.extraMethods) {
        // Coded constructors (P7d injected @code constructors and
        // initializer-running default) and a coded <clinit>
        // (static field/initializer injection) are allowed;
        // native constructors/clinit are not.
        bool codedCtor = extra.name == "<init>" &&
                         !extra.code.empty() &&
                         !(extra.accessFlags & kNative) &&
                         !(extra.accessFlags & kStatic);
        bool codedClinit = extra.name == "<clinit>" &&
                           extra.descriptor == "()V" &&
                           !extra.code.empty() &&
                           (extra.accessFlags & kStatic) &&
                           !(extra.accessFlags & kNative);
        if (extra.name.empty() ||
            (extra.name == "<init>" && !codedCtor) ||
            (extra.name == "<clinit>" && !codedClinit) ||
            extra.name == "nativeRelease" || extra.name == "release" ||
            extra.name == "finalize" ||
            (lazyRegister && extra.name == "nativeRegister"))
            detail::fail("peer " + spec.binaryName +
                         " extra method name collides with the "
                         "generated lifecycle surface: " +
                         extra.name);
        detail::parseMethodDescriptor(extra.descriptor,
                                      "peer extra method " + extra.name);
        if (lazyRegister && codedClinit) {
            DexMethod merged = extra;
            Body prologue = lazyPrologue();
            const uint32_t shift =
                static_cast<uint32_t>(prologue.code.size());
            merged.code.insert(merged.code.begin(),
                               prologue.code.begin(),
                               prologue.code.end());
            for (DexRefFixup& fixup : merged.fixups)
                fixup.codeUnitOffset += shift;
            merged.fixups.insert(merged.fixups.begin(),
                                 prologue.fixups.begin(),
                                 prologue.fixups.end());
            for (DexTry& t : merged.tries) {
                t.startAddress += shift;
                t.endAddress += shift;
                for (auto& handler : t.handlers)
                    handler.second += shift;
                if (t.catchAllAddress)
                    *t.catchAllAddress += shift;
            }
            for (auto& pos : merged.debugPositions)
                pos.first += shift;
            if (merged.registersSize < 1) merged.registersSize = 1;
            if (merged.outsSize < 1) merged.outsSize = 1;
            addMethod(std::move(merged));
        } else {
            addMethod(extra);
        }
    }
    for (const PeerNativeMethodSpec& nm : spec.nativeMethods) {
        if (nm.name.empty() || nm.name == "<init>" ||
            nm.name == "nativeRelease" || nm.name == "release" ||
            nm.name == "finalize")
            detail::fail("peer " + spec.binaryName +
                         " native method name collides with the "
                         "generated lifecycle surface: " +
                         nm.name);
        detail::parseMethodDescriptor(nm.descriptor,
                                      "peer native method " + nm.name);
        DexMethod m;
        m.name = nm.name;
        m.descriptor = nm.descriptor;
        m.accessFlags = nm.accessFlags | kNative |
                        (nm.isStatic ? kStatic : 0);
        addMethod(std::move(m));
    }
    return cls;
}

}  // namespace aster::dex
