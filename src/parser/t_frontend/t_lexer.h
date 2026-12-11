// .t lexer — src/parser/t_frontend/t_lexer.h
//
// Lexes .t (Tiecode) source into a flat token vector (same model as the
// bilingual cn_lexer and tiecc's lexer: whole file up front, positions in
// 1-based line / 1-based code-point column, byte offsets kept for slicing).
//
// Rules that matter for the rest of t_frontend:
//   * Identifiers are maximal runs; a keyword matches only when the whole
//     identifier equals the keyword text. Hence `结束容错` is one plain
//     identifier (a call), not `结束` + `容错` — this is how tiecc parses
//     `容错处理()` / `结束容错()` as ordinary calls, and we keep it.
//   * Full-width punctuation is NORMALISED to its ASCII equivalent
//     (U+FF01-FF0F, U+FF1A-FF20, U+FF3B-FF3D, U+FF5B-FF5D, U+3001, U+3002).
//     Full-width letters/digits inside an identifier are an error
//     (TD-F-102); this is broader than tiecc, which normalises only
//     ，/、/： and errors on the rest (TD-F-101). The broader table is the
//     standing "全角标点归一化" decision.
//   * `[[...]]` is a long-string literal (greedy, raw, may span lines).
//     Greedy `[[` is safe against Java `[][]` in @code blocks: in valid
//     Java the two `[` of a `[]` pair are never adjacent to another `[`.
//   * `code` is NOT a keyword token: it lexes as a plain identifier and
//     the parser recognises it by text at statement / value positions
//     (same as tiecc). Java keywords inside @code blocks likewise lex as
//     plain identifiers and are interpreted by the scheme-A parser.
//   * Numbers: decimal / hex 0x / octal 0-leading / `.5` form, with
//     suffixes L/l (long), F/f (float), D/d (double). `d`/`D` is accepted
//     (tiecc rejects it; the library uses it in 18 places, batch 2).
//   * Strings support \\ \" \n \t \r \0 \b \f \' \uXXXX and octal escapes;
//     the decoded value is kept in Token::value (raw text in Token::text).
//     Long strings keep their content raw (no escapes).
//
// Diagnostic codes (TD-F frontend segment, tiecc-compatible numbering):
//   TD-F-101 unsupported source character
//   TD-F-102 full-width alphanumeric inside an identifier
//   TD-F-201 parse/lex-structure error (incl. unterminated literal/comment)
#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace aster {
namespace tfrontend {

// 1-based line / 1-based code-point column, plus byte offset into the
// source (for slicing raw spans such as annotation arguments).
struct TSourcePos {
    unsigned line = 1;
    unsigned column = 1;
    std::size_t byteOffset = 0;
};

enum class TTokenKind {
    Eof,
    Ident,   // includes Chinese identifiers; `code` lexes as Ident
    Keyword, // whole-identifier match against the keyword table
    IntLit,  // decimal / hex / octal integer, no suffix
    LongLit, // L/l suffix (incl. hex long)
    FloatLit,  // f/F suffix
    DoubleLit, // . / exponent, no suffix, or d/D suffix
    CharLit,
    StringLit,
    LongStringLit, // [[...]]
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Semicolon, Comma, Dot, Colon, Question, At, Hash, Dollar,
    Assign, Eq, NotEq, Less, Greater, LessEq, GreaterEq,
    Plus, Minus, Star, Slash, Percent,
    Amp, Pipe, Caret, AmpAmp, PipePipe,
    Bang, Tilde,
    Arrow,          // ->
    Swap,           // <=>
    Ellipsis,       // ...
    ColonColon,     // ::
    ShiftLeft, ShiftRight, ShiftRightUnsigned, // << >> >>>
    ShiftLeftAssign, ShiftRightAssign, ShiftRightUnsignedAssign, // <<= >>= >>>=
    PlusAssign, MinusAssign, StarAssign, SlashAssign, PercentAssign,
    AmpAssign, PipeAssign, CaretAssign,
    PlusPlus, MinusMinus,
};

struct TToken {
    TTokenKind kind = TTokenKind::Eof;
    // Raw source text of the token (for strings: including quotes).
    std::string text;
    // Decoded value for literals (string/char content, unescaped).
    // For other tokens this is empty.
    std::string value;
    TSourcePos pos;
    std::size_t byteLength = 0;
    unsigned line() const { return pos.line; }
    unsigned column() const { return pos.column; }
};

// Thrown by the lexer and the parsers. `code` is a TD-F diagnostic code;
// `line`/`column` are 1-based code-point positions.
class TParseError : public std::runtime_error {
public:
    TParseError(std::string code, std::string message, unsigned line,
                unsigned column)
        : std::runtime_error(message), code_(std::move(code)),
          message_(std::move(message)), line_(line), column_(column) {}
    const std::string& code() const { return code_; }
    const std::string& message() const { return message_; }
    unsigned line() const { return line_; }
    unsigned column() const { return column_; }
    // One-line rendering used by diagnose-t: "TD-F-201 at 12:3: <msg>".
    std::string render() const;
private:
    std::string code_;
    std::string message_;
    unsigned line_;
    unsigned column_;
};

// Whole-file lex. Throws TParseError on the first lex error.
std::vector<TToken> lexTSource(const std::string& source,
                               const std::string& sourceFile);

// True when the token is the keyword with this exact text.
bool isTKeyword(const TToken& tok, const char* keyword);
// True when the token is an identifier (or keyword) with this exact text.
bool isTName(const TToken& tok, const char* name);

} // namespace tfrontend
} // namespace aster
