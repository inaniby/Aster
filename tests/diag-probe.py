#!/usr/bin/env python3
"""DIAG probe v4 (diag-cache sharing): instrument a shadow copy of the src/ tree.

Instruments cnLoadDiagnosticLines (calls, hit/miss, stat/copy/read/split/store
microseconds, lines/bytes) and cnSetDiagnosticFile / cnNoteDiagnosticFile
(call counts, early-return vs real switch). A file-scope static object's
destructor prints one DIAGPROBE line per process (pid included) to stderr at
exit, so forked TU workers each report their own counters.

Usage: diag-probe.py <shadow-dir>  (instruments shadow/src in place)
"""
import os
import sys

SHADOW = sys.argv[1]
COMMON = os.path.join(SHADOW, "src", "common", "common.cpp")
HEADER = os.path.join(SHADOW, "src", "common", "common.h")
CLI = os.path.join(SHADOW, "src", "cli", "cli.cpp")
s = open(COMMON).read()
s = "#include <fcntl.h>  // DIAGPROBE\n" + s

OLD_LOAD = """void cnLoadDiagnosticLines(const std::string& path) {
    g_diagFile = path;
    cnClearDiagLines();"""

NEW_LOAD = """// ---- DIAGPROBE (scratch-only instrumentation, never committed) ----
static long long dgLoadCalls = 0, dgHits = 0, dgMisses = 0;
static long long dgSetCalls = 0, dgSetEarly = 0, dgSetSwitch = 0, dgNoteCalls = 0;
static long long dgStatUs = 0, dgCopyUs = 0, dgReadUs = 0, dgSplitUs = 0, dgStoreUs = 0, dgTotalUs = 0;
static long long dgClearUs = 0, dgFindUs = 0;
static long long dgHitLines = 0, dgMissLines = 0, dgMissBytes = 0;
static std::map<std::string, long long> dgMissByPath;
static long long dgUs(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - t0).count();
}
// Parallel workers redirect stderr to /dev/null and leave via ::_exit(),
// so static destructors never run there: dump one line per process to a
// file (DIAGPROBE_FILE env, O_APPEND) instead. Called from the destructor
// (serial/parent/daemon-stop) and from the runTuJobs worker branch.
void dgDumpToFile() {
    const char* f = std::getenv("DIAGPROBE_FILE");
    if (!f || !*f) return;
    char buf[1024];
    const int n = std::snprintf(buf, sizeof(buf), "DIAGPROBE pid=%lld ppid=%lld loadCalls=%lld hits=%lld misses=%lld distinctMissPaths=%llu setCalls=%lld setEarly=%lld setSwitch=%lld noteCalls=%lld totalUs=%lld statUs=%lld copyUs=%lld readUs=%lld splitUs=%lld storeUs=%lld hitLines=%lld missLines=%lld missBytes=%lld clearUs=%lld findUs=%lld\\n",
        (long long)::getpid(), (long long)::getppid(), dgLoadCalls, dgHits, dgMisses,
        (unsigned long long)dgMissByPath.size(), dgSetCalls, dgSetEarly, dgSetSwitch,
        dgNoteCalls, dgTotalUs, dgStatUs, dgCopyUs, dgReadUs, dgSplitUs, dgStoreUs,
        dgHitLines, dgMissLines, dgMissBytes, dgClearUs, dgFindUs);
    if (n <= 0) return;
    const int fd = ::open(f, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    const char* p = buf; long left = n;
    while (left > 0) { const ssize_t w = ::write(fd, p, (size_t)left); if (w <= 0) break; p += w; left -= w; }
    ::close(fd);
}
void cnLoadDiagnosticLines(const std::string& path) {
    const auto dgT0 = std::chrono::steady_clock::now();
    ++dgLoadCalls;
    g_diagFile = path;
    { const auto dgClearT0 = std::chrono::steady_clock::now();
      cnClearDiagLines();
      dgClearUs += dgUs(dgClearT0); }"""

assert s.count(OLD_LOAD) == 1, f"load anchor count {s.count(OLD_LOAD)}"
s = s.replace(OLD_LOAD, NEW_LOAD)

OLD_STAT = """    std::error_code diagEc;
    const uint64_t diagSize = std::filesystem::file_size(path, diagEc);
    const auto diagMtime = std::filesystem::last_write_time(path, diagEc);"""
NEW_STAT = """    std::error_code diagEc;
    const auto dgStatT0 = std::chrono::steady_clock::now();
    const uint64_t diagSize = std::filesystem::file_size(path, diagEc);
    const auto diagMtime = std::filesystem::last_write_time(path, diagEc);
    dgStatUs += dgUs(dgStatT0);"""
assert s.count(OLD_STAT) == 1
s = s.replace(OLD_STAT, NEW_STAT)

OLD_HIT = """        if (it != diagCache.end() && it->second.size == diagSize && it->second.mtime == diagMtime) {
            g_diagLinesPtr = &it->second.lines;
            diagHit = true;
        }"""
NEW_HIT = """        if (it != diagCache.end() && it->second.size == diagSize && it->second.mtime == diagMtime) {
            const auto dgCopyT0 = std::chrono::steady_clock::now();
            g_diagLinesPtr = &it->second.lines;
            dgCopyUs += dgUs(dgCopyT0);
            dgHitLines += (long long)it->second.lines.size();
            ++dgHits;
            diagHit = true;
        }"""
assert s.count(OLD_HIT) == 1
s = s.replace(OLD_HIT, NEW_HIT)

OLD_READ = """    if (!diagHit) {
        std::string diagText;
        try { diagText = readFile(path); } catch (const Error&) { diagText.clear(); }
        if (!diagText.empty() || !diagEc) {
            std::vector<std::string> diagLines;
            std::string cur;
            for (char ch : diagText) {
                if (ch == '\\n') { diagLines.push_back(std::move(cur)); cur.clear(); }
                else if (ch != '\\r') cur.push_back(ch);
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
}"""
NEW_READ = """    if (!diagHit) {
        ++dgMisses;
        dgMissByPath[path]++;
        std::string diagText;
        const auto dgReadT0 = std::chrono::steady_clock::now();
        try { diagText = readFile(path); } catch (const Error&) { diagText.clear(); }
        dgReadUs += dgUs(dgReadT0);
        dgMissBytes += (long long)diagText.size();
        if (!diagText.empty() || !diagEc) {
            const auto dgSplitT0 = std::chrono::steady_clock::now();
            std::vector<std::string> diagLines;
            std::string cur;
            for (char ch : diagText) {
                if (ch == '\\n') { diagLines.push_back(std::move(cur)); cur.clear(); }
                else if (ch != '\\r') cur.push_back(ch);
            }
            diagLines.push_back(std::move(cur));
            dgSplitUs += dgUs(dgSplitT0);
            dgMissLines += (long long)diagLines.size();
            {
                const auto dgStoreT0 = std::chrono::steady_clock::now();
                if (!diagEc) {
                    diagCache[path] = DiagCacheEntry{diagSize, diagMtime, std::move(diagLines)};
                    g_diagLinesPtr = &diagCache[path].lines;
                } else {
                    g_diagLinesOwned = std::move(diagLines);
                    g_diagLinesPtr = &g_diagLinesOwned;
                }
                dgStoreUs += dgUs(dgStoreT0);
            }
        }
    }
    dgTotalUs += dgUs(dgT0);
}"""
assert s.count(OLD_READ) == 1
s = s.replace(OLD_READ, NEW_READ)

OLD_NOTE = """void cnNoteDiagnosticFile(const std::string& path) {
    if (path.empty() || !g_diagFile.empty()) return;
    cnLoadDiagnosticLines(path);
}"""
NEW_NOTE = """void cnNoteDiagnosticFile(const std::string& path) {
    ++dgNoteCalls;
    if (path.empty() || !g_diagFile.empty()) return;
    cnLoadDiagnosticLines(path);
}"""
assert s.count(OLD_NOTE) == 1
s = s.replace(OLD_NOTE, NEW_NOTE)

OLD_SET = """void cnSetDiagnosticFile(const std::string& path) {
    if (path.empty() || path == g_diagFile) return;
    cnLoadDiagnosticLines(path);
}"""
NEW_SET = """void cnSetDiagnosticFile(const std::string& path) {
    ++dgSetCalls;
    if (path.empty() || path == g_diagFile) { ++dgSetEarly; return; }
    ++dgSetSwitch;
    cnLoadDiagnosticLines(path);
}
struct DiagProbeDump {
    ~DiagProbeDump() {
        dgDumpToFile();
        std::fprintf(stderr, "DIAGPROBE pid=%lld loadCalls=%lld hits=%lld misses=%lld distinctMissPaths=%llu setCalls=%lld setEarly=%lld setSwitch=%lld noteCalls=%lld totalUs=%lld statUs=%lld copyUs=%lld readUs=%lld splitUs=%lld storeUs=%lld hitLines=%lld missLines=%lld missBytes=%lld clearUs=%lld findUs=%lld\\n",
            (long long)::getpid(), dgLoadCalls, dgHits, dgMisses,
            (unsigned long long)dgMissByPath.size(), dgSetCalls, dgSetEarly, dgSetSwitch,
            dgNoteCalls, dgTotalUs, dgStatUs, dgCopyUs, dgReadUs, dgSplitUs, dgStoreUs,
            dgHitLines, dgMissLines, dgMissBytes, dgClearUs, dgFindUs);
    }
};
static DiagProbeDump g_diagProbeDump;"""
assert s.count(OLD_SET) == 1
s = s.replace(OLD_SET, NEW_SET)

# Workers leave via ::_exit() (destructors never run) with stderr on
# /dev/null: dump the probe line to the file right before exiting.
OLD_WORKER_EXIT = """            const std::string framed = tuSerializeResult(r);
            tuWriteAll(pfd[1], framed.data(), framed.size());
            ::close(pfd[1]);
            ::_exit(exitCode);"""
NEW_WORKER_EXIT = """            const std::string framed = tuSerializeResult(r);
            tuWriteAll(pfd[1], framed.data(), framed.size());
            ::close(pfd[1]);
            dgDumpToFile();  // DIAGPROBE: workers _exit, no destructor runs
            ::_exit(exitCode);"""
cli = open(CLI).read()
assert cli.count(OLD_WORKER_EXIT) == 1, f"worker exit anchor count {cli.count(OLD_WORKER_EXIT)}"
cli = cli.replace(OLD_WORKER_EXIT, NEW_WORKER_EXIT)
open(CLI, "w").write(cli)

OLD_FIND = """    if (!diagEc) {
        const auto it = diagCache.find(path);"""
NEW_FIND = """    if (!diagEc) {
        const auto dgFindT0 = std::chrono::steady_clock::now();
        const auto it = diagCache.find(path);
        dgFindUs += dgUs(dgFindT0);"""
assert s.count(OLD_FIND) == 1
s = s.replace(OLD_FIND, NEW_FIND)

open(COMMON, "w").write(s)
h = open(HEADER).read()
anchor = "void cnSetDiagnosticFile(const std::string& path);"
assert h.count(anchor) == 1
h = h.replace(anchor, anchor + "\nvoid dgDumpToFile();  // DIAGPROBE")
open(HEADER, "w").write(h)
print(f"probe shadow instrumented: {SHADOW}")
