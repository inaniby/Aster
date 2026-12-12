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
        for (const auto& cls : table.classes()) {
            const std::string& bn = cls.binaryName;
            if (!outer.empty() &&
                bn.rfind(outer + "$" + name, 0) == 0 &&
                bn.size() == outer.size() + 1 + name.size())
                candidates.insert(bn);
            if (bn.rfind(pkgBinary + "/" + name, 0) == 0 &&
                bn.size() == pkgBinary.size() + 1 + name.size())
                candidates.insert(bn);
        }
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
    std::string& err) {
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
        base = classDesc(it->second);
    } else if (name == "?") {
        // Wildcard: erasure is the bound, or Object.
        if (!type.genericArgs.empty() && type.wildcardBound == "extends")
            return javaTypeDescriptor(type.genericArgs[0], imports, table,
                                      tClassBinary, err);
        base = "Ljava/lang/Object;";
    } else {
        auto it = primDescs().find(name);
        if (it != primDescs().end()) {
            base = it->second;
        } else {
            auto tit = tClassBinary.find(name);
            if (tit != tClassBinary.end()) {
                base = classDesc(tit->second);
            } else {
                std::string binary =
                    resolveJavaBinary(name, imports, table, err);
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
struct MemberInfo {
    std::string owner;  // declaring class binary
    std::string name;
    std::string descriptor;
    uint32_t access = 0x0001;
    bool isStatic = false;
    bool isField = false;
    bool isVarargs = false;  // ACC_VARARGS (0x0080)
};
struct ClassView {
    bool found = false;
    std::string superBinary;
    std::vector<std::string> interfaces;
    bool isInterface = false;
    uint32_t access = 0;
    std::vector<MemberInfo> members;
};

struct Compiler {
    const TjLeafContext& ctx;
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

    explicit Compiler(const TjLeafContext& c) : ctx(c) {}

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
    ClassView viewOf(const std::string& binary) const {
        ClassView v;
        const binding::ClassFile* cf = ctx.table->findClass(binary);
        if (cf) {
            v.found = true;
            v.superBinary = cf->superName;
            v.interfaces = cf->interfaces;
            v.access = cf->accessFlags;
            v.isInterface = (cf->accessFlags & 0x0200) != 0;
            for (const binding::ClassField& f : cf->fields)
                v.members.push_back({binary, f.name, f.descriptor,
                                     f.accessFlags,
                                     (f.accessFlags & 0x0008) != 0, true});
            for (const binding::ClassMethod& m : cf->methods)
                v.members.push_back({binary, m.name, m.descriptor,
                                     m.accessFlags,
                                     (m.accessFlags & 0x0008) != 0, false,
                                     (m.accessFlags & 0x0080) != 0});
        }
        auto pit = ctx.peers.find(binary);
        if (pit != ctx.peers.end()) {
            // Peer model merges over the table class: a proxy owner
            // shares its Java target's binary name, and both member
            // sets are visible (Java members + .t members).
            v.found = true;
            if (v.superBinary.empty())
                v.superBinary = pit->second.superBinary.empty()
                                    ? "java/lang/Object"
                                    : pit->second.superBinary;
            if (binary == "java/lang/Object") v.superBinary = "";
            for (const std::string& i : pit->second.interfaces)
                if (std::find(v.interfaces.begin(), v.interfaces.end(),
                              i) == v.interfaces.end())
                    v.interfaces.push_back(i);
            if (pit->second.isInterface) v.isInterface = true;
            for (const TjPeerMember& m : pit->second.members)
                v.members.push_back({binary, m.name, m.descriptor,
                                     m.accessFlags, m.isStatic, m.isField,
                                     (m.accessFlags & 0x0080) != 0});
        }
        return v;
    }
    // All ancestors (superclass chain + interfaces, transitively),
    // starting with binary itself. Cycle-safe.
    std::vector<std::string> hierarchy(const std::string& binary) const {
        std::vector<std::string> out;
        std::set<std::string> seen;
        std::vector<std::string> work{binary};
        while (!work.empty()) {
            std::string cur = work.back();
            work.pop_back();
            if (cur.empty() || !seen.insert(cur).second) continue;
            out.push_back(cur);
            ClassView v = viewOf(cur);
            if (!v.found) continue;
            if (!v.superBinary.empty()) work.push_back(v.superBinary);
            for (const std::string& i : v.interfaces) work.push_back(i);
        }
        return out;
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
        for (const std::string& anc : hierarchy(sb))
            if (anc == pb) return true;
        return false;
    }
    // Members named `name` visible on binary (own + inherited),
    // nearest declaration first; overrides shadow by descriptor.
    std::vector<MemberInfo> lookupMembers(const std::string& binary,
                                          const std::string& name,
                                          bool wantField) const {
        std::vector<MemberInfo> out;
        std::set<std::string> seenDesc;
        // Superclass chain first (nearest wins), then interfaces.
        std::vector<std::string> chain;
        std::set<std::string> chainSeen;
        std::string cur = binary;
        while (!cur.empty() && chainSeen.insert(cur).second) {
            chain.push_back(cur);
            ClassView v = viewOf(cur);
            if (!v.found) break;
            cur = v.superBinary;
        }
        std::vector<std::string> ifaces;
        for (const std::string& c : chain) {
            ClassView v = viewOf(c);
            for (const std::string& i : v.interfaces) ifaces.push_back(i);
        }
        std::vector<std::string> order = chain;
        for (const std::string& i : ifaces)
            for (const std::string& anc : hierarchy(i))
                if (std::find(order.begin(), order.end(), anc) ==
                    order.end())
                    order.push_back(anc);
        for (const std::string& c : order) {
            ClassView v = viewOf(c);
            for (const MemberInfo& m : v.members) {
                if (m.name != name || m.isField != wantField) continue;
                // Override shadowing: same name+parameters, nearest
                // declaration wins even when the return type is
                // covariant (getView(): View vs TextView).
                std::string key = m.descriptor;
                if (!wantField) {
                    size_t close = key.rfind(')');
                    if (close != std::string::npos)
                        key = key.substr(0, close + 1);
                }
                if (!seenDesc.insert(key).second) continue;
                out.push_back(m);
            }
        }
        return out;
    }

    // -- values -----------------------------------------------------
    struct Value {
        int reg = -1;
        std::string desc;        // "" when classRef pending
        std::string classRef;    // binary name of a type used as value
        bool isNull = false;
    };
    Value makeValue(const std::string& desc) {
        Value v;
        v.desc = desc;
        v.reg = allocFor(desc);
        return v;
    }
    // Conversion cost from -> to, -1 when impossible. Lower is better.
    int conversionCost(const Value& v, const std::string& to) const {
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
            return -1;
        }
        return -1;
    }
    // Convert value to target descriptor; returns a register holding
    // the converted value (may be the same register).
    int convert(const Value& v, const std::string& to,
                const std::string& what, bool allowDowncast = false) {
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
            fail("conversion", "cannot convert " + v.desc + " to " + to +
                                   " (" + what + ")");
        }
        if (isRefDesc(v.desc) && isRefDesc(to)) return v.reg;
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
    std::string resolveTypeName(const std::string& name) {
        auto tit = ctx.tClassBinary.find(name);
        if (tit != ctx.tClassBinary.end()) return tit->second;
        std::string err;
        std::string binary =
            resolveJavaBinary(name, ctx.imports, *ctx.table, err);
        if (binary.empty()) fail("unresolved-type", err);
        return binary;
    }
    std::string typeDescOf(const TJTypeRef& type) {
        std::string err;
        std::string desc = javaTypeDescriptor(type, ctx.imports,
                                              *ctx.table,
                                              ctx.tClassBinary, err);
        if (desc.empty()) fail("unresolved-type", err);
        return desc;
    }
    bool tryResolveTypeName(const std::string& name, std::string& binary) {
        auto tit = ctx.tClassBinary.find(name);
        if (tit != ctx.tClassBinary.end()) {
            binary = tit->second;
            return true;
        }
        std::string err;
        binary = resolveJavaBinary(name, ctx.imports, *ctx.table, err);
        return !binary.empty();
    }

    // -- member invocation -------------------------------------------
    // Choose the best overload among candidates for argument values.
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
            if (bestCost < 0 || cost < bestCost) {
                bestCost = cost;
                best = &cand;
                ambiguous = false;
                usedVarargs = varargs &&
                              !(args.size() == sig.params.size() &&
                                conversionCost(args.back(),
                                               sig.params.back()) >= 0);
            } else if (cost == bestCost && best &&
                       cand.descriptor != best->descriptor) {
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
    // Emit an invoke of `member` on receiver value (reg -1 = static)
    // with already-compiled argument values; returns result value
    // (desc V with reg -1 for void).
    Value emitInvoke(const MemberInfo& member, int receiverReg,
                     const std::string& receiverDesc,
                     const std::vector<Value>& args, bool usedVarargs,
                     uint8_t forceOp = 0) {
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
        for (size_t i = 0; i < fixed && i < args.size(); i++) {
            int convertedReg = convert(args[i], sig.params[i],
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
                ClassView ownerView = viewOf(member.owner);
                op = ownerView.isInterface ? 0x72 : 0x6e;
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
        Value v = makeValue(field.descriptor);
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
                fail("lambda", "lambda expression (P7d desugaring)");
            case TJExprKind::MethodRef:
                fail("method-ref", "method reference (P7d desugaring)");
        }
        fail("unsupported-shape", "expression form");
    }
    std::string superBinary() {
        ClassView v = viewOf(ctx.ownerBinary);
        return v.superBinary.empty() ? "java/lang/Object" : v.superBinary;
    }
    Value thisValue() {
        if (ctx.isStatic && !ctx.ownerIsProxy)
            fail("this-in-static", "#this/this in a static leaf");
        Value v;
        v.reg = thisReg;
        v.desc = thisDesc;
        return v;
    }
    Value identValue(const std::string& name) {
        auto lit = locals.find(name);
        if (lit != locals.end()) {
            Value v;
            v.reg = lit->second.reg;
            v.desc = lit->second.desc;
            return v;
        }
        // Field of this / static field of owner.
        std::vector<MemberInfo> fields =
            lookupMembers(ctx.ownerBinary, name, true);
        for (const MemberInfo& f : fields) {
            if (f.isStatic) return emitFieldRead(f, -1);
            if (!ctx.isStatic || ctx.ownerIsProxy)
                return emitFieldRead(f, thisReg);
        }
        // .t field through accessor.
        auto tf = ctx.tFields.find(name);
        if (tf != ctx.tFields.end()) return tFieldRead(name, tf->second);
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
             lookupMembers(ctx.ownerBinary, name, true)) {
            if (f.isStatic) return emitFieldRead(f, -1);
            if (!ctx.isStatic || ctx.ownerIsProxy)
                return emitFieldRead(f, thisReg);
        }
        std::string getter = "nativeGet" + name;
        for (const MemberInfo& m :
             lookupMembers(ctx.ownerBinary, getter, false)) {
            if (m.isStatic)
                return emitInvoke(m, -1, "", {}, false);
            return emitInvoke(m, thisReg, thisDesc, {}, false);
        }
        (void)desc;
        fail("t-field", ".t field " + name +
                            " has no peer field/accessor in this leaf");
    }
    Value refValue(const TJExpr& e) {
        switch (e.refKind) {
            case TJRefKind::This: return thisValue();
            case TJRefKind::Name: {
                // #参数 or #字段.
                auto lit = locals.find(e.refText);
                if (lit != locals.end() && lit->second.isParam) {
                    Value v;
                    v.reg = lit->second.reg;
                    v.desc = lit->second.desc;
                    return v;
                }
                auto tf = ctx.tFields.find(e.refText);
                if (tf != ctx.tFields.end())
                    return tFieldRead(e.refText, tf->second);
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
                auto it = ctx.tClassBinary.find(inner);
                if (it == ctx.tClassBinary.end())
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
                    auto cit = ctx.tClassBinary.find(segments[0]);
                    if (cit != ctx.tClassBinary.end()) {
                        for (const MemberInfo& f : lookupMembers(
                                 cit->second, segments[1], true))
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
                     lookupMembers(ctx.ownerBinary, name, false)) {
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
        // Class-name head: android.graphics.Color.RED, Color.RED,
        // Outer.Inner.CONST -- longest class prefix wins.
        std::vector<std::string> segments;
        TJExprPtr self = std::make_shared<TJExpr>(e);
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
                    if (viewOf(nested).found) cur = nested;
                    else { ok = false; break; }
                }
                if (!ok) continue;
                std::string fieldName = segments.back();
                std::vector<MemberInfo> fields =
                    lookupMembers(cur, fieldName, true);
                for (const MemberInfo& f : fields)
                    if (f.isStatic) return emitFieldRead(f, -1);
                fail("unresolved-field",
                     "no static field " + fieldName + " on " + cur);
            }
        }
        Value object = expr(e.object);
        if (!object.classRef.empty()) {
            if (e.name == "class") {
                Value v = makeValue("Ljava/lang/Class;");
                constClass(v.reg, classDesc(object.classRef));
                return v;
            }
            std::vector<MemberInfo> fields =
                lookupMembers(object.classRef, e.name, true);
            for (const MemberInfo& f : fields)
                if (f.isStatic) return emitFieldRead(f, -1);
            std::string nested = object.classRef + "$" + e.name;
            if (viewOf(nested).found) {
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
            lookupMembers(objectBinary, e.name, true);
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
                lookupMembers(ctx.ownerBinary, name, false);
            if (candidates.empty())
                fail("unresolved-method",
                     "no method " + name + " on owner " +
                         ctx.ownerBinary);
            bool varargs = false;
            MemberInfo member = pickOverload(
                candidates, args, name + " on " + ctx.ownerBinary, true,
                varargs);
            if (member.isStatic)
                return emitInvoke(member, -1, "", args, varargs);
            if (ctx.isStatic && !ctx.ownerIsProxy)
                fail("this-in-static",
                     "instance method " + name + " from static leaf");
            return emitInvoke(member, thisReg, thisDesc, args, varargs);
        }
        if (e.object->kind == TJExprKind::Ref &&
            e.object->refKind == TJRefKind::Name) {
            // #方法名(args): .t method of the owner class.
            std::string name = e.object->refText;
            std::vector<Value> args = compileArgs(e.args);
            std::vector<MemberInfo> candidates =
                lookupMembers(ctx.ownerBinary, name, false);
            if (candidates.empty())
                fail("unresolved-method",
                     "no method #" + name + " on owner " +
                         ctx.ownerBinary);
            bool varargs = false;
            MemberInfo member = pickOverload(
                candidates, args, "#" + name + " on " + ctx.ownerBinary,
                true, varargs);
            if (member.isStatic)
                return emitInvoke(member, -1, "", args, varargs);
            if (ctx.isStatic && !ctx.ownerIsProxy)
                fail("this-in-static",
                     "instance method #" + name + " from static leaf");
            return emitInvoke(member, thisReg, thisDesc, args, varargs);
        }
        if (e.object->kind == TJExprKind::Ref &&
            e.object->refKind == TJRefKind::Mem) {
            // #mem<类.方法>(args): .t method on the peer class.
            std::vector<std::string> segments;
            if (!flattenChain(e.object->refInner, segments) ||
                segments.size() != 2)
                fail("hash-ref", "#mem call form " + e.object->refText);
            auto cit = ctx.tClassBinary.find(segments[0]);
            if (cit == ctx.tClassBinary.end())
                fail("unresolved-type",
                     "#mem owner " + segments[0]);
            std::vector<Value> args = compileArgs(e.args);
            std::vector<MemberInfo> candidates =
                lookupMembers(cit->second, segments[1], false);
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
                lookupMembers(super, name, false);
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
                    if (viewOf(nested).found) cur = nested;
                    else { ok = false; break; }
                }
                if (!ok) continue;
                std::vector<Value> args = compileArgs(e.args);
                std::vector<MemberInfo> candidates;
                for (const MemberInfo& m :
                     lookupMembers(cur, name, false))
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
        }
        Value object = expr(receiver);
        std::vector<Value> args = compileArgs(e.args);
        if (!object.classRef.empty()) {
            std::vector<MemberInfo> candidates;
            for (const MemberInfo& m :
                 lookupMembers(object.classRef, name, false))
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
            lookupMembers(objectBinary, name, false);
        if (candidates.empty())
            fail("unresolved-method",
                 "no method " + name + " on " + objectBinary);
        bool varargs = false;
        MemberInfo member = pickOverload(
            candidates, args, name + " on " + objectBinary, true,
            varargs);
        if (member.isStatic)
            return emitInvoke(member, -1, "", args, varargs);
        return emitInvoke(member, object.reg, object.desc, args,
                          varargs);
    }
    Value newValue(const TJExpr& e) {
        if (!e.anonMethods.empty() || !e.anonMembers.empty())
            fail("anon-class",
                 "anonymous class body (P7d peer inner class)");
        std::string desc = typeDescOf(e.type);
        std::string binary = binaryOfDesc(desc);
        if (binary.empty())
            fail("unsupported-shape", "new of non-class " + desc);
        Value object = makeValue(desc);
        unit(static_cast<uint16_t>(0x22 | (object.reg << 8)));
        fixup(DexRefFixup::Kind::Type, "", "", desc);
        std::vector<Value> args = compileArgs(e.args);
        std::vector<MemberInfo> candidates;
        for (const MemberInfo& m : lookupMembers(binary, "<init>", false))
            if (m.owner == binary) candidates.push_back(m);
        if (candidates.empty())
            fail("unresolved-method", "no constructor on " + binary);
        bool varargs = false;
        MemberInfo ctor = pickOverload(candidates, args,
                                       binary + " constructor", true,
                                       varargs);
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
                 lookupMembers(ctx.ownerBinary, e->name, true)) {
                Lvalue lv;
                lv.kind = Lvalue::Field;
                lv.field = f;
                lv.desc = f.descriptor;
                lv.objectReg = f.isStatic ? -1 : thisReg;
                return lv;
            }
            auto tf = ctx.tFields.find(e->name);
            if (tf != ctx.tFields.end()) {
                Lvalue lv;
                lv.kind = Lvalue::TField;
                lv.tFieldName = e->name;
                lv.desc = tf->second;
                return lv;
            }
            fail("unresolved-name", "assignment to unresolved " + e->name);
        }
        if (e->kind == TJExprKind::Ref &&
            e->refKind == TJRefKind::Name) {
            auto tf = ctx.tFields.find(e->refText);
            if (tf != ctx.tFields.end()) {
                Lvalue lv;
                lv.kind = Lvalue::TField;
                lv.tFieldName = e->refText;
                lv.desc = tf->second;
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
            Value object = expr(e->object);
            if (!object.classRef.empty()) {
                for (const MemberInfo& f :
                     lookupMembers(object.classRef, e->name, true)) {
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
                lookupMembers(objectBinary, e->name, true);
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
            case Lvalue::TField:
                return tFieldRead(lv.tFieldName, lv.desc);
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
                int convertedReg = convert(value, lv.desc, "assignment");
                emitArrayStore(lv.objectReg, lv.indexReg, convertedReg,
                               lv.desc);
                return;
            }
            case Lvalue::TField: {
                std::string setter = "nativeSet" + lv.tFieldName;
                for (const MemberInfo& m :
                     lookupMembers(ctx.ownerBinary, setter, false)) {
                    if (m.isStatic) {
                        emitInvoke(m, -1, "", {value}, false);
                        return;
                    }
                    emitInvoke(m, thisReg, thisDesc, {value}, false);
                    return;
                }
                fail("t-field", ".t field " + lv.tFieldName +
                                    " has no peer setter in this leaf");
            }
        }
    }
    Value assignValue(const TJExpr& e) {
        Lvalue lv = lvalue(e.lhs);
        if (e.op == "=") {
            Value rhs = expr(e.rhs);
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
        if (op == "+" &&
            (lhs.desc == "Ljava/lang/String;" ||
             rhs.desc == "Ljava/lang/String;")) {
            Value a = stringValue(lhs);
            Value b = stringValue(rhs);
            std::vector<MemberInfo> candidates = lookupMembers(
                "java/lang/String", "concat", false);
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
                constInt(out.reg, op == "==" ? 1 : 0);
                int done = newLabel();
                // if-eq / if-ne need nibble registers (22t).
                int a = alloc(1), b = alloc(1);
                // Stage through scratch when high: use move to low
                // pair v0/v1 directly (scratch, not live here).
                moveReg(0, lhs.reg, lhs.desc);
                moveReg(1, rhs.reg, rhs.desc);
                (void)a; (void)b;
                ifTest(op == "==" ? 0x32 : 0x33, 0, 1, done);
                constInt(out.reg, op == "==" ? 0 : 1);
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
             lookupMembers("java/lang/String", "valueOf", false))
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
                    locals[decl.name] = {reg, desc, false};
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
            case TJStmtKind::Member:
                fail("member-fragment",
                     "class-member fragment (P7d member injection)");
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
            locals[decl.name] = {varReg, varDesc, false};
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
                    lookupMembers(binary, "iterator", false);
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
                    lookupMembers(iterBinary, "hasNext", false);
                if (hasNexts.empty())
                    fail("for-loop", "no hasNext on " + iterBinary);
                bool va2 = false;
                MemberInfo hasNext = pickOverload(
                    hasNexts, {}, "hasNext on " + iterBinary, true, va2);
                Value has = emitInvoke(hasNext, iterReg, iterator.desc,
                                       {}, false);
                ifTestz(0x38, has.reg, done);  // if-eqz
                std::vector<MemberInfo> nexts =
                    lookupMembers(iterBinary, "next", false);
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
        auto ident = std::make_shared<TJExpr>();
        ident->kind = TJExprKind::Ident;
        ident->name = name;
        auto nullLit = std::make_shared<TJExpr>();
        nullLit->kind = TJExprKind::Literal;
        nullLit->literalKind = "null";
        nullLit->literalText = "null";
        auto cond = std::make_shared<TJExpr>();
        cond->kind = TJExprKind::Binary;
        cond->op = "!=";
        cond->lhs = ident;
        cond->rhs = nullLit;
        auto field = std::make_shared<TJExpr>();
        field->kind = TJExprKind::Field;
        field->object = ident;
        field->name = "close";
        auto call = std::make_shared<TJExpr>();
        call->kind = TJExprKind::Call;
        call->object = field;
        auto exprStmt = std::make_shared<TJStmt>();
        exprStmt->kind = TJStmtKind::ExprStmt;
        exprStmt->expr = call;
        auto ifStmt = std::make_shared<TJStmt>();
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
            finallyBlock = std::make_shared<TJStmt>();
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
                for (const std::string& anc : hierarchy(first)) {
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
                locals[catchClause.name] = {varReg, varDesc, false};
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
            isEnum = (viewOf(selectorBinary).access & 0x4000) != 0;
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
            std::vector<MemberInfo> probes = lookupMembers(
                selectorBinary, isString ? "hashCode" : "ordinal",
                false);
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
                std::vector<MemberInfo> fields = lookupMembers(
                    selectorBinary, group.label->name, true);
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
                    lookupMembers("java/lang/String", "equals", false);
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
        bool completes = defaultLabel < 0;
        for (size_t i = 0; i < s->switchCases.size(); i++) {
            markLabel(groupLabels[i]);
            Scope groupScope = saveScope();
            if (stmtList(s->switchCases[i].stmts)) completes = true;
            restoreScope(groupScope);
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
            locals[param.first] = {at, param.second, true};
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
        m.accessFlags = 0x0001 | ((ctx.isStatic || ctx.ownerIsProxy)
                                      ? 0x0008
                                      : 0);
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

TjResult runLeaf(const std::vector<TJStmtPtr>& stmts,
                 const TjLeafContext& ctx) {
    TjResult result;
    try {
        if (!ctx.table) fail("internal", "no binding table");
        Compiler probe(ctx);
        probe.setup(180);
        bool completes = probe.stmtList(stmts);
        (void)probe.finish(completes);
        Compiler compiler(ctx);
        compiler.setup(probe.maxTemp);
        completes = compiler.stmtList(stmts);
        result.method = compiler.finish(completes);
        result.ok = true;
    } catch (const Fail& f) {
        result.ok = false;
        result.category = f.category;
        result.detail = f.detail;
    }
    return result;
}

}  // namespace

TjResult lowerSingleLineLeaf(const std::vector<TJStmtPtr>& stmts,
                             const TjLeafContext& ctx) {
    // A sole expression statement in a value-returning leaf is the
    // return value (`code (byte)#this` in JVM_基本类型).
    if (ctx.returnDesc != "V" && stmts.size() == 1 && stmts[0] &&
        stmts[0]->kind == TJStmtKind::ExprStmt && stmts[0]->expr) {
        auto stmt = std::make_shared<TJStmt>();
        stmt->kind = TJStmtKind::Return;
        stmt->expr = stmts[0]->expr;
        return runLeaf({stmt}, ctx);
    }
    return runLeaf(stmts, ctx);
}

TjResult lowerSingleCodeExpr(const TJExprPtr& expr,
                             const TjLeafContext& ctx) {
    auto stmt = std::make_shared<TJStmt>();
    stmt->kind = ctx.returnDesc == "V" ? TJStmtKind::ExprStmt
                                       : TJStmtKind::Return;
    stmt->expr = expr;
    return runLeaf({stmt}, ctx);
}

}  // namespace aster::dex
