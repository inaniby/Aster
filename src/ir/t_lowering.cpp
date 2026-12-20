// .t lowering implementation — src/ir/t_lowering.cpp
// See t_lowering.h for the contract and the baked-in decisions.
// Per-rule entry points: tLowerProgram (total), tLowerClassToStruct
// (T-01), tLowerConstructor (T-02), tLowerGenericMonomorphize (T-03),
// tLowerEventDeclaration (T-04), tLowerEventBlock (T-05),
// tLowerLayout (T-06), tLowerPropertyAccessors (T-07),
// tLowerInterfaceEquivalent (T-08), tLowerClosureAdapter (T-09,
// declared only, never defined/called), tLowerStringRepresentation
// (T-10). Statement/expression lowering follows T-STATEMENT-SPEC.md
// (S-01..S-15, E-01..E-15), operator dispatch T-OPERATOR-SPEC.md,
// local events T-LOCAL-EVENT-SPEC.md, annotations
// T-ANNOTATION-TABLE.md.

#include "ir/t_lowering.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <deque>
#include <memory>
#include <string_view>
#include <utility>

#include "ir/ir.h" // cnMangleSymbolPart (bilingual symbol shapes, U-01-1)

namespace aster {
namespace {

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

[[noreturn]] void fail(const TNodePos& pos, const std::string& msg) {
    throw Error(loc(pos.line, pos.column, msg));
}

// string_view name (2026-12-19 energy4): the const
// std::string& form built a temporary string from every
// string-literal argument at every call site.
bool hasAnn(const std::vector<TAnnotation>& anns,
            std::string_view name) {
    for (const auto& a : anns)
        if (a.name == name) return true;
    return false;
}
const TAnnotation* findAnn(const std::vector<TAnnotation>& anns,
                           std::string_view name) {
    for (const auto& a : anns)
        if (a.name == name) return &a;
    return nullptr;
}

// Render an annotation argument / constant expression as text for a
// binding record: string contents, dotted name, number, or a compact
// structural rendering. Never evaluates user code.
std::string renderExprText(const TExprPtr& e);
std::string renderTypeName(const TTypeRef& t) {
    std::string out = t.name;
    if (!t.genericArgs.empty()) {
        out += "<";
        for (size_t i = 0; i < t.genericArgs.size(); ++i) {
            if (i) out += ", ";
            out += renderTypeName(t.genericArgs[i]);
        }
        out += ">";
    }
    for (const auto& d : t.arrayDims) {
        out += "[";
        if (d.hasSize && d.size) out += renderExprText(d.size);
        out += "]";
    }
    if (t.nullable) out += "?";
    return out;
}
std::string renderExprText(const TExprPtr& e) {
    if (!e) return "";
    switch (e->kind) {
    case TExprKind::Literal:
        if (e->literalKind == TLiteralKind::String ||
            e->literalKind == TLiteralKind::LongString)
            return e->literalValue;
        return e->literalText;
    case TExprKind::Name: return e->name;
    case TExprKind::Field:
        return renderExprText(e->object) + "." + e->name;
    case TExprKind::TypeName: return renderTypeName(e->type);
    case TExprKind::Table: {
        std::string out = "{";
        for (size_t i = 0; i < e->tableEntries.size(); ++i) {
            if (i) out += ", ";
            if (e->tableEntries[i].isParentLayoutProp) out += "$";
            out += e->tableEntries[i].name + "=" +
                   renderExprText(e->tableEntries[i].value);
        }
        return out + "}";
    }
    case TExprKind::Unary:
        return e->op + renderExprText(e->object);
    case TExprKind::Binary:
        return renderExprText(e->object) + " " + e->op + " " +
               renderExprText(e->rhs);
    case TExprKind::Call: {
        std::string out = renderExprText(e->object) + "(";
        for (size_t i = 0; i < e->args.size(); ++i) {
            if (i) out += ", ";
            if (!e->args[i].isHole) out += renderExprText(e->args[i].expr);
        }
        return out + ")";
    }
    default: return e->literalText.empty() ? e->name : e->literalText;
    }
}
std::string annArgText(const TAnnotation& a, size_t index = 0) {
    if (index >= a.args.size()) return "";
    return renderExprText(a.args[index].value);
}
// Constant text initializer of a field (`= "Blue"` / `= [[Blue]]`),
// "" when absent or not a text literal. @主题配置 takes its theme
// name from this initializer.
std::string fieldInitTextOf(const TFieldDecl& field) {
    if (!field.hasInit || !field.init) return "";
    if (field.init->kind != TExprKind::Literal) return "";
    if (field.init->literalKind != TLiteralKind::String &&
        field.init->literalKind != TLiteralKind::LongString)
        return "";
    return field.init->literalValue;
}

// Split "a.b.c" into parts (dotted names in Name expressions /
// annotation arguments). View form (2026-12-19 energy4):
// callers only ever test size()==1 / size()==2 and use the
// first two parts, so no vector or substring copies.
struct DotParts {
    std::string_view first;
    std::string_view second;
    int count = 1;
    std::size_t size() const { return static_cast<std::size_t>(count); }
    std::string_view operator[](int i) const {
        return i == 0 ? first : second;
    }
};
DotParts splitDots(std::string_view s) {
    DotParts parts;
    std::size_t dot = s.find('.');
    if (dot == std::string_view::npos) {
        parts.first = s;
        return parts;
    }
    parts.first = s.substr(0, dot);
    std::string_view rest = s.substr(dot + 1);
    std::size_t dot2 = rest.find('.');
    if (dot2 == std::string_view::npos) {
        parts.second = rest;
        parts.count = 2;
    } else {
        parts.second = rest.substr(0, dot2);
        parts.count = 3;
    }
    return parts;
}

std::string hexPart(const std::string& s) { return cnMangleSymbolPart(s); }

// OP-4 (P3 choice): readable operator symbol suffixes.
std::string opSuffix(const std::string& op) {
    if (op == "=") return "op_assign_convert";
    if (op == "==") return "op_equals";
    if (op == "!=") return "op_not_equals";
    if (op == "?") return "op_contains";
    if (op == "[]") return "op_index";
    if (op == "[]=") return "op_index_assign";
    if (op == "+") return "op_add";
    if (op == "-") return "op_sub";
    if (op == "*") return "op_mul";
    if (op == "/") return "op_div";
    if (op == "%") return "op_mod";
    if (op == "^") return "op_xor";
    if (op == "<") return "op_less";
    if (op == ">") return "op_greater";
    if (op == "<=") return "op_less_equal";
    if (op == ">=") return "op_greater_equal";
    return "op_" + hexPart(op);
}

bool isBuiltinScalar(std::string_view name, Ty& ty) {
    if (name == "整数" || name == "整型" || name == "int") ty = Ty::I32;
    else if (name == "长整数" || name == "长整型" || name == "long") ty = Ty::I64;
    else if (name == "短整数" || name == "short") ty = Ty::I16;
    else if (name == "字节" || name == "byte") ty = Ty::I8;
    else if (name == "字符" || name == "char") ty = Ty::U16; // Java char
    else if (name == "小数" || name == "双精度小数" || name == "double") ty = Ty::F64;
    else if (name == "单精度小数" || name == "float") ty = Ty::F32;
    else if (name == "逻辑型" || name == "布尔" || name == "bool" ||
             name == "boolean") ty = Ty::Bool;
    else if (name == "文本" || name == "字符串" || name == "String") ty = Ty::string();
    else if (name == "对象" || name == "Object" || name == "指针") ty = Ty::Ptr;
    else if (name == "空" || name == "无" || name == "void") ty = Ty::Void;
    else return false;
    return true;
}
bool isNumericTypeName(std::string_view name) {
    Ty ty;
    return isBuiltinScalar(name, ty) &&
           (tyIsInteger(ty) || tyIsFloat(ty) || ty == Ty::Bool);
}
bool isStringTypeName(std::string_view name) {
    return name == "文本" || name == "字符串" || name == "String";
}
// Scalar proxy classes (整数/长整数/小数/单精度小数/逻辑型/字符
// and friends, @指代类("int") etc.): the receiver is the scalar
// value itself, passed at its scalar Ty -- not cast to a pointer.
// The old ptr-this shape made 本对象 inside such a method a Ptr
// variable, so returning it (or casting it) at the scalar type
// was rejected by the backend and no scalar method body could
// read its own value (Linux 基本库 probe 2026-12-20). 文本/对象
// keep the pointer receiver (their value already is one).
bool scalarReceiverTy(std::string_view className, Ty& ty) {
    if (!isBuiltinScalar(className, ty)) return false;
    return ty.k != Ty::Ptr && !ty.isString && ty.k != Ty::Void;
}

// Classic-AST node builders (line/col stamped from the .t node).
E mkExpr(Expr::Kind kind, const TNodePos& pos) {
    E e(new Expr(kind));
    e->line = pos.line;
    e->col = pos.column;
    return e;
}
E mkNum(uint64_t value, const TNodePos& pos) {
    E e(new Expr(Expr::Num, value));
    e->line = pos.line;
    e->col = pos.column;
    return e;
}
E mkVar(const std::string& name, const TNodePos& pos) {
    E e = mkExpr(Expr::Var, pos);
    e->name = name;
    return e;
}
E mkCall(const std::string& name, const TNodePos& pos) {
    E e = mkExpr(Expr::Call, pos);
    e->name = name;
    return e;
}
E mkCast(E value, Ty target, const TNodePos& pos) {
    E e = mkExpr(Expr::Cast, pos);
    e->ty = target;
    e->a = std::move(value);
    return e;
}
Stmt mkStmt(Stmt::Kind kind, const TNodePos& pos) {
    Stmt s(kind);
    s.line = pos.line;
    s.col = pos.column;
    return s;
}
void addParam(Function& fn, std::string_view name, Ty ty) {
    // Nine parallel param vectors (energy7): without a
    // reserve each grows 1->2->4, so a typical 2-4 param
    // function pays ~18 small allocations/realloc copies
    // across the set. Reserving 4 on the first parameter
    // (most functions fit) cuts that to one allocation
    // per vector; zero-param functions still allocate
    // nothing.
    if (fn.params.empty()) {
        fn.params.reserve(4);
        fn.paramTypes.reserve(4);
        fn.paramPtr.reserve(4);
        fn.paramBool.reserve(4);
        fn.paramDims.reserve(4);
        fn.paramFuncSig.reserve(4);
        fn.paramIsFunc.reserve(4);
        fn.paramReturnFuncSig.reserve(4);
        fn.paramReturnIsFunc.reserve(4);
    }
    fn.params.emplace_back(name);
    fn.paramTypes.push_back(ty);
    fn.paramPtr.push_back(ty.k == Ty::Ptr);
    fn.paramBool.push_back(ty == Ty::Bool);
    fn.paramDims.emplace_back();
    fn.paramFuncSig.emplace_back();
    fn.paramIsFunc.push_back(false);
    fn.paramReturnFuncSig.emplace_back();
    fn.paramReturnIsFunc.push_back(false);
}

// ---------------------------------------------------------------------------
// Registry types
// ---------------------------------------------------------------------------

struct TMethodInfo {
    const TMethodDecl* decl = nullptr;
    // P6 third segment @code member fragment: decl is null, the
    // signature below comes from the parsed Java declaration and
    // the body is a placeholder external (P7 degradation).
    bool codeMember = false;
    std::string name;
    TNodePos pos;
    std::string owner;
    std::string symbol;
    bool isStatic = false;
    bool isOperator = false;
    std::string op;
    bool isVirtual = false; // @虚拟方法 / @虚拟事件
    bool hidden = false;
    bool async = false;
    std::string returnTypeName; // "" = void
    std::vector<std::string> paramTypeNames;
};
struct TFieldInfo {
    const TFieldDecl* decl = nullptr;
    bool codeMember = false; // @code field fragment (decl null)
    TNodePos pos;
    std::string owner;
    bool isStatic = false;
    bool isConst = false;
    bool hidden = false;
    std::string typeName;
    std::string globalName; // static fields only
};
struct TPropInfo {
    std::string owner;
    std::string name;
    bool isRead = true;
    std::string symbol;
    std::string typeName;
    const TPropertyDecl* decl = nullptr;   // keyword form
    const TMethodDecl* methodDecl = nullptr; // annotation form
};
struct TClassInfo {
    std::string name; // registry name (instantiations: 集合<文本>)
    const TClassDecl* decl = nullptr;
    std::string baseName; // registry name of base, "" = none/unknown
    int sid = -1;
    int vtableSid = -1;
    std::string vtableGlobal;
    bool isProxy = false; // @指代类: no struct/vtable of its own
    std::string proxyTarget;
    std::string valueTypeName; // @常量类型(整数): value-typed class
    bool globalClass = false;  // @全局类 (AN-5)
    bool noCreate = false;     // @禁止创建对象
    bool noInherit = false;    // @禁止继承
    bool isGenericTemplate = false;
    std::map<std::string, std::string> genericSubst;
    std::map<std::string, std::vector<TMethodInfo>, std::less<>> methods;
    std::map<std::string, TFieldInfo, std::less<>> fields; // own
    std::map<std::string, TPropInfo, std::less<>> props; // name+"/r"|"/w"
    std::map<std::string, TEventSignature, std::less<>> events;
    // (target object text, event, symbol); target is the object of
    // `事件 对象:事件名(...)`, matched by `订阅事件 <变量>`.
    struct EventHandler {
        std::string target;
        std::string event;
        std::string symbol;
    };
    std::vector<EventHandler> eventHandlers;
    bool structLaidOut = false;
    bool bodiesLowered = false;
    bool ctorLowered = false;
    bool ctorNeeded = false;
};

// Name pools (2026-12-19 energy4): function/global/note
// name sets and the string-literal table. The unordered_set
// <string> forms allocated a hash node plus a string copy
// (heap for long mangled names) per distinct name, and hot
// replay re-inserts every name on every build. Here names
// are interned once into 64 KiB arena chunks (stable views,
// no per-name allocation) and indexed by FlatStrMap.
struct TNameArena {
    std::vector<std::unique_ptr<char[]>> chunks;
    std::size_t used = 0;
    std::size_t cap = 0;
    TNameArena() = default;
    TNameArena(const TNameArena&) = delete;
    TNameArena& operator=(const TNameArena&) = delete;
    TNameArena(TNameArena&&) = default;
    TNameArena& operator=(TNameArena&&) = default;
    std::string_view intern(std::string_view s) {
        if (s.size() > cap - used) {
            cap = s.size() > 65536 ? s.size() : 65536;
            chunks.emplace_back(new char[cap]);
            used = 0;
        }
        char* at = chunks.back().get() + used;
        std::memcpy(at, s.data(), s.size());
        used += s.size();
        return std::string_view(at, s.size());
    }
};
struct TNameSet {
    FlatStrMap<char> map;
    TNameArena arena;
    // True when newly inserted (set semantics).
    bool insert(std::string_view name) {
        if (map.find(name)) return false;
        map.insert(arena.intern(name));
        return true;
    }
    std::size_t count(std::string_view name) const {
        return map.find(name) ? 1 : 0;
    }
    std::size_t size() const { return map.size(); }
    void reserve(std::size_t want) { map.reserve(want); }
};
struct TStringGlobals {
    FlatStrMap<std::string_view> map;
    TNameArena arena;
    const std::string_view* find(std::string_view value) const {
        return map.find(value);
    }
    void set(std::string_view value, std::string_view symbol) {
        std::string_view sym = arena.intern(symbol);
        if (map.find(value)) {
            // Duplicate: FlatStrMap keeps the stored key.
            map.insertOrAssign(value, sym);
        } else {
            map.insertOrAssign(arena.intern(value), sym);
        }
    }
    void reserve(std::size_t want) { map.reserve(want); }
};

// Registry map (2026-12-19 energy4): name -> TClassInfo with
// string_view lookup. std::unordered_map heterogeneous lookup
// is C++20 and this tree is C++17, so the old form forced a
// std::string key construction (hash + possible allocation)
// at view call sites. Nodes live in a deque (references stay
// stable across insertion, which registerClass's `self`
// reference and held iterators rely on); buckets are a flat
// power-of-two chain table keyed by flatStrHash. Iteration
// order is not observed (classOrder carries order).
struct TClassMap {
    struct Node {
        std::string first;
        TClassInfo second;
        Node* next = nullptr;
        std::uint64_t hash = 0;
    };
    struct iterator {
        Node* n = nullptr;
        Node* operator->() const { return n; }
        Node& operator*() const { return *n; }
        bool operator==(iterator o) const { return n == o.n; }
        bool operator!=(iterator o) const { return n != o.n; }
    };
    struct const_iterator {
        const Node* n = nullptr;
        const Node* operator->() const { return n; }
        const Node& operator*() const { return *n; }
        bool operator==(const_iterator o) const { return n == o.n; }
        bool operator!=(const_iterator o) const { return n != o.n; }
    };
    std::deque<Node> nodes;
    std::vector<Node*> buckets;
    std::size_t count_ = 0;

    TClassMap() = default;
    TClassMap(const TClassMap&) = delete;
    TClassMap& operator=(const TClassMap&) = delete;
    TClassMap(TClassMap&&) = default;
    TClassMap& operator=(TClassMap&&) = default;

    iterator end() { return iterator{}; }
    const_iterator end() const { return const_iterator{}; }
    std::size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }

    void reserve(std::size_t want) {
        std::size_t cap = 64;
        while (cap < want) cap <<= 1;
        if (cap > buckets.size()) rehash(cap);
    }
    void rehash(std::size_t cap) {
        std::vector<Node*> next(cap, nullptr);
        std::size_t mask = cap - 1;
        for (auto& node : nodes) {
            std::size_t b = static_cast<std::size_t>(node.hash) & mask;
            node.next = next[b];
            next[b] = &node;
        }
        buckets = std::move(next);
    }
    Node* findNode(std::string_view key) const {
        if (buckets.empty()) return nullptr;
        std::uint64_t h = flatStrHash(key);
        std::size_t b =
            static_cast<std::size_t>(h) & (buckets.size() - 1);
        for (Node* n = buckets[b]; n; n = n->next)
            if (n->hash == h && n->first == key) return n;
        return nullptr;
    }
    iterator find(std::string_view key) {
        return iterator{findNode(key)};
    }
    const_iterator find(std::string_view key) const {
        return const_iterator{findNode(key)};
    }
    std::size_t count(std::string_view key) const {
        return findNode(key) ? 1 : 0;
    }
    Node& insertNode(std::string key, TClassInfo&& value) {
        if (buckets.empty()) rehash(64);
        if ((count_ + 1) * 10 > buckets.size() * 7)
            rehash(buckets.size() * 2);
        std::uint64_t h = flatStrHash(key);
        nodes.push_back(Node{});
        Node& node = nodes.back();
        node.first = std::move(key);
        node.second = std::move(value);
        node.hash = h;
        std::size_t b =
            static_cast<std::size_t>(h) & (buckets.size() - 1);
        node.next = buckets[b];
        buckets[b] = &node;
        ++count_;
        return node;
    }
    iterator emplace_hint(iterator, std::string&& key,
                          TClassInfo&& value) {
        if (Node* n = findNode(key)) return iterator{n};
        return iterator{&insertNode(std::move(key),
                                    std::move(value))};
    }
    TClassInfo& operator[](const std::string& key) {
        if (Node* n = findNode(key)) return n->second;
        return insertNode(key, TClassInfo{}).second;
    }
};

} // namespace

// Incremental segment recorder (see t_lowering.h). Defined with
// the driver at the end of this file; the lowering core only
// calls the note* hooks below, which are no-ops unless a step is
// being recorded (full recording lower, or a re-lowered step
// during replay).
struct TLowerRecorder;

// Small string map/set for Frame state (2026-12-20
// energy6): locals/javaSpills were std::map/std::set --
// a heap node (plus a key copy) per local per method
// lowering, and a pointer-chasing tree walk per name
// lookup. A frame holds a handful of entries, so a flat
// vector with linear search and one reserve on first
// insert replaces ~one allocation per entry with one
// per frame. Iteration order becomes insertion order;
// the one iteration over locals feeds a std::set, so
// nothing observable changes. References into entries
// are used only across calls that never insert into the
// same map (defaultValue/resolveTy register classes and
// queue instantiations; they do not touch frame locals).
template <typename Value, std::size_t Reserve = 16>
struct TSmallStrMap {
    std::vector<std::pair<std::string, Value>> entries;
    using iterator =
        typename std::vector<std::pair<std::string, Value>>::iterator;
    using const_iterator = typename std::vector<
        std::pair<std::string, Value>>::const_iterator;
    iterator begin() { return entries.begin(); }
    iterator end() { return entries.end(); }
    const_iterator begin() const { return entries.begin(); }
    const_iterator end() const { return entries.end(); }
    bool empty() const { return entries.empty(); }
    std::size_t size() const { return entries.size(); }
    void clear() { entries.clear(); }
    iterator find(std::string_view key) {
        for (auto it = entries.begin(); it != entries.end(); ++it)
            if (it->first == key) return it;
        return entries.end();
    }
    const_iterator find(std::string_view key) const {
        for (auto it = entries.begin(); it != entries.end(); ++it)
            if (it->first == key) return it;
        return entries.end();
    }
    std::size_t count(std::string_view key) const {
        return find(key) != entries.end() ? 1 : 0;
    }
    Value& operator[](std::string_view key) {
        if (auto it = find(key); it != entries.end())
            return it->second;
        if (entries.empty()) entries.reserve(Reserve);
        entries.emplace_back(std::string(key), Value{});
        return entries.back().second;
    }
};
struct TSmallStrSet {
    std::vector<std::string> entries;
    bool empty() const { return entries.empty(); }
    void clear() { entries.clear(); }
    std::size_t count(std::string_view key) const {
        for (const auto& e : entries)
            if (e == key) return 1;
        return 0;
    }
    void insert(std::string_view key) {
        if (count(key)) return;
        if (entries.empty()) entries.reserve(8);
        entries.emplace_back(key);
    }
};

struct TLoweringContext {
    const TProgram* program = nullptr;
    TLoweringOptions options;
    TLoweringResult result;
    // Lookup-only (iteration goes through classOrder):
    // type/member resolution finds by name on nearly every
    // expression. TClassMap gives string_view lookup with
    // stable node references (energy4).
    TClassMap classes;
    std::vector<std::string> classOrder;
    std::vector<std::string> instantiationQueue;
    TStringGlobals stringGlobals; // value -> symbol
    int nextString = 0;
    int nextCode = 0;
    int nextTemp = 0;
    TNameSet functionNames;
    TNameSet globalNames;
    TNameSet notesSeen;
    // P6 program-level state: file of the class currently being
    // registered/lowered (for note provenance), every class name the
    // program defines (forward base-class references resolve against
    // it regardless of file order), and literal static constants by
    // "类.常量" for annotation-argument resolution.
    std::string currentFile;
    std::set<std::string, std::less<>> programClassNames;
    std::map<std::string, std::string> constValues;
    // @全局类 members: member name -> owning classes (AN-5).
    std::map<std::string, std::vector<std::string>, std::less<>>
        globalMembers;
    // Lookup without operator[] probe-insertion (energy4):
    // a miss used to allocate a map node + empty vector and
    // mutate the registry during a pure lookup.
    const std::vector<std::string>* globalOwners(
        std::string_view name) const {
        auto it = globalMembers.find(name);
        return it == globalMembers.end() ? nullptr : &it->second;
    }
    // Layout initializer statements per class, folded into the
    // class initializer by tLowerConstructor (U-06-2).
    std::map<std::string, std::vector<Stmt>> layoutStmts;
    bool allocDeclared = false;
    bool concatDeclared = false;
    bool orderDeclared = false;
    bool eventRegisterDeclared = false;
    bool arrayLengthDeclared = false;
    bool strLengthDeclared = false;
    bool allocArrayDeclared = false;
    bool arenaDeclared = false;
    // P6 batch 2 array-literal constructor cache: key -> symbol.
    std::map<std::string, std::string> arrayLitFns;
    int nextArrayLit = 0;
    std::map<std::string, std::vector<const TEventBlock*>> pendingEventBlocks;
    std::map<const TEventBlock*, std::string> eventBlockSymbols;
    // P6 fifth segment AN-2 pass-through registration: open
    // statement-block pairs per owner class (declaration order
    // stack), the most recently closed pair per owner (context
    // references after the close, e.g. 等待新线程执行完毕 reads
    // the `thread` variable the pair introduced), and the pair
    // counter. Registration only; true inline semantics are P7.
    int nextEmbeddedPair = 0;
    std::map<std::string, std::vector<std::string>> embeddedOpenPairs;
    std::map<std::string, std::string> embeddedLastPair;
    // P7e: every @嵌入式代码 method, for call-site inlining.
    std::vector<TEmbeddedMethod> embeddedMethods;
    bool excPrimitivesDeclared = false;
    bool eventRegistryDeclared = false;
    bool capturePackDeclared = false;
    bool embeddedExternalsDeclared = false;
    int nextSynthetic = 0;
    std::string globalBaseClass;  // AN-9 @全局基础类 owner, if any
    TLowerRecorder* recorder = nullptr;  // segment recording, if any
    // Register-snapshot capture (see t_lowering.h): when set,
    // generic instantiation registration captures its delta into
    // this map (registry name -> snapshot) for a later replay.
    std::map<std::string, TRegisterSnapshot>* registerCapture =
        nullptr;
    int* registerCapturedCount = nullptr;
    // Owners whose embedded-pair state registration touched in
    // the step being recorded (segment delta capture).
    std::set<std::string>* embeddedTouched = nullptr;
    // Decl/member pointer -> (program class, member) index,
    // built lazily on first capture and reused all lower.
    std::unordered_map<const void*, std::pair<int, int>> declIndex;
    bool declIndexBuilt = false;

    struct Frame {
        std::string className;
        std::string methodName;
        std::string returnTypeName;
        bool isStatic = false;
        bool async = false;
        bool inEventBody = false;  // P7e event-body code records
        std::string sourceFile;
        std::string eventReceiverName;
        std::string eventReceiverType;
        TSmallStrMap<std::string> locals;
        TSmallStrSet arrayLocals;
        // name -> (element type name, element count)
        TSmallStrMap<std::pair<std::string, uint32_t>, 4>
            arrayLocalInfo;
        int loopDepth = 0;
        int tryDepth = 0;  // P7e nested 容错/俘获 transform depth
        // P7e 提交到新线程运行 handles awaiting 等待新线程执行完毕.
        std::vector<std::string> threadHandles;
        // P7f network paired-block callback: local carrying the
        // httpGetResult object 取网络请求结果() reads.
        std::string httpResultLocal;
        std::string httpResultType;
        // Cross-fragment Java locals: a Java local declared in
        // one code fragment and referenced by plain name in a
        // later fragment of the same body (manager/runnable/
        // list) spills through a native temp + synthetic-leaf
        // capture. name -> Java type text, declaration order.
        TSmallStrMap<std::string, 8> javaSpills;
        std::vector<std::string> javaSpillOrder;
        TSmallStrSet javaSpillDeclared;
    };
    Frame frame;
    bool inFrame = false;

    void note(const std::string& text) {
        if (notesSeen.insert(text)) result.notes.push_back(text);
    }
    void unresolved(const TNodePos& pos, const std::string& what) {
        std::string text = "TD-F-301 unresolved " + what + " at " +
                           (currentFile.empty() ? std::string()
                                                : currentFile + ":") +
                           std::to_string(pos.line) + ":" +
                           std::to_string(pos.column) +
                           " (cross-file reference, placeholder lowered)";
        if (options.strictUnresolved) fail(pos, text);
        note(text);
    }
    void binding(const std::string& kind, const std::string& owner,
                 const std::string& name, const std::string& value,
                 const TNodePos& pos) {
        result.bindings.push_back(
            {kind, owner, name, value, pos.line, pos.column});
    }
    // Implicit-action ledger (t_implicit_action.h): the planner
    // records every decision it makes; expansion never records.
    void recordImplicit(const char* kindName) {
        ++result.implicitActionCounts[kindName];
    }
};

namespace {

// Segment-recording hooks (defined with the driver below).
void segNoteClass(TLoweringContext& ctx, const std::string& name);
void segNoteStructWrite(TLoweringContext& ctx, int sid,
                        const StructDef& def);
void segNoteStructIndex(TLoweringContext& ctx,
                        const std::string& name, int sid);
void segNoteNewClass(TLoweringContext& ctx,
                     const std::string& registryName,
                     const std::string& templateName,
                     const std::map<std::string, std::string>& subst);
void segNoteInstantiation(TLoweringContext& ctx,
                          const std::string& registryName);
void segNoteArrayLit(TLoweringContext& ctx, const std::string& key,
                     const std::string& symbol);
void segNoteEmbedded(TLoweringContext& ctx,
                     const TEmbeddedMethod& embedded);
void segNoteLayout(TLoweringContext& ctx, const std::string& owner,
                   const std::vector<Stmt>& stmts);

// Register-snapshot capture mark (defined with the driver
// below): the shared-state sizes/counters before a registration
// scope, diffed against the state after it.
struct RegMark {
    size_t classOrderSize = 0, instantiationQueueSize = 0;
    size_t structSize = 0, embeddedSize = 0;
    std::map<std::string, size_t> globalMemberSizes;
    std::map<std::string, size_t> pendingSizes;
    std::unordered_set<const TEventBlock*> eventBlockKeys;
    std::array<size_t, 9> resultSizes{};
    int method = 0, external = 0, codeBlock = 0, stringLiteral = 0;
    int resolved = 0, awaitSync = 0, embeddedNetwork = 0;
    int nextString = 0, nextCode = 0, nextTemp = 0;
    int nextArrayLit = 0, nextEmbeddedPair = 0, nextSynthetic = 0;
};
RegMark regMarkOf(const TLoweringContext& ctx);
TRegisterSnapshot regCapture(TLoweringContext& ctx,
                             const RegMark& mark, bool prelude);

// Forward declarations for the mutually recursive lowering core.
Ty resolveTy(TLoweringContext& ctx, std::string_view typeName,
             const TNodePos& pos);
E lowerExpr(TLoweringContext& ctx, const TExprPtr& e,
            const std::string& expectedType = "");
std::vector<Stmt> lowerStmts(TLoweringContext& ctx,
                             const std::vector<TStmtPtr>& stmts);
std::string typeOfExpr(TLoweringContext& ctx, const TExprPtr& e);
E convertValue(TLoweringContext& ctx, E value, const std::string& srcType,
               const std::string& targetType, const TNodePos& pos);
const TMethodInfo* findMethod(TLoweringContext& ctx,
                              std::string_view className,
                              std::string_view name, size_t arity,
                              std::string* ownerOut = nullptr);
const TFieldInfo* findField(TLoweringContext& ctx,
                            std::string_view className,
                            std::string_view name,
                            std::string* ownerOut = nullptr);
const TPropInfo* findProp(TLoweringContext& ctx,
                          std::string_view className,
                          std::string_view name, bool isRead);
void ensureArena(TLoweringContext& ctx, const TNodePos& pos);
// @code member fragments (P6 third segment), defined with the
// registration code below.
void injectCodeMember(TLoweringContext& ctx, TClassInfo* self,
                      const std::string& registryName,
                      const TJMemberDecl& member);
void collectCodeMembers(const TJStmtPtr& stmt,
                        std::vector<const TJMemberDecl*>& out);
// P6 batch 2 runtime primitives with true definitions (length
// header + string concat), defined beside ensureArena below.
void ensureArrayLength(TLoweringContext& ctx, const TNodePos& pos);
void ensureStrLength(TLoweringContext& ctx, const TNodePos& pos);
void ensureStrConcat(TLoweringContext& ctx, const TNodePos& pos);
void ensureStrOrder(TLoweringContext& ctx, const TNodePos& pos);
void ensureAllocArray(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxWriteText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxReadLine(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxReadFile(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxWriteFile(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFileExists(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDeleteFile(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxMakeDir(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxRenameFile(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxIsDir(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFileSize(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxTimeMs(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxTimeNs(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDelayMs(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxLongToText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxTextToLong(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDoubleToText(TLoweringContext& ctx,
                             const TNodePos& pos);
void ensureLinuxTextLength(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFindText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxRFindText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxTextByteAt(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFormatText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFormatLong(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFormatDouble(TLoweringContext& ctx,
                             const TNodePos& pos);
// 数据结构/多线程 primitives (kind codes: 0=i64 1=f64 2=text 3=ptr,
// picked at the call site from the static element type).
void ensureLinuxContainerLength(TLoweringContext& ctx,
                                const TNodePos& pos);
void ensureLinuxContainerPush(TLoweringContext& ctx,
                              const TNodePos& pos, int kind);
void ensureLinuxContainerGet(TLoweringContext& ctx,
                             const TNodePos& pos, int kind);
void ensureLinuxHashPut(TLoweringContext& ctx, const TNodePos& pos,
                        int keyKind, int valKind);
void ensureLinuxHashGet(TLoweringContext& ctx, const TNodePos& pos,
                        int keyKind, int valKind);
void ensureLinuxThreadStart(TLoweringContext& ctx,
                            const TNodePos& pos);
void ensureLinuxObjectClassName(TLoweringContext& ctx,
                                const TNodePos& pos);
void ensureLinuxObjectAddress(TLoweringContext& ctx,
                              const TNodePos& pos);
void ensureLinuxCharToText(TLoweringContext& ctx,
                           const TNodePos& pos);
void ensureLinuxBoolToText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxWriteTextLine(TLoweringContext& ctx,
                              const TNodePos& pos);
void ensureLinuxFormatBool(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxFormatChar(TLoweringContext& ctx, const TNodePos& pos);
// 系统操作 primitives (stdlib-t-linux/系统操作.t + 文件操作.t
// directory entries): command-line arguments, environment,
// process control, directory traversal.
void ensureLinuxArgCount(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxArgAt(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxEnvGet(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxEnvSet(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxEnvDelete(TLoweringContext& ctx,
                          const TNodePos& pos);
void ensureLinuxEnvExists(TLoweringContext& ctx,
                          const TNodePos& pos);
void ensureLinuxGetPid(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxGetPpid(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxExecCommand(TLoweringContext& ctx,
                            const TNodePos& pos);
void ensureLinuxExecProgram(TLoweringContext& ctx,
                            const TNodePos& pos);
void ensureLinuxExit(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDirCount(TLoweringContext& ctx,
                         const TNodePos& pos);
void ensureLinuxDirEntry(TLoweringContext& ctx,
                         const TNodePos& pos);
void ensureLinuxIsFile(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxNetConnect(TLoweringContext& ctx,
                           const TNodePos& pos);
void ensureLinuxNetListen(TLoweringContext& ctx,
                          const TNodePos& pos);
void ensureLinuxNetLocalPort(TLoweringContext& ctx,
                             const TNodePos& pos);
void ensureLinuxNetAccept(TLoweringContext& ctx,
                          const TNodePos& pos);
void ensureLinuxNetSend(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxNetRecv(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxNetClose(TLoweringContext& ctx,
                         const TNodePos& pos);
void ensureLinuxUdpCreate(TLoweringContext& ctx,
                          const TNodePos& pos);
void ensureLinuxUdpBind(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxUdpSend(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxSigKill(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxSigAction(TLoweringContext& ctx,
                          const TNodePos& pos);
void ensureLinuxSigRegister(TLoweringContext& ctx,
                            const TNodePos& pos);
void ensureLinuxSigCount(TLoweringContext& ctx,
                         const TNodePos& pos);
// 动态库 primitives (stdlib-t-linux/动态库.t): dlopen/dlsym/
// dlclose/dlerror imports when options.linuxDlImport, named-failure
// definitions otherwise; typed indirect calls in both shapes.
void ensureLinuxDlOpen(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDlSym(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDlClose(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxDlError(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxTextAddress(TLoweringContext& ctx,
                            const TNodePos& pos);
void ensureLinuxCallLong0(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxCallLong1(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxCallLong2(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxCallLong3(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxCallTextToLong(TLoweringContext& ctx,
                               const TNodePos& pos);
void ensureLinuxCallText(TLoweringContext& ctx, const TNodePos& pos);
void ensureLinuxCallDouble(TLoweringContext& ctx,
                           const TNodePos& pos);
std::string ensureArrayLitFn(TLoweringContext& ctx, Ty elemTy,
                             uint32_t count, const TNodePos& pos);
void ensureExcPrimitives(TLoweringContext& ctx, const TNodePos& pos);
void ensureEventRegistry(TLoweringContext& ctx, const TNodePos& pos);
void ensureCapturePack(TLoweringContext& ctx, const TNodePos& pos);
void ensureEmbeddedExternals(TLoweringContext& ctx, const TNodePos& pos);
void ensureSubmitExternal(TLoweringContext& ctx, int kind);
struct EmbeddedCall {
    const TEmbeddedMethod* method = nullptr;
    TExprPtr receiver;
    std::string receiverType;
};
EmbeddedCall identifyEmbeddedCall(TLoweringContext& ctx,
                                  const TExprPtr& e);
E lowerEmbeddedExpr(TLoweringContext& ctx, const TExprPtr& e,
                    const EmbeddedCall& call,
                    const std::string& expectedType);

bool tryLowerEmbeddedSequence(TLoweringContext& ctx,
                              const std::vector<TStmtPtr>& stmts,
                              size_t index, std::vector<Stmt>& out,
                              size_t& consumed);
std::vector<Stmt> lowerAssign(TLoweringContext& ctx,
                              const TExprPtr& target,
                              const TExprPtr& rhs, const TNodePos& pos);
// P7e: the variable carrying 本对象 in the current frame (event
// handlers for a target variable receive it as
// __aster_cn_event_target; everywhere else __aster_cn_this).
inline std::string selfVarName(const TLoweringContext& ctx) {
    return ctx.frame.inEventBody &&
                   !ctx.frame.eventReceiverName.empty()
               ? ctx.frame.eventReceiverName
               : std::string("__aster_cn_this");
}
std::vector<TCodeLeafRecord::Capture> collectCodeCaptures(
    TLoweringContext& ctx, const std::string& rawText);
void scanJavaSpills(TLoweringContext& ctx,
                    const std::vector<TStmtPtr>& body);
// ---------------------------------------------------------------------------
Function makeFunction(
    TLoweringContext& ctx, const std::string& symbol,
    const std::string& sourceName, const std::string& ownerClass,
    bool isStatic,
    const std::vector<std::pair<std::string, std::string>>& params,
    const std::string& returnTypeName, const TNodePos& pos);
void lowerMethodBody(TLoweringContext& ctx, const TClassInfo& cls,
                     const TMethodInfo& method);
void ensureExternal(TLoweringContext& ctx, const std::string& symbol,
                    const std::vector<Ty>& params, Ty ret,
                    const std::string& sourceName = "");
std::string internString(TLoweringContext& ctx, const std::string& value);
// --- @code member fragments (P6 third segment, S4-AT-7 (a)) -----------
//
// A class-level @code block may declare Java members (field / method /
// constructor / nested type / initializer). The block's Java text is
// already registered verbatim as binding:code; here each parsed member
// additionally (1) records a binding:code-member signature and
// (2) enters the class model: fields get storage (instance slot or
// static global), methods get a signature whose body is a placeholder
// external (__aster_cn_t_code_N, trapped only under the explicit
// --placeholder-externals switch, fail-closed without). Constructors,
// nested types and initializer blocks are signature-registered only;
// their Java bodies degrade in P7 like every other @code leaf.

std::string renderTJType(const TJTypeRef& type) {
    std::string out;
    if (type.name == "?" && !type.wildcardBound.empty() &&
        !type.genericArgs.empty())
        out = "? " + type.wildcardBound + " " +
              renderTJType(type.genericArgs[0]);
    else {
        out = type.name;
        if (!type.genericArgs.empty()) {
            out += "<";
            for (size_t i = 0; i < type.genericArgs.size(); ++i) {
                if (i) out += ", ";
                out += renderTJType(type.genericArgs[i]);
            }
            out += ">";
        }
    }
    for (int i = 0; i < type.arrayDims; ++i) out += "[]";
    return out;
}

// Map a Java type to the .t type name used for storage/calls.
// Primitives and String keep their Java spelling (builtin scalars);
// `#cls<X>`/`#ncls<X>` resolve to X; a class defined in this program
// keeps its name; anything else (android.* / java.* / generics over
// unknown types) is an opaque 对象 — the exact Java type stays in
// the binding:code-member signature, nothing is hidden.
std::string javaTypeToTName(TLoweringContext& ctx,
                            const TJTypeRef& type) {
    std::string base = type.name;
    if (base.rfind("#cls<", 0) == 0 || base.rfind("#ncls<", 0) == 0) {
        size_t open = base.find('<');
        size_t close = base.rfind('>');
        if (open != std::string::npos && close > open + 1)
            base = base.substr(open + 1, close - open - 1);
    }
    std::string mapped;
    Ty builtin;
    if (base == "void")
        mapped = "";
    else if (isBuiltinScalar(base, builtin))
        mapped = base;
    else if (ctx.classes.count(base) ||
             ctx.programClassNames.count(base))
        mapped = base;
    else
        mapped = "对象";
    if (!mapped.empty())
        for (int i = 0; i < type.arrayDims; ++i) mapped += "[]";
    return mapped;
}

bool javaHasModifier(const TJMemberDecl& member, const char* word) {
    for (const std::string& m : member.modifiers)
        if (m == word) return true;
    return false;
}

std::string renderCodeMemberSignature(const TJMemberDecl& member) {
    std::string out;
    for (const std::string& ann : member.annotations)
        out += "@" + ann + " ";
    for (const std::string& mod : member.modifiers) out += mod + " ";
    if (!member.genericParams.empty()) {
        out += "<";
        for (size_t i = 0; i < member.genericParams.size(); ++i) {
            if (i) out += ", ";
            out += member.genericParams[i];
        }
        out += "> ";
    }
    switch (member.kind) {
    case TJMemberKind::Field: {
        out += renderTJType(member.type) + " ";
        for (size_t i = 0; i < member.declarators.size(); ++i) {
            if (i) out += ", ";
            out += member.declarators[i].name;
            for (int d = 0; d < member.declarators[i].arrayDims; ++d)
                out += "[]";
            if (member.declarators[i].hasInit) out += " = <init>";
        }
        out += ";";
        break;
    }
    case TJMemberKind::Method:
    case TJMemberKind::Constructor: {
        if (member.kind == TJMemberKind::Method)
            out += renderTJType(member.type) + " ";
        out += member.name + "(";
        for (size_t i = 0; i < member.params.size(); ++i) {
            if (i) out += ", ";
            const TJParam& param = member.params[i];
            if (param.isFinal) out += "final ";
            out += renderTJType(param.type);
            if (param.isVarArgs) out += "...";
            if (!param.name.empty()) out += " " + param.name;
        }
        out += ")";
        if (!member.throwsTypes.empty()) {
            out += " throws ";
            for (size_t i = 0; i < member.throwsTypes.size(); ++i) {
                if (i) out += ", ";
                out += member.throwsTypes[i];
            }
        }
        out += member.hasBody ? " { <body> }" : ";";
        break;
    }
    case TJMemberKind::NestedClass: {
        out += member.nestedKind + " " + member.name;
        if (!member.extendsType.empty())
            out += " extends " + member.extendsType;
        if (!member.implementsTypes.empty()) {
            out += " implements ";
            for (size_t i = 0; i < member.implementsTypes.size(); ++i) {
                if (i) out += ", ";
                out += member.implementsTypes[i];
            }
        }
        out += " { " +
               std::to_string(member.nestedMembers.size()) +
               " members";
        if (!member.enumConstants.empty())
            out += ", " +
                   std::to_string(member.enumConstants.size()) +
                   " enum constants";
        out += " }";
        break;
    }
    case TJMemberKind::StaticInit:
        out += "static { <body> }";
        break;
    case TJMemberKind::InstanceInit:
        out += "{ <body> }";
        break;
    }
    return out;
}

void injectCodeMember(TLoweringContext& ctx, TClassInfo* self,
                      const std::string& registryName,
                      const TJMemberDecl& member) {
    ctx.binding("binding:code-member", registryName, member.name,
                renderCodeMemberSignature(member), member.pos);
    switch (member.kind) {
    case TJMemberKind::Field: {
        if (!self) break;
        for (const TJVarDeclarator& decl : member.declarators) {
            if (self->fields.count(decl.name)) {
                ctx.note("@code field '" + decl.name + "' in '" +
                         registryName +
                         "' duplicates an existing field; the "
                         "existing declaration wins (signature "
                         "registered as binding:code-member)");
                continue;
            }
            TFieldInfo info;
            info.codeMember = true;
            info.pos = decl.pos;
            info.owner = registryName;
            info.isStatic = javaHasModifier(member, "static");
            info.isConst = javaHasModifier(member, "final") &&
                           info.isStatic;
            TJTypeRef fieldType = member.type;
            fieldType.arrayDims += decl.arrayDims;
            info.typeName = javaTypeToTName(ctx, fieldType);
            if (info.isStatic)
                info.globalName = "__aster_cn_static_field_" +
                                  hexPart(registryName) + "_" +
                                  hexPart(decl.name);
            self->fields[decl.name] = info;
            if (self->globalClass && info.isStatic)
                ctx.globalMembers[decl.name].push_back(registryName);
        }
        break;
    }
    case TJMemberKind::Method: {
        if (!self) break;
        for (const TMethodInfo& existing : self->methods[member.name]) {
            if (existing.paramTypeNames.size() == member.params.size() &&
                !existing.codeMember) {
                ctx.note("@code method '" + member.name + "' in '" +
                         registryName +
                         "' duplicates a .t method; the .t method "
                         "wins (signature registered as "
                         "binding:code-member)");
                return;
            }
        }
        TMethodInfo info;
        info.codeMember = true;
        info.name = member.name;
        info.pos = member.pos;
        info.owner = registryName;
        info.isStatic = javaHasModifier(member, "static");
        info.returnTypeName = javaTypeToTName(ctx, member.type);
        std::vector<Ty> paramTys;
        paramTys.reserve(member.params.size() + 1);
        if (!member.params.empty())
            info.paramTypeNames.reserve(member.params.size());
        if (!info.isStatic) paramTys.push_back(Ty::Ptr);
        for (const TJParam& param : member.params) {
            std::string typeName = javaTypeToTName(ctx, param.type);
            if (param.isVarArgs) typeName += "[]";
            info.paramTypeNames.push_back(typeName);
            paramTys.push_back(resolveTy(ctx, typeName, param.pos));
        }
        info.symbol =
            "__aster_cn_t_code_" + std::to_string(ctx.nextCode++);
        Ty ret = info.returnTypeName.empty()
                     ? Ty::Void
                     : resolveTy(ctx, info.returnTypeName, member.pos);
        ensureExternal(ctx, info.symbol, paramTys, ret,
                       "code-member " + registryName + "." +
                           member.name);
        ctx.result.codeLeaves.push_back(
            {info.symbol, registryName, member.name, "code-member",
             member.pos.line, {}, false, ""});
        self->methods[member.name].push_back(info);
        if (self->globalClass && info.isStatic)
            ctx.globalMembers[member.name].push_back(registryName);
        break;
    }
    case TJMemberKind::NestedClass: {
        // Nested members register under Outer.Inner; they do not
        // pollute the outer class model.
        std::string nestedOwner = registryName + "." + member.name;
        for (const TJMemberDecl& nested : member.nestedMembers)
            injectCodeMember(ctx, nullptr, nestedOwner, nested);
        break;
    }
    case TJMemberKind::Constructor:
    case TJMemberKind::StaticInit:
    case TJMemberKind::InstanceInit:
        break; // signature registered above; body is P7 @code
    }
}

// Collect Member statements anywhere inside a Java statement tree
// (statement-level @code can hold a local class, an anonymous-class
// field, ...). Used to register binding:code-member records so no
// member fragment is silently dropped on the statement path either.
void collectCodeMembers(const TJStmtPtr& stmt,
                        std::vector<const TJMemberDecl*>& out) {
    if (!stmt) return;
    if (stmt->kind == TJStmtKind::Member) {
        out.push_back(&stmt->member);
        return;
    }
    for (const TJStmtPtr& inner : stmt->stmts)
        collectCodeMembers(inner, out);
    collectCodeMembers(stmt->thenBranch, out);
    for (const auto& branch : stmt->elseIfs)
        collectCodeMembers(branch.second, out);
    collectCodeMembers(stmt->elseBranch, out);
    collectCodeMembers(stmt->body, out);
    collectCodeMembers(stmt->tryBody, out);
    for (const TJCatch& c : stmt->catches)
        collectCodeMembers(c.body, out);
    collectCodeMembers(stmt->finallyBody, out);
    for (const TJSwitchCase& group : stmt->switchCases)
        for (const TJStmtPtr& inner : group.stmts)
            collectCodeMembers(inner, out);
}

void registerClass(TLoweringContext& ctx, const TClassDecl& cls,
                   const std::string& registryName,
                   const std::map<std::string, std::string>& subst,
                   bool isTemplate);
// P6 fifth segment: what AN-2 registration needs from the
// annotated method/property (body code text + signature), so the
// binding record can classify the form and preserve pairing /
// variable-reference / caller-context information for P7.
struct TEmbeddedInfo {
    std::string bodyText; // raw code/@code text of the body
    std::vector<std::pair<std::string, std::string>> params; // name, type
    std::string returnTypeName; // "" = void
    bool isStatic = false;
    unsigned line = 0;
};
void checkAnnotations(TLoweringContext& ctx,
                      const std::vector<TAnnotation>& anns,
                      const std::string& owner, const std::string& member,
                      const TEmbeddedInfo* embedded = nullptr,
                      const std::string& fieldInitText = "");
bool annSkipsDecl(const std::vector<TAnnotation>& anns);

// --- annotation dispatch (T-ANNOTATION-TABLE.md) ---

// @编译条件 evaluation: only the two compiler-provided defines
// (调试版=false, 正式版=true in this lowering) and literal booleans
// are known; 已定义(x)/未定义(x) of anything else is false/true.
bool evalCompileCondition(const TExprPtr& e) {
    if (!e) return true;
    if (e->kind == TExprKind::Literal &&
        e->literalKind == TLiteralKind::Bool)
        return e->literalValue == "真" || e->literalText == "真" ||
               e->literalText == "true";
    if (e->kind == TExprKind::Name) {
        if (e->name == "正式版") return true;
        if (e->name == "调试版") return false;
        return false;
    }
    if (e->kind == TExprKind::Call && e->object &&
        e->object->kind == TExprKind::Name && !e->args.empty() &&
        !e->args[0].isHole) {
        const std::string inner = renderExprText(e->args[0].expr);
        const bool defined = inner == "正式版";
        if (e->object->name == "已定义") return defined;
        if (e->object->name == "未定义") return !defined;
    }
    if (e->kind == TExprKind::Unary && e->op == "!")
        return !evalCompileCondition(e->object);
    if (e->kind == TExprKind::Binary &&
        (e->op == "且" || e->op == "&&"))
        return evalCompileCondition(e->object) &&
               evalCompileCondition(e->rhs);
    if (e->kind == TExprKind::Binary && (e->op == "或" || e->op == "||"))
        return evalCompileCondition(e->object) ||
               evalCompileCondition(e->rhs);
    return true;
}
bool annSkipsDecl(const std::vector<TAnnotation>& anns) {
    const TAnnotation* cond = findAnn(anns, "编译条件");
    return cond && !cond->args.empty() &&
           !evalCompileCondition(cond->args[0].value);
}

// --- AN-2 @嵌入式代码 / AN-9 @全局基础类 pass-through registration --
// P6 fifth segment (user decision 2026-12-12: 透传登记占位，先让
// 16 文件进程序，真语义进 P7). Registration, not semantics: the
// annotated method keeps its signature and its body lowers exactly
// like any other code/@code leaf -- a placeholder external
// (__aster_cn_t_code_N) trapped returning zero only under the
// explicit --placeholder-externals switch, fail-closed without,
// never silently dropped. Each site additionally records one
// binding:embedded-code record classifying the form and preserving
// what P7 true inline semantics will need:
//   form=expression|paired-block|caller-context|variable-reference
//   role=open|middle|close|context|none   (paired/context forms)
//   pair=<pair id|->  open-pairs=<ids|->  (pairing, incl. the
//     alternative-opener ambiguity: GET/POST异步请求 both open and
//     share one 结束网络请求 close, so the leftover opener stays
//     on the stack and is noted, not force-paired)
//   refs=<#name,...|->       every #reference in the body
//   var-refs=<name,...|->    变体型 parameters the body splices
//                            (assignment target / statement splice)
//   context=<#sys<line>|#sys<source>|bare:<name>|thread|->
//   marker=/next=/block-type=  带参 annotation arguments verbatim
//   params=<name:type,...|-> return=<type|void>
//   placeholder=code-external
// Classification is a documented registration heuristic over the
// body text (brace balance outside string/char literals, #sys<>,
// bare context variable, 变体型 assignment/splice); it decides
// only the record, never code generation. AN-9 @全局基础类 is
// registered as binding:global-base-class with inheritance layout
// explicitly unchanged (对象 stays the special builtin type; making
// it every class's implicit base is the P7 decision).

std::string_view trimTextView(std::string_view text) {
    size_t begin = 0, end = text.size();
    while (begin < end &&
           std::isspace(static_cast<unsigned char>(text[begin])))
        ++begin;
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return text.substr(begin, end - begin);
}
std::string trimText(const std::string& text) {
    return std::string(trimTextView(text));
}
bool isIdentByte(unsigned char c) {
    return c >= 0x80 || std::isalnum(c) || c == '_';
}
// Brace balance of Java body text, ignoring braces inside string
// and char literals and // /* */ comments.
int braceDelta(std::string_view text) {
    int delta = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '"' || c == '\'') {
            char quote = c;
            ++i;
            while (i < text.size() && text[i] != quote) {
                if (text[i] == '\\') ++i;
                ++i;
            }
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            i += 2;
            while (i + 1 < text.size() &&
                   !(text[i] == '*' && text[i + 1] == '/'))
                ++i;
            ++i;
            continue;
        }
        if (c == '{') ++delta;
        else if (c == '}') --delta;
    }
    return delta;
}
// Every #reference in body order, deduplicated. #cls<X>/#mem<X>/
// #sys<X> keep their bracket form; plain #name stops at the first
// non-identifier byte.
std::vector<std::string> embeddedRefs(std::string_view text) {
    std::vector<std::string> refs;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '#') continue;
        size_t j = i + 1;
        while (j < text.size() &&
               isIdentByte(static_cast<unsigned char>(text[j])))
            ++j;
        if (j == i + 1) continue;
        // Dedup on a view (energy7): the substr form built
        // (and for Chinese names heap-allocated) a string
        // for every occurrence, duplicates included; only
        // first occurrences now construct one. The vector
        // reserves on the first ref so the common handful
        // of refs does not grow 1->2->4.
        std::string_view ref = text.substr(i, j - i);
        if (j < text.size() && text[j] == '<') {
            size_t close = text.find('>', j);
            if (close != std::string_view::npos)
                ref = text.substr(i, close - i + 1);
        }
        bool seen = false;
        for (const std::string& kept : refs)
            if (kept == ref) { seen = true; break; }
        if (!seen) {
            if (refs.empty()) refs.reserve(8);
            refs.emplace_back(ref);
        }
        i = j - 1;
    }
    return refs;
}
std::string joinOrDash(const std::vector<std::string>& parts) {
    if (parts.empty()) return "-";
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += ",";
        out += parts[i];
    }
    return out;
}
// True when `#name` is assigned ( =, +=, -=, *=, /= ) or spliced
// as a statement (`#name;` / `#name }`) in the body: the caller-
// variable reference form, as opposed to a value/type use such as
// `#类型.class` or `new #类型()`.
bool isVarRefUse(std::string_view text, std::string_view name) {
    // View form (energy7): the "#" + name needle string
    // heap-allocated for Chinese names on every probe.
    size_t at = 0;
    while ((at = text.find('#', at)) != std::string_view::npos) {
        if (text.substr(at + 1, name.size()) != name) {
            ++at;
            continue;
        }
        size_t j = at + 1 + name.size();
        if (j < text.size() &&
            isIdentByte(static_cast<unsigned char>(text[j]))) {
            at = j;
            continue;
        }
        while (j < text.size() &&
               std::isspace(static_cast<unsigned char>(text[j])))
            ++j;
        if (j < text.size() && (text[j] == ';' || text[j] == '}')) {
            // Statement splice only when the reference itself
            // starts a statement (`{ #代码; }`), not when it is
            // the right-hand side (`#变量名 = #值;`).
            size_t k = at;
            while (k > 0 &&
                   std::isspace(static_cast<unsigned char>(text[k - 1])))
                --k;
            if (k == 0 || text[k - 1] == '{' || text[k - 1] == ';')
                return true;
        }
        if (text.compare(j, 2, "+=") == 0 ||
            text.compare(j, 2, "-=") == 0 ||
            text.compare(j, 2, "*=") == 0 ||
            text.compare(j, 2, "/=") == 0)
            return true;
        if (j < text.size() && text[j] == '=' &&
            text.compare(j, 2, "==") != 0)
            return true;
        at = j;
    }
    return false;
}

void registerEmbeddedCode(TLoweringContext& ctx, const TAnnotation& ann,
                          const std::string& owner,
                          const std::string& member,
                          const TEmbeddedInfo& info) {
    if (ctx.embeddedTouched) ctx.embeddedTouched->insert(owner);
    std::string marker, next, blockType;
    for (const auto& arg : ann.args) {
        if (arg.name == "语句块标记") marker = renderExprText(arg.value);
        else if (arg.name == "下一条语句") next = renderExprText(arg.value);
        else if (arg.name == "语句块类型")
            blockType = renderExprText(arg.value);
        else if (!arg.name.empty())
            fail(arg.pos, "AN-2: unknown @嵌入式代码 argument '" +
                              arg.name +
                              "' (known: 语句块标记/下一条语句/"
                              "语句块类型); refusing to drop it");
    }
    const std::string_view body = trimTextView(info.bodyText);
    const int delta = braceDelta(body);
    const bool startsClose = !body.empty() && body[0] == '}';
    std::vector<std::string> varRefs;
    for (const auto& param : info.params)
        if (param.second == "变体型" && isVarRefUse(body, param.first))
            varRefs.push_back(param.first);
    std::string form, role = "none", context = "-";
    if (!marker.empty() || !next.empty() || !blockType.empty()) {
        form = "paired-block";
        role = blockType == "start" || !next.empty() ? "open" : "close";
    } else if (body.find("#sys<line>") != std::string_view::npos ||
               body.find("#sys<source>") != std::string_view::npos ||
               body.find("#sys<time>") != std::string_view::npos ||
               body.find("#sys<debug>") != std::string_view::npos) {
        // #sys<time>/<debug> join line/source as caller-context
        // (Linux 基本库 杂类操作.取构建时间戳/为调试版, probe
        // 2026-12-20: the original #[time]/#[debug] spelling does
        // not parse, and a plain `code return #sys<time>;` leaf
        // has no native definition). Only @嵌入式代码 methods
        // classify here; the Android 取构建时间戳 single-code
        // leaf keeps its DEX expansion untouched.
        form = "caller-context";
        role = "context";
        context = body.find("#sys<line>") != std::string_view::npos
                      ? "#sys<line>"
                      : body.find("#sys<source>") !=
                                std::string_view::npos
                            ? "#sys<source>"
                            : body.find("#sys<time>") !=
                                      std::string_view::npos
                                  ? "#sys<time>"
                                  : "#sys<debug>";
    } else if (delta != 0 || startsClose) {
        form = "paired-block";
        role = delta > 0 ? "open" : (delta < 0 ? "close" : "middle");
    } else if (!varRefs.empty()) {
        form = "variable-reference";
    } else {
        // Bare context variable (`code e`, `code httpGetResult`):
        // a name the paired block introduced in the caller, not a
        // parameter or a #reference.
        std::string_view bare = body;
        if (!bare.empty() && bare.back() == ';')
            bare.remove_suffix(1);
        bare = trimTextView(bare);
        bool bareName = !bare.empty() && bare[0] != '#';
        for (char c : bare)
            if (!isIdentByte(static_cast<unsigned char>(c)))
                bareName = false;
        if (bareName) {
            form = "caller-context";
            role = "context";
            context = "bare:" + std::string(bare);
        } else if (member.find("等待") != std::string::npos &&
                   body.find("thread") != std::string_view::npos &&
                   (ctx.embeddedOpenPairs[owner].size() > 0 ||
                    ctx.embeddedLastPair.count(owner))) {
            // 等待新线程执行完毕: balanced body, but it reads the
            // `thread` variable the 提交到新线程运行/结束 pair
            // introduced in the caller.
            form = "paired-block";
            role = "context";
            context = "thread";
        } else {
            form = "expression";
        }
    }
    // Pairing. 带参 pairs key on the end marker (start carries it
    // in 下一条语句, end in 语句块标记); bare pairs use the
    // per-owner declaration-order stack.
    std::string pair = "-";
    std::vector<std::string>& open = ctx.embeddedOpenPairs[owner];
    if (form == "paired-block" && !marker.empty()) {
        pair = role == "open" && !next.empty() ? next : marker;
        if (role == "open") open.push_back(pair);
        else if (role == "close") {
            auto it = std::find(open.begin(), open.end(), pair);
            if (it != open.end()) open.erase(it);
            ctx.embeddedLastPair[owner] = pair;
        }
    } else if (role == "open") {
        pair = "embedded-pair-" + std::to_string(ctx.nextEmbeddedPair++);
        open.push_back(pair);
    } else if (role == "middle" || role == "close" ||
               role == "context") {
        if (!open.empty())
            pair = open.back();
        else if (ctx.embeddedLastPair.count(owner))
            pair = ctx.embeddedLastPair[owner];
        if (role == "close") {
            if (!open.empty()) open.pop_back();
            else
                ctx.note("AN-2 @嵌入式代码 close '" + owner + "." +
                         member +
                         "' has no open pair in declaration order; "
                         "registered unpaired (P7 pairing)");
            if (pair != "-") ctx.embeddedLastPair[owner] = pair;
        }
    }
    std::vector<std::string> params;
    for (const auto& param : info.params)
        params.push_back(param.first + ":" + param.second);
    // P7e: paired-block / variable-reference / caller-context
    // forms inline at the call site (the Java fragment splices
    // the caller's statements/variables/context, so no leaf
    // method can carry the semantics); an expression splicing
    // a 变体型 type parameter (#类型.class / new #类型()) does
    // too. Other expressions degrade as ordinary DEX leaves.
    bool inlineOnly = form != "expression";
    if (!inlineOnly) {
        for (const auto& param : info.params) {
            if (param.second != "变体型") continue;
            if (body.find("new #" + param.first) !=
                    std::string::npos ||
                body.find("#" + param.first + ".class") !=
                    std::string::npos)
                inlineOnly = true;
        }
    }
    TEmbeddedMethod embedded;
    embedded.owner = owner;
    embedded.name = member;
    embedded.form = form;
    embedded.role = role;
    embedded.context = context;
    embedded.bodyText = body;
    embedded.params = info.params;
    embedded.varRefs = varRefs;
    embedded.returnTypeName = info.returnTypeName;
    embedded.isStatic = info.isStatic;
    embedded.inlineOnly = inlineOnly;
    embedded.line = info.line;
    ctx.embeddedMethods.push_back(embedded);
    segNoteEmbedded(ctx, embedded);
    if (inlineOnly)
        ctx.result.embeddedInline.push_back(
            owner + "." + member + "@" + std::to_string(info.line));
    bool formSeen = false;
    for (auto& fc : ctx.result.embeddedForms)
        if (fc.first == form) { fc.second++; formSeen = true; }
    if (!formSeen) ctx.result.embeddedForms.push_back({form, 1});
    ctx.binding(
        "binding:embedded-code", owner, member,
        "form=" + form + " role=" + role + " pair=" + pair +
            " open-pairs=" + joinOrDash(open) +
            " refs=" + joinOrDash(embeddedRefs(body)) +
            " var-refs=" + joinOrDash(varRefs) +
            " context=" + context +
            " marker=" + (marker.empty() ? "-" : marker) +
            " next=" + (next.empty() ? "-" : next) +
            " block-type=" + (blockType.empty() ? "-" : blockType) +
            " params=" + joinOrDash(params) +
            " return=" +
            (info.returnTypeName.empty() ? "void" : info.returnTypeName) +
            (inlineOnly ? " placeholder=inline"
                        : " placeholder=code-external"),
        ann.pos);
}


// Body code text for AN-2 registration: SingleCode raw text, or
// the raw text of every code/@code statement in a block body.
void collectBodyCodeText(const std::vector<TStmtPtr>& stmts,
                         std::string& out) {
    for (const auto& stmt : stmts) {
        if (!stmt) continue;
        if (stmt->kind == TStmtKind::CodeBlock ||
            stmt->kind == TStmtKind::CodeStmt) {
            if (!out.empty()) out += "\n";
            out += stmt->javaRawText;
        }
        collectBodyCodeText(stmt->thenStmts, out);
        for (const auto& branch : stmt->elseIfs)
            collectBodyCodeText(branch.stmts, out);
        collectBodyCodeText(stmt->elseStmts, out);
        collectBodyCodeText(stmt->body, out);
        for (const auto& matchCase : stmt->cases)
            collectBodyCodeText(matchCase.stmts, out);
    }
}
TEmbeddedInfo embeddedInfoOf(const TMethodDecl& method) {
    TEmbeddedInfo info;
    if (method.bodyKind == TMethodBodyKind::SingleCode)
        info.bodyText = method.singleCodeRaw;
    else
        collectBodyCodeText(method.body, info.bodyText);
    for (const auto& param : method.params)
        info.params.push_back(
            {param.name,
             param.hasType ? renderTypeName(param.type) : "对象"});
    info.returnTypeName = method.hasReturnType
                              ? renderTypeName(method.returnType)
                              : "";
    info.isStatic = hasAnn(method.annotations, "静态");
    info.line = method.pos.line;
    return info;
}
TEmbeddedInfo embeddedInfoOf(const TPropertyDecl& property) {
    TEmbeddedInfo info;
    collectBodyCodeText(property.body, info.bodyText);
    for (const auto& param : property.params)
        info.params.push_back(
            {param.name,
             param.hasType ? renderTypeName(param.type) : "对象"});
    info.returnTypeName = property.hasReturnType
                              ? renderTypeName(property.returnType)
                              : "";
    info.line = property.pos.line;
    return info;
}

// Validate + register every annotation on a declaration. Digested
// annotations are consumed by their rule; P4-bound ones become
// binding records; AN-2/AN-9 pass through as registration records
// (P6 fifth segment, see registerEmbeddedCode); the remaining
// undecided AN-* annotations are errors, never silently dropped
// (only @废弃使用/@调试 pass with no behaviour).
void checkAnnotations(TLoweringContext& ctx,
                      const std::vector<TAnnotation>& anns,
                      const std::string& owner, const std::string& member,
                      const TEmbeddedInfo* embedded,
                      const std::string& fieldInitText) {
    // Flat view tables (energy4): the std::set/std::map
    // forms tree-probed with string compares per annotation.
    static const FlatStrMap<char> kDigested = [] {
        FlatStrMap<char> m;
        m.reserve(32);
        for (const char* n : {
        "静态", "隐藏", "禁止创建对象", "禁止继承", "运算符重载",
        "虚拟方法", "虚拟事件", "布局属性", "属性读", "属性写",
        // @布局配置 is the webpage spelling of @组件配置 (long-text
        // table form); tLowerLayout consumes both (template-fix).
        "组件配置", "布局配置", "编译条件", "异步方法", "隐式操作",
             "全局类", "废弃使用", "调试"})
            m.insert(n);
        return m;
    }();
    static const FlatStrMap<const char*> kBinding = [] {
        FlatStrMap<const char*> m;
        m.reserve(96);
        for (const auto& kv :
             std::initializer_list<
                 std::pair<const char*, const char*>>{
        {"指代类", "binding"}, {"导入Java", "binding"},
        {"外部依赖库", "binding"}, {"外部Java文件", "binding"},
        {"外部动态库", "binding"}, {"常量类型", "binding"},
        {"需求值类型", "binding"}, {"值输出规则", "binding"},
        {"匹配文件", "binding"}, {"输出名", "binding"},
        {"附加权限", "manifest"}, {"附加清单", "manifest"},
        {"窗口主题", "manifest"}, {"全局主题", "manifest"},
        {"全局应用", "manifest"}, {"主题配置", "manifest"},
        // @主题配置.* chain form (tieapp_olduser_md template):
        // .主题类型 sets the parent theme, the rest are theme
        // items by 结绳 alias or Android item name. The manifest
        // module consumes them into a style resource; the theme
        // name comes from the annotated variable's constant
        // initializer (结绳语法 @主题配置), appended below.
        {"主题配置.主题类型", "manifest"},
        {"主题配置.主题色", "manifest"},
        {"主题配置.强调色", "manifest"},
        {"主题配置.状态栏颜色", "manifest"},
        {"主题配置.导航栏颜色", "manifest"},
        {"主题配置.窗口背景色", "manifest"},
        {"主题配置.组件前景色", "manifest"},
        {"主题配置.组件背景色", "manifest"},
        {"主题配置.组件选中色", "manifest"},
        {"主题配置.组件默认色", "manifest"},
        {"主题配置.按钮背景色", "manifest"},
        {"主题配置.文本主题色", "manifest"},
        {"主题配置.colorPrimary", "manifest"},
        {"主题配置.colorPrimaryDark", "manifest"},
        {"主题配置.colorAccent", "manifest"},
        {"主题配置.colorButtonNormal", "manifest"},
        {"主题配置.colorForeground", "manifest"},
        {"主题配置.colorBackground", "manifest"},
        {"主题配置.colorControlNormal", "manifest"},
        {"主题配置.statusBarColor", "manifest"},
        {"主题配置.navigationBarColor", "manifest"},
        {"主题配置.windowBackground", "manifest"},
        {"主题配置.textColorPrimary", "manifest"},
        {"国际化", "manifest"}, {"附加资源", "resource"},
        {"安卓资源", "resource"}, {"安卓资源.图片", "resource"},
        {"安卓资源.动画", "resource"}, {"安卓资源.布局", "resource"},
        {"安卓资源.XML", "resource"}, {"外部JS文件", "binding-html"},
        {"导入JS模块", "binding-html"}, {"附加元数据", "binding-html"},
        {"外部源文件", "binding-cpp"}, {"导入头文件", "binding-cpp"},
        // S4-AT-4 (a): transitional pass-through, recorded for P4 and
        // for the per-site rewrite to the explicit interface syntax.
        {"前缀代码", "interface-passthrough"},
        {"后缀代码", "interface-passthrough"},
        // AN-6 (P3 choice): recorded and validated against the
        // class's property writers at class-lowering time.
        {"属性需求", "property-requirement"},
        // AN-10 (P3 choice): P3 lowering has no on-demand pruning, so
        // both are recorded no-ops rather than errors.
             {"强制输出", "output-mark"},
             {"禁止输出", "output-mark"}})
            m.insertOrAssign(kv.first, kv.second);
        return m;
    }();
    static const FlatStrMap<const char*> kUndecided = [] {
        FlatStrMap<const char*> m;
        m.reserve(4);
        m.insertOrAssign("禁用指针", "AN-11");
        m.insertOrAssign("外部基础类", "U-08-3");
        return m;
    }();
    for (const auto& a : anns) {
        if (kDigested.find(a.name)) continue;
        if (a.name == "嵌入式代码") {
            // AN-2 pass-through registration (P6 fifth segment).
            // Only method/property placement is registered; any
            // other placement stays fail-closed.
            if (!embedded)
                fail(a.pos, "AN-2: @嵌入式代码 on '" + owner + "." +
                                member +
                                "' is not a method/property; only "
                                "method/property placement is "
                                "registered, refusing to drop it");
            registerEmbeddedCode(ctx, a, owner, member, *embedded);
            continue;
        }
        if (a.name == "全局基础类") {
            // AN-9 (P7e): 对象 is every class's implicit base for
            // member lookup. The native struct layout is unchanged
            // (对象 has no fields and peer classes already extend
            // java/lang/Object or a Java superclass); findMethod /
            // findField / findProp / findOperator fall back to this
            // class when the receiver chain has no match.
            ctx.globalBaseClass = owner;
            ctx.binding("binding:global-base-class", owner, member,
                        "global-default-base=" + owner +
                            " placeholder=implicit-base"
                            " inheritance-layout=unchanged",
                        a.pos);
            continue;
        }
        const char* undecided = nullptr;
        if (const char* const* hit = kUndecided.find(a.name))
            undecided = *hit;
        if (undecided)
            fail(a.pos, std::string("未定项 ") + undecided +
                            ": annotation @" +
                            a.name +
                            " has no decided lowering; refusing to "
                            "silently drop it");
        const char* boundKind = nullptr;
        if (const char* const* hit = kBinding.find(a.name))
            boundKind = *hit;
        if (boundKind) {
            std::string value = annArgText(a);
            // P6 program-level: an annotation argument that is a
            // constant reference (安卓权限.文件权限_读取) resolves to
            // the literal defined by a class in the same program, so
            // the manifest/binding modules receive the value, not the
            // reference (they explicitly require this). When the
            // defining class is not in the program the reference is
            // a TD-F-301 note and the text is kept verbatim.
            if (!a.args.empty() && a.args[0].value &&
                (a.args[0].value->kind == TExprKind::Name ||
                 a.args[0].value->kind == TExprKind::Field)) {
                auto cit = ctx.constValues.find(value);
                if (cit != ctx.constValues.end()) {
                    value = cit->second;
                    ++ctx.result.resolvedAnnotationConstants;
                } else if (a.name == "附加权限" || a.name == "附加清单" ||
                           a.name == "窗口主题" || a.name == "全局主题") {
                    ctx.unresolved(a.pos, "annotation constant '" +
                                              value + "' for @" + a.name);
                }
            }
            for (const auto& chain : a.chain) {
                value += "." + chain.name;
                if (!chain.args.empty())
                    value += "(" + renderExprText(chain.args[0].value) + ")";
            }
            // Named arguments are part of the record (P4 consumption:
            // 节点=/不打包=/排除= must survive lowering). Rendered as
            // trailing [name=value] groups after the first argument.
            for (size_t i = 1; i < a.args.size(); ++i) {
                if (a.args[i].name.empty()) continue;
                value += " [" + a.args[i].name + "=" +
                         renderExprText(a.args[i].value) + "]";
            }
            for (const auto& chain : a.chain)
                for (size_t i = 1; i < chain.args.size(); ++i) {
                    if (chain.args[i].name.empty()) continue;
                    value += " [" + chain.name + "." + chain.args[i].name +
                             "=" + renderExprText(chain.args[i].value) + "]";
                }
            // @附加清单 with no node defaults to "application"
            // (user decision 2026-12-10).
            if (a.name == "附加清单" && a.chain.empty() &&
                (a.args.size() < 2 || a.args[1].name != "节点"))
                value += " [节点=application]";
            // @主题配置 / @主题配置.*: the theme name is the
            // annotated variable's constant initializer
            // (`变量 蓝色主题 : 主题资源 = "Blue"`); without it
            // there is no style to create, so fail by name
            // instead of recording an unnamed theme.
            if (a.name == "主题配置" ||
                a.name.rfind("主题配置.", 0) == 0) {
                if (fieldInitText.empty())
                    fail(a.pos, "@" + a.name + " on '" + owner + "." +
                                    member +
                                    "' has no theme name: the "
                                    "annotated variable needs a "
                                    "constant text initializer "
                                    "(e.g. 变量 主题 : 主题资源 = "
                                    "[[Blue]])");
                value += " [主题名=" + fieldInitText + "]";
            }
            ctx.binding(std::string(boundKind) + ":" + a.name, owner,
                        member, value,
                        a.pos);
            continue;
        }
        fail(a.pos, "未定项: unknown annotation @" + a.name +
                        " has no entry in T-ANNOTATION-TABLE.md; "
                        "refusing to silently drop it");
    }
}

// --- type resolution ---

std::string substType(const std::map<std::string, std::string>& subst,
                      const std::string& typeName) {
    // Substitute generic parameters, including inside 集合<T> / T[].
    // Empty substitution (every non-generic class, the
    // overwhelming majority) is the identity: the old form
    // rebuilt the string run by run with a substr per word
    // (2026-12-19 energy4).
    if (subst.empty()) return typeName;
    std::string out;
    size_t i = 0;
    while (i < typeName.size()) {
        // Match a whole identifier-ish run (UTF-8 bytes >= 0x80 or
        // ASCII alnum/_); substitute when it names a parameter.
        size_t j = i;
        while (j < typeName.size()) {
            unsigned char c = static_cast<unsigned char>(typeName[j]);
            if (c >= 0x80 || std::isalnum(c) || c == '_') ++j;
            else break;
        }
        if (j == i) {
            out += typeName[i++];
            continue;
        }
        std::string_view word(typeName.data() + i, j - i);
        const std::string* replacement = nullptr;
        for (const auto& kv : subst)
            if (kv.first == word) {
                replacement = &kv.second;
                break;
            }
        if (replacement) out += *replacement;
        else out += word;
        i = j;
    }
    return out;
}
// Rvalue form (energy7): registration renders a type name
// into a temporary and substitutes into it; with an empty
// substitution (non-generic class) the const& form copied
// that temporary a second time. Move it through instead.
std::string substType(const std::map<std::string, std::string>& subst,
                      std::string&& typeName) {
    if (subst.empty()) return std::move(typeName);
    return substType(subst, typeName);
}
std::string substType(const TClassInfo& cls,
                      std::string&& typeName) {
    return substType(cls.genericSubst, std::move(typeName));
}

// Base name of a type name with generic args / array dims stripped:
// "集合<文本>[]" -> "集合", "整数[]" -> "整数".
std::string_view baseTypeNameView(std::string_view typeName) {
    std::size_t cut = typeName.find_first_of("<[?");
    return cut == std::string_view::npos ? typeName
                                          : typeName.substr(0, cut);
}
std::string baseTypeName(const std::string& typeName) {
    return std::string(baseTypeNameView(typeName));
}
bool isArrayTypeName(const std::string& typeName) {
    return typeName.size() >= 2 &&
           typeName.compare(typeName.size() - 2, 2, "[]") == 0;
}
std::string elemTypeName(const std::string& typeName) {
    return isArrayTypeName(typeName)
               ? typeName.substr(0, typeName.size() - 2)
               : typeName;
}

// A bare generic template name (`变量 集合 : 集合` in
// 组件/安卓_悬浮窗.t:292, 集合<模板类型1 = 对象>) denotes the
// instantiation filled from the parameter defaults. The template
// itself emits no code (T-03), so every lookup/resolution of the
// bare name must redirect to that instantiation, or calls land on
// undeclared template symbols.
std::string concreteClassName(TLoweringContext& ctx,
                              const std::string& className) {
    auto it = ctx.classes.find(className);
    if (it != ctx.classes.end() && it->second.isGenericTemplate &&
        it->second.decl)
        return tLowerGenericMonomorphize(ctx, *it->second.decl, {});
    return className;
}

// Chain-walk start name (2026-12-19 energy4): the registry
// name to start a member lookup from, as a view. `owned`
// holds a monomorphised instantiation name when the bare
// template redirect fired; otherwise the view points into
// the caller's string or a TClassInfo::baseName (unordered
// map nodes are stable, and registration never rewrites an
// existing class's baseName). The old form copied the name
// into a std::string per chain level and inserted a copy
// into a std::set<std::string> seen set (a node allocation
// plus a string copy per level, per lookup).
struct ChainName {
    std::deque<std::string> owned;
    std::string_view view;
    void setConcrete(TLoweringContext& ctx, std::string_view name) {
        auto it = ctx.classes.find(name);
        if (it != ctx.classes.end() &&
            it->second.isGenericTemplate && it->second.decl) {
            owned.push_back(
                tLowerGenericMonomorphize(ctx, *it->second.decl, {}));
            view = owned.back();
        } else {
            view = name;
        }
    }
    // Lookup start: the name itself when registered, else
    // its base type name, then the template redirect.
    void setStart(TLoweringContext& ctx, std::string_view className) {
        setConcrete(ctx, ctx.classes.count(className)
                             ? className
                             : baseTypeNameView(className));
    }
};
// Inheritance-chain visited set (2026-12-20 energy5): the
// std::vector form heap-allocated on the first push_back of
// every member lookup (findMethod/findField/findProp/
// findOperator/isSubclassOf and friends run per expression).
// Chains are a handful of levels; eight inline slots cover
// them with no allocation, deeper chains spill to a vector.
struct SeenSet {
    std::string_view small[8];
    std::size_t count = 0;
    std::vector<std::string_view> spill;
    void push_back(std::string_view s) {
        if (count < 8)
            small[count++] = s;
        else
            spill.push_back(s);
    }
    bool contains(std::string_view cur) const {
        for (std::size_t i = 0; i < count; ++i)
            if (small[i] == cur) return true;
        for (std::string_view s : spill)
            if (s == cur) return true;
        return false;
    }
};
bool chainSeen(const SeenSet& seen, std::string_view cur) {
    return seen.contains(cur);
}

// View form (2026-12-20 energy5): the const std::string&
// form copied the type name on entry (and again per array
// dimension through elemTypeName) on every resolveTy call.
Ty resolveTy(TLoweringContext& ctx, std::string_view typeNameIn,
             const TNodePos& pos) {
    std::string_view typeName = typeNameIn;
    if (!typeName.empty() && typeName.back() == '?')
        typeName.remove_suffix(1); // nullable: same repr (S-01-3)
    if (typeName.empty()) return Ty::Void;
    if (typeName.size() >= 2 &&
        typeName.compare(typeName.size() - 2, 2, "[]") == 0) {
        Ty elem = resolveTy(
            ctx, typeName.substr(0, typeName.size() - 2), pos);
        if (elem == Ty::Void) elem = Ty::Ptr;
        return tyPtrToElem(elem);
    }
    Ty builtin;
    if (isBuiltinScalar(typeName, builtin)) return builtin;
    // P5 R6: 任务<T> / 任务组 are opaque task-object pointers
    // (TdTask* / group key); the API lowers to td_task_* calls.
    if (baseTypeNameView(typeName) == "任务" ||
        baseTypeNameView(typeName) == "任务组")
        return Ty::Ptr;
    // Generic instantiation 集合<文本>: monomorphize on demand (T-03).
    size_t lt = typeName.find('<');
    if (lt != std::string_view::npos) {
        std::string_view base = typeName.substr(0, lt);
        auto tmpl = ctx.classes.find(base);
        if (tmpl != ctx.classes.end() && tmpl->second.isGenericTemplate) {
            if (!ctx.classes.count(typeName)) {
                // Parse the argument list text back into type refs.
                std::vector<TTypeRef> args;
                std::string_view inner =
                    typeName.substr(lt + 1, typeName.size() - lt - 2);
                int depth = 0;
                std::string cur;
                for (char c : inner) {
                    if (c == '<') ++depth;
                    if (c == '>') --depth;
                    if (c == ',' && depth == 0) {
                        TTypeRef ref;
                        ref.name = cur;
                        // Trim spaces.
                        size_t b = ref.name.find_first_not_of(' ');
                        size_t e2 = ref.name.find_last_not_of(' ');
                        ref.name = (b == std::string::npos)
                                       ? ""
                                       : ref.name.substr(b, e2 - b + 1);
                        // Array dims ride in the name text here; split
                        // them back out so renderTypeName round-trips.
                        while (isArrayTypeName(ref.name)) {
                            ref.name = elemTypeName(ref.name);
                            ref.arrayDims.push_back(TArrayDim{});
                        }
                        ref.pos = pos;
                        args.push_back(ref);
                        cur.clear();
                    } else {
                        cur += c;
                    }
                }
                if (!cur.empty()) {
                    TTypeRef ref;
                    ref.name = cur;
                    size_t b = ref.name.find_first_not_of(' ');
                    size_t e2 = ref.name.find_last_not_of(' ');
                    ref.name = (b == std::string::npos)
                                   ? ""
                                   : ref.name.substr(b, e2 - b + 1);
                    while (isArrayTypeName(ref.name)) {
                        ref.name = elemTypeName(ref.name);
                        ref.arrayDims.push_back(TArrayDim{});
                    }
                    ref.pos = pos;
                    args.push_back(ref);
                }
                tLowerGenericMonomorphize(ctx, *tmpl->second.decl, args);
            }
            auto inst = ctx.classes.find(typeName);
            if (inst != ctx.classes.end() && inst->second.sid >= 0)
                return Ty::ptrTo(inst->second.sid);
            return Ty::Ptr;
        }
    }
    // Bare template name stays an opaque pointer here; only member
    // lookup / creation redirect to the default instantiation
    // (concreteClassName), so merely naming the type in a signature
    // does not monomorphize a whole class body.
    auto cls = ctx.classes.find(typeName);
    if (cls != ctx.classes.end()) {
        if (!cls->second.valueTypeName.empty())
            return resolveTy(ctx, cls->second.valueTypeName, pos);
        if (cls->second.isProxy) return Ty::Ptr; // opaque platform object
        if (cls->second.sid >= 0) return Ty::ptrTo(cls->second.sid);
        return Ty::Ptr;
    }
    ctx.unresolved(pos, "type '" + std::string(typeName) + "'");
    return Ty::Ptr; // opaque placeholder; recorded above, not hidden
}

bool isClassType(TLoweringContext& ctx, std::string_view typeName) {
    return ctx.classes.count(baseTypeNameView(typeName)) != 0;
}
bool isSubclassOf(TLoweringContext& ctx, std::string_view sub,
                  std::string_view base) {
    std::string_view cur =
        ctx.classes.count(sub) ? sub : baseTypeNameView(sub);
    const std::string_view baseName = baseTypeNameView(base);
    // Implicit 对象 base (Linux 基本库 shape): 对象 declared
    // without @全局基础类 still roots every struct class for
    // 取类名/取地址 dispatch (findMethod fallback below), so it
    // is a supertype of them here too. Programs with a real
    // @全局基础类 (Android JVM_基本类型) keep the chain walk.
    if (baseName == "对象" && cur != "对象" &&
        ctx.globalBaseClass.empty()) {
        auto subCls = ctx.classes.find(cur);
        auto objCls = ctx.classes.find("对象");
        if (subCls != ctx.classes.end() && subCls->second.sid >= 0 &&
            objCls != ctx.classes.end())
            return true;
    }
    SeenSet seen;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        if (cur == baseName) return true;
        auto it = ctx.classes.find(cur);
        if (it == ctx.classes.end()) return false;
        cur = it->second.baseName;
    }
    return false;
}

// --- registry lookups (walk the inheritance chain; OP-5 / U-07-3) ---

const TMethodInfo* findMethod(TLoweringContext& ctx,
                              std::string_view className,
                              std::string_view name, size_t arity,
                              std::string* ownerOut) {
    ChainName chain;
    chain.setStart(ctx, className);
    std::string_view cur = chain.view;
    SeenSet seen;
    const TMethodInfo* fallback = nullptr;
    std::string_view fallbackOwner;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        auto cls = ctx.classes.find(cur);
        if (cls == ctx.classes.end()) break;
        auto it = cls->second.methods.find(name);
        if (it != cls->second.methods.end()) {
            for (const auto& m : it->second) {
                size_t params = m.paramTypeNames.size();
                size_t required = 0;
                if (m.decl) {
                    for (const auto& p : m.decl->params)
                        if (!p.hasDefault) ++required;
                } else if (m.codeMember) {
                    required = params;
                }
                if (arity >= required && arity <= params) {
                    if (ownerOut) *ownerOut = cur;
                    return &m;
                }
                if (!fallback) {
                    fallback = &m;
                    fallbackOwner = cur;
                }
            }
        }
        cur = cls->second.baseName;
    }
    if (!ctx.globalBaseClass.empty() &&
        baseTypeNameView(className) != ctx.globalBaseClass) {
        std::string globalOwner;
        const TMethodInfo* global = findMethod(
            ctx, ctx.globalBaseClass, name, arity, &globalOwner);
        if (global) {
            size_t params = global->paramTypeNames.size();
            size_t required = params;
            if (global->decl) {
                required = 0;
                for (const auto& p : global->decl->params)
                    if (!p.hasDefault) ++required;
            }
            if (arity >= required && arity <= params) {
                if (ownerOut) *ownerOut = globalOwner;
                return global;
            }
            if (!fallback) {
                fallback = global;
                chain.owned.push_back(std::move(globalOwner));
                fallbackOwner = chain.owned.back();
            }
        }
    }
    if (!fallback && ctx.globalBaseClass.empty() &&
        baseTypeNameView(className) != "对象") {
        // Implicit 对象 base: a struct class with no declared
        // base still answers 对象 methods (取类名/取地址 in the
        // Linux 基本库, where 对象 is not @全局基础类 so the
        // methods stay out of every vtable). Scalar/text proxy
        // receivers are excluded: their receiver value is not an
        // object pointer the 对象 body could read.
        auto recvCls = ctx.classes.find(baseTypeNameView(className));
        if (recvCls != ctx.classes.end() &&
            recvCls->second.sid >= 0 &&
            ctx.classes.count("对象")) {
            std::string objectOwner;
            const TMethodInfo* objectMethod = findMethod(
                ctx, "对象", name, arity, &objectOwner);
            if (objectMethod) {
                if (ownerOut) *ownerOut = objectOwner;
                return objectMethod;
            }
        }
    }
    if (fallback && ownerOut) *ownerOut = fallbackOwner;
    return fallback;
}
const TFieldInfo* findField(TLoweringContext& ctx,
                            std::string_view className,
                            std::string_view name,
                            std::string* ownerOut) {
    ChainName chain;
    chain.setStart(ctx, className);
    std::string_view cur = chain.view;
    SeenSet seen;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        auto cls = ctx.classes.find(cur);
        if (cls == ctx.classes.end()) break;
        auto it = cls->second.fields.find(name);
        if (it != cls->second.fields.end()) {
            if (ownerOut) *ownerOut = cur;
            return &it->second;
        }
        cur = cls->second.baseName;
    }
    if (!ctx.globalBaseClass.empty() &&
        baseTypeNameView(className) != ctx.globalBaseClass)
        return findField(ctx, ctx.globalBaseClass, name, ownerOut);
    return nullptr;
}
const TPropInfo* findProp(TLoweringContext& ctx,
                          std::string_view className,
                          std::string_view name, bool isRead) {
    ChainName chain;
    chain.setStart(ctx, className);
    std::string_view cur = chain.view;
    SeenSet seen;
    // Stack-buffer key (2026-12-20 energy5): props is keyed
    // "name/r"|"name/w" with a transparent comparator, so a
    // view into a stack buffer probes it without building a
    // heap string per lookup (Chinese names exceed SSO).
    char keyBuf[64];
    std::string keyOwned;
    std::string_view key;
    if (name.size() + 2 <= sizeof(keyBuf)) {
        std::memcpy(keyBuf, name.data(), name.size());
        keyBuf[name.size()] = '/';
        keyBuf[name.size() + 1] = isRead ? 'r' : 'w';
        key = std::string_view(keyBuf, name.size() + 2);
    } else {
        keyOwned.assign(name);
        keyOwned += isRead ? "/r" : "/w";
        key = keyOwned;
    }
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        auto cls = ctx.classes.find(cur);
        if (cls == ctx.classes.end()) break;
        auto it = cls->second.props.find(key);
        if (it != cls->second.props.end()) return &it->second;
        cur = cls->second.baseName;
    }
    if (!ctx.globalBaseClass.empty() &&
        baseTypeNameView(className) != ctx.globalBaseClass)
        return findProp(ctx, ctx.globalBaseClass, name, isRead);
    return nullptr;
}
const TMethodInfo* findOperator(TLoweringContext& ctx,
                                std::string_view className,
                                std::string_view op) {
    ChainName chain;
    chain.setStart(ctx, className);
    std::string_view cur = chain.view;
    SeenSet seen;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        auto cls = ctx.classes.find(cur);
        if (cls == ctx.classes.end()) break;
        auto it = cls->second.methods.find(op);
        if (it != cls->second.methods.end())
            for (const auto& m : it->second)
                if (m.isOperator) return &m;
        cur = cls->second.baseName;
    }
    // Global-base operator fallback only for class receivers:
    // numeric/string/value-typed left operands keep builtin
    // semantics (对象.+ must not capture 整数 + 常量类型).
    const std::string_view classBase = baseTypeNameView(className);
    bool builtinReceiver = isNumericTypeName(classBase) ||
                           isStringTypeName(classBase);
    if (auto cls = ctx.classes.find(classBase);
        cls != ctx.classes.end() &&
        !cls->second.valueTypeName.empty() &&
        isNumericTypeName(baseTypeNameView(cls->second.valueTypeName)))
        builtinReceiver = true;
    if (!builtinReceiver && !ctx.globalBaseClass.empty() &&
        classBase != ctx.globalBaseClass)
        return findOperator(ctx, ctx.globalBaseClass, op);
    return nullptr;
}

void ensureExternal(TLoweringContext& ctx, const std::string& symbol,
                    const std::vector<Ty>& params, Ty ret,
                    const std::string& sourceName) {
    if (!ctx.functionNames.insert(symbol)) return;
    Function fn;
    fn.name = symbol;
    fn.sourceName = sourceName;
    fn.external = true;
    fn.retType = ret;
    fn.returnPtr = ret.k == Ty::Ptr;
    fn.returnBool = ret == Ty::Bool;
    for (size_t i = 0; i < params.size(); ++i) {
        // 18+ chars: the concatenated form heap-allocated
        // per parameter (energy7); a stack buffer plus the
        // string_view addParam avoids it.
        char argName[32];
        int len = std::snprintf(argName, sizeof(argName),
                                "__aster_cn_t_arg_%zu", i);
        addParam(fn,
                 std::string_view(argName,
                                  static_cast<size_t>(len)),
                 params[i]);
    }
    ctx.result.functions.push_back(std::move(fn));
    ++ctx.result.externalCount;
}

std::string internString(TLoweringContext& ctx, const std::string& value) {
    if (const std::string_view* hit = ctx.stringGlobals.find(value))
        return std::string(*hit);
    Global global;
    global.name = "__aster_string_" + std::to_string(ctx.nextString++);
    global.isString = true;
    global.align = 1;
    global.rawData.assign(value.begin(), value.end());
    global.rawData.push_back(0); // NUL-terminated, no length header
    std::string symbol = global.name;
    ctx.stringGlobals.set(value, symbol);
    ctx.globalNames.insert(symbol);
    ctx.result.globals.push_back(std::move(global));
    ++ctx.result.stringLiteralCount;
    return symbol;
}

E defaultValue(TLoweringContext& ctx, const std::string& typeName,
               const TNodePos& pos) {
    // Expansion of the ZeroDefault implicit action: the planner
    // sites (argument filling, uninitialized locals/fields/returns)
    // have already decided no other fill applies.
    ctx.recordImplicit(
        tImplicitActionKindName(TImplicitActionKind::ZeroDefault));
    // P6 batch 2: 文本[] is an array (null default), not a string;
    // the empty-string default is only for a plain 文本.
    if (isStringTypeName(baseTypeNameView(typeName)) &&
        !isArrayTypeName(typeName) &&
        typeName.find('[') == std::string::npos) {
        E e = mkExpr(Expr::String, pos);
        e->name = internString(ctx, "");
        e->isStringValue = true;
        return e;
    }
    Ty ty = resolveTy(ctx, typeName, pos);
    if (tyIsFloat(ty)) {
        E e = mkNum(0, pos);
        e->isFloat = true;
        e->fv = 0.0;
        return mkCast(std::move(e), ty, pos);
    }
    E e = mkNum(0, pos);
    if (ty == Ty::Bool) e->boolLit = true;
    return e;
}

// Proxy auto-create (bench 集合 2026-12-15): 结绳 declaration
// semantics construct a non-nullable class-typed variable at its
// declaration point (`变量 表 : 集合<文本>` is `new
// ArrayList<String>()`, `变量 结果 : 哈希表` in 对象操作 and
// `变量 集合 : 集合` in 安卓_悬浮窗 rely on it). The native
// auto-create below excluded @指代类 classes, so 表 was null and
// every 添加成员/取成员 call landed on a null receiver (the leaf
// glue mismatch in aster.cpp hid it as a placeholder no-op: 0 ms,
// checksum 0). A proxy-typed declaration now calls the bootstrap
// constructor for the proxy target
// (__aster_cn_t_new_proxy_<hex owner>, supplied by build-t-apk
// after a compile-time instantiability check against the binding
// table; placeholder-trapped under --placeholder-externals in ELF
// builds, like the embedded externals). Returns the proxy owner
// name to construct, or "" when auto-create does not apply:
// builtin scalar/string/对象 types keep their native defaults,
// @禁止创建对象 and @常量类型 classes are never constructed, and
// a class in the chain carrying instance fields keeps the old
// representation (a bare Java target object has nowhere to store
// .t field state). A fieldless subclass of a proxy （文本集合 :
// 集合<文本>) constructs the proxy target itself, which is what
// its inherited leaf methods expect as receiver.
std::string proxyAutoCreateOwner(TLoweringContext& ctx,
                                 const std::string& typeName) {
    if (isArrayTypeName(typeName)) return "";
    std::string_view cur = baseTypeNameView(typeName);
    Ty builtin;
    if (isBuiltinScalar(cur, builtin)) return "";
    SeenSet seen;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        auto cls = ctx.classes.find(cur);
        if (cls == ctx.classes.end()) return "";
        if (cls->second.noCreate ||
            !cls->second.valueTypeName.empty())
            return "";
        for (const auto& entry : cls->second.fields)
            if (!entry.second.isStatic) return "";
        if (cls->second.isProxy) {
            static const std::set<std::string> kPrimitiveTargets = {
                "boolean", "byte", "char", "short", "int", "long",
                "float", "double", "void"};
            if (kPrimitiveTargets.count(cls->second.proxyTarget))
                return "";
            return std::string(cur);
        }
        cur = baseTypeNameView(cls->second.baseName);
    }
    return "";
}
E proxyAutoCreateCall(TLoweringContext& ctx, const std::string& owner,
                      const TNodePos& pos) {
    std::string symbol =
        "__aster_cn_t_new_proxy_" + hexPart(owner);
    ensureExternal(ctx, symbol, {}, Ty::Ptr, owner);
    E call = mkCall(symbol, pos);
    call->sourceName = owner;
    return call;
}

// ---------------------------------------------------------------------------
// P7e primitives with true classic-AST definitions: the pending-
// exception slot behind paired try/catch embedded blocks, the
// by-name event registry behind 订阅事件/定义事件 dispatch, and
// capture packs for Runnable-submit paired blocks. These are
// defined here (not in the APK bootstrap) so build-t ELF and
// build-t-apk share one semantics; only the Java-side submit /
// monitor / class-of operations are bootstrap externals.
// ---------------------------------------------------------------------------
E mkBinary(Expr::Kind kind, E a, E b, const TNodePos& pos) {
    E e = mkExpr(kind, pos);
    e->a = std::move(a);
    e->b = std::move(b);
    return e;
}
// Move-only element lists: std::initializer_list would copy the
// move-only Expr/Stmt nodes, so brace arguments construct these.
struct ExprList {
    std::vector<E> v;
    ExprList() = default;
    ExprList(std::vector<E>&& items) : v(std::move(items)) {}
    ExprList(E&& a) { v.push_back(std::move(a)); }
    ExprList(E&& a, E&& b) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
    }
    ExprList(E&& a, E&& b, E&& c) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
        v.push_back(std::move(c));
    }
    ExprList(E&& a, E&& b, E&& c, E&& d) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
        v.push_back(std::move(c));
        v.push_back(std::move(d));
    }
    ExprList(E&& a, E&& b, E&& c, E&& d, E&& f) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
        v.push_back(std::move(c));
        v.push_back(std::move(d));
        v.push_back(std::move(f));
    }
    // Six arguments: sendto/recvfrom (network primitives).
    ExprList(E&& a, E&& b, E&& c, E&& d, E&& f, E&& g) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
        v.push_back(std::move(c));
        v.push_back(std::move(d));
        v.push_back(std::move(f));
        v.push_back(std::move(g));
    }
};
struct StmtList {
    std::vector<Stmt> v;
    StmtList() = default;
    StmtList(std::vector<Stmt>&& items) : v(std::move(items)) {}
    StmtList(Stmt&& a) { v.push_back(std::move(a)); }
    StmtList(Stmt&& a, Stmt&& b) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
    }
    StmtList(Stmt&& a, Stmt&& b, Stmt&& c) {
        v.push_back(std::move(a));
        v.push_back(std::move(b));
        v.push_back(std::move(c));
    }
};
E mkCallArgs(const std::string& name, ExprList args,
             const TNodePos& pos) {
    E e = mkCall(name, pos);
    e->args = std::move(args.v);
    return e;
}
Stmt mkLetStmt(const std::string& name, Ty ty, E expr,
               const TNodePos& pos) {
    Stmt stmt = mkStmt(Stmt::Let, pos);
    stmt.name = name;
    stmt.ty = ty;
    stmt.isPtr = ty.k == Ty::Ptr;
    stmt.isBool = ty == Ty::Bool;
    stmt.expr = std::move(expr);
    return stmt;
}
Stmt mkAssignStmt(const std::string& name, E expr,
                  const TNodePos& pos) {
    Stmt stmt = mkStmt(Stmt::Assign, pos);
    stmt.name = name;
    stmt.expr = std::move(expr);
    return stmt;
}
Stmt mkExprStmt(E expr, const TNodePos& pos) {
    Stmt stmt = mkStmt(Stmt::Expr, pos);
    stmt.expr = std::move(expr);
    return stmt;
}
Stmt mkReturnStmt(E expr, const TNodePos& pos) {
    Stmt stmt = mkStmt(Stmt::Return, pos);
    stmt.expr = std::move(expr);
    return stmt;
}
Stmt mkIfStmt(E cond, StmtList thenBody, StmtList elseBody,
              const TNodePos& pos) {
    Stmt stmt = mkStmt(Stmt::If, pos);
    stmt.expr = std::move(cond);
    stmt.thenBody = std::move(thenBody.v);
    stmt.elseBody = std::move(elseBody.v);
    return stmt;
}
E mkBoolLit(bool value, const TNodePos& pos) {
    E e = mkNum(value ? 1 : 0, pos);
    e->boolLit = true;
    return e;
}
void addPrimitiveGlobal(TLoweringContext& ctx, const std::string& name,
                        Ty ty, uint32_t count = 1, bool tls = false) {
    if (!ctx.globalNames.insert(name)) return;
    Global global;
    global.name = name;
    global.ty = ty;
    global.tls = tls;
    global.align = tyAlign(ty);
    global.isBool = ty == Ty::Bool;
    if (count > 1) {
        global.isArray = true;
        global.count = count;
        global.dims = {count};
    }
    ctx.result.globals.push_back(std::move(global));
}
Function makePrimitive(const std::string& name, Ty ret,
                       const std::vector<std::pair<std::string, Ty>>& params,
                       const TNodePos& pos) {
    Function fn;
    fn.name = name;
    fn.sourceName = name;
    fn.line = pos.line;
    fn.col = pos.column;
    fn.retType = ret;
    fn.returnPtr = ret.k == Ty::Ptr;
    fn.returnBool = ret == Ty::Bool;
    for (const auto& param : params) addParam(fn, param.first, param.second);
    return fn;
}
void finishPrimitive(TLoweringContext& ctx, Function fn) {
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}
void ensureExcPrimitives(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.excPrimitivesDeclared) return;
    ctx.excPrimitivesDeclared = true;
    if (ctx.options.linuxTaskRuntime) {
        // Linux ELF: clone threads inherit TPIDR_EL0, so a TLS
        // exception slot would be one slot shared by every
        // coroutine/await worker (one worker's synchronous-call
        // exception could fail another's task). Key the slot by
        // tid instead: a small arena table of
        // [tid, pending, object, message] i64 entries, created
        // under a ticket lock, scanned linearly (thread count is
        // small; entries live for the program, arena rule). A
        // reused tid inherits a dead thread's entry; the sync
        // wrapper save/restore leaves worker entries clean.
        ensureArena(ctx, pos);
        addPrimitiveGlobal(ctx, "__aster_cn_t_exc_table", Ty::Ptr);
        addPrimitiveGlobal(ctx, "__aster_cn_t_exc_count", Ty::I64);
        addPrimitiveGlobal(ctx, "__aster_cn_t_exc_cap", Ty::I64);
        addPrimitiveGlobal(ctx, "__aster_cn_t_exc_lock_next",
                           Ty::I32);
        addPrimitiveGlobal(ctx, "__aster_cn_t_exc_lock_serving",
                           Ty::I32);
        auto addrOf = [&](const char* global) {
            E addr = mkExpr(Expr::AddrOf, pos);
            addr->a = mkVar(global, pos);
            return addr;
        };
        auto loadAt = [&](const char* base, int64_t off) {
            E add = mkBinary(Expr::Add, mkVar(base, pos),
                             mkNum(static_cast<uint64_t>(off), pos),
                             pos);
            return mkCallArgs("load_i64", {std::move(add)}, pos);
        };
        auto storeAt = [&](const char* base, int64_t off, E value) {
            E add = mkBinary(Expr::Add, mkVar(base, pos),
                             mkNum(static_cast<uint64_t>(off), pos),
                             pos);
            return mkExprStmt(
                mkCallArgs("store_i64",
                           {std::move(add),
                            mkCast(std::move(value), Ty::I64, pos)},
                           pos),
                pos);
        };
        auto lockAcquire = [&](std::vector<Stmt>& body) {
            body.push_back(mkLetStmt(
                "__aster_cn_t_exc_ticket", Ty::I32,
                mkBinary(Expr::Sub,
                         mkCallArgs("atomic_add_fetch_i32",
                                    {addrOf("__aster_cn_t_exc_lock_"
                                            "next"),
                                     mkNum(1, pos)},
                                    pos),
                         mkNum(1, pos), pos),
                pos));
            Stmt spin = mkStmt(Stmt::While, pos);
            spin.expr = mkBinary(
                Expr::Ne,
                mkCallArgs("atomic_load_i32",
                           {addrOf("__aster_cn_t_exc_lock_serving")},
                           pos),
                mkVar("__aster_cn_t_exc_ticket", pos), pos);
            body.push_back(std::move(spin));
        };
        auto lockRelease = [&]() {
            return mkExprStmt(
                mkCallArgs("atomic_store_i32",
                           {addrOf("__aster_cn_t_exc_lock_serving"),
                            mkBinary(Expr::Add,
                                     mkVar("__aster_cn_t_exc_ticket",
                                           pos),
                                     mkNum(1, pos), pos)},
                           pos),
                pos);
        };
        {
            Function fn = makePrimitive("__aster_cn_t_exc_slot",
                                        Ty::Ptr, {}, pos);
            fn.body.push_back(mkLetStmt(
                "__aster_cn_t_exc_tid", Ty::I64,
                mkCast(mkCall("__aster_cn_t_gettid", pos), Ty::I64,
                       pos),
                pos));
            lockAcquire(fn.body);
            fn.body.push_back(mkLetStmt("__aster_cn_t_exc_i",
                                        Ty::I64, mkNum(0, pos),
                                        pos));
            fn.body.push_back(mkLetStmt("__aster_cn_t_exc_entry",
                                        Ty::Ptr,
                                        mkCast(mkNum(0, pos),
                                               Ty::Ptr, pos),
                                        pos));
            {
                Stmt loop = mkStmt(Stmt::While, pos);
                loop.expr = mkBinary(
                    Expr::Lt, mkVar("__aster_cn_t_exc_i", pos),
                    mkVar("__aster_cn_t_exc_count", pos), pos);
                loop.thenBody.push_back(mkAssignStmt(
                    "__aster_cn_t_exc_entry",
                    mkCast(mkBinary(
                               Expr::Add,
                               mkCast(mkVar("__aster_cn_t_exc_table",
                                            pos),
                                      Ty::I64, pos),
                               mkBinary(Expr::Mul,
                                        mkVar("__aster_cn_t_exc_i",
                                              pos),
                                        mkNum(32, pos), pos),
                               pos),
                           Ty::Ptr, pos),
                    pos));
                {
                    Stmt hit = mkStmt(Stmt::If, pos);
                    hit.expr = mkBinary(
                        Expr::Eq,
                        loadAt("__aster_cn_t_exc_entry", 0),
                        mkVar("__aster_cn_t_exc_tid", pos), pos);
                    hit.thenBody.push_back(lockRelease());
                    hit.thenBody.push_back(mkReturnStmt(
                        mkVar("__aster_cn_t_exc_entry", pos), pos));
                    loop.thenBody.push_back(std::move(hit));
                }
                loop.thenBody.push_back(mkAssignStmt(
                    "__aster_cn_t_exc_i",
                    mkBinary(Expr::Add,
                             mkVar("__aster_cn_t_exc_i", pos),
                             mkNum(1, pos), pos),
                    pos));
                fn.body.push_back(std::move(loop));
            }
            {
                // if (count == cap) grow (16, then double)
                Stmt grow = mkStmt(Stmt::If, pos);
                grow.expr = mkBinary(
                    Expr::Eq, mkVar("__aster_cn_t_exc_count", pos),
                    mkVar("__aster_cn_t_exc_cap", pos), pos);
                grow.thenBody.push_back(mkLetStmt(
                    "__aster_cn_t_exc_newcap", Ty::I64,
                    mkNum(16, pos), pos));
                {
                    Stmt dbl = mkStmt(Stmt::If, pos);
                    dbl.expr = mkBinary(
                        Expr::Gt, mkVar("__aster_cn_t_exc_cap", pos),
                        mkNum(0, pos), pos);
                    dbl.thenBody.push_back(mkAssignStmt(
                        "__aster_cn_t_exc_newcap",
                        mkBinary(Expr::Mul,
                                 mkVar("__aster_cn_t_exc_cap", pos),
                                 mkNum(2, pos), pos),
                        pos));
                    grow.thenBody.push_back(std::move(dbl));
                }
                grow.thenBody.push_back(mkLetStmt(
                    "__aster_cn_t_exc_new", Ty::Ptr,
                    mkCallArgs("__aster_cn_t_alloc",
                               {mkBinary(Expr::Mul,
                                         mkVar("__aster_cn_t_exc_"
                                               "newcap",
                                               pos),
                                         mkNum(32, pos), pos)},
                               pos),
                    pos));
                grow.thenBody.push_back(
                    mkAssignStmt("__aster_cn_t_exc_i", mkNum(0, pos),
                                 pos));
                {
                    Stmt copy = mkStmt(Stmt::While, pos);
                    copy.expr = mkBinary(
                        Expr::Lt,
                        mkBinary(Expr::Mul,
                                 mkVar("__aster_cn_t_exc_i", pos),
                                 mkNum(8, pos), pos),
                        mkBinary(Expr::Mul,
                                 mkVar("__aster_cn_t_exc_count", pos),
                                 mkNum(32, pos), pos),
                        pos);
                    E src = mkBinary(
                        Expr::Add,
                        mkCast(mkVar("__aster_cn_t_exc_table", pos),
                               Ty::I64, pos),
                        mkBinary(Expr::Mul,
                                 mkVar("__aster_cn_t_exc_i", pos),
                                 mkNum(8, pos), pos),
                        pos);
                    E dst = mkBinary(
                        Expr::Add,
                        mkCast(mkVar("__aster_cn_t_exc_new", pos),
                               Ty::I64, pos),
                        mkBinary(Expr::Mul,
                                 mkVar("__aster_cn_t_exc_i", pos),
                                 mkNum(8, pos), pos),
                        pos);
                    copy.thenBody.push_back(mkExprStmt(
                        mkCallArgs("store_i64",
                                   {mkCast(std::move(dst), Ty::Ptr,
                                           pos),
                                    mkCallArgs(
                                        "load_i64",
                                        {mkCast(std::move(src),
                                                Ty::Ptr, pos)},
                                        pos)},
                                   pos),
                        pos));
                    copy.thenBody.push_back(mkAssignStmt(
                        "__aster_cn_t_exc_i",
                        mkBinary(Expr::Add,
                                 mkVar("__aster_cn_t_exc_i", pos),
                                 mkNum(1, pos), pos),
                        pos));
                    grow.thenBody.push_back(std::move(copy));
                }
                grow.thenBody.push_back(mkAssignStmt(
                    "__aster_cn_t_exc_table",
                    mkVar("__aster_cn_t_exc_new", pos), pos));
                grow.thenBody.push_back(mkAssignStmt(
                    "__aster_cn_t_exc_cap",
                    mkVar("__aster_cn_t_exc_newcap", pos), pos));
                fn.body.push_back(std::move(grow));
            }
            fn.body.push_back(mkAssignStmt(
                "__aster_cn_t_exc_entry",
                mkCast(mkBinary(
                           Expr::Add,
                           mkCast(mkVar("__aster_cn_t_exc_table",
                                        pos),
                                  Ty::I64, pos),
                           mkBinary(Expr::Mul,
                                    mkVar("__aster_cn_t_exc_count",
                                          pos),
                                    mkNum(32, pos), pos),
                           pos),
                       Ty::Ptr, pos),
                pos));
            fn.body.push_back(storeAt("__aster_cn_t_exc_entry", 0,
                                      mkVar("__aster_cn_t_exc_tid",
                                            pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 8, mkNum(0, pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 16, mkNum(0, pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 24, mkNum(0, pos)));
            fn.body.push_back(mkAssignStmt(
                "__aster_cn_t_exc_count",
                mkBinary(Expr::Add,
                         mkVar("__aster_cn_t_exc_count", pos),
                         mkNum(1, pos), pos),
                pos));
            fn.body.push_back(lockRelease());
            fn.body.push_back(mkReturnStmt(
                mkVar("__aster_cn_t_exc_entry", pos), pos));
            finishPrimitive(ctx, std::move(fn));
        }
        auto slotLet = [&](Function& fn) {
            fn.body.push_back(mkLetStmt(
                "__aster_cn_t_exc_entry", Ty::Ptr,
                mkCall("__aster_cn_t_exc_slot", pos), pos));
        };
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_is_pending", Ty::I32, {}, pos);
            slotLet(fn);
            fn.body.push_back(mkReturnStmt(
                mkCast(loadAt("__aster_cn_t_exc_entry", 8), Ty::I32,
                       pos),
                pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_object_peek", Ty::Ptr, {}, pos);
            slotLet(fn);
            fn.body.push_back(mkReturnStmt(
                mkCast(loadAt("__aster_cn_t_exc_entry", 16), Ty::Ptr,
                       pos),
                pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_message_get", Ty::Ptr, {}, pos);
            slotLet(fn);
            fn.body.push_back(mkReturnStmt(
                mkCast(loadAt("__aster_cn_t_exc_entry", 24), Ty::Ptr,
                       pos),
                pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_set_message", Ty::Void,
                {{"__aster_cn_t_msg", Ty::Ptr}}, pos);
            slotLet(fn);
            fn.body.push_back(storeAt("__aster_cn_t_exc_entry", 24,
                                      mkVar("__aster_cn_t_msg",
                                            pos)));
            fn.body.push_back(mkStmt(Stmt::Return, pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_set", Ty::Void,
                {{"__aster_cn_t_obj", Ty::Ptr}}, pos);
            slotLet(fn);
            fn.body.push_back(storeAt("__aster_cn_t_exc_entry", 16,
                                      mkVar("__aster_cn_t_obj",
                                            pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 8, mkNum(1, pos)));
            fn.body.push_back(mkStmt(Stmt::Return, pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_clear_pending", Ty::Void, {}, pos);
            slotLet(fn);
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 8, mkNum(0, pos)));
            fn.body.push_back(mkStmt(Stmt::Return, pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive("__aster_cn_t_exc_clear",
                                        Ty::Void, {}, pos);
            slotLet(fn);
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 8, mkNum(0, pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 16, mkNum(0, pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 24, mkNum(0, pos)));
            fn.body.push_back(mkStmt(Stmt::Return, pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive("__aster_cn_t_exc_take",
                                        Ty::Ptr, {}, pos);
            slotLet(fn);
            fn.body.push_back(mkLetStmt(
                "__aster_cn_t_obj", Ty::Ptr,
                mkCast(loadAt("__aster_cn_t_exc_entry", 16), Ty::Ptr,
                       pos),
                pos));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 8, mkNum(0, pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 16, mkNum(0, pos)));
            fn.body.push_back(
                storeAt("__aster_cn_t_exc_entry", 24, mkNum(0, pos)));
            fn.body.push_back(
                mkReturnStmt(mkVar("__aster_cn_t_obj", pos), pos));
            finishPrimitive(ctx, std::move(fn));
        }
        {
            Function fn = makePrimitive(
                "__aster_cn_t_exc_restore", Ty::Void,
                {{"__aster_cn_t_pending", Ty::I32},
                 {"__aster_cn_t_obj", Ty::Ptr},
                 {"__aster_cn_t_msg", Ty::Ptr}},
                pos);
            slotLet(fn);
            fn.body.push_back(storeAt(
                "__aster_cn_t_exc_entry", 8,
                mkVar("__aster_cn_t_pending", pos)));
            fn.body.push_back(storeAt("__aster_cn_t_exc_entry", 16,
                                      mkVar("__aster_cn_t_obj",
                                            pos)));
            fn.body.push_back(storeAt("__aster_cn_t_exc_entry", 24,
                                      mkVar("__aster_cn_t_msg",
                                            pos)));
            fn.body.push_back(mkStmt(Stmt::Return, pos));
            finishPrimitive(ctx, std::move(fn));
        }
        return;
    }
    // P7g: the pending-exception slot is thread-local. Await
    // workers run synchronous calls concurrently; a global slot
    // let one worker's exception fail another worker's task.
    addPrimitiveGlobal(ctx, "__aster_cn_t_exc_pending", Ty::I32, 1,
                       true);
    addPrimitiveGlobal(ctx, "__aster_cn_t_exc_object", Ty::Ptr, 1,
                       true);
    addPrimitiveGlobal(ctx, "__aster_cn_t_exc_message", Ty::Ptr, 1,
                       true);
    {
        Function fn = makePrimitive("__aster_cn_t_exc_is_pending",
                                    Ty::I32, {}, pos);
        fn.body.push_back(mkReturnStmt(
            mkVar("__aster_cn_t_exc_pending", pos), pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive("__aster_cn_t_exc_object_peek",
                                    Ty::Ptr, {}, pos);
        fn.body.push_back(mkReturnStmt(
            mkVar("__aster_cn_t_exc_object", pos), pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive("__aster_cn_t_exc_message_get",
                                    Ty::Ptr, {}, pos);
        fn.body.push_back(mkReturnStmt(
            mkVar("__aster_cn_t_exc_message", pos), pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive(
            "__aster_cn_t_exc_set_message", Ty::Void,
            {{"__aster_cn_t_msg", Ty::Ptr}}, pos);
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_message",
            mkVar("__aster_cn_t_msg", pos), pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive(
            "__aster_cn_t_exc_set", Ty::Void,
            {{"__aster_cn_t_obj", Ty::Ptr}}, pos);
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_object",
            mkVar("__aster_cn_t_obj", pos), pos));
        fn.body.push_back(mkAssignStmt("__aster_cn_t_exc_pending",
                                      mkNum(1, pos), pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        // Clear only the pending flag, keeping the object so a
        // catch segment can still read 取俘获异常.
        Function fn = makePrimitive(
            "__aster_cn_t_exc_clear_pending", Ty::Void, {}, pos);
        fn.body.push_back(mkAssignStmt("__aster_cn_t_exc_pending",
                                      mkNum(0, pos), pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive("__aster_cn_t_exc_clear",
                                    Ty::Void, {}, pos);
        fn.body.push_back(mkAssignStmt("__aster_cn_t_exc_pending",
                                      mkNum(0, pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_object",
            mkCast(mkNum(0, pos), Ty::Ptr, pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_message",
            mkCast(mkNum(0, pos), Ty::Ptr, pos), pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        // take: return the caught object and clear the slot, so a
        // catch segment that reads 取俘获异常 once cannot observe
        // a stale exception from an outer try afterwards.
        Function fn = makePrimitive("__aster_cn_t_exc_take",
                                    Ty::Ptr, {}, pos);
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_obj", Ty::Ptr,
            mkVar("__aster_cn_t_exc_object", pos), pos));
        fn.body.push_back(mkAssignStmt("__aster_cn_t_exc_pending",
                                      mkNum(0, pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_object",
            mkCast(mkNum(0, pos), Ty::Ptr, pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_message",
            mkCast(mkNum(0, pos), Ty::Ptr, pos), pos));
        fn.body.push_back(
            mkReturnStmt(mkVar("__aster_cn_t_obj", pos), pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive(
            "__aster_cn_t_exc_restore", Ty::Void,
            {{"__aster_cn_t_pending", Ty::I32},
             {"__aster_cn_t_obj", Ty::Ptr},
             {"__aster_cn_t_msg", Ty::Ptr}},
            pos);
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_pending",
            mkVar("__aster_cn_t_pending", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_object",
            mkVar("__aster_cn_t_obj", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_exc_message",
            mkVar("__aster_cn_t_msg", pos), pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
}

void ensureEventRegistry(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.eventRegistryDeclared) return;
    ctx.eventRegistryDeclared = true;
    // Capacity semantics unchanged (512 entries, overflow drops
    // the registration), but the four arrays are arena-allocated
    // on first registration instead of sitting in .bss: the
    // template carried 16 KiB of .bss for a registry a Toast
    // demo barely touches (2026-12-14). The globals are the
    // array base pointers (null until first register); lookups
    // bound by count, which stays 0 before allocation, so they
    // never dereference the null base. Arena memory is
    // zero-filled and never freed, same lifetime as .bss.
    ensureArena(ctx, pos);
    constexpr uint32_t kCapacity = 512;
    addPrimitiveGlobal(ctx, "__aster_cn_t_event_names", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_event_targets", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_event_selfs", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_event_fns", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_event_count", Ty::I32);
    // Index read/store through a base-pointer global.
    auto ptrIndexRead = [&](const std::string& name, E index) {
        E read = mkExpr(Expr::Index, pos);
        read->a = mkCast(mkVar(name, pos), tyPtrToElem(Ty::Ptr), pos);
        read->b = std::move(index);
        return read;
    };
    auto ptrIndexStore = [&](const std::string& name, E index,
                             E value) {
        Stmt store = mkStmt(Stmt::FieldAssign, pos);
        E access = mkExpr(Expr::Index, pos);
        access->a = mkCast(mkVar(name, pos), tyPtrToElem(Ty::Ptr), pos);
        access->b = std::move(index);
        store.idx = std::move(access);
        store.expr = std::move(value);
        return store;
    };
    Ty bytePtr = tyPtrToElem(Ty::U8);
    {
        Function fn = makePrimitive(
            "__aster_cn_t_str_eq", Ty::I32,
            {{"__aster_cn_t_a", bytePtr}, {"__aster_cn_t_b", bytePtr}},
            pos);
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Eq, mkVar("__aster_cn_t_a", pos),
                     mkNum(0, pos), pos),
            {mkIfStmt(
                mkBinary(Expr::Eq, mkVar("__aster_cn_t_b", pos),
                         mkNum(0, pos), pos),
                {mkReturnStmt(mkNum(1, pos), pos)},
                {mkReturnStmt(mkNum(0, pos), pos)}, pos)},
            {}, pos));
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Eq, mkVar("__aster_cn_t_b", pos),
                     mkNum(0, pos), pos),
            {mkReturnStmt(mkNum(0, pos), pos)}, {}, pos));
        fn.body.push_back(
            mkLetStmt("__aster_cn_t_i", Ty::I32, mkNum(0, pos), pos));
        Stmt loop = mkStmt(Stmt::While, pos);
        loop.expr = mkBoolLit(true, pos);
        auto byteAt = [&](const char* name) {
            E read = mkExpr(Expr::Index, pos);
            read->a = mkVar(name, pos);
            read->b = mkVar("__aster_cn_t_i", pos);
            return read;
        };
        loop.thenBody.push_back(mkIfStmt(
            mkBinary(Expr::Ne, byteAt("__aster_cn_t_a"),
                     byteAt("__aster_cn_t_b"), pos),
            {mkReturnStmt(mkNum(0, pos), pos)}, {}, pos));
        loop.thenBody.push_back(mkIfStmt(
            mkBinary(Expr::Eq, byteAt("__aster_cn_t_a"),
                     mkNum(0, pos), pos),
            {mkReturnStmt(mkNum(1, pos), pos)}, {}, pos));
        loop.thenBody.push_back(mkAssignStmt(
            "__aster_cn_t_i",
            mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                     mkNum(1, pos), pos),
            pos));
        fn.body.push_back(std::move(loop));
        fn.body.push_back(mkReturnStmt(mkNum(0, pos), pos));
        finishPrimitive(ctx, std::move(fn));
    }
    auto nameEq = [&](const std::string& indexVar) {
        E call = mkCall("__aster_cn_t_str_eq", pos);
        call->args.push_back(mkCast(
            ptrIndexRead("__aster_cn_t_event_names",
                         mkVar(indexVar, pos)),
            bytePtr, pos));
        call->args.push_back(
            mkCast(mkVar("__aster_cn_t_name", pos), bytePtr, pos));
        return mkBinary(Expr::Ne, std::move(call), mkNum(0, pos), pos);
    };
    {
        // register(name, target, self, fn): same (name,target)
        // replaces, different targets coexist. target is the
        // object whose 定义事件 fires; self is the subscriber
        // instance the handler body runs on (they differ for
        // 订阅事件 <变量>).
        Function fn = makePrimitive(
            "__aster_cn_t_event_register", Ty::Void,
            {{"__aster_cn_t_name", Ty::Ptr},
             {"__aster_cn_t_target", Ty::Ptr},
             {"__aster_cn_t_self", Ty::Ptr},
             {"__aster_cn_t_fn", Ty::Ptr}},
            pos);
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Or,
                     mkBinary(Expr::Eq,
                              mkVar("__aster_cn_t_name", pos),
                              mkNum(0, pos), pos),
                     mkBinary(Expr::Eq,
                              mkVar("__aster_cn_t_fn", pos),
                              mkNum(0, pos), pos),
                     pos),
            {mkStmt(Stmt::Return, pos)}, {}, pos));
        // First registration allocates the four arrays from the
        // arena; allocation failure drops the registration, the
        // same failure shape as a full registry.
        {
            StmtList alloc;
            for (const char* name :
                 {"__aster_cn_t_event_names",
                  "__aster_cn_t_event_targets",
                  "__aster_cn_t_event_selfs",
                  "__aster_cn_t_event_fns"})
                alloc.v.push_back(mkAssignStmt(
                    name,
                    mkCallArgs("__aster_cn_t_alloc",
                               {mkNum(kCapacity * 8, pos)}, pos),
                    pos));
            alloc.v.push_back(mkIfStmt(
                mkBinary(Expr::Eq,
                         mkVar("__aster_cn_t_event_names", pos),
                         mkNum(0, pos), pos),
                {mkStmt(Stmt::Return, pos)}, {}, pos));
            fn.body.push_back(mkIfStmt(
                mkBinary(Expr::Eq,
                         mkVar("__aster_cn_t_event_names", pos),
                         mkNum(0, pos), pos),
                std::move(alloc), {}, pos));
        }
        fn.body.push_back(
            mkLetStmt("__aster_cn_t_i", Ty::I32, mkNum(0, pos), pos));
        Stmt loop = mkStmt(Stmt::While, pos);
        loop.expr = mkBinary(Expr::Lt, mkVar("__aster_cn_t_i", pos),
                             mkVar("__aster_cn_t_event_count", pos),
                             pos);
        std::vector<Stmt> hit;
        hit.push_back(ptrIndexStore(
            "__aster_cn_t_event_selfs", mkVar("__aster_cn_t_i", pos),
            mkVar("__aster_cn_t_self", pos)));
        hit.push_back(ptrIndexStore(
            "__aster_cn_t_event_fns", mkVar("__aster_cn_t_i", pos),
            mkVar("__aster_cn_t_fn", pos)));
        hit.push_back(mkStmt(Stmt::Return, pos));
        loop.thenBody.push_back(mkIfStmt(
            mkBinary(
                Expr::And, nameEq("__aster_cn_t_i"),
                mkBinary(Expr::Eq,
                         ptrIndexRead(
                             "__aster_cn_t_event_targets",
                             mkVar("__aster_cn_t_i", pos)),
                         mkVar("__aster_cn_t_target", pos), pos),
                pos),
            std::move(hit), {}, pos));
        loop.thenBody.push_back(mkAssignStmt(
            "__aster_cn_t_i",
            mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                     mkNum(1, pos), pos),
            pos));
        fn.body.push_back(std::move(loop));
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Ge,
                     mkVar("__aster_cn_t_event_count", pos),
                     mkNum(kCapacity, pos), pos),
            {mkStmt(Stmt::Return, pos)}, {}, pos));
        fn.body.push_back(ptrIndexStore(
            "__aster_cn_t_event_names",
            mkVar("__aster_cn_t_event_count", pos),
            mkCast(mkVar("__aster_cn_t_name", pos), Ty::Ptr, pos)));
        fn.body.push_back(ptrIndexStore(
            "__aster_cn_t_event_targets",
            mkVar("__aster_cn_t_event_count", pos),
            mkVar("__aster_cn_t_target", pos)));
        fn.body.push_back(ptrIndexStore(
            "__aster_cn_t_event_selfs",
            mkVar("__aster_cn_t_event_count", pos),
            mkVar("__aster_cn_t_self", pos)));
        fn.body.push_back(ptrIndexStore(
            "__aster_cn_t_event_fns",
            mkVar("__aster_cn_t_event_count", pos),
            mkVar("__aster_cn_t_fn", pos)));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_event_count",
            mkBinary(Expr::Add,
                     mkVar("__aster_cn_t_event_count", pos),
                     mkNum(1, pos), pos),
            pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
    for (const char* which : {"fn", "self"}) {
        std::string array = std::string("__aster_cn_t_event_") +
                            (std::string(which) == "fn" ? "fns" : "selfs");
        Function fn = makePrimitive(
            std::string("__aster_cn_t_event_lookup_") + which, Ty::Ptr,
            {{"__aster_cn_t_name", Ty::Ptr},
             {"__aster_cn_t_target", Ty::Ptr}},
            pos);
        // Exact target first, then a target-less registration
        // (local events / class-level subscription). Never any
        // same-name handler: target isolation is the semantics.
        for (int pass = 0; pass < 2; ++pass) {
            std::string indexVar =
                "__aster_cn_t_i" + std::to_string(pass);
            fn.body.push_back(
                mkLetStmt(indexVar, Ty::I32, mkNum(0, pos), pos));
            Stmt loop = mkStmt(Stmt::While, pos);
            loop.expr = mkBinary(
                Expr::Lt, mkVar(indexVar, pos),
                mkVar("__aster_cn_t_event_count", pos), pos);
            E targetEq = pass == 0
                ? mkBinary(Expr::Eq,
                           ptrIndexRead(
                               "__aster_cn_t_event_targets",
                               mkVar(indexVar, pos)),
                           mkVar("__aster_cn_t_target", pos), pos)
                : mkBinary(Expr::Eq,
                           ptrIndexRead(
                               "__aster_cn_t_event_targets",
                               mkVar(indexVar, pos)),
                           mkNum(0, pos), pos);
            std::vector<Stmt> hit;
            hit.push_back(mkReturnStmt(
                ptrIndexRead(array, mkVar(indexVar, pos)),
                pos));
            loop.thenBody.push_back(mkIfStmt(
                mkBinary(Expr::And, nameEq(indexVar),
                         std::move(targetEq), pos),
                std::move(hit), {}, pos));
            loop.thenBody.push_back(mkAssignStmt(
                indexVar,
                mkBinary(Expr::Add, mkVar(indexVar, pos),
                         mkNum(1, pos), pos),
                pos));
            fn.body.push_back(std::move(loop));
        }
        fn.body.push_back(
            mkReturnStmt(mkCast(mkNum(0, pos), Ty::Ptr, pos), pos));
        finishPrimitive(ctx, std::move(fn));
    }
}

void ensureCapturePack(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.capturePackDeclared) return;
    ctx.capturePackDeclared = true;
    ensureArena(ctx, pos);
    Ty i64Ptr = tyPtrToElem(Ty::I64);
    {
        Function fn = makePrimitive(
            "__aster_cn_t_capture_pack", Ty::Ptr,
            {{"__aster_cn_t_n", Ty::I64}}, pos);
        E bytes = mkBinary(
            Expr::Mul,
            mkBinary(Expr::Add, mkVar("__aster_cn_t_n", pos),
                     mkNum(1, pos), pos),
            mkNum(8, pos), pos);
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_base", i64Ptr,
            mkCast(mkCallArgs("__aster_cn_t_alloc",
                              {std::move(bytes)}, pos),
                   i64Ptr, pos),
            pos));
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Eq, mkVar("__aster_cn_t_base", pos),
                     mkNum(0, pos), pos),
            {mkReturnStmt(mkCast(mkNum(0, pos), Ty::Ptr, pos), pos)},
            {}, pos));
        Stmt store = mkStmt(Stmt::FieldAssign, pos);
        E access = mkExpr(Expr::Index, pos);
        access->a = mkVar("__aster_cn_t_base", pos);
        access->b = mkNum(0, pos);
        store.idx = std::move(access);
        store.expr = mkVar("__aster_cn_t_n", pos);
        fn.body.push_back(std::move(store));
        fn.body.push_back(mkReturnStmt(
            mkCast(mkVar("__aster_cn_t_base", pos), Ty::Ptr, pos),
            pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive(
            "__aster_cn_t_capture_set", Ty::Void,
            {{"__aster_cn_t_pack", Ty::Ptr},
             {"__aster_cn_t_i", Ty::I64},
             {"__aster_cn_t_bits", Ty::I64}},
            pos);
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Eq, mkVar("__aster_cn_t_pack", pos),
                     mkNum(0, pos), pos),
            {mkStmt(Stmt::Return, pos)}, {}, pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_slots", i64Ptr,
            mkCast(mkVar("__aster_cn_t_pack", pos), i64Ptr, pos),
            pos));
        Stmt store = mkStmt(Stmt::FieldAssign, pos);
        E access = mkExpr(Expr::Index, pos);
        access->a = mkVar("__aster_cn_t_slots", pos);
        access->b = mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                             mkNum(1, pos), pos);
        store.idx = std::move(access);
        store.expr = mkVar("__aster_cn_t_bits", pos);
        fn.body.push_back(std::move(store));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        finishPrimitive(ctx, std::move(fn));
    }
    {
        Function fn = makePrimitive(
            "__aster_cn_t_capture_get", Ty::I64,
            {{"__aster_cn_t_pack", Ty::Ptr},
             {"__aster_cn_t_i", Ty::I64}},
            pos);
        fn.body.push_back(mkIfStmt(
            mkBinary(Expr::Eq, mkVar("__aster_cn_t_pack", pos),
                     mkNum(0, pos), pos),
            {mkReturnStmt(mkNum(0, pos), pos)}, {}, pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_slots", i64Ptr,
            mkCast(mkVar("__aster_cn_t_pack", pos), i64Ptr, pos),
            pos));
        E read = mkExpr(Expr::Index, pos);
        read->a = mkVar("__aster_cn_t_slots", pos);
        read->b = mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                           mkNum(1, pos), pos);
        fn.body.push_back(mkReturnStmt(std::move(read), pos));
        finishPrimitive(ctx, std::move(fn));
    }
}

void ensureEmbeddedExternals(TLoweringContext& ctx,
                             const TNodePos& pos) {
    if (ctx.embeddedExternalsDeclared) return;
    ctx.embeddedExternalsDeclared = true;
    // Bootstrap-supplied in APK builds (JNI); placeholder-trapped
    // only under the explicit --placeholder-externals switch in
    // ELF builds, fail-closed without it.
    // Submit externals are per-kind
    // (__aster_cn_t_submit_<kind>, declared on demand at the
    // call site by ensureSubmitExternal): the kind is a
    // compile-time constant everywhere, and per-kind symbols
    // let gc-sections prune submission paths a program never
    // uses instead of shipping all eight in one dispatcher.
    ensureExternal(ctx, "__aster_cn_t_join_thread", {Ty::Ptr},
                   Ty::Void, "等待新线程执行完毕");
    ensureExternal(ctx, "__aster_cn_t_monitor_enter", {Ty::Ptr},
                   Ty::Void, "线程锁");
    ensureExternal(ctx, "__aster_cn_t_monitor_exit", {Ty::Ptr},
                   Ty::Void, "结束线程锁");
    ensureExternal(ctx, "__aster_cn_t_class_of", {Ty::string()},
                   Ty::Ptr, "取指定Java类");
    (void)pos;
}

// Per-kind submit external (see ensureEmbeddedExternals).
void ensureSubmitExternal(TLoweringContext& ctx, int kind) {
    ensureExternal(ctx,
                   "__aster_cn_t_submit_" + std::to_string(kind),
                   {Ty::Ptr, Ty::Ptr, Ty::Ptr, Ty::Ptr},
                   Ty::Ptr, "嵌入式提交");
}

// 对象/变体型 slot representation (template device crash,
// 2026-12-13): an 对象 value is a jobject (java/lang/Object),
// while 文本 is a native char* and scalars are native bits.
// convertValue is the one place the source type is still known,
// so the crossing conversions are emitted there and supplied by
// the APK bootstrap (JNI), like the embedded externals above:
// placeholder-trapped only under --placeholder-externals in ELF
// builds, fail-closed without it. Kind codes for box/unbox:
// int family 0=Integer 1=Long 2=Boolean 3=Character 4=Byte
// 5=Short; float family 0=Float 1=Double.
void ensureObjectConversionExternals(TLoweringContext& ctx) {
    ensureExternal(ctx, "__aster_cn_t_text_to_object", {Ty::Ptr},
                   Ty::Ptr, "文本到对象");
    ensureExternal(ctx, "__aster_cn_t_object_to_text", {Ty::Ptr},
                   Ty::Ptr, "对象到文本");
    ensureExternal(ctx, "__aster_cn_t_box_int", {Ty::I64, Ty::I32},
                   Ty::Ptr, "整数装箱");
    ensureExternal(ctx, "__aster_cn_t_box_float", {Ty::F64, Ty::I32},
                   Ty::Ptr, "小数装箱");
    ensureExternal(ctx, "__aster_cn_t_unbox_int", {Ty::Ptr, Ty::I32},
                   Ty::I64, "整数拆箱");
    ensureExternal(ctx, "__aster_cn_t_unbox_float",
                   {Ty::Ptr, Ty::I32}, Ty::F64, "小数拆箱");
    // 对象[] crossing (14 [Ljava/lang/Object; leaves, FIX-LOG
    // deviation): a native 对象[] is a 16-byte-header heap array,
    // not a jobject; storing it into an 对象 slot (复制数组's
    // 源数组: 对象) or reading an 对象 slot back as 对象[]
    // converts through the bootstrap like the scalar crossings.
    ensureExternal(ctx, "__aster_cn_t_object_array_to_object",
                   {Ty::Ptr}, Ty::Ptr, "对象数组到对象");
    ensureExternal(ctx, "__aster_cn_t_object_to_object_array",
                   {Ty::Ptr}, Ty::Ptr, "对象到对象数组");
}

} // namespace

namespace {

// ---------------------------------------------------------------------------
// Expression lowering (E-01..E-15)
// ---------------------------------------------------------------------------

int64_t parseIntLiteral(const TExpr& e, bool& ok) {
    ok = true;
    std::string text;
    for (char c : e.literalText)
        if (c != '_') text += c;
    // Strip suffixes L/l/U/u.
    while (!text.empty() &&
           (text.back() == 'L' || text.back() == 'l' || text.back() == 'U' ||
            text.back() == 'u'))
        text.pop_back();
    if (text.empty()) { ok = false; return 0; }
    char* end = nullptr;
    long long value;
    if (text.size() > 2 && text[0] == '0' &&
        (text[1] == 'x' || text[1] == 'X'))
        value = std::strtoll(text.c_str() + 2, &end, 16);
    else if (text.size() > 1 && text[0] == '0' &&
             std::isdigit(static_cast<unsigned char>(text[1])))
        value = std::strtoll(text.c_str(), &end, 8); // octal 077
    else
        value = std::strtoll(text.c_str(), &end, 10);
    if (end && *end != '\0') ok = false;
    return static_cast<int64_t>(value);
}

// Known static-constant integer value (for 假如 case labels, S-06):
// search own class, then @全局类 classes, for a 常量 with a literal
// initializer. Returns false when not a compile-time constant here.
bool constIntValue(TLoweringContext& ctx, const std::string& name,
                   int64_t& out) {
    std::vector<std::string> owners;
    if (!ctx.frame.className.empty()) owners.push_back(ctx.frame.className);
    if (const auto* gm = ctx.globalOwners(name))
        for (const auto& entry : *gm) owners.push_back(entry);
    for (const auto& owner : owners) {
        const TFieldInfo* field = findField(ctx, owner, name);
        if (field && field->isConst && field->decl && field->decl->hasInit &&
            field->decl->init &&
            field->decl->init->kind == TExprKind::Literal &&
            (field->decl->init->literalKind == TLiteralKind::Int ||
             field->decl->init->literalKind == TLiteralKind::Long)) {
            bool ok = false;
            out = parseIntLiteral(*field->decl->init, ok);
            return ok;
        }
    }
    return false;
}

// P5 R6: calling an @异步方法 yields 任务<T> (T = declared result
// type, 空 when omitted); other calls yield their return type.
std::string asyncCallType(const TMethodInfo& m) {
    if (!m.async) return m.returnTypeName;
    return "任务<" +
           (m.returnTypeName.empty() ? std::string("空")
                                     : m.returnTypeName) +
           ">";
}
std::string typeOfExpr(TLoweringContext& ctx, const TExprPtr& e) {
    if (!e) return "";
    switch (e->kind) {
    case TExprKind::Literal:
        switch (e->literalKind) {
        case TLiteralKind::Int: return "整数";
        case TLiteralKind::Long: return "长整数";
        case TLiteralKind::Float: return "单精度小数";
        case TLiteralKind::Double: return "小数";
        case TLiteralKind::Char: return "字符";
        case TLiteralKind::String:
        case TLiteralKind::LongString: return "文本";
        case TLiteralKind::Bool: return "逻辑型";
        case TLiteralKind::Null: return "空";
        }
        return "";
    case TExprKind::This: return ctx.frame.className;
    case TExprKind::Super: {
        auto cls = ctx.classes.find(ctx.frame.className);
        return cls == ctx.classes.end() ? "" : cls->second.baseName;
    }
    case TExprKind::Name: {
        auto local = ctx.frame.locals.find(e->name);
        if (local != ctx.frame.locals.end()) return local->second;
        if (const TFieldInfo* f =
                findField(ctx, ctx.frame.className, e->name))
            return f->typeName;
        if (const TPropInfo* p =
                findProp(ctx, ctx.frame.className, e->name, true))
            return p->typeName;
        auto parts = splitDots(e->name);
        if (parts.size() == 2) {
            if (const TFieldInfo* f = findField(ctx, parts[0], parts[1]))
                return f->typeName;
            if (const TPropInfo* p = findProp(ctx, parts[0], parts[1], true))
                return p->typeName;
        }
        if (ctx.classes.count(e->name)) return e->name; // class qualifier
        return "";
    }
    case TExprKind::Field: {
        std::string objType = typeOfExpr(ctx, e->object);
        if (e->object && e->object->kind == TExprKind::Name &&
            ctx.classes.count(e->object->name))
            objType = e->object->name;
        if (const TFieldInfo* f = findField(ctx, objType, e->name))
            return f->typeName;
        if (const TPropInfo* p = findProp(ctx, objType, e->name, true))
            return p->typeName;
        if (e->name == "长度" || e->name == "大小") return "整数";
        if (baseTypeNameView(objType) == "任务") {
            if (e->name == "是否完成" || e->name == "是否成功" ||
                e->name == "是否取消")
                return "逻辑型";
            if (e->name == "错误码") return "整数";
            if (e->name == "错误信息") return "文本";
        }
        return "";
    }
    case TExprKind::Call: {
        if (e->object && e->object->kind == TExprKind::Name) {
            const std::string& callee = e->object->name;
            if (callee == "取数组长度") return "整数";
            // Linux 基本库 container primitives: 取成员/取值 answer
            // the enclosing method's element type (their only
            // library use is the template method return), 长度
            // answers 整数. Without this the return conversion
            // placeholder-casts, which is an illegal bool->bool
            // cast for 逻辑型 elements.
            if ((callee == "Linux容器取成员" ||
                 callee == "Linux哈希取值") &&
                !findMethod(ctx, ctx.frame.className, callee,
                            e->args.size()))
                return ctx.frame.returnTypeName;
            if (callee == "Linux容器长度" &&
                !findMethod(ctx, ctx.frame.className, callee,
                            e->args.size()))
                return "整数";
            if (callee == "延迟任务" &&
                !findMethod(ctx, ctx.frame.className, callee,
                            e->args.size()))
                return "任务<空>";
            if (const TMethodInfo* m = findMethod(
                    ctx, ctx.frame.className, callee, e->args.size()))
                return asyncCallType(*m);
            if (const auto* gm = ctx.globalOwners(callee))
                for (const auto& owner : *gm)
                if (const TMethodInfo* m =
                        findMethod(ctx, owner, callee, e->args.size()))
                    return asyncCallType(*m);
            auto parts = splitDots(callee);
            if (parts.size() == 2)
                if (const TMethodInfo* m =
                        findMethod(ctx, parts[0], parts[1], e->args.size()))
                    return asyncCallType(*m);
        }
        if (e->object && e->object->kind == TExprKind::Field) {
            std::string objType = typeOfExpr(ctx, e->object->object);
            if (e->object->object &&
                e->object->object->kind == TExprKind::Name &&
                ctx.classes.count(e->object->object->name))
                objType = e->object->object->name;
            if (baseTypeNameView(objType) == "任务") {
                if (e->object->name == "取消") return "逻辑型";
                return "";
            }
            if (baseTypeNameView(objType) == "任务组") {
                if (e->object->name == "全部完成") return "任务<空>";
                return "";
            }
            if (const TMethodInfo* m = findMethod(
                    ctx, objType, e->object->name, e->args.size()))
                return asyncCallType(*m);
            if (e->object->name == "为空" || e->object->name == "是否为空")
                return "逻辑型";
        }
        return "";
    }
    case TExprKind::Index: {
        std::string objType = typeOfExpr(ctx, e->object);
        if (const TMethodInfo* m = findOperator(ctx, objType, "[]"))
            return m->returnTypeName;
        return elemTypeName(objType);
    }
    case TExprKind::Create: {
        std::string rendered = renderTypeName(e->type);
        auto enclosing = ctx.classes.find(ctx.frame.className);
        if (enclosing != ctx.classes.end())
            rendered = substType(enclosing->second,
                                 std::move(rendered));
        return rendered;
    }
    case TExprKind::Cast: return renderTypeName(e->type);
    case TExprKind::Belongs: return "逻辑型";
    case TExprKind::Binary: {
        if (e->op == "==" || e->op == "!=" || e->op == "<" || e->op == ">" ||
            e->op == "<=" || e->op == ">=" || e->op == "且" ||
            e->op == "或" || e->op == "&&" || e->op == "||")
            return "逻辑型";
        std::string left = typeOfExpr(ctx, e->object);
        if (const TMethodInfo* m = findOperator(ctx, left, e->op))
            return m->returnTypeName;
        std::string right = typeOfExpr(ctx, e->rhs);
        if (e->op == "+" &&
            (isStringTypeName(baseTypeNameView(left)) ||
             isStringTypeName(baseTypeNameView(right))))
            return "文本";
        if (left == "小数" || right == "小数") return "小数";
        if (left == "单精度小数" || right == "单精度小数")
            return "单精度小数";
        if (left == "长整数" || right == "长整数") return "长整数";
        return left.empty() ? right : left;
    }
    case TExprKind::Unary:
        if (e->op == "!") return "逻辑型";
        return typeOfExpr(ctx, e->object);
    case TExprKind::Assign: return typeOfExpr(ctx, e->rhs);
    case TExprKind::Await: {
        std::string operand = typeOfExpr(ctx, e->object);
        if (baseTypeNameView(operand) == "任务") {
            size_t lt = operand.find('<');
            size_t gt = operand.rfind('>');
            if (lt != std::string::npos && gt != std::string::npos &&
                gt > lt + 1)
                return operand.substr(lt + 1, gt - lt - 1);
            return "空";
        }
        return operand;
    }
    case TExprKind::ArrayLiteral:
        if (!e->elements.empty())
            return typeOfExpr(ctx, e->elements[0]) + "[]";
        return "";
    default: return "";
    }
}

// Parameter type name: the declared type, else the type of a
// literal default (`渲染类型=0` in 组件/安卓_文本框类组件.t:328
// is an 整数, later passed to an 整数 parameter), else 对象.
// A null default carries no type and stays 对象.
std::string paramTypeNameOf(TLoweringContext& ctx, const TParam& param) {
    if (param.hasType) return renderTypeName(param.type);
    if (param.hasDefault && param.defaultExpr &&
        param.defaultExpr->kind == TExprKind::Literal &&
        param.defaultExpr->literalKind != TLiteralKind::Null) {
        std::string inferred = typeOfExpr(ctx, param.defaultExpr);
        if (!inferred.empty()) return inferred;
    }
    return "对象";
}

// Receiver upcast for a member defined on `owner` but reached
// through a subclass receiver (`本对象.适配器 = ...` in
// 组件/安卓_列表框类组件.t:213, property writer on the base
// 适配器组件): the classic AST wants ptr<owner> exactly, as
// callMethod already casts method receivers. Property read/write
// sites share this so they cannot drift from method calls.
// Proxy scalar receiver -> ptr `this` (P6 fifth segment). Float
// receivers go through i64 (the backend rejects float->ptr
// casts); the placeholder code leaf traps and ignores `this`
// today, P7 inline semantics use #this at its scalar type.
// The receiver crosses at its scalar Ty (see scalarReceiverTy);
// a receiver already at that type needs no cast (same-type casts
// are rejected downstream), a merely numeric one converts.
E castProxyScalarReceiver(TLoweringContext& ctx, E receiver,
                          const std::string& receiverType,
                          const std::string& owner,
                          const TNodePos& pos) {
    return convertValue(ctx, std::move(receiver), receiverType,
                        owner, pos);
}
E castReceiverToOwner(TLoweringContext& ctx, const std::string& owner,
                      const std::string& receiverType, E receiver,
                      const TNodePos& pos) {
    auto ownerCls = ctx.classes.find(owner);
    if (ownerCls != ctx.classes.end() && ownerCls->second.sid >= 0 &&
        baseTypeNameView(receiverType) != owner)
        return mkCast(std::move(receiver),
                      Ty::ptrTo(ownerCls->second.sid), pos);
    if (ownerCls != ctx.classes.end() && ownerCls->second.sid < 0) {
        // Scalar proxy owner: receiver crosses at its scalar Ty,
        // same as callMethod.
        Ty scalar;
        if (scalarReceiverTy(baseTypeNameView(owner), scalar))
            return castProxyScalarReceiver(ctx, std::move(receiver),
                                           receiverType, owner, pos);
        if (isStringTypeName(baseTypeNameView(receiverType)))
            return mkCast(std::move(receiver), Ty::Ptr, pos);
    }
    return receiver;
}

// ---------------------------------------------------------------------------
// Implicit actions: record, then expand (t_implicit_action.h).
//
// Every hidden conversion / argument fill .t lowering performs is
// first planned into a TImplicitAction / TImplicitArgPlan record
// and then expanded from that record alone. The planner owns all
// predicates and their order; the expander owns all emission
// (calls, casts, external registration). Call sites keep the old
// convertValue / lowerCallArgs shapes, which are now plan+expand
// pairs, so a future pass can plan a whole call up front and
// expand it later without re-deciding anything.
// ---------------------------------------------------------------------------

// Plan the conversion of a value of `srcType` crossing into
// `targetType` at the hidden sites: initialization, assignment,
// argument passing, return, explicit `:` cast
// (T-OPERATOR-SPEC.md §3.2). Property writes are handled before
// this is consulted (OP-6: T-07 first). Planning emits nothing;
// resolveTy may still note an unresolved type / monomorphize a
// generic target exactly where the old interleaved code did, and
// the resolved Ty rides in the record so expansion never resolves
// twice.
TImplicitAction planImplicitConversion(TLoweringContext& ctx,
                                       const std::string& srcType,
                                       const std::string& targetType,
                                       const TNodePos& pos) {
    TImplicitAction action;
    action.srcType = srcType;
    action.targetType = targetType;
    action.line = pos.line;
    action.column = pos.column;
    auto done = [&](TImplicitActionKind kind) {
        action.kind = kind;
        ctx.recordImplicit(tImplicitActionKindName(kind));
        return action;
    };
    if (targetType.empty() || srcType == targetType)
        return done(TImplicitActionKind::Identity);
    const std::string srcBase = baseTypeName(srcType);
    const std::string targetBase = baseTypeName(targetType);
    // Same base name is identity only at the same array depth:
    // 对象[] -> 对象 (结绳_数组操作 复制数组(数组1, ...) with
    // 源数组: 对象, exposed when JVM_基本类型 defined 对象)
    // still needs the pointer cast below.
    if (srcBase == targetBase &&
        isArrayTypeName(srcType) == isArrayTypeName(targetType))
        return done(TImplicitActionKind::Identity);
    // `=` operator conversion on the target class (static, no
    // receiver) wins over @隐式操作("cast") (OP-7: `=` first).
    // The source only has to be assignable to the conversion
    // parameter, not spelled identically (device SIGSEGV
    // 2026-12-19, insert probe both carriers' shape): a 文本
    // literal assigned to 可扩展文本构建器 missed its
    // `=(初始字符串 : 字符串)` operator (文本 : 字符串, exact
    // base-name match failed), fell through to the ptr-cast
    // below, and the native char* rode the proxy slot raw --
    // the holder leaf then packed it as the
    // SpannableStringBuilder jobject and ART faulted in
    // DecodeGlobalJObject. 文本构建器 has the same shape.
    // A source already assignable to the target itself keeps
    // the upcast below (aliasing), never a construction copy.
    if (isClassType(ctx, targetBase) && srcType != "空" &&
        !isSubclassOf(ctx, srcBase, targetBase)) {
        auto assignableToParam = [&](const std::string& paramType) {
            const std::string paramBase = baseTypeName(paramType);
            return paramBase == srcBase ||
                   isSubclassOf(ctx, srcBase, paramBase) ||
                   (isStringTypeName(srcBase) &&
                    isStringTypeName(paramBase));
        };
        // A merely-assignable source crosses into the parameter
        // representation by cast (subclass ptr -> base ptr,
        // 文本 -> 字符串 string): the classic AST call checker
        // wants the parameter Ty exactly. Exact matches keep
        // the old uncast shape, byte for byte.
        auto noteParamCast = [&](const std::string& paramType) {
            if (baseTypeNameView(paramType) != srcBase) {
                action.detail = paramType;
                action.targetTy = resolveTy(ctx, paramType, pos);
                action.hasTargetTy = true;
            }
        };
        if (const TMethodInfo* conv = findOperator(ctx, targetBase, "=")) {
            if (!conv->paramTypeNames.empty() &&
                assignableToParam(conv->paramTypeNames[0])) {
                action.symbol = conv->symbol;
                noteParamCast(conv->paramTypeNames[0]);
                return done(TImplicitActionKind::AssignConstruct);
            }
        }
        auto cls = ctx.classes.find(targetBase);
        if (cls != ctx.classes.end())
            for (const auto& entry : cls->second.methods)
                for (const auto& m : entry.second)
                    if (m.decl && hasAnn(m.decl->annotations, "隐式操作") &&
                        !m.paramTypeNames.empty() &&
                        assignableToParam(m.paramTypeNames[0])) {
                        action.symbol = m.symbol;
                        noteParamCast(m.paramTypeNames[0]);
                        return done(TImplicitActionKind::UserCast);
                    }
    }
    // 对象/变体型 slot crossing (template device crash
    // 2026-12-13): the slot holds a jobject, so a native 文本
    // char* or scalar bits stored raw crash ART DecodeGlobal
    // when a leaf packs the slot as Ljava/lang/Object;
    // (安卓环境.弹出提示(内容: 对象) called with a string
    // literal). Convert here, where the source type is known;
    // the reverse conversions keep tag-style read-back
    // (标记: 对象 = "x"; 文本 s = 标记) working. 指针 keeps
    // native-pointer semantics and is not converted.
    {
        auto isObjectSlot = [](const std::string& base) {
            return base == "对象" || base == "Object" ||
                   base == "变体型";
        };
        const bool srcObject = isObjectSlot(srcBase) &&
                               !isArrayTypeName(srcType);
        const bool targetObject = isObjectSlot(targetBase) &&
                                  !isArrayTypeName(targetType);
        // 对象[] <-> 对象: the array body itself crosses (the
        // elements already crossed when stored into the 对象[]
        // slots). Without this the native array pointer rides
        // the Object slot raw and ART DecodeGlobal dereferences
        // the array header/elements as an indirect reference --
        // the same crash shape as the 文本 literal, through
        // 复制数组(数组1, ...) / 截取数组's arraycopy leaf.
        // 对象[] -> 对象[] stays identity (native form both
        // sides; the leaf pack converts at the descriptor).
        if (targetObject && isObjectSlot(srcBase) &&
            isArrayTypeName(srcType) &&
            !isArrayTypeName(elemTypeName(srcType)))
            return done(TImplicitActionKind::ObjectArrayToObject);
        if (srcObject && isObjectSlot(targetBase) &&
            isArrayTypeName(targetType) &&
            !isArrayTypeName(elemTypeName(targetType))) {
            action.targetTy = resolveTy(ctx, targetType, pos);
            action.hasTargetTy = true;
            return done(TImplicitActionKind::ObjectToObjectArray);
        }
        if (targetObject && isStringTypeName(srcBase) &&
            !isArrayTypeName(srcType))
            return done(TImplicitActionKind::TextToObject);
        if (srcObject && isStringTypeName(targetBase) &&
            !isArrayTypeName(targetType)) {
            action.targetTy = Ty::string();
            action.hasTargetTy = true;
            return done(TImplicitActionKind::ObjectToText);
        }
        // Box/unbox kind codes: int family 0=Integer 1=Long
        // 2=Boolean 3=Character 4=Byte 5=Short; float family
        // 0=Float 1=Double (detail="float" picks the family).
        auto scalarKind = [](const std::string& base) {
            if (base == "长整数" || base == "长整型" || base == "long")
                return 1;
            if (base == "逻辑型" || base == "布尔" || base == "bool" ||
                base == "boolean")
                return 2;
            if (base == "字符" || base == "char") return 3;
            if (base == "字节" || base == "byte") return 4;
            if (base == "短整数" || base == "short") return 5;
            return 0;
        };
        if (targetObject && isNumericTypeName(srcBase) &&
            !isArrayTypeName(srcType)) {
            Ty srcTy;
            isBuiltinScalar(srcBase, srcTy);
            if (tyIsFloat(srcTy)) {
                action.detail = "float";
                action.aux = srcTy == Ty::F32 ? 0 : 1;
            } else {
                action.aux = scalarKind(srcBase);
            }
            return done(TImplicitActionKind::BoxScalar);
        }
        if (srcObject && isNumericTypeName(targetBase) &&
            !isArrayTypeName(targetType)) {
            Ty targetTy;
            isBuiltinScalar(targetBase, targetTy);
            action.targetTy = targetTy;
            action.hasTargetTy = true;
            if (tyIsFloat(targetTy)) {
                action.detail = "float";
                action.aux = targetTy == Ty::F32 ? 0 : 1;
            } else {
                action.aux = scalarKind(targetBase);
            }
            return done(TImplicitActionKind::UnboxScalar);
        }
    }
    // Class instance into a 文本/字符串 slot (device round
    // 2026-12-19, insert probe): [[TD-INSERT5 text=]] + 构建器
    // ptr-cast the SpannableStringBuilder jobject to char*
    // and the concat copied jobject bytes as text. The slot
    // representation is a native char*, so a proxy/peer
    // instance crosses through object-to-text (peer half
    // resolved, toString; unnoted values fail closed to
    // empty there), like 对象 above. String-family sources
    // already are char*; numeric/bool/char and value-typed
    // sources keep their scalar paths below.
    if (isStringTypeName(targetBase) &&
        !isArrayTypeName(targetType) &&
        isClassType(ctx, srcBase) &&
        !isArrayTypeName(srcType) &&
        !isStringTypeName(srcBase) &&
        !isNumericTypeName(srcBase) &&
        srcBase != "逻辑型" && srcBase != "字符") {
        auto srcCls = ctx.classes.find(srcBase);
        if (srcCls == ctx.classes.end() ||
            srcCls->second.valueTypeName.empty()) {
            action.targetTy = Ty::string();
            action.hasTargetTy = true;
            return done(TImplicitActionKind::ObjectToText);
        }
    }
    // Upcast to a base class / to 对象. A peer/proxy instance
    // upcast to 对象 keeps its native/proxy representation; the
    // leaf pack resolves a peer native half to its Java half
    // (p7_java_of_native) at the Object slot.
    if (isClassType(ctx, srcBase) &&
        (targetBase == "对象" || isSubclassOf(ctx, srcBase, targetBase))) {
        action.targetTy = resolveTy(ctx, targetType, pos);
        action.hasTargetTy = true;
        return done(TImplicitActionKind::Upcast);
    }
    // Numeric / bool / char conversion.
    if (isNumericTypeName(srcBase) && isNumericTypeName(targetBase)) {
        action.targetTy = resolveTy(ctx, targetType, pos);
        action.hasTargetTy = true;
        return done(TImplicitActionKind::NumericCast);
    }
    // Scalar into a non-对象 class-typed slot: placeholder
    // pointer cast (no Java representation is known for the
    // target class here).
    if (isNumericTypeName(srcBase) || srcBase == "逻辑型" ||
        srcBase == "字符") {
        Ty targetTy = resolveTy(ctx, targetType, pos);
        if (targetTy.k == Ty::Ptr) {
            action.targetTy = targetTy;
            action.hasTargetTy = true;
            return done(TImplicitActionKind::ScalarToPtr);
        }
    }
    // Cross-file placeholder source: cast to the target type so the
    // classic AST stays well-typed (TD-F-301 note already recorded).
    Ty srcBuiltin;
    if (srcType.empty() ||
        (!isBuiltinScalar(srcBase, srcBuiltin) &&
         !isClassType(ctx, srcBase) && !isStringTypeName(srcBase))) {
        action.targetTy = resolveTy(ctx, targetType, pos);
        action.hasTargetTy = true;
        return done(TImplicitActionKind::PlaceholderCast);
    }
    // Value-typed class (@常量类型(整数)) from its value type.
    auto targetCls = ctx.classes.find(targetBase);
    if (targetCls != ctx.classes.end() &&
        !targetCls->second.valueTypeName.empty() &&
        baseTypeNameView(targetCls->second.valueTypeName) == srcBase)
        return done(TImplicitActionKind::ValueTypeIdentity);
    // P6 batch 2: conversion to a pointer-shaped target whose class
    // is outside this program (`变量 压缩文件 : 文件 = 欲压缩路径`
    // in JVM_ZIP文件.t, 文件 in a later batch) is a placeholder
    // cast, like the cross-file source case above; the unresolved
    // type already carries its TD-F-301 note.
    Ty targetTy = resolveTy(ctx, targetType, pos);
    if (targetTy.k == Ty::Ptr) {
        action.targetTy = targetTy;
        action.hasTargetTy = true;
        return done(TImplicitActionKind::PtrCast);
    }
    return done(TImplicitActionKind::Identity);
}

// Expand one recorded conversion. Emission only: every predicate
// was already decided by planImplicitConversion.
E expandImplicitConversion(TLoweringContext& ctx,
                           const TImplicitAction& action, E value,
                           const TNodePos& pos) {
    switch (action.kind) {
    case TImplicitActionKind::Identity:
    case TImplicitActionKind::ValueTypeIdentity:
    case TImplicitActionKind::ZeroDefault:
    case TImplicitActionKind::ValueRuleTheme:
    case TImplicitActionKind::ValueRuleOther:
        // ZeroDefault / value-rule actions expand at their own
        // sites (defaultValue, the literal rewrite); they never
        // reach this expander.
        return value;
    case TImplicitActionKind::AssignConstruct: {
        E call = mkCall(action.symbol, pos);
        call->sourceName = "=";
        if (action.hasTargetTy)
            value = mkCast(std::move(value), action.targetTy, pos);
        call->args.push_back(std::move(value));
        return call;
    }
    case TImplicitActionKind::UserCast: {
        E call = mkCall(action.symbol, pos);
        if (action.hasTargetTy)
            value = mkCast(std::move(value), action.targetTy, pos);
        call->args.push_back(std::move(value));
        return call;
    }
    case TImplicitActionKind::ObjectArrayToObject: {
        ensureObjectConversionExternals(ctx);
        E call = mkCall("__aster_cn_t_object_array_to_object", pos);
        call->args.push_back(mkCast(std::move(value), Ty::Ptr, pos));
        return call;
    }
    case TImplicitActionKind::ObjectToObjectArray: {
        ensureObjectConversionExternals(ctx);
        E call = mkCall("__aster_cn_t_object_to_object_array", pos);
        call->args.push_back(mkCast(std::move(value), Ty::Ptr, pos));
        return mkCast(std::move(call), action.targetTy, pos);
    }
    case TImplicitActionKind::TextToObject: {
        ensureObjectConversionExternals(ctx);
        E call = mkCall("__aster_cn_t_text_to_object", pos);
        call->args.push_back(mkCast(std::move(value), Ty::Ptr, pos));
        return call;
    }
    case TImplicitActionKind::ObjectToText: {
        ensureObjectConversionExternals(ctx);
        E call = mkCall("__aster_cn_t_object_to_text", pos);
        call->args.push_back(mkCast(std::move(value), Ty::Ptr, pos));
        return mkCast(std::move(call), action.targetTy, pos);
    }
    case TImplicitActionKind::BoxScalar: {
        ensureObjectConversionExternals(ctx);
        if (action.detail == "float") {
            E call = mkCall("__aster_cn_t_box_float", pos);
            call->args.push_back(mkCast(std::move(value), Ty::F64, pos));
            call->args.push_back(mkNum(action.aux, pos));
            return call;
        }
        E call = mkCall("__aster_cn_t_box_int", pos);
        if (action.aux == 2)  // bool -> i32 -> i64 (no direct cast)
            value = mkCast(std::move(value), Ty::I32, pos);
        call->args.push_back(mkCast(std::move(value), Ty::I64, pos));
        call->args.push_back(mkNum(action.aux, pos));
        return call;
    }
    case TImplicitActionKind::UnboxScalar: {
        ensureObjectConversionExternals(ctx);
        E call = mkCall(action.detail == "float"
                            ? "__aster_cn_t_unbox_float"
                            : "__aster_cn_t_unbox_int",
                        pos);
        call->args.push_back(mkCast(std::move(value), Ty::Ptr, pos));
        call->args.push_back(mkNum(action.aux, pos));
        return mkCast(std::move(call), action.targetTy, pos);
    }
    case TImplicitActionKind::Upcast:
    case TImplicitActionKind::NumericCast:
    case TImplicitActionKind::ScalarToPtr:
    case TImplicitActionKind::PlaceholderCast:
    case TImplicitActionKind::PtrCast:
        return mkCast(std::move(value), action.targetTy, pos);
    }
    return value;
}

// The hidden-site conversion entry every call site already uses:
// plan one action, expand it. Nothing else decides here.
E convertValue(TLoweringContext& ctx, E value, const std::string& srcType,
               const std::string& targetType, const TNodePos& pos) {
    return expandImplicitConversion(
        ctx, planImplicitConversion(ctx, srcType, targetType, pos),
        std::move(value), pos);
}

// First/last-parameter context fill: a hole or omitted tail with
// no declared default takes, in order, 本对象 (when the enclosing
// class is assignable to the parameter type -- the Android
// 安卓环境 case is this rule, not a special case), a uniquely
// typed member field, or a uniquely typed zero-argument method.
// Only class-typed parameters participate, and 对象/变体型 never
// does: a hole there means null, not "whatever is around".
// Ambiguous members/methods do not fill. Returns false when no
// context fill applies (the caller records the zero default).
bool planContextFill(TLoweringContext& ctx, TImplicitArgPlan& plan) {
    const std::string& paramType = plan.paramType;
    const std::string paramBase = baseTypeName(paramType);
    if (isArrayTypeName(paramType) || paramBase == "对象" ||
        paramBase == "Object" || paramBase == "变体型" ||
        !isClassType(ctx, paramBase) || ctx.frame.className.empty())
        return false;
    if (!ctx.frame.isStatic &&
        isClassType(ctx, ctx.frame.className) &&
        isSubclassOf(ctx, ctx.frame.className, paramBase)) {
        plan.fill = TImplicitArgFill::ContextThis;
        plan.memberType = ctx.frame.className;
        return true;
    }
    // Member fields, then zero-argument methods, walking the
    // enclosing class chain. Exactly one candidate of the exact
    // parameter type may exist; a local of the same name shadows
    // a field and disqualifies it.
    std::string fieldName, methodName;
    int fieldCount = 0, methodCount = 0;
    SeenSet seen;
    std::string_view cur = ctx.frame.className;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        auto cls = ctx.classes.find(cur);
        if (cls == ctx.classes.end()) break;
        for (const auto& entry : cls->second.fields) {
            const TFieldInfo& field = entry.second;
            if (field.typeName != paramType || field.hidden ||
                ctx.frame.locals.count(entry.first) ||
                (ctx.frame.isStatic && !field.isStatic))
                continue;
            ++fieldCount;
            fieldName = entry.first;
        }
        for (const auto& entry : cls->second.methods) {
            if (entry.first == ctx.frame.methodName &&
                cur == ctx.frame.className)
                continue;  // never fill from the enclosing method
            for (const auto& m : entry.second) {
                if (!m.paramTypeNames.empty() ||
                    m.returnTypeName != paramType || m.isOperator ||
                    m.hidden ||
                    (ctx.frame.isStatic && !m.isStatic))
                    continue;
                ++methodCount;
                methodName = entry.first;
                break;
            }
        }
        cur = cls->second.baseName;
    }
    if (fieldCount == 1) {
        plan.fill = TImplicitArgFill::ContextMember;
        plan.memberName = fieldName;
        plan.memberType = paramType;
        return true;
    }
    if (methodCount == 1) {
        plan.fill = TImplicitArgFill::ContextZeroArgMethod;
        plan.memberName = methodName;
        plan.memberType = paramType;
        return true;
    }
    return false;
}

// Plan how parameter slot `i` of `method` is filled by `args`:
// provided argument, declared default (hole or omitted tail,
// E-14), first/last context fill, else the zero default. Extra
// arguments beyond the declaration plan as ExtraProvided.
TImplicitArgPlan planCallArg(TLoweringContext& ctx,
                             const TMethodInfo& method,
                             const std::vector<TCallArg>& args, size_t i) {
    TImplicitArgPlan plan;
    plan.index = i;
    const size_t params = method.paramTypeNames.size();
    if (i >= params) {
        plan.fill = TImplicitArgFill::ExtraProvided;
        ctx.recordImplicit(tImplicitArgFillName(plan.fill));
        return plan;
    }
    plan.paramType = method.paramTypeNames[i];
    if (i < args.size() && !args[i].isHole && args[i].expr) {
        plan.fill = TImplicitArgFill::Provided;
    } else if (method.decl && i < method.decl->params.size() &&
               method.decl->params[i].hasDefault &&
               method.decl->params[i].defaultExpr) {
        plan.fill = TImplicitArgFill::DefaultExpr;
    } else if ((i == 0 || i + 1 == params) &&
               planContextFill(ctx, plan)) {
        // planContextFill set the fill kind.
    } else {
        plan.fill = TImplicitArgFill::ZeroDefault;
    }
    ctx.recordImplicit(tImplicitArgFillName(plan.fill));
    return plan;
}

// Expand one recorded argument fill. The filled value then crosses
// into the parameter type through the same conversion planner as
// every other hidden site (the 传参 `=`-conversion site).
E expandCallArg(TLoweringContext& ctx, const TMethodInfo& method,
                const std::vector<TCallArg>& args,
                const TImplicitArgPlan& plan, const TNodePos& pos) {
    const size_t i = plan.index;
    switch (plan.fill) {
    case TImplicitArgFill::Provided: {
        std::string argType = typeOfExpr(ctx, args[i].expr);
        E value = lowerExpr(ctx, args[i].expr, plan.paramType);
        return convertValue(ctx, std::move(value), argType,
                            plan.paramType, pos);
    }
    case TImplicitArgFill::DefaultExpr: {
        // Defaults lower in the declaring class's scope so a
        // default naming a class constant (内置格式 = ARGB)
        // resolves against that class.
        std::string savedClass = ctx.frame.className;
        auto savedLocals = std::move(ctx.frame.locals);
        ctx.frame.className = method.owner;
        ctx.frame.locals.clear();
        std::string argType =
            typeOfExpr(ctx, method.decl->params[i].defaultExpr);
        E value = lowerExpr(ctx, method.decl->params[i].defaultExpr,
                            plan.paramType);
        ctx.frame.className = savedClass;
        ctx.frame.locals = std::move(savedLocals);
        return convertValue(ctx, std::move(value), argType,
                            plan.paramType, pos);
    }
    case TImplicitArgFill::ContextThis:
    case TImplicitArgFill::ContextMember:
    case TImplicitArgFill::ContextZeroArgMethod: {
        // Expand through a synthetic source expression so member /
        // method resolution is exactly the written form's.
        TExprPtr synth = makeTNode<TExpr>();
        synth->pos = pos;
        if (plan.fill == TImplicitArgFill::ContextThis) {
            synth->kind = TExprKind::This;
        } else if (plan.fill == TImplicitArgFill::ContextMember) {
            synth->kind = TExprKind::Name;
            synth->name = plan.memberName;
        } else {
            synth->kind = TExprKind::Call;
            synth->object = makeTNode<TExpr>();
            synth->object->kind = TExprKind::Name;
            synth->object->name = plan.memberName;
            synth->object->pos = pos;
        }
        E value = lowerExpr(ctx, synth, plan.paramType);
        return convertValue(ctx, std::move(value), plan.memberType,
                            plan.paramType, pos);
    }
    case TImplicitArgFill::ZeroDefault:
        return defaultValue(ctx, plan.paramType, pos);
    case TImplicitArgFill::ExtraProvided:
        // Arity mismatch already recorded by the caller where it
        // matters: lower and pass it so nothing is silently
        // dropped.
        return lowerExpr(ctx, args[i].expr);
    }
    return defaultValue(ctx, plan.paramType, pos);
}

// Fill call arguments against a method declaration: plan every
// slot, expand in slot order (expansion order is the old
// interleaved order, so products stay byte-identical where no
// context fill applies).
std::vector<E> lowerCallArgs(TLoweringContext& ctx, const TMethodInfo& method,
                             const std::vector<TCallArg>& args,
                             const TNodePos& pos) {
    std::vector<E> out;
    const size_t params = method.paramTypeNames.size();
    for (size_t i = 0; i < params; ++i)
        out.push_back(expandCallArg(ctx, method, args,
                                    planCallArg(ctx, method, args, i),
                                    pos));
    for (size_t i = params; i < args.size(); ++i)
        if (!args[i].isHole && args[i].expr)
            out.push_back(expandCallArg(
                ctx, method, args, planCallArg(ctx, method, args, i),
                pos));
    return out;
}

E unresolvedCall(TLoweringContext& ctx, const std::string& qualifiedName,
                 const std::vector<TCallArg>& args,
                 const std::string& expectedType, const TNodePos& pos,
                 E receiver = nullptr,
                 const std::string& receiverType = "") {
    ctx.unresolved(pos, "call '" + qualifiedName + "'");
    std::vector<Ty> params;
    std::vector<E> values;
    if (receiver) {
        params.push_back(receiverType.empty()
                             ? Ty::Ptr
                             : resolveTy(ctx, receiverType, pos));
        values.push_back(std::move(receiver));
    }
    for (const auto& arg : args) {
        if (arg.isHole || !arg.expr) {
            params.push_back(Ty::Ptr);
            values.push_back(mkNum(0, pos));
            continue;
        }
        std::string argType = typeOfExpr(ctx, arg.expr);
        // A null literal argument is a null pointer, not void
        // (`加载布局(索引, 空)` in 组件/安卓_列表框类组件.t:561).
        params.push_back(argType.empty() || argType == "空"
                             ? Ty::Ptr
                             : resolveTy(ctx, argType, pos));
        E value = lowerExpr(ctx, arg.expr);
        if (argType == "空") value = mkCast(std::move(value), Ty::Ptr, pos);
        values.push_back(std::move(value));
    }
    Ty ret = expectedType.empty() ? Ty::Ptr
                                  : resolveTy(ctx, expectedType, pos);
    std::string symbol = "__aster_cn_t_unresolved_" +
                         hexPart(qualifiedName) + "_" +
                         std::to_string(params.size());
    for (const Ty& param : params)
        symbol += "_" + std::to_string(static_cast<int>(param.k)) + "x" +
                  std::to_string(param.sid) + "x" +
                  std::to_string(static_cast<int>(param.ekind)) + "x" +
                  std::to_string(param.esid) +
                  (param.isString ? "s" : "");
    // The return type is part of the identity: the same unresolved
    // call in a 文本 position and in an unknown position must not
    // share one external with the first return type seen
    // (JVM_ZIP文件.t 取文本中间).
    symbol += "_r" + std::to_string(static_cast<int>(ret.k)) + "x" +
              std::to_string(ret.sid) + "x" +
              std::to_string(static_cast<int>(ret.ekind)) + "x" +
              std::to_string(ret.esid) + (ret.isString ? "s" : "");
    ensureExternal(ctx, symbol, params, ret, qualifiedName);
    E call = mkCall(symbol, pos);
    call->sourceName = qualifiedName;
    call->args = std::move(values);
    return call;
}

// Call a known method. Instance methods dispatch virtually through
// the vtable slot (T-01) unless the receiver is 父对象 or the method
// is an operator/static; the receiver expression is evaluated for
// the table and again as the argument, as in the bilingual lowering.
E callMethod(TLoweringContext& ctx, const TMethodInfo& method,
             const TExprPtr& receiverExpr,
             const std::vector<TCallArg>& args, const TNodePos& pos,
             bool direct = false) {
    std::vector<E> values = lowerCallArgs(ctx, method, args, pos);
    if (method.isStatic) {
        E call = mkCall(method.symbol, pos);
        call->sourceName = method.decl ? method.decl->name : method.name;
        call->args = std::move(values);
        return call;
    }
    auto owner = ctx.classes.find(method.owner);
    const bool canVirtual =
        !direct && !method.isOperator && !method.codeMember &&
        receiverExpr &&
        receiverExpr->kind != TExprKind::Super && owner != ctx.classes.end() &&
        owner->second.vtableSid >= 0 && !owner->second.isProxy;
    if (canVirtual) {
        std::string receiverType = typeOfExpr(ctx, receiverExpr);
        auto receiverCls = ctx.classes.find(baseTypeNameView(receiverType));
        // AN-9 global-base methods dispatch directly: the
        // receiver's vtable has no slot for a method it does
        // not inherit.
        if (receiverCls != ctx.classes.end() &&
            receiverCls->second.vtableSid >= 0 &&
            isSubclassOf(ctx, receiverType, method.owner)) {
            E vptr = mkExpr(Expr::Field, pos);
            vptr->a = lowerExpr(ctx, receiverExpr);
            vptr->name = "__aster_cn_vptr";
            E table = mkCast(std::move(vptr),
                             Ty::ptrTo(receiverCls->second.vtableSid), pos);
            E slot = mkExpr(Expr::Field, pos);
            slot->a = std::move(table);
            slot->name = "__aster_cn_slot_" +
                         hexPart(method.decl ? method.decl->name
                                             : method.name);
            E call = mkExpr(Expr::FieldCall, pos);
            call->a = std::move(slot);
            E receiver = lowerExpr(ctx, receiverExpr);
            call->args.push_back(
                mkCast(std::move(receiver), Ty::Ptr, pos));
            for (auto& v : values) call->args.push_back(std::move(v));
            return call;
        }
    }
    E call = mkCall(method.symbol, pos);
    call->sourceName = method.decl ? method.decl->name : method.name;
    if (receiverExpr) {
        E receiver = lowerExpr(ctx, receiverExpr);
        std::string receiverType = typeOfExpr(ctx, receiverExpr);
        if (owner != ctx.classes.end() && owner->second.sid >= 0 &&
            baseTypeNameView(receiverType) != method.owner)
            receiver = mkCast(std::move(receiver),
                              Ty::ptrTo(owner->second.sid), pos);
        else if (owner != ctx.classes.end() && owner->second.sid < 0) {
            // Scalar proxy owner (整数/小数/...): the receiver
            // crosses at its scalar Ty so 本对象 in the body is
            // the value itself. 文本/对象 keep the pointer.
            Ty scalar;
            if (scalarReceiverTy(baseTypeNameView(method.owner),
                                 scalar))
                receiver = castProxyScalarReceiver(
                    ctx, std::move(receiver), receiverType,
                    method.owner, pos);
            else if (baseTypeNameView(method.owner) == "对象" ||
                     baseTypeNameView(method.owner) == "变体型")
                // 对象 method on a scalar/text/struct receiver
                // (global-base 是否相等/到文本, implicit-base
                // 取类名): cross into the object slot properly
                // (box scalar, text-to-object, struct upcast)
                // instead of passing the raw scalar bits where a
                // ptr `this` is expected.
                receiver = convertValue(ctx, std::move(receiver),
                                        receiverType, method.owner,
                                        pos);
            else if (isStringTypeName(
                         baseTypeNameView(receiverType)))
                // 文本 receiver: string value into the ptr `this`.
                receiver = mkCast(std::move(receiver), Ty::Ptr, pos);
        }
        call->args.push_back(std::move(receiver));
    } else if (ctx.frame.isStatic) {
        // Bare instance call from a static context (the @静态 `=`
        // conversion in 结绳_Properties.t calls 从文件加载): no
        // 本对象 exists. Pass a null receiver as the placeholder
        // and record it, instead of emitting an unknown variable.
        ctx.note("bare instance call '" +
                 (method.decl ? method.decl->name : method.name) +
                 "' from static context in '" + ctx.frame.className +
                 "'; null receiver placeholder");
        Ty scalar;
        if (owner != ctx.classes.end() && owner->second.sid < 0 &&
            scalarReceiverTy(baseTypeNameView(method.owner), scalar))
            call->args.push_back(convertValue(ctx, mkNum(0, pos),
                                              "整数", method.owner,
                                              pos));
        else
            call->args.push_back(mkCast(mkNum(0, pos), Ty::Ptr, pos));
    } else {
        // Bare instance call inside a method: receiver is 本对象.
        E self = mkVar(selfVarName(ctx), pos);
        if (owner != ctx.classes.end() && owner->second.sid >= 0 &&
            ctx.frame.className != method.owner)
            self = mkCast(std::move(self), Ty::ptrTo(owner->second.sid), pos);
        else if (owner != ctx.classes.end() &&
                 owner->second.sid < 0 &&
                 ctx.frame.className != method.owner &&
                 (baseTypeNameView(method.owner) == "对象" ||
                  baseTypeNameView(method.owner) == "变体型"))
            // Bare 对象-method call from a scalar/text method:
            // same object-slot crossing as the receiver form.
            self = convertValue(ctx, std::move(self),
                                ctx.frame.className, method.owner,
                                pos);
        call->args.push_back(std::move(self));
    }
    for (auto& v : values) call->args.push_back(std::move(v));
    return call;
}

E lowerNameExpr(TLoweringContext& ctx, const TExprPtr& e,
                const std::string& expectedType) {
    const std::string& name = e->name;
    auto parts = splitDots(name);
    if (parts.size() == 2 && ctx.classes.count(parts[0])) {
        // 类.静态成员 in dotted-name form.
        TExprPtr field = makeTNode<TExpr>();
        field->kind = TExprKind::Field;
        field->pos = e->pos;
        field->name = parts[1];
        field->object = makeTNode<TExpr>();
        field->object->kind = TExprKind::Name;
        field->object->name = parts[0];
        field->object->pos = e->pos;
        return lowerExpr(ctx, field, expectedType);
    }
    if (ctx.frame.locals.count(name)) return mkVar(name, e->pos);
    // Field before property (T-07 priority).
    if (const TFieldInfo* field =
            findField(ctx, ctx.frame.className, name)) {
        if (field->isStatic) return mkVar(field->globalName, e->pos);
        E access = mkExpr(Expr::Field, e->pos);
        access->a = mkVar(selfVarName(ctx), e->pos);
        access->name = name;
        return access;
    }
    if (const TPropInfo* prop =
            findProp(ctx, ctx.frame.className, name, true)) {
        E call = mkCall(prop->symbol, e->pos);
        call->sourceName = name;
        if (!ctx.frame.isStatic)
            call->args.push_back(castReceiverToOwner(
                ctx, prop->owner, ctx.frame.className,
                mkVar(selfVarName(ctx), e->pos), e->pos));
        return call;
    }
    // @全局类 member read without a class prefix (AN-5).
    if (const auto* gm = ctx.globalOwners(name))
    for (const auto& owner : *gm) {
        if (const TFieldInfo* field = findField(ctx, owner, name)) {
            if (field->isStatic) return mkVar(field->globalName, e->pos);
        }
        if (const TPropInfo* prop = findProp(ctx, owner, name, true)) {
            E call = mkCall(prop->symbol, e->pos);
            call->sourceName = name;
            return call;
        }
    }
    if (ctx.classes.count(name)) {
        // A bare class name as a value: the class's vtable address
        // stands in for the type object until P4 binding.
        auto cls = ctx.classes.find(name);
        if (cls != ctx.classes.end() && !cls->second.vtableGlobal.empty()) {
            E addr = mkExpr(Expr::AddrOf, e->pos);
            addr->a = mkVar(cls->second.vtableGlobal, e->pos);
            return addr;
        }
        return mkNum(0, e->pos);
    }
    ctx.unresolved(e->pos, "name '" + name + "'");
    Ty ret = expectedType.empty() ? Ty::Ptr
                                  : resolveTy(ctx, expectedType, e->pos);
    std::string symbol = "__aster_cn_t_unresolved_name_" + hexPart(name) +
                         "_r" + std::to_string(static_cast<int>(ret.k)) +
                         "x" + std::to_string(ret.sid) + "x" +
                         std::to_string(static_cast<int>(ret.ekind)) +
                         "x" + std::to_string(ret.esid) +
                         (ret.isString ? "s" : "");
    ensureExternal(ctx, symbol, {}, ret, name);
    E call = mkCall(symbol, e->pos);
    call->sourceName = name;
    return call;
}


// P6 batch 2 length of an array/string value (`.长度` / `.大小` /
// 取数组长度 / foreach bound). Heap .t arrays carry a 16-byte header
// (magic + element count) before the elements, read by the defined
// __aster_cn_t_array_length; 文本 values are NUL-terminated UTF-8
// and go through __aster_cn_t_str_length (byte length); a fixed
// `T[N]` type answers its constant. Null arrays/strings read 0.
E lowerLengthExpr(TLoweringContext& ctx, const TExprPtr& object,
                  const TNodePos& pos) {
    std::string objType = typeOfExpr(ctx, object);
    if (!objType.empty() && objType.back() == ']' &&
        !isArrayTypeName(objType)) {
        size_t open = objType.rfind('[');
        if (open != std::string::npos) {
            std::string inner =
                objType.substr(open + 1, objType.size() - open - 2);
            bool digits = !inner.empty();
            for (char c : inner)
                if (c < '0' || c > '9') digits = false;
            if (digits) return mkNum(std::stoull(inner), pos);
        }
    }
    if (isStringTypeName(baseTypeNameView(objType)) &&
        !isArrayTypeName(objType)) {
        ensureStrLength(ctx, pos);
        E call = mkCall("__aster_cn_t_str_length", pos);
        call->args.push_back(mkCast(lowerExpr(ctx, object),
                                    tyPtrToElem(Ty::U8), pos));
        return call;
    }
    ensureArrayLength(ctx, pos);
    E call = mkCall("__aster_cn_t_array_length", pos);
    call->args.push_back(
        mkCast(lowerExpr(ctx, object), Ty::Ptr, pos));
    return call;
}

E lowerFieldExpr(TLoweringContext& ctx, const TExprPtr& e,
                 const std::string& expectedType) {
    // Class-qualified access: 类.静态字段 / 类.属性.
    if (e->object && e->object->kind == TExprKind::Name &&
        ctx.classes.count(e->object->name) &&
        !ctx.frame.locals.count(e->object->name)) {
        const std::string& className = e->object->name;
        if (const TFieldInfo* field = findField(ctx, className, e->name)) {
            if (field->isStatic) return mkVar(field->globalName, e->pos);
            fail(e->pos, "instance field '" + e->name +
                             "' accessed through class '" + className + "'");
        }
        if (const TPropInfo* prop = findProp(ctx, className, e->name, true)) {
            E call = mkCall(prop->symbol, e->pos);
            call->sourceName = e->name;
            return call;
        }
        ctx.unresolved(e->pos, "member '" + className + "." + e->name + "'");
        std::string symbol = "__aster_cn_t_unresolved_" +
                             hexPart(className + "." + e->name);
        Ty ret = expectedType.empty()
                     ? Ty::Ptr
                     : resolveTy(ctx, expectedType, e->pos);
        ensureExternal(ctx, symbol, {}, ret, className + "." + e->name);
        return mkCall(symbol, e->pos);
    }
    std::string objType = typeOfExpr(ctx, e->object);
    if (const TFieldInfo* field = findField(ctx, objType, e->name)) {
        if (field->isStatic) return mkVar(field->globalName, e->pos);
        E access = mkExpr(Expr::Field, e->pos);
        access->a = lowerExpr(ctx, e->object);
        access->name = e->name;
        return access;
    }
    // 文本/字符串 length (bench 2026-12-15): the 长度 property
    // reader lives on 字符串 (CharSequence proxy, sid < 0), so
    // findProp below bound it to a placeholder external that
    // traps returning 0 -- every 文本.长度 read 0 and the
    // collection bench paid 100k placeholder calls. Native
    // 文本 is a NUL-terminated UTF-8 scalar; lowerLengthExpr
    // (P6 batch 2) already answers it without crossing to Java.
    // Byte length, matching __aster_cn_t_str_length semantics
    // everywhere else (concat); non-ASCII differs from Java
    // UTF-16 length, a pre-existing deviation, not new here.
    if ((e->name == "长度" || e->name == "大小") &&
        isStringTypeName(baseTypeNameView(objType)) &&
        !isArrayTypeName(objType)) {
        return lowerLengthExpr(ctx, e->object, e->pos);
    }
    if (const TPropInfo* prop = findProp(ctx, objType, e->name, true)) {
        E call = mkCall(prop->symbol, e->pos);
        call->sourceName = e->name;
        call->args.push_back(castReceiverToOwner(
            ctx, prop->owner, objType, lowerExpr(ctx, e->object),
            e->pos));
        return call;
    }
    if (baseTypeNameView(objType) == "任务") {
        struct Prop { const char* name; const char* symbol; Ty ret;
                      int cmpValue; };
        static const Prop kProps[] = {
            {"是否完成", "td_task_is_done", Ty::I32, -1},
            {"是否成功", "td_task_state", Ty::I32, 1},
            {"是否取消", "td_task_state", Ty::I32, 3},
            {"错误码", "td_task_error_code", Ty::I32, -1},
            {"错误信息", "td_rt_task_error_text", Ty::Ptr, -1},
        };
        for (const auto& prop : kProps) {
            if (e->name != prop.name) continue;
            ensureExternal(ctx, prop.symbol, {Ty::Ptr}, prop.ret, e->name);
            E call = mkCall(prop.symbol, e->pos);
            call->sourceName = e->name;
            call->args.push_back(
                mkCast(lowerExpr(ctx, e->object), Ty::Ptr, e->pos));
            if (prop.cmpValue >= 0) {
                E cmp = mkExpr(Expr::Eq, e->pos);
                cmp->a = std::move(call);
                cmp->b = mkNum(static_cast<uint64_t>(prop.cmpValue),
                               e->pos);
                return cmp;
            }
            if (e->name == "是否完成") {
                E cmp = mkExpr(Expr::Ne, e->pos);
                cmp->a = std::move(call);
                cmp->b = mkNum(0, e->pos);
                return cmp;
            }
            if (e->name == "错误信息")
                return mkCast(std::move(call), Ty::string(), e->pos);
            return call;
        }
        fail(e->pos, "任务 has no property '" + e->name + "' (R6 API)");
    }
    if (e->name == "长度" || e->name == "大小") {
        return lowerLengthExpr(ctx, e->object, e->pos);
    }
    E receiver = lowerExpr(ctx, e->object);
    return unresolvedCall(ctx, objType + "." + e->name, {}, expectedType,
                          e->pos, std::move(receiver), objType);
}


// ---------------------------------------------------------------------------
// P7e @嵌入式代码 call-site inlining (identify + expression forms).
// Paired-block / variable-reference statement forms are handled by
// tryLowerEmbeddedSequence beside lowerStmts below.
// ---------------------------------------------------------------------------
std::vector<std::string> embeddedOwnerChain(TLoweringContext& ctx,
                                            std::string_view start) {
    std::vector<std::string> chain;
    SeenSet seen;
    ChainName name;
    name.setStart(ctx, start);
    std::string_view cur = name.view;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        chain.emplace_back(cur);
        auto it = ctx.classes.find(cur);
        if (it == ctx.classes.end()) break;
        cur = it->second.baseName;
        if (!cur.empty()) {
            name.setConcrete(ctx, cur);
            cur = name.view;
        }
    }
    if (!ctx.globalBaseClass.empty() &&
        std::find(chain.begin(), chain.end(), ctx.globalBaseClass) ==
            chain.end())
        chain.push_back(ctx.globalBaseClass);
    return chain;
}
const TEmbeddedMethod* findEmbeddedInChain(
    TLoweringContext& ctx, const std::vector<std::string>& chain,
    std::string_view name, size_t arity) {
    const TEmbeddedMethod* fallback = nullptr;
    for (const std::string& owner : chain) {
        for (const auto& method : ctx.embeddedMethods) {
            if (!method.inlineOnly || method.owner != owner ||
                method.name != name)
                continue;
            if (method.params.size() == arity) return &method;
            // Defaulted trailing parameters (自增(变量) for
            // 自增(变量, 自增值 = 1)) bind through the fallback,
            // but an exact-arity ordinary method wins over it:
            // 控制台.读入() is the text form, not the embedded
            // 读入(欲赋值变量: 变体型) with a missing argument.
            // (findMethod also matches the embedded declaration
            // itself through its defaulted parameters, hence the
            // parameter-count check.)
            if (!fallback && arity <= method.params.size()) {
                const TMethodInfo* ordinary =
                    findMethod(ctx, owner, std::string(name), arity);
                if (!ordinary ||
                    ordinary->paramTypeNames.size() != arity)
                    fallback = &method;
            }
        }
    }
    return fallback;
}
EmbeddedCall identifyEmbeddedCall(TLoweringContext& ctx,
                                  const TExprPtr& e) {
    EmbeddedCall out;
    if (!e || e->kind != TExprKind::Call || !e->object) return out;
    const TExprPtr& callee = e->object;
    if (callee->kind == TExprKind::Name) {
        auto parts = splitDots(callee->name);
        if (parts.size() == 2 && ctx.classes.count(parts[0]) &&
            !ctx.frame.locals.count(parts[0])) {
            out.method = findEmbeddedInChain(
                ctx, embeddedOwnerChain(ctx, parts[0]), parts[1],
                e->args.size());
            return out;
        }
        if (parts.size() != 1) return out;
        const std::string& name = callee->name;
        out.method = findEmbeddedInChain(
            ctx, embeddedOwnerChain(ctx, ctx.frame.className), name,
            e->args.size());
        if (out.method) return out;
        if (const auto* gm = ctx.globalOwners(name))
    for (const std::string& owner : *gm) {
            out.method = findEmbeddedInChain(
                ctx, embeddedOwnerChain(ctx, owner), name,
                e->args.size());
            if (out.method) return out;
        }
        return out;
    }
    if (callee->kind == TExprKind::Field) {
        if (callee->object &&
            callee->object->kind == TExprKind::Name &&
            ctx.classes.count(callee->object->name) &&
            !ctx.frame.locals.count(callee->object->name)) {
            out.method = findEmbeddedInChain(
                ctx,
                embeddedOwnerChain(ctx, callee->object->name),
                callee->name, e->args.size());
            return out;
        }
        out.receiver = callee->object;
        out.receiverType = typeOfExpr(ctx, callee->object);
        if (out.receiverType.empty()) {
            out.receiver.reset();
            return out;
        }
        out.method = findEmbeddedInChain(
            ctx, embeddedOwnerChain(ctx, out.receiverType),
            callee->name, e->args.size());
        if (!out.method) out.receiver.reset();
        return out;
    }
    return out;
}
std::string embeddedTypeArgName(TLoweringContext& ctx,
                                const TExprPtr& arg,
                                const TEmbeddedMethod& method,
                                const TNodePos& pos) {
    if (!arg)
        fail(pos, "@嵌入式代码 " + method.owner + "." + method.name +
                      " type argument is missing");
    if (arg->kind == TExprKind::TypeName)
        return renderTypeName(arg->type);
    if (arg->kind == TExprKind::Name) {
        if (ctx.frame.locals.count(arg->name))
            fail(pos, "@嵌入式代码 " + method.owner + "." +
                          method.name + " splices a type parameter; '" +
                          arg->name +
                          "' is a local variable, not a type name");
        return arg->name;
    }
    if (arg->kind == TExprKind::Field)
        return renderExprText(arg);
    fail(pos, "@嵌入式代码 " + method.owner + "." + method.name +
                  " splices a type parameter; the argument must be a "
                  "type name");
}
E lowerEmbeddedExpr(TLoweringContext& ctx, const TExprPtr& e,
                    const EmbeddedCall& call,
                    const std::string& expectedType) {
    const TEmbeddedMethod& method = *call.method;
    const std::string qualified = method.owner + "." + method.name;
    if (method.form == "paired-block")
        fail(e->pos, "@嵌入式代码 paired-block " + qualified +
                         " must appear as a statement sequence, not "
                         "in expression position");
    if (method.form == "variable-reference")
        fail(e->pos, "@嵌入式代码 variable-reference " + qualified +
                         " writes a caller variable and must appear "
                         "as a statement, not in expression position");
    if (method.form == "caller-context") {
        if (method.context == "#sys<line>")
            return mkNum(static_cast<uint64_t>(e->pos.line), e->pos);
        if (method.context == "#sys<source>") {
            std::string source = ctx.frame.sourceFile.empty()
                                     ? ctx.currentFile
                                     : ctx.frame.sourceFile;
            E str = mkExpr(Expr::String, e->pos);
            str->name = internString(ctx, source);
            str->isStringValue = true;
            return str;
        }
        if (method.context == "#sys<time>") {
            // Build timestamp in milliseconds, same pin as the
            // DEX leaf expansion (ASTER_BUILD_TIME_MS) so
            // reproducible builds/tests agree across carriers.
            int64_t ms = 0;
            if (const char* pinned =
                    std::getenv("ASTER_BUILD_TIME_MS"))
                ms = std::atoll(pinned);
            else
                ms = static_cast<int64_t>(std::time(nullptr)) * 1000;
            E num = mkNum(static_cast<uint64_t>(ms), e->pos);
            num->suffix = Expr::LSL;
            return num;
        }
        if (method.context == "#sys<debug>") {
            // build-t has no debug/release mode distinction, so
            // 为调试版 is constantly 假 (documented deviation in
            // stdlib-t-linux/README.md).
            E num = mkNum(0, e->pos);
            num->boolLit = true;
            return num;
        }
        if (method.context == "bare:e") {
            ensureExcPrimitives(ctx, e->pos);
            E value = mkCall("__aster_cn_t_exc_take", e->pos);
            std::string target = method.returnTypeName.empty()
                                     ? expectedType
                                     : method.returnTypeName;
            if (!target.empty())
                return mkCast(std::move(value),
                              resolveTy(ctx, target, e->pos), e->pos);
            return value;
        }
        if (method.context == "bare:httpGetResult") {
            // P7f: 取网络请求结果() inside the GET/POST异步请求
            // callback reads the result object the paired block
            // created; outside that callback there is no such
            // object and the call fails by name.
            if (ctx.frame.httpResultLocal.empty())
                fail(e->pos, "@嵌入式代码 caller-context " +
                                 qualified +
                                 " (httpGetResult) is only valid "
                                 "inside a GET/POST异步请求 ... "
                                 "结束网络请求 callback");
            std::string target = method.returnTypeName.empty()
                                     ? ctx.frame.httpResultType
                                     : method.returnTypeName;
            E value = mkVar(ctx.frame.httpResultLocal, e->pos);
            if (!target.empty())
                return mkCast(std::move(value),
                              resolveTy(ctx, target, e->pos), e->pos);
            return value;
        }
        fail(e->pos, "@嵌入式代码 caller-context " + qualified +
                         " (" + method.context +
                         ") has no expression lowering");
    }
    // Expression form splicing a 变体型 type parameter.
    if (e->args.empty() || e->args[0].isHole || !e->args[0].expr)
        fail(e->pos, "@嵌入式代码 " + qualified +
                         " requires a type-name argument");
    std::string typeName =
        embeddedTypeArgName(ctx, e->args[0].expr, method, e->pos);
    if (method.bodyText.find(".class") != std::string::npos) {
        ensureEmbeddedExternals(ctx, e->pos);
        E name = mkExpr(Expr::String, e->pos);
        name->name = internString(ctx, typeName);
        name->isStringValue = true;
        E value = mkCallArgs("__aster_cn_t_class_of",
                             {std::move(name)}, e->pos);
        std::string target = expectedType.empty()
                                 ? method.returnTypeName
                                 : expectedType;
        if (!target.empty())
            return mkCast(std::move(value),
                          resolveTy(ctx, target, e->pos), e->pos);
        return value;
    }
    if (method.bodyText.find("new #") != std::string::npos) {
        // new #类型(...) at the call site is 创建 类型. Extra
        // arguments (新建窗口组件's 环境) have no constructor
        // parameter model in .t lowering (创建 ignores them
        // everywhere); they are evaluated for side effects and
        // the limitation is noted, never silently dropped.
        std::vector<Stmt> sideEffects;
        for (size_t i = 1; i < e->args.size(); ++i) {
            if (e->args[i].isHole || !e->args[i].expr) continue;
            ctx.note("@嵌入式代码 " + qualified +
                     " constructor argument evaluated but not passed "
                     "(创建 has no constructor parameters in .t "
                     "lowering) at line " +
                     std::to_string(e->pos.line));
            // Evaluated by the caller through a comma-like cast is
            // not available in classic AST; lower it now into a
            // discarded call chain via convertValue to 对象.
            (void)sideEffects;
        }
        TExprPtr create = makeTNode<TExpr>();
        create->kind = TExprKind::Create;
        create->pos = e->pos;
        create->type.name = baseTypeName(typeName);
        create->type.pos = e->pos;
        E value = lowerExpr(ctx, create, expectedType);
        std::string target = expectedType.empty()
                                 ? method.returnTypeName
                                 : expectedType;
        if (!target.empty() &&
            baseTypeNameView(target) != baseTypeNameView(typeName))
            return mkCast(std::move(value),
                          resolveTy(ctx, target, e->pos), e->pos);
        return value;
    }
    fail(e->pos, "@嵌入式代码 expression " + qualified +
                     " is marked inline but its body shape is not "
                     "recognised: " + method.bodyText);
}

E lowerCallExpr(TLoweringContext& ctx, const TExprPtr& e,
                const std::string& expectedType) {
    const TExprPtr& callee = e->object;
    if (!callee) fail(e->pos, "call without a callee");
    if (EmbeddedCall embedded = identifyEmbeddedCall(ctx, e);
        embedded.method)
        return lowerEmbeddedExpr(ctx, e, embedded, expectedType);
    if (callee->kind == TExprKind::Name) {
        const std::string& name = callee->name;
        auto parts = splitDots(name);
        if (parts.size() == 2) {
            // 文件操作.文件是否存在(...) dotted callee form.
            TExprPtr field = makeTNode<TExpr>();
            field->kind = TExprKind::Field;
            field->pos = callee->pos;
            field->name = parts[1];
            field->object = makeTNode<TExpr>();
            field->object->kind = TExprKind::Name;
            field->object->name = parts[0];
            field->object->pos = callee->pos;
            TExprPtr call = makeTNode<TExpr>(*e);
            call->object = field;
            return lowerCallExpr(ctx, call, expectedType);
        }
        {
            // Linux 基本库 (stdlib-t-linux) native primitives,
            // defined by lowering over the raw syscall intrinsics
            // (zero libc). A user method of the same name and arity
            // shadows the builtin.
            struct LinuxPrim {
                const char* name;
                const char* symbol;
                // 4 slots: Linux调用长整数函数3 takes the function
                // address plus three arguments. Shorter entries
                // value-initialize the tail to nullptr.
                const char* argTypes[4];
                size_t arity;
                void (*ensure)(TLoweringContext&, const TNodePos&);
            };
            static const LinuxPrim kLinuxPrims[] = {
                {"Linux写文本", "__aster_cn_t_linux_write_text",
                 {"整数", "文本", nullptr, nullptr}, 2, ensureLinuxWriteText},
                {"Linux读行文本", "__aster_cn_t_linux_read_line",
                 {nullptr, nullptr, nullptr, nullptr}, 0, ensureLinuxReadLine},
                {"Linux读入文本文件", "__aster_cn_t_linux_read_file",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxReadFile},
                {"Linux写出文本文件", "__aster_cn_t_linux_write_file",
                 {"文本", "文本", "整数", nullptr}, 3, ensureLinuxWriteFile},
                {"Linux文件是否存在", "__aster_cn_t_linux_file_exists",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxFileExists},
                {"Linux删除文件", "__aster_cn_t_linux_delete_file",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxDeleteFile},
                {"Linux创建目录", "__aster_cn_t_linux_make_dir",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxMakeDir},
                {"Linux重命名文件", "__aster_cn_t_linux_rename_file",
                 {"文本", "文本", nullptr, nullptr}, 2, ensureLinuxRenameFile},
                {"Linux是否为目录", "__aster_cn_t_linux_is_dir",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxIsDir},
                {"Linux取文件大小", "__aster_cn_t_linux_file_size",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxFileSize},
                {"Linux当前时间戳毫秒", "__aster_cn_t_linux_time_ms",
                 {nullptr, nullptr, nullptr, nullptr}, 0, ensureLinuxTimeMs},
                {"Linux当前纳秒时间戳", "__aster_cn_t_linux_time_ns",
                 {nullptr, nullptr, nullptr, nullptr}, 0, ensureLinuxTimeNs},
                {"Linux延时毫秒", "__aster_cn_t_linux_delay_ms",
                 {"长整数", nullptr, nullptr, nullptr}, 1, ensureLinuxDelayMs},
                {"Linux长整数到文本",
                 "__aster_cn_t_linux_long_to_text",
                 {"长整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxLongToText},
                {"Linux文本到长整数",
                 "__aster_cn_t_linux_text_to_long",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxTextToLong},
                {"Linux小数到文本",
                 "__aster_cn_t_linux_double_to_text",
                 {"小数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxDoubleToText},
                {"Linux文本长度", "__aster_cn_t_linux_text_length",
                 {"文本", nullptr, nullptr, nullptr}, 1, ensureLinuxTextLength},
                {"Linux查找文本", "__aster_cn_t_linux_find_text",
                 {"文本", "文本", "整数", nullptr}, 3, ensureLinuxFindText},
                {"Linux倒找文本", "__aster_cn_t_linux_rfind_text",
                 {"文本", "文本", "整数", nullptr}, 3, ensureLinuxRFindText},
                {"Linux文本取字节", "__aster_cn_t_linux_text_byte",
                 {"文本", "整数", nullptr, nullptr}, 2, ensureLinuxTextByteAt},
                {"Linux格式化输出文本",
                 "__aster_cn_t_linux_format_text",
                 {"文本", "文本", nullptr, nullptr}, 2, ensureLinuxFormatText},
                {"Linux格式化输出长整数",
                 "__aster_cn_t_linux_format_long",
                 {"文本", "长整数", nullptr, nullptr}, 2,
                 ensureLinuxFormatLong},
                {"Linux格式化输出小数",
                 "__aster_cn_t_linux_format_double",
                 {"文本", "小数", nullptr, nullptr}, 2,
                 ensureLinuxFormatDouble},
                {"Linux对象类名",
                 "__aster_cn_t_linux_object_class_name",
                 {"对象", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxObjectClassName},
                {"Linux对象地址",
                 "__aster_cn_t_linux_object_address",
                 {"对象", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxObjectAddress},
                {"Linux字符到文本",
                 "__aster_cn_t_linux_char_to_text",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxCharToText},
                {"Linux取参数个数",
                 "__aster_cn_t_linux_arg_count",
                 {nullptr, nullptr, nullptr, nullptr}, 0,
                 ensureLinuxArgCount},
                {"Linux取参数", "__aster_cn_t_linux_arg_at",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxArgAt},
                {"Linux取环境变量",
                 "__aster_cn_t_linux_env_get",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxEnvGet},
                {"Linux设置环境变量",
                 "__aster_cn_t_linux_env_set",
                 {"文本", "文本", nullptr, nullptr}, 2,
                 ensureLinuxEnvSet},
                {"Linux删除环境变量",
                 "__aster_cn_t_linux_env_delete",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxEnvDelete},
                {"Linux环境变量是否存在",
                 "__aster_cn_t_linux_env_exists",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxEnvExists},
                {"Linux取进程号", "__aster_cn_t_linux_get_pid",
                 {nullptr, nullptr, nullptr, nullptr}, 0,
                 ensureLinuxGetPid},
                {"Linux取父进程号",
                 "__aster_cn_t_linux_get_ppid",
                 {nullptr, nullptr, nullptr, nullptr}, 0,
                 ensureLinuxGetPpid},
                {"Linux执行命令",
                 "__aster_cn_t_linux_exec_command",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxExecCommand},
                {"Linux执行程序",
                 "__aster_cn_t_linux_exec_program",
                 {"文本", "对象", nullptr, nullptr}, 2,
                 ensureLinuxExecProgram},
                {"Linux退出", "__aster_cn_t_linux_exit",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxExit},
                {"Linux取目录条目个数",
                 "__aster_cn_t_linux_dir_count",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxDirCount},
                {"Linux取目录条目",
                 "__aster_cn_t_linux_dir_entry",
                 {"文本", "整数", nullptr, nullptr}, 2,
                 ensureLinuxDirEntry},
                {"Linux是否为普通文件",
                 "__aster_cn_t_linux_is_file",
                 {"文本", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxIsFile},
                {"Linux网络连接服务器",
                 "__aster_cn_t_linux_net_connect",
                 {"文本", "整数", nullptr, nullptr}, 2,
                 ensureLinuxNetConnect},
                {"Linux网络监听端口",
                 "__aster_cn_t_linux_net_listen",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxNetListen},
                {"Linux网络本地端口",
                 "__aster_cn_t_linux_net_local_port",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxNetLocalPort},
                {"Linux网络接受连接",
                 "__aster_cn_t_linux_net_accept",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxNetAccept},
                {"Linux网络发送文本",
                 "__aster_cn_t_linux_net_send",
                 {"整数", "文本", nullptr, nullptr}, 2,
                 ensureLinuxNetSend},
                {"Linux网络接收文本",
                 "__aster_cn_t_linux_net_recv",
                 {"整数", "整数", nullptr, nullptr}, 2,
                 ensureLinuxNetRecv},
                {"Linux网络关闭", "__aster_cn_t_linux_net_close",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxNetClose},
                {"Linux数据报创建",
                 "__aster_cn_t_linux_udp_create",
                 {nullptr, nullptr, nullptr, nullptr}, 0,
                 ensureLinuxUdpCreate},
                {"Linux数据报绑定", "__aster_cn_t_linux_udp_bind",
                 {"整数", "整数", nullptr, nullptr}, 2,
                 ensureLinuxUdpBind},
                {"Linux数据报发送到",
                 "__aster_cn_t_linux_udp_send",
                 {"整数", "文本", "整数", "文本"}, 4,
                 ensureLinuxUdpSend},
                {"Linux数据报接收", "__aster_cn_t_linux_net_recv",
                 {"整数", "整数", nullptr, nullptr}, 2,
                 ensureLinuxNetRecv},
                {"Linux发送信号", "__aster_cn_t_linux_sig_kill",
                 {"整数", "整数", nullptr, nullptr}, 2,
                 ensureLinuxSigKill},
                {"Linux设置信号处理",
                 "__aster_cn_t_linux_sig_action",
                 {"整数", "整数", nullptr, nullptr}, 2,
                 ensureLinuxSigAction},
                {"Linux注册信号处理",
                 "__aster_cn_t_linux_sig_register",
                 {"整数", "对象", nullptr, nullptr}, 2,
                 ensureLinuxSigRegister},
                {"Linux信号触发次数",
                 "__aster_cn_t_linux_sig_count",
                 {"整数", nullptr, nullptr, nullptr}, 1,
                 ensureLinuxSigCount},
                // 动态库 (stdlib-t-linux/动态库.t)
                {"Linux动态打开", "__aster_cn_t_linux_dl_open",
                 {"文本", nullptr, nullptr}, 1, ensureLinuxDlOpen},
                {"Linux动态取符号", "__aster_cn_t_linux_dl_sym",
                 {"长整数", "文本", nullptr}, 2, ensureLinuxDlSym},
                {"Linux动态关闭", "__aster_cn_t_linux_dl_close",
                 {"长整数", nullptr, nullptr}, 1,
                 ensureLinuxDlClose},
                {"Linux动态错误", "__aster_cn_t_linux_dl_error",
                 {nullptr, nullptr, nullptr}, 0, ensureLinuxDlError},
                {"Linux文本地址", "__aster_cn_t_linux_text_address",
                 {"文本", nullptr, nullptr}, 1,
                 ensureLinuxTextAddress},
                {"Linux调用长整数函数0",
                 "__aster_cn_t_linux_call_long0",
                 {"长整数", nullptr, nullptr}, 1,
                 ensureLinuxCallLong0},
                {"Linux调用长整数函数1",
                 "__aster_cn_t_linux_call_long1",
                 {"长整数", "长整数", nullptr}, 2,
                 ensureLinuxCallLong1},
                {"Linux调用长整数函数2",
                 "__aster_cn_t_linux_call_long2",
                 {"长整数", "长整数", "长整数"}, 3,
                 ensureLinuxCallLong2},
                {"Linux调用长整数函数3",
                 "__aster_cn_t_linux_call_long3",
                 {"长整数", "长整数", "长整数", "长整数"}, 4,
                 ensureLinuxCallLong3},
                {"Linux以文本调用长整数函数",
                 "__aster_cn_t_linux_call_text_to_long",
                 {"长整数", "文本", nullptr}, 2,
                 ensureLinuxCallTextToLong},
                {"Linux调用文本函数",
                 "__aster_cn_t_linux_call_text",
                 {"长整数", "文本", nullptr}, 2,
                 ensureLinuxCallText},
                {"Linux调用小数函数",
                 "__aster_cn_t_linux_call_double",
                 {"长整数", "小数", nullptr}, 2,
                 ensureLinuxCallDouble},
            };
            for (const LinuxPrim& prim : kLinuxPrims) {
                if (name != prim.name ||
                    e->args.size() != prim.arity)
                    continue;
                if (findMethod(ctx, ctx.frame.className, name,
                               e->args.size()))
                    break;
                prim.ensure(ctx, e->pos);
                E call = mkCall(prim.symbol, e->pos);
                call->sourceName = name;
                for (size_t i = 0; i < prim.arity; ++i) {
                    E arg = lowerExpr(ctx, e->args[i].expr,
                                      prim.argTypes[i]);
                    if (std::string(prim.argTypes[i]) == "文本")
                        arg = mkCast(std::move(arg),
                                     tyPtrToElem(Ty::U8), e->pos);
                    else if (std::string(prim.argTypes[i]) == "对象")
                        arg = mkCast(std::move(arg), Ty::Ptr, e->pos);
                    call->args.push_back(std::move(arg));
                }
                return call;
            }
        }
        {
            // Linux 基本库 数据结构/多线程 primitives
            // (stdlib-t-linux/数据结构.t, 多线程.t). The element
            // kind is picked from the static type here, like
            // 控制台.格式化输出, because the .t template bodies
            // only see 模板类型1/2. A user method of the same name
            // and arity shadows the builtin.
            const bool containerPrim =
                (name == "Linux容器长度" && e->args.size() == 1) ||
                (name == "Linux容器添加" && e->args.size() == 2) ||
                (name == "Linux容器取成员" && e->args.size() == 2) ||
                (name == "Linux哈希置入" && e->args.size() == 3) ||
                (name == "Linux哈希取值" && e->args.size() == 2) ||
                (name == "Linux线程启动" && e->args.size() == 1);
            if (containerPrim &&
                !findMethod(ctx, ctx.frame.className, name,
                            e->args.size())) {
                auto kindOf = [&](const std::string& typeName) -> int {
                    std::string base(baseTypeNameView(typeName));
                    if (isArrayTypeName(typeName))
                        fail(e->pos, name + " element type '" +
                                         typeName +
                                         "' is an array; containers "
                                         "hold scalar/text/object "
                                         "elements");
                    if (isStringTypeName(base)) return 2;
                    Ty builtin;
                    if (isBuiltinScalar(base, builtin)) {
                        if (builtin == Ty::F32 || builtin == Ty::F64)
                            return 1;
                        if (builtin == Ty::Ptr || builtin == Ty::Void)
                            return 3;
                        return 0;
                    }
                    if (ctx.classes.count(base)) return 3;
                    fail(e->pos, name + " element type '" + typeName +
                                     "' is not supported (整数/长整数/"
                                     "小数/文本/对象/类)");
                };
                auto kindSuffix = [](int kind) {
                    return kind == 1   ? "f64"
                           : kind == 2 ? "text"
                           : kind == 3 ? "ptr"
                                       : "i64";
                };
                auto lowerValue = [&](const TExprPtr& arg,
                                      int kind) -> E {
                    const char* expected = kind == 1   ? "小数"
                                           : kind == 2 ? "文本"
                                           : kind == 3 ? "对象"
                                                       : "长整数";
                    E value = lowerExpr(ctx, arg, expected);
                    Ty target = kind == 1   ? Ty::F64
                                : kind == 0 ? Ty::I64
                                            : Ty::Ptr;
                    return mkCast(std::move(value), target, e->pos);
                };
                auto finishValue = [&](E call) -> E {
                    Ty target = resolveTy(ctx, expectedType, e->pos);
                    // 逻辑型 rides the i64 kind; a cast to bool is
                    // not a legal IR cast shape, compare instead.
                    if (target == Ty::Bool)
                        return mkBinary(Expr::Ne, std::move(call),
                                        mkNum(0, e->pos), e->pos);
                    return mkCast(std::move(call), target, e->pos);
                };
                E object = mkCast(lowerExpr(ctx, e->args[0].expr),
                                  Ty::Ptr, e->pos);
                auto callPrim = [&](const std::string& symbol) {
                    E call = mkCall(symbol, e->pos);
                    call->sourceName = name;
                    call->args.push_back(std::move(object));
                    return call;
                };
                if (name == "Linux容器长度") {
                    ensureLinuxContainerLength(ctx, e->pos);
                    return callPrim("__aster_cn_t_linux_vec_length");
                }
                if (name == "Linux线程启动") {
                    ensureLinuxThreadStart(ctx, e->pos);
                    return callPrim(
                        "__aster_cn_t_linux_thread_start");
                }
                if (name == "Linux容器添加") {
                    int kind = kindOf(
                        typeOfExpr(ctx, e->args[1].expr));
                    ensureLinuxContainerPush(ctx, e->pos, kind);
                    E call = callPrim(
                        std::string("__aster_cn_t_linux_vec_push_") +
                        kindSuffix(kind));
                    call->args.push_back(
                        lowerValue(e->args[1].expr, kind));
                    return call;
                }
                if (name == "Linux容器取成员") {
                    if (expectedType.empty())
                        fail(e->pos,
                             "Linux容器取成员 needs a typed "
                             "destination (its element kind comes "
                             "from the expected type)");
                    int kind = kindOf(expectedType);
                    ensureLinuxContainerGet(ctx, e->pos, kind);
                    E call = callPrim(
                        std::string("__aster_cn_t_linux_vec_get_") +
                        kindSuffix(kind));
                    call->args.push_back(mkCast(
                        lowerExpr(ctx, e->args[1].expr, "长整数"),
                        Ty::I64, e->pos));
                    return finishValue(std::move(call));
                }
                if (name == "Linux哈希置入") {
                    int keyKind = kindOf(
                        typeOfExpr(ctx, e->args[1].expr));
                    int valKind = kindOf(
                        typeOfExpr(ctx, e->args[2].expr));
                    ensureLinuxHashPut(ctx, e->pos, keyKind, valKind);
                    E call = callPrim(
                        std::string("__aster_cn_t_linux_hash_put_") +
                        kindSuffix(keyKind) + "_" +
                        kindSuffix(valKind));
                    call->args.push_back(
                        lowerValue(e->args[1].expr, keyKind));
                    call->args.push_back(
                        lowerValue(e->args[2].expr, valKind));
                    return call;
                }
                // Linux哈希取值
                if (expectedType.empty())
                    fail(e->pos,
                         "Linux哈希取值 needs a typed destination "
                         "(its value kind comes from the expected "
                         "type)");
                int keyKind =
                    kindOf(typeOfExpr(ctx, e->args[1].expr));
                int valKind = kindOf(expectedType);
                ensureLinuxHashGet(ctx, e->pos, keyKind, valKind);
                E call = callPrim(
                    std::string("__aster_cn_t_linux_hash_get_") +
                    kindSuffix(keyKind) + "_" + kindSuffix(valKind));
                call->args.push_back(
                    lowerValue(e->args[1].expr, keyKind));
                return finishValue(std::move(call));
            }
        }
        if (name == "取数组长度" && e->args.size() == 1) {
            E length = lowerLengthExpr(ctx, e->args[0].expr, e->pos);
            length->sourceName = name;
            return length;
        }
        if (name == "订阅事件")
            fail(e->pos, "订阅事件 is a statement (S-10), not a "
                         "value; write it as its own statement");
        if (name == "延迟任务" && e->args.size() == 1 &&
            !findMethod(ctx, ctx.frame.className, name, e->args.size())) {
            // R6 delay leaf: platform task completed by the runtime
            // timer (td_task_delay_ms). A user method of this name
            // shadows the builtin.
            ensureExternal(ctx, "td_task_delay_ms", {Ty::I32}, Ty::Ptr,
                           name);
            E call = mkCall("td_task_delay_ms", e->pos);
            call->sourceName = name;
            call->args.push_back(lowerExpr(ctx, e->args[0].expr, "整数"));
            return call;
        }
        if (name == "失败")
            fail(e->pos, "失败 is a statement of an @异步方法, not a "
                         "value (S4-N5)");
        if (const TMethodInfo* method = findMethod(
                ctx, ctx.frame.className, name, e->args.size())) {
            TMethodInfo copy = *method;
            return callMethod(ctx, copy, nullptr, e->args, e->pos);
        }
        if (const auto* gm = ctx.globalOwners(name))
    for (const auto& owner : *gm) {
            if (const TMethodInfo* method =
                    findMethod(ctx, owner, name, e->args.size())) {
                TMethodInfo copy = *method;
                return callMethod(ctx, copy, nullptr, e->args, e->pos);
            }
        }
        if (ctx.classes.count(name)) {
            // 类名() construction form: same as 创建 类名.
            auto cls = ctx.classes.find(name);
            if (cls != ctx.classes.end() && cls->second.noCreate)
                fail(e->pos, "@禁止创建对象 class '" + name +
                                 "' cannot be constructed (U-02-3)");
            if (cls != ctx.classes.end()) { cls->second.ctorNeeded = true; segNoteClass(ctx, cls->second.name); }
            E call = mkCall("__aster_cn_new_class_" + hexPart(name), e->pos);
            call->sourceName = name;
            for (const auto& arg : e->args)
                if (!arg.isHole && arg.expr)
                    call->args.push_back(lowerExpr(ctx, arg.expr));
            return call;
        }
        return unresolvedCall(ctx, name, e->args, expectedType, e->pos);
    }
    if (callee->kind == TExprKind::Field) {
        const std::string& member = callee->name;
        // Class-qualified static call: 类.方法(...).
        if (callee->object && callee->object->kind == TExprKind::Name &&
            ctx.classes.count(callee->object->name) &&
            !ctx.frame.locals.count(callee->object->name)) {
            const std::string& className = callee->object->name;
            // Linux 基本库 控制台.输出(内容: 变体型) and the
            // 输出行/输出错误/输出错误行 superset forms: the
            // library declares the 文本 form (no same-arity
            // overload resolution, see 格式化输出 below), so a
            // non-文本 content dispatches here by static type
            // to the matching to-text primitive plus the write
            // primitive. 文本 content keeps the ordinary library
            // call, so existing programs lower identically.
            // Guarded on the library shape (one 文本 parameter):
            // the JVM 基本库 控制台.输出(对象) @code leaf and
            // other same-named classes keep ordinary lookup.
            // Before this dispatch 输出(42) compiled and
            // segfaulted (the integer was written as a text
            // pointer, probe 2026-12-20).
            if (className == "控制台" && e->args.size() == 1 &&
                e->args[0].expr &&
                (member == "输出" || member == "输出行" ||
                 member == "输出错误" || member == "输出错误行")) {
                const TMethodInfo* libMethod =
                    findMethod(ctx, className, member, 1);
                std::string contentType(baseTypeNameView(
                    typeOfExpr(ctx, e->args[0].expr)));
                if (libMethod &&
                    libMethod->paramTypeNames.size() == 1 &&
                    isStringTypeName(
                        libMethod->paramTypeNames[0]) &&
                    !contentType.empty() &&
                    !isStringTypeName(contentType)) {
                    const bool newline =
                        member == "输出行" || member == "输出错误行";
                    const int fd =
                        (member == "输出错误" ||
                         member == "输出错误行")
                            ? 2
                            : 1;
                    const char* convSymbol = nullptr;
                    const char* convName = nullptr;
                    const char* contentArgType = nullptr;
                    void (*ensureConv)(TLoweringContext&,
                                       const TNodePos&) = nullptr;
                    if (contentType == "整数" ||
                        contentType == "长整数") {
                        convSymbol =
                            "__aster_cn_t_linux_long_to_text";
                        convName = "Linux长整数到文本";
                        contentArgType = "长整数";
                        ensureConv = ensureLinuxLongToText;
                    } else if (contentType == "小数" ||
                               contentType == "单精度小数") {
                        convSymbol =
                            "__aster_cn_t_linux_double_to_text";
                        convName = "Linux小数到文本";
                        contentArgType = "小数";
                        ensureConv = ensureLinuxDoubleToText;
                    } else if (contentType == "逻辑型") {
                        convSymbol =
                            "__aster_cn_t_linux_bool_to_text";
                        convName = "Linux逻辑型到文本";
                        contentArgType = "逻辑型";
                        ensureConv = ensureLinuxBoolToText;
                    } else if (contentType == "字符") {
                        convSymbol =
                            "__aster_cn_t_linux_char_to_text";
                        convName = "Linux字符到文本";
                        contentArgType = "字符";
                        ensureConv = ensureLinuxCharToText;
                    } else {
                        fail(e->pos,
                             "控制台." + member + " content type '" +
                                 (contentType.empty()
                                      ? std::string("?")
                                      : contentType) +
                                 "' is not supported (文本/整数/"
                                 "长整数/小数/单精度小数/逻辑型/"
                                 "字符; dispatch is by static "
                                 "type, so a 变体型-typed value "
                                 "has no native equivalent)");
                    }
                    ensureConv(ctx, e->pos);
                    E conv = mkCall(convSymbol, e->pos);
                    conv->sourceName = convName;
                    TExprPtr contentExpr = e->args[0].expr;
                    if (contentType == "单精度小数") {
                        // Widen through a synthesized cast: the
                        // converter primitive takes f64 and a
                        // bare f32 value does not widen for sema.
                        TExprPtr cast = makeTNode<TExpr>();
                        cast->kind = TExprKind::Cast;
                        cast->pos = e->pos;
                        cast->object = contentExpr;
                        cast->type.name = "小数";
                        cast->type.pos = e->pos;
                        contentExpr = std::move(cast);
                    }
                    E content = lowerExpr(ctx, contentExpr,
                                          contentArgType);
                    conv->args.push_back(std::move(content));
                    if (newline)
                        ensureLinuxWriteTextLine(ctx, e->pos);
                    else
                        ensureLinuxWriteText(ctx, e->pos);
                    E call = mkCall(
                        newline
                            ? "__aster_cn_t_linux_write_text_line"
                            : "__aster_cn_t_linux_write_text",
                        e->pos);
                    call->sourceName =
                        newline ? "Linux写文本行" : "Linux写文本";
                    call->args.push_back(mkNum(
                        static_cast<uint64_t>(fd), e->pos));
                    call->args.push_back(std::move(conv));
                    return call;
                }
            }
            // Linux 基本库 控制台.格式化输出(格式, 内容): the
            // original takes one 变体型 content argument, but .t
            // has no same-arity overload resolution (probe
            // 2026-12-20: both calls bound the first overload),
            // so the library declares the 文本 form and lowering
            // dispatches on the content's static type to the
            // matching Linux格式化输出* primitive. Only when the
            // library method is actually in the program; other
            // 控制台 classes keep ordinary method lookup.
            if (className == "控制台" && member == "格式化输出" &&
                e->args.size() == 2 && e->args[0].expr &&
                e->args[1].expr &&
                findMethod(ctx, className, member, 2)) {
                std::string contentType(baseTypeNameView(
                    typeOfExpr(ctx, e->args[1].expr)));
                const char* primName = nullptr;
                const char* primSymbol = nullptr;
                const char* contentArgType = nullptr;
                void (*ensure)(TLoweringContext&, const TNodePos&) =
                    nullptr;
                if (isStringTypeName(contentType)) {
                    primName = "Linux格式化输出文本";
                    primSymbol = "__aster_cn_t_linux_format_text";
                    contentArgType = "文本";
                    ensure = ensureLinuxFormatText;
                } else if (contentType == "整数" ||
                           contentType == "长整数") {
                    primName = "Linux格式化输出长整数";
                    primSymbol = "__aster_cn_t_linux_format_long";
                    contentArgType = "长整数";
                    ensure = ensureLinuxFormatLong;
                } else if (contentType == "逻辑型") {
                    // %s prints 真/假, %d prints 1/0. (Routing
                    // bool/char through the long form never
                    // compiled: the i32 value met an i64
                    // parameter with no widening cast, probe
                    // 2026-12-20.)
                    primName = "Linux格式化输出逻辑型";
                    primSymbol = "__aster_cn_t_linux_format_bool";
                    contentArgType = "逻辑型";
                    ensure = ensureLinuxFormatBool;
                } else if (contentType == "字符") {
                    // %s/%c print the character, %d its code.
                    primName = "Linux格式化输出字符";
                    primSymbol = "__aster_cn_t_linux_format_char";
                    contentArgType = "字符";
                    ensure = ensureLinuxFormatChar;
                } else if (contentType == "小数" ||
                           contentType == "单精度小数") {
                    primName = "Linux格式化输出小数";
                    primSymbol = "__aster_cn_t_linux_format_double";
                    contentArgType = "小数";
                    ensure = ensureLinuxFormatDouble;
                } else {
                    fail(e->pos,
                         "控制台.格式化输出 content type '" +
                             (contentType.empty()
                                  ? std::string("?")
                                  : contentType) +
                             "' is not supported (文本/整数/长整数/"
                             "小数/单精度小数/逻辑型/字符; dispatch "
                             "is by static type, so a 变体型-typed "
                             "value has no native equivalent)");
                }
                ensure(ctx, e->pos);
                E call = mkCall(primSymbol, e->pos);
                call->sourceName = primName;
                call->args.push_back(mkCast(
                    lowerExpr(ctx, e->args[0].expr, "文本"),
                    tyPtrToElem(Ty::U8), e->pos));
                TExprPtr contentExpr = e->args[1].expr;
                if (contentType == "单精度小数") {
                    TExprPtr cast = makeTNode<TExpr>();
                    cast->kind = TExprKind::Cast;
                    cast->pos = e->pos;
                    cast->object = contentExpr;
                    cast->type.name = "小数";
                    cast->type.pos = e->pos;
                    contentExpr = std::move(cast);
                }
                E content = lowerExpr(ctx, contentExpr,
                                      contentArgType);
                if (std::string(contentArgType) == "文本")
                    content = mkCast(std::move(content),
                                     tyPtrToElem(Ty::U8), e->pos);
                call->args.push_back(std::move(content));
                return call;
            }
            if (const TMethodInfo* method =
                    findMethod(ctx, className, member, e->args.size())) {
                TMethodInfo copy = *method;
                return callMethod(ctx, copy, nullptr, e->args, e->pos);
            }
            return unresolvedCall(ctx, className + "." + member, e->args,
                                  expectedType, e->pos);
        }
        std::string objType = typeOfExpr(ctx, callee->object);
        if (baseTypeNameView(objType) == "任务" ||
            baseTypeNameView(objType) == "任务组") {
            const bool isGroup = baseTypeNameView(objType) == "任务组";
            struct Api { const char* member; const char* symbol;
                         Ty ret; int args; };
            static const Api kTaskApi[] = {
                {"取消", "td_task_cancel", Ty::I32, 0},
            };
            static const Api kGroupApi[] = {
                {"启动", "td_task_group_start", Ty::Void, 1},
                {"全部完成", "td_task_group_all_done", Ty::Ptr, 0},
                {"取消全部", "td_task_group_cancel_all", Ty::Void, 0},
            };
            const Api* table = isGroup ? kGroupApi : kTaskApi;
            const size_t count = isGroup ? 3 : 1;
            for (size_t i = 0; i < count; ++i) {
                if (member != table[i].member) continue;
                if (static_cast<int>(e->args.size()) != table[i].args)
                    fail(e->pos, std::string(isGroup ? "任务组." : "任务.") +
                                     member + " argument count");
                std::vector<Ty> params = {Ty::Ptr};
                if (table[i].args == 1) params.push_back(Ty::Ptr);
                ensureExternal(ctx, table[i].symbol, params, table[i].ret,
                               member);
                E call = mkCall(table[i].symbol, e->pos);
                call->sourceName = member;
                call->args.push_back(
                    mkCast(lowerExpr(ctx, callee->object), Ty::Ptr, e->pos));
                if (table[i].args == 1)
                    call->args.push_back(mkCast(
                        lowerExpr(ctx, e->args[0].expr), Ty::Ptr, e->pos));
                if (member == "取消") {
                    E cmp = mkExpr(Expr::Ne, e->pos);
                    cmp->a = std::move(call);
                    cmp->b = mkNum(0, e->pos);
                    return cmp;
                }
                return call;
            }
            fail(e->pos, std::string(isGroup ? "任务组" : "任务") +
                             " has no member '" + member + "' (R6 API)");
        }
        if (const TMethodInfo* method =
                findMethod(ctx, objType, member, e->args.size())) {
            TMethodInfo copy = *method;
            bool direct = callee->object &&
                          callee->object->kind == TExprKind::Super;
            return callMethod(ctx, copy, callee->object, e->args, e->pos,
                              direct);
        }
        // Property read used as a call is an error in .t (T-07), but
        // an unresolved member call is a cross-file reference.
        E receiver = lowerExpr(ctx, callee->object);
        std::string qualified =
            (objType.empty() ? std::string("?") : objType) + "." + member;
        return unresolvedCall(ctx, qualified, e->args, expectedType, e->pos,
                              std::move(receiver), objType);
    }
    // Call through a value (function-typed field/variable): classic
    // Call with the callee in `a`.
    E call = mkExpr(Expr::Call, e->pos);
    call->a = lowerExpr(ctx, callee);
    for (const auto& arg : e->args)
        if (!arg.isHole && arg.expr)
            call->args.push_back(lowerExpr(ctx, arg.expr));
    return call;
}

E lowerBinaryExpr(TLoweringContext& ctx, const TExprPtr& e,
                  const std::string& expectedType) {
    const std::string& op = e->op;
    std::string leftType = typeOfExpr(ctx, e->object);
    std::string rightType = typeOfExpr(ctx, e->rhs);
    // Operator overload dispatch by receiver static type. Builtin
    // numeric/bool/string/null semantics win over overloads
    // (T-OPERATOR-SPEC.md §5.1); `?` is a binary operator, `^` xor.
    bool valueTypedLeft = false;
    if (auto cls = ctx.classes.find(baseTypeNameView(leftType));
        cls != ctx.classes.end() &&
        !cls->second.valueTypeName.empty())
        valueTypedLeft = isNumericTypeName(
            baseTypeNameView(cls->second.valueTypeName));
    const bool builtinLeft =
        isNumericTypeName(baseTypeNameView(leftType)) ||
        isStringTypeName(baseTypeNameView(leftType)) || leftType == "空" ||
        leftType.empty() || valueTypedLeft;
    if (!builtinLeft || op == "?") {
        // `?` has no builtin semantics on any left type, so an
        // overload on a builtin left (文本.?(包含) in the Linux
        // 基本库) still dispatches; other operators keep the
        // builtin-wins rule above.
        if (const TMethodInfo* method = findOperator(ctx, leftType, op)) {
            TMethodInfo copy = *method;
            TCallArg arg;
            arg.expr = e->rhs;
            arg.pos = e->pos;
            return callMethod(ctx, copy, e->object, {arg}, e->pos, true);
        }
    }
    if (op == "?" && builtinLeft)
        fail(e->pos, "operator ? has no overload on type '" + leftType +
                         "' (? is a binary operator, not a conditional)");
    // String concatenation / comparison via the bilingual runtime
    // externals (T-10 representation: NUL-terminated UTF-8).
    if (op == "+" && (isStringTypeName(baseTypeNameView(leftType)) ||
                      isStringTypeName(baseTypeNameView(rightType)))) {
        ensureStrConcat(ctx, e->pos);
        E call = mkCall("__aster_cn_str_concat", e->pos);
        // A non-text operand (proxy/peer instance, 对象)
        // converts to 文本 first (object-to-text); casting
        // its jobject/native pointer straight to char* copied
        // object bytes as text (insert probe, 2026-12-19).
        auto operand = [&](const TExprPtr& side,
                           const std::string& sideType) {
            E value = lowerExpr(ctx, side, "文本");
            if (!sideType.empty() &&
                !isStringTypeName(baseTypeNameView(sideType)))
                value = convertValue(ctx, std::move(value),
                                     sideType, "文本", e->pos);
            return mkCast(std::move(value), tyPtrToElem(Ty::U8),
                          e->pos);
        };
        call->args.push_back(operand(e->object, leftType));
        call->args.push_back(operand(e->rhs, rightType));
        return mkCast(std::move(call), Ty::string(), e->pos);
    }
    if ((op == "==" || op == "!=" || op == "<" || op == ">" ||
         op == "<=" || op == ">=") &&
        isStringTypeName(baseTypeNameView(leftType)) &&
        isStringTypeName(baseTypeNameView(rightType))) {
        ensureStrOrder(ctx, e->pos);
        E call = mkCall("__aster_cn_str_order", e->pos);
        call->args.push_back(mkCast(lowerExpr(ctx, e->object, "文本"),
                                    tyPtrToElem(Ty::U8), e->pos));
        call->args.push_back(mkCast(lowerExpr(ctx, e->rhs, "文本"),
                                    tyPtrToElem(Ty::U8), e->pos));
        Expr::Kind kind = op == "==" ? Expr::Eq
                          : op == "!=" ? Expr::Ne
                          : op == "<" ? Expr::Lt
                          : op == ">" ? Expr::Gt
                          : op == "<=" ? Expr::Le
                                       : Expr::Ge;
        E cmp = mkExpr(kind, e->pos);
        cmp->a = std::move(call);
        cmp->b = mkNum(0, e->pos);
        return cmp;
    }
    Expr::Kind kind;
    if (op == "+") kind = Expr::Add;
    else if (op == "-") kind = Expr::Sub;
    else if (op == "*") kind = Expr::Mul;
    else if (op == "/") kind = Expr::Div;
    else if (op == "%") kind = Expr::Mod;
    else if (op == "==") kind = Expr::Eq;
    else if (op == "!=") kind = Expr::Ne;
    else if (op == "<") kind = Expr::Lt;
    else if (op == ">") kind = Expr::Gt;
    else if (op == "<=") kind = Expr::Le;
    else if (op == ">=") kind = Expr::Ge;
    else if (op == "且" || op == "&&") kind = Expr::And;
    else if (op == "或" || op == "||") kind = Expr::Or;
    else if (op == "&") kind = Expr::BitAnd;
    else if (op == "|") kind = Expr::BitOr;
    else if (op == "^") kind = Expr::BitXor;
    else if (op == "<<") kind = Expr::Shl;
    else if (op == ">>") kind = Expr::Shr;
    else fail(e->pos, "unsupported binary operator '" + op + "'");
    E result = mkExpr(kind, e->pos);
    std::string leftExpected = isNumericTypeName(baseTypeNameView(rightType))
                                   ? rightType
                                   : expectedType;
    std::string rightExpected = isNumericTypeName(baseTypeNameView(leftType))
                                    ? leftType
                                    : expectedType;
    result->a = lowerExpr(ctx, e->object, leftExpected);
    result->b = lowerExpr(ctx, e->rhs, rightExpected);
    // Mixed int/float arithmetic (长整数 * 100.0 in
    // 安卓_系统操作工具.t): cast the integer side to the float
    // type, and 单精度 to 小数, as Java promotion does.
    auto floatTyOf = [](const std::string& typeName, Ty& out) {
        std::string base = baseTypeName(typeName);
        if (base == "小数" || base == "双精度小数" || base == "double") {
            out = Ty::F64;
            return true;
        }
        if (base == "单精度小数" || base == "float") {
            out = Ty::F32;
            return true;
        }
        return false;
    };
    Ty leftFloat, rightFloat;
    bool leftIsFloat = floatTyOf(leftType, leftFloat);
    bool rightIsFloat = floatTyOf(rightType, rightFloat);
    if (leftIsFloat || rightIsFloat) {
        Ty target = (leftIsFloat && leftFloat.k == Ty::F64) ||
                            (rightIsFloat && rightFloat.k == Ty::F64)
                        ? Ty::F64
                        : Ty::F32;
        if (!leftIsFloat || leftFloat.k != target.k)
            result->a = mkCast(std::move(result->a), target, e->pos);
        if (!rightIsFloat || rightFloat.k != target.k)
            result->b = mkCast(std::move(result->b), target, e->pos);
    }
    return result;
}

// Value-output rules (@值输出规则) as implicit actions. The
// theme rule is the one with a lowering expansion today:
// 主题资源 is a resource-constant class (@常量类型（整数）
// @需求值类型（文本） @值输出规则（"@android/theme"） in
// 安卓_资源.t): its value is the style resource id, and the text
// initializer is the theme name (`变量 蓝色主题 : 主题资源 =
// "Blue"`, tieapp_olduser_md). The id is assigned by the
// packaging driver, after lowering, so the initializer lowers to
// a symbolic global the driver fills with the assigned
// style/<name> id (and rejects when no @主题配置 declares that
// theme). Without packaging (build-t) the global stays 0: no
// resources exist to reference.
//
// The planner keys on the annotation, not the class name, so any
// class bound to "@android/theme" gets the same action; the
// legacy bare-name trigger stays for single-file lowering where
// 安卓_资源.t is not in the program. Other rules
// (@android/drawable, @android/string, ...) record a
// ValueRuleOther action and keep the legacy interned-text
// expansion until packaging grows a resource-collection
// expansion for them; the count in the dump is the visible gap.
bool planValueRuleAction(TLoweringContext& ctx,
                         const std::string& expectedType,
                         const TNodePos& pos, TImplicitAction& action) {
    const std::string base = baseTypeName(expectedType);
    if (base.empty()) return false;
    std::string rule;
    auto cls = ctx.classes.find(base);
    if (cls != ctx.classes.end() && cls->second.decl) {
        if (const TAnnotation* ann =
                findAnn(cls->second.decl->annotations, "值输出规则"))
            rule = annArgText(*ann);
    }
    if (rule.empty() && base != "主题资源") return false;
    action.srcType = "文本";
    action.targetType = expectedType;
    action.detail = rule.empty() ? "@android/theme" : rule;
    action.line = pos.line;
    action.column = pos.column;
    action.kind = action.detail == "@android/theme"
                      ? TImplicitActionKind::ValueRuleTheme
                      : TImplicitActionKind::ValueRuleOther;
    ctx.recordImplicit(tImplicitActionKindName(action.kind));
    return true;
}

// Expand a ValueRuleTheme action: the symbolic style-id global.
E expandValueRuleTheme(TLoweringContext& ctx,
                       const TImplicitAction& action,
                       const std::string& themeName,
                       const TNodePos& pos) {
    std::string symbol =
        "__aster_cn_style_id_" + hexPart(themeName);
    if (ctx.globalNames.insert(symbol)) {
        Global global;
        global.name = symbol;
        global.sourceName = "style/" + themeName;
        global.ty = Ty::I32;
        global.align = 4;
        global.isConst = true;
        ctx.result.globals.push_back(std::move(global));
        ctx.note(baseTypeName(action.targetType) + " '" + themeName +
                 "' lowers to symbolic style id " + symbol +
                 " (filled by build-t-apk packaging)");
    }
    return mkVar(symbol, pos);
}

E lowerExpr(TLoweringContext& ctx, const TExprPtr& e,
            const std::string& expectedType) {
    if (!e) fail(TNodePos{}, "missing expression");
    switch (e->kind) {
    case TExprKind::Literal: {
        switch (e->literalKind) {
        case TLiteralKind::Int:
        case TLiteralKind::Long: {
            bool ok = false;
            int64_t value = parseIntLiteral(*e, ok);
            if (!ok) fail(e->pos, "bad integer literal '" + e->literalText + "'");
            E num = mkNum(static_cast<uint64_t>(value), e->pos);
            if (e->literalKind == TLiteralKind::Long)
                num->suffix = Expr::LSL;
            return num;
        }
        case TLiteralKind::Float:
        case TLiteralKind::Double: {
            E num = mkNum(0, e->pos);
            num->isFloat = true;
            num->fv = std::strtod(e->literalText.c_str(), nullptr);
            return num;
        }
        case TLiteralKind::Char: {
            // Decoded value's first code point (Java char = U16).
            uint32_t cp = 0;
            const std::string& s = e->literalValue;
            if (!s.empty()) {
                unsigned char c = static_cast<unsigned char>(s[0]);
                if (c < 0x80) cp = c;
                else if ((c & 0xE0) == 0xC0 && s.size() > 1)
                    cp = ((c & 0x1F) << 6) |
                         (static_cast<unsigned char>(s[1]) & 0x3F);
                else if ((c & 0xF0) == 0xE0 && s.size() > 2)
                    cp = ((c & 0x0F) << 12) |
                         ((static_cast<unsigned char>(s[1]) & 0x3F) << 6) |
                         (static_cast<unsigned char>(s[2]) & 0x3F);
                else cp = c;
            }
            return mkNum(cp, e->pos);
        }
        case TLiteralKind::String:
        case TLiteralKind::LongString: {
            TImplicitAction valueRule;
            if (planValueRuleAction(ctx, expectedType, e->pos,
                                    valueRule) &&
                valueRule.kind == TImplicitActionKind::ValueRuleTheme)
                return expandValueRuleTheme(ctx, valueRule,
                                            e->literalValue, e->pos);
            E str = mkExpr(Expr::String, e->pos);
            str->name = internString(ctx, e->literalValue);
            str->isStringValue = true;
            return str;
        }
        case TLiteralKind::Bool: {
            const bool value = e->literalValue == "真" ||
                               e->literalText == "真" ||
                               e->literalText == "true";
            E num = mkNum(value ? 1 : 0, e->pos);
            num->boolLit = true;
            return num;
        }
        case TLiteralKind::Null:
            return mkNum(0, e->pos); // E-01-2: null is Num 0
        }
        fail(e->pos, "bad literal");
    }
    case TExprKind::Name: return lowerNameExpr(ctx, e, expectedType);
    case TExprKind::This: return mkVar(selfVarName(ctx), e->pos);
    case TExprKind::Super: {
        E self = mkVar(selfVarName(ctx), e->pos);
        auto cls = ctx.classes.find(ctx.frame.className);
        if (cls != ctx.classes.end() && !cls->second.baseName.empty()) {
            auto base = ctx.classes.find(cls->second.baseName);
            if (base != ctx.classes.end() && base->second.sid >= 0)
                return mkCast(std::move(self), Ty::ptrTo(base->second.sid),
                              e->pos);
        }
        return self;
    }
    case TExprKind::Field: return lowerFieldExpr(ctx, e, expectedType);
    case TExprKind::Call: return lowerCallExpr(ctx, e, expectedType);
    case TExprKind::Index: {
        std::string objType = typeOfExpr(ctx, e->object);
        if (const TMethodInfo* method = findOperator(ctx, objType, "[]")) {
            TMethodInfo copy = *method;
            TCallArg arg;
            arg.expr = e->index;
            arg.pos = e->pos;
            return callMethod(ctx, copy, e->object, {arg}, e->pos, true);
        }
        E index = mkExpr(Expr::Index, e->pos);
        // Indexing an opaque/unknown-typed value (element type not
        // knowable in this program, e.g. 子文件数组 from a later-batch
        // 文件 class in 结绳_文件操作.t): cast to a pointer-to-element
        // so the classic AST stays well-typed; the unresolved type
        // already carries its TD-F-301 note.
        Ty objBuiltin;
        const bool opaqueObj =
            !isArrayTypeName(objType) &&
            !isStringTypeName(baseTypeNameView(objType)) &&
            (objType == "对象" || objType.empty() ||
             (!isBuiltinScalar(baseTypeNameView(objType), objBuiltin) &&
              !ctx.classes.count(baseTypeNameView(objType))));
        if (opaqueObj) {
            std::string elem = expectedType.empty() ? "对象"
                                                    : expectedType;
            index->a = mkCast(lowerExpr(ctx, e->object),
                              tyPtrToElem(resolveTy(ctx, elem, e->pos)),
                              e->pos);
            index->b = lowerExpr(ctx, e->index, "整数");
            return index;
        }
        if (e->object && e->object->kind == TExprKind::Name &&
            ctx.frame.arrayLocals.count(e->object->name)) {
            index->name = e->object->name;
            index->a = lowerExpr(ctx, e->index, "整数");
        } else if (e->object && e->object->kind == TExprKind::Name &&
                   ctx.frame.locals.count(e->object->name)) {
            // Array-typed parameter/local pointer: a = base, b = index.
            index->a = mkVar(e->object->name, e->pos);
            index->b = lowerExpr(ctx, e->index, "整数");
        } else {
            index->a = lowerExpr(ctx, e->object);
            index->b = lowerExpr(ctx, e->index, "整数");
        }
        return index;
    }
    case TExprKind::ArrayLiteral: {
        // P6 batch 2: an array literal in value position (call
        // argument `{键, 值}` in JVM_基本数据结构.t, return, local
        // initializer) builds a heap array with the length header
        // through a synthetic constructor function.
        std::string elem = elemTypeName(expectedType);
        if ((elem == expectedType || elem.empty()) &&
            !e->elements.empty())
            elem = typeOfExpr(ctx, e->elements[0]);
        if (elem.empty()) elem = "对象";
        Ty elemTy = resolveTy(ctx, elem, e->pos);
        std::string symbol = ensureArrayLitFn(
            ctx, elemTy, static_cast<uint32_t>(e->elements.size()),
            e->pos);
        E call = mkCall(symbol, e->pos);
        for (const auto& element : e->elements) {
            std::string srcType = typeOfExpr(ctx, element);
            E value = lowerExpr(ctx, element, elem);
            call->args.push_back(convertValue(
                ctx, std::move(value), srcType, elem, e->pos));
        }
        return mkCast(std::move(call), tyPtrToElem(elemTy), e->pos);
    }
    case TExprKind::Table:
        fail(e->pos, "property table outside @组件配置 (T-06)");
    case TExprKind::Tuple: {
        // E-06: a tuple at a conversion site whose target class has
        // an `=` operator of matching arity is that conversion call
        // (`变量 新坐标 : 坐标 = (x, y)` in JVM_基本数据结构.t).
        // Anywhere else it stays an explicit error, never a guess.
        if (!expectedType.empty() &&
            isClassType(ctx, baseTypeNameView(expectedType))) {
            if (const TMethodInfo* conv =
                    findOperator(ctx, expectedType, "=")) {
                if (conv->paramTypeNames.size() == e->elements.size()) {
                    TMethodInfo copy = *conv;
                    std::vector<TCallArg> args;
                    for (const auto& element : e->elements) {
                        TCallArg arg;
                        arg.expr = element;
                        arg.pos = e->pos;
                        args.push_back(arg);
                    }
                    return callMethod(ctx, copy, nullptr, args,
                                      e->pos, true);
                }
            }
        }
        fail(e->pos, "多元表达式 (tuple) has no classic-AST lowering "
                     "outside construction/conversion sites (E-06-1)");
    }
    case TExprKind::Create: {
        // 创建 集合模板类<模板类型1> inside a generic body names
        // the current instantiation: substitute the enclosing
        // class's generic parameters first (the 集合 = conversion
        // in stdlib-t-linux/数据结构.t creates its own result).
        std::string rendered = renderTypeName(e->type);
        auto enclosing = ctx.classes.find(ctx.frame.className);
        if (enclosing != ctx.classes.end())
            rendered = substType(enclosing->second,
                                 std::move(rendered));
        std::string className = concreteClassName(ctx, rendered);
        if (baseTypeNameView(className) == "任务组") {
            // Opaque group identity object (R6 registry key); the
            // runtime supplies it on both carriers.
            ensureExternal(ctx, "td_task_group_new", {}, Ty::Ptr,
                           "任务组");
            return mkCall("td_task_group_new", e->pos);
        }
        auto cls = ctx.classes.find(className);
        if (cls == ctx.classes.end())
            cls = ctx.classes.find(baseTypeNameView(className));
        if (cls == ctx.classes.end()) {
            ctx.unresolved(e->pos, "created type '" + className + "'");
            return mkNum(0, e->pos);
        }
        if (cls->second.noCreate)
            fail(e->pos, "@禁止创建对象 class '" + className +
                             "' cannot be constructed with 创建 (U-02-3)");
        if (cls->second.isProxy)
            fail(e->pos, "@指代类 class '" + className +
                             "' is constructed through its binding, "
                             "not 创建 (P4)");
        cls->second.ctorNeeded = true;
        segNoteClass(ctx, cls->second.name);
        E call = mkCall("__aster_cn_new_class_" + hexPart(cls->second.name),
                        e->pos);
        call->sourceName = className;
        return call;
    }
    case TExprKind::Cast: {
        std::string target = renderTypeName(e->type);
        std::string src = typeOfExpr(ctx, e->object);
        E value = lowerExpr(ctx, e->object, target);
        return convertValue(ctx, std::move(value), src, target, e->pos);
    }
    case TExprKind::Belongs: {
        // E-08 (P3 choice): static fold when the static type decides
        // it; otherwise a runtime type-check primitive (P5).
        std::string src = typeOfExpr(ctx, e->object);
        std::string target = renderTypeName(e->type);
        if (!src.empty() && isClassType(ctx, src)) {
            E num = mkNum(isSubclassOf(ctx, src, target) ? 1 : 0, e->pos);
            num->boolLit = true;
            return num;
        }
        ensureExternal(ctx, "__aster_cn_t_instanceof", {Ty::Ptr, Ty::Ptr},
                       Ty::Bool, "属于");
        ctx.note("属于 lowered to __aster_cn_t_instanceof runtime "
                 "primitive at " +
                 std::to_string(e->pos.line) + " (E-08, P5 supplies it)");
        E call = mkCall("__aster_cn_t_instanceof", e->pos);
        call->args.push_back(lowerExpr(ctx, e->object));
        E name = mkExpr(Expr::String, e->pos);
        name->name = internString(ctx, target);
        name->isStringValue = true;
        call->args.push_back(mkCast(std::move(name), Ty::Ptr, e->pos));
        return call;
    }
    case TExprKind::Assign:
        fail(e->pos, "assignment in nested expression position has no "
                     "classic-AST node (E-09-1); write it as a statement");
    case TExprKind::Swap:
        fail(e->pos, "交换 (<=>) in nested expression position (S-14); "
                     "write it as a statement");
    case TExprKind::Binary: return lowerBinaryExpr(ctx, e, expectedType);
    case TExprKind::Unary: {
        if (e->op == "!") {
            E result = mkExpr(Expr::Not, e->pos);
            result->a = lowerExpr(ctx, e->object, "逻辑型");
            return result;
        }
        if (e->op == "-") {
            E result = mkExpr(Expr::Neg, e->pos);
            result->a = lowerExpr(ctx, e->object, expectedType);
            return result;
        }
        if (e->op == "+") return lowerExpr(ctx, e->object, expectedType);
        if (e->op == "~") {
            E result = mkExpr(Expr::BitNot, e->pos);
            result->a = lowerExpr(ctx, e->object, expectedType);
            return result;
        }
        fail(e->pos, "unsupported unary operator '" + e->op + "'");
    }
    case TExprKind::Await: {
        // P5 R6: 等待 is a suspend point of the async state machine,
        // which handles it as a statement, a variable initializer, or
        // an assignment right-hand side. Anywhere else (nested in an
        // expression, or outside an @异步方法) is an explicit error,
        // never a silent direct call.
        if (!ctx.frame.async)
            fail(e->pos, "等待 only inside an @异步方法 (S-11)");
        fail(e->pos, "等待 nested in an expression is not supported "
                     "by the R6 state machine; assign it to a "
                     "variable first");
    }
    case TExprKind::Return:
        fail(e->pos, "返回 in nested expression position");
    case TExprKind::BreakLoop:
    case TExprKind::ContinueLoop:
        fail(e->pos, "退出循环/跳过循环 in nested expression position");
    case TExprKind::Code: {
        // S-13-2: single-line code in value position -> placeholder.
        std::string symbol = "__aster_cn_t_code_" +
                             std::to_string(ctx.nextCode++);
        ctx.binding("binding:code", ctx.frame.className,
                    ctx.frame.methodName, e->javaRawText, e->pos);
        ++ctx.result.codeBlockCount;
        ctx.result.codeLeaves.push_back(
            {symbol, ctx.frame.className, ctx.frame.methodName,
             "code-expr", e->pos.line,
             collectCodeCaptures(ctx, e->javaRawText),
             ctx.frame.inEventBody, e->javaRawText});
        Ty ret = expectedType.empty()
                     ? Ty::Ptr
                     : resolveTy(ctx, expectedType, e->pos);
        ensureExternal(ctx, symbol, {}, ret, "code");
        return mkCall(symbol, e->pos);
    }
    case TExprKind::TypeName: {
        E name = mkExpr(Expr::String, e->pos);
        name->name = internString(ctx, renderTypeName(e->type));
        name->isStringValue = true;
        return name;
    }
    }
    fail(e->pos, "unsupported expression");
}

// ---------------------------------------------------------------------------
// Statement lowering (S-01..S-15)
// ---------------------------------------------------------------------------

std::vector<Stmt> lowerAssign(TLoweringContext& ctx, const TExprPtr& target,
                              const TExprPtr& rhs, const TNodePos& pos);

std::vector<Stmt> lowerVarDecl(TLoweringContext& ctx, const TFieldDecl& field,
                               const TNodePos& pos) {
    checkAnnotations(ctx, field.annotations, ctx.frame.className, field.name,
                     nullptr, fieldInitTextOf(field));
    std::string typeName =
        field.hasType ? renderTypeName(field.type) : "";
    if (!ctx.frame.className.empty()) {
        auto cls = ctx.classes.find(ctx.frame.className);
        if (cls != ctx.classes.end())
            typeName = substType(cls->second, std::move(typeName));
    }
    if (typeName.empty() && field.hasInit)
        typeName = typeOfExpr(ctx, field.init);
    if (typeName.empty() && field.hasInit && field.init) {
        // P6 batch 2: initializer type is not knowable in this
        // program (e.g. 文本.到字节集 in 结绳_加解密工具.t, whose
        // defining class is a later batch). The value is an opaque
        // object pointer, like every other unresolved reference;
        // recorded, not silent.
        typeName = "对象";
        ctx.note("TD-F-301 variable '" + field.name +
                 "' initializer type unresolved at " +
                 (ctx.currentFile.empty() ? std::string()
                                          : ctx.currentFile + ":") +
                 std::to_string(pos.line) +
                 " (opaque 对象 placeholder)");
    }
    if (typeName.empty())
        fail(pos, "variable '" + field.name +
                      "' has neither a type nor an initializer (S-01)");
    ctx.frame.locals[field.name] = typeName;
    std::vector<Stmt> out;
    // Array literal initializer (E-04): a heap array with the
    // length header (P6 batch 2), built by the synthetic
    // array-literal constructor so the value can be passed,
    // returned and length-read like any other .t array.
    if (field.hasInit && field.init &&
        field.init->kind == TExprKind::ArrayLiteral) {
        std::string elem = elemTypeName(typeName);
        if ((elem == typeName || elem.empty()) &&
            !field.init->elements.empty())
            elem = typeOfExpr(ctx, field.init->elements[0]);
        if (elem.empty()) elem = "对象";
        ctx.frame.locals[field.name] = elem + "[]";
        Stmt let = mkStmt(Stmt::Let, pos);
        let.name = field.name;
        Ty elemTy = resolveTy(ctx, elem, pos);
        let.ty = tyPtrToElem(elemTy);
        let.isPtr = true;
        let.isConst = field.isConst;
        let.expr = lowerExpr(ctx, field.init, elem + "[]");
        out.push_back(std::move(let));
        return out;
    }
    Stmt let = mkStmt(Stmt::Let, pos);
    let.name = field.name;
    let.isConst = field.isConst;
    // Fixed-size array declaration 整数[10].
    if (field.hasType && !field.type.arrayDims.empty() &&
        field.type.arrayDims[0].hasSize) {
        std::string elem = renderTypeName(
            TTypeRef{field.type.name, field.type.genericArgs, {}, false,
                     field.type.pos});
        // Literal size, or a runtime size expression
        // (`变量 像素数据组: 整数[宽度*高度]` in 图像/安卓_图像类.t,
        // P6 third segment): the heap allocation takes either.
        E countExpr;
        if (field.type.arrayDims[0].size &&
            field.type.arrayDims[0].size->kind == TExprKind::Literal) {
            bool ok = false;
            int64_t count =
                parseIntLiteral(*field.type.arrayDims[0].size, ok);
            if (!ok || count <= 0)
                fail(pos, "array size must be a positive constant");
            countExpr = mkNum(static_cast<uint64_t>(count), pos);
        } else if (field.type.arrayDims[0].size) {
            countExpr = lowerExpr(ctx, field.type.arrayDims[0].size,
                                  "整数");
        } else {
            fail(pos, "array size must be a constant (S-01)");
        }
        // .t arrays are heap objects (Java semantics): a fixed-size
        // declaration allocates through the arena, so the value can
        // be returned/passed like any other array reference. (A
        // classic local array would also need a constant broadcast
        // initializer, which float elements cannot express.)
        ensureAllocArray(ctx, pos);
        ctx.frame.locals[field.name] = elem + "[]";
        Ty elemTy = resolveTy(ctx, elem, pos);
        let.ty = tyPtrToElem(elemTy);
        let.isPtr = true;
        E alloc = mkCall("__aster_cn_t_alloc_array", pos);
        alloc->args.push_back(std::move(countExpr));
        alloc->args.push_back(mkNum(tySize(elemTy), pos));
        let.expr = mkCast(std::move(alloc), tyPtrToElem(elemTy), pos);
        out.push_back(std::move(let));
        return out;
    }
    let.ty = resolveTy(ctx, typeName, pos);
    let.isPtr = let.ty.k == Ty::Ptr;
    let.isBool = let.ty == Ty::Bool;
    if (field.hasInit && field.init) {
        std::string srcType = typeOfExpr(ctx, field.init);
        E value = lowerExpr(ctx, field.init, typeName);
        let.expr = convertValue(ctx, std::move(value), srcType, typeName,
                                pos);
    } else {
        // Auto-create (T-02 / U-02-2, P3 choice): a non-nullable
        // class-typed local with no initializer is constructed at
        // its declaration point, unless the class forbids creation
        // or is a value type. A proxy (@指代类) type constructs
        // its Java target through the bootstrap (see
        // proxyAutoCreateOwner). Nullable (`?`) suppresses it.
        const bool nullable = field.hasType && field.type.nullable;
        auto cls = ctx.classes.find(baseTypeNameView(typeName));
        std::string proxyOwner =
            nullable ? std::string()
                     : proxyAutoCreateOwner(ctx, typeName);
        if (!proxyOwner.empty()) {
            let.expr = proxyAutoCreateCall(ctx, proxyOwner, pos);
        } else if (!nullable && cls != ctx.classes.end() &&
                   !cls->second.isProxy &&
                   cls->second.valueTypeName.empty() &&
                   !cls->second.noCreate &&
                   !isArrayTypeName(typeName)) {
            cls->second.ctorNeeded = true;
            segNoteClass(ctx, cls->second.name);
            let.expr = mkCall(
                "__aster_cn_new_class_" + hexPart(cls->second.name), pos);
            let.expr->sourceName = typeName;
        } else {
            let.expr = defaultValue(ctx, typeName, pos);
        }
    }
    out.push_back(std::move(let));
    return out;
}

std::vector<Stmt> lowerAssign(TLoweringContext& ctx, const TExprPtr& target,
                              const TExprPtr& rhs, const TNodePos& pos) {
    std::vector<Stmt> out;
    if (!target) fail(pos, "assignment without a target");
    if (target->kind == TExprKind::Name) {
        const std::string& name = target->name;
        if (ctx.frame.locals.count(name)) {
            std::string targetType = ctx.frame.locals[name];
            std::string srcType = typeOfExpr(ctx, rhs);
            Stmt assign = mkStmt(Stmt::Assign, pos);
            assign.name = name;
            E value = lowerExpr(ctx, rhs, targetType);
            assign.expr = convertValue(ctx, std::move(value), srcType,
                                       targetType, pos);
            out.push_back(std::move(assign));
            return out;
        }
        // Field before property (T-07 / OP-6).
        if (const TFieldInfo* field =
                findField(ctx, ctx.frame.className, name)) {
            if (field->isConst)
                fail(pos, "cannot assign to constant '" + name + "'");
            std::string srcType = typeOfExpr(ctx, rhs);
            E value = lowerExpr(ctx, rhs, field->typeName);
            value = convertValue(ctx, std::move(value), srcType,
                                 field->typeName, pos);
            if (field->isStatic) {
                Stmt assign = mkStmt(Stmt::Assign, pos);
                assign.name = field->globalName;
                assign.expr = std::move(value);
                out.push_back(std::move(assign));
            } else {
                Stmt assign = mkStmt(Stmt::FieldAssign, pos);
                E access = mkExpr(Expr::Field, pos);
                access->a = mkVar(selfVarName(ctx), pos);
                access->name = name;
                assign.idx = std::move(access);
                assign.expr = std::move(value);
                out.push_back(std::move(assign));
            }
            return out;
        }
        if (const TPropInfo* prop =
                findProp(ctx, ctx.frame.className, name, false)) {
            TCallArg arg;
            arg.expr = rhs;
            arg.pos = pos;
            E call = mkCall(prop->symbol, pos);
            call->sourceName = name;
            if (!ctx.frame.isStatic)
                call->args.push_back(castReceiverToOwner(
                    ctx, prop->owner, ctx.frame.className,
                    mkVar(selfVarName(ctx), pos), pos));
            std::string srcType = typeOfExpr(ctx, rhs);
            E value = lowerExpr(ctx, rhs, prop->typeName);
            call->args.push_back(convertValue(ctx, std::move(value), srcType,
                                              prop->typeName, pos));
            Stmt stmt = mkStmt(Stmt::Expr, pos);
            stmt.expr = std::move(call);
            out.push_back(std::move(stmt));
            return out;
        }
        if (const auto* gm = ctx.globalOwners(name))
    for (const auto& owner : *gm) {
            if (const TFieldInfo* field = findField(ctx, owner, name)) {
                if (!field->isStatic) continue;
                if (field->isConst)
                    fail(pos, "cannot assign to constant '" + name + "'");
                Stmt assign = mkStmt(Stmt::Assign, pos);
                assign.name = field->globalName;
                std::string srcType = typeOfExpr(ctx, rhs);
                E value = lowerExpr(ctx, rhs, field->typeName);
                assign.expr = convertValue(ctx, std::move(value),
                                           srcType, field->typeName,
                                           pos);
                out.push_back(std::move(assign));
                return out;
            }
        }
        fail(pos, "assignment to unknown name '" + name + "'");
    }
    if (target->kind == TExprKind::Field) {
        // Class-qualified static field / property.
        if (target->object && target->object->kind == TExprKind::Name &&
            ctx.classes.count(target->object->name) &&
            !ctx.frame.locals.count(target->object->name)) {
            const std::string& className = target->object->name;
            if (const TFieldInfo* field =
                    findField(ctx, className, target->name)) {
                if (field->isConst)
                    fail(pos, "cannot assign to constant '" + target->name +
                                  "'");
                if (!field->isStatic)
                    fail(pos, "instance field '" + target->name +
                                  "' assigned through class '" + className +
                                  "'");
                Stmt assign = mkStmt(Stmt::Assign, pos);
                assign.name = field->globalName;
                std::string srcType = typeOfExpr(ctx, rhs);
                E value = lowerExpr(ctx, rhs, field->typeName);
                assign.expr = convertValue(ctx, std::move(value), srcType,
                                           field->typeName, pos);
                out.push_back(std::move(assign));
                return out;
            }
            if (const TPropInfo* prop =
                    findProp(ctx, className, target->name, false)) {
                E call = mkCall(prop->symbol, pos);
                call->sourceName = target->name;
                std::string srcType = typeOfExpr(ctx, rhs);
                E value = lowerExpr(ctx, rhs, prop->typeName);
                call->args.push_back(convertValue(
                    ctx, std::move(value), srcType, prop->typeName,
                    pos));
                Stmt stmt = mkStmt(Stmt::Expr, pos);
                stmt.expr = std::move(call);
                out.push_back(std::move(stmt));
                return out;
            }
            fail(pos, "assignment to unknown member '" + className + "." +
                          target->name + "'");
        }
        std::string objType = typeOfExpr(ctx, target->object);
        if (const TFieldInfo* field = findField(ctx, objType, target->name)) {
            if (field->isConst)
                fail(pos, "cannot assign to constant '" + target->name + "'");
            std::string srcType = typeOfExpr(ctx, rhs);
            E value = lowerExpr(ctx, rhs, field->typeName);
            value = convertValue(ctx, std::move(value), srcType,
                                 field->typeName, pos);
            if (field->isStatic) {
                Stmt assign = mkStmt(Stmt::Assign, pos);
                assign.name = field->globalName;
                assign.expr = std::move(value);
                out.push_back(std::move(assign));
            } else {
                Stmt assign = mkStmt(Stmt::FieldAssign, pos);
                E access = mkExpr(Expr::Field, pos);
                access->a = lowerExpr(ctx, target->object);
                access->name = target->name;
                assign.idx = std::move(access);
                assign.expr = std::move(value);
                out.push_back(std::move(assign));
            }
            return out;
        }
        if (const TPropInfo* prop = findProp(ctx, objType, target->name,
                                             false)) {
            E call = mkCall(prop->symbol, pos);
            call->sourceName = target->name;
            call->args.push_back(castReceiverToOwner(
                ctx, prop->owner, objType,
                lowerExpr(ctx, target->object), pos));
            std::string srcType = typeOfExpr(ctx, rhs);
            E value = lowerExpr(ctx, rhs, prop->typeName);
            call->args.push_back(convertValue(ctx, std::move(value), srcType,
                                              prop->typeName, pos));
            Stmt stmt = mkStmt(Stmt::Expr, pos);
            stmt.expr = std::move(call);
            out.push_back(std::move(stmt));
            return out;
        }
        fail(pos, "assignment to unknown field '" + target->name +
                      "' on type '" + objType + "'");
    }
    if (target->kind == TExprKind::Index) {
        std::string objType = typeOfExpr(ctx, target->object);
        if (const TMethodInfo* method = findOperator(ctx, objType, "[]=")) {
            TMethodInfo copy = *method;
            TCallArg indexArg;
            indexArg.expr = target->index;
            indexArg.pos = pos;
            TCallArg valueArg;
            valueArg.expr = rhs;
            valueArg.pos = pos;
            E call = callMethod(ctx, copy, target->object,
                                {indexArg, valueArg}, pos, true);
            Stmt stmt = mkStmt(Stmt::Expr, pos);
            stmt.expr = std::move(call);
            out.push_back(std::move(stmt));
            return out;
        }
        if (target->object && target->object->kind == TExprKind::Name &&
            ctx.frame.arrayLocals.count(target->object->name)) {
            Stmt assign = mkStmt(Stmt::IndexAssign, pos);
            assign.name = target->object->name;
            assign.subs = 1;
            assign.idx = lowerExpr(ctx, target->index, "整数");
            std::string srcType = typeOfExpr(ctx, rhs);
            E value = lowerExpr(ctx, rhs, elemTypeName(objType));
            assign.expr = convertValue(ctx, std::move(value),
                                       srcType,
                                       elemTypeName(objType), pos);
            out.push_back(std::move(assign));
            return out;
        }
        // Pointer-array element store: FieldAssign over an Index node.
        Stmt assign = mkStmt(Stmt::FieldAssign, pos);
        E access = mkExpr(Expr::Index, pos);
        access->a = lowerExpr(ctx, target->object);
        access->b = lowerExpr(ctx, target->index, "整数");
        assign.idx = std::move(access);
        std::string srcType = typeOfExpr(ctx, rhs);
        E value = lowerExpr(ctx, rhs, elemTypeName(objType));
        assign.expr = convertValue(ctx, std::move(value), srcType,
                                   elemTypeName(objType), pos);
        out.push_back(std::move(assign));
        return out;
    }
    fail(pos, "unsupported assignment target");
}

// @code/code statement (S-13): placeholder call + binding record with
// the raw Java text. A block whose Java returns a value becomes a
// return of the placeholder when the method returns a value.
// P7e mixed/event-body captures: plain #name references that name
// a .t local/parameter of the enclosing frame. #this, #字段,
// #cls<>/ #mem<>/ #set<>/ #sys<> are resolved by tj_lower itself
// and are not captures. writeBack = Java assigns to #name.
bool isCodeWriteBack(std::string_view text, std::string_view name) {
    // View form (energy7): no "#" + name needle allocation.
    size_t at = 0;
    while ((at = text.find('#', at)) != std::string_view::npos) {
        if (text.substr(at + 1, name.size()) != name) {
            ++at;
            continue;
        }
        size_t j = at + 1 + name.size();
        if (j < text.size() &&
            isIdentByte(static_cast<unsigned char>(text[j]))) {
            at = j;
            continue;
        }
        while (j < text.size() &&
               std::isspace(static_cast<unsigned char>(text[j])))
            ++j;
        if (text.compare(j, 2, "+=") == 0 ||
            text.compare(j, 2, "-=") == 0 ||
            text.compare(j, 2, "*=") == 0 ||
            text.compare(j, 2, "/=") == 0 ||
            text.compare(j, 2, "%=") == 0)
            return true;
        if (j < text.size() && text[j] == '=' &&
            text.compare(j, 2, "==") != 0)
            return true;
        at = j;
    }
    return false;
}

// Cross-fragment Java local spill (manager/runnable/list):
// a Java local declared in one code fragment and referenced by
// plain name in a later fragment of the same body cannot stay
// inside either synthetic leaf. It spills through a native
// temp named exactly the Java local: the declaring fragment
// captures it write-back, use fragments capture it read (or
// write-back on plain assignment), and the leaf descriptor
// resolves the Java type (capture typeName "java:<type>").
std::string stripJavaNoise(const std::string& text) {
    std::string out = text;
    auto blank = [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end && i < out.size(); i++)
            if (out[i] != '\n') out[i] = ' ';
    };
    for (size_t i = 0; i < text.size(); i++) {
        char c = text[i];
        if (c == '"' || c == '\'') {
            size_t j = i + 1;
            while (j < text.size() && text[j] != c) {
                if (text[j] == '\\') j++;
                j++;
            }
            blank(i, std::min(j + 1, text.size()));
            i = j;
        } else if (c == '/' && i + 1 < text.size() &&
                   text[i + 1] == '/') {
            size_t j = text.find('\n', i);
            if (j == std::string::npos) j = text.size();
            blank(i, j);
            i = j;
        } else if (c == '/' && i + 1 < text.size() &&
                   text[i + 1] == '*') {
            size_t j = text.find("*/", i + 2);
            j = j == std::string::npos ? text.size() : j + 2;
            blank(i, j);
            i = j - 1;
        } else if (c == '#' || c == '@') {
            size_t j = i + 1;
            while (j < text.size() &&
                   isIdentByte(static_cast<unsigned char>(text[j])))
                j++;
            if (j < text.size() && text[j] == '<') {
                int depth = 0;
                while (j < text.size()) {
                    if (text[j] == '<') depth++;
                    else if (text[j] == '>' && --depth == 0) {
                        j++;
                        break;
                    }
                    j++;
                }
            } else if (c == '@' && j < text.size() &&
                       text[j] == '(') {
                int depth = 0;
                while (j < text.size()) {
                    if (text[j] == '(') depth++;
                    else if (text[j] == ')' && --depth == 0) {
                        j++;
                        break;
                    }
                    j++;
                }
            }
            blank(i, j);
            i = j - 1;
        }
    }
    return out;
}
bool javaIdentStart(unsigned char c) {
    return c >= 0x80 || std::isalpha(c) || c == '_' || c == '$';
}
bool javaKeyword(const std::string& name) {
    static const std::set<std::string> kKeywords = {
        "abstract", "assert", "boolean", "break", "byte", "case",
        "catch", "char", "class", "const", "continue", "default",
        "do", "double", "else", "enum", "extends", "final",
        "finally", "float", "for", "goto", "if", "implements",
        "import", "instanceof", "int", "interface", "long",
        "native", "new", "package", "private", "protected",
        "public", "return", "short", "static", "strictfp",
        "super", "switch", "synchronized", "this", "throw",
        "throws", "transient", "try", "void", "volatile",
        "while", "true", "false", "null", "var"};
    return kKeywords.count(name) > 0;
}
bool javaPlainRef(const std::string& clean,
                  const std::string& name) {
    for (size_t i = 0; i < clean.size();) {
        if (!javaIdentStart(static_cast<unsigned char>(clean[i]))) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < clean.size() &&
               (isIdentByte(static_cast<unsigned char>(clean[j])) ||
                clean[j] == '$'))
            j++;
        if (clean.compare(i, j - i, name) == 0 &&
            name.size() == j - i) {
            size_t k = i;
            while (k > 0 &&
                   std::isspace(
                       static_cast<unsigned char>(clean[k - 1])))
                k--;
            if (k == 0 || clean[k - 1] != '.') return true;
        }
        i = j;
    }
    return false;
}
bool javaPlainAssign(const std::string& clean,
                     const std::string& name) {
    for (size_t i = 0; i < clean.size();) {
        if (!javaIdentStart(static_cast<unsigned char>(clean[i]))) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < clean.size() &&
               (isIdentByte(static_cast<unsigned char>(clean[j])) ||
                clean[j] == '$'))
            j++;
        if (clean.compare(i, j - i, name) == 0 &&
            name.size() == j - i) {
            size_t k = i;
            while (k > 0 &&
                   std::isspace(
                       static_cast<unsigned char>(clean[k - 1])))
                k--;
            if (k > 0 && clean[k - 1] == '.') {
                i = j;
                continue;
            }
            size_t m = j;
            while (m < clean.size() &&
                   std::isspace(
                       static_cast<unsigned char>(clean[m])))
                m++;
            if (clean.compare(m, 2, "++") == 0 ||
                clean.compare(m, 2, "--") == 0)
                return true;
            static const char* kOps[] = {
                "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
                "<<=", ">>=", ">>>="};
            for (const char* op : kOps)
                if (clean.compare(m, std::string(op).size(),
                                  op) == 0)
                    return true;
            if (m < clean.size() && clean[m] == '=' &&
                clean.compare(m, 2, "==") != 0)
                return true;
            if (k >= 2 &&
                (clean.compare(k - 2, 2, "++") == 0 ||
                 clean.compare(k - 2, 2, "--") == 0))
                return true;
        }
        i = j;
    }
    return false;
}
// Top-level Java local declarations of one fragment:
// (name, Java type text). Parsed VarDecl statements first,
// raw-text statement starts as fallback (split try prefix).
std::vector<std::pair<std::string, std::string>>
javaFragmentDecls(const TStmt& stmt) {
    std::vector<std::pair<std::string, std::string>> decls;
    auto add = [&](const std::string& name,
                   const std::string& type) {
        if (name.empty() || type.empty() || javaKeyword(name))
            return;
        for (const auto& decl : decls)
            if (decl.first == name) return;
        decls.push_back({name, type});
    };
    for (const TJStmtPtr& java : stmt.javaStmts) {
        if (!java || java->kind != TJStmtKind::VarDecl ||
            java->isVar || java->varType.name.empty() ||
            java->varType.name[0] == '#')
            continue;
        for (const TJVarDeclarator& declarator :
             java->declarators)
            add(declarator.name,
                renderTJType(java->varType) +
                    std::string(
                        static_cast<size_t>(declarator.arrayDims),
                        '[') +
                    std::string(
                        static_cast<size_t>(declarator.arrayDims),
                        ']'));
    }
    std::string clean = stripJavaNoise(stmt.javaRawText);
    auto skipWs = [&](size_t pos) {
        while (pos < clean.size() &&
               std::isspace(static_cast<unsigned char>(clean[pos])))
            pos++;
        return pos;
    };
    auto parseIdent = [&](size_t pos, std::string& ident) {
        if (pos >= clean.size() ||
            !javaIdentStart(static_cast<unsigned char>(clean[pos])))
            return pos;
        size_t end = pos;
        while (end < clean.size() &&
               (isIdentByte(static_cast<unsigned char>(clean[end])) ||
                clean[end] == '$'))
            end++;
        ident = clean.substr(pos, end - pos);
        return end;
    };
    int depth = 0;
    for (size_t i = 0; i < clean.size(); i++) {
        char c = clean[i];
        bool boundary = i == 0 || clean[i - 1] == ';' ||
                        clean[i - 1] == '{' || clean[i - 1] == '}';
        if (c == '{') depth++;
        else if (c == '}') depth--;
        if (!boundary || depth > 1) continue;
        size_t pos = skipWs(i);
        std::string word;
        size_t after = parseIdent(pos, word);
        if (word == "final") pos = skipWs(after);
        size_t typeStart = pos;
        std::string typeName;
        pos = parseIdent(pos, typeName);
        if (typeName.empty() || javaKeyword(typeName)) continue;
        while (pos < clean.size() && clean[pos] == '.') {
            std::string part;
            size_t partEnd = parseIdent(pos + 1, part);
            if (part.empty()) break;
            pos = partEnd;
        }
        pos = skipWs(pos);
        if (pos < clean.size() && clean[pos] == '<') {
            int angle = 0;
            while (pos < clean.size()) {
                if (clean[pos] == '<') angle++;
                else if (clean[pos] == '>' && --angle == 0) {
                    pos++;
                    break;
                }
                pos++;
            }
            pos = skipWs(pos);
        }
        while (pos + 1 < clean.size() && clean[pos] == '[' &&
               clean[pos + 1] == ']')
            pos = skipWs(pos + 2);
        size_t nameStart = pos;
        std::string name;
        pos = parseIdent(pos, name);
        if (name.empty() || javaKeyword(name)) continue;
        pos = skipWs(pos);
        while (pos + 1 < clean.size() && clean[pos] == '[' &&
               clean[pos + 1] == ']')
            pos = skipWs(pos + 2);
        if (pos >= clean.size() ||
            (clean[pos] != '=' && clean[pos] != ';' &&
             clean[pos] != ','))
            continue;
        std::string type;
        for (size_t k = typeStart; k < nameStart; k++)
            if (!std::isspace(
                    static_cast<unsigned char>(clean[k])))
                type += clean[k];
        add(name, type);
    }
    return decls;
}
Ty javaSpillTy(const std::string& javaType) {
    std::string base = javaType;
    size_t lt = base.find('<');
    if (lt != std::string::npos) base = base.substr(0, lt);
    if (base.size() > 2 &&
        base.compare(base.size() - 2, 2, "[]") == 0)
        return Ty::Ptr;
    if (base == "boolean") return Ty::Bool;
    if (base == "byte") return Ty::I8;
    if (base == "char") return Ty::U16;
    if (base == "short") return Ty::I16;
    if (base == "int") return Ty::I32;
    if (base == "long") return Ty::I64;
    if (base == "float") return Ty::F32;
    if (base == "double") return Ty::F64;
    return Ty::Ptr;
}
void scanJavaSpills(TLoweringContext& ctx,
                    const std::vector<TStmtPtr>& body) {
    ctx.frame.javaSpills.clear();
    ctx.frame.javaSpillOrder.clear();
    ctx.frame.javaSpillDeclared.clear();
    std::vector<const TStmt*> fragments;
    std::set<std::string> tDeclared;
    std::function<void(const std::vector<TStmtPtr>&)> collect =
        [&](const std::vector<TStmtPtr>& stmts) {
            for (const TStmtPtr& stmt : stmts) {
                if (!stmt) continue;
                switch (stmt->kind) {
                case TStmtKind::VarDecl:
                    tDeclared.insert(stmt->field.name);
                    break;
                case TStmtKind::CodeStmt:
                case TStmtKind::CodeBlock:
                    fragments.push_back(stmt.get());
                    break;
                case TStmtKind::If:
                    collect(stmt->thenStmts);
                    for (const TIfBranch& branch : stmt->elseIfs)
                        collect(branch.stmts);
                    collect(stmt->elseStmts);
                    break;
                case TStmtKind::Match:
                    for (const TMatchCase& matchCase : stmt->cases)
                        collect(matchCase.stmts);
                    break;
                case TStmtKind::Loop:
                    if (!stmt->loop.varName.empty())
                        tDeclared.insert(stmt->loop.varName);
                    if (!stmt->loop.valueVar.empty())
                        tDeclared.insert(stmt->loop.valueVar);
                    if (!stmt->loop.keyVar.empty())
                        tDeclared.insert(stmt->loop.keyVar);
                    collect(stmt->body);
                    break;
                default:
                    break;
                }
            }
        };
    collect(body);
    if (fragments.size() < 2) return;
    std::vector<std::vector<std::pair<std::string, std::string>>>
        decls;
    for (const TStmt* fragment : fragments)
        decls.push_back(javaFragmentDecls(*fragment));
    for (size_t i = 0; i < fragments.size(); i++) {
        for (const auto& decl : decls[i]) {
            const std::string& name = decl.first;
            if (ctx.frame.javaSpills.count(name)) continue;
            if (ctx.frame.locals.count(name) ||
                tDeclared.count(name) || ctx.classes.count(name) ||
                ctx.globalMembers.count(name) ||
                name.rfind("__aster", 0) == 0)
                continue;
            if (findField(ctx, ctx.frame.className, name) ||
                findProp(ctx, ctx.frame.className, name, true) ||
                findProp(ctx, ctx.frame.className, name, false))
                continue;
            bool usedLater = false;
            for (size_t j = i + 1; j < fragments.size() && !usedLater;
                 j++) {
                bool redeclared = false;
                for (const auto& later : decls[j])
                    if (later.first == name) redeclared = true;
                if (redeclared) continue;
                usedLater = javaPlainRef(
                    stripJavaNoise(fragments[j]->javaRawText), name);
            }
            if (!usedLater) continue;
            ctx.frame.javaSpills[name] = decl.second;
            ctx.frame.javaSpillOrder.push_back(name);
        }
    }
}
std::vector<TCodeLeafRecord::Capture> collectCodeCaptures(
    TLoweringContext& ctx, const std::string& rawText) {
    std::vector<TCodeLeafRecord::Capture> captures;
    for (const std::string& ref : embeddedRefs(rawText)) {
        if (ref.size() < 2 || ref[0] != '#') continue;
        std::string_view name =
            std::string_view(ref).substr(1);
        if (name.find('<') != std::string_view::npos) continue;
        if (name == "this") continue;
        auto local = ctx.frame.locals.find(name);
        if (local == ctx.frame.locals.end()) continue;
        if (name == "__aster_cn_this" ||
            name == ctx.frame.eventReceiverName)
            continue;
        bool seen = false;
        for (const auto& capture : captures)
            if (capture.name == name) seen = true;
        if (seen) continue;
        captures.push_back({std::string(name), local->second,
                            isCodeWriteBack(rawText, name)});
    }
    return captures;
}

std::vector<Stmt> lowerCodeStmt(TLoweringContext& ctx, const TStmt& stmt) {
    std::string symbol =
        "__aster_cn_t_code_" + std::to_string(ctx.nextCode++);
    ctx.binding("binding:code", ctx.frame.className, ctx.frame.methodName,
                stmt.javaRawText, stmt.pos);
    ++ctx.result.codeBlockCount;
    std::vector<TCodeLeafRecord::Capture> captures =
        collectCodeCaptures(ctx, stmt.javaRawText);
    std::vector<std::string> spillLets;
    if (!ctx.frame.javaSpills.empty()) {
        std::set<std::string> declaredHere;
        for (const auto& decl : javaFragmentDecls(stmt))
            declaredHere.insert(decl.first);
        std::string clean = stripJavaNoise(stmt.javaRawText);
        for (const std::string& name : ctx.frame.javaSpillOrder) {
            bool declared = declaredHere.count(name) > 0;
            if (!declared && !javaPlainRef(clean, name)) continue;
            bool seen = false;
            for (const auto& capture : captures)
                if (capture.name == name) seen = true;
            if (seen) continue;
            captures.push_back(
                {name, "java:" + ctx.frame.javaSpills[name],
                 declared || javaPlainAssign(clean, name)});
            if (declared &&
                !ctx.frame.javaSpillDeclared.count(name)) {
                ctx.frame.javaSpillDeclared.insert(name);
                spillLets.push_back(name);
            }
        }
    }
    ctx.result.codeLeaves.push_back(
        {symbol, ctx.frame.className, ctx.frame.methodName,
         stmt.kind == TStmtKind::CodeStmt ? "single-line" : "code-block",
         stmt.pos.line, captures,
         ctx.frame.inEventBody, stmt.javaRawText});
    // Member fragments inside a statement-level @code block (local
    // class, ...) register their signatures too; the placeholder
    // call below covers the block body until P7.
    for (const TJStmtPtr& java : stmt.javaStmts) {
        std::vector<const TJMemberDecl*> members;
        collectCodeMembers(java, members);
        for (const TJMemberDecl* member : members)
            injectCodeMember(ctx, nullptr, ctx.frame.className,
                             *member);
    }
    bool javaReturns = false;
    for (const auto& java : stmt.javaStmts)
        if (java && java->kind == TJStmtKind::Return) javaReturns = true;
    if (stmt.javaStmts.empty()) {
        // Synthetic split-fragment text (no TJ parse): a
        // statement-level return makes the placeholder return.
        std::string_view raw = trimTextView(stmt.javaRawText);
        if (raw.rfind("return", 0) == 0 ||
            raw.find("\nreturn") != std::string_view::npos ||
            raw.find("; return") != std::string_view::npos)
            javaReturns = true;
    }
    const std::string& retType = ctx.frame.returnTypeName;
    Ty ret = retType.empty() ? Ty::Void : resolveTy(ctx, retType, stmt.pos);
    ensureExternal(ctx, symbol, {}, javaReturns ? ret : Ty::Void, "code");
    std::vector<Stmt> out;
    for (const std::string& name : spillLets) {
        Ty ty = javaSpillTy(ctx.frame.javaSpills[name]);
        E zero = ty.k == Ty::Ptr
                     ? mkCast(mkNum(0, stmt.pos), Ty::Ptr, stmt.pos)
                 : tyIsFloat(ty)
                     ? mkCast(mkNum(0, stmt.pos), ty, stmt.pos)
                     : mkNum(0, stmt.pos);
        out.push_back(mkLetStmt(name, ty, std::move(zero), stmt.pos));
    }
    if (javaReturns && !retType.empty()) {
        Stmt retStmt = mkStmt(Stmt::Return, stmt.pos);
        retStmt.expr = mkCall(symbol, stmt.pos);
        out.push_back(std::move(retStmt));
    } else {
        Stmt expr = mkStmt(Stmt::Expr, stmt.pos);
        expr.expr = mkCall(symbol, stmt.pos);
        out.push_back(std::move(expr));
    }
    return out;
}

std::vector<Stmt> lowerStmt(TLoweringContext& ctx, const TStmtPtr& stmtPtr) {
    const TStmt& stmt = *stmtPtr;
    std::vector<Stmt> out;
    switch (stmt.kind) {
    case TStmtKind::VarDecl:
        return lowerVarDecl(ctx, stmt.field, stmt.pos);
    case TStmtKind::ExprStmt: {
        const TExprPtr& e = stmt.expr;
        if (!e) return out;
        if (e->kind == TExprKind::Assign)
            return lowerAssign(ctx, e->object, e->rhs, stmt.pos);
        if (e->kind == TExprKind::Swap) {
            // S-14 (P3 choice): three assignments through a temp.
            std::string leftType = typeOfExpr(ctx, e->object);
            std::string temp = "__aster_cn_t_swap_" +
                               std::to_string(ctx.nextTemp++);
            ctx.frame.locals[temp] = leftType;
            Stmt let = mkStmt(Stmt::Let, stmt.pos);
            let.name = temp;
            let.ty = resolveTy(ctx, leftType, stmt.pos);
            let.isPtr = let.ty.k == Ty::Ptr;
            let.expr = lowerExpr(ctx, e->object);
            out.push_back(std::move(let));
            auto first = lowerAssign(ctx, e->object, e->rhs, stmt.pos);
            for (auto& s : first) out.push_back(std::move(s));
            TExprPtr tempExpr = makeTNode<TExpr>();
            tempExpr->kind = TExprKind::Name;
            tempExpr->name = temp;
            tempExpr->pos = stmt.pos;
            auto second = lowerAssign(ctx, e->rhs, tempExpr, stmt.pos);
            for (auto& s : second) out.push_back(std::move(s));
            return out;
        }
        if (e->kind == TExprKind::Return) {
            TStmt ret = stmt;
            ret.kind = TStmtKind::Return;
            ret.expr = e->object;
            return lowerStmt(ctx, makeTNode<TStmt>(ret));
        }
        if (e->kind == TExprKind::BreakLoop ||
            e->kind == TExprKind::ContinueLoop) {
            if (ctx.frame.loopDepth == 0)
                fail(stmt.pos, "退出循环/跳过循环 outside a loop (S-09)");
            out.push_back(mkStmt(e->kind == TExprKind::BreakLoop
                                     ? Stmt::Break
                                     : Stmt::Continue,
                                 stmt.pos));
            return out;
        }
        if (e->kind == TExprKind::Call || e->kind == TExprKind::Await ||
            e->kind == TExprKind::Code) {
            Stmt expr = mkStmt(Stmt::Expr, stmt.pos);
            expr.expr = lowerExpr(ctx, e);
            out.push_back(std::move(expr));
            return out;
        }
        fail(stmt.pos, "expression statement has no statement meaning "
                       "(S-04): only calls, assignment, return, loop "
                       "control, subscription, await and swap are "
                       "allowed");
    }
    case TStmtKind::Return: {
        // @异步方法 返回 is handled by the R6 state-machine
        // transform, which never routes a Return through here.
        if (!stmt.expr) {
            out.push_back(mkStmt(Stmt::Return, stmt.pos));
            return out;
        }
        if (ctx.frame.returnTypeName.empty()) {
            Stmt expr = mkStmt(Stmt::Expr, stmt.pos);
            expr.expr = lowerExpr(ctx, stmt.expr);
            out.push_back(std::move(expr));
            out.push_back(mkStmt(Stmt::Return, stmt.pos));
            return out;
        }
        if (stmt.expr->kind == TExprKind::Name &&
            ctx.frame.arrayLocalInfo.count(stmt.expr->name)) {
            const auto& info = ctx.frame.arrayLocalInfo[stmt.expr->name];
            ensureAllocArray(ctx, stmt.pos);
            Ty elemTy = resolveTy(ctx, info.first, stmt.pos);
            std::string temp = "__aster_cn_t_retarray_" +
                               std::to_string(ctx.nextTemp++);
            ctx.frame.locals[temp] = info.first + "[]";
            Stmt let = mkStmt(Stmt::Let, stmt.pos);
            let.name = temp;
            let.ty = tyPtrToElem(elemTy);
            let.isPtr = true;
            E alloc = mkCall("__aster_cn_t_alloc_array", stmt.pos);
            alloc->args.push_back(mkNum(info.second, stmt.pos));
            alloc->args.push_back(mkNum(tySize(elemTy), stmt.pos));
            let.expr = mkCast(std::move(alloc), tyPtrToElem(elemTy),
                              stmt.pos);
            out.push_back(std::move(let));
            for (uint32_t i = 0; i < info.second; ++i) {
                Stmt store = mkStmt(Stmt::IndexAssign, stmt.pos);
                store.name = temp;
                store.subs = 1;
                store.idx = mkNum(i, stmt.pos);
                E read = mkExpr(Expr::Index, stmt.pos);
                read->name = stmt.expr->name;
                read->a = mkNum(i, stmt.pos);
                store.expr = std::move(read);
                out.push_back(std::move(store));
            }
            Stmt ret = mkStmt(Stmt::Return, stmt.pos);
            ret.expr = mkCast(mkVar(temp, stmt.pos),
                              resolveTy(ctx, ctx.frame.returnTypeName,
                                        stmt.pos),
                              stmt.pos);
            out.push_back(std::move(ret));
            return out;
        }
        std::string srcType = typeOfExpr(ctx, stmt.expr);
        Stmt ret = mkStmt(Stmt::Return, stmt.pos);
        E value = lowerExpr(ctx, stmt.expr, ctx.frame.returnTypeName);
        ret.expr = convertValue(ctx, std::move(value), srcType,
                                ctx.frame.returnTypeName, stmt.pos);
        out.push_back(std::move(ret));
        return out;
    }
    case TStmtKind::If: {
        Stmt ifStmt = mkStmt(Stmt::If, stmt.pos);
        ifStmt.expr = lowerExpr(ctx, stmt.cond, "逻辑型");
        ifStmt.thenBody = lowerStmts(ctx, stmt.thenStmts);
        // else-if chain nests into elseBody (S-05).
        std::vector<Stmt> elseBody;
        if (stmt.hasElse) elseBody = lowerStmts(ctx, stmt.elseStmts);
        for (size_t i = stmt.elseIfs.size(); i-- > 0;) {
            Stmt nested = mkStmt(Stmt::If, stmt.elseIfs[i].pos);
            nested.expr = lowerExpr(ctx, stmt.elseIfs[i].cond, "逻辑型");
            nested.thenBody = lowerStmts(ctx, stmt.elseIfs[i].stmts);
            nested.elseBody = std::move(elseBody);
            elseBody.clear();
            elseBody.push_back(std::move(nested));
        }
        ifStmt.elseBody = std::move(elseBody);
        out.push_back(std::move(ifStmt));
        return out;
    }
    case TStmtKind::Match: {
        Stmt switchStmt = mkStmt(Stmt::Switch, stmt.pos);
        switchStmt.expr = lowerExpr(ctx, stmt.matchValue);
        for (const auto& matchCase : stmt.cases) {
            for (const auto& match : matchCase.matches) {
                if (match && match->kind == TExprKind::Name) {
                    int64_t value = 0;
                    if (constIntValue(ctx, match->name, value))
                        switchStmt.caseExprs.push_back(
                            mkNum(static_cast<uint64_t>(value), match->pos));
                    else
                        switchStmt.caseExprs.push_back(
                            lowerExpr(ctx, match));
                } else {
                    switchStmt.caseExprs.push_back(lowerExpr(ctx, match));
                }
                // Multi-value 是 re-lowers the body per value (S-06-1:
                // classic Switch is Pascal, no fallthrough).
                switchStmt.caseBodies.push_back(
                    lowerStmts(ctx, matchCase.stmts));
            }
        }
        if (stmt.hasElse) {
            switchStmt.hasDefault = true;
            switchStmt.elseBody = lowerStmts(ctx, stmt.elseStmts);
        }
        out.push_back(std::move(switchStmt));
        return out;
    }
    case TStmtKind::Loop: {
        const TLoopForm& loop = stmt.loop;
        // P6 batch 2: loop variables must be registered before the
        // body lowers (previously a foreach value variable lowered
        // as an unresolved placeholder call).
        if (loop.kind == TLoopKind::Count)
            ctx.frame.locals[loop.varName] = "整数";
        if (loop.kind == TLoopKind::ForEach) {
            std::string iterableType = typeOfExpr(ctx, loop.iterable);
            std::string elemType = elemTypeName(iterableType);
            if (const TMethodInfo* indexOp =
                    findOperator(ctx, iterableType, "[]"))
                elemType = indexOp->returnTypeName;
            if (!loop.valueVar.empty())
                ctx.frame.locals[loop.valueVar] = elemType;
            if (!loop.keyVar.empty())
                ctx.frame.locals[loop.keyVar] = "整数";
        }
        ++ctx.frame.loopDepth;
        std::vector<Stmt> body = lowerStmts(ctx, stmt.body);
        --ctx.frame.loopDepth;
        if (loop.kind == TLoopKind::While) {
            Stmt whileStmt = mkStmt(Stmt::While, stmt.pos);
            whileStmt.expr = lowerExpr(ctx, loop.cond, "逻辑型");
            whileStmt.thenBody = std::move(body);
            out.push_back(std::move(whileStmt));
            return out;
        }
        if (loop.kind == TLoopKind::Count) {
            ctx.frame.locals[loop.varName] = "整数";
            Stmt forStmt = mkStmt(Stmt::For, stmt.pos);
            Stmt init = mkStmt(Stmt::Let, stmt.pos);
            init.name = loop.varName;
            init.ty = Ty::I32;
            init.expr = loop.start ? lowerExpr(ctx, loop.start, "整数")
                                   : mkNum(0, stmt.pos);
            forStmt.forInit.push_back(std::move(init));
            // Negative step counts down (S-07-2): i > end.
            bool negativeStep = false;
            if (loop.step && loop.step->kind == TExprKind::Unary &&
                loop.step->op == "-")
                negativeStep = true;
            E cond = mkExpr(negativeStep ? Expr::Gt : Expr::Lt, stmt.pos);
            cond->a = mkVar(loop.varName, stmt.pos);
            cond->b = lowerExpr(ctx, loop.end, "整数");
            forStmt.expr = std::move(cond);
            Stmt step = mkStmt(Stmt::Assign, stmt.pos);
            step.name = loop.varName;
            E add = mkExpr(Expr::Add, stmt.pos);
            add->a = mkVar(loop.varName, stmt.pos);
            add->b = loop.step ? lowerExpr(ctx, loop.step, "整数")
                               : mkNum(1, stmt.pos);
            step.expr = std::move(add);
            forStmt.forStep.push_back(std::move(step));
            forStmt.thenBody = std::move(body);
            out.push_back(std::move(forStmt));
            return out;
        }
        // ForEach (S-07-1, P3 choice): index loop over the iterable;
        // element read goes through [] overload when present.
        std::string iterableType = typeOfExpr(ctx, loop.iterable);
        std::string elemType = elemTypeName(iterableType);
        if (const TMethodInfo* indexOp = findOperator(ctx, iterableType, "[]"))
            elemType = indexOp->returnTypeName;
        std::string indexName =
            "__aster_cn_t_index_" + std::to_string(ctx.nextTemp++);
        ctx.frame.locals[indexName] = "整数";
        if (!loop.valueVar.empty()) ctx.frame.locals[loop.valueVar] = elemType;
        if (!loop.keyVar.empty()) ctx.frame.locals[loop.keyVar] = "整数";
        Stmt forStmt = mkStmt(Stmt::For, stmt.pos);
        Stmt init = mkStmt(Stmt::Let, stmt.pos);
        init.name = indexName;
        init.ty = Ty::I32;
        init.expr = mkNum(0, stmt.pos);
        forStmt.forInit.push_back(std::move(init));
        E cond = mkExpr(Expr::Lt, stmt.pos);
        cond->a = mkVar(indexName, stmt.pos);
        cond->b = lowerLengthExpr(ctx, loop.iterable, stmt.pos);
        forStmt.expr = std::move(cond);
        Stmt step = mkStmt(Stmt::Assign, stmt.pos);
        step.name = indexName;
        E add = mkExpr(Expr::Add, stmt.pos);
        add->a = mkVar(indexName, stmt.pos);
        add->b = mkNum(1, stmt.pos);
        step.expr = std::move(add);
        forStmt.forStep.push_back(std::move(step));
        std::vector<Stmt> fullBody;
        if (!loop.keyVar.empty()) {
            Stmt keyLet = mkStmt(Stmt::Let, stmt.pos);
            keyLet.name = loop.keyVar;
            keyLet.ty = Ty::I32;
            keyLet.expr = mkVar(indexName, stmt.pos);
            fullBody.push_back(std::move(keyLet));
        }
        if (!loop.valueVar.empty()) {
            TExprPtr indexExpr = makeTNode<TExpr>();
            indexExpr->kind = TExprKind::Index;
            indexExpr->pos = stmt.pos;
            indexExpr->object = loop.iterable;
            indexExpr->index = makeTNode<TExpr>();
            indexExpr->index->kind = TExprKind::Name;
            indexExpr->index->name = indexName;
            indexExpr->index->pos = stmt.pos;
            Stmt valueLet = mkStmt(Stmt::Let, stmt.pos);
            valueLet.name = loop.valueVar;
            valueLet.ty = resolveTy(ctx, elemType, stmt.pos);
            valueLet.isPtr = valueLet.ty.k == Ty::Ptr;
            valueLet.expr = lowerExpr(ctx, indexExpr, elemType);
            fullBody.push_back(std::move(valueLet));
        }
        for (auto& s : body) fullBody.push_back(std::move(s));
        forStmt.thenBody = std::move(fullBody);
        out.push_back(std::move(forStmt));
        return out;
    }
    case TStmtKind::BreakLoop:
    case TStmtKind::ContinueLoop:
        if (ctx.frame.loopDepth == 0)
            fail(stmt.pos, "退出循环/跳过循环 outside a loop (S-09)");
        out.push_back(mkStmt(stmt.kind == TStmtKind::BreakLoop
                                 ? Stmt::Break
                                 : Stmt::Continue,
                             stmt.pos));
        return out;
    case TStmtKind::EventBlock: {
        // Local event (T-LOCAL-EVENT-SPEC.md): synthesize the handler
        // and register it at the block's position (LE-2). Capture of
        // enclosing locals is rejected (LE-4, P3 choice (a)).
        if (!stmt.eventBlock) fail(stmt.pos, "local event without a block");
        // Capture the target/self expressions BEFORE lowering the
        // handler (which replaces the frame).
        E targetValue;
        if (stmt.eventBlock->target &&
            stmt.eventBlock->target->kind != TExprKind::This)
            targetValue = mkCast(
                lowerExpr(ctx, stmt.eventBlock->target), Ty::Ptr,
                stmt.pos);
        E selfValue = ctx.frame.isStatic
                          ? mkCast(mkNum(0, stmt.pos), Ty::Ptr, stmt.pos)
                          : mkCast(mkVar(selfVarName(ctx), stmt.pos),
                                   Ty::Ptr, stmt.pos);
        if (!targetValue) targetValue = mkCast(mkNum(0, stmt.pos),
                                               Ty::Ptr, stmt.pos);
        std::string symbol = tLowerEventBlock(
            ctx, nullptr, *stmt.eventBlock,
            ctx.frame.className + "." + ctx.frame.methodName);
        ensureEventRegistry(ctx, stmt.pos);
        Stmt reg = mkStmt(Stmt::Expr, stmt.pos);
        E call = mkCall("__aster_cn_t_event_register", stmt.pos);
        E name = mkExpr(Expr::String, stmt.pos);
        name->name = internString(ctx, stmt.eventBlock->eventName);
        name->isStringValue = true;
        call->args.push_back(mkCast(std::move(name), Ty::Ptr, stmt.pos));
        call->args.push_back(std::move(targetValue));
        call->args.push_back(std::move(selfValue));
        call->args.push_back(
            mkCast(mkVar(symbol, stmt.pos), Ty::Ptr, stmt.pos));
        reg.expr = std::move(call);
        out.push_back(std::move(reg));
        return out;
    }
    case TStmtKind::CodeBlock:
    case TStmtKind::CodeStmt:
        return lowerCodeStmt(ctx, stmt);
    case TStmtKind::SubscribeEvent: {
        // S-10 / U-05-3: 订阅事件() registers every handler of the
        // current class. The target form 订阅事件 <变量> (P6 batch
        // 3; tiecode SubscribeEventTree.vars = 要订阅事件的变量)
        // registers only the handlers declared for that variable
        // (`事件 <变量>:事件名(...)` in the same class). A target
        // with no matching handler is a loud note, never a silent
        // fall-back to registering everything.
        ensureEventRegistry(ctx, stmt.pos);
        auto cls = ctx.classes.find(ctx.frame.className);
        if (cls != ctx.classes.end()) {
            for (const auto& handler : cls->second.eventHandlers) {
                if (!stmt.subscribeTargets.empty() &&
                    std::find(stmt.subscribeTargets.begin(),
                              stmt.subscribeTargets.end(),
                              handler.target) ==
                        stmt.subscribeTargets.end())
                    continue;
                Stmt reg = mkStmt(Stmt::Expr, stmt.pos);
                E call = mkCall("__aster_cn_t_event_register", stmt.pos);
                E name = mkExpr(Expr::String, stmt.pos);
                name->name = internString(ctx, handler.event);
                name->isStringValue = true;
                call->args.push_back(mkCast(std::move(name), Ty::Ptr, stmt.pos));
                // target: the object defining the event. Bare
                // 订阅事件() subscribes 本对象's own events
                // (target = self); 订阅事件 <变量> targets that
                // variable's value, self stays the subscriber.
                if (handler.target.empty() ||
                    handler.target == "本对象") {
                    call->args.push_back(mkCast(
                        mkVar(selfVarName(ctx), stmt.pos), Ty::Ptr,
                        stmt.pos));
                } else if (ctx.frame.locals.count(handler.target)) {
                    call->args.push_back(mkCast(
                        mkVar(handler.target, stmt.pos), Ty::Ptr,
                        stmt.pos));
                } else if (const TFieldInfo* field = findField(
                               ctx, ctx.frame.className,
                               handler.target)) {
                    if (field->isStatic) {
                        call->args.push_back(mkCast(
                            mkVar(field->globalName, stmt.pos),
                            Ty::Ptr, stmt.pos));
                    } else {
                        E access = mkExpr(Expr::Field, stmt.pos);
                        access->a = mkVar(selfVarName(ctx), stmt.pos);
                        access->name = handler.target;
                        call->args.push_back(
                            mkCast(std::move(access), Ty::Ptr,
                                   stmt.pos));
                    }
                } else {
                    ctx.note("订阅事件 target '" + handler.target +
                             "' at line " +
                             std::to_string(stmt.pos.line) +
                             " is not a local or field of " +
                             ctx.frame.className +
                             "; registered with a null target");
                    call->args.push_back(mkCast(mkNum(0, stmt.pos),
                                                Ty::Ptr, stmt.pos));
                }
                call->args.push_back(mkCast(
                    mkVar(selfVarName(ctx), stmt.pos), Ty::Ptr,
                    stmt.pos));
                call->args.push_back(mkCast(
                    mkVar(handler.symbol, stmt.pos), Ty::Ptr,
                    stmt.pos));
                reg.expr = std::move(call);
                out.push_back(std::move(reg));
            }
        }
        for (const auto& target : stmt.subscribeTargets) {
            bool matched = false;
            if (cls != ctx.classes.end())
                for (const auto& handler : cls->second.eventHandlers)
                    if (handler.target == target) matched = true;
            if (!matched)
                ctx.note("订阅事件 " + target + " at line " +
                         std::to_string(stmt.pos.line) +
                         ": no 事件 " + target +
                         ":... handler in class " +
                         ctx.frame.className +
                         "; nothing registered for this target");
        }
        if (out.empty()) {
            Stmt nop = mkStmt(Stmt::Expr, stmt.pos);
            nop.expr = mkNum(0, stmt.pos);
            // A bare number is not a call; use the register primitive
            // with an empty name so the statement keeps its meaning.
            E call = mkCall("__aster_cn_t_event_register", stmt.pos);
            E name = mkExpr(Expr::String, stmt.pos);
            name->name = internString(ctx, "");
            name->isStringValue = true;
            call->args.push_back(mkCast(std::move(name), Ty::Ptr, stmt.pos));
            call->args.push_back(
                mkCast(mkNum(0, stmt.pos), Ty::Ptr, stmt.pos));
            call->args.push_back(
                mkCast(mkNum(0, stmt.pos), Ty::Ptr, stmt.pos));
            call->args.push_back(
                mkCast(mkNum(0, stmt.pos), Ty::Ptr, stmt.pos));
            nop.expr = std::move(call);
            out.push_back(std::move(nop));
        }
        return out;
    }
    }
    fail(stmt.pos, "unsupported statement");
}

// ---------------------------------------------------------------------------
// P7e @嵌入式代码 statement-sequence inlining: paired blocks
// (try/catch/finally, synchronized, Runnable submit), variable
// references and caller-context statements. The Java fragment of
// a paired block splices the caller's following statements, so
// the transform works on the statement list, never on a leaf.
// ---------------------------------------------------------------------------
enum class EmbKind {
    Variable, Caller, ThreadWait, TypeSplice,
    TryOpen, TryCatch, TryFinally, TryCloseEmpty, CloseBrace,
    SyncOpen, SubmitOpen, SubmitClose,
    SubmitOpenNetwork, SubmitCloseNetwork, Other
};
EmbKind classifyEmbedded(const TEmbeddedMethod& method) {
    const std::string_view body = trimTextView(method.bodyText);
    if (method.form == "variable-reference") return EmbKind::Variable;
    if (method.form == "caller-context") return EmbKind::Caller;
    if (method.context == "thread") return EmbKind::ThreadWait;
    if (method.form == "expression") return EmbKind::TypeSplice;
    if (body == "try {") return EmbKind::TryOpen;
    if (body.rfind("} catch", 0) == 0) {
        std::string squashed;
        for (char c : body)
            if (c != ' ' && c != '\t') squashed += c;
        if (squashed.find("{}") != std::string::npos)
            return EmbKind::TryCloseEmpty;
        return EmbKind::TryCatch;
    }
    if (body.rfind("} finally", 0) == 0) return EmbKind::TryFinally;
    if (body == "}") return EmbKind::CloseBrace;
    if (body.find("synchronized") != std::string_view::npos)
        return EmbKind::SyncOpen;
    if (body.find("httpGetCallback.run") != std::string::npos)
        return EmbKind::SubmitCloseNetwork;
    if (body.find("httpGetCallback") != std::string::npos)
        return EmbKind::SubmitOpenNetwork;
    if (body.find("new Runnable") != std::string::npos ||
        body.find("-> {") != std::string::npos ||
        body.find("()-> {") != std::string::npos ||
        body.find("-> {") != std::string::npos)
        return EmbKind::SubmitOpen;
    if (body.find("});") != std::string::npos ||
        body.find("}});") != std::string::npos)
        return EmbKind::SubmitClose;
    return EmbKind::Other;
}
bool embIsOpen(EmbKind kind) {
    return kind == EmbKind::TryOpen || kind == EmbKind::SyncOpen ||
           kind == EmbKind::SubmitOpen ||
           kind == EmbKind::SubmitOpenNetwork;
}
bool embIsClose(EmbKind kind) {
    return kind == EmbKind::TryCloseEmpty ||
           kind == EmbKind::CloseBrace ||
           kind == EmbKind::SubmitClose ||
           kind == EmbKind::SubmitCloseNetwork;
}
bool embStmtCall(TLoweringContext& ctx, const TStmtPtr& stmt,
                 EmbeddedCall& call, EmbKind& kind) {
    if (!stmt || stmt->kind != TStmtKind::ExprStmt || !stmt->expr ||
        stmt->expr->kind != TExprKind::Call)
        return false;
    call = identifyEmbeddedCall(ctx, stmt->expr);
    if (!call.method) return false;
    kind = classifyEmbedded(*call.method);
    return true;
}
std::string embTemp(TLoweringContext& ctx, const char* prefix) {
    return std::string("__aster_cn_") + prefix + "_" +
           std::to_string(ctx.nextSynthetic++);
}
struct EmbSegment {
    std::vector<TStmtPtr> stmts;
    EmbKind boundary = EmbKind::Other;
    TExprPtr boundaryExpr;
    EmbeddedCall boundaryCall;
};
// Split stmts[index..] at the paired block's middle/close calls.
// Nested paired blocks stay inside the segment (depth tracking)
// and transform when the segment itself lowers.
size_t parseEmbeddedSequence(TLoweringContext& ctx,
                             const std::vector<TStmtPtr>& stmts,
                             size_t index, EmbKind openKind,
                             const TEmbeddedMethod& openMethod,
                             std::vector<EmbSegment>& segments) {
    EmbSegment current;
    int depth = 0;
    for (size_t j = index + 1; j < stmts.size(); ++j) {
        EmbeddedCall call;
        EmbKind kind = EmbKind::Other;
        bool isEmb = embStmtCall(ctx, stmts[j], call, kind);
        if (isEmb && depth == 0) {
            bool boundary = false, closing = false;
            if (openKind == EmbKind::TryOpen) {
                boundary = kind == EmbKind::TryCatch ||
                           kind == EmbKind::TryFinally ||
                           kind == EmbKind::TryCloseEmpty ||
                           kind == EmbKind::CloseBrace;
                closing = kind == EmbKind::TryCloseEmpty ||
                          kind == EmbKind::CloseBrace;
            } else if (openKind == EmbKind::SyncOpen) {
                boundary = closing = kind == EmbKind::CloseBrace;
            } else if (openKind == EmbKind::SubmitOpen) {
                boundary = closing = kind == EmbKind::SubmitClose;
            } else if (openKind == EmbKind::SubmitOpenNetwork) {
                boundary = closing =
                    kind == EmbKind::SubmitCloseNetwork;
            }
            if (boundary) {
                current.boundary = kind;
                current.boundaryExpr = stmts[j]->expr;
                current.boundaryCall = call;
                segments.push_back(std::move(current));
                current = EmbSegment{};
                if (closing) return j - index + 1;
                continue;
            }
        }
        if (isEmb && embIsOpen(kind)) ++depth;
        else if (isEmb && embIsClose(kind) && depth > 0) --depth;
        current.stmts.push_back(stmts[j]);
    }
    fail(stmts[index]->pos,
         "@嵌入式代码 paired block " + openMethod.owner + "." +
             openMethod.name +
             " has no matching close call in the same statement "
             "list");
}

// Classic-AST guard transform shared by try/catch/finally and
// synchronized: statements after a pending exception (or a
// return/break/continue leaving the segment) are skipped, and
// the exit itself is deferred until finally / monitor-exit ran.
struct EmbFlags {
    std::string returned, result, breakFlag, continueFlag;
    std::string caught, finallyExit;
    bool hasResult = false;
};
enum class EmbGuard { Try, Catch, Finally };
E embGuardExpr(const EmbFlags& flags, EmbGuard guard,
               const TNodePos& pos) {
    E active = mkBinary(
        Expr::Eq, mkCall("__aster_cn_t_exc_is_pending", pos),
        mkNum(0, pos), pos);
    auto andEq0 = [&](const std::string& name) {
        active = mkBinary(Expr::And, std::move(active),
                          mkBinary(Expr::Eq, mkVar(name, pos),
                                   mkNum(0, pos), pos),
                          pos);
    };
    if (guard == EmbGuard::Finally) {
        andEq0(flags.finallyExit);
    } else {
        if (guard == EmbGuard::Catch)
            active = mkBinary(
                Expr::And, std::move(active),
                mkBinary(Expr::Ne, mkVar(flags.caught, pos),
                         mkNum(0, pos), pos),
                pos);
        andEq0(flags.returned);
        andEq0(flags.breakFlag);
        andEq0(flags.continueFlag);
    }
    return active;
}
std::vector<Stmt> embTransformList(TLoweringContext& ctx,
                                   std::vector<Stmt> stmts,
                                   const EmbFlags& flags,
                                   EmbGuard guard, bool inLoop);
std::vector<Stmt> embTransformStmt(TLoweringContext& ctx, Stmt stmt,
                                   const EmbFlags& flags,
                                   EmbGuard guard, bool inLoop) {
    TNodePos pos{stmt.line, stmt.col};
    std::vector<Stmt> out;
    auto wrap = [&](Stmt inner) {
        out.push_back(mkIfStmt(embGuardExpr(flags, guard, pos),
                               [&] {
                                   std::vector<Stmt> body;
                                   body.push_back(std::move(inner));
                                   return body;
                               }(),
                               {}, pos));
    };
    switch (stmt.k) {
    case Stmt::Return: {
        if (stmt.expr && flags.hasResult)
            out.push_back(mkAssignStmt(flags.result,
                                       std::move(stmt.expr), pos));
        out.push_back(
            mkAssignStmt(flags.returned, mkNum(1, pos), pos));
        if (guard == EmbGuard::Finally) {
            out.push_back(mkAssignStmt(flags.finallyExit,
                                       mkNum(1, pos), pos));
            out.push_back(mkExprStmt(
                mkCall("__aster_cn_t_exc_clear", pos), pos));
        }
        if (inLoop) out.push_back(mkStmt(Stmt::Break, pos));
        return out;
    }
    case Stmt::Break:
        if (inLoop) { wrap(std::move(stmt)); return out; }
        out.push_back(
            mkAssignStmt(flags.breakFlag, mkNum(1, pos), pos));
        if (guard == EmbGuard::Finally) {
            out.push_back(mkAssignStmt(flags.finallyExit,
                                       mkNum(1, pos), pos));
            out.push_back(
                mkAssignStmt(flags.returned, mkNum(0, pos), pos));
            out.push_back(mkExprStmt(
                mkCall("__aster_cn_t_exc_clear", pos), pos));
        }
        return out;
    case Stmt::Continue:
        if (inLoop) { wrap(std::move(stmt)); return out; }
        out.push_back(
            mkAssignStmt(flags.continueFlag, mkNum(1, pos), pos));
        if (guard == EmbGuard::Finally) {
            out.push_back(mkAssignStmt(flags.finallyExit,
                                       mkNum(1, pos), pos));
            out.push_back(
                mkAssignStmt(flags.returned, mkNum(0, pos), pos));
            out.push_back(mkExprStmt(
                mkCall("__aster_cn_t_exc_clear", pos), pos));
        }
        return out;
    case Stmt::If:
        stmt.thenBody = embTransformList(
            ctx, std::move(stmt.thenBody), flags, guard, inLoop);
        stmt.elseBody = embTransformList(
            ctx, std::move(stmt.elseBody), flags, guard, inLoop);
        wrap(std::move(stmt));
        return out;
    case Stmt::While:
    case Stmt::DoWhile:
        stmt.expr = mkBinary(Expr::And,
                             embGuardExpr(flags, guard, pos),
                             std::move(stmt.expr), pos);
        stmt.thenBody = embTransformList(
            ctx, std::move(stmt.thenBody), flags, guard, true);
        if (stmt.k == Stmt::DoWhile) wrap(std::move(stmt));
        else out.push_back(std::move(stmt));
        return out;
    case Stmt::For:
        stmt.forInit = embTransformList(
            ctx, std::move(stmt.forInit), flags, guard, inLoop);
        if (stmt.expr)
            stmt.expr = mkBinary(Expr::And,
                                 embGuardExpr(flags, guard, pos),
                                 std::move(stmt.expr), pos);
        stmt.forStep = embTransformList(
            ctx, std::move(stmt.forStep), flags, guard, inLoop);
        stmt.thenBody = embTransformList(
            ctx, std::move(stmt.thenBody), flags, guard, true);
        wrap(std::move(stmt));
        return out;
    case Stmt::Switch:
        for (auto& body : stmt.caseBodies)
            body = embTransformList(ctx, std::move(body), flags,
                                    guard, inLoop);
        stmt.elseBody = embTransformList(
            ctx, std::move(stmt.elseBody), flags, guard, inLoop);
        wrap(std::move(stmt));
        return out;
    default:
        wrap(std::move(stmt));
        return out;
    }
}
std::vector<Stmt> embTransformList(TLoweringContext& ctx,
                                   std::vector<Stmt> stmts,
                                   const EmbFlags& flags,
                                   EmbGuard guard, bool inLoop) {
    std::vector<Stmt> out;
    out.reserve(stmts.size());
    // Hoist this list's Lets before the per-statement guards:
    // a Let inside one guard If would scope the variable away
    // from the following statements (loop bodies included).
    {
        std::set<std::string> hoistedNames;
        for (auto& stmt : stmts) {
            if (stmt.k != Stmt::Let || stmt.isArray) continue;
            TNodePos pos{stmt.line, stmt.col};
            if (!hoistedNames.count(stmt.name)) {
                hoistedNames.insert(stmt.name);
                E init;
                auto local = ctx.frame.locals.find(stmt.name);
                if (local != ctx.frame.locals.end() &&
                    !local->second.empty())
                    init = defaultValue(ctx, local->second, pos);
                else if (stmt.ty == Ty::Bool) {
                    init = mkNum(0, pos);
                    init->boolLit = true;
                } else
                    init = mkCast(mkNum(0, pos), stmt.ty, pos);
                Stmt let = mkStmt(Stmt::Let, pos);
                let.name = stmt.name;
                let.ty = stmt.ty;
                let.isPtr = stmt.isPtr;
                let.isBool = stmt.isBool;
                let.expr = std::move(init);
                out.push_back(std::move(let));
            }
            Stmt assign = mkStmt(Stmt::Assign, pos);
            assign.name = stmt.name;
            assign.expr = stmt.expr
                              ? std::move(stmt.expr)
                              : mkCast(mkNum(0, pos), stmt.ty, pos);
            stmt = std::move(assign);
        }
    }
    for (auto& stmt : stmts) {
        auto lowered = embTransformStmt(ctx, std::move(stmt), flags,
                                        guard, inLoop);
        for (auto& s : lowered) out.push_back(std::move(s));
    }
    return out;
}
// Hoist top-level Lets of a segment before the guard: a Let
// inside the guard If would scope the variable away from the
// catch/finally/after statements that read it.
void embHoistLets(TLoweringContext& ctx, std::vector<Stmt>& segment,
                  std::vector<Stmt>& hoisted,
                  std::set<std::string>& hoistedNames) {
    for (auto& stmt : segment) {
        if (stmt.k != Stmt::Let || stmt.isArray) continue;
        TNodePos pos{stmt.line, stmt.col};
        if (!hoistedNames.count(stmt.name)) {
            hoistedNames.insert(stmt.name);
            E init;
            auto local = ctx.frame.locals.find(stmt.name);
            if (local != ctx.frame.locals.end() &&
                !local->second.empty())
                init = defaultValue(ctx, local->second, pos);
            else if (stmt.ty == Ty::Bool) {
                init = mkNum(0, pos);
                init->boolLit = true;
            } else
                init = mkCast(mkNum(0, pos), stmt.ty, pos);
            Stmt let = mkStmt(Stmt::Let, pos);
            let.name = stmt.name;
            let.ty = stmt.ty;
            let.isPtr = stmt.isPtr;
            let.isBool = stmt.isBool;
            let.expr = std::move(init);
            hoisted.push_back(std::move(let));
        }
        Stmt assign = mkStmt(Stmt::Assign, pos);
        assign.name = stmt.name;
        assign.expr = stmt.expr ? std::move(stmt.expr)
                                : mkCast(mkNum(0, pos), stmt.ty, pos);
        stmt = std::move(assign);
    }
}
struct EmbExit {
    EmbFlags flags;
    std::string savedPending, savedObject, savedMessage;
};
// Deferred exit handling after finally / monitor-exit ran.
void embAppendExit(TLoweringContext& ctx, std::vector<Stmt>& out,
                   const EmbExit& exit, const TNodePos& pos) {
    const EmbFlags& flags = exit.flags;
    auto restoreSaved = [&] {
        return mkExprStmt(
            mkCallArgs("__aster_cn_t_exc_restore",
                       {mkVar(exit.savedPending, pos),
                        mkVar(exit.savedObject, pos),
                        mkVar(exit.savedMessage, pos)},
                       pos),
            pos);
    };
    auto clearExc = [&] {
        return mkExprStmt(mkCall("__aster_cn_t_exc_clear", pos),
                          pos);
    };
    {
        std::vector<Stmt> body;
        body.push_back(clearExc());
        body.push_back(restoreSaved());
        Stmt ret = mkStmt(Stmt::Return, pos);
        if (!ctx.frame.returnTypeName.empty())
            ret.expr = flags.hasResult
                           ? mkVar(flags.result, pos)
                           : defaultValue(ctx,
                                          ctx.frame.returnTypeName,
                                          pos);
        body.push_back(std::move(ret));
        out.push_back(mkIfStmt(
            mkBinary(Expr::Ne, mkVar(flags.returned, pos),
                     mkNum(0, pos), pos),
            std::move(body), {}, pos));
    }
    if (ctx.frame.loopDepth > 0) {
        std::vector<Stmt> body;
        body.push_back(clearExc());
        body.push_back(restoreSaved());
        body.push_back(mkStmt(Stmt::Break, pos));
        out.push_back(mkIfStmt(
            mkBinary(Expr::Ne, mkVar(flags.breakFlag, pos),
                     mkNum(0, pos), pos),
            std::move(body), {}, pos));
        std::vector<Stmt> cbody;
        cbody.push_back(clearExc());
        cbody.push_back(restoreSaved());
        cbody.push_back(mkStmt(Stmt::Continue, pos));
        out.push_back(mkIfStmt(
            mkBinary(Expr::Ne, mkVar(flags.continueFlag, pos),
                     mkNum(0, pos), pos),
            std::move(cbody), {}, pos));
    }
    if (ctx.frame.tryDepth == 0) {
        // Uncaught: propagate out of the method (pending stays
        // set so a caller's try segment observes it).
        std::vector<Stmt> body;
        Stmt ret = mkStmt(Stmt::Return, pos);
        if (!ctx.frame.returnTypeName.empty())
            ret.expr = defaultValue(ctx, ctx.frame.returnTypeName,
                                    pos);
        body.push_back(std::move(ret));
        out.push_back(mkIfStmt(
            mkBinary(Expr::Ne,
                     mkCall("__aster_cn_t_exc_is_pending", pos),
                     mkNum(0, pos), pos),
            std::move(body), {}, pos));
    }
    {
        std::vector<Stmt> body;
        body.push_back(restoreSaved());
        out.push_back(mkIfStmt(
            mkBinary(Expr::Eq,
                     mkCall("__aster_cn_t_exc_is_pending", pos),
                     mkNum(0, pos), pos),
            std::move(body), {}, pos));
    }
}
EmbExit embMakeExit(TLoweringContext& ctx, std::vector<Stmt>& out,
                    const TNodePos& pos) {
    ensureExcPrimitives(ctx, pos);
    EmbExit exit;
    exit.savedPending = embTemp(ctx, "try_saved_pending");
    exit.savedObject = embTemp(ctx, "try_saved_object");
    exit.savedMessage = embTemp(ctx, "try_saved_message");
    exit.flags.returned = embTemp(ctx, "try_returned");
    exit.flags.breakFlag = embTemp(ctx, "try_break");
    exit.flags.continueFlag = embTemp(ctx, "try_continue");
    exit.flags.caught = embTemp(ctx, "try_caught");
    exit.flags.finallyExit = embTemp(ctx, "try_finally_exit");
    exit.flags.hasResult = !ctx.frame.returnTypeName.empty();
    if (exit.flags.hasResult)
        exit.flags.result = embTemp(ctx, "try_result");
    out.push_back(mkLetStmt(exit.savedPending, Ty::I32,
                            mkCall("__aster_cn_t_exc_is_pending",
                                   pos),
                            pos));
    out.push_back(mkLetStmt(exit.savedObject, Ty::Ptr,
                            mkCall("__aster_cn_t_exc_object_peek",
                                   pos),
                            pos));
    out.push_back(mkLetStmt(exit.savedMessage, Ty::Ptr,
                            mkCall("__aster_cn_t_exc_message_get",
                                   pos),
                            pos));
    out.push_back(mkExprStmt(mkCall("__aster_cn_t_exc_clear", pos),
                             pos));
    for (const std::string& name :
         {exit.flags.returned, exit.flags.breakFlag,
          exit.flags.continueFlag, exit.flags.caught,
          exit.flags.finallyExit})
        out.push_back(
            mkLetStmt(name, Ty::I32, mkNum(0, pos), pos));
    if (exit.flags.hasResult)
        out.push_back(mkLetStmt(
            exit.flags.result,
            resolveTy(ctx, ctx.frame.returnTypeName, pos),
            defaultValue(ctx, ctx.frame.returnTypeName, pos), pos));
    return exit;
}
std::vector<Stmt> lowerTrySequence(TLoweringContext& ctx,
                                   std::vector<EmbSegment> segments,
                                   const TNodePos& pos) {
    // segments: try [catch] [finally]; boundaries mark the kind
    // that ended each segment.
    int catchIndex = -1, finallyIndex = -1;
    for (size_t i = 0; i + 1 < segments.size(); ++i) {
        if (segments[i].boundary == EmbKind::TryCatch)
            catchIndex = static_cast<int>(i) + 1;
        if (segments[i].boundary == EmbKind::TryFinally)
            finallyIndex = static_cast<int>(i) + 1;
    }
    std::vector<Stmt> out;
    EmbExit exit = embMakeExit(ctx, out, pos);
    std::vector<std::vector<Stmt>> classic(segments.size());
    ++ctx.frame.tryDepth;
    for (size_t i = 0; i < segments.size(); ++i)
        classic[i] = lowerStmts(ctx, segments[i].stmts);
    --ctx.frame.tryDepth;
    std::vector<Stmt> hoisted;
    std::set<std::string> hoistedNames;
    for (auto& segment : classic)
        embHoistLets(ctx, segment, hoisted, hoistedNames);
    for (auto& stmt : hoisted) out.push_back(std::move(stmt));
    auto transformed = embTransformList(
        ctx, std::move(classic[0]), exit.flags, EmbGuard::Try,
        false);
    for (auto& stmt : transformed) out.push_back(std::move(stmt));
    if (catchIndex >= 0) {
        out.push_back(mkAssignStmt(
            exit.flags.caught,
            mkCall("__aster_cn_t_exc_is_pending", pos), pos));
        std::vector<Stmt> body;
        body.push_back(mkExprStmt(
            mkCall("__aster_cn_t_exc_clear_pending", pos), pos));
        auto catchStmts = embTransformList(
            ctx, std::move(classic[catchIndex]), exit.flags,
            EmbGuard::Catch, false);
        for (auto& stmt : catchStmts) body.push_back(std::move(stmt));
        out.push_back(mkIfStmt(
            mkBinary(Expr::Ne, mkVar(exit.flags.caught, pos),
                     mkNum(0, pos), pos),
            std::move(body), {}, pos));
    } else if (segments.back().boundary ==
               EmbKind::TryCloseEmpty) {
        // } catch (Exception e) {} — swallow.
        out.push_back(mkExprStmt(
            mkCall("__aster_cn_t_exc_clear", pos), pos));
    }
    if (finallyIndex >= 0) {
        std::string incomingPending = embTemp(ctx, "try_in_pending");
        std::string incomingObject = embTemp(ctx, "try_in_object");
        std::string incomingMessage = embTemp(ctx, "try_in_message");
        out.push_back(mkLetStmt(
            incomingPending, Ty::I32,
            mkCall("__aster_cn_t_exc_is_pending", pos), pos));
        out.push_back(mkLetStmt(
            incomingObject, Ty::Ptr,
            mkCall("__aster_cn_t_exc_object_peek", pos), pos));
        out.push_back(mkLetStmt(
            incomingMessage, Ty::Ptr,
            mkCall("__aster_cn_t_exc_message_get", pos), pos));
        out.push_back(mkExprStmt(
            mkCall("__aster_cn_t_exc_clear", pos), pos));
        auto finallyStmts = embTransformList(
            ctx, std::move(classic[finallyIndex]), exit.flags,
            EmbGuard::Finally, false);
        for (auto& stmt : finallyStmts)
            out.push_back(std::move(stmt));
        std::vector<Stmt> body;
        body.push_back(mkExprStmt(
            mkCallArgs("__aster_cn_t_exc_restore",
                       {mkVar(incomingPending, pos),
                        mkVar(incomingObject, pos),
                        mkVar(incomingMessage, pos)},
                       pos),
            pos));
        out.push_back(mkIfStmt(
            mkBinary(
                Expr::And,
                mkBinary(Expr::Eq,
                         mkVar(exit.flags.finallyExit, pos),
                         mkNum(0, pos), pos),
                mkBinary(Expr::Eq,
                         mkCall("__aster_cn_t_exc_is_pending", pos),
                         mkNum(0, pos), pos),
                pos),
            std::move(body), {}, pos));
    }
    embAppendExit(ctx, out, exit, pos);
    return out;
}
std::vector<Stmt> lowerSyncSequence(TLoweringContext& ctx,
                                    const TExprPtr& openExpr,
                                    const EmbeddedCall& openCall,
                                    std::vector<EmbSegment> segments,
                                    const TNodePos& pos) {
    if (openExpr->args.empty() || openExpr->args[0].isHole ||
        !openExpr->args[0].expr)
        fail(pos, "@嵌入式代码 synchronized " + openCall.method->owner +
                      "." + openCall.method->name +
                      " requires a lock object argument");
    ensureEmbeddedExternals(ctx, pos);
    std::vector<Stmt> out;
    EmbExit exit = embMakeExit(ctx, out, pos);
    std::string lock = embTemp(ctx, "sync_lock");
    out.push_back(mkLetStmt(
        lock, Ty::Ptr,
        mkCast(lowerExpr(ctx, openExpr->args[0].expr), Ty::Ptr, pos),
        pos));
    ++ctx.frame.tryDepth;
    std::vector<Stmt> classic = lowerStmts(ctx, segments[0].stmts);
    --ctx.frame.tryDepth;
    std::vector<Stmt> hoisted;
    std::set<std::string> hoistedNames;
    embHoistLets(ctx, classic, hoisted, hoistedNames);
    for (auto& stmt : hoisted) out.push_back(std::move(stmt));
    out.push_back(mkExprStmt(
        mkCallArgs("__aster_cn_t_monitor_enter",
                   {mkVar(lock, pos)}, pos),
        pos));
    auto transformed = embTransformList(ctx, std::move(classic),
                                        exit.flags, EmbGuard::Try,
                                        false);
    for (auto& stmt : transformed) out.push_back(std::move(stmt));
    out.push_back(mkExprStmt(
        mkCallArgs("__aster_cn_t_monitor_exit",
                   {mkVar(lock, pos)}, pos),
        pos));
    embAppendExit(ctx, out, exit, pos);
    return out;
}

// Runnable-submit capture scan: .t locals/parameters the segment
// reads (by value, like a Java anonymous Runnable), plus whether
// it touches 本对象. Assigning to a captured local is rejected
// by name (Java captures are effectively final; the write would
// otherwise silently land in the synthetic copy).
struct EmbCaptureScan {
    std::vector<std::pair<std::string, std::string>> captures;
    std::set<std::string, std::less<>> declared;
    std::set<std::string, std::less<>> assigned;
    bool usesSelf = false;
};
void embScanExpr(TLoweringContext& ctx, const TExprPtr& e,
                 EmbCaptureScan& scan);
void embScanStmts(TLoweringContext& ctx,
                  const std::vector<TStmtPtr>& stmts,
                  EmbCaptureScan& scan);
void embNoteName(TLoweringContext& ctx, std::string_view name,
                 EmbCaptureScan& scan) {
    if (name == "__aster_cn_this" ||
        name == ctx.frame.eventReceiverName) {
        scan.usesSelf = true;
        return;
    }
    auto local = ctx.frame.locals.find(name);
    if (local != ctx.frame.locals.end() &&
        !scan.declared.count(name)) {
        for (const auto& capture : scan.captures)
            if (capture.first == name) return;
        scan.captures.push_back({std::string(name), local->second});
        return;
    }
    if (scan.declared.count(name) || ctx.classes.count(name))
        return;
    if (const TFieldInfo* field =
            findField(ctx, ctx.frame.className, name)) {
        if (!field->isStatic) scan.usesSelf = true;
        return;
    }
    if (const TPropInfo* prop =
            findProp(ctx, ctx.frame.className, name, true)) {
        (void)prop;
        scan.usesSelf = true;
        return;
    }
    if (ctx.globalMembers.count(name)) return;
    // Bare instance method call / event name: needs 本对象.
    if (!ctx.frame.isStatic &&
        findMethod(ctx, ctx.frame.className, name, 0))
        scan.usesSelf = true;
}
void embScanExpr(TLoweringContext& ctx, const TExprPtr& e,
                 EmbCaptureScan& scan) {
    if (!e) return;
    switch (e->kind) {
    case TExprKind::This:
    case TExprKind::Super:
        scan.usesSelf = true;
        return;
    case TExprKind::Name: {
        auto parts = splitDots(e->name);
        if (parts.size() == 1) embNoteName(ctx, e->name, scan);
        return;
    }
    case TExprKind::Assign:
        if (e->object && e->object->kind == TExprKind::Name &&
            ctx.frame.locals.count(e->object->name) &&
            !scan.declared.count(e->object->name))
            scan.assigned.insert(e->object->name);
        embScanExpr(ctx, e->object, scan);
        embScanExpr(ctx, e->rhs, scan);
        return;
    case TExprKind::Code:
        for (const std::string& ref : embeddedRefs(e->javaRawText)) {
            std::string_view name =
                std::string_view(ref).substr(1);
            if (name.find('<') != std::string_view::npos)
                continue;
            if (name == "this") { scan.usesSelf = true; continue; }
            if (ctx.frame.locals.count(name) &&
                !scan.declared.count(name) &&
                isCodeWriteBack(e->javaRawText, name))
                scan.assigned.emplace(name);
            embNoteName(ctx, name, scan);
        }
        return;
    default:
        break;
    }
    embScanExpr(ctx, e->object, scan);
    embScanExpr(ctx, e->rhs, scan);
    embScanExpr(ctx, e->index, scan);
    for (const auto& arg : e->args)
        if (!arg.isHole) embScanExpr(ctx, arg.expr, scan);
    for (const auto& elem : e->elements)
        embScanExpr(ctx, elem, scan);
    for (const auto& entry : e->tableEntries)
        embScanExpr(ctx, entry.value, scan);
}
void embScanStmts(TLoweringContext& ctx,
                  const std::vector<TStmtPtr>& stmts,
                  EmbCaptureScan& scan) {
    for (const auto& stmt : stmts) {
        if (!stmt) continue;
        switch (stmt->kind) {
        case TStmtKind::VarDecl:
            if (stmt->field.hasInit)
                embScanExpr(ctx, stmt->field.init, scan);
            scan.declared.insert(stmt->field.name);
            break;
        case TStmtKind::CodeStmt:
        case TStmtKind::CodeBlock:
            for (const std::string& ref :
                 embeddedRefs(stmt->javaRawText)) {
                std::string_view name =
                    std::string_view(ref).substr(1);
                if (name.find('<') != std::string_view::npos)
                    continue;
                if (name == "this") {
                    scan.usesSelf = true;
                    continue;
                }
                if (ctx.frame.locals.count(name) &&
                    !scan.declared.count(name) &&
                    isCodeWriteBack(stmt->javaRawText, name))
                    scan.assigned.emplace(name);
                embNoteName(ctx, name, scan);
            }
            break;
        case TStmtKind::EventBlock:
            if (stmt->eventBlock)
                embScanExpr(ctx, stmt->eventBlock->target, scan);
            break;
        case TStmtKind::SubscribeEvent:
            scan.usesSelf = true;
            for (const std::string& target : stmt->subscribeTargets)
                embNoteName(ctx, target, scan);
            break;
        case TStmtKind::Loop:
            embScanExpr(ctx, stmt->loop.start, scan);
            embScanExpr(ctx, stmt->loop.end, scan);
            embScanExpr(ctx, stmt->loop.step, scan);
            embScanExpr(ctx, stmt->loop.iterable, scan);
            embScanExpr(ctx, stmt->loop.cond, scan);
            if (!stmt->loop.varName.empty())
                scan.declared.insert(stmt->loop.varName);
            if (!stmt->loop.valueVar.empty())
                scan.declared.insert(stmt->loop.valueVar);
            if (!stmt->loop.keyVar.empty())
                scan.declared.insert(stmt->loop.keyVar);
            embScanStmts(ctx, stmt->body, scan);
            break;
        case TStmtKind::If:
            embScanExpr(ctx, stmt->cond, scan);
            embScanStmts(ctx, stmt->thenStmts, scan);
            for (const auto& branch : stmt->elseIfs) {
                embScanExpr(ctx, branch.cond, scan);
                embScanStmts(ctx, branch.stmts, scan);
            }
            embScanStmts(ctx, stmt->elseStmts, scan);
            break;
        case TStmtKind::Match:
            embScanExpr(ctx, stmt->matchValue, scan);
            for (const auto& matchCase : stmt->cases) {
                for (const auto& match : matchCase.matches)
                    embScanExpr(ctx, match, scan);
                embScanStmts(ctx, matchCase.stmts, scan);
            }
            break;
        default:
            embScanExpr(ctx, stmt->expr, scan);
            break;
        }
    }
}

// Cross-fragment Java spill referenced inside a synthetic
// Runnable/callback segment (runnable.run() inside
// 提交到新线程运行): the spill native temp is captured by
// value through the same pack as .t locals, and the synthetic
// frame carries the spill table so lowerCodeStmt captures it.
std::string javaSpillTName(const std::string& javaType) {
    std::string base = javaType;
    size_t lt = base.find('<');
    if (lt != std::string::npos) base = base.substr(0, lt);
    if (base.size() > 2 &&
        base.compare(base.size() - 2, 2, "[]") == 0)
        return "对象";
    if (base == "boolean") return "逻辑型";
    if (base == "byte") return "字节";
    if (base == "char") return "字符";
    if (base == "short") return "短整数";
    if (base == "int") return "整数";
    if (base == "long") return "长整数";
    if (base == "float") return "单精度小数";
    if (base == "double") return "小数";
    return "对象";
}
void embAddSpillCaptures(TLoweringContext& ctx,
                         const std::vector<TStmtPtr>& stmts,
                         EmbCaptureScan& scan) {
    if (ctx.frame.javaSpills.empty()) return;
    std::vector<const TStmt*> fragments;
    std::function<void(const std::vector<TStmtPtr>&)> collect =
        [&](const std::vector<TStmtPtr>& list) {
            for (const TStmtPtr& stmt : list) {
                if (!stmt) continue;
                if (stmt->kind == TStmtKind::CodeStmt ||
                    stmt->kind == TStmtKind::CodeBlock)
                    fragments.push_back(stmt.get());
                collect(stmt->thenStmts);
                for (const TIfBranch& branch : stmt->elseIfs)
                    collect(branch.stmts);
                collect(stmt->elseStmts);
                for (const TMatchCase& matchCase : stmt->cases)
                    collect(matchCase.stmts);
                collect(stmt->body);
            }
        };
    collect(stmts);
    for (const std::string& name : ctx.frame.javaSpillOrder) {
        bool referenced = false;
        bool assigned = false;
        for (const TStmt* fragment : fragments) {
            bool declaredHere = false;
            for (const auto& decl : javaFragmentDecls(*fragment))
                if (decl.first == name) declaredHere = true;
            if (declaredHere) continue;
            std::string clean = stripJavaNoise(fragment->javaRawText);
            if (javaPlainRef(clean, name)) referenced = true;
            if (javaPlainAssign(clean, name)) assigned = true;
        }
        if (!referenced) continue;
        bool seen = false;
        for (const auto& capture : scan.captures)
            if (capture.first == name) seen = true;
        if (!seen)
            scan.captures.push_back(
                {name, javaSpillTName(ctx.frame.javaSpills[name])});
        if (assigned) scan.assigned.emplace(name);
    }
}
void embCarrySpills(TLoweringContext& ctx,
                    const TLoweringContext::Frame& saved) {
    ctx.frame.javaSpills = saved.javaSpills;
    ctx.frame.javaSpillOrder = saved.javaSpillOrder;
    for (const std::string& name : saved.javaSpillOrder)
        ctx.frame.javaSpillDeclared.insert(name);
}
E embToBits(TLoweringContext& ctx, E value,
            const std::string& typeName, const TNodePos& pos) {
    Ty ty = resolveTy(ctx, typeName, pos);
    if (ty == Ty::F32) {
        ensureExternal(ctx, "td_rt_f32_bits", {Ty::F32}, Ty::I64,
                       "td_rt_f32_bits");
        return mkCallArgs("td_rt_f32_bits", {std::move(value)}, pos);
    }
    if (ty == Ty::F64) {
        ensureExternal(ctx, "td_rt_f64_bits", {Ty::F64}, Ty::I64,
                       "td_rt_f64_bits");
        return mkCallArgs("td_rt_f64_bits", {std::move(value)}, pos);
    }
    return mkCast(std::move(value), Ty::I64, pos);
}
E embFromBits(TLoweringContext& ctx, E bits,
              const std::string& typeName, const TNodePos& pos) {
    Ty ty = resolveTy(ctx, typeName, pos);
    if (ty == Ty::F32) {
        ensureExternal(ctx, "td_rt_bits_f32", {Ty::I64}, Ty::F32,
                       "td_rt_bits_f32");
        return mkCallArgs("td_rt_bits_f32", {std::move(bits)}, pos);
    }
    if (ty == Ty::F64) {
        ensureExternal(ctx, "td_rt_bits_f64", {Ty::I64}, Ty::F64,
                       "td_rt_bits_f64");
        return mkCallArgs("td_rt_bits_f64", {std::move(bits)}, pos);
    }
    return mkCast(std::move(bits), ty, pos);
}
// Submit kinds for __aster_cn_t_submit (bootstrap side).
int embSubmitKind(const TEmbeddedMethod& method,
                  const TNodePos& pos) {
    const std::string& body = method.bodyText;
    if (body.find("new Thread") != std::string::npos) return 0;
    if (body.find("runOnUiThread") != std::string::npos) return 1;
    if (body.find("mainHandler.post") != std::string::npos) return 2;
    if (body.find("submitGlobal") != std::string::npos) return 3;
    if (body.find("submitMain") != std::string::npos) return 4;
    if (body.find("->submit") != std::string::npos) return 5;
    if (body.find("cachedThreadPool") != std::string::npos) return 6;
    if (body.find("fixedThreadPool") != std::string::npos) return 7;
    fail(pos, "@嵌入式代码 Runnable submit " + method.owner + "." +
                  method.name +
                  " has an unrecognised submission target: " + body);
}
std::vector<Stmt> lowerSubmitSequence(TLoweringContext& ctx,
                                      const TExprPtr& openExpr,
                                      const EmbeddedCall& openCall,
                                      std::vector<EmbSegment> segments,
                                      const TNodePos& pos) {
    const TEmbeddedMethod& method = *openCall.method;
    const int kind = embSubmitKind(method, pos);
    EmbCaptureScan scan;
    embScanStmts(ctx, segments[0].stmts, scan);
    embAddSpillCaptures(ctx, segments[0].stmts, scan);
    for (const auto& capture : scan.captures) {
        if (scan.assigned.count(capture.first))
            fail(pos, "@嵌入式代码 submit segment assigns to "
                      "captured local '" +
                          capture.first +
                          "'; Runnable captures are by value — "
                          "write a field or static instead");
        if (ctx.frame.arrayLocals.count(capture.first))
            fail(pos, "@嵌入式代码 submit segment captures fixed "
                      "array local '" +
                          capture.first +
                          "', which has no by-value pack form");
    }
    ensureCapturePack(ctx, pos);
    ensureEmbeddedExternals(ctx, pos);
    // Synthetic Runnable body: (self, pack) -> void.
    std::string symbol = "__aster_cn_t_submit_fn_" +
                         std::to_string(ctx.nextSynthetic++);
    Function fn;
    fn.name = symbol;
    fn.sourceName = ctx.frame.methodName + " 提交";
    fn.line = pos.line;
    fn.col = pos.column;
    fn.sourceFile = !ctx.currentFile.empty()
                        ? ctx.currentFile
                        : (ctx.program ? ctx.program->sourceFile : "");
    fn.retType = Ty::Void;
    {
        auto owner = ctx.classes.find(ctx.frame.className);
        Ty receiver = (owner != ctx.classes.end() &&
                       owner->second.sid >= 0)
                          ? Ty::ptrTo(owner->second.sid)
                          : Ty::Ptr;
        addParam(fn, "__aster_cn_this", receiver);
    }
    addParam(fn, "__aster_cn_pack", Ty::Ptr);
    {
        // Move, not copy (2026-12-20 energy6): the copy
        // form deep-copied the locals/spills maps (a node
        // allocation per local) twice per nested lowering
        // -- once into saved, once back -- although the
        // live frame is reset to empty right after and
        // discarded at restore. saved still reads exactly
        // as before between the two moves.
        TLoweringContext::Frame saved = std::move(ctx.frame);
        ctx.frame = TLoweringContext::Frame{};
        ctx.frame.className = saved.className;
        ctx.frame.methodName = saved.methodName;
        ctx.frame.returnTypeName = "";
        ctx.frame.isStatic = saved.isStatic && !scan.usesSelf;
        ctx.frame.sourceFile = saved.sourceFile;
        ctx.frame.eventReceiverName = "__aster_cn_this";
        ctx.frame.eventReceiverType = saved.className;
        ctx.frame.locals["__aster_cn_this"] = saved.className;
        embCarrySpills(ctx, saved);
        for (const auto& capture : scan.captures)
            ctx.frame.locals[capture.first] = capture.second;
        for (size_t i = 0; i < scan.captures.size(); ++i) {
            E bits = mkCallArgs(
                "__aster_cn_t_capture_get",
                {mkVar("__aster_cn_pack", pos),
                 mkNum(static_cast<uint64_t>(i), pos)},
                pos);
            fn.body.push_back(mkLetStmt(
                scan.captures[i].first,
                resolveTy(ctx, scan.captures[i].second, pos),
                embFromBits(ctx, std::move(bits),
                            scan.captures[i].second, pos),
                pos));
        }
        auto body = lowerStmts(ctx, segments[0].stmts);
        for (auto& stmt : body) fn.body.push_back(std::move(stmt));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        ctx.frame = std::move(saved);
    }
    ctx.functionNames.insert(symbol);
    ctx.result.functions.push_back(std::move(fn));
    // Call site: pack captures, submit.
    std::vector<Stmt> out;
    std::string pack = embTemp(ctx, "submit_pack");
    out.push_back(mkLetStmt(
        pack, Ty::Ptr,
        mkCallArgs("__aster_cn_t_capture_pack",
                   {mkNum(static_cast<uint64_t>(
                              scan.captures.size()),
                          pos)},
                   pos),
        pos));
    for (size_t i = 0; i < scan.captures.size(); ++i)
        out.push_back(mkExprStmt(
            mkCallArgs("__aster_cn_t_capture_set",
                       {mkVar(pack, pos),
                        mkNum(static_cast<uint64_t>(i), pos),
                        embToBits(ctx,
                                  mkVar(scan.captures[i].first,
                                        pos),
                                  scan.captures[i].second, pos)},
                       pos),
            pos));
    E selfValue = ctx.frame.isStatic
                      ? mkCast(mkNum(0, pos), Ty::Ptr, pos)
                      : mkCast(mkVar(selfVarName(ctx), pos),
                               Ty::Ptr, pos);
    E targetValue = mkCast(mkNum(0, pos), Ty::Ptr, pos);
    if (kind == 1) {
        // #窗口.runOnUiThread(...): the window argument.
        if (openExpr->args.empty() || openExpr->args[0].isHole ||
            !openExpr->args[0].expr)
            fail(pos, "@嵌入式代码 " + method.owner + "." +
                          method.name +
                          " requires a window argument");
        targetValue = mkCast(
            lowerExpr(ctx, openExpr->args[0].expr), Ty::Ptr, pos);
    } else if (kind == 5) {
        // #this->submit(...): the scheduler receiver.
        if (!openCall.receiver)
            fail(pos, "@嵌入式代码 " + method.owner + "." +
                          method.name +
                          " requires a scheduler receiver");
        targetValue = mkCast(lowerExpr(ctx, openCall.receiver),
                             Ty::Ptr, pos);
    }
    ensureSubmitExternal(ctx, kind);
    E submit = mkCallArgs(
        "__aster_cn_t_submit_" + std::to_string(kind),
        {mkCast(mkVar(symbol, pos), Ty::Ptr, pos),
         std::move(selfValue), mkVar(pack, pos),
         std::move(targetValue)},
        pos);
    if (kind == 0) {
        std::string handle = embTemp(ctx, "thread_handle");
        ctx.frame.locals[handle] = "对象";
        ctx.frame.threadHandles.push_back(handle);
        out.push_back(
            mkLetStmt(handle, Ty::Ptr, std::move(submit), pos));
    } else {
        out.push_back(mkExprStmt(std::move(submit), pos));
    }
    return out;
}
// P7f network paired block: GET/POST异步请求（网址[, Cookie[,
// 编码]]) <callback .t statements> 结束网络请求(). The open
// fragment defines httpGetUrl/Cookie/Charset/Method and
// httpGetResult = new 网络请求结果, wraps the callback
// statements in a Runnable; the close fragment submits a
// worker that fills the result via httpRequest and posts the
// callback to the main looper. Lowering mirrors that shape:
// a result object and a capture pack (user captures, result,
// url, cookie, charset) are created at the call site, a
// synthetic worker function (new thread, submit kind 0) runs
// a synthetic DEX leaf carrying the close fragment's fill
// logic verbatim in shape, then posts the synthetic callback
// function to the main handler (submit kind 2).
// 取网络请求结果() inside the callback reads the result
// local (frame.httpResultLocal). Deviations from the Java
// fragment, registered: the worker is a fresh thread, not
// 网络请求.cachedThreadPool; the callback always posts
// (the worker is never the main thread, so the fragment's
// direct-run branch cannot fire).
std::vector<Stmt> lowerNetworkSequence(
        TLoweringContext& ctx, const TExprPtr& openExpr,
        const EmbeddedCall& openCall,
        std::vector<EmbSegment> segments, const TNodePos& pos) {
    const TEmbeddedMethod& method = *openCall.method;
    const std::string qualified = method.owner + "." + method.name;
    // httpRequestMethod = "GET"/"POST" from the open fragment.
    std::string httpMethod;
    {
        const std::string marker = "httpRequestMethod = \"";
        size_t at = method.bodyText.find(marker);
        if (at != std::string::npos) {
            size_t begin = at + marker.size();
            size_t end = method.bodyText.find('"', begin);
            if (end != std::string::npos)
                httpMethod =
                    method.bodyText.substr(begin, end - begin);
        }
    }
    if (httpMethod.empty())
        fail(pos, "@嵌入式代码 network paired block " + qualified +
                      " has no httpRequestMethod in its open "
                      "fragment; not inlined");
    // Result class from #cls<...> httpGetResult = new #cls<...>().
    std::string resultClass;
    {
        const std::string marker = "#cls<";
        size_t at = method.bodyText.find(marker);
        if (at != std::string::npos) {
            size_t begin = at + marker.size();
            size_t end = method.bodyText.find('>', begin);
            if (end != std::string::npos)
                resultClass =
                    method.bodyText.substr(begin, end - begin);
        }
    }
    if (resultClass.empty() || !ctx.classes.count(resultClass))
        fail(pos, "@嵌入式代码 network paired block " + qualified +
                      " result class '" + resultClass +
                      "' is not in this program; not inlined");
    EmbCaptureScan scan;
    embScanStmts(ctx, segments[0].stmts, scan);
    embAddSpillCaptures(ctx, segments[0].stmts, scan);
    for (const auto& capture : scan.captures) {
        if (scan.assigned.count(capture.first))
            fail(pos, "@嵌入式代码 network callback assigns to "
                      "captured local '" +
                          capture.first +
                          "'; Runnable captures are by value");
        if (ctx.frame.arrayLocals.count(capture.first))
            fail(pos, "@嵌入式代码 network callback captures "
                      "fixed array local '" +
                          capture.first +
                          "', which has no by-value pack form");
    }
    ensureCapturePack(ctx, pos);
    ensureEmbeddedExternals(ctx, pos);
    const std::string resultLocal = "__aster_cn_http_result";
    // Pack layout: user captures, result, url, cookie, charset.
    const size_t resultIndex = scan.captures.size();
    const size_t packSize = resultIndex + 4;
    auto unpackCaptures = [&](Function& fn,
                              const std::string& packName) {
        for (size_t i = 0; i < scan.captures.size(); ++i) {
            const std::string typeName =
                scan.captures[i].second.empty()
                    ? "对象"
                    : scan.captures[i].second;
            E bits = mkCallArgs(
                "__aster_cn_t_capture_get",
                {mkVar(packName, pos),
                 mkNum(static_cast<uint64_t>(i), pos)},
                pos);
            fn.body.push_back(mkLetStmt(
                scan.captures[i].first,
                resolveTy(ctx, typeName, pos),
                embFromBits(ctx, std::move(bits), typeName, pos),
                pos));
        }
        E bits = mkCallArgs(
            "__aster_cn_t_capture_get",
            {mkVar(packName, pos),
             mkNum(static_cast<uint64_t>(resultIndex), pos)},
            pos);
        fn.body.push_back(mkLetStmt(
            resultLocal, resolveTy(ctx, resultClass, pos),
            embFromBits(ctx, std::move(bits), resultClass, pos),
            pos));
    };
    auto makeSynthetic = [&](const std::string& symbol,
                             const std::string& sourceName) {
        Function fn;
        fn.name = symbol;
        fn.sourceName = sourceName;
        fn.line = pos.line;
        fn.col = pos.column;
        fn.sourceFile = !ctx.currentFile.empty()
                        ? ctx.currentFile
                        : (ctx.program ? ctx.program->sourceFile : "");
        fn.retType = Ty::Void;
        auto owner = ctx.classes.find(ctx.frame.className);
        Ty receiver = (owner != ctx.classes.end() &&
                       owner->second.sid >= 0)
                          ? Ty::ptrTo(owner->second.sid)
                          : Ty::Ptr;
        addParam(fn, "__aster_cn_this", receiver);
        addParam(fn, "__aster_cn_pack", Ty::Ptr);
        return fn;
    };
    // Callback function: user statements on the main thread.
    std::string callbackSymbol = "__aster_cn_t_net_cb_" +
                                 std::to_string(ctx.nextSynthetic++);
    {
        Function fn = makeSynthetic(callbackSymbol,
                                    ctx.frame.methodName + " 网络回调");
        TLoweringContext::Frame saved = std::move(ctx.frame);
        ctx.frame = TLoweringContext::Frame{};
        ctx.frame.className = saved.className;
        ctx.frame.methodName = saved.methodName;
        ctx.frame.returnTypeName = "";
        ctx.frame.isStatic = saved.isStatic && !scan.usesSelf;
        ctx.frame.sourceFile = saved.sourceFile;
        ctx.frame.eventReceiverName = "__aster_cn_this";
        ctx.frame.eventReceiverType = saved.className;
        ctx.frame.locals["__aster_cn_this"] = saved.className;
        for (const auto& capture : scan.captures)
            ctx.frame.locals[capture.first] =
                capture.second.empty() ? "对象" : capture.second;
        embCarrySpills(ctx, saved);
        ctx.frame.locals[resultLocal] = resultClass;
        ctx.frame.httpResultLocal = resultLocal;
        ctx.frame.httpResultType = resultClass;
        unpackCaptures(fn, "__aster_cn_pack");
        auto body = lowerStmts(ctx, segments[0].stmts);
        for (auto& stmt : body) fn.body.push_back(std::move(stmt));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        ctx.frame = std::move(saved);
        ctx.functionNames.insert(callbackSymbol);
        ctx.result.functions.push_back(std::move(fn));
    }
    // Synthetic fill leaf (close fragment logic) placeholder.
    std::string leafSymbol =
        "__aster_cn_t_code_" + std::to_string(ctx.nextCode++);
    {
        std::string javaText =
            "try {\n"
            "#httpGetResult.bytes = #cls<" +
            method.owner +
            ">.httpRequest(#httpGetResult, #httpGetUrl, "
            "#httpGetCookie, #httpGetCharset, #httpGetMethod);\n"
            "#httpGetResult.text = new String(#httpGetResult.bytes, "
            "#httpGetCharset);\n"
            "} catch (Exception e) {\n"
            "#httpGetResult.resCode = -1;\n"
            "#httpGetResult.text = e.toString();\n"
            "}";
        ctx.binding("binding:code", method.owner, method.name,
                    javaText, pos);
        ++ctx.result.codeBlockCount;
        ctx.result.codeLeaves.push_back(
            {leafSymbol, method.owner, method.name, "code-block",
             pos.line,
             {{"httpGetResult", resultClass, false},
              {"httpGetUrl", "文本", false},
              {"httpGetCookie", "文本", false},
              {"httpGetCharset", "文本", false},
              {"httpGetMethod", "文本", false}},
             false, javaText});
        ensureExternal(ctx, leafSymbol, {}, Ty::Void, "code");
    }
    // Worker function: fill, then post the callback.
    std::string workerSymbol = "__aster_cn_t_net_worker_" +
                               std::to_string(ctx.nextSynthetic++);
    {
        Function fn = makeSynthetic(workerSymbol,
                                    ctx.frame.methodName + " 网络请求");
        TLoweringContext::Frame saved = std::move(ctx.frame);
        ctx.frame = TLoweringContext::Frame{};
        ctx.frame.className = saved.className;
        ctx.frame.methodName = saved.methodName;
        ctx.frame.returnTypeName = "";
        ctx.frame.isStatic = saved.isStatic && !scan.usesSelf;
        ctx.frame.sourceFile = saved.sourceFile;
        ctx.frame.locals["__aster_cn_this"] = saved.className;
        for (const auto& capture : scan.captures)
            ctx.frame.locals[capture.first] =
                capture.second.empty() ? "对象" : capture.second;
        ctx.frame.locals[resultLocal] = resultClass;
        ctx.frame.locals["httpGetResult"] = resultClass;
        ctx.frame.locals["httpGetUrl"] = "文本";
        ctx.frame.locals["httpGetCookie"] = "文本";
        ctx.frame.locals["httpGetCharset"] = "文本";
        ctx.frame.locals["httpGetMethod"] = "文本";
        unpackCaptures(fn, "__aster_cn_pack");
        fn.body.push_back(mkLetStmt(
            "httpGetResult", resolveTy(ctx, resultClass, pos),
            mkVar(resultLocal, pos), pos));
        const char* argNames[3] = {"httpGetUrl", "httpGetCookie",
                                   "httpGetCharset"};
        for (size_t i = 0; i < 3; ++i) {
            E bits = mkCallArgs(
                "__aster_cn_t_capture_get",
                {mkVar("__aster_cn_pack", pos),
                 mkNum(static_cast<uint64_t>(resultIndex + 1 + i),
                       pos)},
                pos);
            fn.body.push_back(mkLetStmt(
                argNames[i], Ty::string(),
                embFromBits(ctx, std::move(bits), "文本", pos),
                pos));
        }
        {
            E methodText = mkExpr(Expr::String, pos);
            methodText->name = internString(ctx, httpMethod);
            methodText->isStringValue = true;
            fn.body.push_back(mkLetStmt("httpGetMethod",
                                        Ty::string(),
                                        std::move(methodText), pos));
        }
        fn.body.push_back(
            mkExprStmt(mkCall(leafSymbol, pos), pos));
        ensureSubmitExternal(ctx, 2);
        E submit = mkCallArgs(
            "__aster_cn_t_submit_2",
            {mkCast(mkVar(callbackSymbol, pos), Ty::Ptr, pos),
             mkCast(mkVar("__aster_cn_this", pos), Ty::Ptr, pos),
             mkVar("__aster_cn_pack", pos),
             mkCast(mkNum(0, pos), Ty::Ptr, pos)},
            pos);
        fn.body.push_back(mkExprStmt(std::move(submit), pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        ctx.frame = std::move(saved);
        ctx.functionNames.insert(workerSymbol);
        ctx.result.functions.push_back(std::move(fn));
    }
    // Call site: create result, pack, submit worker (kind 0).
    std::vector<Stmt> out;
    std::string resultName = embTemp(ctx, "net_result");
    {
        TExprPtr create = makeTNode<TExpr>();
        create->kind = TExprKind::Create;
        create->pos = pos;
        create->type.name = resultClass;
        create->type.pos = pos;
        out.push_back(mkLetStmt(
            resultName, resolveTy(ctx, resultClass, pos),
            lowerExpr(ctx, create, resultClass), pos));
    }
    std::string pack = embTemp(ctx, "net_pack");
    out.push_back(mkLetStmt(
        pack, Ty::Ptr,
        mkCallArgs("__aster_cn_t_capture_pack",
                   {mkNum(static_cast<uint64_t>(packSize), pos)},
                   pos),
        pos));
    auto packSet = [&](size_t index, E value,
                       const std::string& typeName) {
        out.push_back(mkExprStmt(
            mkCallArgs("__aster_cn_t_capture_set",
                       {mkVar(pack, pos),
                        mkNum(static_cast<uint64_t>(index), pos),
                        embToBits(ctx, std::move(value), typeName,
                                  pos)},
                       pos),
            pos));
    };
    for (size_t i = 0; i < scan.captures.size(); ++i)
        packSet(i, mkVar(scan.captures[i].first, pos),
                scan.captures[i].second.empty()
                    ? "对象"
                    : scan.captures[i].second);
    packSet(resultIndex, mkVar(resultName, pos), resultClass);
    // Open arguments: 网址 required, Cookie defaults 空,
    // 编码 defaults "UTF-8" (library signature defaults).
    for (size_t i = 0; i < 3; ++i) {
        E value;
        if (i < openExpr->args.size() && !openExpr->args[i].isHole &&
            openExpr->args[i].expr) {
            value = lowerExpr(ctx, openExpr->args[i].expr, "文本");
        } else if (i == 1) {
            value = mkCast(mkNum(0, pos), Ty::string(), pos);
        } else if (i == 2) {
            value = mkExpr(Expr::String, pos);
            value->name = internString(ctx, "UTF-8");
            value->isStringValue = true;
        } else {
            fail(pos, "@嵌入式代码 network paired block " +
                          qualified +
                          " requires a 网址 argument");
        }
        packSet(resultIndex + 1 + i, std::move(value), "文本");
    }
    E selfValue = ctx.frame.isStatic
                      ? mkCast(mkNum(0, pos), Ty::Ptr, pos)
                      : mkCast(mkVar(selfVarName(ctx), pos),
                               Ty::Ptr, pos);
    ensureSubmitExternal(ctx, 0);
    E submit = mkCallArgs(
        "__aster_cn_t_submit_0",
        {mkCast(mkVar(workerSymbol, pos), Ty::Ptr, pos),
         std::move(selfValue), mkVar(pack, pos),
         mkCast(mkNum(0, pos), Ty::Ptr, pos)},
        pos);
    out.push_back(mkExprStmt(std::move(submit), pos));
    ++ctx.result.embeddedNetworkInline;
    return out;
}

// Variable-reference statement: the first argument is the
// caller's variable the Java fragment writes.
std::vector<Stmt> lowerVariableStatement(TLoweringContext& ctx,
                                         const TExprPtr& e,
                                         const EmbeddedCall& call) {
    const TEmbeddedMethod& method = *call.method;
    const std::string qualified = method.owner + "." + method.name;
    const std::string_view body = trimTextView(method.bodyText);
    auto argAt = [&](size_t i) -> TExprPtr {
        if (i >= e->args.size() || e->args[i].isHole)
            return nullptr;
        return e->args[i].expr;
    };
    if (body.rfind("try {", 0) == 0) {
        // 容错运行(#代码): run the argument statement, swallow.
        TExprPtr inner = argAt(0);
        if (!inner)
            fail(e->pos, "@嵌入式代码 " + qualified +
                             " requires a statement argument");
        TStmtPtr stmt = makeTNode<TStmt>();
        stmt->kind = TStmtKind::ExprStmt;
        stmt->pos = e->pos;
        stmt->expr = inner;
        EmbSegment segment;
        segment.stmts.push_back(stmt);
        segment.boundary = EmbKind::TryCloseEmpty;
        return lowerTrySequence(ctx, {segment}, e->pos);
    }
    TExprPtr target = argAt(0);
    if (!target || (target->kind != TExprKind::Name &&
                    target->kind != TExprKind::Field &&
                    target->kind != TExprKind::Index))
        fail(e->pos, "@嵌入式代码 variable-reference " + qualified +
                         " first argument must be a caller "
                         "variable (name, field or index)");
    if (method.owner == "控制台" && method.name == "读入" &&
        findMethod(ctx, "控制台", "读入", 0)) {
        // Linux 基本库 控制台.读入(欲赋值变量: 变体型): read one
        // line and parse it into the caller's variable by its
        // static type (the original std::cin >> shape, but
        // line-based like 读入(): 文本; deviation documented in
        // stdlib-t-linux/README.md). The library declares this
        // as an @嵌入式代码 variable-reference method so the
        // statement-only write-back enforcement above applies;
        // the fragment body is never spliced. Guarded on the
        // library's 读入() sibling so other 控制台 classes keep
        // the generic variable-reference lowering.
        std::string targetType =
            baseTypeName(typeOfExpr(ctx, target));
        auto nameExpr = [&](const std::string& name) {
            TExprPtr expr = makeTNode<TExpr>();
            expr->kind = TExprKind::Name;
            expr->pos = e->pos;
            expr->name = name;
            return expr;
        };
        auto callExpr = [&](const std::string& name,
                            std::vector<TExprPtr> args) {
            TExprPtr expr = makeTNode<TExpr>();
            expr->kind = TExprKind::Call;
            expr->pos = e->pos;
            expr->object = nameExpr(name);
            for (auto& arg : args) {
                TCallArg callArg;
                callArg.expr = std::move(arg);
                callArg.pos = e->pos;
                expr->args.push_back(std::move(callArg));
            }
            return expr;
        };
        auto castExpr = [&](TExprPtr value,
                            const std::string& typeName) {
            TExprPtr expr = makeTNode<TExpr>();
            expr->kind = TExprKind::Cast;
            expr->pos = e->pos;
            expr->object = std::move(value);
            expr->type.name = typeName;
            expr->type.pos = e->pos;
            return expr;
        };
        auto readLine = [&]() {
            return callExpr("Linux读行文本", {});
        };
        if (isStringTypeName(targetType))
            return lowerAssign(ctx, target, readLine(), e->pos);
        if (targetType == "长整数" || targetType == "整数") {
            TExprPtr value = callExpr("Linux文本到长整数",
                                      {readLine()});
            if (targetType == "整数")
                value = castExpr(std::move(value), "整数");
            return lowerAssign(ctx, target, std::move(value),
                               e->pos);
        }
        if (targetType == "小数" || targetType == "单精度小数") {
            if (!findMethod(ctx, "类型转换", "文本到小数", 1))
                fail(e->pos,
                     "控制台.读入 into a " + targetType +
                         " variable needs 类型转换.文本到小数 "
                         "(stdlib-t-linux/工具类.t) in the "
                         "program");
            // Read into a temp 文本 variable first: the prim
            // call's result does not carry the 文本 type sema
            // needs for the .t method argument, the declared
            // variable does.
            std::string temp = embTemp(ctx, "readline");
            TStmtPtr decl = makeTNode<TStmt>();
            decl->kind = TStmtKind::VarDecl;
            decl->pos = e->pos;
            decl->field.name = temp;
            decl->field.hasType = true;
            decl->field.type.name = "文本";
            decl->field.type.pos = e->pos;
            decl->field.hasInit = true;
            decl->field.init = readLine();
            decl->field.pos = e->pos;
            TExprPtr callee = makeTNode<TExpr>();
            callee->kind = TExprKind::Field;
            callee->pos = e->pos;
            callee->name = "文本到小数";
            callee->object = nameExpr("类型转换");
            TExprPtr value = makeTNode<TExpr>();
            value->kind = TExprKind::Call;
            value->pos = e->pos;
            value->object = std::move(callee);
            TCallArg callArg;
            callArg.expr = nameExpr(temp);
            callArg.pos = e->pos;
            value->args.push_back(std::move(callArg));
            if (targetType == "单精度小数")
                value = castExpr(std::move(value), "单精度小数");
            TExprPtr assign = makeTNode<TExpr>();
            assign->kind = TExprKind::Assign;
            assign->pos = e->pos;
            assign->object = target;
            assign->rhs = std::move(value);
            TStmtPtr stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::ExprStmt;
            stmt->pos = e->pos;
            stmt->expr = std::move(assign);
            return lowerStmts(ctx, {decl, stmt});
        }
        if (targetType == "字符") {
            TExprPtr zero = makeTNode<TExpr>();
            zero->kind = TExprKind::Literal;
            zero->pos = e->pos;
            zero->literalKind = TLiteralKind::Int;
            zero->literalText = "0";
            zero->literalValue = "0";
            TExprPtr value = castExpr(
                callExpr("Linux文本取字节",
                         {readLine(), std::move(zero)}),
                "字符");
            return lowerAssign(ctx, target, std::move(value),
                               e->pos);
        }
        if (targetType == "逻辑型") {
            // Read once into a temp, then compare: 真/true/True/1
            // is 真, anything else (including 假/false/0 and an
            // empty line) is 假.
            std::string temp = embTemp(ctx, "readline");
            TStmtPtr decl = makeTNode<TStmt>();
            decl->kind = TStmtKind::VarDecl;
            decl->pos = e->pos;
            decl->field.name = temp;
            decl->field.hasType = true;
            decl->field.type.name = "文本";
            decl->field.type.pos = e->pos;
            decl->field.hasInit = true;
            decl->field.init = readLine();
            decl->field.pos = e->pos;
            TExprPtr cond;
            for (const char* truth : {"真", "true", "True", "1"}) {
                TExprPtr literal = makeTNode<TExpr>();
                literal->kind = TExprKind::Literal;
                literal->pos = e->pos;
                literal->literalKind = TLiteralKind::String;
                literal->literalText = truth;
                literal->literalValue = truth;
                TExprPtr eq = makeTNode<TExpr>();
                eq->kind = TExprKind::Binary;
                eq->pos = e->pos;
                eq->op = "==";
                eq->object = nameExpr(temp);
                eq->rhs = std::move(literal);
                if (!cond) {
                    cond = std::move(eq);
                } else {
                    TExprPtr either = makeTNode<TExpr>();
                    either->kind = TExprKind::Binary;
                    either->pos = e->pos;
                    either->op = "或";
                    either->object = std::move(cond);
                    either->rhs = std::move(eq);
                    cond = std::move(either);
                }
            }
            TExprPtr assign = makeTNode<TExpr>();
            assign->kind = TExprKind::Assign;
            assign->pos = e->pos;
            assign->object = target;
            assign->rhs = std::move(cond);
            TStmtPtr stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::ExprStmt;
            stmt->pos = e->pos;
            stmt->expr = std::move(assign);
            return lowerStmts(ctx, {decl, stmt});
        }
        fail(e->pos,
             "控制台.读入 target type '" +
                 (targetType.empty() ? std::string("?")
                                     : targetType) +
                 "' is not supported (文本/整数/长整数/小数/"
                 "单精度小数/逻辑型/字符; dispatch is by the "
                 "variable's static type)");
    }
    if (body.find('?') != std::string::npos &&
        body.find(':') != std::string::npos) {
        // #目标 = #条件 ? #为真 : #为假
        TExprPtr cond = argAt(1), whenTrue = argAt(2),
                 whenFalse = argAt(3);
        if (!cond || !whenTrue || !whenFalse)
            fail(e->pos, "@嵌入式代码 " + qualified +
                             " requires target, condition and "
                             "both branch values");
        TStmtPtr ifStmt = makeTNode<TStmt>();
        ifStmt->kind = TStmtKind::If;
        ifStmt->pos = e->pos;
        ifStmt->cond = cond;
        auto assignStmt = [&](const TExprPtr& value) {
            TExprPtr assign = makeTNode<TExpr>();
            assign->kind = TExprKind::Assign;
            assign->pos = e->pos;
            assign->object = target;
            assign->rhs = value;
            TStmtPtr stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::ExprStmt;
            stmt->pos = e->pos;
            stmt->expr = assign;
            return stmt;
        };
        ifStmt->thenStmts.push_back(assignStmt(whenTrue));
        ifStmt->hasElse = true;
        ifStmt->elseStmts.push_back(assignStmt(whenFalse));
        return lowerStmts(ctx, {ifStmt});
    }
    // Compound assignment (#a += #b) or plain (#a = #b). The
    // operator is the one before the first '=' that is not '=='.
    std::string op;
    for (size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '=') continue;
        if (i + 1 < body.size() && body[i + 1] == '=') continue;
        if (i > 0 && (body[i - 1] == '+' || body[i - 1] == '-' ||
                      body[i - 1] == '*' || body[i - 1] == '/'))
            op = std::string(1, body[i - 1]);
        break;
    }
    TExprPtr value = argAt(1);
    if (!value) {
        // 自增/自减/自乘/自除 default step 1.
        value = makeTNode<TExpr>();
        value->kind = TExprKind::Literal;
        value->pos = e->pos;
        value->literalKind = TLiteralKind::Int;
        value->literalText = "1";
        value->literalValue = "1";
    }
    if (op.empty()) return lowerAssign(ctx, target, value, e->pos);
    TExprPtr binary = makeTNode<TExpr>();
    binary->kind = TExprKind::Binary;
    binary->pos = e->pos;
    binary->op = op;
    binary->object = target;
    binary->rhs = value;
    return lowerAssign(ctx, target, binary, e->pos);
}

// Split @code try/catch fragments spliced around .t statements
// (反射操作 family): `try { <java>` ... .t stmts ...
// `<java> } catch (Exception e) { <java> }`. Same transform as
// the embedded paired block; the Java prefix/suffix/catch text
// becomes synthetic code statements.
TStmtPtr embCodeStmt(const std::string& java, const TNodePos& pos) {
    TStmtPtr stmt = makeTNode<TStmt>();
    stmt->kind = TStmtKind::CodeBlock;
    stmt->pos = pos;
    stmt->javaRawText = java;
    return stmt;
}
bool tryLowerCodeFragmentTry(TLoweringContext& ctx,
                             const std::vector<TStmtPtr>& stmts,
                             size_t index,
                             std::vector<Stmt>& out,
                             size_t& consumed) {
    const TStmtPtr& first = stmts[index];
    if (!first || (first->kind != TStmtKind::CodeStmt &&
                   first->kind != TStmtKind::CodeBlock))
        return false;
    std::string open = trimText(first->javaRawText);
    if (open.rfind("try {", 0) != 0 &&
        open.rfind("try{", 0) != 0)
        return false;
    // A complete try/catch inside one @code block is an
    // ordinary leaf, not a split fragment.
    if (open.find("} catch") != std::string::npos ||
        open.find("} finally") != std::string::npos)
        return false;
    size_t brace = open.find('{');
    std::string prefix = trimText(open.substr(brace + 1));
    EmbSegment trySegment;
    if (!prefix.empty())
        trySegment.stmts.push_back(
            embCodeStmt(prefix, first->pos));
    int depth = 0;
    for (size_t j = index + 1; j < stmts.size(); ++j) {
        const TStmtPtr& stmt = stmts[j];
        std::string text;
        if (stmt && (stmt->kind == TStmtKind::CodeStmt ||
                     stmt->kind == TStmtKind::CodeBlock))
            text = trimText(stmt->javaRawText);
        bool isOpen = text.rfind("try {", 0) == 0 ||
                      text.rfind("try{", 0) == 0;
        size_t catchAt = text.find("} catch");
        size_t finallyAt = text.find("} finally");
        if (depth == 0 &&
            (catchAt != std::string::npos ||
             finallyAt != std::string::npos)) {
            size_t at = catchAt != std::string::npos
                            ? catchAt
                            : finallyAt;
            std::string suffix = trimText(text.substr(0, at));
            if (!suffix.empty())
                trySegment.stmts.push_back(
                    embCodeStmt(suffix, stmt->pos));
            std::string rest = text.substr(at);
            size_t openBrace = rest.find('{');
            std::string body = openBrace == std::string::npos
                                   ? ""
                                   : trimText(rest.substr(
                                         openBrace + 1));
            if (!body.empty() && body.back() == '}')
                body = trimText(body.substr(0, body.size() - 1));
            bool isCatch = catchAt != std::string::npos;
            std::vector<EmbSegment> segments;
            if (body.empty()) {
                trySegment.boundary = EmbKind::TryCloseEmpty;
                segments.push_back(std::move(trySegment));
            } else {
                trySegment.boundary = isCatch
                                          ? EmbKind::TryCatch
                                          : EmbKind::TryFinally;
                segments.push_back(std::move(trySegment));
                EmbSegment tail;
                tail.stmts.push_back(
                    embCodeStmt(body, stmt->pos));
                tail.boundary = EmbKind::CloseBrace;
                segments.push_back(std::move(tail));
            }
            consumed = j - index + 1;
            for (auto& lowered : lowerTrySequence(
                     ctx, std::move(segments), first->pos))
                out.push_back(std::move(lowered));
            return true;
        }
        if (isOpen) ++depth;
        else if (depth > 0 &&
                 (catchAt != std::string::npos ||
                  finallyAt != std::string::npos))
            --depth;
        trySegment.stmts.push_back(stmt);
    }
    fail(first->pos,
         "split @code try fragment has no matching catch/finally "
         "fragment in the same statement list");
}

bool tryLowerEmbeddedSequence(TLoweringContext& ctx,
                              const std::vector<TStmtPtr>& stmts,
                              size_t index, std::vector<Stmt>& out,
                              size_t& consumed) {
    if (tryLowerCodeFragmentTry(ctx, stmts, index, out, consumed))
        return true;
    EmbeddedCall call;
    EmbKind kind = EmbKind::Other;
    if (!embStmtCall(ctx, stmts[index], call, kind)) return false;
    const TEmbeddedMethod& method = *call.method;
    const TExprPtr& e = stmts[index]->expr;
    const TNodePos pos = stmts[index]->pos;
    if (ctx.frame.async)
        fail(pos, "@嵌入式代码 " + method.owner + "." + method.name +
                      " inside an @异步方法 is not supported by "
                      "the R6 state machine");
    switch (kind) {
    case EmbKind::Variable:
        consumed = 1;
        for (auto& stmt : lowerVariableStatement(ctx, e, call))
            out.push_back(std::move(stmt));
        return true;
    case EmbKind::Caller:
    case EmbKind::TypeSplice:
        consumed = 1;
        out.push_back(mkExprStmt(
            lowerEmbeddedExpr(ctx, e, call, ""), pos));
        return true;
    case EmbKind::ThreadWait: {
        consumed = 1;
        if (ctx.frame.threadHandles.empty())
            fail(pos, "@嵌入式代码 " + method.owner + "." +
                          method.name +
                          " has no preceding 提交到新线程运行 "
                          "in this method to join");
        ensureEmbeddedExternals(ctx, pos);
        std::string handle = ctx.frame.threadHandles.back();
        ctx.frame.threadHandles.pop_back();
        out.push_back(mkExprStmt(
            mkCallArgs("__aster_cn_t_join_thread",
                       {mkVar(handle, pos)}, pos),
            pos));
        return true;
    }
    case EmbKind::TryOpen:
    case EmbKind::SyncOpen:
    case EmbKind::SubmitOpen:
    case EmbKind::SubmitOpenNetwork: {
        std::vector<EmbSegment> segments;
        consumed = parseEmbeddedSequence(ctx, stmts, index, kind,
                                         method, segments);
        std::vector<Stmt> lowered;
        if (kind == EmbKind::TryOpen)
            lowered = lowerTrySequence(ctx, std::move(segments),
                                       pos);
        else if (kind == EmbKind::SyncOpen)
            lowered = lowerSyncSequence(ctx, e, call,
                                        std::move(segments), pos);
        else if (kind == EmbKind::SubmitOpenNetwork)
            lowered = lowerNetworkSequence(ctx, e, call,
                                           std::move(segments),
                                           pos);
        else
            lowered = lowerSubmitSequence(ctx, e, call,
                                          std::move(segments),
                                          pos);
        for (auto& stmt : lowered) out.push_back(std::move(stmt));
        return true;
    }
    default:
        fail(pos, "@嵌入式代码 paired-block " + method.owner + "." +
                      method.name +
                      " appears without its open call in the "
                      "same statement list");
    }
}

std::vector<Stmt> lowerStmts(TLoweringContext& ctx,
                             const std::vector<TStmtPtr>& stmts) {
    std::vector<Stmt> out;
    // Output is at least one classic Stmt per .t statement
    // typically; reserve avoids fat-Stmt growth moves (energy5).
    // +1 (energy7): the caller appends the fallthrough
    // return, which at exact capacity realloc-copied the
    // whole fat-Stmt body per method.
    out.reserve(stmts.size() + 1);
    for (size_t i = 0; i < stmts.size();) {
        if (!stmts[i]) { ++i; continue; }
        size_t consumed = 0;
        if (tryLowerEmbeddedSequence(ctx, stmts, i, out, consumed)) {
            i += consumed ? consumed : 1;
            continue;
        }
        auto lowered = lowerStmt(ctx, stmts[i]);
        for (auto& s : lowered) out.push_back(std::move(s));
        ++i;
    }
    return out;
}

} // namespace

namespace {

// ---------------------------------------------------------------------------
// Registration: class/member signatures before any body lowers, so
// cross-class calls resolve regardless of declaration order.
// ---------------------------------------------------------------------------

std::string methodSymbol(const std::string& ownerHex,
                         const TMethodDecl& decl) {
    std::string part = decl.isOperator ? opSuffix(decl.name)
                                       : hexPart(decl.name);
    std::string out = "__aster_cn_method_";
    out += ownerHex;
    out += '_';
    out += part;
    return out;
}

void registerClass(TLoweringContext& ctx, const TClassDecl& cls,
                   const std::string& registryName,
                   const std::map<std::string, std::string>& subst,
                   bool isTemplate) {
    if (ctx.classes.count(registryName)) return;
    if (!cls.sourceFile.empty()) ctx.currentFile = cls.sourceFile;
    if (annSkipsDecl(cls.annotations)) {
        ctx.note("class '" + cls.name + "' skipped by @编译条件");
        return;
    }
    checkAnnotations(ctx, cls.annotations, registryName, "");
    TClassInfo info;
    info.name = registryName;
    info.decl = &cls;
    info.isGenericTemplate = isTemplate;
    info.genericSubst = subst;
    info.isProxy = hasAnn(cls.annotations, "指代类");
    if (info.isProxy)
        info.proxyTarget = annArgText(*findAnn(cls.annotations, "指代类"));
    if (const TAnnotation* valueType = findAnn(cls.annotations, "常量类型"))
        info.valueTypeName = annArgText(*valueType);
    info.globalClass = hasAnn(cls.annotations, "全局类");
    info.noCreate = hasAnn(cls.annotations, "禁止创建对象");
    info.noInherit = hasAnn(cls.annotations, "禁止继承");
    if (cls.hasBase) {
        std::string base = renderTypeName(cls.base);
        // Substitute generic parameters in the base name.
        base = substType(subst, std::move(base));
        auto baseIt = ctx.classes.find(baseTypeNameView(base));
        Ty builtin;
        if (baseIt != ctx.classes.end()) {
            if (baseIt->second.noInherit)
                fail(cls.pos, "class '" + registryName +
                                  "' inherits @禁止继承 class '" + base +
                                  "'");
            // A generic base keeps its instantiation registry name
            // (`集合<文本>`); the instantiation is materialised
            // before bodies lower (lowerClassInternal).
            info.baseName = base;
        } else if (ctx.programClassNames.count(baseTypeNameView(base))) {
            // P6: base class defined later in the program (another
            // file, or later in this file). It registers before any
            // body is lowered, so the reference truly resolves.
            info.baseName = base;
        } else if (isBuiltinScalar(baseTypeNameView(base), builtin)) {
            ctx.note("class '" + registryName + "' base '" + base +
                     "' is a builtin type; no fields inherited");
        } else {
            ctx.unresolved(cls.pos, "base class '" + base + "' of '" +
                                        registryName + "'");
        }
    }
    // Insert before member registration so self-references
    // resolve. Move, not copy (energy4): the old form copied
    // the whole TClassInfo (subst map included) into the
    // registry, then probed again for the reference.
    auto inserted = ctx.classes.emplace_hint(
        ctx.classes.end(), std::string(registryName),
        std::move(info));
    ctx.classOrder.push_back(registryName);
    segNoteNewClass(ctx, registryName, cls.name, subst);
    TClassInfo& self = inserted->second;
    // Mangled owner name, computed once per class instead of
    // per member symbol (energy4).
    const std::string ownerHex = hexPart(registryName);
    if (!self.isProxy && self.valueTypeName.empty() && !isTemplate) {
        self.sid = static_cast<int>(g_structs.size());
        StructDef placeholder;
        placeholder.name = registryName;
        placeholder.size = 1;
        placeholder.align = 1;
        g_structs.push_back(placeholder);
        segNoteStructWrite(ctx, self.sid, placeholder);
        g_structIndex[registryName] = self.sid;
        segNoteStructIndex(ctx, registryName, self.sid);
    }
    auto substName = [&](std::string&& typeName) {
        return substType(subst, std::move(typeName));
    };
    for (const auto& member : cls.members) {
        switch (member.kind) {
        case TMemberKind::Field: {
            const TFieldDecl& field = member.field;
            if (annSkipsDecl(field.annotations)) continue;
            checkAnnotations(ctx, field.annotations, registryName,
                             field.name, nullptr,
                             fieldInitTextOf(field));
            TFieldInfo fieldInfo;
            fieldInfo.decl = &field;
            fieldInfo.owner = registryName;
            fieldInfo.isStatic = hasAnn(field.annotations, "静态");
            fieldInfo.isConst = field.isConst;
            fieldInfo.hidden = hasAnn(field.annotations, "隐藏");
            fieldInfo.typeName = field.hasType
                                     ? substName(renderTypeName(field.type))
                                     : (field.hasInit
                                            ? std::string("")
                                            : std::string("整数"));
            if (fieldInfo.isStatic) {
                fieldInfo.globalName = "__aster_cn_static_field_";
                fieldInfo.globalName += ownerHex;
                fieldInfo.globalName += '_';
                fieldInfo.globalName += hexPart(field.name);
            }
            const bool fieldStatic = fieldInfo.isStatic;
            self.fields.insert_or_assign(field.name,
                                         std::move(fieldInfo));
            if (self.globalClass && fieldStatic)
                ctx.globalMembers[field.name].push_back(registryName);
            break;
        }
        case TMemberKind::Method: {
            const TMethodDecl& method = member.method;
            if (annSkipsDecl(method.annotations)) continue;
            TEmbeddedInfo embedded = embeddedInfoOf(method);
            checkAnnotations(ctx, method.annotations, registryName,
                             method.name, &embedded);
            if (hasAnn(method.annotations, "布局属性"))
                ctx.binding("layout-property", registryName, method.name,
                            "", method.pos);
            const bool propRead = hasAnn(method.annotations, "属性读");
            const bool propWrite = hasAnn(method.annotations, "属性写");
            if (propRead || propWrite) {
                TPropInfo prop;
                prop.owner = registryName;
                prop.name = method.name;
                prop.isRead = propRead;
                prop.symbol = "__aster_cn_method_";
                prop.symbol += ownerHex;
                prop.symbol += propRead ? "_get_" : "_set_";
                prop.symbol += hexPart(method.name);
                prop.typeName = propRead
                                    ? substName(renderTypeName(
                                          method.returnType))
                                    : (method.params.empty()
                                           ? std::string("")
                                           : substName(renderTypeName(
                                                 method.params[0].type)));
                prop.methodDecl = &method;
                self.props.insert_or_assign(
                    method.name + (propRead ? "/r" : "/w"),
                    std::move(prop));
                break;
            }
            TMethodInfo methodInfo;
            methodInfo.decl = &method;
            methodInfo.owner = registryName;
            methodInfo.isStatic = hasAnn(method.annotations, "静态");
            methodInfo.isOperator = method.isOperator;
            methodInfo.op = method.isOperator ? method.name : "";
            methodInfo.isVirtual = hasAnn(method.annotations, "虚拟方法") ||
                                   hasAnn(method.annotations, "虚拟事件");
            methodInfo.hidden = hasAnn(method.annotations, "隐藏");
            methodInfo.async = hasAnn(method.annotations, "异步方法");
            methodInfo.symbol = methodSymbol(ownerHex, method);
            // Overloads share a name: suffix later ones by arity so
            // symbols stay unique (call lookup picks the MethodInfo).
            // One probe (energy4): count + operator[] + operator[]
            // tree-walked the same key three times per method.
            auto methodSlot = self.methods.try_emplace(method.name);
            if (!methodSlot.second && !methodSlot.first->second.empty())
                methodInfo.symbol +=
                    "_" + std::to_string(method.params.size());
            methodInfo.returnTypeName =
                method.hasReturnType
                    ? substName(renderTypeName(method.returnType))
                    : "";
            if (!method.params.empty())
                methodInfo.paramTypeNames.reserve(
                    method.params.size());
            for (const auto& param : method.params)
                methodInfo.paramTypeNames.push_back(
                    substName(paramTypeNameOf(ctx, param)));
            if (method.isOperator) {
                if (method.name == "=") {
                    if (!methodInfo.isStatic)
                        fail(method.pos,
                             "= operator overload must be @静态 "
                             "(T-OPERATOR-SPEC.md §3.1)");
                    if (baseTypeNameView(methodInfo.returnTypeName) !=
                        baseTypeNameView(registryName))
                        ctx.note("= operator in '" + registryName +
                                 "' returns '" +
                                 methodInfo.returnTypeName +
                                 "', not the class itself (OP-3)");
                }
                if (method.name == "[]" && method.params.size() != 1)
                    fail(method.pos, "[] overload must take one parameter");
                if (method.name == "[]=" && method.params.size() != 2)
                    fail(method.pos, "[]= overload must take two parameters");
            }
            const bool methodStatic = methodInfo.isStatic;
            methodSlot.first->second.push_back(std::move(methodInfo));
            if (self.globalClass && methodStatic)
                ctx.globalMembers[method.name].push_back(registryName);
            break;
        }
        case TMemberKind::Property: {
            const TPropertyDecl& property = member.property;
            if (annSkipsDecl(property.annotations)) continue;
            TEmbeddedInfo embedded = embeddedInfoOf(property);
            checkAnnotations(ctx, property.annotations, registryName,
                             property.name, &embedded);
            if (property.kind == TPropertyKind::Read &&
                !property.params.empty())
                fail(property.pos, "属性读 must take no parameters (T-07)");
            if (property.kind == TPropertyKind::Write &&
                property.params.size() != 1)
                fail(property.pos, "属性写 must take one parameter (T-07)");
            TPropInfo prop;
            prop.owner = registryName;
            prop.name = property.name;
            prop.isRead = property.kind == TPropertyKind::Read;
            prop.symbol = "__aster_cn_method_";
            prop.symbol += ownerHex;
            prop.symbol += prop.isRead ? "_get_" : "_set_";
            prop.symbol += hexPart(property.name);
            prop.typeName =
                prop.isRead
                    ? substName(renderTypeName(property.returnType))
                    : substName(renderTypeName(property.params[0].type));
            prop.decl = &property;
            self.props.insert_or_assign(
                property.name + (prop.isRead ? "/r" : "/w"),
                std::move(prop));
            break;
        }
        case TMemberKind::EventDecl:
            checkAnnotations(ctx, member.eventDecl.annotations, registryName,
                             member.eventDecl.name);
            tLowerEventDeclaration(ctx, cls, member.eventDecl);
            break;
        case TMemberKind::EventBlock: {
            checkAnnotations(ctx, member.eventBlock.annotations,
                             registryName, member.eventBlock.eventName);
            std::string symbol = "__aster_cn_method_";
            symbol += ownerHex;
            symbol += "_event_";
            symbol += hexPart(member.eventBlock.eventName);
            if (ctx.functionNames.count(symbol))
                symbol += "_" +
                          std::to_string(ctx.pendingEventBlocks[registryName]
                                             .size());
            ctx.eventBlockSymbols[&member.eventBlock] = symbol;
            ctx.pendingEventBlocks[registryName].push_back(
                &member.eventBlock);
            self.eventHandlers.push_back(
                {renderExprText(member.eventBlock.target),
                 member.eventBlock.eventName, symbol});
            ctx.result.eventHandlers.push_back(
                {registryName, member.eventBlock.eventName, symbol});
            break;
        }
        case TMemberKind::CodeBlock: {
            checkAnnotations(ctx, member.annotations, registryName, "");
            ctx.binding("binding:code", registryName, member.javaMarker,
                        member.javaRawText, member.pos);
            ++ctx.result.codeBlockCount;
            // P6 third segment: member fragments enter the class
            // model (fields/methods) + binding:code-member records.
            for (const TJStmtPtr& java : member.javaStmts)
                if (java && java->kind == TJStmtKind::Member)
                    injectCodeMember(ctx, &self, registryName,
                                     java->member);
            break;
        }
        }
    }
    // AN-2: statement-block openers still open at class end are
    // alternative openers sharing a later close (GET/POST异步请求
    // -> 结束网络请求) or genuinely unpaired; note them, never
    // force-pair or drop (P7 pairing).
    if (auto openPairs = ctx.embeddedOpenPairs.find(registryName);
        openPairs != ctx.embeddedOpenPairs.end())
    for (const std::string& pair : openPairs->second)
        ctx.note("AN-2 @嵌入式代码 pair " + pair + " in '" +
                 registryName +
                 "' remains open at class end (alternative opener "
                 "or unpaired; registered, P7 pairing)");
    // AN-6: @属性需求 targets must name a property writer taking a
    // 逻辑型 parameter, when the target is visible in this program.
    for (const auto& member : cls.members) {
        const std::vector<TAnnotation>* anns = nullptr;
        if (member.kind == TMemberKind::Method)
            anns = &member.method.annotations;
        else if (member.kind == TMemberKind::EventDecl)
            anns = &member.eventDecl.annotations;
        if (!anns) continue;
        if (const TAnnotation* req = findAnn(*anns, "属性需求")) {
            std::string target = annArgText(*req);
            const TPropInfo* prop = findProp(ctx, registryName, target, false);
            if (!prop)
                ctx.note("@属性需求(" + target + ") in '" + registryName +
                         "' has no visible property writer (AN-6)");
            else if (baseTypeNameView(prop->typeName) != "逻辑型")
                fail(req->pos, "@属性需求(" + target +
                                   ") writer must take 逻辑型 (AN-6)");
        }
    }
}

std::string registryNameOf(TLoweringContext& ctx, const TClassDecl& cls) {
    for (const auto& name : ctx.classOrder) {
        auto it = ctx.classes.find(name);
        if (it != ctx.classes.end() && it->second.decl == &cls &&
            !it->second.isGenericTemplate)
            return name;
    }
    for (const auto& name : ctx.classOrder) {
        auto it = ctx.classes.find(name);
        if (it != ctx.classes.end() && it->second.decl == &cls) return name;
    }
    return cls.name;
}

// ---------------------------------------------------------------------------
// Method / property / event bodies
// ---------------------------------------------------------------------------

Function makeFunction(TLoweringContext& ctx, const std::string& symbol,
                      const std::string& sourceName,
                      const std::string& ownerClass, bool isStatic,
                      const std::vector<std::pair<std::string, std::string>>&
                          params,
                      const std::string& returnTypeName,
                      const TNodePos& pos) {
    Function fn;
    fn.name = symbol;
    fn.sourceName = sourceName;
    fn.line = pos.line;
    fn.col = pos.column;
    fn.sourceFile = !ctx.currentFile.empty()
                        ? ctx.currentFile
                        : (ctx.program ? ctx.program->sourceFile : "");
    fn.retType = returnTypeName.empty()
                     ? Ty::Void
                     : resolveTy(ctx, returnTypeName, pos);
    fn.returnPtr = fn.retType.k == Ty::Ptr;
    fn.returnBool = fn.retType == Ty::Bool;
    if (!isStatic) {
        auto owner = ctx.classes.find(ownerClass);
        Ty scalar;
        Ty receiver = (owner != ctx.classes.end() && owner->second.sid >= 0)
                          ? Ty::ptrTo(owner->second.sid)
                          : (owner != ctx.classes.end() &&
                                     owner->second.sid < 0 &&
                                     scalarReceiverTy(
                                         baseTypeNameView(ownerClass),
                                         scalar)
                                 ? scalar
                                 : Ty::Ptr);
        addParam(fn, "__aster_cn_this", receiver);
    }
    for (const auto& param : params)
        addParam(fn, param.first, resolveTy(ctx, param.second, pos));
    return fn;
}

void appendFallthroughReturn(TLoweringContext& ctx, Function& fn,
                             const std::string& returnTypeName,
                             const TNodePos& pos) {
    Stmt ret = mkStmt(Stmt::Return, pos);
    if (!returnTypeName.empty())
        ret.expr = defaultValue(ctx, returnTypeName, pos);
    fn.body.push_back(std::move(ret));
}

void ensureArena(TLoweringContext& ctx, const TNodePos& pos);
// P5 R6: @异步方法 state-machine transform (S-11-1 resolved as (a)
// lowering-time transform against the R6 runtime).
//
// Each async method lowers to two functions:
//   starter (the method symbol): allocates the frame, stores this +
//     parameters into frame slots, creates the task
//     (td_task_new / td_task_new_dedicated), hot-runs segment 0 by
//     calling the entry, td_task_finish, returns the task pointer.
//   entry (<symbol>_async_entry): frame -> void. Hoisted locals are
//     loaded from the frame, then a dispatch loop runs segments by
//     __state. A segment ends by setting the next state, returning
//     (suspend, after spilling locals), or completing/failing the
//     task and returning.
// Frame layout: the D-58 prefix (+0 await-result slot used by
// td_rt_await_suspend, __state +8, __task +16, __err_code +24,
// __err_msg +32, __cancelled +40, __home_sched +44, __result +48),
// then the awaited-task slot at +56 (the resume segment re-runs
// td_rt_await_suspend on it to collect the result / propagate
// failure, since terminal transition only resumes waiters), then
// one 8-byte slot per hoisted local from +64. Locals spill on
// suspend and reload on entry; within one entry invocation they are
// ordinary stack locals, so segment code is the ordinary lowering.
//
// Supported control flow across 等待: sequences, 如果/假如/否则,
// 循环(条件), 循环(变量, 起, 终[, 步]), 退出循环/跳过循环, 返回,
// 失败. 等待 positions: statement, variable initializer, assignment
// right-hand side. Explicitly rejected (error, never silent
// degradation): 等待 nested in an expression or in a condition,
// 循环(集合 -> 项)/假如 with 等待/返回/局部变量 inside, array
// locals, duplicate local names with different types, @code blocks
// containing 等待 (impossible syntactically), async property
// accessors / event blocks (only methods), single-expression and
// placeholder async bodies.
// ---------------------------------------------------------------------------

bool exprContainsAwait(const TExprPtr& e) {
    if (!e) return false;
    if (e->kind == TExprKind::Await) return true;
    if (exprContainsAwait(e->object) || exprContainsAwait(e->rhs) ||
        exprContainsAwait(e->index))
        return true;
    for (const auto& arg : e->args)
        if (!arg.isHole && exprContainsAwait(arg.expr)) return true;
    for (const auto& elem : e->elements)
        if (exprContainsAwait(elem)) return true;
    return false;
}
bool stmtContainsAwait(const TStmt& stmt) {
    if (exprContainsAwait(stmt.expr) || exprContainsAwait(stmt.cond) ||
        exprContainsAwait(stmt.matchValue))
        return true;
    if (stmt.field.hasInit && exprContainsAwait(stmt.field.init))
        return true;
    if (exprContainsAwait(stmt.loop.cond) ||
        exprContainsAwait(stmt.loop.start) ||
        exprContainsAwait(stmt.loop.end) ||
        exprContainsAwait(stmt.loop.step) ||
        exprContainsAwait(stmt.loop.iterable))
        return true;
    for (const auto& s : stmt.thenStmts)
        if (s && stmtContainsAwait(*s)) return true;
    for (const auto& s : stmt.elseStmts)
        if (s && stmtContainsAwait(*s)) return true;
    for (const auto& s : stmt.body)
        if (s && stmtContainsAwait(*s)) return true;
    for (const auto& branch : stmt.elseIfs) {
        if (exprContainsAwait(branch.cond)) return true;
        for (const auto& s : branch.stmts)
            if (s && stmtContainsAwait(*s)) return true;
    }
    for (const auto& matchCase : stmt.cases) {
        for (const auto& m : matchCase.matches)
            if (exprContainsAwait(m)) return true;
        for (const auto& s : matchCase.stmts)
            if (s && stmtContainsAwait(*s)) return true;
    }
    return false;
}
// A plain segment (假如 / 循环(集合->项) / @code / event block) runs
// through the ordinary lowering inside one segment; anything that
// must interact with the state machine inside it is rejected.
bool stmtHasStateMachineConstruct(const TStmt& stmt) {
    if (stmtContainsAwait(stmt)) return true;
    if (stmt.kind == TStmtKind::Return ||
        stmt.kind == TStmtKind::VarDecl ||
        stmt.kind == TStmtKind::BreakLoop ||
        stmt.kind == TStmtKind::ContinueLoop)
        return true;
    if (stmt.expr && (stmt.expr->kind == TExprKind::Return ||
                      stmt.expr->kind == TExprKind::BreakLoop ||
                      stmt.expr->kind == TExprKind::ContinueLoop))
        return true;
    for (const auto& s : stmt.thenStmts)
        if (s && stmtHasStateMachineConstruct(*s)) return true;
    for (const auto& s : stmt.elseStmts)
        if (s && stmtHasStateMachineConstruct(*s)) return true;
    for (const auto& s : stmt.body)
        if (s && stmtHasStateMachineConstruct(*s)) return true;
    for (const auto& branch : stmt.elseIfs)
        for (const auto& s : branch.stmts)
            if (s && stmtHasStateMachineConstruct(*s)) return true;
    for (const auto& matchCase : stmt.cases)
        for (const auto& s : matchCase.stmts)
            if (s && stmtHasStateMachineConstruct(*s)) return true;
    return false;
}

struct AsyncLocal {
    std::string name;
    std::string typeName;
    int64_t slotOffset = 0;
};

struct AsyncTransform {
    TLoweringContext& ctx;
    const TClassInfo& cls;
    const TMethodInfo& method;
    std::string resultType; // "" = 空
    std::vector<AsyncLocal> locals;
    std::vector<std::vector<Stmt>> segments;
    std::vector<std::pair<int, int>> loopStack; // (break, continue)
    int nextAwaitTemp = 0;

    AsyncTransform(TLoweringContext& c, const TClassInfo& cl,
                   const TMethodInfo& m)
        : ctx(c), cls(cl), method(m), resultType(m.returnTypeName) {}

    int newSegment() {
        segments.emplace_back();
        return static_cast<int>(segments.size()) - 1;
    }
    void ensureRuntime() {
        ensureExternal(ctx, "td_alloc", {Ty::I64}, Ty::Ptr, "td_alloc");
        ensureExternal(ctx, "memset", {Ty::Ptr, Ty::I32, Ty::I64},
                       Ty::Ptr, "memset");
        ensureExternal(ctx, "td_task_new", {Ty::Ptr, Ty::Ptr}, Ty::Ptr,
                       "td_task_new");
        ensureExternal(ctx, "td_task_new_dedicated", {Ty::Ptr, Ty::Ptr},
                       Ty::Ptr, "td_task_new_dedicated");
        ensureExternal(ctx, "td_task_new_await", {Ty::Ptr, Ty::Ptr},
                       Ty::Ptr, "td_task_new_await");
        ensureExternal(ctx, "td_jni_delete_global_ref_current", {Ty::Ptr},
                       Ty::Void, "td_jni_delete_global_ref_current");
        ensureExternal(ctx, "free", {Ty::Ptr}, Ty::Void, "free");
        ensureExternal(ctx, "td_task_finish", {Ty::Ptr}, Ty::Void,
                       "td_task_finish");
        ensureExternal(ctx, "td_task_complete", {Ty::Ptr}, Ty::Void,
                       "td_task_complete");
        ensureExternal(ctx, "td_task_fail", {Ty::Ptr, Ty::I32, Ty::Ptr},
                       Ty::Void, "td_task_fail");
        ensureExternal(ctx, "td_task_state", {Ty::Ptr}, Ty::I32,
                       "td_task_state");
        ensureExternal(ctx, "td_task_resume", {Ty::Ptr}, Ty::Void,
                       "td_task_resume");
        ensureExternal(ctx, "td_rt_await_suspend",
                       {Ty::Ptr, Ty::Ptr, Ty::I32}, Ty::I32,
                       "td_rt_await_suspend");
        ensureExternal(ctx, "td_rt6_i32", {Ty::Ptr}, Ty::I32, "td_rt6_i32");
        ensureExternal(ctx, "td_rt_f32_bits", {Ty::F32}, Ty::I64,
                       "td_rt_f32_bits");
        ensureExternal(ctx, "td_rt_f64_bits", {Ty::F64}, Ty::I64,
                       "td_rt_f64_bits");
        ensureExternal(ctx, "td_rt_bits_f32", {Ty::I64}, Ty::F32,
                       "td_rt_bits_f32");
        ensureExternal(ctx, "td_rt_bits_f64", {Ty::I64}, Ty::F64,
                       "td_rt_bits_f64");
        ensureExternal(ctx, "td_string_from_cstr", {Ty::Ptr, Ty::I64},
                       Ty::Ptr, "td_string_from_cstr");
        ensureExternal(ctx, "td_strlen", {Ty::Ptr}, Ty::I64, "td_strlen");
    }
    E frameAt(int64_t offset, const TNodePos& pos) {
        E add = mkExpr(Expr::Add, pos);
        add->a = mkVar("__aster_cn_frame", pos);
        add->b = mkNum(static_cast<uint64_t>(offset), pos);
        return add;
    }
    E toBits(E value, const std::string& typeName, const TNodePos& pos) {
        Ty ty = resolveTy(ctx, typeName, pos);
        if (ty == Ty::F32) {
            E call = mkCall("td_rt_f32_bits", pos);
            call->args.push_back(std::move(value));
            return call;
        }
        if (ty == Ty::F64) {
            E call = mkCall("td_rt_f64_bits", pos);
            call->args.push_back(std::move(value));
            return call;
        }
        return mkCast(std::move(value), Ty::I64, pos);
    }
    E fromBits(E bits, const std::string& typeName, const TNodePos& pos) {
        Ty ty = resolveTy(ctx, typeName, pos);
        if (ty == Ty::F32) {
            E call = mkCall("td_rt_bits_f32", pos);
            call->args.push_back(std::move(bits));
            return call;
        }
        if (ty == Ty::F64) {
            E call = mkCall("td_rt_bits_f64", pos);
            call->args.push_back(std::move(bits));
            return call;
        }
        return mkCast(std::move(bits), ty, pos);
    }
    Stmt storeSlot(int64_t offset, E bits, const TNodePos& pos) {
        Stmt stmt = mkStmt(Stmt::Expr, pos);
        E call = mkCall("store_i64", pos);
        call->args.push_back(frameAt(offset, pos));
        call->args.push_back(std::move(bits));
        stmt.expr = std::move(call);
        return stmt;
    }
    E loadSlot(int64_t offset, const TNodePos& pos) {
        E call = mkCall("load_i64", pos);
        call->args.push_back(frameAt(offset, pos));
        return call;
    }
    Stmt setState(int state, const TNodePos& pos) {
        Stmt stmt = mkStmt(Stmt::Assign, pos);
        stmt.name = "__aster_cn_state";
        stmt.expr = mkNum(static_cast<uint64_t>(state), pos);
        return stmt;
    }
    void spillLocals(std::vector<Stmt>& out, const TNodePos& pos) {
        for (const auto& local : locals)
            out.push_back(storeSlot(
                local.slotOffset,
                toBits(mkVar(local.name, pos), local.typeName, pos), pos));
    }
    const AsyncLocal* findLocal(const std::string& name) const {
        for (const auto& local : locals)
            if (local.name == name) return &local;
        return nullptr;
    }

    // P7f 等待 <同步调用> (S4-AT-37): wrap the synchronous call
    // as a dedicated-thread task. Receiver/arguments are
    // captured by value on the calling thread (capture pack,
    // like the P7e Runnable submit); the wrapper entry runs the
    // call on its worker thread, stores the result bits in the
    // frame +48 slot and completes, or fails the task with
    // code -15 when a Java exception is pending after the call
    // (the leaf-glue throw convention; the exception object is
    // taken and dropped, message slot stays null). The waiter
    // then suspends/resumes through the ordinary R6 path, so
    // resumption lands on the calling thread's home (UI queue
    // for a UI caller) — never on the worker. Frame layout is
    // the D-58 prefix plus pack at +56 and self at +64.
    // Returns the wrapper entry symbol; appends the call-site
    // prelude (pack + frame + task creation + schedule) to
    // `prelude` and yields the awaited-task temp name.
    std::string wrapSyncCall(const TExprPtr& operand,
                             const std::string& valueType,
                             std::vector<Stmt>& prelude,
                             const TNodePos& pos) {
        if (operand->kind != TExprKind::Call)
            fail(pos, "等待 operand is neither a 任务<T> nor a "
                      "synchronous call (TD-F-518)");
        if (exprContainsAwait(operand))
            fail(pos, "等待 nested inside the awaited synchronous "
                      "call is not supported (TD-F-518)");
        if (EmbeddedCall embedded = identifyEmbeddedCall(ctx, operand);
            embedded.method)
            fail(pos, "等待 of @嵌入式代码 " + embedded.method->owner +
                          "." + embedded.method->name +
                          " is not supported; it inlines at the "
                          "call site and has no worker-call form");
        EmbCaptureScan scan;
        embScanExpr(ctx, operand, scan);
        for (const auto& capture : scan.captures) {
            if (scan.assigned.count(capture.first))
                fail(pos, "等待 synchronous call assigns to "
                          "captured local '" +
                              capture.first +
                              "'; captures are by value");
            if (ctx.frame.arrayLocals.count(capture.first))
                fail(pos, "等待 synchronous call captures fixed "
                          "array local '" +
                              capture.first +
                              "', which has no by-value pack form");
        }
        const bool hasResult =
            !valueType.empty() && valueType != "空";
        if (hasResult &&
            resolveTy(ctx, valueType, pos).k == Ty::Struct)
            fail(pos, "等待 synchronous call returning struct type '" +
                          valueType +
                          "' has no task result-bits form");
        ensureCapturePack(ctx, pos);
        ensureExcPrimitives(ctx, pos);
        std::string symbol = "__aster_cn_t_await_fn_" +
                             std::to_string(ctx.nextSynthetic++);
        // Wrapper entry function.
        Function fn;
        fn.name = symbol;
        fn.sourceName = method.name + " 等待同步调用";
        fn.line = pos.line;
        fn.col = pos.column;
        fn.sourceFile = !ctx.currentFile.empty()
                        ? ctx.currentFile
                        : (ctx.program ? ctx.program->sourceFile : "");
        fn.retType = Ty::Void;
        addParam(fn, "__aster_cn_frame", Ty::Ptr);
        {
            TLoweringContext::Frame saved = std::move(ctx.frame);
            ctx.frame = TLoweringContext::Frame{};
            ctx.frame.className = cls.name;
            ctx.frame.methodName = method.name;
            ctx.frame.returnTypeName = "";
            ctx.frame.isStatic = method.isStatic && !scan.usesSelf;
            ctx.frame.sourceFile = saved.sourceFile;
            ctx.frame.locals["__aster_cn_this"] = cls.name;
            for (const auto& capture : scan.captures)
                ctx.frame.locals[capture.first] =
                    capture.second.empty() ? "对象" : capture.second;
            auto loadPtrAt = [&](int64_t offset) {
                E load = mkCall("load_ptr", pos);
                load->args.push_back(frameAt(offset, pos));
                return load;
            };
            Ty receiverTy = Ty::Ptr;
            if (auto owner = ctx.classes.find(cls.name);
                owner != ctx.classes.end() && owner->second.sid >= 0)
                receiverTy = Ty::ptrTo(owner->second.sid);
            fn.body.push_back(mkLetStmt(
                "__aster_cn_this", receiverTy,
                mkCast(loadPtrAt(64), receiverTy, pos), pos));
            fn.body.push_back(mkLetStmt("__aster_cn_pack", Ty::Ptr,
                                        loadPtrAt(56), pos));
            fn.body.push_back(mkLetStmt("__aster_cn_task", Ty::Ptr,
                                        loadPtrAt(16), pos));
            for (size_t i = 0; i < scan.captures.size(); ++i) {
                const std::string typeName =
                    scan.captures[i].second.empty()
                        ? "对象"
                        : scan.captures[i].second;
                E bits = mkCallArgs(
                    "__aster_cn_t_capture_get",
                    {mkVar("__aster_cn_pack", pos),
                     mkNum(static_cast<uint64_t>(i), pos)},
                    pos);
                fn.body.push_back(mkLetStmt(
                    scan.captures[i].first,
                    resolveTy(ctx, typeName, pos),
                    embFromBits(ctx, std::move(bits), typeName, pos),
                    pos));
            }
            // Save and clear the (global) pending-exception slot
            // so only this call's exception fails the task; the
            // saved state is restored before completion/failure
            // is published to the waiter.
            fn.body.push_back(mkLetStmt(
                "__aster_cn_await_exc_pending", Ty::I32,
                mkCall("__aster_cn_t_exc_is_pending", pos), pos));
            fn.body.push_back(mkLetStmt(
                "__aster_cn_await_exc_object", Ty::Ptr,
                mkCall("__aster_cn_t_exc_object_peek", pos), pos));
            fn.body.push_back(mkLetStmt(
                "__aster_cn_await_exc_message", Ty::Ptr,
                mkCall("__aster_cn_t_exc_message_get", pos), pos));
            fn.body.push_back(mkExprStmt(
                mkCall("__aster_cn_t_exc_clear", pos), pos));
            if (hasResult) {
                fn.body.push_back(mkLetStmt(
                    "__aster_cn_await_result",
                    resolveTy(ctx, valueType, pos),
                    lowerExpr(ctx, operand, valueType), pos));
            } else {
                fn.body.push_back(mkExprStmt(
                    lowerExpr(ctx, operand, valueType), pos));
            }
            auto restoreExc = [&] {
                return mkExprStmt(
                    mkCallArgs("__aster_cn_t_exc_restore",
                               {mkVar("__aster_cn_await_exc_pending",
                                      pos),
                                mkVar("__aster_cn_await_exc_object",
                                      pos),
                                mkVar("__aster_cn_await_exc_message",
                                      pos)},
                               pos),
                    pos);
            };
            {
                std::vector<Stmt> failBody;
                // P7g: failure carries the exception message
                // (class: getMessage, captured by the bootstrap
                // into the TLS slot), not only code -15. The
                // throwable global ref is deleted, not leaked.
                failBody.push_back(mkLetStmt(
                    "__aster_cn_await_fail_msg", Ty::Ptr,
                    mkCall("__aster_cn_t_exc_message_get", pos),
                    pos));
                failBody.push_back(mkLetStmt(
                    "__aster_cn_await_fail_obj", Ty::Ptr,
                    mkCall("__aster_cn_t_exc_take", pos), pos));
                {
                    E del = mkCall("td_jni_delete_global_ref_current",
                                   pos);
                    del->args.push_back(mkVar(
                        "__aster_cn_await_fail_obj", pos));
                    failBody.push_back(
                        mkExprStmt(std::move(del), pos));
                }
                failBody.push_back(restoreExc());
                E failCall = mkCall("td_task_fail", pos);
                failCall->args.push_back(
                    mkVar("__aster_cn_task", pos));
                E code = mkExpr(Expr::Neg, pos);
                code->a = mkNum(15, pos);
                failCall->args.push_back(std::move(code));
                {
                    // td_task_fail message is a TdString*
                    // (td_string_from_cstr), as in 失败(码,信息).
                    // (No pointer ?:: the classic AST rejects it.)
                    failBody.push_back(mkLetStmt(
                        "__aster_cn_await_fail_str", Ty::Ptr,
                        mkCast(mkNum(0, pos), Ty::Ptr, pos), pos));
                    E fromUtf8 =
                        mkCall("td_string_from_cstr", pos);
                    E lenCall = mkCall("td_strlen", pos);
                    lenCall->args.push_back(mkVar(
                        "__aster_cn_await_fail_msg", pos));
                    fromUtf8->args.push_back(mkVar(
                        "__aster_cn_await_fail_msg", pos));
                    fromUtf8->args.push_back(std::move(lenCall));
                    std::vector<Stmt> setStr;
                    setStr.push_back(mkAssignStmt(
                        "__aster_cn_await_fail_str",
                        std::move(fromUtf8), pos));
                    failBody.push_back(mkIfStmt(
                        mkBinary(
                            Expr::Ne,
                            mkVar("__aster_cn_await_fail_msg",
                                  pos),
                            mkCast(mkNum(0, pos), Ty::Ptr, pos),
                            pos),
                        std::move(setStr), {}, pos));
                    failCall->args.push_back(mkVar(
                        "__aster_cn_await_fail_str", pos));
                }
                failBody.push_back(
                    mkExprStmt(std::move(failCall), pos));
                {
                    E freeCall = mkCall("free", pos);
                    freeCall->args.push_back(mkVar(
                        "__aster_cn_await_fail_msg", pos));
                    failBody.push_back(
                        mkExprStmt(std::move(freeCall), pos));
                }
                failBody.push_back(mkStmt(Stmt::Return, pos));
                fn.body.push_back(mkIfStmt(
                    mkBinary(Expr::Ne,
                             mkCall("__aster_cn_t_exc_is_pending",
                                    pos),
                             mkNum(0, pos), pos),
                    std::move(failBody), {}, pos));
            }
            if (hasResult)
                fn.body.push_back(storeSlot(
                    48,
                    toBits(mkVar("__aster_cn_await_result", pos),
                           valueType, pos),
                    pos));
            fn.body.push_back(restoreExc());
            E complete = mkCall("td_task_complete", pos);
            complete->args.push_back(mkVar("__aster_cn_task", pos));
            fn.body.push_back(mkExprStmt(std::move(complete), pos));
            fn.body.push_back(mkStmt(Stmt::Return, pos));
            ctx.frame = std::move(saved);
        }
        ctx.functionNames.insert(symbol);
        ctx.result.functions.push_back(std::move(fn));
        ++ctx.result.awaitSyncCalls;
        // Call-site prelude on the calling thread: pack the
        // captures, allocate the wrapper frame, create the
        // pooled await task and schedule it on an await-pool
        // worker thread (P7g: fixed 4-worker pool)
        // before the waiter registers (a fast completion is
        // then collected inline by td_rt_await_suspend).
        std::string pack = "__aster_cn_await_pack_" +
                           std::to_string(nextAwaitTemp);
        std::string frame = "__aster_cn_await_frame_" +
                            std::to_string(nextAwaitTemp);
        prelude.push_back(mkLetStmt(
            pack, Ty::Ptr,
            mkCallArgs("__aster_cn_t_capture_pack",
                       {mkNum(static_cast<uint64_t>(
                                  scan.captures.size()),
                              pos)},
                       pos),
            pos));
        for (size_t i = 0; i < scan.captures.size(); ++i) {
            const std::string typeName =
                scan.captures[i].second.empty()
                    ? "对象"
                    : scan.captures[i].second;
            prelude.push_back(mkExprStmt(
                mkCallArgs("__aster_cn_t_capture_set",
                           {mkVar(pack, pos),
                            mkNum(static_cast<uint64_t>(i), pos),
                            embToBits(ctx,
                                      mkVar(scan.captures[i].first,
                                            pos),
                                      typeName, pos)},
                           pos),
                pos));
        }
        E alloc = mkCall("td_alloc", pos);
        alloc->args.push_back(mkNum(72, pos));
        prelude.push_back(
            mkLetStmt(frame, Ty::Ptr, std::move(alloc), pos));
        E memsetCall = mkCall("memset", pos);
        memsetCall->args.push_back(mkVar(frame, pos));
        memsetCall->args.push_back(mkNum(0, pos));
        memsetCall->args.push_back(mkNum(72, pos));
        prelude.push_back(
            mkExprStmt(std::move(memsetCall), pos));
        auto storeAt = [&](int64_t offset, E value) {
            Stmt stmt = mkStmt(Stmt::Expr, pos);
            E call = mkCall("store_i64", pos);
            E add = mkExpr(Expr::Add, pos);
            add->a = mkVar(frame, pos);
            add->b = mkNum(static_cast<uint64_t>(offset), pos);
            call->args.push_back(std::move(add));
            call->args.push_back(std::move(value));
            stmt.expr = std::move(call);
            return stmt;
        };
        prelude.push_back(storeAt(
            56, mkCast(mkVar(pack, pos), Ty::I64, pos)));
        E selfValue = method.isStatic
                          ? mkCast(mkNum(0, pos), Ty::Ptr, pos)
                          : mkCast(mkVar(selfVarName(ctx), pos),
                                   Ty::Ptr, pos);
        prelude.push_back(
            storeAt(64, mkCast(std::move(selfValue), Ty::I64, pos)));
        std::string temp =
            "__aster_cn_awaited_" + std::to_string(nextAwaitTemp++);
        E newCall = mkCall("td_task_new_await", pos);
        newCall->args.push_back(mkVar(frame, pos));
        newCall->args.push_back(
            mkCast(mkVar(symbol, pos), Ty::Ptr, pos));
        prelude.push_back(
            mkLetStmt(temp, Ty::Ptr, std::move(newCall), pos));
        E resumeCall = mkCall("td_task_resume", pos);
        resumeCall->args.push_back(mkVar(temp, pos));
        prelude.push_back(
            mkExprStmt(std::move(resumeCall), pos));
        return temp;
    }

    // True when the awaited operand is a synchronous call whose
    // callee resolves in this program and returns void (no
    // declared return type). typeOfExpr reports "" both for a
    // resolved void call and for an unresolved callee; only the
    // unresolved case may fall back to the opaque 对象 result
    // slot. A resolved void call wrapped as 对象 made the
    // wrapper declare `__aster_cn_await_result : ptr` and
    // initialize it with a void call, which sema rejects
    // (template-fix: stdlib 安卓_网络相关 等待 发送字节集_同步
    // in the full-library build-t-apk).
    bool resolvedSyncVoidCall(const TExprPtr& operand) {
        if (!operand || operand->kind != TExprKind::Call ||
            !operand->object)
            return false;
        const TMethodInfo* m = nullptr;
        if (operand->object->kind == TExprKind::Name) {
            const std::string& callee = operand->object->name;
            m = findMethod(ctx, ctx.frame.className, callee,
                           operand->args.size());
            if (!m)
                if (const auto* gm = ctx.globalOwners(callee))
                for (const auto& owner : *gm) {
                    m = findMethod(ctx, owner, callee,
                                   operand->args.size());
                    if (m) break;
                }
            if (!m) {
                auto parts = splitDots(callee);
                if (parts.size() == 2)
                    m = findMethod(ctx, parts[0], parts[1],
                                   operand->args.size());
            }
        } else if (operand->object->kind == TExprKind::Field) {
            std::string objType =
                typeOfExpr(ctx, operand->object->object);
            if (operand->object->object &&
                operand->object->object->kind == TExprKind::Name &&
                ctx.classes.count(operand->object->object->name))
                objType = operand->object->object->name;
            m = findMethod(ctx, objType, operand->object->name,
                           operand->args.size());
        }
        return m && !m->async && m->returnTypeName.empty();
    }

    // 等待 segment pair. targetName "" discards the result.
    int compileAwait(const TExprPtr& awaitExpr,
                     const std::string& targetName,
                     const std::string& targetType, int next,
                     const TNodePos& pos) {
        const TExprPtr& operand = awaitExpr->object;
        if (!operand)
            fail(pos, "等待 without an operand (S-11)");
        std::string operandType = typeOfExpr(ctx, operand);
        const bool isTask = baseTypeNameView(operandType) == "任务";
        std::string valueType = typeOfExpr(ctx, awaitExpr);
        if (!isTask && valueType.empty())
            valueType = resolvedSyncVoidCall(operand) ? "空" : "对象";
        int resume = newSegment();
        int seg = newSegment();
        std::vector<Stmt> body;
        std::string temp;
        if (isTask) {
            temp = "__aster_cn_awaited_" +
                   std::to_string(nextAwaitTemp++);
            ctx.frame.locals[temp] = operandType;
            Stmt let = mkStmt(Stmt::Let, pos);
            let.name = temp;
            let.ty = Ty::Ptr;
            let.isPtr = true;
            let.expr = mkCast(lowerExpr(ctx, operand, operandType),
                              Ty::Ptr, pos);
            body.push_back(std::move(let));
        } else {
            temp = wrapSyncCall(operand, valueType, body, pos);
            ctx.frame.locals[temp] = "任务<" + valueType + ">";
        }
        body.push_back(storeSlot(
            56, mkCast(mkVar(temp, pos), Ty::I64, pos), pos));
        Stmt ifStmt = mkStmt(Stmt::If, pos);
        E suspendCall = mkCall("td_rt_await_suspend", pos);
        suspendCall->args.push_back(mkVar(temp, pos));
        suspendCall->args.push_back(mkVar("__aster_cn_task", pos));
        suspendCall->args.push_back(
            mkNum(static_cast<uint64_t>(resume), pos));
        E cond = mkExpr(Expr::Ne, pos);
        cond->a = std::move(suspendCall);
        cond->b = mkNum(0, pos);
        ifStmt.expr = std::move(cond);
        spillLocals(ifStmt.thenBody, pos);
        ifStmt.thenBody.push_back(mkStmt(Stmt::Return, pos));
        body.push_back(std::move(ifStmt));
        body.push_back(setState(resume, pos));
        segments[seg] = std::move(body);
        // Resume segment: terminal transition only resumes waiters;
        // re-running td_rt_await_suspend on the frame's awaited slot
        // collects the result bits (OK) or propagates failure/cancel
        // into this task. A spurious resume while still pending
        // re-registers and suspends again. Then a terminal state
        // means stop, not continue.
        std::vector<Stmt> resumeBody;
        {
            Stmt ifStmt = mkStmt(Stmt::If, pos);
            E collectCall = mkCall("td_rt_await_suspend", pos);
            E awaitedLoad = mkCall("load_ptr", pos);
            awaitedLoad->args.push_back(frameAt(56, pos));
            collectCall->args.push_back(std::move(awaitedLoad));
            collectCall->args.push_back(mkVar("__aster_cn_task", pos));
            collectCall->args.push_back(
                mkNum(static_cast<uint64_t>(resume), pos));
            E cond = mkExpr(Expr::Ne, pos);
            cond->a = std::move(collectCall);
            cond->b = mkNum(0, pos);
            ifStmt.expr = std::move(cond);
            spillLocals(ifStmt.thenBody, pos);
            ifStmt.thenBody.push_back(mkStmt(Stmt::Return, pos));
            resumeBody.push_back(std::move(ifStmt));
        }
        Stmt termIf = mkStmt(Stmt::If, pos);
        E stateCall = mkCall("td_task_state", pos);
        stateCall->args.push_back(mkVar("__aster_cn_task", pos));
        E termCond = mkExpr(Expr::Ne, pos);
        termCond->a = std::move(stateCall);
        termCond->b = mkNum(0, pos);
        termIf.expr = std::move(termCond);
        termIf.thenBody.push_back(mkStmt(Stmt::Return, pos));
        resumeBody.push_back(std::move(termIf));
        if (!targetName.empty() && valueType != "空") {
            Stmt assign = mkStmt(Stmt::Assign, pos);
            assign.name = targetName;
            E value = fromBits(loadSlot(0, pos), valueType, pos);
            assign.expr = convertValue(ctx, std::move(value), valueType,
                                       targetType, pos);
            resumeBody.push_back(std::move(assign));
        }
        resumeBody.push_back(setState(next, pos));
        segments[resume] = std::move(resumeBody);
        return seg;
    }

    int compileList(const std::vector<TStmtPtr>& stmts, int next) {
        int entry = next;
        for (size_t i = stmts.size(); i-- > 0;) {
            if (!stmts[i]) continue;
            entry = compileStmt(*stmts[i], entry);
        }
        return entry;
    }

    int plainSegment(const TStmt& stmt, int next) {
        if (stmtHasStateMachineConstruct(stmt))
            fail(stmt.pos, "等待/返回/局部变量/退出循环 inside 假如 or "
                           "循环(集合 -> 项) is not supported by the "
                           "R6 state machine; restructure with 如果/"
                           "循环(条件)");
        int seg = newSegment();
        std::vector<Stmt> body = lowerStmt(
            ctx, makeTNode<TStmt>(stmt));
        body.push_back(setState(next, stmt.pos));
        segments[seg] = std::move(body);
        return seg;
    }

    int compileStmt(const TStmt& stmt, int next) {
        switch (stmt.kind) {
        case TStmtKind::VarDecl: {
            const TFieldDecl& field = stmt.field;
            if (field.hasInit && field.init &&
                field.init->kind == TExprKind::Await) {
                const AsyncLocal* local = findLocal(field.name);
                return compileAwait(field.init, field.name,
                                    local ? local->typeName : "",
                                    next, stmt.pos);
            }
            if (field.hasInit && exprContainsAwait(field.init))
                fail(stmt.pos, "等待 nested in an initializer is not "
                               "supported by the R6 state machine");
            int seg = newSegment();
            std::vector<Stmt> body = lowerVarDecl(ctx, field, stmt.pos);
            for (auto& s : body) {
                if (s.k == Stmt::Let && s.name == field.name) {
                    // Hoisted local: declaration becomes assignment.
                    Stmt assign = mkStmt(Stmt::Assign, stmt.pos);
                    assign.name = s.name;
                    assign.expr = std::move(s.expr);
                    s = std::move(assign);
                }
            }
            body.push_back(setState(next, stmt.pos));
            segments[seg] = std::move(body);
            return seg;
        }
        case TStmtKind::ExprStmt: {
            const TExprPtr& e = stmt.expr;
            if (!e) return next;
            if (e->kind == TExprKind::Await)
                return compileAwait(e, "", "", next, stmt.pos);
            if (e->kind == TExprKind::Assign && e->rhs &&
                e->rhs->kind == TExprKind::Await) {
                if (!e->object || e->object->kind != TExprKind::Name ||
                    !findLocal(e->object->name))
                    fail(stmt.pos, "等待 assignment target must be a "
                                   "local variable in the R6 state "
                                   "machine");
                const AsyncLocal* local = findLocal(e->object->name);
                return compileAwait(e->rhs, e->object->name,
                                    local->typeName, next, stmt.pos);
            }
            if (e->kind == TExprKind::Call && e->object &&
                e->object->kind == TExprKind::Name &&
                e->object->name == "失败")
                return compileFail(e, stmt.pos);
            if (exprContainsAwait(e))
                fail(stmt.pos, "等待 nested in an expression is not "
                               "supported by the R6 state machine; "
                               "assign it to a variable first");
            if (e->kind == TExprKind::Return) {
                TStmt ret = stmt;
                ret.kind = TStmtKind::Return;
                ret.expr = e->object;
                return compileStmt(ret, next);
            }
            if (e->kind == TExprKind::BreakLoop ||
                e->kind == TExprKind::ContinueLoop) {
                if (loopStack.empty())
                    fail(stmt.pos, "退出循环/跳过循环 outside a loop "
                                   "(S-09)");
                int seg = newSegment();
                int target = e->kind == TExprKind::BreakLoop
                                 ? loopStack.back().first
                                 : loopStack.back().second;
                segments[seg].push_back(setState(target, stmt.pos));
                return seg;
            }
            int seg = newSegment();
            std::vector<Stmt> body = lowerStmt(
                ctx, makeTNode<TStmt>(stmt));
            body.push_back(setState(next, stmt.pos));
            segments[seg] = std::move(body);
            return seg;
        }
        case TStmtKind::Return: {
            int seg = newSegment();
            std::vector<Stmt> body;
            if (stmt.expr) {
                if (resultType.empty())
                    fail(stmt.pos, "返回 with a value in an @异步方法 "
                                   "declaring no result type (S4-N4)");
                if (exprContainsAwait(stmt.expr))
                    fail(stmt.pos, "等待 in a 返回 value is not "
                                   "supported by the R6 state machine");
                std::string srcType = typeOfExpr(ctx, stmt.expr);
                E value = lowerExpr(ctx, stmt.expr, resultType);
                value = convertValue(ctx, std::move(value), srcType,
                                     resultType, stmt.pos);
                body.push_back(storeSlot(
                    48, toBits(std::move(value), resultType, stmt.pos),
                    stmt.pos));
            } else if (!resultType.empty()) {
                fail(stmt.pos, "返回 without a value in an @异步方法 "
                               "declaring " +
                                   resultType + " (S4-N4)");
            }
            Stmt complete = mkStmt(Stmt::Expr, stmt.pos);
            E call = mkCall("td_task_complete", stmt.pos);
            call->args.push_back(mkVar("__aster_cn_task", stmt.pos));
            complete.expr = std::move(call);
            body.push_back(std::move(complete));
            body.push_back(mkStmt(Stmt::Return, stmt.pos));
            segments[seg] = std::move(body);
            return seg;
        }
        case TStmtKind::If: {
            if (exprContainsAwait(stmt.cond))
                fail(stmt.pos, "等待 in a condition is not supported "
                               "by the R6 state machine");
            int thenEntry = compileList(stmt.thenStmts, next);
            int elseEntry = next;
            if (stmt.hasElse)
                elseEntry = compileList(stmt.elseStmts, next);
            for (size_t i = stmt.elseIfs.size(); i-- > 0;) {
                TStmt nested;
                nested.kind = TStmtKind::If;
                nested.pos = stmt.elseIfs[i].pos;
                nested.cond = stmt.elseIfs[i].cond;
                nested.thenStmts = stmt.elseIfs[i].stmts;
                int nestedNext = elseEntry;
                // Compile the nested if with a one-statement list
                // whose continuation is the current else entry: use
                // a synthetic segment jumping there.
                int jump = newSegment();
                segments[jump].push_back(setState(nestedNext, nested.pos));
                elseEntry = compileStmt(nested, jump);
            }
            int seg = newSegment();
            Stmt ifStmt = mkStmt(Stmt::If, stmt.pos);
            ifStmt.expr = lowerExpr(ctx, stmt.cond, "逻辑型");
            ifStmt.thenBody.push_back(setState(thenEntry, stmt.pos));
            ifStmt.elseBody.push_back(setState(elseEntry, stmt.pos));
            segments[seg].push_back(std::move(ifStmt));
            return seg;
        }
        case TStmtKind::Loop: {
            const TLoopForm& loop = stmt.loop;
            if (loop.kind == TLoopKind::While) {
                if (exprContainsAwait(loop.cond))
                    fail(stmt.pos, "等待 in a loop condition is not "
                                   "supported by the R6 state machine");
                int header = newSegment();
                loopStack.push_back({next, header});
                int bodyEntry = compileList(stmt.body, header);
                loopStack.pop_back();
                Stmt ifStmt = mkStmt(Stmt::If, stmt.pos);
                ifStmt.expr = lowerExpr(ctx, loop.cond, "逻辑型");
                ifStmt.thenBody.push_back(setState(bodyEntry, stmt.pos));
                ifStmt.elseBody.push_back(setState(next, stmt.pos));
                segments[header].push_back(std::move(ifStmt));
                return header;
            }
            if (loop.kind == TLoopKind::Count) {
                if (exprContainsAwait(loop.start) ||
                    exprContainsAwait(loop.end) ||
                    exprContainsAwait(loop.step))
                    fail(stmt.pos, "等待 in a count-loop bound is not "
                                   "supported by the R6 state machine");
                int header = newSegment();
                int stepSeg = newSegment();
                loopStack.push_back({next, stepSeg});
                int bodyEntry = compileList(stmt.body, stepSeg);
                loopStack.pop_back();
                bool negativeStep = loop.step &&
                    loop.step->kind == TExprKind::Unary &&
                    loop.step->op == "-";
                Stmt ifStmt = mkStmt(Stmt::If, stmt.pos);
                E cond = mkExpr(negativeStep ? Expr::Gt : Expr::Lt,
                                stmt.pos);
                cond->a = mkVar(loop.varName, stmt.pos);
                cond->b = lowerExpr(ctx, loop.end, "整数");
                ifStmt.expr = std::move(cond);
                ifStmt.thenBody.push_back(setState(bodyEntry, stmt.pos));
                ifStmt.elseBody.push_back(setState(next, stmt.pos));
                segments[header].push_back(std::move(ifStmt));
                Stmt stepAssign = mkStmt(Stmt::Assign, stmt.pos);
                stepAssign.name = loop.varName;
                E add = mkExpr(Expr::Add, stmt.pos);
                add->a = mkVar(loop.varName, stmt.pos);
                add->b = loop.step ? lowerExpr(ctx, loop.step, "整数")
                                   : mkNum(1, stmt.pos);
                stepAssign.expr = std::move(add);
                segments[stepSeg].push_back(std::move(stepAssign));
                segments[stepSeg].push_back(setState(header, stmt.pos));
                int initSeg = newSegment();
                Stmt initAssign = mkStmt(Stmt::Assign, stmt.pos);
                initAssign.name = loop.varName;
                initAssign.expr = loop.start
                    ? lowerExpr(ctx, loop.start, "整数")
                    : mkNum(0, stmt.pos);
                segments[initSeg].push_back(std::move(initAssign));
                segments[initSeg].push_back(setState(header, stmt.pos));
                return initSeg;
            }
            return plainSegment(stmt, next);
        }
        case TStmtKind::BreakLoop:
        case TStmtKind::ContinueLoop: {
            if (loopStack.empty())
                fail(stmt.pos, "退出循环/跳过循环 outside a loop (S-09)");
            int seg = newSegment();
            int target = stmt.kind == TStmtKind::BreakLoop
                             ? loopStack.back().first
                             : loopStack.back().second;
            segments[seg].push_back(setState(target, stmt.pos));
            return seg;
        }
        default:
            return plainSegment(stmt, next);
        }
    }

    int compileFail(const TExprPtr& e, const TNodePos& pos) {
        if (e->args.size() != 2 || e->args[0].isHole || e->args[1].isHole)
            fail(pos, "失败(错误码, 信息) takes two arguments (S4-N5)");
        int seg = newSegment();
        std::vector<Stmt> body;
        Stmt failStmt = mkStmt(Stmt::Expr, pos);
        E call = mkCall("td_task_fail", pos);
        call->args.push_back(mkVar("__aster_cn_task", pos));
        call->args.push_back(lowerExpr(ctx, e->args[0].expr, "整数"));
        std::string msgType = typeOfExpr(ctx, e->args[1].expr);
        if (msgType == "空") {
            call->args.push_back(mkCast(mkNum(0, pos), Ty::Ptr, pos));
        } else {
            E fromUtf8 = mkCall("td_string_from_cstr", pos);
            E msg = lowerExpr(ctx, e->args[1].expr, "文本");
            E lenCall = mkCall("td_strlen", pos);
            lenCall->args.push_back(
                mkCast(lowerExpr(ctx, e->args[1].expr, "文本"), Ty::Ptr,
                       pos));
            fromUtf8->args.push_back(mkCast(std::move(msg), Ty::Ptr, pos));
            fromUtf8->args.push_back(std::move(lenCall));
            call->args.push_back(std::move(fromUtf8));
        }
        failStmt.expr = std::move(call);
        body.push_back(std::move(failStmt));
        body.push_back(mkStmt(Stmt::Return, pos));
        segments[seg] = std::move(body);
        return seg;
    }
};

void collectAsyncLocals(TLoweringContext& ctx,
                        const std::vector<TStmtPtr>& stmts,
                        std::vector<AsyncLocal>& locals) {
    auto addLocal = [&](const std::string& name,
                        const std::string& typeName,
                        const TNodePos& pos) {
        for (const auto& local : locals) {
            if (local.name != name) continue;
            if (local.typeName != typeName)
                fail(pos, "local '" + name +
                              "' redeclared with a different type in "
                              "an @异步方法 (R6 state machine)");
            return;
        }
        locals.push_back({name, typeName, 0});
        ctx.frame.locals[name] = typeName;
    };
    for (const auto& stmtPtr : stmts) {
        if (!stmtPtr) continue;
        const TStmt& stmt = *stmtPtr;
        if (stmt.kind == TStmtKind::VarDecl) {
            const TFieldDecl& field = stmt.field;
            if ((field.hasType && !field.type.arrayDims.empty()) ||
                (field.hasInit && field.init &&
                 field.init->kind == TExprKind::ArrayLiteral))
                fail(stmt.pos, "array locals in an @异步方法 are not "
                               "supported by the R6 state machine");
            std::string typeName =
                field.hasType ? renderTypeName(field.type) : "";
            if (typeName.empty() && field.hasInit)
                typeName = typeOfExpr(ctx, field.init);
            if (typeName.empty())
                fail(stmt.pos, "variable '" + field.name +
                                   "' has neither a type nor an "
                                   "initializer (S-01)");
            addLocal(field.name, typeName, stmt.pos);
        }
        if (stmt.kind == TStmtKind::Loop &&
            stmt.loop.kind == TLoopKind::Count)
            addLocal(stmt.loop.varName, "整数", stmt.pos);
        collectAsyncLocals(ctx, stmt.thenStmts, locals);
        collectAsyncLocals(ctx, stmt.elseStmts, locals);
        collectAsyncLocals(ctx, stmt.body, locals);
        for (const auto& branch : stmt.elseIfs)
            collectAsyncLocals(ctx, branch.stmts, locals);
        for (const auto& matchCase : stmt.cases)
            collectAsyncLocals(ctx, matchCase.stmts, locals);
    }
}

void lowerAsyncMethodBody(TLoweringContext& ctx, const TClassInfo& cls,
                          const TMethodInfo& method) {
    const TMethodDecl& decl = *method.decl;
    if (decl.bodyKind != TMethodBodyKind::Block)
        fail(decl.pos, "@异步方法 '" + decl.name +
                           "' must have a block body in the R6 state "
                           "machine");
    bool dedicated = false;
    if (const TAnnotation* ann = findAnn(decl.annotations, "异步方法")) {
        for (const auto& arg : ann->args) {
            if (arg.name == "独立线程") {
                std::string value = renderExprText(arg.value);
                dedicated = value == "真" || value == "true";
            }
        }
    }
    std::vector<std::pair<std::string, std::string>> params;
    if (!decl.params.empty()) params.reserve(decl.params.size());
    for (size_t i = 0; i < decl.params.size(); ++i)
        params.push_back({decl.params[i].name, method.paramTypeNames[i]});

    TLoweringContext::Frame saved = std::move(ctx.frame);
    bool savedInFrame = ctx.inFrame;
    ctx.frame = TLoweringContext::Frame{};
    ctx.frame.className = cls.name;
    ctx.frame.methodName = decl.name;
    ctx.frame.returnTypeName = method.returnTypeName;
    ctx.frame.isStatic = method.isStatic;
    ctx.frame.async = true;
    ctx.inFrame = true;

    AsyncTransform transform(ctx, cls, method);
    transform.ensureRuntime();
    if (!method.isStatic) {
        transform.locals.push_back(
            {"__aster_cn_this", cls.name, 0});
        ctx.frame.locals["__aster_cn_this"] = cls.name;
    }
    for (const auto& param : params) {
        transform.locals.push_back({param.first, param.second, 0});
        ctx.frame.locals[param.first] = param.second;
    }
    collectAsyncLocals(ctx, decl.body, transform.locals);
    for (size_t i = 0; i < transform.locals.size(); ++i)
        transform.locals[i].slotOffset =
            64 + static_cast<int64_t>(i) * 8;
    const int64_t frameSize =
        64 + static_cast<int64_t>(transform.locals.size()) * 8;

    // End segment: fallthrough completes (空 result only; a value
    // result must 返回 on every path the transform can see).
    int endSeg = transform.newSegment();
    if (!method.returnTypeName.empty()) {
        bool lastIsReturn = !decl.body.empty() && decl.body.back() &&
            (decl.body.back()->kind == TStmtKind::Return ||
             (decl.body.back()->expr &&
              decl.body.back()->expr->kind == TExprKind::Return));
        if (!lastIsReturn)
            fail(decl.pos, "@异步方法 '" + decl.name + "' declaring " +
                               method.returnTypeName +
                               " may complete without 返回 a value "
                               "(TD-F-519)");
    }
    {
        Stmt complete = mkStmt(Stmt::Expr, decl.pos);
        E call = mkCall("td_task_complete", decl.pos);
        call->args.push_back(mkVar("__aster_cn_task", decl.pos));
        complete.expr = std::move(call);
        transform.segments[endSeg].push_back(std::move(complete));
        transform.segments[endSeg].push_back(
            mkStmt(Stmt::Return, decl.pos));
    }
    int entryState = transform.compileList(decl.body, endSeg);

    // Entry function.
    std::string entrySymbol = method.symbol + "_async_entry";
    Function entry;
    entry.name = entrySymbol;
    entry.sourceName = decl.name;
    entry.line = decl.pos.line;
    entry.col = decl.pos.column;
    entry.sourceFile = !ctx.currentFile.empty()
                        ? ctx.currentFile
                        : (ctx.program ? ctx.program->sourceFile : "");
    entry.retType = Ty::Void;
    addParam(entry, "__aster_cn_frame", Ty::Ptr);
    for (const auto& local : transform.locals) {
        Stmt let = mkStmt(Stmt::Let, decl.pos);
        let.name = local.name;
        let.ty = resolveTy(ctx, local.typeName, decl.pos);
        let.isPtr = let.ty.k == Ty::Ptr;
        let.isBool = let.ty == Ty::Bool;
        let.expr = transform.fromBits(
            transform.loadSlot(local.slotOffset, decl.pos),
            local.typeName, decl.pos);
        entry.body.push_back(std::move(let));
    }
    {
        Stmt letTask = mkStmt(Stmt::Let, decl.pos);
        letTask.name = "__aster_cn_task";
        letTask.ty = Ty::Ptr;
        letTask.isPtr = true;
        E load = mkCall("load_ptr", decl.pos);
        load->args.push_back(transform.frameAt(16, decl.pos));
        letTask.expr = std::move(load);
        entry.body.push_back(std::move(letTask));
        Stmt letState = mkStmt(Stmt::Let, decl.pos);
        letState.name = "__aster_cn_state";
        letState.ty = Ty::I32;
        E stateCall = mkCall("td_rt6_i32", decl.pos);
        stateCall->args.push_back(transform.frameAt(8, decl.pos));
        letState.expr = std::move(stateCall);
        entry.body.push_back(std::move(letState));
    }
    {
        Stmt loop = mkStmt(Stmt::While, decl.pos);
        E cond = mkNum(1, decl.pos);
        cond->boolLit = true;
        loop.expr = std::move(cond);
        // Dispatch chain, built inside-out.
        std::vector<Stmt> dispatch;
        {
            Stmt ret = mkStmt(Stmt::Return, decl.pos);
            dispatch.push_back(std::move(ret));
        }
        for (int state = static_cast<int>(transform.segments.size()) - 1;
             state >= 0; --state) {
            Stmt ifStmt = mkStmt(Stmt::If, decl.pos);
            E eq = mkExpr(Expr::Eq, decl.pos);
            eq->a = mkVar("__aster_cn_state", decl.pos);
            eq->b = mkNum(static_cast<uint64_t>(state), decl.pos);
            ifStmt.expr = std::move(eq);
            ifStmt.thenBody = std::move(transform.segments[state]);
            ifStmt.elseBody = std::move(dispatch);
            dispatch.clear();
            dispatch.push_back(std::move(ifStmt));
        }
        loop.thenBody = std::move(dispatch);
        entry.body.push_back(std::move(loop));
        entry.body.push_back(mkStmt(Stmt::Return, decl.pos));
    }
    (void)entryState; // state 0 is the entry segment by construction
    // Note: compileList returns the first segment; the frame __state
    // starts at 0, so renumber by rotating is wrong -- instead the
    // starter stores entryState into the frame after td_task_new.
    ctx.result.functions.push_back(std::move(entry));

    // Starter function (the method symbol; returns the task).
    Function starter = makeFunction(ctx, method.symbol, decl.name,
                                    cls.name, method.isStatic, params,
                                    "", decl.pos);
    starter.retType = Ty::Ptr;
    starter.returnPtr = true;
    starter.returnBool = false;
    {
        Stmt letFrame = mkStmt(Stmt::Let, decl.pos);
        letFrame.name = "__aster_cn_frame";
        letFrame.ty = Ty::Ptr;
        letFrame.isPtr = true;
        E alloc = mkCall("td_alloc", decl.pos);
        alloc->args.push_back(mkNum(static_cast<uint64_t>(frameSize),
                                    decl.pos));
        letFrame.expr = std::move(alloc);
        starter.body.push_back(std::move(letFrame));
        Stmt zero = mkStmt(Stmt::Expr, decl.pos);
        E memsetCall = mkCall("memset", decl.pos);
        memsetCall->args.push_back(mkVar("__aster_cn_frame", decl.pos));
        memsetCall->args.push_back(mkNum(0, decl.pos));
        memsetCall->args.push_back(
            mkNum(static_cast<uint64_t>(frameSize), decl.pos));
        zero.expr = std::move(memsetCall);
        starter.body.push_back(std::move(zero));
        for (const auto& local : transform.locals) {
            bool isParamOrThis = local.name == "__aster_cn_this";
            for (const auto& param : params)
                if (param.first == local.name) isParamOrThis = true;
            if (!isParamOrThis) continue;
            starter.body.push_back(transform.storeSlot(
                local.slotOffset,
                transform.toBits(mkVar(local.name, decl.pos),
                                 local.typeName, decl.pos),
                decl.pos));
        }
        Stmt letTask = mkStmt(Stmt::Let, decl.pos);
        letTask.name = "__aster_cn_task";
        letTask.ty = Ty::Ptr;
        letTask.isPtr = true;
        E newCall = mkCall(dedicated ? "td_task_new_dedicated"
                                     : "td_task_new",
                           decl.pos);
        newCall->args.push_back(mkVar("__aster_cn_frame", decl.pos));
        newCall->args.push_back(
            mkCast(mkVar(entrySymbol, decl.pos), Ty::Ptr, decl.pos));
        letTask.expr = std::move(newCall);
        starter.body.push_back(std::move(letTask));
        if (entryState != 0) {
            // td_task_new zeroes __state; point it at segment entry.
            Stmt setEntry = mkStmt(Stmt::Expr, decl.pos);
            E store = mkCall("store_i64", decl.pos);
            E add = mkExpr(Expr::Add, decl.pos);
            add->a = mkVar("__aster_cn_frame", decl.pos);
            add->b = mkNum(8, decl.pos);
            store->args.push_back(std::move(add));
            store->args.push_back(
                mkNum(static_cast<uint64_t>(entryState), decl.pos));
            setEntry.expr = std::move(store);
            starter.body.push_back(std::move(setEntry));
        }
        Stmt run = mkStmt(Stmt::Expr, decl.pos);
        E entryCall = mkCall(entrySymbol, decl.pos);
        entryCall->args.push_back(mkVar("__aster_cn_frame", decl.pos));
        run.expr = std::move(entryCall);
        starter.body.push_back(std::move(run));
        Stmt finish = mkStmt(Stmt::Expr, decl.pos);
        E finishCall = mkCall("td_task_finish", decl.pos);
        finishCall->args.push_back(mkVar("__aster_cn_task", decl.pos));
        finish.expr = std::move(finishCall);
        starter.body.push_back(std::move(finish));
        Stmt ret = mkStmt(Stmt::Return, decl.pos);
        ret.expr = mkVar("__aster_cn_task", decl.pos);
        starter.body.push_back(std::move(ret));
    }
    ctx.frame = std::move(saved);
    ctx.inFrame = savedInFrame;
    ctx.result.functions.push_back(std::move(starter));
    ++ctx.result.methodCount;
}

void lowerMethodBody(TLoweringContext& ctx, const TClassInfo& cls,
                     const TMethodInfo& method) {
    const TMethodDecl& decl = *method.decl;
    if (!ctx.functionNames.insert(method.symbol)) return;
    if (method.async) {
        if (method.isVirtual)
            fail(decl.pos, "virtual @异步方法 is not supported by the "
                           "R6 state machine");
        lowerAsyncMethodBody(ctx, cls, method);
        return;
    }
    std::vector<std::pair<std::string, std::string>> params;
    if (!decl.params.empty()) params.reserve(decl.params.size());
    for (size_t i = 0; i < decl.params.size(); ++i)
        params.push_back({decl.params[i].name, method.paramTypeNames[i]});
    std::string sourceName = decl.name;
    if (const TAnnotation* out = findAnn(decl.annotations, "输出名"))
        sourceName = annArgText(*out); // AN-7: sourceName, not symbol
    Function fn = makeFunction(ctx, method.symbol, sourceName, cls.name,
                               method.isStatic, params,
                               method.returnTypeName, decl.pos);
    TLoweringContext::Frame saved = std::move(ctx.frame);
    bool savedInFrame = ctx.inFrame;
    ctx.frame = TLoweringContext::Frame{};
    ctx.frame.className = cls.name;
    ctx.frame.methodName = decl.name;
    ctx.frame.returnTypeName = method.returnTypeName;
    ctx.frame.isStatic = method.isStatic;
    ctx.frame.async = method.async;
    ctx.frame.locals["__aster_cn_this"] = cls.name;
    for (const auto& param : params) ctx.frame.locals[param.first] = param.second;
    ctx.inFrame = true;
    // P7e: @嵌入式代码 inline-only methods have no standalone
    // body; every call site inlines them. The symbol stays (peer
    // forwarding may reference it) with a zero-value body and no
    // code placeholder external.
    bool inlineOnly = false;
    for (const auto& embedded : ctx.embeddedMethods)
        if (embedded.inlineOnly && embedded.owner == cls.name &&
            embedded.name == decl.name &&
            embedded.params.size() == decl.params.size())
            inlineOnly = true;
    if (inlineOnly) {
        appendFallthroughReturn(ctx, fn, method.returnTypeName,
                                decl.pos);
        ctx.frame = std::move(saved);
        ctx.inFrame = savedInFrame;
        ctx.result.functions.push_back(std::move(fn));
        ++ctx.result.methodCount;
        return;
    }
    switch (decl.bodyKind) {
    case TMethodBodyKind::Block:
        scanJavaSpills(ctx, decl.body);
        fn.body = lowerStmts(ctx, decl.body);
        appendFallthroughReturn(ctx, fn, method.returnTypeName, decl.pos);
        break;
    case TMethodBodyKind::SingleExpr: {
        Stmt ret = mkStmt(Stmt::Return, decl.pos);
        std::string srcType = typeOfExpr(ctx, decl.singleExpr);
        E value = lowerExpr(ctx, decl.singleExpr, method.returnTypeName);
        ret.expr = convertValue(ctx, std::move(value), srcType,
                                method.returnTypeName, decl.pos);
        fn.body.push_back(std::move(ret));
        break;
    }
    case TMethodBodyKind::SingleCode: {
        std::string symbol =
            "__aster_cn_t_code_" + std::to_string(ctx.nextCode++);
        ctx.binding("binding:code", cls.name, decl.name,
                    decl.singleCodeRaw, decl.pos);
        ++ctx.result.codeBlockCount;
        ctx.result.codeLeaves.push_back(
            {symbol, cls.name, decl.name, "single-code", decl.pos.line, {}, false, ""});
        Ty ret = method.returnTypeName.empty()
                     ? Ty::Void
                     : resolveTy(ctx, method.returnTypeName, decl.pos);
        ensureExternal(ctx, symbol, {}, ret, "code");
        if (method.returnTypeName.empty()) {
            Stmt expr = mkStmt(Stmt::Expr, decl.pos);
            expr.expr = mkCall(symbol, decl.pos);
            fn.body.push_back(std::move(expr));
            fn.body.push_back(mkStmt(Stmt::Return, decl.pos));
        } else {
            Stmt retStmt = mkStmt(Stmt::Return, decl.pos);
            retStmt.expr = mkCall(symbol, decl.pos);
            fn.body.push_back(std::move(retStmt));
        }
        break;
    }
    case TMethodBodyKind::Placeholder:
        fail(decl.pos, "method '" + decl.name +
                           "' has a placeholder body (= ...), which is "
                           "prohibited output");
    }
    ctx.frame = std::move(saved);
    ctx.inFrame = savedInFrame;
    ctx.result.functions.push_back(std::move(fn));
    ++ctx.result.methodCount;
}

void lowerPropBody(TLoweringContext& ctx, const TClassInfo& cls,
                   const TPropInfo& prop) {
    if (!ctx.functionNames.insert(prop.symbol)) return;
    const std::vector<TStmtPtr>* body = nullptr;
    TNodePos pos;
    std::vector<std::pair<std::string, std::string>> params;
    if (prop.decl) {
        body = &prop.decl->body;
        pos = prop.decl->pos;
        if (!prop.isRead && !prop.decl->params.empty())
            params.push_back({prop.decl->params[0].name, prop.typeName});
    } else if (prop.methodDecl) {
        body = &prop.methodDecl->body;
        pos = prop.methodDecl->pos;
        if (!prop.isRead && !prop.methodDecl->params.empty())
            params.push_back({prop.methodDecl->params[0].name, prop.typeName});
    }
    if (!body) return;
    Function fn = makeFunction(ctx, prop.symbol, prop.name, cls.name, false,
                               params, prop.isRead ? prop.typeName : "",
                               pos);
    TLoweringContext::Frame saved = std::move(ctx.frame);
    bool savedInFrame = ctx.inFrame;
    ctx.frame = TLoweringContext::Frame{};
    ctx.frame.className = cls.name;
    ctx.frame.methodName = prop.name;
    ctx.frame.returnTypeName = prop.isRead ? prop.typeName : "";
    ctx.frame.locals["__aster_cn_this"] = cls.name;
    for (const auto& param : params) ctx.frame.locals[param.first] = param.second;
    ctx.inFrame = true;
    scanJavaSpills(ctx, *body);
    fn.body = lowerStmts(ctx, *body);
    appendFallthroughReturn(ctx, fn, prop.isRead ? prop.typeName : "", pos);
    ctx.frame = std::move(saved);
    ctx.inFrame = savedInFrame;
    ctx.result.functions.push_back(std::move(fn));
    ++ctx.result.methodCount;
}

// Scan a local-event body for references to enclosing locals (LE-4).
void checkLocalEventCapture(const TExprPtr& e,
                            const std::set<std::string>& outerLocals,
                            const std::set<std::string>& ownParams);
void checkLocalEventCapture(const std::vector<TStmtPtr>& stmts,
                            const std::set<std::string>& outerLocals,
                            const std::set<std::string>& ownParams) {
    for (const auto& stmt : stmts) {
        if (!stmt) continue;
        checkLocalEventCapture(stmt->expr, outerLocals, ownParams);
        checkLocalEventCapture(stmt->cond, outerLocals, ownParams);
        checkLocalEventCapture(stmt->matchValue, outerLocals, ownParams);
        if (stmt->field.hasInit)
            checkLocalEventCapture(stmt->field.init, outerLocals, ownParams);
        checkLocalEventCapture(stmt->thenStmts, outerLocals, ownParams);
        checkLocalEventCapture(stmt->elseStmts, outerLocals, ownParams);
        checkLocalEventCapture(stmt->body, outerLocals, ownParams);
        for (const auto& branch : stmt->elseIfs) {
            checkLocalEventCapture(branch.cond, outerLocals, ownParams);
            checkLocalEventCapture(branch.stmts, outerLocals, ownParams);
        }
        for (const auto& matchCase : stmt->cases)
            checkLocalEventCapture(matchCase.stmts, outerLocals, ownParams);
    }
}
void checkLocalEventCapture(const TExprPtr& e,
                            const std::set<std::string>& outerLocals,
                            const std::set<std::string>& ownParams) {
    if (!e) return;
    if (e->kind == TExprKind::Name && outerLocals.count(e->name) &&
        !ownParams.count(e->name))
        fail(e->pos, "local event captures enclosing local '" + e->name +
                         "'; capture is prohibited (LE-4)");
    checkLocalEventCapture(e->object, outerLocals, ownParams);
    checkLocalEventCapture(e->rhs, outerLocals, ownParams);
    checkLocalEventCapture(e->index, outerLocals, ownParams);
    for (const auto& arg : e->args)
        if (!arg.isHole) checkLocalEventCapture(arg.expr, outerLocals, ownParams);
    for (const auto& elem : e->elements)
        checkLocalEventCapture(elem, outerLocals, ownParams);
}

} // namespace

// ---------------------------------------------------------------------------
// T-04 定义事件
// ---------------------------------------------------------------------------

void tLowerEventDeclaration(TLoweringContext& ctx, const TClassDecl& cls,
                            const TEventDecl& decl) {
    std::string owner = registryNameOf(ctx, cls);
    TEventSignature sig;
    sig.ownerClass = owner;
    sig.name = decl.name;
    auto ownerInfo = ctx.classes.find(owner);
    if (!decl.params.empty()) {
        sig.paramTypeNames.reserve(decl.params.size());
        sig.paramTypes.reserve(decl.params.size());
    }
    for (const auto& param : decl.params) {
        std::string typeName = paramTypeNameOf(ctx, param);
        if (ownerInfo != ctx.classes.end())
            typeName = substType(ownerInfo->second,
                                 std::move(typeName));
        sig.paramTypeNames.push_back(typeName);
        sig.paramTypes.push_back(resolveTy(ctx, typeName, decl.pos));
    }
    sig.returnTypeName =
        decl.hasReturnType ? renderTypeName(decl.returnType) : "";
    if (ownerInfo != ctx.classes.end())
        sig.returnTypeName = substType(ownerInfo->second,
                                       std::move(sig.returnTypeName));
    sig.returnType = sig.returnTypeName.empty()
                         ? Ty::Void
                         : resolveTy(ctx, sig.returnTypeName, decl.pos);
    if (ownerInfo != ctx.classes.end())
        ownerInfo->second.events[decl.name] = sig;
    ctx.result.events.push_back(sig);
}

// ---------------------------------------------------------------------------
// T-05 事件处理块 (+ local events)
// ---------------------------------------------------------------------------

std::string tLowerEventBlock(TLoweringContext& ctx, const TClassDecl* owner,
                             const TEventBlock& block,
                             const std::string& scopeName) {
    std::string ownerName = owner ? registryNameOf(ctx, *owner) : "";
    std::string symbol;
    auto known = ctx.eventBlockSymbols.find(&block);
    if (known != ctx.eventBlockSymbols.end()) {
        symbol = known->second;
    } else {
        // Local event: scope-qualified symbol (LE-1), no instance
        //对照 in the library (0 occurrences).
        symbol = "__aster_cn_method_" + hexPart(scopeName) + "_event_" +
                 hexPart(block.eventName) + "_" +
                 std::to_string(ctx.nextTemp++);
        ctx.eventBlockSymbols[&block] = symbol;
        ctx.note("local event '" + block.eventName + "' in '" + scopeName +
                 "' lowered per T-LOCAL-EVENT-SPEC.md (library has 0 "
                 "instances, no对照)");
    }
    if (!ctx.functionNames.insert(symbol)) return symbol;
    checkAnnotations(ctx, block.annotations, ownerName, block.eventName);
    // Signature compatibility against 定义事件 when visible (U-04-2:
    // parameter names ignored; types must match or be subclasses;
    // return type must match or be a subclass).
    std::string targetType = block.target ? typeOfExpr(ctx, block.target) : "";
    const TEventSignature* sig = nullptr;
    for (const std::string& candidate :
         {targetType, ownerName, ctx.frame.className}) {
        auto cls = ctx.classes.find(baseTypeNameView(candidate));
        if (cls != ctx.classes.end()) {
            auto it = cls->second.events.find(block.eventName);
            if (it != cls->second.events.end()) {
                sig = &it->second;
                break;
            }
        }
    }
    std::vector<std::pair<std::string, std::string>> params;
    if (!block.params.empty()) params.reserve(block.params.size());
    for (const auto& param : block.params)
        params.push_back({param.name, paramTypeNameOf(ctx, param)});
    std::string returnTypeName =
        block.hasReturnType ? renderTypeName(block.returnType) : "";
    if (sig) {
        if (sig->paramTypeNames.size() != params.size())
            fail(block.pos, "event handler '" + block.eventName +
                                "' parameter count does not match its "
                                "定义事件 (U-04-2)");
        for (size_t i = 0; i < params.size(); ++i)
            if (baseTypeNameView(params[i].second) !=
                    baseTypeNameView(sig->paramTypeNames[i]) &&
                !isSubclassOf(ctx, params[i].second, sig->paramTypeNames[i]))
                fail(block.pos, "event handler '" + block.eventName +
                                    "' parameter type '" + params[i].second +
                                    "' is incompatible with 定义事件 type '" +
                                    sig->paramTypeNames[i] + "' (U-04-2)");
        if (!returnTypeName.empty() && !sig->returnTypeName.empty() &&
            baseTypeNameView(returnTypeName) != baseTypeNameView(sig->returnTypeName) &&
            !isSubclassOf(ctx, returnTypeName, sig->returnTypeName))
            fail(block.pos, "event handler '" + block.eventName +
                                "' return type is incompatible with its "
                                "定义事件 (U-04-2)");
        if (returnTypeName.empty()) returnTypeName = sig->returnTypeName;
    }
    // Capture check for local events (LE-4).
    if (!owner) {
        std::set<std::string> outerLocals;
        for (const auto& local : ctx.frame.locals)
            if (local.first != "__aster_cn_this")
                outerLocals.insert(local.first);
        std::set<std::string> ownParams;
        for (const auto& param : params) ownParams.insert(param.first);
        checkLocalEventCapture(block.body, outerLocals, ownParams);
    }
    // Receiver: class event blocks get 本对象; local / non-本对象
    // targets get the event target object pointer (U-05-2 / LE-6).
    const bool selfTarget =
        !block.target || block.target->kind == TExprKind::This ||
        (block.target->kind == TExprKind::Name &&
         ctx.classes.count(block.target->name));
    // Only the class name is read below; copying the
    // whole Frame deep-copied its locals map per event
    // block (energy6).
    std::string savedClassEarly = ctx.frame.className;
    Function fn;
    fn.name = symbol;
    fn.sourceName = "事件 " + block.eventName;
    fn.line = block.pos.line;
    fn.col = block.pos.column;
    fn.sourceFile = !ctx.currentFile.empty()
                        ? ctx.currentFile
                        : (ctx.program ? ctx.program->sourceFile : "");
    fn.retType = returnTypeName.empty()
                     ? Ty::Void
                     : resolveTy(ctx, returnTypeName, block.pos);
    fn.returnPtr = fn.retType.k == Ty::Ptr;
    fn.returnBool = fn.retType == Ty::Bool;
    if (owner && selfTarget) {
        auto ownerInfo = ctx.classes.find(ownerName);
        Ty receiver = (ownerInfo != ctx.classes.end() &&
                       ownerInfo->second.sid >= 0)
                          ? Ty::ptrTo(ownerInfo->second.sid)
                          : Ty::Ptr;
        addParam(fn, "__aster_cn_this", receiver);
    } else {
        // P7e: handler self is the subscriber instance (owner
        // class), typed so field access in the body resolves.
        std::string selfClass = owner ? ownerName : savedClassEarly;
        auto selfInfo = ctx.classes.find(selfClass);
        Ty receiver = (selfInfo != ctx.classes.end() &&
                       selfInfo->second.sid >= 0)
                          ? Ty::ptrTo(selfInfo->second.sid)
                          : Ty::Ptr;
        addParam(fn, "__aster_cn_event_target", receiver);
    }
    for (const auto& param : params)
        addParam(fn, param.first, resolveTy(ctx, param.second, block.pos));
    TLoweringContext::Frame saved = std::move(ctx.frame);
    bool savedInFrame = ctx.inFrame;
    ctx.frame = TLoweringContext::Frame{};
    ctx.frame.className = owner ? ownerName : saved.className;
    ctx.frame.methodName = "事件 " + block.eventName;
    ctx.frame.returnTypeName = returnTypeName;
    ctx.frame.inEventBody = true;
    ctx.frame.sourceFile = saved.sourceFile;
    if (owner && selfTarget) {
        ctx.frame.eventReceiverName = "__aster_cn_this";
        ctx.frame.eventReceiverType = ownerName;
        ctx.frame.locals["__aster_cn_this"] = ownerName;
    } else {
        ctx.frame.eventReceiverName = "__aster_cn_event_target";
        // Handler self is the subscriber (owner/saved class),
        // not the event target object.
        ctx.frame.eventReceiverType = ctx.frame.className;
        ctx.frame.locals["__aster_cn_event_target"] =
            ctx.frame.eventReceiverType;
        ctx.frame.locals["__aster_cn_this"] = ctx.frame.className;
    }
    for (const auto& param : params) ctx.frame.locals[param.first] = param.second;
    ctx.inFrame = true;
    scanJavaSpills(ctx, block.body);
    fn.body = lowerStmts(ctx, block.body);
    appendFallthroughReturn(ctx, fn, returnTypeName, block.pos);
    ctx.frame = std::move(saved);
    ctx.inFrame = savedInFrame;
    ctx.result.functions.push_back(std::move(fn));
    ++ctx.result.methodCount;
    return symbol;
}

// ---------------------------------------------------------------------------
// T-07 属性读写器
// ---------------------------------------------------------------------------

void tLowerPropertyAccessors(TLoweringContext& ctx, const TClassDecl& cls) {
    std::string owner = registryNameOf(ctx, cls);
    auto it = ctx.classes.find(owner);
    if (it == ctx.classes.end()) return;
    TClassInfo copy = it->second;
    for (const auto& entry : copy.props)
        lowerPropBody(ctx, copy, entry.second);
}

// ---------------------------------------------------------------------------
// T-08 接口等价形态 (S4-AT-4 (a))
// ---------------------------------------------------------------------------

void tLowerInterfaceEquivalent(TLoweringContext& ctx, const TClassDecl& cls) {
    std::string owner = registryNameOf(ctx, cls);
    // Explicit form: a base naming an interface, plus transitional
    // @前缀代码/@后缀代码 carrying extends/implements/abstract/final.
    // Lowering records the relation for P4 binding/DEX and produces
    // no classic AST; the 21 library sites are rewritten per-site
    // during migration, not silently dropped here.
    if (cls.hasBase) {
        std::string base = renderTypeName(cls.base);
        if (!ctx.classes.count(baseTypeNameView(base)))
            ctx.binding("interface-relation", owner, "",
                        "extends " + base, cls.pos);
    }
    for (const auto& ann : cls.annotations) {
        if (ann.name != "前缀代码" && ann.name != "后缀代码") continue;
        std::string text = annArgText(ann);
        if (text.find("implements") != std::string::npos ||
            text.find("extends") != std::string::npos ||
            text.find("abstract") != std::string::npos ||
            text.find("final") != std::string::npos)
            ctx.binding("interface-relation", owner, "",
                        "@" + ann.name + "(\"" + text + "\")", ann.pos);
    }
}

// ---------------------------------------------------------------------------
// T-06 布局
// ---------------------------------------------------------------------------

// @布局配置 long-text table form (webpage template):
//   @布局配置([[根布局=真,布局方向="横向"]])
//   @布局配置([[父布局=弹性布局1,内容="测试"]])
// The table is text, not a {..} literal; parse it into the same
// entries @组件配置 carries. Values: text, 真/假, integers,
// decimals, and bare names （父布局 variable / enum-like). A
// malformed entry fails by name, never silently dropped.
std::vector<TTableEntry> parseLayoutTextTable(const std::string& text,
                                              const TNodePos& pos) {
    auto trim = [](std::string s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string();
        size_t e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    };
    std::vector<std::string> parts;
    std::string cur;
    bool inString = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (inString) {
            cur += c;
            if (c == '\\' && i + 1 < text.size()) cur += text[++i];
            else if (c == '"') inString = false;
        } else if (c == '"') {
            inString = true;
            cur += c;
        } else if (c == ',') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (inString)
        fail(pos, "@布局配置 table has an unterminated text value: " +
                      text);
    if (!trim(cur).empty()) parts.push_back(cur);
    std::vector<TTableEntry> entries;
    for (const std::string& part : parts) {
        std::string item = trim(part);
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq == std::string::npos)
            fail(pos, "@布局配置 entry '" + item +
                          "' is not key=value; refusing to drop it");
        TTableEntry entry;
        entry.pos = pos;
        entry.name = trim(item.substr(0, eq));
        if (!entry.name.empty() && entry.name[0] == '$') {
            entry.isParentLayoutProp = true;
            entry.name = trim(entry.name.substr(1));
        }
        std::string raw = trim(item.substr(eq + 1));
        if (entry.name.empty() || raw.empty())
            fail(pos, "@布局配置 entry '" + item +
                          "' has an empty key or value");
        auto value = makeTNode<TExpr>();
        value->pos = pos;
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
            value->kind = TExprKind::Literal;
            value->literalKind = TLiteralKind::String;
            value->literalText = raw;
            std::string decoded;
            for (size_t i = 1; i + 1 < raw.size(); ++i) {
                if (raw[i] == '\\' && i + 2 < raw.size()) {
                    char n = raw[++i];
                    decoded += n == 'n' ? '\n' : n == 't' ? '\t' : n;
                } else {
                    decoded += raw[i];
                }
            }
            value->literalValue = decoded;
        } else if (raw == "真" || raw == "假" || raw == "true" ||
                   raw == "false") {
            value->kind = TExprKind::Literal;
            value->literalKind = TLiteralKind::Bool;
            value->literalText = raw;
            value->literalValue = raw;
        } else if (raw.find_first_not_of("-0123456789") ==
                   std::string::npos) {
            if (raw[0] == '-') {
                value->kind = TExprKind::Unary;
                value->op = "-";
                auto inner = makeTNode<TExpr>();
                inner->kind = TExprKind::Literal;
                inner->literalKind = TLiteralKind::Int;
                inner->literalText = raw.substr(1);
                inner->pos = pos;
                value->object = inner;
            } else {
                value->kind = TExprKind::Literal;
                value->literalKind = TLiteralKind::Int;
                value->literalText = raw;
            }
        } else if (raw.find_first_not_of("-0123456789.") ==
                       std::string::npos &&
                   raw.find('.') != std::string::npos) {
            value->kind = TExprKind::Literal;
            value->literalKind = TLiteralKind::Double;
            value->literalText = raw;
        } else {
            value->kind = TExprKind::Name;
            value->name = raw;
        }
        entry.value = value;
        entries.push_back(entry);
    }
    return entries;
}

std::vector<Stmt> tLowerLayout(TLoweringContext& ctx, const TClassDecl& cls,
                               const TFieldDecl& field) {
    std::string owner = registryNameOf(ctx, cls);
    std::vector<Stmt> out;
    const TAnnotation* config = findAnn(field.annotations, "组件配置");
    if (!config) config = findAnn(field.annotations, "布局配置");
    if (!config) return out;
    std::string fieldType =
        field.hasType ? renderTypeName(field.type) : "";
    std::string parentVariable;
    bool isRoot = false;
    for (const auto& arg : config->args) {
        if (arg.name == "父布局") parentVariable = renderExprText(arg.value);
        if (arg.name == "根布局")
            isRoot = renderExprText(arg.value) == "真" ||
                     renderExprText(arg.value) == "true";
    }
    // Entries from the {..} table (@组件配置) or the long-text
    // table (@布局配置). 根布局/父布局 entries inside the table
    // are the root/parent markers, not property applications.
    std::vector<TTableEntry> entries;
    if (!config->args.empty() && config->args[0].value) {
        const TExprPtr& first = config->args[0].value;
        if (first->kind == TExprKind::Table) {
            entries = first->tableEntries;
        } else if (first->kind == TExprKind::Literal &&
                   (first->literalKind == TLiteralKind::String ||
                    first->literalKind == TLiteralKind::LongString)) {
            entries = parseLayoutTextTable(first->literalValue,
                                           config->pos);
        } else {
            fail(config->pos,
                 "@" + config->name +
                     " argument is neither a {..} property table nor "
                     "a long-text [[key=value,...]] table; refusing "
                     "to drop it");
        }
    }
    std::vector<TTableEntry> propertyEntries;
    for (const auto& entry : entries) {
        if (entry.name == "根布局" && !entry.isParentLayoutProp) {
            std::string v = renderExprText(entry.value);
            isRoot = v == "真" || v == "true";
        } else if (entry.name == "父布局" &&
                   !entry.isParentLayoutProp) {
            parentVariable = renderExprText(entry.value);
        } else {
            propertyEntries.push_back(entry);
        }
    }
    TLoweringContext::Frame saved = std::move(ctx.frame);
    ctx.frame = TLoweringContext::Frame{};
    ctx.frame.className = owner;
    ctx.frame.methodName = "布局初始化";
    ctx.frame.locals["__aster_cn_this"] = owner;
    // The component/parent are instance fields of the owner, not
    // locals; name resolution must reach the field branch below.
    auto fieldAccess = [&](const std::string& name) {
        E access = mkExpr(Expr::Field, field.pos);
        access->a = mkVar("__aster_cn_init_object", field.pos);
        access->name = name;
        return access;
    };
    if (!parentVariable.empty()) {
        // Parent layout variable type from the owning class's fields.
        if (const TFieldInfo* parent =
                findField(ctx, owner, parentVariable))
            ctx.frame.locals["__aster_cn_parent_type"] = parent->typeName;
    }
    {
        for (const auto& entry : propertyEntries) {
            TLayoutRecord record;
            record.ownerClass = owner;
            record.variable = field.name;
            record.property = entry.name;
            record.isParentProp = entry.isParentLayoutProp;
            record.isRoot = isRoot;
            record.parentVariable = parentVariable;
            record.valueText = renderExprText(entry.value);
            // Width/height keep the .t encoding verbatim: -1 fill,
            // -2 wrap (S4-AT-10 (a) / S4-DES-3 (b)).
            if (entry.value && entry.value->kind == TExprKind::Literal &&
                entry.value->literalKind == TLiteralKind::Int) {
                bool ok = false;
                record.intValue = parseIntLiteral(*entry.value, ok);
                record.hasIntValue = ok;
            } else if (entry.value &&
                       entry.value->kind == TExprKind::Unary &&
                       entry.value->op == "-" && entry.value->object &&
                       entry.value->object->kind == TExprKind::Literal) {
                bool ok = false;
                record.intValue = -parseIntLiteral(*entry.value->object, ok);
                record.hasIntValue = ok;
            }
            ctx.result.layouts.push_back(record);
            Stmt stmt = mkStmt(Stmt::Expr, field.pos);
            if (entry.isParentLayoutProp) {
                // $权重 -> 父布局.权重(组件, 值) (@布局属性 method).
                std::string parentType =
                    ctx.frame.locals.count("__aster_cn_parent_type")
                        ? ctx.frame.locals["__aster_cn_parent_type"]
                        : "";
                const TMethodInfo* method =
                    findMethod(ctx, parentType, entry.name, 2);
                if (method) {
                    TMethodInfo copy = *method;
                    TExprPtr parentExpr = makeTNode<TExpr>();
                    parentExpr->kind = TExprKind::Name;
                    parentExpr->name = parentVariable;
                    parentExpr->pos = field.pos;
                    TExprPtr selfExpr = makeTNode<TExpr>();
                    selfExpr->kind = TExprKind::Name;
                    selfExpr->name = field.name;
                    selfExpr->pos = field.pos;
                    TCallArg componentArg;
                    componentArg.expr = selfExpr;
                    TCallArg valueArg;
                    valueArg.expr = entry.value;
                    stmt.expr = callMethod(ctx, copy, parentExpr,
                                           {componentArg, valueArg},
                                           field.pos, true);
                } else {
                    ctx.unresolved(field.pos, "layout property '" +
                                                  entry.name + "' on '" +
                                                  parentType + "'");
                    std::string symbol = "__aster_cn_t_unresolved_" +
                                         hexPart(parentType + "." +
                                                 entry.name);
                    Ty valueTy = entry.value &&
                                         entry.value->kind == TExprKind::Literal &&
                                         entry.value->literalKind == TLiteralKind::String
                                     ? Ty::string()
                                     : Ty::I32;
                    ensureExternal(ctx, symbol, {Ty::Ptr, Ty::Ptr, valueTy},
                                   Ty::Void, entry.name);
                    E call = mkCall(symbol, field.pos);
                    call->args.push_back(findField(ctx, owner, parentVariable) ? fieldAccess(parentVariable) : mkNum(0, field.pos));
                    call->args.push_back(fieldAccess(field.name));
                    call->args.push_back(lowerExpr(ctx, entry.value));
                    stmt.expr = std::move(call);
                }
            } else if (const TPropInfo* prop =
                           findProp(ctx, fieldType, entry.name, false)) {
                // U-06-3: property writer wins over a plain field.
                E call = mkCall(prop->symbol, field.pos);
                call->sourceName = entry.name;
                call->args.push_back(castReceiverToOwner(
                    ctx, prop->owner, fieldType,
                    fieldAccess(field.name), field.pos));
                std::string srcType = typeOfExpr(ctx, entry.value);
                E value = lowerExpr(ctx, entry.value, prop->typeName);
                call->args.push_back(convertValue(
                    ctx, std::move(value), srcType, prop->typeName,
                    field.pos));
                stmt.expr = std::move(call);
            } else if (const TFieldInfo* target =
                           findField(ctx, fieldType, entry.name)) {
                Stmt assign = mkStmt(Stmt::FieldAssign, field.pos);
                E access = mkExpr(Expr::Field, field.pos);
                access->a = fieldAccess(field.name);
                access->name = entry.name;
                assign.idx = std::move(access);
                assign.expr = lowerExpr(ctx, entry.value, target->typeName);
                out.push_back(std::move(assign));
                continue;
            } else {
                ctx.unresolved(field.pos, "layout property '" + entry.name +
                                              "' on '" + fieldType + "'");
                std::string symbol = "__aster_cn_t_unresolved_" +
                                     hexPart(fieldType + "." + entry.name);
                Ty valueTy = entry.value &&
                                     entry.value->kind == TExprKind::Literal &&
                                     entry.value->literalKind == TLiteralKind::String
                                 ? Ty::string()
                                 : Ty::I32;
                ensureExternal(ctx, symbol, {Ty::Ptr, valueTy}, Ty::Void,
                               entry.name);
                E call = mkCall(symbol, field.pos);
                call->args.push_back(fieldAccess(field.name));
                call->args.push_back(lowerExpr(ctx, entry.value));
                stmt.expr = std::move(call);
            }
            out.push_back(std::move(stmt));
        }
    }
    if (isRoot) {
        // U-06-2: root marker is a registration call in the class
        // initializer (P5 layout runtime supplies the primitive).
        ensureExternal(ctx, "__aster_cn_t_layout_set_root", {Ty::Ptr},
                       Ty::Void, "根布局");
        Stmt stmt = mkStmt(Stmt::Expr, field.pos);
        E call = mkCall("__aster_cn_t_layout_set_root", field.pos);
        call->args.push_back(fieldAccess(field.name));
        stmt.expr = std::move(call);
        out.push_back(std::move(stmt));
        TLayoutRecord record;
        record.ownerClass = owner;
        record.variable = field.name;
        record.property = "根布局";
        record.isRoot = true;
        record.parentVariable = parentVariable;
        record.valueText = "真";
        ctx.result.layouts.push_back(record);
    }
    ctx.frame = std::move(saved);
    return out;
}

namespace {

// Effective vtable methods: root-to-leaf, instance non-operator
// methods, overrides replace the slot's implementation (U-01-3:
// every instance method is virtual, as in Java; @虚拟方法/@虚拟事件
// mark the same thing explicitly).
std::vector<std::pair<std::string, TMethodInfo>> effectiveMethods(
    TLoweringContext& ctx, const std::string& className) {
    std::vector<std::string_view> chain;
    std::string_view cur = className;
    SeenSet seen;
    while (!cur.empty() && !chainSeen(seen, cur)) {
        seen.push_back(cur);
        chain.push_back(cur);
        auto it = ctx.classes.find(cur);
        if (it == ctx.classes.end()) break;
        cur = it->second.baseName;
    }
    std::reverse(chain.begin(), chain.end());
    std::vector<std::pair<std::string, TMethodInfo>> slots;
    std::map<std::string, size_t> slotIndex;
    for (const auto& owner : chain) {
        auto cls = ctx.classes.find(owner);
        if (cls == ctx.classes.end()) continue;
        for (const auto& entry : cls->second.methods) {
            for (const auto& method : entry.second) {
                if (method.isStatic || method.isOperator ||
                    method.codeMember)
                    continue;
                auto existing = slotIndex.find(entry.first);
                if (existing == slotIndex.end()) {
                    slotIndex[entry.first] = slots.size();
                    slots.push_back({entry.first, method});
                } else {
                    slots[existing->second].second = method;
                }
            }
        }
        // A self-target event handler (事件 被启动() / 事件
        // 本对象:被启动()) overriding a same-named instance
        // method fills that method's vtable slot: the Linux 线程
        // class declares 方法 被启动() as the default body plus
        // 定义事件 被启动(), and a subclass handler is the
        // override the thread entry dispatches to. Only fires
        // where a method and a self handler share a name; the
        // registry/订阅事件 path is untouched.
        for (const auto& handler : cls->second.eventHandlers) {
            if (!handler.target.empty() &&
                handler.target != "本对象" &&
                handler.target != std::string(owner))
                continue;
            auto existing = slotIndex.find(handler.event);
            if (existing == slotIndex.end()) continue;
            TMethodInfo info = slots[existing->second].second;
            info.decl = nullptr;
            info.codeMember = false;
            info.owner = std::string(owner);
            info.symbol = handler.symbol;
            slots[existing->second].second = std::move(info);
        }
    }
    return slots;
}

void lowerStaticGlobals(TLoweringContext& ctx, const TClassInfo& cls) {
    for (const auto& entry : cls.fields) {
        const TFieldInfo& field = entry.second;
        if (!field.isStatic) continue;
        if (!ctx.globalNames.insert(field.globalName)) continue;
        Global global;
        global.name = field.globalName;
        global.sourceName = entry.first;
        global.isConst = field.isConst;
        std::string typeName = field.typeName;
        if (typeName.empty() && field.decl && field.decl->hasInit) {
            TLoweringContext::Frame saved = std::move(ctx.frame);
            ctx.frame = TLoweringContext::Frame{};
            ctx.frame.className = cls.name;
            typeName = typeOfExpr(ctx, field.decl->init);
            ctx.frame = std::move(saved);
        }
        global.ty = resolveTy(ctx, typeName,
                              field.decl ? field.decl->pos : field.pos);
        global.align = tyAlign(global.ty);
        global.isBool = global.ty == Ty::Bool;
        if (field.decl && field.decl->hasInit && field.decl->init) {
            const TExprPtr& init = field.decl->init;
            bool folded = false;
            if (init->kind == TExprKind::Literal) {
                if (init->literalKind == TLiteralKind::Int ||
                    init->literalKind == TLiteralKind::Long) {
                    bool ok = false;
                    int64_t value = parseIntLiteral(*init, ok);
                    if (ok) {
                        global.init = static_cast<int32_t>(value);
                        global.wideInit = static_cast<uint64_t>(value);
                        folded = true;
                    }
                } else if (init->literalKind == TLiteralKind::Bool) {
                    global.init = (init->literalValue == "真" ||
                                   init->literalText == "真" ||
                                   init->literalText == "true")
                                      ? 1
                                      : 0;
                    folded = true;
                }
            }
            if (!folded) {
                TLoweringContext::Frame saved = std::move(ctx.frame);
                ctx.frame = TLoweringContext::Frame{};
                ctx.frame.className = cls.name;
                ctx.frame.isStatic = true;
                ctx.frame.locals["__aster_cn_this"] = cls.name;
                std::string srcType = typeOfExpr(ctx, init);
                E value = lowerExpr(ctx, init, typeName);
                global.initExpr = convertValue(
                    ctx, std::move(value), srcType, typeName,
                    field.decl ? field.decl->pos : field.pos);
                global.runtimeInit = true;
                ctx.frame = std::move(saved);
            }
        } else if (isStringTypeName(baseTypeNameView(typeName))) {
            E value = mkExpr(Expr::String,
                             field.decl ? field.decl->pos : field.pos);
            value->name = internString(ctx, "");
            value->isStringValue = true;
            global.initExpr = std::move(value);
            global.runtimeInit = true;
        }
        // A runtime-initialized const is assigned once by
        // __aster_init; sema rejects assignment to a const global,
        // so constness is enforced at .t lowering instead.
        if (global.runtimeInit) global.isConst = false;
        ctx.result.globals.push_back(std::move(global));
    }
}

void lowerClassInternal(TLoweringContext& ctx, const std::string& owner) {
    auto it = ctx.classes.find(owner);
    if (it == ctx.classes.end() || it->second.bodiesLowered) return;
    it->second.bodiesLowered = true;
    segNoteClass(ctx, owner);
    if (it->second.decl && !it->second.decl->sourceFile.empty())
        ctx.currentFile = it->second.decl->sourceFile;
    TClassInfo cls = it->second;
    if (!cls.isGenericTemplate &&
        cls.baseName.find('<') != std::string::npos)
        resolveTy(ctx, cls.baseName, cls.decl->pos);
    if (cls.isGenericTemplate) {
        ctx.note("generic template '" + owner +
                 "' not instantiated; no code emitted (T-03)");
        return;
    }
    // Struct layout (T-01): vptr first, base fields flattened in
    // order, then own instance fields. layoutStruct fills offsets.
    if (!cls.isProxy && cls.valueTypeName.empty() && cls.sid >= 0 &&
        !cls.structLaidOut) {
        StructDef definition;
        definition.name = owner;
        bool hasBaseFields = false;
        if (!cls.baseName.empty()) {
            auto base = ctx.classes.find(cls.baseName);
            if (base != ctx.classes.end() && base->second.sid >= 0) {
                if (!base->second.structLaidOut)
                    lowerClassInternal(ctx, cls.baseName);
                definition.fields =
                    g_structs[static_cast<size_t>(base->second.sid)].fields;
                hasBaseFields = true;
            }
        }
        if (!hasBaseFields) {
            StructField vptr{};
            vptr.name = "__aster_cn_vptr";
            vptr.ty = Ty::Ptr;
            vptr.cnOwnerClassId = cls.sid;
            vptr.cnSourceFile = ctx.program ? ctx.program->sourceFile : "";
            definition.fields.push_back(std::move(vptr));
        }
        std::set<std::string> fieldNames;
        for (const auto& field : definition.fields)
            fieldNames.insert(field.name);
        for (const auto& entry : cls.fields) {
            const TFieldInfo& field = entry.second;
            if (field.isStatic) continue;
            if (!fieldNames.insert(entry.first).second) {
                // Java field hiding: an @code field may shadow a
                // base-class field of the same name (WiFi管理器.
                // context over 窗口组件.context), and a .t field may
                // shadow a base @code field. One storage slot is
                // shared until P7 gives the Java field its own;
                // recorded, not silent. .t-over-.t stays an error.
                const TFieldInfo* baseField =
                    cls.baseName.empty()
                        ? nullptr
                        : findField(ctx, cls.baseName, entry.first);
                if (field.codeMember ||
                    (baseField && baseField->codeMember)) {
                    ctx.note("field '" + entry.first + "' in '" +
                             owner +
                             "' hides a base-class field; one "
                             "storage slot shared until P7 @code "
                             "degradation");
                    continue;
                }
                fail(field.decl ? field.decl->pos : field.pos,
                     "duplicate field '" + entry.first +
                         "' in class '" + owner + "'");
            }
            StructField native{};
            native.name = entry.first;
            native.cnVisibility = field.hidden ? 1 : 0; // AN-4
            native.cnOwnerClassId = cls.sid;
            native.cnSourceFile = ctx.program ? ctx.program->sourceFile : "";
            if (field.decl && field.decl->hasType &&
                !field.decl->type.arrayDims.empty() &&
                field.decl->type.arrayDims[0].hasSize &&
                field.decl->type.arrayDims[0].size &&
                field.decl->type.arrayDims[0].size->kind ==
                    TExprKind::Literal) {
                bool ok = false;
                int64_t count =
                    parseIntLiteral(*field.decl->type.arrayDims[0].size, ok);
                if (!ok || count <= 0)
                    fail(field.decl->pos, "array field size must be a "
                                          "positive constant");
                std::string elem = elemTypeName(field.typeName);
                native.ty = resolveTy(ctx, elem, field.decl->pos);
                native.len = static_cast<uint32_t>(count);
                native.dims = {native.len};
            } else {
                native.ty = resolveTy(ctx, field.typeName,
                                      field.decl ? field.decl->pos
                                                 : field.pos);
            }
            native.isString = native.ty.isString;
            definition.fields.push_back(std::move(native));
        }
        if (definition.fields.empty()) {
            definition.size = 1;
            definition.align = 1;
        } else {
            Token token{TK::Ident, owner, cls.decl->pos.line,
                        cls.decl->pos.column};
            layoutStruct(definition, token);
        }
        g_structs[static_cast<size_t>(cls.sid)] = definition;
        segNoteStructWrite(ctx, cls.sid, definition);
        ctx.classes[owner].structLaidOut = true;
        segNoteClass(ctx, owner);
        cls.structLaidOut = true;
    }
    lowerStaticGlobals(ctx, cls);
    // Vtable table + thunks + value global (T-01).
    if (!cls.isProxy && cls.valueTypeName.empty() && cls.sid >= 0) {
        auto slots = effectiveMethods(ctx, owner);
        StructDef table;
        table.name = "__aster_cn_class_vtable_" + hexPart(owner);
        // Class-name metadata for 对象.取类名 (Linux 基本库):
        // when 对象 declares 取类名, every vtable carries the
        // class name as its first field, so the polymorphic
        // answer is read off the receiver's actual vptr with no
        // lookup table rooting every class. Programs without
        // that declaration (Android JVM_基本类型 对象 has
        // 取类信息 instead) keep the old layout byte for byte.
        bool classNameSlot = false;
        if (auto objCls = ctx.classes.find("对象");
            objCls != ctx.classes.end() &&
            objCls->second.methods.count("取类名"))
            classNameSlot = true;
        if (classNameSlot) {
            StructField field{};
            field.name = "__aster_cn_class_name";
            field.ty = Ty::Ptr;
            table.fields.push_back(std::move(field));
        }
        for (const auto& slot : slots) {
            StructField field{};
            field.name = "__aster_cn_slot_" + hexPart(slot.first);
            field.ty = Ty::Ptr;
            field.isFunc = true;
            field.funcSig.ret =
                slot.second.async
                    ? Ty::Ptr
                    : slot.second.returnTypeName.empty()
                          ? Ty::Void
                          : resolveTy(ctx, slot.second.returnTypeName,
                                      slot.second.decl
                                          ? slot.second.decl->pos
                                          : slot.second.pos);
            field.funcSig.params.push_back(Ty::Ptr);
            for (const auto& paramType : slot.second.paramTypeNames)
                field.funcSig.params.push_back(
                    resolveTy(ctx, paramType,
                              slot.second.decl ? slot.second.decl->pos
                                               : slot.second.pos));
            table.fields.push_back(std::move(field));
        }
        int tableSid = static_cast<int>(g_structs.size());
        if (table.fields.empty()) {
            table.size = 1;
            table.align = 1;
        } else {
            Token token{TK::Ident, table.name, cls.decl->pos.line,
                        cls.decl->pos.column};
            layoutStruct(table, token);
        }
        g_structs.push_back(table);
        segNoteStructWrite(ctx, tableSid, table);
        g_structIndex[table.name] = tableSid;
        segNoteStructIndex(ctx, table.name, tableSid);
        ctx.classes[owner].vtableSid = tableSid;
        std::string valueName =
            "__aster_cn_class_vtable_value_" + hexPart(owner);
        ctx.classes[owner].vtableGlobal = valueName;
        segNoteClass(ctx, owner);
        cls.vtableSid = tableSid;
        cls.vtableGlobal = valueName;
        Global value;
        value.name = valueName;
        value.ty = Ty::ofStruct(tableSid);
        value.align = tyAlign(value.ty);
        // Constant aggregate, not a runtime initializer: each slot is
        // an address-valued .data field (.rela.data -> thunk), the
        // same shape the HAL ops tables use. As a runtimeInit struct
        // literal every vtable was stored by __aster_init, so rooting
        // init (which gc-sections must) rooted every class's thunks
        // and methods and pruning a .t program kept the whole
        // library (template .so: init 58,392 B, 185 vtables, 2,071
        // thunks). As data edges, a vtable keeps its thunks exactly
        // when the class itself is reachable. init=1 forces .data
        // placement so the relocation slots exist in the file.
        value.rawData.assign(table.size, 0);
        value.init = (slots.empty() && !classNameSlot) ? 0 : 1;
        size_t slotIndex = classNameSlot ? 1 : 0;
        if (classNameSlot)
            value.dataRelocs.push_back(
                {table.fields[0].offset, internString(ctx, owner), 0});
        for (const auto& slot : slots) {
            std::string thunkName = "__aster_cn_class_thunk_" +
                                    hexPart(owner) + "_" +
                                    hexPart(slot.first);
            if (ctx.functionNames.insert(thunkName)) {
                Function thunk;
                thunk.name = thunkName;
                thunk.sourceFile =
                    ctx.program ? ctx.program->sourceFile : "";
                thunk.line = cls.decl->pos.line;
                thunk.col = cls.decl->pos.column;
                thunk.retType = slot.second.async
                                    ? Ty::Ptr
                                    : slot.second.returnTypeName.empty()
                                          ? Ty::Void
                                          : resolveTy(
                                                ctx,
                                                slot.second.returnTypeName,
                                                slot.second.decl
                                          ? slot.second.decl->pos
                                          : slot.second.pos);
                thunk.returnPtr = thunk.retType.k == Ty::Ptr;
                thunk.returnBool = thunk.retType == Ty::Bool;
                addParam(thunk, "__aster_cn_vtable_object", Ty::Ptr);
                E call = mkCall(slot.second.symbol, cls.decl->pos);
                auto methodOwner = ctx.classes.find(slot.second.owner);
                E receiver = mkVar("__aster_cn_vtable_object", cls.decl->pos);
                if (methodOwner != ctx.classes.end() &&
                    methodOwner->second.sid >= 0)
                    receiver = mkCast(
                        std::move(receiver),
                        Ty::ptrTo(methodOwner->second.sid), cls.decl->pos);
                call->args.push_back(std::move(receiver));
                for (size_t i = 0; i < slot.second.paramTypeNames.size();
                     ++i) {
                    std::string argName =
                        "__aster_cn_vtable_arg_" + std::to_string(i);
                    addParam(thunk, argName,
                             resolveTy(ctx, slot.second.paramTypeNames[i],
                                       slot.second.decl
                                           ? slot.second.decl->pos
                                           : slot.second.pos));
                    call->args.push_back(mkVar(argName, cls.decl->pos));
                }
                if (thunk.retType == Ty::Void) {
                    Stmt invoke = mkStmt(Stmt::Expr, cls.decl->pos);
                    invoke.expr = std::move(call);
                    thunk.body.push_back(std::move(invoke));
                    thunk.body.push_back(mkStmt(Stmt::Return, cls.decl->pos));
                } else {
                    Stmt ret = mkStmt(Stmt::Return, cls.decl->pos);
                    ret.expr = std::move(call);
                    thunk.body.push_back(std::move(ret));
                }
                ctx.result.functions.push_back(std::move(thunk));
            }
            value.dataRelocs.push_back(
                {table.fields[slotIndex].offset, thunkName, 0});
            ++slotIndex;
        }
        ctx.globalNames.insert(valueName);
        ctx.result.globals.push_back(std::move(value));
    }
    // Method bodies, property accessors, event blocks.
    for (const auto& entry : cls.methods)
        for (const auto& method : entry.second)
            lowerMethodBody(ctx, cls, method);
    for (const auto& entry : cls.props)
        lowerPropBody(ctx, cls, entry.second);
    auto pending = ctx.pendingEventBlocks.find(owner);
    if (pending != ctx.pendingEventBlocks.end()) {
        std::vector<const TEventBlock*> blocks = pending->second;
        for (const TEventBlock* block : blocks)
            tLowerEventBlock(ctx, cls.decl, *block, owner);
    }
    // Layout fields (@组件配置 / @布局配置): initializer
    // statements are folded into the class initializer by the
    // constructor lowering.
    for (const auto& member : cls.decl->members) {
        if (member.kind != TMemberKind::Field) continue;
        if (!hasAnn(member.field.annotations, "组件配置") &&
            !hasAnn(member.field.annotations, "布局配置"))
            continue;
        auto stmts = tLowerLayout(ctx, *cls.decl, member.field);
        segNoteLayout(ctx, owner, stmts);
        auto& slot = ctx.layoutStmts[owner];
        for (auto& stmt : stmts) slot.push_back(std::move(stmt));
        ctx.classes[owner].ctorNeeded = true;
        segNoteClass(ctx, owner);
    }
}

void ensureArena(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.arenaDeclared) return;
    ctx.arenaDeclared = true;
    // U-02-1 (P3 choice): bump arena, never freed (no GC, T-10).
    // Runtime-gc (2026-12-13): the backing store is no longer a
    // fixed 1 MiB .bss array (the template .so carried 1,048,576 B
    // of .bss for a Toast demo, and a program that allocated past
    // 1 MiB got null). Chunks are mmap'd on demand (64 KiB, or
    // the request rounded up to a page when larger) through the
    // codegen mmap intrinsic -- zero libc, so build-t ELF and
    // build-t-apk share the path, and the kernel zero-fills each
    // chunk, preserving the arena zero-fill contract. Overflow
    // now means mmap itself failed, which still answers null,
    // the same failure shape callers already check. The bump
    // pointers are the only .bss left (16 B).
    // Threading (Linux 多线程, 2026-12-20): the bump itself runs
    // under a ticket lock (atomic intrinsics, no libc) in the
    // __aster_cn_t_alloc wrapper below, so concurrent allocation
    // from a 线程 and the main thread cannot hand out overlapping
    // arena. The inner bump is unchanged.
    addPrimitiveGlobal(ctx, "__aster_cn_t_arena_cur", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_arena_end", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_arena_lock_next", Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_arena_lock_serving",
                       Ty::I32);
    Function alloc;
    alloc.name = "__aster_cn_t_alloc_inner";
    alloc.sourceName = "alloc";
    alloc.retType = Ty::Ptr;
    alloc.returnPtr = true;
    addParam(alloc, "n", Ty::I64);
    auto i64Of = [&](E v) { return mkCast(std::move(v), Ty::I64, pos); };
    auto ptrOf = [&](E v) { return mkCast(std::move(v), Ty::Ptr, pos); };
    // let aligned: i64 = (n + 15) & ~15; if (aligned < 16) aligned = 16;
    alloc.body.push_back(mkLetStmt(
        "__aster_cn_t_aligned", Ty::I64,
        mkBinary(Expr::BitAnd,
                 mkBinary(Expr::Add, mkVar("n", pos), mkNum(15, pos), pos),
                 mkNum(static_cast<uint64_t>(~15LL), pos), pos),
        pos));
    alloc.body.push_back(mkIfStmt(
        mkBinary(Expr::Lt, mkVar("__aster_cn_t_aligned", pos),
                 mkNum(16, pos), pos),
        {mkAssignStmt("__aster_cn_t_aligned", mkNum(16, pos), pos)},
        {}, pos));
    // if (end - cur < aligned) { chunk + mmap }
    // (cur/end start null, so the first allocation always maps.)
    StmtList refill;
    // let chunk: i64 = 65536;
    // if (aligned > 65536) chunk = (aligned + 4095) & ~4095;
    refill.v.push_back(mkLetStmt("__aster_cn_t_chunk", Ty::I64,
                                 mkNum(65536, pos), pos));
    refill.v.push_back(mkIfStmt(
        mkBinary(Expr::Gt, mkVar("__aster_cn_t_aligned", pos),
                 mkNum(65536, pos), pos),
        {mkAssignStmt(
            "__aster_cn_t_chunk",
            mkBinary(Expr::BitAnd,
                     mkBinary(Expr::Add,
                              mkVar("__aster_cn_t_aligned", pos),
                              mkNum(4095, pos), pos),
                     mkNum(static_cast<uint64_t>(~4095LL), pos), pos),
            pos)},
        {}, pos));
    // let p: ptr = __aster_cn_t_mmap(0, chunk, 3, 34, -1, 0);
    // PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS.
    {
        E call = mkCall("__aster_cn_t_mmap", pos);
        call->args.push_back(ptrOf(mkNum(0, pos)));
        call->args.push_back(mkVar("__aster_cn_t_chunk", pos));
        call->args.push_back(mkNum(3, pos));
        call->args.push_back(mkNum(34, pos));
        E neg = mkExpr(Expr::Neg, pos);
        neg->a = mkNum(1, pos);
        call->args.push_back(std::move(neg));
        call->args.push_back(i64Of(mkNum(0, pos)));
        refill.v.push_back(
            mkLetStmt("__aster_cn_t_chunk_ptr", Ty::Ptr,
                      std::move(call), pos));
    }
    // if (i64(p) < 0) return 0;  // mmap answers -errno on failure
    refill.v.push_back(mkIfStmt(
        mkBinary(Expr::Lt,
                 i64Of(mkVar("__aster_cn_t_chunk_ptr", pos)),
                 mkNum(0, pos), pos),
        {mkReturnStmt(ptrOf(mkNum(0, pos)), pos)}, {}, pos));
    refill.v.push_back(mkAssignStmt(
        "__aster_cn_t_arena_cur",
        mkVar("__aster_cn_t_chunk_ptr", pos), pos));
    refill.v.push_back(mkAssignStmt(
        "__aster_cn_t_arena_end",
        ptrOf(mkBinary(Expr::Add,
                       i64Of(mkVar("__aster_cn_t_chunk_ptr", pos)),
                       mkVar("__aster_cn_t_chunk", pos), pos)),
        pos));
    alloc.body.push_back(mkIfStmt(
        mkBinary(Expr::Lt,
                 mkBinary(Expr::Sub,
                          i64Of(mkVar("__aster_cn_t_arena_end", pos)),
                          i64Of(mkVar("__aster_cn_t_arena_cur", pos)),
                          pos),
                 mkVar("__aster_cn_t_aligned", pos), pos),
        std::move(refill), {}, pos));
    // let result: ptr = cur; cur = cur + aligned; return result;
    alloc.body.push_back(mkLetStmt(
        "__aster_cn_t_result", Ty::Ptr,
        mkVar("__aster_cn_t_arena_cur", pos), pos));
    alloc.body.push_back(mkAssignStmt(
        "__aster_cn_t_arena_cur",
        ptrOf(mkBinary(Expr::Add,
                       i64Of(mkVar("__aster_cn_t_arena_cur", pos)),
                       mkVar("__aster_cn_t_aligned", pos), pos)),
        pos));
    alloc.body.push_back(
        mkReturnStmt(mkVar("__aster_cn_t_result", pos), pos));
    ctx.functionNames.insert(alloc.name);
    ctx.result.functions.push_back(std::move(alloc));
    // Ticket-lock wrapper: every arena allocation serializes here.
    Function wrap;
    wrap.name = "__aster_cn_t_alloc";
    wrap.sourceName = "alloc";
    wrap.retType = Ty::Ptr;
    wrap.returnPtr = true;
    addParam(wrap, "n", Ty::I64);
    auto addrOf = [&](const char* global) {
        E addr = mkExpr(Expr::AddrOf, pos);
        addr->a = mkVar(global, pos);
        return addr;
    };
    auto atomicCall = [&](const char* name, ExprList args) {
        return mkCallArgs(name, std::move(args), pos);
    };
    wrap.body.push_back(mkLetStmt(
        "__aster_cn_t_ticket", Ty::I32,
        mkBinary(Expr::Sub,
                 atomicCall("atomic_add_fetch_i32",
                            ExprList(addrOf(
                                         "__aster_cn_t_arena_lock_"
                                         "next"),
                                     mkNum(1, pos))),
                 mkNum(1, pos), pos),
        pos));
    {
        Stmt spin = mkStmt(Stmt::While, pos);
        spin.expr = mkBinary(
            Expr::Ne,
            atomicCall("atomic_load_i32",
                       ExprList(addrOf(
                           "__aster_cn_t_arena_lock_serving"))),
            mkVar("__aster_cn_t_ticket", pos), pos);
        wrap.body.push_back(std::move(spin));
    }
    {
        E call = mkCall("__aster_cn_t_alloc_inner", pos);
        call->args.push_back(mkVar("n", pos));
        wrap.body.push_back(mkLetStmt("__aster_cn_t_result", Ty::Ptr,
                                      std::move(call), pos));
    }
    wrap.body.push_back(mkExprStmt(
        atomicCall("atomic_store_i32",
                   ExprList(addrOf("__aster_cn_t_arena_lock_serving"),
                            mkBinary(Expr::Add,
                                     mkVar("__aster_cn_t_ticket", pos),
                                     mkNum(1, pos), pos))),
        pos));
    wrap.body.push_back(
        mkReturnStmt(mkVar("__aster_cn_t_result", pos), pos));
    ctx.functionNames.insert(wrap.name);
    ctx.result.functions.push_back(std::move(wrap));
}

// ---------------------------------------------------------------------------
// P6 batch 2 runtime primitives with true definitions.
//
// .t heap arrays carry a 16-byte header before the elements:
//   [base+0]  magic 0x4153545241525231 ("ASTRARR1")
//   [base+8]  element count (i64)
//   elements start at base+16; the array value is that address.
// Every heap array allocation goes through __aster_cn_t_alloc_array
// (fixed-size declarations, array literals); the arena never frees,
// so the header stays valid for the program's life. A null array
// reads length 0; a pointer whose header magic does not match also
// reads 0 (it is not a .t heap array), never a garbage count.
// 文本 is NUL-terminated UTF-8: __aster_cn_t_str_length is its byte
// length and __aster_cn_str_concat copies both operands into the
// arena (null operand = empty, matching stdlib/aster_std.ast).
// ---------------------------------------------------------------------------

namespace {
constexpr uint64_t kArrayMagic = 0x4153545241525231ULL;

E mkNumL(uint64_t value, const TNodePos& pos) {
    E e = mkNum(value, pos);
    e->suffix = Expr::LSL;
    return e;
}
E indexRead(const std::string& base, int64_t index,
            const TNodePos& pos) {
    E read = mkExpr(Expr::Index, pos);
    read->a = mkVar(base, pos);
    if (index < 0) {
        E neg = mkExpr(Expr::Neg, pos);
        neg->a = mkNum(static_cast<uint64_t>(-index), pos);
        read->b = std::move(neg);
    } else {
        read->b = mkNumL(static_cast<uint64_t>(index), pos);
    }
    return read;
}
Stmt indexStore(const std::string& base, int64_t index, E value,
                const TNodePos& pos) {
    Stmt store = mkStmt(Stmt::FieldAssign, pos);
    E access = mkExpr(Expr::Index, pos);
    access->a = mkVar(base, pos);
    access->b = mkNumL(static_cast<uint64_t>(index), pos);
    store.idx = std::move(access);
    store.expr = std::move(value);
    return store;
}
Stmt returnStmt(E value, const TNodePos& pos) {
    Stmt ret = mkStmt(Stmt::Return, pos);
    ret.expr = std::move(value);
    return ret;
}
Stmt ifReturn(E cond, E value, const TNodePos& pos) {
    Stmt check = mkStmt(Stmt::If, pos);
    check.expr = std::move(cond);
    check.thenBody.push_back(returnStmt(std::move(value), pos));
    return check;
}
E cmpExpr(Expr::Kind kind, E a, E b, const TNodePos& pos) {
    E cmp = mkExpr(kind, pos);
    cmp->a = std::move(a);
    cmp->b = std::move(b);
    return cmp;
}
} // namespace

void ensureAllocArray(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.allocArrayDeclared) return;
    ctx.allocArrayDeclared = true;
    ensureArena(ctx, pos);
    Function fn;
    fn.name = "__aster_cn_t_alloc_array";
    fn.sourceName = "alloc_array";
    fn.retType = Ty::Ptr;
    fn.returnPtr = true;
    addParam(fn, "__aster_cn_t_count", Ty::I64);
    addParam(fn, "__aster_cn_t_elem_size", Ty::I64);
    // let base: ptr<i64> = alloc(16 + count * elem_size);
    Stmt let = mkStmt(Stmt::Let, pos);
    let.name = "__aster_cn_t_base";
    let.ty = tyPtrToElem(Ty::I64);
    let.isPtr = true;
    E alloc = mkCall("__aster_cn_t_alloc", pos);
    E bytes = mkExpr(Expr::Add, pos);
    bytes->a = mkNumL(16, pos);
    E payload = mkExpr(Expr::Mul, pos);
    payload->a = mkVar("__aster_cn_t_count", pos);
    payload->b = mkVar("__aster_cn_t_elem_size", pos);
    bytes->b = std::move(payload);
    alloc->args.push_back(std::move(bytes));
    let.expr = mkCast(std::move(alloc), tyPtrToElem(Ty::I64), pos);
    fn.body.push_back(std::move(let));
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_base", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    fn.body.push_back(
        indexStore("__aster_cn_t_base", 0, mkNumL(kArrayMagic, pos),
                   pos));
    fn.body.push_back(indexStore(
        "__aster_cn_t_base", 1, mkVar("__aster_cn_t_count", pos),
        pos));
    // return (ptr<u8>)base + 16;
    E result = mkExpr(Expr::Add, pos);
    result->a = mkCast(mkVar("__aster_cn_t_base", pos),
                       tyPtrToElem(Ty::U8), pos);
    result->b = mkNum(16, pos); // ptr + i32 byte offset
    fn.body.push_back(
        returnStmt(mkCast(std::move(result), Ty::Ptr, pos), pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}

void ensureArrayLength(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.arrayLengthDeclared) return;
    ctx.arrayLengthDeclared = true;
    Function fn;
    fn.name = "__aster_cn_t_array_length";
    fn.sourceName = "长度";
    fn.retType = Ty::I32;
    addParam(fn, "__aster_cn_t_array", Ty::Ptr);
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_array", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    // let header: ptr<i64> = (ptr<i64>)((ptr<u8>)array - 16);
    // (pointer arithmetic, not a negative index: classic-AST index
    // codegen zero-extends the index)
    Stmt let = mkStmt(Stmt::Let, pos);
    let.name = "__aster_cn_t_header";
    let.ty = tyPtrToElem(Ty::I64);
    let.isPtr = true;
    E back = mkExpr(Expr::Sub, pos);
    back->a = mkCast(mkVar("__aster_cn_t_array", pos),
                     tyPtrToElem(Ty::U8), pos);
    back->b = mkNum(16, pos);
    let.expr = mkCast(std::move(back), tyPtrToElem(Ty::I64), pos);
    fn.body.push_back(std::move(let));
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Ne, indexRead("__aster_cn_t_header", 0, pos),
                mkNumL(kArrayMagic, pos), pos),
        mkNum(0, pos), pos));
    fn.body.push_back(returnStmt(
        mkCast(indexRead("__aster_cn_t_header", 1, pos), Ty::I32,
               pos),
        pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}

void ensureStrLength(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.strLengthDeclared) return;
    ctx.strLengthDeclared = true;
    Function fn;
    fn.name = "__aster_cn_t_str_length";
    fn.sourceName = "长度";
    fn.retType = Ty::I32;
    addParam(fn, "__aster_cn_t_str", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_str", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    // Word-at-a-time scan (bench 2026-12-15: byte loop made
    // 20k appends pay ~200M byte iterations in length alone,
    // 946 ms vs Tiecode 255 ms). Align up byte-wise, then test
    // aligned 8-byte words for a zero byte with the classic
    // (w - 0x0101..) & ~w & 0x8080.. trick; an aligned word
    // never crosses a page, so reading the word that holds the
    // NUL is safe. A byte tail finishes inside that word.
    auto byteAt = [&]() {
        E read = mkExpr(Expr::Index, pos);
        read->a = mkVar("__aster_cn_t_str", pos);
        read->b = mkVar("__aster_cn_t_i", pos);
        return read;
    };
    auto stepI = [&](uint64_t by) {
        return mkAssignStmt(
            "__aster_cn_t_i",
            mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                     mkNum(by, pos), pos),
            pos);
    };
    fn.body.push_back(mkLetStmt("__aster_cn_t_i", Ty::I32,
                                mkNum(0, pos), pos));
    {
        // while (((i64)str + i) & 7) != 0 && str[i] != 0) i++;
        Stmt loop = mkStmt(Stmt::While, pos);
        E unaligned = cmpExpr(
            Expr::Ne,
            mkBinary(Expr::BitAnd,
                     mkBinary(Expr::Add,
                              mkCast(mkVar("__aster_cn_t_str", pos),
                                     Ty::I64, pos),
                              mkVar("__aster_cn_t_i", pos), pos),
                     mkNum(7, pos), pos),
            mkNum(0, pos), pos);
        loop.expr = mkBinary(
            Expr::And, std::move(unaligned),
            cmpExpr(Expr::Ne, byteAt(), mkNum(0, pos), pos), pos);
        loop.thenBody.push_back(stepI(1));
        fn.body.push_back(std::move(loop));
    }
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, byteAt(), mkNum(0, pos), pos),
        mkVar("__aster_cn_t_i", pos), pos));
    {
        // while (haszero(((ptr<i64>)(str + i))[0]) == 0) i += 8;
        auto wordAt = [&]() {
            E read = mkExpr(Expr::Index, pos);
            read->a = mkCast(
                mkBinary(Expr::Add,
                         mkVar("__aster_cn_t_str", pos),
                         mkVar("__aster_cn_t_i", pos), pos),
                tyPtrToElem(Ty::I64), pos);
            read->b = mkNum(0, pos);
            return read;
        };
        E notWord = mkExpr(Expr::BitNot, pos);
        notWord->a = wordAt();
        E hasZero = mkBinary(
            Expr::BitAnd,
            mkBinary(Expr::BitAnd,
                     mkBinary(Expr::Sub, wordAt(),
                              mkNumL(0x0101010101010101ULL, pos),
                              pos),
                     std::move(notWord), pos),
            mkNumL(0x8080808080808080ULL, pos), pos);
        Stmt loop = mkStmt(Stmt::While, pos);
        loop.expr = cmpExpr(Expr::Eq, std::move(hasZero),
                            mkNum(0, pos), pos);
        loop.thenBody.push_back(stepI(8));
        fn.body.push_back(std::move(loop));
    }
    {
        Stmt loop = mkStmt(Stmt::While, pos);
        loop.expr = cmpExpr(Expr::Ne, byteAt(), mkNum(0, pos), pos);
        loop.thenBody.push_back(stepI(1));
        fn.body.push_back(std::move(loop));
    }
    fn.body.push_back(
        returnStmt(mkVar("__aster_cn_t_i", pos), pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}

// Linux 基本库 write primitive: __aster_cn_t_linux_write_text(fd,
// text) writes the whole NUL-terminated UTF-8 text to fd through
// the raw write syscall intrinsic (zero libc, same path build-t
// ELF already uses for mmap), looping over partial writes. Null
// text writes nothing and answers 0; a failed write answers -1.
// Guarded by functionNames (not a segment flag) so incremental
// segment replay, which restores functionNames from the replayed
// functions, stays idempotent without a snapshot-format change.
void ensureLinuxWriteText(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_write_text"))
        return;
    ensureStrLength(ctx, pos);
    Function fn;
    fn.name = "__aster_cn_t_linux_write_text";
    fn.sourceName = "Linux写文本";
    fn.retType = Ty::I32;
    addParam(fn, "__aster_cn_t_fd", Ty::I32);
    addParam(fn, "__aster_cn_t_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_text", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    // let remaining: i32 = __aster_cn_t_str_length(text);
    {
        E len = mkCall("__aster_cn_t_str_length", pos);
        len->args.push_back(mkVar("__aster_cn_t_text", pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_remaining", Ty::I32,
                                    std::move(len), pos));
    }
    fn.body.push_back(mkLetStmt("__aster_cn_t_offset", Ty::I32,
                                mkNum(0, pos), pos));
    // while (remaining > 0) {
    //   let n: i32 = write(fd, text + offset, remaining);
    //   if (n <= 0) return -1;
    //   offset += n; remaining -= n;
    // }
    Stmt loop = mkStmt(Stmt::While, pos);
    loop.expr = cmpExpr(Expr::Gt,
                        mkVar("__aster_cn_t_remaining", pos),
                        mkNum(0, pos), pos);
    {
        E write = mkCall("write", pos);
        write->args.push_back(mkVar("__aster_cn_t_fd", pos));
        E buf = mkExpr(Expr::Add, pos);
        buf->a = mkVar("__aster_cn_t_text", pos);
        buf->b = mkVar("__aster_cn_t_offset", pos);
        write->args.push_back(std::move(buf));
        write->args.push_back(mkVar("__aster_cn_t_remaining", pos));
        loop.thenBody.push_back(mkLetStmt("__aster_cn_t_n", Ty::I32,
                                          std::move(write), pos));
    }
    {
        E neg = mkExpr(Expr::Neg, pos);
        neg->a = mkNum(1, pos);
        loop.thenBody.push_back(ifReturn(
            cmpExpr(Expr::Le, mkVar("__aster_cn_t_n", pos),
                    mkNum(0, pos), pos),
            std::move(neg), pos));
    }
    loop.thenBody.push_back(mkAssignStmt(
        "__aster_cn_t_offset",
        mkBinary(Expr::Add, mkVar("__aster_cn_t_offset", pos),
                 mkVar("__aster_cn_t_n", pos), pos),
        pos));
    loop.thenBody.push_back(mkAssignStmt(
        "__aster_cn_t_remaining",
        mkBinary(Expr::Sub, mkVar("__aster_cn_t_remaining", pos),
                 mkVar("__aster_cn_t_n", pos), pos),
        pos));
    fn.body.push_back(std::move(loop));
    fn.body.push_back(
        returnStmt(mkVar("__aster_cn_t_offset", pos), pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}

// ---------------------------------------------------------------------------
// Linux 基本库 primitives beyond write text (stdlib-t-linux):
// console line input, file read/write/exists/delete/mkdir/rename/
// is-dir/size, wall/monotonic timestamps and millisecond delay.
// Each is a true definition over the raw syscall intrinsics
// (read/openat/close/fstat/faccessat/unlinkat/mkdirat/renameat/
// clock_gettime/nanosleep, asm-generic numbering) plus the arena,
// zero libc. Guarded by functionNames like ensureLinuxWriteText so
// incremental segment replay stays idempotent and a program only
// carries the primitives it actually calls. Text is NUL-terminated
// UTF-8, so a file containing NUL bytes reads back truncated at
// the first NUL (the 文本 representation limit, documented in
// stdlib-t-linux/README.md).
// ---------------------------------------------------------------------------
namespace {
E lxNum(int64_t value, const TNodePos& pos) {
    if (value >= 0) return mkNum(static_cast<uint64_t>(value), pos);
    E neg = mkExpr(Expr::Neg, pos);
    neg->a = mkNum(static_cast<uint64_t>(-value), pos);
    return neg;
}
E lxVar(const char* name, const TNodePos& pos) {
    return mkVar(name, pos);
}
E lxBin(Expr::Kind kind, E a, E b, const TNodePos& pos) {
    return mkBinary(kind, std::move(a), std::move(b), pos);
}
E lxCall(const char* name, ExprList args, const TNodePos& pos) {
    return mkCallArgs(name, std::move(args), pos);
}
E lxAlloc(E size, const TNodePos& pos) {
    return mkCast(lxCall("__aster_cn_t_alloc", ExprList(std::move(size)),
                         pos),
                  tyPtrToElem(Ty::U8), pos);
}
E lxByteAt(const char* buf, E index, const TNodePos& pos) {
    E read = mkExpr(Expr::Index, pos);
    read->a = lxVar(buf, pos);
    read->b = std::move(index);
    return read;
}
Stmt lxByteStore(const char* buf, E index, E value,
                 const TNodePos& pos) {
    Stmt store = mkStmt(Stmt::FieldAssign, pos);
    E access = mkExpr(Expr::Index, pos);
    access->a = lxVar(buf, pos);
    access->b = std::move(index);
    store.idx = std::move(access);
    store.expr = std::move(value);
    return store;
}
E lxFieldAt(const char* buf, Ty elem, int64_t index,
            const TNodePos& pos) {
    E read = mkExpr(Expr::Index, pos);
    read->a = mkCast(lxVar(buf, pos), tyPtrToElem(elem), pos);
    read->b = lxNum(index, pos);
    return read;
}
Stmt lxFieldStore(const char* buf, Ty elem, int64_t index, E value,
                  const TNodePos& pos) {
    Stmt store = mkStmt(Stmt::FieldAssign, pos);
    E access = mkExpr(Expr::Index, pos);
    access->a = mkCast(lxVar(buf, pos), tyPtrToElem(elem), pos);
    access->b = lxNum(index, pos);
    store.idx = std::move(access);
    store.expr = std::move(value);
    return store;
}
Stmt lxWhile(E cond, StmtList body, const TNodePos& pos) {
    Stmt loop = mkStmt(Stmt::While, pos);
    loop.expr = std::move(cond);
    loop.thenBody = std::move(body.v);
    return loop;
}
Stmt lxIf(E cond, StmtList body, const TNodePos& pos) {
    return mkIfStmt(std::move(cond), std::move(body), StmtList(), pos);
}
Stmt lxBreak(const TNodePos& pos) {
    return mkStmt(Stmt::Break, pos);
}
Stmt lxContinue(const TNodePos& pos) {
    return mkStmt(Stmt::Continue, pos);
}
// if (len + 1 >= cap) { new = alloc(cap * 2); cap *= 2;
//   i = 0; while (i < len) { new[i] = buf[i]; i += 1; } buf = new; }
// Scratch vars __aster_cn_t_lx_i / __aster_cn_t_lx_new must be
// declared at function top by the caller.
Stmt lxGrowIfFull(const TNodePos& pos) {
    // Allocate first and only commit cap/buf on success, so an
    // arena failure keeps the old buffer and capacity truthful
    // (read-file then truncates; read-line is OOM-only territory).
    StmtList body;
    body.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_new",
        lxAlloc(lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_cap", pos),
                      lxNum(2, pos), pos),
                pos),
        pos));
    StmtList commit;
    commit.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_cap",
        lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_cap", pos),
              lxNum(2, pos), pos),
        pos));
    commit.v.push_back(
        mkAssignStmt("__aster_cn_t_lx_i", lxNum(0, pos), pos));
    StmtList copy;
    copy.v.push_back(lxByteStore(
        "__aster_cn_t_lx_new", lxVar("__aster_cn_t_lx_i", pos),
        lxByteAt("__aster_cn_t_lx_buf",
                 lxVar("__aster_cn_t_lx_i", pos), pos),
        pos));
    copy.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_i",
        lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
              lxNum(1, pos), pos),
        pos));
    commit.v.push_back(lxWhile(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
              lxVar("__aster_cn_t_lx_len", pos), pos),
        std::move(copy), pos));
    commit.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_new", pos),
        pos));
    body.v.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_new", pos),
              lxNum(0, pos), pos),
        std::move(commit), pos));
    return lxIf(lxBin(Expr::Ge,
                      lxBin(Expr::Add,
                            lxVar("__aster_cn_t_lx_len", pos),
                            lxNum(1, pos), pos),
                      lxVar("__aster_cn_t_lx_cap", pos), pos),
                std::move(body), pos);
}
void lxDeclareBuffer(Function& fn, int64_t cap,
                     const TNodePos& pos) {
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_cap", Ty::I32,
                                lxNum(cap, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_len", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxVar("__aster_cn_t_lx_cap", pos), pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_new",
                                tyPtrToElem(Ty::U8), lxNum(0, pos),
                                pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
}
Function lxFunction(const char* symbol, const char* source, Ty ret) {
    Function fn;
    fn.name = symbol;
    fn.sourceName = source;
    fn.retType = ret;
    fn.returnPtr = ret.k == Ty::Ptr;
    return fn;
}
void lxFinish(TLoweringContext& ctx, Function& fn) {
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}
} // namespace

// Linux读行文本() -> 文本: one line from fd 0, byte at a time so
// nothing past the newline is consumed (the next call reads the
// next line). The trailing \n (and a \r before it) is stripped;
// EOF with no bytes answers the empty text.
void ensureLinuxReadLine(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_read_line"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_read_line",
                             "Linux读行文本", tyPtrToElem(Ty::U8));
    lxDeclareBuffer(fn, 128, pos);
    StmtList loop;
    loop.v.push_back(lxGrowIfFull(pos));
    loop.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_n", Ty::I32,
        lxCall("read",
               ExprList(lxNum(0, pos),
                        lxBin(Expr::Add,
                              lxVar("__aster_cn_t_lx_buf", pos),
                              lxVar("__aster_cn_t_lx_len", pos), pos),
                        lxNum(1, pos)),
               pos),
        pos));
    // EINTR (-4) retries; EOF / error ends the line.
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(-4, pos), pos),
        StmtList(lxContinue(pos)), pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Le, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(0, pos), pos),
        StmtList(lxBreak(pos)), pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq,
              lxByteAt("__aster_cn_t_lx_buf",
                       lxVar("__aster_cn_t_lx_len", pos), pos),
              lxNum(10, pos), pos),
        StmtList(lxBreak(pos)), pos));
    loop.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_len",
        lxBin(Expr::Add, lxVar("__aster_cn_t_lx_len", pos),
              lxNum(1, pos), pos),
        pos));
    fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
        lxNum(0, pos), pos));
    // Strip one trailing \r (CRLF line ending).
    StmtList strip;
    strip.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_len",
        lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_len", pos),
              lxNum(1, pos), pos),
        pos));
    strip.v.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
        lxNum(0, pos), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::And,
              lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_len", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Eq,
                    lxByteAt("__aster_cn_t_lx_buf",
                             lxBin(Expr::Sub,
                                   lxVar("__aster_cn_t_lx_len", pos),
                                   lxNum(1, pos), pos),
                             pos),
                    lxNum(13, pos), pos),
              pos),
        std::move(strip), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}

// Linux读入文本文件(路径) -> 文本: whole file; an unreadable file
// answers the empty text (pair with Linux文件是否存在 to tell
// missing from empty).
void ensureLinuxReadFile(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_read_file"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_read_file",
                             "Linux读入文本文件",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    lxDeclareBuffer(fn, 256, pos);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_fd", Ty::I32,
        lxCall("openat",
               ExprList(lxNum(-100, pos),
                        lxVar("__aster_cn_t_lx_path", pos),
                        lxNum(0, pos), lxNum(0, pos)),
               pos),
        pos));
    {
        StmtList fail;
        fail.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(0, pos), lxNum(0, pos),
                                     pos));
        fail.v.push_back(
            returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
                  lxNum(0, pos), pos),
            std::move(fail), pos));
    }
    StmtList loop;
    loop.v.push_back(lxGrowIfFull(pos));
    loop.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_n", Ty::I32,
        lxCall("read",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxBin(Expr::Add,
                              lxVar("__aster_cn_t_lx_buf", pos),
                              lxVar("__aster_cn_t_lx_len", pos), pos),
                        lxBin(Expr::Sub,
                              lxBin(Expr::Sub,
                                    lxVar("__aster_cn_t_lx_cap",
                                          pos),
                                    lxVar("__aster_cn_t_lx_len",
                                          pos),
                                    pos),
                              lxNum(1, pos), pos)),
               pos),
        pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(-4, pos), pos),
        StmtList(lxContinue(pos)), pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Le, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(0, pos), pos),
        StmtList(lxBreak(pos)), pos));
    loop.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_len",
        lxBin(Expr::Add, lxVar("__aster_cn_t_lx_len", pos),
              lxVar("__aster_cn_t_lx_n", pos), pos),
        pos));
    fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    fn.body.push_back(mkExprStmt(
        lxCall("close", ExprList(lxVar("__aster_cn_t_lx_fd", pos)),
               pos),
        pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
        lxNum(0, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}

// Linux写出文本文件(路径, 内容, 追加) -> 整数 1/0. Flags:
// O_WRONLY|O_CREAT (1|64) plus O_TRUNC (512) or O_APPEND (1024),
// mode 0644 (420). The write itself reuses the write-text loop.
void ensureLinuxWriteFile(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_write_file"))
        return;
    ensureLinuxWriteText(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_write_file",
                             "Linux写出文本文件", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_append", Ty::I32);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_path", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_flags", Ty::I32,
                                lxNum(577, pos), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_append", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_flags",
                              lxNum(1089, pos), pos)),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_fd", Ty::I32,
        lxCall("openat",
               ExprList(lxNum(-100, pos),
                        lxVar("__aster_cn_t_lx_path", pos),
                        lxVar("__aster_cn_t_lx_flags", pos),
                        lxNum(420, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_n", Ty::I32,
        lxCall("__aster_cn_t_linux_write_text",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_text", pos)),
               pos),
        pos));
    fn.body.push_back(mkExprStmt(
        lxCall("close", ExprList(lxVar("__aster_cn_t_lx_fd", pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(returnStmt(lxNum(1, pos), pos));
    lxFinish(ctx, fn);
}

namespace {
// Shared shape for the one-path yes/no primitives:
// return syscall(...) == 0 ? 1 : 0.
void ensureLinuxPathYesNo(TLoweringContext& ctx, const char* symbol,
                          const char* source, const char* syscall,
                          ExprList args, const TNodePos& pos) {
    if (ctx.functionNames.count(symbol)) return;
    Function fn = lxFunction(symbol, source, Ty::I32);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall(syscall, std::move(args), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}
} // namespace

void ensureLinuxFileExists(TLoweringContext& ctx,
                           const TNodePos& pos) {
    // faccessat(AT_FDCWD, path, F_OK, 0)
    ensureLinuxPathYesNo(
        ctx, "__aster_cn_t_linux_file_exists", "Linux文件是否存在",
        "faccessat",
        ExprList(lxNum(-100, pos), lxVar("__aster_cn_t_lx_path", pos),
                 lxNum(0, pos), lxNum(0, pos)),
        pos);
}
void ensureLinuxDeleteFile(TLoweringContext& ctx,
                           const TNodePos& pos) {
    // unlinkat(AT_FDCWD, path, 0)
    ensureLinuxPathYesNo(
        ctx, "__aster_cn_t_linux_delete_file", "Linux删除文件",
        "unlinkat",
        ExprList(lxNum(-100, pos), lxVar("__aster_cn_t_lx_path", pos),
                 lxNum(0, pos)),
        pos);
}
void ensureLinuxMakeDir(TLoweringContext& ctx, const TNodePos& pos) {
    // mkdirat(AT_FDCWD, path, 0777)
    ensureLinuxPathYesNo(
        ctx, "__aster_cn_t_linux_make_dir", "Linux创建目录",
        "mkdirat",
        ExprList(lxNum(-100, pos), lxVar("__aster_cn_t_lx_path", pos),
                 lxNum(511, pos)),
        pos);
}
void ensureLinuxRenameFile(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_rename_file"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_rename_file",
                             "Linux重命名文件", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_old", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_new", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("renameat",
               ExprList(lxNum(-100, pos),
                        lxVar("__aster_cn_t_lx_old", pos),
                        lxNum(-100, pos),
                        lxVar("__aster_cn_t_lx_new", pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

namespace {
// open (O_RDONLY|O_NONBLOCK so a fifo cannot block the stat) +
// fstat into a 128-byte arena buffer; on any failure return
// `fail`. The caller appends the field extraction. struct stat
// (asm-generic): st_mode u32 at +16, st_size i64 at +48.
Function lxStatFunction(TLoweringContext& ctx, const char* symbol,
                        const char* source, Ty ret, int64_t fail,
                        const TNodePos& pos) {
    ensureArena(ctx, pos);
    Function fn = lxFunction(symbol, source, ret);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(128, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(fail, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_fd", Ty::I32,
        lxCall("openat",
               ExprList(lxNum(-100, pos),
                        lxVar("__aster_cn_t_lx_path", pos),
                        lxNum(2048, pos), lxNum(0, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(fail, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("fstat",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos)),
               pos),
        pos));
    fn.body.push_back(mkExprStmt(
        lxCall("close", ExprList(lxVar("__aster_cn_t_lx_fd", pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(fail, pos), pos));
    return fn;
}
} // namespace

void ensureLinuxIsDir(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_is_dir"))
        return;
    Function fn = lxStatFunction(ctx, "__aster_cn_t_linux_is_dir",
                                 "Linux是否为目录", Ty::I32, 0, pos);
    // (st_mode & S_IFMT 0170000) == S_IFDIR 0040000
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxBin(Expr::BitAnd,
                    lxFieldAt("__aster_cn_t_lx_buf", Ty::I32, 4, pos),
                    lxNum(61440, pos), pos),
              lxNum(16384, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}
void ensureLinuxFileSize(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_file_size"))
        return;
    Function fn = lxStatFunction(ctx, "__aster_cn_t_linux_file_size",
                                 "Linux取文件大小", Ty::I64, -1, pos);
    fn.body.push_back(returnStmt(
        lxFieldAt("__aster_cn_t_lx_buf", Ty::I64, 6, pos), pos));
    lxFinish(ctx, fn);
}

// ---------------------------------------------------------------------------
// Linux 基本库 系统操作 primitives (stdlib-t-linux/系统操作.t, plus
// the 文件操作.t directory entries): command-line arguments,
// environment variables, process id / shell command / exit, and
// directory traversal. Zero libc over the private syscall
// intrinsics (getpid 172, getppid 173, clone 220, execve 221,
// wait4 260, exit_group 94, getdents64 61, newfstatat 79).
//
// argc/argv/envp arrive through the synthesized main: codegen
// already reads them off the initial stack when main takes
// parameters, and build-t (src/aster.cpp) gives main the three
// parameters and calls __aster_cn_t_linux_sys_set_args first
// exactly when this state is in the program — a program that
// never touches arguments/environment/exec keeps the parameterless
// main and its exact previous bytes. The environment lives in an
// arena table seeded from the initial envp on first use, so
// set/delete are self-consistent in-process and 执行命令 hands
// the table to the child as its envp (full inheritance of both
// the initial environment and later modifications). Table entries
// seeded from envp point into the initial stack strings (stable
// for the process lifetime, never mutated in place); set replaces
// a slot with a fresh arena "NAME=value" string, delete shifts
// the pointers down. The table runs under a ticket lock (the
// container side table's pattern): get/exists/set/delete and the
// exec clone all take it, so concurrent 线程 access is safe.
// Lock order is environment before arena (set builds its entry
// string before locking; growing the table allocates under the
// lock) and never the reverse. A value pointer handed out by
// get stays valid after unlocking: entries are arena strings,
// never freed and never mutated in place.
// ---------------------------------------------------------------------------
namespace {
E lxEmptyText(TLoweringContext& ctx, const TNodePos& pos) {
    E empty = mkExpr(Expr::String, pos);
    empty->name = internString(ctx, "");
    empty->isStringValue = true;
    return mkCast(std::move(empty), tyPtrToElem(Ty::U8), pos);
}
E lxLiteralText(TLoweringContext& ctx, const char* text,
                const TNodePos& pos) {
    E literal = mkExpr(Expr::String, pos);
    literal->name = internString(ctx, text);
    literal->isStringValue = true;
    return mkCast(std::move(literal), tyPtrToElem(Ty::U8), pos);
}
// ((char**)base)[index] — base is a ptr local/global holding a
// char** (argv, envp, the environment table, a built argv).
// Pointer slots ride as i64, the container primitives' shape:
// an Index store into ptr<ptr<u8>> does not type-check.
E lxTextSlotAt(const char* base, E index, const TNodePos& pos) {
    E read = mkExpr(Expr::Index, pos);
    read->a = mkCast(lxVar(base, pos), tyPtrToElem(Ty::I64), pos);
    read->b = std::move(index);
    return mkCast(std::move(read), tyPtrToElem(Ty::U8), pos);
}
Stmt lxTextSlotStore(const char* base, E index, E value,
                     const TNodePos& pos) {
    Stmt store = mkStmt(Stmt::FieldAssign, pos);
    E access = mkExpr(Expr::Index, pos);
    access->a = mkCast(lxVar(base, pos), tyPtrToElem(Ty::I64), pos);
    access->b = std::move(index);
    store.idx = std::move(access);
    store.expr = mkCast(std::move(value), Ty::I64, pos);
    return store;
}
E lxNullPtr(const TNodePos& pos) {
    return mkCast(lxNum(0, pos), Ty::Ptr, pos);
}
// Ticket lock over a (next, serving) i32 global pair, the
// container side table's pattern (lxLockAcquire below) spelled
// for the system primitives, which are defined earlier in the
// file. Declares the ticket variable; pair with lxTicketRelease.
// Every exit path between acquire and release must pass through
// the release: the locked bodies below are written with a result
// variable and a single exit for exactly that reason.
E lxAddrOfGlobal(const char* global, const TNodePos& pos) {
    E addr = mkExpr(Expr::AddrOf, pos);
    addr->a = mkVar(global, pos);
    return addr;
}
void lxTicketAcquire(StmtList& body, const char* next,
                     const char* serving, const char* ticket,
                     const TNodePos& pos) {
    body.v.push_back(mkLetStmt(
        ticket, Ty::I32,
        lxBin(Expr::Sub,
              lxCall("atomic_add_fetch_i32",
                     ExprList(lxAddrOfGlobal(next, pos),
                              lxNum(1, pos)),
                     pos),
              lxNum(1, pos), pos),
        pos));
    body.v.push_back(lxWhile(
        lxBin(Expr::Ne,
              lxCall("atomic_load_i32",
                     ExprList(lxAddrOfGlobal(serving, pos)), pos),
              lxVar(ticket, pos), pos),
        StmtList(), pos));
}
Stmt lxTicketRelease(const char* serving, const char* ticket,
                     const TNodePos& pos) {
    return mkExprStmt(
        lxCall("atomic_store_i32",
               ExprList(lxAddrOfGlobal(serving, pos),
                        lxBin(Expr::Add, lxVar(ticket, pos),
                              lxNum(1, pos), pos)),
               pos),
        pos);
}
void lxEnvLockAcquire(StmtList& body, const TNodePos& pos) {
    lxTicketAcquire(body, "__aster_cn_t_linux_env_lock_next",
                    "__aster_cn_t_linux_env_lock_serving",
                    "__aster_cn_t_lx_env_ticket", pos);
}
Stmt lxEnvLockRelease(const TNodePos& pos) {
    return lxTicketRelease("__aster_cn_t_linux_env_lock_serving",
                           "__aster_cn_t_lx_env_ticket", pos);
}
void ensureLinuxSysState(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count(
            "__aster_cn_t_linux_sys_set_args"))
        return;
    ensureArena(ctx, pos);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_argc", Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_argv", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_envp", Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_env_table",
                       Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_env_count",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_env_cap", Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_env_ready",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_env_lock_next",
                       Ty::I32);
    addPrimitiveGlobal(ctx,
                       "__aster_cn_t_linux_env_lock_serving",
                       Ty::I32);
    {
        // Called by the synthesized main (build-t) before the
        // entry method, only when this state is present.
        Function fn = lxFunction(
            "__aster_cn_t_linux_sys_set_args", "Linux系统参数",
            Ty::I32);
        addParam(fn, "__aster_cn_t_lx_argc", Ty::I32);
        addParam(fn, "__aster_cn_t_lx_argv", Ty::Ptr);
        addParam(fn, "__aster_cn_t_lx_envp", Ty::Ptr);
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_argc",
            lxVar("__aster_cn_t_lx_argc", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_argv",
            lxVar("__aster_cn_t_lx_argv", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_envp",
            lxVar("__aster_cn_t_lx_envp", pos), pos));
        fn.body.push_back(returnStmt(lxNum(0, pos), pos));
        lxFinish(ctx, fn);
    }
    {
        // Seed the environment table from the initial envp.
        // Answers 1 when the table is usable, 0 on arena failure
        // (ready stays clear so a later call retries). Caller
        // holds the environment ticket lock.
        Function fn = lxFunction("__aster_cn_t_linux_env_init",
                                 "Linux环境初始化", Ty::I32);
        fn.body.push_back(ifReturn(
            lxBin(Expr::Ne,
                  lxVar("__aster_cn_t_linux_env_ready", pos),
                  lxNum(0, pos), pos),
            lxNum(1, pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_count",
                                    Ty::I32, lxNum(0, pos), pos));
        {
            StmtList scan;
            scan.v.push_back(lxWhile(
                lxBin(Expr::Ne,
                      lxTextSlotAt(
                          "__aster_cn_t_linux_envp",
                          lxVar("__aster_cn_t_lx_count", pos), pos),
                      lxNum(0, pos), pos),
                StmtList(mkAssignStmt(
                    "__aster_cn_t_lx_count",
                    lxBin(Expr::Add,
                          lxVar("__aster_cn_t_lx_count", pos),
                          lxNum(1, pos), pos),
                    pos)),
                pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Ne,
                      lxVar("__aster_cn_t_linux_envp", pos),
                      lxNum(0, pos), pos),
                std::move(scan), pos));
        }
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_cap", Ty::I32,
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_count", pos),
                  lxNum(16, pos), pos),
            pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_table", Ty::Ptr,
            mkCast(lxAlloc(
                       lxBin(Expr::Mul,
                             lxBin(Expr::Add,
                                   lxVar("__aster_cn_t_lx_cap",
                                         pos),
                                   lxNum(1, pos), pos),
                             lxNum(8, pos), pos),
                       pos),
                   Ty::Ptr, pos),
            pos));
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_table", pos),
                  lxNum(0, pos), pos),
            lxNum(0, pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                    lxNum(0, pos), pos));
        {
            StmtList copy;
            copy.v.push_back(lxTextSlotStore(
                "__aster_cn_t_lx_table",
                lxVar("__aster_cn_t_lx_i", pos),
                lxTextSlotAt("__aster_cn_t_linux_envp",
                             lxVar("__aster_cn_t_lx_i", pos), pos),
                pos));
            copy.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_i",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos));
            fn.body.push_back(lxWhile(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                      lxVar("__aster_cn_t_lx_count", pos), pos),
                std::move(copy), pos));
        }
        fn.body.push_back(lxTextSlotStore(
            "__aster_cn_t_lx_table",
            lxVar("__aster_cn_t_lx_count", pos), lxNum(0, pos),
            pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_lx_table", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_count",
            lxVar("__aster_cn_t_lx_count", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_cap",
            lxVar("__aster_cn_t_lx_cap", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_ready", lxNum(1, pos), pos));
        fn.body.push_back(returnStmt(lxNum(1, pos), pos));
        lxFinish(ctx, fn);
    }
    {
        // Index of NAME in the environment table, or -1. An empty
        // name never matches; a name containing '=' cannot match
        // either (the scan stops at the entry's '='). Caller
        // holds the environment ticket lock; the index is only
        // meaningful until the lock is released.
        Function fn = lxFunction("__aster_cn_t_linux_env_find",
                                 "Linux环境查找", Ty::I32);
        addParam(fn, "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8));
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_name", pos),
                  lxNum(0, pos), pos),
            lxNum(-1, pos), pos));
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq,
                  lxByteAt("__aster_cn_t_lx_name", lxNum(0, pos),
                           pos),
                  lxNum(0, pos), pos),
            lxNum(-1, pos), pos));
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq,
                  lxCall("__aster_cn_t_linux_env_init",
                         ExprList(), pos),
                  lxNum(0, pos), pos),
            lxNum(-1, pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                    lxNum(0, pos), pos));
        StmtList loop;
        loop.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_entry", tyPtrToElem(Ty::U8),
            lxTextSlotAt("__aster_cn_t_linux_env_table",
                         lxVar("__aster_cn_t_lx_i", pos), pos),
            pos));
        loop.v.push_back(mkLetStmt("__aster_cn_t_lx_j", Ty::I32,
                                   lxNum(0, pos), pos));
        auto entryByte = [&]() {
            return lxByteAt("__aster_cn_t_lx_entry",
                            lxVar("__aster_cn_t_lx_j", pos), pos);
        };
        auto nameByte = [&]() {
            return lxByteAt("__aster_cn_t_lx_name",
                            lxVar("__aster_cn_t_lx_j", pos), pos);
        };
        loop.v.push_back(lxWhile(
            lxBin(Expr::And,
                  lxBin(Expr::And,
                        lxBin(Expr::Ne, entryByte(), lxNum(0, pos),
                              pos),
                        lxBin(Expr::Ne, entryByte(), lxNum(61, pos),
                              pos),
                        pos),
                  lxBin(Expr::And,
                        lxBin(Expr::Ne, nameByte(), lxNum(0, pos),
                              pos),
                        lxBin(Expr::Eq, entryByte(), nameByte(),
                              pos),
                        pos),
                  pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_j",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_j", pos),
                      lxNum(1, pos), pos),
                pos)),
            pos));
        loop.v.push_back(ifReturn(
            lxBin(Expr::And,
                  lxBin(Expr::Eq, entryByte(), lxNum(61, pos), pos),
                  lxBin(Expr::Eq, nameByte(), lxNum(0, pos), pos),
                  pos),
            lxVar("__aster_cn_t_lx_i", pos), pos));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_linux_env_count", pos), pos),
            std::move(loop), pos));
        fn.body.push_back(returnStmt(lxNum(-1, pos), pos));
        lxFinish(ctx, fn);
    }
}
} // namespace

// Linux取参数个数() -> 整数: argc, program name included. 0 when
// the entry never handed the arguments over (a shared-library /
// APK build, where no synthesized main runs).
void ensureLinuxArgCount(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_arg_count"))
        return;
    ensureLinuxSysState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_arg_count",
                             "Linux取参数个数", Ty::I32);
    fn.body.push_back(returnStmt(
        lxVar("__aster_cn_t_linux_argc", pos), pos));
    lxFinish(ctx, fn);
}

// Linux取参数(索引) -> 文本: argv[索引] as the kernel handed it
// over; out of range answers the empty text.
void ensureLinuxArgAt(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_arg_at"))
        return;
    ensureLinuxSysState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_arg_at",
                             "Linux取参数", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_index", Ty::I32);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_index", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_index", pos),
                    lxVar("__aster_cn_t_linux_argc", pos), pos),
              pos),
        lxEmptyText(ctx, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_linux_argv", pos),
              lxNum(0, pos), pos),
        lxEmptyText(ctx, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_arg", tyPtrToElem(Ty::U8),
        lxTextSlotAt("__aster_cn_t_linux_argv",
                     lxVar("__aster_cn_t_lx_index", pos), pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_arg", pos),
              lxNum(0, pos), pos),
        lxEmptyText(ctx, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_arg", pos), pos));
    lxFinish(ctx, fn);
}

// Linux取环境变量(名称) -> 文本: the value, or the empty text
// when unset (Linux环境变量是否存在 tells unset from empty).
// The find and the value-pointer read run under the environment
// ticket lock; the pointer itself stays valid after unlocking
// (arena entry, never freed or mutated in place).
void ensureLinuxEnvGet(TLoweringContext& ctx,
                       const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_env_get"))
        return;
    ensureLinuxSysState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_env_get",
                             "Linux取环境变量",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_result",
                                tyPtrToElem(Ty::U8),
                                lxEmptyText(ctx, pos), pos));
    StmtList body;
    lxEnvLockAcquire(body, pos);
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_idx", Ty::I32,
        lxCall("__aster_cn_t_linux_env_find",
               ExprList(lxVar("__aster_cn_t_lx_name", pos)), pos),
        pos));
    {
        StmtList hit;
        hit.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_entry", tyPtrToElem(Ty::U8),
            lxTextSlotAt("__aster_cn_t_linux_env_table",
                         lxVar("__aster_cn_t_lx_idx", pos), pos),
            pos));
        hit.v.push_back(mkLetStmt("__aster_cn_t_lx_j", Ty::I32,
                                  lxNum(0, pos), pos));
        hit.v.push_back(lxWhile(
            lxBin(Expr::And,
                  lxBin(Expr::Ne,
                        lxByteAt("__aster_cn_t_lx_entry",
                                 lxVar("__aster_cn_t_lx_j", pos),
                                 pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Ne,
                        lxByteAt("__aster_cn_t_lx_entry",
                                 lxVar("__aster_cn_t_lx_j", pos),
                                 pos),
                        lxNum(61, pos), pos),
                  pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_j",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_j", pos),
                      lxNum(1, pos), pos),
                pos)),
            pos));
        // A malformed initial entry without '=' has no value.
        hit.v.push_back(lxIf(
            lxBin(Expr::Eq,
                  lxByteAt("__aster_cn_t_lx_entry",
                           lxVar("__aster_cn_t_lx_j", pos), pos),
                  lxNum(61, pos), pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_result",
                lxBin(Expr::Add,
                      lxVar("__aster_cn_t_lx_entry", pos),
                      lxBin(Expr::Add,
                            lxVar("__aster_cn_t_lx_j", pos),
                            lxNum(1, pos), pos),
                      pos),
                pos)),
            pos));
        body.v.push_back(lxIf(
            lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_idx", pos),
                  lxNum(0, pos), pos),
            std::move(hit), pos));
    }
    body.v.push_back(lxEnvLockRelease(pos));
    body.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    for (auto& stmt : body.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux环境变量是否存在(名称) -> 整数 1/0: presence in the
// environment table, empty value included; an empty name or a
// name containing '=' never exists.
void ensureLinuxEnvExists(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_env_exists"))
        return;
    ensureLinuxSysState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_env_exists",
                             "Linux环境变量是否存在", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8));
    StmtList body;
    lxEnvLockAcquire(body, pos);
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_idx", Ty::I32,
        lxCall("__aster_cn_t_linux_env_find",
               ExprList(lxVar("__aster_cn_t_lx_name", pos)), pos),
        pos));
    body.v.push_back(lxEnvLockRelease(pos));
    body.v.push_back(ifReturn(
        lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_idx", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    body.v.push_back(returnStmt(lxNum(0, pos), pos));
    for (auto& stmt : body.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux设置环境变量(名称, 值) -> 整数 1/0: replaces or appends
// "名称=值" in the table; 执行命令/执行程序 children inherit
// it. An empty
// name or a name containing '=' answers 0.
void ensureLinuxEnvSet(TLoweringContext& ctx,
                       const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_env_set"))
        return;
    ensureLinuxSysState(ctx, pos);
    ensureStrLength(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_env_set",
                             "Linux设置环境变量", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_value", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_name", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_v", tyPtrToElem(Ty::U8),
        lxVar("__aster_cn_t_lx_value", pos), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_v", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_v",
                              lxEmptyText(ctx, pos), pos)),
        pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_j", Ty::I32,
                                lxNum(0, pos), pos));
    {
        StmtList scan;
        scan.v.push_back(ifReturn(
            lxBin(Expr::Eq,
                  lxByteAt("__aster_cn_t_lx_name",
                           lxVar("__aster_cn_t_lx_j", pos), pos),
                  lxNum(61, pos), pos),
            lxNum(0, pos), pos));
        scan.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_j",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_j", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Ne,
                  lxByteAt("__aster_cn_t_lx_name",
                           lxVar("__aster_cn_t_lx_j", pos), pos),
                  lxNum(0, pos), pos),
            std::move(scan), pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_j", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    // The entry string is built before locking (lock order:
    // environment before arena); init/find/mutate run under the
    // environment ticket lock at the tail.
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_nlen", Ty::I32,
        lxCall("__aster_cn_t_str_length",
               ExprList(lxVar("__aster_cn_t_lx_name", pos)), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_vlen", Ty::I32,
        lxCall("__aster_cn_t_str_length",
               ExprList(lxVar("__aster_cn_t_lx_v", pos)), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_entry", tyPtrToElem(Ty::U8),
        lxAlloc(lxBin(Expr::Add,
                      lxBin(Expr::Add,
                            lxVar("__aster_cn_t_lx_nlen", pos),
                            lxVar("__aster_cn_t_lx_vlen", pos),
                            pos),
                      lxNum(2, pos), pos),
                pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_entry", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    {
        StmtList copy;
        copy.v.push_back(lxByteStore(
            "__aster_cn_t_lx_entry",
            lxVar("__aster_cn_t_lx_i", pos),
            lxByteAt("__aster_cn_t_lx_name",
                     lxVar("__aster_cn_t_lx_i", pos), pos),
            pos));
        copy.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_lx_nlen", pos), pos),
            std::move(copy), pos));
    }
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_entry", lxVar("__aster_cn_t_lx_nlen", pos),
        lxNum(61, pos), pos));
    fn.body.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                  lxNum(0, pos), pos));
    {
        StmtList copy;
        copy.v.push_back(lxByteStore(
            "__aster_cn_t_lx_entry",
            lxBin(Expr::Add,
                  lxBin(Expr::Add,
                        lxVar("__aster_cn_t_lx_nlen", pos),
                        lxNum(1, pos), pos),
                  lxVar("__aster_cn_t_lx_i", pos), pos),
            lxByteAt("__aster_cn_t_lx_v",
                     lxVar("__aster_cn_t_lx_i", pos), pos),
            pos));
        copy.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_lx_vlen", pos), pos),
            std::move(copy), pos));
    }
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_entry",
        lxBin(Expr::Add,
              lxBin(Expr::Add, lxVar("__aster_cn_t_lx_nlen", pos),
                    lxNum(1, pos), pos),
              lxVar("__aster_cn_t_lx_vlen", pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_result", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_done", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_idx", Ty::I32,
                                lxNum(-1, pos), pos));
    StmtList locked;
    lxEnvLockAcquire(locked, pos);
    locked.v.push_back(lxIf(
        lxBin(Expr::Eq,
              lxCall("__aster_cn_t_linux_env_init", ExprList(),
                     pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_done",
                              lxNum(1, pos), pos)),
        pos));
    locked.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_done", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_lx_idx",
            lxCall("__aster_cn_t_linux_env_find",
                   ExprList(lxVar("__aster_cn_t_lx_name", pos)),
                   pos),
            pos)),
        pos));
    {
        StmtList replace;
        replace.v.push_back(lxTextSlotStore(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_lx_idx", pos),
            lxVar("__aster_cn_t_lx_entry", pos), pos));
        replace.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_result", lxNum(1, pos), pos));
        replace.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_done", lxNum(1, pos), pos));
        locked.v.push_back(lxIf(
            lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_idx", pos),
                  lxNum(0, pos), pos),
            std::move(replace), pos));
    }
    {
        // Grow the table (double, at least 16) before appending.
        StmtList grow;
        grow.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_ncap", Ty::I32,
            lxBin(Expr::Mul,
                  lxVar("__aster_cn_t_linux_env_cap", pos),
                  lxNum(2, pos), pos),
            pos));
        grow.v.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_ncap", pos),
                  lxNum(16, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_ncap",
                                  lxNum(16, pos), pos)),
            pos));
        grow.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_ntable", Ty::Ptr,
            mkCast(lxAlloc(
                       lxBin(Expr::Mul,
                             lxBin(Expr::Add,
                                   lxVar("__aster_cn_t_lx_ncap",
                                         pos),
                                   lxNum(1, pos), pos),
                             lxNum(8, pos), pos),
                       pos),
                   Ty::Ptr, pos),
            pos));
        StmtList commit;
        commit.v.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                        lxNum(0, pos), pos));
        StmtList copy;
        copy.v.push_back(lxTextSlotStore(
            "__aster_cn_t_lx_ntable",
            lxVar("__aster_cn_t_lx_i", pos),
            lxTextSlotAt("__aster_cn_t_linux_env_table",
                         lxVar("__aster_cn_t_lx_i", pos), pos),
            pos));
        copy.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        commit.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_linux_env_count", pos), pos),
            std::move(copy), pos));
        commit.v.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_lx_ntable", pos), pos));
        commit.v.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_cap",
            lxVar("__aster_cn_t_lx_ncap", pos), pos));
        grow.v.push_back(mkIfStmt(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_ntable", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_done",
                                  lxNum(1, pos), pos)),
            std::move(commit), pos));
        locked.v.push_back(lxIf(
            lxBin(Expr::And,
                  lxBin(Expr::Eq,
                        lxVar("__aster_cn_t_lx_done", pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Ge,
                        lxVar("__aster_cn_t_linux_env_count", pos),
                        lxVar("__aster_cn_t_linux_env_cap", pos),
                        pos),
                  pos),
            std::move(grow), pos));
    }
    {
        StmtList append;
        append.v.push_back(lxTextSlotStore(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_linux_env_count", pos),
            lxVar("__aster_cn_t_lx_entry", pos), pos));
        append.v.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_count",
            lxBin(Expr::Add,
                  lxVar("__aster_cn_t_linux_env_count", pos),
                  lxNum(1, pos), pos),
            pos));
        append.v.push_back(lxTextSlotStore(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_linux_env_count", pos),
            lxNum(0, pos), pos));
        append.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_result", lxNum(1, pos), pos));
        locked.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_done", pos),
                  lxNum(0, pos), pos),
            std::move(append), pos));
    }
    locked.v.push_back(lxEnvLockRelease(pos));
    locked.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    for (auto& stmt : locked.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux删除环境变量(名称) -> 整数 1/0: 0 when the name was not
// set. 执行命令/执行程序 children no longer inherit it. The
// find and the shift run under the environment ticket lock.
void ensureLinuxEnvDelete(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_env_delete"))
        return;
    ensureLinuxSysState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_env_delete",
                             "Linux删除环境变量", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_result", Ty::I32,
                                lxNum(0, pos), pos));
    StmtList body;
    lxEnvLockAcquire(body, pos);
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_idx", Ty::I32,
        lxCall("__aster_cn_t_linux_env_find",
               ExprList(lxVar("__aster_cn_t_lx_name", pos)), pos),
        pos));
    {
        StmtList hit;
        hit.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_i", Ty::I32,
            lxVar("__aster_cn_t_lx_idx", pos), pos));
        StmtList shift;
        shift.v.push_back(lxTextSlotStore(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_lx_i", pos),
            lxTextSlotAt(
                "__aster_cn_t_linux_env_table",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos),
            pos));
        shift.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        hit.v.push_back(lxWhile(
            lxBin(Expr::Lt,
                  lxBin(Expr::Add,
                        lxVar("__aster_cn_t_lx_i", pos),
                        lxNum(1, pos), pos),
                  lxVar("__aster_cn_t_linux_env_count", pos), pos),
            std::move(shift), pos));
        hit.v.push_back(mkAssignStmt(
            "__aster_cn_t_linux_env_count",
            lxBin(Expr::Sub,
                  lxVar("__aster_cn_t_linux_env_count", pos),
                  lxNum(1, pos), pos),
            pos));
        hit.v.push_back(lxTextSlotStore(
            "__aster_cn_t_linux_env_table",
            lxVar("__aster_cn_t_linux_env_count", pos),
            lxNum(0, pos), pos));
        hit.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_result", lxNum(1, pos), pos));
        body.v.push_back(lxIf(
            lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_idx", pos),
                  lxNum(0, pos), pos),
            std::move(hit), pos));
    }
    body.v.push_back(lxEnvLockRelease(pos));
    body.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    for (auto& stmt : body.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux取进程号() -> 整数: getpid.
void ensureLinuxGetPid(TLoweringContext& ctx,
                       const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_get_pid"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_get_pid",
                             "Linux取进程号", Ty::I32);
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_getpid", ExprList(), pos), pos));
    lxFinish(ctx, fn);
}

// Linux取父进程号() -> 整数: getppid.
void ensureLinuxGetPpid(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_get_ppid"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_get_ppid",
                             "Linux取父进程号", Ty::I32);
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_getppid", ExprList(), pos), pos));
    lxFinish(ctx, fn);
}

// Linux退出(退出码) -> 整数: exit_group; the return is unreachable
// and only satisfies the function shape.
void ensureLinuxExit(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_exit"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_exit", "Linux退出",
                             Ty::I32);
    addParam(fn, "__aster_cn_t_lx_code", Ty::I32);
    fn.body.push_back(mkExprStmt(
        lxCall("__aster_cn_t_exit_group",
               ExprList(lxVar("__aster_cn_t_lx_code", pos)), pos),
        pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_code", pos), pos));
    lxFinish(ctx, fn);
}

namespace {
// Shared spawn behind Linux执行命令 / Linux执行程序: fork
// (clone with SIGCHLD and a null stack — aarch64 has no fork
// syscall) + execve(path, argv, environment table), falling
// back to execve(fallback, argv, ...) when fallback is non-null
// and the first execve fails (the /system/bin/sh Android shape),
// + wait4. Answers the exit code, 128+signal when the child was
// killed by a signal, and -1 when the fork/wait itself failed
// (execve failing in the child exits 127, the shell convention).
// The child path between clone and execve allocates nothing:
// argv and envp are built before the clone, and the child only
// runs the syscalls on its copy-on-write stack. Other threads
// do not survive into the child (fork semantics).
//
// The environment ticket lock is held across envp selection and
// the clone, so a concurrent 设置/删除环境变量 cannot swap or
// shift the table while the child is being created; the parent
// releases it as soon as clone returns (the child's copy-on-
// write table is then frozen whatever the parent does next).
// The child branch never releases its copy of the lock: it
// execve's or exits, discarding that memory either way.
void ensureLinuxExecSpawn(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_exec_spawn"))
        return;
    ensureLinuxSysState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_exec_spawn",
                             "Linux执行子进程", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_argv", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_fallback", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_status", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(8, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_status", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    // envp for the child: the maintained table when it could be
    // seeded, else the initial envp as handed over.
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_envp", Ty::Ptr,
        lxVar("__aster_cn_t_linux_envp", pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_pid", Ty::I32,
                                lxNum(-1, pos), pos));
    StmtList locked;
    lxEnvLockAcquire(locked, pos);
    locked.v.push_back(lxIf(
        lxBin(Expr::Ne,
              lxCall("__aster_cn_t_linux_env_init", ExprList(),
                     pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_lx_envp",
            lxVar("__aster_cn_t_linux_env_table", pos), pos)),
        pos));
    locked.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_envp", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_lx_envp",
            mkCast(lxAlloc(lxNum(8, pos), pos), Ty::Ptr, pos),
            pos)),
        pos));
    locked.v.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_envp", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_lx_pid",
            lxCall("__aster_cn_t_clone",
                   ExprList(mkNumL(17, pos), lxNullPtr(pos),
                            lxNullPtr(pos), lxNullPtr(pos),
                            lxNullPtr(pos)),
                   pos),
            pos)),
        pos));
    {
        StmtList child;
        child.v.push_back(mkExprStmt(
            lxCall("__aster_cn_t_execve",
                   ExprList(lxVar("__aster_cn_t_lx_path", pos),
                            lxVar("__aster_cn_t_lx_argv", pos),
                            lxVar("__aster_cn_t_lx_envp", pos)),
                   pos),
            pos));
        child.v.push_back(lxIf(
            lxBin(Expr::Ne,
                  lxVar("__aster_cn_t_lx_fallback", pos),
                  lxNum(0, pos), pos),
            StmtList(mkExprStmt(
                lxCall("__aster_cn_t_execve",
                       ExprList(
                           lxVar("__aster_cn_t_lx_fallback", pos),
                           lxVar("__aster_cn_t_lx_argv", pos),
                           lxVar("__aster_cn_t_lx_envp", pos)),
                       pos),
                pos)),
            pos));
        child.v.push_back(mkExprStmt(
            lxCall("__aster_cn_t_exit_group",
                   ExprList(lxNum(127, pos)), pos),
            pos));
        child.v.push_back(returnStmt(lxNum(127, pos), pos));
        locked.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_pid", pos),
                  lxNum(0, pos), pos),
            std::move(child), pos));
    }
    locked.v.push_back(lxEnvLockRelease(pos));
    for (auto& stmt : locked.v) fn.body.push_back(std::move(stmt));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_pid", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_r", Ty::I32,
                                lxNum(0, pos), pos));
    {
        StmtList wait;
        wait.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_r",
            lxCall("__aster_cn_t_wait4",
                   ExprList(
                       lxVar("__aster_cn_t_lx_pid", pos),
                       mkCast(lxVar("__aster_cn_t_lx_status", pos),
                              Ty::Ptr, pos),
                       lxNum(0, pos), lxNullPtr(pos)),
                   pos),
            pos));
        wait.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
                  lxNum(-4, pos), pos),
            StmtList(lxBreak(pos)), pos));
        fn.body.push_back(
            lxWhile(lxNum(1, pos), std::move(wait), pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_s", Ty::I32,
        lxFieldAt("__aster_cn_t_lx_status", Ty::I32, 0, pos), pos));
    // WIFEXITED: low 7 bits zero; exit code in bits 8-15.
    // Otherwise the low 7 bits are the killing signal.
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxBin(Expr::BitAnd, lxVar("__aster_cn_t_lx_s", pos),
                    lxNum(127, pos), pos),
              lxNum(0, pos), pos),
        lxBin(Expr::BitAnd,
              lxBin(Expr::Shr, lxVar("__aster_cn_t_lx_s", pos),
                    lxNum(8, pos), pos),
              lxNum(255, pos), pos),
        pos));
    fn.body.push_back(returnStmt(
        lxBin(Expr::Add, lxNum(128, pos),
              lxBin(Expr::BitAnd, lxVar("__aster_cn_t_lx_s", pos),
                    lxNum(127, pos), pos),
              pos),
        pos));
    lxFinish(ctx, fn);
}
} // namespace

// Linux执行命令(命令) -> 整数: /bin/sh -c via the shared spawn,
// falling back to /system/bin/sh when /bin/sh does not exist
// (Android has no /bin/sh; argv[0] stays "/bin/sh", only $0).
void ensureLinuxExecCommand(TLoweringContext& ctx,
                            const TNodePos& pos) {
    if (ctx.functionNames.count(
            "__aster_cn_t_linux_exec_command"))
        return;
    ensureLinuxExecSpawn(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_exec_command",
                             "Linux执行命令", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_cmd", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_cmd", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_argv", Ty::Ptr,
        mkCast(lxAlloc(lxNum(32, pos), pos), Ty::Ptr, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_argv", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(lxTextSlotStore(
        "__aster_cn_t_lx_argv", lxNum(0, pos),
        lxLiteralText(ctx, "/bin/sh", pos), pos));
    fn.body.push_back(lxTextSlotStore(
        "__aster_cn_t_lx_argv", lxNum(1, pos),
        lxLiteralText(ctx, "-c", pos), pos));
    fn.body.push_back(lxTextSlotStore(
        "__aster_cn_t_lx_argv", lxNum(2, pos),
        lxVar("__aster_cn_t_lx_cmd", pos), pos));
    fn.body.push_back(lxTextSlotStore(
        "__aster_cn_t_lx_argv", lxNum(3, pos), lxNum(0, pos),
        pos));
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_linux_exec_spawn",
               ExprList(lxLiteralText(ctx, "/bin/sh", pos),
                        lxVar("__aster_cn_t_lx_argv", pos),
                        lxLiteralText(ctx, "/system/bin/sh", pos)),
               pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux执行程序(程序, 参数表) -> 整数: argv-form execve via the
// shared spawn, no shell. argv[0] is 程序 as given, argv[1..]
// the 文本参数表 members verbatim. A 程序 containing '/' is
// executed as that path; otherwise PATH is searched segment by
// segment (empty segment = current directory; PATH unset uses
// /usr/local/bin:/usr/bin:/bin:/system/bin) for the first
// executable (faccessat X_OK), resolved in the parent before
// the clone. Not found answers 127 without forking; an empty
// 程序 or a null 参数表 answers -1.
void ensureLinuxExecProgram(TLoweringContext& ctx,
                            const TNodePos& pos) {
    if (ctx.functionNames.count(
            "__aster_cn_t_linux_exec_program"))
        return;
    ensureLinuxExecSpawn(ctx, pos);
    ensureLinuxEnvGet(ctx, pos);
    ensureLinuxEnvExists(ctx, pos);
    ensureStrLength(ctx, pos);
    ensureLinuxContainerLength(ctx, pos);
    // Kind 2 = text (kLxText, defined with the container
    // primitives below).
    ensureLinuxContainerGet(ctx, pos, 2);
    Function fn = lxFunction("__aster_cn_t_linux_exec_program",
                             "Linux执行程序", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_prog", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_args", Ty::Ptr);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_prog", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_args", pos),
                    lxNum(0, pos), pos),
              pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxByteAt("__aster_cn_t_lx_prog", lxNum(0, pos), pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_resolved",
                                tyPtrToElem(Ty::U8),
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_slash", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    {
        StmtList scan;
        scan.v.push_back(lxIf(
            lxBin(Expr::Eq,
                  lxByteAt("__aster_cn_t_lx_prog",
                           lxVar("__aster_cn_t_lx_i", pos), pos),
                  lxNum(47, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_slash",
                                  lxNum(1, pos), pos)),
            pos));
        scan.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::And,
                  lxBin(Expr::Ne,
                        lxByteAt("__aster_cn_t_lx_prog",
                                 lxVar("__aster_cn_t_lx_i", pos),
                                 pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Eq,
                        lxVar("__aster_cn_t_lx_slash", pos),
                        lxNum(0, pos), pos),
                  pos),
            std::move(scan), pos));
    }
    fn.body.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_slash", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_lx_resolved",
            lxVar("__aster_cn_t_lx_prog", pos), pos)),
        pos));
    {
        // PATH search (only when 程序 has no '/').
        StmtList search;
        search.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_path_env", tyPtrToElem(Ty::U8),
            lxLiteralText(
                ctx, "/usr/local/bin:/usr/bin:/bin:/system/bin",
                pos),
            pos));
        search.v.push_back(lxIf(
            lxBin(Expr::Ne,
                  lxCall("__aster_cn_t_linux_env_exists",
                         ExprList(lxLiteralText(ctx, "PATH", pos)),
                         pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_path_env",
                lxCall("__aster_cn_t_linux_env_get",
                       ExprList(lxLiteralText(ctx, "PATH", pos)),
                       pos),
                pos)),
            pos));
        search.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_plen", Ty::I32,
            lxCall("__aster_cn_t_str_length",
                   ExprList(lxVar("__aster_cn_t_lx_prog", pos)),
                   pos),
            pos));
        search.v.push_back(mkLetStmt("__aster_cn_t_lx_start",
                                     Ty::I32, lxNum(0, pos), pos));
        search.v.push_back(mkLetStmt("__aster_cn_t_lx_done",
                                     Ty::I32, lxNum(0, pos), pos));
        StmtList segment;
        segment.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_end", Ty::I32,
            lxVar("__aster_cn_t_lx_start", pos), pos));
        segment.v.push_back(lxWhile(
            lxBin(Expr::And,
                  lxBin(Expr::Ne,
                        lxByteAt("__aster_cn_t_lx_path_env",
                                 lxVar("__aster_cn_t_lx_end", pos),
                                 pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Ne,
                        lxByteAt("__aster_cn_t_lx_path_env",
                                 lxVar("__aster_cn_t_lx_end", pos),
                                 pos),
                        lxNum(58, pos), pos),
                  pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_end",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_end", pos),
                      lxNum(1, pos), pos),
                pos)),
            pos));
        segment.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_seg", Ty::I32,
            lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_end", pos),
                  lxVar("__aster_cn_t_lx_start", pos), pos),
            pos));
        segment.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_dirlen", Ty::I32,
            lxVar("__aster_cn_t_lx_seg", pos), pos));
        segment.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_seg", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_dirlen",
                                  lxNum(1, pos), pos)),
            pos));
        segment.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_cand", tyPtrToElem(Ty::U8),
            lxAlloc(lxBin(Expr::Add,
                          lxBin(Expr::Add,
                                lxVar("__aster_cn_t_lx_dirlen",
                                      pos),
                                lxVar("__aster_cn_t_lx_plen", pos),
                                pos),
                          lxNum(2, pos), pos),
                    pos),
            pos));
        segment.v.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_cand", pos),
                  lxNum(0, pos), pos),
            lxNum(-1, pos), pos));
        // cand = segment (or "." when empty) + '/' + 程序
        segment.v.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                         lxNum(0, pos), pos));
        {
            StmtList copy;
            copy.v.push_back(lxByteStore(
                "__aster_cn_t_lx_cand",
                lxVar("__aster_cn_t_lx_i", pos),
                lxByteAt(
                    "__aster_cn_t_lx_path_env",
                    lxBin(Expr::Add,
                          lxVar("__aster_cn_t_lx_start", pos),
                          lxVar("__aster_cn_t_lx_i", pos), pos),
                    pos),
                pos));
            copy.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_i",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos));
            segment.v.push_back(lxWhile(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                      lxVar("__aster_cn_t_lx_seg", pos), pos),
                std::move(copy), pos));
        }
        segment.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_seg", pos),
                  lxNum(0, pos), pos),
            StmtList(lxByteStore("__aster_cn_t_lx_cand",
                                 lxNum(0, pos), lxNum(46, pos),
                                 pos)),
            pos));
        segment.v.push_back(lxByteStore(
            "__aster_cn_t_lx_cand",
            lxVar("__aster_cn_t_lx_dirlen", pos), lxNum(47, pos),
            pos));
        segment.v.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                         lxNum(0, pos), pos));
        {
            StmtList copy;
            copy.v.push_back(lxByteStore(
                "__aster_cn_t_lx_cand",
                lxBin(Expr::Add,
                      lxBin(Expr::Add,
                            lxVar("__aster_cn_t_lx_dirlen", pos),
                            lxNum(1, pos), pos),
                      lxVar("__aster_cn_t_lx_i", pos), pos),
                lxByteAt("__aster_cn_t_lx_prog",
                         lxVar("__aster_cn_t_lx_i", pos), pos),
                pos));
            copy.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_i",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos));
            segment.v.push_back(lxWhile(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                      lxVar("__aster_cn_t_lx_plen", pos), pos),
                std::move(copy), pos));
        }
        segment.v.push_back(lxByteStore(
            "__aster_cn_t_lx_cand",
            lxBin(Expr::Add,
                  lxBin(Expr::Add,
                        lxVar("__aster_cn_t_lx_dirlen", pos),
                        lxNum(1, pos), pos),
                  lxVar("__aster_cn_t_lx_plen", pos), pos),
            lxNum(0, pos), pos));
        {
            StmtList hit;
            hit.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_resolved",
                lxVar("__aster_cn_t_lx_cand", pos), pos));
            hit.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_done", lxNum(1, pos), pos));
            segment.v.push_back(lxIf(
                lxBin(Expr::Eq,
                      lxCall("faccessat",
                             ExprList(
                                 lxNum(-100, pos),
                                 lxVar("__aster_cn_t_lx_cand", pos),
                                 lxNum(1, pos), lxNum(0, pos)),
                             pos),
                      lxNum(0, pos), pos),
                std::move(hit), pos));
        }
        segment.v.push_back(mkIfStmt(
            lxBin(Expr::Eq,
                  lxByteAt("__aster_cn_t_lx_path_env",
                           lxVar("__aster_cn_t_lx_end", pos), pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_done",
                                  lxNum(1, pos), pos)),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_start",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_end", pos),
                      lxNum(1, pos), pos),
                pos)),
            pos));
        search.v.push_back(lxWhile(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_done", pos),
                  lxNum(0, pos), pos),
            std::move(segment), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_slash", pos),
                  lxNum(0, pos), pos),
            std::move(search), pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_resolved", pos),
              lxNum(0, pos), pos),
        lxNum(127, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_n", Ty::I32,
        lxCall("__aster_cn_t_linux_vec_length",
               ExprList(lxVar("__aster_cn_t_lx_args", pos)), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_argv", Ty::Ptr,
        mkCast(lxAlloc(lxBin(Expr::Mul,
                             lxBin(Expr::Add,
                                   lxVar("__aster_cn_t_lx_n", pos),
                                   lxNum(2, pos), pos),
                             lxNum(8, pos), pos),
                       pos),
               Ty::Ptr, pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_argv", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(lxTextSlotStore(
        "__aster_cn_t_lx_argv", lxNum(0, pos),
        lxVar("__aster_cn_t_lx_prog", pos), pos));
    fn.body.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                  lxNum(0, pos), pos));
    {
        StmtList copy;
        copy.v.push_back(lxTextSlotStore(
            "__aster_cn_t_lx_argv",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            lxCall("__aster_cn_t_linux_vec_get_text",
                   ExprList(lxVar("__aster_cn_t_lx_args", pos),
                            mkCast(lxVar("__aster_cn_t_lx_i", pos),
                                   Ty::I64, pos)),
                   pos),
            pos));
        copy.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_lx_n", pos), pos),
            std::move(copy), pos));
    }
    fn.body.push_back(lxTextSlotStore(
        "__aster_cn_t_lx_argv",
        lxBin(Expr::Add, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(1, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_linux_exec_spawn",
               ExprList(lxVar("__aster_cn_t_lx_resolved", pos),
                        lxVar("__aster_cn_t_lx_argv", pos),
                        mkCast(lxNum(0, pos), tyPtrToElem(Ty::U8),
                               pos)),
               pos),
        pos));
    lxFinish(ctx, fn);
}

namespace {
// Directory snapshot behind Linux取目录条目个数 / Linux取目录条目
// (文件操作.t): one getdents64 scan collects every name ("."
// and ".." skipped) into an arena array, sorts it byte-wise
// ascending, and caches it keyed by the path text. 取目录条目个数
// always rescans and replaces the snapshot; 取目录条目 for the
// same path reads the cached snapshot, so the count and the
// entries of one listing agree even if the directory changes
// between the calls (changes show up at the next count call).
// An entry call with no snapshot, or a different path, scans
// first. The cache runs under a ticket lock; entry name
// pointers are arena strings and stay valid after unlocking
// and after later snapshots replace the cache.
// struct linux_dirent64: d_ino u64 +0, d_off i64 +8,
// d_reclen u16 +16, d_type u8 +18, d_name +19.
void ensureLinuxDirState(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dir_snapshot"))
        return;
    ensureArena(ctx, pos);
    ensureStrLength(ctx, pos);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_dir_lock_next",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_dir_lock_serving",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_dir_snap_path",
                       Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_dir_snap_entries",
                       Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_dir_snap_count",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_dir_snap_valid",
                       Ty::I32);
    {
        // Byte-wise text compare: -1 / 0 / 1. Null reads as the
        // empty text. Unsigned byte order, so UTF-8 names sort
        // by their encoded bytes.
        Function fn = lxFunction("__aster_cn_t_linux_text_compare",
                                 "Linux文本比较", Ty::I32);
        addParam(fn, "__aster_cn_t_lx_a", tyPtrToElem(Ty::U8));
        addParam(fn, "__aster_cn_t_lx_b", tyPtrToElem(Ty::U8));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                    lxNum(0, pos), pos));
        StmtList loop;
        loop.v.push_back(mkLetStmt("__aster_cn_t_lx_ca", Ty::I32,
                                   lxNum(0, pos), pos));
        loop.v.push_back(mkLetStmt("__aster_cn_t_lx_cb", Ty::I32,
                                   lxNum(0, pos), pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_a", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_ca",
                lxByteAt("__aster_cn_t_lx_a",
                         lxVar("__aster_cn_t_lx_i", pos), pos),
                pos)),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_b", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_cb",
                lxByteAt("__aster_cn_t_lx_b",
                         lxVar("__aster_cn_t_lx_i", pos), pos),
                pos)),
            pos));
        loop.v.push_back(ifReturn(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_ca", pos),
                  lxVar("__aster_cn_t_lx_cb", pos), pos),
            lxNum(-1, pos), pos));
        loop.v.push_back(ifReturn(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_ca", pos),
                  lxVar("__aster_cn_t_lx_cb", pos), pos),
            lxNum(1, pos), pos));
        loop.v.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_ca", pos),
                  lxNum(0, pos), pos),
            lxNum(0, pos), pos));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop),
                                  pos));
        fn.body.push_back(returnStmt(lxNum(0, pos), pos));
        lxFinish(ctx, fn);
    }
    {
        // __aster_cn_t_linux_dir_snapshot(path, force) -> count
        // or -1. Caller holds the directory ticket lock.
        Function fn = lxFunction("__aster_cn_t_linux_dir_snapshot",
                                 "Linux目录快照", Ty::I32);
        addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
        addParam(fn, "__aster_cn_t_lx_force", Ty::I32);
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_path", pos),
                  lxNum(0, pos), pos),
            lxNum(-1, pos), pos));
        {
            StmtList cached;
            cached.v.push_back(ifReturn(
                lxBin(Expr::Eq,
                      lxCall(
                          "__aster_cn_t_linux_text_compare",
                          ExprList(
                              mkCast(lxVar("__aster_cn_t_linux_dir_"
                                           "snap_path",
                                           pos),
                                     tyPtrToElem(Ty::U8), pos),
                              lxVar("__aster_cn_t_lx_path", pos)),
                          pos),
                      lxNum(0, pos), pos),
                lxVar("__aster_cn_t_linux_dir_snap_count", pos),
                pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::And,
                      lxBin(Expr::Eq,
                            lxVar("__aster_cn_t_lx_force", pos),
                            lxNum(0, pos), pos),
                      lxBin(Expr::Ne,
                            lxVar("__aster_cn_t_linux_dir_snap_"
                                  "valid",
                                  pos),
                            lxNum(0, pos), pos),
                      pos),
                std::move(cached), pos));
        }
        // openat(AT_FDCWD, path, O_RDONLY|O_DIRECTORY, 0).
        // O_DIRECTORY is 16384 in the asm-generic numbering
        // aarch64 uses (65536 is O_DIRECT there, and opening a
        // directory with it answers EINVAL — measured under
        // qemu).
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_fd", Ty::I32,
            lxCall("openat",
                   ExprList(lxNum(-100, pos),
                            lxVar("__aster_cn_t_lx_path", pos),
                            lxNum(16384, pos), lxNum(0, pos)),
                   pos),
            pos));
        {
            StmtList fail;
            fail.v.push_back(mkAssignStmt(
                "__aster_cn_t_linux_dir_snap_valid", lxNum(0, pos),
                pos));
            fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
                      lxNum(0, pos), pos),
                std::move(fail), pos));
        }
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
            lxAlloc(lxNum(8192, pos), pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_cap", Ty::I32,
                                    lxNum(16, pos), pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_entries", Ty::Ptr,
            mkCast(lxAlloc(lxNum(128, pos), pos), Ty::Ptr, pos),
            pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_total",
                                    Ty::I32, lxNum(0, pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_failed",
                                    Ty::I32, lxNum(0, pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                    lxNum(0, pos), pos));
        {
            StmtList fail;
            fail.v.push_back(mkExprStmt(
                lxCall("close",
                       ExprList(lxVar("__aster_cn_t_lx_fd", pos)),
                       pos),
                pos));
            fail.v.push_back(mkAssignStmt(
                "__aster_cn_t_linux_dir_snap_valid", lxNum(0, pos),
                pos));
            fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Or,
                      lxBin(Expr::Eq,
                            lxVar("__aster_cn_t_lx_buf", pos),
                            lxNum(0, pos), pos),
                      lxBin(Expr::Eq,
                            lxVar("__aster_cn_t_lx_entries", pos),
                            lxNum(0, pos), pos),
                      pos),
                std::move(fail), pos));
        }
        StmtList loop;
        loop.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_n", Ty::I32,
            lxCall("__aster_cn_t_getdents64",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                            lxVar("__aster_cn_t_lx_buf", pos),
                            lxNum(8192, pos)),
                   pos),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
                  lxNum(-4, pos), pos),
            StmtList(lxContinue(pos)), pos));
        {
            StmtList bad;
            bad.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_failed", lxNum(1, pos), pos));
            bad.v.push_back(lxBreak(pos));
            loop.v.push_back(lxIf(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_n", pos),
                      lxNum(0, pos), pos),
                std::move(bad), pos));
        }
        loop.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
                  lxNum(0, pos), pos),
            StmtList(lxBreak(pos)), pos));
        loop.v.push_back(mkLetStmt("__aster_cn_t_lx_off", Ty::I32,
                                   lxNum(0, pos), pos));
        StmtList records;
        auto nameByte = [&](int64_t delta) {
            return lxByteAt(
                "__aster_cn_t_lx_buf",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_off", pos),
                      lxNum(19 + delta, pos), pos),
                pos);
        };
        records.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_reclen", Ty::I32,
            lxBin(Expr::Add,
                  lxByteAt("__aster_cn_t_lx_buf",
                           lxBin(Expr::Add,
                                 lxVar("__aster_cn_t_lx_off", pos),
                                 lxNum(16, pos), pos),
                           pos),
                  lxBin(Expr::Shl,
                        lxByteAt("__aster_cn_t_lx_buf",
                                 lxBin(Expr::Add,
                                       lxVar("__aster_cn_t_lx_off",
                                             pos),
                                       lxNum(17, pos), pos),
                                 pos),
                        lxNum(8, pos), pos),
                  pos),
            pos));
        {
            // A record that cannot hold the header plus a name
            // is a malformed batch; fail instead of spinning.
            StmtList bad;
            bad.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_failed", lxNum(1, pos), pos));
            bad.v.push_back(lxBreak(pos));
            records.v.push_back(lxIf(
                lxBin(Expr::Le,
                      lxVar("__aster_cn_t_lx_reclen", pos),
                      lxNum(19, pos), pos),
                std::move(bad), pos));
        }
        {
            StmtList take;
            // Grow the entries array (double) when full.
            {
                StmtList grow;
                grow.v.push_back(mkLetStmt(
                    "__aster_cn_t_lx_ncap", Ty::I32,
                    lxBin(Expr::Mul,
                          lxVar("__aster_cn_t_lx_cap", pos),
                          lxNum(2, pos), pos),
                    pos));
                grow.v.push_back(mkLetStmt(
                    "__aster_cn_t_lx_nentries", Ty::Ptr,
                    mkCast(lxAlloc(
                               lxBin(Expr::Mul,
                                     lxVar("__aster_cn_t_lx_ncap",
                                           pos),
                                     lxNum(8, pos), pos),
                               pos),
                           Ty::Ptr, pos),
                    pos));
                StmtList commit;
                commit.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_i", lxNum(0, pos), pos));
                StmtList copy;
                copy.v.push_back(lxTextSlotStore(
                    "__aster_cn_t_lx_nentries",
                    lxVar("__aster_cn_t_lx_i", pos),
                    lxTextSlotAt("__aster_cn_t_lx_entries",
                                 lxVar("__aster_cn_t_lx_i", pos),
                                 pos),
                    pos));
                copy.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_i",
                    lxBin(Expr::Add,
                          lxVar("__aster_cn_t_lx_i", pos),
                          lxNum(1, pos), pos),
                    pos));
                commit.v.push_back(lxWhile(
                    lxBin(Expr::Lt,
                          lxVar("__aster_cn_t_lx_i", pos),
                          lxVar("__aster_cn_t_lx_total", pos),
                          pos),
                    std::move(copy), pos));
                commit.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_entries",
                    lxVar("__aster_cn_t_lx_nentries", pos), pos));
                commit.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_cap",
                    lxVar("__aster_cn_t_lx_ncap", pos), pos));
                grow.v.push_back(mkIfStmt(
                    lxBin(Expr::Eq,
                          lxVar("__aster_cn_t_lx_nentries", pos),
                          lxNum(0, pos), pos),
                    StmtList(mkAssignStmt(
                        "__aster_cn_t_lx_failed", lxNum(1, pos),
                        pos)),
                    std::move(commit), pos));
                take.v.push_back(lxIf(
                    lxBin(Expr::Ge,
                          lxVar("__aster_cn_t_lx_total", pos),
                          lxVar("__aster_cn_t_lx_cap", pos), pos),
                    std::move(grow), pos));
            }
            // Copy the name into the arena and append it.
            {
                StmtList append;
                append.v.push_back(mkLetStmt(
                    "__aster_cn_t_lx_len", Ty::I32,
                    lxCall("__aster_cn_t_str_length",
                           ExprList(lxBin(
                               Expr::Add,
                               lxVar("__aster_cn_t_lx_buf", pos),
                               lxBin(Expr::Add,
                                     lxVar("__aster_cn_t_lx_off",
                                           pos),
                                     lxNum(19, pos), pos),
                               pos)),
                           pos),
                    pos));
                append.v.push_back(mkLetStmt(
                    "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8),
                    lxAlloc(lxBin(Expr::Add,
                                  lxVar("__aster_cn_t_lx_len",
                                        pos),
                                  lxNum(1, pos), pos),
                            pos),
                    pos));
                StmtList guarded;
                guarded.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_i", lxNum(0, pos), pos));
                StmtList bytes;
                bytes.v.push_back(lxByteStore(
                    "__aster_cn_t_lx_name",
                    lxVar("__aster_cn_t_lx_i", pos),
                    lxByteAt(
                        "__aster_cn_t_lx_buf",
                        lxBin(Expr::Add,
                              lxBin(Expr::Add,
                                    lxVar("__aster_cn_t_lx_off",
                                          pos),
                                    lxNum(19, pos), pos),
                              lxVar("__aster_cn_t_lx_i", pos),
                              pos),
                        pos),
                    pos));
                bytes.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_i",
                    lxBin(Expr::Add,
                          lxVar("__aster_cn_t_lx_i", pos),
                          lxNum(1, pos), pos),
                    pos));
                guarded.v.push_back(lxWhile(
                    lxBin(Expr::Lt,
                          lxVar("__aster_cn_t_lx_i", pos),
                          lxVar("__aster_cn_t_lx_len", pos), pos),
                    std::move(bytes), pos));
                guarded.v.push_back(lxByteStore(
                    "__aster_cn_t_lx_name",
                    lxVar("__aster_cn_t_lx_len", pos),
                    lxNum(0, pos), pos));
                guarded.v.push_back(lxTextSlotStore(
                    "__aster_cn_t_lx_entries",
                    lxVar("__aster_cn_t_lx_total", pos),
                    lxVar("__aster_cn_t_lx_name", pos), pos));
                guarded.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_total",
                    lxBin(Expr::Add,
                          lxVar("__aster_cn_t_lx_total", pos),
                          lxNum(1, pos), pos),
                    pos));
                append.v.push_back(mkIfStmt(
                    lxBin(Expr::Eq,
                          lxVar("__aster_cn_t_lx_name", pos),
                          lxNum(0, pos), pos),
                    StmtList(mkAssignStmt(
                        "__aster_cn_t_lx_failed", lxNum(1, pos),
                        pos)),
                    std::move(guarded), pos));
                take.v.push_back(lxIf(
                    lxBin(Expr::Eq,
                          lxVar("__aster_cn_t_lx_failed", pos),
                          lxNum(0, pos), pos),
                    std::move(append), pos));
            }
            E isDot = lxBin(
                Expr::And,
                lxBin(Expr::Eq, nameByte(0), lxNum(46, pos), pos),
                lxBin(Expr::Or,
                      lxBin(Expr::Eq, nameByte(1), lxNum(0, pos),
                            pos),
                      lxBin(Expr::And,
                            lxBin(Expr::Eq, nameByte(1),
                                  lxNum(46, pos), pos),
                            lxBin(Expr::Eq, nameByte(2),
                                  lxNum(0, pos), pos),
                            pos),
                      pos),
                pos);
            E notDot = mkExpr(Expr::Not, pos);
            notDot->a = std::move(isDot);
            records.v.push_back(
                lxIf(std::move(notDot), std::move(take), pos));
        }
        records.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_off",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_off", pos),
                  lxVar("__aster_cn_t_lx_reclen", pos), pos),
            pos));
        loop.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_off", pos),
                  lxVar("__aster_cn_t_lx_n", pos), pos),
            std::move(records), pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_failed", pos),
                  lxNum(0, pos), pos),
            StmtList(lxBreak(pos)), pos));
        fn.body.push_back(
            lxWhile(lxNum(1, pos), std::move(loop), pos));
        fn.body.push_back(mkExprStmt(
            lxCall("close",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos)), pos),
            pos));
        {
            StmtList fail;
            fail.v.push_back(mkAssignStmt(
                "__aster_cn_t_linux_dir_snap_valid", lxNum(0, pos),
                pos));
            fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Ne,
                      lxVar("__aster_cn_t_lx_failed", pos),
                      lxNum(0, pos), pos),
                std::move(fail), pos));
        }
        // Insertion sort, byte-wise ascending. Directory sizes
        // here are listings, not bulk data; O(n^2) with a tiny
        // constant beats a merge sort's extra arena traffic.
        fn.body.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                       lxNum(1, pos), pos));
        {
            StmtList outer;
            outer.v.push_back(mkLetStmt(
                "__aster_cn_t_lx_key", tyPtrToElem(Ty::U8),
                lxTextSlotAt("__aster_cn_t_lx_entries",
                             lxVar("__aster_cn_t_lx_i", pos), pos),
                pos));
            outer.v.push_back(mkLetStmt(
                "__aster_cn_t_lx_j", Ty::I32,
                lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos));
            StmtList shift;
            shift.v.push_back(lxTextSlotStore(
                "__aster_cn_t_lx_entries",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_j", pos),
                      lxNum(1, pos), pos),
                lxTextSlotAt("__aster_cn_t_lx_entries",
                             lxVar("__aster_cn_t_lx_j", pos), pos),
                pos));
            shift.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_j",
                lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_j", pos),
                      lxNum(1, pos), pos),
                pos));
            outer.v.push_back(lxWhile(
                lxBin(Expr::And,
                      lxBin(Expr::Ge,
                            lxVar("__aster_cn_t_lx_j", pos),
                            lxNum(0, pos), pos),
                      lxBin(Expr::Gt,
                            lxCall(
                                "__aster_cn_t_linux_text_compare",
                                ExprList(
                                    lxTextSlotAt(
                                        "__aster_cn_t_lx_entries",
                                        lxVar("__aster_cn_t_lx_j",
                                              pos),
                                        pos),
                                    lxVar("__aster_cn_t_lx_key",
                                          pos)),
                                pos),
                            lxNum(0, pos), pos),
                      pos),
                std::move(shift), pos));
            outer.v.push_back(lxTextSlotStore(
                "__aster_cn_t_lx_entries",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_j", pos),
                      lxNum(1, pos), pos),
                lxVar("__aster_cn_t_lx_key", pos), pos));
            outer.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_i",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos));
            fn.body.push_back(lxWhile(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                      lxVar("__aster_cn_t_lx_total", pos), pos),
                std::move(outer), pos));
        }
        // Cache the snapshot keyed by an arena copy of the path.
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_plen", Ty::I32,
            lxCall("__aster_cn_t_str_length",
                   ExprList(lxVar("__aster_cn_t_lx_path", pos)),
                   pos),
            pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_pcopy", tyPtrToElem(Ty::U8),
            lxAlloc(lxBin(Expr::Add,
                          lxVar("__aster_cn_t_lx_plen", pos),
                          lxNum(1, pos), pos),
                    pos),
            pos));
        {
            StmtList fail;
            fail.v.push_back(mkAssignStmt(
                "__aster_cn_t_linux_dir_snap_valid", lxNum(0, pos),
                pos));
            fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_pcopy", pos),
                      lxNum(0, pos), pos),
                std::move(fail), pos));
        }
        fn.body.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                       lxNum(0, pos), pos));
        {
            StmtList copy;
            copy.v.push_back(lxByteStore(
                "__aster_cn_t_lx_pcopy",
                lxVar("__aster_cn_t_lx_i", pos),
                lxByteAt("__aster_cn_t_lx_path",
                         lxVar("__aster_cn_t_lx_i", pos), pos),
                pos));
            copy.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_i",
                lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                      lxNum(1, pos), pos),
                pos));
            fn.body.push_back(lxWhile(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                      lxVar("__aster_cn_t_lx_plen", pos), pos),
                std::move(copy), pos));
        }
        fn.body.push_back(lxByteStore(
            "__aster_cn_t_lx_pcopy",
            lxVar("__aster_cn_t_lx_plen", pos), lxNum(0, pos),
            pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_dir_snap_path",
            mkCast(lxVar("__aster_cn_t_lx_pcopy", pos), Ty::Ptr,
                   pos),
            pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_dir_snap_entries",
            lxVar("__aster_cn_t_lx_entries", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_dir_snap_count",
            lxVar("__aster_cn_t_lx_total", pos), pos));
        fn.body.push_back(mkAssignStmt(
            "__aster_cn_t_linux_dir_snap_valid", lxNum(1, pos),
            pos));
        fn.body.push_back(returnStmt(
            lxVar("__aster_cn_t_lx_total", pos), pos));
        lxFinish(ctx, fn);
    }
}
void lxDirLockAcquire(StmtList& body, const TNodePos& pos) {
    lxTicketAcquire(body, "__aster_cn_t_linux_dir_lock_next",
                    "__aster_cn_t_linux_dir_lock_serving",
                    "__aster_cn_t_lx_dir_ticket", pos);
}
Stmt lxDirLockRelease(const TNodePos& pos) {
    return lxTicketRelease("__aster_cn_t_linux_dir_lock_serving",
                           "__aster_cn_t_lx_dir_ticket", pos);
}
} // namespace

// Linux取目录条目个数(路径) -> 整数: entries excluding "." and
// "..", from a fresh sorted snapshot; -1 when the directory
// cannot be opened or scanned.
void ensureLinuxDirCount(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dir_count"))
        return;
    ensureLinuxDirState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_dir_count",
                             "Linux取目录条目个数", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    StmtList body;
    lxDirLockAcquire(body, pos);
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_result", Ty::I32,
        lxCall("__aster_cn_t_linux_dir_snapshot",
               ExprList(lxVar("__aster_cn_t_lx_path", pos),
                        lxNum(1, pos)),
               pos),
        pos));
    body.v.push_back(lxDirLockRelease(pos));
    body.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    for (auto& stmt : body.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux取目录条目(路径, 索引) -> 文本: the entry name at the
// index in the sorted snapshot for the path (the cached one
// when it matches, so a count-then-entries listing agrees);
// out of range or unscannable answers the empty text.
void ensureLinuxDirEntry(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dir_entry"))
        return;
    ensureLinuxDirState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_dir_entry",
                             "Linux取目录条目",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_index", Ty::I32);
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_result",
                                tyPtrToElem(Ty::U8),
                                lxEmptyText(ctx, pos), pos));
    StmtList body;
    lxDirLockAcquire(body, pos);
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_count", Ty::I32,
        lxCall("__aster_cn_t_linux_dir_snapshot",
               ExprList(lxVar("__aster_cn_t_lx_path", pos),
                        lxNum(0, pos)),
               pos),
        pos));
    body.v.push_back(lxIf(
        lxBin(Expr::And,
              lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_index", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_index", pos),
                    lxVar("__aster_cn_t_lx_count", pos), pos),
              pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_lx_result",
            lxTextSlotAt("__aster_cn_t_linux_dir_snap_entries",
                         lxVar("__aster_cn_t_lx_index", pos), pos),
            pos)),
        pos));
    body.v.push_back(lxDirLockRelease(pos));
    body.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    for (auto& stmt : body.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux是否为普通文件(路径) -> 整数 1/0: newfstatat following
// symlinks (like 是否为目录's open+fstat), S_IFREG test on
// st_mode (u32 at +16 in the asm-generic struct stat).
void ensureLinuxIsFile(TLoweringContext& ctx,
                       const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_is_file"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_is_file",
                             "Linux是否为普通文件", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_path", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(128, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("__aster_cn_t_newfstatat",
               ExprList(lxNum(-100, pos),
                        lxVar("__aster_cn_t_lx_path", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNum(0, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxBin(Expr::BitAnd,
                    lxFieldAt("__aster_cn_t_lx_buf", Ty::I32, 4,
                              pos),
                    lxNum(61440, pos), pos),
              lxNum(32768, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

namespace {
// clock_gettime(clockid) as nanoseconds; 0 on failure.
void ensureLinuxClockNs(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_clock_ns"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_clock_ns",
                             "Linux时钟纳秒", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_clock", Ty::I32);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(16, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("clock_gettime",
               ExprList(lxVar("__aster_cn_t_lx_clock", pos),
                        lxVar("__aster_cn_t_lx_buf", pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    // timespec: sec i64 at +0, nsec i64 at +8.
    fn.body.push_back(returnStmt(
        lxBin(Expr::Add,
              lxBin(Expr::Mul,
                    lxFieldAt("__aster_cn_t_lx_buf", Ty::I64, 0, pos),
                    mkNumL(1000000000ULL, pos), pos),
              lxFieldAt("__aster_cn_t_lx_buf", Ty::I64, 1, pos), pos),
        pos));
    lxFinish(ctx, fn);
}
} // namespace

// Linux当前时间戳毫秒() -> 长整数: CLOCK_REALTIME milliseconds
// (the 结绳 取当前时间戳 unit, System.currentTimeMillis).
void ensureLinuxTimeMs(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_time_ms"))
        return;
    ensureLinuxClockNs(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_time_ms",
                             "Linux当前时间戳毫秒", Ty::I64);
    fn.body.push_back(returnStmt(
        lxBin(Expr::Div,
              lxCall("__aster_cn_t_linux_clock_ns",
                     ExprList(lxNum(0, pos)), pos),
              mkNumL(1000000ULL, pos), pos),
        pos));
    lxFinish(ctx, fn);
}
// Linux当前纳秒时间戳() -> 长整数: CLOCK_MONOTONIC nanoseconds
// (the 结绳 取当前纳秒时间戳 unit, System.nanoTime).
void ensureLinuxTimeNs(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_time_ns"))
        return;
    ensureLinuxClockNs(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_time_ns",
                             "Linux当前纳秒时间戳", Ty::I64);
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_linux_clock_ns",
               ExprList(lxNum(1, pos)), pos),
        pos));
    lxFinish(ctx, fn);
}
// Linux延时毫秒(长整数) -> 整数 1/0: nanosleep, retrying with the
// kernel-written remainder on EINTR. Non-positive answers 1
// without sleeping.
void ensureLinuxDelayMs(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_delay_ms"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_delay_ms",
                             "Linux延时毫秒", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_ms", Ty::I64);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Le, lxVar("__aster_cn_t_lx_ms", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_req", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(32, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_req", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_rem", tyPtrToElem(Ty::U8),
        lxBin(Expr::Add, lxVar("__aster_cn_t_lx_req", pos),
              lxNum(16, pos), pos),
        pos));
    // req = { ms / 1000, (ms % 1000) * 1000000 }
    fn.body.push_back(lxFieldStore(
        "__aster_cn_t_lx_req", Ty::I64, 0,
        lxBin(Expr::Div, lxVar("__aster_cn_t_lx_ms", pos),
              lxNum(1000, pos), pos),
        pos));
    fn.body.push_back(lxFieldStore(
        "__aster_cn_t_lx_req", Ty::I64, 1,
        lxBin(Expr::Mul,
              lxBin(Expr::Mod, lxVar("__aster_cn_t_lx_ms", pos),
                    lxNum(1000, pos), pos),
              lxNum(1000000, pos), pos),
        pos));
    StmtList loop;
    loop.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("nanosleep",
               ExprList(lxVar("__aster_cn_t_lx_req", pos),
                        lxVar("__aster_cn_t_lx_rem", pos)),
               pos),
        pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        StmtList(lxBreak(pos)), pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(-4, pos), pos),
        StmtList(returnStmt(lxNum(0, pos), pos)), pos));
    // EINTR: req = rem, sleep the remainder.
    loop.v.push_back(lxFieldStore(
        "__aster_cn_t_lx_req", Ty::I64, 0,
        lxFieldAt("__aster_cn_t_lx_rem", Ty::I64, 0, pos), pos));
    loop.v.push_back(lxFieldStore(
        "__aster_cn_t_lx_req", Ty::I64, 1,
        lxFieldAt("__aster_cn_t_lx_rem", Ty::I64, 1, pos), pos));
    fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    fn.body.push_back(returnStmt(lxNum(1, pos), pos));
    lxFinish(ctx, fn);
}

// ---------------------------------------------------------------------------
// Linux 基本库 network / signal primitives (stdlib-t-linux/网络操作.t):
// TCP connect/listen/accept/send/recv, UDP create/bind/sendto/recvfrom,
// kill / rt_sigaction (ignore/default only) / getpid, all over the raw
// socket/bind/listen/accept/connect/getsockname/sendto/recvfrom/
// setsockopt/kill/rt_sigaction/getpid syscall intrinsics plus the
// arena, zero libc. Host names are IPv4 dotted quads or "localhost"
// only — there is no DNS resolver without libc (documented deviation
// in 网络操作.t). Text is NUL-terminated UTF-8, so a received chunk
// containing NUL bytes reads back truncated at the first NUL (the
// 文本 representation limit). Sends use MSG_NOSIGNAL so a closed peer
// answers failure instead of killing the process with SIGPIPE.
// ---------------------------------------------------------------------------
namespace {
E lxNull(const TNodePos& pos) {
    return mkCast(lxNum(0, pos), Ty::Ptr, pos);
}
Stmt lxAddAssign(const char* name, E by, const TNodePos& pos) {
    return mkAssignStmt(
        name, lxBin(Expr::Add, lxVar(name, pos), std::move(by), pos),
        pos);
}
// let buf = alloc(size); if (buf == 0) return fail;
void lxDeclareNetBuf(Function& fn, int64_t size, int64_t fail,
                     const TNodePos& pos) {
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_buf",
                                tyPtrToElem(Ty::U8),
                                lxAlloc(lxNum(size, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(fail, pos), pos));
}
// if (port < 0 || port > 65535) return fail; (two ifs, no reliance
// on short-circuit evaluation)
void lxCheckPort(Function& fn, const char* name, int64_t fail,
                 const TNodePos& pos) {
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar(name, pos), lxNum(0, pos), pos),
        lxNum(fail, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Gt, lxVar(name, pos), lxNum(65535, pos), pos),
        lxNum(fail, pos), pos));
}
void ensureLinuxParseIpv4(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_parse_ipv4"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_parse_ipv4",
                             "Linux解析IPv4", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_out", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_text", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    // "localhost" exact match, nested so no byte past the NUL is
    // ever read: out = 127.0.0.1, return 1.
    {
        StmtList inner;
        const int ip[4] = {127, 0, 0, 1};
        for (int k = 0; k < 4; ++k)
            inner.v.push_back(lxByteStore("__aster_cn_t_lx_out",
                                          lxNum(k, pos),
                                          lxNum(ip[k], pos), pos));
        inner.v.push_back(returnStmt(lxNum(1, pos), pos));
        const char* name = "localhost";
        for (int k = 9; k >= 0; --k) {
            int want = k < 9 ? static_cast<unsigned char>(name[k]) : 0;
            StmtList wrap;
            wrap.v.push_back(lxIf(
                lxBin(Expr::Eq,
                      lxByteAt("__aster_cn_t_lx_text", lxNum(k, pos),
                               pos),
                      lxNum(want, pos), pos),
                std::move(inner), pos));
            inner = std::move(wrap);
        }
        for (Stmt& s : inner.v) fn.body.push_back(std::move(s));
    }
    // Dotted quad: four decimal parts 0..255 separated by '.',
    // the whole text consumed.
    fn.body.push_back(
        mkLetStmt("__aster_cn_t_lx_i", Ty::I32, lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_part", Ty::I32,
                                lxNum(0, pos), pos));
    StmtList parts;
    parts.v.push_back(mkLetStmt("__aster_cn_t_lx_val", Ty::I32,
                                lxNum(0, pos), pos));
    parts.v.push_back(mkLetStmt("__aster_cn_t_lx_digits", Ty::I32,
                                lxNum(0, pos), pos));
    {
        StmtList digits;
        digits.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_val",
            lxBin(Expr::Add,
                  lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_val", pos),
                        lxNum(10, pos), pos),
                  lxBin(Expr::Sub,
                        lxByteAt("__aster_cn_t_lx_text",
                                 lxVar("__aster_cn_t_lx_i", pos), pos),
                        lxNum(48, pos), pos),
                  pos),
            pos));
        digits.v.push_back(ifReturn(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_val", pos),
                  lxNum(255, pos), pos),
            lxNum(0, pos), pos));
        digits.v.push_back(
            lxAddAssign("__aster_cn_t_lx_digits", lxNum(1, pos), pos));
        digits.v.push_back(
            lxAddAssign("__aster_cn_t_lx_i", lxNum(1, pos), pos));
        parts.v.push_back(lxWhile(
            lxBin(Expr::And,
                  lxBin(Expr::Ge,
                        lxByteAt("__aster_cn_t_lx_text",
                                 lxVar("__aster_cn_t_lx_i", pos), pos),
                        lxNum(48, pos), pos),
                  lxBin(Expr::Le,
                        lxByteAt("__aster_cn_t_lx_text",
                                 lxVar("__aster_cn_t_lx_i", pos), pos),
                        lxNum(57, pos), pos),
                  pos),
            std::move(digits), pos));
    }
    parts.v.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_digits", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    parts.v.push_back(lxByteStore("__aster_cn_t_lx_out",
                                  lxVar("__aster_cn_t_lx_part", pos),
                                  lxVar("__aster_cn_t_lx_val", pos),
                                  pos));
    parts.v.push_back(
        lxAddAssign("__aster_cn_t_lx_part", lxNum(1, pos), pos));
    {
        StmtList sep;
        sep.v.push_back(ifReturn(
            lxBin(Expr::Ne,
                  lxByteAt("__aster_cn_t_lx_text",
                           lxVar("__aster_cn_t_lx_i", pos), pos),
                  lxNum(46, pos), pos),
            lxNum(0, pos), pos));
        sep.v.push_back(
            lxAddAssign("__aster_cn_t_lx_i", lxNum(1, pos), pos));
        parts.v.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_part", pos),
                  lxNum(4, pos), pos),
            std::move(sep), pos));
    }
    fn.body.push_back(lxWhile(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_part", pos),
              lxNum(4, pos), pos),
        std::move(parts), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne,
              lxByteAt("__aster_cn_t_lx_text",
                       lxVar("__aster_cn_t_lx_i", pos), pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(returnStmt(lxNum(1, pos), pos));
    lxFinish(ctx, fn);
}
// sockaddr_in into buf (16 bytes): family AF_INET, port big-endian,
// IPv4 bytes from ip (null ip = 0.0.0.0), rest zero.
void ensureLinuxSockaddr(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_sockaddr"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_sockaddr",
                             "Linux构造地址", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_port", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_ip", tyPtrToElem(Ty::U8));
    for (int k = 0; k < 16; ++k)
        fn.body.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                      lxNum(k, pos), lxNum(0, pos),
                                      pos));
    fn.body.push_back(lxByteStore("__aster_cn_t_lx_buf", lxNum(0, pos),
                                  lxNum(2, pos), pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxNum(2, pos),
        lxBin(Expr::Div, lxVar("__aster_cn_t_lx_port", pos),
              lxNum(256, pos), pos),
        pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxNum(3, pos),
        lxBin(Expr::Mod, lxVar("__aster_cn_t_lx_port", pos),
              lxNum(256, pos), pos),
        pos));
    StmtList copy;
    for (int k = 0; k < 4; ++k)
        copy.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxNum(4 + k, pos),
            lxByteAt("__aster_cn_t_lx_ip", lxNum(k, pos), pos), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_ip", pos),
              lxNum(0, pos), pos),
        std::move(copy), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}
E lxSockaddrCall(E port, E ip, const TNodePos& pos) {
    return lxCall("__aster_cn_t_linux_sockaddr",
                  ExprList(lxVar("__aster_cn_t_lx_buf", pos),
                           std::move(port), std::move(ip)),
                  pos);
}
E lxBufPlus(int64_t off, const TNodePos& pos) {
    return lxBin(Expr::Add, lxVar("__aster_cn_t_lx_buf", pos),
                 lxNum(off, pos), pos);
}
} // namespace

// Linux网络连接服务器(主机, 端口) -> 整数 fd, -1 on failure.
void ensureLinuxNetConnect(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_connect"))
        return;
    ensureArena(ctx, pos);
    ensureLinuxParseIpv4(ctx, pos);
    ensureLinuxSockaddr(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_net_connect",
                             "Linux网络连接服务器", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_host", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_port", Ty::I32);
    lxCheckPort(fn, "__aster_cn_t_lx_port", -1, pos);
    lxDeclareNetBuf(fn, 32, -1, pos);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxCall("__aster_cn_t_linux_parse_ipv4",
                     ExprList(lxVar("__aster_cn_t_lx_host", pos),
                              lxBufPlus(16, pos)),
                     pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkExprStmt(
        lxSockaddrCall(lxVar("__aster_cn_t_lx_port", pos),
                       lxBufPlus(16, pos), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_fd", Ty::I32,
        lxCall("socket",
               ExprList(lxNum(2, pos), lxNum(1, pos), lxNum(0, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("connect",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNum(16, pos)),
               pos),
        pos));
    {
        StmtList fail;
        fail.v.push_back(mkExprStmt(
            lxCall("close",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos)), pos),
            pos));
        fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
                  lxNum(0, pos), pos),
            std::move(fail), pos));
    }
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_fd", pos), pos));
    lxFinish(ctx, fn);
}

// Linux网络监听端口(端口) -> 整数 fd, -1 on failure. Binds
// 0.0.0.0 with SO_REUSEADDR; port 0 picks a free port (read it
// back with Linux网络本地端口).
void ensureLinuxNetListen(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_listen"))
        return;
    ensureArena(ctx, pos);
    ensureLinuxSockaddr(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_net_listen",
                             "Linux网络监听端口", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_port", Ty::I32);
    lxCheckPort(fn, "__aster_cn_t_lx_port", -1, pos);
    lxDeclareNetBuf(fn, 32, -1, pos);
    fn.body.push_back(mkExprStmt(
        lxSockaddrCall(lxVar("__aster_cn_t_lx_port", pos),
                       lxNull(pos), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_fd", Ty::I32,
        lxCall("socket",
               ExprList(lxNum(2, pos), lxNum(1, pos), lxNum(0, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    // SO_REUSEADDR (SOL_SOCKET=1, optname=2), value 1 at buf+16.
    fn.body.push_back(lxFieldStore("__aster_cn_t_lx_buf", Ty::I32, 4,
                                   lxNum(1, pos), pos));
    fn.body.push_back(mkExprStmt(
        lxCall("setsockopt",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxNum(1, pos), lxNum(2, pos),
                        lxBufPlus(16, pos), lxNum(4, pos)),
               pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("bind",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNum(16, pos)),
               pos),
        pos));
    {
        StmtList fail;
        fail.v.push_back(mkExprStmt(
            lxCall("close",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos)), pos),
            pos));
        fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
                  lxNum(0, pos), pos),
            std::move(fail), pos));
    }
    fn.body.push_back(mkAssignStmt(
        "__aster_cn_t_lx_r",
        lxCall("listen",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxNum(128, pos)),
               pos),
        pos));
    {
        StmtList fail;
        fail.v.push_back(mkExprStmt(
            lxCall("close",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos)), pos),
            pos));
        fail.v.push_back(returnStmt(lxNum(-1, pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
                  lxNum(0, pos), pos),
            std::move(fail), pos));
    }
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_fd", pos), pos));
    lxFinish(ctx, fn);
}

// Linux网络本地端口(fd) -> 整数, -1 on failure.
void ensureLinuxNetLocalPort(TLoweringContext& ctx,
                             const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_local_port"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_net_local_port",
                             "Linux网络本地端口", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    lxDeclareNetBuf(fn, 32, -1, pos);
    fn.body.push_back(lxFieldStore("__aster_cn_t_lx_buf", Ty::I32, 4,
                                   lxNum(16, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("getsockname",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxBufPlus(16, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(returnStmt(
        lxBin(Expr::Add,
              lxBin(Expr::Mul,
                    lxByteAt("__aster_cn_t_lx_buf", lxNum(2, pos),
                             pos),
                    lxNum(256, pos), pos),
              lxByteAt("__aster_cn_t_lx_buf", lxNum(3, pos), pos),
              pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux网络接受连接(fd) -> 整数 client fd, -1 on failure.
// Blocking; EINTR retries. accept4(242, flags 0), not
// accept(202): Android app seccomp kills accept with SIGSYS
// (device-verified 2026-12-20, NX789J Termux), bionic uses
// accept4 itself.
void ensureLinuxNetAccept(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_accept"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_net_accept",
                             "Linux网络接受连接", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_n", Ty::I32,
                                lxNum(-1, pos), pos));
    StmtList loop;
    loop.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_n",
        lxCall("accept4",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxNull(pos), lxNull(pos), lxNum(0, pos)),
               pos),
        pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(-4, pos), pos),
        StmtList(lxBreak(pos)), pos));
    fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_n", pos), pos));
    lxFinish(ctx, fn);
}

// Linux网络发送文本(fd, 文本) -> 整数 1/0: whole text, partial
// sends looped, EINTR retried, MSG_NOSIGNAL.
void ensureLinuxNetSend(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_send"))
        return;
    ensureStrLength(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_net_send",
                             "Linux网络发送文本", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_text", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_len", Ty::I32,
        lxCall("__aster_cn_t_str_length",
               ExprList(lxVar("__aster_cn_t_lx_text", pos)), pos),
        pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_off", Ty::I32,
                                lxNum(0, pos), pos));
    StmtList loop;
    loop.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_n", Ty::I32,
        lxCall("sendto",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxBin(Expr::Add,
                              lxVar("__aster_cn_t_lx_text", pos),
                              lxVar("__aster_cn_t_lx_off", pos), pos),
                        lxBin(Expr::Sub,
                              lxVar("__aster_cn_t_lx_len", pos),
                              lxVar("__aster_cn_t_lx_off", pos), pos),
                        lxNum(16384, pos), lxNull(pos),
                        lxNum(0, pos)),
               pos),
        pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(-4, pos), pos),
        StmtList(lxContinue(pos)), pos));
    loop.v.push_back(ifReturn(
        lxBin(Expr::Le, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    loop.v.push_back(lxAddAssign("__aster_cn_t_lx_off",
                                 lxVar("__aster_cn_t_lx_n", pos),
                                 pos));
    fn.body.push_back(lxWhile(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_off", pos),
              lxVar("__aster_cn_t_lx_len", pos), pos),
        std::move(loop), pos));
    fn.body.push_back(returnStmt(lxNum(1, pos), pos));
    lxFinish(ctx, fn);
}

// Linux网络接收文本(fd, 最大长度) -> 文本: one recvfrom (TCP chunk
// or one datagram; the source address is not reported). Closed /
// error / non-positive cap answers the empty text. Cap is clamped
// to 16 MiB. EINTR retries.
void ensureLinuxNetRecv(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_recv"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_net_recv",
                             "Linux网络接收文本",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_max", Ty::I32);
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_cap", Ty::I32,
                                lxVar("__aster_cn_t_lx_max", pos),
                                pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_cap", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_cap", lxNum(0, pos),
                              pos)),
        pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_cap", pos),
              lxNum(16777216, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_cap",
                              lxNum(16777216, pos), pos)),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxBin(Expr::Add, lxVar("__aster_cn_t_lx_cap", pos),
                      lxNum(1, pos), pos),
                pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    {
        auto empty = [&]() {
            StmtList list;
            list.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                         lxNum(0, pos),
                                         lxNum(0, pos), pos));
            list.v.push_back(
                returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
            return list;
        };
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
                  lxNum(0, pos), pos),
            empty(), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_cap", pos),
                  lxNum(0, pos), pos),
            empty(), pos));
    }
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_n", Ty::I32,
                                lxNum(-1, pos), pos));
    StmtList loop;
    loop.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_n",
        lxCall("recvfrom",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxVar("__aster_cn_t_lx_cap", pos),
                        lxNum(0, pos), lxNull(pos), lxNull(pos)),
               pos),
        pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(-4, pos), pos),
        StmtList(lxBreak(pos)), pos));
    fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_n", lxNum(0, pos),
                              pos)),
        pos));
    fn.body.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                  lxVar("__aster_cn_t_lx_n", pos),
                                  lxNum(0, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}

// Linux网络关闭(fd) -> 整数 1/0.
void ensureLinuxNetClose(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_net_close"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_net_close",
                             "Linux网络关闭", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("close", ExprList(lxVar("__aster_cn_t_lx_fd", pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

// Linux数据报创建() -> 整数 fd, -1 on failure.
void ensureLinuxUdpCreate(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_udp_create"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_udp_create",
                             "Linux数据报创建", Ty::I32);
    fn.body.push_back(returnStmt(
        lxCall("socket",
               ExprList(lxNum(2, pos), lxNum(2, pos), lxNum(0, pos)),
               pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux数据报绑定(fd, 端口) -> 整数 1/0. Binds 0.0.0.0; port 0
// picks a free port (Linux网络本地端口 reads it back).
void ensureLinuxUdpBind(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_udp_bind"))
        return;
    ensureArena(ctx, pos);
    ensureLinuxSockaddr(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_udp_bind",
                             "Linux数据报绑定", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_port", Ty::I32);
    lxCheckPort(fn, "__aster_cn_t_lx_port", 0, pos);
    lxDeclareNetBuf(fn, 32, 0, pos);
    fn.body.push_back(mkExprStmt(
        lxSockaddrCall(lxVar("__aster_cn_t_lx_port", pos),
                       lxNull(pos), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("bind",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNum(16, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

// Linux数据报发送到(fd, 主机, 端口, 文本) -> 整数 1/0. One
// datagram (empty text sends a zero-length datagram); a text
// longer than one datagram allows answers 0 from the kernel.
void ensureLinuxUdpSend(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_udp_send"))
        return;
    ensureArena(ctx, pos);
    ensureStrLength(ctx, pos);
    ensureLinuxParseIpv4(ctx, pos);
    ensureLinuxSockaddr(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_udp_send",
                             "Linux数据报发送到", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_host", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_port", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    lxCheckPort(fn, "__aster_cn_t_lx_port", 0, pos);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_fd", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_text", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    lxDeclareNetBuf(fn, 32, 0, pos);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxCall("__aster_cn_t_linux_parse_ipv4",
                     ExprList(lxVar("__aster_cn_t_lx_host", pos),
                              lxBufPlus(16, pos)),
                     pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkExprStmt(
        lxSockaddrCall(lxVar("__aster_cn_t_lx_port", pos),
                       lxBufPlus(16, pos), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_len", Ty::I32,
        lxCall("__aster_cn_t_str_length",
               ExprList(lxVar("__aster_cn_t_lx_text", pos)), pos),
        pos));
    // One datagram: a single sendto, EINTR retried. A partial
    // answer is a failure, never a second datagram.
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_n", Ty::I32,
                                lxNum(-1, pos), pos));
    {
        StmtList loop;
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_n",
            lxCall("sendto",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                            lxVar("__aster_cn_t_lx_text", pos),
                            lxVar("__aster_cn_t_lx_len", pos),
                            lxNum(16384, pos),
                            lxVar("__aster_cn_t_lx_buf", pos),
                            lxNum(16, pos)),
                   pos),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_n", pos),
                  lxNum(-4, pos), pos),
            StmtList(lxBreak(pos)), pos));
        fn.body.push_back(
            lxWhile(lxNum(1, pos), std::move(loop), pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
              lxVar("__aster_cn_t_lx_len", pos), pos),
        lxNum(1, pos), pos));
    // EPERM fallback: some sandboxed environments refuse sendto
    // with an explicit destination while allowing a connected
    // socket. connect + send + disconnect (AF_UNSPEC) delivers
    // the same datagram and restores the unconnected state, so
    // later receives are not peer-filtered. On plain Linux the
    // sendto above succeeds and this path never runs.
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_n", pos),
              lxNum(-1, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("connect",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNum(16, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    {
        StmtList loop;
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_n",
            lxCall("sendto",
                   ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                            lxVar("__aster_cn_t_lx_text", pos),
                            lxVar("__aster_cn_t_lx_len", pos),
                            lxNum(16384, pos), lxNull(pos),
                            lxNum(0, pos)),
                   pos),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_n", pos),
                  lxNum(-4, pos), pos),
            StmtList(lxBreak(pos)), pos));
        fn.body.push_back(
            lxWhile(lxNum(1, pos), std::move(loop), pos));
    }
    // Disconnect: family AF_UNSPEC (0) in the same buffer.
    fn.body.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                  lxNum(0, pos), lxNum(0, pos),
                                  pos));
    fn.body.push_back(mkExprStmt(
        lxCall("connect",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNum(16, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_n", pos),
              lxVar("__aster_cn_t_lx_len", pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

// Linux发送信号(进程号, 信号号) -> 整数 1/0 (kill; signal 0 is
// the existence/permission probe).
void ensureLinuxSigKill(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_sig_kill"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_sig_kill",
                             "Linux发送信号", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_pid", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_sig", Ty::I32);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("kill",
               ExprList(lxVar("__aster_cn_t_lx_pid", pos),
                        lxVar("__aster_cn_t_lx_sig", pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

// Linux设置信号处理(信号号, 模式) -> 整数 1/0: mode 1 = SIG_IGN,
// mode 0 = SIG_DFL, via rt_sigaction with a zeroed kernel
// sigaction (handler, flags, restorer, mask; sigsetsize 8).
// Switching a signal with a registered callback (below) to
// ignore/default stops the callback and its counter; the stale
// registry entry is simply never called again.
void ensureLinuxSigAction(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_sig_action"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_sig_action",
                             "Linux设置信号处理", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_sig", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_mode", Ty::I32);
    lxDeclareNetBuf(fn, 64, 0, pos);
    for (int k = 0; k < 8; ++k)
        fn.body.push_back(lxFieldStore("__aster_cn_t_lx_buf",
                                       Ty::I64, k, lxNum(0, pos),
                                       pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_mode", pos),
              lxNum(0, pos), pos),
        StmtList(lxFieldStore("__aster_cn_t_lx_buf", Ty::I64, 0,
                              lxNum(1, pos), pos)),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_r", Ty::I32,
        lxCall("rt_sigaction",
               ExprList(lxVar("__aster_cn_t_lx_sig", pos),
                        lxVar("__aster_cn_t_lx_buf", pos),
                        lxNull(pos), lxNum(8, pos)),
               pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

namespace {
// Signal-callback state (信号.注册处理 / 信号.取触发次数):
// per-signal atomic counters and handler objects, indexed by
// signal-1 for signals 1..64, arena allocated on first
// registration. The kernel handler below runs in signal
// context: it only bumps the counter (atomic add) and, when an
// object is registered, dispatches its 被触发 event — the
// async-signal-safety contract in 网络操作.t restricts that
// event to flag/counter writes. Registration runs under a
// ticket lock; the handler itself never locks (the counter
// table pointer and the object slot are single aligned words,
// written before rt_sigaction installs the handler).
void ensureLinuxSigState(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_sig_handler"))
        return;
    auto handlerClass = ctx.classes.find("信号处理器");
    if (handlerClass == ctx.classes.end() ||
        handlerClass->second.sid < 0 ||
        handlerClass->second.vtableSid < 0)
        fail(pos, "Linux注册信号处理 requires the 信号处理器 "
                  "class from stdlib-t-linux/网络操作.t");
    ensureArena(ctx, pos);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_sig_lock_next",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_sig_lock_serving",
                       Ty::I32);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_sig_counters",
                       Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_sig_handlers",
                       Ty::Ptr);
    {
        // The rt_sigreturn restorer trampoline. Codegen emits
        // this one function bare (mov x8,#139; svc #0) because
        // any prologue would move SP off the sigframe; the body
        // here only gives sema/annotate a well-typed shape.
        Function fn = lxFunction("__aster_cn_t_linux_sig_restorer",
                                 "Linux信号返回跳板", Ty::Void);
        fn.body.push_back(mkExprStmt(
            lxCall("__aster_cn_t_rt_sigreturn", ExprList(), pos),
            pos));
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        lxFinish(ctx, fn);
    }
    {
        // Kernel handler: entered with x0 = signal number, x30 =
        // the restorer, SP at the sigframe. Returning normally
        // lands in the restorer, whose rt_sigreturn restores the
        // interrupted context wholesale — so this function may
        // clobber caller-saved registers like any other, and
        // must not allocate, lock, or call into the runtime
        // beyond the counter bump and the event dispatch.
        Function fn = lxFunction("__aster_cn_t_linux_sig_handler",
                                 "Linux信号处理入口", Ty::Void);
        addParam(fn, "__aster_cn_t_lx_sig", Ty::I32);
        fn.body.push_back(lxIf(
            lxBin(Expr::Or,
                  lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_sig", pos),
                        lxNum(1, pos), pos),
                  lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_sig", pos),
                        lxNum(64, pos), pos),
                  pos),
            StmtList(mkStmt(Stmt::Return, pos)), pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_counters", Ty::Ptr,
            lxVar("__aster_cn_t_linux_sig_counters", pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne,
                  lxVar("__aster_cn_t_lx_counters", pos),
                  lxNum(0, pos), pos),
            StmtList(mkExprStmt(
                lxCall(
                    "atomic_add_fetch_i32",
                    ExprList(
                        mkCast(
                            lxBin(
                                Expr::Add,
                                mkCast(lxVar("__aster_cn_t_lx_"
                                             "counters",
                                             pos),
                                       Ty::I64, pos),
                                lxBin(Expr::Mul,
                                      lxBin(Expr::Sub,
                                            lxVar("__aster_cn_t_lx_"
                                                  "sig",
                                                  pos),
                                            lxNum(1, pos), pos),
                                      lxNum(4, pos), pos),
                                pos),
                            Ty::Ptr, pos),
                        lxNum(1, pos)),
                    pos),
                pos)),
            pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_handlers", Ty::Ptr,
            lxVar("__aster_cn_t_linux_sig_handlers", pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Eq,
                  lxVar("__aster_cn_t_lx_handlers", pos),
                  lxNum(0, pos), pos),
            StmtList(mkStmt(Stmt::Return, pos)), pos));
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_obj", Ty::Ptr,
            mkCast(lxTextSlotAt(
                       "__aster_cn_t_lx_handlers",
                       lxBin(Expr::Sub,
                             lxVar("__aster_cn_t_lx_sig", pos),
                             lxNum(1, pos), pos),
                       pos),
                   Ty::Ptr, pos),
            pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_obj", pos),
                  lxNum(0, pos), pos),
            StmtList(mkStmt(Stmt::Return, pos)), pos));
        {
            // Virtual dispatch to 信号处理器.被触发(self, sig),
            // the 线程.被启动 entry shape.
            E vptr = mkExpr(Expr::Field, pos);
            vptr->a = mkCast(lxVar("__aster_cn_t_lx_obj", pos),
                             Ty::ptrTo(handlerClass->second.sid),
                             pos);
            vptr->name = "__aster_cn_vptr";
            E slot = mkExpr(Expr::Field, pos);
            slot->a = mkCast(
                std::move(vptr),
                Ty::ptrTo(handlerClass->second.vtableSid), pos);
            slot->name =
                "__aster_cn_slot_" + hexPart("被触发");
            E call = mkExpr(Expr::FieldCall, pos);
            call->a = std::move(slot);
            call->args.push_back(
                lxVar("__aster_cn_t_lx_obj", pos));
            call->args.push_back(
                lxVar("__aster_cn_t_lx_sig", pos));
            fn.body.push_back(mkExprStmt(std::move(call), pos));
        }
        fn.body.push_back(mkStmt(Stmt::Return, pos));
        lxFinish(ctx, fn);
    }
}
} // namespace

// Linux注册信号处理(信号号, 处理器) -> 整数 1/0: rt_sigaction
// with the kernel handler above, SA_RESTORER pointing at the
// rt_sigreturn trampoline, and SA_RESTART so interrupted
// syscalls resume (the library's own loops also handle EINTR).
// Re-registering a signal replaces the handler object; the
// counter keeps counting. Signals 9/19 and numbers outside
// 1..64, and a null handler object, answer 0.
void ensureLinuxSigRegister(TLoweringContext& ctx,
                            const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_sig_register"))
        return;
    ensureLinuxSigState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_sig_register",
                             "Linux注册信号处理", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_sig", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Or,
                    lxBin(Expr::Lt,
                          lxVar("__aster_cn_t_lx_sig", pos),
                          lxNum(1, pos), pos),
                    lxBin(Expr::Gt,
                          lxVar("__aster_cn_t_lx_sig", pos),
                          lxNum(64, pos), pos),
                    pos),
              lxBin(Expr::Or,
                    lxBin(Expr::Eq,
                          lxVar("__aster_cn_t_lx_sig", pos),
                          lxNum(9, pos), pos),
                    lxBin(Expr::Or,
                          lxBin(Expr::Eq,
                                lxVar("__aster_cn_t_lx_sig", pos),
                                lxNum(19, pos), pos),
                          lxBin(Expr::Eq,
                                lxVar("__aster_cn_t_lx_obj", pos),
                                lxNum(0, pos), pos),
                          pos),
                    pos),
              pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_result", Ty::I32,
                                lxNum(0, pos), pos));
    StmtList body;
    lxTicketAcquire(body, "__aster_cn_t_linux_sig_lock_next",
                    "__aster_cn_t_linux_sig_lock_serving",
                    "__aster_cn_t_lx_sig_ticket", pos);
    body.v.push_back(lxIf(
        lxBin(Expr::Eq,
              lxVar("__aster_cn_t_linux_sig_counters", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_linux_sig_counters",
            mkCast(lxAlloc(lxNum(256, pos), pos), Ty::Ptr, pos),
            pos)),
        pos));
    body.v.push_back(lxIf(
        lxBin(Expr::Eq,
              lxVar("__aster_cn_t_linux_sig_handlers", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt(
            "__aster_cn_t_linux_sig_handlers",
            mkCast(lxAlloc(lxNum(512, pos), pos), Ty::Ptr, pos),
            pos)),
        pos));
    {
        StmtList install;
        install.v.push_back(lxTextSlotStore(
            "__aster_cn_t_linux_sig_handlers",
            lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_sig", pos),
                  lxNum(1, pos), pos),
            lxVar("__aster_cn_t_lx_obj", pos), pos));
        install.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
            lxAlloc(lxNum(64, pos), pos), pos));
        StmtList act;
        for (int k = 0; k < 8; ++k)
            act.v.push_back(lxFieldStore("__aster_cn_t_lx_buf",
                                         Ty::I64, k,
                                         lxNum(0, pos), pos));
        act.v.push_back(lxFieldStore(
            "__aster_cn_t_lx_buf", Ty::I64, 0,
            mkCast(mkVar("__aster_cn_t_linux_sig_handler", pos),
                   Ty::I64, pos),
            pos));
        // SA_RESTORER 0x04000000 | SA_RESTART 0x10000000
        // (asm-generic, aarch64).
        act.v.push_back(lxFieldStore("__aster_cn_t_lx_buf",
                                     Ty::I64, 1,
                                     lxNum(335544320, pos), pos));
        act.v.push_back(lxFieldStore(
            "__aster_cn_t_lx_buf", Ty::I64, 2,
            mkCast(mkVar("__aster_cn_t_linux_sig_restorer", pos),
                   Ty::I64, pos),
            pos));
        act.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_r", Ty::I32,
            lxCall("rt_sigaction",
                   ExprList(lxVar("__aster_cn_t_lx_sig", pos),
                            lxVar("__aster_cn_t_lx_buf", pos),
                            lxNull(pos), lxNum(8, pos)),
                   pos),
            pos));
        act.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_r", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_result",
                                  lxNum(1, pos), pos)),
            pos));
        install.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_buf", pos),
                  lxNum(0, pos), pos),
            std::move(act), pos));
        body.v.push_back(lxIf(
            lxBin(Expr::And,
                  lxBin(Expr::Ne,
                        lxVar("__aster_cn_t_linux_sig_counters",
                              pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Ne,
                        lxVar("__aster_cn_t_linux_sig_handlers",
                              pos),
                        lxNum(0, pos), pos),
                  pos),
            std::move(install), pos));
    }
    body.v.push_back(lxTicketRelease(
        "__aster_cn_t_linux_sig_lock_serving",
        "__aster_cn_t_lx_sig_ticket", pos));
    body.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    for (auto& stmt : body.v) fn.body.push_back(std::move(stmt));
    lxFinish(ctx, fn);
}

// Linux信号触发次数(信号号) -> 整数: arrivals since the first
// registration (atomic load); 0 when never registered, -1 for
// a signal number outside 1..64.
void ensureLinuxSigCount(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_sig_count"))
        return;
    ensureLinuxSigState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_sig_count",
                             "Linux信号触发次数", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_sig", Ty::I32);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_sig", pos),
                    lxNum(1, pos), pos),
              lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_sig", pos),
                    lxNum(64, pos), pos),
              pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxVar("__aster_cn_t_linux_sig_counters", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(returnStmt(
        lxCall("atomic_load_i32",
               ExprList(mkCast(
                   lxBin(Expr::Add,
                         mkCast(lxVar("__aster_cn_t_linux_sig_"
                                      "counters",
                                      pos),
                                Ty::I64, pos),
                         lxBin(Expr::Mul,
                               lxBin(Expr::Sub,
                                     lxVar("__aster_cn_t_lx_sig",
                                           pos),
                                     lxNum(1, pos), pos),
                               lxNum(4, pos), pos),
                         pos),
                   Ty::Ptr, pos)),
               pos),
        pos));
    lxFinish(ctx, fn);
}

// ---------------------------------------------------------------------------
// Linux 基本库 conversion / text / format primitives (stdlib-t-linux
// 工具类.t + 基本类型.t + 控制台.格式化输出): integer/decimal to
// text, text to integer, byte length, substring search, byte access,
// substring, and the printf-subset formatter. All arena allocated,
// zero libc; a program only carries the primitives it calls (same
// functionNames guard as the primitives above). Text is
// NUL-terminated UTF-8; lengths and indexes are byte counts.
// ---------------------------------------------------------------------------
namespace {
E lxFloat(double value, const TNodePos& pos) {
    E e = mkNum(0, pos);
    e->isFloat = true;
    e->fv = value;
    return e;
}
Stmt lxInc(const char* name, const TNodePos& pos) {
    return mkAssignStmt(
        name,
        lxBin(Expr::Add, lxVar(name, pos), lxNum(1, pos), pos), pos);
}
Stmt lxDec(const char* name, const TNodePos& pos) {
    return mkAssignStmt(
        name,
        lxBin(Expr::Sub, lxVar(name, pos), lxNum(1, pos), pos), pos);
}
E lxStrLenCall(const char* name, const TNodePos& pos) {
    return lxCall("__aster_cn_t_str_length",
                  ExprList(lxVar(name, pos)), pos);
}
} // namespace

// Linux长整数到文本(长整数) -> 文本: decimal, arena buffer.
void ensureLinuxLongToText(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_long_to_text"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_long_to_text",
                             "Linux长整数到文本",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_v", Ty::I64);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(32, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_len", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_tmp", Ty::I64,
        lxVar("__aster_cn_t_lx_v", pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_d", Ty::I64,
                                lxNum(0, pos), pos));
    // v == 0 -> "0"
    {
        StmtList zero;
        zero.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(0, pos), lxNum(48, pos),
                                     pos));
        zero.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(1, pos), lxNum(0, pos),
                                     pos));
        zero.v.push_back(
            returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_v", pos),
                  lxNum(0, pos), pos),
            std::move(zero), pos));
    }
    // Reversed digits at buf+20 (tmp % 10 keeps the sign, so
    // INT64_MIN needs no negation).
    {
        StmtList loop;
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_d",
            lxBin(Expr::Mod, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(10, pos), pos),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_d", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_d",
                lxBin(Expr::Sub, lxNum(0, pos),
                      lxVar("__aster_cn_t_lx_d", pos), pos),
                pos)),
            pos));
        loop.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf",
            lxBin(Expr::Add, lxNum(20, pos),
                  lxVar("__aster_cn_t_lx_len", pos), pos),
            mkCast(lxBin(Expr::Add, lxNum(48, pos),
                         lxVar("__aster_cn_t_lx_d", pos), pos),
                   Ty::I32, pos),
            pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_tmp",
            lxBin(Expr::Div, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(10, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(0, pos), pos),
            std::move(loop), pos));
    }
    {
        StmtList neg;
        neg.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                    lxNum(0, pos), lxNum(45, pos),
                                    pos));
        neg.v.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                     lxNum(1, pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_v", pos),
                  lxNum(0, pos), pos),
            std::move(neg), pos));
    }
    {
        StmtList loop;
        loop.v.push_back(lxDec("__aster_cn_t_lx_len", pos));
        loop.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_i", pos),
            lxByteAt("__aster_cn_t_lx_buf",
                     lxBin(Expr::Add, lxNum(20, pos),
                           lxVar("__aster_cn_t_lx_len", pos), pos),
                     pos),
            pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_len", pos),
                  lxNum(0, pos), pos),
            std::move(loop), pos));
    }
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_i", pos),
        lxNum(0, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}

// Linux文本到长整数(文本) -> 长整数: skip leading whitespace,
// optional sign, decimal digits until the first non-digit (the
// istringstream shape of the original). No digits answers 0;
// overflow saturates to INT64_MIN/MAX.
void ensureLinuxTextToLong(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_text_to_long"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_text_to_long",
                             "Linux文本到长整数", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_text", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_neg", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_any", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_acc", Ty::I64,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_d", Ty::I64,
                                lxNum(0, pos), pos));
    auto byteAtI = [&]() {
        return lxByteAt("__aster_cn_t_lx_text",
                        lxVar("__aster_cn_t_lx_i", pos), pos);
    };
    {
        // while (text[i] is space/tab/LF/CR) i++
        E cond = lxBin(
            Expr::Or, lxBin(Expr::Eq, byteAtI(), lxNum(32, pos), pos),
            lxBin(Expr::Or,
                  lxBin(Expr::Eq, byteAtI(), lxNum(9, pos), pos),
                  lxBin(Expr::Or,
                        lxBin(Expr::Eq, byteAtI(), lxNum(10, pos),
                              pos),
                        lxBin(Expr::Eq, byteAtI(), lxNum(13, pos),
                              pos),
                        pos),
                  pos),
            pos);
        fn.body.push_back(lxWhile(
            std::move(cond),
            StmtList(lxInc("__aster_cn_t_lx_i", pos)), pos));
    }
    {
        StmtList neg;
        neg.v.push_back(mkAssignStmt("__aster_cn_t_lx_neg",
                                     lxNum(1, pos), pos));
        neg.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        StmtList plus;
        plus.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        fn.body.push_back(mkIfStmt(
            lxBin(Expr::Eq, byteAtI(), lxNum(45, pos), pos),
            std::move(neg),
            StmtList(lxIf(
                lxBin(Expr::Eq, byteAtI(), lxNum(43, pos), pos),
                std::move(plus), pos)),
            pos));
    }
    auto saturated = [&]() {
        // if (neg) return INT64_MIN; return INT64_MAX;
        StmtList body;
        E minV = mkNum(0x8000000000000000ULL, pos);
        minV->suffix = Expr::LSL;
        body.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_neg", pos),
                  lxNum(0, pos), pos),
            StmtList(returnStmt(std::move(minV), pos)), pos));
        E maxV = mkNum(0x7fffffffffffffffULL, pos);
        maxV->suffix = Expr::LSL;
        body.v.push_back(returnStmt(std::move(maxV), pos));
        return body;
    };
    {
        // Accumulate negatively (acc = acc*10 - digit) so
        // INT64_MIN is reachable without overflow.
        StmtList loop;
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_d",
            mkCast(lxBin(Expr::Sub, byteAtI(), lxNum(48, pos), pos),
                   Ty::I64, pos),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_acc", pos),
                  lxNum(-922337203685477580LL, pos), pos),
            saturated(), pos));
        {
            E edge = lxBin(
                Expr::And,
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_acc", pos),
                      lxNum(-922337203685477580LL, pos), pos),
                lxBin(Expr::Or,
                      lxBin(Expr::And,
                            lxBin(Expr::Eq,
                                  lxVar("__aster_cn_t_lx_neg", pos),
                                  lxNum(0, pos), pos),
                            lxBin(Expr::Gt,
                                  lxVar("__aster_cn_t_lx_d", pos),
                                  lxNum(7, pos), pos),
                            pos),
                      lxBin(Expr::And,
                            lxBin(Expr::Ne,
                                  lxVar("__aster_cn_t_lx_neg", pos),
                                  lxNum(0, pos), pos),
                            lxBin(Expr::Gt,
                                  lxVar("__aster_cn_t_lx_d", pos),
                                  lxNum(8, pos), pos),
                            pos),
                      pos),
                pos);
            loop.v.push_back(lxIf(std::move(edge), saturated(), pos));
        }
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_acc",
            lxBin(Expr::Sub,
                  lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_acc", pos),
                        lxNum(10, pos), pos),
                  lxVar("__aster_cn_t_lx_d", pos), pos),
            pos));
        loop.v.push_back(mkAssignStmt("__aster_cn_t_lx_any",
                                      lxNum(1, pos), pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        E cond = lxBin(
            Expr::And,
            lxBin(Expr::Ge, byteAtI(), lxNum(48, pos), pos),
            lxBin(Expr::Le, byteAtI(), lxNum(57, pos), pos), pos);
        fn.body.push_back(lxWhile(std::move(cond), std::move(loop),
                                  pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_any", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_neg", pos),
              lxNum(0, pos), pos),
        lxVar("__aster_cn_t_lx_acc", pos), pos));
    fn.body.push_back(returnStmt(
        lxBin(Expr::Sub, lxNum(0, pos),
              lxVar("__aster_cn_t_lx_acc", pos), pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux小数到文本(小数) -> 文本: %g-shaped subset. Fixed form
// with up to 6 fractional digits (rounded, trailing zeros
// trimmed) for 0.0001 <= |x| < 1e15, scientific mantissa form
// (d.dddddd e±XX) outside; NaN/Infinity/-Infinity named. The
// original called an undefined ToString, so there is no original
// format to match; this subset is documented in the README.
void ensureLinuxDoubleToText(TLoweringContext& ctx,
                             const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_double_to_text"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_double_to_text",
                             "Linux小数到文本",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_x", Ty::F64);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(64, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    auto literalReturn = [&](const char* text) {
        StmtList body;
        for (size_t i = 0; text[i]; ++i)
            body.v.push_back(lxByteStore(
                "__aster_cn_t_lx_buf",
                lxNum(static_cast<int64_t>(i), pos),
                lxNum(static_cast<unsigned char>(text[i]), pos),
                pos));
        body.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf",
            lxNum(static_cast<int64_t>(std::strlen(text)), pos),
            lxNum(0, pos), pos));
        body.v.push_back(
            returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
        return body;
    };
    fn.body.push_back(lxIf(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_x", pos),
              lxVar("__aster_cn_t_lx_x", pos), pos),
        literalReturn("NaN"), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_x", pos),
              lxFloat(1.7976931348623157e308, pos), pos),
        literalReturn("Infinity"), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_x", pos),
              lxFloat(-1.7976931348623157e308, pos), pos),
        literalReturn("-Infinity"), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_neg", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_ax", Ty::F64,
        lxVar("__aster_cn_t_lx_x", pos), pos));
    {
        StmtList neg;
        neg.v.push_back(mkAssignStmt("__aster_cn_t_lx_neg",
                                     lxNum(1, pos), pos));
        E negated = mkExpr(Expr::Neg, pos);
        negated->a = lxVar("__aster_cn_t_lx_ax", pos);
        neg.v.push_back(mkAssignStmt("__aster_cn_t_lx_ax",
                                     std::move(negated), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_x", pos),
                  lxFloat(0.0, pos), pos),
            std::move(neg), pos));
    }
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_sci", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_exp", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::And,
              lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_ax", pos),
                    lxFloat(0.0, pos), pos),
              lxBin(Expr::Or,
                    lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_ax", pos),
                          lxFloat(1e15, pos), pos),
                    lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_ax", pos),
                          lxFloat(0.0001, pos), pos),
                    pos),
              pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_sci", lxNum(1, pos),
                              pos)),
        pos));
    {
        StmtList sci;
        StmtList down;
        down.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_ax",
            lxBin(Expr::Div, lxVar("__aster_cn_t_lx_ax", pos),
                  lxFloat(10.0, pos), pos),
            pos));
        down.v.push_back(lxInc("__aster_cn_t_lx_exp", pos));
        sci.v.push_back(lxWhile(
            lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_ax", pos),
                  lxFloat(10.0, pos), pos),
            std::move(down), pos));
        StmtList up;
        up.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_ax",
            lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_ax", pos),
                  lxFloat(10.0, pos), pos),
            pos));
        up.v.push_back(lxDec("__aster_cn_t_lx_exp", pos));
        sci.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_ax", pos),
                  lxFloat(1.0, pos), pos),
            std::move(up), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_sci", pos),
                  lxNum(0, pos), pos),
            std::move(sci), pos));
    }
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_whole", Ty::I64,
        mkCast(lxVar("__aster_cn_t_lx_ax", pos), Ty::I64, pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_frac", Ty::I64,
        mkCast(lxBin(Expr::Add,
                     lxBin(Expr::Mul,
                           lxBin(Expr::Sub,
                                 lxVar("__aster_cn_t_lx_ax", pos),
                                 mkCast(lxVar("__aster_cn_t_lx_whole",
                                              pos),
                                        Ty::F64, pos),
                                 pos),
                           lxFloat(1000000.0, pos), pos),
                     lxFloat(0.5, pos), pos),
               Ty::I64, pos),
        pos));
    {
        StmtList carry;
        carry.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_frac",
            lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_frac", pos),
                  lxNum(1000000, pos), pos),
            pos));
        carry.v.push_back(lxInc("__aster_cn_t_lx_whole", pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_frac", pos),
                  lxNum(1000000, pos), pos),
            std::move(carry), pos));
    }
    {
        StmtList carry;
        carry.v.push_back(mkAssignStmt("__aster_cn_t_lx_whole",
                                       lxNum(1, pos), pos));
        carry.v.push_back(mkAssignStmt("__aster_cn_t_lx_frac",
                                       lxNum(0, pos), pos));
        carry.v.push_back(lxInc("__aster_cn_t_lx_exp", pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::And,
                  lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_sci", pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_whole", pos),
                        lxNum(10, pos), pos),
                  pos),
            std::move(carry), pos));
    }
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_len", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_tmp", Ty::I64,
        lxVar("__aster_cn_t_lx_whole", pos), pos));
    {
        StmtList neg;
        neg.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxNum(45, pos), pos));
        neg.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_neg", pos),
                  lxNum(0, pos), pos),
            std::move(neg), pos));
    }
    // Whole digits reversed at buf+40, then copied forward.
    {
        StmtList zero;
        zero.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(40, pos), lxNum(48, pos),
                                     pos));
        zero.v.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                      lxNum(1, pos), pos));
        StmtList digits;
        digits.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf",
            lxBin(Expr::Add, lxNum(40, pos),
                  lxVar("__aster_cn_t_lx_i", pos), pos),
            mkCast(lxBin(Expr::Add, lxNum(48, pos),
                         lxBin(Expr::Mod,
                               lxVar("__aster_cn_t_lx_tmp", pos),
                               lxNum(10, pos), pos),
                         pos),
                   Ty::I32, pos),
            pos));
        digits.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        digits.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_tmp",
            lxBin(Expr::Div, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(10, pos), pos),
            pos));
        StmtList nonzero;
        nonzero.v.push_back(lxWhile(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(0, pos), pos),
            std::move(digits), pos));
        fn.body.push_back(mkIfStmt(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(0, pos), pos),
            std::move(zero), std::move(nonzero), pos));
        StmtList copy;
        copy.v.push_back(lxDec("__aster_cn_t_lx_i", pos));
        copy.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxByteAt("__aster_cn_t_lx_buf",
                     lxBin(Expr::Add, lxNum(40, pos),
                           lxVar("__aster_cn_t_lx_i", pos), pos),
                     pos),
            pos));
        copy.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(0, pos), pos),
            std::move(copy), pos));
    }
    // '.' + six fractional digits, then trim trailing zeros
    // (and a bare '.'). len >= 2 here, so buf[len-1] is safe.
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
        lxNum(46, pos), pos));
    fn.body.push_back(lxInc("__aster_cn_t_lx_len", pos));
    fn.body.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                   lxNum(100000, pos), pos));
    {
        StmtList loop;
        loop.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            mkCast(lxBin(Expr::Add, lxNum(48, pos),
                         lxBin(Expr::Div,
                               lxVar("__aster_cn_t_lx_frac", pos),
                               mkCast(lxVar("__aster_cn_t_lx_i", pos),
                                      Ty::I64, pos),
                               pos),
                         pos),
                   Ty::I32, pos),
            pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_frac",
            lxBin(Expr::Mod, lxVar("__aster_cn_t_lx_frac", pos),
                  mkCast(lxVar("__aster_cn_t_lx_i", pos), Ty::I64,
                         pos),
                  pos),
            pos));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Div, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(10, pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(0, pos), pos),
            std::move(loop), pos));
    }
    fn.body.push_back(lxWhile(
        lxBin(Expr::Eq,
              lxByteAt("__aster_cn_t_lx_buf",
                       lxBin(Expr::Sub,
                             lxVar("__aster_cn_t_lx_len", pos),
                             lxNum(1, pos), pos),
                       pos),
              lxNum(48, pos), pos),
        StmtList(lxDec("__aster_cn_t_lx_len", pos)), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq,
              lxByteAt("__aster_cn_t_lx_buf",
                       lxBin(Expr::Sub,
                             lxVar("__aster_cn_t_lx_len", pos),
                             lxNum(1, pos), pos),
                       pos),
              lxNum(46, pos), pos),
        StmtList(lxDec("__aster_cn_t_lx_len", pos)), pos));
    {
        StmtList sci;
        sci.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxNum(101, pos), pos));
        sci.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        StmtList negExp;
        negExp.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxNum(45, pos), pos));
        negExp.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        negExp.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_exp",
            lxBin(Expr::Sub, lxNum(0, pos),
                  lxVar("__aster_cn_t_lx_exp", pos), pos),
            pos));
        StmtList posExp;
        posExp.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxNum(43, pos), pos));
        posExp.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        sci.v.push_back(mkIfStmt(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_exp", pos),
                  lxNum(0, pos), pos),
            std::move(negExp), std::move(posExp), pos));
        StmtList pad;
        pad.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxNum(48, pos), pos));
        pad.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        sci.v.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_exp", pos),
                  lxNum(10, pos), pos),
            std::move(pad), pos));
        sci.v.push_back(mkAssignStmt("__aster_cn_t_lx_i",
                                     lxNum(0, pos), pos));
        StmtList digits;
        digits.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf",
            lxBin(Expr::Add, lxNum(40, pos),
                  lxVar("__aster_cn_t_lx_i", pos), pos),
            lxBin(Expr::Add, lxNum(48, pos),
                  lxBin(Expr::Mod, lxVar("__aster_cn_t_lx_exp", pos),
                        lxNum(10, pos), pos),
                  pos),
            pos));
        digits.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        digits.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_exp",
            lxBin(Expr::Div, lxVar("__aster_cn_t_lx_exp", pos),
                  lxNum(10, pos), pos),
            pos));
        sci.v.push_back(lxWhile(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_exp", pos),
                  lxNum(0, pos), pos),
            std::move(digits), pos));
        StmtList copy;
        copy.v.push_back(lxDec("__aster_cn_t_lx_i", pos));
        copy.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
            lxByteAt("__aster_cn_t_lx_buf",
                     lxBin(Expr::Add, lxNum(40, pos),
                           lxVar("__aster_cn_t_lx_i", pos), pos),
                     pos),
            pos));
        copy.v.push_back(lxInc("__aster_cn_t_lx_len", pos));
        sci.v.push_back(lxWhile(
            lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(0, pos), pos),
            std::move(copy), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_sci", pos),
                  lxNum(0, pos), pos),
            std::move(sci), pos));
    }
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
        lxNum(0, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}

// Linux逻辑型到文本(逻辑型) -> 文本: 真/假 (the original
// 逻辑型.到文本 spelling; also what 控制台.输出(真) and
// 格式化输出 %s with a 逻辑型 content print). Internal
// primitive for the variant dispatch, not a .t-callable name.
void ensureLinuxBoolToText(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_bool_to_text"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_bool_to_text",
                             "Linux逻辑型到文本",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_v", Ty::Bool);
    auto literal = [&](const char* text) {
        E str = mkExpr(Expr::String, pos);
        str->name = internString(ctx, text);
        str->isStringValue = true;
        return mkCast(std::move(str), tyPtrToElem(Ty::U8), pos);
    };
    fn.body.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_v", pos),
              lxNum(0, pos), pos),
        literal("真"), pos));
    fn.body.push_back(returnStmt(literal("假"), pos));
    lxFinish(ctx, fn);
}

// Linux写文本行(fd, 文本) -> 整数: write the text then a
// newline, so the 输出行/输出错误行 variant dispatch stays a
// single call expression. Internal dispatch primitive.
void ensureLinuxWriteTextLine(TLoweringContext& ctx,
                              const TNodePos& pos) {
    if (ctx.functionNames.count(
            "__aster_cn_t_linux_write_text_line"))
        return;
    ensureLinuxWriteText(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_write_text_line",
                             "Linux写文本行", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fd", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkExprStmt(
        lxCall("__aster_cn_t_linux_write_text",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        lxVar("__aster_cn_t_lx_text", pos)),
               pos),
        pos));
    E newline = mkExpr(Expr::String, pos);
    newline->name = internString(ctx, "\n");
    newline->isStringValue = true;
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_linux_write_text",
               ExprList(lxVar("__aster_cn_t_lx_fd", pos),
                        mkCast(std::move(newline),
                               tyPtrToElem(Ty::U8), pos)),
               pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux文本长度(文本) -> 整数: byte length (null answers 0).
void ensureLinuxTextLength(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_text_length"))
        return;
    ensureStrLength(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_text_length",
                             "Linux文本长度", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(returnStmt(
        lxStrLenCall("__aster_cn_t_lx_text", pos), pos));
    lxFinish(ctx, fn);
}

// Linux对象类名(对象) -> 文本: the receiver's actual class name,
// read off its vptr (vtable first field, emitted only when 对象
// declares 取类名). Null object / null vptr answers "".
void ensureLinuxObjectClassName(TLoweringContext& ctx,
                                const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_object_class_name"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_object_class_name",
                             "Linux对象类名", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    E empty = mkExpr(Expr::String, pos);
    empty->name = internString(ctx, "");
    empty->isStringValue = true;
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_obj", pos),
              lxNum(0, pos), pos),
        mkCast(std::move(empty), tyPtrToElem(Ty::U8), pos), pos));
    // vptr = ((ptr*)obj)[0]
    E vptrRead = mkExpr(Expr::Index, pos);
    vptrRead->a = mkCast(lxVar("__aster_cn_t_lx_obj", pos),
                         tyPtrToElem(Ty::Ptr), pos);
    vptrRead->b = lxNum(0, pos);
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_vptr", Ty::Ptr,
                                std::move(vptrRead), pos));
    E empty2 = mkExpr(Expr::String, pos);
    empty2->name = internString(ctx, "");
    empty2->isStringValue = true;
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_vptr", pos),
              lxNum(0, pos), pos),
        mkCast(std::move(empty2), tyPtrToElem(Ty::U8), pos), pos));
    // name = ((char**)vptr)[0]
    E nameRead = mkExpr(Expr::Index, pos);
    nameRead->a = mkCast(lxVar("__aster_cn_t_lx_vptr", pos),
                         tyPtrToElem(tyPtrToElem(Ty::U8)), pos);
    nameRead->b = lxNum(0, pos);
    fn.body.push_back(returnStmt(std::move(nameRead), pos));
    lxFinish(ctx, fn);
}

// Linux对象地址(对象) -> 长整数: the object pointer as an
// integer (the original 取地址 truncated to 整数; aarch64
// pointers need the wide form, documented deviation).
void ensureLinuxObjectAddress(TLoweringContext& ctx,
                              const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_object_address"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_object_address",
                             "Linux对象地址", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    fn.body.push_back(returnStmt(
        mkCast(lxVar("__aster_cn_t_lx_obj", pos), Ty::I64, pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux字符到文本(整数) -> 文本: one 字符 (U16 code unit) as
// UTF-8 text in an arena buffer. Code unit 0 answers "" (the
// 文本 representation is NUL-terminated); a lone surrogate is
// encoded as its 3-byte form (WTF-8), documented in the library.
// Shared by 字符.到文本 and the 控制台 variant/format dispatch
// (merge 2026-12-20: superset of the single-byte form).
void ensureLinuxCharToText(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_char_to_text"))
        return;
    ensureArena(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_char_to_text",
                             "Linux字符到文本", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_cp", Ty::I32);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxNum(8, pos), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    auto cp = [&]() { return lxVar("__aster_cn_t_lx_cp", pos); };
    auto shr = [&](int64_t n) {
        return lxBin(Expr::Shr, cp(), lxNum(n, pos), pos);
    };
    auto andMask = [&](E v, int64_t mask) {
        return lxBin(Expr::BitAnd, std::move(v), lxNum(mask, pos),
                     pos);
    };
    auto orTag = [&](E v, int64_t tag) {
        return lxBin(Expr::BitOr, std::move(v), lxNum(tag, pos), pos);
    };
    // 1-byte form: cp < 0x80 (cp == 0 stores the terminator).
    {
        StmtList body;
        body.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(0, pos), cp(), pos));
        body.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(1, pos), lxNum(0, pos),
                                     pos));
        body.v.push_back(returnStmt(
            lxVar("__aster_cn_t_lx_buf", pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, cp(), lxNum(0x80, pos), pos),
            std::move(body), pos));
    }
    // 2-byte form: cp < 0x800.
    {
        StmtList body;
        body.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxNum(0, pos),
            orTag(andMask(shr(6), 0x1F), 0xC0), pos));
        body.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxNum(1, pos),
            orTag(andMask(cp(), 0x3F), 0x80), pos));
        body.v.push_back(lxByteStore("__aster_cn_t_lx_buf",
                                     lxNum(2, pos), lxNum(0, pos),
                                     pos));
        body.v.push_back(returnStmt(
            lxVar("__aster_cn_t_lx_buf", pos), pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, cp(), lxNum(0x800, pos), pos),
            std::move(body), pos));
    }
    // 3-byte form: the rest of the BMP.
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxNum(0, pos),
        orTag(andMask(shr(12), 0x0F), 0xE0), pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxNum(1, pos),
        orTag(andMask(shr(6), 0x3F), 0x80), pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxNum(2, pos),
        orTag(andMask(cp(), 0x3F), 0x80), pos));
    fn.body.push_back(lxByteStore("__aster_cn_t_lx_buf", lxNum(3, pos),
                                  lxNum(0, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}

namespace {
// Shared substring search: forward (first match at or after
// start) or reverse (last match starting at or before start;
// start < 0 means from the end). Byte indexes; empty needle
// answers the clamped start; no match answers -1.
void ensureLinuxFindTextImpl(TLoweringContext& ctx,
                             const TNodePos& pos, bool reverse) {
    const char* symbol = reverse ? "__aster_cn_t_linux_rfind_text"
                                 : "__aster_cn_t_linux_find_text";
    if (ctx.functionNames.count(symbol)) return;
    ensureStrLength(ctx, pos);
    Function fn = lxFunction(
        symbol, reverse ? "Linux倒找文本" : "Linux查找文本", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_needle", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_start", Ty::I32);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_text", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_needle", pos),
                    lxNum(0, pos), pos),
              pos),
        lxNum(-1, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_tlen", Ty::I32,
        lxStrLenCall("__aster_cn_t_lx_text", pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_nlen", Ty::I32,
        lxStrLenCall("__aster_cn_t_lx_needle", pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_i", Ty::I32,
        lxVar("__aster_cn_t_lx_start", pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_j", Ty::I32,
                                lxNum(0, pos), pos));
    if (!reverse) {
        fn.body.push_back(lxIf(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_i", lxNum(0, pos),
                                  pos)),
            pos));
        {
            StmtList empty;
            empty.v.push_back(lxIf(
                lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_i", pos),
                      lxVar("__aster_cn_t_lx_tlen", pos), pos),
                StmtList(mkAssignStmt(
                    "__aster_cn_t_lx_i",
                    lxVar("__aster_cn_t_lx_tlen", pos), pos)),
                pos));
            empty.v.push_back(returnStmt(
                lxVar("__aster_cn_t_lx_i", pos), pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_nlen", pos),
                      lxNum(0, pos), pos),
                std::move(empty), pos));
        }
    } else {
        {
            StmtList empty;
            empty.v.push_back(lxIf(
                lxBin(Expr::Or,
                      lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                            lxNum(0, pos), pos),
                      lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_i", pos),
                            lxVar("__aster_cn_t_lx_tlen", pos), pos),
                      pos),
                StmtList(mkAssignStmt(
                    "__aster_cn_t_lx_i",
                    lxVar("__aster_cn_t_lx_tlen", pos), pos)),
                pos));
            empty.v.push_back(returnStmt(
                lxVar("__aster_cn_t_lx_i", pos), pos));
            fn.body.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_nlen", pos),
                      lxNum(0, pos), pos),
                std::move(empty), pos));
        }
        fn.body.push_back(lxIf(
            lxBin(Expr::Or,
                  lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Gt, lxVar("__aster_cn_t_lx_i", pos),
                        lxBin(Expr::Sub,
                              lxVar("__aster_cn_t_lx_tlen", pos),
                              lxVar("__aster_cn_t_lx_nlen", pos),
                              pos),
                        pos),
                  pos),
            StmtList(mkAssignStmt(
                "__aster_cn_t_lx_i",
                lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_tlen", pos),
                      lxVar("__aster_cn_t_lx_nlen", pos), pos),
                pos)),
            pos));
    }
    {
        StmtList loop;
        loop.v.push_back(mkAssignStmt("__aster_cn_t_lx_j",
                                      lxNum(0, pos), pos));
        StmtList inner;
        inner.v.push_back(lxIf(
            lxBin(Expr::Ne,
                  lxByteAt("__aster_cn_t_lx_text",
                           lxBin(Expr::Add,
                                 lxVar("__aster_cn_t_lx_i", pos),
                                 lxVar("__aster_cn_t_lx_j", pos),
                                 pos),
                           pos),
                  lxByteAt("__aster_cn_t_lx_needle",
                           lxVar("__aster_cn_t_lx_j", pos), pos),
                  pos),
            StmtList(lxBreak(pos)), pos));
        inner.v.push_back(lxInc("__aster_cn_t_lx_j", pos));
        loop.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_j", pos),
                  lxVar("__aster_cn_t_lx_nlen", pos), pos),
            std::move(inner), pos));
        loop.v.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_j", pos),
                  lxVar("__aster_cn_t_lx_nlen", pos), pos),
            lxVar("__aster_cn_t_lx_i", pos), pos));
        loop.v.push_back(reverse ? lxDec("__aster_cn_t_lx_i", pos)
                                 : lxInc("__aster_cn_t_lx_i", pos));
        E cond = reverse
                     ? lxBin(Expr::Ge, lxVar("__aster_cn_t_lx_i", pos),
                             lxNum(0, pos), pos)
                     : lxBin(Expr::Le,
                             lxBin(Expr::Add,
                                   lxVar("__aster_cn_t_lx_i", pos),
                                   lxVar("__aster_cn_t_lx_nlen", pos),
                                   pos),
                             lxVar("__aster_cn_t_lx_tlen", pos), pos);
        fn.body.push_back(
            lxWhile(std::move(cond), std::move(loop), pos));
    }
    fn.body.push_back(returnStmt(lxNum(-1, pos), pos));
    lxFinish(ctx, fn);
}
} // namespace

void ensureLinuxFindText(TLoweringContext& ctx,
                         const TNodePos& pos) {
    ensureLinuxFindTextImpl(ctx, pos, false);
}
void ensureLinuxRFindText(TLoweringContext& ctx,
                          const TNodePos& pos) {
    ensureLinuxFindTextImpl(ctx, pos, true);
}

// Linux文本取字节(文本, 索引) -> 整数: byte at index, 0 when out
// of range or null (the original 取字符 threw; zero-libc has no
// exception channel here, documented deviation).
void ensureLinuxTextByteAt(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_text_byte"))
        return;
    ensureStrLength(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_text_byte",
                             "Linux文本取字节", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_index", Ty::I32);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_text", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Or,
                    lxBin(Expr::Lt,
                          lxVar("__aster_cn_t_lx_index", pos),
                          lxNum(0, pos), pos),
                    lxBin(Expr::Ge,
                          lxVar("__aster_cn_t_lx_index", pos),
                          lxStrLenCall("__aster_cn_t_lx_text", pos),
                          pos),
                    pos),
              pos),
        lxNum(0, pos), pos));
    fn.body.push_back(returnStmt(
        lxByteAt("__aster_cn_t_lx_text",
                 lxVar("__aster_cn_t_lx_index", pos), pos),
        pos));
    lxFinish(ctx, fn);
}

namespace {
// 控制台.格式化输出 core: printf subset
// %s/%d/%i/%ld/%lld/%f/%g/%c/%% with a single content argument
// (kind 0 text / 1 long / 2 double / 3 bool / 4 char; bool %s
// prints 真/假 and %d 1/0, char %s/%c prints the character and
// %d its code). The first consuming placeholder takes the
// content; later placeholders and unknown specifiers print
// literally. Output is assembled in an arena buffer and
// written once.
void ensureLinuxFormatImpl(TLoweringContext& ctx,
                           const TNodePos& pos, int kind) {
    const char* symbol =
        kind == 0 ? "__aster_cn_t_linux_format_text"
        : kind == 1 ? "__aster_cn_t_linux_format_long"
        : kind == 2 ? "__aster_cn_t_linux_format_double"
        : kind == 3 ? "__aster_cn_t_linux_format_bool"
                    : "__aster_cn_t_linux_format_char";
    if (ctx.functionNames.count(symbol)) return;
    ensureArena(ctx, pos);
    ensureStrLength(ctx, pos);
    ensureLinuxWriteText(ctx, pos);
    ensureLinuxLongToText(ctx, pos);
    if (kind == 0) ensureLinuxTextToLong(ctx, pos);
    if (kind != 0) ensureLinuxDoubleToText(ctx, pos);
    if (kind == 3) ensureLinuxBoolToText(ctx, pos);
    if (kind != 0) ensureLinuxCharToText(ctx, pos);
    Function fn = lxFunction(
        symbol,
        kind == 0 ? "Linux格式化输出文本"
        : kind == 1 ? "Linux格式化输出长整数"
        : kind == 2 ? "Linux格式化输出小数"
        : kind == 3 ? "Linux格式化输出逻辑型"
                    : "Linux格式化输出字符",
        Ty::I32);
    addParam(fn, "__aster_cn_t_lx_fmt", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_content",
             kind == 0 ? tyPtrToElem(Ty::U8)
             : kind == 1 ? Ty::I64
             : kind == 2 ? Ty::F64
             : kind == 3 ? Ty::Bool
                         : Ty::U16);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_fmt", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    // cap = len(fmt) + (text content length or 64) + 64
    E cap = lxBin(Expr::Add, lxStrLenCall("__aster_cn_t_lx_fmt", pos),
                  lxNum(128, pos), pos);
    if (kind == 0)
        cap = lxBin(Expr::Add, std::move(cap),
                    lxStrLenCall("__aster_cn_t_lx_content", pos),
                    pos);
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(std::move(cap), pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_out", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_used", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_spec", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_adv", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_j", Ty::I32,
                                lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_tmp", tyPtrToElem(Ty::U8), lxNum(0, pos),
        pos));
    auto fmtByte = [&](int64_t off) {
        return lxByteAt(
            "__aster_cn_t_lx_fmt",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxNum(off, pos), pos),
            pos);
    };
    auto appendByte = [&](E byte) {
        StmtList body;
        body.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_out", pos),
            std::move(byte), pos));
        body.v.push_back(lxInc("__aster_cn_t_lx_out", pos));
        return body;
    };
    auto appendLiteral = [&]() {
        // Copy fmt[i .. i+adv) literally.
        StmtList body;
        body.v.push_back(mkAssignStmt("__aster_cn_t_lx_j",
                                      lxNum(0, pos), pos));
        StmtList loop;
        loop.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_out", pos),
            lxByteAt("__aster_cn_t_lx_fmt",
                     lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                           lxVar("__aster_cn_t_lx_j", pos), pos),
                     pos),
            pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_out", pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_j", pos));
        body.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_j", pos),
                  lxVar("__aster_cn_t_lx_adv", pos), pos),
            std::move(loop), pos));
        return body;
    };
    auto appendTmp = [&]() {
        StmtList body;
        body.v.push_back(mkAssignStmt("__aster_cn_t_lx_j",
                                      lxNum(0, pos), pos));
        StmtList loop;
        loop.v.push_back(lxByteStore(
            "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_out", pos),
            lxByteAt("__aster_cn_t_lx_tmp",
                     lxVar("__aster_cn_t_lx_j", pos), pos),
            pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_out", pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_j", pos));
        body.v.push_back(lxIf(
            lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_tmp", pos),
                  lxNum(0, pos), pos),
            StmtList(lxWhile(
                lxBin(Expr::Ne,
                      lxByteAt("__aster_cn_t_lx_tmp",
                               lxVar("__aster_cn_t_lx_j", pos), pos),
                      lxNum(0, pos), pos),
                std::move(loop), pos)),
            pos));
        body.v.push_back(mkAssignStmt("__aster_cn_t_lx_used",
                                      lxNum(1, pos), pos));
        return body;
    };
    auto contentAsText = [&]() -> E {
        if (kind == 0) return lxVar("__aster_cn_t_lx_content", pos);
        return lxCall(
            kind == 1 ? "__aster_cn_t_linux_long_to_text"
            : kind == 2 ? "__aster_cn_t_linux_double_to_text"
            : kind == 3 ? "__aster_cn_t_linux_bool_to_text"
                        : "__aster_cn_t_linux_char_to_text",
            ExprList(lxVar("__aster_cn_t_lx_content", pos)), pos);
    };
    auto contentAsCharText = [&]() -> E {
        // %c: text content prints as-is, numeric content as the
        // single byte of its code, bool as byte 0/1.
        if (kind == 0) return lxVar("__aster_cn_t_lx_content", pos);
        E value;
        if (kind == 4) {
            value = lxVar("__aster_cn_t_lx_content", pos);
        } else if (kind == 3) {
            // bool has no direct cast to a numeric type in
            // sema; select the code instead.
            value = mkExpr(Expr::Cond, pos);
            value->a = lxVar("__aster_cn_t_lx_content", pos);
            value->b = lxNum(1, pos);
            value->args.push_back(lxNum(0, pos));
            value = mkCast(std::move(value), Ty::U16, pos);
        } else {
            value = mkCast(lxVar("__aster_cn_t_lx_content", pos),
                           Ty::U16, pos);
        }
        return lxCall("__aster_cn_t_linux_char_to_text",
                      ExprList(std::move(value)), pos);
    };
    auto contentAsLongText = [&]() -> E {
        E value;
        if (kind == 0) {
            value = lxCall("__aster_cn_t_linux_text_to_long",
                           ExprList(lxVar("__aster_cn_t_lx_content",
                                          pos)),
                           pos);
        } else if (kind == 1) {
            value = lxVar("__aster_cn_t_lx_content", pos);
        } else if (kind == 3) {
            value = mkExpr(Expr::Cond, pos);
            value->a = lxVar("__aster_cn_t_lx_content", pos);
            value->b = lxNum(1, pos);
            value->args.push_back(lxNum(0, pos));
            value = mkCast(std::move(value), Ty::I64, pos);
        } else {
            value = mkCast(lxVar("__aster_cn_t_lx_content", pos),
                           Ty::I64, pos);
        }
        return lxCall("__aster_cn_t_linux_long_to_text",
                      ExprList(std::move(value)), pos);
    };
    auto contentAsDoubleText = [&]() -> E {
        if (kind == 0) return lxVar("__aster_cn_t_lx_content", pos);
        E value;
        if (kind == 2) {
            value = lxVar("__aster_cn_t_lx_content", pos);
        } else if (kind == 3) {
            value = mkExpr(Expr::Cond, pos);
            value->a = lxVar("__aster_cn_t_lx_content", pos);
            value->b = lxFloat(1.0, pos);
            value->args.push_back(lxFloat(0.0, pos));
        } else {
            value = mkCast(lxVar("__aster_cn_t_lx_content", pos),
                           Ty::F64, pos);
        }
        return lxCall("__aster_cn_t_linux_double_to_text",
                      ExprList(std::move(value)), pos);
    };
    {
        StmtList loop;
        // Literal byte: copy and advance.
        {
            StmtList literal = appendByte(fmtByte(0));
            literal.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
            literal.v.push_back(lxContinue(pos));
            loop.v.push_back(lxIf(
                lxBin(Expr::Ne, fmtByte(0), lxNum(37, pos), pos),
                std::move(literal), pos));
        }
        // Trailing '%' prints literally.
        {
            StmtList tail = appendByte(lxNum(37, pos));
            tail.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
            tail.v.push_back(lxBreak(pos));
            loop.v.push_back(lxIf(
                lxBin(Expr::Eq, fmtByte(1), lxNum(0, pos), pos),
                std::move(tail), pos));
        }
        // spec/adv: %x, %lx, %llx.
        loop.v.push_back(mkAssignStmt("__aster_cn_t_lx_spec",
                                      fmtByte(1), pos));
        loop.v.push_back(mkAssignStmt("__aster_cn_t_lx_adv",
                                      lxNum(2, pos), pos));
        {
            StmtList longForm;
            longForm.v.push_back(mkAssignStmt("__aster_cn_t_lx_spec",
                                              fmtByte(2), pos));
            longForm.v.push_back(mkAssignStmt("__aster_cn_t_lx_adv",
                                              lxNum(3, pos), pos));
            StmtList longLong;
            longLong.v.push_back(mkAssignStmt("__aster_cn_t_lx_spec",
                                              fmtByte(3), pos));
            longLong.v.push_back(mkAssignStmt("__aster_cn_t_lx_adv",
                                              lxNum(4, pos), pos));
            longForm.v.push_back(lxIf(
                lxBin(Expr::Eq, fmtByte(2), lxNum(108, pos), pos),
                std::move(longLong), pos));
            loop.v.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_spec", pos),
                      lxNum(108, pos), pos),
                std::move(longForm), pos));
        }
        // "%l" / "%ll" at end of format: literal, then done.
        {
            StmtList tail;
            tail.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_adv",
                lxBin(Expr::Sub, lxVar("__aster_cn_t_lx_adv", pos),
                      lxNum(1, pos), pos),
                pos));
            StmtList copy = appendLiteral();
            for (auto& stmt : copy.v) tail.v.push_back(std::move(stmt));
            tail.v.push_back(lxBreak(pos));
            loop.v.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_spec", pos),
                      lxNum(0, pos), pos),
                std::move(tail), pos));
        }
        // Dispatch: %% / already used / %s / %d%i / %f%g / other.
        StmtList dispatch;
        {
            StmtList percent = appendByte(lxNum(37, pos));
            StmtList rest;
            rest.v.push_back(lxIf(
                lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_used", pos),
                      lxNum(0, pos), pos),
                appendLiteral(), pos));
            StmtList bySpec;
            {
                StmtList asText;
                asText.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_tmp", contentAsText(), pos));
                StmtList copy = appendTmp();
                for (auto& stmt : copy.v)
                    asText.v.push_back(std::move(stmt));
                StmtList asLong;
                asLong.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_tmp", contentAsLongText(), pos));
                copy = appendTmp();
                for (auto& stmt : copy.v)
                    asLong.v.push_back(std::move(stmt));
                StmtList asDouble;
                asDouble.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_tmp", contentAsDoubleText(),
                    pos));
                copy = appendTmp();
                for (auto& stmt : copy.v)
                    asDouble.v.push_back(std::move(stmt));
                StmtList asChar;
                asChar.v.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_tmp", contentAsCharText(),
                    pos));
                copy = appendTmp();
                for (auto& stmt : copy.v)
                    asChar.v.push_back(std::move(stmt));
                bySpec.v.push_back(mkIfStmt(
                    lxBin(Expr::Eq,
                          lxVar("__aster_cn_t_lx_spec", pos),
                          lxNum(115, pos), pos),
                    std::move(asText),
                    StmtList(mkIfStmt(
                        lxBin(Expr::Eq,
                              lxVar("__aster_cn_t_lx_spec", pos),
                              lxNum(99, pos), pos),
                        std::move(asChar),
                    StmtList(mkIfStmt(
                        lxBin(Expr::Or,
                              lxBin(Expr::Eq,
                                    lxVar("__aster_cn_t_lx_spec",
                                          pos),
                                    lxNum(100, pos), pos),
                              lxBin(Expr::Eq,
                                    lxVar("__aster_cn_t_lx_spec",
                                          pos),
                                    lxNum(105, pos), pos),
                              pos),
                        std::move(asLong),
                        StmtList(mkIfStmt(
                            lxBin(Expr::Or,
                                  lxBin(Expr::Eq,
                                        lxVar("__aster_cn_t_lx_spec",
                                              pos),
                                        lxNum(102, pos), pos),
                                  lxBin(Expr::Eq,
                                        lxVar("__aster_cn_t_lx_spec",
                                              pos),
                                        lxNum(103, pos), pos),
                                  pos),
                            std::move(asDouble),
                            appendLiteral(), pos)),
                        pos)),
                        pos)),
                    pos));
            }
            rest.v.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_used", pos),
                      lxNum(0, pos), pos),
                std::move(bySpec), pos));
            dispatch.v.push_back(mkIfStmt(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_spec", pos),
                      lxNum(37, pos), pos),
                std::move(percent), std::move(rest), pos));
        }
        for (auto& stmt : dispatch.v)
            loop.v.push_back(std::move(stmt));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_lx_adv", pos), pos),
            pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Ne, fmtByte(0), lxNum(0, pos), pos),
            std::move(loop), pos));
    }
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_out", pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkExprStmt(
        lxCall("__aster_cn_t_linux_write_text",
               ExprList(lxNum(1, pos),
                        lxVar("__aster_cn_t_lx_buf", pos)),
               pos),
        pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_out", pos), pos));
    lxFinish(ctx, fn);
}
} // namespace

void ensureLinuxFormatText(TLoweringContext& ctx,
                           const TNodePos& pos) {
    ensureLinuxFormatImpl(ctx, pos, 0);
}
void ensureLinuxFormatLong(TLoweringContext& ctx,
                           const TNodePos& pos) {
    ensureLinuxFormatImpl(ctx, pos, 1);
}
void ensureLinuxFormatDouble(TLoweringContext& ctx,
                             const TNodePos& pos) {
    ensureLinuxFormatImpl(ctx, pos, 2);
}
void ensureLinuxFormatBool(TLoweringContext& ctx,
                           const TNodePos& pos) {
    ensureLinuxFormatImpl(ctx, pos, 3);
}
void ensureLinuxFormatChar(TLoweringContext& ctx,
                           const TNodePos& pos) {
    ensureLinuxFormatImpl(ctx, pos, 4);
}

// ---------------------------------------------------------------------------
// Linux 基本库 data-structure + thread primitives (stdlib-t-linux/
// 数据结构.t, 多线程.t): 数组模板类/集合模板类 (vector semantics),
// 哈希表模板类 (open-addressing hash, 缺键插默认值) and 线程
// (mmap stack + clone, detach). Zero libc, arena-backed (grow by
// doubling, never freed, the arena lifetime). Container state lives
// in a side table keyed by the object pointer (the .t template
// classes carry no fields, so no layout coupling to user subclasses);
// the table lookup/create runs under a ticket lock so two threads
// first-touching containers cannot corrupt the table, while mutating
// one container from two threads stays the caller's race, exactly
// like std::vector. Element slots are 8 bytes; the lowering picks a
// kind variant (i64 / f64 / text / ptr) from the static element type
// so no bitcast is needed. Guarded by functionNames like the other
// Linux primitives, so a program only carries what it calls.
// ---------------------------------------------------------------------------
namespace {
// Kind codes shared with the call-site dispatch in lowerCallExpr.
constexpr int kLxI64 = 0;
constexpr int kLxF64 = 1;
constexpr int kLxText = 2;
constexpr int kLxPtr = 3;
const char* lxKindSuffix(int kind) {
    switch (kind) {
    case kLxF64: return "f64";
    case kLxText: return "text";
    case kLxPtr: return "ptr";
    default: return "i64";
    }
}
Ty lxKindTy(int kind) {
    return kind == kLxF64 ? Ty::F64
           : kind == kLxI64 ? Ty::I64
                            : Ty::Ptr;
}
E lxAddrOf(const char* global, const TNodePos& pos) {
    E addr = mkExpr(Expr::AddrOf, pos);
    addr->a = mkVar(global, pos);
    return addr;
}
// Ticket lock over a (next, serving) i32 global pair, using the
// existing atomic intrinsics (LDAR/STLR/LDXR-STXR, no LSE assumed).
// Declares the ticket variable; pair with lxLockRelease.
void lxLockAcquire(StmtList& body, const char* next,
                   const char* serving, const char* ticket,
                   const TNodePos& pos) {
    body.v.push_back(mkLetStmt(
        ticket, Ty::I32,
        lxBin(Expr::Sub,
              lxCall("atomic_add_fetch_i32",
                     ExprList(lxAddrOf(next, pos), lxNum(1, pos)),
                     pos),
              lxNum(1, pos), pos),
        pos));
    body.v.push_back(lxWhile(
        lxBin(Expr::Ne,
              lxCall("atomic_load_i32",
                     ExprList(lxAddrOf(serving, pos)), pos),
              lxVar(ticket, pos), pos),
        StmtList(), pos));
}
Stmt lxLockRelease(const char* serving, const char* ticket,
                   const TNodePos& pos) {
    return mkExprStmt(
        lxCall("atomic_store_i32",
               ExprList(lxAddrOf(serving, pos),
                        lxBin(Expr::Add, lxVar(ticket, pos),
                              lxNum(1, pos), pos)),
               pos),
        pos);
}
// State slots (i64 view): [0]=length [1]=capacity [2]=data pointer.
E lxSlot(const char* state, int64_t index, const TNodePos& pos) {
    return lxFieldAt(state, Ty::I64, index, pos);
}
Stmt lxSlotStore(const char* state, int64_t index, E value,
                 const TNodePos& pos) {
    return lxFieldStore(state, Ty::I64, index, std::move(value), pos);
}
E lxElemRead(const char* data, Ty elem, E index,
             const TNodePos& pos) {
    E read = mkExpr(Expr::Index, pos);
    read->a = mkCast(lxVar(data, pos), tyPtrToElem(elem), pos);
    read->b = std::move(index);
    return read;
}
Stmt lxElemStore(const char* data, Ty elem, E index, E value,
                 const TNodePos& pos) {
    Stmt store = mkStmt(Stmt::FieldAssign, pos);
    E access = mkExpr(Expr::Index, pos);
    access->a = mkCast(lxVar(data, pos), tyPtrToElem(elem), pos);
    access->b = std::move(index);
    store.idx = std::move(access);
    store.expr = std::move(value);
    return store;
}
E lxCall(const std::string& name, ExprList args,
         const TNodePos& pos) {
    return mkCallArgs(name, std::move(args), pos);
}
E lxStateCall(int64_t tag, int64_t create, const TNodePos& pos) {
    return lxCall("__aster_cn_t_linux_container_state",
                  ExprList(lxVar("__aster_cn_t_lx_obj", pos),
                           lxNum(tag, pos), lxNum(create, pos)),
                  pos);
}
// Default element value: 0 / 0.0 / "" / null.
E lxDefaultValue(TLoweringContext& ctx, int kind,
                 const TNodePos& pos) {
    if (kind == kLxText) {
        E text = mkExpr(Expr::String, pos);
        text->name = internString(ctx, "");
        text->isStringValue = true;
        return mkCast(std::move(text), Ty::Ptr, pos);
    }
    if (kind == kLxF64)
        return mkCast(lxNum(0, pos), Ty::F64, pos);
    if (kind == kLxPtr)
        return mkCast(lxNum(0, pos), Ty::Ptr, pos);
    return lxNum(0, pos);
}
} // namespace

// Side table: entries of [object, state, tag] i64 triples in an
// arena array; state is a zero-filled 24-byte arena block. Answers
// null when absent and create==0, or on arena failure.
void ensureLinuxContainerState(TLoweringContext& ctx,
                               const TNodePos& pos) {
    if (ctx.functionNames.count(
            "__aster_cn_t_linux_container_state"))
        return;
    ensureArena(ctx, pos);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_container_table",
                       Ty::Ptr);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_container_count",
                       Ty::I64);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_container_cap",
                       Ty::I64);
    addPrimitiveGlobal(ctx, "__aster_cn_t_linux_container_lock_next",
                       Ty::I32);
    addPrimitiveGlobal(
        ctx, "__aster_cn_t_linux_container_lock_serving", Ty::I32);
    Function fn = lxFunction("__aster_cn_t_linux_container_state",
                             "Linux容器状态", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_tag", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_create", Ty::I64);
    StmtList body;
    lxLockAcquire(body, "__aster_cn_t_linux_container_lock_next",
                  "__aster_cn_t_linux_container_lock_serving",
                  "__aster_cn_t_lx_ticket", pos);
    body.v.push_back(mkLetStmt("__aster_cn_t_lx_result", Ty::Ptr,
                               lxNum(0, pos), pos));
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_entry", tyPtrToElem(Ty::I64),
        mkCast(lxVar("__aster_cn_t_linux_container_table", pos),
               tyPtrToElem(Ty::I64), pos),
        pos));
    body.v.push_back(
        mkLetStmt("__aster_cn_t_lx_i", Ty::I64, lxNum(0, pos), pos));
    {
        // while (i < count) { if (entry[i*3]==obj && entry[i*3+2]==tag)
        //   { result = entry[i*3+1]; i = count; } else i += 1; }
        auto at = [&](int64_t off) {
            return lxElemRead(
                "__aster_cn_t_lx_entry", Ty::I64,
                lxBin(Expr::Add,
                      lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_i", pos),
                            lxNum(3, pos), pos),
                      lxNum(off, pos), pos),
                pos);
        };
        StmtList hit;
        hit.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_result",
            mkCast(at(1), Ty::Ptr, pos), pos));
        hit.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_i",
            lxVar("__aster_cn_t_linux_container_count", pos), pos));
        StmtList loop;
        loop.v.push_back(mkIfStmt(
            lxBin(Expr::And,
                  lxBin(Expr::Eq, at(0),
                        mkCast(lxVar("__aster_cn_t_lx_obj", pos),
                               Ty::I64, pos),
                        pos),
                  lxBin(Expr::Eq, at(2),
                        lxVar("__aster_cn_t_lx_tag", pos), pos),
                  pos),
            std::move(hit),
            StmtList(lxInc("__aster_cn_t_lx_i", pos)), pos));
        body.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxVar("__aster_cn_t_linux_container_count", pos),
                  pos),
            std::move(loop), pos));
    }
    {
        // if (result == 0 && create != 0) { grow table if full;
        //   state = alloc(24); if (state) { append entry; result = state; } }
        StmtList create;
        create.v.push_back(mkLetStmt("__aster_cn_t_lx_newcap",
                                     Ty::I64, lxNum(0, pos), pos));
        create.v.push_back(mkLetStmt("__aster_cn_t_lx_newtable",
                                     tyPtrToElem(Ty::U8),
                                     lxNum(0, pos), pos));
        create.v.push_back(mkLetStmt("__aster_cn_t_lx_j", Ty::I64,
                                     lxNum(0, pos), pos));
        {
            StmtList grow;
            grow.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_newcap",
                lxBin(Expr::Mul,
                      lxVar("__aster_cn_t_linux_container_cap", pos),
                      lxNum(2, pos), pos),
                pos));
            grow.v.push_back(lxIf(
                lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_newcap", pos),
                      lxNum(0, pos), pos),
                StmtList(mkAssignStmt("__aster_cn_t_lx_newcap",
                                      lxNum(16, pos), pos)),
                pos));
            grow.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_newtable",
                lxAlloc(lxBin(Expr::Mul,
                              lxVar("__aster_cn_t_lx_newcap", pos),
                              lxNum(24, pos), pos),
                        pos),
                pos));
            StmtList commit;
            commit.v.push_back(
                mkAssignStmt("__aster_cn_t_lx_j", lxNum(0, pos), pos));
            StmtList copy;
            copy.v.push_back(lxElemStore(
                "__aster_cn_t_lx_newtable", Ty::I64,
                lxVar("__aster_cn_t_lx_j", pos),
                lxElemRead("__aster_cn_t_lx_entry", Ty::I64,
                           lxVar("__aster_cn_t_lx_j", pos), pos),
                pos));
            copy.v.push_back(lxInc("__aster_cn_t_lx_j", pos));
            commit.v.push_back(lxWhile(
                lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_j", pos),
                      lxBin(Expr::Mul,
                            lxVar(
                                "__aster_cn_t_linux_container_count",
                                pos),
                            lxNum(3, pos), pos),
                      pos),
                std::move(copy), pos));
            commit.v.push_back(mkAssignStmt(
                "__aster_cn_t_linux_container_table",
                mkCast(lxVar("__aster_cn_t_lx_newtable", pos),
                       Ty::Ptr, pos),
                pos));
            commit.v.push_back(mkAssignStmt(
                "__aster_cn_t_linux_container_cap",
                lxVar("__aster_cn_t_lx_newcap", pos), pos));
            commit.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_entry",
                mkCast(lxVar("__aster_cn_t_lx_newtable", pos),
                       tyPtrToElem(Ty::I64), pos),
                pos));
            grow.v.push_back(lxIf(
                lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_newtable", pos),
                      lxNum(0, pos), pos),
                std::move(commit), pos));
            create.v.push_back(lxIf(
                lxBin(Expr::Ge,
                      lxVar("__aster_cn_t_linux_container_count", pos),
                      lxVar("__aster_cn_t_linux_container_cap", pos),
                      pos),
                std::move(grow), pos));
        }
        create.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_state", tyPtrToElem(Ty::U8),
            lxAlloc(lxNum(24, pos), pos), pos));
        {
            StmtList append;
            auto base = [&]() {
                return lxBin(
                    Expr::Mul,
                    lxVar("__aster_cn_t_linux_container_count", pos),
                    lxNum(3, pos), pos);
            };
            append.v.push_back(lxElemStore(
                "__aster_cn_t_lx_entry", Ty::I64, base(),
                mkCast(lxVar("__aster_cn_t_lx_obj", pos), Ty::I64,
                       pos),
                pos));
            append.v.push_back(lxElemStore(
                "__aster_cn_t_lx_entry", Ty::I64,
                lxBin(Expr::Add, base(), lxNum(1, pos), pos),
                mkCast(lxVar("__aster_cn_t_lx_state", pos), Ty::I64,
                       pos),
                pos));
            append.v.push_back(lxElemStore(
                "__aster_cn_t_lx_entry", Ty::I64,
                lxBin(Expr::Add, base(), lxNum(2, pos), pos),
                lxVar("__aster_cn_t_lx_tag", pos), pos));
            append.v.push_back(
                lxInc("__aster_cn_t_linux_container_count", pos));
            append.v.push_back(mkAssignStmt(
                "__aster_cn_t_lx_result",
                mkCast(lxVar("__aster_cn_t_lx_state", pos), Ty::Ptr,
                       pos),
                pos));
            create.v.push_back(lxIf(
                lxBin(Expr::And,
                      lxBin(Expr::Ne,
                            lxVar("__aster_cn_t_lx_state", pos),
                            lxNum(0, pos), pos),
                      lxBin(Expr::Lt,
                            lxVar(
                                "__aster_cn_t_linux_container_count",
                                pos),
                            lxVar("__aster_cn_t_linux_container_cap",
                                  pos),
                            pos),
                      pos),
                std::move(append), pos));
        }
        body.v.push_back(lxIf(
            lxBin(Expr::And,
                  lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_result", pos),
                        lxNum(0, pos), pos),
                  lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_create", pos),
                        lxNum(0, pos), pos),
                  pos),
            std::move(create), pos));
    }
    body.v.push_back(lxLockRelease(
        "__aster_cn_t_linux_container_lock_serving",
        "__aster_cn_t_lx_ticket", pos));
    body.v.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_result", pos), pos));
    fn.body = std::move(body.v);
    lxFinish(ctx, fn);
}

namespace {
// Shared prologue: let state: ptr<u8> = container_state(obj, tag,
// create); (null-checked by the caller body).
Stmt lxStateLet(int64_t tag, int64_t create, const TNodePos& pos) {
    return mkLetStmt("__aster_cn_t_lx_state", tyPtrToElem(Ty::U8),
                     mkCast(lxStateCall(tag, create, pos),
                            tyPtrToElem(Ty::U8), pos),
                     pos);
}
} // namespace

void ensureLinuxContainerLength(TLoweringContext& ctx,
                                const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_vec_length"))
        return;
    ensureLinuxContainerState(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_vec_length",
                             "Linux容器长度", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    fn.body.push_back(lxStateLet(1, 0, pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_state", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(returnStmt(
        mkCast(lxSlot("__aster_cn_t_lx_state", 0, pos), Ty::I32,
               pos),
        pos));
    lxFinish(ctx, fn);
}

void ensureLinuxContainerPush(TLoweringContext& ctx,
                              const TNodePos& pos, int kind) {
    std::string symbol = std::string("__aster_cn_t_linux_vec_push_") +
                         lxKindSuffix(kind);
    if (ctx.functionNames.count(symbol)) return;
    ensureLinuxContainerState(ctx, pos);
    Function fn = lxFunction(symbol.c_str(), "Linux容器添加",
                             Ty::Void);
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_value", lxKindTy(kind));
    fn.body.push_back(lxStateLet(1, 1, pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_state", pos),
              lxNum(0, pos), pos),
        StmtList(mkStmt(Stmt::Return, pos)), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_data", tyPtrToElem(Ty::U8),
        mkCast(lxSlot("__aster_cn_t_lx_state", 2, pos),
               tyPtrToElem(Ty::U8), pos),
        pos));
    {
        // if (len >= cap) { newcap = cap ? cap*2 : 8;
        //   newdata = alloc(newcap*8); if (!newdata) return;
        //   copy len slots; data = newdata; slot[1] = newcap;
        //   slot[2] = newdata; }
        StmtList grow;
        grow.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_newcap", Ty::I64,
            lxBin(Expr::Mul, lxSlot("__aster_cn_t_lx_state", 1, pos),
                  lxNum(2, pos), pos),
            pos));
        grow.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_newcap", pos),
                  lxNum(0, pos), pos),
            StmtList(mkAssignStmt("__aster_cn_t_lx_newcap",
                                  lxNum(8, pos), pos)),
            pos));
        grow.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_newdata", tyPtrToElem(Ty::U8),
            lxAlloc(lxBin(Expr::Mul,
                          lxVar("__aster_cn_t_lx_newcap", pos),
                          lxNum(8, pos), pos),
                    pos),
            pos));
        grow.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_newdata", pos),
                  lxNum(0, pos), pos),
            StmtList(mkStmt(Stmt::Return, pos)), pos));
        grow.v.push_back(
            mkLetStmt("__aster_cn_t_lx_i", Ty::I64, lxNum(0, pos),
                      pos));
        StmtList copy;
        copy.v.push_back(lxElemStore(
            "__aster_cn_t_lx_newdata", Ty::I64,
            lxVar("__aster_cn_t_lx_i", pos),
            lxElemRead("__aster_cn_t_lx_data", Ty::I64,
                       lxVar("__aster_cn_t_lx_i", pos), pos),
            pos));
        copy.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        grow.v.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxSlot("__aster_cn_t_lx_state", 0, pos), pos),
            std::move(copy), pos));
        grow.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_data",
            lxVar("__aster_cn_t_lx_newdata", pos), pos));
        grow.v.push_back(lxSlotStore(
            "__aster_cn_t_lx_state", 1,
            lxVar("__aster_cn_t_lx_newcap", pos), pos));
        grow.v.push_back(lxSlotStore(
            "__aster_cn_t_lx_state", 2,
            mkCast(lxVar("__aster_cn_t_lx_newdata", pos), Ty::I64,
                   pos),
            pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Ge, lxSlot("__aster_cn_t_lx_state", 0, pos),
                  lxSlot("__aster_cn_t_lx_state", 1, pos), pos),
            std::move(grow), pos));
    }
    fn.body.push_back(lxElemStore(
        "__aster_cn_t_lx_data", lxKindTy(kind),
        lxSlot("__aster_cn_t_lx_state", 0, pos),
        lxVar("__aster_cn_t_lx_value", pos), pos));
    fn.body.push_back(lxSlotStore(
        "__aster_cn_t_lx_state", 0,
        lxBin(Expr::Add, lxSlot("__aster_cn_t_lx_state", 0, pos),
              lxNum(1, pos), pos),
        pos));
    fn.body.push_back(mkStmt(Stmt::Return, pos));
    lxFinish(ctx, fn);
}

void ensureLinuxContainerGet(TLoweringContext& ctx,
                             const TNodePos& pos, int kind) {
    std::string symbol = std::string("__aster_cn_t_linux_vec_get_") +
                         lxKindSuffix(kind);
    if (ctx.functionNames.count(symbol)) return;
    ensureLinuxContainerState(ctx, pos);
    Function fn = lxFunction(symbol.c_str(), "Linux容器取成员",
                             lxKindTy(kind));
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_index", Ty::I64);
    fn.body.push_back(lxStateLet(1, 0, pos));
    // Out of range (or no state) answers the default value; the
    // original vector operator[] was unchecked undefined behaviour.
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_state", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Or,
                    lxBin(Expr::Lt,
                          lxVar("__aster_cn_t_lx_index", pos),
                          lxNum(0, pos), pos),
                    lxBin(Expr::Ge,
                          lxVar("__aster_cn_t_lx_index", pos),
                          lxSlot("__aster_cn_t_lx_state", 0, pos),
                          pos),
                    pos),
              pos),
        lxDefaultValue(ctx, kind, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_data", tyPtrToElem(Ty::U8),
        mkCast(lxSlot("__aster_cn_t_lx_state", 2, pos),
               tyPtrToElem(Ty::U8), pos),
        pos));
    fn.body.push_back(returnStmt(
        lxElemRead("__aster_cn_t_lx_data", lxKindTy(kind),
                   lxVar("__aster_cn_t_lx_index", pos), pos),
        pos));
    lxFinish(ctx, fn);
}

namespace {
// Text equality for hash keys: byte-wise, null counts as empty.
void ensureLinuxTextEqual(TLoweringContext& ctx,
                          const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_text_equal"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_text_equal",
                             "Linux文本相等", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_a", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_b", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I64,
                                lxNum(0, pos), pos));
    StmtList loop;
    loop.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_ca", Ty::I32,
        lxByteAt("__aster_cn_t_lx_a", lxVar("__aster_cn_t_lx_i", pos),
                 pos),
        pos));
    loop.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_cb", Ty::I32,
        lxByteAt("__aster_cn_t_lx_b", lxVar("__aster_cn_t_lx_i", pos),
                 pos),
        pos));
    // A null text reads as empty: its first byte is the terminator.
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_a", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_ca", lxNum(0, pos),
                              pos)),
        pos));
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_b", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_cb", lxNum(0, pos),
                              pos)),
        pos));
    loop.v.push_back(ifReturn(
        lxBin(Expr::Ne, lxVar("__aster_cn_t_lx_ca", pos),
              lxVar("__aster_cn_t_lx_cb", pos), pos),
        lxNum(0, pos), pos));
    loop.v.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_ca", pos),
              lxNum(0, pos), pos),
        lxNum(1, pos), pos));
    loop.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
    fn.body.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    fn.body.push_back(returnStmt(lxNum(1, pos), pos));
    lxFinish(ctx, fn);
}
// Key hash per kind. i64/ptr: splitmix64 finalizer over the bits.
// text: FNV-1a over the bytes (null = empty). f64: scaled truncation
// then the same finalizer (equality still decides; NaN keys never
// match, as in unordered_map).
void ensureLinuxHashKey(TLoweringContext& ctx, const TNodePos& pos,
                        int kind) {
    std::string symbol = std::string("__aster_cn_t_linux_hash_key_") +
                         lxKindSuffix(kind);
    if (ctx.functionNames.count(symbol)) return;
    Function fn = lxFunction(symbol.c_str(), "Linux哈希键", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_key",
             kind == kLxText ? tyPtrToElem(Ty::U8) : lxKindTy(kind));
    if (kind == kLxText) {
        fn.body.push_back(mkLetStmt(
            "__aster_cn_t_lx_h", Ty::I64,
            lxNum(static_cast<int64_t>(14695981039346656037ULL), pos), pos));
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_key", pos),
                  lxNum(0, pos), pos),
            lxVar("__aster_cn_t_lx_h", pos), pos));
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I64,
                                    lxNum(0, pos), pos));
        StmtList loop;
        loop.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_c", Ty::I32,
            lxByteAt("__aster_cn_t_lx_key",
                     lxVar("__aster_cn_t_lx_i", pos), pos),
            pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_c", pos),
                  lxNum(0, pos), pos),
            StmtList(lxBreak(pos)), pos));
        loop.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_h",
            lxBin(Expr::Mul,
                  lxBin(Expr::BitXor, lxVar("__aster_cn_t_lx_h", pos),
                        lxVar("__aster_cn_t_lx_c", pos), pos),
                  lxNum(1099511628211LL, pos), pos),
            pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        fn.body.push_back(
            lxWhile(lxNum(1, pos), std::move(loop), pos));
        fn.body.push_back(
            returnStmt(lxVar("__aster_cn_t_lx_h", pos), pos));
    } else {
        E seed;
        if (kind == kLxF64) {
            E scaled = lxBin(
                Expr::Add,
                lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_key", pos),
                      mkCast(lxNum(1000003, pos), Ty::F64, pos), pos),
                mkCast(lxNum(12345, pos), Ty::F64, pos), pos);
            seed = mkCast(std::move(scaled), Ty::I64, pos);
        } else {
            seed = mkCast(lxVar("__aster_cn_t_lx_key", pos), Ty::I64,
                          pos);
        }
        fn.body.push_back(mkLetStmt("__aster_cn_t_lx_h", Ty::I64,
                                    std::move(seed), pos));
        auto mix = [&](uint64_t mul) {
            fn.body.push_back(mkAssignStmt(
                "__aster_cn_t_lx_h",
                lxBin(Expr::BitXor, lxVar("__aster_cn_t_lx_h", pos),
                      lxBin(Expr::Shr, lxVar("__aster_cn_t_lx_h", pos),
                            lxNum(33, pos), pos),
                      pos),
                pos));
            if (mul)
                fn.body.push_back(mkAssignStmt(
                    "__aster_cn_t_lx_h",
                    lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_h", pos),
                          lxNum(static_cast<int64_t>(mul), pos), pos),
                    pos));
        };
        mix(0xff51afd7ed558ccdULL);
        mix(0xc4ceb9fe1a85ec53ULL);
        mix(0);
        fn.body.push_back(
            returnStmt(lxVar("__aster_cn_t_lx_h", pos), pos));
    }
    lxFinish(ctx, fn);
}
// Grow/rehash the hash state when the next insert would pass 70%
// load (or the table is still empty). Entries are [key, value,
// occupied] i64 triples; the key/value slots are read and written
// through their kind views. Answers 1 when the table is usable.
void ensureLinuxHashGrow(TLoweringContext& ctx, const TNodePos& pos,
                         int keyKind, int valKind) {
    std::string symbol = std::string("__aster_cn_t_linux_hash_grow_") +
                         lxKindSuffix(keyKind) + "_" +
                         lxKindSuffix(valKind);
    if (ctx.functionNames.count(symbol)) return;
    ensureArena(ctx, pos);
    ensureLinuxHashKey(ctx, pos, keyKind);
    Function fn = lxFunction(symbol.c_str(), "Linux哈希扩容", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_state", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::And,
              lxBin(Expr::Gt, lxSlot("__aster_cn_t_lx_state", 1, pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Le,
                    lxBin(Expr::Mul,
                          lxBin(Expr::Add,
                                lxSlot("__aster_cn_t_lx_state", 0,
                                       pos),
                                lxNum(1, pos), pos),
                          lxNum(10, pos), pos),
                    lxBin(Expr::Mul,
                          lxSlot("__aster_cn_t_lx_state", 1, pos),
                          lxNum(7, pos), pos),
                    pos),
              pos),
        lxNum(1, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_newcap", Ty::I64,
        lxBin(Expr::Mul, lxSlot("__aster_cn_t_lx_state", 1, pos),
              lxNum(2, pos), pos),
        pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_newcap", pos),
              lxNum(0, pos), pos),
        StmtList(mkAssignStmt("__aster_cn_t_lx_newcap", lxNum(16, pos),
                              pos)),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_newdata", tyPtrToElem(Ty::U8),
        lxAlloc(lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_newcap", pos),
                      lxNum(24, pos), pos),
                pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_newdata", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_olddata", tyPtrToElem(Ty::U8),
        mkCast(lxSlot("__aster_cn_t_lx_state", 2, pos),
               tyPtrToElem(Ty::U8), pos),
        pos));
    fn.body.push_back(
        mkLetStmt("__aster_cn_t_lx_i", Ty::I64, lxNum(0, pos), pos));
    {
        // Rehash every occupied old entry into the new table.
        StmtList loop;
        auto oldAt = [&](Ty elem, int64_t off) {
            return lxElemRead(
                "__aster_cn_t_lx_olddata", elem,
                lxBin(Expr::Add,
                      lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_i", pos),
                            lxNum(3, pos), pos),
                      lxNum(off, pos), pos),
                pos);
        };
        StmtList place;
        place.v.push_back(mkLetStmt(
            "__aster_cn_t_lx_idx", Ty::I64,
            lxBin(Expr::BitAnd,
                  lxCall(std::string("__aster_cn_t_linux_hash_key_") +
                             lxKindSuffix(keyKind),
                         ExprList(oldAt(lxKindTy(keyKind), 0)), pos),
                  lxBin(Expr::Sub,
                        lxVar("__aster_cn_t_lx_newcap", pos),
                        lxNum(1, pos), pos),
                  pos),
            pos));
        StmtList probe;
        StmtList insert;
        insert.v.push_back(lxElemStore(
            "__aster_cn_t_lx_newdata", lxKindTy(keyKind),
            lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_idx", pos),
                  lxNum(3, pos), pos),
            oldAt(lxKindTy(keyKind), 0), pos));
        insert.v.push_back(lxElemStore(
            "__aster_cn_t_lx_newdata", lxKindTy(valKind),
            lxBin(Expr::Add,
                  lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_idx", pos),
                        lxNum(3, pos), pos),
                  lxNum(1, pos), pos),
            oldAt(lxKindTy(valKind), 1), pos));
        insert.v.push_back(lxElemStore(
            "__aster_cn_t_lx_newdata", Ty::I64,
            lxBin(Expr::Add,
                  lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_idx", pos),
                        lxNum(3, pos), pos),
                  lxNum(2, pos), pos),
            lxNum(1, pos), pos));
        insert.v.push_back(lxBreak(pos));
        probe.v.push_back(lxIf(
            lxBin(Expr::Eq,
                  lxElemRead(
                      "__aster_cn_t_lx_newdata", Ty::I64,
                      lxBin(Expr::Add,
                            lxBin(Expr::Mul,
                                  lxVar("__aster_cn_t_lx_idx", pos),
                                  lxNum(3, pos), pos),
                            lxNum(2, pos), pos),
                      pos),
                  lxNum(0, pos), pos),
            std::move(insert), pos));
        probe.v.push_back(mkAssignStmt(
            "__aster_cn_t_lx_idx",
            lxBin(Expr::BitAnd,
                  lxBin(Expr::Add, lxVar("__aster_cn_t_lx_idx", pos),
                        lxNum(1, pos), pos),
                  lxBin(Expr::Sub,
                        lxVar("__aster_cn_t_lx_newcap", pos),
                        lxNum(1, pos), pos),
                  pos),
            pos));
        place.v.push_back(
            lxWhile(lxNum(1, pos), std::move(probe), pos));
        loop.v.push_back(lxIf(
            lxBin(Expr::Ne, oldAt(Ty::I64, 2), lxNum(0, pos), pos),
            std::move(place), pos));
        loop.v.push_back(lxInc("__aster_cn_t_lx_i", pos));
        fn.body.push_back(lxWhile(
            lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
                  lxSlot("__aster_cn_t_lx_state", 1, pos), pos),
            std::move(loop), pos));
    }
    fn.body.push_back(lxSlotStore(
        "__aster_cn_t_lx_state", 1,
        lxVar("__aster_cn_t_lx_newcap", pos), pos));
    fn.body.push_back(lxSlotStore(
        "__aster_cn_t_lx_state", 2,
        mkCast(lxVar("__aster_cn_t_lx_newdata", pos), Ty::I64, pos),
        pos));
    fn.body.push_back(returnStmt(lxNum(1, pos), pos));
    lxFinish(ctx, fn);
}
// Probe body shared by put/get: walks from hash(key) until the key
// or an empty slot; on exit __aster_cn_t_lx_idx names the slot and
// __aster_cn_t_lx_found says whether the key was present. The state
// must already be grown (capacity > 0) and __aster_cn_t_lx_data /
// __aster_cn_t_lx_key declared by the caller.
StmtList lxHashProbe(int keyKind, const TNodePos& pos) {
    StmtList body;
    body.v.push_back(mkLetStmt(
        "__aster_cn_t_lx_idx", Ty::I64,
        lxBin(Expr::BitAnd,
              lxCall(std::string("__aster_cn_t_linux_hash_key_") +
                         lxKindSuffix(keyKind),
                     ExprList(lxVar("__aster_cn_t_lx_key", pos)), pos),
              lxBin(Expr::Sub, lxSlot("__aster_cn_t_lx_state", 1, pos),
                    lxNum(1, pos), pos),
              pos),
        pos));
    body.v.push_back(mkLetStmt("__aster_cn_t_lx_found", Ty::I64,
                               lxNum(0, pos), pos));
    auto entryAt = [&](Ty elem, int64_t off) {
        return lxElemRead(
            "__aster_cn_t_lx_data", elem,
            lxBin(Expr::Add,
                  lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_idx", pos),
                        lxNum(3, pos), pos),
                  lxNum(off, pos), pos),
            pos);
    };
    E keyEq;
    if (keyKind == kLxText) {
        keyEq = lxBin(
            Expr::Ne,
            lxCall("__aster_cn_t_linux_text_equal",
                   ExprList(
                       mkCast(entryAt(Ty::Ptr, 0),
                              tyPtrToElem(Ty::U8), pos),
                       mkCast(lxVar("__aster_cn_t_lx_key", pos),
                              tyPtrToElem(Ty::U8), pos)),
                   pos),
            lxNum(0, pos), pos);
    } else {
        keyEq = lxBin(Expr::Eq, entryAt(lxKindTy(keyKind), 0),
                      lxVar("__aster_cn_t_lx_key", pos), pos);
    }
    StmtList loop;
    loop.v.push_back(lxIf(
        lxBin(Expr::Eq, entryAt(Ty::I64, 2), lxNum(0, pos), pos),
        StmtList(lxBreak(pos)), pos));
    StmtList hit;
    hit.v.push_back(mkAssignStmt("__aster_cn_t_lx_found",
                                 lxNum(1, pos), pos));
    hit.v.push_back(lxBreak(pos));
    loop.v.push_back(lxIf(std::move(keyEq), std::move(hit), pos));
    loop.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_idx",
        lxBin(Expr::BitAnd,
              lxBin(Expr::Add, lxVar("__aster_cn_t_lx_idx", pos),
                    lxNum(1, pos), pos),
              lxBin(Expr::Sub, lxSlot("__aster_cn_t_lx_state", 1, pos),
                    lxNum(1, pos), pos),
              pos),
        pos));
    body.v.push_back(lxWhile(lxNum(1, pos), std::move(loop), pos));
    return body;
}
Stmt lxHashStoreSlot(Ty elem, int64_t off, E value,
                     const TNodePos& pos) {
    return lxElemStore(
        "__aster_cn_t_lx_data", elem,
        lxBin(Expr::Add,
              lxBin(Expr::Mul, lxVar("__aster_cn_t_lx_idx", pos),
                    lxNum(3, pos), pos),
              lxNum(off, pos), pos),
        std::move(value), pos);
}
} // namespace

void ensureLinuxHashPut(TLoweringContext& ctx, const TNodePos& pos,
                        int keyKind, int valKind) {
    std::string symbol = std::string("__aster_cn_t_linux_hash_put_") +
                         lxKindSuffix(keyKind) + "_" +
                         lxKindSuffix(valKind);
    if (ctx.functionNames.count(symbol)) return;
    ensureLinuxContainerState(ctx, pos);
    ensureLinuxHashGrow(ctx, pos, keyKind, valKind);
    if (keyKind == kLxText) ensureLinuxTextEqual(ctx, pos);
    Function fn = lxFunction(symbol.c_str(), "Linux哈希置入",
                             Ty::Void);
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_key", lxKindTy(keyKind));
    addParam(fn, "__aster_cn_t_lx_value", lxKindTy(valKind));
    fn.body.push_back(lxStateLet(2, 1, pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_state", pos),
              lxNum(0, pos), pos),
        StmtList(mkStmt(Stmt::Return, pos)), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq,
              lxCall(std::string("__aster_cn_t_linux_hash_grow_") +
                         lxKindSuffix(keyKind) + "_" +
                         lxKindSuffix(valKind),
                     ExprList(lxVar("__aster_cn_t_lx_state", pos)),
                     pos),
              lxNum(0, pos), pos),
        StmtList(mkStmt(Stmt::Return, pos)), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_data", tyPtrToElem(Ty::U8),
        mkCast(lxSlot("__aster_cn_t_lx_state", 2, pos),
               tyPtrToElem(Ty::U8), pos),
        pos));
    for (auto& stmt : lxHashProbe(keyKind, pos).v)
        fn.body.push_back(std::move(stmt));
    fn.body.push_back(lxHashStoreSlot(lxKindTy(keyKind), 0,
                                      lxVar("__aster_cn_t_lx_key",
                                            pos),
                                      pos));
    fn.body.push_back(lxHashStoreSlot(lxKindTy(valKind), 1,
                                      lxVar("__aster_cn_t_lx_value",
                                            pos),
                                      pos));
    fn.body.push_back(
        lxHashStoreSlot(Ty::I64, 2, lxNum(1, pos), pos));
    fn.body.push_back(lxIf(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_found", pos),
              lxNum(0, pos), pos),
        StmtList(lxSlotStore(
            "__aster_cn_t_lx_state", 0,
            lxBin(Expr::Add, lxSlot("__aster_cn_t_lx_state", 0, pos),
                  lxNum(1, pos), pos),
            pos)),
        pos));
    fn.body.push_back(mkStmt(Stmt::Return, pos));
    lxFinish(ctx, fn);
}

void ensureLinuxHashGet(TLoweringContext& ctx, const TNodePos& pos,
                        int keyKind, int valKind) {
    std::string symbol = std::string("__aster_cn_t_linux_hash_get_") +
                         lxKindSuffix(keyKind) + "_" +
                         lxKindSuffix(valKind);
    if (ctx.functionNames.count(symbol)) return;
    ensureLinuxContainerState(ctx, pos);
    ensureLinuxHashGrow(ctx, pos, keyKind, valKind);
    if (keyKind == kLxText) ensureLinuxTextEqual(ctx, pos);
    Function fn = lxFunction(symbol.c_str(), "Linux哈希取值",
                             lxKindTy(valKind));
    addParam(fn, "__aster_cn_t_lx_obj", Ty::Ptr);
    addParam(fn, "__aster_cn_t_lx_key", lxKindTy(keyKind));
    fn.body.push_back(lxStateLet(2, 1, pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Or,
              lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_state", pos),
                    lxNum(0, pos), pos),
              lxBin(Expr::Eq,
                    lxCall(std::string(
                               "__aster_cn_t_linux_hash_grow_") +
                               lxKindSuffix(keyKind) + "_" +
                               lxKindSuffix(valKind),
                           ExprList(
                               lxVar("__aster_cn_t_lx_state", pos)),
                           pos),
                    lxNum(0, pos), pos),
              pos),
        lxDefaultValue(ctx, valKind, pos), pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_data", tyPtrToElem(Ty::U8),
        mkCast(lxSlot("__aster_cn_t_lx_state", 2, pos),
               tyPtrToElem(Ty::U8), pos),
        pos));
    for (auto& stmt : lxHashProbe(keyKind, pos).v)
        fn.body.push_back(std::move(stmt));
    {
        // Missing key: insert the default value (unordered_map[]
        // semantics) and answer it.
        StmtList insert;
        insert.v.push_back(lxHashStoreSlot(
            lxKindTy(keyKind), 0, lxVar("__aster_cn_t_lx_key", pos),
            pos));
        insert.v.push_back(lxHashStoreSlot(
            lxKindTy(valKind), 1, lxDefaultValue(ctx, valKind, pos),
            pos));
        insert.v.push_back(
            lxHashStoreSlot(Ty::I64, 2, lxNum(1, pos), pos));
        insert.v.push_back(lxSlotStore(
            "__aster_cn_t_lx_state", 0,
            lxBin(Expr::Add, lxSlot("__aster_cn_t_lx_state", 0, pos),
                  lxNum(1, pos), pos),
            pos));
        fn.body.push_back(lxIf(
            lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_found", pos),
                  lxNum(0, pos), pos),
            std::move(insert), pos));
    }
    fn.body.push_back(returnStmt(
        lxElemRead("__aster_cn_t_lx_data", lxKindTy(valKind),
                   lxBin(Expr::Add,
                         lxBin(Expr::Mul,
                               lxVar("__aster_cn_t_lx_idx", pos),
                               lxNum(3, pos), pos),
                         lxNum(1, pos), pos),
                   pos),
        pos));
    lxFinish(ctx, fn);
}

// 线程.启动: mmap a 1 MiB stack and clone a detached thread running
// the entry trampoline, which dispatches 被启动 through the object's
// vtable (a subclass 事件 被启动() handler fills that slot; see
// effectiveMethods). The stack mapping is never freed (detach: the
// running thread owns it), the arena lifetime rule. Answers the tid
// or a negative errno; the library ignores it.
void ensureLinuxThreadStart(TLoweringContext& ctx,
                            const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_thread_start"))
        return;
    auto thread = ctx.classes.find("线程");
    if (thread == ctx.classes.end() || thread->second.sid < 0 ||
        thread->second.vtableSid < 0)
        fail(pos, "Linux线程启动 requires the 线程 class from "
                  "stdlib-t-linux/多线程.t");
    {
        Function entry = lxFunction("__aster_cn_t_linux_thread_entry",
                                    "Linux线程入口", Ty::Void);
        addParam(entry, "__aster_cn_t_lx_self", Ty::Ptr);
        E vptr = mkExpr(Expr::Field, pos);
        vptr->a = mkCast(lxVar("__aster_cn_t_lx_self", pos),
                         Ty::ptrTo(thread->second.sid), pos);
        vptr->name = "__aster_cn_vptr";
        E slot = mkExpr(Expr::Field, pos);
        slot->a = mkCast(std::move(vptr),
                         Ty::ptrTo(thread->second.vtableSid), pos);
        slot->name = "__aster_cn_slot_" + hexPart("被启动");
        E call = mkExpr(Expr::FieldCall, pos);
        call->a = std::move(slot);
        call->args.push_back(lxVar("__aster_cn_t_lx_self", pos));
        entry.body.push_back(mkExprStmt(std::move(call), pos));
        entry.body.push_back(mkStmt(Stmt::Return, pos));
        lxFinish(ctx, entry);
    }
    Function fn = lxFunction("__aster_cn_t_linux_thread_start",
                             "Linux线程启动", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_self", Ty::Ptr);
    {
        // let stack: ptr = __aster_cn_t_mmap(0, 1064960, 3, 34, -1, 0);
        // 1 MiB stack plus a 16 KiB guard page at the bottom
        // (mprotect PROT_NONE below), so overflow faults instead
        // of corrupting whatever mapping sits underneath.
        E call = mkCall("__aster_cn_t_mmap", pos);
        call->args.push_back(mkCast(lxNum(0, pos), Ty::Ptr, pos));
        call->args.push_back(lxNum(1064960, pos));
        call->args.push_back(lxNum(3, pos));
        call->args.push_back(lxNum(34, pos));
        call->args.push_back(lxNum(-1, pos));
        call->args.push_back(mkCast(lxNum(0, pos), Ty::I64, pos));
        fn.body.push_back(
            mkLetStmt("__aster_cn_t_lx_stack", Ty::Ptr,
                      std::move(call), pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Lt,
              mkCast(lxVar("__aster_cn_t_lx_stack", pos), Ty::I64,
                     pos),
              lxNum(0, pos), pos),
        lxNum(-1, pos), pos));
    {
        E guard = mkCall("__aster_cn_t_mprotect", pos);
        guard->args.push_back(lxVar("__aster_cn_t_lx_stack", pos));
        guard->args.push_back(lxNum(16384, pos));
        guard->args.push_back(lxNum(0, pos));
        fn.body.push_back(mkExprStmt(std::move(guard), pos));
    }
    {
        E call = mkCall("__aster_cn_t_clone_thread", pos);
        call->args.push_back(mkCast(
            mkVar("__aster_cn_t_linux_thread_entry", pos), Ty::Ptr,
            pos));
        call->args.push_back(lxVar("__aster_cn_t_lx_self", pos));
        call->args.push_back(mkCast(
            lxBin(Expr::Add,
                  mkCast(lxVar("__aster_cn_t_lx_stack", pos), Ty::I64,
                         pos),
                  lxNum(1064960, pos), pos),
            Ty::Ptr, pos));
        fn.body.push_back(returnStmt(std::move(call), pos));
    }
    lxFinish(ctx, fn);
}

// ---------------------------------------------------------------------------
// Linux 基本库 动态库 primitives (stdlib-t-linux/动态库.t):
// dlopen/dlsym/dlclose/dlerror plus typed indirect calls.
//
// Route: when the output image is loaded by a dynamic linker
// (options.linuxDlImport: --linux Android PIE or --so), the four
// dl entry points are declared external; the executable linker
// binds undefined function symbols through PLT stubs + GOT
// JUMP_SLOT relocations and derives DT_NEEDED libdl.so from the
// same ndkLibraryFor table the shared-object writer uses. The
// program's own code stays zero-libc; only these imports name
// libdl, and only when a 动态库 primitive is actually referenced
// (gc-sections prunes the rest), so a program without 动态库
// keeps its exact size and zero DT_NEEDED. TPIDR_EL0 is never
// rewritten by build-t programs (no TLS globals on this path),
// so the loaded libc's TLS (errno, dlerror buffer) stays intact.
//
// Without an interpreter (--linux-static / --static-pie / plain
// ET_EXEC / APK lowering) there is no dynamic linker to import
// from: 打开/取符号/关闭 answer 0 and 取错误信息 names the
// reason, instead of an unresolvable import or a crash. The
// indirect-call primitives work in both shapes (a 0 address
// answers 0 / "" / 0.0 rather than branching to null).
// ---------------------------------------------------------------------------
namespace {
// lxLiteralText: shared with the 系统操作 primitives above.
// __aster_cn_t_linux_copy_text(char*) -> 文本: arena copy of a
// NUL-terminated string; null answers "". Internal helper for
// dlerror / 调用文本函数 results, whose storage the caller does
// not own.
void ensureLinuxCopyText(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_copy_text"))
        return;
    ensureArena(ctx, pos);
    ensureStrLength(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_copy_text",
                             "Linux拷贝文本", tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_src", tyPtrToElem(Ty::U8));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_len", Ty::I32,
        lxCall("__aster_cn_t_str_length",
               ExprList(lxVar("__aster_cn_t_lx_src", pos)), pos),
        pos));
    fn.body.push_back(mkLetStmt(
        "__aster_cn_t_lx_buf", tyPtrToElem(Ty::U8),
        lxAlloc(lxBin(Expr::Add, lxVar("__aster_cn_t_lx_len", pos),
                      lxNum(1, pos), pos),
                pos),
        pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_buf", pos),
              lxNum(0, pos), pos),
        lxLiteralText(ctx, "", pos), pos));
    fn.body.push_back(mkLetStmt("__aster_cn_t_lx_i", Ty::I32,
                                lxNum(0, pos), pos));
    StmtList copy;
    copy.v.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_i", pos),
        lxByteAt("__aster_cn_t_lx_src",
                 lxVar("__aster_cn_t_lx_i", pos), pos),
        pos));
    copy.v.push_back(mkAssignStmt(
        "__aster_cn_t_lx_i",
        lxBin(Expr::Add, lxVar("__aster_cn_t_lx_i", pos),
              lxNum(1, pos), pos),
        pos));
    fn.body.push_back(lxWhile(
        lxBin(Expr::Lt, lxVar("__aster_cn_t_lx_i", pos),
              lxVar("__aster_cn_t_lx_len", pos), pos),
        std::move(copy), pos));
    fn.body.push_back(lxByteStore(
        "__aster_cn_t_lx_buf", lxVar("__aster_cn_t_lx_len", pos),
        lxNum(0, pos), pos));
    fn.body.push_back(
        returnStmt(lxVar("__aster_cn_t_lx_buf", pos), pos));
    lxFinish(ctx, fn);
}
// let fn: fn(sigParams) -> sigRet = (ptr)addr; — the named
// fn-pointer local an indirect call branches through (BLR),
// staged by the signature under AAPCS64 (x0-x7 / d0-d7).
Stmt lxFnLet(const std::vector<Ty>& sigParams, Ty sigRet,
             const char* addrVar, const TNodePos& pos) {
    Stmt let = mkStmt(Stmt::Let, pos);
    let.name = "__aster_cn_t_lx_fn";
    let.ty = Ty::Ptr;
    let.isPtr = true;
    let.isFunc = true;
    let.funcSig.params = sigParams;
    let.funcSig.ret = sigRet;
    let.expr = mkCast(lxVar(addrVar, pos), Ty::Ptr, pos);
    return let;
}
E lxFnCall(ExprList args, const TNodePos& pos) {
    return lxCall("__aster_cn_t_lx_fn", std::move(args), pos);
}
} // namespace

// Linux动态打开(路径) -> 长整数句柄: dlopen(path, RTLD_NOW=2).
// Empty/null path answers 0 (never the main-program handle).
void ensureLinuxDlOpen(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dl_open"))
        return;
    if (ctx.options.linuxDlImport)
        ensureExternal(ctx, "dlopen",
                       {tyPtrToElem(Ty::U8), Ty::I32}, Ty::Ptr,
                       "dlopen");
    Function fn = lxFunction("__aster_cn_t_linux_dl_open",
                             "Linux动态打开", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_path", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_path", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq,
              lxByteAt("__aster_cn_t_lx_path", lxNum(0, pos), pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    if (ctx.options.linuxDlImport) {
        fn.body.push_back(returnStmt(
            mkCast(lxCall("dlopen",
                          ExprList(lxVar("__aster_cn_t_lx_path", pos),
                                   lxNum(2, pos)), // RTLD_NOW
                          pos),
                   Ty::I64, pos),
            pos));
    } else {
        fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    }
    lxFinish(ctx, fn);
}

// Linux动态取符号(句柄, 名称) -> 长整数地址: dlsym.
void ensureLinuxDlSym(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dl_sym"))
        return;
    if (ctx.options.linuxDlImport)
        ensureExternal(ctx, "dlsym",
                       {Ty::Ptr, tyPtrToElem(Ty::U8)}, Ty::Ptr,
                       "dlsym");
    Function fn = lxFunction("__aster_cn_t_linux_dl_sym",
                             "Linux动态取符号", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_handle", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_name", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_handle", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_name", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    if (ctx.options.linuxDlImport) {
        fn.body.push_back(returnStmt(
            mkCast(lxCall("dlsym",
                          ExprList(mkCast(lxVar("__aster_cn_t_lx_handle",
                                                pos),
                                          Ty::Ptr, pos),
                                   lxVar("__aster_cn_t_lx_name", pos)),
                          pos),
                   Ty::I64, pos),
            pos));
    } else {
        fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    }
    lxFinish(ctx, fn);
}

// Linux动态关闭(句柄) -> 整数 1/0: dlclose == 0.
void ensureLinuxDlClose(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dl_close"))
        return;
    if (ctx.options.linuxDlImport)
        ensureExternal(ctx, "dlclose", {Ty::Ptr}, Ty::I32,
                       "dlclose");
    Function fn = lxFunction("__aster_cn_t_linux_dl_close",
                             "Linux动态关闭", Ty::I32);
    addParam(fn, "__aster_cn_t_lx_handle", Ty::I64);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_handle", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    if (ctx.options.linuxDlImport) {
        fn.body.push_back(ifReturn(
            lxBin(Expr::Eq,
                  lxCall("dlclose",
                         ExprList(mkCast(
                             lxVar("__aster_cn_t_lx_handle", pos),
                             Ty::Ptr, pos)),
                         pos),
                  lxNum(0, pos), pos),
            lxNum(1, pos), pos));
    }
    fn.body.push_back(returnStmt(lxNum(0, pos), pos));
    lxFinish(ctx, fn);
}

// Linux动态错误() -> 文本: dlerror() copied to the arena (the
// dlerror buffer is overwritten by the next dl call; reading it
// also clears it, per POSIX). No error answers "". Without a
// dynamic linker the reason is named instead.
void ensureLinuxDlError(TLoweringContext& ctx,
                        const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_dl_error"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_dl_error",
                             "Linux动态错误", tyPtrToElem(Ty::U8));
    if (ctx.options.linuxDlImport) {
        ensureExternal(ctx, "dlerror", {}, Ty::Ptr, "dlerror");
        ensureLinuxCopyText(ctx, pos);
        fn.body.push_back(returnStmt(
            lxCall("__aster_cn_t_linux_copy_text",
                   ExprList(mkCast(lxCall("dlerror", ExprList(), pos),
                                   tyPtrToElem(Ty::U8), pos)),
                   pos),
            pos));
    } else {
        fn.body.push_back(returnStmt(
            lxLiteralText(
                ctx,
                "静态档无动态链接器:动态库不可用(--linux 档可用)",
                pos),
            pos));
    }
    lxFinish(ctx, fn);
}

// Linux文本地址(文本) -> 长整数: the char* itself, so text can
// ride a 长整数 parameter slot of a multi-argument external call.
void ensureLinuxTextAddress(TLoweringContext& ctx,
                            const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_text_address"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_text_address",
                             "Linux文本地址", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(returnStmt(
        mkCast(lxVar("__aster_cn_t_lx_text", pos), Ty::I64, pos),
        pos));
    lxFinish(ctx, fn);
}

namespace {
// Linux调用长整数函数N(地址, 参数1..N) -> 长整数: indirect
// call, i64 parameters in x0.. and the i64 result from x0. A
// C int result only guarantees the low 32 bits (AAPCS64 leaves
// the upper half of x0 unspecified); documented in 动态库.t.
void ensureLinuxCallLongImpl(TLoweringContext& ctx,
                             const TNodePos& pos, int arity) {
    const std::string symbol =
        "__aster_cn_t_linux_call_long" + std::to_string(arity);
    if (ctx.functionNames.count(symbol)) return;
    Function fn = lxFunction(
        symbol.c_str(),
        arity == 0   ? "Linux调用长整数函数0"
        : arity == 1 ? "Linux调用长整数函数1"
        : arity == 2 ? "Linux调用长整数函数2"
                     : "Linux调用长整数函数3",
        Ty::I64);
    addParam(fn, "__aster_cn_t_lx_addr", Ty::I64);
    std::vector<Ty> sigParams;
    ExprList args;
    for (int i = 0; i < arity; ++i) {
        const std::string name =
            "__aster_cn_t_lx_a" + std::to_string(i + 1);
        addParam(fn, name, Ty::I64);
        sigParams.push_back(Ty::I64);
        args.v.push_back(lxVar(name.c_str(), pos));
    }
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_addr", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(
        lxFnLet(sigParams, Ty::I64, "__aster_cn_t_lx_addr", pos));
    fn.body.push_back(
        returnStmt(lxFnCall(std::move(args), pos), pos));
    lxFinish(ctx, fn);
}
} // namespace

void ensureLinuxCallLong0(TLoweringContext& ctx,
                          const TNodePos& pos) {
    ensureLinuxCallLongImpl(ctx, pos, 0);
}
void ensureLinuxCallLong1(TLoweringContext& ctx,
                          const TNodePos& pos) {
    ensureLinuxCallLongImpl(ctx, pos, 1);
}
void ensureLinuxCallLong2(TLoweringContext& ctx,
                          const TNodePos& pos) {
    ensureLinuxCallLongImpl(ctx, pos, 2);
}
void ensureLinuxCallLong3(TLoweringContext& ctx,
                          const TNodePos& pos) {
    ensureLinuxCallLongImpl(ctx, pos, 3);
}

// Linux以文本调用长整数函数(地址, 文本) -> 长整数: char* in
// x0, i64 result (strlen/atol shape).
void ensureLinuxCallTextToLong(TLoweringContext& ctx,
                               const TNodePos& pos) {
    if (ctx.functionNames.count(
            "__aster_cn_t_linux_call_text_to_long"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_call_text_to_long",
                             "Linux以文本调用长整数函数", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_addr", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_addr", pos),
              lxNum(0, pos), pos),
        lxNum(0, pos), pos));
    fn.body.push_back(lxFnLet({tyPtrToElem(Ty::U8)}, Ty::I64,
                              "__aster_cn_t_lx_addr", pos));
    fn.body.push_back(returnStmt(
        lxFnCall(ExprList(lxVar("__aster_cn_t_lx_text", pos)), pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux调用文本函数(地址, 文本) -> 文本: char* in, char* out
// copied to the arena (strdup shape); a null result or a 0
// address answers "". Freeing the original is the caller's
// business, per the callee's contract.
void ensureLinuxCallText(TLoweringContext& ctx,
                         const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_call_text"))
        return;
    ensureLinuxCopyText(ctx, pos);
    Function fn = lxFunction("__aster_cn_t_linux_call_text",
                             "Linux调用文本函数",
                             tyPtrToElem(Ty::U8));
    addParam(fn, "__aster_cn_t_lx_addr", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_text", tyPtrToElem(Ty::U8));
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_addr", pos),
              lxNum(0, pos), pos),
        lxLiteralText(ctx, "", pos), pos));
    fn.body.push_back(lxFnLet({tyPtrToElem(Ty::U8)},
                              tyPtrToElem(Ty::U8),
                              "__aster_cn_t_lx_addr", pos));
    fn.body.push_back(returnStmt(
        lxCall("__aster_cn_t_linux_copy_text",
               ExprList(lxFnCall(
                   ExprList(lxVar("__aster_cn_t_lx_text", pos)),
                   pos)),
               pos),
        pos));
    lxFinish(ctx, fn);
}

// Linux调用小数函数(地址, 小数) -> 小数: f64 in d0, f64 result
// from d0 (fabs shape).
void ensureLinuxCallDouble(TLoweringContext& ctx,
                           const TNodePos& pos) {
    if (ctx.functionNames.count("__aster_cn_t_linux_call_double"))
        return;
    Function fn = lxFunction("__aster_cn_t_linux_call_double",
                             "Linux调用小数函数", Ty::F64);
    addParam(fn, "__aster_cn_t_lx_addr", Ty::I64);
    addParam(fn, "__aster_cn_t_lx_x", Ty::F64);
    fn.body.push_back(ifReturn(
        lxBin(Expr::Eq, lxVar("__aster_cn_t_lx_addr", pos),
              lxNum(0, pos), pos),
        lxFloat(0, pos), pos));
    fn.body.push_back(lxFnLet({Ty::F64}, Ty::F64,
                              "__aster_cn_t_lx_addr", pos));
    fn.body.push_back(returnStmt(
        lxFnCall(ExprList(lxVar("__aster_cn_t_lx_x", pos)), pos),
        pos));
    lxFinish(ctx, fn);
}

void ensureStrConcat(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.concatDeclared) return;
    ctx.concatDeclared = true;
    ensureArena(ctx, pos);
    ensureStrLength(ctx, pos);
    Ty bytePtr = tyPtrToElem(Ty::U8);
    Function fn;
    fn.name = "__aster_cn_str_concat";
    fn.sourceName = "+";
    fn.retType = bytePtr;
    fn.returnPtr = true;
    addParam(fn, "__aster_cn_t_left", bytePtr);
    addParam(fn, "__aster_cn_t_right", bytePtr);
    auto lengthOf = [&](const char* name) {
        E call = mkCall("__aster_cn_t_str_length", pos);
        call->args.push_back(mkVar(name, pos));
        return call;
    };
    for (const char* side : {"left", "right"}) {
        Stmt let = mkStmt(Stmt::Let, pos);
        let.name = std::string("__aster_cn_t_") + side + "_len";
        let.ty = Ty::I32;
        let.expr = lengthOf(
            (std::string("__aster_cn_t_") + side).c_str());
        fn.body.push_back(std::move(let));
    }
    // let out: ptr<u8> = alloc(left_len + right_len + 1);
    Stmt let = mkStmt(Stmt::Let, pos);
    let.name = "__aster_cn_t_out";
    let.ty = bytePtr;
    let.isPtr = true;
    E alloc = mkCall("__aster_cn_t_alloc", pos);
    E total = mkExpr(Expr::Add, pos);
    E sum = mkExpr(Expr::Add, pos);
    sum->a = mkVar("__aster_cn_t_left_len", pos);
    sum->b = mkVar("__aster_cn_t_right_len", pos);
    total->a = std::move(sum);
    total->b = mkNum(1, pos);
    alloc->args.push_back(std::move(total));
    let.expr = mkCast(std::move(alloc), bytePtr, pos);
    fn.body.push_back(std::move(let));
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_out", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    // Copy loops, word-at-a-time with a byte tail (bench
    // 2026-12-15, same round as the word length scan above):
    // out[off + i] = src[i] in 8-byte chunks while i + 8 <= len.
    // Every chunk lies wholly inside both strings, so the
    // possibly-unaligned word load/store touches only valid
    // bytes (aarch64 normal memory permits unaligned access).
    {
        Stmt letI = mkStmt(Stmt::Let, pos);
        letI.name = "__aster_cn_t_i";
        letI.ty = Ty::I32;
        letI.expr = mkNum(0, pos);
        fn.body.push_back(std::move(letI));
    }
    for (const char* side : {"left", "right"}) {
        std::string src = std::string("__aster_cn_t_") + side;
        std::string len = src + "_len";
        auto offset = [&]() {
            if (std::string(side) == "left")
                return mkVar("__aster_cn_t_i", pos);
            return mkBinary(Expr::Add,
                            mkVar("__aster_cn_t_left_len", pos),
                            mkVar("__aster_cn_t_i", pos), pos);
        };
        auto stepI = [&](uint64_t by) {
            return mkAssignStmt(
                "__aster_cn_t_i",
                mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                         mkNum(by, pos), pos),
                pos);
        };
        fn.body.push_back(
            mkAssignStmt("__aster_cn_t_i", mkNum(0, pos), pos));
        {
            // while (i + 8 <= len) { word copy; i += 8; }
            Stmt loop = mkStmt(Stmt::While, pos);
            loop.expr = cmpExpr(
                Expr::Le,
                mkBinary(Expr::Add, mkVar("__aster_cn_t_i", pos),
                         mkNum(8, pos), pos),
                mkVar(len, pos), pos);
            Stmt store = mkStmt(Stmt::FieldAssign, pos);
            E access = mkExpr(Expr::Index, pos);
            access->a = mkCast(
                mkBinary(Expr::Add,
                         mkVar("__aster_cn_t_out", pos), offset(),
                         pos),
                tyPtrToElem(Ty::I64), pos);
            access->b = mkNum(0, pos);
            store.idx = std::move(access);
            E read = mkExpr(Expr::Index, pos);
            read->a = mkCast(
                mkBinary(Expr::Add, mkVar(src, pos),
                         mkVar("__aster_cn_t_i", pos), pos),
                tyPtrToElem(Ty::I64), pos);
            read->b = mkNum(0, pos);
            store.expr = std::move(read);
            loop.thenBody.push_back(std::move(store));
            loop.thenBody.push_back(stepI(8));
            fn.body.push_back(std::move(loop));
        }
        {
            // while (i < len) { out[off] = src[i]; i++; }
            Stmt loop = mkStmt(Stmt::While, pos);
            loop.expr = cmpExpr(Expr::Lt,
                                mkVar("__aster_cn_t_i", pos),
                                mkVar(len, pos), pos);
            Stmt store = mkStmt(Stmt::FieldAssign, pos);
            E access = mkExpr(Expr::Index, pos);
            access->a = mkVar("__aster_cn_t_out", pos);
            access->b = offset();
            store.idx = std::move(access);
            E read = mkExpr(Expr::Index, pos);
            read->a = mkVar(src, pos);
            read->b = mkVar("__aster_cn_t_i", pos);
            store.expr = std::move(read);
            loop.thenBody.push_back(std::move(store));
            loop.thenBody.push_back(stepI(1));
            fn.body.push_back(std::move(loop));
        }
    }
    // out[left_len + right_len] = 0; return out;
    Stmt term = mkStmt(Stmt::FieldAssign, pos);
    E access = mkExpr(Expr::Index, pos);
    access->a = mkVar("__aster_cn_t_out", pos);
    E at = mkExpr(Expr::Add, pos);
    at->a = mkVar("__aster_cn_t_left_len", pos);
    at->b = mkVar("__aster_cn_t_right_len", pos);
    access->b = std::move(at);
    term.idx = std::move(access);
    term.expr = mkNum(0, pos);
    fn.body.push_back(std::move(term));
    fn.body.push_back(
        returnStmt(mkVar("__aster_cn_t_out", pos), pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}

// P7f: __aster_cn_str_order true definition (was a bilingual
// runtime external with no definition in the APK link; the
// await demo's 文本 == surfaced it). Byte-wise strcmp over
// NUL-terminated UTF-8, null operand = empty (same convention
// as concat/length above).
void ensureStrOrder(TLoweringContext& ctx, const TNodePos& pos) {
    if (ctx.orderDeclared) return;
    ctx.orderDeclared = true;
    Ty bytePtr = tyPtrToElem(Ty::U8);
    Function fn;
    fn.name = "__aster_cn_str_order";
    fn.sourceName = "==";
    fn.retType = Ty::I32;
    addParam(fn, "__aster_cn_t_left", bytePtr);
    addParam(fn, "__aster_cn_t_right", bytePtr);
    for (const char* side : {"left", "right"}) {
        std::string name = std::string("__aster_cn_t_") + side;
        Stmt fix = mkStmt(Stmt::If, pos);
        fix.expr = cmpExpr(Expr::Eq, mkVar(name, pos),
                           mkNum(0, pos), pos);
        Stmt assign = mkStmt(Stmt::Assign, pos);
        assign.name = name;
        E empty = mkExpr(Expr::String, pos);
        empty->name = internString(ctx, "");
        empty->isStringValue = true;
        assign.expr = mkCast(std::move(empty), bytePtr, pos);
        fix.thenBody.push_back(std::move(assign));
        fn.body.push_back(std::move(fix));
    }
    Stmt letI = mkStmt(Stmt::Let, pos);
    letI.name = "__aster_cn_t_i";
    letI.ty = Ty::I32;
    letI.expr = mkNum(0, pos);
    fn.body.push_back(std::move(letI));
    Stmt loop = mkStmt(Stmt::While, pos);
    loop.expr = mkNum(1, pos);
    for (const char* side : {"left", "right"}) {
        std::string src = std::string("__aster_cn_t_") + side;
        Stmt let = mkStmt(Stmt::Let, pos);
        let.name = src + "_byte";
        let.ty = Ty::I32;
        E read = mkExpr(Expr::Index, pos);
        read->a = mkVar(src, pos);
        read->b = mkVar("__aster_cn_t_i", pos);
        let.expr = mkCast(std::move(read), Ty::I32, pos);
        loop.thenBody.push_back(std::move(let));
    }
    {
        Stmt diff = mkStmt(Stmt::If, pos);
        diff.expr = cmpExpr(Expr::Ne,
                            mkVar("__aster_cn_t_left_byte", pos),
                            mkVar("__aster_cn_t_right_byte", pos),
                            pos);
        E sub = mkExpr(Expr::Sub, pos);
        sub->a = mkVar("__aster_cn_t_left_byte", pos);
        sub->b = mkVar("__aster_cn_t_right_byte", pos);
        diff.thenBody.push_back(returnStmt(std::move(sub), pos));
        loop.thenBody.push_back(std::move(diff));
    }
    loop.thenBody.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_left_byte", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    Stmt step = mkStmt(Stmt::Assign, pos);
    step.name = "__aster_cn_t_i";
    E add = mkExpr(Expr::Add, pos);
    add->a = mkVar("__aster_cn_t_i", pos);
    add->b = mkNum(1, pos);
    step.expr = std::move(add);
    loop.thenBody.push_back(std::move(step));
    fn.body.push_back(std::move(loop));
    fn.body.push_back(returnStmt(mkNum(0, pos), pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
}

std::string ensureArrayLitFn(TLoweringContext& ctx, Ty elemTy,
                             uint32_t count, const TNodePos& pos) {
    std::string key = std::to_string(static_cast<int>(elemTy.k)) +
                      "/" + std::to_string(elemTy.sid) + "/" +
                      std::to_string(elemTy.ew) + "/" +
                      (elemTy.isString ? "s" : "-") + "/" +
                      std::to_string(count);
    auto it = ctx.arrayLitFns.find(key);
    if (it != ctx.arrayLitFns.end()) return it->second;
    ensureAllocArray(ctx, pos);
    std::string symbol = "__aster_cn_t_arraylit_" +
                         std::to_string(ctx.nextArrayLit++);
    ctx.arrayLitFns[key] = symbol;
    segNoteArrayLit(ctx, key, symbol);
    Function fn;
    fn.name = symbol;
    fn.sourceName = "数组字面量";
    fn.retType = tyPtrToElem(elemTy);
    fn.returnPtr = true;
    for (uint32_t i = 0; i < count; ++i)
        addParam(fn, "__aster_cn_t_elem_" + std::to_string(i), elemTy);
    Stmt let = mkStmt(Stmt::Let, pos);
    let.name = "__aster_cn_t_array";
    let.ty = tyPtrToElem(elemTy);
    let.isPtr = true;
    E alloc = mkCall("__aster_cn_t_alloc_array", pos);
    alloc->args.push_back(mkNum(count, pos));
    alloc->args.push_back(mkNum(tySize(elemTy), pos));
    let.expr = mkCast(std::move(alloc), tyPtrToElem(elemTy), pos);
    fn.body.push_back(std::move(let));
    fn.body.push_back(ifReturn(
        cmpExpr(Expr::Eq, mkVar("__aster_cn_t_array", pos),
                mkNum(0, pos), pos),
        mkNum(0, pos), pos));
    for (uint32_t i = 0; i < count; ++i)
        fn.body.push_back(indexStore(
            "__aster_cn_t_array", i,
            mkVar("__aster_cn_t_elem_" + std::to_string(i), pos),
            pos));
    fn.body.push_back(
        returnStmt(mkVar("__aster_cn_t_array", pos), pos));
    ctx.functionNames.insert(fn.name);
    ctx.result.functions.push_back(std::move(fn));
    return symbol;
}

void lowerConstructorInternal(TLoweringContext& ctx,
                              const std::string& owner) {
    auto it = ctx.classes.find(owner);
    if (it == ctx.classes.end() || it->second.ctorLowered) return;
    it->second.ctorLowered = true;
    segNoteClass(ctx, owner);
    if (it->second.decl && !it->second.decl->sourceFile.empty())
        ctx.currentFile = it->second.decl->sourceFile;
    TClassInfo cls = it->second;
    if (cls.isGenericTemplate || cls.isProxy ||
        !cls.valueTypeName.empty() || cls.noCreate || cls.sid < 0)
        return;
    ensureArena(ctx, cls.decl->pos);
    // Initializer: base init, vptr, field defaults/initializers,
    // layout statements (U-06-2).
    Function init;
    init.name = "__aster_cn_init_class_" + hexPart(owner);
    init.sourceName = owner;
    init.sourceFile = ctx.program ? ctx.program->sourceFile : "";
    init.line = cls.decl->pos.line;
    init.col = cls.decl->pos.column;
    init.retType = Ty::Void;
    addParam(init, "__aster_cn_init_object", Ty::ptrTo(cls.sid));
    TLoweringContext::Frame saved = std::move(ctx.frame);
    ctx.frame = TLoweringContext::Frame{};
    ctx.frame.className = owner;
    ctx.frame.methodName = "初始化";
    ctx.frame.locals["__aster_cn_this"] = owner;
    ctx.frame.locals["__aster_cn_init_object"] = owner;
    if (!cls.baseName.empty()) {
        auto base = ctx.classes.find(cls.baseName);
        if (base != ctx.classes.end() && !base->second.isProxy &&
            base->second.valueTypeName.empty() && !base->second.noCreate) {
            lowerConstructorInternal(ctx, cls.baseName);
            Stmt invoke = mkStmt(Stmt::Expr, cls.decl->pos);
            E call = mkCall("__aster_cn_init_class_" + hexPart(cls.baseName),
                            cls.decl->pos);
            call->args.push_back(mkCast(
                mkVar("__aster_cn_init_object", cls.decl->pos),
                Ty::ptrTo(base->second.sid), cls.decl->pos));
            invoke.expr = std::move(call);
            init.body.push_back(std::move(invoke));
        }
    }
    {
        Stmt setVptr = mkStmt(Stmt::FieldAssign, cls.decl->pos);
        E access = mkExpr(Expr::Field, cls.decl->pos);
        access->a = mkVar("__aster_cn_init_object", cls.decl->pos);
        access->name = "__aster_cn_vptr";
        setVptr.idx = std::move(access);
        E addr = mkExpr(Expr::AddrOf, cls.decl->pos);
        addr->a = mkVar(cls.vtableGlobal, cls.decl->pos);
        setVptr.expr = std::move(addr);
        init.body.push_back(std::move(setVptr));
    }
    for (const auto& entry : cls.fields) {
        const TFieldInfo& field = entry.second;
        if (field.isStatic) continue;
        const TNodePos fieldPos =
            field.decl ? field.decl->pos : field.pos;
        if (field.decl && field.decl->hasType &&
            !field.decl->type.arrayDims.empty() &&
            field.decl->type.arrayDims[0].hasSize)
            continue; // fixed array field: arena zero-fill is the default
        Stmt store = mkStmt(Stmt::FieldAssign, fieldPos);
        E access = mkExpr(Expr::Field, fieldPos);
        access->a = mkVar("__aster_cn_init_object", fieldPos);
        access->name = entry.first;
        store.idx = std::move(access);
        if (field.decl && field.decl->hasInit && field.decl->init) {
            std::string srcType = typeOfExpr(ctx, field.decl->init);
            E value = lowerExpr(ctx, field.decl->init, field.typeName);
            store.expr = convertValue(ctx, std::move(value), srcType,
                                      field.typeName, fieldPos);
        } else {
            // @code field fragments (decl null) take the zero
            // default; their Java initializer is placeholder
            // registration until P7, never silently executed.
            const bool nullable = field.codeMember ||
                                  (field.decl && field.decl->hasType &&
                                   field.decl->type.nullable);
            auto fieldCls = ctx.classes.find(baseTypeNameView(field.typeName));
            std::string proxyOwner =
                nullable ? std::string()
                         : proxyAutoCreateOwner(ctx, field.typeName);
            if (!proxyOwner.empty()) {
                // Proxy-typed field: construct the Java target
                // (proxyAutoCreateOwner), like a local declaration.
                store.expr =
                    proxyAutoCreateCall(ctx, proxyOwner, fieldPos);
            } else if (!nullable && fieldCls != ctx.classes.end() &&
                       !fieldCls->second.isProxy &&
                       fieldCls->second.valueTypeName.empty() &&
                       !fieldCls->second.noCreate &&
                       !isArrayTypeName(field.typeName)) {
                fieldCls->second.ctorNeeded = true;
                segNoteClass(ctx, fieldCls->second.name);
                store.expr = mkCall("__aster_cn_new_class_" +
                                        hexPart(fieldCls->second.name),
                                    fieldPos);
                store.expr->sourceName = field.typeName;
            } else {
                store.expr = defaultValue(ctx, field.typeName, fieldPos);
            }
        }
        init.body.push_back(std::move(store));
    }
    auto layout = ctx.layoutStmts.find(owner);
    if (layout != ctx.layoutStmts.end())
        for (auto& stmt : layout->second)
            init.body.push_back(std::move(stmt));
    init.body.push_back(mkStmt(Stmt::Return, cls.decl->pos));
    ctx.frame = std::move(saved);
    ctx.functionNames.insert(init.name);
    ctx.result.functions.push_back(std::move(init));
    // Constructor: allocate, initialize, return (T-02).
    Function ctor;
    ctor.name = "__aster_cn_new_class_" + hexPart(owner);
    ctor.sourceName = owner;
    ctor.sourceFile = ctx.program ? ctx.program->sourceFile : "";
    ctor.line = cls.decl->pos.line;
    ctor.col = cls.decl->pos.column;
    ctor.retType = Ty::ptrTo(cls.sid);
    ctor.returnPtr = true;
    Stmt object = mkStmt(Stmt::Let, cls.decl->pos);
    object.name = "__aster_cn_object";
    object.ty = Ty::ptrTo(cls.sid);
    object.isPtr = true;
    E allocCall = mkCall("__aster_cn_t_alloc", cls.decl->pos);
    uint32_t size = g_structs[static_cast<size_t>(cls.sid)].size;
    allocCall->args.push_back(mkNum(size == 0 ? 1 : size, cls.decl->pos));
    object.expr = std::move(allocCall);
    ctor.body.push_back(std::move(object));
    Stmt check = mkStmt(Stmt::If, cls.decl->pos);
    E eq = mkExpr(Expr::Eq, cls.decl->pos);
    eq->a = mkVar("__aster_cn_object", cls.decl->pos);
    eq->b = mkNum(0, cls.decl->pos);
    check.expr = std::move(eq);
    Stmt nullReturn = mkStmt(Stmt::Return, cls.decl->pos);
    nullReturn.expr = mkNum(0, cls.decl->pos);
    check.thenBody.push_back(std::move(nullReturn));
    ctor.body.push_back(std::move(check));
    Stmt invoke = mkStmt(Stmt::Expr, cls.decl->pos);
    E initCall = mkCall("__aster_cn_init_class_" + hexPart(owner),
                        cls.decl->pos);
    initCall->args.push_back(mkVar("__aster_cn_object", cls.decl->pos));
    invoke.expr = std::move(initCall);
    ctor.body.push_back(std::move(invoke));
    Stmt ret = mkStmt(Stmt::Return, cls.decl->pos);
    ret.expr = mkVar("__aster_cn_object", cls.decl->pos);
    ctor.body.push_back(std::move(ret));
    ctx.functionNames.insert(ctor.name);
    ctx.result.functions.push_back(std::move(ctor));
}

void collectStringLiterals(TLoweringContext& ctx, const TExprPtr& e);
void collectStringLiterals(TLoweringContext& ctx,
                           const std::vector<TStmtPtr>& stmts) {
    for (const auto& stmt : stmts) {
        if (!stmt) continue;
        collectStringLiterals(ctx, stmt->expr);
        collectStringLiterals(ctx, stmt->cond);
        collectStringLiterals(ctx, stmt->matchValue);
        if (stmt->field.hasInit) collectStringLiterals(ctx, stmt->field.init);
        collectStringLiterals(ctx, stmt->thenStmts);
        collectStringLiterals(ctx, stmt->elseStmts);
        collectStringLiterals(ctx, stmt->body);
        for (const auto& branch : stmt->elseIfs) {
            collectStringLiterals(ctx, branch.cond);
            collectStringLiterals(ctx, branch.stmts);
        }
        for (const auto& matchCase : stmt->cases) {
            for (const auto& match : matchCase.matches)
                collectStringLiterals(ctx, match);
            collectStringLiterals(ctx, matchCase.stmts);
        }
        if (stmt->eventBlock)
            collectStringLiterals(ctx, stmt->eventBlock->body);
    }
}
void collectStringLiterals(TLoweringContext& ctx, const TExprPtr& e) {
    if (!e) return;
    if (e->kind == TExprKind::Literal &&
        (e->literalKind == TLiteralKind::String ||
         e->literalKind == TLiteralKind::LongString))
        internString(ctx, e->literalValue);
    collectStringLiterals(ctx, e->object);
    collectStringLiterals(ctx, e->rhs);
    collectStringLiterals(ctx, e->index);
    for (const auto& arg : e->args)
        if (!arg.isHole) collectStringLiterals(ctx, arg.expr);
    for (const auto& elem : e->elements) collectStringLiterals(ctx, elem);
    for (const auto& entry : e->tableEntries)
        collectStringLiterals(ctx, entry.value);
}

} // namespace

// ---------------------------------------------------------------------------
// T-01 / T-02 / T-03 / T-10 entries
// ---------------------------------------------------------------------------

void tLowerClassToStruct(TLoweringContext& ctx, const TClassDecl& cls) {
    lowerClassInternal(ctx, registryNameOf(ctx, cls));
}

void tLowerConstructor(TLoweringContext& ctx, const TClassDecl& cls) {
    lowerConstructorInternal(ctx, registryNameOf(ctx, cls));
}

std::string tLowerGenericMonomorphize(TLoweringContext& ctx,
                                      const TClassDecl& cls,
                                      const std::vector<TTypeRef>& args) {
    // U-03-1/2 (P3 choices): registry name 集合<文本>; defaults fill
    // omitted arguments; instantiation is on demand from type
    // resolution and queued for body lowering.
    std::map<std::string, std::string> subst;
    std::vector<std::string> rendered;
    for (size_t i = 0; i < cls.genericParams.size(); ++i) {
        const TGenericParam& param = cls.genericParams[i];
        std::string concrete;
        if (i < args.size()) {
            concrete = renderTypeName(args[i]);
        } else if (param.hasDefault) {
            concrete = renderTypeName(param.defaultType);
        } else {
            fail(cls.pos, "generic class '" + cls.name +
                              "' instantiated without an argument for '" +
                              param.name + "' and it has no default");
        }
        subst[param.name] = concrete;
        rendered.push_back(concrete);
    }
    std::string registryName = cls.name + "<";
    for (size_t i = 0; i < rendered.size(); ++i) {
        if (i) registryName += ", ";
        registryName += rendered[i];
    }
    registryName += ">";
    if (!ctx.classes.count(registryName)) {
        const bool capture = ctx.registerCapture &&
            !ctx.registerCapture->count(registryName);
        RegMark mark;
        if (capture) mark = regMarkOf(ctx);
        registerClass(ctx, cls, registryName, subst, false);
        ctx.instantiationQueue.push_back(registryName);
        segNoteInstantiation(ctx, registryName);
        if (capture) {
            (*ctx.registerCapture)[registryName] =
                regCapture(ctx, mark, false);
            if (ctx.registerCapturedCount)
                ++*ctx.registerCapturedCount;
        }
    }
    return registryName;
}

void tLowerStringRepresentation(TLoweringContext& ctx,
                                const TProgram& program) {
    // T-10: 文本 = Ty::string() (Ptr + isString); literals interned
    // once as NUL-terminated rodata globals; long text [[...]] is
    // the same representation with its contents verbatim (U-10-2).
    for (const auto& cls : program.classes) {
        for (const auto& ann : cls.annotations)
            for (const auto& arg : ann.args)
                collectStringLiterals(ctx, arg.value);
        for (const auto& member : cls.members) {
            switch (member.kind) {
            case TMemberKind::Field:
                if (member.field.hasInit)
                    collectStringLiterals(ctx, member.field.init);
                break;
            case TMemberKind::Method:
                collectStringLiterals(ctx, member.method.body);
                collectStringLiterals(ctx, member.method.singleExpr);
                for (const auto& param : member.method.params)
                    if (param.hasDefault)
                        collectStringLiterals(ctx, param.defaultExpr);
                break;
            case TMemberKind::Property:
                collectStringLiterals(ctx, member.property.body);
                break;
            case TMemberKind::EventBlock:
                collectStringLiterals(ctx, member.eventBlock.body);
                break;
            default:
                break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Total entry + dump
// ---------------------------------------------------------------------------

// ------------------------------------------------------------------
// Incremental lowering segments: recorder, replay, shape gate.
// See t_lowering.h for the contract. The driver below runs the
// exact step sequence of a full lower; recording captures each
// step's segment, replay moves unchanged segments and re-lowers
// changed steps under a shape gate, falling back (SegFallback)
// to a full lower on any doubt.
// ------------------------------------------------------------------

struct TLowerRecorder {
    TLowerSegment* cur = nullptr;
    std::map<std::string, size_t> classDeltaIndex;
    std::set<std::string> embeddedTouched;
};

namespace {

E cloneSegExpr(const Expr& e) {
    E z(new Expr(e.k));
    z->n = e.n;
    z->name = e.name;
    if (e.a) z->a = cloneSegExpr(*e.a);
    if (e.b) z->b = cloneSegExpr(*e.b);
    z->args.reserve(e.args.size());
    for (const auto& arg : e.args) z->args.push_back(cloneSegExpr(*arg));
    z->sourceName = e.sourceName;
    z->ty = e.ty;
    z->idims = e.idims;
    z->type = e.type;
    z->callSig = e.callSig;
    z->hasCallSig = e.hasCallSig;
    z->suffix = e.suffix;
    z->boolLit = e.boolLit;
    z->isStringValue = e.isStringValue;
    z->enumConst = e.enumConst;
    z->isFloat = e.isFloat;
    z->fv = e.fv;
    z->line = e.line;
    z->col = e.col;
    return z;
}

Stmt cloneSegStmt(const Stmt& s) {
    Stmt z(s.k);
    z.name = s.name;
    z.line = s.line;
    z.col = s.col;
    if (s.expr) z.expr = cloneSegExpr(*s.expr);
    if (s.idx) z.idx = cloneSegExpr(*s.idx);
    z.ty = s.ty;
    z.isPtr = s.isPtr;
    z.isBool = s.isBool;
    z.funcSig = s.funcSig;
    z.isFunc = s.isFunc;
    z.returnFuncSig = s.returnFuncSig;
    z.returnIsFunc = s.returnIsFunc;
    z.isArray = s.isArray;
    z.count = s.count;
    z.dims = s.dims;
    z.isConst = s.isConst;
    z.subs = s.subs;
    z.isArrayInit = s.isArrayInit;
    z.thenBody.reserve(s.thenBody.size());
    for (const auto& b : s.thenBody) z.thenBody.push_back(cloneSegStmt(b));
    z.elseBody.reserve(s.elseBody.size());
    for (const auto& b : s.elseBody) z.elseBody.push_back(cloneSegStmt(b));
    z.forInit.reserve(s.forInit.size());
    for (const auto& b : s.forInit) z.forInit.push_back(cloneSegStmt(b));
    z.forStep.reserve(s.forStep.size());
    for (const auto& b : s.forStep) z.forStep.push_back(cloneSegStmt(b));
    for (const auto& e : s.caseExprs)
        z.caseExprs.push_back(e ? cloneSegExpr(*e) : E());
    for (const auto& body : s.caseBodies) {
        std::vector<Stmt> copy;
        for (const auto& b : body) copy.push_back(cloneSegStmt(b));
        z.caseBodies.push_back(std::move(copy));
    }
    z.hasDefault = s.hasDefault;
    z.label = s.label;
    return z;
}

void segNoteClass(TLoweringContext& ctx, const std::string& name) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    auto it = ctx.classes.find(name);
    if (it == ctx.classes.end()) return;
    TLowerSegment& seg = *ctx.recorder->cur;
    auto dit = ctx.recorder->classDeltaIndex.find(name);
    size_t idx;
    if (dit == ctx.recorder->classDeltaIndex.end()) {
        idx = seg.classDeltas.size();
        ctx.recorder->classDeltaIndex[name] = idx;
        seg.classDeltas.push_back(TLowerSegment::ClassDelta());
        seg.classDeltas.back().name = name;
    } else {
        idx = dit->second;
    }
    TLowerSegment::ClassDelta& d = seg.classDeltas[idx];
    d.bodiesLowered = it->second.bodiesLowered;
    d.structLaidOut = it->second.structLaidOut;
    d.ctorLowered = it->second.ctorLowered;
    d.ctorNeeded = it->second.ctorNeeded;
    d.vtableSid = it->second.vtableSid;
    d.vtableGlobal = it->second.vtableGlobal;
}

void segNoteStructWrite(TLoweringContext& ctx, int sid,
                        const StructDef& def) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    TLowerSegment& seg = *ctx.recorder->cur;
    seg.applyOrder.push_back({'w', seg.structWrites.size()});
    seg.structWrites.push_back({sid, def});
}

void segNoteStructIndex(TLoweringContext& ctx,
                        const std::string& name, int sid) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    TLowerSegment& seg = *ctx.recorder->cur;
    seg.applyOrder.push_back({'x', seg.structIndexAdds.size()});
    seg.structIndexAdds.push_back({name, sid});
}

void segNoteNewClass(TLoweringContext& ctx,
                     const std::string& registryName,
                     const std::string& templateName,
                     const std::map<std::string, std::string>& subst) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    TLowerSegment& seg = *ctx.recorder->cur;
    seg.applyOrder.push_back({'n', seg.newClasses.size()});
    seg.newClasses.push_back({registryName, templateName, subst});
}

void segNoteInstantiation(TLoweringContext& ctx,
                          const std::string& registryName) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    ctx.recorder->cur->instantiationAdds.push_back(registryName);
}

void segNoteArrayLit(TLoweringContext& ctx, const std::string& key,
                     const std::string& symbol) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    ctx.recorder->cur->arrayLitAdds.push_back({key, symbol});
}

void segNoteEmbedded(TLoweringContext& ctx,
                     const TEmbeddedMethod& embedded) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    ctx.recorder->cur->embeddedAdds.push_back(embedded);
}

void segNoteLayout(TLoweringContext& ctx, const std::string& owner,
                   const std::vector<Stmt>& stmts) {
    if (!ctx.recorder || !ctx.recorder->cur) return;
    TLowerSegment& seg = *ctx.recorder->cur;
    for (auto& entry : seg.layoutAdds) {
        if (entry.first == owner) {
            for (const auto& stmt : stmts)
                entry.second.push_back(cloneSegStmt(stmt));
            return;
        }
    }
    std::vector<Stmt> copy;
    for (const auto& stmt : stmts) copy.push_back(cloneSegStmt(stmt));
    seg.layoutAdds.push_back({owner, std::move(copy)});
}

struct SegFallback {
    std::string reason;
};

[[noreturn]] void segFail(const std::string& reason) {
    throw SegFallback{reason};
}

std::array<size_t, 9> segResultSizes(const TLoweringResult& r) {
    return {r.functions.size(), r.globals.size(), r.bindings.size(),
            r.events.size(), r.eventHandlers.size(), r.layouts.size(),
            r.codeLeaves.size(), r.notes.size(),
            r.embeddedInline.size()};
}

std::vector<char> segFlagsOf(const TLoweringContext& ctx) {
    return {static_cast<char>(ctx.allocDeclared),
            static_cast<char>(ctx.concatDeclared),
            static_cast<char>(ctx.orderDeclared),
            static_cast<char>(ctx.eventRegisterDeclared),
            static_cast<char>(ctx.arrayLengthDeclared),
            static_cast<char>(ctx.strLengthDeclared),
            static_cast<char>(ctx.allocArrayDeclared),
            static_cast<char>(ctx.arenaDeclared),
            static_cast<char>(ctx.excPrimitivesDeclared),
            static_cast<char>(ctx.eventRegistryDeclared),
            static_cast<char>(ctx.capturePackDeclared),
            static_cast<char>(ctx.embeddedExternalsDeclared)};
}

void segApplyFlags(TLoweringContext& ctx,
                   const std::vector<char>& flags) {
    if (flags.size() != 12) segFail("segment flags size");
    ctx.allocDeclared = flags[0];
    ctx.concatDeclared = flags[1];
    ctx.orderDeclared = flags[2];
    ctx.eventRegisterDeclared = flags[3];
    ctx.arrayLengthDeclared = flags[4];
    ctx.strLengthDeclared = flags[5];
    ctx.allocArrayDeclared = flags[6];
    ctx.arenaDeclared = flags[7];
    ctx.excPrimitivesDeclared = flags[8];
    ctx.eventRegistryDeclared = flags[9];
    ctx.capturePackDeclared = flags[10];
    ctx.embeddedExternalsDeclared = flags[11];
}

struct SegMark {
    std::array<size_t, 9> sizes{};
    int method = 0, external = 0, codeBlock = 0, stringLiteral = 0;
    int resolved = 0, awaitSync = 0, embeddedNetwork = 0;
    std::vector<std::pair<std::string, int>> embeddedForms;
};

SegMark segMarkOf(const TLoweringContext& ctx) {
    SegMark mark;
    mark.sizes = segResultSizes(ctx.result);
    mark.method = ctx.result.methodCount;
    mark.external = ctx.result.externalCount;
    mark.codeBlock = ctx.result.codeBlockCount;
    mark.stringLiteral = ctx.result.stringLiteralCount;
    mark.resolved = ctx.result.resolvedAnnotationConstants;
    mark.awaitSync = ctx.result.awaitSyncCalls;
    mark.embeddedNetwork = ctx.result.embeddedNetworkInline;
    mark.embeddedForms = ctx.result.embeddedForms;
    return mark;
}

void segFinish(TLoweringContext& ctx, const SegMark& mark,
               TLowerSegment& seg) {
    std::array<size_t, 9> now = segResultSizes(ctx.result);
    seg.sliceBegin = mark.sizes;
    for (size_t i = 0; i < 9; i++) seg.sliceCount[i] = now[i] - mark.sizes[i];
    seg.methodDelta = ctx.result.methodCount - mark.method;
    seg.externalDelta = ctx.result.externalCount - mark.external;
    seg.codeBlockDelta = ctx.result.codeBlockCount - mark.codeBlock;
    seg.stringLiteralDelta =
        ctx.result.stringLiteralCount - mark.stringLiteral;
    seg.resolvedAnnotationDelta =
        ctx.result.resolvedAnnotationConstants - mark.resolved;
    seg.awaitSyncDelta = ctx.result.awaitSyncCalls - mark.awaitSync;
    seg.embeddedNetworkDelta =
        ctx.result.embeddedNetworkInline - mark.embeddedNetwork;
    // embeddedForms counted-map delta, in current map order for
    // forms this step touched (replay merges in the same order a
    // full lower first saw them: forms already present keep
    // their position, new forms append in delta order -- the
    // delta order here is map order, which for new forms is
    // first-seen order).
    std::map<std::string, int> before(mark.embeddedForms.begin(),
                                      mark.embeddedForms.end());
    for (const auto& fc : ctx.result.embeddedForms) {
        int delta = fc.second - before[fc.first];
        if (delta != 0) seg.embeddedFormDeltas.push_back({fc.first, delta});
    }
    seg.nextString = ctx.nextString;
    seg.nextCode = ctx.nextCode;
    seg.nextTemp = ctx.nextTemp;
    seg.nextArrayLit = ctx.nextArrayLit;
    seg.nextEmbeddedPair = ctx.nextEmbeddedPair;
    seg.nextSynthetic = ctx.nextSynthetic;
    seg.flagsAfter = segFlagsOf(ctx);
    seg.globalBaseClassAfter = ctx.globalBaseClass;
    // Embedded-pair delta: final values for touched owners
    // only (see t_lowering.h). ctx.embeddedTouched is set by
    // segRunStep for the duration of the step + this finish.
    if (ctx.embeddedTouched) {
        for (const std::string& owner : *ctx.embeddedTouched) {
            auto open = ctx.embeddedOpenPairs.find(owner);
            if (open != ctx.embeddedOpenPairs.end())
                seg.embeddedOpenPairs[owner] = open->second;
            auto last = ctx.embeddedLastPair.find(owner);
            if (last != ctx.embeddedLastPair.end())
                seg.embeddedLastPair[owner] = last->second;
        }
    }
    seg.currentFileAfter = ctx.currentFile;
}

bool segStructDefEqual(const StructDef& a, const StructDef& b) {
    if (a.name != b.name || a.size != b.size || a.align != b.align ||
        a.fields.size() != b.fields.size())
        return false;
    for (size_t i = 0; i < a.fields.size(); i++) {
        const StructField& x = a.fields[i];
        const StructField& y = b.fields[i];
        auto tyEq = [](Ty p, Ty q) {
            return p.k == q.k && p.sid == q.sid &&
                   p.isString == q.isString && p.ew == q.ew &&
                   p.ekind == q.ekind && p.esid == q.esid;
        };
        auto sigEq = [&](const FuncSig& p, const FuncSig& q) {
            if (!tyEq(p.ret, q.ret) || p.params.size() != q.params.size())
                return false;
            for (size_t j = 0; j < p.params.size(); j++)
                if (!tyEq(p.params[j], q.params[j])) return false;
            return true;
        };
        if (x.name != y.name || !tyEq(x.ty, y.ty) ||
            x.offset != y.offset || x.len != y.len || x.dims != y.dims ||
            x.isString != y.isString || x.isFunc != y.isFunc ||
            !sigEq(x.funcSig, y.funcSig) ||
            x.returnIsFunc != y.returnIsFunc ||
            !sigEq(x.returnFuncSig, y.returnFuncSig) ||
            x.cnOwnerClassId != y.cnOwnerClassId ||
            x.cnSourceFile != y.cnSourceFile ||
            x.cnVisibility != y.cnVisibility)
            return false;
    }
    return true;
}

std::set<std::string> segFnNames(const TLoweringResult& r,
                                 const TLowerSegment& seg) {
    std::set<std::string> names;
    for (size_t i = 0; i < seg.sliceCount[0]; i++)
        names.insert(r.functions[seg.sliceBegin[0] + i].name);
    return names;
}

std::set<std::string> segGlNames(const TLoweringResult& r,
                                 const TLowerSegment& seg) {
    std::set<std::string> names;
    for (size_t i = 0; i < seg.sliceCount[1]; i++)
        names.insert(r.globals[seg.sliceBegin[1] + i].name);
    return names;
}

std::set<std::string> segPrevFnNames(const TLowerSegment& seg) {
    std::set<std::string> names;
    for (const auto& fn : seg.functions) names.insert(fn.name);
    return names;
}

std::set<std::string> segPrevGlNames(const TLowerSegment& seg) {
    std::set<std::string> names;
    for (const auto& g : seg.globals) names.insert(g.name);
    return names;
}

bool segIsStringGlobal(const Global& g) {
    return g.isString &&
           g.name.rfind("__aster_string_", 0) == 0;
}

std::string segStringValue(const Global& g) {
    std::string value(g.rawData.begin(), g.rawData.end());
    if (!value.empty() && value.back() == '\0') value.pop_back();
    return value;
}

// ------------------------------------------------------------------
// Register snapshots: capture the delta a registration scope
// produced, apply it instead of re-registering. See
// t_lowering.h for the contract and the fingerprint gate.
// ------------------------------------------------------------------

void regBuildDeclIndex(TLoweringContext& ctx) {
    if (ctx.declIndexBuilt || !ctx.program) return;
    ctx.declIndexBuilt = true;
    const auto& classes = ctx.program->classes;
    size_t members = 0;
    for (const auto& cls : classes) members += cls.members.size();
    ctx.declIndex.reserve(classes.size() + members * 2);
    for (size_t i = 0; i < classes.size(); ++i) {
        ctx.declIndex[&classes[i]] = {static_cast<int>(i), -1};
        for (size_t j = 0; j < classes[i].members.size(); ++j) {
            const TMember& member = classes[i].members[j];
            std::pair<int, int> at{static_cast<int>(i),
                                   static_cast<int>(j)};
            ctx.declIndex[&member.field] = at;
            ctx.declIndex[&member.method] = at;
            ctx.declIndex[&member.property] = at;
            ctx.declIndex[&member.eventBlock] = at;
        }
    }
}

std::pair<int, int> regDeclAt(TLoweringContext& ctx,
                              const void* decl) {
    if (!decl) return {-1, -1};
    regBuildDeclIndex(ctx);
    auto it = ctx.declIndex.find(decl);
    return it == ctx.declIndex.end() ? std::pair<int, int>{-1, -1}
                                     : it->second;
}

RegMark regMarkOf(const TLoweringContext& ctx) {
    RegMark mark;
    mark.classOrderSize = ctx.classOrder.size();
    mark.instantiationQueueSize = ctx.instantiationQueue.size();
    mark.structSize = g_structs.size();
    mark.embeddedSize = ctx.embeddedMethods.size();
    for (const auto& kv : ctx.globalMembers)
        mark.globalMemberSizes[kv.first] = kv.second.size();
    for (const auto& kv : ctx.pendingEventBlocks)
        mark.pendingSizes[kv.first] = kv.second.size();
    for (const auto& kv : ctx.eventBlockSymbols)
        mark.eventBlockKeys.insert(kv.first);
    mark.resultSizes = segResultSizes(ctx.result);
    mark.method = ctx.result.methodCount;
    mark.external = ctx.result.externalCount;
    mark.codeBlock = ctx.result.codeBlockCount;
    mark.stringLiteral = ctx.result.stringLiteralCount;
    mark.resolved = ctx.result.resolvedAnnotationConstants;
    mark.awaitSync = ctx.result.awaitSyncCalls;
    mark.embeddedNetwork = ctx.result.embeddedNetworkInline;
    mark.nextString = ctx.nextString;
    mark.nextCode = ctx.nextCode;
    mark.nextTemp = ctx.nextTemp;
    mark.nextArrayLit = ctx.nextArrayLit;
    mark.nextEmbeddedPair = ctx.nextEmbeddedPair;
    mark.nextSynthetic = ctx.nextSynthetic;
    return mark;
}

TRegisterClass regCaptureClass(TLoweringContext& ctx,
                               const TClassInfo& info) {
    TRegisterClass out;
    out.name = info.name;
    auto declAt = regDeclAt(ctx, info.decl);
    out.declClass = declAt.first;
    if (info.decl) out.declName = info.decl->name;
    out.baseName = info.baseName;
    out.sid = info.sid;
    out.vtableSid = info.vtableSid;
    out.vtableGlobal = info.vtableGlobal;
    out.isProxy = info.isProxy;
    out.proxyTarget = info.proxyTarget;
    out.valueTypeName = info.valueTypeName;
    out.globalClass = info.globalClass;
    out.noCreate = info.noCreate;
    out.noInherit = info.noInherit;
    out.isGenericTemplate = info.isGenericTemplate;
    out.genericSubst = info.genericSubst;
    for (const auto& kv : info.methods) {
        std::vector<TRegisterMethod> methods;
        for (const TMethodInfo& m : kv.second) {
            TRegisterMethod rm;
            rm.codeMember = m.codeMember;
            rm.name = m.name;
            rm.line = m.pos.line;
            rm.column = m.pos.column;
            rm.owner = m.owner;
            rm.symbol = m.symbol;
            rm.isStatic = m.isStatic;
            rm.isOperator = m.isOperator;
            rm.isVirtual = m.isVirtual;
            rm.hidden = m.hidden;
            rm.async = m.async;
            rm.op = m.op;
            rm.returnTypeName = m.returnTypeName;
            rm.paramTypeNames = m.paramTypeNames;
            auto at = regDeclAt(ctx, m.decl);
            rm.declClass = at.first;
            rm.declMember = at.second;
            methods.push_back(std::move(rm));
        }
        out.methods.push_back({kv.first, std::move(methods)});
    }
    for (const auto& kv : info.fields) {
        const TFieldInfo& f = kv.second;
        TRegisterField rf;
        rf.codeMember = f.codeMember;
        rf.line = f.pos.line;
        rf.column = f.pos.column;
        rf.owner = f.owner;
        rf.isStatic = f.isStatic;
        rf.isConst = f.isConst;
        rf.hidden = f.hidden;
        rf.typeName = f.typeName;
        rf.globalName = f.globalName;
        auto at = regDeclAt(ctx, f.decl);
        rf.declClass = at.first;
        rf.declMember = at.second;
        out.fields.push_back({kv.first, std::move(rf)});
    }
    for (const auto& kv : info.props) {
        const TPropInfo& p = kv.second;
        TRegisterProp rp;
        rp.owner = p.owner;
        rp.name = p.name;
        rp.isRead = p.isRead;
        rp.symbol = p.symbol;
        rp.typeName = p.typeName;
        auto at = regDeclAt(ctx, p.decl);
        rp.declClass = at.first;
        rp.declMember = at.second;
        auto mat = regDeclAt(ctx, p.methodDecl);
        rp.methodDeclClass = mat.first;
        rp.methodDeclMember = mat.second;
        out.props.push_back({kv.first, std::move(rp)});
    }
    for (const auto& kv : info.events)
        out.events.push_back(kv);
    for (const auto& handler : info.eventHandlers)
        out.eventHandlers.push_back(
            {handler.target, handler.event, handler.symbol});
    out.structLaidOut = info.structLaidOut;
    out.bodiesLowered = info.bodiesLowered;
    out.ctorLowered = info.ctorLowered;
    out.ctorNeeded = info.ctorNeeded;
    return out;
}

// Function/Global are move-only; the prelude prefix clone
// mirrors every field (externals with empty bodies in
// practice, cloned in full so capture stays exact).
Function regCloneFunction(const Function& fn) {
    Function out;
    out.name = fn.name;
    out.sourceName = fn.sourceName;
    out.params = fn.params;
    out.statics = fn.statics;
    out.paramPtr = fn.paramPtr;
    out.paramBool = fn.paramBool;
    out.paramTypes = fn.paramTypes;
    out.paramDims = fn.paramDims;
    out.paramFuncSig = fn.paramFuncSig;
    out.paramIsFunc = fn.paramIsFunc;
    out.paramReturnFuncSig = fn.paramReturnFuncSig;
    out.paramReturnIsFunc = fn.paramReturnIsFunc;
    out.retType = fn.retType;
    for (const auto& stmt : fn.body)
        out.body.push_back(cloneSegStmt(stmt));
    out.external = fn.external;
    out.returnPtr = fn.returnPtr;
    out.returnBool = fn.returnBool;
    out.returnFuncSig = fn.returnFuncSig;
    out.returnIsFunc = fn.returnIsFunc;
    out.returnReturnFuncSig = fn.returnReturnFuncSig;
    out.returnReturnIsFunc = fn.returnReturnIsFunc;
    out.line = fn.line;
    out.col = fn.col;
    out.sourceFile = fn.sourceFile;
    out.fromInclude = fn.fromInclude;
    return out;
}
Global regCloneGlobal(const Global& g) {
    Global out;
    out.name = g.name;
    out.sourceName = g.sourceName;
    out.external = g.external;
    out.init = g.init;
    out.wideInit = g.wideInit;
    out.ty = g.ty;
    out.isArray = g.isArray;
    out.count = g.count;
    out.align = g.align;
    out.runtimeInit = g.runtimeInit;
    if (g.initExpr) out.initExpr = cloneSegExpr(*g.initExpr);
    out.isString = g.isString;
    out.isBool = g.isBool;
    out.funcSig = g.funcSig;
    out.isFunc = g.isFunc;
    out.returnFuncSig = g.returnFuncSig;
    out.returnIsFunc = g.returnIsFunc;
    for (const auto& stmt : g.runtimeInitStatements)
        out.runtimeInitStatements.push_back(cloneSegStmt(stmt));
    out.tls = g.tls;
    out.isConst = g.isConst;
    out.readOnlyData = g.readOnlyData;
    out.rawData = g.rawData;
    out.dataRelocs = g.dataRelocs;
    out.dims = g.dims;
    out.fromEmbed = g.fromEmbed;
    out.fromInclude = g.fromInclude;
    return out;
}

TRegisterSnapshot regCapture(TLoweringContext& ctx,
                             const RegMark& mark, bool prelude) {
    TRegisterSnapshot snap;
    snap.valid = true;
    snap.strictUnresolved = ctx.options.strictUnresolved;
    snap.linuxTaskRuntime = ctx.options.linuxTaskRuntime;
    snap.linuxDlImport = ctx.options.linuxDlImport;
    for (size_t i = mark.classOrderSize; i < ctx.classOrder.size();
         ++i)
        snap.classOrderAdds.push_back(ctx.classOrder[i]);
    std::vector<std::string> sorted = snap.classOrderAdds;
    std::sort(sorted.begin(), sorted.end());
    for (const std::string& name : sorted) {
        auto it = ctx.classes.find(name);
        if (it != ctx.classes.end())
            snap.classes.push_back(regCaptureClass(ctx, it->second));
    }
    for (size_t i = mark.instantiationQueueSize;
         i < ctx.instantiationQueue.size(); ++i)
        snap.instantiationQueueAdds.push_back(
            ctx.instantiationQueue[i]);
    for (size_t sid = mark.structSize; sid < g_structs.size();
         ++sid)
        snap.structAppends.push_back(
            {static_cast<int>(sid), g_structs[sid]});
    // Registration only adds index entries for the placeholder
    // structs it appended; collect exactly those.
    for (const auto& kv : g_structIndex)
        if (kv.second >= static_cast<int>(mark.structSize) &&
            kv.second < static_cast<int>(g_structs.size()))
            snap.structIndexAdds.push_back(kv);
    std::sort(snap.structIndexAdds.begin(),
              snap.structIndexAdds.end());
    for (const auto& kv : ctx.globalMembers) {
        size_t before = 0;
        auto it = mark.globalMemberSizes.find(kv.first);
        if (it != mark.globalMemberSizes.end()) before = it->second;
        if (kv.second.size() > before)
            snap.globalMemberAdds.push_back(
                {kv.first,
                 std::vector<std::string>(
                     kv.second.begin() +
                         static_cast<std::ptrdiff_t>(before),
                     kv.second.end())});
    }
    for (const auto& kv : ctx.pendingEventBlocks) {
        size_t before = 0;
        auto it = mark.pendingSizes.find(kv.first);
        if (it != mark.pendingSizes.end()) before = it->second;
        if (kv.second.size() <= before) continue;
        std::vector<std::pair<int, int>> adds;
        for (size_t i = before; i < kv.second.size(); ++i)
            adds.push_back(regDeclAt(ctx, kv.second[i]));
        snap.pendingEventBlockAdds.push_back({kv.first, adds});
    }
    for (const auto& kv : ctx.eventBlockSymbols)
        if (!mark.eventBlockKeys.count(kv.first))
            snap.eventBlockSymbols.push_back(
                {regDeclAt(ctx, kv.first), kv.second});
    const TLoweringResult& r = ctx.result;
    for (size_t i = mark.resultSizes[0]; i < r.functions.size();
         ++i)
        snap.functionNameAdds.push_back(r.functions[i].name);
    for (size_t i = mark.resultSizes[1]; i < r.globals.size(); ++i)
        snap.globalNameAdds.push_back(r.globals[i].name);
    for (size_t i = mark.resultSizes[7]; i < r.notes.size(); ++i)
        snap.noteAdds.push_back(r.notes[i]);
    for (size_t i = mark.embeddedSize;
         i < ctx.embeddedMethods.size(); ++i)
        snap.embeddedAdds.push_back(ctx.embeddedMethods[i]);
    for (const std::string& name : snap.classOrderAdds) {
        auto open = ctx.embeddedOpenPairs.find(name);
        if (open != ctx.embeddedOpenPairs.end())
            snap.embeddedOpenPairs[name] = open->second;
        auto last = ctx.embeddedLastPair.find(name);
        if (last != ctx.embeddedLastPair.end())
            snap.embeddedLastPair[name] = last->second;
    }
    snap.methodDelta = r.methodCount - mark.method;
    snap.externalDelta = r.externalCount - mark.external;
    snap.codeBlockDelta = r.codeBlockCount - mark.codeBlock;
    snap.stringLiteralDelta =
        r.stringLiteralCount - mark.stringLiteral;
    snap.resolvedAnnotationDelta =
        r.resolvedAnnotationConstants - mark.resolved;
    snap.awaitSyncDelta = r.awaitSyncCalls - mark.awaitSync;
    snap.embeddedNetworkDelta =
        r.embeddedNetworkInline - mark.embeddedNetwork;
    snap.nextStringDelta = ctx.nextString - mark.nextString;
    snap.nextCodeDelta = ctx.nextCode - mark.nextCode;
    snap.nextTempDelta = ctx.nextTemp - mark.nextTemp;
    snap.nextArrayLitDelta = ctx.nextArrayLit - mark.nextArrayLit;
    snap.nextEmbeddedPairDelta =
        ctx.nextEmbeddedPair - mark.nextEmbeddedPair;
    snap.nextSyntheticDelta =
        ctx.nextSynthetic - mark.nextSynthetic;
    snap.globalBaseClassAfter = ctx.globalBaseClass;
    snap.currentFileAfter = ctx.currentFile;
    if (prelude) {
        for (const auto& fn : r.functions)
            snap.functions.push_back(regCloneFunction(fn));
        for (const auto& g : r.globals)
            snap.globals.push_back(regCloneGlobal(g));
        snap.bindings.assign(r.bindings.begin(), r.bindings.end());
        snap.events.assign(r.events.begin(), r.events.end());
        snap.eventHandlers.assign(r.eventHandlers.begin(),
                                  r.eventHandlers.end());
        snap.layouts.assign(r.layouts.begin(), r.layouts.end());
        snap.codeLeaves.assign(r.codeLeaves.begin(),
                               r.codeLeaves.end());
        snap.notes.assign(r.notes.begin(), r.notes.end());
        snap.embeddedInline.assign(r.embeddedInline.begin(),
                                   r.embeddedInline.end());
        snap.embeddedForms = r.embeddedForms;
        snap.programClassNames.assign(ctx.programClassNames.begin(),
                                      ctx.programClassNames.end());
        snap.constValues = ctx.constValues;
    }
    return snap;
}

const TMember& regMemberAt(const TLoweringContext& ctx, int cls,
                           int member, const char* what) {
    if (!ctx.program || cls < 0 ||
        static_cast<size_t>(cls) >= ctx.program->classes.size() ||
        member < 0 ||
        static_cast<size_t>(member) >=
            ctx.program->classes[static_cast<size_t>(cls)]
                .members.size())
        segFail(std::string("register snapshot ") + what +
                " decl index out of range");
    return ctx.program->classes[static_cast<size_t>(cls)]
        .members[static_cast<size_t>(member)];
}

// Apply a captured snapshot. `prelude` applies the result
// prefix and program state; an instantiation apply mirrors
// segApply's register-then-truncate exactly (registry state,
// pools and counter advances, no result slices, no queue --
// the segment's instantiationAdds carries the queue append).
// Any shape doubt is a SegFallback: the caller re-runs a full
// recording lower, so a snapshot never changes the result.
void regApply(TLoweringContext& ctx, TRegisterSnapshot&& snap,
              bool prelude) {
    if (!snap.valid) segFail("register snapshot invalid");
    if (snap.strictUnresolved != ctx.options.strictUnresolved ||
        snap.linuxTaskRuntime != ctx.options.linuxTaskRuntime ||
        snap.linuxDlImport != ctx.options.linuxDlImport)
        segFail("register snapshot options mismatch");
    if (!ctx.program) segFail("register snapshot without program");
    for (auto& rc : snap.classes) {
        if (rc.declClass < 0 ||
            static_cast<size_t>(rc.declClass) >=
                ctx.program->classes.size() ||
            ctx.program->classes[static_cast<size_t>(rc.declClass)]
                    .name != rc.declName)
            segFail("register snapshot class decl mismatch: " +
                    rc.name);
        if (ctx.classes.count(rc.name))
            segFail("register snapshot class already registered: " +
                    rc.name);
        TClassInfo info;
        info.name = std::move(rc.name);
        info.decl =
            &ctx.program->classes[static_cast<size_t>(rc.declClass)];
        info.baseName = std::move(rc.baseName);
        info.sid = rc.sid;
        info.vtableSid = rc.vtableSid;
        info.vtableGlobal = std::move(rc.vtableGlobal);
        info.isProxy = rc.isProxy;
        info.proxyTarget = std::move(rc.proxyTarget);
        info.valueTypeName = std::move(rc.valueTypeName);
        info.globalClass = rc.globalClass;
        info.noCreate = rc.noCreate;
        info.noInherit = rc.noInherit;
        info.isGenericTemplate = rc.isGenericTemplate;
        info.genericSubst = std::move(rc.genericSubst);
        for (auto& kv : rc.methods) {
            std::vector<TMethodInfo> methods;
            methods.reserve(kv.second.size());
            for (auto& rm : kv.second) {
                TMethodInfo m;
                m.codeMember = rm.codeMember;
                m.name = std::move(rm.name);
                m.pos = {rm.line, rm.column};
                m.owner = std::move(rm.owner);
                m.symbol = std::move(rm.symbol);
                m.isStatic = rm.isStatic;
                m.isOperator = rm.isOperator;
                m.isVirtual = rm.isVirtual;
                m.hidden = rm.hidden;
                m.async = rm.async;
                m.op = std::move(rm.op);
                m.returnTypeName = std::move(rm.returnTypeName);
                m.paramTypeNames = std::move(rm.paramTypeNames);
                if (rm.declClass >= 0) {
                    const TMember& member = regMemberAt(
                        ctx, rm.declClass, rm.declMember, "method");
                    if (member.kind != TMemberKind::Method ||
                        member.method.name != kv.first)
                        segFail("register snapshot method decl "
                                "mismatch: " +
                                kv.first);
                    m.decl = &member.method;
                }
                methods.push_back(std::move(m));
            }
            info.methods.emplace_hint(info.methods.end(),
                                      std::move(kv.first),
                                      std::move(methods));
        }
        for (auto& kv : rc.fields) {
            TRegisterField& rf = kv.second;
            TFieldInfo f;
            f.codeMember = rf.codeMember;
            f.pos = {rf.line, rf.column};
            f.owner = std::move(rf.owner);
            f.isStatic = rf.isStatic;
            f.isConst = rf.isConst;
            f.hidden = rf.hidden;
            f.typeName = std::move(rf.typeName);
            f.globalName = std::move(rf.globalName);
            if (rf.declClass >= 0) {
                const TMember& member = regMemberAt(
                    ctx, rf.declClass, rf.declMember, "field");
                if (member.kind != TMemberKind::Field ||
                    member.field.name != kv.first)
                    segFail("register snapshot field decl "
                            "mismatch: " +
                            kv.first);
                f.decl = &member.field;
            }
            info.fields.emplace_hint(info.fields.end(),
                                     std::move(kv.first),
                                     std::move(f));
        }
        for (auto& kv : rc.props) {
            TRegisterProp& rp = kv.second;
            TPropInfo p;
            p.owner = std::move(rp.owner);
            p.name = std::move(rp.name);
            p.isRead = rp.isRead;
            p.symbol = std::move(rp.symbol);
            p.typeName = std::move(rp.typeName);
            if (rp.declClass >= 0) {
                const TMember& member = regMemberAt(
                    ctx, rp.declClass, rp.declMember, "property");
                if (member.kind != TMemberKind::Property)
                    segFail("register snapshot property decl "
                            "mismatch: " +
                            kv.first);
                p.decl = &member.property;
            }
            if (rp.methodDeclClass >= 0) {
                const TMember& member = regMemberAt(
                    ctx, rp.methodDeclClass, rp.methodDeclMember,
                    "property method");
                if (member.kind != TMemberKind::Method)
                    segFail("register snapshot property method "
                            "decl mismatch: " +
                            kv.first);
                p.methodDecl = &member.method;
            }
            info.props.emplace_hint(info.props.end(),
                                    std::move(kv.first),
                                    std::move(p));
        }
        for (auto& kv : rc.events)
            info.events.emplace_hint(info.events.end(),
                                     std::move(kv.first),
                                     std::move(kv.second));
        for (auto& handler : rc.eventHandlers)
            info.eventHandlers.push_back({std::move(handler.target),
                                          std::move(handler.event),
                                          std::move(handler.symbol)});
        info.structLaidOut = rc.structLaidOut;
        info.bodiesLowered = rc.bodiesLowered;
        info.ctorLowered = rc.ctorLowered;
        info.ctorNeeded = rc.ctorNeeded;
        std::string key = info.name;
        ctx.classes.emplace_hint(ctx.classes.end(), std::move(key),
                                 std::move(info));
    }
    for (auto& name : snap.classOrderAdds)
        ctx.classOrder.push_back(std::move(name));
    if (prelude)
        for (auto& name : snap.instantiationQueueAdds)
            ctx.instantiationQueue.push_back(std::move(name));
    for (auto& append : snap.structAppends) {
        if (append.first != static_cast<int>(g_structs.size()))
            segFail("register snapshot struct sid mismatch");
        g_structs.push_back(std::move(append.second));
    }
    for (auto& add : snap.structIndexAdds)
        g_structIndex[add.first] = add.second;
    for (auto& add : snap.globalMemberAdds) {
        auto& slot = ctx.globalMembers[add.first];
        for (auto& owner : add.second)
            slot.push_back(std::move(owner));
    }
    for (auto& add : snap.pendingEventBlockAdds) {
        auto& slot = ctx.pendingEventBlocks[add.first];
        for (auto& at : add.second) {
            const TMember& member =
                regMemberAt(ctx, at.first, at.second, "event block");
            if (member.kind != TMemberKind::EventBlock)
                segFail("register snapshot event block mismatch");
            slot.push_back(&member.eventBlock);
        }
    }
    for (auto& add : snap.eventBlockSymbols) {
        const TMember& member = regMemberAt(
            ctx, add.first.first, add.first.second, "event block");
        if (member.kind != TMemberKind::EventBlock)
            segFail("register snapshot event block mismatch");
        ctx.eventBlockSymbols[&member.eventBlock] =
            std::move(add.second);
    }
    ctx.functionNames.reserve(ctx.functionNames.size() +
                              snap.functionNameAdds.size() * 2);
    for (auto& name : snap.functionNameAdds)
        ctx.functionNames.insert(std::move(name));
    for (auto& name : snap.globalNameAdds)
        ctx.globalNames.insert(std::move(name));
    ctx.notesSeen.reserve(ctx.notesSeen.size() +
                          snap.noteAdds.size() * 2);
    for (auto& note : snap.noteAdds)
        ctx.notesSeen.insert(std::move(note));
    if (prelude)
        for (auto& embedded : snap.embeddedAdds)
            ctx.embeddedMethods.push_back(std::move(embedded));
    for (auto& kv : snap.embeddedOpenPairs)
        ctx.embeddedOpenPairs[kv.first] = std::move(kv.second);
    for (auto& kv : snap.embeddedLastPair)
        ctx.embeddedLastPair[kv.first] = std::move(kv.second);
    TLoweringResult& r = ctx.result;
    r.methodCount += snap.methodDelta;
    r.externalCount += snap.externalDelta;
    r.codeBlockCount += snap.codeBlockDelta;
    r.stringLiteralCount += snap.stringLiteralDelta;
    r.resolvedAnnotationConstants += snap.resolvedAnnotationDelta;
    r.awaitSyncCalls += snap.awaitSyncDelta;
    r.embeddedNetworkInline += snap.embeddedNetworkDelta;
    ctx.nextString += snap.nextStringDelta;
    ctx.nextCode += snap.nextCodeDelta;
    ctx.nextTemp += snap.nextTempDelta;
    ctx.nextArrayLit += snap.nextArrayLitDelta;
    ctx.nextEmbeddedPair += snap.nextEmbeddedPairDelta;
    ctx.nextSynthetic += snap.nextSyntheticDelta;
    ctx.globalBaseClass = std::move(snap.globalBaseClassAfter);
    ctx.currentFile = std::move(snap.currentFileAfter);
    if (prelude) {
        r.functions = std::move(snap.functions);
        r.globals = std::move(snap.globals);
        r.bindings = std::move(snap.bindings);
        r.events = std::move(snap.events);
        r.eventHandlers = std::move(snap.eventHandlers);
        r.layouts = std::move(snap.layouts);
        r.codeLeaves = std::move(snap.codeLeaves);
        r.notes = std::move(snap.notes);
        r.embeddedInline = std::move(snap.embeddedInline);
        r.embeddedForms = std::move(snap.embeddedForms);
        for (const auto& g : r.globals)
            if (segIsStringGlobal(g))
                ctx.stringGlobals.set(segStringValue(g), g.name);
        for (auto& name : snap.programClassNames)
            ctx.programClassNames.insert(std::move(name));
        ctx.constValues = std::move(snap.constValues);
    }
}

// Shape gate for a re-lowered step against its recorded segment.
// `later` holds the not-yet-consumed previous segments, for the
// string-value collision scan. Any mismatch is a fallback.
void segShapeCheck(const TLoweringContext& ctx,
                   const TLowerSegment& fresh,
                   const TLowerSegment& prev,
                   const std::vector<TLowerSegment>& prevSteps,
                   size_t prevIdx) {
    const TLoweringResult& r = ctx.result;
    auto bad = [&](const char* what) {
        segFail(std::string("step ") + fresh.step + " shape: " + what);
    };
    if (fresh.nextString != prev.nextString ||
        fresh.nextCode != prev.nextCode ||
        fresh.nextTemp != prev.nextTemp ||
        fresh.nextArrayLit != prev.nextArrayLit ||
        fresh.nextEmbeddedPair != prev.nextEmbeddedPair ||
        fresh.nextSynthetic != prev.nextSynthetic)
        bad("counters");
    if (fresh.flagsAfter != prev.flagsAfter) bad("flags");
    if (fresh.globalBaseClassAfter != prev.globalBaseClassAfter)
        bad("global base class");
    if (segFnNames(r, fresh) != segPrevFnNames(prev))
        bad("function name set");
    if (segGlNames(r, fresh) != segPrevGlNames(prev))
        bad("global name set");
    // Notes: exact slice (dedup against later steps depends on it).
    if (fresh.sliceCount[7] != prev.notes.size()) bad("notes");
    for (size_t i = 0; i < prev.notes.size(); i++)
        if (r.notes[fresh.sliceBegin[7] + i] != prev.notes[i])
            bad("notes");
    // Event signatures/handlers: exact (tail + bootstrap read them).
    if (fresh.sliceCount[3] != prev.events.size() ||
        fresh.sliceCount[4] != prev.eventHandlers.size())
        bad("events");
    for (size_t i = 0; i < prev.events.size(); i++) {
        const TEventSignature& a = r.events[fresh.sliceBegin[3] + i];
        const TEventSignature& b = prev.events[i];
        if (a.ownerClass != b.ownerClass || a.name != b.name ||
            a.paramTypeNames != b.paramTypeNames ||
            a.returnTypeName != b.returnTypeName)
            bad("events");
    }
    for (size_t i = 0; i < prev.eventHandlers.size(); i++) {
        const TEventHandlerRecord& a =
            r.eventHandlers[fresh.sliceBegin[4] + i];
        const TEventHandlerRecord& b = prev.eventHandlers[i];
        if (a.ownerClass != b.ownerClass || a.name != b.name ||
            a.symbol != b.symbol)
            bad("event handlers");
    }
    if (fresh.arrayLitAdds != prev.arrayLitAdds) bad("array literals");
    if (fresh.instantiationAdds != prev.instantiationAdds)
        bad("instantiations");
    if (fresh.newClasses.size() != prev.newClasses.size())
        bad("new classes");
    for (size_t i = 0; i < prev.newClasses.size(); i++)
        if (fresh.newClasses[i].registryName !=
                prev.newClasses[i].registryName ||
            fresh.newClasses[i].templateName !=
                prev.newClasses[i].templateName ||
            fresh.newClasses[i].subst != prev.newClasses[i].subst)
            bad("new classes");
    if (fresh.structWrites.size() != prev.structWrites.size() ||
        fresh.structIndexAdds != prev.structIndexAdds ||
        fresh.applyOrder != prev.applyOrder)
        bad("struct writes");
    for (size_t i = 0; i < prev.structWrites.size(); i++)
        if (fresh.structWrites[i].first != prev.structWrites[i].first ||
            !segStructDefEqual(fresh.structWrites[i].second,
                               prev.structWrites[i].second))
            bad("struct writes");
    if (fresh.classDeltas.size() != prev.classDeltas.size())
        bad("class deltas");
    for (size_t i = 0; i < prev.classDeltas.size(); i++) {
        const TLowerSegment::ClassDelta& a = fresh.classDeltas[i];
        const TLowerSegment::ClassDelta& b = prev.classDeltas[i];
        if (a.name != b.name || a.bodiesLowered != b.bodiesLowered ||
            a.structLaidOut != b.structLaidOut ||
            a.ctorLowered != b.ctorLowered ||
            a.ctorNeeded != b.ctorNeeded ||
            a.vtableSid != b.vtableSid ||
            a.vtableGlobal != b.vtableGlobal)
            bad("class deltas");
    }
    if (fresh.embeddedAdds.size() != prev.embeddedAdds.size())
        bad("embedded registrations");
    for (size_t i = 0; i < prev.embeddedAdds.size(); i++) {
        const TEmbeddedMethod& a = fresh.embeddedAdds[i];
        const TEmbeddedMethod& b = prev.embeddedAdds[i];
        if (a.owner != b.owner || a.name != b.name ||
            a.form != b.form || a.role != b.role ||
            a.context != b.context || a.bodyText != b.bodyText ||
            a.params != b.params || a.varRefs != b.varRefs ||
            a.returnTypeName != b.returnTypeName ||
            a.isStatic != b.isStatic || a.inlineOnly != b.inlineOnly ||
            a.line != b.line)
            bad("embedded registrations");
    }
    if (fresh.embeddedOpenPairs != prev.embeddedOpenPairs ||
        fresh.embeddedLastPair != prev.embeddedLastPair)
        bad("embedded pairs");
    if (fresh.layoutAdds.size() != prev.layoutAdds.size())
        bad("layout owners");
    for (size_t i = 0; i < prev.layoutAdds.size(); i++)
        if (fresh.layoutAdds[i].first != prev.layoutAdds[i].first)
            bad("layout owners");
    // String values: symbols are already pinned by the global
    // name set; a changed value must not collide with a string a
    // later segment interned under a different symbol (a full
    // lower would have reused this step's symbol there).
    std::set<std::string> freshValues;
    for (size_t i = 0; i < fresh.sliceCount[1]; i++) {
        const Global& g = r.globals[fresh.sliceBegin[1] + i];
        if (segIsStringGlobal(g)) freshValues.insert(segStringValue(g));
    }
    if (!freshValues.empty()) {
        for (size_t s = prevIdx + 1; s < prevSteps.size(); s++)
            for (const auto& g : prevSteps[s].globals)
                if (segIsStringGlobal(g) &&
                    freshValues.count(segStringValue(g))) {
                    // Collision only matters when the later
                    // segment's symbol is not this step's symbol
                    // for the same value.
                    bool sameSymbol = false;
                    for (size_t i = 0; i < fresh.sliceCount[1]; i++) {
                        const Global& fg =
                            r.globals[fresh.sliceBegin[1] + i];
                        if (segIsStringGlobal(fg) &&
                            segStringValue(fg) == segStringValue(g) &&
                            fg.name == g.name)
                            sameSymbol = true;
                    }
                    if (!sameSymbol) bad("string value collision");
                }
    }
}

struct SegDriver {
    bool recording = false;
    bool replay = false;
    const std::set<std::string>* changed = nullptr;
    TLowerSegmentSet* outSet = nullptr;
    std::vector<TLowerSegment>* prevSteps = nullptr;
    // Register snapshots supplied for replay (prelude +
    // per-instantiation), consumed as they apply.
    TRegisterSnapshot* prevRegisterSnapshot = nullptr;
    std::map<std::string, TRegisterSnapshot>*
        prevInstantiationSnapshots = nullptr;
    int instantiationCaptured = 0;
    size_t prevIdx = 0;
    TLowerIncrementalStats* stats = nullptr;
    TLowerRecorder recorder;
    std::unordered_map<std::string, const TClassDecl*>
        declByName;
    // segApply's per-segment/per-op chrono calls only run
    // when the timing report will print (2026-12-19 energy2).
    bool timing = std::getenv("ASTER_SEG_TIMING") != nullptr;
    double applyPoolsMs = 0, applyMovesMs = 0;
    double applyRegisterMs = 0, applyRestMs = 0;
    double applyNewClassMs = 0, applyStructMs = 0;
    double applyDeltaMs = 0, applyEmbeddedMs = 0;

    bool classChanged(const std::string& name) const {
        if (!changed) return false;
        if (changed->count(name)) return true;
        size_t lt = name.find('<');
        if (lt != std::string::npos)
            return changed->count(name.substr(0, lt)) > 0;
        return false;
    }
    bool stepAffected(const TLowerSegment& prev) const {
        // Hot replay: nothing changed, skip the set probes
        // over every owner/delta/new-class (2026-12-19 energy2).
        if (!changed || changed->empty()) return false;
        if (classChanged(prev.owner)) return true;
        for (const auto& d : prev.classDeltas)
            if (classChanged(d.name)) return true;
        for (const auto& nc : prev.newClasses)
            if (classChanged(nc.templateName)) return true;
        return false;
    }
};

template <typename T>
void segAppendMoved(std::vector<T>& dst, std::vector<T>& src) {
    dst.insert(dst.end(), std::make_move_iterator(src.begin()),
               std::make_move_iterator(src.end()));
    src.clear();
}

void segApply(TLoweringContext& ctx, SegDriver& driver,
              TLowerSegment& seg) {
    TLoweringResult& r = ctx.result;
    using SegClock = std::chrono::steady_clock;
    auto segNow = [&] {
        return driver.timing ? SegClock::now()
                             : SegClock::time_point{};
    };
    auto applyT0 = segNow();
    std::array<size_t, 9> begin = segResultSizes(r);
    // Name/string pools first (read slices before moving them).
    for (const auto& fn : seg.functions)
        ctx.functionNames.insert(fn.name);
    for (const auto& g : seg.globals) {
        ctx.globalNames.insert(g.name);
        if (segIsStringGlobal(g))
            ctx.stringGlobals.set(segStringValue(g), g.name);
    }
    for (const auto& note : seg.notes) ctx.notesSeen.insert(note);
    auto applyT1 = segNow();
    driver.applyPoolsMs += std::chrono::duration<double,
        std::milli>(applyT1 - applyT0).count();
    segAppendMoved(r.functions, seg.functions);
    segAppendMoved(r.globals, seg.globals);
    segAppendMoved(r.bindings, seg.bindings);
    segAppendMoved(r.events, seg.events);
    segAppendMoved(r.eventHandlers, seg.eventHandlers);
    segAppendMoved(r.layouts, seg.layouts);
    segAppendMoved(r.codeLeaves, seg.codeLeaves);
    segAppendMoved(r.notes, seg.notes);
    segAppendMoved(r.embeddedInline, seg.embeddedInline);
    auto applyT2 = segNow();
    driver.applyMovesMs += std::chrono::duration<double,
        std::milli>(applyT2 - applyT1).count();
    r.methodCount += seg.methodDelta;
    r.externalCount += seg.externalDelta;
    r.codeBlockCount += seg.codeBlockDelta;
    r.stringLiteralCount += seg.stringLiteralDelta;
    r.resolvedAnnotationConstants += seg.resolvedAnnotationDelta;
    r.awaitSyncCalls += seg.awaitSyncDelta;
    r.embeddedNetworkInline += seg.embeddedNetworkDelta;
    for (const auto& fc : seg.embeddedFormDeltas) {
        bool seen = false;
        for (auto& existing : r.embeddedForms)
            if (existing.first == fc.first) {
                existing.second += fc.second;
                seen = true;
            }
        if (!seen) r.embeddedForms.push_back(fc);
    }
    ctx.nextString = seg.nextString;
    ctx.nextCode = seg.nextCode;
    ctx.nextTemp = seg.nextTemp;
    ctx.nextArrayLit = seg.nextArrayLit;
    ctx.nextEmbeddedPair = seg.nextEmbeddedPair;
    ctx.nextSynthetic = seg.nextSynthetic;
    segApplyFlags(ctx, seg.flagsAfter);
    ctx.globalBaseClass = seg.globalBaseClassAfter;
    for (const auto& add : seg.arrayLitAdds)
        ctx.arrayLitFns[add.first] = add.second;
    for (auto& embedded : seg.embeddedAdds)
        ctx.embeddedMethods.push_back(std::move(embedded));
    seg.embeddedAdds.clear();
    for (auto& entry : seg.layoutAdds) {
        auto& slot = ctx.layoutStmts[entry.first];
        for (auto& stmt : entry.second)
            slot.push_back(std::move(stmt));
    }
    seg.layoutAdds.clear();
    auto applyT3 = segNow();
    driver.applyRestMs += std::chrono::duration<double,
        std::milli>(applyT3 - applyT2).count();
    // Registrations and struct writes in recording order.
    for (const auto& op : seg.applyOrder) {
        auto opT0 = segNow();
        if (op.first == 'n') {
            if (op.second >= seg.newClasses.size())
                segFail("segment new-class index");
            const TLowerSegment::NewClass& nc =
                seg.newClasses[op.second];
            // Register snapshot: apply the captured registration
            // delta instead of re-registering. Already-registered
            // (an earlier re-lowered step materialised it, or a
            // recursive snapshot carried it) mirrors
            // registerClass's early return.
            if (ctx.classes.count(nc.registryName)) {
                driver.applyNewClassMs +=
                    std::chrono::duration<double, std::milli>(
                        segNow() - opT0)
                        .count();
                continue;
            }
            if (driver.prevInstantiationSnapshots) {
                auto snapIt = driver.prevInstantiationSnapshots
                                  ->find(nc.registryName);
                if (snapIt !=
                    driver.prevInstantiationSnapshots->end()) {
                    TRegisterSnapshot snap =
                        std::move(snapIt->second);
                    driver.prevInstantiationSnapshots->erase(
                        snapIt);
                    regApply(ctx, std::move(snap), false);
                    if (driver.stats)
                        ++driver.stats
                              ->instantiationSnapshotsApplied;
                    driver.applyNewClassMs +=
                        std::chrono::duration<double, std::milli>(
                            segNow() -
                            opT0)
                            .count();
                    continue;
                }
            }
            if (driver.declByName.empty())
                for (const auto& cls : ctx.program->classes)
                    driver.declByName[cls.name] = &cls;
            auto declIt = driver.declByName.find(
                nc.templateName);
            const TClassDecl* decl =
                declIt == driver.declByName.end()
                    ? nullptr : declIt->second;
            if (!decl) segFail("segment template missing: " +
                               nc.templateName);
            // Registration re-emits bindings/notes/embedded
            // records that the segment slice already carries;
            // truncate those, keep the registry state.
            std::array<size_t, 9> sizesBefore = segResultSizes(r);
            size_t embeddedBefore = ctx.embeddedMethods.size();
            size_t formsBefore = r.embeddedForms.size();
            std::vector<int> formCounts;
            for (const auto& fc : r.embeddedForms)
                formCounts.push_back(fc.second);
            // Snapshot miss: register for real and capture the
            // delta so the next replay can apply it.
            const bool capture = ctx.registerCapture &&
                !ctx.registerCapture->count(nc.registryName);
            RegMark regMark;
            if (capture) regMark = regMarkOf(ctx);
            registerClass(ctx, *decl, nc.registryName, nc.subst,
                          false);
            if (capture) {
                (*ctx.registerCapture)[nc.registryName] =
                    regCapture(ctx, regMark, false);
                ++driver.instantiationCaptured;
            }
            r.functions.resize(sizesBefore[0]);
            r.globals.resize(sizesBefore[1]);
            r.bindings.resize(sizesBefore[2]);
            r.events.resize(sizesBefore[3]);
            r.eventHandlers.resize(sizesBefore[4]);
            r.layouts.resize(sizesBefore[5]);
            r.codeLeaves.resize(sizesBefore[6]);
            r.notes.resize(sizesBefore[7]);
            r.embeddedInline.resize(sizesBefore[8]);
            ctx.embeddedMethods.resize(embeddedBefore);
            r.embeddedForms.resize(formsBefore);
            for (size_t i = 0; i < formsBefore; i++)
                r.embeddedForms[i].second = formCounts[i];
            driver.applyNewClassMs +=
                std::chrono::duration<double, std::milli>(
                    segNow() - opT0)
                    .count();
        } else if (op.first == 'w') {
            if (op.second >= seg.structWrites.size())
                segFail("segment struct-write index");
            auto& write = seg.structWrites[op.second];
            if (write.first < 0) segFail("segment struct sid");
            if (static_cast<size_t>(write.first) == g_structs.size())
                g_structs.push_back(std::move(write.second));
            else if (static_cast<size_t>(write.first) <
                     g_structs.size())
                g_structs[static_cast<size_t>(write.first)] =
                    std::move(write.second);
            else
                segFail("segment struct sid gap");
        } else if (op.first == 'x') {
            if (op.second >= seg.structIndexAdds.size())
                segFail("segment struct-index index");
            const auto& add = seg.structIndexAdds[op.second];
            g_structIndex[add.first] = add.second;
        } else {
            segFail("segment apply op");
        }
        if (op.first != 'n')
            driver.applyStructMs +=
                std::chrono::duration<double, std::milli>(
                    segNow() - opT0)
                    .count();
    }
    auto applyT4 = segNow();
    for (const auto& d : seg.classDeltas) {
        auto it = ctx.classes.find(d.name);
        if (it == ctx.classes.end())
            segFail("segment class delta for unknown class " + d.name);
        it->second.bodiesLowered = d.bodiesLowered;
        it->second.structLaidOut = d.structLaidOut;
        it->second.ctorLowered = d.ctorLowered;
        it->second.ctorNeeded = d.ctorNeeded;
        it->second.vtableSid = d.vtableSid;
        it->second.vtableGlobal = d.vtableGlobal;
    }
    auto applyT4b = segNow();
    // Embedded-pair delta merge (see t_lowering.h).
    for (auto& kv : seg.embeddedOpenPairs)
        ctx.embeddedOpenPairs[kv.first] = std::move(kv.second);
    for (auto& kv : seg.embeddedLastPair)
        ctx.embeddedLastPair[kv.first] = std::move(kv.second);
    driver.applyEmbeddedMs += std::chrono::duration<double,
        std::milli>(std::chrono::steady_clock::now() - applyT4b)
        .count();
    for (const auto& name : seg.instantiationAdds)
        ctx.instantiationQueue.push_back(name);
    ctx.currentFile = seg.currentFileAfter;
    auto applyT5 = segNow();
    driver.applyDeltaMs += std::chrono::duration<double,
        std::milli>(applyT5 - applyT4).count();
    driver.applyRegisterMs += std::chrono::duration<double,
        std::milli>(applyT5 - applyT3).count();
    // Record where the slices landed for the output segment set.
    seg.sliceBegin = begin;
}

template <typename Fn>
void segRunStep(TLoweringContext& ctx, SegDriver* driver,
                const char* stepPrefix, const std::string& owner,
                Fn&& fn) {
    // Step name is prefix+owner ("class:"+name). Replay
    // compares the recorded name in parts instead of building
    // the concatenated string for all ~1.2k steps per hot
    // build (2026-12-19 energy2); recording/re-lowering
    // builds it once for the stored segment.
    if (!driver) {
        fn();
        return;
    }
    if (driver->recording) {
        TLowerSegment seg;
        seg.step = stepPrefix + owner;
        seg.owner = owner;
        SegMark mark = segMarkOf(ctx);
        driver->recorder.cur = &seg;
        driver->recorder.classDeltaIndex.clear();
        driver->recorder.embeddedTouched.clear();
        ctx.recorder = &driver->recorder;
        ctx.embeddedTouched = &driver->recorder.embeddedTouched;
        fn();
        ctx.recorder = nullptr;
        driver->recorder.cur = nullptr;
        segFinish(ctx, mark, seg);
        ctx.embeddedTouched = nullptr;
        driver->outSet->steps.push_back(std::move(seg));
        return;
    }
    // Replay.
    if (driver->prevIdx >= driver->prevSteps->size())
        segFail("segment sequence exhausted at " +
                std::string(stepPrefix) + owner);
    TLowerSegment& prev = (*driver->prevSteps)[driver->prevIdx];
    const size_t prefixLen = std::strlen(stepPrefix);
    if (prev.step.size() != prefixLen + owner.size() ||
        prev.step.compare(0, prefixLen, stepPrefix) != 0 ||
        prev.step.compare(prefixLen, std::string::npos, owner) != 0)
        segFail("segment sequence mismatch: recorded " + prev.step +
                ", program wants " + stepPrefix + owner);
    size_t prevIdx = driver->prevIdx;
    driver->prevIdx++;
    bool affected =
        owner.empty() && prefixLen == 4
            ? false // the tail step always replays
            : driver->stepAffected(prev);
    if (!affected) {
        segApply(ctx, *driver, prev);
        // Metadata copy for the output set (slices/struct writes/
        // layout+embedded adds were moved into the result/ctx;
        // the stored segment under its key remains the authority
        // for the next replay).
        TLowerSegment out;
        // prev is consumed by segApply's moves and never
        // re-read on this path, so metadata moves too
        // (energy4) instead of copying four strings/step.
        out.step = std::move(prev.step);
        out.owner = std::move(prev.owner);
        out.sliceBegin = prev.sliceBegin;
        out.sliceCount = prev.sliceCount;
        out.embeddedFormDeltas = std::move(prev.embeddedFormDeltas);
        out.methodDelta = prev.methodDelta;
        out.externalDelta = prev.externalDelta;
        out.codeBlockDelta = prev.codeBlockDelta;
        out.stringLiteralDelta = prev.stringLiteralDelta;
        out.resolvedAnnotationDelta = prev.resolvedAnnotationDelta;
        out.awaitSyncDelta = prev.awaitSyncDelta;
        out.embeddedNetworkDelta = prev.embeddedNetworkDelta;
        out.nextString = prev.nextString;
        out.nextCode = prev.nextCode;
        out.nextTemp = prev.nextTemp;
        out.nextArrayLit = prev.nextArrayLit;
        out.nextEmbeddedPair = prev.nextEmbeddedPair;
        out.nextSynthetic = prev.nextSynthetic;
        out.flagsAfter = std::move(prev.flagsAfter);
        out.globalBaseClassAfter = std::move(prev.globalBaseClassAfter);
        out.arrayLitAdds = std::move(prev.arrayLitAdds);
        out.newClasses = std::move(prev.newClasses);
        out.instantiationAdds = std::move(prev.instantiationAdds);
        out.structIndexAdds = std::move(prev.structIndexAdds);
        out.classDeltas = std::move(prev.classDeltas);
        out.embeddedOpenPairs = std::move(prev.embeddedOpenPairs);
        out.embeddedLastPair = std::move(prev.embeddedLastPair);
        out.applyOrder = std::move(prev.applyOrder);
        out.currentFileAfter = std::move(prev.currentFileAfter);
        out.relowered = false;
        driver->outSet->steps.push_back(std::move(out));
        if (driver->stats) driver->stats->stepsReplayed++;
        return;
    }
    TLowerSegment seg;
    seg.step = stepPrefix + owner;
    seg.owner = owner;
    seg.relowered = true;
    SegMark mark = segMarkOf(ctx);
    driver->recorder.cur = &seg;
    driver->recorder.classDeltaIndex.clear();
    driver->recorder.embeddedTouched.clear();
    ctx.recorder = &driver->recorder;
    ctx.embeddedTouched = &driver->recorder.embeddedTouched;
    fn();
    ctx.recorder = nullptr;
    driver->recorder.cur = nullptr;
    segFinish(ctx, mark, seg);
    ctx.embeddedTouched = nullptr;
    segShapeCheck(ctx, seg, prev, *driver->prevSteps, prevIdx);
    driver->outSet->steps.push_back(std::move(seg));
    if (driver->stats) driver->stats->stepsRelowered++;
}

void collectClassStringLiterals(TLoweringContext& ctx,
                                const TClassDecl& cls) {
    for (const auto& ann : cls.annotations)
        for (const auto& arg : ann.args)
            collectStringLiterals(ctx, arg.value);
    for (const auto& member : cls.members) {
        switch (member.kind) {
        case TMemberKind::Field:
            if (member.field.hasInit)
                collectStringLiterals(ctx, member.field.init);
            break;
        case TMemberKind::Method:
            collectStringLiterals(ctx, member.method.body);
            collectStringLiterals(ctx, member.method.singleExpr);
            for (const auto& param : member.method.params)
                if (param.hasDefault)
                    collectStringLiterals(ctx, param.defaultExpr);
            break;
        case TMemberKind::Property:
            collectStringLiterals(ctx, member.property.body);
            break;
        case TMemberKind::EventBlock:
            collectStringLiterals(ctx, member.eventBlock.body);
            break;
        default:
            break;
        }
    }
}

TLoweringResult lowerProgramImpl(const TProgram& program,
                                 const TLoweringOptions& options,
                                 SegDriver* driver) {
    // The classic backend indexes structs through g_structs; a
    // lowering run owns that table, as cnProgramToAster does.
    g_structs.clear();
    g_structIndex.clear();
    g_enums.clear();
    g_enumIndex.clear();
    g_enumConsts.clear();
    g_typeAlias.clear();

    TLoweringContext ctx;
    ctx.program = &program;
    ctx.options = options;
    // Size the pools from the program shape up front: the
    // template lower mints ~5k functions/globals and the
    // unordered name sets otherwise rehash repeatedly.
    // (Replay reserves exact totals below instead.)
    if (!driver || !driver->replay) {
        size_t classTotal = program.classes.size();
        ctx.classes.reserve(classTotal * 2);
        ctx.classOrder.reserve(classTotal);
        ctx.result.functions.reserve(classTotal * 16);
        ctx.result.globals.reserve(classTotal * 8);
        ctx.functionNames.reserve(classTotal * 32);
        ctx.globalNames.reserve(classTotal * 16);
        ctx.stringGlobals.reserve(classTotal * 8);
        ctx.notesSeen.reserve(1024);
    }
    if (driver && driver->replay) {
        size_t fnTotal = 0, glTotal = 0, noteTotal = 0;
        for (const auto& seg : *driver->prevSteps) {
            fnTotal += seg.sliceCount[0];
            glTotal += seg.sliceCount[1];
            noteTotal += seg.sliceCount[7];
        }
        ctx.result.functions.reserve(fnTotal);
        ctx.result.globals.reserve(glTotal);
        ctx.functionNames.reserve(fnTotal * 2);
        ctx.globalNames.reserve(glTotal * 2);
        // 2026-12-19 energy2: these pools/registry rehashed
        // repeatedly on replay (only the non-replay branch
        // reserved them).
        ctx.notesSeen.reserve(noteTotal * 2 + 16);
        ctx.stringGlobals.reserve(glTotal + 16);
        ctx.classes.reserve(program.classes.size() * 2);
        ctx.classOrder.reserve(program.classes.size());
    }
    if (driver && driver->outSet) {
        ctx.registerCapture =
            &driver->outSet->instantiationSnapshots;
        ctx.registerCapturedCount = &driver->instantiationCaptured;
    }
    auto segT0 = std::chrono::steady_clock::now();
    // Register snapshot hit: the captured prelude delta replaces
    // prescan + package annotations + registerClass for every
    // class. The caller gated it on the register fingerprint;
    // any shape doubt in regApply falls back to a full
    // recording lower.
    const bool registerHit = driver && driver->replay &&
        driver->prevRegisterSnapshot &&
        driver->prevRegisterSnapshot->valid;
    if (registerHit) {
        regApply(ctx, std::move(*driver->prevRegisterSnapshot),
                 true);
        driver->prevRegisterSnapshot->valid = false;
        if (driver->stats) driver->stats->registerSnapshotHit = true;
        std::array<size_t, 9> totals = segResultSizes(ctx.result);
        for (const auto& seg : *driver->prevSteps)
            for (size_t i = 0; i < 9; ++i)
                totals[i] += seg.sliceCount[i];
        ctx.result.functions.reserve(totals[0]);
        ctx.result.globals.reserve(totals[1]);
        ctx.result.bindings.reserve(totals[2]);
        ctx.result.events.reserve(totals[3]);
        ctx.result.eventHandlers.reserve(totals[4]);
        ctx.result.layouts.reserve(totals[5]);
        ctx.result.codeLeaves.reserve(totals[6]);
        ctx.result.notes.reserve(totals[7]);
        ctx.result.embeddedInline.reserve(totals[8]);
    } else {
    RegMark preludeMark;
    const bool capturePrelude = driver && driver->outSet;
    if (capturePrelude) preludeMark = regMarkOf(ctx);
    // P6 program-level pre-scan over every file merged into this
    // program: duplicate class definitions are an error naming both
    // files (never silently first-wins), forward references resolve
    // against the full class-name set, and literal static constants
    // are tabled for annotation-argument resolution.
    {
        std::map<std::string, std::string> definedIn;
        for (const auto& cls : program.classes) {
            auto dup = definedIn.find(cls.name);
            if (dup != definedIn.end())
                fail(cls.pos, "duplicate class '" + cls.name +
                                  "' in program: defined in " +
                                  dup->second + " and " +
                                  (cls.sourceFile.empty()
                                       ? program.sourceFile
                                       : cls.sourceFile));
            definedIn[cls.name] = cls.sourceFile.empty()
                                      ? program.sourceFile
                                      : cls.sourceFile;
            ctx.programClassNames.insert(cls.name);
            for (const auto& member : cls.members) {
                if (member.kind != TMemberKind::Field) continue;
                const TFieldDecl& field = member.field;
                if (!field.isConst || !field.hasInit || !field.init)
                    continue;
                if (field.init->kind == TExprKind::Literal &&
                    (field.init->literalKind == TLiteralKind::String ||
                     field.init->literalKind == TLiteralKind::LongString ||
                     field.init->literalKind == TLiteralKind::Int))
                    ctx.constValues[cls.name + "." + field.name] =
                        renderExprText(field.init);
            }
        }
    }
    // P6 batch 2 package-level annotations (before 包名): recorded
    // through the same annotation table as class annotations, with
    // the package as owner; undecided/unknown ones fail loudly.
    if (!program.packageAnnotations.empty()) {
        ctx.currentFile = program.sourceFile;
        checkAnnotations(ctx, program.packageAnnotations,
                         program.packageName, "");
    }
    for (const auto& cls : program.classes)
        registerClass(ctx, cls, cls.name, {},
                      !cls.genericParams.empty());
    if (capturePrelude) {
        driver->outSet->registerSnapshot =
            regCapture(ctx, preludeMark, true);
        if (driver->stats)
            driver->stats->registerSnapshotCaptured = true;
    }
    }
    auto segT1 = std::chrono::steady_clock::now();
    // String-literal collection, one segment per class.
    for (const auto& cls : program.classes) {
        segRunStep(ctx, driver, "str:", cls.name, [&] {
            collectClassStringLiterals(ctx, cls);
        });
    }
    // Snapshot: instantiation during body lowering appends to
    // classOrder; those classes are drained from the queue below.
    std::vector<std::string> initial = ctx.classOrder;
    for (const auto& owner : initial) {
        auto it = ctx.classes.find(owner);
        if (it == ctx.classes.end() || it->second.isGenericTemplate)
            continue;
        segRunStep(ctx, driver, "class:", owner, [&] {
            auto cit = ctx.classes.find(owner);
            tLowerInterfaceEquivalent(ctx, *cit->second.decl);
            lowerClassInternal(ctx, owner);
        });
    }
    while (!ctx.instantiationQueue.empty()) {
        std::string owner = ctx.instantiationQueue.front();
        ctx.instantiationQueue.erase(ctx.instantiationQueue.begin());
        auto it = ctx.classes.find(owner);
        if (it == ctx.classes.end()) {
            if (driver && driver->replay)
                segFail("instantiation of unknown class " + owner);
            continue;
        }
        segRunStep(ctx, driver, "inst:", owner, [&] {
            auto cit = ctx.classes.find(owner);
            tLowerInterfaceEquivalent(ctx, *cit->second.decl);
            lowerClassInternal(ctx, owner);
        });
    }
    // Constructors for every constructible class (T-02); the arena
    // allocator is defined by lowering, so this links standalone.
    std::vector<std::string> all = ctx.classOrder;
    for (const auto& owner : all) {
        segRunStep(ctx, driver, "ctor:", owner, [&] {
            lowerConstructorInternal(ctx, owner);
        });
    }
    while (!ctx.instantiationQueue.empty()) {
        std::string owner = ctx.instantiationQueue.front();
        ctx.instantiationQueue.erase(ctx.instantiationQueue.begin());
        segRunStep(ctx, driver, "instctor:", owner, [&] {
            lowerClassInternal(ctx, owner);
            lowerConstructorInternal(ctx, owner);
        });
    }
    segRunStep(ctx, driver, "tail", "", [&] {
        // Event registry (U-05-1: static table). One entry struct
        // type + one array global, filled by runtime-init stores.
        std::vector<std::pair<std::string, std::string>> handlers;
        for (const auto& owner : ctx.classOrder) {
            auto it = ctx.classes.find(owner);
            if (it == ctx.classes.end()) continue;
            for (const auto& handler : it->second.eventHandlers)
                handlers.push_back({handler.event, handler.symbol});
        }
        if (!handlers.empty()) {
            StructDef entry;
            entry.name = "__aster_cn_t_event_entry";
            StructField nameField{};
            nameField.name = "事件名";
            nameField.ty = Ty::string();
            nameField.isString = true;
            entry.fields.push_back(std::move(nameField));
            StructField handlerField{};
            handlerField.name = "处理函数";
            handlerField.ty = Ty::Ptr;
            entry.fields.push_back(std::move(handlerField));
            Token token{TK::Ident, entry.name, 1, 1};
            layoutStruct(entry, token);
            int entrySid = static_cast<int>(g_structs.size());
            g_structs.push_back(entry);
            segNoteStructWrite(ctx, entrySid, entry);
            g_structIndex[entry.name] = entrySid;
            segNoteStructIndex(ctx, entry.name, entrySid);
            Global registry;
            registry.name = "__aster_cn_t_event_registry";
            registry.ty = Ty::ofStruct(entrySid);
            registry.isArray = true;
            registry.count = static_cast<uint32_t>(handlers.size());
            registry.dims = {registry.count};
            registry.align = tyAlign(registry.ty);
            registry.rawData.assign(
                static_cast<size_t>(entry.size) * handlers.size(), 0);
            registry.init = 1;
            for (size_t i = 0; i < handlers.size(); ++i) {
                const uint64_t base =
                    static_cast<uint64_t>(entry.size) * i;
                registry.dataRelocs.push_back(
                    {base + entry.fields[0].offset,
                     internString(ctx, handlers[i].first), 0});
                const uint64_t len = handlers[i].first.size();
                const size_t lenAt = static_cast<size_t>(
                    base + entry.fields[0].offset + 8);
                for (int b = 0; b < 8; ++b)
                    registry.rawData[lenAt + b] =
                        static_cast<uint8_t>(len >> (8 * b));
                registry.dataRelocs.push_back(
                    {base + entry.fields[1].offset, handlers[i].second,
                     0});
            }
            ctx.globalNames.insert(registry.name);
            ctx.result.globals.push_back(std::move(registry));
        }
        // P7e: the pending-exception slot and by-name event
        // registry are always defined, so the APK bootstrap can
        // reference them whether or not this program uses
        // try/subscribe forms directly.
        ensureExcPrimitives(ctx, TNodePos{});
        ensureEventRegistry(ctx, TNodePos{});
    });
    if (driver && std::getenv("ASTER_SEG_TIMING")) {
        auto segT2 = std::chrono::steady_clock::now();
        std::fprintf(stderr,
            "seg timing: prescan+register %.1f ms steps %.1f ms\n",
            std::chrono::duration<double, std::milli>(
                segT1 - segT0).count(),
            std::chrono::duration<double, std::milli>(
                segT2 - segT1).count());
        if (driver->replay)
            std::fprintf(stderr,
                "seg apply: pools %.1f moves %.1f rest %.1f "
                "register %.1f (newclass %.1f struct %.1f "
                "delta %.1f embedded %.1f) ms\n",
                driver->applyPoolsMs, driver->applyMovesMs,
                driver->applyRestMs, driver->applyRegisterMs,
                driver->applyNewClassMs, driver->applyStructMs,
                driver->applyDeltaMs, driver->applyEmbeddedMs);
    }
    if (driver && driver->replay &&
        driver->prevIdx != driver->prevSteps->size())
        segFail("segment sequence has unconsumed steps");
    ctx.result.structs = g_structs;
    int classCount = 0;
    for (const auto& owner : ctx.classOrder) {
        auto it = ctx.classes.find(owner);
        if (it != ctx.classes.end() && !it->second.isGenericTemplate)
            ++classCount;
    }
    ctx.result.classCount = classCount;
    if (driver && driver->outSet)
        driver->outSet->classCount = classCount;
    return std::move(ctx.result);
}

} // namespace

TLoweringResult tLowerProgram(const TProgram& program,
                              const TLoweringOptions& options) {
    return lowerProgramImpl(program, options, nullptr);
}

TLoweringResult tLowerProgramRecording(
    const TProgram& program, const TLoweringOptions& options,
    const std::string& signatureFingerprint,
    const std::string& registerFingerprint,
    TLowerSegmentSet& segmentsOut) {
    segmentsOut = TLowerSegmentSet();
    segmentsOut.signatureFingerprint = signatureFingerprint;
    segmentsOut.registerFingerprint = registerFingerprint;
    segmentsOut.steps.reserve(program.classes.size() * 3 + 64);
    SegDriver driver;
    driver.recording = true;
    driver.outSet = &segmentsOut;
    return lowerProgramImpl(program, options, &driver);
}

bool tLowerProgramIncremental(
    const TProgram& program, const TLoweringOptions& options,
    const std::string& signatureFingerprint,
    const std::string& registerFingerprint,
    const std::set<std::string>& changedClasses,
    TLowerSegmentSet previous, TLoweringResult& resultOut,
    TLowerSegmentSet& segmentsOut, TLowerIncrementalStats& stats) {
    stats = TLowerIncrementalStats();
    if (previous.signatureFingerprint != signatureFingerprint) {
        stats.fallbackReason = "signature fingerprint changed";
        return false;
    }
    segmentsOut = TLowerSegmentSet();
    segmentsOut.signatureFingerprint = signatureFingerprint;
    segmentsOut.registerFingerprint = registerFingerprint;
    // Fat segment structs: growing this vector by doubling
    // moved ~1.2k of them repeatedly (2026-12-19 energy2).
    segmentsOut.steps.reserve(previous.steps.size());
    SegDriver driver;
    driver.replay = true;
    driver.changed = &changedClasses;
    driver.outSet = &segmentsOut;
    driver.prevSteps = &previous.steps;
    driver.stats = &stats;
    // Register snapshots only apply under the fingerprint they
    // were captured under; on a mismatch registration runs for
    // real inside the replay and fresh snapshots are captured
    // into segmentsOut.
    if (previous.registerFingerprint == registerFingerprint) {
        driver.prevRegisterSnapshot = &previous.registerSnapshot;
        driver.prevInstantiationSnapshots =
            &previous.instantiationSnapshots;
    }
    try {
        resultOut = lowerProgramImpl(program, options, &driver);
    } catch (const SegFallback& fallback) {
        stats.fallbackReason = fallback.reason;
        stats.replayed = false;
        return false;
    }
    stats.instantiationSnapshotsCaptured =
        driver.instantiationCaptured;
    stats.replayed = true;
    return true;
}

std::string tLoweringDump(const TProgram& program,
                          const TLoweringResult& result) {
    std::ostringstream out;
    out << "package: "
        << (program.packageName.empty() ? "(none)" : program.packageName)
        << "\n";
    out << "classes: " << result.classCount
        << " structs: " << result.structs.size()
        << " functions: " << result.functions.size() << " (defined methods "
        << result.methodCount << ", external " << result.externalCount
        << ")"
        << " globals: " << result.globals.size()
        << " string-literals: " << result.stringLiteralCount
        << " code-blocks: " << result.codeBlockCount
        << " events: " << result.events.size()
        << " layouts: " << result.layouts.size()
        << " bindings: " << result.bindings.size()
        << " notes: " << result.notes.size() << "\n";
    for (const auto& cls : program.classes) {
        out << "class " << cls.name;
        if (cls.hasBase) out << " : " << renderTypeName(cls.base);
        out << " (" << cls.members.size() << " members)\n";
    }
    for (const auto& fn : result.functions)
        out << "function " << fn.name
            << (fn.sourceName.empty() ? "" : "  ; " + fn.sourceName)
            << (fn.external ? "  [external]" : "") << "\n";
    for (const auto& global : result.globals)
        out << "global " << global.name
            << (global.sourceName.empty() ? "" : "  ; " + global.sourceName)
            << (global.isString ? "  [string]" : "") << "\n";
    for (const auto& event : result.events)
        out << "event-signature " << event.ownerClass << "." << event.name
            << "\n";
    for (const auto& handler : result.eventHandlers)
        out << "event-handler " << handler.ownerClass << "." << handler.name
            << " -> " << handler.symbol << "\n";
    for (const auto& layout : result.layouts)
        out << "layout " << layout.ownerClass << "." << layout.variable
            << " " << (layout.isParentProp ? "$" : "") << layout.property
            << "=" << layout.valueText
            << (layout.hasIntValue
                    ? " (int " + std::to_string(layout.intValue) + ")"
                    : "")
            << "\n";
    for (const auto& binding : result.bindings)
        out << "binding " << binding.kind << " " << binding.owner
            << (binding.name.empty() ? "" : "." + binding.name) << " = "
            << binding.value << "\n";
    for (const auto& note : result.notes) out << "note " << note << "\n";
    for (const auto& kv : result.implicitActionCounts)
        out << "implicit-action " << kv.first << " " << kv.second
            << "\n";
    return out.str();
}

} // namespace aster
