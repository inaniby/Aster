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
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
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
    // Raw source text of the token (for strings: including
    // quotes) as a view into the source being lexed
    // (2026-12-19 energy4): the owned-string form allocated
    // for every identifier/literal longer than SSO and
    // copied on every token-vector move; a sampling profile
    // put ~35% of parse CPU in malloc/free. The view is a
    // source slice, except full-width-normalised punctuation
    // and synthetic `>` pushback tokens, whose text views a
    // static literal. Callers must keep the source alive
    // while tokens are in use (all lexTSource callers do:
    // the parsers copy what they keep into the AST).
    std::string_view text;
    // Decoded value for literals (string/char content,
    // unescaped); empty for other tokens. A source slice
    // when the literal has no escapes, else a view into
    // ownedValue below.
    std::string_view value;
    // Decoded literal storage, only when escapes were
    // present (value then views this string). Boxed
    // (2026-12-20 energy6): the inline std::string cost
    // 32 B in every token (96 B total) although only
    // escaped literals use it; the pointer form is 72 B,
    // so token-vector construction, growth moves and
    // parser token copies all move a quarter less, and
    // the common token constructs no string at all.
    // Moving a token moves the pointer, so a value view
    // into the boxed string stays valid with no repoint;
    // copying clones the box and repoints by offset.
    std::unique_ptr<std::string> ownedValue;
    TSourcePos pos;
    std::size_t byteLength = 0;
    unsigned line() const { return pos.line; }
    unsigned column() const { return pos.column; }

    // Store a decoded literal value; value views it.
    void setOwnedValue(std::string&& decoded) {
        ownedValue =
            std::make_unique<std::string>(std::move(decoded));
        value = *ownedValue;
    }

    TToken() = default;
    // Lexer-only uninitialised slot (energy6): the lexer
    // fills every field through fill()/setOwnedValue()
    // before the token is read, so value-initialising
    // 72 B per token (the top diagnose-t leaf was token
    // emplace_back) is pure waste. Only ownedValue is
    // initialised, so destruction after a lex error
    // mid-token is still well-defined.
    struct Uninit {};
    explicit TToken(Uninit) : ownedValue(nullptr) {}
    TToken(const TToken& other)
        : kind(other.kind), text(other.text), value(other.value),
          ownedValue(other.ownedValue
                         ? std::make_unique<std::string>(
                               *other.ownedValue)
                         : nullptr),
          pos(other.pos), byteLength(other.byteLength) {
        repointValue(valueOffsetInOwned(other));
    }
    TToken(TToken&& other) noexcept
        : kind(other.kind), text(other.text), value(other.value),
          ownedValue(std::move(other.ownedValue)),
          pos(other.pos), byteLength(other.byteLength) {}
    TToken& operator=(const TToken& other) {
        if (this != &other) {
            std::ptrdiff_t off = valueOffsetInOwned(other);
            kind = other.kind;
            text = other.text;
            value = other.value;
            ownedValue = other.ownedValue
                             ? std::make_unique<std::string>(
                                   *other.ownedValue)
                             : nullptr;
            pos = other.pos;
            byteLength = other.byteLength;
            repointValue(off);
        }
        return *this;
    }
    TToken& operator=(TToken&& other) noexcept {
        if (this != &other) {
            kind = other.kind;
            text = other.text;
            value = other.value;
            ownedValue = std::move(other.ownedValue);
            pos = other.pos;
            byteLength = other.byteLength;
        }
        return *this;
    }

private:
    // Offset of value inside other's ownedValue, or -1 when
    // value does not view it (source slice / empty).
    static std::ptrdiff_t valueOffsetInOwned(const TToken& other) {
        if (other.ownedValue && !other.ownedValue->empty() &&
            !other.value.empty() &&
            other.value.data() >= other.ownedValue->data() &&
            other.value.data() <
                other.ownedValue->data() +
                    other.ownedValue->size())
            return other.value.data() -
                   other.ownedValue->data();
        return -1;
    }
    // After cloning ownedValue, a value view that pointed
    // into the source token's box must point into this
    // token's clone (SSO storage lives in the box).
    void repointValue(std::ptrdiff_t off) {
        if (off >= 0)
            value = std::string_view(ownedValue->data() + off,
                                     value.size());
    }
};

// Thrown by the lexer and the parsers. `code` is a TD-F diagnostic code;
// `line`/`column` are 1-based code-point positions.
class TParseError : public std::runtime_error {
public:
    TParseError(std::string code, std::string message, unsigned line,
                unsigned column, unsigned endLine = 0,
                unsigned endColumn = 0)
        : std::runtime_error(message), code_(std::move(code)),
          message_(std::move(message)), line_(line), column_(column),
          endLine_(endLine), endColumn_(endColumn) {}
    const std::string& code() const { return code_; }
    const std::string& message() const { return message_; }
    unsigned line() const { return line_; }
    unsigned column() const { return column_; }
    // End of the offending token/node span (exclusive column),
    // 0 when the producer does not know it.
    unsigned endLine() const { return endLine_; }
    unsigned endColumn() const { return endColumn_; }
    // One-line rendering used by diagnose-t: "TD-F-201 at 12:3: <msg>".
    std::string render() const;
private:
    std::string code_;
    std::string message_;
    unsigned line_;
    unsigned column_;
    unsigned endLine_;
    unsigned endColumn_;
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
