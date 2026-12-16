// .t lowering — src/ir/t_lowering.h
//
// P3 implementation of T-LOWERING-SPEC.md (T-01..T-10) plus the §12
// supplementary specs (T-STATEMENT-SPEC.md, T-OPERATOR-SPEC.md,
// T-LOCAL-EVENT-SPEC.md, T-ANNOTATION-TABLE.md). Lowering-only
// (S4-AT-3/18): a .t AST (parser/t_frontend/t_ast.h) is translated in
// one pass into the classic AST (common/ast.h) that the existing
// Sema -> Codegen -> compileProgram pipeline consumes. No Typed IR.
//
// Decisions baked in (do not re-litigate here):
//   * U-01-1: .t products use the bilingual `__aster_cn_` prefix and
//     the bilingual symbol shapes (__aster_cn_method_<hex>_<hex>,
//     __aster_cn_static_field_..., __aster_cn_new_class_...,
//     __aster_cn_class_vtable_...), reusing cnMangleSymbolPart.
//   * S4-AT-4 (a): interface equivalence is the new explicit syntax
//     recorded as a binding relation; @前缀代码/@后缀代码 are
//     transitional pass-through records for P4, never silently dropped.
//   * S4-AT-10 (a) / S4-DES-3 (b): layout width/height keep the .t
//     encoding (-1 = fill parent, -2 = wrap content) verbatim in the
//     layout records and in the lowered initializer values.
//
// P3 choices for the spec's "P3 decides" items are documented at the
// implementation site in t_lowering.cpp and summarised in the P3
// lowering log; the load-bearing ones:
//   * U-04-1: event signatures live in a lowering-local table that is
//     also exported in TLoweringResult::events (no classic-AST Global).
//   * U-05-1: event dispatch is a static registry table Global
//     (__aster_cn_t_event_registry_<hex>) plus registration calls at
//     订阅事件()/local-event sites to the external runtime primitive
//     __aster_cn_t_event_register (P5 supplies it; P3 only declares).
//   * U-07-1: getter = __aster_cn_method_<class>_get_<hex>,
//     setter = __aster_cn_method_<class>_set_<hex> (OP-4 operator
//     symbols likewise use readable _op_<word> suffixes).
//   * @code/code (S-13): Java bodies are not classic-AST code. Each
//     block becomes a call to an external placeholder function and a
//     binding record carrying the raw Java text for P4/P7; the .t
//     statements around it lower normally. Nothing is dropped.
//   * Unresolved cross-file types/members (single-file lowering of a
//     library file) are recorded in notes as TD-F-301-class items and
//     lowered through opaque-pointer placeholders / external stubs, so
//     a lowering对照 run completes and reports them instead of
//     pretending they resolved. strictUnresolved turns them into
//     errors (build-t uses the default: report, then build).
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "common/ast.h"
#include "parser/t_frontend/t_ast.h"

namespace aster {

struct TLoweringOptions {
    // When true, an unresolved cross-file type/member is an error
    // instead of a recorded note + placeholder.
    bool strictUnresolved = false;
};

// One P4-bound record produced by lowering: binding (指代类/imports/
// value rules/interface relations/@code), manifest (permissions,
// manifest fragments, themes), or resources. Lowering only registers;
// P4 consumes. `value` is the annotation argument rendered as text
// (string literal contents, or the dotted constant reference).
struct TBindingRecord {
    std::string kind;  // e.g. "指代类", "导入Java", "附加权限", "code"
    std::string owner; // owning class name ("" when program-level)
    std::string name;  // member / symbol the record attaches to
    std::string value;
    unsigned line = 0;
    unsigned column = 0;
};

// T-04: one 定义事件 signature (U-04-1: lowering table, exported here).
struct TEventSignature {
    std::string ownerClass;
    std::string name;
    std::vector<std::string> paramTypeNames;
    std::string returnTypeName; // "" = void
    std::vector<Ty> paramTypes;
    Ty returnType = Ty::Void;
};

// T-05: one event handler block (事件 <name> in a class), exported
// so the carrier bootstrap can wire the 创建完毕 handler directly.
// This is NOT the T-04 signature table above: a handler exists
// whether or not the class also carries a 定义事件 declaration for
// it, and the bootstrap must key on the handler, never on the
// signature (P5c device round 1: keying on signatures silently
// fell back to the layout text and the handler body never ran).
struct TEventHandlerRecord {
    std::string ownerClass;
    std::string name;   // event name, e.g. 创建完毕
    std::string symbol; // synthesized handler function symbol
};

// T-06: one @组件配置 property application. width/height keep the .t
// encoding: -1 fill, -2 wrap (S4-AT-10 (a)); other integers are dp
// values as written. isParentProp marks `$权重`-style entries, which
// lower to a two-argument call on the parent layout variable.
struct TLayoutRecord {
    std::string ownerClass;
    std::string variable;
    std::string property;
    bool isParentProp = false;
    bool isRoot = false;
    std::string parentVariable;
    std::string valueText; // rendered value expression
    bool hasIntValue = false;
    int64_t intValue = 0; // -1/-2 preserved verbatim for 宽度/高度
};

// P7b: one code placeholder external and the leaf it stands for, so
// the driver can map a degraded single-line leaf back to the exact
// placeholder symbol(s) it replaces (generic instantiations mint one
// symbol per instantiation of the same leaf). kind is "single-line"
// (CodeStmt), "single-code" (method = code <expr>), "code-block"
// (@code), "code-expr" (code in value position) or "code-member"
// (@code member method). owner is the registry class name
// (instantiations keep their <...> suffix), member the enclosing
// .t method/property name, line the leaf's source line.
struct TCodeLeafRecord {
    std::string symbol;
    std::string owner;
    std::string member;
    std::string kind;
    unsigned line = 0;
    // P7e mixed/event-body code: .t locals/parameters the Java
    // text references as #name (captures for the synthetic DEX
    // leaf), with their .t type names from the lowering frame.
    // writeBack = the Java text assigns to #name, so the leaf
    // must return the new value for the native side to store.
    struct Capture {
        std::string name;
        std::string typeName;
        bool writeBack = false;
    };
    std::vector<Capture> captures;
    // P7e: the enclosing body is an event handler block (the
    // code statement sits in 事件 ... 结束 事件), so the
    // synthetic leaf's receiver is the event target.
    bool eventBody = false;
    // P7e split-fragment code (try { ... } catch spliced around
    // .t statements): the exact Java text for this record when
    // it does not correspond to one source code statement.
    std::string javaText;
};

struct TLoweringResult {
    std::vector<Function> functions;
    std::vector<Global> globals;
    // StructDefs minted by lowering. They are also registered in the
    // backend's g_structs/g_structIndex (Ty sids index that table);
    // this copy is the对照/dump view. Do not re-register them.
    std::vector<StructDef> structs;
    std::vector<TBindingRecord> bindings;
    std::vector<TEventSignature> events;
    std::vector<TEventHandlerRecord> eventHandlers;
    std::vector<TLayoutRecord> layouts;
    // Unresolved cross-file references and other recorded gaps, one
    // line each, in first-seen order (deduplicated).
    std::vector<std::string> notes;
    int classCount = 0;
    int methodCount = 0;      // defined (non-external) methods
    int externalCount = 0;    // external stubs/placeholders declared
    int codeBlockCount = 0;   // @code/code blocks externalised
    int stringLiteralCount = 0;
    // P6: annotation arguments that were constant references
    // (e.g. @附加权限（安卓权限.文件权限_读取）) resolved to the
    // literal value of a class defined in the same program. Zero in
    // single-file lowering when the defining file is absent (the
    // reference is then a TD-F-301 note instead).
    int resolvedAnnotationConstants = 0;
    std::vector<TCodeLeafRecord> codeLeaves;
    // P7e @嵌入式代码 call-site inlining: methods whose form is
    // paired-block / variable-reference / caller-context (or an
    // expression splicing a 变体型 type parameter) are inlined
    // at every call site and mint no placeholder external.
    // Keys are "owner.member@line"; the driver skips these in
    // the leaf inventory and counts them as embedded-degraded.
    std::vector<std::string> embeddedInline;
    // Embedded sites by form (expression/paired-block/
    // caller-context/variable-reference), for the summary line.
    std::vector<std::pair<std::string, int>> embeddedForms;
    // P7f 等待 <同步调用> sites wrapped as worker tasks
    // (S4-AT-37: worker-thread execution, resume on the
    // calling thread), for the summary line.
    int awaitSyncCalls = 0;
    // P7f network paired-block sequences inlined
    // (GET/POST异步请求 ... 结束网络请求）, call sites.
    int embeddedNetworkInline = 0;
};

// P7e @嵌入式代码 method classification, recorded during lowering
// for call-site inlining. (Moved here from t_lowering.cpp so a
// lower segment can carry the additions a step made.)
struct TEmbeddedMethod {
    std::string owner;
    std::string name;
    std::string form;   // expression|paired-block|caller-context|
                        // variable-reference
    std::string role;   // open|middle|close|context|none
    std::string context;  // #sys<line>|#sys<source>|bare:e|thread|-
    std::string bodyText;
    std::vector<std::pair<std::string, std::string>> params;
    std::vector<std::string> varRefs;
    std::string returnTypeName;
    bool isStatic = false;
    bool inlineOnly = false;
    unsigned line = 0;
};

// ------------------------------------------------------------------
// Incremental lowering segments (2026-12-16).
//
// A whole-program lower is a sequence of steps in a fixed order:
// per-class string-literal collection, per-class body lowering
// (initial classes, then generic instantiations as queued),
// per-class constructors, and a tail (event registry +
// primitives). Each step's complete effect is recorded as a
// segment: the result slices it appended plus every shared-state
// delta later steps can observe (counters, name/string pools --
// derivable from the slices --, struct-table writes, class-info
// flags, layout statements, embedded-code registrations).
//
// Replay re-runs only the cheap program-wide prelude (prescan +
// class registration, which must point at the current program's
// declarations) and then, per step, either moves the recorded
// segment's slices into the result and re-applies its delta, or
// re-lowers the step for real when its owning class changed.
// A re-lowered step must reproduce the recorded delta *shape*
// (same counters advanced, same function/global/string symbol
// sets, same struct writes, same class-info delta, same notes);
// any mismatch aborts the replay and the caller falls back to a
// full lower, so a segment can only ever save time, never change
// the result. The caller gates replay on an unchanged program
// signature fingerprint (member signatures, annotations, bases,
// const literals -- everything another class's lowering reads)
// and names the changed classes; generic-template and
// embedded-code classes must be reported changed whenever their
// file changed, because other steps clone/inline their bodies.
struct TLowerSegment {
    std::string step;   // "str:<class>" | "class:<owner>" |
                        // "inst:<owner>" | "ctor:<owner>" | "tail"
    std::string owner;  // owning class ("" for tail)
    // Slice location in the result a recording/replay produced:
    // begin/count per result vector, in the order functions,
    // globals, bindings, events, eventHandlers, layouts,
    // codeLeaves, notes, embeddedInline. A segment held for
    // replay instead carries its slices in the vectors below
    // (counts match sliceCount) and the ranges are stale.
    std::array<size_t, 9> sliceBegin{};
    std::array<size_t, 9> sliceCount{};
    bool relowered = false;  // replay output: step ran for real
    // Result slices appended by the step, in order (replay input
    // only; recording/replay output leaves these empty and uses
    // the ranges above, so no AST is ever deep-copied).
    std::vector<Function> functions;
    std::vector<Global> globals;
    std::vector<TBindingRecord> bindings;
    std::vector<TEventSignature> events;
    std::vector<TEventHandlerRecord> eventHandlers;
    std::vector<TLayoutRecord> layouts;
    std::vector<TCodeLeafRecord> codeLeaves;
    std::vector<std::string> notes;
    std::vector<std::string> embeddedInline;
    // embeddedForms is a counted map in the result; a step records
    // the (form, delta) pairs it added, in first-seen order.
    std::vector<std::pair<std::string, int>> embeddedFormDeltas;
    // Result counter deltas.
    int methodDelta = 0;
    int externalDelta = 0;
    int codeBlockDelta = 0;
    int stringLiteralDelta = 0;
    int resolvedAnnotationDelta = 0;
    int awaitSyncDelta = 0;
    int embeddedNetworkDelta = 0;
    // Shared counters after the step (absolute values; replay
    // checks the running counters land exactly here).
    int nextString = 0;
    int nextCode = 0;
    int nextTemp = 0;
    int nextArrayLit = 0;
    int nextEmbeddedPair = 0;
    int nextSynthetic = 0;
    // Declared-primitive flags after the step, in context order:
    // alloc, concat, order, eventRegister, arrayLength, strLength,
    // allocArray, arena, excPrimitives, eventRegistry, capturePack,
    // embeddedExternals.
    std::vector<char> flagsAfter;
    std::string globalBaseClassAfter;
    // Array-literal constructor cache additions (key -> symbol).
    std::vector<std::pair<std::string, std::string>> arrayLitAdds;
    // Embedded-code registrations made by the step.
    std::vector<TEmbeddedMethod> embeddedAdds;
    // Layout initializer statements appended per owner (folded
    // into that owner's constructor step).
    std::vector<std::pair<std::string, std::vector<Stmt>>> layoutAdds;
    // Generic instantiations registered by the step, in order:
    // registry name, template class name, substitution. Replay
    // re-registers them against the current program (decl
    // pointers must be current); the placeholder struct sid each
    // registration allocated is reproduced by registration order
    // and checked against structWrites.
    struct NewClass {
        std::string registryName;
        std::string templateName;
        std::map<std::string, std::string> subst;
    };
    std::vector<NewClass> newClasses;
    std::vector<std::string> instantiationAdds;  // queue appends
    // Struct-table writes: (sid, definition) for assignments and
    // appends alike, in write order. Appends have sid == table
    // size before the write. Placeholder appends from newClasses
    // registration are NOT recorded here (registration replays
    // them); every other write is.
    std::vector<std::pair<int, StructDef>> structWrites;
    std::vector<std::pair<std::string, int>> structIndexAdds;
    // Class-info mutations: final flag/vtable values for every
    // class the step touched.
    struct ClassDelta {
        std::string name;
        bool bodiesLowered = false;
        bool structLaidOut = false;
        bool ctorLowered = false;
        bool ctorNeeded = false;
        int vtableSid = -1;
        std::string vtableGlobal;
    };
    std::vector<ClassDelta> classDeltas;
    // Embedded-pair state after the step (small maps, snapshot).
    std::map<std::string, std::vector<std::string>> embeddedOpenPairs;
    std::map<std::string, std::string> embeddedLastPair;
    // Interleaving of newClasses ('n'), structWrites ('w') and
    // structIndexAdds ('x') in recording order: placeholder struct
    // sids are allocated by registration, so replay must apply
    // registrations and struct writes in the original order.
    std::vector<std::pair<char, size_t>> applyOrder;
    std::string currentFileAfter;
};

struct TLowerSegmentSet {
    // Caller-supplied program signature fingerprint the segments
    // were recorded under; replay requires the same value.
    std::string signatureFingerprint;
    std::vector<TLowerSegment> steps;
    int classCount = 0;
};

struct TLowerIncrementalStats {
    bool replayed = false;
    int stepsReplayed = 0;
    int stepsRelowered = 0;
    std::string fallbackReason;  // when replayed == false
};

// Opaque lowering state (class registry, scopes, string pool, ...).
// Defined in t_lowering.cpp; the per-rule entries below take it by
// reference so tLowerProgram can drive them in program order.
struct TLoweringContext;

// Total entry (spec §0.1): lower a whole .t program into classic AST.
// Throws aster::Error on a lowering error (including an undecided
// AN-* annotation, which is never silently dropped).
TLoweringResult tLowerProgram(const TProgram& program,
                              const TLoweringOptions& options = {});

// Full lower that also records the segment set (for a later
// incremental replay). The result is exactly tLowerProgram's.
TLoweringResult tLowerProgramRecording(
    const TProgram& program, const TLoweringOptions& options,
    const std::string& signatureFingerprint,
    TLowerSegmentSet& segmentsOut);

// Incremental lower: replay `previous` (moved from; its slices
// move into the result), re-lowering only steps owned by
// `changedClasses`. Returns false (result/segmentsOut untouched
// in meaning, stats.fallbackReason set) when the replay cannot
// be proven identical to a full lower; the caller then runs
// tLowerProgramRecording. On success segmentsOut is the updated
// segment set for the next edit. Throws aster::Error exactly
// where a full lower of this program throws (a changed class
// that no longer lowers is an error, not a fallback).
bool tLowerProgramIncremental(
    const TProgram& program, const TLoweringOptions& options,
    const std::string& signatureFingerprint,
    const std::set<std::string>& changedClasses,
    TLowerSegmentSet previous, TLoweringResult& resultOut,
    TLowerSegmentSet& segmentsOut, TLowerIncrementalStats& stats);

// One-line-per-item对照 dump of a lowering result.
std::string tLoweringDump(const TProgram& program,
                          const TLoweringResult& result);

// --- Per-rule entries (real .t AST node types; see T-LOWERING-SPEC) ---

// T-01 class + single inheritance -> struct (vptr first, base fields
// flattened) + vtable table StructDef + vtable value Global + methods.
void tLowerClassToStruct(TLoweringContext& ctx, const TClassDecl& cls);

// T-02 constructor + initializer Functions (__aster_cn_new_class_* /
// __aster_cn_init_class_*); 创建 expressions call the constructor.
void tLowerConstructor(TLoweringContext& ctx, const TClassDecl& cls);

// T-03 generics -> monomorphization: one instantiated class (struct +
// cloned methods) per generic-argument list; returns its registry
// name (e.g. 集合<文本>). Default type arguments are filled in.
std::string tLowerGenericMonomorphize(TLoweringContext& ctx,
                                      const TClassDecl& cls,
                                      const std::vector<TTypeRef>& args);

// T-04 定义事件 -> event signature record (no Function).
void tLowerEventDeclaration(TLoweringContext& ctx, const TClassDecl& cls,
                            const TEventDecl& decl);

// T-05 event handler block -> synthesized method + registry entry.
// owner is nullptr for a local (method-body) event block, in which
// case scopeName names the enclosing method for symbol isolation
// (LE-1) and the caller emits the in-method registration call (LE-2:
// at the block's position). Returns the synthesized symbol name.
std::string tLowerEventBlock(TLoweringContext& ctx,
                             const TClassDecl* owner,
                             const TEventBlock& block,
                             const std::string& scopeName);

// T-06 @组件配置 on a field -> layout records + initializer
// statements (property writes / parent-layout calls / root marker).
// Width/height -1/-2 are preserved (.t encoding, S4-AT-10 (a)).
std::vector<Stmt> tLowerLayout(TLoweringContext& ctx,
                               const TClassDecl& cls,
                               const TFieldDecl& field);

// T-07 属性读/属性写 (keyword and annotation forms) -> getter/setter
// Functions; field-access rewriting happens in expression lowering.
void tLowerPropertyAccessors(TLoweringContext& ctx, const TClassDecl& cls);

// T-08 interface equivalence (S4-AT-4 (a)): records the implements /
// extends relation from the explicit form and from transitional
// @前缀代码/@后缀代码 pass-through; produces no classic AST.
void tLowerInterfaceEquivalent(TLoweringContext& ctx, const TClassDecl& cls);

// T-09 closure adapter: interface only. .t has no closures, so P3
// declares this entry and never calls or defines it. A future .t
// closure feature reuses the bilingual closure lowering
// (CnClosureTypeInfo: closure-type struct + captured environment;
// see T-LOWERING-SPEC.md T-09) behind this signature.
void tLowerClosureAdapter(TLoweringContext& ctx, const std::string& name);

// T-10 strings: 文本 -> Ty::string(); every string/long-string
// literal in the program is interned once as an isString rodata
// Global (NUL-terminated, no length header, no GC/destructors).
void tLowerStringRepresentation(TLoweringContext& ctx,
                                const TProgram& program);

} // namespace aster
