// Constant folding and comparison classification.
// P1: moved verbatim out of src/aster.cpp (no semantic change);
// `static` dropped so Codegen and Sema (via sema.h) share one definition.
#include "sema/sema.h"

namespace aster {

// ---------------------------------------------------------------------------
// Shared helpers: constant folding and comparison classification.
//
// These used to live inside Codegen, but v0.23.0-dev (P3.1) runs a semantic
// pass *before* any code is emitted, and that pass must decide the very same
// questions -- "does this index fold to a constant?" and "is this a
// comparison?" -- using the very same rules. Keeping one definition means the
// two passes can never drift apart.
// ---------------------------------------------------------------------------
// Constant folding for compile-time array bounds checks: literals and the
// +,-,*,/ combinations of them — plus, since v0.23.17-dev, `%`, the shifts
// and the bitwise operators, so `buf[(1 << 3) | 1]` is checked like `buf[9]`.
// Overflow, division by zero, and anything else (variables, calls,
// dereferences) simply do not fold, leaving the index unchecked at run time.
// P1 common: constantInteger (definition) -> src/common/ast.cpp
// v0.23.74-dev (F-06): `constantInteger` answers false for two different
// reasons — the expression is genuinely dynamic (a variable, a call), or it is
// built entirely from constants but the arithmetic cannot be evaluated (i64
// overflow, division by zero, an out-of-range shift count). The bounds check
// used to treat both the same way and simply `return`, so
// `a[9223372036854775807 + 1]` compiled and its wrapped runtime index landed
// back on a[0]. This predicate separates them: it asks only about the AST
// shape, never about the value.
bool constantShape(const Expr& e){
    switch(e.k){
        // A bool literal is deliberately not an integer constant here; the
        // type system refuses it at its own sites, and that refusal must not
        // be replaced by a bounds-check error.
        case Expr::Num: return !e.boolLit;
        case Expr::SizeOf: case Expr::Len: return true;
        case Expr::Cast: case Expr::Neg: case Expr::BitNot:
            return e.a && constantShape(*e.a);
        case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div:
        case Expr::Mod: case Expr::Shl: case Expr::Shr:
        case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:
            return e.a && e.b && constantShape(*e.a) && constantShape(*e.b);
        default:return false;
    }
}
// One entry for every compile-time array bounds check. A dynamic index stays
// dynamic (the run-time check, or --bounds-check, owns it); a constant-shaped
// index that cannot fold is now a hard error instead of an unchecked store.
bool foldedIndex(const Expr& index,int64_t& value){
    if(constantInteger(index,value))return true;
    if(constantShape(index))
        throw Error(loc(index.line,index.col,"array index constant expression overflows or is invalid"));
    return false;
}
// The value a bool array is filled with: the `true`/`false` literal, or the
// 0/1 integer constant a bool slot has always accepted. constantInteger folds
// the second and deliberately refuses the first (v0.23.25-dev), so the two
// spellings are read here — the same pair a bool scalar accepts — and the
// range check is left to initializerFits, which is what says `= 2` does not
// fit instead of pretending the initializer was not constant.
bool boolArrayValue(const Expr& e,int64_t& out){
    if(e.k==Expr::Num&&e.boolLit){out=static_cast<int64_t>(e.n);return true;}
    return constantInteger(e,out);
}
// A comparison, a && / || / ! combination, or a bool-typed value is a bool
// expression. Comparisons produce 0/1 through CSET; a bool variable holds an
// i32 whose truthiness is tested against 0, so no normalization is required.
bool isComparison(Expr::Kind k){
    return k==Expr::Eq||k==Expr::Ne||k==Expr::Lt||k==Expr::Le||k==Expr::Gt||k==Expr::Ge;
}
// v0.23.26-dev: the null pointer constant. The literal `0` is Aster's spelling
// of a null `ptr` — as in C, and for the same reason: an address has no
// arithmetic relationship to an integer, but a program has to be able to say
// "nothing here". It may initialize, be assigned to, be passed to and be
// returned from a ptr, and it is the only integer a ptr may be compared with.
// `false` is a Bool literal whose value is also 0, so the boolLit flag must be
// consulted: a bool is not an address, and never was.
bool isNullConstant(const Expr& e){return e.k==Expr::Num&&!e.boolLit&&e.n==0;}
// P1 common: promoteInt -> src/common/ast.h
// P1 common: opIsUnsigned -> src/common/ast.h
// May a value of type `from` be stored into a slot of type `to`?
//
//   * the same type always may;
//   * a folded constant takes on the target type, range-checked by
//     initializerFits (this is what lets `let b: u8 = 200;` and
//     `let q: i64 = 3000000000;` through while rejecting `let b: u8 = 300;`);
//   * i32 and u32 interconvert, sharing one 32-bit representation;
//   * a narrower integer widens losslessly to a wider one;
//   * everything else — narrowing a value, mixing in a bool or a pointer — is
//     an error. There is no *implicit* truncation: a cast is how a program asks
//     for one (v0.23.48-dev), and silently dropping bits would be a bug.
bool tyAssignable(Ty to,Ty from,const Expr& e){
    if(to==from)return true;
    // v0.23.61-dev: enum nominal isolation, built on the i32 representation.
    //   * enum <-> enum  : only the very same enum (same sid) is assignable.
    //   * enum <- i32    : only a compile-time i32 constant that fits i32
    //                      (every enumerator value does, so any literal passes).
    //   * i32  <- enum   : free — the underlying storage is i32.
    //   * anything else (enum<->other integer, ptr, bool, struct) is an error.
    if(to.k==Ty::Enum||from.k==Ty::Enum){
        if(to.k==Ty::Enum&&from.k==Ty::Enum)return to.sid==from.sid;
        int64_t v=0;
        if(to.k==Ty::Enum)return from.k==Ty::I32&&constantInteger(e,v)&&initializerFits(to,e,v);
        return from.k==Ty::Enum&&to.k==Ty::I32;
    }
    // CN class references are nominal pointers. A subclass reference may flow
    // to an ancestor slot; unrelated class references remain incompatible.
#if ASTER_CN_FRONTEND_AVAILABLE
    if(cnClassPointerCanUpcast(to,from))return true;
#endif
    // v0.23.26-dev: the null pointer constant is the one integer a ptr slot
    // accepts. Everything else about pointers is unchanged — no cast, no
    // truncation, no address arithmetic into a value.
    if(to==Ty::Ptr)return isNullConstant(e);
    int64_t v=0;
    if(constantInteger(e,v))return tyIsInteger(to)&&initializerFits(to,e,v);
    if(!tyIsInteger(to)||!tyIsInteger(from))return false;
    if(to==Ty::I64)return true;                     // every integer widens to i64
    const uint32_t wt=tySize(to),wf=tySize(from);
    if(wt<wf)return false;                          // narrowing
    if(wt==wf)return (to==Ty::I32&&from==Ty::U32)||(to==Ty::U32&&from==Ty::I32)||(to==Ty::U32&&tyIsUnsigned(from))||(to==Ty::U64&&from==Ty::I64);
    return true;                                    // u8/u16 -> wider: zero-extension is lossless
}
// AArch64 condition code for a comparison: eq, ne, lt, le, gt, ge. The ordered
// comparisons have two spellings — LO/LS/HI/HS compare the operands as unsigned
// values, LT/LE/GT/GE as signed ones (v0.23.2-dev). eq/ne do not care.
int comparisonCond(Expr::Kind k,bool unsignedCompare){
    switch(k){
        case Expr::Eq: return 0;
        case Expr::Ne: return 1;
        case Expr::Lt: return unsignedCompare?3:11;   // LO : LT
        case Expr::Le: return unsignedCompare?9:13;   // LS : LE
        case Expr::Gt: return unsignedCompare?8:12;   // HI : GT
        default:       return unsignedCompare?2:10;   // HS : GE
    }
}
// Name of the GOT-style address slot that stands in for a global in shared-object output.
std::string gatSymbol(const std::string& n){return "__aster_gat_"+n;}
// v0.23.52-dev: the same slot for a thread-local global in shared-object output.
// Initial-exec addresses a TLS variable as `TPIDR_EL0 + offset`, and in a shared
// object the offset is not a link-time constant — the loader computes it once per
// module — so it lives in a GOT slot filled by an R_AARCH64_TLS_TPREL64
// relocation instead of in an immediate. The slot's name is deliberately its own:
// a TLS slot must never be confused with the ordinary `__aster_gat_` one, which
// holds an absolute address and is filled by R_AARCH64_RELATIVE.
// Like gatSymbol above it names a local slot, not a dynamic symbol: the TPREL
// relocation carries the block offset in its addend and references STN_UNDEF,
// which is exactly what GNU ld emits for a local `static __thread` (checked
// against `-fPIC -shared -ftls-model=initial-exec`), so nothing here reaches
// .dynsym and the version/hash sections built in v0.23.51-dev stay untouched.
// v0.23.52-dev: it is spelled as a GAT of the TLS symbol, not as a sibling of
// it. A PIC object carries a thread-local under `__aster_tls_<name>`, so the
// slot that names it is the ordinary `__aster_gat_` of that name — which keeps
// the "strip `__aster_gat_`, then strip `__aster_tls_`" rule a link already
// applies intact, and keeps a TLS slot out of the same namespace as a plain
// `__aster_tlsgat_` name would have been ambiguous about.
std::string gatTlsSymbol(const std::string& n){return gatSymbol("__aster_tls_"+n);}

} // namespace aster
