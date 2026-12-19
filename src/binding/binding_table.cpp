// Dependency expansion, P3 record consumption, the binding table,
// and android.jar discovery.
#include "binding/binding_internal.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>

namespace aster::binding {
namespace fs = std::filesystem;
namespace {

std::string canonicalKey(const std::string& path) {
    std::error_code ec;
    fs::path abs = fs::absolute(fs::path(path), ec);
    if (ec) return path;
    return abs.lexically_normal().string();
}

bool isArchiveName(const std::string& name) {
    return detail::endsWithNoCase(name, ".jar") ||
           detail::endsWithNoCase(name, ".aar");
}

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// "android.app.Activity" -> "android/app/Activity"; already-slash
// names pass through.
std::string binaryNameOf(const std::string& name) {
    if (name.find('/') != std::string::npos) return name;
    std::string out = name;
    std::replace(out.begin(), out.end(), '.', '/');
    return out;
}

}  // namespace

std::vector<Dependency> expandDependencies(
    const std::vector<Dependency>& dependencies) {
    std::vector<Dependency> expanded;
    for (const Dependency& dep : dependencies) {
        std::string path = dep.resolvedPath.empty() ? dep.rawPath
                                                    : dep.resolvedPath;
        if (path.empty())
            throw Error("binding: dependency with empty path");
        std::error_code ec;
        if (fs::is_directory(fs::path(path), ec)) {
            std::vector<std::string> children;
            for (const auto& child : fs::directory_iterator(fs::path(path), ec)) {
                if (child.is_regular_file(ec) &&
                    isArchiveName(child.path().filename().string()))
                    children.push_back(child.path().string());
            }
            if (ec)
                throw Error("binding: cannot list dependency directory: " +
                            path);
            std::sort(children.begin(), children.end());
            if (children.empty())
                throw Error("binding: dependency directory has no "
                            ".jar/.aar children: " +
                            path);
            for (const std::string& child : children) {
                Dependency d = dep;
                d.rawPath = child;
                d.resolvedPath = child;
                expanded.push_back(std::move(d));
            }
        } else if (fs::is_regular_file(fs::path(path), ec)) {
            Dependency d = dep;
            d.resolvedPath = path;
            expanded.push_back(std::move(d));
        } else {
            throw Error("binding: dependency not found: " + path +
                        (dep.rawPath != path ? " (from " + dep.rawPath + ")"
                                             : ""));
        }
    }
    // Dedupe by canonical path; packaged-flag conflicts are errors,
    // exclusions union.
    std::vector<Dependency> out;
    std::map<std::string, size_t> seen;
    for (Dependency& dep : expanded) {
        std::string key = canonicalKey(dep.resolvedPath);
        auto it = seen.find(key);
        if (it == seen.end()) {
            seen[key] = out.size();
            out.push_back(std::move(dep));
            continue;
        }
        Dependency& existing = out[it->second];
        if (existing.packaged != dep.packaged)
            throw Error("binding: dependency " + dep.resolvedPath +
                        " is declared both packaged and compile-only "
                        "(仅编译/不打包)");
        for (const std::string& ex : dep.exclusions)
            if (std::find(existing.exclusions.begin(),
                          existing.exclusions.end(),
                          ex) == existing.exclusions.end())
                existing.exclusions.push_back(ex);
    }
    return out;
}

namespace {

// Parse one @外部依赖库 value: a path plus optional suffixes —
// ".仅编译" / ".排除(<class>)" chains and bracketed named forms
// "[不打包=真]" / "[排除=<class>,<class>]" appended by lowering.
Dependency parseDependencyValue(const Record& record,
                                const std::string& baseDir) {
    std::string value = trim(record.value);
    Dependency dep;
    auto applyNamed = [&](const std::string& name, const std::string& arg) {
        if (name == "不打包" || name == "仅编译") {
            if (arg == "真" || arg == "true" || arg == "1" || arg.empty())
                dep.packaged = false;
            else if (arg == "假" || arg == "false" || arg == "0")
                dep.packaged = true;
            else
                throw Error("binding: @外部依赖库 " + name + "=" + arg +
                            " is not a boolean (line " +
                            std::to_string(record.line) + ")");
        } else if (name == "排除" || name == "排除类") {
            size_t start = 0;
            while (start <= arg.size()) {
                size_t comma = arg.find(',', start);
                std::string item = trim(arg.substr(
                    start, comma == std::string::npos ? std::string::npos
                                                      : comma - start));
                if (!item.empty())
                    dep.exclusions.push_back(binaryNameOf(item));
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        } else {
            throw Error("binding: @外部依赖库 unknown option [" + name +
                        "=...] (line " + std::to_string(record.line) + ")");
        }
    };
    // Bracketed named forms at the end: "path [不打包=真] [排除=a,b]".
    for (;;) {
        std::string v = trim(value);
        if (v.empty() || v.back() != ']') { value = v; break; }
        size_t open = v.rfind('[');
        if (open == std::string::npos) { value = v; break; }
        std::string inside = v.substr(open + 1, v.size() - open - 2);
        size_t eq = inside.find('=');
        if (eq == std::string::npos) { value = v; break; }
        applyNamed(trim(inside.substr(0, eq)), trim(inside.substr(eq + 1)));
        value = v.substr(0, open);
    }
    // Chain suffixes: ".仅编译", ".排除(<class>)" (repeatable).
    for (;;) {
        std::string v = trim(value);
        if (detail::endsWith(v, ".仅编译")) {
            dep.packaged = false;
            value = v.substr(0, v.size() - std::string(".仅编译").size());
            continue;
        }
        size_t marker = v.rfind(".排除(");
        if (marker != std::string::npos && !v.empty() && v.back() == ')') {
            applyNamed("排除", v.substr(marker + std::string(".排除(").size(),
                                        v.size() - marker -
                                            std::string(".排除(").size() - 1));
            value = v.substr(0, marker);
            continue;
        }
        value = v;
        break;
    }
    if (value.empty())
        throw Error("binding: @外部依赖库 with empty path (line " +
                    std::to_string(record.line) + ")");
    dep.rawPath = value;
    fs::path p(value);
    dep.resolvedPath =
        p.is_absolute() || baseDir.empty()
            ? value
            : (fs::path(baseDir) / p).lexically_normal().string();
    return dep;
}

}  // namespace

Consumption consumeRecords(const std::vector<Record>& records,
                           const std::string& baseDir) {
    Consumption out;
    for (const Record& record : records) {
        std::string kind = record.kind;
        if (kind == "binding:code" || kind == "code") {
            out.codeBlocks.push_back(record);
            continue;
        }
        if (kind == "interface-relation") {
            out.interfaceRelations.push_back(record.value);
            continue;
        }
        // Strip the lowering category prefix ("binding:指代类").
        std::string name = kind;
        size_t colon = kind.find(':');
        if (colon != std::string::npos) {
            std::string category = kind.substr(0, colon);
            if (category != "binding") {
                out.other.push_back(record);  // manifest/resource/...
                continue;
            }
            name = kind.substr(colon + 1);
        }
        if (name == "外部依赖库") {
            out.dependencies.push_back(parseDependencyValue(record, baseDir));
        } else if (name == "指代类") {
            out.proxyTargets[record.owner] = binaryNameOf(trim(record.value));
        } else if (name == "导入Java") {
            out.javaImports.push_back(trim(record.value));
        } else if (name == "值输出规则") {
            out.valueRules[record.owner] = trim(record.value);
        } else {
            out.other.push_back(record);  // recorded, never dropped
        }
    }
    return out;
}

// --- BindingTable -----------------------------------------------------------

namespace {
// Word-at-a-time hash (2026-12-20 perf-energy5-archive):
// the old per-byte FNV chain ran twice per inserted
// class (find + insert) over long binary names with
// shared package prefixes, serially in archive-read.
// flatStrHash is the same hash the driver's flat tables
// use; the table is rebuilt per build and never
// iterated, so slot order is unobservable.
size_t nameHash(std::string_view name) {
    return static_cast<size_t>(flatStrHash(name));
}
}  // namespace

size_t BindingTable::probeNameSlot(
    std::string_view name) const {
    size_t mask = byName_.size() - 1;
    size_t at = nameHash(name) & mask;
    while (true) {
        const NameSlot& slot = byName_[at];
        if (slot.index == ~size_t(0) || slot.name == name)
            return at;
        at = (at + 1) & mask;
    }
}

const size_t* BindingTable::findNameSlot(
    std::string_view name) const {
    if (byName_.empty()) return nullptr;
    const NameSlot& slot = byName_[probeNameSlot(name)];
    return slot.index == ~size_t(0) ? nullptr : &slot.index;
}

void BindingTable::growNameTable(size_t wantCount) {
    size_t cap = byName_.size();
    if (cap && wantCount * 10 <= cap * 7) return;
    size_t next = cap ? cap : 1024;
    while (wantCount * 10 > next * 7) next *= 2;
    std::vector<NameSlot> fresh(next);
    size_t mask = next - 1;
    for (const NameSlot& slot : byName_) {
        if (slot.index == ~size_t(0)) continue;
        size_t at = nameHash(slot.name) & mask;
        while (fresh[at].index != ~size_t(0))
            at = (at + 1) & mask;
        fresh[at] = slot;
    }
    byName_ = std::move(fresh);
}

void BindingTable::refreshNameViews() {
    for (NameSlot& slot : byName_)
        if (slot.index != ~size_t(0))
            slot.name = classes_[slot.index].binaryName;
}

void BindingTable::ensureClassCapacity() {
    if (classes_.size() < classes_.capacity()) return;
    size_t want = classes_.capacity() ? classes_.capacity() * 2
                                      : 1024;
    const ClassFile* before = classes_.data();
    classes_.reserve(want);
    if (classes_.data() != before) refreshNameViews();
}

void BindingTable::addClass(ClassFile cls) {
    // One probe serves the duplicate check and the
    // insertion (grow first so the probe position stays
    // valid; ensureClassCapacity only refreshes views).
    ensureClassCapacity();
    growNameTable(byNameCount_ + 1);
    size_t at = probeNameSlot(cls.binaryName);
    if (byName_[at].index != ~size_t(0)) {
        size_t existingIndex = byName_[at].index;
        ClassFile& existing = classes_[existingIndex];
        if (existing.hasSha256 && cls.hasSha256 &&
            existing.sha256 != cls.sha256)
            throw Error("binding: duplicate class " + cls.binaryName +
                        " with different bytes: " +
                        existing.originText() +
                        " vs " + cls.originText());
        // Identical bytes merge; a packaged copy wins over compile-only.
        // A shell copy (constant pool / code not materialised,
        // build-t-apk archive cache) yields to a full copy, so a
        // compile-only shell upgraded by a packaged duplicate
        // still converts with its real body.
        if (existing.constants.empty() && !cls.constants.empty()) {
            bool packaged = existing.packaged || cls.packaged;
            existing = std::move(cls);
            existing.packaged = packaged;
            // The name view pointed into the replaced
            // class's string buffer; re-point it.
            byName_[at].name = existing.binaryName;
            return;
        }
        if (cls.packaged) existing.packaged = true;
        return;
    }
    classes_.push_back(std::move(cls));
    byName_[at].name = classes_.back().binaryName;
    byName_[at].index = classes_.size() - 1;
    byNameCount_++;
}

std::string BindingTable::replaceClass(ClassFile cls) {
    ensureClassCapacity();
    growNameTable(byNameCount_ + 1);
    size_t at = probeNameSlot(cls.binaryName);
    if (byName_[at].index == ~size_t(0)) {
        classes_.push_back(std::move(cls));
        byName_[at].name = classes_.back().binaryName;
        byName_[at].index = classes_.size() - 1;
        byNameCount_++;
        return "";
    }
    size_t index = byName_[at].index;
    std::string replacedOrigin = classes_[index].originText();
    classes_[index] = std::move(cls);
    byName_[at].name = classes_[index].binaryName;
    return replacedOrigin;
}

void BindingTable::reserve(size_t classCount) {
    if (classes_.capacity() < classCount) {
        const ClassFile* before = classes_.data();
        classes_.reserve(classCount);
        if (classes_.data() != before) refreshNameViews();
    }
    growNameTable(classCount);
}

void BindingTable::addArchive(Archive&& archive) {
    const ClassFile* before = classes_.data();
    classes_.reserve(classes_.size() + archive.classes.size());
    if (classes_.data() != before) refreshNameViews();
    growNameTable(byNameCount_ + archive.classes.size());
    for (ClassFile& cls : archive.classes) addClass(std::move(cls));
    archive.classes.clear();
    archive.classes.shrink_to_fit();
    archives_.push_back(std::move(archive));
}

const ClassFile* BindingTable::findClass(
    const std::string& binaryName) const {
    const size_t* found = findNameSlot(binaryName);
    return found ? &classes_[*found] : nullptr;
}

ClassFile* BindingTable::findClassMutable(
    const std::string& binaryName) {
    const size_t* found = findNameSlot(binaryName);
    return found ? &classes_[*found] : nullptr;
}

const ClassMethod* BindingTable::findMethod(
    const std::string& binaryName, const std::string& name,
    const std::string& descriptor) const {
    std::set<std::string> visited;
    std::vector<std::string> queue{binaryName};
    while (!queue.empty()) {
        std::string current = queue.back();
        queue.pop_back();
        if (!visited.insert(current).second) continue;
        const ClassFile* cls = findClass(current);
        if (!cls) continue;
        for (const ClassMethod& m : cls->methods)
            if (m.name == name && m.descriptor == descriptor) return &m;
        if (!cls->superName.empty()) queue.push_back(cls->superName);
        for (const std::string& iface : cls->interfaces)
            queue.push_back(iface);
    }
    return nullptr;
}

const ClassField* BindingTable::findField(const std::string& binaryName,
                                          const std::string& name) const {
    std::set<std::string> visited;
    std::vector<std::string> queue{binaryName};
    while (!queue.empty()) {
        std::string current = queue.back();
        queue.pop_back();
        if (!visited.insert(current).second) continue;
        const ClassFile* cls = findClass(current);
        if (!cls) continue;
        for (const ClassField& f : cls->fields)
            if (f.name == name) return &f;
        if (!cls->superName.empty()) queue.push_back(cls->superName);
        for (const std::string& iface : cls->interfaces)
            queue.push_back(iface);
    }
    return nullptr;
}

bool BindingTable::isSubtypeOf(const std::string& binaryName,
                               const std::string& ancestorBinaryName) const {
    if (binaryName == ancestorBinaryName) return true;
    if (!findClass(binaryName)) return false;
    if (ancestorBinaryName == "java/lang/Object") return true;
    std::set<std::string> visited;
    std::vector<std::string> queue{binaryName};
    while (!queue.empty()) {
        std::string current = queue.back();
        queue.pop_back();
        if (!visited.insert(current).second) continue;
        const ClassFile* cls = findClass(current);
        if (!cls) continue;
        std::vector<std::string> parents;
        if (!cls->superName.empty()) parents.push_back(cls->superName);
        parents.insert(parents.end(), cls->interfaces.begin(),
                       cls->interfaces.end());
        for (const std::string& parent : parents) {
            if (parent == ancestorBinaryName) return true;
            queue.push_back(parent);
        }
    }
    return false;
}

std::vector<REntry> BindingTable::mergedREntries() const {
    std::vector<REntry> out;
    std::set<std::pair<std::string, std::string>> seen;
    for (const Archive& archive : archives_)
        for (const REntry& entry : archive.rEntries)
            if (seen.insert({entry.type, entry.name}).second)
                out.push_back(entry);
    return out;
}

std::string findAndroidJar(const std::string& explicitPath, int minSdk) {
    auto require = [](const std::string& path, const char* source) {
        std::error_code ec;
        if (!fs::is_regular_file(fs::path(path), ec))
            throw Error(std::string("binding: android.jar from ") + source +
                        " does not exist: " + path);
        return path;
    };
    if (!explicitPath.empty()) return require(explicitPath, "explicit path");
    if (const char* env = std::getenv("ASTER_ANDROID_JAR");
        env && *env)
        return require(env, "ASTER_ANDROID_JAR");
    if (const char* home = std::getenv("ANDROID_HOME"); home && *home) {
        int sdk = minSdk > 0 ? minSdk : 26;
        fs::path candidate = fs::path(home) / "platforms" /
                             ("android-" + std::to_string(sdk)) /
                             "android.jar";
        return require(candidate.string(), "ANDROID_HOME");
    }
    const char* home = std::getenv("HOME");
    fs::path fallback = fs::path(home ? home : "") / "workspace" /
                        "aster-tiecode-plugin" / "tools" / "android.jar";
    return require(fallback.string(), "workspace fallback");
}

}  // namespace aster::binding
