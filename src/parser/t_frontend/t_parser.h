// .t parser — src/parser/t_frontend/t_parser.h
//
// Recursive-descent .t parser over the token vector produced by t_lexer.
// Produces the .t AST in t_ast.h (TProgram etc., namespace aster).
//
// Grammar coverage (结绳语法.md, 1,304 lines):
//   * package declaration (optional, first, once)
//   * classes: generics with defaults, single inheritance via `:`
//   * members: fields (变量/常量), methods (incl. operator overloads and
//     single-line bodies `= expr` / `= 返回 expr` / `= code ...` / `=...`),
//     property readers/writers (属性读/属性写), event definitions
//     (定义事件), event blocks (事件 obj:name(...)), class-level @code
//   * statements: var/const decls, expression statements, return,
//     如果/否则 (else-if by speculative backtracking, mirroring tiecc),
//     假如/是/否则, 循环 (4 forms: counting / condition / for-each /
//     step), 退出循环/跳过循环, local event blocks, @code blocks,
//     single-line `code`, 订阅事件()
//   * expressions with the documented precedence (assignment right-assoc,
//     `:` cast and `属于` with a type RHS, `?` as a binary operator,
//     `创建 Type[()]`, array literals, tuples, `等待`, `返回` as an
//     expression in single-line method bodies)
//   * annotations: generic carrier (dotted name + args + position),
//     named args (`name=expr`), property tables (`{k=v, $k=v}`), chained
//     suffixes (`.仅编译`, `.节点("")`); unknown annotations are accepted
//     and carried into the AST, never rejected at parse time.
//   * @code: block form is collected as a token slice and handed to the
//     scheme-A parser (t_code_a); member-fragment blocks fail with
//     TD-F-504 ("member fragment, needs P7 handling").
//
// Newline rules: .t statements are newline-separated, so the postfix
// loop (`.`, `(`, `[`) only continues on the same line as the preceding
// token — a `(` on the next line is never glued onto the previous
// expression. Binary operators are NOT line-guarded (an operator ending
// a line continues the expression onto the next line, as in tiecc).

#pragma once

#include <string>
#include <vector>

#include "t_ast.h"
#include "t_lexer.h"

namespace aster {
namespace tfrontend {

// Parse a whole .t file. Throws TParseError on the first error.
// `sourceFile` is only used for diagnostics (no file is read here).
TProgram parseTProgram(const std::string& source,
                       const std::string& sourceFile);

} // namespace tfrontend
} // namespace aster
