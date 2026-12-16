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
        // Cold bootstrap TU is ~4.7 MB / 1.08M tokens (0.232
        // tokens per byte); growing the token vector from empty
        // copied it ~20 times, and reserving size()/5 still left
        // one realloc that move-constructed ~933k Tokens (the
        // single hottest frame in the bootstrap-parse profile).
        // size()/4 covers the synthesised TU with headroom.
        v.reserve(s.size()/4+16);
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
            if (!ch) { v.emplace_back(TK::End,"",0,l,c); break; }
            if ((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||ch=='_') {
                // Span-assign instead of char-by-char append, and
                // dispatch keywords by length on the span: the old
                // chain ran up to ~35 string compares per identifier,
                // and identifiers are the most common token in the
                // synthesised bootstrap TU. ASCII ranges replace
                // isalpha/isalnum (the language is ASCII-only; a
                // byte above 127 still reaches the error below).
                size_t begin=p;
                while(p<s.size()){
                    char d=s[p];
                    if((d>='a'&&d<='z')||(d>='A'&&d<='Z')||
                       (d>='0'&&d<='9')||d=='_')++p;
                    else break;
                }
                col+=(unsigned)(p-begin);
                const char* w=s.data()+begin;
                const size_t wn=p-begin;
                TK k=TK::Ident;
                auto kw=[&](const char* word){
                    for(size_t i=0;i<wn;i++)
                        if(w[i]!=word[i])return false;
                    return true;
                };
                switch(wn){
                case 2:
                    if(kw("fn"))k=TK::Fn; else if(kw("if"))k=TK::If;
                    else if(kw("do"))k=TK::Do; else if(kw("u8"))k=TK::U8;
                    break;
                case 3:
                    if(kw("let"))k=TK::Let; else if(kw("for"))k=TK::For;
                    else if(kw("i32"))k=TK::I32; else if(kw("ptr"))k=TK::Ptr;
                    else if(kw("i64"))k=TK::I64; else if(kw("u32"))k=TK::U32;
                    else if(kw("u64"))k=TK::U64; else if(kw("u16"))k=TK::U16;
                    break;
                case 4:
                    if(kw("main"))k=TK::Main; else if(kw("else"))k=TK::Else;
                    else if(kw("bool"))k=TK::Bool; else if(kw("void"))k=TK::Void;
                    else if(kw("enum"))k=TK::Enum; else if(kw("type"))k=TK::Type;
                    else if(kw("case"))k=TK::Case;
                    else if(kw("true"))k=TK::True; else if(kw("char"))k=TK::CharType;
                    break;
                case 5:
                    if(kw("while"))k=TK::While; else if(kw("break"))k=TK::Break;
                    else if(kw("false"))k=TK::False; else if(kw("union"))k=TK::Union;
                    else if(kw("const"))k=TK::Const;
                    break;
                case 6:
                    if(kw("extern"))k=TK::Extern; else if(kw("return"))k=TK::Return;
                    else if(kw("switch"))k=TK::Switch; else if(kw("struct"))k=TK::Struct;
                    break;
                case 7:
                    if(kw("include"))k=TK::Include; else if(kw("default"))k=TK::Default;
                    break;
                case 8:
                    if(kw("continue"))k=TK::Continue;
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
                v.emplace_back(k,std::string(w,wn),l,c); continue;
            }
            if(ch>='0'&&ch<='9') {
                // Span scan (2026-12-16 cold bootstrap-parse): the
                // token text is one span of the source, built once
                // at the end instead of char-by-char appends with a
                // take() (bounds + line/col bookkeeping) per digit.
                // The acceptance rules and diagnostics are the
                // ones the append version had, in the same order.
                const size_t begin=p;
                size_t q=p+1;   // the first character is a digit
                auto at=[&](size_t i)->char{
                    return i<s.size()?s[i]:'\0';
                };
                auto isDig=[&](char d){return d>='0'&&d<='9';};
                auto isHexDig=[&](char d){
                    return isDig(d)||(d>='a'&&d<='f')||
                           (d>='A'&&d<='F');
                };
                // v0.23.50-dev: digit separators. A '_' is accepted wherever a
                // digit may appear and is stripped at value-parse time, so
                // `1_000_000` reads as 1000000; a '_' with nothing on one side
                // simply ends the run here and unsignedLiteral reports the
                // malformed literal. Hex (`0x`) and binary (`0b`) prefixes are
                // recognised and their digit sets widened accordingly.
                bool isHex=false, isBin=false;
                if(ch=='0'&&(at(q)=='x'||at(q)=='X'||
                             at(q)=='b'||at(q)=='B')){
                    isBin=(at(q)=='b'||at(q)=='B');
                    isHex=!isBin;
                    ++q;
                    bool okFirst=isBin?(at(q)=='0'||at(q)=='1')
                                      :isHexDig(at(q));
                    if(!okFirst)
                        throw Error(std::string(isBin?"binary":"hexadecimal")+" literal has no digits at "+std::to_string(l)+":"+std::to_string(c));
                }
                // v0.23.77-dev (audit): at most one fractional part and one
                // exponent, so `1.5.2` and `1e2e3` stop being two numbers glued
                // into one token.
                bool seenDot=false, seenExp=false;
                for(;;){
                    char d=at(q);
                    if(d=='_'){ ++q; continue; }
                    if(isHex){ if(isHexDig(d)){ ++q; continue; } break; }
                    if(isBin){ if(d=='0'||d=='1'){ ++q; continue; } break; }
                    if(isDig(d)){ ++q; continue; }
                    // v0.23.77-dev: a fractional part, `1.5`. The dot is taken
                    // only when a digit follows it, so `a.0`-shaped mistakes stay
                    // member-access errors, and hex/binary literals never grow one.
                    if(!seenDot&&!seenExp&&d=='.'&&isDig(at(q+1))){
                        seenDot=true;
                        q+=2;
                        while(isDig(at(q))) ++q;
                        continue;
                    }
                    // v0.23.77-dev: an exponent, `1e9`, `1.5e-3`, `2E+4`. Taken
                    // only when it really is one — e/E, an optional sign, and at
                    // least one digit — so a letter that merely follows a number
                    // is still the next token, and a malformed `1e` is reported
                    // here instead of surfacing as "expected ';'" two tokens on.
                    if(!seenExp&&(d=='e'||d=='E')){
                        seenExp=true;
                        const char n1=at(q+1), n2=at(q+2);
                        const bool digitAfter=isDig(n1);
                        const bool signThenDigit=(n1=='+'||n1=='-')&&isDig(n2);
                        if(!digitAfter&&!signThenDigit)
                            throw Error("malformed exponent in a numeric literal at "+std::to_string(l)+":"+std::to_string(c));
                        ++q;                                  // 'e' / 'E'
                        if(at(q)=='+'||at(q)=='-')++q;        // the sign
                        while(isDig(at(q))) ++q;
                        continue;
                    }
                    break;
                }
                // v0.23.50-dev: optional numeric suffix — u / l / ul / lu
                // (case-insensitive). Anything else (ll, uu, a stray letter) is
                // a lexer error; the canonical four spell reduce to one of u, l,
                // ul, lu, which the parser maps to U32, I64, U64. The suffix
                // rides in the token text; unsignedLiteral strips it.
                const size_t sufBegin=q;
                while(at(q)=='u'||at(q)=='U'||at(q)=='l'||at(q)=='L') ++q;
                if(q>sufBegin){
                    auto low=[&](size_t i){
                        char d=s[i];
                        return d=='U'?'u':(d=='L'?'l':d);
                    };
                    const size_t sn=q-sufBegin;
                    bool ok=sn==1||(sn==2&&low(sufBegin)!=low(sufBegin+1));
                    if(!ok) throw Error("invalid numeric suffix '"+std::string(s.data()+sufBegin,sn)+"' at "+std::to_string(l)+":"+std::to_string(c));
                }
                col+=(unsigned)(q-begin); p=q;
                v.emplace_back(TK::Number,
                               std::string(s.data()+begin,q-begin),
                               l,c);
                continue;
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
                    v.emplace_back(TK::String,std::move(value),l,c); continue;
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
                v.emplace_back(TK::String,std::move(value),l,c); continue;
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
                v.emplace_back(TK::Char, std::string(1,(char)(unsigned char)value), l, c); continue;
            }
            if ((unsigned char)ch > 127) throw Error("non-ASCII character at "+std::to_string(l)+":"+std::to_string(c)+" (Aster source must be ASCII)");
            take();
            switch(ch) {
                case '(':v.emplace_back(TK::LParen,"(",1,l,c);break; case ')':v.emplace_back(TK::RParen,")",1,l,c);break;
                case '{':v.emplace_back(TK::LBrace,"{",1,l,c);break; case '}':v.emplace_back(TK::RBrace,"}",1,l,c);break;
                case ':':v.emplace_back(TK::Colon,":",1,l,c);break; case ';':v.emplace_back(TK::Semi,";",1,l,c);break; case ',':v.emplace_back(TK::Comma,",",1,l,c);break;
                case '[':v.emplace_back(TK::LBracket,"[",1,l,c);break; case ']':v.emplace_back(TK::RBracket,"]",1,l,c);break; case '@':v.emplace_back(TK::At,"@",1,l,c);break;
                case '=': if(peek()=='='){take();v.emplace_back(TK::EqEq,"==",2,l,c);}else v.emplace_back(TK::Eq,"=",1,l,c);break;
                case '!': if(peek()=='='){take();v.emplace_back(TK::Ne,"!=",2,l,c);}else v.emplace_back(TK::Not,"!",1,l,c);break;
                case '.':v.emplace_back(TK::Dot,".",1,l,c);break;
                // v0.23.17-dev (round 1): the operator set. Every two-character
                // form is decided by one peek, and the three-character compound
                // shifts (`<<=`, `>>=`) by a second — so `<<=` can never be cut
                // into `<<` + `=`, and `&&` can never be cut into two `&`.
                case '+': {
                    if(peek()=='+'){take();v.emplace_back(TK::PlusPlus,"++",2,l,c);}
                    else if(peek()=='='){take();v.emplace_back(TK::PlusEq,"+=",2,l,c);}
                    else v.emplace_back(TK::Plus,"+",1,l,c);
                    break;
                }
                case '-': {
                    if(peek()=='>'){take();v.emplace_back(TK::Arrow,"->",2,l,c);}
                    else if(peek()=='-'){take();v.emplace_back(TK::MinusMinus,"--",2,l,c);}
                    else if(peek()=='='){take();v.emplace_back(TK::MinusEq,"-=",2,l,c);}
                    else v.emplace_back(TK::Minus,"-",1,l,c);
                    break;
                }
                case '*': {
                    if(peek()=='='){take();v.emplace_back(TK::StarEq,"*=",2,l,c);}
                    else v.emplace_back(TK::Star,"*",1,l,c);
                    break;
                }
                case '/': {
                    if(peek()=='='){take();v.emplace_back(TK::SlashEq,"/=",2,l,c);}
                    else v.emplace_back(TK::Slash,"/",1,l,c);
                    break;
                }
                case '%': {
                    if(peek()=='='){take();v.emplace_back(TK::PercentEq,"%=",2,l,c);}
                    else v.emplace_back(TK::Percent,"%",1,l,c);
                    break;
                }
                case '^': {
                    if(peek()=='='){take();v.emplace_back(TK::XorEq,"^=",2,l,c);}
                    else v.emplace_back(TK::BitXor,"^",1,l,c);
                    break;
                }
                case '~': v.emplace_back(TK::Tilde,"~",1,l,c);break;
                case '?': v.emplace_back(TK::Question,"?",1,l,c);break;
                case '&': {
                    if(peek()=='&'){take();v.emplace_back(TK::And,"&&",2,l,c);}
                    else if(peek()=='='){take();v.emplace_back(TK::AndEq,"&=",2,l,c);}
                    else v.emplace_back(TK::Amp,"&",1,l,c);
                    break;
                }
                case '|': {
                    if(peek()=='|'){take();v.emplace_back(TK::Or,"||",2,l,c);}
                    else if(peek()=='='){take();v.emplace_back(TK::OrEq,"|=",2,l,c);}
                    else v.emplace_back(TK::BitOr,"|",1,l,c);
                    break;
                }
                case '<': {
                    if(peek()=='='){take();v.emplace_back(TK::Le,"<=",2,l,c);}
                    else if(peek()=='<'){
                        take();
                        if(peek()=='='){take();v.emplace_back(TK::ShlEq,"<<=",3,l,c);}
                        else v.emplace_back(TK::Shl,"<<",2,l,c);
                    }
                    else v.emplace_back(TK::Lt,"<",1,l,c);
                    break;
                }
                case '>': {
                    if(peek()=='='){take();v.emplace_back(TK::Ge,">=",2,l,c);}
                    else if(peek()=='>'){
                        take();
                        if(peek()=='='){take();v.emplace_back(TK::ShrEq,">>=",3,l,c);}
                        else v.emplace_back(TK::Shr,">>",2,l,c);
                    }
                    else v.emplace_back(TK::Gt,">",1,l,c);
                    break;
                }
                default:throw Error("unexpected character at "+std::to_string(l)+":"+std::to_string(c));
            }
        }
        return v;
    }
};

}  // namespace aster
