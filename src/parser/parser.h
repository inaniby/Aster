// Parser: the mainline (.ast) parser.
// P1: moved verbatim out of src/aster.cpp (no semantic change) into
// namespace aster. The class is defined here with all methods inline,
// exactly as it was in aster.cpp. It uses Lexer from src/lexer/lexer.h
// (the constructor lexes its input with Lexer(s).run()); every other
// name comes from src/common/ (ast.h / common.h) or from the global
// forward declarations kept in src/aster.cpp (sha256Hex).
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <ios>
#include <iterator>
#include <unordered_map>
#include <utility>
#include <sys/stat.h>

#include "common/ast.h"
#include "common/common.h"
#include "lexer/lexer.h"

namespace aster {

class Parser {
    std::vector<Token> t; size_t p=0;
    bool requireMain=true;
    const Token& cur()const{return t[p];}
    // Spelling test for context keywords (sizeof/len/f64/i8/
    // static/tls): length first, then bytes -- the string ==
    // const char* form it replaces ran per identifier token
    // (~241k on the bootstrap TU, several spellings each).
    static bool identIs(const std::string& s,const char* word){
        size_t n=0;while(word[n])++n;
        return s.size()==n&&std::memcmp(s.data(),word,n)==0;
    }
    // Owned by the outermost parser and handed down to every file it includes.
    IncludeState* includes=nullptr;
    IncludeState ownIncludes;
    // Name -> first index in functions/globals, maintained
    // lazily: every push site (declarations, string literals,
    // statics, embeds, include merges) just appends, and the
    // next lookup indexes the appended tail. The duplicate /
    // conflict checks used to rescan the whole vector per
    // declaration -- on the synthesised bootstrap TU (4,808
    // functions, 30,760 globals, mostly string literals) that
    // was ~210M string compares (duplicate-global scans plus
    // the final globals x functions conflict pass) and the
    // bulk of bootstrap-parse. First-index wins, exactly the
    // entry the old linear scan found first; dropIncluded's
    // erase marks the index dirty and the next lookup rebuilds
    // it (include merges are small and rare). A vector that
    // shrank behind our back (external mutation) also rebuilds.
    // Flat open-addressing name -> first-index table with
    // string_view keys into the functions/globals vectors
    // (2026-12-16 cold bootstrap-parse): the unordered_map it
    // replaces allocated a node plus a copied key string per
    // entry -- ~35k of each on the bootstrap TU, most keys
    // "__aster_string_N" past SSO length, so ~27k heap
    // allocations just to index string-literal globals.
    // Views stay valid while the vector's storage does; sync
    // rebuilds from scratch when the storage pointer moves
    // (reallocation moves SSO name buffers) or the vector
    // shrank / an erase marked the index dirty. First-index
    // wins, exactly the entry the old linear scan found first.
    struct FlatNameIndex {
        struct Entry { std::string_view name; size_t index=0;
                       bool used=false; };
        std::vector<Entry> slots;
        size_t count=0;
        static size_t hashOf(std::string_view name){
            // FNV-1a over the bytes, splitmix-style finaliser
            // so short similar names spread over the table.
            size_t h=1469598103934665603ull;
            for(char ch:name){
                h^=(size_t)(unsigned char)ch;
                h*=1099511628211ull;
            }
            h^=h>>33;h*=0xff51afd7ed558ccdull;h^=h>>33;
            return h;
        }
        void clear(){ slots.clear(); count=0; }
        void reserve(size_t want){
            size_t cap=16;
            while(cap<want*2)cap*=2;
            if(cap>slots.size())slots.assign(cap,Entry());
        }
        void grow(){
            std::vector<Entry> old=std::move(slots);
            slots.assign(old.empty()?16:old.size()*2,Entry());
            count=0;
            for(const Entry& e:old)
                if(e.used)emplace(e.name,e.index);
        }
        // Insert only when absent (first index wins).
        void emplace(std::string_view name,size_t index){
            if(slots.empty()||(count+1)*2>slots.size())grow();
            const size_t mask=slots.size()-1;
            size_t i=hashOf(name)&mask;
            while(slots[i].used){
                if(slots[i].name==name)return;
                i=(i+1)&mask;
            }
            slots[i].name=name;slots[i].index=index;
            slots[i].used=true;++count;
        }
        const size_t* find(std::string_view name) const {
            if(slots.empty())return nullptr;
            const size_t mask=slots.size()-1;
            size_t i=hashOf(name)&mask;
            while(slots[i].used){
                if(slots[i].name==name)return &slots[i].index;
                i=(i+1)&mask;
            }
            return nullptr;
        }
        bool countOf(std::string_view name) const {
            return find(name)!=nullptr;
        }
    };
    FlatNameIndex fnNameIndex,glNameIndex;
    size_t fnIndexed=0,glIndexed=0;
    bool fnIndexDirty=false,glIndexDirty=false;
    const void* fnStorage=nullptr;
    const void* glStorage=nullptr;
    void syncFnIndex(){
        if(fnIndexDirty||functions.size()<fnIndexed||
           (const void*)functions.data()!=fnStorage){
            fnNameIndex.clear();fnIndexed=0;fnIndexDirty=false;
            fnStorage=functions.data();
            if(functions.capacity()>fnNameIndex.slots.size()/2)
                fnNameIndex.reserve(functions.capacity());
        }
        for(;fnIndexed<functions.size();++fnIndexed)
            fnNameIndex.emplace(functions[fnIndexed].name,
                                fnIndexed);
    }
    void syncGlIndex(){
        if(glIndexDirty||globals.size()<glIndexed||
           (const void*)globals.data()!=glStorage){
            glNameIndex.clear();glIndexed=0;glIndexDirty=false;
            glStorage=globals.data();
            if(globals.capacity()>glNameIndex.slots.size()/2)
                glNameIndex.reserve(globals.capacity());
        }
        for(;glIndexed<globals.size();++glIndexed)
            glNameIndex.emplace(globals[glIndexed].name,
                                glIndexed);
    }
    bool eat(TK k){if(cur().k==k){++p;return true;}return false;}
    const Token& need(TK k,const char* msg){
        if(cur().k!=k)throw Error(std::string(msg)+" at "+
            std::to_string(cur().line)+":"+std::to_string(cur().col));
        return t[p++];
    }
    unsigned long long unsignedLiteral(const Token& tok,const char* what) {
        // v0.23.50-dev: digit separators and binary literals. The token
        // text may carry '_' between digits (and a 0x/0X/0b/0B prefix);
        // both are handled here so every caller — array lengths, the
        // integer-literal parser — inherits them for free. A '_' not
        // flanked by two digits, or a prefix with no digits after it, is a
        // malformed literal rather than a confusing downstream error.
        // v0.23.50-dev: the lexer carries an optional numeric suffix
        // (u/l/ul/lu) at the tail of the text; strip it before parsing the
        // value. The suffix only pins the literal's type, which the parser
        // reads on its own.
        // In-place scan (2026-12-16 cold bootstrap-parse): the old
        // form copied the token text three times (text, raw,
        // digits) and called std::stoull per number token --
        // ~50k times on the bootstrap TU. Same acceptance and
        // the same diagnostics, including overflow ("is too
        // large") and the binary-prefix-with-no-digits wording.
        const std::string& text=tok.s;
        size_t end=text.size();
        while(end>0 && (text[end-1]=='u'||text[end-1]=='U'||
                        text[end-1]=='l'||text[end-1]=='L')) --end;
        auto isAlnum=[](char ch){
            return (ch>='0'&&ch<='9')||(ch>='a'&&ch<='z')||
                   (ch>='A'&&ch<='Z');
        };
        size_t sig=0;
        for(size_t i=0;i<end;++i){
            if(text[i]=='_'){
                if(i==0||i+1>=end||!isAlnum(text[i-1])||
                   !isAlnum(text[i+1]))
                    throw Error(std::string("digit separator '_' must be between two digits in ")+what+" at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
            }else ++sig;
        }
        if(sig==0)
            throw Error(std::string("invalid ")+what+" at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
        // Significant (non-'_') character stream with one
        // character of lookahead, for the 0x/0b prefix test.
        size_t pos=0;
        auto nextSig=[&]()->char{
            while(pos<end&&text[pos]=='_')++pos;
            return pos<end?text[pos++]:'\0';
        };
        auto peekSig=[&]()->char{
            size_t q=pos;
            while(q<end&&text[q]=='_')++q;
            return q<end?text[q]:'\0';
        };
        unsigned base=10;
        bool bin=false;
        if(peekSig()=='0'){
            // Look past the '0' for an x/b prefix.
            size_t save=pos;
            nextSig();
            char c1=peekSig();
            if(c1=='x'||c1=='X'){base=16;nextSig();}
            else if(c1=='b'||c1=='B'){base=2;bin=true;nextSig();}
            else pos=save;
        }
        unsigned long long value=0;
        size_t digits=0;
        for(char ch=nextSig();ch;ch=nextSig()){
            unsigned d;
            if(ch>='0'&&ch<='9')d=(unsigned)(ch-'0');
            else if(ch>='a'&&ch<='f')d=(unsigned)(ch-'a')+10;
            else if(ch>='A'&&ch<='F')d=(unsigned)(ch-'A')+10;
            else d=base;
            if(d>=base)
                throw Error(std::string("invalid ")+what+" at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
            if(value>(~0ull-d)/base)
                throw Error(std::string(what)+" is too large at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
            value=value*base+d;
            ++digits;
        }
        if(digits==0){
            if(bin)
                throw Error(std::string("binary literal has no digits in ")+what+" at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
            throw Error(std::string("invalid ")+what+" at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
        }
        return value;
    }
    std::string functionName(){
        if(cur().k==TK::Ident||cur().k==TK::Main)return t[p++].s;
        throw Error("expected function name at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
    }
    // One type name, consumed when it matches and left alone when it does not,
    // so each call site can name the construct it was parsing. v0.23.2-dev
    // adds i64/u8/u16/u32 to the i32/ptr/bool set; every site that used to
    // accept exactly three types now accepts seven through this helper.
    bool parseType(Ty& out){
        // v0.23.80-dev: nested type spellings (`ptr<ptr<…>>`, nested
        // `fn(…)->…`) used to recurse through parseType/pointerType/
        // needType with no guard and segfaulted the compiler (exit 139).
        // Guard the nesting itself; sequential types do not accumulate.
        DepthGuard depthGuard(typeDepth,g_maxParseDepth,"type");
        switch(cur().k){
            case TK::I8:  out=Ty::I8;   ++p; return true;
            case TK::I16: out=Ty::I16;  ++p; return true;
            case TK::I32: out=Ty::I32;  ++p; return true;
            case TK::I64: out=Ty::I64;  ++p; return true;
            case TK::U8:  out=Ty::U8;   ++p; return true;
            case TK::U16: out=Ty::U16;  ++p; return true;
            case TK::U32: out=Ty::U32;  ++p; return true;
            case TK::U64: out=Ty::U64;  ++p; return true;   // v0.23.48-dev
            case TK::CharType: out=Ty::Char; ++p; return true;   // v0.23.69-dev: unsigned 8-bit type
            case TK::Ptr: return pointerType(out);
            case TK::Bool:out=Ty::Bool; ++p; return true;
            case TK::Void:out=Ty::Void; ++p; return true;   // v0.23.68-dev: only valid as a function return type
            // A struct type is spelled with the name it was declared with. An
            // identifier that is not a known struct is left alone: the caller
            // reports "expected a type" naming every spelling it accepts.
            case TK::Ident: {
                // v0.23.77-dev: `f64` is a built-in type name, spelled like a
                // struct name but answering before the struct table.
                if(identIs(cur().s,"f64")){out=Ty::F64;++p;return true;}
                if(identIs(cur().s,"f32")){out=Ty::F32;++p;return true;}   // v0.23.77-dev
                // P1-13: `i8`/`i16` are context keywords — the lexer
                // leaves them as Ident, so a type position reads them
                // here, before the struct/enum/alias tables (the same
                // shape as the f64/f32 precedent above). A struct, enum
                // or alias actually named `i8`/`i16` is therefore
                // shadowed as a type spelling, exactly like `f64`.
                if(identIs(cur().s,"i8")){out=Ty::I8;++p;return true;}
                if(identIs(cur().s,"i16")){out=Ty::I16;++p;return true;}
                // Empty-table guards: the synthesised bootstrap
                // TU declares no struct/enum/alias at all, so
                // these three tree walks per type spelling were
                // pure overhead there.
                if(!g_structIndex.empty()){
                    auto it=g_structIndex.find(cur().s);
                    if(it!=g_structIndex.end()){out=Ty::ofStruct(it->second);++p;return true;}
                }
                // v0.23.61-dev: an enum name is a type spelling too.
                if(!g_enumIndex.empty()){
                    auto ei=g_enumIndex.find(cur().s);
                    if(ei!=g_enumIndex.end()){out=Ty::ofEnum(ei->second);++p;return true;}
                }
                // v0.23.67-dev: a type alias is a type spelling too. The name
                // is replaced by the type it stands for and nothing downstream
                // ever sees the alias again; when it stands for a function
                // type the signature comes with it, exactly as it would have
                // had the signature been written out at this spot.
                if(const TypeAlias* ta=g_typeAlias.empty()?nullptr:typeAliasOf(cur().s)){
                    out=ta->ty;
                    if(ta->isFunc){pendingFuncType=true;pendingFuncSig=ta->sig;}
                    // v0.23.82-dev [fc]: the alias's return signature rides
                    // with its own, so the two pending slots are always
                    // written together — a reader of the return slot can
                    // never see a value left over from an earlier type.
                    pendingReturnFuncType=ta->returnIsFunc;pendingReturnFuncSig=ta->returnFuncSig;
                    ++p;return true;
                }
                return false;
            }
            // v0.23.37-dev: a function type spelling `fn (P1, …, Pn) : R`.
            // The storage type stays Ty::Ptr (a function pointer is an address);
            // the signature is parked in pendingFuncSig for the enclosing
            // declaration to capture, exactly as the element type rides beside
            // a ptr<…>. `fn` is already the function-definition keyword token.
            case TK::Fn: {
                ++p; need(TK::LParen,"expected '(' after fn");
                FuncSig sig;
                if(cur().k!=TK::RParen){
                    do {
                        Ty pt=needType("<function parameter type>");
                        sig.params.push_back(pt);
                    } while(eat(TK::Comma));
                }
            need(TK::RParen,"expected ')' after function parameter types");
            need(TK::Colon,"expected ':' in a function type");
            sig.ret=needType("<function return type>",/*allowVoid=*/true);
                // v0.23.82-dev [fc]: the return type's own fn signature (if
                // any) rides in pending right after its parse — needType
                // resets pending first, so nothing stale survives from the
                // parameters. Park it beside the outer signature before the
                // outer overwrites pending: a struct field of this type
                // carries both, so a call through the field can be checked
                // for what it returns.
                // v0.23.82-dev [fv-init] (A): and the return type's own
                // return signature moves down one slot first, so a third
                // level survives the shift — `fn(): fn(): Cb2` keeps Cb2
                // in pendingReturnReturn*, where the struct-field capture
                // reads it. Without the save the shift would overwrite it
                // with the inner `{[], Ptr}`.
                pendingReturnReturnFuncType=pendingReturnFuncType;pendingReturnReturnFuncSig=pendingReturnFuncSig;
                pendingReturnFuncType=pendingFuncType;pendingReturnFuncSig=pendingFuncSig;
                out=Ty::Ptr; pendingFuncType=true; pendingFuncSig=std::move(sig);
                return true;
            }
            default: return false;
        }
    }
    // `ptr` (untyped, the legacy one-i32 stride), `ptr<T>` (a pointer that
    // knows it strides over elements of type T — `ptr<i64>` indexes at 8 bytes,
    // `ptr<u8>` at 1), or `ptr<S>` for a pointer that knows what struct it
    // points at. All three share one 64-bit ABI; the annotation is what gives
    // `p[i]` its scale and `.field` its offsets.
    bool pointerType(Ty& out){
        need(TK::Ptr,"expected 'ptr'");
        if(cur().k!=TK::Lt){out=Ty::Ptr;return true;}
        ++p;
        // v0.23.34-dev: `ptr<T>` for any non-struct T is a strided element
        // pointer, so `let p: ptr<i64> = &w;` keeps the 8-byte stride `&w`
        // handed over instead of collapsing it back to four. `ptr<S>` stays
        // the field-aware pointer-to-struct it has always been, because
        // `p.f` — not `p[i]` — is what a struct pointer is for. parseType
        // consumes the name in both cases, so which one this is comes from
        // what it returned, never from asking for the identifier twice.
        Ty elem;
        if(parseType(elem)){
            need(TK::Gt,"expected '>' after the type in a ptr<...> type");
            out=(elem.k==Ty::Struct)?Ty::ptrTo(elem.sid):tyPtrToElem(elem);
            return true;
        }
        const Token& id=need(TK::Ident,"expected a struct name after 'ptr<'");
        need(TK::Gt,"expected '>' after the struct name in a ptr<...> type");
        auto it=g_structIndex.find(id.s);
        if(it==g_structIndex.end())
            throw Error("unknown struct type in ptr<"+id.s+"> at "+std::to_string(id.line)+":"+std::to_string(id.col));
        out=Ty::ptrTo(it->second);return true;
    }
    Ty needType(const char* what, bool allowVoid=false){
        // v0.23.37-dev: a fresh type parse starts with no pending function
        // signature. parseType sets pendingFuncType only when it consumes a
        // fn(…):… spelling; everything else leaves it false, so a signature
        // cannot survive into an unrelated declaration.
        // v0.23.82-dev [fc]: the return signature rides beside it, reset
        // together, for the same reason.
        pendingFuncType=false;pendingFuncSig=FuncSig();
        pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();
        // v0.23.82-dev [fv-init] (A): the third level rides with them.
        pendingReturnReturnFuncType=false;pendingReturnReturnFuncSig=FuncSig();
        Ty t=Ty::I32;
        if(!parseType(t))throw Error(std::string(what)+" at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
        // v0.23.68-dev: `void` is a function-return type only. Every other
        // spelling site (a let, a global, a parameter, a struct field, a
        // pointer element, a fn-pointer's parameter type) calls needType with
        // allowVoid=false, so `void` there is refused with one message; only
        // the two return-type positions pass allowVoid=true.
        if(t.k==Ty::Void&&!allowVoid)
            throw Error(std::string(what)+": void is only a function return type at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
        return t;
    }
    // v0.23.34-dev: a parameter type, which may take the array form `T[N]`
    // (or `T[N][M]`). An array parameter is taken *by address*: it decays to a
    // pointer to its first element, typed to stride at the element's real
    // width, so `fn sum(a: i32[4])` accepts the array itself, `&a`, or any
    // i32 pointer, and `a[i]` inside the body reads at the element's width —
    // exactly the value `&arr` hands over at the call site. The lengths are
    // validated like any array declaration but not remembered: a pointer
    // carries no extent, which is also why `a[i]` through the parameter is not
    // bounds-checked (there is no length to check against).
    Ty arrayParamType(std::vector<uint32_t>* outDims=nullptr){
        Ty t=needType(kTypeExpected);
        if(cur().k!=TK::LBracket)return t;
        std::vector<uint32_t> dims=arrayDimList("array parameter length",kMaxNonFrameArrayElements,"parameter");
        dimsTotal(dims,kMaxNonFrameArrayElements,"array parameter length","parameter",cur().line,cur().col);
        if(outDims)*outDims=dims;
        return tyPtrToElem(t);
    }
    uint32_t stringCounter=0, embedCounter=0;
    // v0.23.37-dev: needType parses a type; if it was a fn(…)->… spelling, the
    // signature is parked here for the enclosing declaration to capture (the
    // flag is cleared at the next needType, so it never leaks past a single
    // type). pendingFuncType is reset at the top of needType itself.
    bool pendingFuncType=false; FuncSig pendingFuncSig;
    // v0.23.82-dev [fc]: the fn signature of a fn type's *return* type,
    // parked beside pendingFuncSig by the fn branch / alias branch and read
    // only by the struct-field capture. The two slots are always written
    // together and reset together, so the return slot is fresh at any read.
    bool pendingReturnFuncType=false; FuncSig pendingReturnFuncSig;
    // v0.23.82-dev [fv-init] (A): the third level — the fn signature of a
    // fn type's return type's *return* type. The fn branch saves the old
    // pendingReturn* here before shifting it, so `fn(): fn(): Cb2` keeps
    // Cb2 instead of losing it at the shift (the [fc] two-slot scheme
    // could only hold two levels, and copying pendingReturn* itself into
    // a second-order slot would hand back the inner `{[], Ptr}`, not
    // Cb2). Only the struct-field capture reads this slot; needType
    // resets it beside the other two, and an alias spelling leaves it
    // empty (a TypeAlias carries no third slot — the same limit [c10]'s
    // Function.returnReturnFuncSig already has for alias-spelled
    // three-level return types).
    bool pendingReturnReturnFuncType=false; FuncSig pendingReturnReturnFuncSig;
    // ---------------------------------------------------------------- @embed
    //
    // @embed("path") is the address of a file's bytes and @embed_len("path") is
    // how many there are. Both are resolved while parsing, because the bytes
    // have to be in the object by the time code generation asks for the symbol.
    //
    // A path is relative to the directory the source file is in — the same rule
    // C uses for #include — so a program compiles the same wherever it is built
    // from. --embed-dir overrides it for a build that keeps its sources and its
    // assets apart.
    //
    // The same file embedded twice is one copy. Embedding is not a copy of the
    // file into every expression that names it; it is one object placed once.
    // --embed-dir / --include-dir when they were given, otherwise the directory
    // this file itself lives in. Keeping the flag and the file's own directory
    // apart is what lets an *included* file resolve its own paths against its
    // own directory instead of its includer's: before v0.23.13-dev there was
    // only one file, so the two were the same string and `embedDir` was set to
    // whichever one applied.
    std::string selfDir;
    // v0.23.81-dev (H-4/C-2): the @embed blob symbol is namespaced per
    // compilation unit. It used to be "__aster_embed_<n>" from a counter
    // that restarted at 0 in every unit, so any two objects that each
    // @embed a file both defined __aster_embed_0 and link-so refused
    // them as duplicates. embedPrefix names the unit: the source file's
    // basename with every non-alphanumeric byte as '_', capped at 32
    // chars, plus a hash of the full path — the hash is what
    // distinguishes two paths that sanitize (or truncate) to the same
    // spelling, e.g. same-basename files in different directories.
    // (The first version namespaced on the whole path and truncated it
    // to 32 chars, which dropped the basename whenever the repo path
    // was long — the full gate runs under a deep ci-artifacts path —
    // so the symbol no longer named its file.)
    std::string srcPath;      // the top-level source file, as given on the command line
    std::string embedPrefix;  // sanitized basename + "_h" + 12 hex of the full path's sha256; embedFile appends "_<n>"
    std::map<std::string,std::string> embedSymbols;             // resolved path -> global name
    std::map<std::string,std::vector<uint8_t>> embedBlobs;      // the bytes themselves; a map, so
                                                                // a reference to one stays valid
    std::string resolveEmbedPath(const std::string& path) const {
        if (path.empty()) return path;
        if (path[0] == '/') return path;
        if (!g_srcPathOpts.embedDir.empty()) return g_srcPathOpts.embedDir + "/" + path;
        if (!selfDir.empty()) return selfDir + "/" + path;
        return path;
    }
    // `include "path"` resolves by the same rule with its own override, and
    // against the *including* file's directory by default — C's #include rule,
    // which is what lets a file find its neighbours from any working directory.
    std::string resolveIncludePath(const std::string& path) const {
        if (path.empty()) return path;
        if (path[0] == '/') return path;
        if (!g_srcPathOpts.includeDir.empty()) return g_srcPathOpts.includeDir + "/" + path;
        if (!selfDir.empty()) return selfDir + "/" + path;
        return path;
    }
    // The bytes of `path`, read once and remembered. Every failure here is a
    // diagnostic rather than silence, because the alternative is a pointer to
    // something the program did not mean to point at.
    const std::vector<uint8_t>& embedFile(const std::string& path, unsigned line, unsigned col, uint64_t align) {
        const std::string full = resolveEmbedPath(path);
        auto seen = embedBlobs.find(full);
        if (seen != embedBlobs.end()) {
            // v0.23.71-dev: one path is one object (the dedup rule since
            // v0.23.7-dev). A second request may ask for a stricter
            // alignment; satisfy both by raising the single blob's alignment
            // to the maximum rather than creating a second copy or refusing
            // an include combination.
            auto sym=embedSymbols.find(full);
            if(sym!=embedSymbols.end())for(auto& g:globals)
                if(g.fromEmbed&&g.name==sym->second){if(align>g.align)g.align=align;break;}
            return seen->second;
        }
        struct stat st{};
        if (::stat(full.c_str(), &st) != 0) {
            throw Error("cannot open embedded file \"" + path + "\" (looked for \"" + full + "\") at "
                        + std::to_string(line) + ":" + std::to_string(col));
        }
        if (S_ISDIR(st.st_mode))
            throw Error("embedded file is a directory: \"" + full + "\" at "
                        + std::to_string(line) + ":" + std::to_string(col));
        if (st.st_size == 0)
            throw Error("embedded file is empty: \"" + full + "\" at "
                        + std::to_string(line) + ":" + std::to_string(col)
                        + " — a zero-byte resource is almost always the wrong path");
        // 16 MiB. Past this the file is not an asset, it is a mistake: rodata is
        // one segment and a build that quietly absorbs a hundreds-of-megabytes
        // blob is a build whose author meant to pass a different path.
        if (st.st_size > (1 << 24))
            throw Error("embedded file is too large (" + std::to_string((long long)st.st_size)
                        + " bytes, limit 16777216): \"" + full + "\"");
        std::ifstream f(full, std::ios::binary);
        if (!f) throw Error("cannot open embedded file \"" + full + "\" at "
                            + std::to_string(line) + ":" + std::to_string(col));
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (bytes.size() != (size_t)st.st_size)
            throw Error("short read of embedded file \"" + full + "\"");
        g_buildDeps[full]=sha256Hex(bytes);   // v0.23.77-dev: a build dependency
        // A map, not a vector: inserting a second blob must not move the first
        // one out from under a reference already handed to the caller.
        const std::vector<uint8_t>& data = embedBlobs.emplace(full, std::move(bytes)).first->second;
        // v0.23.81-dev (H-4/C-2): per-unit blob symbol (see embedPrefix).
        // The reference still goes through embedSymbols, keyed by the
        // resolved embedded path, so the name the code generator emits
        // for an @embed expression is the name made here, unchanged.
        const std::string symName = "__aster_embed_" + embedPrefix + "_" + std::to_string(embedCounter++);
        Global g; g.name = symName;
        g.isString = true;                 // rodata, laid out as the bytes it holds
        g.rawData = data;
        g.align = align;
        g.fromEmbed = true;                // v0.23.13-dev: not a declared global
        globals.push_back(std::move(g));
        embedSymbols[full] = symName;
        return data;
    }
    E primary() {
        // v0.23.35-dev: sizeof / len operators. Try the type spelling first
        // (sizeof(i32[4]), len(P[2])); failing that, parse an expression
        // (sizeof(x), len(a)). The type-form folds here with no context; the
        // expression-form folds later in sema (it needs the binding's dims).
        if(cur().k==TK::Ident&&(identIs(cur().s,"sizeof")||identIs(cur().s,"len"))){
            const std::string op=cur().s; const unsigned ln=cur().line, cl=cur().col; ++p;
            need(TK::LParen,("expected '(' after "+op).c_str());
            Ty t=Ty::I32; std::vector<uint32_t> dims;
            if(parseType(t)){
                while(cur().k==TK::LBracket){
                    ++p; const Token& lt=need(TK::Number,"expected array length after '['");
                    const uint64_t d=unsignedLiteral(lt,"array length");
                    if(d==0||d>kMaxNonFrameArrayElements)throw Error("array length out of range at "+std::to_string(lt.line)+":"+std::to_string(lt.col));
                    dims.push_back((uint32_t)d);
                    if(dims.size()>8)throw Error(loc(lt.line,lt.col,"arrays support at most 8 dimensions"));
                    need(TK::RBracket,"expected ']' after array length");
                }
                need(TK::RParen,("expected ')' after "+op+" type").c_str());
                dimsTotal(dims,kMaxNonFrameArrayElements,"array length","the "+op+" type",ln,cl);
                E x(new Expr(op=="sizeof"?Expr::SizeOf:Expr::Len));
                x->ty=t; x->idims=dims; x->line=ln; x->col=cl;
                // Type-form folds immediately: no binding context is required.
                if(op=="len"){
                    if(dims.empty())throw Error(loc(ln,cl,"len() requires an array type, e.g. len(i32[4])"));
                    x->n=dimsProduct(dims);
                } else x->n=sizeofTypeValue(t,dims);
                return x;
            }
            E inner=expr();
            need(TK::RParen,("expected ')' after "+op+" expression").c_str());
            E x(new Expr(op=="sizeof"?Expr::SizeOf:Expr::Len));
            x->a=std::move(inner); x->line=ln; x->col=cl;
            return x;
        }
        // v0.23.48-dev: an explicit cast, `u8(x)`, `i64(x)`, `bool(x)`, `ptr(x)`,
        // `ptr<i32>(x)` — the function-shaped spelling, the same one sizeof and len
        // use. The type keywords are reserved words, so a cast is recognized with
        // zero lookahead: a type keyword (optionally followed by `<...>`) followed
        // by '(' can be nothing else. Which source/target *combinations* are legal
        // is decided in Sema's typeOf; the parser only assembles the node here.
        // v0.23.60-dev: the cast target now spans the six integers plus bool,
        // ptr and ptr<S>, so every conversion C permits that does not involve a
        // struct is spellable — bool <-> integer, integer <-> ptr, ptr<S> <->
        // ptr<U>. (Which *combinations* are legal is decided in Sema's typeOf;
        // the parser only assembles the node and its target type here.)
        // P1-13: `i8`/`i16` are context keywords — `i8(x)` is still a
        // cast, recognized from the identifier spelling exactly like
        // the f64/f32 casts this branch already serves. The lookahead
        // for `(` is what makes the keyword contextual: a bare `i8`
        // (no paren follows) falls through to the variable read below,
        // so `let i8: i32 = 3; return i8;` works. (A variable named
        // `i8` therefore cannot be called as `i8(x)` — the call shape
        // is the cast — the same trade-off `f64` already makes, now
        // applied to `f64`/`f32` as well: previously a bare `f64`
        // died here with "expected '(' after f64" instead of reading
        // the variable.)
        if(cur().k==TK::Ident&&(identIs(cur().s,"f64")||identIs(cur().s,"f32")||identIs(cur().s,"i8")||identIs(cur().s,"i16"))
           &&p+1<t.size()&&t[p+1].k==TK::LParen){
            // v0.23.77-dev: `f64(x)` — the same function-shaped cast the integer
            // keywords use, recognized from the built-in type name.
            const Token& kw=t[p++];
            const std::string afterParen="expected '(' after "+kw.s;
            const std::string afterOperand="expected ')' after the "+kw.s+" operand";
            need(TK::LParen,afterParen.c_str());
            E inner=expr();
            need(TK::RParen,afterOperand.c_str());
            E x(new Expr(Expr::Cast));
            x->ty=kw.s=="f32"?Ty::F32:kw.s=="f64"?Ty::F64:kw.s=="i8"?Ty::I8:Ty::I16; x->a=std::move(inner); x->line=kw.line; x->col=kw.col;
            return x;
        }
        if(cur().k==TK::I8||cur().k==TK::I16||cur().k==TK::I32||cur().k==TK::I64||cur().k==TK::U8||cur().k==TK::U16||cur().k==TK::U32||cur().k==TK::U64||cur().k==TK::CharType||cur().k==TK::Bool||cur().k==TK::Ptr){
            const Token& kw=t[p++];
            // Parse the target type first — for `ptr` this may consume a
            // `<T>`/`<S>` argument that precedes the operand's '(' — then the
            // '(' operand ')'. (The operand's '(' is parsed AFTER the type so
            // `ptr<i32>(x)` reads the angle brackets before it looks for it.)
            Ty t=Ty::I32;
            switch(kw.k){
                case TK::I8:  t=Ty::I8; break;
                case TK::I16: t=Ty::I16; break;
                case TK::I32: t=Ty::I32; break;
                case TK::I64: t=Ty::I64; break;
                case TK::U8:  t=Ty::U8;  break;
                case TK::U16: t=Ty::U16; break;
                case TK::U32: t=Ty::U32; break;
                case TK::U64: t=Ty::U64; break;
                case TK::CharType: t=Ty::Char; break;   // v0.23.69-dev
                case TK::Bool: t=Ty::Bool; break;
                case TK::Ptr: {
                    // The `ptr` keyword is already consumed as kw, so the
                    // optional element/struct argument is parsed inline rather
                    // than through pointerType (which re-consumes `ptr`). Untyped
                    // `ptr` when there is no '<'; ptr<T> (strided) or ptr<S>
                    // (field-aware) when there is — the same two shapes
                    // pointerType builds.
                    t=Ty::Ptr;
                    if(cur().k==TK::Lt){
                        ++p;
                        Ty elem;
                        if(parseType(elem)){
                            need(TK::Gt,"expected '>' after the type in a ptr<...> cast");
                            t=(elem.k==Ty::Struct)?Ty::ptrTo(elem.sid):tyPtrToElem(elem);
                        } else {
                            const Token& id=need(TK::Ident,"expected a struct name after 'ptr<'");
                            need(TK::Gt,"expected '>' after the struct name in a ptr<...> cast");
                            auto it=g_structIndex.find(id.s);
                            if(it==g_structIndex.end())
                                throw Error("unknown struct type in ptr<"+id.s+"> at "+std::to_string(id.line)+":"+std::to_string(id.col));
                            t=Ty::ptrTo(it->second);
                        }
                    }
                    break;
                }
                default: break;   // t is already Ty::I32; the if above admits only the 8 cast keywords
            }
            need(TK::LParen,"expected '(' after cast type");
            E inner=expr();
            need(TK::RParen,"expected ')' after cast operand");
            E x(new Expr(Expr::Cast));
            x->ty=t; x->a=std::move(inner); x->line=kw.line; x->col=kw.col;
            return x;
        }
        // @embed("path") / @embed_len("path"): a file's bytes, resolved now.
        if (cur().k == TK::At) {
            const Token& at = t[p++];
            const Token& kw = need(TK::Ident, "expected 'embed' or 'embed_len' after '@'");
            if (kw.s != "embed" && kw.s != "embed_len")
                throw Error("unknown attribute '@" + kw.s + "' at " + std::to_string(at.line) + ":"
                            + std::to_string(at.col) + " (expected '@embed' or '@embed_len')");
            const std::string afterAt = "expected '(' after '@" + kw.s + "'";
            const std::string wantPath = "expected a file path after '@" + kw.s + "('";
            need(TK::LParen, afterAt.c_str());
            const Token& pathTok = need(TK::String, wantPath.c_str());
            // v0.23.71-dev: an optional second argument asks for the blob to
            // start at a power-of-two boundary. It is a literal, not an
            // expression: layoutObject has to know the alignment while it is
            // placing the bytes, long before codegen runs. The rule is exactly
            // @align(N)'s (power of two, at most 4096), because 4096 is also
            // the smallest page size Aster lays .rodata out against.
            uint64_t embedAlign=1;
            if(eat(TK::Comma)){
                if(kw.s!="embed")
                    throw Error("@embed_len takes no alignment argument at "+std::to_string(at.line)+":"+std::to_string(at.col));
                const Token& av=need(TK::Number,"expected a power-of-two alignment after '@embed(\"path\",'");
                embedAlign=unsignedLiteral(av,"embedded alignment");
                if(embedAlign==0||(embedAlign&(embedAlign-1))!=0)
                    throw Error("embedded alignment must be a power of two at "+std::to_string(av.line)+":"+std::to_string(av.col));
                if(embedAlign>4096)
                    throw Error("embedded alignment must not exceed 4096 bytes at "+std::to_string(av.line)+":"+std::to_string(av.col));
            }
            need(TK::RParen, "expected ')' after the file path");
            const std::vector<uint8_t>& data = embedFile(pathTok.s, at.line, at.col, embedAlign);
            if (kw.s == "embed_len") {
                // Folded here, so it is a literal everywhere downstream: a
                // global initializer, an array bound, a return value.
                if (data.size() > 0x7fffffffULL) throw Error("embedded file is too large to measure: " + pathTok.s);
                return E(new Expr(Expr::Num, (uint64_t)data.size()));
            }
            E x(new Expr(Expr::Embed));
            x->name = embedSymbols[resolveEmbedPath(pathTok.s)];
            x->line = pathTok.line; x->col = pathTok.col;
            return x;
        }
        if(cur().k==TK::String){const Token& tok=t[p++];
            Global g;
            // "__aster_string_N" built in place: the concat form
            // allocated a to_string temporary plus the result
            // (~27k string literals on the bootstrap TU).
            g.name="__aster_string_";
            { char num[16]; int nn=0; uint32_t v=stringCounter++;
              do{num[nn++]=(char)('0'+v%10);v/=10;}while(v);
              while(nn>0)g.name.push_back(num[--nn]); }
            g.isString=true;
            g.rawData.reserve(tok.s.size()+1);
            g.rawData.assign(tok.s.begin(),tok.s.end());
            g.rawData.push_back(0);g.align=1;
            globals.push_back(std::move(g));
            E x(new Expr(Expr::String));
            x->name=globals.back().name;
            x->line=tok.line;x->col=tok.col;return x;}
        if(eat(TK::LParen)){E x=expr();need(TK::RParen,"expected ')' ");return x;}
        // Literals are accepted up to the full unsigned 64-bit range (1.8e19).
        // v0.23.48-dev: the old signed-i64 ceiling is gone — u64 is a type now,
        // and the range check that used to live here moved to the declaration
        // site (initializerFits), which is what knows which slot the value was
        // meant for. Only a value past 2^64-1 has nowhere to go at all. The
        // u32/u8/u16 widths are still checked later, against the declared type.
        // v0.23.50-dev: the character literal — a Char token is an i32 Num
        // holding its byte value (0..255), exactly as an unsuffixed integer
        // literal is. The value rode the token from the lexer, so no second
        // parse is needed.
        // v0.23.50-dev: the character literal — a Char token carries its byte
        // value in s (exactly one code unit); the parser materialises it as an
        // i32 Num, exactly as an unsuffixed integer literal is.
        if(cur().k==TK::Char){const Token& tok=t[p++];E nn(new Expr(Expr::Num,(uint64_t)(unsigned char)tok.s[0]));nn->line=tok.line;nn->col=tok.col;return nn;}
        // v0.23.77-dev: a floating-point literal — a fraction (`1.5`) or an
        // exponent (`1e9`, `1.5e-3`). A hex or binary literal may contain the
        // letters e/E as digits, so those prefixes are excluded by name rather
        // than by scanning for the letter. The value is read with strtod, so the
        // decimal digits are rounded to the nearest double exactly once.
        if(cur().k==TK::Number){
            const std::string& txt=cur().s;
            const bool hexOrBin=txt.size()>1&&txt[0]=='0'&&(txt[1]=='x'||txt[1]=='X'||txt[1]=='b'||txt[1]=='B');
            bool looksFloat=false;
            if(!hexOrBin)for(char ch:txt)
                if(ch=='.'||ch=='e'||ch=='E'){looksFloat=true;break;}
            if(looksFloat){
                const Token& tok=t[p++];
                const char last=tok.s.empty()?0:tok.s[tok.s.size()-1];
                if(last=='u'||last=='U'||last=='l'||last=='L')
                    throw Error("a floating-point literal cannot carry an integer suffix ('"+tok.s+"') at "
                                +std::to_string(tok.line)+":"+std::to_string(tok.col));
                E nn(new Expr(Expr::Num)); nn->isFloat=true;
                nn->fv=std::strtod(tok.s.c_str(),nullptr);
                nn->line=tok.line; nn->col=tok.col;
                return nn;
            }
        }
        if(cur().k==TK::Number){const Token& tok=t[p++];
            // v0.23.50-dev: peel the optional suffix (u/l/ul/lu) off the token
            // text so the value parse and the type pin agree. The lexer already
            // validated the combination; here we only read it to choose the type.
            // Suffix shape from the tail bytes (the lexer has
            // already validated u/l/ul/lu): 0=none, 1=u, 2=l,
            // 3=ul/lu. Building suf/low strings per number
            // token was pure allocation churn.
            int sufKind=0;
            { const std::string& ts=tok.s; size_t e=ts.size();
              auto lowAt=[&](size_t i){
                  char ch=ts[i];
                  return ch=='U'?'u':(ch=='L'?'l':ch);
              };
              if(e>0&&(lowAt(e-1)=='u'||lowAt(e-1)=='l')){
                  if(e>1&&(lowAt(e-2)=='u'||lowAt(e-2)=='l')&&
                     lowAt(e-2)!=lowAt(e-1))sufKind=3;
                  else sufKind=lowAt(e-1)=='u'?1:2;
              } }
            unsigned long long n=unsignedLiteral(tok,"integer literal");
            if(n>0xffffffffffffffffULL)throw Error("integer literal exceeds u64 range at "+std::to_string(tok.line)+":"+std::to_string(tok.col));
            E nn(new Expr(Expr::Num,(uint64_t)n)); nn->line=tok.line; nn->col=tok.col;
            // v0.23.50-dev: a suffix pins the literal's type and constrains its
            // value to the width the suffix names, so `0xFFFFFFFFu` is a u32 and
            // not a value folded into i64. Unsuffixed literals keep their
            // context-driven i32 typing.
            if(sufKind!=0){
                if(sufKind==1){nn->suffix=Expr::LSU; if(n>0xffffffffULL)throw Error("u32 literal out of range at "+std::to_string(tok.line)+":"+std::to_string(tok.col));}
                else if(sufKind==2){nn->suffix=Expr::LSL; if(n>0x7fffffffffffffffULL)throw Error("i64 literal out of range at "+std::to_string(tok.line)+":"+std::to_string(tok.col));}
                else {nn->suffix=Expr::LSUL;}   // ul / lu — the full u64 range
            }
            // v0.23.75-dev (audit A-01): an *unsuffixed* literal past 2^63-1
            // has no signed 64-bit reading, and v0.23.48-dev accepts the whole
            // unsigned range here. Type it u64 — what C does with a decimal
            // constant too large for long long. Without this the literal keeps
            // the i32 type that every downstream rule reads, so a comparison
            // sign-interprets its top-bit-set pattern (`18446744073709551615 > 0`
            // answered false) and `/`, `%`, `>>` ran signed on it.
            if(sufKind==0&&n>0x7fffffffffffffffULL)nn->suffix=Expr::LSUL;
            return nn;
        }
        // v0.23.25-dev: true/false — Bool literals. They ride the Num node
        // (there is no other constant kind) but carry boolLit, so no type
        // rule can mistake them for the integers 0 and 1.
        if(cur().k==TK::True||cur().k==TK::False){
            const Token& tok=t[p++];
            E z(new Expr(Expr::Num,tok.k==TK::True?1u:0u));
            z->boolLit=true;z->line=tok.line;z->col=tok.col;return z;
        }
        if(cur().k==TK::Ident||cur().k==TK::Main){const Token& tok=t[p++];
            // v0.23.61-dev: an enumerated constant folds to its integer value
            // here, before the call/index/struct-literal branches, because an
            // enumerator is a value (like a literal), never any of those. From
            // this point every type rule and the code generator see a plain i32
            // Num; the nominal enum type only matters where a *type* is written.
            if(!g_enumConsts.empty()){
                auto ec=g_enumConsts.find(tok.s);
                if(ec!=g_enumConsts.end()){
                E z(new Expr(Expr::Num,(uint64_t)ec->second));
                z->enumConst=true; z->line=tok.line; z->col=tok.col; return z;
                }
            }
            if(eat(TK::LParen)){E x(new Expr(Expr::Call));x->name=tok.s;x->line=tok.line;x->col=tok.col;
                if(cur().k!=TK::RParen){x->args.reserve(4);do{x->args.push_back(expr());}while(eat(TK::Comma));}
                need(TK::RParen,"expected ')' after function arguments");
                return x;}
            if(eat(TK::LBracket)){E idx=expr();need(TK::RBracket,"expected ']' after array index");E x(new Expr(Expr::Index));x->name=tok.s;x->line=tok.line;x->col=tok.col;x->a=std::move(idx);return x;}
            // S { v1, v2 } : an aggregate literal, one value per field, in
            // declaration order. The name must be a declared struct, which is
            // what tells this apart from an identifier followed by a block.
            // v0.23.67-dev: the name may also be a type alias that stands for a
            // struct — `type P = Point; let p : P = P { 1, 2 };`. The literal
            // still carries the *struct's* name, because every later lookup
            // (the layout table, the constant image) keys off that.
            if(cur().k==TK::LBrace){
                int litSid=-1;
                auto si=g_structIndex.find(tok.s);
                if(si!=g_structIndex.end())litSid=si->second;
                else if(const TypeAlias* ta=typeAliasOf(tok.s)){if(ta->ty.k==Ty::Struct)litSid=ta->ty.sid;}
                if(litSid>=0){
                ++p;E z(new Expr(Expr::StructLit));z->name=structOf(litSid).name;z->line=tok.line;z->col=tok.col;
                if(cur().k!=TK::RBrace){do{z->args.push_back(expr());}while(eat(TK::Comma));}
                need(TK::RBrace,"expected '}' after struct literal");
                return z;}
            }
            E x(new Expr(Expr::Var));x->name=tok.s;x->line=tok.line;x->col=tok.col;return x;
        }
        throw Error("expected expression at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
    }
    // a.b , a.b.c , s.xs[i] , s.xs[i].f : field access and array-field
    // subscripting, interleaved left to right. v0.23.27-dev: this used to claim
    // that `*p.f` reads as `(*p).f` "as in C". It did read that way, but C does
    // the opposite — `*p.f` is `*(p.f)` there, because a unary operator's
    // operand reaches the postfix level. The prefix operators moved to unary()
    // above postfix(), which is what makes `-s.v` mean `-(s.v)` and `*p.f`
    // mean `*(p.f)`. v0.23.29-dev folds the once-separate `[]` pass into this
    // same loop so a `.` may follow a subscript: `s.xs[i].f` is a field of a
    // struct array element, which a struct-with-array-fields program needs.
    E postfix(){
        E x=primary();
        // v0.23.38-dev: `(` joins `.` and `[` — but only after a `.field`,
        // because only a field has a signature to call through (see the
        // FieldCall note at the Kind). A name followed by `(` is already a
        // Call the moment primary() returns it, and anything else keeps the
        // `(` for the enclosing level to report, so no existing diagnostic
        // changes.
        // v0.23.82-dev [c10]: `(` now also follows a Call, an Index, a
        // Deref and a FieldCall — a call's result, a subscript's element
        // and a dereferenced fn may themselves be called on the spot
        // (`getCb2()(41)`, `arr[0](41)`, `(*p)(41)`, `h.onGet()(41)`).
        // The `(` branch builds a Call for those (Field still builds a
        // FieldCall); whether the callee carries a signature is decided
        // by sema, which refuses an untyped result with the old wording.
        while(cur().k==TK::Dot||cur().k==TK::LBracket||(cur().k==TK::LParen&&(x->k==Expr::Field||x->k==Expr::Call||x->k==Expr::Index||x->k==Expr::Deref||x->k==Expr::FieldCall))){
            if(cur().k==TK::Dot){
                ++p;const Token& f=need(TK::Ident,"expected field name after '.'");
                E z(new Expr(Expr::Field));z->a=std::move(x);z->name=f.s;z->line=f.line;z->col=f.col;x=std::move(z);
            } else if(cur().k==TK::LParen){
                // `h.onClick(x)`: the call through a fn-pointer field. `a` is
                // the Field node, so the callee is found through the field's
                // own signature rather than through any name in scope; `name`
                // stays empty so nothing keys on it.
                // v0.23.82-dev [c10]: any other callee — a call's result, a
                // subscript's element, a dereferenced fn, a field call's
                // result — builds a plain Call instead, with `a` the callee
                // expression and `name` empty. Only a field takes the
                // FieldCall kind; the rest are calls through a value, and
                // sema decides whether that value carries a signature.
                const Token& lp=cur();++p;
                E z(new Expr(x->k==Expr::Field?Expr::FieldCall:Expr::Call));
                z->a=std::move(x);z->name="";z->line=lp.line;z->col=lp.col;
                if(cur().k!=TK::RParen){z->args.reserve(4);do{z->args.push_back(expr());}while(eat(TK::Comma));}
                need(TK::RParen,"expected ')' after function arguments");
                x=std::move(z);
            } else {
                // v0.23.29-dev: a fixed-length array field may be subscripted
                // — `s.xs[i]`. The base is a Field (the array field), the
                // index goes in `b`, and `name` is left empty so the named-array
                // Index path (which keys on `name`) never mistakes it for one.
                // Whether the field is actually an array field is decided by
                // sema; a `[` after a scalar or struct field is rejected there
                // as "cannot index non-array field".
                //
                // v0.23.31-dev: a `[` may now follow an *Index* too — that is
                // multi-dimensional indexing, `a[i][j]` and `s.xs[i][j]`. The
                // shape is the same one a Field takes: the base goes in `a`, the
                // index in `b`, `name` stays empty. What the base subscripts is
                // decided by sema, which answers "is this still an array?" from
                // the dimension list of whatever the base names — so the same
                // loop builds one, two and three dimensions without knowing
                // which it is looking at, exactly as the `.` and `[` passes were
                // folded into one loop in v0.23.29-dev.
                //
                // v0.23.34-dev: a `[` may follow an `&` too — `(&arr)[i]`. An
                // array parameter decays to a typed pointer and `&arr` yields
                // one, so the pointer a program can hold in a variable it can
                // also subscript where it is written: `let p = &arr; p[i]` and
                // `(&arr)[i]` are the same two steps. Only `&` is let through
                // here — a number, a call or a parenthesised sum still has no
                // stride, and refusing those in the parser keeps sema's
                // "cannot index this expression" for the shapes that have no
                // reading at all rather than for one that does.
                if(x->k!=Expr::Field&&x->k!=Expr::Index&&x->k!=Expr::AddrOf)
                    throw Error(loc(cur().line,cur().col,"cannot index this expression"));
                ++p;E idx=expr();need(TK::RBracket,"expected ']' after array index");
                E z(new Expr(Expr::Index));z->a=std::move(x);z->b=std::move(idx);
                z->name="";z->line=cur().line;z->col=cur().col;x=std::move(z);
            }
        }
        // v0.23.82-dev [c10]: the `(` after a call's result or a subscript's
        // element no longer ends here — the loop above claims it as a Call,
        // and the refusal for an untyped result moved to sema's checkCall,
        // which keeps the old wording. A `(` after anything else still
        // falls to the enclosing level, as before.
        return x;
    }
    // v0.23.27-dev: the prefix operators, at their own level between postfix()
    // and the binary ones. An operand is parsed at unary() depth, so a prefix
    // operator sees the whole postfix chain: `-s.v` is `-(s.v)`, `!s.ok` is
    // `!(s.ok)`, `~s.v` is `~(s.v)` and `*p.f` is `*(p.f)` — the C reading.
    // Until this release each took a primary() operand, which put the `.` on
    // the outside (`(-s).v`) and made every one of those a compile error when
    // the operand was a struct. `&` moves here too; it already reached
    // postfix(), so its meaning is unchanged.
    //
    // `&&` cannot be mistaken for two `&`: the lexer emits one token for the
    // logical form, and `eat(TK::Amp)` matches only the single one.
    E unary(){
        // v0.23.80-dev: a prefix chain (`!!!!…`, `-----x`, `*****p`) used to
        // recurse here with no guard — expr()'s DepthGuard is entered once
        // at the top and never re-entered by the prefix chain, so a long
        // chain drove the host off the C stack with no diagnostic. Guard
        // the chain itself; the guard is scoped, so flat operands do not
        // accumulate depth.
        DepthGuard depthGuard(exprDepth,g_maxParseDepth,"expression");
        if(eat(TK::Star)){E x=unary();E z(new Expr(Expr::Deref));z->line=x->line;z->col=x->col;z->a=std::move(x);return z;}
        // &x : the address of an lvalue. Only a struct lvalue has a typed
        // address today (Sema rejects the rest), so this is how a struct
        // reaches a C function that wants a pointer to one.
        if(eat(TK::Amp)){E x=unary();E z(new Expr(Expr::AddrOf));z->line=x->line;z->col=x->col;z->a=std::move(x);return z;}
        if(eat(TK::Minus)){E x=unary();E z(new Expr(Expr::Neg));z->line=x->line;z->col=x->col;z->a=std::move(x);return z;}
        if(eat(TK::Not)){E x=unary();E z(new Expr(Expr::Not));z->line=x->line;z->col=x->col;z->a=std::move(x);return z;}
        // v0.23.17-dev (round 1): `~x` — one's complement. Emitted as ORN with
        // the zero register, which is what a C compiler calls `mvn`.
        if(eat(TK::Tilde)){E x=unary();E z(new Expr(Expr::BitNot));z->line=x->line;z->col=x->col;z->a=std::move(x);return z;}
        return postfix();
    }
    // v0.23.17-dev (round 1): `%` joins `*` and `/`.
    E product(){E x=unary();while(cur().k==TK::Star||cur().k==TK::Slash||cur().k==TK::Percent){TK op=t[p++].k;E y=unary();E z(new Expr(op==TK::Star?Expr::Mul:op==TK::Slash?Expr::Div:Expr::Mod));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);}return x;}
    E sum(){E x=product();while(cur().k==TK::Plus||cur().k==TK::Minus){TK op=t[p++].k;E y=product();E z(new Expr(op==TK::Plus?Expr::Add:Expr::Sub));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);}return x;}
    // `<<` / `>>` sit between additive and relational, as in C: `a + b << c`
    // is `(a + b) << c`, and `a << b < c` is `(a << b) < c`.
    E shift(){E x=sum();while(cur().k==TK::Shl||cur().k==TK::Shr){TK op=t[p++].k;E y=sum();E z(new Expr(op==TK::Shl?Expr::Shl:Expr::Shr));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);}return x;}
    bool isRelationalOp(TK op)const{return op==TK::Lt||op==TK::Le||op==TK::Gt||op==TK::Ge;}
    bool isEqualityOp(TK op)const{return op==TK::EqEq||op==TK::Ne;}
    // Relational and equality are two levels (`<` binds tighter than `==`, so
    // `a < b == c` is `(a < b) == c`), and the v0.22.51-dev rule is kept: two
    // comparison operators from the *same* level in a row are rejected rather
    // than silently re-associated. Use && / || to combine.
    //
    // v0.23.27-dev: "same level" is the whole point. Until this release the
    // check asked whether *any* comparison operator followed, so `a < b == c`
    // was rejected even though the comment right above it promised `(a < b)
    // == c` and C agrees. A chain within a level (`a < b < c`, `a == b == c`)
    // is still refused — that is the rule the comment described; `a < b == c`
    // is a level crossing, not a chain.
    E relational(){
        E x=shift();TK op=cur().k;
        if(isRelationalOp(op)){
            ++p;E y=shift();
            Expr::Kind k=op==TK::Lt?Expr::Lt:op==TK::Le?Expr::Le:op==TK::Gt?Expr::Gt:Expr::Ge;
            E z(new Expr(k));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);
            if(isRelationalOp(cur().k))throw Error("chained comparisons are not supported at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
        }
        return x;
    }
    E equality(){
        E x=relational();TK op=cur().k;
        if(isEqualityOp(op)){
            ++p;E y=relational();
            E z(new Expr(op==TK::EqEq?Expr::Eq:Expr::Ne));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);
            if(isEqualityOp(cur().k))throw Error("chained comparisons are not supported at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
        }
        return x;
    }
    // `&` | `^` | `|` — three levels, all below equality, as in C. `&` is the
    // same token as address-of; that is unambiguous because unary() consumes
    // a leading `&` as a prefix and this level only ever sees one in operator
    // position, i.e. after a complete left operand.
    E bitand_(){E x=equality();while(cur().k==TK::Amp){++p;E y=equality();E z(new Expr(Expr::BitAnd));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);}return x;}
    E bitxor_(){E x=bitand_();while(cur().k==TK::BitXor){++p;E y=bitand_();E z(new Expr(Expr::BitXor));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);}return x;}
    E bitor_(){E x=bitxor_();while(cur().k==TK::BitOr){++p;E y=bitxor_();E z(new Expr(Expr::BitOr));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);}return x;}
    // v0.23.27-dev: `&&` binds tighter than `||`, as in C. Until this release
    // both were one left-associative level, so `a || b && c` read as
    // `(a || b) && c` — a different answer, and a silent one. Two levels now:
    // logicalAnd() collects `&&`, logical() collects `||` over it.
    //
    // Both still short-circuit; this is a matter of which tree is built, and
    // no shipped example mixes the two, so nothing changes bytes.
    E logicalAnd(){
        E x=bitor_();
        while(cur().k==TK::And){
            ++p;E y=bitor_();
            E z(new Expr(Expr::And));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);
        }
        return x;
    }
    E logical(){
        E x=logicalAnd();
        while(cur().k==TK::Or){
            ++p;E y=logicalAnd();
            E z(new Expr(Expr::Or));z->a=std::move(x);z->b=std::move(y);z->line=z->a->line;z->col=z->a->col;x=std::move(z);
        }
        return x;
    }
    // `c ? a : b` — the last level, so a conditional can be the whole right
    // hand side of another conditional (`c ? a : d ? b : e` nests right, as in
    // C). Both arms are parsed at full expr() precedence.
    E expr(){
        DepthGuard depthGuard(exprDepth,g_maxParseDepth,"expression");
        E x=logical();
        if(cur().k==TK::Question){
            const Token& q=t[p++];
            E a=expr();need(TK::Colon,"expected ':' in conditional expression");E b=expr();
            E z(new Expr(Expr::Cond));z->a=std::move(x);z->b=std::move(a);
            z->args.push_back(std::move(b));
            z->line=q.line;z->col=q.col;
            return z;
        }
        return x;
    }
    std::vector<Stmt> block(){need(TK::LBrace,"expected '{'");std::vector<Stmt> v;while(cur().k!=TK::RBrace&&cur().k!=TK::End)v.push_back(statement());need(TK::RBrace,"expected '}'");return v;}
    // Assignment-form statements, shared by statement() and the for-loop
    // initializer/step slots (a for clause accepts the same forms minus let,
    // and the initializer additionally accepts a let declaration).
    // ---------------------------------------------------------------------
    // v0.23.17-dev (round 1): compound assignment and ++ / --
    //
    // `x OP= e` is desugared to `x = x OP e` here in the parser, so no
    // code-generation path changes and every existing output stays byte for
    // byte what it was. Desugaring is observable in exactly one case: a target
    // whose *address* comes from an expression, where `a[f()] += 1` would call
    // f twice and C would not. Aster has no other source of side effects in an
    // expression — there is no assignment expression, and ++ / -- are
    // statements — so rejecting a call inside the address sub-expression is
    // precisely what makes the desugaring unobservable, and it is rejected
    // rather than silently done wrong.
    // ---------------------------------------------------------------------
    static bool compoundAssignOp(TK t,Expr::Kind& out){
        switch(t){
            case TK::PlusEq:    out=Expr::Add;    return true;
            case TK::MinusEq:   out=Expr::Sub;    return true;
            case TK::StarEq:    out=Expr::Mul;    return true;
            case TK::SlashEq:   out=Expr::Div;    return true;
            case TK::PercentEq: out=Expr::Mod;    return true;
            case TK::ShlEq:     out=Expr::Shl;    return true;
            case TK::ShrEq:     out=Expr::Shr;    return true;
            case TK::AndEq:     out=Expr::BitAnd; return true;
            case TK::OrEq:      out=Expr::BitOr;  return true;
            case TK::XorEq:     out=Expr::BitXor; return true;
            default: return false;
        }
    }
    bool isCompoundAssign(TK t)const{Expr::Kind dummy=Expr::Add;return compoundAssignOp(t,dummy);}
    static bool containsCall(const Expr& e){
        if(e.k==Expr::Call)return true;
        if(e.a&&containsCall(*e.a))return true;
        if(e.b&&containsCall(*e.b))return true;
        for(const auto& x:e.args)if(containsCall(*x))return true;
        return false;
    }
    // v0.23.39-dev: does the statement starting here discard a call? The two
    // shapes that reach the top of an expression as a Call or a FieldCall are a
    // direct call `foo(` and a field call `h.x.y(`; everything else (a bare
    // variable, an assignment target, a plain field read) returns false so the
    // dispatch below keeps its existing reading. The peek reaches past the dot
    // chain to the `(` so `h.onClick(41)` is told from `h.field = v` — the
    // former is a discarded call, the latter a field store — without consuming
    // a single token (the assignment forms below re-parse from the same spot).
    bool isCallStatement() const {
        if(cur().k!=TK::Ident) return false;
        size_t q=p+1;
        if(t[q].k==TK::LParen) return true;          // foo(...)
        if(t[q].k==TK::Dot){                          // h.x.y(...)
            q++;
            while(t[q].k==TK::Ident){
                q++;
                if(t[q].k==TK::LParen) return true;
                if(t[q].k==TK::Dot){ q++; continue; }
                break;
            }
        }
        return false;
    }
    // A fresh copy of a target expression, so the statement's target and the
    // value it is combined with can each own their own tree.
    static E cloneExpr(const Expr& e){
        E z(new Expr(e.k));z->n=e.n;z->name=e.name;z->line=e.line;z->col=e.col;
        if(e.a)z->a=cloneExpr(*e.a);
        if(e.b)z->b=cloneExpr(*e.b);
        for(const auto& x:e.args)z->args.push_back(cloneExpr(*x));
        return z;
    }
    // Consume '=' or a compound-assignment token. Returns true for a plain '=';
    // for a compound token it returns false with `op` set to the binary
    // operator the token stands for. Anything else is `what`.
    bool assignOp(Expr::Kind& op,const char* what,unsigned line,unsigned col){
        if(eat(TK::Eq))return true;
        if(compoundAssignOp(cur().k,op)){++p;return false;}
        throw Error(loc(line,col,what));
    }
    // `target OP rhs`, with the double-evaluation guard described above.
    E compoundValue(Expr::Kind op,const Expr& target,unsigned line,unsigned col){
        if(containsCall(target))
            throw Error(loc(line,col,"compound assignment would evaluate this target's address twice; write the assignment out in full instead"));
        E rhs=expr();
        E z(new Expr(op));z->a=cloneExpr(target);z->b=std::move(rhs);z->line=line;z->col=col;
        return z;
    }
    // ++i; --i; i++; i--; — a statement, not an expression. The value of an
    // increment is discarded in a statement either way, so prefix and postfix
    // are the same store, and keeping ++ out of expression position is what
    // lets an expression stay free of side effects (see the note above).
    bool isIncDec(TK t)const{return t==TK::PlusPlus||t==TK::MinusMinus;}
    // The store both spellings share: `name = name +/- 1`.
    static Stmt incDecStore(const Token& opTok,const Token& idTok){
        const bool up=opTok.k==TK::PlusPlus;
        Stmt s(Stmt::Assign);
        E rd(new Expr(Expr::Var));rd->name=idTok.s;rd->line=idTok.line;rd->col=idTok.col;
        E z(new Expr(up?Expr::Add:Expr::Sub));z->a=std::move(rd);
        E one(new Expr(Expr::Num,uint64_t(1)));one->line=opTok.line;one->col=opTok.col;z->b=std::move(one);
        z->line=opTok.line;z->col=opTok.col;
        s.name=idTok.s;s.line=opTok.line;s.col=opTok.col;s.expr=std::move(z);
        return s;
    }
    // prefix: ++name ; --name
    Stmt incDecForm(){
        const Token& tok=t[p++];
        if(cur().k!=TK::Ident)throw Error(loc(tok.line,tok.col,"'++' and '--' apply to a variable, and only as a statement"));
        const Token& id=t[p++];
        return incDecStore(tok,id);
    }
    // postfix: name++ ; name--  — same store as the prefix spelling.
    Stmt postIncDecForm(){
        const Token& id=t[p++];const Token& tok=t[p++];
        return incDecStore(tok,id);
    }
    Stmt incDecStatement(){Stmt s=incDecForm();need(TK::Semi,"expected ';' after increment");return s;}
    Stmt postIncDecStatement(){Stmt s=postIncDecForm();need(TK::Semi,"expected ';' after increment");return s;}
    Stmt derefAssignStatement(){
        // '*' then a postfix chain, so `*p.f = v` is a field store through the
        // dereferenced pointer rather than a parse error at the '.'.
        ++p;E ptr=unary();   // v0.23.27-dev: `*p.f = v` is `*(p.f) = v`, the same reading as in an expression
        Stmt s(ptr->k==Expr::Field?Stmt::FieldAssign:Stmt::DerefAssign);s.line=ptr->line;s.col=ptr->col;
        Expr::Kind op;
        if(assignOp(op,"expected '=' after dereference target",ptr->line,ptr->col))s.expr=expr();
        else s.expr=compoundValue(op,*ptr,s.line,s.col);
        s.idx=std::move(ptr);need(TK::Semi,"expected ';'");return s;}
    // p.f = v , p.f.g = v : a store through a struct lvalue or a ptr<S>.
    Stmt fieldAssignStatement(){
        E target=postfix();
        Stmt s(Stmt::FieldAssign);s.line=target->line;s.col=target->col;
        Expr::Kind op;
        if(assignOp(op,"expected '=' after field target",s.line,s.col))s.expr=expr();
        else s.expr=compoundValue(op,*target,s.line,s.col);
        s.idx=std::move(target);need(TK::Semi,"expected ';'");return s;}
    // v0.23.31-dev: the `[N]` suffix of an array declaration, one pair per
    // dimension — `T[N]`, `T[N][M]`, `T[N][M][K]`. The lengths come back
    // outermost first, so `dims[0]` is the length the first subscript indexes
    // and `dims.back()` the last; an empty vector means no bracket was there.
    //
    // Each length is bounded where it is read, and the caller bounds the
    // *total* element count against its own limit — a local array and a global
    // one have never shared one, and `T[1000][1000]` must not become a legal
    // local just because each dimension on its own is small.
    //
    // The three diagnostics are exactly the ones the single-dimension
    // spellings have always produced: this function is what reads them now, so
    // a suite that pins the message still pins it.
    std::vector<uint32_t> arrayDimList(const std::string& what,uint32_t limit,const std::string& subject){
        std::vector<uint32_t> dims;
        while(cur().k==TK::LBracket){
            ++p;                                                    // the '['
            const Token& n=need(TK::Number,("expected "+what).c_str());
            unsigned long long cnt=unsignedLiteral(n,what.c_str());
            if(cnt==0||cnt>limit)
                throw Error(loc(n.line,n.col,what+" must be between 1 and "+std::to_string(limit)+": "+subject));
            need(TK::RBracket,("expected ']' after "+what).c_str());
            dims.push_back((uint32_t)cnt);
            // Codegen's subscript chain is fixed at eight levels; refuse a
            // ninth here, where the source location is, instead of failing
            // later with an internal compiler error.
            if(dims.size()>8)
                throw Error(loc(n.line,n.col,"arrays support at most 8 dimensions: "+subject));
        }
        return dims;
    }
    // The total element count of a dimension list, and the guard that keeps a
    // multi-dimensional declaration inside the same total-element limit the
    // one-dimensional spelling has always had.
    uint32_t dimsTotal(std::vector<uint32_t>& dims,uint32_t limit,const std::string& what,
                       const std::string& subject,unsigned line,unsigned col){
        if(dims.empty())return 1;
        uint64_t total=1;
        for(uint32_t d:dims){
            // Check before multiplying: a wrapped product could otherwise slip
            // under the limit (4 dims of 1000 already overflow uint32, 8
            // overflow uint64), which is how a huge declaration became small.
            if(total>(uint64_t)limit/d)total=(uint64_t)limit+1;
            else total*=d;
            if(total>limit)break;
        }
        if(total>limit)
            throw Error(loc(line,col,what+" must be between 1 and "+std::to_string(limit)+": "+subject));
        return (uint32_t)total;
    }
    // v0.23.31-dev: the subscripts of an indexed assignment target —
    // `a[i]`, `a[i][j]`, `a[i][j][k]`. One subscript comes back as itself, so
    // the one-dimensional path is unchanged in every respect. Two or more come
    // back as the outermost `Index` of a chain whose innermost node is the
    // named array, which is exactly the shape `postfix()` builds for the same
    // expression — so an assignment and a read of `a[i][j]` reach the same
    // address computation, and there is no second spelling of it to disagree.
    // The count rides along in `subs`, because a chain and a bare subscript
    // cannot be told apart by looking at the expression alone (`a[b[0][1]]`
    // writes one subscript that happens to be a chain), and Sema needs the
    // difference to tell a row store from an element store.
    E indexSubscripts(const std::string& name,unsigned line,unsigned col,unsigned& subs){
        subs=1;
        need(TK::LBracket,"expected '['");
        E first=expr();need(TK::RBracket,"expected ']' after array index");
        if(cur().k!=TK::LBracket)return first;
        E target(new Expr(Expr::Index));target->name=name;target->line=line;target->col=col;target->a=std::move(first);
        while(cur().k==TK::LBracket){
            ++p;E j=expr();need(TK::RBracket,"expected ']' after array index");
            E z(new Expr(Expr::Index));z->a=std::move(target);z->b=std::move(j);z->name="";
            z->line=line;z->col=col;target=std::move(z);
            ++subs;
        }
        return target;
    }
    // v0.23.67-dev: `isConst` is the one difference between `let x : T = e;`
    // and `const x : T = e;`, and it is the parser's to record — Sema reads it
    // back off the statement. A const is required to have an initializer,
    // which is the only branch below it closes.
    Stmt letStatement(bool isConst=false){
        const Token& id=need(TK::Ident,"expected variable name");need(TK::Colon,"expected ':'");
        const Ty ty=needType(kTypeExpected);
        Stmt s(Stmt::Let);s.name=id.s;s.line=id.line;s.col=id.col;s.ty=ty;s.isPtr=(ty==Ty::Ptr);s.isBool=(ty==Ty::Bool);s.isConst=isConst;
        // v0.23.37-dev: a fn-pointer let keeps its signature beside the ptr
        // storage type, for Sema/codegen to read at the call site.
        if(pendingFuncType){s.funcSig=pendingFuncSig;s.isFunc=true;s.returnFuncSig=pendingReturnFuncSig;s.returnIsFunc=pendingReturnFuncType;pendingFuncType=false;pendingFuncSig=FuncSig();pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();}
        // v0.23.28-dev: a local array extension, open to every element type.
        // It used to be gated on the type being an integer one, so `bool[4]`,
        // `Point[4]` and a local `ptr[4]` were not declarations Aster could
        // parse — and a ptr one was refused with a message of its own. The
        // element type is the type written before the `[`, and every later
        // read, write and address computation reads it back from there.
        // v0.23.31-dev: one `[N]` per dimension. `count` is the total
        // element count, which is what the frame reservation and the
        // broadcast initializer want; `dims` is what a subscript's bounds
        // check and the outer stride want. The bracket is consumed by
        // arrayDimList itself — the same shape every declaration site uses,
        // so one function owns the whole spelling.
        if(cur().k==TK::LBracket){
            // v0.23.84-dev (limits batch 2): the cap is byte-derived, not a
            // fixed element count — one array may use at most
            // kMaxHighArrayBytes of frame, so the element count follows the
            // element's width (6142 for i32, 3071 for i64, 24568 for u8).
            // The frame budget shared by every array in the function is
            // enforced again in codegen, where the other arrays are known.
            const uint32_t localLimit=localArrayElemLimit(ty);
            s.dims=arrayDimList("local array length",localLimit,id.s);
            if(!s.dims.empty()){s.isArray=true;s.count=dimsTotal(s.dims,localLimit,"local array length",id.s,id.line,id.col);}
        }
        if(!s.isArray&&cur().k==TK::At)throw Error(loc(id.line,id.col,"local alignment is not supported: "+id.s));
        // v0.23.29-dev: a struct local may be declared without an initializer —
        // its frame slots are zero-filled — which is what lets a struct that
        // contains an array field be a local: an array field cannot be set by a
        // struct literal, so for such a struct the literal form is unavailable
        // and zero-fill plus runtime element writes is the only shape.
        // v0.23.67-dev: not for a const. A binding that cannot be written and
        // was never given a value has no value at all.
        if(tyIsStruct(ty)&&!s.isArray&&cur().k!=TK::Eq){
            if(isConst)throw Error(loc(id.line,id.col,"a const must have an initializer: "+id.s));
            s.expr=nullptr;need(TK::Semi,"expected ';'");return s;}
        need(TK::Eq,"expected '='");s.expr=expr();need(TK::Semi,"expected ';'");return s;
    }
    Stmt indexAssignStatement(){
        const Token& id=t[p++];
        Stmt s(Stmt::IndexAssign);s.name=id.s;s.line=id.line;s.col=id.col;
        E idx=indexSubscripts(id.s,id.line,id.col,s.subs);
        Expr::Kind op;
        if(assignOp(op,"expected '=' in array element assignment",id.line,id.col))s.expr=expr();
        else{
            // A compound store reads the element back through the same
            // subscript, so the subscript has to be side-effect free.
            if(containsCall(*idx))
                throw Error(loc(id.line,id.col,"compound assignment would evaluate the subscript twice; write the assignment out in full instead"));
            // The read-back is the same target the store writes: one subscript
            // rebuilds the named-array Index, several clone the whole chain.
            E rd;
            if(idx->k==Expr::Index&&idx->name.empty())rd=cloneExpr(*idx);
            else { E n(new Expr(Expr::Index));n->name=id.s;n->line=id.line;n->col=id.col;n->a=cloneExpr(*idx);rd=std::move(n); }
            E rhs=expr();E z(new Expr(op));z->a=std::move(rd);z->b=std::move(rhs);z->line=id.line;z->col=id.col;
            s.expr=std::move(z);
        }
        s.idx=std::move(idx);need(TK::Semi,"expected ';'");return s;}
    Stmt assignStatement(){
        const Token& id=t[p++];
        Stmt s(Stmt::Assign);s.name=id.s;s.line=id.line;s.col=id.col;
        Expr::Kind op;
        if(assignOp(op,"expected '=' after variable name",id.line,id.col))s.expr=expr();
        else{
            // A plain variable has no address computation to repeat, so a
            // compound assignment to one is always exactly `x = x OP e`.
            E rd(new Expr(Expr::Var));rd->name=id.s;rd->line=id.line;rd->col=id.col;
            E rhs=expr();E z(new Expr(op));z->a=std::move(rd);z->b=std::move(rhs);z->line=id.line;z->col=id.col;
            s.expr=std::move(z);
        }
        need(TK::Semi,"expected ';'");return s;}
    // The token after the current one, or End at the end of the stream (for-loop
    // clauses sit outside block()'s RBrace/End guard, so lookahead must be safe).
    TK after()const{return p+1<t.size()?t[p+1].k:TK::End;}
    // A for initializer/step slot. The initializer accepts a let declaration
    // (and every assignment form); the step accepts assignment forms only.
    // Assignment clauses consume their trailing ';' only in the initializer —
    // in C's for header the step is followed by ')', not ';'. Returns false
    // when the slot is empty.
    bool forClause(std::vector<Stmt>& out,bool allowLet,bool wantSemi){
        if(cur().k==TK::Semi||cur().k==TK::RParen)return false;
        if(cur().k==TK::Let){
            if(!allowLet)throw Error("for step cannot declare a variable at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
            ++p; // consume 'let' before delegating
            out.push_back(letStatement());return true; // let carries its own ';'
        }
        // v0.23.17-dev: a for step may be `i += 2` or `i++` as well as `i = …`.
        if(cur().k==TK::PlusPlus||cur().k==TK::MinusMinus){
            Stmt s=incDecForm();if(wantSemi)need(TK::Semi,"expected ';'");
            out.push_back(std::move(s));return true;
        }
        if(cur().k==TK::Ident&&isIncDec(after())){
            Stmt s=postIncDecForm();if(wantSemi)need(TK::Semi,"expected ';'");
            out.push_back(std::move(s));return true;
        }
        Stmt s(cur().k==TK::Star?Stmt::DerefAssign:(cur().k==TK::Ident&&after()==TK::LBracket)?Stmt::IndexAssign:Stmt::Assign);
        if(s.k==Stmt::DerefAssign){++p;E ptr=unary();Expr::Kind op;   // v0.23.27-dev: as above
            if(assignOp(op,"expected '=' after dereference target",ptr->line,ptr->col))s.expr=expr();
            else s.expr=compoundValue(op,*ptr,ptr->line,ptr->col);
            s.idx=std::move(ptr);}
        else if(s.k==Stmt::IndexAssign){const Token& id=t[p++];E idx=indexSubscripts(id.s,id.line,id.col,s.subs);
            Expr::Kind op;
            if(assignOp(op,"expected '=' in array element assignment",id.line,id.col))s.expr=expr();
            else{
                if(containsCall(*idx))
                    throw Error(loc(id.line,id.col,"compound assignment would evaluate the subscript twice; write the assignment out in full instead"));
                E rd;
                if(idx->k==Expr::Index&&idx->name.empty())rd=cloneExpr(*idx);
                else { E n(new Expr(Expr::Index));n->name=id.s;n->line=id.line;n->col=id.col;n->a=cloneExpr(*idx);rd=std::move(n); }
                E rhs=expr();E z(new Expr(op));z->a=std::move(rd);z->b=std::move(rhs);z->line=id.line;z->col=id.col;
                s.expr=std::move(z);
            }
            s.name=id.s;s.idx=std::move(idx);}
        else if(cur().k==TK::Ident&&(after()==TK::Eq||isCompoundAssign(after()))){const Token& id=t[p++];
            Expr::Kind op;
            if(assignOp(op,"expected '=' after variable name",id.line,id.col))s.expr=expr();
            else{
                E rd(new Expr(Expr::Var));rd->name=id.s;rd->line=id.line;rd->col=id.col;
                E rhs=expr();E z(new Expr(op));z->a=std::move(rd);z->b=std::move(rhs);z->line=id.line;z->col=id.col;
                s.expr=std::move(z);
            }
            s.name=id.s;}
        else throw Error(allowLet?"expected 'let', assignment, or ';' in for initializer at "+std::to_string(cur().line)+":"+std::to_string(cur().col)
                           :"expected assignment or ')' in for step at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
        if(wantSemi)need(TK::Semi,"expected ';'");
        out.push_back(std::move(s));return true;
    }
    // An `if` statement. `else if (c) { }` is sugar for `else { if (c) { } }`:
    // after the optional `else`, if the next token is `if` we parse another
    // if statement and wrap it in the else branch, so a chain desugars to the
    // same nested-block shape the explicit `else { if … }` form already uses.
    // v0.23.22-dev: `else` is now optional. It used to be mandatory, which
    // forced `} else { }` filler blocks into real code (the icon demo carries
    // one) and made the plain `if (c) { … }` without a fallback — the most
    // common shape in C — a compile error. An absent else leaves elseBody
    // empty: codegen's `block({})` emits nothing, and sema's
    // `definitelyReturns` already demands both branches, so a then-branch
    // return no longer proves the function returns. No codegen path changes,
    // which is what keeps every existing output byte-identical.
    Stmt ifStatement(){
        // v0.23.80-dev: an `else if` chain recursed here directly, bypassing
        // statement()'s DepthGuard, and segfaulted the compiler (exit 139)
        // on a long chain. Guard the chain itself; a single `if` costs one
        // level, nested `if`s in blocks are counted by statement() as well.
        DepthGuard depthGuard(ifDepth,g_maxParseDepth,"if statement");
        Stmt s(Stmt::If);need(TK::LParen,"expected '(' after if");s.expr=expr();s.line=s.expr->line;s.col=s.expr->col;need(TK::RParen,"expected ')' after condition");s.thenBody=block();
        if(eat(TK::Else)){
            if(eat(TK::If)){std::vector<Stmt> eb;eb.push_back(ifStatement());s.elseBody=std::move(eb);}
            else s.elseBody=block();
        }
        return s;
    }
    // `a[i].f` at the head of a statement: an identifier, a bracketed
    // subscript, and a '.' after the closing bracket. Only the token *after*
    // the subscript distinguishes it from `a[i] = v`, so the brackets are
    // matched here — the subscript is an arbitrary expression and may itself
    // contain one.
    bool indexedThenField() const {
        if(cur().k!=TK::Ident||t[p+1].k!=TK::LBracket)return false;
        size_t i=p+1;int depth=0;
        for(;i<t.size();++i){
            const TK k=t[i].k;
            if(k==TK::End)return false;
            if(k==TK::LBracket)++depth;
            else if(k==TK::RBracket&&--depth==0){++i;break;}
        }
        return depth==0&&i<t.size()&&t[i].k==TK::Dot;
    }
    // v0.23.49-dev: while and for moved out of statement() so the label form
    // (`outer: while ...`) can share one parse. The label itself is consumed
    // by the caller; these see the keyword and everything after it.
    Stmt whileStatement(){
        Stmt s(Stmt::While);need(TK::LParen,"expected '(' after while");s.expr=expr();s.line=s.expr->line;s.col=s.expr->col;need(TK::RParen,"expected ')' after condition");s.thenBody=block();return s;
    }
    // v0.23.77-dev: `do body while (cond);` — the body runs once, then the
    // condition decides whether it runs again. The trailing `;` is required,
    // as in C, because the statement ends with the condition.
    Stmt doWhileStatement(){
        Stmt s(Stmt::DoWhile);
        s.thenBody=block();
        need(TK::While,"expected 'while' after a do body");
        need(TK::LParen,"expected '(' after while");
        s.expr=expr();s.line=s.expr->line;s.col=s.expr->col;
        need(TK::RParen,"expected ')' after condition");
        need(TK::Semi,"expected ';' after do-while condition");
        return s;
    }
    Stmt forStatement(){
        // for (init; cond; step) body  ==  { init; while (cond) { body; step; } }
        // with continue landing on the step (standard for semantics). The
        // three clauses are kept as statements so codegen can place the
        // step between the body and the back-edge without an extra scope.
        Stmt s(Stmt::For);
        need(TK::LParen,"expected '(' after for");
        if(!forClause(s.forInit,true,true))need(TK::Semi,"expected ';' after for initializer");
        if(cur().k==TK::Semi)throw Error("for condition cannot be empty at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
        s.expr=expr();s.line=s.expr->line;s.col=s.expr->col;
        need(TK::Semi,"expected ';' after for condition");
        forClause(s.forStep,false,false);
        need(TK::RParen,"expected ')' after for step");
        s.thenBody=block();
        return s;
    }
    // A case or default body runs from its ':' to the next case, the next
    // default, or the switch's closing brace. There are no braces to match,
    // so the boundary is a lookahead over the keywords that can only be a
    // body's end; End stops the loop so a missing '}' surfaces as the
    // switchStatement's own diagnostic rather than spinning here.
    std::vector<Stmt> caseBody(){
        std::vector<Stmt> v;
        while(cur().k!=TK::Case&&cur().k!=TK::Default&&cur().k!=TK::RBrace&&cur().k!=TK::End)
            v.push_back(statement());
        return v;
    }
    Stmt switchStatement(){
        Stmt s(Stmt::Switch);
        need(TK::LParen,"expected '(' after switch");
        s.expr=expr();s.line=s.expr->line;s.col=s.expr->col;
        need(TK::RParen,"expected ')' after switch subject");
        need(TK::LBrace,"expected '{' after switch subject");
        // Cases and the default may come in any order and the default may sit
        // anywhere; a second default is the one repetition refused.
        while(cur().k==TK::Case||cur().k==TK::Default){
            if(eat(TK::Default)){
                if(s.hasDefault)throw Error(loc(cur().line,cur().col,"a second default case"));
                s.hasDefault=true;
                need(TK::Colon,"expected ':' after default");
                s.elseBody=caseBody();
            } else {
                ++p;
                s.caseExprs.push_back(expr());
                need(TK::Colon,"expected ':' after case value");
                s.caseBodies.push_back(caseBody());
            }
        }
        need(TK::RBrace,"expected '}' to close switch");
        return s;
    }
    Stmt statement(){
        DepthGuard depthGuard(stmtDepth,g_maxParseDepth,"statement");
        // v0.23.77-dev: `static let n: T = e;` — a function-local binding with
        // file-scope storage. `static` is a context keyword (like `tls`), so the
        // reserved-word count does not move. The declaration itself is parsed by
        // the *global* path: the name token is rewritten to a unique mangled
        // symbol first, so every check a global gets — duplicate name,
        // initializer fitting, array length, the f64 and struct rules — runs
        // against the symbol that will really hold the bytes.
        if(cur().k==TK::Ident&&identIs(cur().s,"static")&&p+1<t.size()&&t[p+1].k==TK::Let){
            ++p;                                   // the context keyword
            need(TK::Let,"expected let after static");
            // `need` consumed `let`, so the name is the current token.
            if(cur().k!=TK::Ident)
                throw Error(loc(cur().line,cur().col,"expected a name after 'static let'"));
            const std::string local=cur().s;
            const std::string mangled="__aster_static_"+std::to_string(staticSeq++)+"_"+local;
            t[p].s=mangled;                        // the global declaration reads this
            const size_t before=globals.size();
            globalDeclaration(false,false,false);
            if(globals.size()==before)
                throw Error(loc(cur().line,cur().col,"static declaration defined no storage: "+local));
            pendingStatics.push_back({local,mangled});
            return Stmt(Stmt::Nop);
        }
        if(cur().k==TK::Star)return derefAssignStatement();
        if(eat(TK::Let))return letStatement();
        // v0.23.67-dev: `const x : T = e;` in a function body — the same
        // declaration `let` parses, with every later store to `x` refused.
        if(eat(TK::Const))return letStatement(true);
        if(eat(TK::Return)){
            // v0.23.68-dev: a void function may say `return;` with no value.
            // A non-void function must still return a value; that is enforced
            // by Sema (a bare `return;` in a value-returning function is a
            // type error), not here, so either shape parses.
            Stmt s(Stmt::Return);
            if(cur().k!=TK::Semi){s.expr=expr();s.line=s.expr->line;s.col=s.expr->col;}
            need(TK::Semi,"expected ';'");
            return s;
        }
        if(eat(TK::If))return ifStatement();
        // v0.23.49-dev: `name:` labels the loop that follows. Only while and
        // for may carry one — the two statements break and continue can name —
        // and the label is declared before the keyword it belongs to. Nothing
        // else in a statement position begins with an identifier followed by
        // a colon, so the lookahead cannot steal a different form.
        if(cur().k==TK::Ident&&t[p+1].k==TK::Colon){
            const Token& lt=cur();
            if(!(t[p+2].k==TK::While||t[p+2].k==TK::For||t[p+2].k==TK::Do))
                throw Error(loc(lt.line,lt.col,"only a while, for or do loop may be labeled: "+cur().s));
            std::string lab=cur().s;
            p+=2;                                  // skip the label and its ':'; cur() is now the loop keyword
            if(cur().k==TK::While){++p;Stmt s=whileStatement();s.label=lab;return s;}
            if(cur().k==TK::Do){++p;Stmt s=doWhileStatement();s.label=lab;return s;}
            ++p;Stmt s=forStatement();s.label=lab;return s;
        }
        // v0.23.17-dev: `i++;` / `++i;` / `i--;` / `--i;` as statements. The
        // value is discarded either way, so prefix and postfix are the same
        // store — and keeping ++ out of expression position is what lets an
        // Aster expression stay free of side effects (see compoundValue above).
        if(cur().k==TK::PlusPlus||cur().k==TK::MinusMinus)return incDecStatement();
        if(eat(TK::While))return whileStatement();
        if(eat(TK::Do))return doWhileStatement();   // v0.23.77-dev
        if(eat(TK::For))return forStatement();
        // v0.23.49-dev: switch joins the control-flow group. The bodies are
        // collected by caseBody() above — no braces of their own.
        if(eat(TK::Switch))return switchStatement();
        if(cur().k==TK::Break){const Token& bt=cur();++p;Stmt s(Stmt::Break);s.line=bt.line;s.col=bt.col;if(cur().k==TK::Ident){s.label=cur().s;++p;}need(TK::Semi,"expected ';' after break");return s;}
        if(cur().k==TK::Continue){const Token& ct=cur();++p;Stmt s(Stmt::Continue);s.line=ct.line;s.col=ct.col;if(cur().k==TK::Ident){s.label=cur().s;++p;}need(TK::Semi,"expected ';' after continue");return s;}
        // v0.23.39-dev: a bare call whose result is discarded — `foo();` and
        // `h.onClick(41);` — for fire-and-forget callbacks (an event loop that
        // only wants the side effect, never the return value). Only an
        // expression whose outermost node is a Call or a FieldCall qualifies;
        // `x;`, `a+b;` and the assignment forms below keep their readings, so
        // the language gains no meaningless expression statement. isCallStatement()
        // peeks far enough to tell `h.onClick(41)` (a field call) from
        // `h.field = v` (a field store) without consuming tokens, so it runs
        // before the field-assign dispatch catches the `h.` spelling.
        if(isCallStatement()){
            const Token& lead=cur();
            E e=expr();
            need(TK::Semi,"expected ';' after call statement");
            Stmt s(Stmt::Expr);s.expr=std::move(e);s.line=lead.line;s.col=lead.col;
            return s;
        }
        // v0.23.17-dev: `x OP= e` is an assignment form too, so the dispatch
        // cannot key on a literal '=' the way it used to.
        // v0.23.28-dev: `a[i].f = v` — a field store through an array element,
        // which a struct array is the first thing to need. The dispatch has to
        // look past the subscript to tell it from `a[i] = v`, so the brackets
        // are matched (they nest: `a[b[i]].f`) and the token after the last
        // `]` decides. The target itself is an ordinary postfix chain.
        if(indexedThenField())return fieldAssignStatement();
        if(cur().k==TK::Ident&&t[p+1].k==TK::Dot)return fieldAssignStatement();
        if(cur().k==TK::Ident&&t[p+1].k==TK::LBracket)return indexAssignStatement();
        // v0.23.17-dev: the postfix spelling sits after the variable name, so
        // it needs its own dispatch entry next to the prefix one above.
        if(cur().k==TK::Ident&&isIncDec(after()))return postIncDecStatement();
        if(cur().k==TK::Ident&&(t[p+1].k==TK::Eq||isCompoundAssign(t[p+1].k)))return assignStatement();
        throw Error("expected let, assignment, return, if, while, for, break, continue, or switch at "+std::to_string(cur().line)+":"+std::to_string(cur().col));
    }
    // v0.23.74-dev (F-03): `u64Target` says the slot being initialised is a
    // u64. A u64 keeps every bit pattern (see initializerFits), and the same
    // expression evaluated at run time wraps in 64 bits — but this folder
    // applied i64 *signed* overflow checks, so
    // `let g: u64 = 9223372036854775807 + 1;` was refused while the bare
    // literal 9223372036854775808 and the runtime `a + b` both compiled. With
    // u64Target the arithmetic folds on uint64_t and wraps, exactly as the
    // emitted ADD/SUB/MUL do. Every other slot keeps its historical i64
    // overflow errors (operator-checks.sh and the bootstrap twin pin them), so
    // no previously-compiling program changes a byte.
    // v0.23.77-dev: the float constant folder, the integer one's twin. It
    // answers a double for a fractional literal, a negation, a chain of
    // + - * /, a cast to f64 of a folded integer, and nothing else — a global
    // initializer has no run time in which to compute anything else.
    bool constantFloat(const Expr& e,double& out){
        RecursionGuard depthGuard(constExprDepth,g_maxLoweringDepth,"constant float expression");
        switch(e.k){
            case Expr::Num:
                if(!e.isFloat)return false;
                out=e.fv;return true;
            case Expr::Neg:{
                double a=0;
                if(!constantFloat(*e.a,a))return false;
                out=-a;return true;
            }
            case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div:{
                double a=0,b=0;
                if(!constantFloat(*e.a,a)||!constantFloat(*e.b,b))return false;
                if(e.k==Expr::Add)out=a+b;
                else if(e.k==Expr::Sub)out=a-b;
                else if(e.k==Expr::Mul)out=a*b;
                else out=a/b;
                return true;
            }
            case Expr::Cast:{
                // v0.23.77-dev: the target may be f32 or f64. The value keeps full
                // double precision here; an f32 global narrows once when its bits
                // are taken, which is the same single rounding the code would do.
                if(e.ty!=Ty::F64&&e.ty!=Ty::F32)return false;
                double a=0;
                if(constantFloat(*e.a,a)){out=(e.ty==Ty::F32)?double(float(a)):a;return true;}
                // v0.23.80-dev: a plain integer literal is a non-negative
                // magnitude, so convert it as uint64_t. The old path went
                // through constantInteger()'s int64_t, which wrapped a large
                // u64 (`f64(18446744073709551615ul)` became -1.0 instead of
                // 1.84e19). Signed values are unaffected: they are Neg nodes
                // around a literal, handled by the Neg case above.
                if(e.a->k==Expr::Num&&!e.a->boolLit&&!e.a->isFloat){
                    double d=double((uint64_t)e.a->n);
                    out=(e.ty==Ty::F32)?double(float(d)):d;return true;
                }
                int64_t v=0;
                if(constantInteger(*e.a,v)){out=(e.ty==Ty::F32)?double(float(v)):double(v);return true;}
                return false;
            }
            default: return false;
        }
    }
    int64_t foldConst(const Expr& e,bool u64Target=false){
        RecursionGuard depthGuard(foldDepth,g_maxLoweringDepth,"constant expression");
        switch(e.k){
            case Expr::Num:
                // v0.23.80-dev: a float literal is not an integer constant
                // (constantInteger() already refuses it). Folding it here
                // read e.n, which is 0 for a float, so `let g: i32 = 1.5;`
                // silently stored 0 and `let h: bool = 1.5;` stored false.
                if(e.isFloat)throw Error(loc(e.line,e.col,"global variable initializer must be an integer constant expression"));
                return (int64_t)e.n;
            case Expr::SizeOf: case Expr::Len: return (int64_t)e.n;   // v0.23.35-dev: the type-form folded at parse time
            // v0.23.48-dev: a cast of a constant expression is a constant
            // expression: the operand folds first, then its bits are read back
            // at the target's width and signedness. A non-constant operand
            // fails inside the recursive call with the message below, which is
            // the right answer for a global initializer that is not constant.
            case Expr::Cast: return castConstValue(foldConst(*e.a,u64Target),e.ty);
            case Expr::Neg: {
                const int64_t a=foldConst(*e.a,u64Target);
                if(u64Target)return (int64_t)(0ull-(uint64_t)a);
                if(a==INT64_MIN)throw Error(loc(e.line,e.col,"negation overflows i64 in global variable initializer"));
                return -a;
            }
            case Expr::Add: {
                int64_t a=foldConst(*e.a,u64Target),b=foldConst(*e.b,u64Target),r=0;
                if(u64Target)return (int64_t)((uint64_t)a+(uint64_t)b);
                if(__builtin_add_overflow(a,b,&r))
                    throw Error(loc(e.line,e.col,"addition overflows i64 in global variable initializer"));
                return r;
            }
            case Expr::Sub: {
                int64_t a=foldConst(*e.a,u64Target),b=foldConst(*e.b,u64Target),r=0;
                if(u64Target)return (int64_t)((uint64_t)a-(uint64_t)b);
                if(__builtin_sub_overflow(a,b,&r))
                    throw Error(loc(e.line,e.col,"subtraction overflows i64 in global variable initializer"));
                return r;
            }
            case Expr::Mul: {
                int64_t a=foldConst(*e.a,u64Target),b=foldConst(*e.b,u64Target),r=0;
                if(u64Target)return (int64_t)((uint64_t)a*(uint64_t)b);
                if(__builtin_mul_overflow(a,b,&r))
                    throw Error(loc(e.line,e.col,"multiplication overflows i64 in global variable initializer"));
                return r;
            }
            case Expr::Div: {
                int64_t a=foldConst(*e.a,u64Target),b=foldConst(*e.b,u64Target);
                if(b==0)throw Error(loc(e.line,e.col,"division by zero in global variable initializer"));
                // v0.23.80-dev: the unsigned branch was missing (Add/Sub/Mul
                // have one): `18446744073709551615 / 2` folded to 0 instead
                // of 2^63-1, and the signed INT64_MIN/-1 check misfired on
                // unsigned operands. Unsigned division cannot overflow.
                if(u64Target)return (int64_t)((uint64_t)a/(uint64_t)b);
                if(a==INT64_MIN&&b==-1)
                    throw Error(loc(e.line,e.col,"division overflows i64 in global variable initializer"));
                return a/b;
            }
            // v0.23.17-dev (round 1): the new operators fold too, so
            // `let g: i32 = 1 << 4;` and a `~` mask are constants like any other.
            case Expr::Mod: {
                int64_t a=foldConst(*e.a,u64Target),b=foldConst(*e.b,u64Target);
                if(b==0)throw Error(loc(e.line,e.col,"division by zero in global variable initializer"));
                // v0.23.80-dev: unsigned branch, as for Div above.
                if(u64Target)return (int64_t)((uint64_t)a%(uint64_t)b);
                // INT64_MIN % -1 is the other signed-overflow corner: the
                // mathematical result is 0, but the C++ operation is UB.
                if(a==INT64_MIN&&b==-1)return 0;
                return a%b;
            }
            // A shift count outside [0,63] has no defined meaning, and a left
            // shift whose result leaves i64 has nowhere to put its bits. Both
            // are compile errors here — the same rule constantInteger() applies
            // in every other constant position, so a shift cannot silently mean
            // two different things depending on where it is written. A u64
            // target is the exception: its 64 bits hold the shifted value, so
            // the left shift wraps like the emitted one instead of erroring.
            case Expr::Shl: case Expr::Shr: {
                int64_t a=foldConst(*e.a,u64Target),b=foldConst(*e.b,u64Target);
                if(b<0||b>63)throw Error(loc(e.line,e.col,"shift count "+std::to_string(b)+" is out of range (0..63) in global variable initializer"));
                // v0.23.80-dev: unsigned right shift (logical, not arithmetic):
                // `u64 >> 1` used to sign-extend and return -1.
                if(e.k==Expr::Shr&&u64Target)return (int64_t)((uint64_t)a>>b);
                if(e.k==Expr::Shr)return a>>b;
                if(u64Target)return (int64_t)((uint64_t)a<<b);
                int64_t r=0;
                if(__builtin_mul_overflow(a,static_cast<int64_t>(1)<<b,&r))
                    throw Error(loc(e.line,e.col,"left shift overflows i64 in global variable initializer"));
                return r;
            }
            case Expr::BitAnd: return foldConst(*e.a,u64Target)&foldConst(*e.b,u64Target);
            case Expr::BitOr:  return foldConst(*e.a,u64Target)|foldConst(*e.b,u64Target);
            case Expr::BitXor: return foldConst(*e.a,u64Target)^foldConst(*e.b,u64Target);
            case Expr::BitNot: return ~foldConst(*e.a,u64Target);
            default: throw Error(loc(e.line,e.col,"global variable initializer must be a constant expression"));
        }
    }
    bool isConstExpr(const Expr& e){
        RecursionGuard depthGuard(constExprDepth,g_maxLoweringDepth,"constant expression");
        switch(e.k){
            case Expr::Num: return true;
            case Expr::SizeOf: case Expr::Len: return true;   // v0.23.35-dev: a compile-time constant
            case Expr::Cast: return isConstExpr(*e.a);        // v0.23.48-dev: a cast of a constant is a constant
            case Expr::Neg: return isConstExpr(*e.a);
            case Expr::Add: case Expr::Sub: case Expr::Mul: case Expr::Div:
            case Expr::Mod: case Expr::Shl: case Expr::Shr:
            case Expr::BitAnd: case Expr::BitOr: case Expr::BitXor:
                return isConstExpr(*e.a)&&isConstExpr(*e.b);
            case Expr::BitNot: return isConstExpr(*e.a);
            default: return false;
        }
    }
    // struct Name { field : T, ... }
    //
    // The definition is entered into the table before its fields are read, so
    // a field of this same struct type resolves and is then rejected — a
    // struct cannot contain itself. A field may be another struct, but only
    // one that is already declared, exactly as in C.
    // v0.23.65-dev: moved to namespace scope next to layoutStruct, which needs
    // it — the size limit is enforced while the fields are placed, so the
    // constant has to be visible there and not only here.
    // The bytes a constant aggregate initializer leaves in the object: one
    // constant per field, written at that field's offset in the struct's own
    // layout. A nested aggregate is folded the same way, field by field, into
    // the bytes its own layout owns. A pointer field cannot be given a
    // constant value, so a struct with one is rejected rather than silently
    // zero-filled.
    // P5c: a ptr field of a global struct literal may name a symbol
    // whose address is the field's initial value: a function name, a
    // string literal, &global, or a bare global/array name (its
    // address). The bytes stay zero here and a DataReloc is recorded
    // at baseOffset + field offset; the linker materializes the
    // address (RELATIVE/ABS64 in a .so). Before P5c every ptr field
    // was refused, so no previously accepted program changes meaning.
    // A numeric 0 stays a plain null field with no relocation.
    std::vector<uint8_t> structConstantImage(Ty ty,const Expr& init,const std::string& name,
                                             std::vector<DataReloc>* relocs=nullptr,
                                             uint64_t baseOffset=0){
        const StructDef& sd=structOf(ty.sid);
        if(structHasArrayField(ty.sid))
            throw Error(loc(init.line,init.col,std::string(structKindName(sd))+" '"+sd.name+"' contains an array field and cannot be initialized by a literal; declare it without an initializer or fill its elements at runtime: "+name));
        if(init.k!=Expr::StructLit)
            throw Error(loc(init.line,init.col,"global struct initializer must be a struct literal: "+name));
        const bool isU=sd.isUnion;
        const size_t want=isU?1u:sd.fields.size();
        if(init.args.size()!=want){
            if(isU)
                throw Error(loc(init.line,init.col,"union literal for '"+sd.name+"' has "+std::to_string(init.args.size())+" values but a union takes exactly 1: "+name));
            throw Error(loc(init.line,init.col,"struct literal for '"+sd.name+"' has "+std::to_string(init.args.size())+" values but the struct has "+std::to_string(sd.fields.size())+" fields: "+name));
        }
        std::vector<uint8_t> raw(sd.size,0);
        const size_t n=isU?1u:sd.fields.size();
        for(size_t i=0;i<n;++i){
            const StructField& f=sd.fields[i];
            const Expr& e=*init.args[i];
            if(f.ty==Ty::Ptr){
                std::string symbol;
                if(e.k==Expr::String) symbol=e.name;
                else if(e.k==Expr::Var) symbol=e.name;
                else if(e.k==Expr::AddrOf&&e.a&&e.a->k==Expr::Var) symbol=e.a->name;
                else if(e.k==Expr::Num&&!e.boolLit){
                    int64_t v=0;
                    if(constantInteger(e,v)&&v==0) continue;
                }
                if(symbol.empty()||!relocs)
                    throw Error(loc(e.line,e.col,"global struct field '"+sd.name+"."+f.name+"' cannot be initialized by a constant: "+name));
                relocs->push_back({baseOffset+f.offset,symbol,0});
                continue;
            }
            if(tyIsStruct(f.ty)){
                if(e.k!=Expr::StructLit)
                    throw Error(loc(e.line,e.col,"global struct field '"+sd.name+"."+f.name+"' must be initialized by a struct literal: "+name));
                const std::vector<uint8_t> sub=structConstantImage(f.ty,e,name,relocs,baseOffset+f.offset);
                std::memcpy(raw.data()+f.offset,sub.data(),sub.size());
                continue;
            }
            int64_t v=0;
            // v0.23.25-dev: true/false initialize a bool field — and only a
            // bool field. constantInteger deliberately does not fold them,
            // so the literal is recognized here instead of being reported
            // as a non-constant initializer.
            if(e.k==Expr::Num&&e.boolLit){
                if(f.ty!=Ty::Bool)
                    throw Error(loc(e.line,e.col,"global struct initializer type mismatch: field '"+sd.name+"."+f.name+"' is "+tyNameFull(f.ty)+", got bool: "+name));
                v=(int64_t)e.n;
            } else if(!constantInteger(e,v))
                throw Error(loc(e.line,e.col,"global struct initializer must be a constant expression: "+name));
            if(f.ty==Ty::Bool&&v!=0&&v!=1)
                throw Error(loc(e.line,e.col,"bool field '"+sd.name+"."+f.name+"' must be initialized with 0 or 1: "+name));
            if(f.ty!=Ty::Bool&&!initializerFits(f.ty,e,v))
                throw Error(loc(e.line,e.col,"initializer does not fit in "+std::string(tyName(f.ty))+" field '"+sd.name+"."+f.name+"': "+name));
            const uint64_t u=(uint64_t)v;
            for(uint32_t b=0;b<tySize(f.ty);++b)raw[f.offset+b]=(uint8_t)(u>>(8*b));
        }
        return raw;
    }
    // v0.23.74-dev (F-04): struct, enum and type alias share ONE tag
    // namespace. Before this round only typeAliasDeclaration looked across it,
    // so whether a collision was refused depended on declaration order:
    // `type P = i32; struct P { ... }` compiled and silently shadowed the
    // alias (P then resolved to the struct and the alias could no longer be
    // spelled), while the same two declarations in reverse were refused. One
    // check, called by all three declaration entry points. The historical
    // messages are preserved so the existing guards keep pinning the same
    // refusals.
    void rejectTagConflict(const std::string& name,int line,int col,const std::string& kind){
        // No tag declared yet (the whole bootstrap TU): the
        // three tree walks below cannot find anything.
        if(g_structIndex.empty()&&g_enumIndex.empty()&&
           g_typeAlias.empty())return;
        const bool isAlias=(kind=="type alias");
        if(g_structIndex.count(name)){
            if(isAlias)throw Error(loc(line,col,"type alias conflicts with a struct: "+name));
            if(kind=="struct"||kind=="union")
                throw Error(loc(line,col,"duplicate "+kind+" declaration: "+name));
            throw Error(loc(line,col,kind+" name conflicts with a struct: "+name));
        }
        if(g_enumIndex.count(name)){
            if(isAlias)throw Error(loc(line,col,"type alias conflicts with an enum: "+name));
            if(kind=="enum")throw Error(loc(line,col,"duplicate enum declaration: "+name));
            throw Error(loc(line,col,kind+" name conflicts with an enum: "+name));
        }
        if(g_typeAlias.count(name)){
            if(isAlias)throw Error(loc(line,col,"duplicate type alias: "+name));
            throw Error(loc(line,col,kind+" name conflicts with a type alias: "+name));
        }
    }
    void rejectTagConflict(const Token& id,const std::string& kind){
        rejectTagConflict(id.s,id.line,id.col,kind);
    }
    // v0.23.70-dev: a union is the same declaration with every member placed
    // at offset 0. The bool overload is the shared parser; the no-argument
    // overload keeps the struct entry point (and its source guards) unchanged.
    void structDeclaration(bool isUnion){
        const Token& id=need(TK::Ident,"expected struct name");
        const std::string kind=isUnion?"union":"struct";
        rejectTagConflict(id,kind);
        for(const auto& g:globals)if(g.name==id.s)throw Error(loc(id.line,id.col,kind+" name conflicts with a global variable: "+id.s));
        for(const auto& f:functions)if(f.name==id.s)throw Error(loc(id.line,id.col,kind+" name conflicts with a function: "+id.s));
        StructDef s;s.name=id.s;s.isUnion=isUnion;
        const int sid=(int)g_structs.size();
        g_structs.push_back(StructDef());
        g_structIndex[id.s]=sid;
        need(TK::LBrace,"expected '{' after struct name");
        if(cur().k!=TK::RBrace){
            do{
                const Token& fn=need(TK::Ident,"expected field name");
                need(TK::Colon,"expected ':' after field name");
                const Ty fty=needType(kTypeExpected);
                // v0.23.38-dev: a struct field may be a fn-pointer, and then
                // the signature lives in the field itself — the layout table is
                // where every other field property lives, so it is where a
                // `h.onClick(x)` finds out how to stage its arguments. This
                // used to be refused ("use a pointer instead"); a field is a
                // declaration like a global or a parameter, and it carries its
                // signature the same way those two do.
                bool fieldIsFunc=false; FuncSig fieldFuncSig;
                bool fieldReturnIsFunc=false; FuncSig fieldReturnFuncSig;
                // v0.23.82-dev [fv-init] (A): one order further — the third
                // pending slot, read only here. `fn(): fn(): Cb2` fills
                // fieldReturnReturnFuncSig with Cb2, where the FieldCall
                // arm of returnFuncSigOfExpr reads it; without the third
                // slot the shift would have left the inner `{[], Ptr}`
                // in pendingReturn*, and the field would carry that
                // instead — mis-rejecting a correct program.
                bool fieldReturnReturnIsFunc=false; FuncSig fieldReturnReturnFuncSig;
                if(pendingFuncType){fieldIsFunc=true;fieldFuncSig=pendingFuncSig;fieldReturnIsFunc=pendingReturnFuncType;fieldReturnFuncSig=pendingReturnFuncSig;fieldReturnReturnIsFunc=pendingReturnReturnFuncType;fieldReturnReturnFuncSig=pendingReturnReturnFuncSig;pendingFuncType=false;pendingFuncSig=FuncSig();pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();pendingReturnReturnFuncType=false;pendingReturnReturnFuncSig=FuncSig();}
                if(tyIsStruct(fty)&&fty.sid==sid)throw Error(loc(id.line,id.col,kind+" "+id.s+" cannot contain itself"));
                // v0.23.29-dev: a field may be a fixed-length array (`xs: T[N]`).
                // Any element type is allowed (scalar, bool, struct or ptr) —
                // the element is a value of its own type once indexed. The
                // length shares the non-frame cap the globals use (1..4194304):
                // a field lives in its struct, not in a frame, and layoutStruct
                // still guards the struct's own 32-bit span.
                // v0.23.31-dev: it may be multi-dimensional (`xs: T[N][M]`), so
                // the field carries each length outermost first in `dims` while
                // `len` stays the total the layout already multiplies by.
                std::vector<uint32_t> dims;
                if(cur().k==TK::LBracket)
                    dims=arrayDimList("array field length",kMaxNonFrameArrayElements,id.s+"."+fn.s);
                uint32_t flen=0;
                if(!dims.empty()){
                    // v0.23.38-dev: an array of fn-pointers is refused here
                    // rather than silently losing its signature — `h.cbs[0](x)`
                    // has no field to read one from, and a field that declares
                    // `fn(...)` and then behaves like a bare ptr would be the
                    // worst of both. A plain `ptr[4]` field is unaffected.
                    if(fieldIsFunc)
                        throw Error(loc(fn.line,fn.col,"an array of function pointers is not supported: "+id.s+"."+fn.s));
                    flen=dimsTotal(dims,kMaxNonFrameArrayElements,"array field length",id.s+"."+fn.s,fn.line,fn.col);
                }
                for(const auto& old:s.fields)if(old.name==fn.s)throw Error(loc(fn.line,fn.col,"duplicate field in "+kind+" "+id.s+": "+fn.s));
                s.fields.push_back({fn.s,fty,0,flen,std::move(dims),std::move(fieldFuncSig),fieldIsFunc});
                // v0.23.82-dev [fc]: the field's return signature (set above
                // from the pending return slot) rides beside its own call
                // signature, so a FieldCall through the field can be checked
                // for what it returns.
                s.fields.back().returnIsFunc=fieldReturnIsFunc;
                s.fields.back().returnFuncSig=std::move(fieldReturnFuncSig);
                // v0.23.82-dev [fv-init] (A): and the second-order one
                // beside it, for a field of type `fn(): fn(): <fn>`.
                s.fields.back().returnReturnIsFunc=fieldReturnReturnIsFunc;
                s.fields.back().returnReturnFuncSig=std::move(fieldReturnReturnFuncSig);
            } while(eat(TK::Comma));
        }
        need(TK::RBrace,"expected '}' after struct fields");
        if(s.fields.empty())throw Error(loc(id.line,id.col,kind+" "+id.s+" must declare at least one field"));
        // v0.23.65-dev: the size limit is enforced inside the accumulation now
        // (and reports the field that crossed it), so there is no second check
        // here that could disagree with it.
        layoutStruct(s,id);
        g_structs[(size_t)sid]=std::move(s);
    }
    void structDeclaration(){ structDeclaration(false); }
    // v0.23.61-dev: enum declarations. Each enumerator is a compile-time i32
    // constant (folded to Num in primary() through g_enumConsts); the enum name
    // is a nominal type spelled Ty::Enum(sid). C-style: values auto-increment
    // from 0 unless an explicit `= constant` is given — a negative literal is
    // allowed, an out-of-i32-range literal is not.
    void enumDeclaration(){
        const Token& id=need(TK::Ident,"expected enum name");
        rejectTagConflict(id,"enum");
        for(const auto& g:globals)if(g.name==id.s)throw Error(loc(id.line,id.col,"enum name conflicts with a global variable: "+id.s));
        for(const auto& f:functions)if(f.name==id.s)throw Error(loc(id.line,id.col,"enum name conflicts with a function: "+id.s));
        EnumDef def;def.name=id.s;
        const int sid=(int)g_enums.size();
        g_enums.push_back(EnumDef());
        g_enumIndex[id.s]=sid;
        need(TK::LBrace,"expected '{' after enum name");
        int64_t next=0;
        if(cur().k!=TK::RBrace){
            do{
                const Token& cn=need(TK::Ident,"expected enumerator name");
                // An enumerator lives in the global constant namespace: it must
                // not shadow or duplicate a global, a function, or another
                // enumerator (including one from a previously declared enum).
                for(const auto& g:globals)if(g.name==cn.s)throw Error(loc(cn.line,cn.col,"enumerator name conflicts with a global variable: "+cn.s));
                for(const auto& f:functions)if(f.name==cn.s)throw Error(loc(cn.line,cn.col,"enumerator name conflicts with a function: "+cn.s));
                if(g_enumConsts.count(cn.s))throw Error(loc(cn.line,cn.col,"duplicate enumerator: "+cn.s));
                int64_t val=next;
                if(eat(TK::Eq)){
                    E c=expr();
                    int64_t cv=0;
                    if(!constantInteger(*c,cv))throw Error(loc(cn.line,cn.col,"enumerator initializer must be an integer constant: "+cn.s));
                    // v0.23.63-dev: one predicate for both paths, so the two
                    // cannot drift apart again (the explicit one was checked
                    // and the auto-increment was not).
                    if(!enumValueFits(cv))throw Error(loc(cn.line,cn.col,"enumerator value out of i32 range: "+cn.s));
                    val=cv;
                }
                // v0.23.63-dev: the auto-increment is range-checked too.
                // `enum E { A = 2147483647, B }` used to give B the value
                // 2147483648 — an enumerator no i32 slot could hold, produced
                // by the one path the explicit check never covered.
                else if(!enumValueFits(val))throw Error(loc(cn.line,cn.col,"enumerator value out of i32 range: "+cn.s));
                def.consts.push_back({cn.s,val});
                g_enumConsts[cn.s]=val;
                next=val+1;
            } while(eat(TK::Comma));
        }
        need(TK::RBrace,"expected '}' after enumerators");
        if(def.consts.empty())throw Error(loc(id.line,id.col,"enum "+id.s+" must declare at least one enumerator"));
        g_enums[(size_t)sid]=std::move(def);
    }
    // v0.23.67-dev: `type Name = T ;` — a name for a type, declared at file
    // scope like a struct or an enum and usable everywhere a type is spelled.
    // The right-hand side is parsed by the very same parseType every
    // declaration site uses, so an alias can stand for anything a type can be
    // spelled as: a scalar, a struct, an enum, a ptr<…>, or a fn(…) -> ….
    // It cannot stand for an array — `i32[4]` is not a Ty in this language but
    // a declaration form (`let a : i32 [ 4 ]`), so `type Row = i32 [ 4 ];`
    // stops at the `[` with "expected ';'" rather than pretending.
    void typeAliasDeclaration(){
        const Token& id=need(TK::Ident,"expected type alias name");
        rejectTagConflict(id,"type alias");
        for(const auto& g:globals)if(g.name==id.s)throw Error(loc(id.line,id.col,"type alias conflicts with a global variable: "+id.s));
        for(const auto& f:functions)if(f.name==id.s)throw Error(loc(id.line,id.col,"type alias conflicts with a function: "+id.s));
        need(TK::Eq,"expected '=' in a type alias declaration");
        pendingFuncType=false;pendingFuncSig=FuncSig();
        pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();
        // v0.23.82-dev [fv-init] (A): the third level rides with them.
        pendingReturnReturnFuncType=false;pendingReturnReturnFuncSig=FuncSig();
        Ty t=Ty::I32;
        if(!parseType(t))
            throw Error(loc(id.line,id.col,"expected a type after '=' in the declaration of type alias "+id.s));
        // v0.23.68-dev: `void` is a function-return type only (see needType's
        // allowVoid guard). An alias that names it would smuggle void into a
        // value position — `let x : V` — defeating that rule, and aliasing the
        // one type that has no storage is meaningless anyway.
        if(t.k==Ty::Void)
            throw Error(loc(id.line,id.col,"a type alias cannot be void: "+id.s));
        TypeAlias a;a.ty=t;
        if(pendingFuncType){a.isFunc=true;a.sig=pendingFuncSig;a.returnIsFunc=pendingReturnFuncType;a.returnFuncSig=pendingReturnFuncSig;pendingFuncType=false;pendingFuncSig=FuncSig();pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();pendingReturnReturnFuncType=false;pendingReturnReturnFuncSig=FuncSig();}
        need(TK::Semi,"expected ';' after a type alias declaration");
        g_typeAlias[id.s]=std::move(a);
    }
    // Global declaration grammar (array and @align extension):
    //   let name : T [ '[' length ']' ] [ '@' 'align' '(' power_of_two ')' ] '=' expr ;
    //   extern let name : T [ '[' length ']' ] ;
    // T is the element type for an array and the value type otherwise; the
    // wider integer types (v0.23.2-dev) carry their own storage width.
    void globalDeclaration(bool external,bool tls=false,bool isConst=false){
        const Token& id=need(TK::Ident,"expected global variable name");
        // v0.23.80-dev (P1-5): the tag check used to live only on the
        // struct/enum/alias side, so a global declared *after* a struct of
        // the same name was accepted while the reverse order was refused —
        // and the struct-literal rule in primary() then shadowed the global.
        // Refuse the collision in both orders.
        rejectTagConflict(id,"global variable");
        need(TK::Colon,"expected ':'");
        const Ty ty=needType(kTypeExpected);
        // v0.23.77-dev: an f32 global — the same float folder, four bytes.
        if(ty==Ty::F32){
            Global g;g.name=id.s;g.external=external;g.ty=Ty::F32;g.align=4;g.tls=tls;g.isConst=isConst;
            syncGlIndex();if(glNameIndex.countOf(g.name))throw Error(loc(id.line,id.col,"duplicate global variable: "+g.name));
            if(cur().k==TK::LBracket){
                g.dims=arrayDimList("array length",kMaxNonFrameArrayElements,g.name);
                if(!g.dims.empty()){g.isArray=true;g.count=dimsTotal(g.dims,kMaxNonFrameArrayElements,"array length",g.name,id.line,id.col);}
            }
            if(external){need(TK::Semi,"expected ';' after extern global declaration");}
            else {
                need(TK::Eq,"expected '=' in global variable declaration");E init=expr();need(TK::Semi,"expected ';'");
                if(!isConstExpr(*init))
                    throw Error(loc(init->line,init->col,"f32 global initializer must be a constant expression: "+g.name));
                double v=0;
                if(!constantFloat(*init,v))
                    throw Error(loc(init->line,init->col,"f32 global initializer must be a float constant: "+g.name));
                const float fv=static_cast<float>(v);
                uint32_t bits=0;std::memcpy(&bits,&fv,sizeof bits);
                g.init=static_cast<int32_t>(bits);
            }
            globals.push_back(std::move(g));
            return;
        }
        // v0.23.77-dev: an f64 global. Its initializer folds through the float
        // constant folder and the eight IEEE bytes go into .data (or .bss when
        // the pattern is all zero); an array repeats them once per element.
        if(ty==Ty::F64){
            Global g;g.name=id.s;g.external=external;g.ty=Ty::F64;g.align=8;g.tls=tls;g.isConst=isConst;
            syncGlIndex();if(glNameIndex.countOf(g.name))throw Error(loc(id.line,id.col,"duplicate global variable: "+g.name));
            if(cur().k==TK::LBracket){
                g.dims=arrayDimList("array length",kMaxNonFrameArrayElements,g.name);
                if(!g.dims.empty()){g.isArray=true;g.count=dimsTotal(g.dims,kMaxNonFrameArrayElements,"array length",g.name,id.line,id.col);}
            }
            if(external){need(TK::Semi,"expected ';' after extern global declaration");}
            else {
                need(TK::Eq,"expected '=' in global variable declaration");E init=expr();need(TK::Semi,"expected ';'");
                if(!isConstExpr(*init))
                    throw Error(loc(init->line,init->col,"f64 global initializer must be a constant expression: "+g.name));
                double v=0;
                if(!constantFloat(*init,v))
                    throw Error(loc(init->line,init->col,"f64 global initializer must be a float constant (a literal, a cast of a constant, or arithmetic on them): "+g.name));
                uint64_t bits=0;std::memcpy(&bits,&v,sizeof bits);
                g.wideInit=bits;
            }
            globals.push_back(std::move(g));
            return;
        }
        // v0.23.77-dev: an f64 global needs the float constant folder (its 8-byte
        // IEEE pattern written straight into .data), which is not part of this
        // slice. A local double is fully supported, so the diagnostic says so.
        if(ty==Ty::F64)
            throw Error(loc(id.line,id.col,"an f64 global arrives with the ABI slice — declare it local and initialize it in code"));
        // v0.23.37-dev: a fn-pointer global keeps its signature beside the ptr
        // storage type. Capture it up front; the scalar branch below (a
        // fn-pointer is a ptr scalar) seeds its Global from here.
        bool isFuncType=false; FuncSig funcTypeSig; bool isReturnFuncType=false; FuncSig returnTypeSig;
        if(pendingFuncType){isFuncType=true;funcTypeSig=pendingFuncSig;isReturnFuncType=pendingReturnFuncType;returnTypeSig=pendingReturnFuncSig;pendingFuncType=false;pendingFuncSig=FuncSig();pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();}
        if(ty==Ty::Bool){
            // Bool globals are stored as a 4-byte i32 (0/1) and accept only a
            // constant initializer — non-constant bool initializers would need
            // the runtime-init path, which this release keeps for i32 arrays only.
            // v0.23.28-dev: `let flags : bool [ 4 ] = true;` — one 4-byte slot
            // per element, filled with the same 0/1 an integer array is filled
            // with. The length used to be unreachable here: the Bool branch
            // never looked for a `[`, so a bool array was a syntax error.
            Global g;g.name=id.s;g.external=external;g.isBool=true;g.ty=Ty::Bool;g.tls=tls;g.isConst=isConst;
            syncGlIndex();if(glNameIndex.countOf(g.name))throw Error(loc(id.line,id.col,"duplicate global variable: "+g.name));
            if(cur().k==TK::LBracket){
                // v0.23.31-dev: one `[N]` per dimension, outermost first; the
                // total element count is what `.data`/`.bss` sizing uses.
                g.dims=arrayDimList("array length",kMaxNonFrameArrayElements,g.name);
                if(!g.dims.empty()){g.isArray=true;g.count=dimsTotal(g.dims,kMaxNonFrameArrayElements,"array length",g.name,id.line,id.col);}
            }
            if(external){need(TK::Semi,"expected ';' after extern global declaration");}
            else {
                need(TK::Eq,"expected '=' in global variable declaration");E init=expr();need(TK::Semi,"expected ';'");
                if(!isConstExpr(*init))throw Error(loc(init->line,init->col,"bool global initializer must be a constant expression: "+g.name));
                const int64_t v=foldConst(*init);
                if(v!=0&&v!=1)throw Error(loc(init->line,init->col,"bool global initializer must be 0 or 1: "+g.name));
                g.init=(int32_t)v;
            }
            globals.push_back(std::move(g));
            return;
        }
        // A struct global: `let g : Point = Point { 1, 2 };` or an extern
        // declaration of one defined elsewhere. The initializer has to be a
        // constant aggregate, because there is no run-time initializer for a
        // composite, so its bytes are laid out here and copied to .data as is.
        if(tyIsStruct(ty)){
            Global g;g.name=id.s;g.external=external;g.ty=ty;g.align=tyAlign(ty);g.tls=tls;g.isConst=isConst;
            syncGlIndex();if(glNameIndex.countOf(g.name))throw Error(loc(id.line,id.col,"duplicate global variable: "+g.name));
            // v0.23.28-dev: `let pts : Point [ 4 ] = Point { 0, 0 };` — N
            // elements laid out end to end, each a copy of the constant
            // aggregate. An array of composites used to be unreachable from
            // this branch, which looked for `=` and never for `[`.
            if(cur().k==TK::LBracket){
                // v0.23.31-dev: several `[N]` pairs; the total element count is
                // the number of copies `layoutObject` lays out end to end.
                g.dims=arrayDimList("array length",kMaxNonFrameArrayElements,g.name);
                if(!g.dims.empty()){g.isArray=true;g.count=dimsTotal(g.dims,kMaxNonFrameArrayElements,"array length",g.name,id.line,id.col);}
            }
            // v0.23.67-dev: a const has to be given a value. A binding no
            // assignment may change and that was never initialized has no
            // value at all, and the struct branch is the one place a `let`
            // may legally omit the `=`.
            if(isConst&&cur().k!=TK::Eq)throw Error(loc(id.line,id.col,"a const must have an initializer: "+id.s));
            if(external){need(TK::Semi,"expected ';' after extern global declaration");}
            else if(structHasArrayField(ty.sid)){
                // v0.23.29-dev: a struct with an array field cannot be set by a
                // literal (the field alone needs N separate values), so declare
                // it without an initializer and zero-fill it in .bss; its
                // elements are filled at run time. A literal `=` is refused.
                if(cur().k==TK::Eq)throw Error(loc(cur().line,cur().col,"struct '"+structOf(ty.sid).name+"' contains an array field and cannot be initialized by a literal; declare it without an initializer: "+g.name));
                g.rawData=std::vector<uint8_t>(structOf(ty.sid).size*(g.isArray?g.count:1),0);
                g.init=0;
                need(TK::Semi,"expected ';' after global variable declaration");
            }
            else{
                need(TK::Eq,"expected '=' in global variable declaration");E init=expr();need(TK::Semi,"expected ';'");
                std::vector<DataReloc> relocs;
                g.rawData=structConstantImage(ty,*init,g.name,&relocs,0);
                // An array of aggregates repeats the one literal per
                // element (layoutObject repeats rawData the same way),
                // so its address fields repeat with it.
                const uint64_t copies=g.isArray?g.count:1;
                for(uint64_t i=0;i<copies;++i)
                    for(const auto& r:relocs)
                        g.dataRelocs.push_back({i*structOf(ty.sid).size+r.offset,r.symbol,r.addend});
            }
            bool allZero=true;for(const uint8_t b:g.rawData)if(b){allZero=false;break;}
            // Address fields are zero bytes until the linker fills
            // them, but the slots must live in .data, not .bss.
            g.init=(allZero&&g.dataRelocs.empty())?0:1;
            globals.push_back(std::move(g));
            return;
        }
        Global g;g.name=id.s;g.external=external;g.ty=ty;g.funcSig=funcTypeSig;g.isFunc=isFuncType;g.returnFuncSig=returnTypeSig;g.returnIsFunc=isReturnFuncType;g.tls=tls;g.isConst=isConst;
        if(cur().k==TK::LBracket){
            // v0.23.31-dev: one `[N]` per dimension. The element type is the
            // type written before the first `[` and every later read, write and
            // address computation reads it back from there.
            g.dims=arrayDimList("array length",kMaxNonFrameArrayElements,g.name);
            if(!g.dims.empty()){g.isArray=true;g.count=dimsTotal(g.dims,kMaxNonFrameArrayElements,"array length",g.name,id.line,id.col);}
        }
        if(eat(TK::At)){
            const Token& a=need(TK::Ident,"expected 'align' after '@'");
            if(a.s!="align")throw Error("expected 'align' after '@' at "+std::to_string(a.line)+":"+std::to_string(a.col));
            need(TK::LParen,"expected '(' after align");
            const Token& v=need(TK::Number,"expected alignment value");
            unsigned long long al=unsignedLiteral(v,"alignment value");
            need(TK::RParen,"expected ')' after alignment");
            if(al==0||(al&(al-1))!=0)throw Error("alignment must be a power of two: "+g.name);
            if(al>4096)throw Error("alignment must not exceed 4096 bytes: "+g.name);
            g.align=al;
        }
        syncGlIndex();
        if(const size_t* dup=glNameIndex.find(g.name)){
            if(!globals[*dup].fromInclude)throw Error("duplicate global variable: "+g.name);
            dropIncluded(g.name);   // this file's own definition wins
        }
        if(external){need(TK::Semi,"expected ';' after extern global declaration");}
        else if(isFuncType&&cur().k!=TK::Eq){
            // v0.23.67-dev: the same rule for a fn-pointer global, the other
            // declaration `let` may leave uninitialized.
            if(isConst)throw Error(loc(id.line,id.col,"a const must have an initializer: "+id.s));
            // v0.23.37-dev: a fn-pointer global may be declared without an
            // initializer — it holds a null pointer until assigned — the way a
            // struct global may be declared without one. g stays zero, so it
            // lands in .bss exactly like any other zero scalar.
            need(TK::Semi,"expected ';' after global variable declaration");
        }
        else {
            need(TK::Eq,"expected '=' in global variable declaration");E init=expr();need(TK::Semi,"expected ';'");
            // v0.23.25-dev: a bool literal is not an integer constant. The
            // folder below would happily store `true` as the value 1 in an
            // i32 — or u8, or array — slot; the type system says it may not.
            // (A bool global took its own branch above, where true/false
            // fold to the 0/1 that slot holds.)
            if(init->k==Expr::Num&&init->boolLit)
                throw Error(loc(init->line,init->col,"global initializer type mismatch: expected "+tyNameFull(ty)+", got bool"));
            if(g.isArray){
                if(!isConstExpr(*init))throw Error("array initializer must be a constant expression: "+g.name);
                const int64_t value=foldConst(*init,ty.k==Ty::U64);
                // v0.23.77-dev (audit A-06b): the fit check sees the value
                // the program stores, so a u32 expression wraps here, while
                // `value` stays the plain i64 fold that the u64-target
                // guard in const-fold-u64-checks.sh pins by its exact text.
                const int64_t folded=foldAtExprType(constExprType(*init),ty,value);
                if(!initializerFits(ty,*init,folded))
                    throw Error("array initializer does not fit in "+tyNameFull(ty)+": "+g.name+" ("+std::to_string(folded)+")");
                if(tyIs64(ty))g.wideInit=(uint64_t)folded;else g.init=(int32_t)(uint32_t)(uint64_t)folded;
            } else if(isConstExpr(*init)){
                const int64_t value=foldConst(*init,ty.k==Ty::U64);
                // v0.23.77-dev (audit A-06b): the fit check sees the value
                // the program stores, so a u32 expression wraps here, while
                // `value` stays the plain i64 fold that the u64-target
                // guard in const-fold-u64-checks.sh pins by its exact text.
                const int64_t folded=foldAtExprType(constExprType(*init),ty,value);
                if(!initializerFits(ty,*init,folded))
                    throw Error("global initializer does not fit in "+tyNameFull(ty)+": "+g.name+" ("+std::to_string(folded)+")");
                if(tyIs64(ty))g.wideInit=(uint64_t)folded;else g.init=(int32_t)(uint32_t)(uint64_t)folded;
            } else {
                g.runtimeInit=true;g.initExpr=std::move(init);
            }
        }
        globals.push_back(std::move(g));
    }
public:
    explicit Parser(const std::string&s,bool requireEntry=true,
                    const std::string& selfDir_="",IncludeState* inc=nullptr,
                    const std::string& srcPath_="")
        :t(Lexer(s).run()),requireMain(requireEntry),includes(inc?inc:&ownIncludes),selfDir(selfDir_),srcPath(srcPath_){
        // v0.23.81-dev (H-4/C-2): derive the @embed symbol namespace for
        // this compilation unit from its source file (see embedPrefix).
        if(!srcPath.empty()){
            std::string base=srcPath;
            std::string::size_type slash=base.find_last_of("/\\");
            if(slash!=std::string::npos)base=base.substr(slash+1);
            std::string san;
            for(char c:base)
                san+=((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9'))?c:'_';
            if(san.empty())san="embed";
            if(san.size()>32)san.resize(32);
            embedPrefix=san+"_h"+sha256Hex(srcPath).substr(0,12);
        }else{
            // Defensive: every compile entry passes a path. Without one,
            // fall back to a hash of the source text, so two different
            // sources still get different symbols instead of colliding.
            embedPrefix="h"+sha256Hex(s).substr(0,12);
        }
        // v0.23.80-dev (P1-4): the type tables are process globals, so a
        // struct/enum/alias declared by one translation unit used to leak
        // into the next one compiled in the same process — the next unit
        // could use a type it never declared, and re-declaring the same tag
        // was a spurious duplicate. A top-level parser (no shared include
        // state) starts a fresh type namespace; an included file's parser
        // shares its parent's state and keeps seeing the parent's tags.
        if(!inc){
            g_structs.clear();g_structIndex.clear();
            g_enums.clear();g_enumIndex.clear();g_enumConsts.clear();
            g_typeAlias.clear();
        }
        // Large synthesised TUs (bootstrap: ~1.1M tokens,
        // 4.8k functions, 30.8k globals) otherwise grow these
        // vectors/maps through ~15 reallocations/rehashes.
        if(t.size()>4096){
            functions.reserve(t.size()/200+16);
            globals.reserve(t.size()/32+16);
            fnNameIndex.reserve(t.size()/200+16);
            glNameIndex.reserve(t.size()/32+16);
        }
    }
    std::vector<Function> functions;
    // v0.23.77-dev: the statics of the function currently being parsed.
    std::vector<std::pair<std::string,std::string>> pendingStatics;
    unsigned staticSeq=0;
    std::vector<Global> globals;
    // Recursive-descent parsers can be driven off the C stack by input such as
    // `((((((...1...))))))` or a hundred nested ifs. These counters make the
    // parser say "too deep" long before the process would die without a
    // diagnostic; the limits are far above any hand-written program. The cap
    // is g_maxParseDepth (default 256, --max-nesting-depth).
    unsigned exprDepth=0, stmtDepth=0, foldDepth=0, constExprDepth=0, typeDepth=0, ifDepth=0;
    struct DepthGuard {
        unsigned& d;
        DepthGuard(unsigned& depth,unsigned limit,const char* what):d(depth){
            if(++d>limit){--d;throw Error(std::string(what)+" is nested too deeply (max "+std::to_string(limit)+")");}
        }
        ~DepthGuard(){--d;}
    };

    // `include "path";` — another file's declarations, brought into this
    // translation unit.
    //
    // What comes across is *declarations only*. A function's body and a global's
    // initializer stay in the file that owns them, because there has to be
    // exactly one definition of each symbol for the link to make sense. The
    // interesting consequence is that the declaration cannot drift from the
    // definition: it is not a second hand-written copy of the signature, it is
    // the signature read out of the file that holds the body. (Including a file
    // that itself only holds `extern` declarations works exactly as you'd
    // expect — those come across unchanged.)
    void includeDirective(){
        const Token& at=cur();
        const Token& pathTok=need(TK::String,"expected a file path in quotes after include");
        need(TK::Semi,"expected ';' after include");
        const std::string requested=resolveIncludePath(pathTok.s);
        // Canonicalize before the stack/done tests: "a/../x.ast" and "x.ast"
        // are one file, and without realpath a cycle could alternate between
        // spellings and never be seen as one. Symlinks resolve here too.
        std::string full=requested;
        char* canonical=::realpath(requested.c_str(),nullptr);
        if(canonical){full=canonical;std::free(canonical);}
        if(includes->stack.size()>=64)
            throw Error(loc(at.line,at.col,"include nesting is too deep (max 64)"));
        // The cycle check comes FIRST, before "already pulled in", because a
        // file that is part-way through being parsed is in both: reached again
        // through a cycle it has to be an error, and reached again through a
        // diamond (two files that both include a third) it has to be a no-op.
        // The stack is what tells those two apart, and only the stack check
        // distinguishes them — so checking `done` first would make every cycle
        // silently look like a repeat, and the check below would never fire.
        for(size_t i=0;i<includes->stack.size();++i){
            if(includes->stack[i]!=full)continue;
            std::string chain;
            for(size_t j=i;j<includes->stack.size();++j){
                if(j>i)chain+=" -> ";
                chain+="\""+includes->stack[j]+"\"";
            }
            throw Error(loc(at.line,at.col,"include cycle: "+chain+" -> \""+full+"\""));
        }
        // Already pulled in and finished: a no-op, not an error. The same file
        // reached by two routes is one file, exactly as @embed treats one
        // embedded twice.
        if(includes->done.count(full))return;
        struct stat st{};
        if(::stat(full.c_str(),&st)!=0)
            throw Error(loc(at.line,at.col,"cannot open included file \""+pathTok.s+"\" (looked for \""+full+"\")"));
        if(S_ISDIR(st.st_mode))
            throw Error(loc(at.line,at.col,"included file is a directory: \""+full+"\""));
        std::ifstream f(full,std::ios::binary);
        if(!f)throw Error(loc(at.line,at.col,"cannot open included file \""+full+"\""));
        const std::string text((std::istreambuf_iterator<char>(f)),std::istreambuf_iterator<char>());
        g_buildDeps[full]=sha256Hex(text);   // v0.23.77-dev: a build dependency
        // Parsed into its own parser so that what it declares is a separate,
        // inspectable list — and so its own `include` lines resolve against *its*
        // directory, not this file's.
        Parser sub(text,false,dirNameOf(full),includes,srcPath);
        includes->stack.push_back(full);
        includes->done.insert(full);
        // v0.23.77-dev (audit A-15): while this file is parsed, a diagnostic is
        // about *this* file. Without the swap the reporter printed the including
        // file's name with this file's line number and then echoed the wrong
        // source line (or none at all).
        try{ sub.parse(); }
        catch(...){
            includes->stack.pop_back();
            // v0.23.77-dev (audit A-15): the position in this message belongs to
            // the included file, so hand the reporter that file and its lines.
            // The innermost include owns the diagnostic: an outer one must not
            // overwrite the file the message is really about.
            if(g_diagFile.empty()){
            g_diagFile=full;
            g_diagLinesOwned.clear();
            std::string cur;
            for(char ch : text){
                if(ch=='\n'){g_diagLinesOwned.push_back(std::move(cur));cur.clear();}
                else if(ch!='\r')cur.push_back(ch);
            }
            g_diagLinesOwned.push_back(std::move(cur));
            g_diagLinesPtr=&g_diagLinesOwned;
            }
            throw;
        }
        includes->stack.pop_back();
        mergeIncluded(sub);
    }
    // Declarations only, and nothing that would put a second copy of anything in
    // the output: no bodies, no initializers, and not the bytes an included file
    // happened to @embed (those are that file's business).
    // `sub` is taken by reference and consumed: a Function owns its body, which
    // owns unique_ptrs, so a declaration is *made* out of one rather than copied
    // from it. Nothing else looks at the sub-parser after this.
    void mergeIncluded(Parser& sub){
        for(auto& f:sub.functions){
            if(findFunction(f.name))continue;      // a local declaration wins
            f.external=true;f.fromInclude=true;f.body.clear();
            functions.push_back(std::move(f));
        }
        for(const auto& g:sub.globals){
            if(g.fromEmbed)continue;              // those bytes belong to the file that embeds them
            if(findGlobal(g.name))continue;
            // Built field by field rather than copied: a Global owns its
            // initializer through a unique_ptr, and what crosses an include is
            // deliberately less than the whole thing — the name and its type,
            // with the initializer left behind in the file that owns it.
            Global d;
            d.name=g.name;d.ty=g.ty;d.isArray=g.isArray;d.count=g.count;d.isBool=g.isBool;d.align=g.align;
            // v0.23.77-dev: the per-dimension lengths and the remaining type
            // facts travel with the declaration. They did not, so an included
            // *array* global arrived with an empty `dims` while `isArray` said
            // yes — and the first reader of `dims[0]` walked off the end of it:
            // `include` of any file that declares an array crashed the
            // compiler. `isConst` and a fn-pointer's signature are declarations
            // too (a header's const stays const, its handler keeps its shape).
            d.dims=g.dims;d.isConst=g.isConst;d.isString=g.isString;
            if(g.isFunc){d.isFunc=true;d.funcSig=g.funcSig;}
            d.external=true;d.fromInclude=true;
            // v0.23.52-dev: `tls` travels across an include too. It was the one
            // field the copy dropped, so a `tls let` declared in an included
            // file arrived here as an ordinary global and was laid out in
            // .data/.bss — one copy shared by every thread — while the file
            // that used it still addressed it through TPIDR_EL0.
            d.tls=g.tls;
            globals.push_back(std::move(d));
        }
    }
    const Function* findFunction(const std::string& n){
        syncFnIndex();
        const size_t* it=fnNameIndex.find(n);
        return it?&functions[*it]:nullptr;
    }
    const Global* findGlobal(const std::string& n){
        syncGlIndex();
        const size_t* it=glNameIndex.find(n);
        return it?&globals[*it]:nullptr;
    }
    // A definition in this file supersedes a declaration that arrived through
    // `include` — which is what makes "include the header, then define the
    // functions" legal. Two declarations this file wrote itself are still an
    // error, so the check only ever gives way to an included one.
    void dropIncluded(const std::string& name){
        auto fit=std::find_if(functions.begin(),functions.end(),
            [&](const Function& x){return x.name==name&&x.fromInclude;});
        if(fit!=functions.end()){functions.erase(fit);fnIndexDirty=true;}
        auto git=std::find_if(globals.begin(),globals.end(),
            [&](const Global& x){return x.name==name&&x.fromInclude;});
        if(git!=globals.end()){globals.erase(git);glIndexDirty=true;}
    }
    void parse(){
        while(cur().k!=TK::End){
            if(eat(TK::Include)){includeDirective();continue;}
            if(eat(TK::Struct)){structDeclaration();continue;}
            // v0.23.70-dev: a union shares the struct tag namespace and the
            // entire declaration parser; only the isUnion bit differs.
            if(eat(TK::Union)){structDeclaration(true);continue;}
            if(eat(TK::Enum)){enumDeclaration();continue;}
            // v0.23.67-dev: `type P = ptr<Point>;` sits with the other
            // file-scope declarations. Nothing else in the language begins
            // with `type`, so this needs no lookahead.
            if(eat(TK::Type)){typeAliasDeclaration();continue;}
            if(eat(TK::Let)){globalDeclaration(false);continue;}
            // v0.23.67-dev: `const g : i32 = 5;` — a file-scope binding no
            // assignment may change. It is the same declaration `let` parses,
            // with the write-protection on; `extern const` has no meaning
            // (the guarantee is one side's to keep), so it is not a spelling.
            if(eat(TK::Const)){globalDeclaration(false,false,true);continue;}
            if(cur().k==TK::Extern&&t[p+1].k==TK::Let){++p;eat(TK::Let);globalDeclaration(true);continue;}
            // v0.23.51-dev: thread-local storage. `tls let x : T = …;` puts x in a
            // per-thread block; `extern tls let x : T;` declares a thread-local
            // defined elsewhere. `tls` is a context keyword (only special at the
            // start of a top-level declaration) so it stays a usable identifier
            // everywhere else and the reserved-word count does not move.
            if(cur().k==TK::Ident&&identIs(cur().s,"tls")){
                ++p;bool external=false;
                if(cur().k==TK::Extern){external=true;++p;}
                need(TK::Let,"expected 'let' after 'tls'");
                globalDeclaration(external,true);continue;
            }
            Function f;f.external=eat(TK::Extern);
            f.line=cur().line;f.col=cur().col;   // v0.23.12-dev: the `fn` token, for the prologue row
            need(TK::Fn,"expected fn");f.name=functionName();
            // v0.23.80-dev (P1-5): as with globals — a function declared
            // after a struct/enum/alias of the same name used to be accepted
            // while the reverse order was refused, and primary() reads the
            // name as a struct literal first.
            rejectTagConflict(f.name,f.line,f.col,"function");
            need(TK::LParen,"expected '(' after function name");
            if(cur().k!=TK::RParen){
                // Ten parallel param vectors grow in lockstep;
                // reserving once avoids 1->2->4 reallocations
                // of each for the common few-parameter shape.
                f.params.reserve(4);f.paramTypes.reserve(4);
                f.paramPtr.reserve(4);f.paramBool.reserve(4);
                f.paramDims.reserve(4);f.paramFuncSig.reserve(4);
                f.paramIsFunc.reserve(4);
                f.paramReturnFuncSig.reserve(4);
                f.paramReturnIsFunc.reserve(4);
                do{
                const Token& id=need(TK::Ident,"expected parameter name");need(TK::Colon,"expected ':' after parameter name");
                std::vector<uint32_t> pd;
                const Ty pty=arrayParamType(&pd);
                f.paramTypes.push_back(pty);
                // v0.23.37-dev: a fn-pointer parameter keeps its signature
                // beside the ptr storage type, so a call through it can be
                // checked and staged by the signature.
                if(pendingFuncType){f.paramFuncSig.push_back(pendingFuncSig);f.paramIsFunc.push_back(true);f.paramReturnFuncSig.push_back(pendingReturnFuncSig);f.paramReturnIsFunc.push_back(pendingReturnFuncType);pendingFuncType=false;pendingFuncSig=FuncSig();pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();}
                else{f.paramFuncSig.push_back(FuncSig());f.paramIsFunc.push_back(false);f.paramReturnFuncSig.push_back(FuncSig());f.paramReturnIsFunc.push_back(false);}
                f.paramPtr.push_back(pty.k==Ty::Ptr);f.paramBool.push_back(pty==Ty::Bool);
                f.paramDims.push_back(pd);
                for(const auto& old:f.params)if(old==id.s)throw Error("duplicate parameter name in function "+f.name+": "+id.s);
                f.params.push_back(id.s);
            }while(eat(TK::Comma));}
            need(TK::RParen,"expected ')' after parameters");
            need(TK::Colon,"expected ':'");
            const Ty rty=needType(kTypeExpected,/*allowVoid=*/true);
            // v0.23.38-dev: a function may return a fn-pointer. The return
            // type is still `ptr` — an address comes back, not a function
            // value — and the signature travels beside it, the same way it
            // does beside a ptr parameter. That is what lets `return inc;`
            // inside `fn get() : fn(i32) : i32` be checked, and what tells
            // a `let f: fn(i32) : i32 = get();` what it is holding.
            // v0.23.82-dev [c10]: the second order rides with the first —
            // pendingReturnFunc* already holds the return type's own return
            // slot (the fn branch parks it there before overwriting pending),
            // so a function returning `fn() : Cb2` captures Cb2's signature
            // here. Read before the reset, exactly like the first order.
            if(pendingFuncType){f.returnFuncSig=pendingFuncSig;f.returnIsFunc=true;f.returnReturnFuncSig=pendingReturnFuncSig;f.returnReturnIsFunc=pendingReturnFuncType;pendingFuncType=false;pendingFuncSig=FuncSig();pendingReturnFuncType=false;pendingReturnFuncSig=FuncSig();}
            // v0.23.34-dev: a function cannot return an array. C refuses it
            // for the reason Aster has to: a return value travels in the
            // registers one value fits in, and an array is not one value. The
            // parser used to stop at the `[` with "expected '{'", which names
            // the token it wanted and not the thing that is wrong — so say
            // what an array-returning function should do instead, which is
            // the same two answers a pointer parameter accepts.
            if(cur().k==TK::LBracket)
                throw Error(loc(cur().line,cur().col,"a function cannot return an array: return ptr<"+tyNameFull(rty)
                                +">, or take the array as a parameter and let the caller's storage be written through"));
            f.retType=rty;f.returnPtr=(rty==Ty::Ptr);f.returnBool=(rty==Ty::Bool);
            if(f.name=="main"&&rty!=Ty::I32)throw Error("main must return i32");
            if(f.external)need(TK::Semi,"expected ';' after extern function declaration");
            else {pendingStatics.clear();f.body=block();f.statics=pendingStatics;if(f.body.empty())throw Error("function body cannot be empty: "+f.name);}
        syncFnIndex();
        if(const size_t* dup=fnNameIndex.find(f.name)){
            if(!functions[*dup].fromInclude)throw Error("duplicate function declaration: "+f.name);
            dropIncluded(f.name);   // this file's own definition wins
        }
        functions.push_back(std::move(f));
        }
        if(requireMain)for(const auto& f:functions)if(f.name=="main"&&!f.external&&!f.params.empty()){
            // v0.23.77-dev: the entry may take the kernel's arguments. They
            // arrive in x0/x1/x2 — exactly where a first, second and third
            // parameter are read — so `_start` is still the function itself and
            // no trampoline is needed. argc is i32; argv and envp are ptr.
            const size_t n=f.params.size();
            bool ok=(n==2||n==3)&&f.paramTypes.size()==n&&
                    f.paramTypes[0]==Ty::I32&&f.paramTypes[1]==Ty::Ptr&&
                    (n==2||f.paramTypes[2]==Ty::Ptr);
            if(!ok)throw Error("main must take no parameters, or (argc: i32, argv: ptr[, envp: ptr])");
        }
        syncFnIndex();
        for(const auto& g:globals)if(fnNameIndex.countOf(g.name))throw Error("global variable conflicts with function: "+g.name);
    }
};

}  // namespace aster
