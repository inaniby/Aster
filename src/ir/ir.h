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

// P2 segment 3 restores the entry-point declarations here
// (cnProgramToAster and the other driver-called lowering functions)
// once their definitions move into namespace aster in ir.cpp.
// (The P1 declaration of cnProgramToAster was removed in segment 2:
// while ::cnProgramToAster is still defined in src/aster.cpp, the
// aster:: declaration would make the driver call sites ambiguous.)
// Bilingual lowering shared registry (P2 segment 2).
// The single definitions live in src/ir/ir.cpp; the driver
// (src/aster.cpp) reads and writes them through these
// declarations, exactly as when they were file-local statics.
// NOTE: the four package/import tables were defined inside
// the D2a anonymous namespace in aster.cpp; their definitions
// were lifted to namespace aster scope in ir.cpp so these
// externs name the same entities.
extern std::map<std::string, int> g_cnClassIndex;
extern std::map<int, int> g_cnClassBase;
extern std::map<int, std::string> g_cnClassInterface;
extern std::set<std::string> g_cnInterfaceNames;
extern std::map<std::string, int> g_cnInterfaceIndex;
extern std::map<std::string, int> g_cnInterfaceVtableIndex;
extern std::map<std::pair<int, std::string>, std::string> g_cnInterfaceTableGlobals;
extern std::map<std::string, std::vector<std::string>> g_cnInterfaceMethodOrder;
extern std::map<int, std::map<std::string, CnClassMethodInfo>> g_cnClassMethods;
extern std::map<int, std::map<std::string, CnStaticClassFieldInfo>> g_cnClassStaticFields;
extern std::map<int, int> g_cnClassVtableIndex;
extern std::map<int, std::string> g_cnClassVtableGlobals;
extern std::map<std::string, std::string> g_cnInterfaceBase;
extern std::map<std::string, std::map<std::string, CnClassMethodInfo>> g_cnInterfaceMethods;
extern std::map<std::string, CnTopLevelMethodInfo> g_cnTopLevelMethods;
extern std::map<std::string, CnTopLevelGlobalInfo> g_cnTopLevelGlobals;
extern std::map<std::string, CnFunctionSignature> g_cnFunctionSignatures;
extern std::map<std::string, std::string> g_cnExternalMethodNames;
extern std::map<std::string, std::string> g_cnExternalGlobalNames;
extern std::map<int, CnClosureTypeInfo> g_cnClosureTypes;
extern std::map<std::string, int> g_cnClosureTypesBySignature;
extern std::set<std::string> g_cnReservedSourceNames;
extern uint64_t g_cnNextClosureType;
extern std::set<std::string> g_cnPackageFilesLoaded;
extern std::map<std::string, std::vector<std::string>> g_cnPackageFilesByModule;
extern std::map<std::string, std::string> g_cnPackageCanonicalByName;
extern std::map<std::string, std::string> g_cnFileImporters;
extern CnSharedRegistry g_cnSharedRegistry;
extern CnRegistryCache g_cnRegistryCache;

} // namespace aster
