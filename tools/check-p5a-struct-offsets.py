#!/usr/bin/env python3
"""P5a #2: struct field-offset verification, derived independently.

Three sides, no shared table of numbers:
  * Aster side: a generated probe .ast including
    src/runtime/p5a_bindings.ast; compiled to a .so, run under
    qemu-aarch64, prints sizeof + every field offset from the
    Aster layout itself (&s.field - &s).
  * NDK side (external structs): a generated C probe including the
    real NDK headers, cross-compiled with the NDK clang to
    assembly; the offsetof/sizeof constants are read out of the
    .quad directives the compiler emitted.
  * td_runtime side (internal structs): the struct definitions are
    extracted verbatim from td_runtime.h/td_runtime.c (read-only
    reference tree) and compiled the same way with the NDK clang (bionic
    headers; glibc pthread sizes differ), so the numbers come from the actual C definitions,
    not a hand copy.

Usage: check-p5a-struct-offsets.py <aster-binary> <workdir>
Env:   NDK_DIR (default ~/workspace/aster-tiecode-plugin/tools/ndk)
       TD_RUNTIME_DIR (default ~/workspace/projects/TieDirect/src/runtime)
Exit 0 iff every size/offset matches; prints the full table.
"""
import os, re, subprocess, sys

# (aster struct, C struct, [(aster field, C field), ...], side)
# side: "ndk" = NDK headers, "td" = extracted td_runtime definitions.
STRUCTS = [
    ("P5aTimespec", "struct timespec",
     [("tv_sec", "tv_sec"), ("tv_nsec", "tv_nsec")], "ndk"),
    ("P5aTm", "struct tm",
     [(f, f) for f in ("tm_sec tm_min tm_hour tm_mday tm_mon tm_year "
                       "tm_wday tm_yday tm_isdst tm_gmtoff tm_zone").split()], "ndk"),
    ("P5aPthreadMutex", "pthread_mutex_t", [], "ndk"),
    ("P5aPthreadCond", "pthread_cond_t", [], "ndk"),
    ("P5aARect", "ARect",
     [(f, f) for f in "left top right bottom".split()], "ndk"),
    ("P5aNativeWindowBuffer", "ANativeWindow_Buffer",
     [(f, f) for f in "width height stride format bits reserved".split()], "ndk"),
    ("P5aNativeActivityCallbacks", "ANativeActivityCallbacks",
     [(f, f) for f in ("onStart onResume onSaveInstanceState onPause onStop "
                       "onDestroy onWindowFocusChanged onNativeWindowCreated "
                       "onNativeWindowResized onNativeWindowRedrawNeeded "
                       "onNativeWindowDestroyed onInputQueueCreated "
                       "onInputQueueDestroyed onContentRectChanged "
                       "onConfigurationChanged onLowMemory").split()], "ndk"),
    ("P5aNativeActivity", "ANativeActivity",
     [(f, f) for f in ("callbacks vm env clazz internalDataPath "
                       "externalDataPath sdkVersion instance assetManager "
                       "obbPath").split()], "ndk"),
    ("P5aJniNativeMethod", "JNINativeMethod",
     [("name", "name"), ("signature", "signature"), ("fnPtr", "fnPtr")], "ndk"),
    ("P5aJavaVMAttachArgs", "JavaVMAttachArgs",
     [(f, f) for f in "version name group".split()], "ndk"),
    ("P5aTdString", "TdString",
     [(f, f) for f in "vtable len data".split()], "td"),
    ("P5aTdArray", "TdArray",
     [(f, f) for f in "vtable len".split()], "td"),
    ("P5aTdStringEntry", "TdStringEntry",
     [(f, f) for f in "data len".split()], "td"),
    ("P5aTdExceptionMapping", "TdExceptionMapping",
     [(f, f) for f in "binary_name code".split()], "td"),
    ("P5aTdJsMethodEntry", "TdJsMethodEntry",
     [(f, f) for f in "class_name method_name signature fn_ptr".split()], "td"),
    ("P5aTdEventEntry", "TdEventEntry",
     [(f, f) for f in "handle class_name class_len event_no fn_ptr seq".split()], "td"),
    ("P5aTdJniCacheItem", "TdJniCacheItem",
     [(f, f) for f in "class_name method_name descriptor is_static".split()], "td"),
    ("P5aTdRequestEntry", "TdRequestEntry",
     [(f, f) for f in "in_use kind code handle event_no".split()], "td"),
    ("P5aTdReceiverEntry", "TdReceiverEntry",
     [(f, f) for f in "in_use handle event_no action".split()], "td"),
    ("P5aTdWaiterNode", "TdWaiterNode",
     [(f, f) for f in "waiter next".split()], "td"),
    ("P5aTdResumeNode", "TdResumeNode",
     [(f, f) for f in "task next".split()], "td"),
    ("P5aTdDedicatedChan", "TdDedicatedChan",
     [(f, f) for f in "thread started exited lock cond head tail".split()], "td"),
    ("P5aTdTask", "struct TdTask",
     [(f, f) for f in ("state err_code err_msg result_bits frame entry "
                       "home_sched dedicated awaiting waiters ded group "
                       "registry_handle registry_registered bridge_registered "
                       "suspended").split()], "td"),
    ("P5aTdTaskRegistryEntry", "TdTaskRegistryEntry",
     [(f, f) for f in "handle task in_use".split()], "td"),
    ("P5aTdBridgeEntry", "TdBridgeEntry",
     [(f, f) for f in ("handle event_no filter filter_int task result_kind "
                       "success_event alt_success_event fail_event in_use").split()], "td"),
    ("P5aTdBridgeSnapshot", "TdBridgeSnapshot",
     [(f, f) for f in "task result_kind table_index is_fail is_alt_success".split()], "td"),
    ("P5aTdTimerEntry", "TdTimerEntry",
     [(f, f) for f in "in_use task deadline".split()], "td"),
    ("P5aTdPoolWorker", "TdPoolWorker",
     [(f, f) for f in "thread started stop lock cond head tail".split()], "td"),
    ("P5aTdTaskGroup", "struct TdTaskGroup",
     [(f, f) for f in ("tie_obj members member_count member_cap first_outcome "
                       "first_err_code first_err_msg waiters waiter_count "
                       "waiter_cap next").split()], "td"),
]

def entries(side):
    out = []
    for ast_name, c_name, fields, s in STRUCTS:
        if s != side:
            continue
        out.append((ast_name, "sizeof", f"sizeof({c_name})"))
        for af, cf in fields:
            out.append((ast_name, af, f"offsetof({c_name}, {cf})"))
    return out

def c_probe(side, prelude):
    rows = entries(side)
    body = ",\n".join(f"  (long)({expr})" for _, _, expr in rows)
    return (prelude + "\n#include <stddef.h>\n"
            f"const long p5a_offsets[{len(rows)}] = {{\n{body}\n}};\n")

def asm_constants(path):
    vals = []
    for line in open(path):
        m = re.match(r"\s*\.(?:quad|xword)\s+(-?\d+)\b", line)
        if m:
            vals.append(int(m.group(1)))
    return vals

def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        print("FAIL cmd:", " ".join(cmd), "\n", r.stdout, r.stderr)
        sys.exit(1)
    return r

def main():
    aster, work = os.path.abspath(sys.argv[1]), sys.argv[2]
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    os.makedirs(work, exist_ok=True)
    ndk = os.path.expanduser(os.environ.get(
        "NDK_DIR", "~/workspace/aster-tiecode-plugin/tools/ndk"))
    td_dir = os.path.expanduser(os.environ.get(
        "TD_RUNTIME_DIR", "~/workspace/projects/TieDirect/src/runtime"))

    # ---- C side: NDK headers via NDK clang ----
    clang = os.path.join(ndk, "toolchains/llvm/prebuilt/linux-x86_64/bin/"
                              "aarch64-linux-android24-clang")
    ndk_c = os.path.join(work, "ndk_offsets.c")
    open(ndk_c, "w").write(c_probe("ndk", """
#include <time.h>
#include <pthread.h>
#include <jni.h>
#include <android/rect.h>
#include <android/native_window.h>
#include <android/native_activity.h>
"""))
    run([clang, "-S", "-O1", ndk_c, "-o", os.path.join(work, "ndk_offsets.s")])
    ndk_vals = asm_constants(os.path.join(work, "ndk_offsets.s"))

    # ---- C side: td_runtime definitions extracted verbatim ----
    src = ""
    for fn in ("td_runtime.h", "td_runtime.c"):
        src += open(os.path.join(td_dir, fn)).read() + "\n"
    blocks = []
    for m in re.finditer(r"typedef struct\s*\w*\s*\{.*?\}\s*\w+\s*;", src, re.S):
        blocks.append(m.group(0))
    for m in re.finditer(r"^struct (TdTask|TdTaskGroup) \{.*?^\};", src, re.S | re.M):
        blocks.append(m.group(0))
    # Host stand-ins for ANative* are extracted too but unused here;
    # the NDK side above is their authority. Drop them so the
    # extracted set is only td_runtime's own types.
    blocks = [b for b in blocks if not re.search(
        r"\}\s*(ANativeActivity|ANativeActivityCallbacks|ARect|ANativeWindow_Buffer)\s*;", b)]
    td_c = os.path.join(work, "td_offsets.c")
    open(td_c, "w").write(c_probe("td", """
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>
#include <time.h>
typedef struct TdTask TdTask;
typedef struct TdTaskGroup TdTaskGroup;
""" + "\n".join(blocks)))
    # NDK clang, not host gcc: glibc aarch64 pthread_mutex_t is 48
    # bytes where bionic's is 40, so TdDedicatedChan/TdPoolWorker
    # layout differs by libc. The device (bionic) layout is the one
    # the .ast mirror must match.
    run([clang, "-S", "-O1", td_c,
         "-o", os.path.join(work, "td_offsets.s")])
    td_vals = asm_constants(os.path.join(work, "td_offsets.s"))

    c_vals = {}
    for side, vals in (("ndk", ndk_vals), ("td", td_vals)):
        rows = entries(side)
        if len(vals) != len(rows):
            print(f"FAIL: {side} probe gave {len(vals)} constants, want {len(rows)}")
            sys.exit(1)
        for (ast_name, field, _), v in zip(rows, vals):
            c_vals[(ast_name, field)] = v

    # ---- Aster side: generated probe, run under qemu ----
    lines = ['include "%s/src/runtime/p5a_bindings.ast";' % repo,
             "fn p5a_offsets(out: ptr) : i32 {", "    let i: i32 = 0;"]
    order = []
    for ast_name, _c, fields, _s in STRUCTS:
        lines.append(f"    let s_{ast_name}: {ast_name};")
        lines.append(f"    store_i64(out + i * 8, i64(sizeof({ast_name}))); i = i + 1;")
        order.append((ast_name, "sizeof"))
        for af, _cf in fields:
            addr = f"&s_{ast_name}.{af}"
            if af in ("reserved", "opaque"):
                addr = f"&s_{ast_name}.{af}[0]"
            lines.append(f"    store_i64(out + i * 8, i64({addr}) - i64(&s_{ast_name})); i = i + 1;")
            order.append((ast_name, af))
    lines.append("    return i;\n}")
    probe_ast = os.path.join(work, "p5a_offsets.ast")
    open(probe_ast, "w").write("\n".join(lines) + "\n")
    run([aster, "build-so", probe_ast, "-o", os.path.join(work, "libp5a_offsets.so"),
         "--soname", "libp5a_offsets.so"])
    harness = os.path.join(work, "offsets_harness.c")
    open(harness, "w").write("""
#include <dlfcn.h>
#include <stdio.h>
static long buf[512];
int main(int argc, char** argv) {
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) { fprintf(stderr, "%s\\n", dlerror()); return 3; }
    int (*f)(long*) = (int (*)(long*))dlsym(h, "p5a_offsets");
    if (!f) { fprintf(stderr, "%s\\n", dlerror()); return 4; }
    int n = f(buf);
    for (int i = 0; i < n; i++) printf("%ld\\n", buf[i]);
    return 0;
}
""")
    run(["aarch64-linux-gnu-gcc", "-O1", harness, "-ldl",
         "-o", os.path.join(work, "offsets_harness")])
    # guest libc alias: Aster .so DT_NEEDED names Android libc.so
    alias = os.path.join(work, "libc.so")
    if not os.path.exists(alias):
        for cand in ("/usr/aarch64-linux-gnu/lib/libc.so.6",
                     "/lib/aarch64-linux-gnu/libc.so.6"):
            if os.path.exists(cand):
                os.symlink(cand, alias)
                break
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.abspath(work))
    r = run(["/usr/bin/qemu-aarch64", "-L", "/usr/aarch64-linux-gnu",
             os.path.join(work, "offsets_harness"),
             os.path.abspath(os.path.join(work, "libp5a_offsets.so"))], env=env)
    ast_vals = [int(x) for x in r.stdout.split()]
    if len(ast_vals) != len(order):
        print(f"FAIL: aster probe gave {len(ast_vals)} values, want {len(order)}")
        sys.exit(1)

    bad = 0
    cur = None
    for (ast_name, field), av in zip(order, ast_vals):
        cv = c_vals[(ast_name, field)]
        if ast_name != cur:
            cur = ast_name
            print(f"{ast_name}:")
        mark = "ok " if av == cv else "MISMATCH"
        if av != cv:
            bad += 1
        print(f"  {mark} {field}: aster={av} c={cv}")
    print(f"struct offsets: {len(order) - bad}/{len(order)} match "
          f"({len(STRUCTS)} structs)")
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()
