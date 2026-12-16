// P7a DEX peer classes (S4-AT-30/31/32/33): a .t class that needs
// a Java identity gets a generated DEX peer class. The peer extends
// the true Java superclass (Object when none), implements true
// interfaces, carries mNativeHandle (long slot handle into the
// native peer table, along the carrier shape), the Java-typed
// fields declared in @code members, and native method declarations
// that RegisterNatives binds to generated forwarding functions
// calling the .t method bodies on the native half. .t fields stay
// in the native struct; generated native accessor methods
// (nativeGet<field>/nativeSet<field>) cross the boundary.
//
// Lifecycle (S4-AT-32 (a)): the native half holds a global ref to
// the peer; release() (explicit, Java side) and finalize()
// (兜底) both call nativeRelease(handle), which invalidates the
// slot and deletes the global ref. A released handle reads back
// as 0 in mNativeHandle and forwarding on it is a no-op returning
// the zero value, never a dangling-pointer dereference.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "backend-dex/dex_model.h"

namespace aster::dex {

struct PeerFieldSpec {
    std::string name;
    std::string descriptor;  // Java field descriptor, e.g. "I"
    uint32_t accessFlags = 0x0002;  // private
    // P7b: .t constant fields carry their literal value.
    std::optional<DexValue> constantValue;
};

struct PeerNativeMethodSpec {
    std::string name;        // DEX/JNI name (may be non-ASCII)
    std::string descriptor;  // method descriptor
    uint32_t accessFlags = 0x0001;  // public; native added here
    bool isStatic = false;
};

struct PeerSpec {
    std::string binaryName;   // slash form, e.g. com/example/peer/Foo
    std::string superBinary;  // slash form; java/lang/Object default
    std::vector<std::string> interfaces;  // slash form
    uint32_t accessFlags = 0x0001;        // public (+abstract/final)
    std::vector<PeerFieldSpec> fields;    // Java-typed @code fields
    std::vector<PeerNativeMethodSpec> nativeMethods;
    // P7b: methods with real DEX bodies (degraded single-line code
    // leaves) and declared-only members (@code member methods whose
    // bodies land in P7d, declared native so leaf bodies can call
    // them; RegisterNatives traps them until then). Duplicate
    // name+descriptor against any other peer method is an error,
    // except a declared-only native that a real body replaces.
    std::vector<DexMethod> extraMethods;
    // Lazy registration (deep-gc 2026-12-13): when non-empty, the
    // peer class carries a private static native nativeRegister()V
    // and a <clinit> that System.loadLibrary(nativeLibName) then
    // calls it, so a Java-first instantiation (framework lifecycle,
    // fragment restore, layout inflation) binds the RegisterNatives
    // table on first class initialization instead of needing the
    // carrier bootstrap to register every peer eagerly. The native
    // side exports Java_<binary>_nativeRegister for kept peers.
    // Empty = no hook (historical shape; eager registration only).
    std::string nativeLibName;
    // Static holder (R3, 2026-12-14): a proxy-owner holder class
    // whose only members are static leaf bodies and fields, with
    // no native method to bind. It carries no mNativeHandle, no
    // release/finalize/nativeRelease/nativeRegister, and its
    // <clinit> only loadLibrarys: the leaf glue resolves the
    // class by FindClass and calls the static bodies by name.
    // The driver sets this only when the peer has no forwarding
    // methods at all; anything else keeps the full lifecycle.
    bool staticHolder = false;
    // Dev hot-patch (2026-12-16): when non-empty (the carrier
    // activity's binary name), the <clinit> lazy prologue calls
    // <carrier>.hpLoad() instead of System.loadLibrary, so a
    // framework-first peer instantiation loads the same patch
    // .so the carrier would (never a second copy of the
    // packaged library beside it). Empty = loadLibrary.
    std::string devHotpatchCarrier;
};

// Build one peer DexClass: <init> (super chain), release(),
// finalize(), private static native nativeRelease(J)V, the spec
// fields plus mNativeHandle:J, and the spec native methods.
// With nativeLibName set it also carries nativeRegister()V and
// the lazy-registration <clinit> (prepended to a coded @code
// <clinit> when one exists).
// Throws aster::Error on a malformed spec (bad binary name,
// duplicate member, mNativeHandle collision).
DexClass buildPeerClass(const PeerSpec& spec);

}  // namespace aster::dex
