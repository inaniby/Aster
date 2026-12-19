// Java source -> DEX compilation (P7g) — implementation.
// See java_compile.h for the conflict and accounting rules.
#include "backend-dex/java_compile.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <functional>
#include <set>
#include <thread>

#include "common/common.h"
#include "parser/java_frontend/java_frontend.h"

namespace aster::dex {
namespace {

uint32_t accessOfModifiers(const std::vector<std::string>& modifiers,
                           uint32_t defaultAccess) {
    uint32_t access = defaultAccess;
    for (const std::string& mod : modifiers) {
        if (mod == "public") access = (access & ~0x0007u) | 0x0001;
        else if (mod == "private") access = (access & ~0x0007u) | 0x0002;
        else if (mod == "protected") access = (access & ~0x0007u) | 0x0004;
        else if (mod == "static") access |= 0x0008;
        else if (mod == "final") access |= 0x0010;
        else if (mod == "synchronized") access |= 0x0020;
        else if (mod == "volatile") access |= 0x0040;
        else if (mod == "transient") access |= 0x0080;
        else if (mod == "native") access |= 0x0100;
        else if (mod == "abstract") access |= 0x0400;
        else if (mod == "strictfp") access |= 0x0800;
        else if (mod == "default") access &= ~0x0400u;
    }
    return access;
}

bool hasModifier(const TJMemberDecl& decl, const char* word) {
    for (const std::string& mod : decl.modifiers)
        if (mod == word) return true;
    return false;
}

std::string packageBinaryOf(const std::string& packageName) {
    std::string out = packageName;
    for (char& c : out)
        if (c == '.') c = '/';
    return out;
}

std::string baseNameOf(const std::string& path) {
    size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool endsWith(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(),
                        suffix) == 0;
}

// Same job-count contract as the driver's tapkJobs
// (ASTER_T_JOBS=1 is the serial control; results merge in
// program order, so output is identical for any job count).
int javaJobs() {
    static int jobs = [] {
        if (const char* e = std::getenv("ASTER_T_JOBS")) {
            int v = std::atoi(e);
            if (v >= 1) return v > 16 ? 16 : v;
        }
        unsigned hc = std::thread::hardware_concurrency();
        if (hc == 0) return 1;
        return hc > 8 ? 8 : static_cast<int>(hc);
    }();
    return jobs;
}

// Dynamic scheduling over [0,n): body sizes are skewed (one
// huge file vs stubs), so workers pull the next index.
// fn(i) must write only slot i; exceptions are captured per
// slot by the caller when order matters.
template <typename Fn>
void parallelDynamic(size_t n, Fn&& fn) {
    int jobs = javaJobs();
    if (jobs <= 1 || n < 2) {
        for (size_t i = 0; i < n; i++) fn(i);
        return;
    }
    std::atomic<size_t> next{0};
    auto worker = [&]() {
        for (;;) {
            size_t i = next.fetch_add(1);
            if (i >= n) return;
            fn(i);
        }
    };
    std::vector<std::thread> workers;
    for (int w = 1; w < jobs; w++) {
        try {
            workers.emplace_back(worker);
        } catch (...) {
            break;  // thread creation refused: fewer workers
        }
    }
    worker();
    for (auto& w : workers) w.join();
}

struct TypeInfo {
    const TJMemberDecl* decl = nullptr;
    const javafrontend::JavaUnit* unit = nullptr;
    std::string binary;
    std::string outerBinary;  // "" for top-level
    bool outerInstance = false;
    // Nested-type simple names in scope for this type's members:
    // enclosing scopes plus its own nested members and itself.
    std::map<std::string, std::string> scope;
    // Generic erasures visible here (enclosing + own).
    std::map<std::string, std::string> genericTypes;
    binding::ClassFile classFile;
    TjClassModel model;
};

// inputs: (label, source text); empty text reads the label
// as a file path (extra_java), non-empty text is an in-memory
// source (compiler-synthesised classes).
JavaCompileResult compileJavaInputs(
        const std::vector<std::pair<std::string, std::string>>&
            inputs,
        binding::BindingTable& table,
        const std::map<std::string, TjClassModel>& extraPeers) {
    std::vector<std::string> files;
    files.reserve(inputs.size());
    for (const auto& input : inputs) files.push_back(input.first);
    JavaCompileResult result;
    result.filesTotal = static_cast<int>(files.size());

    // Parse every file first; a parse failure is collected per
    // file and the remaining files still compile, so one bad
    // source does not hide the state of the rest.
    std::vector<javafrontend::JavaUnit> units;
    std::set<std::string> failedFiles;
    {
        struct ParseSlot {
            bool ok = false;
            javafrontend::JavaUnit unit;
            std::string failure;
        };
        std::vector<ParseSlot> slots(files.size());
        parallelDynamic(files.size(), [&](size_t i) {
            try {
                slots[i].unit = inputs[i].second.empty()
                    ? javafrontend::parseJavaFile(inputs[i].first)
                    : javafrontend::parseJavaSource(
                          inputs[i].second, inputs[i].first);
                slots[i].ok = true;
            } catch (const std::exception& e) {
                slots[i].failure = e.what();
            }
        });
        units.reserve(files.size());
        for (size_t i = 0; i < files.size(); i++) {
            if (slots[i].ok) {
                units.push_back(std::move(slots[i].unit));
            } else {
                result.fileFailures.push_back(
                    files[i] + ": " + slots[i].failure);
                result.fileReports.push_back(
                    files[i] + " FAIL " + slots[i].failure);
                failedFiles.insert(files[i]);
            }
        }
    }

    // Same-package visibility: Java resolves an unqualified type
    // name against the current package before wildcard imports
    // (JLS 6.5.5). The TJ resolver has no package notion, so each
    // unit's import list is augmented with a single-type import
    // for every top-level type in its package, appended after the
    // written imports (a written single-type import shadows the
    // same-package type, as in Java).
    std::map<std::string, std::vector<std::string>> packageTypes;
    for (const auto& unit : units)
        for (const TJMemberDecl& type : unit.types)
            packageTypes[unit.packageName].push_back(type.name);
    auto augmentedImports =
            [&](const javafrontend::JavaUnit& unit) {
        std::vector<std::string> imports = unit.imports;
        auto packageIt = packageTypes.find(unit.packageName);
        if (packageIt != packageTypes.end())
            for (const std::string& name : packageIt->second)
                imports.push_back(unit.packageName.empty()
                                      ? name
                                      : unit.packageName + "." +
                                            name);
        return imports;
    };

    // Collect every type (top-level + nested, recursively).
    std::vector<TypeInfo> types;
    std::map<std::string, size_t> typeIndex;
    std::function<void(const TJMemberDecl&,
                       const javafrontend::JavaUnit&,
                       const std::string&, const std::string&, bool,
                       std::map<std::string, std::string>,
                       std::map<std::string, std::string>)>
        collect = [&](const TJMemberDecl& decl,
                      const javafrontend::JavaUnit& unit,
                      const std::string& binary,
                      const std::string& outerBinary,
                      bool outerInstance,
                      std::map<std::string, std::string> scope,
                      std::map<std::string, std::string> generics) {
            auto existing = typeIndex.find(binary);
            if (existing != typeIndex.end())
                throw Error("java: duplicate class " + binary +
                            " defined by " +
                            types[existing->second].unit->sourceFile +
                            " and " + unit.sourceFile);
            for (const TJMemberDecl& member : decl.nestedMembers)
                if (member.kind == TJMemberKind::NestedClass)
                    scope[member.name] = binary + "$" + member.name;
            scope[decl.name] = binary;
            TypeInfo info;
            info.decl = &decl;
            info.unit = &unit;
            info.binary = binary;
            info.outerBinary = outerBinary;
            info.outerInstance = outerInstance;
            info.scope = scope;
            info.genericTypes = generics;
            typeIndex[binary] = types.size();
            types.push_back(std::move(info));
            bool isInterface = decl.nestedKind == "interface" ||
                               decl.nestedKind == "@interface";
            bool isEnum = decl.nestedKind == "enum";
            for (const TJMemberDecl& member : decl.nestedMembers) {
                if (member.kind != TJMemberKind::NestedClass)
                    continue;
                bool innerOuter = !hasModifier(member, "static") &&
                                  !isInterface && !isEnum &&
                                  member.nestedKind != "interface" &&
                                  member.nestedKind != "enum" &&
                                  member.nestedKind != "@interface";
                collect(member, unit, binary + "$" + member.name,
                        binary, innerOuter, scope, generics);
            }
        };
    for (const auto& unit : units) {
        std::string pkg = packageBinaryOf(unit.packageName);
        for (const TJMemberDecl& type : unit.types)
            collect(type, unit,
                    pkg.empty() ? type.name : pkg + "/" + type.name,
                    "", false, {}, {});
    }

    // Generic erasures per type (own parameters over enclosing).
    // Bounds resolve against the unit's imports and scope; an
    // unresolvable bound is recorded as a member failure on the
    // type and erases to Object only for signature purposes —
    // body lowering re-derives it and fails by name there.
    for (TypeInfo& info : types) {
        std::vector<std::string> imports =
            augmentedImports(*info.unit);
        for (size_t i = 0; i < info.decl->genericParams.size(); i++) {
            std::string bound =
                i < info.decl->genericBounds.size()
                    ? info.decl->genericBounds[i]
                    : "";
            std::string binary = "java/lang/Object";
            if (!bound.empty() &&
                !info.genericTypes.count(bound)) {
                TJTypeRef type;
                type.name = bound;
                std::string err;
                std::string desc = javaTypeDescriptor(
                    type, imports, table, info.genericTypes, err,
                    info.scope);
                if (desc.size() >= 3 && desc[0] == 'L')
                    binary = desc.substr(1, desc.size() - 2);
                else if (!desc.empty())
                    binary = "java/lang/Object";
            } else if (!bound.empty()) {
                binary = info.genericTypes[bound];
            }
            info.genericTypes[info.decl->genericParams[i]] = binary;
        }
        // Nested types collected before this type's own parameters
        // were known inherit them through the scope walk below.
    }
    // Propagate enclosing generic erasures to nested types (the
    // collect pass ran before erasures were computed).
    for (TypeInfo& info : types) {
        if (info.outerBinary.empty()) continue;
        const TypeInfo& outer = types[typeIndex[info.outerBinary]];
        for (const auto& kv : outer.genericTypes)
            info.genericTypes.emplace(kv.first, kv.second);
    }

    // Register shells first so same-package/sibling references
    // resolve while signatures are computed. App-priority: a
    // dependency class with the same binary name is replaced and
    // the conflict recorded; a platform class is an error.
    for (TypeInfo& info : types) {
        const binding::ClassFile* existing =
            table.findClass(info.binary);
        if (existing &&
            endsWith(existing->archivePathView(),
                     "/android.jar"))
            throw Error("java: class " + info.binary + " from " +
                        info.unit->sourceFile +
                        " collides with the platform class in " +
                        std::string(
                            existing->archivePathView()) +
                        " (boot-classpath classes cannot be "
                        "shadowed from an app dex)");
        binding::ClassFile shell;
        shell.binaryName = info.binary;
        shell.superName = "java/lang/Object";
        shell.sourceFile = baseNameOf(info.unit->sourceFile);
        shell.origin =
            binding::shareString(info.unit->sourceFile);
        shell.packaged = true;
        shell.accessFlags = static_cast<uint16_t>(
            accessOfModifiers(info.decl->modifiers, 0) & ~0x0008u);
        if (info.decl->nestedKind == "interface" ||
            info.decl->nestedKind == "@interface")
            shell.accessFlags |= 0x0200 | 0x0400;
        if (info.decl->nestedKind == "@interface")
            shell.accessFlags |= 0x2000;
        if (info.decl->nestedKind == "enum")
            shell.accessFlags |= 0x4000 | 0x0010;
        info.classFile = shell;
        std::string replaced = table.replaceClass(shell);
        if (!replaced.empty())
            result.conflicts.push_back(info.binary + " (replaced " +
                                       replaced + ")");
        result.definedBinaries.push_back(info.binary);
    }

    // Signatures: supertypes, fields, methods, constructors.
    for (TypeInfo& info : types) {
        const TJMemberDecl& decl = *info.decl;
        std::vector<std::string> imports =
            augmentedImports(*info.unit);
        bool isInterface = decl.nestedKind == "interface" ||
                           decl.nestedKind == "@interface";
        bool isEnum = decl.nestedKind == "enum";
        // Inherited member type (JLS 8.5): MeasureSpec in a View
        // subclass, ScaleType in an ImageView subclass, etc.
        auto inheritedNested = [&](const std::string& name) {
            if (name.find('.') != std::string::npos)
                return std::string();
            // Roots: own supertypes plus the enclosing type's
            // hierarchy (a nested SavedState inherits
            // BaseSavedState through the outer View subclass,
            // not through its own superclass).
            std::vector<std::string> work;
            if (!info.outerBinary.empty())
                work.push_back(info.outerBinary);
            work.push_back(info.classFile.superName);
            for (const std::string& iface : info.classFile.interfaces)
                work.push_back(iface);
            std::set<std::string> seen;
            size_t head = 0;
            while (head < work.size()) {
                std::string cur = work[head++];
                if (cur.empty() || !seen.insert(cur).second)
                    continue;
                std::string cand = cur + "$" + name;
                if (table.findClass(cand)) return cand;
                const binding::ClassFile* cls = table.findClass(cur);
                if (!cls) continue;
                if (!cls->superName.empty())
                    work.push_back(cls->superName);
                for (const std::string& iface : cls->interfaces)
                    work.push_back(iface);
            }
            return std::string();
        };
        auto resolveType = [&](const std::string& name) {
            TJTypeRef type;
            type.name = name;
            std::string err;
            std::string desc = javaTypeDescriptor(
                type, imports, table, info.genericTypes, err,
                info.scope);
            if (desc.size() >= 3 && desc[0] == 'L')
                return desc.substr(1, desc.size() - 2);
            return inheritedNested(name);
        };
        auto descOf = [&](const TJTypeRef& type, std::string& err) {
            std::string desc = javaTypeDescriptor(
                type, imports, table, info.genericTypes, err,
                info.scope);
            if (!desc.empty()) return desc;
            std::string inherited = inheritedNested(type.name);
            if (!inherited.empty())
                return std::string(
                           static_cast<size_t>(type.arrayDims),
                           '[') +
                       "L" + inherited + ";";
            return desc;
        };
        if (isEnum) {
            info.classFile.superName = "java/lang/Enum";
        } else if (!decl.extendsType.empty()) {
            std::string super = resolveType(decl.extendsType);
            if (isInterface) {
                if (!super.empty())
                    info.classFile.interfaces.push_back(super);
                info.classFile.superName = "java/lang/Object";
            } else {
                info.classFile.superName =
                    super.empty() ? "java/lang/Object" : super;
            }
        }
        for (const std::string& iface : decl.implementsTypes) {
            std::string resolved = resolveType(iface);
            if (!resolved.empty() &&
                std::find(info.classFile.interfaces.begin(),
                          info.classFile.interfaces.end(),
                          resolved) ==
                    info.classFile.interfaces.end())
                info.classFile.interfaces.push_back(resolved);
        }
        if (decl.nestedKind == "@interface")
            info.classFile.interfaces.push_back(
                "java/lang/annotation/Annotation");

        std::string prefix;
        if (info.outerInstance)
            prefix += "L" + info.outerBinary + ";";
        if (isEnum) prefix += "Ljava/lang/String;I";
        bool hasCtor = false;
        for (const TJMemberDecl& member : decl.nestedMembers) {
            uint32_t access = accessOfModifiers(
                member.modifiers, isInterface ? 0x0001 : 0);
            bool isStatic = (access & 0x0008) != 0;
            std::string err;
            if (member.kind == TJMemberKind::Field) {
                std::string desc = descOf(member.type, err);
                if (desc.empty()) continue;
                if (isInterface) access |= 0x0001 | 0x0008 | 0x0010;
                for (const TJVarDeclarator& d : member.declarators) {
                    std::string fd = desc;
                    for (int k = 0; k < d.arrayDims; k++)
                        fd = "[" + fd;
                    binding::ClassField field;
                    field.name = d.name;
                    field.descriptor = fd;
                    field.accessFlags =
                        static_cast<uint16_t>(access);
                    info.classFile.fields.push_back(field);
                }
            } else if (member.kind == TJMemberKind::Method ||
                       member.kind == TJMemberKind::Constructor) {
                // Method-level generic erasures overlay the class
                // ones for this signature.
                std::map<std::string, std::string> generics =
                    info.genericTypes;
                for (size_t i = 0;
                     i < member.genericParams.size(); i++) {
                    std::string bound =
                        i < member.genericBounds.size()
                            ? member.genericBounds[i]
                            : "";
                    std::string binary = "java/lang/Object";
                    if (!bound.empty() && !generics.count(bound)) {
                        TJTypeRef type;
                        type.name = bound;
                        std::string berr;
                        std::string bdesc = javaTypeDescriptor(
                            type, imports, table, generics, berr,
                            info.scope);
                        if (bdesc.size() >= 3 && bdesc[0] == 'L')
                            binary =
                                bdesc.substr(1, bdesc.size() - 2);
                    } else if (!bound.empty()) {
                        binary = generics[bound];
                    }
                    generics[member.genericParams[i]] = binary;
                }
                auto descOfG = [&](const TJTypeRef& type,
                                   std::string& e) {
                    std::string desc = javaTypeDescriptor(
                        type, imports, table, generics, e,
                        info.scope);
                    if (!desc.empty()) return desc;
                    std::string inherited =
                        inheritedNested(type.name);
                    if (!inherited.empty())
                        return std::string(
                                   static_cast<size_t>(
                                       type.arrayDims),
                                   '[') +
                               "L" + inherited + ";";
                    return desc;
                };
                std::string rd =
                    member.kind == TJMemberKind::Constructor
                        ? "V"
                        : member.hasType ? descOfG(member.type, err)
                                         : "V";
                if (rd.empty()) continue;
                std::string desc = "(";
                if (member.kind == TJMemberKind::Constructor)
                    desc += prefix;
                bool ok = true;
                for (const TJParam& param : member.params) {
                    std::string pd = descOfG(param.type, err);
                    if (pd.empty() || pd == "V") {
                        ok = false;
                        break;
                    }
                    if (param.isVarArgs) {
                        pd = "[" + pd;
                        access |= 0x0080;
                    }
                    desc += pd;
                }
                if (!ok) continue;
                desc += ")" + rd;
                if (isInterface &&
                    member.kind == TJMemberKind::Method && !isStatic &&
                    !(access & 0x0002) &&
                    !hasModifier(member, "default"))
                    access |= 0x0400;
                if (member.kind == TJMemberKind::Constructor)
                    hasCtor = true;
                binding::ClassMethod method;
                method.name =
                    member.kind == TJMemberKind::Constructor
                        ? "<init>"
                        : member.name;
                method.descriptor = desc;
                method.accessFlags = static_cast<uint16_t>(access);
                info.classFile.methods.push_back(method);
            }
        }
        if (!hasCtor && !isInterface) {
            binding::ClassMethod ctor;
            ctor.name = "<init>";
            ctor.descriptor = "(" + prefix + ")V";
            ctor.accessFlags = isEnum ? 0x0002
                               : (info.classFile.accessFlags & 0x0001)
                                   ? 0x0001
                                   : 0;
            info.classFile.methods.push_back(ctor);
        }
        if (isEnum) {
            for (const std::string& name : decl.enumConstants) {
                binding::ClassField field;
                field.name = name;
                field.descriptor = "L" + info.binary + ";";
                field.accessFlags = 0x0001 | 0x0008 | 0x0010 | 0x4000;
                info.classFile.fields.push_back(field);
            }
            binding::ClassMethod values;
            values.name = "values";
            values.descriptor = "()[L" + info.binary + ";";
            values.accessFlags = 0x0001 | 0x0008;
            info.classFile.methods.push_back(values);
            binding::ClassMethod valueOf;
            valueOf.name = "valueOf";
            valueOf.descriptor =
                "(Ljava/lang/String;)L" + info.binary + ";";
            valueOf.accessFlags = 0x0001 | 0x0008;
            info.classFile.methods.push_back(valueOf);
        }
        // InnerClasses entries for nested types (binary names).
        for (const TJMemberDecl& member : decl.nestedMembers) {
            if (member.kind != TJMemberKind::NestedClass) continue;
            binding::InnerClass inner;
            inner.innerName = info.binary + "$" + member.name;
            inner.outerName = info.binary;
            inner.simpleName = member.name;
            inner.accessFlags = static_cast<uint16_t>(
                accessOfModifiers(member.modifiers, 0));
            info.classFile.innerClasses.push_back(inner);
        }
        table.replaceClass(info.classFile);
        result.tableShells.push_back(info.classFile);

        // Peer model mirror for tj_lower resolution.
        info.model.binaryName = info.binary;
        info.model.superBinary = info.classFile.superName;
        info.model.interfaces = info.classFile.interfaces;
        info.model.isInterface = isInterface;
        info.model.isEnum = isEnum;
        for (const binding::ClassField& f : info.classFile.fields) {
            TjPeerMember member;
            member.name = f.name;
            member.descriptor = f.descriptor;
            member.accessFlags = f.accessFlags;
            member.isStatic = (f.accessFlags & 0x0008) != 0;
            member.isField = true;
            for (const TJMemberDecl& decl : info.decl->nestedMembers) {
                if (decl.kind != TJMemberKind::Field ||
                    decl.type.genericArgs.empty())
                    continue;
                bool nameMatch = decl.name == f.name;
                for (const TJVarDeclarator& d : decl.declarators)
                    if (d.name == f.name) nameMatch = true;
                if (!nameMatch) continue;
                size_t pick = 0;
                if (decl.type.genericArgs.size() >= 2 &&
                    decl.type.name.find("Map") != std::string::npos)
                    pick = 1;
                std::string err;
                member.genericElem = javaTypeDescriptor(
                    decl.type.genericArgs[pick],
                    augmentedImports(*info.unit), table,
                    info.genericTypes,
                    err, info.scope);
                break;
            }
            info.model.members.push_back(member);
        }
        for (const binding::ClassMethod& m : info.classFile.methods) {
            TjPeerMember member;
            member.name = m.name;
            member.descriptor = m.descriptor;
            member.accessFlags = m.accessFlags;
            member.isStatic = (m.accessFlags & 0x0008) != 0;
            info.model.members.push_back(member);
        }
    }

    std::map<std::string, TjClassModel> peers = extraPeers;
    for (const TypeInfo& info : types)
        peers[info.binary] = info.model;
    auto sharedPeers = std::make_shared<
        const std::map<std::string, TjClassModel>>(peers);
    auto sharedViewCache =
        std::make_shared<TjSharedViewCache>();

    // Lower bodies, one top-level type at a time (nested types
    // generate recursively inside lowerNestedClass). Bodies
    // lower in parallel into per-type slots -- the table and
    // peer models are read-only here and the view cache is
    // thread-safe -- then merge in type order, so classes,
    // failures, accessors and accounting are exactly the
    // serial result for any job count.
    std::map<std::string, int> fileClasses;
    std::map<std::string, std::pair<int, int>> fileMembers;
    struct BodySlot {
        bool attempted = false;
        bool staticOk = true;
        std::string staticFailure;
        TjClassResult lowered;
        std::exception_ptr error;
    };
    std::vector<BodySlot> bodySlots(types.size());
    parallelDynamic(types.size(), [&](size_t ti) {
        const TypeInfo& info = types[ti];
        if (!info.outerBinary.empty()) return;
        BodySlot& slot = bodySlots[ti];
        slot.attempted = true;
        try {
            const javafrontend::JavaUnit& unit = *info.unit;
            TjLeafContext ctx;
            ctx.table = &table;
            ctx.peers = sharedPeers;
            ctx.sharedViewCache = sharedViewCache;
            ctx.ownerBinary = info.binary;
            ctx.imports = augmentedImports(unit);
            ctx.nestedTypes = std::make_shared<
                const std::map<std::string, std::string>>(info.scope);
            ctx.tClassBinary = std::make_shared<
                const std::map<std::string, std::string>>(
                info.genericTypes);
            ctx.nestRoot = info.binary;
            ctx.sysSourceFile = unit.sourceFile;
            // Resolve static imports to (binary, member)
            // pairs. An unresolvable static import is a
            // compile error in Java; register it as a file
            // failure and do not lower the file's types
            // (fail-closed, never a silent drop).
            for (const std::string& imp : unit.staticImports) {
                size_t dot = imp.rfind('.');
                std::string classPart =
                    dot == std::string::npos
                        ? imp
                        : imp.substr(0, dot);
                std::string member =
                    dot == std::string::npos
                        ? "*"
                        : imp.substr(dot + 1);
                std::string err;
                std::string binary = resolveJavaBinary(
                    classPart, ctx.imports, table, err);
                if (binary.empty()) {
                    slot.staticFailure =
                        unit.sourceFile + ": static import " +
                        imp + " unresolved (" + err + ")";
                    slot.staticOk = false;
                    break;
                }
                ctx.staticImports.push_back({binary, member});
            }
            if (slot.staticOk)
                slot.lowered = lowerNestedClass(
                    *info.decl, ctx, info.binary, false);
        } catch (...) {
            slot.error = std::current_exception();
        }
    });
    for (size_t ti = 0; ti < types.size(); ti++) {
        BodySlot& slot = bodySlots[ti];
        if (!slot.attempted) continue;
        if (slot.error) std::rethrow_exception(slot.error);
        const TypeInfo& info = types[ti];
        const javafrontend::JavaUnit& unit = *info.unit;
        if (!slot.staticOk) {
            result.fileFailures.push_back(slot.staticFailure);
            failedFiles.insert(unit.sourceFile);
            continue;
        }
        TjClassResult& lowered = slot.lowered;
        result.membersTotal += lowered.membersTotal;
        result.membersInjected += lowered.membersInjected;
        fileMembers[unit.sourceFile].first +=
            lowered.membersInjected;
        fileMembers[unit.sourceFile].second +=
            lowered.membersTotal;
        for (const std::string& failure :
             lowered.memberFailures)
            result.memberFailures.push_back(failure);
        result.anonClasses += lowered.anonClasses;
        result.lambdaClasses += lowered.lambdaClasses;
        for (const TjAccessor& accessor : lowered.accessors)
            result.accessors.push_back(accessor);
        for (const auto& kv : lowered.nestAccess)
            result.nestAccess[kv.first] += kv.second;
        if (!lowered.ok) {
            result.fileFailures.push_back(
                unit.sourceFile + ": " + info.binary + " [" +
                lowered.category + "] " + lowered.detail);
            failedFiles.insert(unit.sourceFile);
            continue;
        }
        lowered.cls.sourceFile = baseNameOf(unit.sourceFile);
        result.classes.push_back(lowered.cls);
        fileClasses[unit.sourceFile]++;
        for (DexClass& generated : lowered.generatedClasses) {
            if (generated.sourceFile.empty())
                generated.sourceFile =
                    baseNameOf(unit.sourceFile);
            result.classes.push_back(generated);
            fileClasses[unit.sourceFile]++;
        }
    }

    for (const std::string& file : files) {
        if (failedFiles.count(file)) continue;
        result.filesOk++;
        auto members = fileMembers[file];
        result.fileReports.push_back(
            file + " classes=" +
            std::to_string(fileClasses[file]) + " members=" +
            std::to_string(members.first) + "/" +
            std::to_string(members.second));
    }
    return result;
}

}  // namespace

JavaCompileResult compileJavaSources(
        const std::vector<std::string>& files,
        binding::BindingTable& table,
        const std::map<std::string, TjClassModel>& extraPeers) {
    std::vector<std::pair<std::string, std::string>> inputs;
    inputs.reserve(files.size());
    for (const std::string& file : files)
        inputs.emplace_back(file, std::string());
    return compileJavaInputs(inputs, table, extraPeers);
}

JavaCompileResult compileJavaSourceTexts(
        const std::vector<std::pair<std::string, std::string>>&
            sources,
        binding::BindingTable& table,
        const std::map<std::string, TjClassModel>& extraPeers) {
    return compileJavaInputs(sources, table, extraPeers);
}

}  // namespace aster::dex
