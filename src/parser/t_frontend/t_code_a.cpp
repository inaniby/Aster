// @code scheme-A subset parser — implementation. See t_code_a.h for the
// accept/reject rules. Mirrors tiecc's code_a.cpp statement forms,
// adapted to the .t token kinds and the TJ* AST. P6 third segment
// (S4-AT-7 (a)): class-member fragments parse into TJMemberDecl nodes
// instead of failing TD-F-504.
#include "parser/t_frontend/t_code_a.h"

#include <utility>

namespace aster {
namespace tfrontend {

namespace {

const char* kUnsupportedSuffix =
    "，该 Java 形态不在方案 A 子集内，请改用绑定声明 + 结绳代码";

bool isJavaModifier(std::string_view text) {
    static const char* kWords[] = {
        "public", "private", "protected", "static", "final",
        "abstract", "synchronized", "native", "transient",
        "volatile", "strictfp",
    };
    for (const char* w : kWords)
        if (text == w) return true;
    return false;
}

bool isIdentTok(const TToken& t) { return t.kind == TTokenKind::Ident; }
bool isIdentText(const TToken& t, const char* text) {
    return t.kind == TTokenKind::Ident && t.text == text;
}

TNodePos posOf(const TToken& t) {
    TNodePos p;
    p.line = t.line();
    p.column = t.column();
    p.endLine = t.line();
    p.endColumn = t.column();
    return p;
}

// Number of Unicode code points in a UTF-8 string.
std::size_t utf8CodePointLength(std::string_view text) {
    std::size_t n = 0;
    for (unsigned char c : text)
        if ((c & 0xC0) != 0x80) ++n;
    return n;
}

TNodePos rangeFrom(const TToken& first, const TToken& last) {
    TNodePos p;
    p.line = first.line();
    p.column = first.column();
    p.endLine = last.line();
    // End column: last token's start column + its width in code points.
    p.endColumn = last.column() +
                  static_cast<unsigned>(utf8CodePointLength(last.text));
    return p;
}

TNodePos rangeFromPos(const TSourcePos& first, const TToken& last) {
    TNodePos p;
    p.line = first.line;
    p.column = first.column;
    p.endLine = last.line();
    p.endColumn = last.column() +
                  static_cast<unsigned>(utf8CodePointLength(last.text));
    return p;
}

// Pushback queue for synthetic `>` tokens from `>>`
// splits (2026-12-20 energy6): std::deque allocated its
// map on first push and on every speculative-cursor copy
// (saveCursor runs per declaration lookahead, usually
// with an empty queue). A vector plus a head index is
// allocation-free while empty and copies nothing then;
// depth is a handful of `>` at most.
struct PushbackTokens {
    std::vector<TToken> buf;
    std::size_t head = 0;
    bool empty() const { return head >= buf.size(); }
    std::size_t size() const { return buf.size() - head; }
    const TToken& front() const { return buf[head]; }
    TToken& front() { return buf[head]; }
    const TToken& operator[](std::size_t k) const {
        return buf[head + k];
    }
    void push_back(TToken&& tok) {
        if (head == buf.size() && head > 0) {
            buf.clear();
            head = 0;
        }
        buf.push_back(std::move(tok));
    }
    void pop_front() {
        if (++head >= buf.size()) {
            buf.clear();
            head = 0;
        }
    }
    void clear() {
        buf.clear();
        head = 0;
    }
};

class CodeAParser {
public:
    CodeAParser(const TToken* tokens, std::size_t count,
                const std::string& source, const TNodePos& whole,
                bool memberContext = false)
        : toks_(tokens), tokCount_(count), source_(source),
          whole_(whole), memberContext_(memberContext) {}

    std::vector<TJStmtPtr> parseStatementList() {
        std::vector<TJStmtPtr> out;
        // Same reserve as parseStatementListUntilRBrace
        // (energy7): this top-level slice list grew
        // 1->2->4->8 per @code block.
        if (!atEnd()) out.reserve(8);
        while (!atEnd()) {
            if (check(TTokenKind::Semicolon)) {
                advance();
                continue;
            }
            // P6 batch 2 split-@code try: a slice may open with the
            // closing half `} catch (...) { ... }` / `} finally {...}`
            // whose `try {` sat in an earlier @code block with .t
            // statements between (Java/JVM_反射.t 设置字段值). Only at
            // the top level of a slice, never inside a block. P6 third
            // segment: the same closing shape covers split anonymous
            // classes / lambdas (`} });`).
            if (check(TTokenKind::RBrace)) {
                out.push_back(parseTryCloseFragment());
                continue;
            }
            try {
                TJStmtPtr stmt = memberContext_ ? parseMemberOrStatement()
                                                : parseStatement();
                if (stmt) out.push_back(std::move(stmt));
            } catch (const TParseError& e) {
                // Split-@code open fragment: the slice ends inside an
                // unclosed construct whose body is .t code, closed by
                // a later @code slice (e.g. Java/JVM_多线程.t
                // `execute(new Runnable() { @Override public void
                // run() {`). The whole slice stays registered verbatim
                // in the block binding record; this fragment node only
                // marks the shape, exactly like the split-try
                // fragments. A balanced slice that fails to parse is
                // a real error and rethrows.
                if (!looksLikeSplitOpen(e)) throw;
                auto frag = makeTNode<TJStmt>();
                frag->kind = TJStmtKind::Fragment;
                frag->fragmentKind = "split-open";
                frag->pos = whole_;
                out.push_back(std::move(frag));
                pos_ = tokCount_;
                pushed_.clear();
            }
        }
        return out;
    }

    // True when the parse failure is the slice running out inside an
    // unclosed construct: net-positive brace balance over the whole
    // slice, or an unclosed-block error after consuming to the end.
    bool looksLikeSplitOpen(const TParseError& e) {
        if (e.code() != "TD-F-201") return false;
        int braces = 0;
        for (std::size_t ti = 0; ti < tokCount_; ++ti) {
            if (toks_[ti].kind == TTokenKind::LBrace) ++braces;
            else if (toks_[ti].kind == TTokenKind::RBrace) --braces;
        }
        if (braces > 0) return true;
        return atEnd() &&
               e.message().find("未闭合") != std::string::npos;
    }

    // `} catch (T e) { ... }` (possibly repeated catches, optional
    // finally), `} finally { ... }`, or a lone `}` closing a split
    // try/finally. The bodies parse as ordinary blocks; the whole
    // fragment lowers as part of its @code placeholder (P7), exactly
    // like the matching try-open fragment.
    TJStmtPtr parseTryCloseFragment() {
        TToken begin = advance(); // }
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Fragment;
        stmt->fragmentKind = "close";
        bool any = false;
        while (isCurIdent("catch")) {
            any = true;
            stmt->fragmentKind = "catch-close";
            advance(); // catch
            expect(TTokenKind::LParen, "(");
            stmt->catches.emplace_back();
            TJCatch& c = stmt->catches.back();
            c.pos = posOf(current());
            parseType(c.type);
            while (check(TTokenKind::Pipe)) {
                advance(); // |
                c.extraTypes.emplace_back();
                parseType(c.extraTypes.back());
            }
            c.name = expectIdent("catch 参数名").text;
            expect(TTokenKind::RParen, ")");
            // `} catch (...) {` at slice end: the body is .t code and
            // a later @code slice carries the closing `}`.
            if (check(TTokenKind::LBrace) &&
                pos_ + 1 >= tokCount_ && pushed_.empty()) {
                advance(); // {
                stmt->pos = rangeFrom(begin, prev());
                return stmt;
            }
            c.body = parseBlock();
        }
        if (isCurIdent("finally")) {
            advance(); // finally
            stmt->hasFinally = true;
            if (!any) stmt->fragmentKind = "finally-close";
            if (check(TTokenKind::LBrace) &&
                pos_ + 1 >= tokCount_ && pushed_.empty()) {
                advance(); // {
                stmt->pos = rangeFrom(begin, prev());
                return stmt;
            }
            stmt->finallyBody = parseBlock();
        }
        // P6 third segment split-close continuations: `} });`
        // closing a split anonymous class / lambda, `} else { ... }`
        // closing a split if. Consume the continuation tokens (the
        // raw text stays in the block binding record); a following
        // ordinary statement is left for the caller.
        if (isCurIdent("else")) {
            advance(); // else
            stmt->fragmentKind = "else-close";
            stmt->hasElse = true;
            if (isCurIdent("if")) {
                advance(); // if
                expect(TTokenKind::LParen, "(");
                stmt->cond = parseExpression();
                expect(TTokenKind::RParen, ")");
            }
            if (check(TTokenKind::LBrace) &&
                pos_ + 1 >= tokCount_ && pushed_.empty()) {
                advance(); // { — body is .t code, closed later
            } else {
                stmt->elseBranch = parseBlockOrSingle();
            }
        } else {
            int depth = 0;
            bool consumed = false;
            while (!atEnd()) {
                TTokenKind k = current().kind;
                if (k == TTokenKind::RBrace && depth == 0) {
                    advance();
                    consumed = true;
                    continue;
                }
                if (k == TTokenKind::RParen ||
                    k == TTokenKind::RBracket) {
                    advance();
                    consumed = true;
                    if (depth > 0) --depth;
                    continue;
                }
                if (k == TTokenKind::LParen ||
                    k == TTokenKind::LBracket) {
                    advance();
                    consumed = true;
                    ++depth;
                    continue;
                }
                if ((k == TTokenKind::Dot || k == TTokenKind::Comma) &&
                    depth == 0) {
                    // `.method(...)` / `, arg)` continuation: consume
                    // through the closing paren/semicolon below.
                    advance();
                    consumed = true;
                    continue;
                }
                if (k == TTokenKind::Semicolon && depth == 0) {
                    advance();
                    consumed = true;
                    break;
                }
                if (consumed && depth > 0) {
                    // Argument tokens inside the continuation parens.
                    advance();
                    continue;
                }
                break;
            }
            if (consumed && !any && !stmt->hasFinally)
                stmt->fragmentKind = "close-continuation";
        }
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJExprPtr parseSingleExpr() {
        if (atEnd())
            fail("TD-F-201", "行内 code 后无内容", whole_);
        TJExprPtr expr = parseExpression();
        if (!atEnd() && !check(TTokenKind::Semicolon))
            failAtCurrent("TD-F-201", "行内 code 后有多余内容");
        return expr;
    }

    // Parse statements until `}` (not consumed) or end of slice.
    std::vector<TJStmtPtr> parseStatementListUntilRBrace() {
        std::vector<TJStmtPtr> out;
        if (!atEnd() && !check(TTokenKind::RBrace)) out.reserve(8);
        while (!atEnd() && !check(TTokenKind::RBrace)) {
            if (check(TTokenKind::Semicolon)) {
                advance();
                continue;
            }
            TJStmtPtr stmt = parseStatement();
            if (stmt) out.push_back(std::move(stmt));
        }
        return out;
    }

private:
    const TToken* toks_;  // view; caller owns the tokens
    std::size_t tokCount_;
    const std::string& source_;
    TNodePos whole_;
    std::size_t pos_ = 0;
    PushbackTokens pushed_; // pushback (synthetic `>` from `>>` splits)
    TToken lastConsumed_;
    std::size_t lastIdx_ = 0;
    bool hasLast_ = false;
    int loopDepth_ = 0;
    int switchDepth_ = 0;
    bool memberContext_ = false; // class-level @code: members on top
    int anonLambdaDepth_ = 0; // anonymous-class / lambda nesting level

    // -- cursor ------------------------------------------------------------
    bool atEnd() const {
        return pushed_.empty() && pos_ >= tokCount_;
    }
    const TToken& current() {
        if (!pushed_.empty()) return pushed_.front();
        return toks_[pos_];
    }
    const TToken& peekAt(std::size_t k) {
        if (k < pushed_.size()) return pushed_[k];
        std::size_t idx = pos_ + (k - pushed_.size());
        if (idx >= tokCount_) return toks_[tokCount_ - 1];
        return toks_[idx];
    }
    // Reference into lastConsumed_ (2026-12-19 energy2): the
    // by-value form copied both token strings twice per advance
    // (into t, into lastConsumed_, out by value). Callers that
    // hold a token across further advances copy explicitly.
    const TToken& advance() {
        hasLast_ = true;
        if (!pushed_.empty()) {
            lastConsumed_ = std::move(pushed_.front());
            pushed_.pop_front();
            lastIdx_ = tokCount_; // sentinel: in lastConsumed_
            return lastConsumed_;
        }
        lastIdx_ = pos_++;
        return toks_[lastIdx_];
    }
    bool check(TTokenKind kind) { return !atEnd() && current().kind == kind; }
    bool match(TTokenKind kind) {
        if (!check(kind)) return false;
        advance();
        return true;
    }
    bool isCurIdent(const char* text) {
        return !atEnd() && isIdentText(current(), text);
    }
    const TToken& prev() {
        if (hasLast_)
            return lastIdx_ < tokCount_ ? toks_[lastIdx_]
                                           : lastConsumed_;
        return toks_[0];
    }

    // -- diagnostics -------------------------------------------------------
    [[noreturn]] void fail(const std::string& code, const std::string& msg,
                           const TNodePos& pos) {
        throw TParseError(code, msg, pos.line, pos.column, pos.endLine,
                          pos.endColumn);
    }
    [[noreturn]] void failAtCurrent(const std::string& code,
                                    const std::string& msg) {
        if (atEnd()) fail(code, msg, whole_);
        const TToken& t = current();
        throw TParseError(
            code, msg, t.line(), t.column(), t.line(),
            t.column() +
                static_cast<unsigned>(utf8CodePointLength(t.text)));
    }
    [[noreturn]] void failUnsupported(const std::string& what) {
        fail("TD-F-504",
             "暂不支持：@code 的该 Java 形态不在方案 A 子集内，第 3 阶段仍"
             "不支持该形态：" +
                 what + kUnsupportedSuffix,
             whole_);
    }

    const TToken& expect(TTokenKind kind, const char* what) {
        if (!check(kind))
            failAtCurrent("TD-F-201",
                          std::string("期望 ") + what + "，实际为 " +
                              describeCurrent());
        return advance();
    }
    const TToken& expectIdent(const char* what) {
        if (atEnd() || !isIdentTok(current()))
            failAtCurrent("TD-F-201",
                          std::string("期望 ") + what + "，实际为 " +
                              describeCurrent());
        return advance();
    }
    std::string describeCurrent() {
        if (atEnd()) return "输入结束";
        return "“" + std::string(current().text) + "”";
    }

    // Slice raw source text covered by tokens [first, last] (inclusive
    // token indices into toks_).
    std::string sliceText(std::size_t first, std::size_t last) const {
        if (first > last || first >= tokCount_) return "";
        if (last >= tokCount_) last = tokCount_ - 1;
        std::size_t begin = toks_[first].pos.byteOffset;
        std::size_t end = toks_[last].pos.byteOffset + toks_[last].byteLength;
        if (begin > source_.size() || end > source_.size() || end < begin)
            return "";
        return source_.substr(begin, end - begin);
    }

    // -- statements --------------------------------------------------------
    void expectStmtEnd() {
        if (check(TTokenKind::Semicolon)) {
            advance();
            return;
        }
        if (atEnd()) return;
        if (check(TTokenKind::RBrace)) return;
        if (current().line() > prev().line()) return;
        failAtCurrent("TD-F-201", "语句后缺少 ;");
    }

    TJStmtPtr parseBlock() {
        TToken begin = expect(TTokenKind::LBrace, "{");
        std::vector<TJStmtPtr> stmts = parseStatementListUntilRBrace();
        if (atEnd())
            fail("TD-F-201", "语句块未闭合，缺少 }", posOf(begin));
        TToken end = advance(); // }
        auto block = makeTNode<TJStmt>();
        block->kind = TJStmtKind::Block;
        block->stmts = std::move(stmts);
        block->pos = rangeFrom(begin, end);
        return block;
    }

    TJStmtPtr parseBlockOrSingle() {
        if (check(TTokenKind::LBrace)) return parseBlock();
        TJStmtPtr single = parseStatement();
        auto block = makeTNode<TJStmt>();
        block->kind = TJStmtKind::Block;
        if (single) block->stmts.push_back(std::move(single));
        block->pos = single ? single->pos : posOf(current());
        return block;
    }

    // Class-level @code (memberContext): a top-level declaration is
    // a class member; anything else falls back to the statement
    // parser so a stray statement still parses (and stays visible
    // in the binding record) instead of failing the whole file.
    TJStmtPtr parseMemberOrStatement() {
        if (looksLikeMemberDecl(true)) return parseMemberStmt();
        return parseStatement();
    }

    TJStmtPtr parseMemberStmt() {
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Member;
        parseMemberDecl(stmt->member);
        stmt->annotations = stmt->member.annotations;
        stmt->pos = stmt->member.pos;
        return stmt;
    }

    TJStmtPtr parseStatement() {
        if (check(TTokenKind::Semicolon)) {
            advance();
            return nullptr; // empty statement
        }
        // Block annotations (@Override, @SuppressWarnings(...)):
        // recorded on the following member/statement, never dropped.
        if (check(TTokenKind::At) && !isAnnotationTypeDecl()) {
            std::vector<std::string> anns = parseJavaAnnotations();
            TJStmtPtr stmt = looksLikeMemberDecl() ? parseMemberStmt()
                                                   : parseStatement();
            if (stmt) {
                anns.insert(anns.end(), stmt->annotations.begin(),
                            stmt->annotations.end());
                stmt->annotations = anns;
                if (stmt->kind == TJStmtKind::Member)
                    stmt->member.annotations = anns;
            }
            return stmt;
        }
        if (check(TTokenKind::LBrace)) return parseBlock();
        if (isCurIdent("switch")) return parseSwitch();
        if (isCurIdent("synchronized") &&
            peekAt(1).kind == TTokenKind::LParen)
            return parseSynchronized();
        if (isCurIdent("assert")) return parseAssert();
        if (isCurIdent("class") || isCurIdent("interface") ||
            isCurIdent("enum") || isAnnotationTypeDecl())
            return parseMemberStmt(); // local / nested type declaration
        if (isCurIdent("package") || isCurIdent("import"))
            failUnsupported("包/导入声明不在方案 A 子集内");
        if (isCurIdent("case") || isCurIdent("default"))
            failUnsupported("case/default 只在 switch 内出现");
        if (isCurIdent("extends") || isCurIdent("implements"))
            failUnsupported("继承/实现声明只在类声明内出现");
        if (isCurIdent("if")) return parseIf();
        if (isCurIdent("for")) return parseFor();
        if (isCurIdent("while")) return parseWhile();
        if (isCurIdent("do")) return parseDoWhile();
        if (isCurIdent("try")) return parseTry();
        if (isCurIdent("return")) return parseReturn();
        if (isCurIdent("throw")) return parseThrow();
        if (isCurIdent("break") || isCurIdent("continue"))
            return parseBreakContinue();
        if (looksLikeMemberDecl()) return parseMemberStmt();
        if (looksLikeVarDecl()) {
            std::vector<TJStmtPtr> decls = parseVarDeclList();
            if (decls.size() == 1) return decls[0];
            // One VarDecl holding every declarator: wrapping in a
            // synthetic Block would scope the locals to the block
            // and lose them for the rest of the method (P7g:
            // `int clipLeft = 0, clipRight = getWidth();`).
            auto merged = decls[0];
            for (size_t i = 1; i < decls.size(); i++)
                for (const TJVarDeclarator& d : decls[i]->declarators)
                    merged->declarators.push_back(std::move(d));
            merged->pos.endLine = decls.back()->pos.endLine;
            merged->pos.endColumn = decls.back()->pos.endColumn;
            return merged;
        }
        // Expression statement (incl. assignment).
        TToken begin = current();
        TJExprPtr expr = parseExpression();
        expectStmtEnd();
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::ExprStmt;
        stmt->expr = expr;
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseSwitch() {
        TToken begin = advance(); // switch
        expect(TTokenKind::LParen, "(");
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Switch;
        stmt->expr = parseExpression();
        expect(TTokenKind::RParen, ")");
        expect(TTokenKind::LBrace, "{");
        ++switchDepth_;
        while (!atEnd() && !check(TTokenKind::RBrace)) {
            if (check(TTokenKind::Semicolon)) {
                advance();
                continue;
            }
            TJSwitchCase group;
            group.pos = posOf(current());
            if (isCurIdent("case")) {
                advance(); // case
                group.label = parseExpression();
            } else if (isCurIdent("default")) {
                advance(); // default
                group.isDefault = true;
            } else {
                failAtCurrent("TD-F-201",
                              "switch 体内期望 case/default");
            }
            // Arrow form `case X -> stmt;` / `case X -> { ... }`.
            if (check(TTokenKind::Arrow)) {
                advance(); // ->
                TJStmtPtr body = check(TTokenKind::LBrace)
                                     ? parseBlock()
                                     : parseStatement();
                if (body) group.stmts.push_back(std::move(body));
                stmt->switchCases.push_back(std::move(group));
                continue;
            }
            expect(TTokenKind::Colon, ":");
            while (!atEnd() && !check(TTokenKind::RBrace) &&
                   !isCurIdent("case") && !isCurIdent("default")) {
                if (check(TTokenKind::Semicolon)) {
                    advance();
                    continue;
                }
                TJStmtPtr inner = parseStatement();
                if (inner) group.stmts.push_back(std::move(inner));
            }
            stmt->switchCases.push_back(std::move(group));
        }
        --switchDepth_;
        if (atEnd())
            fail("TD-F-201", "switch 块未闭合，缺少 }", posOf(begin));
        advance(); // }
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseSynchronized() {
        TToken begin = advance(); // synchronized
        expect(TTokenKind::LParen, "(");
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Synchronized;
        stmt->expr = parseExpression();
        expect(TTokenKind::RParen, ")");
        stmt->body = parseBlock();
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseAssert() {
        TToken begin = advance(); // assert
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Assert;
        stmt->expr = parseExpression();
        if (check(TTokenKind::Colon)) {
            advance(); // :
            stmt->cond = parseExpression();
        }
        expectStmtEnd();
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseIf() {
        TToken begin = advance(); // if
        expect(TTokenKind::LParen, "(");
        TJExprPtr cond = parseExpression();
        expect(TTokenKind::RParen, ")");
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::If;
        stmt->cond = std::move(cond);
        stmt->thenBranch = parseBlockOrSingle();
        while (isCurIdent("else")) {
            advance(); // else
            if (isCurIdent("if")) {
                advance(); // if
                expect(TTokenKind::LParen, "(");
                TJExprPtr elifCond = parseExpression();
                expect(TTokenKind::RParen, ")");
                TJStmtPtr elifBlock = parseBlockOrSingle();
                stmt->elseIfs.push_back({elifCond, elifBlock});
                continue;
            }
            stmt->hasElse = true;
            stmt->elseBranch = parseBlockOrSingle();
            break;
        }
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseWhile() {
        TToken begin = advance(); // while
        expect(TTokenKind::LParen, "(");
        TJExprPtr cond = parseExpression();
        expect(TTokenKind::RParen, ")");
        ++loopDepth_;
        TJStmtPtr body = parseBlockOrSingle();
        --loopDepth_;
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::While;
        stmt->cond = std::move(cond);
        stmt->body = std::move(body);
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseDoWhile() {
        TToken begin = advance(); // do
        ++loopDepth_;
        TJStmtPtr body = parseBlockOrSingle();
        --loopDepth_;
        if (!isCurIdent("while"))
            failAtCurrent("TD-F-201", "do 后缺少 while");
        advance(); // while
        expect(TTokenKind::LParen, "(");
        TJExprPtr cond = parseExpression();
        expect(TTokenKind::RParen, ")");
        expectStmtEnd();
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::DoWhile;
        stmt->body = std::move(body);
        stmt->cond = std::move(cond);
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    bool looksLikeEnhancedFor() {
        // Speculative parse: `for ([final] Type var :`. The caller
        // (parseFor) saves and restores the cursor around this call.
        try {
            if (isCurIdent("final")) advance();
            { TJTypeRef scratch; parseType(scratch); }
            if (atEnd() || !isIdentTok(current())) return false;
            advance(); // var name
            return check(TTokenKind::Colon);
        } catch (const TParseError&) {
            return false;
        }
    }

    TJStmtPtr parseFor() {
        TToken begin = advance(); // for
        expect(TTokenKind::LParen, "(");
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::For;
        // Speculative enhanced-for check (restores the cursor on failure).
        std::size_t savePos = pos_;
        PushbackTokens savePushed = pushed_;
        bool enhanced = false;
        try {
            enhanced = looksLikeEnhancedFor();
        } catch (...) {
            enhanced = false;
        }
        pos_ = savePos;
        pushed_ = savePushed;
        if (enhanced) {
            stmt->isEnhanced = true;
            std::vector<TJStmtPtr> vars = parseVarDeclarators();
            if (vars.size() != 1)
                fail("TD-F-201", "增强 for 只许声明一个循环变量", posOf(begin));
            stmt->enhancedVar = vars[0];
            if (!check(TTokenKind::Colon))
                failAtCurrent("TD-F-201", "增强 for 缺少 :");
            advance(); // :
            stmt->iterable = parseExpression();
            expect(TTokenKind::RParen, ")");
            ++loopDepth_;
            stmt->body = parseBlockOrSingle();
            --loopDepth_;
            stmt->pos = rangeFrom(begin, prev());
            return stmt;
        }
        // Classic three-part for.
        if (!check(TTokenKind::Semicolon)) {
            if (looksLikeVarDecl()) {
                std::vector<TJStmtPtr> vars = parseVarDeclarators();
                for (auto& v : vars) stmt->inits.push_back(std::move(v));
            } else {
                while (true) {
                    TJExprPtr e = parseExpression();
                    auto es = makeTNode<TJStmt>();
                    es->kind = TJStmtKind::ExprStmt;
                    es->pos = e->pos;
                    es->expr = std::move(e);
                    stmt->inits.push_back(std::move(es));
                    if (!check(TTokenKind::Comma)) break;
                    advance();
                }
                if (check(TTokenKind::Colon))
                    failAtCurrent("TD-F-201", "增强 for 须声明循环变量");
            }
        }
        expect(TTokenKind::Semicolon, ";");
        if (!check(TTokenKind::Semicolon))
            stmt->forCond = parseExpression();
        expect(TTokenKind::Semicolon, ";");
        if (!check(TTokenKind::RParen)) {
            while (true) {
                TJExprPtr e = parseExpression();
                auto es = makeTNode<TJStmt>();
                es->kind = TJStmtKind::ExprStmt;
                es->pos = e->pos;
                es->expr = std::move(e);
                stmt->updates.push_back(std::move(es));
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
        }
        expect(TTokenKind::RParen, ")");
        ++loopDepth_;
        stmt->body = parseBlockOrSingle();
        --loopDepth_;
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseTry() {
        TToken begin = advance(); // try
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Try;
        // Try-with-resources: `try (Type name = init; ...)` — the
        // resource declarations ride in stmt->resources (P6 third
        // segment; 数据存储/结绳_Properties.t).
        if (check(TTokenKind::LParen)) {
            advance(); // (
            while (!check(TTokenKind::RParen)) {
                if (looksLikeVarDecl()) {
                    std::vector<TJStmtPtr> decls =
                        parseVarDeclarators();
                    for (auto& d : decls) stmt->resources.push_back(std::move(d));
                } else {
                    // Bare resource expression (Java 9 form).
                    auto res = makeTNode<TJStmt>();
                    res->kind = TJStmtKind::ExprStmt;
                    res->expr = parseExpression();
                    res->pos = res->expr->pos;
                    stmt->resources.push_back(std::move(res));
                }
                if (!check(TTokenKind::Semicolon)) break;
                advance(); // ;
            }
            expect(TTokenKind::RParen, ")");
        }
        // P6 batch 2 split-@code try: the slice ends inside the try
        // block (`try {` alone, or with prefix Java statements as in
        // JVM_反射.t 根据类型寻找字段2); the rest of the body is .t
        // code and the `} catch ...` sits in a later @code block.
        if (check(TTokenKind::LBrace)) {
            TToken brace = advance(); // {
            std::vector<TJStmtPtr> stmts =
                parseStatementListUntilRBrace();
            if (atEnd()) {
                auto frag = makeTNode<TJStmt>();
                frag->kind = TJStmtKind::Fragment;
                frag->fragmentKind = "try-open";
                frag->tryBody = makeTNode<TJStmt>();
                frag->tryBody->kind = TJStmtKind::Block;
                frag->tryBody->stmts = std::move(stmts);
                frag->tryBody->pos = rangeFrom(brace, prev());
                frag->pos = rangeFrom(begin, prev());
                return frag;
            }
            TToken end = advance(); // }
            stmt->tryBody = makeTNode<TJStmt>();
            stmt->tryBody->kind = TJStmtKind::Block;
            stmt->tryBody->stmts = std::move(stmts);
            stmt->tryBody->pos = rangeFrom(brace, end);
        } else {
            stmt->tryBody = parseBlock(); // reports the missing {
        }
        while (isCurIdent("catch")) {
            advance(); // catch
            expect(TTokenKind::LParen, "(");
            stmt->catches.emplace_back();
            TJCatch& c = stmt->catches.back();
            c.pos = posOf(current());
            parseType(c.type);
            while (check(TTokenKind::Pipe)) {
                advance(); // |
                c.extraTypes.emplace_back();
                parseType(c.extraTypes.back());
            }
            c.name = expectIdent("catch 参数名").text;
            expect(TTokenKind::RParen, ")");
            c.body = parseBlock();
        }
        if (isCurIdent("finally")) {
            advance(); // finally
            stmt->hasFinally = true;
            stmt->finallyBody = parseBlock();
        }
        if (stmt->catches.empty() && !stmt->hasFinally &&
            stmt->resources.empty())
            fail("TD-F-201", "try 后须跟 catch 或 finally", posOf(begin));
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseReturn() {
        TToken begin = advance(); // return
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Return;
        // The return value, when present, starts on the same line as
        // `return` (a value on the next line would be the next statement).
        if (!check(TTokenKind::Semicolon) && !check(TTokenKind::RBrace) &&
            !atEnd() && current().line() == begin.line())
            stmt->expr = parseExpression();
        expectStmtEnd();
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseThrow() {
        TToken begin = advance(); // throw
        TJExprPtr expr = parseExpression();
        expectStmtEnd();
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = TJStmtKind::Throw;
        stmt->expr = expr;
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    TJStmtPtr parseBreakContinue() {
        TToken begin = advance(); // break / continue
        bool isBreak = begin.text == "break";
        // Optional label: `break outer;`
        bool hasLabel = !atEnd() && isIdentTok(current()) &&
                        current().line() == begin.line();
        std::string label;
        if (hasLabel) label = advance().text;
        if (!hasLabel && loopDepth_ == 0 &&
            !(isBreak && switchDepth_ > 0))
            fail("TD-F-201",
                 isBreak ? "break 只许在循环/switch 内"
                         : "continue 只许在循环内",
                 posOf(begin));
        expectStmtEnd();
        auto stmt = makeTNode<TJStmt>();
        stmt->kind = isBreak ? TJStmtKind::Break : TJStmtKind::Continue;
        stmt->label = label;
        stmt->pos = rangeFrom(begin, prev());
        return stmt;
    }

    // -- declaration lookahead (speculative; cursor restored on failure) --
    struct CursorSave {
        std::size_t pos;
        PushbackTokens pushed;
        TToken lastConsumed;
        bool hasLast;
    };
    CursorSave saveCursor() {
        return CursorSave{pos_, pushed_, lastConsumed_, hasLast_};
    }
    void restoreCursor(const CursorSave& s) {
        pos_ = s.pos;
        pushed_ = s.pushed;
        lastConsumed_ = s.lastConsumed;
        hasLast_ = s.hasLast;
    }

    // Find the matching close paren for the `(` at index `open` in toks_
    // (raw vector indices; pushed_ tokens are not involved because the
    // lookahead runs before any `>>` split is consumed). Returns npos.
    std::size_t findMatchingParen(std::size_t open) {
        int depth = 0;
        for (std::size_t i = open; i < tokCount_; ++i) {
            if (toks_[i].kind == TTokenKind::LParen) ++depth;
            if (toks_[i].kind == TTokenKind::RParen) {
                --depth;
                if (depth == 0) return i;
            }
        }
        return static_cast<std::size_t>(-1);
    }

    bool looksLikeMethodDecl() {
        // Method / constructor declaration at statement position.
        std::size_t j = pos_;
        while (j < tokCount_ && isIdentTok(toks_[j]) &&
               isJavaModifier(toks_[j].text))
            ++j;
        // With a return type: Type Ident (
        {
            CursorSave save = saveCursor();
            pos_ = j;
            pushed_.clear();
            try {
                { TJTypeRef scratch; parseType(scratch); }
                // P6 batch 2: constructor fragment with a hash type
                // and no return type: `public #cls<提示框>(...) {`
                // (组件/安卓_提示框.t) is a member fragment (504),
                // not a statement error.
                if (j > save.pos && pos_ < tokCount_ &&
                    toks_[pos_].kind == TTokenKind::LParen) {
                    std::size_t close = findMatchingParen(pos_);
                    if (close != static_cast<std::size_t>(-1) &&
                        close + 1 < tokCount_ &&
                        toks_[close + 1].kind == TTokenKind::LBrace) {
                        restoreCursor(save);
                        return true;
                    }
                }
                if (pos_ < tokCount_ && isIdentTok(toks_[pos_])) {
                    ++pos_;
                    if (pos_ < tokCount_ &&
                        toks_[pos_].kind == TTokenKind::LParen) {
                        std::size_t close = findMatchingParen(pos_);
                        if (close != static_cast<std::size_t>(-1)) {
                            std::size_t after = close + 1;
                            if (after < tokCount_ &&
                                isIdentText(toks_[after], "throws")) {
                                // skip `throws` list up to `{` or `;`
                                ++after;
                                while (after < tokCount_ &&
                                       toks_[after].kind !=
                                           TTokenKind::LBrace &&
                                       toks_[after].kind !=
                                           TTokenKind::Semicolon)
                                    ++after;
                            }
                            if (after < tokCount_ &&
                                (toks_[after].kind == TTokenKind::LBrace ||
                                 toks_[after].kind == TTokenKind::Semicolon)) {
                                restoreCursor(save);
                                return true;
                            }
                        }
                    }
                }
            } catch (const TParseError&) {
                // fall through to the no-return-type shape
            }
            restoreCursor(save);
        }
        // Without a return type: Ident ( — only `{` after `)` counts
        // (a call `foo();` ends with `;` and must not match).
        if (j < tokCount_ && isIdentTok(toks_[j])) {
            ++j;
            if (j < tokCount_ && toks_[j].kind == TTokenKind::LParen) {
                std::size_t close = findMatchingParen(j);
                if (close != static_cast<std::size_t>(-1)) {
                    std::size_t after = close + 1;
                    if (after < tokCount_ &&
                        isIdentText(toks_[after], "throws")) {
                        ++after;
                        while (after < tokCount_ &&
                               toks_[after].kind != TTokenKind::LBrace &&
                               toks_[after].kind != TTokenKind::Semicolon)
                            ++after;
                    }
                    if (after < tokCount_ &&
                        toks_[after].kind == TTokenKind::LBrace) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool looksLikeFieldDecl() {
        std::size_t j = pos_;
        bool sawModifier = false;
        bool onlyFinal = true;
        while (j < tokCount_ && isIdentTok(toks_[j]) &&
               isJavaModifier(toks_[j].text)) {
            sawModifier = true;
            if (toks_[j].text != "final") onlyFinal = false;
            ++j;
        }
        if (!sawModifier || onlyFinal) return false;
        if (j < tokCount_ && toks_[j].kind == TTokenKind::LBrace)
            return true; // static { ... }
        CursorSave save = saveCursor();
        pos_ = j;
        pushed_.clear();
        try {
            { TJTypeRef scratch; parseType(scratch); }
            if (pos_ >= tokCount_ || !isIdentTok(toks_[pos_])) {
                restoreCursor(save);
                return false;
            }
            ++pos_; // field name
            while (pos_ + 1 < tokCount_ &&
                   toks_[pos_].kind == TTokenKind::LBracket &&
                   toks_[pos_ + 1].kind == TTokenKind::RBracket)
                pos_ += 2;
            if (pos_ >= tokCount_) {
                restoreCursor(save);
                return false;
            }
            TTokenKind k = toks_[pos_].kind;
            bool ok = k == TTokenKind::Semicolon || k == TTokenKind::Assign ||
                      k == TTokenKind::Comma;
            restoreCursor(save);
            return ok;
        } catch (const TParseError&) {
            restoreCursor(save);
            return false;
        }
    }

    bool looksLikeVarDecl() {
        CursorSave save = saveCursor();
        try {
            if (isCurIdent("final")) advance();
            { TJTypeRef scratch; parseType(scratch); }
            if (atEnd() || !isIdentTok(current())) {
                restoreCursor(save);
                return false;
            }
            advance(); // variable name
            while (check(TTokenKind::LBracket) &&
                   peekAt(1).kind == TTokenKind::RBracket) {
                advance();
                advance();
            }
            if (atEnd()) {
                restoreCursor(save);
                return false;
            }
            TTokenKind k = current().kind;
            bool ok = k == TTokenKind::Semicolon || k == TTokenKind::Assign ||
                      k == TTokenKind::Comma;
            restoreCursor(save);
            return ok;
        } catch (const TParseError&) {
            restoreCursor(save);
            return false;
        }
    }

    // -- member fragments (P6 third segment, S4-AT-7 (a)) ----------------
    //
    // Field / method / constructor / nested type / initializer
    // declarations inside @code. Parsed into TJMemberDecl; lowering
    // injects the signature into the class model and records a
    // binding:code-member entry, the Java text stays verbatim in the
    // block binding record for P7 degradation.

    bool isAnnotationTypeDecl() {
        return check(TTokenKind::At) && peekAt(1).kind == TTokenKind::Ident &&
               peekAt(1).text == "interface";
    }

    // `@Override`, `@SuppressWarnings("x")`, `@a.b.C(k = v)` — names
    // recorded, argument tokens skipped balanced (raw text remains
    // in the block binding record).
    std::vector<std::string> parseJavaAnnotations() {
        std::vector<std::string> out;
        while (check(TTokenKind::At) && !isAnnotationTypeDecl()) {
            advance(); // @
            std::string name(expectIdent("注解名").text);
            while (check(TTokenKind::Dot)) {
                advance();
                name += ".";
                name += expectIdent("注解名").text;
            }
            if (check(TTokenKind::LParen)) {
                int depth = 0;
                do {
                    if (check(TTokenKind::LParen)) ++depth;
                    else if (check(TTokenKind::RParen)) --depth;
                    advance();
                } while (!atEnd() && depth > 0);
            }
            out.push_back(std::move(name));
        }
        return out;
    }

    std::vector<std::string> parseJavaModifiers() {
        std::vector<std::string> out;
        while (!atEnd() && isIdentTok(current()) &&
               (isJavaModifier(current().text) ||
                current().text == "default" ||
                current().text == "sealed")) {
            // `default` is a modifier only before a method type; a
            // field/type named default cannot occur in Java.
            out.emplace_back(advance().text);
        }
        return out;
    }

    static bool hasModifier(const std::vector<std::string>& mods,
                            const char* word) {
        for (const std::string& m : mods)
            if (m == word) return true;
        return false;
    }

    // Skip a balanced `<...>` generic parameter/argument list at the
    // cursor, returning the first identifier of each top-level
    // comma segment (`<T extends Foo, U>` -> {T, U}).
    // Generic parameter list `<T extends Bound & Other, U>`:
    // names plus each parameter's first bound ("" when unbounded)
    // for erasure (P7g). Bounds are dotted type names as written;
    // generic arguments of the bound erase away.
    std::vector<std::string> skipGenericParams(
            std::vector<std::string>* bounds = nullptr) {
        std::vector<std::string> names;
        if (bounds) bounds->clear();
        if (!check(TTokenKind::Less)) return names;
        int depth = 0;
        bool segmentStart = true;
        bool inBound = false;
        while (!atEnd()) {
            TTokenKind k = current().kind;
            if (k == TTokenKind::Less) {
                ++depth;
                advance();
                continue;
            }
            if (k == TTokenKind::Greater) {
                --depth;
                advance();
                if (depth == 0) break;
                continue;
            }
            if (k == TTokenKind::ShiftRight) {
                depth -= 2;
                advance();
                if (depth <= 0) break;
                continue;
            }
            if (k == TTokenKind::ShiftRightUnsigned) {
                depth -= 3;
                advance();
                if (depth <= 0) break;
                continue;
            }
            if (depth == 1 && k == TTokenKind::Comma) {
                segmentStart = true;
                inBound = false;
                advance();
                continue;
            }
            if (depth == 1 && segmentStart && isIdentTok(current())) {
                names.emplace_back(current().text);
                if (bounds) bounds->push_back("");
                segmentStart = false;
                advance();
                continue;
            }
            if (depth == 1 && isCurIdent("extends") && !names.empty()) {
                inBound = true;
                advance();
                continue;
            }
            if (depth == 1 && inBound && bounds && !bounds->empty() &&
                bounds->back().empty() && isIdentTok(current())) {
                // Dotted bound name; stop at `<` (arguments erase)
                // or `&` (further bounds do not affect erasure).
                std::string bound(advance().text);
                while (check(TTokenKind::Dot) &&
                       isIdentTok(peekAt(1))) {
                    advance();  // .
                    bound += ".";
                    bound += advance().text;
                }
                bounds->back() = bound;
                inBound = false;
                continue;
            }
            advance();
        }
        return names;
    }

    // `atMemberLevel` is true only where a declaration really is a
    // class member (top of a class-level @code block, nested/anon
    // class body): there an unmodified `Type name;` is a field and
    // `Name(...)` a constructor. Inside a method body the same
    // shapes are a local variable / a call.
    bool looksLikeMemberDecl(bool atMemberLevel = false) {
        CursorSave save = saveCursor();
        bool result = false;
        try {
            (void)parseJavaAnnotations();
            std::vector<std::string> mods = parseJavaModifiers();
            bool nonFinal = false;
            for (const std::string& m : mods)
                if (m != "final") nonFinal = true;
            if (isCurIdent("class") || isCurIdent("interface") ||
                isCurIdent("enum") || isCurIdent("record") ||
                isAnnotationTypeDecl()) {
                result = true;
            } else if (check(TTokenKind::LBrace)) {
                // Initializer block: `static { ... }` anywhere, a
                // bare `{ ... }` only at class level.
                result = atMemberLevel || hasModifier(mods, "static");
            } else {
                if (check(TTokenKind::Less)) (void)skipGenericParams();
                TJTypeRef type;
                parseType(type);
                static const char* kNotType[] = {
                    "new", "return", "if", "else", "for", "while",
                    "do", "try", "catch", "finally", "throw", "switch",
                    "case", "default", "break", "continue", "this",
                    "super", "instanceof", "assert", "synchronized",
                };
                for (const char* kw : kNotType)
                    if (type.name == kw) {
                        restoreCursor(save);
                        return false;
                    }
                if (check(TTokenKind::LParen)) {
                    // Constructor: `Name(...)` / `#cls<Name>(...)`.
                    // A plain call `foo()` / `a.b()` in statement
                    // position must not match.
                    result = nonFinal || atMemberLevel ||
                             ((type.name.rfind("#cls<", 0) == 0 ||
                               type.name.rfind("#ncls<", 0) == 0) &&
                              !type.name.empty() &&
                              type.name.back() == '>');
                } else if (!atEnd() && isIdentTok(current())) {
                    advance(); // member name
                    if (check(TTokenKind::LParen)) {
                        result = true; // method declaration
                    } else {
                        while (check(TTokenKind::LBracket) &&
                               peekAt(1).kind == TTokenKind::RBracket) {
                            advance();
                            advance();
                        }
                        TTokenKind k =
                            atEnd() ? TTokenKind::Eof : current().kind;
                        // Field: needs a real modifier or class
                        // level, else it is a local variable.
                        result = (nonFinal || atMemberLevel) &&
                                 (k == TTokenKind::Semicolon ||
                                  k == TTokenKind::Assign ||
                                  k == TTokenKind::Comma);
                    }
                }
            }
        } catch (const TParseError&) {
            result = false;
        }
        restoreCursor(save);
        return result;
    }

    void parseJavaParams(std::vector<TJParam>& params) {
        expect(TTokenKind::LParen, "(");
        if (!check(TTokenKind::RParen)) {
            params.reserve(4);
            while (true) {
                params.emplace_back();
                TJParam& param = params.back();
                param.pos = posOf(current());
                (void)parseJavaAnnotations();
                if (isCurIdent("final")) {
                    advance();
                    param.isFinal = true;
                }
                parseType(param.type);
                if (check(TTokenKind::Ellipsis)) {
                    advance();
                    param.isVarArgs = true;
                }
                if (!atEnd() && isIdentTok(current()))
                    param.name = advance().text;
                while (check(TTokenKind::LBracket) &&
                       peekAt(1).kind == TTokenKind::RBracket) {
                    advance();
                    advance();
                    ++param.type.arrayDims;
                }
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
        }
        expect(TTokenKind::RParen, ")");
    }

    void parseMemberDecl(TJMemberDecl& member) {
        TToken begin = current();
        member.pos = posOf(begin);
        member.annotations = parseJavaAnnotations();
        member.modifiers = parseJavaModifiers();
        // Nested type declaration.
        if (isCurIdent("class") || isCurIdent("interface") ||
            isCurIdent("enum") || isCurIdent("record") ||
            isAnnotationTypeDecl()) {
            member.kind = TJMemberKind::NestedClass;
            if (isAnnotationTypeDecl()) {
                advance(); // @
                advance(); // interface
                member.nestedKind = "@interface";
            } else {
                member.nestedKind = advance().text;
            }
            member.name = expectIdent("嵌套类名").text;
            if (check(TTokenKind::Less))
                member.genericParams =
                    skipGenericParams(&member.genericBounds);
            if (member.nestedKind == "record" &&
                check(TTokenKind::LParen))
                parseJavaParams(member.params);
            if (isCurIdent("extends")) {
                advance();
                member.extendsType = parseTypeNameOnly();
                while (check(TTokenKind::Comma)) {
                    advance();
                    member.implementsTypes.push_back(parseTypeNameOnly());
                }
            }
            if (isCurIdent("implements") || isCurIdent("permits")) {
                advance();
                member.implementsTypes.push_back(parseTypeNameOnly());
                while (check(TTokenKind::Comma)) {
                    advance();
                    member.implementsTypes.push_back(parseTypeNameOnly());
                }
            }
            expect(TTokenKind::LBrace, "{");
            if (member.nestedKind == "enum") {
                // Enum constants first: `A, B(1), C { ... };`
                while (!atEnd() && !check(TTokenKind::RBrace) &&
                       !check(TTokenKind::Semicolon)) {
                    (void)parseJavaAnnotations();
                    if (atEnd() || !isIdentTok(current())) break;
                    // Enum constants run until `;` or `}` (JLS
                    // EnumBody); a constant with arguments
                    // `A(3)` must not be mistaken for a
                    // constructor declaration. Tolerate a member
                    // declaration without the separating `;` only
                    // when it starts with a modifier keyword,
                    // which a constant name cannot be.
                    if (isCurIdent("public") ||
                        isCurIdent("private") ||
                        isCurIdent("protected") ||
                        isCurIdent("static") ||
                        isCurIdent("final") ||
                        isCurIdent("abstract"))
                        break;
                    member.enumConstants.emplace_back(advance().text);
                    member.enumConstantArgs.emplace_back();
                    member.enumConstantBodies.emplace_back();
                    if (check(TTokenKind::LParen)) {
                        advance();
                        if (!check(TTokenKind::RParen)) {
                            while (true) {
                                member.enumConstantArgs.back()
                                    .push_back(parseExpression());
                                if (!check(TTokenKind::Comma)) break;
                                advance();
                            }
                        }
                        expect(TTokenKind::RParen, ")");
                    }
                    if (check(TTokenKind::LBrace)) {
                        // Constant-specific class body.
                        advance(); // {
                        while (!atEnd() &&
                               !check(TTokenKind::RBrace)) {
                            if (check(TTokenKind::Semicolon)) {
                                advance();
                                continue;
                            }
                            member.enumConstantBodies.back()
                                .emplace_back();
                            parseMemberDecl(
                                member.enumConstantBodies.back()
                                    .back());
                        }
                        expect(TTokenKind::RBrace, "}");
                    }
                    if (!check(TTokenKind::Comma)) break;
                    advance(); // ,
                }
                match(TTokenKind::Semicolon);
            }
            while (!atEnd() && !check(TTokenKind::RBrace)) {
                if (check(TTokenKind::Semicolon)) {
                    advance();
                    continue;
                }
                if (!looksLikeMemberDecl(true))
                    failAtCurrent("TD-F-201",
                                  "嵌套类体内期望成员声明");
                member.nestedMembers.emplace_back();
                parseMemberDecl(member.nestedMembers.back());
            }
            if (atEnd())
                fail("TD-F-201", "嵌套类体未闭合，缺少 }", posOf(begin));
            advance(); // }
            member.hasBody = true;
            member.pos = rangeFrom(begin, prev());
            return;
        }
        // Initializer block.
        if (check(TTokenKind::LBrace)) {
            member.kind = hasModifier(member.modifiers, "static")
                              ? TJMemberKind::StaticInit
                              : TJMemberKind::InstanceInit;
            member.name = member.kind == TJMemberKind::StaticInit
                              ? "<clinit>"
                              : "<init-block>";
            member.body = parseBlock();
            member.hasBody = true;
            member.pos = rangeFrom(begin, prev());
            return;
        }
        if (check(TTokenKind::Less))
            member.genericParams =
                    skipGenericParams(&member.genericBounds);
        parseType(member.type);
        member.hasType = true;
        if (check(TTokenKind::LParen)) {
            // Constructor: the "type" is the class name (or the
            // `#cls<...>` hash form).
            member.kind = TJMemberKind::Constructor;
            member.name = member.type.name;
            member.hasType = false;
            parseJavaParams(member.params);
            parseThrowsAndBody(member, begin);
            return;
        }
        member.name = expectIdent("成员名").text;
        if (check(TTokenKind::LParen)) {
            member.kind = TJMemberKind::Method;
            parseJavaParams(member.params);
            while (check(TTokenKind::LBracket) &&
                   peekAt(1).kind == TTokenKind::RBracket) {
                advance();
                advance();
                ++member.type.arrayDims;
            }
            parseThrowsAndBody(member, begin);
            return;
        }
        // Field declaration: declarators after the type.
        member.kind = TJMemberKind::Field;
        std::string firstName = member.name;
        while (true) {
            member.declarators.emplace_back();
            TJVarDeclarator& decl = member.declarators.back();
            decl.pos = posOf(prev());
            decl.name = firstName;
            while (check(TTokenKind::LBracket)) {
                advance();
                expect(TTokenKind::RBracket, "]");
                ++decl.arrayDims;
            }
            if (check(TTokenKind::Assign)) {
                advance();
                decl.hasInit = true;
                decl.init = parseExpression();
            }
            if (!check(TTokenKind::Comma)) break;
            advance(); // ,
            firstName = expectIdent("字段名").text;
        }
        expectStmtEnd();
        member.pos = rangeFrom(begin, prev());
    }

    void parseThrowsAndBody(TJMemberDecl& member, const TToken& begin) {
        if (isCurIdent("throws")) {
            advance();
            member.throwsTypes.push_back(parseTypeNameOnly());
            while (check(TTokenKind::Comma)) {
                advance();
                member.throwsTypes.push_back(parseTypeNameOnly());
            }
        }
        if (check(TTokenKind::Semicolon)) {
            advance(); // bodiless (abstract / interface) method
            member.hasBody = false;
        } else if (isCurIdent("default")) {
            // @interface element default value.
            advance();
            (void)parseExpression();
            expectStmtEnd();
            member.hasBody = false;
        } else {
            member.body = parseBlock();
            member.hasBody = true;
        }
        member.pos = rangeFrom(begin, prev());
    }

    // Parse `Type name [= init] [, ...]` (no trailing `;`). Each item is a
    // VarDecl statement holding one declarator.
    std::vector<TJStmtPtr> parseVarDeclarators() {
        bool isFinal = false;
        if (isCurIdent("final")) {
            advance();
            isFinal = true;
        }
        TToken typeBegin = current();
        TJTypeRef type;
        parseType(type);
        bool isVar = typeBegin.kind == TTokenKind::Ident &&
                     typeBegin.text == "var" && type.name == "var" &&
                     type.genericArgs.empty() && type.arrayDims == 0;
        std::vector<TJStmtPtr> out;
        while (true) {
            TToken nameTok = expectIdent("变量名");
            TJVarDeclarator decl;
            decl.pos = posOf(nameTok);
            decl.name = nameTok.text;
            while (check(TTokenKind::LBracket)) {
                advance();
                expect(TTokenKind::RBracket, "]");
                ++decl.arrayDims;
            }
            if (isVar && decl.arrayDims > 0)
                fail("TD-F-201", "var 声明的变量名后不能写 []", posOf(nameTok));
            if (check(TTokenKind::Assign)) {
                advance();
                decl.hasInit = true;
                decl.init = parseExpression();
            } else if (isVar) {
                fail("TD-F-512",
                     "var 声明须带初始化器（var 的类型由初始化表达式推断）",
                     posOf(nameTok));
            }
            auto stmt = makeTNode<TJStmt>();
            stmt->kind = TJStmtKind::VarDecl;
            stmt->isFinal = isFinal;
            stmt->isVar = isVar;
            stmt->varType = type;
            stmt->declarators.push_back(std::move(decl));
            stmt->pos = rangeFrom(typeBegin, prev());
            out.push_back(std::move(stmt));
            if (!check(TTokenKind::Comma)) break;
            advance();
        }
        return out;
    }

    std::vector<TJStmtPtr> parseVarDeclList() {
        std::vector<TJStmtPtr> decls = parseVarDeclarators();
        expectStmtEnd();
        return decls;
    }

    // -- types ---------------------------------------------------------------
    // Consume a `>` closing a generic argument list, splitting `>>` / `>>>`
    // into a consumed `>` plus a pushed-back remainder.
    void expectGreater() {
        if (check(TTokenKind::Greater)) {
            advance();
            return;
        }
        if (check(TTokenKind::ShiftRight)) {
            TToken t = advance();
            TToken synthetic;
            synthetic.kind = TTokenKind::Greater;
            synthetic.text = ">";
            synthetic.value = "";
            synthetic.pos = t.pos;
            synthetic.byteLength = 1;
            pushed_.push_back(std::move(synthetic));
            return;
        }
        if (check(TTokenKind::ShiftRightUnsigned)) {
            TToken t = advance();
            TToken synthetic;
            synthetic.kind = TTokenKind::ShiftRight;
            synthetic.text = ">>";
            synthetic.value = "";
            synthetic.pos = t.pos;
            synthetic.byteLength = 2;
            pushed_.push_back(std::move(synthetic));
            return;
        }
        failAtCurrent("TD-F-201", "期望 >");
    }

    // Parse a Java type. With `withDims` (default), trailing `[]` pairs
    // are consumed as array dimensions; parseNew passes false, because
    // in `new T[...]` the brackets are creation dimensions (with sizes
    // or an initializer), not part of the type — consuming them here
    // would misread `new int[][]{...}` as instance creation and
    // `new byte[Math.max(...)]` as a malformed `[]`.
    // P6 batch 2 hash type: `#ncls<集合<模板类型1>>`, `#cls<可视化组件>`
    // or a plain `#类型` used where a Java type is expected (variable
    // declaration, generic argument, `new #ncls<...>(...)`, cast
    // `(#cls<...>) x`, anonymous-class parameter). The whole hash
    // form rides in TJTypeRef::name; resolving it to the bound class
    // is binding/P7 work, exactly like #cls in expression position.
    // A `>>` closing both the hash type and an enclosing generic
    // list (`Vector<#ncls<T>>`) pushes the excess `>` back.
    std::string parseHashTypeName() {
        TToken hash = advance(); // #
        if (atEnd() || !isIdentTok(current()))
            fail("TD-F-201", "期望类型名", posOf(hash));
        std::string name(advance().text);
        if (!check(TTokenKind::Less)) return "#" + name; // #类型
        if ((name == "cls" || name == "ncls" || name == "mem" ||
             name == "expr" || name == "get" || name == "set" ||
             name == "sys" || name == "错误") == false)
            return "#" + name; // #name<...> is a comparison, not a type
        // Scan to the matching `>` by depth (`>>` counts two).
        std::size_t j = pos_;
        int depth = 0;
        bool found = false;
        int excess = 0;
        for (; j < tokCount_; ++j) {
            TTokenKind k = toks_[j].kind;
            if (k == TTokenKind::Less) ++depth;
            else if (k == TTokenKind::Greater) {
                --depth;
                if (depth == 0) { found = true; break; }
            } else if (k == TTokenKind::ShiftRight) {
                depth -= 2;
                if (depth <= 0) { found = true; excess = -depth; break; }
            } else if (k == TTokenKind::ShiftRightUnsigned) {
                depth -= 3;
                if (depth <= 0) { found = true; excess = -depth; break; }
            }
        }
        if (!found)
            fail("TD-F-402", "#" + name + "<…> 的尖括号未闭合",
                 posOf(hash));
        std::string inner = sliceText(pos_ + 1, j - 1);
        pos_ = j + 1; // consume through the closing token
        for (int i = 0; i < excess; ++i) {
            TToken synthetic;
            synthetic.kind = TTokenKind::Greater;
            synthetic.text = ">";
            synthetic.pos = toks_[j].pos;
            synthetic.byteLength = 1;
            pushed_.push_back(std::move(synthetic));
        }
        return "#" + name + "<" + inner + ">";
    }

    // One generic argument: a type, or a wildcard `?` / `? extends T`
    // / `? super T` (P6 batch 2: Stream<? extends ZipEntry>,
    // Class<?>). The bound rides in genericArgs[0]; erasure/binding
    // is P7, the @code block lowers as a placeholder either way.
    void parseGenericArg(TJTypeRef& type) {
        if (!check(TTokenKind::Question)) {
            parseType(type);
            return;
        }
        TToken q = advance(); // ?
        type.name = "?";
        type.pos = posOf(q);
        if (isCurIdent("extends") || isCurIdent("super")) {
            type.wildcardBound = advance().text;
            type.genericArgs.emplace_back();
            parseType(type.genericArgs.back());
        }
        type.pos.endLine = prev().line();
        type.pos.endColumn = prev().column();
    }

    // TJTypeRef (112 B) parses in place (energy6), like
    // the .t decl structs: assignment sites no longer
    // construct a second type and move-assign it.
    void parseType(TJTypeRef& type, bool withDims = true) {
        TToken begin = current();
        type.pos = posOf(begin);
        if (check(TTokenKind::Hash)) {
            type.name = parseHashTypeName();
            // Inner class of a hash type: `(#cls<高级适配器>.VH) x`
            while (check(TTokenKind::Dot) &&
                   peekAt(1).kind == TTokenKind::Ident) {
                advance();
                type.name += ".";
                type.name += advance().text;
            }
        } else {
            if (!isIdentTok(current()))
                failAtCurrent("TD-F-201", "期望类型名");
            type.name = advance().text;
            while (check(TTokenKind::Dot)) {
                advance();
                type.name += ".";
                type.name += expectIdent("类型名").text;
            }
            if (check(TTokenKind::Less)) {
                advance(); // <
                if (check(TTokenKind::Greater)) {
                    // Diamond `<>`: no type arguments (only meaningful
                    // after `new`; recorded as an empty argument list).
                    advance();
                } else {
                    while (true) {
                        type.genericArgs.emplace_back();
                        parseGenericArg(type.genericArgs.back());
                        if (check(TTokenKind::Comma)) {
                            advance();
                            continue;
                        }
                        break;
                    }
                    expectGreater();
                }
            }
        }
        while (withDims && check(TTokenKind::LBracket)) {
            advance();
            expect(TTokenKind::RBracket, "]");
            ++type.arrayDims;
        }
        type.pos.endLine = prev().line();
        type.pos.endColumn = prev().column();
    }

    // Parse a type and keep only its name (extends /
    // implements / throws lists).
    std::string parseTypeNameOnly() {
        TJTypeRef type;
        parseType(type);
        return std::move(type.name);
    }

    // -- expressions ---------------------------------------------------------
    TJExprPtr parseExpression() { return parseAssign(); }

    TJExprPtr parseAssign() {
        TSourcePos begin = current().pos;
        TJExprPtr lhs = parseTernary();
        if (check(TTokenKind::Assign) || check(TTokenKind::PlusAssign) ||
            check(TTokenKind::MinusAssign) || check(TTokenKind::StarAssign) ||
            check(TTokenKind::SlashAssign) ||
            check(TTokenKind::PercentAssign) ||
            check(TTokenKind::AmpAssign) || check(TTokenKind::PipeAssign) ||
            check(TTokenKind::CaretAssign) ||
            check(TTokenKind::ShiftLeftAssign) ||
            check(TTokenKind::ShiftRightAssign) ||
            check(TTokenKind::ShiftRightUnsignedAssign)) {
            std::string_view opText = current().text;
            advance();
            TJExprPtr rhs = parseAssign();
            if (lhs->kind != TJExprKind::Ident &&
                lhs->kind != TJExprKind::Field &&
                lhs->kind != TJExprKind::Index &&
                lhs->kind != TJExprKind::Ref)
                fail("TD-F-201", "赋值左值须为变量、字段或数组元素",
                     lhs->pos);
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::Assign;
            expr->op = opText;
            expr->lhs = std::move(lhs);
            expr->rhs = std::move(rhs);
            expr->pos = rangeFromPos(begin, prev());
            return expr;
        }
        return lhs;
    }

    TJExprPtr parseTernary() {
        TJExprPtr cond = parseBinary(1);
        if (!check(TTokenKind::Question)) return cond;
        advance(); // ?
        TJExprPtr then = parseExpression();
        expect(TTokenKind::Colon, ":");
        TJExprPtr els = parseTernary();
        auto expr = makeTNode<TJExpr>();
        expr->kind = TJExprKind::Ternary;
        expr->pos = cond->pos;
        expr->pos.endLine = els->pos.endLine;
        expr->pos.endColumn = els->pos.endColumn;
        expr->lhs = std::move(cond);
        expr->rhs = std::move(then);
        expr->ternaryElse = std::move(els);
        return expr;
    }

    // Binary operators by precedence climbing (2026-12-19
    // energy4): the old form recursed through all ten
    // levels for every primary. Precedences, low to high:
    //   1: ||  2: &&  3: |  4: ^  5: &  6: == !=
    //   7: < > <= >= instanceof  8: << >> >>>  9: + -
    //   10: * / %
    // All left-associative, exactly the old loops; node
    // shapes/positions unchanged.
    TJExprPtr parseBinary(int minPrec) {
        TJExprPtr lhs = parseUnary();
        while (true) {
            if (atEnd()) return lhs;
            const TToken& cur = current();
            int prec = 0;
            const char* op = nullptr;
            bool isInstanceof = false;
            switch (cur.kind) {
            case TTokenKind::PipePipe: prec = 1; op = "||"; break;
            case TTokenKind::AmpAmp: prec = 2; op = "&&"; break;
            case TTokenKind::Pipe: prec = 3; op = "|"; break;
            case TTokenKind::Caret: prec = 4; op = "^"; break;
            case TTokenKind::Amp: prec = 5; op = "&"; break;
            case TTokenKind::Eq: prec = 6; op = "=="; break;
            case TTokenKind::NotEq: prec = 6; op = "!="; break;
            case TTokenKind::Less: prec = 7; op = "<"; break;
            case TTokenKind::Greater: prec = 7; op = ">"; break;
            case TTokenKind::LessEq: prec = 7; op = "<="; break;
            case TTokenKind::GreaterEq: prec = 7; op = ">="; break;
            case TTokenKind::ShiftLeft: prec = 8; op = "<<"; break;
            case TTokenKind::ShiftRight: prec = 8; op = ">>"; break;
            case TTokenKind::ShiftRightUnsigned:
                prec = 8;
                op = ">>>";
                break;
            case TTokenKind::Plus: prec = 9; op = "+"; break;
            case TTokenKind::Minus: prec = 9; op = "-"; break;
            case TTokenKind::Star: prec = 10; op = "*"; break;
            case TTokenKind::Slash: prec = 10; op = "/"; break;
            case TTokenKind::Percent: prec = 10; op = "%"; break;
            case TTokenKind::Ident:
                if (cur.text == "instanceof") {
                    prec = 7;
                    op = "instanceof";
                    isInstanceof = true;
                }
                break;
            default: break;
            }
            if (prec < minPrec) return lhs;
            advance();
            TJExprPtr rhs;
            if (isInstanceof) {
                // RHS is a type, not an expression: `x instanceof
                // byte[]`, `x instanceof String s` (pattern).
                rhs = makeTNode<TJExpr>();
                parseType(rhs->type);
                rhs->kind = TJExprKind::Ident;
                rhs->name = rhs->type.name;
                for (int i = 0; i < rhs->type.arrayDims; ++i)
                    rhs->name += "[]";
                rhs->pos = rhs->type.pos;
                if (!atEnd() && isIdentTok(current()) &&
                    current().line() == prev().line())
                    advance(); // pattern variable name
            } else {
                rhs = parseBinary(prec + 1);
            }
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::Binary;
            expr->op = op;
            expr->pos = lhs->pos;
            expr->pos.endLine = rhs->pos.endLine;
            expr->pos.endColumn = rhs->pos.endColumn;
            expr->lhs = std::move(lhs);
            expr->rhs = std::move(rhs);
            lhs = std::move(expr);
        }
    }

    TJExprPtr parseUnary() {
        TToken begin = current();
        if (check(TTokenKind::Plus) || check(TTokenKind::Minus) ||
            check(TTokenKind::Bang) || check(TTokenKind::Tilde) ||
            check(TTokenKind::PlusPlus) || check(TTokenKind::MinusMinus)) {
            TToken op = advance();
            TJExprPtr operand = parseUnary();
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::Unary;
            expr->op = op.text;
            expr->object = operand;
            expr->pos = rangeFrom(begin, prev());
            return expr;
        }
        // Cast: `(Type) expr` — speculative; `(expr)` otherwise.
        if (check(TTokenKind::LParen) && looksLikeCast()) {
            advance(); // (
            auto expr = makeTNode<TJExpr>();
            parseType(expr->type);
            expect(TTokenKind::RParen, ")");
            TJExprPtr operand = parseUnary();
            expr->kind = TJExprKind::Cast;
            expr->object = operand;
            expr->pos = rangeFrom(begin, prev());
            return expr;
        }
        return parsePostfix();
    }

    // `(Type)` followed by something that can start an expression.
    bool looksLikeCast() {
        CursorSave save = saveCursor();
        try {
            advance(); // (
            { TJTypeRef scratch; parseType(scratch); }
            if (!check(TTokenKind::RParen)) {
                restoreCursor(save);
                return false;
            }
            advance(); // )
            if (atEnd()) {
                restoreCursor(save);
                return false;
            }
            TTokenKind k = current().kind;
            bool ok = k == TTokenKind::Ident || k == TTokenKind::IntLit ||
                      k == TTokenKind::LongLit || k == TTokenKind::FloatLit ||
                      k == TTokenKind::DoubleLit || k == TTokenKind::CharLit ||
                      k == TTokenKind::StringLit ||
                      k == TTokenKind::LongStringLit ||
                      k == TTokenKind::LParen || k == TTokenKind::Hash ||
                      k == TTokenKind::Bang || k == TTokenKind::Tilde ||
                      k == TTokenKind::Plus || k == TTokenKind::Minus ||
                      k == TTokenKind::PlusPlus ||
                      k == TTokenKind::MinusMinus;
            restoreCursor(save);
            return ok;
        } catch (const TParseError&) {
            restoreCursor(save);
            return false;
        }
    }

    TJExprPtr parsePostfix() {
        TJExprPtr expr = parsePrimary();
        while (true) {
            if (check(TTokenKind::Dot)) {
                advance();
                if (check(TTokenKind::Hash)) {
                    // `fw.#ViewContainer` — hash field reference.
                    advance(); // #
                    TToken name = expectIdent("字段或方法名");
                    auto field = makeTNode<TJExpr>();
                    field->kind = TJExprKind::Field;
                    field->name = "#";
                    field->name += name.text;
                    field->pos = expr->pos;
                    field->pos.endLine = name.line();
                    field->pos.endColumn = name.column();
                    field->object = std::move(expr);
                    expr = std::move(field);
                    if (check(TTokenKind::LParen))
                        expr = parseCallArgs(std::move(expr));
                    continue;
                }
                if (check(TTokenKind::Less)) {
                    // Explicit generic method call `obj.<T>m(...)`: not in
                    // scheme A.
                    failUnsupported("显式泛型方法调用 obj.<T>m(…) 不在方案 A 子集内");
                }
                TToken name = expectIdent("字段或方法名");
                auto field = makeTNode<TJExpr>();
                field->kind = TJExprKind::Field;
                field->name = name.text;
                field->pos = expr->pos;
                field->pos.endLine = name.line();
                field->pos.endColumn = name.column();
                field->object = std::move(expr);
                expr = std::move(field);
                if (check(TTokenKind::LParen)) {
                    expr = parseCallArgs(std::move(expr));
                }
                continue;
            }
            // P6 batch 2 method reference: `String[]::new`,
            // `String::valueOf`. The receiver is the expression so
            // far (a type name / array type rides as Ident + dims in
            // the name); binding is P7 placeholder work.
            if (check(TTokenKind::ColonColon) ||
                (check(TTokenKind::LBracket) &&
                 peekAt(1).kind == TTokenKind::RBracket &&
                 peekAt(2).kind == TTokenKind::ColonColon)) {
                std::string dims;
                while (check(TTokenKind::LBracket) &&
                       peekAt(1).kind == TTokenKind::RBracket) {
                    advance();
                    advance();
                    dims += "[]";
                }
                advance(); // ::
                TToken name = expectIdent("方法引用名");
                auto ref = makeTNode<TJExpr>();
                ref->kind = TJExprKind::MethodRef;
                ref->name = dims + "::";
                ref->name += name.text;
                ref->pos = expr->pos;
                ref->pos.endLine = name.line();
                ref->pos.endColumn = name.column();
                ref->object = std::move(expr);
                expr = std::move(ref);
                continue;
            }
            if (check(TTokenKind::LBracket)) {
                advance();
                TJExprPtr idx = parseExpression();
                expect(TTokenKind::RBracket, "]");
                auto ix = makeTNode<TJExpr>();
                ix->kind = TJExprKind::Index;
                ix->pos = expr->pos;
                ix->pos.endLine = prev().line();
                ix->pos.endColumn = prev().column();
                ix->object = std::move(expr);
                ix->index = std::move(idx);
                expr = std::move(ix);
                continue;
            }
            if (check(TTokenKind::LParen)) {
                expr = parseCallArgs(std::move(expr));
                continue;
            }
            if (check(TTokenKind::PlusPlus) || check(TTokenKind::MinusMinus)) {
                TToken op = advance();
                auto unary = makeTNode<TJExpr>();
                unary->kind = TJExprKind::Unary;
                unary->op = op.text;
                unary->isPostfix = true;
                unary->pos = expr->pos;
                unary->pos.endLine = op.line();
                unary->pos.endColumn = op.column();
                unary->object = std::move(expr);
                expr = std::move(unary);
                continue;
            }
            return expr;
        }
    }

    TJExprPtr parseCallArgs(TJExprPtr&& callee) {
        expect(TTokenKind::LParen, "(");
        auto call = makeTNode<TJExpr>();
        call->kind = TJExprKind::Call;
        TNodePos calleePos = callee->pos;
        call->object = std::move(callee);
        if (!check(TTokenKind::RParen)) {
            call->args.reserve(4);
            while (true) {
                call->args.push_back(parseExpression());
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
        }
        expect(TTokenKind::RParen, ")");
        call->pos = calleePos;
        call->pos.endLine = prev().line();
        call->pos.endColumn = prev().column();
        return call;
    }

    bool looksLikeLambda() {
        if (isCurIdent("this") || atEnd()) return false;
        if (check(TTokenKind::Ident) && peekAt(1).kind == TTokenKind::Arrow)
            return true;
        if (!check(TTokenKind::LParen)) return false;
        std::size_t close = findMatchingParen(pos_);
        if (close == static_cast<std::size_t>(-1)) return false;
        return close + 1 < tokCount_ &&
               toks_[close + 1].kind == TTokenKind::Arrow;
    }

    TJExprPtr parseLambda() {
        TToken begin = current();
        auto expr = makeTNode<TJExpr>();
        expr->kind = TJExprKind::Lambda;
        if (check(TTokenKind::Ident)) {
            // Single untyped parameter: `x -> ...`
            expr->lambdaParams.emplace_back("",
                                            std::string(advance().text));
        } else {
            expect(TTokenKind::LParen, "(");
            if (!check(TTokenKind::RParen)) {
                while (true) {
                    if (isCurIdent("final")) advance();
                    std::string type;
                    std::string name;
                    // Parameter is `[Type] name` or just `name`.
                    // Speculative: parse a type; if the next token is an
                    // identifier, the type was real.
                    CursorSave save = saveCursor();
                    bool typed = false;
                    try {
                        TJTypeRef t;
                        parseType(t);
                        if (!atEnd() && isIdentTok(current())) {
                            type = t.name;
                            name = advance().text;
                            typed = true;
                        }
                    } catch (const TParseError&) {
                        typed = false;
                    }
                    if (!typed) {
                        restoreCursor(save);
                        name = expectIdent("lambda 参数名").text;
                    }
                    expr->lambdaParams.push_back({type, name});
                    if (!check(TTokenKind::Comma)) break;
                    advance();
                }
            }
            expect(TTokenKind::RParen, ")");
        }
        expect(TTokenKind::Arrow, "->");
        if (anonLambdaDepth_ >= 64)
            fail("TD-F-510", "匿名类/lambda 嵌套过深", posOf(begin));
        ++anonLambdaDepth_;
        if (check(TTokenKind::LBrace)) {
            expr->lambdaBlock = parseBlock();
        } else {
            expr->lambdaExpr = parseExpression();
        }
        --anonLambdaDepth_;
        expr->pos = rangeFrom(begin, prev());
        return expr;
    }

    TJExprPtr parsePrimary() {
        TToken begin = current();
        if (atEnd())
            failAtCurrent("TD-F-201", "期望表达式，实际为输入结束");
        if (looksLikeLambda()) return parseLambda();
        switch (current().kind) {
        case TTokenKind::IntLit:
        case TTokenKind::LongLit:
        case TTokenKind::FloatLit:
        case TTokenKind::DoubleLit:
        case TTokenKind::CharLit:
        case TTokenKind::StringLit:
        case TTokenKind::LongStringLit: {
            TToken t = advance();
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::Literal;
            expr->literalText = t.text;
            switch (t.kind) {
            case TTokenKind::IntLit: expr->literalKind = "int"; break;
            case TTokenKind::LongLit: expr->literalKind = "long"; break;
            case TTokenKind::FloatLit: expr->literalKind = "float"; break;
            case TTokenKind::DoubleLit: expr->literalKind = "double"; break;
            case TTokenKind::CharLit: expr->literalKind = "char"; break;
            case TTokenKind::StringLit:
            case TTokenKind::LongStringLit:
                expr->literalKind = "string";
                break;
            default: expr->literalKind = "int"; break;
            }
            expr->pos = posOf(t);
            return expr;
        }
        case TTokenKind::Keyword: {
            // .t literals written inside @code: 空 / 真 / 假.
            std::string text(current().text);
            if (text == "空" || text == "真" || text == "假") {
                advance();
                auto expr = makeTNode<TJExpr>();
                expr->kind = TJExprKind::Literal;
                expr->literalText = text;
                expr->literalKind = text == "空" ? "null" : "bool";
                expr->pos = posOf(begin);
                return expr;
            }
            failAtCurrent("TD-F-201",
                          "关键字 " + text + " 不能作表达式");
        }
        case TTokenKind::Ident: {
            std::string text(current().text);
            if (text == "true" || text == "false") {
                advance();
                auto expr = makeTNode<TJExpr>();
                expr->kind = TJExprKind::Literal;
                expr->literalText = text;
                expr->literalKind = "bool";
                expr->pos = posOf(begin);
                return expr;
            }
            if (text == "null" || text == "空") {
                advance();
                auto expr = makeTNode<TJExpr>();
                expr->kind = TJExprKind::Literal;
                expr->literalText = text;
                expr->literalKind = "null";
                expr->pos = posOf(begin);
                return expr;
            }
            if (text == "真" || text == "假") {
                advance();
                auto expr = makeTNode<TJExpr>();
                expr->kind = TJExprKind::Literal;
                expr->literalText = text;
                expr->literalKind = "bool";
                expr->pos = posOf(begin);
                return expr;
            }
            if (text == "this") {
                advance();
                auto expr = makeTNode<TJExpr>();
                expr->kind = TJExprKind::This;
                expr->pos = posOf(begin);
                return expr;
            }
            if (text == "super") {
                advance();
                auto expr = makeTNode<TJExpr>();
                expr->kind = TJExprKind::Super;
                expr->pos = posOf(begin);
                return expr;
            }
            if (text == "new") return parseNew();
            if (text == "class" || text == "void" || text == "package" ||
                text == "import" || text == "switch" || text == "case" ||
                text == "default" || text == "synchronized" ||
                text == "assert" || text == "throws" || text == "extends" ||
                text == "implements" || text == "enum" ||
                text == "interface" || text == "instanceof") {
                failAtCurrent("TD-F-201",
                              "关键字 " + text + " 不能作表达式");
            }
            advance();
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::Ident;
            expr->name = text;
            expr->pos = posOf(begin);
            return expr;
        }
        case TTokenKind::Hash:
            return parseHashRef();
        case TTokenKind::LParen: {
            advance();
            TJExprPtr inner = parseExpression();
            expect(TTokenKind::RParen, ")");
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::Paren;
            expr->object = inner;
            expr->pos = rangeFrom(begin, prev());
            return expr;
        }
        case TTokenKind::LBrace: {
            // Array initializer `{...}` (also `new int[]{...}` uses it).
            advance();
            auto expr = makeTNode<TJExpr>();
            expr->kind = TJExprKind::ArrayInit;
            if (!check(TTokenKind::RBrace)) {
                while (true) {
                    expr->arrayInit.push_back(parseExpression());
                    if (!check(TTokenKind::Comma)) break;
                    advance();
                    if (check(TTokenKind::RBrace)) break; // trailing comma
                }
            }
            expect(TTokenKind::RBrace, "}");
            expr->pos = rangeFrom(begin, prev());
            return expr;
        }
        default:
            failAtCurrent("TD-F-201", "期望表达式，实际为 " + describeCurrent());
        }
    }

    TJExprPtr parseNew() {
        TToken begin = advance(); // new
        auto expr = makeTNode<TJExpr>();
        parseType(expr->type, /*withDims=*/false);
        expr->pos = posOf(begin);
        if (check(TTokenKind::LBracket)) {
            // Array creation: new T[e][e]... [{...}]
            expr->kind = TJExprKind::NewArray;
            bool sawSize = false;
            bool sawEmptyDim = false;
            while (check(TTokenKind::LBracket)) {
                advance();
                if (check(TTokenKind::RBracket)) {
                    sawEmptyDim = true;
                    advance();
                    expr->arraySizes.push_back(nullptr);
                } else {
                    if (sawEmptyDim)
                        failAtCurrent("TD-F-201",
                                      "数组创建中带长度的维须在空维之前");
                    sawSize = true;
                    expr->arraySizes.push_back(parseExpression());
                    expect(TTokenKind::RBracket, "]");
                }
            }
            if (check(TTokenKind::LBrace)) {
                advance();
                if (!check(TTokenKind::RBrace)) {
                    while (true) {
                        expr->arrayInit.push_back(parseExpression());
                        if (!check(TTokenKind::Comma)) break;
                        advance();
                        if (check(TTokenKind::RBrace)) break;
                    }
                }
                expect(TTokenKind::RBrace, "}");
            } else if (!sawSize && sawEmptyDim) {
                failAtCurrent("TD-F-201",
                              "数组创建须带长度或初始化器");
            }
            expr->pos = rangeFrom(begin, prev());
            return expr;
        }
        // Instance creation: new T<...>(args) [ { anon class } ]
        expr->kind = TJExprKind::New;
        expect(TTokenKind::LParen, "(");
        if (!check(TTokenKind::RParen)) {
            while (true) {
                expr->args.push_back(parseExpression());
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
        }
        expect(TTokenKind::RParen, ")");
        if (check(TTokenKind::LBrace)) {
            if (anonLambdaDepth_ >= 64)
                fail("TD-F-510", "匿名类/lambda 嵌套过深", posOf(begin));
            ++anonLambdaDepth_;
            parseAnonClassBody(expr);
            --anonLambdaDepth_;
        }
        expr->pos = rangeFrom(begin, prev());
        return expr;
    }

    void parseAnonClassBody(const TJExprPtr& expr) {
        expect(TTokenKind::LBrace, "{");
        while (!atEnd() && !check(TTokenKind::RBrace)) {
            if (check(TTokenKind::Semicolon)) {
                advance();
                continue;
            }
            if (!looksLikeMemberDecl(true))
                failAtCurrent("TD-F-201", "匿名类体内期望成员声明");
            TJMemberDecl member;
            parseMemberDecl(member);
            if (member.kind == TJMemberKind::Method) {
                TJAnonMethod method;
                method.annotations = std::move(member.annotations);
                method.modifiers = std::move(member.modifiers);
                method.hasReturnType = member.hasType;
                method.returnType = std::move(member.type);
                method.name = std::move(member.name);
                method.params = std::move(member.params);
                method.body = std::move(member.body);
                method.pos = member.pos;
                expr->anonMethods.push_back(std::move(method));
            } else {
                auto stmt = makeTNode<TJStmt>();
                stmt->kind = TJStmtKind::Member;
                stmt->annotations = member.annotations;
                stmt->pos = member.pos;
                stmt->member = std::move(member);
                expr->anonMembers.push_back(std::move(stmt));
            }
        }
        if (atEnd())
            fail("TD-F-201", "匿名类体未闭合，缺少 }", whole_);
        advance(); // }
        if (expr->anonMethods.empty() && expr->anonMembers.empty())
            fail("TD-F-510", "匿名类须含至少一个成员", whole_);
    }

    TJAnonMethod parseAnonMethod() {
        TJAnonMethod m;
        TToken begin = current();
        m.pos = posOf(begin);
        while (!atEnd() && isIdentTok(current()) &&
               isJavaModifier(current().text)) {
            m.modifiers.emplace_back(advance().text);
        }
        // Return type is required (a missing one means a constructor).
        if (atEnd() || !isIdentTok(current()))
            failAtCurrent("TD-F-201", "匿名类方法须声明返回类型");
        {
            CursorSave save = saveCursor();
            try {
                parseType(m.returnType);
                if (atEnd() || !isIdentTok(current()))
                    throw TParseError("TD-F-201", "", 0, 0);
                m.hasReturnType = true;
            } catch (const TParseError&) {
                restoreCursor(save);
                failAtCurrent("TD-F-201", "匿名类方法须声明返回类型");
            }
        }
        m.name = expectIdent("方法名").text;
        expect(TTokenKind::LParen, "(");
        if (!check(TTokenKind::RParen)) {
            while (true) {
                m.params.emplace_back();
                TJParam& p = m.params.back();
                p.pos = posOf(current());
                if (isCurIdent("final")) {
                    advance();
                    p.isFinal = true;
                }
                parseType(p.type);
                if (check(TTokenKind::Ellipsis)) {
                    advance();
                    p.isVarArgs = true;
                }
                p.name = expectIdent("参数名").text;
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
        }
        expect(TTokenKind::RParen, ")");
        if (isCurIdent("throws"))
            failUnsupported("throws 声明不在方案 A 子集内");
        if (check(TTokenKind::Semicolon))
            failUnsupported("无方法体的方法声明不在方案 A 子集内");
        m.body = parseBlock();
        m.pos.endLine = prev().line();
        m.pos.endColumn = prev().column();
        return m;
    }

    // Parse one `#...` reference. Follows tiecc's parse_hash_ref (TD-F-402
    // wording): `#this`, `#name`, `#cls<type>`, `#ncls<type>`,
    // `#mem<expr>`, `#expr<expr>`, `#get<name>`, `#set<name>`,
    // `#sys<line|source|main_pkg|time>`, `#错误<码|信息>`.
    TJExprPtr parseHashRef() {
        TToken hash = advance(); // #
        if (atEnd() || !isIdentTok(current()))
            fail("TD-F-402", "# 后须跟引用名", posOf(hash));
        std::string name(current().text);
        TToken nameTok = advance();
        auto expr = makeTNode<TJExpr>();
        expr->kind = TJExprKind::Ref;
        expr->pos = rangeFrom(hash, nameTok);
        if (name == "this") {
            expr->refKind = TJRefKind::This;
            expr->refText = "this";
            return expr;
        }
        if (name == "cls" || name == "ncls" || name == "mem" ||
            name == "expr" || name == "get" || name == "set" ||
            name == "sys" || name == "错误") {
            if (!check(TTokenKind::Less))
                fail("TD-F-402", "#" + name + " 后须跟 <…>", posOf(hash));
            // Find the matching `>` by depth counting (`<` +1; `>` -1;
            // `>>` -2; `>>>` -3), mirroring tiecc's extract_refs scan.
            std::size_t j = pos_;
            int depth = 0;
            bool found = false;
            for (; j < tokCount_; ++j) {
                TTokenKind k = toks_[j].kind;
                if (k == TTokenKind::Less) ++depth;
                else if (k == TTokenKind::Greater) {
                    --depth;
                    if (depth == 0) { found = true; break; }
                } else if (k == TTokenKind::ShiftRight) {
                    depth -= 2;
                    if (depth <= 0) { found = true; break; }
                } else if (k == TTokenKind::ShiftRightUnsigned) {
                    depth -= 3;
                    if (depth <= 0) { found = true; break; }
                }
            }
            if (!found)
                fail("TD-F-402", "#" + name + "<…> 的尖括号未闭合",
                     posOf(hash));
            // Inner tokens are toks_[pos_+1 .. j-1]; the `<` is at pos_.
            std::size_t innerFirst = pos_ + 1;
            std::size_t innerLast = j - 1;
            std::string innerText = sliceText(innerFirst, innerLast);
            expr->pos.endLine = toks_[j].line();
            expr->pos.endColumn = toks_[j].column();
            if (name == "cls" || name == "ncls") {
                expr->refKind = name == "cls" ? TJRefKind::Cls
                                              : TJRefKind::NCls;
                expr->refText = innerText;
            } else if (name == "mem" || name == "expr") {
                expr->refKind = name == "mem" ? TJRefKind::Mem
                                              : TJRefKind::Expr;
                expr->refText = innerText;
                // Parse the inner slice as a Java expression (nested
                // parser over the same source).
                const std::size_t innerCount = j - innerFirst;
                if (innerCount == 0)
                    fail("TD-F-402", "#" + name + "<…> 内缺少表达式",
                         posOf(hash));
                CodeAParser innerParser(toks_ + innerFirst,
                                        innerCount, source_, whole_);
                expr->refInner = innerParser.parseSingleExpr();
                if (name == "expr") {
                    // A complex #expr must be wrapped in parens (tiecc).
                    bool wrapped =
                        innerCount >= 2 &&
                        toks_[innerFirst].kind == TTokenKind::LParen;
                    if (!wrapped) {
                        for (std::size_t ti = innerFirst; ti < j;
                             ++ti) {
                            const TToken& t = toks_[ti];
                            TTokenKind k = t.kind;
                            if (k == TTokenKind::Plus ||
                                k == TTokenKind::Minus ||
                                k == TTokenKind::Star ||
                                k == TTokenKind::Slash ||
                                k == TTokenKind::Percent ||
                                k == TTokenKind::Eq ||
                                k == TTokenKind::NotEq ||
                                k == TTokenKind::Less ||
                                k == TTokenKind::Greater ||
                                k == TTokenKind::LessEq ||
                                k == TTokenKind::GreaterEq ||
                                k == TTokenKind::Amp || k == TTokenKind::Pipe ||
                                k == TTokenKind::Caret) {
                                fail("TD-F-402",
                                     "#expr 的复杂表达式须用括号包起来",
                                     posOf(hash));
                            }
                        }
                    }
                }
            } else if (name == "get" || name == "set") {
                expr->refKind = name == "get" ? TJRefKind::Get
                                              : TJRefKind::Set;
                expr->refText = innerText;
                // Inside: only a name or a field access `a.b.c`.
                const std::size_t innerCount = j - innerFirst;
                bool ok = innerCount > 0 &&
                          toks_[innerFirst].kind ==
                              TTokenKind::Ident;
                for (std::size_t k = 1; ok && k < innerCount; ++k) {
                    if (k % 2 == 1)
                        ok = toks_[innerFirst + k].kind ==
                             TTokenKind::Dot;
                    else
                        ok = toks_[innerFirst + k].kind ==
                             TTokenKind::Ident;
                }
                if (!ok)
                    fail("TD-F-402",
                         "#" + name + "<…> 内只能写属性名或字段访问",
                         posOf(hash));
            } else if (name == "错误") {
                expr->refKind = TJRefKind::Error;
                expr->refText = innerText;
                if (innerText != "码" && innerText != "信息")
                    fail("TD-F-402", "未知的 #错误<" + innerText + ">",
                         posOf(hash));
            } else { // sys
                expr->refKind = TJRefKind::Sys;
                expr->refText = innerText;
                if (innerText != "line" && innerText != "source" &&
                    innerText != "main_pkg" && innerText != "time" &&
                    innerText != "debug")
                    fail("TD-F-402", "未知的 #sys<" + innerText + ">",
                         posOf(hash));
            }
            pos_ = j + 1; // consume through `>`
            return expr;
        }
        // Plain `#name`.
        expr->refKind = TJRefKind::Name;
        expr->refText = name;
        return expr;
    }
};

} // namespace

std::vector<TJStmtPtr> parseCodeBlock(const TToken* tokens,
                                      std::size_t count,
                                      const std::string& source,
                                      const TNodePos& wholeRange,
                                      bool memberContext) {
    if (count == 0)
        throw TParseError("TD-F-201", "@code 块为空", wholeRange.line,
                          wholeRange.column, wholeRange.endLine,
                          wholeRange.endColumn);
    CodeAParser parser(tokens, count, source, wholeRange,
                       memberContext);
    return parser.parseStatementList();
}

std::vector<TJStmtPtr> parseCodeBlock(
    const std::vector<TToken>& tokens, const std::string& source,
    const TNodePos& wholeRange, bool memberContext) {
    return parseCodeBlock(tokens.data(), tokens.size(), source,
                          wholeRange, memberContext);
}

std::vector<TJStmtPtr> parseCodeLine(const TToken* tokens,
                                     std::size_t count,
                                     const std::string& source,
                                     const TNodePos& wholeRange,
                                     bool memberContext) {
    if (count == 0)
        throw TParseError("TD-F-201", "行内 code 后无内容", wholeRange.line,
                          wholeRange.column, wholeRange.endLine,
                          wholeRange.endColumn);
    CodeAParser parser(tokens, count, source, wholeRange,
                       memberContext);
    return parser.parseStatementList();
}

std::vector<TJStmtPtr> parseCodeLine(
    const std::vector<TToken>& tokens, const std::string& source,
    const TNodePos& wholeRange, bool memberContext) {
    return parseCodeLine(tokens.data(), tokens.size(), source,
                         wholeRange, memberContext);
}

TJExprPtr parseCodeExpr(const TToken* tokens, std::size_t count,
                        const std::string& source,
                        const TNodePos& wholeRange) {
    if (count == 0)
        throw TParseError("TD-F-201", "行内 code 后无内容", wholeRange.line,
                          wholeRange.column, wholeRange.endLine,
                          wholeRange.endColumn);
    CodeAParser parser(tokens, count, source, wholeRange);
    return parser.parseSingleExpr();
}

TJExprPtr parseCodeExpr(const std::vector<TToken>& tokens,
                        const std::string& source,
                        const TNodePos& wholeRange) {
    return parseCodeExpr(tokens.data(), tokens.size(), source,
                         wholeRange);
}

} // namespace tfrontend
} // namespace aster
