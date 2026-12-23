// AArch64 code generation (P1 backend-aarch64): the Codegen class, moved
// verbatim out of src/aster.cpp (no semantic change), plus the small helpers
// it shares with the ELF/linker layer: gatSymbol/gatTlsSymbol,
// comparisonCond, the TLS relocation constants, and DebugVar.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/common.h"
#include "common/ast.h"

namespace aster {

// AArch64 condition code for a comparison: eq, ne, lt, le, gt, ge. The ordered
// comparisons have two spellings — LO/LS/HI/HS compare the operands as unsigned
// values, LT/LE/GT/GE as signed ones (v0.23.2-dev). eq/ne do not care.
inline int comparisonCond(Expr::Kind k,bool unsignedCompare=false){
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
inline std::string gatSymbol(const std::string& n){return "__aster_gat_"+n;}
// v0.23.52-dev: the same slot for a thread-local global in shared-object output.
// P5 device rounds 1-3: the slot is a TLSDESC descriptor pair
// {resolver, arg} (16 bytes), filled by one R_AARCH64_TLSDESC relocation
// referencing the variable's defined STT_TLS dynsym entry -- the form
// NDK clang emits for arm64 (checked against aarch64-linux-android30).
// Two earlier forms failed on the SDK 36 device, both carriers:
// initial-exec (one GOT slot + R_AARCH64_TLS_TPREL64) is refused by
// bionic dlopen outright (a dlopened module has no static-TLS offset;
// bionic allocates no surplus), and traditional global-dynamic
// (DTPMOD64/DTPOFF64 descriptor + __tls_get_addr call, first against
// STN_UNDEF, then against the defined STT_TLS symbol, matching GNU
// ld's trad form) returned a small integer (0x4f) instead of an
// address on device while glibc/qemu dlopen stayed green. TLSDESC is
// bionic's native arm64 model: the loader fills the descriptor with
// its own resolver, so no __tls_get_addr import is involved.
// v0.23.52-dev: it is spelled as a GAT of the TLS symbol, not as a sibling of
// it. A PIC object carries a thread-local under `__aster_tls_<name>`, so the
// slot that names it is the ordinary `__aster_gat_` of that name — which keeps
// the "strip `__aster_gat_`, then strip `__aster_tls_`" rule a link already
// applies intact, and keeps a TLS slot out of the same namespace as a plain
// `__aster_tlsgat_` name would have been ambiguous about.
inline std::string gatTlsSymbol(const std::string& n){return gatSymbol("__aster_tls_"+n);}
// v0.23.51-dev: R_AARCH64_TLSLE_ADD_TPREL_LO12-style fill for thread-local storage.
// The codegen emits `MRS X16,TPIDR_EL0` then a `MOVZ X17,#0; MOVK X17,#0,LSL#16` pair;
// this relocation writes the TLS offset (a link-time constant) into that pair, so the
// access is `ADD X16, X16, X17` = TPIDR_EL0 + offset (local-exec). Declared at namespace
// scope (and before Codegen) so both the codegen and resolveRelocations can see it.
// v0.23.51-dev: an internal (not an ELF-standard) relocation type. The codegen
// emits a `MOVZ/MOVK X17, #0` pair and this relocation fills the thread-local
// offset into both immediates. 1024 is deliberately NOT used: it collides with
// R_AARCH64_COPY and would make readelf mislabel the entry and confuse any
// external consumer. 4096 is safely beyond the AArch64 relocation range.
inline constexpr uint32_t kRelTlsOff=4096;
// P5 device rounds 1-3: the TLSDESC descriptor relocation a shared
// object carries per thread-local. The loader fills the 16-byte
// descriptor with {resolver, arg}; the access sequence calls the
// resolver and adds its answer to TPIDR_EL0. Standard relocation
// type, so readelf names it and an external consumer can read it.
// The trad-GD pair (DTPMOD64 1028 / DTPOFF64 1029) and initial-exec
// TPREL64 (1030) are no longer emitted -- both failed on the bionic
// device (see gatTlsSymbol above). Their constants stay so the object
// reader can refuse TPREL64 in an input object by name and the APK
// verifier can fail a .so that still carries any of the three.
inline constexpr uint32_t kRelTlsDtmod=1028;
inline constexpr uint32_t kRelTlsDtoff=1029;
inline constexpr uint32_t kRelTlsTprel=1030;
inline constexpr uint32_t kRelTlsDesc=1031;
// v0.23.52-dev: the alignment the thread-local block is placed on, and the
// p_align PT_TLS reports. 16 is the value every writer here has used since
// v0.23.51-dev and it is an over-alignment for every type Aster has (the widest
// scalar is 8 bytes), which is the safe direction: a block aligned more
// strictly than its contents needs is still correctly aligned. It is kept at 16
// rather than tightened to the block's real requirement so that the static
// images in the A/B baseline do not shift.
inline constexpr uint64_t kTlsBlockAlign=16;
// v0.23.52-dev: no compile-time cap on a shared object's TLS block. Under
// TLSDESC the loader allocates a dlopen'd module's block dynamically
// per thread, so no static-TLS surplus bounds it; a fixed cap would only
// reject modules that load fine.
// v0.23.32-dev: one entry per parameter and per local slot, collected while a
// function is compiled and carried out to the object's .debug_info. `slot` is
// the whole address: every local is fbreg(slot*8) from the function's frame
// base, and a local array's base slot is the address its name decays to.
struct DebugVar {
    std::string name;
    Ty ty=Ty::I32;                 // the scalar's own type, or an array's element type
    int slot=0;
    bool isParam=false;
    bool isArray=false;
    std::vector<uint32_t> dims;    // outermost first; empty for a scalar
    unsigned line=0;
    // v0.23.84-dev (limits batch 2): the array's byte offset from the frame
    // base, when it differs from slot*8 — a local array that lives in the
    // high region above the historical 8192-byte frame. -1 keeps the old
    // slot*8 rule for every other variable.
    int byteOff=-1;
};
struct Codegen {
    struct Reloc { uint64_t offset; std::string symbol; uint32_t type; };
    std::vector<uint32_t> code;
    std::vector<Reloc> relocations;
    std::string functionName; bool isMain=false; bool currentReturnPtr=false; bool currentReturnBool=false; Ty currentReturnType=Ty::I32;
    const FlatStrMap<size_t>& functionArities;
    const FlatStrMap<char>& globals;
    const FlatStrMap<char>& externFunctions;
    const FlatStrMap<char>& arrayGlobals;
    const FlatStrMap<char>& boolGlobals;              // globals declared `let g: bool`
    const FlatStrMap<uint32_t>& arrayLengths;   // declared lengths of fixed-size global arrays (incl. extern declarations)
    // v0.23.31-dev: the full dimension list of every file-scope array,
    // outermost first. `arrayLengths` answers only the outer length — all a
    // one-dimensional array ever needed — while a subscript on a subscript
    // needs the inner ones too, for both the stride and the bound.
    const FlatStrMap<const std::vector<uint32_t>*>& globalArrayDims;
    // v0.23.51-dev: the names of thread-local globals, so a global address can
    // be emitted as a TPIDR_EL0-relative access instead of a .data/.bss one.
    const FlatStrMap<char>& tlsGlobals;
    bool hasTls=false;
    // @外部变量 data imports in a dynamic PIE (--linux): an
    // external global is addressed through its __aster_gat_
    // GOT slot exactly as in shared-object mode, because a
    // direct ADRP/ADD cannot name another library's variable
    // (and COPY relocations are not processed for PIEs).
    // extVarGat is set only for that shape; every other shape
    // keeps the historical direct addressing byte for byte.
    const FlatStrMap<char>& externalGlobals;
    bool extVarGat=false;
    // v0.23.2-dev (P3.2): declared types. These used to be a pile of booleans
    // (boolGlobals, functionParamPointers, functionParamBools, pointerReturn-
    // Functions, boolReturnFunctions); the maps below carry the same facts plus
    // the new widths. Phase 4 seg A: they used to be value members, copied
    // from compileProgram's per-TU tables once per emitted function
    // (~1.4 ms/file on the greeting template); they are now const references
    // to those tables, like Sema's and like every other table Codegen already
    // holds by reference. The tables outlive every Codegen instance
    // (compileProgram locals), and nothing in Codegen writes to them — every
    // use is a find/count/at read.
    const FlatStrMap<Ty>& globalTypes;          // global name -> type (element type for an array)
    const FlatStrMap<const std::vector<Ty>*>& argTypes; // function name -> parameter types
    const FlatStrMap<Ty>& returnTypes;          // function name -> return type
    // v0.23.37-dev: the signature of every fn-pointer global, so a call
    // through a global callee can be checked and staged like a typed one.
    const FlatStrMap<const FuncSig*>& globalFuncSig;
    // Frame-slot tables (2026-12-16 cold codegen round 3):
    // slots are dense small ints (params then locals, never
    // reused), so a direct-indexed optional array replaces
    // ten std::map<int,...> whose every entry was a red-
    // black node allocation per parameter/local. Sixteen
    // entries ride inline (most functions); larger frames
    // spill to a vector grown to the highest slot. The one
    // non-dense user is highArrayBase, whose token slots
    // start at kHighArraySlotBase -- its vector grows to
    // that index, which only high-array functions pay.
    template<typename T>
    struct SlotTable {
        static constexpr size_t kInline=16;
        std::optional<T> inl[kInline];
        std::vector<std::optional<T>> over;
        size_t n=0;
        std::optional<T>& cell(int slot){
            if((size_t)slot<kInline)return inl[slot];
            if(over.size()<=(size_t)slot)over.resize((size_t)slot+1);
            return over[slot];
        }
        const std::optional<T>* cellIf(int slot) const {
            if(slot<0)return nullptr;
            if((size_t)slot<kInline)return &inl[slot];
            if((size_t)slot>=over.size())return nullptr;
            return &over[slot];
        }
        T& operator[](int slot){
            std::optional<T>& c=cell(slot);
            if(!c){c.emplace();++n;}
            return *c;
        }
        const T* find(int slot) const {
            const std::optional<T>* c=cellIf(slot);
            return (c&&*c)?&**c:nullptr;
        }
        size_t count(int slot) const {return find(slot)?1:0;}
        const T& at(int slot) const {return *find(slot);}
        size_t size() const {return n;}
    };
    SlotTable<Ty> slotTypes;                              // frame slot -> declared type
    // v0.23.37-dev: a fn-pointer local/parameter carries its signature beside
    // the storage type Ty::Ptr, keyed by its frame slot; slotIsFunc marks which
    // slots those are (a plain ptr slot is absent from both).
    SlotTable<FuncSig> slotFuncSig;
    SlotTable<bool> slotIsFunc;
    SlotTable<Ty> slotElemTypes;                       // frame slot -> element type of a local array
    bool shared=false;
    // 信号回调备用栈: compileProgram sets this when signal
    // registration is reachable from the entry (the ten-file
    // library lowering defines the registration primitive
    // whether or not the program registers, so presence
    // alone must not grow the clone_thread trampoline of a
    // thread program that never registers), or when the
    // build-t driver forces it for the coroutine runtime TU
    // from the main TU's reachability (lx_spawn lives there,
    // the registration primitive does not).
    bool sigAltstackTrampoline=false;
    bool injectInit=false;
    std::string initSymbol;
    int callDepth=0;
    // v0.23.83-dev (limits batch 1): the call-argument scratch grid used to be
    // one fixed 256-byte slot per nesting level (4160 + callDepth*256), which
    // is what capped a call's staging at 256 bytes — 32 eight-byte arguments
    // and no more. The grid is claimed dynamically now: each staging sequence
    // takes the bytes its arguments need, nested claims stack above it, and
    // the claim is released when the sequence is done. The discipline is
    // strictly LIFO (a nested claim always releases before its outer one),
    // so one top pointer is the whole allocator. The ceiling is the aggregate
    // tail (kDstScratchBase): the grid must never reach the struct scratch
    // that lives above it. Codegen is built fresh per function, so the top
    // resets with it, like callDepth and scratchHigh.
    // The 256-byte floor is deliberate, not a leftover: a call that stages
    // 256 bytes or fewer claims exactly one old slot, so every program the
    // old compiler accepted still emits byte for byte what it emitted — the
    // struct-checks byte-identity baseline does not move. Only a call the old
    // compiler refused (more than 256 bytes of staging) claims more, and
    // only nested calls inside such a call ever sit at a new base.
    uint32_t scratchTop=4160;
    static constexpr uint32_t kScratchCeiling=8024;   // kDstScratchBase
    uint32_t claimScratch(uint32_t bytes){
        bytes=(bytes+7u)&~7u;
        if(bytes<256u)bytes=256u;
        const uint32_t base=scratchTop;
        scratchTop+=bytes;
        if(scratchTop>kScratchCeiling)
            throw Error("call arguments need more scratch space than the frame provides ("+std::to_string(scratchTop)+" bytes)");
        return base;
    }
    void releaseScratch(uint32_t base){ scratchTop=base; }
    mutable unsigned typeDepth=0;
    // v0.23.77-dev (audit A-11): memoised operand types. Every operator asks
    // exprType for both operands twice — once in the void check above the type
    // switch and once inside its own arm — so a left-deep chain of n operators
    // cost 2^n type computations: `1+1+...+1` with 20 terms ran 11,010,020 of
    // them (200 ms), 30 terms never finished, and a 3000-term chain died of
    // stack exhaustion under ASAN. The answer depends only on the node, and AST
    // nodes are stable for the whole codegen pass, so the second visit reads it
    // from here. Pure memoisation: no decision changes.
    // Direct-mapped inline memo (round 3): the unordered_map
    // allocated a node per expression node visited. Sixty-
    // four slots, pointer-hash indexed, collisions simply
    // recompute -- exprTypeUncached is pure, so eviction
    // changes no answer.
    struct ExprTypeCell { const Expr* key=nullptr; Ty ty=Ty::I32; };
    mutable ExprTypeCell exprTypeCache[64];
    unsigned genDepth=0;
    // --bounds-check: emit a run-time range test before every dynamic index
    // into a fixed-size array. Off by default, so an ordinary build emits the
    // same bytes it always did.
    bool boundsCheck=false;
    // -g / --debug-line: record, at every statement boundary, the instruction
    // index it starts at together with the source line it came from. Off by
    // default, so an ordinary build collects nothing and emits the bytes it
    // always did. The rows are turned into a DWARF .debug_line table at emit
    // time; they never influence instruction selection.
    bool emitLineInfo=false;
    struct LineRow { uint32_t ins; uint32_t line; };
    std::vector<LineRow> lineRows;
    // v0.23.32-dev: the same gate, and the same reason — only a -g build pays
    // for the names and types, and they never influence instruction selection.
    std::vector<DebugVar> debugVars;
    // Hash signature tables, like Sema's (see sema.h); tables
    // with no reader here (extern globals, pointer/bool-return
    // sets, per-parameter flag maps) are not passed.
    Codegen(std::string name,const FlatStrMap<size_t>& arities,const FlatStrMap<char>& globalNames,
            const FlatStrMap<char>& externalFunctions,
            const FlatStrMap<char>& arrayNames,
            const FlatStrMap<char>& boolGlobalNames,
            const FlatStrMap<uint32_t>& arrayLengthMap,
            const FlatStrMap<const std::vector<uint32_t>*>& arrayDimsMap,
            const FlatStrMap<Ty>& globalTypeMap,
            const FlatStrMap<const std::vector<Ty>*>& argTypeMap,
            const FlatStrMap<Ty>& returnTypeMap,
            const FlatStrMap<const FuncSig*>& globalFuncSigMap,
            const FlatStrMap<char>& tlsGlobalNames,
            const FlatStrMap<char>& externalGlobalNames,bool externalVarGat,
            bool sharedObject,bool injectInitCall,std::string initSym,bool runtimeBoundsCheck=false,bool debugLine=false,bool compactFrames=false)
        :functionName(std::move(name)),isMain(functionName=="main"&&!sharedObject),functionArities(arities),globals(globalNames),
         externFunctions(externalFunctions),arrayGlobals(arrayNames),boolGlobals(boolGlobalNames),
         arrayLengths(arrayLengthMap),
         globalArrayDims(arrayDimsMap),tlsGlobals(tlsGlobalNames),hasTls(!tlsGlobalNames.empty()),
         externalGlobals(externalGlobalNames),extVarGat(externalVarGat),
         globalTypes(globalTypeMap),argTypes(argTypeMap),returnTypes(returnTypeMap),globalFuncSig(globalFuncSigMap),
         shared(sharedObject),
         injectInit(injectInitCall),initSymbol(std::move(initSym)),boundsCheck(runtimeBoundsCheck),emitLineInfo(debugLine),compact(compactFrames) {}
    struct Scope {
        // Bindings in declaration order, names viewed into
        // the AST (params/locals outlive the pass). Lookup
        // scans newest-first, so a repeated parameter name
        // resolves to its last binding -- the overwrite
        // the old std::map gave. A scope past 64 bindings
        // grows a hash index so a huge generated function
        // stays near-linear; bind keeps it current.
        std::vector<std::pair<std::string_view,int>> entries;
        std::unordered_map<std::string_view,int> index;
        bool indexed=false;
        void bind(std::string_view name,int slot){
            entries.emplace_back(name,slot);
            if(indexed)index[name]=slot;
            else if(entries.size()>64){
                indexed=true;
                index.reserve(entries.size()*2);
                for(const auto& e:entries)index[e.first]=e.second;
            }
        }
        int findSlot(std::string_view name) const {
            if(indexed){
                auto it=index.find(name);
                return it==index.end()?-1:it->second;
            }
            for(auto it=entries.rbegin();it!=entries.rend();++it)
                if(it->first==name)return it->second;
            return -1;
        }
        size_t count(std::string_view name) const {
            return findSlot(name)>=0?1:0;
        }
    };
    std::vector<Scope> scopes;
    SlotTable<bool> pointerSlots;
    SlotTable<bool> boolSlots;              // frame slots holding a bool (stored as a 4-byte i32 0/1)
    SlotTable<uint32_t> localArrayLength;   // frame slot -> element count for local i32[N] arrays
    // v0.23.84-dev (limits batch 2): the high-array area. A local array
    // that does not fit the low slots (0..3999) is laid out above the
    // historical 8192-byte frame instead — its bytes start at 8192 +
    // highArrayBytes and the frame grows past 8192 to cover them (see the
    // frame computation at the end of run()). highArrayBase maps the
    // array's slot to that byte offset; arrayBaseOff answers it for every
    // site that materializes the array's base, and is slot*8 for a low
    // array, so every low array emits exactly what it always did. A high
    // array's slot is a token, not storage: it comes from a range above
    // kMaxLocals (kHighArraySlotBase) so it never collides with a low slot
    // and never trips the low-slot accounting, while any site that
    // accidentally treated it as a storage slot would fail loudly on the
    // loadVar range check instead of addressing the wrong bytes.
    uint32_t highArrayBytes=0;
    SlotTable<uint32_t> highArrayBase;
    static constexpr int kHighArraySlotBase=10000;
    uint32_t arrayBaseOff(int slot) const {
        const uint32_t* it=highArrayBase.find(slot);
        return it?*it:(uint32_t)slot*8;
    }
    // v0.23.31-dev: frame slot -> the local array's dimension list. A
    // one-dimensional array's list has one entry, equal to the length above;
    // a two-dimensional one's first entry is the outer length (which is what
    // the length above carries) and the rest are what a second subscript
    // needs. Only multi-dimensional arrays are ever looked up here — the
    // one-dimensional paths read the length and stop.
    SlotTable<std::vector<uint32_t>> slotDims;
    // v0.23.36-dev: frame slot -> total element count of an ARRAY PARAMETER.
    // Deliberately NOT localArrayLength: gen(Var) keys off localArrayLength.count(slot)
    // to decide whether a bare `a` is the array's own address (local) or the caller's
    // pointer value (parameter, which decays). Putting a parameter here would make `a`
    // resolve to the frame slot instead of the array the caller passed — a silent
    // semantic break. This map is consulted only by the bounds-check sites.
    SlotTable<uint32_t> paramArrayLength;
    int nextSlot=0, nextTemp=0;
    // continue sites are patched after the body: a while loop sends them back
    // to the condition, a for loop to its step (see Stmt::For).
    // v0.23.49-dev: `name` is the loop's label when it has one (`outer: while
    // ...`); empty for the unlabeled form, which is every loop the language
    // had before labels.
    struct LoopContext { size_t start; std::vector<size_t> breaks; std::vector<size_t> continues; std::string name; };
    std::vector<LoopContext> loops;
    static constexpr int kMaxLocals=500;
    static constexpr int kMaxTemps=16;
    // v0.23.61-dev: sixteen eight-byte caller-save slots, 4032..4159. They sit
    // between the variable slots (0..3999) and the argument scratch area
    // (4160..), so an i64 or a pointer parked across a call keeps all 64 bits.
    static constexpr uint32_t kSpillBase=4032;
    static uint32_t spillOffset(int r){ return kSpillBase+uint32_t(r)*8u; }
    // R_AARCH64_ADR_PREL_PG_HI21 / R_AARCH64_ADD_ABS_LO12_NC / R_AARCH64_CALL26
    static constexpr uint32_t kRelAdrp=275, kRelAddLo=277, kRelCall26=283;
    // x16 (IP0) is reserved for global-address materialization; expression temporaries use w0-w15.
    static constexpr int kGlobalBase=16;

    void emit(uint32_t x){code.push_back(x);}
    int temp(){if(nextTemp>=kMaxTemps)throw Error("expression too complex: temporary register limit exceeded");return nextTemp++;}
    void releaseTemp(int r){
        if(r!=nextTemp-1)throw Error("internal compiler error: temporary registers released out of order");
        --nextTemp;
    }
    int lookup(std::string_view name) const {
        for(auto it=scopes.rbegin();it!=scopes.rend();++it){
            const int found=it->findSlot(name);
            if(found>=0)return found;
        }
        return -1;
    }
    static uint32_t loadLocal(int reg,int slot){
        if(slot<0||slot>=2048)throw Error("internal compiler error: invalid frame slot");
        return 0xb94003e0u|(uint32_t(slot)<<10)|uint32_t(reg); // LDR Wt, [SP, #slot*4]
    }
    static uint32_t storeLocal(int reg,int slot){
        if(slot<0||slot>=2048)throw Error("internal compiler error: invalid frame slot");
        return 0xb90003e0u|(uint32_t(slot)<<10)|uint32_t(reg); // STR Wt, [SP, #slot*4]
    }
    static uint32_t loadVar32(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0xb94003e0u|(uint32_t(slot*2)<<10)|uint32_t(reg); // LDR Wt, [SP, #slot*8]
    }
    static uint32_t storeVar32(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0xb90003e0u|(uint32_t(slot*2)<<10)|uint32_t(reg); // STR Wt, [SP, #slot*8]
    }
    static uint32_t loadVar64(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0xf94003e0u|(uint32_t(slot)<<10)|uint32_t(reg); // LDR Xt, [SP, #slot*8]
    }
    static uint32_t storeVar64(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0xf90003e0u|(uint32_t(slot)<<10)|uint32_t(reg); // STR Xt, [SP, #slot*8]
    }
    // Narrow and wide load/store forms (v0.23.2-dev). LDRB/LDRH zero-extend a
    // 1-/2-byte memory value into a W register; STRB/STRH write the low 1/2
    // bytes. The 64-bit forms are the ones pointers already used.
    //
    // The unsigned immediate is scaled by the access size on every form except
    // the byte ones: LDRB/STRB take an unscaled byte offset, but LDRH/STRH
    // encode bytes/2, and the 32-/64-bit forms bytes/4 and bytes/8. Getting a
    // scale wrong silently moves the access to a neighbouring slot, so the
    // scaling is written out at each site (all four verified against GAS).
    static uint32_t loadVar8(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0x394003e0u|(uint32_t(slot*8)<<10)|uint32_t(reg); // LDRB Wt, [SP, #slot*8]
    }
    static uint32_t loadVar16(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0x794003e0u|(uint32_t(slot*4)<<10)|uint32_t(reg); // LDRH Wt, [SP, #slot*8] (imm = bytes/2)
    }
    static uint32_t storeVar8(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0x390003e0u|(uint32_t(slot*8)<<10)|uint32_t(reg); // STRB Wt, [SP, #slot*8]
    }
    static uint32_t storeVar16(int reg,int slot){
        if(slot<0||slot>=kMaxLocals)throw Error("internal compiler error: invalid variable slot");
        return 0x790003e0u|(uint32_t(slot*4)<<10)|uint32_t(reg); // STRH Wt, [SP, #slot*8] (imm = bytes/2)
    }
    // One entry point per access, chosen by the declared type of the slot or
    // global: every new width is handled here and nowhere else.
    static uint32_t loadVarT(int reg,int slot,Ty t){
        // v0.23.77-dev: a float slot is read into the FP bank — the integer bank's
        // LDR X would read a register the float never wrote.
        if(t==Ty::F32)return 0xbd4003e0u|(uint32_t(slot*2)<<10)|uint32_t(reg);   // LDR St, [SP, #slot*8] (imm = bytes/4)
        // v0.23.77-dev (audit): the imm12 field of LDR/STR D is already scaled
        // by 8, so the field is the slot number itself. slot*8 scaled twice:
        // slot 3 landed at byte 192, and slot 8 shared its address with the
        // double in slot 1 - a later local could overwrite a double.
        if(t==Ty::F64)return 0xfd4003e0u|(uint32_t(slot)<<10)|uint32_t(reg);   // LDR Dt, [SP, #slot*8]
        if(tyIs64(t))return loadVar64(reg,slot);
        if(t==Ty::I8)return 0x39c003e0u|(uint32_t(slot*8)<<10)|uint32_t(reg);   // LDRSB Wt, [SP, #slot*8]
        if(t==Ty::I16)return 0x79c003e0u|(uint32_t(slot*4)<<10)|uint32_t(reg); // LDRSH Wt, [SP, #slot*8]
        if(t==Ty::U8||t==Ty::Char)return loadVar8(reg,slot);
        if(t==Ty::U16)return loadVar16(reg,slot);
        return loadVar32(reg,slot);
    }
    static uint32_t storeVarT(int reg,int slot,Ty t){
        if(t==Ty::F32)return 0xbd0003e0u|(uint32_t(slot*2)<<10)|uint32_t(reg);   // STR St, [SP, #slot*8] (imm = bytes/4)
        if(t==Ty::F64)return 0xfd0003e0u|(uint32_t(slot)<<10)|uint32_t(reg);   // STR Dt, [SP, #slot*8]
        if(tyIs64(t))return storeVar64(reg,slot);
        if(t==Ty::I8||t==Ty::U8||t==Ty::Char)return storeVar8(reg,slot);
        if(t==Ty::I16||t==Ty::U16)return storeVar16(reg,slot);
        return storeVar32(reg,slot);
    }
    // The declared type of a frame slot (a parameter, a local, or — for a local
    // array — the ptr that is its frame address).
    Ty slotType(int slot) const {
        const Ty* it=slotTypes.find(slot);
        return it?*it:Ty::I32;
    }
    // The element type of an indexable name: a local T[N], a fixed-size global,
    // a pointer slot's element, or i32 for `p[i]` on an untyped ptr (the
    // existing one-i32-stride behaviour).
    Ty elementTypeOf(std::string_view name) const {
        const int slot=lookup(name);
        if(slot>=0){
            const Ty* it=slotElemTypes.find(slot);
            if(it)return *it;
            // v0.23.34-dev: a ptr<S> indexes at sizeof(S), the same stride
            // emitElemAddr gives it, so `p[1].a` on a ptr<V3> reads the field
            // of the second V3 and not of the i32 four bytes in.
            const Ty st=slotType(slot);
            if(tyIsPtrToStruct(st))return Ty::ofStruct(st.sid);
            return Ty::I32;
        }
        const Ty* it=globalTypes.find(name);
        return it?*it:Ty::I32;
    }
    // v0.23.29-dev: `arrayFieldOf` (a free function just above structFieldOf)
    // tells a struct array field element access `s.xs[i]` apart from a plain
    // scalar/struct field access and from a named-array Index (whose base is
    // the index expression, never a Field). It is defined outside this class
    // because both Sema and Codegen need it.
    Ty globalTypeOf(std::string_view name) const {
        const Ty* it=globalTypes.find(name);
        return it?*it:Ty::I32;
    }
    Ty returnTypeOf(std::string_view name) const {
        const Ty* it=returnTypes.find(name);
        return it?*it:Ty::I32;
    }
    // up through the scope stack, so shadowing picks the innermost declaration)
    // or a fixed-size global. Returns 0 when the name is not a known array.
    uint32_t arrayLengthOf(std::string_view name) const {
        const int slot=lookup(name);
        if(slot>=0){const uint32_t* it=localArrayLength.find(slot);return it?*it:0;}
        const uint32_t* length=arrayLengths.find(name);
        return length?*length:0;
    }
    // Reject constant out-of-bounds indexes before code generation. The
    // length-taking overload is the one the field-array sites call; the
    // name-taking overload looks the length up for a named array.
    void checkArrayBounds(uint32_t length,const Expr& index){
        if(!length)return;
        int64_t value=0;if(!foldedIndex(index,value))return;
        if(value<0||static_cast<uint64_t>(value)>=length)
            throw Error(loc(index.line,index.col,"array index out of bounds: index "+std::to_string(value)+", length "+std::to_string(length)));
    }
    // v0.23.31-dev: the dimension list of a named array — a local's frame
    // slots or a global's declaration — or null when the name is not a
    // fixed-length array (a scalar, a ptr), which is every shape its callers
    // have already refused with a message of their own.
    const std::vector<uint32_t>* arrayDimsOf(std::string_view name) const {
        const int slot=lookup(name);
        if(slot>=0){
            return slotDims.find(slot);
        }
        const std::vector<uint32_t>* const* it=globalArrayDims.find(name);
        return it?*it:nullptr;
    }
    // v0.23.31-dev: what a subscript chain says about the array it starts
    // from — the twin of Sema's indexChainOf, so codegen's answers cannot
    // drift from the ones the type pass verified. `a[i][j]` parses as an
    // Index whose left side is itself an Index (the name rides on the
    // innermost node), so the level of a node is the number of subscripts
    // below it: the base's own subscript is level 0, and `dims[level]` is
    // the bound it is checked against.
    struct IndexChain {
        const std::vector<uint32_t>* dims=nullptr;
        Ty elem=Ty::I32;
        unsigned level=0;
    };
    bool indexChainOf(const Expr& e,IndexChain& out) const {
        const Expr* n=&e;
        unsigned level=0;
        while(n->k==Expr::Index&&n->name.empty()&&n->a->k==Expr::Index){n=n->a.get();++level;}
        if(n->k!=Expr::Index)return false;
        if(!n->name.empty()){
            const std::vector<uint32_t>* d=arrayDimsOf(n->name);
            if(!d)return false;
            out.dims=d;out.elem=elementTypeOf(n->name);out.level=level;return true;
        }
        if(n->a->k!=Expr::Field)return false;
        const StructField* f=arrayFieldOf(exprType(*n->a->a),*n->a);
        if(!f||f->dims.empty())return false;
        out.dims=&f->dims;out.elem=f->ty;out.level=level;return true;
    }
    // v0.23.31-dev: the name a subscript chain starts from — the array's, or
    // for a struct array field the field's — which is what the innermost node
    // carries. Only for diagnostics that spell the target out.
    std::string chainBaseName(const Expr& e) const {
        const Expr* n=&e;
        while(n->k==Expr::Index&&n->name.empty()&&n->a->k==Expr::Index)n=n->a.get();
        if(n->k!=Expr::Index)return "";
        return n->name.empty()?n->a->name:n->name;
    }
    void checkArrayBounds(std::string_view name,const Expr& index){
        checkArrayBounds(arrayLengthOf(name),index);
    }
    // Run-time range test for an index whose value is not a compile-time
    // constant. One unsigned comparison covers both halves of the range: a
    // negative index is a huge unsigned value, so `CMP widx, #len` followed by
    // `B.LO` (unsigned <) skips the trap for index < 0 and index >= len alike.
    //
    //   CMP widx, #len        ; SUBS WZR, widx, #len — flags only
    //   B.LO  skip            ; unsigned < len: in range, jump over the trap
    //   BRK #1                ; out of range: SIGTRAP
    // skip:
    //
    // The branch must jump *over* the BRK, not to it: the trap sits on the
    // fall-through path, so branching to it would trap on every index.
    // Constant indexes are skipped: checkArrayBounds already proved them in
    // range, so turning the flag on never changes the bytes of a program that
    // only ever indexes with literals.
    void emitBoundsCheck(uint32_t length,const Expr& index,int idxReg){
        if(!boundsCheck)return;
        if(!length)return;                       // pointer index or an array of unknown extent
        int64_t folded=0;
        if(constantInteger(index,folded))return; // compile-time check already covers it
        if(length>0xfffu){
            // CMP's immediate form carries 12 bits; longer arrays are still
            // checked by materializing the length into a register. This used
            // to refuse the whole build, which made --bounds-check unusable
            // for the globals the language already allows up to 1<<20.
            const int lenReg=temp();
            emitMov64(lenReg,(uint64_t)length);
            emit(0x6b00001fu|(uint32_t(lenReg)<<16)|(uint32_t(idxReg)<<5)); // CMP Widx, Wlen
            releaseTemp(lenReg);
        } else emit(cmpImm(idxReg,length));
        size_t at=code.size();emit(0);
        emit(brk(1));
        patchCond(at,3,(int)code.size());        // 3 = LO/CC: unsigned < length, skip the trap
    }
    void emitBoundsCheck(std::string_view name,const Expr& index,int idxReg){
        emitBoundsCheck(arrayLengthOf(name),index,idxReg);
    }
    // The type of an expression, from the declared types of the slots, globals
    // and signatures in scope. v0.23.2-dev folds the old `exprIsPtr` and
    // `exprIsBool` questions into this one function: "is it a pointer?" is
    // `t == Ptr`, "is it a bool?" is `t == Bool`, and "which instruction
    // width?" falls out of the same answer. One definition means the three
    // questions can never disagree.
    // v0.23.68-dev: a void expression — the result of calling a void function —
    // has no value and must not be used as one. These are exactly the operators
    // that demand a value on their operand(s); a void operand is a misuse. The
    // void check lives at the single type-resolution chokepoint every consumer
    // (codegen, the semantic pass, the condition checker) passes through, so a
    // void result can never reach codegen and be silently miscompiled.
    static bool isVoidUsingOp(Expr::Kind k){
        switch(k){
            case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div:
            case Expr::Mod: case Expr::Neg: case Expr::Shl: case Expr::Shr:
            case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor: case Expr::BitNot:
            case Expr::Eq: case Expr::Ne: case Expr::Lt: case Expr::Le:
            case Expr::Gt: case Expr::Ge: case Expr::And: case Expr::Or:
            case Expr::Not:
                return true;
            default: return false;
        }
    }
    Ty exprType(const Expr& e) const {
        ExprTypeCell& cell=exprTypeCache[
            (reinterpret_cast<uintptr_t>(&e)>>4)&63];
        if(cell.key==&e)return cell.ty;
        const Ty t=exprTypeUncached(e);
        cell.key=&e;
        cell.ty=t;
        return t;
    }
    Ty exprTypeUncached(const Expr& e) const {
        RecursionGuard depthGuard(typeDepth,g_maxLoweringDepth,"expression type");
        // v0.23.68-dev: refuse to use a void result as a value. The recursive
        // exprType calls resolve each operand type (a void call resolves to
        // Ty::Void), and the message points at the operator. This lives before
        // the type switch so it runs for every operator that demands a value.
        if(isVoidUsingOp(e.k)){
            if(e.a&&exprType(*e.a)==Ty::Void)
                throw Error(loc(e.line,e.col,"a void value cannot be used in an expression"));
            if(e.b&&exprType(*e.b)==Ty::Void)
                throw Error(loc(e.line,e.col,"a void value cannot be used in an expression"));
        }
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
            case Expr::Embed: return Ty::Ptr;    // @embed is likewise the address of its bytes
            case Expr::SizeOf: case Expr::Len: return Ty::I32;   // v0.23.35-dev: a folded compile-time i32 constant
            // v0.23.48-dev: a cast answers its target type — the one the
            // program wrote down. Sema's typeOf answers the same thing, which
            // is what keeps the two passes from disagreeing about a width.
            case Expr::Cast: return e.ty;
            case Expr::Var: {
                const int slot=lookup(e.name);
                if(slot>=0){
                    if(localArrayLength.count(slot))return Ty::Ptr;   // decays to its frame address
                    return slotType(slot);
                }
                if(arrayGlobals.count(e.name))return Ty::Ptr;         // likewise for a global array
                if(const Ty* gt=globalTypes.find(e.name))return *gt;
                // A non-extern function name in a non-call position is its address (ptr).
                if(functionArities.count(e.name)&&!externFunctions.count(e.name))return Ty::Ptr;
                return Ty::I32;
            }
            case Expr::Call: return callType(e);
            // v0.23.38-dev: `h.onClick(x)` answers its field's return type,
            // the same way a call through a typed fn-pointer variable does.
            case Expr::FieldCall: return fieldCallType(e);
            case Expr::Index: {
                // v0.23.31-dev: a subscript on a subscript — `a[i][j]`,
                // `s.xs[i][j]` — answers a row address (a ptr) or the element
                // type, exactly as sema's Index case decides from the same
                // dimension list. One function answering "which dimension
                // does this subscript address?" keeps the two passes from
                // disagreeing about what a chain denotes.
                IndexChain ch;
                if(indexChainOf(e,ch))
                    return ch.level+1<ch.dims->size()?Ty::Ptr:ch.elem;
                // v0.23.29-dev: a struct array field element's type is the
                // field's element type. A `[` after a non-array field is
                // rejected here so it never reaches code generation.
                if(e.a->k==Expr::Field){
                    const StructField* af=arrayFieldOf(exprType(*e.a->a),*e.a);
                    if(af)return af->ty;
                    throw Error("cannot index non-array field: "+e.a->name);
                }
                // v0.23.34-dev: a typed pointer to array elements — `p[i]` is
                // the element, scaled at the element's real width.
                {
                    const Ty at=exprType(*e.a);
                    if(tyIsPtrToElem(at))return ptrElemType(at);
                }
                if(exprType(*e.a)==Ty::Ptr)throw Error("pointer indexing is not supported yet");
                return elementTypeOf(e.name);
            }
            case Expr::Deref: {
                // *(p) reads the pointee's declared width: a ptr<S> is the
                // struct itself, a strided pointer is its element, and only an
                // untyped ptr keeps the historical i32 (v0.23.61-dev).
                const Ty inner=exprType(*e.a);
                if(tyIsPtrToStruct(inner))return Ty::ofStruct(inner.sid);
                if(tyIsPtrToElem(inner))return ptrElemType(inner);
                return Ty::I32;
            }
            case Expr::Field: {
                const Ty base=exprType(*e.a);
                const StructField* f=structFieldOf(base,e.name);
                return f?f->ty:Ty::I32;              // an unknown field: reported where it is used
            }
            case Expr::AddrOf: {
                const Ty inner=exprType(*e.a);
                if(tyIsStruct(inner))return Ty::ptrTo(inner.sid);
                // v0.23.34-dev: the address of a whole array is a pointer to
                // its first element, at the element's real width (no longer
                // restricted to 4-byte elements).
                if(e.a->k==Expr::Var&&arrayLengthOf(e.a->name)>0)
                    return tyPtrToElem(elementTypeOf(e.a->name));
                // v0.23.58-dev: the address of any other lvalue — a scalar,
                // bool, or typed pointer — is a pointer to that value;
                // tyPtrToElem carries the element type so it strides at its
                // real width (i64/u8/u16/ptr/bool), not the old untyped i32.
                return tyPtrToElem(inner);
            }
            case Expr::StructLit: {
                auto it=g_structIndex.find(e.name);
                return it==g_structIndex.end()?Ty::I32:Ty::ofStruct(it->second);
            }
            case Expr::Neg: {
                const Ty a=exprType(*e.a);
                if(a==Ty::Ptr)throw Error("pointer arithmetic is not supported yet");
                // v0.23.77-dev: a negated float stays in its own family, so a
                // cast around it sees a float source rather than defaulting to i32.
                if(tyIsFloat(a))return a;
                return tyIsInteger(a)?a:Ty::I32;
            }
            case Expr::Add: {
                const Ty a=exprType(*e.a),b=exprType(*e.b);
                if(a==Ty::Ptr&&b==Ty::Ptr)throw Error(loc(e.line,e.col,"invalid pointer arithmetic: ptr + ptr is not supported"));
                if(a==Ty::Ptr||b==Ty::Ptr){
                    // P5a (#7): mirror Sema -- only ptr + i32 / i32 + ptr,
                    // result keeps the pointer operand's full type.
                    const Ty off=a==Ty::Ptr?b:a;
                    if(!tyIsPtrOffset(off))
                        throw Error(loc(e.line,e.col,"invalid pointer arithmetic: expected ptr + i32 (byte offset), got offset of type "+tyNameFull(off)));
                    return ptrArithResult(a==Ty::Ptr?a:b);
                }
                return promoteInt(a,b);
            }
            case Expr::Sub: {
                const Ty a=exprType(*e.a),b=exprType(*e.b);
                if(a==Ty::Ptr&&b==Ty::Ptr){
                    // v0.23.57-dev: pointer difference — the signed element
                    // count between two pointers into the same array. Both must
                    // stride over the same element type (an untyped `ptr` strides
                    // over i32, matching `p[i]`), or the gap is meaningless.
                    const Ty ea=ptrStrideType(a),eb=ptrStrideType(b);
                    if(!(ea.k==eb.k&&ea.sid==eb.sid))
                        throw Error(loc(e.line,e.col,"pointer difference requires two pointers to the same element type"));
                    return Ty::I32;
                }
                if(a==Ty::Ptr&&b!=Ty::Ptr){
                    // P5a (#7): mirror Sema -- only ptr - i32 (byte offset).
                    if(!tyIsPtrOffset(b))
                        throw Error(loc(e.line,e.col,"invalid pointer arithmetic: expected ptr - i32 (byte offset), got offset of type "+tyNameFull(b)));
                    return ptrArithResult(a);
                }
                if(a==Ty::Ptr||b==Ty::Ptr)throw Error(loc(e.line,e.col,"invalid pointer arithmetic: expected ptr - i32"));
                return promoteInt(a,b);
            }
            case Expr::Mul: case Expr::Div: {
                const Ty a=exprType(*e.a),b=exprType(*e.b);
                // Scaling an address is meaningless, but earlier releases
                // accepted it and produced an i32; keep that shape rather than
                // adding a rejection a working program might trip over.
                if(a==Ty::Ptr||b==Ty::Ptr)return Ty::I32;
                return promoteInt(a,b);
            }
            // v0.23.17-dev (round 1). `%` follows Mul/Div (integer promotion,
            // UDIV when the promoted result is unsigned). A shift takes the left operand's type and
            // ignores the right's — the count is not part of the value type,
            // which is also what makes `u8 << 24` a u8. The bitwise operators
            // promote like the arithmetic ones. `~` keeps its operand's type.
            case Expr::Mod: {
                const Ty a=exprType(*e.a),b=exprType(*e.b);
                if(a==Ty::Ptr||b==Ty::Ptr)return Ty::I32;   // Sema rejects this; keep the old shape here
                return promoteInt(a,b);
            }
            case Expr::Shl: case Expr::Shr: return exprType(*e.a);
            case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:
                return promoteInt(exprType(*e.a),exprType(*e.b));
            case Expr::BitNot: return exprType(*e.a);
            case Expr::Cond: return exprType(*e.b);   // Sema has already required both arms to agree
            default: return Ty::Bool;   // comparisons and && / || / !
        }
    }
    // The type a call yields. The byte-memory intrinsics are i32 in and i32 out
    // except load_ptr, which yields an address; everything else comes from the
    // function's declared return type. An indirect call (v0.23.24-dev) — the
    // callee is a ptr variable, so there is no declaration to read — answers
    // i32, exactly like the undeclared-name fallthrough below, which is where
    // it lands: no signature exists, so none is consulted.
    Ty callType(const Expr& e) const {
        // v0.23.82-dev [c10]: a call on a call's result answers the
        // signature Sema stamped on it — there is no name to look up, and
        // the stamp is the only place the signature lives. A node without
        // a stamp falls through to the name lookup below, as before.
        if(e.hasCallSig)return e.callSig.ret;
        // A user-defined function of this name shadows the intrinsic — a
        // program that defined its own `load_ptr` before the intrinsic
        // existed must keep compiling, and "user code wins" is the only rule
        // that guarantees it. Same guard in checkCall and gen below.
        if(e.name=="load_ptr"&&!functionArities.count(e.name))return Ty::Ptr;
        // v0.23.41-dev: the heap intrinsics answer an address, the only calls
        // besides load_ptr that do. Codegen's exprType reads the answer here,
        // so without this a `let heap: ptr = mmap(...)` declaration is typed
        // i32 and refused as a mismatch — Sema's checkCall answers Ptr, and
        // the two passes must not disagree about what a call yields.
        if((e.name=="mmap"||e.name=="brk"||e.name=="__aster_cn_t_mmap")&&!functionArities.count(e.name))return Ty::Ptr;
        // The quadword intrinsics are i64 in and i64 out (v0.23.23-dev). The
        // halfword pair answers i32 in and i32 out, exactly like the byte
        // pair, and therefore shares the fallthrough below.
        if((e.name=="load_i64"||e.name=="store_i64"||e.name=="atomic_load_i64"||e.name=="atomic_store_i64")&&!functionArities.count(e.name))return Ty::I64;
        // v0.23.37-dev: a call through a typed fn-pointer answers its declared
        // return type; a bare ptr still falls through to the i32 default.
        if(!functionArities.count(e.name)){
            if(const FuncSig* fs=funcSigOf(e.name))return fs->ret;
        }
        if(!functionArities.count(e.name))return Ty::I32;  // undeclared: reported when the call is emitted
        return returnTypeOf(e.name);
    }
    // v0.23.38-dev: what `h.onClick(x)` answers — the return type of the
    // field's declared signature, and nothing else. There is no name here to
    // look up or to be shadowed by, which is the whole reason a call through a
    // field is its own expression kind. Sema has already refused a field with
    // no function type, so the fallthrough is unreachable in a program that
    // compiles.
    Ty fieldCallType(const Expr& e) const {
        const FuncSig* fs=fieldSigOf(e);
        return fs?fs->ret:Ty::I32;
    }
    // v0.23.38-dev: the declared signature of the field a FieldCall reads, or
    // null when the field has no function type. One answer, read by both the
    // type question above and the emission below, so the two cannot disagree
    // about what `h.onClick(x)` is.
    const FuncSig* fieldSigOf(const Expr& e) const {
        const Expr& target=*e.a;
        if (target.k==Expr::Index) {
            if (!target.name.empty()) {
                const FuncSig* const* global=globalFuncSig.find(target.name);
                if (global) return *global;
            }
            if (target.a && target.a->k==Expr::Field) {
                const Ty base=exprType(*target.a->a);
                const StructField* f=structFieldOf(base,target.a->name);
                if (f&&f->isFunc) return &f->funcSig;
            }
            return nullptr;
        }
        if (target.k!=Expr::Field) return nullptr;
        const Ty base=exprType(*target.a);
        const StructField* f=structFieldOf(base,target.name);
        return (f&&f->isFunc)?&f->funcSig:nullptr;
    }
    // v0.23.24-dev: does this name denote a ptr variable an indirect call can
    // branch through? A local or a global *scalar* of type ptr — never an
    // array (its name is its address, and branching to data is not a thing),
    // never a narrower or composite type. The same three-question resolution
    // Sema's checkCall performs; gen repeats it because codegen emits what it
    // verified itself, never what another pass promised.
    bool indirectCallee(std::string_view name) const {
        // v0.23.82-dev: a static local lives in a mangled global, so the
        // source name must be resolved before the slot/global lookup — the
        // same rename Assign/IndexAssign already go through (resolveName).
        const std::string_view rn=resolveName(name);
        const int slot=lookup(rn);
        if(slot>=0)return !localArrayLength.count(slot)&&slotType(slot)==Ty::Ptr;
        return globals.count(rn)&&!arrayGlobals.count(rn)&&globalTypeOf(rn)==Ty::Ptr;
    }
    // v0.23.37-dev: the signature of a fn-pointer name, or null for a bare ptr
    // (which keeps the legacy untyped indirect-call behaviour). Mirrors Sema's
    // resolver: a local/parameter reads slotFuncSig by its frame slot; a global
    // reads globalFuncSig by name.
    const FuncSig* funcSigOf(std::string_view name) const {
        // v0.23.82-dev: same static-local rename as indirectCallee — without
        // it callType answers i32 for a static fn scalar and the TypedIR
        // guard aborts any non-i32 use of the call (see [dc64]).
        const std::string_view rn=resolveName(name);
        const int slot=lookup(rn);
        if(slot>=0){
            const bool* it=slotIsFunc.find(slot);
            if(it&&*it)return slotFuncSig.find(slot);
            return nullptr;
        }
        const FuncSig* const* it=globalFuncSig.find(rn);
        return it?*it:nullptr;
    }
    bool exprIsPtr(const Expr& e) const { return exprType(e)==Ty::Ptr; }
    bool exprIsBool(const Expr& e) const { return exprType(e)==Ty::Bool; }
    // A bool slot may also be initialized from the literal 0 or 1 (there is no
    // other way to spell a bool constant); any other constant is rejected.
    bool isBoolConstant(const Expr& e) const {
        int64_t v=0;
        return constantInteger(e,v)&&(v==0||v==1);
    }
    // CSET Wd, <cond>: materializes 1 when cond holds, 0 otherwise. The hardware
    // evaluates the condition-select family as (cond ? Wn : Wm+1), so the assembler
    // stores cond^1. Rn = Rm = WZR (31) spans bits 9-5, so the low three bits
    // (0xe0) belong to the base word — dropping them would materialize the
    // result from whatever register 24 happens to hold instead of zero.
    static uint32_t csetBool(int reg,int cond){return 0x1a9f07e0u|(uint32_t(cond^1)<<12)|uint32_t(reg);}
    // CMP Wn, #0 — SUBS with Rd = WZR so the subtraction is discarded and only
    // the flags survive. Rd is bits 4-0: leaving it at 0 encodes
    // `subs w0, Wn, #0`, which silently overwrites w0 (a live expression
    // temporary) with Wn's value. The bug was invisible in the && / || shape
    // because the clobbered value is immediately recomputed, but it is wrong:
    // `cmp w1, #0` is what the comment always claimed.
    static uint32_t cmpZero(int reg){return 0x71000000u|(uint32_t(reg)<<5)|31u;}
    // CMP Xn, #0 — the 64-bit spelling (sf = 1), for an i64 condition tested
    // against zero. Same discard-the-result shape as cmpZero; a separate
    // helper so the 32-bit encoding keeps its own home and its own guard.
    static uint32_t cmpZeroX(int reg){return 0xf1000000u|(uint32_t(reg)<<5)|31u;}
    // CMP Wn, #imm — same encoding with a 12-bit immediate.
    static uint32_t cmpImm(int reg,uint32_t imm){return 0x71000000u|((imm&0xfffu)<<10)|(uint32_t(reg)<<5)|31u;}
    // Size2 (2026-12-16): a zero literal stored to a slot rides
    // the zero register (str wzr/xzr) instead of materializing
    // mov x0,#0 first (228 sites on the template). Integer and
    // ptr stores only: Rt=31 in the FP bank is s31/d31, not
    // zero, so float slots keep the materialized path.
    static bool isZeroLiteral(const Expr& e){
        return e.k==Expr::Num&&!e.isFloat&&e.n==0;
    }
    // A literal's magnitude and sign, for immediate encodings.
    static bool literalMagnitude(const Expr& e,uint64_t& mag,bool& neg){
        const Expr* p=&e;neg=false;
        if(p->k==Expr::Neg){neg=true;p=p->a.get();}
        if(!p||p->k!=Expr::Num||p->isFloat||p->boolLit)return false;
        mag=p->n;
        if(neg&&mag==0)neg=false;
        return true;
    }
    // imm12 optionally shifted left 12 (ADD/SUB/CMP immediate).
    static bool imm12Shifted(uint64_t mag,uint32_t& imm,uint32_t& shift){
        if(mag<=0xfffu){imm=(uint32_t)mag;shift=0;return true;}
        if(!(mag&0xfffu)&&(mag>>12)<=0xfffu){
            imm=(uint32_t)(mag>>12);shift=1;return true;
        }
        return false;
    }
    // Size2 (2026-12-16): a comparison against a small integer
    // literal encodes the literal in the CMP immediate instead
    // of materializing it into a temporary (mov x1,#imm ; cmp
    // x0,x1 was x132 on the template). CMP/CMN immediate forms
    // (ARM ARM C4.2): SUBS/ADDS with Rd=ZR, imm12 optionally
    // shifted left 12. A negative literal -k compares as
    // CMN #k, which sets identical flags (a-(-k) == a+k).
    // Returns false when the right side is not a literal that
    // fits, leaving the caller on the register form. The
    // literal has no side effects, so generating the left side
    // first keeps evaluation order.
    bool emitCmpLiteral(int a,const Expr& rhs,bool wide){
        const Expr* p=&rhs; bool neg=false;
        if(p->k==Expr::Neg){neg=true;p=p->a.get();}
        if(!p||p->k!=Expr::Num||p->isFloat||p->boolLit)return false;
        uint64_t mag=p->n;
        if(neg&&mag==0)neg=false;
        // At narrow width the register form would hold the low
        // 32 bits; only a magnitude that is exact there (and
        // sign-exact for a negative) may ride the immediate.
        if(!wide&&mag>0x7fffffffull&&!(neg&&mag==0x80000000ull))
            return false;
        uint32_t shift=0;
        if(mag>0xfffu){
            if(mag&0xfffu||(mag>>12)>0xfffu)return false;
            mag>>=12;shift=1;
        }
        // SUBS (CMP) sf<<31 | 0x71000000; ADDS (CMN) 0x31000000.
        uint32_t base=(wide?0x80000000u:0u)|(neg?0x31000000u:0x71000000u);
        emit(base|(shift<<22)|(uint32_t(mag)<<10)|
             (uint32_t(a&0x1f)<<5)|31u);
        return true;
    }
    // BRK #imm: #1 (not the #0 a debugger plants) marks an Aster bounds trap.
    // Linux turns it into SIGTRAP, which a plain run under qemu reports as a
    // deterministic exit status instead of silent memory corruption.
    static uint32_t brk(uint32_t imm){return 0xd4200000u|((imm&0xffffu)<<5);}
    static uint32_t movInt(int reg,uint32_t value){return 0x52800000u|((value&0xffffu)<<5)|uint32_t(reg);}
    // MOVZ/MOVK into an X register: a 64-bit constant takes up to four 16-bit
    // pieces, each MOVK shifting its piece into place (hw = 1/2/3 for bits
    // 16-31, 32-47 and 48-63). A literal in Aster source is at most 0xffffffff,
    // so in practice two instructions suffice; the rest are there so the
    // helper is correct for any value a folded expression can produce.
    // Materialize a full 64-bit literal with MOVZ (low 16 bits) + MOVK (the
    // three higher 16-bit chunks). The MOVK base MUST be the hw=0 (lsl #0)
    // form 0xf2800000: the hw shift lives in bits [22:21], so adding
    // (1<<21)/(2<<21)/(3<<21) yields lsl #16/#32/#48. The earlier 0xf2a00000
    // base had hw=1 (lsl #16) baked in, which pushed every chunk one shift too
    // far — the v>>32 chunk landed at lsl #48 and corrupted every i64 literal
    // wider than 32 bits (verified against aarch64 GAS: 0xf2800020/0xf2a00020/
    // 0xf2c00020/0xf2e00020 for lsl #0/#16/#32/#48).
    void emitMov64(int reg,uint64_t v){
        emit(0xd2800000u|((v&0xffffu)<<5)|uint32_t(reg));                      // MOVZ Xd, #imm16
        if(v>>16)emit(0xf2800000u|(1u<<21)|(((v>>16)&0xffffu)<<5)|uint32_t(reg));
        if(v>>32)emit(0xf2800000u|(2u<<21)|(((v>>32)&0xffffu)<<5)|uint32_t(reg));
        if(v>>48)emit(0xf2800000u|(3u<<21)|(((v>>48)&0xffffu)<<5)|uint32_t(reg));
    }
    // -----------------------------------------------------------------------
    // v0.23.18-dev (round 2): the width rules that make i64 arithmetic agree
    // with C. All three grow out of one fact — a literal's static type is
    // always I32 ("a literal takes on the type its context asks for"), so its
    // *value* and its *consumer* each have to be consulted separately.
    //
    // (1) A constant operand whose value does not fit in 32 bits forces the
    //     operation to 64 bits: C types such a constant as long, whatever the
    //     consumer does with the result. `-900000000000` reaches the parser
    //     as Neg(Num), so the sign is peeled off before the magnitude is
    //     tested — and -2147483648, which does fit, must not trip it.
    static bool constExceedsI32(const Expr& e){
        const Expr* p=&e; bool neg=false;
        if(p->k==Expr::Neg){ neg=true; p=p->a.get(); }
        if(!p||p->k!=Expr::Num)return false;
        // v0.23.75-dev (audit A-06): a literal with the `u` suffix is a u32 by
        // declaration, not a wide constant. Its value is past 2^31 by
        // construction, so the magnitude test below would force every
        // operation that touches it to 64 bits and defeat the 32-bit wrap the
        // type promises: `4294967295u * 2u` came out 8589934590 instead of
        // 4294967294, and `4294967295u * 2u == 4294967294u` answered false.
        // The suffix is what makes the width explicit, so it wins here; an
        // unsuffixed literal keeps the C rule (long long), and `ul` / `l`
        // already widen through tyIs64.
        if(p->suffix==Expr::LSU)return false;
        return neg ? (p->n>0x80000000ull) : (p->n>0x7fffffffull);
    }
    // (2) Widening an operand is the operand's own job, never the consumer's.
    //     Generating an expression with want=I64 already leaves a full 64-bit
    //     value in its register: a literal materializes at full width
    //     (emitMov64), an i32 local/field/element/dereference sign-extends on
    //     load, a call result is sign-extended on return, `-x` uses the 64-bit
    //     SUB form, and a nested arithmetic operation ran at 64 bits because
    //     rule (3) includes tyIs64(want). A consumer that sign-extends again
    //     after the fact is therefore wrong twice over: it truncates every
    //     wide sub-expression (which is how `-9223372036854775807-1` on the
    //     right of `==` came back unequal to the same expression on the left)
    //     and it corrupts a literal that was materialized full width. The
    //     comparison paths did exempt a bare literal from this the day the
    //     exemption was written; round 2 removes the extension instead, so the
    //     exemption no longer has to guess which operands are constants.
    // v0.23.77-dev: does this expression contain a call? A double temporary
    // cannot be spilled across a call yet (the integer spill bank would save an
    // x register the double never wrote), so a float operation evaluates the
    // side with the call first and holds nothing live across it. An expression
    // that calls on both sides is refused rather than left wrong.
    static bool exprHasCall(const Expr& e){
        if(e.k==Expr::Call||e.k==Expr::FieldCall)return true;
        if(e.a&&exprHasCall(*e.a))return true;
        if(e.b&&exprHasCall(*e.b))return true;
        if(e.k==Expr::Index&&e.a&&exprHasCall(*e.a))return true;
        for(const auto& x:e.args)if(x&&exprHasCall(*x))return true;
        return false;
    }
    // (3) An operation runs at 64 bits when the context asks for i64, when
    //     either operand is i64, or when a constant operand does not fit in
    //     32 bits. Deriving it from `want` alone dropped the high word of an
    //     i64 operand whenever the result was consumed as i32 — which is how
    //     `return x % 7` came back as 1 for x = 4294967297.
    static bool wideOp(Ty want,Ty ta,Ty tb,const Expr& a,const Expr& b){
        return tyIs64(want)||tyIs64(ta)||tyIs64(tb)||constExceedsI32(a)||constExceedsI32(b);
    }
    // Load/store between a register and the global whose address sits in x16.
    static uint32_t loadGlobalT(int reg,Ty t){
        if(t==Ty::F32) return 0xbd400000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);              // LDR St, [X16]
        if(t==Ty::F64) return 0xfd400000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);              // LDR Dt, [X16]
        if(t==Ty::I8) return 0x39c00000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);               // LDRSB Wt, [X16]
        if(t==Ty::I16)return 0x79c00000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);               // LDRSH Wt, [X16]
        if(t==Ty::U8||t==Ty::Char) return 0x39400000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);   // LDRB Wt, [X16]
        if(t==Ty::U16)return 0x79400000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);   // LDRH Wt, [X16]
        if(tyIs64(t)) return 0xf9400000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);   // LDR  Xt, [X16]
        return loadGlobal(reg);
    }
    static uint32_t storeGlobalT(int reg,Ty t){
        if(t==Ty::F32) return 0xbd000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);              // STR St, [X16]
        if(t==Ty::F64) return 0xfd000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);              // STR Dt, [X16]
        if(t==Ty::I8||t==Ty::U8||t==Ty::Char) return 0x39000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg); // STRB Wt, [X16]
        if(t==Ty::I16||t==Ty::U16)return 0x79000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);   // STRH Wt, [X16]
        if(tyIs64(t)) return 0xf9000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);   // STR  Xt, [X16]
        return storeGlobal(reg);
    }
    // Same choice for an arbitrary byte offset from SP (argument scratch slots
    // and array elements), where the offset is not on the slot grid.
    static uint32_t loadStackT(int reg,uint32_t off,Ty t){
        if(t==Ty::F32)return 0xbd4003e0u|((off/4)<<10)|uint32_t(reg);   // LDR St, [SP, #off]
        if(t==Ty::F64)return 0xfd4003e0u|((off/8)<<10)|uint32_t(reg);   // LDR Dt, [SP, #off]
        if(tyIs64(t))return 0xf94003e0u|((off/8)<<10)|uint32_t(reg);
        if(t==Ty::I8)return 0x39c003e0u|(off<<10)|uint32_t(reg);       // LDRSB Wt, [SP, #off]
        if(t==Ty::I16)return 0x79c003e0u|((off/2)<<10)|uint32_t(reg);  // LDRSH Wt, [SP, #off]
        if(t==Ty::U8||t==Ty::Char) return 0x394003e0u|(off<<10)|uint32_t(reg);
        if(t==Ty::U16)return 0x794003e0u|((off/2)<<10)|uint32_t(reg);
        return 0xb94003e0u|((off/4)<<10)|uint32_t(reg);
    }
    static uint32_t storeStackT(int reg,uint32_t off,Ty t){
        if(t==Ty::F32)return 0xbd0003e0u|((off/4)<<10)|uint32_t(reg);   // STR St, [SP, #off]
        if(t==Ty::F64)return 0xfd0003e0u|((off/8)<<10)|uint32_t(reg);   // STR Dt, [SP, #off]
        if(tyIs64(t))return 0xf90003e0u|((off/8)<<10)|uint32_t(reg);
        if(t==Ty::I8||t==Ty::U8||t==Ty::Char) return 0x390003e0u|(off<<10)|uint32_t(reg);
        if(t==Ty::I16||t==Ty::U16)return 0x790003e0u|((off/2)<<10)|uint32_t(reg);
        return 0xb90003e0u|((off/4)<<10)|uint32_t(reg);
    }
    // ----------------------------------------------------------------------
    // The AArch64 unsigned immediate offset is width-scaled, so its RANGE is
    // different for every width: LDRB/STRB carry the byte offset UNSCALED in
    // 12 bits (0..4095), LDRH/STRH scale by 2 (0..8190, even offsets only),
    // LDR/STR W by 4 (0..16380, 4-byte aligned) and LDR/STR X by 8 (0..32760,
    // 8-byte aligned). An offset past the range is not rejected and does not
    // simply wrap onto a neighbouring byte: bit 12 of an unscaled byte offset
    // lands on bit 22 of the instruction, which is exactly the bit separating
    // STRB (0x39000000) from LDRB (0x39400000) — so storeStackT(v, 4160, U8)
    // emitted a *load* at offset 64.
    //
    // Every call argument is staged in the scratch area, which starts at
    // 4160 — past 4095 — so this was not a corner case: the caller stored a
    // u8 argument by loading it, and handed the callee whatever the
    // uninitialized stack held. `fn g(a: u8) -> u8 { return a; }` called as
    // g(200) returned 0, and had never returned anything else — a u8
    // parameter had not worked since it was introduced in v0.23.2-dev,
    // while u8 locals, globals, array elements and struct fields (all at small
    // offsets) were correct, which is what made it look like an ABI problem.
    //
    // u16 survived only by arithmetic: 4160/2 == 2080 fits, and even the
    // deepest grid byte (below 8024) is 4008 after the shift. Struct field
    // offsets are checked where they are encoded (emitStructAddr reaches them
    // through a base register past 4095; emitStructStore does the same for a
    // literal), so a field past the range is addressed, not mis-encoded.
    // ----------------------------------------------------------------------
    static bool stackOffFits(uint32_t off,Ty t){
        if(t==Ty::I8||t==Ty::U8||t==Ty::Char) return off<=4095u;          // unscaled 12 bits
        if(t==Ty::I16||t==Ty::U16)return off<=8190u&&(off&1u)==0u;        // imm12 << 1
        if(t==Ty::F32)return off<=16380u&&(off&3u)==0u;      // imm12 << 2
        if(t==Ty::F64)return off<=32760u&&(off&7u)==0u;      // imm12 << 3, same as a qword
        if(tyIs64(t)) return off<=32760u&&(off&7u)==0u;      // imm12 << 3
        return off<=16380u&&(off&3u)==0u;                    // imm12 << 2
    }
    // Load/store at [SP + off], falling back to a base register when the
    // offset does not fit the width's immediate range. x16 is the global base
    // and is clobbered freely between accesses — except when it is itself the
    // destination, in which case x17 (the struct-address scratch) carries the
    // address instead. That is a convenience on the load side (x16 would hold
    // the address only until the next instruction consumed it) but load-bearing
    // on the store side, where staging through x16 would overwrite the value
    // about to be stored. A fitting offset takes the encoding it always did,
    // so no pre-existing output changes by a byte.
    void noteScratch(uint32_t off,Ty t){
        if(!recordingScratch)return;
        if(!stackOffFits(off,t)){scratchFixable=false;return;}
        scratchFixes.push_back({code.size(),off,scratchStride(t)});
        const uint32_t end=off+tySize(t);
        if(end>scratchHigh)scratchHigh=end;
    }
    void loadStackOff(int reg,uint32_t off,Ty t){
        if(recordingScratch)noteScratch(off,t);
        if(stackOffFits(off,t)){emit(loadStackT(reg,off,t));return;}
        if(reg==kGlobalBase){emitAddOff(17,31,off);emit(loadAtT(reg,17,0,t));return;}
        emitAddOff(kGlobalBase,31,off);emit(loadGlobalT(reg,t));
    }
    void storeStackOff(int reg,uint32_t off,Ty t){
        if(recordingScratch)noteScratch(off,t);
        if(stackOffFits(off,t)){emit(storeStackT(reg,off,t));return;}
        if(reg==kGlobalBase){emitAddOff(17,31,off);emit(storeAtT(reg,17,0,t));return;}
        emitAddOff(kGlobalBase,31,off);emit(storeGlobalT(reg,t));
    }
    // Park/restore every live temporary at full width. The slot area is
    // eight-byte spaced, so a pointer or i64 that stays live across a call
    // keeps its upper half (v0.23.61-dev).
    void spillTemps(int live){
        for(int r=0;r<live;++r)storeStackOff(r,spillOffset(r),Ty::I64);
    }
    void restoreTemps(int live){
        for(int r=0;r<live;++r)loadStackOff(r,spillOffset(r),Ty::I64);
    }
    // An incoming stack argument (the 9th and later): its 8-byte slot is
    // addressed through X16 (X16 = SP + 8192) and the load width follows the
    // declared parameter type. i32/ptr keep the exact forms they used before
    // the v0.23.2 type lattice, so every pre-existing example is unchanged.
    static uint32_t loadIncomingArgT(uint32_t off,Ty t){
        if(tyIs64(t))return 0xf9400210u|((off/8)<<10);          // LDR  X16, [X16, #off]
        if(t==Ty::F32)return 0xbd400210u|((off/4)<<10);         // LDR  S16, [X16, #off]
        if(t==Ty::F64)return 0xfd400210u|((off/8)<<10);         // LDR  D16, [X16, #off]
        if(t==Ty::I8)return 0x39c00000u|(off<<10)|0x210u;        // LDRSB W16, [X16, #off]
        if(t==Ty::I16)return 0x79c00000u|((off/2)<<10)|0x210u;  // LDRSH W16, [X16, #off]
        if(t==Ty::U8||t==Ty::Char) return 0x39400000u|(off<<10)|0x210u;      // LDRB W16, [X16, #off]
        if(t==Ty::U16)return 0x79400000u|((off/2)<<10)|0x210u;  // LDRH W16, [X16, #off]
        return 0xb9400210u|((off/4)<<10);                       // LDR  W16, [X16, #off]
    }
    // ADRP x16, symbol ; ADD x16, x16, :lo12:symbol
    // In shared-object mode the symbol is the global's GOT-style address slot: the ADRP/ADD pair
    // targets the slot and one extra LDR X16, [X16] loads the load-time address the dynamic loader
    // stored there through the slot's R_AARCH64_RELATIVE relocation.
    void emitGlobalAddress(std::string_view name){
        // v0.23.51-dev: thread-local storage, local-exec model. The variable
        // lives at TPIDR_EL0 + offset, where the offset is a link-time constant
        // the linker fills into the MOVZ/MOVK pair below (kRelTlsOff). TPIDR_EL0
        // itself is pointed at the image's thread-local block by main's entry
        // stub, so this is a self-contained per-thread access with no GOT.
        if(tlsGlobals.count(name)){
            // P5 device rounds 1-3: shared objects use TLSDESC, bionic's
            // native arm64 model (initial-exec is refused by dlopen and
            // trad global-dynamic returned a small integer on device;
            // see gatTlsSymbol). The sequence is the one NDK clang
            // emits, with the descriptor address formed by ADRP+ADD so
            // the existing lo12 relocation applies: load the resolver
            // from the descriptor, call it with the descriptor address
            // in X0, add its TP-relative answer to TPIDR_EL0. The
            // resolver's contract preserves every register except X0
            // and the flags, but X1 is loaded here and the slow path
            // is a real call into the loader, so every live temporary
            // is parked first exactly as for a call — the integer bank
            // in the usual spill area, the FP bank (a float temporary
            // shares its index) in a claimed grid slot above any call
            // staging already in flight — and restored after. LR needs
            // no extra save: the prologue already parks X30 for every
            // non-main function, and main never runs shared.
            // The dynamic PIE shape (extVarGat, build-t --linux)
            // takes the same TLSDESC path: the interpreter owns
            // TPIDR_EL0 and the TLS layout (its TCB size is not
            // ours to guess), so local-exec offsets cannot name
            // either our own thread-locals or an imported one
            // (@外部变量 线程局部=真, e.g. errno). The linker
            // materializes a descriptor per thread-local —
            // defined STT_TLS for our own block, undefined
            // STT_TLS for an import — exactly as the .so writer
            // does. Static shapes keep local-exec below.
            if(shared||extVarGat){
                usesCallScratch=true;
                const bool outerRec=recordingScratch;recordingScratch=true;
                const int live=nextTemp;
                spillTemps(live);
                const uint32_t fpBase=claimScratch(128u);
                for(int r=0;r<live;++r)storeStackOff(r,fpBase+uint32_t(r)*8u,Ty::F64);
                size_t adrp=code.size();emit(0x90000000u);   // ADRP X0, descriptor
                relocations.push_back({uint64_t(adrp)*4,gatTlsSymbol(std::string(name)),kRelAdrp});
                size_t add=code.size();emit(0x91000000u);    // ADD  X0, X0, #:lo12:descriptor
                relocations.push_back({uint64_t(add)*4,gatTlsSymbol(std::string(name)),kRelAddLo});
                emit(0xf9400001u);                            // LDR  X1, [X0]  (resolver)
                emit(0xd63f0020u);                            // BLR  X1
                emit(0xd53bd050u);                            // MRS  X16, TPIDR_EL0
                emit(0x8b000210u);                            // ADD  X16, X16, X0
                for(int r=0;r<live;++r)loadStackOff(r,fpBase+uint32_t(r)*8u,Ty::F64);
                restoreTemps(live);
                releaseScratch(fpBase);
                recordingScratch=outerRec;
                return;
            }
            emit(0xd53bd050u);                                // MRS X16, TPIDR_EL0
            const size_t mz=code.size(); emit(0xd2800011u);    // MOVZ X17, #0
            emit(0xf2a00011u);                                // MOVK X17, #0, LSL #16
            emit(0x8b110210u);                                // ADD X16, X16, X17
            relocations.push_back({uint64_t(mz)*4,"__aster_tls_"+std::string(name),kRelTlsOff});
            return;
        }
        const bool viaGat=shared||(extVarGat&&externalGlobals.count(name));
        const std::string target=viaGat?gatSymbol(std::string(name)):std::string(name);
        size_t adrp=code.size();emit(0x90000000u|(uint32_t(kGlobalBase)));relocations.push_back({uint64_t(adrp)*4,target,kRelAdrp});
        size_t add=code.size();emit(0x91000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(kGlobalBase));relocations.push_back({uint64_t(add)*4,target,kRelAddLo});
        if(viaGat)emit(0xf9400210u); // LDR X16, [X16]
    }
    // Size2 (2026-12-16): materialize a global address directly
    // into the destination temporary instead of x16 + MOV (339
    // MOVs on the template .text). The ADRP/ADD/LDR triple keeps
    // its shape with Rd=Rn=dest; the linker's GOT relaxation
    // accepts any register in that shape. TLS keeps the x16
    // route (its resolver sequence ends in x16) plus the MOV.
    int emitGlobalAddressTo(std::string_view name){
        if(tlsGlobals.count(name)){
            emitGlobalAddress(name);
            int d=temp();emit(0xaa1003e0u|uint32_t(d));return d;
        }
        int d=temp();
        const bool viaGat=shared||(extVarGat&&externalGlobals.count(name));
        const std::string target=viaGat?gatSymbol(std::string(name)):std::string(name);
        size_t adrp=code.size();emit(0x90000000u|uint32_t(d));relocations.push_back({uint64_t(adrp)*4,target,kRelAdrp});
        size_t add=code.size();emit(0x91000000u|(uint32_t(d)<<5)|uint32_t(d));relocations.push_back({uint64_t(add)*4,target,kRelAddLo});
        if(viaGat)emit(0xf9400000u|(uint32_t(d)<<5)|uint32_t(d)); // LDR Xd, [Xd]
        return d;
    }
    static uint32_t loadGlobal(int reg){return 0xb9400000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);} // LDR Wt, [X16]
    static uint32_t storeGlobal(int reg){return 0xb9000000u|(uint32_t(kGlobalBase)<<5)|uint32_t(reg);} // STR Wt, [X16]
    // Emit `e` and return the temporary register holding it.
    //
    // `want` is the type the caller is going to store the result into. It only
    // steers arithmetic: a literal and every 32-bit value already sit in a W
    // register whose upper half is zero, so the same materialization works for
    // both widths, but `i32 * i32` stored into an i64 slot has to be a 64-bit
    // multiply or the product wraps at 2^32. Comparisons ignore it — they
    // materialize a bool.
    // v0.23.40-dev: emit a raw Linux AArch64 system call (SVC #0, x8 = num) with
    // zero libc dependency — the same mechanism `write` uses. `args` are the
    // call's argument expressions in x0..xn order, `tys` their declared types
    // (I32 or Ptr). Every live temporary is parked in the frame first, the
    // arguments are generated and staged through the scratch grid exactly like a
    // call's argument sequence, loaded into x0..xn, x8 is set to the syscall
    // number, and the i32 result is read from w0. A system call preserves every
    // register but x0, so only the argument staging needs saving — this mirrors
    // the `write` intrinsic at 0.23.21-dev line-for-line so the two stay in
    // lockstep.
    int syscallInsn(int num, const std::vector<std::unique_ptr<Expr>>& args, const std::vector<Ty>& tys, Ty resultTy=Ty::I32){
        // v0.23.80-dev (P1-8): a syscall stages through the same grid and
        // spill area a call does, so it takes the same treatment — the grid
        // is claimed (usesCallScratch) and the spill, staging and restore are
        // recorded, or a compact frame shrinks under absolute [SP, #4032] /
        // [SP, #4160] accesses. The previous recording value is restored at
        // the end so a nested syscall does not switch off an outer one.
        usesCallScratch=true;
        const bool outerRec=recordingScratch;recordingScratch=true;
        const int live=nextTemp;
        spillTemps(live);
        // v0.23.83-dev (limits batch 1): the grid is claimed, not indexed by
        // nesting level — a syscall stages at most a handful of arguments, so
        // the claim is small, but it still stacks above any outer call's grid
        // instead of assuming a fixed 256-byte slot is free there.
        const uint32_t scratchByte=claimScratch(uint32_t(args.size())*8u);++callDepth;
        for(size_t i=0;i<args.size();++i){
            int v=gen(*args[i],tys[i]);
            storeStackOff(v,scratchByte+uint32_t(i)*8u,tys[i]);
            releaseTemp(v);
        }
        --callDepth;
        // Allocate every destination temporary up front (r0..rn distinct) and
        // only then load them — releasing between iterations would make temp()
        // hand back the same register each time, so loading argument i would
        // clobber x0/x1/… already staged for an earlier argument. `write` relies
        // on exactly this distinctness; x0/x1/x2 are the pool's first temporaries.
        std::vector<int> rs(args.size());
        for(size_t i=0;i<args.size();++i)rs[i]=temp();
        for(size_t i=0;i<args.size();++i)
            loadStackOff(rs[i],scratchByte+uint32_t(i)*8u,tys[i]);
        // v0.23.80-dev (P1-8): recording stays on until after restoreTemps
        // below — switching it off here would leave the restore reading the
        // unrebased slot while the spill wrote the rebased one.
        for(size_t i=0;i<args.size();++i){
            // An i64 argument rides at full width exactly like a ptr does —
            // staging it through W would silently truncate a length or an
            // offset above 4 GiB (mmap's second and sixth arguments,
            // v0.23.41-dev; every argument before that round was at most a
            // ptr or an i32, so the ptr test used to be enough).
            const uint32_t mov=tyIs64(tys[i])?0xaa0003e0u:0x2a0003e0u; // MOV X (64-bit) / MOV W (32-bit)
            emit(mov|(uint32_t(rs[i])<<16)|uint32_t(i));               // MOV Xi, Xri
        }
        for(int i=int(rs.size())-1;i>=0;--i)releaseTemp(rs[i]); // release top-down: releaseTemp is strict LIFO
        emit(0xd2800000u|(uint32_t(num)<<5)|8u); // MOV X8, #num
        emit(0xd4000001u);                        // SVC #0
        // The result width follows the intrinsic's answer. A byte count lives
        // in w0 and reads as an i32, but mmap/brk answer an address — reading
        // it through W would hand back 0x00000000_7fxxxxxx and every later
        // access through that pointer would fault (v0.23.41-dev).
        int d=temp();emit((tyIs64(resultTy)?0xaa0003e0u:0x2a0003e0u)|uint32_t(d)); // MOV (X|W)d, (X|W)0
        restoreTemps(live);
        releaseScratch(scratchByte);
        recordingScratch=outerRec;   // v0.23.80-dev (P1-8)
        return d;
    }
    // Linux 多线程 (stdlib-t-linux/多线程.t): __aster_cn_t_clone_thread
    // (entry: ptr, arg: ptr, stackTop: ptr) -> i32. clone(2) at 220
    // with CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|
    // CLONE_SYSVSEM (0x50f00), detached: no tid futex, no TLS switch
    // (the child inherits TPIDR_EL0; generated code keeps no
    // thread-local state on the Linux path beyond the shared
    // exception slot). Entry/arg ride in callee-saved x19/x20 across
    // the syscall because clone copies the register file into the
    // child, whose stack is the fresh mmap the caller supplied; the
    // parent's x19/x20 are parked on its own stack and restored on
    // the parent path. The child calls entry(arg) and exits with
    // exit(2) at 93 (this thread only, never exit_group). Answers
    // the tid in the parent, or -errno. Encodings verified against
    // llvm-mc (stp/ldp/blr/movz/movk).
    int cloneThreadInsn(const std::vector<std::unique_ptr<Expr>>& args){
        usesCallScratch=true;
        const bool outerRec=recordingScratch;recordingScratch=true;
        const int live=nextTemp;
        spillTemps(live);
        const uint32_t scratchByte=claimScratch(24);++callDepth;
        for(size_t i=0;i<args.size();++i){
            int v=gen(*args[i],Ty::Ptr);
            storeStackOff(v,scratchByte+uint32_t(i)*8u,Ty::Ptr);
            releaseTemp(v);
        }
        --callDepth;
        std::vector<int> rs(args.size());
        for(size_t i=0;i<args.size();++i)rs[i]=temp();
        for(size_t i=0;i<args.size();++i)
            loadStackOff(rs[i],scratchByte+uint32_t(i)*8u,Ty::Ptr);
        emit(0xa9bf53f3u);                       // STP X19,X20,[SP,#-16]!
        emit(0xaa0003e0u|(uint32_t(rs[0])<<16)|19u); // MOV X19, entry
        emit(0xaa0003e0u|(uint32_t(rs[1])<<16)|20u); // MOV X20, arg
        emit(0xaa0003e0u|(uint32_t(rs[2])<<16)|1u);  // MOV X1, stackTop
        for(int i=int(rs.size())-1;i>=0;--i)releaseTemp(rs[i]);
        emit(0xd281e000u);                       // MOVZ X0,#0x0f00
        emit(0xf2a000a0u);                       // MOVK X0,#5,LSL#16 (flags 0x50f00)
        emit(0xd2800002u);                       // MOV X2,#0 (parent_tid)
        emit(0xd2800003u);                       // MOV X3,#0 (tls)
        emit(0xd2800004u);                       // MOV X4,#0 (child_tid)
        emit(0xd2801b88u);                       // MOV X8,#220 (clone)
        emit(0xd4000001u);                       // SVC #0
        size_t parentJump=code.size();emit(0);   // CBNZ X0,parent
        // 信号回调备用栈 (sigaltstack): when signal registration
        // is reachable in the program (compileProgram
        // reachability; the coroutine runtime TU is forced by
        // the build-t driver from the main TU's reachability),
        // every thread created through this trampoline --
        // 线程.启动 and lx_spawn (coroutine resume pool, await
        // pool, timer, dedicated resume) -- installs its own
        // 64 KiB alternate signal stack (16 KiB guard below it)
        // before entry runs, regardless of whether any
        // 注册处理 has happened yet, so a stack-overflow
        // SIGSEGV/SIGBUS in this thread reaches the SA_ONSTACK
        // handler instead of faulting again on the exhausted
        // stack. Programs whose entry never reaches
        // registration do not emit this sequence at all, so
        // their bytes stay identical. The current stack is
        // queried first, mirroring the registration-time
        // install: an existing stack of at least 64 KiB is
        // kept, a smaller one is replaced with our own
        // (bionic pre-installs 32 KiB on the main thread; a
        // CLONE_VM child normally starts with the alternate
        // stack cleared by the kernel, so the query usually
        // answers disabled and the install path runs). Any
        // failure (mmap/sigaltstack) skips silently -- the
        // handler then runs on the normal stack, as before.
        // x19/x20 (entry/arg) are the only live registers here;
        // the sequence uses x9-x12 and 32 bytes of child stack
        // for struct sigaltstack (ss_sp +0, ss_flags +8,
        // ss_size +16; SS_DISABLE 2). Encodings verified
        // against llvm-mc-18 (full sequence assembled and
        // disassembled).
        if(sigAltstackTrampoline){
            emit(0xd10083ffu);                   // SUB SP,SP,#32
            emit(0xd2800000u);                   // MOV X0,#0
            emit(0x910003e1u);                   // MOV X1,SP (&old)
            emit(0xd2801088u);                   // MOV X8,#132 (sigaltstack)
            emit(0xd4000001u);                   // SVC #0
            size_t installQuery=code.size();emit(0); // CBNZ X0,install
            emit(0xf94003e9u);                   // LDR X9,[SP] (ss_sp)
            size_t installSp=code.size();emit(0);    // CBZ X9,install
            emit(0xb9400be9u);                   // LDR W9,[SP,#8] (ss_flags)
            emit(0x121f0129u);                   // AND W9,W9,#2 (SS_DISABLE)
            size_t installFlags=code.size();emit(0); // CBNZ W9,install
            emit(0xf9400be9u);                   // LDR X9,[SP,#16] (ss_size)
            emit(0xd2a0002cu);                   // MOV X12,#65536
            emit(0xeb0c013fu);                   // CMP X9,X12
            size_t skipReuse=code.size();emit(0);    // B.HS done (reuse >=64KiB)
            patchCond(installQuery,cbzCond(0,true,true),code.size());
            patchCond(installSp,cbzCond(9,true,false),code.size());
            patchCond(installFlags,cbzCond(9,false,true),code.size());
            emit(0xd2800000u);                   // MOV X0,#0
            emit(0xd2a00021u);                   // MOV X1,#65536
            emit(0xf2880001u);                   // MOVK X1,#16384 (81920 total)
            emit(0xd2800062u);                   // MOV X2,#3 (PROT_READ|WRITE)
            emit(0xd2800443u);                   // MOV X3,#34 (MAP_PRIVATE|ANONYMOUS)
            emit(0x92800004u);                   // MOV X4,#-1
            emit(0xd2800005u);                   // MOV X5,#0
            emit(0xd2801bc8u);                   // MOV X8,#222 (mmap)
            emit(0xd4000001u);                   // SVC #0
            emit(0xaa0003eau);                   // MOV X10,X0
            emit(0xf100015fu);                   // CMP X10,#0
            size_t skipMap=code.size();emit(0);  // B.LT done (-errno)
            emit(0xaa0a03e0u);                   // MOV X0,X10
            emit(0xd2880001u);                   // MOV X1,#16384
            emit(0xd2800002u);                   // MOV X2,#0 (PROT_NONE guard)
            emit(0xd2801c48u);                   // MOV X8,#226 (mprotect)
            emit(0xd4000001u);                   // SVC #0
            emit(0x9140114bu);                   // ADD X11,X10,#16384
            emit(0xf90003ebu);                   // STR X11,[SP] (ss_sp)
            emit(0xb9000bffu);                   // STR WZR,[SP,#8] (ss_flags)
            emit(0xd2a0002cu);                   // MOV X12,#65536
            emit(0xf9000becu);                   // STR X12,[SP,#16] (ss_size)
            emit(0x910003e0u);                   // MOV X0,SP
            emit(0xd2800001u);                   // MOV X1,#0
            emit(0xd2801088u);                   // MOV X8,#132 (sigaltstack)
            emit(0xd4000001u);                   // SVC #0
            patchCond(skipReuse,2,code.size());  // 2 = HS (unsigned >=)
            patchCond(skipMap,11,code.size());   // 11 = LT
            emit(0x910083ffu);                   // ADD SP,SP,#32
        }
        emit(0xaa1403e0u);                       // MOV X0,X20 (arg)
        emit(0xd63f0260u);                       // BLR X19 (entry)
        emit(0xd2800000u);                       // MOV X0,#0
        emit(0xd2800ba8u);                       // MOV X8,#93 (exit)
        emit(0xd4000001u);                       // SVC #0
        emit(0x14000000u);                       // B . (unreachable)
        patchCond(parentJump,cbzCond(0,true,true),code.size());
        emit(0xa8c153f3u);                       // LDP X19,X20,[SP],#16
        int d=temp();emit(0x2a0003e0u|uint32_t(d)); // MOV Wd,W0 (tid/-errno)
        restoreTemps(live);
        releaseScratch(scratchByte);
        recordingScratch=outerRec;
        return d;
    }
    int gen(const Expr& e,Ty want=Ty::I32){
        RecursionGuard depthGuard(genDepth,g_maxLoweringDepth,"expression codegen");
        // Typed IR (P3.1 follow-up): guard. Every node gen reaches must carry
        // a resolved type agreeing with Codegen's exprType -- the "two
        // resolvers, one contract" check made mechanical: annotate must have
        // visited this node and reached the same answer. The integer
        // arithmetic family is exempt: Sema types those i32 while Codegen
        // promotes to the operand width (promoteInt), a deliberate
        // long-standing difference -- Sema is weak about arithmetic width and
        // checkCall rejects narrowing, so unifying the two is a separate
        // decision (see VALIDATION-v0.23.53-dev.md). annotate still fills
        // those nodes' `type` with the Sema answer; they are simply not
        // asserted here, and Codegen must keep reading exprType for them.
        switch(e.k){
        // v0.23.63-dev: the shift family and BitNot joined the exemption.
        // They were the only arithmetic nodes left out, so a wide integer
        // reaching them aborted the compiler on a legal program —
        // `let c: i64 = (a + b) << 2;` with two i64 operands died with
        // "TypedIR MISMATCH kind=25" (kind 25 is Shl), because Sema answers
        // i32 for every arithmetic node while Codegen answers promoteInt.
        // The exemption is the same deliberate split the family already had:
        // unifying the two resolvers is a semantic decision of its own (it
        // would start refusing programs that compile today), not a bug fix.
            case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div:
            case Expr::Neg: case Expr::Mod:
            case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:
            case Expr::Shl: case Expr::Shr: case Expr::BitNot:
                break;
            default:
                if(e.type!=exprType(e)){
                    std::fprintf(stderr,"TypedIR MISMATCH kind=%d type=%s exprType=%s\n",
                                 (int)e.k,tyName(e.type),tyName(exprType(e)));
                    std::abort();
                }
        }
        switch(e.k){
            case Expr::String:{return emitGlobalAddressTo(e.name);}
            // @embed: the same thing as a string literal — the address of a
            // rodata object — without the NUL the literal owns.
            case Expr::Embed:{return emitGlobalAddressTo(e.name);}
            case Expr::Num:{
                int d=temp();
                // v0.23.77-dev: a fractional literal. The double's bit pattern is
                // materialized into the integer register (MOVZ/MOVK, full width)
                // and moved into the FP bank, which is where every f64 consumer
                // reads it.
                if(e.isFloat){
                    uint64_t bits=0;
                    std::memcpy(&bits,&e.fv,sizeof bits);
                    emitMov64(d,bits);
                    emit(0x9e670000u|(uint32_t(d)<<5)|uint32_t(d));   // FMOV Dd, Xd
                    return d;
                }
                uint64_t n=e.n;
                // A literal in an i64 context is materialized at full width:
                // the 32-bit MOVZ/MOVK pair would sign-extend through the
                // constant folder's int64 view and turn 3000000000 negative.
                if(tyIs64(want)){emitMov64(d,n);return d;}
                emit(0x52800000u|((n&0xffffu)<<5)|uint32_t(d));
                if(n>>16)emit(0x72a00000u|(((n>>16)&0xffffu)<<5)|uint32_t(d));
                return d;
            }
            case Expr::SizeOf: case Expr::Len: {
                // v0.23.35-dev: a folded i32 constant, materialised exactly
                // like Num — the value already lives in e.n.
                int d=temp();uint64_t n=e.n;
                if(tyIs64(want)){emitMov64(d,n);return d;}
                emit(0x52800000u|((n&0xffffu)<<5)|uint32_t(d));
                if(n>>16)emit(0x72a00000u|(((n>>16)&0xffffu)<<5)|uint32_t(d));
                return d;
            }
            case Expr::Var:{
                int slot=lookup(e.name);
                if(slot>=0){
                    // A local array name decays to its frame address (ptr), like a global array.
                    if(localArrayLength.count(slot)){
                        int d=temp();
                        // ADD Xd, SP, #base — the 0x91.. base keeps the sh bit (bit 22) at 0.
                        // With sh=1 (0x91 4 00000) the imm12 field is scaled by 4096, which is
                        // invisible while the array sits in slot 0 (offset 0) and writes far
                        // outside the 8 KiB frame for any other slot.
                        // v0.23.84-dev (limits batch 2): the base comes from
                        // arrayBaseOff, so a high-region array (past 8192)
                        // takes the chunked ADDs emitAddOff emits; a low
                        // array's offset is at most 4000, so emitAddOff
                        // emits the same single word this used to.
                        emitAddOff(d,31,arrayBaseOff(slot));
                        return d;
                    }
                    if(tyIsStruct(slotType(slot)))
                        throw Error("cannot use a whole struct as a value: '"+e.name+"' (read its fields, or pass &"+e.name+")");
                    int d=temp();emit(loadVarT(d,slot,slotType(slot)));
                    // An i32 local widening into an i64 context must be sign-extended, or a
                    // negative value becomes a huge unsigned i64. The unsigned widths already
                    // zero-extend into the full X register through their load form.
                    if(tyIs64(want)&&tyNeedsSignExtend64(slotType(slot)))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                    return d;
                }
                if(globals.count(e.name)){
                    if(arrayGlobals.count(e.name)){return emitGlobalAddressTo(e.name);}
                    if(tyIsStruct(globalTypeOf(e.name)))
                        throw Error("cannot use a whole struct as a value: '"+e.name+"' (read its fields, or pass &"+e.name+")");
                    emitGlobalAddress(e.name);int d=temp();emit(loadGlobalT(d,globalTypeOf(e.name)));
                    if(tyIs64(want)&&tyNeedsSignExtend64(globalTypeOf(e.name)))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                    return d;
                }
                // A non-extern function name in a non-call position is its address (ptr):
                // the shared-object loader fills a GOT-style slot (R_AARCH64_RELATIVE) with the
                // run-time function address, so a callback table can be populated at runtime.
                if(functionArities.count(e.name)&&!externFunctions.count(e.name)){
                    return emitGlobalAddressTo(e.name);
                }
                {
                    std::string msg="unknown variable: "+e.name;
                    std::vector<std::string> cands;
                    for(const auto& g:globals.slots)
                        if(g.used)cands.emplace_back(g.key);
                    std::sort(cands.begin(),cands.end());
                    const size_t arityBase=cands.size();
                    for(const auto& kv:functionArities.slots)
                        if(kv.used)cands.emplace_back(kv.key);
                    std::sort(cands.begin()+arityBase,cands.end());
                    const std::string near=nearestFrom(e.name,cands);
                    if(!near.empty())msg+=" (did you mean '"+near+"'?)";
                    throw Error(loc(e.line,e.col,msg));
                }
            }
            // v0.23.38-dev: `h.onClick(x)` — the call through a fn-pointer
            // field. The field's signature stages the arguments and names the
            // result, and the branch is a BLR through the value the field
            // holds; emitCallSeq reads that value at the branch itself, since
            // the struct address it needs (X16) does not survive the staging.
            case Expr::FieldCall:{
                const FuncSig* fs=fieldSigOf(e);
                int d=emitCallSeq(e,fs,0,0,true);
                // A 32-bit return read at 64-bit width is sign-extended, as it
                // is for a direct call and for a call through a fn-pointer
                // variable: AAPCS64 leaves the upper half of X0 unspecified.
                if(fs&&tyIs64(want)&&tyNeedsSignExtend64(fs->ret))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                return d;
            }
            case Expr::Call:{
                // load_ptr(ptr) loads an 8-byte pointer from memory and yields a ptr value,
                // so code can read a function pointer or a window-buffer pointer stored in memory.
                // A user-defined function shadows the intrinsic (see checkCall):
                // the name is answered by the program's own definition when it
                // has one, and by the intrinsic only when it does not.
                if(e.name=="load_ptr"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_ptr expects exactly one ptr argument"));;
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"load_ptr expects a ptr argument"));
                    int a=gen(*e.args[0]);
                    emit(0xf9400000u|(uint32_t(a)<<5)|uint32_t(a)); // LDR Xa, [Xa]
                    return a;
                }
                // Byte memory intrinsics: load_u8(ptr) zero-extends one byte to i32;
                // store_u8(ptr, i32) writes the low 8 bits and returns the original i32.
                if(e.name=="load_u8"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_u8 expects exactly one ptr argument"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"load_u8 expects a ptr argument"));
                    int a=gen(*e.args[0]);
                    emit(0x39400000u|(uint32_t(a)<<5)|uint32_t(a)); // LDRB Wa, [Xa]
                    return a;
                }
                if(e.name=="store_u8"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"store_u8 expects (ptr, i32)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"store_u8 first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"store_u8 second argument must be i32"));
                    int v=gen(*e.args[1]);int a=gen(*e.args[0]);
                    emit(0x39000000u|(uint32_t(a)<<5)|uint32_t(v)); // STRB Wv, [Xa]
                    releaseTemp(a);
                    return v;
                }
                // Halfword memory intrinsics (v0.23.23-dev): load_u16(ptr)
                // zero-extends one halfword to i32 — the byte pair's exact
                // shape one width up, and LDRH is the instruction that does
                // it; store_u16(ptr, i32) writes the low 16 bits and returns
                // the original i32, as store_u8 does for the low 8.
                if(e.name=="load_u16"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_u16 expects exactly one ptr argument"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"load_u16 expects a ptr argument"));
                    int a=gen(*e.args[0]);
                    emit(0x79400000u|(uint32_t(a)<<5)|uint32_t(a)); // LDRH Wa, [Xa]
                    return a;
                }
                if(e.name=="store_u16"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"store_u16 expects (ptr, i32)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"store_u16 first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"store_u16 second argument must be i32"));
                    int v=gen(*e.args[1]);int a=gen(*e.args[0]);
                    emit(0x79000000u|(uint32_t(a)<<5)|uint32_t(v)); // STRH Wv, [Xa]
                    releaseTemp(a);
                    return v;
                }
                // Quadword memory intrinsics (v0.23.23-dev): load_i64(ptr)
                // yields the full 64-bit value; store_i64(ptr, i64) writes
                // eight bytes and returns the original. An i32 value widens
                // by sign-extension — gen(..., Ty::I64) applies exactly the
                // rule storing it into an i64 local would, so a negative i32
                // does not become a huge unsigned quadword on the way to
                // memory. That is the difference between this intrinsic and
                // the eight-load_u8 shift-and-or it replaces, where `<< 32`
                // on an i32 silently drops the high half (32-bit arithmetic).
                if(e.name=="load_i64"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"load_i64 expects exactly one ptr argument"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"load_i64 expects a ptr argument"));
                    int a=gen(*e.args[0]);
                    emit(0xf9400000u|(uint32_t(a)<<5)|uint32_t(a)); // LDR Xa, [Xa]
                    return a;
                }
                if(e.name=="store_i64"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"store_i64 expects (ptr, i64)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"store_i64 first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"store_i64 second argument must be i64"));
                    if(exprIsBool(*e.args[1]))throw Error(loc(e.line,e.col,"store_i64 second argument must be i64"));
                    int v=gen(*e.args[1],Ty::I64);int a=gen(*e.args[0]);
                    emit(0xf9000000u|(uint32_t(a)<<5)|uint32_t(v)); // STR Xv, [Xa]
                    releaseTemp(a);
                    return v;
                }
                // P5 R6 atomic intrinsics: LDAR (acquire load), STLR/
                // STLRB (release store), LDXR/STXR loop (relaxed i32
                // add/sub-fetch; no LSE assumption). Encodings checked
                // against the aarch64 assembler (tools/check-p5-r6.sh
                // re-derives them). User definitions shadow, as above.
                if((e.name=="atomic_load_i32"||e.name=="atomic_load_i64")&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,e.name+" expects exactly one ptr argument"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,e.name+" expects a ptr argument"));
                    int a=gen(*e.args[0]);
                    emit((e.name=="atomic_load_i64"?0xc8dffc00u:0x88dffc00u)|(uint32_t(a)<<5)|uint32_t(a)); // LDAR
                    return a;
                }
                if((e.name=="atomic_store_i32"||e.name=="atomic_store_i64"||e.name=="atomic_store_u8")&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,e.name+" expects (ptr, value)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,e.name+" first argument must be ptr"));
                    if(exprIsPtr(*e.args[1])||exprIsBool(*e.args[1]))throw Error(loc(e.line,e.col,e.name+" second argument must be an integer"));
                    int v=gen(*e.args[1],e.name=="atomic_store_i64"?Ty::I64:Ty::I32);int a=gen(*e.args[0]);
                    uint32_t base=e.name=="atomic_store_i64"?0xc89ffc00u:(e.name=="atomic_store_u8"?0x089ffc00u:0x889ffc00u);
                    emit(base|(uint32_t(a)<<5)|uint32_t(v)); // STLR/STLRB
                    releaseTemp(a);
                    return v;
                }
                if((e.name=="atomic_add_fetch_i32"||e.name=="atomic_sub_fetch_i32")&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,e.name+" expects (ptr, i32)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,e.name+" first argument must be ptr"));
                    if(exprIsPtr(*e.args[1])||exprIsBool(*e.args[1]))throw Error(loc(e.line,e.col,e.name+" second argument must be i32"));
                    int v=gen(*e.args[1]);int a=gen(*e.args[0]);
                    int cur=temp();int status=temp();
                    size_t loop=code.size();
                    emit(0x885f7c00u|(uint32_t(a)<<5)|uint32_t(cur)); // LDXR Wcur,[Xa]
                    emit((e.name=="atomic_add_fetch_i32"?0x0b000000u:0x4b000000u)|(uint32_t(v)<<16)|(uint32_t(cur)<<5)|uint32_t(cur)); // ADD/SUB Wcur,Wcur,Wv
                    emit(0x88007c00u|(uint32_t(status)<<16)|(uint32_t(a)<<5)|uint32_t(cur)); // STXR Wstatus,Wcur,[Xa]
                    size_t back=code.size();
                    emit(0x35000000u|((uint32_t(int32_t(loop)-int32_t(back))&0x7ffffu)<<5)|uint32_t(status)); // CBNZ Wstatus,loop
                    releaseTemp(status);
                    emit(0x2a0003e0u|(uint32_t(cur)<<16)|uint32_t(v)); // MOV Wv,Wcur (result)
                    releaseTemp(cur);releaseTemp(a);
                    return v;
                }
                // write(fd, buf, len) — v0.23.21-dev: one write(2) system call,
                // x8 = 64, arguments in x0/x1/x2, the count in x0. `main`'s
                // return already exits through a system call (x8 = 93); this is
                // the same idea on the output side, and it is what lets an ELF
                // program print without libc — build-elf stays static and
                // self-contained, and the .so path keeps libc for the Android
                // host. Like the byte intrinsics, the value is i32 in and i32
                // out: MOV Wd, W0 leaves the upper half zero, and the count is
                // never negative, so widening it later cannot diverge.
                //
                // The arguments are staged in the frame's scratch grid first,
                // exactly as emitCallSeq stages a call's, and only then loaded
                // into x0/x1/x2. That is not decoration: x0/x1/x2 ARE the first
                // three temporaries of the w0–w15 pool, so moving an argument
                // into its syscall register and releasing its temporary lets
                // the next argument's gen reuse that very register and
                // overwrite what was just placed — fd moved to x0 and freed,
                // then buf's gen taking w0 for its own, is how the first cut
                // of this intrinsic called write(buf_as_fd, ...) and got EBADF.
                if(e.name=="write"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"write expects (fd: i32, buf: ptr, len: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"write first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"write second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"write third argument must be i32"));
                    // The syscall registers x0/x1/x2 are the pool's first three
                    // temporaries, and loading them is exactly what a call's
                    // argument sequence does to them — so the write borrows the
                    // call's discipline wholesale: park every live temporary in
                    // the frame (the same save area emitCallSeq uses), stage and
                    // move the arguments, run the syscall, and bring the parked
                    // values back before handing out the result. Two failures
                    // taught this shape. First cut moved fd into x0 and freed
                    // its temporary, so the next argument's gen reused w0 and
                    // the syscall ran with the buffer as the fd (EBADF).
                    // Second cut staged through the stack but loaded straight
                    // into x0, clobbering the surrounding expression's own w0 —
                    // `total = total + write(...)` summed the byte count with
                    // itself. A syscall preserves every register but x0, so the
                    // only damage is the argument loading itself.
                    // v0.23.80-dev (P1-8): see syscallInsn — the inline
                    // `write` stages through the same grid and spill area.
                    usesCallScratch=true;
                    const bool outerRec=recordingScratch;recordingScratch=true;
                    const int live=nextTemp;
                    spillTemps(live);
                    static const Ty wts[3]={Ty::I32,Ty::Ptr,Ty::I32};
                    const uint32_t woff[3]={0,8,16};
                    const uint32_t scratchByte=claimScratch(24);++callDepth;
                    for(int i=0;i<3;++i){
                        int v=gen(*e.args[i],wts[i]);
                        storeStackOff(v,uint32_t(scratchByte+woff[i]),wts[i]);
                        releaseTemp(v);
                    }
                    --callDepth;
                    int r0=temp(),r1=temp(),r2=temp();
                    loadStackOff(r0,uint32_t(scratchByte+woff[0]),Ty::I32); // LDR Wr0 = fd
                    loadStackOff(r1,uint32_t(scratchByte+woff[1]),Ty::Ptr); // LDR Xr1 = buf
                    loadStackOff(r2,uint32_t(scratchByte+woff[2]),Ty::I32); // LDR Wr2 = len
                    emit(0x2a0003e0u|(uint32_t(r0)<<16));       // MOV W0, Wr0
                    emit(0xaa0003e0u|(uint32_t(r1)<<16)|1u);    // MOV X1, Xr1
                    emit(0xaa0003e0u|(uint32_t(r2)<<16)|2u);    // MOV X2, Wr2 (upper half zero)
                    releaseTemp(r2);releaseTemp(r1);releaseTemp(r0);
                    emit(0xd2800000u|(64u<<5)|8u);             // MOV X8, #64
                    emit(0xd4000001u);                          // SVC #0
                    int d=temp();emit(0x2a0003e0u|uint32_t(d));// MOV Wd, W0 — bytes written
                    restoreTemps(live);
                    releaseScratch(scratchByte);
                    recordingScratch=outerRec;   // v0.23.80-dev (P1-8)
                    return d;
                }
                // v0.23.40-dev: raw system-call intrinsics (zero libc). Each
                // mirrors `write` — dispatched only when the program has not
                // defined its own function of that name — and funnels through
                // syscallInsn above. read(2)/openat(2)/close(2)/fstat(2) are the
                // minimum a self-hosting compiler needs to pull source bytes in
                // and emit an ELF out; output already rides `write`. NOTE these
                // are AArch64 syscall numbers (asm-generic): there is no plain
                // `open` on aarch64 — 56 is `openat(dirfd, path, flags, mode)`,
                // and `fstat` is 80 (79 is `newfstatat`). `main`'s exit_group at 94 and
                // `write` at 64 already pin this numbering.
                if(e.name=="read"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"read expects (fd: i32, buf: ptr, len: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"read first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"read second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"read third argument must be i32"));
                    return syscallInsn(63,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="openat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"openat expects (fd: i32, path: ptr, flags: i32, mode: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"openat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"openat second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"openat third argument must be i32"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"openat fourth argument must be i32"));
                    return syscallInsn(56,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32,Ty::I32});
                }
                if(e.name=="close"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"close expects (fd: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"close argument must be i32"));
                    return syscallInsn(57,e.args,std::vector<Ty>{Ty::I32});
                }
                if(e.name=="fstat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"fstat expects (fd: i32, buf: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"fstat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"fstat second argument must be ptr"));
                    return syscallInsn(80,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr});
                }
                // v0.23.41-dev: the heap. mmap(2) at 222 answers a bare ptr (the
                // one syscall whose result is an address, so syscallInsn reads
                // it at 64-bit width) and brk(2) at 214 answers the new break
                // as a ptr. AArch64 numbering again: 222/214 are the
                // asm-generic numbers, the same table exit/write/read already
                // pinned. Six arguments is the widest any of these intrinsics
                // carries; the staging discipline above is unchanged — all six
                // destination temporaries are allocated up front and distinct,
                // then loaded, then released top-down.
                // Runtime-gc: __aster_cn_t_mmap is the .t arena's private
                // spelling of the same intrinsic, so a user function
                // named mmap cannot shadow the arena's chunk source.
                if(e.name=="__aster_cn_t_mprotect"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect expects (addr: ptr, length: i64, prot: i32)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect second argument must be i64"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_mprotect third argument must be i32"));
                    return syscallInsn(226,e.args,std::vector<Ty>{Ty::Ptr,Ty::I64,Ty::I32});
                }
                if(e.name=="__aster_cn_t_clone_thread"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_clone_thread expects (entry: ptr, arg: ptr, stackTop: ptr)"));
                    for(size_t i=0;i<3;++i)
                        if(!exprIsPtr(*e.args[i]))throw Error(loc(e.line,e.col,"__aster_cn_t_clone_thread arguments must be ptr"));
                    return cloneThreadInsn(e.args);
                }
                if((e.name=="mmap"||e.name=="__aster_cn_t_mmap")&&!functionArities.count(e.name)){
                    if(e.args.size()!=6)throw Error(loc(e.line,e.col,"mmap expects (addr: ptr, length: i64, prot: i32, flags: i32, fd: i32, offset: i64)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"mmap first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"mmap second argument must be i64"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"mmap third argument must be i32"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"mmap fourth argument must be i32"));
                    if(exprIsPtr(*e.args[4]))throw Error(loc(e.line,e.col,"mmap fifth argument must be i32"));
                    if(exprIsPtr(*e.args[5]))throw Error(loc(e.line,e.col,"mmap sixth argument must be i64"));
                    return syscallInsn(222,e.args,std::vector<Ty>{Ty::Ptr,Ty::I64,Ty::I32,Ty::I32,Ty::I32,Ty::I64},Ty::Ptr);
                }
                if(e.name=="brk"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"brk expects (addr: ptr)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"brk argument must be ptr"));
                    return syscallInsn(214,e.args,std::vector<Ty>{Ty::Ptr},Ty::Ptr);
                }
                // v0.23.82-dev: clock_gettime(2) at 113 — see the checkCall
                // entry for the typing. The Linux fbdev backend needs a
                // monotonic clock that does not depend on /proc/uptime
                // (denied to an app process on Android 16): CLOCK_MONOTONIC
                // is 1, the timespec is sec i64 at +0 and nsec i64 at +8,
                // and the answer is 0 on success and the raw kernel return
                // -errno on failure, like the other syscalls here.
                if(e.name=="clock_gettime"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"clock_gettime expects (clockid: i32, tp: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"clock_gettime first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"clock_gettime second argument must be ptr"));
                    return syscallInsn(113,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr});
                }
                // Linux 基本库 file/time primitives ride these raw
                // syscalls (asm-generic numbers, same table as above):
                // mkdirat 34, unlinkat 35, renameat 38, faccessat 48,
                // nanosleep 101. Answers are 0 / fd on success and the
                // raw kernel return -errno on failure.
                if(e.name=="mkdirat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"mkdirat expects (dirfd: i32, path: ptr, mode: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"mkdirat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"mkdirat second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"mkdirat third argument must be i32"));
                    return syscallInsn(34,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="unlinkat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"unlinkat expects (dirfd: i32, path: ptr, flags: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"unlinkat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"unlinkat second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"unlinkat third argument must be i32"));
                    return syscallInsn(35,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="renameat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"renameat expects (olddirfd: i32, oldpath: ptr, newdirfd: i32, newpath: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"renameat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"renameat second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"renameat third argument must be i32"));
                    if(!exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"renameat fourth argument must be ptr"));
                    return syscallInsn(38,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32,Ty::Ptr});
                }
                if(e.name=="faccessat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"faccessat expects (dirfd: i32, path: ptr, mode: i32, flags: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"faccessat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"faccessat second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"faccessat third argument must be i32"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"faccessat fourth argument must be i32"));
                    return syscallInsn(48,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32,Ty::I32});
                }
                if(e.name=="nanosleep"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"nanosleep expects (req: ptr, rem: ptr)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"nanosleep first argument must be ptr"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"nanosleep second argument must be ptr"));
                    return syscallInsn(101,e.args,std::vector<Ty>{Ty::Ptr,Ty::Ptr});
                }
                // Linux 基本库 network/signal syscalls
                // (asm-generic numbers, typing as in sema):
                // socket 198, bind 200, listen 201, accept4 242
                // (accept 202 seccomp-killed on Android),
                // connect 203, getsockname 204, sendto 206,
                // recvfrom 207, setsockopt 208, getsockopt 209,
                // fcntl 25, ppoll 73, kill 129,
                // rt_sigaction 134, getpid 172.
                if(e.name=="socket"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"socket expects (domain: i32, type: i32, protocol: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"socket first argument must be i32"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"socket second argument must be i32"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"socket third argument must be i32"));
                    return syscallInsn(198,e.args,std::vector<Ty>{Ty::I32,Ty::I32,Ty::I32});
                }
                if(e.name=="bind"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"bind expects (fd: i32, addr: ptr, addrlen: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"bind first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"bind second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"bind third argument must be i32"));
                    return syscallInsn(200,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="listen"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"listen expects (fd: i32, backlog: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"listen first argument must be i32"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"listen second argument must be i32"));
                    return syscallInsn(201,e.args,std::vector<Ty>{Ty::I32,Ty::I32});
                }
                if(e.name=="accept4"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"accept4 expects (fd: i32, addr: ptr, addrlen: ptr, flags: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"accept4 first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"accept4 second argument must be ptr"));
                    if(!exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"accept4 third argument must be ptr"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"accept4 fourth argument must be i32"));
                    return syscallInsn(242,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::Ptr,Ty::I32});
                }
                if(e.name=="connect"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"connect expects (fd: i32, addr: ptr, addrlen: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"connect first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"connect second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"connect third argument must be i32"));
                    return syscallInsn(203,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="getsockname"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"getsockname expects (fd: i32, addr: ptr, addrlen: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"getsockname first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"getsockname second argument must be ptr"));
                    if(!exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"getsockname third argument must be ptr"));
                    return syscallInsn(204,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::Ptr});
                }
                if(e.name=="sendto"&&!functionArities.count(e.name)){
                    if(e.args.size()!=6)throw Error(loc(e.line,e.col,"sendto expects (fd: i32, buf: ptr, len: i32, flags: i32, addr: ptr, addrlen: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"sendto first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"sendto second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"sendto third argument must be i32"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"sendto fourth argument must be i32"));
                    if(!exprIsPtr(*e.args[4]))throw Error(loc(e.line,e.col,"sendto fifth argument must be ptr"));
                    if(exprIsPtr(*e.args[5]))throw Error(loc(e.line,e.col,"sendto sixth argument must be i32"));
                    return syscallInsn(206,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32,Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="recvfrom"&&!functionArities.count(e.name)){
                    if(e.args.size()!=6)throw Error(loc(e.line,e.col,"recvfrom expects (fd: i32, buf: ptr, len: i32, flags: i32, addr: ptr, addrlen: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"recvfrom first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"recvfrom second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"recvfrom third argument must be i32"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"recvfrom fourth argument must be i32"));
                    if(!exprIsPtr(*e.args[4]))throw Error(loc(e.line,e.col,"recvfrom fifth argument must be ptr"));
                    if(!exprIsPtr(*e.args[5]))throw Error(loc(e.line,e.col,"recvfrom sixth argument must be ptr"));
                    return syscallInsn(207,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32,Ty::I32,Ty::Ptr,Ty::Ptr});
                }
                if(e.name=="setsockopt"&&!functionArities.count(e.name)){
                    if(e.args.size()!=5)throw Error(loc(e.line,e.col,"setsockopt expects (fd: i32, level: i32, optname: i32, optval: ptr, optlen: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"setsockopt first argument must be i32"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"setsockopt second argument must be i32"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"setsockopt third argument must be i32"));
                    if(!exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"setsockopt fourth argument must be ptr"));
                    if(exprIsPtr(*e.args[4]))throw Error(loc(e.line,e.col,"setsockopt fifth argument must be i32"));
                    return syscallInsn(208,e.args,std::vector<Ty>{Ty::I32,Ty::I32,Ty::I32,Ty::Ptr,Ty::I32});
                }
                // getsockopt 209 (SO_ERROR for the connect race),
                // fcntl 25 (clear O_NONBLOCK on the race winner),
                // ppoll 73 (wait both connect attempts).
                if(e.name=="getsockopt"&&!functionArities.count(e.name)){
                    if(e.args.size()!=5)throw Error(loc(e.line,e.col,"getsockopt expects (fd: i32, level: i32, optname: i32, optval: ptr, optlen: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"getsockopt first argument must be i32"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"getsockopt second argument must be i32"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"getsockopt third argument must be i32"));
                    if(!exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"getsockopt fourth argument must be ptr"));
                    if(!exprIsPtr(*e.args[4]))throw Error(loc(e.line,e.col,"getsockopt fifth argument must be ptr"));
                    return syscallInsn(209,e.args,std::vector<Ty>{Ty::I32,Ty::I32,Ty::I32,Ty::Ptr,Ty::Ptr});
                }
                if(e.name=="__aster_cn_t_fcntl"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl expects (fd: i32, cmd: i32, arg: i64)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl first argument must be i32"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl second argument must be i32"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_fcntl third argument must be i64"));
                    return syscallInsn(25,e.args,std::vector<Ty>{Ty::I32,Ty::I32,Ty::I64});
                }
                if(e.name=="__aster_cn_t_ppoll"&&!functionArities.count(e.name)){
                    if(e.args.size()!=5)throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll expects (fds: ptr, nfds: i32, timeout: ptr, sigmask: ptr, sigsetsize: i64)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll second argument must be i32"));
                    if(!exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll third argument must be ptr"));
                    if(!exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll fourth argument must be ptr"));
                    if(exprIsPtr(*e.args[4]))throw Error(loc(e.line,e.col,"__aster_cn_t_ppoll fifth argument must be i64"));
                    return syscallInsn(73,e.args,std::vector<Ty>{Ty::Ptr,Ty::I32,Ty::Ptr,Ty::Ptr,Ty::I64});
                }
                if(e.name=="kill"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"kill expects (pid: i32, sig: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"kill first argument must be i32"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"kill second argument must be i32"));
                    return syscallInsn(129,e.args,std::vector<Ty>{Ty::I32,Ty::I32});
                }
                if(e.name=="rt_sigaction"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"rt_sigaction expects (sig: i32, act: ptr, oact: ptr, sigsetsize: i64)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"rt_sigaction first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"rt_sigaction second argument must be ptr"));
                    if(!exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"rt_sigaction third argument must be ptr"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"rt_sigaction fourth argument must be i64"));
                    return syscallInsn(134,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::Ptr,Ty::I64});
                }
                if(e.name=="getpid"&&!functionArities.count(e.name)){
                    if(!e.args.empty())throw Error(loc(e.line,e.col,"getpid expects no arguments"));
                    return syscallInsn(172,e.args,std::vector<Ty>{});
                }
                if(e.name=="__aster_cn_t_rt_sigreturn"&&!functionArities.count(e.name)){
                    if(!e.args.empty())throw Error(loc(e.line,e.col,"__aster_cn_t_rt_sigreturn expects no arguments"));
                    return syscallInsn(139,e.args,std::vector<Ty>{});
                }
                if(e.name=="__aster_cn_t_sigaltstack"&&!functionArities.count(e.name)){
                    if(e.args.size()!=2)throw Error(loc(e.line,e.col,"__aster_cn_t_sigaltstack expects (ss: ptr, oss: ptr)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_sigaltstack first argument must be ptr"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_sigaltstack second argument must be ptr"));
                    return syscallInsn(132,e.args,std::vector<Ty>{Ty::Ptr,Ty::Ptr});
                }
                if(e.name=="__aster_cn_t_futex"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"__aster_cn_t_futex expects (uaddr: ptr, op: i32, val: i32, timeout: ptr)"));
                    if(!exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_futex first argument must be ptr"));
                    if(exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_futex second argument must be i32"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_futex third argument must be i32"));
                    if(!exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"__aster_cn_t_futex fourth argument must be ptr"));
                    return syscallInsn(98,e.args,std::vector<Ty>{Ty::Ptr,Ty::I32,Ty::I32,Ty::Ptr});
                }
                if(e.name=="__aster_cn_t_gettid"&&!functionArities.count(e.name)){
                    if(!e.args.empty())throw Error(loc(e.line,e.col,"__aster_cn_t_gettid expects no arguments"));
                    return syscallInsn(178,e.args,std::vector<Ty>{});
                }
                // Linux 基本库 系统操作 syscalls (asm-generic numbers,
                // same table as above): getpid 172, getppid 173,
                // clone 220, execve 221, wait4 260, exit_group 94,
                // getdents64 61, newfstatat 79. clone in fork form
                // (flags SIGCHLD, stack null) needs no trampoline:
                // the child resumes at the same PC on a copy-on-write
                // copy of the parent's stack and registers, so the
                // syscallInsn spill/restore reads back identical
                // values on both sides and only x0 differs (child
                // pid in the parent, 0 in the child).
                if(e.name=="__aster_cn_t_getpid"&&!functionArities.count(e.name)){
                    if(!e.args.empty())throw Error(loc(e.line,e.col,"__aster_cn_t_getpid expects no arguments"));
                    return syscallInsn(172,e.args,std::vector<Ty>{});
                }
                if(e.name=="__aster_cn_t_getppid"&&!functionArities.count(e.name)){
                    if(!e.args.empty())throw Error(loc(e.line,e.col,"__aster_cn_t_getppid expects no arguments"));
                    return syscallInsn(173,e.args,std::vector<Ty>{});
                }
                if(e.name=="__aster_cn_t_clone"&&!functionArities.count(e.name)){
                    if(e.args.size()!=5)throw Error(loc(e.line,e.col,"__aster_cn_t_clone expects (flags: i64, stack: ptr, parent_tid: ptr, tls: ptr, child_tid: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_clone first argument must be i64"));
                    for(size_t i=1;i<5;++i)
                        if(!exprIsPtr(*e.args[i]))throw Error(loc(e.line,e.col,"__aster_cn_t_clone arguments 2-5 must be ptr"));
                    return syscallInsn(220,e.args,std::vector<Ty>{Ty::I64,Ty::Ptr,Ty::Ptr,Ty::Ptr,Ty::Ptr});
                }
                if(e.name=="__aster_cn_t_execve"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_execve expects (path: ptr, argv: ptr, envp: ptr)"));
                    for(size_t i=0;i<3;++i)
                        if(!exprIsPtr(*e.args[i]))throw Error(loc(e.line,e.col,"__aster_cn_t_execve arguments must be ptr"));
                    return syscallInsn(221,e.args,std::vector<Ty>{Ty::Ptr,Ty::Ptr,Ty::Ptr});
                }
                if(e.name=="__aster_cn_t_wait4"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 expects (pid: i32, status: ptr, options: i32, rusage: ptr)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 third argument must be i32"));
                    if(!exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"__aster_cn_t_wait4 fourth argument must be ptr"));
                    return syscallInsn(260,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32,Ty::Ptr});
                }
                if(e.name=="__aster_cn_t_exit_group"&&!functionArities.count(e.name)){
                    if(e.args.size()!=1)throw Error(loc(e.line,e.col,"__aster_cn_t_exit_group expects (code: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_exit_group argument must be i32"));
                    return syscallInsn(94,e.args,std::vector<Ty>{Ty::I32});
                }
                if(e.name=="__aster_cn_t_getdents64"&&!functionArities.count(e.name)){
                    if(e.args.size()!=3)throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 expects (fd: i32, buf: ptr, count: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 second argument must be ptr"));
                    if(exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_getdents64 third argument must be i32"));
                    return syscallInsn(61,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::I32});
                }
                if(e.name=="__aster_cn_t_newfstatat"&&!functionArities.count(e.name)){
                    if(e.args.size()!=4)throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat expects (dirfd: i32, path: ptr, buf: ptr, flags: i32)"));
                    if(exprIsPtr(*e.args[0]))throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat first argument must be i32"));
                    if(!exprIsPtr(*e.args[1]))throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat second argument must be ptr"));
                    if(!exprIsPtr(*e.args[2]))throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat third argument must be ptr"));
                    if(exprIsPtr(*e.args[3]))throw Error(loc(e.line,e.col,"__aster_cn_t_newfstatat fourth argument must be i32"));
                    return syscallInsn(79,e.args,std::vector<Ty>{Ty::I32,Ty::Ptr,Ty::Ptr,Ty::I32});
                }
                // v0.23.82-dev [c10]: a call on a call's result — `getCb2()(41, 42)`,
                // `arr[0](41)`, `(*p)(41)`, `h.onGet()(41)`. The callee is an
                // expression (`e.a`, `e.name` empty), so there is no name for
                // functionArities to find; the signature Sema stamped on the
                // node stages the arguments and answers the return type,
                // exactly as the indirect path below does for a named
                // fn-pointer variable — and the i64 sign extension is the
                // same rule, for the same reason. A node without a stamp is
                // a compiler bug (sema stamps every call it accepts), so it
                // fails closed instead of staging blind.
                if(e.a){
                    if(!e.hasCallSig)throw Error(loc(e.line,e.col,"internal error: call on a call result reached codegen without a signature"));
                    const FuncSig* fs=&e.callSig;
                    const Ty rt=fs->ret;
                    int d=emitCallSeq(e,fs,0,0,true);
                    if(tyIs64(want)&&tyNeedsSignExtend64(rt))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                    return d;
                }
                const size_t* sig=functionArities.find(e.name);
                if(!sig){
                    // v0.23.24-dev: the callee is not a function name. It may
                    // still be a ptr variable holding a function's address —
                    // taking one has yielded a ptr since the callback-table
                    // work — and this is the call through it: the same
                    // argument staging as a direct call, but the branch goes
                    // through a register (BLR) instead of a relocated BL.
                    if(!indirectCallee(e.name))
                        {
                            std::string msg="call to undeclared function: "+e.displayName();
                            const std::string near=nearestDeclared(e.name,functionArities);
                            if(!near.empty())msg+=" (did you mean '"+near+"'?)";
                            throw Error(loc(e.line,e.col,msg));
                        }
                    // v0.23.37-dev: a typed fn-pointer stages its arguments by
                    // the signature and answers the signature's return type; a
                    // bare ptr keeps the legacy behaviour (all scalars at 64
                    // bits, an i32 result), because funcSigOf answers null for
                    // it and emitCallSeq falls back to exactly the old rule.
                    const FuncSig* fs=funcSigOf(e.name);
                    const Ty rt=fs?fs->ret:Ty::I32;
                    int d=emitCallSeq(e,fs,0,0,true);
                    // The call answers the signature's return type (i32 for a
                    // bare ptr). A 32-bit (i32) return consumed at 64-bit width
                    // is sign-extended here, exactly as a direct call is —
                    // AAPCS64 leaves the upper half of X0 unspecified after a
                    // W-sized return. u32/u8/u16 and bool need nothing: the MOV
                    // W already zeroed the upper half, which is their 64-bit
                    // value. For a bare ptr rt is i32, so this is the same test
                    // it has always been.
                    if(tyIs64(want)&&tyNeedsSignExtend64(rt))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                    return d;
                }
                // A direct call carrying a stamped signature is a
                // variadic @外部函数 call site (Linux 动态库线): the
                // declared function entry holds only the fixed
                // parameters, and the stamp carries every argument's
                // promoted type for this one call, so arity and
                // staging read the stamp instead of the declaration.
                const size_t wantArgs=e.hasCallSig?e.callSig.params.size():*sig;
                if(wantArgs!=e.args.size())throw Error(loc(e.line,e.col,"wrong argument count calling "+e.displayName()+": expected "+std::to_string(wantArgs)+", got "+std::to_string(e.args.size())));
                static const std::vector<Ty> noArgTypes;
                const std::vector<Ty>* const* tm=argTypes.find(e.name);
                const std::vector<Ty>& argT=e.hasCallSig?e.callSig.params:(tm?**tm:noArgTypes);
                for(size_t i=0;i<e.args.size();++i){
                    const Ty actual=exprType(*e.args[i]);
                    const Ty expected=i<argT.size()?argT[i]:Ty::I32;
                    if(expected==Ty::Bool){
                        if(actual!=Ty::Bool&&!isBoolConstant(*e.args[i]))
                            throw Error("argument type mismatch calling "+e.displayName()+" at argument "+std::to_string(i+1)+": expected bool");
                    } else if(expected==Ty::Ptr){
                        // v0.23.26-dev: the null constant is a ptr here too.
                        if(actual!=Ty::Ptr&&!isNullConstant(*e.args[i]))throw Error("argument type mismatch calling "+e.displayName()+" at argument "+std::to_string(i+1)+": expected ptr");
                    } else if(!tyAssignable(expected,actual,*e.args[i])){
                        throw Error("argument type mismatch calling "+e.displayName()+" at argument "+std::to_string(i+1)+": expected "+tyNameFull(expected)+", got "+tyNameFull(actual));
                    }
                }
                // A 32-bit return consumed at 64-bit width is sign-extended
                // here rather than by the consumer: AAPCS64 leaves the upper
                // half of X0 unspecified after a W-sized return, so
                // `let q: i64 = f()` used to pick up whatever the callee left
                // there. u32/u8/u16 and bool need nothing — the MOV W already
                // zeroed the upper half, which is exactly their 64-bit value.
                const Ty rt=returnTypeOf(e.name);
                int d=emitCallSeq(e,e.hasCallSig?&e.callSig:nullptr);
                if(tyIs64(want)&&tyNeedsSignExtend64(rt))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                return d;
            }
            case Expr::Deref:{
                if(!exprIsPtr(*e.a))throw Error("dereference requires a ptr expression");
                const Ty inner=exprType(*e.a);
                const Ty elem=tyIsPtrToElem(inner)?ptrElemType(inner):Ty::I32;
                int a=gen(*e.a);
                if(tyIsPtrToStruct(inner))emit(0xb9400000u|(uint32_t(a)<<5)|uint32_t(a));
                else emit(loadAtT(a,a,0,elem));    // the pointee's real width (v0.23.61-dev)
                // A 32-bit load read into an i64 context is sign-extended, as
                // for a local, a field and an array element: LDR W zeroes the
                // upper half of X, and a negative pointee would otherwise
                // widen into a huge positive i64.
                if(tyIs64(want)&&tyNeedsSignExtend64(elem))emit(0x93407c00u|(uint32_t(a)<<5)|uint32_t(a));
                return a;
            }
            case Expr::Field:{
                // Typed IR (P3.1 follow-up): the base is a struct lvalue or a
                // ptr<S> -- never arithmetic -- so its resolved type (filled by
                // annotate, verified by gen's entry guard) is read directly
                // instead of recomputing exprType.
                const Ty base=e.a->type;
                const StructField* f=structFieldOf(base,e.name);
                if(!f)throw Error(noFieldMsg(structOf(structBaseId(base,e.name)),e.name));
                emitStructAddr(e);
                int d=temp();emit(loadGlobalT(d,f->ty));   // LDR <T>d, [X16]
                // An i32 field read into an i64 context is sign-extended, exactly
                // like an i32 local (see Expr::Var): the 32-bit load zeroes the
                // upper half of X, and a negative field would otherwise widen
                // into a huge positive i64.
                if(tyIs64(want)&&tyNeedsSignExtend64(f->ty))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                return d;
            }
            case Expr::AddrOf:{
                emitStructAddr(*e.a);
                int d=temp();emit(movX(d,kGlobalBase));return d;
            }
            case Expr::StructLit:
                throw Error("a struct literal can only appear as the initializer of a struct variable or field");
            case Expr::Index:{
                // v0.23.31-dev: a subscript on a subscript — `a[i][j]`,
                // `s.xs[i][j]` — or a subscript on a multi-dimensional array
                // that stops at a row — `a[i]` on an `i32[2][3]`. Both are
                // levels of one chain, and the chain's own address
                // computation answers both: a level short of the elements
                // *is* the row's address, and the innermost level reads
                // through it. A one-dimensional array is a single level that
                // always reaches the elements, and it keeps the emission
                // order it has always had, below.
                IndexChain ch;
                if(indexChainOf(e,ch)&&((e.name.empty()&&e.a->k==Expr::Index)||ch.level+1<ch.dims->size())){
                    emitIndexAddr(e);
                    // The value of a row address is the address itself, not a
                    // load through it.
                    if(ch.level+1<ch.dims->size()){
                        int d=temp();emit(movX(d,kGlobalBase));   // MOV Xd, X16
                        return d;
                    }
                    const Ty elem=ch.elem;
                    if(tyIsStruct(elem))
                        throw Error("cannot use a whole struct as a value: '"+chainBaseName(e)+"[...]' (read its fields, or pass &"+chainBaseName(e)+"[i])");
                    int d=temp();emit(loadGlobalT(d,elem));
                    if(tyIs64(want)&&tyNeedsSignExtend64(elem))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                    return d;
                }
                // v0.23.29-dev: a struct array field element (`s.xs[i]`) — the
                // base is a Field and the index lives in `b`. A scalar, bool or
                // ptr element reads at its own width; a struct element has no
                // register form, refused exactly as a struct variable is.
                if(e.a->k==Expr::Field){
                    // base is a struct or ptr<S> lvalue -- never arithmetic
                    const StructField* af=arrayFieldOf(e.a->a->type,*e.a);
                    if(af){
                        const Ty elem=af->ty;
                        if(tyIsStruct(elem))
                            throw Error("cannot use a whole struct as a value: '"+e.a->name+"[...]' (read its fields, or pass &"+e.a->name+"[i])");
                        emitElemAddrField(*e.a,*e.b);
                        int d=temp();emit(loadGlobalT(d,elem));
                        if(tyIs64(want)&&tyNeedsSignExtend64(elem))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                        return d;
                    }
                }
                // v0.23.34-dev: `(&arr)[i]` — an Index whose base is an
                // expression, so the base rides in `a` and the subscript in
                // `b`. (A named base keeps `name` and puts the subscript in
                // `a`: that shape reaches emitElemAddr below, which strides at
                // the slot's element type.) Reached for an `&` base and for no
                // other — postfix() lets `[` follow a Field, an Index or an
                // `&` — and naming which shape this is keeps a future one from
                // falling into the named-array path by accident.
                if(e.name.empty()&&e.a->k!=Expr::Index){
                    // base is an '&' or a ptr expression -- never arithmetic
                    const Ty at=e.a->type;
                    if(tyIsPtrToElem(at)){
                        const Ty elem=ptrElemType(at);
                        if(tyIsStruct(elem))
                            throw Error("cannot use a whole struct as a value: read its fields, or pass &a[i]");
                        emitPtrElemAddr(*e.a,*e.b,elem);
                        int d=temp();emit(loadGlobalT(d,elem));
                        if(tyIs64(want)&&tyNeedsSignExtend64(elem))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                        return d;
                    }
                }
                if(exprIsPtr(*e.a))throw Error("pointer indexing is not supported yet");
                // v0.23.28-dev: the element type is the array's declared one —
                // a bool, a ptr or a struct no less than an integer — and the
                // address is the shared emitElemAddr. A struct element has no
                // register form, so reading one as a value is refused here
                // exactly as reading a struct variable is.
                const Ty elem=elementTypeOf(e.name);
                if(tyIsStruct(elem))
                    throw Error("cannot use a whole struct as a value: '"+e.name+"[...]' (read its fields, or pass &"+e.name+"[i])");
                emitElemAddr(e.name,*e.a);
                int d=temp();emit(loadGlobalT(d,elem));
                // An i32 element read into an i64 context is sign-extended,
                // like an i32 local and an i32 struct field.
                if(tyIs64(want)&&tyNeedsSignExtend64(elem))emit(0x93407c00u|(uint32_t(d)<<5)|uint32_t(d));
                return d;
            }
            case Expr::Neg:{
                if(tyIsFloat(exprType(*e.a))){
                    const Ty ft=exprType(*e.a);
                    int a=gen(*e.a,ft);
                    emit((ft==Ty::F64?0x1e614000u:0x1e214000u)|(uint32_t(a)<<5)|uint32_t(a)); // FNEG D/Sd
                    return a;
                }
                if(exprIsPtr(*e.a))throw Error("pointer arithmetic is not supported yet");
                int a=gen(*e.a,want);
                // SUB Wd, WZR, Wa / SUB Xd, XZR, Xa — the 64-bit form when the
                // result is headed for an i64 slot, so -1 stays -1.
                emit((tyIs64(want)?0xcb0003e0u:0x4b0003e0u)|(uint32_t(a)<<16)|uint32_t(a));
                return a;
            }
            case Expr::Eq:case Expr::Ne:case Expr::Lt:case Expr::Le:case Expr::Gt:case Expr::Ge:
                // Comparisons are ordinary bool expressions now: materialize 0/1
                // (CMP + CSET) so a comparison can be stored, returned, or combined.
                return genBool(e);
            case Expr::And:case Expr::Or:case Expr::Not:
                return genBool(e);
            // ---------------------------------------------------------------
            // v0.23.17-dev (round 1): `%`, shifts, bitwise ops, `?:`.
            // Every encoding below was read off `aarch64-linux-gnu-gcc -O2`
            // output for the equivalent C expression, not derived by hand.
            // ---------------------------------------------------------------
            // `a % b` is SDIV followed by MSUB — `a - (a/b)*b`, which is
            // exactly what a C compiler emits (no remainder instruction exists).
            case Expr::Mod:{
                const Ty ta=exprType(*e.a),tb=exprType(*e.b);
                const bool wide=wideOp(want,ta,tb,*e.a,*e.b);
                const Ty opWant=wide?Ty::I64:want;
                // Each operand widens itself when it is asked for i64 — see
                // the width rules above the emit helpers — so there is
                // deliberately no SXTW here.
                int a=gen(*e.a,opWant),b=gen(*e.b,opWant);
                const bool isUnsigned=opIsUnsigned(ta,tb);
                int q=temp();
                emit(((wide?0x9ac00000u:0x1ac00000u)|(isUnsigned?0x800u:0xc00u))
                     |(uint32_t(b)<<16)|(uint32_t(a)<<5)|uint32_t(q));   // SDIV/UDIV Qq, Wa, Wb
                // MSUB Wa, Qq, Wb, Wa  ==  a - q*b.  Rm<<16, Ra<<10, Rn<<5, Rd.
                emit((wide?0x9b008000u:0x1b008000u)|(uint32_t(b)<<16)|(uint32_t(a)<<10)|(uint32_t(q)<<5)|uint32_t(a));
                releaseTemp(q);releaseTemp(b);
                return a;
            }
            // `>>` is ASR for a signed left operand and LSR for an unsigned one:
            // the arithmetic/logical distinction is a property of the value
            // being shifted, not of the count, so it is decided here.
            case Expr::Shl: case Expr::Shr:{
                const Ty ta=exprType(*e.a);
                const bool wide=tyIs64(want)||tyIs64(ta)||constExceedsI32(*e.a);
                const Ty opWant=wide?Ty::I64:want;
                int a=gen(*e.a,opWant),b=gen(*e.b);
                uint32_t base=wide?0x9ac02000u:0x1ac02000u;               // LSL (register)
                if(e.k==Expr::Shr)base|=(tyIsUnsigned(ta)?0x400u:0x800u); // LSR / ASR
                emit(base|(uint32_t(b)<<16)|(uint32_t(a)<<5)|uint32_t(a));
                releaseTemp(b);
                return a;
            }
            case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:{
                const Ty ta=exprType(*e.a),tb=exprType(*e.b);
                const bool wide=wideOp(want,ta,tb,*e.a,*e.b);
                const Ty opWant=wide?Ty::I64:want;
                // Size2: add/sub a small literal rides the
                // immediate form instead of a mov temporary. At
                // narrow width the magnitude must be exact in
                // 32 bits, as in emitCmpLiteral.
                if(e.k==Expr::Add||e.k==Expr::Sub){
                    uint64_t mag=0;bool neg=false;
                    uint32_t imm=0,shift=0;
                    if(literalMagnitude(*e.b,mag,neg)&&
                       (wide||mag<=0x7fffffffull||
                        (neg&&mag==0x80000000ull))&&
                       imm12Shifted(mag,imm,shift)){
                        int a=gen(*e.a,opWant);
                        const bool sub=(e.k==Expr::Sub)!=neg;
                        emit((wide?0x80000000u:0u)|
                             (sub?0x51000000u:0x11000000u)|
                             (shift<<22)|(imm<<10)|
                             (uint32_t(a)<<5)|uint32_t(a));
                        return a;
                    }
                }
                int a=gen(*e.a,opWant),b=gen(*e.b,opWant);
                uint32_t base;
                if(e.k==Expr::BitAnd)     base=wide?0x8a000000u:0x0a000000u;   // AND
                else if(e.k==Expr::BitOr) base=wide?0xaa000000u:0x2a000000u;   // ORR
                else                      base=wide?0xca000000u:0x4a000000u;   // EOR
                emit(base|(uint32_t(b)<<16)|(uint32_t(a)<<5)|uint32_t(a));
                releaseTemp(b);
                return a;
            }
            // `~x` is ORN with the zero register, which is what `mvn` is.
            case Expr::BitNot:{
                const Ty ta=exprType(*e.a);
                const bool wide=tyIs64(want)||tyIs64(ta)||constExceedsI32(*e.a);
                const Ty opWant=wide?Ty::I64:want;
                int a=gen(*e.a,opWant);
                emit((wide?0xaa200000u:0x2a200000u)|(uint32_t(a)<<16)|(31u<<5)|uint32_t(a)); // ORN Wa, WZR, Wa
                return a;
            }
            // v0.23.48-dev, widened by v0.23.60-dev: `T(x)` — an explicit
            // conversion. The operand is generated at the *target* width first,
            // so a narrower source is widened with its own signedness before any
            // narrowing: an i32 into a u64 slot sign-extends on load (which is
            // what `(u64)(i32)-1 == 18446744073709551615` rests on), and a
            // u8/u16/u32 zero-extends through its load form. Only when the source
            // is wider than the target is a normalization emitted: take the low
            // bits and read them back the way the target type would.
            //
            // v0.23.60-dev extends the source and target past the integers. Every
            // integer <-> integer case is unchanged; the new directions are all
            // bit reinterpretations, so generating the operand at the target
            // width is the whole of most of them:
            //   - bool -> integer : a bool is already a 0/1 i32, carried at the
            //     target width like any other integer; no extra instruction.
            //   - integer -> ptr  : the integer is materialized at 64 bits (an
            //     i32 sign-extends into the address, a u32 zero-extends), which
            //     is exactly the address `(ptr)x` means.
            //   - ptr -> integer   : wf (8) > wt for every narrow integer, so the
            //     UXTB/UXTH/UXTW/SXTW below reinterpret the low bytes — the C
            //     `(i32)ptr` reading of the address, high bit and all.
            //   - ptr -> ptr       : both 64 bits, nothing emitted.
            // The one non-trivial direction is integer -> bool, normalized to 0/1
            // below, because a bool is a 0/1 i32 and the consumer expects exactly
            // that, not the raw nonzero pattern.
            case Expr::Cast:{
                const Ty from=exprType(*e.a);
                // v0.23.77-dev: the float conversions. int -> f64 is SCVTF (the
                // integer's signedness picks the X or W source), f64 -> int is
                // FCVTZS (truncation toward zero, as C's cast does), and f64 -> f64
                // emits nothing.
                if(tyIsFloat(e.ty)){
                    const bool toDouble=(e.ty==Ty::F64);
                    if(tyIsFloat(from)){
                        if(from==e.ty)return gen(*e.a,e.ty);
                        int a=gen(*e.a,from);
                        // FCVT Dd,Sn (0x1e22c000) widens, FCVT Sd,Dn (0x1e624000) narrows.
                        emit((toDouble?0x1e22c000u:0x1e624000u)|(uint32_t(a)<<5)|uint32_t(a));
                        return a;
                    }
                    if(!tyIsInteger(from)&&from!=Ty::Bool)
                        throw Error("cannot cast "+tyNameFull(from)+" to "+tyNameFull(e.ty));
                    int a=gen(*e.a,from);
                    // SCVTF Dd/Wd: bit 22 is the double form; S adds nothing.
                    emit(((tyIs64(from)?0x9e220000u:0x1e220000u)|(toDouble?0x00400000u:0u))|(uint32_t(a)<<5)|uint32_t(a));
                    return a;
                }
                if(tyIsFloat(from)){
                    if(!tyIsInteger(e.ty))throw Error("a floating-point value casts only to an integer or to another float");
                    int a=gen(*e.a,from);
                    // FCVTZS: bit 22 selects the double source, sf selects the 64-bit result.
                    emit((tyIs64(e.ty)?0x9e380000u:0x1e380000u)|((from==Ty::F64)?0x00400000u:0u)|(uint32_t(a)<<5)|uint32_t(a));
                    if(e.ty==Ty::I8)                      emit(0x13001c00u|(uint32_t(a)<<5)|uint32_t(a)); // SXTB Wa, Wa
                    else if(e.ty==Ty::I16)                emit(0x13003c00u|(uint32_t(a)<<5)|uint32_t(a)); // SXTH Wa, Wa
                    else if(e.ty==Ty::U8||e.ty==Ty::Char) emit(0x53001c00u|(uint32_t(a)<<5)|uint32_t(a));
                    else if(e.ty==Ty::U16)                emit(0x53003c00u|(uint32_t(a)<<5)|uint32_t(a));
                    if(tyIs64(want)&&tyNeedsSignExtend64(e.ty))emit(0x93407c00u|(uint32_t(a)<<5)|uint32_t(a));
                    return a;
                }
                int a=gen(*e.a,e.ty);
                // integer -> bool : (x != 0) ? 1 : 0. `a` holds the integer;
                // CMP+SETF (CSET W, ne) writes 1 when it is nonzero, 0 otherwise
                // — the same 0/1 a bool comparison produces, so a stored,
                // returned or combined `(bool)x` agrees with `(x != 0)`. gen
                // carries `a` at its i32/i64 width, so a single compare against
                // zero is the whole normalization.
                if(e.ty==Ty::Bool){
                    // v0.23.62-dev: compare at the operand's own width. `a`
                    // carries a 64-bit source in its full width, so a 32-bit
                    // CMP called 0x1_0000_0000 zero and `(bool)` of any value
                    // whose low half is zero answered false. emitCondition has
                    // always picked the width this way.
                    emit(tyIs64(from)?cmpZeroX(a):cmpZero(a));
                    emit(csetBool(a,1));   // CSET Wa, ne  -> 1 when a != 0
                    return a;
                }
                const uint32_t wf=tySize(from),wt=tySize(e.ty);
                if(wf>wt){
                    if(e.ty==Ty::U8||e.ty==Ty::Char) emit(0x53001c00u|(uint32_t(a)<<5)|uint32_t(a)); // UXTB Wa, Wa
                    else if(e.ty==Ty::U16) emit(0x53003c00u|(uint32_t(a)<<5)|uint32_t(a)); // UXTH Wa, Wa
                    else if(e.ty==Ty::U32) emit(0x2a0003e0u|(uint32_t(a)<<16)|uint32_t(a)); // MOV Wa, Wa (the UXTW form)
                    else if(e.ty!=Ty::I8&&e.ty!=Ty::I16)
                        emit(0x93407c00u|(uint32_t(a)<<5)|uint32_t(a)); // SXTW Xa, Wa
                }
                if(e.ty==Ty::I8)emit(0x13001c00u|(uint32_t(a)<<5)|uint32_t(a)); // SXTB Wa, Wa
                else if(e.ty==Ty::I16)emit(0x13003c00u|(uint32_t(a)<<5)|uint32_t(a)); // SXTH Wa, Wa
                // Answer at the width the consumer asked for, the way every
                // other producer does: a Var load sign-extends an i32 into an
                // i64 context, a BinOp reruns itself at 64 bits (wideOp), a
                // literal materialises at full width. A cast that stops at 32
                // bits leaves the upper half zeroed — the correct u32/u16/u8
                // reading of those bits, but not the i32 one, so an i32 cast
                // consumed at 64 bits extends here. The SXTW above already
                // answered at 64 bits when it ran (and only it did).
                if(tyIs64(want)&&tyNeedsSignExtend64(e.ty)&&!(wf>wt&&e.ty==Ty::I32))
                    emit(0x93407c00u|(uint32_t(a)<<5)|uint32_t(a)); // SXTW Xa, Wa
                return a;
            }
            // `c ? x : y`. One result register is allocated before either arm,
            // so both arms write into it with a MOV and the allocator's LIFO
            // discipline holds across the branch — the same shape genBool uses
            // for && / ||.
            case Expr::Cond:{
                if(!exprIsBool(*e.a))throw Error("the condition of '?:' must be a bool expression");
                // The arms are generated at the width the conditional's *result*
                // is consumed at, not at the type the first arm happens to have:
                // every literal is statically i32, so `let q: i64 = c ? 0 : -5`
                // used to materialize -5 at 32 bits and move it with MOV W,
                // leaving 4294967291 in the i64 slot — and a literal that does
                // not fit in 32 bits was truncated before it ever got there.
                // Typed IR (P3.1 follow-up): the conditional's own resolved
                // type (its two arms agree) instead of recomputing exprType.
                const Ty armTy=tyIs64(want)?Ty::I64:e.type;
                const bool wide=tyIs64(armTy);
                // A float arm lives in the FP bank: the result
                // move is FMOV, not the integer MOV (which left
                // the result temporary's D/S register stale).
                int t=temp();
                auto moveArm=[&](int from){
                    if(tyIsFloat(armTy))
                        emit((armTy==Ty::F64?0x1e604000u:0x1e204000u)|(uint32_t(from)<<5)|uint32_t(t));
                    else
                        emit((wide?0xaa0003e0u:0x2a0003e0u)|(uint32_t(from)<<16)|uint32_t(t)); // MOV Tt, Wx
                };
                size_t toElse;const int cond=emitCondition(*e.a,toElse);
                int x=gen(*e.b,armTy);
                moveArm(x);
                releaseTemp(x);
                size_t toEnd=code.size();emit(0);
                patchCond(toElse,cond,code.size());
                int y=gen(*e.args[0],armTy);
                moveArm(y);
                releaseTemp(y);
                patchBranch(toEnd,code.size());
                return t;
            }
            default:{
                const bool ap=exprIsPtr(*e.a),bp=exprIsPtr(*e.b);
                if((e.k==Expr::Add && ap!=bp)||(e.k==Expr::Sub && ap&&!bp)) {
                    // Size2: ptr +/- small literal rides the ADD/SUB
                    // immediate (the offset is a byte count, sign
                    // folded into the opcode), no mov temporary.
                    {
                        const Expr& lit=ap?*e.b:*e.a;
                        uint64_t mag=0;bool neg=false;
                        uint32_t imm=0,shift=0;
                        if(literalMagnitude(lit,mag,neg)&&
                           imm12Shifted(mag,imm,shift)){
                            int a=gen(ap?*e.a:*e.b);
                            const bool sub=(e.k==Expr::Sub)!=neg;
                            emit((sub?0xd1000000u:0x91000000u)|
                                 (shift<<22)|(imm<<10)|
                                 (uint32_t(a)<<5)|uint32_t(a));
                            return a;
                        }
                    }
                    int a=gen(*e.a),b=gen(*e.b);
                    // ADD/SUB Xd, Xn, Wm, SXTW: byte offset, sign-extended from i32.
                    // For i32 + ptr, swap operands so the pointer is always Xn.
                    const uint32_t base=e.k==Expr::Sub?0xcb20c000u:0x8b20c000u;
                    if(ap){
                        // p +/- offset: write result over p, then release offset.
                        emit(base|(uint32_t(b)<<16)|(uint32_t(a)<<5)|uint32_t(a));
                        releaseTemp(b);
                        return a;
                    }
                    // offset + p: write result over the lower temporary so LIFO release
                    // remains valid; destination may alias the offset source.
                    emit(base|(uint32_t(a)<<16)|(uint32_t(b)<<5)|uint32_t(a));
                    releaseTemp(b);
                    return a;
                }
                if(e.k==Expr::Sub && ap && bp){
                    // v0.23.57-dev: pointer difference. The byte gap in X, then
                    // divide by the element stride — the very stride emitElemAddr
                    // scales an index by — so `p - q` agrees with `&p[n] - &p[0]`.
                    // A power-of-two stride folds into an arithmetic shift; a
                    // struct stride (not a power of two) needs a signed divide.
                    int a=gen(*e.a),b=gen(*e.b);
                    emit(0xcb000000u|(uint32_t(b)<<16)|(uint32_t(a)<<5)|uint32_t(a)); // SUB Xa, Xa, Xb (byte gap)
                    const Ty elem=ptrStrideType(exprType(*e.a));
                    const int sh=elemShiftOf(elem);
                    if(sh>0){
                        // signed element count: ASR Xa, Xa, #sh
                        emit(0x93400000u|(uint32_t(sh)<<16)|0xfc00u|(uint32_t(a)<<5)|uint32_t(a));
                    } else if(sh==0){
                        // 1-byte stride (u8): the byte gap already is the count
                    } else {
                        // non-power-of-two stride (struct): SDIV Xa, Xa, Xw
                        int w=temp();emitMov64(w,tySize(elem));          // MOVZ/MOVK Xw, #sizeof(elem)
                        emit(0x9ac00c00u|(uint32_t(w)<<16)|(uint32_t(a)<<5)|uint32_t(a)); // SDIV Xa, Xa, Xw (signed)
                        releaseTemp(w);
                    }
                    releaseTemp(b);
                    return a;
                }
                if(ap||bp)throw Error("invalid pointer arithmetic: expected ptr +/- i32 or i32 + ptr");
                const Ty ta=exprType(*e.a),tb=exprType(*e.b);
                // v0.23.77-dev: f64 arithmetic on the FP bank. The destination
                // aliases the left operand so the temporary is released once, the
                // same shape the integer path uses.
                if(tyIsFloat(ta)||tyIsFloat(tb)){
                    if(!(ta==tb&&tyIsFloat(ta)))
                        throw Error("floating-point arithmetic needs two operands of the same type");
                    const Ty ft=ta;
                    const bool ca=exprHasCall(*e.a), cb=exprHasCall(*e.b);
                    // v0.23.77-dev: bit 22 of the FP data-processing base selects
                    // double (1) over single (0); everything else is shared.
                    const uint32_t wide=(ft==Ty::F64)?0x00400000u:0u;
                    const uint32_t fop=e.k==Expr::Add?(0x1e202800u|wide):
                                        e.k==Expr::Sub?(0x1e203800u|wide):
                                        e.k==Expr::Mul?(0x1e200800u|wide):(0x1e201800u|wide);
                    // v0.23.77-dev: a call clobbers d0-d7, so a double that must
                    // live across one is parked in the frame gap the integer spill
                    // area leaves (4000..4032, four slots). The side with the call
                    // is evaluated first whenever only one has a call; both sides
                    // calling parks the left result for the second call.
                    if(ca&&cb){
                        if(floatSpillDepth>=4)
                            throw Error("an f64 expression nests calls more than four levels deep in one operator");
                        const uint32_t slot=4000u+uint32_t(floatSpillDepth)*8u;
                        ++floatSpillDepth;
                        int fa=gen(*e.a,ft);
                        // v0.23.80-dev (P1-8): the float spill gap (4000..4032)
                        // is frame infrastructure like the integer spill area —
                        // record the park so a compact frame rebases it instead
                        // of leaving [SP, #4000] outside the shrunken frame.
                        const bool outerRec=recordingScratch;recordingScratch=true;
                        storeStackOff(fa,slot,ft);
                        releaseTemp(fa);
                        int fb=gen(*e.b,ft);
                        int d=temp();
                        loadStackOff(d,slot,ft);
                        recordingScratch=outerRec;
                        // The result lands in the lower temporary so the
                        // higher one can be released first (the pool is LIFO).
                        // Rn is the parked left operand (d), Rm the right
                        // (fb): FSUB/FDIV are not commutative, and the
                        // swapped fields computed b-a (HUI P0 2026-12-21:
                        // 内宽=宽-左内边距-右内边距 came back 411).
                        emit(fop|(uint32_t(fb)<<16)|(uint32_t(d)<<5)|uint32_t(fb));
                        releaseTemp(d);
                        --floatSpillDepth;
                        return fb;
                    }
                    if(cb){
                        int fb=gen(*e.b,ft);
                        int fa=gen(*e.a,ft);
                        // Rn=fa (left), Rm=fb (right), Rd=fb: a-b, not
                        // b-a (same swapped-field bug as above).
                        emit(fop|(uint32_t(fb)<<16)|(uint32_t(fa)<<5)|uint32_t(fb));
                        releaseTemp(fa);
                        return fb;
                    }
                    int fa=gen(*e.a,ft);
                    int fb=gen(*e.b,ft);
                    emit(fop|(uint32_t(fb)<<16)|(uint32_t(fa)<<5)|uint32_t(fa));
                    releaseTemp(fb);
                    return fa;
                }
                const bool wide=wideOp(want,ta,tb,*e.a,*e.b);
                const Ty opWant=wide?Ty::I64:want;
                // Size2: add/sub a small literal rides the
                // immediate form instead of a mov temporary. At
                // narrow width the magnitude must be exact in
                // 32 bits, as in emitCmpLiteral.
                if(e.k==Expr::Add||e.k==Expr::Sub){
                    uint64_t mag=0;bool neg=false;
                    uint32_t imm=0,shift=0;
                    if(literalMagnitude(*e.b,mag,neg)&&
                       (wide||mag<=0x7fffffffull||
                        (neg&&mag==0x80000000ull))&&
                       imm12Shifted(mag,imm,shift)){
                        int a=gen(*e.a,opWant);
                        const bool sub=(e.k==Expr::Sub)!=neg;
                        emit((wide?0x80000000u:0u)|
                             (sub?0x51000000u:0x11000000u)|
                             (shift<<22)|(imm<<10)|
                             (uint32_t(a)<<5)|uint32_t(a));
                        return a;
                    }
                }
                int a=gen(*e.a,opWant),b=gen(*e.b,opWant);
                // sf (bit 31) selects the 64-bit form of each instruction.
                // Division picks UDIV when the promoted result type is
                // unsigned (F-07): bit 10 is what separates UDIV from SDIV,
                // and this is the only place the two differ. The same
                // opIsUnsigned answer drives the comparison condition codes.
                uint32_t base;
                if(e.k==Expr::Add)      base=wide?0x8b000000u:0x0b000000u;
                else if(e.k==Expr::Sub) base=wide?0xcb000000u:0x4b000000u;
                else if(e.k==Expr::Mul) base=wide?0x9b007c00u:0x1b007c00u;
                else base=(wide?0x9ac00000u:0x1ac00000u)|((opIsUnsigned(ta,tb))?0x800u:0xc00u);
                // The destination aliases the left operand, reducing temporary pressure.
                emit(base|(uint32_t(b)<<16)|(uint32_t(a)<<5)|uint32_t(a));
                releaseTemp(b);
                return a;
            }
        }
    }
    // -----------------------------------------------------------------------
    // Structs (v0.23.5-dev, P3.3)
    //
    // A struct value never sits in a register: it lives in memory and is
    // referred to by address. Every operation is therefore an address
    // computation followed by a load, a store, or a copy — which is also how
    // the AAPCS64 classifies composites, so the same address serves the
    // by-value and by-pointer ABIs below.
    // -----------------------------------------------------------------------
    // Frame bytes the compiler keeps for itself, above the variable slots
    // (0..4000), the temporary spill area (4080..) and the argument scratch
    // area (4160..8024, claimed per call — v0.23.83-dev): a slot per nesting
    // level while an aggregate literal is being stored, one register saved
    // across a copy, and the hidden result pointer of a function returning a
    // struct larger than 16 bytes.
    static constexpr uint32_t kDstScratchBase   = 8024;   // 4 levels x 8 bytes
    static constexpr uint32_t kStoreScratchBase = 8064;   // 8 levels x 8 bytes
    static constexpr uint32_t kCopyScratch      = 8152;
    static constexpr uint32_t kSretSlot         = 8160;
    // Where a struct return of at most 16 bytes is staged: it is built in
    // memory (a field at a time, or by a copy) and only then loaded into X0
    // and X1, because building it can clobber both.
    static constexpr uint32_t kRetBuf           = 8168;   // 16 bytes
    // How many eight-byte registers one argument of this type takes under
    // AAPCS64. A non-HFA composite is classified by size alone: 1..8 bytes
    // is one register, 9..16 is two, and anything larger never travels in
    // registers at all.
    static uint32_t aapcs64Slots(Ty t){ return (tyIsStruct(t)&&tySize(t)>8u)?2u:1u; }
    // AAPCS64 homogeneous floating-point aggregate (HFA): a composite
    // whose flattened members are 1..4 values of one floating-point
    // type. It travels in consecutive S/D registers (v0-v7 bank),
    // never in the integer bank and never by indirect copy — four
    // doubles are 32 bytes and still register-passed. Nested structs
    // and array fields flatten in declaration order; a union is not
    // an HFA here (its members overlap, so the flattened-member rule
    // does not apply the same way). Classification checked against
    // aarch64-linux-gnu-gcc probes (2026-12-20): {double,double} in
    // d0/d1, {float,float,float} in s0/s1/s2 and 16 stack bytes when
    // spilled, a partial-register HFA spilling whole with NSRN
    // pinned to 8, {double,long} (non-HFA) in an X register pair.
    struct HfaInfo { bool is=false; Ty elem=Ty::F64; int count=0; uint32_t offsets[4]={0,0,0,0}; };
    static bool hfaFlatten(int sid,uint32_t base,Ty& elem,int& count,uint32_t* offsets,int depth){
        if(depth>8)return false;
        const StructDef& sd=structOf(sid);
        if(sd.isUnion||sd.fields.empty())return false;
        for(const StructField& f:sd.fields){
            const uint64_t n=f.dims.empty()?(f.len?f.len:1u):dimsProduct(f.dims);
            if(n==0||n>4)return false;
            for(uint64_t i=0;i<n;++i){
                const uint32_t off=base+f.offset+uint32_t(i)*tySize(f.ty);
                if(tyIsStruct(f.ty)){
                    if(!hfaFlatten(f.ty.sid,off,elem,count,offsets,depth+1))return false;
                }else if(tyIsFloat(f.ty)){
                    if(count==0)elem=f.ty;
                    else if(elem!=f.ty)return false;
                    if(count>=4)return false;
                    offsets[count++]=off;
                }else return false;
            }
        }
        return count>0;
    }
    static HfaInfo hfaOf(Ty t){
        HfaInfo h;
        if(!tyIsStruct(t))return h;
        Ty elem=Ty::F64;int count=0;uint32_t offsets[4]={0,0,0,0};
        if(!hfaFlatten(t.sid,0,elem,count,offsets,0))return h;
        h.is=true;h.elem=elem;h.count=count;
        for(int i=0;i<count;++i)h.offsets[i]=offsets[i];
        return h;
    }
    // A composite too large for two registers: passed as a pointer to a
    // caller-made copy, and returned through the hidden pointer in X8.
    // An HFA is exempt however large it is (four doubles: 32 bytes in
    // d0-d3).
    static bool structInMemory(Ty t){ return tyIsStruct(t)&&tySize(t)>16u&&!hfaOf(t).is; }
    // Bytes one argument occupies, in the scratch grid and on the stack: a
    // register pair takes sixteen, and a memory composite only the eight of
    // the address that replaces it. An HFA occupies its size rounded up
    // to eight ({float,float,float} spills into a 16-byte stack slot).
    static uint32_t argBytes(Ty t){
        if(hfaOf(t).is)return (tySize(t)+7u)&~uint32_t(7u);
        return structInMemory(t)?8u:aapcs64Slots(t)*8u;
    }
    // Where every argument lands, under AAPCS64. One definition, shared by the
    // caller that marshals the arguments and the callee that receives them, so
    // the two cannot disagree about which register holds which value.
    //
    // No Aster type is aligned to 16, so a two-register composite is *not*
    // forced to start at an even-numbered register: aarch64-linux-gnu-gcc was
    // checked on `f(i32, struct{3 x i32}, struct{3 x i32})` and takes the two
    // composites at x1/x2 and x3/x4. A composite larger than 16 bytes is
    // replaced by a pointer to a caller-made copy wherever it ends up — even
    // on the stack, where it is an eight-byte slot holding that address.
    // v0.23.83-dev (limits batch 1): the four arrays used to be fixed
    // 32-element tables, which is what the 32-argument cap was guarding.
    // They are vectors sized to the call now, so an argument list of any
    // length lays out — the register/stack assignment below is unchanged.
    struct ArgLayout {
        std::vector<int> reg;            // first integer register, or -1 (stack, or an f64)
        std::vector<int> fp;             // v0.23.77-dev: first FP register for an f64, or -1
        std::vector<int> count;          // 1 or 2 registers
        std::vector<uint32_t> stackOff;  // byte offset in the incoming stack area
        uint32_t stackBytes;             // the area's size, rounded up to 16
    };
    static ArgLayout layoutArgs(const std::vector<Ty>& ts,size_t n){
        ArgLayout l{};
        l.reg.assign(n,-1);l.fp.assign(n,-1);l.count.assign(n,1);l.stackOff.assign(n,0);
        int ngrn=0,fpreg=0;uint32_t nsaa=0;
        for(size_t i=0;i<n;++i){
            const Ty t=i<ts.size()?ts[i]:Ty::I32;
            // An HFA takes consecutive FP registers for all its
            // members, or spills whole to the stack when they do
            // not all fit — never split across the boundary — and
            // a spill pins NSRN to 8 so every later FP argument
            // also goes to the stack (AAPCS64 C.12/C.13, the FP
            // twin of the integer rule below; gcc probe: seven
            // doubles then {float,float} puts the pair and the
            // following double on the stack, a following long
            // still in x0).
            const HfaInfo hfa=hfaOf(t);
            if(hfa.is){
                if(fpreg+hfa.count<=8){l.fp[i]=fpreg;l.count[i]=hfa.count;fpreg+=hfa.count;}
                else { fpreg=8;l.stackOff[i]=nsaa;nsaa+=argBytes(t); }
                continue;
            }
            // v0.23.77-dev: an f64 argument takes the next d register, allocated
            // independently of the integer bank (AAPCS64: v0-v7 for the first
            // eight FP arguments, x0-x7 for the integers). Past eight it goes on
            // the stack in the same area the integer stack arguments use.
            if(tyIsFloat(t)){
                if(fpreg<8){l.fp[i]=fpreg;++fpreg;}
                else { l.stackOff[i]=nsaa;nsaa+=8u; }
                continue;
            }
            const int need=structInMemory(t)?1:int(aapcs64Slots(t));
            if(ngrn+need<=8){l.reg[i]=ngrn;l.count[i]=need;ngrn+=need;}
            else {
                // v0.23.73-dev (F-01): AAPCS64 C.12 — once an argument cannot
                // be allocated to registers, NGRN is set to 8 and *every*
                // remaining argument goes on the stack. Without this, a
                // 9..16-byte aggregate in slot 7 (ngrn=7, need=2) was put on
                // the stack but left ngrn=7: a following scalar landed in x7,
                // and the aggregate itself was written by neither the register
                // loop (it stops at i<8 and skips reg<0) nor the old stack
                // loop (it started at i=8). The callee then read uninitialised
                // bytes and the argument was lost entirely.
                ngrn=8;
                l.stackOff[i]=nsaa;nsaa+=argBytes(t);
            }
        }
        l.stackBytes=(nsaa+15u)&~uint32_t(15u);
        return l;
    }
    // ADD Xd, Xn, #imm — a plain 12-bit byte offset (sh = 0).
    static uint32_t addImm(int dst,int src,uint32_t imm){
        if(imm>4095)throw Error("internal compiler error: struct offset exceeds the add-immediate range");
        return 0x91000000u|(imm<<10)|(uint32_t(src)<<5)|uint32_t(dst);
    }
    // The same addition for an offset one ADD immediate cannot reach: the
    // argument scratch area and the return buffer both sit above 4095, so the
    // offset is taken in chunks. Anything a pre-existing site used was already
    // in range, and still takes the single instruction it always took.
    void emitAddOff(int dst,int src,uint32_t off){
        if(off<=4095){emit(addImm(dst,src,off));return;}
        emit(addImm(dst,src,4095));
        uint32_t rest=off-4095;
        while(rest>4095){emit(addImm(dst,dst,4095));rest-=4095;}
        emit(addImm(dst,dst,rest));
    }
    // MOV Xd, Xn
    static uint32_t movX(int dst,int src){return 0xaa0003e0u|(uint32_t(src)<<16)|uint32_t(dst);}
    // One value of type `t` at [Xbase + off], where any of the four widths
    // may apply and off is a byte offset inside a struct.
    static uint32_t loadAtT(int reg,int base,uint32_t off,Ty t){
        if(t==Ty::F32)return 0xbd400000u|((off/4)<<10)|(uint32_t(base)<<5)|uint32_t(reg);   // LDR St
        if(t==Ty::F64)return 0xfd400000u|((off/8)<<10)|(uint32_t(base)<<5)|uint32_t(reg);   // LDR Dt
        if(tyIs64(t))return 0xf9400000u|((off/8)<<10)|(uint32_t(base)<<5)|uint32_t(reg);
        if(t==Ty::I8)return 0x39c00000u|(off<<10)|(uint32_t(base)<<5)|uint32_t(reg);         // LDRSB Wt
        if(t==Ty::I16)return 0x79c00000u|((off/2)<<10)|(uint32_t(base)<<5)|uint32_t(reg);   // LDRSH Wt
        if(t==Ty::U8||t==Ty::Char) return 0x39400000u|(off<<10)|(uint32_t(base)<<5)|uint32_t(reg);
        if(t==Ty::U16)return 0x79400000u|((off/2)<<10)|(uint32_t(base)<<5)|uint32_t(reg);
        return 0xb9400000u|((off/4)<<10)|(uint32_t(base)<<5)|uint32_t(reg);
    }
    static uint32_t storeAtT(int reg,int base,uint32_t off,Ty t){
        if(t==Ty::F32)return 0xbd000000u|((off/4)<<10)|(uint32_t(base)<<5)|uint32_t(reg);   // STR St
        if(t==Ty::F64)return 0xfd000000u|((off/8)<<10)|(uint32_t(base)<<5)|uint32_t(reg);   // STR Dt
        if(tyIs64(t))return 0xf9000000u|((off/8)<<10)|(uint32_t(base)<<5)|uint32_t(reg);
        if(t==Ty::I8||t==Ty::U8||t==Ty::Char) return 0x39000000u|(off<<10)|(uint32_t(base)<<5)|uint32_t(reg);
        if(t==Ty::I16||t==Ty::U16)return 0x79000000u|((off/2)<<10)|(uint32_t(base)<<5)|uint32_t(reg);
        return 0xb9000000u|((off/4)<<10)|(uint32_t(base)<<5)|uint32_t(reg);
    }
    // v0.23.73-dev (F-02): X16 += Widx * scale — the one scaling rule behind
    // both the innermost element index and an outer row stride.
    //
    // `ADD X16, X16, Widx, UXTW #sh` folds a power-of-two scale into one
    // instruction, but UXTW's imm3 is three bits and the extension is defined
    // only for sh = 0..4. The old code emitted it for every power of two:
    // sh = 5..7 are reserved encodings (QEMU raises SIGILL), and sh >= 8
    // carries into the option field, turning the add into LSL/UXTX so the
    // scale silently disappears. The non-power-of-two path was already exact
    // — a UMADDL with an explicit multiplier — so every scale that cannot be
    // folded now takes that same path. Keeping the decision in one function
    // also stops a 2^5 row stride and a 32-byte struct element from ever
    // disagreeing about how they are scaled. (UMADDL reads both operands as
    // the 32-bit values they are; the earlier MADD attempt used
    // `ADD Xt, XZR, Widx, UXTW #0` to widen the index, but in an *extended*
    // add Rn == 31 is SP and not XZR, so it added the stack pointer.)
    void emitScaledAdd(int idxReg,uint64_t scale){
        if(scale==0)return;                       // every dimension is at least 1
        if(scale>0xffffffffull)
            throw Error("internal compiler error: array row stride exceeds 32 bits");
        const bool pow2=(scale&(scale-1))==0;
        unsigned sh=0;uint64_t bit=1;
        if(pow2)while(bit<scale){bit<<=1;++sh;}
        if(pow2&&sh<=4){
            emit(0x8b200000u|(uint32_t(idxReg)<<16)|(0b010u<<13)|(uint32_t(sh)<<10)|(uint32_t(kGlobalBase)<<5)|uint32_t(kGlobalBase));
            return;
        }
        const int sz=temp();
        // MOVZ Wsz, #low / MOVK Wsz, #high, LSL #16 — a row stride is a
        // product of dimensions, which for a large global can pass 16 bits
        // (a 1000000-element i32 global strides by 4000000), so the low half
        // alone is not enough.
        emit(0x52800000u|((uint32_t(scale)&0xffffu)<<5)|uint32_t(sz));
        if(scale>>16)emit(0x72a00000u|(((uint32_t(scale)>>16)&0xffffu)<<5)|uint32_t(sz));
        emit(0x9ba00000u|(uint32_t(idxReg)<<16)|(uint32_t(kGlobalBase)<<10)|(uint32_t(sz)<<5)|uint32_t(kGlobalBase)); // UMADDL X16, Wsz, Widx, X16
        releaseTemp(sz);
    }
    // X16 += Widx * sizeof(elem) — the element scaling of `a[i]`.
    void emitElemIndex(int idxReg,Ty elem){
        emitScaledAdd(idxReg,tySize(elem));
    }
    // The address of one array element, left in X16 — shared by every path that
    // reaches an element (a read, a store, a field of one, &a[i]) so they
    // cannot disagree about the base, the scale or the bounds check. Three
    // bases: a local T[N] at its frame slot, a fixed-size global by ADRP+ADD,
    // and a ptr local — which since v0.23.34-dev strides at its element's real
    // width (the one-i32 stride for an untyped ptr, sizeof(T) for a ptr<T>).
    void emitElemAddr(const std::string& name,const Expr& index){
        const Ty elem=elementTypeOf(name);
        const int slot=lookup(name);
        if(slot>=0){
            if(localArrayLength.count(slot)){
                checkArrayBounds(name,index);
                const int r=gen(index);
                emitBoundsCheck(name,index,r);
                emitAddOff(kGlobalBase,31,arrayBaseOff(slot)); // ADD X16, SP, #base
                emitElemIndex(r,elem);
                releaseTemp(r);
                return;
            }
            if(pointerSlots.count(slot)&&pointerSlots.at(slot)){
                const int r=gen(index);
                // v0.23.36-dev: an array parameter remembers its length, so a single
                // subscript through it is bounds-checked exactly like a local array. A
                // plain pointer (a variable bound to &arr, or a ptr<S>) carries no
                // length and is left unchecked, as before.
                if(paramArrayLength.count(slot)){
                    checkArrayBounds(paramArrayLength.at(slot),index);
                    emitBoundsCheck(paramArrayLength.at(slot),index,r);
                }
                emit(loadVar64(kGlobalBase,slot));                       // LDR X16, [SP, #slot*8]
                // v0.23.34-dev: a typed pointer (an array parameter, or a
                // variable bound to `&arr`) strides at its element's real
                // width; a ptr<S> strides at sizeof(S), which is what `p + 1`
                // means for a pointer to a struct in the C it has to agree
                // with — a 12-byte V3 cannot be reached at four bytes; an
                // untyped one keeps the one-i32 stride it always had.
                const Ty st=slotType(slot);
                Ty pe=Ty::I32;
                if(tyIsPtrToElem(st))pe=ptrElemType(st);
                else if(tyIsPtrToStruct(st))pe=Ty::ofStruct(st.sid);
                emitElemIndex(r,pe);
                releaseTemp(r);
                return;
            }
            throw Error("cannot index non-array variable: "+std::string(name));
        }
        if(!globals.count(name))throw Error("unknown array: "+std::string(name));
        if(!arrayGlobals.count(name))throw Error("cannot index non-array global: "+std::string(name));
        checkArrayBounds(name,index);
        const int r=gen(index);
        emitBoundsCheck(name,index,r);
        emitGlobalAddress(name);
        emitElemIndex(r,elem);
        releaseTemp(r);
    }
    // v0.23.34-dev: the address of one element through a typed pointer, left
    // in X16 — `p[i]`, `(&arr)[i]`, a pointer returned by a call. The base is
    // any pointer expression (a frame slot, an `&arr`, a loaded pointer); its
    // value is the address, and the element stride is added by the same
    // emitElemIndex every named-array path uses, so a typed pointer cannot
    // stride differently from the array it came from. There is no length to
    // check against — a pointer does not know how many elements follow it.
    void emitPtrElemAddr(const Expr& base,const Expr& index,Ty elem){
        int r=gen(index);
        int p=gen(base);                       // the pointer value (64-bit address)
        emit(movX(kGlobalBase,p));releaseTemp(p);
        emitElemIndex(r,elem);                 // X16 += Widx * sizeof(elem)
        releaseTemp(r);
    }
    // v0.23.29-dev: the address of one element of a struct array field
    // (`s.xs[i]`), left in X16. The array field's own address — `structBase +
    // fieldOffset` — is exactly what emitStructAddr yields for the Field, and
    // the element stride is added by the same emitElemIndex the named-array path
    // uses, so a struct array field reads, writes and is addressed through one
    // shared scale. The bounds check uses the field's own length. `fbase` is the
    // Field expression (`s.xs`); `index` is the subscript.
    void emitElemAddrField(const Expr& fbase,const Expr& index){
        const StructField* f=arrayFieldOf(exprType(*fbase.a),fbase);
        const Ty elem=f->ty;
        const uint32_t len=f->len;
        checkArrayBounds(len,index);
        // v0.23.62-dev: the subscript is evaluated BEFORE the field's base
        // address — the order emitIndexAddr already documents and uses. A
        // subscript that reads a global materializes that global's address
        // into X16, which is where the field's base is about to go, so the old
        // order left the element address pointing at the wrong offset.
        int r=gen(index);
        emitStructAddr(fbase);                       // X16 = structBase + fieldOffset
        emitBoundsCheck(len,index,r);
        emitElemIndex(r,elem);                       // X16 += index * sizeof(elem)
        releaseTemp(r);
    }
    // v0.23.31-dev: X16 += Widx * stride — the scaling of an *outer*
    // subscript, whose stride is the product of the dimensions below it times
    // the element size. The innermost subscript's stride is the element size
    // itself, which is emitElemIndex's own case; an outer one is a product
    // that need not be a power of two (a 2x3 i32 grid strides by 12).
    // v0.23.73-dev (F-02): the power-of-two case is now further limited to
    // sh<=4 by emitScaledAdd, so a 2^5 (or larger) row takes the multiply
    // path instead of a reserved UXTW encoding. Both callers share one rule.
    void emitElemStride(int idxReg,uint64_t stride){
        emitScaledAdd(idxReg,stride);
    }
    // v0.23.31-dev: the address a multi-dimensional subscript chain denotes,
    // left in X16 — `a[i][j]`, `a[i][j][k]`, `s.xs[i][j]`. The chain walks
    // from its base outward: the base address (a frame slot, a global, or a
    // struct array field), then one scaled subscript per level, outermost
    // last. Level 0's stride is the product of every dimension below it
    // times the element size; the innermost level's is the element size,
    // which is exactly the one-dimensional scale, so the last level of a
    // chain and a one-dimensional `a[i]` reach the same instruction.
    //
    // A one-dimensional subscript never comes here: its own emit paths keep
    // the emission order they have always had, which is what leaves every
    // existing program byte-identical. The chain shape — an Index whose name
    // is empty and whose left side is itself an Index — only exists with two
    // or more subscripts, because the parser builds it only then.
    void emitIndexAddr(const Expr& e){
        // The nodes above the base, root first.
        const Expr* nodes[8];unsigned depth=0;
        const Expr* cur=&e;
        while(cur->k==Expr::Index&&cur->name.empty()&&cur->a->k==Expr::Index){
            if(depth>=8)throw Error("internal compiler error: subscript chain is too deep");
            nodes[depth++]=cur;cur=cur->a.get();
        }
        // The base: a named array or a struct array field.
        const std::vector<uint32_t>* dims=nullptr;
        Ty elem=Ty::I32;
        if(!cur->name.empty()){
            dims=arrayDimsOf(cur->name);
            if(!dims)throw Error("cannot index non-array variable: "+cur->name);
            elem=elementTypeOf(cur->name);
        } else {
            const StructField* f=arrayFieldOf(exprType(*cur->a->a),*cur->a);
            if(!f||f->dims.empty())throw Error("cannot index non-array field: "+cur->a->name);
            dims=&f->dims;elem=f->ty;
        }
        if(dims->size()>8)throw Error("internal compiler error: subscript chain is too deep");
        // The number of subscripts actually written — one per node in the
        // chain — which is at most the number of dimensions: sema has already
        // refused a chain that runs past them. A chain may also stop short
        // (`a[i]` on a two-dimensional array addresses a row), and the stride
        // of the level it does reach still comes from the full list below it.
        const unsigned levels=depth+1;
        // Every subscript first, outermost level 0 to the innermost, each in
        // its own temporary with its own range test — the order the
        // one-dimensional emitElemAddr uses, one level at a time. They come
        // before the base address because evaluating a subscript can
        // materialize a global's address into X16, which is where the base is
        // about to go.
        int regs[8];
        for(unsigned k=0;k<levels;++k){
            // The named base node carries its subscript in `a` (its `b` is
            // empty — the name is what identifies the array); a field base
            // node and every node above the base carry theirs in `b`.
            const Expr& index=(k==0)?(cur->name.empty()?*cur->b:*cur->a):*nodes[depth-k]->b;
            checkArrayBounds((*dims)[k],index);
            regs[k]=gen(index);
            emitBoundsCheck((*dims)[k],index,regs[k]);
        }
        // The base address, then one scaled subscript per level. The scales
        // are applied innermost first so the temporaries release in the order
        // they were taken; the additions commute, so the order the strides
        // are summed in is nobody's business but the register allocator's.
        if(!cur->name.empty()){
            const int slot=lookup(cur->name);
            if(slot>=0)emitAddOff(kGlobalBase,31,arrayBaseOff(slot)); // ADD X16, SP, #base
            else emitGlobalAddress(cur->name);
        } else {
            emitStructAddr(*cur->a);                // X16 = structBase + fieldOffset
        }
        // One scaled subscript per level. The scales are applied innermost
        // first so the temporaries release in the order they were taken; the
        // additions commute, so the order the strides are summed in is
        // nobody's business but the register allocator's. The stride of a
        // level is the product of every dimension *below* it times the
        // element size — which for a chain that stops short (`a[i]` on a
        // two-dimensional array) still includes the dimensions the missing
        // subscripts would have walked, because the row it addresses is
        // dims[1] elements wide.
        uint64_t stride=tySize(elem);
        for(size_t k=levels;k<dims->size();++k)stride*=(*dims)[k];
        for(int k=(int)levels-1;k>=0;--k){
            emitElemStride(regs[k],stride);
            releaseTemp(regs[k]);
            if(k>0)stride*=(*dims)[k];
        }
    }
    // The address of a struct lvalue, left in X16: a variable (a frame slot or
    // a global), an array element, a field of one, or a dereferenced pointer.
    // A ptr<S> base contributes its value directly — it already is the address.
    void emitStructAddr(const Expr& e){
        if(e.k==Expr::Index){
            // v0.23.29-dev: a struct array field element — `&s.xs[i]` — is the
            // one address a `&` may take through here: a struct has no register
            // form, so the only thing worth addressing is a whole one. A scalar,
            // bool, or ptr element has no address worth taking either, which is
            // why the non-struct case is refused.
            if(e.a->k==Expr::Field){
                const StructField* af=arrayFieldOf(exprType(*e.a->a),*e.a);
                if(af){
                    // Every element of a struct array field has an address —
                    // that is what a store through `s.xs[i] = v` needs. Taking
                    // `&s.xs[i]` as a typed pointer value remains a struct-only
                    // privilege, but that is enforced by Sema's AddrOf rule
                    // (which requires the inner type to be a struct), not here;
                    // this routine only computes the address into X16.
                    emitElemAddrField(*e.a,*e.b);
                    return;
                }
            }
            // v0.23.31-dev: a subscript chain — `&a[i][j]` — whose innermost
            // subscript addresses a struct element. The address is the chain's
            // own, level by level, and it comes before the named-array check
            // below because a chain's outermost node carries no name.
            if(e.name.empty()&&e.a->k==Expr::Index){
                emitIndexAddr(e);
                return;
            }
            // v0.23.58-dev: a typed-pointer base — `&p[i]` — whose base rides
            // in `a` and whose subscript in `b`. The element stride comes from
            // the pointer's own element type, so it scales exactly like the
            // array the pointer came from; emitPtrElemAddr leaves the address
            // in X16 with no length to check against.
            if(e.name.empty()){
                const Ty baseType=exprType(*e.a);
                if(tyIsPtrToElem(baseType)){
                    emitPtrElemAddr(*e.a,*e.b,ptrElemType(baseType));
                    return;
                }
            }
            // v0.23.58-dev: a named (or whole) array element of any width —
            // `&a[i]`, `&ga[i]` — is now addressable, not only struct elements.
            // emitElemAddr scales by the element's real width (i64/u8/u16/ptr/
            // bool/struct), so the result strides correctly for every element
            // type; a non-array operand still reports a clear error there.
            emitElemAddr(e.name,*e.a);
            return;
        }
        if(e.k==Expr::Field){
            const Ty base=exprType(*e.a);
            const StructField* f=structFieldOf(base,e.name);
            if(!f)throw Error(noFieldMsg(structOf(structBaseId(base,e.name)),e.name));
            if(tyIsPtrToStruct(base)){
                int r=gen(*e.a);                     // p.f : p holds the address
                emit(movX(kGlobalBase,r));
                releaseTemp(r);
            } else {
                emitStructAddr(*e.a);
            }
            if(f->offset)emitAddOff(kGlobalBase,kGlobalBase,f->offset);
            return;
        }
        if(e.k==Expr::Deref){
            int r=gen(*e.a);                         // (*p) : the value is the address
            emit(movX(kGlobalBase,r));
            releaseTemp(r);
            return;
        }
        if(e.k==Expr::Var){
            const int slot=lookup(e.name);
            if(slot>=0){
                // v0.23.84-dev (limits batch 2): a local array's address is
                // its frame base (arrayBaseOff); any other local's is its
                // slot, which addImm still reaches (slots stay under 500).
                if(localArrayLength.count(slot))emitAddOff(kGlobalBase,31,arrayBaseOff(slot));
                else emit(addImm(kGlobalBase,31,(uint32_t)slot*8));
                return;
            }
            if(globals.count(e.name)){emitGlobalAddress(e.name);return;}
            throw Error("unknown variable: "+e.name);
        }
        throw Error("cannot take the address of this expression");
    }
    // Copy `size` bytes from [Xsrc] to [Xdst]. Eight bytes at a time and then
    // a single 4-byte move for the tail: a struct's size is a multiple of its
    // alignment, so the tail only appears when the alignment is 4.
    void emitStructCopy(int dst,int src,uint32_t size){
        storeStackOff(15,kCopyScratch+spAdj,Ty::I64);  // x15 carries the bytes
        // v0.23.83-dev (limits batch 1): the copy advances its bases in
        // 32 KiB steps. An eight-byte load/store carries its offset in 12
        // bits scaled by 8, so a plain immediate tops out at 32760 — and a
        // struct past that used to mis-encode silently (the offset bits
        // spilled into the opcode, exactly like the u8 scratch bug the
        // stackOffFits note above was written about). Every call site passes
        // scratch registers (X16/X17), so advancing them here is free. Below
        // 32 KiB the emission is byte for byte what it was: the first chunk
        // never advances.
        uint32_t off=0,base=0;
        for(;size-off>=8;off+=8){
            if(off-base>=32768u){emitAddOff(src,src,32768u);emitAddOff(dst,dst,32768u);base+=32768u;}
            const uint32_t o=off-base;
            emit(0xf9400000u|((o/8)<<10)|(uint32_t(src)<<5)|15);   // LDR X15, [Xsrc, #o]
            emit(0xf9000000u|((o/8)<<10)|(uint32_t(dst)<<5)|15);   // STR X15, [Xdst, #o]
        }
        if(off<size){
            // A struct's size is a multiple of its alignment, not of four:
            // {u8,u8} is two bytes. A four-byte tail store here used to write
            // two bytes past the destination. Copy a whole word when one is
            // left, then finish one byte at a time (v0.23.61-dev).
            if(size-off>=4){
                if(off-base>16380u){emitAddOff(src,src,off-base);emitAddOff(dst,dst,off-base);base=off;}
                const uint32_t o=off-base;
                emit(0xb9400000u|((o/4)<<10)|(uint32_t(src)<<5)|15);
                emit(0xb9000000u|((o/4)<<10)|(uint32_t(dst)<<5)|15);
                off+=4;
            }
            for(;off<size;++off){
                if(off-base>4095u){emitAddOff(src,src,off-base);emitAddOff(dst,dst,off-base);base=off;}
                const uint32_t o=off-base;
                emit(0x39400000u|(o<<10)|(uint32_t(src)<<5)|15);   // LDRB W15, [Xsrc, #o]
                emit(0x39000000u|(o<<10)|(uint32_t(dst)<<5)|15);   // STRB W15, [Xdst, #o]
            }
        }
        loadStackOff(15,kCopyScratch+spAdj,Ty::I64);
    }
    // v0.23.24-dev: the address an indirect call branches to, materialized
    // into `reg`. Sema resolved the name to a ptr local or a ptr global;
    // this repeats the resolution, because codegen emits what it verified
    // itself — a check another pass made is a promise, not a fact.
    void emitCalleeAddr(int reg,std::string_view name){
        // v0.23.82-dev: same static-local rename as indirectCallee — the
        // value is loaded from the mangled global slot, not the source name.
        const std::string_view rn=resolveName(name);
        const int slot=lookup(rn);
        if(slot>=0){
            if(localArrayLength.count(slot))
                throw Error("internal error: an indirect callee cannot be an array: "+std::string(name));
            if(slotType(slot)!=Ty::Ptr)
                throw Error("internal error: an indirect callee must be a ptr variable: "+std::string(name));
            emit(loadVarT(reg,slot,Ty::Ptr));       // LDR Xreg, [SP, #slot*8]
            return;
        }
        if(globals.count(rn)&&!arrayGlobals.count(rn)&&globalTypeOf(rn)==Ty::Ptr){
            emitGlobalAddress(rn);                // ADRP/ADD X16 (GOT slot when shared)
            emit(loadGlobalT(reg,Ty::Ptr));         // LDR Xreg, [X16] — the pointer it holds,
                                                    // not the global's own address: a local
                                                    // loads its slot's value, and a global
                                                    // must answer the same value.
            return;
        }
        throw Error("internal error: an indirect callee is not a ptr variable: "+std::string(name));
    }
    // One call: marshal the arguments, branch, and pick the result up.
    //
    // The scratch area is laid out per argument — eight bytes for a scalar,
    // sixteen for a composite that takes two registers, eight for the address
    // of one that is passed in memory — and with no composite among them it is
    // exactly the fixed i*8 grid every call has always used, so every
    // pre-existing call emits byte for byte what it emitted before.
    //
    // `sretBytes` is non-zero when the callee returns a composite larger than
    // 16 bytes. The caller then owns a buffer in the outgoing area, hands its
    // address over in X8, and copies the result out afterwards; `dstSlot` is
    // the frame slot holding the destination address meanwhile, because SP
    // moves as soon as the outgoing area opens.
    //
    // `indirect` (v0.23.24-dev) calls through a ptr variable instead of a
    // function name. The argument staging is shared unchanged except for one
    // width rule: there is no signature to say otherwise, so every scalar
    // argument rides at 64-bit width — one width serves both kinds of callee
    // (see `at` below). Only the branch differs: the callee's address is
    // materialized into X9 and the call is a BLR, with no relocation for the
    // linker to fix.
    int emitCallSeq(const Expr& e,const FuncSig* sig=nullptr,uint32_t sretBytes=0,uint32_t dstSlot=0,bool indirect=false){
        static const std::vector<Ty> noArgTypes;
        const std::vector<Ty>* const* tm=argTypes.find(e.name);
        const std::vector<Ty>& argT=tm?**tm:noArgTypes;
        const size_t nargs=e.args.size();
        // v0.23.83-dev (limits batch 1): no argument-count cap — layoutArgs
        // and the offset tables below are sized to the call, and the scratch
        // grid is claimed for exactly the bytes this call stages (see
        // claimScratch), so a Call of any length marshals. The nesting cap
        // below stays: it is about call depth, not argument count.
        auto at=[&](size_t i)->Ty{
            // v0.23.37-dev: a typed fn-pointer stages each argument at the
            // width its signature declares — the AAPCS64 rule a direct call
            // has always followed, now available to an indirect call too. An
            // i32 argument rides in a W register (its low half), not a padded
            // X register, which is what a callee declaring i32 reads back.
            if(sig&&i<sig->params.size())return sig->params[i];
            // A bare ptr indirect call has no signature — the callee is a ptr,
            // not a function type — so `argT` (keyed by function name, and a
            // *different* function's signature if a function of this name
            // existed) must not be consulted. Every scalar argument rides at
            // 64-bit width instead, which serves both kinds of callee: one
            // declaring i32 reads the low half, exactly the bits a 32-bit
            // stage would have put there, and one declaring i64 reads a
            // properly extended full register instead of an upper half
            // AAPCS64 leaves unspecified. gen() already extends each source
            // type the right way (SXTW for an i32, free zero-extension for
            // the unsigned widths through their load form, the pointer's own
            // eight bytes), so one staging width answers for both — and a
            // literal wider than i32 rides at full width without a special
            // case, the way v0.23.18-dev's rule says it should.
            return indirect?Ty::I64:(i<argT.size()?argT[i]:Ty::I32);
        };
        // v0.23.37-dev: the result width. A typed fn-pointer answers its
        // declared return type; a bare ptr indirect call stays i32; a direct
        // call reads the callee's declared return type.
        const Ty rt=indirect?(sig?sig->ret:Ty::I32):returnTypeOf(e.name);
        if(structInMemory(rt)&&!sretBytes)
            throw Error("cannot use the struct returned by "+(e.name.empty()?std::string("function pointer"):e.name)+" as a value: "+tyName(rt)+" is larger than 16 bytes");
        std::vector<Ty> ts(nargs);
        for(size_t i=0;i<nargs;++i)ts[i]=at(i);
        const ArgLayout lay=layoutArgs(ts,nargs);
        std::vector<uint32_t> argOff(nargs,0),copyOff(nargs,0);
        uint32_t cur=0,copyArea=0;
        for(size_t i=0;i<nargs;++i){
            if(tyIsStruct(at(i)))usesStructScratch=true;   // aggregate argument: tail
            argOff[i]=cur;
            // A composite passed in memory normally contributes only the
            // address of the copy the caller makes. A call result has no
            // address yet, so its bytes are staged in the scratch grid and
            // the slot holds the value instead.
            cur+=(structInMemory(at(i))&&!isLValue(*e.args[i]))
                ?((tySize(at(i))+7u)&~uint32_t(7u)):argBytes(at(i));
        }
        // v0.23.83-dev (limits batch 1): `cur` is the grid this call stages —
        // eight bytes a scalar, sixteen a register pair, the whole value of a
        // composite built here. It used to be refused past 256 (one fixed
        // slot per nesting level); the claim below takes exactly that much
        // and refuses only past the frame's grid ceiling.
        if(sretBytes||tyIsStruct(rt))usesStructScratch=true;   // the aggregate tail
        const uint32_t sretArea=(sretBytes+15u)&~uint32_t(15u);
        for(size_t i=0;i<nargs;++i){
            if(!structInMemory(at(i)))continue;
            copyOff[i]=copyArea;copyArea=(copyArea+tySize(at(i))+15u)&~uint32_t(15u);
        }
        const uint32_t stackBytes=lay.stackBytes;
        const uint32_t total=stackBytes+copyArea+sretArea;
        if(total>4095)throw Error("outgoing argument area exceeds immediate limit");
        // Stack arguments start at the stack pointer as the callee sees it —
        // that is where AAPCS64 puts them, and the callee's incoming offsets
        // are computed from there. The copies and the result buffer have no
        // fixed home (their addresses travel in registers), so they sit above.
        // With no composite among the arguments `total` is the stack area
        // alone, exactly as it has always been.
        const uint32_t stackBase=0,copyBase=stackBytes,sretBase=stackBytes+copyArea;
        // Eight-byte argument slots keep pointer and i64 values intact and match AAPCS64
        // stack slots. Limit nesting so all scratch slots remain inside the fixed 8 KiB frame.
        usesCallScratch=true;
        if(callDepth>=14)throw Error("nested function-call arguments exceed compiler limit (14 for pointer ABI)");
        int live=nextTemp;
        // v0.23.80-dev (P1-8): the spill slots and the grid are one rebased
        // region — recording starts before spillTemps, not after it, so the
        // spill stores are rebased with the grid instead of staying at the
        // absolute [SP, #4032] while a compact frame shrinks beneath them.
        // The previous value is restored at the end: a nested call must not
        // switch off an outer call's recording.
        const bool outerRec=recordingScratch;recordingScratch=true;
        spillTemps(live);
        // v0.23.83-dev (limits batch 1): claim grid for this call — 40
        // scalars take 320, which no fixed 256-byte slot held. The claim
        // stays live until the sequence is done (the register loads and
        // the stack copies below still read the grid), and only then is it
        // released, so a nested call staged inside an argument stacks above
        // it instead of overwriting it. callDepth still counts the nesting
        // for the 14-level cap; the grid itself is sized by the claim, with
        // a 256-byte floor that keeps small calls byte-identical (see
        // claimScratch).
        const uint32_t scratchByte=claimScratch(cur);++callDepth;
        for(size_t i=0;i<nargs;++i){
            const Ty ty=at(i);const uint32_t off=uint32_t(scratchByte+argOff[i]);
            if(structInMemory(ty)){
                if(isLValue(*e.args[i])){
                    emitStructAddr(*e.args[i]);             // the address travels; the copy waits
                    storeStackOff(kGlobalBase,off,Ty::I64);
                } else {
                    // A call result has no address to hand over, so the value
                    // itself is built here and copied out with the others.
                    emitAddOff(kGlobalBase,31,off);
                    emitStructStore(*e.args[i]);
                }
            } else if(tyIsStruct(ty)){
                // A struct fills a whole number of eight-byte registers, so
                // the slot is cleared first: a struct shorter than its slot
                // would otherwise leave whatever the scratch area held in the
                // bytes no field owns.
                for(uint32_t z=0;z<argBytes(ty);z+=8)storeStackOff(31,off+z,Ty::I64);
                emitAddOff(kGlobalBase,31,off);
                emitStructStore(*e.args[i]);                // one or two eight-byte halves
            } else {
                int v=gen(*e.args[i],ty);
                storeStackOff(v,off,ty);
                releaseTemp(v);
            }
        }
        --callDepth;
        // v0.23.38-dev: a call through a *field* reads its callee here, before
        // the arguments move into X0-X7. Reading a field means evaluating its
        // base (`h`, or the expression that names the struct), and that takes a
        // temporary — drawn from the very pool X0-X7 come from, so doing it
        // after the loads would overwrite the first argument with the struct's
        // address. Here the values are still in the scratch area and every
        // register is free; X9 holds the address from now to the branch, and
        // nothing in between (the stack copies use X16/X17) touches it.
        if(indirect&&e.k==Expr::FieldCall){
            emitStructAddr(*e.a);
            emit(loadGlobalT(9,Ty::Ptr));           // LDR X9, [X16]
        }
        // v0.23.82-dev [c10]: a call on a call's result reads its callee
        // here too, before the arguments move into X0–X7 — the callee is
        // an expression, so it is evaluated (at ptr width, an address) and
        // moved into X9, the register the branch goes through. Evaluating
        // it later would be wrong: the callee may itself be a call, and a
        // nested call loads its own arguments into X0–X7. The field call
        // above is the same position for the same reason.
        if(indirect&&e.k==Expr::Call&&e.a){
            int d=gen(*e.a,Ty::Ptr);
            emit(movX(9,d));
            releaseTemp(d);
        }
        // Registers first, while SP still points at the frame: these loads use
        // the offsets every pre-existing call has always used.
        for(size_t i=0;i<nargs;++i){
            // An HFA argument rides in consecutive S/D registers,
            // one member each, read from its staging slot at the
            // member offsets. On the stack (fp<0) the stack-copy
            // loop below moves its bytes whole.
            const HfaInfo hfa=hfaOf(at(i));
            if(hfa.is){
                if(lay.fp[i]<0)continue;
                for(int k=0;k<hfa.count;++k)
                    loadStackOff(lay.fp[i]+k,uint32_t(scratchByte+argOff[i]+hfa.offsets[k]),hfa.elem);
                continue;
            }
            // v0.23.77-dev: an f64 argument rides in its d register, read from the
            // staging slot at its own width (LDR D), and never in x0-x7.
            if(tyIsFloat(at(i))){
                if(lay.fp[i]<0)continue;                    // on the stack: the loop below
                loadStackOff(lay.fp[i],uint32_t(scratchByte+argOff[i]),at(i));
                continue;
            }
            // No i>=8 cut here: with FP arguments interleaved, an
            // argument past position 8 can still own an integer
            // register (the counters are independent), and lay.reg
            // already says -1 for the stack arguments.
            if(lay.reg[i]<0)continue;                       // on the stack: needs the outgoing area
            if(structInMemory(at(i)))continue;              // likewise: only its address is ready
            const uint32_t off=uint32_t(scratchByte+argOff[i]);
            // A struct always travels eight bytes at a time, whatever its
            // fields are: the register is a byte container, not a value.
            loadStackOff(lay.reg[i],off,tyIsStruct(at(i))?Ty::I64:at(i));
            if(lay.count[i]==2)loadStackOff(lay.reg[i]+1,off+8,Ty::I64);
        }
        // v0.23.24-dev: an indirect call branches through a register, so the
        // callee's address is materialized here — after the arguments are in
        // their registers, while SP still points at the frame (a frame slot
        // is addressed without the outgoing-area compensation), and before SP
        // moves. X9 is the register: X0-X7 hold the arguments, X8 the hidden
        // result pointer when there is one, and X9-X15 hold nothing live —
        // every live temporary is parked in the frame and the staging's own
        // temporaries have been released. The stack copies below touch only
        // X16/X17, so X9 survives to the branch. A field call already has its
        // address (read above, before the arguments took the registers).
        // A call on a call's result has its address too (read above, the same position).
        if(indirect&&e.k!=Expr::FieldCall&&!e.a)emitCalleeAddr(9,e.name);
        if(total){emit(0xd10003ffu|(total<<10));spAdj=total;}
        if(sretBytes)emit(addImm(8,31,sretBase));            // X8: the hidden result pointer
        // Every composite too large for two registers travels as the address
        // of a copy the caller makes here, in the outgoing area.
        for(size_t i=0;i<nargs;++i){
            if(!structInMemory(at(i)))continue;
            const uint32_t off=uint32_t(total+scratchByte+argOff[i]);
            if(off>32760)throw Error("argument scratch offset exceeds load range");
            // An lvalue left the address of the value; a staged call result
            // left the value itself, so its address is the slot.
            if(isLValue(*e.args[i]))loadStackOff(kGlobalBase,off,Ty::I64);
            else emitAddOff(kGlobalBase,31,off);
            emit(addImm(17,31,copyBase+copyOff[i]));         // where the copy goes
            emitStructCopy(17,kGlobalBase,tySize(at(i)));
        }
        for(size_t i=0;i<nargs;++i){
            if(structInMemory(at(i))&&lay.reg[i]>=0)
                emit(addImm(lay.reg[i],31,copyBase+copyOff[i]));
        }
        // v0.23.73-dev (F-01): walk *every* argument, not just i>=8. A slot
        // below 8 can itself be a stack argument (a 9..16-byte aggregate at
        // ngrn=7, or any later spill once NGRN is pinned to 8), and starting
        // the loop at 8 lost that argument entirely. reg[i]>=0 means the
        // register loop above has already placed it.
        // v0.23.77-dev: the guard below asks both files. An argument that went
        // to the FP bank is not a stack argument, even though it has no integer
        // register: skipping only reg[] copied every f64 to the outgoing area as
        // well, which wrote the caller's frame when the call needed no outgoing
        // space at all. The comment sits above the loop so the two lines the
        // suite's mutation probe rewrites stay adjacent.
        for(size_t i=0;i<nargs;++i){
            if(lay.reg[i]>=0||lay.fp[i]>=0)continue;
            const uint32_t sourceOffset=total+uint32_t(scratchByte+argOff[i]);
            if(sourceOffset>32760)throw Error("argument scratch offset exceeds load range");
            const Ty ty=at(i);
            const uint32_t dest=uint32_t(stackBase+lay.stackOff[i]);
            if(structInMemory(ty)){
                emit(addImm(kGlobalBase,31,copyBase+copyOff[i]));
                storeStackOff(kGlobalBase,dest,Ty::I64);       // the address of the copy
            } else if(tyIsStruct(ty)){
                emit(addImm(17,31,dest));                          // by value, rounded up to 8
                emitAddOff(kGlobalBase,31,sourceOffset);
                emitStructCopy(17,kGlobalBase,argBytes(ty));
            } else {
                loadStackOff(kGlobalBase,sourceOffset,ty);
                storeStackOff(kGlobalBase,dest,ty);
            }
        }
        if(indirect){
            // BLR X9 — the callee's address, materialized above into the one
            // register the argument sequence leaves alone. No relocation:
            // the address came from memory, not from a symbol.
            emit(0xd63f0000u|(9u<<5));
        } else {
            size_t at2=code.size();emit(0x94000000u);relocations.push_back({uint64_t(at2)*4,e.name,kRelCall26});
        }
        int d=-1;
        if(sretBytes){
            loadStackOff(17,total+dstSlot,Ty::I64);      // the destination, saved before SP moved
            emit(addImm(kGlobalBase,31,sretBase));           // the buffer the callee filled
            emitStructCopy(17,kGlobalBase,sretBytes);
        } else {
            d=temp();
            // An HFA result comes back in v0..v(count-1), one
            // member each; the members land in consecutive
            // temporaries starting at d (emitStructStore stores
            // them from there). Moves run high to low so a
            // destination cannot overwrite a member not yet read.
            const HfaInfo hfaRt=hfaOf(rt);
            if(hfaRt.is){
                for(int k=1;k<hfaRt.count;++k)(void)temp();
                for(int k=hfaRt.count-1;k>=0;--k)
                    emit((hfaRt.elem==Ty::F64?0x1e604000u:0x1e204000u)|(uint32_t(k)<<5)|uint32_t(d+k));
            }
            // v0.23.77-dev: an f64 result comes back in d0 and moves in the FP
            // bank, with no second register.
            if(tyIsFloat(rt))emit((rt==Ty::F64?0x1e604000u:0x1e204000u)|uint32_t(d));   // FMOV D/Sd, D/S0
            // A struct result is eight bytes a register even when the struct
            // is narrower, so it moves at full width.
            if(!hfaRt.is&&!tyIsFloat(rt)&&aapcs64Slots(rt)==2u){
                int d2=temp();                               // X1 carries the second half
                // Preserve X1 before moving X0 when the first destination is
                // live (for example, a struct call on the right side of an
                // expression whose left side occupies X0). Moving X0 first
                // would overwrite the second return half before it is copied.
                if(d2!=1)emit(movX(d2,1));
                if(d!=0)emit(movX(d,0));
            } else if(!hfaRt.is&&!tyIsFloat(rt) && d!=0) {
                emit(((tyIs64(rt)||tyIsStruct(rt))?0xaa0003e0u:0x2a0003e0u)|uint32_t(d));
            }
        }
        if(total){emit(0x910003ffu|(total<<10));spAdj=0;}
        restoreTemps(live);
        releaseScratch(scratchByte);
        recordingScratch=outerRec;   // v0.23.80-dev (P1-8): the restore is
        // recorded too — it must read the rebased slot the spill wrote.
        return d;
    }
    // Store the struct value `e` produces into the memory X16 points at. An
    // aggregate literal writes field by field; anything else is a copy from
    // wherever the value already lives.
    void emitStructStore(const Expr& e){
        usesStructScratch=true;
        const Ty t=exprType(e);
        const uint32_t size=tySize(t);
        if(e.k==Expr::StructLit){
            const StructDef& sd=structOf(t.sid);
            if(structHasArrayField(t.sid))
                throw Error(std::string(structKindName(sd))+" '"+sd.name+"' contains an array field and cannot be initialized by a literal; fill its elements at runtime");
            if(structStoreDepth>=8)throw Error("struct literals nested more than 8 levels deep");
            const uint32_t save=kStoreScratchBase+uint32_t(structStoreDepth)*8+spAdj;
            ++structStoreDepth;
            // The destination arrives in X16. It has to survive the whole
            // literal — a nested one, or a copy, uses X16 and X17 freely — so
            // it is parked in the frame and reloaded for every field.
            emit(movX(17,kGlobalBase));
            storeStackOff(17,save,Ty::I64);
            // v0.23.70-dev: a union literal writes only its first member, so
            // every other byte has to be zero before that write. The struct
            // branch never reaches this, which keeps its codegen identical.
            // v0.23.83-dev (limits batch 1): the zeroing advances its base in
            // 32 KiB steps, the same chunking emitStructCopy uses — a plain
            // immediate offset tops out at 32760 for an eight-byte store, and
            // a union past that used to mis-encode silently.
            if(sd.isUnion){
                uint32_t b=0,base=0;
                for(;size-b>=8;b+=8){
                    if(b-base>=32768u){emitAddOff(17,17,32768u);base+=32768u;}
                    emit(storeAtT(31,17,b-base,Ty::I64));
                }
                if(size-b>=4){if(b-base>16380u){emitAddOff(17,17,b-base);base=b;}emit(storeAtT(31,17,b-base,Ty::I32));b+=4;}
                if(size-b>=2){if(b-base>8190u){emitAddOff(17,17,b-base);base=b;}emit(storeAtT(31,17,b-base,Ty::U16));b+=2;}
                if(size-b>=1){if(b-base>4095u){emitAddOff(17,17,b-base);base=b;}emit(storeAtT(31,17,b-base,Ty::U8));}
            }
            const size_t n=sd.isUnion?1u:sd.fields.size();
            for(size_t i=0;i<n;++i){
                const StructField& f=sd.fields[i];
                loadStackOff(17,save,Ty::I64);
                if(tyIsStruct(f.ty)){
                    // v0.23.83-dev (limits batch 1): addImm refuses past 4095;
                    // a nested field past that is addressed in steps instead.
                    emitAddOff(kGlobalBase,17,f.offset);
                    emitStructStore(*e.args[i]);
                } else {
                    int v=(f.ty==Ty::Bool&&exprIsBool(*e.args[i]))?genBool(*e.args[i]):gen(*e.args[i],f.ty);
                    // v0.23.83-dev (limits batch 1): a field offset past the
                    // width's immediate range is reached through X16 instead
                    // of mis-encoded in place — the same fallback loadStackOff
                    // applies to frame offsets.
                    if(stackOffFits(f.offset,f.ty))emit(storeAtT(v,17,f.offset,f.ty));
                    else {emitAddOff(kGlobalBase,17,f.offset);emit(storeAtT(v,16,0,f.ty));}
                    releaseTemp(v);
                }
            }
            --structStoreDepth;
            return;
        }
        if(e.k==Expr::Call||e.k==Expr::FieldCall){
            const bool indirect=e.k==Expr::FieldCall;
            const FuncSig* signature=indirect?fieldSigOf(e):nullptr;
            const Ty rt=indirect?fieldCallType(e):returnTypeOf(e.name);
            // The destination lives in X16, which the call itself is free to
            // clobber, so it is parked in the frame for the duration.
            if(structCallDepth>=4)throw Error("struct-returning calls nested more than 4 levels deep");
            const uint32_t dstSlot=kDstScratchBase+uint32_t(structCallDepth)*8+spAdj;
            ++structCallDepth;
            emit(movX(17,kGlobalBase));
            storeStackOff(17,dstSlot,Ty::I64);
            if(structInMemory(rt)){
                // Larger than 16 bytes: X8 points at a buffer in the outgoing
                // area and the result is copied out of it. (A struct-returning
                // callee is a named function — a direct call — so no signature
                // rides along here.)
                emitCallSeq(e,signature,size,dstSlot,indirect);
            } else if(hfaOf(rt).is){
                // HFA result: gen() hands back the first of
                // count consecutive FP temporaries, one member
                // each; store each at its member offset.
                const HfaInfo hfa=hfaOf(rt);
                int d=gen(e);
                loadStackOff(17,dstSlot,Ty::I64);
                for(int k=0;k<hfa.count;++k)
                    emit(storeAtT(d+k,17,hfa.offsets[k],hfa.elem));
                for(int k=hfa.count-1;k>=0;--k)releaseTemp(d+k);
            } else {
                // One or two registers. gen() hands back the first one and the
                // next temporary along, which is where X1 was put.
                int d=gen(e);
                loadStackOff(17,dstSlot,Ty::I64);
                // Stage the register result and copy exactly `size` bytes.
                // Writing a full eight bytes into a narrower destination used
                // to clear the neighbouring field (v0.23.61-dev).
                storeStackOff(d,kRetBuf+spAdj,Ty::I64);
                if(size>8)storeStackOff(d+1,kRetBuf+spAdj+8,Ty::I64);
                emitAddOff(kGlobalBase,31,kRetBuf+spAdj);
                emitStructCopy(17,kGlobalBase,size);
                if(size>8)releaseTemp(d+1);
                releaseTemp(d);
            }
            --structCallDepth;
            return;
        }
        emit(movX(17,kGlobalBase));                  // dst in x17, src computed into x16
        emitStructAddr(e);
        emitStructCopy(17,kGlobalBase,size);
    }
    int structStoreDepth=0;
    int structCallDepth=0;
    // Bytes the stack pointer has been moved down for the call in progress.
    // Every frame slot the compiler owns is addressed relative to SP, so once
    // SP drops for an outgoing argument area those offsets have to follow it.
    uint32_t spAdj=0;
    // Materialize a bool expression as 0/1 in a temporary register. && and ||
    // short-circuit: the right operand is evaluated only when the left one does
    // not already decide the result (a false left of &&, a true left of ||).
    int genStringComparison(const Expr& e){
        const Ty stringType=Ty::string();
        int a=gen(*e.a,stringType),b=gen(*e.b,stringType);
        int ca=temp(),cb=temp();
        emit(0xeb00001fu|(uint32_t(b)<<16)|(uint32_t(a)<<5)); // CMP Xa, Xb
        const size_t sameAddress=code.size();emit(0);
        const size_t nullA=code.size();emit(0);   // CBZ Xa (volume3)
        const size_t nullB=code.size();emit(0);   // CBZ Xb

        const size_t loop=code.size();
        emit(0x39400000u|(uint32_t(a)<<5)|uint32_t(ca)); // LDRB Wca, [Xa]
        emit(0x39400000u|(uint32_t(b)<<5)|uint32_t(cb)); // LDRB Wcb, [Xb]
        emit(0x6b00001fu|(uint32_t(cb)<<16)|(uint32_t(ca)<<5)); // CMP Wca, Wcb
        const size_t differentByte=code.size();emit(0);
        const size_t terminator=code.size();emit(0);   // CBZ Wca
        emit(addImm(a,a,1));
        emit(addImm(b,b,1));
        const size_t repeat=code.size();emit(0);
        patchBranch(repeat,loop);

        const size_t different=code.size();
        emit(movInt(a,e.k==Expr::Ne?1u:0u));
        const size_t differentDone=code.size();emit(0);
        const size_t equal=code.size();
        emit(movInt(a,e.k==Expr::Ne?0u:1u));
        const size_t done=code.size();
        patchCond(sameAddress,0,equal);
        patchCond(nullA,cbzCond(a,true,false),different);
        patchCond(nullB,cbzCond(b,true,false),different);
        patchCond(differentByte,1,different);
        patchCond(terminator,cbzCond(ca,false,false),equal);
        patchBranch(differentDone,done);
        releaseTemp(cb);releaseTemp(ca);releaseTemp(b);
        return a;
    }
    // Emit FCMP for a float comparison, evaluating the operands so no
    // FP temporary lives across a call: the integer spill bank a call
    // parks live temporaries in would save an x register the double
    // never wrote, and the reload would leave the call's d0 return in
    // place of the left operand (HUI P0 2026-12-21: `文本高 <
    // 主题.按钮高度` compared 48.0 < 48.0). Same discipline as float
    // arithmetic: the side with the call first when only one has a
    // call, both sides calling parks the left in the float spill gap.
    void emitFloatCompare(const Expr& a,const Expr& b,Ty ft){
        const uint32_t fcmp=ft==Ty::F64?0x1e602000u:0x1e202000u;
        const bool ca=exprHasCall(a),cb=exprHasCall(b);
        if(ca&&cb){
            if(floatSpillDepth>=4)
                throw Error("an f64 expression nests calls more than four levels deep in one operator");
            const uint32_t slot=4000u+uint32_t(floatSpillDepth)*8u;
            ++floatSpillDepth;
            int fa=gen(a,ft);
            const bool outerRec=recordingScratch;recordingScratch=true;
            storeStackOff(fa,slot,ft);
            releaseTemp(fa);
            int fb=gen(b,ft);
            int d=temp();
            loadStackOff(d,slot,ft);
            recordingScratch=outerRec;
            emit(fcmp|(uint32_t(fb)<<16)|(uint32_t(d)<<5)); // FCMP D/S
            releaseTemp(d);releaseTemp(fb);
            --floatSpillDepth;
            return;
        }
        if(cb){
            int fb=gen(b,ft);
            int fa=gen(a,ft);
            emit(fcmp|(uint32_t(fb)<<16)|(uint32_t(fa)<<5)); // FCMP D/S
            releaseTemp(fa);releaseTemp(fb);
            return;
        }
        int fa=gen(a,ft),fb=gen(b,ft);
        emit(fcmp|(uint32_t(fb)<<16)|(uint32_t(fa)<<5)); // FCMP D/S
        releaseTemp(fb);releaseTemp(fa);
    }
    int genBool(const Expr& e){
        // v0.23.60-dev: a cast to bool is itself a bool expression — `(bool)x`
        // normalizes to 0/1 inside gen(Cast), so materializing it at the bool
        // width is the whole implementation, the same way a bool field or a ?:
        // selection already is (below). gen(Cast,Bool) returns the 0/1 register.
        if(e.k==Expr::Cast) return gen(e,Ty::Bool);
        if(isComparison(e.k)){
            // v0.23.26-dev: == and != accept a ptr operand (against another ptr
            // or against the null constant 0); ordering does not. Sema has
            // already decided which is which — this is the defensive twin.
            if(e.k!=Expr::Eq&&e.k!=Expr::Ne){
                if(exprIsPtr(*e.a)||exprIsPtr(*e.b))throw Error("only == and != are defined for a ptr");
            }
            const Ty ta=exprType(*e.a),tb=exprType(*e.b);
            // v0.23.77-dev: f64 comparisons are FCMP + CSET. FCMP sets NZCV the
            // way CMP does for ordered relations (LT/LE/GT/GE) and for equality;
            // the same comparisonCond answers both.
            if(tyIsFloat(ta)||tyIsFloat(tb)){
                if(!(ta==tb&&tyIsFloat(ta)))
                    throw Error("comparing floating-point values needs two of the same type");
                emitFloatCompare(*e.a,*e.b,ta);
                int d=temp();
                emit(csetBool(d,comparisonCond(e.k,false)));              // CSET Wd, <cond>
                return d;
            }
            if(ta.isString||tb.isString){
                if(e.k!=Expr::Eq&&e.k!=Expr::Ne)
                    throw Error("only == and != are defined for strings");
                if(ta.isString&&tb.isString)return genStringComparison(e);
                if(ta.isString?!isNullConstant(*e.b):!isNullConstant(*e.a))
                    throw Error("a string may only be compared with another string or the literal 0");
            }
            // A comparison runs at 64 bits when either side is i64 or when a
            // constant side does not fit in 32 bits: C types such a constant
            // as long, so `n == 4294967297` must compare at full width even
            // against an i32 partner. Computing the width from the operands
            // (rather than only from their i64-ness) is also what makes the
            // exemption below sound — the operand is generated at that width.
            const bool wide=tyIs64(ta)||tyIs64(tb)||constExceedsI32(*e.a)||constExceedsI32(*e.b);
            const Ty cmpTy=wide?Ty::I64:promoteInt(ta,tb);   // a literal widens to match its i64/u32 partner
            // Generating each operand at cmpTy is what widens it: a literal
            // materializes at full width, an i32 local sign-extends on load, a
            // nested wide operation already ran at 64 bits. An SXTW after the
            // fact would truncate the last of those — `-9223372036854775807-1`
            // on the right of `==` used to be cut back to 32 bits and compare
            // unequal to the identical expression on the left.
            int a=gen(*e.a,cmpTy);
            if(!emitCmpLiteral(a,*e.b,wide)){
                int b=gen(*e.b,cmpTy);
                emit((wide?0xeb00001fu:0x6b00001fu)|((uint32_t(b)&0x1f)<<16)|((uint32_t(a)&0x1f)<<5)); // CMP (X or W)
                releaseTemp(b);
            }
            releaseTemp(a);
            int d=temp();
            emit(csetBool(d,comparisonCond(e.k,opIsUnsigned(ta,tb)))); // CSET Wd, <cond>
            return d;
        }
        if(e.k==Expr::Not){
            if(!exprIsBool(*e.a))throw Error("'!' requires a bool operand");
            int r=genBool(*e.a);
            emit(cmpZero(r));        // CMP wr, #0
            emit(csetBool(r,0));     // CSET wr, eq -> 1 when the operand is false
            return r;
        }
        if(e.k==Expr::And||e.k==Expr::Or){
            if(!exprIsBool(*e.a)||!exprIsBool(*e.b))
                throw Error(std::string("&& and || require bool operands (")+(e.k==Expr::And?"&&":"||")+")");
            const bool isAnd=(e.k==Expr::And);
            int t=temp();
            emit(movInt(t,isAnd?0:1));   // the result when the left operand decides it
            int a=genBool(*e.a);
            size_t jump=code.size();emit(0);   // CBZ/CBNZ wa (volume3)
            int b=genBool(*e.b);
            emit(0x2a0003e0u|(uint32_t(b)<<16)|uint32_t(t)); // MOV Wt, Wb
            releaseTemp(b);
            patchCond(jump,cbzCond(a,false,!isAnd),code.size());  // && : branch when left is false
            releaseTemp(a);                          // || : branch on ne (left is true)
            return t;
        }
        // A bool value can also be a struct field or a ?: selection. Both
        // already materialize 0/1 at the width they are read at, so generating
        // them at the bool width is the whole implementation. (v0.23.25-dev:
        // without these two, `if (s.b)` and `if (c ? a : b)` died in the
        // fallthrough below even though sema had typed them bool — a bool
        // field could not be a condition, a bool initializer, or an operand.)
        if(e.k==Expr::Field||e.k==Expr::Cond||e.k==Expr::Index){
            // v0.23.28-dev: an element of a `bool[N]`, like a bool field —
            // the slot holds 0/1, so generating it at the bool width is the
            // whole implementation.
            if(exprType(e)!=Ty::Bool)throw Error("expected a bool expression");
            return gen(e,Ty::Bool);
        }
        if(e.k==Expr::Var){
            const int slot=lookup(e.name);
            if(slot>=0){int d=temp();emit(loadVar32(d,slot));return d;}
            if(globals.count(e.name)){emitGlobalAddress(e.name);int d=temp();emit(loadGlobal(d));return d;}
            throw Error("unknown variable: "+e.name);
        }
        // v0.23.25-dev: true/false — a bool is 0/1 in its slot, so the
        // literal materializes as exactly that.
        if(e.k==Expr::Num&&e.boolLit){
            int d=temp();
            emit(movInt(d,e.n?1u:0u));
            return d;
        }
        // A bool-returning function already yields 0/1 in its result register.
        if(e.k==Expr::Call)return gen(e);
        // v0.23.38-dev: likewise a call through a fn-pointer field whose
        // signature returns bool — the signature put 0/1 in the result
        // register, so there is nothing to materialize.
        if(e.k==Expr::FieldCall)return gen(e,Ty::Bool);
        throw Error("expected a bool expression");
    }
    // Emit the test for a condition and leave one placeholder branch that the
    // caller patches to the "false" target; returns the condition to patch with.
    // A comparison keeps the original CMP + conditional-branch shape (so every
    // pre-existing if/while/for compiles byte-identically); a bool expression
    // is materialized and tested against 0; v0.23.25-dev adds the third kind —
    // an integer condition, true when non-zero, tested at its own width (CMP
    // Wn for the 32-bit types, CMP Xn for i64) so a wide value's zero-ness is
    // never decided by its low half alone. All three branch on eq to the
    // false target.
    int emitCondition(const Expr& c,size_t& at){
        if(isComparison(c.k)){
            if(c.k!=Expr::Eq&&c.k!=Expr::Ne){
                if(exprIsPtr(*c.a)||exprIsPtr(*c.b))throw Error("only == and != are defined for a ptr");
            }
            const Ty ta=exprType(*c.a),tb=exprType(*c.b);
            // v0.23.77-dev: a float comparison branches on FCMP's NZCV, the same
            // condition the value form materializes with CSET.
            if(tyIsFloat(ta)||tyIsFloat(tb)){
                if(!(ta==tb&&tyIsFloat(ta)))
                    throw Error("comparing floating-point values needs two of the same type");
                emitFloatCompare(*c.a,*c.b,ta);
                at=code.size();emit(0);
                return comparisonCond(c.k,false)^1;
            }
            if(ta.isString||tb.isString){
                int value=genBool(c);
                at=code.size();emit(0);
                const int cond=cbzCond(value,false,false);
                releaseTemp(value);
                return cond; // materialized 0/1, branch when false
            }
            // Same width rule as genBool above: a constant side that does not
            // fit in 32 bits makes the comparison 64-bit, and the operand is
            // generated at that width so the exemption below holds.
            const bool wide=tyIs64(ta)||tyIs64(tb)||constExceedsI32(*c.a)||constExceedsI32(*c.b);
            const Ty cmpTy=wide?Ty::I64:promoteInt(ta,tb);
            int a=gen(*c.a,cmpTy);
            // Volume3: == / != against the literal 0 (the null
            // check shape) branches with CBZ/CBNZ directly; the
            // false branch is CBNZ for == and CBZ for !=.
            if((c.k==Expr::Eq||c.k==Expr::Ne)&&isZeroLiteral(*c.b)){
                at=code.size();emit(0);
                const int cond=cbzCond(a,wide,c.k==Expr::Eq);
                releaseTemp(a);
                return cond;
            }
            if(!emitCmpLiteral(a,*c.b,wide)){
                int b=gen(*c.b,cmpTy);
                emit((wide?0xeb00001fu:0x6b00001fu)|((uint32_t(b)&0x1f)<<16)|((uint32_t(a)&0x1f)<<5));releaseTemp(b);
            }
            releaseTemp(a);
            at=code.size();emit(0);
            return comparisonCond(c.k,opIsUnsigned(ta,tb))^1;    // branch when the comparison is false
        }
        const Ty t=exprType(c);
        if(t==Ty::Bool){
            int r=genBool(c);
            at=code.size();emit(0);
            const int cond=cbzCond(r,false,false);
            releaseTemp(r);
            return cond;                         // CBZ: the bool expression is false
        }
        // v0.23.25-dev: an integer condition. Zero is false, anything else is
        // true — C's rule, and the only coercion the language performs
        // anywhere: it exists at control-flow conditions and nowhere else.
        if(tyIsInteger(t)){
            int r=gen(c,t);
            at=code.size();emit(0);
            const int cond=cbzCond(r,tyIs64(t),false);
            releaseTemp(r);
            return cond;                         // CBZ: the integer is zero
        }
        throw Error("condition must be a comparison, a bool expression, or an integer");
    }
    static uint32_t branchCond(int cond,int from,int to){int32_t delta=to-from;if(delta<-(1<<18)||delta>=(1<<18))throw Error("conditional branch out of range");return 0x54000000u|((uint32_t(delta)&0x7ffffu)<<5)|uint32_t(cond);}
    static uint32_t branch(int from,int to){int32_t delta=to-from;if(delta<-(1<<25)||delta>=(1<<25))throw Error("branch out of range");return 0x14000000u|(uint32_t(delta)&0x03ffffffu);}
    // Volume3: a test against zero branches in one instruction
    // (CBZ/CBNZ, ARM ARM C4.2: sf | 011010 | op | imm19 | Rt)
    // instead of CMP #0 + B.cond. The condition channel packs
    // it as 32 + reg + (wide ? 64 : 0) + (nonzero ? 128 : 0);
    // patchCond is the only decoder. Flags are dead at every
    // site that uses it (the CMP existed only for this branch),
    // which is why this lives in codegen, not a peephole.
    static int cbzCond(int reg,bool wide,bool nonzero){
        return 32+(reg&31)+(wide?64:0)+(nonzero?128:0);
    }
    void patchCond(size_t at,int cond,size_t target){
        if(cond>=32){
            const int reg=cond&31;
            const bool wide=(cond&64)!=0,nonzero=(cond&128)!=0;
            const int32_t delta=(int32_t)target-(int32_t)at;
            if(delta<-(1<<18)||delta>=(1<<18))
                throw Error("conditional branch out of range");
            code[at]=(wide?0xb4000000u:0x34000000u)|
                     (nonzero?0x01000000u:0u)|
                     ((uint32_t(delta)&0x7ffffu)<<5)|uint32_t(reg);
            return;
        }
        code[at]=branchCond(cond,(int)at,(int)target);
    }
    void patchBranch(size_t at,size_t target){code[at]=branch((int)at,(int)target);}
    std::vector<size_t> epilogueAdds;
    // v0.23.77-dev: the frame is sized per function. Two words carry the SUB SP
    // pair (4096 and above needs two immediate adds), the RA store and its loads
    // are patched when the size is known, and a function that neither calls nor
    // copies/returns an aggregate keeps none of the compiler scratch tail.
    std::vector<size_t> frameWords;
    std::vector<size_t> incomingBaseWords;
    // v0.23.84-dev (limits batch 2): main's three ADDs that rebuild the
    // initial SP (4095 + 4095 + 2 = 8192), recorded so a frame past 8192
    // patches them to one shifted ADD and two NOPs at the end of run().
    std::vector<size_t> mainArgsWords;
    // v0.23.82-dev (D-01): the incoming-argument base is frame-sized (X16 =
    // SP + frame), so in compact mode it reserves the same two words the
    // frame move does and is patched with framePairX16 below; the default
    // layout keeps its single ADD X16, SP, #8192 byte for byte — and a frame
    // past 8192 patches that one word to the shifted form (see run()).
    void emitIncomingBase(){
        incomingBaseWords.push_back(code.size());
        if(compact){emit(0x910003f0u);emit(0xd503201fu);} // ADD X16, SP, #0; NOP (patched)
        else emit(0x91400bf0u);                            // ADD X16, SP, #8192
    }
    // v0.23.77-dev: statement targets are names, not expressions, so the rename
    // annotateExpr does cannot reach them. A `static` local's source name is
    // mapped here to the mangled global that holds it, and the two statement
    // branches that take a name (assignment and indexed assignment) resolve
    // through it before any lookup.
    std::map<std::string,std::string> staticAlias;
    std::string_view resolveName(std::string_view n) const {
        if(staticAlias.empty())return n;
        auto it=staticAlias.find(std::string(n));
        return it==staticAlias.end()?n:std::string_view(it->second);
    }

    // v0.23.77-dev: a double that must survive a call on the *other* side of
    // one operator. It is parked in the four-slot gap between the locals and
    // the integer spill area (4000..4032), one slot per nesting level.
    int floatSpillDepth=0;   // ADD X16, SP, #frame: caller stack arguments
    // v0.23.77-dev (milestone 2): the call/syscall scratch grid starts at
    // 4160 in the historical layout. When a function has no aggregate scratch
    // (the part that lives in the tail) it can move the grid down to just above
    // its locals, which is what lets a *calling* function have a small frame.
    // Every instruction that embeds a grid offset is recorded here and adjusted
    // once the new base is known; a site that had to fall back to a base
    // register makes the whole function ineligible.
    struct ScratchFix { size_t at; uint32_t off; int stride; };
    std::vector<ScratchFix> scratchFixes;
    bool recordingScratch=false;
    bool scratchFixable=true;
    uint32_t scratchHigh=0;      // highest absolute grid byte touched
    static int scratchStride(Ty t){
        if(t==Ty::I8)return 1;
        if(t==Ty::U8||t==Ty::Char)return 1;
        if(t==Ty::I16)return 2;
        if(t==Ty::U16)return 2;
        if(t==Ty::U32||t==Ty::I32||t==Ty::Bool)return 4;
        return 8;
    }

    std::vector<size_t> raWords;
    bool usesCallScratch=false;
    bool usesStructScratch=false;
    uint32_t frameBytesUsed=8192;
    uint8_t frameWordsUsed=1;
    bool compact=false;   // v0.23.77-dev: --compact-frames
    void ret(const Expr& e){
        // A local array's storage lives in the frame: returning its address
        // hands the caller a dangling pointer, so reject it at compile time.
        if(e.k==Expr::Var){
            const int slot=lookup(e.name);
            if(slot>=0&&localArrayLength.count(slot))
                throw Error("cannot return a local array (its frame storage does not outlive the call): "+e.name);
        }
        const Ty retTy=currentReturnBool?Ty::Bool:(currentReturnPtr?Ty::Ptr:currentReturnType);
        if(tyIsStruct(retTy)){
            // A struct is built in memory and only then loaded into X0 (and
            // X1), because building it — a literal, a copy, or a call — can
            // clobber both registers on the way.
            const Ty actual=exprType(e);
            if(!(actual==retTy))
                throw Error("return type mismatch in function "+functionName+": expected "+
                            tyNameFull(retTy)+", got "+tyNameFull(actual));
            usesStructScratch=true;
            if(hfaOf(retTy).is){
                // HFA result: build it in claimed scratch (up to
                // 32 bytes, past kRetBuf's 16), then load one
                // member per S/D register v0..v(count-1).
                const HfaInfo hfa=hfaOf(retTy);
                const uint32_t stage=claimScratch(tySize(retTy));
                emitAddOff(kGlobalBase,31,stage);
                emitStructStore(e);
                for(int k=0;k<hfa.count;++k)
                    loadStackOff(k,stage+hfa.offsets[k],hfa.elem);
                releaseScratch(stage);
            } else if(structInMemory(retTy)){
                // Larger than 16 bytes: the caller handed its buffer over in
                // X8, which the prologue saved, so the value goes straight
                // through it and the pointer comes back in X0 either way.
                loadStackOff(kGlobalBase,kSretSlot,Ty::I64);
                emitStructStore(e);
                loadStackOff(0,kSretSlot,Ty::I64);       // a nested call may have taken X8
            } else if(tyIsFloat(retTy)){
                int v=gen(e,retTy);
                // FMOV D0,Dv / S0,Sv: bit 22 selects the double form.
                emit((retTy==Ty::F64?0x1e604000u:0x1e204000u)|(uint32_t(v)<<5));
                releaseTemp(v);
            } else {
                emitAddOff(kGlobalBase,31,kRetBuf);
                emitStructStore(e);
                loadStackOff(0,kRetBuf,Ty::I64);
                if(tySize(retTy)>8)loadStackOff(1,kRetBuf+8,Ty::I64);
            }
        } else {
        const bool isPtr=exprIsPtr(e),isBool=exprIsBool(e);
        if(currentReturnBool){
            if(!isBool&&!isBoolConstant(e))
                throw Error("return type mismatch in function "+functionName+": expected bool");
        } else if(isPtr!=currentReturnPtr&&!(currentReturnPtr&&isNullConstant(e))){
            throw Error("return type mismatch in function "+functionName);
        } else if(isBool){
            throw Error("return type mismatch in function "+functionName+": expected i32, got bool");
        }
        int v=(currentReturnBool&&isBool)?genBool(e):gen(e,retTy);
        if(tyIsFloat(retTy)&&v!=0){
            // A float result returns in D0/S0. The integer MOV
            // below never touched the FP bank, so a result that
            // landed in a nonzero temporary (a conditional's
            // arm, say) returned whatever D0 already held. At
            // v==0 the value is already in D0/S0 and the
            // historical MOV stands, byte for byte.
            emit((retTy==Ty::F64?0x1e604000u:0x1e204000u)|(uint32_t(v)<<5));   // FMOV D/S0, D/Sv
        }else{
            emit((tyIs64(retTy)||currentReturnPtr?0xaa0003e0u:0x2a0003e0u)|(uint32_t(v)<<16));
        }
        releaseTemp(v);
        // A u8/u16 return is narrowed to its declared width before the caller
        // can consume it, exactly as a u8/u16 store is (v0.23.61-dev).
        if(retTy==Ty::U8||retTy==Ty::Char)emit(0x53001c00u);       // UXTB W0, W0
        else if(retTy==Ty::U16)emit(0x53003c00u); // UXTH W0, W0
        else if(retTy==Ty::I8)emit(0x13001c00u);    // SXTB W0, W0
        else if(retTy==Ty::I16)emit(0x13003c00u);   // SXTH W0, W0
        }
        retVoid();
    }
    // v0.23.68-dev: the epilogue shared by value-returning and void returns.
    // A void function's `return;` lands here directly; a value-returning
    // function's ret() fills X0 first and then calls this. The emitted
    // sequence is the same either way — only whether X0 holds a value differs.
    void retVoid(){
        // main return is process exit: exit_group (94), not exit (93,
        // this thread only) -- detached worker/timer threads (Linux
        // coroutine pools, 线程) would otherwise keep the process
        // alive after main returns. Same size, identical for
        // single-threaded programs.
        if(isMain){emit(0xd2800000u|(94u<<5)|8u);emit(0xd4000001u);}
        else {raWords.push_back(code.size());emit(0xf94003feu); // LDR X30, [SP, #off]: patched
            // v0.23.84-dev (limits batch 2): the load is recorded in both
            // layouts now — a frame past 8192 restores X30 from frame-8,
            // and the patch below writes that offset; at 8192 it writes
            // 8184, the word this used to bake in.
            epilogueAdds.push_back(code.size());
            if(compact){emit(0);emit(0);}else emit(0);
            emit(0xd65f03c0u);}
    }
    bool definitelyReturns(const std::vector<Stmt>& ss) const {
        for(const auto& s:ss){
            if(s.k==Stmt::Return)return true;
            if(s.k==Stmt::If&&definitelyReturns(s.thenBody)&&definitelyReturns(s.elseBody))return true;
            // v0.23.49-dev: a switch cannot fall through when it has a
            // default (else the subject may match no case) and every body,
            // the default's included, returns. An empty case body — `case 1:
            // case 2: return 0;` — leaves a matching value with nothing to
            // do, so it counts as falling through, exactly as it behaves.
            if(s.k==Stmt::Switch&&s.hasDefault){
                bool all=true;
                for(const auto& b:s.caseBodies)if(!definitelyReturns(b)){all=false;break;}
                if(all&&definitelyReturns(s.elseBody))return true;
            }
        }
        return false;
    }
    // v0.23.49-dev: the loop a break or continue targets. The unlabeled form
    // takes the innermost open loop, exactly as it always did; a label scans
    // the stack from the inside out and takes the first loop whose name
    // matches, so an inner unlabeled loop is never confused with an outer
    // named one. Sema has already refused a label that names no open loop
    // (and a label that names a loop not enclosing the jump), so the throw
    // here is the defensive twin the unlabeled form wears against an empty
    // stack.
    size_t loopIndexFor(const Stmt& s) const {
        if(s.label.empty()){
            if(loops.empty())throw Error(loc(s.line,s.col,s.k==Stmt::Continue?"continue used outside a loop":"break used outside a loop"));
            return loops.size()-1;
        }
        for(size_t i=loops.size();i-->0;)
            if(loops[i].name==s.label)return i;
        throw Error(loc(s.line,s.col,"no such loop label: "+s.label));
    }
    void execStmt(const Stmt& s){
        // One row per statement: the instruction it begins at, and the line the
        // parser recorded for it. Nested bodies go through execStmt too, so a
        // row exists for every statement at every depth.
        if(emitLineInfo&&s.line!=0)lineRows.push_back({(uint32_t)code.size(),s.line});
        if(s.k==Stmt::Let){
                if(scopes.empty())scopes.emplace_back();
                if(scopes.back().count(s.name))throw Error(loc(s.line,s.col,"duplicate variable in scope: "+s.name));
                if(tyIsStruct(s.ty)&&!s.isArray){
                    // A struct local reserves ceil(size/8) eight-byte frame
                    // slots. Its name binds to the base slot and every use of
                    // it goes through emitStructAddr, which turns the name
                    // into an address — a struct has no register form.
                    const uint32_t size=tySize(s.ty);
                    const int slots=(int)((size+7u)/8u);
                    if(nextSlot+slots>kMaxLocals)
                        throw Error("too many local declarations (limit 500, including parameters)");
                    const int slot=nextSlot;nextSlot+=slots;
                    emit(addImm(kGlobalBase,31,(uint32_t)slot*8));
                    // v0.23.29-dev: a struct local without an initializer is
                    // zero-filled (the frame slots hold XZR), which is the
                    // shape a struct containing an array field takes — its
                    // array fields cannot be set by a literal. A struct literal
                    // initializer is folded as before.
                    if(s.expr)emitStructStore(*s.expr);
                    else for(int i=0;i<slots;++i)emit(0xf90003e0u|31u|((uint32_t(slot+i))<<10)); // STR XZR, [SP, #(slot+i)*8] — Rt must be XZR (31), not x0: a struct local is zeroed from the zero register, never from whatever x0 happens to hold
                    slotTypes[slot]=s.ty;pointerSlots[slot]=false;boolSlots[slot]=false;
                    scopes.back().bind(s.name,slot);
                    // v0.23.32-dev: a struct local is one variable at its base slot.
                    if(emitLineInfo)debugVars.push_back({s.name,s.ty,slot,false,false,{},s.line});
                } else if(s.isArray){
                    // A local T[N] reserves ceil(N*sizeof(T)/8) frame slots, with the
                    // elements packed at their natural width: element i sits at byte
                    // offset slot*8 + i*sizeof(T). The element type is recorded in
                    // slotElemTypes so that every later c[i] read and write uses T's
                    // width. That record used to be missing entirely — elementTypeOf
                    // fell back to I32 for every local array, so `let c: i64[2]` and
                    // `let c: u32[2]` were laid out and addressed as i32 arrays. An
                    // i64 element lost its high word on the way to memory and an
                    // unsigned one was read back sign-extended; the tests that covered
                    // it only compared against constants that had been truncated the
                    // same way, so both sides were wrong together and the suite stayed
                    // green. One constant store per element initializes it at the
                    // declaration point (a let inside a loop re-runs each pass).
                    //
                    // v0.23.28-dev: T is any type now. A bool element is the
                    // 4-byte 0/1 slot a bool scalar has always been; a ptr
                    // element is 8 bytes and takes the null constant or any
                    // other address; a struct element is a copy of the
                    // initializer per element, at slot*8 + i*sizeof(T).
                    const Ty elem=s.ty;
                    const uint32_t esz=tySize(elem);
                    const uint64_t arrayBytes=(uint64_t)s.count*esz;
                    const uint32_t slots=(uint32_t)((arrayBytes+7u)/8u);
                    const uint32_t storageBytes=slots*8u;   // 8-aligned storage
                    // v0.23.84-dev (limits batch 2): where the array lives. An
                    // array that fits the low slots stays there, byte for byte
                    // what the old compiler emitted; one that does not moves
                    // to the high area above the historical 8192-byte frame
                    // (base 8192 + highArrayBytes, 8-aligned), and the frame
                    // grows past 8192 to cover it — see the frame computation
                    // at the end of run(). The parser already caps one array
                    // at kMaxHighArrayBytes, so the first refusal below is
                    // defensive; the second is the real shared-budget guard,
                    // when several large arrays together pass the budget.
                    // A high array's slot is a token from kHighArraySlotBase
                    // (see highArrayBase): it binds the name and carries the
                    // length, but no low slot is consumed for its bytes, so
                    // scalars declared after it still take low slots and
                    // their loadVar immediates stay in range.
                    int slot;uint32_t baseOff;bool isHigh=false;
                    if(nextSlot+(int)slots<=kMaxLocals){
                        slot=nextSlot;nextSlot+=(int)slots;baseOff=(uint32_t)slot*8;
                    } else {
                        if(storageBytes>kMaxHighArrayBytes)
                            throw Error("local array '"+s.name+"' is too large: length "+std::to_string(s.count)+" exceeds the frame limit ("+std::to_string(kMaxHighArrayBytes)+" bytes)");
                        if(highArrayBytes+storageBytes>kMaxHighArrayBytes)
                            throw Error("local array '"+s.name+"' is too large: length "+std::to_string(s.count)+" exceeds the frame limit ("+std::to_string(highArrayBytes)+" of "+std::to_string(kMaxHighArrayBytes)+" high-array bytes already used)");
                        baseOff=8192u+highArrayBytes;highArrayBytes+=storageBytes;isHigh=true;
                        slot=kHighArraySlotBase+(int)highArrayBase.size();highArrayBase[slot]=baseOff;
                    }
                    if(tyIsStruct(elem)){
                        // A provided aggregate is broadcast as before; a
                        // missing one zero-fills storage before element stores.
                        if(s.expr){
                            for(uint32_t i=0;i<s.count;++i){
                                emitAddOff(kGlobalBase,31,baseOff+i*esz);
                                emitStructStore(*s.expr);
                            }
                        } else {
                            // Chinese array literals lower to one indexed
                            // aggregate store per element, after this zero fill.
                            if(isHigh){
                                for(uint32_t i=0;i<slots;++i){
                                    emitAddOff(kGlobalBase,31,baseOff+i*8u);
                                    emit(0xf900021fu); // STR XZR, [X16]
                                }
                            } else {
                                for(uint32_t i=0;i<slots;++i)
                                    emit(0xf90003e0u|31u|((uint32_t(slot+i))<<10));
                            }
                        }
                        pointerSlots[slot]=true;localArrayLength[slot]=s.dims[0];slotDims[slot]=s.dims;slotElemTypes[slot]=elem;scopes.back().bind(s.name,slot);
                    // v0.23.32-dev: a local array is one variable whose type is an
                    // array of `elem`; its base slot is the address the name decays to.
                    if(emitLineInfo)debugVars.push_back({s.name,elem,slot,false,true,s.dims,s.line,(int)baseOff});
                        return;
                    }
                    int64_t value=0;
                    // A ptr element may be filled with an address, which no
                    // constant folder can produce; that path stores the
                    // register the address arrives in, one store per element.
                    const bool addrFill=(elem.k==Ty::Ptr)&&!constantInteger(*s.expr,value)&&exprIsPtr(*s.expr);
                    if(!addrFill){
                        if(!boolArrayValue(*s.expr,value))
                            throw Error("array initializer must be a constant expression: "+s.name);
                        // A bool literal fills a bool element and only a bool
                        // element — sema's rule, mirrored.
                        if(elem!=Ty::Bool&&exprIsBool(*s.expr))
                            throw Error("array initializer type mismatch: expected "+tyNameFull(elem)+", got bool: "+s.name);
                        // v0.23.27-dev: the range check sema applies to the same
                        // declaration, kept here as its defensive twin. (The
                        // masking below still truncates the value to the element
                        // width — that is the ordinary store path, and it now
                        // only ever sees a constant that fits.)
                        value=foldAtExprType(constExprType(*s.expr),elem,value);   // v0.23.77-dev (audit A-06b)
                        if(!initializerFits(elem,*s.expr,value))
                            throw Error("local array initializer does not fit in "+tyNameFull(elem)+": "+s.name+" ("+std::to_string(value)+")");
                    }
                    // The initializer is truncated to the element's width, exactly as a
                    // later c[i] = <literal> would be, and an i64 initializer is
                    // materialized at full width rather than folded to 32 bits.
                    const uint64_t init=(uint64_t)value&(esz>=8?~0ull:((1ull<<(esz*8u))-1ull));
                    // STR's imm12 is scaled by the access size, so the byte offset is
                    // divided by the element size; slot*8 is a multiple of 8 and
                    // i*esz of esz, so the division is always exact.
                    const uint32_t strBase=esz==1?0x39000000u:esz==2?0x79000000u:esz==8?0xf9000000u:0xb9000000u;
                    if(addrFill){
                        for(uint32_t i=0;i<s.count;++i){
                            const int v=gen(*s.expr,Ty::Ptr);   // the address first: X16 is the base
                            emitAddOff(kGlobalBase,31,baseOff+i*esz);
                            emit(storeGlobalT(v,Ty::Ptr));      // STR Xv, [X16]
                            releaseTemp(v);
                        }
                        pointerSlots[slot]=true;localArrayLength[slot]=s.dims[0];slotDims[slot]=s.dims;slotElemTypes[slot]=elem;scopes.back().bind(s.name,slot);
                    // v0.23.32-dev: a local array is one variable whose type is an
                    // array of `elem`; its base slot is the address the name decays to.
                    if(emitLineInfo)debugVars.push_back({s.name,elem,slot,false,true,s.dims,s.line,(int)baseOff});
                        return;
                    }
                    // Runtime-gc (2026-12-13): in shared-object output a
                    // narrow-element constant fill is emitted as 8-byte
                    // stores of the repeated element pattern (XZR for a
                    // zero fill) plus an element-width tail, instead of
                    // one store per element. The template .so carried
                    // 18,936 STRB WZR instructions (75,744 B, 21% of
                    // .text) zeroing u8[512] log buffers one byte at a
                    // time. The array base is 8-aligned in both areas
                    // (slot*8 low, 8192+storageBytes high, storageBytes
                    // a multiple of 8), full chunks stay inside
                    // count*esz bytes, and the tail keeps the element
                    // width, so no neighbouring slot is touched. The
                    // pattern register's low esz bytes are the element
                    // value itself, which is what the tail stores.
                    // Gated on `shared`: static images keep the
                    // historical per-element emission byte for byte.
                    const bool wideFill=shared&&esz<8&&arrayBytes>=16;
                    if(wideFill){
                        uint64_t pattern=0;
                        for(int b=0;b<8;b+=(int)esz)pattern|=init<<(b*8);
                        const int d=init==0?31:temp();
                        if(init!=0)emitMov64(d,pattern);
                        const uint32_t chunkBytes=(uint32_t)(arrayBytes&~uint64_t(7));
                        if(isHigh){
                            emitAddOff(kGlobalBase,31,baseOff);
                            uint32_t chunk=0;
                            for(uint32_t rel=0;rel<chunkBytes;rel+=8){
                                if(rel-chunk>32760u){emitAddOff(kGlobalBase,kGlobalBase,32768u);chunk+=32768u;}
                                emit(0xf9000000u|(((rel-chunk)/8u)<<10)|0x200u|uint32_t(d)); // STR Xd, [X16, #rel]
                            }
                            for(uint32_t rel=chunkBytes;rel<arrayBytes;rel+=esz){
                                if(rel-chunk>(esz==1?4095u:esz==2?8190u:16380u)){emitAddOff(kGlobalBase,kGlobalBase,4096u);chunk+=4096u;}
                                emit(strBase|(((rel-chunk)/esz)<<10)|0x200u|uint32_t(d));
                            }
                        }else{
                            for(uint32_t rel=0;rel<chunkBytes;rel+=8)
                                emit(0xf9000000u|(((baseOff+rel)/8u)<<10)|0x3e0u|uint32_t(d)); // STR Xd, [SP, #baseOff+rel]
                            for(uint32_t rel=chunkBytes;rel<arrayBytes;rel+=esz)
                                emit(strBase|(((baseOff+rel)/esz)<<10)|0x3e0u|uint32_t(d));
                        }
                        if(init!=0)releaseTemp(d);
                    }
                    // v0.23.84-dev (limits batch 2): a high array cannot use
                    // the single [SP, #imm] store — its base alone is past
                    // the scaled imm12 range — so it stores through X16,
                    // rebased by 4096 whenever the element offset would pass
                    // the width's STR window (4095 for u8, 8190 for u16,
                    // 16380 for i32, 32760 for i64). A low array keeps the
                    // loop below it, instruction for instruction.
                    else if(isHigh){
                        emitAddOff(kGlobalBase,31,baseOff);
                        uint32_t chunk=0;
                        const uint32_t maxRel=esz==1?4095u:esz==2?8190u:esz==8?32760u:16380u;
                        for(uint32_t i=0;i<s.count;++i){
                            const uint32_t rel=i*esz;
                            if(rel-chunk>maxRel){emitAddOff(kGlobalBase,kGlobalBase,4096u);chunk+=4096u;}
                            const uint32_t imm=(rel-chunk)/esz;
                            if(init==0){emit(strBase|(imm<<10)|0x200u|31u);continue;} // STR[W|H|B] WZR / STR XZR
                            int d=temp();
                            if(esz==8){
                                emitMov64(d,init);
                            } else {
                                emit(0x52800000u|(((uint32_t)init&0xffffu)<<5)|uint32_t(d)); // MOVZ Wd, #low
                                if((uint32_t)init>>16)emit(0x72a00000u|((((uint32_t)init>>16)&0xffffu)<<5)|uint32_t(d)); // MOVK Wd, #high, LSL #16
                            }
                            emit(strBase|(imm<<10)|0x200u|uint32_t(d));
                            releaseTemp(d);
                        }
                    } else for(uint32_t i=0;i<s.count;++i){
                        const uint32_t imm=(uint32_t(slot*8)+i*esz)/esz;
                        if(init==0){emit(strBase|(imm<<10)|0x3e0u|31u);continue;} // STR[W|H|B] WZR / STR XZR
                        int d=temp();
                        if(esz==8){
                            emitMov64(d,init);
                        } else {
                            emit(0x52800000u|(((uint32_t)init&0xffffu)<<5)|uint32_t(d)); // MOVZ Wd, #low
                            if((uint32_t)init>>16)emit(0x72a00000u|((((uint32_t)init>>16)&0xffffu)<<5)|uint32_t(d)); // MOVK Wd, #high, LSL #16
                        }
                        emit(strBase|(imm<<10)|0x3e0u|uint32_t(d));
                        releaseTemp(d);
                    }
                    // The base slot carries the array length; the name decays to a ptr
                    // (its frame address) wherever a value is expected.
                    pointerSlots[slot]=true;localArrayLength[slot]=s.dims[0];slotDims[slot]=s.dims;slotElemTypes[slot]=elem;scopes.back().bind(s.name,slot);
                    // v0.23.32-dev: a local array is one variable whose type is an
                    // array of `elem`; its base slot is the address the name decays to.
                    if(emitLineInfo)debugVars.push_back({s.name,elem,slot,false,true,s.dims,s.line,(int)baseOff});
                } else {
                    if(nextSlot>=kMaxLocals)throw Error("too many local declarations (limit 500)");
                    const bool actualPtr=exprIsPtr(*s.expr),actualBool=exprIsBool(*s.expr);
                    if(s.isBool){
                        if(!actualBool&&!isBoolConstant(*s.expr))
                            throw Error("type mismatch initializing '"+s.name+"': expected bool");
                    } else if(s.isPtr){
                        // v0.23.26-dev: `let p: ptr = 0;` — the null constant.
                        if(!actualPtr&&!isNullConstant(*s.expr))throw Error("type mismatch initializing '"+s.name+"': expected ptr");
                    } else {
                        if(actualPtr)throw Error("type mismatch initializing '"+s.name+"': expected i32, got ptr");
                        if(actualBool)throw Error("type mismatch initializing '"+s.name+"': expected i32, got bool");
                        // v0.23.27-dev: sema's range check, mirrored.
                        int64_t cv=0;
                        if(constantInteger(*s.expr,cv)){
                            cv=foldAtExprType(constExprType(*s.expr),s.ty,cv);   // v0.23.77-dev (audit A-06b)
                            if(!initializerFits(s.ty,*s.expr,cv))
                                throw Error("local initializer does not fit in "+tyNameFull(s.ty)+": "+s.name+" ("+std::to_string(cv)+")");
                        }
                    }
                    int slot=nextSlot++;
                    // A bool-initialized slot is materialized as 0/1 (genBool); a
                    // plain 0/1 constant goes through the ordinary i32 path.
                    if(isZeroLiteral(*s.expr)&&!tyIsFloat(s.ty)){
                        emit(storeVarT(31,slot,s.ty));
                    }else{
                        int v=(s.isBool&&actualBool)?genBool(*s.expr):gen(*s.expr,s.ty);
                        emit(storeVarT(v,slot,s.ty));releaseTemp(v);
                    }
                    pointerSlots[slot]=s.isPtr;boolSlots[slot]=s.isBool;slotTypes[slot]=s.ty;scopes.back().bind(s.name,slot);
                    // v0.23.37-dev: a fn-pointer local keeps its signature,
                    // keyed by frame slot, for an indirect call to consult.
                    if(s.isFunc){slotFuncSig[slot]=s.funcSig;slotIsFunc[slot]=true;}
                    // v0.23.34-dev: a `ptr<T>` local keeps the stride its
                    // declared element type names, so `p[i]` through the
                    // variable scales as `&arr` did at the point it was bound.
                    if(tyIsPtrToElem(s.ty))slotElemTypes[slot]=ptrElemType(s.ty);
                    // v0.23.32-dev: a scalar local, named and typed for the debugger.
                    if(emitLineInfo)debugVars.push_back({s.name,s.ty,slot,false,false,{},s.line});
                }
            } else if(s.k==Stmt::Assign){
                const std::string_view an=resolveName(s.name);   // v0.23.77-dev: static locals
                int slot=lookup(an);
                if(slot>=0){
                    if(localArrayLength.count(slot))throw Error("cannot assign to an array as a whole: "+std::string(an));
                    if(tyIsStruct(slotType(slot))){
                        emit(addImm(kGlobalBase,31,(uint32_t)slot*8));
                        emitStructStore(*s.expr);
                    } else {
                        const bool isPtr=pointerSlots.count(slot)&&pointerSlots.at(slot);
                        const bool isBool=boolSlots.count(slot)&&boolSlots.at(slot);
                        const bool actualPtr=exprIsPtr(*s.expr),actualBool=exprIsBool(*s.expr);
                        if(isBool){
                            if(!actualBool&&!isBoolConstant(*s.expr))throw Error("type mismatch assigning variable: "+std::string(an)+" (expected bool)");
                        } else if(isPtr){
                            // v0.23.26-dev: `p = 0;` clears a pointer.
                            if(!actualPtr&&!isNullConstant(*s.expr))throw Error("type mismatch assigning variable: "+std::string(an));
                        } else {
                            if(actualPtr||actualBool)throw Error("type mismatch assigning variable: "+std::string(an));
                        }
                        if(isZeroLiteral(*s.expr)&&!tyIsFloat(slotType(slot))){
                            emit(storeVarT(31,slot,slotType(slot)));
                        }else{
                            int v=(isBool&&actualBool)?genBool(*s.expr):gen(*s.expr,slotType(slot));
                            emit(storeVarT(v,slot,slotType(slot)));releaseTemp(v);
                        }
                    }
                }
                else if(globals.count(an)){
                    if(arrayGlobals.count(an))throw Error(loc(s.line,s.col,"cannot assign to an array as a whole: "+std::string(an)));
                    if(tyIsStruct(globalTypeOf(an))){
                        emitGlobalAddress(an);
                        emitStructStore(*s.expr);
                    } else {
                        const bool isBool=boolGlobals.count(an)!=0;
                        const bool actualBool=exprIsBool(*s.expr);
                        if(isBool&&!actualBool&&!isBoolConstant(*s.expr))throw Error("type mismatch assigning variable: "+std::string(an)+" (expected bool)");
                        if(!isBool&&actualBool)throw Error("type mismatch assigning variable: "+std::string(an)+" (expected i32)");
                        if(isZeroLiteral(*s.expr)&&!tyIsFloat(globalTypeOf(an))){
                            emitGlobalAddress(an);emit(storeGlobalT(31,globalTypeOf(an)));
                        }else{
                            int v=(isBool&&actualBool)?genBool(*s.expr):gen(*s.expr,globalTypeOf(an));
                            emitGlobalAddress(an);emit(storeGlobalT(v,globalTypeOf(an)));releaseTemp(v);
                        }
                    }
                }
                else throw Error(loc(s.line,s.col,"assignment to unknown variable: "+std::string(an)));
            } else if(s.k==Stmt::FieldAssign){
                // p.f = v : compute the value first (it may clobber x16), then
                // the field's address, then store through it. A struct-typed
                // field is a whole-struct copy through the same address.
                const Ty field=exprType(*s.idx);
                if(tyIsStruct(field)){
                    emitStructAddr(*s.idx);
                    emitStructStore(*s.expr);
                } else {
                    int v=(field==Ty::Bool&&exprIsBool(*s.expr))?genBool(*s.expr):gen(*s.expr,field);
                    emitStructAddr(*s.idx);
                    emit(storeGlobalT(v,field));
                    releaseTemp(v);
                }
            } else if(s.k==Stmt::IndexAssign){
                const std::string_view an=resolveName(s.name);   // v0.23.77-dev: static locals
                // v0.23.34-dev: `p[i] = v` where p is a typed pointer (an array
                // parameter, or a variable bound to `&arr`) is the localPtr
                // path below: the base slot holds the address, elementTypeOf
                // now answers the element's real type from slotElemTypes, and
                // emitElemIndex strides at that width — no separate branch.
                //
                // buf[i] = v : evaluate the index and the value first (either may clobber x16),
                // then materialize the base, add the scaled index, and store.
                const int slot=lookup(an);
                const bool localArray=slot>=0&&localArrayLength.count(slot)!=0;
                const bool localPtr=slot>=0&&!localArray&&pointerSlots.count(slot)&&pointerSlots.at(slot);
                if(slot>=0&&!localArray&&!localPtr)throw Error("cannot index non-array variable: "+std::string(an));
                if(!localArray&&!localPtr){
                    if(!globals.count(an))throw Error("assignment to unknown array: "+std::string(an));
                    if(!arrayGlobals.count(an))throw Error("cannot index non-array global: "+std::string(an));
                }
                checkArrayBounds(an,*s.idx);
                if(exprIsPtr(*s.idx))throw Error("pointer indexing is not supported yet");
                const Ty elem=elementTypeOf(an);
                // v0.23.28-dev: the value is checked against the element type
                // instead of being refused whenever it is an address. A ptr
                // stores into a `ptr[N]` (which is the point of one), and a
                // bool no longer lands in an i32 element as the integer 1.
                if(exprIsPtr(*s.expr)&&elem.k!=Ty::Ptr)
                    throw Error("type mismatch assigning array element of '"+std::string(an)+"': expected "+tyNameFull(elem)+", got ptr");
                // v0.23.31-dev: two or more subscripts — the target is the
                // chain's own address, computed level by level, and the store
                // goes through it exactly as a one-dimensional element's does.
                if(s.idx->k==Expr::Index&&s.idx->name.empty()){
                    // v0.23.62-dev: a struct store parks the destination in the
                    // frame itself (emitStructStore reloads X16 per field), so
                    // it keeps addressing first. A scalar store does not: its
                    // value is generated BEFORE the address, because evaluating
                    // the right-hand side can materialize a global's address
                    // into X16 — where the target address lives — and the store
                    // used to land on the wrong location entirely.
                    if(tyIsStruct(elem)){emitIndexAddr(*s.idx);emitStructStore(*s.expr);return;}
                    int v=gen(*s.expr,elem);
                    emitIndexAddr(*s.idx);
                    emit(storeGlobalT(v,elem)); // STR <T>v, [X16]
                    releaseTemp(v);
                    return;
                }
                int r=gen(*s.idx);
                emitBoundsCheck(an,*s.idx,r);
                // v0.23.36-dev: an array parameter remembers its length — mirror the
                // check emitElemAddr does for reads. arrayLengthOf still returns 0 for
                // a parameter (so AddrOf typing is untouched), hence the explicit
                // paramArrayLength lookup here. The earlier emitBoundsCheck is a no-op
                // for parameters and the second one does the real work.
                if(!an.empty()){int aslot=lookup(an);
                    if(aslot>=0&&paramArrayLength.count(aslot)){
                        checkArrayBounds(paramArrayLength[aslot],*s.idx);
                        emitBoundsCheck(paramArrayLength[aslot],*s.idx,r);
                    }
                }
                // A struct element is a copy through its address — the same
                // store a struct variable takes — not a value in a register.
                if(tyIsStruct(elem)){
                    if(localPtr)emit(loadVar64(kGlobalBase,slot)); // LDR X16, [SP, #slot*8]
                    else if(localArray)emitAddOff(kGlobalBase,31,arrayBaseOff(slot)); // ADD X16, SP, #base
                    else emitGlobalAddress(an);
                    emitElemIndex(r,elem);
                    releaseTemp(r);
                    emitStructStore(*s.expr);
                    return;
                }
                int v=gen(*s.expr,elem);
                if(localPtr)emit(loadVar64(kGlobalBase,slot)); // LDR X16, [SP, #slot*8]
                else if(localArray)emitAddOff(kGlobalBase,31,arrayBaseOff(slot)); // ADD X16, SP, #base
                else emitGlobalAddress(an);
                emitElemIndex(r,elem);
                emit(storeGlobalT(v,elem)); // STR <T>v, [X16]
                releaseTemp(v);releaseTemp(r);
            } else if(s.k==Stmt::DerefAssign){
                if(!exprIsPtr(*s.idx))throw Error("dereference assignment requires a ptr expression");
                const Ty inner=exprType(*s.idx);
                const Ty elem=tyIsPtrToElem(inner)?ptrElemType(inner):Ty::I32;
                // v0.23.62-dev: the value is generated at the element's own
                // width, the way every other store does (Let, Assign,
                // FieldAssign, IndexAssign). Taking the default i32 used to
                // sign-extend a negative into the low half and then store it
                // with a 64-bit STR, so `*p = -5` on a ptr<i64> wrote
                // 4294967291.
                int address=gen(*s.idx);int value=gen(*s.expr,elem);
                if(tyIsPtrToElem(inner))emit(storeAtT(value,address,0,elem)); // STRB/STRH/STR/STR X (v0.23.61-dev)
                else if(exprIsPtr(*s.expr))emit(0xf9000000u|(uint32_t(address)<<5)|uint32_t(value)); // STR Xt, [Xn] (ptr store)
                else emit(0xb9000000u|(uint32_t(address)<<5)|uint32_t(value)); // STR Wt, [Xn] (i32 store)
                releaseTemp(value);releaseTemp(address);
            } else if(s.k==Stmt::Trap){
                emit(brk(1));
            } else if(s.k==Stmt::Expr){
                // v0.23.39-dev: a discarded call. Compute it (the callee's side
                // effects run) but drop the result — the register gen() returns
                // is the top of the temp pool, so it is released here the same
                // way an assignment releases the value it just stored.
                int d=gen(*s.expr);releaseTemp(d);
            } else if(s.k==Stmt::Return){
                // v0.23.68-dev: a void function's `return;` carries no value.
                if(s.expr)ret(*s.expr);else retVoid();
            }
            else if(s.k==Stmt::If){
                size_t toElse;const int cond=emitCondition(*s.expr,toElse);
                block(s.thenBody,true);size_t toEnd=code.size();emit(0);patchCond(toElse,cond,(int)code.size());block(s.elseBody,true);patchBranch(toEnd,code.size());
            } else if(s.k==Stmt::Break){
                if(s.label.empty()&&loops.empty()) throw Error("break used outside a loop");
                loops[loopIndexFor(s)].breaks.push_back(code.size()); emit(0);
            } else if(s.k==Stmt::Continue){
                if(s.label.empty()&&loops.empty()) throw Error("continue used outside a loop");
                loops[loopIndexFor(s)].continues.push_back(code.size()); emit(0);
            } else if(s.k==Stmt::DoWhile){
                // v0.23.77-dev: the body runs once, then the condition decides.
                // `continue` jumps to the condition, not to the body, and
                // `break` to the end — the same targets the other loops have.
                size_t bodyStart=code.size();
                loops.push_back({bodyStart,{},{},s.label});
                block(s.thenBody,true);
                size_t condAt=code.size();
                for(size_t at:loops.back().continues)patchBranch(at,condAt);
                size_t toEnd;const int cond=emitCondition(*s.expr,toEnd);
                size_t back=code.size();emit(branch((int)back,(int)bodyStart));
                size_t loopEnd=code.size();
                patchCond(toEnd,cond,(int)loopEnd);
                for(size_t at:loops.back().breaks)patchBranch(at,loopEnd);
                loops.pop_back();
            } else if(s.k==Stmt::While){
                size_t loopStart=code.size();size_t toEnd;const int cond=emitCondition(*s.expr,toEnd);
                loops.push_back({loopStart,{},{},s.label});block(s.thenBody,true);size_t back=code.size();emit(branch((int)back,(int)loopStart));size_t loopEnd=code.size();patchCond(toEnd,cond,(int)loopEnd);for(size_t at:loops.back().breaks)patchBranch(at,loopEnd);for(size_t at:loops.back().continues)patchBranch(at,loopStart);loops.pop_back();
            } else if(s.k==Stmt::For){
                // for (init; cond; step) body — observable semantics of
                // { init; while (cond) { body; step; } }: the initializer runs
                // once inside the loop's own scope (a let there is not visible
                // after the loop), the step sits between the body and the
                // back-edge, and continue branches to the step.
                scopes.emplace_back();
                for(const auto& init:s.forInit)execStmt(init);
                size_t loopStart=code.size();size_t toEnd;const int cond=emitCondition(*s.expr,toEnd);
                loops.push_back({loopStart,{},{},s.label});block(s.thenBody,true);
                size_t stepAt=code.size();
                for(size_t at:loops.back().continues)patchBranch(at,stepAt);
                for(const auto& step:s.forStep)execStmt(step);
                size_t back=code.size();emit(branch((int)back,(int)loopStart));size_t loopEnd=code.size();
                patchCond(toEnd,cond,(int)loopEnd);   // same cond as while: branch out when the test is false
                for(size_t at:loops.back().breaks)patchBranch(at,loopEnd);
                loops.pop_back();
                scopes.pop_back();
            } else if(s.k==Stmt::Switch){
                // switch (subject) { case C: body ... default: body } with
                // Pascal semantics: each body runs to its end and drops out
                // of the statement — no fallthrough, and a `break` inside a
                // body still means the innermost loop, because a switch
                // never opens one. The shape is a comparison chain: the
                // subject is evaluated once into a frame slot (a spill, not
                // a named local), each case reloads it and compares it
                // against its constant — the same CMP + B.EQ an `==`
                // condition emits — and a body's end jumps to the statement's
                // single exit. The default, when present, is the chain's
                // else; without one, a subject matching no case falls
                // straight through to the exit.
                const Ty subjTy=exprType(*s.expr);
                if(!tyIsInteger(subjTy))
                    throw Error(loc(s.line,s.col,"switch subject must be an integer, not "+tyNameFull(subjTy)));
                if(nextSlot>=kMaxLocals)
                    throw Error(loc(s.line,s.col,"too many locals: the switch subject needs a frame slot (limit 500)"));
                const int subjSlot=nextSlot++;
                int subjReg=gen(*s.expr,subjTy);
                emit(storeVarT(subjReg,subjSlot,subjTy));releaseTemp(subjReg);
                std::vector<size_t> toEnds;
                for(size_t i=0;i<s.caseExprs.size();++i){
                    int a=temp();emit(loadVarT(a,subjSlot,subjTy));
                    // CMP a, b at the subject's width — W for the 32-bit
                    // types, X for i64/u64, exactly as emitCondition picks
                    // for a comparison of the same operands. A small
                    // case literal rides the CMP immediate (size2).
                    // Volume3: case 0 skips with CBNZ, no CMP.
                    const bool caseZero=isZeroLiteral(*s.caseExprs[i]);
                    if(!caseZero&&!emitCmpLiteral(a,*s.caseExprs[i],tyIs64(subjTy))){
                        int b=gen(*s.caseExprs[i],subjTy);
                        emit((tyIs64(subjTy)?0xeb00001fu:0x6b00001fu)|((uint32_t(b)&0x1f)<<16)|((uint32_t(a)&0x1f)<<5));
                        releaseTemp(b);
                    }
                    const int skipCond=caseZero
                        ?cbzCond(a,tyIs64(subjTy),true):1;
                    releaseTemp(a);
                    // The chain is an if-style "branch on mismatch": B.NE (cond
                    // 1) skips this case's body to the next case, and the body
                    // falls through into the chain when the subject matches.
                    size_t skip=code.size();emit(0);          // patched to B.NE/CBNZ, once the body's end is known
                    block(s.caseBodies[i],true);
                    toEnds.push_back(code.size());emit(0);    // the body's end jumps to the exit
                    patchCond(skip,skipCond,code.size());     // subject != this case value, skip the body
                }
                if(s.hasDefault)block(s.elseBody,true);
                for(size_t at:toEnds)patchBranch(at,code.size());
            }
    }
    void block(const std::vector<Stmt>& ss, bool newScope=false){
        if(newScope)scopes.emplace_back();
        // v0.23.77-dev: a `static` declaration's storage was laid out by the
        // parser and its name is a global before Codegen ever looks, so the
        // statement that stands in its place generates nothing.
        for(const auto&s:ss){ if(s.k==Stmt::Nop)continue; execStmt(s); }
        if(newScope)scopes.pop_back();
    }
    std::vector<uint32_t> run(const Function& f){
        staticAlias.clear();
        for(const auto& st:f.statics)staticAlias[st.first]=st.second;
        // v0.23.68-dev: a void function returns nothing, so it may fall off
        // the end of its body — there is no value to be missing. Only a
        // value-returning function must definitely return.
        if(f.retType!=Ty::Void&&!definitelyReturns(f.body))throw Error(functionName+" may fall through without returning "+(f.returnPtr?"ptr":f.returnBool?"bool":"i32")+"; add a return or make both if/else branches return");
        // Linux 信号回调 restorer 跳板 (stdlib-t-linux/网络操作.t
        // 信号.注册处理): the kernel enters the handler with x30 =
        // restorer and SP at the sigframe; the handler returns here
        // with SP back at the sigframe, and rt_sigreturn (139) reads
        // the ucontext from SP. Any prologue (frame subtract, x30
        // spill) would move SP off the sigframe and corrupt the
        // return, so this one function is emitted bare, exactly the
        // glibc shape: mov x8,#139; svc #0. The trailing branch is
        // unreachable (sigreturn never returns on success; on failure
        // the kernel kills the process) and only keeps a fall-through
        // from running into the next function.
        if(functionName=="__aster_cn_t_linux_sig_restorer"){
            emit(0xd2801168u);                   // MOV X8,#139 (rt_sigreturn)
            emit(0xd4000001u);                   // SVC #0
            emit(0x14000000u);                   // B . (unreachable)
            return code;
        }
        // The prologue belongs to the declaration, not to the first statement.
        if(emitLineInfo&&f.line!=0)lineRows.push_back({0u,f.line});
        scopes.emplace_back();
        currentReturnPtr=f.returnPtr;currentReturnBool=f.returnBool;currentReturnType=f.retType;
        // One frame slot per parameter, except a struct, which takes one per
        // eight bytes of its layout. Every parameter used to take exactly one,
        // and still does when it is not a struct, so the numbering of every
        // pre-existing function is unchanged.
        const ArgLayout lay=layoutArgs(f.paramTypes,f.params.size());
        int slot=0;
        for(size_t i=0;i<f.params.size();++i){
            const Ty pt=f.paramTypes[i];
            const int width=tyIsStruct(pt)?(int)((tySize(pt)+7u)/8u):1;
            if(slot+width>kMaxLocals)throw Error("too many parameters (limit 500, counted in eight-byte slots)");
            scopes.back().bind(f.params[i],slot);
            // v0.23.32-dev: a parameter is a variable at its own slot; a struct
            // one is named at its first slot, which is its address.
            if(emitLineInfo)debugVars.push_back({f.params[i],pt,slot,true,false,{},f.line});
            pointerSlots[slot]=f.paramPtr[i];boolSlots[slot]=i<f.paramBool.size()&&f.paramBool[i];slotTypes[slot]=pt;
            // v0.23.37-dev: a fn-pointer parameter keeps its signature, keyed
            // by frame slot, for an indirect call through it to consult.
            if(i<f.paramIsFunc.size()&&f.paramIsFunc[i]){slotFuncSig[slot]=f.paramFuncSig[i];slotIsFunc[slot]=true;}
            // v0.23.34-dev: an array parameter (`fn f(a: i32[4])`) is a slot
            // holding the array's address, typed to stride at the element's
            // real width. Recording the element type here is what makes
            // `a[i]` inside the body stride by sizeof(i32) rather than a
            // hard-coded 4 — and by 8 for an i64 parameter, 1 for a u8 one.
            if(tyIsPtrToElem(pt)){pointerSlots[slot]=true;slotElemTypes[slot]=ptrElemType(pt);
                // v0.23.36-dev: an array parameter remembers its dimensions, so a
                // subscript through it can be bounds-checked. slotDims feeds the
                // multi-dimensional chain (emitIndexAddr); paramArrayLength feeds the
                // single-dimensional read path (emitElemAddr's pointer branch) and the
                // write path (gen(Stmt::Assign)).
                if(i<f.paramDims.size()&&!f.paramDims[i].empty()){
                    slotDims[slot]=f.paramDims[i];
                    paramArrayLength[slot]=(uint32_t)dimsProduct(f.paramDims[i]);
                }
            }
            slot+=width;
        }
        nextSlot=slot;
        // v0.23.77-dev: an f64 parameter arrives in a d register (d0-d7 for the
        // first eight, the stack after that) and an f64 result comes back in d0
        // — AAPCS64's FP bank, allocated independently of x0-x7.
        const bool haveMainArgs=isMain&&!f.params.empty();
        if(compact){
            if(haveMainArgs)emit(0x910003f0u);   // ADD X16, SP, #0 — the initial SP, before the frame moves
            frameWords.clear();
            frameWords.push_back(code.size());emit(0);frameWords.push_back(code.size());emit(0);   // SUB SP pair
        } else {
            frameWords.clear();
            frameWords.push_back(code.size());emit(0);   // the historical single SUB SP, #8192
        }
        // v0.23.51-dev: point TPIDR_EL0 at this image's thread-local block before
        // any TLS access. The block's base is a link-time constant resolved by
        // ADRP/ADD against __aster_tls_block, materialized into X17 so the MSR
        // can take it directly (no extra move). The stub sits after the frame
        // placeholder so the SUB SP fixup at code[0] (below) leaves it intact.
        // Never in the dynamic PIE shape (extVarGat): the
        // interpreter already pointed TPIDR_EL0 at the real TLS
        // area (libc's errno lives there), and clobbering it
        // with our own block base would break every libc TLS
        // access after entry. Our own thread-locals are reached
        // through TLSDESC descriptors there instead.
        if(isMain&&hasTls&&!extVarGat){
            size_t adrp=code.size();
            emit(0x90000000u|17u);                            // ADRP X17, __aster_tls_block
            relocations.push_back({uint64_t(adrp)*4,"__aster_tls_block",kRelAdrp});
            size_t add=code.size();
            emit(0x91000000u|(17u<<5)|17u);                   // ADD  X17, X17, #lo12:__aster_tls_block
            relocations.push_back({uint64_t(add)*4,"__aster_tls_block",kRelAddLo});
            emit(0xd51bd051u);                                // MSR TPIDR_EL0, X17
        }
        if(isMain&&!f.params.empty()){
            // v0.23.77-dev: the kernel enters a static image with argc at
            // [sp] and argv at [sp+8]; x0/x1 are unspecified — they are only
            // set when a dynamic loader hands over to a program. The frame is
            // already allocated (8192 bytes by default, more for a function
            // with large local arrays — see the frame computation at the end
            // of run()), so the initial stack pointer is sp + frame and the
            // three arguments are read from there into x0/x1/x2, which is
            // exactly where the parameter loop below expects a first, second
            // and third one.
            // SP is addressable only by ADD (immediate), whose imm12 tops out
            // at 4095, so 8192 is built from 4095 + 4095 + 2.
            if(compact){
                // X16 holds the initial SP: the prologue captured it before the
                // frame moved the stack pointer.
            } else {
                // v0.23.84-dev (limits batch 2): recorded, so a frame past
                // 8192 patches the first word to one shifted ADD and the
                // other two to NOPs; at 8192 the three words stand.
                mainArgsWords.push_back(code.size());emit(0x913FFFF0u);            // ADD  X16, SP, #4095
                mainArgsWords.push_back(code.size());emit(0x913FFE10u);            // ADD  X16, X16, #4095
                mainArgsWords.push_back(code.size());emit(0x91000A10u);            // ADD  X16, X16, #2     ; X16 = initial SP
            }
            emit(0xF9400200u);            // LDR  X0, [X16]        ; argc
            emit(0x91002201u);            // ADD  X1, X16, #8      ; argv
            emit(0x8B000C22u);            // ADD  X2, X1, X0, LSL #3
            emit(0x91002042u);            // ADD  X2, X2, #8       ; envp = argv + 8*(argc+1)
        }
        if(!isMain){
            // v0.23.84-dev (limits batch 2): the store is recorded in both
            // layouts now — a frame past 8192 saves X30 at frame-8, and the
            // patch at the end of run() writes that offset; at 8192 it
            // writes 8184, the word this used to bake in.
            raWords.push_back(code.size());emit(0xf90003feu); // STR X30, [SP, #off]: patched
        }
        // A struct larger than 16 bytes is returned through the buffer the
        // caller handed over in X8. Every return writes through it, and X8 is
        // a scratch register a nested call is free to take, so it is saved.
        if(!isMain&&structInMemory(f.retType)){usesStructScratch=true;storeStackOff(8,kSretSlot,Ty::I64);}
        for(size_t i=0;i<f.params.size();++i){
            const Ty pt=f.paramTypes[i];
            const int pslot=scopes.back().findSlot(f.params[i]);
            const uint32_t pbase=uint32_t(pslot)*8u;
            if(tyIsFloat(pt)){
                if(lay.fp[i]>=0){
                    emit(storeVarT(lay.fp[i],pslot,pt));   // STR D/St, [SP, #slot*8]
                } else {
                    // A ninth FP argument arrives on the stack, at the caller's
                    // outgoing area: X16 = SP + frame, then LDR D/S from it.
                    emitIncomingBase();
                    // The address is X16 + the byte offset; LDR D scales its
                    // immediate by 8, LDR S by 4, so the immediate differs.
                    emit(pt==Ty::F64
                        ?(0xfd400000u|((lay.stackOff[i]/8u)<<10)|(uint32_t(kGlobalBase)<<5))
                        :(0xbd400000u|((lay.stackOff[i]/4u)<<10)|(uint32_t(kGlobalBase)<<5)));
                    emit(storeVarT(0,pslot,pt));
                }
                continue;
            }
            if(tyIsStruct(pt)){
                // A struct parameter always arrives as memory the caller owns:
                // in registers it is one or two eight-byte halves to spill, and
                // on the stack or behind a pointer it is a copy to make.
                emit(addImm(17,31,pbase));
                if(hfaOf(pt).is&&lay.fp[i]>=0){
                    // HFA in FP registers: spill one member per
                    // S/D register to its slot offset.
                    const HfaInfo hfa=hfaOf(pt);
                    for(int k=0;k<hfa.count;++k)
                        storeStackOff(lay.fp[i]+k,pbase+hfa.offsets[k],hfa.elem);
                } else if(lay.reg[i]>=0&&!structInMemory(pt)){
                    emit(storeVar64(lay.reg[i],pslot));
                    if(tySize(pt)>8)emit(storeVar64(lay.reg[i]+1,pslot+1));
                } else if(lay.reg[i]>=0){
                    emit(movX(kGlobalBase,lay.reg[i]));         // X16: the caller's copy
                    emitStructCopy(17,kGlobalBase,tySize(pt));
                } else if(structInMemory(pt)){
                    emitIncomingBase();
                    emit(loadIncomingArgT(lay.stackOff[i],Ty::I64));
                    emitStructCopy(17,kGlobalBase,tySize(pt));
                } else {
                    emitIncomingBase();
                    emit(addImm(kGlobalBase,kGlobalBase,lay.stackOff[i]));
                    emitStructCopy(17,kGlobalBase,argBytes(pt));
                }
                continue;
            }
            if(lay.reg[i]>=0)emit(storeVarT(lay.reg[i],pslot,pt));
            else {
                emitIncomingBase();
                const uint32_t incomingOffset=lay.stackOff[i];
                if(incomingOffset>16380)throw Error("incoming argument offset exceeds load range");
                emit(loadIncomingArgT(incomingOffset,pt));
                emit(storeVarT(16,pslot,pt));
            }
        }
        if(injectInit&&isMain){size_t at=code.size();emit(0x94000000u);relocations.push_back({uint64_t(at)*4,initSymbol,kRelCall26});}
        block(f.body);
        // v0.23.68-dev: a void function may fall off the end of its body with
        // no explicit `return;`, in which case the epilogue must still be
        // emitted — there is simply no value to place in X0. A value-returning
        // function is guaranteed by the definitelyReturns check to end in a
        // return of its own, so it needs nothing here; for a void function we
        // append the epilogue only when control can actually reach the end.
        if(f.retType==Ty::Void&&!definitelyReturns(f.body))retVoid();
        if(nextTemp!=0)throw Error("internal compiler error: temporary register leak");
        if(nextSlot>kMaxLocals)throw Error("too many local declarations (limit 500, including parameters)");
        // v0.23.77-dev: the frame this function actually needs. Without a call
        // and without an aggregate copy or aggregate return it keeps none of
        // the compiler scratch: frame = locals + the saved return address,
        // rounded to the 16 bytes AAPCS64 wants. Everything else keeps the
        // historical 8 KiB layout, whose scratch offsets are absolute.
        // v0.23.77-dev (milestone 2): a function with calls may shrink too, by
        // moving the call/syscall grid from its historical 4160 down to just
        // above the locals. Only functions that need the aggregate tail (struct
        // copies, struct arguments, sret) keep both where they were: the tail is
        // still addressed absolutely at 8024..8184, so the frame must reach it.
        const uint32_t localsBytes=uint32_t(nextSlot)*8u;
        const uint32_t localBase=(localsBytes+15u)&~15u;
        bool rebase=false;
        uint32_t frameBytes=8192u, raOff=8184u;
        // v0.23.77-dev (audit): the incoming-argument base used to be patched
        // with an *unscaled* ADD imm12, which holds 0..4095 only. A compact
        // frame larger than that wrote the size into the Rn/Rd fields and
        // corrupted the instruction - silently at exactly 4096, badly above
        // it. v0.23.82-dev (D-01): the base now reserves two words up front
        // (emitIncomingBase) and is patched with the framePairX16 pair below,
        // the same two-word encoding the frame move uses, so frames up to
        // 4096 + 4095 = 8191 compact instead of falling back to 8192. Only a
        // frame that would need more than 8191 still keeps the default.
        // v0.23.80-dev (P1-8): the recorded fixes fall in two blocks — the
        // spill block [4000,4160) (the float park and the integer spill area)
        // and the grid [4160,scratchHigh). The grid moves to just above the
        // locals, as before; the spill block moves to just above the grid,
        // preserving the gaps inside each block. A fix below 4000 cannot be
        // placed (nothing below the locals is free) and refuses the
        // compaction, as does any fix that would not fit its scaled range.
        uint32_t gridExtent=0,spillSpan=0;
        auto rebaseOff=[&](uint32_t off)->uint32_t{
            if(off>=4160u)return localBase+(off-4160u);
            return localBase+gridExtent+(off-4000u);
        };
        if(compact&&!usesStructScratch&&scratchHigh>4160u&&scratchFixable){
            // Validate the whole grid before touching a byte: every recorded
            // immediate must stay inside its own scaled range once moved.
            gridExtent=scratchHigh-4160u;
            for(const auto& fx:scratchFixes){
                if(fx.off>=4000u&&fx.off<4160u){
                    const uint32_t e=fx.off+uint32_t(fx.stride);
                    if(e-4000u>spillSpan)spillSpan=e-4000u;
                }
            }
            bool ok=true;
            for(const auto& fx:scratchFixes){
                if(fx.off<4000u){ok=false;break;}
                const uint32_t no=rebaseOff(fx.off);
                if(no/uint32_t(fx.stride)>4095u){ok=false;break;}
            }
            if(ok){
                const uint32_t end=localBase+gridExtent+spillSpan;
                const uint32_t want=(end+8u+15u)&~15u;
                if(want<=8191u){
                    frameBytes=want;
                    raOff=frameBytes-8u;
                    rebase=(frameBytes<8192u);
                } else {
                    ok=false;
                }
            }
        } else if(compact&&!usesCallScratch&&!usesStructScratch&&scratchFixes.empty()){
            // v0.23.80-dev (P1-8): without a recorded fix there is nothing to
            // rebase, so the frame may shrink to the locals. A non-empty fix
            // list here would mean an absolute [SP, #4000..] access survived
            // unrecorded — shrinking under it is the bug, so stay at 8192.
            // The bound is the same two-word limit as the grid branch (a leaf
            // can never reach it: 500 slots cap localsBytes at 4000), so the
            // two branches cannot drift apart again.
            const uint32_t want=(localsBytes+8u+15u)&~15u;
            if(want<=8191u){
                frameBytes=want;
                raOff=frameBytes-8u;
            }
        }
        // v0.23.84-dev (limits batch 2): a function with high arrays grows
        // past the historical frame. The high area starts at 8192, the
        // return address takes the 8 bytes at the new top, and the frame is
        // rounded up to a 4096 multiple so the prologue and the epilogue
        // stay one shifted SUB/ADD each in both layouts (framePair's fast
        // path below, and the single-word patch for the default layout).
        // The compact branches above can only shrink the frame — their
        // wants are at most 8191 and the grid they rebase sits below 8192 —
        // so raising it here cannot disturb a rebased grid or the tail.
        // The 32768 cap is kMaxFrameBytes (the return-address immediate);
        // the declaration-time budget already holds highArrayBytes inside
        // it, so the throw is defensive only.
        if(highArrayBytes>0){
            const uint32_t highNeed=(8192u+highArrayBytes+8u+4095u)&~4095u;
            if(highNeed>frameBytes)frameBytes=highNeed;
        }
        if(frameBytes>kMaxFrameBytes)
            throw Error("internal compiler error: frame exceeds 32768 bytes");
        raOff=frameBytes-8u;
        frameBytesUsed=frameBytes;
        frameWordsUsed=compact?2u:1u;
        auto framePair=[&](uint32_t size,bool sub)->std::pair<uint32_t,uint32_t>{
            const uint32_t base=sub?0xd10003ffu:0x910003ffu;   // SUB/ADD SP, SP, #imm12
            const uint32_t wide=sub?0xd14007ffu:0x914007ffu;   // SUB/ADD SP, SP, #0x1, LSL #12 (4096)
            // v0.23.84-dev (limits batch 2): a frame past 8191 is always a
            // 4096 multiple (the high-array floor rounds it), so it moves in
            // one shifted SUB/ADD (imm12 = size/4096, LSL #12) with a NOP
            // second word. Frames of 8191 and below keep the encodings they
            // always had.
            if(size>8191u&&(size%4096u)==0u)
                return {base|((size/4096u)<<10)|0x400000u,0xd503201f};
            if(size<=4095u)return {base|(size<<10),0xd503201f};// NOP second
            const uint32_t rest=size-4096u;
            return {wide,rest==4096u?wide:(base|(rest<<10))};
        };
        // v0.23.82-dev (D-01): X16 = SP + frame, the same two-word encoding
        // as framePair with the destination moved from SP to X16. Encodings
        // verified against the disassembler, not just the bit math: the wide
        // first word is ADD X16, SP, #1, LSL #12 (0x914007f0), the wide
        // second word ADD X16, X16, #1, LSL #12 (0x91400610).
        auto framePairX16=[&](uint32_t size)->std::pair<uint32_t,uint32_t>{
            // v0.23.84-dev (limits batch 2): as framePair — a frame past
            // 8191 is a 4096 multiple and takes one shifted ADD X16, SP,
            // #n, LSL #12 with a NOP second word.
            if(size>8191u&&(size%4096u)==0u)
                return {0x91400000u|((size/4096u)<<10)|0x3f0u,0xd503201f};
            if(size<=4095u)return {0x910003f0u|(size<<10),0xd503201f}; // ADD X16, SP, #size; NOP
            const uint32_t rest=size-4096u;
            return {0x914007f0u,rest==4096u?0x91400610u:(0x91000210u|(rest<<10))};
        };
        // v0.23.84-dev (limits batch 2): the default frame is 8192 or a 4096
        // multiple past it, so one shifted SUB/ADD carries either — n=2 is
        // the historical 0xd1400bff / 0x91400bff word, byte for byte.
        const uint32_t framePages=frameBytes/4096u;
        if(compact){
            const auto sp0=framePair(frameBytes,true);
            code[frameWords[0]]=sp0.first;code[frameWords[1]]=sp0.second;
        } else {
            code[frameWords[0]]=0xd14003ffu|(framePages<<10);   // SUB SP, SP, #n, LSL #12
        }
        auto patchImm12=[&](size_t at,uint32_t off){code[at]=(code[at]&~(0xFFFu<<10))|((off/8u)<<10);};
        for(size_t at:raWords)patchImm12(at,raOff);
        // The caller's stack arguments sit at the frame's far end: SP + the frame
        // this function just allocated. The default layout's single ADD #8192 is
        // already right; a compact frame takes the framePairX16 pair, which
        // covers (4096, 8191] with two ADDs and keeps the small-frame shape
        // (ADD #frame, NOP) byte for byte apart from the reserved NOP word.
        // v0.23.84-dev (limits batch 2): in the default layout the same word
        // is patched to the shifted form when the frame grew past 8192.
        if(compact)
            for(size_t at:incomingBaseWords){const auto bp=framePairX16(frameBytes);code[at]=bp.first;code[at+1]=bp.second;}
        else
            for(size_t at:incomingBaseWords)code[at]=0x914003f0u|(framePages<<10); // ADD X16, SP, #n, LSL #12
        // v0.23.84-dev (limits batch 2): main's three ADDs build 8192; a
        // larger frame is one shifted ADD, the other two words NOPs.
        if(frameBytes>8192u&&mainArgsWords.size()==3){
            code[mainArgsWords[0]]=0x914003f0u|(framePages<<10);
            code[mainArgsWords[1]]=0xd503201fu;
            code[mainArgsWords[2]]=0xd503201fu;
        }
        if(rebase){
            for(const auto& fx:scratchFixes){
                const uint32_t no=rebaseOff(fx.off);
                code[fx.at]=(code[fx.at]&~(0xFFFu<<10))|((no/uint32_t(fx.stride))<<10);
            }
        }
        if(compact){
            const auto sp1=framePair(frameBytes,false);
            for(size_t at:epilogueAdds){code[at]=sp1.first;code[at+1]=sp1.second;}
        } else {
            for(size_t at:epilogueAdds)code[at]=0x914003ffu|(framePages<<10);   // ADD SP, SP, #n, LSL #12
        }
        return code;
    }

};

} // namespace aster
