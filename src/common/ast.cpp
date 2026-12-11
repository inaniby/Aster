// Definitions for src/common/ast.h (type registries, layout, folding).
#include "common/ast.h"

namespace aster {

std::vector<StructDef> g_structs;

std::map<std::string, int> g_structIndex;

std::vector<EnumDef> g_enums;

std::map<std::string, int> g_enumIndex;

std::map<std::string, int64_t> g_enumConsts;

std::map<std::string,TypeAlias> g_typeAlias;

void layoutStruct(StructDef& s,const Token& id) {
    constexpr uint64_t kMaxStructSpan=0xffffffffULL;
    uint64_t off = 0; uint32_t align = 1;
    const auto tooLarge=[&](const StructField& f,uint64_t at){
        throw Error(loc(id.line,id.col,std::string(structKindName(s))+" "+id.s+" is too large: field '"+f.name+
                        "' reaches offset "+std::to_string(at)+" (field offsets are 32-bit)"));
    };
    // v0.23.70-dev: a union is the struct layout with one difference — every
    // member sits at offset 0, so its alignment is the widest member's and its
    // size is the widest member's size rounded up to that alignment. That is
    // exactly C's union layout, so an Aster union is byte-for-byte ABI-equal to
    // the C header's. `widest` (not fields.back(), which for a union need not
    // be the largest) names the field a size overflow is reported against.
    if (s.isUnion) {
        uint64_t maxSize = 0;
        const StructField* widest = &s.fields.front();
        for (auto& f : s.fields) {
            f.offset = 0;
            const uint32_t a = tyAlign(f.ty);
            if (a > align) align = a;
            const uint64_t elemSize = tySize(f.ty);
            const uint64_t fieldSize = f.len ? elemSize * f.len : elemSize;
            if (fieldSize > maxSize) { maxSize = fieldSize; widest = &f; }
            if (fieldSize > kMaxStructSpan) tooLarge(f,fieldSize);
        }
        const uint64_t size = (maxSize + align - 1u) & ~(uint64_t)(align - 1u);
        if (size > kMaxStructSpan) tooLarge(*widest,size);
        s.align = align; s.size = (uint32_t)size;
        return;
    }
    for (auto& f : s.fields) {
        // v0.23.29-dev: an array field owns `sizeof(elem) * len` bytes, aligned
        // to the element's alignment — exactly the storage a same-element array
        // would occupy. A scalar field owns `sizeof(ty)` as before.
        const uint32_t a = tyAlign(f.ty);
        const uint64_t elemSize = tySize(f.ty);
        const uint64_t fieldSize = f.len ? elemSize * f.len : elemSize;
        if (a > align) align = a;
        off = (off + a - 1u) & ~(uint64_t)(a - 1u);
        // The check is before the store, not after the loop: `f.offset` is a
        // uint32_t, and a running offset that has already passed the limit is
        // a size the struct must never be given.
        if (off > kMaxStructSpan) tooLarge(f,off);
        f.offset = (uint32_t)off;
        off += fieldSize;
        if (off > kMaxStructSpan) tooLarge(f,off);
    }
    s.align = align;
    // The final round-up can still push a struct that was under the limit on
    // every field over it, so the limit is asserted on the size too — the same
    // message, so there is one way to be told.
    const uint64_t size = (off + align - 1u) & ~(uint64_t)(align - 1u);
    if (size > kMaxStructSpan) tooLarge(s.fields.back(),size);
    s.size = (uint32_t)size;
}

bool initializerFits(Ty t,const Expr& e,int64_t folded){
    // v0.23.28-dev: `true`/`false` fill a bool slot and only a bool slot. A
    // bool array element is one, so this is where an out-of-range fill is
    // reported; a bool *scalar* takes its own branch, as it always did.
    if(e.k==Expr::Num&&e.boolLit)return t==Ty::Bool;
    if(e.k==Expr::Num){
        // A bare literal's low bits are what gets stored. It fits a narrow slot
        // only when its value is inside that slot's range; the 32-bit-and-wider
        // slots accept any literal (their low bits are stored, as i32 always did).
        if(t==Ty::I8) return (uint64_t)e.n<=127u;
        if(t==Ty::I16)return (uint64_t)e.n<=32767u;
        if(t==Ty::U8) return (uint64_t)e.n<=255u;
        if(t==Ty::Char)return (uint64_t)e.n<=255u;   // v0.23.69-dev
        if(t==Ty::U16)return (uint64_t)e.n<=65535u;
        if(t==Ty::Bool)return (uint64_t)e.n<=1u;
        // v0.23.61-dev: u32 is 32 bits wide too. Accepting any literal let
        // `let x: u32 = 4294967296;` silently store 0; the literal has to fit
        // the slot, exactly as the folded-expression path below requires.
        if(t==Ty::U32)return (uint64_t)e.n<=0xFFFFFFFFu;
        // v0.23.48-dev: an i64 slot's signed range, checked here rather than in
        // the parser — u64 now takes every literal up to 2^64-1, and only the
        // declaration knows which slot the value was meant for.
        if(t==Ty::I64) return (uint64_t)e.n<=0x7fffffffffffffffULL;
        // v0.23.63-dev: an enum slot is an i32 underneath, so a literal has to
        // fit i32 — `let c: Color = 4294967296;` used to be accepted and
        // silently truncated. Without this the case falls through to `return
        // true`, and tyAssignable's own `initializerFits` test is the only
        // range check on the enum <- i32-constant path.
        if(t.k==Ty::Enum)return enumValueFits((int64_t)e.n);
        return true;
    }
    switch(t.k){
        case Ty::I8:  return folded>=-128&&folded<=127;
        case Ty::I16: return folded>=-32768&&folded<=32767;
        case Ty::U8:  return folded>=0&&folded<=255;
        case Ty::Char:return folded>=0&&folded<=255;   // v0.23.69-dev
        case Ty::U16: return folded>=0&&folded<=65535;
        case Ty::U32: return folded>=0&&(uint64_t)folded<=0xFFFFFFFFu;
        // v0.23.48-dev: u64 holds every folded value's bit pattern exactly: a
        // negative fold is the sign-extended view of a u64 value (-1 is
        // 2^64-1), never a truncation, so the slot accepts it as it stands.
        case Ty::U64: return true;
        case Ty::Bool: return folded==0||folded==1;
        // v0.23.63-dev: the same i32 range for a folded constant, so
        // `let c: Color = 1 + 4294967295;` is refused too and not just the
        // bare literal.
        case Ty::Enum: return enumValueFits(folded);
        default:      return true;   // i64 holds everything; i32 truncates as before
    }
}

bool constantInteger(const Expr& e,int64_t& out){
    thread_local unsigned depth=0;
    RecursionGuard depthGuard(depth,g_maxLoweringDepth,"constant expression");
    int64_t a=0,b=0;
    switch(e.k){
        // v0.23.25-dev: a bool literal is not an integer constant. Folding it
        // to 0/1 here would let `let x: i32 = true;` and `a[true]` through the
        // constant paths, which is exactly the interchangeability the type
        // system forbids; the bool-specific readers test boolLit directly.
        case Expr::Num: if(e.boolLit||e.isFloat)return false; out=static_cast<int64_t>(e.n); return true;
        case Expr::SizeOf: case Expr::Len: out=static_cast<int64_t>(e.n); return true;   // v0.23.35-dev
        // v0.23.48-dev: a cast of a foldable operand folds too, narrowed the
        // same way gen(Cast) narrows at run time.
        case Expr::Cast: {
            if(!constantInteger(*e.a,a))return false;
            out=castConstValue(a,e.ty);return true;
        }
        case Expr::Neg:
            if(!constantInteger(*e.a,a)||a==INT64_MIN)return false;
            out=-a;return true;
        case Expr::Add:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b))return false;
            return !__builtin_add_overflow(a,b,&out);
        case Expr::Sub:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b))return false;
            return !__builtin_sub_overflow(a,b,&out);
        case Expr::Mul:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b))return false;
            return !__builtin_mul_overflow(a,b,&out);
        case Expr::Div:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b)||b==0||(a==INT64_MIN&&b==-1))return false;
            out=a/b;return true;
        case Expr::Mod:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b)||b==0||(a==INT64_MIN&&b==-1))return false;
            out=a%b;return true;
        case Expr::BitAnd:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b))return false;
            out=a&b;return true;
        case Expr::BitOr:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b))return false;
            out=a|b;return true;
        case Expr::BitXor:
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b))return false;
            out=a^b;return true;
        case Expr::BitNot:
            if(!constantInteger(*e.a,a))return false;
            out=~a;return true;
        // A shift is the one operator here whose count is not part of the
        // result's type, and whose C semantics are undefined past the width;
        // refuse to fold an out-of-range count rather than pick a meaning.
        case Expr::Shl: case Expr::Shr: {
            if(!constantInteger(*e.a,a)||!constantInteger(*e.b,b)||b<0||b>63)return false;
            if(e.k==Expr::Shl){
                if(__builtin_mul_overflow(a,(int64_t)1<<b,&out))return false;
                return true;
            }
            out=a>>b;return true;
        }
        default:return false;
    }
}

SrcPathOpts g_srcPathOpts;

} // namespace aster
