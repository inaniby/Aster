// Definitions for src/common/common.h (diagnostics, file utils, globals).
#include "common/common.h"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace aster {


unsigned g_maxParseDepth =256;

unsigned g_maxLoweringDepth =2048;

// The directory a path lives in, or "" when it has none. A relative path
// written inside a source file — @embed's, or `include`'s — resolves against
// the directory of the file that wrote it, which is C's rule for #include.
std::string dirNameOf(const std::string& p){size_t s=p.find_last_of('/');return s==std::string::npos?std::string():p.substr(0,s);}

std::string readFile(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw Error("cannot open input: " + p);
    return {std::istreambuf_iterator<char>(f), {}};
}

void execAarch64Image(const std::string& image,const std::vector<std::string>& args){
    std::vector<char*> av;
    av.push_back(const_cast<char*>(image.c_str()));
    for(const auto& a:args)av.push_back(const_cast<char*>(a.c_str()));
    av.push_back(nullptr);
    ::execv(image.c_str(),av.data());
    const int execErrno=errno;
    if(execErrno==ENOEXEC){
        std::vector<char*> qv;
        qv.push_back(const_cast<char*>("qemu-aarch64"));
        if(::access("/usr/aarch64-linux-gnu",F_OK)==0){
            qv.push_back(const_cast<char*>("-L"));
            qv.push_back(const_cast<char*>("/usr/aarch64-linux-gnu"));
        }
        qv.push_back(const_cast<char*>(image.c_str()));
        for(const auto& a:args)qv.push_back(const_cast<char*>(a.c_str()));
        qv.push_back(nullptr);
        ::execvp("qemu-aarch64",qv.data());
    }
    errno=execErrno;
}

std::string g_srcFile;

std::vector<std::string> g_srcLines;

std::string g_diagFile;

const std::vector<std::string>* g_diagLinesPtr = nullptr;

std::vector<std::string> g_diagLinesOwned;

const std::vector<std::string> kEmptyDiagLines;

void cnClearDiagLines() {
    g_diagLinesPtr = nullptr;
    g_diagLinesOwned.clear();
}

bool g_cnDiagnosticActive = false;

aster_cn::Language g_cnDiagnosticLanguage = aster_cn::Language::Zh;

void setSourceCache(const std::string& path, const std::string& text) {
    g_srcFile = path;
    g_srcLines.clear();
    std::string cur;
    for (char ch : text) {
        if (ch == '\n') { g_srcLines.push_back(std::move(cur)); cur.clear(); }
        else if (ch != '\r') cur.push_back(ch);
    }
    g_srcLines.push_back(std::move(cur));
}

std::string expandTabs(const std::string& s, unsigned* visWidth) {
    std::string out; unsigned v = 0;
    for (char ch : s) {
        if (ch == '\t') { unsigned next = ((v / 8) + 1) * 8; out.append(next - v, ' '); v = next; }
        else { out.push_back(ch); ++v; }
    }
    if (visWidth) *visWidth = v;
    return out;
}

std::string loc(unsigned line,unsigned col,std::string msg){
    if(line==0) return msg;
    msg += " at ";
    msg += std::to_string(line);
    msg += ':';
    msg += std::to_string(col);
    return msg;
}

std::string renderError(const std::string& msg) {
    const std::string rendered = g_cnDiagnosticActive
        ? aster_cn::decorateDiagnostic(msg, g_cnDiagnosticLanguage) : msg;
    const std::string& diagnostic = rendered;
    const bool fromInclude = !g_diagFile.empty();
    const char* file = fromInclude ? g_diagFile.c_str()
                                   : (g_srcFile.empty() ? "<source>" : g_srcFile.c_str());
    const std::vector<std::string>& srcLines = fromInclude
        ? (g_diagLinesPtr ? *g_diagLinesPtr : kEmptyDiagLines) : g_srcLines;
    size_t at = diagnostic.rfind(" at ");
    unsigned ln = 0, col = 0; bool haveLoc = false;
    if (at != std::string::npos) {
        const char* p = diagnostic.c_str() + at + 4;
        char* end = nullptr;
        unsigned long L = std::strtoul(p, &end, 10);
        if (end && *end == ':') {
            char* end2 = nullptr;
            unsigned long C = std::strtoul(end + 1, &end2, 10);
            if (end2 && *end2 == '\0') { ln = (unsigned)L; col = (unsigned)C; haveLoc = true; }
        }
    }
    std::ostringstream out;
    if (haveLoc) {
        out << "aster: " << file << ":" << ln << ":" << col << ": error: " << diagnostic << "\n";
        if (ln > 0 && ln - 1 < srcLines.size()) {
            const std::string& raw = srcLines[ln - 1];
            std::string disp = expandTabs(raw);
            out << "    " << disp << "\n";
            std::string pointer = "    ";
            unsigned target = col > 0 ? col - 1 : 0;
            unsigned v = 0;
            for (char ch : raw) {
                if (v >= target) break;
                if (ch == '\t') { unsigned next = ((v / 8) + 1) * 8; while (v < next) { pointer.push_back(' '); ++v; } }
                else { pointer.push_back(' '); ++v; }
            }
            pointer.push_back('^');
            out << pointer << "\n";
        }
    } else {
        out << "aster: error: " << diagnostic << "\n";
    }
    return out.str();
}

void reportError(const std::string& msg) {
    std::cerr << renderError(msg);
}

DiagEntry diagFromException(const std::string& msg) {
    DiagEntry d;
    const std::string diagnostic = g_cnDiagnosticActive
        ? aster_cn::decorateDiagnostic(msg, g_cnDiagnosticLanguage) : msg;
    size_t at = diagnostic.rfind(" at ");
    if (at != std::string::npos) {
        const char* p = diagnostic.c_str() + at + 4;
        char* end = nullptr;
        unsigned long L = std::strtoul(p, &end, 10);
        if (end && *end == ':') {
            char* end2 = nullptr;
            unsigned long C = std::strtoul(end + 1, &end2, 10);
            if (end2 && *end2 == '\0') {
                d.line = (long)L;
                d.col = (long)C;
                d.message = diagnostic.substr(0, at);
                d.file = !g_diagFile.empty() ? g_diagFile : g_srcFile;
                return d;
            }
        }
    }
    d.message = diagnostic;
    return d;
}

void cnLoadDiagnosticLines(const std::string& path) {
    g_diagFile = path;
    cnClearDiagLines();
    // v0.23.85-dev (parallel build): this used to re-read the file
    // char-by-char on every call, and per-source lowering switches files
    // once per declaration (~151 calls per TU over the same 21 files:
    // ~144 ms of every ~385 ms TU compile, phase timers). Read in bulk
    // like setSourceCache, and cache the split lines keyed by path +
    // size + mtime, so a re-visit is a pointer at the cached lines
    // (diag-cache sharing §2: no whole-vector copy, no destruction of
    // the previous table on switch). A same-size same-mtime rewrite
    // could show a stale caret echo in the (error-only) diagnostic; the
    // message text itself is unaffected.
    struct DiagCacheEntry { uint64_t size = 0; std::filesystem::file_time_type mtime{}; std::vector<std::string> lines; };
    static std::map<std::string, DiagCacheEntry> diagCache;  // P3: was a local; g_diagLinesPtr dangled after return (UAF on error rendering)
    std::error_code diagEc;
    const uint64_t diagSize = std::filesystem::file_size(path, diagEc);
    const auto diagMtime = std::filesystem::last_write_time(path, diagEc);
    bool diagHit = false;
    if (!diagEc) {
        const auto it = diagCache.find(path);
        if (it != diagCache.end() && it->second.size == diagSize && it->second.mtime == diagMtime) {
            g_diagLinesPtr = &it->second.lines;
            diagHit = true;
        }
    }
    if (!diagHit) {
        std::string diagText;
        try { diagText = readFile(path); } catch (const Error&) { diagText.clear(); }
        if (!diagText.empty() || !diagEc) {
            std::vector<std::string> diagLines;
            std::string cur;
            for (char ch : diagText) {
                if (ch == '\n') { diagLines.push_back(std::move(cur)); cur.clear(); }
                else if (ch != '\r') cur.push_back(ch);
            }
            diagLines.push_back(std::move(cur));
            if (!diagEc) {
                diagCache[path] = DiagCacheEntry{diagSize, diagMtime, std::move(diagLines)};
                g_diagLinesPtr = &diagCache[path].lines;
            } else {
                // Stat failed: lines are still echoed (as before), just not
                // cached. Park them in the owned fallback, never a local.
                g_diagLinesOwned = std::move(diagLines);
                g_diagLinesPtr = &g_diagLinesOwned;
            }
        }
    }
}

void cnNoteDiagnosticFile(const std::string& path) {
    if (path.empty() || !g_diagFile.empty()) return;
    cnLoadDiagnosticLines(path);
}

void cnSetDiagnosticFile(const std::string& path) {
    if (path.empty() || path == g_diagFile) return;
    cnLoadDiagnosticLines(path);
}

std::string nearestFrom(const std::string& want,const std::vector<std::string>& cands){
    auto edits=[&](const std::string& a,const std::string& b){
        const size_t n=a.size(),m=b.size();
        std::vector<size_t> prev(m+1),cur(m+1);
        for(size_t j=0;j<=m;++j)prev[j]=j;
        for(size_t i=1;i<=n;++i){
            cur[0]=i;
            for(size_t j=1;j<=m;++j){
                const size_t sub=prev[j-1]+(a[i-1]==b[j-1]?0u:1u);
                cur[j]=std::min(sub,std::min(prev[j]+1,cur[j-1]+1));
            }
            prev.swap(cur);
        }
        return prev[m];
    };
    std::string best;
    size_t bestD=3;
    for(const auto& cand:cands){
        if(cand==want)continue;
        const size_t d=edits(want,cand);
        const size_t shorter=std::min(want.size(),cand.size());
        if(d<=2&&d<shorter&&d<bestD){bestD=d;best=cand;}
    }
    if(best.empty()&&want.size()>=2){
        for(const auto& cand:cands){
            if(cand.size()>want.size()&&cand.compare(0,want.size(),want)==0){
                if(!best.empty())return std::string();
                best=cand;
            }
        }
    }
    return best;
}

std::string nearestDeclared(const std::string& want,const std::map<std::string,size_t>& names){
    auto edits=[&](const std::string& a,const std::string& b){
        const size_t n=a.size(),m=b.size();
        std::vector<size_t> prev(m+1),cur(m+1);
        for(size_t j=0;j<=m;++j)prev[j]=j;
        for(size_t i=1;i<=n;++i){
            cur[0]=i;
            for(size_t j=1;j<=m;++j){
                const size_t sub=prev[j-1]+(a[i-1]==b[j-1]?0u:1u);
                cur[j]=std::min(sub,std::min(prev[j]+1,cur[j-1]+1));
            }
            prev.swap(cur);
        }
        return prev[m];
    };
    std::string best;
    size_t bestD=3;
    for(const auto& kv:names){
        const std::string& cand=kv.first;
        if(cand==want)continue;
        const size_t d=edits(want,cand);
        const size_t shorter=std::min(want.size(),cand.size());
        if(d<=2&&d<shorter&&d<bestD){bestD=d;best=cand;}
    }
    if(best.empty()&&want.size()>=2){
        for(const auto& kv:names){
            const std::string& cand=kv.first;
            if(cand.size()>want.size()&&cand.compare(0,want.size(),want)==0){
                if(!best.empty())return std::string();   // ambiguous: say nothing
                best=cand;
            }
        }
    }
    return best;
}

std::map<std::string,std::string> g_buildDeps;

std::set<std::string> g_cnEmittedFieldAccesses;

} // namespace aster
