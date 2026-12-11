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
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "cn_parser.hpp"
#include "common/ast.h"
#include "ir/ir_types.h"  // P2: Cn* lowering types (namespace aster)

// P2: `fs` alias, moved here from src/aster.cpp:8092 (it lived inside
// the D2a anonymous namespace; the driver and the lowering both use
// fs::path, so it belongs at global scope in this header).
namespace fs = std::filesystem;

namespace aster {

// Bilingual lowering entry points (P2 segment 3). Definitions in
// src/ir/ir.cpp (namespace aster). Default arguments live here,
// where the driver sees them; the definitions do not repeat them.
std::string cnMangleAbiSymbol(const std::string& name);
std::string cnFunctionSymbolName(const std::string& sourceName);
std::string cnGlobalSymbolName(const std::string& sourceName);
bool cnIsInterfaceType(Ty type);
const CnClassMethodInfo* cnFindClassConstructor(int sid);
bool cnPointerElementFunctionSignature(const std::string& name, const Ty& resolved,
                                              unsigned line, unsigned column, FuncSig& signature);
bool cnVariableReturnFunctionSignature(const std::string& name, const Ty& resolved,
                                              unsigned line, unsigned column, FuncSig& signature);
Ty cnBackendType(const std::string& name, unsigned line, unsigned column);
std::string cnMangleSymbolPart(const std::string& value);
std::string cnClassConstructorName(int sid);
std::string cnClassInitializerName(int sid);
std::string cnClassVtableThunkName(int classSid, const std::string& method);
std::string cnInterfaceTableTypeName(int classSid, const std::string& interfaceName);
std::string cnInterfaceThunkName(int classSid, const std::string& interfaceName,
                                        const std::string& method);
uint64_t cnIntegerValue(const std::string& spelling, Expr::LitSuffix& suffix,
                               unsigned line, unsigned column);
CnPackageIndex cnIndexPackages(const fs::path& directory, const fs::path& entry,
                                      aster_cn::ProjectLanguageConfig projectLanguage);
std::string cnCanonicalPath(const std::string& path);
aster_cn::Program cnResolvePackageImports(
    aster_cn::Program root,
    const aster_cn::ProjectLanguageConfig& projectLanguage,
    const std::vector<std::string>& searchRoots,
    const std::set<std::string>& knownSources = {},
    const std::map<std::string, aster_cn::Language>& sourceLanguages = {},
    // Language gate (§2.1 (a)): when non-null, this map is completed with
    // the language of every file the resolve merges (the root, each file
    // import via cnResolveFileImports, each package file below) — it is
    // the table the driver hands to lowering. Passing the driver's own
    // table here both reads it (importer inheritance) and fills it.
    std::map<std::string, aster_cn::Language>* mergedSourceLanguages = nullptr);
void cnPreprocessMergedProgram(aster_cn::Program& program);
void cnClearRegistryEntryTables();
std::string cnRegistryBase64Encode(const std::string& in);
bool cnRegistryBase64Decode(const std::string& in, std::string& out);
bool cnRegistryBlobHeaderOk(const std::string& blob);
bool cnRegistryDeserialize(const std::string& blob, const std::string& key);
void cnRegistryClearAllTables();
void cnRegistryCapture();
void cnRegistryRederiveParentCtorArgs(const aster_cn::Program& program);
void cnBuildRegistryFront(const aster_cn::Program& program,
                                 std::map<std::string, Ty>& methodReturns);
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
                                              // Registry-sharing step 2: the driver-computed
                                              // key for this build's merged + preprocessed
                                              // program (null = sharing off; the default keeps
                                              // every existing caller on the full per-TU path).
                                              const std::string* registryKey = nullptr,
                                              // Language gate (§2.1 (a)): per-file resolved
                                              // languages for this lowering run (null = gate
                                              // off, fail-open).
                                              const std::map<std::string, aster_cn::Language>* sourceLanguages = nullptr);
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
