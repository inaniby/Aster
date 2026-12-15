// P4 DEX emitter + multidex partition. Written from the DEX format
// specification against the DexClass model; tiecc's backend-dex is a
// behavioural reference only (S4-AT-19 (a): no code copied).
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "backend-dex/dex_model.h"
#include "common/common.h"

namespace aster::dex {

// Exact reference-table sizes a class set would produce in one DEX.
DexRefCounts countDexRefs(const std::vector<DexClass>& classes);

// Emit one dex 038 file. Throws aster::Error on a malformed model or a
// reference table over the u16 index limit; never truncates silently.
DexFile emitDexFile(const std::vector<DexClass>& classes,
                    uint32_t dexVersion = 38);

// Partition into DEX-sized groups. Classes named in mainClassNames
// (binary names) are forced into the first group; every group stays at
// or under maxRefs for types/protos/fields/methods. Deterministic for
// a given input order. Throws when one class alone exceeds the limit
// or the forced main set does.
std::vector<std::vector<DexClass>> partitionDexClasses(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames,
    uint32_t maxRefs = 65535);

// DEX class pruning (dex-gc): reachability from named roots over
// the reference graph one class contributes to a DEX file
// (superclass/interfaces, field/method descriptors, code fixups,
// exception-handler types, annotations incl. Signature/Throws/
// EnclosingClass/MemberClasses values, static constant values).
// String constants are reflection edges: a string exactly naming a
// defined class (dotted, slash or descriptor form) or embedding a
// descriptor (generic Signature text) keeps that class, because
// Class.forName / layout inflation / fragment restore resolve such
// names at runtime with no static reference. An inner class also
// keeps its outer class. Methods of a kept class are all retained:
// virtual/interface dispatch, framework callbacks, JNI name lookup
// and reflection reach methods no static edge names, so method
// pruning inside a kept class would need keep rules this pass does
// not have. A root that is not defined in the class set is an
// error naming the root (fail-closed: never silently ship a package
// whose entry class was pruned or never existed).
struct DexGcReport {
    size_t totalClasses = 0;
    size_t keptClasses = 0;
    size_t rootClasses = 0;
    // Kept only through a string-constant (reflection) edge.
    size_t reflectionKept = 0;
    std::vector<std::string> prunedNames;  // binary names, input order
    // R0 keep-alive reasons: kept binary name -> "root" or
    // "<parent binary> via type-ref|reflection-string|outer-class",
    // the first edge that reached it; walk parents to a root.
    std::map<std::string, std::string> keepReasons;
};
struct DexGcResult {
    std::vector<DexClass> classes;  // kept, input order preserved
    DexGcReport report;
};
DexGcResult pruneDexClasses(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& rootBinaryNames,
    const std::map<std::string, std::string>& rootReasons = {});

// Member-level pruning inside kept classes (deep-gc 2026-12-13,
// peer entry refinement 2026-12-14): unreferenced methods/
// fields of a kept class are dropped only when no keep rule can
// reach them. A member is kept when it is referenced by a kept
// class's code fixup, is a constructor / <clinit> / native /
// abstract, overrides or is overridden within the kept
// hierarchy, is public/protected on a class with an external
// (framework) supertype or on an entry (root) class, belongs to
// an annotation type, is a serialization / Parcelable / enum /
// Object-dispatch surface name (finalize/clone/toString/equals/
// hashCode reach any Object subclass through the framework), or
// its name appears in nameRoots (names the shipped native code
// holds as strings -- JNI GetMethodID/GetFieldID and leaf
// lookups resolve members by name with no DEX edge) or as a
// string constant in a kept class (reflection by name).
// Everything else nothing references is pruned; empty bodies
// and empty classes are counted in the report whether kept or
// pruned, so the size accounting names them instead of hiding
// them in the class total. Peer classes are NOT entry classes
// for this pass: an Object-super peer's public Java methods are
// reachable only through the edges above, and treating every
// peer as an entry kept all 608 template methods.
struct DexMemberGcReport {
    size_t methodsTotal = 0, methodsKept = 0;
    size_t fieldsTotal = 0, fieldsKept = 0;
    size_t emptyMethodsKept = 0, emptyMethodsPruned = 0;
    size_t emptyClassesKept = 0;
    uint64_t codeBytesPruned = 0;
};
DexMemberGcReport pruneDexMembers(
    std::vector<DexClass>& classes,
    const std::vector<std::string>& entryBinaryNames,
    const std::set<std::string>& nameRoots = {});

// Joint class+member reachability (peer method-level, 2026-12-14).
// The class-only closure above roots a peer class from any type
// reference in a kept class -- including descriptors of methods
// nothing calls -- and the kept peer then roots its whole
// RegisterNatives forwarding table on the native side, whose .t
// methods root further peers: a self-amplifying ring that kept 19
// peers / 32 DEX classes for a two-call template demo whose device
// log registers 2 peers. This pass decides classes and members in
// one worklist so dead members contribute no edges:
//
//   generated classes (compiler peer/holder classes and their
//   inner classes, named by the caller) are strict: a member is
//   kept only by an explicit member root (native leaf/forwarding
//   glue the native link kept), a name root, a code fixup from a
//   kept method, hierarchy dispatch from a kept method, the
//   framework surface (public/protected on an external
//   supertype/interface or an entry class, Object-dispatch,
//   Serializable/Parcelable/enum names), or peer lifecycle
//   (<clinit>/nativeRegister/nativeRelease/release/finalize/
//   mNativeHandle). Abstract/native alone do not keep a generated
//   member. A generated class is kept only by a strong edge: a
//   root, a kept class's supertype/interface/outer class, a code
//   fixup (type/method/field owner) from a kept method, an
//   annotation or constant value on a kept class/member, a
//   reflection string in kept code, or a member root. A mere
//   descriptor mention (parameter/return/field type of a kept
//   member) does NOT keep a generated class: DEX type_ids may
//   name undefined classes, ART resolves them lazily, and an
//   instance of the type can only arrive through a creation or
//   framework path that is itself a strong edge above.
//   Non-generated classes keep the conservative rules of the two
//   passes above (native/abstract kept, descriptor mentions root
//   non-generated classes), because dependency/extra_java classes
//   are a Java surface reflection and the framework reach by
//   rules this pass cannot enumerate. Fail-closed throughout: a
//   root or member root naming an undefined class/member is an
//   error, never a silent prune around it.
struct DexJointOptions {
    std::vector<std::string> roots;
    std::map<std::string, std::string> rootReasons;
    std::vector<std::string> entryClasses;
    std::set<std::string> nameRoots;
    // Member names resource XML / manifest fragments name
    // (android:onClick and kin resolve by reflection with no DEX
    // or native edge): these root generated members by name,
    // unlike the broad .so string pool in nameRoots.
    std::set<std::string> reflectionNames;
    std::set<std::string> generatedClasses;
    // (binary, name, descriptor) members native code reaches by
    // name with no DEX edge (leaf glue, forwarding glue, create,
    // self-test). Keeping one keeps its owner class.
    std::set<std::tuple<std::string, std::string, std::string>>
        methodRoots;
    std::set<std::tuple<std::string, std::string, std::string>>
        fieldRoots;
};
struct DexJointResult {
    std::vector<DexClass> classes;  // kept, members pruned
    DexGcReport report;
    DexMemberGcReport member;  // totals over kept classes
    std::set<std::tuple<std::string, std::string, std::string>>
        keptMethods;
    std::set<std::tuple<std::string, std::string, std::string>>
        keptFields;
};
DexJointResult pruneDexJoint(const std::vector<DexClass>& classes,
                             const DexJointOptions& options);

// Partition + emit. classes[0] of the result is classes.dex.
std::vector<DexFile> emitDexFiles(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames,
    uint32_t maxRefs = 65535, uint32_t dexVersion = 38);

}  // namespace aster::dex
