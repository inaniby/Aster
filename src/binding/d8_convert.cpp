// D8 subset converter: JVM class files -> dex::DexClass model
// (S4-AT-6 (a)). The common JVM instruction set is converted;
// jsr/ret/method-handle/method-type/dynamic constants and anything
// else outside the subset raise a named Error, never a silent drop.
// invokedynamic is desugared (LambdaMetafactory -> synthetic lambda
// class, StringConcatFactory -> StringBuilder chain; any other
// bootstrap is a named error): ART ships neither factory class, so
// native DEX invoke-custom cannot carry those bootstraps -- this is
// the same reason D8 desugars lambdas even at minSdk 26.
//
// Register layout per method:
//   [0..8)            scratch (dup family, 4-bit-field fallbacks)
//   [8..)             operand-stack slots (one register per stack word)
//   then              invoke argument staging (contiguous, /range form)
//   then              multianewarray temporaries
//   then              non-parameter locals
//   last insSize      parameters (this + args, category-2 = pair)
// Branch widths and switch payload placement are resolved by
// iterating emission to a fixpoint (sizes only grow from the minimum,
// so offsets converge).
#include "binding/d8_convert.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string_view>
#include <unordered_map>

#include "binding/binding_internal.h"

namespace aster::binding {
namespace {

// Cold d8-convert CPU round (2026-12-16): the converter ran
// ~1.9k classes / ~17k methods with a heap allocation per
// instruction several times over (stack-vector copies in the
// simulator, constant-pool string copies on every field/invoke
// in simulation + layout + emission, fixup strings rebuilt on
// every fixpoint iteration, a red-black map/set scan over all
// input classes). Now: constant-pool references are string
// views into the class file, parameter kinds sit in a small
// inline buffer, stack-before states live in one flat arena,
// the first fixpoint iteration only counts code units (fixup
// strings materialise on the confirming iteration), and the
// input scan is hash-based. No semantic change: emitted code,
// fixups, tries, debug positions and diagnostics are identical.

[[noreturn]] void fail(const std::string& msg) {
    throw Error("d8: " + msg);
}

// --- descriptor kinds --------------------------------------------------------

enum class Kind { Int, Float, Long, Double, Ref, Top };

int kindWidth(Kind k) { return (k == Kind::Long || k == Kind::Double) ? 2 : 1; }

Kind kindOfDescriptor(std::string_view descriptor) {
    if (descriptor.empty()) fail("empty descriptor");
    switch (descriptor[0]) {
        case 'J': return Kind::Long;
        case 'D': return Kind::Double;
        case 'F': return Kind::Float;
        case 'L': case '[': return Kind::Ref;
        case 'V': fail("void has no value kind");
        default: return Kind::Int;
    }
}

// Descriptor of a binary name (detail::descriptorOf shape, on a
// view so callers need not copy the name first).
std::string descriptorOf(std::string_view binaryName) {
    if (binaryName.empty() || binaryName[0] == '[')
        return std::string(binaryName);
    if (binaryName.size() == 1 &&
        std::string_view("ZBCSIFJD").find(binaryName[0]) !=
            std::string_view::npos)
        return std::string(binaryName);
    std::string out;
    out.reserve(binaryName.size() + 2);
    out.push_back('L');
    out.append(binaryName);
    out.push_back(';');
    return out;
}


// --- invokedynamic desugar plan ------------------------------------------------
//
// A resolved call site. Lambda sites get a synthetic class named
// <host>$$ExternalSyntheticLambda<N> (the D8 naming shape) holding
// the captured values in f$0.. fields; its SAM method adapts the
// captures + SAM arguments to the implementation handle and invokes
// it. String-concat sites emit a StringBuilder chain inline.

struct DescriptorParts {
    std::vector<std::string> params;
    std::string ret;
};

std::string oneType(std::string_view descriptor, size_t& pos,
                    const std::string& where) {
    if (pos >= descriptor.size())
        fail("malformed descriptor '" + std::string(descriptor) +
             "' (" + where + ")");
    size_t start = pos;
    while (pos < descriptor.size() && descriptor[pos] == '[') pos++;
    if (pos >= descriptor.size())
        fail("malformed descriptor '" + std::string(descriptor) +
             "' (" + where + ")");
    char head = descriptor[pos];
    if (head == 'L') {
        size_t semi = descriptor.find(';', pos + 1);
        if (semi == std::string_view::npos)
            fail("malformed descriptor '" + std::string(descriptor) +
                 "' (" + where + ")");
        pos = semi + 1;
    } else if (std::string_view("ZBCSIFJDV").find(head) !=
               std::string_view::npos) {
        pos++;
    } else {
        fail("malformed descriptor '" + std::string(descriptor) +
             "' (" + where + ")");
    }
    return std::string(descriptor.substr(start, pos - start));
}

DescriptorParts splitDescriptor(std::string_view descriptor,
                                const std::string& where) {
    if (descriptor.empty() || descriptor[0] != '(')
        fail("malformed method descriptor '" +
             std::string(descriptor) + "' (" + where + ")");
    DescriptorParts parts;
    size_t pos = 1;
    while (pos < descriptor.size() && descriptor[pos] != ')')
        parts.params.push_back(oneType(descriptor, pos, where));
    if (pos >= descriptor.size())
        fail("malformed method descriptor '" +
             std::string(descriptor) + "' (" + where + ")");
    pos++;  // ')'
    parts.ret = oneType(descriptor, pos, where);
    if (pos != descriptor.size())
        fail("malformed method descriptor '" +
             std::string(descriptor) + "' (" + where + ")");
    for (const std::string& param : parts.params)
        if (param == "V")
            fail("void parameter in descriptor '" +
                 std::string(descriptor) + "' (" + where + ")");
    return parts;
}

int typeWidth(std::string_view type) {
    return (type == "J" || type == "D") ? 2 : 1;
}
bool isRefType(std::string_view type) {
    return !type.empty() && (type[0] == 'L' || type[0] == '[');
}
std::string binaryOfType(std::string_view type) {
    // Lfoo/Bar; -> foo/Bar; anything else -> empty.
    if (type.size() > 2 && type[0] == 'L' && type.back() == ';')
        return std::string(type.substr(1, type.size() - 2));
    return "";
}
std::string packageOf(std::string_view binaryName) {
    size_t slash = binaryName.rfind('/');
    return slash == std::string_view::npos
               ? std::string()
               : std::string(binaryName.substr(0, slash));
}

using ClassLookup =
    std::unordered_map<std::string_view, const ClassFile*>;

struct IndySite {
    enum class Kind { Lambda, StringConcat };
    Kind kind = Kind::Lambda;
    std::string name;        // indy NameAndType name (SAM name)
    std::string descriptor;  // indy descriptor: (captures)result
    std::vector<std::string> captures;
    std::string resultType;
    // Lambda:
    std::string samDescriptor;
    std::string instantiatedDescriptor;
    std::vector<std::string> bridgeDescriptors;
    std::vector<std::string> markerInterfaces;  // binary names
    uint8_t implKind = 0;  // REF_* kind of the impl handle
    uint8_t implRefTag = 0;
    std::string implOwner;       // binary name
    std::string implName;
    std::string implDescriptor;  // method descriptor, or field type
    std::vector<std::string> implParams;  // handle parameter types
    std::string implReturn;               // handle return / field type
    std::string syntheticName;            // binary name
    // Direct DEX invoke opcode for the impl (0x74..0x78), or 0 when
    // the call routes through a host accessor (super/protected impl
    // the synthetic class cannot reach directly).
    uint8_t directInvokeOp = 0;
    std::string accessorName;  // host accessor method name, if any
    // String concat:
    std::string recipe;
    struct ConstArg {
        uint8_t tag = 0;
        std::string text;  // string value / class binary name
        uint64_t bits = 0;
    };
    std::vector<ConstArg> constArgs;
    std::string key;  // dedup identity within the host class
};

struct ClassPlan {
    std::vector<IndySite> sites;  // distinct sites, first-use order
    std::map<uint16_t, size_t> siteByCp;
    // Host members whose private access is widened so the synthetic
    // lambda class (same package) can reach them: (name, descriptor).
    std::set<std::pair<std::string, std::string>> widenMethods;
    std::set<std::pair<std::string, std::string>> widenFields;
    uint32_t indyCpSites = 0;
};

// Constant-pool access for site resolution, with named failures.
struct CpView {
    const ClassFile& cls;
    std::string where;
    [[noreturn]] void failHere(const std::string& msg) const {
        fail(where + ": " + msg);
    }
    const Constant& constant(uint16_t index) const {
        if (index == 0 || index >= cls.constants.size() ||
            cls.constants[index].tag == 0)
            failHere("bad constant pool index " +
                     std::to_string(index));
        return cls.constants[index];
    }
    std::string utf8(uint16_t index) const {
        const Constant& c = constant(index);
        if (c.tag != 1) failHere("expected Utf8 constant");
        return c.utf8;
    }
    std::string className(uint16_t index) const {
        const Constant& c = constant(index);
        if (c.tag != 7) failHere("expected Class constant");
        return utf8(c.a);
    }
    struct Ref {
        std::string owner, name, descriptor;
        uint8_t tag;
    };
    Ref ref(uint16_t index) const {
        const Constant& c = constant(index);
        if (c.tag != 9 && c.tag != 10 && c.tag != 11)
            failHere("expected field/method reference constant, got tag " +
                     std::to_string(c.tag));
        const Constant& nat = constant(c.b);
        if (nat.tag != 12) failHere("expected NameAndType constant");
        std::string owner = className(c.a);
        if (!owner.empty() && owner[0] == '[')
            owner = "java/lang/Object";
        return {owner, utf8(nat.a), utf8(nat.b), c.tag};
    }
    // MethodHandle constant -> (reference kind, target ref).
    std::pair<uint8_t, Ref> methodHandle(uint16_t index) const {
        const Constant& c = constant(index);
        if (c.tag != 15)
            failHere("expected MethodHandle constant, got tag " +
                     std::to_string(c.tag));
        return {uint8_t(c.a), ref(c.b)};
    }
    std::string methodType(uint16_t index) const {
        const Constant& c = constant(index);
        if (c.tag != 16)
            failHere("expected MethodType constant, got tag " +
                     std::to_string(c.tag));
        return utf8(c.a);
    }
};

// Access flags of the impl member, searched through the input
// classes (superclasses and interfaces included, since a reference
// may name a subclass). Returns -1 when the owner is not an input
// class (platform type: callers assume public).
int implAccessFlags(const ClassLookup& lookup, const IndySite& site) {
    std::vector<std::string_view> work{site.implOwner};
    std::set<std::string_view> seen;
    bool ownerKnown = false;
    while (!work.empty()) {
        std::string_view name = work.back();
        work.pop_back();
        if (!seen.insert(name).second) continue;
        auto it = lookup.find(name);
        if (it == lookup.end()) continue;
        ownerKnown = true;
        const ClassFile& cls = *it->second;
        if (site.implKind >= 1 && site.implKind <= 4) {
            for (const ClassField& f : cls.fields)
                if (f.name == site.implName &&
                    f.descriptor == site.implDescriptor)
                    return f.accessFlags;
        } else {
            for (const ClassMethod& m : cls.methods)
                if (m.name == site.implName &&
                    m.descriptor == site.implDescriptor)
                    return m.accessFlags;
        }
        if (!cls.superName.empty()) work.push_back(cls.superName);
        for (const std::string& iface : cls.interfaces)
            work.push_back(iface);
    }
    return ownerKnown ? -2 : -1;  // -2: known owner, member inherited
                                  // from a platform type
}

// Is `ancestor` on host's superclass chain (input classes only; the
// chain may end at a platform class named as a superclass)?
bool hostExtends(const ClassLookup& lookup, const ClassFile& host,
                 const std::string& ancestor) {
    std::string_view cur = host.binaryName;
    std::set<std::string_view> seen;
    while (!cur.empty() && seen.insert(cur).second) {
        if (cur == ancestor) return true;
        auto it = lookup.find(cur);
        if (it == lookup.end()) return false;
        cur = it->second->superName;
    }
    return false;
}


// Decide how the synthetic lambda class reaches the impl: directly,
// by widening a private host member, or through a host accessor
// (super-method and protected impls). Anything unreachable is a
// named error, never a silent miscompile.
void planLambdaAccess(const ClassFile& host, const ClassLookup& lookup,
                      ClassPlan& plan, IndySite& site,
                      const std::string& where) {
    auto failHere = [&](const std::string& msg) {
        throw Error("d8: " + where + ": invokedynamic lambda impl " +
                    site.implOwner + "." + site.implName +
                    site.implDescriptor + " " + msg);
    };
    int access = implAccessFlags(lookup, site);
    bool isPrivate = access >= 0 && (access & 0x0002);
    bool isProtected = access >= 0 && (access & 0x0004);
    bool isPublic = access < 0 || (access & 0x0001);
    bool samePackage =
        packageOf(site.implOwner) == packageOf(host.binaryName);
    bool ownerIsHost = site.implOwner == host.binaryName;
    bool hostIsInterface = host.accessFlags & 0x0200;
    bool field = site.implKind >= 1 && site.implKind <= 4;

    auto widen = [&]() {
        if (field)
            plan.widenFields.insert({site.implName, site.implDescriptor});
        else
            plan.widenMethods.insert({site.implName, site.implDescriptor});
    };
    auto accessor = [&]() {
        // Name assigned by the caller (needs the plan-wide counter).
        site.accessorName = "\001accessor";
        // The accessor lives in the host, so its receiver parameter
        // is the host type (invoke-super / protected access verify
        // against the caller's class, not the impl owner).
        if ((site.implKind == 1 || site.implKind == 3 ||
             site.implKind == 5 || site.implKind == 7 ||
             site.implKind == 9) &&
            !site.implParams.empty())
            site.implParams[0] = descriptorOf(host.binaryName);
    };

    switch (site.implKind) {
        case 1: case 2: case 3: case 4:  // field get/put
            if (isPrivate && ownerIsHost) { widen(); return; }
            if (isPrivate)
                failHere("is private in another class (nestmate access "
                         "has no DEX form; outside the D8 subset)");
            if (isPublic || samePackage) return;
            if (isProtected && hostExtends(lookup, host, site.implOwner)) {
                accessor();
                return;
            }
            failHere("is not accessible from the synthetic lambda class "
                     "(outside the D8 subset)");
            return;
        case 5:  // REF_invokeVirtual
            site.directInvokeOp = 0x74;
            if (isPrivate && ownerIsHost) { widen(); return; }
            if (isPrivate)
                failHere("is private in another class (outside the D8 "
                         "subset)");
            if (isPublic || samePackage) return;
            if (isProtected && hostExtends(lookup, host, site.implOwner)) {
                accessor();
                return;
            }
            failHere("is not accessible from the synthetic lambda class "
                     "(outside the D8 subset)");
            return;
        case 6:  // REF_invokeStatic
            site.directInvokeOp = 0x77;
            if (isPrivate && ownerIsHost) { widen(); return; }
            if (isPrivate)
                failHere("is private in another class (outside the D8 "
                         "subset)");
            if (isPublic || samePackage) return;
            if (isProtected && hostExtends(lookup, host, site.implOwner)) {
                accessor();
                return;
            }
            failHere("is not accessible from the synthetic lambda class "
                     "(outside the D8 subset)");
            return;
        case 7:  // REF_invokeSpecial
            if (ownerIsHost && isPrivate) {
                // Private host method: widen to package-private final
                // synthetic and invoke-virtual (final keeps the
                // non-virtual dispatch the special call had). A
                // private interface method widens to public instead.
                widen();
                site.directInvokeOp = hostIsInterface ? 0x78 : 0x74;
                return;
            }
            if (ownerIsHost)
                failHere("is an invokespecial target in the host class "
                         "but is not private (outside the D8 subset)");
            if (isPrivate)
                failHere("is private in another class (outside the D8 "
                         "subset)");
            // Superclass / superinterface method: only the host can
            // issue the invokespecial, via an accessor.
            accessor();
            return;
        case 8:  // REF_newInvokeSpecial (constructor reference)
            site.directInvokeOp = 0x76;
            if (isPrivate && ownerIsHost) { widen(); return; }
            if (isPrivate)
                failHere("is a private constructor of another class "
                         "(outside the D8 subset)");
            if (isPublic || samePackage) return;
            if (isProtected && hostExtends(lookup, host, site.implOwner)) {
                accessor();
                return;
            }
            failHere("is not accessible from the synthetic lambda class "
                     "(outside the D8 subset)");
            return;
        case 9:  // REF_invokeInterface
            site.directInvokeOp = 0x78;
            if (isPrivate && ownerIsHost) { widen(); return; }
            if (isPrivate)
                failHere("is private in another class (outside the D8 "
                         "subset)");
            if (isPublic || samePackage) return;
            failHere("is not accessible from the synthetic lambda class "
                     "(outside the D8 subset)");
            return;
        default:
            failHere("has unknown method-handle kind " +
                     std::to_string(site.implKind) +
                     " (outside the D8 subset)");
    }
}

IndySite resolveIndySite(const ClassFile& host,
                         const ClassLookup& lookup, ClassPlan& plan,
                         uint16_t cpIndex, const std::string& where) {
    CpView cp{host, where};
    const Constant& indy = cp.constant(cpIndex);
    if (indy.tag != 18)
        cp.failHere("invokedynamic operand is not an InvokeDynamic "
                    "constant (tag " +
                    std::to_string(indy.tag) + ")");
    const Constant& nat = cp.constant(indy.b);
    if (nat.tag != 12)
        cp.failHere("invokedynamic name-and-type is not a NameAndType "
                    "constant");
    IndySite site;
    site.name = cp.utf8(nat.a);
    site.descriptor = cp.utf8(nat.b);
    DescriptorParts indyParts = splitDescriptor(site.descriptor, where);
    site.captures = indyParts.params;
    site.resultType = indyParts.ret;
    if (indy.a >= host.bootstrapMethods.size())
        cp.failHere("invokedynamic has no BootstrapMethods entry " +
                    std::to_string(indy.a) +
                    " (outside the D8 subset)");
    const BootstrapMethod& bsm = host.bootstrapMethods[indy.a];
    auto [bsmKind, bsmRef] = cp.methodHandle(bsm.methodRef);
    if (bsmKind != 6)
        cp.failHere("invokedynamic bootstrap handle kind " +
                    std::to_string(bsmKind) +
                    " is not REF_invokeStatic (outside the D8 subset)");

    if (bsmRef.owner == "java/lang/invoke/LambdaMetafactory" &&
        (bsmRef.name == "metafactory" ||
         bsmRef.name == "altMetafactory")) {
        site.kind = IndySite::Kind::Lambda;
        if (binaryOfType(site.resultType).empty())
            cp.failHere("invokedynamic lambda result type " +
                        site.resultType +
                        " is not a functional interface (outside the "
                        "D8 subset)");
        if (bsm.arguments.size() < 3)
            cp.failHere("LambdaMetafactory bootstrap has " +
                        std::to_string(bsm.arguments.size()) +
                        " arguments, expected at least 3");
        site.samDescriptor = cp.methodType(bsm.arguments[0]);
        auto [implKind, implRef] = cp.methodHandle(bsm.arguments[1]);
        site.implKind = implKind;
        site.implRefTag = implRef.tag;
        site.implOwner = implRef.owner;
        site.implName = implRef.name;
        site.implDescriptor = implRef.descriptor;
        site.instantiatedDescriptor = cp.methodType(bsm.arguments[2]);
        if (bsmRef.name == "metafactory") {
            if (bsm.arguments.size() != 3)
                cp.failHere("LambdaMetafactory.metafactory bootstrap "
                            "has " +
                            std::to_string(bsm.arguments.size()) +
                            " arguments, expected 3");
        } else {
            // altMetafactory: flags, then marker interfaces and
            // bridge method types as flagged.
            if (bsm.arguments.size() < 4)
                cp.failHere("LambdaMetafactory.altMetafactory "
                            "bootstrap is missing its flags argument");
            const Constant& flagsConst = cp.constant(bsm.arguments[3]);
            if (flagsConst.tag != 3)
                cp.failHere("altMetafactory flags argument is not an "
                            "Integer constant");
            int32_t flags = int32_t(uint32_t(flagsConst.bits));
            size_t at = 4;
            auto nextInt = [&](const char* what) {
                if (at >= bsm.arguments.size())
                    cp.failHere(std::string("altMetafactory ") + what +
                                " count is missing");
                const Constant& c = cp.constant(bsm.arguments[at++]);
                if (c.tag != 3)
                    cp.failHere(std::string("altMetafactory ") + what +
                                " count is not an Integer constant");
                return int32_t(uint32_t(c.bits));
            };
            if (flags & 0x1)
                cp.failHere("serializable lambda (altMetafactory "
                            "FLAG_SERIALIZABLE) is outside the D8 "
                            "subset");
            if (flags & 0x2) {
                int32_t count = nextInt("marker interface");
                for (int32_t i = 0; i < count; ++i) {
                    if (at >= bsm.arguments.size())
                        cp.failHere("altMetafactory marker interface "
                                    "list is truncated");
                    site.markerInterfaces.push_back(
                        cp.className(bsm.arguments[at++]));
                }
            }
            if (flags & 0x4) {
                int32_t count = nextInt("bridge");
                for (int32_t i = 0; i < count; ++i) {
                    if (at >= bsm.arguments.size())
                        cp.failHere("altMetafactory bridge list is "
                                    "truncated");
                    site.bridgeDescriptors.push_back(
                        cp.methodType(bsm.arguments[at++]));
                }
            }
            if (flags & ~0x7)
                cp.failHere("altMetafactory flags " +
                            std::to_string(flags) +
                            " carry unknown bits (outside the D8 "
                            "subset)");
        }
        DescriptorParts sam = splitDescriptor(site.samDescriptor, where);
        splitDescriptor(site.instantiatedDescriptor, where);
        for (const std::string& bridge : site.bridgeDescriptors)
            splitDescriptor(bridge, where);
        // Impl handle parameter/return types. Field handles carry a
        // field type; the handle type adds the receiver (instance
        // kinds) and the value (setters).
        bool field = site.implKind >= 1 && site.implKind <= 4;
        if (field) {
            size_t pos = 0;
            std::string fieldType =
                oneType(site.implDescriptor, pos, where);
            if (pos != site.implDescriptor.size() || fieldType == "V")
                cp.failHere("lambda impl field descriptor '" +
                            site.implDescriptor + "' is malformed");
            bool isStatic = site.implKind == 2 || site.implKind == 4;
            bool isSetter = site.implKind == 3 || site.implKind == 4;
            if (!isStatic)
                site.implParams.push_back(
                    descriptorOf(site.implOwner));
            if (isSetter) site.implParams.push_back(fieldType);
            site.implReturn = isSetter ? "V" : fieldType;
        } else {
            DescriptorParts impl =
                splitDescriptor(site.implDescriptor, where);
            site.implParams = impl.params;
            if (site.implKind == 5 || site.implKind == 7 ||
                site.implKind == 9) {
                // Instance handle type includes the receiver first.
                site.implParams.insert(site.implParams.begin(),
                                       descriptorOf(site.implOwner));
            }
            site.implReturn = site.implKind == 8
                                  ? descriptorOf(site.implOwner)
                                  : impl.ret;
            if (site.implKind == 8 && site.implName != "<init>")
                cp.failHere("REF_newInvokeSpecial impl is not a "
                            "constructor: " +
                            site.implOwner + "." + site.implName);
        }
        if (site.implParams.size() !=
            site.captures.size() + sam.params.size())
            cp.failHere("invokedynamic lambda impl takes " +
                        std::to_string(site.implParams.size()) +
                        " arguments but captures + SAM supply " +
                        std::to_string(site.captures.size() +
                                       sam.params.size()));
        planLambdaAccess(host, lookup, plan, site, where);
    } else if (bsmRef.owner == "java/lang/invoke/StringConcatFactory" &&
               (bsmRef.name == "makeConcat" ||
                bsmRef.name == "makeConcatWithConstants")) {
        site.kind = IndySite::Kind::StringConcat;
        if (site.resultType != "Ljava/lang/String;")
            cp.failHere("StringConcatFactory result type " +
                        site.resultType + " is not String");
        if (bsmRef.name == "makeConcat") {
            if (!bsm.arguments.empty())
                cp.failHere("StringConcatFactory.makeConcat bootstrap "
                            "must have no arguments");
            for (size_t i = 0; i < site.captures.size(); ++i)
                site.recipe.push_back('\x01');
        } else {
            if (bsm.arguments.empty())
                cp.failHere("StringConcatFactory."
                            "makeConcatWithConstants bootstrap is "
                            "missing its recipe argument");
            const Constant& recipeConst = cp.constant(bsm.arguments[0]);
            if (recipeConst.tag != 8)
                cp.failHere("string concat recipe argument is not a "
                            "String constant");
            site.recipe = cp.utf8(recipeConst.a);
            for (size_t i = 1; i < bsm.arguments.size(); ++i) {
                const Constant& c = cp.constant(bsm.arguments[i]);
                IndySite::ConstArg arg;
                arg.tag = c.tag;
                arg.bits = c.bits;
                if (c.tag == 8)
                    arg.text = cp.utf8(c.a);
                else if (c.tag == 7)
                    arg.text = cp.className(c.a);
                else if (c.tag != 3 && c.tag != 4 && c.tag != 5 &&
                         c.tag != 6)
                    cp.failHere("string concat constant argument tag " +
                                std::to_string(c.tag) +
                                " is outside the D8 subset");
                site.constArgs.push_back(std::move(arg));
            }
        }
        size_t argPlaceholders = 0, constPlaceholders = 0;
        for (char ch : site.recipe) {
            if (ch == '\x01') argPlaceholders++;
            if (ch == '\x02') constPlaceholders++;
        }
        if (argPlaceholders != site.captures.size())
            cp.failHere("string concat recipe has " +
                        std::to_string(argPlaceholders) +
                        " argument placeholders for " +
                        std::to_string(site.captures.size()) +
                        " arguments");
        if (constPlaceholders > site.constArgs.size())
            cp.failHere("string concat recipe has " +
                        std::to_string(constPlaceholders) +
                        " constant placeholders for " +
                        std::to_string(site.constArgs.size()) +
                        " constants");
    } else {
        cp.failHere("invokedynamic bootstrap " + bsmRef.owner + "." +
                    bsmRef.name + bsmRef.descriptor +
                    " is outside the D8 subset (only "
                    "LambdaMetafactory and StringConcatFactory are "
                    "desugared)");
    }

    // Dedup identity: everything that shapes the generated code.
    site.key = site.descriptor + "|" + site.name + "|" +
               site.samDescriptor + "|" +
               site.instantiatedDescriptor + "|" +
               std::to_string(site.implKind) + "|" + site.implOwner +
               "." + site.implName + site.implDescriptor + "|" +
               site.recipe;
    for (const std::string& m : site.markerInterfaces)
        site.key += "|marker:" + m;
    for (const std::string& b : site.bridgeDescriptors)
        site.key += "|bridge:" + b;
    for (const auto& arg : site.constArgs)
        site.key += "|const:" + std::to_string(arg.tag) + ":" +
                    arg.text + ":" + std::to_string(arg.bits);
    return site;
}

// --- access flags ------------------------------------------------------------

uint32_t classFlags(uint16_t jvm) {
    if (jvm & 0x8000) fail("module class is outside the D8 subset");
    // public/final/interface/abstract/synthetic/annotation/enum share
    // bit positions between JVM and DEX; ACC_SUPER (0x20) drops.
    return jvm & (0x0001 | 0x0010 | 0x0200 | 0x0400 | 0x1000 | 0x2000 |
                  0x4000);
}
uint32_t fieldFlags(uint16_t jvm) {
    return jvm & (0x0001 | 0x0002 | 0x0004 | 0x0008 | 0x0010 | 0x0040 |
                  0x0080 | 0x1000 | 0x4000);
}
uint32_t methodFlags(uint16_t jvm, const std::string& name) {
    uint32_t flags = jvm & (0x0001 | 0x0002 | 0x0004 | 0x0008 | 0x0010 |
                            0x0020 | 0x0040 | 0x0080 | 0x0100 | 0x0400 |
                            0x0800 | 0x1000);
    if (jvm & 0x0020) {
        // DEX ACC_SYNCHRONIZED (0x20) is only allowed on native
        // methods; on a non-native method ART strips bit 5 as a
        // hiddenapi encoding and the lock is silently lost.
        // Declared-synchronized carries the reflection-visible
        // modifier, and convertMethod emits the monitor-enter /
        // monitor-exit pair around the body (the D8 shape).
        flags |= 0x20000;
        if (!(jvm & 0x0100)) flags &= ~0x0020u;
    }
    if (name == "<init>" || name == "<clinit>") flags |= 0x10000;
    return flags;
}

// --- system annotations ------------------------------------------------------

dex::DexAnnotation systemAnnotation(
    const std::string& type,
    std::vector<std::pair<std::string, dex::DexValue>> elements) {
    dex::DexAnnotation ann;
    ann.type = type;
    ann.visibility = 2;
    ann.elements = std::move(elements);
    return ann;
}

dex::DexValue stringArray(const std::vector<std::string>& values) {
    dex::DexValue v;
    v.kind = dex::DexValue::Kind::Array;
    v.array.reserve(values.size());
    for (const std::string& s : values) v.array.push_back(dex::DexValue::string(s));
    return v;
}

void addSignatureAnnotation(std::vector<dex::DexAnnotation>& anns,
                            const std::string& signature) {
    if (signature.empty()) return;
    anns.push_back(systemAnnotation(
        "Ldalvik/annotation/Signature;",
        {{"value", stringArray({signature})}}));
}

// --- JVM instruction decoding --------------------------------------------------

struct Instr {
    uint32_t pc = 0;
    uint8_t op = 0;
    uint32_t length = 1;
    bool wide = false;
    int32_t operand = 0;    // cp index / local index / const value / atype
    int32_t operand2 = 0;   // iinc delta / multianewarray dims
    uint32_t branchTarget = 0;
    bool hasBranch = false;
    // switch
    int32_t switchDefault = 0;
    std::vector<std::pair<int32_t, uint32_t>> switchCases;  // key, target pc
};

struct MethodCtx {
    const ClassFile& cls;
    const ClassMethod& method;
    const ClassPlan* plan = nullptr;
    // class.method descriptor, for diagnostics; built lazily --
    // most methods never fail, and the string heap-allocated
    // once per method on the cold path.
    mutable std::string whereCache{};
    const std::string& where() const {
        if (whereCache.empty())
            whereCache = cls.binaryName + "." + method.name +
                         method.descriptor;
        return whereCache;
    }

    [[noreturn]] void failAt(uint32_t pc, const std::string& msg) const {
        fail(where() + " pc " + std::to_string(pc) + ": " + msg);
    }
    const Constant& constant(uint16_t index, uint32_t pc) const {
        if (index == 0 || index >= cls.constants.size() ||
            cls.constants[index].tag == 0)
            failAt(pc, "bad constant pool index " + std::to_string(index));
        return cls.constants[index];
    }
    std::string_view utf8(uint16_t index, uint32_t pc) const {
        const Constant& c = constant(index, pc);
        if (c.tag != 1) failAt(pc, "expected Utf8 constant");
        return c.utf8;
    }
    std::string_view className(uint16_t index, uint32_t pc) const {
        const Constant& c = constant(index, pc);
        if (c.tag != 7) failAt(pc, "expected Class constant");
        return utf8(c.a, pc);
    }
    // Field/method reference: owner binary name, name, descriptor,
    // tag -- views into the constant pool (stable for the whole
    // conversion; the class file outlives it).
    struct Ref {
        std::string_view owner, name, descriptor;
        uint8_t tag;
    };
    Ref ref(uint16_t index, uint32_t pc) const {
        const Constant& c = constant(index, pc);
        if (c.tag != 9 && c.tag != 10 && c.tag != 11)
            failAt(pc, "expected field/method reference constant, got tag " +
                           std::to_string(c.tag));
        const Constant& nat = constant(c.b, pc);
        if (nat.tag != 12) failAt(pc, "expected NameAndType constant");
        std::string_view owner = className(c.a, pc);
        // Array-class members (clone) are referenced through
        // java/lang/Object in DEX; an array descriptor is not a
        // valid field/method reference owner.
        if (!owner.empty() && owner[0] == '[') owner = "java/lang/Object";
        return {owner, utf8(nat.a, pc), utf8(nat.b, pc), c.tag};
    }
};

// Walk the parameter kinds of a method descriptor in order.
// Validation and diagnostics match the old descriptorWidth walk.
template <typename Fn>
void parseParams(std::string_view descriptor, const MethodCtx& ctx,
                 Fn&& fn) {
    if (descriptor.empty() || descriptor[0] != '(')
        fail("malformed method descriptor '" + std::string(descriptor) +
             "' (" + ctx.where() + ")");
    auto malformed = [&]() -> void {
        throw Error("binding: malformed descriptor '" +
                    std::string(descriptor) + "' (" + ctx.where() + ")");
    };
    size_t pos = 1;
    while (pos < descriptor.size() && descriptor[pos] != ')') {
        char head = descriptor[pos];
        Kind kind;
        switch (head) {
            case 'J': kind = Kind::Long; pos++; break;
            case 'D': kind = Kind::Double; pos++; break;
            case 'F': kind = Kind::Float; pos++; break;
            case 'Z': case 'B': case 'C': case 'S': case 'I':
                kind = Kind::Int; pos++; break;
            case 'L': {
                size_t semi = descriptor.find(';', pos + 1);
                if (semi == std::string_view::npos) malformed();
                pos = semi + 1;
                kind = Kind::Ref;
                break;
            }
            case '[': {
                size_t p = pos;
                while (p < descriptor.size() && descriptor[p] == '[') p++;
                if (p >= descriptor.size()) malformed();
                if (descriptor[p] == 'L') {
                    size_t semi = descriptor.find(';', p + 1);
                    if (semi == std::string_view::npos) malformed();
                    pos = semi + 1;
                } else if (std::string_view("ZBCSIFJD")
                               .find(descriptor[p]) !=
                           std::string_view::npos) {
                    pos = p + 1;
                } else {
                    malformed();
                }
                kind = Kind::Ref;
                break;
            }
            default: malformed(); kind = Kind::Int; break;
        }
        fn(kind);
    }
}

// Parameter kinds in a small inline buffer (the vector version
// heap-allocated on every invoke in simulation and emission).
struct ParamKinds {
    Kind small[16];
    std::vector<Kind> big;
    size_t count = 0;
    void push(Kind k) {
        if (count < 16) {
            small[count] = k;
        } else {
            if (big.empty()) big.assign(small, small + 16);
            big.push_back(k);
        }
        count++;
    }
    Kind operator[](size_t i) const {
        return big.empty() ? small[i] : big[i];
    }
    size_t size() const { return count; }
};

ParamKinds paramKinds(std::string_view descriptor, const MethodCtx& ctx) {
    ParamKinds kinds;
    parseParams(descriptor, ctx, [&](Kind k) { kinds.push(k); });
    return kinds;
}

int paramWords(std::string_view descriptor, const MethodCtx& ctx) {
    int words = 0;
    parseParams(descriptor, ctx,
                [&](Kind k) { words += kindWidth(k); });
    return words;
}

// Return kind of a method descriptor; nullopt for void.
std::optional<Kind> returnKind(std::string_view descriptor,
                               const MethodCtx& ctx) {
    size_t close = descriptor.rfind(')');
    if (close == std::string_view::npos || close + 1 >= descriptor.size())
        throw Error("binding: malformed method descriptor '" +
                    std::string(descriptor) + "' (" + ctx.where() + ")");
    std::string_view tail = descriptor.substr(close + 1);
    if (tail == "V") return std::nullopt;
    return kindOfDescriptor(tail);
}

void decode(const MethodCtx& ctx, const std::vector<uint8_t>& code,
            std::vector<Instr>& out) {
    out.clear();
    out.reserve(code.size() / 2 + 1);
    uint32_t pc = 0;
    auto need = [&](uint32_t n) {
        if (pc + n > code.size())
            ctx.failAt(pc, "instruction overruns code array");
    };
    auto s1 = [&](uint32_t at) { return int32_t(int8_t(code[at])); };
    auto s2 = [&](uint32_t at) {
        return int32_t(int16_t((code[at] << 8) | code[at + 1]));
    };
    auto u2 = [&](uint32_t at) {
        return int32_t((code[at] << 8) | code[at + 1]);
    };
    auto s4 = [&](uint32_t at) {
        return int32_t((uint32_t(code[at]) << 24) |
                       (uint32_t(code[at + 1]) << 16) |
                       (uint32_t(code[at + 2]) << 8) | code[at + 3]);
    };
    while (pc < code.size()) {
        Instr in;
        in.pc = pc;
        in.op = code[pc];
        uint8_t op = in.op;
        auto branch16 = [&]() {
            need(3);
            in.length = 3;
            in.hasBranch = true;
            in.branchTarget = uint32_t(int32_t(pc) + s2(pc + 1));
        };
        if (op == 0x10) {  // bipush
            need(2); in.length = 2; in.operand = s1(pc + 1);
        } else if (op == 0x11) {  // sipush
            need(3); in.length = 3; in.operand = s2(pc + 1);
        } else if (op == 0x12) {  // ldc
            need(2); in.length = 2; in.operand = code[pc + 1];
        } else if (op == 0x13 || op == 0x14 ||  // ldc_w, ldc2_w
                   (op >= 0xb2 && op <= 0xb8) ||  // field/invoke refs
                   op == 0xbb || op == 0xbd || op == 0xc0 || op == 0xc1) {
            need(3); in.length = 3; in.operand = u2(pc + 1);
        } else if (op == 0xb9) {  // invokeinterface
            need(5); in.length = 5; in.operand = u2(pc + 1);
            if (code[pc + 4] != 0)
                ctx.failAt(pc, "invokeinterface fourth operand byte nonzero");
        } else if (op == 0xba) {  // invokedynamic
            need(5); in.length = 5; in.operand = u2(pc + 1);
            if (code[pc + 3] != 0 || code[pc + 4] != 0)
                ctx.failAt(pc, "invokedynamic trailing operand bytes "
                               "nonzero");
        } else if (op == 0xbc) {  // newarray
            need(2); in.length = 2; in.operand = code[pc + 1];
        } else if ((op >= 0x15 && op <= 0x19) ||  // xload
                   (op >= 0x36 && op <= 0x3a)) {  // xstore
            need(2); in.length = 2; in.operand = code[pc + 1];
        } else if (op == 0x84) {  // iinc
            need(3); in.length = 3;
            in.operand = code[pc + 1]; in.operand2 = s1(pc + 2);
        } else if ((op >= 0x99 && op <= 0xa7) || op == 0xc6 || op == 0xc7) {
            branch16();  // if*, goto, ifnull/ifnonnull
        } else if (op == 0xa8 || op == 0xa9) {  // jsr, ret
            if (op == 0xa8) branch16();
            else { need(2); in.length = 2; in.operand = code[pc + 1]; }
        } else if (op == 0xc8 || op == 0xc9) {  // goto_w, jsr_w
            need(5); in.length = 5; in.hasBranch = true;
            in.branchTarget = uint32_t(int32_t(pc) + s4(pc + 1));
        } else if (op == 0xc4) {  // wide
            need(2);
            in.wide = true;
            uint8_t sub = code[pc + 1];
            if (sub == 0x84) {  // wide iinc
                need(6); in.length = 6; in.op = sub;
                in.operand = u2(pc + 2); in.operand2 = s2(pc + 4);
            } else if ((sub >= 0x15 && sub <= 0x19) ||
                       (sub >= 0x36 && sub <= 0x3a) || sub == 0xa9) {
                need(4); in.length = 4; in.op = sub;
                in.operand = u2(pc + 2);
            } else {
                ctx.failAt(pc, "wide prefix on unsupported opcode 0x" +
                                   std::to_string(sub));
            }
        } else if (op == 0xc5) {  // multianewarray
            need(4); in.length = 4;
            in.operand = u2(pc + 1); in.operand2 = code[pc + 3];
        } else if (op == 0xaa) {  // tableswitch
            uint32_t pad = (4 - ((pc + 1) % 4)) % 4;
            need(1 + pad + 12);
            uint32_t at = pc + 1 + pad;
            in.switchDefault = int32_t(pc) + s4(at);
            int32_t low = s4(at + 4), high = s4(at + 8);
            if (high < low - 1)
                ctx.failAt(pc, "tableswitch high < low");
            int64_t count = int64_t(high) - low + 1;
            if (count < 0 || count > 65536)
                ctx.failAt(pc, "tableswitch case count outside subset: " +
                                   std::to_string(count));
            need(1 + pad + 12 + uint32_t(count) * 4);
            for (int64_t i = 0; i < count; ++i)
                in.switchCases.emplace_back(
                    int32_t(low + i),
                    uint32_t(int32_t(pc) + s4(at + 12 + uint32_t(i) * 4)));
            in.length = 1 + pad + 12 + uint32_t(count) * 4;
        } else if (op == 0xab) {  // lookupswitch
            uint32_t pad = (4 - ((pc + 1) % 4)) % 4;
            need(1 + pad + 8);
            uint32_t at = pc + 1 + pad;
            in.switchDefault = int32_t(pc) + s4(at);
            int32_t count = s4(at + 4);
            if (count < 0 || count > 65536)
                ctx.failAt(pc, "lookupswitch case count outside subset: " +
                                   std::to_string(count));
            need(1 + pad + 8 + uint32_t(count) * 8);
            for (int32_t i = 0; i < count; ++i) {
                int32_t key = s4(at + 8 + uint32_t(i) * 8);
                uint32_t target =
                    uint32_t(int32_t(pc) + s4(at + 12 + uint32_t(i) * 8));
                in.switchCases.emplace_back(key, target);
            }
            in.length = 1 + pad + 8 + uint32_t(count) * 8;
        } else if (op <= 0xc3 && op != 0xca) {
            in.length = 1;  // fixed one-byte opcodes (validated later)
        } else {
            ctx.failAt(pc, "opcode 0x" + std::to_string(op) +
                               " is outside the D8 subset");
        }
        out.push_back(std::move(in));
        pc += out.back().length;
    }
}

// Subset violations are errors wherever they appear, even in dead code.
void checkSubset(const MethodCtx& ctx, const Instr& in) {
    switch (in.op) {
        case 0xba: {
            // Resolved (and bootstrap-checked) in the class plan;
            // a site missing there means the plan was not built.
            if (!ctx.plan ||
                !ctx.plan->siteByCp.count(uint16_t(in.operand)))
                ctx.failAt(in.pc, "invokedynamic site was not "
                                  "resolved by the desugar plan");
            break;
        }
        case 0xa8: case 0xc9:
            ctx.failAt(in.pc, "jsr is outside the D8 subset");
        case 0xa9:
            ctx.failAt(in.pc, "ret is outside the D8 subset");
        case 0xca: case 0xfe: case 0xff:
            ctx.failAt(in.pc, "reserved opcode is outside the D8 subset");
        case 0x12: case 0x13: {
            const Constant& c = ctx.constant(uint16_t(in.operand), in.pc);
            if (c.tag == 15)
                ctx.failAt(in.pc, "ldc of MethodHandle constant is outside "
                                  "the D8 subset");
            if (c.tag == 16)
                ctx.failAt(in.pc, "ldc of MethodType constant is outside "
                                  "the D8 subset");
            if (c.tag == 17)
                ctx.failAt(in.pc, "ldc of Dynamic constant is outside the "
                                  "D8 subset");
            if (c.tag != 3 && c.tag != 4 && c.tag != 8 && c.tag != 7)
                ctx.failAt(in.pc, "ldc of constant tag " +
                                      std::to_string(c.tag) +
                                      " is outside the D8 subset");
            break;
        }
        case 0x14: {
            const Constant& c = ctx.constant(uint16_t(in.operand), in.pc);
            if (c.tag != 5 && c.tag != 6)
                ctx.failAt(in.pc, "ldc2_w of constant tag " +
                                      std::to_string(c.tag) +
                                      " is outside the D8 subset");
            break;
        }
        default:
            break;
    }
}

// --- operand-stack simulation --------------------------------------------------

struct StackSim {
    const MethodCtx& ctx;
    // Stack-before per pc (reachable only) in one flat arena:
    // pc[i].beforeOffset < 0 = unreachable, else the stack is
    // arena[offset .. offset+beforeSize). The vector-per-pc
    // shape heap-allocated once per reachable instruction.
    // flags: bit0 normal entry, bit1 handler entry. One PcInfo
    // table replaces the four per-pc vectors.
    struct PcInfo {
        int32_t beforeOffset = -1;
        int32_t instrIndex = -1;
        uint16_t beforeSize = 0;
        uint8_t flags = 0;
        uint8_t pad = 0;
    };
    std::vector<Kind> arena{};
    std::vector<PcInfo> pc{};
    int maxDepth = 0;
    bool reachable(uint32_t i) const {
        return i < pc.size() && pc[i].beforeOffset >= 0;
    }
    bool isHandler(uint32_t i) const {
        return i < pc.size() && (pc[i].flags & 2);
    }
    bool alsoNormal(uint32_t i) const {
        return i < pc.size() && (pc[i].flags & 1);
    }
};

Kind popKind(const MethodCtx& ctx, const Instr& in,
             std::vector<Kind>& stack, Kind expect) {
    int width = kindWidth(expect);
    if (int(stack.size()) < width)
        ctx.failAt(in.pc, "operand stack underflow");
    if (width == 2) {
        if (stack.back() != Kind::Top ||
            stack[stack.size() - 2] != expect)
            ctx.failAt(in.pc, "operand stack category mismatch (wide value)");
        stack.pop_back();
        stack.pop_back();
    } else {
        Kind top = stack.back();
        if (top == Kind::Top)
            ctx.failAt(in.pc, "operand stack category mismatch (half of wide value)");
        // Int/Float/Ref are distinct verification types but share the
        // one-word shape; accept the recorded kind and let the caller
        // compare when it matters. A recorded wide kind here is an error.
        if (top == Kind::Long || top == Kind::Double)
            ctx.failAt(in.pc, "operand stack category mismatch");
        stack.pop_back();
        return top;
    }
    return expect;
}

void pushKind(std::vector<Kind>& stack, Kind kind) {
    stack.push_back(kind);
    if (kindWidth(kind) == 2) stack.push_back(Kind::Top);
}

Kind loadKind(uint8_t op) {
    switch (op) {
        case 0x15: return Kind::Int;
        case 0x16: return Kind::Long;
        case 0x17: return Kind::Float;
        case 0x18: return Kind::Double;
        default: return Kind::Ref;  // 0x19 aload
    }
}
Kind storeKind(uint8_t op) {
    switch (op) {
        case 0x36: return Kind::Int;
        case 0x37: return Kind::Long;
        case 0x38: return Kind::Float;
        case 0x39: return Kind::Double;
        default: return Kind::Ref;  // 0x3a astore
    }
}

// Compute stack-after and successor pcs for one instruction
// into caller-owned scratch (reused across the simulation; the
// by-value version copied the stack vector and allocated a
// targets vector per instruction). Returns fallsThrough.
bool stackEffect(const MethodCtx& ctx, const Instr& in,
                 const Kind* before, size_t beforeSize,
                 std::vector<Kind>& stack,
                 std::vector<uint32_t>& targets) {
    bool fallsThrough = true;
    targets.clear();
    stack.assign(before, before + beforeSize);
    uint8_t op = in.op;
    auto pop = [&](Kind k) { return popKind(ctx, in, stack, k); };
    auto push = [&](Kind k) { pushKind(stack, k); };

    if (op == 0x00) { /* nop */ }
    else if (op == 0x01) push(Kind::Ref);
    else if (op >= 0x02 && op <= 0x08) push(Kind::Int);
    else if (op == 0x09 || op == 0x0a) push(Kind::Long);
    else if (op >= 0x0b && op <= 0x0d) push(Kind::Float);
    else if (op == 0x0e || op == 0x0f) push(Kind::Double);
    else if (op == 0x10 || op == 0x11) push(Kind::Int);
    else if (op == 0x12 || op == 0x13) {
        const Constant& c = ctx.constant(uint16_t(in.operand), in.pc);
        push(c.tag == 4 ? Kind::Float
             : c.tag == 3 ? Kind::Int
                          : Kind::Ref);  // string/class
    } else if (op == 0x14) {
        const Constant& c = ctx.constant(uint16_t(in.operand), in.pc);
        push(c.tag == 5 ? Kind::Long : Kind::Double);
    } else if (op >= 0x15 && op <= 0x19) push(loadKind(op));
    else if (op >= 0x1a && op <= 0x35) {
        // xload_n: iload 1a-1d, lload 1e-21, fload 22-25, dload 26-29,
        // aload 2a-2d... (0x2e-0x35 are xaload, handled below)
        if (op <= 0x1d) push(Kind::Int);
        else if (op <= 0x21) push(Kind::Long);
        else if (op <= 0x25) push(Kind::Float);
        else if (op <= 0x29) push(Kind::Double);
        else if (op <= 0x2d) push(Kind::Ref);
        else {  // iaload..saload 0x2e-0x35
            pop(Kind::Int);
            pop(Kind::Ref);
            switch (op) {
                case 0x2f: push(Kind::Long); break;    // laload
                case 0x30: push(Kind::Float); break;   // faload
                case 0x31: push(Kind::Double); break;  // daload
                case 0x32: push(Kind::Ref); break;     // aaload
                default: push(Kind::Int); break;
            }
        }
    } else if (op >= 0x36 && op <= 0x3a) pop(storeKind(op));
    else if (op >= 0x3b && op <= 0x4e) {
        if (op <= 0x3e) pop(Kind::Int);
        else if (op <= 0x42) pop(Kind::Long);
        else if (op <= 0x46) pop(Kind::Float);
        else if (op <= 0x4a) pop(Kind::Double);
        else pop(Kind::Ref);
    } else if (op >= 0x4f && op <= 0x56) {  // xastore
        Kind value = op == 0x50 ? Kind::Long
                     : op == 0x51 ? Kind::Float
                     : op == 0x52 ? Kind::Double
                     : op == 0x53 ? Kind::Ref
                                  : Kind::Int;
        pop(value);
        pop(Kind::Int);
        pop(Kind::Ref);
    } else if (op == 0x57) {  // pop
        pop(Kind::Int);
    } else if (op == 0x58) {  // pop2
        if (stack.size() >= 2 && stack.back() == Kind::Top) pop(Kind::Long);
        else { pop(Kind::Int); pop(Kind::Int); }
    } else if (op >= 0x59 && op <= 0x5f) {  // dup family + swap
        int topWords = (op == 0x59 || op == 0x5a || op == 0x5b) ? 1 : 2;
        if (op == 0x5f) topWords = 1;  // swap: depth unchanged
        else {
            // Validate the duplicated unit aligns to entry boundaries.
            int words = 0;
            size_t i = stack.size();
            while (words < topWords) {
                if (i == 0) ctx.failAt(in.pc, "operand stack underflow");
                if (stack[i - 1] == Kind::Top) {
                    if (words + 2 > topWords)
                        ctx.failAt(in.pc, "dup splits a wide value");
                    words += 2; i -= 2;
                } else {
                    words += 1; i -= 1;
                }
            }
            // Result: insert a copy of the top unit below the unit
            // under it (x1: 1 word, x2: 2 words), or on top (dup/dup2).
            int belowWords = (op == 0x5a || op == 0x5d) ? 1
                             : (op == 0x5b || op == 0x5e) ? 2 : 0;
            size_t insertAt = stack.size() - size_t(topWords + belowWords);
            if (int(stack.size()) < topWords + belowWords)
                ctx.failAt(in.pc, "operand stack underflow");
            // Insert a copy of the top unit at insertAt in place:
            // grow, shift [insertAt, oldSize) right, copy the top
            // unit (now at the end) down. No allocation.
            size_t oldSize = stack.size();
            stack.resize(oldSize + size_t(topWords));
            std::copy_backward(stack.begin() + insertAt,
                               stack.begin() + oldSize,
                               stack.begin() + oldSize + topWords);
            std::copy(stack.begin() + oldSize,
                      stack.begin() + oldSize + topWords,
                      stack.begin() + insertAt);
        }
    } else if (op >= 0x60 && op <= 0x83) {  // arithmetic / shifts / logic
        // Groups of 4 (i,l,f,d) for 0x60-0x73; shifts/logic 0x78-0x83.
        if (op <= 0x73) {
            Kind k = ((op - 0x60) % 4 == 0) ? Kind::Int
                     : ((op - 0x60) % 4 == 1) ? Kind::Long
                     : ((op - 0x60) % 4 == 2) ? Kind::Float
                                              : Kind::Double;
            pop(k); pop(k); push(k);
        } else if (op <= 0x77) {  // ineg/lneg/fneg/dneg
            Kind k = op == 0x74 ? Kind::Int
                     : op == 0x75 ? Kind::Long
                     : op == 0x76 ? Kind::Float
                                  : Kind::Double;
            pop(k); push(k);
        } else {
            bool isLong = (op % 2) == 1;  // 0x78 ishl, 0x79 lshl, ...
            if (op <= 0x7d) {             // shifts: distance is int
                pop(Kind::Int);
                pop(isLong ? Kind::Long : Kind::Int);
                push(isLong ? Kind::Long : Kind::Int);
            } else {  // and/or/xor
                Kind k = isLong ? Kind::Long : Kind::Int;
                pop(k); pop(k); push(k);
            }
        }
    } else if (op == 0x84) {  // iinc
    } else if (op >= 0x85 && op <= 0x93) {  // conversions
        static const Kind kFrom[] = {Kind::Int, Kind::Int, Kind::Int,
            Kind::Long, Kind::Long, Kind::Long, Kind::Float, Kind::Float,
            Kind::Float, Kind::Double, Kind::Double, Kind::Double,
            Kind::Int, Kind::Int, Kind::Int};
        static const Kind kTo[] = {Kind::Long, Kind::Float, Kind::Double,
            Kind::Int, Kind::Float, Kind::Double, Kind::Int, Kind::Long,
            Kind::Double, Kind::Int, Kind::Long, Kind::Float,
            Kind::Int, Kind::Int, Kind::Int};
        pop(kFrom[op - 0x85]);
        push(kTo[op - 0x85]);
    } else if (op >= 0x94 && op <= 0x98) {  // cmp
        Kind k = op == 0x94 ? Kind::Long
                 : (op <= 0x96) ? Kind::Float : Kind::Double;
        pop(k); pop(k); push(Kind::Int);
    } else if (op >= 0x99 && op <= 0x9e) {  // if<cond>
        pop(Kind::Int);
        targets.push_back(in.branchTarget);
    } else if (op >= 0x9f && op <= 0xa4) {  // if_icmp
        pop(Kind::Int); pop(Kind::Int);
        targets.push_back(in.branchTarget);
    } else if (op == 0xa5 || op == 0xa6) {  // if_acmp
        pop(Kind::Ref); pop(Kind::Ref);
        targets.push_back(in.branchTarget);
    } else if (op == 0xa7 || op == 0xc8) {  // goto
        fallsThrough = false;
        targets.push_back(in.branchTarget);
    } else if (op == 0xaa || op == 0xab) {  // switch
        pop(Kind::Int);
        fallsThrough = false;
        targets.push_back(uint32_t(in.switchDefault));
        for (auto& c : in.switchCases) targets.push_back(c.second);
    } else if (op >= 0xac && op <= 0xb1) {  // return
        if (op == 0xac || op == 0xae) pop(Kind::Int);
        else if (op == 0xad) pop(Kind::Long);
        else if (op == 0xaf) pop(Kind::Double);
        else if (op == 0xb0) pop(Kind::Ref);
        fallsThrough = false;
    } else if (op == 0xb2) {  // getstatic
        push(kindOfDescriptor(ctx.ref(uint16_t(in.operand), in.pc).descriptor));
    } else if (op == 0xb3) {  // putstatic
        pop(kindOfDescriptor(ctx.ref(uint16_t(in.operand), in.pc).descriptor));
    } else if (op == 0xb4) {  // getfield
        pop(Kind::Ref);
        push(kindOfDescriptor(ctx.ref(uint16_t(in.operand), in.pc).descriptor));
    } else if (op == 0xb5) {  // putfield
        pop(kindOfDescriptor(ctx.ref(uint16_t(in.operand), in.pc).descriptor));
        pop(Kind::Ref);
    } else if (op == 0xba) {  // invokedynamic (desugared)
        const IndySite& site =
            ctx.plan->sites[ctx.plan->siteByCp.at(uint16_t(in.operand))];
        for (size_t i = site.captures.size(); i-- > 0;)
            pop(kindOfDescriptor(site.captures[i]));
        push(kindOfDescriptor(site.resultType));
    } else if (op >= 0xb6 && op <= 0xb9) {  // invoke*
        auto ref = ctx.ref(uint16_t(in.operand), in.pc);
        ParamKinds kinds = paramKinds(ref.descriptor, ctx);
        for (size_t i = kinds.size(); i-- > 0;) pop(kinds[i]);
        if (op != 0xb8) pop(Kind::Ref);  // receiver
        if (auto ret = returnKind(ref.descriptor, ctx)) push(*ret);
    } else if (op == 0xbb) {  // new
        push(Kind::Ref);
    } else if (op == 0xbc || op == 0xbd) {  // newarray/anewarray
        pop(Kind::Int);
        push(Kind::Ref);
    } else if (op == 0xbe) {  // arraylength
        pop(Kind::Ref);
        push(Kind::Int);
    } else if (op == 0xbf) {  // athrow
        pop(Kind::Ref);
        fallsThrough = false;
    } else if (op == 0xc0) {  // checkcast
        pop(Kind::Ref);
        push(Kind::Ref);
    } else if (op == 0xc1) {  // instanceof
        pop(Kind::Ref);
        push(Kind::Int);
    } else if (op == 0xc2 || op == 0xc3) {  // monitorenter/exit
        pop(Kind::Ref);
    } else if (op == 0xc5) {  // multianewarray
        for (int i = 0; i < in.operand2; ++i) pop(Kind::Int);
        push(Kind::Ref);
    } else if (op == 0xc6 || op == 0xc7) {  // ifnull/ifnonnull
        pop(Kind::Ref);
        targets.push_back(in.branchTarget);
    } else {
        ctx.failAt(in.pc, "opcode 0x" + std::to_string(op) +
                              " is outside the D8 subset");
    }
    return fallsThrough;
}

StackSim simulate(const MethodCtx& ctx, const std::vector<Instr>& instrs,
                  const MethodCode& code) {
    StackSim sim{ctx};
    const size_t codeSize = code.bytes.size();
    sim.pc.assign(codeSize, {});
    sim.arena.reserve(instrs.size() * 2);
    for (size_t i = 0; i < instrs.size(); ++i) {
        sim.pc[instrs[i].pc].instrIndex = int32_t(i);
        checkSubset(ctx, instrs[i]);
    }
    auto isBoundary = [&](uint32_t pc) {
        return pc < codeSize && sim.pc[pc].instrIndex >= 0;
    };
    auto requireBoundary = [&](uint32_t pc, const char* what) {
        if (!isBoundary(pc))
            ctx.failAt(pc, std::string(what) +
                               " target is not an instruction boundary");
    };
    for (const CodeException& ex : code.exceptions) {
        requireBoundary(ex.handlerPc, "exception handler");
        if (ex.startPc >= ex.endPc || ex.endPc > code.bytes.size())
            ctx.failAt(ex.startPc, "malformed exception table range");
        if (!isBoundary(ex.startPc))
            ctx.failAt(ex.startPc, "exception range start is not a boundary");
        if (ex.endPc != code.bytes.size() && !isBoundary(ex.endPc))
            ctx.failAt(ex.endPc, "exception range end is not a boundary");
        sim.pc[ex.handlerPc].flags |= 2;
    }
    if (instrs.empty()) return sim;

    static thread_local std::vector<uint32_t> worklist;
    worklist.clear();
    worklist.reserve(instrs.size());
    auto seed = [&](uint32_t pc, const Kind* stack, size_t stackSize,
                    bool normal) {
        if (normal) sim.pc[pc].flags |= 1;
        if (sim.pc[pc].beforeOffset < 0) {
            sim.maxDepth = std::max(sim.maxDepth, int(stackSize));
            sim.pc[pc].beforeOffset = int32_t(sim.arena.size());
            sim.pc[pc].beforeSize = uint16_t(stackSize);
            sim.arena.insert(sim.arena.end(), stack, stack + stackSize);
            worklist.push_back(pc);
            return;
        }
        size_t recordedSize = sim.pc[pc].beforeSize;
        if (recordedSize != stackSize)
            ctx.failAt(pc, "inconsistent operand stack height at merge (" +
                               std::to_string(recordedSize) + " vs " +
                               std::to_string(stackSize) + ")");
        Kind* recorded = sim.arena.data() + sim.pc[pc].beforeOffset;
        for (size_t i = 0; i < stackSize; ++i) {
            Kind a = recorded[i], b = stack[i];
            if (a == b) continue;
            bool aWide = a == Kind::Long || a == Kind::Double || a == Kind::Top;
            bool bWide = b == Kind::Long || b == Kind::Double || b == Kind::Top;
            if (aWide || bWide)
                ctx.failAt(pc, "inconsistent operand stack category at merge");
            // One-word kinds: Ref wins over Int/Float placeholders from
            // aconst_null-style merges; Int vs Float is a real conflict.
            if ((a == Kind::Int && b == Kind::Float) ||
                (a == Kind::Float && b == Kind::Int))
                ctx.failAt(pc, "inconsistent operand stack type at merge");
            if (b == Kind::Ref) recorded[i] = Kind::Ref;
        }
    };
    seed(0, nullptr, 0, true);
    // Handler seeds in ascending pc order (the old std::set
    // iteration order), so merge/error behaviour is unchanged.
    const Kind handlerStack[] = {Kind::Ref};
    for (uint32_t pc = 0; pc < codeSize; ++pc)
        if (sim.pc[pc].flags & 2) seed(pc, handlerStack, 1, false);
    static thread_local std::vector<Kind> after;
    static thread_local std::vector<uint32_t> targets;
    after.clear();
    targets.clear();
    while (!worklist.empty()) {
        uint32_t pc = worklist.back();
        worklist.pop_back();
        const Instr& in = instrs[size_t(sim.pc[pc].instrIndex)];
        bool fallsThrough = stackEffect(
            ctx, in, sim.arena.data() + sim.pc[pc].beforeOffset,
            sim.pc[pc].beforeSize, after, targets);
        sim.maxDepth = std::max(sim.maxDepth, int(after.size()));
        if (fallsThrough) {
            uint32_t next = pc + in.length;
            if (next >= code.bytes.size())
                ctx.failAt(pc, "control falls off the end of the code");
            seed(next, after.data(), after.size(), true);
        }
        for (uint32_t target : targets) {
            requireBoundary(target, "branch");
            seed(target, after.data(), after.size(), true);
        }
    }
    if (sim.maxDepth > ctx.method.code->maxStack)
        ctx.failAt(0, "operand stack depth exceeds max_stack");
    return sim;
}

// --- DEX emission ---------------------------------------------------------------

constexpr int kScratchRegs = 8;
constexpr int kStackBase = kScratchRegs;

struct Layout {
    int stackWords = 0;
    int stagingWords = 0;   // max invoke argument words
    int extraWords = 0;     // multianewarray temporaries
    int nonParamLocals = 0;
    int paramSlots = 0;
    int stagingBase() const { return kStackBase + stackWords; }
    int extraBase() const { return stagingBase() + stagingWords; }
    int localsBase() const { return extraBase() + extraWords; }
    int insBase() const { return localsBase() + nonParamLocals; }
    int total() const { return insBase() + paramSlots; }
    int localReg(int slot) const {
        return slot < paramSlots ? insBase() + slot
                                 : localsBase() + (slot - paramSlots);
    }
    int stackReg(int slot) const { return kStackBase + slot; }
};

struct Payload {
    uint32_t switchPc = 0;
    uint32_t switchAddr = 0;
    bool packed = true;
    int32_t firstKey = 0;
    uint32_t caseCount = 0;
    std::vector<int32_t> keys;         // sparse only
    std::vector<uint32_t> targetPcs;   // in payload order
};

// Sentinel for "no address yet" in pc-indexed address tables
// (a real code-unit address never reaches it).
constexpr uint32_t kNoAddr = 0xFFFFFFFFu;

struct Emitter {
    const MethodCtx& ctx;
    const Layout& layout;
    const StackSim& sim;
    // Previous-iteration addresses (branch width decisions),
    // pc-indexed, kNoAddr when unset (address 0 is real). All
    // four tables are segments of one caller-owned buffer;
    // payload tables are null when the method has no switch.
    const uint32_t* prevAddr;
    const uint32_t* prevPayloadAddr;
    size_t addrSize;

    std::vector<uint16_t> code{};
    std::vector<dex::DexRefFixup> fixups{};
    uint32_t* addr = nullptr;         // pc -> code-unit address
    uint32_t* payloadAddr = nullptr;  // switch pc -> payload addr
    std::vector<Payload> payloads{};
    uint32_t instrEnd = 0;  // address just past the last instruction
    // False on the first fixpoint iteration: only code-unit
    // counts matter there, so fixup strings (and switch payload
    // keys) are not materialised until the confirming iteration.
    bool materialise = true;

    uint32_t here() const { return uint32_t(code.size()); }
    void emit(uint16_t unit) { code.push_back(unit); }
    void emit32(uint32_t v) {
        emit(uint16_t(v & 0xFFFF));
        emit(uint16_t(v >> 16));
    }
    // wrap bits: 1 = owner is a binary name, 2 = descriptor is
    // a binary name, 4 = descriptor is an array of a binary name.
    void fixup(dex::DexRefFixup::Kind kind, std::string_view owner,
               std::string_view name, std::string_view descriptor,
               int wrap = 0) {
        if (materialise) {
            dex::DexRefFixup f;
            f.kind = kind;
            f.codeUnitOffset = here();
            f.owner = wrap & 1 ? descriptorOf(owner)
                               : std::string(owner);
            f.name = std::string(name);
            if (wrap & 4) {
                f.descriptor.reserve(descriptor.size() + 3);
                f.descriptor.push_back('[');
                f.descriptor += descriptorOf(descriptor);
            } else {
                f.descriptor = wrap & 2 ? descriptorOf(descriptor)
                                        : std::string(descriptor);
            }
            fixups.push_back(std::move(f));
        }
        emit(0);
    }
    // Address of a pc in the previous iteration (0 when unknown yet).
    uint32_t prevAddrOf(uint32_t pc) const {
        return pc < addrSize && prevAddr[pc] != kNoAddr ? prevAddr[pc]
                                                        : 0;
    }
    bool isHandler(uint32_t pc) const { return sim.isHandler(pc); }
    bool alsoNormal(uint32_t pc) const { return sim.alsoNormal(pc); }
    // Offset from the current position to a branch target, using
    // previous-iteration addresses for width decisions.
    int32_t branchOffset(uint32_t targetPc) const {
        uint32_t target = prevAddrOf(targetPc);
        if (isHandler(targetPc) && alsoNormal(targetPc))
            target += targetPc == 0 ? 3 : 1;  // skip move-exception
        return int32_t(target) - int32_t(here());
    }

    void checkReg8(int reg, uint32_t pc, const char* what) const {
        if (reg < 0 || reg > 255)
            ctx.failAt(pc, std::string(what) + " register " +
                               std::to_string(reg) +
                               " exceeds the 8-bit DEX field (outside subset)");
    }

    void moveReg(int dst, int src, Kind kind) {
        if (dst == src) return;
        uint8_t base = kind == Kind::Long || kind == Kind::Double ? 0x04
                       : kind == Kind::Ref ? 0x07 : 0x01;
        if (dst <= 15 && src <= 15) {
            emit(uint16_t(base | (dst << 8) | (src << 12)));  // 12x B|A|op
        } else if (dst <= 255) {
            emit(uint16_t((base + 1) | (dst << 8)));  // move/from16
            emit(uint16_t(src));
        } else {
            emit(uint16_t(base + 2));  // move/16
            emit(uint16_t(dst));
            emit(uint16_t(src));
        }
    }

    void constInt(int dst, int32_t value, uint32_t pc) {
        checkReg8(dst, pc, "const");
        if (dst <= 15 && value >= -8 && value <= 7) {
            emit(uint16_t(0x12 | (dst << 8) | ((value & 0xF) << 12)));  // 11n
        } else if (value >= -32768 && value <= 32767) {
            emit(uint16_t(0x13 | (dst << 8)));
            emit(uint16_t(value));
        } else if ((value & 0xFFFF) == 0) {
            emit(uint16_t(0x15 | (dst << 8)));  // const/high16
            emit(uint16_t(uint32_t(value) >> 16));
        } else {
            emit(uint16_t(0x14 | (dst << 8)));  // const
            emit32(uint32_t(value));
        }
    }

    void constWide(int dst, uint64_t bits, uint32_t pc) {
        checkReg8(dst, pc, "const-wide");
        int64_t value = int64_t(bits);
        if (value >= -32768 && value <= 32767) {
            emit(uint16_t(0x16 | (dst << 8)));  // const-wide/16
            emit(uint16_t(value));
        } else if (value >= INT32_MIN && value <= INT32_MAX) {
            emit(uint16_t(0x17 | (dst << 8)));  // const-wide/32
            emit32(uint32_t(value));
        } else if ((bits & 0xFFFFFFFFFFFFull) == 0) {
            emit(uint16_t(0x19 | (dst << 8)));  // const-wide/high16
            emit(uint16_t(bits >> 48));
        } else {
            emit(uint16_t(0x18 | (dst << 8)));  // const-wide
            emit32(uint32_t(bits));
            emit32(uint32_t(bits >> 32));
        }
    }

    void gotoTo(uint32_t targetPc) {
        int32_t offset = branchOffset(targetPc);
        if (offset >= -128 && offset <= 127) {
            emit(uint16_t(0x28 | ((offset & 0xFF) << 8)));
        } else if (offset >= -32768 && offset <= 32767) {
            emit(0x29);
            emit(uint16_t(offset));
        } else {
            emit(0x2a);
            emit32(uint32_t(offset));
        }
    }

    // Conditional branch; op is the DEX if-test/if-testz opcode.
    // Operands already in registers a (and b for two-register form).
    void condBranch(uint8_t op, int a, int b, bool twoReg, Kind kind,
                    uint32_t targetPc, uint32_t pc) {
        if (twoReg) {
            if (a > 15 || b > 15) {
                moveReg(0, a, kind);
                moveReg(1, b, kind);
                a = 0; b = 1;
            }
        } else {
            checkReg8(a, pc, "if-testz");
        }
        int32_t offset = branchOffset(targetPc);
        // Account for any scratch moves just emitted: branchOffset was
        // computed after them, so it is already relative to here().
        if (offset >= -32768 && offset <= 32767) {
            if (twoReg) emit(uint16_t(op | (a << 8) | (b << 12)));
            else emit(uint16_t(op | (a << 8)));
            emit(uint16_t(offset));
        } else {
            uint8_t inverted = op ^ 1;  // eq<->ne, lt<->ge, gt<->le pairs
            // Pairs are (eq,ne),(lt,ge),(gt,le): xor 1 maps within pair
            // only for eq/ne and lt/ge ordering 32,33,34,35,36,37 ->
            // 33,32,35,34,37,36. Correct for all three pairs.
            if (twoReg) emit(uint16_t(inverted | (a << 8) | (b << 12)));
            else emit(uint16_t(inverted | (a << 8)));
            emit(3);  // skip the goto/32
            emit(0x2a);
            emit32(uint32_t(offset - 2));
        }
    }

    // One-register 12x operation with scratch fallback for reg > 15.
    void unop12x(uint8_t op, int dst, int src, Kind srcKind, Kind dstKind) {
        if (dst <= 15 && src <= 15) {
            emit(uint16_t(op | (dst << 8) | (src << 12)));  // 12x B|A|op
            return;
        }
        moveReg(0, src, srcKind);
        emit(uint16_t(op));  // 12x v0, v0
        moveReg(dst, 0, dstKind);
    }

    void binop23x(uint8_t op, int dst, int a, int b, uint32_t pc) {
        checkReg8(dst, pc, "binop");
        checkReg8(a, pc, "binop");
        checkReg8(b, pc, "binop");
        emit(uint16_t(op | (dst << 8)));
        emit(uint16_t(a | (b << 8)));
    }
};

// Emit one reachable JVM instruction. `stack` is the stack-before state.
void emitInstr(Emitter& em, const Instr& in, const Kind* stack, int depth) {
    const MethodCtx& ctx = em.ctx;
    const Layout& layout = em.layout;
    uint8_t op = in.op;
    auto slotReg = [&](int slot) { return layout.stackReg(slot); };
    auto topReg = [&](int wordsFromTop) {
        return slotReg(depth - wordsFromTop);
    };

    if (op == 0x00) { em.emit(0x0000); return; }
    if (op == 0x01) { em.constInt(slotReg(depth), 0, in.pc); return; }
    if (op >= 0x02 && op <= 0x08) {
        em.constInt(slotReg(depth), int(op) - 0x03, in.pc);
        return;
    }
    if (op == 0x09 || op == 0x0a) {
        em.constWide(slotReg(depth), op - 0x09, in.pc);
        return;
    }
    if (op >= 0x0b && op <= 0x0d) {
        static const uint32_t kFloats[] = {0, 0x3F800000u, 0x40000000u};
        em.constInt(slotReg(depth), int32_t(kFloats[op - 0x0b]), in.pc);
        return;
    }
    if (op == 0x0e || op == 0x0f) {
        em.constWide(slotReg(depth),
                     op == 0x0e ? 0 : 0x3FF0000000000000ull, in.pc);
        return;
    }
    if (op == 0x10 || op == 0x11) {
        em.constInt(slotReg(depth), in.operand, in.pc);
        return;
    }
    if (op == 0x12 || op == 0x13) {  // ldc
        const Constant& c = ctx.constant(uint16_t(in.operand), in.pc);
        int dst = slotReg(depth);
        em.checkReg8(dst, in.pc, "ldc");
        if (c.tag == 3 || c.tag == 4) {
            em.constInt(dst, int32_t(uint32_t(c.bits)), in.pc);
        } else if (c.tag == 8) {
            em.emit(uint16_t(0x1a | (dst << 8)));  // const-string
            em.fixup(dex::DexRefFixup::Kind::String, "",
                     ctx.utf8(c.a, in.pc), "");
        } else if (c.tag == 7) {
            em.emit(uint16_t(0x1c | (dst << 8)));  // const-class
            em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                     ctx.utf8(c.a, in.pc), 2);
        } else {
            ctx.failAt(in.pc, "ldc constant tag outside subset");
        }
        return;
    }
    if (op == 0x14) {  // ldc2_w
        const Constant& c = ctx.constant(uint16_t(in.operand), in.pc);
        em.constWide(slotReg(depth), c.bits, in.pc);
        return;
    }
    if ((op >= 0x15 && op <= 0x19) || (op >= 0x1a && op <= 0x2d)) {
        Kind kind;
        int slot;
        if (op <= 0x19) {
            kind = loadKind(op);
            slot = in.operand;
        } else if (op <= 0x1d) { kind = Kind::Int; slot = op - 0x1a; }
        else if (op <= 0x21) { kind = Kind::Long; slot = op - 0x1e; }
        else if (op <= 0x25) { kind = Kind::Float; slot = op - 0x22; }
        else if (op <= 0x29) { kind = Kind::Double; slot = op - 0x26; }
        else { kind = Kind::Ref; slot = op - 0x2a; }
        em.moveReg(slotReg(depth), layout.localReg(slot), kind);
        return;
    }
    if ((op >= 0x36 && op <= 0x3a) || (op >= 0x3b && op <= 0x4e)) {
        Kind kind;
        int slot;
        if (op <= 0x3a) {
            kind = storeKind(op);
            slot = in.operand;
        } else if (op <= 0x3e) { kind = Kind::Int; slot = op - 0x3b; }
        else if (op <= 0x42) { kind = Kind::Long; slot = op - 0x3f; }
        else if (op <= 0x46) { kind = Kind::Float; slot = op - 0x43; }
        else if (op <= 0x4a) { kind = Kind::Double; slot = op - 0x47; }
        else { kind = Kind::Ref; slot = op - 0x4b; }
        em.moveReg(layout.localReg(slot), topReg(kindWidth(kind)), kind);
        return;
    }
    if (op >= 0x2e && op <= 0x35) {  // xaload
        static const uint8_t kOps[] = {0x44, 0x45, 0x44, 0x45,
                                       0x46, 0x48, 0x49, 0x4a};
        int indexReg = topReg(1), arrayReg = topReg(2);
        em.binop23x(kOps[op - 0x2e], arrayReg, arrayReg, indexReg, in.pc);
        return;
    }
    if (op >= 0x4f && op <= 0x56) {  // xastore
        static const uint8_t kOps[] = {0x4b, 0x4c, 0x4b, 0x4c,
                                       0x4d, 0x4f, 0x50, 0x51};
        Kind valueKind = op == 0x50 ? Kind::Long
                         : op == 0x51 ? Kind::Float
                         : op == 0x52 ? Kind::Double
                         : op == 0x53 ? Kind::Ref : Kind::Int;
        int valueReg = topReg(kindWidth(valueKind));
        int indexReg = slotReg(depth - kindWidth(valueKind) - 1);
        int arrayReg = slotReg(depth - kindWidth(valueKind) - 2);
        em.binop23x(kOps[op - 0x4f], valueReg, arrayReg, indexReg, in.pc);
        return;
    }
    if (op == 0x57 || op == 0x58) return;  // pop/pop2: no code
    if (op >= 0x59 && op <= 0x5f) {        // dup family + swap
        struct Entry { int slot; Kind kind; };
        // Thread-local scratch: dup is common (before invokespecial
        // especially) and the vector/set/map shape allocated five
        // times per dup per fixpoint iteration. Capacities are
        // retained across methods on the same worker thread.
        static thread_local std::vector<Entry> entries, result, top, below;
        entries.clear();
        result.clear();
        top.clear();
        below.clear();
        for (int i = 0; i < depth;) {
            entries.push_back({i, stack[size_t(i)]});
            i += kindWidth(stack[size_t(i)]);
        }
        if (op == 0x5f) {  // swap
            if (entries.size() < 2 ||
                kindWidth(entries.back().kind) != 1 ||
                kindWidth(entries[entries.size() - 2].kind) != 1)
                ctx.failAt(in.pc, "swap on non-category-1 values");
            result.push_back(entries.back());
            result.push_back(entries[entries.size() - 2]);
        } else {
            int topWords = (op == 0x59 || op == 0x5a || op == 0x5b) ? 1 : 2;
            int belowWords = (op == 0x5a || op == 0x5d) ? 1
                             : (op == 0x5b || op == 0x5e) ? 2 : 0;
            // Split entries into [rest][below][top] by word counts.
            int words = 0;
            size_t i = entries.size();
            while (words < topWords) {
                --i;
                top.insert(top.begin(), entries[i]);
                words += kindWidth(entries[i].kind);
            }
            words = 0;
            while (words < belowWords) {
                --i;
                below.insert(below.begin(), entries[i]);
                words += kindWidth(entries[i].kind);
            }
            result = top;
            result.insert(result.end(), below.begin(), below.end());
            result.insert(result.end(), top.begin(), top.end());
        }
        // Snapshot the affected entries into scratch, then write the
        // result sequence back over the affected slots (plus the new
        // top slots for dup forms). Distinct source slots are few
        // (<= 6), so linear scans replace the set/map.
        int affectedWords = 0;
        for (size_t i = 0; i < result.size(); ++i) {
            bool seen = false;
            for (size_t j = 0; j < i; ++j)
                if (result[j].slot == result[i].slot) seen = true;
            if (!seen) affectedWords += kindWidth(result[i].kind);
        }
        int baseSlot = depth - affectedWords;
        int scratchSlot[8];
        int scratchReg[8];
        int scratchCount = 0;
        int scratchPos = 0;
        for (auto& e : result) {
            bool seen = false;
            for (int i = 0; i < scratchCount; ++i)
                if (scratchSlot[i] == e.slot) seen = true;
            if (seen) continue;
            scratchSlot[scratchCount] = e.slot;
            scratchReg[scratchCount] = scratchPos;
            scratchCount++;
            em.moveReg(scratchPos, slotReg(e.slot), e.kind);
            scratchPos += kindWidth(e.kind);
        }
        int writeSlot = baseSlot;
        for (auto& e : result) {
            int reg = 0;
            for (int i = 0; i < scratchCount; ++i)
                if (scratchSlot[i] == e.slot) reg = scratchReg[i];
            em.moveReg(slotReg(writeSlot), reg, e.kind);
            writeSlot += kindWidth(e.kind);
        }
        return;
    }
    if (op >= 0x60 && op <= 0x73) {  // arithmetic
        static const uint8_t kInt[] = {0x90, 0x91, 0x92, 0x93, 0x94};
        static const uint8_t kLong[] = {0x9b, 0x9c, 0x9d, 0x9e, 0x9f};
        static const uint8_t kFloat[] = {0xa6, 0xa7, 0xa8, 0xa9, 0xaa};
        static const uint8_t kDouble[] = {0xab, 0xac, 0xad, 0xae, 0xaf};
        int group = (op - 0x60) / 4, sub = (op - 0x60) % 4;
        Kind kind = sub == 0 ? Kind::Int : sub == 1 ? Kind::Long
                    : sub == 2 ? Kind::Float : Kind::Double;
        uint8_t dexOp = sub == 0 ? kInt[group] : sub == 1 ? kLong[group]
                        : sub == 2 ? kFloat[group] : kDouble[group];
        int bReg = topReg(kindWidth(kind));
        int aReg = slotReg(depth - 2 * kindWidth(kind));
        em.binop23x(dexOp, aReg, aReg, bReg, in.pc);
        return;
    }
    if (op >= 0x74 && op <= 0x77) {  // neg
        static const uint8_t kOps[] = {0x7b, 0x7d, 0x7f, 0x80};
        Kind kind = op == 0x74 ? Kind::Int : op == 0x75 ? Kind::Long
                    : op == 0x76 ? Kind::Float : Kind::Double;
        int reg = topReg(kindWidth(kind));
        em.unop12x(kOps[op - 0x74], reg, reg, kind, kind);
        return;
    }
    if (op >= 0x78 && op <= 0x83) {  // shifts / logic
        static const uint8_t kOps[] = {0x98, 0xa3, 0x99, 0xa4, 0x9a, 0xa5,
                                       0x95, 0xa0, 0x96, 0xa1, 0x97, 0xa2};
        bool isLong = (op % 2) == 1;
        if (op <= 0x7d) {  // shift: int distance on top
            int distReg = topReg(1);
            int valueReg = slotReg(depth - 1 - (isLong ? 2 : 1));
            em.binop23x(kOps[op - 0x78], valueReg, valueReg, distReg, in.pc);
        } else {
            int width = isLong ? 2 : 1;
            int bReg = topReg(width);
            int aReg = slotReg(depth - 2 * width);
            em.binop23x(kOps[op - 0x78], aReg, aReg, bReg, in.pc);
        }
        return;
    }
    if (op == 0x84) {  // iinc
        int reg = layout.localReg(in.operand);
        int32_t delta = in.operand2;
        if (reg <= 255 && delta >= -128 && delta <= 127) {
            em.emit(uint16_t(0xd8 | (reg << 8)));  // add-int/lit8
            em.emit(uint16_t(reg | ((delta & 0xFF) << 8)));
        } else if (reg <= 15 && delta >= -32768 && delta <= 32767) {
            em.emit(uint16_t(0xd0 | (reg << 8) | (reg << 12)));
            em.emit(uint16_t(delta));
        } else if (reg <= 255) {
            em.constInt(0, delta, in.pc);
            em.binop23x(0x90, reg, reg, 0, in.pc);
        } else {
            em.constInt(0, delta, in.pc);
            em.moveReg(1, reg, Kind::Int);
            em.binop23x(0x90, 1, 1, 0, in.pc);
            em.moveReg(reg, 1, Kind::Int);
        }
        return;
    }
    if (op >= 0x85 && op <= 0x93) {  // conversions
        static const uint8_t kOps[] = {0x81, 0x82, 0x83, 0x84, 0x85,
                                       0x86, 0x87, 0x88, 0x89, 0x8a,
                                       0x8b, 0x8c, 0x8d, 0x8e, 0x8f};
        static const Kind kFrom[] = {Kind::Int, Kind::Int, Kind::Int,
            Kind::Long, Kind::Long, Kind::Long, Kind::Float, Kind::Float,
            Kind::Float, Kind::Double, Kind::Double, Kind::Double,
            Kind::Int, Kind::Int, Kind::Int};
        static const Kind kTo[] = {Kind::Long, Kind::Float, Kind::Double,
            Kind::Int, Kind::Float, Kind::Double, Kind::Int, Kind::Long,
            Kind::Double, Kind::Int, Kind::Long, Kind::Float,
            Kind::Int, Kind::Int, Kind::Int};
        Kind from = kFrom[op - 0x85], to = kTo[op - 0x85];
        int srcReg = topReg(kindWidth(from));
        int dstReg = slotReg(depth - kindWidth(from));
        em.unop12x(kOps[op - 0x85], dstReg, srcReg, from, to);
        return;
    }
    if (op >= 0x94 && op <= 0x98) {  // cmp
        static const uint8_t kOps[] = {0x31, 0x2d, 0x2e, 0x2f, 0x30};
        Kind kind = op == 0x94 ? Kind::Long
                    : op <= 0x96 ? Kind::Float : Kind::Double;
        int bReg = topReg(kindWidth(kind));
        int aReg = slotReg(depth - 2 * kindWidth(kind));
        em.binop23x(kOps[op - 0x94], aReg, aReg, bReg, in.pc);
        return;
    }
    if (op >= 0x99 && op <= 0x9e) {  // if<cond>
        static const uint8_t kOps[] = {0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d};
        // ifeq, ifne, iflt, ifge, ifgt, ifle ->
        // if-eqz, if-nez, if-ltz, if-gez, if-gtz, if-lez
        em.condBranch(kOps[op - 0x99], topReg(1), 0, false, Kind::Int,
                      in.branchTarget, in.pc);
        return;
    }
    if (op >= 0x9f && op <= 0xa6) {  // if_icmp / if_acmp
        static const uint8_t kOps[] = {0x32, 0x33, 0x34, 0x35,
                                       0x36, 0x37, 0x32, 0x33};
        Kind kind = op >= 0xa5 ? Kind::Ref : Kind::Int;
        em.condBranch(kOps[op - 0x9f], topReg(2), topReg(1), true, kind,
                      in.branchTarget, in.pc);
        return;
    }
    if (op == 0xa7 || op == 0xc8) {  // goto
        em.gotoTo(in.branchTarget);
        return;
    }
    if (op == 0xaa || op == 0xab) {  // switch
        int reg = topReg(1);
        em.checkReg8(reg, in.pc, "switch");
        Payload payload;
        payload.switchPc = in.pc;
        payload.switchAddr = em.here();
        payload.packed = op == 0xaa;
        payload.caseCount = uint32_t(in.switchCases.size());
        if (em.materialise) {
            std::vector<std::pair<int32_t, uint32_t>> cases =
                in.switchCases;
            if (!payload.packed)
                std::sort(cases.begin(), cases.end());
            if (!cases.empty()) payload.firstKey = cases.front().first;
            payload.keys.reserve(cases.size());
            payload.targetPcs.reserve(cases.size());
            for (auto& c : cases) {
                payload.keys.push_back(c.first);
                payload.targetPcs.push_back(c.second);
            }
        }
        // Default is reached by falling through: DEX switch falls
        // through when no case matches, so emit a goto after it.
        uint32_t prevPayload =
            em.prevPayloadAddr && in.pc < em.addrSize &&
                    em.prevPayloadAddr[in.pc] != kNoAddr
                ? em.prevPayloadAddr[in.pc]
                : 0;
        em.emit(uint16_t((payload.packed ? 0x2b : 0x2c) | (reg << 8)));
        em.emit32(uint32_t(int32_t(prevPayload) - int32_t(em.here() - 1)));
        em.payloads.push_back(std::move(payload));
        em.gotoTo(uint32_t(in.switchDefault));
        return;
    }
    if (op >= 0xac && op <= 0xb1) {  // return
        if (op == 0xb1) {
            em.emit(0x000e);  // return-void
        } else {
            Kind kind = op == 0xad ? Kind::Long
                        : op == 0xaf ? Kind::Double
                        : op == 0xb0 ? Kind::Ref : Kind::Int;
            int reg = topReg(kindWidth(kind));
            em.checkReg8(reg, in.pc, "return");
            uint8_t dexOp = kind == Kind::Long || kind == Kind::Double
                                ? 0x10
                                : kind == Kind::Ref ? 0x11 : 0x0f;
            em.emit(uint16_t(dexOp | (reg << 8)));
        }
        return;
    }
    if (op >= 0xb2 && op <= 0xb5) {  // field access
        auto ref = ctx.ref(uint16_t(in.operand), in.pc);
        Kind kind = kindOfDescriptor(ref.descriptor);
        int variant = kind == Kind::Long || kind == Kind::Double ? 1
                      : kind == Kind::Ref ? 2
                      : ref.descriptor == "Z" ? 3
                      : ref.descriptor == "B" ? 4
                      : ref.descriptor == "C" ? 5
                      : ref.descriptor == "S" ? 6 : 0;
        if (op == 0xb2 || op == 0xb3) {  // sget/sput 21c
            int reg = op == 0xb2 ? slotReg(depth) : topReg(kindWidth(kind));
            em.checkReg8(reg, in.pc, "static field access");
            em.emit(uint16_t(((op == 0xb2 ? 0x60 : 0x67) + variant) |
                             (reg << 8)));
            em.fixup(dex::DexRefFixup::Kind::Field, ref.owner, ref.name,
                     ref.descriptor, 1);
        } else {  // iget/iput 22c, 4-bit registers
            int valueReg = op == 0xb4
                               ? slotReg(depth - 1)
                               : topReg(kindWidth(kind));
            int objectReg = op == 0xb4
                                ? topReg(1)
                                : slotReg(depth - kindWidth(kind) - 1);
            int dexValue = valueReg, dexObject = objectReg;
            if (dexObject > 15) {
                em.moveReg(1, objectReg, Kind::Ref);
                dexObject = 1;
            }
            bool valueViaScratch = dexValue > 15;
            if (valueViaScratch && op == 0xb5)
                em.moveReg(0, valueReg, kind);
            if (valueViaScratch) dexValue = 0;
            em.emit(uint16_t(((op == 0xb4 ? 0x52 : 0x59) + variant) |
                             (dexValue << 8) | (dexObject << 12)));
            em.fixup(dex::DexRefFixup::Kind::Field, ref.owner, ref.name,
                     ref.descriptor, 1);
            if (valueViaScratch && op == 0xb4)
                em.moveReg(valueReg, 0, kind);
        }
        return;
    }
    if (op == 0xba) {  // invokedynamic (desugared)
        const IndySite& site =
            ctx.plan->sites[ctx.plan->siteByCp.at(uint16_t(in.operand))];
        int captureWords = 0;
        for (const std::string& capture : site.captures)
            captureWords += typeWidth(capture);
        int baseSlot = depth - captureWords;
        int staging = layout.stagingBase();
        if (site.kind == IndySite::Kind::Lambda) {
            // Stage captures first: the result slot is the first
            // capture slot, so it is only overwritten afterwards.
            int offset = 1, slot = baseSlot;
            for (const std::string& capture : site.captures) {
                em.moveReg(staging + offset, slotReg(slot),
                           kindOfDescriptor(capture));
                offset += typeWidth(capture);
                slot += typeWidth(capture);
            }
            int dst = slotReg(baseSlot);
            em.checkReg8(dst, in.pc, "new-instance (lambda)");
            em.emit(uint16_t(0x22 | (dst << 8)));  // new-instance
            em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                     descriptorOf(site.syntheticName));
            em.moveReg(staging, dst, Kind::Ref);
            std::string ctorDesc = "(";
            for (const std::string& capture : site.captures)
                ctorDesc += capture;
            ctorDesc += ")V";
            em.emit(uint16_t(0x76 | ((1 + captureWords) << 8)));
            em.fixup(dex::DexRefFixup::Kind::Method,
                     descriptorOf(site.syntheticName), "<init>",
                     ctorDesc);
            em.emit(uint16_t(staging));
            return;
        }
        // String concat: StringBuilder chain in the extra area
        // (builder + one constant temp), arguments staged per append.
        int builder = layout.extraBase();
        int temp = builder + 1;
        em.checkReg8(builder, in.pc, "string concat builder");
        em.checkReg8(temp, in.pc, "string concat temp");
        auto appendCall = [&](const std::string& appendDesc) {
            em.emit(uint16_t(0x74 | ((paramWords(appendDesc, ctx) + 1) << 8)));  // invoke-virtual/range
            em.fixup(dex::DexRefFixup::Kind::Method,
                     "Ljava/lang/StringBuilder;", "append", appendDesc);
            em.emit(uint16_t(staging));
            em.emit(uint16_t(0x0c | (builder << 8)));  // move-result-object
        };
        auto stageBuilder = [&]() {
            em.moveReg(staging, builder, Kind::Ref);
        };
        em.emit(uint16_t(0x22 | (builder << 8)));  // new-instance
        em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                 "Ljava/lang/StringBuilder;");
        stageBuilder();
        em.emit(uint16_t(0x76 | (1 << 8)));  // invoke-direct/range
        em.fixup(dex::DexRefFixup::Kind::Method,
                 "Ljava/lang/StringBuilder;", "<init>", "()V");
        em.emit(uint16_t(staging));
        size_t argIndex = 0, constIndex = 0;
        int argSlot = baseSlot;
        size_t pos = 0;
        while (pos < site.recipe.size()) {
            char ch = site.recipe[pos];
            if (ch == '\x01') {
                const std::string& type = site.captures[argIndex++];
                stageBuilder();
                em.moveReg(staging + 1, slotReg(argSlot),
                           kindOfDescriptor(type));
                argSlot += typeWidth(type);
                std::string appendDesc;
                if (type == "Z") appendDesc = "(Z)Ljava/lang/StringBuilder;";
                else if (type == "C") appendDesc = "(C)Ljava/lang/StringBuilder;";
                else if (type == "B" || type == "S" || type == "I")
                    appendDesc = "(I)Ljava/lang/StringBuilder;";
                else if (type == "J") appendDesc = "(J)Ljava/lang/StringBuilder;";
                else if (type == "F") appendDesc = "(F)Ljava/lang/StringBuilder;";
                else if (type == "D") appendDesc = "(D)Ljava/lang/StringBuilder;";
                else if (type == "Ljava/lang/String;")
                    appendDesc =
                        "(Ljava/lang/String;)Ljava/lang/StringBuilder;";
                else
                    // String.valueOf(Object) semantics for every
                    // other reference type (arrays included).
                    appendDesc =
                        "(Ljava/lang/Object;)Ljava/lang/StringBuilder;";
                appendCall(appendDesc);
                pos++;
            } else if (ch == '\x02') {
                const IndySite::ConstArg& arg =
                    site.constArgs[constIndex++];
                stageBuilder();
                std::string appendDesc;
                if (arg.tag == 8) {
                    em.emit(uint16_t(0x1a | (temp << 8)));
                    em.fixup(dex::DexRefFixup::Kind::String, "",
                             arg.text, "");
                    em.moveReg(staging + 1, temp, Kind::Ref);
                    appendDesc =
                        "(Ljava/lang/String;)Ljava/lang/StringBuilder;";
                } else if (arg.tag == 7) {
                    em.emit(uint16_t(0x1c | (temp << 8)));  // const-class
                    em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                             descriptorOf(arg.text));
                    em.moveReg(staging + 1, temp, Kind::Ref);
                    appendDesc =
                        "(Ljava/lang/Object;)Ljava/lang/StringBuilder;";
                } else if (arg.tag == 3) {
                    em.constInt(temp, int32_t(uint32_t(arg.bits)), in.pc);
                    em.moveReg(staging + 1, temp, Kind::Int);
                    appendDesc = "(I)Ljava/lang/StringBuilder;";
                } else if (arg.tag == 4) {
                    em.constInt(temp, int32_t(uint32_t(arg.bits)), in.pc);
                    em.moveReg(staging + 1, temp, Kind::Float);
                    appendDesc = "(F)Ljava/lang/StringBuilder;";
                } else if (arg.tag == 5) {
                    em.constWide(temp, arg.bits, in.pc);
                    em.moveReg(staging + 1, temp, Kind::Long);
                    appendDesc = "(J)Ljava/lang/StringBuilder;";
                } else {  // tag 6 double
                    em.constWide(temp, arg.bits, in.pc);
                    em.moveReg(staging + 1, temp, Kind::Double);
                    appendDesc = "(D)Ljava/lang/StringBuilder;";
                }
                appendCall(appendDesc);
                pos++;
            } else {
                size_t end = pos;
                while (end < site.recipe.size() &&
                       site.recipe[end] != '\x01' &&
                       site.recipe[end] != '\x02')
                    end++;
                stageBuilder();
                em.emit(uint16_t(0x1a | (temp << 8)));  // const-string
                em.fixup(dex::DexRefFixup::Kind::String, "",
                         site.recipe.substr(pos, end - pos), "");
                em.moveReg(staging + 1, temp, Kind::Ref);
                appendCall("(Ljava/lang/String;)Ljava/lang/StringBuilder;");
                pos = end;
            }
        }
        stageBuilder();
        em.emit(uint16_t(0x74 | (1 << 8)));  // invoke-virtual/range
        em.fixup(dex::DexRefFixup::Kind::Method,
                 "Ljava/lang/StringBuilder;", "toString",
                 "()Ljava/lang/String;");
        em.emit(uint16_t(staging));
        int dst = slotReg(baseSlot);
        em.checkReg8(dst, in.pc, "move-result (string concat)");
        em.emit(uint16_t(0x0c | (dst << 8)));  // move-result-object
        return;
    }
    if (op >= 0xb6 && op <= 0xb9) {  // invoke*
        auto ref = ctx.ref(uint16_t(in.operand), in.pc);
        ParamKinds kinds = paramKinds(ref.descriptor, ctx);
        bool hasReceiver = op != 0xb8;
        int argWords = hasReceiver ? 1 : 0;
        for (size_t i = 0; i < kinds.size(); ++i)
            argWords += kindWidth(kinds[i]);
        if (argWords > 255)
            ctx.failAt(in.pc, "invoke argument words exceed 255");
        int baseSlot = depth - argWords;
        int staging = layout.stagingBase();
        // Stage receiver + arguments contiguously.
        int offset = 0;
        if (hasReceiver) {
            em.moveReg(staging, slotReg(baseSlot), Kind::Ref);
            offset = 1;
        }
        int slot = baseSlot + offset;
        for (size_t i = 0; i < kinds.size(); ++i) {
            Kind k = kinds[i];
            em.moveReg(staging + offset, slotReg(slot), k);
            offset += kindWidth(k);
            slot += kindWidth(k);
        }
        uint8_t dexOp;
        if (op == 0xb6)  // invokevirtual
            dexOp = ref.tag == 11 ? 0x78 : 0x74;  // interface ref -> interface
        else if (op == 0xb7) {  // invokespecial
            bool direct = ref.name == "<init>" ||
                          ref.owner == std::string_view(ctx.cls.binaryName);
            dexOp = direct ? 0x76 : 0x75;  // direct/range, super/range
        } else if (op == 0xb8)
            dexOp = 0x77;  // static/range
        else
            dexOp = 0x78;  // interface/range
        em.emit(uint16_t(dexOp | (argWords << 8)));
        em.fixup(dex::DexRefFixup::Kind::Method, ref.owner, ref.name,
                 ref.descriptor, 1);
        em.emit(uint16_t(staging));
        if (auto ret = returnKind(ref.descriptor, ctx)) {
            Kind kind = *ret;
            int dst = slotReg(baseSlot);
            em.checkReg8(dst, in.pc, "move-result");
            uint8_t resultOp = kind == Kind::Long || kind == Kind::Double
                                   ? 0x0b
                                   : kind == Kind::Ref ? 0x0c : 0x0a;
            em.emit(uint16_t(resultOp | (dst << 8)));
        }
        return;
    }
    if (op == 0xbb) {  // new
        int dst = slotReg(depth);
        em.checkReg8(dst, in.pc, "new-instance");
        em.emit(uint16_t(0x22 | (dst << 8)));
        em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                 ctx.className(uint16_t(in.operand), in.pc), 2);
        return;
    }
    if (op == 0xbc || op == 0xbd) {  // newarray/anewarray
        std::string_view type;
        int typeWrap = 0;
        if (op == 0xbc) {
            static const char* kTypes[] = {nullptr, nullptr, nullptr, nullptr,
                                           "[Z", "[C", "[F", "[D",
                                           "[B", "[S", "[I", "[J"};
            if (in.operand < 4 || in.operand > 11)
                ctx.failAt(in.pc, "bad newarray element type " +
                                      std::to_string(in.operand));
            type = kTypes[in.operand];
        } else {
            type = ctx.className(uint16_t(in.operand), in.pc);
            typeWrap = 4;  // array of binary name
        }
        int sizeReg = topReg(1);
        int dstReg = slotReg(depth - 1);
        int dexDst = dstReg, dexSize = sizeReg;
        if (dexSize > 15) {
            em.moveReg(1, sizeReg, Kind::Int);
            dexSize = 1;
        }
        bool dstViaScratch = dexDst > 15;
        if (dstViaScratch) dexDst = 0;
        em.emit(uint16_t(0x23 | (dexDst << 8) | (dexSize << 12)));
        em.fixup(dex::DexRefFixup::Kind::Type, "", "", type, typeWrap);
        if (dstViaScratch) em.moveReg(dstReg, 0, Kind::Ref);
        return;
    }
    if (op == 0xbe) {  // arraylength
        int reg = topReg(1);
        em.unop12x(0x21, reg, reg, Kind::Ref, Kind::Int);
        return;
    }
    if (op == 0xbf) {  // athrow
        int reg = topReg(1);
        em.checkReg8(reg, in.pc, "throw");
        em.emit(uint16_t(0x27 | (reg << 8)));
        return;
    }
    if (op == 0xc0) {  // checkcast
        int reg = topReg(1);
        em.checkReg8(reg, in.pc, "check-cast");
        em.emit(uint16_t(0x1f | (reg << 8)));
        em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                 ctx.className(uint16_t(in.operand), in.pc), 2);
        return;
    }
    if (op == 0xc1) {  // instanceof
        int reg = topReg(1);
        int dexReg = reg;
        bool viaScratch = dexReg > 15;
        if (viaScratch) {
            em.moveReg(0, reg, Kind::Ref);
            dexReg = 0;
        }
        em.emit(uint16_t(0x20 | (dexReg << 8) | (dexReg << 12)));
        em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                 ctx.className(uint16_t(in.operand), in.pc), 2);
        if (viaScratch) em.moveReg(reg, 0, Kind::Int);
        return;
    }
    if (op == 0xc2 || op == 0xc3) {  // monitorenter/exit
        int reg = topReg(1);
        em.checkReg8(reg, in.pc, "monitor");
        em.emit(uint16_t((op == 0xc2 ? 0x1d : 0x1e) | (reg << 8)));
        return;
    }
    if (op == 0xc5) {  // multianewarray: synthesized nested loops
        int dims = in.operand2;
        if (dims < 1 || dims > 16)
            ctx.failAt(in.pc, "multianewarray dimensions outside subset: " +
                                  std::to_string(dims));
        std::string_view arrayType =
            ctx.className(uint16_t(in.operand), in.pc);  // e.g. [[I
        int levels = 0;
        while (levels < int(arrayType.size()) && arrayType[levels] == '[')
            ++levels;
        if (levels < dims)
            ctx.failAt(in.pc, "multianewarray type has fewer dimensions "
                              "than the dimension count");
        int extra = layout.extraBase();
        auto dimReg = [&](int l) { return extra + l; };
        auto arrReg = [&](int l) { return extra + dims + l; };
        auto idxReg = [&](int l) { return extra + 2 * dims + l; };
        for (int l = 0; l < dims; ++l) {
            em.checkReg8(arrReg(l), in.pc, "multianewarray");
            em.moveReg(dimReg(l), slotReg(depth - dims + l), Kind::Int);
        }
        // Recursive emission with internal labels patched afterwards.
        struct Patch { size_t at; int label; bool is32; };
        std::vector<Patch> patches;
        std::map<int, uint32_t> labels;
        int nextLabel = 0;
        std::function<void(int)> emitLevel = [&](int level) {
            // arr[level] = new type_level[dim[level]]
            std::string_view type = arrayType.substr(size_t(level));
            int dexDst = arrReg(level), dexSize = dimReg(level);
            if (dexSize > 15) {
                em.moveReg(1, dimReg(level), Kind::Int);
                dexSize = 1;
            }
            bool dstViaScratch = dexDst > 15;
            if (dstViaScratch) dexDst = 0;
            em.emit(uint16_t(0x23 | (dexDst << 8) | (dexSize << 12)));
            em.fixup(dex::DexRefFixup::Kind::Type, "", "", type);
            if (dstViaScratch) em.moveReg(arrReg(level), 0, Kind::Ref);
            if (level == dims - 1) return;
            em.constInt(idxReg(level), 0, in.pc);
            int loopLabel = nextLabel++;
            int endLabel = nextLabel++;
            labels[loopLabel] = em.here();
            // if idx >= dim goto end, via sub + if-gez
            em.binop23x(0x91, 2, idxReg(level), dimReg(level), in.pc);
            em.emit(uint16_t(0x3b | (2 << 8)));  // if-gez v2, +offset
            patches.push_back({em.here(), endLabel, false});
            em.emit(0);
            emitLevel(level + 1);
            // aput-object arr[level+1], arr[level], idx[level]
            em.binop23x(0x4d, arrReg(level + 1), arrReg(level),
                        idxReg(level), in.pc);
            // idx[level]++
            em.emit(uint16_t(0xd8 | (idxReg(level) << 8)));
            em.emit(uint16_t(idxReg(level) | (1 << 8)));
            em.emit(0x29);  // goto/16 loop
            patches.push_back({em.here(), loopLabel, false});
            em.emit(0);
            labels[endLabel] = em.here();
        };
        emitLevel(0);
        for (const Patch& patch : patches) {
            int32_t offset = int32_t(labels[patch.label]) -
                             int32_t(patch.at - 1);
            if (offset < -32768 || offset > 32767)
                ctx.failAt(in.pc, "multianewarray loop offset overflow");
            em.code[patch.at] = uint16_t(offset);
        }
        em.moveReg(slotReg(depth - dims), arrReg(0), Kind::Ref);
        return;
    }
    if (op == 0xc6 || op == 0xc7) {  // ifnull/ifnonnull
        em.condBranch(op == 0xc6 ? 0x38 : 0x39, topReg(1), 0, false,
                      Kind::Ref, in.branchTarget, in.pc);
        return;
    }
    ctx.failAt(in.pc, "opcode 0x" + std::to_string(op) +
                          " is outside the D8 subset");
}


// --- synthetic lambda class + host accessor generation -------------------------

struct SynthCode {
    std::vector<uint16_t> code;
    std::vector<dex::DexRefFixup> fixups;
    std::string where;
    void emit(uint16_t unit) { code.push_back(unit); }
    void fixup(dex::DexRefFixup::Kind kind, const std::string& owner,
               const std::string& name, const std::string& descriptor) {
        dex::DexRefFixup f;
        f.kind = kind;
        f.codeUnitOffset = uint32_t(code.size());
        f.owner = owner;
        f.name = name;
        f.descriptor = descriptor;
        fixups.push_back(std::move(f));
        emit(0);
    }
    void checkReg8(int reg, const char* what) const {
        if (reg < 0 || reg > 255)
            fail(where + ": lambda synthetic " + what + " register " +
                 std::to_string(reg) +
                 " exceeds the 8-bit DEX field (outside the D8 subset)");
    }
    void moveReg(int dst, int src, Kind kind) {
        if (dst == src) return;
        uint8_t base = kind == Kind::Long || kind == Kind::Double
                           ? 0x04
                           : kind == Kind::Ref ? 0x07 : 0x01;
        if (dst <= 15 && src <= 15) {
            emit(uint16_t(base | (dst << 8) | (src << 12)));
        } else if (dst <= 255) {
            emit(uint16_t((base + 1) | (dst << 8)));
            emit(uint16_t(src));
        } else {
            emit(uint16_t(base + 2));
            emit(uint16_t(dst));
            emit(uint16_t(src));
        }
    }
    void constInt(int dst, int32_t value) {
        checkReg8(dst, "const");
        if (dst <= 15 && value >= -8 && value <= 7) {
            emit(uint16_t(0x12 | (dst << 8) | ((value & 0xF) << 12)));
        } else if (value >= -32768 && value <= 32767) {
            emit(uint16_t(0x13 | (dst << 8)));
            emit(uint16_t(value));
        } else {
            emit(uint16_t(0x14 | (dst << 8)));
            emit(uint16_t(uint32_t(value) & 0xFFFF));
            emit(uint16_t(uint32_t(value) >> 16));
        }
    }
    void invokeRange(uint8_t op, int argWords, int firstReg,
                     const std::string& ownerDesc,
                     const std::string& name,
                     const std::string& descriptor) {
        if (argWords > 255)
            fail(where + ": lambda synthetic invoke argument words " +
                 std::to_string(argWords) + " exceed 255");
        emit(uint16_t(op | (argWords << 8)));
        fixup(dex::DexRefFixup::Kind::Method, ownerDesc, name,
              descriptor);
        emit(uint16_t(firstReg));
    }
    void moveResult(int dst, const std::string& type) {
        checkReg8(dst, "move-result");
        Kind kind = kindOfDescriptor(type);
        uint8_t op = kind == Kind::Long || kind == Kind::Double
                         ? 0x0b
                         : kind == Kind::Ref ? 0x0c : 0x0a;
        emit(uint16_t(op | (dst << 8)));
    }
    void returnValue(int reg, const std::string& type) {
        if (type == "V") {
            emit(0x000e);  // return-void
            return;
        }
        checkReg8(reg, "return");
        Kind kind = kindOfDescriptor(type);
        uint8_t op = kind == Kind::Long || kind == Kind::Double
                         ? 0x10
                         : kind == Kind::Ref ? 0x11 : 0x0f;
        emit(uint16_t(op | (reg << 8)));
    }
    // iget/iput family (22c, 4-bit registers) with scratch fallback.
    // scratch0/scratch1 must not hold live values.
    void fieldAccess(bool isGet, bool isStatic, int valueReg,
                     int objectReg, const std::string& ownerDesc,
                     const std::string& name,
                     const std::string& fieldType, int scratch0,
                     int scratch1) {
        Kind kind = kindOfDescriptor(fieldType);
        int variant = kind == Kind::Long || kind == Kind::Double ? 1
                      : kind == Kind::Ref ? 2
                      : fieldType == "Z" ? 3
                      : fieldType == "B" ? 4
                      : fieldType == "C" ? 5
                      : fieldType == "S" ? 6 : 0;
        if (isStatic) {
            checkReg8(valueReg, "static field access");
            emit(uint16_t(((isGet ? 0x60 : 0x67) + variant) |
                          (valueReg << 8)));
            fixup(dex::DexRefFixup::Kind::Field, ownerDesc, name,
                  fieldType);
            return;
        }
        int dexObject = objectReg;
        if (dexObject > 15) {
            moveReg(scratch0, objectReg, Kind::Ref);
            dexObject = scratch0;
        }
        int dexValue = valueReg;
        bool valueViaScratch = dexValue > 15;
        if (valueViaScratch && !isGet)
            moveReg(scratch1, valueReg, kind);
        if (valueViaScratch) dexValue = scratch1;
        emit(uint16_t(((isGet ? 0x52 : 0x59) + variant) |
                      (dexValue << 8) | (dexObject << 12)));
        fixup(dex::DexRefFixup::Kind::Field, ownerDesc, name,
              fieldType);
        if (valueViaScratch && isGet)
            moveReg(valueReg, scratch1, kind);
    }
    void checkCast(int reg, const std::string& typeDesc) {
        checkReg8(reg, "check-cast");
        emit(uint16_t(0x1f | (reg << 8)));
        fixup(dex::DexRefFixup::Kind::Type, "", "", typeDesc);
    }
};

// LambdaMetafactory type adaptation for one value: identity,
// reference cast, primitive conversion, boxing, unboxing.
// convBase is a 2-register conversion staging area.
void adaptValue(SynthCode& sc, int srcReg, const std::string& srcType,
                int dstReg, const std::string& dstType, int convBase) {
    if (srcType == dstType) {
        sc.moveReg(dstReg, srcReg, kindOfDescriptor(srcType));
        return;
    }
    bool srcRef = isRefType(srcType), dstRef = isRefType(dstType);
    if (srcRef && dstRef) {
        sc.moveReg(dstReg, srcReg, Kind::Ref);
        if (dstType != "Ljava/lang/Object;")
            sc.checkCast(dstReg, dstType);
        return;
    }
    auto wrapperOf = [](const std::string& prim) -> std::string {
        if (prim == "Z") return "Ljava/lang/Boolean;";
        if (prim == "B") return "Ljava/lang/Byte;";
        if (prim == "C") return "Ljava/lang/Character;";
        if (prim == "S") return "Ljava/lang/Short;";
        if (prim == "I") return "Ljava/lang/Integer;";
        if (prim == "J") return "Ljava/lang/Long;";
        if (prim == "F") return "Ljava/lang/Float;";
        return "Ljava/lang/Double;";
    };
    if (!srcRef && dstRef) {  // boxing
        std::string wrapper = wrapperOf(srcType);
        sc.moveReg(convBase, srcReg, kindOfDescriptor(srcType));
        sc.invokeRange(0x77, typeWidth(srcType), convBase, wrapper,
                       "valueOf", "(" + srcType + ")" + wrapper);
        sc.moveResult(dstReg, wrapper);
        if (dstType != wrapper && dstType != "Ljava/lang/Object;")
            sc.checkCast(dstReg, dstType);
        return;
    }
    if (srcRef && !dstRef) {  // unboxing
        std::string wrapper = wrapperOf(dstType);
        const char* valueMethod =
            dstType == "Z" ? "booleanValue"
            : dstType == "B" ? "byteValue"
            : dstType == "C" ? "charValue"
            : dstType == "S" ? "shortValue"
            : dstType == "I" ? "intValue"
            : dstType == "J" ? "longValue"
            : dstType == "F" ? "floatValue"
                             : "doubleValue";
        sc.moveReg(convBase, srcReg, Kind::Ref);
        sc.checkCast(convBase, wrapper);
        sc.invokeRange(0x74, 1, convBase, wrapper, valueMethod,
                       "()" + dstType);
        sc.moveResult(dstReg, dstType);
        return;
    }
    // Primitive to primitive.
    auto category = [](const std::string& t) {
        return t == "J" ? 'J' : t == "F" ? 'F' : t == "D" ? 'D' : 'I';
    };
    char from = category(srcType), to = category(dstType);
    if (from == to) {
        // int-family narrowing to byte/char/short; boolean is a
        // plain int move (values are 0/1 by construction).
        if (dstType == "B" || dstType == "C" || dstType == "S") {
            uint8_t op = dstType == "B" ? 0x8d
                         : dstType == "C" ? 0x8e : 0x8f;
            if (dstReg <= 15 && srcReg <= 15) {
                sc.emit(uint16_t(op | (dstReg << 8) | (srcReg << 12)));
            } else {
                sc.moveReg(convBase, srcReg, Kind::Int);
                sc.emit(uint16_t(op | (convBase << 8) |
                                 (convBase << 12)));
                sc.moveReg(dstReg, convBase, Kind::Int);
            }
        } else {
            sc.moveReg(dstReg, srcReg, Kind::Int);
        }
        return;
    }
    uint8_t op = 0;
    if (from == 'I' && to == 'J') op = 0x81;
    else if (from == 'I' && to == 'F') op = 0x82;
    else if (from == 'I' && to == 'D') op = 0x83;
    else if (from == 'J' && to == 'I') op = 0x84;
    else if (from == 'J' && to == 'F') op = 0x85;
    else if (from == 'J' && to == 'D') op = 0x86;
    else if (from == 'F' && to == 'I') op = 0x87;
    else if (from == 'F' && to == 'J') op = 0x88;
    else if (from == 'F' && to == 'D') op = 0x89;
    else if (from == 'D' && to == 'I') op = 0x8a;
    else if (from == 'D' && to == 'J') op = 0x8b;
    else if (from == 'D' && to == 'F') op = 0x8c;
    if (dstReg <= 15 && srcReg <= 15) {
        sc.emit(uint16_t(op | (dstReg << 8) | (srcReg << 12)));
    } else {
        sc.moveReg(convBase, srcReg, kindOfDescriptor(srcType));
        sc.emit(uint16_t(op | (convBase << 8) | (convBase << 12)));
        sc.moveReg(dstReg, convBase, kindOfDescriptor(dstType));
    }
}

std::string accessorDescriptor(const IndySite& site) {
    std::string desc = "(";
    for (const std::string& param : site.implParams) desc += param;
    desc += ")" + site.implReturn;
    return desc;
}

// Host accessor for impls the synthetic class cannot reach
// (super-method / protected). Static, package-private synthetic;
// its parameters are the already-adapted impl arguments.
dex::DexMethod makeAccessor(const ClassFile& host,
                            const IndySite& site) {
    dex::DexMethod out;
    out.name = site.accessorName;
    out.descriptor = accessorDescriptor(site);
    out.accessFlags = 0x0008 | 0x1000;  // static synthetic
    SynthCode sc;
    sc.where = host.binaryName + "." + site.accessorName;
    int insWords = 0;
    for (const std::string& param : site.implParams)
        insWords += typeWidth(param);
    bool field = site.implKind >= 1 && site.implKind <= 4;
    bool ctor = site.implKind == 8;
    int stagingWords = ctor ? insWords + 1 : 0;
    int tempWords = 2;
    int paramsBase = stagingWords + tempWords;
    int registers = paramsBase + insWords;
    if (registers > 255)
        fail(sc.where + ": lambda accessor register count " +
             std::to_string(registers) +
             " exceeds the 8-bit DEX field (outside the D8 subset)");
    out.registersSize = uint16_t(registers);
    out.insSize = uint16_t(insWords);
    out.outsSize = uint16_t(std::max(stagingWords, insWords));
    int result = stagingWords;  // temp pair
    int scratch0 = result, scratch1 = result + 1;
    std::string ownerDesc = descriptorOf(site.implOwner);
    if (ctor) {
        int offset = 1, slot = paramsBase;
        for (const std::string& param : site.implParams) {
            sc.moveReg(offset, slot, kindOfDescriptor(param));
            offset += typeWidth(param);
            slot += typeWidth(param);
        }
        sc.checkReg8(0, "new-instance");
        sc.emit(uint16_t(0x22));  // new-instance v0
        sc.fixup(dex::DexRefFixup::Kind::Type, "", "", ownerDesc);
        sc.invokeRange(0x76, insWords + 1, 0, ownerDesc, "<init>",
                       site.implDescriptor);
        sc.returnValue(0, site.implReturn);
    } else if (field) {
        bool isStatic = site.implKind == 2 || site.implKind == 4;
        bool isSetter = site.implKind == 3 || site.implKind == 4;
        if (isSetter) {
            int valueReg = paramsBase + (isStatic ? 0 : 1);
            sc.fieldAccess(false, isStatic, valueReg, paramsBase,
                           ownerDesc, site.implName,
                           site.implDescriptor, scratch0, scratch1);
            sc.returnValue(0, "V");
        } else {
            sc.fieldAccess(true, isStatic, result, paramsBase,
                           ownerDesc, site.implName,
                           site.implDescriptor, scratch0, scratch1);
            sc.returnValue(result, site.implReturn);
        }
    } else {
        uint8_t op = site.implKind == 5 ? 0x74
                     : site.implKind == 6 ? 0x77
                     : site.implKind == 9 ? 0x78
                                          : 0x75;  // special -> super
        sc.invokeRange(op, insWords, paramsBase, ownerDesc,
                       site.implName, site.implDescriptor);
        if (site.implReturn != "V") sc.moveResult(result,
                                                  site.implReturn);
        sc.returnValue(result, site.implReturn);
    }
    out.code = std::move(sc.code);
    out.fixups = std::move(sc.fixups);
    return out;
}

dex::DexClass makeLambdaClass(const ClassFile& host,
                              const IndySite& site) {
    dex::DexClass out;
    out.binaryName = site.syntheticName;
    out.superName = "java/lang/Object";
    out.interfaces.push_back(binaryOfType(site.resultType));
    for (const std::string& marker : site.markerInterfaces)
        if (marker != out.interfaces[0]) out.interfaces.push_back(marker);
    out.accessFlags = 0x0001 | 0x0010 | 0x1000;  // public final synthetic
    out.sourceFile = host.sourceFile;
    std::string where = host.binaryName + " lambda " + site.name +
                        site.descriptor;
    for (size_t i = 0; i < site.captures.size(); ++i) {
        dex::DexField field;
        field.name = "f$" + std::to_string(i);
        field.type = site.captures[i];
        field.accessFlags = 0x0002 | 0x0010 | 0x1000;
        out.fields.push_back(field);
    }
    // Constructor: super(), then store captures.
    {
        dex::DexMethod ctor;
        ctor.name = "<init>";
        ctor.descriptor = "(";
        for (const std::string& capture : site.captures)
            ctor.descriptor += capture;
        ctor.descriptor += ")V";
        ctor.accessFlags = 0x0001 | 0x1000 | 0x10000;
        SynthCode sc;
        sc.where = where;
        int captureWords = 0;
        for (const std::string& capture : site.captures)
            captureWords += typeWidth(capture);
        int paramsBase = 3;  // staging v0, scratch v1/v2
        int registers = paramsBase + 1 + captureWords;
        if (registers > 255)
            fail(where + ": lambda synthetic register count exceeds "
                         "the 8-bit DEX field (outside the D8 subset)");
        ctor.registersSize = uint16_t(registers);
        ctor.insSize = uint16_t(1 + captureWords);
        ctor.outsSize = 1;
        int thisReg = paramsBase;
        sc.moveReg(0, thisReg, Kind::Ref);
        sc.invokeRange(0x76, 1, 0, "Ljava/lang/Object;", "<init>",
                       "()V");
        int slot = thisReg + 1;
        for (size_t i = 0; i < site.captures.size(); ++i) {
            sc.fieldAccess(false, false, slot, thisReg,
                           descriptorOf(site.syntheticName),
                           "f$" + std::to_string(i), site.captures[i],
                           1, 2);
            slot += typeWidth(site.captures[i]);
        }
        sc.returnValue(0, "V");
        ctor.code = std::move(sc.code);
        ctor.fixups = std::move(sc.fixups);
        out.methods.push_back(std::move(ctor));
    }
    // SAM method plus bridge/instantiated variants.
    std::vector<std::pair<std::string, bool>> variants;
    variants.emplace_back(site.samDescriptor, false);
    if (site.instantiatedDescriptor != site.samDescriptor)
        variants.emplace_back(site.instantiatedDescriptor, true);
    for (const std::string& bridge : site.bridgeDescriptors)
        if (bridge != site.samDescriptor &&
            bridge != site.instantiatedDescriptor)
            variants.emplace_back(bridge, true);
    for (const auto& [descriptor, isBridge] : variants) {
        DescriptorParts sam = splitDescriptor(descriptor, where);
        dex::DexMethod method;
        method.name = site.name;
        method.descriptor = descriptor;
        method.accessFlags =
            0x0001 | (isBridge ? (0x0040 | 0x1000) : 0);
        SynthCode sc;
        sc.where = where;
        bool field = site.implKind >= 1 && site.implKind <= 4;
        bool ctor = site.implKind == 8 && site.accessorName.empty();
        int implWords = 0;
        for (const std::string& param : site.implParams)
            implWords += typeWidth(param);
        int stagingWords = implWords + (ctor ? 1 : 0);
        int convBase = stagingWords;
        int result = convBase + 2;
        int scratch0 = result + 2, scratch1 = scratch0 + 1;
        int paramsBase = scratch1 + 1;
        int paramWords = 1;
        for (const std::string& param : sam.params)
            paramWords += typeWidth(param);
        int registers = paramsBase + paramWords;
        if (registers > 255)
            fail(where + ": lambda synthetic register count exceeds "
                         "the 8-bit DEX field (outside the D8 subset)");
        method.registersSize = uint16_t(registers);
        method.insSize = uint16_t(paramWords);
        method.outsSize = uint16_t(std::max(stagingWords, 2));
        int thisReg = paramsBase;
        // Fill the impl argument staging: captures from fields,
        // then SAM arguments, each adapted to the impl type.
        int stagingOffset = ctor ? 1 : 0;
        int samSlot = thisReg + 1;
        for (size_t i = 0; i < site.implParams.size(); ++i) {
            std::string srcType;
            int srcReg;
            if (i < site.captures.size()) {
                srcType = site.captures[i];
                srcReg = result;  // temp pair, reused per argument
                sc.fieldAccess(true, false, srcReg, thisReg,
                               descriptorOf(site.syntheticName),
                               "f$" + std::to_string(i), srcType,
                               scratch0, scratch1);
            } else {
                size_t samIndex = i - site.captures.size();
                srcType = sam.params[samIndex];
                srcReg = samSlot;
                samSlot += typeWidth(srcType);
            }
            adaptValue(sc, srcReg, srcType, stagingOffset,
                       site.implParams[i], convBase);
            stagingOffset += typeWidth(site.implParams[i]);
        }
        std::string ownerDesc = descriptorOf(site.implOwner);
        bool haveResult = false;
        if (!site.accessorName.empty()) {
            sc.invokeRange(0x77, implWords, 0,
                           descriptorOf(host.binaryName),
                           site.accessorName,
                           accessorDescriptor(site));
            if (site.implReturn != "V" && sam.ret != "V") {
                sc.moveResult(result, site.implReturn);
                haveResult = true;
            }
        } else if (ctor) {
            sc.checkReg8(0, "new-instance");
            sc.emit(uint16_t(0x22));  // new-instance v0
            sc.fixup(dex::DexRefFixup::Kind::Type, "", "", ownerDesc);
            sc.invokeRange(0x76, implWords + 1, 0, ownerDesc,
                           "<init>", site.implDescriptor);
            if (sam.ret != "V") {
                sc.moveReg(result, 0, Kind::Ref);
                haveResult = true;
            }
        } else if (field) {
            bool isStatic = site.implKind == 2 || site.implKind == 4;
            bool isSetter = site.implKind == 3 || site.implKind == 4;
            if (isSetter) {
                int valueReg = isStatic ? 0 : 1;
                sc.fieldAccess(false, isStatic, valueReg, 0, ownerDesc,
                               site.implName, site.implDescriptor,
                               scratch0, scratch1);
            } else {
                sc.fieldAccess(true, isStatic, result, 0, ownerDesc,
                               site.implName, site.implDescriptor,
                               scratch0, scratch1);
                haveResult = sam.ret != "V";
            }
        } else {
            sc.invokeRange(site.directInvokeOp, implWords, 0, ownerDesc,
                           site.implName, site.implDescriptor);
            if (site.implReturn != "V" && sam.ret != "V") {
                sc.moveResult(result, site.implReturn);
                haveResult = true;
            }
        }
        if (sam.ret == "V") {
            sc.returnValue(0, "V");
        } else if (!haveResult) {
            // Impl returns void but the SAM returns a value:
            // LambdaMetafactory supplies the default value.
            sc.constInt(result, 0);
            sc.returnValue(result, sam.ret);
        } else {
            adaptValue(sc, result, site.implReturn, result, sam.ret,
                       convBase);
            sc.returnValue(result, sam.ret);
        }
        method.code = std::move(sc.code);
        method.fixups = std::move(sc.fixups);
        out.methods.push_back(std::move(method));
    }
    return out;
}

// --- method / class conversion ---------------------------------------------------

dex::DexMethod convertMethod(const ClassFile& cls, const ClassMethod& method,
                             const ClassPlan& plan) {
    dex::DexMethod out;
    out.name = method.name;
    out.descriptor = method.descriptor;
    out.accessFlags = methodFlags(method.accessFlags, method.name);
    if (plan.widenMethods.count({method.name, method.descriptor})) {
        // Private impl of a desugared lambda: widen so the synthetic
        // class (same package) can reach it. Instance methods also
        // become final, preserving the non-virtual dispatch the
        // invokespecial impl handle had; a private interface method
        // widens to public (interface methods have no package form).
        out.accessFlags &= ~0x0002u;
        out.accessFlags |= 0x1000;
        if (cls.accessFlags & 0x0200)
            out.accessFlags |= 0x0001;
        else if (!(method.accessFlags & 0x0008) &&
                 method.name != "<init>")
            out.accessFlags |= 0x0010;
    }
    out.annotations = method.annotations;
    addSignatureAnnotation(out.annotations, method.signature);
    if (!method.exceptions.empty()) {
        dex::DexValue v;
        v.kind = dex::DexValue::Kind::Array;
        v.array.reserve(method.exceptions.size());
        for (const std::string& ex : method.exceptions)
            v.array.push_back(dex::DexValue::type(descriptorOf(ex)));
        out.annotations.push_back(
            systemAnnotation("Ldalvik/annotation/Throws;", {{"value", v}}));
    }
    out.parameterAnnotations = method.parameterAnnotations;
    MethodCtx ctx{cls, method, &plan};
    ParamKinds params = paramKinds(method.descriptor, ctx);
    if (out.parameterAnnotations.size() < params.size())
        out.parameterAnnotations.resize(params.size());
    out.annotationDefault = method.annotationDefault;

    if (!method.code) {
        if (method.accessFlags & (0x0400 | 0x0100))  // abstract/native
            return out;
        fail(cls.binaryName + "." + method.name + method.descriptor +
             ": method has no Code attribute and is neither abstract "
             "nor native (outside D8 subset)");
    }
    const MethodCode& code = *method.code;
    static thread_local std::vector<Instr> instrs;
    decode(ctx, code.bytes, instrs);
    StackSim sim = simulate(ctx, instrs, code);

    Layout layout;
    layout.stackWords = sim.maxDepth;
    bool isStatic = method.accessFlags & 0x0008;
    layout.paramSlots = (isStatic ? 0 : 1);
    for (size_t i = 0; i < params.size(); ++i)
        layout.paramSlots += kindWidth(params[i]);
    layout.nonParamLocals =
        std::max(0, int(code.maxLocals) - layout.paramSlots);
    for (const Instr& in : instrs) {
        if (in.op >= 0xb6 && in.op <= 0xb9) {
            auto ref = ctx.ref(uint16_t(in.operand), in.pc);
            int words = (in.op == 0xb8 ? 0 : 1) +
                        paramWords(ref.descriptor, ctx);
            layout.stagingWords = std::max(layout.stagingWords, words);
        }
        if (in.op == 0xc5)
            layout.extraWords = std::max(layout.extraWords, 3 * in.operand2);
        if (in.op == 0xba && ctx.plan) {
            const IndySite& site = ctx.plan->sites[ctx.plan->siteByCp.at(
                uint16_t(in.operand))];
            if (site.kind == IndySite::Kind::Lambda) {
                int words = 1;
                for (const std::string& capture : site.captures)
                    words += typeWidth(capture);
                layout.stagingWords =
                    std::max(layout.stagingWords, words);
            } else {
                // builder + widest append argument; builder and a
                // constant temp live in the extra area.
                layout.stagingWords = std::max(layout.stagingWords, 3);
                layout.extraWords = std::max(layout.extraWords, 2);
            }
        }
    }
    // Synchronized non-native method: the lock lives in its own
    // extra-area slot past every string-concat / multianewarray
    // temporary, for the whole body. One stack slot is reserved
    // for the catch-all handler's move-exception.
    bool syncMethod = (method.accessFlags & 0x0020) &&
                      !(method.accessFlags & 0x0100);
    int lockReg = -1;
    uint32_t syncBodyStart = 0, syncHandlerAddr = 0;
    if (syncMethod) {
        if (method.accessFlags & 0x0400)
            ctx.failAt(0, "abstract synchronized method is outside "
                          "the D8 subset");
        if (method.name == "<init>" || method.name == "<clinit>")
            ctx.failAt(0, "synchronized constructor/class "
                          "initializer is outside the D8 subset");
        layout.stackWords = std::max(layout.stackWords, 1);
        layout.extraWords += 1;
        lockReg = layout.extraBase() + layout.extraWords - 1;
    }
    if (layout.total() > 65535)
        ctx.failAt(0, "register count exceeds DEX limit");
    out.registersSize = uint16_t(layout.total());
    out.insSize = uint16_t(layout.paramSlots);
    out.outsSize = uint16_t(layout.stagingWords);

    // Fixpoint emission. The first iteration only counts code
    // units (branch widths start at the minimum); fixup strings
    // and switch payload keys materialise from the confirming
    // iteration on. Falls-through is a pure opcode property
    // (goto/switch/return/athrow do not fall through) -- the old
    // shape re-ran the whole stack simulation per instruction
    // just to read that flag.
    auto fallsThroughOp = [](uint8_t op) {
        return !(op == 0xa7 || op == 0xc8 || op == 0xaa || op == 0xab ||
                 (op >= 0xac && op <= 0xb1) || op == 0xbf);
    };
    const size_t codeSize = code.bytes.size();
    bool hasSwitch = false;
    for (const Instr& in : instrs)
        if (in.op == 0xaa || in.op == 0xab) hasSwitch = true;
    // prev/addr (+ prevPayload/payload) segments, one allocation.
    std::vector<uint32_t> addrBuf(codeSize * (hasSwitch ? 4 : 2),
                                  kNoAddr);
    uint32_t* prevAddr = addrBuf.data();
    uint32_t* prevPayloadAddr =
        hasSwitch ? addrBuf.data() + 2 * codeSize : nullptr;
    Emitter em{ctx, layout, sim, prevAddr, prevPayloadAddr, codeSize};
    em.addr = addrBuf.data() + codeSize;
    em.payloadAddr =
        hasSwitch ? addrBuf.data() + 3 * codeSize : nullptr;
    em.code.reserve(code.bytes.size());
    em.fixups.reserve(instrs.size() / 4 + 4);
    for (int iteration = 0; iteration < 32; ++iteration) {
        em.materialise = iteration > 0;
        em.code.clear();
        em.fixups.clear();
        std::fill(em.addr, em.addr + codeSize, kNoAddr);
        if (em.payloadAddr)
            std::fill(em.payloadAddr, em.payloadAddr + codeSize,
                      kNoAddr);
        em.payloads.clear();
        if (syncMethod) {
            // Lock prologue: `this` for an instance method, the
            // declaring Class object for a static one. Branch
            // targets keep landing on body instructions (addr[]
            // is filled below), never back on the prologue.
            em.checkReg8(lockReg, 0, "synchronized lock");
            if (isStatic) {
                em.emit(uint16_t(0x1c | (lockReg << 8)));
                em.fixup(dex::DexRefFixup::Kind::Type, "", "",
                         descriptorOf(cls.binaryName));
            } else {
                em.moveReg(lockReg, layout.insBase(), Kind::Ref);
            }
            em.emit(uint16_t(0x1d | (lockReg << 8)));  // monitor-enter
            syncBodyStart = em.here();
        }
        for (const Instr& in : instrs) {
            em.addr[in.pc] = em.here();
            if (!sim.reachable(in.pc)) {
                em.emit(0x0000);  // unreachable: nop
                continue;
            }
            if (in.pc == 0 && em.isHandler(0)) {
                // Entry must skip the handler's move-exception.
                em.emit(0x29);  // goto/16 +3
                em.emit(3);
            }
            if (em.isHandler(in.pc)) {
                int reg = layout.stackReg(0);
                em.checkReg8(reg, in.pc, "move-exception");
                em.emit(uint16_t(0x0d | (reg << 8)));
            }
            if (syncMethod && in.op >= 0xac && in.op <= 0xb1)
                em.emit(uint16_t(0x1e | (lockReg << 8)));
            emitInstr(em, in,
                      sim.arena.data() + sim.pc[in.pc].beforeOffset,
                      sim.pc[in.pc].beforeSize);
            // Fallthrough into a handler pc that is also a normal
            // entry must skip its move-exception.
            uint32_t nextPc = in.pc + in.length;
            if (fallsThroughOp(in.op) && em.isHandler(nextPc) &&
                em.alsoNormal(nextPc)) {
                em.emit(0x29);  // goto/16 over move-exception
                em.emit(2);
            }
        }
        em.instrEnd = em.here();
        if (syncMethod) {
            // Abrupt exit: release the lock and rethrow. The
            // catch-all try appended below covers the whole body
            // (inner handler code included, so a rethrow out of
            // an inner finally still releases the lock); it is
            // appended after the method's own tries so inner
            // handlers run first.
            syncHandlerAddr = em.here();
            int excReg = layout.stackReg(0);
            em.checkReg8(excReg, 0, "synchronized handler");
            em.emit(uint16_t(0x0d | (excReg << 8)));  // move-exception
            em.emit(uint16_t(0x1e | (lockReg << 8)));  // monitor-exit
            em.emit(uint16_t(0x27 | (excReg << 8)));  // throw
        }
        // Switch payloads at the end, 4-byte aligned.
        for (const Payload& payload : em.payloads) {
            if (em.here() % 2) em.emit(0x0000);
            em.payloadAddr[payload.switchPc] = em.here();
            em.emit(payload.packed ? 0x0100 : 0x0200);
            em.emit(uint16_t(payload.caseCount));
            if (!em.materialise) {
                // Same unit count, contents not yet needed.
                uint32_t units = payload.packed
                                     ? 1 + payload.caseCount
                                     : 2 * payload.caseCount;
                for (uint32_t i = 0; i < units; ++i) em.emit32(0);
                continue;
            }
            if (payload.packed) {
                em.emit32(uint32_t(payload.firstKey));
            } else {
                for (int32_t key : payload.keys) em.emit32(uint32_t(key));
            }
            for (uint32_t targetPc : payload.targetPcs) {
                uint32_t target = em.prevAddrOf(targetPc);
                if (em.isHandler(targetPc) && em.alsoNormal(targetPc))
                    target += targetPc == 0 ? 3 : 1;
                em.emit32(uint32_t(int32_t(target) -
                                   int32_t(payload.switchAddr)));
            }
        }
        if (iteration > 0 &&
            std::memcmp(em.addr, prevAddr, codeSize * sizeof(uint32_t)) ==
                0 &&
            (!hasSwitch ||
             std::memcmp(em.payloadAddr, prevPayloadAddr,
                         codeSize * sizeof(uint32_t)) == 0))
            break;
        std::swap(prevAddr, em.addr);
        em.prevAddr = prevAddr;
        if (hasSwitch) {
            std::swap(prevPayloadAddr, em.payloadAddr);
            em.prevPayloadAddr = prevPayloadAddr;
        }
        if (iteration == 31)
            ctx.failAt(0, "branch width fixpoint did not converge");
    }
    out.code = std::move(em.code);
    out.fixups = std::move(em.fixups);

    auto addrOf = [&](uint32_t pc) -> uint32_t {
        if (pc >= codeSize || em.addr[pc] == kNoAddr)
            ctx.failAt(pc, "pc has no emitted address");
        return em.addr[pc];
    };
    auto normalAddrOf = [&](uint32_t pc) -> uint32_t {
        uint32_t addr = addrOf(pc);
        if (em.isHandler(pc) && em.alsoNormal(pc))
            addr += pc == 0 ? 3 : 1;
        return addr;
    };
    auto handlerAddrOf = [&](uint32_t pc) -> uint32_t {
        uint32_t addr = addrOf(pc);
        if (pc == 0 && em.isHandler(0)) addr += 2;
        return addr;
    };

    // Exception table -> DexTry, grouped by range in table order.
    struct Group {
        uint32_t start, end;
        std::vector<std::pair<std::string, uint32_t>> handlers;
        std::optional<uint32_t> catchAll;
        bool catchAllSeen = false;
    };
    std::vector<Group> groups;
    groups.reserve(code.exceptions.size());
    out.tries.reserve(code.exceptions.size());
    for (const CodeException& ex : code.exceptions) {
        uint32_t start = addrOf(ex.startPc);
        uint32_t end = ex.endPc == code.bytes.size()
                           ? em.instrEnd
                           : addrOf(ex.endPc);
        if (end <= start) continue;  // empty after mapping (dead range)
        uint32_t handler = handlerAddrOf(ex.handlerPc);
        // A catch-all closes its group: later handlers for the same
        // range start a new group so table order is preserved.
        Group* group = nullptr;
        for (Group& g : groups)
            if (g.start == start && g.end == end && !g.catchAllSeen)
                group = &g;
        if (!group) {
            groups.push_back({start, end, {}, std::nullopt, false});
            group = &groups.back();
        }
        if (ex.catchType == 0) {
            group->catchAll = handler;
            group->catchAllSeen = true;
        } else {
            group->handlers.emplace_back(
                descriptorOf(ctx.className(ex.catchType, ex.handlerPc)),
                handler);
        }
    }
    for (Group& g : groups) {
        dex::DexTry t;
        t.startAddress = g.start;
        t.endAddress = g.end;
        t.handlers = std::move(g.handlers);
        t.catchAllAddress = g.catchAll;
        out.tries.push_back(std::move(t));
    }
    if (syncMethod) {
        dex::DexTry t;
        t.startAddress = syncBodyStart;
        t.endAddress = em.instrEnd;
        t.catchAllAddress = syncHandlerAddr;
        out.tries.push_back(std::move(t));
    }

    // Debug positions from the line number table: ascending
    // address, first line wins per address (the old std::map
    // emplace shape, without a node allocation per entry).
    out.debugPositions.reserve(code.lineNumbers.size());
    for (auto& [pc, line] : code.lineNumbers) {
        if (pc >= codeSize || em.addr[pc] == kNoAddr) continue;
        out.debugPositions.emplace_back(normalAddrOf(pc), line);
    }
    std::stable_sort(out.debugPositions.begin(),
                     out.debugPositions.end(),
                     [](const auto& a, const auto& b) {
                         return a.first < b.first;
                     });
    out.debugPositions.erase(
        std::unique(out.debugPositions.begin(),
                    out.debugPositions.end(),
                    [](const auto& a, const auto& b) {
                        return a.first == b.first;
                    }),
        out.debugPositions.end());
    return out;
}

struct ConvertedClass {
    std::vector<dex::DexClass> classes;  // host, then synthetics
    uint32_t indySites = 0;
};

ConvertedClass convertClass(const ClassFile& cls,
                            const ClassLookup& lookup) {
    if (cls.binaryName == "module-info")
        fail(cls.origin + ": module-info is outside the D8 subset");
    // invokedynamic plan: resolve every call site in the class
    // (dead code included, matching checkSubset) before converting
    // any method, so synthetic names, widenings and accessors are
    // known up front.
    ClassPlan plan;
    {
        int lambdaIndex = 0, accessorIndex = 0;
        std::map<std::string, size_t> siteByKey;
        static thread_local std::vector<Instr> instrs;
        for (const ClassMethod& method : cls.methods) {
            if (!method.code) continue;
            MethodCtx ctx{cls, method, &plan};
            decode(ctx, method.code->bytes, instrs);
            for (const Instr& in : instrs) {
                if (in.op != 0xba) continue;
                uint16_t cpIndex = uint16_t(in.operand);
                if (plan.siteByCp.count(cpIndex)) continue;
                std::string where = cls.binaryName + "." + method.name +
                                    method.descriptor + " pc " +
                                    std::to_string(in.pc);
                IndySite site =
                    resolveIndySite(cls, lookup, plan, cpIndex, where);
                plan.indyCpSites++;
                auto dup = siteByKey.find(site.key);
                if (dup != siteByKey.end()) {
                    plan.siteByCp[cpIndex] = dup->second;
                    continue;
                }
                if (site.kind == IndySite::Kind::Lambda)
                    site.syntheticName =
                        cls.binaryName + "$$ExternalSyntheticLambda" +
                        std::to_string(lambdaIndex++);
                if (site.accessorName == "\001accessor") {
                    do {
                        site.accessorName =
                            "access$lambda$" +
                            std::to_string(accessorIndex++);
                    } while ([&] {
                        for (const ClassMethod& m : cls.methods)
                            if (m.name == site.accessorName &&
                                m.descriptor ==
                                    accessorDescriptor(site))
                                return true;
                        return false;
                    }());
                }
                siteByKey[site.key] = plan.sites.size();
                plan.siteByCp[cpIndex] = plan.sites.size();
                plan.sites.push_back(std::move(site));
            }
        }
    }
    dex::DexClass out;
    out.binaryName = cls.binaryName;
    out.superName = cls.superName;
    out.interfaces = cls.interfaces;
    out.accessFlags = classFlags(cls.accessFlags);
    out.sourceFile = cls.sourceFile;
    out.annotations = cls.annotations;
    addSignatureAnnotation(out.annotations, cls.signature);
    // InnerClasses / enclosing system annotations.
    std::vector<std::string> members;
    for (const InnerClass& inner : cls.innerClasses) {
        if (inner.innerName == cls.binaryName) {
            dex::DexValue name = inner.simpleName.empty()
                                     ? dex::DexValue::null()
                                     : dex::DexValue::string(inner.simpleName);
            out.annotations.push_back(systemAnnotation(
                "Ldalvik/annotation/InnerClass;",
                {{"accessFlags",
                  dex::DexValue::integerValue(dex::DexValue::Kind::Int,
                                              inner.accessFlags)},
                 {"name", name}}));
        }
        if (inner.outerName == cls.binaryName &&
            inner.innerName != cls.binaryName)
            members.push_back(descriptorOf(inner.innerName));
    }
    if (!members.empty()) {
        dex::DexValue v;
        v.kind = dex::DexValue::Kind::Array;
        v.array.reserve(members.size());
        for (const std::string& m : members)
            v.array.push_back(dex::DexValue::type(m));
        out.annotations.push_back(systemAnnotation(
            "Ldalvik/annotation/MemberClasses;", {{"value", v}}));
    }
    if (!cls.enclosingClass.empty()) {
        if (cls.enclosingMethodName.empty()) {
            out.annotations.push_back(systemAnnotation(
                "Ldalvik/annotation/EnclosingClass;",
                {{"value", dex::DexValue::type(
                               descriptorOf(cls.enclosingClass))}}));
        } else {
            dex::DexValue v;
            v.kind = dex::DexValue::Kind::Method;
            v.owner = descriptorOf(cls.enclosingClass);
            v.name = cls.enclosingMethodName;
            v.descriptor = cls.enclosingMethodDescriptor;
            out.annotations.push_back(systemAnnotation(
                "Ldalvik/annotation/EnclosingMethod;", {{"value", v}}));
        }
    }
    out.fields.reserve(cls.fields.size());
    out.methods.reserve(cls.methods.size());
    for (const ClassField& field : cls.fields) {
        dex::DexField f;
        f.name = field.name;
        f.type = field.descriptor;
        f.accessFlags = fieldFlags(field.accessFlags);
        if (plan.widenFields.count({field.name, field.descriptor})) {
            f.accessFlags &= ~0x0002u;
            f.accessFlags |= 0x1000;
        }
        // ConstantValue is only meaningful on static fields (JVMS);
        // a non-static one is ignored by the JVM and dropped here.
        if (field.accessFlags & 0x0008) f.constantValue = field.constantValue;
        f.annotations = field.annotations;
        addSignatureAnnotation(f.annotations, field.signature);
        out.fields.push_back(std::move(f));
    }
    for (const ClassMethod& method : cls.methods)
        out.methods.push_back(convertMethod(cls, method, plan));
    for (const IndySite& site : plan.sites)
        if (!site.accessorName.empty())
            out.methods.push_back(makeAccessor(cls, site));
    ConvertedClass result;
    result.indySites = plan.indyCpSites;
    result.classes.push_back(std::move(out));
    for (const IndySite& site : plan.sites)
        if (site.kind == IndySite::Kind::Lambda)
            result.classes.push_back(makeLambdaClass(cls, site));
    return result;
}

// Excluded binary names as sorted views (into the options list,
// which outlives the conversion). Binary search over ~hundreds of
// names beats a node-allocating hash set built per conversion.
std::vector<std::string_view> effectiveExclusions(
        const D8Options& options) {
    std::vector<std::string_view> excluded;
    excluded.reserve(options.excludedClasses.size());
    for (const std::string& name : options.excludedClasses)
        excluded.push_back(name);
    std::sort(excluded.begin(), excluded.end());
    excluded.erase(std::unique(excluded.begin(), excluded.end()),
                   excluded.end());
    return excluded;
}

// Flat open-addressing map for the duplicate scan: one table
// allocation instead of a hash node per input class (~7k on
// the template cold build, serial). Keys/values are views into
// the input classes, stable for the call.
struct SeenTable {
    struct Entry {
        std::string_view key;
        std::string_view sha;
        bool packaged = false;
        bool occupied = false;
    };
    std::vector<Entry> table;
    explicit SeenTable(size_t expected) {
        size_t cap = 16;
        while (cap < expected * 2) cap *= 2;
        table.assign(cap, {});
    }
    Entry* find(std::string_view key) {
        size_t mask = table.size() - 1;
        size_t i = std::hash<std::string_view>{}(key) & mask;
        while (table[i].occupied) {
            if (table[i].key == key) return &table[i];
            i = (i + 1) & mask;
        }
        return nullptr;
    }
    void insert(std::string_view key, std::string_view sha,
                bool packaged) {
        size_t mask = table.size() - 1;
        size_t i = std::hash<std::string_view>{}(key) & mask;
        while (table[i].occupied) i = (i + 1) & mask;
        table[i] = {key, sha, packaged, true};
    }
};

// Convert an explicit (class, packaged) input list. The scan
// that decides convert / exclude / skip (duplicate detection,
// stats, excluded names in input order) is serial and cheap;
// the conversion itself -- the cold d8-convert stage, ~1.8k
// packaged dependency classes -- runs in parallel into index
// slots and assembles in input order, byte-identical for any
// job count. Error precedence matches the serial converter: a
// conversion error on an earlier class beats a duplicate-class
// scan error on a later one (the scan stops at its first
// error, conversions before it still run and report first).
D8Result convertInputs(
        const std::vector<std::pair<const ClassFile*, bool>>& inputs,
        const D8Options& options) {
    std::vector<std::string_view> excluded =
        effectiveExclusions(options);
    D8Result result{};
    SeenTable seen(inputs.size());
    std::vector<const ClassFile*> toConvert;
    toConvert.reserve(inputs.size());
    std::exception_ptr scanError;
    for (const auto& [clsPtr, packaged] : inputs) {
        const ClassFile& cls = *clsPtr;
        try {
            result.stats.inputClasses++;
            result.stats.inputMethods += uint32_t(cls.methods.size());
            SeenTable::Entry* prior = seen.find(cls.binaryName);
            if (prior) {
                if (!prior->sha.empty() && !cls.sha256.empty() &&
                    prior->sha != std::string_view(cls.sha256))
                    fail("duplicate class " + cls.binaryName +
                         " with different bytes (second copy at " +
                         cls.origin + ")");
                if (prior->packaged || !packaged)
                    continue;  // already converted/excluded, or still compile-only
                prior->packaged = true;  // compile-only copy upgraded
            } else {
                seen.insert(cls.binaryName, cls.sha256, packaged);
                if (!packaged) continue;  // compile-only: input only
            }
            if (std::binary_search(excluded.begin(), excluded.end(),
                                   std::string_view(cls.binaryName))) {
                result.stats.excludedClasses++;
                result.stats.excludedMethods +=
                    uint32_t(cls.methods.size());
                result.excludedClassNames.push_back(cls.binaryName);
                continue;
            }
            toConvert.push_back(&cls);
            result.stats.convertedClasses++;
            result.stats.convertedMethods += uint32_t(cls.methods.size());
        } catch (...) {
            scanError = std::current_exception();
            break;
        }
    }
    // Lookup over every input class (packaged or not) for lambda
    // impl access decisions; read-only during parallel conversion.
    ClassLookup lookup;
    lookup.reserve(inputs.size() * 2);
    for (const auto& [clsPtr, packaged] : inputs) {
        (void)packaged;
        lookup.emplace(clsPtr->binaryName, clsPtr);
    }
    std::vector<ConvertedClass> converted(toConvert.size());
    int jobs = options.jobs > 0 ? options.jobs : detail::archiveJobs();
    detail::parallelForItems(toConvert.size(), jobs, [&](size_t i) {
        converted[i] = convertClass(*toConvert[i], lookup);
    });
    if (scanError) std::rethrow_exception(scanError);
    // Flatten host + synthetics in input order; a synthetic name
    // colliding with any input or synthetic class is a named error,
    // never a silent shadow.
    std::set<std::string_view> defined;
    for (const auto& [clsPtr, packaged] : inputs) {
        (void)packaged;
        defined.insert(clsPtr->binaryName);
    }
    size_t totalClasses = 0;
    for (const ConvertedClass& c : converted)
        totalClasses += c.classes.size();
    result.classes.reserve(totalClasses);
    std::set<std::string> syntheticNames;
    for (ConvertedClass& c : converted) {
        result.stats.invokedynamicSites += c.indySites;
        for (size_t i = 0; i < c.classes.size(); ++i) {
            if (i > 0) {
                const std::string& name = c.classes[i].binaryName;
                if (defined.count(name) ||
                    !syntheticNames.insert(name).second)
                    fail("synthetic lambda class " + name +
                         " collides with an existing class");
                result.stats.syntheticClasses++;
            }
            result.classes.push_back(std::move(c.classes[i]));
        }
    }
    return result;
}


}  // namespace

D8Result convertClassesToDex(const std::vector<ClassFile>& classes,
                             const D8Options& options) {
    std::vector<std::pair<const ClassFile*, bool>> inputs;
    inputs.reserve(classes.size());
    for (const ClassFile& cls : classes)
        inputs.emplace_back(&cls, cls.packaged);
    return convertInputs(inputs, options);
}

D8Result convertArchivesToDex(const std::vector<Archive>& archives,
                              const D8Options& options) {
    std::vector<std::pair<const ClassFile*, bool>> inputs;
    size_t total = 0;
    for (const Archive& archive : archives) total += archive.classes.size();
    inputs.reserve(total);
    for (const Archive& archive : archives)
        for (const ClassFile& cls : archive.classes)
            inputs.emplace_back(&cls, archive.packaged && cls.packaged);
    D8Result result = convertInputs(inputs, options);
    result.stats.inputArchives = uint32_t(archives.size());
    return result;
}

}  // namespace aster::binding
