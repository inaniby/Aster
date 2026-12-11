// IR / lowering module (P2).
//
// The bilingual lowering lives here (MASTER-PLAN §3 P2, DESIGN §9):
// the lowering layer that turns a parsed program (bilingual AST today,
// .t AST in P4) into the classic AST (Function/Global) the
// Sema -> Codegen -> compileProgram pipeline consumes.
// Lowering-only by design (S4-AT-3 / S4-AT-18, recommended (a)): no Typed IR.
//
// Segment 2: the shared registry globals (single definitions).
// Segment 3 adds the lowering function bodies below them.
#include "ir/ir.h"

namespace aster {

// Shared registry (P2 segment 2): moved verbatim from src/aster.cpp
// (their `static` dropped); the four package/import tables were lifted
// out of the D2a anonymous namespace into namespace aster scope.
std::map<std::string, int> g_cnClassIndex;
std::map<int, int> g_cnClassBase;
std::map<int, std::string> g_cnClassInterface;
std::set<std::string> g_cnInterfaceNames;
std::map<std::string, int> g_cnInterfaceIndex;
std::map<std::string, int> g_cnInterfaceVtableIndex;
std::map<std::pair<int, std::string>, std::string> g_cnInterfaceTableGlobals;
std::map<std::string, std::vector<std::string>> g_cnInterfaceMethodOrder;
std::map<int, std::map<std::string, CnClassMethodInfo>> g_cnClassMethods;
std::map<int, std::map<std::string, CnStaticClassFieldInfo>> g_cnClassStaticFields;
std::map<int, int> g_cnClassVtableIndex;
std::map<int, std::string> g_cnClassVtableGlobals;
std::map<std::string, std::string> g_cnInterfaceBase;
std::map<std::string, std::map<std::string, CnClassMethodInfo>> g_cnInterfaceMethods;
std::map<std::string, CnTopLevelMethodInfo> g_cnTopLevelMethods;
std::map<std::string, CnTopLevelGlobalInfo> g_cnTopLevelGlobals;
std::map<std::string, CnFunctionSignature> g_cnFunctionSignatures;
std::map<std::string, std::string> g_cnExternalMethodNames;
std::map<std::string, std::string> g_cnExternalGlobalNames;
std::map<int, CnClosureTypeInfo> g_cnClosureTypes;
std::map<std::string, int> g_cnClosureTypesBySignature;
std::set<std::string> g_cnReservedSourceNames;
uint64_t g_cnNextClosureType = 0;
std::set<std::string> g_cnPackageFilesLoaded;
std::map<std::string, std::vector<std::string>> g_cnPackageFilesByModule;
std::map<std::string, std::string> g_cnPackageCanonicalByName;
std::map<std::string, std::string> g_cnFileImporters;
CnSharedRegistry g_cnSharedRegistry;
CnRegistryCache g_cnRegistryCache;

} // namespace aster
