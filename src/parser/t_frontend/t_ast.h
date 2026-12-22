// .t AST — src/parser/t_frontend/t_ast.h
//
// The .t program's own AST (P3). It mirrors aster_cn::Program's role for
// the bilingual frontend (cn_parser.hpp:234): the t_frontend produces it,
// the lowering layer (src/ir/, T-LOWERING-SPEC.md) consumes it. It is NOT
// the classic AST (src/common/ast.h) — lowering translates this into that.
//
// Conventions:
//   * `TProgram` is defined here in namespace aster, completing the forward
//     declaration in src/ir/t_lowering_spec.h. Its name and namespace must
//     not change; t_lowering_spec.h's 11 entry signatures stay untouched
//     (changing them to real node types is the lowering worker's job).
//   * Annotations are carried generically (name + args + position). The AST
//     does NOT open one field per annotation: which annotation is digested
//     where is decided by the §12 annotation table (lowering / binding /
//     manifest), and unknown annotations are accepted at parse time and
//     carried into the AST, never rejected (T-LOWERING-SPEC §12).
//   * Positions are 1-based line / 1-based code-point column (lexer
//     convention). Every node records its start; most also record the end.
//   * Nodes are plain structs with a kind enum (no inheritance), held by
//     shared_ptr where recursive, so the lowering worker can switch on
//     kind without virtual dispatch.
//   * Java @code content has its own small AST (TJExpr/TJStmt, "TJ" prefix)
//     produced by the scheme-A parser (t_code_a.*). A @code block is a
//     statement list; a single-line `code` in value position is one
//     expression.
//   * TEMPORARY / UNDECIDED shapes (lowering worker: read this): several
//     fields carry semantics the spec leaves open; each is marked
//     "TENTATIVE" where the P3 frontend had to pick a representation
//     without a decision. See the notes on the individual fields.
//
// Node inventory (counted for the P3 report):
//   Program: TProgram
//   Declarations: TClassDecl, TGenericParam, TMember, TFieldDecl, TMethodDecl,
//     TPropertyDecl, TEventDecl, TEventBlock, TParam
//   Types: TTypeRef (+ TArrayDim)
//   Annotations: TAnnotation, TAnnotationArg
//   Statements: TStmt (14 kinds), TIfBranch, TMatchCase, TLoopForm
//   Expressions: TExpr (21 kinds), TCallArg, TTableEntry
//   Java @code: TJTypeRef, TJExpr (20 kinds), TJStmt (15 kinds),
//     TJVarDeclarator, TJParam, TJAnonMethod, TJRefKind
#pragma once

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aster {

// ---------------------------------------------------------------------------
// Node pool allocator (2026-12-20 energy5)
// ---------------------------------------------------------------------------
// A sampling profile of diagnose-t / lower-t over the 79-file
// basic library put ~40% of parse+lower CPU in libc, almost all
// of it _int_malloc/free: ~135k allocations for diagnose alone,
// of which the fat shared_ptr AST nodes (TExpr 432 B, TJExpr
// 584 B, TStmt 728 B, TJStmt 1,160 B, each one make_shared
// allocation; 55,594 node allocations in diagnose, 55,875 in
// lower-t) are the largest single class. This allocator backs
// allocate_shared for those nodes with exact-size free
// lists (per-thread cache, process-wide stash): a block is
// reused only
// after the last shared_ptr released it (dispose already
// destroyed the node), so lifetime semantics are exactly
// shared_ptr's -- a node that escapes its TProgram stays
// valid, unlike an arena. Process-wide (not per-thread)
// because parse allocates on worker threads and the merged
// AST is released on the main thread, and a daemon's next
// build must reuse what the last build released. The
// per-thread cache serves the common alloc/release pair
// lock-free and refills/drains the stash in batches under
// one lock, never across malloc/free. Retained blocks are
// capped (8 MiB stash + 512 KiB per thread) so resident set
// grows by at most the caps, never per build. The pool object is
// intentionally leaked: at process exit the OS reclaims the
// retained blocks, and freeing them in a destructor would
// repay exactly the free() cost this pool exists to avoid
// (and would race other statics releasing nodes at exit).
// ASTER_TNODEPOOL_STATS=1 prints reuse hits and stash
// refill failures at exit.
namespace tnodepool {
struct Bucket {
    std::size_t bytes = 0;
    void* head = nullptr;
    std::size_t retained = 0;
    // LocalCache only: the stash was empty for this size at
    // the last refill attempt; skip the lock for a while
    // (diagnose-t keeps every node live, so the stash stays
    // empty and every alloc would otherwise lock + scan).
    bool stashEmpty = false;
    unsigned sinceRefill = 0;
};
inline Bucket* findBucket(Bucket* buckets, std::size_t bytes,
                          bool create) {
    Bucket* empty = nullptr;
    for (int i = 0; i < 12; ++i) {
        if (buckets[i].bytes == bytes) {
            // Move-to-front: a handful of sizes dominate.
            if (i > 0) {
                Bucket tmp = buckets[0];
                buckets[0] = buckets[i];
                buckets[i] = tmp;
            }
            return &buckets[0];
        }
        if (buckets[i].bytes == 0 && !empty) empty = &buckets[i];
    }
    if (create && empty) {
        empty->bytes = bytes;
        return empty;
    }
    return nullptr;
}
// Process-wide stash: blocks released on one thread (the
// merged AST is freed on the main thread) must be reusable
// by the next build's parse workers and by a daemon's next
// build. Guarded by a mutex, but only touched in batches
// (see LocalCache), never per node.
struct Pool {
    std::mutex mu;
    Bucket buckets[12];
    std::size_t retainedBytes = 0;
    std::size_t hits = 0;
    std::size_t misses = 0;
    static constexpr std::size_t kCapBytes = 8u << 20;
    bool disabled =
        std::getenv("ASTER_TNODEPOOL_DISABLE") != nullptr;
    Pool() {
        if (std::getenv("ASTER_TNODEPOOL_STATS"))
            std::atexit(&Pool::printStats);
    }
    static void printStats();
};
inline Pool& pool() {
    static Pool* instance = new Pool();
    return *instance;
}
inline void Pool::printStats() {
    Pool& p = pool();
    std::lock_guard<std::mutex> lock(p.mu);
    std::fprintf(stderr,
                 "tnodepool hits=%zu misses=%zu retained=%zu\n",
                 p.hits, p.misses, p.retainedBytes);
    for (auto& b : p.buckets)
        if (b.bytes)
            std::fprintf(stderr, "  bucket bytes=%zu retained=%zu\n",
                         b.bytes, b.retained);
}
// Per-thread cache in front of the stash: the common
// alloc/release pair never locks. A cache miss refills up
// to 32 blocks of that size from the stash under one lock;
// a cache over its cap drains half of each bucket back.
// At thread exit the whole cache drains to the stash, so
// short-lived parse workers hand their blocks to the next
// build instead of leaking or freeing them.
struct LocalCache {
    Bucket buckets[12];
    std::size_t retainedBytes = 0;
    std::size_t hits = 0;
    static constexpr std::size_t kCapBytes = 512u << 10;
    ~LocalCache() {
        Pool& p = pool();
        std::lock_guard<std::mutex> lock(p.mu);
        p.hits += hits;
        for (auto& b : buckets) {
            if (!b.head) continue;
            if (p.retainedBytes + b.retained * b.bytes <=
                Pool::kCapBytes) {
                Bucket* g = findBucket(p.buckets, b.bytes, true);
                if (g) {
                    // Splice the whole local list onto the stash.
                    void* tail = b.head;
                    while (*static_cast<void**>(tail))
                        tail = *static_cast<void**>(tail);
                    *static_cast<void**>(tail) = g->head;
                    g->head = b.head;
                    g->retained += b.retained;
                    p.retainedBytes += b.retained * b.bytes;
                    b.head = nullptr;
                    b.retained = 0;
                    continue;
                }
            }
            void* q = b.head;
            while (q) {
                void* next = *static_cast<void**>(q);
                std::free(q);
                q = next;
            }
        }
    }
    void drainHalf() {
        Pool& p = pool();
        std::lock_guard<std::mutex> lock(p.mu);
        for (auto& b : buckets) {
            std::size_t move = b.retained / 2;
            if (!move) continue;
            if (p.retainedBytes + move * b.bytes >
                Pool::kCapBytes)
                continue;
            Bucket* g = findBucket(p.buckets, b.bytes, true);
            if (!g) continue;
            void* tail = b.head;
            for (std::size_t i = 1; i < move; ++i)
                tail = *static_cast<void**>(tail);
            void* rest = *static_cast<void**>(tail);
            *static_cast<void**>(tail) = g->head;
            g->head = b.head;
            g->retained += move;
            p.retainedBytes += move * b.bytes;
            b.head = rest;
            b.retained -= move;
            retainedBytes -= move * b.bytes;
            b.stashEmpty = false;
        }
    }
};
inline LocalCache& localCache() {
    thread_local LocalCache cache;
    return cache;
}
inline void* allocNode(std::size_t bytes) {
    Pool& p = pool();
    if (!p.disabled && bytes <= 4096) {
        LocalCache& local = localCache();
        Bucket* b = findBucket(local.buckets, bytes, true);
        if (b && b->head) {
            void* q = b->head;
            b->head = *static_cast<void**>(q);
            --b->retained;
            local.retainedBytes -= bytes;
            ++local.hits;
            return q;
        }
        if (b && !(b->stashEmpty && ++b->sinceRefill < 1024)) {
            // Refill a batch from the stash under one lock.
            std::lock_guard<std::mutex> lock(p.mu);
            Bucket* g = findBucket(p.buckets, bytes, false);
            if (g && g->head) {
                std::size_t take =
                    g->retained < 32 ? g->retained : 32;
                void* tail = g->head;
                for (std::size_t i = 1; i < take; ++i)
                    tail = *static_cast<void**>(tail);
                void* rest = *static_cast<void**>(tail);
                *static_cast<void**>(tail) = nullptr;
                b->head = g->head;
                b->retained = take;
                local.retainedBytes += take * bytes;
                g->head = rest;
                g->retained -= take;
                p.retainedBytes -= take * bytes;
                void* q = b->head;
                b->head = *static_cast<void**>(q);
                --b->retained;
                local.retainedBytes -= bytes;
                ++local.hits;
                b->stashEmpty = false;
                return q;
            }
            ++p.misses;
            b->stashEmpty = true;
            b->sinceRefill = 0;
        }
    }
    void* q = std::malloc(bytes);
    if (!q) throw std::bad_alloc();
    return q;
}
inline void releaseNode(void* q, std::size_t bytes) {
    Pool& p = pool();
    if (!p.disabled && bytes <= 4096) {
        LocalCache& local = localCache();
        if (Bucket* b = findBucket(local.buckets, bytes, true)) {
            *static_cast<void**>(q) = b->head;
            b->head = q;
            ++b->retained;
            local.retainedBytes += bytes;
            if (local.retainedBytes > LocalCache::kCapBytes)
                local.drainHalf();
            return;
        }
    }
    std::free(q);
}
} // namespace tnodepool

template <typename T>
struct TNodePoolAlloc {
    using value_type = T;
    TNodePoolAlloc() = default;
    template <typename U>
    TNodePoolAlloc(const TNodePoolAlloc<U>&) {}
    T* allocate(std::size_t n) {
        if (n != 1)
            return static_cast<T*>(::operator new(n * sizeof(T)));
        return static_cast<T*>(
            tnodepool::allocNode(sizeof(T)));
    }
    void deallocate(T* p, std::size_t n) {
        if (n != 1) {
            ::operator delete(p);
            return;
        }
        tnodepool::releaseNode(p, sizeof(T));
    }
    template <typename U>
    bool operator==(const TNodePoolAlloc<U>&) const {
        return true;
    }
    template <typename U>
    bool operator!=(const TNodePoolAlloc<U>&) const {
        return false;
    }
};

// make_shared through the node pool; drop-in for the fat AST
// node types (TExpr/TJExpr/TStmt/TJStmt/TEventBlock).
template <typename T, typename... Args>
std::shared_ptr<T> makeTNode(Args&&... args) {
    return std::allocate_shared<T>(TNodePoolAlloc<T>{},
                                   std::forward<Args>(args)...);
}

// Start (line/column) and end position of a node. Lines and columns are
// 1-based; columns count Unicode code points (lexer convention).
struct TNodePos {
    unsigned line = 0;
    unsigned column = 0;
    unsigned endLine = 0;
    unsigned endColumn = 0;
};

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

struct TExpr; // forward (array capacities are expressions)
using TExprPtr = std::shared_ptr<TExpr>;

struct TArrayDim {
    bool hasSize = false; // `整数[10]` vs `整数[]`
    TExprPtr size;        // capacity expression when hasSize
};

struct TTypeRef {
    // Dotted base name, e.g. `文本`, `安卓环境`, `集合` (generic args below).
    std::string name;
    std::vector<TTypeRef> genericArgs; // `集合<文本>`, `容器<T, U = 文本>`
    std::vector<TArrayDim> arrayDims; // `整数[]`, `整数[10]`
    bool nullable = false;            // trailing `?` in a declaration
    TNodePos pos;
};

// ---------------------------------------------------------------------------
// Annotations (generic carrier: name + args + position)
// ---------------------------------------------------------------------------

struct TAnnotationArg {
    // Empty for a positional argument; otherwise the named-parameter name
    // (`节点="application"` -> name "节点").
    std::string name;
    // True when the key was written `$name` (parent-layout property in a
    // @组件配置 table, e.g. `$权重=1`).
    bool isParentLayoutProp = false;
    TExprPtr value;
    TNodePos pos;
};

// One chained suffix on an annotation, e.g. `.仅编译` in
// `@外部依赖库("...").仅编译` or `.节点("")` in
// `@附加清单("...").节点("")` (user decisions 2026-12-11: the
// `不打包=真` named-arg form of @外部依赖库 is void; the chained form
// is the accepted spelling, and both `节点="..."` and `.节点("")`
// forms of @附加清单 are accepted).
struct TAnnotationChain {
    std::string name;
    std::vector<TAnnotationArg> args;
    TNodePos pos;
};

struct TAnnotation {
    // Dotted annotation name, e.g. `静态`, `指代类`, `安卓资源.图片`.
    std::string name;
    std::vector<TAnnotationArg> args;
    // Chained suffixes, in order (usually zero or one).
    std::vector<TAnnotationChain> chain;
    TNodePos pos;
};

// ---------------------------------------------------------------------------
// Expressions (.t)
// ---------------------------------------------------------------------------

struct TStmt;
using TStmtPtr = std::shared_ptr<TStmt>;

struct TParam {
    std::string name;
    bool hasType = false;
    TTypeRef type;
    bool hasDefault = false;
    TExprPtr defaultExpr;
    TNodePos pos;
};

enum class TExprKind {
    Literal,    // int/long/float/double/char/string/long-string/bool/null
    Name,       // dotted name: variable, type, member, constant
    This,       // 本对象
    Super,      // 父对象
    Field,      // obj.field
    Call,       // f(args) / obj.m(args); empty-hole args allowed
    Index,      // a[i]
    ArrayLiteral, // {1, 2, 3}
    Table,      // {宽度=-1, 高度=-2} (annotation property table)
    Tuple,      // (a, b) — parenthesised comma list
    Create,     // 创建 类型 / 创建 类型()
    Cast,       // expr : Type
    Belongs,    // expr 属于 Type
    Assign,     // lhs = rhs
    Swap,       // lhs <=> rhs
    Binary,     // == != < > <= >= ? + - * / % & | ^ && || 且 或
    Unary,      // prefix + - !
    Await,      // 等待 调用
    Return,     // 返回 [expr] in expression position (single-line method)
    BreakLoop,  // 退出循环 in expression position (rare)
    ContinueLoop, // 跳过循环 in expression position (rare)
    Code,       // `code ...` in value position (one Java expression)
    Closure,    // 方法(params) [: T] ... 结束 方法 (anonymous method;
                // web-only extension, .t/结绳 has no closure syntax)
    TypeName,   // a type written where an expression is expected
                // (annotation argument, e.g. `@常量类型(集合<文本>)`)
};

enum class TLiteralKind {
    Int, Long, Float, Double, Char, String, LongString, Bool, Null
};

struct TCallArg {
    bool isHole = false; // empty slot: `f(, 300)` — no expression
    TExprPtr expr;
    TNodePos pos;
};

struct TTableEntry {
    std::string name;
    bool isParentLayoutProp = false; // `$权重=1`
    TExprPtr value;
    TNodePos pos;
};

// Forward declaration for the Java expression AST (defined below).
struct TJExpr;
using TJExprPtr = std::shared_ptr<TJExpr>;

struct TExpr {
    TExprKind kind = TExprKind::Name;
    TNodePos pos;

    // Literal: kind + raw text (as written) + decoded value.
    TLiteralKind literalKind = TLiteralKind::Int;
    std::string literalText;  // raw source text, e.g. `0xFF`, `"a\nb"`
    std::string literalValue; // decoded value (strings/chars unescaped)

    // Name / Field: dotted name (Name) or field name (Field).
    std::string name;
    // Field / Call / Index / Cast / Belongs / Unary / Binary / Assign /
    // Swap / Await / Return: the object / callee / operand / left side.
    TExprPtr object;
    // Call: arguments. Index: object[index] is in `index`.
    // Binary/Assign/Swap: right side. Cast/Belongs: the type is in `type`.
    // ArrayLiteral/Table/Tuple: elements in `elements` / `tableEntries`.
    TExprPtr rhs;
    TExprPtr index;
    std::vector<TCallArg> args;
    std::vector<TExprPtr> elements;
    std::vector<TTableEntry> tableEntries;
    // Unary/Binary: operator text as written (`+`, `==`, `或`, `且`, ...).
    std::string op;
    // Create / Cast / Belongs: the type operand.
    TTypeRef type;
    // Create: whether `()` was written (`创建 类型()` vs `创建 类型`).
    bool hasParens = false;
    // True when the node was written parenthesised `(expr)`
    // (the node itself is kept, pos widened over the parens).
    // The TD-W-101 cast-precedence warning reads it: an
    // explicitly parenthesised cast operand stays silent.
    bool parenthesised = false;
    // Code: the parsed Java expression (value position).
    TJExprPtr javaExpr;
    // Code: raw Java source text of the `code ...` span (diagnostics).
    std::string javaRawText;
    // Closure: parameters, optional return type, statement body
    // (single-expression form rides as one Return statement).
    std::vector<TParam> closureParams;
    bool closureHasReturnType = false;
    TTypeRef closureReturnType;
    std::vector<TStmtPtr> closureBody;
};

// ---------------------------------------------------------------------------
// Statements (.t)
// ---------------------------------------------------------------------------

struct TJStmt;
using TJStmtPtr = std::shared_ptr<TJStmt>;

struct TFieldDecl {
    std::vector<TAnnotation> annotations;
    bool isConst = false; // 常量 vs 变量
    std::string name;
    bool hasType = false;
    TTypeRef type;
    bool hasInit = false;
    TExprPtr init;
    TNodePos pos;
};

struct TIfBranch {
    TExprPtr cond;
    std::vector<TStmtPtr> stmts;
    TNodePos pos;
};

struct TMatchCase {
    std::vector<TExprPtr> matches; // `是 1, 2` — one or more match exprs
    std::vector<TStmtPtr> stmts;
    TNodePos pos;
};

enum class TLoopKind {
    Count,   // 循环(i, 0, 10[, 2]) — var, start?, end, step?
    ForEach, // 循环(列表 -> 项) / 循环(映射 -> 键, 值)
    While,   // 循环(条件)
};

struct TLoopForm {
    TLoopKind kind = TLoopKind::While;
    // Count: loop variable name.
    std::string varName;
    // Count: start (absent => 0), end, step (absent => 1).
    TExprPtr start;
    TExprPtr end;
    TExprPtr step;
    // ForEach: iterable expression; valueVar / keyVar (keyVar empty for
    // single-variable traversal).
    TExprPtr iterable;
    std::string valueVar;
    std::string keyVar;
    // While: condition.
    TExprPtr cond;
};

enum class TStmtKind {
    VarDecl,    // 变量 / 常量 (local; TFieldDecl shape)
    ExprStmt,   // expression statement (call, assignment, ...)
    Return,     // 返回 [expr]
    If,         // 如果 ... [则] ... [否则 cond] ... [否则] ... 结束 如果
    Match,      // 假如 值 是 ... [否则] ... 结束 假如
    Loop,       // 循环(...) ... 结束 循环
    BreakLoop,  // 退出循环
    ContinueLoop, // 跳过循环
    EventBlock, // local 事件 block (statement position)
    CodeBlock,  // @code ... @end (block form)
    CodeStmt,   // code ...; (single-line form, one line, >= 1 statement)
    Try,        // 尝试 ... [捕获(名 : 异常) ...] [最终 ...] 结束 尝试
                // (web-only extension; .t/结绳 has no try syntax,
                // exceptions there ride @code Java try/catch)
    Throw,      // 抛出 <表达式> (web-only extension, see Try)
    UnsubscribeEvent, // 取消订阅事件() / 取消订阅事件 <变量>
                // (web-only extension, symmetric to 订阅事件)
    SubscribeEvent, // 订阅事件() / 订阅事件 <变量> — kept distinct:
                    // lowering inserts the subscription logic at
                    // this point (T-05)
};

struct TStmt {
    TStmtKind kind = TStmtKind::ExprStmt;
    TNodePos pos;
    // VarDecl:
    TFieldDecl field;
    // ExprStmt / Return:
    TExprPtr expr;
    // If:
    TExprPtr cond;
    std::vector<TStmtPtr> thenStmts;
    std::vector<TIfBranch> elseIfs; // `否则 <cond>` branches
    bool hasElse = false;
    std::vector<TStmtPtr> elseStmts;
    // Match:
    TExprPtr matchValue;
    std::vector<TMatchCase> cases;
    // Loop:
    TLoopForm loop;
    std::vector<TStmtPtr> body;
    // EventBlock:
    std::shared_ptr<struct TEventBlock> eventBlock;
    // CodeBlock / CodeStmt: parsed Java statements.
    std::vector<TJStmtPtr> javaStmts;
    // CodeBlock: optional @code(marker) text, empty when unmarked.
    std::string javaMarker;
    // CodeBlock / CodeStmt: raw Java source text (diagnostics).
    std::string javaRawText;
    // SubscribeEvent: target variables of `订阅事件 <变量>`
    // (tiecode SubscribeEventTree.vars, "要订阅事件的变量");
    // empty for the documented `订阅事件()` form, which subscribes
    // every handler of the current class.
    std::vector<std::string> subscribeTargets;
    // Try: try body in `body`; catch variable/type/body and
    // finally body below. Throw: thrown expression in `expr`.
    bool hasCatch = false;
    std::string catchName;
    bool catchHasType = false;
    TTypeRef catchType;
    std::vector<TStmtPtr> catchBody;
    bool hasFinally = false;
    std::vector<TStmtPtr> finallyBody;
};

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------

struct TGenericParam {
    std::string name;
    bool hasDefault = false;
    TTypeRef defaultType;
    TNodePos pos;
};

enum class TMethodBodyKind {
    Block,       // 语句 ... 结束 方法
    SingleExpr,  // 方法 名(...): T = 表达式
    SingleCode,  // 方法 名(...): T = code ...
    Placeholder, // 方法 名(...): T = ... (prohibited output)
};

struct TMethodDecl {
    std::vector<TAnnotation> annotations;
    std::string name; // method name, or the operator text for overloads
    bool isOperator = false; // name is an operator (`=`, `+`, `==`, `[]`, ...)
    std::vector<TParam> params;
    bool hasReturnType = false;
    TTypeRef returnType;
    TMethodBodyKind bodyKind = TMethodBodyKind::Block;
    std::vector<TStmtPtr> body; // Block
    TExprPtr singleExpr;        // SingleExpr
    TJExprPtr singleCode;       // SingleCode (parsed Java expression)
    std::string singleCodeRaw;  // SingleCode raw text
    TNodePos pos;
};

enum class TPropertyKind { Read, Write };

struct TPropertyDecl {
    std::vector<TAnnotation> annotations;
    TPropertyKind kind = TPropertyKind::Read;
    std::string name;
    // Read: no params, has return type. Write: one param, no return type.
    std::vector<TParam> params;
    bool hasReturnType = false;
    TTypeRef returnType;
    std::vector<TStmtPtr> body;
    TNodePos pos;
};

struct TEventDecl {
    std::vector<TAnnotation> annotations;
    std::string name;
    std::vector<TParam> params;
    bool hasReturnType = false;
    TTypeRef returnType;
    TNodePos pos;
};

struct TEventBlock {
    std::vector<TAnnotation> annotations;
    // Event object expression (variable, field access, or class name).
    // TENTATIVE: kept as a general expression; T-05's lowering decides the
    // receiver convention for non-`本对象` targets (U-05-2 open).
    TExprPtr target;
    std::string eventName; // after the `:` in `事件 对象:事件名(...)`
    std::vector<TParam> params;
    bool hasReturnType = false;
    TTypeRef returnType;
    std::vector<TStmtPtr> body;
    TNodePos pos;
};

enum class TMemberKind {
    Field,      // 变量 / 常量
    Method,     // 方法
    Property,   // 属性读 / 属性写
    EventDecl,  // 定义事件
    EventBlock, // 事件 ... 结束 事件
    CodeBlock,  // @code ... @end at class level
};

struct TMember {
    TMemberKind kind = TMemberKind::Field;
    TFieldDecl field;
    TMethodDecl method;
    TPropertyDecl property;
    TEventDecl eventDecl;
    TEventBlock eventBlock;
    // CodeBlock: parsed Java statements (+ optional marker).
    std::vector<TJStmtPtr> javaStmts;
    std::string javaMarker;
    std::string javaRawText;
    std::vector<TAnnotation> annotations; // annotations on a CodeBlock member
    TNodePos pos;
};

struct TClassDecl {
    std::vector<TAnnotation> annotations;
    std::string name;
    std::vector<TGenericParam> genericParams;
    bool hasBase = false;
    // Single inheritance only (`类 子类: 父类`).
    // TENTATIVE: the base is a full type reference; whether a generic base
    // (`类 子: 父<文本>`) is meaningful is a lowering question (T-03).
    TTypeRef base;
    // Members in declaration order.
    std::vector<TMember> members;
    TNodePos pos;
    // P6 program-level lowering: the file this class was parsed from.
    // A merged program keeps per-class provenance so diagnostics and
    // TD-F-301 notes name the right file. Stamped by parseTFile.
    std::string sourceFile;
};

// Whole-file program. This definition completes the forward declaration in
// src/ir/t_lowering_spec.h; the name and namespace must not change.
struct TProgram {
    std::string sourceFile;
    // P6 batch 2: annotations written before the 包名 declaration
    // (e.g. @输出名("com.google.component") in
    // 组件/安卓_窗口组件基础类.t) are package-level annotations;
    // lowering records them against the package name, never drops
    // them silently.
    std::vector<TAnnotation> packageAnnotations;
    // Empty when the file has no 包名 declaration.
    std::string packageName;
    std::vector<TClassDecl> classes;
    // Non-fatal parse warnings, note-shaped strings
    // ("TD-W-101 ... at <file>:<line>:<col> (...)") so the
    // build's notes channel surfaces them as text warnings
    // and --diagnostics-json warnings with code/file/line.
    std::vector<std::string> warnings;
    TNodePos pos;
};

// ---------------------------------------------------------------------------
// Java @code AST (scheme-A subset; produced by t_code_a.*)
// ---------------------------------------------------------------------------

struct TJTypeRef {
    // Dotted name, e.g. `String`, `android.graphics.Color`, `int`.
    // P6 batch 2: also `#ncls<集合<模板类型1>>` / `#cls<可视化组件>` /
    // `#类型` hash types (the whole hash form rides in `name`), and
    // `?` for a wildcard generic argument (bound below).
    std::string name;
    std::vector<TJTypeRef> genericArgs; // `Map<String, Integer>`
    int arrayDims = 0; // `int[][]` -> 2
    // Wildcard bound: "" (plain `?` or not a wildcard), "extends" or
    // "super"; the bound type is genericArgs[0] when present.
    std::string wildcardBound;
    TNodePos pos;
};

enum class TJRefKind {
    This, // #this
    Name, // #名称
    Cls,  // #cls<类型> — target-platform class name
    NCls, // #ncls<类型> — native class name
    Mem,  // #mem<表达式> — member reference
    Expr, // #expr<表达式>
    Get,  // #get<属性>
    Set,  // #set<属性>
    Sys,  // #sys<line|source|main_pkg|time>
    Error, // #错误<码|信息> (catch-block error reference, tiecc W2)
};

enum class TJExprKind {
    Literal,  // numbers / strings / chars / true / false / null
    Ident,
    This,
    Super,
    Ref,        // #... (see TJRefKind)
    Field,      // obj.field
    Call,       // f(args) / obj.m(args)
    Index,      // a[i]
    New,        // new Type(args) [anonymous class body optional]
    NewArray,   // new int[3] / new int[]{...} / new int[2][3]
    ArrayInit,  // {1, 2, 3}
    Cast,       // (Type) expr
    Unary,      // prefix + - ! ~ ++ -- ; postfix ++ --
    Binary,     // == != < > <= >= + - * / % & | ^ && || << >> >>>
    Ternary,    // cond ? a : b
    Assign,     // = += -= *= /= %= &= |= ^= <<= >>= >>>= (last three are
                // rejected by the parser; kept for the diagnostic path)
    Lambda,     // (params) -> expr | (params) -> { stmts }
    MethodRef,  // String[]::new / String::valueOf (P6 batch 2)
    Paren,      // (expr)
};

struct TJExpr {
    TJExprKind kind = TJExprKind::Ident;
    TNodePos pos;
    std::string literalText; // Literal: raw text as written
    std::string literalKind; // Literal: "int" | "long" | "float" | "double"
                             // | "string" | "char" | "bool" | "null"
    std::string name;        // Ident / Field: name
    TJRefKind refKind = TJRefKind::Name; // Ref
    std::string refText;     // Ref: name / type text / sys key
    TJExprPtr refInner;      // Ref Mem/Expr: inner expression
    TJExprPtr object;        // Field / Call / Index / Unary operand
    std::vector<TJExprPtr> args; // Call / New arguments
    TJExprPtr index;         // Index
    TJTypeRef type;          // New / NewArray / Cast
    std::vector<TJExprPtr> arraySizes; // NewArray: size exprs per dimension
    std::vector<TJExprPtr> arrayInit;  // NewArray / ArrayInit elements
    std::string op;          // Unary / Binary / Assign operator text
    bool isPostfix = false;  // Unary ++ / -- after the operand
    TJExprPtr lhs;           // Binary / Assign / Ternary condition
    TJExprPtr rhs;           // Binary / Assign right side
    TJExprPtr ternaryElse;   // Ternary else branch
    // Lambda: parameters (type may be absent) + body (expression or block).
    std::vector<std::pair<std::string, std::string>> lambdaParams; // (type, name)
    TJExprPtr lambdaExpr;
    TJStmtPtr lambdaBlock;
    // New with an anonymous class body: method declarations
    // (scheme A originally: one method, one nesting level; P6 third
    // segment accepts several methods plus fields/initializers,
    // which ride in anonMembers as Member statements).
    std::vector<struct TJAnonMethod> anonMethods;
    std::vector<TJStmtPtr> anonMembers;
};

struct TJParam {
    bool isFinal = false;
    TJTypeRef type;
    bool isVarArgs = false; // `String... args`
    std::string name;
    TNodePos pos;
};

struct TJAnonMethod {
    // P6 batch 2: annotations before the method (@Override).
    std::vector<std::string> annotations;
    std::vector<std::string> modifiers;
    bool hasReturnType = false;
    TJTypeRef returnType;
    std::string name;
    std::vector<TJParam> params;
    TJStmtPtr body; // always a block
    TNodePos pos;
};

enum class TJStmtKind {
    Block,
    VarDecl, // [final] Type name [= init] [, ...] ;
    ExprStmt,
    Return,
    If,
    For,     // classic and enhanced
    While,
    DoWhile,
    Try,     // try { } catch (T e) { } [finally { }]
    Throw,
    Break,
    Continue,
    Empty,   // lone `;`
    Fragment, // split-@code try fragment (P6 batch 2): `try {` alone
              // in one @code block, the matching `} catch (...) {...}`
              // in a later one, .t statements between
    Member,  // class-member fragment (P6 third segment, S4-AT-7 (a)):
             // field / method / constructor / nested type / initializer
             // declaration inside @code; payload in TJStmt::member
    Switch,  // switch (expr) { case ...: ... default: ... }
    Synchronized, // synchronized (expr) { ... }
    Assert,  // assert expr [: expr] ;
};

struct TJVarDeclarator {
    std::string name;
    int arrayDims = 0; // `int x[]` declarator dims
    bool hasInit = false;
    TJExprPtr init;
    TNodePos pos;
};

// One class-member fragment declared inside @code (S4-AT-7 (a),
// P6 third segment). The Java text itself stays registered verbatim
// in the enclosing block's binding record; this node carries the
// parsed signature so lowering can inject the member into the class
// model (field storage / method signature) and record a
// binding:code-member entry. Bodies parse as ordinary statement
// blocks; @code degradation to real code remains P7 work.
enum class TJMemberKind {
    Field,       // [modifiers] Type name [= init] [, ...] ;
    Method,      // [modifiers] [<T>] Type name(params) [throws ...] [{...}|;]
    Constructor, // [modifiers] Name(params) [throws ...] { ... }
    NestedClass, // [modifiers] class/interface/enum Name [extends/implements]
    StaticInit,  // static { ... }
    InstanceInit // { ... }
};

struct TJMemberDecl {
    TJMemberKind kind = TJMemberKind::Field;
    std::vector<std::string> annotations; // @Override etc., args dropped
    std::vector<std::string> modifiers;   // public/static/final/...
    std::vector<std::string> genericParams; // <T, U> on method/class
    // P7g: first bound of each generic parameter, parallel to
    // genericParams ("" = unbounded, erasure Object; a bound's
    // erasure is the bound type, JLS 4.6). Only the first bound
    // matters for erasure; further `&` bounds are not kept.
    std::vector<std::string> genericBounds;
    // Field: the field type. Method: the return type. NestedClass:
    // unused (extends/implements below).
    bool hasType = false;
    TJTypeRef type;
    // Field: first declarator name (all declarators in `declarators`).
    // Method/constructor/nested: the declared name. Constructor names
    // written `#cls<提示框>` keep that whole hash form here.
    std::string name;
    std::vector<TJVarDeclarator> declarators; // Field only
    std::vector<TJParam> params;              // Method/Constructor
    std::vector<std::string> throwsTypes;     // Method/Constructor
    bool hasBody = false;                     // false: `;` (abstract)
    TJStmtPtr body;                           // block, when hasBody
    // NestedClass: `class` / `interface` / `enum` / `@interface`,
    // the extends type ("" when none), implements types, enum
    // constants, and the members declared inside.
    std::string nestedKind;
    std::string extendsType;
    std::vector<std::string> implementsTypes;
    std::vector<std::string> enumConstants;
    // P7d: enum constant constructor arguments and constant-
    // specific class bodies, parallel to enumConstants (empty
    // entry = none). Kept so enum generation is faithful or
    // fails by name, never silently drops arguments.
    std::vector<std::vector<TJExprPtr>> enumConstantArgs;
    std::vector<std::vector<TJMemberDecl>> enumConstantBodies;
    std::vector<TJMemberDecl> nestedMembers;
    TNodePos pos;
};

struct TJCatch {
    TJTypeRef type;
    // Multi-catch `catch (A | B e)`: the extra types after `|`
    // (P6 third segment); `type` holds the first.
    std::vector<TJTypeRef> extraTypes;
    std::string name;
    TJStmtPtr body; // always a block
    TNodePos pos;
};

// One switch label group: `case expr:` / `default:` plus the
// statements under it (fallthrough groups have no statements).
struct TJSwitchCase {
    bool isDefault = false;
    TJExprPtr label; // case expression, absent for default
    std::vector<TJStmtPtr> stmts;
    TNodePos pos;
};

struct TJStmt {
    TJStmtKind kind = TJStmtKind::Empty;
    TNodePos pos;
    // Fragment: "try-open" / "catch-close" / "finally-close" /
    // "close" (a lone `}` closing a split try/finally).
    std::string fragmentKind;
    std::vector<TJStmtPtr> stmts; // Block
    // VarDecl:
    bool isFinal = false;
    bool isVar = false; // `var` — type inferred from the initializer
    TJTypeRef varType;
    std::vector<TJVarDeclarator> declarators;
    // ExprStmt / Return / Throw:
    TJExprPtr expr;
    // If:
    TJExprPtr cond;
    TJStmtPtr thenBranch;
    std::vector<std::pair<TJExprPtr, TJStmtPtr>> elseIfs;
    bool hasElse = false;
    TJStmtPtr elseBranch;
    // For: classic (inits/cond/updates) or enhanced (enhancedVar/iterable).
    bool isEnhanced = false;
    std::vector<TJStmtPtr> inits;
    TJExprPtr forCond;
    std::vector<TJStmtPtr> updates;
    TJStmtPtr enhancedVar; // a VarDecl statement holding one declarator
    TJExprPtr iterable;
    // While / DoWhile / For body:
    TJStmtPtr body;
    // Try:
    TJStmtPtr tryBody;
    std::vector<TJCatch> catches;
    bool hasFinally = false;
    TJStmtPtr finallyBody;
    // Try-with-resources (P6 third segment): the resource
    // declarations `try (Type name = init; ...)` as VarDecl
    // statements (a bare resource expression rides as ExprStmt).
    std::vector<TJStmtPtr> resources;
    // Member: the parsed member fragment.
    TJMemberDecl member;
    // Block annotations written before this statement/declaration
    // (`@Override`, `@SuppressWarnings(...)`); argument text is not
    // kept, the raw Java stays in the block binding record.
    std::vector<std::string> annotations;
    // Switch: selector in `expr`, label groups below.
    std::vector<TJSwitchCase> switchCases;
    // Break/Continue: optional label text ("" when unlabeled). The
    // TJ -> DEX compiler rejects labeled forms by name rather than
    // silently treating them as unlabeled.
    std::string label;
    // Assert: condition in `expr`, optional message in `cond`.
};

} // namespace aster
