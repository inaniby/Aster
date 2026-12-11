// IR / lowering shared types (P2 segment 1).
//
// The bilingual lowering's shared types: moved verbatim from
// src/aster.cpp (P1: aster.cpp:19822-32861 region) into namespace
// aster. The driver (src/aster.cpp) sees them through
// `using namespace aster;` exactly as before.
//
// NOT here (deliberate): CnRegistryWriter / CnRegistryReader stay in
// src/aster.cpp until segment 3 — their inline member functions call
// the free function cnRegistryFnv1a, defined in aster.cpp just before
// them; moving the structs to this header (included at the top of
// aster.cpp) would leave that call undeclared. Segment 3 moves them
// to src/ir/ir.cpp together with cnRegistryFnv1a, order preserved.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cn_parser.hpp"
#include "common/ast.h"
#include "common/common.h"

namespace aster {

// P2: moved verbatim from src/aster.cpp:1092-1115.
struct CnClassMethodInfo {
    std::string functionName;
    int ownerClassId = -1;
    Ty returnType = Ty::I32;
    bool returnIsFunc = false;
    FuncSig returnFuncSig;
    // v0.23.82-dev [c10]: one level further — the signature of the fn value
    // the returned fn itself returns. Beside the first order, filled at the
    // same capture points and copied wherever the first order is copied.
    bool returnReturnIsFunc = false;
    FuncSig returnReturnFuncSig;
    std::vector<Ty> parameterTypes;
    std::vector<std::string> parameterNames;
    std::vector<std::vector<uint32_t>> parameterDims;
    std::vector<FuncSig> parameterFuncSigs;
    std::vector<bool> parameterIsFunc;
    std::vector<aster_cn::Expression> parentConstructorArguments;
    int visibility = 0;
    bool isStatic = false;
    bool isConstructor = false;
    bool hasExplicitParentConstructorCall = false;
    bool isOverride = false;
    std::string sourceFile;
};

// P2: moved verbatim from src/aster.cpp:1117-1134.
struct CnStaticClassFieldInfo {
    Ty type = Ty::I32;
    uint32_t arrayLength = 0;
    bool isFunc = false;
    FuncSig funcSig;
    // v0.23.82-dev [fv]: the signature this field's fn type returns, when
    // it returns one — beside funcSig, exactly as a Global carries
    // returnFuncSig beside its own. The emitted/static-stub Globals copy
    // it, so a call through the (global) static field is checked for what
    // it returns. Per-TU lowering state, not serialized.
    bool returnIsFunc = false;
    FuncSig returnFuncSig{};
    int ownerClassId = -1;
    int visibility = 0;
    bool isString = false;
    std::string globalName;
    std::string sourceFile;
};

// P2: moved verbatim from src/aster.cpp:1154-1165.
struct CnLoweringDepthGuard {
    unsigned& d;
    CnLoweringDepthGuard(unsigned& depth, const char* what, unsigned line, unsigned column)
        : d(depth) {
        if (++d > g_maxLoweringDepth) {
            --d;
            throw Error(loc(line, column, std::string("expected ") + what +
                            " nesting within " + std::to_string(g_maxLoweringDepth) + " levels"));
        }
    }
    ~CnLoweringDepthGuard() { --d; }
};

// P2: moved verbatim from src/aster.cpp:1232-1235.
struct CnTopLevelMethodInfo {
    int visibility = 0;
    std::shared_ptr<const std::string> sourceFile;
};

// P2: moved verbatim from src/aster.cpp:1237-1249.
struct CnFunctionSignature {
    Ty returnType = Ty::I32;
    bool returnIsFunc = false;
    FuncSig returnFuncSig;
    // v0.23.82-dev [c10]: one level further — the signature of the fn value
    // the returned fn itself returns (see CnClassMethodInfo).
    bool returnReturnIsFunc = false;
    FuncSig returnReturnFuncSig;
    std::vector<Ty> parameterTypes;
    std::vector<std::vector<uint32_t>> parameterDims;
    std::vector<FuncSig> parameterFuncSigs;
    std::vector<bool> parameterIsFunc;
};

// P2: moved verbatim from src/aster.cpp:1251-1254.
struct CnTopLevelGlobalInfo {
    int visibility = 0;
    std::shared_ptr<const std::string> sourceFile;
};

// P2: moved verbatim from src/aster.cpp:1931-1934.
struct CnEmbedEntry {
    std::string symbol;
    uint64_t size = 0;
};

// P2: moved verbatim from src/aster.cpp:1936-1963.
struct CnStringPool {
    std::vector<Global>* globals = nullptr;
    std::vector<Function>* functions = nullptr;
    uint64_t next = 0;
    uint64_t nextClosure = 0;
    uint64_t nextInterfaceUpcast = 0;
    // B-P2: resolved embedded path -> blob (the same file embedded twice
    // is one copy); owning source file -> symbol prefix (the mainline
    // per-unit namespace, v0.23.81-dev H-4/C-2, so two TUs embedding
    // different files never mint the same symbol). nextEmbed counts
    // blobs minted from this pool; fallbackSourceFile is the merged
    // program's own file, for lowering that carries no context.
    std::map<std::string, CnEmbedEntry> embeds;
    std::map<std::string, std::string> embedPrefixes;
    uint64_t nextEmbed = 0;
    std::string fallbackSourceFile;
    std::map<std::pair<int, int>, std::string> interfaceUpcasts;
    std::string emptyStringName;
    bool usesConcat = false;
    bool usesStringOrder = false;
    bool usesStringView = false;
    bool usesStringFromView = false;
    bool usesClosureEnv = false;
    bool usesClosureAdapter = false;
    std::set<int> classConstructors;
    uint64_t nextEnumTable = 0;
    std::map<int, std::pair<std::string, std::string>> enumTables;
};

// P2: moved verbatim from src/aster.cpp:1965-1970.
struct CnClosureTypeInfo {
    int sid = -1;
    std::vector<Ty> parameters;
    Ty returnType = Ty::Void;
    FuncSig codeSignature;
};

// P2: moved verbatim from src/aster.cpp:3114-3134.
struct CnBinding {
    Ty type = Ty::I32;
    bool isArray = false;
    uint32_t arrayLength = 0;
    bool isClosureCapture = false;
    bool isFunc = false;
    FuncSig funcSig;
    // v0.23.82-dev [c10]: the return slot beside funcSig, so a call through
    // this local/parameter/global (`g()`) is checked for what it returns —
    // the [fv] slot the classic Stmt/Function/Global records already carry,
    // which the lowering filled on the converted record but never on the
    // binding itself. Without it a call on a call's result through a
    // variable has no signature to answer in cnExpressionType.
    bool returnIsFunc = false;
    FuncSig returnFuncSig{};
    CnBinding() = default;
    CnBinding(Ty valueType, bool array, uint32_t length,
              bool closureCapture = false)
        : type(valueType), isArray(array), arrayLength(length),
          isClosureCapture(closureCapture) {}
};

// P2: moved verbatim from src/aster.cpp:3136-3192.
struct CnLoweringContext {
    std::vector<std::map<std::string, CnBinding>> scopes;
    const std::map<std::string, CnBinding>* globals = nullptr;
    const std::map<std::string, Ty>* methodReturns = nullptr;
    const std::map<std::string, CnFunctionSignature>* methodSignatures = nullptr;
    CnStringPool* strings = nullptr;
    bool countCheck = true;
    bool validatingClosureBody = false;
    Ty thisType = Ty::Void;
    Ty superType = Ty::Void;
    Ty returnType = Ty::Void;
    int currentClassId = -1;
    std::string sourceFile;
    // Language gate (§2.1 (a)): per-file resolved languages for this
    // lowering run (driver table, completed by the resolve funnel with
    // merged file-import/package files). Null = gate off (fail-open):
    // a context without a table keeps today's behaviour.
    const std::map<std::string, aster_cn::Language>* sourceLanguages = nullptr;
    std::string closureEnvName;
    Ty closureEnvType = Ty::Void;
    std::map<std::string, std::string> closureCaptureFields;

    Ty find(const std::string& name, unsigned line, unsigned column) const {
        for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
            const auto found = scope->find(name);
            if (found != scope->end()) return found->second.type;
        }
        if (globals) {
            const auto found = globals->find(name);
            if (found != globals->end()) return found->second.type;
        }
        throw Error(loc(line, column, "unknown variable: " + name));
    }

    CnBinding findBinding(const std::string& name, unsigned line, unsigned column) const {
        for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
            const auto found = scope->find(name);
            if (found != scope->end()) return found->second;
        }
        if (globals) {
            const auto found = globals->find(name);
            if (found != globals->end()) return found->second;
        }
        throw Error(loc(line, column, "unknown variable: " + name));
    }

    bool findLocalBinding(const std::string& name, CnBinding& binding) const {
        for (auto scope = scopes.rbegin(); scope != scopes.rend(); ++scope) {
            const auto found = scope->find(name);
            if (found != scope->end()) {
                binding = found->second;
                return true;
            }
        }
        return false;
    }
};

// P2: moved verbatim from src/aster.cpp:6074-6078.
struct CnObjectPathPart {
    bool index = false;
    std::string field;
    uint32_t element = 0;
};

// P2: moved verbatim from src/aster.cpp:7449-7452.
struct CnMatchConstant {
    E value;
    int64_t folded = 0;
};

// P2: moved verbatim from src/aster.cpp:8093-8096.
struct CnImportedMethod {
    std::string symbol;
    std::string visibility;
};

// P2: moved verbatim from src/aster.cpp:8098-8101.
struct CnImportedLayout {
    std::string symbol;
    std::string visibility;
};

// P2: moved verbatim from src/aster.cpp:8103-8107.
struct CnImportedGlobal {
    std::string symbol;
    std::string visibility;
    std::string sourceFile;
};

// P2: moved verbatim from src/aster.cpp:8109-8128.
struct CnImportedModule {
    std::string name;
    std::string prefix;
    std::vector<aster_cn::Program> sources;
    std::map<std::string, CnImportedMethod> methods;
    // Package layouts: original name -> {prefixed name, visibility} (methods-style).
    std::map<std::string, CnImportedLayout> layouts;
    std::map<std::string, CnImportedGlobal> globals;
    std::map<std::string, std::string> classes;
    std::map<std::string, std::string> structures;
    std::map<std::string, std::string> interfaces;
    std::map<std::string, std::string> enums;
    std::map<std::string, std::string> classBases;
    std::map<std::string, std::string> interfaceBases;
    std::map<std::string, std::set<std::string>> classStaticMembers;
    std::map<std::string, std::string> typeVisibility;
    // Type aliases declared in package files: original name -> prefixed name.
    std::map<std::string, std::string> aliases;
    std::map<std::string, std::map<std::string, std::string>> enumMembers;
};

// P2: moved verbatim from src/aster.cpp:8140-8145.
struct CnPackageIndex {
    std::map<std::string, std::string> canonicalByName;
    std::map<std::string, std::vector<std::string>> namesByCanonical;
    std::map<std::string, std::vector<std::string>> filesByCanonical;
    std::vector<std::string> conflicts;
};

// P2: moved verbatim from src/aster.cpp:9278-9283.
struct CnD2aKindInfo {
    const char* ctor;
    int positional;
    bool callback;
    bool container;
};

// P2: moved verbatim from src/aster.cpp:9340-9344.
struct CnD2aModifierInfo {
    const char* call;
    int args;
    int order;
};

// P2: moved verbatim from src/aster.cpp:9497-9505.
struct CnD2aNodeInfo {
    std::string layoutName;
    std::string nodeName;
    std::string kind;
    uint32_t key = 0;
    bool hasOverride = false;
    unsigned line = 0, column = 0;
    std::string sourceFile;
};

// P2: moved verbatim from src/aster.cpp:9507-9520.
struct CnD2aContext {
    bool isZh = true;
    std::set<std::string> methodNames;
    std::set<std::string> declaredCallables;
    std::vector<CnD2aNodeInfo> nodes;
    std::map<std::string, std::vector<size_t>> nodesByName;
    std::map<uint32_t, size_t> nodesByKey;
    std::map<std::string, size_t> nodesByLayoutAndName;
    std::map<std::string, std::set<std::string>> layoutForbidden;
    std::map<std::string, std::string> layoutUserParam;
    std::map<std::pair<uint32_t, std::string>, size_t> eventsByKeyAndKind;
    std::map<size_t, std::string> eventFunctionName;
    std::map<size_t, size_t> eventNode;
};

// P2: moved verbatim from src/aster.cpp:10514-10517.
struct CnSharedRegistry {
    bool built = false;
    std::string key;  // registryKey of the program the front was built from
};

// P2: moved verbatim from src/aster.cpp:11536-11540.
struct CnRegistryCache {
    bool present = false;
    std::string key;   // registryKey the blob was built for (sha256 hex)
    std::string blob;  // cnRegistrySerialize() output
};

// P2: moved verbatim from src/aster.cpp:8201 (was inside the D2a
// anonymous namespace; same type, now visible as aster::CnAliasModules).
using CnAliasModules = std::map<std::string, const CnImportedModule*>;

} // namespace aster
