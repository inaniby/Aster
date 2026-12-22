// Shared AST/value types and type helpers.
// P1: moved verbatim out of src/aster.cpp (no semantic change).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "common/common.h"

namespace aster {

enum class TK { End, Ident, Number, String,
    Char,                // v0.23.50-dev: the character literal — 'a' lexes to a Char token carrying its byte value (0..255)
    Fn, Extern, Main, Let, Return, If, Else, While, For, Break, Continue, I32, Ptr, Bool, Void,
    Switch, Case, Default, // v0.23.49-dev: the switch statement — Pascal semantics, so no fallthrough and no per-case break
    I8, I16, I64, U8, U16, U32,   // integer type keywords
    U64,                 // v0.23.48-dev: the 64-bit unsigned integer — the cast target the language was missing
    True, False,         // v0.23.25-dev: Bool literals — the first the language has had
    Struct,              // v0.23.5-dev (P3.3): struct declarations
    Enum,                // v0.23.61-dev: enum declarations — C-style named integer constants over an i32
    Type,                // v0.23.67-dev: `type Name = T;` — a type alias, expanded where a type is spelled
    Const,               // v0.23.67-dev: `const x : T = e;` — a binding no assignment may change
    Include,             // v0.23.13-dev (P3.4): include "file.ast" declaration sharing
    LParen, RParen, LBrace, RBrace, Colon, Semi, Comma, Arrow, Eq, EqEq, Ne,
    Lt, Le, Gt, Ge, Plus, Minus, Star, Slash, LBracket, RBracket, At, And, Or, Not,
    // v0.23.17-dev (round 1): the rest of the C operator set. `Amp` doubles as
    // bitwise AND — it is address-of only where an operand may begin, which is
    // exactly where primary() sees it, so `a & b` and `&a` cannot be confused.
    Percent, Shl, Shr, BitXor, BitOr, Tilde, Question,
    PlusEq, MinusEq, StarEq, SlashEq, PercentEq, ShlEq, ShrEq, AndEq, OrEq, XorEq,
    PlusPlus, MinusMinus,
    Dot, Amp,            // v0.23.5-dev (P3.3): '.' field access, '&' address-of
    CharType,            // v0.23.69-dev: the `char` type keyword (distinct from the `Char` literal token)
    Union,               // v0.23.70-dev: Union names a `union U { ... }` declaration
    Do };                // v0.23.77-dev: `do { ... } while (cond);` — the loop body first

struct Token {
    TK k; std::string s; unsigned line, col;
    Token():k(TK::End),line(0),col(0){}
    Token(TK kk,std::string ss,unsigned l,unsigned c)
        :k(kk),s(std::move(ss)),line(l),col(c){}
    Token(TK kk,const char* ss,unsigned l,unsigned c)
        :k(kk),s(ss),line(l),col(c){}
    Token(TK kk,const char* ss,size_t n,unsigned l,unsigned c)
        :k(kk),s(ss,n),line(l),col(c){}
};

// ---------------------------------------------------------------------------
// Value types (v0.23.2-dev, P3.2)
//
// One enumeration describes what a slot, a parameter, a return value, a global
// or an array element holds. Before this release the answer was split across a
// handful of booleans (`isPtr`, `isBool`, `paramPtr`, `paramBool`, ...) that
// every consumer had to interpret in the same order; adding a fifth width would
// have meant threading another boolean through each of them.
//
// The type decides three things downstream:
//   * how many bytes a value occupies in memory        (tySize)
//   * whether it lives in a 32-bit W or 64-bit X register (tyIs64)
//   * which condition code a comparison of it uses      (signed vs unsigned)
//
// U8/U16 are 1- and 2-byte *memory* values: loading one zero-extends it into a
// W register, and storing one truncates. Bool is a 4-byte 0/1, unchanged.
//
// v0.23.5-dev (P3.3) turns the enumeration into a (Kind, struct-index) pair.
// A struct type needs to say *which* struct, and a pointer needs to be able to
// say what it points at, so the extra index rides along in every Ty instead of
// travelling beside it in a parallel map that could drift out of step:
//
//   k == Struct            -> a struct value; sid names the struct
//   k == Ptr && sid >= 0   -> a pointer to that struct (`ptr<S>`)
//   otherwise              -> sid is -1 and carries no meaning
//
// The Kind keeps the spelling `Ty::I32`, so every site that asks "is this a
// pointer?" or "how wide is it?" reads exactly as it did before.
struct Ty {
    enum Kind { I8, I16, I32, U32, U8, U16, I64, U64, Ptr, Bool, Enum, Struct, Char, Void,
                // v0.23.77-dev: the floating-point family. f64 is an eight-byte
                // IEEE-754 double; it lives in the FP register bank, never in the
                // integer bank, so every width rule names it explicitly.
                // f32 is the four-byte single beside it, the same bank's low half.
                F32, F64 };
    Kind k = I32;
    int sid = -1;                      // struct-table index; see above
    bool isString = false;             // first-class CN UTF-8 string, stored as a ptr
    // v0.23.34-dev: a pointer may carry the *element* it strides over, so
    // `p[i]` can scale by the element's real width instead of a hard-coded 4
    // and `&arr` can hand over an array of any element width (i64/u8/u16/ptr/S).
    // The element rides along as (ekind, esid) rather than as a nested Ty — a
    // Ty is not complete inside its own definition — and `ew` is its width in
    // bytes, or -1 when the pointer is untyped (the legacy `ptr`, a null, an
    // address taken from an int, or a `ptr<S>`), which is what makes a strided
    // pointer and a `ptr<S>` two different shapes rather than one.
    int ew = -1;
    Kind ekind = I32;
    int esid = -1;
    constexpr Ty(Kind kk = I32) : k(kk), sid(-1), ew(-1), ekind(I32), esid(-1) {}
    static Ty ofStruct(int id) { Ty t(Struct); t.sid = id; return t; }
    static Ty ofEnum(int id) { Ty t(Enum); t.sid = id; return t; }
    static Ty ptrTo(int id) { Ty t(Ptr); t.sid = id; return t; }
    static Ty string() { Ty t(Ptr); t.isString = true; return t; }
};

[[maybe_unused]] inline bool operator==(const Ty& a, Ty::Kind b) { return a.k == b; }
[[maybe_unused]] inline bool operator==(Ty::Kind a, const Ty& b) { return b.k == a; }
[[maybe_unused]] inline bool operator!=(const Ty& a, Ty::Kind b) { return a.k != b; }
[[maybe_unused]] inline bool operator!=(Ty::Kind a, const Ty& b) { return b.k != a; }
[[maybe_unused]] inline bool operator==(const Ty& a, const Ty& b) { return a.k == b.k && a.sid == b.sid && a.isString == b.isString; }
[[maybe_unused]] inline bool operator!=(const Ty& a, const Ty& b) { return !(a == b); }
[[maybe_unused]] inline bool operator<(const Ty& a, const Ty& b) {
    if (a.k != b.k) return a.k < b.k;
    if (a.sid != b.sid) return a.sid < b.sid;
    return a.isString < b.isString;
}

struct FuncSig { std::vector<Ty> params; Ty ret=Ty::I32; };

struct ParamSig { bool isFunc=false; FuncSig sig; };

[[maybe_unused]] inline bool tyTextPtrEquivalent(Ty a, Ty b) {
    if (a.k == b.k && a.sid == b.sid && a.isString == b.isString &&
        a.ew == b.ew && a.ekind == b.ekind && a.esid == b.esid) return true;
    const auto isStringPointer = [](Ty t) {
        return t.k == Ty::Ptr && t.sid < 0 && t.ew < 0 && t.isString;
    };
    const auto isBarePointer = [](Ty t) {
        return t.k == Ty::Ptr && t.sid < 0 && t.ew < 0 && !t.isString;
    };
    return (isStringPointer(a) && isBarePointer(b)) ||
           (isBarePointer(a) && isStringPointer(b));
}

[[maybe_unused]] inline bool tyFuncSigEquivalent(const FuncSig& a, const FuncSig& b) {
    if (a.params.size() != b.params.size()) return false;
    if (!tyTextPtrEquivalent(a.ret, b.ret)) return false;
    for (size_t index = 0; index < a.params.size(); ++index)
        if (!tyTextPtrEquivalent(a.params[index], b.params[index])) return false;
    return true;
}

struct StructField { std::string name; Ty ty; uint32_t offset = 0; uint32_t len = 0; std::vector<uint32_t> dims;
                     FuncSig funcSig; bool isFunc = false; bool isString = false;
                     int cnVisibility = 0; int cnOwnerClassId = -1; std::string cnSourceFile = {};
                     // v0.23.82-dev [fc]: the signature of the fn value this
                     // field's function returns, when it returns one — beside
                     // the field's own call signature, exactly as a Function
                     // carries returnFuncSig beside its own. A vtable slot
                     // field (cn lowering) or a classic fn field whose type
                     // is `fn(…): <fn>` fills it; a FieldCall through the
                     // field is then checked for what it returns.
                     // The default initializer keeps the existing
                     // aggregate initializers warning-free under
                     // -Werror=missing-field-initializers.
                     bool returnIsFunc = false; FuncSig returnFuncSig{};
                     // v0.23.82-dev [fv-init] (A): one order further — the
                     // signature of the fn the field's returned fn returns,
                     // when it returns one. A vtable slot field copies it
                     // from CnClassMethodInfo.returnReturnFuncSig; a classic
                     // field of type `fn(): fn(): <fn>` captures it from the
                     // third pending slot. A FieldCall through the field is
                     // then checked one order deeper (its R), the same way
                     // the first-order slot checks its S.
                     bool returnReturnIsFunc = false; FuncSig returnReturnFuncSig{}; };

struct StructDef {
    std::string name;
    std::vector<StructField> fields;
    uint32_t size = 0, align = 1;
    // v0.23.70-dev: a union reuses the struct table and every struct code path;
    // the only difference is that all its members overlap at offset 0 and its
    // size is the widest member, not the sum. It stays a Ty::Struct.
    bool isUnion = false;
    const StructField* find(const std::string& n) const {
        for (const auto& f : fields) if (f.name == n) return &f;
        return nullptr;
    }
};

inline const char* structKindName(const StructDef& s){ return s.isUnion ? "union" : "struct"; }

inline std::string nearestFieldName(const std::string& want,const StructDef& sd){
    std::vector<std::string> cands;
    for(const auto& fld:sd.fields)cands.push_back(fld.name);
    return nearestFrom(want,cands);
}

inline std::string noFieldMsg(const StructDef& sd,const std::string& name){
    std::string msg="struct '"+sd.name+"' has no field named '"+name+"'";
    const std::string near=nearestFieldName(name,sd);
    if(!near.empty())msg+=" (did you mean '"+near+"'?)";
    return msg;
}

struct EnumConst { std::string name; int64_t value; };

struct EnumDef {
    std::string name;
    std::vector<EnumConst> consts;
};

extern std::vector<StructDef> g_structs;

extern std::map<std::string, int> g_structIndex;

inline const StructDef& structOf(int sid) {
    if (sid < 0 || (size_t)sid >= g_structs.size())
        throw Error("internal compiler error: struct index out of range");
    return g_structs[(size_t)sid];
}

extern std::vector<EnumDef> g_enums;

extern std::map<std::string, int> g_enumIndex;

extern std::map<std::string, int64_t> g_enumConsts;

inline const EnumDef& enumOf(int sid) {
    if (sid < 0 || (size_t)sid >= g_enums.size())
        throw Error("internal compiler error: enum index out of range");
    return g_enums[(size_t)sid];
}

inline const char* enumNameOf(int sid) { return enumOf(sid).name.c_str(); }

struct TypeAlias { Ty ty=Ty::I32; bool isFunc=false; FuncSig sig;
                     // v0.23.82-dev [fc]: the signature of the fn value a
                     // function of this type returns, when it returns one —
                     // beside the alias's own signature, so a struct field
                     // spelled through the alias carries the same return
                     // signature a directly spelled one does.
                     bool returnIsFunc=false; FuncSig returnFuncSig{}; };

extern std::map<std::string,TypeAlias> g_typeAlias;

inline const TypeAlias* typeAliasOf(const std::string& name){
    auto it=g_typeAlias.find(name);
    return it==g_typeAlias.end()?nullptr:&it->second;
}

inline uint32_t tySize(Ty t) {
    if (t.k == Ty::Struct) return structOf(t.sid).size;
    if (t.k == Ty::Void) return 0u;   // v0.23.68-dev: a void has no storage
    if (t.k == Ty::F64) return 8u;    // v0.23.77-dev: an IEEE-754 double
    if (t.k == Ty::F32) return 4u;    // and the four-byte single beside it
    if (t.k == Ty::Char) return 1u;   // v0.23.69-dev: unsigned 8-bit
    return (t.k == Ty::I8 || t.k == Ty::U8) ? 1u : (t.k == Ty::I16 || t.k == Ty::U16) ? 2u : (t.k == Ty::I64 || t.k == Ty::U64 || t.k == Ty::Ptr) ? 8u : 4u;
}

inline uint32_t tyAlign(Ty t) {
    if (t.k == Ty::Struct) return structOf(t.sid).align;
    if (t.k == Ty::Void) return 1u;   // v0.23.68-dev: never used as storage
    if (t.k == Ty::F64) return 8u;
    if (t.k == Ty::F32) return 4u;
    if (t.k == Ty::Char) return 1u;   // v0.23.69-dev: unsigned 8-bit
    return (t.k == Ty::I8 || t.k == Ty::U8) ? 1u : (t.k == Ty::I16 || t.k == Ty::U16) ? 2u : (t.k == Ty::I64 || t.k == Ty::U64 || t.k == Ty::Ptr) ? 8u : 4u;
}

inline bool tyIsStruct(Ty t) { return t.k == Ty::Struct; }

inline bool tyIsFloat(Ty t) { return t.k == Ty::F32 || t.k == Ty::F64; }

inline bool tyIsPtrToStruct(Ty t) { return t.k == Ty::Ptr && t.sid >= 0; }

inline bool tyIsPtrToElem(Ty t) { return t.k == Ty::Ptr && t.ew >= 0; }

// A string element (文本[]) rides as ekind=Ptr with esid=-2: the
// element's isString bit has no slot of its own in the (ekind, esid)
// pair, and -2 is distinct from both a bare ptr element (esid=-1)
// and every struct index. Without it a 文本[] element typed as a
// bare ptr and storing a string into it was refused (B3 probe
// 2026-12-22). The cache/registry serialisations already carry
// esid verbatim, so no format change rides along.
inline Ty ptrElemType(Ty t) {
    if (t.ekind == Ty::Ptr && t.esid == -2) return Ty::string();
    Ty e(t.ekind); e.sid = t.esid; return e;
}

inline Ty tyPtrToElem(Ty e) {
    Ty t(Ty::Ptr);
    t.ekind = e.k;
    t.esid = e.isString ? -2 : e.sid;
    t.ew = (int)tySize(e);
    return t;
}

inline Ty ptrStrideType(Ty t) {
    if (tyIsPtrToElem(t)) return ptrElemType(t);
    if (tyIsPtrToStruct(t)) return Ty::ofStruct(t.sid);
    return Ty::I32;
}

// P5a (#7): the one pointer-arithmetic form is ptr +/- i32, a signed
// byte offset (not element-scaled). The offset operand must be an
// integer no wider than i32: codegen sign-extends a W register
// (ADD/SUB Xd, Xn, Wm, SXTW), so a 64-bit offset would silently
// truncate and a bool/struct offset has no meaning as a byte count.
// Sema and Codegen share this predicate so the two passes cannot drift.
inline bool tyIsPtrOffset(Ty t) {
    return t.k == Ty::I8 || t.k == Ty::I16 || t.k == Ty::I32 ||
           t.k == Ty::U8 || t.k == Ty::U16 || t.k == Ty::U32 ||
           t.k == Ty::Char || t.k == Ty::Enum;
}

// P5a (#7): ptr +/- i32 keeps the pointer operand's full type -- a
// ptr<S> stays ptr<S> and a strided ptr<T> keeps its element -- so
// (p + 8).field and *(p + 4) type as the pointee instead of decaying
// to an untyped ptr. A CN string decays to a plain ptr: the result
// points into the bytes, it is not itself a string object.
inline Ty ptrArithResult(Ty p) { p.isString = false; return p; }

inline uint64_t dimsProduct(const std::vector<uint32_t>& d) {
    uint64_t p = 1; for (uint32_t x : d) p *= x; return p;
}// v0.23.35-dev: the byte size of a *type* spelled as a sizeof argument, with

inline uint64_t sizeofTypeValue(Ty t, const std::vector<uint32_t>& dims) {
    return (uint64_t)tySize(t) * dimsProduct(dims);
}

[[maybe_unused]] inline uint32_t ptrElemWidth(Ty t) { return t.ew >= 0 ? (uint32_t)t.ew : 4u; }

inline bool tyIs64(Ty t) { return t.k == Ty::I64 || t.k == Ty::U64 || t.k == Ty::Ptr; }

inline bool tyIsSignedNarrow(Ty t) { return t.k == Ty::I8 || t.k == Ty::I16; }

inline bool tyNeedsSignExtend64(Ty t) { return tyIsSignedNarrow(t) || t.k == Ty::I32; }

inline bool tyIsInteger(Ty t) { return tyIsSignedNarrow(t) || t.k == Ty::I32 || t.k == Ty::U32 || t.k == Ty::U8 || t.k == Ty::U16 || t.k == Ty::I64 || t.k == Ty::U64 || t.k == Ty::Char || t.k == Ty::Enum; }

inline bool tyIsUnsigned(Ty t) { return t.k == Ty::U32 || t.k == Ty::U8 || t.k == Ty::U16 || t.k == Ty::U64 || t.k == Ty::Char; }

inline int elemShiftOf(Ty t){
    const uint32_t sz=tySize(t);
    if(sz==0||(sz&(sz-1))!=0u)return -1;
    int s=0;while((1u<<s)!=sz)++s;
    return s;
}

inline const char* tyName(Ty t) {
    switch (t.k) {
        case Ty::I8: return "i8"; case Ty::I16: return "i16";
        case Ty::I32: return "i32"; case Ty::U32: return "u32"; case Ty::U8: return "u8";
        case Ty::U16: return "u16"; case Ty::I64: return "i64"; case Ty::U64: return "u64";
        case Ty::Ptr: return t.isString ? "string" : "ptr";
        case Ty::Bool: return "bool";
        case Ty::Void: return "void";   // v0.23.68-dev
        case Ty::Char: return "char";   // v0.23.69-dev
        case Ty::F64: return "f64";     // v0.23.77-dev
        case Ty::F32: return "f32";
        case Ty::Struct: break;
        // v0.23.61-dev: an enum prints by its declared name, like a struct.
        case Ty::Enum: break;
    }
    return t.k == Ty::Enum ? enumNameOf(t.sid) : structOf(t.sid).name.c_str();
}

inline std::string tyNameFull(Ty t) {
    if (tyIsPtrToStruct(t)) return std::string("ptr<") + structOf(t.sid).name + ">";
    return tyName(t);
}

void layoutStruct(StructDef& s, const Token& id);

// The single spelling of "this is not a type name", shared by the parameter,
// return, local and global declaration sites so they cannot drift apart.
inline const char* kTypeExpected="expected i8, i16, i32, i64, u8, u16, u32, u64, ptr, ptr<S>, bool, or a struct name";

struct Expr {
    // Field   : a.field   — a is a struct lvalue or a ptr<S>; name is the field
    // AddrOf  : &a        — the address of an lvalue, typed ptr<S> for a struct
    // StructLit: S { .. }  — an aggregate literal, one value per field in order
    // Embed   : @embed("f") — the address of a file's bytes, which the parser
    //           has already read into rodata. It is a sibling of String, not a
    //           kind of it: a string literal's bytes end in a NUL that the
    //           literal owns, and embedded bytes end exactly where the file does.
    enum Kind { Num, Var, String, Call, Index, Deref, Add, Sub, Mul, Div, Neg, Eq, Ne, Lt, Le, Gt, Ge, And, Or, Not,
                Field, AddrOf, StructLit, Embed,
                // v0.23.17-dev (round 1): remainder, shifts, bitwise ops and the
                // conditional. Mod is emitted as SDIV+MSUB; Shl/Shr pick LSR or
                // ASR from the left operand's signedness; BitNot is ORN/xzr.
                Mod, Shl, Shr, BitAnd, BitOr, BitXor, BitNot, Cond,
                // v0.23.35-dev: sizeof / len operators. Both fold to an i32
                // constant at compile time — the type-form at parse time, the
                // expression-form during sema — so every downstream site treats
                // them exactly like a Num.
                SizeOf, Len,
                // v0.23.38-dev: `h.onClick(x)` — a call through a fn-pointer
                // *field*. It is deliberately not `Call`: every call site keys
                // on `e.name`, and a field name that happens to match a
                // function's (`fn onClick` beside `Handlers.onClick`) would
                // then be rerouted to the function. `a` is the Field node, so
                // `a->name` is the field and `a->a` the struct; `name` stays
                // empty, which keeps `argTypes`/`functionArities` — both keyed
                // by name — from ever matching.
                FieldCall,
                // v0.23.48-dev: `T(x)` — an explicit conversion between the
                // integer types. `ty` is the target and `a` the operand; the
                // value is the operand's bits read back at the target's width
                // and signedness, so a narrowing truncates and a widening
                // sign- or zero-extends. It reuses the fields sizeof already
                // carries, so no new storage is added. There is deliberately
                // no ptr↔integer conversion: an address is not a number in a
                // language that will not print one.
                Cast } k;
    uint64_t n=0; std::string name; std::unique_ptr<Expr> a,b; std::vector<std::unique_ptr<Expr>> args;
    // C-IMP-4 (§3.6): the source spelling of a callee whose `name` is the
    // mangled ABI symbol (`__aster_cn_<hex>`). Empty for mainline nodes and
    // for ASCII callees, where `name` already is the source spelling.
    // Diagnostics show the source spelling; every lookup keys on `name`.
    std::string sourceName;
    const std::string& displayName() const { return sourceName.empty() ? name : sourceName; }
    // v0.23.35-dev: sizeof / len. `ty` + `idims` carry the *type-form* argument
    // (e.g. sizeof(i32[4])); `a` carries the *expression-form* argument
    // (e.g. sizeof(x)). The folded i32 result lives in `n` (set at parse time
    // for the type-form, during sema for the expression-form).
    Ty ty=Ty::I32; std::vector<uint32_t> idims;
    // Typed IR (P3.1 follow-up): the resolved type of this node, filled by
    // Sema::annotate during the semantic pass and read by Codegen so it no
    // longer recomputes typeOf. Distinct from `ty`, which only carries the
    // sizeof/len type-form argument and the Cast target type.
    Ty type=Ty::I32;
    // v0.23.82-dev [c10]: the signature of a call on a call's result, filled
    // by Sema::checkCall's expression-callee branch (the only place the
    // signature is known — a bare name has no slot for it) and read by
    // Codegen's callType/gen, the same Sema-fills/Codegen-reads shape as
    // `type` above. Only an expression-callee Call carries one; every other
    // node leaves hasCallSig false.
    FuncSig callSig; bool hasCallSig=false;
    // v0.23.25-dev: this Num node is a Bool literal (true/false), not the
    // integer 0 or 1. Every type rule reads the flag: the literal types as
    // bool, folds as no integer constant at all, and initializes a bool slot
    // — while `let x: i32 = true;` is the type error it always should
    // have been.
    // v0.23.50-dev: a numeric suffix pins a literal's type. LSNone leaves the
    // literal context-driven (i32, widened by the slot it lands in); the others
    // answer the named width so operations and codegen see it directly.
    enum LitSuffix { LSNone, LSU, LSL, LSUL } suffix=LSNone;
    bool boolLit=false;
    bool isStringValue=false;           // CN string literal/default, distinct from native ptr literals
    // v0.23.61-dev: a Num that came from an enumerated constant. It behaves
    // exactly like an i32 literal downstream (the nominal type is the enum
    // *name*, not the constant), but the flag lets diagnostics name it.
    bool enumConst=false;
    // v0.23.77-dev: a fractional literal. `fv` is the value as a double and the
    // literal types as f64; the integer machinery (e.n, suffixes, folding)
    // never sees it.
    bool isFloat=false; double fv=0;
    unsigned line=0, col=0;   // P4.1: source location of the token that introduces this node
    explicit Expr(Kind kind):k(kind){} Expr(Kind kind,uint64_t value):k(kind),n(value){}
};

using E=std::unique_ptr<Expr>;

inline bool enumValueFits(int64_t v){return v>=-2147483648LL&&v<=2147483647LL;}

bool initializerFits(Ty t, const Expr& e, int64_t folded);

// P1 sema: constant folding helpers; declared here, defined in
// src/sema/sema.cpp. (Codegen shares them through this header.)
bool constantShape(const Expr& e);
bool foldedIndex(const Expr& index, int64_t& value);
bool boolArrayValue(const Expr& e, int64_t& out);
bool isComparison(Expr::Kind k);
bool isNullConstant(const Expr& e);
bool tyAssignable(Ty to, Ty from, const Expr& e);

inline bool caseValueFits(Ty t,int64_t folded){
    switch(t.k){
        case Ty::I8:  return folded>=-128&&folded<=127;
        case Ty::I16: return folded>=-32768&&folded<=32767;
        case Ty::U8:  return folded>=0&&folded<=255;
        case Ty::Char:return folded>=0&&folded<=255;   // v0.23.69-dev
        case Ty::U16: return folded>=0&&folded<=65535;
        case Ty::U32: return folded>=0&&(uint64_t)folded<=0xFFFFFFFFu;
        case Ty::I32: return folded>=INT32_MIN&&folded<=INT32_MAX;
        // v0.23.74-dev (F-05): an enum is an i32 underneath, exactly as an
        // enum slot is — initializerFits applies the same predicate. The old
        // `default: return true` let `case 4294967296` on an enum subject be
        // accepted, truncated to 0 at the comparison and matched against Red,
        // even though `let c: Color = 4294967296;` itself was refused.
        case Ty::Enum: return enumValueFits(folded);
        // v0.23.48-dev: u64 holds every folded value's bit pattern exactly
        // (-1 is 2^64-1, never a truncation); i64 holds everything.
        case Ty::U64: return true;
        default:      return true;
    }
}

inline int64_t foldAtExprType(Ty t,Ty slot,int64_t v){
    // The wrap applies only when the consumer is not 64-bit: the emitted
    // operation takes the consumer's width (wideOp's rule 3), so
    // `let q: u64 = 0u - 1u;` subtracts at 64 bits and holds 2^64-1. Wrapping
    // there would fold a different value than the program computes.
    return (t==Ty::U32&&!tyIs64(slot))?(int64_t)(uint32_t)v:v;
}

// Usual arithmetic conversion for the integer types: equal types keep their own
// width (u8 + u8 wraps at 256), a 64-bit operand wins, and a mixed pair widens
// to 32 bits taking the unsigned reading when either side is unsigned.
//
// v0.23.48-dev: u64 outranks i64 and is tested first. Were the tyIs64 branch
// reached first, `u64 + i64` would answer I64 and a u64 comparison would be
// emitted with the signed condition codes — silently wrong for every value
// past 2^63-1, which is exactly the range u64 exists for.
inline Ty promoteInt(Ty a,Ty b){
    if(a==b)return a;
    if(a==Ty::U64||b==Ty::U64)return Ty::U64;
    if(tyIs64(a)||tyIs64(b))return Ty::I64;
    return (tyIsUnsigned(a)||tyIsUnsigned(b))?Ty::U32:Ty::I32;
}
// v0.23.75-dev (F-07): signedness belongs to the *promoted* result type, not
// to the individual operands. promoteInt(i64,u32) answers I64 because a
// signed 64-bit value represents every u32, so `a:i64=-5; b:u32=3; a<b` must
// use LT and `a/b` must use SDIV. Asking "is either operand unsigned" instead
// contradicts the very type exprType/promoteInt computed for the expression
// and read every mixed i64/narrow-unsigned pair as a 2^64 value: 32 of 96
// comparison probes and 16 of 24 div/mod probes were miscompiled. Condition
// codes, UDIV/SDIV and the remainder's divide all consult this one answer.

inline bool opIsUnsigned(Ty a,Ty b){return tyIsUnsigned(promoteInt(a,b));}

inline Ty constExprType(const Expr& e){
    switch(e.k){
        case Expr::Num:
            if(e.boolLit)return Ty::Bool;
            switch(e.suffix){
                case Expr::LSU:  return Ty::U32;
                case Expr::LSL:  return Ty::I64;
                case Expr::LSUL: return Ty::U64;
                default:         return Ty::I32;
            }
        case Expr::SizeOf: case Expr::Len: return Ty::I32;
        case Expr::Cast: return e.ty;
        case Expr::Neg: case Expr::BitNot: return constExprType(*e.a);
        case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div: case Expr::Mod:
        case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:
            return promoteInt(constExprType(*e.a),constExprType(*e.b));
        case Expr::Shl: case Expr::Shr: return constExprType(*e.a);
        default: return Ty::I32;
    }
}

struct Stmt {
    enum Kind { Let, Assign, FieldAssign, IndexAssign, DerefAssign, Return, If, While, For, Break, Continue, Switch, Expr, DoWhile, Trap,
                 // v0.23.77-dev: a `static` declaration is consumed by the parser
                 // (it defines a global); the statement that stands in its place
                 // generates nothing and binds nothing.
                 Nop } k; std::string name; unsigned line=0, col=0;   // P4.1: source location of this statement's leading token
    E expr; E idx;
    Ty ty=Ty::I32;          // declared value type (v0.23.2-dev); isPtr/isBool mirror it
    bool isPtr=false; bool isBool=false;
    // v0.23.37-dev: when this let declares a fn-pointer, the signature rides
    // here beside the storage type (Ty::Ptr), for Sema/codegen to read.
    FuncSig funcSig; bool isFunc=false;
    // v0.23.82-dev [fv]: when the declared fn-pointer type itself returns a
    // fn-pointer, that return signature rides here beside funcSig — the
    // classic parser captures pendingReturnFuncSig at the same point, and
    // the bilingual lowering fills it from cnReturnFunctionSignature. Sema
    // copies it onto the Binding, so a call through the variable can be
    // checked for what it hands back, not just for how it is called.
    FuncSig returnFuncSig; bool returnIsFunc=false;
    bool isArray=false; uint32_t count=1;   // local T[count] declaration (count elements of type ty)
    // v0.23.31-dev: a multi-dimensional local (`T[N][M]`) records every length,
    // outermost first, in `dims`; `count` stays the *total* element count so the
    // frame reservation, the broadcast initializer and every other site that
    // only ever wanted "how many elements" keeps working unchanged. A
    // one-dimensional array has `dims.size() == 1` and `dims[0] == count`.
    std::vector<uint32_t> dims;
    // v0.23.67-dev: `const x : T = e;` — the same declaration a `let` builds,
    // with every later store to the name refused. One flag rather than a new
    // statement kind, because a const *is* a let everywhere else: it reserves
    // a frame slot, takes the same initializer checks, and reads the same way.
    bool isConst=false;
    // v0.23.31-dev: how many subscripts an IndexAssign wrote on its target.
    // One subscript arrives as itself; two or more arrive as an Index chain.
    // Sema needs the difference to tell "stores an element" from "stores a
    // row" on a multi-dimensional array, and only the parser knows which
    // shape it built — a chain and a bare subscript are not told apart by
    // looking at the expression alone.
    unsigned subs=1;
    // Internal list-initializer stores are the one permitted writes that build
    // a const array before user code can observe the binding.
    bool isArrayInit=false;
    std::vector<Stmt> thenBody, elseBody;
    // for (init; cond; step) body: forInit/forStep hold 0 or 1 statement each
    // (a let declaration is only legal in the initializer); thenBody is the loop body.
    std::vector<Stmt> forInit, forStep;
    // v0.23.49-dev: switch (subject) { case C1: ... default: ... }, with Pascal
    // semantics — each case body runs to its end and drops out of the
    // statement, so there is no fallthrough and no per-case break (a `break`
    // inside a case body still means the innermost loop: a switch never opens
    // one). caseExprs and caseBodies are index-paired; the default body, when
    // present, rides in elseBody with hasDefault set. `label` names the
    // statement: a while or a for may declare one (`outer: while ...`) and a
    // break or continue may consume one (`break outer;`).
    std::vector<E> caseExprs;
    std::vector<std::vector<Stmt>> caseBodies;
    bool hasDefault=false;
    std::string label;
    Stmt(Kind kind):k(kind){}
    Stmt(Stmt&&)=default; Stmt& operator=(Stmt&&)=default;
    Stmt(const Stmt&)=delete; Stmt& operator=(const Stmt&)=delete;
};

// P5c: one 8-byte field of a global aggregate whose initial value is the
// address of a named symbol (a function, a string literal's storage, or
// &global). The field's bytes in the object are zero; the linker writes
// the symbol's link-time address (+ addend) and, in a shared object,
// emits an R_AARCH64_RELATIVE (defined symbol) or R_AARCH64_ABS64
// (import) dynamic relocation for the slot, so the table is provable
// from the final .so bytes + .rela.dyn alone. offset is relative to
// the owning global's first byte.
struct DataReloc { uint64_t offset=0; std::string symbol; int64_t addend=0; };

struct Global { std::string name;
    // C-IMP-4 (§3.6): the source spelling of the name. `name` is the ABI
    // symbol (mangled when the source name is non-ASCII); DWARF prints the
    // source spelling, addresses use the ABI symbol.
    std::string sourceName; bool external=false; int32_t init=0; uint64_t wideInit=0; Ty ty=Ty::I32; bool isArray=false; uint32_t count=1; uint64_t align=4; bool runtimeInit=false; E initExpr; bool isString=false; bool isBool=false; FuncSig funcSig; bool isFunc=false; FuncSig returnFuncSig; bool returnIsFunc=false;
    std::vector<Stmt> runtimeInitStatements;
    // v0.23.51-dev: thread-local storage. A `tls let x : T = …` global lives in
    // a per-thread block addressed through TPIDR_EL0 (local-exec), so each
    // thread sees its own copy and there is no need for a dynamic loader's
    // TLS descriptor.
    bool tls=false;
    // v0.23.67-dev: `const g : T = e;` — a file-scope binding no assignment
    // may change. It occupies the same .data/.bss bytes a `let` global does;
    // the guarantee is the compiler's (every store is refused at check time),
    // not the image's (nothing marks the bytes read-only).
    bool isConst=false;
    // Compiler-generated immutable byte tables (for example CN enumloop
    // metadata).  They are arrays rather than strings, but belong in rodata.
    bool readOnlyData=false;
    std::vector<uint8_t> rawData;
    // P5c: address-valued fields of the aggregate initializer (see
    // DataReloc). Non-empty forces .data placement even when rawData
    // is all zero: the slots must exist in the file for the loader
    // relocation to land on.
    std::vector<DataReloc> dataRelocs;
    // v0.23.31-dev: the per-dimension lengths of a multi-dimensional global
    // (`T[N][M]`), outermost first. `count` stays the total element count, so
    // `.data`/`.bss` sizing and the constant image repeat are unchanged; only
    // the bounds check and the outer stride read the individual lengths.
    std::vector<uint32_t> dims;
    // v0.23.13-dev (P3.4): the placeholder @embed puts in `globals` for the bytes
    // it read. An included file contributes declarations only, and its embedded
    // bytes are not among them, so this is how the merge tells them apart from a
    // global the included file actually declared.
    bool fromEmbed=false;
    // v0.23.13-dev (P3.4): arrived through `include`, so a definition in the
    // including file supersedes it rather than colliding with it.
    bool fromInclude=false; };

struct Function { std::string name;
    // C-IMP-4 (§3.6): the source spelling of the name; see Global::sourceName.
    std::string sourceName; std::vector<std::string> params;
    // v0.23.77-dev: `static let n: T = e;` inside the body. The pair is the
    // source name and the mangled global symbol that holds its storage; Sema
    // resolves the first and renames every reference to the second.
    std::vector<std::pair<std::string,std::string>> statics; std::vector<bool> paramPtr; std::vector<bool> paramBool; std::vector<Ty> paramTypes; std::vector<std::vector<uint32_t>> paramDims; std::vector<FuncSig> paramFuncSig; std::vector<bool> paramIsFunc; std::vector<FuncSig> paramReturnFuncSig; std::vector<bool> paramReturnIsFunc; Ty retType=Ty::I32; std::vector<Stmt> body; bool external=false; bool returnPtr=false; bool returnBool=false;
    // v0.23.38-dev: a function may return a fn-pointer, and then the signature
    // travels beside the ptr return type exactly as it does beside a ptr
    // parameter. `return inc;` inside `fn get() -> fn(i32) -> i32` can be
    // checked against it, and a `let f: fn(i32) -> i32 = get();` knows what
    // it is holding. There is still no first-class function value: what comes
    // back is an address, and the signature says how to call through it.
    FuncSig returnFuncSig; bool returnIsFunc=false;
    // v0.23.82-dev [c10]: one level further — the signature of the fn value
    // the returned fn itself returns, when it returns one. A function
    // returning `fn() : Cb2` carries Cb2's signature here, which is what
    // lets `getGetCb2()()(41, 42)` be checked: the outer call's callee is
    // the inner call's result, and only this slot names what it returns.
    // A FuncSig cannot hold another FuncSig (its `ret` is a bare Ty::Ptr),
    // so the second order rides beside the first, filled at the same
    // capture point from the same pending slots.
    FuncSig returnReturnFuncSig; bool returnReturnIsFunc=false;
    // Position of the declaration (`fn`, or the `extern` in front of it) — the line
    // a debugger should show for the function's prologue. Filled in v0.23.12-dev.
    unsigned line=0,col=0;
    // Sema 报错归属（§3 清单 1）：声明所在源文件（lowering 填），空 = 未知，
    // compileProgram 逐函数置位时走现有 g_srcFile 回退。
    std::string sourceFile;
    // declaration standing in for a definition that lives in another file. A
    // definition in the including file supersedes it instead of colliding with
    // it — which is what makes "include the header, then define the functions"
    // work the way it does in C.
    bool fromInclude=false; };

bool constantInteger(const Expr& e, int64_t& out);

inline int structBaseId(Ty base,const std::string& field){
    if(tyIsStruct(base))return base.sid;
    if(tyIsPtrToStruct(base))return base.sid;
    throw Error("cannot read field '"+field+"' of "+tyNameFull(base)+": expected a struct or a ptr<S>");
}

inline const StructField* structFieldOf(Ty base,const std::string& field){
    const StructField* f=structOf(structBaseId(base,field)).find(field);
    return f;
}

inline bool structHasArrayField(uint32_t sid){
    const StructDef& s=structOf(sid);
    // v0.23.70-dev: a union literal initializes only its first member, so an
    // array in any other member does not stand in the way of a literal.
    if(s.isUnion){
        const StructField& f=s.fields.front();
        return f.len>0||(tyIsStruct(f.ty)&&structHasArrayField(f.ty.sid));
    }
    for(const auto& f:s.fields){
        if(f.len>0)return true;
        if(tyIsStruct(f.ty)&&structHasArrayField(f.ty.sid))return true;
    }
    return false;
}

inline bool isLValue(const Expr& e){
    return e.k==Expr::Var||e.k==Expr::Index||e.k==Expr::Field||e.k==Expr::Deref;
}

inline const StructField* arrayFieldOf(Ty base,const Expr& field){
    if(field.k!=Expr::Field)return nullptr;
    const StructField* f=structFieldOf(base,field.name);
    if(!f||f->len==0)return nullptr;
    return f;
}

struct SrcPathOpts { std::string embedDir, includeDir; };

extern SrcPathOpts g_srcPathOpts;

struct IncludeState {
    std::set<std::string> done;        // resolved paths already pulled in
    std::vector<std::string> stack;    // the chain currently being parsed, for cycle messages
};

inline int64_t castConstValue(int64_t v,Ty to){
    switch(to.k){
        case Ty::I8:  return (int64_t)(int8_t)(uint8_t)(uint64_t)v;
        case Ty::I16: return (int64_t)(int16_t)(uint16_t)(uint64_t)v;
        case Ty::U8:  return (int64_t)(uint64_t)(uint8_t)(uint64_t)v;
        case Ty::Char:return (int64_t)(uint64_t)(uint8_t)(uint64_t)v;   // v0.23.69-dev: truncate to low 8 bits like u8
        case Ty::U16: return (int64_t)(uint64_t)(uint16_t)(uint64_t)v;
        case Ty::U32: return (int64_t)(uint64_t)(uint32_t)(uint64_t)v;
        case Ty::I32: return (int64_t)(int32_t)v;
        // v0.23.60-dev: integer -> bool folds to 0/1, the same value gen(Cast)
        // materializes at run time (CSET W, ne), so a constant-folding path and
        // the code generator cannot disagree about what `(bool)x` means.
        case Ty::Bool: return v!=0?1:0;
        default:      return v;   // i64, u64 and ptr keep every bit
    }
}

constexpr uint32_t kMaxFrameBytes=32768u;
constexpr uint32_t kMaxHighArrayBytes=24568u;
constexpr uint32_t kMaxNonFrameArrayElements=4194304u;

inline uint32_t localArrayElemLimit(Ty elem){const uint32_t esz=tySize(elem);return esz?kMaxHighArrayBytes/esz:1u;}

} // namespace aster
