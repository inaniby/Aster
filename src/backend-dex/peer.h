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
};

// Build one peer DexClass: <init> (super chain), release(),
// finalize(), private static native nativeRelease(J)V, the spec
// fields plus mNativeHandle:J, and the spec native methods.
// Throws aster::Error on a malformed spec (bad binary name,
// duplicate member, mNativeHandle collision).
DexClass buildPeerClass(const PeerSpec& spec);

}  // namespace aster::dex
