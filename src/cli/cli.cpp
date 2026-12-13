// P1 cli: driver helpers moved verbatim out of src/aster.cpp (no semantic
// change). Only `static` was dropped from the moved function definitions
// (they are now declared in cli.h); the tu* pipe helpers lost their
// anonymous-namespace wrapper for the same reason — daemonRunBuildWorker
// in aster.cpp shares tuWriteAll/tuPutU32/tuGetU32, so they are plain
// namespace aster functions declared in cli.h.
#include "cli/cli.h"

#include "common/common.h"  // renderError

#include <cerrno>
#include <fcntl.h>     // open/O_WRONLY for the runTuJobs worker
#include <iostream>    // std::cout.flush() in runTuJobs
#include <stdexcept>   // std::exception in runTuJobs
#include <sys/types.h> // pid_t, ssize_t
#include <sys/wait.h>  // waitpid, WIFEXITED, WEXITSTATUS
#include <unistd.h>    // pipe/fork/close/read/write/dup2/_exit/sysconf

namespace aster {

// CLI numbers are plain decimal and must fit the field they configure. atoi
// would read "12x" as 12, accept "-1", and wrap values above INT_MAX, so an
// option that silently becomes a different number is rejected instead.
bool parseCliUInt(const char* s, uint64_t max, uint64_t& out) {
    if (!s || !*s) return false;
    uint64_t v = 0;
    for (const char* p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        const uint64_t d = (uint64_t)(*p - '0');
        if (v > (max - d) / 10) return false;
        v = v * 10 + d;
    }
    out = v;
    return true;
}

std::string canonicalCliCommand(const std::string& command) {
    struct Alias { const char* spelling; const char* canonical; };
    static const Alias aliases[] = {
        {"帮助", "help"}, {"-h", "help"}, {"--help", "help"},
        {"format", "fmt"}, {"格式化源码", "fmt"}, {"格式化", "fmt"},
        {"新建", "new"},
        {"添加源码", "add"},
        {"依赖", "deps"},
        {"打包", "pack"},
        {"补全", "complete"},
        {"包", "pkg"},
        {"构建项目", "build"},
        {"运行", "run"},
        {"测试", "test"},
        {"环境检查", "doctor"},
        {"编译双语对象", "build-cn-obj"},
        {"编译对象", "build-obj"},
        {"构建可执行文件", "build-elf"},
        {"构建PIE", "build-pie"},
        {"编译共享库", "build-so"},
        {"构建APK", "build-apk"},
        {"服务", "serve"},
        {"诊断", "diagnose"},
        {"诊断结绳", "diagnose-t"},
        {"降解结绳", "lower-t"},
        {"构建结绳", "build-t"},
        {"构建结绳APK", "build-t-apk"},
        {"验证结绳APK", "verify-t-apk"},
        {"编译Java", "build-java-dex"},
        {"链接可执行文件", "link-obj"},
        {"链接PIE", "link-pie"},
        {"链接共享库", "link-so"},
        {"生成密钥", "keygen"},
        {"验证APK", "verify-apk"},
    };
    for (const auto& alias : aliases)
        if (command == alias.spelling) return alias.canonical;
    return command;
}

// Default worker count: online CPUs, clamped to [1, 32]. Deliberately
// not capped at the phone's 8: a many-core host building a big project
// wants more, and --jobs 1 restores the serial build as the escape hatch.
unsigned defaultJobsCount() {
    const long n = ::sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 1) return 1;
    if (n > 32) return 32;
    return (unsigned)n;
}

bool parseJobsValue(const char* s, unsigned& out) {
    uint64_t v = 0;
    if (!parseCliUInt(s, 64, v) || v < 1) return false;
    out = (unsigned)v;
    return true;
}

// One framed record over a pipe: u32 LE payload length, then the payload.
// Payload fields are length-prefixed so paths may contain any byte.
bool tuWriteAll(int fd, const char* data, size_t len) {
    while (len > 0) {
        const ssize_t n = ::write(fd, data, len);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) return false;
        data += n; len -= (size_t)n;
    }
    return true;
}
bool tuReadAll(int fd, char* data, size_t len) {
    while (len > 0) {
        const ssize_t n = ::read(fd, data, len);
        if (n < 0) { if (errno == EINTR) continue; return false; }
        if (n == 0) return false;
        data += n; len -= (size_t)n;
    }
    return true;
}
void tuPutU32(std::string& out, uint32_t v) {
    out.push_back((char)(v & 0xFF)); out.push_back((char)((v >> 8) & 0xFF));
    out.push_back((char)((v >> 16) & 0xFF)); out.push_back((char)((v >> 24) & 0xFF));
}
void tuPutField(std::string& out, const std::string& s) {
    tuPutU32(out, (uint32_t)s.size());
    out += s;
}
uint32_t tuGetU32(const char* p) {
    return (uint32_t)(unsigned char)p[0] | ((uint32_t)(unsigned char)p[1] << 8) |
        ((uint32_t)(unsigned char)p[2] << 16) | ((uint32_t)(unsigned char)p[3] << 24);
}
std::string tuSerializeResult(const TuWorkResult& r) {
    std::string payload;
    tuPutField(payload, r.objPath);
    payload.push_back(r.compiled ? '1' : '0');
    std::string ms = std::to_string(r.ms);
    tuPutField(payload, ms);
    tuPutField(payload, r.error);
    tuPutField(payload, r.objHash);
    tuPutField(payload, r.declRefs);
    std::string framed;
    tuPutU32(framed, (uint32_t)payload.size());
    framed += payload;
    return framed;
}
// Returns false when the record is missing, truncated or absurd (>1 MiB).
bool tuParseResult(const std::string& payload, TuWorkResult& r) {
    size_t off = 0;
    auto getField = [&](std::string& s) -> bool {
        if (payload.size() - off < 4) return false;
        const uint32_t len = tuGetU32(payload.data() + off);
        off += 4;
        if (len > payload.size() - off) return false;
        s.assign(payload.data() + off, len);
        off += len;
        return true;
    };
    if (!getField(r.objPath)) return false;
    if (off >= payload.size()) return false;
    r.compiled = payload[off++] == '1';
    std::string ms;
    if (!getField(ms)) return false;
    try { r.ms = std::stoll(ms); } catch (...) { return false; }
    if (!getField(r.error)) return false;
    // Phase 0: the objHash field is trailing, so a record without it (an
    // older worker, or a truncated frame) still parses — objHash stays "".
    if (off < payload.size() && !getField(r.objHash)) return false;
    // Phase 2: same trailing rule for declRefs.
    if (off < payload.size() && !getField(r.declRefs)) return false;
    return off == payload.size();
}

// Run jobs[i]() in forked workers, at most jobsCount at a time. onResult
// is called in the parent, in source order, as results arrive. Returns
// false when any TU failed; firstError then holds the first failure in
// source order (rendered diagnostic text, or a worker-failure line).
// names[i] names jobs[i]'s source for the worker-failure line.
bool runTuJobs(const std::vector<std::function<TuWorkResult()>>& jobs,
                      unsigned jobsCount,
                      const std::function<void(size_t, const TuWorkResult&)>& onResult,
                      std::string& firstError,
                      const std::vector<std::string>& names) {
    const size_t n = jobs.size();
    if (n == 0) return true;
    if (jobsCount < 1) jobsCount = 1;
    if (jobsCount > n) jobsCount = (unsigned)n;
    if (jobsCount == 1) {
        for (size_t i = 0; i < n; ++i) {
            try {
                onResult(i, jobs[i]());
            } catch (const std::exception& e) {
                firstError = renderError(e.what());
                return false;
            } catch (...) {
                firstError = "aster: error: unknown error compiling " + names[i] + "\n";
                return false;
            }
        }
        return true;
    }
    std::cout.flush();
    std::vector<TuWorkResult> results(n);
    std::vector<char> haveResult(n, 0);
    struct Slot { pid_t pid = -1; size_t index = 0; int readFd = -1; };
    std::vector<Slot> slots(jobsCount);
    std::vector<char> slotBusy(jobsCount, 0);
    size_t next = 0, delivered = 0;
    auto spawn = [&](size_t idx, size_t slot) -> bool {
        int pfd[2];
        if (::pipe(pfd) != 0) return false;
        std::cout.flush();
        const pid_t pid = ::fork();
        if (pid < 0) { ::close(pfd[0]); ::close(pfd[1]); return false; }
        if (pid == 0) {
            // Worker: only the write end survives; stdout/stderr go to
            // /dev/null so nothing the TU compile prints can interleave
            // with the parent's output (diagnostics travel in the record).
            ::close(pfd[0]);
            for (size_t s = 0; s < slots.size(); ++s)
                if (slotBusy[s] && slots[s].readFd >= 0) ::close(slots[s].readFd);
            const int devNull = ::open("/dev/null", O_WRONLY);
            if (devNull >= 0) { ::dup2(devNull, 1); ::dup2(devNull, 2); if (devNull > 2) ::close(devNull); }
            TuWorkResult r;
            int exitCode = 0;
            try {
                r = jobs[idx]();
            } catch (const std::exception& e) {
                r.error = renderError(e.what());
                exitCode = 1;
            } catch (...) {
                r.error = "aster: error: unknown error compiling " + names[idx] + "\n";
                exitCode = 1;
            }
            const std::string framed = tuSerializeResult(r);
            tuWriteAll(pfd[1], framed.data(), framed.size());
            ::close(pfd[1]);
            ::_exit(exitCode);
        }
        ::close(pfd[1]);
        slots[slot].pid = pid;
        slots[slot].index = idx;
        slots[slot].readFd = pfd[0];
        slotBusy[slot] = 1;
        return true;
    };
    // Fill the slots; a spawn failure falls back to running that TU inline
    // in the parent (slow but correct — the build still finishes).
    for (size_t s = 0; s < slots.size() && next < n; ++s, ++next) {
        if (!spawn(next, s)) {
            try { results[next] = jobs[next](); }
            catch (const std::exception& e) { results[next].error = renderError(e.what()); }
            catch (...) { results[next].error = "aster: error: unknown error compiling " + names[next] + "\n"; }
            haveResult[next] = 1;
            slotBusy[s] = 0;
            slots[s].pid = -1;
        }
    }
    size_t inFlight = 0;
    for (size_t s = 0; s < slots.size(); ++s) if (slotBusy[s]) ++inFlight;
    while (delivered < n) {
        // Deliver every in-order result already in hand.
        while (delivered < n && haveResult[delivered]) {
            if (firstError.empty() && !results[delivered].error.empty())
                firstError = results[delivered].error;
            onResult(delivered, results[delivered]);
            ++delivered;
        }
        if (delivered >= n) break;
        if (inFlight == 0) break; // nothing left running; remaining results are inline-done
        int status = 0;
        const pid_t done = ::waitpid(-1, &status, 0);
        if (done < 0) { if (errno == EINTR) continue; break; }
        size_t slot = slots.size();
        for (size_t s = 0; s < slots.size(); ++s)
            if (slotBusy[s] && slots[s].pid == done) { slot = s; break; }
        if (slot == slots.size()) continue;
        const size_t idx = slots[slot].index;
        const int fd = slots[slot].readFd;
        TuWorkResult r;
        bool ok = false;
        char lenBuf[4];
        if (tuReadAll(fd, lenBuf, 4)) {
            const uint32_t len = tuGetU32(lenBuf);
            if (len <= 1024 * 1024) {
                std::string payload(len, '\0');
                if (tuReadAll(fd, payload.data(), len)) ok = tuParseResult(payload, r);
            }
        }
        ::close(fd);
        slots[slot].readFd = -1;
        slotBusy[slot] = 0;
        --inFlight;
        if (!ok) {
            r.error = "aster: error: compilation worker for " + names[idx] +
                " died unexpectedly (no result reported)\n";
        } else if (r.error.empty() && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
            r.error = "aster: error: compilation worker for " + names[idx] +
                " exited abnormally\n";
        }
        results[idx] = std::move(r);
        haveResult[idx] = 1;
        if (next < n) {
            if (!spawn(next, slot)) {
                try { results[next] = jobs[next](); }
                catch (const std::exception& e) { results[next].error = renderError(e.what()); }
                catch (...) { results[next].error = "aster: error: unknown error compiling " + names[next] + "\n"; }
                haveResult[next] = 1;
            } else {
                ++inFlight;
            }
            ++next;
        }
    }
    while (delivered < n && haveResult[delivered]) {
        if (firstError.empty() && !results[delivered].error.empty())
            firstError = results[delivered].error;
        onResult(delivered, results[delivered]);
        ++delivered;
    }
    return firstError.empty();
}

} // namespace aster
