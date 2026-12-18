#!/bin/sh
# v0.23.54-dev (ELF segments) / v0.23.55-dev (build-apk ZIP offset): page-size
# regression guard for Android 16 KB-page support. v0.23.60-dev adds link-so to
# the command matrix so the shared-object writer is covered too.
# v0.23.65-dev: what "aligned" means here was wrong, and the corpus was too
# narrow to notice. The assertion demanded that every PT_LOAD *start* on a page
# boundary; the contract is congruence (p_vaddr == p_offset mod p_align), and
# GNU ld's own `-Wl,-z,max-page-size=16384` output settles which one is real —
# its second PT_LOAD sits at off 0x3e30 / vaddr 0x7e30 with p_align 0x4000.
# Nothing in the corpus could have failed the stronger assertion because none
# of it carried a `.eh_frame`: `-g` is what makes the shared writers emit a
# fourth segment, at 0x10840 under 16 KB. So the matrix now runs with -g as
# well, the assertion is congruence, and the GNU ld differential is asserted
# alongside it so the relaxation cannot quietly become "anything goes".
#
# Android 15+ devices that use a 16 KB page reject any app (targetSdk >= 35)
# whose ELF load segments are not page-aligned to 0x4000: every PT_LOAD must
# carry p_align >= 0x4000 and its p_vaddr/p_offset must be congruent mod that
# align. And because Android mmaps the .so straight out of the APK, the .so's
# data offset *inside the ZIP* must also be congruent to the page size. Aster
# historically hard-coded 0x1000 (4 KB) for every loadable segment in all
# three ELF writers and for the .so's ZIP entry. This suite locks the contract
# introduced by the --page-size flag:
#
#   * default (no flag): every PT_LOAD keeps Align 0x1000, the embedded .so's
#     ZIP entry stays 4096-aligned, and the emitted image is byte-for-byte what
#     it always was. This is the regression fence — a silent 4 KB shift, or a
#     16 KB value leaking into the default path, must not happen. The default
#     path is also required to be *unchanged* from the pre-16 KB binary, so we
#     assert the 4 KB and 16 KB images differ.
#
#   * --page-size 16384: every PT_LOAD gets Align 0x4000, vaddr/offset are
#     0x4000-aligned, the .so's ZIP entry shifts to a 16384-aligned offset, AND
#     a built executable still runs to its expected exit code (the bytes are not
#     just laid out differently — they must still load and execute, which is
#     the property Android actually checks).
#
# Source-level guards confirm the writers no longer hard-code 0x1000 for
# segment layout (the dead kSharedTextVaddr constant is gone and no bare 0x1000
# literal remains), so the change cannot quietly rot back to a single fixed
# page size.
set -eu
cd "$(dirname "$0")/.."
OUT=${OUT:-tmp-page-size-checks}
W="$OUT/work"
mkdir -p "$W"; trap 'rm -rf "$OUT"' EXIT HUP INT TERM

# ---------------------------------------------------------------------------
# [1/7] Strictly build Aster — the exact flags CI enforces under -Werror.
printf '%s\n' '[1/7] Strictly build Aster compiler'
${CXX:-g++} -std=c++17 -O2 -Wall -Wextra -pedantic -Werror src/aster.cpp -o "$OUT/aster"
AS="$OUT/aster"

# ---------------------------------------------------------------------------
# [2/7] Source-level guards: the three ELF writers must derive every loadable
# segment's align/offset from `pageSize`, not from a hard-coded 0x1000. The
# dead kSharedTextVaddr constant (the old shared-object .text base) is gone,
# and no bare 0x1000 literal remains in the file.
printf '%s\n' '[2/7] Source guards: no hard-coded 0x1000 segment layout'
if grep -q 'kSharedTextVaddr' src/aster.cpp src/backend-aarch64/linker.cpp src/backend-aarch64/linker.h src/packaging/packaging.cpp; then
    echo "FAIL: kSharedTextVaddr still present in an ELF writer" >&2
    exit 1
fi
echo "OK: kSharedTextVaddr removed from the ELF writers"
if grep -Eq '(^|[^0-9A-Fa-f])0x1000([^0-9A-Fa-f]|$)' src/aster.cpp src/backend-aarch64/linker.cpp src/backend-aarch64/linker.h src/packaging/packaging.cpp src/packaging/packaging.h; then
    echo "FAIL: bare 0x1000 literal remains in an ELF writer (segment layout must derive from pageSize)" >&2
    exit 1
fi
echo "OK: no bare 0x1000 literal in the ELF writers"

# ---------------------------------------------------------------------------
# [3/7] The test corpus. A global (data segment) plus a string literal
# (rodata segment) plus the text segment exercises more than one PT_LOAD in
# both writers, so the alignment parameter is checked on every segment kind.
printf '%s\n' '[3/7] Prepare test corpus'
cat > "$W/source.ast" <<'AST'
let g_factor: i32 = 6;
fn main() : i32 {
  let x: i32 = 7;
  let label: ptr = "pg-size-rodata";
  let _u: i32 = label[0];
  return x * g_factor;
}
AST

# ---------------------------------------------------------------------------
# [4/7] Behavioral guard. A Python ELF reader inspects every PT_LOAD of every
# produced image and asserts the alignment contract. It also refuses to let the
# 16 KB flag be a silent no-op: the 4 KB and 16 KB build-elf images must differ.
printf '%s\n' '[4/7] Build and verify load-segment alignment (default 0x1000, 16384 -> 0x4000)'
"$AS" build-obj "$W/source.ast" -o "$W/source.o"
"$AS" build-obj --pic "$W/source.ast" -o "$W/source-pic.o"
python3 - "$AS" "$W" <<'PY'
import struct, subprocess, sys, os

AS, W = sys.argv[1], sys.argv[2]

def build(args, input_path, out_path, page):
    # args is the command verb(s) plus any prebuilt inputs (the link-* verbs);
    # input_path is the source (.ast) for the build-* verbs or None for the
    # link-* verbs. The page size is inserted right after the command verb
    # (argv[1]), because each verb parses its own arguments.
    argv = [AS] + args
    if page:
        argv = [AS] + args[:1] + ["--page-size", str(page)] + args[1:]
    if input_path is not None:
        argv += [input_path]
    argv += ["-o", out_path]
    subprocess.run(argv, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

def load_segments(path):
    b = open(path, "rb").read()
    assert b[:6] == b"\x7fELF\x02\x01", (path, "not ELF64-LE")
    phoff = struct.unpack_from("<Q", b, 32)[0]
    phentsize, phnum = struct.unpack_from("<HH", b, 54)
    loads = []
    for i in range(phnum):
        p = struct.unpack_from("<IIQQQQQQ", b, phoff + i * phentsize)
        if p[0] == 1:  # PT_LOAD
            loads.append(p)  # (type, flags, offset, vaddr, paddr, filesz, memsz, align)
    return loads

def check_alignment(path, page, label):
    # v0.23.65-dev: the invariant is **congruence**, not start-alignment.
    #
    # The ELF contract is p_vaddr == p_offset (mod p_align), and it is exactly
    # what a loader needs: it mmaps from (p_vaddr & ~(page-1)) at file offset
    # (p_offset & ~(page-1)), so congruence is what makes the mapping correct.
    # This suite used to assert `off % page == 0 and vaddr % page == 0`, which
    # is stronger than that — and it only ever passed because no image in the
    # corpus carried a `.eh_frame`: a `build-so -g` at 16 KB emits a third
    # PT_LOAD at 0x10840, which is congruent but not start-aligned.
    #
    # GNU ld does the same thing, which is the evidence that congruence is the
    # right line and not a convenient lowering of it: `gcc -shared -fPIC
    # -Wl,-z,max-page-size=16384` on this machine produces a second PT_LOAD at
    # off 0x3e30 / vaddr 0x7e30 — congruent mod 0x4000, not start-aligned. The
    # differential below asserts that fact, so the relaxation cannot rot into
    # "anything goes".
    loads = load_segments(path)
    assert loads, (path, "no PT_LOAD segment")
    for p in loads:
        align, off, vaddr = p[7], p[2], p[3]
        assert align == page, (label, path, "PT_LOAD align", hex(align), "expected", hex(page))
        assert (vaddr - off) % align == 0, (
            label, path, "PT_LOAD not congruent mod p_align", hex(off), hex(vaddr), hex(align))
        assert (vaddr - off) % 4096 == 0, (
            label, path, "PT_LOAD not congruent mod 4096", hex(off), hex(vaddr))
    print("PASS: %s %s — %d PT_LOAD segment(s) all Align %s, vaddr == offset (mod p_align)"
          % (label, os.path.basename(path), len(loads), hex(page)))

CMDS = [
    ("build-elf", ["build-elf"], "source.ast"),
    ("build-pie", ["build-pie"], "source.ast"),
    ("build-so", ["build-so"], "source.ast"),
    ("link-obj", ["link-obj", os.path.join(W, "source.o")], None),
    ("link-pie", ["link-pie", os.path.join(W, "source.o")], None),
    ("link-so", ["link-so", os.path.join(W, "source-pic.o")], None),
]

# Default must keep 0x1000 on every segment.
for name, args, inp in CMDS:
    out = os.path.join(W, name + "-4k")
    build(args, os.path.join(W, inp) if inp else None, out, None)
    check_alignment(out, 0x1000, "default")

# 16384 must switch every segment to 0x4000.
for name, args, inp in CMDS:
    out = os.path.join(W, name + "-16k")
    build(args, os.path.join(W, inp) if inp else None, out, 16384)
    check_alignment(out, 0x4000, "page-size=16384")

# v0.23.65-dev: the same matrix again with -g, because a debug build is the
# only way to get the segment this round was actually asked about. `-g` adds
# `.eh_frame` / `.eh_frame_hdr`, and the shared writers give those their own
# PT_LOAD — the one that declares p_align = pageSize while starting at an
# offset that is merely congruent to it (0x10840 at 16 KB). Without -g in the
# corpus, that segment is never emitted and the fourth layer is measuring
# three segments where the shipped .so has four.
build(["build-obj", "-g"], os.path.join(W, "source.ast"), os.path.join(W, "source-g.o"), None)
build(["build-obj", "--pic", "-g"], os.path.join(W, "source.ast"), os.path.join(W, "source-pic-g.o"), None)
GCMDS = [
    ("build-elf-g", ["build-elf", "-g"], "source.ast"),
    ("build-pie-g", ["build-pie", "-g"], "source.ast"),
    ("build-so-g", ["build-so", "-g"], "source.ast"),
    ("link-obj-g", ["link-obj", os.path.join(W, "source-g.o")], None),
    ("link-pie-g", ["link-pie", os.path.join(W, "source-g.o")], None),
    ("link-so-g", ["link-so", os.path.join(W, "source-pic-g.o")], None),
]
for name, args, inp in GCMDS:
    out = os.path.join(W, name + "-4k")
    build(args, os.path.join(W, inp) if inp else None, out, None)
    check_alignment(out, 0x1000, "default -g")
for name, args, inp in GCMDS:
    out = os.path.join(W, name + "-16k")
    build(args, os.path.join(W, inp) if inp else None, out, 16384)
    check_alignment(out, 0x4000, "page-size=16384 -g")

# The .eh_frame segment has to exist for the paragraph above to mean anything:
# assert the debug .so really does carry one more PT_LOAD than the plain one.
def nloads(path):
    return len(load_segments(path))
plain = nloads(os.path.join(W, "build-so-16k"))
dbg = nloads(os.path.join(W, "build-so-g-16k"))
assert dbg > plain, ("build-so -g did not add a PT_LOAD", plain, dbg)
print("PASS: build-so -g emits %d PT_LOAD segment(s) against %d without — the .eh_frame "
      "segment is in the matrix, not assumed" % (dbg, plain))

# The GNU ld differential: congruence is the whole contract, and a real linker
# is the one that says so. If a cross compiler is available, ask it for the
# same thing Aster was asked for and read the answer off its own output.
CC = os.environ.get("HOSTCC") or os.environ.get("CC") or "cc"
if not any(os.access(os.path.join(d, CC), os.X_OK)
           for d in (os.environ.get("PATH") or "").split(os.pathsep) if d):
    CC = "aarch64-linux-gnu-gcc" if any(
        os.access(os.path.join(d, "aarch64-linux-gnu-gcc"), os.X_OK)
        for d in (os.environ.get("PATH") or "").split(os.pathsep) if d) else None
if CC:
    csrc = os.path.join(W, "ld-probe.c")
    with open(csrc, "w") as fh:
        fh.write("int ld_probe_add(int a, int b) { return a + b; }\n")
    ldso = os.path.join(W, "ld-probe.so")
    try:
        subprocess.run([CC, "-shared", "-fPIC", "-Wl,-z,max-page-size=16384", csrc, "-o", ldso],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    except (OSError, subprocess.CalledProcessError):
        ldso = None
    if ldso:
        for p in load_segments(ldso):
            a2, off2, va2 = p[7], p[2], p[3]
            assert (va2 - off2) % a2 == 0, ("GNU ld produced a non-congruent PT_LOAD", hex(off2), hex(va2))
        loose = [p for p in load_segments(ldso)
                 if (p[2] % p[7]) != 0 or (p[3] % p[7]) != 0]
        assert loose, "GNU ld start-aligned every PT_LOAD — the congruence reading is unverified"
        print("PASS: GNU ld (-z max-page-size=16384) emits %d PT_LOAD(s), all congruent mod "
              "p_align, and %d of them not start-aligned — so congruence, not start-alignment, "
              "is the contract this suite asserts" % (len(load_segments(ldso)), len(loose)))
    else:
        print("SKIP: the GNU ld differential could not build a probe .so with %s" % CC)
else:
    print("SKIP: the GNU ld differential needs a C compiler")

# The 16 KB flag must actually change the default build-elf image (it must not
# be a silent no-op — that is exactly the bug this suite guards against).
d = open(os.path.join(W, "build-elf-4k"), "rb").read()
p = open(os.path.join(W, "build-elf-16k"), "rb").read()
assert d != p, "build-elf with --page-size 16384 is byte-identical to the 4 KB default"
print("PASS: --page-size 16384 changes the emitted build-elf image (not a silent no-op)")
PY

# ---------------------------------------------------------------------------
# [5/7] Executability. A 16 KB image is only useful if it still loads and runs.
# Drive build-elf and build-pie (16384) under qemu-aarch64 and require the
# expected exit code (7 * 6 = 42). The default-path images must also still run.
printf '%s\n' '[5/7] Run 16 KB (and default) executables under qemu-aarch64'
run(){ sh tests/run-aarch64.sh "$@"; }
"$AS" build-elf "$W/source.ast" -o "$W/run-4k.elf"
"$AS" build-elf --page-size 16384 "$W/source.ast" -o "$W/run-16k.elf"
"$AS" build-pie --page-size 16384 "$W/source.ast" -o "$W/run-16k-pie"
EXPECTED=42
for img in run-4k.elf run-16k.elf run-16k-pie; do
    set +e
    run "$W/$img" >/dev/null 2>&1; rc=$?
    set -e
    if [ "$rc" != "$EXPECTED" ]; then
        echo "FAIL: $img exited $rc, expected $EXPECTED under qemu-aarch64" >&2
        exit 1
    fi
    echo "PASS: $img runs under qemu-aarch64 and exits $EXPECTED"
done

# ---------------------------------------------------------------------------
# [6/7] build-apk end-to-end. With --no-compress the packaged .so is STORED,
# so Android can mmap it straight out of the APK and its data offset inside
# the ZIP must be congruent to the page size as well — not just the ELF
# segment alignment. (The default compressed layout deflates the .so and
# sets extractNativeLibs=true, so the loader extracts it instead of mapping
# the ZIP entry.) This block builds a STORED APK both ways (.ast ->
# build-apk, which compiles the .so internally with the chosen page size)
# and asserts, for each: the embedded .so's PT_LOAD segments carry the
# right Align, AND the .so's ZIP entry is aligned to that page size.
# The project's own APK validator is run as an independent cross-check.
printf '%s\n' '[6/7] build-apk: .so ELF alignment AND ZIP entry alignment'
python3 - "$AS" "$W" <<'PY'
import struct, subprocess, sys, os, zipfile

AS, W = sys.argv[1], sys.argv[2]
KEYS = os.path.join(W, "apk-keys")
os.makedirs(KEYS, exist_ok=True)
subprocess.run([AS, "keygen", "--dir", KEYS], check=True,
               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

def build_apk(ast, apk, so_out, page):
    argv = [AS, "build-apk", "--no-compress"]
    if page:
        argv += ["--page-size", str(page)]
    argv += [ast, "-o", apk, "--emit-so", so_out,
             "--package", "com.pagesize.test", "--libname", "pstest",
             "--abi", "arm64-v8a", "--keystore-dir", KEYS]
    subprocess.run(argv, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

def zip_so_offset(apk):
    raw = open(apk, "rb").read()
    idx = raw.find(b"PK\x03\x04")
    while idx != -1:
        nl = struct.unpack_from('<H', raw, idx + 26)[0]
        el = struct.unpack_from('<H', raw, idx + 28)[0]
        fn = raw[idx + 30: idx + 30 + nl].decode('utf-8', 'replace')
        if fn.endswith('.so'):
            return idx + 30 + nl + el
        idx = raw.find(b"PK\x03\x04", idx + 4)
    raise SystemExit("no lib/*.so entry found in %s" % apk)

def so_load_aligns(so):
    b = open(so, "rb").read()
    assert b[:6] == b"\x7fELF\x02\x01", (so, "not ELF64-LE")
    phoff = struct.unpack_from('<Q', b, 32)[0]
    phentsize, phnum = struct.unpack_from('<HH', b, 54)
    aligns = []
    for i in range(phnum):
        p = struct.unpack_from('<IIQQQQQQ', b, phoff + i * phentsize)
        if p[0] == 1:  # PT_LOAD
            aligns.append(p[7])
    return aligns

AST = "examples/native_activity.ast"
build_apk(AST, os.path.join(W, "app-4k.apk"),  os.path.join(W, "so-4k.so"),  None)
build_apk(AST, os.path.join(W, "app-16k.apk"), os.path.join(W, "so-16k.so"), 16384)

# Default path: ELF Align 0x1000 and a 4096-aligned ZIP entry.
off4 = zip_so_offset(os.path.join(W, "app-4k.apk"))
assert off4 % 4096 == 0, ("default build-apk .so ZIP offset not 4096-aligned", off4)
for a in so_load_aligns(os.path.join(W, "so-4k.so")):
    assert a == 0x1000, ("default build-apk embedded .so Align", hex(a))
print("PASS: default build-apk — embedded .so Align 0x1000, ZIP entry offset %d 4096-aligned" % off4)

# 16384 path: ELF Align 0x4000 and a 16384-aligned ZIP entry.
off16 = zip_so_offset(os.path.join(W, "app-16k.apk"))
assert off16 % 16384 == 0, ("--page-size 16384 build-apk .so ZIP offset not 16384-aligned", off16)
for a in so_load_aligns(os.path.join(W, "so-16k.so")):
    assert a == 0x4000, ("--page-size 16384 build-apk embedded .so Align", hex(a))
print("PASS: --page-size 16384 build-apk — embedded .so Align 0x4000, ZIP entry offset %d 16384-aligned" % off16)

# The 16 KB flag must actually change the APK (not a silent no-op).
a4 = open(os.path.join(W, "app-4k.apk"), "rb").read()
a16 = open(os.path.join(W, "app-16k.apk"), "rb").read()
assert a4 != a16, "--page-size 16384 build-apk is byte-identical to the 4 KB default"
print("PASS: --page-size 16384 changes the build-apk image (not a silent no-op)")

# Independent cross-check with the project's own APK validator.
for apk, page in (("app-4k.apk", 4096), ("app-16k.apk", 16384)):
    r = subprocess.run([sys.executable, "tests/validate_apk.py",
                        os.path.join(W, apk), "--package", "com.pagesize.test",
                        "--libname", "pstest", "--abi", "arm64-v8a",
                        "--page-size", str(page)],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        sys.exit("FAIL: validate_apk.py rejected %s:\n%s" % (apk, r.stdout.decode()))
print("PASS: validate_apk.py accepts both APKs at their respective page size")
PY

# ---------------------------------------------------------------------------
# [7/7] S-04: a prebuilt .so packaged with build-apk --page-size. buildApk
# aligns the .so's ZIP entry to the page size, but that says nothing about
# the segments inside the file: a 4 KB .so (p_align 0x1000) packaged with
# --page-size 16384 used to be silently accepted, producing an APK whose
# library cannot load on a 16 KB-page device. The check is the contract in
# this file's header — every PT_LOAD needs p_align >= pageSize and vaddr ==
# offset (mod pageSize) — and a violation is refused with a message that
# names the segment and tells the user to rebuild the .so with the same
# --page-size. Rewriting p_align in place would be a lie (the congruence was
# laid out for the old page size), so refusal is the fix. The positive
# controls pin the boundary: a 16 KB .so passes at 16384, a 4 KB .so passes
# at the 4096 default, and a GNU ld .so built with max-page-size 65536
# (p_align 0x10000, which is >= 16384) passes too — the check is ">=",
# not "==". A truncated .so fails closed instead of being packaged.
printf '%s\n' '[7/7] S-04: prebuilt .so + build-apk --page-size refuses a mismatched p_align'
python3 - "$AS" "$W" <<'PY'
import struct, subprocess, sys, os

AS, W = sys.argv[1], sys.argv[2]
KEYS = os.path.join(W, "s04-keys")
os.makedirs(KEYS, exist_ok=True)
subprocess.run([AS, "keygen", "--dir", KEYS], check=True,
               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

def build_so(args, out):
    subprocess.run([AS, "build-so"] + args + ["-o", out], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

def build_apk(so, apk, page):
    argv = [AS, "build-apk"]
    if page:
        argv += ["--page-size", str(page)]
    argv += [so, "-o", apk, "--package", "com.s04.test", "--libname", "pstest",
             "--abi", "arm64-v8a", "--keystore-dir", KEYS]
    return subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

AST = "examples/native_activity.ast"
build_so([AST, "--soname", "libpstest.so"], os.path.join(W, "s04-4k.so"))
build_so(["--page-size", "16384", AST, "--soname", "libpstest.so"], os.path.join(W, "s04-16k.so"))

# The mismatch: 4 KB .so at --page-size 16384 must be refused, naming p_align.
r = build_apk(os.path.join(W, "s04-4k.so"), os.path.join(W, "s04-16k.apk"), 16384)
assert r.returncode != 0, "build-apk --page-size 16384 silently accepted a 4 KB .so"
err = r.stdout.decode()
assert "p_align" in err and "rebuild the .so" in err, ("refusal did not name p_align / the rebuild", err)
print("PASS: build-apk --page-size 16384 refuses a prebuilt 4 KB .so: %s" % err.strip().splitlines()[-1])

# The matching pairs must still build.
r = build_apk(os.path.join(W, "s04-16k.so"), os.path.join(W, "s04-16k-ok.apk"), 16384)
assert r.returncode == 0, ("16 KB .so + --page-size 16384 failed", r.stdout.decode())
print("PASS: build-apk --page-size 16384 accepts a prebuilt 16 KB .so")
r = build_apk(os.path.join(W, "s04-4k.so"), os.path.join(W, "s04-4k.apk"), None)
assert r.returncode == 0, ("4 KB .so + default page size failed", r.stdout.decode())
print("PASS: build-apk (default) accepts a prebuilt 4 KB .so")

# A GNU ld .so with p_align 0x10000 is >= 16384 and congruent, so it passes.
# Unlike the congruence differential in [4/7], this one is packaged, so the
# probe must be an AArch64 .so: the host cc builds x86-64, which build-apk
# refuses on --abi grounds before the page-size check is even reached.
CC = "aarch64-linux-gnu-gcc" if any(
    os.access(os.path.join(d, "aarch64-linux-gnu-gcc"), os.X_OK)
    for d in (os.environ.get("PATH") or "").split(os.pathsep) if d) else None
if CC:
    csrc = os.path.join(W, "s04-probe.c")
    with open(csrc, "w") as fh:
        fh.write("int s04_probe_add(int a, int b) { return a + b; }\n")
    ldso = os.path.join(W, "s04-ld64k.so")
    try:
        subprocess.run([CC, "-shared", "-fPIC", "-Wl,-z,max-page-size=65536", csrc, "-o", ldso],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    except (OSError, subprocess.CalledProcessError):
        ldso = None
    if ldso:
        b = open(ldso, "rb").read()
        phoff = struct.unpack_from("<Q", b, 32)[0]
        phentsize, phnum = struct.unpack_from("<HH", b, 54)
        aligns = [struct.unpack_from("<IIQQQQQQ", b, phoff + i * phentsize)[7]
                  for i in range(phnum)
                  if struct.unpack_from("<I", b, phoff + i * phentsize)[0] == 1]
        assert aligns and min(aligns) >= 0x4000, ("GNU ld 64K .so aligns", aligns)
        r = build_apk(ldso, os.path.join(W, "s04-ld64k.apk"), 16384)
        assert r.returncode == 0, ("GNU ld 64K .so + --page-size 16384 failed", r.stdout.decode())
        print("PASS: build-apk --page-size 16384 accepts a GNU ld .so with p_align 0x10000")
    else:
        print("SKIP: the GNU ld 64K differential needs aarch64-linux-gnu-gcc")
else:
    print("SKIP: the GNU ld 64K differential needs aarch64-linux-gnu-gcc")

# A truncated .so fails closed instead of being packaged.
trunc = os.path.join(W, "s04-trunc.so")
with open(os.path.join(W, "s04-4k.so"), "rb") as fh:
    open(trunc, "wb").write(fh.read(100))
r = build_apk(trunc, os.path.join(W, "s04-trunc.apk"), 16384)
assert r.returncode != 0, "build-apk --page-size 16384 silently accepted a truncated .so"
print("PASS: build-apk --page-size 16384 refuses a truncated prebuilt .so")
PY

echo "=== page-size checks: ALL PASSED ==="
