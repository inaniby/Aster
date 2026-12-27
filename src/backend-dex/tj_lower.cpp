// P7b TJ -> DEX single-line leaf compiler; see tj_lower.h.
// Opcodes/formats per the DEX instruction reference (the same table
// the independent verifier decodes from, src/verify): move* 12x/22x/
// 32x, const/4 11n, const/16+const-wide/16 21s, const+const-wide/32
// 31i, const-wide 51l, const-string/class 21c, check-cast 21c,
// instance-of/new-array 22c, new-instance 21c, array-length 12x,
// throw 11x, goto 10t, cmp* 23x, if-test 22t, if-testz 21t,
// aget/aput 23x, iget/iput 22c, sget/sput 21c, invoke-* 35c and
// invoke-*/range 3rc, neg/not/conversions 12x, binop 23x.
// invoke uses the 35c form when the argument words fit in five
// nibble registers, else the range form over a contiguous block
// (javac+d8 choose the same way); argument values are always copied
// into a fresh contiguous block so wide pairs stay adjacent.
#include "backend-dex/tj_lower.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>

namespace aster::dex {
namespace {

struct Fail {
    std::string category;
    std::string detail;
};
[[noreturn]] void fail(const std::string& category,
                       const std::string& detail) {
    throw Fail{category, detail};
}

// ---- descriptor utilities -------------------------------------------
bool isWideDesc(const std::string& d) { return d == "J" || d == "D"; }
bool isRefDesc(const std::string& d) {
    return !d.empty() && (d[0] == 'L' || d[0] == '[');
}
int descWords(const std::string& d) { return isWideDesc(d) ? 2 : 1; }
std::string classDesc(const std::string& binary) {
    return "L" + binary + ";";
}
// Generic element descriptor from a field Signature attribute:
// Ljava/util/ArrayList<Lpkg/Item;>; -> Lpkg/Item;. Map<K,V>
// yields V. Anything unparsable yields "" (erasure stands).
std::string genericElemOfSignature(const std::string& signature) {
    size_t lt = signature.find('<');
    if (lt == std::string::npos) return "";
    std::vector<std::string> args;
    size_t i = lt + 1;
    while (i < signature.size() && signature[i] != '>') {
        if (signature[i] == 'L') {
            size_t semi = signature.find(';', i);
            if (semi == std::string::npos) return "";
            // Nested generics: Lpkg/List<Lpkg/Item;>; erases to
            // the raw outer descriptor.
            size_t innerLt = signature.find('<', i);
            if (innerLt != std::string::npos && innerLt < semi) {
                args.push_back(signature.substr(i, innerLt - i) + ";");
                int depth = 0;
                size_t j = innerLt;
                for (; j < signature.size(); j++) {
                    if (signature[j] == '<') depth++;
                    else if (signature[j] == '>' && --depth == 0)
                        break;
                }
                i = j + 2;  // past >;
                continue;
            }
            args.push_back(signature.substr(i, semi - i + 1));
            i = semi + 1;
        } else if (signature[i] == '[') {
            size_t j = i;
            while (j < signature.size() && signature[j] == '[') j++;
            if (j < signature.size() && signature[j] == 'L') {
                size_t semi = signature.find(';', j);
                if (semi == std::string::npos) return "";
                args.push_back(signature.substr(i, semi - i + 1));
                i = semi + 1;
            } else {
                args.push_back(signature.substr(i, j - i + 1));
                i = j + 1;
            }
        } else if (signature[i] == 'T') {
            size_t semi = signature.find(';', i);
            if (semi == std::string::npos) return "";
            args.push_back("Ljava/lang/Object;");
            i = semi + 1;
        } else if (signature[i] == '*' ||
                   signature[i] == '+' || signature[i] == '-') {
            i++;
            if (signature[i - 1] == '*')
                args.push_back("Ljava/lang/Object;");
        } else {
            args.push_back(signature.substr(i, 1));
            i++;
        }
    }
    if (args.empty()) return "";
    bool isMap = signature.find("Map<") != std::string::npos ||
                 signature.find("Map;") != std::string::npos;
    if (isMap && args.size() >= 2) return args[1];
    return args[0];
}
std::string binaryOfDesc(const std::string& d) {
    if (d.size() >= 3 && d[0] == 'L' && d.back() == ';')
        return d.substr(1, d.size() - 2);
    return "";
}
// Parse one descriptor at pos; returns it and advances pos.
std::string parseDesc(const std::string& s, size_t& pos) {
    size_t start = pos;
    while (pos < s.size() && s[pos] == '[') pos++;
    if (pos < s.size() && s[pos] == 'L') {
        while (pos < s.size() && s[pos] != ';') pos++;
        if (pos < s.size()) pos++;
    } else if (pos < s.size()) {
        pos++;
    }
    return s.substr(start, pos - start);
}
struct MethodSig {
    std::vector<std::string> params;
    std::string ret = "V";
};
MethodSig parseMethodDesc(const std::string& d) {
    MethodSig sig;
    size_t pos = 0;
    if (pos < d.size() && d[pos] == '(') pos++;
    while (pos < d.size() && d[pos] != ')')
        sig.params.push_back(parseDesc(d, pos));
    if (pos < d.size()) pos++;  // ')'
    if (pos < d.size()) sig.ret = parseDesc(d, pos);
    return sig;
}
// Split a method Signature attribute into raw parameter
// signature types + return signature type (generic arguments
// kept verbatim, e.g. Ljava/util/function/Predicate<-TT;>;).
// Empty params when the signature is absent/unparsable.
struct SigParts {
    std::vector<std::string> params;
    std::string ret;
};
SigParts parseSignature(const std::string& signature) {
    SigParts out;
    size_t pos = 0;
    if (pos < signature.size() && signature[pos] == '<') {
        int depth = 0;
        while (pos < signature.size()) {
            if (signature[pos] == '<') depth++;
            else if (signature[pos] == '>' && --depth == 0) {
                pos++;
                break;
            }
            pos++;
        }
    }
    if (pos >= signature.size() || signature[pos] != '(')
        return out;
    pos++;
    auto oneType = [&]() -> std::string {
        size_t start = pos;
        while (pos < signature.size() && signature[pos] == '[')
            pos++;
        if (pos >= signature.size()) return "";
        char c = signature[pos];
        if (c == 'L' || c == 'T') {
            int depth = 0;
            while (pos < signature.size()) {
                char ch = signature[pos++];
                if (ch == '<') depth++;
                else if (ch == '>') depth--;
                else if (ch == ';' && depth == 0) break;
            }
        } else {
            pos++;
        }
        return signature.substr(start, pos - start);
    };
    while (pos < signature.size() && signature[pos] != ')') {
        std::string param = oneType();
        if (param.empty()) return SigParts{};
        out.params.push_back(param);
    }
    if (pos >= signature.size()) return SigParts{};
    pos++;  // ')'
    out.ret = oneType();
    return out;
}
const std::map<std::string, std::string>& primDescs() {
    static const std::map<std::string, std::string> m = {
        {"boolean", "Z"}, {"byte", "B"}, {"char", "C"}, {"short", "S"},
        {"int", "I"},     {"long", "J"}, {"float", "F"}, {"double", "D"},
        {"void", "V"}};
    return m;
}
bool isPrimDesc(const std::string& d) {
    return d.size() == 1 && std::string("ZBCSIJFD").find(d[0]) !=
                                std::string::npos;
}
bool isIntLike(const std::string& d) {
    return d == "Z" || d == "B" || d == "C" || d == "S" || d == "I";
}
bool isNumericDesc(const std::string& d) {
    return isIntLike(d) || d == "J" || d == "F" || d == "D";
}
// Java binary numeric promotion result.
std::string promoteDesc(const std::string& a, const std::string& b) {
    if (a == "D" || b == "D") return "D";
    if (a == "F" || b == "F") return "F";
    if (a == "J" || b == "J") return "J";
    return "I";
}
std::string boxedDesc(const std::string& prim) {
    static const std::map<std::string, std::string> m = {
        {"Z", "Ljava/lang/Boolean;"}, {"B", "Ljava/lang/Byte;"},
        {"C", "Ljava/lang/Character;"}, {"S", "Ljava/lang/Short;"},
        {"I", "Ljava/lang/Integer;"}, {"J", "Ljava/lang/Long;"},
        {"F", "Ljava/lang/Float;"}, {"D", "Ljava/lang/Double;"}};
    auto it = m.find(prim);
    return it == m.end() ? "" : it->second;
}
std::string unboxedDesc(const std::string& ref) {
    static const std::map<std::string, std::string> m = {
        {"Ljava/lang/Boolean;", "Z"}, {"Ljava/lang/Byte;", "B"},
        {"Ljava/lang/Character;", "C"}, {"Ljava/lang/Short;", "S"},
        {"Ljava/lang/Integer;", "I"}, {"Ljava/lang/Long;", "J"},
        {"Ljava/lang/Float;", "F"}, {"Ljava/lang/Double;", "D"}};
    auto it = m.find(ref);
    return it == m.end() ? "" : it->second;
}

}  // namespace

std::string resolveJavaBinary(const std::string& name,
                              const std::vector<std::string>& imports,
                              const binding::BindingTable& table,
                              std::string& err) {
    auto lookupDotted = [&](const std::string& dotted) -> std::string {
        std::string binary = dotted;
        for (auto& c : binary) if (c == '.') c = '/';
        std::string cand = binary;
        while (true) {
            if (table.findClass(cand)) return cand;
            size_t slash = cand.rfind('/');
            if (slash == std::string::npos) break;
            if (cand.find('/') == slash) break;
            cand[slash] = '$';
        }
        return "";
    };
    if (name.find('.') != std::string::npos) {
        std::string hit = lookupDotted(name);
        if (!hit.empty()) return hit;
        size_t dot = name.find('.');
        std::string headErr;
        std::string head =
            resolveJavaBinary(name.substr(0, dot), imports, table, headErr);
        if (!head.empty()) {
            std::string rest = name.substr(dot + 1);
            for (auto& c : rest) if (c == '.') c = '$';
            std::string cand = head + "$" + rest;
            if (table.findClass(cand)) return cand;
            // Inherited member type: WebView.LayoutParams is
            // ViewGroup$LayoutParams through the superclass chain.
            std::string cur = head;
            for (int depth = 0; depth < 64; depth++) {
                const binding::ClassFile* cls = table.findClass(cur);
                if (!cls || cls->superName.empty()) break;
                cur = cls->superName;
                cand = cur + "$" + rest;
                if (table.findClass(cand)) return cand;
            }
        }
        err = "unresolved Java type " + name;
        return "";
    }
    for (const auto& imp : imports) {
        if (imp.size() > 2 && imp.compare(imp.size() - 2, 2, ".*") == 0)
            continue;
        size_t dot = imp.rfind('.');
        if (dot != std::string::npos && imp.substr(dot + 1) == name) {
            std::string hit = lookupDotted(imp);
            if (!hit.empty()) return hit;
            err = "imported Java type " + imp +
                  " not in android.jar/dependencies";
            return "";
        }
    }
    if (table.findClass("java/lang/" + name)) return "java/lang/" + name;
    std::set<std::string> candidates;
    for (const auto& imp : imports) {
        if (imp.size() <= 2 ||
            imp.compare(imp.size() - 2, 2, ".*") != 0)
            continue;
        std::string pkg = imp.substr(0, imp.size() - 2);
        std::string pkgBinary = pkg;
        for (auto& c : pkgBinary) if (c == '.') c = '/';
        std::string outer = lookupDotted(pkg);
        // Phase 2: the only names that can match are the two exact
        // candidates below (the old scan required exact size
        // equality), so probe them directly instead of scanning
        // every class in the table per unresolved simple name --
        // that scan was most of degrade pass 2 on the template.
        if (!outer.empty() && table.findClass(outer + "$" + name))
            candidates.insert(outer + "$" + name);
        if (table.findClass(pkgBinary + "/" + name))
            candidates.insert(pkgBinary + "/" + name);
    }
    if (candidates.size() == 1) return *candidates.begin();
    if (candidates.size() > 1) {
        err = "ambiguous Java type " + name + " (wildcard candidates:";
        for (const auto& c : candidates) err += " " + c;
        err += ")";
        return "";
    }
    err = "unresolved Java type " + name;
    return "";
}

std::string javaTypeDescriptor(
    const TJTypeRef& type, const std::vector<std::string>& imports,
    const binding::BindingTable& table,
    const std::map<std::string, std::string>& tClassBinary,
    std::string& err,
    const std::map<std::string, std::string>& nestedTypes) {
    std::string name = type.name;
    std::string base;
    if (name.rfind("#cls<", 0) == 0 || name.rfind("#ncls<", 0) == 0) {
        size_t open = name.find('<');
        size_t close = name.rfind('>');
        std::string inner =
            (open != std::string::npos && close > open + 1)
                ? name.substr(open + 1, close - open - 1)
                : "";
        // Strip generic arguments of the inner .t type (erasure).
        size_t lt = inner.find('<');
        if (lt != std::string::npos) inner = inner.substr(0, lt);
        auto it = tClassBinary.find(inner);
        if (it == tClassBinary.end()) {
            err = "unresolved #cls type " + inner;
            return "";
        }
        std::string binary = it->second;
        // #cls<高级适配器>.VH: nested type of the .t peer.
        if (close + 1 < name.size() && name[close + 1] == '.') {
            std::string rest = name.substr(close + 2);
            for (char& c : rest) if (c == '.') c = '$';
            binary += "$" + rest;
        }
        base = classDesc(binary);
    } else if (name == "?") {
        // Wildcard: erasure is the bound, or Object.
        if (!type.genericArgs.empty() && type.wildcardBound == "extends")
            return javaTypeDescriptor(type.genericArgs[0], imports, table,
                                      tClassBinary, err, nestedTypes);
        base = "Ljava/lang/Object;";
    } else {
        auto it = primDescs().find(name);
        if (it != primDescs().end()) {
            base = it->second;
        } else if (nestedTypes.count(name)) {
            // Nested type declared in the enclosing @code class
            // scope shadows imports (Java member type rule).
            base = classDesc(nestedTypes.at(name));
        } else {
            auto tit = tClassBinary.find(name);
            if (tit != tClassBinary.end()) {
                base = classDesc(tit->second);
            } else {
                // Outer.Inner where Outer is a .t peer or a nested
                // type in scope: binary is Outer$Inner.
                std::string binary;
                size_t dot = name.find('.');
                if (dot != std::string::npos) {
                    std::string head = name.substr(0, dot);
                    std::string rest = name.substr(dot + 1);
                    for (auto& c : rest) if (c == '.') c = '$';
                    auto hit = tClassBinary.find(head);
                    auto nit = nestedTypes.find(head);
                    if (hit != tClassBinary.end())
                        binary = hit->second + "$" + rest;
                    else if (nit != nestedTypes.end())
                        binary = nit->second + "$" + rest;
                }
                if (binary.empty())
                    binary = resolveJavaBinary(name, imports, table, err);
                if (binary.empty()) return "";
                base = classDesc(binary);
            }
        }
    }
    if (base == "V" && type.arrayDims > 0) {
        err = "void array type";
        return "";
    }
    return std::string(static_cast<size_t>(type.arrayDims), '[') + base;
}

namespace {

// ---- class model view (binding table + peer models) -----------------
using MemberInfo = TjMemberInfo;
using ClassView = TjClassView;

TjResult runBody(const std::vector<TJStmtPtr>& stmts,
                 const TjLeafContext& ctx);

// Per-body resolution memo (cold-degrade3). runBody compiles
// every body twice (probe at insBase 180 to learn maxTemp,
// then the real pass at insBase=maxTemp); the two passes ask
// the same resolution questions in the same order, so sharing
// the memo between them makes the second pass's lookups hits.
// Sharing is exact by induction on that identical ask
// sequence: a key first asked after some overlay change in
// the probe is first asked after the same change in the real
// pass, and every overlay change (putPeer/mutablePeer, local
// class registration) clears the dependent memos in both
// passes. Sub-bodies (anonymous/lambda/nested) get their own
// memo: their overlay and imports differ.
// Flat open-addressing string map for the per-body memos:
// std::unordered_map allocated a node per entry, and a cold
// build creates ~5k body memos whose entries are mostly
// short-lived. Linear probing over one slot array; clear()
// keeps the capacity for reuse after overlay invalidation.
template <typename V>
struct TjFlatMap {
    struct Slot {
        std::string key;
        V value{};
        bool used = false;
        bool tombstone = false;
    };
    std::vector<Slot> slots;
    size_t count = 0;
    size_t filled = 0;  // used + tombstones
    static size_t hashOf(const std::string& key) {
        return std::hash<std::string>{}(key);
    }
    V* find(const std::string& key) {
        if (slots.empty()) return nullptr;
        size_t mask = slots.size() - 1;
        size_t at = hashOf(key) & mask;
        while (true) {
            Slot& slot = slots[at];
            if (!slot.used && !slot.tombstone) return nullptr;
            if (slot.used && slot.key == key) return &slot.value;
            at = (at + 1) & mask;
        }
    }
    const V* find(const std::string& key) const {
        return const_cast<TjFlatMap*>(this)->find(key);
    }
    V& emplace(const std::string& key, V value) {
        if (slots.empty() || (filled + 1) * 10 > slots.size() * 7)
            grow();
        size_t mask = slots.size() - 1;
        size_t at = hashOf(key) & mask;
        size_t firstTombstone = slots.size();
        while (true) {
            Slot& slot = slots[at];
            if (slot.used && slot.key == key) return slot.value;
            if (!slot.used) {
                size_t target = firstTombstone != slots.size()
                                    ? firstTombstone
                                    : at;
                Slot& dst = slots[target];
                if (!dst.tombstone) filled++;
                dst.key = key;
                dst.value = std::move(value);
                dst.used = true;
                dst.tombstone = false;
                count++;
                return dst.value;
            }
            if (slot.tombstone && firstTombstone == slots.size())
                firstTombstone = at;
            at = (at + 1) & mask;
        }
    }
    void erase(const std::string& key) {
        if (slots.empty()) return;
        size_t mask = slots.size() - 1;
        size_t at = hashOf(key) & mask;
        while (true) {
            Slot& slot = slots[at];
            if (!slot.used && !slot.tombstone) return;
            if (slot.used && slot.key == key) {
                slot.used = false;
                slot.tombstone = true;
                slot.key.clear();
                slot.value = V{};
                count--;
                return;
            }
            at = (at + 1) & mask;
        }
    }
    void clear() {
        for (Slot& slot : slots) {
            slot.used = false;
            slot.tombstone = false;
            slot.key.clear();
            slot.value = V{};
        }
        count = 0;
        filled = 0;
    }
    void grow() {
        std::vector<Slot> old = std::move(slots);
        slots.assign(old.empty() ? 16 : old.size() * 2, Slot{});
        count = 0;
        filled = 0;
        for (Slot& slot : old)
            if (slot.used)
                emplace(slot.key, std::move(slot.value));
    }
};

struct TjBodyMemo {
    TjFlatMap<std::shared_ptr<const ClassView>> viewCache;
    TjFlatMap<std::shared_ptr<const std::vector<std::string>>>
        hierarchyCache;
    // shared_ptr so a caller iterating the result stays valid
    // if a nested compile clears the memo (overlay change).
    TjFlatMap<std::shared_ptr<const std::vector<MemberInfo>>>
        lookupCache;
    TjFlatMap<std::string> resolveCache;
    TjFlatMap<std::string> typeDescCache;
    TjFlatMap<std::pair<bool, std::string>> tryResolveCache;
};

struct Compiler {
    const TjLeafContext& ctx;
    // Peer models visible to resolution: ctx.peers (shared base)
    // shadowed by this body's overlay, which starts as ctx's
    // overlay and grows with generated anonymous/lambda/nested
    // classes so later code in the same body can reference them.
    std::shared_ptr<const std::map<std::string, TjClassModel>>
        basePeers;
    std::map<std::string, TjClassModel> peers;
    const TjClassModel* findPeer(const std::string& binary) const {
        auto it = peers.find(binary);
        if (it != peers.end()) return &it->second;
        if (basePeers) {
            auto bit = basePeers->find(binary);
            if (bit != basePeers->end()) return &bit->second;
        }
        return nullptr;
    }
    // Materialise a mutable overlay entry (copying the base model
    // first when one exists); nullptr when the class is unknown.
    void clearResolutionMemos() {
        hierarchyCache.clear();
        lookupCache.clear();
        memo->resolveCache.clear();
        memo->typeDescCache.clear();
        memo->tryResolveCache.clear();
    }
    TjClassModel* mutablePeer(const std::string& binary) {
        auto it = peers.find(binary);
        if (it != peers.end()) {
            // Caller appends members through the returned
            // pointer; drop the new memos so the next lookup
            // recomputes exactly as the uncached path would.
            // (viewCache invalidation is left as it was.)
            clearResolutionMemos();
            return &it->second;
        }
        const TjClassModel* base = findPeer(binary);
        if (!base) return nullptr;
        viewCache.erase(binary);
        clearResolutionMemos();
        return &peers.emplace(binary, *base).first->second;
    }
    void putPeer(const std::string& binary, TjClassModel model) {
        peers[binary] = std::move(model);
        viewCache.erase(binary);
        clearResolutionMemos();
    }
    // Hand the current overlay to a sub-context (shared copy; the
    // overlay only holds this body's generated classes).
    void sharePeersWith(TjLeafContext& sub) const {
        sub.peers = basePeers;
        sub.peersOverlay =
            std::make_shared<const std::map<std::string, TjClassModel>>(
                peers);
    }
    // viewOf memo: a class view depends only on the binding table
    // entry and the peer model of the same binary, so caching per
    // binary (invalidated when the overlay entry changes) returns
    // exactly what rebuilding would.
    std::shared_ptr<TjBodyMemo> memo;
    TjFlatMap<std::shared_ptr<const ClassView>>& viewCache;
    // hierarchy() / lookupMembers() memos (cold-degrade3): a
    // cold template build called viewOf 430k times, 384k of
    // them shared-cache hits that each took the shared_mutex
    // and re-hashed the binary name, because shared hits were
    // never stored in the per-body cache; hierarchy() (66k)
    // and lookupMembers() (37k) rebuilt the same chains per
    // member access (and runBody compiles every body twice:
    // probe + real). All three memos depend only on the fixed
    // table + base peers + this body's overlay, so they are
    // cleared whenever the overlay gains an entry
    // (putPeer/mutablePeer above), exactly the invalidation
    // viewCache already relied on.
    TjFlatMap<std::shared_ptr<const std::vector<std::string>>>&
        hierarchyCache;
    TjFlatMap<std::shared_ptr<const std::vector<MemberInfo>>>&
        lookupCache;
    std::vector<DexClass> generatedClasses;
    // Local classes declared in this body: simple name -> binary,
    // and capture shape for instantiation sites.
    std::map<std::string, std::string> localTypes;
    struct LocalClassInfo {
        std::map<std::string, std::string> captures;
        bool outer = false;
    };
    std::map<std::string, LocalClassInfo> localClasses;
    int anonClasses = 0;
    int lambdaClasses = 0;
    int anonCounter = 0;
    // Synthetic nest accessors requested by this body tree
    // (deduplicated by owner+name+descriptor) and the private
    // nestmate access sites rewritten to call them, by kind.
    std::vector<TjAccessor> accessorRequests;
    std::map<std::string, int> nestAccessSites;
    // Generated class binary -> nest host binary, for classes
    // whose binary name does not carry the nest host as its
    // $-prefix (anonymous/lambda/local classes seeded from a
    // proxy target name in earlier segments).
    std::map<std::string, std::string> generatedNestRoots;
    // Code emission.
    std::vector<uint16_t> code;
    std::vector<DexRefFixup> fixups;
    // Temps start at 4: v0..v3 are scratch for 12x-only opcodes
    // (neg/not/conversions/array-length), whose registers must fit
    // in a nibble; operands stage through scratch and back out.
    int nextTemp = 4;
    int localsEnd = 4;
    int maxTemp = 4;
    int outsWords = 0;
    // Locals: name -> (reg, desc). Params and this are pre-seeded with
    // placeholder regs patched at the end (ins sit at the top).
    struct Local {
        int reg;
        std::string desc;
        bool isParam = false;
        std::string genericElem;
    };
    std::map<std::string, Local> locals;
    int thisReg = -1;      // placeholder until layout
    std::string thisDesc;
    int insWords = 0;
    std::vector<int> paramRegs;  // placeholder, parallel to ctx.params
    // Branch patching: positions of goto/if units to patch to a label.
    struct Patch {
        size_t at;      // instruction start (code units)
        int label;
        bool isGoto32;
    };
    std::vector<Patch> patches;
    std::map<int, size_t> labels;
    int nextLabel = 0;
    // Breakable constructs (loops and switch): break/continue run
    // the finally actions pushed since the construct was entered.
    struct Breakable {
        int breakLabel;
        int continueLabel;  // -1 for switch (continue targets a loop)
        size_t finallyDepth = 0;
        bool breakSeen = false;
    };
    std::vector<Breakable> loops;
    // Finally actions (try/finally, try-with-resources close,
    // synchronized monitor-exit), innermost last. Abrupt exits that
    // do not dispatch (return / break / continue) inline the
    // actions they cross, the way javac duplicates finally bodies.
    // Throw does NOT inline: the throw instruction sits inside the
    // try/synchronized ranges, so dispatch runs the catch (then the
    // finally copy after it) or the catch-all handler (finally +
    // rethrow / monitor-exit + rethrow) exactly once. Inlining
    // before throw ran the finally twice on the catch path
    // (P7c device FAIL: exc=8/3 instead of 7/3). Likewise an
    // inlined finally copy must not be covered by the handlers of
    // the actions it has already crossed, or an exception inside
    // the copy would re-run them; javac's exception table excludes
    // finally copies the same way. Copy intervals are recorded as
    // exclusions and the DexTry ranges are split around them in
    // finish(). DexTry ranges are recorded for the emitter, which
    // normalizes nesting (inner ranges are pushed first).
    struct FinallyAction {
        TJStmtPtr block;     // finally body (or synthesized closes)
        int monitorReg = -1; // synchronized: monitor-exit this reg
        uint64_t id = 0;     // construct identity for exclusions
    };
    std::vector<FinallyAction> finallys;
    uint64_t nextFinallyId = 0;
    struct TryRange {
        DexTry range;
        uint64_t finallyId = 0; // owning construct, 0 = none
    };
    std::vector<TryRange> tries;
    struct FinallyExclusion {
        size_t start, end; // code units of an inlined finally copy
        uint64_t finallyId;
    };
    std::vector<FinallyExclusion> finallyExclusions;
    // Handler constructs (try / synchronized) enclosing the code
    // being emitted, with the finally-stack depth at entry. An
    // inlined copy of finally action i sits semantically outside
    // every construct entered inside action i (entry depth > i),
    // so those handlers must not cover the copy either -- e.g. a
    // finally copy inside a nested try/catch body must not be
    // caught by that catch.
    struct HandlerConstruct {
        uint64_t id;
        size_t entryDepth;
    };
    std::vector<HandlerConstruct> handlerConstructs;
    bool sawReturn = false;

    explicit Compiler(const TjLeafContext& c,
                      std::shared_ptr<TjBodyMemo> sharedMemo =
                          nullptr)
        : ctx(c), basePeers(c.peers),
          peers(c.peersOverlay ? *c.peersOverlay
                               : std::map<std::string, TjClassModel>{}),
          memo(sharedMemo ? std::move(sharedMemo)
                          : std::make_shared<TjBodyMemo>()),
          viewCache(memo->viewCache),
          hierarchyCache(memo->hierarchyCache),
          lookupCache(memo->lookupCache) {}

    // -- register allocation (temps from 0; ins appended on top) --
    int alloc(int words = 1) {
        int r = nextTemp;
        nextTemp += words;
        if (nextTemp > maxTemp) maxTemp = nextTemp;
        if (nextTemp > 240)
            fail("register-overflow",
                 "leaf needs more than 240 temp registers");
        return r;
    }
    int allocFor(const std::string& desc) { return alloc(descWords(desc)); }

    void unit(uint16_t u) { code.push_back(u); }
    size_t here() const { return code.size(); }
    void fixup(DexRefFixup::Kind kind, const std::string& owner,
               const std::string& name, const std::string& descriptor) {
        DexRefFixup f;
        f.kind = kind;
        f.codeUnitOffset = static_cast<uint32_t>(here());
        f.owner = owner;
        f.name = name;
        f.descriptor = descriptor;
        fixups.push_back(f);
        unit(0);
    }
    // 12x: op | A<<8 | B<<12
    void op12x(uint8_t op, int a, int b) {
        if (a > 15 || b > 15) fail("register-overflow", "12x register");
        unit(static_cast<uint16_t>(op | (a << 8) | (b << 12)));
    }
    // 11x: op | A<<8
    void op11x(uint8_t op, int a) {
        if (a > 255) fail("register-overflow", "11x register");
        unit(static_cast<uint16_t>(op | (a << 8)));
    }
    // 22x: op | A<<8, BBBB
    void op22x(uint8_t op, int a, int b) {
        unit(static_cast<uint16_t>(op | (a << 8)));
        unit(static_cast<uint16_t>(b));
    }
    // 23x: op | A<<8, B | C<<8
    void op23x(uint8_t op, int a, int b, int c) {
        if (a > 255 || b > 255 || c > 255)
            fail("register-overflow", "23x register");
        unit(static_cast<uint16_t>(op | (a << 8)));
        unit(static_cast<uint16_t>(b | (c << 8)));
    }
    void moveReg(int dst, int src, const std::string& desc) {
        if (dst == src) return;
        uint8_t op = isWideDesc(desc) ? 0x04
                     : isRefDesc(desc) ? 0x07
                                       : 0x01;
        if (dst <= 15 && src <= 15) op12x(op, dst, src);
        else if (dst <= 255) op22x(static_cast<uint8_t>(op + 1), dst, src);
        else {  // move/16 32x
            unit(static_cast<uint16_t>(op + 2));
            unit(static_cast<uint16_t>(dst));
            unit(static_cast<uint16_t>(src));
        }
    }
    // 12x-only opcode with nibble registers: stage src through
    // scratch v0(/v1), run op into v2(/v3), move out to dst.
    void op12xStaged(uint8_t op, int dst, int src,
                     const std::string& srcDesc,
                     const std::string& dstDesc) {
        if (dst <= 15 && src <= 15) { op12x(op, dst, src); return; }
        moveReg(0, src, srcDesc);
        op12x(op, 2, 0);
        moveReg(dst, 2, dstDesc);
    }
    void constInt(int dst, int32_t v) {
        if (v >= -8 && v <= 7) {
            if (dst > 15) {  // const/16 form for a high register
                unit(static_cast<uint16_t>(0x13 | (dst << 8)));
                unit(static_cast<uint16_t>(v));
            } else {
                unit(static_cast<uint16_t>(0x12 | (dst << 8) |
                                           ((v & 0xf) << 12)));
            }
        } else if (v >= -32768 && v <= 32767) {
            unit(static_cast<uint16_t>(0x13 | (dst << 8)));
            unit(static_cast<uint16_t>(v));
        } else if ((v & 0xffff) == 0) {
            unit(static_cast<uint16_t>(0x15 | (dst << 8)));  // const/high16
            unit(static_cast<uint16_t>(static_cast<uint32_t>(v) >> 16));
        } else {
            unit(static_cast<uint16_t>(0x14 | (dst << 8)));  // const 31i
            unit(static_cast<uint16_t>(static_cast<uint32_t>(v) & 0xffff));
            unit(static_cast<uint16_t>(static_cast<uint32_t>(v) >> 16));
        }
    }
    void constWide(int dst, int64_t v) {
        uint64_t bits = static_cast<uint64_t>(v);
        if (v >= -32768 && v <= 32767) {
            unit(static_cast<uint16_t>(0x16 | (dst << 8)));
            unit(static_cast<uint16_t>(v));
        } else if (v >= INT32_MIN && v <= INT32_MAX) {
            unit(static_cast<uint16_t>(0x17 | (dst << 8)));  // const-wide/32
            unit(static_cast<uint16_t>(bits & 0xffff));
            unit(static_cast<uint16_t>((bits >> 16) & 0xffff));
        } else if ((bits & 0xffffffffffffULL) == 0) {
            unit(static_cast<uint16_t>(0x19 | (dst << 8)));  // high16
            unit(static_cast<uint16_t>(bits >> 48));
        } else {
            unit(static_cast<uint16_t>(0x18 | (dst << 8)));  // const-wide
            for (int i = 0; i < 4; i++)
                unit(static_cast<uint16_t>((bits >> (16 * i)) & 0xffff));
        }
    }
    void constString(int dst, const std::string& value) {
        unit(static_cast<uint16_t>(0x1a | (dst << 8)));
        fixup(DexRefFixup::Kind::String, "", value, "");
    }
    void constClass(int dst, const std::string& desc) {
        unit(static_cast<uint16_t>(0x1c | (dst << 8)));
        fixup(DexRefFixup::Kind::Type, "", "", desc);
    }
    int newLabel() { return nextLabel++; }
    void markLabel(int label) { labels[label] = here(); }
    void gotoLabel(int label) {
        patches.push_back({here(), label, true});
        unit(0x2a);  // goto/32 30t
        unit(0);
        unit(0);
    }
    // if-testz (21t) / if-test (22t) to label.
    void ifTestz(uint8_t op, int reg, int label) {
        patches.push_back({here(), label, false});
        unit(static_cast<uint16_t>(op | (reg << 8)));
        unit(0);
    }
    void ifTest(uint8_t op, int a, int b, int label) {
        patches.push_back({here(), label, false});
        unit(static_cast<uint16_t>(op | (a << 8) | (b << 12)));
        unit(0);
    }
    void finishBranches() {
        for (const Patch& p : patches) {
            auto it = labels.find(p.label);
            if (it == labels.end())
                fail("internal", "unmarked branch label");
            int32_t offset =
                static_cast<int32_t>(it->second) - static_cast<int32_t>(p.at);
            if (p.isGoto32) {
                code[p.at + 1] =
                    static_cast<uint16_t>(static_cast<uint32_t>(offset) &
                                          0xffff);
                code[p.at + 2] =
                    static_cast<uint16_t>(static_cast<uint32_t>(offset) >>
                                          16);
            } else {
                if (offset < -32768 || offset > 32767)
                    fail("branch-range", "branch offset out of 16-bit range");
                code[p.at + 1] = static_cast<uint16_t>(offset);
            }
        }
    }
    // invoke-*: regs are the contiguous argument words (receiver
    // first when non-static). Chooses 35c vs range like d8.
    void invoke(uint8_t op35c, const std::string& ownerDesc,
                const std::string& name, const std::string& descriptor,
                const std::vector<int>& regsIn) {
        // Expand argument-start registers to argument words: a wide
        // (J/D) argument occupies two invoke registers. Callers may
        // pass either starts (boxing valueOf(J)) or already-expanded
        // words (emitInvoke); distinguish by count vs descriptor.
        std::vector<int> regs = regsIn;
        {
            MethodSig sig = parseMethodDesc(descriptor);
            size_t argCount = sig.params.size() +
                              (op35c == 0x71 ? 0 : 1);
            int wordCount = op35c == 0x71 ? 0 : 1;
            for (const std::string& pd : sig.params)
                wordCount += descWords(pd);
            if (static_cast<int>(regs.size()) == wordCount) {
                // already expanded
            } else if (regs.size() == argCount) {
                std::vector<int> expanded;
                size_t at = 0;
                if (op35c != 0x71) expanded.push_back(regs[at++]);
                for (const std::string& pd : sig.params) {
                    expanded.push_back(regs[at]);
                    if (descWords(pd) == 2)
                        expanded.push_back(regs[at] + 1);
                    at++;
                }
                regs = expanded;
            }
        }
        int words = static_cast<int>(regs.size());
        if (words > outsWords) outsWords = words;
        bool contiguous = true;
        for (size_t i = 1; i < regs.size(); i++)
            if (regs[i] != regs[0] + static_cast<int>(i))
                contiguous = false;
        bool nibble = words <= 5;
        for (int r : regs) if (r > 15) nibble = false;
        if (nibble) {
            uint16_t first = op35c;
            first |= static_cast<uint16_t>(words << 12);
            if (words == 5)
                first |= static_cast<uint16_t>(regs[4] << 8);
            unit(first);
            fixup(DexRefFixup::Kind::Method, ownerDesc, name, descriptor);
            uint16_t packed = 0;
            for (size_t i = 0; i < regs.size() && i < 4; i++)
                packed |= static_cast<uint16_t>(regs[i] << (i * 4));
            unit(packed);
        } else if (contiguous && words <= 255) {
            unit(static_cast<uint16_t>((op35c + 6) | (words << 8)));
            fixup(DexRefFixup::Kind::Method, ownerDesc, name, descriptor);
            unit(static_cast<uint16_t>(regs.empty() ? 0 : regs[0]));
        } else {
            fail("register-overflow", "invoke argument block");
        }
    }
    void fieldAccess(uint8_t op, int valueReg, int objectReg,
                     const std::string& ownerDesc, const std::string& name,
                     const std::string& descriptor, bool isStatic) {
        if (isStatic) {  // 21c
            unit(static_cast<uint16_t>(op | (valueReg << 8)));
        } else {  // 22c
            unit(static_cast<uint16_t>(op | (valueReg << 8) |
                                       (objectReg << 12)));
        }
        fixup(DexRefFixup::Kind::Field, ownerDesc, name, descriptor);
    }

    // -- class model ------------------------------------------------
    std::shared_ptr<const ClassView> viewOf(
            const std::string& binary) const {
        if (auto* cached = viewCache.find(binary)) {
            return *cached;
        }
        // Shared cache only for binaries the per-body overlay does
        // not shadow (generated classes differ per body).
        const bool overlayShadow =
            !peers.empty() && peers.count(binary) > 0;
        if (!overlayShadow && ctx.sharedViewCache) {
            std::shared_ptr<const ClassView> sharedHit;
            {
                std::shared_lock<std::shared_mutex> lock(
                    ctx.sharedViewCache->mutex);
                auto shared =
                    ctx.sharedViewCache->views.find(binary);
                if (shared != ctx.sharedViewCache->views.end())
                    sharedHit = shared->second;
            }
            if (sharedHit) {
                // Cache locally: the shared entry is the exact
                // view this body would build (no overlay entry
                // shadows it), and putPeer/mutablePeer erase
                // the local entry if the overlay later gains
                // this binary.
                return viewCache.emplace(binary, sharedHit);
            }
        }
        ClassView v;
        const binding::ClassFile* cf = ctx.table->findClass(binary);
        if (cf) {
            v.found = true;
            v.superBinary = cf->superName;
            v.interfaces = cf->interfaces;
            v.access = cf->accessFlags;
            v.isInterface = (cf->accessFlags & 0x0200) != 0;
            v.isEnum = (cf->accessFlags & 0x4000) != 0;
            for (const binding::ClassField& f : cf->fields) {
                MemberInfo member{binary, f.name, f.descriptor,
                                  f.accessFlags,
                                  (f.accessFlags & 0x0008) != 0, true,
                                  false, "", f.signature};
                member.genericElem =
                    genericElemOfSignature(f.signature);
                v.members.push_back(member);
            }
            for (const binding::ClassMethod& m : cf->methods)
                v.members.push_back({binary, m.name, m.descriptor,
                                     m.accessFlags,
                                     (m.accessFlags & 0x0008) != 0, false,
                                     (m.accessFlags & 0x0080) != 0, "",
                                     m.signature});
        }
        const TjClassModel* peerModel = findPeer(binary);
        if (peerModel) {
            const auto& pitSecond = *peerModel;
            // Peer model merges over the table class: a proxy owner
            // shares its Java target's binary name, and both member
            // sets are visible (Java members + .t members).
            v.found = true;
            if (v.superBinary.empty())
                v.superBinary = pitSecond.superBinary.empty()
                                    ? "java/lang/Object"
                                    : pitSecond.superBinary;
            if (binary == "java/lang/Object") v.superBinary = "";
            for (const std::string& i : pitSecond.interfaces)
                if (std::find(v.interfaces.begin(), v.interfaces.end(),
                              i) == v.interfaces.end())
                    v.interfaces.push_back(i);
            if (pitSecond.isInterface) v.isInterface = true;
            if (pitSecond.isEnum) v.isEnum = true;
            for (const TjPeerMember& m : pitSecond.members) {
                MemberInfo member{binary, m.name, m.descriptor,
                                  m.accessFlags, m.isStatic, m.isField,
                                  (m.accessFlags & 0x0080) != 0, "", ""};
                member.genericElem = m.genericElem;
                // The peer model is generated from source and
                // carries what the table class cannot (generic
                // element types); it overrides a same-signature
                // table member instead of duplicating it.
                bool replaced = false;
                for (MemberInfo& have : v.members) {
                    if (have.name == member.name &&
                        have.descriptor == member.descriptor &&
                        have.isField == member.isField &&
                        have.isStatic == member.isStatic) {
                        have = member;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) v.members.push_back(member);
            }
        }
        for (uint32_t i = 0; i < v.members.size(); i++)
            v.membersByName[v.members[i].name].push_back(i);
        auto built =
            std::make_shared<const ClassView>(std::move(v));
        if (!overlayShadow && ctx.sharedViewCache) {
            std::unique_lock<std::shared_mutex> lock(
                ctx.sharedViewCache->mutex);
            // First writer wins; a racing build computed the
            // identical view from the same table + base peers.
            return ctx.sharedViewCache->views
                .emplace(binary, built)
                .first->second;
        }
        return viewCache.emplace(binary, built);
    }
    // All ancestors (superclass chain + interfaces, transitively),
    // starting with binary itself. Cycle-safe.
    std::shared_ptr<const std::vector<std::string>> hierarchy(
            const std::string& binary) const {
        if (auto* localHit = hierarchyCache.find(binary))
            return *localHit;
        if (ctx.sharedViewCache &&
            (peers.empty() || !peers.count(binary))) {
            std::shared_ptr<const std::vector<std::string>> hit;
            {
                std::shared_lock<std::shared_mutex> lock(
                    ctx.sharedViewCache->mutex);
                auto it = ctx.sharedViewCache->hierarchies.find(
                    binary);
                if (it !=
                    ctx.sharedViewCache->hierarchies.end())
                    hit = it->second;
            }
            if (hit) {
                // The memo is exact only while none of its
                // nodes is shadowed by this body's overlay
                // (an overlay model can add supertypes).
                bool shadowed = false;
                if (!peers.empty())
                    for (const std::string& node : *hit)
                        if (peers.count(node)) shadowed = true;
                if (!shadowed) {
                    return hierarchyCache.emplace(binary, hit);
                }
            }
        }
        std::vector<std::string> out;
        std::set<std::string> seen;
        std::vector<std::string> work{binary};
        bool anyOverlay = false;
        while (!work.empty()) {
            std::string cur = work.back();
            work.pop_back();
            if (cur.empty() || !seen.insert(cur).second) continue;
            if (peers.count(cur)) anyOverlay = true;
            out.push_back(cur);
            auto v = viewOf(cur);
            if (!v->found) continue;
            if (!v->superBinary.empty())
                work.push_back(v->superBinary);
            for (const std::string& i : v->interfaces)
                work.push_back(i);
        }
        auto built = std::make_shared<const std::vector<std::string>>(
            std::move(out));
        if (!anyOverlay)
            hierarchyCache.emplace(binary, built);
        if (ctx.sharedViewCache && !anyOverlay) {
            std::unique_lock<std::shared_mutex> lock(
                ctx.sharedViewCache->mutex);
            return ctx.sharedViewCache->hierarchies
                .emplace(binary, built)
                .first->second;
        }
        return built;
    }
    bool isSubtypeDesc(const std::string& sub,
                       const std::string& super) const {
        if (sub == super) return true;
        if (!isRefDesc(sub) || !isRefDesc(super)) return false;
        if (super == "Ljava/lang/Object;") return true;
        if (sub[0] == '[') {
            if (super == "Ljava/lang/Cloneable;" ||
                super == "Ljava/io/Serializable;")
                return true;
            if (super[0] != '[') return false;
            std::string se = sub.substr(1), pe = super.substr(1);
            if (isRefDesc(se) && isRefDesc(pe))
                return isSubtypeDesc(se, pe);
            return se == pe;
        }
        if (super[0] == '[') return false;
        std::string sb = binaryOfDesc(sub), pb = binaryOfDesc(super);
        auto hier = hierarchy(sb);
        for (const std::string& anc : *hier)
            if (anc == pb) return true;
        return false;
    }
    // Members named `name` visible on binary (own + inherited),
    // nearest declaration first; overrides shadow by descriptor.
    // Returns the memoised vector by shared_ptr: callers
    // iterate it while nested compiles may clear the memo.
    std::shared_ptr<const std::vector<MemberInfo>> lookupMembers(
            const std::string& binary, const std::string& name,
            bool wantField) const {
        std::string memoKey = binary;
        memoKey += '\x1f';
        memoKey += name;
        memoKey += wantField ? 'F' : 'M';
        if (auto* memoHit = lookupCache.find(memoKey))
            return *memoHit;
        auto result = std::make_shared<const std::vector<MemberInfo>>(
            lookupMembersUncached(binary, name, wantField));
        lookupCache.emplace(memoKey, result);
        return result;
    }
    std::vector<MemberInfo> lookupMembersUncached(
            const std::string& binary, const std::string& name,
            bool wantField) const {
        std::vector<MemberInfo> out;
        std::set<std::string> seenDesc;
        // Superclass chain first (nearest wins), then interfaces.
        std::vector<std::string> chain;
        std::set<std::string> chainSeen;
        std::string cur = binary;
        while (!cur.empty() && chainSeen.insert(cur).second) {
            chain.push_back(cur);
            auto v = viewOf(cur);
            if (!v->found) break;
            cur = v->superBinary;
        }
        std::vector<std::string> ifaces;
        for (const std::string& c : chain) {
            auto v = viewOf(c);
            for (const std::string& i : v->interfaces)
                ifaces.push_back(i);
        }
        std::vector<std::string> order;
        auto holderIt = ctx.holderByTargetOrEmpty().find(binary);
        for (const std::string& c : chain) order.push_back(c);
        for (const std::string& i : ifaces) {
            auto hier = hierarchy(i);
            for (const std::string& anc : *hier)
                if (std::find(order.begin(), order.end(), anc) ==
                    order.end())
                    order.push_back(anc);
        }
        // Holder last: a proxy owner's .t statics ride the
        // holder view, but a member the target itself declares
        // must win -- 位图配置.ARGB_8888's initializer leaf
        // `android.graphics.Bitmap.Config.ARGB_8888` resolved
        // to the holder's synthetic static field (sget-object
        // on P<hash>, NoSuchFieldError on device 2026-12-27)
        // because the holder came first and callers take the
        // first match. .t-only statics (no target namesake)
        // still resolve through the holder below.
        if (holderIt != ctx.holderByTargetOrEmpty().end() &&
            holderIt->second != binary)
            order.push_back(holderIt->second);
        std::string holderBinary =
            holderIt != ctx.holderByTargetOrEmpty().end() ? holderIt->second
                                                 : "";
        for (const std::string& c : order) {
            auto v = viewOf(c);
            auto named = v->membersByName.find(name);
            if (named == v->membersByName.end()) continue;
            for (uint32_t memberIndex : named->second) {
                const MemberInfo& m = v->members[memberIndex];
                if (m.isField != wantField) continue;
                // Override shadowing: same name+parameters, nearest
                // declaration wins even when the return type is
                // covariant (getView(): View vs TextView). Static
                // and instance members do not shadow each other,
                // and holder members (proxy statics, outside the
                // hierarchy) never shadow the target's own
                // members -- constructor lookup filters by owner
                // and must still see the target <init>.
                std::string key = m.descriptor;
                if (!wantField) {
                    size_t close = key.rfind(')');
                    if (close != std::string::npos)
                        key = key.substr(0, close + 1);
                }
                key += m.isStatic ? "|S" : "|I";
                if (c == holderBinary) {
                    // Skip a holder member shadowed by a target
                    // member already collected (same descriptor
                    // + static-ness, any owner): the target's
                    // own declaration is the real one.
                    bool duplicate = false;
                    for (const MemberInfo& have : out)
                        if (have.descriptor == m.descriptor &&
                            have.isStatic == m.isStatic)
                            duplicate = true;
                    if (!duplicate) out.push_back(m);
                    continue;
                }
                if (!seenDesc.insert(key).second) continue;
                out.push_back(m);
            }
        }
        // Holder members ride first in `order` (proxy statics
        // must be reachable), but a holder member that mirrors
        // a real member of the target class must not shadow
        // it: @code is Java, so Bitmap.Config.ARGB_8888 is
        // the enum field on android/graphics/Bitmap$Config,
        // not the .t const of the same name on the 位图配置
        // peer holder -- the holder declares no such DEX
        // field, so sget on it threw NoSuchFieldError and the
        // leaf returned null (device140: capture bitmap still
        // empty, drawer grad_in 23.0). Drop holder duplicates
        // of a target member (same name, descriptor/params,
        // static-ness); proxy-only members stay.
        if (!holderBinary.empty() && out.size() > 1) {
            auto sigKey = [wantField](const MemberInfo& m) {
                std::string key = m.descriptor;
                if (!wantField) {
                    size_t close = key.rfind(')');
                    if (close != std::string::npos)
                        key = key.substr(0, close + 1);
                }
                key += m.isStatic ? "|S" : "|I";
                return key;
            };
            std::vector<MemberInfo> filtered;
            for (const MemberInfo& m : out) {
                if (m.owner == holderBinary) {
                    bool mirrored = false;
                    for (const MemberInfo& other : out)
                        if (other.owner != holderBinary &&
                            other.name == m.name &&
                            sigKey(other) == sigKey(m))
                            mirrored = true;
                    if (mirrored) continue;
                }
                filtered.push_back(m);
            }
            out = std::move(filtered);
        }
        return out;
    }

    // -- values -----------------------------------------------------
    struct Value {
        int reg = -1;
        std::string desc;        // "" when classRef pending
        std::string classRef;    // binary name of a type used as value
        bool isNull = false;
        std::string genericElem;  // container element descriptor
        // Lambda/method-reference pending a target type: desc is
        // a placeholder until convert() desugars it against the
        // functional interface it is converted to.
        TJExprPtr lambdaExpr;
        // Inferred first lambda parameter descriptor from the
        // target method's generic Signature (Stream<String>
        // .filter(Predicate<? super String>): s is String, not
        // the SAM erasure Object). "" = erasure stands.
        std::string lambdaParamDesc;
    };
    Value makeValue(const std::string& desc) {
        Value v;
        v.desc = desc;
        v.reg = allocFor(desc);
        return v;
    }
    // Conversion cost from -> to, -1 when impossible. Lower is better.
    int conversionCost(const Value& v, const std::string& to) const {
        if (v.lambdaExpr) return lambdaConversionCost(v, to);
        const std::string& from = v.desc;
        if (from.empty()) return -1;
        if (from == to) return 0;
        if (v.isNull && isRefDesc(to)) return 1;
        if (isNumericDesc(from) && isNumericDesc(to) &&
            from != "Z" && to != "Z") {
            // Java widening graph: byte/short/char are not mutually
            // convertible by method invocation conversion (byte ->
            // char is narrowing+widening), so those pairs are
            // inapplicable, not merely expensive. Costs follow Java
            // overload phases: widening (no boxing) beats boxing.
            if ((from == "B" || from == "S") && to == "C") return -1;
            if (from == "C" && (to == "B" || to == "S")) return -1;
            static const std::map<std::string, int> rank = {
                {"B", 0}, {"S", 1}, {"C", 1}, {"I", 2},
                {"J", 3}, {"F", 4}, {"D", 5}};
            auto rf = rank.find(from), rt = rank.find(to);
            if (rf != rank.end() && rt != rank.end())
                return rt->second >= rf->second
                           ? 1 + (rt->second - rf->second)
                           : 7 + (rf->second - rt->second);
            return 4;
        }
        if (from == "Z" && to == "I") return 1;
        if (from == "I" && to == "Z") return 4;
        // 结绳 source passes an int where Java wants a char
        // (SpannableStringBuilder.insert(int, int) for a char
        // code): a narrowing conversion, priced above every
        // widening/boxing so it only applies when nothing else
        // does. convert() emits int-to-char for it.
        if (from == "I" && to == "C") return 20;
        if (isPrimDesc(from) && isRefDesc(to)) {
            std::string boxed = boxedDesc(from);
            if (!boxed.empty() && isSubtypeDesc(boxed, to)) return 10;
            return -1;
        }
        if (isRefDesc(from) && isPrimDesc(to)) {
            std::string un = unboxedDesc(from);
            if (!un.empty()) {
                if (un == to) return 10;
                Value tmp;
                tmp.desc = un;
                int c = conversionCost(tmp, to);
                return c < 0 ? -1 : c + 10;
            }
            return -1;
        }
        if (isRefDesc(from) && isRefDesc(to)) {
            if (isSubtypeDesc(from, to)) {
                // Prefer the nearer supertype.
                if (to == "Ljava/lang/Object;") return 3;
                return 2;
            }
            // P7e 变体型 splice: a 变体型 parameter rides as
            // Object in the leaf descriptor, but at the Tiecode
            // call site it splices the caller's actual type
            // (数组到文本(数组:变体型) -> Arrays.toString(#数组)
            // only resolves for an array type; 置入(数据:对象)
            // -> putExtra(#键名,#数据) only for Serializable).
            // As a last resort (cost far above every Java
            // conversion, so existing picks never change) an
            // Object argument may downcast to the parameter
            // type; convert() emits the check-cast, so a wrong
            // runtime type fails loudly instead of corrupting.
            // Broad targets rank first: Object[] and
            // Serializable cover the library's splice shapes.
            if (from == "Ljava/lang/Object;") {
                if (to == "[Ljava/lang/Object;") return 50;
                if (to == "Ljava/io/Serializable;") return 51;
                if (to == "Ljava/lang/CharSequence;") return 52;
                if (to == "Landroid/os/Parcelable;") return 53;
                if (!to.empty() && to[0] == '[') return 61;
                return 60;
            }
            return -1;
        }
        return -1;
    }
    // Convert value to target descriptor; returns a register holding
    // the converted value (may be the same register).
    int convert(const Value& v, const std::string& to,
                const std::string& what, bool allowDowncast = false) {
        if (v.lambdaExpr) return generateLambda(v, to, what);
        if (v.desc == to && !v.isNull) return v.reg;
        if (v.isNull && isRefDesc(to)) {
            int dst = alloc(1);
            constInt(dst, 0);  // const/4 0 is the null reference
            return dst;
        }
        int cost = conversionCost(v, to);
        if (cost < 0) {
            // Explicit numeric cast (byte -> char and friends are
            // legal casts though not method-invocation conversions).
            if (isNumericDesc(v.desc) && isNumericDesc(to) &&
                v.desc != "Z" && to != "Z") {
                cost = 0;
            } else if (allowDowncast && isRefDesc(v.desc) &&
                       isPrimDesc(to)) {
                // (int) erasedGenericValue: check-cast to the boxed
                // type, then unbox (javac emits exactly that).
                std::string boxed = boxedDesc(to);
                if (!boxed.empty()) {
                    int dst = alloc(1);
                    moveReg(dst, v.reg, v.desc);
                    unit(static_cast<uint16_t>(0x1f | (dst << 8)));
                    fixup(DexRefFixup::Kind::Type, "", "", boxed);
                    Value tmp;
                    tmp.reg = dst;
                    tmp.desc = boxed;
                    return convert(tmp, to, what);
                }
                fail("conversion", "cannot convert " + v.desc +
                                       " to " + to + " (" + what +
                                       ")");
            } else if (allowDowncast && isRefDesc(v.desc) &&
                       isRefDesc(to) &&
                       isSubtypeDesc(to, v.desc)) {
                int dst = alloc(1);
                moveReg(dst, v.reg, v.desc);
                unit(static_cast<uint16_t>(0x1f | (dst << 8)));
                fixup(DexRefFixup::Kind::Type, "", "", to);
                return dst;
            }
            if (cost < 0)
                fail("conversion",
                     "cannot convert " + v.desc + " to " + to +
                         " (" + what + ")");
        }
        if (isRefDesc(v.desc) && isRefDesc(to)) {
            if (isSubtypeDesc(v.desc, to)) return v.reg;
            // 变体型 splice downcast (see conversionCost): the
            // check-cast is what makes the invoke verifier-legal.
            int dst = alloc(1);
            moveReg(dst, v.reg, v.desc);
            unit(static_cast<uint16_t>(0x1f | (dst << 8)));
            fixup(DexRefFixup::Kind::Type, "", "", to);
            return dst;
        }
        if (v.desc == "Z" && to == "I") return v.reg;
        if (isPrimDesc(v.desc) && isRefDesc(to)) {
            std::string boxed = boxedDesc(v.desc);
            std::string owner = binaryOfDesc(boxed);
            int arg = alloc(descWords(v.desc));
            moveReg(arg, v.reg, v.desc);
            invoke(0x71, boxed, "valueOf", "(" + v.desc + ")" + boxed,
                   {arg});
            int dst = alloc(1);
            op11x(0x0c, dst);  // move-result-object
            (void)owner;
            return dst;
        }
        if (isRefDesc(v.desc) && isPrimDesc(to)) {
            std::string un = unboxedDesc(v.desc);
            static const std::map<std::string, std::string> method = {
                {"Z", "booleanValue"}, {"B", "byteValue"},
                {"C", "charValue"},    {"S", "shortValue"},
                {"I", "intValue"},     {"J", "longValue"},
                {"F", "floatValue"},   {"D", "doubleValue"}};
            invoke(0x6e, v.desc, method.at(un), "()" + un, {v.reg});
            int dst = alloc(descWords(un));
            op11x(isWideDesc(un) ? 0x0b : 0x0a, dst);
            Value tmp;
            tmp.reg = dst;
            tmp.desc = un;
            return convert(tmp, to, what);
        }
        if (v.desc == "I" && to == "Z") {
            int dst = alloc(1);
            constInt(dst, 0);
            int done = newLabel();
            ifTestz(0x38, v.reg, done);  // if-eqz
            constInt(dst, 1);
            markLabel(done);
            return dst;
        }
        // Numeric conversion opcodes (12x), DEX reference order:
        // 0x81 int-to-long, 0x82 int-to-float, 0x83 int-to-double,
        // 0x84 long-to-int, 0x85 long-to-float, 0x86 long-to-double,
        // 0x87 float-to-int, 0x88 float-to-long, 0x89 float-to-double,
        // 0x8a double-to-int, 0x8b double-to-long, 0x8c double-to-float,
        // 0x8d int-to-byte, 0x8e int-to-char, 0x8f int-to-short.
        std::string from = v.desc;
        int src = v.reg;
        if (isIntLike(from) && from != "I") {
            // byte/char/short/boolean widen to int for free (same reg).
            from = "I";
        }
        if (from == to) return src;
        static const std::map<std::pair<std::string, std::string>, uint8_t>
            ops = {{{"I", "J"}, 0x81}, {{"I", "F"}, 0x82},
                   {{"I", "D"}, 0x83}, {{"J", "I"}, 0x84},
                   {{"J", "F"}, 0x85}, {{"J", "D"}, 0x86},
                   {{"F", "I"}, 0x87}, {{"F", "J"}, 0x88},
                   {{"F", "D"}, 0x89}, {{"D", "I"}, 0x8a},
                   {{"D", "J"}, 0x8b}, {{"D", "F"}, 0x8c},
                   {{"I", "B"}, 0x8d}, {{"I", "C"}, 0x8e},
                   {{"I", "S"}, 0x8f}};
        auto it = ops.find({from, to});
        if (it == ops.end()) {
            // e.g. long -> byte: via int.
            if (isIntLike(to) && to != "I") {
                int mid = convert(v, "I", what);
                Value tmp;
                tmp.reg = mid;
                tmp.desc = "I";
                return convert(tmp, to, what);
            }
            fail("conversion", "no numeric conversion " + v.desc + " -> " +
                                   to + " (" + what + ")");
        }
        int dst = alloc(descWords(to));
        op12xStaged(it->second, dst, src, from, to);
        return dst;
    }
    Value converted(const Value& v, const std::string& to,
                    const std::string& what) {
        Value out;
        out.desc = to;
        out.reg = convert(v, to, what);
        return out;
    }

    // -- literals ---------------------------------------------------
    static std::string decodeJavaString(const std::string& raw) {
        // .t long text [[...]] written inside a code leaf arrives
        // as the raw token text (t_code_a keeps literalText as
        // written, kind "string"). Its content is raw (no escapes,
        // t_lexer lexLongString), so strip both bracket pairs and
        // return the content verbatim. Stripping one char per end
        // like a quoted literal turned [[p7g-probe]] into the DEX
        // constant "[p7g-probe]" (P7g device FAIL: every value
        // true, msg bracketed). A Java quoted literal starts with
        // '"' (char with '\''), never "[[", so this is unambiguous.
        if (raw.size() >= 4 && raw[0] == '[' && raw[1] == '[' &&
            raw[raw.size() - 2] == ']' && raw[raw.size() - 1] == ']')
            return raw.substr(2, raw.size() - 4);
        // raw includes the surrounding quotes (or char quotes).
        std::string out;
        size_t i = 1;
        size_t end = raw.size() >= 2 ? raw.size() - 1 : raw.size();
        while (i < end) {
            char c = raw[i++];
            if (c != '\\' || i >= end) { out += c; continue; }
            char e = raw[i++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    while (i < end && raw[i] == 'u') i++;
                    if (i + 4 <= end) {
                        unsigned cp = static_cast<unsigned>(
                            std::strtoul(raw.substr(i, 4).c_str(),
                                         nullptr, 16));
                        i += 4;
                        // Encode UTF-8 (surrogate pairs pass through
                        // as two units; const-string MUTF-8 encoding
                        // in dex_emit handles the pair form).
                        if (cp < 0x80) out += char(cp);
                        else if (cp < 0x800) {
                            out += char(0xc0 | (cp >> 6));
                            out += char(0x80 | (cp & 0x3f));
                        } else {
                            out += char(0xe0 | (cp >> 12));
                            out += char(0x80 | ((cp >> 6) & 0x3f));
                            out += char(0x80 | (cp & 0x3f));
                        }
                    }
                    break;
                }
                default:
                    if (e >= '0' && e <= '7') {
                        unsigned v = static_cast<unsigned>(e - '0');
                        for (int k = 0; k < 2 && i < end &&
                                        raw[i] >= '0' && raw[i] <= '7';
                             k++)
                            v = v * 8 + static_cast<unsigned>(raw[i++] - '0');
                        out += char(v);
                    } else out += e;
                    break;
            }
        }
        return out;
    }
    Value literal(const TJExpr& e) {
        const std::string& kind = e.literalKind;
        std::string text = e.literalText;
        if (kind == "null") {
            Value v = makeValue("Ljava/lang/Object;");
            constInt(v.reg, 0);
            v.isNull = true;
            return v;
        }
        if (kind == "bool") {
            Value v = makeValue("Z");
            constInt(v.reg, (text == "true") ? 1 : 0);
            return v;
        }
        if (kind == "string") {
            Value v = makeValue("Ljava/lang/String;");
            constString(v.reg, decodeJavaString(text));
            return v;
        }
        if (kind == "char") {
            std::string decoded = decodeJavaString(text);
            unsigned cp = 0;
            if (!decoded.empty()) {
                // First UTF-8 code point.
                unsigned char c0 = static_cast<unsigned char>(decoded[0]);
                if (c0 < 0x80) cp = c0;
                else if ((c0 & 0xe0) == 0xc0 && decoded.size() >= 2)
                    cp = ((c0 & 0x1f) << 6) |
                         (static_cast<unsigned char>(decoded[1]) & 0x3f);
                else if (decoded.size() >= 3)
                    cp = ((c0 & 0x0f) << 12) |
                         ((static_cast<unsigned char>(decoded[1]) & 0x3f)
                          << 6) |
                         (static_cast<unsigned char>(decoded[2]) & 0x3f);
            }
            Value v = makeValue("C");
            constInt(v.reg, static_cast<int32_t>(cp));
            return v;
        }
        // Numeric: strip underscores and suffixes.
        std::string t;
        for (char c : text) if (c != '_') t += c;
        if (kind == "float" || kind == "double") {
            bool isFloat = kind == "float";
            if (!t.empty() && (t.back() == 'f' || t.back() == 'F' ||
                               t.back() == 'd' || t.back() == 'D'))
                t.pop_back();
            double dv = std::strtod(t.c_str(), nullptr);
            if (isFloat) {
                float fv = static_cast<float>(dv);
                uint32_t bits;
                std::memcpy(&bits, &fv, 4);
                Value v = makeValue("F");
                constInt(v.reg, static_cast<int32_t>(bits));
                return v;
            }
            uint64_t bits;
            std::memcpy(&bits, &dv, 8);
            Value v = makeValue("D");
            constWide(v.reg, static_cast<int64_t>(bits));
            return v;
        }
        bool isLong = kind == "long";
        if (!t.empty() && (t.back() == 'l' || t.back() == 'L')) {
            isLong = true;
            t.pop_back();
        }
        int base = 10;
        size_t start = 0;
        if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
            base = 16; start = 2;
        } else if (t.size() > 2 && t[0] == '0' &&
                   (t[1] == 'b' || t[1] == 'B')) {
            base = 2; start = 2;
        } else if (t.size() > 1 && t[0] == '0') {
            base = 8;
        }
        uint64_t uv = std::strtoull(t.c_str() + start, nullptr, base);
        if (isLong || uv > 0xffffffffULL) {
            Value v = makeValue("J");
            constWide(v.reg, static_cast<int64_t>(uv));
            return v;
        }
        Value v = makeValue("I");
        constInt(v.reg, static_cast<int32_t>(static_cast<uint32_t>(uv)));
        return v;
    }

    // -- type resolution ---------------------------------------------
    // Inherited member type (JLS 8.5): a nested type of a
    // superclass/interface is visible unqualified in the subclass
    // (MeasureSpec inside a View subclass, ScaleType inside an
    // ImageView subclass, BaseSavedState, MarginLayoutParams).
    // Search the owner hierarchy, then enclosing-instance
    // hierarchies; nearest declaration wins.
    std::string inheritedNestedType(const std::string& name) {
        if (name.find('.') != std::string::npos ||
            name.find('#') != std::string::npos)
            return "";
        std::vector<std::string> roots;
        if (!ctx.ownerBinary.empty()) roots.push_back(ctx.ownerBinary);
        for (const std::string& outer : ctx.outerChain)
            roots.push_back(outer);
        if (!ctx.outerBinary.empty()) roots.push_back(ctx.outerBinary);
        for (const std::string& root : roots) {
            auto hier = hierarchy(root);
            for (const std::string& anc : *hier) {
                if (anc == root) continue;
                std::string cand = anc + "$" + name;
                if (viewOf(cand)->found) return cand;
            }
        }
        return "";
    }
    std::string resolveTypeName(const std::string& name) {
        if (auto* memoHit = memo->resolveCache.find(name))
            return *memoHit;
        std::string resolved = resolveTypeNameUncached(name);
        memo->resolveCache.emplace(name, resolved);
        return resolved;
    }
    std::string resolveTypeNameUncached(const std::string& name) {
        auto lit = localTypes.find(name);
        if (lit != localTypes.end()) return lit->second;
        auto nit = ctx.nestedTypesOrEmpty().find(name);
        if (nit != ctx.nestedTypesOrEmpty().end()) return nit->second;
        auto tit = ctx.tClassBinary->find(name);
        if (tit != ctx.tClassBinary->end()) return tit->second;
        std::string err;
        std::string binary =
            resolveJavaBinary(name, ctx.imports, *ctx.table, err);
        if (!binary.empty()) return binary;
        binary = inheritedNestedType(name);
        if (!binary.empty()) return binary;
        fail("unresolved-type", err);
    }
    static void typeDescKey(const TJTypeRef& type,
                            std::string& key) {
        key += type.name;
        if (!type.genericArgs.empty() ||
            !type.wildcardBound.empty()) {
            key += '<';
            key += type.wildcardBound;
            for (const TJTypeRef& arg : type.genericArgs) {
                key += ',';
                typeDescKey(arg, key);
            }
            key += '>';
        }
        key += '[';
        key += static_cast<char>('0' + type.arrayDims);
        key += ']';
    }
    std::string typeDescOf(const TJTypeRef& type) {
        std::string key;
        typeDescKey(type, key);
        if (auto* memoHit = memo->typeDescCache.find(key))
            return *memoHit;
        std::string desc = typeDescOfUncached(type);
        memo->typeDescCache.emplace(key, desc);
        return desc;
    }
    std::string typeDescOfUncached(const TJTypeRef& type) {
        auto lit = localTypes.find(type.name);
        if (lit != localTypes.end())
            return std::string(
                       static_cast<size_t>(type.arrayDims), '[') +
                   classDesc(lit->second);
        std::string err;
        std::string desc = javaTypeDescriptor(type, ctx.imports,
                                              *ctx.table,
                                              *ctx.tClassBinary, err,
                                              ctx.nestedTypesOrEmpty());
        if (!desc.empty()) return desc;
        std::string inherited = inheritedNestedType(type.name);
        if (!inherited.empty())
            return std::string(
                       static_cast<size_t>(type.arrayDims), '[') +
                   classDesc(inherited);
        fail("unresolved-type", err);
    }
    bool tryResolveTypeName(const std::string& name,
                            std::string& binary) {
        if (auto* memoHit = memo->tryResolveCache.find(name)) {
            binary = memoHit->second;
            return memoHit->first;
        }
        bool ok = tryResolveTypeNameUncached(name, binary);
        memo->tryResolveCache.emplace(
            name, std::make_pair(ok, binary));
        return ok;
    }
    bool tryResolveTypeNameUncached(const std::string& name, std::string& binary) {
        auto lit = localTypes.find(name);
        if (lit != localTypes.end()) {
            binary = lit->second;
            return true;
        }
        auto nit = ctx.nestedTypesOrEmpty().find(name);
        if (nit != ctx.nestedTypesOrEmpty().end()) {
            binary = nit->second;
            return true;
        }
        // Outer.Inner with a .t/nested head.
        size_t dot = name.find('.');
        if (dot != std::string::npos) {
            std::string head = name.substr(0, dot);
            std::string rest = name.substr(dot + 1);
            for (auto& c : rest) if (c == '.') c = '$';
            auto hit = ctx.tClassBinary->find(head);
            auto nhit = ctx.nestedTypesOrEmpty().find(head);
            std::string cand;
            if (hit != ctx.tClassBinary->end())
                cand = hit->second + "$" + rest;
            else if (nhit != ctx.nestedTypesOrEmpty().end())
                cand = nhit->second + "$" + rest;
            if (!cand.empty() && viewOf(cand)->found) {
                binary = cand;
                return true;
            }
        }
        auto tit = ctx.tClassBinary->find(name);
        if (tit != ctx.tClassBinary->end()) {
            binary = tit->second;
            return true;
        }
        std::string err;
        binary = resolveJavaBinary(name, ctx.imports, *ctx.table, err);
        if (!binary.empty()) return true;
        binary = inheritedNestedType(name);
        if (!binary.empty()) return true;
        // Inherited member type: WebView.LayoutParams resolves to
        // ViewGroup$LayoutParams through the superclass chain
        // (javac member-type inheritance).
        if (dot != std::string::npos) {
            std::string head = name.substr(0, dot);
            std::string rest = name.substr(dot + 1);
            for (auto& c : rest) if (c == '.') c = '$';
            std::string headBinary;
            if (tryResolveTypeName(head, headBinary)) {
                std::string cur = headBinary;
                for (int depth = 0; depth < 64 && !cur.empty();
                     depth++) {
                    std::string cand = cur + "$" + rest;
                    if (viewOf(cand)->found) {
                        binary = cand;
                        return true;
                    }
                    auto view = viewOf(cur);
                    if (!view->found) break;
                    cur = view->superBinary;
                }
            }
        }
        return false;
    }

    // -- member invocation -------------------------------------------
    // Choose the best overload among candidates for argument values.
    // JLS 15.12.2.5 most-specific: descriptor a is more specific
    // than b when every parameter of a converts to the matching
    // parameter of b by subtyping (reference) or widening
    // (primitive), and at least one differs. Equal-cost overloads
    // that are incomparable stay ambiguous; a strictly more
    // specific one wins (startUpdate(ViewGroup) over
    // startUpdate(View) for a ViewGroup argument,
    // setAdapter(ListAdapter) over setAdapter(Adapter)).
    bool moreSpecificDesc(const std::string& a,
                          const std::string& b) {
        MethodSig sa = parseMethodDesc(a);
        MethodSig sb = parseMethodDesc(b);
        if (sa.params.size() != sb.params.size()) return false;
        auto primRank = [](const std::string& d) {
            if (d == "B") return 1;
            if (d == "S" || d == "C") return 2;
            if (d == "I") return 3;
            if (d == "J") return 4;
            if (d == "F") return 5;
            if (d == "D") return 6;
            return 0;
        };
        bool strict = false;
        for (size_t i = 0; i < sa.params.size(); i++) {
            const std::string& pa = sa.params[i];
            const std::string& pb = sb.params[i];
            if (pa == pb) continue;
            strict = true;
            if (isRefDesc(pa) && isRefDesc(pb)) {
                if (!isSubtypeDesc(pa, pb)) return false;
            } else if (primRank(pa) && primRank(pb)) {
                if (primRank(pa) > primRank(pb)) return false;
                // char is not a subtype of short and vice versa.
                if ((pa == "C") != (pb == "C") &&
                    primRank(pa) == primRank(pb))
                    return false;
            } else {
                return false;
            }
        }
        return strict;
    }
    MemberInfo pickOverload(const std::vector<MemberInfo>& candidates,
                            const std::vector<Value>& args,
                            const std::string& what,
                            bool allowVarargs, bool& usedVarargs) {
        usedVarargs = false;
        int bestCost = -1;
        const MemberInfo* best = nullptr;
        bool ambiguous = false;
        for (const MemberInfo& cand : candidates) {
            MethodSig sig = parseMethodDesc(cand.descriptor);
            bool varargs = allowVarargs && cand.isVarargs &&
                           !sig.params.empty() &&
                           !sig.params.back().empty() &&
                           sig.params.back()[0] == '[';
            size_t fixed = varargs ? sig.params.size() - 1
                                   : sig.params.size();
            if (varargs) {
                if (args.size() < fixed) continue;
                // Exact-array form also matches below via fixed+1.
            } else if (args.size() != sig.params.size()) {
                continue;
            }
            int cost = 0;
            bool ok = true;
            for (size_t i = 0; i < args.size(); i++) {
                std::string target;
                if (i < fixed) target = sig.params[i];
                else if (varargs && args.size() == sig.params.size() &&
                         i == fixed &&
                         conversionCost(args[i], sig.params[i]) >= 0)
                    target = sig.params[i];  // pass array directly
                else if (varargs)
                    target = sig.params.back().substr(1);
                else { ok = false; break; }
                int c = conversionCost(args[i], target);
                if (c < 0) { ok = false; break; }
                cost += c;
            }
            if (!ok) continue;
            auto take = [&]() {
                bestCost = cost;
                best = &cand;
                ambiguous = false;
                usedVarargs = varargs &&
                              !(args.size() == sig.params.size() &&
                                conversionCost(args.back(),
                                               sig.params.back()) >= 0);
            };
            if (bestCost < 0 || cost < bestCost) {
                take();
            } else if (cost == bestCost && best &&
                       cand.descriptor != best->descriptor) {
                if (moreSpecificDesc(cand.descriptor,
                                     best->descriptor))
                    take();
                else if (!moreSpecificDesc(best->descriptor,
                                           cand.descriptor))
                    ambiguous = true;
            }
        }
        if (!best)
            fail("unresolved-method",
                 "no applicable method " + what + " for " +
                     std::to_string(args.size()) + " argument(s)");
        if (ambiguous) {
            std::string detail = "ambiguous overloads for " + what + ":";
            for (const MemberInfo& cand : candidates)
                detail += " " + cand.owner + "." + cand.name +
                          cand.descriptor;
            fail("ambiguous-overload", detail);
        }
        return *best;
    }
    // -- nest private access (P7d device round 2) -----------------
    // DEX has no nestmates: NestHost/NestMembers are Java 11
    // class-file attributes with no DEX equivalent, and ART
    // rejects a direct iget/iput/invoke of another class's
    // private member with IllegalAccessError even between
    // nestmates (device: anonymous $1 reading the outer peer's
    // private total). javac<=10 and D8 nest desugaring rewrite
    // such accesses through a synthetic accessor on the
    // declaring class; do the same. The accessor is public
    // static synthetic (not javac's package-private) because a
    // generated caller class is not guaranteed to share the
    // owner's package. A private member of a class outside the
    // nest (external Java class, another peer, a superclass
    // peer) has no declaring class we can inject an accessor
    // into and is not Java-accessible either: fail by category
    // instead of emitting an instruction ART will reject.
    std::string currentBinary() const {
        if (ctx.ownerIsProxy) {
            auto it = ctx.holderByTargetOrEmpty().find(ctx.ownerBinary);
            if (it != ctx.holderByTargetOrEmpty().end()) return it->second;
        }
        return ctx.ownerBinary;
    }
    static std::string nestPrefix(const std::string& binary) {
        size_t dollar = binary.find('$');
        return dollar == std::string::npos
                   ? binary
                   : binary.substr(0, dollar);
    }
    std::string nestRootBinary() const {
        if (!ctx.nestRoot.empty()) return ctx.nestRoot;
        return nestPrefix(currentBinary());
    }
    bool sameNest(const std::string& owner) const {
        std::string root = nestRootBinary();
        if (owner == root) return true;
        if (owner.rfind(root + "$", 0) == 0) return true;
        auto it = generatedNestRoots.find(owner);
        return it != generatedNestRoots.end() && it->second == root;
    }
    bool privateCrossClass(const MemberInfo& member) const {
        return (member.access & 0x0002) &&
               member.owner != currentBinary();
    }
    [[noreturn]] void failPrivateAccess(const MemberInfo& member) {
        fail("private-access",
             "private member " + member.owner + "." + member.name +
                 member.descriptor + " is not accessible from " +
                 currentBinary() +
                 " (not nestmates; DEX has no nestmate access)");
    }
    // Deterministic accessor name for a target: the same
    // private member reached from several bodies (member pass,
    // leaf pass) must request the identical accessor so the
    // injection pass deduplicates it.
    std::string accessorName(const std::string& kind,
                             const MemberInfo& member,
                             const std::string& accessorDesc) {
        std::string key = kind + "|" + member.owner + "|" +
                          member.name + "|" + member.descriptor +
                          (member.isStatic ? "|S" : "|I");
        uint32_t hash = 2166136261u;
        for (char c : key) {
            hash ^= static_cast<uint8_t>(c);
            hash *= 16777619u;
        }
        const char* digits = "0123456789abcdef";
        std::string base = "access$";
        for (int i = 7; i >= 0; i--)
            base += digits[(hash >> (i * 4)) & 0xf];
        std::string name = base;
        for (int suffix = 1;; suffix++) {
            bool clash = false;
            auto ownerView = viewOf(member.owner);
            for (const MemberInfo& m : ownerView->members)
                if (m.name == name &&
                    m.descriptor == accessorDesc)
                    clash = true;
            for (const TjAccessor& a : accessorRequests)
                if (a.owner == member.owner &&
                    a.method.name == name &&
                    a.method.descriptor == accessorDesc &&
                    a.kind != kind)
                    clash = true;
            if (!clash) return name;
            name = base + "$" + std::to_string(suffix);
        }
    }
    // Build the accessor method body. Register layout is the
    // javac shape: scratch (result/object) below the ins.
    DexMethod buildAccessor(const std::string& kind,
                            const MemberInfo& member,
                            const std::string& name,
                            const std::string& accessorDesc) {
        DexMethod m;
        m.name = name;
        m.descriptor = accessorDesc;
        auto fixup = [&](DexRefFixup::Kind fk,
                         const std::string& owner,
                         const std::string& fname,
                         const std::string& fdesc) {
            DexRefFixup f;
            f.kind = fk;
            f.codeUnitOffset =
                static_cast<uint32_t>(m.code.size());
            f.owner = owner;
            f.name = fname;
            f.descriptor = fdesc;
            m.fixups.push_back(f);
            m.code.push_back(0);  // index operand placeholder
        };
        auto returnOp = [](const std::string& desc) -> uint16_t {
            if (desc == "V") return 0x000e;
            if (isWideDesc(desc)) return 0x0010;
            if (isRefDesc(desc)) return 0x0011;
            return 0x000f;
        };
        if (kind == "synthetic-ctor") {
            m.accessFlags = 0x0001 | 0x1000 | 0x10000;
            MethodSig sig = parseMethodDesc(member.descriptor);
            int words = 1;
            for (const std::string& pd : sig.params)
                words += descWords(pd);
            MethodSig accSig = parseMethodDesc(accessorDesc);
            int ins = 1;
            for (const std::string& pd : accSig.params)
                ins += descWords(pd);
            m.registersSize = static_cast<uint16_t>(ins);
            m.insSize = static_cast<uint16_t>(ins);
            m.outsSize = static_cast<uint16_t>(words);
            m.code.push_back(
                static_cast<uint16_t>(0x76 | (words << 8)));
            fixup(DexRefFixup::Kind::Method,
                  classDesc(member.owner), "<init>",
                  member.descriptor);
            m.code.push_back(0);
            m.code.push_back(0x000e);
            return m;
        }
        m.accessFlags = 0x0001 | 0x0008 | 0x1000;
        if (kind == "field-get" || kind == "field-put") {
            int words = descWords(member.descriptor);
            int variant = fieldVariant(member.descriptor);
            if (kind == "field-get") {
                int objReg = member.isStatic ? -1 : words;
                m.registersSize =
                    static_cast<uint16_t>(words +
                                          (member.isStatic ? 0 : 1));
                m.insSize = member.isStatic ? 0 : 1;
                uint8_t op = static_cast<uint8_t>(
                    (member.isStatic ? 0x60 : 0x52) + variant);
                m.code.push_back(static_cast<uint16_t>(
                    op | (member.isStatic ? 0 : (objReg << 12))));
                fixup(DexRefFixup::Kind::Field,
                      classDesc(member.owner), member.name,
                      member.descriptor);
                m.code.push_back(returnOp(member.descriptor));
            } else {
                int valueReg = member.isStatic ? 0 : 1;
                m.registersSize =
                    static_cast<uint16_t>(words +
                                          (member.isStatic ? 0 : 1));
                m.insSize = m.registersSize;
                uint8_t op = static_cast<uint8_t>(
                    (member.isStatic ? 0x67 : 0x59) + variant);
                m.code.push_back(static_cast<uint16_t>(
                    op | (valueReg << 8)));
                fixup(DexRefFixup::Kind::Field,
                      classDesc(member.owner), member.name,
                      member.descriptor);
                m.code.push_back(0x000e);
            }
            return m;
        }
        if (kind == "ctor-factory") {
            MethodSig sig = parseMethodDesc(member.descriptor);
            int paramWords = 0;
            for (const std::string& pd : sig.params)
                paramWords += descWords(pd);
            int blockWords = 1 + paramWords;
            m.registersSize =
                static_cast<uint16_t>(blockWords + paramWords);
            m.insSize = static_cast<uint16_t>(paramWords);
            m.outsSize = static_cast<uint16_t>(blockWords);
            m.code.push_back(0x0022);  // new-instance v0
            fixup(DexRefFixup::Kind::Type, "", "",
                  classDesc(member.owner));
            int at = 1;
            for (const std::string& pd : sig.params) {
                uint8_t op = isWideDesc(pd) ? 0x05
                             : isRefDesc(pd) ? 0x08
                                             : 0x02;
                m.code.push_back(
                    static_cast<uint16_t>(op | (at << 8)));
                m.code.push_back(
                    static_cast<uint16_t>(blockWords + at - 1));
                at += descWords(pd);
            }
            // invoke-direct/range: arg count in bits 8-15,
            // first register in the third code unit.
            m.code.push_back(
                static_cast<uint16_t>(0x76 | (blockWords << 8)));
            fixup(DexRefFixup::Kind::Method,
                  classDesc(member.owner), "<init>",
                  member.descriptor);
            m.code.push_back(0);
            m.code.push_back(0x0011);  // return-object v0
            return m;
        }
        // method: forward to the private method on its owner.
        MethodSig sig = parseMethodDesc(member.descriptor);
        int insWords = member.isStatic ? 0 : 1;
        for (const std::string& pd : sig.params)
            insWords += descWords(pd);
        int retWords =
            sig.ret == "V" ? 0 : descWords(sig.ret);
        m.registersSize =
            static_cast<uint16_t>(insWords + retWords);
        m.insSize = static_cast<uint16_t>(insWords);
        m.outsSize = static_cast<uint16_t>(insWords);
        uint8_t op = member.isStatic ? 0x77 : 0x76;
        // invoke-*/range (0x76/0x77): arg count in bits 8-15,
        // first register (retWords scratch, then ins) third unit.
        m.code.push_back(
            static_cast<uint16_t>(op | (insWords << 8)));
        fixup(DexRefFixup::Kind::Method, classDesc(member.owner),
              member.name, member.descriptor);
        m.code.push_back(static_cast<uint16_t>(retWords));
        if (sig.ret != "V") {
            uint8_t mr = isWideDesc(sig.ret) ? 0x0b
                         : isRefDesc(sig.ret) ? 0x0c
                                              : 0x0a;
            m.code.push_back(mr);
        }
        m.code.push_back(returnOp(sig.ret));
        return m;
    }
    // Register (or reuse) the accessor for one private nestmate
    // access site and return it as an invocable member. Counts
    // the site even when the accessor already exists.
    MemberInfo requestAccessor(const std::string& kind,
                               const MemberInfo& member,
                               const std::string& accessorDesc) {
        nestAccessSites[kind]++;
        std::string name = kind == "synthetic-ctor"
                               ? "<init>"
                               : accessorName(kind, member,
                                              accessorDesc);
        for (const TjAccessor& a : accessorRequests)
            if (a.owner == member.owner &&
                a.method.name == name &&
                a.method.descriptor == accessorDesc) {
                MemberInfo out;
                out.owner = member.owner;
                out.name = name;
                out.descriptor = accessorDesc;
                out.access = a.method.accessFlags;
                out.isStatic = kind != "synthetic-ctor";
                return out;
            }
        TjAccessor accessor;
        accessor.owner = member.owner;
        accessor.kind = kind;
        accessor.method =
            buildAccessor(kind, member, name, accessorDesc);
        accessorRequests.push_back(accessor);
        MemberInfo out;
        out.owner = member.owner;
        out.name = name;
        out.descriptor = accessorDesc;
        out.access = accessor.method.accessFlags;
        out.isStatic = kind != "synthetic-ctor";
        return out;
    }
    // Constructor delegation call (this(...)/super(...),
    // explicit or implicit). A private super-constructor of a
    // nestmate class cannot be invoke-direct'ed from the
    // subclass (no nestmate access in DEX); javac's shape is a
    // synthetic constructor on the superclass with a trailing
    // dummy parameter, delegating to the private constructor.
    Value emitDelegation(const MemberInfo& ctor,
                         const std::vector<Value>& argsIn,
                         bool usedVarargs) {
        if (!privateCrossClass(ctor))
            return emitInvoke(ctor, thisReg, thisDesc, argsIn,
                              usedVarargs, 0x70);
        if (!sameNest(ctor.owner)) failPrivateAccess(ctor);
        std::vector<Value> args = argsIn;
        if (usedVarargs) {
            // Materialize the varargs array first: the dummy
            // parameter trails it, so the synthetic constructor
            // itself is not varargs.
            MethodSig vsig = parseMethodDesc(ctor.descriptor);
            std::string arrayDesc = vsig.params.back();
            std::string elemDesc = arrayDesc.substr(1);
            size_t fixed = vsig.params.size() - 1;
            int count = static_cast<int>(args.size() - fixed);
            int sizeReg = alloc(1);
            constInt(sizeReg, count);
            int arrayReg = alloc(1);
            emitNewArray(arrayReg, sizeReg, arrayDesc);
            for (int i = 0; i < count; i++) {
                int idxReg = alloc(1);
                constInt(idxReg, i);
                int valReg = convert(args[fixed + i], elemDesc,
                                     "constructor vararg");
                emitArrayStore(arrayReg, idxReg, valReg, elemDesc);
            }
            args.resize(fixed);
            Value array;
            array.reg = arrayReg;
            array.desc = arrayDesc;
            args.push_back(array);
        }
        MethodSig sig = parseMethodDesc(ctor.descriptor);
        std::string accessorDesc;
        int dummies = 0;
        for (int k = 1;; k++) {
            accessorDesc = "(";
            for (const std::string& pd : sig.params)
                accessorDesc += pd;
            for (int i = 0; i < k; i++)
                accessorDesc += "Ljava/lang/Object;";
            accessorDesc += ")V";
            bool clash = false;
            auto ctorView = viewOf(ctor.owner);
            for (const MemberInfo& m : ctorView->members)
                if (m.name == "<init>" &&
                    m.descriptor == accessorDesc)
                    clash = true;
            if (!clash) {
                dummies = k;
                break;
            }
        }
        MemberInfo accessor = requestAccessor(
            "synthetic-ctor", ctor, accessorDesc);
        for (int i = 0; i < dummies; i++) {
            Value nullValue = makeValue("Ljava/lang/Object;");
            constInt(nullValue.reg, 0);
            args.push_back(nullValue);
        }
        return emitInvoke(accessor, thisReg, thisDesc, args,
                          false, 0x70);
    }
    std::string fieldAccessorDesc(const std::string& kind,
                                  const MemberInfo& field) {
        std::string desc = "(";
        if (!field.isStatic) desc += classDesc(field.owner);
        if (kind == "field-put") desc += field.descriptor;
        desc += ")";
        desc += kind == "field-get" ? field.descriptor : "V";
        return desc;
    }
    // Emit an invoke of `member` on receiver value (reg -1 = static)
    // with already-compiled argument values; returns result value
    // (desc V with reg -1 for void).
    Value emitInvoke(const MemberInfo& member, int receiverReg,
                     const std::string& receiverDesc,
                     const std::vector<Value>& args, bool usedVarargs,
                     uint8_t forceOp = 0,
                     const std::string& receiverElem = "") {
        // Private method of another class: ART has no nestmate
        // access, so route through a synthetic accessor on the
        // declaring class (same nest only). Constructors are
        // transformed by their call sites (new -> factory
        // accessor, super(...) -> synthetic constructor); a
        // private <init> reaching here is an unhandled shape
        // and must not emit an illegal invoke-direct.
        if (privateCrossClass(member)) {
            if (member.name == "<init>" || !sameNest(member.owner))
                failPrivateAccess(member);
            MethodSig msig = parseMethodDesc(member.descriptor);
            std::string accessorDesc = "(";
            if (!member.isStatic)
                accessorDesc += classDesc(member.owner);
            for (const std::string& pd : msig.params)
                accessorDesc += pd;
            accessorDesc += ")" + msig.ret;
            MemberInfo accessor =
                requestAccessor("method", member, accessorDesc);
            std::vector<Value> accessorArgs;
            if (!member.isStatic) {
                Value receiver;
                receiver.reg = receiverReg;
                receiver.desc = receiverDesc.empty()
                                    ? classDesc(member.owner)
                                    : receiverDesc;
                accessorArgs.push_back(receiver);
            }
            for (const Value& arg : args)
                accessorArgs.push_back(arg);
            return emitInvoke(accessor, -1, "", accessorArgs,
                              usedVarargs);
        }
        MethodSig sig = parseMethodDesc(member.descriptor);
        // Argument block: contiguous words.
        int words = (receiverReg >= 0 ? 1 : 0);
        for (const std::string& p : sig.params) words += descWords(p);
        int block = alloc(words > 0 ? words : 1);
        int at = block;
        std::vector<int> regs;
        if (receiverReg >= 0) {
            moveReg(at, receiverReg, receiverDesc);
            regs.push_back(at);
            at += 1;
        }
        size_t fixed = usedVarargs ? sig.params.size() - 1
                                   : sig.params.size();
        // Generic Signature inference for the type variable T:
        // receiver element (Stream<String>.filter), an array
        // argument ([TT; vs String[] in Arrays.stream), a plain
        // TT; argument, or a container argument's element.
        // Feeds the result element type and lambda parameter
        // type below; absent signature = erasure stands.
        SigParts sigParts = parseSignature(member.signature);
        std::string inferredT;
        if (member.signature.find("TT;") != std::string::npos) {
            if (isRefDesc(receiverElem)) inferredT = receiverElem;
            for (size_t i = 0;
                 inferredT.empty() && i < sigParts.params.size() &&
                 i < args.size();
                 i++) {
                const std::string& paramSig = sigParts.params[i];
                if (paramSig == "[TT;" &&
                    args[i].desc.size() > 1 &&
                    args[i].desc[0] == '[' &&
                    isRefDesc(args[i].desc.substr(1)))
                    inferredT = args[i].desc.substr(1);
                else if (paramSig == "TT;" &&
                         isRefDesc(args[i].desc))
                    inferredT = args[i].desc;
                else if (paramSig.find("<TT;>") !=
                             std::string::npos &&
                         isRefDesc(args[i].genericElem))
                    inferredT = args[i].genericElem;
            }
        }
        for (size_t i = 0; i < fixed && i < args.size(); i++) {
            Value arg = args[i];
            if (arg.lambdaExpr && !inferredT.empty() &&
                i < sigParts.params.size() &&
                (sigParts.params[i].find("<-TT;") !=
                     std::string::npos ||
                 sigParts.params[i].find("<TT;") !=
                     std::string::npos ||
                 sigParts.params[i].find("<+TT;") !=
                     std::string::npos))
                arg.lambdaParamDesc = inferredT;
            int convertedReg = convert(arg, sig.params[i],
                                       member.name + " argument");
            moveReg(at, convertedReg, sig.params[i]);
            regs.push_back(at);
            if (descWords(sig.params[i]) == 2) regs.push_back(at + 1);
            at += descWords(sig.params[i]);
        }
        if (usedVarargs) {
            std::string arrayDesc = sig.params.back();
            std::string elemDesc = arrayDesc.substr(1);
            int count = static_cast<int>(args.size() - fixed);
            int sizeReg = alloc(1);
            constInt(sizeReg, count);
            int arrayReg = alloc(1);
            // new-array 22c: A dest, B size, type index.
            emitNewArray(arrayReg, sizeReg, arrayDesc);
            for (int i = 0; i < count; i++) {
                int idxReg = alloc(1);
                constInt(idxReg, i);
                int valReg = convert(args[fixed + i], elemDesc,
                                     member.name + " vararg");
                emitArrayStore(arrayReg, idxReg, valReg, elemDesc);
            }
            moveReg(at, arrayReg, arrayDesc);
            regs.push_back(at);
            at += 1;
        }
        uint8_t op = forceOp;
        if (op == 0) {
            if (member.isStatic) op = 0x71;               // invoke-static
            else if (member.name == "<init>" ||
                     (member.access & 0x0002)) op = 0x70; // direct
            else {
                op = viewOf(member.owner)->isInterface ? 0x72
                                                       : 0x6e;
            }
        }
        // Fixup owner: receiver static type for virtual/interface
        // (resolution walks up), declaring class otherwise.
        std::string ownerDesc = classDesc(member.owner);
        if ((op == 0x6e || op == 0x72) && !receiverDesc.empty() &&
            receiverDesc[0] == 'L')
            ownerDesc = receiverDesc;
        invoke(op, ownerDesc, member.name, member.descriptor, regs);
        Value result;
        result.desc = sig.ret;
        if (sig.ret != "V") {
            result.reg = alloc(descWords(sig.ret));
            uint8_t mr = isWideDesc(sig.ret) ? 0x0b
                         : isRefDesc(sig.ret) ? 0x0c
                                              : 0x0a;
            op11x(mr, result.reg);
        }
        // Generic erasure restoration: a container receiver with
        // a known element type (ArrayList<ItemInfo>) returns
        // Object from get()/next()/... in the erased descriptor;
        // javac emits a checkcast to the element type, and
        // member access on the result resolves against it.
        if (!receiverElem.empty() &&
            sig.ret == "Ljava/lang/Object;") {
            static const std::set<std::string> elemReturns = {
                "get", "next", "remove", "peek", "poll", "element",
                "getFirst", "getLast", "firstElement",
                "lastElement", "pop", "first", "last", "getValue"};
            if (elemReturns.count(member.name)) {
                if (isRefDesc(receiverElem) && result.reg <= 255) {
                    unit(static_cast<uint16_t>(
                        0x1f | (result.reg << 8)));  // check-cast
                    fixup(DexRefFixup::Kind::Type, "", "",
                          receiverElem);
                }
                result.desc = receiverElem;
            }
        }
        if (!receiverElem.empty() &&
            (member.name == "iterator" ||
             member.name == "listIterator" ||
             member.name == "descendingIterator"))
            result.genericElem = receiverElem;
        if (!inferredT.empty() &&
            sigParts.ret.find("<TT;>") != std::string::npos)
            result.genericElem = inferredT;
        return result;
    }
    // new-array 22c: dest/size are nibbles; stage when high.
    void emitNewArray(int arrayReg, int sizeReg,
                      const std::string& arrayDesc) {
        int dst = arrayReg, size = sizeReg;
        if (dst > 15 || size > 15) {
            moveReg(0, size, "I");
            size = 0;
            dst = 2;
        }
        unit(static_cast<uint16_t>(0x23 | (dst << 8) | (size << 12)));
        fixup(DexRefFixup::Kind::Type, "", "", arrayDesc);
        if (dst != arrayReg) moveReg(arrayReg, dst, arrayDesc);
    }
    void emitArrayStore(int arrayReg, int idxReg, int valReg,
                        const std::string& elemDesc) {
        uint8_t op = 0x4b;  // aput
        if (isWideDesc(elemDesc)) op = 0x4c;
        else if (isRefDesc(elemDesc)) op = 0x4d;
        else if (elemDesc == "Z") op = 0x4e;
        else if (elemDesc == "B") op = 0x4f;
        else if (elemDesc == "C") op = 0x50;
        else if (elemDesc == "S") op = 0x51;
        op23x(op, valReg, arrayReg, idxReg);
    }
    Value emitArrayLoad(int arrayReg, int idxReg,
                        const std::string& elemDesc) {
        uint8_t op = 0x44;  // aget
        if (isWideDesc(elemDesc)) op = 0x45;
        else if (isRefDesc(elemDesc)) op = 0x46;
        else if (elemDesc == "Z") op = 0x47;
        else if (elemDesc == "B") op = 0x48;
        else if (elemDesc == "C") op = 0x49;
        else if (elemDesc == "S") op = 0x4a;
        Value v = makeValue(elemDesc);
        op23x(op, v.reg, arrayReg, idxReg);
        return v;
    }
    // Field read/write opcode variant by descriptor.
    static int fieldVariant(const std::string& desc) {
        if (isWideDesc(desc)) return 1;
        if (isRefDesc(desc)) return 2;
        if (desc == "Z") return 3;
        if (desc == "B") return 4;
        if (desc == "C") return 5;
        if (desc == "S") return 6;
        return 0;
    }
    Value emitFieldRead(const MemberInfo& field, int objectReg) {
        // Private field of a nestmate class: synthetic accessor
        // (see emitInvoke). Same-class reads stay direct iget.
        if (privateCrossClass(field)) {
            if (!sameNest(field.owner)) failPrivateAccess(field);
            MemberInfo accessor = requestAccessor(
                "field-get", field,
                fieldAccessorDesc("field-get", field));
            std::vector<Value> accessorArgs;
            if (!field.isStatic) {
                Value object;
                object.reg = objectReg;
                object.desc = classDesc(field.owner);
                accessorArgs.push_back(object);
            }
            Value v = emitInvoke(accessor, -1, "", accessorArgs,
                                 false);
            v.genericElem = field.genericElem;
            return v;
        }
        Value v = makeValue(field.descriptor);
        v.genericElem = field.genericElem;
        uint8_t base = field.isStatic ? 0x60 : 0x52;  // sget / iget
        int valueReg = v.reg, objReg = objectReg;
        // iget/iput are 22c: both registers are nibbles. Stage
        // through scratch v0 (object) / v2 (value) when high.
        if (!field.isStatic && (valueReg > 15 || objReg > 15)) {
            moveReg(0, objReg, "Ljava/lang/Object;");
            objReg = 0;
            valueReg = 2;
        }
        fieldAccess(static_cast<uint8_t>(base + fieldVariant(field.descriptor)),
                    valueReg, objReg, classDesc(field.owner), field.name,
                    field.descriptor, field.isStatic);
        if (valueReg != v.reg) moveReg(v.reg, valueReg, field.descriptor);
        return v;
    }
    void emitFieldWrite(const MemberInfo& field, int objectReg,
                        const Value& value) {
        if (privateCrossClass(field)) {
            if (!sameNest(field.owner)) failPrivateAccess(field);
            MemberInfo accessor = requestAccessor(
                "field-put", field,
                fieldAccessorDesc("field-put", field));
            std::vector<Value> accessorArgs;
            if (!field.isStatic) {
                Value object;
                object.reg = objectReg;
                object.desc = classDesc(field.owner);
                accessorArgs.push_back(object);
            }
            accessorArgs.push_back(value);
            (void)emitInvoke(accessor, -1, "", accessorArgs,
                             false);
            return;
        }
        int convertedReg = convert(value, field.descriptor,
                                   field.name + " assignment");
        uint8_t base = field.isStatic ? 0x67 : 0x59;  // sput / iput
        int valueReg = convertedReg, objReg = objectReg;
        if (!field.isStatic && (valueReg > 15 || objReg > 15)) {
            moveReg(0, objReg, "Ljava/lang/Object;");
            objReg = 0;
            moveReg(2, valueReg, field.descriptor);
            valueReg = 2;
        }
        fieldAccess(static_cast<uint8_t>(base + fieldVariant(field.descriptor)),
                    valueReg, objReg, classDesc(field.owner),
                    field.name, field.descriptor, field.isStatic);
    }

    // -- P7d inner classes: anonymous, lambda, nested -------------
    // Generated classes are complete DexClass definitions with
    // deterministic names (anonSeed + "$" + counter for anonymous
    // and lambda classes, Outer$Inner for nested types), synthetic
    // this$0/val$ capture fields in the javac shape, and real DEX
    // bodies lowered by the same compiler recursively. A body
    // that fails to lower fails its enclosing leaf/member by
    // category (strict) or is declared native/abstract with the
    // failure counted (nested class members), never silently
    // dropped.
    static uint32_t accessOfModifiers(
            const std::vector<std::string>& modifiers,
            uint32_t defaultAccess) {
        uint32_t access = defaultAccess;
        bool sawVisibility = false;
        for (const std::string& mod : modifiers) {
            if (mod == "public") { access = (access & ~0x0007u) | 0x0001; sawVisibility = true; }
            else if (mod == "private") { access = (access & ~0x0007u) | 0x0002; sawVisibility = true; }
            else if (mod == "protected") { access = (access & ~0x0007u) | 0x0004; sawVisibility = true; }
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
        (void)sawVisibility;
        return access;
    }
    static bool hasModifier(const TJMemberDecl& m, const char* word) {
        for (const std::string& mod : m.modifiers)
            if (mod == word) return true;
        return false;
    }
    std::string typeDescIn(const TjLeafContext& c,
                           const TJTypeRef& type) {
        std::string err;
        std::string desc = javaTypeDescriptor(
            type, c.imports, *ctx.table, *c.tClassBinary, err,
            c.nestedTypesOrEmpty());
        if (!desc.empty()) return desc;
        // Inherited member type of the class being built, or of
        // an enclosing class (MarginLayoutParams inside a nested
        // interface of a ViewGroup subclass).
        if (type.name.find('.') == std::string::npos &&
            type.name.find('#') == std::string::npos) {
            std::vector<std::string> roots;
            if (!c.ownerBinary.empty()) roots.push_back(c.ownerBinary);
            for (const std::string& outer : c.outerChain)
                roots.push_back(outer);
            if (!c.outerBinary.empty())
                roots.push_back(c.outerBinary);
            if (!c.staticFallbackBinary.empty())
                roots.push_back(c.staticFallbackBinary);
            for (const std::string& root : roots) {
                auto hier = hierarchy(root);
                for (const std::string& anc : *hier) {
                    if (anc == root) continue;
                    std::string cand = anc + "$" + type.name;
                    if (viewOf(cand)->found)
                        return std::string(
                                   static_cast<size_t>(
                                       type.arrayDims),
                                   '[') +
                               classDesc(cand);
                }
            }
        }
        fail("unresolved-type", err);
    }
    // Erasure map for a declaration's generic parameters:
    // name -> first-bound binary name, Object when unbounded or
    // when the bound is another parameter of the same list whose
    // own erasure is Object. A bound that does not resolve fails
    // by name (unresolved-type), never silently Object.
    std::map<std::string, std::string> erasureTypes(
            const TJMemberDecl& decl, const TjLeafContext& c) {
        std::map<std::string, std::string> out;
        for (size_t i = 0; i < decl.genericParams.size(); i++) {
            std::string bound = i < decl.genericBounds.size()
                                    ? decl.genericBounds[i]
                                    : "";
            if (bound.empty()) {
                out[decl.genericParams[i]] = "java/lang/Object";
                continue;
            }
            auto peer = out.find(bound);
            if (peer != out.end()) {
                out[decl.genericParams[i]] = peer->second;
                continue;
            }
            bool sibling = false;
            for (const std::string& name : decl.genericParams)
                if (name == bound) sibling = true;
            if (sibling) {
                // Forward reference to a later parameter; its
                // erasure is applied in the second pass below.
                out[decl.genericParams[i]] = "\x01" + bound;
                continue;
            }
            TJTypeRef type;
            type.name = bound;
            std::string binary = binaryOfDesc(typeDescIn(c, type));
            out[decl.genericParams[i]] =
                binary.empty() ? "java/lang/Object" : binary;
        }
        for (auto& kv : out) {
            if (!kv.second.empty() && kv.second[0] == '\x01') {
                auto it = out.find(kv.second.substr(1));
                kv.second = it != out.end() &&
                                    (it->second.empty() ||
                                     it->second[0] != '\x01')
                                ? it->second
                                : "java/lang/Object";
            }
        }
        return out;
    }
    // Descriptor + parameter descriptors for a member method or
    // constructor declaration in context c. prefixDescs are the
    // synthetic constructor prefix (outer/captures/enum).
    std::string memberDescriptorIn(
            const TjLeafContext& c, const TJMemberDecl& m,
            const std::vector<std::string>& prefixDescs,
            std::vector<std::string>& paramDescs,
            std::string& returnDesc) {
        returnDesc = m.kind == TJMemberKind::Constructor
                         ? "V"
                         : m.hasType ? typeDescIn(c, m.type) : "V";
        std::string desc = "(";
        paramDescs = prefixDescs;
        for (const std::string& pd : prefixDescs) desc += pd;
        for (const TJParam& param : m.params) {
            std::string pd = typeDescIn(c, param.type);
            if (pd == "V")
                fail("signature", "void parameter in " + m.name);
            if (param.isVarArgs) pd = "[" + pd;
            paramDescs.push_back(pd);
            desc += pd;
        }
        desc += ")" + returnDesc;
        return desc;
    }
    static TJExprPtr synthIdent(const std::string& name) {
        auto e = makeTNode<TJExpr>();
        e->kind = TJExprKind::Ident;
        e->name = name;
        return e;
    }
    static TJStmtPtr synthAssign(const TJExprPtr& lhs,
                                 const TJExprPtr& rhs) {
        auto e = makeTNode<TJExpr>();
        e->kind = TJExprKind::Assign;
        e->op = "=";
        e->lhs = lhs;
        e->rhs = rhs;
        auto s = makeTNode<TJStmt>();
        s->kind = TJStmtKind::ExprStmt;
        s->expr = e;
        return s;
    }
    static TJStmtPtr synthFieldAssign(const std::string& field,
                                      const TJExprPtr& rhs) {
        auto lhs = makeTNode<TJExpr>();
        lhs->kind = TJExprKind::Field;
        auto self = makeTNode<TJExpr>();
        self->kind = TJExprKind::This;
        lhs->object = self;
        lhs->name = field;
        return synthAssign(lhs, rhs);
    }
    static TJStmtPtr synthDelegation(bool isSuper,
                                     const std::vector<TJExprPtr>& args) {
        auto callee = makeTNode<TJExpr>();
        callee->kind = isSuper ? TJExprKind::Super : TJExprKind::This;
        auto call = makeTNode<TJExpr>();
        call->kind = TJExprKind::Call;
        call->object = callee;
        call->args = args;
        auto s = makeTNode<TJStmt>();
        s->kind = TJStmtKind::ExprStmt;
        s->expr = call;
        return s;
    }
    // Compile-time constant value of a literal initializer, for
    // static final fields (DEX static_values). False when the
    // initializer is not a literal (it then runs in <clinit>).
    bool literalConstant(const TJExprPtr& e, const std::string& desc,
                         DexValue& out) {
        if (!e) return false;
        if (e->kind == TJExprKind::Paren)
            return literalConstant(e->object, desc, out);
        if (e->kind == TJExprKind::Unary && e->op == "-" &&
            e->object && e->object->kind == TJExprKind::Literal) {
            TJExpr neg = *e->object;
            neg.literalText = "-" + neg.literalText;
            auto holder = makeTNode<TJExpr>(neg);
            return literalConstant(holder, desc, out);
        }
        if (e->kind != TJExprKind::Literal) return false;
        const std::string& kind = e->literalKind;
        std::string text = e->literalText;
        if (desc == "Ljava/lang/String;" && kind == "string") {
            out = DexValue::string(decodeJavaString(text));
            return true;
        }
        if (desc == "Z" && kind == "bool") {
            out = DexValue::boolean(text == "true" || text == "真");
            return true;
        }
        if ((desc == "F" || desc == "D") &&
            (kind == "float" || kind == "double" || kind == "int" ||
             kind == "long")) {
            std::string t;
            for (char ch : text) if (ch != '_') t += ch;
            if (!t.empty() && (t.back() == 'f' || t.back() == 'F' ||
                               t.back() == 'd' || t.back() == 'D' ||
                               t.back() == 'l' || t.back() == 'L'))
                t.pop_back();
            double dv = std::strtod(t.c_str(), nullptr);
            out.kind = desc == "F" ? DexValue::Kind::Float
                                   : DexValue::Kind::Double;
            if (desc == "F") {
                float fv = static_cast<float>(dv);
                std::memcpy(&out.bits, &fv, 4);
            } else {
                std::memcpy(&out.bits, &dv, 8);
            }
            return true;
        }
        if (kind == "char" && (desc == "C" || desc == "I" ||
                               desc == "J")) {
            std::string decoded = decodeJavaString(text);
            unsigned cp = decoded.empty()
                              ? 0
                              : static_cast<unsigned char>(decoded[0]);
            out = DexValue::integerValue(
                desc == "J" ? DexValue::Kind::Long
                : desc == "C" ? DexValue::Kind::Char
                              : DexValue::Kind::Int,
                cp);
            return true;
        }
        if ((kind == "int" || kind == "long") &&
            (desc == "B" || desc == "S" || desc == "C" ||
             desc == "I" || desc == "J")) {
            std::string t;
            for (char ch : text) if (ch != '_') t += ch;
            bool neg = false;
            if (!t.empty() && t[0] == '-') { neg = true; t = t.substr(1); }
            if (!t.empty() && (t.back() == 'l' || t.back() == 'L'))
                t.pop_back();
            int base = 10;
            size_t start = 0;
            if (t.size() > 2 && t[0] == '0' &&
                (t[1] == 'x' || t[1] == 'X')) { base = 16; start = 2; }
            else if (t.size() > 2 && t[0] == '0' &&
                     (t[1] == 'b' || t[1] == 'B')) { base = 2; start = 2; }
            else if (t.size() > 1 && t[0] == '0') base = 8;
            uint64_t uv = std::strtoull(t.c_str() + start, nullptr, base);
            int64_t v = neg ? -static_cast<int64_t>(uv)
                            : static_cast<int64_t>(uv);
            if (desc == "B") v = static_cast<int8_t>(v);
            else if (desc == "S") v = static_cast<int16_t>(v);
            else if (desc == "C") v = static_cast<uint16_t>(v);
            else if (desc == "I") v = static_cast<int32_t>(v);
            out = DexValue::integerValue(
                desc == "J" ? DexValue::Kind::Long
                : desc == "B" ? DexValue::Kind::Byte
                : desc == "S" ? DexValue::Kind::Short
                : desc == "C" ? DexValue::Kind::Char
                              : DexValue::Kind::Int,
                v);
            return true;
        }
        return false;
    }
    // Free-name scan for capture analysis. Scope-insensitive for
    // declarations (a name declared anywhere in the body shadows
    // an enclosing local of the same name), which is the safe
    // direction: a missed capture fails by name at resolution,
    // a spurious capture would silently read the wrong slot.
    struct Scan {
        std::set<std::string> idents;
        std::set<std::string> callNames;
        std::set<std::string> hashNames;
        std::set<std::string> declared;
        bool hashThis = false;
        bool qualifiedThis = false;
        bool plainThis = false;
    };
    void scanExpr(const TJExprPtr& e, Scan& scan) {
        if (!e) return;
        switch (e->kind) {
            case TJExprKind::Ident:
                scan.idents.insert(e->name);
                return;
            case TJExprKind::This:
                scan.plainThis = true;
                return;
            case TJExprKind::Ref:
                if (e->refKind == TJRefKind::This) scan.hashThis = true;
                else if (e->refKind == TJRefKind::Name)
                    scan.hashNames.insert(e->refText);
                scanExpr(e->refInner, scan);
                return;
            case TJExprKind::Field:
                if (e->name == "this") scan.qualifiedThis = true;
                scanExpr(e->object, scan);
                return;
            case TJExprKind::Call:
                if (e->object &&
                    e->object->kind == TJExprKind::Ident)
                    scan.callNames.insert(e->object->name);
                else if (e->object &&
                         e->object->kind == TJExprKind::Ref &&
                         e->object->refKind == TJRefKind::Name)
                    scan.callNames.insert(e->object->refText);
                else
                    scanExpr(e->object, scan);
                for (const TJExprPtr& a : e->args) scanExpr(a, scan);
                return;
            case TJExprKind::Lambda:
                for (const auto& p : e->lambdaParams)
                    scan.declared.insert(p.second);
                scanExpr(e->lambdaExpr, scan);
                scanStmt(e->lambdaBlock, scan);
                return;
            case TJExprKind::New:
                for (const TJExprPtr& a : e->args) scanExpr(a, scan);
                for (const TJAnonMethod& m : e->anonMethods) {
                    for (const TJParam& p : m.params)
                        scan.declared.insert(p.name);
                    scanStmt(m.body, scan);
                }
                for (const TJStmtPtr& s : e->anonMembers)
                    scanStmt(s, scan);
                return;
            default:
                scanExpr(e->object, scan);
                scanExpr(e->index, scan);
                scanExpr(e->lhs, scan);
                scanExpr(e->rhs, scan);
                scanExpr(e->ternaryElse, scan);
                scanExpr(e->refInner, scan);
                for (const TJExprPtr& a : e->args) scanExpr(a, scan);
                for (const TJExprPtr& a : e->arraySizes)
                    scanExpr(a, scan);
                for (const TJExprPtr& a : e->arrayInit)
                    scanExpr(a, scan);
                return;
        }
    }
    void scanMember(const TJMemberDecl& m, Scan& scan) {
        for (const TJParam& p : m.params) scan.declared.insert(p.name);
        for (const TJVarDeclarator& d : m.declarators) {
            scan.declared.insert(d.name);
            scanExpr(d.init, scan);
        }
        scanStmt(m.body, scan);
        for (const TJMemberDecl& n : m.nestedMembers)
            scanMember(n, scan);
        for (const auto& args : m.enumConstantArgs)
            for (const TJExprPtr& a : args) scanExpr(a, scan);
    }
    void scanStmt(const TJStmtPtr& s, Scan& scan) {
        if (!s) return;
        if (s->kind == TJStmtKind::Member) {
            scanMember(s->member, scan);
            return;
        }
        if (s->kind == TJStmtKind::VarDecl)
            for (const TJVarDeclarator& d : s->declarators) {
                scan.declared.insert(d.name);
                scanExpr(d.init, scan);
            }
        for (const TJStmtPtr& inner : s->stmts) scanStmt(inner, scan);
        scanExpr(s->expr, scan);
        scanExpr(s->cond, scan);
        scanStmt(s->thenBranch, scan);
        for (const auto& branch : s->elseIfs) {
            scanExpr(branch.first, scan);
            scanStmt(branch.second, scan);
        }
        scanStmt(s->elseBranch, scan);
        for (const TJStmtPtr& inner : s->inits) scanStmt(inner, scan);
        scanExpr(s->forCond, scan);
        for (const TJStmtPtr& inner : s->updates) scanStmt(inner, scan);
        scanStmt(s->enhancedVar, scan);
        scanExpr(s->iterable, scan);
        scanStmt(s->body, scan);
        scanStmt(s->tryBody, scan);
        for (const TJCatch& c : s->catches) {
            scan.declared.insert(c.name);
            scanStmt(c.body, scan);
        }
        scanStmt(s->finallyBody, scan);
        for (const TJStmtPtr& inner : s->resources)
            scanStmt(inner, scan);
        for (const TJSwitchCase& group : s->switchCases) {
            scanExpr(group.label, scan);
            for (const TJStmtPtr& inner : group.stmts)
                scanStmt(inner, scan);
        }
    }
    struct CaptureInfo {
        std::map<std::string, std::string> captures;  // name -> desc
        bool outer = false;
    };
    bool inInstanceContext() const {
        return !ctx.isStatic || ctx.ownerIsProxy;
    }
    // Value of a captured variable at a generated-class
    // instantiation site: a plain local, or the enclosing
    // generated class's own val$ capture field when this body
    // is itself a generated class member (nested capture).
    Value captureValue(const std::string& name,
                       const std::string& desc) {
        auto lit = locals.find(name);
        if (lit != locals.end()) {
            Value v;
            v.reg = lit->second.reg;
            v.desc = desc;
            return v;
        }
        MemberInfo field;
        field.owner = ctx.ownerBinary;
        field.name = "val$" + name;
        field.descriptor = desc;
        field.isField = true;
        return emitFieldRead(field, thisReg);
    }
    // Decide captures + enclosing-instance need for an anonymous
    // class / lambda body. ownFields/ownMethods are the generated
    // class's declared member names (they shadow enclosing names).
    CaptureInfo analyzeCaptures(
            const Scan& scan,
            const std::set<std::string>& ownFields,
            const std::set<std::string>& ownMethods,
            bool thisIsOuter) {
        CaptureInfo info;
        std::set<std::string> names = scan.idents;
        names.insert(scan.hashNames.begin(), scan.hashNames.end());
        for (const std::string& name : names) {
            if (scan.declared.count(name) || ownFields.count(name))
                continue;
            auto lit = locals.find(name);
            if (lit != locals.end()) {
                info.captures[name] = lit->second.desc;
                continue;
            }
            // Nested anonymous/lambda inside a generated class
            // body referencing a variable the enclosing generated
            // class itself captured (val$ field): capture it
            // again, javac-style (局域网工具 scan Runnables:
            // ipAddress/port two levels deep).
            auto cap = ctx.captures.find(name);
            if (cap != ctx.captures.end()) {
                info.captures[name] = cap->second;
                continue;
            }
            if (!inInstanceContext()) continue;
            for (const MemberInfo& f :
                 (*lookupMembers(ctx.ownerBinary, name, true)))
                if (!f.isStatic) info.outer = true;
            if (ctx.tFieldsOrEmpty().count(name)) info.outer = true;
            // Enclosing-instance members two levels up (an
            // anonymous Runnable inside an inner class reading
            // the outer peer's field: longEvent).
            if (ctx.outerTFieldsOrEmpty().count(name)) info.outer = true;
            for (const std::string& outer : ctx.outerChain)
                for (const MemberInfo& f :
                     (*lookupMembers(outer, name, true)))
                    if (!f.isStatic) info.outer = true;
            if (!ctx.outerBinary.empty())
                for (const MemberInfo& f :
                     (*lookupMembers(ctx.outerBinary, name, true)))
                    if (!f.isStatic) info.outer = true;
        }
        for (const std::string& name : scan.callNames) {
            if (ownMethods.count(name) || !inInstanceContext())
                continue;
            for (const MemberInfo& m :
                 (*lookupMembers(ctx.ownerBinary, name, false)))
                if (!m.isStatic) info.outer = true;
            for (const std::string& outer : ctx.outerChain)
                for (const MemberInfo& m :
                     (*lookupMembers(outer, name, false)))
                    if (!m.isStatic) info.outer = true;
            if (!ctx.outerBinary.empty())
                for (const MemberInfo& m :
                     (*lookupMembers(ctx.outerBinary, name, false)))
                    if (!m.isStatic) info.outer = true;
        }
        // #事件 dispatch to an enclosing peer also needs the
        // enclosing instance.
        if (inInstanceContext())
            for (const std::string& name : scan.hashNames) {
                for (const std::string& outer : ctx.outerChain)
                    for (const MemberInfo& m :
                         (*lookupMembers(outer, name, false)))
                        if (!m.isStatic) info.outer = true;
            }
        if (inInstanceContext() &&
            (scan.hashThis || scan.qualifiedThis ||
             (thisIsOuter && scan.plainThis)))
            info.outer = true;
        if (info.outer && !ctx.receiverDesc.empty() &&
            !isRefDesc(ctx.receiverDesc))
            fail("anon-class",
                 "anonymous class captures a primitive proxy "
                 "receiver, which has no instance to capture");
        return info;
    }
    // Register a model reconstructed from a generated DexClass so
    // later code in the same body resolves its members.
    void registerGeneratedModel(const DexClass& cls) {
        generatedNestRoots[cls.binaryName] = nestRootBinary();
        TjClassModel model;
        model.binaryName = cls.binaryName;
        model.superBinary = cls.superName.empty()
                                ? "java/lang/Object"
                                : cls.superName;
        model.interfaces = cls.interfaces;
        model.isInterface = (cls.accessFlags & 0x0200) != 0;
        model.isEnum = (cls.accessFlags & 0x4000) != 0;
        for (const DexField& f : cls.fields) {
            TjPeerMember m;
            m.name = f.name;
            m.descriptor = f.type;
            m.accessFlags = f.accessFlags;
            m.isStatic = (f.accessFlags & 0x0008) != 0;
            m.isField = true;
            model.members.push_back(m);
        }
        for (const DexMethod& dm : cls.methods) {
            TjPeerMember m;
            m.name = dm.name;
            m.descriptor = dm.descriptor;
            m.accessFlags = dm.accessFlags;
            m.isStatic = (dm.accessFlags & 0x0008) != 0;
            m.isField = false;
            model.members.push_back(m);
        }
        putPeer(cls.binaryName, model);
    }
    // Lower a sub-body (generated class member) and merge its
    // generated classes into this compiler's collection.
    // Merge accessor requests + site counts from a sub-result
    // (deduplicated by owner+name+descriptor).
    void mergeAccessors(const std::vector<TjAccessor>& accessors,
                        const std::map<std::string, int>& sites) {
        for (const TjAccessor& a : accessors) {
            bool duplicate = false;
            for (const TjAccessor& have : accessorRequests)
                if (have.owner == a.owner &&
                    have.method.name == a.method.name &&
                    have.method.descriptor ==
                        a.method.descriptor)
                    duplicate = true;
            if (!duplicate) accessorRequests.push_back(a);
        }
        for (const auto& kv : sites)
            nestAccessSites[kv.first] += kv.second;
    }
    TjResult lowerSubBody(const std::vector<TJStmtPtr>& stmts,
                          const TjLeafContext& sub,
                          bool mergeAccess = true) {
        TjResult result = runBody(stmts, sub);
        if (result.ok && mergeAccess) {
            // Probe lowerings (initializer segments re-lowered
            // into the real constructor/clinit) pass
            // mergeAccess=false: nothing merges from a probe --
            // generated classes would duplicate the real
            // lowering's (SavedState$1 CREATOR), sites would
            // double-count, and accessors come from the real
            // lowering.
            for (const DexClass& cls : result.generatedClasses) {
                generatedClasses.push_back(cls);
                registerGeneratedModel(cls);
            }
            anonClasses += result.anonClasses;
            lambdaClasses += result.lambdaClasses;
            mergeAccessors(result.accessors, result.nestAccess);
        }
        return result;
    }
    std::string nextAnonBinary() {
        std::string seed = ctx.anonSeed.empty() ? ctx.ownerBinary
                                                : ctx.anonSeed;
        return seed + "$" + std::to_string(++anonCounter);
    }
    // The single abstract method of a functional interface, or
    // nullptr-shaped empty MemberInfo when not functional.
    bool samMethod(const std::string& binary, MemberInfo& out) const {
        auto view = viewOf(binary);
        if (!view->found || !view->isInterface) return false;
        std::map<std::string, MemberInfo> abstractMethods;
        auto hier = hierarchy(binary);
        for (const std::string& anc : *hier) {
            if (anc == "java/lang/Object") continue;
            auto v = viewOf(anc);
            for (const MemberInfo& m : v->members) {
                if (m.isField || m.isStatic) continue;
                if (m.access & 0x0002) continue;  // private
                if (!(m.access & 0x0400)) continue;  // not abstract
                if (m.name == "equals" || m.name == "hashCode" ||
                    m.name == "toString")
                    continue;
                std::string key = m.name + m.descriptor.substr(
                    0, m.descriptor.rfind(')') + 1);
                abstractMethods[key] = m;
            }
        }
        if (abstractMethods.size() != 1) return false;
        out = abstractMethods.begin()->second;
        return true;
    }
    int lambdaConversionCost(const Value& v,
                             const std::string& to) const {
        std::string binary = binaryOfDesc(to);
        if (binary.empty()) return -1;
        MemberInfo sam;
        if (!samMethod(binary, sam)) return -1;
        MethodSig sig = parseMethodDesc(sam.descriptor);
        if (v.lambdaExpr->kind == TJExprKind::Lambda &&
            v.lambdaExpr->lambdaParams.size() != sig.params.size())
            return -1;
        return 6;
    }
    struct ClassBuildSpec {
        std::string binary;
        std::string superBinary = "java/lang/Object";
        std::vector<std::string> interfaces;
        uint32_t accessFlags = 0x0001;
        bool isInterface = false;
        bool isEnum = false;
        // Borrowed: copying the member decls (params, bodies)
        // into every spec was pure allocation churn; all uses
        // are read-only and the source outlives the build.
        const std::vector<TJMemberDecl>* members = nullptr;
        // Enclosing instance type ("" = none): this$0 field +
        // constructor prefix parameter.
        std::string outerBinary;
        std::map<std::string, std::string> captures;
        // Anonymous class super-constructor arguments (already
        // compiled values at the creation site); the generated
        // constructor takes them as trailing synthetic parameters.
        std::vector<std::string> superArgDescs;
        std::vector<std::string> enumConstants;
        std::vector<std::vector<TJExprPtr>> enumConstantArgs;
        bool strict = false;  // anon/lambda: member failure throws
        bool peerDefaultCtor = false;
        TjClassResult* accounting = nullptr;
        const TjLeafContext* enclosing = nullptr;
        std::string simpleName;  // for nestedTypes self entry
        // Generic parameter erasures of this class declaration:
        // parameter name -> bound binary name (Object when
        // unbounded). Merged into member-body contexts so a
        // T-typed field/parameter erases to its bound (JLS 4.6).
        std::map<std::string, std::string> genericTypes;
    };
    DexClass buildClassMembers(const ClassBuildSpec& spec);
    // Generate an anonymous class for `new T(args) { ... }` and
    // emit the instantiation; returns the object value.
    Value generateAnonClass(const TJExpr& e);
    // Desugar a lambda/method-reference against target functional
    // interface descriptor; emits instantiation, returns register.
    int generateLambda(const Value& v, const std::string& to,
                       const std::string& what);
    // Nested type member -> inner class (tolerant accounting).
    TjClassResult generateNested(
        const TJMemberDecl& decl, const std::string& binary,
        bool outerInstance, const TjLeafContext& enclosing,
        const std::map<std::string, std::string>& captures = {});
    // Enclosing-instance register chain: (binary, reg) pairs from
    // the immediate outer outward, reading this$0 fields.
    std::vector<std::pair<std::string, int>> outerChainRegs() {
        std::vector<std::string> chain = ctx.outerChain;
        if (chain.empty() && !ctx.outerBinary.empty())
            chain.push_back(ctx.outerBinary);
        std::vector<std::pair<std::string, int>> out;
        int reg = thisReg;
        std::string owner = ctx.ownerBinary;
        for (const std::string& binary : chain) {
            MemberInfo field;
            field.owner = owner;
            field.name = "this$0";
            field.descriptor = classDesc(binary);
            Value v = emitFieldRead(field, reg);
            out.push_back({binary, v.reg});
            reg = v.reg;
            owner = binary;
        }
        return out;
    }
    Value outerInstanceValue() {
        auto chain = outerChainRegs();
        if (chain.empty())
            fail("this-in-static",
                 "enclosing instance referenced without capture");
        Value v;
        v.reg = chain[0].second;
        v.desc = classDesc(chain[0].first);
        return v;
    }

    // -- expressions --------------------------------------------------
    Value expr(const TJExprPtr& e) {
        if (!e) fail("unsupported-shape", "empty expression");
        switch (e->kind) {
            case TJExprKind::Literal: return literal(*e);
            case TJExprKind::Paren: return expr(e->object);
            case TJExprKind::Ident: return identValue(e->name);
            case TJExprKind::This: return thisValue();
            case TJExprKind::Super: {
                Value v;
                v.classRef = superBinary();
                v.desc = classDesc(v.classRef);
                v.reg = thisReg;
                return v;
            }
            case TJExprKind::Ref: return refValue(*e);
            case TJExprKind::Field: return fieldValue(*e);
            case TJExprKind::Call: return callValue(*e);
            case TJExprKind::Index: {
                Value array = expr(e->object);
                if (!array.desc.empty() && array.desc[0] != '[')
                    fail("unsupported-shape",
                         "indexing non-array " + array.desc);
                Value idx = converted(expr(e->index), "I", "array index");
                std::string elem = array.desc.size() > 1
                                       ? array.desc.substr(1)
                                       : "Ljava/lang/Object;";
                return emitArrayLoad(array.reg, idx.reg, elem);
            }
            case TJExprKind::New: return newValue(*e);
            case TJExprKind::NewArray: return newArrayValue(*e);
            case TJExprKind::ArrayInit:
                fail("unsupported-shape",
                     "bare array initializer needs a target type");
            case TJExprKind::Cast: {
                std::string target = typeDescOf(e->type);
                Value v = expr(e->object);
                if (v.lambdaExpr) {
                    Value out;
                    out.desc = target;
                    out.reg = convert(v, target, "cast");
                    return out;
                }
                if (!v.classRef.empty())
                    fail("unsupported-shape", "cast of a type name");
                if (isRefDesc(target) && isRefDesc(v.desc)) {
                    if (v.isNull) return converted(v, target, "cast");
                    if (isSubtypeDesc(v.desc, target)) {
                        v.desc = target;
                        return v;
                    }
                    int dst = alloc(1);
                    moveReg(dst, v.reg, v.desc);
                    unit(static_cast<uint16_t>(0x1f | (dst << 8)));
                    fixup(DexRefFixup::Kind::Type, "", "", target);
                    Value out;
                    out.reg = dst;
                    out.desc = target;
                    return out;
                }
                Value out;
                out.desc = target;
                out.reg = convert(v, target, "cast", true);
                return out;
            }
            case TJExprKind::Unary: return unaryValue(*e);
            case TJExprKind::Binary: return binaryValue(*e);
            case TJExprKind::Ternary: {
                Value cond = converted(expr(e->lhs), "Z", "ternary");
                int elseLabel = newLabel();
                int doneLabel = newLabel();
                ifTestz(0x38, cond.reg, elseLabel);  // if-eqz
                Value thenV = expr(e->rhs);
                if (!thenV.classRef.empty())
                    fail("unsupported-shape", "ternary over a type name");
                int resultReg = alloc(descWords(thenV.desc));
                moveReg(resultReg, thenV.reg, thenV.desc);
                gotoLabel(doneLabel);
                markLabel(elseLabel);
                Value elseV = expr(e->ternaryElse);
                std::string common = thenV.desc;
                if (elseV.desc != thenV.desc &&
                    isRefDesc(elseV.desc) && isRefDesc(thenV.desc) &&
                    !isSubtypeDesc(elseV.desc, thenV.desc))
                    common = isSubtypeDesc(thenV.desc, elseV.desc)
                                 ? elseV.desc
                                 : std::string("Ljava/lang/Object;");
                if (common != thenV.desc) {
                    // Re-home the then value at the common type: it
                    // already sits in resultReg (a reference), only
                    // the static type widens.
                }
                Value conv = converted(elseV, common, "ternary");
                moveReg(resultReg, conv.reg, common);
                thenV.desc = common;
                markLabel(doneLabel);
                Value out;
                out.reg = resultReg;
                out.desc = thenV.desc;
                return out;
            }
            case TJExprKind::Assign: return assignValue(*e);
            case TJExprKind::Lambda:
            case TJExprKind::MethodRef: {
                // Pending a target functional interface; convert()
                // desugars it into a generated inner class.
                Value v;
                v.desc = "Ljava/lang/Object;";
                v.lambdaExpr = e;
                return v;
            }
        }
        fail("unsupported-shape", "expression form");
    }
    std::string superBinary() {
        auto v = viewOf(ctx.ownerBinary);
        return v->superBinary.empty() ? "java/lang/Object"
                                      : v->superBinary;
    }
    Value thisValue() {
        if (ctx.lambdaThisOuter) return outerInstanceValue();
        if (ctx.isStatic && !ctx.ownerIsProxy)
            fail("this-in-static", "#this/this in a static leaf");
        Value v;
        v.reg = thisReg;
        v.desc = thisDesc;
        return v;
    }
    // #this: the enclosing .t peer instance. Inside a generated
    // inner/anonymous/lambda class that is the outer instance;
    // in a leaf/member body it is `this` itself.
    Value hashThisValue() {
        if (!ctx.outerBinary.empty() || !ctx.outerChain.empty())
            return outerInstanceValue();
        return thisValue();
    }
    Value identValue(const std::string& name) {
        auto lit = locals.find(name);
        if (lit != locals.end()) {
            Value v;
            v.reg = lit->second.reg;
            v.desc = lit->second.desc;
            v.genericElem = lit->second.genericElem;
            return v;
        }
        // Field of this / static field of owner. Nearest
        // declaration wins, so a hiding field in this class
        // shadows the superclass field of the same name (each
        // keeps its own DEX slot; super.name reaches the other).
        std::vector<MemberInfo> fields =
            (*lookupMembers(ctx.ownerBinary, name, true));
        for (const MemberInfo& f : fields) {
            if (f.isStatic) return emitFieldRead(f, -1);
            if (!ctx.isStatic || ctx.ownerIsProxy)
                return emitFieldRead(f, thisReg);
        }
        // Captured enclosing local (val$ field).
        auto cap = ctx.captures.find(name);
        if (cap != ctx.captures.end()) {
            MemberInfo field;
            field.owner = ctx.ownerBinary;
            field.name = "val$" + name;
            field.descriptor = cap->second;
            return emitFieldRead(field, thisReg);
        }
        // Enclosing instance field through the this$0 chain.
        if (!ctx.outerBinary.empty() || !ctx.outerChain.empty()) {
            for (const auto& outer : outerChainRegs()) {
                for (const MemberInfo& f :
                     (*lookupMembers(outer.first, name, true))) {
                    if (f.isStatic) return emitFieldRead(f, -1);
                    return emitFieldRead(f, outer.second);
                }
            }
        }
        // Static fallback class field (holder/target/outer).
        if (!ctx.staticFallbackBinary.empty())
            for (const MemberInfo& f : (*lookupMembers(
                     ctx.staticFallbackBinary, name, true)))
                if (f.isStatic) return emitFieldRead(f, -1);
        // Static-imported field (Java frontend).
        for (const auto& imp : ctx.staticImports) {
            if (imp.second != "*" && imp.second != name) continue;
            for (const MemberInfo& f :
                 (*lookupMembers(imp.first, name, true)))
                if (f.isStatic) return emitFieldRead(f, -1);
        }
        // .t field through accessor.
        auto tf = ctx.tFieldsOrEmpty().find(name);
        if (tf != ctx.tFieldsOrEmpty().end()) return tFieldRead(name, tf->second);
        auto otf = ctx.outerTFieldsOrEmpty().find(name);
        if (otf != ctx.outerTFieldsOrEmpty().end())
            return tFieldRead(name, otf->second);
        // A type name used as a value (static access head).
        std::string binary;
        if (tryResolveTypeName(name, binary)) {
            Value v;
            v.classRef = binary;
            v.desc = classDesc(binary);
            return v;
        }
        fail("unresolved-name", "unresolved name " + name);
    }
    Value tFieldRead(const std::string& name, const std::string& desc) {
        // Prefer a same-named Java field on the peer.
        for (const MemberInfo& f :
             (*lookupMembers(ctx.ownerBinary, name, true))) {
            if (f.isStatic) return emitFieldRead(f, -1);
            if (!ctx.isStatic || ctx.ownerIsProxy)
                return emitFieldRead(f, thisReg);
        }
        std::string getter = "nativeGet" + name;
        for (const MemberInfo& m :
             (*lookupMembers(ctx.ownerBinary, getter, false))) {
            if (m.isStatic) {
                // Proxy holder accessor: receiver-prefixed.
                MethodSig sig = parseMethodDesc(m.descriptor);
                if (sig.params.size() == 1 &&
                    inInstanceContext()) {
                    Value self;
                    self.reg = thisReg;
                    self.desc = thisDesc;
                    return emitInvoke(m, -1, "", {self}, false);
                }
                return emitInvoke(m, -1, "", {}, false);
            }
            if (!ctx.isStatic || ctx.ownerIsProxy)
                return emitInvoke(m, thisReg, thisDesc, {}, false);
        }
        // Outer peer .t field through the this$0 chain.
        if (!ctx.outerBinary.empty() || !ctx.outerChain.empty()) {
            for (const auto& outer : outerChainRegs()) {
                for (const MemberInfo& f :
                     (*lookupMembers(outer.first, name, true))) {
                    if (f.isStatic) return emitFieldRead(f, -1);
                    return emitFieldRead(f, outer.second);
                }
                for (const MemberInfo& m :
                     (*lookupMembers(outer.first, getter, false))) {
                    if (m.isStatic)
                        return emitInvoke(m, -1, "", {}, false);
                    return emitInvoke(m, outer.second,
                                      classDesc(outer.first), {},
                                      false);
                }
            }
        }
        if (!ctx.staticFallbackBinary.empty()) {
            for (const MemberInfo& f : (*lookupMembers(
                     ctx.staticFallbackBinary, name, true)))
                if (f.isStatic) return emitFieldRead(f, -1);
            for (const MemberInfo& m : (*lookupMembers(
                     ctx.staticFallbackBinary, getter, false)))
                if (m.isStatic)
                    return emitInvoke(m, -1, "", {}, false);
        }
        (void)desc;
        fail("t-field", ".t field " + name +
                            " has no peer field/accessor in this leaf");
    }
    Value refValue(const TJExpr& e) {
        switch (e.refKind) {
            case TJRefKind::This: return hashThisValue();
            case TJRefKind::Name: {
                // #参数 or #字段.
                auto lit = locals.find(e.refText);
                if (lit != locals.end() && lit->second.isParam) {
                    Value v;
                    v.reg = lit->second.reg;
                    v.desc = lit->second.desc;
                    return v;
                }
                auto tf = ctx.tFieldsOrEmpty().find(e.refText);
                if (tf != ctx.tFieldsOrEmpty().end())
                    return tFieldRead(e.refText, tf->second);
                auto otf = ctx.outerTFieldsOrEmpty().find(e.refText);
                if (otf != ctx.outerTFieldsOrEmpty().end())
                    return tFieldRead(e.refText, otf->second);
                auto cap = ctx.captures.find(e.refText);
                if (cap != ctx.captures.end()) {
                    MemberInfo field;
                    field.owner = ctx.ownerBinary;
                    field.name = "val$" + e.refText;
                    field.descriptor = cap->second;
                    return emitFieldRead(field, thisReg);
                }
                if (lit != locals.end()) {
                    Value v;
                    v.reg = lit->second.reg;
                    v.desc = lit->second.desc;
                    return v;
                }
                fail("hash-ref", "unresolved #" + e.refText);
            }
            case TJRefKind::Cls:
            case TJRefKind::NCls: {
                std::string inner = e.refText;
                size_t lt = inner.find('<');
                if (lt != std::string::npos) inner = inner.substr(0, lt);
                auto it = ctx.tClassBinary->find(inner);
                if (it == ctx.tClassBinary->end())
                    fail("unresolved-type", "#cls<" + inner + ">");
                Value v;
                v.classRef = it->second;
                v.desc = classDesc(it->second);
                return v;
            }
            case TJRefKind::Mem: {
                // #mem<类.成员> as a value: .t static field/constant
                // on the peer, or a member of this.
                std::vector<std::string> segments;
                if (flattenChain(e.refInner, segments) &&
                    segments.size() == 2) {
                    auto cit = ctx.tClassBinary->find(segments[0]);
                    if (cit != ctx.tClassBinary->end()) {
                        for (const MemberInfo& f : (*lookupMembers(
                                 cit->second, segments[1], true)))
                            if (f.isStatic)
                                return emitFieldRead(f, -1);
                        fail("unresolved-field",
                             "#mem<" + e.refText + "> static field");
                    }
                }
                if (e.refInner) return expr(e.refInner);
                fail("hash-ref", "#mem<" + e.refText + ">");
            }
            case TJRefKind::Get:
            case TJRefKind::Set: {
                // #get<属性> / #set<属性>: property accessor on this
                // (the peer declares it under the property name).
                std::string name = e.refText;
                size_t dot = name.rfind('.');
                if (dot != std::string::npos)
                    name = name.substr(dot + 1);
                for (const MemberInfo& m :
                     (*lookupMembers(ctx.ownerBinary, name, false))) {
                    MethodSig sig = parseMethodDesc(m.descriptor);
                    if (e.refKind == TJRefKind::Get &&
                        sig.params.empty() && sig.ret != "V")
                        return emitInvoke(m, thisReg, thisDesc, {},
                                          false);
                }
                fail("hash-ref", "#get<" + e.refText + ">");
            }
            case TJRefKind::Expr:
                if (e.refInner) return expr(e.refInner);
                fail("hash-ref", "#expr<" + e.refText + ">");
            case TJRefKind::Sys: {
                // P7e: #sys<line|source|main_pkg|time> expands
                // at the leaf site (caller-context embedded
                // methods are inlined earlier by t_lowering, so
                // their line/source are the call site's).
                // #sys<time> is the build timestamp in
                // milliseconds; ASTER_BUILD_TIME_MS pins it for
                // reproducible builds/tests.
                if (e.refText == "line") {
                    Value v = makeValue("I");
                    constInt(v.reg,
                             static_cast<int32_t>(ctx.sysLine));
                    return v;
                }
                if (e.refText == "source") {
                    Value v = makeValue("Ljava/lang/String;");
                    constString(v.reg, ctx.sysSourceFile);
                    return v;
                }
                if (e.refText == "main_pkg") {
                    Value v = makeValue("Ljava/lang/String;");
                    constString(v.reg, ctx.sysPackage);
                    return v;
                }
                if (e.refText == "time") {
                    int64_t ms = 0;
                    if (const char* pinned =
                            std::getenv("ASTER_BUILD_TIME_MS"))
                        ms = std::atoll(pinned);
                    else
                        ms = static_cast<int64_t>(std::time(nullptr)) *
                             1000;
                    Value v = makeValue("J");
                    constWide(v.reg, ms);
                    return v;
                }
                if (e.refText == "debug") {
                    // No debug/release mode distinction in this
                    // compiler; constantly false, matching the
                    // t_lowering caller-context expansion.
                    Value v = makeValue("Z");
                    constInt(v.reg, 0);
                    return v;
                }
                fail("hash-ref", "#sys<" + e.refText + ">");
            }
            default:
                fail("hash-ref", "hash reference form in single-line "
                                 "leaf (P7e embedded-code semantics)");
        }
    }
    // Flatten a.b.c into segments when the head is a plain name chain.
    bool flattenChain(const TJExprPtr& e,
                      std::vector<std::string>& segments) {
        if (!e) return false;
        if (e->kind == TJExprKind::Ident) {
            segments.push_back(e->name);
            return true;
        }
        if (e->kind == TJExprKind::Field &&
            flattenChain(e->object, segments)) {
            segments.push_back(e->name);
            return true;
        }
        return false;
    }
    Value fieldValue(const TJExpr& e) {
        // this.#列表 / obj.#字段: .t field through the hash form.
        if (!e.name.empty() && e.name[0] == '#') {
            std::string name = e.name.substr(1);
            if (e.object &&
                e.object->kind != TJExprKind::This) {
                Value receiver = expr(e.object);
                std::string receiverBinary =
                    binaryOfDesc(receiver.desc);
                if (!receiverBinary.empty()) {
                    for (const MemberInfo& f : (*lookupMembers(
                             receiverBinary, name, true))) {
                        if (f.isStatic)
                            return emitFieldRead(f, -1);
                        return emitFieldRead(f, receiver.reg);
                    }
                    std::string getter = "nativeGet" + name;
                    for (const MemberInfo& m : (*lookupMembers(
                             receiverBinary, getter, false))) {
                        if (m.isStatic) {
                            MethodSig sig =
                                parseMethodDesc(m.descriptor);
                            if (sig.params.size() == 1)
                                return emitInvoke(
                                    m, -1, "", {receiver}, false);
                            return emitInvoke(m, -1, "", {},
                                              false);
                        }
                        return emitInvoke(m, receiver.reg,
                                          receiver.desc, {}, false);
                    }
                }
            }
            auto tf = ctx.tFieldsOrEmpty().find(name);
            if (tf != ctx.tFieldsOrEmpty().end())
                return tFieldRead(name, tf->second);
            auto otf = ctx.outerTFieldsOrEmpty().find(name);
            if (otf != ctx.outerTFieldsOrEmpty().end())
                return tFieldRead(name, otf->second);
            fail("unresolved-field", "no field #" + name + " on " +
                                         ctx.ownerBinary);
        }
        // super.field: the superclass slot, bypassing a hiding
        // field in this class.
        if (e.object && e.object->kind == TJExprKind::Super) {
            std::string super = superBinary();
            for (const MemberInfo& f :
                 (*lookupMembers(super, e.name, true))) {
                if (f.isStatic) return emitFieldRead(f, -1);
                return emitFieldRead(f, thisReg);
            }
            fail("unresolved-field",
                 "no super field " + e.name + " on " + super);
        }
        // #cls<X>.this: qualified enclosing instance via .t class.
        if (e.name == "this" && e.object &&
            e.object->kind == TJExprKind::Ref &&
            e.object->refKind == TJRefKind::Cls) {
            std::string clsName = e.object->name;
            if (clsName.empty()) {
                clsName = e.object->refText;
                size_t lt = clsName.find('<');
                size_t gt = clsName.rfind('>');
                if (lt != std::string::npos &&
                    gt != std::string::npos && gt > lt)
                    clsName = clsName.substr(lt + 1, gt - lt - 1);
            }
            auto it = ctx.tClassBinary->find(clsName);
            if (it != ctx.tClassBinary->end()) {
                if (it->second == ctx.ownerBinary)
                    return thisValue();
                for (const auto& outer : outerChainRegs())
                    if (outer.first == it->second) {
                        Value v;
                        v.reg = outer.second;
                        v.desc = classDesc(it->second);
                        return v;
                    }
            }
            fail("unresolved-name",
                 "no enclosing instance of " + clsName);
        }
        // Outer.this: qualified enclosing instance.
        if (e.name == "this" && e.object &&
            e.object->kind == TJExprKind::Ident) {
            std::string binary;
            if (tryResolveTypeName(e.object->name, binary)) {
                if (binary == ctx.ownerBinary) return thisValue();
                if (!ctx.outerBinary.empty() ||
                    !ctx.outerChain.empty())
                    for (const auto& outer : outerChainRegs())
                        if (outer.first == binary) {
                            Value v;
                            v.reg = outer.second;
                            v.desc = classDesc(binary);
                            return v;
                        }
            }
        }
        // Class-name head: android.graphics.Color.RED, Color.RED,
        // Outer.Inner.CONST -- longest class prefix wins.
        std::vector<std::string> segments;
        TJExprPtr self = makeTNode<TJExpr>(e);
        if (flattenChain(self, segments) && segments.size() >= 2 &&
            !locals.count(segments[0])) {
            for (size_t take = segments.size() - 1; take >= 1; take--) {
                std::string dotted;
                for (size_t i = 0; i < take; i++) {
                    if (i) dotted += ".";
                    dotted += segments[i];
                }
                std::string binary;
                if (!tryResolveTypeName(dotted, binary)) continue;
                // Remaining segments: nested class or static field.
                std::string cur = binary;
                bool ok = true;
                for (size_t i = take; i + 1 < segments.size(); i++) {
                    std::string nested = cur + "$" + segments[i];
                    if (viewOf(nested)->found) cur = nested;
                    else { ok = false; break; }
                }
                if (!ok) continue;
                if (segments.back() == "class" &&
                    take == segments.size() - 1) {
                    Value v = makeValue("Ljava/lang/Class;");
                    constClass(v.reg, classDesc(cur));
                    return v;
                }
                std::string fieldName = segments.back();
                std::vector<MemberInfo> fields =
                    (*lookupMembers(cur, fieldName, true));
                for (const MemberInfo& f : fields)
                    if (f.isStatic) return emitFieldRead(f, -1);
                fail("unresolved-field",
                     "no static field " + fieldName + " on " + cur);
            }
        }
        if (e.name == "class" && e.object &&
            e.object->kind == TJExprKind::Ident &&
            !locals.count(e.object->name)) {
            static const std::map<std::string, std::string>
                primitives = {{"byte", "B"}, {"short", "S"},
                              {"int", "I"},  {"long", "J"},
                              {"float", "F"}, {"double", "D"},
                              {"boolean", "Z"}, {"char", "C"},
                              {"void", "V"}};
            auto pit = primitives.find(e.object->name);
            if (pit != primitives.end()) {
                Value v = makeValue("Ljava/lang/Class;");
                constClass(v.reg, pit->second);
                return v;
            }
        }
        Value object = expr(e.object);
        if (e.name == "class" &&
            object.desc == "Ljava/lang/Class;" &&
            object.classRef.empty())
            return object;
        // P7e: #参数.class / 变量.class -- in Tiecode splice
        // semantics the reference names the parameter's declared
        // type (安卓窗口.启动服务: new Intent(#this,
        // #欲启动服务.class) is the service class literal, not a
        // field read). A 变体型 (Object) parameter has no
        // declared class to name; those methods are inlined at
        // the call site by t_lowering and never reach here as
        // leaves, so Object here is a named failure.
        if (e.name == "class" && object.classRef.empty() &&
            e.object &&
            (e.object->kind == TJExprKind::Ref ||
             (e.object->kind == TJExprKind::Ident &&
              locals.count(e.object->name)))) {
            if (object.desc == "Ljava/lang/Object;" ||
                object.desc.empty() || !isRefDesc(object.desc))
                fail("hash-ref",
                     "#参数.class on a 变体型/Object parameter has "
                     "no declared class (call-site inline form)");
            Value v = makeValue("Ljava/lang/Class;");
            constClass(v.reg, object.desc);
            return v;
        }
        if (!object.classRef.empty()) {
            if (e.name == "class") {
                Value v = makeValue("Ljava/lang/Class;");
                constClass(v.reg, classDesc(object.classRef));
                return v;
            }
            std::vector<MemberInfo> fields =
                (*lookupMembers(object.classRef, e.name, true));
            for (const MemberInfo& f : fields)
                if (f.isStatic) return emitFieldRead(f, -1);
            std::string nested = object.classRef + "$" + e.name;
            if (viewOf(nested)->found) {
                Value v;
                v.classRef = nested;
                v.desc = classDesc(nested);
                return v;
            }
            fail("unresolved-field",
                 "no static field " + e.name + " on " + object.classRef);
        }
        if (e.name == "length" && !object.desc.empty() &&
            object.desc[0] == '[') {
            Value v = makeValue("I");
            op12xStaged(0x21, v.reg, object.reg, object.desc, "I");
            return v;
        }
        std::string objectBinary = binaryOfDesc(object.desc);
        if (objectBinary.empty())
            fail("receiver-unknown",
                 "field " + e.name + " on non-object " + object.desc);
        std::vector<MemberInfo> fields =
            (*lookupMembers(objectBinary, e.name, true));
        if (fields.empty())
            fail("unresolved-field",
                 "no field " + e.name + " on " + objectBinary);
        const MemberInfo& f = fields[0];
        return emitFieldRead(f, f.isStatic ? -1 : object.reg);
    }
    std::vector<Value> compileArgs(const std::vector<TJExprPtr>& args) {
        std::vector<Value> out;
        for (const TJExprPtr& a : args) {
            Value v = expr(a);
            if (!v.classRef.empty()) {
                // Type name as argument = class literal.
                Value cls = makeValue("Ljava/lang/Class;");
                constClass(cls.reg, classDesc(v.classRef));
                out.push_back(cls);
            } else {
                out.push_back(v);
            }
        }
        return out;
    }
    Value callValue(const TJExpr& e) {
        // Callee rides in e.object: Ident (unqualified), Field
        // (receiver.name), Super-field, Ref (#cls<X>.name is Field
        // over Ref), or a general receiver expression in Field.
        if (!e.object)
            fail("unsupported-shape", "call without callee");
        if (e.object->kind == TJExprKind::Ident) {
            std::string name = e.object->name;
            std::vector<Value> args = compileArgs(e.args);
            std::vector<MemberInfo> candidates =
                (*lookupMembers(ctx.ownerBinary, name, false));
            bool varargs = false;
            MemberInfo member;
            bool picked = false;
            if (!candidates.empty()) {
                try {
                    member = pickOverload(
                        candidates, args,
                        name + " on " + ctx.ownerBinary, true,
                        varargs);
                    picked = true;
                } catch (const Fail&) {
                    if (ctx.outerBinary.empty() &&
                        ctx.outerChain.empty())
                        throw;
                }
            }
            if (picked) {
                if (member.isStatic)
                    return emitInvoke(member, -1, "", args, varargs);
                if (ctx.isStatic && !ctx.ownerIsProxy)
                    fail("this-in-static",
                         "instance method " + name +
                             " from static leaf");
                return emitInvoke(member, thisReg, thisDesc, args,
                                  varargs);
            }
            // Enclosing instance method through the this$0 chain
            // (anonymous/inner/lambda body calling an outer
            // method unqualified).
            if (!ctx.outerBinary.empty() || !ctx.outerChain.empty()) {
                for (const auto& outer : outerChainRegs()) {
                    std::vector<MemberInfo> outerCandidates =
                        (*lookupMembers(outer.first, name, false));
                    if (outerCandidates.empty()) continue;
                    try {
                        MemberInfo outerMember = pickOverload(
                            outerCandidates, args,
                            name + " on " + outer.first, true,
                            varargs);
                        if (outerMember.isStatic)
                            return emitInvoke(outerMember, -1, "",
                                              args, varargs);
                        return emitInvoke(outerMember, outer.second,
                                          classDesc(outer.first),
                                          args, varargs);
                    } catch (const Fail&) {
                        continue;
                    }
                }
            }
            if (!ctx.staticFallbackBinary.empty()) {
                std::vector<MemberInfo> fallbackCandidates;
                for (const MemberInfo& m : (*lookupMembers(
                         ctx.staticFallbackBinary, name, false)))
                    if (m.isStatic) fallbackCandidates.push_back(m);
                if (!fallbackCandidates.empty()) {
                    MemberInfo fallbackMember = pickOverload(
                        fallbackCandidates, args,
                        name + " on " + ctx.staticFallbackBinary,
                        true, varargs);
                    return emitInvoke(fallbackMember, -1, "", args,
                                      varargs);
                }
            }
            // Static-imported method (Java frontend).
            for (const auto& imp : ctx.staticImports) {
                if (imp.second != "*" && imp.second != name)
                    continue;
                std::vector<MemberInfo> imported;
                for (const MemberInfo& m :
                     (*lookupMembers(imp.first, name, false)))
                    if (m.isStatic) imported.push_back(m);
                if (imported.empty()) continue;
                bool importedVarargs = false;
                MemberInfo importedMember = pickOverload(
                    imported, args, name + " on " + imp.first, true,
                    importedVarargs);
                return emitInvoke(importedMember, -1, "", args,
                                  importedVarargs);
            }
            fail("unresolved-method",
                 "no method " + name + " on owner " +
                     ctx.ownerBinary);
        }
        if (e.object->kind == TJExprKind::Ref &&
            e.object->refKind == TJRefKind::Name) {
            // #方法名(args): .t method of the owner class.
            std::string name = e.object->refText;
            std::vector<Value> args = compileArgs(e.args);
            std::vector<MemberInfo> candidates =
                (*lookupMembers(ctx.ownerBinary, name, false));
            if (!candidates.empty()) {
                bool varargs = false;
                try {
                    MemberInfo member;
                    try {
                        member = pickOverload(
                            candidates, args,
                            "#" + name + " on " + ctx.ownerBinary,
                            true, varargs);
                    } catch (const Fail&) {
                        // Proxy holder form: the receiver is the
                        // first parameter of a static holder
                        // method; #方法(args) inside the leaf
                        // supplies it implicitly.
                        if (!inInstanceContext()) throw;
                        Value self;
                        self.reg = thisReg;
                        self.desc = thisDesc;
                        std::vector<Value> prefixed{self};
                        for (const Value& a : args)
                            prefixed.push_back(a);
                        member = pickOverload(
                            candidates, prefixed,
                            "#" + name + " on " + ctx.ownerBinary,
                            true, varargs);
                        args = prefixed;
                    }
                    if (member.isStatic)
                        return emitInvoke(member, -1, "", args,
                                          varargs);
                    if (ctx.isStatic && !ctx.ownerIsProxy &&
                        ctx.outerChain.empty())
                        fail("this-in-static",
                             "instance method #" + name +
                                 " from static leaf");
                    if (!ctx.isStatic || ctx.ownerIsProxy)
                        return emitInvoke(member, thisReg, thisDesc,
                                          args, varargs);
                } catch (const Fail&) {
                    if (ctx.outerChain.empty() &&
                        ctx.outerBinary.empty())
                        throw;
                }
            }
            // Inside an anonymous/nested class, #事件 refers to
            // the enclosing .t class's event method (Tiecode
            // semantics): dispatch on the outer instance.
            for (const auto& outer : outerChainRegs()) {
                std::vector<MemberInfo> outerCandidates =
                    (*lookupMembers(outer.first, name, false));
                if (outerCandidates.empty()) continue;
                bool varargs = false;
                try {
                    MemberInfo member = pickOverload(
                        outerCandidates, args,
                        "#" + name + " on " + outer.first, true,
                        varargs);
                    if (member.isStatic)
                        return emitInvoke(member, -1, "", args,
                                          varargs);
                    return emitInvoke(member, outer.second,
                                      classDesc(outer.first), args,
                                      varargs);
                } catch (const Fail&) {
                    continue;
                }
            }
            fail("unresolved-method",
                 "no method #" + name + " on owner " +
                     ctx.ownerBinary);
        }
        if (e.object->kind == TJExprKind::Ref &&
            (e.object->refKind == TJRefKind::Set ||
             e.object->refKind == TJRefKind::Get)) {
            // #set<属性>(v) / #get<属性>(): property accessor on
            // this, declared on the peer under the property name.
            std::string name = e.object->refText;
            size_t dot = name.rfind('.');
            if (dot != std::string::npos)
                name = name.substr(dot + 1);
            std::vector<Value> args = compileArgs(e.args);
            std::vector<MemberInfo> candidates;
            for (const MemberInfo& m :
                 (*lookupMembers(ctx.ownerBinary, name, false))) {
                MethodSig sig = parseMethodDesc(m.descriptor);
                bool wantSet =
                    e.object->refKind == TJRefKind::Set;
                if (wantSet && sig.params.size() == 1)
                    candidates.push_back(m);
                if (!wantSet && sig.params.empty() &&
                    sig.ret != "V")
                    candidates.push_back(m);
            }
            if (candidates.empty())
                fail("hash-ref", "#" +
                                     std::string(
                                         e.object->refKind ==
                                                 TJRefKind::Set
                                             ? "set<"
                                             : "get<") +
                                     e.object->refText + ">");
            bool varargs = false;
            MemberInfo member = pickOverload(
                candidates, args, name + " property", true, varargs);
            if (member.isStatic)
                return emitInvoke(member, -1, "", args, varargs);
            return emitInvoke(member, thisReg, thisDesc, args,
                              varargs);
        }
        if (e.object->kind == TJExprKind::Ref &&
            e.object->refKind == TJRefKind::Mem) {
            // #mem<类.方法>(args): .t method on the peer class.
            std::vector<std::string> segments;
            if (!flattenChain(e.object->refInner, segments) ||
                segments.size() != 2)
                fail("hash-ref", "#mem call form " + e.object->refText);
            auto cit = ctx.tClassBinary->find(segments[0]);
            if (cit == ctx.tClassBinary->end()) {
                // #mem<参数.方法>(args) / #mem<字段.方法>(args):
                // the owner segment names a value (parameter or
                // .t field), and the method is its .t method.
                Value receiver;
                bool haveReceiver = false;
                auto lit = locals.find(segments[0]);
                if (lit != locals.end()) {
                    receiver.reg = lit->second.reg;
                    receiver.desc = lit->second.desc;
                    receiver.genericElem = lit->second.genericElem;
                    haveReceiver = true;
                } else {
                    auto tf = ctx.tFieldsOrEmpty().find(segments[0]);
                    if (tf != ctx.tFieldsOrEmpty().end()) {
                        receiver = tFieldRead(segments[0], tf->second);
                        haveReceiver = true;
                    }
                }
                if (!haveReceiver)
                    fail("unresolved-type",
                         "#mem owner " + segments[0]);
                std::string receiverBinary =
                    binaryOfDesc(receiver.desc);
                if (receiverBinary.empty())
                    fail("receiver-unknown",
                         "#mem<" + e.object->refText + "> on " +
                             receiver.desc);
                std::vector<Value> args = compileArgs(e.args);
                std::vector<MemberInfo> candidates = (*lookupMembers(
                    receiverBinary, segments[1], false));
                if (candidates.empty())
                    fail("unresolved-method",
                         "#mem<" + e.object->refText + ">");
                bool varargs = false;
                MemberInfo member = pickOverload(
                    candidates, args,
                    "#mem<" + e.object->refText + ">", true,
                    varargs);
                if (member.isStatic)
                    return emitInvoke(member, -1, "", args,
                                      varargs);
                return emitInvoke(member, receiver.reg,
                                  receiver.desc, args, varargs, 0,
                                  receiver.genericElem);
            }
            std::vector<Value> args = compileArgs(e.args);
            std::vector<MemberInfo> candidates =
                (*lookupMembers(cit->second, segments[1], false));
            if (candidates.empty())
                fail("unresolved-method",
                     "#mem<" + e.object->refText + ">");
            bool varargs = false;
            MemberInfo member = pickOverload(
                candidates, args, "#mem<" + e.object->refText + ">",
                true, varargs);
            if (member.isStatic)
                return emitInvoke(member, -1, "", args, varargs);
            return emitInvoke(member, thisReg, thisDesc, args, varargs);
        }
        if (e.object->kind != TJExprKind::Field)
            fail("unsupported-shape", "call callee form");
        const std::string name = e.object->name;
        TJExprPtr receiver = e.object->object;
        if (receiver && receiver->kind == TJExprKind::Super) {
            std::vector<Value> args = compileArgs(e.args);
            std::string super = superBinary();
            std::vector<MemberInfo> candidates =
                (*lookupMembers(super, name, false));
            if (candidates.empty())
                fail("unresolved-method",
                     "no super method " + name + " on " + super);
            bool varargs = false;
            MemberInfo member = pickOverload(
                candidates, args, "super." + name, true, varargs);
            return emitInvoke(member, thisReg, thisDesc, args, varargs,
                              0x6f);  // invoke-super
        }
        // Static call through a class-name chain: Color.parseColor(x),
        // android.graphics.Color.red(x), Outer.Inner.make(x).
        std::vector<std::string> segments;
        if (flattenChain(receiver, segments) && !segments.empty() &&
            !locals.count(segments[0])) {
            for (size_t take = segments.size(); take >= 1; take--) {
                std::string dotted;
                for (size_t i = 0; i < take; i++) {
                    if (i) dotted += ".";
                    dotted += segments[i];
                }
                std::string binary;
                if (!tryResolveTypeName(dotted, binary)) continue;
                std::string cur = binary;
                bool ok = true;
                for (size_t i = take; i < segments.size(); i++) {
                    std::string nested = cur + "$" + segments[i];
                    if (viewOf(nested)->found) cur = nested;
                    else { ok = false; break; }
                }
                if (!ok) continue;
                std::vector<Value> args = compileArgs(e.args);
                std::vector<MemberInfo> candidates;
                for (const MemberInfo& m :
                     (*lookupMembers(cur, name, false)))
                    if (m.isStatic) candidates.push_back(m);
                if (candidates.empty())
                    fail("unresolved-method",
                         "no static method " + name + " on " + cur);
                bool varargs = false;
                MemberInfo member = pickOverload(
                    candidates, args, name + " on " + cur, true,
                    varargs);
                return emitInvoke(member, -1, "", args, varargs);
            }
            // tdr.util.TDRSender (the Tiecode host debug
            // sender behind 调试操作.发送调试信息) is
            // synthesised by the driver when the program
            // imports/proxies it, and a user-supplied
            // --dependency definition resolves in the loop
            // above; reaching here means @code named the
            // class with no @导入Java/@指代类 declaration, so
            // name the missing declaration instead of a bare
            // unresolved name.
            std::string dotted;
            for (size_t i = 0; i < segments.size(); i++) {
                if (i) dotted += ".";
                dotted += segments[i];
            }
            if (dotted == "tdr.util.TDRSender")
                fail("upstream-missing",
                     "tdr.util.TDRSender." + name +
                         " has no @导入Java(\"tdr.util."
                         "TDRSender\") declaration in this "
                         "program (the compiler synthesises "
                         "the Tiecode host debug sender when "
                         "it is declared; "
                         "调试操作.发送调试信息 already "
                         "declares it)");
        }
        Value object = expr(receiver);
        std::vector<Value> args = compileArgs(e.args);
        if (!object.classRef.empty()) {
            std::vector<MemberInfo> candidates;
            for (const MemberInfo& m :
                 (*lookupMembers(object.classRef, name, false)))
                if (m.isStatic) candidates.push_back(m);
            if (candidates.empty())
                fail("unresolved-method",
                     "no static method " + name + " on " +
                         object.classRef);
            bool varargs = false;
            MemberInfo member = pickOverload(
                candidates, args, name + " on " + object.classRef,
                true, varargs);
            return emitInvoke(member, -1, "", args, varargs);
        }
        std::string objectBinary = binaryOfDesc(object.desc);
        if (objectBinary.empty()) {
            // Array clone() and friends resolve on Object.
            if (!object.desc.empty() && object.desc[0] == '[')
                objectBinary = "java/lang/Object";
            else
                fail("receiver-unknown",
                     "method " + name + " on non-object " +
                         object.desc);
        }
        std::vector<MemberInfo> candidates =
            (*lookupMembers(objectBinary, name, false));
        if (candidates.empty()) {
            // Upstream-missing API (placeholders3):
            // ItemTouchHelper has no cancel() in the bundled
            // recyclerview-1.2.1 (verified with javap against
            // the AAR classes.jar; only attachToRecyclerView/
            // startDrag/startSwipe). The bundled basic
            // library's 高级列表项目触摸辅助器.取消项目操作
            // no longer calls it (true implementation in
            // stdlib-t: tracked selected holder + synthetic
            // ACTION_CANCEL dispatch + threshold guard), but
            // a direct touchHelper.cancel() in user @code or
            // an upstream rope-package copy still names a
            // nonexistent API. Name it upstream-missing so a
            // reachable call fails closed by name at the APK
            // gate; a supplied dependency that does provide
            // cancel() resolves above and never reaches here.
            if (name == "cancel" &&
                objectBinary ==
                    "androidx/recyclerview/widget/"
                    "ItemTouchHelper")
                fail("upstream-missing",
                     "androidx.recyclerview.widget."
                     "ItemTouchHelper.cancel() does not exist "
                     "in the bundled recyclerview-1.2.1 "
                     "(use 高级列表项目触摸辅助器."
                     "取消项目操作, which composes the "
                     "public API, instead)");
            fail("unresolved-method",
                 "no method " + name + " on " + objectBinary);
        }
        bool varargs = false;
        MemberInfo member;
        try {
            member = pickOverload(candidates, args,
                                  name + " on " + objectBinary,
                                  true, varargs);
        } catch (const Fail&) {
            // True implementation (placeholders3):
            // 可扩展文本构建器.插入字符代码 calls
            // SpannableStringBuilder.insert(int, int) for a
            // character code, but that overload does not
            // exist (javap on android.jar: only
            // insert(int, CharSequence) and
            // insert(int, CharSequence, int, int); the
            // author modelled it on StringBuilder's
            // append(int codePoint)). Compose the public
            // API with code-point semantics:
            // insert(index, new String(Character.toChars(
            // codePoint))) -- supplementary code points
            // insert as a surrogate pair, an invalid code
            // point throws IllegalArgumentException from
            // toChars, exactly the StringBuilder contract.
            // Only when no exact (I,I) overload resolved
            // above, so a future platform overload wins.
            if (name == "insert" && args.size() == 2 &&
                args[0].desc == "I" && args[1].desc == "I" &&
                (objectBinary ==
                     "android/text/SpannableStringBuilder" ||
                 objectBinary == "android/text/Editable")) {
                const MemberInfo* insertMember = nullptr;
                for (const MemberInfo& cand : candidates) {
                    MethodSig sig =
                        parseMethodDesc(cand.descriptor);
                    if (!cand.isStatic &&
                        sig.params.size() == 2 &&
                        sig.params[0] == "I" &&
                        sig.params[1] ==
                            "Ljava/lang/CharSequence;")
                        insertMember = &cand;
                }
                const MemberInfo* toChars = nullptr;
                for (const MemberInfo& cand :
                     (*lookupMembers("java/lang/Character",
                                     "toChars", false)))
                    if (cand.isStatic &&
                        cand.descriptor == "(I)[C")
                        toChars = &cand;
                const MemberInfo* stringCtor = nullptr;
                for (const MemberInfo& cand :
                     (*lookupMembers("java/lang/String",
                                     "<init>", false)))
                    if (cand.owner == "java/lang/String" &&
                        cand.descriptor == "([C)V")
                        stringCtor = &cand;
                if (insertMember && toChars && stringCtor) {
                    MemberInfo insertCopy = *insertMember;
                    MemberInfo toCharsCopy = *toChars;
                    MemberInfo ctorCopy = *stringCtor;
                    Value chars = emitInvoke(
                        toCharsCopy, -1, "", {args[1]}, false);
                    Value text =
                        makeValue("Ljava/lang/String;");
                    unit(static_cast<uint16_t>(
                        0x22 | (text.reg << 8)));
                    fixup(DexRefFixup::Kind::Type, "", "",
                          "Ljava/lang/String;");
                    emitInvoke(ctorCopy, text.reg, text.desc,
                               {chars}, false);
                    return emitInvoke(
                        insertCopy, object.reg, object.desc,
                        {args[0], text}, false, 0,
                        object.genericElem);
                }
            }
            // Proxy holder form (receiver-prefixed static).
            bool prefixedForm = false;
            for (const MemberInfo& cand : candidates) {
                if (!cand.isStatic) continue;
                MethodSig sig = parseMethodDesc(cand.descriptor);
                if (sig.params.size() == args.size() + 1 &&
                    conversionCost(object, sig.params[0]) >= 0)
                    prefixedForm = true;
            }
            if (!prefixedForm) throw;
            std::vector<Value> prefixed{object};
            for (const Value& a : args) prefixed.push_back(a);
            member = pickOverload(candidates, prefixed,
                                  name + " on " + objectBinary,
                                  true, varargs);
            args = prefixed;
        }
        if (member.isStatic)
            return emitInvoke(member, -1, "", args, varargs);
        return emitInvoke(member, object.reg, object.desc, args,
                          varargs, 0, object.genericElem);
    }
    Value newValue(const TJExpr& e) {
        if (!e.anonMethods.empty() || !e.anonMembers.empty())
            return generateAnonClass(e);
        std::string desc = typeDescOf(e.type);
        std::string binary = binaryOfDesc(desc);
        if (binary.empty())
            fail("unsupported-shape", "new of non-class " + desc);
        if (viewOf(binary)->isEnum && binary != currentBinary())
            fail("private-access",
                 "enum " + binary +
                     " cannot be instantiated outside its own "
                     "class initializer");
        Value object = makeValue(desc);
        std::vector<MemberInfo> candidates;
        for (const MemberInfo& m : (*lookupMembers(binary, "<init>", false)))
            if (m.owner == binary) candidates.push_back(m);
        if (candidates.empty())
            fail("unresolved-method", "no constructor on " + binary);
        // A private constructor of a nestmate class is reached
        // through a factory accessor on that class (DEX has no
        // nestmate access); defer new-instance until the
        // constructor is picked so the factory path emits no
        // uninitialized object. The common path keeps the
        // original new-instance-before-arguments order.
        bool mayFactory = false;
        for (const MemberInfo& m : candidates)
            if (privateCrossClass(m)) mayFactory = true;
        if (!mayFactory) {
            unit(static_cast<uint16_t>(0x22 | (object.reg << 8)));
            fixup(DexRefFixup::Kind::Type, "", "", desc);
        }
        std::vector<Value> args = compileArgs(e.args);
        bool varargs = false;
        MemberInfo ctor;
        bool picked = false;
        auto localIt = localClasses.find(binary);
        if (localIt != localClasses.end()) {
            std::vector<Value> prefixed;
            if (localIt->second.outer) {
                Value outer;
                outer.reg = thisReg;
                outer.desc = classDesc(ctx.ownerBinary);
                prefixed.push_back(outer);
            }
            for (const auto& kv : localIt->second.captures)
                prefixed.push_back(captureValue(kv.first, kv.second));
            for (const Value& a : args) prefixed.push_back(a);
            ctor = pickOverload(candidates, prefixed,
                                binary + " constructor", true,
                                varargs);
            args = prefixed;
            picked = true;
        }
        // Non-static inner class: the generated constructor's
        // first parameter is the enclosing instance. When the
        // creation site is inside that outer class (or a class
        // nested in it), prepend `this`/this$0 like javac.
        if (binary.find('$') != std::string::npos &&
            inInstanceContext()) {
            std::vector<std::pair<std::string, int>> scopes;
            scopes.push_back({ctx.ownerBinary, thisReg});
            if (!ctx.outerBinary.empty() || !ctx.outerChain.empty())
                for (const auto& outer : outerChainRegs())
                    scopes.push_back(outer);
            for (const auto& scope : scopes) {
                std::string outerDesc = classDesc(scope.first);
                bool wantsOuter = false;
                for (const MemberInfo& cand : candidates) {
                    MethodSig sig = parseMethodDesc(cand.descriptor);
                    if (!sig.params.empty() &&
                        sig.params[0] == outerDesc)
                        wantsOuter = true;
                }
                if (!wantsOuter) continue;
                std::vector<Value> prefixed;
                Value outerValue;
                outerValue.reg = scope.second;
                outerValue.desc = outerDesc;
                prefixed.push_back(outerValue);
                for (const Value& a : args) prefixed.push_back(a);
                try {
                    ctor = pickOverload(candidates, prefixed,
                                        binary + " constructor",
                                        true, varargs);
                    args = prefixed;
                    picked = true;
                    break;
                } catch (const Fail&) {
                    continue;
                }
            }
        }
        if (!picked)
            ctor = pickOverload(candidates, args,
                                binary + " constructor", true,
                                varargs);
        if (privateCrossClass(ctor)) {
            if (!sameNest(ctor.owner)) failPrivateAccess(ctor);
            MethodSig csig = parseMethodDesc(ctor.descriptor);
            std::string accessorDesc = "(";
            for (const std::string& pd : csig.params)
                accessorDesc += pd;
            accessorDesc += ")" + desc;
            MemberInfo accessor = requestAccessor(
                "ctor-factory", ctor, accessorDesc);
            return emitInvoke(accessor, -1, "", args, varargs);
        }
        if (mayFactory) {
            unit(static_cast<uint16_t>(0x22 | (object.reg << 8)));
            fixup(DexRefFixup::Kind::Type, "", "", desc);
        }
        emitInvoke(ctor, object.reg, desc, args, varargs, 0x70);
        return object;
    }
    Value newArrayValue(const TJExpr& e) {
        std::string desc = typeDescOf(e.type);
        // e.type carries the element type; arrayDims on the type ref
        // plus arraySizes give the shape. Normalise: descriptor of
        // the created array.
        std::string arrayDesc = desc;
        if (arrayDesc.empty() || arrayDesc[0] != '[') {
            int dims = static_cast<int>(e.arraySizes.size());
            if (dims == 0) dims = 1;
            arrayDesc = std::string(static_cast<size_t>(dims), '[') + desc;
        }
        if (!e.arrayInit.empty()) {
            std::string elemDesc = arrayDesc.substr(1);
            int sizeReg = alloc(1);
            constInt(sizeReg, static_cast<int32_t>(e.arrayInit.size()));
            Value array = makeValue(arrayDesc);
            emitNewArray(array.reg, sizeReg, arrayDesc);
            for (size_t i = 0; i < e.arrayInit.size(); i++) {
                Value elem = expr(e.arrayInit[i]);
                int idxReg = alloc(1);
                constInt(idxReg, static_cast<int32_t>(i));
                int valReg = convert(elem, elemDesc, "array element");
                emitArrayStore(array.reg, idxReg, valReg, elemDesc);
            }
            return array;
        }
        bool allEmpty = true;
        for (const TJExprPtr& sizeExpr : e.arraySizes)
            if (sizeExpr) allEmpty = false;
        if (allEmpty) {
            // new int[]{} -- zero-length array.
            int sizeReg = alloc(1);
            constInt(sizeReg, 0);
            Value array = makeValue(arrayDesc);
            emitNewArray(array.reg, sizeReg, arrayDesc);
            return array;
        }
        if (!e.arraySizes[0])
            fail("unsupported-shape", "array creation dimension form");
        Value size = converted(expr(e.arraySizes[0]), "I", "array size");
        Value array = makeValue(arrayDesc);
        emitNewArray(array.reg, size.reg, arrayDesc);
        if (e.arraySizes.size() > 1) {
            // new T[a][b]...: fill each outer slot with a nested
            // creation (dimensions after an empty one stay null,
            // matching Java).
            if (e.arraySizes[1]) {
                int arrayReg = saveToLocal(array, arrayDesc,
                                           "multi-dim array");
                int lenReg = saveToLocal(size, "I", "array size");
                int idxReg = alloc(1);
                localsEnd = nextTemp;
                constInt(idxReg, 0);
                int top = newLabel(), done = newLabel();
                markLabel(top);
                moveReg(0, idxReg, "I");
                moveReg(1, lenReg, "I");
                ifTest(0x35, 0, 1, done);  // if-ge
                TJExpr inner = e;
                inner.arraySizes.erase(inner.arraySizes.begin());
                Value innerArray = newArrayValue(inner);
                emitArrayStore(arrayReg, idxReg, innerArray.reg,
                               arrayDesc.substr(1));
                Value idxVal;
                idxVal.reg = idxReg;
                idxVal.desc = "I";
                Value one = makeValue("I");
                constInt(one.reg, 1);
                Value next = binaryOp("+", idxVal, one);
                moveReg(idxReg, next.reg, "I");
                gotoLabel(top);
                markLabel(done);
                array.reg = arrayReg;
            }
        }
        return array;
    }

    // Lvalue for assignment / ++ / --.
    struct Lvalue {
        enum Kind { Local, Field, Index, TField } kind = Local;
        int reg = -1;              // Local
        std::string desc;
        MemberInfo field;          // Field
        int objectReg = -1;        // Field / Index array reg
        int indexReg = -1;         // Index
        std::string tFieldName;    // TField
    };
    Lvalue lvalue(const TJExprPtr& e) {
        if (!e) fail("unsupported-shape", "assignment target");
        if (e->kind == TJExprKind::Ident) {
            auto lit = locals.find(e->name);
            if (lit != locals.end()) {
                Lvalue lv;
                lv.kind = Lvalue::Local;
                lv.reg = lit->second.reg;
                lv.desc = lit->second.desc;
                return lv;
            }
            for (const MemberInfo& f :
                 (*lookupMembers(ctx.ownerBinary, e->name, true))) {
                Lvalue lv;
                lv.kind = Lvalue::Field;
                lv.field = f;
                lv.desc = f.descriptor;
                lv.objectReg = f.isStatic ? -1 : thisReg;
                return lv;
            }
            auto cap = ctx.captures.find(e->name);
            if (cap != ctx.captures.end()) {
                Lvalue lv;
                lv.kind = Lvalue::Field;
                lv.field.owner = ctx.ownerBinary;
                lv.field.name = "val$" + e->name;
                lv.field.descriptor = cap->second;
                lv.field.isField = true;
                lv.desc = cap->second;
                lv.objectReg = thisReg;
                return lv;
            }
            if (!ctx.outerBinary.empty() || !ctx.outerChain.empty()) {
                for (const auto& outer : outerChainRegs())
                    for (const MemberInfo& f :
                         (*lookupMembers(outer.first, e->name, true))) {
                        Lvalue lv;
                        lv.kind = Lvalue::Field;
                        lv.field = f;
                        lv.desc = f.descriptor;
                        lv.objectReg =
                            f.isStatic ? -1 : outer.second;
                        return lv;
                    }
            }
            // Static fallback class field (static nested class
            // assigning an outer static, holder/target statics),
            // mirroring identValue's read path.
            if (!ctx.staticFallbackBinary.empty())
                for (const MemberInfo& f : (*lookupMembers(
                         ctx.staticFallbackBinary, e->name, true))) {
                    if (!f.isStatic) continue;
                    Lvalue lv;
                    lv.kind = Lvalue::Field;
                    lv.field = f;
                    lv.desc = f.descriptor;
                    lv.objectReg = -1;
                    return lv;
                }
            // Static-imported field assignment (Java frontend).
            for (const auto& imp : ctx.staticImports) {
                if (imp.second != "*" && imp.second != e->name)
                    continue;
                for (const MemberInfo& f :
                     (*lookupMembers(imp.first, e->name, true))) {
                    if (!f.isStatic) continue;
                    Lvalue lv;
                    lv.kind = Lvalue::Field;
                    lv.field = f;
                    lv.desc = f.descriptor;
                    lv.objectReg = -1;
                    return lv;
                }
            }
            auto tf = ctx.tFieldsOrEmpty().find(e->name);
            if (tf != ctx.tFieldsOrEmpty().end()) {
                Lvalue lv;
                lv.kind = Lvalue::TField;
                lv.tFieldName = e->name;
                lv.desc = tf->second;
                return lv;
            }
            auto otf = ctx.outerTFieldsOrEmpty().find(e->name);
            if (otf != ctx.outerTFieldsOrEmpty().end()) {
                Lvalue lv;
                lv.kind = Lvalue::TField;
                lv.tFieldName = e->name;
                lv.desc = otf->second;
                return lv;
            }
            fail("unresolved-name", "assignment to unresolved " + e->name);
        }
        if (e->kind == TJExprKind::Ref &&
            e->refKind == TJRefKind::Name) {
            auto tf = ctx.tFieldsOrEmpty().find(e->refText);
            if (tf != ctx.tFieldsOrEmpty().end()) {
                Lvalue lv;
                lv.kind = Lvalue::TField;
                lv.tFieldName = e->refText;
                lv.desc = tf->second;
                return lv;
            }
            auto otf = ctx.outerTFieldsOrEmpty().find(e->refText);
            if (otf != ctx.outerTFieldsOrEmpty().end()) {
                Lvalue lv;
                lv.kind = Lvalue::TField;
                lv.tFieldName = e->refText;
                lv.desc = otf->second;
                return lv;
            }
            auto lit = locals.find(e->refText);
            if (lit != locals.end()) {
                Lvalue lv;
                lv.kind = Lvalue::Local;
                lv.reg = lit->second.reg;
                lv.desc = lit->second.desc;
                return lv;
            }
            fail("hash-ref", "assignment to unresolved #" + e->refText);
        }
        if (e->kind == TJExprKind::Field) {
            if (!e->name.empty() && e->name[0] == '#') {
                std::string name = e->name.substr(1);
                if (e->object &&
                    e->object->kind != TJExprKind::This) {
                    Value receiver = expr(e->object);
                    std::string receiverBinary =
                        binaryOfDesc(receiver.desc);
                    if (!receiverBinary.empty()) {
                        for (const MemberInfo& f : (*lookupMembers(
                                 receiverBinary, name, true))) {
                            Lvalue lv;
                            lv.kind = Lvalue::Field;
                            lv.field = f;
                            lv.desc = f.descriptor;
                            lv.objectReg =
                                f.isStatic ? -1 : receiver.reg;
                            return lv;
                        }
                        std::string setter = "nativeSet" + name;
                        for (const MemberInfo& m : (*lookupMembers(
                                 receiverBinary, setter, false))) {
                            Lvalue lv;
                            lv.kind = Lvalue::TField;
                            lv.tFieldName = name;
                            lv.desc =
                                parseMethodDesc(m.descriptor)
                                    .params.back();
                            lv.objectReg = receiver.reg;
                            lv.field = m;
                            return lv;
                        }
                    }
                }
                auto tf = ctx.tFieldsOrEmpty().find(name);
                if (tf != ctx.tFieldsOrEmpty().end()) {
                    Lvalue lv;
                    lv.kind = Lvalue::TField;
                    lv.tFieldName = name;
                    lv.desc = tf->second;
                    return lv;
                }
                auto otf = ctx.outerTFieldsOrEmpty().find(name);
                if (otf != ctx.outerTFieldsOrEmpty().end()) {
                    Lvalue lv;
                    lv.kind = Lvalue::TField;
                    lv.tFieldName = name;
                    lv.desc = otf->second;
                    return lv;
                }
                fail("unresolved-field",
                     "no field #" + name + " on " + ctx.ownerBinary);
            }
            if (e->object &&
                e->object->kind == TJExprKind::Super) {
                std::string super = superBinary();
                for (const MemberInfo& f :
                     (*lookupMembers(super, e->name, true))) {
                    Lvalue lv;
                    lv.kind = Lvalue::Field;
                    lv.field = f;
                    lv.desc = f.descriptor;
                    lv.objectReg = f.isStatic ? -1 : thisReg;
                    return lv;
                }
                fail("unresolved-field",
                     "no super field " + e->name + " on " + super);
            }
            Value object = expr(e->object);
            if (!object.classRef.empty()) {
                for (const MemberInfo& f :
                     (*lookupMembers(object.classRef, e->name, true))) {
                    if (!f.isStatic) continue;
                    Lvalue lv;
                    lv.kind = Lvalue::Field;
                    lv.field = f;
                    lv.desc = f.descriptor;
                    lv.objectReg = -1;
                    return lv;
                }
                fail("unresolved-field",
                     "no static field " + e->name + " on " +
                         object.classRef);
            }
            std::string objectBinary = binaryOfDesc(object.desc);
            if (objectBinary.empty())
                fail("receiver-unknown",
                     "field assignment on " + object.desc);
            std::vector<MemberInfo> fields =
                (*lookupMembers(objectBinary, e->name, true));
            if (fields.empty())
                fail("unresolved-field",
                     "no field " + e->name + " on " + objectBinary);
            Lvalue lv;
            lv.kind = Lvalue::Field;
            lv.field = fields[0];
            lv.desc = fields[0].descriptor;
            lv.objectReg = fields[0].isStatic ? -1 : object.reg;
            return lv;
        }
        if (e->kind == TJExprKind::Index) {
            Value array = expr(e->object);
            Value idx = converted(expr(e->index), "I", "array index");
            Lvalue lv;
            lv.kind = Lvalue::Index;
            lv.objectReg = array.reg;
            lv.indexReg = idx.reg;
            lv.desc = array.desc.size() > 1 ? array.desc.substr(1)
                                            : "Ljava/lang/Object;";
            return lv;
        }
        fail("unsupported-shape", "assignment target form");
    }
    Value loadLvalue(const Lvalue& lv) {
        switch (lv.kind) {
            case Lvalue::Local: {
                Value v;
                v.reg = lv.reg;
                v.desc = lv.desc;
                return v;
            }
            case Lvalue::Field:
                return emitFieldRead(lv.field, lv.objectReg);
            case Lvalue::Index:
                return emitArrayLoad(lv.objectReg, lv.indexReg, lv.desc);
            case Lvalue::TField: {
                // Explicit-receiver .t field (fw.#ViewContainer):
                // the assignment result load must read through
                // the same receiver, not the implicit this
                // (a static leaf has no this to read through).
                if (!lv.field.name.empty() && lv.objectReg >= 0) {
                    std::string getter =
                        "nativeGet" + lv.tFieldName;
                    for (const MemberInfo& m :
                         (*lookupMembers(lv.field.owner, getter,
                                         false))) {
                        if (m.isStatic) {
                            MethodSig sig =
                                parseMethodDesc(m.descriptor);
                            if (sig.params.size() == 1) {
                                Value receiver;
                                receiver.reg = lv.objectReg;
                                receiver.desc = sig.params[0];
                                return emitInvoke(m, -1, "",
                                                  {receiver},
                                                  false);
                            }
                            return emitInvoke(m, -1, "", {},
                                              false);
                        }
                        return emitInvoke(
                            m, lv.objectReg,
                            classDesc(lv.field.owner), {}, false);
                    }
                }
                return tFieldRead(lv.tFieldName, lv.desc);
            }
        }
        fail("internal", "lvalue kind");
    }
    void storeLvalue(const Lvalue& lv, const Value& value) {
        switch (lv.kind) {
            case Lvalue::Local: {
                int convertedReg =
                    convert(value, lv.desc, "assignment", true);
                moveReg(lv.reg, convertedReg, lv.desc);
                return;
            }
            case Lvalue::Field:
                emitFieldWrite(lv.field, lv.objectReg, value);
                return;
            case Lvalue::Index: {
                int convertedReg =
                    convert(value, lv.desc, "assignment", true);
                emitArrayStore(lv.objectReg, lv.indexReg, convertedReg,
                               lv.desc);
                return;
            }
            case Lvalue::TField: {
                if (!lv.field.name.empty() && lv.objectReg >= 0) {
                    // Explicit-receiver setter (fw.#字段 = v).
                    if (lv.field.isStatic) {
                        Value receiver;
                        receiver.reg = lv.objectReg;
                        receiver.desc =
                            parseMethodDesc(lv.field.descriptor)
                                .params[0];
                        emitInvoke(lv.field, -1, "",
                                   {receiver, value}, false);
                    } else {
                        emitInvoke(lv.field, lv.objectReg,
                                   classDesc(lv.field.owner),
                                   {value}, false);
                    }
                    return;
                }
                // A same-named peer field (a .t const field
                // initialized in <clinit>, e.g. 语言环境.中文)
                // is written directly; only accessor-backed
                // fields go through nativeSet.
                for (const MemberInfo& f : (*lookupMembers(
                         ctx.ownerBinary, lv.tFieldName, true))) {
                    if (f.isStatic) {
                        emitFieldWrite(f, -1, value);
                        return;
                    }
                    if (!ctx.isStatic || ctx.ownerIsProxy) {
                        emitFieldWrite(f, thisReg, value);
                        return;
                    }
                }
                std::string setter = "nativeSet" + lv.tFieldName;
                for (const MemberInfo& m :
                     (*lookupMembers(ctx.ownerBinary, setter, false))) {
                    if (m.isStatic) {
                        MethodSig sig =
                            parseMethodDesc(m.descriptor);
                        if (sig.params.size() == 2 &&
                            inInstanceContext()) {
                            Value self;
                            self.reg = thisReg;
                            self.desc = thisDesc;
                            emitInvoke(m, -1, "", {self, value},
                                       false);
                        } else {
                            emitInvoke(m, -1, "", {value}, false);
                        }
                        return;
                    }
                    if (!ctx.isStatic || ctx.ownerIsProxy) {
                        emitInvoke(m, thisReg, thisDesc, {value},
                                   false);
                        return;
                    }
                }
                if (!ctx.outerBinary.empty() ||
                    !ctx.outerChain.empty()) {
                    for (const auto& outer : outerChainRegs()) {
                        for (const MemberInfo& f : (*lookupMembers(
                                 outer.first, lv.tFieldName, true))) {
                            emitFieldWrite(
                                f, f.isStatic ? -1 : outer.second,
                                value);
                            return;
                        }
                        for (const MemberInfo& m : (*lookupMembers(
                                 outer.first, setter, false))) {
                            if (m.isStatic)
                                emitInvoke(m, -1, "", {value},
                                           false);
                            else
                                emitInvoke(m, outer.second,
                                           classDesc(outer.first),
                                           {value}, false);
                            return;
                        }
                    }
                }
                fail("t-field", ".t field " + lv.tFieldName +
                                    " has no peer setter in this leaf");
            }
        }
    }
    Value assignValue(const TJExpr& e) {
        Lvalue lv = lvalue(e.lhs);
        if (e.op == "=") {
            // Bare array initializer takes the target type
            // (field initializer `int[] A = {1, 2}` reaches here
            // as a synthesized assignment in <clinit>/<init>).
            Value rhs = e.rhs->kind == TJExprKind::ArrayInit
                            ? arrayInitValue(e.rhs, lv.desc)
                            : expr(e.rhs);
            if (!rhs.classRef.empty()) {
                Value cls = makeValue("Ljava/lang/Class;");
                constClass(cls.reg, classDesc(rhs.classRef));
                rhs = cls;
            }
            storeLvalue(lv, rhs);
            return loadLvalue(lv);
        }
        // Compound assignment: lv op= rhs  ==  lv = (T)(lv op rhs),
        // with String += as concatenation.
        std::string baseOp = e.op.substr(0, e.op.size() - 1);
        Value current = loadLvalue(lv);
        Value rhs = expr(e.rhs);
        Value result = binaryOp(baseOp, current, rhs);
        storeLvalue(lv, result);
        return loadLvalue(lv);
    }
    Value unaryValue(const TJExpr& e) {
        if (e.op == "++" || e.op == "--") {
            Lvalue lv = lvalue(e.object);
            Value current = loadLvalue(lv);
            Value one;
            one.desc = isWideDesc(current.desc) ? current.desc : "I";
            one.reg = alloc(descWords(one.desc));
            if (one.desc == "J") constWide(one.reg, 1);
            else if (one.desc == "D") {
                double dv = 1.0;
                uint64_t bits;
                std::memcpy(&bits, &dv, 8);
                constWide(one.reg, static_cast<int64_t>(bits));
            } else if (one.desc == "F") {
                float fv = 1.0f;
                uint32_t bits;
                std::memcpy(&bits, &fv, 4);
                constInt(one.reg, static_cast<int32_t>(bits));
            } else constInt(one.reg, 1);
            Value updated = binaryOp(e.op == "++" ? "+" : "-", current,
                                     one);
            storeLvalue(lv, updated);
            return e.isPostfix ? current : loadLvalue(lv);
        }
        Value v = expr(e.object);
        if (e.op == "+") {
            if (isIntLike(v.desc) && v.desc != "I")
                return converted(v, "I", "unary +");
            return v;
        }
        if (e.op == "!") {
            Value c = converted(v, "Z", "!");
            Value out = makeValue("Z");
            constInt(out.reg, 1);
            int done = newLabel();
            ifTestz(0x38, c.reg, done);  // if-eqz -> stays 1
            constInt(out.reg, 0);
            markLabel(done);
            return out;
        }
        if (e.op == "-" || e.op == "~") {
            std::string desc = isIntLike(v.desc) ? "I" : v.desc;
            Value c = converted(v, desc, "unary " + e.op);
            uint8_t op = 0;
            if (e.op == "-") {
                op = desc == "I" ? 0x7b : desc == "J" ? 0x7d
                     : desc == "F" ? 0x7f : 0x80;  // neg-*
            } else {
                if (desc != "I" && desc != "J")
                    fail("unsupported-shape", "~ on " + desc);
                op = desc == "I" ? 0x7c : 0x7e;  // not-*
            }
            Value out = makeValue(desc);
            op12xStaged(op, out.reg, c.reg, desc, desc);
            return out;
        }
        fail("unsupported-shape", "unary operator " + e.op);
    }
    // Binary operation on already-compiled operands.
    Value binaryOp(const std::string& op, const Value& lhsIn,
                   const Value& rhsIn) {
        Value lhs = lhsIn, rhs = rhsIn;
        if (!lhs.classRef.empty() || !rhs.classRef.empty())
            fail("unsupported-shape", "binary op over a type name");
        // Unboxing conversion in numeric contexts (Integer > int),
        // except reference equality between two wrappers.
        // Generic erasure: Callable<Integer>.call() returns
        // Object; in a numeric context javac emits check-cast to
        // Integer then unbox.
        auto fixErased = [&](Value& v, const Value& other) {
            if (v.desc != "Ljava/lang/Object;") return;
            std::string prim = isNumericDesc(other.desc)
                                   ? other.desc
                                   : unboxedDesc(other.desc);
            if (prim.empty() || prim == "Z") return;
            if (isIntLike(prim)) prim = "I";
            std::string boxed = boxedDesc(prim);
            if (boxed.empty()) return;
            Value out;
            out.desc = boxed;
            out.reg = convert(v, boxed, "generic erasure", true);
            v = out;
        };
        if (op != "==" && op != "!=") {
            fixErased(lhs, rhs);
            fixErased(rhs, lhs);
        }
        if (!(op == "==" || op == "!=") ||
            isNumericDesc(lhs.desc) || isNumericDesc(rhs.desc)) {
            std::string un = unboxedDesc(lhs.desc);
            if (!un.empty() && un != "Z")
                lhs = converted(lhs, un, "unbox");
            un = unboxedDesc(rhs.desc);
            if (!un.empty() && un != "Z")
                rhs = converted(rhs, un, "unbox");
        }
        if (op == "+" &&
            (lhs.desc == "Ljava/lang/String;" ||
             rhs.desc == "Ljava/lang/String;")) {
            Value a = stringValue(lhs);
            Value b = stringValue(rhs);
            std::vector<MemberInfo> candidates = (*lookupMembers(
                "java/lang/String", "concat", false));
            bool varargs = false;
            MemberInfo member = pickOverload(candidates, {b},
                                             "String.concat", false,
                                             varargs);
            return emitInvoke(member, a.reg, a.desc, {b}, false);
        }
        if (op == "instanceof")
            fail("unsupported-shape", "instanceof as binary op node");
        if (!isNumericDesc(lhs.desc) || !isNumericDesc(rhs.desc)) {
            // Reference equality / boolean bitwise.
            if ((op == "==" || op == "!=") && isRefDesc(lhs.desc) &&
                isRefDesc(rhs.desc)) {
                Value out = makeValue("Z");
                // Same shape as compareValue: preset true, the
                // if-test jumps over the false store when the
                // comparison holds. (The old shape preset the
                // == result and flipped on fallthrough, which
                // inverted != -- `x != null` in a compound
                // condition tested as `x == null`.)
                constInt(out.reg, 1);
                int done = newLabel();
                // if-eq / if-ne need nibble registers (22t).
                // Stage through scratch when high: use move to low
                // pair v0/v1 directly (scratch, not live here).
                moveReg(0, lhs.reg, lhs.desc);
                moveReg(1, rhs.reg, rhs.desc);
                ifTest(op == "==" ? 0x32 : 0x33, 0, 1, done);
                constInt(out.reg, 0);
                markLabel(done);
                return out;
            }
            if ((op == "&" || op == "|" || op == "^") &&
                lhs.desc == "Z" && rhs.desc == "Z") {
                Value out = makeValue("Z");
                uint8_t opcode = op == "&" ? 0x95 : op == "|" ? 0x97
                                                              : 0x96;
                op23x(opcode, out.reg, lhs.reg, rhs.reg);
                // Normalise to 0/1 (operands are already 0/1 from
                // boolean sources; & | ^ of 0/1 stays 0/1).
                return out;
            }
            fail("unsupported-shape",
                 "binary " + op + " on " + lhs.desc + " and " + rhs.desc);
        }
        bool comparison = op == "==" || op == "!=" || op == "<" ||
                          op == ">" || op == "<=" || op == ">=";
        bool shift = op == "<<" || op == ">>" || op == ">>>";
        std::string promoted = shift ? (isIntLike(lhs.desc) ? "I"
                                                            : lhs.desc)
                                     : promoteDesc(lhs.desc, rhs.desc);
        Value a = converted(lhs, promoted, "binary " + op);
        Value b = shift ? converted(rhs, "I", "shift count")
                        : converted(rhs, promoted, "binary " + op);
        if (comparison) return compareValue(op, a, b, promoted);
        // binop 23x opcode bases by promoted type (DEX reference):
        // int 0x90.., long 0x9b.., float 0xa6.., double 0xab..;
        // order add sub mul div rem and or xor shl shr ushr
        // (float/double: add sub mul div rem only).
        static const std::map<std::string, int> order = {
            {"+", 0}, {"-", 1}, {"*", 2}, {"/", 3}, {"%", 4},
            {"&", 5}, {"|", 6}, {"^", 7}, {"<<", 8}, {">>", 9},
            {">>>", 10}};
        auto oit = order.find(op);
        if (oit == order.end())
            fail("unsupported-shape", "binary operator " + op);
        int base = promoted == "I" ? 0x90 : promoted == "J" ? 0x9b
                   : promoted == "F" ? 0xa6 : 0xab;
        if ((promoted == "F" || promoted == "D") && oit->second > 4)
            fail("unsupported-shape",
                 "binary " + op + " on " + promoted);
        Value out = makeValue(promoted);
        op23x(static_cast<uint8_t>(base + oit->second), out.reg, a.reg,
              b.reg);
        return out;
    }
    Value stringValue(const Value& v) {
        if (v.desc == "Ljava/lang/String;") return v;
        // String.valueOf overloads cover primitives/Object/char[].
        std::vector<MemberInfo> candidates;
        for (const MemberInfo& m :
             (*lookupMembers("java/lang/String", "valueOf", false)))
            if (m.isStatic) candidates.push_back(m);
        bool varargs = false;
        MemberInfo member = pickOverload(candidates, {v},
                                         "String.valueOf", false,
                                         varargs);
        return emitInvoke(member, -1, "", {v}, false);
    }
    Value compareValue(const std::string& op, const Value& a,
                       const Value& b, const std::string& promoted) {
        Value out = makeValue("Z");
        constInt(out.reg, 1);
        int done = newLabel();
        if (promoted == "I") {
            // if-test 22t needs nibble registers: stage via scratch.
            moveReg(0, a.reg, "I");
            moveReg(1, b.reg, "I");
            uint8_t opcode = op == "==" ? 0x32 : op == "!=" ? 0x33
                             : op == "<" ? 0x34 : op == ">=" ? 0x35
                             : op == ">" ? 0x36 : 0x37;
            ifTest(opcode, 0, 1, done);
        } else {
            int cmp = alloc(1);
            uint8_t opcode = promoted == "J" ? 0x31
                             : promoted == "F"
                                 ? (op == "<" || op == "<=" ? 0x2d : 0x2e)
                                 : (op == "<" || op == "<=" ? 0x2f
                                                            : 0x30);
            // cmp-long / cmpl-float / cmpg-float / cmpl-double /
            // cmpg-double: NaN bias chosen so the int test below
            // gives Java semantics (NaN comparisons false, != true).
            if ((promoted == "F" || promoted == "D") && op == "!=")
                opcode = promoted == "F" ? 0x2d : 0x2f;
            op23x(opcode, cmp, a.reg, b.reg);
            uint8_t test = op == "==" ? 0x38 : op == "!=" ? 0x39
                           : op == "<" ? 0x3a : op == ">=" ? 0x3b
                           : op == ">" ? 0x3c : 0x3d;
            ifTestz(test, cmp, done);
        }
        constInt(out.reg, 0);
        markLabel(done);
        return out;
    }
    Value binaryValue(const TJExpr& e) {
        if (e.op == "&&" || e.op == "||") {
            Value out = makeValue("Z");
            Value lhs = converted(expr(e.lhs), "Z", e.op);
            int done = newLabel();
            if (e.op == "&&") {
                constInt(out.reg, 0);
                ifTestz(0x38, lhs.reg, done);  // false -> 0
                Value rhs = converted(expr(e.rhs), "Z", e.op);
                moveReg(out.reg, rhs.reg, "Z");
            } else {
                constInt(out.reg, 1);
                ifTestz(0x39, lhs.reg, done);  // true -> 1
                Value rhs = converted(expr(e.rhs), "Z", e.op);
                moveReg(out.reg, rhs.reg, "Z");
            }
            markLabel(done);
            return out;
        }
        if (e.op == "instanceof") {
            Value v = expr(e.lhs);
            std::string target = typeDescOf(e.rhs->type);
            Value out = makeValue("Z");
            int dst = out.reg, src = v.reg;
            if (dst > 15 || src > 15) {  // instance-of 22c nibbles
                moveReg(0, src, v.desc);
                src = 0;
                dst = 2;
            }
            unit(static_cast<uint16_t>(0x20 | (dst << 8) | (src << 12)));
            fixup(DexRefFixup::Kind::Type, "", "", target);
            if (dst != out.reg) moveReg(out.reg, dst, "Z");
            return out;
        }
        Value lhs = expr(e.lhs);
        Value rhs = expr(e.rhs);
        return binaryOp(e.op, lhs, rhs);
    }

    // -- statements ---------------------------------------------------
    // Each statement reports whether it can complete normally (fall
    // through), so finish() can tell a value-returning leaf with a
    // fallthrough path (missing-return) from one whose every path
    // returns/throws. Temps die at statement end; locals survive
    // until their scope closes (Block/loop/try snapshots restore
    // the locals map and the register watermark, so sibling scopes
    // reuse registers instead of exhausting them on large blocks).
    struct Scope {
        std::map<std::string, Local> locals;
        int localsEnd;
        int nextTemp;
    };
    Scope saveScope() const { return {locals, localsEnd, nextTemp}; }
    void restoreScope(const Scope& scope) {
        locals = scope.locals;
        localsEnd = scope.localsEnd;
        nextTemp = std::max(scope.nextTemp, localsEnd);
    }
    // Inline the finally actions above `depth`, innermost first.
    // Each action emits with the stack truncated below it, so an
    // exit inside a finally runs the outer actions (Java: a return
    // in finally overrides, outer finallys still run).
    void emitFinallys(size_t depth) {
        // Snapshot the crossed actions: the copy of action i runs
        // after the innermost actions above i have already run, so
        // its interval is excluded from the handlers of action i
        // and every crossed action inside it. Handlers of actions
        // outside the crossed set still cover the copy.
        std::vector<FinallyAction> crossed(
            finallys.begin() + static_cast<long>(depth),
            finallys.end());
        for (size_t i = finallys.size(); i-- > depth;) {
            FinallyAction action = finallys[i];
            Scope scope = saveScope();
            finallys.resize(i);
            std::vector<uint64_t> excludeIds;
            for (size_t j = i - depth; j < crossed.size(); ++j)
                if (crossed[j].id) excludeIds.push_back(crossed[j].id);
            for (const HandlerConstruct& hc : handlerConstructs)
                if (hc.entryDepth > i) excludeIds.push_back(hc.id);
            size_t copyStart = here();
            if (action.monitorReg >= 0) {
                op11x(0x1e, action.monitorReg);  // monitor-exit
            } else if (action.block) {
                stmt(action.block);
            }
            size_t copyEnd = here();
            if (copyEnd > copyStart) {
                for (uint64_t id : excludeIds)
                    finallyExclusions.push_back(
                        {copyStart, copyEnd, id});
            }
            finallys.resize(i + 1);
            finallys[i] = action;
            restoreScope(scope);
        }
    }
    // Save a value into a fresh local register that finally
    // emission cannot clobber (its scope snapshot includes it).
    int saveToLocal(const Value& value, const std::string& desc,
                    const std::string& what) {
        int convertedReg = convert(value, desc, what, true);
        int reg = alloc(descWords(desc));
        localsEnd = nextTemp;
        moveReg(reg, convertedReg, desc);
        return reg;
    }
    bool stmt(const TJStmtPtr& s) {
        if (!s) return true;
        int savedTemp = nextTemp;
        bool completes = stmtInner(s);
        nextTemp = std::max(localsEnd, savedTemp);
        return completes;
    }
    bool stmtList(const std::vector<TJStmtPtr>& stmts) {
        bool completes = true;
        for (const TJStmtPtr& s : stmts)
            if (!stmt(s)) completes = false;
        return completes;
    }
    void emitReturn(const Value* value) {
        sawReturn = true;
        if (ctx.returnDesc == "V") {
            emitFinallys(0);
            unit(0x0e);  // return-void
            return;
        }
        if (!value)
            fail("missing-return",
                 "bare return in a value-returning leaf");
        int reg = finallys.empty()
                      ? convert(*value, ctx.returnDesc, "return", true)
                      : saveToLocal(*value, ctx.returnDesc, "return");
        emitFinallys(0);
        uint8_t op = isWideDesc(ctx.returnDesc) ? 0x10
                     : isRefDesc(ctx.returnDesc) ? 0x11
                                                 : 0x0f;
        op11x(op, reg);
    }
    bool isTrueLiteral(const TJExprPtr& e) {
        return e && e->kind == TJExprKind::Literal &&
               e->literalKind == "bool" && e->literalText == "true";
    }
    bool stmtInner(const TJStmtPtr& s) {
        switch (s->kind) {
            case TJStmtKind::Empty: return true;
            case TJStmtKind::Block: {
                Scope scope = saveScope();
                bool completes = stmtList(s->stmts);
                restoreScope(scope);
                return completes;
            }
            case TJStmtKind::Return: {
                if (!s->expr) { emitReturn(nullptr); return false; }
                Value v = expr(s->expr);
                if (!v.classRef.empty()) {
                    Value cls = makeValue("Ljava/lang/Class;");
                    constClass(cls.reg, classDesc(v.classRef));
                    v = cls;
                }
                emitReturn(&v);
                return false;
            }
            case TJStmtKind::ExprStmt: {
                if (s->expr) (void)expr(s->expr);
                return true;
            }
            case TJStmtKind::VarDecl: {
                for (const TJVarDeclarator& decl : s->declarators) {
                    TJTypeRef type = s->varType;
                    type.arrayDims += decl.arrayDims;
                    std::string desc;
                    Value init;
                    bool hasInit = decl.hasInit && decl.init;
                    if (s->isVar) {
                        if (!hasInit)
                            fail("unsupported-shape", "var without init");
                        init = expr(decl.init);
                        desc = init.desc;
                    } else {
                        desc = typeDescOf(type);
                        if (hasInit) {
                            if (decl.init->kind ==
                                TJExprKind::ArrayInit) {
                                init = arrayInitValue(decl.init, desc);
                            } else {
                                init = expr(decl.init);
                            }
                        }
                    }
                    int reg = alloc(descWords(desc));
                    localsEnd = nextTemp;
                    std::string elem;
                    if (!s->isVar &&
                        !s->varType.genericArgs.empty()) {
                        size_t pick = 0;
                        if (s->varType.genericArgs.size() >= 2 &&
                            s->varType.name.find("Map") !=
                                std::string::npos)
                            pick = 1;
                        try {
                            elem = typeDescOf(
                                s->varType.genericArgs[pick]);
                        } catch (const Fail&) {
                            elem.clear();
                        }
                    }
                    locals[decl.name] = {reg, desc, false, elem};
                    if (hasInit) {
                        int convertedReg = convert(
                            init, desc, "variable initializer", true);
                        moveReg(reg, convertedReg, desc);
                    } else if (isWideDesc(desc)) {
                        constWide(reg, 0);
                    } else {
                        constInt(reg, 0);
                    }
                }
                return true;
            }
            case TJStmtKind::If: {
                Value cond = converted(expr(s->cond), "Z", "if");
                int elseLabel = newLabel();
                int doneLabel = newLabel();
                ifTestz(0x38, cond.reg, elseLabel);
                Scope scope = saveScope();
                bool completes = s->thenBranch ? stmt(s->thenBranch)
                                               : true;
                restoreScope(scope);
                gotoLabel(doneLabel);
                markLabel(elseLabel);
                bool elseCompletes = true;
                if (!s->elseIfs.empty() || s->hasElse) {
                    elseCompletes = false;
                    for (const auto& branch : s->elseIfs) {
                        Value c = converted(expr(branch.first), "Z",
                                            "else-if");
                        int nextLabel = newLabel();
                        ifTestz(0x38, c.reg, nextLabel);
                        Scope branchScope = saveScope();
                        if (branch.second && stmt(branch.second))
                            elseCompletes = true;
                        restoreScope(branchScope);
                        gotoLabel(doneLabel);
                        markLabel(nextLabel);
                    }
                    if (s->hasElse && s->elseBranch) {
                        Scope elseScope = saveScope();
                        if (stmt(s->elseBranch)) elseCompletes = true;
                        restoreScope(elseScope);
                    } else {
                        elseCompletes = true;
                    }
                }
                markLabel(doneLabel);
                return completes || elseCompletes;
            }
            case TJStmtKind::While: {
                Scope scope = saveScope();
                int top = newLabel(), done = newLabel();
                markLabel(top);
                Value cond = converted(expr(s->cond), "Z", "while");
                ifTestz(0x38, cond.reg, done);
                loops.push_back({done, top, finallys.size(), false});
                size_t loopIdx = loops.size() - 1;
                if (s->body) stmt(s->body);
                bool breakSeen = loops[loopIdx].breakSeen;
                loops.pop_back();
                gotoLabel(top);
                markLabel(done);
                restoreScope(scope);
                return !isTrueLiteral(s->cond) || breakSeen;
            }
            case TJStmtKind::DoWhile: {
                Scope scope = saveScope();
                int top = newLabel(), done = newLabel();
                int condLabel = newLabel();
                markLabel(top);
                loops.push_back(
                    {done, condLabel, finallys.size(), false});
                size_t loopIdx = loops.size() - 1;
                if (s->body) stmt(s->body);
                bool breakSeen = loops[loopIdx].breakSeen;
                loops.pop_back();
                markLabel(condLabel);
                Value cond = converted(expr(s->cond), "Z", "do-while");
                ifTestz(0x39, cond.reg, top);  // if-nez
                markLabel(done);
                restoreScope(scope);
                return !isTrueLiteral(s->cond) || breakSeen;
            }
            case TJStmtKind::For: return forStmt(s);
            case TJStmtKind::Try: return tryStmt(s);
            case TJStmtKind::Switch: return switchStmt(s);
            case TJStmtKind::Synchronized: {
                Value lock = expr(s->expr);
                if (!lock.classRef.empty()) {
                    // Bare type name as lock (synchronized (Foo)
                    // splice form): materialise the Class object
                    // like every other classRef use site, instead
                    // of saving the pending value (reg -1), which
                    // failed the leaf into a silent placeholder.
                    Value cls = makeValue("Ljava/lang/Class;");
                    constClass(cls.reg, classDesc(lock.classRef));
                    lock = cls;
                }
                if (!isRefDesc(lock.desc))
                    fail("synchronized",
                         "synchronized on non-reference " + lock.desc);
                int lockReg = saveToLocal(lock, lock.desc,
                                          "synchronized lock");
                op11x(0x1d, lockReg);  // monitor-enter
                Scope scope = saveScope();
                uint64_t syncId = ++nextFinallyId;
                handlerConstructs.push_back({syncId, finallys.size()});
                finallys.push_back({nullptr, lockReg, syncId});
                size_t start = here();
                bool completes = s->body ? stmt(s->body) : true;
                size_t end = here();
                finallys.pop_back();
                if (end > start) {
                    int handler = newLabel();
                    int done = newLabel();
                    op11x(0x1e, lockReg);  // monitor-exit (normal)
                    gotoLabel(done);
                    markLabel(handler);
                    int excReg = alloc(1);
                    localsEnd = nextTemp;
                    op11x(0x0d, excReg);  // move-exception
                    op11x(0x1e, lockReg);
                    op11x(0x27, excReg);  // throw
                    markLabel(done);
                    DexTry t;
                    t.startAddress = static_cast<uint32_t>(start);
                    t.endAddress = static_cast<uint32_t>(end);
                    t.catchAllAddress =
                        static_cast<uint32_t>(labels[handler]);
                    tries.push_back({t, syncId});
                } else {
                    op11x(0x1e, lockReg);
                }
                handlerConstructs.pop_back();
                restoreScope(scope);
                return completes;
            }
            case TJStmtKind::Assert: {
                // Android runs with assertions disabled (javac's
                // $assertionsDisabled guard is false there), so the
                // condition is evaluated for side effects and the
                // optional message is not.
                if (s->expr) (void)expr(s->expr);
                return true;
            }
            case TJStmtKind::Break: {
                if (!s->label.empty())
                    fail("labeled-break",
                         "break " + s->label +
                             " (labeled forms not degraded)");
                if (loops.empty())
                    fail("unsupported-shape", "break outside loop/switch");
                loops.back().breakSeen = true;
                emitFinallys(loops.back().finallyDepth);
                gotoLabel(loops.back().breakLabel);
                return false;
            }
            case TJStmtKind::Continue: {
                if (!s->label.empty())
                    fail("labeled-break",
                         "continue " + s->label +
                             " (labeled forms not degraded)");
                for (size_t i = loops.size(); i-- > 0;) {
                    if (loops[i].continueLabel < 0) continue;
                    emitFinallys(loops[i].finallyDepth);
                    gotoLabel(loops[i].continueLabel);
                    return false;
                }
                fail("unsupported-shape", "continue outside loop");
            }
            case TJStmtKind::Throw: {
                // No finally inline here: the throw dispatches
                // through the enclosing try/synchronized ranges,
                // whose catch/catch-all handlers run each finally
                // action exactly once (see FinallyAction comment).
                Value v = expr(s->expr);
                op11x(0x27, v.reg);  // throw
                sawReturn = true;   // terminal for fallthrough
                return false;
            }
            case TJStmtKind::Member: {
                if (s->member.kind !=
                    TJMemberKind::NestedClass)
                    fail("member-fragment",
                         "class-member fragment in method body "
                         "(split @code, P7e)");
                // Local class: captures effectively-final locals
                // and the enclosing instance like an anonymous
                // class, under a deterministic Outer$NName binary.
                const TJMemberDecl& decl = s->member;
                std::set<std::string> ownFields, ownMethods;
                for (const TJMemberDecl& m : decl.nestedMembers) {
                    if (m.kind == TJMemberKind::Field)
                        for (const TJVarDeclarator& d :
                             m.declarators)
                            ownFields.insert(d.name);
                    if (m.kind == TJMemberKind::Method)
                        ownMethods.insert(m.name);
                }
                Scan scan;
                for (const TJMemberDecl& m : decl.nestedMembers)
                    scanMember(m, scan);
                CaptureInfo capture = analyzeCaptures(
                    scan, ownFields, ownMethods, false);
                std::string binary =
                    nextAnonBinary() + decl.name;
                TjLeafContext enclosing = ctx;
                for (const auto& kv : localTypes)
                    enclosing.nestedTypesMut()[kv.first] = kv.second;
                sharePeersWith(enclosing);
                TjClassResult nested = generateNested(
                    decl, binary, capture.outer, enclosing,
                    capture.captures);
                if (!nested.ok)
                    fail(nested.category, nested.detail);
                generatedClasses.push_back(nested.cls);
                registerGeneratedModel(nested.cls);
                for (const DexClass& g : nested.generatedClasses) {
                    generatedClasses.push_back(g);
                    registerGeneratedModel(g);
                }
                mergeAccessors(nested.accessors, nested.nestAccess);
                anonClasses += 1 + nested.anonClasses;
                lambdaClasses += nested.lambdaClasses;
                localTypes[decl.name] = binary;
                memo->resolveCache.clear();
                memo->typeDescCache.clear();
                memo->tryResolveCache.clear();
                localClasses[binary] = {capture.captures,
                                        capture.outer};
                return true;
            }
            case TJStmtKind::Fragment:
                fail("fragment", "split @code fragment (P7e)");
        }
        return true;
    }
    bool forStmt(const TJStmtPtr& s) {
        Scope scope = saveScope();
        if (s->isEnhanced) {
            if (!s->enhancedVar ||
                s->enhancedVar->declarators.empty())
                fail("for-loop", "enhanced for without variable");
            const TJVarDeclarator& decl =
                s->enhancedVar->declarators[0];
            TJTypeRef varType = s->enhancedVar->varType;
            varType.arrayDims += decl.arrayDims;
            std::string varDesc = typeDescOf(varType);
            Value iterable = expr(s->iterable);
            int varReg = alloc(descWords(varDesc));
            localsEnd = nextTemp;
            locals[decl.name] = {varReg, varDesc, false, ""};
            int top = newLabel(), done = newLabel();
            int cont = newLabel();
            if (!iterable.desc.empty() && iterable.desc[0] == '[') {
                std::string elemDesc = iterable.desc.substr(1);
                int arrayReg = saveToLocal(iterable, iterable.desc,
                                           "enhanced for array");
                int idxReg = alloc(1);
                localsEnd = nextTemp;
                constInt(idxReg, 0);
                int lenReg = alloc(1);
                localsEnd = nextTemp;
                Value len = makeValue("I");
                op12xStaged(0x21, len.reg, arrayReg, iterable.desc,
                            "I");  // array-length
                moveReg(lenReg, len.reg, "I");
                markLabel(top);
                // if idx >= len goto done (22t via scratch pair)
                moveReg(0, idxReg, "I");
                moveReg(1, lenReg, "I");
                ifTest(0x35, 0, 1, done);  // if-ge
                Value elem = emitArrayLoad(arrayReg, idxReg, elemDesc);
                int convertedReg =
                    convert(elem, varDesc, "enhanced for element");
                moveReg(varReg, convertedReg, varDesc);
                loops.push_back({done, cont, finallys.size(), false});
                if (s->body) stmt(s->body);
                loops.pop_back();
                markLabel(cont);
                Value idxVal;
                idxVal.reg = idxReg;
                idxVal.desc = "I";
                Value one = makeValue("I");
                constInt(one.reg, 1);
                Value next = binaryOp("+", idxVal, one);
                moveReg(idxReg, next.reg, "I");
                gotoLabel(top);
                markLabel(done);
            } else {
                std::string binary = binaryOfDesc(iterable.desc);
                if (binary.empty())
                    fail("for-loop",
                         "enhanced for over " + iterable.desc);
                std::vector<MemberInfo> iterators =
                    (*lookupMembers(binary, "iterator", false));
                if (iterators.empty())
                    fail("for-loop",
                         "no iterator() on " + binary +
                             " (enhanced for)");
                bool varargs = false;
                MemberInfo iteratorMethod = pickOverload(
                    iterators, {}, "iterator on " + binary, true,
                    varargs);
                Value iterator = emitInvoke(iteratorMethod,
                                            iterable.reg,
                                            iterable.desc, {}, false);
                int iterReg = saveToLocal(iterator, iterator.desc,
                                          "enhanced for iterator");
                std::string iterBinary = binaryOfDesc(iterator.desc);
                markLabel(top);
                std::vector<MemberInfo> hasNexts =
                    (*lookupMembers(iterBinary, "hasNext", false));
                if (hasNexts.empty())
                    fail("for-loop", "no hasNext on " + iterBinary);
                bool va2 = false;
                MemberInfo hasNext = pickOverload(
                    hasNexts, {}, "hasNext on " + iterBinary, true, va2);
                Value has = emitInvoke(hasNext, iterReg, iterator.desc,
                                       {}, false);
                ifTestz(0x38, has.reg, done);  // if-eqz
                std::vector<MemberInfo> nexts =
                    (*lookupMembers(iterBinary, "next", false));
                if (nexts.empty())
                    fail("for-loop", "no next on " + iterBinary);
                bool va3 = false;
                MemberInfo nextMethod = pickOverload(
                    nexts, {}, "next on " + iterBinary, true, va3);
                Value elem = emitInvoke(nextMethod, iterReg,
                                        iterator.desc, {}, false);
                int convertedReg = convert(elem, varDesc,
                                           "enhanced for element",
                                           true);
                moveReg(varReg, convertedReg, varDesc);
                loops.push_back({done, top, finallys.size(), false});
                if (s->body) stmt(s->body);
                loops.pop_back();
                gotoLabel(top);
                markLabel(done);
                (void)cont;
            }
            restoreScope(scope);
            return true;
        }
        for (const TJStmtPtr& init : s->inits) stmt(init);
        int top = newLabel(), done = newLabel(), cont = newLabel();
        markLabel(top);
        if (s->forCond) {
            Value cond = converted(expr(s->forCond), "Z", "for");
            ifTestz(0x38, cond.reg, done);
        }
        loops.push_back({done, cont, finallys.size(), false});
        size_t loopIdx = loops.size() - 1;
        if (s->body) stmt(s->body);
        bool breakSeen = loops[loopIdx].breakSeen;
        loops.pop_back();
        markLabel(cont);
        for (const TJStmtPtr& update : s->updates) stmt(update);
        gotoLabel(top);
        markLabel(done);
        restoreScope(scope);
        return s->forCond && !isTrueLiteral(s->forCond)
                   ? true
                   : breakSeen;
    }
    // Synthesized `if (name != null) name.close();` for one
    // try-with-resources variable.
    TJStmtPtr closeStmt(const std::string& name) {
        auto ident = makeTNode<TJExpr>();
        ident->kind = TJExprKind::Ident;
        ident->name = name;
        auto nullLit = makeTNode<TJExpr>();
        nullLit->kind = TJExprKind::Literal;
        nullLit->literalKind = "null";
        nullLit->literalText = "null";
        auto cond = makeTNode<TJExpr>();
        cond->kind = TJExprKind::Binary;
        cond->op = "!=";
        cond->lhs = ident;
        cond->rhs = nullLit;
        auto field = makeTNode<TJExpr>();
        field->kind = TJExprKind::Field;
        field->object = ident;
        field->name = "close";
        auto call = makeTNode<TJExpr>();
        call->kind = TJExprKind::Call;
        call->object = field;
        auto exprStmt = makeTNode<TJStmt>();
        exprStmt->kind = TJStmtKind::ExprStmt;
        exprStmt->expr = call;
        auto ifStmt = makeTNode<TJStmt>();
        ifStmt->kind = TJStmtKind::If;
        ifStmt->cond = cond;
        ifStmt->thenBranch = exprStmt;
        return ifStmt;
    }
    bool tryStmt(const TJStmtPtr& s) {
        Scope scope = saveScope();
        uint64_t finallyId = ++nextFinallyId;
        handlerConstructs.push_back({finallyId, finallys.size()});
        // Resources declare in the try scope; their close() calls
        // join the finally action (closed before the finally body,
        // reverse declaration order). A close() exception replaces
        // an in-flight one instead of being suppressed onto it --
        // the one documented deviation from JLS try-with-resources.
        std::vector<std::string> resourceNames;
        for (const TJStmtPtr& resource : s->resources) {
            if (!resource ||
                resource->kind != TJStmtKind::VarDecl ||
                resource->declarators.empty())
                fail("try", "try-with-resources resource form");
            stmt(resource);
            for (const TJVarDeclarator& decl : resource->declarators)
                resourceNames.push_back(decl.name);
        }
        TJStmtPtr finallyBlock;
        if (s->hasFinally || !resourceNames.empty()) {
            finallyBlock = makeTNode<TJStmt>();
            finallyBlock->kind = TJStmtKind::Block;
            for (size_t i = resourceNames.size(); i-- > 0;)
                finallyBlock->stmts.push_back(
                    closeStmt(resourceNames[i]));
            if (s->hasFinally && s->finallyBody) {
                if (s->finallyBody->kind == TJStmtKind::Block) {
                    for (const TJStmtPtr& inner :
                         s->finallyBody->stmts)
                        finallyBlock->stmts.push_back(inner);
                } else {
                    finallyBlock->stmts.push_back(s->finallyBody);
                }
            }
        }
        bool hasFinally = finallyBlock != nullptr;
        if (hasFinally)
            finallys.push_back({finallyBlock, -1, finallyId});
        size_t start = here();
        bool bodyCompletes = s->tryBody ? stmt(s->tryBody) : true;
        if (here() == start &&
            (!s->catches.empty() || hasFinally))
            unit(0x0000);  // nop: DEX try ranges must be non-empty
        size_t end = here();
        if (hasFinally) finallys.pop_back();
        int done = newLabel();
        bool finallyCompletes = true;
        if (hasFinally) {
            Scope finScope = saveScope();
            finallyCompletes = stmt(finallyBlock);
            restoreScope(finScope);
        }
        gotoLabel(done);
        // Catch handlers. Each handler body runs under the finally
        // action, and its exceptional exit joins the catch-all
        // rethrow handler below.
        struct HandlerRange { size_t start, end; };
        std::vector<HandlerRange> catchRanges;
        std::vector<std::pair<std::string, uint32_t>> handlers;
        bool catchCompletes = false;
        for (const TJCatch& catchClause : s->catches) {
            std::vector<std::string> types;
            types.push_back(typeDescOf(catchClause.type));
            for (const TJTypeRef& extra : catchClause.extraTypes)
                types.push_back(typeDescOf(extra));
            // Catch variable type: the single type, or the least
            // upper bound of a multi-catch (Throwable fallback).
            std::string varDesc = types[0];
            if (types.size() > 1) {
                varDesc = "Ljava/lang/Throwable;";
                std::string first = binaryOfDesc(types[0]);
                auto hier = hierarchy(first);
                for (const std::string& anc : *hier) {
                    std::string ancDesc = classDesc(anc);
                    bool all = true;
                    for (const std::string& t : types)
                        if (!isSubtypeDesc(t, ancDesc)) all = false;
                    if (all) { varDesc = ancDesc; break; }
                }
            }
            int handlerLabel = newLabel();
            markLabel(handlerLabel);
            Scope catchScope = saveScope();
            int varReg = alloc(1);
            localsEnd = nextTemp;
            op11x(0x0d, varReg);  // move-exception
            if (!catchClause.name.empty())
                locals[catchClause.name] = {varReg, varDesc, false, ""};
            if (hasFinally)
                finallys.push_back({finallyBlock, -1, finallyId});
            size_t catchStart = here();
            bool completes =
                catchClause.body ? stmt(catchClause.body) : true;
            size_t catchEnd = here();
            if (hasFinally) finallys.pop_back();
            if (completes) catchCompletes = true;
            catchRanges.push_back({catchStart, catchEnd});
            restoreScope(catchScope);
            if (hasFinally) {
                Scope finScope = saveScope();
                stmt(finallyBlock);
                restoreScope(finScope);
            }
            gotoLabel(done);
            for (const std::string& t : types)
                handlers.push_back(
                    {t, static_cast<uint32_t>(labels[handlerLabel])});
        }
        std::optional<uint32_t> catchAll;
        if (hasFinally) {
            int rethrowLabel = newLabel();
            markLabel(rethrowLabel);
            int excReg = alloc(1);
            localsEnd = nextTemp;
            op11x(0x0d, excReg);  // move-exception
            Scope finScope = saveScope();
            stmt(finallyBlock);
            restoreScope(finScope);
            op11x(0x27, excReg);  // throw
            catchAll = static_cast<uint32_t>(labels[rethrowLabel]);
        }
        markLabel(done);
        if (end > start &&
            (!handlers.empty() || catchAll.has_value())) {
            DexTry t;
            t.startAddress = static_cast<uint32_t>(start);
            t.endAddress = static_cast<uint32_t>(end);
            t.handlers = handlers;
            t.catchAllAddress = catchAll;
            tries.push_back({t, finallyId});
        }
        if (catchAll.has_value()) {
            for (const HandlerRange& range : catchRanges) {
                if (range.end <= range.start) continue;
                DexTry t;
                t.startAddress = static_cast<uint32_t>(range.start);
                t.endAddress = static_cast<uint32_t>(range.end);
                t.catchAllAddress = catchAll;
                tries.push_back({t, finallyId});
            }
        }
        handlerConstructs.pop_back();
        restoreScope(scope);
        return (bodyCompletes || catchCompletes) && finallyCompletes;
    }
    bool switchStmt(const TJStmtPtr& s) {
        Value selector = expr(s->expr);
        if (!selector.classRef.empty())
            fail("switch", "switch over a type name");
        bool isString = selector.desc == "Ljava/lang/String;";
        bool isInt = isIntLike(selector.desc);
        std::string selectorBinary = binaryOfDesc(selector.desc);
        bool isEnum = false;
        if (!isString && !isInt && !selectorBinary.empty())
            isEnum = (viewOf(selectorBinary)->access & 0x4000) != 0;
        if (!isString && !isInt && !isEnum)
            fail("switch", "switch over " + selector.desc);
        int selectorReg =
            saveToLocal(selector, selector.desc, "switch selector");
        Scope scope = saveScope();
        if (isString || isEnum) {
            // Java switch throws NullPointerException on a null
            // selector before any case test.
            Value sel;
            sel.reg = selectorReg;
            sel.desc = selector.desc;
            std::vector<MemberInfo> probes = (*lookupMembers(
                selectorBinary, isString ? "hashCode" : "ordinal",
                false));
            bool va = false;
            MemberInfo probe = pickOverload(
                probes, {}, "switch null check", true, va);
            (void)emitInvoke(probe, selectorReg, selector.desc, {},
                             false);
        }
        int done = newLabel();
        std::vector<int> groupLabels;
        int defaultLabel = -1;
        for (const TJSwitchCase& group : s->switchCases) {
            int label = newLabel();
            groupLabels.push_back(label);
            if (group.isDefault) defaultLabel = label;
        }
        // Dispatch: if-chain over case values (constant field /
        // enum constant / literal evaluated in place; valid Java
        // case labels are side-effect-free constants). Fallthrough
        // is the sequential group layout below.
        for (size_t i = 0; i < s->switchCases.size(); i++) {
            const TJSwitchCase& group = s->switchCases[i];
            if (group.isDefault || !group.label) continue;
            Value caseValue;
            if (isEnum &&
                group.label->kind == TJExprKind::Ident) {
                std::vector<MemberInfo> fields = (*lookupMembers(
                    selectorBinary, group.label->name, true));
                bool found = false;
                for (const MemberInfo& f : fields) {
                    if (!f.isStatic) continue;
                    caseValue = emitFieldRead(f, -1);
                    found = true;
                    break;
                }
                if (!found)
                    fail("switch", "enum case " + group.label->name +
                                       " on " + selectorBinary);
            } else {
                caseValue = expr(group.label);
            }
            if (isInt) {
                Value convertedCase = converted(caseValue, "I",
                                                "switch case");
                moveReg(0, selectorReg, "I");
                moveReg(1, convertedCase.reg, "I");
                ifTest(0x32, 0, 1, groupLabels[i]);  // if-eq
            } else if (isString) {
                Value caseString = converted(
                    caseValue, "Ljava/lang/String;", "switch case");
                std::vector<MemberInfo> equalsMethods =
                    (*lookupMembers("java/lang/String", "equals", false));
                bool va = false;
                MemberInfo equals = pickOverload(
                    equalsMethods, {caseString}, "String.equals", true,
                    va);
                Value eq = emitInvoke(equals, selectorReg,
                                      selector.desc, {caseString},
                                      false);
                ifTestz(0x39, eq.reg, groupLabels[i]);  // if-nez
            } else {  // enum reference equality
                moveReg(0, selectorReg, selector.desc);
                moveReg(1, caseValue.reg, caseValue.desc);
                ifTest(0x32, 0, 1, groupLabels[i]);  // if-eq
            }
        }
        gotoLabel(defaultLabel >= 0 ? defaultLabel : done);
        loops.push_back({done, -1, finallys.size(), false});
        size_t switchIdx = loops.size() - 1;
        // Fallthrough flow: entering group i reaches the end
        // only when group i completes normally AND every group
        // below it does too (an empty case label falls into the
        // next group; it does not complete the switch).
        std::vector<char> groupCompletes;
        for (size_t i = 0; i < s->switchCases.size(); i++) {
            markLabel(groupLabels[i]);
            Scope groupScope = saveScope();
            groupCompletes.push_back(
                stmtList(s->switchCases[i].stmts) ? 1 : 0);
            restoreScope(groupScope);
        }
        bool completes = defaultLabel < 0;
        bool suffixReachesEnd = true;
        for (size_t i = groupCompletes.size(); i-- > 0;) {
            suffixReachesEnd =
                groupCompletes[i] && suffixReachesEnd;
            if (suffixReachesEnd) completes = true;
        }
        if (loops[switchIdx].breakSeen) completes = true;
        loops.pop_back();
        markLabel(done);
        restoreScope(scope);
        return completes;
    }
    Value arrayInitValue(const TJExprPtr& e, const std::string& desc) {
        if (desc.empty() || desc[0] != '[')
            fail("unsupported-shape", "array initializer for " + desc);
        std::string elemDesc = desc.substr(1);
        int sizeReg = alloc(1);
        constInt(sizeReg, static_cast<int32_t>(e->arrayInit.size()));
        Value array = makeValue(desc);
        emitNewArray(array.reg, sizeReg, desc);
        for (size_t i = 0; i < e->arrayInit.size(); i++) {
            Value elem = e->arrayInit[i]->kind == TJExprKind::ArrayInit
                             ? arrayInitValue(e->arrayInit[i], elemDesc)
                             : expr(e->arrayInit[i]);
            int idxReg = alloc(1);
            constInt(idxReg, static_cast<int32_t>(i));
            int valReg = convert(elem, elemDesc, "array element");
            emitArrayStore(array.reg, idxReg, valReg, elemDesc);
        }
        return array;
    }

    // Body entry with constructor/clinit semantics. A constructor
    // body's explicit super(...)/this(...) first statement is the
    // delegation call; field/instance initializers (ctx.initStmts)
    // run after a super call and are skipped on this(...)
    // delegation, exactly like javac. Without an explicit call an
    // implicit super() is emitted and must exist.
    bool compileBody(const std::vector<TJStmtPtr>& stmts) {
        // Declared-synchronized @code member method: DEX
        // ACC_SYNCHRONIZED (0x20) is native-only -- ART strips it
        // on a bodied method, silently dropping the lock (the
        // d8_convert desugar fixed dependency jars; @code degrade
        // still emitted it bare). Desugar like D8: monitor-enter
        // on `this` (instance) or the declaring Class object
        // (static, synchronized (Class) semantics), finally-action
        // monitor-exit on every return/break path, catch-all
        // monitor-exit + rethrow; finish() rewrites the flag to
        // ACC_DECLARED_SYNCHRONIZED (0x20000).
        if ((ctx.accessOverride & 0x0020) &&
            !(ctx.accessOverride & 0x0100)) {
            if (ctx.isConstructor || ctx.isClinit)
                fail("synchronized",
                     "synchronized constructor/class initializer "
                     "is outside the @code subset");
            if (ctx.accessOverride & 0x0400)
                fail("synchronized",
                     "abstract synchronized method is outside "
                     "the @code subset");
            Value lock;
            if (ctx.isStatic || (ctx.accessOverride & 0x0008)) {
                lock = makeValue("Ljava/lang/Class;");
                constClass(lock.reg, classDesc(ctx.ownerBinary));
            } else {
                if (!isRefDesc(thisDesc))
                    fail("synchronized",
                         "synchronized on non-reference receiver " +
                             thisDesc);
                lock.reg = thisReg;
                lock.desc = thisDesc;
            }
            int lockReg = saveToLocal(lock, lock.desc,
                                      "synchronized lock");
            op11x(0x1d, lockReg);  // monitor-enter
            uint64_t syncId = ++nextFinallyId;
            handlerConstructs.push_back({syncId, finallys.size()});
            finallys.push_back({nullptr, lockReg, syncId});
            size_t start = here();
            bool completes = stmtList(stmts);
            size_t end = here();
            finallys.pop_back();
            if (end > start) {
                int handler = newLabel();
                int done = newLabel();
                op11x(0x1e, lockReg);  // monitor-exit (normal)
                gotoLabel(done);
                markLabel(handler);
                int excReg = alloc(1);
                localsEnd = nextTemp;
                op11x(0x0d, excReg);  // move-exception
                op11x(0x1e, lockReg);
                op11x(0x27, excReg);  // throw
                markLabel(done);
                DexTry t;
                t.startAddress = static_cast<uint32_t>(start);
                t.endAddress = static_cast<uint32_t>(end);
                t.catchAllAddress =
                    static_cast<uint32_t>(labels[handler]);
                tries.push_back({t, syncId});
            } else {
                op11x(0x1e, lockReg);
            }
            handlerConstructs.pop_back();
            return completes;
        }
        if (!ctx.isConstructor) return stmtList(stmts);
        size_t start = 0;
        bool delegatedThis = false;
        bool hasDelegation = false;
        if (!stmts.empty() && stmts[0] &&
            stmts[0]->kind == TJStmtKind::ExprStmt && stmts[0]->expr &&
            stmts[0]->expr->kind == TJExprKind::Call &&
            stmts[0]->expr->object &&
            (stmts[0]->expr->object->kind == TJExprKind::Super ||
             stmts[0]->expr->object->kind == TJExprKind::This)) {
            hasDelegation = true;
            delegatedThis = stmts[0]->expr->object->kind ==
                            TJExprKind::This;
            std::vector<Value> args = compileArgs(stmts[0]->expr->args);
            std::string target = delegatedThis ? ctx.ownerBinary
                                               : superBinary();
            if (delegatedThis) {
                std::vector<Value> prefixed;
                for (const std::string& name : ctx.ctorPrefixParams) {
                    auto lit = locals.find(name);
                    if (lit == locals.end())
                        fail("internal",
                             "constructor prefix parameter " + name +
                                 " not in scope");
                    Value v;
                    v.reg = lit->second.reg;
                    v.desc = lit->second.desc;
                    prefixed.push_back(v);
                }
                for (const Value& a : args) prefixed.push_back(a);
                args = prefixed;
            }
            std::vector<MemberInfo> candidates;
            for (const MemberInfo& m :
                 (*lookupMembers(target, "<init>", false)))
                if (m.owner == target) candidates.push_back(m);
            if (candidates.empty())
                fail("unresolved-method",
                     "no constructor on " + target + " for " +
                         (delegatedThis ? "this(...)" : "super(...)") +
                         " delegation");
            bool varargs = false;
            MemberInfo ctor;
            try {
                ctor = pickOverload(
                    candidates, args,
                    target + " constructor delegation", true,
                    varargs);
            } catch (const Fail&) {
                // Superclass is a non-static inner class: its
                // constructor takes the enclosing instance first
                // (anonymous subclass of ItemClickListener).
                if (delegatedThis || ctx.ctorPrefixParams.empty())
                    throw;
                auto lit =
                    locals.find(ctx.ctorPrefixParams[0]);
                if (lit == locals.end()) throw;
                Value outer;
                outer.reg = lit->second.reg;
                outer.desc = lit->second.desc;
                std::vector<Value> prefixed{outer};
                for (const Value& a : args) prefixed.push_back(a);
                ctor = pickOverload(
                    candidates, prefixed,
                    target + " constructor delegation", true,
                    varargs);
                args = prefixed;
            }
            if (delegatedThis) {
                std::string ownDesc = "(";
                for (const auto& p : ctx.params) ownDesc += p.second;
                ownDesc += ")V";
                if (ctor.descriptor == ownDesc)
                    fail("ctor-cycle",
                         "constructor delegates to itself " +
                             ownDesc);
            }
            emitDelegation(ctor, args, varargs);
            start = 1;
        }
        if (!hasDelegation) {
            std::string super = superBinary();
            MemberInfo ctor;
            bool found = false;
            for (const MemberInfo& m :
                 (*lookupMembers(super, "<init>", false)))
                if (m.owner == super && m.descriptor == "()V") {
                    ctor = m;
                    found = true;
                }
            if (!found)
                fail("unresolved-method",
                     "no implicit super() constructor on " + super +
                         " (explicit super(...) required)");
            emitDelegation(ctor, {}, false);
        }
        if (!delegatedThis) stmtList(ctx.initStmts);
        std::vector<TJStmtPtr> rest(stmts.begin() +
                                        static_cast<long>(start),
                                    stmts.end());
        return stmtList(rest);
    }

    // -- entry ----------------------------------------------------------
    // Two-pass layout: pass 1 seeds ins at a high base to measure
    // the temp high-water mark; pass 2 seeds ins directly above the
    // temps (DEX ins are the top registers). Compilation is pure,
    // so both passes allocate identically; only nibble staging
    // decisions may differ, and those use scratch, not temps.
    void setup(int insBase) {
        bool hasThis = !ctx.isStatic || ctx.ownerIsProxy;
        thisDesc = ctx.receiverDesc.empty()
                       ? classDesc(ctx.ownerBinary)
                       : ctx.receiverDesc;
        int at = insBase;
        if (hasThis) {
            thisReg = at;
            at += descWords(thisDesc);  // wide primitive receiver
        }
        for (const auto& param : ctx.params) {
            std::string elem;
            auto eit = ctx.paramGenericElems.find(param.first);
            if (eit != ctx.paramGenericElems.end()) elem = eit->second;
            locals[param.first] = {at, param.second, true, elem};
            at += descWords(param.second);
        }
        insWords = at - insBase;
    }
    DexMethod finish(bool completes = true) {
        if (completes && ctx.returnDesc != "V")
            fail("missing-return",
                 "leaf can fall through without returning " +
                     ctx.returnDesc);
        // Terminator: live on the fallthrough path of a void leaf,
        // dead (but type-correct) after an unconditional exit.
        if (ctx.returnDesc == "V") {
            unit(0x0e);  // return-void
        } else {
            int reg = alloc(descWords(ctx.returnDesc));
            if (isWideDesc(ctx.returnDesc)) constWide(reg, 0);
            else constInt(reg, 0);
            uint8_t op = isWideDesc(ctx.returnDesc) ? 0x10
                         : isRefDesc(ctx.returnDesc) ? 0x11
                                                     : 0x0f;
            op11x(op, reg);
        }
        finishBranches();
        DexMethod m;
        m.name = ctx.methodName;
        m.descriptor = "(";
        if (ctx.ownerIsProxy)
            m.descriptor += ctx.receiverDesc.empty()
                                ? classDesc(ctx.ownerBinary)
                                : ctx.receiverDesc;
        for (const auto& param : ctx.params) m.descriptor += param.second;
        m.descriptor += ")" + ctx.returnDesc;
        m.accessFlags = ctx.accessOverride
                            ? ctx.accessOverride
                            : 0x0001 |
                                  ((ctx.isStatic || ctx.ownerIsProxy)
                                       ? 0x0008
                                       : 0);
        if (ctx.isConstructor || ctx.isClinit)
            m.accessFlags |= 0x10000;  // ACC_CONSTRUCTOR
        if (ctx.isClinit) m.accessFlags |= 0x0008;
        // Bodied synchronized was desugared in compileBody;
        // ship ACC_DECLARED_SYNCHRONIZED, never bare
        // ACC_SYNCHRONIZED (native-only in DEX, ART strips it).
        if ((m.accessFlags & 0x0020) && !(m.accessFlags & 0x0100))
            m.accessFlags =
                (m.accessFlags & ~0x0020u) | 0x20000u;
        m.registersSize = static_cast<uint16_t>(maxTemp + insWords);
        m.insSize = static_cast<uint16_t>(insWords);
        m.outsSize = static_cast<uint16_t>(outsWords);
        m.code = code;
        m.fixups = fixups;
        // Split each try range around the inlined finally copies
        // excluded from its handlers, so an exception inside a copy
        // cannot re-run an action that already ran on this path.
        for (const TryRange& tr : tries) {
            std::vector<std::pair<size_t, size_t>> cuts;
            if (tr.finallyId) {
                for (const FinallyExclusion& ex : finallyExclusions)
                    if (ex.finallyId == tr.finallyId)
                        cuts.push_back({ex.start, ex.end});
            }
            std::sort(cuts.begin(), cuts.end());
            size_t cursor = tr.range.startAddress;
            auto emitSegment = [&](size_t segEnd) {
                if (segEnd <= cursor) return;
                DexTry seg = tr.range;
                seg.startAddress = static_cast<uint32_t>(cursor);
                seg.endAddress = static_cast<uint32_t>(segEnd);
                m.tries.push_back(seg);
            };
            for (const auto& cut : cuts) {
                if (cut.second <= cursor) continue;
                if (cut.first >= tr.range.endAddress) break;
                emitSegment(std::min(cut.first,
                                     static_cast<size_t>(
                                         tr.range.endAddress)));
                cursor = std::max(cursor, cut.second);
                if (cursor >= tr.range.endAddress) break;
            }
            if (cursor < tr.range.endAddress)
                emitSegment(tr.range.endAddress);
        }
        return m;
    }
};

// -- P7d generated class construction -------------------------------
// One builder for anonymous classes, lambda desugarings, and
// nested class/interface/enum members. Strict mode (anonymous /
// lambda): a member that fails to lower fails the whole class by
// category, so the enclosing leaf/member is counted as not
// degraded. Tolerant mode (nested type): the failing member is
// declared native/abstract, counted in the accounting, and the
// class still loads -- the failure is registered, never hidden.
DexClass Compiler::buildClassMembers(const ClassBuildSpec& spec) {
    DexClass cls;
    cls.binaryName = spec.binary;
    cls.superName = spec.superBinary;
    cls.interfaces = spec.interfaces;
    cls.accessFlags = spec.accessFlags;
    if (spec.isInterface) cls.accessFlags |= 0x0200 | 0x0400;
    if (spec.isEnum) cls.accessFlags |= 0x4000 | 0x0010;

    TjClassResult* acc = spec.accounting;
    auto memberFail = [&](int index, const std::string& name,
                          const std::string& category,
                          const std::string& detail) {
        if (spec.strict) fail(category, detail);
        if (acc) {
            acc->memberCategories[category]++;
            acc->memberFailures.push_back(
                spec.binary + "." + name + " [" + category + "] " +
                detail);
        }
        (void)index;
    };

    // Sub-context for member bodies.
    const TjLeafContext& enc = spec.enclosing ? *spec.enclosing : ctx;
    TjLeafContext sub = enc;
    sub.ownerBinary = spec.binary;
    sub.ownerIsProxy = false;
    sub.receiverDesc = "";
    if (sub.nestRoot.empty())
        sub.nestRoot = nestPrefix(enc.ownerBinary.empty()
                                      ? spec.binary
                                      : enc.ownerBinary);
    sub.captures = spec.captures;
    // P7f: member bodies of the peer itself still see the
    // owner's .t fields as #name (e.g. 网络请求.httpRequest
    // reads #全局网络请求超时 through the nativeGet accessor);
    // only nested/anonymous classes (different binary) lose
    // them, reaching outer fields via outerTFields instead.
    if (spec.binary != enc.ownerBinary) {
        sub.tFields = nullptr;
        sub.tFieldStatic = nullptr;
    }
    if (!spec.outerBinary.empty()) {
        sub.outerBinary = spec.outerBinary;
        sub.outerChain = {spec.outerBinary};
        for (const std::string& b : enc.outerChain)
            sub.outerChain.push_back(b);
        if (sub.outerChain.size() == 1 && !enc.outerBinary.empty() &&
            enc.outerBinary != spec.outerBinary)
            sub.outerChain.push_back(enc.outerBinary);
        sub.outerTFields = (enc.tFields && !enc.tFields->empty()) ? enc.tFields
                                                 : enc.outerTFields;
        sub.outerTFieldStatic = (enc.tFields && !enc.tFields->empty())
                                    ? enc.tFieldStatic
                                    : enc.outerTFieldStatic;
    } else {
        sub.outerBinary = "";
        sub.outerChain.clear();
        // Static nested/anonymous class: outer statics remain
        // visible unqualified, and #name still reaches the
        // outer peer's .t const/static fields.
        sub.outerTFields = (enc.tFields && !enc.tFields->empty()) ? enc.tFields
                                                 : enc.outerTFields;
        sub.outerTFieldStatic = (enc.tFields && !enc.tFields->empty())
                                    ? enc.tFieldStatic
                                    : enc.outerTFieldStatic;
        if (enc.ownerBinary != spec.binary)
            sub.staticFallbackBinary = enc.ownerBinary;
    }
    sub.mergeTClassBinary(spec.genericTypes);
    sub.anonSeed = spec.binary;
    sub.isConstructor = false;
    sub.isClinit = false;
    sub.initStmts.clear();
    sub.ctorPrefixParams.clear();
    sub.accessOverride = 0;
    sub.lambdaThisOuter = false;
    // Nested types in scope: enclosing scope + own nested members
    // + self by simple name.
    for (const TJMemberDecl& m : *spec.members)
        if (m.kind == TJMemberKind::NestedClass)
            sub.nestedTypesMut()[m.name] = spec.binary + "$" + m.name;
    if (!spec.simpleName.empty())
        sub.nestedTypesMut()[spec.simpleName] = spec.binary;

    // Constructor prefix: outer instance, captures, enum
    // name/ordinal. Synthetic parameter names ride in the
    // sub-context params; initStmts assign this$0/val$ after the
    // super call (javac assigns this$0 before super, but DEX
    // verification accepts either and field initializers here run
    // after both, so capture reads in initializers are safe).
    std::vector<std::string> prefixDescs;
    std::vector<std::pair<std::string, std::string>> prefixParams;
    std::vector<TJStmtPtr> captureAssigns;
    if (!spec.outerBinary.empty()) {
        prefixDescs.push_back(classDesc(spec.outerBinary));
        prefixParams.push_back({"this$0", prefixDescs.back()});
        captureAssigns.push_back(
            synthFieldAssign("this$0", synthIdent("this$0")));
    }
    for (const auto& kv : spec.captures) {
        prefixDescs.push_back(kv.second);
        prefixParams.push_back({"val$" + kv.first, kv.second});
        captureAssigns.push_back(synthFieldAssign(
            "val$" + kv.first, synthIdent("val$" + kv.first)));
    }
    if (spec.isEnum) {
        prefixDescs.push_back("Ljava/lang/String;");
        prefixParams.push_back({"$enum$name", prefixDescs.back()});
        prefixDescs.push_back("I");
        prefixParams.push_back({"$enum$ordinal", "I"});
    }

    struct FieldPlan {
        DexField field;
        int memberIndex = -1;
        std::string genericElem;
    };
    struct MethodPlan {
        TJMemberDecl decl;
        int memberIndex = -1;
        std::string descriptor;
        std::vector<std::string> paramDescs;
        std::string returnDesc = "V";
        uint32_t access = 0x0001;
        std::map<std::string, std::string> genericTypes;
    };
    std::vector<FieldPlan> fields;
    std::vector<MethodPlan> methods;
    std::vector<MethodPlan> ctors;
    // Initializer segments in textual order, per member index.
    struct InitSegment {
        int memberIndex;
        std::string memberName;
        std::vector<TJStmtPtr> stmts;
    };
    std::vector<InitSegment> staticInits;
    std::vector<InitSegment> instanceInits;
    std::vector<bool> memberInjected(spec.members->size(), true);
    if (acc) acc->membersTotal += static_cast<int>(spec.members->size());
    auto kindName = [](TJMemberKind kind) {
        switch (kind) {
            case TJMemberKind::Field: return "field";
            case TJMemberKind::Method: return "method";
            case TJMemberKind::Constructor: return "constructor";
            case TJMemberKind::NestedClass: return "nested";
            case TJMemberKind::StaticInit: return "static-init";
            case TJMemberKind::InstanceInit: return "instance-init";
        }
        return "other";
    };
    if (acc)
        for (const TJMemberDecl& m : *spec.members)
            acc->kindTotal[kindName(m.kind)]++;

    auto addField = [&](const std::string& name,
                        const std::string& desc, uint32_t access,
                        int memberIndex,
                        const std::string& genericElem = "") {
        for (const FieldPlan& f : fields)
            if (f.field.name == name && f.field.type == desc)
                return;
        DexField field;
        field.name = name;
        field.type = desc;
        field.accessFlags = access;
        fields.push_back({field, memberIndex, genericElem});
    };
    if (!spec.outerBinary.empty())
        addField("this$0", classDesc(spec.outerBinary),
                 0x0010 | 0x1000, -1);  // final synthetic
    for (const auto& kv : spec.captures)
        addField("val$" + kv.first, kv.second,
                 0x0002 | 0x0010 | 0x1000, -1);
    if (spec.isEnum) {
        for (const std::string& name : spec.enumConstants)
            addField(name, classDesc(spec.binary),
                     0x0001 | 0x0008 | 0x0010 | 0x4000, -1);
        addField("$VALUES", "[" + classDesc(spec.binary),
                 0x0002 | 0x0008 | 0x0010 | 0x1000, -1);
    }

    {
        TjClassModel provisional;
        provisional.binaryName = spec.binary;
        provisional.superBinary = spec.superBinary;
        provisional.interfaces = spec.interfaces;
        provisional.isInterface = spec.isInterface;
        provisional.isEnum = spec.isEnum;
        if (!findPeer(spec.binary))
            putPeer(spec.binary, provisional);
    }
    // Nested type members first: generate them (recursively) so
    // their models are registered before other member bodies
    // lower. Their own accounting merges into ours.
    std::vector<DexClass> nestedGenerated;
    for (size_t i = 0; i < spec.members->size(); i++) {
        const TJMemberDecl& m = (*spec.members)[i];
        if (m.kind != TJMemberKind::NestedClass) continue;
        bool outerInstance = !hasModifier(m, "static") &&
                             !spec.isInterface && !spec.isEnum &&
                             m.nestedKind != "interface" &&
                             m.nestedKind != "enum" &&
                             m.nestedKind != "@interface";
        TjClassResult nested = generateNested(
            m, spec.binary + "$" + m.name, outerInstance, sub);
        if (acc) {
            acc->membersTotal += nested.membersTotal;
            acc->membersInjected += nested.membersInjected;
            for (const auto& kv : nested.kindTotal)
                acc->kindTotal[kv.first] += kv.second;
            for (const auto& kv : nested.kindInjected)
                acc->kindInjected[kv.first] += kv.second;
            for (const auto& kv : nested.memberCategories)
                acc->memberCategories[kv.first] += kv.second;
            for (const std::string& f : nested.memberFailures)
                acc->memberFailures.push_back(f);
        }
        anonClasses += nested.anonClasses;
        lambdaClasses += nested.lambdaClasses;
        if (nested.ok) {
            nestedGenerated.push_back(nested.cls);
            registerGeneratedModel(nested.cls);
            for (const DexClass& g : nested.generatedClasses)
                nestedGenerated.push_back(g);
            mergeAccessors(nested.accessors, nested.nestAccess);
        } else {
            memberInjected[i] = false;
            memberFail(static_cast<int>(i), m.name, nested.category,
                       nested.detail);
        }
    }

    // Member plans: fields, methods, constructors, initializers.
    for (size_t i = 0; i < spec.members->size(); i++) {
        const TJMemberDecl& m = (*spec.members)[i];
        int index = static_cast<int>(i);
        try {
            switch (m.kind) {
                case TJMemberKind::Field: {
                    std::string baseDesc = typeDescIn(sub, m.type);
                    std::string genericElem;
                    if (!m.type.genericArgs.empty()) {
                        size_t pick = 0;
                        if (m.type.genericArgs.size() >= 2 &&
                            m.type.name.find("Map") !=
                                std::string::npos)
                            pick = 1;
                        try {
                            genericElem = typeDescIn(
                                sub, m.type.genericArgs[pick]);
                        } catch (const Fail&) {
                            genericElem.clear();
                        }
                    }
                    uint32_t access = accessOfModifiers(m.modifiers, 0);
                    if (spec.isInterface)
                        access |= 0x0001 | 0x0008 | 0x0010;
                    bool isStatic = (access & 0x0008) != 0;
                    for (const TJVarDeclarator& d : m.declarators) {
                        std::string desc = baseDesc;
                        for (int k = 0; k < d.arrayDims; k++)
                            desc = "[" + desc;
                        addField(d.name, desc, access, index,
                                 genericElem);
                        if (d.hasInit && d.init) {
                            DexValue constant;
                            bool isConstant =
                                isStatic && (access & 0x0010) &&
                                literalConstant(d.init, desc,
                                                constant);
                            if (isConstant) {
                                for (FieldPlan& f : fields)
                                    if (f.field.name == d.name &&
                                        f.field.type == desc)
                                        f.field.constantValue = constant;
                            } else {
                                TJStmtPtr assign =
                                    isStatic
                                        ? synthAssign(synthIdent(d.name),
                                                      d.init)
                                        : synthFieldAssign(d.name,
                                                           d.init);
                                InitSegment seg;
                                seg.memberIndex = index;
                                seg.memberName = d.name;
                                seg.stmts = {assign};
                                (isStatic ? staticInits
                                          : instanceInits)
                                    .push_back(seg);
                            }
                        }
                    }
                    break;
                }
                case TJMemberKind::Method: {
                    MethodPlan plan;
                    plan.decl = m;
                    plan.memberIndex = index;
                    plan.genericTypes = erasureTypes(m, sub);
                    TjLeafContext methodCtx = sub;
                    methodCtx.mergeTClassBinary(plan.genericTypes);
                    plan.descriptor = memberDescriptorIn(
                        methodCtx, m, {}, plan.paramDescs,
                        plan.returnDesc);
                    plan.access = accessOfModifiers(
                        m.modifiers, spec.isInterface ? 0x0001 : 0);
                    if (spec.isInterface &&
                        !(plan.access & (0x0008 | 0x0002)) &&
                        !hasModifier(m, "default"))
                        plan.access |= 0x0400;  // abstract
                    if (hasModifier(m, "default"))
                        plan.access &= ~0x0400u;
                    for (const TJParam& p : m.params)
                        if (p.isVarArgs) plan.access |= 0x0080;
                    methods.push_back(plan);
                    break;
                }
                case TJMemberKind::Constructor: {
                    if (spec.isInterface)
                        fail("signature",
                             "constructor in interface " + spec.binary);
                    MethodPlan plan;
                    plan.decl = m;
                    plan.memberIndex = index;
                    plan.genericTypes = erasureTypes(m, sub);
                    TjLeafContext methodCtx = sub;
                    methodCtx.mergeTClassBinary(plan.genericTypes);
                    plan.descriptor = memberDescriptorIn(
                        methodCtx, m, prefixDescs, plan.paramDescs,
                        plan.returnDesc);
                    plan.access = accessOfModifiers(m.modifiers, 0);
                    plan.access &= ~(0x0008u | 0x0400u | 0x0100u |
                                     0x0010u);
                    ctors.push_back(plan);
                    break;
                }
                case TJMemberKind::StaticInit: {
                    InitSegment seg;
                    seg.memberIndex = index;
                    seg.memberName = "<clinit>";
                    if (m.body) seg.stmts = m.body->stmts;
                    staticInits.push_back(seg);
                    break;
                }
                case TJMemberKind::InstanceInit: {
                    InitSegment seg;
                    seg.memberIndex = index;
                    seg.memberName = "<init>";
                    if (m.body) seg.stmts = m.body->stmts;
                    instanceInits.push_back(seg);
                    break;
                }
                case TJMemberKind::NestedClass:
                    break;  // generated above
            }
        } catch (const Fail& f) {
            memberInjected[i] = false;
            memberFail(index, m.name, f.category, f.detail);
        }
    }
    bool hasNoArgCtor = false;
    for (const MethodPlan& plan : ctors)
        if (plan.decl.params.empty() && spec.superArgDescs.empty())
            hasNoArgCtor = true;
    if ((ctors.empty() || (spec.peerDefaultCtor && !hasNoArgCtor)) &&
        !spec.isInterface) {
        // Default constructor: prefix parameters only.
        MethodPlan plan;
        plan.memberIndex = -1;
        plan.decl.kind = TJMemberKind::Constructor;
        plan.decl.name = spec.simpleName;
        plan.decl.hasBody = true;
        auto body = makeTNode<TJStmt>();
        body->kind = TJStmtKind::Block;
        plan.decl.body = body;
        plan.paramDescs = prefixDescs;
        plan.descriptor = "(";
        for (const std::string& pd : prefixDescs)
            plan.descriptor += pd;
        // Anonymous class super arguments trail the prefix.
        for (size_t k = 0; k < spec.superArgDescs.size(); k++) {
            plan.paramDescs.push_back(spec.superArgDescs[k]);
            plan.descriptor += spec.superArgDescs[k];
        }
        plan.descriptor += ")V";
        plan.access = spec.isEnum ? 0x0002
                      : (spec.accessFlags & 0x0001) ? 0x0001
                                                    : 0;
        ctors.push_back(plan);
    }

    // Register the class model before lowering bodies so member
    // bodies can reference the class itself, its fields, and its
    // constructors (field hiding resolves nearest-first through
    // lookupMembers, so a same-named superclass field keeps its
    // own slot and super.field reaches it).
    {
        TjClassModel model;
        model.binaryName = spec.binary;
        model.superBinary = spec.superBinary;
        model.interfaces = spec.interfaces;
        model.isInterface = spec.isInterface;
        model.isEnum = spec.isEnum;
        for (const FieldPlan& f : fields) {
            TjPeerMember member;
            member.name = f.field.name;
            member.descriptor = f.field.type;
            member.accessFlags = f.field.accessFlags;
            member.isStatic = (f.field.accessFlags & 0x0008) != 0;
            member.isField = true;
            member.genericElem = f.genericElem;
            model.members.push_back(member);
        }
        for (const MethodPlan& plan : methods) {
            TjPeerMember member;
            member.name = plan.decl.name;
            member.descriptor = plan.descriptor;
            member.accessFlags = plan.access;
            member.isStatic = (plan.access & 0x0008) != 0;
            model.members.push_back(member);
        }
        for (const MethodPlan& plan : ctors) {
            TjPeerMember member;
            member.name = "<init>";
            member.descriptor = plan.descriptor;
            member.accessFlags = plan.access;
            model.members.push_back(member);
        }
        if (spec.isEnum) {
            TjPeerMember values;
            values.name = "values";
            values.descriptor = "()[" + classDesc(spec.binary);
            values.accessFlags = 0x0001 | 0x0008;
            values.isStatic = true;
            model.members.push_back(values);
            TjPeerMember valueOf;
            valueOf.name = "valueOf";
            valueOf.descriptor =
                "(Ljava/lang/String;)" + classDesc(spec.binary);
            valueOf.accessFlags = 0x0001 | 0x0008;
            valueOf.isStatic = true;
            model.members.push_back(valueOf);
        }
        // Top-level peer member injection: the peer model already
        // carries .t methods/fields/accessors; merge them in
        // instead of replacing the model with @code members only
        // (member bodies call #事件/.t methods on the owner).
        const TjClassModel* existing = findPeer(spec.binary);
        if (existing) {
            for (const TjPeerMember& member : existing->members) {
                bool duplicate = false;
                for (const TjPeerMember& have : model.members)
                    if (have.name == member.name &&
                        have.descriptor == member.descriptor &&
                        have.isField == member.isField)
                        duplicate = true;
                if (!duplicate) model.members.push_back(member);
            }
        }
        putPeer(spec.binary, model);
        sharePeersWith(sub);
    }

    for (const FieldPlan& f : fields) cls.fields.push_back(f.field);

    auto lowerMemberBody = [&](const MethodPlan& plan, bool isCtor,
                               const std::vector<TJStmtPtr>& bodyStmts,
                               const std::vector<TJStmtPtr>& inits,
                               bool mergeAccess = true) {
        TjLeafContext bodyCtx = sub;
        // Anonymous/lambda classes generated from different
        // member bodies must not collide: each body compiles in
        // a fresh Compiler whose counter restarts, so the seed
        // carries the member identity (name + descriptor).
        {
            std::string seed = spec.binary + "$" +
                               (isCtor ? std::string("init")
                                       : plan.decl.name);
            for (char c : plan.descriptor)
                seed += (c >= 'a' && c <= 'z') ||
                                (c >= 'A' && c <= 'Z') ||
                                (c >= '0' && c <= '9')
                            ? c
                            : '_';
            bodyCtx.anonSeed = seed;
        }
        bodyCtx.mergeTClassBinary(plan.genericTypes);
        bodyCtx.methodName = isCtor ? "<init>" : plan.decl.name;
        bodyCtx.isStatic = !isCtor && (plan.access & 0x0008) != 0;
        bodyCtx.returnDesc = plan.returnDesc;
        bodyCtx.accessOverride = plan.access;
        bodyCtx.params.clear();
        if (isCtor) {
            bodyCtx.params = prefixParams;
            for (size_t k = 0; k < spec.superArgDescs.size() &&
                               plan.memberIndex < 0;
                 k++)
                bodyCtx.params.push_back(
                    {"arg$" + std::to_string(k),
                     spec.superArgDescs[k]});
            bodyCtx.isConstructor = true;
            bodyCtx.initStmts = inits;
            for (const auto& p : prefixParams)
                bodyCtx.ctorPrefixParams.push_back(p.first);
        }
        for (size_t k = 0; k < plan.decl.params.size(); k++) {
            std::string pd = plan.paramDescs[
                (isCtor ? prefixDescs.size() : 0) + k];
            bodyCtx.params.push_back({plan.decl.params[k].name, pd});
            const TJTypeRef& ptype = plan.decl.params[k].type;
            if (!ptype.genericArgs.empty()) {
                size_t pick = 0;
                if (ptype.genericArgs.size() >= 2 &&
                    ptype.name.find("Map") != std::string::npos)
                    pick = 1;
                try {
                    bodyCtx.paramGenericElems[plan.decl.params[k]
                                                  .name] =
                        typeDescIn(bodyCtx, ptype.genericArgs[pick]);
                } catch (const Fail&) {
                }
            }
        }
        // Lambda desugaring: the SAM body sees `this` as the
        // enclosing instance.
        if (!spec.captures.empty() || !spec.outerBinary.empty()) {
            // (captures/outer already in sub)
        }
        return lowerSubBody(bodyStmts, bodyCtx, mergeAccess);
    };

    // Instance initializer segments: test each segment in a
    // synthetic constructor so one failing initializer does not
    // take down the whole constructor set (tolerant mode). The
    // segment's member is then counted not injected.
    std::vector<TJStmtPtr> instanceInitStmts = captureAssigns;
    for (const InitSegment& seg : instanceInits) {
        if (!spec.strict && !ctors.empty()) {
            // Probe in a copy of the first constructor, keeping
            // its explicit super(...)/this(...) delegation: a
            // bare synthetic constructor would demand an implicit
            // super() the superclass may not have (View and
            // friends), failing every field initializer of a
            // perfectly valid class.
            MethodPlan probe = ctors[0];
            probe.memberIndex = -1;
            std::vector<TJStmtPtr> delegation;
            if (probe.decl.body && !probe.decl.body->stmts.empty()) {
                const TJStmtPtr& first = probe.decl.body->stmts[0];
                if (first && first->kind == TJStmtKind::ExprStmt &&
                    first->expr &&
                    first->expr->kind == TJExprKind::Call &&
                    first->expr->object &&
                    (first->expr->object->kind ==
                         TJExprKind::Super ||
                     first->expr->object->kind == TJExprKind::This))
                    delegation.push_back(first);
            }
            TjResult test = lowerMemberBody(probe, true, delegation,
                                            seg.stmts, false);
            if (!test.ok) {
                if (seg.memberIndex >= 0)
                    memberInjected[seg.memberIndex] = false;
                memberFail(seg.memberIndex, seg.memberName,
                           test.category, test.detail);
                continue;
            }
        }
        instanceInitStmts.insert(instanceInitStmts.end(),
                                 seg.stmts.begin(), seg.stmts.end());
    }

    // Constructors.
    for (const MethodPlan& plan : ctors) {
        std::vector<TJStmtPtr> bodyStmts;
        if (plan.decl.body) bodyStmts = plan.decl.body->stmts;
        if (spec.isEnum) {
            // Enum constructors chain to Enum.<init>(String,int)
            // with the synthetic name/ordinal parameters; source
            // enum constructors cannot write the super call.
            bool hasDelegation =
                !bodyStmts.empty() && bodyStmts[0] &&
                bodyStmts[0]->kind == TJStmtKind::ExprStmt &&
                bodyStmts[0]->expr &&
                bodyStmts[0]->expr->kind == TJExprKind::Call &&
                bodyStmts[0]->expr->object &&
                (bodyStmts[0]->expr->object->kind ==
                     TJExprKind::Super ||
                 bodyStmts[0]->expr->object->kind ==
                     TJExprKind::This);
            if (!hasDelegation)
                bodyStmts.insert(
                    bodyStmts.begin(),
                    synthDelegation(true,
                                    {synthIdent("$enum$name"),
                                     synthIdent("$enum$ordinal")}));
        }
        if (plan.memberIndex < 0 && !spec.superArgDescs.empty()) {
            // Anonymous class default constructor forwards the
            // creation-site arguments to the superclass.
            std::vector<TJExprPtr> args;
            for (size_t k = 0; k < spec.superArgDescs.size(); k++)
                args.push_back(
                    synthIdent("arg$" + std::to_string(k)));
            bodyStmts.insert(bodyStmts.begin(),
                             synthDelegation(true, args));
        }
        TjResult result =
            lowerMemberBody(plan, true, bodyStmts, instanceInitStmts);
        if (result.ok) {
            cls.methods.push_back(result.method);
        } else {
            if (plan.memberIndex >= 0)
                memberInjected[plan.memberIndex] = false;
            memberFail(plan.memberIndex, "<init>", result.category,
                       result.detail);
            // Trap constructor: chain to the superclass ()V
            // constructor and ignore arguments, so the class
            // loads and instantiation does not crash the verifier.
            // The failure is counted above, never hidden.
            DexMethod trap;
            trap.name = "<init>";
            trap.descriptor = plan.descriptor;
            trap.accessFlags = plan.access | 0x10000;
            int ins = 1;
            for (const std::string& pd : plan.paramDescs)
                ins += descWords(pd);
            trap.registersSize = static_cast<uint16_t>(ins);
            trap.insSize = static_cast<uint16_t>(ins);
            trap.outsSize = 1;
            trap.code = {0x1070, 0x0000, 0x0000, 0x000e};
            DexRefFixup fix;
            fix.kind = DexRefFixup::Kind::Method;
            fix.codeUnitOffset = 1;
            fix.owner = classDesc(spec.superBinary);
            fix.name = "<init>";
            fix.descriptor = "()V";
            trap.fixups.push_back(fix);
            cls.methods.push_back(trap);
        }
    }

    // Methods.
    for (const MethodPlan& plan : methods) {
        bool isAbstract = (plan.access & 0x0400) != 0;
        if (isAbstract || !plan.decl.hasBody) {
            DexMethod decl;
            decl.name = plan.decl.name;
            decl.descriptor = plan.descriptor;
            decl.accessFlags = plan.access;
            if (!isAbstract && !(plan.access & 0x0100))
                decl.accessFlags |= 0x0400;
            // No body to desugar: declared-synchronized only,
            // bare ACC_SYNCHRONIZED is native-only in DEX.
            if ((decl.accessFlags & 0x0020) &&
                !(decl.accessFlags & 0x0100))
                decl.accessFlags =
                    (decl.accessFlags & ~0x0020u) | 0x20000u;
            if (decl.accessFlags & 0x0400)
                cls.accessFlags |= 0x0400;
            cls.methods.push_back(decl);
            continue;
        }
        std::vector<TJStmtPtr> bodyStmts;
        if (plan.decl.body) bodyStmts = plan.decl.body->stmts;
        TjResult result = lowerMemberBody(plan, false, bodyStmts, {});
        if (result.ok) {
            cls.methods.push_back(result.method);
        } else {
            if (plan.memberIndex >= 0)
                memberInjected[plan.memberIndex] = false;
            memberFail(plan.memberIndex, plan.decl.name,
                       result.category, result.detail);
            DexMethod trap;
            trap.name = plan.decl.name;
            trap.descriptor = plan.descriptor;
            trap.accessFlags = plan.access | 0x0100;
            trap.accessFlags &= ~0x0400u;
            cls.methods.push_back(trap);
        }
    }

    // Bridge methods (JVMS 4.6 / JLS 8.4.8.3, javac shape): a
    // declared method that overrides a supertype method under a
    // different erased descriptor -- covariant return
    // (Callable<Integer>.call(): Integer vs erased call(): Object)
    // or generic parameter narrowing (Comparator<String>
    // .compare(String,String) vs erased compare(Object,Object)) --
    // does not satisfy dispatch through the erased descriptor;
    // without a synthetic bridge the VM throws
    // AbstractMethodError at the invoke-interface/virtual site
    // (P7d device failure: compute=0, the Error escaped the
    // source catch (Exception) and the leaf glue returned 0).
    // Generate ACC_BRIDGE|ACC_SYNTHETIC delegating methods for
    // every such override. Parameter narrowing only bridges an
    // abstract supertype method: against a concrete supertype
    // method a narrower parameter is an overload in Java, and
    // bridging it would hijack the supertype implementation.
    // Same-parameter covariant return is always an override
    // (overloads cannot differ only in return type).
    if (!spec.isInterface) {
        auto packageOf = [](const std::string& binary) {
            size_t slash = binary.rfind('/');
            return slash == std::string::npos
                       ? std::string()
                       : binary.substr(0, slash);
        };
        auto unboxName = [](const std::string& prim) {
            static const std::map<std::string, std::string> m = {
                {"Z", "booleanValue"}, {"B", "byteValue"},
                {"C", "charValue"},    {"S", "shortValue"},
                {"I", "intValue"},     {"J", "longValue"},
                {"F", "floatValue"},   {"D", "doubleValue"}};
            auto it = m.find(prim);
            return it == m.end() ? std::string() : it->second;
        };
        // Ancestors: superclass chain + interfaces, transitively.
        std::vector<std::string> ancestors;
        {
            std::set<std::string> seen{spec.binary};
            std::vector<std::string> seeds;
            if (!spec.superBinary.empty())
                seeds.push_back(spec.superBinary);
            for (const std::string& i : spec.interfaces)
                seeds.push_back(i);
            for (const std::string& seed : seeds) {
                auto hier = hierarchy(seed);
                for (const std::string& anc : *hier)
                    if (seen.insert(anc).second)
                        ancestors.push_back(anc);
            }
        }
        std::set<std::string> have;
        for (const DexMethod& m : cls.methods)
            have.insert(m.name + m.descriptor);
        std::vector<DexMethod> bridges;
        for (const DexMethod& declared : cls.methods) {
            if (declared.name == "<init>" ||
                declared.name == "<clinit>")
                continue;
            if (declared.accessFlags & (0x0008 | 0x0002 | 0x0400))
                continue;  // static / private / abstract
            if (declared.code.empty() &&
                !(declared.accessFlags & 0x0100))
                continue;  // no implementation to delegate to
            MethodSig dsig = parseMethodDesc(declared.descriptor);
            for (const std::string& anc : ancestors) {
                auto view = viewOf(anc);
                for (const MemberInfo& super : view->members) {
                    if (super.isField || super.isStatic ||
                        super.name != declared.name ||
                        super.descriptor == declared.descriptor)
                        continue;
                    if (super.access & (0x0002 | 0x0010))
                        continue;  // private / final: no override
                    if (!(super.access & (0x0001 | 0x0004)) &&
                        packageOf(anc) != packageOf(spec.binary))
                        continue;  // package-private, other package
                    if (have.count(super.name + super.descriptor))
                        continue;
                    MethodSig bsig =
                        parseMethodDesc(super.descriptor);
                    if (bsig.params.size() != dsig.params.size())
                        continue;
                    bool paramsDiffer = false;
                    bool compatible = true;
                    for (size_t k = 0; k < bsig.params.size(); k++) {
                        const std::string& bp = bsig.params[k];
                        const std::string& dp = dsig.params[k];
                        if (bp == dp) continue;
                        paramsDiffer = true;
                        if (isRefDesc(bp) && isRefDesc(dp) &&
                            isSubtypeDesc(dp, bp))
                            continue;
                        if (isRefDesc(bp) && isPrimDesc(dp) &&
                            isSubtypeDesc(boxedDesc(dp), bp))
                            continue;
                        if (isPrimDesc(bp) && isRefDesc(dp) &&
                            unboxedDesc(dp) == bp)
                            continue;
                        compatible = false;
                    }
                    if (!compatible) continue;
                    if (paramsDiffer && !(super.access & 0x0400))
                        continue;  // overload, not an override
                    const std::string& br = bsig.ret;
                    const std::string& dr = dsig.ret;
                    if (br != dr) {
                        bool retOk =
                            (isRefDesc(br) && isRefDesc(dr) &&
                             isSubtypeDesc(dr, br)) ||
                            (isRefDesc(br) && isPrimDesc(dr) &&
                             isSubtypeDesc(boxedDesc(dr), br)) ||
                            (isPrimDesc(br) && isRefDesc(dr) &&
                             unboxedDesc(dr) == br);
                        if (!retOk) continue;
                    }
                    have.insert(super.name + super.descriptor);
                    // Emit the delegating bridge body by hand
                    // (DEX formats: move*/from16 22x, check-cast
                    // 21c, invoke-*/range 3rc, move-result* 11x,
                    // return* 11x).
                    DexMethod bridge;
                    bridge.name = super.name;
                    bridge.descriptor = super.descriptor;
                    bridge.accessFlags =
                        (declared.accessFlags & 0x0007) | 0x0040 |
                        0x1000;  // ACC_BRIDGE | ACC_SYNTHETIC
                    int insWords = 1;
                    for (const std::string& p : bsig.params)
                        insWords += descWords(p);
                    int blockWords = 1;
                    for (const std::string& p : dsig.params)
                        blockWords += descWords(p);
                    int registers = insWords + blockWords + 2;
                    int thisReg = registers - insWords;
                    bridge.registersSize =
                        static_cast<uint16_t>(registers);
                    bridge.insSize = static_cast<uint16_t>(insWords);
                    int outs = blockWords;
                    auto unit = [&](uint16_t u) {
                        bridge.code.push_back(u);
                    };
                    auto fixup = [&](DexRefFixup::Kind kind,
                                     const std::string& owner,
                                     const std::string& name,
                                     const std::string& desc) {
                        DexRefFixup fix;
                        fix.kind = kind;
                        fix.codeUnitOffset =
                            static_cast<uint32_t>(bridge.code.size());
                        fix.owner = owner;
                        fix.name = name;
                        fix.descriptor = desc;
                        bridge.fixups.push_back(fix);
                        unit(0);
                    };
                    auto moveReg = [&](int dst, int src,
                                       const std::string& desc) {
                        uint16_t op = isWideDesc(desc)   ? 0x03
                                      : isRefDesc(desc) ? 0x08
                                                        : 0x02;
                        unit(static_cast<uint16_t>(
                            op | (dst << 8)));
                        unit(static_cast<uint16_t>(src));
                    };
                    moveReg(0, thisReg, "Ljava/lang/Object;");
                    int srcReg = thisReg + 1;
                    int dstReg = 1;
                    for (size_t k = 0; k < bsig.params.size(); k++) {
                        const std::string& bp = bsig.params[k];
                        const std::string& dp = dsig.params[k];
                        if (bp == dp) {
                            moveReg(dstReg, srcReg, dp);
                        } else if (isRefDesc(bp) && isRefDesc(dp)) {
                            moveReg(dstReg, srcReg, bp);
                            unit(static_cast<uint16_t>(
                                0x1f | (dstReg << 8)));
                            fixup(DexRefFixup::Kind::Type, "", "",
                                  dp);
                        } else if (isRefDesc(bp) && isPrimDesc(dp)) {
                            std::string boxed = boxedDesc(dp);
                            moveReg(dstReg, srcReg, bp);
                            unit(static_cast<uint16_t>(
                                0x1f | (dstReg << 8)));
                            fixup(DexRefFixup::Kind::Type, "", "",
                                  boxed);
                            unit(static_cast<uint16_t>(0x74 |
                                                       (1 << 8)));
                            fixup(DexRefFixup::Kind::Method, boxed,
                                  unboxName(dp), "()" + dp);
                            unit(static_cast<uint16_t>(dstReg));
                            unit(static_cast<uint16_t>(
                                (isWideDesc(dp) ? 0x0b : 0x0a) |
                                (dstReg << 8)));
                            if (outs < 1) outs = 1;
                        } else {  // prim bridge param, wrapper declared
                            std::string boxed = boxedDesc(bp);
                            unit(static_cast<uint16_t>(
                                0x77 | (descWords(bp) << 8)));
                            fixup(DexRefFixup::Kind::Method, boxed,
                                  "valueOf",
                                  "(" + bp + ")" + boxed);
                            unit(static_cast<uint16_t>(srcReg));
                            unit(static_cast<uint16_t>(
                                0x0c | (dstReg << 8)));
                            if (outs < descWords(bp))
                                outs = descWords(bp);
                        }
                        srcReg += descWords(bp);
                        dstReg += descWords(dp);
                    }
                    unit(static_cast<uint16_t>(0x74 |
                                               (blockWords << 8)));
                    fixup(DexRefFixup::Kind::Method,
                          classDesc(spec.binary), declared.name,
                          declared.descriptor);
                    unit(0);
                    if (br == "V") {
                        unit(0x000e);  // return-void
                    } else if (isRefDesc(dr)) {
                        unit(0x000c);  // move-result-object v0
                        if (isPrimDesc(br)) {
                            std::string boxed = boxedDesc(br);
                            unit(0x001f);  // check-cast v0
                            fixup(DexRefFixup::Kind::Type, "", "",
                                  boxed);
                            unit(static_cast<uint16_t>(0x74 |
                                                       (1 << 8)));
                            fixup(DexRefFixup::Kind::Method, boxed,
                                  unboxName(br), "()" + br);
                            unit(0);
                            unit(static_cast<uint16_t>(
                                isWideDesc(br) ? 0x0b : 0x0a));
                            unit(static_cast<uint16_t>(
                                (isWideDesc(br) ? 0x10 : 0x0f)));
                            if (outs < 1) outs = 1;
                        } else {
                            unit(0x0011);  // return-object v0
                        }
                    } else {  // declared prim return
                        unit(static_cast<uint16_t>(
                            isWideDesc(dr) ? 0x0b : 0x0a));
                        if (isRefDesc(br)) {
                            std::string boxed = boxedDesc(dr);
                            unit(static_cast<uint16_t>(
                                0x77 | (descWords(dr) << 8)));
                            fixup(DexRefFixup::Kind::Method, boxed,
                                  "valueOf",
                                  "(" + dr + ")" + boxed);
                            unit(0);
                            unit(0x000c);  // move-result-object v0
                            unit(0x0011);  // return-object v0
                            if (outs < descWords(dr))
                                outs = descWords(dr);
                        } else {
                            unit(static_cast<uint16_t>(
                                isWideDesc(br) ? 0x10 : 0x0f));
                        }
                    }
                    bridge.outsSize = static_cast<uint16_t>(outs);
                    bridges.push_back(bridge);
                }
            }
        }
        for (const DexMethod& bridge : bridges) {
            cls.methods.push_back(bridge);
            TjPeerMember member;
            member.name = bridge.name;
            member.descriptor = bridge.descriptor;
            member.accessFlags = bridge.accessFlags;
            if (TjClassModel* pit = mutablePeer(spec.binary))
                pit->members.push_back(member);
        }
    }

    // Enum values()/valueOf() in the javac shape.
    if (spec.isEnum) {
        std::string selfDesc = classDesc(spec.binary);
        std::string arrayDesc = "[" + selfDesc;
        {
            DexMethod values;
            values.name = "values";
            values.descriptor = "()" + arrayDesc;
            values.accessFlags = 0x0001 | 0x0008;
            values.registersSize = 1;
            values.insSize = 0;
            values.outsSize = 1;
            // sget-object v0, $VALUES; invoke-virtual {v0},
            // Object.clone; move-result-object v0;
            // check-cast v0, [L...;; return-object v0
            values.code = {0x0062, 0x0000, 0x106e, 0x0000, 0x0000,
                           0x000c, 0x001f, 0x0000, 0x0011};
            DexRefFixup f1;
            f1.kind = DexRefFixup::Kind::Field;
            f1.codeUnitOffset = 1;
            f1.owner = selfDesc;
            f1.name = "$VALUES";
            f1.descriptor = arrayDesc;
            DexRefFixup f2;
            f2.kind = DexRefFixup::Kind::Method;
            f2.codeUnitOffset = 3;
            f2.owner = arrayDesc;
            f2.name = "clone";
            f2.descriptor = "()Ljava/lang/Object;";
            DexRefFixup f3;
            f3.kind = DexRefFixup::Kind::Type;
            f3.codeUnitOffset = 7;
            f3.descriptor = arrayDesc;
            values.fixups = {f1, f2, f3};
            cls.methods.push_back(values);
        }
        {
            DexMethod valueOf;
            valueOf.name = "valueOf";
            valueOf.descriptor =
                "(Ljava/lang/String;)" + selfDesc;
            valueOf.accessFlags = 0x0001 | 0x0008;
            valueOf.registersSize = 2;
            valueOf.insSize = 1;
            valueOf.outsSize = 2;
            // const-class v0, L...;; invoke-static {v0, v1},
            // Enum.valueOf; move-result-object v0;
            // check-cast v0, L...;; return-object v0
            valueOf.code = {0x001c, 0x0000, 0x2071, 0x0000, 0x0010,
                            0x000c, 0x001f, 0x0000, 0x0011};
            DexRefFixup f1;
            f1.kind = DexRefFixup::Kind::Type;
            f1.codeUnitOffset = 1;
            f1.descriptor = selfDesc;
            DexRefFixup f2;
            f2.kind = DexRefFixup::Kind::Method;
            f2.codeUnitOffset = 3;
            f2.owner = "Ljava/lang/Enum;";
            f2.name = "valueOf";
            f2.descriptor =
                "(Ljava/lang/Class;Ljava/lang/String;)"
                "Ljava/lang/Enum;";
            DexRefFixup f3;
            f3.kind = DexRefFixup::Kind::Type;
            f3.codeUnitOffset = 7;
            f3.descriptor = selfDesc;
            valueOf.fixups = {f1, f2, f3};
            cls.methods.push_back(valueOf);
        }
    }

    // <clinit>: enum constant construction first, then static
    // initializer segments in textual order.
    std::vector<TJStmtPtr> clinitStmts;
    if (spec.isEnum) {
        for (size_t k = 0; k < spec.enumConstants.size(); k++) {
            auto created = makeTNode<TJExpr>();
            created->kind = TJExprKind::New;
            created->type.name = spec.simpleName;
            auto nameLit = makeTNode<TJExpr>();
            nameLit->kind = TJExprKind::Literal;
            nameLit->literalKind = "string";
            nameLit->literalText =
                "\"" + spec.enumConstants[k] + "\"";
            auto ordLit = makeTNode<TJExpr>();
            ordLit->kind = TJExprKind::Literal;
            ordLit->literalKind = "int";
            ordLit->literalText = std::to_string(k);
            created->args = {nameLit, ordLit};
            if (k < spec.enumConstantArgs.size())
                for (const TJExprPtr& a : spec.enumConstantArgs[k])
                    created->args.push_back(a);
            clinitStmts.push_back(synthAssign(
                synthIdent(spec.enumConstants[k]), created));
        }
        auto arrayInit = makeTNode<TJExpr>();
        arrayInit->kind = TJExprKind::NewArray;
        arrayInit->type.name = spec.simpleName;
        arrayInit->type.arrayDims = 1;
        for (const std::string& name : spec.enumConstants)
            arrayInit->arrayInit.push_back(synthIdent(name));
        clinitStmts.push_back(
            synthAssign(synthIdent("$VALUES"), arrayInit));
    }
    std::vector<InitSegment> keptStaticInits;
    for (const InitSegment& seg : staticInits) {
        if (!spec.strict) {
            TjLeafContext probeCtx = sub;
            probeCtx.methodName = "<clinit>";
            probeCtx.isStatic = true;
            probeCtx.isClinit = true;
            probeCtx.returnDesc = "V";
            probeCtx.accessOverride = 0x0008 | 0x10000;
            TjResult test = lowerSubBody(seg.stmts, probeCtx, false);
            if (!test.ok) {
                if (seg.memberIndex >= 0)
                    memberInjected[seg.memberIndex] = false;
                memberFail(seg.memberIndex, seg.memberName,
                           test.category, test.detail);
                continue;
            }
        }
        keptStaticInits.push_back(seg);
    }
    for (const InitSegment& seg : keptStaticInits)
        clinitStmts.insert(clinitStmts.end(), seg.stmts.begin(),
                           seg.stmts.end());
    if (!clinitStmts.empty()) {
        TjLeafContext clinitCtx = sub;
        clinitCtx.methodName = "<clinit>";
        clinitCtx.isStatic = true;
        clinitCtx.isClinit = true;
        clinitCtx.returnDesc = "V";
        clinitCtx.accessOverride = 0x0008 | 0x10000;
        TjResult result = lowerSubBody(clinitStmts, clinitCtx);
        if (result.ok) {
            cls.methods.push_back(result.method);
        } else {
            memberFail(-1, "<clinit>", result.category,
                       result.detail);
        }
    }

    if (acc)
        for (size_t i = 0; i < memberInjected.size(); i++)
            if (memberInjected[i]) {
                acc->membersInjected++;
                acc->kindInjected[kindName((*spec.members)[i].kind)]++;
            }
    for (const DexClass& g : nestedGenerated)
        generatedClasses.push_back(g);
    return cls;
}

Compiler::Value Compiler::generateAnonClass(const TJExpr& e) {
    std::string desc = typeDescOf(e.type);
    std::string binary = binaryOfDesc(desc);
    if (binary.empty())
        fail("anon-class", "anonymous class of non-class " + desc);
    auto view = viewOf(binary);
    if (!view->found)
        fail("unresolved-type",
             "anonymous class supertype " + binary + " not found");
    // Normalize members: anonMethods + anonMembers.
    std::vector<TJMemberDecl> members;
    std::set<std::string> ownFields, ownMethods;
    for (const TJAnonMethod& m : e.anonMethods) {
        TJMemberDecl decl;
        decl.kind = TJMemberKind::Method;
        decl.annotations = m.annotations;
        decl.modifiers = m.modifiers;
        decl.hasType = m.hasReturnType;
        decl.type = m.returnType;
        decl.name = m.name;
        decl.params = m.params;
        decl.hasBody = m.body != nullptr;
        decl.body = m.body;
        decl.pos = m.pos;
        members.push_back(decl);
        ownMethods.insert(m.name);
    }
    for (const TJStmtPtr& s : e.anonMembers) {
        if (!s || s->kind != TJStmtKind::Member) continue;
        members.push_back(s->member);
        if (s->member.kind == TJMemberKind::Field)
            for (const TJVarDeclarator& d : s->member.declarators)
                ownFields.insert(d.name);
        if (s->member.kind == TJMemberKind::Method)
            ownMethods.insert(s->member.name);
    }
    Scan scan;
    for (const TJMemberDecl& m : members) scanMember(m, scan);
    CaptureInfo capture =
        analyzeCaptures(scan, ownFields, ownMethods, false);

    // Super-constructor arguments are compiled at the creation
    // site in the enclosing scope.
    std::vector<Value> superArgs = compileArgs(e.args);

    ClassBuildSpec spec;
    spec.binary = nextAnonBinary();
    spec.accessFlags = 0x0001 | 0x0010 | 0x1000;  // public final synthetic
    spec.members = &members;
    spec.captures = capture.captures;
    spec.strict = true;
    if (view->isInterface) {
        spec.superBinary = "java/lang/Object";
        spec.interfaces = {binary};
        if (!superArgs.empty())
            fail("anon-class",
                 "anonymous interface implementation with "
                 "constructor arguments");
    } else {
        spec.superBinary = binary;
        for (const Value& arg : superArgs)
            spec.superArgDescs.push_back(arg.desc);
    }
    if (capture.outer) spec.outerBinary = ctx.ownerBinary;
    DexClass cls = buildClassMembers(spec);
    generatedClasses.push_back(cls);
    registerGeneratedModel(cls);
    anonClasses++;

    // Instantiate: new-instance + invoke-direct <init> with
    // (outer?, captures..., super args...).
    Value object = makeValue(classDesc(spec.binary));
    unit(static_cast<uint16_t>(0x22 | (object.reg << 8)));
    fixup(DexRefFixup::Kind::Type, "", "", classDesc(spec.binary));
    std::vector<Value> ctorArgs;
    if (capture.outer) {
        Value outer;
        outer.reg = thisReg;
        outer.desc = classDesc(ctx.ownerBinary);
        ctorArgs.push_back(outer);
    }
    for (const auto& kv : capture.captures)
        ctorArgs.push_back(captureValue(kv.first, kv.second));
    for (const Value& arg : superArgs) ctorArgs.push_back(arg);
    std::string ctorDesc = "(";
    for (const Value& arg : ctorArgs) ctorDesc += arg.desc;
    ctorDesc += ")V";
    MemberInfo ctor;
    ctor.owner = spec.binary;
    ctor.name = "<init>";
    ctor.descriptor = ctorDesc;
    ctor.access = 0x0001;
    emitInvoke(ctor, object.reg, classDesc(spec.binary), ctorArgs,
               false, 0x70);
    // The value's static type is the supertype/interface.
    object.desc = desc;
    return object;
}

int Compiler::generateLambda(const Value& v, const std::string& to,
                             const std::string& what) {
    const TJExpr& e = *v.lambdaExpr;
    std::string binary = binaryOfDesc(to);
    MemberInfo sam;
    if (binary.empty() || !samMethod(binary, sam))
        fail("lambda", "lambda target " + to +
                           " is not a functional interface (" +
                           what + ")");
    MethodSig sig = parseMethodDesc(sam.descriptor);

    TJMemberDecl method;
    method.kind = TJMemberKind::Method;
    method.modifiers = {"public"};
    method.name = sam.name;
    method.hasType = true;
    // Return/parameter descriptors are taken from the SAM
    // directly (erasure); the declaration types below only feed
    // descriptor construction, so spell them via a synthetic
    // context-free path: build the method plan by hand instead.
    Scan scan;
    std::vector<TJStmtPtr> bodyStmts;
    if (e.kind == TJExprKind::Lambda) {
        if (e.lambdaParams.size() != sig.params.size())
            fail("lambda", "lambda parameter count does not match " +
                               binary + "." + sam.name);
        for (size_t k = 0; k < e.lambdaParams.size(); k++) {
            TJParam param;
            param.name = e.lambdaParams[k].second;
            // Explicit parameter type wins when written; the
            // descriptor still comes from the SAM (erasure), so
            // record the type name for body resolution only via
            // the parameter descriptor override below.
            param.type.name = e.lambdaParams[k].first;
            method.params.push_back(param);
            scan.declared.insert(param.name);
        }
        if (e.lambdaBlock) {
            bodyStmts = e.lambdaBlock->stmts;
            scanStmt(e.lambdaBlock, scan);
        } else if (e.lambdaExpr) {
            auto stmt = makeTNode<TJStmt>();
            stmt->kind = sig.ret == "V" ? TJStmtKind::ExprStmt
                                        : TJStmtKind::Return;
            stmt->expr = e.lambdaExpr;
            bodyStmts = {stmt};
            scanExpr(e.lambdaExpr, scan);
        }
    } else {
        // Method reference: Class::method, expr::method,
        // Class::new. Desugar to a SAM body calling the target
        // with the SAM parameters.
        for (size_t k = 0; k < sig.params.size(); k++) {
            TJParam param;
            param.name = "arg$" + std::to_string(k);
            method.params.push_back(param);
            scan.declared.insert(param.name);
        }
        std::string refName = e.name;
        size_t sep = refName.rfind("::");
        std::string targetName =
            sep == std::string::npos ? refName
                                     : refName.substr(sep + 2);
        std::vector<TJExprPtr> callArgs;
        for (size_t k = 0; k < sig.params.size(); k++)
            callArgs.push_back(
                synthIdent("arg$" + std::to_string(k)));
        TJExprPtr call;
        if (targetName == "new") {
            std::vector<std::string> segments;
            if (!flattenChain(e.object, segments))
                fail("method-ref", "constructor reference qualifier");
            std::string dotted;
            for (size_t k = 0; k < segments.size(); k++) {
                if (k) dotted += ".";
                dotted += segments[k];
            }
            auto created = makeTNode<TJExpr>();
            // Array constructor reference (String[]::new): the
            // parser rides the dims in the name ("[]::new");
            // desugar to new String[arg$0], not a String ctor.
            int dims = 0;
            if (sep != std::string::npos)
                for (size_t k = 0; k + 1 < sep; k++)
                    if (refName.compare(k, 2, "[]") == 0) dims++;
            if (dims > 0) {
                created->kind = TJExprKind::NewArray;
                created->type.name = dotted;
                created->type.arrayDims = dims;
                created->arraySizes.push_back(
                    callArgs.empty() ? synthIdent("arg$0")
                                     : callArgs[0]);
                for (int k = 1; k < dims; k++)
                    created->arraySizes.push_back(nullptr);
            } else {
                created->kind = TJExprKind::New;
                created->type.name = dotted;
                created->args = callArgs;
            }
            call = created;
        } else {
            auto callee = makeTNode<TJExpr>();
            callee->kind = TJExprKind::Field;
            callee->object = e.object;
            callee->name = targetName;
            call = makeTNode<TJExpr>();
            call->kind = TJExprKind::Call;
            call->object = callee;
            call->args = callArgs;
        }
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = sig.ret == "V" ? TJStmtKind::ExprStmt
                                    : TJStmtKind::Return;
        stmt->expr = call;
        bodyStmts = {stmt};
        scanExpr(e.object, scan);
    }
    CaptureInfo capture = analyzeCaptures(scan, {}, {}, true);

    // Build the class by hand: the SAM method descriptor is the
    // erased interface descriptor, not derived from source types.
    ClassBuildSpec spec;
    spec.binary = nextAnonBinary();
    spec.superBinary = "java/lang/Object";
    spec.interfaces = {binary};
    spec.accessFlags = 0x0001 | 0x0010 | 0x1000;
    spec.captures = capture.captures;
    spec.strict = true;
    if (capture.outer) spec.outerBinary = ctx.ownerBinary;
    // Member with synthetic parameter types spelled as descriptors
    // through #cls-free names is not possible, so lower the SAM
    // body directly and assemble the class here.
    DexClass cls;
    cls.binaryName = spec.binary;
    cls.superName = "java/lang/Object";
    cls.interfaces = {binary};
    cls.accessFlags = spec.accessFlags;
    std::vector<std::string> prefixDescs;
    std::vector<std::pair<std::string, std::string>> prefixParams;
    std::vector<TJStmtPtr> captureAssigns;
    if (capture.outer) {
        prefixDescs.push_back(classDesc(ctx.ownerBinary));
        prefixParams.push_back({"this$0", prefixDescs.back()});
        captureAssigns.push_back(
            synthFieldAssign("this$0", synthIdent("this$0")));
        DexField field;
        field.name = "this$0";
        field.type = prefixDescs.back();
        field.accessFlags = 0x0010 | 0x1000;
        cls.fields.push_back(field);
    }
    for (const auto& kv : capture.captures) {
        prefixDescs.push_back(kv.second);
        prefixParams.push_back({"val$" + kv.first, kv.second});
        captureAssigns.push_back(synthFieldAssign(
            "val$" + kv.first, synthIdent("val$" + kv.first)));
        DexField field;
        field.name = "val$" + kv.first;
        field.type = kv.second;
        field.accessFlags = 0x0002 | 0x0010 | 0x1000;
        cls.fields.push_back(field);
    }
    std::string ctorDesc = "(";
    for (const std::string& pd : prefixDescs) ctorDesc += pd;
    ctorDesc += ")V";
    {
        TjClassModel model;
        model.binaryName = spec.binary;
        model.superBinary = "java/lang/Object";
        model.interfaces = {binary};
        for (const DexField& f : cls.fields) {
            TjPeerMember member;
            member.name = f.name;
            member.descriptor = f.type;
            member.accessFlags = f.accessFlags;
            member.isField = true;
            model.members.push_back(member);
        }
        TjPeerMember ctor;
        ctor.name = "<init>";
        ctor.descriptor = ctorDesc;
        ctor.accessFlags = 0x0001;
        model.members.push_back(ctor);
        TjPeerMember samMember;
        samMember.name = sam.name;
        samMember.descriptor = sam.descriptor;
        samMember.accessFlags = 0x0001;
        model.members.push_back(samMember);
        putPeer(spec.binary, model);
    }
    TjLeafContext sub = ctx;
    sub.nestRoot = nestRootBinary();
    sub.ownerBinary = spec.binary;
    sub.ownerIsProxy = false;
    sub.receiverDesc = "";
    sub.captures = capture.captures;
    sharePeersWith(sub);
    sub.anonSeed = spec.binary;
    if (capture.outer) {
        sub.outerBinary = ctx.ownerBinary;
        sub.outerChain = {ctx.ownerBinary};
        for (const std::string& b : ctx.outerChain)
            sub.outerChain.push_back(b);
        sub.outerTFields = (ctx.tFields && !ctx.tFields->empty()) ? ctx.tFields
                                                 : ctx.outerTFields;
        sub.outerTFieldStatic = (ctx.tFields && !ctx.tFields->empty())
                                    ? ctx.tFieldStatic
                                    : ctx.outerTFieldStatic;
    } else {
        sub.outerBinary = "";
        sub.outerChain.clear();
        // Static context: outer peer statics (const fields)
        // remain visible unqualified / through #name.
        if (sub.staticFallbackBinary.empty())
            sub.staticFallbackBinary = ctx.ownerBinary;
    }
    sub.tFields = nullptr;
    sub.tFieldStatic = nullptr;
    // Constructor.
    {
        TjLeafContext ctorCtx = sub;
        ctorCtx.methodName = "<init>";
        ctorCtx.isStatic = false;
        ctorCtx.isConstructor = true;
        ctorCtx.returnDesc = "V";
        ctorCtx.accessOverride = 0x0001;
        ctorCtx.params = prefixParams;
        ctorCtx.initStmts = captureAssigns;
        TjResult result = lowerSubBody({}, ctorCtx);
        if (!result.ok) fail(result.category, result.detail);
        cls.methods.push_back(result.method);
    }
    // SAM method body. Explicit lambda parameter types, when
    // written, refine the parameter descriptors for body
    // resolution (the method descriptor stays the SAM erasure;
    // a narrower parameter type would need a bridge, which the
    // common cases -- View, String -- do not).
    {
        TjLeafContext bodyCtx = sub;
        bodyCtx.methodName = sam.name;
        bodyCtx.isStatic = false;
        bodyCtx.returnDesc = sig.ret;
        bodyCtx.accessOverride = 0x0001;
        bodyCtx.lambdaThisOuter = capture.outer;
        bodyCtx.params.clear();
        std::string narrowedParamDesc;
        for (size_t k = 0; k < method.params.size(); k++) {
            std::string pd = sig.params[k];
            if (e.kind == TJExprKind::Lambda &&
                !e.lambdaParams[k].first.empty()) {
                TJTypeRef type;
                type.name = e.lambdaParams[k].first;
                std::string err;
                std::string explicitDesc = javaTypeDescriptor(
                    type, ctx.imports, *ctx.table, *ctx.tClassBinary,
                    err, ctx.nestedTypesOrEmpty());
                if (!explicitDesc.empty() &&
                    isSubtypeDesc(explicitDesc, pd))
                    pd = explicitDesc;
            }
            // Inferred parameter type (generic Signature): the
            // body resolves against the narrower type; a bridge
            // method with the SAM erasure descriptor check-casts
            // and delegates (javac shape), so the ART verifier
            // sees matching register types.
            int bridgeInsWords = 1;
            for (const std::string& sp : sig.params)
                bridgeInsWords += descWords(sp);
            if (k == 0 && !v.lambdaParamDesc.empty() &&
                v.lambdaParamDesc != pd && bridgeInsWords <= 5 &&
                isSubtypeDesc(v.lambdaParamDesc, pd)) {
                pd = v.lambdaParamDesc;
                narrowedParamDesc = pd;
            }
            bodyCtx.params.push_back({method.params[k].name, pd});
        }
        TjResult result = lowerSubBody(bodyStmts, bodyCtx);
        if (!result.ok) fail(result.category, result.detail);
        DexMethod samMethod = result.method;
        if (narrowedParamDesc.empty()) {
            samMethod.descriptor = sam.descriptor;
            cls.methods.push_back(samMethod);
        } else {
            std::string narrowedDesc = "(" + narrowedParamDesc;
            for (size_t k = 1; k < sig.params.size(); k++)
                narrowedDesc += sig.params[k];
            narrowedDesc += ")" + sig.ret;
            samMethod.descriptor = narrowedDesc;
            cls.methods.push_back(samMethod);
            // Bridge: check-cast the erased first parameter,
            // invoke the narrowed method, return its result.
            // Registers: v0 result scratch, ins at the tail
            // (this, arg0, rest...).
            int insWords = 1;
            for (const std::string& pd : sig.params)
                insWords += descWords(pd);
            int retWords = sig.ret == "V" ? 0 : descWords(sig.ret);
            DexMethod bridge;
            bridge.name = sam.name;
            bridge.descriptor = sam.descriptor;
            bridge.accessFlags = 0x0001 | 0x0040 | 0x1000;
            bridge.registersSize =
                static_cast<uint16_t>(insWords + retWords);
            bridge.insSize = static_cast<uint16_t>(insWords);
            bridge.outsSize = static_cast<uint16_t>(insWords);
            int arg0Reg = retWords + 1;
            bridge.code.push_back(
                static_cast<uint16_t>(0x1f | (arg0Reg << 8)));
            DexRefFixup castFixup;
            castFixup.kind = DexRefFixup::Kind::Type;
            castFixup.codeUnitOffset =
                static_cast<uint32_t>(bridge.code.size());
            castFixup.descriptor = narrowedParamDesc;
            bridge.fixups.push_back(castFixup);
            bridge.code.push_back(0);
            bridge.code.push_back(static_cast<uint16_t>(
                0x6e | (insWords << 12) |
                (insWords == 5 ? ((retWords + 4) << 8) : 0)));
            DexRefFixup invokeFixup;
            invokeFixup.kind = DexRefFixup::Kind::Method;
            invokeFixup.codeUnitOffset =
                static_cast<uint32_t>(bridge.code.size());
            invokeFixup.owner = classDesc(spec.binary);
            invokeFixup.name = sam.name;
            invokeFixup.descriptor = narrowedDesc;
            bridge.fixups.push_back(invokeFixup);
            bridge.code.push_back(0);
            uint16_t regs = 0;
            for (int i = 0; i < insWords && i < 4; i++)
                regs |= static_cast<uint16_t>(
                    (retWords + i) << (4 * i));
            bridge.code.push_back(regs);
            if (sig.ret != "V") {
                uint8_t mr = isWideDesc(sig.ret) ? 0x0b
                             : isRefDesc(sig.ret) ? 0x0c
                                                  : 0x0a;
                bridge.code.push_back(mr);  // move-result v0
                uint8_t retOp = isWideDesc(sig.ret) ? 0x10
                                : isRefDesc(sig.ret) ? 0x11
                                                     : 0x0f;
                bridge.code.push_back(retOp);  // return v0
            } else {
                bridge.code.push_back(0x000e);  // return-void
            }
            cls.methods.push_back(bridge);
        }
    }
    generatedClasses.push_back(cls);
    registerGeneratedModel(cls);
    lambdaClasses++;

    Value object = makeValue(to);
    unit(static_cast<uint16_t>(0x22 | (object.reg << 8)));
    fixup(DexRefFixup::Kind::Type, "", "", classDesc(spec.binary));
    std::vector<Value> ctorArgs;
    if (capture.outer) {
        Value outer;
        outer.reg = thisReg;
        outer.desc = classDesc(ctx.ownerBinary);
        ctorArgs.push_back(outer);
    }
    for (const auto& kv : capture.captures)
        ctorArgs.push_back(captureValue(kv.first, kv.second));
    MemberInfo ctor;
    ctor.owner = spec.binary;
    ctor.name = "<init>";
    ctor.descriptor = ctorDesc;
    ctor.access = 0x0001;
    emitInvoke(ctor, object.reg, classDesc(spec.binary), ctorArgs,
               false, 0x70);
    return object.reg;
}

TjClassResult Compiler::generateNested(
    const TJMemberDecl& decl, const std::string& binary,
    bool outerInstance, const TjLeafContext& enclosing,
    const std::map<std::string, std::string>& captures) {
    TjClassResult result;
    if (decl.nestedKind == "record") {
        result.category = "record";
        result.detail = "record nested type " + decl.name +
                        " is not generated yet";
        return result;
    }
    for (const auto& body : decl.enumConstantBodies)
        if (!body.empty()) {
            result.category = "enum-constant-body";
            result.detail = "enum " + decl.name +
                            " has constant-specific class bodies";
            return result;
    }
    ClassBuildSpec spec;
    spec.binary = binary;
    spec.simpleName = decl.name;
    spec.members = &decl.nestedMembers;
    spec.strict = false;
    spec.accounting = &result;
    spec.enclosing = &enclosing;
    spec.accessFlags =
        accessOfModifiers(decl.modifiers, 0) & ~0x0008u;
    spec.isInterface = decl.nestedKind == "interface" ||
                       decl.nestedKind == "@interface";
    try {
        spec.genericTypes = erasureTypes(decl, enclosing);
    } catch (const Fail& f) {
        result.category = f.category;
        result.detail = f.detail;
        return result;
    }
    spec.isEnum = decl.nestedKind == "enum";
    if (decl.nestedKind == "@interface")
        spec.accessFlags |= 0x2000;
    try {
        if (spec.isEnum) {
            spec.superBinary = "java/lang/Enum";
            spec.enumConstants = decl.enumConstants;
            spec.enumConstantArgs = decl.enumConstantArgs;
        } else if (!decl.extendsType.empty()) {
            TJTypeRef type;
            type.name = decl.extendsType;
            std::string desc = typeDescIn(enclosing, type);
            spec.superBinary = binaryOfDesc(desc);
            if (spec.superBinary.empty())
                fail("unresolved-type",
                     "nested supertype " + decl.extendsType);
            if (spec.isInterface) {
                // Interface extends: supertypes are interfaces.
                spec.interfaces.push_back(spec.superBinary);
                spec.superBinary = "java/lang/Object";
            }
        }
        for (const std::string& ifaceName : decl.implementsTypes) {
            TJTypeRef type;
            type.name = ifaceName;
            std::string desc = typeDescIn(enclosing, type);
            std::string iface = binaryOfDesc(desc);
            if (iface.empty())
                fail("unresolved-type",
                     "nested interface " + ifaceName);
            spec.interfaces.push_back(iface);
        }
        if (decl.nestedKind == "@interface")
            spec.interfaces.push_back(
                "java/lang/annotation/Annotation");
    } catch (const Fail& f) {
        result.category = f.category;
        result.detail = f.detail;
        return result;
    }
    if (outerInstance) spec.outerBinary = enclosing.ownerBinary;
    spec.captures = captures;
    size_t generatedBefore = generatedClasses.size();
    size_t accessorsBefore = accessorRequests.size();
    std::map<std::string, int> sitesBefore = nestAccessSites;
    int anonBefore = anonClasses;
    int lambdaBefore = lambdaClasses;
    try {
        result.cls = buildClassMembers(spec);
    } catch (const Fail& f) {
        result.category = f.category;
        result.detail = f.detail;
        generatedClasses.resize(generatedBefore);
        accessorRequests.resize(accessorsBefore);
        nestAccessSites = sitesBefore;
        anonClasses = anonBefore;
        lambdaClasses = lambdaBefore;
        return result;
    }
    result.ok = true;
    result.anonClasses = anonClasses - anonBefore;
    result.lambdaClasses = lambdaClasses - lambdaBefore;
    for (size_t k = generatedBefore; k < generatedClasses.size();
         k++)
        result.generatedClasses.push_back(generatedClasses[k]);
    generatedClasses.resize(generatedBefore);
    for (size_t k = accessorsBefore; k < accessorRequests.size();
         k++)
        result.accessors.push_back(accessorRequests[k]);
    accessorRequests.resize(accessorsBefore);
    for (const auto& kv : nestAccessSites) {
        int delta = kv.second - sitesBefore[kv.first];
        if (delta > 0) result.nestAccess[kv.first] = delta;
    }
    nestAccessSites = sitesBefore;
    anonClasses = anonBefore;
    lambdaClasses = lambdaBefore;
    return result;
}

TjResult runBody(const std::vector<TJStmtPtr>& stmts,
                 const TjLeafContext& ctx) {
    TjResult result;
    try {
        if (!ctx.table) fail("internal", "no binding table");
        auto memo = std::make_shared<TjBodyMemo>();
        Compiler probe(ctx, memo);
        probe.setup(180);
        bool completes = probe.compileBody(stmts);
        (void)probe.finish(completes);
        Compiler compiler(ctx, memo);
        compiler.setup(probe.maxTemp);
        completes = compiler.compileBody(stmts);
        result.method = compiler.finish(completes);
        result.generatedClasses = compiler.generatedClasses;
        result.anonClasses = compiler.anonClasses;
        result.lambdaClasses = compiler.lambdaClasses;
        result.accessors = compiler.accessorRequests;
        result.nestAccess = compiler.nestAccessSites;
        result.ok = true;
    } catch (const Fail& f) {
        result.ok = false;
        result.category = f.category;
        result.detail = f.detail;
        result.generatedClasses.clear();
        result.anonClasses = 0;
        result.lambdaClasses = 0;
    }
    return result;
}
TjResult runLeaf(const std::vector<TJStmtPtr>& stmts,
                 const TjLeafContext& ctx) {
    return runBody(stmts, ctx);
}

}  // namespace

TjResult lowerSingleLineLeaf(const std::vector<TJStmtPtr>& stmts,
                             const TjLeafContext& ctx) {
    // A sole expression statement in a value-returning leaf is the
    // return value (`code (byte)#this` in JVM_基本类型).
    if (ctx.returnDesc != "V" && stmts.size() == 1 && stmts[0] &&
        stmts[0]->kind == TJStmtKind::ExprStmt && stmts[0]->expr) {
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Return;
        stmt->expr = stmts[0]->expr;
        return runLeaf({stmt}, ctx);
    }
    return runLeaf(stmts, ctx);
}

TjResult lowerJavaBody(const std::vector<TJStmtPtr>& stmts,
                       const TjLeafContext& ctx) {
    return runBody(stmts, ctx);
}

TjClassResult lowerNestedClass(const TJMemberDecl& decl,
                               const TjLeafContext& ctx,
                               const std::string& binaryName,
                               bool outerInstance) {
    Compiler compiler(ctx);
    TjClassResult result =
        compiler.generateNested(decl, binaryName, outerInstance, ctx);
    // generateNested collects generated classes into the result;
    // anything left in the compiler collection belongs to it too.
    for (const DexClass& cls : compiler.generatedClasses)
        result.generatedClasses.push_back(cls);
    result.anonClasses += compiler.anonClasses;
    result.lambdaClasses += compiler.lambdaClasses;
    return result;
}

TjClassResult lowerClassMembers(
    const std::vector<TJMemberDecl>& members,
    const TjLeafContext& ctx, const std::string& binaryName,
    const std::string& superBinary,
    const std::vector<std::string>& interfaces,
    uint32_t accessFlags, bool peerDefaultCtor) {
    Compiler compiler(ctx);
    Compiler::ClassBuildSpec spec;
    spec.binary = binaryName;
    spec.superBinary = superBinary;
    spec.interfaces = interfaces;
    spec.accessFlags = accessFlags;
    spec.members = &members;
    spec.strict = false;
    spec.peerDefaultCtor = peerDefaultCtor;
    TjClassResult result;
    spec.accounting = &result;
    spec.enclosing = &ctx;
    try {
        result.cls = compiler.buildClassMembers(spec);
        result.ok = true;
    } catch (const Fail& f) {
        result.category = f.category;
        result.detail = f.detail;
    }
    result.generatedClasses = compiler.generatedClasses;
    result.anonClasses = compiler.anonClasses;
    result.lambdaClasses = compiler.lambdaClasses;
    result.accessors = compiler.accessorRequests;
    result.nestAccess = compiler.nestAccessSites;
    return result;
}

TjResult lowerSingleCodeExpr(const TJExprPtr& expr,
                             const TjLeafContext& ctx) {
    auto stmt = makeTNode<TJStmt>();
    stmt->kind = ctx.returnDesc == "V" ? TJStmtKind::ExprStmt
                                       : TJStmtKind::Return;
    stmt->expr = expr;
    return runLeaf({stmt}, ctx);
}

}  // namespace aster::dex
