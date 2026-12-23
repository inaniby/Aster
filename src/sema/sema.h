// Semantic pass and constant-folding helpers.
// P1: moved verbatim out of src/aster.cpp (no semantic change).
// Sema itself is a single struct with inline methods; the constant
// folding free functions it shares with Codegen are declared here
// and defined in sema.cpp. compileProgram stays in aster.cpp: it is
// the pipeline driver and constructs Codegen (backend module).
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common/common.h"
#include "common/ast.h"

#ifndef ASTER_CN_FRONTEND_AVAILABLE
// Same detection as src/aster.cpp: the CN frontend is available when its
// sources are present. Guarded so an aster.cpp TU (which defines the macro
// before including this header) and a standalone TU agree.
#if __has_include("cn_parser.hpp") && __has_include("cn_lexer.hpp") && \
    __has_include("cn_lexer.cpp") && __has_include("cn_parser.cpp") && \
    __has_include("cn_formatter.hpp") && __has_include("cn_formatter.cpp") && \
    __has_include("cn_diagnostics.hpp")
#define ASTER_CN_FRONTEND_AVAILABLE 1
#else
#define ASTER_CN_FRONTEND_AVAILABLE 0
#endif
#endif

namespace aster {

// Constant folding helpers (defined in sema.cpp).
bool constantShape(const Expr& e);
bool foldedIndex(const Expr& index, int64_t& value);
bool boolArrayValue(const Expr& e, int64_t& out);
bool isComparison(Expr::Kind k);
bool isNullConstant(const Expr& e);
bool tyAssignable(Ty to, Ty from, const Expr& e);

#if ASTER_CN_FRONTEND_AVAILABLE
// CN class upcast check (defined in src/aster.cpp, beside the
// g_cnClassIndex / g_cnClassBase tables it reads).
bool cnClassPointerCanUpcast(Ty target, Ty source);
#endif

// ===========================================================================
// Semantic pass (v0.23.0-dev, P3.1)
//
// Type checking used to live inside Codegen, interleaved with instruction
// selection: "what type is this expression?" was answered by walking the very
// maps codegen fills in as it emits, so a rejected program might already have
// produced half a function. This pass decides the question first — over the
// whole AST, with its own scope stack, before a single byte is emitted.
//
// The rules and the diagnostic texts are deliberately identical to the ones
// codegen applied. Codegen keeps its own checks as a defensive backstop, so a
// rule can be duplicated but never silently dropped: every pre-existing
// program still compiles to exactly the same bytes, and every pre-existing
// rejection still reports the same message.
// ===========================================================================
// `Ty` is declared above the AST (see "Value types"): the parser, this pass and
// codegen all read the same enumeration.
struct Sema {
    // A local binding. `len > 0` marks a local T[len]: its name is a value of
    // type ptr (the frame address) wherever an expression uses it, exactly as
    // codegen treats the array's base slot. v0.23.28-dev carries the element
    // type alongside, because `a[i]` is a value of *that* type — answering
    // i32 for every subscript (which is what this pass used to do) is what
    // made `let x: i32 = i64arr[0]` look like a widening and `pts[0].f` look
    // like a field read off an i32.
    // v0.23.82-dev [d1lit]: the flow-tracked signature of the fn slot a
    // `ptr<ptr>` variable currently points at. A `Ty` cannot carry it (a
    // small value struct, "not complete inside its own definition"), so it
    // rides beside the storage type the same way `funcSig` does. Three
    // states: unknown (nothing is known yet), known (one signature), and
    // poisoned (a second assignment, or an escaped address, cleared it for
    // good — the narrow (B) rule never sets a poisoned variable again, so a
    // later store can only be unchecked, never mis-rejected). [d1pp] (A)
    // drops the (B) "any re-assignment of a known track poisons it" wrapper
    // — with snapshot/restore and joins, a re-assignment simply sets the
    // track by R1 again (the write-through update needs set semantics: a
    // known track must be replaceable, or `*pp = r` could never make p
    // Cb2). Escape poisoning stays sticky: a poisoned track is never set
    // again in this function. A global's track lives in `globalPointee`
    // instead, keyed by name and reset by every check() — a local Binding
    // cannot hold it, since find() walks only the local scopes.
    // v0.23.82-dev [d1pp]: a chain — this pointer points at the pointer
    // variable `pointsAt` (scope index `pointsAtDepth`, -1 for a global),
    // so `*pp` reads that variable's value. The chain target's current
    // track is looked up on demand, never mirrored: the target's scope is
    // always an ancestor of (or the same as) the holder's, so the target
    // outlives the holder, and a lookup after a join always sees the
    // merged track — a stored mirror would go stale at the join. One-level
    // and chain are mutually exclusive by construction: every R1 arm builds
    // a fresh track with only the relevant fields set.
    struct PointeeTrack { FuncSig sig; bool known=false; bool poisoned=false; std::string pointsAt; int pointsAtDepth=-1;
        // v0.23.82-dev [fv-init] (A): one order further — the signature of
        // the fn the pointee returns, when it returns one. It rides with
        // the track everywhere the track goes: evalPointeeRhs fills it,
        // write-through updates it, snapshots copy it, joins merge it by
        // the same optimistic rule as sig, and poison clears it. A Deref
        // read of a track whose return slot is known is then the R of
        // that read, so `let f: Cb = (*p)();` is refused at S (the
        // pointee returns Cb2, not Cb) and `let g: fn(): Cb2 = *p;`
        // is refused at R (the pointee returns Cb, not Cb2).
        FuncSig returnSig; bool returnKnown=false; };
    struct Binding { Ty ty=Ty::I32; uint32_t len=0; Ty elem=Ty::I32; std::vector<uint32_t> dims;
        // v0.23.37-dev: a fn-pointer binding carries its signature beside the
        // storage type Ty::Ptr, so an indirect call can check arity/argument
        // types and pick the right staging width and return width.
        FuncSig funcSig; bool isFunc=false;
        // v0.23.67-dev: `const x : T = e;` — every store to this name is
        // refused. It rides in the binding because that is what a store site
        // actually has in hand: `find()` walks the scopes and hands back this
        // record, so the check is one field away at every one of them.
        bool isConst=false;
        // v0.23.77-dev: a `static` local. The binding answers the source name
        // while Sema runs; annotateExpr rewrites every reference to this symbol
        // before Codegen looks, and Codegen's global path does the rest.
        std::string staticGlobal;
        // v0.23.82-dev [d1lit]: the flow-tracked pointee signature (see
        // PointeeTrack above). A fresh Binding starts unknown.
        PointeeTrack pointee;
        // v0.23.82-dev [fv]: the signature the variable's fn type returns,
        // when it returns a fn-pointer at all. A property of the declared
        // type (set once at the declaration, never by assignment), read by
        // funcSigOfExpr's Call branch so `let f: Cb = g();` is checked.
        bool returnIsFunc=false; FuncSig returnFuncSig{};
        // v0.23.82-dev [d1idx] (A) A1b: the flow-tracked pointee track of
        // each element of an array of addresses — the per-element
        // counterpart of `pointee` above. Only constant subscripts are
        // kept: a variable-subscript store clears the whole table (the
        // written slot is unknown, so every slot is unknown). It rides
        // in the Binding because that is what an IndexAssign has in hand
        // (mutableBinding), and a Binding is copied by value wherever
        // scopes are copied, so the table rides along for free; the
        // control-flow join merges it per index by the same optimistic
        // rule as `pointee` (see joinSnapshots). A global array's table
        // lives in Sema::globalElemPointee instead, keyed by name. The
        // default initializer keeps the existing aggregate initializers
        // warning-free under -Werror=missing-field-initializers.
        std::map<uint32_t,PointeeTrack> elemPointee{}; };
    unsigned typeDepth=0;
    const FlatStrMap<size_t>& arities;
    const FlatStrMap<char>& globalNames;
    const FlatStrMap<char>& externFunctions;
    const FlatStrMap<char>& arrayGlobals;
    // v0.23.67-dev: the file-scope names declared `const`. find() walks only
    // the local scopes, so a global's read-only bit has to travel the same way
    // every other global fact in this pass does.
    const FlatStrMap<char>& constGlobals;
    const FlatStrMap<uint32_t>& arrayLengths;
    // v0.23.31-dev: every file-scope array's full dimension list, outermost
    // first. `arrayLengths` answers only the outer length, which is all a
    // one-dimensional array ever needed; a subscript on a subscript needs the
    // inner ones too.
    const FlatStrMap<const std::vector<uint32_t>*>& arrayDims;
    // v0.23.5-dev (P3.3): the declared type of every global, parameter and
    // return value. The bool flags above answer "is it a pointer?" and "is it a
    // bool?", which a struct type answers too — but they cannot say *which*
    // struct, so the checks that need that read it from here.
    const FlatStrMap<Ty>& globalTypes;
    const FlatStrMap<const std::vector<Ty>*>& paramTypes;
    const FlatStrMap<Ty>& returnTypes;
    // v0.23.37-dev: the signature of every fn-pointer global. A local or
    // parameter carries its own (in Binding.funcSig); a global's is looked up
    // here, because find() only walks the local/parameter scopes.
    const FlatStrMap<const FuncSig*>& globalFuncSig;
    // v0.23.82-dev [fv]: the signature a fn-pointer global's fn type returns,
    // when it returns a fn-pointer at all — the parallel of globalFuncSig for
    // the return slot (Binding.returnFuncSig for locals/parameters).
    const FlatStrMap<const FuncSig*>& globalReturnFuncSig;
    // v0.23.38-dev: the signature a *function* hands back when its return type
    // is `fn(...)` (by name), and the signature each of its parameters asks
    // for (by name and position). Both parallel returnTypes / paramTypes: only
    // entries that spell a function type are present, so a missing entry means
    // "a bare ptr, nothing to check".
    const FlatStrMap<const FuncSig*>& returnFuncSig;
    // v0.23.82-dev [c10]: one level further — the signature of the fn value
    // the returned fn itself returns, by function name. Only entries whose
    // return type is a fn type returning a fn type are present; a missing
    // entry means "one order only, nothing deeper to check".
    const FlatStrMap<const FuncSig*>& returnReturnFuncSig;
    const FlatStrMap<std::vector<ParamSig>>& paramFuncSig;
    std::string fn; bool retPtr=false,retBool=false; Ty retType=Ty::I32;
    bool retIsFunc=false; FuncSig retFuncSig;
    // v0.23.82-dev [fv-init] (A): one order further — the signature of
    // the fn the function's returned fn returns, when it returns one.
    // check() seeds it from Function.returnReturnFuncSig beside the
    // first-order slot, so the Return site can R-check a returned value
    // against it exactly as it S-checks against retFuncSig.
    bool retReturnIsFunc=false; FuncSig retReturnFuncSig;
    std::vector<std::map<std::string,Binding>> scopes;
    // v0.23.82-dev [d1lit]: the flow-tracked pointee signature of every
    // `ptr<ptr>` global, keyed by source name. Reset by every check(), so
    // each function starts from unknown — a global's initializer runs in
    // the synthetic `__aster_init`, not in any function body, and is
    // deliberately not seeded from it. A local Binding answers first when
    // a name is shadowed.
    std::map<std::string,PointeeTrack> globalPointee;
    // v0.23.82-dev [d1idx] (A) A1b: the global counterpart of
    // Binding::elemPointee — the per-element pointee track of every
    // file-scope array, keyed by (mangled) name. Reset by every check(),
    // beside globalPointee, for the same reason: a global's initializer
    // runs in the synthetic `__aster_init`, not in any function body,
    // and is deliberately not seeded from it.
    std::map<std::string,std::map<uint32_t,PointeeTrack>> globalElemPointee;
    int loopDepth=0;
    // v0.23.49-dev: the labels of the loops currently open, innermost last,
    // pushed beside every loopDepth change. A `break outer;` finds its loop
    // by scanning this from the back — the same innermost-first order the
    // unlabeled form takes from loopDepth alone. Labels may repeat across
    // nesting levels; the innermost one wins, exactly as a variable does.
    std::vector<std::string> loopNames;

    // Signature tables are flat string-view maps (2026-12-16
    // cold codegen round 3; see FlatStrMap in common.h):
    // keys view the Function/Global names and several values
    // point into those records, so building the tables
    // allocates one slot array per table and copies no names
    // or signature vectors. Nothing iterates these tables
    // except the unknown-variable suggestion below, which
    // sorts its arity candidates to keep the old (sorted)
    // tie-break. Tables with no reader in this pass
    // (bool/pointer/bool-return sets, per-parameter flag
    // maps) are not passed.
    Sema(const FlatStrMap<size_t>& ar,const FlatStrMap<char>& gn,const FlatStrMap<char>& ef,
         const FlatStrMap<char>& ag,
         const FlatStrMap<char>& cg,
         const FlatStrMap<uint32_t>& al,
         const FlatStrMap<const std::vector<uint32_t>*>& ad,
         const FlatStrMap<Ty>& gt,const FlatStrMap<const std::vector<Ty>*>& pt,
         const FlatStrMap<Ty>& rt,const FlatStrMap<const FuncSig*>& gfs,
         const FlatStrMap<const FuncSig*>& grfs,
         const FlatStrMap<const FuncSig*>& rfs,
         const FlatStrMap<const FuncSig*>& rrfs,
         const FlatStrMap<std::vector<ParamSig>>& pfs)
      : arities(ar),globalNames(gn),externFunctions(ef),arrayGlobals(ag),constGlobals(cg),
        arrayLengths(al),
        arrayDims(ad),
        globalTypes(gt),paramTypes(pt),returnTypes(rt),globalFuncSig(gfs),globalReturnFuncSig(grfs),returnFuncSig(rfs),returnReturnFuncSig(rrfs),paramFuncSig(pfs){}

    // v0.23.67-dev: is this name read-only? A const local binding carries the
    // bit in its Binding; a const global is named in constGlobals, the way
    // every other file-scope fact reaches this pass. One question, one answer,
    // so the four store sites cannot drift apart on which one they consult.
    bool isConstName(const std::string& n) const {
        if(const Binding* b=find(n))return b->isConst;
        return constGlobals.count(n)!=0;
    }
    const Binding* find(const std::string& n) const {
        for(auto it=scopes.rbegin();it!=scopes.rend();++it){
            auto f=it->find(n);
            if(f!=it->end())return &f->second;
        }
        return nullptr;
    }
    // v0.23.37-dev: the signature of a fn-pointer name, or null when it is a
    // bare ptr (which keeps the legacy untyped indirect-call behaviour). A
    // local or parameter carries its own signature in its Binding; a global's
    // lives in globalFuncSig, since find() walks only the local scopes.
    const FuncSig* funcSigOf(const std::string& n) const {
        if(const Binding* b=find(n)){
            if(b->isFunc) return &b->funcSig;
            // v0.23.82-dev [s2]: a `static` local's signature lives under its
            // mangled global name (the parser rewrote it before
            // globalDeclaration); the Binding remembers that name in
            // staticGlobal, so follow it into globalFuncSig. A non-fn static
            // has no entry there and answers null, as before.
            if(!b->staticGlobal.empty()){
                if(const FuncSig* const* it=globalFuncSig.find(b->staticGlobal))return *it;
            }
        }
        if(const FuncSig* const* it=globalFuncSig.find(n))return *it;
        return nullptr;
    }
    // v0.23.82-dev [fv]: the signature a fn-pointer variable's fn type
    // returns, or null when it returns no fn-pointer (a bare ptr return, or
    // a non-fn value). The same three routes as funcSigOf, in the same
    // order: a local/parameter Binding's return slot, a `static` local's
    // mangled global name, then the global map. A variable whose fn type
    // returns a plain value has no entry anywhere and answers null, so its
    // call result stays unchecked exactly as before.
    const FuncSig* returnFuncSigOfVar(const std::string& n) const {
        if(const Binding* b=find(n)){
            if(b->returnIsFunc) return &b->returnFuncSig;
            if(!b->staticGlobal.empty()){
                if(const FuncSig* const* it=globalReturnFuncSig.find(b->staticGlobal))return *it;
            }
        }
        if(const FuncSig* const* it=globalReturnFuncSig.find(n))return *it;
        return nullptr;
    }
    // v0.23.38-dev: the signature a *value* carries, wherever it came from.
    // Three sources, in the order they are tried:
    //   - a declared fn-pointer: a local/parameter Binding, a global, or
    //     (new here) a struct field — each carries the signature it was
    //     declared with;
    //   - a function's own name in a value position: the signature is its
    //     parameter list and return type, which is what makes `h.onClick =
    //     inc` checkable and not merely "both sides are ptr";
    //   - a call to a function whose return type is `fn(...)`.
    // Anything else (a bare ptr, a literal, an arithmetic result) answers
    // null, and null means unchecked — the v0.23.37-dev rule for a value no
    // signature is known for.
    bool funcSigOfExpr(const Expr& e,FuncSig& out){
        switch(e.k){
            case Expr::Var: {
                if(const FuncSig* fs=funcSigOf(e.name)){out=*fs;return true;}
                // A function's name is its address, and its declaration is its
                // signature. An extern one has no address Aster may hand out
                // (typeOf refuses it), so it has no signature here either.
                if(!arities.count(e.name)||externFunctions.count(e.name))return false;
                const std::vector<Ty>* const* pt=paramTypes.find(e.name);
                if(!pt)return false;
                const Ty* rt=returnTypes.find(e.name);
                out.params=**pt;
                out.ret=rt?*rt:Ty::I32;
                return true;
            }
            case Expr::Field: {
                const Ty base=typeOf(*e.a);
                const int sid=structBaseId(base,e.name);
                if(const StructField* f=structOf(sid).find(e.name))
                    if(f->isFunc){out=f->funcSig;return true;}
                return false;
            }
            case Expr::Index: {
                if (!e.name.empty()) {
                    if (const FuncSig* fs=funcSigOf(e.name)) { out=*fs; return true; }
                }
                if (e.a && e.a->k==Expr::Field) {
                    const Ty base=typeOf(*e.a->a);
                    const StructField* f=structFieldOf(base,e.a->name);
                    if (f && f->isFunc) { out=f->funcSig; return true; }
                }
                return false;
            }
            case Expr::Call: {
                // v0.23.82-dev [c10]: an unnamed call — `X(args)` where X is
                // itself an expression — answers what calling X returns, one
                // order deeper than the named arms below. Only the shapes
                // with a second-order slot answer: a named call (the
                // function's own second-order map), a fn variable (its
                // Binding's return slot), a named array element (the array
                // Binding's return slot, which is the element type's). A
                // field call, a dereference and a further unnamed call have
                // no second-order slot and stay refused — a third order, and
                // method/deref nesting, are a later round, not this one.
                // The named arms below must NOT fall through to here: for a
                // named call the variable slot is the FIRST order, not the
                // second, so a `g()()` through a variable is refused.
                if(e.name.empty()){
                    if(!e.a)return false;
                    if(e.a->k==Expr::Call&&!e.a->name.empty()){
                        auto jt=returnReturnFuncSig.find(e.a->name);
                        if(jt){out=**jt;return true;}
                        return false;
                    }
                    if(e.a->k==Expr::Var){
                        if(const FuncSig* fs=returnFuncSigOfVar(e.a->name)){out=*fs;return true;}
                        return false;
                    }
                    if(e.a->k==Expr::Index){
                        // v0.23.82-dev [c10] §3.1 订正：具名数组下标分两种拼法
                        // —— primary() 为 `arr[i]` 建的 Index 把数组名放
                        // name 里、把下标放 a 里（postfix 的 `[` 支只接
                        // Field/Index/AddrOf 基，建出的 Index 才把基放 a、
                        // 把下标放 b、name 留空）。[fv] 的数组 Binding 返回
                        // 槽只能按名取，所以具名下标走 e.name；Var 基形
                        // （若有）仍走基名。两种都对不上才算无槽。
                        if(!e.a->name.empty()){
                            if(const FuncSig* fs=returnFuncSigOfVar(e.a->name)){out=*fs;return true;}
                            return false;
                        }
                        if(e.a->a&&e.a->a->k==Expr::Var){
                            if(const FuncSig* fs=returnFuncSigOfVar(e.a->a->name)){out=*fs;return true;}
                            return false;
                        }
                        return false;
                    }
                    if(e.a->k==Expr::Deref&&e.a->a){
                        // v0.23.82-dev [fv-init] (A): `(*p)()` — the call
                        // returns what the pointee returns, so S of the
                        // call is the pointee track's return slot. This is
                        // what refuses [fv-derefcall] (`let f: Cb =
                        // (*p)();` where p points at a `fn(): Cb2` slot:
                        // the call's value is a Cb2, not a Cb). The
                        // Deref arm of returnFuncSigOfExpr is the R twin
                        // of this arm; the two must not be confused — this
                        // one answers what the *call* is, that one what a
                        // Deref *read* returns.
                        const Expr* pe=e.a->a.get();
                        while((pe->k==Expr::Add||pe->k==Expr::Sub)&&pe->a)pe=pe->a.get();
                        FuncSig tsig;
                        if(pointeeReturnSigOfExpr(*pe,tsig)){out=tsig;return true;}
                        return false;
                    }
                    return false;
                }
                auto it=returnFuncSig.find(e.name);
                if(it){out=**it;return true;}
                // v0.23.82-dev [fv]: a call through a fn-pointer *variable*
                // returns what the variable's fn type returns — its return
                // signature rides on the Binding (locals/parameters) or in
                // the global map (globals, static locals via their mangled
                // name). The function-name lookup above stays first, so a
                // variable shadowed by a function still calls the function.
                if(const FuncSig* fs=returnFuncSigOfVar(e.name)){out=*fs;return true;}
                return false;
            }
            case Expr::Deref: {
                // v0.23.82-dev [d1lit]: a dereference reads the slot the
                // pointer points at, so the value carries the flow-tracked
                // pointee signature of the base pointer — the same field
                // DerefAssign checks. Pointer arithmetic keeps the base
                // (`*(p + n)` reads through p), so walk down the left spine
                // of Add/Sub first, exactly as DerefAssign does. This is
                // what lets the Let branch check `let f: Cb = *p;` and the
                // Assign/Return/call-argument checks see `*p` as a value.
                const Expr* pe=e.a.get();
                while((pe->k==Expr::Add||pe->k==Expr::Sub)&&pe->a)pe=pe->a.get();
                FuncSig tsig;
                if(pointeeSigOfExpr(*pe,tsig)){out=tsig;return true;}
                return false;
            }
            case Expr::FieldCall: {
                // v0.23.82-dev [fc]: a call through a vtable slot (a class
                // or interface method) or through a fn-pointer struct field
                // returns the callee's declared return value; when that
                // value is itself a function pointer, its signature rides
                // beside the slot field (the [r1c] pattern, applied to
                // vtable fields in cn lowering and to struct fields in the
                // classic parser). The slot field is found exactly as
                // Codegen's fieldSigOf finds it, so the check and the call
                // cannot disagree about which method a FieldCall reads. A
                // call through a global fn array element has no field to
                // read one from and is left alone.
                const Expr& target=*e.a;
                const StructField* f=nullptr;
                if(target.k==Expr::Index){
                    if(target.a&&target.a->k==Expr::Field){
                        const Ty base=typeOf(*target.a->a);
                        f=structFieldOf(base,target.a->name);
                    }
                }else if(target.k==Expr::Field){
                    const Ty base=typeOf(*target.a);
                    f=structFieldOf(base,target.name);
                }
                if(f&&f->returnIsFunc){out=f->returnFuncSig;return true;}
                return false;
            }
            default: return false;
        }
    }
    // v0.23.82-dev [fv-init] (A): R(E) — the signature of the fn value
    // the value of E returns, when E is a fn value that returns one. The
    // mirror of funcSigOfExpr, one order deeper: where funcSigOfExpr
    // answers S(E) (\"what signature is the fn value E\"), this answers
    // R(E) (\"what signature is the fn value E returns\"). It answers
    // only when the expression's own second-order slot says so:
    //   - Var, a variable: its Binding's return slot (locals/parameters)
    //     or the global map (globals, static locals via their mangled
    //     name) — returnFuncSigOfVar, the same three routes;
    //   - Var, a function name: the function's own first-order map
    //     (returnFuncSig) — R of a bare name is S of calling it, so the
    //     first-order slot is the answer, not the second; the Call arm
    //     below is the one that reads the second-order map;
    //   - Field / Index: the field's return slot (StructField), filled
    //     by the classic parser or by cn lowering;
    //   - Call, named: the callee's second-order map entry;
    //   - Deref: the pointee track's return slot (F1);
    //   - FieldCall: the slot field's second-order slot (F2).
    // A variable call or an array-element call has no second-order slot
    // (a Binding carries only one return slot, which is S of the
    // variable, not R of the call), so those answer false — unknown, do
    // not check — rather than mis-reading the first-order slot as a
    // second-order one. An unnamed call answers false for the same
    // reason: its R would be a third order, and no slot holds one.
    bool returnFuncSigOfExpr(const Expr& e,FuncSig& out){
        switch(e.k){
            case Expr::Var: {
                if(const FuncSig* fs=returnFuncSigOfVar(e.name)){out=*fs;return true;}
                // A bare function name: R of the name is S of calling it
                // — the first-order map, not the second. `getCb` returns
                // a Cb, so R(getCb) is Cb, the entry `returnFuncSig`
                // holds; the second-order map would hold what the
                // returned fn returns (a third order for the bare name),
                // which `getCb` does not even have. The Call arm below
                // is the one that reads the second-order map.
                auto it=returnFuncSig.find(e.name);
                if(it){out=**it;return true;}
                return false;
            }
            case Expr::Field: {
                const Ty base=typeOf(*e.a);
                const int sid=structBaseId(base,e.name);
                if(const StructField* f=structOf(sid).find(e.name))
                    if(f->returnIsFunc){out=f->returnFuncSig;return true;}
                return false;
            }
            case Expr::Index: {
                if (!e.name.empty()) {
                    if (const FuncSig* fs=returnFuncSigOfVar(e.name)) { out=*fs; return true; }
                }
                if (e.a && e.a->k==Expr::Field) {
                    const Ty base=typeOf(*e.a->a);
                    const StructField* f=structFieldOf(base,e.a->name);
                    if (f && f->returnIsFunc) { out=f->returnFuncSig; return true; }
                }
                return false;
            }
            case Expr::Call: {
                if(e.name.empty())return false;
                auto it=returnReturnFuncSig.find(e.name);
                if(it){out=**it;return true;}
                return false;
            }
            case Expr::Deref: {
                const Expr* pe=e.a.get();
                while((pe->k==Expr::Add||pe->k==Expr::Sub)&&pe->a)pe=pe->a.get();
                FuncSig tsig;
                if(pointeeReturnSigOfExpr(*pe,tsig)){out=tsig;return true;}
                return false;
            }
            case Expr::FieldCall: {
                const Expr& target=*e.a;
                const StructField* f=nullptr;
                if(target.k==Expr::Index){
                    if(target.a&&target.a->k==Expr::Field){
                        const Ty base=typeOf(*target.a->a);
                        f=structFieldOf(base,target.a->name);
                    }
                }else if(target.k==Expr::Field){
                    const Ty base=typeOf(*target.a);
                    f=structFieldOf(base,target.name);
                }
                if(f&&f->returnReturnIsFunc){out=f->returnReturnFuncSig;return true;}
                return false;
            }
            default: return false;
        }
    }
    // Two signatures are compatible when they are the same signature: the
    // parameter types one for one, and the return type. A fn-pointer is a bare
    // address at run time, so a mismatch the language waved through would be
    // a call staged the wrong way with no diagnostic anywhere.
    static bool sigEqual(const FuncSig& a,const FuncSig& b){
        if(!(a.ret==b.ret))return false;
        if(a.params.size()!=b.params.size())return false;
        for(size_t i=0;i<a.params.size();++i)if(!(a.params[i]==b.params[i]))return false;
        return true;
    }
    static std::string sigName(const FuncSig& s){
        std::string r="fn(";
        for(size_t i=0;i<s.params.size();++i){
            if(i)r+=", ";
            r+=tyNameFull(s.params[i]);
        }
        return r+") : "+tyNameFull(s.ret);
    }
    // May a value carrying `e`'s signature be stored where `toSig` is asked
    // for? A slot with no signature takes anything (a bare ptr keeps the
    // v0.23.37-dev behaviour), and a value with no known signature is
    // unchecked — which is what keeps an ordinary ptr assignment working.
    // A diagnostic context as string-view segments, joined
    // only on the throw path (2026-12-16 cold codegen round
    // 3): checkValue/checkPtrSig call sites used to build
    // "type mismatch assigning variable: "+name eagerly for
    // every let/assign/return -- an allocation per statement
    // for a string only an error reads. Segments view
    // literals and AST names, both live for the call.
    struct What {
        std::string_view seg[8];
        size_t n=0;
        What(const char* a){seg[n++]=a;}
        What(const std::string& a){seg[n++]=a;}
        What(std::string_view a,std::string_view b,
             std::string_view c=""){
            seg[n++]=a;seg[n++]=b;seg[n++]=c;
        }
        What(std::string_view a,std::string_view b,
             std::string_view c,std::string_view d,
             std::string_view e,std::string_view f="",
             std::string_view g=""){
            seg[n++]=a;seg[n++]=b;seg[n++]=c;seg[n++]=d;
            seg[n++]=e;seg[n++]=f;seg[n++]=g;
        }
        std::string str() const {
            size_t total=0;
            for(size_t i=0;i<n;++i)total+=seg[i].size();
            std::string out;
            out.reserve(total);
            for(size_t i=0;i<n;++i)out.append(seg[i]);
            return out;
        }
    };
    void checkPtrSig(const FuncSig* toSig,const Expr& e,What what){
        if(!toSig)return;
        FuncSig from;
        if(!funcSigOfExpr(e,from))return;
        if(!sigEqual(*toSig,from))
            throw Error(loc(e.line,e.col,what.str()+": expected "+sigName(*toSig)+", got "+sigName(from)));
    }
    // v0.23.82-dev [fv-init] (A): the R twin of checkPtrSig — may a value
    // carrying R(e) be stored where `toSig` (the slot's own return
    // signature) is asked for? The same shape: a slot with no return
    // signature takes anything, and a value with no known R is unchecked.
    // The caller gates on the slot's returnIsFunc; this wrapper only
    // compares, so a call site that already knows its slot returns a fn
    // can add one line beside its checkPtrSig. It sits beside
    // checkPtrSig in the class, so the global-initializer site outside
    // Sema reaches it the same way (`sema.checkReturnPtrSig`).
    void checkReturnPtrSig(const FuncSig* toSig,const Expr& e,What what){
        if(!toSig)return;
        FuncSig from;
        if(!returnFuncSigOfExpr(e,from))return;
        if(!sigEqual(*toSig,from))
            throw Error(loc(e.line,e.col,what.str()+": expected "+sigName(*toSig)+", got "+sigName(from)));
    }
    // v0.23.82-dev [d1lit]: the innermost Binding for a name, as find()
    // does, plus the static-local fallback — annotateExpr rewrites a static
    // reference to its mangled global name before the DerefAssign / R1
    // lookups run, so a mangled name has to answer the Binding that carries
    // it in staticGlobal (the same fallback funcSigOf uses, [s2]).
    Binding* mutableBinding(const std::string& n){
        for(auto it=scopes.rbegin();it!=scopes.rend();++it){
            auto f=it->find(n);
            if(f!=it->end())return &f->second;
        }
        for(auto it=scopes.rbegin();it!=scopes.rend();++it)
            for(auto& kv:*it)
                if(!kv.second.staticGlobal.empty()&&kv.second.staticGlobal==n)return &kv.second;
        return nullptr;
    }
    // v0.23.82-dev [d1lit]: the flow-tracked signature of the fn slot the
    // pointer variable n currently points at, or null when nothing is known
    // (or the track was poisoned). A local Binding answers first, so a
    // shadowing local wins over the global map; a static local answers
    // under its mangled name.
    const FuncSig* pointeeSigOfName(const std::string& n) const {
        if(const Binding* b=find(n)){ if(b->pointee.known)return &b->pointee.sig; return nullptr; }
        for(auto it=scopes.rbegin();it!=scopes.rend();++it)
            for(const auto& kv:*it)
                if(!kv.second.staticGlobal.empty()&&kv.second.staticGlobal==n){
                    if(kv.second.pointee.known)return &kv.second.pointee.sig;
                    return nullptr;
                }
        auto it=globalPointee.find(n);
        if(it!=globalPointee.end()&&it->second.known)return &it->second.sig;
        return nullptr;
    }
    // v0.23.82-dev [d1pp]: the full flow-tracked pointee state of a name —
    // the same three-way lookup pointeeSigOfName does, but answering the
    // track even when its one-level signature is unknown, so a caller can
    // see a chain (or a poison) instead of only a known signature.
    const PointeeTrack* pointeeTrackOfName(const std::string& n) const {
        if(const Binding* b=find(n))return &b->pointee;
        for(auto it=scopes.rbegin();it!=scopes.rend();++it)
            for(const auto& kv:*it)
                if(!kv.second.staticGlobal.empty()&&kv.second.staticGlobal==n)return &kv.second.pointee;
        auto it=globalPointee.find(n);
        if(it!=globalPointee.end())return &it->second;
        return nullptr;
    }
    // v0.23.82-dev [d1pp]: the scope index holding n's Binding, or -1 for
    // a global. A chain records this alongside the name so a later lookup
    // cannot mistake a shadowing inner variable for the target ([fp-shadow]).
    int scopeDepthOfName(const std::string& n) const {
        for(size_t i=scopes.size();i-- > 0;){
            if(scopes[i].count(n))return (int)i;
            for(const auto& kv:scopes[i])
                if(!kv.second.staticGlobal.empty()&&kv.second.staticGlobal==n)return (int)i;
        }
        if(globalNames.count(n))return -1;
        return -2;
    }
    // v0.23.82-dev [d1pp]: is n a plain pointer variable (a slot that can
    // hold a chain)? A fn variable's signature lives in funcSig, not in
    // the track, so `&fp` builds a one-level track, never a chain.
    bool isPlainPtrVar(const std::string& n) const {
        if(const Binding* b=find(n))return b->ty==Ty::Ptr&&!b->isFunc;
        for(auto it=scopes.rbegin();it!=scopes.rend();++it)
            for(const auto& kv:*it)
                if(!kv.second.staticGlobal.empty()&&kv.second.staticGlobal==n)
                    return kv.second.ty==Ty::Ptr&&!kv.second.isFunc;
        auto gt=globalTypes.find(n);
        return gt&&*gt==Ty::Ptr&&!globalFuncSig.count(n);
    }
    // v0.23.82-dev [d1pp]: the current track of the variable a chain
    // names, looked up on demand by (pointsAt, pointsAtDepth). Null when
    // the name is not there any more — it cannot be while the holder is
    // alive (a chain's target outlives its holder), but a stale depth
    // after a scope was popped and another pushed in its place must not
    // answer a different variable, so the found Binding has to be the
    // plain pointer the chain was built on.
    const PointeeTrack* chainTargetTrack(const PointeeTrack& t) const {
        if(t.pointsAt.empty())return nullptr;
        if(t.pointsAtDepth<0){
            auto it=globalPointee.find(t.pointsAt);
            if(it!=globalPointee.end())return &it->second;
            return nullptr;
        }
        size_t d=(size_t)t.pointsAtDepth;
        if(d>=scopes.size())return nullptr;
        auto it=scopes[d].find(t.pointsAt);
        if(it==scopes[d].end())return nullptr;
        if(it->second.ty!=Ty::Ptr||it->second.isFunc)return nullptr;
        return &it->second.pointee;
    }
    // v0.23.82-dev [d1pp]: the signature of the fn slot a pointer variable
    // ultimately points at — its one-level track when it points straight
    // at a fn slot, else the one-level track of the variable its chain
    // names. One hop only: a chain to a chain is not followed (for the
    // DerefAssign check that is exact — `**pp` on a two-hop chain denotes
    // the middle variable's slot, not a fn slot — and for the R1-Deref arm
    // the chain-copy fallback covers the rest). False when neither is
    // known. Deliberately separate from pointeeSigOfExpr (which
    // funcSigOfExpr uses): the value `**pp` must stay unresolved there,
    // so a direct two-level call is still refused — the read/call side
    // stays over-rejected per the (A) rulings.
    bool ultimatePointeeSigOfName(const std::string& n,FuncSig& out) const {
        if(const FuncSig* s=pointeeSigOfName(n)){out=*s;return true;}
        if(const PointeeTrack* t=pointeeTrackOfName(n)){
            if(!t->pointsAt.empty()){
                if(const PointeeTrack* tt=chainTargetTrack(*t)){
                    if(tt->known){out=tt->sig;return true;}
                }
            }
        }
        return false;
    }
    // v0.23.82-dev [fv-init] (A): the return-signature twin of the above
    // — the signature of the fn the slot a pointer variable ultimately
    // points at returns. One hop only, same as the S twin: a chain to a
    // chain is not followed (for the DerefAssign R check that is exact —
    // `**pp` on a two-hop chain denotes the middle variable's slot). The
    // holder's own return slot wins over the chain target's: a chain
    // holder points at a pointer, and a pointer's own R is what a Deref
    // read of it returns — only when the holder carries none does the
    // target's R describe the slot the dereference lands on.
    bool ultimatePointeeReturnSigOfName(const std::string& n,FuncSig& out) const {
        if(const PointeeTrack* t=pointeeTrackOfName(n)){
            if(t->returnKnown&&!t->poisoned){out=t->returnSig;return true;}
            if(!t->pointsAt.empty()){
                if(const PointeeTrack* tt=chainTargetTrack(*t)){
                    if(tt->returnKnown&&!tt->poisoned){out=tt->returnSig;return true;}
                }
            }
        }
        return false;
    }
    // v0.23.82-dev [d1pp] (A): a snapshot of every pointee track — one
    // map per scope, parallel to `scopes`, plus the global map — for
    // control-flow joins. Only tracks are snapshotted, never Bindings, so
    // a snapshot/restore cannot disturb a type, a signature or a scope.
    // Flat entries (2026-12-16 cold codegen round 3): a
    // snapshot used to be two std::maps per scope (name ->
    // track, name -> elem table), so every if/while/for/
    // switch paid two red-black node allocations plus two
    // key copies per in-scope binding per snapshot -- three
    // snapshots and a join copy per branch, almost always
    // for tracks that are all unknown. Entries now sit in
    // one vector keyed by the Binding's address: scope maps
    // are node-stable, a binding outlives every snapshot
    // taken over it (restores run before its scope pops),
    // and a same-scope redeclaration overwrites the same
    // node the old name lookup found. The global maps stay
    // maps: they are empty unless a global track was set.
    struct PointeeSnapshot {
        struct Entry {
            Binding* binding;
            PointeeTrack track;
            // v0.23.82-dev [d1idx] (A) A1b: the per-element
            // tracks ride beside the scalar track, as they
            // did in the parallel elemScopes maps.
            std::map<uint32_t,PointeeTrack> elem;
        };
        std::vector<Entry> entries;
        std::map<std::string,PointeeTrack> globals;
        std::map<std::string,std::map<uint32_t,PointeeTrack>> elemGlobals;
    };
    PointeeSnapshot snapshotPointee() {
        PointeeSnapshot s;
        size_t total=0;
        for(const auto& sc:scopes)total+=sc.size();
        s.entries.reserve(total);
        for(auto& sc:scopes)
            for(auto& kv:sc){
                PointeeSnapshot::Entry e;
                e.binding=&kv.second;
                e.track=kv.second.pointee;
                if(!kv.second.elemPointee.empty())
                    e.elem=kv.second.elemPointee;
                s.entries.push_back(std::move(e));
            }
        s.globals=globalPointee;
        s.elemGlobals=globalElemPointee;
        return s;
    }
    void restorePointee(const PointeeSnapshot& s){
        for(const auto& e:s.entries){
            e.binding->pointee=e.track;
            // v0.23.82-dev [d1idx] (A) A1b: the per-element
            // table restores beside the track above.
            e.binding->elemPointee=e.elem;
        }
        globalPointee=s.globals;
        globalElemPointee=s.elemGlobals;
    }
    // v0.23.82-dev [d1pp] (A): the optimistic join of two tracks. A track
    // is kept when both arms agree (the same one-level signature, or the
    // same chain); a known track survives when the other arm knows
    // nothing; two known-but-different tracks cancel to unknown; a
    // poisoned track survives only when both arms poisoned it (a known
    // track beats poisoned). This is sound because a track is only ever
    // used to refuse a write: a kept track is exact on at least one real
    // path through the join (the arm it came from), so any refusal it
    // justifies is a real error on that path. It cannot refuse a program
    // that is correct on every path — the intersection rule §2.2 first
    // proposed demanded "exact on all paths", which is stronger than a
    // refusal needs, and it would have left the single-arm chain build
    // ([d1pp-else]) and the first-assignment-in-a-branch ([cond-first])
    // unchecked.
    // v0.23.82-dev [fv-init] (A): the return-slot merge for a join — the
    // same optimistic rule the sig merge uses: both arms agree → keep it,
    // one arm unknown → keep the known one, both known and different →
    // unknown. A poisoned arm never reaches here (the caller handles
    // poison first), so no poison case is needed.
    static bool joinReturnSlot(const PointeeTrack& a,const PointeeTrack& b,FuncSig& out){
        if(a.returnKnown&&b.returnKnown){
            if(sigEqual(a.returnSig,b.returnSig)){out=a.returnSig;return true;}
            return false;
        }
        if(a.returnKnown){out=a.returnSig;return true;}
        if(b.returnKnown){out=b.returnSig;return true;}
        return false;
    }
    static PointeeTrack joinPointeeTrack(const PointeeTrack& a,const PointeeTrack& b){
        // v0.23.82-dev [fv-init] (A): a doubly-poisoned result keeps its
        // poison and clears its return slot with everything else; a
        // singly-poisoned result is the surviving arm, so its return slot
        // rides along untouched.
        if(a.poisoned&&b.poisoned){ PointeeTrack r=a; r.returnKnown=false; r.returnSig=FuncSig(); return r; }
        if(a.poisoned)return b;
        if(b.poisoned)return a;
        PointeeTrack r;
        const bool aChain=!a.pointsAt.empty(), bChain=!b.pointsAt.empty();
        if(aChain&&bChain){
            if(a.pointsAt==b.pointsAt&&a.pointsAtDepth==b.pointsAtDepth)r=a;
            else r=PointeeTrack{};
        } else if(aChain||bChain){
            const PointeeTrack& o=aChain?b:a;
            if(!o.known)r=aChain?a:b;
            else r=PointeeTrack{};
        } else if(a.known&&b.known){
            if(sigEqual(a.sig,b.sig))r=a;
            else r=PointeeTrack{};
        } else if(a.known)r=a;
        else if(b.known)r=b;
        else r=PointeeTrack{};
        // v0.23.82-dev [fv-init] (A): the return slot merges by the same
        // optimistic rule as sig, stamped onto whatever the sig/chain
        // merge produced. The stamp is separate from the branches above:
        // two arms can disagree on the slot (S unknown) while agreeing
        // on what it returns (R known), and the R is sound on its own.
        FuncSig rs;
        if(joinReturnSlot(a,b,rs)){r.returnSig=rs;r.returnKnown=true;}
        else{r.returnKnown=false;r.returnSig=FuncSig();}
        return r;
    }
    static PointeeSnapshot joinSnapshots(const PointeeSnapshot& a,const PointeeSnapshot& b){
        PointeeSnapshot r=a;
        // Entries match by Binding address. Both snapshots
        // normally cover the same bindings in the same order
        // (scope order, then name order inside a scope), so
        // the aligned slot is tried first; a binding added
        // between the two snapshots (a for-step let) falls
        // back to a scan. A binding only in `a` joins
        // against unknown, exactly as a name missing from
        // the old per-scope maps did; a binding only in `b`
        // is appended with its elem table joined against
        // unknown (the old elemScopes join added it; its
        // scalar track stands, as the old scopes join left
        // it unrestored).
        auto findInB=[&](size_t i,Binding* binding)
            ->const PointeeSnapshot::Entry*{
            if(i<b.entries.size()&&b.entries[i].binding==binding)
                return &b.entries[i];
            for(const auto& e:b.entries)
                if(e.binding==binding)return &e;
            return nullptr;
        };
        for(size_t i=0;i<r.entries.size();++i){
            auto& e=r.entries[i];
            const PointeeSnapshot::Entry* be=findInB(i,e.binding);
            e.track=be?joinPointeeTrack(e.track,be->track)
                      :joinPointeeTrack(e.track,PointeeTrack{});
            // v0.23.82-dev [d1idx] (A) A1b: the per-element
            // tables join per (array, index) by the same
            // optimistic rule as the tracks — a missing side
            // is unknown, so a known track survives a
            // one-armed write and two known-but-different
            // tracks cancel to unknown. Without this, a
            // write inside one arm would leak past the join
            // and refuse a program that is correct on the
            // other path.
            if(be){
                for(auto& ek:e.elem){
                    auto eit=be->elem.find(ek.first);
                    ek.second=eit!=be->elem.end()
                        ?joinPointeeTrack(ek.second,eit->second)
                        :joinPointeeTrack(ek.second,PointeeTrack{});
                }
                for(const auto& ek:be->elem)
                    if(e.elem.find(ek.first)==e.elem.end())
                        e.elem[ek.first]=
                            joinPointeeTrack(PointeeTrack{},ek.second);
            }else{
                for(auto& ek:e.elem)
                    ek.second=joinPointeeTrack(ek.second,PointeeTrack{});
            }
        }
        bool aligned=a.entries.size()==b.entries.size();
        if(aligned)
            for(size_t i=0;i<a.entries.size();++i)
                if(a.entries[i].binding!=b.entries[i].binding){
                    aligned=false;break;
                }
        for(const auto& be:b.entries){
            if(aligned)break;
            bool inA=false;
            for(const auto& e:a.entries)
                if(e.binding==be.binding){inA=true;break;}
            if(inA)continue;
            PointeeSnapshot::Entry e;
            e.binding=be.binding;
            e.track=be.track;
            for(const auto& ek:be.elem)
                e.elem[ek.first]=
                    joinPointeeTrack(PointeeTrack{},ek.second);
            r.entries.push_back(std::move(e));
        }
        for(const auto& kv:b.globals){
            auto it=r.globals.find(kv.first);
            if(it!=r.globals.end())it->second=joinPointeeTrack(it->second,kv.second);
            else r.globals[kv.first]=joinPointeeTrack(PointeeTrack{},kv.second);
        }
        for(auto& kv:r.globals)
            if(b.globals.find(kv.first)==b.globals.end())
                kv.second=joinPointeeTrack(kv.second,PointeeTrack{});
        for(const auto& kv:b.elemGlobals){
            auto it=r.elemGlobals.find(kv.first);
            if(it!=r.elemGlobals.end()){
                for(auto& ek:it->second){
                    auto eit=kv.second.find(ek.first);
                    ek.second=eit!=kv.second.end()?joinPointeeTrack(ek.second,eit->second)
                                                  :joinPointeeTrack(ek.second,PointeeTrack{});
                }
                for(const auto& ek:kv.second)
                    if(it->second.find(ek.first)==it->second.end())
                        it->second[ek.first]=joinPointeeTrack(PointeeTrack{},ek.second);
            } else {
                std::map<uint32_t,PointeeTrack> m;
                for(const auto& ek:kv.second)m[ek.first]=joinPointeeTrack(PointeeTrack{},ek.second);
                r.elemGlobals[kv.first]=m;
            }
        }
        for(auto& kv:r.elemGlobals)
            if(b.elemGlobals.find(kv.first)==b.elemGlobals.end())
                for(auto& ek:kv.second)ek.second=joinPointeeTrack(ek.second,PointeeTrack{});
        return r;
    }
    // v0.23.82-dev [d1pp]: a write through a chain (`*pp = v`, pp -> p)
    // rewrites p, so p's track is updated by R1 on v — the same rule a
    // direct assignment uses. The target is found by (pointsAt, depth);
    // a chain to a global updates the global map. A poisoned target stays
    // poisoned: whoever holds its address may still rewrite it.
    void updateChainTarget(const PointeeTrack& t,const Expr& rhs){
        if(t.pointsAt.empty())return;
        if(t.pointsAtDepth<0){
            if(!globalNames.count(t.pointsAt))return;
            auto git=globalPointee.find(t.pointsAt);
            PointeeTrack cur=git==globalPointee.end()?PointeeTrack{}:git->second;
            globalPointee[t.pointsAt]=evalPointeeRhs(cur,rhs);
            return;
        }
        size_t d=(size_t)t.pointsAtDepth;
        if(d>=scopes.size())return;
        auto it=scopes[d].find(t.pointsAt);
        if(it==scopes[d].end())return;
        if(it->second.ty!=Ty::Ptr||it->second.isFunc)return;
        it->second.pointee=evalPointeeRhs(it->second.pointee,rhs);
    }
    // v0.23.82-dev [d1idx] (A) A1b: the per-element track table of the
    // array `name` — its local Binding's table (a static local answers
    // under its local name and under its mangled global name, the same
    // two routes funcSigOf takes — annotateExpr rewrites an Index's
    // name to the mangled one before the DerefAssign lookups run), else
    // the global table. Null when the name is not an array at all (a
    // pointer variable indexed as `p[i]` writes through p into an array
    // p merely points at, which no name here identifies).
    const std::map<uint32_t,PointeeTrack>* elemPointeeTableOf(const std::string& name) const {
        if(const Binding* b=find(name)){
            if(!b->len)return nullptr;
            return &b->elemPointee;
        }
        for(auto it=scopes.rbegin();it!=scopes.rend();++it)
            for(const auto& kv:*it)
                if(!kv.second.staticGlobal.empty()&&kv.second.staticGlobal==name){
                    if(!kv.second.len)return nullptr;
                    return &kv.second.elemPointee;
                }
        auto git=globalElemPointee.find(name);
        if(git!=globalElemPointee.end())return &git->second;
        return nullptr;
    }
    // v0.23.82-dev [d1idx] (A) A1b: the per-element track of one Index
    // expression — the array name from the Index's own spelling (a
    // primary `arr[i]` carries it in `name`, a postfix `base[i]` in a
    // Var base) and the subscript folded by constantInteger, which
    // folds literals and arithmetic on them and nothing else — so a
    // variable subscript answers unknown here, as designed. A negative
    // or unrepresentable subscript answers unknown too (the bounds
    // check elsewhere refuses it first).
    const PointeeTrack* elemPointeeTrackOf(const Expr& e) const {
        std::string name;
        const Expr* sub=nullptr;
        if(!e.name.empty()){ name=e.name; sub=e.a.get(); }
        else if(e.a&&e.a->k==Expr::Var){ name=e.a->name; sub=e.b.get(); }
        else return nullptr;
        if(!sub)return nullptr;
        int64_t v=0;
        if(!constantInteger(*sub,v)||v<0||v>0xFFFFFFFFll)return nullptr;
        const std::map<uint32_t,PointeeTrack>* tbl=elemPointeeTableOf(name);
        if(!tbl)return nullptr;
        auto it=tbl->find((uint32_t)v);
        if(it!=tbl->end())return &it->second;
        return nullptr;
    }
    // v0.23.82-dev [d1lit]: the flow-tracked signature of the fn slot an
    // expression's base pointer points at. Only a Var base can carry
    // tracking — a field, an array element, a call result and a
    // multi-level deref all answer unknown here, as designed. [d1pp]: a
    // multi-level deref deliberately still answers unknown through this
    // helper — it is what funcSigOfExpr's Deref branch reads, and `**pp`
    // must stay unresolved there so a direct two-level call is still
    // refused. The chain-aware resolution lives in
    // ultimatePointeeSigOfName, used only by the DerefAssign two-level
    // check and the R1-Deref arm.
    bool pointeeSigOfExpr(const Expr& e,FuncSig& out) const {
        if(e.k==Expr::Var){
            if(const FuncSig* s=pointeeSigOfName(e.name)){out=*s;return true;}
        }
        // v0.23.82-dev [d1idx] (A) A1b: an array element carries the
        // per-element track its IndexAssign stores left behind — the
        // same one-level signature the Var arm reads, one chain hop
        // included, so `*arr[0]` reads what `arr[0]` points at. A
        // poisoned track answers nothing, as at the Var arm.
        if(e.k==Expr::Index){
            if(const PointeeTrack* t=elemPointeeTrackOf(e)){
                if(!t->poisoned){
                    if(t->known){out=t->sig;return true;}
                    if(!t->pointsAt.empty()){
                        if(const PointeeTrack* tt=chainTargetTrack(*t)){
                            if(tt->known&&!tt->poisoned){out=tt->sig;return true;}
                        }
                    }
                }
            }
        }
        return false;
    }
    // v0.23.82-dev [fv-init] (A): the return-signature twin of the above
    // — the signature of the fn the value `*e` returns, when the track
    // says so. Var base only, and only when the track is known and
    // unpoisoned: a poisoned or unknown track answers nothing, and the
    // caller (returnFuncSigOfExpr's Deref arm) treats that as \"unknown,
    // do not check\". The Deref arm deliberately does not follow a
    // chain — the chain holder's own return slot is the R of `*pp`,
    // and a chain target's R is the R of `**pp`, which stays
    // over-rejected per the (A) rulings.
    bool pointeeReturnSigOfExpr(const Expr& e,FuncSig& out) const {
        if(e.k==Expr::Var){
            if(const PointeeTrack* t=pointeeTrackOfName(e.name)){
                if(t->returnKnown&&!t->poisoned){out=t->returnSig;return true;}
            }
        }
        // v0.23.82-dev [d1idx] (A) A1b: the R twin of the Index arm
        // above — the signature of the fn the value `*arr[i]` returns,
        // when the element's track says so. The holder's own return
        // slot wins over the chain target's, the same order
        // ultimatePointeeReturnSigOfName takes for a Var base.
        if(e.k==Expr::Index){
            if(const PointeeTrack* t=elemPointeeTrackOf(e)){
                if(!t->poisoned){
                    if(t->returnKnown){out=t->returnSig;return true;}
                    if(!t->pointsAt.empty()){
                        if(const PointeeTrack* tt=chainTargetTrack(*t)){
                            if(tt->returnKnown&&!tt->poisoned){out=tt->returnSig;return true;}
                        }
                    }
                }
            }
        }
        return false;
    }
    // v0.23.82-dev [d1lit]: the pointee track a store `target = rhs`
    // leaves behind. [d1pp] (A): R1 is set semantics — a poisoned track
    // stays poisoned (an escaped address is never trusted again), but any
    // other track is replaced by what the right-hand side says: `&X` with
    // a known signature sets it, `&p` on a pointer variable builds a
    // chain to p, a tracked pointer variable copies its whole track
    // (chain included), a dereference reads the signature its operand
    // ultimately points at, anything else clears it. The (B) wrapper
    // ("any re-assignment of a known track poisons it") is not carried
    // into (A): with snapshot/restore and joins, a re-assignment is
    // simply a new set — and the write-through update needs exactly that.
    PointeeTrack evalPointeeRhs(const PointeeTrack& cur,const Expr& rhs){
        if(cur.poisoned)return cur;
        if(rhs.k==Expr::AddrOf&&rhs.a){
            const Expr* op=rhs.a.get();
            // `&p` where p is a pointer variable: build a chain (the new
            // variable points at p; p's current track is read on demand,
            // never copied — see chainTargetTrack).
            if(op->k==Expr::Var&&isPlainPtrVar(op->name)){
                PointeeTrack t; t.pointsAt=op->name; t.pointsAtDepth=scopeDepthOfName(op->name); return t;
            }
            FuncSig sig;
            if(funcSigOfExpr(*op,sig)){ PointeeTrack t; t.sig=sig; t.known=true;
                // v0.23.82-dev [fv-init] (A): the R1 AddrOf arm fills the
                // return slot too — `&g` where g returns a fn makes the
                // track say what the pointee returns, so a Deref read of
                // it can be R-checked. `&v` reads v's R through the new
                // helper itself; a fn variable's R is its declared return
                // slot, a call's is its callee's second-order slot.
                FuncSig rsig;
                if(returnFuncSigOfExpr(*op,rsig)){t.returnSig=rsig;t.returnKnown=true;}
                return t; }
            return PointeeTrack{};
        }
        if(rhs.k==Expr::Var){
            // A tracked pointer variable copies its whole track — a
            // one-level signature, or a chain (the copy points at the
            // same variable). A poisoned source copies nothing: the
            // escape it suffered applies to the copy too, but as unknown
            // rather than sticky-poisoned (the copy itself never escaped).
            if(const PointeeTrack* t=pointeeTrackOfName(rhs.name)){
                if(t->poisoned)return PointeeTrack{};
                if(t->known||!t->pointsAt.empty())return *t;
                // An unknown track falls through to the array-decay
                // check below: an array's Binding carries an unknown
                // pointee track by construction, so reaching here is
                // expected for an array name — and a pointer variable
                // with nothing known answers the same unknown below.
            }
            // v0.23.82-dev [d1idx] (A) A3: an array name decays to the
            // address of its first element, so `p = arr` points p at a
            // slot of the array's declared element signature — the same
            // answer funcSigOfExpr gives for the name (a local array's
            // Binding, a static local's mangled global name, a global
            // array's global map). A non-fn array answers nothing and
            // stays unknown, exactly as before. A poisoned array name
            // returned above, so an escaped address is never trusted.
            // A two-dimensional array takes the same rule as the AddrOf
            // arm (`&arr2d` answers its element signature there too);
            // the row rule elsewhere already refuses element stores
            // into it, so no new program is accepted by this.
            if(const Binding* b=find(rhs.name)){
                if(b->len>0){
                    FuncSig sig;
                    if(funcSigOfExpr(rhs,sig)){ PointeeTrack t; t.sig=sig; t.known=true;
                        FuncSig rsig;
                        if(returnFuncSigOfExpr(rhs,rsig)){t.returnSig=rsig;t.returnKnown=true;}
                        return t; }
                }
            } else if(arrayGlobals.count(rhs.name)){
                FuncSig sig;
                if(funcSigOfExpr(rhs,sig)){ PointeeTrack t; t.sig=sig; t.known=true;
                    FuncSig rsig;
                    if(returnFuncSigOfExpr(rhs,rsig)){t.returnSig=rsig;t.returnKnown=true;}
                    return t; }
            }
            return PointeeTrack{};
        }
        if(rhs.k==Expr::Deref&&rhs.a){
            // `let q = *p` / `let q = *pp`: q holds the value the
            // dereference reads, so q's track is the signature of the fn
            // slot the operand ultimately points at — the operand's
            // one-level track, or its chain target's. This is what lets
            // `(*q)(41)` pass the [c10] branch after `let q = *pp`.
            const Expr* op=rhs.a.get();
            while((op->k==Expr::Add||op->k==Expr::Sub)&&op->a)op=op->a.get();
            if(op->k==Expr::Var){
                FuncSig sig;
                if(ultimatePointeeSigOfName(op->name,sig)){ PointeeTrack t; t.sig=sig; t.known=true;
                    // v0.23.82-dev [fv-init] (A): the R1 Deref arm fills
                    // the return slot beside the signature — one hop, the
                    // same hop the S arm takes, so `let q = *p` carries
                    // both what q points at and what that returns.
                    FuncSig rsig;
                    if(ultimatePointeeReturnSigOfName(op->name,rsig)){t.returnSig=rsig;t.returnKnown=true;}
                    return t; }
                // `*x` where x is a chain holder to y: the value is y's
                // value, so the new variable copies y's track wholesale
                // (a chain to z included). A poisoned y copies nothing.
                if(const PointeeTrack* xt=pointeeTrackOfName(op->name)){
                    if(!xt->pointsAt.empty()){
                        if(const PointeeTrack* yt=chainTargetTrack(*xt)){
                            if(!yt->poisoned)return *yt;
                        }
                    }
                }
            }
            return PointeeTrack{};
        }
        return PointeeTrack{};
    }
    // v0.23.82-dev [d1lit] (R3): the address of the pointer variable n
    // escaped, so its track is cleared and can never be set again in this
    // function — whoever holds the address may rewrite the variable
    // ([fp-call]/[fp-alias] are correct programs that do exactly that).
    // Only a pointer variable is poisoned: a fn variable's own signature
    // lives in funcSig, not in the track, and a scalar's address cannot
    // smuggle a new pointer value into a slot.
    void poisonPointee(const std::string& n){
        if(Binding* b=mutableBinding(n)){
            // v0.23.82-dev [fv-init] (A): poison clears the return slot
            // with the signature — a poisoned track answers nothing, in
            // either order. (The global branch below builds a fresh
            // track, whose return slot is already unknown.)
            if(b->ty==Ty::Ptr&&!b->isFunc){ b->pointee.known=false; b->pointee.returnKnown=false; b->pointee.poisoned=true; }
            return;
        }
        if(globalNames.count(n)){
            auto gt=globalTypes.find(n);
            if(gt&&*gt==Ty::Ptr&&!globalFuncSig.count(n)){
                PointeeTrack t; t.poisoned=true; globalPointee[n]=t;
            }
        }
    }
    // v0.23.82-dev [d1lit] (R3): walk one expression tree for AddrOf
    // nodes and poison the pointer variable each one takes the address
    // of. Called once per statement, before that statement's own checks,
    // so the poison lands in textual order — a later statement never sees
    // a track this statement's escape already invalidated. [d1pp]: the
    // `exempt` node is the chain-building `&p` itself (see
    // poisonTakenAddressesIn) — it is skipped, never poisoned.
    void poisonTakenAddresses(const Expr& e,const Expr* exempt=nullptr){
        if(&e==exempt)return;
        if(e.k==Expr::AddrOf&&e.a&&e.a->k==Expr::Var)poisonPointee(e.a->name);
        if(e.a)poisonTakenAddresses(*e.a,exempt);
        if(e.b)poisonTakenAddresses(*e.b,exempt);
        for(const auto& arg:e.args)if(arg)poisonTakenAddresses(*arg,exempt);
    }
    // v0.23.82-dev [d1lit] (R3): the statement's own expressions only —
    // a nested body's statements get their own checkStmt call and their
    // own scan, so scanning a body here would poison before the body runs
    // in textual order. forInit/forStep are statements of their own and
    // are scanned when checked; a switch's case values are constants.
    // [d1pp]: chain-aware R3 — a top-level `&p` that IS the right-hand
    // side of a Let/Assign into a plain pointer slot builds a chain, it
    // does not escape, so it is exempt from the poison (the chain needs
    // p's track intact: the R3 scan runs before the Let set-point). Any
    // other `&p` — an argument, a return value, a field, an array
    // element, a DerefAssign store, a condition, an array broadcast
    // initializer — still poisons p, as before. `&fn-var` never poisoned
    // anything (poisonPointee only poisons pointer variables).
    void poisonTakenAddressesIn(const Stmt& s){
        const Expr* exempt=nullptr;
        if((s.k==Stmt::Let||s.k==Stmt::Assign)&&s.expr&&s.expr->k==Expr::AddrOf
           &&s.expr->a&&s.expr->a->k==Expr::Var){
            bool targetIsPlainPtr=false;
            if(s.k==Stmt::Let)
                targetIsPlainPtr=(s.ty==Ty::Ptr&&!s.isFunc&&!s.isArray);
            else if(const Binding* b=find(s.name))
                targetIsPlainPtr=(b->ty==Ty::Ptr&&!b->isFunc);
            else if(globalNames.count(s.name)){
                auto gt=globalTypes.find(s.name);
                targetIsPlainPtr=(gt&&*gt==Ty::Ptr&&!globalFuncSig.count(s.name));
            }
            if(targetIsPlainPtr)exempt=s.expr.get();
        }
        switch(s.k){
            case Stmt::Let: case Stmt::Assign: case Stmt::Return: case Stmt::Expr:
            case Stmt::If: case Stmt::While: case Stmt::DoWhile: case Stmt::For: case Stmt::Switch:
                if(s.expr)poisonTakenAddresses(*s.expr,exempt);
                break;
            case Stmt::FieldAssign: case Stmt::IndexAssign: case Stmt::DerefAssign:
                if(s.idx)poisonTakenAddresses(*s.idx,exempt);
                if(s.expr)poisonTakenAddresses(*s.expr,exempt);
                break;
            default: break;
        }
    }
    // The only bool literals are 0 and 1; there are no true/false keywords.
    static bool isBoolConstant(const Expr& e){
        int64_t v=0;return constantInteger(e,v)&&(v==0||v==1);
    }
    // A struct value has no arithmetic, no ordering and no truthiness: it is
    // read and written field by field, and moved around as a whole.
    static void rejectStruct(Ty t,const char* what){
        if(tyIsStruct(t))throw Error(std::string("cannot use a struct value (")+tyName(t)+") in "+what);
    }
    // v0.23.17-dev: `%`, the shifts and the bitwise operators are not defined
    // on a pointer. Bit-masking an address is the classic way to smuggle
    // pointer arithmetic into a language that forbids it, and Aster forbids it
    // deliberately — so the refusal says which operator, as the struct one does.
    static void rejectPtr(Ty t,const char* what){
        if(t==Ty::Ptr)throw Error(std::string("cannot use a pointer in ")+what);
    }
    // v0.23.25-dev: arithmetic and bitwise operators take integer operands.
    // While bool had no literal of its own this was unreachable by spelling —
    // only a comparison result could produce a bool value, and `(a < b) + 1`
    // slipped through as an accident nobody had a reason to write. true/false
    // make the question real, and the answer is no: bool is not an integer,
    // and `1 + true` computing 2 would be exactly the silent trap the
    // bool/i32 separation exists to prevent.
    static void rejectBool(Ty t,const char* what){
        if(t==Ty::Bool)throw Error(std::string("cannot use a bool value in ")+what);
    }
    // A ptr<S> slot accepts a ptr<S> to the same struct, or an untyped ptr:
    // the ABI is one 64-bit address either way, and a C function handing Aster
    // a void* is the common case. A pointer to a *different* struct is
    // rejected — it carries a layout, and it is the wrong one.
    // v0.23.26-dev: `from` may also be the null pointer constant (the literal
    // `0`), which is assignable to any ptr. The expression is needed to tell
    // that literal apart from any other integer — and from `false`, whose value
    // is 0 too.
    static bool ptrToAssignable(Ty to,Ty from,const Expr& e){
        if(from!=Ty::Ptr)return isNullConstant(e);
        if(to.isString!=from.isString)return false;
#if ASTER_CN_FRONTEND_AVAILABLE
        if(cnClassPointerCanUpcast(to,from))return true;
#endif
        // v0.23.34-dev: a strided pointer must not land in a slot that cannot
        // carry its stride. The mis-scaling the 4-byte gate used to refuse at
        // the `&` itself is now refused where it would happen: at the store.
        // A ptr<S> slot strides at sizeof(S), so a pointer to S elements lands
        // in one unchanged whatever S's size; an untyped ptr strides at four
        // bytes, so only a four-byte element survives it. A strided slot has
        // to name the same element, or `p[i]` would disagree with the array
        // the pointer came from.
        if(tyIsPtrToElem(from)){
            if(tyIsPtrToElem(to))
                return ptrElemType(to).k==ptrElemType(from).k&&ptrElemType(to).sid==ptrElemType(from).sid;
            if(tyIsPtrToStruct(to))return ptrElemWidth(from)==tySize(Ty::ofStruct(to.sid));
            return ptrElemWidth(from)==4u;
        }
        if(!tyIsPtrToStruct(to)||!tyIsPtrToStruct(from))return true;
        return to.sid==from.sid;
    }
    // S { v1, v2 } : one value per field, in declaration order, each checked
    // against that field's declared type.
    Ty checkStructLit(const Expr& e){
        auto it=g_structIndex.find(e.name);
        if(it==g_structIndex.end())throw Error(loc(e.line,e.col,"unknown struct: "+e.name));
        const StructDef& sd=structOf(it->second);
        const bool isU=sd.isUnion;
        const size_t want=isU?1u:sd.fields.size();
        if(e.args.size()!=want){
            if(isU)
                throw Error(loc(e.line,e.col,"union literal for '"+sd.name+"' has "+std::to_string(e.args.size())+" values but a union takes exactly 1"));
            throw Error(loc(e.line,e.col,"struct literal for '"+sd.name+"' has "+std::to_string(e.args.size())+" values but the struct has "+std::to_string(sd.fields.size())+" fields"));
        }
        for(size_t i=0;i<want;++i){
            const StructField& f=sd.fields[i];
            const Ty actual=typeOf(*e.args[i]);
            const What what{"type mismatch in ",structKindName(sd)," literal for '",sd.name,"' field '",f.name,"': expected "};
            if(tyIsStruct(f.ty)){
                if(!tyIsStruct(actual)||actual.sid!=f.ty.sid)
                    throw Error(loc(e.args[i]->line,e.args[i]->col,what.str()+tyNameFull(f.ty)+", got "+tyNameFull(actual)));
            } else if(f.ty==Ty::Bool){
                if(actual!=Ty::Bool&&!isBoolConstant(*e.args[i]))
                    throw Error(loc(e.args[i]->line,e.args[i]->col,what.str()+"bool, got "+tyNameFull(actual)));
            } else if(f.ty==Ty::Ptr){
                if(!ptrToAssignable(f.ty,actual,*e.args[i]))throw Error(loc(e.args[i]->line,e.args[i]->col,what.str()+tyNameFull(f.ty)+", got "+tyNameFull(actual)));
                // v0.23.38-dev: a fn-pointer field is checked by signature,
                // not merely by "both sides are eight bytes of address" —
                // `Handlers { double_fn, 0 }` where the field wants
                // `fn(i32) -> i32` is the mistake the field's type exists to
                // catch, and it is caught where the literal is written.
                if(f.isFunc)checkPtrSig(&f.funcSig,*e.args[i],
                    What{"type mismatch in struct literal for '",sd.name,"' field '",f.name,"'"});
                // v0.23.82-dev [fv-init] (A): and one order deeper — when
                // the field's fn type itself returns a fn, the value's R
                // has to match the field's return signature too.
                if(f.returnIsFunc)checkReturnPtrSig(&f.returnFuncSig,*e.args[i],
                    What{"type mismatch in struct literal for '",sd.name,"' field '",f.name,"'"});
            } else {
                if(tyIsStruct(actual)||actual==Ty::Bool||!tyAssignable(f.ty,actual,*e.args[i]))
                    throw Error(loc(e.args[i]->line,e.args[i]->col,what.str()+tyNameFull(f.ty)+", got "+tyNameFull(actual)));
            }
        }
        return Ty::ofStruct(it->second);
    }
    // One argument against one declared parameter type. `wantSig` (v0.23.38-dev)
    // is the parameter's function type, when it declares one.
    void checkArgument(const std::string& callee,size_t pos,Ty want,const Expr& e,Ty actual,const FuncSig* wantSig=nullptr){
        // The context strings are built only on the throw
        // path (see What): this runs per call argument, and
        // the eager form allocated two strings per argument.
        auto at=[&]{
            return "argument type mismatch calling "+callee+
                   " at argument "+std::to_string(pos)+
                   ": expected ";
        };
        if(want==Ty::Bool){
            if(actual!=Ty::Bool&&!isBoolConstant(e))throw Error(loc(e.line,e.col,at()+"bool"));
            return;
        }
        if(want==Ty::Ptr){
            if(!ptrToAssignable(want,actual,e))throw Error(loc(e.line,e.col,at()+tyNameFull(want)));
            // v0.23.38-dev: an argument handed to a fn-pointer
            // parameter is checked by signature, so
            // `apply(double_fn)` — where apply asked for
            // `fn(i32) -> i32` — is refused at the call and
            // not at the later indirect call through the
            // wrong pointer. The context is `at` without its
            // trailing "expected", because checkPtrSig
            // supplies its own; a null wantSig is a no-op
            // there, so it is only built when one is asked.
            if(wantSig)
                checkPtrSig(wantSig,e,
                    "argument type mismatch calling "+callee+
                    " at argument "+std::to_string(pos));
            return;
        }
        if(tyIsStruct(want)||tyIsStruct(actual)){
                if(!tyIsStruct(want)||!tyIsStruct(actual)||actual.sid!=want.sid)
                    throw Error(loc(e.line,e.col,at()+tyNameFull(want)+", got "+tyNameFull(actual)));
            return;
        }
        if(actual==Ty::Ptr||actual==Ty::Bool)throw Error(loc(e.line,e.col,at()+"i32"));
    }
// v0.23.63-dev: is Sema's type for `e` a real width, or the i32 placeholder
// the arithmetic family gets? Sema answers Ty::I32 for every arithmetic node
// while Codegen promotes to the operand width (the TypedIR exemption in gen
// says so), so `a + b` on two u8 operands is typed i32 by Sema and is a u8 sum
// in the emitted code. A narrowing check that trusted the placeholder would
// refuse `fn add_u8(a: u8, b: u8) -> u8 { return a + b; }`, which has compiled
// since narrow types were introduced. So the strict rule applies to a value
// that carries a width of its own — a variable, a field, a call, a literal —
// and an arithmetic result keeps its historical treatment until the two
// resolvers are unified, which is P1-1's root fix and a decision of its own.
static bool semaTypeIsPlaceholder(const Expr& e){
    switch(e.k){
        case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div:
        case Expr::Neg: case Expr::Mod:
        case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:
        case Expr::Shl: case Expr::Shr: case Expr::BitNot:
            return true;
        default: return false;
    }
}
// May a value of type `actual` (the expression `e`) be stored in a slot of
// type `want`? Structs match by identity; everything else keeps the rules
// the scalar lattice already had.
//
// `refuseNarrow` is the v0.23.63-dev rule itself, and it is `false` at exactly
// two call sites — a store through a subscript and a store through a field.
// Those are the two positions the round deliberately leaves alone, and the
// reason is not a principle but a fact the tree carries: `bootstrap/aster.ast`
// — the program the M4 closed loop recompiles with its own output — stores an
// `i64` instruction word into an `i32[262144]` stream (`textw[textlen] = w;`),
// and the bootstrap subset has **no cast expression** to spell that truncation
// with (its parser rejects every type keyword in operand position). Tightening
// those two sites would break self-hosting with no way to fix the source, so
// the narrowing rule covers the four positions where a value is *bound* to a
// declared type — a `let`, an assignment, a global assignment and a `return` —
// and a store through a subscript or a field keeps the width the container has.
// The honest fix is to give the bootstrap subset a cast; until then this flag
// is the seam where that decision lives, and it is named rather than silent.
    void checkValue(Ty want,const Expr& e,Ty actual,What what,bool refuseNarrow=true){
        if(tyIsStruct(want)||tyIsStruct(actual)){
            if(!tyIsStruct(want)||!tyIsStruct(actual)||actual.sid!=want.sid)
                throw Error(loc(e.line,e.col,what.str()+": expected "+tyNameFull(want)+", got "+tyNameFull(actual)));
            return;
        }
        if(want==Ty::Bool){
            if(actual!=Ty::Bool&&!isBoolConstant(e))throw Error(loc(e.line,e.col,what.str()+" (expected bool)"));
            return;
        }
        if(want==Ty::Ptr){
            if(!ptrToAssignable(want,actual,e))throw Error(loc(e.line,e.col,what.str()+": expected "+tyNameFull(want)+", got "+tyNameFull(actual)));
            return;
        }
        // v0.23.63-dev: the scalar case now routes through tyAssignable, the
        // rule checkArgument has always applied to an argument. It used to fall
        // through after refusing a ptr and a bool, so `return x;` with an i64
        // `x` in a `-> u8` function compiled and handed back `300 & 0xFF`: an
        // implicit truncation, which is the one thing tyAssignable exists to
        // refuse. The two checks above stay ahead of it because a struct and a
        // ptr have their own rules; this line is the integer lattice, and it
        // still refuses a ptr or a bool reaching an integer slot. An arithmetic
        // A ptr or a bool reaching an integer slot is refused at every store,
        // the two the narrowing rule leaves alone included — that refusal is
        // not about width, so `refuseNarrow` does not reach it.
        if(actual==Ty::Ptr||actual==Ty::Bool)
            throw Error(loc(e.line,e.col,what.str()+": expected "+tyNameFull(want)+", got "+tyNameFull(actual)));
        // result is exempt — see semaTypeIsPlaceholder.
        if(!refuseNarrow||semaTypeIsPlaceholder(e))return;
        if(!tyAssignable(want,actual,e))
            throw Error(loc(e.line,e.col,what.str()+": expected "+tyNameFull(want)+", got "+tyNameFull(actual)+
                            " (write an explicit cast to truncate)"));
    }
    // The element type of an indexable name: a local T[N], or a fixed-size
    // global whose declared type is the element type. v0.23.28-dev: this is
    // what `a[i]` types as. A ptr local without a length indexes as one i32
    // stride, which is the behaviour that predates arrays of a declared type.
    Ty arrayElemTypeOf(const std::string& n) const {
        if(const Binding* b=find(n))return b->elem;
        auto it=globalTypes.find(n);
        return it?*it:Ty::I32;
    }
    uint32_t arrayLengthOf(const std::string& n) const {
        if(const Binding* b=find(n))return b->len;
        auto it=arrayLengths.find(n);
        return it?*it:0;
    }
    // v0.23.30-dev: is `e` the name of a fixed-length array — a local `T[N]`, a
    // global `T[N]`, or a struct's array field? If it is, hand back the element
    // type and the length. A bare `typeOf` cannot answer the question: a local
    // array's `Binding.ty` is already the decayed address (`Ty::Ptr`) and so is
    // a global array's, which is what makes `a` usable as a pointer value — so
    // "is this an array?" is a question about the *length*, not the type.
    bool arrayOperandOf(const Expr& e,Ty& elem,uint32_t& len){
        if(e.k==Expr::Var){
            if(const Binding* b=find(e.name)){
                if(!b->len)return false;                    // a scalar local, or a ptr
                elem=b->elem; len=b->len; return true;
            }
            if(arrayGlobals.count(e.name)){                 // a file-scope T[N]
                elem=arrayElemTypeOf(e.name); len=arrayLengthOf(e.name); return true;
            }
            return false;
        }
        if(e.k==Expr::Field){                               // a struct's array field
            const StructField* f=arrayFieldOf(typeOf(*e.a),e);
            if(!f||!f->len)return false;
            elem=f->ty; len=f->len; return true;
        }
        return false;
    }
    // v0.23.35-dev: the total element count of an array *expression* operand of
    // sizeof / len, plus its element type. Unlike arrayOperandOf (which reports
    // only the outermost dimension's length for bounds-checking), this returns
    // the product of every dimension, because `len(a)` of a 2-D parameter is
    // the grand total, not the row count.
    bool arrayElemCountOf(const Expr& operand,Ty& elem,uint64_t& count) {
        if(operand.k==Expr::Var){
            if(const Binding* b=find(operand.name)){
                if(b->dims.empty())return false;             // a scalar local, or a ptr
                elem=b->elem; count=dimsProduct(b->dims); return true;
            }
            if(arrayGlobals.count(operand.name)){            // a file-scope T[N]
                elem=arrayElemTypeOf(operand.name);
                auto it=arrayDims.find(operand.name);
                if(it&&!(*it)->empty())count=dimsProduct(**it);
                else count=arrayLengthOf(operand.name);
                return true;
            }
            return false;
        }
        if(operand.k==Expr::Field){                          // a struct's array field
            const StructField* f=arrayFieldOf(typeOf(*operand.a),operand);
            if(!f||!f->len)return false;
            elem=f->ty; count=f->len; return true;           // f->len is already the grand total
        }
        return false;
    }
    // v0.23.35-dev: compute the i32 constant for an *expression-form* sizeof /
    // len. The type-form was folded at parse time; this is only reached for the
    // expression-form, which needs the binding's dimensions. `e.n` is set by the
    // caller (Sema::typeOf) once this returns.
    uint64_t foldSizeOfExpr(const Expr& e) {
        const bool isLen=(e.k==Expr::Len);
        Ty elem=Ty::I32; uint64_t count=0;
        if(arrayElemCountOf(*e.a,elem,count))
            return isLen?count:(uint64_t)tySize(elem)*count;  // array: bytes or element count
        // Not an array: a scalar, a struct, or a pointer. len() refuses these
        // honestly (you cannot count the elements of something with none);
        // sizeof() reports the storage size — 8 for any pointer, as in C.
        if(isLen)throw Error(loc(e.line,e.col,"len() requires an array, not a scalar or pointer"));
        return (uint64_t)tySize(typeOf(*e.a));
    }
    void checkArrayBounds(uint32_t length,const Expr& index){
        if(!length)return;
        int64_t value=0;if(!foldedIndex(index,value))return;
        if(value<0||static_cast<uint64_t>(value)>=length)
            throw Error(loc(index.line,index.col,"array index out of bounds: index "+std::to_string(value)+", length "+std::to_string(length)));
    }
    // v0.23.31-dev: what a subscript chain says about the array it starts
    // from. `a[i][j]` parses as an Index whose left side is itself an Index
    // (the array's name rides on the innermost node), so "which dimension
    // does this subscript address?" is a question about how many subscripts
    // sit *below* the node being typed: the base's own subscript is level 0,
    // and `dims[level]` is the length it is checked against. `what` is the
    // name the diagnostics spell — `'a'` or `field 'xs'`.
    struct IndexChain {
        const std::vector<uint32_t>* dims=nullptr;
        Ty elem=Ty::I32;
        uint32_t level=0;
        std::string what;
    };
    // Resolve a subscript chain, or answer false when it does not start at a
    // fixed-length array — a ptr local, a scalar, an unknown name — which is
    // every shape the callers already refuse with their own message.
    bool indexChainOf(const Expr& e,IndexChain& out){
        const Expr* n=&e;
        uint32_t level=0;
        while(n->k==Expr::Index&&n->name.empty()&&n->a->k==Expr::Index){n=n->a.get();++level;}
        if(n->k!=Expr::Index)return false;
        if(!n->name.empty()){                              // a[i][j]: the name is on the base node
            if(const Binding* b=find(n->name)){
                if(!b->len||b->dims.empty())return false;  // a scalar local or a ptr
                out.dims=&b->dims;out.elem=b->elem;out.level=level;out.what="'"+n->name+"'";return true;
            }
            if(!arrayGlobals.count(n->name))return false;
            const std::vector<uint32_t>* const* it=arrayDims.find(n->name);
            if(!it)return false;
            out.dims=*it;out.elem=arrayElemTypeOf(n->name);out.level=level;out.what="'"+n->name+"'";return true;
        }
        if(n->a->k!=Expr::Field)return false;              // s.xs[i][j]: the base's left side is a field
        const StructField* f=arrayFieldOf(typeOf(*n->a->a),*n->a);
        if(!f||f->dims.empty())return false;
        out.dims=&f->dims;out.elem=f->ty;out.level=level;out.what="field '"+n->a->name+"'";return true;
    }
    // True when a subscript chain stops short of the elements — `a[i]` on a
    // two-dimensional array, which addresses a whole row. Such an expression
    // is a ptr, and a store to it is as meaningless as a store to the array
    // itself, so the two assignment forms ask before they check the value.
    // `what` (when given) comes back as the chain's own name — `'a'` or
    // `field 'xs'` — for the diagnostic.
    bool indexChainIsRow(const Expr& e,std::string* what=nullptr){
        IndexChain ch;
        if(!indexChainOf(e,ch)||ch.level+1>=ch.dims->size())return false;
        if(what)*what=ch.what;
        return true;
    }
    // v0.23.31-dev: the dimensions of a named array, or nullptr when the name
    // is not one — a scalar, a ptr, an unknown. A single subscript arrives from
    // the parser as itself rather than as a chain node, so the row question for
    // `a[i] = v` on a two-dimensional `a` is asked of the dimensions directly:
    // one subscript on two or more dimensions names a row, not an element.
    const std::vector<uint32_t>* arrayDimsOfName(const std::string& name){
        if(const Binding* b=find(name)){
            if(b->dims.empty())return nullptr;
            return &b->dims;
        }
        const std::vector<uint32_t>* const* it=arrayDims.find(name);
        return it?*it:nullptr;
    }
    void checkArrayBounds(const std::string& name,const Expr& index){
        const uint32_t length=arrayLengthOf(name);
        if(!length)return;
        int64_t value=0;if(!foldedIndex(index,value))return;
        if(value<0||static_cast<uint64_t>(value)>=length)
            throw Error(loc(index.line,index.col,"array index out of bounds for '"+name+"': index "+std::to_string(value)+", length "+std::to_string(length)));
    }
    // Typed IR (P3.1 follow-up): resolve this node's type and every
    // descendant's, writing the answer into each node's `type` field so
    // Codegen reads it instead of recomputing typeOf. It runs from checkStmt
    // while the scope in which the node's names resolve is live (a let's
    // binding is registered before its initializer is annotated), and it
    // recurses over a/b/args itself because typeOf does not visit every
    // child -- an Index's Field base and a StructLit's field values among
    // them.
    Ty annotateExpr(Expr& e){
        // v0.23.77-dev: a reference to a `static` local becomes a reference to
        // the mangled global that holds it. Done before typeOf, so the rest of
        // Sema and all of Codegen see one name.
        if(e.k==Expr::Var){
            if(const Binding* b=find(e.name))
                if(!b->staticGlobal.empty())e.name=b->staticGlobal;
        }
        // An indexed read carries its array's name as a field, not as a Var
        // child: `a[i]` on a static array has to be renamed at the same point.
        if(e.k==Expr::Index&&!e.name.empty()){
            if(const Binding* b=find(e.name))
                if(!b->staticGlobal.empty())e.name=b->staticGlobal;
        }
        const Ty t=typeOf(e);
        e.type=t;
        if(e.a)annotateExpr(*e.a);
        if(e.b)annotateExpr(*e.b);
        for(auto& x:e.args)if(x)annotateExpr(*x);
        return t;
    }
    Ty typeOf(const Expr& e){
        RecursionGuard depthGuard(typeDepth,g_maxLoweringDepth,"expression");
        switch(e.k){
            case Expr::Num:
                if(e.boolLit) return Ty::Bool;
                if(e.isFloat) return Ty::F64;   // v0.23.77-dev: a fractional literal
                // v0.23.50-dev: a suffixed literal answers the type its suffix
                // names; an unsuffixed one stays context-driven (i32) as before.
                switch(e.suffix){
                    case Expr::LSU:  return Ty::U32;
                    case Expr::LSL:  return Ty::I64;
                    case Expr::LSUL: return Ty::U64;
                    default:      return Ty::I32;
                }
            case Expr::String: return e.isStringValue ? Ty::string() : Ty::Ptr; // native literals remain plain ptr values
            case Expr::Embed: return Ty::Ptr;    // @embed: the address of the embedded bytes
            case Expr::SizeOf: case Expr::Len:
                // v0.23.35-dev: the type-form folded at parse time; the
                // expression-form folds now (sema has the binding's dims).
                if(e.a) const_cast<Expr&>(e).n = foldSizeOfExpr(e);
                return Ty::I32;
            // v0.23.60-dev: widen T(x) past the integer family to the
            // conversions C allows that do not touch a struct (a composite never
            // converts to or from a scalar or an address):
            //   - bool <-> integer : a bool is a 0/1 i32; the bits reinterpret
            //     directly (integer -> bool is normalized to 0/1 at run time by
            //     gen(Cast)).
            //   - integer <-> ptr  : an address's bits are an integer and vice
            //     versa, the very reinterpretation `(ptr)0` makes the null
            //     pointer out of.
            //   - ptr<S> <-> ptr<U> : a typed pointer reinterprets as another
            //     typed pointer; the 64-bit value is unchanged, only its
            //     stride/target tag does, so gen(Cast) emits nothing.
            // Rejected: a struct on either side (composites do not convert), and
            // the two crossings bool <-> ptr — an address is neither a truthiness
            // nor a number, the same line v0.23.48-dev drew for the integers.
            case Expr::Cast: {
                const Ty from=typeOf(*e.a);
                if(tyIsStruct(from))
                    throw Error(loc(e.line,e.col,"cannot cast struct '"+structOf(structBaseId(from,e.a->name)).name+"' to "+tyNameFull(e.ty)));
                if(tyIsStruct(e.ty))
                    throw Error(loc(e.line,e.col,"cannot cast "+tyNameFull(from)+" to struct '"+structOf(e.ty.sid).name+"'"));
                const bool fromInt=tyIsInteger(from), fromBool=from==Ty::Bool;
                const bool toInt=tyIsInteger(e.ty), toPtr=e.ty.k==Ty::Ptr, toBool=e.ty==Ty::Bool;
                // v0.23.77-dev: f64 converts to and from every integer (the C
                // conversions truncate toward zero and round to nearest), and
                // to itself; it is not an address and not a truthiness.
                if(tyIsFloat(e.ty))return (fromInt||tyIsFloat(from))?e.ty:
                    throw Error(loc(e.line,e.col,"cannot cast "+tyNameFull(from)+" to "+tyNameFull(e.ty)));
                if(tyIsFloat(from))return toInt?e.ty:
                    throw Error(loc(e.line,e.col,"a floating-point value casts only to an integer or to another float"));
                // Every integer source converts to integer, bool or ptr. A ptr
                // source converts to integer or ptr (not bool). A bool source
                // converts to integer or itself (never to ptr). bool->bool is
                // the identity a program never writes, but lowered code does:
                // a .t conversion to 逻辑型 over an already-bool value emits it
                // when the basic library's 逻辑型 proxy class is in scope
                // (host-native f-round: typed plugin + stdlib-t-linux rope).
                // gen(Cast) normalizes to 0/1, so the identity is exact.
                if(toInt)         return e.ty;             // int->int, bool->int, ptr->int
                if(toPtr&&!fromBool) return e.ty;          // int->ptr, ptr->ptr (bool->ptr rejected)
                if(toBool&&(fromInt||fromBool))  return e.ty;  // int->bool, bool->bool
                throw Error(loc(e.line,e.col,"cannot cast "+tyNameFull(from)+" to "+tyName(e.ty)+": a cast must be between integers, between a bool and an integer, between an integer and a ptr, or between two pointers"));
            }
            case Expr::Var: {
                if(const Binding* b=find(e.name))return b->ty;
                if(arrayGlobals.count(e.name))return Ty::Ptr;      // array name decays to its address
                if(const Ty* gt=globalTypes.find(e.name))return *gt;  // declared type: bool, struct, any width
                if(globalNames.count(e.name))return Ty::I32;
                // A non-extern function name in a value position is its address.
                if(arities.count(e.name)&&!externFunctions.count(e.name))return Ty::Ptr;
                // An extern function has no address Aster can hand out: its
                // location is another object's business (a C object the static
                // linker has not seen, or a PLT slot a shared object resolves
                // at load time). A pointer *to* one arrives as a value — a
                // parameter, a load_ptr out of memory — never as a name.
                if(arities.count(e.name))
                    throw Error(loc(e.line,e.col,"cannot take the address of extern function '"+e.name+"': its location is another object's business"));
                {
                    std::string msg="unknown variable: "+e.name;
                    std::vector<std::string> cands;
                    for(const auto& sc:scopes)for(const auto& kv:sc)cands.push_back(kv.first);
                    const size_t arityBase=cands.size();
                    for(const auto& sl:arities.slots)if(sl.used)cands.emplace_back(sl.key);
                    std::sort(cands.begin()+arityBase,cands.end());
                    const std::string near=nearestFrom(e.name,cands);
                    if(!near.empty())msg+=" (did you mean '"+near+"'?)";
                    throw Error(loc(e.line,e.col,msg));
                }
            }
            case Expr::Call: return checkCall(e);
            // v0.23.38-dev: `h.onClick(x)` — the call through a fn-pointer
            // field. A separate case rather than a flag on Call, precisely so
            // a field named like a function cannot be rerouted to it.
            case Expr::FieldCall: return checkFieldCall(e);
            case Expr::Field: {
                const Ty base=typeOf(*e.a);
                const int sid=structBaseId(base,e.name);
                const StructField* f=structOf(sid).find(e.name);
                if(!f)throw Error(loc(e.line,e.col,noFieldMsg(structOf(sid),e.name)));
                return f->ty;
            }
            case Expr::AddrOf: {
                if(!isLValue(*e.a))
                    throw Error(loc(e.line,e.col,"'&' requires a variable, a field, or a dereferenced ptr<S>"));
                // v0.23.67-dev: the address of a const is not handed out. An
                // Aster `ptr` is an address with no read-only bit of its own,
                // so `&c` would be the one way to write a value the language
                // just promised could not be written — `*p = v` is a store like
                // any other, and nothing downstream could tell it came from a
                // const. Refusing the address is what keeps the promise whole.
                if(e.a->k==Expr::Var&&isConstName(e.a->name))
                    throw Error(loc(e.line,e.col,"cannot take the address of a const: "+e.a->name));
                // v0.23.34-dev: an array has an address too — the address of its
                // first element, typed to stride at the element's real width.
                // The pointer now carries the element type, so `&arr` works for
                // any element width (i64/u8/u16/ptr/S) and `p[i]` on the result
                // scales correctly instead of silently mis-striding.
                Ty aelem; uint32_t alen=0;
                if(arrayOperandOf(*e.a,aelem,alen)){
                    return tyPtrToElem(aelem);
                }
                const Ty inner=typeOf(*e.a);
                // v0.23.58-dev: the address of any lvalue — scalar, bool,
                // pointer or struct — is a pointer to that value. A struct
                // keeps its dedicated ptr<S> shape (sid-based) so pointer
                // arithmetic through it strides by sizeof(S); every other
                // lvalue is addressed through tyPtrToElem, which carries the
                // element type so the result strides at its real width.
                if(tyIsStruct(inner))return Ty::ptrTo(inner.sid);
                return tyPtrToElem(inner);
            }
            case Expr::StructLit: return checkStructLit(e);
            case Expr::Index: {
                // v0.23.31-dev: `a[i][j]` is `a[i]` subscripted again, and
                // `a[i]` is a row address — not an element. Every subscript
                // in a chain therefore answers the same question one
                // dimension in: walk to the array the chain starts from,
                // find which dimension this subscript addresses, and answer
                // a row address (a ptr) unless this is the innermost
                // subscript. A one-dimensional array has only an innermost
                // subscript, so it keeps answering its element type exactly
                // as it did before, byte for byte.
                IndexChain ch;
                if(indexChainOf(e,ch)){
                    if(ch.level>=ch.dims->size())
                        throw Error(loc(e.line,e.col,"too many subscripts for "+ch.what+": it has "
                                        +std::to_string(ch.dims->size())+" dimension"+(ch.dims->size()==1?"":"s")));
                    // Every subscript in the chain answers for its own
                    // dimension — this node's here, the inner ones by walking
                    // down to them. The named base node carries its subscript
                    // in `a` (its `b` is empty); every node above it carries it
                    // in `b`. Checking only the outermost node would leave
                    // `a[true][0]`'s inner `true` unexamined, and a bool
                    // literal is not an element number.
                    const Expr* n=&e;
                    for(uint32_t l=ch.level+1;l-->0;){
                        const Expr& index=(l==0&&!n->name.empty())?*n->a:*n->b;
                        const Ty idxTy=typeOf(index);
                        if(idxTy==Ty::Ptr)throw Error(loc(e.line,e.col,"pointer indexing is not supported yet"));
                        // v0.23.25-dev: an index is an integer. A bool literal
                        // would otherwise compile as the element number 0 or 1.
                        rejectBool(idxTy,"an array index");
                        // A one-dimensional array answers exactly as it always
                        // has: the named overload reads the length back from the
                        // name and names the array in the diagnostic, which is
                        // the message the one-dimensional suites pin. An inner
                        // level has no name to read — its length is a dimension
                        // of the same array — and neither has a field chain, so
                        // both answer with the length alone.
                        if(l==0&&!n->name.empty())checkArrayBounds(n->name,index);
                        else checkArrayBounds((*ch.dims)[l],index);
                        if(l>0)n=n->a.get();
                    }
                    return ch.level+1<ch.dims->size()?Ty::Ptr:ch.elem;
                }
                // v0.23.29-dev: a struct array field element (`s.xs[i]`) types as
                // the field's element type, and its index is the expression in
                // `b`. A `[` after a non-array field is rejected here.
                if(e.a->k==Expr::Field){
                    const StructField* af=arrayFieldOf(typeOf(*e.a->a),*e.a);
                    if(!af)throw Error(loc(e.line,e.col,"cannot index non-array field: "+e.a->name));
                    checkArrayBounds(af->len,*e.b);
                    rejectBool(typeOf(*e.b),"an array index");
                    return af->ty;
                }
                // v0.23.34-dev: an index through a pointer expression —
                // `(&arr)[i]` — whose base rides in `a` and whose subscript in
                // `b`. (A named base keeps `name` and puts the subscript in
                // `a`; that shape is answered by the array rules below.)
                //
                // Reached only for an `&` base: postfix() lets `[` follow a
                // Field, an Index or an AddrOf and nothing else, and a Field
                // base is answered above. The guard is here because the two
                // shapes are easy to confuse, and it costs one comparison to
                // say which this is rather than to let a future shape fall
                // through into the named-array rules by accident.
                if(e.name.empty()){
                    const Ty baseType=typeOf(*e.a);
                    if(tyIsPtrToElem(baseType)){
                        const Ty elem=ptrElemType(baseType);
                        rejectBool(typeOf(*e.b),"an array index");
                        return elem;
                    }
                }
                const Ty idxTy=typeOf(*e.a);
                if(idxTy==Ty::Ptr)throw Error(loc(e.line,e.col,"pointer indexing is not supported yet"));
                // v0.23.25-dev: an index is an integer. A bool literal would
                // otherwise compile as the element number 0 or 1.
                rejectBool(idxTy,"an array index");
                // v0.23.31-dev: an empty name here is a chain whose base was a
                // ptr — the only base whose single subscript types as a value
                // instead of an error (a scalar or an unknown name has already
                // been refused inside `typeOf(*e.a)` above). `p[0]` is
                // `*(p+0)`, a loaded value; subscripting that value a second
                // time has no stride Aster could apply, so the second level is
                // refused by name rather than reported as an unknown array
                // under the chain's empty base name.
                if(e.name.empty())
                    throw Error(loc(e.line,e.col,"pointer indexing is not supported yet"));
                const Binding* b=find(e.name);
                if(b){
                    if(b->len)checkArrayBounds(e.name,*e.a);            // local T[N]
                    else if(b->ty!=Ty::Ptr)throw Error(loc(e.line,e.col,"cannot index non-array variable: "+e.name));
                    // v0.23.34-dev: a pointer variable indexes at the width its
                    // own type names — a ptr<S> at sizeof(S), a strided
                    // pointer at the element it carries — which is the stride
                    // emitElemAddr applies. Answering i32 here would let the
                    // two passes disagree: sema would type-check `a[i]` on an
                    // i64 array parameter as an i32 while codegen loaded
                    // eight bytes at the same spot.
                    else if(tyIsPtrToStruct(b->ty))return Ty::ofStruct(b->ty.sid);
                    else if(tyIsPtrToElem(b->ty))return ptrElemType(b->ty);
                } else {
                    if(!globalNames.count(e.name))throw Error(loc(e.line,e.col,"unknown array: "+e.name));
                    if(!arrayGlobals.count(e.name))throw Error(loc(e.line,e.col,"cannot index non-array global: "+e.name));
                    checkArrayBounds(e.name,*e.a);
                }
                // v0.23.28-dev: the element type the declaration wrote, not a
                // hard-coded i32. Codegen has always loaded at the element's
                // width; this pass is what disagreed with it.
                return arrayElemTypeOf(e.name);
            }
            case Expr::Deref: {
                const Ty inner=typeOf(*e.a);
                if(inner!=Ty::Ptr)throw Error(loc(e.line,e.col,"dereference requires a ptr expression"));
                // *p on a ptr<S> is the struct itself, as in C — which is what
                // makes `(*p).f` and `p.f` the same read. A strided pointer
                // answers its element type, matching Codegen's width.
                if(tyIsPtrToStruct(inner))return Ty::ofStruct(inner.sid);
                if(tyIsPtrToElem(inner))return ptrElemType(inner);
                return Ty::I32;
            }
            case Expr::Neg:
                if(tyIsFloat(typeOf(*e.a)))return typeOf(*e.a);   // v0.23.77-dev: FNEG
                if(typeOf(*e.a)==Ty::Ptr)throw Error(loc(e.line,e.col,"pointer arithmetic is not supported yet"));
                rejectStruct(typeOf(*e.a),"-");
                rejectBool(typeOf(*e.a),"-");
                return Ty::I32;
            case Expr::Add: {
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                // v0.23.77-dev: f64 arithmetic is its own family — no mixing with
                // an integer without an explicit cast, and no pointer arithmetic
                // on a float (the checks below name it).
                if(tyIsFloat(a)||tyIsFloat(b)){
                    if(!(a==b&&tyIsFloat(a)))
                        throw Error(loc(e.line,e.col,"floating-point arithmetic needs two operands of the same type — cast with f64(...) or f32(...)"));
                    return a;
                }
                if(a==Ty::Ptr&&b==Ty::Ptr)throw Error(loc(e.line,e.col,"invalid pointer arithmetic: ptr + ptr is not supported"));
                if(a==Ty::Ptr||b==Ty::Ptr){
                    // P5a (#7): only ptr + i32 / i32 + ptr (byte offset);
                    // the result keeps the pointer operand's full type.
                    const Ty off=a==Ty::Ptr?b:a;
                    if(!tyIsPtrOffset(off))
                        throw Error(loc(e.line,e.col,"invalid pointer arithmetic: expected ptr + i32 (byte offset), got offset of type "+tyNameFull(off)));
                    return ptrArithResult(a==Ty::Ptr?a:b);
                }
                rejectStruct(a,"+");rejectStruct(b,"+");
                rejectBool(a,"+");rejectBool(b,"+");
                return Ty::I32;
            }
            case Expr::Sub: {
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                if(tyIsFloat(a)||tyIsFloat(b)){
                    if(!(a==b&&tyIsFloat(a)))
                        throw Error(loc(e.line,e.col,"floating-point arithmetic needs two operands of the same type — cast with f64(...) or f32(...)"));
                    return a;
                }
                if(a==Ty::Ptr&&b==Ty::Ptr){
                    // v0.23.57-dev: pointer difference — element count between
                    // two pointers, both striding over the same element type.
                    const Ty ea=ptrStrideType(a),eb=ptrStrideType(b);
                    if(!(ea.k==eb.k&&ea.sid==eb.sid))
                        throw Error(loc(e.line,e.col,"pointer difference requires two pointers to the same element type"));
                    return Ty::I32;
                }
                if(a==Ty::Ptr&&b!=Ty::Ptr){
                    // P5a (#7): only ptr - i32 (byte offset); the result
                    // keeps the pointer operand's full type. (ptr - ptr
                    // above is the shipped element-count difference.)
                    if(!tyIsPtrOffset(b))
                        throw Error(loc(e.line,e.col,"invalid pointer arithmetic: expected ptr - i32 (byte offset), got offset of type "+tyNameFull(b)));
                    return ptrArithResult(a);
                }
                if(a==Ty::Ptr||b==Ty::Ptr)throw Error(loc(e.line,e.col,"invalid pointer arithmetic: expected ptr - i32"));
                rejectStruct(a,"-");rejectStruct(b,"-");
                rejectBool(a,"-");rejectBool(b,"-");
                return Ty::I32;
            }
            case Expr::Mul: case Expr::Div: {
                const char* op=e.k==Expr::Mul?"*":"/";
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                if(tyIsFloat(a)||tyIsFloat(b)){
                    if(!(a==b&&tyIsFloat(a)))
                        throw Error(loc(e.line,e.col,"floating-point arithmetic needs two operands of the same type — cast with f64(...) or f32(...)"));
                    return a;
                }
                rejectBool(a,op);rejectBool(b,op);
                return Ty::I32;
            }
            // v0.23.17-dev (round 1): `%`, the shifts, the bitwise operators
            // and `?:`. None of them is defined on a pointer or a struct —
            // `p & 0xff` is not a way to inspect an address in a language that
            // will not let you print one. A shift's result takes the left
            // operand's type (as in C, the right operand is just a count), and
            // a conditional takes the type its two arms agree on.
            case Expr::Mod: {
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                if(tyIsFloat(a)||tyIsFloat(b))throw Error(loc(e.line,e.col,"'%' is not defined on a floating-point type"));
                rejectPtr(a,"%");rejectPtr(b,"%");rejectStruct(a,"%");rejectStruct(b,"%");
                rejectBool(a,"%");rejectBool(b,"%");
                return Ty::I32;
            }
            case Expr::Shl: case Expr::Shr: {
                const char* op=e.k==Expr::Shl?"<<":">>";
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                if(tyIsFloat(a)||tyIsFloat(b))throw Error(loc(e.line,e.col,std::string("'")+op+"' is not defined on a floating-point type"));
                rejectPtr(a,op);rejectStruct(a,op);
                rejectBool(a,op);rejectBool(b,op);
                return a;
            }
            case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor: {
                const char* op=e.k==Expr::BitAnd?"&":e.k==Expr::BitOr?"|":"^";
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                if(tyIsFloat(a)||tyIsFloat(b))throw Error(loc(e.line,e.col,std::string("'")+op+"' is not defined on a floating-point type"));
                rejectPtr(a,op);rejectPtr(b,op);rejectStruct(a,op);rejectStruct(b,op);
                rejectBool(a,op);rejectBool(b,op);
                return Ty::I32;
            }
            case Expr::BitNot: {
                const Ty a=typeOf(*e.a);
                rejectPtr(a,"~");rejectStruct(a,"~");
                rejectBool(a,"~");
                return a;
            }
            case Expr::Cond: {
                const Ty c=typeOf(*e.a);
                if(c!=Ty::Bool)throw Error(loc(e.line,e.col,"the condition of '?:' must be a bool expression"));
                const Ty x=typeOf(*e.b),y=typeOf(*e.args[0]);
                if(x!=y)throw Error(loc(e.line,e.col,"both arms of '?:' must have the same type (got "+tyNameFull(x)+" and "+tyNameFull(y)+")"));
                rejectPtr(x,"?:");rejectStruct(x,"?:");
                return x;
            }
            case Expr::Eq: case Expr::Ne: case Expr::Lt: case Expr::Le: case Expr::Gt: case Expr::Ge: {
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                // v0.23.77-dev: IEEE-754 ordering and equality, two f64s.
                if(tyIsFloat(a)||tyIsFloat(b)){
                    if(!(a==b&&tyIsFloat(a)))
                        throw Error(loc(e.line,e.col,"comparing floating-point values needs two of the same type"));
                    return Ty::Bool;
                }
                if(a.isString||b.isString){
                    if(e.k!=Expr::Eq&&e.k!=Expr::Ne)
                        throw Error(loc(e.line,e.col,"only == and != are defined for strings"));
                    if(a.isString&&b.isString){
                        // String values compare by UTF-8 byte content.
                    } else if(a.isString?isNullConstant(*e.b):isNullConstant(*e.a)){
                        // A string may still be null; this comparison is pointer identity.
                    } else {
                        throw Error(loc(e.line,e.col,"a string may only be compared with another string or the literal 0"));
                    }
                }
                // v0.23.26-dev: a ptr answers == and != — against another ptr,
                // or against the null constant. Ordering two addresses answers
                // a question Aster has no business answering here (which of two
                // unrelated objects came first), so it stays rejected.
                if(a==Ty::Ptr||b==Ty::Ptr){
                    if(e.k!=Expr::Eq&&e.k!=Expr::Ne)
                        throw Error(loc(e.line,e.col,"only == and != are defined for a ptr"));
                    if(a==Ty::Ptr&&b==Ty::Ptr){
                        // ok: two addresses compared for identity
                    } else if(a==Ty::Ptr){
                        if(!isNullConstant(*e.b))
                            throw Error(loc(e.line,e.col,"a ptr may only be compared with another ptr, or with the literal 0"));
                    } else if(!isNullConstant(*e.a)){
                        throw Error(loc(e.line,e.col,"a ptr may only be compared with another ptr, or with the literal 0"));
                    }
                }
                rejectStruct(a,"a comparison");rejectStruct(b,"a comparison");
                // v0.23.63-dev: enum nominal isolation in a comparison, on the
                // terms tyAssignable already sets for assignment. tyIsInteger
                // counts an enum as an integer and the branches above only
                // refuse a ptr and a struct, so `c == f` between two different
                // enums compiled and answered true — a nominal type compared
                // by its bits. Two enums compare only when they are the same
                // enum; an enum compares against an i32, because the
                // underlying storage is i32 and `i32 <- enum` is free. Every
                // other integer width is refused, as it is in an assignment.
                if(a.k==Ty::Enum&&b.k==Ty::Enum){
                    if(a.sid!=b.sid)
                        throw Error(loc(e.line,e.col,"cannot compare two different enum types: "+tyNameFull(a)+" and "+tyNameFull(b)));
                } else if(a.k==Ty::Enum||b.k==Ty::Enum){
                    const Ty other=a.k==Ty::Enum?b:a;
                    if(other.k!=Ty::I32)
                        throw Error(loc(e.line,e.col,"an enum may only be compared with the same enum or with an i32 (got "+tyNameFull(other)+")"));
                }
                return Ty::Bool;
            }
            case Expr::And: case Expr::Or: {
                const Ty a=typeOf(*e.a),b=typeOf(*e.b);
                if(a!=Ty::Bool||b!=Ty::Bool)
                    throw Error(loc(e.line,e.col,std::string("&& and || require bool operands (")+(e.k==Expr::And?"&&":"||")+")"));
                return Ty::Bool;
            }
            case Expr::Not:
                if(typeOf(*e.a)!=Ty::Bool)throw Error(loc(e.line,e.col,"'!' requires a bool operand"));
                return Ty::Bool;
        }
        throw Error(loc(e.line,e.col,"unsupported expression"));
    }
    Ty checkCall(const Expr& e){
        // v0.23.82-dev [c10]: a call on a call's result — `getCb2()(41, 42)`,
        // `arr[0](41)`, `(*p)(41)`, `h.onGet()(41)`. The callee is an
        // expression (`e.a`, `e.name` empty), so there is no name for the
        // arities table or the intrinsics below; the signature comes from
        // funcSigOfExpr, the same single lookup checkFieldCall uses. The
        // argument count and each argument are checked against it, and the
        // call answers the signature's return type. A result with no
        // signature to carry — a bare ptr, a subscripted ptr field — keeps
        // the parser's old refusal word for word, so the two suites' guards
        // and the `h.ps[0](1)` case do not move. The signature is stamped
        // on the node (const_cast, the SizeOf fold's precedent) so Codegen
        // stages and answers by it without re-deriving anything.
        if(e.a&&e.name.empty()){
            FuncSig sig;
            if(!funcSigOfExpr(*e.a,sig))
                throw Error(loc(e.line,e.col,"cannot call the result of this expression: assign it to a fn(...) variable or a fn(...) field first"));
            if(e.args.size()!=sig.params.size())
                throw Error(loc(e.line,e.col,"wrong argument count calling function pointer: expected "+std::to_string(sig.params.size())+", got "+std::to_string(e.args.size())));
            for(size_t i=0;i<e.args.size();++i)
                checkArgument("function pointer",i+1,sig.params[i],*e.args[i],typeOf(*e.args[i]));
            const_cast<Expr&>(e).callSig=sig;const_cast<Expr&>(e).hasCallSig=true;
            return sig.ret;
        }
        // User-defined functions shadow the intrinsics (v0.23.21-dev: the
        // `write` intrinsic collided with a helper of that name in
        // tests/runtime-bounds-checks.sh). A definition wins; the intrinsic
        // answers only for names the program has not taken.
        if(e.name=="load_ptr"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_ptr expects exactly one ptr argument"));;
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"load_ptr expects a ptr argument"));
            return Ty::Ptr;
        }
        if(e.name=="load_u8"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_u8 expects exactly one ptr argument"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"load_u8 expects a ptr argument"));
            return Ty::I32;
        }
        if(e.name=="store_u8"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"store_u8 expects (ptr, i32)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"store_u8 first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"store_u8 second argument must be i32"));
            return Ty::I32;
        }
        // v0.23.23-dev: the halfword and quadword pairs. load_u16 answers i32
        // (zero-extended, like load_u8); load_i64 answers i64; store_u16 takes
        // the byte store's i32 contract; store_i64 takes i32 or i64 — an i32
        // widens by sign-extension, exactly as storing it into an i64 local
        // does — and rejects bool, which no i64 slot accepts either.
        if(e.name=="load_u16"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_u16 expects exactly one ptr argument"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"load_u16 expects a ptr argument"));
            return Ty::I32;
        }
        if(e.name=="load_i64"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_i64 expects exactly one ptr argument"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"load_i64 expects a ptr argument"));
            return Ty::I64;
        }
        if(e.name=="store_u16"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"store_u16 expects (ptr, i32)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"store_u16 first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"store_u16 second argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="store_i64"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"store_i64 expects (ptr, i64)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"store_i64 first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"store_i64 second argument must be i64"));
            if(typeOf(*e.args[1])==Ty::Bool)throw Error(loc(e.line,e.col,"store_i64 second argument must be i64"));
            return Ty::I64;
        }
        // P5 R6 atomic intrinsics (minimal set for the td_runtime
        // __atomic sites): acquire loads, release stores, relaxed
        // i32 add/sub-fetch. A user definition shadows them, as with
        // the load/store intrinsics above.
        if((e.name=="atomic_load_i32"||e.name=="atomic_load_i64")&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,e.name+" expects exactly one ptr argument"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,e.name+" expects a ptr argument"));
            return e.name=="atomic_load_i64"?Ty::I64:Ty::I32;
        }
        if((e.name=="atomic_store_i32"||e.name=="atomic_store_i64"||e.name=="atomic_store_u8"||
            e.name=="atomic_add_fetch_i32"||e.name=="atomic_sub_fetch_i32")&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,e.name+" expects (ptr, value)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,e.name+" first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr||typeOf(*e.args[1])==Ty::Bool)throw Error(loc(e.line,e.col,e.name+" second argument must be an integer"));
            return e.name=="atomic_store_i64"?Ty::I64:Ty::I32;
        }
        if(e.name=="write"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"write expects (fd: i32, buf: ptr, len: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"write first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"write second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"write third argument must be i32"));
            return Ty::I32;
        }
        // v0.23.40-dev: raw system-call intrinsics, the argument/result typing the
        // codegen side at syscallInsn must agree with. AArch64 numbering: 56 is
        // openat (there is no plain open), fstat is 80. Read the layout note there.
        if(e.name=="read"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"read expects (fd: i32, buf: ptr, len: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"read first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"read second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"read third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="openat"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"openat expects (fd: i32, path: ptr, flags: i32, mode: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"openat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"openat second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"openat third argument must be i32"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"openat fourth argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="close"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"close expects (fd: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"close argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="fstat"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"fstat expects (fd: i32, buf: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"fstat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"fstat second argument must be ptr"));
            return Ty::I32;
        }
        // v0.23.41-dev: the heap, typed the way the codegen side at syscallInsn
        // must agree with. Both answer a ptr — the only intrinsics that do —
        // and mmap's second and sixth arguments are i64 at full width. A
        // literal length like 1048576 is an i32 that widens, exactly as
        // store_i64's value argument does; a ptr or a bool in either i64
        // position is refused.
        if(e.name=="__aster_cn_t_mprotect"&&!arities.count(e.name)){ // Linux 多线程 stack guard page
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect expects (addr: ptr, length: i64, prot: i32)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr||typeOf(*e.args[1])==Ty::Bool)throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect second argument must be i64"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_clone_thread"&&!arities.count(e.name)){ // Linux 多线程 clone trampoline (codegen cloneThreadInsn)
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_clone_thread expects (entry: ptr, arg: ptr, stackTop: ptr)"));
            for(size_t i=0;i<3;++i)
                if(typeOf(*e.args[i])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_clone_thread arguments must be ptr"));
            return Ty::I32;
        }
        if((e.name=="mmap"||e.name=="__aster_cn_t_mmap")&&!arities.count(e.name)){ // __aster_cn_t_mmap: .t arena private spelling (runtime-gc)
            if(e.args.size()!=6)throw Error(loc(e.line,e.col,"mmap expects (addr: ptr, length: i64, prot: i32, flags: i32, fd: i32, offset: i64)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"mmap first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr||typeOf(*e.args[1])==Ty::Bool)throw Error(loc(e.line,e.col,"mmap second argument must be i64"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"mmap third argument must be i32"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"mmap fourth argument must be i32"));
            if(typeOf(*e.args[4])==Ty::Ptr)throw Error(loc(e.line,e.col,"mmap fifth argument must be i32"));
            if(typeOf(*e.args[5])==Ty::Ptr||typeOf(*e.args[5])==Ty::Bool)throw Error(loc(e.line,e.col,"mmap sixth argument must be i64"));
            return Ty::Ptr;
        }
        if(e.name=="brk"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"brk expects (addr: ptr)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"brk argument must be ptr"));
            return Ty::Ptr;
        }
        // v0.23.82-dev: clock_gettime(2) at 113 — the monotonic clock for
        // the Linux fbdev backend, whose /proc/uptime read is denied to an
        // app process on Android 16. Two arguments (clockid: i32, tp: ptr),
        // answers i32 (0 ok, the raw kernel return -errno on failure).
        // The timespec is sec i64 at +0 and nsec i64 at +8;
        // CLOCK_MONOTONIC is 1.
        if(e.name=="clock_gettime"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"clock_gettime expects (clockid: i32, tp: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"clock_gettime first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"clock_gettime second argument must be ptr"));
            return Ty::I32;
        }
        // Linux 基本库 file/time syscalls, typed to agree with the
        // codegen side: mkdirat 34, unlinkat 35, renameat 38,
        // faccessat 48, nanosleep 101 (asm-generic numbering).
        if(e.name=="mkdirat"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"mkdirat expects (dirfd: i32, path: ptr, mode: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"mkdirat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"mkdirat second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"mkdirat third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="unlinkat"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"unlinkat expects (dirfd: i32, path: ptr, flags: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"unlinkat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"unlinkat second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"unlinkat third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="renameat"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"renameat expects (olddirfd: i32, oldpath: ptr, newdirfd: i32, newpath: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"renameat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"renameat second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"renameat third argument must be i32"));
            if(typeOf(*e.args[3])!=Ty::Ptr)throw Error(loc(e.line,e.col,"renameat fourth argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="faccessat"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"faccessat expects (dirfd: i32, path: ptr, mode: i32, flags: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"faccessat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"faccessat second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"faccessat third argument must be i32"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"faccessat fourth argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="nanosleep"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"nanosleep expects (req: ptr, rem: ptr)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"nanosleep first argument must be ptr"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"nanosleep second argument must be ptr"));
            return Ty::I32;
        }
        // Linux 基本库 network/signal syscalls (asm-generic):
        // socket 198, bind 200, listen 201, accept4 242
        // (accept 202 is seccomp-killed in Android app
        // processes; bionic itself uses accept4),
        // connect 203, getsockname 204, sendto 206,
        // recvfrom 207, setsockopt 208, getsockopt 209,
        // fcntl 25, ppoll 73, kill 129,
        // rt_sigaction 134, getpid 172. Answers are fd / 0 /
        // byte count on success, raw -errno on failure.
        if(e.name=="socket"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"socket expects (domain: i32, type: i32, protocol: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"socket first argument must be i32"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"socket second argument must be i32"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"socket third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="bind"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"bind expects (fd: i32, addr: ptr, addrlen: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"bind first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"bind second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"bind third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="listen"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"listen expects (fd: i32, backlog: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"listen first argument must be i32"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"listen second argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="accept4"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"accept4 expects (fd: i32, addr: ptr, addrlen: ptr, flags: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"accept4 first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"accept4 second argument must be ptr"));
            if(typeOf(*e.args[2])!=Ty::Ptr)throw Error(loc(e.line,e.col,"accept4 third argument must be ptr"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"accept4 fourth argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="connect"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"connect expects (fd: i32, addr: ptr, addrlen: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"connect first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"connect second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"connect third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="getsockname"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"getsockname expects (fd: i32, addr: ptr, addrlen: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"getsockname first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"getsockname second argument must be ptr"));
            if(typeOf(*e.args[2])!=Ty::Ptr)throw Error(loc(e.line,e.col,"getsockname third argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="sendto"&&!arities.count(e.name)){
            if(e.args.size()!=6)throw Error(loc(e.line,e.col,"sendto expects (fd: i32, buf: ptr, len: i32, flags: i32, addr: ptr, addrlen: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"sendto first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"sendto second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"sendto third argument must be i32"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"sendto fourth argument must be i32"));
            if(typeOf(*e.args[4])!=Ty::Ptr)throw Error(loc(e.line,e.col,"sendto fifth argument must be ptr"));
            if(typeOf(*e.args[5])==Ty::Ptr)throw Error(loc(e.line,e.col,"sendto sixth argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="recvfrom"&&!arities.count(e.name)){
            if(e.args.size()!=6)throw Error(loc(e.line,e.col,"recvfrom expects (fd: i32, buf: ptr, len: i32, flags: i32, addr: ptr, addrlen: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"recvfrom first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"recvfrom second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"recvfrom third argument must be i32"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"recvfrom fourth argument must be i32"));
            if(typeOf(*e.args[4])!=Ty::Ptr)throw Error(loc(e.line,e.col,"recvfrom fifth argument must be ptr"));
            if(typeOf(*e.args[5])!=Ty::Ptr)throw Error(loc(e.line,e.col,"recvfrom sixth argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="setsockopt"&&!arities.count(e.name)){
            if(e.args.size()!=5)throw Error(loc(e.line,e.col,"setsockopt expects (fd: i32, level: i32, optname: i32, optval: ptr, optlen: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"setsockopt first argument must be i32"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"setsockopt second argument must be i32"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"setsockopt third argument must be i32"));
            if(typeOf(*e.args[3])!=Ty::Ptr)throw Error(loc(e.line,e.col,"setsockopt fourth argument must be ptr"));
            if(typeOf(*e.args[4])==Ty::Ptr)throw Error(loc(e.line,e.col,"setsockopt fifth argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="getsockopt"&&!arities.count(e.name)){
            if(e.args.size()!=5)throw Error(loc(e.line,e.col,"getsockopt expects (fd: i32, level: i32, optname: i32, optval: ptr, optlen: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"getsockopt first argument must be i32"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"getsockopt second argument must be i32"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"getsockopt third argument must be i32"));
            if(typeOf(*e.args[3])!=Ty::Ptr)throw Error(loc(e.line,e.col,"getsockopt fourth argument must be ptr"));
            if(typeOf(*e.args[4])!=Ty::Ptr)throw Error(loc(e.line,e.col,"getsockopt fifth argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_fcntl"&&!arities.count(e.name)){ // Linux 连接竞速清 O_NONBLOCK (fcntl 25)
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl expects (fd: i32, cmd: i32, arg: i64)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl first argument must be i32"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl second argument must be i32"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl third argument must be i64"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_ppoll"&&!arities.count(e.name)){ // Linux 连接竞速等待 (ppoll 73)
            if(e.args.size()!=5)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll expects (fds: ptr, nfds: i32, timeout: ptr, sigmask: ptr, sigsetsize: i64)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll second argument must be i32"));
            if(typeOf(*e.args[2])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll third argument must be ptr"));
            if(typeOf(*e.args[3])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll fourth argument must be ptr"));
            if(typeOf(*e.args[4])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll fifth argument must be i64"));
            return Ty::I32;
        }
        if(e.name=="kill"&&!arities.count(e.name)){
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"kill expects (pid: i32, sig: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"kill first argument must be i32"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"kill second argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="rt_sigaction"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"rt_sigaction expects (sig: i32, act: ptr, oact: ptr, sigsetsize: i64)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"rt_sigaction first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"rt_sigaction second argument must be ptr"));
            if(typeOf(*e.args[2])!=Ty::Ptr)throw Error(loc(e.line,e.col,"rt_sigaction third argument must be ptr"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"rt_sigaction fourth argument must be i64"));
            return Ty::I32;
        }
        if(e.name=="getpid"&&!arities.count(e.name)){
            if(!e.args.empty())throw Error(loc(e.line,e.col,"getpid expects no arguments"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_rt_sigreturn"&&!arities.count(e.name)){ // Linux 信号回调 restorer 跳板
            if(!e.args.empty())throw Error(loc(e.line,e.col,"__aster_cn_t_rt_sigreturn expects no arguments"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_sigaltstack"&&!arities.count(e.name)){ // Linux 信号回调备用栈 (sigaltstack 132)
            if(e.args.size()!=2)throw Error(loc(e.line,e.col,"__aster_cn_t_sigaltstack expects (ss: ptr, oss: ptr)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_sigaltstack first argument must be ptr"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_sigaltstack second argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_futex"&&!arities.count(e.name)){ // Linux coroutine scheduler futex
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"__aster_cn_t_futex expects (uaddr: ptr, op: i32, val: i32, timeout: ptr)"));
            if(typeOf(*e.args[0])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_futex first argument must be ptr"));
            if(typeOf(*e.args[1])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_futex second argument must be i32"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_futex third argument must be i32"));
            if(typeOf(*e.args[3])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_futex fourth argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_gettid"&&!arities.count(e.name)){ // Linux per-thread exception slot key
            if(!e.args.empty())throw Error(loc(e.line,e.col,"__aster_cn_t_gettid expects no arguments"));
            return Ty::I32;
        }
        // Linux 基本库 系统操作 syscalls (asm-generic numbers, typed to
        // agree with the codegen side): getpid 172, getppid 173,
        // clone 220 (fork form: SIGCHLD flags, null stack — the child
        // shares the parent's stack copy-on-write and returns 0),
        // execve 221, wait4 260, exit_group 94, getdents64 61,
        // newfstatat 79. Private spellings, like the futex/gettid
        // pair, so a user function of the plain name cannot shadow
        // the library's own path.
        if((e.name=="__aster_cn_t_getpid"||e.name=="__aster_cn_t_getppid")&&!arities.count(e.name)){
            if(!e.args.empty())throw Error(loc(e.line,e.col,e.name+" expects no arguments"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_clone"&&!arities.count(e.name)){
            if(e.args.size()!=5)throw Error(loc(e.line,e.col,"__aster_cn_t_clone expects (flags: i64, stack: ptr, parent_tid: ptr, tls: ptr, child_tid: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr||typeOf(*e.args[0])==Ty::Bool)throw Error(loc(e.line,e.col,"__aster_cn_t_clone first argument must be i64"));
            for(size_t i=1;i<5;++i)
                if(typeOf(*e.args[i])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_clone arguments 2-5 must be ptr"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_execve"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_execve expects (path: ptr, argv: ptr, envp: ptr)"));
            for(size_t i=0;i<3;++i)
                if(typeOf(*e.args[i])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_execve arguments must be ptr"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_wait4"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 expects (pid: i32, status: ptr, options: i32, rusage: ptr)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 third argument must be i32"));
            if(typeOf(*e.args[3])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 fourth argument must be ptr"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_exit_group"&&!arities.count(e.name)){
            if(e.args.size()!=1)throw Error(loc(e.line,e.col,"__aster_cn_t_exit_group expects (code: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_exit_group argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_getdents64"&&!arities.count(e.name)){
            if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 expects (fd: i32, buf: ptr, count: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 second argument must be ptr"));
            if(typeOf(*e.args[2])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 third argument must be i32"));
            return Ty::I32;
        }
        if(e.name=="__aster_cn_t_newfstatat"&&!arities.count(e.name)){
            if(e.args.size()!=4)throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat expects (dirfd: i32, path: ptr, buf: ptr, flags: i32)"));
            if(typeOf(*e.args[0])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat first argument must be i32"));
            if(typeOf(*e.args[1])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat second argument must be ptr"));
            if(typeOf(*e.args[2])!=Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat third argument must be ptr"));
            if(typeOf(*e.args[3])==Ty::Ptr)throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat fourth argument must be i32"));
            return Ty::I32;
        }
        const size_t* sig=arities.find(e.name);
        if(!sig){
            // v0.23.24-dev: an indirect call. The callee is a ptr variable —
            // taking a function's address has produced a ptr since the
            // callback-table work, and this is the call through one. There is
            // no signature to check against (the variable's type is ptr, not
            // a function type), so each argument is checked only for being a
            // value the ABI can carry, and the call answers i32.
            if(const Binding* b=find(e.name)){
                if(b->len)
                    throw Error(loc(e.line,e.col,"cannot call through '"+e.displayName()+"': it is an array"));
                if(b->ty!=Ty::Ptr)
                    throw Error(loc(e.line,e.col,"cannot call through '"+e.displayName()+"': expected a function pointer (ptr), got "+tyNameFull(b->ty)));
                // v0.23.82-dev [d1]: a pointer to a fn slot is not itself
                // callable — the signature on its Binding names the element,
                // not the variable, so the slot holds a fn-slot address and
                // codegen would jump into data (E1/C3/C4 segfault). A bare
                // ptr has no signature and keeps the legacy indirect-call
                // behaviour below; a plain fn variable is an untyped ptr,
                // so the strided check leaves it callable.
                if(tyIsPtrToElem(b->ty)&&funcSigOf(e.name))
                    throw Error(loc(e.line,e.col,"cannot call through '"+e.displayName()+"': it is a pointer to a function pointer, not a function pointer"));
            } else if(globalNames.count(e.name)){
                if(arrayGlobals.count(e.name))
                    throw Error(loc(e.line,e.col,"cannot call through '"+e.displayName()+"': it is an array"));
                const Ty* gtp=globalTypes.find(e.name);const Ty gt=gtp?*gtp:Ty::I32;
                if(gt!=Ty::Ptr)
                    throw Error(loc(e.line,e.col,"cannot call through '"+e.displayName()+"': expected a function pointer (ptr), got "+tyNameFull(gt)));
                // v0.23.82-dev [d1]: same as above, for a global ptr<fn>.
                if(tyIsPtrToElem(gt)&&funcSigOf(e.name))
                    throw Error(loc(e.line,e.col,"cannot call through '"+e.displayName()+"': it is a pointer to a function pointer, not a function pointer"));
            } else {
                {
                    std::string msg="call to undeclared function: "+e.displayName();
                    const std::string near=nearestDeclared(e.name,arities);
                    if(!near.empty())msg+=" (did you mean '"+near+"'?)";
                    throw Error(loc(e.line,e.col,msg));
                }
            }
            // v0.23.37-dev: when the callee carries a function type, check the
            // call against that signature — argument count and each argument's
            // type, reusing the same check a direct call uses — and answer the
            // signature's return type. A struct-by-value argument is legal here:
            // the signature names the struct, so codegen's layout pipeline can
            // marshal it. A bare ptr keeps the legacy behaviour below.
            if(const FuncSig* fs=funcSigOf(e.name)){
                if(e.args.size()!=fs->params.size())
                    throw Error(loc(e.line,e.col,"wrong argument count calling "+e.displayName()+": expected "+std::to_string(fs->params.size())+", got "+std::to_string(e.args.size())));
                for(size_t i=0;i<e.args.size();++i)
                    checkArgument(e.displayName(),i+1,fs->params[i],*e.args[i],typeOf(*e.args[i]));
                return fs->ret;
            }
            // v0.23.83-dev (limits batch 1): there is no argument-count cap any
            // more — codegen's argument layout and scratch grid are sized to
            // the call, so the bare-ptr path has nothing to refuse on count.
            // A struct argument needs a signature to lay out — register class,
            // copy area, hidden result pointer — and a ptr variable has none,
            // so a composite is refused rather than silently mis-marshalled.
            for(size_t i=0;i<e.args.size();++i){
                if(tyIsStruct(typeOf(*e.args[i])))
                    throw Error(loc(e.line,e.col,"an indirect call cannot take a struct argument: no signature is known to lay one out"));
            }
            return Ty::I32;
        }
        // A direct call carrying a stamped signature is a variadic
        // @外部函数 call site (Linux 动态库线): the declaration holds
        // only the fixed parameters and the stamp carries every
        // argument's promoted type for this one call.
        const size_t wantArgs=e.hasCallSig?e.callSig.params.size():*sig;
        if(wantArgs!=e.args.size())throw Error(loc(e.line,e.col,"wrong argument count calling "+e.displayName()+": expected "+std::to_string(wantArgs)+", got "+std::to_string(e.args.size())));
        static const std::vector<Ty> noTypes;
        const std::vector<Ty>* const* tp=paramTypes.find(e.name);
        const std::vector<Ty>& at=e.hasCallSig?e.callSig.params:(tp?**tp:noTypes);
        // v0.23.38-dev: the declared function type of each parameter, so an
        // argument that is itself a fn-pointer is checked against the
        // signature the callee asked for and not merely for being a ptr.
        static const std::vector<ParamSig> noSigs;
        const std::vector<ParamSig>* sp=paramFuncSig.find(e.name);
        const std::vector<ParamSig>& ps=sp?*sp:noSigs;
        for(size_t i=0;i<e.args.size();++i){
            const Ty actual=typeOf(*e.args[i]);
            const FuncSig* wantSig=(i<ps.size()&&ps[i].isFunc)?&ps[i].sig:nullptr;
            checkArgument(e.displayName(),i+1,i<at.size()?at[i]:Ty::I32,*e.args[i],actual,wantSig);
        }
        const Ty* rt=returnTypes.find(e.name);
        return rt?*rt:Ty::I32;
    }
    // v0.23.38-dev: `h.onClick(x)`. The field's declared function type is the
    // whole signature — the argument count, each argument's type, and the type
    // the call answers. Nothing here is looked up by name, which is exactly
    // what keeps a `fn onClick` in scope from capturing the call.
    Ty checkFieldCall(const Expr& e){
        FuncSig signature;
        if(!funcSigOfExpr(*e.a,signature))
            throw Error(loc(e.line,e.col,"cannot call this expression: it does not carry a function signature"));
        if(e.args.size()!=signature.params.size())
            throw Error(loc(e.line,e.col,"wrong argument count calling function pointer: expected "
                            +std::to_string(signature.params.size())+", got "+std::to_string(e.args.size())));
        for(size_t i=0;i<e.args.size();++i)
            checkArgument("function pointer",i+1,signature.params[i],*e.args[i],typeOf(*e.args[i]));
        return signature.ret;
    }
    // if / while / for conditions: a comparison, any bool expression (the
    // true/false literals included), or any integer — v0.23.25-dev added the
    // last kind, whose truth is zero vs non-zero. A pointer or a struct is
    // neither, and stays refused.
    void checkCondition(const Expr& e){
        const Ty t=typeOf(e);   // also rejects pointer comparisons and &&/! misuse
        if(!isComparison(e.k)&&t!=Ty::Bool&&!tyIsInteger(t))
            throw Error(loc(e.line,e.col,"condition must be a comparison, a bool expression, or an integer"));
    }
    void checkStmt(const Stmt& s){
        // v0.23.82-dev [d1lit] (R3): an address taken in this statement
        // poisons the pointer variable's track before the statement's own
        // checks run — the escape is already in effect by the time any
        // later statement could rely on the track.
        poisonTakenAddressesIn(s);
        switch(s.k){
            // v0.23.77-dev: a static declaration's storage is already a global;
            // there is nothing to bind and nothing to check here.
            case Stmt::Nop: case Stmt::Trap: return;
            case Stmt::Let: {
                if(scopes.empty())scopes.emplace_back();
                if(scopes.back().count(s.name))throw Error(loc(s.line,s.col,"duplicate variable in scope: "+s.name));
                if(s.isArray){
                    // v0.23.28-dev: the initializer fills every element, so
                    // what has to hold is "one value of the element type".
                    // A struct element takes a copy of that struct (a struct
                    // has no register form, so there is no constant to fold);
                    // a bool element takes true/false or the 0/1 constant; a
                    // ptr element takes the null constant or another address.
                    // Everything else is the constant-integer path, range
                    // checked exactly as a global array initializer is.
                    if(tyIsStruct(s.ty)){
                        // A missing struct-array fill is used by the Chinese
                        // frontend before it emits per-element aggregate stores.
                        if(s.expr){
                            const Ty actual=annotateExpr(*s.expr);
                            checkValue(s.ty,*s.expr,actual,"array initializer type mismatch");
                        }
                    } else if(s.ty==Ty::Ptr){
                        const Ty actual=annotateExpr(*s.expr);
                        if(actual.k!=Ty::Ptr&&!isNullConstant(*s.expr))
                            throw Error(loc(s.line,s.col,"array initializer type mismatch: expected ptr, got "+tyNameFull(actual)+": "+s.name));
                        // v0.23.82-dev [a1init]: a broadcast initializer fills every element
                        // with one value, so a fn-pointer array's initializer is checked by
                        // signature, the same check a scalar `let` initializer gets in Sema
                        // (v0.23.38-dev). The Stmt already carries the element signature in
                        // both pipelines (the classic parser captures pendingFuncType before
                        // the `[`, the bilingual lowering fills it in with the alias
                        // fallback); a bare ptr array has none and keeps the legacy untyped
                        // behaviour. A value with no known signature (the null constant, a
                        // closure literal) is unchecked, as at `let`.
                        if(s.isFunc)checkPtrSig(&s.funcSig,*s.expr,What{"array initializer type mismatch: ",s.name});
                        // v0.23.82-dev [fv-init] (A): the broadcast value's
                        // R against the element type's return signature.
                        if(s.returnIsFunc)checkReturnPtrSig(&s.returnFuncSig,*s.expr,What{"array initializer type mismatch: ",s.name});
                    } else if(s.ty==Ty::Bool){
                        // `true`/`false`, or the 0/1 integer constant a bool
                        // slot has always accepted. constantInteger folds the
                        // second and refuses the first, so the value is read
                        // from whichever spelling is there and the range check
                        // is the same one a global bool initializer has.
                        const Ty actual=annotateExpr(*s.expr);
                        if(actual.k==Ty::Ptr||tyIsStruct(actual))
                            throw Error(loc(s.line,s.col,"array initializer type mismatch: expected bool, got "+tyNameFull(actual)+": "+s.name));
                        int64_t v=0;
                        if(!boolArrayValue(*s.expr,v))
                            throw Error(loc(s.line,s.col,"array initializer must be a constant expression: "+s.name));
                        if(!initializerFits(s.ty,*s.expr,v))
                            throw Error(loc(s.line,s.col,"local array initializer does not fit in "+tyNameFull(s.ty)+": "+s.name+" ("+std::to_string(v)+")"));
                    } else {
                        const Ty actual=annotateExpr(*s.expr);
                        if(actual==Ty::Bool)
                            throw Error(loc(s.line,s.col,"array initializer type mismatch: expected "+tyNameFull(s.ty)+", got bool: "+s.name));
                        if(actual.k==Ty::Ptr)
                            throw Error(loc(s.line,s.col,"array initializer type mismatch: expected "+tyNameFull(s.ty)+", got ptr: "+s.name));
                        int64_t v=0;
                        if(!constantInteger(*s.expr,v))
                            throw Error(loc(s.line,s.col,"array initializer must be a constant expression: "+s.name));
                        v=foldAtExprType(constExprType(*s.expr),s.ty,v);   // v0.23.77-dev (audit A-06b)
                        // v0.23.27-dev: the check a global array initializer has
                        // always had. A local array used to accept any constant
                        // and store its low bytes, so `let a: u8[4] = 300;` filled
                        // the array with 44 while the same line at file scope was
                        // an error. Both now agree, and neither truncates.
                        if(!initializerFits(s.ty,*s.expr,v))
                            throw Error(loc(s.line,s.col,"local array initializer does not fit in "+tyNameFull(s.ty)+": "+s.name+" ("+std::to_string(v)+")"));
                    }
                    // v0.23.82-dev [a1]: an array of fn-pointers keeps its
                    // element signature on the Binding, the same way a scalar
                    // fn let does — the Stmt already carries it in both
                    // pipelines (the classic parser captures pendingFuncType
                    // before the `[`, the bilingual lowering fills it in with
                    // the alias fallback), so dropping it here left Sema with
                    // no signature to check an element store against.
                    scopes.back()[s.name]=Binding{Ty::Ptr,s.dims[0],s.ty,s.dims,s.funcSig,s.isFunc,s.isConst,{},PointeeTrack{},s.returnIsFunc,s.returnFuncSig};   // name decays to the frame address
                    // v0.23.82-dev [d1idx] (A) A1b: the broadcast value
                    // fills every element, so an address initializer
                    // leaves the same track on every slot — the same
                    // track evalPointeeRhs computes for one store. Any
                    // other initializer leaves the slots unknown (a
                    // fresh Binding's table is already empty).
                    if(s.ty==Ty::Ptr&&s.expr&&(s.expr->k==Expr::AddrOf||s.expr->k==Expr::Var||s.expr->k==Expr::Deref)){
                        PointeeTrack bt=evalPointeeRhs(PointeeTrack{},*s.expr);
                        for(uint32_t i=0;i<s.dims[0];++i)scopes.back()[s.name].elemPointee[i]=bt;
                    }
                } else {
                    // v0.23.29-dev: a struct local declared without an
                    // initializer — the only shape a struct that contains an
                    // array field can take, since an array field cannot be set
                    // by a literal — is zero-filled in its frame slots, so
                    // there is no expression to type-check. Register the
                    // binding and move on. (Only a struct local may omit `=`;
                    // every other kind is required to have one by the parser.)
                    if(!s.expr){scopes.back()[s.name]=Binding{s.ty,0,Ty::I32,{},FuncSig(),false,s.isConst,{},PointeeTrack{},s.returnIsFunc,s.returnFuncSig};return;}
                    const Ty actual=annotateExpr(*s.expr);
                    if(tyIsStruct(s.ty)||tyIsStruct(actual))
                        checkValue(s.ty,*s.expr,actual,What{"type mismatch initializing '",s.name,"'"});
                    else if(s.isBool){
                        if(actual!=Ty::Bool&&!isBoolConstant(*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch initializing '"+s.name+"': expected bool"));
                    } else if(s.isPtr){
                        // v0.23.26-dev: `let p: ptr = 0;` — the null constant.
                        if(!ptrToAssignable(s.ty,actual,*s.expr)){
                            // v0.23.34-dev: the diagnostic for the stride rule
                            // ptrToAssignable enforces. `let p: ptr = &w;` on an
                            // i64[2] would index at four bytes; `ptr<i64>` (or an
                            // array parameter) keeps the stride, so say which.
                            if(tyIsPtrToElem(actual)){
                                // The stride the slot would apply: its own element
                                // width, a ptr<S>'s sizeof(S), or an untyped ptr's
                                // four bytes. Naming the real number is the point —
                                // "would index it at 4 bytes" is only true of one
                                // of the three.
                                const uint32_t slotStride=tyIsPtrToElem(s.ty)?ptrElemWidth(s.ty)
                                                        :tyIsPtrToStruct(s.ty)?tySize(Ty::ofStruct(s.ty.sid))
                                                        :4u;
                                throw Error(loc(s.line,s.col,"cannot store a pointer to "+tyNameFull(ptrElemType(actual))
                                                +" elements in "+tyNameFull(s.ty)+": '"+s.name+"' would index it at "
                                                +std::to_string(slotStride)
                                                +" bytes — declare it ptr<"+tyNameFull(ptrElemType(actual))+">, or take the array as a parameter"));
                            }
                            throw Error(loc(s.line,s.col,"type mismatch initializing '"+s.name+"': expected ptr"));
                        }
                        // v0.23.38-dev: `let f: fn(i32) -> i32 = inc;` — the
                        // slot named a signature, so the value has to match
                        // it. This is what a function type is *for*: without
                        // it, the wrong callback is a pointer that fits.
                        if(s.isFunc)checkPtrSig(&s.funcSig,*s.expr,
                            What{"type mismatch initializing '",s.name,"'"});
                        // v0.23.82-dev [fv-init] (A): and one order deeper
                        // — when the slot's fn type itself returns a fn,
                        // the initializer's R has to match the slot's
                        // return signature too.
                        if(s.returnIsFunc)checkReturnPtrSig(&s.returnFuncSig,*s.expr,
                            What{"type mismatch initializing '",s.name,"'"});
                    } else {
                        if(actual==Ty::Ptr)throw Error(loc(s.line,s.col,"type mismatch initializing '"+s.name+"': expected i32, got ptr"));
                        if(actual==Ty::Bool)throw Error(loc(s.line,s.col,"type mismatch initializing '"+s.name+"': expected i32, got bool"));
                        // v0.23.61-dev: enum nominal isolation at a let initializer.
                        // An enum slot takes only an i32 constant (folded to Num at
                        // parse time) or the very same enum; an enum value drops into
                        // an i32 slot for free. The enum rules are stricter than the
                        // loose integer rules below, so they apply only when an enum
                        // is on either side; plain integers keep their historical
                        // wide acceptance (even narrowing a value is allowed).
                        if(s.ty.k==Ty::Enum||actual.k==Ty::Enum){
                            if(!tyAssignable(s.ty,actual,*s.expr))
                                throw Error(loc(s.line,s.col,"type mismatch initializing '"+s.name+"': expected "+tyNameFull(s.ty)+", got "+tyNameFull(actual)));
                        } else {
                        // v0.23.27-dev: the same range check a global applies.
                        // `let b: u8 = 300;` inside a function used to store 44
                        // in silence, while at file scope it was
                        // "global initializer does not fit in u8". Narrowing a
                        // *value* (an i64 in an i32 slot) is still allowed —
                        // both scopes have always allowed that, and changing
                        // it would be a different decision — but a constant
                        // that does not fit the type it is written for is now
                        // an error in both places.
                        int64_t v=0;
                        if(constantInteger(*s.expr,v)){
                            // v0.23.77-dev (audit A-06b): check the value the
                            // program stores, not the i64 fold.
                            v=foldAtExprType(constExprType(*s.expr),s.ty,v);
                            if(!initializerFits(s.ty,*s.expr,v))
                                throw Error(loc(s.line,s.col,"local initializer does not fit in "+tyNameFull(s.ty)+": "+s.name+" ("+std::to_string(v)+")"));
                        }
                        // v0.23.63-dev: the same rule, at a let. An i64 in a
                        // u8 slot used to be accepted and truncated, while an
                        // argument in the same slot was refused — the two
                        // positions disagreed about what the language says.
                        // The range check stays first: `let x: u8 = 300;` is a
                        // constant that does not fit, and saying so is more
                        // use than saying the slot will not take an i32.
                        if(!semaTypeIsPlaceholder(*s.expr)&&!tyAssignable(s.ty,actual,*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch initializing '"+s.name+"': expected "+tyNameFull(s.ty)+", got "+tyNameFull(actual)+" (write an explicit cast to truncate)"));
                        }
                    }
                    // v0.23.34-dev: a `ptr<T>` local keeps the element type the
                    // declared stride names, so Sema's `p[i]` and codegen's
                    // answer the same type (a u8 element compares unsigned in
                    // both passes, not signed in one and unsigned in the other).
                    scopes.back()[s.name]=Binding{s.ty,0,tyIsPtrToElem(s.ty)?ptrElemType(s.ty):Ty::I32,{},s.funcSig,s.isFunc,s.isConst,{},PointeeTrack{},s.returnIsFunc,s.returnFuncSig};
                    // v0.23.82-dev [d1lit]: R1 — the initializer's
                    // pointee track rides on the fresh Binding: `&fn-var`
                    // sets it, `&ptr-var` builds a chain, a tracked
                    // pointer copies it, a dereference reads the operand's
                    // ultimate signature, anything else leaves it unknown.
                    // A fresh Binding can never be poisoned yet, so no
                    // poison rule applies here.
                    scopes.back()[s.name].pointee=evalPointeeRhs(PointeeTrack{},*s.expr);
                }
                return;
            }
            case Stmt::Assign: {
                const Ty actual=annotateExpr(*s.expr);
                if(const Binding* b=find(s.name)){
                    // v0.23.67-dev: a store to a const. `x = e`, `x += e` and
                    // `x++` all arrive here (a compound and an increment are
                    // rebuilt as `x = x op e` by the parser), so one refusal
                    // covers every spelling that writes a whole binding.
                    if(b->isConst)throw Error(loc(s.line,s.col,"cannot assign to a const: "+s.name));
                    if(b->len)throw Error(loc(s.line,s.col,"cannot assign to an array as a whole: "+s.name));
                    // v0.23.82-dev [y1]/[y2]: a hand-written assignment to a
                    // fn-pointer variable is checked by signature, the same
                    // check a `let` initializer gets in Sema (v0.23.38-dev).
                    // The slot's signature comes from its Binding (a local
                    // or parameter) or globalFuncSig (a global); a bare ptr
                    // has none and keeps the legacy untyped behaviour. A
                    // value with no known signature (the null constant, a
                    // closure literal) is unchecked, as at `let`.
                    if(const FuncSig* sig=funcSigOf(s.name))
                        checkPtrSig(sig,*s.expr,What{"type mismatch assigning variable: ",s.name});
                    // v0.23.82-dev [fv-init] (A): and one order deeper —
                    // when the slot's fn type itself returns a fn, the
                    // assigned value's R has to match the slot's return
                    // signature too. returnFuncSigOfVar covers the same
                    // three routes as funcSigOf (local Binding, static
                    // fallback, global map).
                    if(const FuncSig* rsig=returnFuncSigOfVar(s.name))
                        checkReturnPtrSig(rsig,*s.expr,What{"type mismatch assigning variable: ",s.name});
                    if(tyIsStruct(b->ty)||tyIsStruct(actual))
                        checkValue(b->ty,*s.expr,actual,What{"type mismatch assigning variable: ",s.name});
                    else if(b->ty==Ty::Bool){
                        if(actual!=Ty::Bool&&!isBoolConstant(*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name+" (expected bool)"));
                    } else if(b->ty==Ty::Ptr){
                        // v0.23.26-dev: `p = 0;` clears a pointer.
                        // P1-10: an assignment to a ptr slot keeps the
                        // pre-bilingual rule — any address (or the null
                        // constant) is accepted. The stride rule still
                        // applies at `let` initialization (see Stmt::Let),
                        // so `let p: ptr = &u8arr;` inside a function is
                        // refused there while `p = &u8arr;` is not; that
                        // split is the bdb7eb7 behaviour, and codegen's
                        // backstop (which never adopted ptrToAssignable
                        // here) agrees.
                        if(actual!=Ty::Ptr&&!isNullConstant(*s.expr))throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name));
                    } else if(actual==Ty::Ptr||actual==Ty::Bool){
                        throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name));
                    // v0.23.61-dev: enum nominal isolation on assignment. An enum
                    // variable takes only an i32 constant (folded to Num at parse
                    // time) or the very same enum; an enum value is assignable to
                    // an i32 slot freely. tyAssignable enforces exactly this.
                    } else if(b->ty.k==Ty::Enum||actual.k==Ty::Enum){
                        if(!tyAssignable(b->ty,actual,*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name));
                    } else {
                        // A constant that does not fit the destination is an
                        // error here too, not a silent low-byte store: the same
                        // rule Let and global initialization already apply
                        // (v0.23.61-dev).
                        int64_t v=0;
                        if(constantInteger(*s.expr,v)){
                            v=foldAtExprType(constExprType(*s.expr),b->ty,v);   // v0.23.77-dev (audit A-06b)
                            if(!initializerFits(b->ty,*s.expr,v))
                                throw Error(loc(s.line,s.col,"assignment does not fit in "+tyNameFull(b->ty)+": "+s.name+" ("+std::to_string(v)+")"));
                        }
                        // v0.23.63-dev: and at a plain assignment, for the same
                        // reason: a store is a store wherever it is written.
                        if(!semaTypeIsPlaceholder(*s.expr)&&!tyAssignable(b->ty,actual,*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name+": expected "+tyNameFull(b->ty)+", got "+tyNameFull(actual)+" (write an explicit cast to truncate)"));
                    }
                    // v0.23.82-dev [d1lit]: R1 — a hand-written store
                    // updates the track after every check above passed:
                    // the track is replaced by what the right-hand side
                    // says (a poisoned track stays poisoned). A refused
                    // store never reaches here, so a throwing assignment
                    // leaves the track untouched.
                    if(Binding* mb=mutableBinding(s.name))mb->pointee=evalPointeeRhs(mb->pointee,*s.expr);
                } else if(globalNames.count(s.name)){
                    // v0.23.67-dev: the same refusal for a file-scope const.
                    if(constGlobals.count(s.name))throw Error(loc(s.line,s.col,"cannot assign to a const: "+s.name));
                    if(arrayGlobals.count(s.name))throw Error(loc(s.line,s.col,"cannot assign to an array as a whole: "+s.name));
                    // v0.23.82-dev [y1]/[y2]: same signature check as the
                    // local branch above; funcSigOf falls through to
                    // globalFuncSig here, since find() walks only the local
                    // scopes. (The synthetic initializers' Assigns pass
                    // through this branch too, but a mismatched one already
                    // throws in the construction loop before sema.check(init).)
                    if(const FuncSig* sig=funcSigOf(s.name))
                        checkPtrSig(sig,*s.expr,What{"type mismatch assigning variable: ",s.name});
                    // v0.23.82-dev [fv-init] (A): and one order deeper —
                    // the global map route of returnFuncSigOfVar answers
                    // here, the same way funcSigOf falls through to
                    // globalFuncSig above.
                    if(const FuncSig* rsig=returnFuncSigOfVar(s.name))
                        checkReturnPtrSig(rsig,*s.expr,What{"type mismatch assigning variable: ",s.name});
                    const Ty* wantp=globalTypes.find(s.name);const Ty want=wantp?*wantp:Ty::I32;
                    if(tyIsStruct(want)||tyIsStruct(actual))
                        checkValue(want,*s.expr,actual,What{"type mismatch assigning variable: ",s.name});
                    else if(want==Ty::Bool){
                        if(actual!=Ty::Bool&&!isBoolConstant(*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name+" (expected bool)"));
                    // v0.23.61-dev: enum nominal isolation on global assignment.
                    } else if(want.k==Ty::Enum||actual.k==Ty::Enum){
                        if(!tyAssignable(want,actual,*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name));
                    } else if(want==Ty::Ptr){
                        // v0.23.61-dev: the global branch used to fall through
                        // here, so `g = &x` stored a truncated address and
                        // `g = 12345` turned an integer into a pointer. Mirror
                        // the local rule.
                        // P1-10: same as the local branch above — restore the
                        // pre-bilingual rule. A global `let gp: ptr = &gb;`
                        // is validated through this branch too, so the
                        // ptrToAssignable form rejected it as well; bdb7eb7
                        // accepts it, and the stride rule still applies at
                        // local `let` initialization.
                        if(actual!=Ty::Ptr&&!isNullConstant(*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name+" (expected ptr)"));
                    } else if(actual==Ty::Bool){
                        throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name+" (expected i32)"));
                    } else if(actual==Ty::Ptr){
                        throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name));
                    } else {
                        int64_t v=0;
                        if(constantInteger(*s.expr,v)){
                            v=foldAtExprType(constExprType(*s.expr),want,v);   // v0.23.77-dev (audit A-06b)
                            if(!initializerFits(want,*s.expr,v))
                                throw Error(loc(s.line,s.col,"assignment does not fit in "+tyNameFull(want)+": "+s.name+" ("+std::to_string(v)+")"));
                        }
                        // v0.23.63-dev: and at a global assignment — the
                        // fourth of the four places a value lands in a slot.
                        if(!semaTypeIsPlaceholder(*s.expr)&&!tyAssignable(want,actual,*s.expr))
                            throw Error(loc(s.line,s.col,"type mismatch assigning variable: "+s.name+": expected "+tyNameFull(want)+", got "+tyNameFull(actual)+" (write an explicit cast to truncate)"));
                    }
                    // v0.23.82-dev [d1lit]: R1 for a global — the same
                    // rule as the local branch, on the per-function map (a
                    // global's track is reset by every check(), so a store
                    // in one function never leaks into another's).
                    auto git=globalPointee.find(s.name);
                    PointeeTrack cur=git==globalPointee.end()?PointeeTrack{}:git->second;
                    globalPointee[s.name]=evalPointeeRhs(cur,*s.expr);
                } else throw Error(loc(s.line,s.col,"assignment to unknown variable: "+s.name));
                return;
            }
            case Stmt::IndexAssign: {
                // v0.23.31-dev: a chain that stops short of the elements
                // (`a[i]` on a two-dimensional array) addresses a row — a ptr
                // — and a store to one is as meaningless as a store to the
                // array itself. Typing the chain proves it first.
                std::string rowWhat;
                if(indexChainIsRow(*s.idx,&rowWhat))
                    throw Error(loc(s.line,s.col,"cannot assign to "+rowWhat+"[i]: it addresses a row, not an element"));
                // v0.23.31-dev: one subscript written on a multi-dimensional
                // array names the same row. The chain form proves it above; a
                // single subscript arrives as itself, so the dimension count
                // answers for it here. A one-dimensional array — one subscript,
                // one dimension — falls through untouched, and a full chain
                // (two or more subscripts) is `indexChainIsRow`'s business:
                // only it can see that the chain stopped short of the
                // elements, which is what `a[i]` on a 2-D array and `a[i][j]`
                // on a 3-D one both do.
                if(rowWhat.empty()&&s.subs<2){
                    const std::vector<uint32_t>* d=arrayDimsOfName(s.name);
                    if(d&&d->size()>1)
                        throw Error(loc(s.line,s.col,"cannot assign to '"+s.name+"'[i]: it addresses a row, not an element"));
                }
                // v0.23.28-dev: the subscript may not be a pointer (an address
                // is not an element number), but the *value* is checked against
                // the element type like any other store. It used to be refused
                // outright whenever it was a ptr, which is what kept `a[0] = p`
                // out of a `ptr[N]` — and what left `i32arr[0] = true` accepted.
                if(annotateExpr(*s.idx)==Ty::Ptr)throw Error(loc(s.line,s.col,"pointer indexing is not supported yet"));
                // v0.23.67-dev: a const array is read-only element by element,
                // not only as a whole — `const a : i32 [ 3 ]` promises every one
                // of its three slots.
                if(isConstName(s.name)&&!s.isArrayInit)throw Error(loc(s.line,s.col,"cannot assign to a const: "+s.name));
                const Binding* b=find(s.name);
                if(b){
                    if(b->len)checkArrayBounds(s.name,*s.idx);
                    else if(b->ty!=Ty::Ptr)throw Error(loc(s.line,s.col,"cannot index non-array variable: "+s.name));
                } else {
                    if(!globalNames.count(s.name))throw Error(loc(s.line,s.col,"assignment to unknown array: "+s.name));
                    if(!arrayGlobals.count(s.name))throw Error(loc(s.line,s.col,"cannot index non-array global: "+s.name));
                    checkArrayBounds(s.name,*s.idx);
                }
                const Ty elem=arrayElemTypeOf(s.name);
                const Ty actual=annotateExpr(*s.expr);
                // v0.23.63-dev: `refuseNarrow=false` — see checkValue. A store
                // through a subscript keeps the element's width; the narrowing
                // rule covers a `let`, an assignment and a `return`.
                checkValue(elem,*s.expr,actual,What{"type mismatch assigning array element of '",s.name,"'"},false);
                if (elem==Ty::Ptr) {
                    // v0.23.82-dev [a1]: the element signature of a local fn
                    // array lives on its Binding (stored by the Let array
                    // branch); a global fn array lives in globalFuncSig; a
                    // static local's storage lives under its mangled global
                    // name. funcSigOf answers the first two; the static
                    // fallback follows Binding.staticGlobal. The fallback
                    // stays here, not in funcSigOf, so the Assign branches
                    // ([y1]/[y2]) do not silently start checking static
                    // fn-pointer scalars as well.
                    const FuncSig* sig=funcSigOf(s.name);
                    if(!sig){
                        if(const Binding* b=find(s.name)){
                            if(!b->staticGlobal.empty()){
                                if(const FuncSig* const* it=globalFuncSig.find(b->staticGlobal))sig=*it;
                            }
                        }
                    }
                    if(sig)checkPtrSig(sig,*s.expr,
                                    What{"type mismatch assigning function pointer array element '",s.name,"'"});
                    // v0.23.82-dev [fv-init] (A): and one order deeper —
                    // the element type's return signature against the
                    // value's R. returnFuncSigOfVar covers the local and
                    // global routes; the static fallback below mirrors
                    // the S-check's, against globalReturnFuncSig.
                    const FuncSig* rsig=returnFuncSigOfVar(s.name);
                    if(!rsig){
                        if(const Binding* b=find(s.name)){
                            if(!b->staticGlobal.empty()){
                                if(const FuncSig* const* it=globalReturnFuncSig.find(b->staticGlobal))rsig=*it;
                            }
                        }
                    }
                    if(rsig)checkReturnPtrSig(rsig,*s.expr,
                                    What{"type mismatch assigning function pointer array element '",s.name,"'"});
                }
                // v0.23.82-dev [d1idx] (A) A1b: the store leaves its
                // pointee track behind on the element it wrote, so a
                // later `*arr[i]` reads what the element actually points
                // at. Only real arrays get a table — a pointer variable
                // indexed as `p[i]` writes through p into an array p
                // merely points at, which no name here identifies. A
                // constant subscript updates one slot (an AddrOf, a
                // pointer variable or a dereference leaves the track
                // evalPointeeRhs computes for it; anything else clears
                // the slot — the element no longer holds an address);
                // a non-constant subscript clears the whole table (the
                // written slot is unknown, so every slot is unknown).
                // The declaration signature is never touched: it lives
                // on the Binding / in the global map, not in this table.
                {
                    int64_t ixv=0;
                    const bool constIdx=constantInteger(*s.idx,ixv);
                    auto updElem=[&](std::map<uint32_t,PointeeTrack>& tbl){
                        if(!constIdx||ixv<0||ixv>0xFFFFFFFFll){ tbl.clear(); return; }
                        const uint32_t ix=(uint32_t)ixv;
                        if(s.expr->k==Expr::AddrOf||s.expr->k==Expr::Var||s.expr->k==Expr::Deref)
                            tbl[ix]=evalPointeeRhs(PointeeTrack{},*s.expr);
                        else
                            tbl.erase(ix);
                    };
                    if(Binding* b=mutableBinding(s.name)){
                        if(b->len>0)updElem(b->elemPointee);
                    } else if(arrayGlobals.count(s.name)){
                        updElem(globalElemPointee[s.name]);
                    }
                }
                return;
            }
            case Stmt::FieldAssign: {
                // v0.23.67-dev: `c.f = v` writes the binding `c` even though
                // the store lands in one field of it, so a const base is
                // refused — the promise is about the binding, not the address.
                if(s.idx->a&&s.idx->a->k==Expr::Var&&isConstName(s.idx->a->name))
                    throw Error(loc(s.line,s.col,"cannot assign to a const: "+s.idx->a->name));
                // v0.23.31-dev: the same row rule an IndexAssign gets — a
                // multi-dimensional array field subscripted once is a row
                // address, not an element to store through.
                std::string rowWhat;
                if(indexChainIsRow(*s.idx,&rowWhat))
                    throw Error(loc(s.line,s.col,"cannot assign to "+rowWhat+"[i]: it addresses a row, not an element"));
                // The target is a Field expression: typeOf both proves the base
                // is a struct or ptr<S> and yields the field's declared type.
                const Ty field=annotateExpr(*s.idx);
                const Ty actual=annotateExpr(*s.expr);
                // v0.23.63-dev: `refuseNarrow=false`, the same two-site
                // exemption as an element store — see checkValue.
                checkValue(field,*s.expr,actual,What{"type mismatch assigning field '",s.idx->name,"'"},false);
                // v0.23.38-dev: `h.onClick = inc;` — a fn-pointer field is
                // stored by signature, which is the difference between a
                // callback table and eight bytes that happen to be an address.
                if(field==Ty::Ptr&&s.idx->k==Expr::Field){
                    const Ty base=typeOf(*s.idx->a);
                    const int sid=structBaseId(base,s.idx->name);
                    if(const StructField* f=structOf(sid).find(s.idx->name)){
                        if(f->isFunc)
                            checkPtrSig(&f->funcSig,*s.expr,What{"type mismatch assigning field '",s.idx->name,"'"});
                        // v0.23.82-dev [fv-init] (A): and one order deeper
                        // — when the field's fn type itself returns a fn,
                        // the assigned value's R has to match the field's
                        // return signature too.
                        if(f->returnIsFunc)
                            checkReturnPtrSig(&f->returnFuncSig,*s.expr,What{"type mismatch assigning field '",s.idx->name,"'"});
                    }
                }
                // v0.23.82-dev [d1idx] (A) A2: the same check for an
                // array element of a fn-pointer field — `h.arr[0] = v`.
                // Classic: unreachable, :3511 refuses fn array fields at
                // declaration, so this arm is dead code there and changes
                // nothing. cn: instance fields exist (registered with
                // their element signature at cnRegisterClassFields), so
                // a `本对象.回调们[0] = 加二` store is refused here — the
                // S check against the field's declared element signature
                // and the R check against its return slot, filled beside
                // the static path's fill.
                if(field==Ty::Ptr&&s.idx->k==Expr::Index&&s.idx->a&&s.idx->a->k==Expr::Field){
                    const Ty base=typeOf(*s.idx->a->a);
                    const StructField* f=structFieldOf(base,s.idx->a->name);
                    if(f&&f->isFunc){
                        checkPtrSig(&f->funcSig,*s.expr,What{"type mismatch assigning field '",s.idx->a->name,"'"});
                        if(f->returnIsFunc)
                            checkReturnPtrSig(&f->returnFuncSig,*s.expr,What{"type mismatch assigning field '",s.idx->a->name,"'"});
                    }
                }
                return;
            }
            case Stmt::DerefAssign: {
                const Ty inner=annotateExpr(*s.idx);
                if(inner!=Ty::Ptr)throw Error(loc(s.line,s.col,"dereference assignment requires a ptr expression"));
                const Ty actual=annotateExpr(*s.expr);
                // v0.23.74-dev (F-11): a typed pointer names the element it
                // stores, so the right-hand side is checked against that
                // element exactly as an IndexAssign or FieldAssign store is.
                // Codegen already derives the same element (exprType +
                // ptrElemType) to choose the store width; Sema used to only
                // annotate, so `*p = true` on a ptr<i64> compiled and wrote 1
                // while `a = true` on the same i64 was refused. An untyped ptr
                // keeps its historical 64-bit store — a ptr value is legal
                // there — so that shape is deliberately left alone.
                if(tyIsPtrToElem(inner))
                    checkValue(ptrElemType(inner),*s.expr,actual,"type mismatch assigning through a pointer",false);
                // v0.23.82-dev [d1]: a dereference store into a fn slot is
                // checked against the signature the pointer's element
                // carries — the same check the other stores already do
                // (Assign [y1]/[y2], FieldAssign, IndexAssign [a1]). The
                // signature comes from funcSigOfExpr, the same unified
                // entry those use. Pointer arithmetic keeps the element
                // type (`*(p + n)` stores through p), so walk down the
                // left spine of Add/Sub to the base pointer first — the
                // sum itself types as an untyped ptr (typeOf drops the
                // stride), so it cannot be the lookup key. Only a typed
                // (strided) pointer is trusted: a plain fn variable, a
                // bare ptr and a fn array all answer an untyped Ptr here,
                // and a ptr<ptr> carries no signature, so checkPtrSig
                // silently passes on all of them, as before.
                const Expr* pe=s.idx.get();
                while((pe->k==Expr::Add||pe->k==Expr::Sub)&&pe->a)pe=pe->a.get();
                FuncSig sig;
                if(funcSigOfExpr(*pe,sig)&&tyIsPtrToElem(typeOf(*pe)))
                    checkPtrSig(&sig,*s.expr,"type mismatch assigning through a pointer");
                // v0.23.82-dev [d1lit]: the same check for a `ptr<ptr>`
                // slot, whose signature no declaration carries — the
                // flow-tracked pointee signature of the base pointer
                // (R1 sets it at let/Assign, R3 and any re-assignment
                // replace it under (A)). Only a Var base can carry a track;
                // a field, an element, a call result or a multi-level
                // deref answers unknown here, as designed.
                // v0.23.82-dev [d1idx] (A) A1b: an Index base carries one
                // too — the per-element track its IndexAssign stores left
                // behind (see pointeeSigOfExpr's Index arm) — so
                // `*arr[0]` is checked against what `arr[0]` actually
                // points at.
                FuncSig tsig;
                if(pointeeSigOfExpr(*pe,tsig))
                    checkPtrSig(&tsig,*s.expr,"type mismatch assigning through a pointer");
                // v0.23.82-dev [d1idx] (A) A1: when the element track
                // says nothing, the array's declared element signature
                // is the best description of the slot `*arr[i]` writes
                // — every element a direct store could have put there
                // was checked against it, so a mismatched write through
                // the element is still a real error. The track above
                // wins when it answers (an element that actually holds
                // a different signature, stored through a dereference,
                // is checked against what it holds, not what it was
                // declared to hold); a variable subscript falls here
                // too, and stays unchecked when the array itself
                // carries no signature (a `ptr<ptr>` array).
                else if(pe->k==Expr::Index){
                    FuncSig dsig;
                    if(funcSigOfExpr(*pe,dsig))
                        checkPtrSig(&dsig,*s.expr,"type mismatch assigning through a pointer");
                }
                // v0.23.82-dev [fv-init] (A): and one order deeper — the
                // value's R against the return signature of the slot the
                // base pointer actually points at, read from the same
                // track the S-check above reads. The declaration is
                // deliberately not consulted: a `ptr<fn(): Cb2>` currently
                // pointing at a `fn(): Cb` slot must be R-checked against
                // Cb, the slot it actually points at, not Cb2, the type
                // it was declared with. When the track is unknown the
                // check is skipped, as at S.
                FuncSig rsig;
                if(pointeeReturnSigOfExpr(*pe,rsig))
                    checkReturnPtrSig(&rsig,*s.expr,"type mismatch assigning through a pointer");
                // v0.23.82-dev [d1idx] (A) A1: the R twin of the
                // declared-signature fallback above — the array's
                // declared element return signature, when the element
                // track says nothing.
                else if(pe->k==Expr::Index){
                    FuncSig drsig;
                    if(returnFuncSigOfExpr(*pe,drsig))
                        checkReturnPtrSig(&drsig,*s.expr,"type mismatch assigning through a pointer");
                }
                // v0.23.82-dev [d1pp]: the two-level check — `**pp = v`
                // writes the fn slot pp's chain ultimately points at, so
                // v is checked against that slot's signature (the chain
                // target's one-level track). Only a Deref base reaches
                // here: `*pp = v` has a Var base and is a pointer store,
                // not a fn store — its write-through below is what the
                // next check sees.
                if(pe->k==Expr::Deref&&pe->a){
                    const Expr* inner=pe->a.get();
                    while((inner->k==Expr::Add||inner->k==Expr::Sub)&&inner->a)inner=inner->a.get();
                    if(inner->k==Expr::Var){
                        FuncSig csig;
                        if(ultimatePointeeSigOfName(inner->name,csig))
                            checkPtrSig(&csig,*s.expr,"type mismatch assigning through a pointer");
                        // v0.23.82-dev [fv-init] (A): and one order deeper
                        // — the chain target's track return slot, the R of
                        // the slot `**pp` writes.
                        FuncSig crsig;
                        if(ultimatePointeeReturnSigOfName(inner->name,crsig))
                            checkReturnPtrSig(&crsig,*s.expr,"type mismatch assigning through a pointer");
                    }
                }
                // v0.23.82-dev [d1pp]: write-through — `*pp = v` rewrites
                // the variable pp points at, so that variable's track is
                // updated by R1 on v (the same rule a direct assignment
                // uses). `**pp = v` writes the fn slot itself, not a
                // variable, so it updates nothing.
                if(pe->k==Expr::Var){
                    if(const PointeeTrack* ht=pointeeTrackOfName(pe->name)){
                        PointeeTrack holder=*ht;
                        if(!holder.pointsAt.empty())updateChainTarget(holder,*s.expr);
                    }
                }
                return;
            }
            case Stmt::Return: {
                // v0.23.68-dev: void vs value return discipline.
                if(retType==Ty::Void){
                    // A void function may only say `return;` — handing it a
                    // value is a type error, the same way `voidFn() = 1;` is.
                    if(s.expr)
                        throw Error(loc(s.line,s.col,"cannot return a value from a void function "+fn));
                    return;
                }
                if(!s.expr)
                    throw Error(loc(s.line,s.col,"a function returning "+std::string(tyName(retType))+" must return a value: "+fn));
                if(s.expr->k==Expr::Var){
                    const Binding* b=find(s.expr->name);
                    if(b&&b->len)
                        throw Error(loc(s.line,s.col,"cannot return a local array (its frame storage does not outlive the call): "+s.expr->name));
                }
                const Ty actual=annotateExpr(*s.expr);
                if(tyIsStruct(retType)||tyIsStruct(actual))
                    checkValue(retType,*s.expr,actual,What{"return type mismatch in function ",fn});
                else if(retBool){
                    if(actual!=Ty::Bool&&!isBoolConstant(*s.expr))
                        throw Error(loc(s.line,s.col,"return type mismatch in function "+fn+": expected bool"));
                } else if((actual==Ty::Ptr)!=retPtr){
                    // v0.23.26-dev: a `-> ptr` function may return the null
                    // constant; that is the ordinary "found nothing" answer.
                    if(!(retPtr&&isNullConstant(*s.expr)))
                        throw Error(loc(s.line,s.col,"return type mismatch in function "+fn));
                } else if(actual==Ty::Bool){
                    throw Error(loc(s.line,s.col,"return type mismatch in function "+fn+": expected i32, got bool"));
                } else {
                    // v0.23.63-dev: the integer return. The branches above
                    // cover a struct, a bool and a ptr, and an integer used to
                    // fall through untouched — so `fn f() -> u8 { let x: i64
                    // = 300; return x; }` compiled and handed back `300 & 0xFF`.
                    // An argument has always been checked by this rule; a
                    // return now is too.
                    checkValue(retType,*s.expr,actual,What{"return type mismatch in function ",fn});
                }
                // v0.23.38-dev: `fn get() -> fn(i32) -> i32 { return inc; }` —
                // the function promised a signature, so what it returns has to
                // carry that one. This is the return-slot side of the same
                // check a fn-pointer variable gets at its initializer.
                if(retIsFunc&&actual==Ty::Ptr)
                    checkPtrSig(&retFuncSig,*s.expr,What{"return type mismatch in function ",fn});
                // v0.23.82-dev [fv-init] (A): and one order deeper — when
                // the function's return type itself returns a fn, the
                // returned value's R has to match the second-order slot
                // (seeded in check() from Function.returnReturnFuncSig).
                if(retIsFunc&&retReturnIsFunc&&actual==Ty::Ptr)
                    checkReturnPtrSig(&retReturnFuncSig,*s.expr,What{"return type mismatch in function ",fn});
                return;
            }
            case Stmt::Expr: {
                // v0.23.39-dev: a discarded call — type-check it exactly as a
                // value expression would (argument count, signature, width),
                // then throw the result away. Only a Call or FieldCall reaches
                // here; the parser guarantees it.
                annotateExpr(*s.expr);
                return;
            }
            case Stmt::If: {
                annotateExpr(*s.expr);checkCondition(*s.expr);
                // v0.23.82-dev [d1pp] (A): each arm is checked from the
                // pre-branch state, then the two end states are joined
                // (optimistic — see joinPointeeTrack) and restored. A
                // missing else arm is the pre-branch state itself, so a
                // chain built in one arm survives the join ([d1pp-else]).
                // Without the snapshot, the then-arm's assignments would
                // leak into the else-arm and poison it ([fp-else]).
                PointeeSnapshot pre=snapshotPointee();
                checkBlock(s.thenBody,true);
                PointeeSnapshot thenSt=snapshotPointee();
                restorePointee(pre);
                checkBlock(s.elseBody,true);
                PointeeSnapshot elseSt=snapshotPointee();
                restorePointee(joinSnapshots(thenSt,elseSt));
                return;
            }
            case Stmt::While: {
                annotateExpr(*s.expr);checkCondition(*s.expr);
                // v0.23.82-dev [d1pp] (A): the body may run zero times, so
                // the state after the loop is the join of the pre-loop
                // state and the post-body state. (No fixed-point
                // iteration: a kept track is exact on the zero-iteration
                // or the one-iteration path, which is all a refusal needs.)
                PointeeSnapshot pre=snapshotPointee();
                ++loopDepth;loopNames.push_back(s.label);checkBlock(s.thenBody,true);loopNames.pop_back();--loopDepth;
                PointeeSnapshot post=snapshotPointee();
                restorePointee(joinSnapshots(pre,post));
                return;
            }
            case Stmt::DoWhile:
                // v0.23.82-dev [d1pp] (A): the body runs at least once, so
                // the post-body state stands — no join with the pre-loop
                // state (a refusal is backed by the one-iteration path).
                ++loopDepth;loopNames.push_back(s.label);checkBlock(s.thenBody,true);loopNames.pop_back();--loopDepth;
                annotateExpr(*s.expr);checkCondition(*s.expr);
                return;
            case Stmt::For: {
                scopes.emplace_back();
                for(const auto& init:s.forInit)checkStmt(init);
                // v0.23.82-dev [d1pp] (A): as While — the body and the
                // step may run zero times, so the state after the loop is
                // the join of the post-init state and the post-body state.
                // The snapshot is taken after the init, inside the loop
                // scope, so the init's lets are in it.
                PointeeSnapshot pre=snapshotPointee();
                annotateExpr(*s.expr);checkCondition(*s.expr);
                ++loopDepth;loopNames.push_back(s.label);checkBlock(s.thenBody,true);loopNames.pop_back();--loopDepth;
                for(const auto& step:s.forStep)checkStmt(step);
                PointeeSnapshot post=snapshotPointee();
                restorePointee(joinSnapshots(pre,post));
                scopes.pop_back();
                return;
            }
            case Stmt::Break:
                if(s.label.empty()){if(loopDepth==0)throw Error(loc(s.line,s.col,"break used outside a loop"));}
                else if(std::find(loopNames.rbegin(),loopNames.rend(),s.label)==loopNames.rend())
                    throw Error(loc(s.line,s.col,"no such loop label: "+s.label));
                return;
            case Stmt::Continue:
                if(s.label.empty()){if(loopDepth==0)throw Error(loc(s.line,s.col,"continue used outside a loop"));}
                else if(std::find(loopNames.rbegin(),loopNames.rend(),s.label)==loopNames.rend())
                    throw Error(loc(s.line,s.col,"no such loop label: "+s.label));
                return;
            // v0.23.49-dev: switch. The subject must be an integer (the
            // comparison chain is an integer comparison); each case value
            // must fold at compile time, fit the subject's width, and be
            // distinct — a repeated label would make the second body
            // unreachable, which is a mistake, not a dialect. Every body is
            // its own scope, so a `let` inside one case cannot be seen by the
            // next (there is no fallthrough to carry it anyway).
            case Stmt::Switch: {
                const Ty subj=annotateExpr(*s.expr);
                if(!tyIsInteger(subj))
                    throw Error(loc(s.expr->line,s.expr->col,"switch subject must be an integer, not "+tyNameFull(subj)));
                std::set<int64_t> seen;
                // v0.23.82-dev [d1pp] (A): every arm is checked from the
                // pre-switch state (the old code checked the default
                // inheriting the last case's state — that leak is fixed
                // here), then all end states are joined. Without a
                // default, the "no case matches" path keeps the pre-switch
                // state, so it joins in too.
                PointeeSnapshot pre=snapshotPointee();
                std::vector<PointeeSnapshot> ends;
                for(size_t i=0;i<s.caseExprs.size();++i){
                    restorePointee(pre);
                    annotateExpr(*s.caseExprs[i]);
                    const Expr& c=*s.caseExprs[i];
                    int64_t v=0;
                    if(!constantInteger(c,v))
                        throw Error(loc(c.line,c.col,"case value must be a compile-time constant"));
                    // v0.23.77-dev (audit A-08): a case label is a constant
                    // expression, so its value is read at the type it names
                    // before the width check. `case 0u - 1u` on a u32 subject is
                    // 4294967295 — the emitted comparison already runs at the
                    // subject's width and matches it — but the i64 fold said -1
                    // and the case was refused as not fitting. A bare literal
                    // keeps the i64 reading, so an out-of-range label such as
                    // `case 4294967296` is still refused.
                    v=foldAtExprType(constExprType(c),subj,v);
                    if(!caseValueFits(subj,v))
                        throw Error(loc(c.line,c.col,"case value does not fit the switch subject type"));
                    if(!seen.insert(v).second)
                        throw Error(loc(c.line,c.col,"duplicate case value "+std::to_string(v)));
                    checkBlock(s.caseBodies[i],true);
                    ends.push_back(snapshotPointee());
                }
                if(s.hasDefault){
                    restorePointee(pre);
                    checkBlock(s.elseBody,true);
                    ends.push_back(snapshotPointee());
                }
                if(ends.empty()){ restorePointee(pre); return; }
                PointeeSnapshot joined=ends[0];
                if(!s.hasDefault)joined=joinSnapshots(pre,joined);
                for(size_t i=1;i<ends.size();++i)joined=joinSnapshots(joined,ends[i]);
                restorePointee(joined);
                return;
            }
        }
        throw Error(loc(s.line,s.col,"unsupported statement"));
    }
    void checkBlock(const std::vector<Stmt>& ss,bool newScope){
        if(newScope)scopes.emplace_back();
        for(const auto& s:ss)checkStmt(s);
        if(newScope)scopes.pop_back();
    }
    // Check one function body. Called once per emitted function, before its
    // Codegen instance is created.
    void check(const Function& f){
        fn=f.name;retPtr=f.returnPtr;retBool=f.returnBool;retType=f.retType;
        // v0.23.38-dev: the function type the body has to return, when it
        // declares one — the return slot's signature, checked at every
        // `return` exactly as a variable's is checked at its initializer.
        retIsFunc=f.returnIsFunc;retFuncSig=f.returnFuncSig;
        // v0.23.82-dev [fv-init] (A): the second-order return slot, so
        // the Return site can R-check beside the S-check above.
        retReturnIsFunc=f.returnReturnIsFunc;retReturnFuncSig=f.returnReturnFuncSig;
        scopes.clear();loopDepth=0;loopNames.clear();
        // v0.23.82-dev [d1lit]: a fresh function starts from unknown
        // global tracks (see globalPointee).
        globalPointee.clear();
        // v0.23.82-dev [d1idx] (A) A1b: the same, for the per-element
        // global tracks beside it.
        globalElemPointee.clear();
        scopes.emplace_back();
        for(size_t i=0;i<f.params.size();++i){
            // v0.23.34-dev: an array parameter (`fn f(a: i64[4])`) is a strided
            // pointer, so the binding carries the element type it strides over.
            // Without it Sema would type `a[i]` as i32 while codegen loads an
            // i64 — the two passes disagreeing about one expression, which is
            // what makes a u8 element compare unsigned in one and signed in
            // the other.
            const Ty pty=i<f.paramTypes.size()?f.paramTypes[i]:Ty::I32;
            // v0.23.35-dev: an array parameter now remembers its extent. The
            // binding carries the per-dimension lengths so sizeof/len can read
            // them; `len` is the total element count (product of the dims).
            static const std::vector<uint32_t> kEmptyDims;
            const std::vector<uint32_t>& pd = i<f.paramDims.size()?f.paramDims[i]:kEmptyDims;
            const uint32_t plen = pd.empty()?0:(uint32_t)dimsProduct(pd);
            scopes.back()[f.params[i]]=Binding{pty, plen, tyIsPtrToElem(pty)?ptrElemType(pty):Ty::I32, pd,
                i<f.paramFuncSig.size()?f.paramFuncSig[i]:FuncSig(), i<f.paramIsFunc.size()&&f.paramIsFunc[i], false, {}, PointeeTrack{},
                i<f.paramReturnIsFunc.size()&&f.paramReturnIsFunc[i], i<f.paramReturnFuncSig.size()?f.paramReturnFuncSig[i]:FuncSig()};
        }
        // v0.23.77-dev: a static local is a global the body refers to by its
        // source name. The binding answers that name while Sema runs;
        // annotateExpr rewrites every reference to the mangled symbol, which is
        // the name Codegen can already resolve (type, width, array shape and
        // load/store form all come from the global path).
        for(const auto& st:f.statics){
            if(scopes.back().count(st.first))
                throw Error("duplicate static local in function "+f.name+": "+st.first);
            Binding b;
            const Ty* gt=globalTypes.find(st.second);
            b.ty=gt?*gt:Ty::I32;
            if(const uint32_t* al=arrayLengths.find(st.second)){b.len=*al;b.elem=b.ty;}
            if(const std::vector<uint32_t>* const* ad=arrayDims.find(st.second))b.dims=**ad;
            b.staticGlobal=st.second;
            scopes.back()[st.first]=b;
        }
        for(const auto& s:f.body)checkStmt(s);
    }
};

} // namespace aster
