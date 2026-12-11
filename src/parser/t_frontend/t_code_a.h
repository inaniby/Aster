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
//   REJECT with TD-F-504 (message names the form and says it is outside
//     scheme A):
//     * class-member fragments — field / constructor / method / nested
//       class declarations, `static {}` blocks, annotations inside a
//       block, `throws` clauses, bodiless method declarations. The message
//       additionally says the fragment needs P7 handling (task rule).
//     * switch / synchronized / assert / package / import / case /
//       default / extends / implements at statement position.
//     * try-with-resources, `throw` of anything but `new X(...)`,
//       compound assignments <<= >>= >>>=.
//     * anonymous-class / lambda nesting beyond one level (TD-F-510),
//       `var` without an initializer (TD-F-512).
//   DEVIATIONS from tiecc's scheme A (deliberate, documented):
//     * Generic instantiation `new X<...>(...)` and the diamond `<>` are
//       ACCEPTED (tiecc rejects them with TD-F-504). They are expression
//       forms inside method-body statements, not member fragments, and
//       the library uses them (29 blocks); rejecting them would only add
//       a second failure mode for the same statement shape.
//     * Lifecycle-override method declarations inside @code blocks are
//       REJECTED as member fragments (tiecc accepts them). The P3 rule is
//       "method-body statements only"; an override is a member fragment
//       and belongs to P7 with the other 110 blocks.
//     * `@code(marker)` marked blocks are ACCEPTED syntactically (the
//       marker is carried in the AST); tiecc rejects them (TD-F-403).
//       The library has 0 occurrences; the syntax doc documents the form.
#pragma once

#include <string>
#include <vector>

#include "parser/t_frontend/t_ast.h"
#include "parser/t_frontend/t_lexer.h"

namespace aster {
namespace tfrontend {

// Parse a @code block slice (tokens between @code and @end, exclusive)
// into a statement list. `source` is the whole .t file (for slicing raw
// spans such as #cls<...> type text by token byte offsets); `wholeRange`
// is the @code..@end span, used for TD-F-504 diagnostics. Throws
// TParseError on the first error.
std::vector<TJStmtPtr> parseCodeBlock(const std::vector<TToken>& tokens,
                                      const std::string& source,
                                      const TNodePos& wholeRange);

// Parse a single-line `code` statement slice (tokens on the `code` line,
// up to and including the first `;` when present) into a statement list.
std::vector<TJStmtPtr> parseCodeLine(const std::vector<TToken>& tokens,
                                     const std::string& source,
                                     const TNodePos& wholeRange);

// Parse a single-line `code` value slice (tokens on the `code` line, up to
// and including the first `;` when present) into one Java expression.
// Throws when the slice holds more than one expression.
TJExprPtr parseCodeExpr(const std::vector<TToken>& tokens,
                        const std::string& source,
                        const TNodePos& wholeRange);

} // namespace tfrontend
} // namespace aster
