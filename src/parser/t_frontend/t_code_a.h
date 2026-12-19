// @code scheme-A subset parser — src/parser/t_frontend/t_code_a.h
//
// Parses Java code inside @code blocks / single-line `code` statements.
// Input is a token slice (tokens are lexed by the .t lexer; Java keywords
// lex as plain identifiers and are recognised here by text). Output is the
// TJStmt/TJExpr AST (see t_ast.h).
//
// Scheme A accept/reject rules (mirrors tiecc's code_a.cpp, with the
// deviations noted below):
//   ACCEPT — method-body statements: local variable declarations (incl.
//     `final`, `var` with initializer, multi-declarator, `[]` dims),
//     expression statements (calls, assignments incl. compound += etc.,
//     ++/--), return, if / else-if / else (braced or single-statement
//     bodies), for (classic + enhanced), while, do-while, try / catch /
//     finally, throw `new X(...)`, break / continue (inside loops only),
//     empty statements, blocks as bodies, single-level lambdas,
//     single-method single-level anonymous classes, ternary, casts,
//     `new` (incl. array creation + initialisers), method references
//     are NOT accepted (see below).
//   MEMBER FRAGMENTS (P6 third segment, S4-AT-7 (a) — the user chose
//     extending scheme A over rewriting the files): field / method /
//     constructor / nested class-interface-enum declarations,
//     `static {}` and instance initializer blocks, block annotations
//     (@Override ...), `throws` clauses and bodiless (abstract)
//     methods are ACCEPTED and parsed into TJMemberDecl nodes.
//     Lowering injects fields/methods into the class model and
//     records a binding:code-member signature per member; the Java
//     text stays registered verbatim for P7 @code degradation —
//     nothing is silently dropped, and the placeholder discipline
//     (explicit --placeholder-externals traps, fail-closed without)
//     is unchanged. switch / synchronized blocks / assert /
//     try-with-resources / multi-catch / `throw <expr>` parse into
//     their own TJStmt nodes on the same terms.
//   REJECT with TD-F-504 (message names the form):
//     * package / import / case / default / extends / implements at
//       statement position, compound assignments <<= >>= >>>=.
//     * `var` without an initializer (TD-F-512).
//   DEVIATIONS from tiecc's scheme A (deliberate, documented):
//     * Generic instantiation `new X<...>(...)` and the diamond `<>` are
//       ACCEPTED (tiecc rejects them with TD-F-504). They are expression
//       forms inside method-body statements, and the library uses them
//       (29 blocks); rejecting them would only add a second failure
//       mode for the same statement shape.
//     * `@code(marker)` marked blocks are ACCEPTED syntactically (the
//       marker is carried in the AST); tiecc rejects them (TD-F-403).
//       The library has 0 occurrences; the syntax doc documents the form.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "parser/t_frontend/t_ast.h"
#include "parser/t_frontend/t_lexer.h"

namespace aster {
namespace tfrontend {

// Parse a @code block slice (tokens between @code and @end, exclusive)
// into a statement list. `memberContext` is true for a class-level
// @code block: top-level declarations there are class members (an
// unmodified `Type name;` is a field, not a local variable). `source` is the whole .t file (for slicing raw
// spans such as #cls<...> type text by token byte offsets); `wholeRange`
// is the @code..@end span, used for TD-F-504 diagnostics. Throws
// TParseError on the first error.
std::vector<TJStmtPtr> parseCodeBlock(const std::vector<TToken>& tokens,
                                      const std::string& source,
                                      const TNodePos& wholeRange,
                                      bool memberContext = false);

// Range forms (2026-12-19 energy3): the slice is a view into
// the caller's token vector, not a copy. Collecting a @code
// block used to copy every token in it (two strings each)
// into a fresh vector just to hand it here; the parser only
// ever reads the slice. The vector forms above forward.
std::vector<TJStmtPtr> parseCodeBlock(const TToken* tokens,
                                      std::size_t count,
                                      const std::string& source,
                                      const TNodePos& wholeRange,
                                      bool memberContext = false);

// Parse a single-line `code` statement slice (tokens on the `code` line,
// up to and including the first `;` when present) into a statement list.
std::vector<TJStmtPtr> parseCodeLine(const std::vector<TToken>& tokens,
                                     const std::string& source,
                                     const TNodePos& wholeRange,
                                     bool memberContext = false);
std::vector<TJStmtPtr> parseCodeLine(const TToken* tokens,
                                     std::size_t count,
                                     const std::string& source,
                                     const TNodePos& wholeRange,
                                     bool memberContext = false);

// Parse a single-line `code` value slice (tokens on the `code` line, up to
// and including the first `;` when present) into one Java expression.
// Throws when the slice holds more than one expression.
TJExprPtr parseCodeExpr(const std::vector<TToken>& tokens,
                        const std::string& source,
                        const TNodePos& wholeRange);
TJExprPtr parseCodeExpr(const TToken* tokens, std::size_t count,
                        const std::string& source,
                        const TNodePos& wholeRange);

} // namespace tfrontend
} // namespace aster
