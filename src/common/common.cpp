// Definitions for src/common/common.h (diagnostics, file utils, globals).
#include "common/common.h"

#include <algorithm>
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

namespace {
// Last noted diagnostic span (see diagNoteSpan). Thread-local:
// lowering/codegen throw on worker threads, and the matching
// diagFromException runs on the thread that catches.
thread_local long g_diagSpanLine = 0;
thread_local long g_diagSpanCol = 0;
thread_local long g_diagSpanEndLine = 0;
thread_local long g_diagSpanEndCol = 0;
thread_local std::string g_diagSpanSuggestion;
thread_local std::string g_diagSpanFile;
} // namespace

void diagNoteFile(const std::string& path) { g_diagSpanFile = path; }
void diagNoteSpan(long line, long col, long endLine, long endCol,
                  std::string suggestion) {
    g_diagSpanLine = line;
    g_diagSpanCol = col;
    // Only a real forward span is recorded; zero-width node
    // positions (posOf) and inverted ends stay unknown (0).
    if (endLine > line || (endLine == line && endCol > col)) {
        g_diagSpanEndLine = endLine;
        g_diagSpanEndCol = endCol;
    } else {
        g_diagSpanEndLine = 0;
        g_diagSpanEndCol = 0;
    }
    g_diagSpanSuggestion = std::move(suggestion);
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
                d.file = !g_diagSpanFile.empty() ? g_diagSpanFile
                         : !g_diagFile.empty() ? g_diagFile : g_srcFile;
                if (g_diagSpanLine == d.line &&
                    g_diagSpanCol == d.col) {
                    d.endLine = g_diagSpanEndLine;
                    d.endCol = g_diagSpanEndCol;
                    d.suggestion = g_diagSpanSuggestion;
                }
                g_diagSpanLine = 0;
                g_diagSpanCol = 0;
                g_diagSpanEndLine = 0;
                g_diagSpanEndCol = 0;
                g_diagSpanSuggestion.clear();
                return d;
            }
        }
    }
    d.message = diagnostic;
    return d;
}

namespace {
// Text between the first pair of '...' quotes after `marker`,
// or "" when absent.
std::string diagQuotedAfter(const std::string& msg,
                            const std::string& marker) {
    size_t at = msg.find(marker);
    if (at == std::string::npos) return "";
    size_t open = msg.find('\'', at + marker.size());
    if (open == std::string::npos) return "";
    size_t close = msg.find('\'', open + 1);
    if (close == std::string::npos) return "";
    return msg.substr(open + 1, close - open - 1);
}
bool diagContains(const std::string& msg, const char* needle) {
    return msg.find(needle) != std::string::npos;
}
std::string diagTypeName(const std::string& raw) {
    if (raw == "i32") return "整数";
    if (raw == "i64") return "长整数";
    if (raw == "f64") return "小数";
    if (raw == "f32") return "单精度小数";
    if (raw == "bool") return "逻辑型";
    if (raw == "ptr") return "文本/对象";
    return raw;
}
} // namespace

std::string diagSuggestionFor(const DiagEntry& d) {
    if (!d.suggestion.empty()) return d.suggestion;
    const std::string& msg = d.message;
    // Producer already computed a nearest name.
    {
        std::string near = diagQuotedAfter(msg, "did you mean");
        if (!near.empty())
            return "你是不是想写「" + near + "」？";
    }
    // Unresolved references (TD-F-301 notes and strict errors).
    if (diagContains(msg, "unresolved type")) {
        std::string name = diagQuotedAfter(msg, "unresolved type");
        return "检查类型名" +
               (name.empty() ? std::string()
                             : "「" + name + "」") +
               "的拼写；若是基本库/绳包类型，确认绳包已加载且该类在工程内。";
    }
    if (diagContains(msg, "unresolved call")) {
        std::string name = diagQuotedAfter(msg, "unresolved call");
        return "检查方法名" +
               (name.empty() ? std::string()
                             : "「" + name + "」") +
               "的拼写与参数个数；确认所属类已定义或绳包已加载。";
    }
    if (diagContains(msg, "unresolved name") ||
        diagContains(msg, "unresolved field")) {
        std::string name = diagQuotedAfter(msg, "unresolved");
        return "检查名字" +
               (name.empty() ? std::string()
                             : "「" + name + "」") +
               "的拼写，或先声明再使用。";
    }
    if (d.code == "TD-F-301" || diagContains(msg, "TD-F-301"))
        return "检查拼写；若是基本库/绳包符号，确认绳包已加载。";
    // Syntax: 期望X，遇到“Y” / 未闭合，缺少Z.
    if (msg.rfind("期望", 0) == 0) {
        size_t split = msg.find("，遇到");
        if (split != std::string::npos && split > 6) {
            std::string want = msg.substr(6, split - 6);
            return "在此处补上「" + want +
                   "」，或检查上一行是否缺少「" + want + "」。";
        }
    }
    // Unfinished expression: 表达式没有结束：「+」后缺少操作数
    // (t_parser checkOperandAfter). The fix is deleting the
    // trailing operator or supplying the missing value/type.
    if (diagContains(msg, "后缺少操作数") ||
        diagContains(msg, "后缺少类型名") ||
        diagContains(msg, "后缺少参数")) {
        std::string op;
        size_t open = msg.find("「");
        size_t close = open == std::string::npos
                           ? std::string::npos
                           : msg.find("」", open + 3);
        if (open != std::string::npos &&
            close != std::string::npos)
            op = msg.substr(open + 3, close - (open + 3));
        bool typeSlot = diagContains(msg, "后缺少类型名");
        bool argSlot = diagContains(msg, "后缺少参数");
        const char* fill =
            typeSlot ? "类型名。" : argSlot ? "参数。" : "要运算的值。";
        if (!op.empty())
            return "删除行尾的「" + op + "」，或在「" + op +
                   "」后补上" + fill;
        return std::string("删除该运算符，或在其后补上") + fill;
    }
    {
        size_t at = msg.find("缺少");
        if (at != std::string::npos &&
            (diagContains(msg, "未闭合") ||
             d.code == "TD-F-201")) {
            std::string want = msg.substr(at + 6);
            size_t first = want.find_first_not_of(" \t");
            if (first != std::string::npos) want = want.substr(first);
            if (!want.empty() && want.size() <= 24)
                return "补上「" + want + "」以闭合。";
        }
    }
    // Type mismatch: expected A, got B.
    if (diagContains(msg, "type mismatch")) {
        size_t e = msg.find("expected ");
        size_t g = msg.find(", got ");
        if (e != std::string::npos && g != std::string::npos &&
            g > e + 9) {
            std::string want =
                diagTypeName(msg.substr(e + 9, g - e - 9));
            std::string got = diagTypeName(msg.substr(g + 6));
            return "此处需要「" + want + "」类型的值，实际是「" +
                   got + "」；改值或改声明类型。";
        }
        return "检查此处值的类型与声明是否一致。";
    }
    if (diagContains(msg, "needs a dynamic linker"))
        return "改用 build-t --linux 或 --so 档；静态档与安卓载体不支持 @外部函数/@外部变量导入。";
    if (diagContains(msg, "无法读取文件") ||
        diagContains(msg, "cannot open input") ||
        diagContains(msg, "missing source"))
        return "检查文件路径是否存在、拼写是否正确。";
    if (diagContains(msg, "Linux 基本库 not found"))
        return "确认工程内有 绳包/Linux基本库/源代码/，或在含 stdlib-t-linux/ 的目录下运行。";
    if (diagContains(msg, "command failed with exit code 2"))
        return "查看上方文本诊断；多为参数用法错误，可加 --help 查看用法。";
    if (diagContains(msg, "暂不支持"))
        return "该形态暂不支持；查看 stdlib-t-linux/README.md 偏差表是否有替代写法。";
    if (diagContains(msg, "unknown variable") ||
        diagContains(msg, "call to undeclared function"))
        return "检查名字拼写，或先声明再使用。";
    // Broader coverage (2026-12-21): common producer shapes that
    // previously emitted suggestion=null.
    if (diagContains(msg, "duplicate") || diagContains(msg, "重复") ||
        diagContains(msg, "already defined") ||
        diagContains(msg, "redefinition"))
        return "同名定义重复；删掉其中一处，或改名区分。";
    if (diagContains(msg, "placeholder") || diagContains(msg, "占位"))
        return "该 API 无真实现（占位）；换用基本库已有方法，或补依赖库后重试。";
    if (diagContains(msg, "unresolved external") ||
        diagContains(msg, "undefined function symbol") ||
        diagContains(msg, "undefined symbol"))
        return "外部符号无定义；确认依赖库已通过 --dependency 传入，或该方法在基本库中存在。";
    if (diagContains(msg, "argument count") ||
        diagContains(msg, "wrong number of arguments") ||
        diagContains(msg, "参数个数"))
        return "参数个数不对；对照方法签名增删参数。";
    if (diagContains(msg, "return type") || diagContains(msg, "返回值"))
        return "返回值与声明不一致；改返回值或改方法声明的返回类型。";
    if (diagContains(msg, "not a .t file") || diagContains(msg, "不是 .t"))
        return "输入须是 .t 文件；检查文件后缀与路径。";
    if (diagContains(msg, "--package") || diagContains(msg, "package name"))
        return "包名须是点分标识符，如 com.example.app。";
    if (diagContains(msg, "--icon") || diagContains(msg, "icon"))
        return "图标须是存在的 PNG 文件；检查 --icon 路径。";
    if (diagContains(msg, "--define"))
        return "--define 形如 NAME 或 NAME=VALUE，名字须是标识符。";
    if (diagContains(msg, "cannot read") || diagContains(msg, "cannot open") ||
        diagContains(msg, "no such file") || diagContains(msg, "not found"))
        return "检查文件路径是否存在、拼写是否正确，绳包/依赖是否已加载。";
    if (diagContains(msg, "usage:") || diagContains(msg, "unknown option") ||
        diagContains(msg, "requires an argument") ||
        diagContains(msg, "requires NAME"))
        return "参数用法错误；加 --help 查看该命令用法。";
    if (diagContains(msg, "index out of") || diagContains(msg, "越界"))
        return "下标越界；先检查长度/个数再取成员。";
    if (diagContains(msg, "division by zero") || diagContains(msg, "除以零"))
        return "除数不能为零；先判零再除。";
    if (diagContains(msg, "not supported") || diagContains(msg, "unsupported"))
        return "该形态暂不支持；查看对应基本库 README 偏差表是否有替代写法。";
    if (d.code.rfind("TD-F-", 0) == 0)
        return "对照报错位置检查语法与名字拼写；基本库符号须确认绳包已加载。";
    if (d.level == "error")
        return "对照报错位置与上方文本诊断修改；不确定时加 --help 查看用法。";
    return "";
}

std::string diagMessageZh(const std::string& msg) {
    auto rep = [](std::string m, const char* from, const char* to) {
        size_t at = 0;
        while ((at = m.find(from, at)) != std::string::npos) {
            m.replace(at, std::string(from).size(), to);
            at += std::string(to).size();
        }
        return m;
    };
    std::string m = msg;
    m = rep(m, "type mismatch", "类型不匹配");
    m = rep(m, "unresolved type", "未解析的类型");
    m = rep(m, "unresolved call", "未解析的调用");
    m = rep(m, "unresolved name", "未解析的名字");
    m = rep(m, "unresolved field", "未解析的字段");
    m = rep(m, "unresolved external", "未解析的外部符号");
    m = rep(m, "expected ", "期望 ");
    m = rep(m, ", got ", "，实际是 ");
    m = rep(m, "unknown variable", "未知变量");
    m = rep(m, "call to undeclared function", "调用未声明的函数");
    m = rep(m, "duplicate", "重复定义");
    m = rep(m, "already defined", "已定义");
    m = rep(m, "cannot read", "无法读取");
    m = rep(m, "cannot open", "无法打开");
    m = rep(m, "not found", "未找到");
    m = rep(m, "not supported", "暂不支持");
    m = rep(m, "unsupported", "不支持");
    m = rep(m, "placeholder", "占位");
    m = rep(m, "cross-file reference, placeholder lowered",
            "跨文件引用，已按占位降级");
    m = rep(m, "command failed with exit code 2", "命令以退出码 2 失败");
    m = rep(m, "needs a dynamic linker", "需要动态链接器");
    m = rep(m, "return type", "返回类型");
    m = rep(m, "argument count", "参数个数");
    m = rep(m, "index out of range", "下标越界");
    m = rep(m, "division by zero", "除以零");
    return m;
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

std::string nearestDeclared(const std::string& want,const FlatStrMap<size_t>& names){
    // Error path only: sort the hash table's keys so the
    // suggestion tie-break matches the old sorted-map order.
    std::vector<std::string> cands;
    cands.reserve(names.size());
    for(const auto& sl:names.slots)if(sl.used)cands.emplace_back(sl.key);
    std::sort(cands.begin(),cands.end());
    return nearestFrom(want,cands);
}

std::map<std::string,std::string> g_buildDeps;

std::set<std::string> g_cnEmittedFieldAccesses;

} // namespace aster
