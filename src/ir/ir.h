// IR / lowering module (P1 shell).
//
// This is the home the bilingual lowering moves to in P2
// (MASTER-PLAN §3 P2, DESIGN §9): the lowering layer that turns a parsed
// program (bilingual AST today, .t AST in P4) into the classic AST
// (Function/Global) the Sema -> Codegen -> compileProgram pipeline consumes.
// Lowering-only by design (S4-AT-3 / S4-AT-18, recommended (a)): no Typed IR.
//
// P1 status: SHELL ONLY. The implementations still live in src/aster.cpp
// (the bilingual lowering region, formerly aster.cpp:19822-32861) as file
// -local `static` functions, and this module is NOT linked into the build
// yet (not in CMakeLists.txt, not in the g++ command). P2 moves the
// implementations here and drops the `static`s.
//
// Entry points (signatures copied verbatim from src/aster.cpp):
//   * cnProgramToAster — the bilingual-lowering entry: a resolved
//     aster_cn::Program in, lowered std::vector<Function> out (globals
//     filled by reference). Declared below; defined in aster.cpp:12523
//     until P2 moves it.
//   * cnBuildRegistry — the registry builder cnProgramToAster calls
//     (program-pure tables + per-TU remainder). NOT declared here yet:
//     its signature names lowering-local types that still live in
//     aster.cpp (struct CnBinding at :3114, struct CnStringPool at :1936)
//     and takes its ownership predicate as a template parameter
//     (template <typename OwnsSource>). P2 header-izes those types first,
//     then the declaration moves here.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "cn_parser.hpp"
#include "common/ast.h"
#include "ir/ir_types.h"  // P2: Cn* lowering types (namespace aster)

namespace aster {

// Bilingual lowering entry point (P2 moves the definition here from
// src/aster.cpp, where it is currently a file-local `static` function).
// A resolved aster_cn::Program in, lowered functions out; `globals` is
// filled by reference. The remaining parameters are the per-TU knobs the
// driver passes (see the definition for what each one does).
std::vector<Function> cnProgramToAster(const aster_cn::Program& programInput,
                                       std::vector<Global>& globals,
                                       bool countCheck,
                                       const std::string& onlySource = "",
                                       bool requireMain = true,
                                       const std::set<std::string>* forceConstructedClasses = nullptr,
                                       uint64_t poolSalt = 0,
                                       const std::map<std::string, std::string>* packageFileOwners = nullptr,
                                       const std::map<std::string, std::string>* fileImportOwners = nullptr,
                                       uint64_t helperSalt = 0,
                                       bool skipPreprocess = false,
                                       const std::string* registryKey = nullptr,
                                       const std::map<std::string, aster_cn::Language>* sourceLanguages = nullptr);

} // namespace aster
