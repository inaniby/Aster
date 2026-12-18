// P7b single-line `code` leaf degradation: TJ AST (t_code_a scheme A)
// -> DEX method body on the generated peer class (or, for @指代类
// proxy owners, a static holder method whose first parameter is the
// Java receiver). This is the first slice of the TJ -> Dalvik
// compiler P7-DESIGN.md calls for: single-line leaves are mostly
// forwarding shapes (`code return X.foo(#参数);`), so the accepted
// surface is expression/statement forms that occur there -- calls
// (static/virtual/interface/super/direct, chained), field access,
// new, casts, arithmetic/comparison/logic, ternary, assignment,
// array index/length, literals, #this/#参数/#字段/#cls references.
// Anything outside (anonymous classes, lambdas, try/switch,
// #mem/#expr hash forms, unresolved names/members, ambiguous
// overloads) fails with a named category, never a silent placeholder:
// the caller counts categories and the leaf stays a placeholder
// external until a later segment (P7c @code blocks, P7d members).
//
// Name resolution follows Java order (fully-qualified > single-type
// import > java.lang > wildcard import), the same rules the P7a
// coverage probe (tools/p7-probe.py) measured: zero wildcard
// conflicts over the 3,005 leaves. Member resolution walks the
// superclass/interface chain in the binding table (android.jar +
// dependencies) and in the peer-class models the caller supplies
// (generated peers are not in the table). Overloads resolve by
// arity + conversion cost (exact < widening < boxing < reference
// widening); a tie between distinct descriptors is an ambiguity
// failure, not a guess.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "backend-dex/dex_model.h"
#include "binding/binding.h"
#include "parser/t_frontend/t_ast.h"

namespace aster::dex {

// One member of a generated peer class, for resolution: .t methods
// (forwarded native or degraded leaf bodies), property accessors,
// @code member fields/methods (signatures; bodies are P7d), and the
// nativeGet/nativeSet field accessors.
struct TjPeerMember {
    std::string name;
    std::string descriptor;  // field type or method descriptor
    uint32_t accessFlags = 0x0001;  // public
    bool isStatic = false;
    bool isField = false;
    // Generic element descriptor for a container field
    // (ArrayList<ItemInfo> -> L.../ItemInfo;), "" when unknown.
    // Erasure makes List.get return Object; the element type is
    // what javac's checkcast restores, so member access on the
    // result resolves against it.
    std::string genericElem;
};

// A generated peer (or proxy target) class as seen by resolution.
struct TjClassModel {
    std::string binaryName;
    std::string superBinary;  // "" = java/lang/Object
    std::vector<std::string> interfaces;
    std::vector<TjPeerMember> members;
    bool isInterface = false;
    bool isEnum = false;
};

// Merged class view (binding table + peer model) for resolution.
// Cached across bodies through TjLeafContext::sharedViewCache:
// rebuilding ancestor views per leaf was a large share of the
// degrade stage. A view depends only on the table entry and the
// peer model of the same binary, so the cache is exact as long as
// table + base peer models are fixed for its lifetime (one
// degrade / extra-java compilation); per-body generated models
// (overlay) bypass it.
struct TjMemberInfo {
    std::string owner;
    std::string name;
    std::string descriptor;
    uint32_t access = 0x0001;
    bool isStatic = false;
    bool isField = false;
    bool isVarargs = false;
    std::string genericElem;
    // Method Signature attribute (generic inference for lambda
    // parameter / container element types); "" when absent.
    std::string signature;
};
struct TjClassView {
    bool found = false;
    std::string superBinary;
    std::vector<std::string> interfaces;
    bool isInterface = false;
    bool isEnum = false;
    uint32_t access = 0;
    std::vector<TjMemberInfo> members;
    // Member indices by name, declaration order preserved:
    // lookupMembers scanned every member of every ancestor
    // (10.9M member visits on a cold template build).
    std::unordered_map<std::string, std::vector<uint32_t>>
        membersByName;
};

// Thread-safe shared view/hierarchy cache (cold-build line,
// 2026-12-16): degrade fragments and extra-java bodies lower in
// parallel against one cache instead of per-thread copies that
// each rebuild the same android.jar views. Entries are
// immutable shared_ptrs, so a caller holding one is safe
// against concurrent inserts and overlay invalidation. A view
// or hierarchy is only stored here when no per-body overlay
// model contributed to it, so the stored value is exactly what
// any body sharing the cache would compute from the fixed
// table + base peer models.
struct TjSharedViewCache {
    std::shared_mutex mutex;
    std::unordered_map<std::string,
                       std::shared_ptr<const TjClassView>>
        views;
    std::unordered_map<
        std::string,
        std::shared_ptr<const std::vector<std::string>>>
        hierarchies;
};

struct TjLeafContext {
    const binding::BindingTable* table = nullptr;
    // Generated peer classes by binary name (resolution targets that
    // are not in the binding table). Shared, never copied per leaf:
    // copying the whole peer-model map into every leaf context was
    // most of the 38 s degrade stage of a template build. Models
    // generated while lowering one body ride in peersOverlay (small,
    // per-body), which shadows peers entry by entry.
    std::shared_ptr<const std::map<std::string, TjClassModel>> peers;
    std::shared_ptr<const std::map<std::string, TjClassModel>>
        peersOverlay;
    std::shared_ptr<TjSharedViewCache> sharedViewCache;
    // .t class name -> Java binary name (peer or @指代类 target).
    // Shared for the same reason.
    std::shared_ptr<const std::map<std::string, std::string>>
        tClassBinary;
    // Copy-on-write merge into the shared tClassBinary map.
    void mergeTClassBinary(
            const std::map<std::string, std::string>& extra) {
        if (extra.empty()) return;
        auto merged = std::make_shared<
            std::map<std::string, std::string>>(
            tClassBinary ? *tClassBinary
                         : std::map<std::string, std::string>{});
        for (const auto& kv : extra) (*merged)[kv.first] = kv.second;
        tClassBinary = merged;
    }
    // Owner .t class of the leaf.
    std::string ownerTName;
    std::string ownerBinary;  // peer binary, or proxy target binary
    bool ownerIsProxy = false;
    // Receiver descriptor override (primitive @指代类 owners such as
    // 整数 -> int: #this is the primitive value, not a reference).
    std::string receiverDesc;
    std::vector<std::string> imports;  // @导入Java of owner (+ method)
    // Leaf signature (the .t method/property it is the whole body of).
    std::string methodName;
    bool isStatic = false;
    std::vector<std::pair<std::string, std::string>> params;  // name, desc
    std::string returnDesc = "V";
    // .t fields visible on the owner chain: name -> descriptor.
    // #字段 reads go through the peer nativeGet accessor when the
    // peer model carries one; a same-named Java (@code) field wins.
    // Shared immutable maps (cold-degrade2): every leaf of an owner
    // and every sub-context copy used to deep-copy these maps (and
    // holderByTarget below) -- thousands of map-node allocations per
    // cold build for data that is only ever read. Null = empty.
    // nestedTypes is the one map sub-contexts extend, so it goes
    // through nestedTypesMut() copy-on-write.
    std::shared_ptr<const std::map<std::string, std::string>>
        tFields;
    std::shared_ptr<const std::map<std::string, bool>>
        tFieldStatic;
    // P7d class-level member injection + inner classes.
    // Nested type simple names visible in this owner (Outer.Inner
    // declared in @code): simple name -> generated binary name.
    std::shared_ptr<const std::map<std::string, std::string>>
        nestedTypes;
    const std::map<std::string, std::string>&
    tFieldsOrEmpty() const {
        static const std::map<std::string, std::string> empty;
        return tFields ? *tFields : empty;
    }
    const std::map<std::string, std::string>&
    nestedTypesOrEmpty() const {
        static const std::map<std::string, std::string> empty;
        return nestedTypes ? *nestedTypes : empty;
    }
    std::map<std::string, std::string>& nestedTypesMut() {
        if (!nestedTypes || nestedTypes.use_count() > 1)
            nestedTypes =
                std::make_shared<std::map<std::string, std::string>>(
                    nestedTypes
                        ? *nestedTypes
                        : std::map<std::string, std::string>{});
        return const_cast<std::map<std::string, std::string>&>(
            *nestedTypes);
    }
    // Captured enclosing locals (anonymous class / lambda / inner
    // class method): name -> descriptor; reads/writes go through
    // the synthetic val$<name> field on `this`.
    std::map<std::string, std::string> captures;
    // Enclosing instance (inner/anonymous class in instance
    // context): binary name of the outer class; the instance rides
    // in the synthetic this$0 field. Unqualified member access and
    // #this/#字段 resolve against it when the inner class itself
    // does not declare the name. "" = no enclosing instance.
    std::string outerBinary;
    // Enclosing instance chain, immediate outer first (for
    // member access through several nesting levels via this$0
    // fields). Empty = just outerBinary when set.
    std::vector<std::string> outerChain;
    // .t fields of the outer class (for #字段 in inner bodies).
    std::shared_ptr<const std::map<std::string, std::string>>
        outerTFields;
    std::shared_ptr<const std::map<std::string, bool>>
        outerTFieldStatic;
    const std::map<std::string, std::string>&
    outerTFieldsOrEmpty() const {
        static const std::map<std::string, std::string> empty;
        return outerTFields ? *outerTFields : empty;
    }
    // Deterministic naming seed for generated anonymous/lambda
    // classes: binary = anonSeed + "$" + counter. The caller sets
    // a seed unique per leaf/member so generated classes from
    // different leaves never collide; empty = ownerBinary.
    std::string anonSeed;
    // Constructor / class-initializer mode (member injection):
    // methodName is "<init>"/"<clinit>", returnDesc "V". In
    // constructor mode an explicit super(...)/this(...) first
    // statement is the delegation call; otherwise an implicit
    // super() is emitted. initStmts (field/instance initializers
    // in textual order) run after the super call, skipped on
    // this(...) delegation, exactly like javac.
    bool isConstructor = false;
    bool isClinit = false;
    std::vector<TJStmtPtr> initStmts;
    // Synthetic constructor prefix parameter names (outer
    // instance, captures, enum name/ordinal) prepended to a
    // this(...) delegation call, matching the generated
    // constructor descriptor's prefix.
    std::vector<std::string> ctorPrefixParams;
    // Access flags override for the emitted method (member
    // modifiers); 0 = default public (+static).
    uint32_t accessOverride = 0;
    // Lambda body: `this` is the enclosing instance (Java lambda
    // semantics), reached through this$0 like outer access.
    bool lambdaThisOuter = false;
    // Static member fallback class: unqualified static field /
    // method access resolves here when the owner does not declare
    // it (proxy holder leaves reaching @code static members on
    // the holder; static nested class reaching outer statics;
    // holder member bodies reaching the Java target's statics).
    std::string staticFallbackBinary;
    // Proxy target binary -> holder binary: static members of a
    // @指代类 proxy live on its holder peer, so member lookup on
    // the Java target also searches the holder (holder members
    // shadow same-signature Java statics, as .t definitions do).
    std::shared_ptr<const std::map<std::string, std::string>>
        holderByTarget;
    const std::map<std::string, std::string>&
    holderByTargetOrEmpty() const {
        static const std::map<std::string, std::string> empty;
        return holderByTarget ? *holderByTarget : empty;
    }
    // Nest host binary for private-access control: the top-level
    // peer/holder class whose @code nest (nested/anonymous/
    // lambda/local classes generated from its fragments) this
    // body belongs to. DEX/ART has no nestmates (NestHost/
    // NestMembers are class-file attributes with no DEX
    // equivalent; ART rejects a direct iget of another class's
    // private field with IllegalAccessError even between
    // nestmates, P7d device round 2), so a private member of a
    // nestmate class is reached through a synthetic access$
    // accessor on the declaring class, the javac<=10 / D8
    // nest-desugaring shape. Empty = derive from ownerBinary.
    std::string nestRoot;
    // P7e #sys<line|source|main_pkg|time> expansion site: the
    // source file/line of the leaf being lowered and the app
    // package. Caller-context embedded methods are inlined at
    // their call sites by t_lowering (line/source of the call);
    // a #sys reference reaching a leaf body directly (e.g.
    // #sys<time> in 取构建时间) expands to this site.
    std::string sysSourceFile;
    unsigned sysLine = 0;
    std::string sysPackage;
    // P7g Java static imports (whole-file Java frontend):
    // (binary name, member name) pairs; member "*" imports every
    // static member of the class. Unqualified static field/method
    // access falls back to these after owner/outer/static-fallback
    // resolution, matching JLS 6.5.2 shadowing (a member of the
    // enclosing class wins over a static import).
    std::vector<std::pair<std::string, std::string>> staticImports;
    // Generic element descriptors of parameters by name
    // (List<ItemInfo> items), for the same erasure restoration.
    std::map<std::string, std::string> paramGenericElems;
};

// One synthetic nest accessor to inject into its owner class
// definition after all classes are assembled (the owner may be
// a peer/holder/nested/anonymous class built by a different
// pass than the accessing body). `method` is complete: public
// static synthetic access$<hash> for field/method/constructor-
// factory access, or a public synthetic <init> with trailing
// dummy parameter(s) for a private super-constructor call.
struct TjAccessor {
    std::string owner;  // binary name of the declaring class
    DexMethod method;
    std::string kind;  // field-get/field-put/method/ctor-factory/
                       // synthetic-ctor
};

struct TjResult {
    bool ok = false;
    DexMethod method;       // valid when ok (name/descriptor set by caller
                            // for holder form; here the leaf signature)
    std::string category;   // failure category when !ok
    std::string detail;     // human-readable reason (names the form)
    // P7d: anonymous/lambda classes generated while lowering this
    // body (complete DexClass definitions, deterministic names).
    // The caller emits them alongside the owner peer and counts
    // them; a failed body generates none (never half-emitted).
    std::vector<DexClass> generatedClasses;
    int anonClasses = 0;    // anonymous classes in generatedClasses
    int lambdaClasses = 0;  // lambda/method-ref desugarings
    // Synthetic nest accessors this body (and its generated
    // classes) call, deduplicated by owner+name+descriptor;
    // the caller injects them into the owner class definitions.
    std::vector<TjAccessor> accessors;
    // Private nestmate access sites rewritten to accessor calls,
    // by kind (field-get/field-put/method/ctor-factory/
    // synthetic-ctor). Inventory for the program counts.
    std::map<std::string, int> nestAccess;
};

// Lower a single-line leaf statement list (CodeStmt javaStmts) into a
// DEX method body. The method descriptor is params -> returnDesc,
// with an implicit `this` unless isStatic or ownerIsProxy (proxy
// leaves get the receiver as an explicit first parameter, typed
// ownerBinary, so the holder method is static).
TjResult lowerSingleLineLeaf(const std::vector<TJStmtPtr>& stmts,
                             const TjLeafContext& ctx);
// Lower a SingleCode method body (`方法 名(...): T = code <expr>`):
// the expression is the return value (or a statement when void).
TjResult lowerSingleCodeExpr(const TJExprPtr& expr,
                             const TjLeafContext& ctx);
// P7d: lower a Java member body (@code method / constructor /
// <clinit> initializer sequence / anonymous or nested class
// method) exactly as written -- no sole-expression return
// transform. Constructor/clinit semantics ride in the context.
TjResult lowerJavaBody(const std::vector<TJStmtPtr>& stmts,
                       const TjLeafContext& ctx);

// P7d nested type generation: a class/interface/enum member
// declared in @code becomes a real DEX inner class at
// binaryName (Outer$Inner form). ctx is the enclosing class
// context (imports, peer models incl. this nested model,
// nestedTypes incl. siblings); outerInstance is true for a
// non-static inner class (synthetic this$0 + outer constructor
// parameter). Member bodies that fail to lower are reported
// per member in memberFailures (name -> category: detail) and
// declared native/abstract so the class still loads; the
// caller counts them, never silently drops them.
struct TjClassResult {
    bool ok = false;
    DexClass cls;
    std::vector<DexClass> generatedClasses;  // anon/lambda/nested
    int anonClasses = 0;
    int lambdaClasses = 0;
    std::string category;
    std::string detail;
    // Per-member accounting for the caller's inventory.
    int membersTotal = 0;
    int membersInjected = 0;
    // Per-kind accounting: field/method/constructor/static-init/
    // instance-init/nested.
    std::map<std::string, int> kindTotal;
    std::map<std::string, int> kindInjected;
    std::map<std::string, int> memberCategories;
    std::vector<std::string> memberFailures;
    // Synthetic nest accessors called from this class's member
    // bodies and generated classes (see TjResult::accessors),
    // plus the rewritten private-access site counts by kind.
    std::vector<TjAccessor> accessors;
    std::map<std::string, int> nestAccess;
};
TjClassResult lowerNestedClass(const TJMemberDecl& decl,
                               const TjLeafContext& ctx,
                               const std::string& binaryName,
                               bool outerInstance);
// P7d top-level peer member injection: lower a .t class's
// class-level @code members (fields with initializers, methods,
// constructors, static/instance initializer blocks, nested
// types) into DEX fields/methods for the peer class at
// binaryName. The returned cls is a shell carrying exactly the
// injected fields/methods (the caller merges them into the peer
// spec alongside lifecycle/forwarding members); generated
// inner/anonymous/lambda classes ride in generatedClasses.
// peerDefaultCtor keeps a public <init>()V running instance
// initializers for the native creation path even when declared
// constructors have arguments (registered deviation from Java,
// where such a class has no ()V constructor).
TjClassResult lowerClassMembers(
    const std::vector<TJMemberDecl>& members,
    const TjLeafContext& ctx, const std::string& binaryName,
    const std::string& superBinary,
    const std::vector<std::string>& interfaces,
    uint32_t accessFlags, bool peerDefaultCtor);

// Java simple/dotted name -> binary name, Java resolution order.
// Returns "" and sets err on unresolved/conflict; never guesses.
std::string resolveJavaBinary(const std::string& name,
                              const std::vector<std::string>& imports,
                              const binding::BindingTable& table,
                              std::string& err);
// TJ type reference -> Java descriptor. #cls<X>/#ncls<X> resolve X
// through tClassBinary; generic arguments erase. "" + err on failure.
std::string javaTypeDescriptor(
    const TJTypeRef& type, const std::vector<std::string>& imports,
    const binding::BindingTable& table,
    const std::map<std::string, std::string>& tClassBinary,
    std::string& err,
    const std::map<std::string, std::string>& nestedTypes = {});

}  // namespace aster::dex
