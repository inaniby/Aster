// .t lexer — implementation. See t_lexer.h for the rules.
#include "parser/t_frontend/t_lexer.h"

#include <cctype>
#include <utility>

namespace aster {
namespace tfrontend {

std::string TParseError::render() const {
    return code_ + " at " + std::to_string(line_) + ":" +
           std::to_string(column_) + ": " + message_;
}

bool isTKeyword(const TToken& tok, const char* keyword) {
    return tok.kind == TTokenKind::Keyword && tok.text == keyword;
}

bool isTName(const TToken& tok, const char* name) {
    return (tok.kind == TTokenKind::Ident ||
            tok.kind == TTokenKind::Keyword) &&
           tok.text == name;
}

namespace {

// .t keywords (结绳语法.md keyword table). Whole-identifier match only.
// Length-bucketed (2026-12-19 energy): every identifier token
// probed all 32 keywords; most identifiers are longer than any
// keyword and now reject on size alone.
bool isKeywordText(std::string_view text) {
    switch (text.size()) {
    case 3:  // 类 为 是 则 且 或 真 假 空
        return text == "类" || text == "为" || text == "是" ||
               text == "则" || text == "且" || text == "或" ||
               text == "真" || text == "假" || text == "空";
    case 6:  // 包名 继承 变量 常量 属于 创建 返回 结束 属性
             // 事件 方法 假如 如果 否则 循环 等待
             // 尝试 捕获 最终 抛出 (web-only extension keywords)
        return text == "包名" || text == "继承" ||
               text == "变量" || text == "常量" ||
               text == "属于" || text == "创建" ||
               text == "返回" || text == "结束" ||
               text == "属性" || text == "事件" ||
               text == "方法" || text == "假如" ||
               text == "如果" || text == "否则" ||
               text == "循环" || text == "等待" ||
               text == "尝试" || text == "捕获" ||
               text == "最终" || text == "抛出";
    case 9:  // 本对象 父对象 属性读 属性写
        return text == "本对象" || text == "父对象" ||
               text == "属性读" || text == "属性写";
    case 12:  // 定义事件 订阅事件 退出循环 跳过循环
        return text == "定义事件" || text == "订阅事件" ||
               text == "退出循环" || text == "跳过循环";
    case 18:  // 取消订阅事件 (web-only extension keyword)
        return text == "取消订阅事件";
    default:
        return false;
    }
}

// Full-width punctuation -> ASCII (standing 全角标点归一化 decision).
// Returns 0 when the code point is not a normalisable full-width punct.
char normalizeFullwidthPunct(char32_t cp) {
    switch (cp) {
    case 0xFF01: return '!';
    case 0xFF02: return '"';
    case 0xFF03: return '#';
    case 0xFF04: return '$';
    case 0xFF05: return '%';
    case 0xFF06: return '&';
    case 0xFF07: return '\'';
    case 0xFF08: return '(';
    case 0xFF09: return ')';
    case 0xFF0A: return '*';
    case 0xFF0B: return '+';
    case 0xFF0C: return ',';
    case 0xFF0D: return '-';
    case 0xFF0E: return '.';
    case 0xFF0F: return '/';
    case 0xFF1A: return ':';
    case 0xFF1B: return ';';
    case 0xFF1C: return '<';
    case 0xFF1D: return '=';
    case 0xFF1E: return '>';
    case 0xFF1F: return '?';
    case 0xFF20: return '@';
    case 0xFF3B: return '[';
    case 0xFF3C: return '\\';
    case 0xFF3D: return ']';
    case 0xFF3E: return '^';
    case 0xFF3F: return '_';
    case 0xFF5B: return '{';
    case 0xFF5C: return '|';
    case 0xFF5D: return '}';
    case 0xFF5E: return '~';
    case 0x3001: return ','; // 、
    case 0x3002: return '.'; // 。
    default: return 0;
    }
}

bool isFullwidthAlnum(char32_t cp) {
    return (cp >= 0xFF10 && cp <= 0xFF19) || // full-width digits
           (cp >= 0xFF21 && cp <= 0xFF3A) || // full-width A-Z
           (cp >= 0xFF41 && cp <= 0xFF5A);   // full-width a-z
}

// Identifier characters (CJK + Latin, no ICU: explicit ranges).
bool isIdentStart(char32_t cp) {
    if (cp == '_' || (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z'))
        return true;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return true;  // CJK Unified
    if (cp >= 0x3400 && cp <= 0x4DBF) return true;  // CJK Ext A
    if (cp >= 0xF900 && cp <= 0xFAFF) return true;  // CJK Compat
    if (cp >= 0x20000 && cp <= 0x2FA1F) return true; // CJK Ext B-F + Compat
    if (cp >= 0x3041 && cp <= 0x309F) return true;  // hiragana
    if (cp >= 0x30A0 && cp <= 0x30FF) return true;  // katakana
    if (cp >= 0xAC00 && cp <= 0xD7AF) return true;  // hangul syllables
    if (cp >= 0x00C0 && cp <= 0x02AF) return true;  // Latin Extended
    return false;
}

bool isIdentContinue(char32_t cp) {
    if (isIdentStart(cp)) return true;
    if (cp >= '0' && cp <= '9') return true;
    if (cp == '$') return true;
    if (cp >= 0x0300 && cp <= 0x036F) return true; // combining marks
    return false;
}

bool isDigit(char32_t cp) { return cp >= '0' && cp <= '9'; }

std::string hex4(char32_t cp) {
    const char* digits = "0123456789ABCDEF";
    std::string out = "U+";
    for (int shift = 12; shift >= 0; shift -= 4)
        out += digits[(cp >> shift) & 0xF];
    return out;
}

// Decode one UTF-8 code point at byte offset `i`. On success returns the
// code point and sets `len` to its byte length; on invalid UTF-8 returns
// false (caller reports TD-F-101).
bool decodeUtf8(const std::string& src, std::size_t i, char32_t& cp,
                std::size_t& len) {
    unsigned char c = static_cast<unsigned char>(src[i]);
    if (c < 0x80) { cp = c; len = 1; return true; }
    if ((c & 0xE0) == 0xC0 && i + 1 < src.size()) {
        unsigned char c1 = static_cast<unsigned char>(src[i + 1]);
        if ((c1 & 0xC0) != 0x80) return false;
        cp = ((c & 0x1F) << 6) | (c1 & 0x3F);
        if (cp < 0x80) return false; // overlong
        len = 2;
        return true;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < src.size()) {
        unsigned char c1 = static_cast<unsigned char>(src[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(src[i + 2]);
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
        cp = ((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
        if (cp < 0x800) return false; // overlong
        if (cp >= 0xD800 && cp <= 0xDFFF) return false; // surrogate
        len = 3;
        return true;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < src.size()) {
        unsigned char c1 = static_cast<unsigned char>(src[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(src[i + 2]);
        unsigned char c3 = static_cast<unsigned char>(src[i + 3]);
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 ||
            (c3 & 0xC0) != 0x80)
            return false;
        cp = ((c & 0x07) << 18) | ((c1 & 0x3F) << 12) |
             ((c2 & 0x3F) << 6) | (c3 & 0x3F);
        if (cp < 0x10000 || cp > 0x10FFFF) return false;
        len = 4;
        return true;
    }
    return false;
}

// Append a code point to a string as UTF-8.
void appendUtf8(std::string& out, char32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

class Lexer {
public:
    Lexer(const std::string& source, const std::string& sourceFile)
        : src_(source), file_(sourceFile) {}

    std::vector<TToken> run() {
        std::vector<TToken> out;
        // ~5 source bytes per token in the basic library;
        // /6 under-reserved and the growth moves of the
        // 96-byte tokens were a top parse cost (energy4).
        out.reserve(src_.size() / 4 + 16);
        while (true) {
            skipWhitespaceAndComments();
            TSourcePos begin{line_, column_, pos_};
            if (pos_ >= src_.size()) {
                fill(out.emplace_back(TToken::Uninit{}), TTokenKind::Eof, "", "",
                     begin, 0);
                return out;
            }
            // ASCII fast dispatch (2026-12-19 energy2): most
            // token starts are ASCII; decoding the code point
            // here and again inside each lex* helper doubled
            // the decode work. Non-ASCII starts take the
            // original path below unchanged.
            unsigned char lead =
                static_cast<unsigned char>(src_[pos_]);
            if (lead < 0x80) {
                if (lead == '"') {
                    lexString(begin, out.emplace_back(TToken::Uninit{}));
                    continue;
                }
                if (lead == '\'') {
                    lexChar(begin, out.emplace_back(TToken::Uninit{}));
                    continue;
                }
                if (lead == '[' && pos_ + 1 < src_.size() &&
                    src_[pos_ + 1] == '[') {
                    lexLongString(begin, out.emplace_back(TToken::Uninit{}));
                    continue;
                }
                if (lead >= '0' && lead <= '9') {
                    lexNumber(begin, out.emplace_back(TToken::Uninit{}));
                    continue;
                }
                if (lead == '.' && pos_ + 1 < src_.size() &&
                    src_[pos_ + 1] >= '0' &&
                    src_[pos_ + 1] <= '9') {
                    lexNumber(begin, out.emplace_back(TToken::Uninit{}));
                    continue;
                }
                if (lead == '_' || (lead >= 'A' && lead <= 'Z') ||
                    (lead >= 'a' && lead <= 'z')) {
                    lexIdentOrKeyword(begin, out.emplace_back(TToken::Uninit{}));
                    continue;
                }
                if (lead == '$') {
                    advanceCp();
                    fill(out.emplace_back(TToken::Uninit{}), TTokenKind::Dollar,
                         slice(begin.byteOffset, 1), "", begin, 1);
                    continue;
                }
                lexPunctOrOperator(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            char32_t cp = peekCp();
            if (cp == '"') {
                lexString(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (cp == '\'') {
                lexChar(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (cp == '[' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '[') {
                lexLongString(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (isDigit(cp)) {
                lexNumber(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (cp == '.' && pos_ + 1 < src_.size() &&
                src_[pos_ + 1] >= '0' && src_[pos_ + 1] <= '9') {
                lexNumber(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (isIdentStart(cp)) {
                lexIdentOrKeyword(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (cp == '$') {
                // `$` at identifier-start position is its own token (the
                // `$属性` key marker in @组件配置 tables). `$` inside an
                // identifier is consumed by lexIdentOrKeyword instead.
                advanceCp();
                fill(out.emplace_back(TToken::Uninit{}), TTokenKind::Dollar,
                     slice(begin.byteOffset, 1), "", begin, 1);
                continue;
            }
            if (char norm = normalizeFullwidthPunct(cp)) {
                // Full-width punctuation in punct position: normalise and
                // re-lex the ASCII equivalent as a single-char token.
                advanceCp();
                lexSingleAscii(norm, begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            if (isFullwidthAlnum(cp)) {
                fail("TD-F-102",
                     "非法标识符字符 " + hex4(cp) +
                         "：全角字母/数字不得进入标识符",
                     begin);
            }
            if (cp < 0x80) {
                lexPunctOrOperator(begin, out.emplace_back(TToken::Uninit{}));
                continue;
            }
            fail("TD-F-101", "不支持的源码字符 " + hex4(cp), begin);
        }
    }

private:
    const std::string& src_;
    const std::string& file_;
    std::size_t pos_ = 0;
    unsigned line_ = 1;
    unsigned column_ = 1;

    // Fill a token slot in place (2026-12-19 energy4):
    // text/value are views (source slices or static
    // literals), so lexing a token allocates nothing unless
    // a literal's escapes need decoding into ownedValue.
    void fill(TToken& t, TTokenKind kind, std::string_view text,
              std::string_view value, TSourcePos pos,
              std::size_t byteLen) {
        t.kind = kind;
        t.text = text;
        t.value = value;
        t.pos = pos;
        t.byteLength = byteLen;
    }
    std::string_view slice(std::size_t start, std::size_t len) const {
        return std::string_view(src_.data() + start, len);
    }

    [[noreturn]] void fail(const std::string& code, const std::string& msg,
                           TSourcePos pos) {
        (void)file_;
        // Span: the offending character at pos (unclosed
        // constructs report their opening character).
        throw TParseError(code, msg, pos.line, pos.column, pos.line,
                          pos.column + 1);
    }

    // Decode the code point at pos_ (caller guarantees pos_ < size()).
    // Invalid UTF-8 throws TD-F-101.
    char32_t peekCp() {
        char32_t cp = 0;
        std::size_t len = 0;
        if (!decodeUtf8(src_, pos_, cp, len))
            fail("TD-F-101", "无效的 UTF-8 字节",
                 TSourcePos{line_, column_, pos_});
        return cp;
    }

    // Consume one code point, updating line/column.
    char32_t advanceCp() {
        char32_t cp = 0;
        std::size_t len = 0;
        if (!decodeUtf8(src_, pos_, cp, len))
            fail("TD-F-101", "无效的 UTF-8 字节",
                 TSourcePos{line_, column_, pos_});
        pos_ += len;
        if (cp == '\n') {
            ++line_;
            column_ = 1;
        } else {
            ++column_;
        }
        return cp;
    }

    // Validate one non-ASCII code point at pos_ and consume it
    // (column +1, never a newline: U+000A is ASCII). Same
    // TD-F-101 failure advanceCp reported.
    void consumeNonAscii() {
        // Fast path (2026-12-20 energy5): a well-formed
        // 3-byte sequence (the CJK bulk of .t source) is
        // validated by byte ranges alone -- E0 needs second
        // byte >= A0 (overlong), ED needs <= 9F (surrogate),
        // exactly decodeUtf8's checks. Anything else takes
        // the original decode path and its TD-F-101.
        unsigned char b0 =
            static_cast<unsigned char>(src_[pos_]);
        if (b0 >= 0xE0 && b0 <= 0xEF && pos_ + 2 < src_.size()) {
            unsigned char b1 =
                static_cast<unsigned char>(src_[pos_ + 1]);
            unsigned char b2 =
                static_cast<unsigned char>(src_[pos_ + 2]);
            if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80 &&
                (b0 != 0xE0 || b1 >= 0xA0) &&
                (b0 != 0xED || b1 <= 0x9F)) {
                pos_ += 3;
                ++column_;
                return;
            }
        }
        char32_t cp = 0;
        std::size_t len = 0;
        if (!decodeUtf8(src_, pos_, cp, len))
            fail("TD-F-101", "无效的 UTF-8 字节",
                 TSourcePos{line_, column_, pos_});
        pos_ += len;
        ++column_;
    }

    void skipWhitespaceAndComments() {
        // Byte scan (2026-12-19 energy2): whitespace and comment
        // bodies were consumed code point by code point through
        // advanceCp (a full UTF-8 decode per byte). ASCII runs
        // now advance in bulk; non-ASCII still validates.
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\v' ||
                c == '\f') {
                ++pos_;
                ++column_;
                continue;
            }
            if (c == '\n') {
                ++pos_;
                ++line_;
                column_ = 1;
                continue;
            }
            if (c == '/' && pos_ + 1 < src_.size() &&
                src_[pos_ + 1] == '/') {
                pos_ += 2;
                column_ += 2;
                while (pos_ < src_.size() && src_[pos_] != '\n') {
                    if (static_cast<unsigned char>(src_[pos_]) <
                        0x80) {
                        ++pos_;
                        ++column_;
                    } else {
                        consumeNonAscii();
                    }
                }
                continue;
            }
            if (c == '/' && pos_ + 1 < src_.size() &&
                src_[pos_ + 1] == '*') {
                TSourcePos begin{line_, column_, pos_};
                pos_ += 2;
                column_ += 2;
                bool closed = false;
                while (pos_ < src_.size()) {
                    char d = src_[pos_];
                    if (d == '*' && pos_ + 1 < src_.size() &&
                        src_[pos_ + 1] == '/') {
                        pos_ += 2;
                        column_ += 2;
                        closed = true;
                        break;
                    }
                    if (d == '\n') {
                        ++pos_;
                        ++line_;
                        column_ = 1;
                    } else if (static_cast<unsigned char>(d) <
                               0x80) {
                        ++pos_;
                        ++column_;
                    } else {
                        consumeNonAscii();
                    }
                }
                if (!closed)
                    fail("TD-F-201", "块注释未闭合，缺少 */", begin);
                continue;
            }
            return;
        }
    }

    void lexSingleAscii(char c, TSourcePos begin, TToken& tok) {
        // Single ASCII punctuation char (possibly from full-width
        // normalisation) -> its token. `"`/`'` never reach here.
        // The text views a static ASCII table: for a
        // full-width source char the slice would be the
        // 3-byte original, not the normalised char.
        static const std::string kAscii = [] {
            std::string all;
            for (int i = 0; i < 128; ++i)
                all += static_cast<char>(i);
            return all;
        }();
        std::string_view text(&kAscii[static_cast<unsigned char>(c)],
                              1);
        switch (c) {
        case '(': fill(tok, TTokenKind::LParen, text, "", begin, 1); return;
        case ')': fill(tok, TTokenKind::RParen, text, "", begin, 1); return;
        case '{': fill(tok, TTokenKind::LBrace, text, "", begin, 1); return;
        case '}': fill(tok, TTokenKind::RBrace, text, "", begin, 1); return;
        case '[': fill(tok, TTokenKind::LBracket, text, "", begin, 1); return;
        case ']': fill(tok, TTokenKind::RBracket, text, "", begin, 1); return;
        case ';': fill(tok, TTokenKind::Semicolon, text, "", begin, 1); return;
        case ',': fill(tok, TTokenKind::Comma, text, "", begin, 1); return;
        case '.': fill(tok, TTokenKind::Dot, text, "", begin, 1); return;
        case ':': fill(tok, TTokenKind::Colon, text, "", begin, 1); return;
        case '?': fill(tok, TTokenKind::Question, text, "", begin, 1); return;
        case '@': fill(tok, TTokenKind::At, text, "", begin, 1); return;
        case '#': fill(tok, TTokenKind::Hash, text, "", begin, 1); return;
        case '$': fill(tok, TTokenKind::Dollar, text, "", begin, 1); return;
        case '!': fill(tok, TTokenKind::Bang, text, "", begin, 1); return;
        case '~': fill(tok, TTokenKind::Tilde, text, "", begin, 1); return;
        case '+': fill(tok, TTokenKind::Plus, text, "", begin, 1); return;
        case '-': fill(tok, TTokenKind::Minus, text, "", begin, 1); return;
        case '*': fill(tok, TTokenKind::Star, text, "", begin, 1); return;
        case '/': fill(tok, TTokenKind::Slash, text, "", begin, 1); return;
        case '%': fill(tok, TTokenKind::Percent, text, "", begin, 1); return;
        case '&': fill(tok, TTokenKind::Amp, text, "", begin, 1); return;
        case '|': fill(tok, TTokenKind::Pipe, text, "", begin, 1); return;
        case '^': fill(tok, TTokenKind::Caret, text, "", begin, 1); return;
        case '=': fill(tok, TTokenKind::Assign, text, "", begin, 1); return;
        case '<': fill(tok, TTokenKind::Less, text, "", begin, 1); return;
        case '>': fill(tok, TTokenKind::Greater, text, "", begin, 1); return;
        default:
            fail("TD-F-101",
                 std::string("不支持的源码字符 '") + c + "'", begin);
        }
    }

    // Operators / punctuation starting at an ASCII char. Longest match.
    void lexPunctOrOperator(TSourcePos begin, TToken& tok) {
        std::size_t start = pos_;
        char c = src_[pos_];
        auto take = [&](std::size_t n) {
            for (std::size_t i = 0; i < n; ++i) advanceCp();
        };
        auto has = [&](std::size_t off, char want) {
            return pos_ + off < src_.size() && src_[pos_ + off] == want;
        };
        auto mk = [&](TTokenKind kind, std::size_t n) {
            take(n);
            fill(tok, kind, slice(start, pos_ - start), "", begin,
                 pos_ - start);
        };
        switch (c) {
        case '.':
            if (has(1, '.') && has(2, '.')) { mk(TTokenKind::Ellipsis, 3); return; }
            { mk(TTokenKind::Dot, 1); return; }
        case ':':
            if (has(1, ':')) { mk(TTokenKind::ColonColon, 2); return; }
            { mk(TTokenKind::Colon, 1); return; }
        case '-':
            if (has(1, '>')) { mk(TTokenKind::Arrow, 2); return; }
            if (has(1, '-')) { mk(TTokenKind::MinusMinus, 2); return; }
            if (has(1, '=')) { mk(TTokenKind::MinusAssign, 2); return; }
            { mk(TTokenKind::Minus, 1); return; }
        case '+':
            if (has(1, '+')) { mk(TTokenKind::PlusPlus, 2); return; }
            if (has(1, '=')) { mk(TTokenKind::PlusAssign, 2); return; }
            { mk(TTokenKind::Plus, 1); return; }
        case '=':
            if (has(1, '=')) { mk(TTokenKind::Eq, 2); return; }
            { mk(TTokenKind::Assign, 1); return; }
        case '!':
            if (has(1, '=')) { mk(TTokenKind::NotEq, 2); return; }
            { mk(TTokenKind::Bang, 1); return; }
        case '<':
            if (has(1, '<')) {
                if (has(2, '=')) { mk(TTokenKind::ShiftLeftAssign, 3); return; }
                { mk(TTokenKind::ShiftLeft, 2); return; }
            }
            if (has(1, '=') && has(2, '>'))
                { mk(TTokenKind::Swap, 3); return; }
            if (has(1, '=')) { mk(TTokenKind::LessEq, 2); return; }
            { mk(TTokenKind::Less, 1); return; }
        case '>':
            if (has(1, '>')) {
                if (has(2, '>')) {
                    if (has(3, '=')) { mk(TTokenKind::ShiftRightUnsignedAssign, 4); return; }
                    { mk(TTokenKind::ShiftRightUnsigned, 3); return; }
                }
                if (has(2, '=')) { mk(TTokenKind::ShiftRightAssign, 3); return; }
                { mk(TTokenKind::ShiftRight, 2); return; }
            }
            if (has(1, '=')) { mk(TTokenKind::GreaterEq, 2); return; }
            { mk(TTokenKind::Greater, 1); return; }
        case '&':
            if (has(1, '&')) { mk(TTokenKind::AmpAmp, 2); return; }
            if (has(1, '=')) { mk(TTokenKind::AmpAssign, 2); return; }
            { mk(TTokenKind::Amp, 1); return; }
        case '|':
            if (has(1, '|')) { mk(TTokenKind::PipePipe, 2); return; }
            if (has(1, '=')) { mk(TTokenKind::PipeAssign, 2); return; }
            { mk(TTokenKind::Pipe, 1); return; }
        case '^':
            if (has(1, '=')) { mk(TTokenKind::CaretAssign, 2); return; }
            { mk(TTokenKind::Caret, 1); return; }
        case '*':
            if (has(1, '=')) { mk(TTokenKind::StarAssign, 2); return; }
            { mk(TTokenKind::Star, 1); return; }
        case '/':
            if (has(1, '=')) { mk(TTokenKind::SlashAssign, 2); return; }
            { mk(TTokenKind::Slash, 1); return; }
        case '%':
            if (has(1, '=')) { mk(TTokenKind::PercentAssign, 2); return; }
            { mk(TTokenKind::Percent, 1); return; }
        default:
            // Single-char punctuation: lexSingleAscii only builds the
            // token; the cursor advance is this caller's job (the
            // full-width path already advanced before calling it).
            advanceCp();
            lexSingleAscii(c, begin, tok);
            return;
        }
    }

    void lexIdentOrKeyword(TSourcePos begin, TToken& tok) {
        std::size_t start = pos_;
        // Single decode per code point (2026-12-19 energy2):
        // peekCp + advanceCp decoded every identifier char
        // twice. ASCII continue chars are a byte test.
        while (pos_ < src_.size()) {
            unsigned char b =
                static_cast<unsigned char>(src_[pos_]);
            if (b < 0x80) {
                bool cont = b == '_' || b == '$' ||
                            (b >= 'A' && b <= 'Z') ||
                            (b >= 'a' && b <= 'z') ||
                            (b >= '0' && b <= '9');
                if (!cont) break;
                ++pos_;
                ++column_;
                continue;
            }
            // CJK fast path (2026-12-20 energy5): U+4E00..
            // U+9FFF is E4 B8.. / E5..E9 lead bytes with
            // valid continuations; those code points are
            // always identifier-continue and never full-width
            // alnum, so the decode + range tables are skipped
            // for the bulk of .t identifiers. Invalid forms
            // fall through to the original path (TD-F-101).
            if (b >= 0xE4 && b <= 0xE9 && pos_ + 2 < src_.size()) {
                unsigned char b1 =
                    static_cast<unsigned char>(src_[pos_ + 1]);
                unsigned char b2 =
                    static_cast<unsigned char>(src_[pos_ + 2]);
                if ((b1 & 0xC0) == 0x80 &&
                    (b2 & 0xC0) == 0x80 &&
                    (b != 0xE4 || b1 >= 0xB8)) {
                    pos_ += 3;
                    ++column_;
                    continue;
                }
            }
            char32_t cp = 0;
            std::size_t len = 0;
            if (!decodeUtf8(src_, pos_, cp, len))
                fail("TD-F-101", "无效的 UTF-8 字节",
                     TSourcePos{line_, column_, pos_});
            if (isIdentContinue(cp)) {
                pos_ += len;
                ++column_;
                continue;
            }
            if (isFullwidthAlnum(cp)) {
                fail("TD-F-102",
                     "非法标识符字符 " + hex4(cp) +
                         "：全角字母/数字不得进入标识符",
                     TSourcePos{line_, column_, pos_});
            }
            break;
        }
        std::string_view text = slice(start, pos_ - start);
        TTokenKind kind =
            isKeywordText(text) ? TTokenKind::Keyword : TTokenKind::Ident;
        fill(tok, kind, text, "", begin, pos_ - start);
    }

    void lexNumber(TSourcePos begin, TToken& tok) {
        std::size_t start = pos_;
        bool isFloat = false;
        bool isHex = false;
        if (src_[pos_] == '0' && pos_ + 1 < src_.size() &&
            (src_[pos_ + 1] == 'b' || src_[pos_ + 1] == 'B')) {
            advanceCp();
            advanceCp();
            bool any = false;
            while (pos_ < src_.size() &&
                   (src_[pos_] == '0' || src_[pos_] == '1' ||
                    src_[pos_] == '_')) {
                if (src_[pos_] != '_') any = true;
                advanceCp();
            }
            if (!any)
                fail("TD-F-201", "二进制字面量缺少数字", begin);
        } else if (src_[pos_] == '0' && pos_ + 1 < src_.size() &&
            (src_[pos_ + 1] == 'x' || src_[pos_ + 1] == 'X')) {
            isHex = true;
            advanceCp();
            advanceCp();
            bool any = false;
            while (pos_ < src_.size() &&
                   ((src_[pos_] >= '0' && src_[pos_] <= '9') ||
                    (src_[pos_] >= 'a' && src_[pos_] <= 'f') ||
                    (src_[pos_] >= 'A' && src_[pos_] <= 'F') ||
                    src_[pos_] == '_')) {
                advanceCp();
                any = true;
            }
            if (!any)
                fail("TD-F-201", "十六进制字面量缺少数字", begin);
        } else {
            while (pos_ < src_.size() &&
                   ((src_[pos_] >= '0' && src_[pos_] <= '9') ||
                   src_[pos_] == '_'))
                advanceCp();
            if (pos_ < src_.size() && src_[pos_] == '.' &&
                !(pos_ + 1 < src_.size() && src_[pos_ + 1] == '.')) {
                // `.` starts a fraction when followed by a digit,
                // or by a float suffix/exponent (Java `1.f`,
                // `1.e3`); otherwise it is member access.
                char next = pos_ + 1 < src_.size() ? src_[pos_ + 1]
                                                   : '\0';
                if ((next >= '0' && next <= '9') || next == 'f' ||
                    next == 'F' || next == 'd' || next == 'D' ||
                    next == 'e' || next == 'E') {
                    isFloat = true;
                    advanceCp();
                    while (pos_ < src_.size() &&
                           ((src_[pos_] >= '0' && src_[pos_] <= '9') ||
                   src_[pos_] == '_'))
                        advanceCp();
                }
            }
            if (pos_ < src_.size() &&
                (src_[pos_] == 'e' || src_[pos_] == 'E')) {
                // Exponent only when followed by [+-]?digit.
                std::size_t savePos = pos_;
                unsigned saveLine = line_, saveCol = column_;
                advanceCp();
                if (pos_ < src_.size() &&
                    (src_[pos_] == '+' || src_[pos_] == '-'))
                    advanceCp();
                if (pos_ < src_.size() && src_[pos_] >= '0' &&
                    src_[pos_] <= '9') {
                    isFloat = true;
                    while (pos_ < src_.size() && src_[pos_] >= '0' &&
                           src_[pos_] <= '9')
                        advanceCp();
                } else {
                    // Not an exponent: roll back to before the `e`.
                    pos_ = savePos;
                    line_ = saveLine;
                    column_ = saveCol;
                }
            }
        }
        (void)isHex;
        TTokenKind kind = TTokenKind::IntLit;
        if (pos_ < src_.size()) {
            char s = src_[pos_];
            if (s == 'L' || s == 'l') {
                kind = TTokenKind::LongLit;
                advanceCp();
            } else if (s == 'F' || s == 'f') {
                kind = TTokenKind::FloatLit;
                advanceCp();
            } else if (s == 'D' || s == 'd') {
                kind = TTokenKind::DoubleLit;
                advanceCp();
            } else if (isFloat) {
                kind = TTokenKind::DoubleLit;
            }
        } else if (isFloat) {
            kind = TTokenKind::DoubleLit;
        }
        fill(tok, kind, slice(start, pos_ - start), "", begin,
             pos_ - start);
    }

    void lexString(TSourcePos begin, TToken& tok) {
        std::size_t start = pos_;
        ++pos_; // opening "
        ++column_;
        std::string decoded;
        bool closed = false;
        bool sawEscape = false;
        // No-escape strings keep value as a source slice
        // (2026-12-19 energy4); the decoded copy is built
        // only from the first escape on. Raw runs between
        // escapes are copied once from the source (energy2).
        // Non-ASCII still validates (TD-F-101) and counts
        // columns.
        std::size_t contentStart = pos_;
        std::size_t sliceStart = pos_;
        auto flushSlice = [&] {
            if (sawEscape && pos_ > sliceStart)
                decoded.append(src_.data() + sliceStart,
                               pos_ - sliceStart);
        };
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == '"') {
                flushSlice();
                ++pos_;
                ++column_;
                closed = true;
                break;
            }
            if (c == '\n')
                fail("TD-F-201", "字符串字面量未闭合，缺少 \"", begin);
            if (c == '\\') {
                if (!sawEscape) {
                    sawEscape = true;
                    decoded.assign(src_.data() + contentStart,
                                   pos_ - contentStart);
                } else {
                    flushSlice();
                }
                char32_t cp = decodeEscapeAt(pos_);
                appendUtf8(decoded, cp);
                sliceStart = pos_;
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x80) {
                ++pos_;
                ++column_;
            } else {
                consumeNonAscii();
            }
        }
        if (!closed)
            fail("TD-F-201", "字符串字面量未闭合，缺少 \"", begin);
        if (sawEscape) {
            tok.setOwnedValue(std::move(decoded));
            fill(tok, TTokenKind::StringLit,
                 slice(start, pos_ - start), tok.value, begin,
                 pos_ - start);
        } else {
            fill(tok, TTokenKind::StringLit,
                 slice(start, pos_ - start),
                 slice(contentStart, pos_ - 1 - contentStart),
                 begin, pos_ - start);
        }
    }

    // Decode an escape at src_[pos_] == '\\'; pos_ points at the backslash.
    // Advances pos_ past the escape and returns the decoded code point.
    char32_t decodeEscapeAt(std::size_t& cursor) {
        // cursor points at '\\'; work on src_ directly.
        std::size_t i = cursor + 1; // just past backslash
        auto failAt = [&](const std::string& msg) -> char32_t {
            fail("TD-F-201", msg,
                 TSourcePos{line_, column_, cursor});
            return 0; // unreachable
        };
        if (i >= src_.size()) return failAt("转义序列不完整");
        char c = src_[i++];
        char32_t result = 0;
        switch (c) {
        case 'n': result = '\n'; break;
        case 't': result = '\t'; break;
        case 'r': result = '\r'; break;
        case 'b': result = '\b'; break;
        case 'f': result = '\f'; break;
        case '0': case '1': case '2': case '3':
        case '4': case '5': case '6': case '7': {
            unsigned value = static_cast<unsigned>(c - '0');
            for (int k = 0; k < 2 && i < src_.size() && src_[i] >= '0' &&
                            src_[i] <= '7';
                 ++k) {
                value = value * 8 + static_cast<unsigned>(src_[i] - '0');
                ++i;
            }
            result = static_cast<char32_t>(value);
            break;
        }
        case 'u': {
            if (i + 4 > src_.size())
                return failAt("转义序列 \\u 后须跟 4 位十六进制数");
            unsigned value = 0;
            for (int k = 0; k < 4; ++k) {
                char h = src_[i++];
                value <<= 4;
                if (h >= '0' && h <= '9') value |= static_cast<unsigned>(h - '0');
                else if (h >= 'a' && h <= 'f') value |= static_cast<unsigned>(h - 'a' + 10);
                else if (h >= 'A' && h <= 'F') value |= static_cast<unsigned>(h - 'A' + 10);
                else return failAt("转义序列 \\u 含非十六进制字符");
            }
            result = static_cast<char32_t>(value);
            break;
        }
        case '\\': result = '\\'; break;
        case '"': result = '"'; break;
        case '\'': result = '\''; break;
        default:
            return failAt(std::string("不支持的转义序列 \\") + c);
        }
        // Advance the lexer's position past the escape (bytes i - cursor),
        // tracking line/column (escapes never contain a newline).
        while (cursor < i) {
            advanceCp();
        }
        return result;
    }

    void lexChar(TSourcePos begin, TToken& tok) {
        std::size_t start = pos_;
        advanceCp(); // opening '
        std::string decoded;
        bool sawEscape = false;
        if (pos_ >= src_.size() || src_[pos_] == '\n')
            fail("TD-F-201", "字符字面量未闭合，缺少 '", begin);
        if (src_[pos_] == '\\') {
            sawEscape = true;
            char32_t cp = decodeEscapeAt(pos_);
            appendUtf8(decoded, cp);
        } else {
            advanceCp();
        }
        if (pos_ >= src_.size() || src_[pos_] != '\'')
            fail("TD-F-201", "字符字面量须为单个字符", begin);
        std::size_t contentEnd = pos_;
        advanceCp(); // closing '
        if (sawEscape) {
            tok.setOwnedValue(std::move(decoded));
            fill(tok, TTokenKind::CharLit, slice(start, pos_ - start),
                 tok.value, begin,
                 pos_ - start);
        } else {
            fill(tok, TTokenKind::CharLit, slice(start, pos_ - start),
                 slice(start + 1, contentEnd - start - 1), begin,
                 pos_ - start);
        }
    }

    void lexLongString(TSourcePos begin, TToken& tok) {
        std::size_t start = pos_;
        pos_ += 2; // [[
        column_ += 2;
        std::size_t contentStart = pos_;
        bool closed = false;
        // Byte scan (2026-12-19 energy2) with the same UTF-8
        // validation and line/column accounting advanceCp did.
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ']' && pos_ + 1 < src_.size() &&
                src_[pos_ + 1] == ']') {
                closed = true;
                break;
            }
            if (c == '\n') {
                ++pos_;
                ++line_;
                column_ = 1;
            } else if (static_cast<unsigned char>(c) < 0x80) {
                ++pos_;
                ++column_;
            } else {
                consumeNonAscii();
            }
        }
        std::size_t contentEnd = pos_;
        if (!closed)
            fail("TD-F-201", "长文本未闭合，缺少 ]]", begin);
        pos_ += 2; // ]]
        column_ += 2;
        fill(tok, TTokenKind::LongStringLit,
             slice(start, pos_ - start),
             slice(contentStart, contentEnd - contentStart), begin,
             pos_ - start);
    }
};

} // namespace

std::vector<TToken> lexTSource(const std::string& source,
                               const std::string& /*sourceFile*/) {
    Lexer lexer(source, "");
    return lexer.run();
}

} // namespace tfrontend
} // namespace aster
