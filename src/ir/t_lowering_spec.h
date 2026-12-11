// .t lowering entry points — P3 implementation header.
//
// This was the P2 spec-only placeholder header: 11 entries taking
// (const TProgram&, name) because the .t AST did not exist yet. P3
// landed the .t AST (parser/t_frontend/t_ast.h, TProgram in
// namespace aster) and the lowering implementation
// (src/ir/t_lowering.cpp), so the entries now take real .t AST node
// types (const TClassDecl&, const TEventDecl&, ...). The canonical
// declarations live in ir/t_lowering.h; this header re-exports them
// so the spec's entry list and the code stay one-to-one:
//
//   total entry            tLowerProgram
//   T-01 class/inheritance tLowerClassToStruct
//   T-02 construction      tLowerConstructor
//   T-03 generics          tLowerGenericMonomorphize
//   T-04 定义事件           tLowerEventDeclaration
//   T-05 event blocks      tLowerEventBlock
//   T-06 layout            tLowerLayout
//   T-07 property accessors tLowerPropertyAccessors
//   T-08 interface equiv.  tLowerInterfaceEquivalent (S4-AT-4 (a))
//   T-09 closure adapter   tLowerClosureAdapter (declared only;
//                          .t has no closures, P3 never calls it)
//   T-10 strings           tLowerStringRepresentation
#pragma once

#include "ir/t_lowering.h"
