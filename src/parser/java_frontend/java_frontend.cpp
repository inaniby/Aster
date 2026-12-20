// Java source frontend (P7g) — implementation. See java_frontend.h.
#include "parser/java_frontend/java_frontend.h"

#include <fstream>
#include <sstream>
#include <stdexcept>

#include "parser/t_frontend/t_code_a.h"
#include "parser/t_frontend/t_lexer.h"

namespace aster::javafrontend {
namespace {

using tfrontend::TParseError;
using tfrontend::TToken;
using tfrontend::TTokenKind;

bool isIdent(const TToken& tok, const char* text) {
    return (tok.kind == TTokenKind::Ident ||
            tok.kind == TTokenKind::Keyword) &&
           tok.text == text;
}

[[noreturn]] void failAt(const TToken& tok, const std::string& message) {
    unsigned width = 0;
    for (unsigned char c : tok.text)
        if ((c & 0xC0) != 0x80) ++width;
    throw TParseError("TD-F-201", message, tok.line(), tok.column(),
                      tok.line(), tok.column() + (width ? width : 1));
}

// Dotted name: Ident (. Ident)* with an optional trailing .* for
// imports. Returns the dotted text; `wildcard` reports the .* form.
std::string parseDottedName(const std::vector<TToken>& tokens,
                            size_t& at, bool allowWildcard,
                            bool& wildcard, const char* what) {
    wildcard = false;
    if (at >= tokens.size() ||
        (tokens[at].kind != TTokenKind::Ident &&
         tokens[at].kind != TTokenKind::Keyword))
        failAt(tokens[at < tokens.size() ? at : tokens.size() - 1],
               std::string("Java ") + what + " 期望标识符");
    std::string name(tokens[at++].text);
    while (at + 1 < tokens.size() &&
           tokens[at].kind == TTokenKind::Dot) {
        if (allowWildcard && tokens[at + 1].kind == TTokenKind::Star) {
            name += ".*";
            wildcard = true;
            at += 2;
            break;
        }
        if (tokens[at + 1].kind != TTokenKind::Ident &&
            tokens[at + 1].kind != TTokenKind::Keyword)
            failAt(tokens[at + 1],
                   std::string("Java ") + what + " 中 . 后期望标识符");
        name += ".";
        name += tokens[at + 1].text;
        at += 2;
    }
    return name;
}

void expectSemicolon(const std::vector<TToken>& tokens, size_t& at,
                     const char* what) {
    if (at >= tokens.size() ||
        tokens[at].kind != TTokenKind::Semicolon)
        failAt(tokens[at < tokens.size() ? at : tokens.size() - 1],
               std::string("Java ") + what + " 期望 ;");
    at++;
}

}  // namespace

JavaUnit parseJavaSource(const std::string& source,
                         const std::string& sourceFile) {
    std::vector<TToken> tokens =
        tfrontend::lexTSource(source, sourceFile);
    // Drop the EOF token; parseCodeBlock works on a bare slice.
    if (!tokens.empty() && tokens.back().kind == TTokenKind::Eof)
        tokens.pop_back();

    JavaUnit unit;
    unit.sourceFile = sourceFile;
    size_t at = 0;
    // Package annotations (@Deprecated package x;) precede the
    // package declaration; they carry no codegen meaning here and
    // are skipped explicitly, never silently misparsed as a type.
    while (at < tokens.size() && tokens[at].kind == TTokenKind::At &&
           at + 1 < tokens.size() && !isIdent(tokens[at + 1], "interface")) {
        // Only skip when a package declaration follows the
        // annotation chain; otherwise this is a type annotation.
        size_t probe = at;
        bool sawPackage = false;
        while (probe < tokens.size() &&
               tokens[probe].kind == TTokenKind::At) {
            probe++;
            bool wild = false;
            (void)parseDottedName(tokens, probe, false, wild,
                                  "包注解");
            if (probe < tokens.size() &&
                tokens[probe].kind == TTokenKind::LParen) {
                int depth = 0;
                while (probe < tokens.size()) {
                    if (tokens[probe].kind == TTokenKind::LParen)
                        depth++;
                    else if (tokens[probe].kind == TTokenKind::RParen &&
                             --depth == 0) {
                        probe++;
                        break;
                    }
                    probe++;
                }
            }
        }
        if (probe < tokens.size() && isIdent(tokens[probe], "package"))
            sawPackage = true;
        if (!sawPackage) break;
        at = probe;
    }
    if (at < tokens.size() && isIdent(tokens[at], "package")) {
        at++;
        bool wild = false;
        unit.packageName =
            parseDottedName(tokens, at, false, wild, "package 声明");
        expectSemicolon(tokens, at, "package 声明");
    }
    while (at < tokens.size() && isIdent(tokens[at], "import")) {
        at++;
        bool isStatic = false;
        if (at < tokens.size() && isIdent(tokens[at], "static")) {
            isStatic = true;
            at++;
        }
        bool wild = false;
        std::string name =
            parseDottedName(tokens, at, true, wild, "import 声明");
        expectSemicolon(tokens, at, "import 声明");
        (isStatic ? unit.staticImports : unit.imports).push_back(name);
    }

    // View into tokens, not a copy of the rest of the unit
    // (2026-12-19 energy3).
    const std::size_t restCount = tokens.size() - at;
    TNodePos range;
    if (restCount > 0) {
        range.line = tokens[at].line();
        range.column = tokens[at].column();
        range.endLine = tokens.back().line();
        range.endColumn = tokens.back().column();
    }
    std::vector<TJStmtPtr> stmts = tfrontend::parseCodeBlock(
        tokens.data() + at, restCount, source, range,
        /*memberContext=*/true);
    for (const TJStmtPtr& stmt : stmts) {
        if (!stmt) continue;
        if (stmt->kind == TJStmtKind::Empty) continue;
        if (stmt->kind != TJStmtKind::Member ||
            stmt->member.kind != TJMemberKind::NestedClass)
            throw TParseError(
                "TD-F-201",
                "Java 编译单元顶层只接受类/接口/枚举/注解声明: " +
                    sourceFile,
                stmt->pos.line, stmt->pos.column, stmt->pos.endLine,
                stmt->pos.endColumn);
        unit.types.push_back(stmt->member);
    }
    if (unit.types.empty())
        throw TParseError("TD-F-201",
                          "Java 编译单元没有类型声明: " + sourceFile,
                          1, 1);
    return unit;
}

JavaUnit parseJavaFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read Java source: " + path);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return parseJavaSource(buffer.str(), path);
}

}  // namespace aster::javafrontend
