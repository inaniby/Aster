// .t implicit actions — src/ir/t_implicit_action.h
//
// One record type for every implicit action .t lowering performs
// on the programmer's behalf, so the decision ("what happens
// here") is separated from the expansion ("emit it"):
//
//   * conversion at the hidden sites (initialization, assignment,
//     argument passing, return, explicit `:` cast): `=`-operator
//     construction, @隐式操作("cast") user conversion, 对象/变体型
//     slot crossings (box/unbox/text/array), upcast, numeric cast,
//     placeholder casts, value-type identity;
//   * call-argument filling: provided argument, declared default
//     expression (hole or omitted tail), first/last-parameter
//     context fill (本对象 / member / zero-argument method), and
//     the zero default when nothing else applies;
//   * the @值输出规则("@android/theme") constant rewrite.
//
// The planner in t_lowering.cpp only records an action; the
// expander only emits it. Neither half re-decides the other half's
// question, which is what keeps the scattered special cases from
// drifting apart again (the architecture is borrowed as a method
// from the Tiecode compiler analysis, 2026-12-18; no code is
// shared). Counts per kind land in
// TLoweringResult::implicitActionCounts and the lower-t dump.
//
// Scope note: this unifies the native (.t -> classic AST) path.
// The DEX degradation path (backend-dex/tj_lower.cpp convert())
// converts already-degraded Java-shaped values between JVM
// descriptors; it is a different decision space and is not folded
// in here.
#pragma once

#include <cstddef>
#include <string>

#include "common/ast.h" // Ty

namespace aster {

// Conversion / rewrite decision for one value crossing into a
// target type (or one constant under a value-output rule).
enum class TImplicitActionKind {
    Identity,            // src already is the target representation
    AssignConstruct,     // `=` operator on the target class
    UserCast,            // @隐式操作("cast") on the target class
    ObjectArrayToObject, // 对象[] -> 对象 slot crossing
    ObjectToObjectArray, // 对象 -> 对象[] slot crossing
    TextToObject,        // 文本 -> 对象 slot crossing
    ObjectToText,        // 对象 -> 文本 slot crossing
    BoxScalar,           // numeric/bool/char -> 对象 (aux = kind code)
    UnboxScalar,         // 对象 -> numeric/bool/char (aux = kind code)
    Upcast,              // subclass -> base class / 对象
    NumericCast,         // numeric/bool/char -> numeric/bool/char
    ScalarToText,        // numeric/bool/char -> 文本 (aux = kind code)
    ScalarToPtr,         // scalar -> non-对象 class slot (placeholder)
    PlaceholderCast,     // unresolved source -> target (placeholder)
    ValueTypeIdentity,   // value-typed class from its value type
    PtrCast,             // anything else -> pointer-shaped target
    ZeroDefault,         // no initializer/default: type zero value
    ValueRuleTheme,      // @值输出规则("@android/theme") constant
    ValueRuleOther,      // other @值输出规则 constant: recorded, but
                         // expansion is still the legacy interned
                         // text (resource collection is packaging's
                         // job and has no lowering expansion yet)
};

// How one call parameter slot is filled.
enum class TImplicitArgFill {
    Provided,             // argument written at the call site
    DefaultExpr,          // hole/omitted, declared default expression
    ContextThis,          // hole/omitted first/last, 本对象
    ContextMember,        // hole/omitted first/last, member field
    ContextZeroArgMethod, // hole/omitted first/last, zero-arg method
    ZeroDefault,          // hole/omitted, nothing applies: zero value
    ExtraProvided,        // beyond the declaration, passed through
};

// The recorded decision. Expansion consumes exactly this; it does
// not re-run the planner's predicates.
struct TImplicitAction {
    TImplicitActionKind kind = TImplicitActionKind::Identity;
    std::string srcType;    // source .t type name ("" when unknown)
    std::string targetType; // target .t type name
    std::string symbol;     // conversion callee, when kind calls one
    std::string detail;     // value-rule name / member name, for dump
    int aux = 0;            // box/unbox kind code (see t_lowering.cpp)
    Ty targetTy = Ty::Void; // resolved target Ty, when expansion casts
    bool hasTargetTy = false;
    unsigned line = 0;
    unsigned column = 0;
};

// The recorded fill decision for one parameter slot. `memberName`
// names the field / zero-argument method for the context fills;
// `memberType` is the .t type the filled value carries into the
// conversion action that follows it.
struct TImplicitArgPlan {
    TImplicitArgFill fill = TImplicitArgFill::Provided;
    std::size_t index = 0;
    std::string paramType;
    std::string memberName;
    std::string memberType;
};

inline const char* tImplicitActionKindName(TImplicitActionKind kind) {
    switch (kind) {
    case TImplicitActionKind::Identity: return "identity";
    case TImplicitActionKind::AssignConstruct: return "assign-construct";
    case TImplicitActionKind::UserCast: return "user-cast";
    case TImplicitActionKind::ObjectArrayToObject:
        return "object-array-to-object";
    case TImplicitActionKind::ObjectToObjectArray:
        return "object-to-object-array";
    case TImplicitActionKind::TextToObject: return "text-to-object";
    case TImplicitActionKind::ObjectToText: return "object-to-text";
    case TImplicitActionKind::BoxScalar: return "box-scalar";
    case TImplicitActionKind::UnboxScalar: return "unbox-scalar";
    case TImplicitActionKind::Upcast: return "upcast";
    case TImplicitActionKind::NumericCast: return "numeric-cast";
    case TImplicitActionKind::ScalarToText: return "scalar-to-text";
    case TImplicitActionKind::ScalarToPtr: return "scalar-to-ptr";
    case TImplicitActionKind::PlaceholderCast: return "placeholder-cast";
    case TImplicitActionKind::ValueTypeIdentity:
        return "value-type-identity";
    case TImplicitActionKind::PtrCast: return "ptr-cast";
    case TImplicitActionKind::ZeroDefault: return "zero-default";
    case TImplicitActionKind::ValueRuleTheme: return "value-rule-theme";
    case TImplicitActionKind::ValueRuleOther: return "value-rule-other";
    }
    return "unknown";
}

inline const char* tImplicitArgFillName(TImplicitArgFill fill) {
    switch (fill) {
    case TImplicitArgFill::Provided: return "arg:provided";
    case TImplicitArgFill::DefaultExpr: return "arg:default-expr";
    case TImplicitArgFill::ContextThis: return "arg:context-this";
    case TImplicitArgFill::ContextMember: return "arg:context-member";
    case TImplicitArgFill::ContextZeroArgMethod:
        return "arg:context-zero-arg-method";
    case TImplicitArgFill::ZeroDefault: return "arg:zero-default";
    case TImplicitArgFill::ExtraProvided: return "arg:extra-provided";
    }
    return "arg:unknown";
}

} // namespace aster
