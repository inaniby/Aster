// .t lowering entry points — SPEC-ONLY placeholders (P2).
//
// This header declares one entry function per lowering rule in
// T-LOWERING-SPEC.md (same directory). It declares ONLY: there are no
// definitions here, no function bodies, and no implementation. P3 writes
// the bodies, once t_frontend (src/parser/t_frontend/) exists and the
// open items in the spec (S4-AT-4, S4-AT-10, U-01-1, S4-AT-3/18) are
// decided.
//
// Placeholder types — read before using:
//   * `struct TProgram` is FORWARD-DECLARED, not defined: the .t AST does
//     not exist yet (P3 builds t_frontend). Every entry takes the whole
//     program plus the item's name as a key, instead of a real .t AST node.
//     P3 replaces `const TProgram& + name` with the real node type
//     (e.g. `const TClassDecl&`) once t_frontend lands the AST.
//   * Output parameters use only already-headerized classic AST types from
//     "common/ast.h" (aster::Function / aster::Global / aster::StructDef).
//     No other lowering-local types are named here.
//   * `tLowerInterfaceEquivalent` (T-08) and `tLowerClosureAdapter` (T-09)
//     are declared for spec completeness only: T-08 waits on S4-AT-4, T-09
//     is not called by P3 at all (.t has no closures; see the spec).
//
// This header is NOT included by any existing file (do not add an include
// line anywhere for it), and it is NOT wired into any build (CMakeLists.txt
// and the g++ command are untouched). It must compile standalone:
//   g++ -std=c++17 -fsyntax-only -Isrc src/ir/t_lowering_spec.h
#pragma once

#include <string>
#include <vector>

#include "common/ast.h"

namespace aster {

// Forward declaration only. The .t AST is a P3 deliverable; until then this
// type is intentionally incomplete and no entry may dereference it.
struct TProgram;

// Total entry (spec §0.1, §12): lowers a whole resolved .t program into
// classic AST. The per-rule entries below are the units P3 implements;
// this driver calls them in program order.
void tLowerProgram(const TProgram& program,
                   std::vector<Function>& outFunctions,
                   std::vector<Global>& outGlobals,
                   std::vector<StructDef>& outStructs);

// T-01 class + single inheritance -> struct + vtable.
// Emits the class StructDef (vtable-pointer field first), the vtable table
// StructDef, the vtable value Global, and one Function per method.
void tLowerClassToStruct(const TProgram& program,
                         const std::string& className,
                         std::vector<StructDef>& outStructs,
                         std::vector<Function>& outFunctions,
                         std::vector<Global>& outGlobals);

// T-02 construction + automatic object creation -> constructor Function.
// Emits the constructor and initializer Functions for the class; `创建`
// expressions lower to calls to the constructor. The allocation source is
// undecided (spec U-02-1) and is NOT encoded in this signature.
void tLowerConstructor(const TProgram& program,
                       const std::string& className,
                       std::vector<Function>& outFunctions);

// T-03 generics -> monomorphization.
// Emits one StructDef + cloned Functions per instantiation of the named
// generic class. The instantiation name mangling is undecided (U-03-1).
void tLowerGenericMonomorphize(const TProgram& program,
                               const std::string& className,
                               std::vector<StructDef>& outStructs,
                               std::vector<Function>& outFunctions);

// T-04 `定义事件` (event signature declaration, no body) -> event
// signature record. The record's destination is undecided (U-04-1:
// lowering-local table vs. classic AST Global), so this entry takes no
// output parameter yet; P3 adds one once U-04-1 is decided.
void tLowerEventDeclaration(const TProgram& program,
                            const std::string& eventName);

// T-05 event handler block + by-name dispatch -> method + registry.
// Emits one Function per handler block and the by-name registry entries
// (registry shape undecided, U-05-1: static table vs. registration calls).
void tLowerEventBlock(const TProgram& program,
                      const std::string& className,
                      const std::string& eventName,
                      std::vector<Function>& outFunctions,
                      std::vector<Global>& outGlobals);

// T-06 layout (`@组件配置` / `@布局属性` / widths -1/-2) -> method +
// layout values. Emits the initialization statements for the annotated
// variable. The -1/-2 encoding is undecided (S4-AT-10) and is NOT encoded
// in this signature.
void tLowerLayout(const TProgram& program,
                  const std::string& variableName,
                  std::vector<Function>& outFunctions,
                  std::vector<Global>& outGlobals);

// T-07 property accessors -> methods + field-access rewrite.
// Emits one getter Function per `属性读` and one setter Function per
// `属性写`, and rewrites field reads/writes to accessor calls in the
// bodies already emitted. The getter/setter name mangling is undecided
// (U-07-1).
void tLowerPropertyAccessors(const TProgram& program,
                             const std::string& className,
                             std::vector<Function>& outFunctions);

// T-08 interface -> no lowering; `@后缀代码("implements …")` gets an
// equivalent form. BLOCKED on S4-AT-4: do not implement or call before
// that decision lands. Declared here only so the spec's entry list and
// this header stay one-to-one.
void tLowerInterfaceEquivalent(const TProgram& program,
                               const std::string& className);

// T-09 closure -> .t has no closures. NOT called by P3. Reserved adapter
// for the future reuse of the bilingual closure lowering
// (CnClosureTypeInfo: closure-type struct + captured environment); see
// the spec for the interface note.
void tLowerClosureAdapter(const TProgram& program,
                          const std::string& closureName);

// T-10 strings (`文本`) -> representation fixed at the lowering layer.
// Maps `文本` to Ty::string() (Ty::Ptr + isString) and lowers string
// literals to isString Globals. No GC, no destructors (spec §T-10).
void tLowerStringRepresentation(const TProgram& program,
                                std::vector<Global>& outGlobals,
                                std::vector<Function>& outFunctions);

} // namespace aster
