// .t parser — src/parser/t_frontend/t_parser.cpp
//
// Recursive-descent .t parser (see t_parser.h for the coverage list).
// Modelled on tiecc's parser.cpp (same token-slice @code collection,
// same speculative else-if backtracking, same 假如/循环 forms) but
// written against our own lexer/AST; no tiecc code is copied.

#include "t_parser.h"

#include <cctype>
#include <utility>

#include "t_code_a.h"

namespace aster {
namespace tfrontend {
namespace {

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

TNodePos posOf(const TToken& t) {
    TNodePos p;
    p.line = t.line();
    p.column = t.column();
    p.endLine = t.line();
    p.endColumn = t.column();
    return p;
}

TNodePos rangeFrom(const TToken& first, const TToken& last) {
    TNodePos p;
    p.line = first.line();
    p.column = first.column();
    p.endLine = last.line();
    p.endColumn = last.column();
    return p;
}

TNodePos mergePos(const TNodePos& a, const TNodePos& b) {
    TNodePos p = a;
    p.endLine = b.endLine;
    p.endColumn = b.endColumn;
    return p;
}

// Result of collecting a @code slice: parsed Java statements + the raw
// source span + the @code..@end (or @code..line-end) position range.
struct CodeCollect {
    std::vector<TJStmtPtr> stmts;
    std::string rawText;
    TNodePos pos;
};

// ---------------------------------------------------------------------------
// The parser
// ---------------------------------------------------------------------------

class TParser {
public:
    TParser(std::vector<TToken> tokens, std::string source,
            std::string sourceFile)
        : toks_(std::move(tokens)), source_(std::move(source)),
          sourceFile_(std::move(sourceFile)) {}

    // Result of parsing a run of `@...` annotations. `hasCode` is set when
    // the run ended in a `@code` marker (block form); `codeMarker` is the
    // optional `(marker)` text, `codeToken` the `@code` marker token.
    struct AnnotationResult {
        std::vector<TAnnotation> annotations;
        bool hasCode = false;
        std::string codeMarker;
        bool hasCodeMarker = false;
        TToken codeToken;
    };

    TProgram parseProgram() {
        TProgram prog;
        prog.classes.reserve(8);
        prog.sourceFile = sourceFile_;
        bool sawPackage = false;
        while (true) {
            AnnotationResult ann = parseAnnotations();
            if (atEnd()) {
                if (!ann.annotations.empty() || ann.hasCode)
                    failAtCurrent("TD-F-201", "注解后缺少声明");
                break;
            }
            if (isKw("包名")) {
                // P6 batch 2: annotations before 包名 are package-level
                // annotations (@输出名("com.google.component") in
                // 组件/安卓_窗口组件基础类.t); they ride on the program
                // and lowering records them against the package name.
                if (ann.hasCode)
                    failAtCurrent("TD-F-201", "@code 不能出现在包名声明之前");
                for (auto& a : ann.annotations)
                    prog.packageAnnotations.push_back(std::move(a));
                if (sawPackage)
                    failAtCurrent("TD-F-201", "包名声明只能出现一次");
                if (!prog.classes.empty())
                    failAtCurrent("TD-F-201", "包名声明必须在所有类声明之前");
                sawPackage = true;
                prog.packageName = parsePackageDecl();
                continue;
            }
            if (isKw("类")) {
                prog.classes.emplace_back();
                parseClassDecl(std::move(ann), prog.classes.back());
                continue;
            }
            if (isKw("结束")) {
                failAtCurrent("TD-F-201", "顶层出现多余的“结束”");
            }
            failAtCurrent("TD-F-201", "期望包名声明或类声明");
        }
        prog.pos.line = 1;
        prog.pos.column = 1;
        prog.warnings = warnings_;
        return prog;
    }

    // -- top level ----------------------------------------------------------

    std::string parsePackageDecl() {
        advance(); // 包名
        std::string name(expectName("包名").text);
        while (check(TTokenKind::Dot)) {
            advance();
            name += ".";
            name += expectName("包名").text;
        }
        match(TTokenKind::Semicolon);
        return name;
    }

    // Fat decl structs parse in place into their vector
    // slot (2026-12-20 energy6): the by-value forms
    // constructed a second TMember (1,360 B) / TClassDecl /
    // TMethodDecl / TTypeRef and move-assigned it into
    // place per declaration (TMember move ctor alone was
    // ~1.5% of diagnose-t).
    void parseClassDecl(AnnotationResult&& ann, TClassDecl& cls) {
        cls.annotations = std::move(ann.annotations);
        TToken begin = current();
        advance(); // 类
        cls.name = expectName("类名").text;
        // Generics: `<T, U = 默认类型>`.
        if (check(TTokenKind::Less)) {
            advance();
            while (true) {
                cls.genericParams.emplace_back();
                TGenericParam& gp = cls.genericParams.back();
                gp.name = expectName("泛型参数名").text;
                if (check(TTokenKind::Assign)) {
                    advance();
                    gp.hasDefault = true;
                    parseTypeRef(gp.defaultType);
                }
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
            expectGreater();
        }
        // Single inheritance: `: 基类`.
        if (check(TTokenKind::Colon)) {
            advance();
            cls.hasBase = true;
            parseTypeRef(cls.base);
        }
        // Members until `结束 类`. TMember is fat (all decl
        // variants inline, ~1.4 KB), so vector growth moves
        // were a visible parse cost. Reserve 12 (energy7,
        // measured distribution over the 79-file basic
        // library: 369 classes, median 5 members, mean
        // 10.7, 297 classes <= 12): the old reserve(32)
        // allocated ~43 KB per class, most of it never
        // touched and retained in the program; 12 covers
        // four fifths of classes with no growth at ~16 KB.
        cls.members.reserve(12);
        while (true) {
            AnnotationResult mAnn = parseAnnotations();
            if (atEnd())
                failAtCurrent("TD-F-201",
                              "类“" + cls.name + "”缺少“结束 类”");
            if (isKw("结束")) {
                if (!mAnn.annotations.empty() || mAnn.hasCode)
                    failAtCurrent("TD-F-201", "注解后缺少类成员");
                advance(); // 结束
                if (!isKw("类"))
                    failAtCurrent("TD-F-201", "期望“结束 类”");
                advance(); // 类
                break;
            }
            cls.members.emplace_back();
            parseMember(std::move(mAnn), cls.members.back());
        }
        cls.pos = rangeFrom(begin, prev());
    }

    // -- annotations --------------------------------------------------------

    AnnotationResult parseAnnotations() {
        AnnotationResult result;
        while (check(TTokenKind::At)) {
            TToken at = advance(); // @
            if (isTName(current(), "code")) {
                // @code block marker (optionally @code(marker)).
                TToken codeTok = advance(); // code
                result.hasCode = true;
                result.codeToken = codeTok;
                if (check(TTokenKind::LParen)) {
                    advance();
                    TToken marker = expectName("@code 标记");
                    result.codeMarker = marker.text;
                    result.hasCodeMarker = true;
                    expect(TTokenKind::RParen, ")");
                }
                return result;
            }
            if (isKw("end")) {
                // `@end` with no preceding @code: stray marker.
                failAt(at, "TD-F-201", "@end 没有对应的 @code");
            }
            result.annotations.emplace_back();
            parseOneAnnotation(at, result.annotations.back());
        }
        return result;
    }

    void parseOneAnnotation(const TToken& at, TAnnotation& ann) {
        ann.pos = posOf(at);
        // Dotted name: `@安卓资源.图片`.
        ann.name = expectName("注解名").text;
        while (check(TTokenKind::Dot)) {
            advance();
            ann.name += ".";
            ann.name += expectName("注解名").text;
        }
        if (check(TTokenKind::LParen)) {
            advance();
            if (!check(TTokenKind::RParen)) {
                while (true) {
                    ann.args.emplace_back();
                    parseAnnotationArg(ann.args.back());
                    if (!check(TTokenKind::Comma)) break;
                    advance();
                }
            }
            expect(TTokenKind::RParen, ")");
        }
        // Chained suffixes: `.仅编译`, `.节点("")` (possibly repeated).
        while (check(TTokenKind::Dot)) {
            advance();
            TAnnotationChain chain;
            chain.name = expectName("注解链后缀").text;
            chain.pos = posOf(prev());
            if (check(TTokenKind::LParen)) {
                advance();
                if (!check(TTokenKind::RParen)) {
                    while (true) {
                        chain.args.emplace_back();
                        parseAnnotationArg(chain.args.back());
                        if (!check(TTokenKind::Comma)) break;
                        advance();
                    }
                }
                expect(TTokenKind::RParen, ")");
            }
            ann.chain.push_back(std::move(chain));
        }
        ann.pos.endLine = prev().line();
        ann.pos.endColumn = prev().column();
    }

    void parseAnnotationArg(TAnnotationArg& arg) {
        arg.pos = posOf(current());
        // Named arg: `name = expr` (name may be `$name` for a
        // parent-layout property inside a table).
        if (check(TTokenKind::Dollar) ||
            (isIdentTok(current()) &&
             peek(1).kind == TTokenKind::Assign)) {
            if (check(TTokenKind::Dollar)) {
                advance();
                arg.isParentLayoutProp = true;
            }
            arg.name = expectName("注解参数名").text;
            expect(TTokenKind::Assign, "=");
            arg.value = parseAnnotationArgValue();
            arg.pos.endLine = prev().line();
            arg.pos.endColumn = prev().column();
            return;
        }
        arg.value = parseAnnotationArgValue();
        arg.pos.endLine = prev().line();
        arg.pos.endColumn = prev().column();
    }

    // An annotation argument value: a table `{k=v, $k=v}`, an array
    // literal, a generic type (speculative), or a general expression.
    TExprPtr parseAnnotationArgValue() {
        if (check(TTokenKind::LBrace)) return parseTableOrArrayLiteral();
        // Speculative generic type: `集合<文本>` — only when the shape is
        // unambiguously a type (generic args / array dims / nullable) and
        // the value ends the argument. Bare dotted names stay Name
        // expressions (e.g. `@附加权限(安卓权限.文件权限_读取)`).
        if (isIdentTok(current()) && peek(1).kind == TTokenKind::Less) {
            std::size_t save = pos_;
            try {
                auto e = makeTNode<TExpr>();
                parseTypeRef(e->type);
                if (check(TTokenKind::Comma) ||
                    check(TTokenKind::RParen)) {
                    e->kind = TExprKind::TypeName;
                    e->pos = e->type.pos;
                    return e;
                }
            } catch (const TParseError&) {
                // Not a type after all; fall through to expression.
            }
            pos_ = save;
        }
        return parseExpression();
    }

    // -- members ------------------------------------------------------------

    void parseMember(AnnotationResult&& ann, TMember& member) {
        if (ann.hasCode) {
            if (!ann.annotations.empty())
                failAt(ann.codeToken, "TD-F-201",
                       "@code 不能与其他注解并用");
            member.kind = TMemberKind::CodeBlock;
            CodeCollect collected =
                collectCodeBlock(ann.codeToken, /*memberContext=*/true);
            member.javaStmts = std::move(collected.stmts);
            member.javaMarker =
                ann.hasCodeMarker ? ann.codeMarker : std::string();
            member.javaRawText = std::move(collected.rawText);
            member.annotations = std::move(ann.annotations);
            member.pos = collected.pos;
            return;
        }
        if (isTName(current(), "code")) {
            TToken codeTok = advance(); // code
            member.kind = TMemberKind::CodeBlock;
            CodeCollect collected =
                collectCodeLine(codeTok, /*memberContext=*/true);
            member.javaStmts = std::move(collected.stmts);
            member.javaRawText = std::move(collected.rawText);
            member.annotations = std::move(ann.annotations);
            member.pos = collected.pos;
            return;
        }
        if (isKw("变量") || isKw("常量")) {
            member.kind = TMemberKind::Field;
            parseFieldDecl(std::move(ann.annotations), member.field);
            member.pos = member.field.pos;
            return;
        }
        if (isKw("方法")) {
            member.kind = TMemberKind::Method;
            parseMethodDecl(std::move(ann.annotations), member.method);
            member.pos = member.method.pos;
            return;
        }
        if (isKw("属性读") || isKw("属性写")) {
            member.kind = TMemberKind::Property;
            parsePropertyDecl(std::move(ann.annotations),
                              member.property);
            member.pos = member.property.pos;
            return;
        }
        if (isKw("定义事件")) {
            member.kind = TMemberKind::EventDecl;
            parseEventDecl(std::move(ann.annotations),
                           member.eventDecl);
            member.pos = member.eventDecl.pos;
            return;
        }
        if (isKw("事件")) {
            member.kind = TMemberKind::EventBlock;
            parseEventBlock(std::move(ann.annotations),
                            member.eventBlock);
            member.pos = member.eventBlock.pos;
            return;
        }
        if (isTName(current(), "接口")) {
            failAtCurrent("TD-F-201",
                          ".t 不支持接口声明（接口类只含方法签名，"
                          "见 DESIGN D-16）");
        }
        failAtCurrent("TD-F-201",
                      "期望类成员（变量 / 常量 / 方法 / 属性读写器 / "
                      "定义事件 / 事件块 / @code）");
    }

    void parseFieldDecl(std::vector<TAnnotation>&& annotations,
                        TFieldDecl& field) {
        field.annotations = std::move(annotations);
        TToken begin = advance(); // 变量 / 常量
        field.isConst = (begin.text == "常量");
        field.name = expectName("变量名").text;
        if (check(TTokenKind::Colon)) {
            advance();
            field.hasType = true;
            parseTypeRef(field.type);
        }
        if (check(TTokenKind::Assign)) {
            TToken eq = advance();
            checkOperandAfter(eq);
            field.hasInit = true;
            field.init = parseExpression();
        }
        match(TTokenKind::Semicolon);
        field.pos = rangeFrom(begin, prev());
    }

    void parseMethodDecl(std::vector<TAnnotation>&& annotations,
                         TMethodDecl& method) {
        method.annotations = std::move(annotations);
        TToken begin = advance(); // 方法
        // Operator name: `方法 =(...)`, `方法 + (...)`, `方法 [](...)`,
        // `方法 []=(...)`, `方法 ==(...)`, `方法 ?(...)`, ...
        if (isOperatorToken(current()) || check(TTokenKind::LBracket)) {
            method.isOperator = true;
            if (check(TTokenKind::LBracket)) {
                advance(); // [
                expect(TTokenKind::RBracket, "]");
                method.name = "[]";
                if (check(TTokenKind::Assign)) {
                    advance();
                    method.name = "[]=";
                }
            } else {
                method.name = advance().text;
            }
        } else {
            method.name = expectName("方法名").text;
        }
        expect(TTokenKind::LParen, "(");
        parseParamList(method.params);
        expect(TTokenKind::RParen, ")");
        // Optional return type — only when `:` is on the same line as `)`.
        if (check(TTokenKind::Colon) &&
            current().line() == prev().line()) {
            advance();
            method.hasReturnType = true;
            parseTypeRef(method.returnType);
        }
        // Body: single-line `= ...` or a block ending in `结束 方法`.
        if (check(TTokenKind::Assign)) {
            TToken eq = advance(); // =
            if (check(TTokenKind::Ellipsis)) {
                advance();
                method.bodyKind = TMethodBodyKind::Placeholder;
            } else if (isKw("返回")) {
                TToken ret = advance(); // 返回
                auto retExpr = makeTNode<TExpr>();
                retExpr->kind = TExprKind::Return;
                retExpr->pos = posOf(ret);
                if (!atEnd() && current().line() == ret.line() &&
                    !check(TTokenKind::Semicolon) &&
                    !isKw("结束")) {
                    retExpr->object = parseExpression();
                    retExpr->pos.endLine = prev().line();
                    retExpr->pos.endColumn = prev().column();
                }
                match(TTokenKind::Semicolon);
                method.bodyKind = TMethodBodyKind::SingleExpr;
                method.singleExpr = retExpr;
            } else if (isTName(current(), "code")) {
                TToken codeTok = advance(); // code
                std::string raw;
                method.singleCode = parseInlineCodeExpr(codeTok, &raw);
                method.singleCodeRaw = raw;
                method.bodyKind = TMethodBodyKind::SingleCode;
                match(TTokenKind::Semicolon);
            } else {
                checkOperandAfter(eq);
                method.bodyKind = TMethodBodyKind::SingleExpr;
                method.singleExpr = parseExpression();
                match(TTokenKind::Semicolon);
            }
        } else {
            method.bodyKind = TMethodBodyKind::Block;
            method.body = parseStatementsUntilEnd("方法");
        }
        method.pos = rangeFrom(begin, prev());
    }

    void parseParamList(std::vector<TParam>& params) {
        if (check(TTokenKind::RParen)) return;
        params.reserve(4);
        while (true) {
            params.emplace_back();
            TParam& param = params.back();
            param.pos = posOf(current());
            param.name = expectName("参数名").text;
            if (check(TTokenKind::Colon)) {
                advance();
                param.hasType = true;
                parseTypeRef(param.type);
            }
            if (check(TTokenKind::Assign)) {
                TToken eq = advance();
                checkOperandAfter(eq);
                param.hasDefault = true;
                param.defaultExpr = parseExpression();
            }
            param.pos.endLine = prev().line();
            param.pos.endColumn = prev().column();
            if (!check(TTokenKind::Comma)) break;
            advance();
        }
    }

    void parsePropertyDecl(std::vector<TAnnotation>&& annotations,
                           TPropertyDecl& prop) {
        prop.annotations = std::move(annotations);
        TToken begin = advance(); // 属性读 / 属性写
        prop.kind = (begin.text == "属性读") ? TPropertyKind::Read
                                            : TPropertyKind::Write;
        prop.name = expectName("属性名").text;
        expect(TTokenKind::LParen, "(");
        parseParamList(prop.params);
        expect(TTokenKind::RParen, ")");
        if (prop.kind == TPropertyKind::Read) {
            expect(TTokenKind::Colon, ":");
            prop.hasReturnType = true;
            parseTypeRef(prop.returnType);
        } else if (check(TTokenKind::Colon)) {
            failAtCurrent("TD-F-201", "属性写不能有返回类型");
        }
        prop.body = parseStatementsUntilEnd("属性");
        prop.pos = rangeFrom(begin, prev());
    }

    void parseEventDecl(std::vector<TAnnotation>&& annotations,
                        TEventDecl& event) {
        event.annotations = std::move(annotations);
        TToken begin = advance(); // 定义事件
        event.name = expectName("事件名").text;
        expect(TTokenKind::LParen, "(");
        parseParamList(event.params);
        expect(TTokenKind::RParen, ")");
        if (check(TTokenKind::Colon) &&
            current().line() == prev().line()) {
            advance();
            event.hasReturnType = true;
            parseTypeRef(event.returnType);
        }
        match(TTokenKind::Semicolon);
        event.pos = rangeFrom(begin, prev());
    }

    void parseEventBlock(std::vector<TAnnotation>&& annotations,
                         TEventBlock& block) {
        block.annotations = std::move(annotations);
        TToken begin = advance(); // 事件
        if (isIdentTok(current()) &&
            peek(1).kind == TTokenKind::LParen) {
            // Bare override form 事件 被启动() (the 线程 subclass
            // shape): no target, the name is the event itself and
            // the handler belongs to 本对象. A target is never a
            // call, so name+'(' cannot be the target form;
            // previously a parse error, so no existing program
            // changes meaning.
            block.eventName = expectName("事件名").text;
            block.target = nullptr;
        } else {
            // Target: a postfix expression only (no binary
            // operators, no `:` cast) — the `:` after the target
            // separates the event name.
            block.target = parsePostfixOnly();
            expect(TTokenKind::Colon, ":");
            block.eventName = expectName("事件名").text;
        }
        expect(TTokenKind::LParen, "(");
        parseParamList(block.params);
        expect(TTokenKind::RParen, ")");
        if (check(TTokenKind::Colon) &&
            current().line() == prev().line()) {
            advance();
            block.hasReturnType = true;
            parseTypeRef(block.returnType);
        }
        block.body = parseStatementsUntilEnd("事件");
        block.pos = rangeFrom(begin, prev());
    }

    // -- statements ---------------------------------------------------------

    // Parse statements until `结束 <endKind>`; consumes the `结束 <kind>`
    // pair and returns the body.
    std::vector<TStmtPtr> parseStatementsUntilEnd(const char* endKind) {
        std::vector<TStmtPtr> stmts;
        if (!isKw("结束")) stmts.reserve(8);
        while (true) {
            if (atEnd())
                failAtCurrent("TD-F-201",
                              std::string("缺少“结束 ") + endKind + "”");
            if (isKw("结束")) {
                advance(); // 结束
                if (!isTName(current(), endKind))
                    failAtCurrent("TD-F-201",
                                  std::string("期望“结束 ") + endKind +
                                      "”");
                advance();
                break;
            }
            stmts.push_back(parseStatement());
        }
        return stmts;
    }

    TStmtPtr parseStatement() {
        if (isKw("变量") || isKw("常量")) {
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::VarDecl;
            parseFieldDecl({}, stmt->field);
            stmt->pos = stmt->field.pos;
            return stmt;
        }
        if (isKw("如果")) return parseIf();
        if (isKw("假如")) return parseMatch();
        if (isKw("循环")) return parseLoop();
        if (isKw("返回")) {
            TToken begin = advance(); // 返回
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::Return;
            stmt->pos = posOf(begin);
            // 返回() is a valueless return (P6 batch 3:
            // 组件/安卓_可视化组件.t:491), not an empty tuple.
            if (check(TTokenKind::LParen) &&
                peek(1).kind == TTokenKind::RParen &&
                current().line() == begin.line()) {
                advance();
                advance();
                match(TTokenKind::Semicolon);
                stmt->pos.endLine = prev().line();
                stmt->pos.endColumn = prev().column();
                return stmt;
            }
            if (!atEnd() && current().line() == begin.line() &&
                !check(TTokenKind::Semicolon) && !isKw("结束")) {
                stmt->expr = parseExpression();
                stmt->pos.endLine = prev().line();
                stmt->pos.endColumn = prev().column();
            }
            match(TTokenKind::Semicolon);
            return stmt;
        }
        if (isKw("退出循环")) {
            TToken begin = advance();
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::BreakLoop;
            stmt->pos = posOf(begin);
            match(TTokenKind::Semicolon);
            return stmt;
        }
        if (isKw("跳过循环")) {
            TToken begin = advance();
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::ContinueLoop;
            stmt->pos = posOf(begin);
            match(TTokenKind::Semicolon);
            return stmt;
        }
        if (isKw("尝试")) return parseTry();
        if (isKw("抛出")) {
            TToken begin = advance(); // 抛出
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::Throw;
            stmt->pos = posOf(begin);
            if (atEnd() || current().line() != begin.line() ||
                check(TTokenKind::Semicolon) || isKw("结束"))
                failAt(begin, "TD-F-201", "抛出后缺少要抛出的表达式");
            stmt->expr = parseExpression();
            match(TTokenKind::Semicolon);
            stmt->pos.endLine = prev().line();
            stmt->pos.endColumn = prev().column();
            return stmt;
        }
        if (isKw("订阅事件") || isKw("取消订阅事件")) {
            bool unsubscribe = isKw("取消订阅事件");
            TToken begin = advance(); // 订阅事件 / 取消订阅事件
            auto stmt = makeTNode<TStmt>();
            stmt->kind = unsubscribe ? TStmtKind::UnsubscribeEvent
                                     : TStmtKind::SubscribeEvent;
            stmt->pos = posOf(begin);
            if (check(TTokenKind::LParen)) {
                // Documented empty form 订阅事件() (结绳语法.md
                // 订阅事件节): subscribe every handler of the
                // current class.
                advance();
                expect(TTokenKind::RParen, ")");
            } else {
                // Target form 订阅事件 <变量> (P6 batch 3:
                // 组件/安卓_列表框类组件.t:214/323/438, target
                // 适配器对象). Tiecode's SubscribeEventTree.vars
                // is "要订阅事件的变量" (headers/tiec/tree.h), so
                // the bare identifier names the variable whose
                // events are subscribed. Only the single-target
                // form occurs in the library; a multi-target
                // separator is unobserved and not invented here.
                stmt->subscribeTargets.emplace_back(
                    expectName("订阅事件目标变量").text);
                if (check(TTokenKind::Comma))
                    failAtCurrent(
                        "TD-F-201",
                        "订阅事件多目标形态在基本库中未出现，"
                        "分隔符未定，不猜测");
            }
            match(TTokenKind::Semicolon);
            stmt->pos.endLine = prev().line();
            stmt->pos.endColumn = prev().column();
            return stmt;
        }
        if (isKw("事件")) {
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::EventBlock;
            stmt->eventBlock = makeTNode<TEventBlock>();
            parseEventBlock({}, *stmt->eventBlock);
            stmt->pos = stmt->eventBlock->pos;
            return stmt;
        }
        if (check(TTokenKind::At)) {
            AnnotationResult ann = parseAnnotations();
            if (ann.hasCode) {
                if (!ann.annotations.empty())
                    failAt(ann.codeToken, "TD-F-201",
                           "@code 不能与其他注解并用");
                auto stmt = makeTNode<TStmt>();
                stmt->kind = TStmtKind::CodeBlock;
                CodeCollect collected = collectCodeBlock(ann.codeToken);
                stmt->javaStmts = std::move(collected.stmts);
                stmt->javaMarker = ann.hasCodeMarker
                                       ? ann.codeMarker
                                       : std::string();
                stmt->javaRawText = std::move(collected.rawText);
                stmt->pos = collected.pos;
                return stmt;
            }
            failAtCurrent("TD-F-201",
                          "注解只能用于声明，语句前只允许 @code");
        }
        if (isTName(current(), "code")) {
            TToken codeTok = advance(); // code
            auto stmt = makeTNode<TStmt>();
            stmt->kind = TStmtKind::CodeStmt;
            CodeCollect collected = collectCodeLine(codeTok);
            stmt->javaStmts = std::move(collected.stmts);
            stmt->javaRawText = std::move(collected.rawText);
            stmt->pos = collected.pos;
            return stmt;
        }
        if (isKw("类") ||
            (isKw("方法") && peek(1).kind != TTokenKind::LParen) ||
            isKw("定义事件") ||
            isKw("属性读") || isKw("属性写") || isKw("包名")) {
            failAtCurrent("TD-F-201", "该声明只能出现在类成员位置");
        }
        auto stmt = makeTNode<TStmt>();
        stmt->kind = TStmtKind::ExprStmt;
        stmt->expr = parseExpression();
        stmt->pos = stmt->expr->pos;
        match(TTokenKind::Semicolon);
        return stmt;
    }

    // 尝试 ... [捕获(名 [: 类型]) ...] [最终 ...] 结束 尝试
    // (web-only extension; at least one of 捕获/最终 required).
    std::vector<TStmtPtr> parseTryBody() {
        std::vector<TStmtPtr> stmts;
        while (true) {
            if (atEnd())
                failAtCurrent("TD-F-201", "缺少“结束 尝试”");
            if (isKw("捕获") || isKw("最终") || isKw("结束")) break;
            stmts.push_back(parseStatement());
        }
        return stmts;
    }
    TStmtPtr parseTry() {
        TToken begin = advance(); // 尝试
        auto stmt = makeTNode<TStmt>();
        stmt->kind = TStmtKind::Try;
        stmt->pos = posOf(begin);
        stmt->body = parseTryBody();
        if (isKw("捕获")) {
            advance();
            stmt->hasCatch = true;
            expect(TTokenKind::LParen, "(");
            stmt->catchName = expectName("捕获变量名").text;
            if (check(TTokenKind::Colon)) {
                advance();
                stmt->catchHasType = true;
                parseTypeRef(stmt->catchType);
            }
            expect(TTokenKind::RParen, ")");
            stmt->catchBody = parseTryBody();
        }
        if (isKw("最终")) {
            advance();
            stmt->hasFinally = true;
            stmt->finallyBody = parseTryBody();
        }
        if (!stmt->hasCatch && !stmt->hasFinally)
            failAt(begin, "TD-F-201",
                   "尝试必须带捕获或最终（或两者）");
        if (!isKw("结束"))
            failAtCurrent("TD-F-201", "期望“结束 尝试”");
        advance();
        if (!isTName(current(), "尝试"))
            failAtCurrent("TD-F-201", "期望“结束 尝试”");
        advance();
        stmt->pos.endLine = prev().line();
        stmt->pos.endColumn = prev().column();
        return stmt;
    }

    // Statements of an 如果 branch: until 否则 / 结束 / EOF.
    std::vector<TStmtPtr> parseIfBody() {
        std::vector<TStmtPtr> stmts;
        if (!isKw("否则") && !isKw("结束")) stmts.reserve(8);
        while (true) {
            if (atEnd())
                failAtCurrent("TD-F-201", "缺少“结束 如果”");
            if (isKw("否则") || isKw("结束")) break;
            stmts.push_back(parseStatement());
        }
        return stmts;
    }

    TStmtPtr parseIf() {
        auto stmt = makeTNode<TStmt>();
        stmt->kind = TStmtKind::If;
        TToken begin = advance(); // 如果
        stmt->pos = posOf(begin);
        stmt->cond = parseExpression();
        if (isKw("则")) advance();
        stmt->thenStmts = parseIfBody();
        // `否则 <cond>` — else-if. Speculative: parse the condition;
        // it is an else-if only when followed by 则, or when the
        // condition is a comparison / logical expression (mirrors tiecc).
        while (isKw("否则")) {
            std::size_t save = pos_;
            bool isElseIf = false;
            TExprPtr cond;
            try {
                advance(); // 否则
                cond = parseExpression();
                if (isKw("则")) {
                    advance();
                    isElseIf = true;
                } else if (cond->kind == TExprKind::Binary &&
                           (cond->op == "==" || cond->op == "!=" ||
                            cond->op == "<" || cond->op == ">" ||
                            cond->op == "<=" || cond->op == ">=" ||
                            cond->op == "且" || cond->op == "或" ||
                            cond->op == "&&" || cond->op == "||")) {
                    isElseIf = true;
                }
            } catch (const TParseError&) {
                isElseIf = false;
            }
            if (!isElseIf) {
                pos_ = save;
                break;
            }
            TIfBranch branch;
            branch.cond = cond;
            branch.pos = cond->pos;
            branch.stmts = parseIfBody();
            stmt->elseIfs.push_back(std::move(branch));
        }
        if (isKw("否则")) {
            advance();
            stmt->hasElse = true;
            stmt->elseStmts = parseIfBody();
        }
        if (!isKw("结束"))
            failAtCurrent("TD-F-201", "期望“结束 如果”");
        advance(); // 结束
        if (!isKw("如果"))
            failAtCurrent("TD-F-201", "期望“结束 如果”");
        advance(); // 如果
        stmt->pos.endLine = prev().line();
        stmt->pos.endColumn = prev().column();
        return stmt;
    }

    // Statements of a 假如 case / else branch: until 是 / 否则 / 结束.
    std::vector<TStmtPtr> parseMatchBody() {
        std::vector<TStmtPtr> stmts;
        while (true) {
            if (atEnd())
                failAtCurrent("TD-F-201", "缺少“结束 假如”");
            if (isKw("是") || isKw("否则") || isKw("结束")) break;
            stmts.push_back(parseStatement());
        }
        return stmts;
    }

    TStmtPtr parseMatch() {
        auto stmt = makeTNode<TStmt>();
        stmt->kind = TStmtKind::Match;
        TToken begin = advance(); // 假如
        stmt->pos = posOf(begin);
        stmt->matchValue = parseExpression();
        while (true) {
            if (atEnd())
                failAtCurrent("TD-F-201", "缺少“结束 假如”");
            if (isKw("结束")) {
                advance(); // 结束
                if (!isKw("假如"))
                    failAtCurrent("TD-F-201", "期望“结束 假如”");
                advance(); // 假如
                break;
            }
            if (isKw("否则")) {
                advance();
                stmt->hasElse = true;
                stmt->elseStmts = parseMatchBody();
                continue;
            }
            if (isKw("是")) {
                TMatchCase mc;
                TToken isTok = advance(); // 是
                mc.pos = posOf(isTok);
                while (true) {
                    mc.matches.push_back(parseExpression());
                    // Another match only when the `,` is on the same
                    // line as the previous match expression.
                    if (check(TTokenKind::Comma) &&
                        current().line() == prev().line()) {
                        advance();
                        continue;
                    }
                    break;
                }
                mc.stmts = parseMatchBody();
                mc.pos.endLine = prev().line();
                mc.pos.endColumn = prev().column();
                stmt->cases.push_back(std::move(mc));
                continue;
            }
            failAtCurrent("TD-F-201",
                          "假如块内期望“是”或“否则”或“结束 假如”");
        }
        stmt->pos.endLine = prev().line();
        stmt->pos.endColumn = prev().column();
        return stmt;
    }

    TStmtPtr parseLoop() {
        auto stmt = makeTNode<TStmt>();
        stmt->kind = TStmtKind::Loop;
        TToken begin = advance(); // 循环
        stmt->pos = posOf(begin);
        expect(TTokenKind::LParen, "(");
        TLoopForm form;
        // Counting form: first token is an identifier followed by `,`
        // (`循环(i, 0, 10[, 2])`).
        if (isIdentTok(current()) &&
            peek(1).kind == TTokenKind::Comma) {
            form.kind = TLoopKind::Count;
            form.varName = advance().text;
            advance(); // ,
            // P6 batch 2: an empty slot is an omitted value, like a
            // call hole (`循环(i,,取数组长度(字段集))` in JVM_反射.t:
            // start omitted = 0). The end slot may not be omitted.
            std::vector<TExprPtr> exprs;
            while (true) {
                if (check(TTokenKind::Comma) ||
                    check(TTokenKind::RParen))
                    exprs.push_back(nullptr);
                else
                    exprs.push_back(parseExpression());
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
            if (exprs.size() == 1) {
                form.end = exprs[0];
            } else if (exprs.size() == 2) {
                form.start = exprs[0];
                form.end = exprs[1];
            } else if (exprs.size() == 3) {
                form.start = exprs[0];
                form.end = exprs[1];
                form.step = exprs[2];
            } else {
                failAtCurrent("TD-F-201",
                              "计数循环最多三个表达式（起始、结束、步长）");
            }
            if (!form.end)
                failAtCurrent("TD-F-201", "计数循环缺少结束表达式");
        } else {
            TExprPtr first = parseExpression();
            if (check(TTokenKind::Arrow)) {
                advance(); // ->
                form.kind = TLoopKind::ForEach;
                form.iterable = first;
                std::string firstVar(expectName("循环变量名").text);
                if (check(TTokenKind::Comma)) {
                    advance();
                    form.keyVar = firstVar;
                    form.valueVar = expectName("循环变量名").text;
                } else {
                    form.valueVar = firstVar;
                }
            } else {
                form.kind = TLoopKind::While;
                form.cond = first;
            }
        }
        expect(TTokenKind::RParen, ")");
        stmt->loop = form;
        stmt->body = parseStatementsUntilEnd("循环");
        stmt->pos.endLine = prev().line();
        stmt->pos.endColumn = prev().column();
        return stmt;
    }

    // -- @code collection ---------------------------------------------------

    // Raw source span covered by a token range (byte offsets).
    std::string rawSpanText(std::size_t begin,
                            std::size_t end) const {
        if (begin >= end) return "";
        std::size_t from = toks_[begin].pos.byteOffset;
        std::size_t to = toks_[end - 1].pos.byteOffset +
                         toks_[end - 1].byteLength;
        if (from <= to && to <= source_.size())
            return source_.substr(from, to - from);
        return "";
    }

    // Collect a `@code ... @end` block starting right after the `@code`
    // marker (the marker token itself is `codeTok`). The slice
    // is the token range [begin, pos_) in toks_ -- a view, not
    // the per-token copy this used to build (2026-12-19
    // energy3); toks_ is not mutated while it is parsed.
    CodeCollect collectCodeBlock(const TToken& codeTok,
                                 bool memberContext = false) {
        CodeCollect collected;
        collected.pos = posOf(codeTok);
        const std::size_t begin = pos_;
        while (true) {
            if (atEnd())
                failAt(codeTok, "TD-F-201", "@code 块未闭合，缺少 @end");
            if (check(TTokenKind::At) && isTName(peek(1), "end")) {
                break;
            }
            advance();
        }
        const std::size_t end = pos_;
        advance(); // @
        advance(); // end
        collected.pos.endLine = prev().line();
        collected.pos.endColumn = prev().column();
        collected.rawText = rawSpanText(begin, end);
        collected.stmts = parseCodeBlock(
            toks_.data() + begin, end - begin, source_,
            collected.pos, memberContext);
        return collected;
    }

    // Collect a single-line `code ...` statement: all tokens on the same
    // line as `codeTok` (after it).
    CodeCollect collectCodeLine(const TToken& codeTok,
                                bool memberContext = false) {
        CodeCollect collected;
        collected.pos = posOf(codeTok);
        const std::size_t begin = pos_;
        while (!atEnd() && current().line() == codeTok.line()) {
            advance();
        }
        collected.pos.endLine = prev().line();
        collected.pos.endColumn = prev().column();
        collected.rawText = rawSpanText(begin, pos_);
        collected.stmts = parseCodeLine(
            toks_.data() + begin, pos_ - begin, source_,
            collected.pos, memberContext);
        return collected;
    }

    // Collect a `code ...` expression in value position: tokens on the
    // same line as `codeTok`, up to and including the first `;` (if any).
    // `rawOut` receives the raw source span (without the trailing `;`).
    TJExprPtr parseInlineCodeExpr(const TToken& codeTok,
                                  std::string* rawOut) {
        const std::size_t begin = pos_;
        while (!atEnd() && current().line() == codeTok.line()) {
            advance();
            if (prev().kind == TTokenKind::Semicolon) break;
        }
        if (rawOut) *rawOut = rawSpanText(begin, pos_);
        TNodePos whole = begin >= pos_
                             ? posOf(codeTok)
                             : rangeFrom(codeTok, toks_[pos_ - 1]);
        return parseCodeExpr(toks_.data() + begin, pos_ - begin,
                             source_, whole);
    }

    // -- types --------------------------------------------------------------

    void parseTypeRef(TTypeRef& type) {
        TToken begin = current();
        type.pos = posOf(begin);
        // Dotted name; parts may be keywords (`逻辑型` is a keyword).
        type.name = expectName("类型名").text;
        while (check(TTokenKind::Dot)) {
            advance();
            type.name += ".";
            type.name += expectName("类型名").text;
        }
        // Generic arguments.
        if (check(TTokenKind::Less)) {
            advance();
            while (true) {
                type.genericArgs.emplace_back();
                parseTypeRef(type.genericArgs.back());
                if (!check(TTokenKind::Comma)) break;
                advance();
            }
            expectGreater();
        }
        // Array dimensions, each optionally with a capacity expression.
        while (check(TTokenKind::LBracket)) {
            advance(); // [
            TArrayDim dim;
            if (!check(TTokenKind::RBracket)) {
                dim.hasSize = true;
                dim.size = parseExpression();
            }
            expect(TTokenKind::RBracket, "]");
            type.arrayDims.push_back(std::move(dim));
        }
        // Nullable suffix.
        if (check(TTokenKind::Question)) {
            advance();
            type.nullable = true;
        }
        type.pos.endLine = prev().line();
        type.pos.endColumn = prev().column();
    }

    // -- expressions ---------------------------------------------------------

    TExprPtr parseExpression() { return parseAssign(); }

    TExprPtr parseAssign() {
        TExprPtr lhs = parseBinary(1);
        if (check(TTokenKind::Assign) || check(TTokenKind::Swap)) {
            TTokenKind opKind = current().kind;
            std::string_view opText = current().text;
            TToken opTok = advance();
            checkOperandAfter(opTok);
            auto e = makeTNode<TExpr>();
            e->kind = opKind == TTokenKind::Swap ? TExprKind::Swap
                                                 : TExprKind::Assign;
            TNodePos lhsPos = lhs->pos;
            e->object = std::move(lhs);
            e->rhs = parseAssign(); // right-associative
            e->op = opText;
            e->pos = mergePos(lhsPos, e->rhs->pos);
            return e;
        }
        return lhs;
    }

    // Binary operators by precedence climbing (2026-12-19
    // energy4): the old chain of ten recursive-descent
    // levels (parseOr -> parseAnd -> ... -> parseCast ->
    // parseUnary) descended all ten for every primary
    // expression. Levels, low to high: 1 或/||, 2 且/&&,
    // 3 |, 4 ^, 5 &, 6 ==/!=, 7 </>/<=/>=/?, 8 +/-,
    // 9 */%, 10 :/属于 cast (type RHS). All left-associative,
    // exactly the old loops; a cast's type operand and the
    // node shapes/positions are unchanged.
    TExprPtr parseBinary(int minPrec) {
        TExprPtr lhs = parseUnary();
        while (true) {
            if (atEnd()) return lhs;
            const TToken& cur = current();
            int prec = 0;
            bool isCast = false;
            bool isBelongs = false;
            switch (cur.kind) {
            case TTokenKind::PipePipe: prec = 1; break;
            case TTokenKind::AmpAmp: prec = 2; break;
            case TTokenKind::Pipe: prec = 3; break;
            case TTokenKind::Caret: prec = 4; break;
            case TTokenKind::Amp: prec = 5; break;
            case TTokenKind::Eq:
            case TTokenKind::NotEq: prec = 6; break;
            case TTokenKind::Less:
            case TTokenKind::Greater:
            case TTokenKind::LessEq:
            case TTokenKind::GreaterEq:
            case TTokenKind::Question: prec = 7; break;
            case TTokenKind::Plus:
            case TTokenKind::Minus: prec = 8; break;
            case TTokenKind::Star:
            case TTokenKind::Slash:
            case TTokenKind::Percent: prec = 9; break;
            case TTokenKind::Colon:
                prec = 10;
                isCast = true;
                break;
            case TTokenKind::Keyword:
                if (cur.text == "或") prec = 1;
                else if (cur.text == "且") prec = 2;
                else if (cur.text == "属于") {
                    prec = 10;
                    isCast = true;
                    isBelongs = true;
                }
                break;
            default: break;
            }
            if (prec < minPrec) return lhs;
            std::string_view opText = cur.text;
            TToken opTok = advance();
            // Missing-operand guard (2026-12-20): binary
            // operators are not line-guarded, so `a +` at line
            // end continues onto the next line -- but when the
            // next token cannot start an operand (block end
            // 结束/否则, a declaration/statement keyword, a
            // closing delimiter, EOF), the old parse swallowed
            // 结束 as a name operand and reported the error at
            // the following 类/方法. Name the operator instead,
            // positioned just after it. A real operand on the
            // next line (comments in between included) still
            // parses exactly as before.
            checkOperandAfter(opTok,
                              isCast ? "类型名" : "操作数");
            auto e = makeTNode<TExpr>();
            TNodePos lhsPos = lhs->pos;
            e->object = std::move(lhs);
            e->op = opText;
            if (isCast) {
                e->kind = isBelongs ? TExprKind::Belongs
                                    : TExprKind::Cast;
                parseTypeRef(e->type);
                e->pos = mergePos(lhsPos, e->type.pos);
            } else {
                e->kind = TExprKind::Binary;
                e->rhs = parseBinary(prec + 1);
                e->pos = mergePos(lhsPos, e->rhs->pos);
                // Cast-precedence warning (2026-12-22, device73
                // bounds): `:` cast binds tighter (10) than
                // every binary operator, so `a * b : 整数`
                // converts only b -- 2.625 truncated to 2
                // before the multiply -- while most readers
                // expect the whole product converted. The
                // same shape bit 32 sites in the HUI rope.
                // Warn (never error: the parse is legal and
                // sometimes intended) when a cast is the
                // direct right operand of a bitwise /
                // comparison / arithmetic operator without
                // parentheses; `(a * b) : 整数` and
                // `a * (b : 整数)` both stay silent, as do
                // 属于 tests and logical 且/或 operands.
                if (prec >= 3 && e->rhs->kind == TExprKind::Cast &&
                    !e->rhs->parenthesised) {
                    std::string w =
                        "TD-W-101 转换 ':' 只作用于右操作数，"
                        "不作用于整个 '" +
                        std::string(opText) +
                        "' 表达式（转换优先级高于该运算符）；"
                        "转换整个结果请写 '(左 " +
                        std::string(opText) +
                        " 右) : 类型'，确只转换右操作数请写 "
                        "'左 " +
                        std::string(opText) +
                        " (右 : 类型)' at " + sourceFile_ + ":" +
                        std::to_string(e->rhs->pos.line) + ":" +
                        std::to_string(e->rhs->pos.column) +
                        " (cast binds tighter than '" +
                        std::string(opText) + "')";
                    // Speculative re-parses (else-if
                    // backtracking) can reach the same cast
                    // twice; identical notes are one warning.
                    bool seen = false;
                    for (const auto& old : warnings_)
                        if (old == w) { seen = true; break; }
                    if (!seen) warnings_.push_back(std::move(w));
                }
            }
            lhs = std::move(e);
        }
    }

    TExprPtr parseUnary() {
        if (check(TTokenKind::Plus) || check(TTokenKind::Minus) ||
            check(TTokenKind::Bang)) {
            TToken op = advance();
            checkOperandAfter(op);
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Unary;
            e->op = op.text;
            e->object = parseUnary();
            e->pos = mergePos(posOf(op), e->object->pos);
            return e;
        }
        if (isKw("等待")) {
            TToken op = advance();
            checkOperandAfter(op);
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Await;
            e->object = parseUnary();
            e->pos = mergePos(posOf(op), e->object->pos);
            return e;
        }
        if (isKw("创建")) {
            TToken begin = advance(); // 创建
            checkOperandAfter(begin, "类型名");
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Create;
            parseTypeRef(e->type);
            if (check(TTokenKind::LParen)) {
                advance();
                if (!check(TTokenKind::RParen)) {
                    e->args.reserve(4);
                    while (true) {
                        e->args.push_back(parseCallArg());
                        if (!check(TTokenKind::Comma)) break;
                        checkArgAfter(advance());
                    }
                }
                expect(TTokenKind::RParen, ")");
                e->hasParens = true;
            }
            e->pos = rangeFrom(begin, prev());
            return e;
        }
        if (isKw("返回")) {
            TToken begin = advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Return;
            e->pos = posOf(begin);
            // 返回() valueless form, as in statement position.
            if (check(TTokenKind::LParen) &&
                peek(1).kind == TTokenKind::RParen &&
                current().line() == begin.line()) {
                advance();
                advance();
                e->pos.endLine = prev().line();
                e->pos.endColumn = prev().column();
                return e;
            }
            if (!atEnd() && current().line() == begin.line() &&
                !check(TTokenKind::Semicolon) && !isKw("结束")) {
                e->object = parseExpression();
                e->pos.endLine = prev().line();
                e->pos.endColumn = prev().column();
            }
            return e;
        }
        if (isKw("退出循环")) {
            TToken begin = advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::BreakLoop;
            e->pos = posOf(begin);
            return e;
        }
        if (isKw("跳过循环")) {
            TToken begin = advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::ContinueLoop;
            e->pos = posOf(begin);
            return e;
        }
        return parsePostfix();
    }

    // Postfix expression without binary/cast operators (used for event
    // block targets, where the `:` after the target must not be read as
    // a cast).
    TExprPtr parsePostfixOnly() { return parsePostfix(); }

    TExprPtr parsePostfix() {
        TExprPtr expr = parsePrimary();
        while (true) {
            // Newline guard: `.` / `(` / `[` only continue the expression
            // on the same line as the preceding token.
            if (!atEnd() && current().line() != prev().line()) break;
            if (check(TTokenKind::Dot)) {
                advance();
                TToken name = expectName("成员名");
                auto field = makeTNode<TExpr>();
                field->kind = TExprKind::Field;
                field->name = name.text;
                field->pos = mergePos(expr->pos, posOf(name));
                field->object = std::move(expr);
                expr = std::move(field);
                if (check(TTokenKind::LParen) &&
                    current().line() == prev().line())
                    expr = parseCallArgs(std::move(expr));
                continue;
            }
            if (check(TTokenKind::LBracket)) {
                advance();
                auto idx = makeTNode<TExpr>();
                idx->kind = TExprKind::Index;
                idx->index = parseExpression();
                expect(TTokenKind::RBracket, "]");
                idx->pos = mergePos(expr->pos, posOf(prev()));
                idx->object = std::move(expr);
                expr = std::move(idx);
                continue;
            }
            if (check(TTokenKind::LParen)) {
                expr = parseCallArgs(std::move(expr));
                continue;
            }
            break;
        }
        return expr;
    }

    TExprPtr parseCallArgs(TExprPtr&& callee) {
        expect(TTokenKind::LParen, "(");
        auto call = makeTNode<TExpr>();
        call->kind = TExprKind::Call;
        TNodePos calleePos = callee->pos;
        call->object = std::move(callee);
        if (!check(TTokenKind::RParen)) {
            call->args.reserve(4);
            while (true) {
                call->args.push_back(parseCallArg());
                if (!check(TTokenKind::Comma)) break;
                checkArgAfter(advance());
            }
        }
        expect(TTokenKind::RParen, ")");
        call->pos = mergePos(calleePos, posOf(prev()));
        return call;
    }

    TCallArg parseCallArg() {
        TCallArg arg;
        arg.pos = posOf(current());
        if (check(TTokenKind::Comma) || check(TTokenKind::RParen)) {
            arg.isHole = true;
            return arg;
        }
        arg.expr = parseExpression();
        arg.pos.endLine = prev().line();
        arg.pos.endColumn = prev().column();
        return arg;
    }

    TExprPtr parsePrimary() {
        TToken tok = current();
        switch (tok.kind) {
        case TTokenKind::IntLit:
        case TTokenKind::LongLit:
        case TTokenKind::FloatLit:
        case TTokenKind::DoubleLit: {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Literal;
            e->literalKind = tok.kind == TTokenKind::LongLit
                                 ? TLiteralKind::Long
                                 : tok.kind == TTokenKind::FloatLit
                                       ? TLiteralKind::Float
                                       : tok.kind == TTokenKind::DoubleLit
                                             ? TLiteralKind::Double
                                             : TLiteralKind::Int;
            e->literalText = tok.text;
            e->literalValue = tok.value;
            e->pos = posOf(tok);
            return e;
        }
        case TTokenKind::CharLit: {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Literal;
            e->literalKind = TLiteralKind::Char;
            e->literalText = tok.text;
            e->literalValue = tok.value;
            e->pos = posOf(tok);
            return e;
        }
        case TTokenKind::StringLit: {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Literal;
            e->literalKind = TLiteralKind::String;
            e->literalText = tok.text;
            e->literalValue = tok.value;
            e->pos = posOf(tok);
            return e;
        }
        case TTokenKind::LongStringLit: {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Literal;
            e->literalKind = TLiteralKind::LongString;
            e->literalText = tok.text;
            e->literalValue = tok.value;
            e->pos = posOf(tok);
            return e;
        }
        case TTokenKind::LBrace: {
            return parseTableOrArrayLiteral();
        }
        case TTokenKind::LParen: {
            advance();
            if (check(TTokenKind::RParen)) {
                advance();
                // `()` — an empty tuple (rare); keep as empty Tuple.
                auto e = makeTNode<TExpr>();
                e->kind = TExprKind::Tuple;
                e->pos = rangeFrom(tok, prev());
                return e;
            }
            TExprPtr first = parseExpression();
            if (!check(TTokenKind::Comma)) {
                expect(TTokenKind::RParen, ")");
                // Parenthesised expression: keep the inner node but
                // widen its position to cover the parens.
                first->pos = rangeFrom(tok, prev());
                first->parenthesised = true;
                return first;
            }
            auto tuple = makeTNode<TExpr>();
            tuple->kind = TExprKind::Tuple;
            tuple->elements.push_back(std::move(first));
            while (check(TTokenKind::Comma)) {
                advance();
                if (check(TTokenKind::RParen)) break; // trailing comma
                tuple->elements.push_back(parseExpression());
            }
            expect(TTokenKind::RParen, ")");
            tuple->pos = rangeFrom(tok, prev());
            return tuple;
        }
        default:
            break;
        }
        if (isKw("真") || isKw("假")) {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Literal;
            e->literalKind = TLiteralKind::Bool;
            e->literalText = tok.text;
            e->literalValue = tok.text;
            e->pos = posOf(tok);
            return e;
        }
        if (isKw("空")) {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Literal;
            e->literalKind = TLiteralKind::Null;
            e->literalText = tok.text;
            e->literalValue = tok.text;
            e->pos = posOf(tok);
            return e;
        }
        if (isKw("本对象")) {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::This;
            e->pos = posOf(tok);
            return e;
        }
        if (isKw("父对象")) {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Super;
            e->pos = posOf(tok);
            return e;
        }
        if (isTName(tok, "code")) {
            advance(); // code
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Code;
            std::string raw;
            e->javaExpr = parseInlineCodeExpr(tok, &raw);
            e->javaRawText = raw;
            e->pos = posOf(tok);
            e->pos.endLine = prev().line();
            e->pos.endColumn = prev().column();
            return e;
        }
        if (isKw("方法") && peek(1).kind == TTokenKind::LParen) {
            // Anonymous method (closure): 方法(params) [: T] body
            // 结束 方法, or single-expression 方法(params) [: T] = expr.
            TToken begin = advance(); // 方法
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Closure;
            e->pos = posOf(begin);
            expect(TTokenKind::LParen, "(");
            parseParamList(e->closureParams);
            expect(TTokenKind::RParen, ")");
            if (check(TTokenKind::Colon) &&
                current().line() == prev().line()) {
                advance();
                e->closureHasReturnType = true;
                parseTypeRef(e->closureReturnType);
            }
            if (check(TTokenKind::Assign)) {
                TToken eq = advance();
                checkOperandAfter(eq);
                auto ret = makeTNode<TStmt>();
                ret->kind = TStmtKind::Return;
                ret->pos = posOf(eq);
                ret->expr = parseExpression();
                e->closureBody.push_back(ret);
            } else {
                e->closureBody = parseStatementsUntilEnd("方法");
            }
            e->pos.endLine = prev().line();
            e->pos.endColumn = prev().column();
            return e;
        }
        if (tok.kind == TTokenKind::Keyword &&
            (isStructuralKeywordText(tok.text) ||
             atMemberDeclShape())) {
            // A block/declaration keyword is never an operand:
            // without this, `= 结束 类` swallowed 结束 as a name
            // and blamed 类. (After an operator,
            // checkOperandAfter fires first with the operator
            // position; this covers expression-start slots.)
            failAtCurrent("TD-F-201",
                          "期望表达式，遇到“" +
                              std::string(tok.text) + "”");
        }
        if (isIdentTok(tok)) {
            advance();
            auto e = makeTNode<TExpr>();
            e->kind = TExprKind::Name;
            e->name = tok.text;
            e->pos = posOf(tok);
            return e;
        }
        failAtCurrent("TD-F-201",
                      "期望表达式，遇到“" + describeCurrent() + "”");
    }

    // `{...}`: a property table when the first entry is `name = ...`
    // (or `$name = ...`), otherwise an array literal.
    TExprPtr parseTableOrArrayLiteral() {
        TToken open = advance(); // {
        auto e = makeTNode<TExpr>();
        bool isTable = false;
        if (!check(TTokenKind::RBrace)) {
            std::size_t save = pos_;
            if (check(TTokenKind::Dollar)) {
                advance();
                isTable = isIdentTok(current());
                pos_ = save;
            } else if (isIdentTok(current())) {
                advance();
                isTable = check(TTokenKind::Assign);
                pos_ = save;
            }
        }
        if (isTable) {
            e->kind = TExprKind::Table;
            while (!check(TTokenKind::RBrace)) {
                TTableEntry entry;
                entry.pos = posOf(current());
                if (check(TTokenKind::Dollar)) {
                    advance();
                    entry.isParentLayoutProp = true;
                }
                entry.name = expectName("属性名").text;
                expect(TTokenKind::Assign, "=");
                entry.value = parseExpression();
                entry.pos.endLine = prev().line();
                entry.pos.endColumn = prev().column();
                e->tableEntries.push_back(std::move(entry));
                if (!check(TTokenKind::Comma)) break;
                advance();
                if (check(TTokenKind::RBrace)) break;
            }
        } else {
            e->kind = TExprKind::ArrayLiteral;
            if (!check(TTokenKind::RBrace)) {
                while (true) {
                    e->elements.push_back(parseExpression());
                    if (!check(TTokenKind::Comma)) break;
                    advance();
                    if (check(TTokenKind::RBrace)) break;
                }
            }
        }
        expect(TTokenKind::RBrace, "}");
        e->pos = rangeFrom(open, prev());
        return e;
    }

    // -- cursor / errors ----------------------------------------------------

    bool atEnd() const {
        return pos_ >= toks_.size() ||
               toks_[pos_].kind == TTokenKind::Eof;
    }
    const TToken& current() const { return toks_[pos_]; }
    const TToken& peek(std::size_t n) const {
        std::size_t i = pos_ + n;
        if (i >= toks_.size()) i = toks_.size() - 1;
        return toks_[i];
    }
    const TToken& prev() const {
        return toks_[pos_ > 0 ? pos_ - 1 : 0];
    }
    // Returns a reference into toks_ (2026-12-19 energy2): the
    // by-value form copied both token strings on every advance,
    // allocating for long literals. Callers that hold a token
    // across further advances copy it explicitly (TToken x =
    // advance()); expectGreater's insert is the only toks_
    // mutation and no reference is held across it.
    const TToken& advance() {
        const TToken& t = toks_[pos_];
        if (pos_ + 1 < toks_.size()) ++pos_;
        return t;
    }
    bool check(TTokenKind kind) const {
        return !atEnd() && current().kind == kind;
    }
    bool match(TTokenKind kind) {
        if (check(kind)) {
            advance();
            return true;
        }
        return false;
    }
    // Close a generic argument list, splitting `>>` / `>>>` into one
    // consumed `>` plus a pushed-back remainder token (P6 batch 2:
    // 遍历器<键值表条目<模板类型1, 模板类型2>> in JVM_基本数据结构.t).
    void expectGreater() {
        if (check(TTokenKind::Greater)) {
            advance();
            return;
        }
        if (check(TTokenKind::ShiftRight) ||
            check(TTokenKind::ShiftRightUnsigned)) {
            TToken rest = current();
            rest.kind = check(TTokenKind::ShiftRight)
                            ? TTokenKind::Greater
                            : TTokenKind::ShiftRight;
            rest.text = rest.kind == TTokenKind::Greater ? ">" : ">>";
            toks_[pos_].kind = TTokenKind::Greater;
            toks_[pos_].text = ">";
            toks_.insert(toks_.begin() + static_cast<long>(pos_) + 1,
                         rest);
            advance();
            return;
        }
        failExpected(std::string("期望>，遇到“") +
                     describeCurrent() + "”");
    }
    void expect(TTokenKind kind, const char* what) {
        if (!check(kind))
            failExpected(std::string("期望") + what + "，遇到“" +
                         describeCurrent() + "”");
        advance();
    }
    bool isKw(const char* kw) const {
        return !atEnd() && isTKeyword(current(), kw);
    }
    bool isIdentTok(const TToken& t) const {
        return t.kind == TTokenKind::Ident ||
               t.kind == TTokenKind::Keyword;
    }
    // A name token: an identifier, or a keyword used as a name
    // (`逻辑型` as a type name, `创建` as a method name, ...).
    const TToken& expectName(const char* what) {
        // Block-boundary keywords are not names: `控制台.` at
        // line end used to swallow the following 结束 as the
        // member name and blame the next 方法. Other keywords
        // stay legal names (a parameter may be named 方法).
        if (atEnd() || !isIdentTok(current()) || isKw("结束") ||
            isKw("否则") || isKw("是"))
            failExpected(std::string("期望") + what + "，遇到“" +
                         describeCurrent() + "”");
        return advance();
    }
    bool isOperatorToken(const TToken& t) const {
        switch (t.kind) {
        case TTokenKind::Assign:
        case TTokenKind::Eq:
        case TTokenKind::NotEq:
        case TTokenKind::Less:
        case TTokenKind::Greater:
        case TTokenKind::LessEq:
        case TTokenKind::GreaterEq:
        case TTokenKind::Question:
        case TTokenKind::Plus:
        case TTokenKind::Minus:
        case TTokenKind::Star:
        case TTokenKind::Slash:
        case TTokenKind::Percent:
        case TTokenKind::Caret:
        case TTokenKind::Amp:
        case TTokenKind::Pipe:
        case TTokenKind::Bang:
            return true;
        default:
            return false;
        }
    }

    std::string describeCurrent() const {
        if (atEnd()) return "输入结束";
        return std::string(current().text);
    }

    // Token end column (exclusive): start + width in code
    // points (columns count code points, lexer convention).
    static unsigned tokenEndColumn(const TToken& t) {
        unsigned width = 0;
        for (unsigned char c : t.text)
            if ((c & 0xC0) != 0x80) ++width;
        return t.column() + (width ? width : 1);
    }
    // Keywords that structure blocks/declarations and can never
    // start an operand (the operand keywords 真/假/空/本对象/
    // 父对象/创建/等待/返回/退出循环/跳过循环 are excluded,
    // and so are 方法/属性/事件: they are legitimate names --
    // stdlib-t-linux 动态库.t has a parameter named 方法 --
    // so only their declaration shape is rejected, below).
    static bool isStructuralKeywordText(std::string_view text) {
        return text == "包名" || text == "类" || text == "继承" ||
               text == "变量" || text == "常量" ||
               text == "属性读" || text == "属性写" ||
               text == "定义事件" || text == "订阅事件" ||
               text == "取消订阅事件" || text == "尝试" ||
               text == "捕获" || text == "最终" || text == "抛出" ||
               text == "假如" || text == "如果" || text == "否则" ||
               text == "循环" || text == "结束" || text == "为" ||
               text == "是" || text == "则" || text == "且" ||
               text == "或" || text == "属于";
    }
    // `方法 <name>(` / `事件 <name>(` / `事件 <target>:` at an
    // operand slot is the next member declaration, not a use
    // of a variable named 方法/事件 (that use is bare or a
    // direct call `方法(...)`).
    bool atMemberDeclShape() const {
        if (!isKw("方法") && !isKw("事件")) return false;
        if (!isIdentTok(peek(1))) return false;
        return peek(2).kind == TTokenKind::LParen ||
               peek(2).kind == TTokenKind::Colon;
    }
    // Can the current token start an operand (parseUnary /
    // parsePrimary entry shapes)? A structural keyword, a
    // closing delimiter, another binary operator or EOF cannot.
    bool canStartOperand() const {
        if (atEnd()) return false;
        const TToken& t = current();
        switch (t.kind) {
        case TTokenKind::IntLit:
        case TTokenKind::LongLit:
        case TTokenKind::FloatLit:
        case TTokenKind::DoubleLit:
        case TTokenKind::CharLit:
        case TTokenKind::StringLit:
        case TTokenKind::LongStringLit:
        case TTokenKind::Ident:
        case TTokenKind::LParen:
        case TTokenKind::LBrace:
        case TTokenKind::Plus:
        case TTokenKind::Minus:
        case TTokenKind::Bang:
            return true;
        case TTokenKind::Keyword:
            return !isStructuralKeywordText(t.text) &&
                   !atMemberDeclShape();
        default:
            return false;
        }
    }
    // After consuming an operator (binary/assign/unary/等待/
    // 创建/field-init `=`), a next token that cannot start the
    // operand means the expression is unfinished: report at
    // the insertion point just after the operator (its line,
    // code-point column past the operator, one-column span),
    // not at the block boundary the parser would otherwise
    // swallow or blame. `what` is 操作数, or 类型名 for the
    // cast/属于/创建 type slot.
    void checkOperandAfter(const TToken& op,
                           const char* what = "操作数") {
        if (canStartOperand()) return;
        unsigned col = tokenEndColumn(op);
        throw TParseError("TD-F-201",
                          "表达式没有结束：「" +
                              std::string(op.text) + "」后缺少" +
                              what,
                          op.line(), col, op.line(), col + 1);
    }
    // After a call-argument comma, a block boundary / EOF
    // means the next argument was never written (a following
    // `,` or `)` is a legal hole and passes).
    void checkArgAfter(const TToken& comma) {
        if (!check(TTokenKind::Comma) &&
            !check(TTokenKind::RParen) && !canStartOperand()) {
            unsigned col = tokenEndColumn(comma);
            throw TParseError("TD-F-201",
                              "表达式没有结束：「,」后缺少参数",
                              comma.line(), col, comma.line(),
                              col + 1);
        }
    }
    // 期望X，遇到Y failures at a block boundary (结束/否则/是)
    // or EOF: the missing token belongs at the end of the
    // previous token (e.g. an unclosed `(` reports at the end
    // of the call line, not on the 结束 line). Elsewhere the
    // offending token itself is the position, as before.
    [[noreturn]] void failExpected(const std::string& msg) {
        if (pos_ > 0 &&
            (atEnd() || isKw("结束") || isKw("否则") ||
             isKw("是"))) {
            const TToken& last = prev();
            unsigned col = tokenEndColumn(last);
            throw TParseError("TD-F-201", msg, last.line(), col,
                              last.line(), col + 1);
        }
        failAtCurrent("TD-F-201", msg);
    }
    [[noreturn]] void failAt(const TToken& t, const char* code,
                             const std::string& msg) {
        throw TParseError(code, msg, t.line(), t.column(), t.line(),
                          tokenEndColumn(t));
    }
    [[noreturn]] void failAtCurrent(const char* code,
                                    const std::string& msg) {
        if (atEnd()) {
            const TToken& last = toks_.back();
            throw TParseError(code, msg, last.line(), last.column(),
                              last.line(), tokenEndColumn(last));
        }
        const TToken& t = current();
        throw TParseError(code, msg, t.line(), t.column(), t.line(),
                          tokenEndColumn(t));
    }

    std::vector<TToken> toks_;
    std::string source_;
    std::string sourceFile_;
    std::size_t pos_ = 0;
    std::vector<std::string> warnings_;
};

} // namespace

TProgram parseTProgram(const std::string& source,
                       const std::string& sourceFile) {
    std::vector<TToken> tokens = lexTSource(source, sourceFile);
    TParser parser(std::move(tokens), source, sourceFile);
    return parser.parseProgram();
}

} // namespace tfrontend
} // namespace aster
