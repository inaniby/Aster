// IR / lowering module (P2).
//
// The bilingual lowering lives here (MASTER-PLAN §3 P2, DESIGN §9):
// the lowering layer that turns a parsed program (bilingual AST today,
// .t AST in P4) into the classic AST (Function/Global) the
// Sema -> Codegen -> compileProgram pipeline consumes.
// Lowering-only by design (S4-AT-3 / S4-AT-18, recommended (a)): no Typed IR.
//
// Segment 2: the shared registry globals (single definitions).
// Segment 3: the lowering function bodies (below the globals).
#include "ir/ir.h"

// P2: availability detection, same as src/aster.cpp (which defines the
// macro before including sema.h). sema.h's own detection uses unprefixed
// paths ("cn_lexer.hpp") that do not exist, so including sema.h alone
// would define the macro as 0 and compile this file's lowering out
// (verified: a TU including only sema.h sees macro=0).
#ifndef ASTER_CN_FRONTEND_AVAILABLE
#if __has_include("cn_parser.hpp") && __has_include("lexer/cn_lexer.hpp") && \
    __has_include("lexer/cn_lexer.cpp") && __has_include("parser/cn_parser.cpp") && \
    __has_include("parser/cn_formatter.hpp") && __has_include("parser/cn_formatter.cpp") && \
    __has_include("cn_diagnostics.hpp")
#define ASTER_CN_FRONTEND_AVAILABLE 1
#else
#define ASTER_CN_FRONTEND_AVAILABLE 0
#endif
#endif
#include "sema/sema.h"
#include "packaging/packaging.h"  // P2: sha256Hex / fileExists (cnEmbed*)

// Standard headers the moved lowering code uses (it came from
// src/aster.cpp, which included these at the top).
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <sys/stat.h>  // P2: struct stat / ::stat / S_ISDIR (cnEmbedFile)

namespace aster {

// Shared registry (P2 segment 2): moved verbatim from src/aster.cpp
// (their `static` dropped); the four package/import tables were lifted
// out of the D2a anonymous namespace into namespace aster scope.
std::map<std::string, int> g_cnClassIndex;
std::map<int, int> g_cnClassBase;
std::map<int, std::string> g_cnClassInterface;
std::set<std::string> g_cnInterfaceNames;
std::map<std::string, int> g_cnInterfaceIndex;
std::map<std::string, int> g_cnInterfaceVtableIndex;
std::map<std::pair<int, std::string>, std::string> g_cnInterfaceTableGlobals;
std::map<std::string, std::vector<std::string>> g_cnInterfaceMethodOrder;
std::map<int, std::map<std::string, CnClassMethodInfo>> g_cnClassMethods;
std::map<int, std::map<std::string, CnStaticClassFieldInfo>> g_cnClassStaticFields;
std::map<int, int> g_cnClassVtableIndex;
std::map<int, std::string> g_cnClassVtableGlobals;
std::map<std::string, std::string> g_cnInterfaceBase;
std::map<std::string, std::map<std::string, CnClassMethodInfo>> g_cnInterfaceMethods;
std::map<std::string, CnTopLevelMethodInfo> g_cnTopLevelMethods;
std::map<std::string, CnTopLevelGlobalInfo> g_cnTopLevelGlobals;
std::map<std::string, CnFunctionSignature> g_cnFunctionSignatures;
std::map<std::string, std::string> g_cnExternalMethodNames;
std::map<std::string, std::string> g_cnExternalGlobalNames;
std::map<int, CnClosureTypeInfo> g_cnClosureTypes;
std::map<std::string, int> g_cnClosureTypesBySignature;
std::set<std::string> g_cnReservedSourceNames;
uint64_t g_cnNextClosureType = 0;
std::set<std::string> g_cnPackageFilesLoaded;
std::map<std::string, std::vector<std::string>> g_cnPackageFilesByModule;
std::map<std::string, std::string> g_cnPackageCanonicalByName;
std::map<std::string, std::string> g_cnFileImporters;
CnSharedRegistry g_cnSharedRegistry;
CnRegistryCache g_cnRegistryCache;


#if ASTER_CN_FRONTEND_AVAILABLE

static bool cnIsParentConstructorCall(const aster_cn::Expression& expression) {
    return expression.kind == "Call" && !expression.children.empty() &&
        expression.children.front().kind == "SuperExpression";
}

// P0-4: recursion depth guard for the bilingual lowering walkers. The limit
// is g_maxLoweringDepth (default 2048, --max-lowering-depth), not the
// parser's 256, deliberately: it mirrors the mainline
// sema/codegen walks (RecursionGuard(..., 2048, ...) on expression type and
// codegen), because the parser builds left-deep trees iteratively from flat
// source — `1+1+1+...` with 1500 terms is a 1500-deep left spine that the
// parser accepts and mainline compiles. A 256 lowering cap would newly
// reject programs the pre-fix frontend and mainline both accept (verified:
// flat 1500-term chain compiles in mainline, flat 2500 fails in mainline
// codegen at 2048). The message starts with "expected " so reportError()'s
// decorateDiagnostic() classifies it A-011. The parser caps (cn_parser.cpp)
// bound every AST these walkers can see, so these guards are defense in
// depth; each guarded function has its own function-local counter.

static bool cnParentConstructorArgumentUsesThisOrSuper(
    const aster_cn::Expression& expression) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "expression", expression.line, expression.column);
    if (expression.kind == "ThisExpression" || expression.kind == "SuperExpression")
        return true;
    if (expression.closure &&
        std::find(expression.closure->captures.begin(), expression.closure->captures.end(), "this") !=
            expression.closure->captures.end())
        return true;
    for (const auto& child : expression.children)
        if (cnParentConstructorArgumentUsesThisOrSuper(child)) return true;
    return false;
}

static size_t cnCountParentConstructorCalls(const aster_cn::Expression& expression) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "expression", expression.line, expression.column);
    size_t count = cnIsParentConstructorCall(expression) ? 1 : 0;
    for (const auto& child : expression.children)
        count += cnCountParentConstructorCalls(child);
    return count;
}

static size_t cnCountParentConstructorCalls(const aster_cn::Statement& statement) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "statement", statement.line, statement.column);
    size_t count = statement.hasExpression
        ? cnCountParentConstructorCalls(statement.expression) : 0;
    for (const auto& expression : statement.expressions)
        count += cnCountParentConstructorCalls(expression);
    for (const auto& expression : statement.conditions)
        count += cnCountParentConstructorCalls(expression);
    for (const auto& values : statement.caseValues)
        for (const auto& expression : values)
            count += cnCountParentConstructorCalls(expression);
    for (const auto& nested : statement.body)
        count += cnCountParentConstructorCalls(nested);
    for (const auto& branch : statement.branches)
        for (const auto& nested : branch)
            count += cnCountParentConstructorCalls(nested);
    for (const auto& nested : statement.elseBody)
        count += cnCountParentConstructorCalls(nested);
    return count;
}

static bool cnExtractParentConstructorCall(const aster_cn::MethodDeclaration& method,
                                           CnClassMethodInfo& info) {
    size_t callCount = 0;
    for (const auto& statement : method.body)
        callCount += cnCountParentConstructorCalls(statement);
    if (callCount == 0) return false;
    const bool firstStatementIsCall = !method.body.empty() &&
        method.body.front().kind == "ExpressionStatement" &&
        method.body.front().hasExpression &&
        cnIsParentConstructorCall(method.body.front().expression);
    if (!info.isConstructor || !firstStatementIsCall || callCount != 1)
        throw Error(loc(method.line, method.column,
                        "a parent constructor call must be the first statement of a constructor"));
    const auto& call = method.body.front().expression;
    info.hasExplicitParentConstructorCall = true;
    info.parentConstructorArguments.assign(call.children.begin() + 1, call.children.end());
    return true;
}


// C-IMP-4 (§3.6 NameMangler): a source identifier S (UTF-8 bytes) becomes
// its ABI symbol. All-ASCII and not starting with `__aster_` => identity;
// otherwise `__aster_cn_` + lowercase hex of the whole name's UTF-8 bytes
// (no separators: the hex is injective, so the encoding is unambiguous and
// stable across objects). The emitted symbol is always ASCII, so the C-ABI
// boundary rule still holds; only the spelling changes. User identifiers
// starting with `__aster_` are rejected by the parser (D-3 (i) carves out
// `__aster_cn_`), so the mangler only ever sees source names here — never
// its own output — and must not be applied to compiler-generated symbols.
std::string cnMangleSymbolPart(const std::string& value);
std::string cnMangleAbiSymbol(const std::string& name) {
    bool allAscii = true;
    for (unsigned char byte : name)
        if (byte >= 0x80) { allAscii = false; break; }
    if (allAscii && name.rfind("__aster_", 0) != 0) return name;
    return "__aster_cn_" + cnMangleSymbolPart(name);
}

std::string cnFunctionSymbolName(const std::string& sourceName) {
    const auto found = g_cnExternalMethodNames.find(sourceName);
    if (found != g_cnExternalMethodNames.end()) return cnMangleAbiSymbol(found->second);
    return cnMangleAbiSymbol(sourceName);
}

std::string cnGlobalSymbolName(const std::string& sourceName) {
    const auto found = g_cnExternalGlobalNames.find(sourceName);
    if (found != g_cnExternalGlobalNames.end()) return cnMangleAbiSymbol(found->second);
    return cnMangleAbiSymbol(sourceName);
}

bool cnIsInterfaceType(Ty type) {
    return tyIsStruct(type) && g_cnInterfaceNames.count(structOf(type.sid).name) != 0;
}

// P2: the `namespace aster { }` wrapper around cnClassPointerCanUpcast
// was dropped here: the whole chunk already lives inside namespace aster
// in this file, and keeping the wrapper would define
// aster::aster::cnClassPointerCanUpcast (sema.h declares aster::...).
#if ASTER_CN_FRONTEND_AVAILABLE
bool cnClassPointerCanUpcast(Ty target, Ty source) {
    if (target.k != Ty::Ptr || source.k != Ty::Ptr || target.sid < 0 || source.sid < 0 ||
        target.isString || source.isString) return false;
    auto isClassPointer = [](Ty type) {
        if (type.sid < 0) return false;
        const auto found = g_cnClassIndex.find(structOf(type.sid).name);
        return found != g_cnClassIndex.end() && found->second == type.sid;
    };
    if (!isClassPointer(target) || !isClassPointer(source)) return false;
    for (int current = source.sid; g_cnClassBase.count(current); ) {
        current = g_cnClassBase.at(current);
        if (current == target.sid) return true;
    }
    return false;
}
#endif

namespace {
static bool cnMemberAccessible(int visibility, int ownerClassId, int currentClassId,
                               const std::string& sourceFile,
                               const std::string& memberSourceFile) {
    switch (visibility) {
        case 0: return true;
        case 1: return ownerClassId >= 0 && ownerClassId == currentClassId;
        case 2: return sourceFile == memberSourceFile;
        case 3:
            return ownerClassId >= 0 && currentClassId >= 0 &&
                (ownerClassId == currentClassId ||
                 cnClassPointerCanUpcast(Ty::ptrTo(ownerClassId), Ty::ptrTo(currentClassId)));
        default: return false;
    }
}

static int cnVisibilityCode(const std::string& visibility, unsigned line, unsigned column) {
    if (visibility == "public") return 0;
    if (visibility == "hidden") return 1;
    if (visibility == "restricted") return 2;
    if (visibility == "restricted_class") return 3;
    throw Error(loc(line, column, "internal error: unknown class member visibility"));
}
}

static const CnClassMethodInfo* cnFindClassMethod(int sid, const std::string& name) {
    const auto methods = g_cnClassMethods.find(sid);
    if (methods != g_cnClassMethods.end()) {
        const auto method = methods->second.find(name);
        if (method != methods->second.end()) return &method->second;
    }
    const auto base = g_cnClassBase.find(sid);
    return base == g_cnClassBase.end() ? nullptr : cnFindClassMethod(base->second, name);
}

static const CnStaticClassFieldInfo* cnFindClassStaticField(int sid,
                                                             const std::string& name) {
    const auto fields = g_cnClassStaticFields.find(sid);
    if (fields != g_cnClassStaticFields.end()) {
        const auto field = fields->second.find(name);
        if (field != fields->second.end()) return &field->second;
    }
    const auto base = g_cnClassBase.find(sid);
    return base == g_cnClassBase.end()
        ? nullptr : cnFindClassStaticField(base->second, name);
}

const CnClassMethodInfo* cnFindClassConstructor(int sid) {
    const auto methods = g_cnClassMethods.find(sid);
    if (methods == g_cnClassMethods.end()) return nullptr;
    for (const auto& entry : methods->second)
        if (entry.second.isConstructor) return &entry.second;
    return nullptr;
}

static Ty cnClosureType(const std::vector<Ty>& parameters, Ty returnType,
                        unsigned line, unsigned column);
static std::string cnTrimTypeName(const std::string& name);
Ty cnBackendType(const std::string& name, unsigned line, unsigned column);

static bool cnFunctionTypeSignature(const std::string& name, FuncSig& signature,
                                    unsigned line, unsigned column) {
    // CN parser type names use ':' in both the source spelling and this key.
    if (name.compare(0, 3, "fn(") != 0) return false;
    size_t close = std::string::npos;
    unsigned depth = 1;
    for (size_t index = 3; index < name.size(); ++index) {
        if (name[index] == '(') ++depth;
        else if (name[index] == ')' && --depth == 0) {
            close = index;
            break;
        }
    }
    if (close == std::string::npos || name.compare(close, 2, "):") != 0)
        throw Error(loc(line, column, "invalid function type signature"));

    signature = FuncSig();
    const std::string parameterText = name.substr(3, close - 3);
    size_t start = 0;
    depth = 0;
    for (size_t index = 0; index <= parameterText.size(); ++index) {
        if (index < parameterText.size() && parameterText[index] == '(') ++depth;
        else if (index < parameterText.size() && parameterText[index] == ')') --depth;
        if (index == parameterText.size() ||
            (parameterText[index] == ',' && depth == 0)) {
            const std::string parameter = cnTrimTypeName(parameterText.substr(start, index - start));
            if (!parameter.empty())
                signature.params.push_back(cnBackendType(parameter, line, column));
            start = index + 1;
        }
    }
    const std::string returnName = cnTrimTypeName(name.substr(close + 2));
    if (returnName.empty())
        throw Error(loc(line, column, "function type signature requires a return type"));
    signature.ret = cnBackendType(returnName, line, column);
    return true;
}

// v0.23.82-dev [d1]: the signature a *pointer-to-fn* type carries — the
// element's signature, the same leak the classic parser makes when
// `ptr<fn>` sets pendingFuncType. `cnFunctionTypeSignature` only reads a
// bare `fn(...)` spelling and the alias fallback only a bare alias name,
// so `ptr<fn(...)>` / `ptr<Alias>` captured nothing and a `*p = v` through
// one was unchecked in the zh pipeline (and a call `p(41)` segfaulted).
// Unwrap exactly one `ptr<...>` level and resolve the inner type the same
// way; the resolved element type (ptrElemType of the pointer's resolved
// type) feeds the alias guard. A second `ptr<...>` level is not unwrapped:
// its element is a pointer, not a fn slot, so no signature applies. The
// bare cases behave exactly as before.
bool cnPointerElementFunctionSignature(const std::string& name, const Ty& resolved,
                                              unsigned line, unsigned column, FuncSig& signature) {
    if (cnFunctionTypeSignature(name, signature, line, column)) return true;
    if (const TypeAlias* alias = typeAliasOf(name)) {
        if (alias->isFunc && resolved == alias->ty) {
            signature = alias->sig;
            return true;
        }
    }
    if (name.compare(0, 4, "ptr<") == 0 && name.size() > 5 && name.back() == '>') {
        const std::string inner = cnTrimTypeName(name.substr(4, name.size() - 5));
        if (inner.empty()) return false;
        const Ty elem = tyIsPtrToElem(resolved) ? ptrElemType(resolved) : Ty::Ptr;
        if (cnFunctionTypeSignature(inner, signature, line, column)) return true;
        if (const TypeAlias* alias = typeAliasOf(inner)) {
            if (alias->isFunc && elem == alias->ty) {
                signature = alias->sig;
                return true;
            }
        }
    }
    return false;
}

// v0.23.82-dev [r1c]: the signature a *return* type carries, for the
// Function record the classic parser fills at parseType time
// (returnIsFunc/returnFuncSig, v0.23.38-dev). The literal spelling parses
// as `fn(...)`; an alias name does not, so the signature rides in the
// alias record (see the alias loop in cnRegisterStructures). Apply it only
// when the backend resolved through the alias (a struct/enum of the same
// spelling wins, and then the types differ) -- the tail-2 guard, same
// sentence as the nine binding sites. False means "not a fn return": the
// caller leaves returnIsFunc false and the value unchecked, as before.
// [d1]: now also unwraps one `ptr<...>` level, so a `ptr<fn>` return
// carries its element signature (for `*getP() = v`).
static bool cnReturnFunctionSignature(const std::string& returnTypeName,
                                      const Ty& resolvedType,
                                      unsigned line, unsigned column,
                                      FuncSig& signature) {
    return cnPointerElementFunctionSignature(returnTypeName, resolvedType, line, column, signature);
}

// v0.23.82-dev [fv]: the signature a fn-pointer *variable's* fn type
// returns, for the Stmt/Function/Global records the classic parser fills
// from its pending slots (let/param/global at parseType time). A variable
// of type `fn(...): R` carries R's fn signature beside its own, so a call
// through the variable can be checked for what it returns:
//   - a literal `fn(...): R` spelling: resolve R the way a return type is
//     resolved (the spelling after the `"):"` that closes the parameter
//     list, with the resolved return type as the alias guard);
//   - a bare alias name: the alias record's own return slot, under the
//     tail-2 guard (the alias loop fills it beside `sig`);
//   - `ptr<Inner>`: unwrap one level and recurse on the element, the [d1]
//     shape. False means "returns no fn-pointer": the caller leaves the
//     return slot empty and the value unchecked, as before.
bool cnVariableReturnFunctionSignature(const std::string& name, const Ty& resolved,
                                              unsigned line, unsigned column, FuncSig& signature) {
    FuncSig self;
    if (cnFunctionTypeSignature(name, self, line, column)) {
        size_t close = std::string::npos;
        unsigned depth = 1;
        for (size_t index = 3; index < name.size(); ++index) {
            if (name[index] == '(') ++depth;
            else if (name[index] == ')' && --depth == 0) { close = index; break; }
        }
        if (close == std::string::npos) return false;
        const std::string returnName = cnTrimTypeName(name.substr(close + 2));
        return cnReturnFunctionSignature(returnName, self.ret, line, column, signature);
    }
    if (const TypeAlias* alias = typeAliasOf(name)) {
        if (alias->isFunc && alias->returnIsFunc && resolved == alias->ty) {
            signature = alias->returnFuncSig;
            return true;
        }
    }
    if (name.compare(0, 4, "ptr<") == 0 && name.size() > 5 && name.back() == '>') {
        const std::string inner = cnTrimTypeName(name.substr(4, name.size() - 5));
        if (inner.empty()) return false;
        const Ty elem = tyIsPtrToElem(resolved) ? ptrElemType(resolved) : Ty::Ptr;
        return cnVariableReturnFunctionSignature(inner, elem, line, column, signature);
    }
    return false;
}

Ty cnBackendType(const std::string& name, unsigned line, unsigned column) {
    FuncSig functionSignature;
    if (cnFunctionTypeSignature(name, functionSignature, line, column)) return Ty::Ptr;
    if (name.compare(0, 8, "closure(") == 0) {
        size_t close = std::string::npos;
        unsigned depth = 1;
        for (size_t index = 8; index < name.size(); ++index) {
            if (name[index] == '(') ++depth;
            else if (name[index] == ')' && --depth == 0) {
                close = index;
                break;
            }
        }
        if (close == std::string::npos || name.compare(close, 2, "):") != 0)
            throw Error(loc(line, column, "invalid closure type signature"));

        std::vector<Ty> parameters;
        const std::string parameterText = name.substr(8, close - 8);
        size_t start = 0;
        depth = 0;
        for (size_t index = 0; index <= parameterText.size(); ++index) {
            if (index < parameterText.size() && parameterText[index] == '(') ++depth;
            else if (index < parameterText.size() && parameterText[index] == ')') --depth;
            if (index == parameterText.size() ||
                (parameterText[index] == ',' && depth == 0)) {
                const std::string parameter = cnTrimTypeName(parameterText.substr(start, index - start));
                if (!parameter.empty())
                    parameters.push_back(cnBackendType(parameter, line, column));
                start = index + 1;
            }
        }
        const std::string returnName = cnTrimTypeName(name.substr(close + 2));
        if (returnName.empty())
            throw Error(loc(line, column, "closure type signature requires a return type"));
        return cnClosureType(parameters, cnBackendType(returnName, line, column), line, column);
    }
    if (name == "i8") return Ty::I8;
    if (name == "i16") return Ty::I16;
    if (name == "i32") return Ty::I32;
    if (name == "u32") return Ty::U32;
    if (name == "i64") return Ty::I64;
    if (name == "u64") return Ty::U64;
    if (name == "u8") return Ty::U8;
    if (name == "u16") return Ty::U16;
    if (name == "bool") return Ty::Bool;
    if (name == "char") return Ty::Char;
    if (name == "string") return Ty::string();
    if (name == "ptr") return Ty::Ptr;
    // D-3 (i): generic pointer `ptr<T>`, the framework surface
    // (`ptr<u8>`, `ptr<AuiNode>`, ...). A struct element folds to a typed
    // pointer (same rule as the mainline at the array-of-struct site);
    // anything else folds to an element-typed pointer.
    if (name.compare(0, 4, "ptr<") == 0 && name.size() > 5 && name.back() == '>') {
        const std::string inner = cnTrimTypeName(name.substr(4, name.size() - 5));
        if (inner.empty())
            throw Error(loc(line, column, "ptr<> requires an element type"));
        const Ty elem = cnBackendType(inner, line, column);
        return elem.k == Ty::Struct ? Ty::ptrTo(elem.sid) : tyPtrToElem(elem);
    }
    if (name == "f32") return Ty::F32;
    if (name == "f64") return Ty::F64;
    if (name == "void") return Ty::Void;
    const auto enumeration = g_enumIndex.find(name);
    if (enumeration != g_enumIndex.end()) return Ty::ofEnum(enumeration->second);
    const auto structure = g_structIndex.find(name);
    if (structure != g_structIndex.end()) {
        if (g_cnClassIndex.count(name)) return Ty::ptrTo(structure->second);
        return Ty::ofStruct(structure->second);
    }
    // P1-3: a type alias registered by cnProgramToAster (`类型 别名 = 类型`).
    // Struct/enum names win over an alias of the same spelling.
    if (const TypeAlias* alias = typeAliasOf(name)) return alias->ty;
    throw Error(loc(line, column, "type '" + name + "' is not supported by the current compiler backend"));
}

uint64_t cnIntegerValue(const std::string& spelling, Expr::LitSuffix& suffix,
                               unsigned line, unsigned column);

static std::vector<uint32_t> cnParameterArrayDimensions(
    const aster_cn::Parameter& parameter, unsigned line, unsigned column) {
    if (parameter.arrayDimensions.empty()) return {};
    if (parameter.arrayDimensions.size() > 1)
        throw Error(loc(line, column,
                        "the current compiler backend supports one-dimensional array parameters"));
    Expr::LitSuffix suffix = Expr::LSNone;
    const uint64_t length = cnIntegerValue(parameter.arrayDimensions.front(), suffix,
                                           line, column);
    if (suffix != Expr::LSNone || length == 0 || length > kMaxNonFrameArrayElements)
        throw Error(loc(line, column,
                        "array parameter length must be between 1 and "+std::to_string(kMaxNonFrameArrayElements)));
    return {static_cast<uint32_t>(length)};
}

static Ty cnParameterType(const aster_cn::Parameter& parameter,
                          unsigned line, unsigned column,
                          std::vector<uint32_t>* dimensions = nullptr) {
    const Ty elementType = cnBackendType(parameter.typeName, line, column);
    const std::vector<uint32_t> dims = cnParameterArrayDimensions(parameter, line, column);
    if (dimensions) *dimensions = dims;
    if (dims.empty()) return elementType;
    FuncSig functionSignature;
    bool isFunctionPointer = cnFunctionTypeSignature(parameter.typeName, functionSignature, line, column);
    if (!isFunctionPointer) {
        // Alias-to-function type: the signature rides in the alias record
        // (see the alias loop in cnRegisterStructures); a bare alias name
        // does not parse as `fn(...)`. Apply it only when the backend
        // resolved through the alias (a struct/enum of the same spelling
        // wins, and then the types differ).
        if (const TypeAlias* alias = typeAliasOf(parameter.typeName)) {
            isFunctionPointer = alias->isFunc && elementType == alias->ty;
        }
    }
    if (isFunctionPointer)
        throw Error(loc(line, column,
                        "function-pointer array parameters are not supported by the current compiler backend"));
    if (elementType.isString)
        throw Error(loc(line, column,
                        "string array parameters are not supported by the current compiler backend"));
    return tyPtrToElem(elementType);
}

static bool cnIsStringView(Ty type) {
    return tyIsStruct(type) && structOf(type.sid).name == "string_view";
}

std::string cnMangleSymbolPart(const std::string& value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string encoded;
    encoded.reserve(value.size() * 2);
    for (unsigned char byte : value) {
        encoded.push_back(digits[byte >> 4]);
        encoded.push_back(digits[byte & 0x0f]);
    }
    return encoded;
}

std::string cnClassConstructorName(int sid) {
    return "__aster_cn_new_class_" + cnMangleSymbolPart(structOf(sid).name);
}

std::string cnClassInitializerName(int sid) {
    return "__aster_cn_init_class_" + cnMangleSymbolPart(structOf(sid).name);
}

static std::string cnClassMethodName(int sid, const std::string& method) {
    return "__aster_cn_method_" + cnMangleSymbolPart(structOf(sid).name) + "_" +
        cnMangleSymbolPart(method);
}

static std::string cnClassStaticFieldName(int sid, const std::string& field) {
    return "__aster_cn_static_field_" + cnMangleSymbolPart(structOf(sid).name) + "_" +
        cnMangleSymbolPart(field);
}

static std::string cnClassVtableTypeName(int sid) {
    return "__aster_cn_class_vtable_" + cnMangleSymbolPart(structOf(sid).name);
}

static std::string cnClassVtableGlobalName(int sid) {
    return "__aster_cn_class_vtable_value_" + cnMangleSymbolPart(structOf(sid).name);
}

static std::string cnClassVtableMethodFieldName(const std::string& method) {
    return "__aster_cn_slot_" + cnMangleSymbolPart(method);
}

std::string cnClassVtableThunkName(int classSid, const std::string& method) {
    return "__aster_cn_class_thunk_" + cnMangleSymbolPart(structOf(classSid).name) + "_" +
        cnMangleSymbolPart(method);
}

std::string cnInterfaceTableTypeName(int classSid, const std::string& interfaceName) {
    return "__aster_cn_vtable_" + cnMangleSymbolPart(structOf(classSid).name) + "_" +
        cnMangleSymbolPart(interfaceName);
}

static std::string cnInterfaceTableGlobalName(int classSid, const std::string& interfaceName) {
    return "__aster_cn_vtable_value_" + cnMangleSymbolPart(structOf(classSid).name) + "_" +
        cnMangleSymbolPart(interfaceName);
}

std::string cnInterfaceThunkName(int classSid, const std::string& interfaceName,
                                        const std::string& method) {
    return "__aster_cn_iface_thunk_" + cnMangleSymbolPart(structOf(classSid).name) + "_" +
        cnMangleSymbolPart(interfaceName) + "_" + cnMangleSymbolPart(method);
}

static std::string cnInterfaceMethodFieldName(const std::string& method) {
    return "__aster_cn_method_" + cnMangleSymbolPart(method);
}

static std::string cnCanonicalFieldName(Ty base, const std::string& fieldName,
                                       bool isEnglish = false) {
    if (cnIsStringView(base)) {
        if (fieldName == "data") return "数据";
        if (fieldName == "len") return "长度";
    }
    // The four stdlib containers (plus AsterStringView) spell their fields in
    // English, but accept the Chinese spellings from §2.1 (a): the mirror
    // image of the string_view branch above, mapping Chinese back to the
    // English canonical name the field table holds. Literal-first: a field
    // spelled that way in the struct itself wins, so a user struct that
    // happens to declare a field named 数据 is untouched.
    if (tyIsStruct(base) || tyIsPtrToStruct(base)) {
        const std::string& baseName = structOf(base.sid).name;
        if (baseName == "Vec32" || baseName == "Buf" || baseName == "VecPtr" ||
            baseName == "Map" || baseName == "AsterStringView") {
            // Language gate (§2.1 (a)): in an English file the Chinese
            // spellings do not map — the field table holds English names,
            // so the lookup below fails exactly as it did before 2447f95.
            if (isEnglish) return fieldName;
            if (structFieldOf(base, fieldName)) return fieldName;
            if (fieldName == "数据") return "data";
            if (fieldName == "长度") return "len";
            if (fieldName == "数量") return "count";
            if (fieldName == "容量") return "cap";
            if (fieldName == "条目") return "ents";
        }
    }
    return fieldName;
}

uint64_t cnIntegerValue(const std::string& spelling, Expr::LitSuffix& suffix,
                               unsigned line, unsigned column) {
    size_t end = spelling.size();
    while (end > 0 && (spelling[end - 1] == 'u' || spelling[end - 1] == 'U' ||
                       spelling[end - 1] == 'l' || spelling[end - 1] == 'L')) --end;
    std::string digits = spelling.substr(0, end);
    std::string suffixText;
    for (size_t i = end; i < spelling.size(); ++i)
        suffixText.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(spelling[i]))));
    if (suffixText == "u") suffix = Expr::LSU;
    else if (suffixText == "l") suffix = Expr::LSL;
    else if (suffixText == "ul" || suffixText == "lu") suffix = Expr::LSUL;
    else if (!suffixText.empty())
        throw Error(loc(line, column, "invalid integer suffix '" + suffixText + "'"));
    const bool hexadecimal = digits.size() > 1 && digits[0] == '0' &&
        (digits[1] == 'x' || digits[1] == 'X');
    const bool binary = digits.size() > 1 && digits[0] == '0' &&
        (digits[1] == 'b' || digits[1] == 'B');
    if (!hexadecimal && !binary &&
        (digits.find('.') != std::string::npos || digits.find('e') != std::string::npos ||
         digits.find('E') != std::string::npos))
        throw Error(loc(line, column, "floating-point literals are not supported by the current compiler backend"));
    digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
    int base = 10;
    if (hexadecimal) base = 16;
    if (binary) { digits.erase(0, 2); base = 2; }
    if (digits.empty()) throw Error(loc(line, column, "invalid integer literal"));
    errno = 0;
    char* parsedEnd = nullptr;
    const unsigned long long value = std::strtoull(digits.c_str(), &parsedEnd, base);
    if (errno == ERANGE || parsedEnd == digits.c_str() || *parsedEnd != '\0')
        throw Error(loc(line, column, "integer literal is out of range or malformed"));
    return static_cast<uint64_t>(value);
}

static uint8_t cnCharacterValue(const std::string& spelling, unsigned line, unsigned column) {
    if (spelling.size() < 3 || spelling.front() != '\'' || spelling.back() != '\'')
        throw Error(loc(line, column, "invalid character literal"));
    const std::string value = spelling.substr(1, spelling.size() - 2);
    if (value.size() == 1 && value[0] != '\\')
        return static_cast<uint8_t>(value[0]);
    if (value.size() == 2 && value[0] == '\\') {
        switch (value[1]) {
            case 'n': return '\n';
            case 'r': return '\r';
            case 't': return '\t';
            case '0': return 0;
            case '\\': return '\\';
            case '\'': return '\'';
            case '"': return '"';
            case 'a': return '\a';
            case 'b': return '\b';
            case 'f': return '\f';
            case 'v': return '\v';
        }
    }
    if (value.size() == 4 && value[0] == '\\' && value[1] == 'x') {
        const std::string hex = value.substr(2);
        char* parsedEnd = nullptr;
        const unsigned long parsed = std::strtoul(hex.c_str(), &parsedEnd, 16);
        if (parsedEnd && *parsedEnd == '\0' && parsed <= 255) return static_cast<uint8_t>(parsed);
    }
    throw Error(loc(line, column, "invalid character escape"));
}

static std::vector<uint8_t> cnDecodedStringBytes(const std::string& spelling,
                                                 unsigned line, unsigned column) {
    if (spelling.size() < 2 || spelling.front() != '"' || spelling.back() != '"')
        throw Error(loc(line, column, "invalid string literal"));
    std::vector<uint8_t> bytes;
    const std::string value = spelling.substr(1, spelling.size() - 2);
    for (size_t i = 0; i < value.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        if (ch != '\\') { bytes.push_back(ch); continue; }
        if (++i >= value.size()) throw Error(loc(line, column, "invalid string escape"));
        switch (value[i]) {
            case 'n': bytes.push_back('\n'); break;
            case 'r': bytes.push_back('\r'); break;
            case 't': bytes.push_back('\t'); break;
            case '0': bytes.push_back(0); break;
            case '\\': bytes.push_back('\\'); break;
            case '"': bytes.push_back('"'); break;
            case '\'': bytes.push_back('\''); break;
            case 'a': bytes.push_back('\a'); break;
            case 'b': bytes.push_back('\b'); break;
            case 'f': bytes.push_back('\f'); break;
            case 'v': bytes.push_back('\v'); break;
            case 'x': {
                if (i + 2 >= value.size() || !std::isxdigit(static_cast<unsigned char>(value[i + 1])) ||
                    !std::isxdigit(static_cast<unsigned char>(value[i + 2])))
                    throw Error(loc(line, column, "invalid string hex escape"));
                const auto hex = [](char c) -> unsigned {
                    if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
                    if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a' + 10);
                    return static_cast<unsigned>(c - 'A' + 10);
                };
                bytes.push_back(static_cast<uint8_t>((hex(value[i + 1]) << 4) | hex(value[i + 2])));
                i += 2;
                break;
            }
            default: throw Error(loc(line, column, "unsupported string escape"));
        }
    }
    return bytes;
}

static std::vector<uint8_t> cnStringValue(const std::string& spelling,
                                          unsigned line, unsigned column) {
    std::vector<uint8_t> bytes = cnDecodedStringBytes(spelling, line, column);
    if (std::find(bytes.begin(), bytes.end(), static_cast<uint8_t>(0)) != bytes.end())
        throw Error(loc(line, column, "string literals cannot contain NUL"));
    bytes.push_back(0);
    return bytes;
}

// B-P2: an `@embed` path is a string literal spelling decoded the same
// way as a literal; unlike a literal it must not contain NUL (a NUL
// cannot name a file). An empty path is left to the file open below,
// which reports it exactly as the mainline does.
static std::string cnEmbedPath(const std::string& spelling, unsigned line, unsigned column) {
    const std::vector<uint8_t> bytes = cnDecodedStringBytes(spelling, line, column);
    if (std::find(bytes.begin(), bytes.end(), static_cast<uint8_t>(0)) != bytes.end())
        throw Error(loc(line, column, "embedded file path cannot contain NUL"));
    return std::string(bytes.begin(), bytes.end());
}

static void cnValidateStringLiteralsStatement(const aster_cn::Statement& statement);

static void cnValidateStringLiterals(const aster_cn::Expression& source) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "expression", source.line, source.column);
    if (source.kind == "StringLiteral") {
        (void)cnStringValue(source.value, source.line, source.column);
        return;
    }
    for (const auto& child : source.children)
        cnValidateStringLiterals(child);
    if (source.closure)
        for (const auto& statement : source.closure->body)
            cnValidateStringLiteralsStatement(statement);
}

static void cnValidateStringLiteralsStatement(const aster_cn::Statement& statement) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "statement", statement.line, statement.column);
    if (statement.hasExpression)
        cnValidateStringLiterals(statement.expression);
    for (const auto& expression : statement.expressions)
        cnValidateStringLiterals(expression);
    for (const auto& expression : statement.conditions)
        cnValidateStringLiterals(expression);
    for (const auto& values : statement.caseValues)
        for (const auto& value : values)
            cnValidateStringLiterals(value);
    for (const auto& nested : statement.body)
        cnValidateStringLiteralsStatement(nested);
    for (const auto& branch : statement.branches)
        for (const auto& nested : branch)
            cnValidateStringLiteralsStatement(nested);
    for (const auto& nested : statement.elseBody)
        cnValidateStringLiteralsStatement(nested);
}

static void cnValidateStringLiteralsProgram(const aster_cn::Program& program) {
    for (const auto& global : program.globals) {
        // B-P4: a bad literal belongs to the file that wrote it.
        cnSetDiagnosticFile(global.sourceFile);
        if (global.hasExpression) cnValidateStringLiterals(global.expression);
    }
    for (const auto& enumeration : program.enums) {
        cnSetDiagnosticFile(enumeration.sourceFile);
        for (const auto& member : enumeration.members)
            if (member.hasExpression) cnValidateStringLiterals(member.expression);
    }
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);
        for (const auto& field : declaration.fields)
            if (field.hasInitializer) cnValidateStringLiterals(field.initializer);
        for (const auto& method : declaration.methods)
            for (const auto& statement : method.body)
                cnValidateStringLiteralsStatement(statement);
    }
    for (const auto& method : program.methods) {
        cnSetDiagnosticFile(method.sourceFile);
        for (const auto& statement : method.body)
            cnValidateStringLiteralsStatement(statement);
    }
}

// B-P2: one `@embed` blob: the rodata symbol the lowering minted for a
// resolved path, and how many bytes it holds (what `@embed_len` folds
// to). Stored in the string pool so the dedup lives exactly as long as
// one lowering run — one pool per cnProgramToAster call, like the
// string-literal counter.

static std::string cnClosureSignatureKey(const std::vector<Ty>& parameters, Ty returnType) {
    std::string key;
    auto append = [&](Ty type) {
        key += std::to_string(static_cast<int>(type.k)) + ":" +
            std::to_string(type.sid) + ":" + (type.isString ? "1;" : "0;");
    };
    for (Ty parameter : parameters) append(parameter);
    key += "->";
    append(returnType);
    return key;
}

static Ty cnClosureType(const std::vector<Ty>& parameters, Ty returnType,
                       unsigned line, unsigned column) {
    const std::string key = cnClosureSignatureKey(parameters, returnType);
    const auto existing = g_cnClosureTypesBySignature.find(key);
    if (existing != g_cnClosureTypesBySignature.end())
        return Ty::ofStruct(existing->second);

    std::string name;
    do {
        name = "__aster_cn_closure_type_" + std::to_string(g_cnNextClosureType++);
    } while (g_structIndex.count(name) || g_enumIndex.count(name) ||
             g_cnReservedSourceNames.count(name));

    StructDef definition;
    definition.name = name;
    StructField code;
    code.name = "__code";
    code.ty = Ty::Ptr;
    code.isFunc = true;
    code.funcSig.params.push_back(Ty::Ptr);
    code.funcSig.params.insert(code.funcSig.params.end(), parameters.begin(), parameters.end());
    code.funcSig.ret = returnType;
    definition.fields.push_back(std::move(code));
    StructField environment;
    environment.name = "__env";
    environment.ty = Ty::Ptr;
    definition.fields.push_back(std::move(environment));

    const int sid = static_cast<int>(g_structs.size());
    Token token{TK::Ident, name, line, column};
    layoutStruct(definition, token);
    g_structs.push_back(std::move(definition));
    g_structIndex.emplace(name, sid);

    CnClosureTypeInfo info;
    info.sid = sid;
    info.parameters = parameters;
    info.returnType = returnType;
    info.codeSignature.params.push_back(Ty::Ptr);
    info.codeSignature.params.insert(info.codeSignature.params.end(),
                                     parameters.begin(), parameters.end());
    info.codeSignature.ret = returnType;
    g_cnClosureTypes.emplace(sid, std::move(info));
    g_cnClosureTypesBySignature.emplace(key, sid);
    return Ty::ofStruct(sid);
}

// Tail 1 (closure-field assignment + call), form (i'): rebuild the
// closure tables from g_structs at the start of every per-TU back.
// The front mints closure types for struct/class field types, and the
// back used to clear the tables here, so a literal re-minted the same
// signature under a new sid (_type_1) and both the assignment check
// (checkValue, strict sid compare) and the call path
// (cnClosureValueType requires the sid in the table) failed. A plain
// "don't clear" would be unsafe: entry clears wipe g_structs without
// touching these tables, and a deserialize replaces g_structs, so a
// stale entry could hand a literal a sid that now names a different
// struct (or nothing at all) -- and the front itself consults the
// tables (cnBackendType -> cnClosureType), so the staleness is not
// confined to the back. Rebuilding from g_structs -- the authoritative
// per-program struct registry at back start -- keeps the tables in
// sync with g_structs on every path: cold builds, fork workers
// inheriting the front, --jobs 1 serial TUs, daemon front hits (the
// registry blob carries g_structs but not the closure tables), aster
// test programs, and the R6 fallback. This is still "clear + rebuild
// per TU" as the registry-sharing decision requires for these tables
// (their back-minted entries vary per TU); only the front-minted
// entries -- program-pure, identical in every TU's front -- survive
// into the back, which is what makes a field and a literal of one
// signature share one sid. Type names/sids never reach the .o bytes,
// so cross-TU reuse in the serial path cannot change them.
static void cnRebuildClosureTables() {
    g_cnClosureTypes.clear();
    g_cnClosureTypesBySignature.clear();
    g_cnNextClosureType = 0;
    static const char* prefix = "__aster_cn_closure_type_";
    const size_t prefixLen = std::strlen(prefix);
    for (int sid = 0; sid < static_cast<int>(g_structs.size()); ++sid) {
        const StructDef& definition = g_structs[static_cast<size_t>(sid)];
        if (definition.name.compare(0, prefixLen, prefix) != 0) continue;
        if (definition.fields.size() != 2 || definition.fields[0].name != "__code" ||
            definition.fields[1].name != "__env" || !definition.fields[0].isFunc) continue;
        const FuncSig& code = definition.fields[0].funcSig;
        if (code.params.empty()) continue;
        std::vector<Ty> parameters(code.params.begin() + 1, code.params.end());
        CnClosureTypeInfo info;
        info.sid = sid;
        info.parameters = parameters;
        info.returnType = code.ret;
        info.codeSignature = code;
        g_cnClosureTypes.emplace(sid, std::move(info));
        g_cnClosureTypesBySignature.emplace(
            cnClosureSignatureKey(parameters, code.ret), sid);
        unsigned long number = 0;
        bool numeric = true;
        for (size_t i = prefixLen; i < definition.name.size(); ++i) {
            if (definition.name[i] < '0' || definition.name[i] > '9') { numeric = false; break; }
            number = number * 10 + static_cast<unsigned long>(definition.name[i] - '0');
        }
        if (numeric && number + 1 > g_cnNextClosureType)
            g_cnNextClosureType = number + 1;
    }
}

static std::string cnTrimTypeName(const std::string& name) {
    const size_t first = name.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = name.find_last_not_of(" \t\r\n");
    return name.substr(first, last - first + 1);
}


// Language gate (§2.1 (a)): true when the declaration being lowered lives
// in an English file (looked up by canonical path in the context's table;
// a missing table or a file the table does not list means Chinese, i.e.
// the mapping stays on). Declared here — cnExpressionToAster is defined
// before the struct — and defined after cnCanonicalPath, below.
static bool cnSourceIsEnglish(const CnLoweringContext* context);
static E cnClosureCapturedValue(const CnLoweringContext& context,
                                const std::string& name,
                                unsigned line, unsigned column);
static E cnClosureCapturedArrayAddress(const CnLoweringContext& context,
                                       const std::string& name,
                                       unsigned line, unsigned column);
static E cnNamedValue(const std::string& name, unsigned line, unsigned column);
static Ty cnExpressionType(const aster_cn::Expression& source,
                           const CnLoweringContext& context);
static E cnClosureExpressionToAster(const aster_cn::Expression& source,
                                    CnStringPool* strings,
                                    const CnLoweringContext* context);
static E cnExpressionToAsterAs(const aster_cn::Expression& source, Ty target,
                               CnStringPool* strings, const CnLoweringContext* context,
                               const std::vector<uint32_t>* expectedArrayDimensions = nullptr);
static bool cnExpectedCallParameterType(const CnLoweringContext* context,
                                        const std::string& name, size_t index, Ty& type,
                                        const std::vector<uint32_t>** dimensions = nullptr);
static E cnLowerStatementExpressionAs(const aster_cn::Expression& source, Ty target,
                                       CnStringPool* strings, CnLoweringContext& context,
                                       std::vector<Stmt>& prefix,
                                       const std::vector<uint32_t>* expectedArrayDimensions = nullptr);
static E cnLowerStatementExpression(const aster_cn::Expression& source,
                                     CnStringPool* strings,
                                     CnLoweringContext& context,
                                     std::vector<Stmt>& prefix);
static bool cnIsClassQualifier(const aster_cn::Expression& source,
                               const CnLoweringContext& context);
static bool cnTryMaterializeInterfaceReceiver(const aster_cn::Expression& source,
                                               CnStringPool* strings,
                                               CnLoweringContext& context,
                                               std::vector<Stmt>& prefix,
                                               aster_cn::Expression& replacement);
static bool cnTryMaterializeClassReceiver(const aster_cn::Expression& source,
                                          CnStringPool* strings,
                                          CnLoweringContext& context,
                                          std::vector<Stmt>& prefix,
                                          aster_cn::Expression& replacement);
static bool cnTryMaterializeClassFieldReceiver(const aster_cn::Expression& source,
                                                CnStringPool* strings,
                                                CnLoweringContext& context,
                                                std::vector<Stmt>& prefix,
                                                aster_cn::Expression& replacement);
static E cnClosureCallToAster(const aster_cn::Expression& source,
                              CnStringPool* strings,
                              const CnLoweringContext* context);
static void cnValidateClosureCaptures(const aster_cn::Expression& source,
                                      const CnLoweringContext& context);
static bool cnIsClassQualifier(const aster_cn::Expression& source,
                              const CnLoweringContext& context);
static bool cnClosureValueType(const aster_cn::Expression& source,
                               const CnLoweringContext& context, Ty& type);
static bool cnFunctionValueSignature(const aster_cn::Expression& source,
                                     const CnLoweringContext& context, FuncSig& signature);
static void cnRequireMemberAccess(int visibility, int ownerClassId, int currentClassId,
                                  const std::string& sourceFile,
                                  const std::string& memberSourceFile,
                                  const char* memberKind, const std::string& memberName,
                                  unsigned line, unsigned column);
static E cnThisValue(const CnLoweringContext* context, unsigned line, unsigned column);
static E cnSuperValue(const CnLoweringContext* context, unsigned line, unsigned column);
static void cnRequireMethodCall(const CnClassMethodInfo& method, bool classQualified,
                                const CnLoweringContext* context,
                                const std::string& methodName, unsigned line, unsigned column);
static void cnRequireConstructorAccess(const CnClassMethodInfo* constructor,
                                       int classId, const CnLoweringContext* context,
                                       unsigned line, unsigned column);
static void cnRequireTopLevelMethodAccess(const std::string& name,
                                          const CnLoweringContext* context,
                                          unsigned line, unsigned column);
static void cnRequireTopLevelGlobalAccess(const std::string& name,
                                          const CnLoweringContext* context,
                                          unsigned line, unsigned column);
// C-IMP-4 (§3.6): defined after CnLoweringContext (they read its scopes).
static bool cnIsUnshadowedTopLevelGlobal(const CnLoweringContext* context,
                                         const std::string& name);
static bool cnIsUnshadowedTopLevelMethod(const CnLoweringContext* context,
                                         const std::string& name);
static bool cnIsLocalFunctionValue(const CnLoweringContext* context,
                                   const std::string& name);
static void cnRequireMethodArity(const CnClassMethodInfo& method,
                                 const aster_cn::Expression& call,
                                 const std::string& methodName);
static E cnDefaultValue(Ty type, unsigned line, unsigned column);
static bool cnInterfaceExtendsOrSame(const std::string& derived,
                                     const std::string& target);

static E cnEmptyStringValue(CnStringPool* strings, unsigned line, unsigned column) {
    if (!strings || !strings->globals)
        throw Error(loc(line, column, "string default initialization has no global storage context"));
    if (strings->emptyStringName.empty()) {
        Global global;
        global.name = "__aster_empty_string";
        global.isString = true;
        global.align = 1;
        global.rawData.push_back(0);
        strings->globals->push_back(std::move(global));
        strings->emptyStringName = strings->globals->back().name;
    }
    E value(new Expr(Expr::String));
    value->name = strings->emptyStringName;
    value->isStringValue = true;
    value->line = line;
    value->col = column;
    return value;
}

static double cnFloatValue(const std::string& spelling, unsigned line, unsigned column) {
    std::string normalized;
    normalized.reserve(spelling.size());
    for (char ch : spelling) if (ch != '_') normalized.push_back(ch);
    char* end = nullptr;
    const double value = std::strtod(normalized.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(value))
        throw Error(loc(line, column, "invalid floating-point literal"));
    return value;
}

static bool cnConstantFloatValue(const Expr& expression, double& value) {
    switch (expression.k) {
        case Expr::Num:
            if (!expression.isFloat) return false;
            value = expression.fv;
            return true;
        case Expr::Neg: {
            double operand = 0;
            if (!cnConstantFloatValue(*expression.a, operand)) return false;
            value = -operand;
            return true;
        }
        case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div: {
            double left = 0, right = 0;
            if (!cnConstantFloatValue(*expression.a, left) ||
                !cnConstantFloatValue(*expression.b, right)) return false;
            if (expression.k == Expr::Add) value = left + right;
            else if (expression.k == Expr::Sub) value = left - right;
            else if (expression.k == Expr::Mul) value = left * right;
            else value = left / right;
            return true;
        }
        case Expr::Cast: {
            if (expression.ty != Ty::F32 && expression.ty != Ty::F64) return false;
            double floating = 0;
            if (cnConstantFloatValue(*expression.a, floating)) {
                value = expression.ty == Ty::F32 ? double(float(floating)) : floating;
                return true;
            }
            int64_t integer = 0;
            if (!constantInteger(*expression.a, integer)) return false;
            value = expression.ty == Ty::F32 ? double(float(integer)) : double(integer);
            return true;
        }
        default:
            return false;
    }
}

static uint64_t cnConstantScalarBits(Ty target, Ty actual, const Expr& value,
                                     unsigned line, unsigned column) {
    if (target.isString)
        throw Error(loc(line, column, "string constants are not supported by the current compiler backend"));
    if (target == Ty::F32 || target == Ty::F64) {
        if (actual != target)
            throw Error(loc(line, column, "global initializer type mismatch: expected " +
                            tyNameFull(target) + ", got " + tyNameFull(actual)));
        double folded = 0;
        if (!cnConstantFloatValue(value, folded))
            throw Error(loc(line, column, "global initializer must be a compile-time floating-point value"));
        if (target == Ty::F32) {
            const float narrowed = static_cast<float>(folded);
            uint32_t bits = 0;
            std::memcpy(&bits, &narrowed, sizeof bits);
            return bits;
        }
        uint64_t bits = 0;
        std::memcpy(&bits, &folded, sizeof folded);
        return bits;
    }
    if (target == Ty::Bool) {
        int64_t folded = 0;
        if (actual != Ty::Bool)
            throw Error(loc(line, column, "bool global initializer must have type bool"));
        if (value.boolLit) folded = static_cast<int64_t>(value.n);
        else if (!constantInteger(value, folded))
            throw Error(loc(line, column, "bool global initializer must be a compile-time bool value"));
        if (folded != 0 && folded != 1)
            throw Error(loc(line, column, "bool global initializer must be 0 or 1"));
        return static_cast<uint64_t>(folded);
    }
    if (target.k == Ty::Ptr) {
        if (!isNullConstant(value))
            throw Error(loc(line, column, "a pointer global initializer must be null"));
        return 0;
    }
    int64_t folded = 0;
    if (!tyAssignable(target, actual, value) || !constantInteger(value, folded))
        throw Error(loc(line, column, "global initializer must be a compatible compile-time integer value"));
    folded = foldAtExprType(constExprType(value), target, folded);
    if (!initializerFits(target, value, folded))
        throw Error(loc(line, column, "global initializer does not fit " + tyNameFull(target)));
    return static_cast<uint64_t>(folded);
}

// B-P2: the `@embed` blob namespace for one owning source file — the
// mainline rule (Parser ctor, v0.23.81-dev H-4/C-2): the file's basename
// with every non-alphanumeric byte as '_', capped at 32 chars, plus a
// hash of the path as recorded, so two same-basename files in different
// directories still mint different symbols. An empty file name (an
// ad-hoc parsed program with no path) falls back to a hash of the empty
// spelling; the per-TU pool salt on the counter keeps those apart.
static std::string cnEmbedPrefix(const std::string& sourceFile) {
    if (sourceFile.empty()) return "h" + sha256Hex(sourceFile).substr(0, 12);
    std::string base = sourceFile;
    const std::string::size_type slash = base.find_last_of("/\\");
    if (slash != std::string::npos) base = base.substr(slash + 1);
    std::string san;
    for (char c : base)
        san += ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) ? c : '_';
    if (san.empty()) san = "embed";
    if (san.size() > 32) san.resize(32);
    return san + "_h" + sha256Hex(sourceFile).substr(0, 12);
}

// B-P2: read one embedded file and mint (or reuse) its rodata global —
// the bilingual half of the mainline Parser::embedFile, with the same
// rules: a path is relative to the directory of the file that wrote it
// (--embed-dir overrides), the same resolved path is one blob, a second
// request may raise the blob's alignment to the maximum, and a missing /
// directory / empty / oversize file is a diagnostic, not silence. The
// blob is a fromEmbed string global, exactly as the mainline lays it
// out, so the shared codegen and object writer handle it unchanged.
// The file is also recorded in g_buildDeps, so the per-source cache
// meta (and `aster deps`) sees the asset as a build input. Returns the
// entry by value (a symbol plus a size): returning a reference into the
// pool would trip -Wdangling-reference at the call sites, which pass a
// temporary owner file.
static CnEmbedEntry cnEmbedFile(CnStringPool& pool, const std::string& path,
                                const std::string& sourceFile,
                                unsigned line, unsigned column, uint64_t align) {
    std::string full;
    if (path.empty()) full = path;
    else if (path[0] == '/') full = path;
    else if (!g_srcPathOpts.embedDir.empty()) full = g_srcPathOpts.embedDir + "/" + path;
    else if (!sourceFile.empty()) {
        const std::string dir = dirNameOf(sourceFile);
        full = dir.empty() ? path : dir + "/" + path;
    } else full = path;
    const auto seen = pool.embeds.find(full);
    if (seen != pool.embeds.end()) {
        // v0.23.71-dev: one path is one object. A second request may ask
        // for a stricter alignment; satisfy both by raising the single
        // blob's alignment to the maximum rather than creating a second
        // copy or refusing.
        if (pool.globals && align > 1)
            for (auto& global : *pool.globals)
                if (global.fromEmbed && global.name == seen->second.symbol) {
                    if (align > global.align) global.align = align;
                    break;
                }
        return seen->second;
    }
    struct stat st {};
    if (::stat(full.c_str(), &st) != 0)
        throw Error("cannot open embedded file \"" + path + "\" (looked for \"" + full + "\") at " +
                    std::to_string(line) + ":" + std::to_string(column));
    if (S_ISDIR(st.st_mode))
        throw Error("embedded file is a directory: \"" + full + "\" at " +
                    std::to_string(line) + ":" + std::to_string(column));
    if (st.st_size == 0)
        throw Error("embedded file is empty: \"" + full + "\" at " +
                    std::to_string(line) + ":" + std::to_string(column) +
                    " — a zero-byte resource is almost always the wrong path");
    // 16 MiB. Past this the file is not an asset, it is a mistake: rodata is
    // one segment and a build that quietly absorbs a hundreds-of-megabytes
    // blob is a build whose author meant to pass a different path.
    if (st.st_size > (1 << 24))
        throw Error("embedded file is too large (" + std::to_string((long long)st.st_size) +
                    " bytes, limit 16777216): \"" + path + "\"");
    std::ifstream f(full, std::ios::binary);
    if (!f) throw Error("cannot open embedded file \"" + full + "\" at " +
                        std::to_string(line) + ":" + std::to_string(column));
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (bytes.size() != (size_t)st.st_size)
        throw Error("short read of embedded file \"" + full + "\"");
    g_buildDeps[full] = sha256Hex(bytes);   // v0.23.77-dev: a build dependency
    const uint64_t size = bytes.size();
    const auto prefixIt = pool.embedPrefixes.find(sourceFile);
    const std::string prefix = prefixIt != pool.embedPrefixes.end()
        ? prefixIt->second
        : pool.embedPrefixes.emplace(sourceFile, cnEmbedPrefix(sourceFile)).first->second;
    const std::string symName = "__aster_embed_" + prefix + "_" + std::to_string(pool.nextEmbed++);
    Global global;
    global.name = symName;
    global.isString = true;                 // rodata, laid out as the bytes it holds
    global.rawData = std::move(bytes);
    global.align = align;
    global.fromEmbed = true;                // not a declared global
    pool.globals->push_back(std::move(global));
    CnEmbedEntry entry;
    entry.symbol = symName;
    entry.size = size;
    return pool.embeds.emplace(full, std::move(entry)).first->second;
}

// The file that wrote an `@embed` expression: the expression's own file
// first (the parser stamps it, so an imported file resolves against its
// own directory even when a merged lowering runs under another file's
// context), then the lowering context, then the program's file.
// Defined after CnLoweringContext (it reads context->sourceFile).
static std::string cnEmbedOwnerFile(const aster_cn::Expression& source,
                                    const CnLoweringContext* context,
                                    CnStringPool* strings);

static E cnExpressionToAster(const aster_cn::Expression& source,
                             CnStringPool* strings = nullptr,
                             const CnLoweringContext* context = nullptr) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "expression", source.line, source.column);
    const unsigned line = source.line;
    const unsigned column = source.column;
    E result;
    if (source.kind == "Identifier") {
        const auto enumerator = g_enumConsts.find(source.value);
        if (enumerator != g_enumConsts.end()) {
            result.reset(new Expr(Expr::Num, static_cast<uint64_t>(enumerator->second)));
            result->enumConst = true;
        } else {
            if (context)
                cnRequireTopLevelGlobalAccess(source.value, context, line, column);
            if (context) {
                E captured = cnClosureCapturedValue(*context, source.value, line, column);
                if (captured) {
                    E arrayAddress = cnClosureCapturedArrayAddress(
                        *context, source.value, line, column);
                    result = arrayAddress ? std::move(arrayAddress) : std::move(captured);
                }
            }
            if (!result) {
                result.reset(new Expr(Expr::Var));
                result->name = source.value;
                // C-IMP-4 (§3.6): a reference to a top-level global names
                // its ABI symbol (mangled when the source name is non-ASCII).
                // A local or parameter of the same name shadows the global
                // and keeps the source spelling, so only rewrite names no
                // local binding claims. The same rule holds for a bare
                // top-level method name in value position: it is the
                // function's address, named through its ABI symbol.
                if (cnIsUnshadowedTopLevelGlobal(context, source.value))
                    result->name = cnGlobalSymbolName(source.value);
                else if (cnIsUnshadowedTopLevelMethod(context, source.value))
                    result->name = cnFunctionSymbolName(source.value);
            }
        }
    } else if (source.kind == "IntegerLiteral") {
        Expr::LitSuffix suffix = Expr::LSNone;
        const uint64_t value = cnIntegerValue(source.value, suffix, line, column);
        result.reset(new Expr(Expr::Num, value));
        result->suffix = suffix;
    } else if (source.kind == "FloatLiteral") {
        result.reset(new Expr(Expr::Num));
        result->isFloat = true;
        result->fv = cnFloatValue(source.value, line, column);
    } else if (source.kind == "BooleanLiteral") {
        result.reset(new Expr(Expr::Num, source.value == "true" ? 1u : 0u));
        result->boolLit = true;
    } else if (source.kind == "NullLiteral") {
        result.reset(new Expr(Expr::Num, 0));
    } else if (source.kind == "ThisExpression") {
        result = cnThisValue(context, line, column);
    } else if (source.kind == "SuperExpression") {
        result = cnSuperValue(context, line, column);
    } else if (source.kind == "CharacterLiteral") {
        result.reset(new Expr(Expr::Num, cnCharacterValue(source.value, line, column)));
    } else if (source.kind == "Binary") {
        if (source.children.size() != 2) throw Error(loc(line, column, "invalid binary expression"));
        // Validate literal escapes before operand-type diagnostics so an
        // invalid string is never hidden by an unrelated binary mismatch.
        cnValidateStringLiterals(source.children[0]);
        cnValidateStringLiterals(source.children[1]);
        const bool orderedStringComparison = source.value == "<" || source.value == "<=" ||
            source.value == ">" || source.value == ">=";
        if (orderedStringComparison && context) {
            const Ty leftType = cnExpressionType(source.children[0], *context);
            const Ty rightType = cnExpressionType(source.children[1], *context);
            if (leftType.isString || rightType.isString) {
                if (!(leftType.isString && rightType.isString))
                    throw Error(loc(line, column, "string ordering requires two string operands"));
                if (!strings)
                    throw Error(loc(line, column, "string ordering has no runtime context"));
                strings->usesStringOrder = true;
                Expr::Kind kind;
                if (source.value == "<") kind = Expr::Lt;
                else if (source.value == "<=") kind = Expr::Le;
                else if (source.value == ">") kind = Expr::Gt;
                else kind = Expr::Ge;
                E call(new Expr(Expr::Call));
                call->name = "__aster_cn_str_order";
                call->line = line;
                call->col = column;
                for (const auto& child : source.children) {
                    E argument(new Expr(Expr::Cast));
                    argument->ty = tyPtrToElem(Ty::U8);
                    argument->a = cnExpressionToAster(child, strings, context);
                    argument->line = child.line;
                    argument->col = child.column;
                    call->args.push_back(std::move(argument));
                }
                E comparison(new Expr(kind));
                comparison->a = std::move(call);
                comparison->b.reset(new Expr(Expr::Num, 0));
                comparison->line = line;
                comparison->col = column;
                return comparison;
            }
        }
        if (source.value == "+" && context) {
            const Ty leftType = cnExpressionType(source.children[0], *context);
            const Ty rightType = cnExpressionType(source.children[1], *context);
            if (leftType.isString || rightType.isString) {
                if (!(leftType.isString && rightType.isString))
                    throw Error(loc(line, column, "string concatenation requires two string operands"));
                if (!strings)
                    throw Error(loc(line, column, "string concatenation has no runtime context"));
                strings->usesConcat = true;
                E call(new Expr(Expr::Call));
                call->name = "__aster_cn_str_concat";
                call->line = line;
                call->col = column;
                for (const auto& child : source.children) {
                    E argument(new Expr(Expr::Cast));
                    argument->ty = tyPtrToElem(Ty::U8);
                    argument->a = cnExpressionToAster(child, strings, context);
                    argument->line = child.line;
                    argument->col = child.column;
                    call->args.push_back(std::move(argument));
                }
                result.reset(new Expr(Expr::Cast));
                result->ty = Ty::string();
                result->a = std::move(call);
                result->line = line;
                result->col = column;
                return result;
            }
        }
        Expr::Kind kind;
        if (source.value == "+") kind = Expr::Add;
        else if (source.value == "-") kind = Expr::Sub;
        else if (source.value == "*") kind = Expr::Mul;
        else if (source.value == "/") kind = Expr::Div;
        else if (source.value == "%") kind = Expr::Mod;
        else if (source.value == "<<") kind = Expr::Shl;
        else if (source.value == ">>") kind = Expr::Shr;
        else if (source.value == "&") kind = Expr::BitAnd;
        else if (source.value == "|") kind = Expr::BitOr;
        else if (source.value == "^") kind = Expr::BitXor;
        else if (source.value == "==") kind = Expr::Eq;
        else if (source.value == "!=") kind = Expr::Ne;
        else if (source.value == "<") kind = Expr::Lt;
        else if (source.value == "<=") kind = Expr::Le;
        else if (source.value == ">") kind = Expr::Gt;
        else if (source.value == ">=") kind = Expr::Ge;
        else if (source.value == "&&") kind = Expr::And;
        else if (source.value == "||") kind = Expr::Or;
        else throw Error(loc(line, column, "operator '" + source.value + "' is not supported by the current compiler backend"));
        result.reset(new Expr(kind));
        result->a = cnExpressionToAster(source.children[0], strings, context);
        result->b = cnExpressionToAster(source.children[1], strings, context);
    } else if (source.kind == "Unary") {
        if (source.children.size() != 1) throw Error(loc(line, column, "invalid unary expression"));
        Expr::Kind kind;
        if (source.value == "-") kind = Expr::Neg;
        else if (source.value == "!") kind = Expr::Not;
        else if (source.value == "~") kind = Expr::BitNot;
        else if (source.value == "&") kind = Expr::AddrOf;
        else if (source.value == "*") kind = Expr::Deref;
        else throw Error(loc(line, column, "unary operator '" + source.value + "' is not supported"));
        result.reset(new Expr(kind));
        result->a = cnExpressionToAster(source.children[0], strings, context);
    } else if (source.kind == "Call") {
        // D-3 (i): `sizeof(Type)` (the mainline type form, Expr::SizeOf,
        // i32). The parser leaves it as a plain call to `sizeof` with a
        // single Identifier/TypeName argument naming a type; the shared
        // Sema/codegen fold the SizeOf node. The expression form
        // `sizeof(variable)` is not implemented: it falls through to the
        // generic call below and fails as an unknown function.
        if (!source.children.empty() &&
            source.children.front().kind == "Identifier" &&
            source.children.front().value == "sizeof" &&
            source.children.size() == 2 &&
            (source.children[1].kind == "Identifier" ||
             source.children[1].kind == "TypeName")) {
            const aster_cn::Expression& typeArg = source.children[1];
            Ty type;
            try {
                type = cnBackendType(typeArg.value, typeArg.line, typeArg.column);
            } catch (const Error&) {
                throw Error(loc(line, column,
                                "sizeof() requires a type name (the sizeof(variable) form is not supported by the bilingual frontend)"));
            }
            result.reset(new Expr(Expr::SizeOf));
            result->ty = type;
            // The mainline folds the type form at parse time into `n`
            // (constExprType answers it); without this the node folds to 0.
            result->n = sizeofTypeValue(type, {});
            result->line = line;
            result->col = column;
            return result;
        }
        if (context) {
            E closureCall = cnClosureCallToAster(source, strings, context);
            if (closureCall) return closureCall;
            FuncSig functionSignature;
            if (cnFunctionValueSignature(source.children.front(), *context,
                                         functionSignature) &&
                (source.children.front().kind == "Member" ||
                 source.children.front().kind == "Index")) {
                const auto& member = source.children.front();
                if (member.kind == "Member" && cnIsClassQualifier(member.children[0], *context)) {
                    const CnStaticClassFieldInfo* staticField = cnFindClassStaticField(
                        g_cnClassIndex.at(member.children[0].value), member.children[1].value);
                    if (staticField && staticField->isFunc && staticField->arrayLength == 0) {
                        E call(new Expr(Expr::Call));
                        call->name = staticField->globalName;
                        for (size_t index = 1; index < source.children.size(); ++index)
                            call->args.push_back(cnExpressionToAsterAs(
                                source.children[index], functionSignature.params[index - 1],
                                strings, context));
                        call->line = line;
                        call->col = column;
                        return call;
                    }
                }
                E call(new Expr(Expr::FieldCall));
                call->a = cnExpressionToAster(member, strings, context);
                for (size_t index = 1; index < source.children.size(); ++index)
                    call->args.push_back(cnExpressionToAsterAs(source.children[index],
                        functionSignature.params[index - 1], strings, context));
                call->line = line;
                call->col = column;
                return call;
            }
        }
        // v0.23.82-dev [c10]: a call on a call's result — `取回调二()(41, 42)`.
        // The callee lowers first (it is itself a call, a field call, or a
        // call through a variable), then the outer call is built with `a`
        // the lowered callee and `name` empty, the shape the classic parser
        // builds and Sema's new branch checks. The arguments lower against
        // the callee's returned signature, the way the Member/Index arm
        // above lowers against the field's; the arity is checked here too,
        // because this branch runs where the gate below used to refuse and
        // nothing upstream guarantees the count fits the signature.
        if (context && source.children.front().kind == "Call") {
            FuncSig calleeSignature;
            if (!cnFunctionValueSignature(source.children.front(), *context, calleeSignature))
                throw Error(loc(line, column, "only direct function calls are supported by the current compiler backend"));
            const size_t actual = source.children.size() - 1;
            if (actual != calleeSignature.params.size())
                throw Error(loc(line, column,
                                "function pointer expects " +
                                std::to_string(calleeSignature.params.size()) +
                                " argument(s), got " + std::to_string(actual)));
            E call(new Expr(Expr::Call));
            call->a = cnExpressionToAster(source.children.front(), strings, context);
            for (size_t index = 1; index < source.children.size(); ++index)
                call->args.push_back(cnExpressionToAsterAs(source.children[index],
                    calleeSignature.params[index - 1], strings, context));
            call->line = line;
            call->col = column;
            return call;
        }
        if (source.children.empty() || (source.children.front().kind != "Identifier" &&
                                        source.children.front().kind != "TypeName" &&
                                        source.children.front().kind != "Member" &&
                                        source.children.front().kind != "Index"))
            throw Error(loc(line, column, "only direct function calls are supported by the current compiler backend"));
        if (source.children.front().kind == "Member") {
            const auto& member = source.children.front();
            if (!context)
                throw Error(loc(line, column, "class method calls require a lowering context"));
            if (member.children.size() != 2 || member.children[1].kind != "Identifier")
                throw Error(loc(line, column, "invalid class method call"));
            const bool classQualified = cnIsClassQualifier(member.children[0], *context);
            const Ty receiver = classQualified
                ? Ty::ptrTo(g_cnClassIndex.at(member.children[0].value))
                : cnExpressionType(member.children[0], *context);
            if (!classQualified && tyIsStruct(receiver) &&
                g_cnInterfaceNames.count(structOf(receiver.sid).name)) {
                const std::string& interfaceName = structOf(receiver.sid).name;
                const auto interfaceMethods = g_cnInterfaceMethods.find(interfaceName);
                if (interfaceMethods == g_cnInterfaceMethods.end())
                    throw Error(loc(line, column, "unknown interface: " + interfaceName));
                const auto interfaceMethod = interfaceMethods->second.find(member.children[1].value);
                if (interfaceMethod == interfaceMethods->second.end())
                    throw Error(loc(line, column, "unknown interface method: " + member.children[1].value));
                if (!g_cnInterfaceVtableIndex.count(interfaceName))
                    throw Error(loc(line, column,
                                    "interface method table is unavailable for " + interfaceName));
                cnRequireMethodArity(interfaceMethod->second, source, member.children[1].value);
                if (member.children[0].kind != "Identifier" ||
                    member.children[0].value.rfind(
                        "__aster_cn_interface_receiver_", 0) != 0)
                    throw Error(loc(member.children[0].line, member.children[0].column,
                                    "interface receiver must be materialized before dispatch"));
                E interfaceValue = cnExpressionToAster(member.children[0], strings, context);
                E objectField(new Expr(Expr::Field));
                objectField->a = std::move(interfaceValue);
                objectField->name = "__aster_cn_object";
                E tableField(new Expr(Expr::Field));
                tableField->a.reset(new Expr(Expr::Cast));
                tableField->a->ty = Ty::ptrTo(g_cnInterfaceVtableIndex.at(interfaceName));
                tableField->a->a.reset(new Expr(Expr::Field));
                tableField->a->a->name = "__aster_cn_vtable";
                tableField->a->a->a = cnExpressionToAster(member.children[0], strings, context);
                tableField->name = cnInterfaceMethodFieldName(member.children[1].value);
                result.reset(new Expr(Expr::FieldCall));
                result->a = std::move(tableField);
                result->args.push_back(std::move(objectField));
                for (size_t i = 1; i < source.children.size(); ++i) {
                    const Ty expected = interfaceMethod->second.parameterTypes[i - 1];
                    result->args.push_back(cnExpressionToAsterAs(source.children[i], expected,
                                                                  strings, context,
                                                                  &interfaceMethod->second.parameterDims[i - 1]));
                }
                result->line = line;
                result->col = column;
                return result;
            }
            if (!tyIsPtrToStruct(receiver) || !g_cnClassIndex.count(structOf(receiver.sid).name))
                throw Error(loc(line, column, "member calls require a class object"));
            const CnClassMethodInfo* method = cnFindClassMethod(receiver.sid, member.children[1].value);
            if (!method)
                throw Error(loc(line, column, "unknown class method: " + member.children[1].value));
            cnRequireMethodCall(*method, classQualified, context,
                                member.children[1].value, line, column);
            cnRequireMethodArity(*method, source, member.children[1].value);
            const bool directMethod = method->isStatic || method->isConstructor ||
                member.children[0].kind == "SuperExpression";
            if (!directMethod) {
                E receiverForTable = cnExpressionToAster(member.children[0], strings, context);
                E vptr(new Expr(Expr::Field));
                vptr->a = std::move(receiverForTable);
                vptr->name = "__aster_cn_vptr";
                E table(new Expr(Expr::Cast));
                table->ty = Ty::ptrTo(g_cnClassVtableIndex.at(receiver.sid));
                table->a = std::move(vptr);
                E slot(new Expr(Expr::Field));
                slot->a = std::move(table);
                slot->name = cnClassVtableMethodFieldName(member.children[1].value);
                result.reset(new Expr(Expr::FieldCall));
                result->a = std::move(slot);
                E receiverValue = cnExpressionToAster(member.children[0], strings, context);
                E genericReceiver(new Expr(Expr::Cast));
                genericReceiver->ty = Ty::Ptr;
                genericReceiver->a = std::move(receiverValue);
                result->args.push_back(std::move(genericReceiver));
            } else {
                result.reset(new Expr(Expr::Call));
                result->name = method->functionName;
                if (!method->isStatic) {
                    E receiverValue = cnExpressionToAster(member.children[0], strings, context);
                    if (method->ownerClassId != receiver.sid) {
                        E baseValue(new Expr(Expr::Cast));
                        baseValue->ty = Ty::ptrTo(method->ownerClassId);
                        baseValue->a = std::move(receiverValue);
                        baseValue->line = member.children[0].line;
                        baseValue->col = member.children[0].column;
                        receiverValue = std::move(baseValue);
                    }
                    result->args.push_back(std::move(receiverValue));
                }
            }
            for (size_t i = 1; i < source.children.size(); ++i) {
                const Ty expected = method->parameterTypes[i - 1];
                result->args.push_back(cnExpressionToAsterAs(source.children[i], expected,
                                                              strings, context,
                                                              &method->parameterDims[i - 1]));
            }
            result->line = line;
            result->col = column;
            return result;
        }
        if (source.children.front().kind == "Identifier") {
            const auto classIt = g_cnClassIndex.find(source.children.front().value);
            if (classIt != g_cnClassIndex.end()) {
                if (!strings)
                    throw Error(loc(line, column, "class construction has no lowering context"));
                const CnClassMethodInfo* constructor = cnFindClassConstructor(classIt->second);
                cnRequireConstructorAccess(constructor, classIt->second, context,
                                           line, column);
                const size_t actual = source.children.size() - 1;
                const size_t expected = constructor ? constructor->parameterTypes.size() : 0;
                if (actual != expected)
                    throw Error(loc(line, column,
                                    "class constructor for '" + source.children.front().value +
                                    "' expects " + std::to_string(expected) +
                                    " argument(s), got " + std::to_string(actual)));
                strings->classConstructors.insert(classIt->second);
                result.reset(new Expr(Expr::Call));
                result->name = cnClassConstructorName(classIt->second);
                result->line = line;
                result->col = column;
                if (constructor) {
                    for (size_t index = 1; index < source.children.size(); ++index)
                        result->args.push_back(cnExpressionToAsterAs(
                            source.children[index], constructor->parameterTypes[index - 1],
                            strings, context,
                            &constructor->parameterDims[index - 1]));
                }
                return result;
            }
        }
        if (source.children.front().kind == "TypeName") {
            const std::string& targetName = source.children.front().value;
            const auto classIt = g_cnClassIndex.find(targetName);
            if (classIt != g_cnClassIndex.end()) {
                if (!strings)
                    throw Error(loc(line, column, "class construction has no lowering context"));
                const CnClassMethodInfo* constructor = cnFindClassConstructor(classIt->second);
                cnRequireConstructorAccess(constructor, classIt->second, context,
                                           line, column);
                const size_t actual = source.children.size() - 1;
                const size_t expected = constructor ? constructor->parameterTypes.size() : 0;
                if (actual != expected)
                    throw Error(loc(line, column,
                                    "class constructor for '" + targetName +
                                    "' expects " + std::to_string(expected) +
                                    " argument(s), got " + std::to_string(actual)));
                strings->classConstructors.insert(classIt->second);
                result.reset(new Expr(Expr::Call));
                result->name = cnClassConstructorName(classIt->second);
                result->line = line;
                result->col = column;
                if (constructor) {
                    for (size_t index = 1; index < source.children.size(); ++index)
                        result->args.push_back(cnExpressionToAsterAs(
                            source.children[index], constructor->parameterTypes[index - 1],
                            strings, context,
                            &constructor->parameterDims[index - 1]));
                }
                return result;
            }
            if (source.children.size() != 2)
                throw Error(loc(line, column, "a type cast requires exactly one argument"));
            Ty target = cnBackendType(targetName, line, column);
            if (target == Ty::Void)
                throw Error(loc(line, column, "void cannot be used as a cast target"));
            if (targetName == "string" && context && strings) {
                const Ty sourceType = cnExpressionType(source.children[1], *context);
                if (cnIsStringView(sourceType)) {
                    strings->usesStringFromView = true;
                    E call(new Expr(Expr::Call));
                    call->name = "__aster_cn_string_from_view";
                    call->line = line;
                    call->col = column;
                    call->args.push_back(cnExpressionToAster(source.children[1], strings, context));
                    result.reset(new Expr(Expr::Cast));
                    result->ty = target;
                    result->a = std::move(call);
                    result->line = line;
                    result->col = column;
                    return result;
                }
            }
            if (targetName == "string_view") {
                if (!context || !strings)
                    throw Error(loc(line, column, "string_view conversion has no lowering context"));
                const Ty sourceType = cnExpressionType(source.children[1], *context);
                if (!sourceType.isString)
                    throw Error(loc(source.children[1].line, source.children[1].column,
                                    "string_view conversion requires a string operand"));
                strings->usesStringView = true;
                E call(new Expr(Expr::Call));
                call->name = "__aster_cn_str_view";
                call->line = line;
                call->col = column;
                E argument(new Expr(Expr::Cast));
                argument->ty = tyPtrToElem(Ty::U8);
                argument->a = cnExpressionToAster(source.children[1], strings, context);
                argument->line = source.children[1].line;
                argument->col = source.children[1].column;
                call->args.push_back(std::move(argument));
                return call;
            }
            result.reset(new Expr(Expr::Cast));
            result->ty = target;
            result->a = cnExpressionToAster(source.children[1], strings, context);
            result->line = line;
            result->col = column;
            return result;
        }
        result.reset(new Expr(Expr::Call));
        const std::string sourceName = source.children.front().value;
        if (source.children.front().kind == "Identifier")
            cnRequireTopLevelMethodAccess(sourceName, context, line, column);
        result->name = sourceName;
        FuncSig valueSignature;
        const bool hasValueSignature = context &&
            cnFunctionValueSignature(source.children.front(), *context, valueSignature);
        for (size_t i = 1; i < source.children.size(); ++i) {
            Ty expected;
            const std::vector<uint32_t>* expectedDimensions = nullptr;
            if (cnExpectedCallParameterType(context, result->name, i - 1, expected,
                                             &expectedDimensions))
                result->args.push_back(cnExpressionToAsterAs(source.children[i], expected,
                                                              strings, context,
                                                              expectedDimensions));
            else if (hasValueSignature && i - 1 < valueSignature.params.size())
                result->args.push_back(cnExpressionToAsterAs(source.children[i],
                    valueSignature.params[i - 1], strings, context));
            else
                result->args.push_back(cnExpressionToAster(source.children[i], strings, context));
        }
        // A function-pointer global is called through its object symbol, while
        // a top-level method is called through its function symbol. External
        // globals use the same source-to-ABI mapping as identifier loads.
        // C-IMP-4 (§3.6): both mappings mangle a non-ASCII source name to its
        // `__aster_cn_<hex>` ABI symbol — except when the callee is a local
        // function value, which is called indirectly through its slot and
        // keeps the source spelling.
        result->name = cnIsLocalFunctionValue(context, sourceName)
            ? sourceName
            : (g_cnExternalGlobalNames.count(sourceName)
                   ? cnGlobalSymbolName(sourceName) : cnFunctionSymbolName(sourceName));
        // C-IMP-4 (§3.6): keep the source spelling alongside the ABI symbol
        // so diagnostics name the function the user wrote.
        result->sourceName = sourceName;
    } else if (source.kind == "Index") {
        if (source.children.size() != 2)
            throw Error(loc(line, column, "invalid array index expression"));
        if (!context)
            throw Error(loc(line, column, "array index expression has no type context"));
        (void)cnExpressionType(source, *context);
        result.reset(new Expr(Expr::Index));
        if (source.children[0].kind == "Identifier") {
            E captured = cnClosureCapturedValue(*context, source.children[0].value,
                                                source.children[0].line,
                                                source.children[0].column);
            if (captured) {
                // A captured fixed-size array lives inline in the closure
                // environment. Keep the array base as a Field expression so
                // the existing struct-array address and bounds paths handle
                // both reads and writes.
                result->a = std::move(captured);
                result->b = cnExpressionToAster(source.children[1], strings, context);
            } else {
                result->name = source.children[0].value;
                // C-IMP-4 (§3.6): same rule as identifier loads — a top-level
                // global array is indexed through its ABI symbol, a shadowing
                // local array keeps the source spelling.
                if (cnIsUnshadowedTopLevelGlobal(context, result->name))
                    result->name = cnGlobalSymbolName(result->name);
                result->a = cnExpressionToAster(source.children[1], strings, context);
            }
        } else if (source.children[0].kind == "Member") {
            const auto& array = source.children[0];
            if (array.children.size() == 2 &&
                cnIsClassQualifier(array.children[0], *context)) {
                const CnStaticClassFieldInfo* field = cnFindClassStaticField(
                    g_cnClassIndex.at(array.children[0].value), array.children[1].value);
                if (!field || field->arrayLength == 0)
                    throw Error(loc(line, column, "static field is not an array"));
                result->name = field->globalName;
                result->a = cnExpressionToAster(source.children[1], strings, context);
            } else {
                result->a = cnExpressionToAster(source.children[0], strings, context);
                result->b = cnExpressionToAster(source.children[1], strings, context);
            }
        } else {
            throw Error(loc(line, column, "array indexing currently requires a named array or structure field"));
        }
    } else if (source.kind == "ArrayLiteral") {
        throw Error(loc(line, column, "array literals are only supported as local variable initializers"));
    } else if (source.kind == "StructLiteral") {
        const Ty literalType = cnBackendType(source.value, line, column);
        if (cnIsStringView(literalType))
            throw Error(loc(line, column,
                            "string_view values must come from an explicit string conversion or a function return"));
        result.reset(new Expr(Expr::StructLit));
        result->name = source.value;
        const StructDef& definition = structOf(literalType.sid);
        const size_t expectedFields = definition.isUnion ? 1u : definition.fields.size();
        if (source.children.size() != expectedFields)
            throw Error(loc(line, column, "struct literal for '" + source.value + "' has " +
                                   std::to_string(source.children.size()) +
                                   " values but the struct has " +
                                   std::to_string(expectedFields) + " fields"));
        for (size_t index = 0; index < source.children.size(); ++index) {
            if (definition.isUnion)
                result->args.push_back(cnExpressionToAster(source.children[index], strings, context));
            else
                result->args.push_back(cnExpressionToAsterAs(source.children[index],
                    definition.fields[index].ty, strings, context));
        }
    } else if (source.kind == "StringLiteral") {
        if (!strings || !strings->globals)
            throw Error(loc(line, column, "string literal lowering has no global storage context"));
        Global global;
        global.name = "__aster_string_" + std::to_string(strings->next++);
        global.isString = true;
        global.align = 1;
        global.rawData = cnStringValue(source.value, line, column);
        strings->globals->push_back(std::move(global));
        result.reset(new Expr(Expr::String));
        result->name = strings->globals->back().name;
        result->isStringValue = true;
    } else if (source.kind == "Embed") {
        // B-P2: `@embed("path"[, align])` — the address of the file's
        // bytes. The blob global is minted by cnEmbedFile (deduped per
        // resolved path, namespaced per owning file); the lowered node
        // is the mainline Expr::Embed holding that symbol, so the shared
        // codegen emits the rodata address exactly as for a literal.
        if (!strings || !strings->globals)
            throw Error(loc(line, column, "embed lowering has no global storage context"));
        if (source.children.size() > 1)
            throw Error(loc(line, column, "invalid embed expression"));
        uint64_t align = 1;
        if (!source.children.empty()) {
            Expr::LitSuffix suffix = Expr::LSNone;
            const aster_cn::Expression& alignment = source.children[0];
            align = cnIntegerValue(alignment.value, suffix, alignment.line, alignment.column);
            if (align == 0 || (align & (align - 1)) != 0)
                throw Error(loc(alignment.line, alignment.column,
                                "embedded alignment must be a power of two"));
            if (align > 4096)
                throw Error(loc(alignment.line, alignment.column,
                                "embedded alignment must not exceed 4096 bytes"));
        }
        const std::string path = cnEmbedPath(source.value, line, column);
        const CnEmbedEntry entry = cnEmbedFile(*strings, path,
                                                cnEmbedOwnerFile(source, context, strings),
                                                line, column, align);
        result.reset(new Expr(Expr::Embed));
        result->name = entry.symbol;
    } else if (source.kind == "EmbedLen") {
        // B-P2: `@embed_len("path")` folds to the byte count here, so it
        // is a literal everywhere downstream: a global initializer, an
        // array bound, a return value. The blob itself is still minted
        // (as the mainline does), so the bytes are in the object if
        // anything else embeds the same file.
        if (!strings || !strings->globals)
            throw Error(loc(line, column, "embed_len lowering has no global storage context"));
        if (!source.children.empty())
            throw Error(loc(line, column, "embed_len takes no alignment argument"));
        const std::string path = cnEmbedPath(source.value, line, column);
        const CnEmbedEntry entry = cnEmbedFile(*strings, path,
                                                cnEmbedOwnerFile(source, context, strings),
                                                line, column, 1);
        if (entry.size > 0x7fffffffULL)
            throw Error("embedded file is too large to measure: " + path);
        result.reset(new Expr(Expr::Num, entry.size));
    } else if (source.kind == "Member") {
        if (source.children.size() != 2 || source.children[1].kind != "Identifier")
            throw Error(loc(line, column, "invalid member expression"));
        if (!context)
            throw Error(loc(line, column, "member expression has no type context"));
        (void)cnExpressionType(source, *context);
        if (cnIsClassQualifier(source.children[0], *context)) {
            const CnStaticClassFieldInfo* field = cnFindClassStaticField(
                g_cnClassIndex.at(source.children[0].value), source.children[1].value);
            if (!field)
                throw Error(loc(line, column, "unknown static class field: " +
                                               source.children[1].value));
            result.reset(new Expr(Expr::Var));
            result->name = field->globalName;
            result->line = line;
            result->col = column;
            return result;
        }
        const Ty baseType = cnExpressionType(source.children[0], *context);
        // Phase 2: record the (type, field) this TU touches. The base
        // type is a struct value or a pointer to one; anything else (a
        // string_view is a struct too) records under its struct name, and
        // a type the decl index never sees simply never resolves.
        if (tyIsStruct(baseType) || tyIsPtrToStruct(baseType))
            g_cnEmittedFieldAccesses.insert(structOf(baseType.sid).name + "." +
                cnCanonicalFieldName(baseType, source.children[1].value,
                                     cnSourceIsEnglish(context)));
        result.reset(new Expr(Expr::Field));
        result->a = cnExpressionToAster(source.children[0], strings, context);
        result->name = cnCanonicalFieldName(baseType, source.children[1].value,
                                            cnSourceIsEnglish(context));
    } else if (source.kind == "Conditional") {
        // P1-5: ternary `条件 ? 值1 : 值2` lowers to the mainline Cond
        // node (a = condition, b = then-arm, args[0] = else-arm), so the
        // shared Sema/Codegen rules for `?:` apply unchanged.
        if (source.children.size() != 3)
            throw Error(loc(line, column, "invalid conditional expression"));
        result.reset(new Expr(Expr::Cond));
        result->a = cnExpressionToAster(source.children[0], strings, context);
        result->b = cnExpressionToAster(source.children[1], strings, context);
        result->args.push_back(cnExpressionToAster(source.children[2], strings, context));
    } else if (source.kind == "ClosureExpression") {
        if (!context)
            throw Error(loc(line, column, "closure expression has no semantic context"));
        result = cnClosureExpressionToAster(source, strings, context);
    } else {
        throw Error(loc(line, column, "expression '" + source.kind + "' is not supported by the current compiler backend"));
    }
    result->line = line;
    result->col = column;
    if (result->line == 0 && !source.children.empty()) {
        result->line = source.children.front().line;
        result->col = source.children.front().column;
    }
    return result;
}


// C-IMP-4 (§3.6): a lowered reference names a top-level global's ABI symbol
// only when no local binding claims the name — a local or parameter shadows
// the global and keeps the source spelling (a captured name is owned by the
// closure machinery, never mangled here). With no lowering context there is
// no scope to shadow, so the global tables alone decide.
static bool cnIsUnshadowedTopLevelGlobal(const CnLoweringContext* context,
                                         const std::string& name) {
    if (context) {
        CnBinding local;
        if (context->findLocalBinding(name, local)) return false;
        if (context->closureCaptureFields.count(name)) return false;
    }
    return g_cnExternalGlobalNames.count(name) != 0 || g_cnTopLevelGlobals.count(name) != 0;
}

// C-IMP-4 (§3.6): a bare top-level method name in value position is the
// function's address, so it is named through its ABI symbol (mangled when
// the source name is non-ASCII) — that is the spelling Sema's `arities`
// knows. A local or parameter of the same name shadows the method and
// keeps the source spelling.
static bool cnIsUnshadowedTopLevelMethod(const CnLoweringContext* context,
                                         const std::string& name) {
    if (context) {
        CnBinding local;
        if (context->findLocalBinding(name, local)) return false;
        if (context->closureCaptureFields.count(name)) return false;
    }
    return g_cnFunctionSignatures.count(name) != 0;
}

// C-IMP-4 (§3.6): a call whose callee is a local function value goes
// indirectly through its slot, so the callee keeps the source spelling;
// anything else is a top-level method or function-pointer global and is
// named through its ABI symbol.
static bool cnIsLocalFunctionValue(const CnLoweringContext* context,
                                   const std::string& name) {
    if (!context) return false;
    if (context->closureCaptureFields.count(name)) return true;
    CnBinding local;
    return context->findLocalBinding(name, local) && local.isFunc;
}

// B-P2: the file that wrote an `@embed` expression (see the forward
// declaration above cnExpressionToAster).
static std::string cnEmbedOwnerFile(const aster_cn::Expression& source,
                                    const CnLoweringContext* context,
                                    CnStringPool* strings) {
    if (!source.sourceFile.empty()) return source.sourceFile;
    if (context && !context->sourceFile.empty()) return context->sourceFile;
    if (strings && !strings->fallbackSourceFile.empty()) return strings->fallbackSourceFile;
    return std::string();
}

static bool cnExpectedCallParameterType(const CnLoweringContext* context,
                                        const std::string& name, size_t index, Ty& type,
                                        const std::vector<uint32_t>** dimensions) {
    if (!context || !context->methodSignatures) return false;
    const auto found = context->methodSignatures->find(name);
    if (found == context->methodSignatures->end() || index >= found->second.parameterTypes.size())
        return false;
    type = found->second.parameterTypes[index];
    if (dimensions) *dimensions = &found->second.parameterDims[index];
    return true;
}

static std::vector<Stmt> cnStatementsToAster(
    const std::vector<aster_cn::Statement>& source, CnLoweringContext& context);

static E cnClosureCapturedValue(const CnLoweringContext& context,
                                const std::string& name,
                                unsigned line, unsigned column) {
    const auto field = context.closureCaptureFields.find(name);
    if (field == context.closureCaptureFields.end()) return {};
    if (name != "this") {
        CnBinding binding;
        if (!context.findLocalBinding(name, binding) || !binding.isClosureCapture) return {};
    }
    E environment(new Expr(Expr::Var));
    environment->name = context.closureEnvName;
    environment->line = line;
    environment->col = column;
    E typedEnvironment(new Expr(Expr::Cast));
    typedEnvironment->ty = context.closureEnvType;
    typedEnvironment->a = std::move(environment);
    typedEnvironment->line = line;
    typedEnvironment->col = column;
    E value(new Expr(Expr::Field));
    value->a = std::move(typedEnvironment);
    value->name = field->second;
    value->line = line;
    value->col = column;
    return value;
}

static E cnClosureCapturedArrayAddress(const CnLoweringContext& context,
                                       const std::string& name,
                                       unsigned line, unsigned column) {
    CnBinding binding;
    if (!context.findLocalBinding(name, binding) || !binding.isClosureCapture ||
        !binding.isArray) return {};
    E address(new Expr(Expr::AddrOf));
    address->a = cnClosureCapturedValue(context, name, line, column);
    address->line = line;
    address->col = column;
    return address;
}

static Ty cnClosureExpressionType(const aster_cn::Expression& source) {
    if (!source.closure)
        throw Error(loc(source.line, source.column, "invalid closure expression AST"));
    std::vector<Ty> parameters;
    parameters.reserve(source.closure->parameters.size());
    for (const auto& parameter : source.closure->parameters) {
        if (!parameter.arrayDimensions.empty())
            throw Error(loc(source.line, source.column,
                            "array parameters are not supported in closures"));
        const Ty type = cnBackendType(parameter.typeName, source.line, source.column);
        if (type == Ty::Void)
            throw Error(loc(source.line, source.column,
                            "void cannot be used as a closure parameter type"));
        parameters.push_back(type);
    }
    const Ty returnType = cnBackendType(source.closure->returnType,
                                        source.line, source.column);
    return cnClosureType(parameters, returnType, source.line, source.column);
}

static E cnClosureCallToAster(const aster_cn::Expression& source,
                              CnStringPool* strings,
                              const CnLoweringContext* context) {
    if (!context || source.children.empty()) return {};
    const auto& calleeSource = source.children.front();
    Ty calleeType;
    if (!cnClosureValueType(calleeSource, *context, calleeType)) return {};
    const auto closure = g_cnClosureTypes.find(calleeType.sid);
    if (closure == g_cnClosureTypes.end()) return {};
    const size_t actual = source.children.size() - 1;
    if (actual != closure->second.parameters.size())
        throw Error(loc(source.line, source.column,
                        "closure expects " + std::to_string(closure->second.parameters.size()) +
                        " argument(s), got " + std::to_string(actual)));

    E code(new Expr(Expr::Field));
    code->a = cnExpressionToAster(calleeSource, strings, context);
    code->name = "__code";
    code->line = source.line;
    code->col = source.column;

    E call(new Expr(Expr::FieldCall));
    call->a = std::move(code);
    E environment(new Expr(Expr::Field));
    environment->a = cnExpressionToAster(calleeSource, strings, context);
    environment->name = "__env";
    environment->line = source.line;
    environment->col = source.column;
    call->args.push_back(std::move(environment));
    for (size_t index = 1; index < source.children.size(); ++index)
        call->args.push_back(cnExpressionToAsterAs(source.children[index],
            closure->second.parameters[index - 1], strings, context));
    call->line = source.line;
    call->col = source.column;
    return call;
}

static E cnClosureExpressionToAster(const aster_cn::Expression& source,
                                    CnStringPool* strings,
                                    const CnLoweringContext* context) {
    if (!context || !strings || !strings->functions)
        throw Error(loc(source.line, source.column,
                        "closure lowering has no function storage context"));
    cnValidateClosureCaptures(source, *context);
    const Ty closureType = cnClosureExpressionType(source);
    const CnClosureTypeInfo& closure = g_cnClosureTypes.at(closureType.sid);
    if (context->validatingClosureBody) {
        E placeholder(new Expr(Expr::StructLit));
        placeholder->name = structOf(closureType.sid).name;
        placeholder->args.push_back(E(new Expr(Expr::Num, 0)));
        placeholder->args.push_back(E(new Expr(Expr::Num, 0)));
        placeholder->line = source.line;
        placeholder->col = source.column;
        return placeholder;
    }

    Ty environmentType = Ty::Void;
    std::map<std::string, std::string> captureFields;
    std::map<std::string, CnBinding> captureBindings;
    int environmentSid = -1;
    std::string factoryName;
    if (!source.closure->captures.empty()) {
        StructDef environment;
        do {
            environment.name = "__aster_cn_closure_env_" + std::to_string(strings->nextClosure++);
        } while (g_structIndex.count(environment.name) || g_enumIndex.count(environment.name) ||
                 g_cnReservedSourceNames.count(environment.name));
        for (const std::string& capture : source.closure->captures) {
            CnBinding binding;
            Ty type;
            if (capture == "this") {
                if (context->thisType == Ty::Void)
                    throw Error(loc(source.line, source.column,
                                    "this can only be captured inside an instance method"));
                type = context->thisType;
                binding = CnBinding{type, false, 0};
            } else {
                if (!context->findLocalBinding(capture, binding))
                    throw Error(loc(source.line, source.column,
                                    "unknown closure capture: " + capture));
                type = binding.type;
            }
            if (type == Ty::Void)
                throw Error(loc(source.line, source.column,
                                "closure capture has no storable type: " + capture));
            const std::string fieldName = "__capture_" + std::to_string(captureFields.size());
            StructField field;
            field.name = fieldName;
            field.ty = type;
            if (capture != "this" && binding.isArray) {
                field.len = binding.arrayLength;
                field.dims.push_back(binding.arrayLength);
            }
            field.isString = type.isString;
            environment.fields.push_back(std::move(field));
            captureFields.emplace(capture, fieldName);
            captureBindings.emplace(capture, binding);
        }
        environmentSid = static_cast<int>(g_structs.size());
        Token token{TK::Ident, environment.name, source.line, source.column};
        layoutStruct(environment, token);
        g_structs.push_back(std::move(environment));
        g_structIndex.emplace(g_structs.back().name, environmentSid);
        environmentType = Ty::ptrTo(environmentSid);
        strings->usesClosureEnv = true;
    }

    std::string functionName;
    do {
        functionName = "__aster_cn_closure_" + std::to_string(strings->nextClosure++);
    } while (g_cnReservedSourceNames.count(functionName) ||
             (context->methodReturns && context->methodReturns->count(functionName)));

    Function function;
    function.name = functionName;
    function.sourceFile = context && !context->sourceFile.empty() ? context->sourceFile : std::string();
    function.line = source.line;
    function.col = source.column;
    function.retType = closure.returnType;
    function.returnPtr = function.retType.k == Ty::Ptr;
    function.returnBool = function.retType == Ty::Bool;
    function.returnIsFunc = cnReturnFunctionSignature(source.closure->returnType, function.retType,
                                                      source.line, source.column,
                                                      function.returnFuncSig);
    function.returnReturnIsFunc = cnVariableReturnFunctionSignature(source.closure->returnType, function.retType,
                                                                    source.line, source.column,
                                                                    function.returnReturnFuncSig);
    auto addParameter = [&](const std::string& name, Ty type) {
        function.params.push_back(name);
        function.paramTypes.push_back(type);
        function.paramPtr.push_back(type.k == Ty::Ptr);
        function.paramBool.push_back(type == Ty::Bool);
        function.paramDims.emplace_back();
        function.paramFuncSig.emplace_back();
        function.paramIsFunc.push_back(false);
        // v0.23.82-dev [fv]: keep the return vectors aligned — closure
        // parameters carry no fn signature today, so no return slot either.
        function.paramReturnFuncSig.emplace_back();
        function.paramReturnIsFunc.push_back(false);
    };
    const std::string functionEnvironmentName = "__aster_cn_closure_env";
    addParameter(functionEnvironmentName, Ty::Ptr);

    CnLoweringContext closureContext = *context;
    closureContext.scopes.clear();
    closureContext.scopes.emplace_back();
    closureContext.validatingClosureBody = false;
    closureContext.thisType = Ty::Void;
    closureContext.superType = Ty::Void;
    closureContext.closureEnvName = functionEnvironmentName;
    closureContext.closureEnvType = environmentType;
    closureContext.closureCaptureFields = captureFields;
    for (const auto& capture : captureBindings) {
        CnBinding binding = capture.second;
        binding.isClosureCapture = true;
        closureContext.scopes.back().emplace(capture.first, binding);
        if (capture.first == "this") closureContext.thisType = capture.second.type;
    }
    for (size_t index = 0; index < source.closure->parameters.size(); ++index) {
        const auto& parameter = source.closure->parameters[index];
        if (!parameter.arrayDimensions.empty())
            throw Error(loc(source.line, source.column,
                            "array parameters are not supported in closures"));
        const Ty type = closure.parameters[index];
        closureContext.scopes.back().emplace(parameter.name, CnBinding{type, false, 0});
        addParameter(parameter.name, type);
    }
    function.body = cnStatementsToAster(source.closure->body, closureContext);
    strings->functions->push_back(std::move(function));

    E environmentValue(new Expr(Expr::Num, 0));
    if (!captureFields.empty()) {
        do {
            factoryName = "__aster_cn_make_closure_" + std::to_string(strings->nextClosure++);
        } while (g_cnReservedSourceNames.count(factoryName) ||
                 (context->methodReturns && context->methodReturns->count(factoryName)));
        Function factory;
        factory.name = factoryName;
        factory.line = source.line;
        factory.col = source.column;
        factory.retType = closureType;
        std::map<std::string, std::string> captureParameterNames;
        for (size_t index = 0; index < source.closure->captures.size(); ++index) {
            const std::string& capture = source.closure->captures[index];
            const CnBinding& binding = captureBindings.at(capture);
            const Ty type = binding.isArray ? tyPtrToElem(binding.type) : binding.type;
            const std::string parameterName = "__aster_cn_capture_" + std::to_string(index);
            captureParameterNames.emplace(capture, parameterName);
            factory.params.push_back(parameterName);
            factory.paramTypes.push_back(type);
            factory.paramPtr.push_back(type.k == Ty::Ptr);
            factory.paramBool.push_back(type == Ty::Bool);
            factory.paramDims.push_back(binding.isArray
                ? std::vector<uint32_t>{binding.arrayLength}
                : std::vector<uint32_t>{});
            factory.paramFuncSig.emplace_back();
            factory.paramIsFunc.push_back(false);
            // v0.23.82-dev [fv]: keep the return vectors aligned — the
            // factory's adapter parameters carry no fn signature.
            factory.paramReturnFuncSig.emplace_back();
            factory.paramReturnIsFunc.push_back(false);
        }
        Stmt environmentAllocation(Stmt::Let);
        environmentAllocation.name = "__aster_cn_closure_env_value";
        environmentAllocation.line = source.line;
        environmentAllocation.col = source.column;
        environmentAllocation.ty = environmentType;
        environmentAllocation.isPtr = true;
        environmentAllocation.expr.reset(new Expr(Expr::Call));
        environmentAllocation.expr->name = "alloc";
        environmentAllocation.expr->line = source.line;
        environmentAllocation.expr->col = source.column;
        environmentAllocation.expr->args.push_back(E(new Expr(Expr::Num, structOf(environmentSid).size)));
        factory.body.push_back(std::move(environmentAllocation));

        Stmt allocationFailed(Stmt::If);
        allocationFailed.line = source.line;
        allocationFailed.col = source.column;
        allocationFailed.expr.reset(new Expr(Expr::Eq));
        allocationFailed.expr->a = cnNamedValue("__aster_cn_closure_env_value", source.line, source.column);
        allocationFailed.expr->b.reset(new Expr(Expr::Num, 0));
        allocationFailed.expr->line = source.line;
        allocationFailed.expr->col = source.column;
        Stmt failedReturn(Stmt::Return);
        failedReturn.line = source.line;
        failedReturn.col = source.column;
        failedReturn.expr.reset(new Expr(Expr::StructLit));
        failedReturn.expr->name = structOf(closureType.sid).name;
        failedReturn.expr->args.push_back(E(new Expr(Expr::Num, 0)));
        failedReturn.expr->args.push_back(E(new Expr(Expr::Num, 0)));
        allocationFailed.thenBody.push_back(std::move(failedReturn));
        factory.body.push_back(std::move(allocationFailed));

        for (const std::string& capture : source.closure->captures) {
            const CnBinding& binding = captureBindings.at(capture);
            if (binding.isArray) {
                const std::string indexName = "__aster_cn_capture_copy_index_" +
                    std::to_string(strings->nextClosure++);
                Stmt copyLoop(Stmt::For);
                copyLoop.line = source.line;
                copyLoop.col = source.column;
                Stmt indexStart(Stmt::Let);
                indexStart.name = indexName;
                indexStart.line = source.line;
                indexStart.col = source.column;
                indexStart.ty = Ty::I32;
                indexStart.expr.reset(new Expr(Expr::Num, 0));
                copyLoop.forInit.push_back(std::move(indexStart));

                copyLoop.expr.reset(new Expr(Expr::Lt));
                copyLoop.expr->a = cnNamedValue(indexName, source.line, source.column);
                copyLoop.expr->b.reset(new Expr(Expr::Num, binding.arrayLength));
                copyLoop.expr->line = source.line;
                copyLoop.expr->col = source.column;

                Stmt advance(Stmt::Assign);
                advance.name = indexName;
                advance.line = source.line;
                advance.col = source.column;
                advance.expr.reset(new Expr(Expr::Add));
                advance.expr->a = cnNamedValue(indexName, source.line, source.column);
                advance.expr->b.reset(new Expr(Expr::Num, 1));
                advance.expr->line = source.line;
                advance.expr->col = source.column;
                copyLoop.forStep.push_back(std::move(advance));

                E environmentBase(new Expr(Expr::Var));
                environmentBase->name = "__aster_cn_closure_env_value";
                environmentBase->line = source.line;
                environmentBase->col = source.column;
                E environmentField(new Expr(Expr::Field));
                environmentField->a = std::move(environmentBase);
                environmentField->name = captureFields.at(capture);
                environmentField->line = source.line;
                environmentField->col = source.column;

                Stmt copyElement(Stmt::FieldAssign);
                copyElement.line = source.line;
                copyElement.col = source.column;
                copyElement.idx.reset(new Expr(Expr::Index));
                copyElement.idx->a = std::move(environmentField);
                copyElement.idx->b = cnNamedValue(indexName, source.line, source.column);
                copyElement.idx->line = source.line;
                copyElement.idx->col = source.column;
                copyElement.expr.reset(new Expr(Expr::Index));
                copyElement.expr->name = captureParameterNames.at(capture);
                copyElement.expr->a = cnNamedValue(indexName, source.line, source.column);
                copyElement.expr->line = source.line;
                copyElement.expr->col = source.column;
                copyLoop.thenBody.push_back(std::move(copyElement));
                factory.body.push_back(std::move(copyLoop));
                continue;
            }
            Stmt assignment(Stmt::FieldAssign);
            assignment.line = source.line;
            assignment.col = source.column;
            E base(new Expr(Expr::Var));
            base->name = "__aster_cn_closure_env_value";
            base->line = source.line;
            base->col = source.column;
            assignment.idx.reset(new Expr(Expr::Field));
            assignment.idx->a = std::move(base);
            assignment.idx->name = captureFields.at(capture);
            assignment.idx->line = source.line;
            assignment.idx->col = source.column;
            assignment.expr = cnNamedValue(captureParameterNames.at(capture),
                                           source.line, source.column);
            factory.body.push_back(std::move(assignment));
        }

        Stmt factoryReturn(Stmt::Return);
        factoryReturn.line = source.line;
        factoryReturn.col = source.column;
        factoryReturn.expr.reset(new Expr(Expr::StructLit));
        factoryReturn.expr->name = structOf(closureType.sid).name;
        E code(new Expr(Expr::Var));
        code->name = functionName;
        code->line = source.line;
        code->col = source.column;
        factoryReturn.expr->args.push_back(std::move(code));
        factoryReturn.expr->args.push_back(cnNamedValue("__aster_cn_closure_env_value",
                                                         source.line, source.column));
        factory.body.push_back(std::move(factoryReturn));
        strings->functions->push_back(std::move(factory));

        E factoryCall(new Expr(Expr::Call));
        factoryCall->name = factoryName;
        factoryCall->line = source.line;
        factoryCall->col = source.column;
        for (const std::string& capture : source.closure->captures) {
            if (capture == "this") {
                factoryCall->args.push_back(cnThisValue(context, source.line, source.column));
            } else {
                aster_cn::Expression value;
                const CnBinding& binding = captureBindings.at(capture);
                if (binding.isArray) {
                    // A captured array identifier already lowers to the
                    // address of its environment field, matching ordinary
                    // local-array decay. Do not add a second explicit '&'.
                    value.kind = "Identifier";
                    value.value = capture;
                } else {
                    value.kind = "Identifier";
                    value.value = capture;
                }
                value.line = source.line;
                value.column = source.column;
                factoryCall->args.push_back(cnExpressionToAster(value, strings, context));
            }
        }
        return factoryCall;
    }

    E value(new Expr(Expr::StructLit));
    value->name = structOf(closureType.sid).name;
    E code(new Expr(Expr::Var));
    code->name = functionName;
    code->line = source.line;
    code->col = source.column;
    value->args.push_back(std::move(code));
    value->args.push_back(std::move(environmentValue));
    value->line = source.line;
    value->col = source.column;
    return value;
}

// A callback parameter in the bilingual frontend has the ordinary function
// ABI, while a closure value is a pair of code and environment pointers.  For
// the first adapter slice we support the common registration shape
//
//     register(fn(ptr): R, user: ptr)
//
// when the function argument is a closure value.  The value and the original
// user pointer are copied into a freshly allocated adapter context; a static
// thunk receives that context pointer, reads its closure code/environment and
// user fields, and invokes the closure.  This keeps each registration
// independent, including delayed callbacks and repeated execution of one call
// site, while still presenting an ordinary function pointer to the backend.
// Contexts come from the standard library's adapter reuse pool
// (aster_cn_adapter_alloc), not from the grow-only arena: each context is
// exactly {code, env, user} (24 bytes), and the pool recycles slots. The
// compiler still cannot know when a registration is removed, so it never
// emits an automatic free; instead the context pointer is delivered as the
// `user` argument, and the callee that owns the registration releases it
// with aster_cn_adapter_free when the registration is removed (see the
// ownership contract above the pool in stdlib/aster_std.ast). A context
// layout other than 24 bytes falls back to alloc, which keeps the adapter
// correct but unreclaimable for that shape.
static bool cnTryLowerClosureCallbackAdapter(
    const aster_cn::Expression& source, CnStringPool* strings,
    CnLoweringContext& context, std::vector<Stmt>& prefix, E& lowered) {
    if (!strings || !strings->globals || !strings->functions ||
        !context.methodSignatures || source.kind != "Call" ||
        source.children.empty())
        return false;

    const auto& calleeSource = source.children.front();
    std::string callName;
    const CnClassMethodInfo* memberMethod = nullptr;
    Ty memberReceiver = Ty::Void;
    bool memberCall = false;
    if (calleeSource.kind == "Identifier") {
        callName = calleeSource.value;
    } else if (calleeSource.kind == "Member" && calleeSource.children.size() == 2 &&
               calleeSource.children[1].kind == "Identifier") {
        memberCall = true;
        const bool classQualified = cnIsClassQualifier(calleeSource.children[0], context);
        memberReceiver = classQualified
            ? Ty::ptrTo(g_cnClassIndex.at(calleeSource.children[0].value))
            : cnExpressionType(calleeSource.children[0], context);
        if (!tyIsPtrToStruct(memberReceiver) ||
            !g_cnClassIndex.count(structOf(memberReceiver.sid).name))
            return false;
        memberMethod = cnFindClassMethod(memberReceiver.sid, calleeSource.children[1].value);
        if (!memberMethod) return false;
        cnRequireMethodCall(*memberMethod, classQualified, &context,
                            calleeSource.children[1].value, source.line, source.column);
        cnRequireMethodArity(*memberMethod, source, calleeSource.children[1].value);
        callName = memberMethod->functionName;
    } else {
        return false;
    }

    const auto signatureIt = context.methodSignatures->find(callName);
    if (signatureIt == context.methodSignatures->end()) return false;
    const CnFunctionSignature& signature = signatureIt->second;
    const size_t argumentCount = source.children.size() - 1;
    if (argumentCount != signature.parameterTypes.size()) return false;

    struct Adaptation {
        size_t argumentIndex = 0;
        size_t userArgumentIndex = 0;
        Ty closureType = Ty::I32;
        std::string temporaryName;
        std::string contextTypeName;
        int contextSid = -1;
        std::string contextName;
        std::string thunkName;
        std::string callbackParameter;
    };
    std::vector<Adaptation> adaptations;

    for (size_t argumentIndex = 1; argumentIndex < source.children.size(); ++argumentIndex) {
        const auto& argument = source.children[argumentIndex];
        const size_t parameterIndex = argumentIndex - 1;
        if (parameterIndex >= signature.parameterIsFunc.size() ||
            !signature.parameterIsFunc[parameterIndex])
            continue;

        Ty closureType;
        const bool directClosure = argument.kind == "ClosureExpression";
        if (directClosure) {
            closureType = cnClosureExpressionType(argument);
        } else if (argument.kind == "Identifier" || argument.kind == "Member" ||
                   argument.kind == "Index") {
            if (!cnClosureValueType(argument, context, closureType)) continue;
        } else {
            continue;
        }

        const FuncSig& callbackSignature = signature.parameterFuncSigs[parameterIndex];
        // The adapter is only needed for a callback that receives one user
        // pointer.  Other function values remain ordinary function pointers.
        if (callbackSignature.params.size() != 1 || callbackSignature.params.front() != Ty::Ptr)
            continue;
        const size_t environmentIndex = parameterIndex + 1;
        if (environmentIndex >= signature.parameterTypes.size() ||
            signature.parameterTypes[environmentIndex] != Ty::Ptr ||
            signature.parameterIsFunc[environmentIndex])
            continue;

        const auto closureIt = g_cnClosureTypes.find(closureType.sid);
        if (closureIt == g_cnClosureTypes.end())
            throw Error(loc(argument.line, argument.column,
                            "internal error: missing closure type for callback adapter"));
        const CnClosureTypeInfo& closure = closureIt->second;
        if (closure.parameters.size() != 1 || closure.parameters.front() != Ty::Ptr ||
            closure.returnType != callbackSignature.ret) {
            throw Error(loc(argument.line, argument.column,
                            "closure callback adapter requires a closure with one ptr parameter and matching return type"));
        }

        Adaptation adaptation;
        adaptation.argumentIndex = argumentIndex;
        adaptation.userArgumentIndex = argumentIndex + 1;
        adaptation.closureType = closureType;
        const uint64_t id = strings->nextClosure++;
        adaptation.temporaryName = "__aster_cn_adapter_closure_" + std::to_string(id);
        adaptation.contextTypeName = "__aster_cn_adapter_context_" + std::to_string(id);
        adaptation.contextName = "__aster_cn_adapter_context_value_" + std::to_string(id);
        adaptation.thunkName = "__aster_cn_adapter_thunk_" + std::to_string(id);
        adaptation.callbackParameter = "__aster_cn_adapter_arg_" + std::to_string(id);
        g_cnReservedSourceNames.insert(adaptation.temporaryName);
        g_cnReservedSourceNames.insert(adaptation.contextTypeName);
        g_cnReservedSourceNames.insert(adaptation.contextName);
        g_cnReservedSourceNames.insert(adaptation.thunkName);
        g_cnReservedSourceNames.insert(adaptation.callbackParameter);

        Stmt temporary(Stmt::Let);
        temporary.name = adaptation.temporaryName;
        temporary.line = argument.line;
        temporary.col = argument.column;
        temporary.ty = closureType;
        temporary.expr = cnExpressionToAster(argument, strings, &context);
        prefix.push_back(std::move(temporary));
        if (context.scopes.empty()) context.scopes.emplace_back();
        context.scopes.back()[adaptation.temporaryName] =
            CnBinding{closureType, false, 0};

        StructDef adapterContext;
        adapterContext.name = adaptation.contextTypeName;
        StructField closureField;
        closureField.name = "__closure";
        closureField.ty = closureType;
        adapterContext.fields.push_back(std::move(closureField));
        StructField userField;
        userField.name = "__user";
        userField.ty = Ty::Ptr;
        adapterContext.fields.push_back(std::move(userField));
        adaptation.contextSid = static_cast<int>(g_structs.size());
        Token contextToken{TK::Ident, adapterContext.name, argument.line, argument.column};
        layoutStruct(adapterContext, contextToken);
        g_structs.push_back(std::move(adapterContext));
        g_structIndex.emplace(g_structs.back().name, adaptation.contextSid);

        strings->usesClosureAdapter = true;
        Stmt contextAllocation(Stmt::Let);
        contextAllocation.name = adaptation.contextName;
        contextAllocation.line = argument.line;
        contextAllocation.col = argument.column;
        contextAllocation.ty = Ty::ptrTo(adaptation.contextSid);
        contextAllocation.isPtr = true;
        contextAllocation.expr.reset(new Expr(Expr::Call));
        contextAllocation.expr->line = argument.line;
        contextAllocation.expr->col = argument.column;
        if (structOf(adaptation.contextSid).size == 24) {
            // C-2: adapter contexts are exactly {code, env, user}; allocate
            // from the standard library's reuse pool instead of the
            // grow-only arena. The pool allocator takes no size argument.
            contextAllocation.expr->name = "aster_cn_adapter_alloc";
        } else {
            contextAllocation.expr->name = "alloc";
            contextAllocation.expr->args.push_back(
                E(new Expr(Expr::Num, structOf(adaptation.contextSid).size)));
        }
        prefix.push_back(std::move(contextAllocation));
        if (context.scopes.empty()) context.scopes.emplace_back();
        context.scopes.back()[adaptation.contextName] =
            CnBinding{Ty::ptrTo(adaptation.contextSid), false, 0};

        auto contextField = [&](const std::string& fieldName) {
            E base(new Expr(Expr::Cast));
            base->ty = Ty::ptrTo(adaptation.contextSid);
            base->a.reset(new Expr(Expr::Var));
            base->a->name = adaptation.contextName;
            base->a->line = argument.line;
            base->a->col = argument.column;
            base->line = argument.line;
            base->col = argument.column;
            E field(new Expr(Expr::Field));
            field->a = std::move(base);
            field->name = fieldName;
            field->line = argument.line;
            field->col = argument.column;
            return field;
        };

        Stmt publishClosure(Stmt::FieldAssign);
        publishClosure.line = argument.line;
        publishClosure.col = argument.column;
        publishClosure.idx = contextField("__closure");
        publishClosure.expr.reset(new Expr(Expr::Var));
        publishClosure.expr->name = adaptation.temporaryName;
        publishClosure.expr->line = argument.line;
        publishClosure.expr->col = argument.column;
        prefix.push_back(std::move(publishClosure));

        Stmt publishUser(Stmt::FieldAssign);
        publishUser.line = argument.line;
        publishUser.col = argument.column;
        publishUser.idx = contextField("__user");
        publishUser.expr = cnExpressionToAster(source.children[adaptation.userArgumentIndex],
                                               strings, &context);
        prefix.push_back(std::move(publishUser));

        Function thunk;
        thunk.name = adaptation.thunkName;
        thunk.sourceFile = !source.sourceFile.empty() ? source.sourceFile : context.sourceFile;
        thunk.line = argument.line;
        thunk.col = argument.column;
        thunk.retType = closure.returnType;
        thunk.returnPtr = thunk.retType.k == Ty::Ptr;
        thunk.returnBool = thunk.retType == Ty::Bool;
        thunk.params.push_back(adaptation.callbackParameter);
        thunk.paramTypes.push_back(Ty::Ptr);
        thunk.paramPtr.push_back(true);
        thunk.paramBool.push_back(false);
        thunk.paramDims.emplace_back();
        thunk.paramFuncSig.emplace_back();
        thunk.paramIsFunc.push_back(false);
        // v0.23.82-dev [fv]: keep the return vectors aligned — the thunk's
        // callback parameter is a plain pointer.
        thunk.paramReturnFuncSig.emplace_back();
        thunk.paramReturnIsFunc.push_back(false);

        E thunkContext(new Expr(Expr::Cast));
        thunkContext->ty = Ty::ptrTo(adaptation.contextSid);
        thunkContext->a.reset(new Expr(Expr::Var));
        thunkContext->a->name = adaptation.callbackParameter;
        thunkContext->a->line = argument.line;
        thunkContext->a->col = argument.column;
        thunkContext->line = argument.line;
        thunkContext->col = argument.column;

        E closureValue(new Expr(Expr::Field));
        closureValue->a = std::move(thunkContext);
        closureValue->name = "__closure";
        closureValue->line = argument.line;
        closureValue->col = argument.column;

        E callbackCode(new Expr(Expr::Field));
        callbackCode->a = std::move(closureValue);
        callbackCode->name = "__code";
        callbackCode->line = argument.line;
        callbackCode->col = argument.column;
        E callback(new Expr(Expr::FieldCall));
        callback->a = std::move(callbackCode);
        callback->line = argument.line;
        callback->col = argument.column;
        E environmentValue(new Expr(Expr::Field));
        E environmentContext(new Expr(Expr::Cast));
        environmentContext->ty = Ty::ptrTo(adaptation.contextSid);
        environmentContext->a.reset(new Expr(Expr::Var));
        environmentContext->a->name = adaptation.callbackParameter;
        environmentContext->a->line = argument.line;
        environmentContext->a->col = argument.column;
        environmentContext->line = argument.line;
        environmentContext->col = argument.column;
        E environmentClosure(new Expr(Expr::Field));
        environmentClosure->a = std::move(environmentContext);
        environmentClosure->name = "__closure";
        environmentClosure->line = argument.line;
        environmentClosure->col = argument.column;
        environmentValue->a = std::move(environmentClosure);
        environmentValue->name = "__env";
        environmentValue->line = argument.line;
        environmentValue->col = argument.column;
        callback->args.push_back(std::move(environmentValue));
        E userContext(new Expr(Expr::Cast));
        userContext->ty = Ty::ptrTo(adaptation.contextSid);
        userContext->a.reset(new Expr(Expr::Var));
        userContext->a->name = adaptation.callbackParameter;
        userContext->a->line = argument.line;
        userContext->a->col = argument.column;
        userContext->line = argument.line;
        userContext->col = argument.column;
        E userValue(new Expr(Expr::Field));
        userValue->a = std::move(userContext);
        userValue->name = "__user";
        userValue->line = argument.line;
        userValue->col = argument.column;
        callback->args.push_back(std::move(userValue));

        Stmt allocationFailed(Stmt::If);
        allocationFailed.line = argument.line;
        allocationFailed.col = argument.column;
        allocationFailed.expr.reset(new Expr(Expr::Eq));
        allocationFailed.expr->a.reset(new Expr(Expr::Var));
        allocationFailed.expr->a->name = adaptation.callbackParameter;
        allocationFailed.expr->a->line = argument.line;
        allocationFailed.expr->a->col = argument.column;
        allocationFailed.expr->b.reset(new Expr(Expr::Num, 0));
        allocationFailed.expr->line = argument.line;
        allocationFailed.expr->col = argument.column;
        Stmt failedReturn(Stmt::Return);
        failedReturn.line = argument.line;
        failedReturn.col = argument.column;
        if (closure.returnType != Ty::Void) {
            if (tyIsStruct(closure.returnType))
                throw Error(loc(argument.line, argument.column,
                                "closure callback adapter does not support struct return values"));
            failedReturn.expr = cnDefaultValue(closure.returnType,
                                               argument.line, argument.column);
        }
        allocationFailed.thenBody.push_back(std::move(failedReturn));
        thunk.body.push_back(std::move(allocationFailed));
        if (closure.returnType == Ty::Void) {
            Stmt invoke(Stmt::Expr);
            invoke.line = argument.line;
            invoke.col = argument.column;
            invoke.expr = std::move(callback);
            thunk.body.push_back(std::move(invoke));
            Stmt returnVoid(Stmt::Return);
            returnVoid.line = argument.line;
            returnVoid.col = argument.column;
            thunk.body.push_back(std::move(returnVoid));
        } else {
            Stmt returnValue(Stmt::Return);
            returnValue.line = argument.line;
            returnValue.col = argument.column;
            returnValue.expr = std::move(callback);
            thunk.body.push_back(std::move(returnValue));
        }
        strings->functions->push_back(std::move(thunk));
        adaptations.push_back(std::move(adaptation));
    }

    if (adaptations.empty()) return false;
    if (!memberCall)
        cnRequireTopLevelMethodAccess(callName, &context, source.line, source.column);
    aster_cn::Expression materializedCall;
    const aster_cn::Expression* activeCall = &source;
    if (memberCall && !memberMethod->isStatic &&
        calleeSource.children[0].kind != "ThisExpression" &&
        calleeSource.children[0].kind != "SuperExpression" &&
        calleeSource.children[0].kind != "Identifier" &&
        cnTryMaterializeClassReceiver(source, strings, context, prefix, materializedCall))
        activeCall = &materializedCall;
    const auto& activeCallee = activeCall->children.front();
    const auto& activeReceiver = memberCall ? activeCallee.children[0] : calleeSource.children[0];
    const bool directMemberCall = !memberCall || memberMethod->isStatic ||
        activeReceiver.kind == "SuperExpression";
    if (directMemberCall) {
        lowered.reset(new Expr(Expr::Call));
        // C-IMP-4 (§3.6): a top-level callee is named through its ABI symbol
        // (mangled when the source name is non-ASCII); a member callee
        // already carries its mangled class-method name. The source spelling
        // rides along so diagnostics name the function the user wrote.
        lowered->name = memberCall ? callName : cnFunctionSymbolName(callName);
        lowered->sourceName = callName;
    } else {
        E receiverForTable = cnExpressionToAster(activeReceiver, strings, &context);
        E vptr(new Expr(Expr::Field));
        vptr->a = std::move(receiverForTable);
        vptr->name = "__aster_cn_vptr";
        E table(new Expr(Expr::Cast));
        table->ty = Ty::ptrTo(g_cnClassVtableIndex.at(memberReceiver.sid));
        table->a = std::move(vptr);
        E slot(new Expr(Expr::Field));
        slot->a = std::move(table);
        slot->name = cnClassVtableMethodFieldName(calleeSource.children[1].value);
        lowered.reset(new Expr(Expr::FieldCall));
        lowered->a = std::move(slot);
        E genericReceiver(new Expr(Expr::Cast));
        genericReceiver->ty = Ty::Ptr;
        genericReceiver->a = cnExpressionToAster(activeReceiver, strings, &context);
        lowered->args.push_back(std::move(genericReceiver));
    }
    lowered->line = source.line;
    lowered->col = source.column;
    if (memberCall && memberMethod->isStatic == false && directMemberCall) {
        E receiverValue = cnExpressionToAster(activeReceiver, strings, &context);
        if (memberMethod->ownerClassId != memberReceiver.sid) {
            E baseValue(new Expr(Expr::Cast));
            baseValue->ty = Ty::ptrTo(memberMethod->ownerClassId);
            baseValue->a = std::move(receiverValue);
            baseValue->line = calleeSource.children[0].line;
            baseValue->col = calleeSource.children[0].column;
            receiverValue = std::move(baseValue);
        }
        lowered->args.push_back(std::move(receiverValue));
    }
    for (size_t argumentIndex = 1; argumentIndex < activeCall->children.size(); ++argumentIndex) {
        const auto adaptation = std::find_if(adaptations.begin(), adaptations.end(),
            [&](const Adaptation& candidate) { return candidate.argumentIndex == argumentIndex; });
        if (adaptation != adaptations.end()) {
            E thunk(new Expr(Expr::Var));
            thunk->name = adaptation->thunkName;
            thunk->line = activeCall->children[argumentIndex].line;
            thunk->col = activeCall->children[argumentIndex].column;
            lowered->args.push_back(std::move(thunk));
        } else {
            const auto owner = std::find_if(adaptations.begin(), adaptations.end(),
                [&](const Adaptation& candidate) {
                    return candidate.userArgumentIndex == argumentIndex;
                });
            if (owner != adaptations.end()) {
                E contextValue(new Expr(Expr::Var));
                contextValue->name = owner->contextName;
                contextValue->line = activeCall->children[argumentIndex].line;
                contextValue->col = activeCall->children[argumentIndex].column;
                lowered->args.push_back(std::move(contextValue));
            } else {
                lowered->args.push_back(cnExpressionToAster(activeCall->children[argumentIndex],
                                                             strings, &context));
            }
        }
    }
    return true;
}

static void cnMaterializeNestedAdapter(
    const aster_cn::Expression& source, E adapted, CnStringPool* strings,
    CnLoweringContext& context, std::vector<Stmt>& prefix,
    aster_cn::Expression& replacement) {
    const Ty type = cnExpressionType(source, context);
    if (type == Ty::Void)
        throw Error(loc(source.line, source.column,
                        "a callback adapter call returning void cannot be used inside an expression"));
    const uint64_t id = strings->nextClosure++;
    const std::string name = "__aster_cn_adapter_result_" + std::to_string(id);
    g_cnReservedSourceNames.insert(name);

    Stmt temporary(Stmt::Let);
    temporary.name = name;
    temporary.line = source.line;
    temporary.col = source.column;
    temporary.ty = type;
    temporary.isPtr = type == Ty::Ptr;
    temporary.isBool = type == Ty::Bool;
    temporary.expr = std::move(adapted);
    prefix.push_back(std::move(temporary));
    if (context.scopes.empty()) context.scopes.emplace_back();
    context.scopes.back()[name] = CnBinding{type, false, 0};

    replacement.kind = "Identifier";
    replacement.value = name;
    replacement.children.clear();
    replacement.closure.reset();
    replacement.line = source.line;
    replacement.column = source.column;
}

static bool cnTryMaterializeInterfaceReceiver(
    const aster_cn::Expression& source, CnStringPool* strings,
    CnLoweringContext& context, std::vector<Stmt>& prefix,
    aster_cn::Expression& replacement) {
    if (source.kind != "Call" || source.children.empty() ||
        source.children.front().kind != "Member" ||
        source.children.front().children.size() != 2)
        return false;
    const aster_cn::Expression& receiver = source.children.front().children[0];
    if (cnIsClassQualifier(receiver, context)) return false;
    // An imported class constructor is rewritten to an identifier carrying
    // its mangled class name. It is necessarily a class pointer, so avoid
    // asking the general call typer to resolve it as a local variable while
    // deciding whether this is an interface receiver.
    if (receiver.kind == "Call" && !receiver.children.empty() &&
        receiver.children.front().kind == "Identifier" &&
        g_cnClassIndex.count(receiver.children.front().value))
        return false;
    const Ty receiverType = cnExpressionType(receiver, context);
    if (!cnIsInterfaceType(receiverType)) return false;
    if (!strings)
        throw Error(loc(source.line, source.column,
                        "interface receiver materialization has no lowering context"));
    const uint64_t id = strings->nextClosure++;
    const std::string name = "__aster_cn_interface_receiver_" + std::to_string(id);
    g_cnReservedSourceNames.insert(name);
    Stmt temporary(Stmt::Let);
    temporary.name = name;
    temporary.line = receiver.line;
    temporary.col = receiver.column;
    temporary.ty = receiverType;
    temporary.expr = cnLowerStatementExpression(receiver, strings, context, prefix);
    prefix.push_back(std::move(temporary));
    if (context.scopes.empty()) context.scopes.emplace_back();
    context.scopes.back()[name] = CnBinding{receiverType, false, 0};

    auto interfaceField = [&](const std::string& fieldName) {
        E value(new Expr(Expr::Field));
        value->a.reset(new Expr(Expr::Var));
        value->a->name = name;
        value->a->line = receiver.line;
        value->a->col = receiver.column;
        value->name = fieldName;
        value->line = receiver.line;
        value->col = receiver.column;
        return value;
    };
    E objectIsNull(new Expr(Expr::Eq));
    objectIsNull->a = interfaceField("__aster_cn_object");
    objectIsNull->b.reset(new Expr(Expr::Num, 0));
    objectIsNull->line = receiver.line;
    objectIsNull->col = receiver.column;
    E tableIsNull(new Expr(Expr::Eq));
    tableIsNull->a = interfaceField("__aster_cn_vtable");
    tableIsNull->b.reset(new Expr(Expr::Num, 0));
    tableIsNull->line = receiver.line;
    tableIsNull->col = receiver.column;
    Stmt trap(Stmt::Trap);
    trap.line = source.line;
    trap.col = source.column;
    Stmt rejectNull(Stmt::If);
    rejectNull.line = source.line;
    rejectNull.col = source.column;
    rejectNull.expr.reset(new Expr(Expr::Or));
    rejectNull.expr->a = std::move(objectIsNull);
    rejectNull.expr->b = std::move(tableIsNull);
    rejectNull.expr->line = source.line;
    rejectNull.expr->col = source.column;
    rejectNull.thenBody.push_back(std::move(trap));
    prefix.push_back(std::move(rejectNull));

    replacement = source;
    replacement.children.front().children[0].kind = "Identifier";
    replacement.children.front().children[0].value = name;
    replacement.children.front().children[0].children.clear();
    replacement.children.front().children[0].closure.reset();
    replacement.children.front().children[0].line = receiver.line;
    replacement.children.front().children[0].column = receiver.column;
    return true;
}

static bool cnTryMaterializeClassReceiver(
    const aster_cn::Expression& source, CnStringPool* strings,
    CnLoweringContext& context, std::vector<Stmt>& prefix,
    aster_cn::Expression& replacement) {
    if (!strings || source.kind != "Call" || source.children.empty() ||
        source.children.front().kind != "Member" ||
        source.children.front().children.size() != 2)
        return false;
    const aster_cn::Expression& receiver = source.children.front().children[0];
    if (cnIsClassQualifier(receiver, context))
        return false;
    const Ty receiverType = cnExpressionType(receiver, context);
    if (!tyIsPtrToStruct(receiverType) ||
        !g_cnClassIndex.count(structOf(receiverType.sid).name))
        return false;
    const CnClassMethodInfo* method = cnFindClassMethod(
        receiverType.sid, source.children.front().children[1].value);
    if (!method || method->isStatic || method->isConstructor)
        return false;
    std::string materializedName;
    if (receiver.kind != "Identifier" && receiver.kind != "ThisExpression" &&
        receiver.kind != "SuperExpression") {
        const uint64_t id = strings->nextClosure++;
        materializedName = "__aster_cn_class_receiver_" + std::to_string(id);
        g_cnReservedSourceNames.insert(materializedName);
        Stmt temporary(Stmt::Let);
        temporary.name = materializedName;
        temporary.line = receiver.line;
        temporary.col = receiver.column;
        temporary.ty = receiverType;
        temporary.isPtr = true;
        temporary.expr = cnLowerStatementExpression(receiver, strings, context, prefix);
        prefix.push_back(std::move(temporary));
        if (context.scopes.empty()) context.scopes.emplace_back();
        context.scopes.back()[materializedName] = CnBinding{receiverType, false, 0};
    }

    // Class references are nullable values. Check the receiver before entering
    // an instance method so a null call has the same deterministic BRK #1
    // behavior as a null interface dispatch.
    E receiverValue;
    if (!materializedName.empty()) {
        receiverValue.reset(new Expr(Expr::Var));
        receiverValue->name = materializedName;
    } else {
        receiverValue = cnExpressionToAster(receiver, strings, &context);
    }
    Stmt trap(Stmt::Trap);
    trap.line = source.line;
    trap.col = source.column;
    Stmt rejectNull(Stmt::If);
    rejectNull.line = source.line;
    rejectNull.col = source.column;
    rejectNull.expr.reset(new Expr(Expr::Eq));
    rejectNull.expr->a = std::move(receiverValue);
    rejectNull.expr->b.reset(new Expr(Expr::Num, 0));
    rejectNull.expr->line = source.line;
    rejectNull.expr->col = source.column;
    rejectNull.thenBody.push_back(std::move(trap));
    prefix.push_back(std::move(rejectNull));

    replacement = source;
    if (!materializedName.empty()) {
        replacement.children.front().children[0].kind = "Identifier";
        replacement.children.front().children[0].value = materializedName;
        replacement.children.front().children[0].children.clear();
        replacement.children.front().children[0].closure.reset();
        replacement.children.front().children[0].line = receiver.line;
        replacement.children.front().children[0].column = receiver.column;
    }
    return true;
}

static bool cnTryMaterializeClassFieldReceiver(
    const aster_cn::Expression& source, CnStringPool* strings,
    CnLoweringContext& context, std::vector<Stmt>& prefix,
    aster_cn::Expression& replacement) {
    if (!strings || source.kind != "Member" || source.children.size() != 2 ||
        source.children[1].kind != "Identifier")
        return false;
    const aster_cn::Expression& receiver = source.children[0];
    if (cnIsClassQualifier(receiver, context)) return false;
    const Ty receiverType = cnExpressionType(receiver, context);
    if (!tyIsPtrToStruct(receiverType) ||
        !g_cnClassIndex.count(structOf(receiverType.sid).name))
        return false;
    const std::string fieldName = cnCanonicalFieldName(
        receiverType, source.children[1].value, cnSourceIsEnglish(&context));
    if (!structFieldOf(receiverType, fieldName)) return false;

    std::string materializedName;
    if (receiver.kind != "Identifier" && receiver.kind != "ThisExpression" &&
        receiver.kind != "SuperExpression") {
        const uint64_t id = strings->nextClosure++;
        materializedName = "__aster_cn_class_field_receiver_" + std::to_string(id);
        g_cnReservedSourceNames.insert(materializedName);
        Stmt temporary(Stmt::Let);
        temporary.name = materializedName;
        temporary.line = receiver.line;
        temporary.col = receiver.column;
        temporary.ty = receiverType;
        temporary.isPtr = true;
        temporary.expr = cnLowerStatementExpression(receiver, strings, context, prefix);
        prefix.push_back(std::move(temporary));
        if (context.scopes.empty()) context.scopes.emplace_back();
        context.scopes.back()[materializedName] = CnBinding{receiverType, false, 0};
    }

    // Class references are nullable values. Check the receiver before reading
    // or writing an instance field so null access has deterministic BRK #1
    // behavior instead of dereferencing address zero.
    E receiverValue;
    if (!materializedName.empty()) {
        receiverValue.reset(new Expr(Expr::Var));
        receiverValue->name = materializedName;
    } else {
        receiverValue = cnExpressionToAster(receiver, strings, &context);
    }
    Stmt trap(Stmt::Trap);
    trap.line = source.line;
    trap.col = source.column;
    Stmt rejectNull(Stmt::If);
    rejectNull.line = source.line;
    rejectNull.col = source.column;
    rejectNull.expr.reset(new Expr(Expr::Eq));
    rejectNull.expr->a = std::move(receiverValue);
    rejectNull.expr->b.reset(new Expr(Expr::Num, 0));
    rejectNull.expr->line = source.line;
    rejectNull.expr->col = source.column;
    rejectNull.thenBody.push_back(std::move(trap));
    prefix.push_back(std::move(rejectNull));

    replacement = source;
    if (!materializedName.empty()) {
        replacement.children[0].kind = "Identifier";
        replacement.children[0].value = materializedName;
        replacement.children[0].children.clear();
        replacement.children[0].closure.reset();
        replacement.children[0].line = receiver.line;
        replacement.children[0].column = receiver.column;
    }
    return true;
}

static void cnRewriteNestedAdapters(
    const aster_cn::Expression& source, CnStringPool* strings,
    CnLoweringContext& context, std::vector<Stmt>& prefix,
    aster_cn::Expression& rewritten) {
    rewritten = source;
    if (source.kind == "ClosureExpression") return;

    const size_t firstChild = source.kind == "Call" ? 1 : 0;
    for (size_t index = firstChild; index < source.children.size(); ++index) {
        const auto& child = source.children[index];
        if (child.kind == "Call") {
            aster_cn::Expression materialized;
            if (cnTryMaterializeInterfaceReceiver(child, strings, context, prefix, materialized)) {
                aster_cn::Expression nested;
                cnRewriteNestedAdapters(materialized, strings, context, prefix, nested);
                rewritten.children[index] = std::move(nested);
                continue;
            }
            if (cnTryMaterializeClassReceiver(child, strings, context, prefix, materialized)) {
                aster_cn::Expression nested;
                cnRewriteNestedAdapters(materialized, strings, context, prefix, nested);
                rewritten.children[index] = std::move(nested);
                continue;
            }
            if (!child.children.empty() && child.children.front().kind == "Member" &&
                cnTryMaterializeClassFieldReceiver(child.children.front(), strings,
                                                   context, prefix, materialized)) {
                aster_cn::Expression rewrittenCall = child;
                rewrittenCall.children.front() = std::move(materialized);
                aster_cn::Expression nested;
                cnRewriteNestedAdapters(rewrittenCall, strings, context, prefix, nested);
                rewritten.children[index] = std::move(nested);
                continue;
            }
            std::vector<Stmt> childPrefix;
            E adapted;
            if (cnTryLowerClosureCallbackAdapter(child, strings, context,
                                                 childPrefix, adapted)) {
                for (auto& childStatement : childPrefix)
                    prefix.push_back(std::move(childStatement));
                cnMaterializeNestedAdapter(child, std::move(adapted), strings,
                                           context, prefix, rewritten.children[index]);
                continue;
            }
        } else if (child.kind == "Member") {
            aster_cn::Expression materialized;
            if (cnTryMaterializeClassFieldReceiver(child, strings, context, prefix,
                                                   materialized)) {
                aster_cn::Expression nested;
                cnRewriteNestedAdapters(materialized, strings, context, prefix, nested);
                rewritten.children[index] = std::move(nested);
                continue;
            }
        }
        aster_cn::Expression childRewritten;
        cnRewriteNestedAdapters(child, strings, context, prefix, childRewritten);
        rewritten.children[index] = std::move(childRewritten);
    }
}

static E cnLowerStatementExpression(const aster_cn::Expression& source,
                                    CnStringPool* strings,
                                    CnLoweringContext& context,
                                    std::vector<Stmt>& prefix) {
    E adapted;
    if (cnTryLowerClosureCallbackAdapter(source, strings, context, prefix, adapted))
        return adapted;
    aster_cn::Expression materialized;
    if (cnTryMaterializeInterfaceReceiver(source, strings, context, prefix, materialized)) {
        aster_cn::Expression rewritten;
        cnRewriteNestedAdapters(materialized, strings, context, prefix, rewritten);
        return cnExpressionToAster(rewritten, strings, &context);
    }
    if (cnTryMaterializeClassReceiver(source, strings, context, prefix, materialized)) {
        aster_cn::Expression rewritten;
        cnRewriteNestedAdapters(materialized, strings, context, prefix, rewritten);
        return cnExpressionToAster(rewritten, strings, &context);
    }
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "Member" &&
        cnTryMaterializeClassFieldReceiver(source.children.front(), strings, context,
                                           prefix, materialized)) {
        aster_cn::Expression rewrittenCall = source;
        rewrittenCall.children.front() = std::move(materialized);
        aster_cn::Expression rewritten;
        cnRewriteNestedAdapters(rewrittenCall, strings, context, prefix, rewritten);
        return cnExpressionToAster(rewritten, strings, &context);
    }
    if (cnTryMaterializeClassFieldReceiver(source, strings, context, prefix, materialized)) {
        aster_cn::Expression rewritten;
        cnRewriteNestedAdapters(materialized, strings, context, prefix, rewritten);
        return cnExpressionToAster(rewritten, strings, &context);
    }
    aster_cn::Expression rewritten;
    cnRewriteNestedAdapters(source, strings, context, prefix, rewritten);
    return cnExpressionToAster(rewritten, strings, &context);
}

static E cnLowerStatementExpressionAs(const aster_cn::Expression& source, Ty target,
                                       CnStringPool* strings, CnLoweringContext& context,
                                       std::vector<Stmt>& prefix,
                                       const std::vector<uint32_t>* expectedArrayDimensions) {
    const Ty actual = cnExpressionType(source, context);
    if (actual == target &&
        (!expectedArrayDimensions || expectedArrayDimensions->empty()))
        return cnLowerStatementExpression(source, strings, context, prefix);
    aster_cn::Expression rewritten;
    if (cnIsInterfaceType(target) && cnIsInterfaceType(actual) && actual != target &&
        cnInterfaceExtendsOrSame(structOf(actual.sid).name, structOf(target.sid).name) &&
        source.kind != "Identifier") {
        const std::string name = "__aster_cn_interface_upcast_" +
            std::to_string(strings->nextInterfaceUpcast++);
        g_cnReservedSourceNames.insert(name);
        Stmt temporary(Stmt::Let);
        temporary.name = name;
        temporary.line = source.line;
        temporary.col = source.column;
        temporary.ty = actual;
        temporary.expr = cnLowerStatementExpression(source, strings, context, prefix);
        prefix.push_back(std::move(temporary));
        if (context.scopes.empty()) context.scopes.emplace_back();
        context.scopes.back()[name] = CnBinding{actual, false, 0};
        rewritten.kind = "Identifier";
        rewritten.value = name;
        rewritten.line = source.line;
        rewritten.column = source.column;
    }
    if (rewritten.kind == "Identifier") {
        // The interface upcast temporary already contains the source value.
    } else if (cnTryMaterializeInterfaceReceiver(source, strings, context, prefix, rewritten)) {
        aster_cn::Expression nested;
        cnRewriteNestedAdapters(rewritten, strings, context, prefix, nested);
        rewritten = std::move(nested);
    } else if (cnTryMaterializeClassReceiver(source, strings, context, prefix, rewritten)) {
        aster_cn::Expression nested;
        cnRewriteNestedAdapters(rewritten, strings, context, prefix, nested);
        rewritten = std::move(nested);
    } else if (cnTryMaterializeClassFieldReceiver(source, strings, context, prefix, rewritten)) {
        aster_cn::Expression nested;
        cnRewriteNestedAdapters(rewritten, strings, context, prefix, nested);
        rewritten = std::move(nested);
    } else {
        cnRewriteNestedAdapters(source, strings, context, prefix, rewritten);
    }
    return cnExpressionToAsterAs(rewritten, target, strings, &context,
                                 expectedArrayDimensions);
}

static void cnValidateClosureCaptures(const aster_cn::Expression& source,
                                      const CnLoweringContext& context) {
    if (!source.closure)
        throw Error(loc(source.line, source.column, "invalid closure expression AST"));

    std::set<std::string> names;
    uint64_t envBytes = 0;
    uint32_t envAlign = 1;
    for (const std::string& capture : source.closure->captures) {
        Ty type;
        uint32_t count = 1;
        if (capture == "this") {
            if (context.thisType == Ty::Void)
                throw Error(loc(source.line, source.column,
                                "this can only be captured inside an instance method"));
            type = context.thisType;
        } else {
            CnBinding binding;
            if (!context.findLocalBinding(capture, binding)) {
                if (context.globals && context.globals->count(capture))
                    throw Error(loc(source.line, source.column,
                                    "global variable cannot be captured; access it directly: " + capture));
                throw Error(loc(source.line, source.column,
                                "unknown closure capture: " + capture));
            }
            type = binding.type;
            if (binding.isArray) count = binding.arrayLength;
        }
        if (type == Ty::Void)
            throw Error(loc(source.line, source.column,
                            "closure capture has no storable type: " + capture));

        const uint32_t alignment = tyAlign(type);
        const uint64_t size = static_cast<uint64_t>(tySize(type)) * count;
        envBytes = (envBytes + alignment - 1u) & ~static_cast<uint64_t>(alignment - 1u);
        envBytes += size;
        envAlign = std::max(envAlign, alignment);
        const uint64_t finalSize = (envBytes + envAlign - 1u) & ~static_cast<uint64_t>(envAlign - 1u);
        if (finalSize > 256u)
            throw Error(loc(source.line, source.column,
                            "closure environment exceeds 256 bytes at capture '" + capture +
                            "' (" + std::to_string(finalSize) + " bytes)"));
        names.insert(capture);
    }

    CnLoweringContext closureContext = context;
    closureContext.scopes.clear();
    closureContext.scopes.emplace_back();
    closureContext.validatingClosureBody = true;
    closureContext.thisType = Ty::Void;
    closureContext.superType = Ty::Void;
    for (const std::string& capture : source.closure->captures) {
        if (capture == "this") {
            closureContext.thisType = context.thisType;
            continue;
        }
        CnBinding binding;
        if (!context.findLocalBinding(capture, binding))
            throw Error(loc(source.line, source.column,
                            "unknown closure capture: " + capture));
        binding.isClosureCapture = true;
        closureContext.scopes.back().emplace(capture, binding);
    }

    for (const auto& parameter : source.closure->parameters) {
        if (!names.insert(parameter.name).second)
            throw Error(loc(source.line, source.column,
                            "closure parameter conflicts with a captured name: " + parameter.name));
        if (!parameter.arrayDimensions.empty())
            throw Error(loc(source.line, source.column,
                            "array parameters are not supported in closures"));
        const Ty type = cnBackendType(parameter.typeName, source.line, source.column);
        if (type == Ty::Void)
            throw Error(loc(source.line, source.column,
                            "void cannot be used as a closure parameter type"));
        closureContext.scopes.back().emplace(parameter.name, CnBinding{type, false, 0});
    }
    (void)cnBackendType(source.closure->returnType, source.line, source.column);
    (void)cnStatementsToAster(source.closure->body, closureContext);
}

static bool cnIsClassQualifier(const aster_cn::Expression& source,
                              const CnLoweringContext& context) {
    if (source.kind == "TypeName") return g_cnClassIndex.count(source.value) != 0;
    if (source.kind != "Identifier") return false;
    for (auto scope = context.scopes.rbegin(); scope != context.scopes.rend(); ++scope)
        if (scope->count(source.value)) return false;
    if (context.globals && context.globals->count(source.value)) return false;
    return g_cnClassIndex.count(source.value) != 0;
}

static bool cnClosureValueType(const aster_cn::Expression& source,
                               const CnLoweringContext& context, Ty& type) {
    if (source.kind == "Identifier") {
        CnBinding binding;
        bool found = false;
        for (auto scope = context.scopes.rbegin(); scope != context.scopes.rend(); ++scope) {
            const auto local = scope->find(source.value);
            if (local != scope->end()) {
                binding = local->second;
                found = true;
                break;
            }
        }
        if (!found && context.globals) {
            const auto global = context.globals->find(source.value);
            if (global != context.globals->end()) {
                binding = global->second;
                found = true;
            }
        }
        if (!found || binding.isArray) return false;
        type = binding.type;
    } else if (source.kind == "Member") {
        if (source.children.size() != 2 || source.children[1].kind != "Identifier" ||
            cnIsClassQualifier(source.children[0], context))
            return false;
        const Ty receiver = cnExpressionType(source.children[0], context);
        if (tyIsPtrToStruct(receiver) &&
            g_cnClassIndex.count(structOf(receiver.sid).name)) {
            const std::string fieldName = cnCanonicalFieldName(receiver,
                                                               source.children[1].value,
                                                               cnSourceIsEnglish(&context));
            if (!structFieldOf(receiver, fieldName)) return false;
        }
        if (tyIsStruct(receiver) && g_cnInterfaceNames.count(structOf(receiver.sid).name))
            return false;
        type = cnExpressionType(source, context);
    } else if (source.kind == "Index") {
        type = cnExpressionType(source, context);
    } else {
        return false;
    }
    return tyIsStruct(type) && g_cnClosureTypes.count(type.sid) != 0;
}

// v0.23.82-dev [c10]: the return slot of a Member — a fn field's, or a
// method's — resolved the way the lowering resolves the call itself:
// a class qualifier names a static field first, then a static method; an
// interface receiver names an interface method; anything else tries the
// struct/class field first, then the class method. `secondOrder` asks for
// the slot of the fn the returned fn returns (a method's returnReturn
// slot); a field has no second-order slot, so it answers false there.
// The access check rides along, the way cnFunctionValueSignature's Member
// arm carries it — the inner call is checked again when it lowers, but
// the type question must not answer for a member the caller may not use.
static bool cnMemberReturnSignature(const aster_cn::Expression& member,
                                    const CnLoweringContext& context,
                                    FuncSig& signature, bool secondOrder) {
    if (member.children.size() != 2 || member.children[1].kind != "Identifier") return false;
    const std::string& name = member.children[1].value;
    if (cnIsClassQualifier(member.children[0], context)) {
        const int classId = g_cnClassIndex.at(member.children[0].value);
        const CnStaticClassFieldInfo* field = cnFindClassStaticField(classId, name);
        if (field && field->isFunc && field->arrayLength == 0) {
            if (secondOrder || !field->returnIsFunc) return false;
            cnRequireMemberAccess(field->visibility, field->ownerClassId,
                                  context.currentClassId, context.sourceFile,
                                  field->sourceFile, "field", name,
                                  member.line, member.column);
            signature = field->returnFuncSig;
            return true;
        }
        const CnClassMethodInfo* method = cnFindClassMethod(classId, name);
        if (!method) return false;
        if (secondOrder) {
            if (!method->returnReturnIsFunc) return false;
            signature = method->returnReturnFuncSig;
        } else {
            if (!method->returnIsFunc) return false;
            signature = method->returnFuncSig;
        }
        return true;
    }
    const Ty receiver = cnExpressionType(member.children[0], context);
    if (tyIsStruct(receiver) && g_cnInterfaceNames.count(structOf(receiver.sid).name)) {
        const auto interfaceMethods = g_cnInterfaceMethods.find(structOf(receiver.sid).name);
        if (interfaceMethods == g_cnInterfaceMethods.end()) return false;
        const auto found = interfaceMethods->second.find(name);
        if (found == interfaceMethods->second.end()) return false;
        if (secondOrder) {
            if (!found->second.returnReturnIsFunc) return false;
            signature = found->second.returnReturnFuncSig;
        } else {
            if (!found->second.returnIsFunc) return false;
            signature = found->second.returnFuncSig;
        }
        return true;
    }
    const std::string fieldName = cnCanonicalFieldName(receiver, name, cnSourceIsEnglish(&context));
    if (const StructField* field = structFieldOf(receiver, fieldName)) {
        if (field->isFunc) {
            if (secondOrder || !field->returnIsFunc) return false;
            cnRequireMemberAccess(field->cnVisibility, field->cnOwnerClassId,
                                  context.currentClassId, context.sourceFile,
                                  field->cnSourceFile, "field", fieldName,
                                  member.line, member.column);
            signature = field->returnFuncSig;
            return true;
        }
    }
    if (!tyIsPtrToStruct(receiver) || !g_cnClassIndex.count(structOf(receiver.sid).name)) return false;
    const CnClassMethodInfo* method = cnFindClassMethod(receiver.sid, name);
    if (!method) return false;
    if (secondOrder) {
        if (!method->returnReturnIsFunc) return false;
        signature = method->returnReturnFuncSig;
    } else {
        if (!method->returnIsFunc) return false;
        signature = method->returnFuncSig;
    }
    return true;
}

// v0.23.82-dev [c10]: the signature of the fn value a *call* returns —
// G(callee) for cnFunctionValueSignature's Call arm, the mirror of Sema's
// funcSigOfExpr Call branch. Where F answers "the signature to call this
// value with", G answers "the signature of the fn this call hands back":
// an Identifier naming a fn variable answers its Binding's return slot; a
// top-level method answers its signature's first-order return slot; a
// Member answers cnMemberReturnSignature; a Call answers the second order
// — a named inner call's returnReturn slot, or a member inner call's
// method returnReturn slot. An index, a dereference and a further unnamed
// call have no slot here: the lowering tracks no array-element return
// signature and no pointee return signature, so they answer false and the
// caller falls through to the lowering's generic refusal.
static bool cnReturnedFunctionSignature(const aster_cn::Expression& callee,
                                        const CnLoweringContext& context, FuncSig& signature) {
    if (callee.kind == "Identifier") {
        CnBinding binding;
        if (context.findLocalBinding(callee.value, binding)) {
            if (!binding.returnIsFunc) return false;
            signature = binding.returnFuncSig;
            return true;
        }
        if (context.globals) {
            const auto global = context.globals->find(callee.value);
            if (global != context.globals->end()) {
                if (!global->second.returnIsFunc) return false;
                signature = global->second.returnFuncSig;
                return true;
            }
        }
        const auto method = g_cnFunctionSignatures.find(callee.value);
        if (method == g_cnFunctionSignatures.end()) return false;
        if (!method->second.returnIsFunc) return false;
        cnRequireTopLevelMethodAccess(callee.value, &context, callee.line, callee.column);
        signature = method->second.returnFuncSig;
        return true;
    }
    if (callee.kind == "Member") {
        return cnMemberReturnSignature(callee, context, signature, false);
    }
    if (callee.kind == "Index" && callee.children.size() == 2) {
        // v0.23.82-dev [fv-init] (A): `arr[0](...)` — the call returns
        // what the array element's fn type returns, which rides on the
        // array Binding's return slot (the element type's). A Member
        // base (a field array) has no Binding to read one from and
        // stays unknown. This arm also serves the class-field
        // initializer R-check, where the source itself is an element
        // read and the same slot is its R.
        const aster_cn::Expression& base = callee.children[0];
        if (base.kind == "Identifier") {
            CnBinding binding;
            if (context.findLocalBinding(base.value, binding)) {
                if (!binding.returnIsFunc) return false;
                signature = binding.returnFuncSig;
                return true;
            }
            if (context.globals) {
                const auto global = context.globals->find(base.value);
                if (global != context.globals->end()) {
                    if (!global->second.returnIsFunc) return false;
                    signature = global->second.returnFuncSig;
                    return true;
                }
            }
        }
        return false;
    }
    if (callee.kind == "Call" && !callee.children.empty()) {
        const aster_cn::Expression& inner = callee.children.front();
        if (inner.kind == "Identifier") {
            const auto method = g_cnFunctionSignatures.find(inner.value);
            if (method == g_cnFunctionSignatures.end()) return false;
            if (!method->second.returnReturnIsFunc) return false;
            cnRequireTopLevelMethodAccess(inner.value, &context, inner.line, inner.column);
            signature = method->second.returnReturnFuncSig;
            return true;
        }
        if (inner.kind == "Member") {
            return cnMemberReturnSignature(inner, context, signature, true);
        }
        return false;
    }
    return false;
}

static bool cnFunctionValueSignature(const aster_cn::Expression& source,
                                     const CnLoweringContext& context, FuncSig& signature) {
    // v0.23.82-dev [c10]: a call's result may itself be called — `getCb2()(41)`.
    // F(Call) is G(callee): the signature of the fn the callee's call hands
    // back, from cnReturnedFunctionSignature. A callee with no signature to
    // carry answers false here, and the caller falls through to the
    // lowering's generic refusal — the cn side has no (乙-1) wording of its
    // own, and the classic Sema branch carries it for the classic pipeline.
    if (source.kind == "Call" && !source.children.empty()) {
        if (cnReturnedFunctionSignature(source.children.front(), context, signature)) return true;
        return false;
    }
    if (source.kind == "Index" && source.children.size() == 2) {
        const auto& base = source.children[0];
        if (base.kind == "Member" && base.children.size() == 2) {
            if (cnIsClassQualifier(base.children[0], context)) {
                const int classId = g_cnClassIndex.at(base.children[0].value);
                const CnStaticClassFieldInfo* field = cnFindClassStaticField(
                    classId, base.children[1].value);
                if (!field || !field->isFunc || field->arrayLength == 0) return false;
                cnRequireMemberAccess(field->visibility, field->ownerClassId,
                                      context.currentClassId, context.sourceFile,
                                      field->sourceFile, "field", base.children[1].value,
                                      source.line, source.column);
                signature = field->funcSig;
                return true;
            }
            const Ty receiver = cnExpressionType(base.children[0], context);
            const std::string fieldName = cnCanonicalFieldName(
                receiver, base.children[1].value, cnSourceIsEnglish(&context));
            const StructField* field = structFieldOf(receiver, fieldName);
            if (!field || !field->isFunc || field->len == 0) return false;
            cnRequireMemberAccess(field->cnVisibility, field->cnOwnerClassId,
                                  context.currentClassId, context.sourceFile,
                                  field->cnSourceFile, "field", fieldName,
                                  source.line, source.column);
            signature = field->funcSig;
            return true;
        }
    }
    if (source.kind == "Identifier") {
        CnBinding binding;
        if (!context.findLocalBinding(source.value, binding) && context.globals) {
            const auto global = context.globals->find(source.value);
            if (global != context.globals->end()) binding = global->second;
            else {
                const auto method = g_cnFunctionSignatures.find(source.value);
                if (method == g_cnFunctionSignatures.end()) return false;
                cnRequireTopLevelMethodAccess(source.value, &context,
                                              source.line, source.column);
                signature.ret = method->second.returnType;
                signature.params = method->second.parameterTypes;
                return true;
            }
        } else if (!context.findLocalBinding(source.value, binding)) {
            const auto method = g_cnFunctionSignatures.find(source.value);
            if (method == g_cnFunctionSignatures.end()) return false;
            cnRequireTopLevelMethodAccess(source.value, &context,
                                          source.line, source.column);
            signature.ret = method->second.returnType;
            signature.params = method->second.parameterTypes;
            return true;
        }
        if (!binding.isFunc) return false;
        signature = binding.funcSig;
        return true;
    }
    if (source.kind != "Member" || source.children.size() != 2 ||
        source.children[1].kind != "Identifier") return false;
    if (cnIsClassQualifier(source.children[0], context)) {
        const int classId = g_cnClassIndex.at(source.children[0].value);
        const CnStaticClassFieldInfo* field =
            cnFindClassStaticField(classId, source.children[1].value);
        if (!field || !field->isFunc || field->arrayLength != 0) return false;
        cnRequireMemberAccess(field->visibility, field->ownerClassId,
                              context.currentClassId, context.sourceFile,
                              field->sourceFile, "field", source.children[1].value,
                              source.line, source.column);
        signature = field->funcSig;
        return true;
    }
    const Ty receiver = cnExpressionType(source.children[0], context);
    if (tyIsStruct(receiver) && g_cnInterfaceNames.count(structOf(receiver.sid).name))
        return false;
    const std::string fieldName = cnCanonicalFieldName(receiver, source.children[1].value,
                                                       cnSourceIsEnglish(&context));
    const StructField* field = structFieldOf(receiver, fieldName);
    if (!field || !field->isFunc) return false;
    cnRequireMemberAccess(field->cnVisibility, field->cnOwnerClassId,
                          context.currentClassId, context.sourceFile,
                          field->cnSourceFile, "field", fieldName,
                          source.line, source.column);
    signature = field->funcSig;
    return true;
}

static void cnRequireMemberAccess(int visibility, int ownerClassId, int currentClassId,
                                  const std::string& sourceFile,
                                  const std::string& memberSourceFile,
                                  const char* memberKind, const std::string& memberName,
                                  unsigned line, unsigned column) {
    if (cnMemberAccessible(visibility, ownerClassId, currentClassId,
                           sourceFile, memberSourceFile)) return;
    const std::string owner = ownerClassId >= 0 ? structOf(ownerClassId).name : "<unknown>";
    if (visibility == 1)
        throw Error(loc(line, column, std::string(memberKind) + " '" + memberName +
                        "' is hidden outside class '" + owner + "'"));
    if (visibility == 3)
        throw Error(loc(line, column, std::string(memberKind) + " '" + memberName +
                        "' is restricted to class '" + owner + "' and its subclasses"));
    throw Error(loc(line, column, std::string(memberKind) + " '" + memberName +
                    "' is restricted to its declaring file"));
}

static void cnRequireTopLevelMethodAccess(const std::string& name,
                                          const CnLoweringContext* context,
                                          unsigned line, unsigned column) {
    const auto found = g_cnTopLevelMethods.find(name);
    if (found == g_cnTopLevelMethods.end() || found->second.visibility == 0) return;
    const std::string sourceFile = context ? context->sourceFile : std::string();
    if (sourceFile == *found->second.sourceFile) return;
    const std::string reason = found->second.visibility == 1
        ? " is hidden outside its declaring file" : " is restricted to its declaring file";
    throw Error(loc(line, column, "method '" + name + "'" + reason));
}

static void cnRequireTopLevelGlobalAccess(const std::string& name,
                                          const CnLoweringContext* context,
                                          unsigned line, unsigned column) {
    const auto found = g_cnTopLevelGlobals.find(name);
    if (found == g_cnTopLevelGlobals.end() || found->second.visibility == 0) return;
    const std::string sourceFile = context ? context->sourceFile : std::string();
    if (sourceFile == *found->second.sourceFile) return;
    const std::string reason = found->second.visibility == 1
        ? " is hidden outside its declaring file" : " is restricted to its declaring file";
    throw Error(loc(line, column, "global '" + name + "'" + reason));
}

static void cnRequireMethodCall(const CnClassMethodInfo& method, bool classQualified,
                                const CnLoweringContext* context, const std::string& methodName,
                                unsigned line, unsigned column) {
    if (method.isConstructor)
        throw Error(loc(line, column,
                        "a constructor can only be invoked through its class name"));
    if (method.isStatic && !classQualified)
        throw Error(loc(line, column, "static method '" + methodName +
                        "' must be called through a class name"));
    if (!method.isStatic && classQualified)
        throw Error(loc(line, column, "instance method '" + methodName +
                        "' must be called through an object"));
    cnRequireMemberAccess(method.visibility, method.ownerClassId,
                          context ? context->currentClassId : -1,
                          context ? context->sourceFile : std::string(), method.sourceFile,
                          "method", methodName, line, column);
}

static void cnRequireConstructorAccess(const CnClassMethodInfo* constructor,
                                       int classId, const CnLoweringContext* context,
                                       unsigned line, unsigned column) {
    if (!constructor) return;
    cnRequireMemberAccess(constructor->visibility, classId,
                          context ? context->currentClassId : -1,
                          context ? context->sourceFile : std::string(),
                          constructor->sourceFile, "constructor",
                          structOf(classId).name, line, column);
}

static void cnRequireMethodArity(const CnClassMethodInfo& method,
                                 const aster_cn::Expression& call,
                                 const std::string& methodName) {
    const size_t actual = call.children.empty() ? 0 : call.children.size() - 1;
    const size_t expected = method.parameterTypes.size();
    if (actual != expected)
        throw Error(loc(call.line, call.column,
                        "method '" + methodName + "' expects " + std::to_string(expected) +
                        " argument(s), got " + std::to_string(actual)));
}

static E cnSuperValue(const CnLoweringContext* context, unsigned line, unsigned column) {
    if (!context || context->superType == Ty::Void)
        throw Error(loc(line, column, "super is only supported inside a class with a base class"));
    E thisValue(new Expr(Expr::Var));
    thisValue->name = "__aster_cn_this";
    thisValue->line = line;
    thisValue->col = column;
    E result(new Expr(Expr::Cast));
    result->ty = context->superType;
    result->a = std::move(thisValue);
    result->line = line;
    result->col = column;
    return result;
}

static E cnThisValue(const CnLoweringContext* context, unsigned line, unsigned column) {
    if (!context || context->thisType == Ty::Void)
        throw Error(loc(line, column, "this is only supported inside instance methods"));
    if (context->closureCaptureFields.count("this"))
        return cnClosureCapturedValue(*context, "this", line, column);
    E result(new Expr(Expr::Var));
    result->name = "__aster_cn_this";
    result->line = line;
    result->col = column;
    return result;
}

static Ty cnExpressionType(const aster_cn::Expression& source,
                           const CnLoweringContext& context) {
    static thread_local unsigned depth = 0;
    CnLoweringDepthGuard guard(depth, "expression", source.line, source.column);
    if (source.kind == "Identifier") {
        if (g_enumConsts.count(source.value)) return Ty::I32;
        for (auto scope = context.scopes.rbegin(); scope != context.scopes.rend(); ++scope) {
            const auto found = scope->find(source.value);
            if (found != scope->end())
                return found->second.isArray ? Ty::Ptr : found->second.type;
        }
        if (context.globals) {
            const auto found = context.globals->find(source.value);
            if (found != context.globals->end())
                return found->second.isArray ? Ty::Ptr : found->second.type;
        }
        if (g_cnFunctionSignatures.count(source.value)) return Ty::Ptr;
        throw Error(loc(source.line, source.column, "unknown variable: " + source.value));
    }
    if (source.kind == "TypeName") {
        return cnBackendType(source.value, source.line, source.column);
    }
    if (source.kind == "ThisExpression") {
        if (context.thisType == Ty::Void)
            throw Error(loc(source.line, source.column, "this is only supported inside instance methods"));
        return context.thisType;
    }
    if (source.kind == "SuperExpression") {
        if (context.superType == Ty::Void)
            throw Error(loc(source.line, source.column,
                            "super is only supported inside a class with a base class"));
        return context.superType;
    }
    if (source.kind == "StructLiteral") {
        return cnBackendType(source.value, source.line, source.column);
    }
    if (source.kind == "ClosureExpression")
        return cnClosureExpressionType(source);
    if (source.kind == "Index" && source.children.size() == 2 &&
        source.children[0].kind == "Identifier") {
        const CnBinding binding = context.findBinding(source.children[0].value,
                                                       source.line, source.column);
        if (binding.isArray) return binding.type;
        // D-3 (i): pointer indexing `p[i]` (mainline: a ptr indexes like
        // an array of its element type). A bare `ptr` has no element type,
        // so it reads/writes i32 (the mainline default). A string binding
        // is not a pointer for this purpose (its `k` is Ptr too, so the
        // isString test matters); indexing one still throws below.
        if (!binding.type.isString &&
            (binding.type.k == Ty::Ptr || tyIsPtrToElem(binding.type)))
            return tyIsPtrToElem(binding.type) ? ptrElemType(binding.type) : Ty::I32;
        throw Error(loc(source.line, source.column,
                        "cannot index non-array variable: " + source.children[0].value));
    }
    if (source.kind == "Index" && source.children.size() == 2 &&
        source.children[0].kind == "Member") {
        if (source.children[0].children.size() != 2 ||
            source.children[0].children[1].kind != "Identifier")
            throw Error(loc(source.line, source.column, "invalid array field access"));
        if (cnIsClassQualifier(source.children[0].children[0], context)) {
            const int classId = g_cnClassIndex.at(source.children[0].children[0].value);
            const std::string& memberName = source.children[0].children[1].value;
            const CnStaticClassFieldInfo* staticField =
                cnFindClassStaticField(classId, memberName);
            if (!staticField) {
                const Ty classType = Ty::ptrTo(classId);
                const std::string fieldName = cnCanonicalFieldName(classType, memberName,
                                                                   cnSourceIsEnglish(&context));
                if (structFieldOf(classType, fieldName))
                    throw Error(loc(source.line, source.column,
                                    "instance array field must be accessed through an object: " +
                                    fieldName));
                throw Error(loc(source.line, source.column,
                                "unknown static class field: " + memberName));
            }
            cnRequireMemberAccess(staticField->visibility, staticField->ownerClassId,
                                  context.currentClassId, context.sourceFile,
                                  staticField->sourceFile, "field", memberName,
                                  source.line, source.column);
            if (staticField->arrayLength == 0)
                throw Error(loc(source.line, source.column,
                                "cannot index non-array static field: " + memberName));
            return staticField->type;
        }
        const Ty base = cnExpressionType(source.children[0].children[0], context);
        const std::string fieldName = cnCanonicalFieldName(
            base, source.children[0].children[1].value, cnSourceIsEnglish(&context));
        if (tyIsPtrToStruct(base) &&
            g_cnClassIndex.count(structOf(base.sid).name) &&
            cnFindClassStaticField(base.sid, source.children[0].children[1].value))
            throw Error(loc(source.line, source.column,
                            "static array field must be accessed through a class name: " +
                            source.children[0].children[1].value));
        const StructField* field = structFieldOf(base, fieldName);
        if (!field)
            throw Error(loc(source.line, source.column,
                            noFieldMsg(structOf(structBaseId(base, fieldName)), fieldName)));
        cnRequireMemberAccess(field->cnVisibility, field->cnOwnerClassId,
                              context.currentClassId, context.sourceFile,
                              field->cnSourceFile, "field", fieldName,
                              source.line, source.column);
        if (field->len == 0)
            throw Error(loc(source.line, source.column, "cannot index non-array field: " + fieldName));
        return field->ty;
    }
    if (source.kind == "Member" && source.children.size() == 2 &&
        source.children[1].kind == "Identifier") {
        if (cnIsClassQualifier(source.children[0], context)) {
            const int classId = g_cnClassIndex.at(source.children[0].value);
            const CnStaticClassFieldInfo* field =
                cnFindClassStaticField(classId, source.children[1].value);
            if (!field) {
                const Ty classType = Ty::ptrTo(classId);
                const std::string fieldName = cnCanonicalFieldName(
                    classType, source.children[1].value, cnSourceIsEnglish(&context));
                if (structFieldOf(classType, fieldName))
                    throw Error(loc(source.line, source.column,
                                    "instance field must be accessed through an object: " +
                                    fieldName));
                throw Error(loc(source.line, source.column,
                                "unknown static class field: " + source.children[1].value));
            }
            cnRequireMemberAccess(field->visibility, field->ownerClassId,
                                  context.currentClassId, context.sourceFile,
                                  field->sourceFile, "field", source.children[1].value,
                                  source.line, source.column);
            return field->arrayLength == 0 ? field->type : Ty::Ptr;
        }
        const Ty base = cnExpressionType(source.children[0], context);
        const std::string fieldName = cnCanonicalFieldName(base, source.children[1].value,
                                                           cnSourceIsEnglish(&context));
        if (tyIsPtrToStruct(base) &&
            g_cnClassIndex.count(structOf(base.sid).name) &&
            cnFindClassStaticField(base.sid, source.children[1].value))
            throw Error(loc(source.line, source.column,
                            "static field must be accessed through a class name: " +
                            source.children[1].value));
        const StructField* field = structFieldOf(base, fieldName);
        if (!field)
            throw Error(loc(source.line, source.column,
                            noFieldMsg(structOf(structBaseId(base, fieldName)), fieldName)));
        cnRequireMemberAccess(field->cnVisibility, field->cnOwnerClassId,
                              context.currentClassId, context.sourceFile,
                              field->cnSourceFile, "field", fieldName,
                              source.line, source.column);
        return field->ty;
    }
    if (source.kind == "IntegerLiteral") {
        Expr::LitSuffix suffix = Expr::LSNone;
        (void)cnIntegerValue(source.value, suffix, source.line, source.column);
        if (suffix == Expr::LSU) return Ty::U32;
        if (suffix == Expr::LSL) return Ty::I64;
        if (suffix == Expr::LSUL) return Ty::U64;
        return Ty::I32;
    }
    if (source.kind == "FloatLiteral") return Ty::F64;
    if (source.kind == "BooleanLiteral") return Ty::Bool;
    if (source.kind == "NullLiteral") return Ty::Ptr;
    if (source.kind == "StringLiteral") return Ty::string();
    // B-P2: `@embed` is the address of the file's bytes, `@embed_len`
    // folds to its byte count — the mainline types (Expr::Embed is a
    // ptr, the length is an i32).
    if (source.kind == "Embed") return Ty::Ptr;
    if (source.kind == "EmbedLen") return Ty::I32;
    if (source.kind == "CharacterLiteral") return Ty::I32;
    if (source.kind == "Unary" && source.children.size() == 1) {
        if (source.value == "!") return Ty::Bool;
        if (source.value == "&") return Ty::Ptr;
        if (source.value == "*") return Ty::I32;
        return cnExpressionType(source.children[0], context);
    }
    if (source.kind == "Conditional" && source.children.size() == 3) {
        // P1-5: same type rules as the mainline `?:` (the shared Sema
        // re-checks the lowered Cond as well): bool condition, agreeing
        // arms; the result type is the arms' type.
        const Ty condition = cnExpressionType(source.children[0], context);
        if (condition != Ty::Bool)
            throw Error(loc(source.line, source.column,
                            "the condition of '?:' must be a bool expression"));
        const Ty thenType = cnExpressionType(source.children[1], context);
        const Ty elseType = cnExpressionType(source.children[2], context);
        if (thenType != elseType)
            throw Error(loc(source.line, source.column,
                            "both arms of '?:' must have the same type (got " +
                            tyNameFull(thenType) + " and " + tyNameFull(elseType) + ")"));
        return thenType;
    }
    if (source.kind == "Binary" && source.children.size() == 2) {
        if (source.value == "==" || source.value == "!=" || source.value == "<" ||
            source.value == "<=" || source.value == ">" || source.value == ">=" ||
            source.value == "&&" || source.value == "||") {
            if (source.value == "<" || source.value == "<=" ||
                source.value == ">" || source.value == ">=") {
                const Ty left = cnExpressionType(source.children[0], context);
                const Ty right = cnExpressionType(source.children[1], context);
                if (left.isString || right.isString) {
                    if (!(left.isString && right.isString))
                        throw Error(loc(source.line, source.column,
                                        "string ordering requires two string operands"));
                    return Ty::Bool;
                }
            }
            return Ty::Bool;
        }
        const Ty left = cnExpressionType(source.children[0], context);
        const Ty right = cnExpressionType(source.children[1], context);
        if (tyIsFloat(left) || tyIsFloat(right)) {
            if (left != right)
                throw Error(loc(source.line, source.column,
                                "floating-point operands must have the same type"));
            return left;
        }
        if (left.isString || right.isString) {
            if (source.value == "+" && left.isString && right.isString)
                return Ty::string();
            throw Error(loc(source.line, source.column,
                            "string operations require two strings joined with '+'"));
        }
        if (source.value == "<<" || source.value == ">>") return left;
        return promoteInt(left, right);
    }
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "TypeName") {
        const auto classIt = g_cnClassIndex.find(source.children.front().value);
        if (classIt != g_cnClassIndex.end()) {
            const CnClassMethodInfo* constructor = cnFindClassConstructor(classIt->second);
            cnRequireConstructorAccess(constructor, classIt->second, &context,
                                       source.line, source.column);
            const size_t actual = source.children.size() - 1;
            const size_t expected = constructor ? constructor->parameterTypes.size() : 0;
            if (actual != expected)
                throw Error(loc(source.line, source.column,
                                "class constructor for '" + source.children.front().value +
                                "' expects " + std::to_string(expected) +
                                " argument(s), got " + std::to_string(actual)));
            return Ty::ptrTo(classIt->second);
        }
        if (source.children.size() != 2)
            throw Error(loc(source.line, source.column, "a type cast requires exactly one argument"));
        return cnBackendType(source.children.front().value, source.line, source.column);
    }
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "Identifier") {
        const auto classIt = g_cnClassIndex.find(source.children.front().value);
        if (classIt != g_cnClassIndex.end() &&
            cnIsClassQualifier(source.children.front(), context)) {
            const CnClassMethodInfo* constructor = cnFindClassConstructor(classIt->second);
            cnRequireConstructorAccess(constructor, classIt->second, &context,
                                       source.line, source.column);
            const size_t actual = source.children.size() - 1;
            const size_t expected = constructor ? constructor->parameterTypes.size() : 0;
            if (actual != expected)
                throw Error(loc(source.line, source.column,
                                "class constructor for '" + source.children.front().value +
                                "' expects " + std::to_string(expected) +
                                " argument(s), got " + std::to_string(actual)));
            return Ty::ptrTo(classIt->second);
        }
    }
    if (source.kind == "Call" && !source.children.empty()) {
        Ty closureType;
        if (cnClosureValueType(source.children.front(), context, closureType)) {
            const auto closure = g_cnClosureTypes.at(closureType.sid);
            const size_t actual = source.children.size() - 1;
            if (actual != closure.parameters.size())
                throw Error(loc(source.line, source.column,
                                "closure expects " + std::to_string(closure.parameters.size()) +
                                " argument(s), got " + std::to_string(actual)));
            return closure.returnType;
        }
        FuncSig functionSignature;
        if (cnFunctionValueSignature(source.children.front(), context, functionSignature)) {
            const size_t actual = source.children.size() - 1;
            if (actual != functionSignature.params.size())
                throw Error(loc(source.line, source.column,
                                "function pointer expects " +
                                std::to_string(functionSignature.params.size()) +
                                " argument(s), got " + std::to_string(actual)));
            return functionSignature.ret;
        }
    }
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "Member" &&
        source.children.front().children.size() == 2 &&
        source.children.front().children[1].kind == "Identifier") {
        const auto& member = source.children.front();
        const bool classQualified = cnIsClassQualifier(member.children[0], context);
        const Ty receiver = classQualified
            ? Ty::ptrTo(g_cnClassIndex.at(member.children[0].value))
            : cnExpressionType(member.children[0], context);
        if (!classQualified && tyIsStruct(receiver) &&
            g_cnInterfaceNames.count(structOf(receiver.sid).name)) {
            const auto methods = g_cnInterfaceMethods.find(structOf(receiver.sid).name);
            if (methods == g_cnInterfaceMethods.end())
                throw Error(loc(source.line, source.column, "unknown interface"));
            const auto method = methods->second.find(member.children[1].value);
            if (method == methods->second.end())
                throw Error(loc(source.line, source.column,
                                "unknown interface method: " + member.children[1].value));
            cnRequireMethodArity(method->second, source, member.children[1].value);
            return method->second.returnType;
        }
        if (!tyIsPtrToStruct(receiver) || !g_cnClassIndex.count(structOf(receiver.sid).name))
            throw Error(loc(source.line, source.column, "member calls require a class object"));
        const CnClassMethodInfo* method =
            cnFindClassMethod(receiver.sid, member.children[1].value);
        if (!method)
            throw Error(loc(source.line, source.column,
                            "unknown class method: " + member.children[1].value));
        cnRequireMethodCall(*method, classQualified, &context,
                            member.children[1].value, source.line, source.column);
        cnRequireMethodArity(*method, source, member.children[1].value);
        return method->returnType;
    }
    // D-3 (i): mainline memory intrinsics (Sema ~9130) and sizeof(Type).
    // The bilingual stdlib and framework call them, and a user function of
    // the same name shadows the builtin (as in the mainline), so they only
    // apply when no user method of that name exists. Arity is checked
    // here; the argument's pointer-ness is left to the shared Sema,
    // because this function's own Binary rule types `ptr + i32` as i32
    // (promoteInt), so a ptr check here would reject valid uses.
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "Identifier") {
        const std::string& builtin = source.children.front().value;
        const bool shadowed =
            (context.methodSignatures &&
             context.methodSignatures->find(builtin) != context.methodSignatures->end()) ||
            (context.methodReturns &&
             context.methodReturns->find(builtin) != context.methodReturns->end());
        if (!shadowed) {
            const size_t actual = source.children.size() - 1;
            if (builtin == "load_u8" || builtin == "load_u16") {
                if (actual != 1)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects exactly one ptr argument"));
                return Ty::I32;
            }
            if (builtin == "load_i64") {
                if (actual != 1)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects exactly one ptr argument"));
                return Ty::I64;
            }
            if (builtin == "load_ptr") {
                if (actual != 1)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects exactly one ptr argument"));
                return Ty::Ptr;
            }
            if (builtin == "store_u8" || builtin == "store_u16") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (ptr, i32)"));
                return Ty::I32;
            }
            if (builtin == "store_i64") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (ptr, i64)"));
                return Ty::I64;
            }
            if (builtin == "write" || builtin == "read") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, buf: ptr, len: i32)"));
                return Ty::I32;
            }
            if (builtin == "openat") {
                if (actual != 4)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, path: ptr, flags: i32, mode: i32)"));
                return Ty::I32;
            }
            if (builtin == "close") {
                if (actual != 1)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32)"));
                return Ty::I32;
            }
            if (builtin == "fstat") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, buf: ptr)"));
                return Ty::I32;
            }
            if (builtin == "mmap") {
                if (actual != 6)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (addr: ptr, length: i64, prot: i32, flags: i32, fd: i32, offset: i64)"));
                return Ty::Ptr;
            }
            if (builtin == "brk") {
                if (actual != 1)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (addr: ptr)"));
                return Ty::Ptr;
            }
            if (builtin == "mkdirat") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (dirfd: i32, path: ptr, mode: i32)"));
                return Ty::I32;
            }
            if (builtin == "unlinkat") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (dirfd: i32, path: ptr, flags: i32)"));
                return Ty::I32;
            }
            if (builtin == "renameat") {
                if (actual != 4)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (olddirfd: i32, oldpath: ptr, newdirfd: i32, newpath: ptr)"));
                return Ty::I32;
            }
            if (builtin == "faccessat") {
                if (actual != 4)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (dirfd: i32, path: ptr, mode: i32, flags: i32)"));
                return Ty::I32;
            }
            if (builtin == "nanosleep") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (req: ptr, rem: ptr)"));
                return Ty::I32;
            }
            // Linux 基本库 network/signal syscalls; all
            // answer i32 (fd / 0 / byte count / -errno).
            if (builtin == "socket") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (domain: i32, type: i32, protocol: i32)"));
                return Ty::I32;
            }
            if (builtin == "bind") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, addr: ptr, addrlen: i32)"));
                return Ty::I32;
            }
            if (builtin == "listen") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, backlog: i32)"));
                return Ty::I32;
            }
            if (builtin == "accept4") {
                if (actual != 4)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, addr: ptr, addrlen: ptr, flags: i32)"));
                return Ty::I32;
            }
            if (builtin == "connect") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, addr: ptr, addrlen: i32)"));
                return Ty::I32;
            }
            if (builtin == "getsockname") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, addr: ptr, addrlen: ptr)"));
                return Ty::I32;
            }
            if (builtin == "sendto") {
                if (actual != 6)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, buf: ptr, len: i32, flags: i32, addr: ptr, addrlen: i32)"));
                return Ty::I32;
            }
            if (builtin == "recvfrom") {
                if (actual != 6)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, buf: ptr, len: i32, flags: i32, addr: ptr, addrlen: ptr)"));
                return Ty::I32;
            }
            if (builtin == "setsockopt") {
                if (actual != 5)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, level: i32, optname: i32, optval: ptr, optlen: i32)"));
                return Ty::I32;
            }
            if (builtin == "getsockopt") {
                if (actual != 5)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, level: i32, optname: i32, optval: ptr, optlen: ptr)"));
                return Ty::I32;
            }
            if (builtin == "__aster_cn_t_fcntl") {
                if (actual != 3)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fd: i32, cmd: i32, arg: i64)"));
                return Ty::I32;
            }
            if (builtin == "__aster_cn_t_ppoll") {
                if (actual != 5)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (fds: ptr, nfds: i32, timeout: ptr, sigmask: ptr, sigsetsize: i64)"));
                return Ty::I32;
            }
            if (builtin == "kill") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (pid: i32, sig: i32)"));
                return Ty::I32;
            }
            if (builtin == "rt_sigaction") {
                if (actual != 4)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (sig: i32, act: ptr, oact: ptr, sigsetsize: i64)"));
                return Ty::I32;
            }
            if (builtin == "getpid") {
                if (actual != 0)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects no arguments"));
                return Ty::I32;
            }
            if (builtin == "__aster_cn_t_rt_sigreturn") {
                if (actual != 0)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects no arguments"));
                return Ty::I32;
            }
            if (builtin == "clock_gettime") {
                if (actual != 2)
                    throw Error(loc(source.line, source.column,
                                    builtin + " expects (clockid: i32, tp: ptr)"));
                return Ty::I32;
            }
            if (builtin == "sizeof" && actual == 1 &&
                (source.children[1].kind == "Identifier" ||
                 source.children[1].kind == "TypeName")) {
                try {
                    (void)cnBackendType(source.children[1].value,
                                        source.children[1].line,
                                        source.children[1].column);
                    return Ty::I32;
                } catch (const Error&) {
                    // Not a type name: the sizeof(variable) form, which
                    // the bilingual frontend does not implement; fall
                    // through to the unknown-call error below.
                }
            }
        }
    }
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "Identifier" && context.methodReturns) {
        if (context.methodSignatures) {
            const auto signature = context.methodSignatures->find(source.children.front().value);
            if (signature != context.methodSignatures->end()) {
                const size_t actual = source.children.size() - 1;
                if (actual != signature->second.parameterTypes.size())
                    throw Error(loc(source.line, source.column,
                                    "method '" + source.children.front().value + "' expects " +
                                    std::to_string(signature->second.parameterTypes.size()) +
                                    " argument(s), got " + std::to_string(actual)));
                return signature->second.returnType;
            }
        }
        const auto found = context.methodReturns->find(source.children.front().value);
        if (found != context.methodReturns->end()) {
            cnRequireTopLevelMethodAccess(source.children.front().value, &context,
                                          source.line, source.column);
            return found->second;
        }
    }
    // D-3 (i): call through a bare ptr value (e.g. a `cmp: ptr`
    // comparator parameter): the mainline answers the i32 default for an
    // indirect call through an untyped pointer. (Again `Ty::Ptr` is the
    // Kind, so spell out the fields: a string callee is not a bare ptr.)
    if (source.kind == "Call" && !source.children.empty() &&
        source.children.front().kind == "Identifier") {
        const Ty calleeType = cnExpressionType(source.children.front(), context);
        if (calleeType.k == Ty::Ptr && !calleeType.isString) return Ty::I32;
    }
    throw Error(loc(source.line, source.column,
                    "cannot determine the type of this expression for match lowering"));
}

static void cnValidateClosureExpression(const aster_cn::Expression& expression,
                                        const CnLoweringContext& context) {
    if (expression.kind == "Unary" && expression.value == "&" &&
        expression.children.size() == 1 &&
        expression.children[0].kind == "Identifier") {
        CnBinding binding;
        if (context.findLocalBinding(expression.children[0].value, binding) &&
            binding.isClosureCapture)
            throw Error(loc(expression.line, expression.column,
                            "cannot take the address of a closure capture: " +
                            expression.children[0].value));
    }
    if (expression.kind == "Assignment" && expression.children.size() == 2) {
        (void)cnExpressionType(expression.children[0], context);
        cnValidateClosureExpression(expression.children[1], context);
        return;
    }
    if (expression.kind == "ArrayLiteral") {
        for (const auto& child : expression.children)
            cnValidateClosureExpression(child, context);
        return;
    }
    (void)cnExpressionType(expression, context);
    const size_t firstArgument = expression.kind == "Call" ? 1 : 0;
    for (size_t index = firstArgument; index < expression.children.size(); ++index)
        cnValidateClosureExpression(expression.children[index], context);
}

static void cnRequireCondition(const aster_cn::Expression& expression,
                              const CnLoweringContext& context) {
    const Ty type = cnExpressionType(expression, context);
    if (type != Ty::Bool && !tyIsInteger(type))
        throw Error(loc(expression.line, expression.column,
                        "condition must be bool or integer"));
}

static E cnConditionToAster(const aster_cn::Expression& source,
                            CnLoweringContext& context,
                            std::vector<Stmt>& prefix) {
    // Both callers run cnRequireCondition on the same expression first, so
    // the condition is Bool or an integer here and lowers unchanged
    // (nonzero integers are truthy, matching the mainline condition rule).
    // Pointer and float conditions are rejected before reaching this
    // function, so there is no != 0 comparison to emit.
    return cnLowerStatementExpression(source, context.strings, context, prefix);
}

static E cnEnumDefaultValue(Ty type, unsigned line, unsigned column) {
    if (type.k != Ty::Enum) throw Error("internal error: enum default requested for a non-enum type");
    const EnumDef& definition = enumOf(type.sid);
    if (definition.consts.empty())
        throw Error(loc(line, column, "enum " + definition.name + " has no default value"));
    E value(new Expr(Expr::Num, static_cast<uint64_t>(definition.consts.front().value)));
    value->enumConst = true;
    value->line = line;
    value->col = column;
    return value;
}

static E cnDefaultValue(Ty type, unsigned line, unsigned column) {
    if (type.k == Ty::Enum) return cnEnumDefaultValue(type, line, column);
    if (type == Ty::Ptr) {
        E value(new Expr(Expr::Num, 0));
        value->line = line; value->col = column;
        return value;
    }
    if (type == Ty::Bool) {
        E value(new Expr(Expr::Num, 0));
        value->boolLit = true; value->line = line; value->col = column;
        return value;
    }
    if (type == Ty::F32 || type == Ty::F64) {
        E value(new Expr(Expr::Num));
        value->isFloat = true; value->fv = 0.0; value->line = line; value->col = column;
        if (type == Ty::F32) {
            E cast(new Expr(Expr::Cast));
            cast->ty = Ty::F32;
            cast->a = std::move(value);
            cast->line = line; cast->col = column;
            return cast;
        }
        return value;
    }
    if (type == Ty::Void)
        throw Error(loc(line, column, "void cannot be used as a local variable type"));
    E value(new Expr(Expr::Num, 0));
    value->line = line; value->col = column;
    return value;
}

static bool cnInterfaceExtendsOrSame(const std::string& derived,
                                     const std::string& target) {
    std::set<std::string> visited;
    std::string current = derived;
    while (!current.empty() && visited.insert(current).second) {
        if (current == target) return true;
        const auto base = g_cnInterfaceBase.find(current);
        if (base == g_cnInterfaceBase.end()) break;
        current = base->second;
    }
    return false;
}

static int cnClassImplementationForInterface(int classSid, const std::string& interfaceName) {
    for (int current = classSid;;) {
        const auto implemented = g_cnClassInterface.find(current);
        if (implemented != g_cnClassInterface.end() &&
            cnInterfaceExtendsOrSame(implemented->second, interfaceName))
            return current;
        const auto base = g_cnClassBase.find(current);
        if (base == g_cnClassBase.end()) break;
        current = base->second;
    }
    return -1;
}

static uint32_t cnClassFieldArrayLength(const aster_cn::StructFieldDeclaration& field) {
    if (field.arrayDimensions.empty()) return 0;
    if (field.arrayDimensions.size() != 1)
        throw Error(loc(field.line, field.column,
                        "the current compiler backend supports one-dimensional class array fields"));
    Expr::LitSuffix suffix = Expr::LSNone;
    const uint64_t length = cnIntegerValue(field.arrayDimensions.front(), suffix,
                                           field.line, field.column);
    if (suffix != Expr::LSNone || length == 0 || length > kMaxNonFrameArrayElements)
        throw Error(loc(field.line, field.column,
                        "array field length must be between 1 and "+std::to_string(kMaxNonFrameArrayElements)));
    return static_cast<uint32_t>(length);
}

static bool cnFunctionSignaturesMatch(const FuncSig& expected, const FuncSig& actual) {
    if (expected.ret != actual.ret || expected.params.size() != actual.params.size())
        return false;
    for (size_t index = 0; index < expected.params.size(); ++index)
        if (expected.params[index] != actual.params[index]) return false;
    return true;
}

static std::string cnClassFieldInitializerTypeError(
    const aster_cn::StructFieldDeclaration& field, Ty target, Ty actual) {
    if (field.sourceLanguage == aster_cn::Language::Zh)
        return "类字段 '" + field.name + "' 的初值类型不匹配：需要 " +
            tyNameFull(target) + "，实际为 " + tyNameFull(actual);
    return "type mismatch initializing class field '" + field.name +
        "': expected " + tyNameFull(target) + ", got " + tyNameFull(actual);
}

// v0.23.82-dev [fv-init] (A): R(source) for a class-field initializer —
// the signature of the fn the initializer's value returns, when it
// returns one. G (cnReturnedFunctionSignature) answers it for a Call
// (through its callee's second-order slot), a Member read and an array
// element read — but NOT for a bare function name, where G's Identifier
// arm gives the first-order slot (S of the call result), which is
// exactly R of the bare name (R of a name is S of calling it), so the
// function case is read directly from its first-order slot here. A
// variable's R is its Binding return slot, which G's Identifier arm
// does give, and is read the same way here. A Deref source has no arm
// anywhere and stays unchecked — the one blind shape under (A).
static bool cnInitializerReturnFunctionSignature(const aster_cn::Expression& source,
                                                 const CnLoweringContext& context,
                                                 FuncSig& signature) {
    if (source.kind == "Call") {
        return cnReturnedFunctionSignature(source, context, signature);
    }
    if (source.kind == "Identifier") {
        CnBinding binding;
        if (context.findLocalBinding(source.value, binding)) {
            if (!binding.returnIsFunc) return false;
            signature = binding.returnFuncSig;
            return true;
        }
        if (context.globals) {
            const auto global = context.globals->find(source.value);
            if (global != context.globals->end()) {
                if (!global->second.returnIsFunc) return false;
                signature = global->second.returnFuncSig;
                return true;
            }
        }
        const auto method = g_cnFunctionSignatures.find(source.value);
        if (method == g_cnFunctionSignatures.end()) return false;
        // A bare function name: R of the name is S of calling it — the
        // first-order slot, not the second. `取回调` returns a 回调, so
        // R(取回调) is 回调, the entry `returnFuncSig` holds; the
        // second-order slot would hold what the returned fn returns (a
        // third order for the bare name), which `取回调` does not even
        // have. The Call case above is the one that reads the second
        // order, through G's Call arm.
        if (!method->second.returnIsFunc) return false;
        cnRequireTopLevelMethodAccess(source.value, &context, source.line, source.column);
        signature = method->second.returnFuncSig;
        return true;
    }
    if (source.kind == "Member" || source.kind == "Index") {
        return cnReturnedFunctionSignature(source, context, signature);
    }
    return false;
}

static void cnValidateClassFieldInitializerValue(
    const aster_cn::Expression& source,
    const aster_cn::StructFieldDeclaration& field,
    Ty target,
    const CnLoweringContext& context) {
    if (source.kind == "ArrayLiteral")
        throw Error(loc(source.line, source.column,
                        "array literals can only initialize fixed array fields"));
    const Ty actual = cnExpressionType(source, context);
    FuncSig expectedFuncSig;
    bool fieldIsFunc = cnPointerElementFunctionSignature(field.typeName, target,
                                                         field.line, field.column,
                                                         expectedFuncSig);
    if (fieldIsFunc) {
        if (source.kind == "NullLiteral") return;
        FuncSig actualFuncSig;
        if (!cnFunctionValueSignature(source, context, actualFuncSig) ||
            !cnFunctionSignaturesMatch(expectedFuncSig, actualFuncSig))
            throw Error(loc(source.line, source.column,
                            field.sourceLanguage == aster_cn::Language::Zh
                                ? "类字段 '" + field.name + "' 的函数签名不匹配"
                                : "function signature mismatch initializing class field '" +
                                    field.name + "'"));
        // v0.23.82-dev [fv-init] (A): and one order deeper — when the
        // field's fn type itself returns a fn, the initializer's R has
        // to match the field's return signature too. The slot's R comes
        // from cnVariableReturnFunctionSignature (the helper the Binding
        // fill uses); R(source) is cnInitializerReturnFunctionSignature
        // below. A source with no known R is unchecked, as at S.
        FuncSig expectedReturnFuncSig;
        if (cnVariableReturnFunctionSignature(field.typeName, target, field.line, field.column,
                                              expectedReturnFuncSig)) {
            FuncSig actualReturnFuncSig;
            if (cnInitializerReturnFunctionSignature(source, context, actualReturnFuncSig) &&
                !cnFunctionSignaturesMatch(expectedReturnFuncSig, actualReturnFuncSig))
                throw Error(loc(source.line, source.column,
                                field.sourceLanguage == aster_cn::Language::Zh
                                    ? "类字段 '" + field.name + "' 的函数签名不匹配"
                                    : "function signature mismatch initializing class field '" +
                                        field.name + "'"));
        }
        return;
    }

    if (cnIsInterfaceType(target) && actual != target &&
        source.kind != "NullLiteral") {
        if (tyIsPtrToStruct(actual) && g_cnClassIndex.count(structOf(actual.sid).name) &&
            cnClassImplementationForInterface(actual.sid, structOf(target.sid).name) >= 0)
            return;
        throw Error(loc(source.line, source.column,
                        cnClassFieldInitializerTypeError(field, target, actual)));
    }

    // Run the same target conversion path as an emitted initializer, but keep
    // generated strings, adapters, and constructor requests out of the output.
    std::vector<Global> validationGlobals;
    std::vector<Function> validationFunctions;
    CnStringPool validationStrings;
    validationStrings.globals = &validationGlobals;
    validationStrings.functions = &validationFunctions;
    CnLoweringContext validationContext = context;
    validationContext.strings = &validationStrings;
    std::vector<Stmt> prefix;
    E lowered = cnLowerStatementExpressionAs(source, target, &validationStrings,
                                               validationContext, prefix);

    if (cnIsInterfaceType(target)) return;
    if (actual == target || cnClassPointerCanUpcast(target, actual) ||
        tyAssignable(target, actual, *lowered))
        return;
    throw Error(loc(source.line, source.column,
                    cnClassFieldInitializerTypeError(field, target, actual)));
}

static bool cnArrayArgumentInfo(const aster_cn::Expression& source,
                                const CnLoweringContext& context,
                                Ty& elementType, uint32_t& length) {
    if (source.kind == "Identifier") {
        CnBinding binding;
        bool found = context.findLocalBinding(source.value, binding);
        if (!found && context.globals) {
            const auto global = context.globals->find(source.value);
            if (global != context.globals->end()) {
                binding = global->second;
                found = true;
            }
        }
        if (found && binding.isArray) {
            elementType = binding.type;
            length = binding.arrayLength;
            return true;
        }
        return false;
    }
    if (source.kind != "Member" || source.children.size() != 2 ||
        source.children[1].kind != "Identifier")
        return false;
    const std::string& memberName = source.children[1].value;
    if (cnIsClassQualifier(source.children[0], context)) {
        const int classId = g_cnClassIndex.at(source.children[0].value);
        const CnStaticClassFieldInfo* field =
            cnFindClassStaticField(classId, memberName);
        if (!field || field->arrayLength == 0) return false;
        elementType = field->type;
        length = field->arrayLength;
        return true;
    }
    const Ty base = cnExpressionType(source.children[0], context);
    const std::string fieldName = cnCanonicalFieldName(base, memberName,
                                                       cnSourceIsEnglish(&context));
    const StructField* field = structFieldOf(base, fieldName);
    if (!field || field->len == 0) return false;
    elementType = field->ty;
    length = field->len;
    return true;
}

static E cnExpressionToAsterAs(const aster_cn::Expression& source, Ty target,
                               CnStringPool* strings, const CnLoweringContext* context,
                               const std::vector<uint32_t>* expectedArrayDimensions) {
    const Ty actual = cnExpressionType(source, *context);
    // D-3 (i): a string literal decays to a plain pointer when the target
    // is one (`f("lit")` with `f(p: ptr)`, `let p: ptr<u8> = "lit"`).
    // The mainline types native literals as plain ptr values; the CN
    // lowering marks every literal a string value, which ptrToAssignable
    // refuses (isString mismatch). Clearing the flag on the lowered
    // literal is the decay: the bytes and the global are unchanged. Only
    // a bare ptr and a 1-byte-element pointer decay; a string never decays
    // (note `Ty::Ptr` here is the Kind, so `target == Ty::Ptr` would also
    // match a string target — the bare-pointer test spells out the
    // fields instead).
    const bool targetIsBarePtr = target.k == Ty::Ptr && !target.isString &&
        target.sid < 0 && !tyIsPtrToElem(target);
    if (source.kind == "StringLiteral" && actual.isString &&
        (targetIsBarePtr ||
         (tyIsPtrToElem(target) &&
          (ptrElemType(target) == Ty::U8 || ptrElemType(target) == Ty::Char)))) {
        E lowered = cnExpressionToAster(source, strings, context);
        lowered->isStringValue = false;
        return lowered;
    }
    Ty arrayElementType = Ty::Void;
    uint32_t arrayLength = 0;
    if (tyIsPtrToElem(target) && cnArrayArgumentInfo(
            source, *context, arrayElementType, arrayLength)) {
        if (arrayElementType != ptrElemType(target))
            throw Error(loc(source.line, source.column,
                            "array argument element type mismatch: expected " +
                            tyNameFull(ptrElemType(target)) + ", got " +
                            tyNameFull(arrayElementType)));
        if (expectedArrayDimensions && !expectedArrayDimensions->empty() &&
            (expectedArrayDimensions->size() != 1 ||
             arrayLength != expectedArrayDimensions->front()))
            throw Error(loc(source.line, source.column,
                            "array argument length mismatch: expected " +
                            std::to_string(expectedArrayDimensions->front()) +
                            ", got " + std::to_string(arrayLength)));
    }
    if (target == actual) return cnExpressionToAster(source, strings, context);
    if (cnIsInterfaceType(target)) {
        E value(new Expr(Expr::StructLit));
        value->name = structOf(target.sid).name;
        if (source.kind == "NullLiteral") {
            value->args.emplace_back(new Expr(Expr::Num, 0));
            value->args.emplace_back(new Expr(Expr::Num, 0));
            return value;
        }
        if (cnIsInterfaceType(actual)) {
            if (!cnInterfaceExtendsOrSame(structOf(actual.sid).name,
                                          structOf(target.sid).name))
                throw Error(loc(source.line, source.column,
                                "cannot convert interface " + structOf(actual.sid).name +
                                " to interface " + structOf(target.sid).name));
            if (source.kind == "Call") {
                if (!strings || !strings->functions)
                    throw Error(loc(source.line, source.column,
                                    "interface upcast call has no lowering context"));
                // Aggregate calls return their two words in registers, so the
                // parent view must be built in a frame before selecting fields.
                const std::pair<int, int> key{actual.sid, target.sid};
                auto upcast = strings->interfaceUpcasts.find(key);
                if (upcast == strings->interfaceUpcasts.end()) {
                    std::string functionName;
                    do {
                        functionName = "__aster_cn_interface_upcast_" +
                            std::to_string(strings->nextInterfaceUpcast++);
                    } while (g_cnReservedSourceNames.count(functionName));
                    g_cnReservedSourceNames.insert(functionName);

                    Function function;
                    function.name = functionName;
                    function.sourceFile = !source.sourceFile.empty() ? source.sourceFile
                        : (context && !context->sourceFile.empty() ? context->sourceFile : std::string());
                    function.line = source.line;
                    function.col = source.column;
                    function.retType = target;
                    const std::string parameterName = "__aster_cn_interface_value";
                    function.params.push_back(parameterName);
                    function.paramTypes.push_back(actual);
                    function.paramPtr.push_back(false);
                    function.paramBool.push_back(false);
                    function.paramDims.emplace_back();
                    function.paramFuncSig.emplace_back();
                    function.paramIsFunc.push_back(false);
                    // v0.23.82-dev [fv]: keep the return vectors aligned —
                    // the synthetic interface-value parameter is not a fn.
                    function.paramReturnFuncSig.emplace_back();
                    function.paramReturnIsFunc.push_back(false);

                    E converted(new Expr(Expr::StructLit));
                    converted->name = structOf(target.sid).name;
                    for (const char* fieldName : {"__aster_cn_object", "__aster_cn_vtable"}) {
                        E field(new Expr(Expr::Field));
                        field->a = cnNamedValue(parameterName, source.line, source.column);
                        field->name = fieldName;
                        field->line = source.line;
                        field->col = source.column;
                        converted->args.push_back(std::move(field));
                    }
                    Stmt returned(Stmt::Return);
                    returned.line = source.line;
                    returned.col = source.column;
                    returned.expr = std::move(converted);
                    function.body.push_back(std::move(returned));
                    strings->functions->push_back(std::move(function));

                    CnFunctionSignature signature;
                    signature.returnType = target;
                    signature.parameterTypes.push_back(actual);
                    signature.parameterDims.emplace_back();
                    signature.parameterFuncSigs.emplace_back();
                    signature.parameterIsFunc.push_back(false);
                    g_cnFunctionSignatures.emplace(functionName, std::move(signature));
                    upcast = strings->interfaceUpcasts.emplace(key, functionName).first;
                }
                E call(new Expr(Expr::Call));
                call->name = upcast->second;
                call->line = source.line;
                call->col = source.column;
                call->args.push_back(cnExpressionToAster(source, strings, context));
                return call;
            }
            E object(new Expr(Expr::Field));
            object->a = cnExpressionToAster(source, strings, context);
            object->name = "__aster_cn_object";
            E table(new Expr(Expr::Field));
            table->a = cnExpressionToAster(source, strings, context);
            table->name = "__aster_cn_vtable";
            value->args.push_back(std::move(object));
            value->args.push_back(std::move(table));
            return value;
        }
        if (!tyIsPtrToStruct(actual) || !g_cnClassIndex.count(structOf(actual.sid).name))
            throw Error(loc(source.line, source.column,
                            "cannot convert " + tyNameFull(actual) + " to interface " +
                            structOf(target.sid).name));
        const int implementation = cnClassImplementationForInterface(
            actual.sid, structOf(target.sid).name);
        if (implementation < 0)
            throw Error(loc(source.line, source.column,
                            "class " + structOf(actual.sid).name + " does not implement interface " +
                            structOf(target.sid).name));
        value->args.push_back(cnExpressionToAster(source, strings, context));
        E table(new Expr(Expr::AddrOf));
        table->a.reset(new Expr(Expr::Var));
        table->a->name = g_cnInterfaceTableGlobals.at({implementation, structOf(target.sid).name});
        value->args.push_back(std::move(table));
        return value;
    }
    return cnExpressionToAster(source, strings, context);
}

static bool cnExpressionNeedsInterfaceConversion(const aster_cn::Expression& source,
                                                 Ty target,
                                                 const CnLoweringContext& context) {
    const Ty actual = cnExpressionType(source, context);
    if (cnIsInterfaceType(target) && actual != target) {
        if (source.kind == "NullLiteral") return true;
        if (cnIsInterfaceType(actual) &&
            cnInterfaceExtendsOrSame(structOf(actual.sid).name, structOf(target.sid).name))
            return true;
        if (tyIsPtrToStruct(actual) && g_cnClassIndex.count(structOf(actual.sid).name))
            return true;
    }
    if (source.kind != "StructLiteral" || !tyIsStruct(target) || actual.sid != target.sid)
        return false;
    const StructDef& definition = structOf(target.sid);
    if (definition.isUnion || source.children.size() != definition.fields.size()) return false;
    for (size_t index = 0; index < source.children.size(); ++index)
        if (cnExpressionNeedsInterfaceConversion(source.children[index],
                                                 definition.fields[index].ty, context))
            return true;
    return false;
}

static std::vector<Stmt> cnStatementsToAster(const std::vector<aster_cn::Statement>& source,
                                            CnLoweringContext& context);

static E cnCast(E value, Ty target, unsigned line, unsigned column) {
    E cast(new Expr(Expr::Cast));
    cast->ty = target;
    cast->a = std::move(value);
    cast->line = line;
    cast->col = column;
    return cast;
}

static E cnNamedValue(const std::string& name, unsigned line, unsigned column) {
    E value(new Expr(Expr::Var));
    value->name = name;
    value->line = line;
    value->col = column;
    return value;
}

static E cnStructFieldPath(const std::string& root, const std::vector<std::string>& path,
                           unsigned line, unsigned column,
                           const uint32_t* rootIndex = nullptr) {
    E value;
    if (rootIndex) {
        value.reset(new Expr(Expr::Index));
        value->name = root;
        value->a.reset(new Expr(Expr::Num, *rootIndex));
        value->line = line;
        value->col = column;
    } else {
        value = cnNamedValue(root, line, column);
    }
    for (const auto& fieldName : path) {
        E field(new Expr(Expr::Field));
        field->a = std::move(value);
        field->name = fieldName;
        field->line = line;
        field->col = column;
        value = std::move(field);
    }
    return value;
}

static E cnStructFieldArrayElement(const std::string& root,
                                   const std::vector<std::string>& path, uint32_t index,
                                   unsigned line, unsigned column,
                                   const uint32_t* rootIndex = nullptr) {
    E element(new Expr(Expr::Index));
    element->a = cnStructFieldPath(root, path, line, column, rootIndex);
    element->b.reset(new Expr(Expr::Num, index));
    element->line = line;
    element->col = column;
    return element;
}

static void cnAppendStructStringDefaults(std::vector<Stmt>& output, const std::string& root,
                                         Ty type, std::vector<std::string>& path,
                                         CnStringPool* strings, unsigned line, unsigned column,
                                         const uint32_t* rootIndex = nullptr) {
    if (!tyIsStruct(type)) return;
    for (const auto& field : structOf(type.sid).fields) {
        path.push_back(field.name);
        if (field.isString && field.len == 0) {
            Stmt assignment(Stmt::FieldAssign);
            assignment.line = line;
            assignment.col = column;
            assignment.idx = cnStructFieldPath(root, path, line, column, rootIndex);
            assignment.expr = cnEmptyStringValue(strings, line, column);
            output.push_back(std::move(assignment));
        } else if (field.isString && field.len != 0) {
            for (uint32_t index = 0; index < field.len; ++index) {
                Stmt assignment(Stmt::FieldAssign);
                assignment.line = line;
                assignment.col = column;
                assignment.idx = cnStructFieldArrayElement(root, path, index, line, column,
                                                          rootIndex);
                assignment.expr = cnEmptyStringValue(strings, line, column);
                output.push_back(std::move(assignment));
            }
        } else if (tyIsStruct(field.ty)) {
            cnAppendStructStringDefaults(output, root, field.ty, path, strings,
                                         line, column, rootIndex);
        }
        path.pop_back();
    }
}

static void cnAppendStructEnumDefaults(std::vector<Stmt>& output, const std::string& root,
                                       Ty type, std::vector<std::string>& path,
                                       unsigned line, unsigned column,
                                       const uint32_t* rootIndex = nullptr) {
    if (!tyIsStruct(type)) return;
    for (const auto& field : structOf(type.sid).fields) {
        path.push_back(field.name);
        if (field.ty.k == Ty::Enum) {
            for (uint32_t index = 0; index < std::max<uint32_t>(field.len, 1); ++index) {
                Stmt assignment(Stmt::FieldAssign);
                assignment.line = line;
                assignment.col = column;
                assignment.idx = field.len == 0
                    ? cnStructFieldPath(root, path, line, column, rootIndex)
                    : cnStructFieldArrayElement(root, path, index, line, column, rootIndex);
                assignment.expr = cnEnumDefaultValue(field.ty, line, column);
                output.push_back(std::move(assignment));
            }
        } else if (tyIsStruct(field.ty)) {
            cnAppendStructEnumDefaults(output, root, field.ty, path, line, column, rootIndex);
        }
        path.pop_back();
    }
}


static E cnObjectPathExpr(const std::string& root,
                          const std::vector<CnObjectPathPart>& path,
                          unsigned line, unsigned column) {
    E value = cnNamedValue(root, line, column);
    for (const auto& part : path) {
        if (part.index) {
            E element(new Expr(Expr::Index));
            element->a = std::move(value);
            element->b.reset(new Expr(Expr::Num, part.element));
            element->line = line;
            element->col = column;
            value = std::move(element);
        } else {
            E field(new Expr(Expr::Field));
            field->a = std::move(value);
            field->name = part.field;
            field->line = line;
            field->col = column;
            value = std::move(field);
        }
    }
    return value;
}

static void cnAppendClassDefaultStores(std::vector<Stmt>& output, const std::string& root,
                                       Ty type, std::vector<CnObjectPathPart>& path,
                                       CnStringPool* strings, unsigned line, unsigned column) {
    if (!tyIsStruct(type)) return;
    for (const auto& field : structOf(type.sid).fields) {
        path.push_back({false, field.name, 0});
        const bool stringField = field.isString || field.ty.isString;
        if (tyIsStruct(field.ty)) {
            if (field.len == 0) {
                cnAppendClassDefaultStores(output, root, field.ty, path, strings, line, column);
            } else {
                for (uint32_t index = 0; index < field.len; ++index) {
                    path.push_back({true, {}, index});
                    cnAppendClassDefaultStores(output, root, field.ty, path, strings, line, column);
                    path.pop_back();
                }
            }
        } else {
            for (uint32_t index = 0; index < std::max<uint32_t>(field.len, 1); ++index) {
                if (field.len != 0) path.push_back({true, {}, index});
                Stmt assignment(Stmt::FieldAssign);
                assignment.line = line;
                assignment.col = column;
                assignment.idx = cnObjectPathExpr(root, path, line, column);
                assignment.expr = stringField
                    ? cnEmptyStringValue(strings, line, column)
                    : field.ty.k == Ty::Enum
                        ? cnEnumDefaultValue(field.ty, line, column)
                        : cnDefaultValue(field.ty, line, column);
                output.push_back(std::move(assignment));
                if (field.len != 0) path.pop_back();
            }
        }
        path.pop_back();
    }
}

static void cnRegisterEnums(const aster_cn::Program& program) {
    std::vector<const std::string*> structureNames;
    structureNames.reserve(program.structures.size());
    for (const auto& structure : program.structures) structureNames.push_back(&structure.name);
    std::sort(structureNames.begin(), structureNames.end(),
              [](const std::string* a, const std::string* b) { return *a < *b; });
    auto structureNameExists = [&structureNames](const std::string& name) {
        return std::binary_search(structureNames.begin(), structureNames.end(), &name,
                                  [](const std::string* a, const std::string* b) { return *a < *b; });
    };
    // Phase 4 segB item 3: these sets existed only for membership checks
    // (count() in boolean context), built once per TU from all 2,021 method
    // names — 2,021 RB-tree nodes + key copies each. A sorted vector of
    // pointers to the (program-owned, stable) names answers the same checks
    // with no per-name allocation; duplicates are harmless to binary_search.
    std::vector<const std::string*> methodNames;
    methodNames.reserve(program.methods.size());
    for (const auto& method : program.methods) methodNames.push_back(&method.name);
    std::sort(methodNames.begin(), methodNames.end(),
              [](const std::string* a, const std::string* b) { return *a < *b; });
    auto methodNameExists = [&methodNames](const std::string& name) {
        return std::binary_search(methodNames.begin(), methodNames.end(), &name,
                                  [](const std::string* a, const std::string* b) { return *a < *b; });
    };

    for (const auto& source : program.enums) {
        // B-P4: a duplicate/conflicting enum belongs to its own file.
        cnSetDiagnosticFile(source.sourceFile);
        if (source.name == "字段信息" || g_enumIndex.count(source.name) ||
            g_structIndex.count(source.name) || structureNameExists(source.name))
            throw Error(loc(source.line, source.column,
                            "duplicate or conflicting enum declaration: " + source.name));
        if (methodNameExists(source.name))
            throw Error(loc(source.line, source.column,
                            "enum name conflicts with a method: " + source.name));

        const int sid = static_cast<int>(g_enums.size());
        g_enums.emplace_back();
        g_enumIndex[source.name] = sid;
        EnumDef definition;
        definition.name = source.name;
        int64_t next = 0;
        for (const auto& member : source.members) {
            if (g_enumConsts.count(member.name) || methodNameExists(member.name) ||
                structureNameExists(member.name) || g_enumIndex.count(member.name))
                throw Error(loc(member.line, member.column,
                                "duplicate or conflicting enumerator: " + member.name));
            int64_t value = next;
            if (member.hasExpression) {
                E expression = cnExpressionToAster(member.expression);
                if (!constantInteger(*expression, value))
                    throw Error(loc(member.line, member.column,
                                    "enumerator initializer must be an integer constant: " + member.name));
                if (!enumValueFits(value))
                    throw Error(loc(member.line, member.column,
                                    "enumerator value out of i32 range: " + member.name));
            } else if (!enumValueFits(value)) {
                throw Error(loc(member.line, member.column,
                                "enumerator value out of i32 range: " + member.name));
            }
            definition.consts.push_back({member.name, value});
            g_enumConsts[member.name] = value;
            next = value + 1;
        }
        if (definition.consts.empty())
            throw Error(loc(source.line, source.column,
                            "enum " + source.name + " must declare at least one member"));
        g_enums[static_cast<size_t>(sid)] = std::move(definition);
    }
}

static void cnRegisterStructures(const aster_cn::Program& program) {
    if (g_structIndex.count("字段信息"))
        throw Error("built-in type conflicts with a structure declaration: 字段信息");
    StructDef fieldInfo;
    fieldInfo.name = "字段信息";
    fieldInfo.fields.push_back({"名称", Ty::string(), 0, 0, {}, {}, false, true});
    fieldInfo.fields.push_back({"值", Ty::Ptr, 0, 0, {}, {}, false, false});
    fieldInfo.fields.push_back({"类型", Ty::I32, 0, 0, {}, {}, false, false});
    const int fieldInfoId = static_cast<int>(g_structs.size());
    g_structs.push_back(std::move(fieldInfo));
    g_structIndex["字段信息"] = fieldInfoId;
    Token fieldInfoToken{TK::Ident, "字段信息", 1, 1};
    layoutStruct(g_structs.back(), fieldInfoToken);
    StructField fieldNameAlias{};
    fieldNameAlias.name = "name";
    fieldNameAlias.ty = Ty::string();
    fieldNameAlias.isString = true;
    fieldNameAlias.offset = g_structs.back().fields[0].offset;
    g_structs.back().fields.push_back(std::move(fieldNameAlias));
    StructField fieldValueAlias{};
    fieldValueAlias.name = "value";
    fieldValueAlias.ty = Ty::Ptr;
    fieldValueAlias.offset = g_structs.back().fields[1].offset;
    g_structs.back().fields.push_back(std::move(fieldValueAlias));
    // D-3 (i)/P1-2: the English alias for 类型. The `name`/`value`
    // aliases above exist so English enumloop code can read the metadata
    // fields; `type` was missing, so after P1-2 made English `.type`
    // parse as "type" (instead of the Chinese "类型" it used to be
    // hard-coded to), `field.type` had no field to resolve to.
    StructField fieldTypeAlias{};
    fieldTypeAlias.name = "type";
    fieldTypeAlias.ty = Ty::I32;
    fieldTypeAlias.offset = g_structs.back().fields[2].offset;
    g_structs.back().fields.push_back(std::move(fieldTypeAlias));

    if (g_structIndex.count("string_view"))
        throw Error("built-in type conflicts with a structure declaration: string_view");
    StructDef stringView;
    stringView.name = "string_view";
    stringView.fields.push_back({"数据", Ty::Ptr, 0, 0, {}, {}, false, false});
    stringView.fields.push_back({"长度", Ty::I64, 0, 0, {}, {}, false, false});
    const int stringViewId = static_cast<int>(g_structs.size());
    Token stringViewToken{TK::Ident, "string_view", 1, 1};
    layoutStruct(stringView, stringViewToken);
    g_structs.push_back(std::move(stringView));
    g_structIndex["string_view"] = stringViewId;
    // Keep the built-in view layout bilingual.  The Chinese field names are
    // the original surface spelling; English library entry points use these
    // aliases at the same offsets without creating a second runtime type.
    StructField stringViewDataAlias{};
    stringViewDataAlias.name = "data";
    stringViewDataAlias.ty = Ty::Ptr;
    stringViewDataAlias.offset = g_structs.back().fields[0].offset;
    g_structs.back().fields.push_back(std::move(stringViewDataAlias));
    StructField stringViewLengthAlias{};
    stringViewLengthAlias.name = "len";
    stringViewLengthAlias.ty = Ty::I64;
    stringViewLengthAlias.offset = g_structs.back().fields[1].offset;
    g_structs.back().fields.push_back(std::move(stringViewLengthAlias));

    // Phase 4 segB item 3: these sets existed only for membership checks
    // (count() in boolean context), built once per TU from all 2,021 method
    // names — 2,021 RB-tree nodes + key copies each. A sorted vector of
    // pointers to the (program-owned, stable) names answers the same checks
    // with no per-name allocation; duplicates are harmless to binary_search.
    std::vector<const std::string*> methodNames;
    methodNames.reserve(program.methods.size());
    for (const auto& method : program.methods) methodNames.push_back(&method.name);
    std::sort(methodNames.begin(), methodNames.end(),
              [](const std::string* a, const std::string* b) { return *a < *b; });
    auto methodNameExists = [&methodNames](const std::string& name) {
        return std::binary_search(methodNames.begin(), methodNames.end(), &name,
                                  [](const std::string* a, const std::string* b) { return *a < *b; });
    };
    if (methodNameExists("string_view"))
        throw Error("method name conflicts with a built-in type: string_view");
    for (const auto& source : program.interfaceClasses) {
        // B-P4: a duplicate/conflicting interface belongs to its own file.
        cnSetDiagnosticFile(source.sourceFile);
        if (g_structIndex.count(source.name) || g_enumIndex.count(source.name) ||
            g_cnInterfaceIndex.count(source.name) || methodNameExists(source.name))
            throw Error(loc(source.line, source.column,
                            "duplicate or conflicting interface class declaration: " + source.name));
        const int sid = static_cast<int>(g_structs.size());
        StructDef definition;
        definition.name = source.name;
        StructField objectField{};
        objectField.name = "__aster_cn_object";
        objectField.ty = Ty::Ptr;
        definition.fields.push_back(std::move(objectField));
        StructField vtableField{};
        vtableField.name = "__aster_cn_vtable";
        vtableField.ty = Ty::Ptr;
        definition.fields.push_back(std::move(vtableField));
        Token id{TK::Ident, source.name, source.line, source.column};
        layoutStruct(definition, id);
        g_structs.push_back(std::move(definition));
        g_structIndex[source.name] = sid;
        g_cnInterfaceIndex[source.name] = sid;
    }
    for (const auto& source : program.classes) {
        // B-P4: a duplicate/conflicting class belongs to its own file.
        cnSetDiagnosticFile(source.sourceFile);
        if (g_structIndex.count(source.name) || g_enumIndex.count(source.name) ||
            g_cnClassIndex.count(source.name) ||
            std::any_of(program.interfaceClasses.begin(), program.interfaceClasses.end(),
                        [&](const aster_cn::InterfaceClassDeclaration& interfaceClass) {
                            return interfaceClass.name == source.name;
                        }))
            throw Error(loc(source.line, source.column,
                            "duplicate or conflicting class declaration: " + source.name));
        if (methodNameExists(source.name))
            throw Error(loc(source.line, source.column,
                            "class name conflicts with a method: " + source.name));
        const int sid = static_cast<int>(g_structs.size());
        g_structs.emplace_back();
        g_structs.back().name = source.name;
        g_structIndex[source.name] = sid;
        g_cnClassIndex[source.name] = sid;
    }
    // Struct fields may name a structure declared later (or imported after
    // the importing file: cnMergeFileImportInto appends imported structures
    // last), so registration and layout are split into three passes. A field
    // type's size is only final once that type itself is laid out — an
    // unlaid-out struct reads size 0 through tySize, so laying out in
    // declaration order after pre-registering the names would silently
    // mis-lay every struct whose field type comes later (a following field
    // overlaps the zero-size one). The layout pass below is therefore in
    // dependency order (Kahn's algorithm, iterative).
    // Pass 1: register every structure name, so cnBackendType resolves any
    // structure regardless of declaration order. Sids are assigned in
    // declaration order, exactly as before. The diagnostic file is set
    // lazily, only on the error path: an unconditional set per struct here
    // would switch files once per file-block, and pass 2 switches through
    // the same blocks again — one redundant cache-hit load per block in a
    // successful build (the diag-cache suite pins the exact count).
    const int firstStructSid = static_cast<int>(g_structs.size());
    for (const auto& source : program.structures) {
        if (g_structIndex.count(source.name)) {
            // B-P4: a duplicate/conflicting structure belongs to its own file.
            cnSetDiagnosticFile(source.sourceFile);
            throw Error(loc(source.line, source.column,
                            "duplicate structure declaration: " + source.name));
        }
        if (methodNameExists(source.name)) {
            cnSetDiagnosticFile(source.sourceFile);
            throw Error(loc(source.line, source.column,
                            "structure name conflicts with a method: " + source.name));
        }
        const int sid = static_cast<int>(g_structs.size());
        g_structs.emplace_back();
        g_structIndex[source.name] = sid;
    }
    // P1-3: register type aliases (`类型 别名 = 类型`) into the backend
    // type-alias table, after structure names and enums so an alias may name
    // them (`type P = ptr<Point>;`) and before field resolution so a struct
    // or class field may name an alias. Aliases are resolved in declaration
    // order, so an alias may also name an earlier alias. A duplicate alias
    // name is an error, like a duplicate structure. (Moved here from
    // cnBuildRegistryFront: it ran after structures there, so no field
    // could ever name an alias.)
    for (const auto& alias : program.aliases) {
        // B-P4: a duplicate alias belongs to the file that declared it.
        cnSetDiagnosticFile(alias.sourceFile);
        TypeAlias registered;
        registered.ty = cnBackendType(alias.typeName, alias.line, alias.column);
        // A struct/class field of an alias-to-function type needs the
        // signature to resolve calls through the field (a direct `fn(...)`
        // field carries it; a bare alias name does not parse as one, so
        // without this the field reads as a plain pointer and a call
        // through it reports "member calls require a class object"). The
        // signature rides only in the alias record, for field sites to
        // pick up; other positions keep today's behaviour.
        FuncSig aliasSig;
        if (cnPointerElementFunctionSignature(alias.typeName, registered.ty, alias.line, alias.column, aliasSig)) {
            registered.isFunc = true;
            registered.sig = aliasSig;
        }
        // v0.23.82-dev [fv]: the alias's return signature rides beside its
        // own (the classic alias declaration already copies the pending
        // slots; the cn loop did not, so a cn alias to `fn(...): <fn>`
        // answered no return signature and a call through an alias-typed
        // variable was unchecked). Alias-to-alias chains read the earlier
        // alias's slot, which this loop filled in its own iteration.
        FuncSig aliasReturnSig;
        if (cnVariableReturnFunctionSignature(alias.typeName, registered.ty, alias.line, alias.column, aliasReturnSig)) {
            registered.returnIsFunc = true;
            registered.returnFuncSig = aliasReturnSig;
        }
        if (!g_typeAlias.emplace(alias.name, std::move(registered)).second)
            throw Error(loc(alias.line, alias.column,
                            "duplicate type alias declaration: " + alias.name));
    }
    // Pass 2: resolve every field, in declaration order (verbatim body from
    // the old single loop), but do not lay anything out yet. Field locations
    // are kept beside the definitions for the cycle diagnostic in pass 3.
    std::vector<StructDef> structDefinitions;
    structDefinitions.reserve(program.structures.size());
    std::vector<std::vector<std::pair<unsigned, unsigned>>> structFieldLocs;
    structFieldLocs.reserve(program.structures.size());
    for (const auto& source : program.structures) {
        // B-P4: a duplicate/conflicting structure belongs to its own file.
        cnSetDiagnosticFile(source.sourceFile);
        StructDef definition;
        definition.name = source.name;
        const int sid = g_structIndex.at(source.name);
        std::set<std::string> fieldNames;
        std::vector<std::pair<unsigned, unsigned>> locs;
        for (const auto& field : source.fields) {
            if (!fieldNames.insert(field.name).second)
                throw Error(loc(field.line, field.column,
                                "duplicate field in structure " + source.name + ": " + field.name));
            if (field.arrayDimensions.size() > 1)
                throw Error(loc(field.line, field.column,
                                "the current compiler backend supports one-dimensional structure array fields"));
            const Ty fieldType = cnBackendType(field.typeName, field.line, field.column);
            FuncSig fieldSignature;
            bool fieldIsFunc = cnPointerElementFunctionSignature(field.typeName, fieldType,
                                                                 field.line, field.column,
                                                                 fieldSignature);
            if (fieldType == Ty::Void)
                throw Error(loc(field.line, field.column,
                                "void cannot be used as a structure field type"));
            if (tyIsStruct(fieldType) && fieldType.sid == sid)
                throw Error(loc(field.line, field.column,
                                "structure " + source.name + " cannot contain itself"));
            StructField nativeField{};
            nativeField.name = field.name;
            nativeField.ty = fieldType;
            nativeField.isFunc = fieldIsFunc;
            nativeField.funcSig = fieldSignature;
            // v0.23.82-dev [d1idx] (A) A2: the return slot beside
            // funcSig — the static path above fills it the same way, so
            // an instance fn-array field's elements can be R-checked on
            // store exactly as a static field's can. Without this the
            // FieldAssign Index arm's R check would always skip.
            FuncSig instanceFieldReturnSig;
            if (cnVariableReturnFunctionSignature(field.typeName, fieldType,
                                                  field.line, field.column,
                                                  instanceFieldReturnSig)) {
                nativeField.returnIsFunc = true;
                nativeField.returnFuncSig = instanceFieldReturnSig;
            }
            nativeField.isString = fieldType.isString;
            nativeField.cnVisibility = cnVisibilityCode(field.visibility, field.line, field.column);
            nativeField.cnOwnerClassId = sid;
            nativeField.cnSourceFile = field.sourceFile;
            if (!field.arrayDimensions.empty()) {
                Expr::LitSuffix suffix = Expr::LSNone;
                const uint64_t length = cnIntegerValue(field.arrayDimensions.front(), suffix,
                                                       field.line, field.column);
                if (suffix != Expr::LSNone || length == 0 || length > kMaxNonFrameArrayElements)
                    throw Error(loc(field.line, field.column,
                                    "array field length must be between 1 and "+std::to_string(kMaxNonFrameArrayElements)));
                nativeField.len = static_cast<uint32_t>(length);
                nativeField.dims.push_back(nativeField.len);
            }
            locs.emplace_back(field.line, field.column);
            definition.fields.push_back(std::move(nativeField));
        }
        structDefinitions.push_back(std::move(definition));
        structFieldLocs.push_back(std::move(locs));
    }
    // Pass 3: lay out in dependency order. An edge i -> t exists when struct
    // i has a field of struct type t declared in this program; pointer,
    // function-pointer, string, enum and scalar fields carry no edge (their
    // size is known without laying anything out). Structs from outside this
    // program (string_view, 字段信息, interface classes) are already laid
    // out, so they are not nodes here.
    const size_t structCount = program.structures.size();
    const auto structInThisProgram = [&](int sid) {
        return sid >= firstStructSid && sid < firstStructSid + static_cast<int>(structCount);
    };
    std::vector<std::vector<size_t>> structDependents(structCount);
    std::vector<size_t> structInDegree(structCount, 0);
    for (size_t i = 0; i < structCount; ++i) {
        std::set<int> dependencies;
        for (const auto& field : structDefinitions[i].fields)
            if (tyIsStruct(field.ty) && structInThisProgram(field.ty.sid))
                dependencies.insert(field.ty.sid);
        structInDegree[i] = dependencies.size();
        for (const int dependency : dependencies)
            structDependents[static_cast<size_t>(dependency - firstStructSid)].push_back(i);
    }
    std::vector<size_t> layoutReady;
    for (size_t i = 0; i < structCount; ++i)
        if (structInDegree[i] == 0) layoutReady.push_back(i);
    std::vector<char> structLaidOut(structCount, 0);
    size_t laidOutCount = 0;
    while (!layoutReady.empty()) {
        const size_t i = layoutReady.back();
        layoutReady.pop_back();
        const int sid = firstStructSid + static_cast<int>(i);
        Token id{TK::Ident, program.structures[i].name, program.structures[i].line,
                 program.structures[i].column};
        layoutStruct(structDefinitions[i], id);
        g_structs[static_cast<size_t>(sid)] = std::move(structDefinitions[i]);
        structLaidOut[i] = 1;
        ++laidOutCount;
        for (const size_t dependent : structDependents[i])
            if (--structInDegree[dependent] == 0) layoutReady.push_back(dependent);
    }
    if (laidOutCount != structCount) {
        // Cyclic dependency: every unlaid struct still depends on an unlaid
        // struct (else Kahn's algorithm would have laid it out), so walking
        // first-unlaid-dependency edges from the first unlaid struct must
        // repeat a struct, and that struct is on the cycle.
        size_t cycleCurrent = 0;
        while (structLaidOut[cycleCurrent]) ++cycleCurrent;
        std::vector<char> cycleSeen(structCount, 0);
        while (!cycleSeen[cycleCurrent]) {
            cycleSeen[cycleCurrent] = 1;
            size_t cycleNext = structCount;
            unsigned fieldLine = 0, fieldColumn = 0;
            for (size_t j = 0; j < structDefinitions[cycleCurrent].fields.size(); ++j) {
                const StructField& field = structDefinitions[cycleCurrent].fields[j];
                if (tyIsStruct(field.ty) && structInThisProgram(field.ty.sid) &&
                    !structLaidOut[static_cast<size_t>(field.ty.sid - firstStructSid)]) {
                    cycleNext = static_cast<size_t>(field.ty.sid - firstStructSid);
                    fieldLine = structFieldLocs[cycleCurrent][j].first;
                    fieldColumn = structFieldLocs[cycleCurrent][j].second;
                    break;
                }
            }
            if (cycleNext == structCount)
                throw Error("internal compiler error: cyclic structure walk dead-ended");
            if (cycleSeen[cycleNext]) {
                // B-P4: the diagnostic belongs to the file that wrote the
                // field pointing back into the cycle.
                cnSetDiagnosticFile(program.structures[cycleCurrent].sourceFile);
                throw Error(loc(fieldLine, fieldColumn,
                                "cyclic structure dependency involving '" +
                                    structDefinitions[cycleNext].name + "'"));
            }
            cycleCurrent = cycleNext;
        }
        throw Error("internal compiler error: cyclic structure walk found no cycle");
    }
    g_cnClassBase.clear();
    g_cnClassStaticFields.clear();
    g_cnClassInterface.clear();
    std::set<int> completedClassLayouts;
    for (const auto& source : program.classes) {
        const int sid = g_cnClassIndex.at(source.name);
        StructDef definition;
        definition.name = source.name;
        std::set<std::string> fieldNames;
        bool hasClassBase = false;
        if (!source.baseName.empty()) {
            const auto base = g_cnClassIndex.find(source.baseName);
            if (base != g_cnClassIndex.end()) {
                if (base->second == sid)
                    throw Error(loc(source.line, source.column,
                                    "a class cannot inherit from itself: " + source.name));
                if (!completedClassLayouts.count(base->second))
                    throw Error(loc(source.line, source.column,
                                    "base class must be declared before its subclass: " + source.baseName));
                g_cnClassBase[sid] = base->second;
                hasClassBase = true;
                definition.fields = structOf(base->second).fields;
                for (const auto& inheritedField : definition.fields)
                    fieldNames.insert(inheritedField.name);
            } else if (g_cnInterfaceNames.count(source.baseName)) {
                const auto interfaceDeclaration = std::find_if(
                    program.interfaceClasses.begin(), program.interfaceClasses.end(),
                    [&](const aster_cn::InterfaceClassDeclaration& candidate) {
                        return candidate.name == source.baseName;
                    });
                if (interfaceDeclaration == program.interfaceClasses.end() ||
                    (interfaceDeclaration->sourceFile == source.sourceFile &&
                     interfaceDeclaration->line >= source.line))
                    throw Error(loc(source.line, source.column,
                                    "interface must be declared before the implementing class: " + source.baseName));
                g_cnClassInterface[sid] = source.baseName;
            } else {
                throw Error(loc(source.line, source.column,
                                "class base must name a previously declared class or interface: " + source.baseName));
            }
        }
        if (!hasClassBase) {
            StructField vptr{};
            vptr.name = "__aster_cn_vptr";
            vptr.ty = Ty::Ptr;
            vptr.cnOwnerClassId = sid;
            vptr.cnSourceFile = source.sourceFile;
            definition.fields.push_back(std::move(vptr));
            fieldNames.insert("__aster_cn_vptr");
        }
        for (const auto& field : source.fields) {
            const bool inheritedStaticName = g_cnClassBase.count(sid) &&
                cnFindClassStaticField(g_cnClassBase.at(sid), field.name);
            if (!fieldNames.insert(field.name).second || inheritedStaticName)
                throw Error(loc(field.line, field.column,
                                "duplicate field in class " + source.name + ": " + field.name));
            const Ty fieldType = cnBackendType(field.typeName, field.line, field.column);
            FuncSig fieldSignature;
            bool fieldIsFunc = cnPointerElementFunctionSignature(field.typeName, fieldType,
                                                                 field.line, field.column,
                                                                 fieldSignature);
            if (fieldType == Ty::Void || cnIsStringView(fieldType))
                throw Error(loc(field.line, field.column,
                                "field type is not supported in class " + source.name));
            if (field.isStatic) {
                uint32_t arrayLength = 0;
                if (!field.arrayDimensions.empty()) {
                    arrayLength = cnClassFieldArrayLength(field);
                }
                CnStaticClassFieldInfo staticField;
                staticField.type = fieldType;
                staticField.arrayLength = arrayLength;
                staticField.isFunc = fieldIsFunc;
                staticField.funcSig = fieldSignature;
                // v0.23.82-dev [fv]: the return slot beside funcSig, so the
                // emitted Global for this static field can carry it.
                FuncSig staticFieldReturnSig;
                if (cnVariableReturnFunctionSignature(field.typeName, fieldType,
                                                      field.line, field.column,
                                                      staticFieldReturnSig)) {
                    staticField.returnIsFunc = true;
                    staticField.returnFuncSig = staticFieldReturnSig;
                }
                staticField.ownerClassId = sid;
                staticField.visibility = cnVisibilityCode(field.visibility,
                                                          field.line, field.column);
                staticField.isString = fieldType.isString;
                staticField.globalName = cnClassStaticFieldName(sid, field.name);
                staticField.sourceFile = field.sourceFile;
                g_cnClassStaticFields[sid].emplace(field.name, std::move(staticField));
                continue;
            }
            StructField nativeField{};
            nativeField.name = field.name;
            nativeField.ty = fieldType;
            nativeField.isFunc = fieldIsFunc;
            nativeField.funcSig = fieldSignature;
            // v0.23.82-dev [d1idx] (A) A2: the return slot beside
            // funcSig — the static path above fills it the same way, and
            // the first classes loop fills it the same way; this second
            // loop replaces the StructDef Sema reads
            // (`g_structs[sid] = std::move(definition)` below), so the
            // fill has to land here too, or an instance fn-array field's
            // elements could not be R-checked on store.
            FuncSig instanceFieldReturnSig;
            if (cnVariableReturnFunctionSignature(field.typeName, fieldType,
                                                  field.line, field.column,
                                                  instanceFieldReturnSig)) {
                nativeField.returnIsFunc = true;
                nativeField.returnFuncSig = instanceFieldReturnSig;
            }
            nativeField.isString = fieldType.isString;
            nativeField.cnVisibility = cnVisibilityCode(field.visibility, field.line, field.column);
            nativeField.cnOwnerClassId = sid;
            nativeField.cnSourceFile = field.sourceFile;
            if (!field.arrayDimensions.empty()) {
                nativeField.len = cnClassFieldArrayLength(field);
                nativeField.dims.push_back(nativeField.len);
            }
            definition.fields.push_back(std::move(nativeField));
        }
        if (definition.fields.empty()) {
            definition.size = 1;
            definition.align = 1;
        } else {
            Token id{TK::Ident, source.name, source.line, source.column};
            layoutStruct(definition, id);
        }
        g_structs[static_cast<size_t>(sid)] = std::move(definition);
        completedClassLayouts.insert(sid);
    }
}

static int32_t cnFieldTypeKind(const StructField& field) {
    if (field.isString) return 3;
    switch (field.ty.k) {
        case Ty::I8: return 15;
        case Ty::I16: return 16;
        case Ty::I32: return 1;
        case Ty::I64: return 2;
        case Ty::Bool: return 4;
        case Ty::Ptr: return 5;
        case Ty::U8: return 6;
        case Ty::U16: return 7;
        case Ty::U32: return 8;
        case Ty::U64: return 9;
        case Ty::Char: return 10;
        case Ty::F32: return 11;
        case Ty::F64: return 12;
        case Ty::Struct: return 13;
        case Ty::Enum: return 14;
        case Ty::Void: break;
    }
    throw Error("void fields cannot be enumerated");
}

static E cnEnumMetadataValue(const std::string& metadata, const std::string& base,
                             uint32_t component, unsigned line, unsigned column) {
    E index = cnNamedValue(base, line, column);
    if (component != 0) {
        E add(new Expr(Expr::Add));
        add->a = std::move(index);
        add->b.reset(new Expr(Expr::Num, component));
        add->line = line;
        add->col = column;
        index = std::move(add);
    }
    E value(new Expr(Expr::Index));
    value->name = metadata;
    value->a = std::move(index);
    value->line = line;
    value->col = column;
    return value;
}

static E cnEnumFieldInfoTableLiteral(const std::string& object,
                                     const std::string& names,
                                     const std::string& metadata,
                                     const std::string& metadataBase,
                                     unsigned line, unsigned column) {
    const auto makeName = [&]() {
        E nameBase(new Expr(Expr::String));
        nameBase->name = names;
        nameBase->line = line;
        nameBase->col = column;
        E nameAdd(new Expr(Expr::Add));
        nameAdd->a = std::move(nameBase);
        nameAdd->b = cnEnumMetadataValue(metadata, metadataBase, 0, line, column);
        nameAdd->line = line;
        nameAdd->col = column;
        return cnCast(std::move(nameAdd), Ty::string(), line, column);
    };
    const auto makeAddress = [&]() {
        E addressAdd(new Expr(Expr::Add));
        addressAdd->a = cnCast(cnNamedValue(object, line, column), Ty::Ptr, line, column);
        addressAdd->b = cnEnumMetadataValue(metadata, metadataBase, 1, line, column);
        addressAdd->line = line;
        addressAdd->col = column;
        return cnCast(std::move(addressAdd), Ty::Ptr, line, column);
    };
    E kind = cnEnumMetadataValue(metadata, metadataBase, 2, line, column);

    E literal(new Expr(Expr::StructLit));
    literal->name = "字段信息";
    literal->line = line;
    literal->col = column;
    literal->args.push_back(makeName());
    literal->args.push_back(makeAddress());
    literal->args.push_back(std::move(kind));
    literal->args.push_back(makeName());
    literal->args.push_back(makeAddress());
    // The `type` alias shares 类型's storage, so it takes the same kind
    // value again (see the `type` alias in cnRegisterStructures).
    literal->args.push_back(cnEnumMetadataValue(metadata, metadataBase, 2, line, column));
    return literal;
}

static Stmt cnEnumLoopToAster(const aster_cn::Statement& source,
                              CnLoweringContext& context) {
    if (!source.hasExpression)
        throw Error(loc(source.line, source.column, "enumloop requires an object expression"));
    const Ty objectType = cnExpressionType(source.expression, context);
    const bool classObject = tyIsPtrToStruct(objectType) &&
        g_cnClassIndex.count(structOf(objectType.sid).name) != 0;
    if (!tyIsStruct(objectType) && !classObject)
        throw Error(loc(source.expression.line, source.expression.column,
                        "enumloop object must be a structure variable"));
    if (classObject && source.expression.kind == "TypeName")
        throw Error(loc(source.expression.line, source.expression.column,
                        "enumloop requires a class object value, not a class name"));
    std::vector<Stmt> objectPrefix;
    E objectValue = cnLowerStatementExpression(source.expression, context.strings,
                                                context, objectPrefix);
    if (!classObject && !isLValue(*objectValue))
        throw Error(loc(source.expression.line, source.expression.column,
                        "enumloop currently requires a structure lvalue"));
    const StructDef& definition = structOf(objectType.sid);
    std::vector<const StructField*> fields;
    for (const auto& field : definition.fields) {
        if (definition.name == "字段信息" &&
            (field.name == "name" || field.name == "value" || field.name == "type")) continue;
        if (classObject && field.name == "__aster_cn_vptr") continue;
        if (classObject && field.cnVisibility != 0) continue;
        fields.push_back(&field);
    }
    static uint64_t nextEnumId = 0;
    const uint64_t enumId = nextEnumId++;
    const std::string hiddenId = "__aster_cn_enum_" + std::to_string(enumId);
    const std::string objectName = hiddenId + "_object";
    const std::string indexName = hiddenId + "_index";
    const std::string metadataBase = hiddenId + "_metadata_base";
    std::string namesGlobal;
    std::string metadataGlobal;
    const auto cachedTable = context.strings->enumTables.find(objectType.sid);
    if (cachedTable != context.strings->enumTables.end()) {
        namesGlobal = cachedTable->second.first;
        metadataGlobal = cachedTable->second.second;
    } else {
        const auto nameTaken = [&](const std::string& name) {
            if (context.globals && context.globals->count(name)) return true;
            if (context.methodReturns && context.methodReturns->count(name)) return true;
            if (g_enumConsts.count(name)) return true;
            return std::any_of(context.strings->globals->begin(), context.strings->globals->end(),
                [&](const Global& global) { return global.name == name; });
        };
        do {
            const std::string tableId = "__aster_string_cn_enum_table_" +
                std::to_string(context.strings->nextEnumTable++);
            namesGlobal = tableId + "_names";
            metadataGlobal = tableId + "_metadata";
        } while (nameTaken(namesGlobal) || nameTaken(metadataGlobal));
        Global names;
        names.name = namesGlobal;
        names.isString = true;
        names.align = 1;
        Global metadata;
        metadata.name = metadataGlobal;
        metadata.ty = Ty::U32;
        metadata.isArray = true;
        metadata.count = std::max<uint32_t>(3u, static_cast<uint32_t>(fields.size() * 3));
        metadata.align = 4;
        metadata.readOnlyData = true;
        metadata.isConst = true;
        metadata.dims.push_back(metadata.count);
        std::vector<uint32_t> nameOffsets;
        nameOffsets.reserve(fields.size());
        for (const StructField* field : fields) {
            nameOffsets.push_back(static_cast<uint32_t>(names.rawData.size()));
            names.rawData.insert(names.rawData.end(), field->name.begin(), field->name.end());
            names.rawData.push_back(0);
        }
        if (names.rawData.empty()) names.rawData.push_back(0);
        metadata.rawData.reserve(size_t(metadata.count) * sizeof(uint32_t));
        auto appendMetadataWord = [&](uint32_t word) {
            for (unsigned byte = 0; byte < sizeof(uint32_t); ++byte)
                metadata.rawData.push_back(static_cast<uint8_t>(word >> (byte * 8)));
        };
        for (size_t i = 0; i < fields.size(); ++i) {
            appendMetadataWord(nameOffsets[i]);
            appendMetadataWord(fields[i]->offset);
            appendMetadataWord(static_cast<uint32_t>(cnFieldTypeKind(*fields[i])));
        }
        while (metadata.rawData.size() < size_t(metadata.count) * sizeof(uint32_t))
            metadata.rawData.push_back(0);
        context.strings->globals->push_back(std::move(names));
        context.strings->globals->push_back(std::move(metadata));
        context.strings->enumTables.emplace(objectType.sid,
                                            std::make_pair(namesGlobal, metadataGlobal));
    }

    Stmt result(Stmt::For);
    result.line = source.line;
    result.col = source.column;
    Stmt objectAddress(Stmt::Let);
    objectAddress.name = objectName;
    objectAddress.line = source.line;
    objectAddress.col = source.column;
    objectAddress.ty = Ty::ptrTo(objectType.sid);
    objectAddress.isPtr = true;
    for (auto& prefixStatement : objectPrefix)
        result.forInit.push_back(std::move(prefixStatement));
    if (classObject) {
        objectAddress.expr = std::move(objectValue);
    } else {
        objectAddress.expr.reset(new Expr(Expr::AddrOf));
        objectAddress.expr->a = std::move(objectValue);
    }
    objectAddress.expr->line = source.expression.line;
    objectAddress.expr->col = source.expression.column;
    result.forInit.push_back(std::move(objectAddress));
    if (classObject) {
        Stmt trap(Stmt::Trap);
        trap.line = source.expression.line;
        trap.col = source.expression.column;
        Stmt rejectNull(Stmt::If);
        rejectNull.line = source.expression.line;
        rejectNull.col = source.expression.column;
        rejectNull.expr.reset(new Expr(Expr::Eq));
        rejectNull.expr->a = cnNamedValue(objectName, source.expression.line,
                                           source.expression.column);
        rejectNull.expr->b.reset(new Expr(Expr::Num, 0));
        rejectNull.expr->line = source.expression.line;
        rejectNull.expr->col = source.expression.column;
        rejectNull.thenBody.push_back(std::move(trap));
        result.forInit.push_back(std::move(rejectNull));
    }

    Stmt start(Stmt::Let);
    start.name = indexName;
    start.line = source.line;
    start.col = source.column;
    start.ty = Ty::I32;
    start.expr.reset(new Expr(Expr::Num, 0));
    result.forInit.push_back(std::move(start));

    E condition(new Expr(Expr::Lt));
    condition->a = cnNamedValue(indexName, source.line, source.column);
    condition->b.reset(new Expr(Expr::Num, fields.size()));
    condition->line = source.line;
    condition->col = source.column;
    result.expr = std::move(condition);

    Stmt advance(Stmt::Assign);
    advance.name = indexName;
    advance.line = source.line;
    advance.col = source.column;
    E increment(new Expr(Expr::Add));
    increment->a = cnNamedValue(indexName, source.line, source.column);
    increment->b.reset(new Expr(Expr::Num, 1));
    increment->line = source.line;
    increment->col = source.column;
    advance.expr = std::move(increment);
    result.forStep.push_back(std::move(advance));

    CnLoweringContext bodyContext = context;
    bodyContext.scopes.emplace_back();
    bodyContext.scopes.back()[objectName] = CnBinding{Ty::ptrTo(objectType.sid), false, 0};
    bodyContext.scopes.back()[metadataBase] = CnBinding{Ty::I32, false, 0};
    const Ty fieldInfoType = cnBackendType("字段信息", source.line, source.column);
    Stmt metadataIndex(Stmt::Let);
    metadataIndex.name = metadataBase;
    metadataIndex.line = source.line;
    metadataIndex.col = source.column;
    metadataIndex.ty = Ty::I32;
    E metadataScale(new Expr(Expr::Mul));
    metadataScale->a = cnNamedValue(indexName, source.line, source.column);
    metadataScale->b.reset(new Expr(Expr::Num, 3));
    metadataScale->line = source.line;
    metadataScale->col = source.column;
    metadataIndex.expr = std::move(metadataScale);
    result.thenBody.push_back(std::move(metadataIndex));
    Stmt fieldInfo(Stmt::Let);
    fieldInfo.name = source.name;
    fieldInfo.line = source.line;
    fieldInfo.col = source.column;
    fieldInfo.ty = fieldInfoType;
    fieldInfo.expr.reset(new Expr(Expr::StructLit));
    fieldInfo.expr->name = "字段信息";
    // One zero per field, aliases included: the literal is positional,
    // so its arity must track the struct's field count (the `type` alias
    // made it six). The aliases share storage with the real fields, so
    // the values are placeholders overwritten by the assignment below.
    for (size_t i = 0; i < structOf(fieldInfoType.sid).fields.size(); ++i)
        fieldInfo.expr->args.push_back(E(new Expr(Expr::Num, 0)));
    result.thenBody.push_back(std::move(fieldInfo));
    bodyContext.scopes.back()[source.name] = CnBinding{fieldInfoType, false, 0};

    Stmt assign(Stmt::Assign);
    assign.name = source.name;
    assign.line = source.line;
    assign.col = source.column;
    assign.expr = cnEnumFieldInfoTableLiteral(objectName, namesGlobal, metadataGlobal,
                                               metadataBase, source.line, source.column);
    result.thenBody.push_back(std::move(assign));

    std::vector<Stmt> body = cnStatementsToAster(source.body, bodyContext);
    for (auto& statement : body) result.thenBody.push_back(std::move(statement));
    return result;
}

static E cnI64Constant(int64_t value, unsigned line, unsigned column) {
    if (value < 0) {
        E magnitude(new Expr(Expr::Num, static_cast<uint64_t>(-value)));
        magnitude->suffix = Expr::LSL;
        magnitude->line = line;
        magnitude->col = column;
        E negative(new Expr(Expr::Neg));
        negative->a = std::move(magnitude);
        negative->line = line;
        negative->col = column;
        return negative;
    }
    E result(new Expr(Expr::Num, static_cast<uint64_t>(value)));
    result->suffix = Expr::LSL;
    result->line = line;
    result->col = column;
    return result;
}

static E cnI32Constant(int32_t value, unsigned line, unsigned column) {
    if (value < 0) {
        E magnitude(new Expr(Expr::Num, static_cast<uint64_t>(-int64_t(value))));
        magnitude->line = line;
        magnitude->col = column;
        E negative(new Expr(Expr::Neg));
        negative->a = std::move(magnitude);
        negative->line = line;
        negative->col = column;
        return negative;
    }
    E result(new Expr(Expr::Num, static_cast<uint64_t>(value)));
    result->line = line;
    result->col = column;
    return result;
}

static bool cnI32ConstantLiteralsFit(const aster_cn::Expression& expression) {
    if (expression.kind == "IntegerLiteral") {
        Expr::LitSuffix suffix = Expr::LSNone;
        const uint64_t value = cnIntegerValue(expression.value, suffix, expression.line, expression.column);
        return suffix == Expr::LSNone && value <= 2147483648ULL;
    }
    for (const auto& child : expression.children)
        if (!cnI32ConstantLiteralsFit(child)) return false;
    return true;
}

static Stmt cnCountLoopToAster(const aster_cn::Statement& source,
                               CnLoweringContext& context) {
    if (source.expressions.size() < 2 || source.expressions.size() > 3)
        throw Error(loc(source.line, source.column, "invalid counting-loop AST"));

    int64_t step = 1;
    bool dynamicStep = false;
    E dynamicStepExpr;
    E startExpr;
    E endExpr;
    std::vector<Stmt> startPrefix;
    std::vector<Stmt> endPrefix;
    std::vector<Stmt> stepPrefix;
    if (source.expressions.size() == 3) {
        const auto& sourceStep = source.expressions[2];
        if (!cnI32ConstantLiteralsFit(sourceStep))
            throw Error(loc(sourceStep.line ? sourceStep.line : source.line,
                            sourceStep.column ? sourceStep.column : source.column,
                            "counting-loop step must use unsuffixed integer literals fitting i32"));
        if (cnExpressionType(sourceStep, context) != Ty::I32)
            throw Error(loc(sourceStep.line ? sourceStep.line : source.line,
                            sourceStep.column ? sourceStep.column : source.column,
                            "counting-loop step must have type i32"));
        // The expression is lowered below, after the for-init container exists,
        // so nested callback adapters can place setup statements before it.
    }

    static uint64_t nextHiddenLoopId = 0;
    const std::string prefix = "__aster_cn_count_" + std::to_string(nextHiddenLoopId++);
    const std::string startName = prefix + "_start";
    const std::string endName = prefix + "_end";
    const std::string indexName = prefix + "_index";
    const std::string stepName = prefix + "_step";

    Stmt result(Stmt::For);
    result.line = source.line;
    result.col = source.column;

    startExpr = cnLowerStatementExpression(source.expressions[0], context.strings,
                                            context, startPrefix);
    endExpr = cnLowerStatementExpression(source.expressions[1], context.strings,
                                          context, endPrefix);
    if (source.expressions.size() == 3) {
        dynamicStepExpr = cnLowerStatementExpression(source.expressions[2], context.strings,
                                                      context, stepPrefix);
        if (!constantInteger(*dynamicStepExpr, step)) {
            dynamicStep = true;
        } else if (step < INT32_MIN || step > INT32_MAX) {
            const auto& sourceStep = source.expressions[2];
            throw Error(loc(sourceStep.line ? sourceStep.line : source.line,
                            sourceStep.column ? sourceStep.column : source.column,
                            "counting-loop step must fit i32"));
        }
    }
    if (!dynamicStep && step == 0)
        throw Error(loc(source.line, source.column, "counting-loop step cannot be zero"));

    Stmt start(Stmt::Let);
    start.name = startName;
    start.line = source.line;
    start.col = source.column;
    start.ty = Ty::I32;
    for (auto& prefixStatement : startPrefix)
        result.forInit.push_back(std::move(prefixStatement));
    start.expr = std::move(startExpr);
    result.forInit.push_back(std::move(start));

    Stmt end(Stmt::Let);
    end.name = endName;
    end.line = source.line;
    end.col = source.column;
    end.ty = Ty::I32;
    for (auto& prefixStatement : endPrefix)
        result.forInit.push_back(std::move(prefixStatement));
    end.expr = std::move(endExpr);
    result.forInit.push_back(std::move(end));

    if (dynamicStep) {
        for (auto& prefixStatement : stepPrefix)
            result.forInit.push_back(std::move(prefixStatement));
        Stmt stepValue(Stmt::Let);
        stepValue.name = stepName;
        stepValue.line = source.line;
        stepValue.col = source.column;
        stepValue.ty = Ty::I32;
        stepValue.expr = std::move(dynamicStepExpr);
        result.forInit.push_back(std::move(stepValue));

        if (context.countCheck) {
            Stmt trap(Stmt::Trap);
            trap.line = source.line;
            trap.col = source.column;
            Stmt check(Stmt::If);
            check.line = source.line;
            check.col = source.column;
            check.expr.reset(new Expr(Expr::Eq));
            check.expr->a = cnNamedValue(stepName, source.line, source.column);
            check.expr->b = cnI32Constant(0, source.line, source.column);
            check.expr->line = source.line;
            check.expr->col = source.column;
            check.thenBody.push_back(std::move(trap));
            result.forInit.push_back(std::move(check));
        }
    }

    Stmt index(Stmt::Let);
    index.name = indexName;
    index.line = source.line;
    index.col = source.column;
    index.ty = Ty::I64;
    index.expr = cnCast(cnNamedValue(startName, source.line, source.column), Ty::I64,
                        source.line, source.column);
    result.forInit.push_back(std::move(index));

    E endValue = cnCast(cnNamedValue(endName, source.line, source.column), Ty::I64,
                        source.line, source.column);
    if (dynamicStep) {
        auto comparison = [&](Expr::Kind kind, E left, E right) {
            E value(new Expr(kind));
            value->a = std::move(left);
            value->b = std::move(right);
            value->line = source.line;
            value->col = source.column;
            return value;
        };
        E positive = comparison(Expr::And,
            comparison(Expr::Gt, cnNamedValue(stepName, source.line, source.column),
                       cnI32Constant(0, source.line, source.column)),
            comparison(Expr::Le, cnNamedValue(indexName, source.line, source.column),
                       cnCast(cnNamedValue(endName, source.line, source.column), Ty::I64,
                              source.line, source.column)));
        E negative = comparison(Expr::And,
            comparison(Expr::Lt, cnNamedValue(stepName, source.line, source.column),
                       cnI32Constant(0, source.line, source.column)),
            comparison(Expr::Ge, cnNamedValue(indexName, source.line, source.column),
                       std::move(endValue)));
        result.expr = comparison(Expr::Or, std::move(positive), std::move(negative));
    } else {
        E comparisonValue(new Expr(step > 0 ? Expr::Le : Expr::Ge));
        comparisonValue->a = cnNamedValue(indexName, source.line, source.column);
        comparisonValue->b = std::move(endValue);
        comparisonValue->line = source.line;
        comparisonValue->col = source.column;
        result.expr = std::move(comparisonValue);
    }

    Stmt advance(Stmt::Assign);
    advance.name = indexName;
    advance.line = source.line;
    advance.col = source.column;
    E add(new Expr(Expr::Add));
    add->a = cnNamedValue(indexName, source.line, source.column);
    add->b = dynamicStep
        ? cnCast(cnNamedValue(stepName, source.line, source.column), Ty::I64,
                 source.line, source.column)
        : cnI64Constant(step, source.line, source.column);
    add->line = source.line;
    add->col = source.column;
    advance.expr = std::move(add);
    result.forStep.push_back(std::move(advance));

    if (!source.name.empty()) {
        Stmt counter(Stmt::Let);
        counter.name = source.name;
        counter.line = source.line;
        counter.col = source.column;
        counter.ty = Ty::I32;
        counter.isConst = true;
        counter.expr = cnCast(cnNamedValue(indexName, source.line, source.column), Ty::I32,
                              source.line, source.column);
        result.thenBody.push_back(std::move(counter));
    }
    CnLoweringContext bodyContext = context;
    bodyContext.scopes.emplace_back();
    if (!source.name.empty()) bodyContext.scopes.back()[source.name] = CnBinding{Ty::I32, false, 0};
    std::vector<Stmt> body = cnStatementsToAster(source.body, bodyContext);
    for (auto& statement : body) result.thenBody.push_back(std::move(statement));
    return result;
}

static Stmt cnForEachLoopToAster(const aster_cn::Statement& source,
                                 CnLoweringContext& context) {
    if (!source.hasExpression)
        throw Error(loc(source.line, source.column, "foreach source is missing"));
    const Ty iterableType = cnExpressionType(source.expression, context);
    if (iterableType.isString) {
        const bool hasIndex = !source.secondaryName.empty();
        const std::string indexBinding = hasIndex ? source.name : std::string();
        const std::string elementBinding = hasIndex ? source.secondaryName : source.name;
        if (elementBinding.empty() || (hasIndex && indexBinding == elementBinding))
            throw Error(loc(source.line, source.column, "foreach bindings must have distinct names"));

        static uint64_t nextHiddenStringLoopId = 0;
        const std::string prefix = "__aster_cn_string_foreach_" +
                                   std::to_string(nextHiddenStringLoopId++);
        const std::string stringName = prefix + "_value";
        const std::string indexName = prefix + "_index";
        const std::string lengthName = prefix + "_length";
        Stmt result(Stmt::For);
        result.line = source.line;
        result.col = source.column;

        Stmt stringValue(Stmt::Let);
        stringValue.name = stringName;
        stringValue.line = source.line;
        stringValue.col = source.column;
        stringValue.ty = Ty::string();
        stringValue.isPtr = true;
        stringValue.expr = cnExpressionToAster(source.expression, context.strings, &context);
        result.forInit.push_back(std::move(stringValue));

        Stmt length(Stmt::Let);
        length.name = lengthName;
        length.line = source.line;
        length.col = source.column;
        length.ty = Ty::I32;
        length.expr.reset(new Expr(Expr::Num, 0));
        length.expr->line = source.line;
        length.expr->col = source.column;
        result.forInit.push_back(std::move(length));

        E scanAddress(new Expr(Expr::Add));
        scanAddress->a = cnNamedValue(stringName, source.line, source.column);
        scanAddress->b = cnNamedValue(lengthName, source.line, source.column);
        scanAddress->line = source.line;
        scanAddress->col = source.column;
        E scanByte(new Expr(Expr::Call));
        scanByte->name = "load_u8";
        scanByte->args.push_back(std::move(scanAddress));
        scanByte->line = source.line;
        scanByte->col = source.column;
        E byteNotZero(new Expr(Expr::Ne));
        byteNotZero->a = std::move(scanByte);
        byteNotZero->b.reset(new Expr(Expr::Num, 0));
        byteNotZero->line = source.line;
        byteNotZero->col = source.column;
        byteNotZero->b->line = source.line;
        byteNotZero->b->col = source.column;
        E pointerNotNull(new Expr(Expr::Ne));
        pointerNotNull->a = cnNamedValue(stringName, source.line, source.column);
        pointerNotNull->b.reset(new Expr(Expr::Num, 0));
        pointerNotNull->line = source.line;
        pointerNotNull->col = source.column;
        pointerNotNull->b->line = source.line;
        pointerNotNull->b->col = source.column;
        Stmt scan(Stmt::While);
        scan.line = source.line;
        scan.col = source.column;
        scan.expr.reset(new Expr(Expr::And));
        scan.expr->a = std::move(pointerNotNull);
        scan.expr->b = std::move(byteNotZero);
        scan.expr->line = source.line;
        scan.expr->col = source.column;
        Stmt scanAdvance(Stmt::Assign);
        scanAdvance.name = lengthName;
        scanAdvance.line = source.line;
        scanAdvance.col = source.column;
        scanAdvance.expr.reset(new Expr(Expr::Add));
        scanAdvance.expr->a = cnNamedValue(lengthName, source.line, source.column);
        scanAdvance.expr->b.reset(new Expr(Expr::Num, 1));
        scanAdvance.expr->line = source.line;
        scanAdvance.expr->col = source.column;
        scanAdvance.expr->b->line = source.line;
        scanAdvance.expr->b->col = source.column;
        scan.thenBody.push_back(std::move(scanAdvance));
        result.forInit.push_back(std::move(scan));

        Stmt start(Stmt::Let);
        start.name = indexName;
        start.line = source.line;
        start.col = source.column;
        start.ty = Ty::I32;
        start.expr.reset(new Expr(Expr::Num, 0));
        start.expr->line = source.line;
        start.expr->col = source.column;
        result.forInit.push_back(std::move(start));

        E condition(new Expr(Expr::Lt));
        condition->a = cnNamedValue(indexName, source.line, source.column);
        condition->b = cnNamedValue(lengthName, source.line, source.column);
        condition->line = source.line;
        condition->col = source.column;
        result.expr = std::move(condition);

        Stmt advance(Stmt::Assign);
        advance.name = indexName;
        advance.line = source.line;
        advance.col = source.column;
        advance.expr.reset(new Expr(Expr::Add));
        advance.expr->a = cnNamedValue(indexName, source.line, source.column);
        advance.expr->b.reset(new Expr(Expr::Num, 1));
        advance.expr->line = source.line;
        advance.expr->col = source.column;
        advance.expr->b->line = source.line;
        advance.expr->b->col = source.column;
        result.forStep.push_back(std::move(advance));

        CnLoweringContext bodyContext = context;
        bodyContext.scopes.emplace_back();
        E elementAddress(new Expr(Expr::Add));
        elementAddress->a = cnNamedValue(stringName, source.line, source.column);
        elementAddress->b = cnNamedValue(indexName, source.line, source.column);
        elementAddress->line = source.line;
        elementAddress->col = source.column;
        E elementByte(new Expr(Expr::Call));
        elementByte->name = "load_u8";
        elementByte->args.push_back(std::move(elementAddress));
        elementByte->line = source.line;
        elementByte->col = source.column;
        Stmt element(Stmt::Let);
        element.name = elementBinding;
        element.line = source.line;
        element.col = source.column;
        element.ty = Ty::Char;
        element.isConst = true;
        element.expr.reset(new Expr(Expr::Cast));
        element.expr->ty = Ty::Char;
        element.expr->a = std::move(elementByte);
        element.expr->line = source.line;
        element.expr->col = source.column;
        result.thenBody.push_back(std::move(element));
        bodyContext.scopes.back()[elementBinding] = CnBinding{Ty::Char, false, 0};

        if (hasIndex) {
            Stmt visibleIndex(Stmt::Let);
            visibleIndex.name = indexBinding;
            visibleIndex.line = source.line;
            visibleIndex.col = source.column;
            visibleIndex.ty = Ty::I32;
            visibleIndex.isConst = true;
            visibleIndex.expr = cnNamedValue(indexName, source.line, source.column);
            result.thenBody.push_back(std::move(visibleIndex));
            bodyContext.scopes.back()[indexBinding] = CnBinding{Ty::I32, false, 0};
        }

        std::vector<Stmt> body = cnStatementsToAster(source.body, bodyContext);
        for (auto& statement : body) result.thenBody.push_back(std::move(statement));
        return result;
    }
    if (!source.hasExpression || source.expression.kind != "Identifier")
        throw Error(loc(source.line, source.column,
                        "array traversal currently requires a named local array"));
    const CnBinding array = context.findBinding(source.expression.value,
                                                source.expression.line, source.expression.column);
    if (!array.isArray || array.arrayLength == 0)
        throw Error(loc(source.expression.line, source.expression.column,
                        "foreach source is not a fixed-size local array: " + source.expression.value));

    const bool hasIndex = !source.secondaryName.empty();
    const std::string indexBinding = hasIndex ? source.name : std::string();
    const std::string elementBinding = hasIndex ? source.secondaryName : source.name;
    if (elementBinding.empty() || (hasIndex && indexBinding == elementBinding))
        throw Error(loc(source.line, source.column, "foreach bindings must have distinct names"));

    static uint64_t nextHiddenLoopId = 0;
    const std::string indexName = "__aster_cn_foreach_" + std::to_string(nextHiddenLoopId++) + "_index";
    Stmt result(Stmt::For);
    result.line = source.line;
    result.col = source.column;

    Stmt start(Stmt::Let);
    start.name = indexName;
    start.line = source.line;
    start.col = source.column;
    start.ty = Ty::I32;
    start.expr.reset(new Expr(Expr::Num, 0));
    start.expr->line = source.line;
    start.expr->col = source.column;
    result.forInit.push_back(std::move(start));

    E condition(new Expr(Expr::Lt));
    condition->a = cnNamedValue(indexName, source.line, source.column);
    condition->b.reset(new Expr(Expr::Num, array.arrayLength));
    condition->line = source.line;
    condition->col = source.column;
    condition->b->line = source.line;
    condition->b->col = source.column;
    result.expr = std::move(condition);

    Stmt advance(Stmt::Assign);
    advance.name = indexName;
    advance.line = source.line;
    advance.col = source.column;
    E increment(new Expr(Expr::Add));
    increment->a = cnNamedValue(indexName, source.line, source.column);
    increment->b.reset(new Expr(Expr::Num, 1));
    increment->line = source.line;
    increment->col = source.column;
    increment->b->line = source.line;
    increment->b->col = source.column;
    advance.expr = std::move(increment);
    result.forStep.push_back(std::move(advance));

    CnLoweringContext bodyContext = context;
    bodyContext.scopes.emplace_back();
    Stmt element(Stmt::Let);
    element.name = elementBinding;
    element.line = source.line;
    element.col = source.column;
    element.ty = array.type;
    element.isPtr = array.type == Ty::Ptr;
    element.isBool = array.type == Ty::Bool;
    element.isConst = true;
    element.expr.reset(new Expr(Expr::Index));
    element.expr->name = source.expression.value;
    // C-IMP-4 (§3.6): a global array is traversed through its ABI symbol;
    // a shadowing local array keeps the source spelling.
    if (cnIsUnshadowedTopLevelGlobal(&context, element.expr->name))
        element.expr->name = cnGlobalSymbolName(element.expr->name);
    element.expr->a = cnNamedValue(indexName, source.line, source.column);
    element.expr->line = source.line;
    element.expr->col = source.column;
    result.thenBody.push_back(std::move(element));
    bodyContext.scopes.back()[elementBinding] = CnBinding{array.type, false, 0};

    if (hasIndex) {
        Stmt visibleIndex(Stmt::Let);
        visibleIndex.name = indexBinding;
        visibleIndex.line = source.line;
        visibleIndex.col = source.column;
        visibleIndex.ty = Ty::I32;
        visibleIndex.isConst = true;
        visibleIndex.expr = cnNamedValue(indexName, source.line, source.column);
        result.thenBody.push_back(std::move(visibleIndex));
        bodyContext.scopes.back()[indexBinding] = CnBinding{Ty::I32, false, 0};
    }

    std::vector<Stmt> body = cnStatementsToAster(source.body, bodyContext);
    for (auto& statement : body) result.thenBody.push_back(std::move(statement));
    return result;
}


static CnMatchConstant cnMatchConstantToAster(const aster_cn::Expression& source,
                                             Ty subjectType,
                                             CnLoweringContext& context) {
    if (!tyIsInteger(cnExpressionType(source, context)))
        throw Error(loc(source.line, source.column, "match values must be integer constants"));
    E value = cnExpressionToAster(source, context.strings, &context);
    int64_t folded = 0;
    if (!constantInteger(*value, folded))
        throw Error(loc(source.line, source.column,
                        "match values must be compile-time integer constants"));
    folded = foldAtExprType(constExprType(*value), subjectType, folded);
    if (!caseValueFits(subjectType, folded))
        throw Error(loc(source.line, source.column,
                        "match value does not fit " + tyNameFull(subjectType)));
    return {std::move(value), folded};
}

static std::vector<Stmt> cnMatchToAster(const aster_cn::Statement& source,
                                        CnLoweringContext& context) {
    // P1-9: an empty match is allowed by the EBNF. It lowers to just the
    // subject evaluation (kept, so a subject with side effects still runs,
    // then discarded — no temp name is minted, so several empty matches
    // in one function cannot collide) plus the else body when present.
    if (source.hasExpression && source.caseValues.empty()) {
        std::vector<Stmt> result;
        std::vector<Stmt> subjectPrefix;
        E subject = cnLowerStatementExpression(source.expression, context.strings,
                                               context, subjectPrefix);
        for (auto& statement : subjectPrefix) result.push_back(std::move(statement));
        Stmt discard(Stmt::Expr);
        discard.line = source.line;
        discard.col = source.column;
        discard.expr = std::move(subject);
        result.push_back(std::move(discard));
        if (source.hasElse) {
            CnLoweringContext elseContext = context;
            elseContext.scopes.emplace_back();
            std::vector<Stmt> elseBody = cnStatementsToAster(source.elseBody, elseContext);
            for (auto& statement : elseBody) result.push_back(std::move(statement));
        }
        return result;
    }
    if (!source.hasExpression || source.caseValues.empty() ||
        source.caseValues.size() != source.branches.size())
        throw Error(loc(source.line, source.column, "invalid match AST"));
    const Ty subjectType = cnExpressionType(source.expression, context);
    if (!tyIsInteger(subjectType))
        throw Error(loc(source.expression.line ? source.expression.line : source.line,
                        source.expression.column ? source.expression.column : source.column,
                        "match subject must be an integer type"));

    std::vector<Stmt> subjectPrefix;
    E subject = cnLowerStatementExpression(source.expression, context.strings,
                                             context, subjectPrefix);
    int64_t subjectConstant = 0;
    if (constantInteger(*subject, subjectConstant) &&
        !caseValueFits(subjectType,
                       foldAtExprType(constExprType(*subject), subjectType, subjectConstant)))
        throw Error(loc(source.expression.line ? source.expression.line : source.line,
                        source.expression.column ? source.expression.column : source.column,
                        "match subject constant does not fit its type"));

    static uint64_t nextHiddenMatchId = 0;
    const std::string subjectName = "__aster_cn_match_" + std::to_string(nextHiddenMatchId++);
    Stmt savedSubject(Stmt::Let);
    savedSubject.name = subjectName;
    savedSubject.line = source.line;
    savedSubject.col = source.column;
    savedSubject.ty = subjectType;
    savedSubject.expr = std::move(subject);

    std::set<uint64_t> seen;
    CnLoweringContext elseContext = context;
    elseContext.scopes.emplace_back();
    std::vector<Stmt> chain = source.hasElse
        ? cnStatementsToAster(source.elseBody, elseContext) : std::vector<Stmt>{};
    for (size_t branch = source.caseValues.size(); branch-- > 0;) {
        if (source.caseValues[branch].empty())
            throw Error(loc(source.line, source.column, "a match branch needs at least one value"));
        E condition;
        for (const auto& sourceValue : source.caseValues[branch]) {
            CnMatchConstant matchValue = cnMatchConstantToAster(
                sourceValue, subjectType, context);
            if (!seen.insert(static_cast<uint64_t>(matchValue.folded)).second)
                throw Error(loc(sourceValue.line, sourceValue.column,
                                "duplicate match value " + std::to_string(matchValue.folded)));

            E equal(new Expr(Expr::Eq));
            equal->a = cnNamedValue(subjectName, source.line, source.column);
            equal->b = subjectType.k == Ty::Enum
                ? std::move(matchValue.value)
                : cnCast(std::move(matchValue.value), subjectType,
                         sourceValue.line, sourceValue.column);
            equal->line = sourceValue.line;
            equal->col = sourceValue.column;
            if (!condition) condition = std::move(equal);
            else {
                E either(new Expr(Expr::Or));
                either->a = std::move(condition);
                either->b = std::move(equal);
                either->line = sourceValue.line;
                either->col = sourceValue.column;
                condition = std::move(either);
            }
        }

        Stmt arm(Stmt::If);
        arm.line = source.line;
        arm.col = source.column;
        arm.expr = std::move(condition);
        CnLoweringContext branchContext = context;
        branchContext.scopes.emplace_back();
        arm.thenBody = cnStatementsToAster(source.branches[branch], branchContext);
        arm.elseBody = std::move(chain);
        chain.clear();
        chain.push_back(std::move(arm));
    }

    std::vector<Stmt> result;
    result.reserve(subjectPrefix.size() + chain.size() + 1);
    for (auto& statement : subjectPrefix)
        result.push_back(std::move(statement));
    result.push_back(std::move(savedSubject));
    for (auto& statement : chain) result.push_back(std::move(statement));
    return result;
}

static std::vector<Stmt> cnIfToAster(const aster_cn::Statement& source, size_t branch,
                                     CnLoweringContext& context) {
    if (branch >= source.conditions.size() || branch >= source.branches.size())
        throw Error(loc(source.line, source.column, "invalid conditional AST"));
    cnRequireCondition(source.conditions[branch], context);
    std::vector<Stmt> lowered;
    std::vector<Stmt> conditionPrefix;
    Stmt conditional(Stmt::If);
    conditional.line = source.line;
    conditional.col = source.column;
    conditional.expr = cnConditionToAster(source.conditions[branch], context, conditionPrefix);
    CnLoweringContext thenContext = context;
    thenContext.scopes.emplace_back();
    conditional.thenBody = cnStatementsToAster(source.branches[branch], thenContext);
    if (branch + 1 < source.conditions.size()) {
        std::vector<Stmt> nested = cnIfToAster(source, branch + 1, context);
        for (auto& statement : nested)
            conditional.elseBody.push_back(std::move(statement));
    }
    else if (source.hasElse) {
        CnLoweringContext elseContext = context;
        elseContext.scopes.emplace_back();
        conditional.elseBody = cnStatementsToAster(source.elseBody, elseContext);
    }
    for (auto& statement : conditionPrefix)
        lowered.push_back(std::move(statement));
    lowered.push_back(std::move(conditional));
    return lowered;
}

static std::vector<Stmt> cnStatementsToAster(const std::vector<aster_cn::Statement>& source,
                                            CnLoweringContext& context) {
    std::vector<Stmt> result;
    result.reserve(source.size());
    for (const auto& statement : source) {
        if (context.validatingClosureBody) {
            if (statement.hasExpression)
                cnValidateClosureExpression(statement.expression, context);
            for (const auto& expression : statement.expressions)
                cnValidateClosureExpression(expression, context);
            for (const auto& expression : statement.conditions)
                cnValidateClosureExpression(expression, context);
            for (const auto& values : statement.caseValues)
                for (const auto& expression : values)
                    cnValidateClosureExpression(expression, context);
        }
        if (statement.kind == "VariableDeclaration" || statement.kind == "ConstantDeclaration") {
            const bool inferredClosure = statement.typeName.empty() && statement.hasExpression &&
                statement.expression.kind == "ClosureExpression";
            const Ty declaredType = statement.typeName.empty()
                ? (inferredClosure ? cnExpressionType(statement.expression, context) : Ty::Void)
                : cnBackendType(statement.typeName, statement.line, statement.column);
            if (declaredType == Ty::Void)
                throw Error(loc(statement.line, statement.column, "void cannot be used as a local variable type"));
            const bool defaultable = statement.kind == "VariableDeclaration" &&
                statement.arrayDimensions.empty() && declaredType != Ty::Void;
            if ((statement.typeName.empty() && !inferredClosure) ||
                (!statement.hasExpression && statement.arrayDimensions.empty() && !defaultable))
                throw Error(loc(statement.line, statement.column, "the current compiler backend requires a typed variable with an initializer"));
            if (statement.arrayDimensions.size() > 1)
                throw Error(loc(statement.line, statement.column, "the current compiler backend supports one-dimensional Chinese local arrays"));
            Stmt converted(Stmt::Let);
            converted.name = statement.name;
            converted.line = statement.line;
            converted.col = statement.column;
            converted.ty = declaredType;
            converted.isPtr = converted.ty == Ty::Ptr;
            converted.isBool = converted.ty == Ty::Bool;
            converted.isConst = statement.kind == "ConstantDeclaration";
            std::vector<Stmt> expressionPrefix;
            uint32_t localArrayLength = 0;
            if (!statement.arrayDimensions.empty()) {
                Expr::LitSuffix suffix = Expr::LSNone;
                const uint64_t length = cnIntegerValue(statement.arrayDimensions.front(), suffix,
                                                       statement.line, statement.column);
                // v0.23.84-dev (limits batch 2): the cap is byte-derived,
                // like the English frontend's — one array may use at most
                // kMaxHighArrayBytes of frame.
                const uint32_t localLimit = localArrayElemLimit(declaredType);
                if (suffix != Expr::LSNone || length == 0 || length > localLimit)
                    throw Error(loc(statement.line, statement.column, "array length must be between 1 and "+std::to_string(localLimit)));
                converted.isArray = true;
                converted.count = static_cast<uint32_t>(length);
                localArrayLength = converted.count;
                converted.dims.push_back(converted.count);
                if (statement.expression.kind == "ArrayLiteral") {
                    if (statement.expression.children.size() != converted.count)
                        throw Error(loc(statement.line, statement.column,
                                        "array literal length does not match declared array length"));
                    // Aggregate elements are materialized by the indexed stores
                    // below; scalar arrays use the native zero-fill initializer.
                    if (!tyIsStruct(converted.ty))
                        converted.expr.reset(new Expr(Expr::Num, 0));
                } else if (!statement.hasExpression) {
                    if (statement.typeName == "string")
                        converted.expr = cnEmptyStringValue(context.strings, statement.line, statement.column);
                    else if (!tyIsStruct(converted.ty))
                        converted.expr = converted.ty.k == Ty::Enum
                            ? cnEnumDefaultValue(converted.ty, statement.line, statement.column)
                            : E(new Expr(Expr::Num, 0));
                } else {
                    converted.expr = cnLowerStatementExpression(statement.expression,
                                                                  context.strings, context,
                                                                  expressionPrefix);
                }
            } else {
                if (statement.hasExpression)
                    converted.expr = cnLowerStatementExpressionAs(statement.expression, declaredType,
                                                                    context.strings, context,
                                                                    expressionPrefix);
                else if (!tyIsStruct(converted.ty))
                    converted.expr = converted.ty == Ty::Ptr && statement.typeName == "string"
                        ? cnEmptyStringValue(context.strings, statement.line, statement.column)
                        : cnDefaultValue(converted.ty, statement.line, statement.column);
            }
            CnBinding localBinding{converted.ty, converted.isArray, converted.count};
            // D-3 (i): a `let f: fn(...) -> T` local is a callable value:
            // carry the signature on the Stmt (so the shared Sema sees the
            // indirect call with its arity) and on the binding (so
            // cnFunctionValueSignature answers calls through it).
            // Parameters and globals already do this; locals did not, so a
            // call through one (`cb(user)`) had no determinable type.
            FuncSig localFuncSig;
            bool localIsFunc = cnPointerElementFunctionSignature(statement.typeName, declaredType,
                                                                 statement.line, statement.column,
                                                                 localFuncSig);
            if (localIsFunc) {
                converted.funcSig = localFuncSig;
                converted.isFunc = true;
                localBinding.isFunc = true;
                localBinding.funcSig = localFuncSig;
            }
            // v0.23.82-dev [fv]: the return slot beside funcSig, so a call
            // through this local (`g()`) is checked for what it returns.
            // A local of a fn type whose return is itself a fn fills it;
            // any other local leaves it empty, as before.
            FuncSig localReturnFuncSig;
            if (cnVariableReturnFunctionSignature(statement.typeName, declaredType,
                                                  statement.line, statement.column,
                                                  localReturnFuncSig)) {
                converted.returnFuncSig = localReturnFuncSig;
                converted.returnIsFunc = true;
                localBinding.returnFuncSig = localReturnFuncSig;
                localBinding.returnIsFunc = true;
            }
            context.scopes.back()[statement.name] = std::move(localBinding);
            for (auto& prefixStatement : expressionPrefix)
                result.push_back(std::move(prefixStatement));
            result.push_back(std::move(converted));
            if (!statement.hasExpression && statement.arrayDimensions.empty() &&
                tyIsStruct(declaredType)) {
                std::vector<std::string> path;
                cnAppendStructStringDefaults(result, statement.name, declaredType, path,
                                             context.strings, statement.line, statement.column);
                path.clear();
                cnAppendStructEnumDefaults(result, statement.name, declaredType, path,
                                           statement.line, statement.column);
            }
            if (!statement.hasExpression && !statement.arrayDimensions.empty() &&
                tyIsStruct(declaredType)) {
                for (uint32_t index = 0; index < localArrayLength; ++index) {
                    std::vector<std::string> path;
                    cnAppendStructStringDefaults(result, statement.name, declaredType, path,
                                                 context.strings, statement.line,
                                                 statement.column, &index);
                    path.clear();
                    cnAppendStructEnumDefaults(result, statement.name, declaredType, path,
                                               statement.line, statement.column, &index);
                }
            }
            if (!statement.arrayDimensions.empty() && statement.expression.kind == "ArrayLiteral") {
                for (size_t index = 0; index < statement.expression.children.size(); ++index) {
                    Stmt element(Stmt::IndexAssign);
                    element.name = statement.name;
                    element.line = statement.line;
                    element.col = statement.column;
                    element.subs = 1;
                    element.isArrayInit = statement.kind == "ConstantDeclaration";
                    element.idx.reset(new Expr(Expr::Num, index));
                    element.expr = cnExpressionToAsterAs(statement.expression.children[index],
                        declaredType, context.strings, &context);
                    result.push_back(std::move(element));
                }
            }
        } else if (statement.kind == "AssignmentStatement") {
            if (statement.expression.kind != "Assignment" || statement.expression.children.size() != 2)
                throw Error(loc(statement.line, statement.column, "invalid assignment"));
            aster_cn::Expression targetExpression = statement.expression.children[0];
            std::vector<Stmt> targetPrefix;
            aster_cn::Expression materializedTarget;
            if (cnTryMaterializeClassFieldReceiver(targetExpression, context.strings,
                                                   context, targetPrefix, materializedTarget)) {
                targetExpression = std::move(materializedTarget);
            } else if (targetExpression.kind == "Index" && targetExpression.children.size() == 2 &&
                       targetExpression.children[0].kind == "Member" &&
                       cnTryMaterializeClassFieldReceiver(targetExpression.children[0],
                                                          context.strings, context,
                                                          targetPrefix, materializedTarget)) {
                targetExpression.children[0] = std::move(materializedTarget);
            }
            const auto& target = targetExpression;
            if (target.kind == "Identifier") {
                cnRequireTopLevelGlobalAccess(target.value, &context,
                                              target.line, target.column);
                CnBinding binding;
                if (context.findLocalBinding(target.value, binding) &&
                    binding.isArray && binding.isClosureCapture)
                    throw Error(loc(target.line, target.column,
                                    "cannot assign to a captured array as a whole: " +
                                    target.value));
            }
            const bool fieldElement = target.kind == "Index" && target.children.size() == 2 &&
                target.children[0].kind == "Member";
            const bool staticArrayElementTarget = fieldElement &&
                target.children[0].children.size() == 2 &&
                cnIsClassQualifier(target.children[0].children[0], context);
            const bool staticFieldTarget = target.kind == "Member" &&
                target.children.size() == 2 &&
                cnIsClassQualifier(target.children[0], context);
            const Ty targetType = cnExpressionType(target, context);
            // D-3 (i): dereference assignment `*p = v` / `*(p + n) = v`
            // (the mainline Stmt::DerefAssign). The CN lowering had no
            // case for it, so the framework's out-parameter writes
            // (`*(out + 0) = first;`) fell through to the error below.
            const bool derefTarget = target.kind == "Unary" && target.value == "*" &&
                target.children.size() == 1;
            Ty derefElementType = targetType;
            if (derefTarget) {
                const Ty pointerType = cnExpressionType(target.children[0], context);
                if (tyIsPtrToElem(pointerType)) derefElementType = ptrElemType(pointerType);
            }
            const CnStaticClassFieldInfo* staticField = staticFieldTarget
                ? cnFindClassStaticField(g_cnClassIndex.at(target.children[0].value),
                                         target.children[1].value)
                : nullptr;
            if (staticField && staticField->arrayLength != 0)
                throw Error(loc(target.line, target.column,
                                "cannot assign to a static array as a whole: " +
                                target.children[1].value));
            E capturedTargetValue;
            if (target.kind == "Identifier")
                capturedTargetValue = cnClosureCapturedValue(context, target.value,
                                                              target.line, target.column);
            const bool capturedTarget = static_cast<bool>(capturedTargetValue);
            E capturedArrayTargetValue;
            if (target.kind == "Index" && target.children.size() == 2 &&
                target.children[0].kind == "Identifier") {
                capturedArrayTargetValue = cnClosureCapturedValue(
                    context, target.children[0].value, target.children[0].line,
                    target.children[0].column);
            }
            const bool capturedArrayTarget = static_cast<bool>(capturedArrayTargetValue);
            Stmt converted(derefTarget ? Stmt::DerefAssign :
                           target.kind == "Index" &&
                               (!fieldElement || staticArrayElementTarget) &&
                               !capturedArrayTarget
                               ? Stmt::IndexAssign :
                           ((!staticFieldTarget && target.kind == "Member") ||
                            (fieldElement && !staticArrayElementTarget) ||
                            capturedTarget || capturedArrayTarget)
                               ? Stmt::FieldAssign : Stmt::Assign);
            if (target.kind == "Identifier" && capturedTarget)
                converted.idx = std::move(capturedTargetValue);
            else if (target.kind == "Identifier") {
                converted.name = target.value;
                // C-IMP-4 (§3.6): assigning a top-level global stores
                // through its ABI symbol; a shadowing local keeps the source
                // spelling (same rule as identifier loads).
                if (cnIsUnshadowedTopLevelGlobal(&context, target.value))
                    converted.name = cnGlobalSymbolName(target.value);
            }
            else if (target.kind == "Index" && target.children.size() == 2 &&
                     target.children[0].kind == "Identifier") {
                if (capturedArrayTarget) {
                    converted.idx = cnExpressionToAster(target, context.strings, &context);
                } else {
                    converted.name = target.children[0].value;
                    // C-IMP-4 (§3.6): same rule as identifier loads — a
                    // top-level global array element is stored through its
                    // ABI symbol, a shadowing local array keeps the source
                    // spelling.
                    if (cnIsUnshadowedTopLevelGlobal(&context, converted.name))
                        converted.name = cnGlobalSymbolName(converted.name);
                    converted.idx = cnExpressionToAster(target.children[1], context.strings, &context);
                }
            } else if (target.kind == "Member") {
                if (staticField) converted.name = staticField->globalName;
                else converted.idx = cnExpressionToAster(target, context.strings, &context);
            } else if (staticArrayElementTarget) {
                const CnStaticClassFieldInfo* staticArray = cnFindClassStaticField(
                    g_cnClassIndex.at(target.children[0].children[0].value),
                    target.children[0].children[1].value);
                if (!staticArray || staticArray->arrayLength == 0)
                    throw Error(loc(target.line, target.column,
                                    "assignment target is not a static array element"));
                converted.name = staticArray->globalName;
                converted.idx = cnExpressionToAster(target.children[1], context.strings,
                                                    &context);
            } else if (fieldElement) {
                converted.idx = cnExpressionToAster(target, context.strings, &context);
            } else if (derefTarget) {
                converted.idx = cnExpressionToAster(target.children[0], context.strings, &context);
            } else {
                throw Error(loc(statement.line, statement.column,
                                "assignment target must be a variable, field, or named array element"));
            }
            converted.line = statement.line;
            converted.col = statement.column;
            std::vector<Stmt> expressionPrefix;
            converted.expr = cnLowerStatementExpressionAs(statement.expression.children[1],
                                                          derefTarget ? derefElementType : targetType,
                                                          context.strings, context,
                                                          expressionPrefix);
            for (auto& prefixStatement : targetPrefix)
                result.push_back(std::move(prefixStatement));
            for (auto& prefixStatement : expressionPrefix)
                result.push_back(std::move(prefixStatement));
            result.push_back(std::move(converted));
        } else if (statement.kind == "ReturnStatement") {
            Stmt converted(Stmt::Return);
            converted.line = statement.line;
            converted.col = statement.column;
            std::vector<Stmt> expressionPrefix;
            if (statement.hasExpression)
                converted.expr = cnLowerStatementExpressionAs(statement.expression, context.returnType,
                                                               context.strings, context,
                                                               expressionPrefix);
            for (auto& prefixStatement : expressionPrefix)
                result.push_back(std::move(prefixStatement));
            result.push_back(std::move(converted));
        } else if (statement.kind == "IfStatement") {
            std::vector<Stmt> lowered = cnIfToAster(statement, 0, context);
            for (auto& conditional : lowered)
                result.push_back(std::move(conditional));
        } else if (statement.kind == "MatchStatement") {
            std::vector<Stmt> lowered = cnMatchToAster(statement, context);
            for (auto& matchStatement : lowered) result.push_back(std::move(matchStatement));
        } else if (statement.kind == "WhileLoopStatement") {
            cnRequireCondition(statement.expression, context);
            std::vector<Stmt> conditionPrefix;
            E condition = cnConditionToAster(statement.expression, context, conditionPrefix);
            Stmt converted(Stmt::While);
            converted.line = statement.line;
            converted.col = statement.column;
            converted.label = statement.name;
            CnLoweringContext bodyContext = context;
            bodyContext.scopes.emplace_back();
            if (conditionPrefix.empty()) {
                converted.expr = std::move(condition);
                converted.thenBody = cnStatementsToAster(statement.body, bodyContext);
            } else {
                converted.expr.reset(new Expr(Expr::Num, 1));
                converted.expr->line = statement.expression.line;
                converted.expr->col = statement.expression.column;
                for (auto& prefixStatement : conditionPrefix)
                    converted.thenBody.push_back(std::move(prefixStatement));

                Stmt stop(Stmt::If);
                stop.line = statement.expression.line;
                stop.col = statement.expression.column;
                stop.expr.reset(new Expr(Expr::Not));
                stop.expr->a = std::move(condition);
                stop.expr->line = statement.expression.line;
                stop.expr->col = statement.expression.column;
                Stmt breakStatement(Stmt::Break);
                breakStatement.line = statement.expression.line;
                breakStatement.col = statement.expression.column;
                stop.thenBody.push_back(std::move(breakStatement));
                converted.thenBody.push_back(std::move(stop));

                std::vector<Stmt> body = cnStatementsToAster(statement.body, bodyContext);
                for (auto& bodyStatement : body)
                    converted.thenBody.push_back(std::move(bodyStatement));
            }
            result.push_back(std::move(converted));
        } else if (statement.kind == "CountLoopStatement") {
            result.push_back(cnCountLoopToAster(statement, context));
        } else if (statement.kind == "ForEachLoopStatement") {
            result.push_back(cnForEachLoopToAster(statement, context));
        } else if (statement.kind == "EnumLoopStatement") {
            result.push_back(cnEnumLoopToAster(statement, context));
        } else if (statement.kind == "BreakStatement" || statement.kind == "ContinueStatement") {
            Stmt converted(statement.kind == "BreakStatement" ? Stmt::Break : Stmt::Continue);
            converted.line = statement.line;
            converted.col = statement.column;
            converted.label = statement.name;
            result.push_back(std::move(converted));
        } else if (statement.kind == "ExpressionStatement") {
            if (statement.expression.kind != "Call")
                throw Error(loc(statement.line, statement.column, "only call expression statements are supported by the current compiler backend"));
            std::vector<Stmt> adapterPrefix;
            Stmt converted(Stmt::Expr);
            converted.line = statement.line;
            converted.col = statement.column;
            converted.expr = cnLowerStatementExpression(statement.expression,
                                                         context.strings, context,
                                                         adapterPrefix);
            for (auto& prefixStatement : adapterPrefix)
                result.push_back(std::move(prefixStatement));
            result.push_back(std::move(converted));
        } else {
            throw Error(loc(statement.line, statement.column, "statement '" + statement.kind + "' is not supported by the current compiler backend"));
        }
    }
    return result;
}

static bool cnStructHasStringField(Ty type) {
    if (!tyIsStruct(type)) return false;
    for (const auto& field : structOf(type.sid).fields) {
        if (field.isString || field.ty.isString || cnStructHasStringField(field.ty))
            return true;
    }
    return false;
}

static void cnWriteAggregateBits(std::vector<uint8_t>& image, uint32_t offset,
                                 Ty type, uint64_t bits) {
    for (uint32_t byte = 0; byte < tySize(type); ++byte)
        image[offset + byte] = static_cast<uint8_t>(bits >> (byte * 8));
}

static std::vector<uint8_t> cnStructDefaultImage(Ty type, unsigned line,
                                                 unsigned column) {
    const StructDef& definition = structOf(type.sid);
    std::vector<uint8_t> image(definition.size, 0);
    for (const auto& field : definition.fields) {
        if (field.isString || field.ty.isString || cnStructHasStringField(field.ty))
            throw Error(loc(line, column,
                            "an uninitialized global struct cannot contain string fields: " +
                            definition.name));
        const uint32_t count = field.len == 0 ? 1 : field.len;
        const uint32_t elementSize = tySize(field.ty);
        for (uint32_t element = 0; element < count; ++element) {
            const uint32_t offset = field.offset + element * elementSize;
            if (tyIsStruct(field.ty)) {
                const std::vector<uint8_t> nested =
                    cnStructDefaultImage(field.ty, line, column);
                std::memcpy(image.data() + offset, nested.data(), nested.size());
            } else if (field.ty.k == Ty::Enum) {
                E value = cnEnumDefaultValue(field.ty, line, column);
                int64_t folded = 0;
                if (!constantInteger(*value, folded))
                    throw Error(loc(line, column,
                                    "enum has no constant default value in global struct: " +
                                    definition.name));
                cnWriteAggregateBits(image, offset, field.ty,
                                     static_cast<uint64_t>(folded));
            }
        }
    }
    return image;
}

static std::vector<uint8_t> cnStructConstantImage(
    Ty target, const aster_cn::Expression& source, const Expr& value,
    const CnLoweringContext& context, const std::string& globalName) {
    if (!tyIsStruct(target) || source.kind != "StructLiteral" || value.k != Expr::StructLit)
        throw Error(loc(source.line, source.column,
                        "global struct initializer must be a struct literal: " + globalName));
    const Ty sourceType = cnBackendType(source.value, source.line, source.column);
    if (sourceType != target)
        throw Error(loc(source.line, source.column,
                        "global struct initializer type mismatch: expected " +
                        tyNameFull(target) + ", got " + tyNameFull(sourceType)));
    const StructDef& definition = structOf(target.sid);
    if (structHasArrayField(target.sid))
        throw Error(loc(source.line, source.column,
                        "struct '" + definition.name +
                        "' contains an array field and cannot be initialized by a literal: " +
                        globalName));
    const size_t expected = definition.isUnion ? 1u : definition.fields.size();
    if (source.children.size() != expected || value.args.size() != expected)
        throw Error(loc(source.line, source.column,
                        "struct literal for '" + definition.name + "' has " +
                        std::to_string(source.children.size()) + " values but requires " +
                        std::to_string(expected) + ": " + globalName));
    std::vector<uint8_t> image(definition.size, 0);
    for (size_t index = 0; index < expected; ++index) {
        const StructField& field = definition.fields[index];
        const auto& sourceField = source.children[index];
        const Expr& fieldValue = *value.args[index];
        if (field.ty.k == Ty::Ptr || field.isString || field.ty.isString)
            throw Error(loc(sourceField.line, sourceField.column,
                            "global struct field '" + definition.name + "." + field.name +
                            "' cannot be initialized by a constant: " + globalName));
        if (tyIsStruct(field.ty)) {
            const std::vector<uint8_t> nested = cnStructConstantImage(
                field.ty, sourceField, fieldValue, context, globalName);
            std::memcpy(image.data() + field.offset, nested.data(), nested.size());
            continue;
        }
        const Ty actual = cnExpressionType(sourceField, context);
        const uint64_t bits = cnConstantScalarBits(field.ty, actual, fieldValue,
                                                   sourceField.line, sourceField.column);
        cnWriteAggregateBits(image, field.offset, field.ty, bits);
    }
    return image;
}

// Forward declarations for the D-2a modifier table (defined below, at
// global scope after the anonymous namespace closes); the NodeRow branch
// of cnRewriteImportedExpression classifies modifier calls with them.
// They must live here, outside `namespace {`, or they would declare
// distinct anonymous-namespace entities instead of the globals below.

static const std::map<std::string, CnD2aModifierInfo>& cnD2aModifierTable();
static bool cnD2aIsGrow(const std::string& name);

namespace {


static std::string cnModulePrefix(const std::string& name) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result = "__aster_mod_";
    for (unsigned char byte : name) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result + "_";
}

} // namespace  // P2: closed — cnIndexPackages lifted out (driver-called)

CnPackageIndex cnIndexPackages(const fs::path& directory, const fs::path& entry,
                                      aster_cn::ProjectLanguageConfig projectLanguage) {
    CnPackageIndex index;
    std::set<fs::path> paths;
    std::error_code directoryError;
    if (!fs::is_directory(directory, directoryError) || directoryError) return index;
    std::error_code entryError;
    const fs::path canonicalEntry = fs::canonical(entry, entryError);
    // Language policy is checked when a package is loaded, so an unrelated
    // source in a disallowed language does not stop package discovery.
    projectLanguage.hasAllowed = false;
    const auto options = fs::directory_options::skip_permission_denied;
    for (fs::recursive_directory_iterator it(directory, options), end; it != end; ++it) {
        const fs::directory_entry& candidate = *it;
        if (candidate.path().filename().string().front() == '.') {
            it.disable_recursion_pending();
            continue;
        }
        std::error_code error;
        if (candidate.path().extension() != ".ast" || !candidate.is_regular_file(error)) continue;
        const fs::path path = fs::canonical(candidate.path(), error);
        if (!error && (entryError || path != canonicalEntry)) paths.insert(path);
    }
    for (const fs::path& path : paths) {
        std::ifstream file(path, std::ios::binary);
        if (!file) continue;
        const std::string source(std::istreambuf_iterator<char>(file), {});
        try {
            // B-P1: the probe resolves the candidate's language the same
            // way the loader will (directive > per-file entry > project
            // default), so a package file in a mixed-language project is
            // indexed under its own language instead of being skipped.
            const auto language = aster_cn::selectLanguage(
                source, false, aster_cn::Language::Zh, projectLanguage, path.string());
            const std::vector<std::string> names = aster_cn::readPackageNames(source, language);
            if (names.empty()) continue;
            const std::string& canonical = names.front();
            auto& packageNames = index.namesByCanonical[canonical];
            if (packageNames.empty()) packageNames = names;
            index.filesByCanonical[canonical].push_back(path.string());
            for (const auto& name : names) {
                const auto existing = index.canonicalByName.find(name);
                if (existing != index.canonicalByName.end() && existing->second != canonical)
                    index.conflicts.push_back(name + " -> " + existing->second + " / " + canonical);
                else
                    index.canonicalByName.emplace(name, canonical);
            }
        } catch (const std::runtime_error&) {
            // This is a probe; compilation diagnoses errors in selected files.
        }
    }
    return index;
}
namespace {  // P2: reopened after cnIndexPackages


static void cnRequireImportedTypePublic(const CnImportedModule& module,
                                        const std::string& typeName,
                                        unsigned line, unsigned column) {
    const auto visibility = module.typeVisibility.find(typeName);
    if (visibility != module.typeVisibility.end() && visibility->second != "public")
        throw Error(loc(line, column, "type '" + typeName +
                        "' is not public in package '" + module.name + "'"));
}

static std::string cnRewriteImportedType(const std::string& name,
                                         const CnImportedModule* owner,
                                         const CnAliasModules& aliases,
                                         unsigned line, unsigned column) {
    // Closure / function types `closure(P1, P2): R` / `fn(P1, P2): R`
    // (the parser's internal spelling either way): rewrite each parameter
    // type and the return type. Without this, a closure type naming a
    // package type keeps the bare name and lowering fails with A-060.
    // Array dimensions live outside the type string, so there is no
    // suffix to preserve. Composes with the generic form below through
    // the recursion (`指针<闭包(点): 整数>` and the like).
    for (const size_t prefixLen : {size_t{8}, size_t{3}}) {
        if (name.size() < prefixLen) continue;
        const std::string prefix = name.substr(0, prefixLen);
        if (prefix != "closure(" && prefix != "fn(") continue;
        size_t depth = 0;
        size_t close = std::string::npos;
        for (size_t i = prefixLen - 1; i < name.size(); ++i) {
            if (name[i] == '(') ++depth;
            else if (name[i] == ')' && --depth == 0) { close = i; break; }
        }
        if (close == std::string::npos || close + 2 >= name.size() || name[close + 1] != ':')
            return name;
        const std::string inner = name.substr(prefixLen, close - prefixLen);
        std::string rebuilt = prefix;
        size_t start = 0;
        size_t innerDepth = 0;
        bool first = true;
        for (size_t i = 0; i <= inner.size(); ++i) {
            if (i == inner.size() || (inner[i] == ',' && innerDepth == 0)) {
                if (!first) rebuilt += ",";
                first = false;
                rebuilt += cnRewriteImportedType(inner.substr(start, i - start), owner, aliases,
                                                 line, column);
                start = i + 1;
            } else if (inner[i] == '(') {
                ++innerDepth;
            } else if (inner[i] == ')') {
                --innerDepth;
            }
        }
        rebuilt += "):";
        rebuilt += cnRewriteImportedType(name.substr(close + 2), owner, aliases, line, column);
        return rebuilt;
    }
    // Generic form `指针<T>` / `ptr<T>`: rewrite the element type (the
    // outer name passes through unchanged for builtins). Without this, a
    // package declaration taking `指针<包结构>` keeps the unprefixed inner
    // name and lowering fails with A-060 — the same latent gap for methods
    // and layouts alike (see PROGRESS.md §3.1 补项 3b).
    if (!name.empty() && name.back() == '>') {
        const size_t open = name.find('<');
        if (open != std::string::npos && open + 1 < name.size()) {
            const std::string outer = cnRewriteImportedType(name.substr(0, open), owner,
                                                             aliases, line, column);
            const std::string inner = cnRewriteImportedType(
                name.substr(open + 1, name.size() - open - 2), owner, aliases, line, column);
            return outer + "<" + inner + ">";
        }
    }
    const size_t dot = name.find('.');
    if (dot != std::string::npos) {
        const auto alias = aliases.find(name.substr(0, dot));
        if (alias != aliases.end()) {
            const std::string member = name.substr(dot + 1);
            cnRequireImportedTypePublic(*alias->second, member, line, column);
            const auto importedClass = alias->second->classes.find(member);
            if (importedClass != alias->second->classes.end()) return importedClass->second;
            const auto importedStruct = alias->second->structures.find(member);
            if (importedStruct != alias->second->structures.end()) return importedStruct->second;
            const auto importedInterface = alias->second->interfaces.find(member);
            if (importedInterface != alias->second->interfaces.end()) return importedInterface->second;
            const auto importedEnum = alias->second->enums.find(member);
            if (importedEnum != alias->second->enums.end()) return importedEnum->second;
            const auto importedAlias = alias->second->aliases.find(member);
            if (importedAlias != alias->second->aliases.end()) return importedAlias->second;
            throw Error(loc(line, column, "package '" + alias->second->name +
                            "' does not export type '" + member + "'"));
        }
    }
    if (!owner) return name;
    const auto className = owner->classes.find(name);
    if (className != owner->classes.end()) return className->second;
    const auto structureName = owner->structures.find(name);
    if (structureName != owner->structures.end()) return structureName->second;
    const auto interfaceName = owner->interfaces.find(name);
    if (interfaceName != owner->interfaces.end()) return interfaceName->second;
    const auto enumName = owner->enums.find(name);
    if (enumName != owner->enums.end()) return enumName->second;
    const auto aliasName = owner->aliases.find(name);
    if (aliasName != owner->aliases.end()) return aliasName->second;
    return name;
}

static void cnRewriteImportedStatement(aster_cn::Statement& statement,
                                       const CnImportedModule* owner,
                                       const CnAliasModules& aliases);

static void cnRewriteImportedExpression(aster_cn::Expression& expression,
                                        const CnImportedModule* owner,
                                        const CnAliasModules& aliases,
                                        bool rewriteFunctionValues = false) {
    using aster_cn::Expression;
    if (expression.kind == "NodeRow") {
        // Node-row items: a modifier call (callee in the modifier table or
        // Grow) rewrites only its arguments, never the callee name; an
        // assignment-form item whose left side is a modifier name rewrites
        // only the right side; every other item rewrites as a whole.
        for (auto& item : expression.children) {
            if (item.kind == "Call" && !item.children.empty() &&
                item.children[0].kind == "Identifier") {
                const std::string& callee = item.children[0].value;
                if (cnD2aModifierTable().count(callee) || cnD2aIsGrow(callee)) {
                    for (size_t i = 1; i < item.children.size(); ++i)
                        cnRewriteImportedExpression(item.children[i], owner, aliases,
                                                    rewriteFunctionValues);
                    continue;
                }
            }
            if (item.kind == "Assignment" && item.children.size() == 2 &&
                item.children[0].kind == "Identifier") {
                const std::string& target = item.children[0].value;
                if (cnD2aModifierTable().count(target) || cnD2aIsGrow(target)) {
                    cnRewriteImportedExpression(item.children[1], owner, aliases,
                                                rewriteFunctionValues);
                    continue;
                }
            }
            cnRewriteImportedExpression(item, owner, aliases, rewriteFunctionValues);
        }
        return;
    }
    if (expression.kind == "Call" && !expression.children.empty()) {
        Expression& callee = expression.children.front();
        if (callee.kind == "Member" && callee.children.size() == 2 &&
            callee.children[0].kind == "Identifier" &&
            callee.children[1].kind == "Identifier") {
            const auto alias = aliases.find(callee.children[0].value);
            if (alias != aliases.end()) {
                const std::string member = callee.children[1].value;
                const auto method = alias->second->methods.find(member);
                if (method != alias->second->methods.end()) {
                    if (method->second.visibility != "public")
                        throw Error(loc(expression.line, expression.column,
                            "method '" + member + "' is not public in package '" +
                            alias->second->name + "'"));
                    callee.kind = "Identifier";
                    callee.value = method->second.symbol;
                    callee.children.clear();
                } else {
                    const auto importedLayout = alias->second->layouts.find(member);
                    if (importedLayout != alias->second->layouts.end()) {
                        if (importedLayout->second.visibility != "public")
                            throw Error(loc(expression.line, expression.column,
                                "layout '" + member + "' is not public in package '" +
                                alias->second->name + "'"));
                        callee.kind = "Identifier";
                        callee.value = importedLayout->second.symbol;
                        callee.children.clear();
                    } else {
                        const auto importedClass = alias->second->classes.find(member);
                        if (importedClass != alias->second->classes.end()) {
                            cnRequireImportedTypePublic(*alias->second, member,
                                                        expression.line, expression.column);
                            callee.kind = "Identifier";
                            callee.value = importedClass->second;
                            callee.children.clear();
                        } else {
                            const auto importedGlobal = alias->second->globals.find(member);
                            if (importedGlobal != alias->second->globals.end()) {
                                if (importedGlobal->second.visibility != "public")
                                    throw Error(loc(expression.line, expression.column,
                                        "global '" + member + "' is not public in package '" +
                                        alias->second->name + "'"));
                                callee.kind = "Identifier";
                                callee.value = importedGlobal->second.symbol;
                                callee.children.clear();
                            } else {
                                throw Error(loc(expression.line, expression.column,
                                    "package '" + alias->second->name +
                                    "' has no method, layout, global, or class named '" + member + "'"));
                            }
                        }
                    }
                }
            }
        }
        if (callee.kind == "Identifier" && owner) {
            const auto method = owner->methods.find(callee.value);
            if (method != owner->methods.end()) callee.value = method->second.symbol;
            else {
                const auto layout = owner->layouts.find(callee.value);
                if (layout != owner->layouts.end()) callee.value = layout->second.symbol;
                else {
                const auto className = owner->classes.find(callee.value);
                if (className != owner->classes.end()) callee.value = className->second;
                else {
                    const auto global = owner->globals.find(callee.value);
                    if (global != owner->globals.end()) callee.value = global->second.symbol;
                }
                }
            }
        } else if (callee.kind == "TypeName") {
            callee.value = cnRewriteImportedType(callee.value, owner, aliases,
                                                  callee.line, callee.column);
        } else if (callee.kind != "Identifier") {
            cnRewriteImportedExpression(callee, owner, aliases, rewriteFunctionValues);
        }
        for (size_t i = 1; i < expression.children.size(); ++i)
            cnRewriteImportedExpression(expression.children[i], owner, aliases,
                                        rewriteFunctionValues);
        return;
    }
    if (expression.kind == "Member" && expression.children.size() == 2 &&
        expression.children[0].kind == "Member" &&
        expression.children[0].children.size() == 2 &&
        expression.children[0].children[0].kind == "Identifier" &&
        expression.children[0].children[1].kind == "Identifier" &&
        expression.children[1].kind == "Identifier") {
        const auto alias = aliases.find(expression.children[0].children[0].value);
        if (alias != aliases.end()) {
            const std::string& enumName = expression.children[0].children[1].value;
            const auto enumeration = alias->second->enumMembers.find(enumName);
            if (enumeration != alias->second->enumMembers.end()) {
                cnRequireImportedTypePublic(*alias->second, enumName,
                                            expression.line, expression.column);
                const auto member = enumeration->second.find(expression.children[1].value);
                if (member == enumeration->second.end())
                    throw Error(loc(expression.line, expression.column,
                        "package '" + alias->second->name + "' enum '" + enumName +
                        "' has no member named '" + expression.children[1].value + "'"));
                expression.kind = "Identifier";
                expression.value = member->second;
                expression.children.clear();
                return;
            }
        }
    }
    if (expression.kind == "TypeName") {
        expression.value = cnRewriteImportedType(expression.value, owner, aliases,
                                                  expression.line, expression.column);
        return;
    }
    if (expression.kind == "StructLiteral")
        expression.value = cnRewriteImportedType(expression.value, owner, aliases,
                                                  expression.line, expression.column);
    if (expression.kind == "Member" && expression.children.size() == 2 &&
        expression.children[0].kind == "Identifier" &&
        expression.children[1].kind == "Identifier") {
        if (owner) {
            const auto className = owner->classes.find(expression.children[0].value);
            const auto staticMembers = owner->classStaticMembers.find(
                expression.children[0].value);
            if (className != owner->classes.end() &&
                staticMembers != owner->classStaticMembers.end() &&
                staticMembers->second.count(expression.children[1].value))
                expression.children[0].value = className->second;
        }
        const auto alias = aliases.find(expression.children[0].value);
        if (alias != aliases.end()) {
            const std::string member = expression.children[1].value;
            const auto importedMethod = alias->second->methods.find(member);
            if (importedMethod != alias->second->methods.end()) {
                if (importedMethod->second.visibility != "public")
                    throw Error(loc(expression.line, expression.column,
                        "method '" + member + "' is not public in package '" +
                        alias->second->name + "'"));
                expression.kind = "Identifier";
                expression.value = importedMethod->second.symbol;
                expression.children.clear();
                return;
            }
            const auto importedLayout = alias->second->layouts.find(member);
            if (importedLayout != alias->second->layouts.end()) {
                if (importedLayout->second.visibility != "public")
                    throw Error(loc(expression.line, expression.column,
                        "layout '" + member + "' is not public in package '" +
                        alias->second->name + "'"));
                expression.kind = "Identifier";
                expression.value = importedLayout->second.symbol;
                expression.children.clear();
                return;
            }
            const auto importedClass = alias->second->classes.find(member);
            if (importedClass != alias->second->classes.end()) {
                cnRequireImportedTypePublic(*alias->second, member,
                                            expression.line, expression.column);
                expression.kind = "Identifier";
                expression.value = importedClass->second;
                expression.children.clear();
                return;
            }
            const auto importedStruct = alias->second->structures.find(member);
            if (importedStruct != alias->second->structures.end()) {
                cnRequireImportedTypePublic(*alias->second, member,
                                            expression.line, expression.column);
                expression.kind = "Identifier";
                expression.value = importedStruct->second;
                expression.children.clear();
                return;
            }
            const auto importedGlobal = alias->second->globals.find(member);
            if (importedGlobal != alias->second->globals.end()) {
                if (importedGlobal->second.visibility != "public")
                    throw Error(loc(expression.line, expression.column,
                        "global '" + member + "' is not public in package '" +
                        alias->second->name + "'"));
                expression.kind = "Identifier";
                expression.value = importedGlobal->second.symbol;
                expression.children.clear();
                return;
            }
            const auto importedInterface = alias->second->interfaces.find(member);
            if (importedInterface != alias->second->interfaces.end()) {
                cnRequireImportedTypePublic(*alias->second, member,
                                            expression.line, expression.column);
                expression.kind = "Identifier";
                expression.value = importedInterface->second;
                expression.children.clear();
                return;
            }
        }
    }
    if (expression.kind == "Identifier" && owner) {
        if (rewriteFunctionValues) {
            const auto method = owner->methods.find(expression.value);
            if (method != owner->methods.end()) {
                expression.value = method->second.symbol;
                return;
            }
            const auto layout = owner->layouts.find(expression.value);
            if (layout != owner->layouts.end()) {
                expression.value = layout->second.symbol;
                return;
            }
        }
        const auto global = owner->globals.find(expression.value);
        if (global != owner->globals.end()) {
            expression.value = global->second.symbol;
            return;
        }
        for (const auto& enumeration : owner->enumMembers) {
            const auto member = enumeration.second.find(expression.value);
            if (member != enumeration.second.end()) {
                expression.value = member->second;
                return;
            }
        }
    }
    if (expression.kind == "ClosureExpression" && expression.closure) {
        // A closure body is a statement list on the closure, not a child:
        // rewrite its signature types and walk the body like a method
        // body, so package symbols used inside a closure get their
        // prefixed names. Captures are local names and are never renamed.
        expression.closure->returnType = cnRewriteImportedType(
            expression.closure->returnType, owner, aliases, expression.line, expression.column);
        for (auto& parameter : expression.closure->parameters)
            parameter.typeName = cnRewriteImportedType(parameter.typeName, owner, aliases,
                                                       expression.line, expression.column);
        for (auto& statement : expression.closure->body)
            cnRewriteImportedStatement(statement, owner, aliases);
        return;
    }
    for (auto& child : expression.children)
        cnRewriteImportedExpression(child, owner, aliases, rewriteFunctionValues);
}

static void cnRewriteImportedStatement(aster_cn::Statement& statement,
                                       const CnImportedModule* owner,
                                       const CnAliasModules& aliases) {
    if (!statement.typeName.empty())
        statement.typeName = cnRewriteImportedType(statement.typeName, owner, aliases,
                                                    statement.line, statement.column);
    if (statement.hasExpression)
        cnRewriteImportedExpression(statement.expression, owner, aliases);
    if (statement.hasExpression && statement.expression.kind == "NodeRow")
        for (auto& child : statement.expression.childStatements)
            cnRewriteImportedStatement(child, owner, aliases);
    for (auto& expression : statement.expressions)
        cnRewriteImportedExpression(expression, owner, aliases);
    for (auto& expression : statement.conditions)
        cnRewriteImportedExpression(expression, owner, aliases);
    for (auto& values : statement.caseValues)
        for (auto& expression : values)
            cnRewriteImportedExpression(expression, owner, aliases);
    for (auto& child : statement.body) cnRewriteImportedStatement(child, owner, aliases);
    for (auto& branch : statement.branches)
        for (auto& child : branch) cnRewriteImportedStatement(child, owner, aliases);
    for (auto& child : statement.elseBody) cnRewriteImportedStatement(child, owner, aliases);
}

static void cnRewriteImportedMethod(aster_cn::MethodDeclaration& method,
                                     const CnImportedModule* owner,
                                     const CnAliasModules& aliases,
                                     bool topLevel) {
    if (owner && topLevel) {
        const auto symbol = owner->methods.find(method.name);
        if (symbol != owner->methods.end()) method.name = symbol->second.symbol;
    }
    method.returnType = cnRewriteImportedType(method.returnType, owner, aliases,
                                               method.line, method.column);
    for (auto& parameter : method.parameters)
        parameter.typeName = cnRewriteImportedType(parameter.typeName, owner, aliases,
                                                    method.line, method.column);
    for (auto& statement : method.body)
        cnRewriteImportedStatement(statement, owner, aliases);
}

static void cnRewriteImportedProgram(aster_cn::Program& program,
                                      const CnImportedModule* owner,
                                      const std::map<std::string, CnImportedModule>& modules,
                                      const std::map<std::string, std::string>& canonicalByName) {
    CnAliasModules aliases;
    for (const auto& import : program.imports) {
        const auto canonical = canonicalByName.find(import.moduleName);
        if (canonical == canonicalByName.end())
            throw Error(loc(import.line, import.column,
                            "cannot find package source declared as '" + import.moduleName + "'"));
        const auto module = modules.find(canonical->second);
        if (module == modules.end())
            throw Error(loc(import.line, import.column,
                            "internal error: unresolved package '" + import.moduleName + "'"));
        if (!aliases.emplace(import.alias, &module->second).second)
            throw Error(loc(import.line, import.column,
                            "duplicate package alias: " + import.alias));
    }
    for (auto& method : program.methods)
        cnRewriteImportedMethod(method, owner, aliases, true);
    for (auto& layout : program.layouts) {
        if (owner) {
            const auto symbol = owner->layouts.find(layout.name);
            if (symbol != owner->layouts.end()) layout.name = symbol->second.symbol;
        }
        // layout.returnType is the fixed literal View/视图, not a type
        // reference, so it is never rewritten.
        for (auto& parameter : layout.parameters)
            parameter.typeName = cnRewriteImportedType(parameter.typeName, owner, aliases,
                                                        layout.line, layout.column);
        for (auto& statement : layout.body)
            cnRewriteImportedStatement(statement, owner, aliases);
    }
    for (auto& event : program.events) {
        // event.nodeName / event.eventKind are never renamed (node names
        // carry no package prefix; the kind is a fixed word). The
        // affiliation is renamed like a layout name, so it still names
        // the same layout after prefixing.
        if (owner && !event.layoutName.empty()) {
            const auto symbol = owner->layouts.find(event.layoutName);
            if (symbol != owner->layouts.end()) event.layoutName = symbol->second.symbol;
        }
        for (auto& statement : event.body)
            cnRewriteImportedStatement(statement, owner, aliases);
    }
    for (auto& structure : program.structures) {
        if (owner) {
            const auto symbol = owner->structures.find(structure.name);
            if (symbol != owner->structures.end()) structure.name = symbol->second;
        }
        for (auto& field : structure.fields)
            field.typeName = cnRewriteImportedType(field.typeName, owner, aliases,
                                                    field.line, field.column);
    }
    for (auto& declaration : program.classes) {
        if (owner) {
            const auto symbol = owner->classes.find(declaration.name);
            if (symbol != owner->classes.end()) declaration.name = symbol->second;
        }
        if (!declaration.baseName.empty())
            declaration.baseName = cnRewriteImportedType(declaration.baseName, owner, aliases,
                                                          declaration.line, declaration.column);
        for (auto& field : declaration.fields)
            field.typeName = cnRewriteImportedType(field.typeName, owner, aliases,
                                                    field.line, field.column);
        for (auto& field : declaration.fields)
            if (field.hasInitializer)
                cnRewriteImportedExpression(field.initializer, owner, aliases, true);
        for (auto& method : declaration.methods)
            cnRewriteImportedMethod(method, owner, aliases, false);
    }
    for (auto& declaration : program.interfaceClasses) {
        if (owner) {
            const auto symbol = owner->interfaces.find(declaration.name);
            if (symbol != owner->interfaces.end()) declaration.name = symbol->second;
        }
        if (!declaration.baseName.empty())
            declaration.baseName = cnRewriteImportedType(declaration.baseName, owner, aliases,
                                                          declaration.line, declaration.column);
        for (auto& method : declaration.methods) {
            method.returnType = cnRewriteImportedType(method.returnType, owner, aliases,
                                                       method.line, method.column);
            for (auto& parameter : method.parameters)
                parameter.typeName = cnRewriteImportedType(parameter.typeName, owner, aliases,
                                                            method.line, method.column);
        }
    }
    for (auto& enumeration : program.enums) {
        const std::string originalName = enumeration.name;
        if (owner) {
            const auto enumSymbol = owner->enums.find(originalName);
            if (enumSymbol != owner->enums.end()) enumeration.name = enumSymbol->second;
            const auto members = owner->enumMembers.find(originalName);
            if (members != owner->enumMembers.end()) {
                for (auto& member : enumeration.members) {
                    const auto memberSymbol = members->second.find(member.name);
                    if (memberSymbol != members->second.end()) member.name = memberSymbol->second;
                }
            }
        }
        for (auto& member : enumeration.members)
            if (member.hasExpression)
                cnRewriteImportedExpression(member.expression, owner, aliases);
    }
    for (auto& global : program.globals) {
        cnRewriteImportedStatement(global, owner, aliases);
        if (owner) {
            const auto symbol = owner->globals.find(global.name);
            if (symbol != owner->globals.end()) global.name = symbol->second.symbol;
        }
    }
    for (auto& alias : program.aliases) {
        if (owner) {
            const auto symbol = owner->aliases.find(alias.name);
            if (symbol != owner->aliases.end()) alias.name = symbol->second;
        }
        alias.typeName = cnRewriteImportedType(alias.typeName, owner, aliases, alias.line, alias.column);
    }
    program.imports.clear();
}

// Per-source bilingual builds: the package source files the last
// cnResolvePackageImports call loaded, and the module -> files map, so a
// TU can record exactly which package files it depends on and `aster deps`
// can list them. Cleared on every call (including the no-imports early
// return) so a previous test link's packages never leak into the next.
// g_cnPackageCanonicalByName maps every package name/alias the index saw
// to its canonical module name, so an `@import` spelled with an alias
// still resolves to the same files as the canonical spelling.
// P1-3: file-import graph, canonical imported path -> canonical importer
// path (first importer wins). Read by cnFileImportOwners to attribute an
// imported file's declarations to the listed TU that (transitively)
// imports it, mirroring packageFileOwners. Cleared per resolution, like
// g_cnPackageFilesLoaded.

// P1-3: canonical spelling of a source path (absolute, lexically normal),
// so an imported file reached as `src/math.ast` and as `./src/math.ast`
// compares equal when attributing declarations and cache deps.
} // namespace  // P2: closed — cnCanonicalPath lifted out (driver-called)
std::string cnCanonicalPath(const std::string& path) {
    try {
        return fs::absolute(fs::path(path)).lexically_normal().string();
    } catch (const std::exception&) {
        return path;
    }
}
namespace {  // P2: reopened after cnCanonicalPath

// P1-3: file-level imports (`导入 "x.ast"` / `include "x.ast";`, EBNF
// `include`, design §2.10) share a source file's declarations textually,
// like the legacy `include` — unlike `@导入`, which imports a logical
// module. They are resolved here, in cnResolvePackageImports (the single
// funnel for build-cn-obj, project build/test and `aster deps`), so
// cn-parse still shows the import node while every lowering path sees
// merged declarations. A file already merged (diamond imports) is merged
// once; an import cycle is an error.
static void cnMergeFileImportInto(aster_cn::Program& target,
                                  const aster_cn::Program& loaded) {
    target.structures.insert(target.structures.end(), loaded.structures.begin(),
                             loaded.structures.end());
    target.enums.insert(target.enums.end(), loaded.enums.begin(), loaded.enums.end());
    target.classes.insert(target.classes.end(), loaded.classes.begin(), loaded.classes.end());
    target.interfaceClasses.insert(target.interfaceClasses.end(),
                                   loaded.interfaceClasses.begin(),
                                   loaded.interfaceClasses.end());
    target.globals.insert(target.globals.end(), loaded.globals.begin(), loaded.globals.end());
    target.methods.insert(target.methods.end(), loaded.methods.begin(), loaded.methods.end());
    target.aliases.insert(target.aliases.end(), loaded.aliases.begin(), loaded.aliases.end());
    target.layouts.insert(target.layouts.end(), loaded.layouts.begin(), loaded.layouts.end());
    target.events.insert(target.events.end(), loaded.events.begin(), loaded.events.end());
    target.imports.insert(target.imports.end(), loaded.imports.begin(), loaded.imports.end());
}

static aster_cn::Program cnLoadFileImport(
    const std::string& path,
    const std::string& importer,
    const aster_cn::ProjectLanguageConfig& projectLanguage,
    const std::set<std::string>& knownSources,
    std::set<std::string>& merged, std::set<std::string>& loading,
    aster_cn::Language importerLanguage,
    // Language gate (§2.1 (a)): when non-null, the language of every file
    // this load parses is recorded here (canonical path -> language), so
    // the driver's table also covers files that are not listed sources.
    std::map<std::string, aster_cn::Language>* mergedSourceLanguages = nullptr) {
    std::string canonical;
    try {
        canonical = fs::absolute(fs::path(path)).lexically_normal().string();
    } catch (const std::exception&) {
        canonical = path;
    }
    if (loading.count(canonical))
        throw std::runtime_error("cyclic file import involving '" + path + "'");
    if (merged.count(canonical)) return aster_cn::Program{};
    // An imported file that is itself a listed project source is supplied
    // by its own TU; merging it again would duplicate every declaration.
    if (knownSources.count(canonical)) return aster_cn::Program{};
    if (!importer.empty()) g_cnFileImporters.emplace(canonical, importer);
    if (!fileExists(path))
        throw std::runtime_error("cannot find imported file '" + path + "'");
    loading.insert(canonical);
    const std::string source = readFile(path);
    // B-P1: an imported file inherits its importer's language when it has
    // neither its own directive nor a per-file [language] entry (the
    // selectLanguage priority: directive > per-file entry > importer >
    // project default > zh). A nested import inherits the language this
    // file was just parsed with, so inheritance is transitive.
    const aster_cn::Language language = aster_cn::selectLanguage(
        source, false, aster_cn::Language::Zh, projectLanguage, path,
        true, importerLanguage);
    // B-P4: a parse error in an imported file belongs to that file, not
    // to the importer the driver's g_srcFile still names (the A-15 rule:
    // the innermost file owns the diagnostic).
    aster_cn::Program parsed;
    try {
        parsed = aster_cn::parseProgram(source, language, path);
    } catch (...) {
        cnNoteDiagnosticFile(path);
        throw;
    }
    // Language gate: record this file's resolved language for the driver
    // table (nested imports record themselves through the recursion below).
    if (mergedSourceLanguages) (*mergedSourceLanguages)[canonical] = parsed.language;
    const std::string base = dirNameOf(path);
    const std::vector<aster_cn::FileImportDeclaration> nested = parsed.fileImports;
    parsed.fileImports.clear();
    for (const auto& import : nested) {
        const std::string nestedPath = base.empty() ? import.path : base + "/" + import.path;
        cnMergeFileImportInto(
            parsed, cnLoadFileImport(nestedPath, canonical, projectLanguage,
                                     knownSources, merged, loading, parsed.language,
                                     mergedSourceLanguages));
    }
    loading.erase(canonical);
    merged.insert(canonical);
    return parsed;
}

static aster_cn::Program cnResolveFileImports(
    aster_cn::Program root,
    const aster_cn::ProjectLanguageConfig& projectLanguage,
    const std::set<std::string>& knownSources,
    const std::map<std::string, aster_cn::Language>& sourceLanguages,
    std::set<std::string>& merged,
    std::set<std::string>& loading,
    // Language gate (§2.1 (a)): passed through to cnLoadFileImport, which
    // records every file it parses (see there).
    std::map<std::string, aster_cn::Language>* mergedSourceLanguages = nullptr) {
    // P1-3 (package file imports): `merged`/`loading` are the caller's
    // sets, shared across the whole cnResolvePackageImports call, so a
    // file already merged (into the root or another package file) is
    // merged once and a cycle is reported across the root/package
    // boundary too. The target's own path is added to `loading` per
    // call, so a file importing itself still trips the cycle check.
    if (root.fileImports.empty()) return root;
    if (!root.sourceFile.empty()) {
        try {
            loading.insert(
                fs::absolute(fs::path(root.sourceFile)).lexically_normal().string());
        } catch (const std::exception&) {
        }
    }
    const std::vector<aster_cn::FileImportDeclaration> imports = root.fileImports;
    root.fileImports.clear();
    for (const auto& import : imports) {
        const std::string base = dirNameOf(import.sourceFile);
        const std::string path = base.empty() ? import.path : base + "/" + import.path;
        // B-P1: each import inherits the language of the TU that wrote it
        // (sourceLanguages, built by the driver from its parsed sources),
        // not the merged root's language — in a mixed-language project the
        // merged root only carries the first TU's language. An importer the
        // driver did not list falls back to the root language.
        aster_cn::Language importerLanguage = root.language;
        const auto known = sourceLanguages.find(cnCanonicalPath(import.sourceFile));
        if (known != sourceLanguages.end()) importerLanguage = known->second;
        cnMergeFileImportInto(root, cnLoadFileImport(path, cnCanonicalPath(import.sourceFile),
                                                     projectLanguage, knownSources,
                                                     merged, loading, importerLanguage,
                                                     mergedSourceLanguages));
    }
    return root;
}

} // namespace  // P2: closed — cnResolvePackageImports lifted out (driver-called)
aster_cn::Program cnResolvePackageImports(
    aster_cn::Program root,
    const aster_cn::ProjectLanguageConfig& projectLanguage,
    const std::vector<std::string>& searchRoots,
    const std::set<std::string>& knownSources,
    const std::map<std::string, aster_cn::Language>& sourceLanguages,
    // Language gate (§2.1 (a)): when non-null, this map is completed with
    // the language of every file the resolve merges (the root, each file
    // import via cnResolveFileImports, each package file below) — it is
    // the table the driver hands to lowering. Passing the driver's own
    // table here both reads it (importer inheritance) and fills it.
    std::map<std::string, aster_cn::Language>* mergedSourceLanguages) {
    g_cnPackageFilesLoaded.clear();
    g_cnPackageFilesByModule.clear();
    g_cnPackageCanonicalByName.clear();
    g_cnFileImporters.clear();
    // Language gate: the root file itself is recorded too, so a driver
    // that only lists it indirectly still gates its accesses.
    if (mergedSourceLanguages && !root.sourceFile.empty())
        (*mergedSourceLanguages)[cnCanonicalPath(root.sourceFile)] = root.language;
    // P1-3: file-level imports resolve first (even with no module imports);
    // the merged program below is what package resolution and lowering see.
    // knownSources are the listed project sources (canonical paths): an
    // imported file that is itself listed is supplied by its own TU.
    // P1-3 (package file imports): one merged/loading set for the whole
    // call — the root's file imports and every package file's file imports
    // share it, so a file is merged once even when both the root and a
    // package file import it (and a cycle is reported across that boundary).
    std::set<std::string> fileImportMerged;
    std::set<std::string> fileImportLoading;
    root = cnResolveFileImports(std::move(root), projectLanguage, knownSources, sourceLanguages,
                                fileImportMerged, fileImportLoading, mergedSourceLanguages);
    if (root.imports.empty()) return root;
    CnPackageIndex packageIndex;
    const fs::path rootDirectory = fs::path(dirNameOf(root.sourceFile)).empty()
        ? fs::current_path() : fs::path(dirNameOf(root.sourceFile));
    auto indexFirstFound = [&](const fs::path& directory) {
        const CnPackageIndex found = cnIndexPackages(directory, fs::path(root.sourceFile),
                                                      projectLanguage);
        if (!found.conflicts.empty())
            throw Error("package alias resolves to multiple canonical names in '" +
                        directory.string() + "': " + found.conflicts.front());
        for (const auto& entry : found.filesByCanonical) {
            const std::string& canonical = entry.first;
            if (packageIndex.filesByCanonical.count(canonical)) continue;
            for (const auto& name : found.namesByCanonical.at(canonical)) {
                const auto existing = packageIndex.canonicalByName.find(name);
                if (existing != packageIndex.canonicalByName.end() && existing->second != canonical)
                    throw Error("package alias resolves to multiple canonical names across search roots: " +
                                name + " -> " + existing->second + " / " + canonical);
            }
            packageIndex.filesByCanonical.emplace(canonical, entry.second);
            packageIndex.namesByCanonical.emplace(canonical,
                found.namesByCanonical.at(canonical));
            for (const auto& name : found.namesByCanonical.at(canonical))
                packageIndex.canonicalByName.emplace(name, canonical);
        }
    };
    indexFirstFound(rootDirectory);
    for (const std::string& searchRoot : searchRoots) {
        indexFirstFound(fs::path(searchRoot).empty() ? fs::current_path() : fs::path(searchRoot));
    }
    for (const auto& entry : packageIndex.canonicalByName)
        g_cnPackageCanonicalByName.emplace(entry.first, entry.second);
    std::map<std::string, CnImportedModule> modules;
    std::set<std::string> loading;
    std::vector<std::string> loadOrder;
    std::function<void(const std::string&)> loadPackage;
    loadPackage = [&](const std::string& requestedName) {
        const auto canonicalEntry = packageIndex.canonicalByName.find(requestedName);
        if (canonicalEntry == packageIndex.canonicalByName.end())
            throw std::runtime_error("cannot find package source declared as '" + requestedName + "'");
        const std::string& name = canonicalEntry->second;
        if (loading.count(name))
            throw std::runtime_error("cyclic package import involving '" + name + "'");
        if (modules.count(name)) return;
        loading.insert(name);
        CnImportedModule module;
        module.name = name;
        module.prefix = cnModulePrefix(name);
        const auto packageFiles = packageIndex.filesByCanonical.find(name);
        if (packageFiles == packageIndex.filesByCanonical.end())
            throw std::runtime_error("cannot find package source declared as '" + name + "'");
        const std::vector<std::string>& packageNames = packageIndex.namesByCanonical.at(name);
        for (const std::string& sourcePath : packageFiles->second) {
            g_cnPackageFilesLoaded.insert(sourcePath);
            const std::string source = readFile(sourcePath);
            // B-P1: a package file is its own translation unit inside the
            // module — it does NOT inherit the importer's language (one
            // module's files may be zh and en at once, each with its own
            // directive or per-file entry). Only the per-file entry is
            // consulted here, on top of the directive and project default.
            const aster_cn::Language language = aster_cn::selectLanguage(
                source, false, aster_cn::Language::Zh, projectLanguage, sourcePath);
            // B-P4: as in cnLoadFileImport — a parse error in a package
            // file belongs to that file, not to the importing program.
            aster_cn::Program parsed;
            try {
                parsed = aster_cn::parseProgram(source, language, sourcePath);
            } catch (...) {
                cnNoteDiagnosticFile(sourcePath);
                throw;
            }
            // Language gate: a package file is its own translation unit
            // with its own resolved language — record it for the driver
            // table (its file imports record themselves below).
            if (mergedSourceLanguages)
                (*mergedSourceLanguages)[cnCanonicalPath(sourcePath)] = parsed.language;
            // P1-3 (package file imports): a package file's file imports
            // resolve into it the same way the root's do, before its
            // declarations are collected — so the imported declarations
            // join the module with the same prefix, visibility, rewrite
            // and event affiliation as the file's own. knownSources gains
            // this module's files: a file import of a same-module package
            // file is a no-op (its declarations already come from the
            // module load), so importing a package file stays
            // duplicate-free. The importer language is the package file's
            // own (parsed.language); nested imports inherit transitively.
            if (!parsed.fileImports.empty()) {
                std::set<std::string> moduleKnownSources = knownSources;
                for (const std::string& moduleFile : packageFiles->second)
                    moduleKnownSources.insert(cnCanonicalPath(moduleFile));
                parsed = cnResolveFileImports(std::move(parsed), projectLanguage,
                                              moduleKnownSources, sourceLanguages,
                                              fileImportMerged, fileImportLoading,
                                              mergedSourceLanguages);
            }
            if (parsed.packageName != name)
                throw std::runtime_error(sourcePath + ": package declaration does not match '" + name + "'");
            std::vector<std::string> sourcePackageNames{parsed.packageName};
            sourcePackageNames.insert(sourcePackageNames.end(), parsed.packageAliases.begin(),
                                      parsed.packageAliases.end());
            if (sourcePackageNames != packageNames)
                throw std::runtime_error(sourcePath + ": package aliases do not match the other source files for '" + name + "'");
            for (const auto& method : parsed.methods) {
                CnImportedMethod symbol;
                symbol.symbol = module.prefix + method.name;
                symbol.visibility = method.visibility;
                if (!module.methods.emplace(method.name, std::move(symbol)).second)
                    throw std::runtime_error(sourcePath + ": duplicate package method: " + method.name);
            }
            for (const auto& declaration : parsed.layouts) {
                CnImportedLayout symbol;
                symbol.symbol = module.prefix + declaration.name;
                symbol.visibility = declaration.visibility;
                if (!module.layouts.emplace(declaration.name, std::move(symbol)).second)
                    throw std::runtime_error(sourcePath + ": duplicate package layout: " + declaration.name);
            }
            for (const auto& declaration : parsed.classes) {
                if (!module.classes.emplace(declaration.name,
                        module.prefix + declaration.name).second)
                    throw std::runtime_error(sourcePath + ": duplicate package class: " + declaration.name);
                module.typeVisibility.emplace(declaration.name, declaration.visibility);
                if (!declaration.baseName.empty())
                    module.classBases.emplace(declaration.name, declaration.baseName);
                auto& staticMembers = module.classStaticMembers[declaration.name];
                for (const auto& field : declaration.fields)
                    if (field.isStatic) staticMembers.insert(field.name);
                for (const auto& method : declaration.methods)
                    if (method.isStatic) staticMembers.insert(method.name);
            }
            for (const auto& declaration : parsed.structures) {
                if (!module.structures.emplace(declaration.name,
                        module.prefix + declaration.name).second)
                    throw std::runtime_error(sourcePath + ": duplicate package structure: " + declaration.name);
                module.typeVisibility.emplace(declaration.name, declaration.visibility);
            }
            for (const auto& declaration : parsed.globals) {
                CnImportedGlobal symbol;
                symbol.symbol = declaration.isExternal
                    ? declaration.externalName : module.prefix + declaration.name;
                symbol.visibility = declaration.visibility;
                symbol.sourceFile = declaration.sourceFile;
                if (!module.globals.emplace(declaration.name, std::move(symbol)).second)
                    throw std::runtime_error(sourcePath + ": duplicate package global: " + declaration.name);
            }
            for (const auto& declaration : parsed.interfaceClasses) {
                if (!module.interfaces.emplace(declaration.name,
                        module.prefix + declaration.name).second)
                    throw std::runtime_error(sourcePath + ": duplicate package interface class: " + declaration.name);
                module.typeVisibility.emplace(declaration.name, declaration.visibility);
                if (!declaration.baseName.empty())
                    module.interfaceBases.emplace(declaration.name, declaration.baseName);
            }
            for (const auto& declaration : parsed.enums) {
                if (!module.enums.emplace(declaration.name,
                        module.prefix + declaration.name).second)
                    throw std::runtime_error(sourcePath + ": duplicate package enum: " + declaration.name);
                module.typeVisibility.emplace(declaration.name, declaration.visibility);
                auto& members = module.enumMembers[declaration.name];
                for (const auto& member : declaration.members)
                    if (!members.emplace(member.name, module.prefix + member.name).second)
                        throw std::runtime_error(sourcePath + ": duplicate package enumerator: " + member.name);
            }
            for (const auto& declaration : parsed.aliases) {
                if (!module.aliases.emplace(declaration.name,
                        module.prefix + declaration.name).second)
                    throw std::runtime_error(sourcePath + ": duplicate package type alias: " +
                                             declaration.name);
            }
            module.sources.push_back(std::move(parsed));
        }
        g_cnPackageFilesByModule[name] = packageFiles->second;
        for (const auto& source : module.sources) {
            for (const auto& declaration : source.classes) {
                std::string baseName = declaration.baseName;
                std::set<std::string> visited{declaration.name};
                auto& staticMembers = module.classStaticMembers[declaration.name];
                while (module.classes.count(baseName) && visited.insert(baseName).second) {
                    const auto inherited = module.classStaticMembers.find(baseName);
                    if (inherited != module.classStaticMembers.end())
                        staticMembers.insert(inherited->second.begin(), inherited->second.end());
                    const auto base = module.classBases.find(baseName);
                    if (base == module.classBases.end()) break;
                    baseName = base->second;
                }
            }
        }
        modules.emplace(name, std::move(module));
        const CnImportedModule& loaded = modules.at(name);
        for (const auto& source : loaded.sources)
            for (const auto& import : source.imports)
                loadPackage(import.moduleName);
        loading.erase(name);
        loadOrder.push_back(name);
    };

    for (const auto& import : root.imports) loadPackage(import.moduleName);

    aster_cn::Program merged;
    merged.sourceFile = root.sourceFile;
    merged.language = root.language;
    for (const std::string& name : loadOrder) {
        CnImportedModule& module = modules.at(name);
        for (aster_cn::Program& source : module.sources) {
            cnRewriteImportedProgram(source, &module, modules, packageIndex.canonicalByName);
            merged.structures.insert(merged.structures.end(), source.structures.begin(), source.structures.end());
            merged.classes.insert(merged.classes.end(), source.classes.begin(), source.classes.end());
            merged.interfaceClasses.insert(merged.interfaceClasses.end(),
                source.interfaceClasses.begin(), source.interfaceClasses.end());
            merged.enums.insert(merged.enums.end(), source.enums.begin(), source.enums.end());
            merged.methods.insert(merged.methods.end(), source.methods.begin(), source.methods.end());
            merged.globals.insert(merged.globals.end(), source.globals.begin(), source.globals.end());
            merged.aliases.insert(merged.aliases.end(), source.aliases.begin(), source.aliases.end());
            merged.layouts.insert(merged.layouts.end(), source.layouts.begin(), source.layouts.end());
            merged.events.insert(merged.events.end(), source.events.begin(), source.events.end());
        }
    }
    cnRewriteImportedProgram(root, nullptr, modules, packageIndex.canonicalByName);
    merged.structures.insert(merged.structures.end(), root.structures.begin(), root.structures.end());
    merged.classes.insert(merged.classes.end(), root.classes.begin(), root.classes.end());
    merged.interfaceClasses.insert(merged.interfaceClasses.end(),
        root.interfaceClasses.begin(), root.interfaceClasses.end());
    merged.enums.insert(merged.enums.end(), root.enums.begin(), root.enums.end());
    merged.methods.insert(merged.methods.end(), root.methods.begin(), root.methods.end());
    merged.globals.insert(merged.globals.end(), root.globals.begin(), root.globals.end());
    merged.aliases.insert(merged.aliases.end(), root.aliases.begin(), root.aliases.end());
    merged.layouts.insert(merged.layouts.end(), root.layouts.begin(), root.layouts.end());
    merged.events.insert(merged.events.end(), root.events.begin(), root.events.end());
    return merged;
}
// P2: (anonymous namespace not reopened: cnResolvePackageImports lifted out above)

// Language gate (§2.1 (a)): the table lookup for lowering contexts.
// Defined here, in the outer anonymous namespace (the same one the
// struct and the declaration above live in) and after cnCanonicalPath,
// so the keys compare in canonical form exactly as the driver builds
// them. It cannot live inside the inner namespace above: a member (or
// a function declared outside it) may not be defined there.
static bool cnSourceIsEnglish(const CnLoweringContext* context) {
    if (!context || !context->sourceLanguages || context->sourceFile.empty()) return false;
    const auto found = context->sourceLanguages->find(cnCanonicalPath(context->sourceFile));
    return found != context->sourceLanguages->end() &&
           found->second == aster_cn::Language::En;
}

// Per-source lowering (bilingual build/test, design (b)): when `onlySource`
// is non-empty, only declarations owned by that source file are emitted
// as definitions; every other declaration still registers (so diagnostics
// and merged type resolution are unchanged) and foreign symbols a TU
// references are added as external stubs by the caller
// (cachedCnProjectObject). `packageFileOwners` maps each loaded package
// file to the link set's TU that emits its declarations (the first TU
// importing the file's module; see cnPackageFileOwners), so the package
// definitions are emitted exactly once. `forceConstructedClasses` names the classes constructed
// anywhere in the merged program (computed by the driver from the AST), so
// factories/initializers are emitted by the defining TU even when the
// constructing TU is a different file. `poolSalt` offsets the per-run
// generated-name counters that are already per-input namespaced (enum
// tables, string pool); `helperSalt` (below) offsets the closure /
// interface-upcast helpers, which have no other namespacing.
// `requireMain=false` skips the exactly-one-main check (the driver
// checks it once over the merged program; build-cn-obj also passes false,
// so a file without an entry builds as a library object, like build-obj).
// `poolSalt` offsets the per-run generated-name counters that are already
// per-input namespaced (string pool and enum tables, which the linker
// remaps per input, and embed blobs, which carry their source file's
// hash). `helperSalt`, when non-zero, offsets only the counters whose
// symbols have no other namespacing — closure factories/adapters and
// interface upcasts — so two separately built objects can never define
// the same helper; when zero it falls back to `poolSalt` (the project
// build's behaviour). build-cn-obj passes poolSalt=0 with a per-input
// helperSalt, so two spellings of one file still produce byte-identical
// objects (the bilingual zh/en identity checks) while two different TUs
// still mint different helpers.
// ===========================================================================
// D-2a declarative layout lowering (W-1..W-10; design
// ~/workspace/audit-cn-s1s2/d2a-design.md §5, work order
// ~/workspace/asterui-cn-s1s2/D2A-COMPILER-WORKORDER.md).
//
// Entry: cnD2aSynthesize, called at the top of cnProgramToAster on a
// mutable copy of the parsed program. It turns each `布局` declaration into
// a synthetic top-level method (same name, parameters copied, return type
// i32, body = desugared statements + `return 0;`) and each `事件` block
// into a synthetic method (a named callback, signature (ptr) -> i32) whose
// name is passed as the callback argument of its node's constructor call.
// Everything downstream — signature registration, duplicate checks,
// statement/expression lowering, codegen — then runs unchanged on the
// synthetic methods, so a layout is exactly a function and an event block
// exactly a callback.
//
// Deviations from the work order §2 (design §0 ruling: the `_p` family,
// the `g_aui_evt` event table and `aui_apply_m` exist only on the old
// line; the new line has plain `aui_*` constructors with callback
// parameters and plain `aui_*` modifiers):
//   - Node rows desugar to plain `aui_*` constructor calls, resolved
//     through the program's own `外部("aui_*")` declarations (the call
//     table is keyed by source name, mangled name and external name
//     alike, so emitting the `aui_*` spelling resolves either way).
//   - Event blocks are not subscribed into a table; the generated
//     callback is passed directly as the node's constructor callback
//     argument, with the layout's `用户`/`user` parameter (or 0) as the
//     user argument. Nodes without an event block get 0 for both.
//   - Modifiers desugar to plain `aui_*` calls in design §4 table
//     order (P4-3: the same modifier set in two source orders desugars
//     to byte-identical output), right after the constructor call.
//   - `aui_end()` is emitted for every container kind (列/行/堆叠/滚动/
//     下拉选择): a container pushes the framework depth on creation, so
//     it must be closed even with no child block. The design only says
//     "rows with a child block get aui_end"; the AST cannot tell an empty
//     `{}` from no block, and closing by kind is the only discipline that
//     keeps siblings out of the container. A non-container row with a
//     child block is a compile error (its children would attach to the
//     enclosing container, and an `aui_end` there would pop the parent).
//   - `尺寸` named values: 包内容/Wrap -> -1 (未指定 = 包内容, per
//     aui_size); 填满/Fill has no framework encoding (D2A-SCHEMA §2.8/§3:
//     "无填满哨兵——填满走既有 aui_weight 机制"), so it is a compile error
//     pointing at 权重(1). 生长/Grow likewise errors ("框架未提供
//     aui_grow").
//   - `键()` folds to an i32 constant anywhere in the program (layout
//     bodies, event blocks, ordinary methods); inside a layout body the
//     enclosing layout's node wins, otherwise the program-wide node table
//     must hold exactly one node of that name.
//   - Event-block callbacks take one parameter named `__aster_evt_user`
//     (unwritable in source: user identifiers may not start with
//     `__aster_`); event bodies use globals (`g_app`), never the user
//     pointer, matching the drafts.
// ===========================================================================

// D-2a: FNV-1a, 32-bit, over the UTF-8 bytes of
// "<layout-name>.<node-name>" (design §5.1).
static uint32_t cnD2aFnv1a(const std::string& text) {
    uint32_t hash = 2166136261u;
    for (unsigned char byte : text) {
        hash ^= byte;
        hash *= 16777619u;
    }
    return hash;
}

// D-2a: node kind -> constructor (design §3). `positional` is the number
// of position arguments after the key; `callback` says the constructor
// takes (cb, user) after them; `container` says the constructor pushes
// the framework depth and needs a matching `aui_end()`.

static const std::map<std::string, CnD2aKindInfo>& cnD2aKindTable() {
    static const std::map<std::string, CnD2aKindInfo> table = {
        {"列", {"aui_column", 0, false, true}}, {"Column", {"aui_column", 0, false, true}},
        {"行", {"aui_row", 0, false, true}}, {"Row", {"aui_row", 0, false, true}},
        {"堆叠", {"aui_stack", 0, false, true}}, {"Stack", {"aui_stack", 0, false, true}},
        {"滚动", {"aui_scroll", 0, false, true}}, {"Scroll", {"aui_scroll", 0, false, true}},
        {"标签", {"aui_label", 1, false, false}}, {"Label", {"aui_label", 1, false, false}},
        {"数字", {"aui_text_i32", 1, false, false}}, {"Number", {"aui_text_i32", 1, false, false}},
        {"文本框", {"aui_text_field", 1, false, false}}, {"TextField", {"aui_text_field", 1, false, false}},
        {"按钮", {"aui_button", 1, true, false}}, {"Button", {"aui_button", 1, true, false}},
        {"下拉选择", {"aui_select", 3, true, true}}, {"Select", {"aui_select", 3, true, true}},
        {"选项", {"aui_option", 1, false, false}}, {"Option", {"aui_option", 1, false, false}},
        {"开关", {"aui_switch", 1, true, false}}, {"Switch", {"aui_switch", 1, true, false}},
        {"复选框", {"aui_checkbox", 2, true, false}}, {"Checkbox", {"aui_checkbox", 2, true, false}},
        {"滑杆", {"aui_slider", 2, true, false}}, {"Slider", {"aui_slider", 2, true, false}},
        {"进度条", {"aui_progress", 1, false, false}}, {"Progress", {"aui_progress", 1, false, false}},
    };
    return table;
}

// D-2a: kind spelling (either language) -> canonical (Chinese) kind, for
// the (kind, event) check (§5.6).
static const std::map<std::string, std::string>& cnD2aKindCanonical() {
    static const std::map<std::string, std::string> table = {
        {"列", "列"}, {"Column", "列"},
        {"行", "行"}, {"Row", "行"},
        {"堆叠", "堆叠"}, {"Stack", "堆叠"},
        {"滚动", "滚动"}, {"Scroll", "滚动"},
        {"标签", "标签"}, {"Label", "标签"},
        {"数字", "数字"}, {"Number", "数字"},
        {"文本框", "文本框"}, {"TextField", "文本框"},
        {"按钮", "按钮"}, {"Button", "按钮"},
        {"下拉选择", "下拉选择"}, {"Select", "下拉选择"},
        {"选项", "选项"}, {"Option", "选项"},
        {"开关", "开关"}, {"Switch", "开关"},
        {"复选框", "复选框"}, {"Checkbox", "复选框"},
        {"滑杆", "滑杆"}, {"Slider", "滑杆"},
        {"进度条", "进度条"}, {"Progress", "进度条"},
        {"菜单", "菜单"}, {"Menu", "菜单"},
        {"对话框", "对话框"}, {"Dialog", "对话框"},
        {"标签页", "标签页"}, {"Tabs", "标签页"},
        {"拆分", "拆分"}, {"Split", "拆分"},
        {"虚拟列表", "虚拟列表"}, {"VList", "虚拟列表"},
        {"虚拟表格", "虚拟表格"}, {"VTable", "虚拟表格"},
    };
    return table;
}

// D-2a: modifier -> call (design §4). `args` is the required argument
// count; Size takes two. Grow has no call: it is rejected, not dropped.
// `order` is the design §4 table order (Padding -> Gap -> Background ->
// Radius -> TextSize -> Foreground -> Selectable -> Size -> Align ->
// Weight); modifiers are emitted in this order, not source order, so
// the same modifier set in two source orders desugars to byte-identical
// output (work order P4-3).

static const std::map<std::string, CnD2aModifierInfo>& cnD2aModifierTable() {
    static const std::map<std::string, CnD2aModifierInfo> table = {
        {"内边距", {"aui_pad", 1, 0}}, {"Padding", {"aui_pad", 1, 0}},
        {"间隙", {"aui_gap", 1, 1}}, {"Gap", {"aui_gap", 1, 1}},
        {"背景", {"aui_bg", 1, 2}}, {"Background", {"aui_bg", 1, 2}},
        {"圆角", {"aui_radius", 1, 3}}, {"Radius", {"aui_radius", 1, 3}},
        {"字号", {"aui_text_size", 1, 4}}, {"TextSize", {"aui_text_size", 1, 4}},
        {"前景色", {"aui_fg", 1, 5}}, {"Foreground", {"aui_fg", 1, 5}},
        {"长按选中", {"aui_selectable", 1, 6}}, {"Selectable", {"aui_selectable", 1, 6}},
        {"尺寸", {"aui_size", 2, 7}}, {"Size", {"aui_size", 2, 7}},
        {"对齐", {"aui_align", 1, 8}}, {"Align", {"aui_align", 1, 8}},
        {"权重", {"aui_weight", 1, 9}}, {"Weight", {"aui_weight", 1, 9}},
    };
    return table;
}

static bool cnD2aIsGrow(const std::string& name) {
    return name == "生长" || name == "Grow";
}

// D-2a: event spelling (either language) -> canonical (Chinese) event.
// Returns 0 = unknown event kind, 1 = known, 2 = global gesture
// (长按/捏合: registered globally, never an event block).
static int cnD2aCanonicalEvent(const std::string& spelling, std::string& canonical) {
    static const std::map<std::string, std::string> table = {
        {"被单击", "被单击"}, {"tap", "被单击"},
        {"变化", "变化"}, {"change", "变化"},
        {"开关", "开关"}, {"toggle", "开关"},
        {"切换", "切换"}, {"select", "切换"},
        {"拖动", "拖动"}, {"drag", "拖动"},
        {"点按", "点按"},
    };
    const auto found = table.find(spelling);
    if (found != table.end()) {
        canonical = found->second;
        return 1;
    }
    if (spelling == "长按" || spelling == "longpress" || spelling == "long_press" ||
        spelling == "捏合" || spelling == "pinch")
        return 2;
    return 0;
}

// D-2a: (canonical kind, canonical event) static check (design §5.6).
static bool cnD2aEventAllowed(const std::string& kind, const std::string& event,
                              std::string& allowed) {
    static const std::map<std::string, std::set<std::string>> table = {
        {"按钮", {"被单击"}},
        {"开关", {"变化"}},
        {"复选框", {"变化"}},
        {"滑杆", {"变化"}},
        {"下拉选择", {"变化"}},
        {"菜单", {"开关"}},
        {"对话框", {"开关"}},
        {"标签页", {"切换"}},
        {"拆分", {"拖动"}},
        {"虚拟列表", {"点按"}},
        {"虚拟表格", {"点按"}},
    };
    const auto found = table.find(kind);
    if (found == table.end()) {
        allowed.clear();
        return false;
    }
    for (const auto& eventName : found->second) {
        if (!allowed.empty()) allowed += "/";
        allowed += eventName;
    }
    return found->second.count(event) != 0;
}

// D-2a: synthetic-expression builders. The lowering works on AST nodes,
// so desugaring builds ordinary expressions (a call to `aui_*`, an
// integer literal for a folded key) and lets the existing lowering type
// them against the declared `外部("aui_*")` signatures.
static aster_cn::Expression cnD2aIntLiteral(long long value, unsigned line,
                                            unsigned column) {
    aster_cn::Expression literal;
    literal.kind = "IntegerLiteral";
    literal.value = std::to_string(value);
    literal.line = line;
    literal.column = column;
    return literal;
}

// D-2a: a node key as an i32 literal. Keys are 32-bit FNV-1a values;
// the upper half (>= 2^31) must be emitted in signed form (e.g.
// -13268203 for 4281699093): the backend compares a > INT32_MAX
// unsigned literal in 64-bit, so an i32 variable holding the key's
// bit pattern would never compare equal to the unsigned spelling
// (probe cmp.ast), and the work-order sentinel pattern
// `s.选择打开 == 键(语言)` relies on the round trip working
// (store the key, compare it later). Same 32 bits either way.
static aster_cn::Expression cnD2aKeyLiteral(uint32_t key, unsigned line,
                                            unsigned column) {
    return cnD2aIntLiteral(static_cast<int32_t>(key), line, column);
}

static aster_cn::Expression cnD2aNegOne(unsigned line, unsigned column) {
    aster_cn::Expression negated;
    negated.kind = "Unary";
    negated.value = "-";
    negated.line = line;
    negated.column = column;
    negated.children.push_back(cnD2aIntLiteral(1, line, column));
    return negated;
}

static aster_cn::Expression cnD2aIdentifier(const std::string& name, unsigned line,
                                            unsigned column) {
    aster_cn::Expression identifier;
    identifier.kind = "Identifier";
    identifier.value = name;
    identifier.line = line;
    identifier.column = column;
    return identifier;
}

static aster_cn::Expression cnD2aCall(const std::string& callee,
                                      std::vector<aster_cn::Expression> args,
                                      unsigned line, unsigned column) {
    aster_cn::Expression call;
    call.kind = "Call";
    call.line = line;
    call.column = column;
    call.children.push_back(cnD2aIdentifier(callee, line, column));
    for (auto& arg : args) call.children.push_back(std::move(arg));
    return call;
}

static aster_cn::Statement cnD2aCallStatement(aster_cn::Expression call,
                                              unsigned line, unsigned column) {
    aster_cn::Statement statement;
    statement.kind = "ExpressionStatement";
    statement.hasExpression = true;
    statement.expression = std::move(call);
    statement.line = line;
    statement.column = column;
    return statement;
}

static aster_cn::Statement cnD2aReturnZero(unsigned line, unsigned column) {
    aster_cn::Statement statement;
    statement.kind = "ReturnStatement";
    statement.hasExpression = true;
    statement.expression = cnD2aIntLiteral(0, line, column);
    statement.line = line;
    statement.column = column;
    return statement;
}


// D-2a: diagnostic wording follows the program language (ctx.isZh).
// Interpolated names (layout/node/modifier spellings, numbers) are the
// user's own spellings and are never translated.
static const char* cnD2aText(const CnD2aContext& ctx, const char* zh, const char* en) {
    return ctx.isZh ? zh : en;
}

// D-2a: translate a "/"-joined list of canonical (Chinese) event names
// (as built by cnD2aEventAllowed) to the English event names.
static std::string cnD2aAllowedEn(const std::string& allowedZh) {
    static const std::map<std::string, const char*> table = {
        {"被单击", "tap"}, {"变化", "change"}, {"开关", "toggle"},
        {"切换", "select"}, {"拖动", "drag"}, {"点按", "tap"},
    };
    std::string out;
    size_t start = 0;
    while (true) {
        const size_t slash = allowedZh.find('/', start);
        const std::string part = allowedZh.substr(
            start, slash == std::string::npos ? std::string::npos : slash - start);
        const auto found = table.find(part);
        if (!out.empty()) out += "/";
        out += found == table.end() ? part : found->second;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return out;
}

static std::string cnD2aNodeDesc(const CnD2aNodeInfo& node, const CnD2aContext& ctx) {
    if (ctx.isZh)
        return "布局 '" + node.layoutName + "' 的节点 '" + node.nodeName + "'";
    return "node '" + node.nodeName + "' of layout '" + node.layoutName + "'";
}

// D-2a: collect the local names a layout declares (`变量`/`常量`, at any
// depth: layout body, node child blocks, `如果` branches) plus its
// parameter names. Event bodies may not reference any of them (design
// §5.5: only globals and getters).
static void cnD2aCollectLocals(const std::vector<aster_cn::Statement>& statements,
                               std::set<std::string>& locals) {
    for (const auto& statement : statements) {
        if (statement.kind == "VariableDeclaration" ||
            statement.kind == "ConstantDeclaration")
            locals.insert(statement.name);
        if (statement.kind == "ExpressionStatement" &&
            statement.expression.kind == "NodeRow")
            cnD2aCollectLocals(statement.expression.childStatements, locals);
        cnD2aCollectLocals(statement.body, locals);
        for (const auto& branch : statement.branches)
            cnD2aCollectLocals(branch, locals);
        cnD2aCollectLocals(statement.elseBody, locals);
    }
}

// D-2a: walk a layout's statement lists and register every node row:
// kind check, per-layout name uniqueness (W-O4: `如果` branches share the
// namespace), key derivation or explicit override, program-wide key
// collision check (W-6, explicit keys included).
static void cnD2aCollectNodes(const std::vector<aster_cn::Statement>& statements,
                              const aster_cn::LayoutDeclaration& layout,
                              CnD2aContext& ctx, std::set<std::string>& namesInLayout,
                              bool& hasNodeRow) {
    for (const auto& statement : statements) {
        if (statement.kind == "ExpressionStatement" &&
            statement.expression.kind == "NodeRow") {
            const aster_cn::Expression& row = statement.expression;
            hasNodeRow = true;
            if (!cnD2aKindTable().count(row.value)) {
                cnSetDiagnosticFile(row.sourceFile.empty() ? layout.sourceFile
                                                           : row.sourceFile);
                throw Error(loc(row.line, row.column,
                                cnD2aText(ctx, "布局 '", "layout '") + layout.name +
                                    cnD2aText(ctx, "' 的节点 '", "' node '") + row.nodeName +
                                    cnD2aText(ctx, "'：未知的节点种 '", "': unknown node kind '") +
                                    row.value + "'"));
            }
            if (!namesInLayout.insert(row.nodeName).second) {
                cnSetDiagnosticFile(row.sourceFile.empty() ? layout.sourceFile
                                                           : row.sourceFile);
                throw Error(loc(row.line, row.column,
                                ctx.isZh
                                    ? "布局 '" + layout.name + "' 里节点名 '" + row.nodeName +
                                          "' 重复（同一布局内节点名必须唯一）"
                                    : "duplicate node name '" + row.nodeName + "' in layout '" +
                                          layout.name +
                                          "' (node names must be unique within one layout)"));
            }
            uint32_t key = 0;
            bool hasOverride = false;
            if (row.hasKeyOverride) {
                hasOverride = true;
                if (row.keyOverride < 0 || row.keyOverride > 0xFFFFFFFFLL) {
                    cnSetDiagnosticFile(row.sourceFile.empty() ? layout.sourceFile
                                                               : row.sourceFile);
                    throw Error(loc(row.line, row.column,
                                    ctx.isZh
                                        ? "节点 '" + row.nodeName + "' 的 键 = " +
                                              std::to_string(row.keyOverride) +
                                              " 超出范围（须在 0..4294967295 内）"
                                        : "key = " + std::to_string(row.keyOverride) +
                                              " of node '" + row.nodeName +
                                              "' is out of range (allowed range is 0..4294967295)"));
                }
                key = static_cast<uint32_t>(row.keyOverride);
            } else {
                key = cnD2aFnv1a(layout.name + "." + row.nodeName);
            }
            const auto collision = ctx.nodesByKey.find(key);
            if (collision != ctx.nodesByKey.end()) {
                const CnD2aNodeInfo& other = ctx.nodes[collision->second];
                cnSetDiagnosticFile(row.sourceFile.empty() ? layout.sourceFile
                                                           : row.sourceFile);
                throw Error(loc(row.line, row.column,
                                ctx.isZh
                                    ? "节点 key 碰撞：" + cnD2aNodeDesc(other, ctx) + " 与布局 '" +
                                          layout.name + "' 的节点 '" + row.nodeName +
                                          "' 的 key 都是 " + std::to_string(key) +
                                          "；给其中一个写 键 = N 显式覆盖"
                                    : "node key collision: " + cnD2aNodeDesc(other, ctx) +
                                          " and node '" + row.nodeName + "' of layout '" +
                                          layout.name + "' both have key " +
                                          std::to_string(key) +
                                          "; give one of them an explicit key = N override"));
            }
            CnD2aNodeInfo info;
            info.layoutName = layout.name;
            info.nodeName = row.nodeName;
            info.kind = row.value;
            info.key = key;
            info.hasOverride = hasOverride;
            info.line = row.line;
            info.column = row.column;
            info.sourceFile = row.sourceFile.empty() ? layout.sourceFile : row.sourceFile;
            const size_t index = ctx.nodes.size();
            ctx.nodes.push_back(info);
            ctx.nodesByKey[key] = index;
            ctx.nodesByName[row.nodeName].push_back(index);
            ctx.nodesByLayoutAndName[layout.name + "." + row.nodeName] = index;
            cnD2aCollectNodes(row.childStatements, layout, ctx, namesInLayout,
                              hasNodeRow);
            continue;
        }
        cnD2aCollectNodes(statement.body, layout, ctx, namesInLayout, hasNodeRow);
        for (const auto& branch : statement.branches)
            cnD2aCollectNodes(branch, layout, ctx, namesInLayout, hasNodeRow);
        cnD2aCollectNodes(statement.elseBody, layout, ctx, namesInLayout, hasNodeRow);
    }
}

// D-2a: resolve a `键(名)` reference. Inside a layout body the enclosing
// layout's node wins; otherwise the program-wide node table must hold
// exactly one node of that name (design §5.1, W-O2).
static uint32_t cnD2aResolveKeyRef(const std::string& name,
                                   const std::string& enclosingLayout,
                                   const CnD2aContext& ctx, unsigned line,
                                   unsigned column, const std::string& sourceFile) {
    if (!enclosingLayout.empty()) {
        const auto inLayout = ctx.nodesByLayoutAndName.find(enclosingLayout + "." + name);
        if (inLayout != ctx.nodesByLayoutAndName.end())
            return ctx.nodes[inLayout->second].key;
    }
    const auto found = ctx.nodesByName.find(name);
    if (found == ctx.nodesByName.end() || found->second.empty()) {
        cnSetDiagnosticFile(sourceFile);
        throw Error(loc(line, column,
                        ctx.isZh ? "键('" + name + "') 引用的节点不存在"
                                 : "node referenced by key('" + name + "') does not exist"));
    }
    if (found->second.size() > 1) {
        std::string layouts;
        for (const size_t index : found->second) {
            if (!layouts.empty()) layouts += cnD2aText(ctx, "、", ", ");
            layouts += ctx.nodes[index].layoutName;
        }
        cnSetDiagnosticFile(sourceFile);
        throw Error(loc(line, column,
                        ctx.isZh ? "键('" + name + "') 有歧义：多个布局（" + layouts +
                                       "）含同名节点，请改名"
                                 : "key('" + name +
                                       "') is ambiguous: multiple layouts (" + layouts +
                                       ") contain a node of that name; rename one"));
    }
    return ctx.nodes[found->second.front()].key;
}

static void cnD2aFoldStatements(std::vector<aster_cn::Statement>& statements,
                                const CnD2aContext& ctx,
                                const std::string& enclosingLayout);

// D-2a: fold every `键(名)` in an expression to its i32 key constant
// (W-7). Runs over the whole program, so a stray `键()` outside any
// layout or event block is still resolved — or refused with the name.
// Phase 4 segB: the fold mutates the tree in place instead of copying
// every node (the old by-value form deep-copied each subtree: ~99k
// Expression + ~62k Statement copies per greeting build, ~283 ms and
// ~384k mallocs in preprocessing). The result is identical: each node's
// folded form depends only on itself and its descendants, and a throw
// (unresolved key) aborts the compilation either way, so the
// partially-folded tree is never observed.
static void cnD2aFoldExpression(aster_cn::Expression& expr,
                                const CnD2aContext& ctx,
                                const std::string& enclosingLayout) {
    if (expr.kind == "KeyRef") {
        const uint32_t key = cnD2aResolveKeyRef(expr.value, enclosingLayout, ctx,
                                                expr.line, expr.column,
                                                expr.sourceFile);
        expr = cnD2aKeyLiteral(key, expr.line, expr.column);
        return;
    }
    if (expr.kind == "NodeRow") {
        for (auto& child : expr.children)
            cnD2aFoldExpression(child, ctx, enclosingLayout);
        cnD2aFoldStatements(expr.childStatements, ctx, enclosingLayout);
        expr.childRows.clear();
        for (const auto& childStatement : expr.childStatements)
            if (childStatement.kind == "ExpressionStatement" &&
                childStatement.expression.kind == "NodeRow")
                expr.childRows.push_back(childStatement.expression);
        return;
    }
    for (auto& child : expr.children)
        cnD2aFoldExpression(child, ctx, enclosingLayout);
    if (expr.closure)
        cnD2aFoldStatements(expr.closure->body, ctx, enclosingLayout);
}

static void cnD2aFoldStatement(aster_cn::Statement& statement,
                               const CnD2aContext& ctx,
                               const std::string& enclosingLayout) {
    if (statement.hasExpression)
        cnD2aFoldExpression(statement.expression, ctx, enclosingLayout);
    for (auto& expression : statement.expressions)
        cnD2aFoldExpression(expression, ctx, enclosingLayout);
    for (auto& condition : statement.conditions)
        cnD2aFoldExpression(condition, ctx, enclosingLayout);
    for (auto& values : statement.caseValues)
        for (auto& value : values)
            cnD2aFoldExpression(value, ctx, enclosingLayout);
    cnD2aFoldStatements(statement.body, ctx, enclosingLayout);
    for (auto& branch : statement.branches)
        cnD2aFoldStatements(branch, ctx, enclosingLayout);
    cnD2aFoldStatements(statement.elseBody, ctx, enclosingLayout);
}

static void cnD2aFoldStatements(std::vector<aster_cn::Statement>& statements,
                                const CnD2aContext& ctx,
                                const std::string& enclosingLayout) {
    for (auto& statement : statements)
        cnD2aFoldStatement(statement, ctx, enclosingLayout);
}

static bool cnD2aShadowed(const std::vector<std::set<std::string>>& scopes,
                          const std::string& name) {
    for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope)
        if (scope->count(name)) return true;
    return false;
}

// D-2a: event-body capture check (design §5.5, E-1 body rule). Walk an
// expression; a bare identifier that names a layout parameter or a
// layout-local variable — and is not shadowed by an event-local
// declaration — is a capture and a compile error. Member field names are
// not variables (only the base is walked); a call whose callee is a known
// top-level method is not a variable reference either.
static void cnD2aCheckEventExpression(
    const aster_cn::Expression& source, const CnD2aContext& ctx,
    const std::set<std::string>& forbidden,
    const std::vector<std::set<std::string>>& scopes, const std::string& eventDesc,
    const std::string& sourceFile);

static void cnD2aCheckEventStatements(
    const std::vector<aster_cn::Statement>& statements, const CnD2aContext& ctx,
    const std::set<std::string>& forbidden,
    std::vector<std::set<std::string>>& scopes, const std::string& eventDesc,
    const std::string& sourceFile) {
    for (const auto& statement : statements) {
        if (statement.kind == "VariableDeclaration" ||
            statement.kind == "ConstantDeclaration") {
            if (statement.hasExpression)
                cnD2aCheckEventExpression(statement.expression, ctx, forbidden, scopes,
                                          eventDesc, sourceFile);
            if (!scopes.empty()) scopes.back().insert(statement.name);
            continue;
        }
        if (statement.hasExpression)
            cnD2aCheckEventExpression(statement.expression, ctx, forbidden, scopes,
                                      eventDesc, sourceFile);
        for (const auto& expression : statement.expressions)
            cnD2aCheckEventExpression(expression, ctx, forbidden, scopes, eventDesc,
                                      sourceFile);
        for (const auto& condition : statement.conditions)
            cnD2aCheckEventExpression(condition, ctx, forbidden, scopes, eventDesc,
                                      sourceFile);
        for (const auto& values : statement.caseValues)
            for (const auto& value : values)
                cnD2aCheckEventExpression(value, ctx, forbidden, scopes, eventDesc,
                                          sourceFile);
        if (!statement.body.empty()) {
            scopes.emplace_back();
            cnD2aCheckEventStatements(statement.body, ctx, forbidden, scopes, eventDesc,
                                      sourceFile);
            scopes.pop_back();
        }
        for (const auto& branch : statement.branches) {
            scopes.emplace_back();
            cnD2aCheckEventStatements(branch, ctx, forbidden, scopes, eventDesc,
                                      sourceFile);
            scopes.pop_back();
        }
        if (!statement.elseBody.empty()) {
            scopes.emplace_back();
            cnD2aCheckEventStatements(statement.elseBody, ctx, forbidden, scopes,
                                      eventDesc, sourceFile);
            scopes.pop_back();
        }
    }
}

static void cnD2aCheckEventExpression(
    const aster_cn::Expression& source, const CnD2aContext& ctx,
    const std::set<std::string>& forbidden,
    const std::vector<std::set<std::string>>& scopes, const std::string& eventDesc,
    const std::string& sourceFile) {
    if (source.kind == "Identifier") {
        if (forbidden.count(source.value) && !cnD2aShadowed(scopes, source.value)) {
            cnSetDiagnosticFile(sourceFile);
            throw Error(loc(source.line, source.column,
                            cnD2aText(ctx, "事件块 '", "event block '") + eventDesc +
                                cnD2aText(ctx, "' 引用了布局局部量 '",
                                          "' references layout-local '") +
                                source.value +
                                cnD2aText(ctx,
                                          "'：事件块只能用全局量与 getter，不能捕获布局参数或布局内变量",
                                          "': event blocks may only use globals and getters, and "
                                          "cannot capture layout parameters or layout-local "
                                          "variables")));
        }
        return;
    }
    if (source.kind == "NodeRow") {
        cnSetDiagnosticFile(sourceFile);
        throw Error(loc(source.line, source.column,
                        cnD2aText(ctx, "事件块 '", "event block '") + eventDesc +
                            cnD2aText(ctx, "' 里不能写节点行", "' cannot contain a node row")));
    }
    if (source.kind == "Member") {
        if (!source.children.empty())
            cnD2aCheckEventExpression(source.children[0], ctx, forbidden, scopes,
                                      eventDesc, sourceFile);
        return;
    }
    if (source.kind == "Call" && !source.children.empty()) {
        const aster_cn::Expression& callee = source.children[0];
        if (callee.kind == "TypeName") {
            // A cast (`指针(...)`): the callee names a type, not a variable.
        } else if (callee.kind == "Identifier" && ctx.methodNames.count(callee.value)) {
            // A call to a known top-level method: not a variable reference.
        } else {
            cnD2aCheckEventExpression(callee, ctx, forbidden, scopes, eventDesc,
                                      sourceFile);
        }
        for (size_t index = 1; index < source.children.size(); ++index)
            cnD2aCheckEventExpression(source.children[index], ctx, forbidden, scopes,
                                      eventDesc, sourceFile);
        return;
    }
    if (source.kind == "ClosureExpression" && source.closure) {
        std::vector<std::set<std::string>> closureScopes = scopes;
        closureScopes.emplace_back();
        for (const auto& capture : source.closure->captures) {
            if (forbidden.count(capture) &&
                !cnD2aShadowed(closureScopes, capture)) {
                cnSetDiagnosticFile(sourceFile);
                throw Error(loc(source.line, source.column,
                                cnD2aText(ctx, "事件块 '", "event block '") + eventDesc +
                                    cnD2aText(ctx, "' 捕获了布局局部量 '",
                                              "' captures layout-local '") +
                                    capture +
                                    cnD2aText(ctx, "'：事件块只能用全局量与 getter",
                                              "': event blocks may only use globals and getters")));
            }
        }
        for (const auto& parameter : source.closure->parameters)
            closureScopes.back().insert(parameter.name);
        cnD2aCheckEventStatements(source.closure->body, ctx, forbidden, closureScopes,
                                  eventDesc, sourceFile);
        return;
    }
    for (const auto& child : source.children)
        cnD2aCheckEventExpression(child, ctx, forbidden, scopes, eventDesc, sourceFile);
}

// D-2a: desugar one node row into its call sequence (design §5.3):
// constructor call (key first, position arguments next, callback + user
// for callback kinds), modifier calls in design §4 table order, desugared child
// block, `aui_end()` for container kinds. `statements` collects the
// output; the row's own event (if any) supplies the callback argument.
static void cnD2aDesugarNodeRow(
    const aster_cn::Expression& row, const std::string& layoutName,
    const CnD2aContext& ctx, std::vector<aster_cn::Statement>& statements);

static std::vector<aster_cn::Statement> cnD2aDesugarStatements(
    const std::vector<aster_cn::Statement>& statements, const std::string& layoutName,
    const CnD2aContext& ctx) {
    std::vector<aster_cn::Statement> desugared;
    for (const auto& statement : statements) {
        if (statement.kind == "ExpressionStatement" &&
            statement.expression.kind == "NodeRow") {
            cnD2aDesugarNodeRow(statement.expression, layoutName, ctx, desugared);
            continue;
        }
        aster_cn::Statement copy = statement;
        copy.body = cnD2aDesugarStatements(copy.body, layoutName, ctx);
        for (auto& branch : copy.branches)
            branch = cnD2aDesugarStatements(branch, layoutName, ctx);
        copy.elseBody = cnD2aDesugarStatements(copy.elseBody, layoutName, ctx);
        desugared.push_back(std::move(copy));
    }
    return desugared;
}

static void cnD2aDesugarNodeRow(
    const aster_cn::Expression& row, const std::string& layoutName,
    const CnD2aContext& ctx, std::vector<aster_cn::Statement>& statements) {
    const auto nodeIt = ctx.nodesByLayoutAndName.find(layoutName + "." + row.nodeName);
    // The node was registered during collection; missing here is internal.
    if (nodeIt == ctx.nodesByLayoutAndName.end()) return;
    const CnD2aNodeInfo& node = ctx.nodes[nodeIt->second];
    const CnD2aKindInfo& kind = cnD2aKindTable().at(row.value);
    cnSetDiagnosticFile(node.sourceFile);
    // Classify the comma items: table names are modifiers, the rest are
    // position arguments (design §1.1). `内边距 = "16dp"` (assignment
    // form) and `生长(...)` are refused here, with the modifier name.
    std::vector<aster_cn::Expression> positionArgs;
    struct ModifierUse {
        std::string name;
        const aster_cn::Expression* call;
    };
    std::vector<ModifierUse> modifiers;
    for (const auto& item : row.children) {
        if (item.kind == "Assignment" && item.children.size() == 2 &&
            item.children[0].kind == "Identifier") {
            const std::string& target = item.children[0].value;
            if (cnD2aModifierTable().count(target) || cnD2aIsGrow(target))
                throw Error(loc(item.line, item.column,
                                cnD2aText(ctx, "修饰符 '", "modifier '") + target +
                                    cnD2aText(ctx, "' 须写成调用形态 '",
                                              "' takes the call form '") +
                                    target +
                                    cnD2aText(ctx, "(值)'，不接受 '", "(value)'; the '") +
                                    target +
                                    cnD2aText(ctx, " = ...' 赋值形态（节点 '",
                                              " = ...' assignment form is not accepted (node '") +
                                    row.nodeName + cnD2aText(ctx, "'）", "')")));
            positionArgs.push_back(item);
            continue;
        }
        if (item.kind == "Call" && !item.children.empty() &&
            item.children[0].kind == "Identifier") {
            const std::string& callee = item.children[0].value;
            if (cnD2aIsGrow(callee))
                throw Error(loc(item.line, item.column,
                                cnD2aText(ctx, "修饰符 '", "modifier '") + callee +
                                    cnD2aText(ctx, "' 没有框架落点：框架未提供 aui_grow（节点 '",
                                              "' has no framework target: the framework does not "
                                              "provide aui_grow (node '") +
                                    row.nodeName + cnD2aText(ctx, "'）", "')")));
            if (cnD2aModifierTable().count(callee)) {
                modifiers.push_back(ModifierUse{callee, &item});
                continue;
            }
        }
        positionArgs.push_back(item);
    }
    if (positionArgs.size() < static_cast<size_t>(kind.positional))
        throw Error(loc(row.line, row.column,
                        cnD2aText(ctx, "节点 '", "node '") + row.nodeName +
                            cnD2aText(ctx, "'（种 '", "' (kind '") + row.value +
                            cnD2aText(ctx, "'）缺少位置参数：需要 ",
                                      "') is missing positional arguments: needs ") +
                            std::to_string(kind.positional) +
                            cnD2aText(ctx, " 个，实际 ", ", got ") +
                            std::to_string(positionArgs.size()) +
                            cnD2aText(ctx, " 个", "")));
    if (positionArgs.size() > static_cast<size_t>(kind.positional)) {
        std::string extra = "?";
        const aster_cn::Expression& extraItem =
            positionArgs[static_cast<size_t>(kind.positional)];
        if (extraItem.kind == "Call" && !extraItem.children.empty() &&
            extraItem.children[0].kind == "Identifier")
            extra = extraItem.children[0].value;
        throw Error(loc(row.line, row.column,
                        cnD2aText(ctx, "节点 '", "node '") + row.nodeName +
                            cnD2aText(ctx, "'（种 '", "' (kind '") + row.value +
                            cnD2aText(ctx, "'）的位置参数过多：需要 ",
                                      "') has too many positional arguments: needs ") +
                            std::to_string(kind.positional) +
                            cnD2aText(ctx, " 个，实际 ", ", got ") +
                            std::to_string(positionArgs.size()) +
                            cnD2aText(ctx, " 个；'", "; '") + extra +
                            cnD2aText(ctx, "' 不是已知修饰符", "' is not a known modifier")));
    }
    // Modifier checks (W-3/W-5/W-9): duplicates, arity, string/float
    // dimensions. Types the lowering cannot know statically (an
    // identifier, a member read) flow on to the `aui_*` signature check.
    std::set<std::string> seenModifiers;
    struct ModifierCall {
        std::string callName;
        std::vector<aster_cn::Expression> args;
        int order = 0;
    };
    std::vector<ModifierCall> modifierCalls;
    for (const auto& use : modifiers) {
        const CnD2aModifierInfo& info = cnD2aModifierTable().at(use.name);
        if (!seenModifiers.insert(info.call).second)
            throw Error(loc(use.call->line, use.call->column,
                            ctx.isZh ? "节点 '" + row.nodeName + "' 的修饰符 '" + use.name +
                                           "' 重复"
                                     : "duplicate modifier '" + use.name + "' of node '" +
                                           row.nodeName + "'"));
        const size_t actual = use.call->children.size() - 1;
        if (static_cast<int>(actual) != info.args)
            throw Error(loc(use.call->line, use.call->column,
                            cnD2aText(ctx, "修饰符 '", "modifier '") + use.name +
                                cnD2aText(ctx, "' 需要 ", "' takes ") +
                                std::to_string(info.args) +
                                cnD2aText(ctx, " 个参数，实际 ", " arguments, got ") +
                                std::to_string(actual) +
                                cnD2aText(ctx, " 个（节点 '", " (node '") + row.nodeName +
                                cnD2aText(ctx, "'）", "')")));
        ModifierCall built;
        built.callName = info.call;
        built.order = info.order;
        for (size_t index = 1; index < use.call->children.size(); ++index) {
            const aster_cn::Expression& arg = use.call->children[index];
            if (arg.kind == "StringLiteral")
                throw Error(loc(arg.line, arg.column,
                                cnD2aText(ctx, "修饰符 '", "modifier '") + use.name +
                                    cnD2aText(ctx,
                                              "' 的参数须是整数，不接受字符串维度（节点 '",
                                              "' arguments take integers only; string dimensions "
                                              "are not accepted (node '") +
                                    row.nodeName + cnD2aText(ctx, "'）", "')")));
            if (arg.kind == "FloatLiteral")
                throw Error(loc(arg.line, arg.column,
                                cnD2aText(ctx, "修饰符 '", "modifier '") + use.name +
                                    cnD2aText(ctx,
                                              "' 的参数须是整数，不接受浮点数（节点 '",
                                              "' arguments take integers only; floating-point "
                                              "numbers are not accepted (node '") +
                                    row.nodeName + cnD2aText(ctx, "'）", "')")));
            if (info.call == std::string("aui_size")) {
                if (arg.kind == "Identifier" &&
                    (arg.value == "填满" || arg.value == "Fill"))
                    throw Error(loc(arg.line, arg.column,
                                    ctx.isZh
                                        ? "尺寸 的 '填满' 没有框架编码：填满走 权重(1)（aui_size "
                                          "无填满哨兵，每维 -1 = 未指定/包内容；节点 '" +
                                              row.nodeName + "'）"
                                        : "Size 'Fill' has no framework encoding: use Weight(1) "
                                          "instead (aui_size has no fill sentinel; -1 per "
                                          "dimension means unspecified / wrap content; node '" +
                                              row.nodeName + "')"));
                if (arg.kind == "Identifier" &&
                    (arg.value == "包内容" || arg.value == "Wrap")) {
                    built.args.push_back(cnD2aNegOne(arg.line, arg.column));
                    continue;
                }
            }
            built.args.push_back(arg);
        }
        modifierCalls.push_back(std::move(built));
    }
    // P4-3 (work order §1 W-3 / §6): emit modifiers in design §4 table
    // order, not source order, so the same modifier set written in two
    // source orders desugars to byte-identical output. Duplicate
    // checking (W-9) already ran above, during classification, and is
    // unaffected by the sort.
    std::stable_sort(modifierCalls.begin(), modifierCalls.end(),
                     [](const ModifierCall& a, const ModifierCall& b) {
                         return a.order < b.order;
                     });
    // The calls resolve through the program's own `外部("aui_*")`
    // declarations; a missing one is a clear error, not a link failure.
    auto requireFrameworkCall = [&](const std::string& callName) {
        if (!ctx.declaredCallables.count(callName))
            throw Error(loc(row.line, row.column,
                            cnD2aText(ctx, "节点 '", "node '") + row.nodeName +
                                cnD2aText(ctx, "'（种 '", "' (kind '") + row.value +
                                cnD2aText(ctx, "'）需要框架函数 '",
                                          "') needs framework function '") +
                                callName +
                                cnD2aText(ctx, "'，程序未声明它",
                                          "', which the program does not declare")));
    };
    requireFrameworkCall(kind.ctor);
    for (const auto& modifierCall : modifierCalls)
        requireFrameworkCall(modifierCall.callName);
    if (kind.container) requireFrameworkCall("aui_end");
    if (!row.childStatements.empty() && !kind.container)
        throw Error(loc(row.line, row.column,
                        cnD2aText(ctx, "节点种 '", "node kind '") + row.value +
                            cnD2aText(ctx, "' 不能有子节点行（只有容器种 ",
                                      "' cannot have child node rows (only container kinds ") +
                            cnD2aText(ctx, "列/行/堆叠/滚动/下拉选择",
                                      "Column/Row/Stack/Scroll/Dropdown") +
                            cnD2aText(ctx, " 可以有子块；节点 '",
                                      " may have a child block; node '") +
                            row.nodeName + cnD2aText(ctx, "'）", "')")));
    // Constructor call: key, position arguments, then (cb, user).
    std::vector<aster_cn::Expression> ctorArgs;
    ctorArgs.push_back(cnD2aKeyLiteral(node.key, row.line, row.column));
    for (const auto& arg : positionArgs) ctorArgs.push_back(arg);
    if (kind.callback) {
        std::string callbackName;
        for (const auto& entry : ctx.eventFunctionName) {
            if (ctx.eventNode.at(entry.first) == nodeIt->second) {
                callbackName = entry.second;
                break;
            }
        }
        if (callbackName.empty())
            ctorArgs.push_back(cnD2aIntLiteral(0, row.line, row.column));
        else
            ctorArgs.push_back(cnD2aIdentifier(callbackName, row.line, row.column));
        const auto userParam = ctx.layoutUserParam.find(layoutName);
        if (userParam != ctx.layoutUserParam.end() && !userParam->second.empty())
            ctorArgs.push_back(
                cnD2aIdentifier(userParam->second, row.line, row.column));
        else
            ctorArgs.push_back(cnD2aIntLiteral(0, row.line, row.column));
    }
    statements.push_back(cnD2aCallStatement(
        cnD2aCall(kind.ctor, std::move(ctorArgs), row.line, row.column), row.line,
        row.column));
    for (const auto& modifierCall : modifierCalls)
        statements.push_back(cnD2aCallStatement(
            cnD2aCall(modifierCall.callName, modifierCall.args, row.line, row.column),
            row.line, row.column));
    std::vector<aster_cn::Statement> children =
        cnD2aDesugarStatements(row.childStatements, layoutName, ctx);
    for (auto& child : children) statements.push_back(std::move(child));
    if (kind.container)
        statements.push_back(cnD2aCallStatement(
            cnD2aCall("aui_end", {}, row.line, row.column), row.line, row.column));
}

// D-2a: synthesize the lowering input. Layouts become methods, event
// blocks become named callbacks; both are appended to program.methods so
// the existing registration and lowering see them as ordinary methods.
static void cnD2aSynthesize(aster_cn::Program& program) {
    CnD2aContext ctx;
    ctx.isZh = program.language == aster_cn::Language::Zh;
    for (const auto& method : program.methods) {
        ctx.methodNames.insert(method.name);
        ctx.declaredCallables.insert(method.name);
        if (method.isExternal && !method.externalName.empty())
            ctx.declaredCallables.insert(method.externalName);
    }
    // Layouts: name checks, node collection, forbidden names, user param.
    std::set<std::string> layoutNames;
    for (const auto& layout : program.layouts) {
        cnSetDiagnosticFile(layout.sourceFile);
        if (layout.name == "main")
            throw Error(loc(layout.line, layout.column,
                            cnD2aText(ctx, "布局不能命名为 'main'（启动方法）",
                                      "a layout cannot be named 'main' (entry method)")));
        if (!layoutNames.insert(layout.name).second)
            throw Error(loc(layout.line, layout.column,
                            ctx.isZh ? "布局 '" + layout.name + "' 重复声明"
                                     : "duplicate layout declaration '" + layout.name + "'"));
        if (ctx.methodNames.count(layout.name))
            throw Error(loc(layout.line, layout.column,
                            cnD2aText(ctx, "布局名 '", "layout name '") + layout.name +
                                cnD2aText(ctx, "' 与已有方法同名",
                                          "' matches an existing method name")));
        if (layout.returnType != "视图" && layout.returnType != "View")
            throw Error(loc(layout.line, layout.column,
                            cnD2aText(ctx, "布局 '", "layout '") + layout.name +
                                cnD2aText(ctx, "' 须返回 视图，实际返回 '",
                                          "' must return View, but returns '") +
                                layout.returnType + "'"));
        std::set<std::string> forbidden;
        for (const auto& parameter : layout.parameters) {
            forbidden.insert(parameter.name);
            if ((parameter.name == "用户" || parameter.name == "user") &&
                !ctx.layoutUserParam.count(layout.name))
                ctx.layoutUserParam[layout.name] = parameter.name;
        }
        cnD2aCollectLocals(layout.body, forbidden);
        ctx.layoutForbidden[layout.name] = forbidden;
        std::set<std::string> namesInLayout;
        bool hasNodeRow = false;
        cnD2aCollectNodes(layout.body, layout, ctx, namesInLayout, hasNodeRow);
        if (!hasNodeRow)
            throw Error(loc(layout.line, layout.column,
                            cnD2aText(ctx, "布局 '", "layout '") + layout.name +
                                cnD2aText(ctx, "' 没有节点行（布局体须含至少一个节点行）",
                                          "' has no node rows (a layout body must contain at "
                                          "least one node row)")));
    }
    // `键()` folds over the whole program (methods, globals, classes,
    // layouts, events): a stray `键()` with no layouts is refused here,
    // with the name.
    for (auto& method : program.methods)
        cnD2aFoldStatements(method.body, ctx, "");
    for (auto& global : program.globals)
        cnD2aFoldStatement(global, ctx, "");
    for (auto& declaration : program.classes)
        for (auto& method : declaration.methods)
            cnD2aFoldStatements(method.body, ctx, "");
    for (auto& structure : program.structures)
        for (auto& field : structure.fields)
            if (field.hasInitializer)
                cnD2aFoldExpression(field.initializer, ctx, "");
    for (auto& enumeration : program.enums)
        for (auto& member : enumeration.members)
            if (member.hasExpression)
                cnD2aFoldExpression(member.expression, ctx, "");
    for (auto& layout : program.layouts)
        cnD2aFoldStatements(layout.body, ctx, layout.name);
    // Event bodies fold 键() against the event's own layout, like layout
    // bodies do (unaffiliated events keep "" and the program-wide rule).
    for (auto& event : program.events)
        cnD2aFoldStatements(event.body, ctx, event.layoutName);
    // Events: resolve the node, check (kind, event), check the body, and
    // mint the callback method.
    std::vector<aster_cn::MethodDeclaration> eventMethods;
    for (size_t eventIndex = 0; eventIndex < program.events.size(); ++eventIndex) {
        const aster_cn::EventBlockDeclaration& event = program.events[eventIndex];
        cnSetDiagnosticFile(event.sourceFile);
        // Event-node affiliation: the event's own layout wins over the
        // program-wide name table, so a same-name node in another package
        // no longer breaks this event. Unaffiliated events keep the old
        // lookup (and its errors) verbatim.
        size_t nodeIndex;
        const auto inLayout = event.layoutName.empty()
            ? ctx.nodesByLayoutAndName.end()
            : ctx.nodesByLayoutAndName.find(event.layoutName + "." + event.nodeName);
        if (inLayout != ctx.nodesByLayoutAndName.end()) {
            nodeIndex = inLayout->second;
        } else {
            const auto byName = ctx.nodesByName.find(event.nodeName);
            if (byName == ctx.nodesByName.end() || byName->second.empty())
                throw Error(loc(event.line, event.column,
                                ctx.isZh ? "事件块引用的节点 '" + event.nodeName + "' 不存在"
                                         : "node '" + event.nodeName +
                                               "' referenced by an event block does not exist"));
            if (byName->second.size() > 1) {
                std::string layouts;
                for (const size_t index : byName->second) {
                    if (!layouts.empty()) layouts += cnD2aText(ctx, "、", ", ");
                    layouts += ctx.nodes[index].layoutName;
                }
                throw Error(loc(event.line, event.column,
                                ctx.isZh ? "事件块引用的节点 '" + event.nodeName +
                                               "' 有歧义：多个布局（" + layouts + "）含同名节点，请改名"
                                         : "node '" + event.nodeName +
                                               "' referenced by an event block is ambiguous: "
                                               "multiple layouts (" +
                                               layouts +
                                               ") contain a node of that name; rename one"));
            }
            nodeIndex = byName->second.front();
        }
        const CnD2aNodeInfo& node = ctx.nodes[nodeIndex];
        std::string canonicalEvent;
        const int eventClass = cnD2aCanonicalEvent(event.eventKind, canonicalEvent);
        if (eventClass == 2)
            throw Error(loc(event.line, event.column,
                            cnD2aText(ctx, "事件种 '", "event kind '") + event.eventKind +
                                cnD2aText(ctx,
                                          "' 不进事件模型：长按/捏合是全局手势登记（aui_long_press/aui_pinch），不能写事件块（节点 '",
                                          "' is not part of the event model: long press / pinch "
                                          "are global gesture registrations "
                                          "(aui_long_press/aui_pinch) and cannot be written as "
                                          "event blocks (node '") +
                                event.nodeName + cnD2aText(ctx, "'）", "')")));
        if (eventClass == 0)
            throw Error(loc(event.line, event.column,
                            cnD2aText(ctx, "未知的事件种 '", "unknown event kind '") +
                                event.eventKind +
                                cnD2aText(ctx, "'（节点 '", "' (node '") + event.nodeName +
                                cnD2aText(ctx, "'）", "')")));
        const std::string canonicalKind =
            cnD2aKindCanonical().count(node.kind)
                ? cnD2aKindCanonical().at(node.kind)
                : node.kind;
        std::string allowed;
        if (!cnD2aEventAllowed(canonicalKind, canonicalEvent, allowed))
            throw Error(loc(event.line, event.column,
                            cnD2aText(ctx, "事件种 '", "event kind '") + event.eventKind +
                                cnD2aText(ctx, "' 不能用于节点 '",
                                          "' cannot be used on node '") +
                                event.nodeName +
                                cnD2aText(ctx, "'（种 '", "' (kind '") + node.kind + "'" +
                                (allowed.empty()
                                     ? cnD2aText(ctx, "，该种不接受任何事件",
                                                 ", this kind accepts no events")
                                     : cnD2aText(ctx, "，该种只接受 ",
                                                 ", this kind only accepts ") +
                                           (ctx.isZh ? allowed : cnD2aAllowedEn(allowed))) +
                                cnD2aText(ctx, "）", ")")));
        const CnD2aKindInfo& kind = cnD2aKindTable().at(node.kind);
        if (!kind.callback)
            throw Error(loc(event.line, event.column,
                            cnD2aText(ctx, "节点种 '", "the constructor of node kind '") +
                                node.kind +
                                cnD2aText(ctx, "' 的构造器不接受回调，节点 '",
                                          "' does not accept a callback, so node '") +
                                event.nodeName +
                                cnD2aText(ctx, "' 不能写事件块", "' cannot have an event block")));
        const std::pair<uint32_t, std::string> identity{node.key, canonicalEvent};
        if (ctx.eventsByKeyAndKind.count(identity))
            throw Error(loc(event.line, event.column,
                            ctx.isZh ? "事件块重复：节点 '" + event.nodeName + "' 的事件 '" +
                                           event.eventKind + "' 已声明过"
                                     : "duplicate event block: event '" + event.eventKind +
                                           "' of node '" + event.nodeName +
                                           "' is already declared"));
        ctx.eventsByKeyAndKind[identity] = eventIndex;
        ctx.eventNode[eventIndex] = nodeIndex;
        // The callback name is stable and readable; non-ASCII parts go
        // through the §3.6 `__aster_cn_<hex>` mangling, so the minted name
        // is pure ASCII.
        auto manglePart = [](const std::string& part) {
            return cnMangleAbiSymbol(part);
        };
        std::string functionName = "__aster_evt_" + manglePart(node.layoutName) +
                                   "_" + manglePart(node.nodeName) + "_" +
                                   manglePart(canonicalEvent);
        if (ctx.methodNames.count(functionName) ||
            ctx.declaredCallables.count(functionName))
            throw Error(loc(event.line, event.column,
                            cnD2aText(ctx, "事件函数名冲突：'", "event function name conflict: '") +
                                functionName +
                                cnD2aText(ctx, "' 已存在", "' already exists")));
        ctx.eventFunctionName[eventIndex] = functionName;
        ctx.methodNames.insert(functionName);
        const std::string eventDesc = event.nodeName + ":" + event.eventKind;
        std::vector<std::set<std::string>> scopes;
        scopes.emplace_back();
        cnD2aCheckEventStatements(event.body, ctx, ctx.layoutForbidden[node.layoutName],
                                  scopes, eventDesc, event.sourceFile);
        aster_cn::MethodDeclaration callback;
        callback.name = functionName;
        callback.returnType = "i32";
        callback.sourceFile = event.sourceFile;
        callback.line = event.line;
        callback.column = event.column;
        aster_cn::Parameter user;
        user.name = "__aster_evt_user";
        user.typeName = "ptr";
        callback.parameters.push_back(user);
        callback.body = event.body;
        if (callback.body.empty() ||
            callback.body.back().kind != "ReturnStatement")
            callback.body.push_back(cnD2aReturnZero(event.line, event.column));
        eventMethods.push_back(std::move(callback));
    }
    // Layouts become methods: same name and parameters, i32 return, the
    // desugared body, and a trailing `return 0;`.
    std::vector<aster_cn::MethodDeclaration> layoutMethods;
    for (const auto& layout : program.layouts) {
        cnSetDiagnosticFile(layout.sourceFile);
        aster_cn::MethodDeclaration method;
        method.name = layout.name;
        method.returnType = "i32";
        method.parameters = layout.parameters;
        method.sourceFile = layout.sourceFile;
        method.line = layout.line;
        method.column = layout.column;
        method.body = cnD2aDesugarStatements(layout.body, layout.name, ctx);
        if (method.body.empty() || method.body.back().kind != "ReturnStatement")
            method.body.push_back(cnD2aReturnZero(layout.line, layout.column));
        layoutMethods.push_back(std::move(method));
    }
    for (auto& method : eventMethods) program.methods.push_back(std::move(method));
    for (auto& method : layoutMethods) program.methods.push_back(std::move(method));
}

// Step 1 (ms-compile): hoist the per-TU whole-program preprocessing out
// of cnProgramToAster. D2a synthesis + string-literal validation are pure
// functions of the merged program (D2a appends one synthetic method per
// layout/event and folds `键()`; validation only reads and throws), so
// running them once on the merged program and skipping them in every
// per-TU lowering gives identical objects. NOT idempotent: a second
// cnD2aSynthesize would append a second copy of every synthetic method,
// so a preprocessed program must never be preprocessed again — callers
// that pass one set skipPreprocess=true on cnProgramToAster below.
// The driver calls this AFTER cnFindConstructedClasses: that scan does
// not visit layout/event bodies, so preprocessing first would newly count
// classes constructed only inside a layout/event and change which
// factories get emitted.
void cnPreprocessMergedProgram(aster_cn::Program& program) {
    cnD2aSynthesize(program);
    cnValidateStringLiteralsProgram(program);
}

static bool cnGlobalDeclarationsMatch(const aster_cn::Statement& first,
                                       const aster_cn::Statement& second) {
    if (!first.isExternal && !second.isExternal) return false;
    if (first.kind != second.kind) return false;
    if (first.typeName.empty() || second.typeName.empty()) return false;
    if (cnBackendType(first.typeName, first.line, first.column) !=
        cnBackendType(second.typeName, second.line, second.column)) return false;
    FuncSig firstFunc;
    FuncSig secondFunc;
    const bool firstIsFunc = cnFunctionTypeSignature(first.typeName, firstFunc,
                                                     first.line, first.column);
    const bool secondIsFunc = cnFunctionTypeSignature(second.typeName, secondFunc,
                                                      second.line, second.column);
    if (firstIsFunc != secondIsFunc) return false;
    if (firstIsFunc) {
        if (firstFunc.params.size() != secondFunc.params.size() ||
            !(firstFunc.ret == secondFunc.ret)) return false;
        for (size_t index = 0; index < firstFunc.params.size(); ++index)
            if (!(firstFunc.params[index] == secondFunc.params[index])) return false;
    }
    if (first.arrayDimensions.size() != second.arrayDimensions.size()) return false;
    for (size_t index = 0; index < first.arrayDimensions.size(); ++index) {
        Expr::LitSuffix firstSuffix = Expr::LSNone;
        Expr::LitSuffix secondSuffix = Expr::LSNone;
        if (cnIntegerValue(first.arrayDimensions[index], firstSuffix,
                           first.line, first.column) !=
            cnIntegerValue(second.arrayDimensions[index], secondSuffix,
                           second.line, second.column)) return false;
    }
    return true;
}

// Registry-sharing step 1: the per-TU registration block of
// cnProgramToAster, extracted verbatim as an independent function.
// Scope (decision doc section 1.3, steps 3-13): closure-table clear +
// reserved-name fill, the 15 registry-table clears, cnRegisterEnums /
// cnRegisterStructures, the alias loop, the global loop
// (firstGlobalByName), the method loop (declaredMethodNames), the
// interface-class loop, the class-method loop, the interface-implementation
// check loops, the class/interface vtable loops, and the seed loop
// (globalBindings second fill + class static fields). Step 1 (the entry
// clears of g_diagFile/g_diagLinesPtr and the legacy g_structs/g_enums/
// g_typeAlias tables) stays in cnProgramToAster at its original position:
// it precedes the cnOwn* index construction, which is explicitly out of
// scope for this step, and moving it past that construction would change
// execution order -- the one thing this step must prove unchanged.
// The block is called once per TU from exactly the point it used to occupy.
// No sharing, no key, no flag, no behaviour change: the same loops in the
// same order with the same checks; only the state handover is explicit.
// Handover (all by reference, so writes land exactly where they did):
//   - program: read-only merged program (already preprocessed by the driver
//     or, for single-shot callers, preprocessed inside cnProgramToAster).
//   - globals / functions: output vectors; the vtable loops push thunk
//     functions and table globals into them, as before.
//   - names: the TU-wide name set; the vtable loops insert table/thunk
//     names, and the emit section (C-1/B-P3) reads and extends it after.
//   - methodReturns: filled by the method loop and the class-method loop;
//     the emit section reads it for every lowering context.
//   - globalBindings: filled by the vtable loops and the seed loop; the
//     emit section reads it for every lowering context.
//   - stringPool: the thunk lowering contexts point at it.
//   - cnOwnsSource: the caller's ownership predicate (a capturing lambda);
//     passed as a template parameter so the call stays a direct call with
//     no std::function indirection. It is also used by the emit section,
//     so it stays defined in cnProgramToAster.
// Wholly inside the block (not visible to the caller afterwards, as
// before): internedSourceFiles/internSourceFile, firstGlobalByName,
// declaredMethodNames. One exception, found by the compiler, not by
// inspection: cnGlobalDeclarationsMatch was a captureless lambda defined
// inside the block, but the emit section's B-P3 loop calls it too, so it
// is hoisted to a file-scope static function just above (identical body,
// identical call sites). Not touched: cnOwn* indexes,
// closure tables (per-TU, excluded), stringPool salt, globalIndices,
// methodNames (first filled by the C-1 loop after this block), countCheck
// (only used by the field-initializer loop, which stays in the caller).
// Registry-sharing step 2 splits the registry block into
// cnBuildRegistryFront (the program-pure tables, built once per program
// key: signatures, top-level tables, structures, enums, aliases, class
// and interface tables, the three check passes, and the vtable table
// structs) and cnBuildRegistryBack (the per-TU remainder: the vtable
// thunk passes and the global-storage seed loop); cnBuildRegistry below
// is the unchanged full per-TU wrapper (front + back, no sharing). The
// split itself is pure code motion -- the two bodies concatenate back to
// the step-1 body modulo the moved clears -- and the entry clears (step
// 1 of section 1.3) stay in cnProgramToAster, where they are skipped on
// a front hit.
// Registry-sharing step 2 (full, serial-first): the shared front
// built once per program key. There is no undo log: the per-TU back
// writes no shared table the front must restore -- thunk signatures are
// re-inserted identically every TU, and the vtable structs are built by
// the front's table pass. The back's only per-TU tables (closure tables)
// are its own.

// The entry clears of cnProgramToAster (step 1, section 1.3 step 1):
// the per-program backend type registry. A bilingual project test can
// lower several independent test programs in one compiler process, so
// keeping entries from the previous program would make the built-in
// metadata structures look like duplicate user declarations. Skipped on
// a front hit, run before a front build and before the R6 fallback's
// full rebuild.
void cnClearRegistryEntryTables() {
    g_diagFile.clear();
    cnClearDiagLines();
    g_structs.clear();
    g_structIndex.clear();
    g_enums.clear();
    g_enumIndex.clear();
    g_enumConsts.clear();
    g_typeAlias.clear();
}

// Registry-sharing Q5 (b): serialize the built front so the daemon can
// keep it across build requests.
//
// Flow: the first worker that builds the front for a program key captures
// the 26 front tables into a byte blob (cnRegistryCapture, called right
// after a successful front build, before any per-TU back runs -- so the
// blob is exactly the front state, with no thunk signatures or other
// per-TU insertions in it) and sends it back to the daemon parent in the
// worker result payload as one `registry <key> <base64>` line. The parent
// stores the opaque bytes in DaemonState. On the next build request, after
// the no-change fast path misses and before forking the worker, the parent
// deserializes the blob into this process's tables
// (cnRegistryDeserialize) and the worker inherits them via fork; the
// driver's parent-build step then skips its own front build when the
// freshly computed key matches (restore hit) and only re-derives the one
// field the blob cannot carry (see below).
//
// Format ("ARSG"): magic 4 bytes, u32 format version (= 3), u32 string
// table count, the interned strings (u32 length + bytes each), then the
// body (26 sections in fixed order, each a u32 count + entries; every
// string in the body is a u32 index into the table), then a u64 FNV-1a
// checksum over everything before it. All integers are little-endian.
// The version tag is the format gate: an older/other blob is rejected.
// Deserialization validates magic, version, size bounds, the checksum,
// every count, every string index, every enum range and every bool byte,
// requires exact consumption of the body, and builds all tables in
// locals first -- the globals are only committed (move-assigned) once
// the whole blob parsed. Any failure returns false and leaves the
// globals untouched; the caller then drops the cache and clears the
// tables (fail-closed: the next build just rebuilds the front).
// Bounds (corrupt-blob defence, no allocation amplification): blob
// <= 64 MiB, every count <= 1,000,000, never reserve() from an untrusted
// count. The blob only ever travels worker -> parent through the local
// result pipe inside one machine and one binary (the daemon is killed
// on a binary change), so the version + checksum + structural checks are
// defence in depth, not a trust boundary.
//
// The one field NOT serialized is CnClassMethodInfo::parentConstructorArguments:
// it holds aster_cn::Expression AST nodes (recursive: children, closures,
// statements), which have no serializer. It is only non-empty for a
// constructor with an explicit `super(...)` / `父对象(...)` first
// statement, and it is read by the emit phase. On a restore hit the
// worker re-derives it from the live merged program
// (cnRegistryRederiveParentCtorArgs, same program the key was computed
// from, same extraction the front ran when the table was built); any
// inconsistency throws and the build falls back to a full front rebuild.
// hasExplicitParentConstructorCall IS serialized, so the re-derivation
// knows exactly which methods to refill (and skips the scan entirely
// when no constructor carries the flag).
//
// Not serialized (deliberately): g_diagFile/g_diagLinesPtr (per-TU
// diagnostic state, cleared on every cnProgramToAster call, hit path
// included), the closure tables and g_cnEmittedFieldAccesses (per-TU,
// excluded since step 1), methodReturns (the hit branch refills it from
// the restored tables), and the per-TU back's thunk signatures (the back
// re-inserts them identically every TU, as on an in-process hit).

// Q5 (b): FNV-1a 64-bit checksum for the registry blob (corruption
// detection only, not a trust boundary).
static uint64_t cnRegistryFnv1a(const char* data, size_t len) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<unsigned char>(data[i]);
        h *= 1099511628211ull;
    }
    return h;
}

// Q5 (b): strict base64 (standard alphabet, padded). Decode rejects any
// character outside the alphabet, bad padding, or a non-canonical tail.
std::string cnRegistryBase64Encode(const std::string& in) {
    static const char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        const uint32_t a = static_cast<unsigned char>(in[i]);
        const uint32_t b = i + 1 < in.size() ? static_cast<unsigned char>(in[i + 1]) : 0;
        const uint32_t c = i + 2 < in.size() ? static_cast<unsigned char>(in[i + 2]) : 0;
        out.push_back(kB64[(a >> 2) & 0x3F]);
        out.push_back(kB64[((a & 0x3) << 4) | ((b >> 4) & 0xF)]);
        out.push_back(i + 1 < in.size() ? kB64[((b & 0xF) << 2) | ((c >> 6) & 0x3)] : '=');
        out.push_back(i + 2 < in.size() ? kB64[c & 0x3F] : '=');
    }
    return out;
}
bool cnRegistryBase64Decode(const std::string& in, std::string& out) {
    if (in.empty() || in.size() % 4 != 0) return false;
    auto val = [](char ch) -> int {
        if (ch >= 'A' && ch <= 'Z') return ch - 'A';
        if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
        if (ch >= '0' && ch <= '9') return ch - '0' + 52;
        if (ch == '+') return 62;
        if (ch == '/') return 63;
        return -1;
    };
    out.clear();
    out.reserve((in.size() / 4) * 3);
    for (size_t i = 0; i < in.size(); i += 4) {
        const bool pad2 = in[i + 2] == '=';
        const bool pad3 = in[i + 3] == '=';
        if (in[i] == '=' || in[i + 1] == '=') return false;
        if (pad2 && !pad3) return false;
        if ((pad2 || pad3) && i + 4 != in.size()) return false;
        const int a = val(in[i]);
        const int b = val(in[i + 1]);
        const int c = pad2 ? 0 : val(in[i + 2]);
        const int d = pad3 ? 0 : val(in[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return false;
        out.push_back(static_cast<char>((a << 2) | (b >> 4)));
        if (!pad2) out.push_back(static_cast<char>(((b & 0xF) << 4) | (c >> 2)));
        if (!pad3) out.push_back(static_cast<char>(((c & 0x3) << 6) | d));
    }
    return true;
}

// Q5 (b): writer for the registry blob. Strings are interned: putStr
// records each distinct string once in `table` and writes its u32 index
// into `body`. finish() emits magic + version + table + body + checksum.
struct CnRegistryWriter {
    std::string body;
    std::map<std::string, uint32_t> intern;
    std::vector<std::string> table;
    void putU8(uint8_t v) { body.push_back(static_cast<char>(v)); }
    void putU32(uint32_t v) {
        body.push_back(static_cast<char>(v & 0xFF));
        body.push_back(static_cast<char>((v >> 8) & 0xFF));
        body.push_back(static_cast<char>((v >> 16) & 0xFF));
        body.push_back(static_cast<char>((v >> 24) & 0xFF));
    }
    void putU64(uint64_t v) {
        for (int i = 0; i < 8; ++i)
            body.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
    void putI32(int32_t v) { putU32(static_cast<uint32_t>(v)); }
    void putI64(int64_t v) { putU64(static_cast<uint64_t>(v)); }
    void putBool(bool v) { putU8(v ? 1 : 0); }
    void putStr(const std::string& s) {
        const auto found = intern.find(s);
        uint32_t idx = 0;
        if (found == intern.end()) {
            idx = static_cast<uint32_t>(table.size());
            intern.emplace(s, idx);
            table.push_back(s);
        } else {
            idx = found->second;
        }
        putU32(idx);
    }
    void putTy(const Ty& t) {
        putU8(static_cast<uint8_t>(t.k));
        putI32(t.sid);
        putBool(t.isString);
        putI32(t.ew);
        putU8(static_cast<uint8_t>(t.ekind));
        putI32(t.esid);
    }
    void putFuncSig(const FuncSig& s) {
        putU32(static_cast<uint32_t>(s.params.size()));
        for (const auto& p : s.params) putTy(p);
        putTy(s.ret);
    }
    void putDims(const std::vector<uint32_t>& dims) {
        putU32(static_cast<uint32_t>(dims.size()));
        for (uint32_t d : dims) putU32(d);
    }
    void putMethodInfo(const CnClassMethodInfo& info) {
        putStr(info.functionName);
        putI32(info.ownerClassId);
        putTy(info.returnType);
        putU32(static_cast<uint32_t>(info.parameterTypes.size()));
        for (const auto& t : info.parameterTypes) putTy(t);
        putU32(static_cast<uint32_t>(info.parameterNames.size()));
        for (const auto& n : info.parameterNames) putStr(n);
        putU32(static_cast<uint32_t>(info.parameterDims.size()));
        for (const auto& d : info.parameterDims) putDims(d);
        putU32(static_cast<uint32_t>(info.parameterFuncSigs.size()));
        for (const auto& s : info.parameterFuncSigs) putFuncSig(s);
        putU32(static_cast<uint32_t>(info.parameterIsFunc.size()));
        for (bool b : info.parameterIsFunc) putBool(b);
        // parentConstructorArguments: NOT serialized (AST nodes; see the
        // block comment above). Re-derived on a restore hit.
        putI32(info.visibility);
        putBool(info.isStatic);
        putBool(info.isConstructor);
        putBool(info.hasExplicitParentConstructorCall);
        putBool(info.isOverride);
        putStr(info.sourceFile);
        putBool(info.returnIsFunc);
        putFuncSig(info.returnFuncSig);
    }
    void putStaticFieldInfo(const CnStaticClassFieldInfo& info) {
        putTy(info.type);
        putU32(info.arrayLength);
        putBool(info.isFunc);
        putFuncSig(info.funcSig);
        putI32(info.ownerClassId);
        putI32(info.visibility);
        putBool(info.isString);
        putStr(info.globalName);
        putStr(info.sourceFile);
    }
    void putFuncSignature(const CnFunctionSignature& sig) {
        putTy(sig.returnType);
        putU32(static_cast<uint32_t>(sig.parameterTypes.size()));
        for (const auto& t : sig.parameterTypes) putTy(t);
        putU32(static_cast<uint32_t>(sig.parameterDims.size()));
        for (const auto& d : sig.parameterDims) putDims(d);
        putU32(static_cast<uint32_t>(sig.parameterFuncSigs.size()));
        for (const auto& s : sig.parameterFuncSigs) putFuncSig(s);
        putU32(static_cast<uint32_t>(sig.parameterIsFunc.size()));
        for (bool b : sig.parameterIsFunc) putBool(b);
        putBool(sig.returnIsFunc);
        putFuncSig(sig.returnFuncSig);
    }
    std::string finish() {
        std::string out;
        out += "ARSG";
        auto put32 = [&](uint32_t v) {
            out.push_back(static_cast<char>(v & 0xFF));
            out.push_back(static_cast<char>((v >> 8) & 0xFF));
            out.push_back(static_cast<char>((v >> 16) & 0xFF));
            out.push_back(static_cast<char>((v >> 24) & 0xFF));
        };
        // v0.23.82-dev [fc]: format version 3 — the structs section now
        // carries each field's return signature (returnIsFunc +
        // returnFuncSig) and the typeAlias section each alias's, so a
        // daemon-front restore keeps what the [fc] check reads. A v2 blob
        // is refused here and rebuilt through the recovery path, exactly
        // as v1 was refused when [r1c] bumped the version to 2.
        // v0.23.82-dev [fv-init] (A): format version 4 — the structs
        // section carries each field's second-order return signature
        // (returnReturnIsFunc + returnReturnFuncSig) beside the first,
        // so a restore keeps what the FieldCall arm of
        // returnFuncSigOfExpr reads. A v3 blob is refused the same way.
        put32(4);  // format version
        put32(static_cast<uint32_t>(table.size()));
        for (const auto& s : table) {
            put32(static_cast<uint32_t>(s.size()));
            out += s;
        }
        out += body;
        const uint64_t sum = cnRegistryFnv1a(out.data(), out.size());
        for (int i = 0; i < 8; ++i)
            out.push_back(static_cast<char>((sum >> (8 * i)) & 0xFF));
        return out;
    }
};

// Q5 (b): serialize the 26 front tables, in fixed section order:
// structs, structIndex, enums, enumIndex, enumConsts, typeAlias,
// reservedSourceNames, interfaceNames, interfaceMethods, interfaceIndex,
// interfaceVtableIndex, interfaceTableGlobals, interfaceMethodOrder,
// interfaceBase, classIndex, classBase, classInterface, classMethods,
// classStaticFields, classVtableIndex, classVtableGlobals,
// topLevelMethods, topLevelGlobals, functionSignatures,
// externalMethodNames, externalGlobalNames.
static std::string cnRegistrySerialize() {
    CnRegistryWriter w;
    w.putU32(static_cast<uint32_t>(g_structs.size()));
    for (const auto& s : g_structs) {
        w.putStr(s.name);
        w.putU32(s.size);
        w.putU32(s.align);
        w.putBool(s.isUnion);
        w.putU32(static_cast<uint32_t>(s.fields.size()));
        for (const auto& f : s.fields) {
            w.putStr(f.name);
            w.putTy(f.ty);
            w.putU32(f.offset);
            w.putU32(f.len);
            w.putDims(f.dims);
            w.putFuncSig(f.funcSig);
            w.putBool(f.isFunc);
            w.putBool(f.isString);
            w.putI32(f.cnVisibility);
            w.putI32(f.cnOwnerClassId);
            w.putStr(f.cnSourceFile);
            // v0.23.82-dev [fc]: the field's return signature, beside its
            // own call signature.
            w.putBool(f.returnIsFunc);
            w.putFuncSig(f.returnFuncSig);
            // v0.23.82-dev [fv-init] (A): and the second-order one, so a
            // daemon-front restore keeps what the FieldCall arm of
            // returnFuncSigOfExpr reads.
            w.putBool(f.returnReturnIsFunc);
            w.putFuncSig(f.returnReturnFuncSig);
        }
    }
    w.putU32(static_cast<uint32_t>(g_structIndex.size()));
    for (const auto& e : g_structIndex) { w.putStr(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_enums.size()));
    for (const auto& e : g_enums) {
        w.putStr(e.name);
        w.putU32(static_cast<uint32_t>(e.consts.size()));
        for (const auto& c : e.consts) { w.putStr(c.name); w.putI64(c.value); }
    }
    w.putU32(static_cast<uint32_t>(g_enumIndex.size()));
    for (const auto& e : g_enumIndex) { w.putStr(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_enumConsts.size()));
    for (const auto& e : g_enumConsts) { w.putStr(e.first); w.putI64(e.second); }
    w.putU32(static_cast<uint32_t>(g_typeAlias.size()));
    for (const auto& e : g_typeAlias) {
        w.putStr(e.first);
        w.putTy(e.second.ty);
        w.putBool(e.second.isFunc);
        w.putFuncSig(e.second.sig);
        // v0.23.82-dev [fc]: the alias's return signature.
        w.putBool(e.second.returnIsFunc);
        w.putFuncSig(e.second.returnFuncSig);
    }
    w.putU32(static_cast<uint32_t>(g_cnReservedSourceNames.size()));
    for (const auto& s : g_cnReservedSourceNames) w.putStr(s);
    w.putU32(static_cast<uint32_t>(g_cnInterfaceNames.size()));
    for (const auto& s : g_cnInterfaceNames) w.putStr(s);
    w.putU32(static_cast<uint32_t>(g_cnInterfaceMethods.size()));
    for (const auto& e : g_cnInterfaceMethods) {
        w.putStr(e.first);
        w.putU32(static_cast<uint32_t>(e.second.size()));
        for (const auto& m : e.second) { w.putStr(m.first); w.putMethodInfo(m.second); }
    }
    w.putU32(static_cast<uint32_t>(g_cnInterfaceIndex.size()));
    for (const auto& e : g_cnInterfaceIndex) { w.putStr(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnInterfaceVtableIndex.size()));
    for (const auto& e : g_cnInterfaceVtableIndex) { w.putStr(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnInterfaceTableGlobals.size()));
    for (const auto& e : g_cnInterfaceTableGlobals) {
        w.putI32(e.first.first);
        w.putStr(e.first.second);
        w.putStr(e.second);
    }
    w.putU32(static_cast<uint32_t>(g_cnInterfaceMethodOrder.size()));
    for (const auto& e : g_cnInterfaceMethodOrder) {
        w.putStr(e.first);
        w.putU32(static_cast<uint32_t>(e.second.size()));
        for (const auto& n : e.second) w.putStr(n);
    }
    w.putU32(static_cast<uint32_t>(g_cnInterfaceBase.size()));
    for (const auto& e : g_cnInterfaceBase) { w.putStr(e.first); w.putStr(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnClassIndex.size()));
    for (const auto& e : g_cnClassIndex) { w.putStr(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnClassBase.size()));
    for (const auto& e : g_cnClassBase) { w.putI32(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnClassInterface.size()));
    for (const auto& e : g_cnClassInterface) { w.putI32(e.first); w.putStr(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnClassMethods.size()));
    for (const auto& e : g_cnClassMethods) {
        w.putI32(e.first);
        w.putU32(static_cast<uint32_t>(e.second.size()));
        for (const auto& m : e.second) { w.putStr(m.first); w.putMethodInfo(m.second); }
    }
    w.putU32(static_cast<uint32_t>(g_cnClassStaticFields.size()));
    for (const auto& e : g_cnClassStaticFields) {
        w.putI32(e.first);
        w.putU32(static_cast<uint32_t>(e.second.size()));
        for (const auto& f : e.second) { w.putStr(f.first); w.putStaticFieldInfo(f.second); }
    }
    w.putU32(static_cast<uint32_t>(g_cnClassVtableIndex.size()));
    for (const auto& e : g_cnClassVtableIndex) { w.putI32(e.first); w.putI32(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnClassVtableGlobals.size()));
    for (const auto& e : g_cnClassVtableGlobals) { w.putI32(e.first); w.putStr(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnTopLevelMethods.size()));
    for (const auto& e : g_cnTopLevelMethods) {
        w.putStr(e.first);
        w.putI32(e.second.visibility);
        w.putStr(e.second.sourceFile ? *e.second.sourceFile : std::string());
    }
    w.putU32(static_cast<uint32_t>(g_cnTopLevelGlobals.size()));
    for (const auto& e : g_cnTopLevelGlobals) {
        w.putStr(e.first);
        w.putI32(e.second.visibility);
        w.putStr(e.second.sourceFile ? *e.second.sourceFile : std::string());
    }
    w.putU32(static_cast<uint32_t>(g_cnFunctionSignatures.size()));
    for (const auto& e : g_cnFunctionSignatures) {
        w.putStr(e.first);
        w.putFuncSignature(e.second);
    }
    w.putU32(static_cast<uint32_t>(g_cnExternalMethodNames.size()));
    for (const auto& e : g_cnExternalMethodNames) { w.putStr(e.first); w.putStr(e.second); }
    w.putU32(static_cast<uint32_t>(g_cnExternalGlobalNames.size()));
    for (const auto& e : g_cnExternalGlobalNames) { w.putStr(e.first); w.putStr(e.second); }
    return w.finish();
}

// Q5 (b): bounds-checked reader over a registry blob body. Every get
// returns false on overrun or on an out-of-range value; nothing here
// allocates from an untrusted count.
struct CnRegistryReader {
    const char* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    const std::vector<std::string>* strings = nullptr;
    // Interned shared_ptr rebuild: one shared string object per distinct
    // table index, so restored TopLevel infos share pointers exactly the
    // way the front's internedSourceFiles built them.
    std::map<uint32_t, std::shared_ptr<const std::string>> sharedFiles;
    bool getU8(uint8_t& v) {
        if (pos + 1 > size) return false;
        v = static_cast<uint8_t>(data[pos++]);
        return true;
    }
    bool getU32(uint32_t& v) {
        if (pos + 4 > size) return false;
        v = static_cast<uint32_t>(static_cast<unsigned char>(data[pos])) |
            (static_cast<uint32_t>(static_cast<unsigned char>(data[pos + 1])) << 8) |
            (static_cast<uint32_t>(static_cast<unsigned char>(data[pos + 2])) << 16) |
            (static_cast<uint32_t>(static_cast<unsigned char>(data[pos + 3])) << 24);
        pos += 4;
        return true;
    }
    bool getU64(uint64_t& v) {
        if (pos + 8 > size) return false;
        v = 0;
        for (int i = 0; i < 8; ++i)
            v |= static_cast<uint64_t>(static_cast<unsigned char>(data[pos + i])) << (8 * i);
        pos += 8;
        return true;
    }
    bool getI32(int32_t& v) {
        uint32_t u = 0;
        if (!getU32(u)) return false;
        v = static_cast<int32_t>(u);
        return true;
    }
    bool getI64(int64_t& v) {
        uint64_t u = 0;
        if (!getU64(u)) return false;
        v = static_cast<int64_t>(u);
        return true;
    }
    bool getBool(bool& v) {
        uint8_t b = 0;
        if (!getU8(b)) return false;
        if (b > 1) return false;
        v = b != 0;
        return true;
    }
    bool getCount(uint32_t& v) {
        if (!getU32(v)) return false;
        return v <= 1000000;
    }
    bool getStr(std::string& v) {
        uint32_t idx = 0;
        if (!getU32(idx)) return false;
        if (idx >= strings->size()) return false;
        v = (*strings)[idx];
        return true;
    }
    bool getSharedStr(std::shared_ptr<const std::string>& v) {
        uint32_t idx = 0;
        if (!getU32(idx)) return false;
        if (idx >= strings->size()) return false;
        const auto found = sharedFiles.find(idx);
        if (found != sharedFiles.end()) {
            v = found->second;
            return true;
        }
        auto shared = std::make_shared<const std::string>((*strings)[idx]);
        sharedFiles.emplace(idx, shared);
        v = shared;
        return true;
    }
    bool getTy(Ty& t) {
        uint8_t k = 0;
        if (!getU8(k)) return false;
        if (k >= 16) return false;  // Ty::Kind has 16 values
        t.k = static_cast<Ty::Kind>(k);
        if (!getI32(t.sid)) return false;
        if (!getBool(t.isString)) return false;
        if (!getI32(t.ew)) return false;
        uint8_t ek = 0;
        if (!getU8(ek)) return false;
        if (ek >= 16) return false;
        t.ekind = static_cast<Ty::Kind>(ek);
        if (!getI32(t.esid)) return false;
        return true;
    }
    bool getFuncSig(FuncSig& s) {
        uint32_t n = 0;
        if (!getCount(n)) return false;
        s.params.clear();
        for (uint32_t i = 0; i < n; ++i) {
            Ty t;
            if (!getTy(t)) return false;
            s.params.push_back(t);
        }
        if (!getTy(s.ret)) return false;
        return true;
    }
    bool getDims(std::vector<uint32_t>& dims) {
        uint32_t n = 0;
        if (!getCount(n)) return false;
        dims.clear();
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t d = 0;
            if (!getU32(d)) return false;
            dims.push_back(d);
        }
        return true;
    }
    bool getMethodInfo(CnClassMethodInfo& info) {
        if (!getStr(info.functionName)) return false;
        if (!getI32(info.ownerClassId)) return false;
        if (!getTy(info.returnType)) return false;
        uint32_t n = 0;
        if (!getCount(n)) return false;
        info.parameterTypes.clear();
        for (uint32_t i = 0; i < n; ++i) {
            Ty t;
            if (!getTy(t)) return false;
            info.parameterTypes.push_back(t);
        }
        if (!getCount(n)) return false;
        info.parameterNames.clear();
        for (uint32_t i = 0; i < n; ++i) {
            std::string s;
            if (!getStr(s)) return false;
            info.parameterNames.push_back(s);
        }
        if (!getCount(n)) return false;
        info.parameterDims.clear();
        for (uint32_t i = 0; i < n; ++i) {
            std::vector<uint32_t> d;
            if (!getDims(d)) return false;
            info.parameterDims.push_back(std::move(d));
        }
        if (!getCount(n)) return false;
        info.parameterFuncSigs.clear();
        for (uint32_t i = 0; i < n; ++i) {
            FuncSig s;
            if (!getFuncSig(s)) return false;
            info.parameterFuncSigs.push_back(s);
        }
        if (!getCount(n)) return false;
        info.parameterIsFunc.clear();
        for (uint32_t i = 0; i < n; ++i) {
            bool b = false;
            if (!getBool(b)) return false;
            info.parameterIsFunc.push_back(b);
        }
        // parentConstructorArguments stays empty here; re-derived by the
        // worker on a restore hit (cnRegistryRederiveParentCtorArgs).
        info.parentConstructorArguments.clear();
        if (!getI32(info.visibility)) return false;
        if (!getBool(info.isStatic)) return false;
        if (!getBool(info.isConstructor)) return false;
        if (!getBool(info.hasExplicitParentConstructorCall)) return false;
        if (!getBool(info.isOverride)) return false;
        if (!getStr(info.sourceFile)) return false;
        if (!getBool(info.returnIsFunc)) return false;
        if (!getFuncSig(info.returnFuncSig)) return false;
        return true;
    }
    bool getStaticFieldInfo(CnStaticClassFieldInfo& info) {
        if (!getTy(info.type)) return false;
        if (!getU32(info.arrayLength)) return false;
        if (!getBool(info.isFunc)) return false;
        if (!getFuncSig(info.funcSig)) return false;
        if (!getI32(info.ownerClassId)) return false;
        if (!getI32(info.visibility)) return false;
        if (!getBool(info.isString)) return false;
        if (!getStr(info.globalName)) return false;
        if (!getStr(info.sourceFile)) return false;
        return true;
    }
    bool getFuncSignature(CnFunctionSignature& sig) {
        if (!getTy(sig.returnType)) return false;
        uint32_t n = 0;
        if (!getCount(n)) return false;
        sig.parameterTypes.clear();
        for (uint32_t i = 0; i < n; ++i) {
            Ty t;
            if (!getTy(t)) return false;
            sig.parameterTypes.push_back(t);
        }
        if (!getCount(n)) return false;
        sig.parameterDims.clear();
        for (uint32_t i = 0; i < n; ++i) {
            std::vector<uint32_t> d;
            if (!getDims(d)) return false;
            sig.parameterDims.push_back(std::move(d));
        }
        if (!getCount(n)) return false;
        sig.parameterFuncSigs.clear();
        for (uint32_t i = 0; i < n; ++i) {
            FuncSig s;
            if (!getFuncSig(s)) return false;
            sig.parameterFuncSigs.push_back(s);
        }
        if (!getCount(n)) return false;
        sig.parameterIsFunc.clear();
        for (uint32_t i = 0; i < n; ++i) {
            bool b = false;
            if (!getBool(b)) return false;
            sig.parameterIsFunc.push_back(b);
        }
        if (!getBool(sig.returnIsFunc)) return false;
        if (!getFuncSig(sig.returnFuncSig)) return false;
        return true;
    }
};

// Q5 (b): header-only check for a received blob (magic, version, size,
// checksum). The full structural parse happens in cnRegistryDeserialize.
bool cnRegistryBlobHeaderOk(const std::string& blob) {
    if (blob.size() < 16 || blob.size() > (64u << 20)) return false;
    if (blob.compare(0, 4, "ARSG") != 0) return false;
    const uint32_t version = static_cast<uint32_t>(static_cast<unsigned char>(blob[4])) |
        (static_cast<uint32_t>(static_cast<unsigned char>(blob[5])) << 8) |
        (static_cast<uint32_t>(static_cast<unsigned char>(blob[6])) << 16) |
        (static_cast<uint32_t>(static_cast<unsigned char>(blob[7])) << 24);
    if (version != 4) return false;
    uint64_t stored = 0;
    const size_t n = blob.size();
    for (int i = 0; i < 8; ++i)
        stored |= static_cast<uint64_t>(static_cast<unsigned char>(blob[n - 8 + i])) << (8 * i);
    return cnRegistryFnv1a(blob.data(), n - 8) == stored;
}

// Q5 (b): deserialize `blob` (built for `key`) into the 26 front tables.
// All tables are built in locals and only committed on a complete,
// exact-consumption parse; any failure returns false with the globals
// untouched. Never throws on corrupt input (only bad_alloc can escape,
// which is fatal anywhere).
bool cnRegistryDeserialize(const std::string& blob, const std::string& key) {
    if (!cnRegistryBlobHeaderOk(blob)) return false;
    size_t pos = 8;  // past magic + version
    auto getU32At = [&](uint32_t& v) -> bool {
        if (pos + 4 > blob.size() - 8) return false;
        v = static_cast<uint32_t>(static_cast<unsigned char>(blob[pos])) |
            (static_cast<uint32_t>(static_cast<unsigned char>(blob[pos + 1])) << 8) |
            (static_cast<uint32_t>(static_cast<unsigned char>(blob[pos + 2])) << 16) |
            (static_cast<uint32_t>(static_cast<unsigned char>(blob[pos + 3])) << 24);
        pos += 4;
        return true;
    };
    uint32_t stringCount = 0;
    if (!getU32At(stringCount) || stringCount > 1000000) return false;
    std::vector<std::string> strings;
    for (uint32_t i = 0; i < stringCount; ++i) {
        uint32_t len = 0;
        if (!getU32At(len)) return false;
        if (len > blob.size() - 8 - pos) return false;
        strings.emplace_back(blob.data() + pos, len);
        pos += len;
    }
    CnRegistryReader r;
    r.data = blob.data() + pos;
    r.size = blob.size() - 8 - pos;
    r.pos = 0;
    r.strings = &strings;
    // Locals: committed only after the whole body parses.
    std::vector<StructDef> structs;
    std::map<std::string, int> structIndex;
    std::vector<EnumDef> enums;
    std::map<std::string, int> enumIndex;
    std::map<std::string, int64_t> enumConsts;
    std::map<std::string, TypeAlias> typeAlias;
    std::set<std::string> reservedSourceNames;
    std::set<std::string> interfaceNames;
    std::map<std::string, std::map<std::string, CnClassMethodInfo>> interfaceMethods;
    std::map<std::string, int> interfaceIndex;
    std::map<std::string, int> interfaceVtableIndex;
    std::map<std::pair<int, std::string>, std::string> interfaceTableGlobals;
    std::map<std::string, std::vector<std::string>> interfaceMethodOrder;
    std::map<std::string, std::string> interfaceBase;
    std::map<std::string, int> classIndex;
    std::map<int, int> classBase;
    std::map<int, std::string> classInterface;
    std::map<int, std::map<std::string, CnClassMethodInfo>> classMethods;
    std::map<int, std::map<std::string, CnStaticClassFieldInfo>> classStaticFields;
    std::map<int, int> classVtableIndex;
    std::map<int, std::string> classVtableGlobals;
    std::map<std::string, CnTopLevelMethodInfo> topLevelMethods;
    std::map<std::string, CnTopLevelGlobalInfo> topLevelGlobals;
    std::map<std::string, CnFunctionSignature> functionSignatures;
    std::map<std::string, std::string> externalMethodNames;
    std::map<std::string, std::string> externalGlobalNames;
    uint32_t n = 0;
    auto readCount = [&]() -> bool { return r.getCount(n); };
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        StructDef s;
        if (!r.getStr(s.name)) return false;
        if (!r.getU32(s.size)) return false;
        if (!r.getU32(s.align)) return false;
        if (!r.getBool(s.isUnion)) return false;
        uint32_t nf = 0;
        if (!r.getCount(nf)) return false;
        for (uint32_t j = 0; j < nf; ++j) {
            StructField f;
            if (!r.getStr(f.name)) return false;
            if (!r.getTy(f.ty)) return false;
            if (!r.getU32(f.offset)) return false;
            if (!r.getU32(f.len)) return false;
            if (!r.getDims(f.dims)) return false;
            if (!r.getFuncSig(f.funcSig)) return false;
            if (!r.getBool(f.isFunc)) return false;
            if (!r.getBool(f.isString)) return false;
            if (!r.getI32(f.cnVisibility)) return false;
            if (!r.getI32(f.cnOwnerClassId)) return false;
            if (!r.getStr(f.cnSourceFile)) return false;
            if (!r.getBool(f.returnIsFunc)) return false;
            if (!r.getFuncSig(f.returnFuncSig)) return false;
            // v0.23.82-dev [fv-init] (A): the field's second-order return
            // signature, beside the first.
            if (!r.getBool(f.returnReturnIsFunc)) return false;
            if (!r.getFuncSig(f.returnReturnFuncSig)) return false;
            s.fields.push_back(std::move(f));
        }
        structs.push_back(std::move(s));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        int32_t v = 0;
        if (!r.getStr(k) || !r.getI32(v)) return false;
        structIndex.emplace(std::move(k), v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        EnumDef e;
        if (!r.getStr(e.name)) return false;
        uint32_t nc = 0;
        if (!r.getCount(nc)) return false;
        for (uint32_t j = 0; j < nc; ++j) {
            EnumConst c;
            if (!r.getStr(c.name)) return false;
            if (!r.getI64(c.value)) return false;
            e.consts.push_back(std::move(c));
        }
        enums.push_back(std::move(e));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        int32_t v = 0;
        if (!r.getStr(k) || !r.getI32(v)) return false;
        enumIndex.emplace(std::move(k), v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        int64_t v = 0;
        if (!r.getStr(k) || !r.getI64(v)) return false;
        enumConsts.emplace(std::move(k), v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        TypeAlias a;
        if (!r.getStr(k)) return false;
        if (!r.getTy(a.ty)) return false;
        if (!r.getBool(a.isFunc)) return false;
        if (!r.getFuncSig(a.sig)) return false;
        if (!r.getBool(a.returnIsFunc)) return false;
        if (!r.getFuncSig(a.returnFuncSig)) return false;
        typeAlias.emplace(std::move(k), std::move(a));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string s;
        if (!r.getStr(s)) return false;
        reservedSourceNames.insert(std::move(s));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string s;
        if (!r.getStr(s)) return false;
        interfaceNames.insert(std::move(s));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        if (!r.getStr(k)) return false;
        uint32_t nm = 0;
        if (!r.getCount(nm)) return false;
        std::map<std::string, CnClassMethodInfo> inner;
        for (uint32_t j = 0; j < nm; ++j) {
            std::string mk;
            CnClassMethodInfo info;
            if (!r.getStr(mk)) return false;
            if (!r.getMethodInfo(info)) return false;
            inner.emplace(std::move(mk), std::move(info));
        }
        interfaceMethods.emplace(std::move(k), std::move(inner));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        int32_t v = 0;
        if (!r.getStr(k) || !r.getI32(v)) return false;
        interfaceIndex.emplace(std::move(k), v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        int32_t v = 0;
        if (!r.getStr(k) || !r.getI32(v)) return false;
        interfaceVtableIndex.emplace(std::move(k), v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t a = 0;
        std::string b, v;
        if (!r.getI32(a) || !r.getStr(b) || !r.getStr(v)) return false;
        interfaceTableGlobals.emplace(std::make_pair(a, std::move(b)), std::move(v));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        if (!r.getStr(k)) return false;
        uint32_t nm = 0;
        if (!r.getCount(nm)) return false;
        std::vector<std::string> order;
        for (uint32_t j = 0; j < nm; ++j) {
            std::string s;
            if (!r.getStr(s)) return false;
            order.push_back(std::move(s));
        }
        interfaceMethodOrder.emplace(std::move(k), std::move(order));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k, v;
        if (!r.getStr(k) || !r.getStr(v)) return false;
        interfaceBase.emplace(std::move(k), std::move(v));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        int32_t v = 0;
        if (!r.getStr(k) || !r.getI32(v)) return false;
        classIndex.emplace(std::move(k), v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t k = 0, v = 0;
        if (!r.getI32(k) || !r.getI32(v)) return false;
        classBase.emplace(k, v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t k = 0;
        std::string v;
        if (!r.getI32(k) || !r.getStr(v)) return false;
        classInterface.emplace(k, std::move(v));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t k = 0;
        if (!r.getI32(k)) return false;
        uint32_t nm = 0;
        if (!r.getCount(nm)) return false;
        std::map<std::string, CnClassMethodInfo> inner;
        for (uint32_t j = 0; j < nm; ++j) {
            std::string mk;
            CnClassMethodInfo info;
            if (!r.getStr(mk)) return false;
            if (!r.getMethodInfo(info)) return false;
            inner.emplace(std::move(mk), std::move(info));
        }
        classMethods.emplace(k, std::move(inner));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t k = 0;
        if (!r.getI32(k)) return false;
        uint32_t nf = 0;
        if (!r.getCount(nf)) return false;
        std::map<std::string, CnStaticClassFieldInfo> inner;
        for (uint32_t j = 0; j < nf; ++j) {
            std::string fk;
            CnStaticClassFieldInfo info;
            if (!r.getStr(fk)) return false;
            if (!r.getStaticFieldInfo(info)) return false;
            inner.emplace(std::move(fk), std::move(info));
        }
        classStaticFields.emplace(k, std::move(inner));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t k = 0, v = 0;
        if (!r.getI32(k) || !r.getI32(v)) return false;
        classVtableIndex.emplace(k, v);
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        int32_t k = 0;
        std::string v;
        if (!r.getI32(k) || !r.getStr(v)) return false;
        classVtableGlobals.emplace(k, std::move(v));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        CnTopLevelMethodInfo info;
        if (!r.getStr(k)) return false;
        if (!r.getI32(info.visibility)) return false;
        if (!r.getSharedStr(info.sourceFile)) return false;
        topLevelMethods.emplace(std::move(k), std::move(info));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        CnTopLevelGlobalInfo info;
        if (!r.getStr(k)) return false;
        if (!r.getI32(info.visibility)) return false;
        if (!r.getSharedStr(info.sourceFile)) return false;
        topLevelGlobals.emplace(std::move(k), std::move(info));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k;
        CnFunctionSignature sig;
        if (!r.getStr(k)) return false;
        if (!r.getFuncSignature(sig)) return false;
        functionSignatures.emplace(std::move(k), std::move(sig));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k, v;
        if (!r.getStr(k) || !r.getStr(v)) return false;
        externalMethodNames.emplace(std::move(k), std::move(v));
    }
    if (!readCount()) return false;
    for (uint32_t i = 0; i < n; ++i) {
        std::string k, v;
        if (!r.getStr(k) || !r.getStr(v)) return false;
        externalGlobalNames.emplace(std::move(k), std::move(v));
    }
    if (r.pos != r.size) return false;  // exact consumption: no trailing bytes
    // Commit: move-assign every table, then mark the shared front built.
    g_structs = std::move(structs);
    g_structIndex = std::move(structIndex);
    g_enums = std::move(enums);
    g_enumIndex = std::move(enumIndex);
    g_enumConsts = std::move(enumConsts);
    g_typeAlias = std::move(typeAlias);
    g_cnReservedSourceNames = std::move(reservedSourceNames);
    g_cnInterfaceNames = std::move(interfaceNames);
    g_cnInterfaceMethods = std::move(interfaceMethods);
    g_cnInterfaceIndex = std::move(interfaceIndex);
    g_cnInterfaceVtableIndex = std::move(interfaceVtableIndex);
    g_cnInterfaceTableGlobals = std::move(interfaceTableGlobals);
    g_cnInterfaceMethodOrder = std::move(interfaceMethodOrder);
    g_cnInterfaceBase = std::move(interfaceBase);
    g_cnClassIndex = std::move(classIndex);
    g_cnClassBase = std::move(classBase);
    g_cnClassInterface = std::move(classInterface);
    g_cnClassMethods = std::move(classMethods);
    g_cnClassStaticFields = std::move(classStaticFields);
    g_cnClassVtableIndex = std::move(classVtableIndex);
    g_cnClassVtableGlobals = std::move(classVtableGlobals);
    g_cnTopLevelMethods = std::move(topLevelMethods);
    g_cnTopLevelGlobals = std::move(topLevelGlobals);
    g_cnFunctionSignatures = std::move(functionSignatures);
    g_cnExternalMethodNames = std::move(externalMethodNames);
    g_cnExternalGlobalNames = std::move(externalGlobalNames);
    g_cnSharedRegistry.built = true;
    g_cnSharedRegistry.key = key;
    return true;
}

// Q5 (b): clear every front table (entry tables + the 16 front clears +
// the register-function tables). Used when a cached blob fails to
// deserialize, so no stale table can survive in the daemon parent.
void cnRegistryClearAllTables() {
    cnClearRegistryEntryTables();
    g_cnReservedSourceNames.clear();
    g_cnInterfaceNames.clear();
    g_cnInterfaceMethods.clear();
    g_cnInterfaceIndex.clear();
    g_cnInterfaceVtableIndex.clear();
    g_cnInterfaceTableGlobals.clear();
    g_cnInterfaceMethodOrder.clear();
    g_cnInterfaceBase.clear();
    g_cnClassIndex.clear();
    g_cnClassBase.clear();
    g_cnClassInterface.clear();
    g_cnClassMethods.clear();
    g_cnClassStaticFields.clear();
    g_cnClassVtableIndex.clear();
    g_cnClassVtableGlobals.clear();
    g_cnTopLevelMethods.clear();
    g_cnTopLevelGlobals.clear();
    g_cnFunctionSignatures.clear();
    g_cnExternalMethodNames.clear();
    g_cnExternalGlobalNames.clear();
}

// Q5 (b): the blob a worker built for its program key, held in this
// process until the worker result payload is framed. Captured right
// after a successful front build, before any per-TU back runs, so it is
// exactly the front state. Only the process that built the front ever
// has it present: the daemon parent never captures (it never builds),
// and a restore-hit worker never captures (it built nothing).

void cnRegistryCapture() {
    if (!g_cnSharedRegistry.built || g_cnSharedRegistry.key.empty()) return;
    g_cnRegistryCache.present = true;
    g_cnRegistryCache.key = g_cnSharedRegistry.key;
    g_cnRegistryCache.blob = cnRegistrySerialize();
}

// Q5 (b): re-derive parentConstructorArguments for restored class
// methods from the live merged program. Only constructors whose
// serialized flag is set are touched; when no method carries the flag
// the scan is a no-op walk. Any inconsistency (missing class/method, a
// flag set but no call found, empty arguments) throws Error and the
// caller falls back to a full front rebuild -- the blob is never
// trusted over the program.
void cnRegistryRederiveParentCtorArgs(const aster_cn::Program& program) {
    for (const auto& declaration : program.classes) {
        const auto sidIt = g_cnClassIndex.find(declaration.name);
        if (sidIt == g_cnClassIndex.end())
            throw Error("internal compiler error: registry restore: class not in restored table");
        const auto methodsIt = g_cnClassMethods.find(sidIt->second);
        if (methodsIt == g_cnClassMethods.end()) continue;
        for (const auto& method : declaration.methods) {
            const auto infoIt = methodsIt->second.find(method.name);
            if (infoIt == methodsIt->second.end())
                throw Error("internal compiler error: registry restore: method not in restored table");
            if (!infoIt->second.hasExplicitParentConstructorCall) continue;
            if (!cnExtractParentConstructorCall(method, infoIt->second) ||
                infoIt->second.parentConstructorArguments.empty())
                throw Error("internal compiler error: registry restore: parent constructor arguments missing");
        }
    }
}

// Registry-sharing step 2 (full): the effective (most-derived,
// non-static, non-constructor) methods of a class, in vtable slot order:
// the class chain from the root base down, each method overriding the
// same-named one from a less-derived class. Shared by the vtable table
// pass (front) and the thunk pass (per TU): both must see the same slot
// order, so the computation lives in exactly one place. The pointers
// point into g_cnClassMethods, whose nodes are stable once the front is
// built (and, in the full per-TU path, for the rest of this call).
static std::vector<std::pair<std::string, const CnClassMethodInfo*>> cnClassVtableEffectiveMethods(
    int classSid) {
    std::vector<int> classChain;
    for (int current = classSid;;) {
        classChain.push_back(current);
        const auto base = g_cnClassBase.find(current);
        if (base == g_cnClassBase.end()) break;
        current = base->second;
    }
    std::reverse(classChain.begin(), classChain.end());
    std::vector<std::pair<std::string, const CnClassMethodInfo*>> effective;
    for (const int current : classChain) {
        const auto methods = g_cnClassMethods.find(current);
        if (methods != g_cnClassMethods.end()) {
            for (const auto& entry : methods->second) {
                if (entry.second.isStatic || entry.second.isConstructor) continue;
                const auto existing = std::find_if(effective.begin(), effective.end(),
                    [&](const auto& candidate) { return candidate.first == entry.first; });
                if (existing == effective.end())
                    effective.emplace_back(entry.first, &entry.second);
                else
                    existing->second = &entry.second;
            }
        }
    }
    return effective;
}

// Registry-sharing step 2 (full): the SHARED TABLE HALVES of the two
// vtable loops (decision doc section 1.3 step 12): build the vtable
// structs (class tables and interface tables), lay them out, push them
// into g_structs, and record their indices and global names. Runs once
// per program key, in the front. The thunk halves stay per TU in
// cnBuildRegistryBack: thunk Functions are move-only and are emitted
// into the owning TU's vectors, so they cannot be built once and copied.
// The thunk pass re-derives each table's sid from the shared tables
// (g_cnClassVtableIndex for classes; g_structIndex by table type name
// for interfaces, whose index is last-wins across classes).
static void cnBuildRegistryVtableTables(const aster_cn::Program& program) {
    // Every class object carries one pointer to the table for its most-derived
    // class.  Table entries use a raw receiver pointer, so one thunk per class
    // and method can cast that pointer to the implementation owner and make the
    // ordinary typed method call.  This keeps the class method ABI unchanged.
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int classSid = g_cnClassIndex.at(declaration.name);
        const std::vector<std::pair<std::string, const CnClassMethodInfo*>> effective =
            cnClassVtableEffectiveMethods(classSid);
        StructDef table;
        table.name = cnClassVtableTypeName(classSid);
        for (const auto& entry : effective) {
            const CnClassMethodInfo& method = *entry.second;
            StructField field{};
            field.name = cnClassVtableMethodFieldName(entry.first);
            field.ty = Ty::Ptr;
            field.isFunc = true;
            field.funcSig.ret = method.returnType;
            // v0.23.82-dev [fc]: the signature of the fn value this method
            // returns, when it returns one — beside the slot field's own
            // call signature, so a FieldCall through the slot can be
            // checked for what it returns. `method` points at the
            // g_cnClassMethods record, where [r1c] #3 already filled it;
            // the winning override (if any) is the one consulted here.
            field.returnIsFunc = method.returnIsFunc;
            field.returnFuncSig = method.returnFuncSig;
            // v0.23.82-dev [fv-init] (A): and one order further — the
            // signature of the fn the method's returned fn returns, so a
            // FieldCall through the slot can be R-checked. `method`
            // points at the g_cnClassMethods record, where [c10] already
            // filled it; the winning override is the one consulted here.
            field.returnReturnIsFunc = method.returnReturnIsFunc;
            field.returnReturnFuncSig = method.returnReturnFuncSig;
            field.funcSig.params.push_back(Ty::Ptr);
            field.funcSig.params.insert(field.funcSig.params.end(),
                                        method.parameterTypes.begin(), method.parameterTypes.end());
            table.fields.push_back(std::move(field));
        }
        const int tableSid = static_cast<int>(g_structs.size());
        Token tableToken{TK::Ident, table.name, declaration.line, declaration.column};
        if (table.fields.empty()) {
            table.size = 1;
            table.align = 1;
        } else {
            layoutStruct(table, tableToken);
        }
        g_structs.push_back(std::move(table));
        g_structIndex[g_structs.back().name] = tableSid;
        g_cnClassVtableIndex[classSid] = tableSid;
        const std::string tableGlobalName = cnClassVtableGlobalName(classSid);
        g_cnClassVtableGlobals[classSid] = tableGlobalName;
    }
    // Lower interface references as a two-word value and create one function
    // table per directly implementing class.  Table entries use a generic
    // ptr receiver; the generated thunk casts it to the implementation class
    // pointer before making the ordinary class-method call.
    for (const auto& declaration : program.interfaceClasses) {
        // B-P4: the vtable token below carries this interface's position.
        cnSetDiagnosticFile(declaration.sourceFile);
        const auto interfaceMethods = g_cnInterfaceMethods.find(declaration.name);
        if (interfaceMethods == g_cnInterfaceMethods.end()) continue;
        for (const auto& classDeclaration : program.classes) {
            const int classSid = g_cnClassIndex.at(classDeclaration.name);
            const auto implemented = g_cnClassInterface.find(classSid);
            if (implemented == g_cnClassInterface.end() ||
                !cnInterfaceExtendsOrSame(implemented->second, declaration.name)) continue;
            StructDef table;
            table.name = cnInterfaceTableTypeName(classSid, declaration.name);
            const auto& methodOrder = g_cnInterfaceMethodOrder.at(declaration.name);
            for (const std::string& methodName : methodOrder) {
                const auto required = interfaceMethods->second.find(methodName);
                if (required == interfaceMethods->second.end()) continue;
                StructField field{};
                field.name = cnInterfaceMethodFieldName(required->first);
                field.ty = Ty::Ptr;
                field.isFunc = true;
                field.funcSig.ret = required->second.returnType;
                // v0.23.82-dev [fc]: the signature of the fn value this
                // interface method returns, when it returns one — beside
                // the slot field's own call signature. `required->second`
                // is the g_cnInterfaceMethods record, where [r1c] #2
                // already filled it; interface inheritance copies whole
                // tables, so an inherited method's record rides along.
                field.returnIsFunc = required->second.returnIsFunc;
                field.returnFuncSig = required->second.returnFuncSig;
                // v0.23.82-dev [fv-init] (A): and one order further — the
                // signature of the fn the interface method's returned fn
                // returns, so a FieldCall through the slot can be
                // R-checked. `required->second` is the
                // g_cnInterfaceMethods record, where [c10] already filled
                // it; interface inheritance copies whole tables, so an
                // inherited method's record rides along.
                field.returnReturnIsFunc = required->second.returnReturnIsFunc;
                field.returnReturnFuncSig = required->second.returnReturnFuncSig;
                field.funcSig.params.push_back(Ty::Ptr);
                field.funcSig.params.insert(field.funcSig.params.end(),
                                            required->second.parameterTypes.begin(),
                                            required->second.parameterTypes.end());
                table.fields.push_back(std::move(field));
            }
            const int tableSid = static_cast<int>(g_structs.size());
            Token tableToken{TK::Ident, table.name, declaration.line, declaration.column};
            layoutStruct(table, tableToken);
            g_structs.push_back(std::move(table));
            g_structIndex[g_structs.back().name] = tableSid;
            g_cnInterfaceVtableIndex[declaration.name] = tableSid;
            const std::string tableGlobalName = cnInterfaceTableGlobalName(classSid, declaration.name);
            g_cnInterfaceTableGlobals[{classSid, declaration.name}] = tableGlobalName;
        }
    }
}

// Registry-sharing step 2 (full): the SHARED FRONT of the step-1
// registration block: reserved-name fill, the front-table clears,
// cnRegisterEnums / cnRegisterStructures (structs, enums, classes and
// their layout, including the inseparable class-index side effects
// g_cnClassIndex / g_cnClassBase / g_cnClassInterface /
// g_cnClassStaticFields / g_cnInterfaceIndex -- all pure functions of the
// program, identical every TU), the alias loop, the global loop, the
// top-level method loop, the interface-class loop, the class-method loop,
// the three check loops (interface implementation, base constructor,
// override), and the vtable table pass (cnBuildRegistryVtableTables).
// Built once per program key; skipped on a key hit. The method loops
// fill the caller's methodReturns (top-level and class-method return
// types). The top-level method names collected by the method loop are
// read by the interface loop below; they are front-local now that both
// loops live here. The seed loop and the vtable thunk passes stay per TU
// in the back.
void cnBuildRegistryFront(const aster_cn::Program& program,
                                 std::map<std::string, Ty>& methodReturns) {
    std::set<std::string> declaredMethodNames;

    g_cnReservedSourceNames.clear();
    for (const auto& declaration : program.interfaceClasses)
        g_cnReservedSourceNames.insert(declaration.name);
    for (const auto& declaration : program.enums)
        g_cnReservedSourceNames.insert(declaration.name);
    for (const auto& declaration : program.structures)
        g_cnReservedSourceNames.insert(declaration.name);
    for (const auto& declaration : program.classes) {
        g_cnReservedSourceNames.insert(declaration.name);
        for (const auto& method : declaration.methods)
            g_cnReservedSourceNames.insert(method.name);
    }
    for (const auto& method : program.methods)
        g_cnReservedSourceNames.insert(method.name);
    for (const auto& global : program.globals)
        g_cnReservedSourceNames.insert(global.name);
    g_cnInterfaceNames.clear();
    g_cnInterfaceMethods.clear();
    g_cnInterfaceIndex.clear();
    g_cnInterfaceVtableIndex.clear();
    g_cnInterfaceTableGlobals.clear();
    g_cnInterfaceMethodOrder.clear();
    g_cnClassIndex.clear();
    g_cnClassVtableIndex.clear();
    g_cnClassVtableGlobals.clear();
    g_cnClassMethods.clear();
    g_cnTopLevelMethods.clear();
    g_cnTopLevelGlobals.clear();
    g_cnFunctionSignatures.clear();
    g_cnExternalMethodNames.clear();
    g_cnExternalGlobalNames.clear();
    // Phase 4 segB item 3: intern the per-file source path shared by every
    // top-level Info of one TU (2,021 methods + ~1,300 globals per TU each
    // copied the path string; paths like framework/src/aui_core.ast exceed
    // SSO). The pool is local to this call; the Infos hold shared_ptr so
    // the strings outlive this frame — cnForeignSourcesForTu reads them
    // after cnProgramToAster returns.
    std::map<std::string, std::shared_ptr<const std::string>> internedSourceFiles;
    auto internSourceFile = [&internedSourceFiles](const std::string& path) {
        const auto found = internedSourceFiles.find(path);
        if (found != internedSourceFiles.end()) return found->second;
        auto shared = std::make_shared<const std::string>(path);
        internedSourceFiles.emplace(path, shared);
        return shared;
    };
    for (const auto& declaration : program.interfaceClasses)
        g_cnInterfaceNames.insert(declaration.name);
    cnRegisterEnums(program);
    cnRegisterStructures(program);
    // Type aliases are registered inside cnRegisterStructures, between pass 1
    // (structure names) and pass 2 (field resolution), so struct and class
    // fields may name them.
    // B-P3 (C-1/P9 for globals): an `extern let` declaration of a global
    // defined in another project source is the same symbol, not a
    // duplicate. The merged program carries both the declaration (from
    // the importing TU) and the definition (from the owning TU);
    // per-source lowering emits the declaration as an external reference
    // in its own TU and the storage in the owning TU. Two definitions are
    // still a duplicate, two declarations of different types are a
    // conflict, and a declaration whose type disagrees with the
    // definition is one too. Types compare by resolved backend type, so
    // the two languages' spellings of one type (`整数` / `i32`) agree;
    // array lengths compare by resolved value, and a function-typed
    // global also compares its signature, which the bare backend type
    // (`ptr`) does not carry.
    // First top-level global seen under each source name. Later
    // declarations of the same name compare against this one.
    std::map<std::string, const aster_cn::Statement*> firstGlobalByName;
    for (const auto& declaration : program.globals) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const auto seen = firstGlobalByName.find(declaration.name);
        if (seen != firstGlobalByName.end()) {
            if (!cnGlobalDeclarationsMatch(*seen->second, declaration))
                throw Error(loc(declaration.line, declaration.column,
                                "duplicate top-level global declaration: " + declaration.name));
            // The definition owns the registry entry: symbol ownership and
            // access checks attribute the global to its defining file, not
            // to a TU that merely declares it extern.
            if (!declaration.isExternal)
                g_cnTopLevelGlobals[declaration.name] = CnTopLevelGlobalInfo{
                    cnVisibilityCode(declaration.visibility,
                                     declaration.line, declaration.column),
                    internSourceFile(declaration.sourceFile)};
        } else {
            const auto inserted = g_cnTopLevelGlobals.emplace(declaration.name,
                CnTopLevelGlobalInfo{cnVisibilityCode(declaration.visibility,
                                                       declaration.line, declaration.column),
                                     internSourceFile(declaration.sourceFile)});
            if (!inserted.second)
                throw Error(loc(declaration.line, declaration.column,
                                "duplicate top-level global declaration: " + declaration.name));
            firstGlobalByName.emplace(declaration.name, &declaration);
        }
        if (declaration.isExternal) {
            if (declaration.externalName.empty())
                throw Error(loc(declaration.line, declaration.column,
                                "external global is missing its ASCII symbol name"));
            g_cnExternalGlobalNames[declaration.name] = declaration.externalName;
        }
    }
    for (const auto& method : program.methods) {
        cnSetDiagnosticFile(method.sourceFile);  // B-P4
        declaredMethodNames.insert(method.name);
        if (method.isExternal) {
            if (method.externalName.empty())
                throw Error(loc(method.line, method.column,
                                "external method is missing its ASCII symbol name"));
            g_cnExternalMethodNames[method.name] = method.externalName;
        }
        methodReturns[method.name] = cnBackendType(method.returnType, method.line, method.column);
        CnFunctionSignature signature;
        signature.returnType = methodReturns[method.name];
        signature.returnIsFunc = cnReturnFunctionSignature(method.returnType, signature.returnType,
                                                           method.line, method.column,
                                                           signature.returnFuncSig);
        signature.returnReturnIsFunc = cnVariableReturnFunctionSignature(method.returnType, signature.returnType,
                                                                         method.line, method.column,
                                                                         signature.returnReturnFuncSig);
        g_cnTopLevelMethods[method.name] = CnTopLevelMethodInfo{
            cnVisibilityCode(method.visibility, method.line, method.column), internSourceFile(method.sourceFile)};
        for (const auto& parameter : method.parameters) {
            std::vector<uint32_t> parameterDims;
            const Ty type = cnParameterType(parameter, method.line, method.column,
                                            &parameterDims);
            if (type == Ty::Void)
                throw Error(loc(method.line, method.column,
                                "void cannot be used as a method parameter type"));
            FuncSig parameterSignature;
            bool isFunc = cnPointerElementFunctionSignature(parameter.typeName, type,
                                                            method.line, method.column,
                                                            parameterSignature);
            signature.parameterTypes.push_back(type);
            signature.parameterDims.push_back(std::move(parameterDims));
            signature.parameterFuncSigs.push_back(parameterSignature);
            signature.parameterIsFunc.push_back(isFunc);
        }
        // C-IMP-4 (§3.6): a foreign TU's lowered call names the ABI symbol,
        // so the stub lookup (by emitted name) needs the signature under the
        // mangled name too — under the mangled source name, and, for an
        // external declaration, under the mangled external name as well.
        // Phase 4 seg B: those two inserts still copy (they need their own
        // value), but the source-name insert below is now last and moves:
        // it used to be a third copy of the same five vectors (~4-5 heap
        // allocs per method, 2021 methods per TU on the greeting template).
        // The three keys are distinct (guarded by the != checks), so the
        // final map state is unchanged; a repeated name (extern decl +
        // definition) still overwrites with a fresh signature each time.
        const std::string abiName = cnMangleAbiSymbol(method.name);
        if (abiName != method.name) g_cnFunctionSignatures[abiName] = signature;
        if (method.isExternal) {
            const std::string externAbi = cnMangleAbiSymbol(method.externalName);
            if (externAbi != method.name && externAbi != abiName)
                g_cnFunctionSignatures[externAbi] = signature;
        }
        g_cnFunctionSignatures[method.name] = std::move(signature);
    }
    g_cnInterfaceBase.clear();
    for (const auto& declaration : program.interfaceClasses) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        if (g_enumIndex.count(declaration.name) || g_cnClassIndex.count(declaration.name) ||
            declaredMethodNames.count(declaration.name))
            throw Error(loc(declaration.line, declaration.column,
                            "duplicate or conflicting interface class declaration: " + declaration.name));
        auto& interfaceMethods = g_cnInterfaceMethods[declaration.name];
        if (!declaration.baseName.empty()) {
            if (!g_cnInterfaceNames.count(declaration.baseName))
                throw Error(loc(declaration.line, declaration.column,
                                "interface base must name a previously declared interface: " +
                                declaration.baseName));
            const auto baseMethods = g_cnInterfaceMethods.find(declaration.baseName);
            if (baseMethods == g_cnInterfaceMethods.end())
                throw Error(loc(declaration.line, declaration.column,
                                "base interface must be declared before its derived interface: " +
                                declaration.baseName));
            interfaceMethods = baseMethods->second;
            g_cnInterfaceMethodOrder[declaration.name] =
                g_cnInterfaceMethodOrder.at(declaration.baseName);
            g_cnInterfaceBase[declaration.name] = declaration.baseName;
        }
        for (const auto& method : declaration.methods) {
            if (interfaceMethods.count(method.name))
                throw Error(loc(method.line, method.column,
                                "duplicate interface method declaration: " + method.name));
            CnClassMethodInfo info;
            info.returnType = cnBackendType(method.returnType, method.line, method.column);
            info.returnIsFunc = cnReturnFunctionSignature(method.returnType, info.returnType,
                                                          method.line, method.column,
                                                          info.returnFuncSig);
            info.returnReturnIsFunc = cnVariableReturnFunctionSignature(method.returnType, info.returnType,
                                                                        method.line, method.column,
                                                                        info.returnReturnFuncSig);
            for (const auto& parameter : method.parameters) {
                std::vector<uint32_t> parameterDims;
                const Ty type = cnParameterType(parameter, method.line, method.column,
                                                &parameterDims);
                if (type == Ty::Void)
                    throw Error(loc(method.line, method.column,
                                    "void cannot be used as an interface method parameter type"));
                info.parameterTypes.push_back(type);
                info.parameterDims.push_back(std::move(parameterDims));
                FuncSig parameterSignature;
                bool isFunc = cnPointerElementFunctionSignature(parameter.typeName, type,
                                                                method.line, method.column,
                                                                parameterSignature);
                info.parameterFuncSigs.push_back(parameterSignature);
                info.parameterIsFunc.push_back(isFunc);
            }
            interfaceMethods.emplace(method.name, std::move(info));
            g_cnInterfaceMethodOrder[declaration.name].push_back(method.name);
        }
    }
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        auto& classMethods = g_cnClassMethods[sid];
        for (const auto& method : declaration.methods) {
            if (classMethods.count(method.name))
                throw Error(loc(method.line, method.column,
                                "duplicate class method declaration: " + method.name));
            CnClassMethodInfo info;
            info.functionName = cnClassMethodName(sid, method.name);
            info.ownerClassId = sid;
            info.returnType = cnBackendType(method.returnType, method.line, method.column);
            info.returnIsFunc = cnReturnFunctionSignature(method.returnType, info.returnType,
                                                          method.line, method.column,
                                                          info.returnFuncSig);
            info.returnReturnIsFunc = cnVariableReturnFunctionSignature(method.returnType, info.returnType,
                                                                        method.line, method.column,
                                                                        info.returnReturnFuncSig);
            info.visibility = cnVisibilityCode(method.visibility, method.line, method.column);
            info.isStatic = method.isStatic;
            info.isConstructor = method.isConstructor;
            info.isOverride = method.isOverride;
            info.sourceFile = method.sourceFile;
            cnExtractParentConstructorCall(method, info);
            if (info.isConstructor) {
                if (info.isStatic || info.returnType != Ty::Void)
                    throw Error(loc(method.line, method.column,
                                    "a constructor must be an instance method returning void"));
                if (cnFindClassConstructor(sid))
                    throw Error(loc(method.line, method.column,
                                    "a class can declare only one constructor"));
            }
            for (const auto& parameter : method.parameters) {
                std::vector<uint32_t> parameterDims;
                const Ty type = cnParameterType(parameter, method.line, method.column,
                                                &parameterDims);
                if (type == Ty::Void)
                    throw Error(loc(method.line, method.column,
                                    "void cannot be used as a class method parameter type"));
                info.parameterTypes.push_back(type);
                info.parameterNames.push_back(parameter.name);
                info.parameterDims.push_back(std::move(parameterDims));
                FuncSig parameterSignature;
                bool isFunc = cnPointerElementFunctionSignature(parameter.typeName, type,
                                                                method.line, method.column,
                                                                parameterSignature);
                info.parameterFuncSigs.push_back(parameterSignature);
                info.parameterIsFunc.push_back(isFunc);
            }
            classMethods.emplace(method.name, std::move(info));
            methodReturns[classMethods.at(method.name).functionName] = classMethods.at(method.name).returnType;
            CnFunctionSignature signature;
            signature.returnType = classMethods.at(method.name).returnType;
            signature.returnIsFunc = classMethods.at(method.name).returnIsFunc;
            signature.returnFuncSig = classMethods.at(method.name).returnFuncSig;
            signature.returnReturnIsFunc = classMethods.at(method.name).returnReturnIsFunc;
            signature.returnReturnFuncSig = classMethods.at(method.name).returnReturnFuncSig;
            signature.parameterTypes = classMethods.at(method.name).parameterTypes;
            signature.parameterDims = classMethods.at(method.name).parameterDims;
            signature.parameterFuncSigs = classMethods.at(method.name).parameterFuncSigs;
            signature.parameterIsFunc = classMethods.at(method.name).parameterIsFunc;
            g_cnFunctionSignatures[classMethods.at(method.name).functionName] = std::move(signature);
        }
    }
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        const auto implementedInterface = g_cnClassInterface.find(sid);
        if (implementedInterface == g_cnClassInterface.end()) continue;
        const auto interfaceMethods = g_cnInterfaceMethods.find(implementedInterface->second);
        if (interfaceMethods == g_cnInterfaceMethods.end())
            throw Error("internal error: missing interface signatures for " + implementedInterface->second);
        for (const auto& required : interfaceMethods->second) {
            const CnClassMethodInfo* implementation = cnFindClassMethod(sid, required.first);
            if (!implementation)
                throw Error(loc(declaration.line, declaration.column,
                                "class '" + declaration.name + "' does not implement interface '" +
                                implementedInterface->second + "': missing method '" + required.first + "'"));
            const CnClassMethodInfo& actual = *implementation;
            const CnClassMethodInfo& expected = required.second;
            const bool parametersMatch = actual.parameterTypes == expected.parameterTypes &&
                actual.parameterDims == expected.parameterDims;
            bool functionSignaturesMatch = actual.parameterIsFunc == expected.parameterIsFunc &&
                actual.parameterFuncSigs.size() == expected.parameterFuncSigs.size();
            if (functionSignaturesMatch) {
                for (size_t index = 0; index < actual.parameterFuncSigs.size(); ++index) {
                    const FuncSig& actualSignature = actual.parameterFuncSigs[index];
                    const FuncSig& expectedSignature = expected.parameterFuncSigs[index];
                    if (actualSignature.ret != expectedSignature.ret ||
                        actualSignature.params != expectedSignature.params) {
                        functionSignaturesMatch = false;
                        break;
                    }
                }
            }
            if (actual.returnType != expected.returnType || !parametersMatch ||
                !functionSignaturesMatch ||
                actual.returnIsFunc != expected.returnIsFunc ||
                (actual.returnIsFunc &&
                    (actual.returnFuncSig.ret != expected.returnFuncSig.ret ||
                     actual.returnFuncSig.params != expected.returnFuncSig.params)) ||
                actual.isStatic || actual.isConstructor ||
                actual.visibility != 0)
                throw Error(loc(declaration.line, declaration.column,
                                "class method signature does not match interface '" +
                                implementedInterface->second + "': " + required.first));
        }
    }
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        const CnClassMethodInfo* constructor = cnFindClassConstructor(sid);
        const auto base = g_cnClassBase.find(sid);
        if (base == g_cnClassBase.end()) {
            if (constructor && constructor->hasExplicitParentConstructorCall)
                throw Error(loc(declaration.line, declaration.column,
                                "a class without a base class cannot call a parent constructor"));
            continue;
        }
        const CnClassMethodInfo* baseConstructor = cnFindClassConstructor(base->second);
        const size_t expected = baseConstructor ? baseConstructor->parameterTypes.size() : 0;
        const size_t actual = constructor && constructor->hasExplicitParentConstructorCall
            ? constructor->parentConstructorArguments.size() : 0;
        CnLoweringContext accessContext;
        accessContext.currentClassId = sid;
        accessContext.sourceFile = declaration.sourceFile;
        cnRequireConstructorAccess(baseConstructor, base->second, &accessContext,
                                   declaration.line, declaration.column);
        if (expected != actual) {
            if (expected != 0 && !constructor)
                throw Error(loc(declaration.line, declaration.column,
                                "a derived class must declare a constructor to pass arguments to its base class"));
            if (expected != 0 && !constructor->hasExplicitParentConstructorCall)
                throw Error(loc(declaration.line, declaration.column,
                                "a derived constructor must begin with a parent constructor call"));
            throw Error(loc(declaration.line, declaration.column,
                            "base constructor for '" + structOf(base->second).name +
                            "' expects " + std::to_string(expected) + " argument(s), got " +
                            std::to_string(actual)));
        }
    }
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        const auto base = g_cnClassBase.find(sid);
        for (const auto& method : declaration.methods) {
            const CnClassMethodInfo* inherited = base == g_cnClassBase.end()
                ? nullptr : cnFindClassMethod(base->second, method.name);
            const CnClassMethodInfo& actual = g_cnClassMethods.at(sid).at(method.name);
            if (method.isOverride) {
                if (!inherited)
                    throw Error(loc(method.line, method.column,
                                    "method '" + method.name + "' is marked @override but no inherited method exists"));
                if (actual.isConstructor || actual.isStatic || inherited->isConstructor || inherited->isStatic)
                    throw Error(loc(method.line, method.column,
                                    "static methods and constructors cannot be overridden: " + method.name));
                bool functionSignaturesMatch = actual.parameterFuncSigs.size() ==
                    inherited->parameterFuncSigs.size();
                if (functionSignaturesMatch) {
                    for (size_t index = 0; index < actual.parameterFuncSigs.size(); ++index) {
                        const FuncSig& left = actual.parameterFuncSigs[index];
                        const FuncSig& right = inherited->parameterFuncSigs[index];
                        if (left.ret != right.ret || left.params != right.params) {
                            functionSignaturesMatch = false;
                            break;
                        }
                    }
                }
                if (actual.returnType != inherited->returnType ||
                    actual.parameterTypes != inherited->parameterTypes ||
                    actual.parameterDims != inherited->parameterDims ||
                    !functionSignaturesMatch ||
                    actual.parameterIsFunc != inherited->parameterIsFunc ||
                    actual.returnIsFunc != inherited->returnIsFunc ||
                    (actual.returnIsFunc &&
                        (actual.returnFuncSig.ret != inherited->returnFuncSig.ret ||
                         actual.returnFuncSig.params != inherited->returnFuncSig.params)))
                    throw Error(loc(method.line, method.column,
                                    "override signature does not match inherited method: " + method.name));
                if ((inherited->visibility == 0 && actual.visibility != 0) ||
                    (actual.visibility != 0 && actual.visibility != inherited->visibility))
                    throw Error(loc(method.line, method.column,
                                    "an override cannot reduce method visibility: " + method.name));
            } else if (inherited && !(actual.isConstructor && inherited->isConstructor)) {
                throw Error(loc(method.line, method.column,
                                "inherited method '" + method.name + "' requires @override"));
            }
        }
    }
    cnBuildRegistryVtableTables(program);
}

// Registry-sharing step 2 (full): the PER-TU BACK of the step-1
// registration block: the class and interface vtable thunk passes and
// the seed loop. Runs every TU, even on a front hit. It writes no shared
// table the front must restore: thunk signatures are re-inserted
// identically every TU (same key, same value), and the vtable structs
// were built once by the front's table pass. The closure tables are
// rebuilt from g_structs in the preamble (cnRebuildClosureTables):
// the front-minted field types must survive into the back, and a plain
// "don't clear" would leave stale entries whenever g_structs was
// wiped or replaced (entry clears, deserialize).
template <typename OwnsSource>
static void cnBuildRegistryBack(const aster_cn::Program& program,
                                std::vector<Global>& globals,
                                std::vector<Function>& functions,
                                std::set<std::string>& names,
                                std::map<std::string, Ty>& methodReturns,
                                std::map<std::string, CnBinding>& globalBindings,
                                CnStringPool& stringPool,
                                const OwnsSource& cnOwnsSource) {
    // Registry-sharing step 2 (full): per-TU preamble. The closure
    // tables are rebuilt from g_structs here (see cnRebuildClosureTables):
    // the class/interface tables moved to the front (their clears moved
    // with them), and the back writes no shared table that needs
    // undoing -- thunk signatures are re-inserted identically every TU.
    cnRebuildClosureTables();
    // Every class object carries one pointer to the table for its most-derived
    // class.  Table entries use a raw receiver pointer, so one thunk per class
    // and method can cast that pointer to the implementation owner and make the
    // ordinary typed method call.  This keeps the class method ABI unchanged.
    // (Full sharing: the table structs were built once by
    // cnBuildRegistryVtableTables; this pass only builds the thunks
    // and table globals for the owning TU.)
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int classSid = g_cnClassIndex.at(declaration.name);
        const std::vector<std::pair<std::string, const CnClassMethodInfo*>> effective =
            cnClassVtableEffectiveMethods(classSid);
        const int tableSid = g_cnClassVtableIndex.at(classSid);
        const std::string tableGlobalName = g_cnClassVtableGlobals.at(classSid);
        const std::string tableStructName = structOf(tableSid).name;
        names.insert(tableGlobalName);
        Global tableGlobal;
        tableGlobal.name = tableGlobalName;
        tableGlobal.ty = Ty::ofStruct(tableSid);
        tableGlobal.align = tyAlign(tableGlobal.ty);
        tableGlobal.runtimeInit = true;
        tableGlobal.initExpr.reset(new Expr(Expr::StructLit));
        tableGlobal.initExpr->name = tableStructName;
        for (const auto& entry : effective) {
            const CnClassMethodInfo& method = *entry.second;
            const std::string thunkName = cnClassVtableThunkName(classSid, entry.first);
            Function thunk;
            thunk.name = thunkName;
            thunk.sourceFile = declaration.sourceFile;
            thunk.line = declaration.line;
            thunk.col = declaration.column;
            thunk.retType = method.returnType;
            thunk.returnPtr = thunk.retType.k == Ty::Ptr;
            thunk.returnBool = thunk.retType == Ty::Bool;
            thunk.returnIsFunc = method.returnIsFunc;
            thunk.returnFuncSig = method.returnFuncSig;
            thunk.returnReturnIsFunc = method.returnReturnIsFunc;
            thunk.returnReturnFuncSig = method.returnReturnFuncSig;
            thunk.params.push_back("__aster_cn_vtable_object");
            thunk.paramTypes.push_back(Ty::Ptr);
            thunk.paramPtr.push_back(true);
            thunk.paramBool.push_back(false);
            thunk.paramDims.emplace_back();
            thunk.paramFuncSig.emplace_back();
            thunk.paramIsFunc.push_back(false);
            // v0.23.82-dev [fv]: keep the return vectors aligned — the
            // vtable-object parameter is a plain pointer.
            thunk.paramReturnFuncSig.emplace_back();
            thunk.paramReturnIsFunc.push_back(false);
            E call(new Expr(Expr::Call));
            call->name = method.functionName;
            E object(new Expr(Expr::Cast));
            object->ty = Ty::ptrTo(method.ownerClassId);
            object->a.reset(new Expr(Expr::Var));
            object->a->name = "__aster_cn_vtable_object";
            call->args.push_back(std::move(object));
            for (size_t index = 0; index < method.parameterTypes.size(); ++index) {
                const std::string parameterName = "__aster_cn_vtable_arg_" + std::to_string(index);
                thunk.params.push_back(parameterName);
                thunk.paramTypes.push_back(method.parameterTypes[index]);
                thunk.paramPtr.push_back(method.parameterDims[index].empty() &&
                                         method.parameterTypes[index].k == Ty::Ptr);
                thunk.paramBool.push_back(method.parameterDims[index].empty() &&
                                          method.parameterTypes[index] == Ty::Bool);
                thunk.paramDims.push_back(method.parameterDims[index]);
                thunk.paramFuncSig.push_back(method.parameterFuncSigs[index]);
                thunk.paramIsFunc.push_back(method.parameterIsFunc[index]);
                // v0.23.82-dev [fv]: keep the return vectors aligned — the
                // method record carries no parameter return signature, so
                // the thunk's copy leaves the return slot empty. (A thunk
                // body never calls through a parameter, so nothing is lost.)
                thunk.paramReturnFuncSig.emplace_back();
                thunk.paramReturnIsFunc.push_back(false);
                E argument(new Expr(Expr::Var));
                argument->name = parameterName;
                call->args.push_back(std::move(argument));
            }
            CnFunctionSignature thunkSignature;
            thunkSignature.returnType = method.returnType;
            thunkSignature.returnIsFunc = method.returnIsFunc;
            thunkSignature.returnFuncSig = method.returnFuncSig;
            thunkSignature.returnReturnIsFunc = method.returnReturnIsFunc;
            thunkSignature.returnReturnFuncSig = method.returnReturnFuncSig;
            thunkSignature.parameterTypes.push_back(Ty::Ptr);
            thunkSignature.parameterDims.emplace_back();
            thunkSignature.parameterFuncSigs.emplace_back();
            thunkSignature.parameterIsFunc.push_back(false);
            thunkSignature.parameterTypes.insert(thunkSignature.parameterTypes.end(),
                                                  method.parameterTypes.begin(), method.parameterTypes.end());
            thunkSignature.parameterDims.insert(thunkSignature.parameterDims.end(),
                                                method.parameterDims.begin(), method.parameterDims.end());
            thunkSignature.parameterFuncSigs.insert(thunkSignature.parameterFuncSigs.end(),
                                                     method.parameterFuncSigs.begin(), method.parameterFuncSigs.end());
            thunkSignature.parameterIsFunc.insert(thunkSignature.parameterIsFunc.end(),
                                                  method.parameterIsFunc.begin(), method.parameterIsFunc.end());
            g_cnFunctionSignatures[thunkName] = std::move(thunkSignature);
            if (method.returnType == Ty::Void) {
                Stmt invoke(Stmt::Expr);
                invoke.expr = std::move(call);
                thunk.body.push_back(std::move(invoke));
                thunk.body.emplace_back(Stmt::Return);
            } else {
                Stmt returned(Stmt::Return);
                returned.expr = std::move(call);
                thunk.body.push_back(std::move(returned));
            }
            if (cnOwnsSource(declaration.sourceFile))
                functions.push_back(std::move(thunk));
            names.insert(thunkName);
            E thunkValue(new Expr(Expr::Var));
            thunkValue->name = thunkName;
            tableGlobal.initExpr->args.push_back(std::move(thunkValue));
        }
        globalBindings[tableGlobalName] = CnBinding{Ty::ofStruct(tableSid), false, 0};
        if (cnOwnsSource(declaration.sourceFile))
            globals.push_back(std::move(tableGlobal));
    }
    // Lower interface references as a two-word value and create one function
    // table per directly implementing class.  Table entries use a generic
    // ptr receiver; the generated thunk casts it to the implementation class
    // pointer before making the ordinary class-method call.
    // (Full sharing: the table structs were built once by
    // cnBuildRegistryVtableTables; this pass only builds the thunks
    // and table globals for the owning TU.)
    for (const auto& declaration : program.interfaceClasses) {
        // B-P4: the vtable token below carries this interface's position.
        cnSetDiagnosticFile(declaration.sourceFile);
        const auto interfaceMethods = g_cnInterfaceMethods.find(declaration.name);
        if (interfaceMethods == g_cnInterfaceMethods.end()) continue;
        for (const auto& classDeclaration : program.classes) {
            const int classSid = g_cnClassIndex.at(classDeclaration.name);
            const auto implemented = g_cnClassInterface.find(classSid);
            if (implemented == g_cnClassInterface.end() ||
                !cnInterfaceExtendsOrSame(implemented->second, declaration.name)) continue;
            const std::string tableStructName =
                cnInterfaceTableTypeName(classSid, declaration.name);
            const int tableSid = g_structIndex.at(tableStructName);
            const std::string tableGlobalName =
                g_cnInterfaceTableGlobals.at({classSid, declaration.name});
            const auto& methodOrder = g_cnInterfaceMethodOrder.at(declaration.name);
            names.insert(tableGlobalName);
            Global tableGlobal;
            tableGlobal.name = tableGlobalName;
            tableGlobal.ty = Ty::ofStruct(tableSid);
            tableGlobal.align = tyAlign(tableGlobal.ty);
            tableGlobal.runtimeInit = true;
            tableGlobal.initExpr.reset(new Expr(Expr::StructLit));
            tableGlobal.initExpr->name = tableStructName;
            for (const std::string& methodName : methodOrder) {
                const auto required = interfaceMethods->second.find(methodName);
                if (required == interfaceMethods->second.end()) continue;
                const std::string thunkName = cnInterfaceThunkName(classSid, declaration.name, required->first);
                Function thunk;
                thunk.name = thunkName;
                thunk.sourceFile = declaration.sourceFile;
                thunk.line = declaration.line;
                thunk.col = declaration.column;
                thunk.retType = required->second.returnType;
                thunk.returnPtr = thunk.retType.k == Ty::Ptr;
                thunk.returnBool = thunk.retType == Ty::Bool;
                thunk.returnIsFunc = required->second.returnIsFunc;
                thunk.returnFuncSig = required->second.returnFuncSig;
                thunk.returnReturnIsFunc = required->second.returnReturnIsFunc;
                thunk.returnReturnFuncSig = required->second.returnReturnFuncSig;
                thunk.params.push_back("__aster_cn_iface_object");
                thunk.paramTypes.push_back(Ty::Ptr);
                thunk.paramPtr.push_back(true);
                thunk.paramBool.push_back(false);
                thunk.paramDims.emplace_back();
                thunk.paramFuncSig.emplace_back();
                thunk.paramIsFunc.push_back(false);
                // v0.23.82-dev [fv]: keep the return vectors aligned — the
                // interface-object parameter is a plain pointer.
                thunk.paramReturnFuncSig.emplace_back();
                thunk.paramReturnIsFunc.push_back(false);
                CnLoweringContext thunkContext;
                thunkContext.globals = &globalBindings;
                thunkContext.methodReturns = &methodReturns;
                thunkContext.methodSignatures = &g_cnFunctionSignatures;
                thunkContext.strings = &stringPool;
                thunkContext.returnType = thunk.retType;
                thunkContext.scopes.emplace_back();
                thunkContext.scopes.back()["__aster_cn_iface_object"] =
                    CnBinding{Ty::Ptr, false, 0};
                E receiver(new Expr(Expr::Var));
                receiver->name = "__aster_cn_iface_object";
                E typedReceiver(new Expr(Expr::Cast));
                typedReceiver->ty = Ty::ptrTo(classSid);
                typedReceiver->a = std::move(receiver);
                E vptr(new Expr(Expr::Field));
                vptr->a = std::move(typedReceiver);
                vptr->name = "__aster_cn_vptr";
                E classTable(new Expr(Expr::Cast));
                classTable->ty = Ty::ptrTo(g_cnClassVtableIndex.at(classSid));
                classTable->a = std::move(vptr);
                E classSlot(new Expr(Expr::Field));
                classSlot->a = std::move(classTable);
                classSlot->name = cnClassVtableMethodFieldName(required->first);
                E call(new Expr(Expr::FieldCall));
                call->a = std::move(classSlot);
                call->line = declaration.line;
                call->col = declaration.column;
                E object(new Expr(Expr::Cast));
                object->ty = Ty::Ptr;
                object->a.reset(new Expr(Expr::Var));
                object->a->name = "__aster_cn_iface_object";
                call->args.push_back(std::move(object));
                for (size_t i = 0; i < required->second.parameterTypes.size(); ++i) {
                    const std::string parameterName = "__aster_cn_iface_arg_" + std::to_string(i);
                    thunk.params.push_back(parameterName);
                    thunk.paramTypes.push_back(required->second.parameterTypes[i]);
                    thunk.paramPtr.push_back(required->second.parameterDims[i].empty() &&
                                             required->second.parameterTypes[i].k == Ty::Ptr);
                    thunk.paramBool.push_back(required->second.parameterDims[i].empty() &&
                                              required->second.parameterTypes[i] == Ty::Bool);
                    thunk.paramDims.push_back(required->second.parameterDims[i]);
                    thunk.paramFuncSig.push_back(required->second.parameterFuncSigs[i]);
                    thunk.paramIsFunc.push_back(required->second.parameterIsFunc[i]);
                    // v0.23.82-dev [fv]: keep the return vectors aligned —
                    // the required-method record carries no parameter return
                    // signature, so the thunk's copy leaves it empty.
                    thunk.paramReturnFuncSig.emplace_back();
                    thunk.paramReturnIsFunc.push_back(false);
                    thunkContext.scopes.back()[parameterName] = CnBinding{
                        required->second.parameterTypes[i], false, 0};
                    E argument(new Expr(Expr::Var));
                    argument->name = parameterName;
                    call->args.push_back(std::move(argument));
                }
                CnFunctionSignature thunkSignature;
                thunkSignature.returnType = thunk.retType;
                thunkSignature.parameterTypes.push_back(Ty::Ptr);
                thunkSignature.parameterDims.emplace_back();
                thunkSignature.parameterFuncSigs.emplace_back();
                thunkSignature.parameterIsFunc.push_back(false);
                thunkSignature.parameterTypes.insert(thunkSignature.parameterTypes.end(),
                                                     required->second.parameterTypes.begin(),
                                                     required->second.parameterTypes.end());
                thunkSignature.parameterDims.insert(thunkSignature.parameterDims.end(),
                                                    required->second.parameterDims.begin(),
                                                    required->second.parameterDims.end());
                thunkSignature.parameterFuncSigs.insert(thunkSignature.parameterFuncSigs.end(),
                                                         required->second.parameterFuncSigs.begin(),
                                                         required->second.parameterFuncSigs.end());
                thunkSignature.parameterIsFunc.insert(thunkSignature.parameterIsFunc.end(),
                                                      required->second.parameterIsFunc.begin(),
                                                      required->second.parameterIsFunc.end());
                g_cnFunctionSignatures[thunkName] = std::move(thunkSignature);
                if (thunk.retType == Ty::Void) {
                    Stmt invoke(Stmt::Expr);
                    invoke.expr = std::move(call);
                    thunk.body.push_back(std::move(invoke));
                    thunk.body.emplace_back(Stmt::Return);
                } else {
                    Stmt returned(Stmt::Return);
                    returned.expr = std::move(call);
                    thunk.body.push_back(std::move(returned));
                }
                if (cnOwnsSource(classDeclaration.sourceFile))
                    functions.push_back(std::move(thunk));
                E thunkValue(new Expr(Expr::Var));
                thunkValue->name = thunkName;
                tableGlobal.initExpr->args.push_back(std::move(thunkValue));
            }
            globalBindings[tableGlobalName] = CnBinding{Ty::ofStruct(tableSid), false, 0};
            if (cnOwnsSource(classDeclaration.sourceFile))
                globals.push_back(std::move(tableGlobal));
        }
    }
    // Class methods are lowered before global storage is emitted. Seed global
    // types now so method bodies can resolve top-level variables and arrays.
    for (const auto& declaration : program.globals) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        if (declaration.typeName.empty())
            throw Error(loc(declaration.line, declaration.column,
                            "a global declaration needs an explicit type"));
        const Ty type = cnBackendType(declaration.typeName, declaration.line, declaration.column);
        uint32_t arrayLength = 0;
        if (!declaration.arrayDimensions.empty()) {
            if (declaration.arrayDimensions.size() > 1)
                throw Error(loc(declaration.line, declaration.column,
                                "the current compiler backend supports one-dimensional global arrays"));
            Expr::LitSuffix suffix = Expr::LSNone;
            const uint64_t length = cnIntegerValue(declaration.arrayDimensions.front(), suffix,
                                                   declaration.line, declaration.column);
            if (suffix != Expr::LSNone || length == 0 || length > kMaxNonFrameArrayElements)
                throw Error(loc(declaration.line, declaration.column,
                                "global array length must be between 1 and "+std::to_string(kMaxNonFrameArrayElements)));
            arrayLength = static_cast<uint32_t>(length);
        }
        CnBinding globalBinding{type, arrayLength != 0, arrayLength};
        FuncSig globalSignature;
        bool globalIsFunc = cnPointerElementFunctionSignature(declaration.typeName, type,
                                                              declaration.line, declaration.column,
                                                              globalSignature);
        globalBinding.isFunc = globalIsFunc;
        globalBinding.funcSig = globalSignature;
        // v0.23.82-dev [c10]: the return slot beside funcSig, so a call
        // through this global is checked for what it returns — the front
        // fills it too, because class-method bodies lower before the back's
        // globals loop refills these entries.
        FuncSig globalReturnSignature;
        bool globalIsReturnFunc = cnVariableReturnFunctionSignature(declaration.typeName, type,
                                                                    declaration.line, declaration.column,
                                                                    globalReturnSignature);
        globalBinding.returnFuncSig = globalReturnSignature;
        globalBinding.returnIsFunc = globalIsReturnFunc;
        globalBindings[declaration.name] = globalBinding;
    }
    for (const auto& classFields : g_cnClassStaticFields)
        for (const auto& entry : classFields.second) {
            CnBinding binding{entry.second.type, entry.second.arrayLength != 0,
                              entry.second.arrayLength};
            binding.isFunc = entry.second.isFunc;
            binding.funcSig = entry.second.funcSig;
            globalBindings[entry.second.globalName] = std::move(binding);
        }
}

// Full per-TU registration: today's behaviour, front + back with no
// sharing. Used by every caller that does not opt into registry sharing,
// and by the R6 fallback inside cnProgramToAster when the shared front
// build throws.
template <typename OwnsSource>
static void cnBuildRegistry(const aster_cn::Program& program,
                            std::vector<Global>& globals,
                            std::vector<Function>& functions,
                            std::set<std::string>& names,
                            std::map<std::string, Ty>& methodReturns,
                            std::map<std::string, CnBinding>& globalBindings,
                            CnStringPool& stringPool,
                            const OwnsSource& cnOwnsSource) {
    cnBuildRegistryFront(program, methodReturns);
    cnBuildRegistryBack(program, globals, functions, names, methodReturns,
                        globalBindings, stringPool, cnOwnsSource);
}


// Defaults reproduce the merged behaviour exactly, so every other existing
// caller is unaffected.
std::vector<Function> cnProgramToAster(const aster_cn::Program& programInput,
                                              std::vector<Global>& globals,
                                              bool countCheck,
                                              const std::string& onlySource,
                                              bool requireMain,
                                              const std::set<std::string>* forceConstructedClasses,
                                              uint64_t poolSalt,
                                              const std::map<std::string, std::string>* packageFileOwners,
                                              const std::map<std::string, std::string>* fileImportOwners,
                                              uint64_t helperSalt,
                                              bool skipPreprocess,
                                              // Registry-sharing step 2: the driver-computed
                                              // key for this build's merged + preprocessed
                                              // program (null = sharing off; the default keeps
                                              // every existing caller on the full per-TU path).
                                              const std::string* registryKey,
                                              // Language gate (§2.1 (a)): per-file resolved
                                              // languages for this lowering run (null = gate
                                              // off, fail-open).
                                              const std::map<std::string, aster_cn::Language>* sourceLanguages) {
    // D-2a: desugar `布局`/`事件` into synthetic methods before anything
    // else reads the program (a no-op walk when the program has none,
    // except that a stray `键()` is still refused, with the name).
    // Step 1: the build/test drivers already ran cnPreprocessMergedProgram
    // once on the merged program (skipPreprocess); build-cn-obj and any
    // other single-shot caller still do it here.
    // Step 3 (ms-compile): borrow the program instead of deep-copying it
    // when the driver already preprocessed it. Audit (2026-11-27): with
    // skipPreprocess=true the lowering below only READS the program — the
    // only writers in this function are cnD2aSynthesize and
    // cnValidateStringLiteralsProgram, both skipped on this path; every
    // other use is through const refs (all 26 range-fors over program
    // members are const; the four whole-program callees all take
    // const Program&; no .body=, std::move(program) or const_cast anywhere
    // in the function). So the per-TU deep copy (~20 ms) and its
    // destruction on return (~15 ms) are pure waste here. Single-shot
    // callers (skipPreprocess=false) still need the owned copy because D2a
    // rewrites the program in place — hence the owned copy only exists on
    // that path. This is why step 3 is NOT the shared-pointer/CoW refactor
    // the brief anticipated: step 1 already removed the only per-TU
    // mutation, so borrowing is exact. The shared program outlives every
    // TU lowering: the build/test drivers hold *ctx.program for the whole
    // build, and fork workers get their own copy-on-write snapshot, so
    // serial and parallel modes stay identical.
    std::unique_ptr<aster_cn::Program> ownedProgram;
    if (!skipPreprocess) ownedProgram = std::make_unique<aster_cn::Program>(programInput);
    const aster_cn::Program& program = ownedProgram ? *ownedProgram : programInput;
    if (!skipPreprocess) cnD2aSynthesize(*ownedProgram);
    std::vector<Function> functions;
    // Registry-sharing step 2: a front hit keeps the shared front tables
    // (g_structs and friends, built once for this program key); every
    // other call clears them exactly as before. The diagnostic file/line
    // are per-TU state, so they are cleared on both paths. The key is
    // compared on every call -- never a bare "already built" boolean --
    // so a second program in this process (aster test) rebuilds.
    const bool registrySharingRequested = registryKey != nullptr && !registryKey->empty();
    const bool registryHit = registrySharingRequested && g_cnSharedRegistry.built &&
                             g_cnSharedRegistry.key == *registryKey;
    if (!registryHit) {
        cnClearRegistryEntryTables();
    } else {
        // B-P4: a previous TU (per-source build) or test program (one process
        // lowers several) may have left another file's name behind; lowering
        // sets it per declaration below, so start clean.
        g_diagFile.clear();
        cnClearDiagLines();
    }
    // Validate literal contents before type checking or lowering.  This keeps
    // malformed string bytes from being hidden by an unrelated surrounding
    // expression error (for example `0 + "bad\\0"`).
    // Step 1: skipped when the driver already validated the merged program.
    if (!skipPreprocess) cnValidateStringLiteralsProgram(program);
    std::set<std::string> names;
    std::set<std::string> methodNames;
    std::map<std::string, Ty> methodReturns;
    std::map<std::string, CnBinding> globalBindings;
    std::map<std::string, size_t> globalIndices;
    CnStringPool stringPool;
    stringPool.globals = &globals;
    stringPool.functions = &functions;
    // Per-source runs restart the generated-name counters from a TU-specific
    // offset (merged runs keep 0, i.e. today's numbering). Names minted
    // here are only ever referenced by the TU that minted them, except the
    // string pool, which the linker remaps per input anyway.
    stringPool.next = poolSalt;
    // LIB8: only the helper counters take the helper salt (see the
    // function header); the string pool, enum tables and embed blobs
    // keep poolSalt, so their numbering stays spelling-independent.
    const uint64_t cnHelperSalt = helperSalt != 0 ? helperSalt : poolSalt;
    stringPool.nextClosure = cnHelperSalt;
    stringPool.nextInterfaceUpcast = cnHelperSalt;
    stringPool.nextEnumTable = poolSalt;
    // B-P2: the per-TU counter offset also salts embed symbols, so two
    // TUs that both embed without a recorded file name still mint
    // different symbols; the fallback file covers lowering without a
    // context (its own file is preferred whenever the expression or the
    // context carries one).
    stringPool.nextEmbed = poolSalt;
    stringPool.fallbackSourceFile = program.sourceFile;
    const bool cnPerSource = !onlySource.empty();
    // Step 2: memoize ownership per distinct source file. cnOwnsSource is
    // called once per declaration in every lowering loop; the uncached
    // version does two map finds plus up to two cnCanonicalPath calls
    // (filesystem path normalisation) per call. Ownership is a pure
    // function of the file name and the fixed owner maps, so caching it
    // per call is exact.
    std::map<std::string, bool> cnOwnsMemo;
    auto cnOwnsSource = [&](const std::string& sourceFile) {
        const auto memo = cnOwnsMemo.find(sourceFile);
        if (memo != cnOwnsMemo.end()) return memo->second;
        bool owned = false;
        if (!cnPerSource) owned = true;
        else if (sourceFile == onlySource) owned = true;
        else {
            bool decided = false;
            if (packageFileOwners) {
                const auto ownedIt = packageFileOwners->find(sourceFile);
                if (ownedIt != packageFileOwners->end()) {
                    owned = ownedIt->second == onlySource;
                    decided = true;
                }
            }
            // P1-3: same rule for file imports: an imported file's
            // declarations are emitted by the listed TU that (transitively)
            // imports it, so they are emitted exactly once. Keys/values
            // are canonical paths, so compare canonically against the TU path.
            if (!decided && fileImportOwners) {
                const auto ownedImp = fileImportOwners->find(cnCanonicalPath(sourceFile));
                if (ownedImp != fileImportOwners->end()) {
                    owned = cnCanonicalPath(ownedImp->second) == cnCanonicalPath(onlySource);
                    decided = true;
                }
            }
            // A declaration without provenance cannot be attributed to
            // another TU; emitting it everywhere it is needed is the
            // fail-loud choice (a duplicate is a link error, a missing
            // definition is too).
            if (!decided) owned = sourceFile.empty();
        }
        cnOwnsMemo.emplace(sourceFile, owned);
        return owned;
    };
    // Step 2: per-call index over the merged program. Pure-emission loops
    // iterate only this TU's own declarations, in program order (identical
    // emission order: the old loops visited in program order and skipped
    // the rest). Loops that can throw on a FOREIGN declaration (duplicate
    // checks, field-initializer validation) deliberately keep their
    // whole-program walk: restricting them would change which TU reports
    // the error and, in --verbose mode, which "compiled" lines print
    // before it.
    std::vector<const aster_cn::MethodDeclaration*> cnOwnMethods;
    std::vector<const aster_cn::Statement*> cnOwnGlobals;
    std::vector<const aster_cn::ClassDeclaration*> cnOwnClasses;
    std::vector<std::pair<const aster_cn::ClassDeclaration*, const aster_cn::MethodDeclaration*>> cnOwnClassMethods;
    std::map<std::string, const aster_cn::ClassDeclaration*> cnClassByName;
    for (const auto& method : program.methods)
        if (cnOwnsSource(method.sourceFile)) cnOwnMethods.push_back(&method);
    for (const auto& declaration : program.globals)
        if (cnOwnsSource(declaration.sourceFile)) cnOwnGlobals.push_back(&declaration);
    for (const auto& declaration : program.classes) {
        cnClassByName.emplace(declaration.name, &declaration);
        if (cnOwnsSource(declaration.sourceFile)) cnOwnClasses.push_back(&declaration);
        for (const auto& method : declaration.methods)
            if (cnOwnsSource(method.sourceFile)) cnOwnClassMethods.emplace_back(&declaration, &method);
    }
    bool hasMain = false;
    functions.reserve(program.methods.size() + 8);
    // Registry-sharing step 2: the registration block (defined just above
    // as cnBuildRegistryFront + cnBuildRegistryBack) runs once per TU from
    // exactly the point it used to occupy. Four paths, all with the same
    // loops in the same order:
    //   - front hit: skip the shared front; refill this TU's methodReturns
    //     top-level and class-method return types (the front's method loops
    //     filled them on the build TU; the C-1 loop below refills the
    //     top-level ones again, as today) and run the per-TU back. Step 3:
    //     the front is normally built once by the parent before the TU
    //     loop and inherited by fork workers (or read inline by --jobs 1);
    //     a 0-compiled build never builds it, because the driver gate
    //     (decl dirty set) leaves the key unset when no TU will lower.
    //   - sharing requested, front not built for this key: try to build
    //     the front once, then run the back for this TU. This lazy build
    //     is the fallback for callers that set a key without a parent
    //     pre-build; in a project build the parent normally already
    //     built it, so this branch fires only when a TU lowers without
    //     a pre-build -- e.g. a decl-clean TU whose .o went missing
    //     after the gate ran, or a non-project caller.
    //   - front build throws (R6): discard the front and rebuild per-TU,
    //     so the first dirty TU re-reports the error exactly as today
    //     (nothing was printed yet, and the entry tables are re-cleared
    //     before the full rebuild, so a half-built front cannot leak in).
    //     Back errors are not caught here: they already surface from this
    //     TU with today's timing and attribution.
    //   - sharing off: today's full per-TU rebuild.
    bool registryDone = false;
    if (registryHit) {
        for (const auto& method : program.methods)
            methodReturns[method.name] = cnBackendType(method.returnType, method.line, method.column);
        // Class-method ABI return types too, with the front's own key
        // (functionName): the front's class-method loop filled them on
        // the build TU, and the field-initializer loop below reads them
        // for this TU.
        for (const auto& declaration : program.classes) {
            const int sid = g_cnClassIndex.at(declaration.name);
            for (const auto& method : declaration.methods)
                methodReturns[g_cnClassMethods.at(sid).at(method.name).functionName] =
                    g_cnClassMethods.at(sid).at(method.name).returnType;
        }
        cnBuildRegistryBack(program, globals, functions, names, methodReturns,
                            globalBindings, stringPool, cnOwnsSource);
        registryDone = true;
    } else if (registrySharingRequested) {
        try {
            cnBuildRegistryFront(program, methodReturns);
            g_cnSharedRegistry.built = true;
            g_cnSharedRegistry.key = *registryKey;
            cnRegistryCapture();
        } catch (...) {
            g_cnSharedRegistry = CnSharedRegistry{};
            cnClearRegistryEntryTables();
            cnBuildRegistry(program, globals, functions, names, methodReturns,
                            globalBindings, stringPool, cnOwnsSource);
            registryDone = true;
        }
        if (!registryDone) {
            cnBuildRegistryBack(program, globals, functions, names, methodReturns,
                                globalBindings, stringPool, cnOwnsSource);
            registryDone = true;
        }
    }
    if (!registryDone)
        cnBuildRegistry(program, globals, functions, names, methodReturns,
                        globalBindings, stringPool, cnOwnsSource);
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        CnLoweringContext fieldContext;
        fieldContext.globals = &globalBindings;
        fieldContext.methodReturns = &methodReturns;
        fieldContext.methodSignatures = &g_cnFunctionSignatures;
        fieldContext.strings = &stringPool;
        fieldContext.sourceLanguages = sourceLanguages;
        fieldContext.countCheck = countCheck;
        fieldContext.thisType = Ty::ptrTo(sid);
        fieldContext.currentClassId = sid;
        fieldContext.sourceFile = declaration.sourceFile;
        fieldContext.scopes.emplace_back();
        fieldContext.scopes.back()["__aster_cn_this"] = CnBinding{Ty::ptrTo(sid), false, 0};
        const auto base = g_cnClassBase.find(sid);
        if (base != g_cnClassBase.end()) fieldContext.superType = Ty::ptrTo(base->second);
        for (const auto& field : declaration.fields) {
            if (!field.hasInitializer) continue;
            CnLoweringContext initializerContext = fieldContext;
            initializerContext.sourceFile = field.sourceFile;
            if (field.isStatic) {
                initializerContext.thisType = Ty::Void;
                initializerContext.superType = Ty::Void;
                initializerContext.scopes.back().erase("__aster_cn_this");
            }
            const Ty target = cnBackendType(field.typeName, field.line, field.column);
            const uint32_t arrayLength = cnClassFieldArrayLength(field);
            if (arrayLength != 0) {
                if (field.initializer.kind != "ArrayLiteral")
                    throw Error(loc(field.line, field.column,
                                    "a fixed array field initializer must be an array literal"));
                if (field.initializer.children.size() != arrayLength)
                    throw Error(loc(field.line, field.column,
                                    "array field initializer length does not match declared array length"));
                for (const auto& element : field.initializer.children)
                    cnValidateClassFieldInitializerValue(element, field, target,
                                                         initializerContext);
            } else {
                cnValidateClassFieldInitializerValue(field.initializer, field, target,
                                                     initializerContext);
            }
        }
    }
    // Step 2: iterate only this TU's own (class, method) pairs, in program
    // order (the old nested loops visited in the same order and skipped
    // foreign methods with the continue, now gone).
    for (const auto& classMethod : cnOwnClassMethods) {
        const aster_cn::ClassDeclaration& declaration = *classMethod.first;
        const aster_cn::MethodDeclaration& method = *classMethod.second;
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        {
            const CnClassMethodInfo& methodInfo = g_cnClassMethods.at(sid).at(method.name);
            Function function;
            function.name = methodInfo.functionName;
            function.sourceFile = !method.sourceFile.empty() ? method.sourceFile : declaration.sourceFile;
            function.line = method.line;
            function.col = method.column;
            function.retType = methodInfo.returnType;
            function.returnPtr = function.retType.k == Ty::Ptr;
            function.returnBool = function.retType == Ty::Bool;
            function.returnIsFunc = methodInfo.returnIsFunc;
            function.returnFuncSig = methodInfo.returnFuncSig;
            function.returnReturnIsFunc = methodInfo.returnReturnIsFunc;
            function.returnReturnFuncSig = methodInfo.returnReturnFuncSig;
            std::set<std::string> parameterNames;
            if (!methodInfo.isStatic) {
                function.params.push_back("__aster_cn_this");
                function.paramTypes.push_back(Ty::ptrTo(sid));
                function.paramPtr.push_back(true);
                function.paramBool.push_back(false);
                function.paramDims.emplace_back();
                function.paramFuncSig.emplace_back();
                function.paramIsFunc.push_back(false);
                // v0.23.82-dev [fv]: keep the return vectors aligned with
                // the signature vectors — the receiver is not a fn, so the
                // return slot stays empty.
                function.paramReturnFuncSig.emplace_back();
                function.paramReturnIsFunc.push_back(false);
                parameterNames.insert("__aster_cn_this");
            }
            CnLoweringContext loweringContext;
            loweringContext.globals = &globalBindings;
            loweringContext.methodReturns = &methodReturns;
            loweringContext.methodSignatures = &g_cnFunctionSignatures;
            loweringContext.strings = &stringPool;
            loweringContext.sourceLanguages = sourceLanguages;
            loweringContext.countCheck = countCheck;
            loweringContext.returnType = methodInfo.returnType;
            loweringContext.currentClassId = sid;
            loweringContext.sourceFile = method.sourceFile;
            if (!methodInfo.isStatic) {
                loweringContext.thisType = Ty::ptrTo(sid);
                const auto base = g_cnClassBase.find(sid);
                if (base != g_cnClassBase.end())
                    loweringContext.superType = Ty::ptrTo(base->second);
            }
            loweringContext.scopes.emplace_back();
            if (!methodInfo.isStatic)
                loweringContext.scopes.back()["__aster_cn_this"] = CnBinding{Ty::ptrTo(sid), false, 0};
            for (const auto& parameter : method.parameters) {
                if (!parameterNames.insert(parameter.name).second)
                    throw Error(loc(method.line, method.column,
                                    "duplicate parameter name in class method " + method.name + ": " + parameter.name));
                std::vector<uint32_t> parameterDims;
                const Ty type = cnParameterType(parameter, method.line, method.column,
                                                &parameterDims);
                const bool isArray = !parameterDims.empty();
                const Ty valueType = isArray ? ptrElemType(type) : type;
                FuncSig parameterSignature;
                bool isFunc = cnPointerElementFunctionSignature(parameter.typeName, type,
                                                                method.line, method.column,
                                                                parameterSignature);
                // v0.23.82-dev [fv]: the parameter's return slot beside its
                // own signature, so a call through the parameter is checked
                // for what it returns.
                FuncSig parameterReturnSignature;
                bool isReturnFunc = cnVariableReturnFunctionSignature(parameter.typeName, type,
                                                                      method.line, method.column,
                                                                      parameterReturnSignature);
                CnBinding binding{valueType, isArray,
                                  isArray ? parameterDims.front() : 0};
                binding.isFunc = isFunc;
                binding.funcSig = parameterSignature;
                binding.returnFuncSig = parameterReturnSignature;
                binding.returnIsFunc = isReturnFunc;
                loweringContext.scopes.back()[parameter.name] = binding;
                function.params.push_back(parameter.name);
                function.paramTypes.push_back(type);
                function.paramPtr.push_back(isArray || type.k == Ty::Ptr);
                function.paramBool.push_back(!isArray && type == Ty::Bool);
                function.paramDims.push_back(std::move(parameterDims));
                function.paramFuncSig.push_back(parameterSignature);
                function.paramIsFunc.push_back(isFunc);
                function.paramReturnFuncSig.push_back(parameterReturnSignature);
                function.paramReturnIsFunc.push_back(isReturnFunc);
            }
            if (methodInfo.hasExplicitParentConstructorCall) {
                const int baseClassId = g_cnClassBase.at(sid);
                const CnClassMethodInfo* baseConstructor =
                    cnFindClassConstructor(baseClassId);
                for (size_t index = 0;
                     index < methodInfo.parentConstructorArguments.size(); ++index) {
                    const auto& argument = methodInfo.parentConstructorArguments[index];
                    if (cnParentConstructorArgumentUsesThisOrSuper(argument))
                        throw Error(loc(argument.line, argument.column,
                                        "parent constructor arguments cannot use this or super"));
                    const Ty actual = cnExpressionType(argument, loweringContext);
                    if (baseConstructor &&
                        cnIsInterfaceType(baseConstructor->parameterTypes[index]) &&
                        actual != baseConstructor->parameterTypes[index] &&
                        argument.kind != "NullLiteral" &&
                        (!tyIsPtrToStruct(actual) ||
                         !g_cnClassIndex.count(structOf(actual.sid).name) ||
                         cnClassImplementationForInterface(
                             actual.sid,
                             structOf(baseConstructor->parameterTypes[index].sid).name) < 0))
                        throw Error(loc(argument.line, argument.column,
                                        "cannot convert " + tyNameFull(actual) + " to interface " +
                                        structOf(baseConstructor->parameterTypes[index].sid).name));
                }
            }
            std::vector<aster_cn::Statement> methodBody = method.body;
            if (methodInfo.hasExplicitParentConstructorCall && !methodBody.empty())
                methodBody.erase(methodBody.begin());
            function.body = cnStatementsToAster(methodBody, loweringContext);
            if (function.body.empty() && !method.isConstructor)
                throw Error(loc(method.line, method.column, "class method body cannot be empty: " + method.name));
            functions.push_back(std::move(function));
        }
    }
    // C-1 (P9): an `extern fn` declaration of a function defined in
    // another project source is the same symbol, not a duplicate. The
    // merged program carries both the declaration (from the importing TU)
    // and the definition (from the owning TU); per-source lowering emits
    // the declaration as an external reference in its own TU and the body
    // in the owning TU. Two definitions are still a duplicate, two
    // declarations of different signatures are a conflict, and a
    // declaration whose signature disagrees with the definition is one
    // too. The signature compares the declared return/parameter types by
    // resolved backend type, not by source spelling (B2, mirroring
    // cnGlobalDeclarationsMatch); parameter names are not compared (cf. D-16
    // derivative 2). The parser already canonicalises the two languages'
    // spellings (`整数`/`i32` -> `i32`, `字符串`/`string` -> `string`,
    // `指针`/`ptr` -> `ptr`), so the one spelling pair the old text
    // comparison got wrong is `string` vs `ptr`: the same eight-byte UTF-8
    // pointer at runtime (A-7), so an `extern` declaration spelling a text
    // parameter `string` and a definition spelling it `ptr` declare the
    // same function, not two overloads. A function-typed parameter still
    // compares its full signature (the bare backend type `ptr` does not
    // carry it), and an array parameter still compares its length.
    std::map<std::string, const aster_cn::MethodDeclaration*> firstMethodByName;
    auto methodSignaturesMatch = [](const aster_cn::MethodDeclaration& first,
                                    const aster_cn::MethodDeclaration& second) {
        FuncSig firstFunc;
        FuncSig secondFunc;
        const bool firstRetIsFunc = cnFunctionTypeSignature(
            first.returnType, firstFunc, first.line, first.column);
        const bool secondRetIsFunc = cnFunctionTypeSignature(
            second.returnType, secondFunc, second.line, second.column);
        if (firstRetIsFunc != secondRetIsFunc) return false;
        if (firstRetIsFunc) {
            if (!tyFuncSigEquivalent(firstFunc, secondFunc)) return false;
        } else if (!tyTextPtrEquivalent(
                       cnBackendType(first.returnType, first.line, first.column),
                       cnBackendType(second.returnType, second.line, second.column))) {
            return false;
        }
        if (first.parameters.size() != second.parameters.size()) return false;
        for (size_t index = 0; index < first.parameters.size(); ++index) {
            const aster_cn::Parameter& firstParam = first.parameters[index];
            const aster_cn::Parameter& secondParam = second.parameters[index];
            FuncSig firstParamFunc;
            FuncSig secondParamFunc;
            const bool firstIsFunc = cnFunctionTypeSignature(
                firstParam.typeName, firstParamFunc, first.line, first.column);
            const bool secondIsFunc = cnFunctionTypeSignature(
                secondParam.typeName, secondParamFunc, second.line, second.column);
            if (firstIsFunc != secondIsFunc) return false;
            if (firstIsFunc) {
                if (!tyFuncSigEquivalent(firstParamFunc, secondParamFunc)) return false;
                continue;
            }
            std::vector<uint32_t> firstDims;
            std::vector<uint32_t> secondDims;
            const Ty firstType =
                cnParameterType(firstParam, first.line, first.column, &firstDims);
            const Ty secondType =
                cnParameterType(secondParam, second.line, second.column, &secondDims);
            if (!tyTextPtrEquivalent(firstType, secondType)) return false;
            if (firstDims != secondDims) return false;
        }
        return true;
    };
    for (const auto& method : program.methods) {
        cnSetDiagnosticFile(method.sourceFile);  // B-P4
        const auto seen = firstMethodByName.find(method.name);
        if (seen != firstMethodByName.end()) {
            const aster_cn::MethodDeclaration& first = *seen->second;
            const bool eitherExternal = first.isExternal || method.isExternal;
            if (!eitherExternal || !methodSignaturesMatch(first, method))
                throw Error(loc(method.line, method.column, "duplicate method declaration: " + method.name));
        } else {
            firstMethodByName[method.name] = &method;
            methodNames.insert(method.name);
        }
        names.insert(method.name);
        methodReturns[method.name] = cnBackendType(method.returnType, method.line, method.column);
    }
    for (const auto& classEntry : g_cnClassMethods)
        for (const auto& methodEntry : classEntry.second) {
            if (methodNames.count(methodEntry.second.functionName))
                throw Error("class method symbol conflicts with a top-level method: " +
                            methodEntry.second.functionName);
            names.insert(methodEntry.second.functionName);
        }
    // B-P3: earlier top-level globals by source name and by emitted
    // symbol name (an `extern` declaration's ASCII symbol). Only strictly
    // earlier declarations are in here, so a declaration never matches
    // itself — a first `extern let` still conflicts with a method of the
    // same name.
    std::map<std::string, const aster_cn::Statement*> priorGlobalBySymbol;
    for (const auto& declaration : program.globals) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const bool isConstant = declaration.kind == "ConstantDeclaration";
        const bool cnOwnGlobal = cnOwnsSource(declaration.sourceFile);
        if (!isConstant && declaration.kind != "VariableDeclaration")
            throw Error(loc(declaration.line, declaration.column,
                            "unsupported top-level declaration: " + declaration.kind));
        if (declaration.typeName.empty())
            throw Error(loc(declaration.line, declaration.column,
                            "a global declaration needs an explicit type"));
        if (declaration.arrayDimensions.size() > 1)
            throw Error(loc(declaration.line, declaration.column,
                            "the current compiler backend supports one-dimensional global arrays"));
        // B-P3: a clash with an earlier top-level global is excused when
        // the two declarations are the same symbol (an `extern let`
        // declaration plus its definition, cf. P9 for methods). A clash
        // with anything else — a method, an enum constant, or a global of
        // a different type — is still a conflict. The name arm covers a
        // same-name pair; the symbol arm covers a cross-language pair,
        // whose declaration carries the definition's ASCII symbol as its
        // external name under a different source name.
        const auto priorName = priorGlobalBySymbol.find(declaration.name);
        const bool nameIsPairedGlobal =
            priorName != priorGlobalBySymbol.end() &&
            cnGlobalDeclarationsMatch(*priorName->second, declaration);
        const auto priorSymbol = declaration.isExternal
            ? priorGlobalBySymbol.find(declaration.externalName)
            : priorGlobalBySymbol.end();
        const bool symbolIsPairedGlobal =
            priorSymbol != priorGlobalBySymbol.end() &&
            cnGlobalDeclarationsMatch(*priorSymbol->second, declaration);
        if ((!nameIsPairedGlobal && names.count(declaration.name)) ||
            g_enumConsts.count(declaration.name) ||
            (declaration.isExternal && !symbolIsPairedGlobal &&
             names.count(declaration.externalName)))
            throw Error(loc(declaration.line, declaration.column,
                            "global declaration conflicts with another declaration: " + declaration.name));
        priorGlobalBySymbol.emplace(declaration.name, &declaration);
        if (declaration.isExternal && declaration.externalName != declaration.name)
            priorGlobalBySymbol.emplace(declaration.externalName, &declaration);
        const Ty type = cnBackendType(declaration.typeName, declaration.line, declaration.column);
        if (type == Ty::Void || cnIsStringView(type))
            throw Error(loc(declaration.line, declaration.column,
                            "global declaration type is not supported by the current compiler backend"));
        uint32_t arrayLength = 0;
        if (!declaration.arrayDimensions.empty()) {
            Expr::LitSuffix suffix = Expr::LSNone;
            const uint64_t length = cnIntegerValue(declaration.arrayDimensions.front(), suffix,
                                                   declaration.line, declaration.column);
            if (suffix != Expr::LSNone || length == 0 || length > kMaxNonFrameArrayElements)
                throw Error(loc(declaration.line, declaration.column,
                                "global array length must be between 1 and "+std::to_string(kMaxNonFrameArrayElements)));
            arrayLength = static_cast<uint32_t>(length);
        }
        if (isConstant && !declaration.hasExpression)
            throw Error(loc(declaration.line, declaration.column, "a constant needs an initializer"));
        if (!declaration.isExternal && tyIsStruct(type) && !declaration.hasExpression &&
            cnStructHasStringField(type))
            throw Error(loc(declaration.line, declaration.column,
                            "an uninitialized global struct cannot contain string fields: " +
                            declaration.name));
        // Step 2: one function-type parse per global (it was parsed twice:
        // once for the emitted Global, once for the binding), and the
        // emitted Global is only built when this TU owns it. The checks
        // above still run for every global, so duplicate/conflict errors
        // are unchanged; the mangled name is still computed for an
        // `extern` declaration (its symbol takes part in the conflict
        // check below) and for an owned definition.
        FuncSig globalSignature;
        bool globalIsFunc = cnPointerElementFunctionSignature(declaration.typeName, type,
                                                              declaration.line, declaration.column,
                                                              globalSignature);
        // v0.23.82-dev [fv]: the return slot beside funcSig, so a call
        // through this global is checked for what it returns.
        FuncSig globalReturnSignature;
        bool globalIsReturnFunc = cnVariableReturnFunctionSignature(declaration.typeName, type,
                                                                    declaration.line, declaration.column,
                                                                    globalReturnSignature);
        const std::string globalEmittedName =
            (cnOwnGlobal || declaration.isExternal)
                ? cnMangleAbiSymbol(declaration.isExternal ? declaration.externalName
                                                           : declaration.name)
                : std::string();
        Global global;
        if (cnOwnGlobal) {
            // C-IMP-4 (§3.6): the emitted object symbol is the mangled ABI name;
            // the source spelling stays in sourceName for DWARF.
            global.name = globalEmittedName;
            global.sourceName = declaration.name;
            global.external = declaration.isExternal;
            global.ty = type;
            global.align = tyAlign(type);
            global.isBool = type == Ty::Bool;
            global.isString = false;
            global.isConst = isConstant;
            global.isFunc = globalIsFunc;
            global.funcSig = globalSignature;
            global.returnFuncSig = globalReturnSignature;
            global.returnIsFunc = globalIsReturnFunc;
            if (arrayLength != 0) {
                global.isArray = true;
                global.count = arrayLength;
                global.dims.push_back(arrayLength);
            }
        }
        // B-P3: a definition owns the index. When a pair reaches this
        // loop definition-first, the later `extern` declaration must not
        // move the index onto the external reference, or the initializer
        // pass below would write the initializer onto the reference
        // (which codegen skips) and the definition would stay
        // zero-initialized. An `extern`-only global still records its own
        // index, so the initializer pass's lookup finds it.
        if (cnOwnGlobal && (!declaration.isExternal || !globalIndices.count(declaration.name)))
            globalIndices[declaration.name] = globals.size();
        CnBinding globalBinding{type, arrayLength != 0, arrayLength};
        globalBinding.isFunc = globalIsFunc;
        globalBinding.funcSig = globalSignature;
        globalBinding.returnFuncSig = globalReturnSignature;
        globalBinding.returnIsFunc = globalIsReturnFunc;
        globalBindings[declaration.name] = globalBinding;
        names.insert(declaration.name);
        if (declaration.isExternal) names.insert(globalEmittedName);
        if (cnOwnGlobal) globals.push_back(std::move(global));
    }
    // Step 2: iterate only this TU's own classes, in program order.
    for (const auto& declarationPtr : cnOwnClasses) {
        const aster_cn::ClassDeclaration& declaration = *declarationPtr;
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        for (const auto& field : declaration.fields) {
            if (!field.isStatic) continue;
            const CnStaticClassFieldInfo& info =
                g_cnClassStaticFields.at(sid).at(field.name);
            if (!names.insert(info.globalName).second)
                throw Error(loc(field.line, field.column,
                                "static field storage name conflicts with another declaration"));
            Global global;
            global.name = info.globalName;
            global.ty = info.type;
            global.align = tyAlign(info.type);
            global.isBool = info.type == Ty::Bool;
            global.isFunc = info.isFunc;
            global.funcSig = info.funcSig;
            // v0.23.82-dev [fv]: the return slot from the field info, so a
            // call through the static field's global is checked for what
            // it returns.
            global.returnFuncSig = info.returnFuncSig;
            global.returnIsFunc = info.returnIsFunc;
            if (info.arrayLength != 0) {
                global.isArray = true;
                global.count = info.arrayLength;
                global.dims.push_back(info.arrayLength);
            }
            globalIndices[global.name] = globals.size();
            globals.push_back(std::move(global));
            const size_t index = globalIndices.at(info.globalName);
            if (!field.hasInitializer && info.type.isString) {
                globals[index].runtimeInit = true;
                if (info.arrayLength != 0) {
                    for (uint32_t element = 0; element < info.arrayLength; ++element) {
                        Stmt assignment(Stmt::IndexAssign);
                        assignment.name = info.globalName;
                        assignment.line = field.line;
                        assignment.col = field.column;
                        assignment.idx.reset(new Expr(Expr::Num, element));
                        assignment.expr = cnEmptyStringValue(
                            &stringPool, field.line, field.column);
                        assignment.isArrayInit = true;
                        globals[index].runtimeInitStatements.push_back(
                            std::move(assignment));
                    }
                } else {
                    globals[index].initExpr = cnEmptyStringValue(
                        &stringPool, field.line, field.column);
                }
            } else if (!field.hasInitializer && info.type.k == Ty::Enum) {
                E value = cnEnumDefaultValue(info.type, field.line, field.column);
                int64_t folded = 0;
                if (!constantInteger(*value, folded))
                    throw Error(loc(field.line, field.column,
                                    "enum has no constant default value"));
                globals[index].init = static_cast<int32_t>(folded);
            } else if (!field.hasInitializer && tyIsStruct(info.type)) {
                globals[index].rawData = cnStructDefaultImage(
                    info.type, field.line, field.column);
                const bool allZero = std::all_of(
                    globals[index].rawData.begin(), globals[index].rawData.end(),
                    [](uint8_t byte) { return byte == 0; });
                globals[index].init = allZero ? 0 : 1;
            }
        }
    }
    CnLoweringContext globalContext;
    globalContext.globals = &globalBindings;
    globalContext.methodReturns = &methodReturns;
    globalContext.methodSignatures = &g_cnFunctionSignatures;
    globalContext.strings = &stringPool;
    globalContext.sourceLanguages = sourceLanguages;
    globalContext.countCheck = countCheck;
    globalContext.returnType = Ty::Void;
    globalContext.sourceFile = program.sourceFile;
    globalContext.scopes.emplace_back();
    for (const auto& declaration : program.classes) {
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        const int sid = g_cnClassIndex.at(declaration.name);
        for (const auto& field : declaration.fields) {
            if (!field.isStatic || !field.hasInitializer) continue;
            const CnStaticClassFieldInfo& info =
                g_cnClassStaticFields.at(sid).at(field.name);
            if (cnPerSource && !cnOwnsSource(declaration.sourceFile)) continue;
            CnLoweringContext initializerContext = globalContext;
            initializerContext.currentClassId = sid;
            initializerContext.sourceFile = field.sourceFile;
            const size_t index = globalIndices.at(info.globalName);
            if (info.arrayLength != 0) {
                if (field.initializer.kind != "ArrayLiteral")
                    throw Error(loc(field.line, field.column,
                                    "a static array initializer must be an array literal"));
                if (field.initializer.children.size() != info.arrayLength)
                    throw Error(loc(field.line, field.column,
                                    "static array initializer length does not match its declaration"));
                const uint32_t elementSize = tySize(info.type);
                if (info.type.isString) {
                    globals[index].runtimeInit = true;
                    for (size_t element = 0;
                         element < field.initializer.children.size(); ++element) {
                        const auto& sourceElement = field.initializer.children[element];
                        const Ty actual = cnExpressionType(sourceElement, initializerContext);
                        if (actual != info.type)
                            throw Error(loc(sourceElement.line, sourceElement.column,
                                            "static string array element initializer type mismatch"));
                        Stmt assignment(Stmt::IndexAssign);
                        assignment.name = info.globalName;
                        assignment.line = sourceElement.line;
                        assignment.col = sourceElement.column;
                        assignment.idx.reset(new Expr(Expr::Num, element));
                        assignment.expr = cnExpressionToAster(sourceElement,
                                                              &stringPool,
                                                              &initializerContext);
                        assignment.isArrayInit = true;
                        globals[index].runtimeInitStatements.push_back(
                            std::move(assignment));
                    }
                    continue;
                }
                if (info.isFunc) {
                    globals[index].runtimeInit = true;
                    for (size_t element = 0;
                         element < field.initializer.children.size(); ++element) {
                        const auto& sourceElement = field.initializer.children[element];
                        FuncSig actualSignature;
                        if (!cnFunctionValueSignature(sourceElement, initializerContext,
                                                      actualSignature) ||
                            !cnFunctionSignaturesMatch(info.funcSig, actualSignature))
                            throw Error(loc(sourceElement.line, sourceElement.column,
                                            "static function pointer array element signature mismatch"));
                        // v0.23.82-dev [fv-init] (A): and one order deeper
                        // — when the element type itself returns a fn, the
                        // element initializer's R has to match the field's
                        // return signature too, under the same message.
                        FuncSig actualReturnSignature;
                        if (info.returnIsFunc &&
                            cnInitializerReturnFunctionSignature(sourceElement, initializerContext,
                                                                 actualReturnSignature) &&
                            !cnFunctionSignaturesMatch(info.returnFuncSig, actualReturnSignature))
                            throw Error(loc(sourceElement.line, sourceElement.column,
                                            "static function pointer array element signature mismatch"));
                        Stmt assignment(Stmt::IndexAssign);
                        assignment.name = info.globalName;
                        assignment.line = sourceElement.line;
                        assignment.col = sourceElement.column;
                        assignment.idx.reset(new Expr(Expr::Num, element));
                        assignment.expr = cnExpressionToAster(sourceElement,
                                                              &stringPool,
                                                              &initializerContext);
                        assignment.isArrayInit = true;
                        globals[index].runtimeInitStatements.push_back(
                            std::move(assignment));
                    }
                    continue;
                }
                if (tyIsStruct(info.type)) {
                    for (const auto& element : field.initializer.children) {
                        E value = cnExpressionToAster(element, &stringPool,
                                                       &initializerContext);
                        const std::vector<uint8_t> image = cnStructConstantImage(
                            info.type, element, *value, initializerContext,
                            info.globalName);
                        globals[index].rawData.insert(globals[index].rawData.end(),
                                                      image.begin(), image.end());
                    }
                    const bool allZero = std::all_of(
                        globals[index].rawData.begin(), globals[index].rawData.end(),
                        [](uint8_t byte) { return byte == 0; });
                    globals[index].init = allZero ? 0 : 1;
                    continue;
                }
                globals[index].rawData.reserve(size_t(info.arrayLength) * elementSize);
                for (const auto& element : field.initializer.children) {
                    E value = cnExpressionToAster(element, &stringPool,
                                                  &initializerContext);
                    const Ty actual = cnExpressionType(element, initializerContext);
                    const uint64_t bits = cnConstantScalarBits(
                        info.type, actual, *value, element.line, element.column);
                    for (uint32_t byte = 0; byte < elementSize; ++byte)
                        globals[index].rawData.push_back(
                            static_cast<uint8_t>(bits >> (byte * 8)));
                }
                continue;
            }
            std::vector<Stmt> prefix;
            E value = cnLowerStatementExpressionAs(
                field.initializer, info.type, &stringPool, initializerContext, prefix);
            if (!prefix.empty())
                throw Error(loc(field.line, field.column,
                                "static field initializer requires unsupported setup statements"));
            globals[index].runtimeInit = true;
            globals[index].initExpr = std::move(value);
        }
    }
    // Step 2: iterate only this TU's own globals, in program order.
    for (const auto& declarationPtr : cnOwnGlobals) {
        const aster_cn::Statement& declaration = *declarationPtr;
        cnSetDiagnosticFile(declaration.sourceFile);  // B-P4
        if (cnPerSource) globalContext.sourceFile = declaration.sourceFile;
        const size_t index = globalIndices.at(declaration.name);
        if (declaration.isExternal) continue;
        if (declaration.hasExpression) {
            const Ty target = globals[index].ty;
            if (tyIsStruct(target) && !globals[index].isArray) {
                if (cnExpressionNeedsInterfaceConversion(declaration.expression, target,
                                                         globalContext)) {
                    if (globals[index].isConst)
                        throw Error(loc(declaration.line, declaration.column,
                                        "an interface conversion cannot initialize a constant global"));
                    globals[index].runtimeInit = true;
                    globals[index].initExpr = cnExpressionToAsterAs(
                        declaration.expression, target, &stringPool, &globalContext);
                    continue;
                }
                E value = cnExpressionToAster(declaration.expression, &stringPool, &globalContext);
                globals[index].rawData = cnStructConstantImage(
                    target, declaration.expression, *value, globalContext, declaration.name);
                const bool allZero = std::all_of(globals[index].rawData.begin(),
                                                 globals[index].rawData.end(),
                                                 [](uint8_t byte) { return byte == 0; });
                globals[index].init = allZero ? 0 : 1;
                continue;
            }
            if (globals[index].isArray && declaration.expression.kind == "ArrayLiteral") {
                const auto& elements = declaration.expression.children;
                if (elements.size() != globals[index].count)
                    throw Error(loc(declaration.line, declaration.column,
                                    "global array literal length does not match its declared length"));
                if (target.isString) {
                    globals[index].runtimeInit = true;
                    for (size_t element = 0; element < elements.size(); ++element) {
                        const auto& sourceElement = elements[element];
                        const Ty actual = cnExpressionType(sourceElement, globalContext);
                        if (actual != target)
                            throw Error(loc(sourceElement.line, sourceElement.column,
                                            "global string array element initializer type mismatch"));
                        Stmt assignment(Stmt::IndexAssign);
                        // C-IMP-4 (§3.6): the runtime init statement names
                        // the global through its ABI symbol, as Sema's
                        // `globalNames` does.
                        assignment.name = globals[index].name;
                        assignment.line = sourceElement.line;
                        assignment.col = sourceElement.column;
                        assignment.idx.reset(new Expr(Expr::Num, element));
                        assignment.expr = cnExpressionToAster(sourceElement,
                                                              &stringPool,
                                                              &globalContext);
                        assignment.isArrayInit = true;
                        globals[index].runtimeInitStatements.push_back(
                            std::move(assignment));
                    }
                    continue;
                }
                if (tyIsStruct(target)) {
                    globals[index].rawData.reserve(
                        size_t(globals[index].count) * tySize(target));
                    for (const auto& element : elements) {
                        E value = cnExpressionToAster(element, &stringPool, &globalContext);
                        const std::vector<uint8_t> image = cnStructConstantImage(
                            target, element, *value, globalContext, declaration.name);
                        globals[index].rawData.insert(globals[index].rawData.end(),
                                                      image.begin(), image.end());
                    }
                    const bool allZero = std::all_of(
                        globals[index].rawData.begin(), globals[index].rawData.end(),
                        [](uint8_t byte) { return byte == 0; });
                    globals[index].init = allZero ? 0 : 1;
                    continue;
                }
                const uint32_t elementSize = tySize(target);
                globals[index].rawData.reserve(size_t(globals[index].count) * elementSize);
                for (const auto& element : elements) {
                    E value = cnExpressionToAster(element, &stringPool, &globalContext);
                    const Ty actual = cnExpressionType(element, globalContext);
                    const uint64_t bits = cnConstantScalarBits(target, actual, *value,
                                                               element.line, element.column);
                    for (uint32_t byte = 0; byte < elementSize; ++byte)
                        globals[index].rawData.push_back(static_cast<uint8_t>(bits >> (byte * 8)));
                }
            } else {
                if (!globals[index].isArray && declaration.expression.kind == "ArrayLiteral")
                    throw Error(loc(declaration.line, declaration.column,
                                    "array literal requires a fixed-length global array"));
                E value = cnExpressionToAster(declaration.expression, &stringPool, &globalContext);
                if (!globals[index].isConst && !globals[index].isArray) {
                    globals[index].runtimeInit = true;
                    globals[index].initExpr = std::move(value);
                    continue;
                }
                const Ty actual = cnExpressionType(declaration.expression, globalContext);
                const uint64_t bits = cnConstantScalarBits(target, actual, *value,
                                                           declaration.line, declaration.column);
                if (globals[index].isArray) {
                    const uint32_t elementSize = tySize(target);
                    globals[index].rawData.reserve(size_t(globals[index].count) * elementSize);
                    for (uint32_t element = 0; element < globals[index].count; ++element)
                        for (uint32_t byte = 0; byte < elementSize; ++byte)
                            globals[index].rawData.push_back(static_cast<uint8_t>(bits >> (byte * 8)));
                } else if (target == Ty::F64 || tyIs64(target)) {
                    globals[index].wideInit = bits;
                } else {
                    globals[index].init = static_cast<int32_t>(static_cast<uint32_t>(bits));
                }
            }
        } else if (globals[index].ty.isString) {
            globals[index].runtimeInit = true;
            if (globals[index].isArray) {
                for (uint32_t element = 0; element < globals[index].count; ++element) {
                    Stmt assignment(Stmt::IndexAssign);
                    // C-IMP-4 (§3.6): see the string-array literal case above.
                    assignment.name = globals[index].name;
                    assignment.line = declaration.line;
                    assignment.col = declaration.column;
                    assignment.idx.reset(new Expr(Expr::Num, element));
                    assignment.expr = cnEmptyStringValue(
                        &stringPool, declaration.line, declaration.column);
                    assignment.isArrayInit = true;
                    globals[index].runtimeInitStatements.push_back(
                        std::move(assignment));
                }
            } else {
                E value = cnEmptyStringValue(&stringPool, declaration.line, declaration.column);
                globals[index].initExpr = std::move(value);
            }
        } else if (globals[index].ty.k == Ty::Enum) {
            E value = cnEnumDefaultValue(globals[index].ty, declaration.line, declaration.column);
            int64_t folded = 0;
            if (!constantInteger(*value, folded))
                throw Error(loc(declaration.line, declaration.column, "enum has no constant default value"));
            globals[index].init = static_cast<int32_t>(folded);
        } else if (tyIsStruct(globals[index].ty)) {
            const std::vector<uint8_t> image = cnStructDefaultImage(
                globals[index].ty, declaration.line, declaration.column);
            if (globals[index].isArray) {
                globals[index].rawData.reserve(
                    size_t(globals[index].count) * image.size());
                for (uint32_t element = 0; element < globals[index].count; ++element)
                    globals[index].rawData.insert(globals[index].rawData.end(),
                                                  image.begin(), image.end());
            } else {
                globals[index].rawData = image;
            }
            const bool allZero = std::all_of(globals[index].rawData.begin(),
                                             globals[index].rawData.end(),
                                             [](uint8_t byte) { return byte == 0; });
            globals[index].init = allZero ? 0 : 1;
        }
    }
    // Step 2: iterate only this TU's own methods, in program order.
    for (const auto& methodPtr : cnOwnMethods) {
        const aster_cn::MethodDeclaration& method = *methodPtr;
        cnSetDiagnosticFile(method.sourceFile);  // B-P4
        Function function;
        // C-IMP-4 (§3.6): the emitted object symbol is the mangled ABI name;
        // the source spelling stays in sourceName for DWARF.
        function.name = method.isExternal ? cnMangleAbiSymbol(method.externalName)
                                          : cnMangleAbiSymbol(method.name);
        function.sourceName = method.name;
        function.sourceFile = method.sourceFile;
        function.line = method.line;
        function.col = method.column;
        function.external = method.isExternal;
        function.retType = methodReturns.at(method.name);
        function.returnPtr = function.retType.k == Ty::Ptr;
        function.returnBool = function.retType == Ty::Bool;
        function.returnIsFunc = cnReturnFunctionSignature(method.returnType, function.retType,
                                                          method.line, method.column,
                                                          function.returnFuncSig);
        function.returnReturnIsFunc = cnVariableReturnFunctionSignature(method.returnType, function.retType,
                                                                        method.line, method.column,
                                                                        function.returnReturnFuncSig);
        std::set<std::string> parameterNames;
        CnLoweringContext loweringContext;
        loweringContext.globals = &globalBindings;
        loweringContext.methodReturns = &methodReturns;
        loweringContext.methodSignatures = &g_cnFunctionSignatures;
        loweringContext.strings = &stringPool;
        loweringContext.sourceLanguages = sourceLanguages;
        loweringContext.countCheck = countCheck;
        loweringContext.returnType = methodReturns.at(method.name);
        loweringContext.sourceFile = method.sourceFile;
        loweringContext.scopes.emplace_back();
        for (const auto& parameter : method.parameters) {
            if (!parameterNames.insert(parameter.name).second)
                throw Error(loc(method.line, method.column, "duplicate parameter name in method " + method.name + ": " + parameter.name));
            std::vector<uint32_t> parameterDims;
            const Ty type = cnParameterType(parameter, method.line, method.column,
                                            &parameterDims);
            const bool isArray = !parameterDims.empty();
            const Ty valueType = isArray ? ptrElemType(type) : type;
            FuncSig parameterSignature;
            bool isFunc = cnPointerElementFunctionSignature(parameter.typeName, type,
                                                            method.line, method.column,
                                                            parameterSignature);
            // v0.23.82-dev [fv]: the parameter's return slot beside its own
            // signature, so a call through the parameter is checked for
            // what it returns.
            FuncSig parameterReturnSignature;
            bool isReturnFunc = cnVariableReturnFunctionSignature(parameter.typeName, type,
                                                                  method.line, method.column,
                                                                  parameterReturnSignature);
            CnBinding binding{valueType, isArray,
                              isArray ? parameterDims.front() : 0};
            binding.isFunc = isFunc;
            binding.funcSig = parameterSignature;
            binding.returnFuncSig = parameterReturnSignature;
            binding.returnIsFunc = isReturnFunc;
            loweringContext.scopes.back()[parameter.name] = binding;
            function.params.push_back(parameter.name);
            function.paramTypes.push_back(type);
            function.paramPtr.push_back(isArray || type.k == Ty::Ptr);
            function.paramBool.push_back(!isArray && type == Ty::Bool);
            function.paramDims.push_back(std::move(parameterDims));
            function.paramFuncSig.push_back(parameterSignature);
            function.paramIsFunc.push_back(isFunc);
            function.paramReturnFuncSig.push_back(parameterReturnSignature);
            function.paramReturnIsFunc.push_back(isReturnFunc);
        }
        if (method.isExternal) {
            functions.push_back(std::move(function));
            continue;
        }
        function.body = cnStatementsToAster(method.body, loweringContext);
        if (function.body.empty())
            throw Error(loc(method.line, method.column, "method body cannot be empty: " + method.name));
        if (method.name == "main") {
            hasMain = true;
            if (function.retType != Ty::I32)
                throw Error(loc(method.line, method.column,
                    program.language == aster_cn::Language::Zh
                        ? "启动方法必须返回 整数" : "main must return i32"));
            const size_t count = function.params.size();
            const bool valid = count == 0 ||
                ((count == 2 || count == 3) && function.paramTypes[0] == Ty::I32 &&
                 function.paramTypes[1] == Ty::Ptr &&
                 (count == 2 || function.paramTypes[2] == Ty::Ptr));
            if (!valid)
                throw Error(loc(method.line, method.column,
                    program.language == aster_cn::Language::Zh
                        ? "启动方法不接受参数，或接受 (argc: 整数, argv: 指针[, envp: 指针])"
                        : "main must take no parameters, or (argc: i32, argv: ptr[, envp: ptr])"));
        }
        functions.push_back(std::move(function));
    }
    if (requireMain && !hasMain) throw Error(program.language == aster_cn::Language::Zh
        ? "程序必须定义 启动方法" : "program must define main");
    // Per-source: factories/initializers are driven by the classes
    // constructed anywhere in the merged program, not just the ones this TU
    // constructs — the defining TU emits them, other TUs get stubs.
    std::set<int> cnEffectiveConstructors;
    if (cnPerSource && forceConstructedClasses) {
        for (const auto& className : *forceConstructedClasses) {
            const auto found = g_cnClassIndex.find(className);
            if (found != g_cnClassIndex.end()) cnEffectiveConstructors.insert(found->second);
        }
    } else {
        cnEffectiveConstructors = stringPool.classConstructors;
    }
    bool cnEmitsFactoryForAny = false;
    if (cnPerSource) {
        for (const int candidate : cnEffectiveConstructors) {
            // Step 2: class lookup by name (was a linear find_if over all
            // classes per candidate).
            const auto sourceClassIt = cnClassByName.find(structOf(candidate).name);
            if (sourceClassIt != cnClassByName.end() && cnOwnsSource(sourceClassIt->second->sourceFile)) {
                cnEmitsFactoryForAny = true;
                break;
            }
        }
    }
    if (!cnEffectiveConstructors.empty() || stringPool.usesClosureEnv ||
        stringPool.usesClosureAdapter) {
        // The alloc stub is an external declaration: a TU that emits a
        // factory or uses closures needs it; a TU that only emits a base
        // initializer (which never calls alloc) does not.
        const bool cnNeedsAlloc = !cnPerSource || cnEmitsFactoryForAny ||
            stringPool.usesClosureEnv || stringPool.usesClosureAdapter;
        // B26: an `alloc` the program already declares is reused when its
        // signature matches the stub's (`alloc(n: i32) -> ptr`); the stub
        // is only injected when no declaration exists, and the conflict
        // check now runs after cnNeedsAlloc — a TU that does not need
        // alloc neither throws nor injects. A mismatched declaration
        // still throws, but only on a TU that truly needs alloc (a
        // factory TU cannot call a wrong-shaped alloc). The signature
        // comes from g_cnFunctionSignatures for a method (the usual
        // case: the standard library's `fn alloc`; globalBindings holds
        // only let/const globals, never methods) and from
        // globalBindings for a function-typed global. A TU that reuses
        // a foreign alloc gets its external declaration from
        // cnAddExternalStubs, which builds it from the same registered
        // signature; the owning TU already carries the definition.
        bool cnAllocDeclared = false;
        if (names.count("alloc")) {
            const auto declared = g_cnFunctionSignatures.find("alloc");
            if (declared != g_cnFunctionSignatures.end()) {
                cnAllocDeclared = declared->second.parameterTypes.size() == 1 &&
                    declared->second.parameterTypes[0] == Ty::I32 &&
                    declared->second.parameterDims[0].empty() &&
                    !declared->second.parameterIsFunc[0] &&
                    declared->second.returnType == Ty::Ptr;
            } else {
                const auto global = globalBindings.find("alloc");
                if (global != globalBindings.end() && global->second.isFunc)
                    cnAllocDeclared = global->second.funcSig.params.size() == 1 &&
                        global->second.funcSig.params[0] == Ty::I32 &&
                        global->second.funcSig.ret == Ty::Ptr;
            }
            if (!cnAllocDeclared && cnNeedsAlloc)
                throw Error("class construction, capturing closures, or callback adapters require the standard library alloc function; alloc is already declared");
        }
        Function allocator;
        allocator.name = "alloc";
        allocator.params = {"n"};
        allocator.paramTypes = {Ty::I32};
        allocator.paramPtr = {false};
        allocator.paramBool = {false};
        allocator.paramDims.resize(1);
        allocator.paramFuncSig.resize(1);
        allocator.paramIsFunc = {false};
        allocator.retType = Ty::Ptr;
        allocator.returnPtr = true;
        allocator.external = true;
        if (cnNeedsAlloc && !cnAllocDeclared) functions.push_back(std::move(allocator));
        names.insert("alloc");

        // C-2: a TU that lowers a callback adapter also needs the pool
        // allocator from the standard library. It is declared exactly like
        // alloc above: an external declaration, pushed only when this TU
        // needs it, and rejected when the user already declared the name.
        // usesClosureAdapter implies cnNeedsAlloc, so the push always fires
        // for an adapter TU; the gate mirrors alloc for per-source mode.
        if (stringPool.usesClosureAdapter) {
            if (names.count("aster_cn_adapter_alloc"))
                throw Error("callback adapters require the standard library adapter allocator; aster_cn_adapter_alloc is already declared");
            Function adapterAllocator;
            adapterAllocator.name = "aster_cn_adapter_alloc";
            adapterAllocator.retType = Ty::Ptr;
            adapterAllocator.returnPtr = true;
            adapterAllocator.external = true;
            if (cnNeedsAlloc) functions.push_back(std::move(adapterAllocator));
            names.insert("aster_cn_adapter_alloc");
        }

        std::set<int> emittedClassInitializers;
        std::set<int> emittedClassFactories;
        while (true) {
            int sid = -1;
            for (const int candidate : cnEffectiveConstructors) {
                if (!emittedClassFactories.count(candidate)) {
                    sid = candidate;
                    break;
                }
            }
            if (sid < 0) {
                // The original loop read stringPool.classConstructors
                // live: lowering an initializer can construct a new class
                // (a parent-constructor argument is lowered here), and its
                // factory must be emitted in a later iteration. A snapshot
                // alone loses it ("call to undeclared function" for the
                // factory). Per-source mode unioned the same way: the
                // driver's AST scan covers the same expressions, so this
                // only ever fires for a construction the scan could not see.
                for (const int candidate : stringPool.classConstructors) {
                    if (!emittedClassFactories.count(candidate)) {
                        sid = candidate;
                        break;
                    }
                }
                if (sid >= 0) cnEffectiveConstructors.insert(sid);
            }
            if (sid < 0) break;
            emittedClassFactories.insert(sid);
            const std::string className = structOf(sid).name;
            // Step 2: class lookup by name (was a linear find_if).
            const auto sourceClassIt = cnClassByName.find(className);
            if (sourceClassIt == cnClassByName.end())
                throw Error("internal error: missing class declaration for constructor " + className);
            const aster_cn::ClassDeclaration* sourceClass = sourceClassIt->second;
            // B-P4: the initializer/factory errors below belong to this class's file.
            cnSetDiagnosticFile(sourceClass->sourceFile);

            std::vector<int> classChain;
            for (int current = sid;;) {
                classChain.push_back(current);
                const auto base = g_cnClassBase.find(current);
                if (base == g_cnClassBase.end()) break;
                current = base->second;
            }
            std::reverse(classChain.begin(), classChain.end());
            for (const int ownerClassId : classChain) {
                if (!emittedClassInitializers.insert(ownerClassId).second) continue;
                const std::string ownerName = structOf(ownerClassId).name;
                // Step 2: class lookup by name (was a linear find_if).
                const auto ownerSourceIt = cnClassByName.find(ownerName);
                if (ownerSourceIt == cnClassByName.end())
                    throw Error("internal error: missing class declaration for initializer " + ownerName);
                const aster_cn::ClassDeclaration* ownerSource = ownerSourceIt->second;
                // Per-source: a base-class initializer is emitted by the
                // TU that defines that base class, not by this TU.
                if (cnPerSource && !cnOwnsSource(ownerSource->sourceFile)) continue;
                cnSetDiagnosticFile(ownerSource->sourceFile);  // B-P4
                const CnClassMethodInfo* ownerConstructor = cnFindClassConstructor(ownerClassId);
                const std::string initializerName = cnClassInitializerName(ownerClassId);
                if (names.count(initializerName))
                    throw Error(loc(ownerSource->line, ownerSource->column,
                                    "class initializer symbol conflicts with a declaration: " +
                                    initializerName));

                Function initializer;
                initializer.name = initializerName;
                initializer.line = ownerSource->line;
                initializer.col = ownerSource->column;
                initializer.sourceFile = ownerConstructor ? ownerConstructor->sourceFile : ownerSource->sourceFile;
                initializer.retType = Ty::Void;
                std::set<std::string> initializerParameterNames;
                if (ownerConstructor)
                    initializerParameterNames.insert(ownerConstructor->parameterNames.begin(),
                                                     ownerConstructor->parameterNames.end());
                std::string objectParameter = "__aster_cn_init_object_" +
                    cnMangleSymbolPart(ownerName);
                while (initializerParameterNames.count(objectParameter))
                    objectParameter.push_back('_');
                initializerParameterNames.insert(objectParameter);
                initializer.params.push_back(objectParameter);
                initializer.paramTypes.push_back(Ty::ptrTo(ownerClassId));
                initializer.paramPtr.push_back(true);
                initializer.paramBool.push_back(false);
                initializer.paramDims.emplace_back();
                initializer.paramFuncSig.emplace_back();
                initializer.paramIsFunc.push_back(false);
                // v0.23.82-dev [fv]: keep the return vectors aligned — the
                // object parameter is a plain pointer.
                initializer.paramReturnFuncSig.emplace_back();
                initializer.paramReturnIsFunc.push_back(false);
                if (ownerConstructor) {
                    for (size_t index = 0; index < ownerConstructor->parameterTypes.size(); ++index) {
                        initializer.params.push_back(ownerConstructor->parameterNames[index]);
                        initializer.paramTypes.push_back(ownerConstructor->parameterTypes[index]);
                        initializer.paramPtr.push_back(
                            !ownerConstructor->parameterDims[index].empty() ||
                            ownerConstructor->parameterTypes[index].k == Ty::Ptr);
                        initializer.paramBool.push_back(
                            ownerConstructor->parameterDims[index].empty() &&
                            ownerConstructor->parameterTypes[index] == Ty::Bool);
                        initializer.paramDims.push_back(ownerConstructor->parameterDims[index]);
                        initializer.paramFuncSig.push_back(
                            ownerConstructor->parameterFuncSigs[index]);
                        initializer.paramIsFunc.push_back(
                            ownerConstructor->parameterIsFunc[index]);
                        // v0.23.82-dev [fv]: keep the return vectors aligned
                        // — the constructor record carries no parameter
                        // return signature, so the copy leaves it empty.
                        initializer.paramReturnFuncSig.emplace_back();
                        initializer.paramReturnIsFunc.push_back(false);
                    }
                }

                CnLoweringContext initializerContext;
                initializerContext.globals = &globalBindings;
                initializerContext.methodReturns = &methodReturns;
                initializerContext.methodSignatures = &g_cnFunctionSignatures;
                initializerContext.strings = &stringPool;
                initializerContext.sourceLanguages = sourceLanguages;
                initializerContext.countCheck = countCheck;
                initializerContext.currentClassId = ownerClassId;
                initializerContext.sourceFile = ownerConstructor
                    ? ownerConstructor->sourceFile : ownerSource->sourceFile;
                initializerContext.scopes.emplace_back();
                if (ownerConstructor) {
                    for (size_t index = 0; index < ownerConstructor->parameterTypes.size(); ++index) {
                        const bool isArray = !ownerConstructor->parameterDims[index].empty();
                        CnBinding binding{
                            isArray ? ptrElemType(ownerConstructor->parameterTypes[index])
                                    : ownerConstructor->parameterTypes[index],
                            isArray,
                            isArray ? ownerConstructor->parameterDims[index].front() : 0};
                        binding.isFunc = ownerConstructor->parameterIsFunc[index];
                        binding.funcSig = ownerConstructor->parameterFuncSigs[index];
                        initializerContext.scopes.back()[ownerConstructor->parameterNames[index]] =
                            std::move(binding);
                    }
                }

                Stmt thisBinding(Stmt::Let);
                thisBinding.name = "__aster_cn_this";
                thisBinding.line = ownerSource->line;
                thisBinding.col = ownerSource->column;
                thisBinding.ty = Ty::ptrTo(ownerClassId);
                thisBinding.isPtr = true;
                thisBinding.expr = cnNamedValue(objectParameter,
                                                ownerSource->line, ownerSource->column);
                initializer.body.push_back(std::move(thisBinding));

                const auto base = g_cnClassBase.find(ownerClassId);
                if (base != g_cnClassBase.end()) {
                    std::vector<std::string> parentArgumentNames;
                    const CnClassMethodInfo* baseConstructor = cnFindClassConstructor(base->second);
                    const size_t parentArgumentCount = baseConstructor
                        ? baseConstructor->parameterTypes.size() : 0;
                    for (size_t index = 0; index < parentArgumentCount; ++index) {
                        const auto& sourceArgument = ownerConstructor->parentConstructorArguments[index];
                        std::vector<Stmt> prefix;
                        E value = cnLowerStatementExpressionAs(
                            sourceArgument, baseConstructor->parameterTypes[index],
                            &stringPool, initializerContext, prefix,
                            &baseConstructor->parameterDims[index]);
                        for (auto& statement : prefix)
                            initializer.body.push_back(std::move(statement));
                        std::string argumentName = "__aster_cn_parent_arg_" +
                            std::to_string(ownerClassId) + "_" + std::to_string(index);
                        while (initializerParameterNames.count(argumentName))
                            argumentName.push_back('_');
                        initializerParameterNames.insert(argumentName);
                        Stmt argument(Stmt::Let);
                        argument.name = argumentName;
                        argument.line = sourceArgument.line;
                        argument.col = sourceArgument.column;
                        argument.ty = baseConstructor->parameterTypes[index];
                        argument.isPtr = argument.ty.k == Ty::Ptr;
                        argument.isBool = argument.ty == Ty::Bool;
                        argument.expr = std::move(value);
                        initializer.body.push_back(std::move(argument));
                        parentArgumentNames.push_back(argumentName);
                    }
                    Stmt invokeParent(Stmt::Expr);
                    invokeParent.line = ownerSource->line;
                    invokeParent.col = ownerSource->column;
                    invokeParent.expr.reset(new Expr(Expr::Call));
                    invokeParent.expr->name = cnClassInitializerName(base->second);
                    invokeParent.expr->line = ownerSource->line;
                    invokeParent.expr->col = ownerSource->column;
                    invokeParent.expr->args.push_back(cnCast(
                        cnNamedValue(objectParameter, ownerSource->line, ownerSource->column),
                        Ty::ptrTo(base->second), ownerSource->line, ownerSource->column));
                    for (const auto& argumentName : parentArgumentNames)
                        invokeParent.expr->args.push_back(cnNamedValue(
                            argumentName, ownerSource->line, ownerSource->column));
                    initializer.body.push_back(std::move(invokeParent));
                }

                Stmt setVtable(Stmt::FieldAssign);
                setVtable.line = ownerSource->line;
                setVtable.col = ownerSource->column;
                setVtable.idx = cnObjectPathExpr(
                    objectParameter, {{false, "__aster_cn_vptr", 0}},
                    ownerSource->line, ownerSource->column);
                setVtable.expr.reset(new Expr(Expr::AddrOf));
                setVtable.expr->a.reset(new Expr(Expr::Var));
                setVtable.expr->a->name = g_cnClassVtableGlobals.at(ownerClassId);
                setVtable.expr->line = ownerSource->line;
                setVtable.expr->col = ownerSource->column;
                initializer.body.push_back(std::move(setVtable));

                CnLoweringContext fieldContext;
                fieldContext.globals = &globalBindings;
                fieldContext.methodReturns = &methodReturns;
                fieldContext.methodSignatures = &g_cnFunctionSignatures;
                fieldContext.strings = &stringPool;
                fieldContext.sourceLanguages = sourceLanguages;
                fieldContext.countCheck = countCheck;
                fieldContext.thisType = Ty::ptrTo(ownerClassId);
                fieldContext.currentClassId = ownerClassId;
                fieldContext.sourceFile = ownerSource->sourceFile;
                fieldContext.scopes.emplace_back();
                fieldContext.scopes.back()["__aster_cn_this"] =
                    CnBinding{Ty::ptrTo(ownerClassId), false, 0};
                if (base != g_cnClassBase.end())
                    fieldContext.superType = Ty::ptrTo(base->second);
                for (const auto& field : ownerSource->fields) {
                    if (field.isStatic || !field.hasInitializer) continue;
                    fieldContext.sourceFile = field.sourceFile;
                    const Ty target = cnBackendType(field.typeName, field.line, field.column);
                    const uint32_t arrayLength = cnClassFieldArrayLength(field);
                    const size_t elementCount = arrayLength == 0
                        ? 1 : field.initializer.children.size();
                    for (size_t index = 0; index < elementCount; ++index) {
                        const aster_cn::Expression& sourceValue = arrayLength == 0
                            ? field.initializer : field.initializer.children[index];
                        std::vector<Stmt> prefix;
                        E value = cnLowerStatementExpressionAs(
                            sourceValue, target, &stringPool, fieldContext, prefix);
                        for (auto& statement : prefix)
                            initializer.body.push_back(std::move(statement));
                        Stmt store(Stmt::FieldAssign);
                        store.line = sourceValue.line;
                        store.col = sourceValue.column;
                        std::vector<CnObjectPathPart> fieldPath{{false, field.name, 0}};
                        if (arrayLength != 0)
                            fieldPath.push_back({true, {}, static_cast<uint32_t>(index)});
                        store.idx = cnObjectPathExpr("__aster_cn_this", fieldPath,
                                                     sourceValue.line, sourceValue.column);
                        store.expr = std::move(value);
                        initializer.body.push_back(std::move(store));
                    }
                }

                if (ownerConstructor) {
                    Stmt invokeConstructor(Stmt::Expr);
                    invokeConstructor.line = ownerSource->line;
                    invokeConstructor.col = ownerSource->column;
                    invokeConstructor.expr.reset(new Expr(Expr::Call));
                    invokeConstructor.expr->name = ownerConstructor->functionName;
                    invokeConstructor.expr->line = ownerSource->line;
                    invokeConstructor.expr->col = ownerSource->column;
                    invokeConstructor.expr->args.push_back(cnNamedValue(
                        objectParameter, ownerSource->line, ownerSource->column));
                    for (const auto& parameterName : ownerConstructor->parameterNames)
                        invokeConstructor.expr->args.push_back(cnNamedValue(
                            parameterName, ownerSource->line, ownerSource->column));
                    initializer.body.push_back(std::move(invokeConstructor));
                }
                functions.push_back(std::move(initializer));
                names.insert(initializerName);
            }

            // Per-source: the factory is emitted by the TU that defines
            // the class; other TUs call it through an external stub.
            if (cnPerSource && !cnOwnsSource(sourceClass->sourceFile)) continue;
            cnSetDiagnosticFile(sourceClass->sourceFile);  // B-P4
            const std::string constructorName = cnClassConstructorName(sid);
            if (names.count(constructorName))
                throw Error(loc(sourceClass->line, sourceClass->column,
                                "class constructor symbol conflicts with a declaration: " + constructorName));

            Function constructor;
            constructor.name = constructorName;
            constructor.line = sourceClass->line;
            constructor.col = sourceClass->column;
            constructor.sourceFile = sourceClass->sourceFile;
            constructor.retType = Ty::ptrTo(sid);
            constructor.returnPtr = true;
            const CnClassMethodInfo* userConstructor = cnFindClassConstructor(sid);
            if (userConstructor) {
                for (size_t index = 0; index < userConstructor->parameterTypes.size(); ++index) {
                    constructor.params.push_back("__aster_cn_ctor_arg_" + std::to_string(index));
                    constructor.paramTypes.push_back(userConstructor->parameterTypes[index]);
                    constructor.paramPtr.push_back(
                        !userConstructor->parameterDims[index].empty() ||
                        userConstructor->parameterTypes[index].k == Ty::Ptr);
                    constructor.paramBool.push_back(userConstructor->parameterDims[index].empty() &&
                                                    userConstructor->parameterTypes[index] == Ty::Bool);
                    constructor.paramDims.push_back(userConstructor->parameterDims[index]);
                    constructor.paramFuncSig.push_back(userConstructor->parameterFuncSigs[index]);
                    constructor.paramIsFunc.push_back(userConstructor->parameterIsFunc[index]);
                    // v0.23.82-dev [fv]: keep the return vectors aligned —
                    // the constructor record carries no parameter return
                    // signature, so the copy leaves it empty.
                    constructor.paramReturnFuncSig.emplace_back();
                    constructor.paramReturnIsFunc.push_back(false);
                }
            }

            Stmt object(Stmt::Let);
            object.name = "__aster_cn_object";
            object.line = sourceClass->line;
            object.col = sourceClass->column;
            object.ty = Ty::ptrTo(sid);
            object.isPtr = true;
            object.expr.reset(new Expr(Expr::Call));
            object.expr->name = "alloc";
            object.expr->line = sourceClass->line;
            object.expr->col = sourceClass->column;
            object.expr->args.push_back(E(new Expr(Expr::Num, structOf(sid).size)));
            constructor.body.push_back(std::move(object));

            Stmt allocationFailed(Stmt::If);
            allocationFailed.line = sourceClass->line;
            allocationFailed.col = sourceClass->column;
            allocationFailed.expr.reset(new Expr(Expr::Eq));
            allocationFailed.expr->a = cnNamedValue("__aster_cn_object", sourceClass->line,
                                                     sourceClass->column);
            allocationFailed.expr->b.reset(new Expr(Expr::Num, 0));
            allocationFailed.expr->line = sourceClass->line;
            allocationFailed.expr->col = sourceClass->column;
            Stmt nullReturn(Stmt::Return);
            nullReturn.line = sourceClass->line;
            nullReturn.col = sourceClass->column;
            nullReturn.expr.reset(new Expr(Expr::Num, 0));
            allocationFailed.thenBody.push_back(std::move(nullReturn));
            constructor.body.push_back(std::move(allocationFailed));

            std::vector<CnObjectPathPart> path;
            cnAppendClassDefaultStores(constructor.body, "__aster_cn_object", Ty::ofStruct(sid),
                                       path, &stringPool, sourceClass->line, sourceClass->column);
            Stmt invokeInitializer(Stmt::Expr);
            invokeInitializer.line = sourceClass->line;
            invokeInitializer.col = sourceClass->column;
            invokeInitializer.expr.reset(new Expr(Expr::Call));
            invokeInitializer.expr->name = cnClassInitializerName(sid);
            invokeInitializer.expr->line = sourceClass->line;
            invokeInitializer.expr->col = sourceClass->column;
            invokeInitializer.expr->args.push_back(cnNamedValue(
                "__aster_cn_object", sourceClass->line, sourceClass->column));
            if (userConstructor) {
                for (size_t index = 0; index < userConstructor->parameterTypes.size(); ++index)
                    invokeInitializer.expr->args.push_back(cnNamedValue(
                        "__aster_cn_ctor_arg_" + std::to_string(index),
                        sourceClass->line, sourceClass->column));
            }
            constructor.body.push_back(std::move(invokeInitializer));
            Stmt returnObject(Stmt::Return);
            returnObject.line = sourceClass->line;
            returnObject.col = sourceClass->column;
            returnObject.expr = cnNamedValue("__aster_cn_object", sourceClass->line,
                                             sourceClass->column);
            constructor.body.push_back(std::move(returnObject));
            functions.push_back(std::move(constructor));
            names.insert(constructorName);
        }
    }
    const std::string concatName = "__aster_cn_str_concat";
    if (stringPool.usesConcat && names.count(concatName))
        throw Error("method name is reserved for string concatenation: " + concatName);
    if (stringPool.usesConcat) {
        const Ty bytePointer = tyPtrToElem(Ty::U8);
        Function concat;
        concat.name = concatName;
        concat.params = {"left", "right"};
        concat.paramTypes = {bytePointer, bytePointer};
        concat.paramPtr = {true, true};
        concat.paramBool = {false, false};
        concat.paramDims.resize(2);
        concat.paramFuncSig.resize(2);
        concat.paramIsFunc = {false, false};
        concat.retType = bytePointer;
        concat.returnPtr = true;
        concat.external = true;
        functions.push_back(std::move(concat));
    }
    const std::string orderName = "__aster_cn_str_order";
    if (stringPool.usesStringOrder && names.count(orderName))
        throw Error("method name is reserved for string ordering: " + orderName);
    if (stringPool.usesStringOrder) {
        const Ty bytePointer = tyPtrToElem(Ty::U8);
        Function order;
        order.name = orderName;
        order.params = {"left", "right"};
        order.paramTypes = {bytePointer, bytePointer};
        order.paramPtr = {true, true};
        order.paramBool = {false, false};
        order.paramDims.resize(2);
        order.paramFuncSig.resize(2);
        order.paramIsFunc = {false, false};
        order.retType = Ty::I32;
        order.external = true;
        functions.push_back(std::move(order));
    }
    const std::string viewName = "__aster_cn_str_view";
    if (stringPool.usesStringView && names.count(viewName))
        throw Error("method name is reserved for string_view conversion: " + viewName);
    if (stringPool.usesStringView) {
        const Ty bytePointer = tyPtrToElem(Ty::U8);
        Function view;
        view.name = viewName;
        view.params = {"source"};
        view.paramTypes = {bytePointer};
        view.paramPtr = {true};
        view.paramBool = {false};
        view.paramDims.resize(1);
        view.paramFuncSig.resize(1);
        view.paramIsFunc = {false};
        view.retType = cnBackendType("string_view", 0, 0);
        view.external = true;
        functions.push_back(std::move(view));
    }
    const std::string stringFromViewName = "__aster_cn_string_from_view";
    if (stringPool.usesStringFromView && names.count(stringFromViewName))
        throw Error("method name is reserved for string_view conversion: " + stringFromViewName);
    if (stringPool.usesStringFromView) {
        Function stringFromView;
        stringFromView.name = stringFromViewName;
        stringFromView.params = {"view"};
        stringFromView.paramTypes = {cnBackendType("string_view", 0, 0)};
        stringFromView.paramPtr = {false};
        stringFromView.paramBool = {false};
        stringFromView.paramDims.resize(1);
        stringFromView.paramFuncSig.resize(1);
        stringFromView.paramIsFunc = {false};
        stringFromView.retType = Ty::string();
        stringFromView.returnPtr = true;
        stringFromView.external = true;
        functions.push_back(std::move(stringFromView));
    }
    // B-P4: lowering succeeded, so nothing below (codegen, stubs) may
    // inherit this run's last declaration file: a later error falls back
    // to the driver's file, exactly as before this fix.
    g_diagFile.clear();
    cnClearDiagLines();
    return functions;
}

#endif  // ASTER_CN_FRONTEND_AVAILABLE

} // namespace aster
