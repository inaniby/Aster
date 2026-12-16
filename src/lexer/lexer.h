// Lexer for the mainline (English) Aster language.
// P1: moved verbatim out of src/aster.cpp (no semantic change).
#pragma once

#include <cctype>
#include <string>
#include <vector>

#include "common/ast.h"

namespace aster {

class Lexer {
    const std::string& s; size_t p=0; unsigned line=1, col=1;
    char peek(size_t n=0) const { return p+n<s.size()?s[p+n]:'\0'; }
    char take() { char c=peek(); if(c){++p;if(c=='\n'){++line;col=1;}else ++col;} return c; }
    // v0.23.50-dev: the shared escape table for string and character literals.
    // Returns the unescaped byte (0..255). `\xHH` consumes two hex digits from
    // the stream; every other escape is the single character after the backslash.
    // An unsupported escape, or a malformed `\x`, is a lexer error.
    int unescape(char e, unsigned l, unsigned c) {
        switch(e){
            case 'n': return '\n';
            case 'r': return '\r';
            case 't': return '\t';
            case '0': return '\0';
            case '\\': return '\\';
            case '"': return '"';
            case '\'': return '\'';   // an apostrophe inside '...'
            case 'a': return '\a';    // v0.23.50-dev: the escapes the string table used to refuse
            case 'b': return '\b';
            case 'f': return '\f';
            case 'v': return '\v';
            case 'x': {
                auto hexv=[&](char d)->int{
                    if(d>='0'&&d<='9')return d-'0';
                    if(d>='a'&&d<='f')return d-'a'+10;
                    if(d>='A'&&d<='F')return d-'A'+10;
                    return -1;
                };
                char h1=take(); int hi=hexv(h1);
                char h2=take(); int lo=hexv(h2);
                if(hi<0||lo<0)throw Error("invalid \\x escape at "+std::to_string(l)+":"+std::to_string(c));
                return (hi<<4)|lo;
            }
            default: throw Error("unsupported escape at "+std::to_string(l)+":"+std::to_string(c));
        }
    }
public:
    explicit Lexer(const std::string& x):s(x){}
    std::vector<Token> run() {
        std::vector<Token> v;
        // Cold bootstrap TU is ~4.7 MB / ~900k tokens; growing
        // the token vector from empty copied it ~20 times.
        v.reserve(s.size()/5+16);
        for (;;) {
            for (;;) { // skip whitespace and comments (// line, /* block */)
                while (p<s.size()) {
                    char w=s[p];
                    if(w==' '||w=='\t'||w=='\r'||w=='\v'||w=='\f'){++p;++col;}
                    else if(w=='\n'){++p;++line;col=1;}
                    else break;
                }
                if (peek()=='/'&&peek(1)=='/') {
                    while(peek()&&peek()!='\n') take();
                    continue;
                }
                if (peek()=='/'&&peek(1)=='*') {
                    unsigned bl=line,bc=col; take(); take(); bool closed=false;
                    while(peek()){ if(peek()=='*'&&peek(1)=='/'){take();take();closed=true;break;} take(); }
                    if(!closed) throw Error("unterminated block comment at "+std::to_string(bl)+":"+std::to_string(bc));
                    continue;
                }
                break;
            }
            unsigned l=line,c=col; char ch=peek();
            if (!ch) { v.push_back({TK::End,"",l,c}); break; }
            if (std::isalpha((unsigned char)ch)||ch=='_') {
                // Span-assign instead of char-by-char append, and
                // dispatch keywords by length: the old chain ran
                // up to ~35 string compares per identifier, and
                // identifiers are the most common token in the
                // synthesised bootstrap TU.
                size_t begin=p;
                while(p<s.size()&&(std::isalnum((unsigned char)s[p])||s[p]=='_')) ++p;
                col+=(unsigned)(p-begin);
                std::string x(s.data()+begin,p-begin);
                TK k=TK::Ident;
                switch(x.size()){
                case 2:
                    if(x=="fn")k=TK::Fn; else if(x=="if")k=TK::If;
                    else if(x=="do")k=TK::Do; else if(x=="u8")k=TK::U8;
                    break;
                case 3:
                    if(x=="let")k=TK::Let; else if(x=="for")k=TK::For;
                    else if(x=="i32")k=TK::I32; else if(x=="ptr")k=TK::Ptr;
                    else if(x=="i64")k=TK::I64; else if(x=="u32")k=TK::U32;
                    else if(x=="u64")k=TK::U64; else if(x=="u16")k=TK::U16;
                    break;
                case 4:
                    if(x=="main")k=TK::Main; else if(x=="else")k=TK::Else;
                    else if(x=="bool")k=TK::Bool; else if(x=="void")k=TK::Void;
                    else if(x=="enum")k=TK::Enum; else if(x=="type")k=TK::Type;
                    else if(x=="case")k=TK::Case;
                    else if(x=="true")k=TK::True; else if(x=="char")k=TK::CharType;
                    break;
                case 5:
                    if(x=="while")k=TK::While; else if(x=="break")k=TK::Break;
                    else if(x=="false")k=TK::False; else if(x=="union")k=TK::Union;
                    else if(x=="const")k=TK::Const;
                    break;
                case 6:
                    if(x=="extern")k=TK::Extern; else if(x=="return")k=TK::Return;
                    else if(x=="switch")k=TK::Switch; else if(x=="struct")k=TK::Struct;
                    break;
                case 7:
                    if(x=="include")k=TK::Include; else if(x=="default")k=TK::Default;
                    break;
                case 8:
                    if(x=="continue")k=TK::Continue;
                    break;
                default: break;
                }
                // P1-13: `i8`/`i16` are context keywords, not reserved
                // words — the lexer leaves them as Ident and the parser
                // reads them as a type only where a type is expected
                // (parseType, the `i8(x)` cast). Any other position may
                // use them as identifiers (`let i8: i32 = 3;`), which
                // bdb7eb7 accepted. The remaining integer types stay
                // unconditional keywords, as before.
                // v0.23.67-dev: `type` and `const`. Neither is an identifier
                // anywhere in the shipped corpus — the byte baseline's examples,
                // stdlib and the self-hosting source all spell their own names
                // without them — so reserving both costs no existing program a
                // byte. (That is checked, not assumed: the alias-const suite
                // greps the corpus for both spellings before it uses them.)
                // v0.23.25-dev: true/false are reserved words now. No shipped
                // example or suite used either as an identifier, so the byte
                // baseline holds by construction.
                v.push_back({k,std::move(x),l,c}); continue;
            }
            if(std::isdigit((unsigned char)ch)) {
                std::string x;
                // v0.23.50-dev: digit separators. A '_' is accepted wherever a
                // digit may appear and is stripped at value-parse time, so
                // `1_000_000` reads as 1000000; a '_' with nothing on one side
                // simply ends the run here and unsignedLiteral reports the
                // malformed literal. Hex (`0x`) and binary (`0b`) prefixes are
                // recognised and their digit sets widened accordingly.
                x+=take();   // the first character is a digit
                bool isHex=false, isBin=false;
                if(x=="0"&&(peek()=='x'||peek()=='X'||peek()=='b'||peek()=='B')){
                    x+=take();
                    if(x[1]=='b'||x[1]=='B') isBin=true; else isHex=true;
                    bool okFirst = isBin ? (peek()=='0'||peek()=='1')
                                         : std::isxdigit((unsigned char)peek());
                    if(!okFirst)
                        throw Error(std::string(isBin?"binary":"hexadecimal")+" literal has no digits at "+std::to_string(l)+":"+std::to_string(c));
                }
                // v0.23.77-dev (audit): at most one fractional part and one
                // exponent, so `1.5.2` and `1e2e3` stop being two numbers glued
                // into one token.
                bool seenDot=false, seenExp=false;
                for(;;){
                    char q=peek();
                    if(q=='_'){ x+=take(); continue; }
                    if(isHex){ if(std::isxdigit((unsigned char)q)){ x+=take(); continue; } break; }
                    if(isBin){ if(q=='0'||q=='1'){ x+=take(); continue; } break; }
                    if(std::isdigit((unsigned char)q)){ x+=take(); continue; }
                    // v0.23.77-dev: a fractional part, `1.5`. The dot is taken
                    // only when a digit follows it, so `a.0`-shaped mistakes stay
                    // member-access errors, and hex/binary literals never grow one.
                    if(!isHex&&!isBin&&!seenDot&&!seenExp&&q=='.'&&std::isdigit((unsigned char)peek(1))){
                        seenDot=true;
                        x+=take();
                        while(std::isdigit((unsigned char)peek())) x+=take();
                        continue;
                    }
                    // v0.23.77-dev: an exponent, `1e9`, `1.5e-3`, `2E+4`. Taken
                    // only when it really is one — e/E, an optional sign, and at
                    // least one digit — so a letter that merely follows a number
                    // is still the next token, and a malformed `1e` is reported
                    // here instead of surfacing as "expected ';'" two tokens on.
                    if(!isHex&&!isBin&&!seenExp&&(q=='e'||q=='E')){
                        seenExp=true;
                        const char n1=peek(1), n2=peek(2);
                        const bool digitAfter=std::isdigit((unsigned char)n1);
                        const bool signThenDigit=(n1=='+'||n1=='-')&&std::isdigit((unsigned char)n2);
                        if(!digitAfter&&!signThenDigit)
                            throw Error("malformed exponent in a numeric literal at "+std::to_string(l)+":"+std::to_string(c));
                        x+=take();                                  // 'e' / 'E'
                        if(peek()=='+'||peek()=='-')x+=take();      // the sign
                        while(std::isdigit((unsigned char)peek())) x+=take();
                        continue;
                    }
                    break;
                }
                // v0.23.50-dev: optional numeric suffix — u / l / ul / lu
                // (case-insensitive). Anything else (ll, uu, a stray letter) is
                // a lexer error; the canonical four spell reduce to one of u, l,
                // ul, lu, which the parser maps to U32, I64, U64.
                std::string suf;
                while(peek()=='u'||peek()=='U'||peek()=='l'||peek()=='L') suf+=take();
                if(!suf.empty()){
                    std::string low; for(char s: suf) low += (s=='U'?'u':(s=='L'?'l':s));
                    bool ok = (low=="u"||low=="l"||low=="ul"||low=="lu");
                    if(!ok) throw Error("invalid numeric suffix '"+suf+"' at "+std::to_string(l)+":"+std::to_string(c));
                }
                x += suf;   // carry the suffix in s; unsignedLiteral strips it
                v.push_back({TK::Number,std::move(x),l,c}); continue;
            }
            if(ch=='"') {
                // Fast path: no escape / newline before the
                // closing quote -- span-assign the raw bytes.
                // (27k string literals in the bootstrap TU.)
                size_t q=p+1;
                while(q<s.size()&&s[q]!='"'&&s[q]!='\\'&&s[q]!='\n'&&s[q]!='\r') ++q;
                if(q<s.size()&&s[q]=='"'){
                    std::string value(s.data()+p+1,q-p-1);
                    col+=(unsigned)(q-p+1); p=q+1;
                    v.push_back({TK::String,std::move(value),l,c}); continue;
                }
                take(); std::string value; bool closed=false;
                while(peek()) {
                    char q=take();
                    if(q=='"'){closed=true;break;}
                    if(q=='\n'||q=='\r')throw Error("newline in string literal at "+std::to_string(l)+":"+std::to_string(c));
                    if(q=='\\') {
                        char e=take(); if(!e)break;
                        value += (char)unescape(e, line, col);
                    } else value+=q;
                }
                if(!closed)throw Error("unterminated string literal at "+std::to_string(l)+":"+std::to_string(c));
                v.push_back({TK::String,std::move(value),l,c}); continue;
            }
            // v0.23.50-dev: a character literal 'x' or '\xHH' holds exactly one
            // code unit (an escape counts as the one), closed by a single quote.
            // It lexes to a Char token carrying the byte value; the parser
            // materialises it as an i32 Num. Empty, overlong or unterminated
            // char literals are refused.
            if(ch=='\'') {
                take();
                int value=0;
                if(peek()=='\\') {
                    take(); char e=take();
                    if(!e) throw Error("unterminated char literal at "+std::to_string(l)+":"+std::to_string(c));
                    value=unescape(e, l, c);
                } else {
                    char q=take();
                    if(!q||q=='\''||q=='\n'||q=='\r')
                        throw Error("empty or unterminated char literal at "+std::to_string(l)+":"+std::to_string(c));
                    value=(unsigned char)q;
                }
                if(peek()!='\'')
                    throw Error("char literal must hold exactly one character at "+std::to_string(l)+":"+std::to_string(c));
                take();   // the closing quote
                v.push_back({TK::Char, std::string(1,(char)(unsigned char)value), l, c}); continue;
            }
            if ((unsigned char)ch > 127) throw Error("non-ASCII character at "+std::to_string(l)+":"+std::to_string(c)+" (Aster source must be ASCII)");
            take();
            switch(ch) {
                case '(':v.push_back({TK::LParen,"(",l,c});break; case ')':v.push_back({TK::RParen,")",l,c});break;
                case '{':v.push_back({TK::LBrace,"{",l,c});break; case '}':v.push_back({TK::RBrace,"}",l,c});break;
                case ':':v.push_back({TK::Colon,":",l,c});break; case ';':v.push_back({TK::Semi,";",l,c});break; case ',':v.push_back({TK::Comma,",",l,c});break;
                case '[':v.push_back({TK::LBracket,"[",l,c});break; case ']':v.push_back({TK::RBracket,"]",l,c});break; case '@':v.push_back({TK::At,"@",l,c});break;
                case '=': if(peek()=='='){take();v.push_back({TK::EqEq,"==",l,c});}else v.push_back({TK::Eq,"=",l,c});break;
                case '!': if(peek()=='='){take();v.push_back({TK::Ne,"!=",l,c});}else v.push_back({TK::Not,"!",l,c});break;
                case '.':v.push_back({TK::Dot,".",l,c});break;
                // v0.23.17-dev (round 1): the operator set. Every two-character
                // form is decided by one peek, and the three-character compound
                // shifts (`<<=`, `>>=`) by a second — so `<<=` can never be cut
                // into `<<` + `=`, and `&&` can never be cut into two `&`.
                case '+': {
                    if(peek()=='+'){take();v.push_back({TK::PlusPlus,"++",l,c});}
                    else if(peek()=='='){take();v.push_back({TK::PlusEq,"+=",l,c});}
                    else v.push_back({TK::Plus,"+",l,c});
                    break;
                }
                case '-': {
                    if(peek()=='>'){take();v.push_back({TK::Arrow,"->",l,c});}
                    else if(peek()=='-'){take();v.push_back({TK::MinusMinus,"--",l,c});}
                    else if(peek()=='='){take();v.push_back({TK::MinusEq,"-=",l,c});}
                    else v.push_back({TK::Minus,"-",l,c});
                    break;
                }
                case '*': {
                    if(peek()=='='){take();v.push_back({TK::StarEq,"*=",l,c});}
                    else v.push_back({TK::Star,"*",l,c});
                    break;
                }
                case '/': {
                    if(peek()=='='){take();v.push_back({TK::SlashEq,"/=",l,c});}
                    else v.push_back({TK::Slash,"/",l,c});
                    break;
                }
                case '%': {
                    if(peek()=='='){take();v.push_back({TK::PercentEq,"%=",l,c});}
                    else v.push_back({TK::Percent,"%",l,c});
                    break;
                }
                case '^': {
                    if(peek()=='='){take();v.push_back({TK::XorEq,"^=",l,c});}
                    else v.push_back({TK::BitXor,"^",l,c});
                    break;
                }
                case '~': v.push_back({TK::Tilde,"~",l,c});break;
                case '?': v.push_back({TK::Question,"?",l,c});break;
                case '&': {
                    if(peek()=='&'){take();v.push_back({TK::And,"&&",l,c});}
                    else if(peek()=='='){take();v.push_back({TK::AndEq,"&=",l,c});}
                    else v.push_back({TK::Amp,"&",l,c});
                    break;
                }
                case '|': {
                    if(peek()=='|'){take();v.push_back({TK::Or,"||",l,c});}
                    else if(peek()=='='){take();v.push_back({TK::OrEq,"|=",l,c});}
                    else v.push_back({TK::BitOr,"|",l,c});
                    break;
                }
                case '<': {
                    if(peek()=='='){take();v.push_back({TK::Le,"<=",l,c});}
                    else if(peek()=='<'){
                        take();
                        if(peek()=='='){take();v.push_back({TK::ShlEq,"<<=",l,c});}
                        else v.push_back({TK::Shl,"<<",l,c});
                    }
                    else v.push_back({TK::Lt,"<",l,c});
                    break;
                }
                case '>': {
                    if(peek()=='='){take();v.push_back({TK::Ge,">=",l,c});}
                    else if(peek()=='>'){
                        take();
                        if(peek()=='='){take();v.push_back({TK::ShrEq,">>=",l,c});}
                        else v.push_back({TK::Shr,">>",l,c});
                    }
                    else v.push_back({TK::Gt,">",l,c});
                    break;
                }
                default:throw Error("unexpected character at "+std::to_string(l)+":"+std::to_string(c));
            }
        }
        return v;
    }
};

}  // namespace aster
