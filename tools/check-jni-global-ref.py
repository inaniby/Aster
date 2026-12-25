#!/usr/bin/env python3
# JNI global-ref leak regression (device124, 2026-12-25):
# every p7_global_ref used to mint a fresh global ref and leak
# it; repeated leaf returns of the same Java object (Path/
# RectF per frame) overflowed ART's 51200-entry global table
# in ~30-45 s (SIGABRT, Path 42931 + RectF 7806).
#
# Host proof without a device: extract the known-ref registry
# + refcounted global-ref cache verbatim from the bootstrap
# string in src/aster.cpp, stub the JNIEnv function table
# with counting fakes (NewGlobalRef mints a distinct value
# per call, IsSameObject compares the underlying object,
# identityHashCode derives from the object), compile for
# Linux and run under qemu-aarch64. Acquiring the same object
# 100 times must mint once and return one ref value;
# releasing 99 times must not DeleteGlobalRef, the 100th
# must. Against the pre-fix aster.cpp the cache functions do
# not exist and this check FAILs (old-fail leg:
#   git show <old>:src/aster.cpp > /tmp/old.cpp
#   python3 tools/check-jni-global-ref.py build/aster /tmp/old.cpp
# must exit 1).
# Usage: python3 tools/check-jni-global-ref.py [aster-binary] [aster.cpp]
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
BIN = sys.argv[1] if len(sys.argv) > 1 else "build/aster"
SRC = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / "src/aster.cpp"
text = SRC.read_text()
start = text.find("let g_p7_known_refs")
end = text.find("\nfn p4_log(")
if start < 0 or end < 0 or "fn p7_global_ref" not in text[start:end]:
    print("FAIL refcounted global-ref cache absent from bootstrap "
          "(pre-fix shape: every acquire mints and leaks)")
    sys.exit(1)
segment = text[start:end].replace("extern fn malloc(size: i64) : ptr;\n", "")

probe = r'''
// ---- fake JNIEnv + stubs (host probe only) ----
let g_heap: u8[262144] = 0;
let g_heap_used: i64 = 0;
fn malloc(size: i64) : ptr {
    let p: ptr = g_heap + i32(g_heap_used);
    g_heap_used = g_heap_used + ((size + 15) / 16) * 16;
    return p;
}
fn p4_fn(env: ptr, off: i32) : ptr {
    let t: ptr = load_ptr(env);
    return load_ptr(t + off);
}
fn p4_check(env: ptr) : i32 { return 0; }
fn p7_exc_pending(env: ptr) : i32 { return 0; }
fn p7_note_exc(env: ptr) : void { let z: ptr = env; }
let g_mint: i64 = 0;
let g_delete: i64 = 0;
fn fake_find_class(env: ptr, name: ptr) : ptr { return ptr(4096); }
fn fake_get_static(env: ptr, cls: ptr, name: ptr, sig: ptr) : ptr {
    return ptr(8192);
}
fn fake_new_global(env: ptr, obj: ptr) : ptr {
    g_mint = g_mint + 1;
    // Distinct ref value per mint, underlying object in the
    // high bits (objects are 0x1000-aligned in this probe).
    return ptr(i64(obj) + g_mint);
}
fn fake_delete_global(env: ptr, ref: ptr) : void {
    g_delete = g_delete + 1;
}
fn fake_delete_local(env: ptr, ref: ptr) : void { let z: ptr = ref; }
fn fake_is_same(env: ptr, a: ptr, b: ptr) : i32 {
    if ((i64(a) & (0 - 4096)) == (i64(b) & (0 - 4096))) {
        return 1;
    }
    return 0;
}
fn fake_identity(env: ptr, cls: ptr, mid: ptr, args: ptr) : i32 {
    return i32(i64(load_ptr(args)) / 4096);
}
fn fake_exc_check(env: ptr) : i32 { return 0; }
fn fake_exc_clear(env: ptr) : void { let z: ptr = env; }
''' + segment + r'''
fn main() : i32 {
    let table: u8[2048] = 0;
    *(ptr(&table[0]) + 48) = ptr(fake_find_class);
    *(ptr(&table[0]) + 168) = ptr(fake_new_global);
    *(ptr(&table[0]) + 176) = ptr(fake_delete_global);
    *(ptr(&table[0]) + 184) = ptr(fake_delete_local);
    *(ptr(&table[0]) + 192) = ptr(fake_is_same);
    *(ptr(&table[0]) + 904) = ptr(fake_get_static);
    *(ptr(&table[0]) + 1048) = ptr(fake_identity);
    *(ptr(&table[0]) + 136) = ptr(fake_exc_clear);
    *(ptr(&table[0]) + 1824) = ptr(fake_exc_check);
    let env_slot: ptr = ptr(&table[0]);
    let env: ptr = ptr(&env_slot);
    let obj_a: ptr = ptr(65536);
    let obj_b: ptr = ptr(69632);
    // 100 acquires of the same object: one mint for it (plus
    // one for the System class), one ref value throughout.
    let first: ptr = p7_global_ref(env, obj_a);
    if (first == ptr(0)) { return 11; }
    let i: i32 = 0;
    while (i < 99) {
        if (p7_global_ref(env, obj_a) != first) { return 12; }
        i = i + 1;
    }
    if (g_mint != 2) { return 13; }
    // 99 releases: still owned, no DeleteGlobalRef.
    i = 0;
    while (i < 99) {
        if (p7_release_global_ref(env, first) != 1) { return 14; }
        i = i + 1;
    }
    if (g_delete != 0) { return 15; }
    // Last release deletes exactly once.
    if (p7_release_global_ref(env, first) != 1) { return 16; }
    if (g_delete != 1) { return 17; }
    // Re-acquire after zero mints again; a second object is
    // independent.
    let again: ptr = p7_global_ref(env, obj_a);
    let other: ptr = p7_global_ref(env, obj_b);
    if (again == ptr(0) || other == ptr(0)) { return 18; }
    if (g_mint != 4) { return 19; }
    if (p7_release_global_ref(env, again) != 1) { return 20; }
    if (p7_release_global_ref(env, other) != 1) { return 21; }
    if (g_delete != 3) { return 22; }
    // Releasing a ref the cache does not own deletes nothing.
    if (p7_release_global_ref(env, ptr(122880)) != 0) { return 23; }
    if (g_delete != 3) { return 24; }
    return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    src = pathlib.Path(tmp) / "probe.ast"
    out = pathlib.Path(tmp) / "probe"
    src.write_text(probe)
    build = subprocess.run([BIN, "build-pie", str(src), "-o", str(out)],
                           capture_output=True, text=True)
    if build.returncode != 0:
        print("FAIL probe build:\n" + build.stdout + build.stderr)
        sys.exit(1)
    run = subprocess.run(["qemu-aarch64", str(out)],
                         capture_output=True, text=True)
    if run.returncode != 0:
        print(f"FAIL global-ref cache probe rc={run.returncode} "
              "(11..24 = acquire/mint/release stage, see script)")
        sys.exit(1)
print("PASS same-object acquire mints once, release-to-zero deletes once "
      "(fake-JNI qemu probe)")
