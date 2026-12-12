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

#include <map>
#include <string>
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
};

// A generated peer (or proxy target) class as seen by resolution.
struct TjClassModel {
    std::string binaryName;
    std::string superBinary;  // "" = java/lang/Object
    std::vector<std::string> interfaces;
    std::vector<TjPeerMember> members;
    bool isInterface = false;
};

struct TjLeafContext {
    const binding::BindingTable* table = nullptr;
    // Generated peer classes by binary name (resolution targets that
    // are not in the binding table).
    std::map<std::string, TjClassModel> peers;
    // .t class name -> Java binary name (peer or @指代类 target).
    std::map<std::string, std::string> tClassBinary;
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
    std::map<std::string, std::string> tFields;
    std::map<std::string, bool> tFieldStatic;
};

struct TjResult {
    bool ok = false;
    DexMethod method;       // valid when ok (name/descriptor set by caller
                            // for holder form; here the leaf signature)
    std::string category;   // failure category when !ok
    std::string detail;     // human-readable reason (names the form)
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
    std::string& err);

}  // namespace aster::dex
