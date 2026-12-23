#!/bin/sh
# gc-sections for build-t-apk (2026-12-13): the .t stdlib links
# whole, so without pruning every package carried the full library
# (template .so 12.5 MB, dynsym 48,382 entries). Two blockers had
# to fall first:
#   1. pruneUnreachableFunctions skipped the whole pass when any
#      object carried .rela.data (HAL ops tables), so passing
#      gcSections=true alone pruned nothing. Data relocations are
#      now data-to-symbol edges: live owners keep targets, slots
#      remap on compaction, dead owners drop their relocs, and a
#      slot outside every .data symbol skips naming the slot.
#   2. .t vtable values (and the event registry) were runtimeInit
#      aggregates stored by __aster_init, so rooting init rooted
#      every class (template init 58,392 B / 185 vtables / 2,071
#      thunks). They are constant aggregates now (.rela.data slot
#      per thunk/handler), prunable with their class.
# build-t-apk prunes + strips by default (--no-gc-sections /
# --no-strip opt out), roots the eleven Java_<pkg>_
# TieDirectActivity_nativeOn* JNI fallbacks, fails closed when
# pruning skips or a root leaves .dynsym, and verify-t-apk checks
# the root set independently from ELF + manifest package.
# Old-fail: ASTER_OLD (pre-gc binary) skips pruning on the table
# fixture (dead function exported) and ships all four thunks of
# the .t probe with no gc-sections line.
# DEX pruning (dex-gc, section 6): dependency classes convert
# whole the same way (template DEX 2,436 classes / 5.04 MB);
# build-t-apk now prunes unreachable DEX classes from named roots
# (carrier, manifest components, peers + RegisterNatives targets,
# extra_java, P7Runnable, ServiceLoader providers, classes named
# in resource/.t strings) with --no-dex-gc as opt-out, and
# verify-t-apk checks the root surface from manifest + DEX + .so
# bytes. Mutant packages (root class renamed away, native target
# renamed) must fail that check by name; the pre-dex-gc verifier
# passed both.
# Deep-gc (section 7, 2026-12-13): peer registration is lazy
# (<clinit> loadLibrary + nativeRegister JNI hook, create/leaf
# register on native use), peer/extra_java roots come from
# native reachability + DEX closure instead of all-root, only
# platform entry names are exported in .dynsym, DEX members
# prune under keep rules and DEX debug info strips by default.
# Each has an opt-out (--export-all / --no-member-gc /
# --keep-dex-debug) the suite uses as the inspection shape.
# Old-fail: a pre-deep-gc binary (dex-gc present, --export-all
# absent) exports every symbol, roots every peer and carries
# no nativeRegister hook.
# Runtime-gc (section 8, 2026-12-13): wide local-array fills in
# shared output (u8[512] log buffers were 512 STRB WZR each),
# GOT relaxation for hidden definitions under --export-only
# (no slot/RELATIVE, ADRP+ADD direct, LDR -> NOP), weak gc
# symbols (--gc-weak: address-taken refs do not root, sites
# patch to null; build-t-apk weakens carrier handlers whose
# DEX class/method is absent), mmap-chunked .t arena (was a
# fixed 1 MiB .bss array, null past 1 MiB), .rodata string
# dedup across TUs. verify-t-apk audits global-address sites
# independently (GOT loads must carry a relocation, relaxed
# targets must land in the image).
# R0/R6/R2 (section 10, 2026-12-14): --size-report keep-alive
# reasons + APK byte reconciliation (diff 0, signature listed
# separately); declared-class manifest components pruned by
# declaring-class reachability (permissions untouched);
# vtable slot reachability weakens undispatched thunks while
# a dispatched slot stays.
# Round 5 (section 9, 2026-12-14): NOP compaction removes the
# relaxed LDRs and weak-patch NOPs outright (full PC-relative
# decode fixup in the linker, branch-target audit in the
# verifier); HAL ships only the package carrier's driver/table;
# peer classes stop being member-gc entries (public members
# survive via DEX refs/overrides/external supertypes/native
# registration/name strings); the event-registry dispatch
# weak-prunes when registration is unreachable; known_refs and
# the .t event registry shrink out of .bss (1024 slots, arena
# lazy allocation at unchanged capacity).
# Runtime-slim (section 31, 2026-12-15): peephole dead
# instructions (B .+4, identity MOV Xd,Xd -- the W form is UXTW
# and stays) and T0 identical-code folding ride the NOP
# compaction remap; hidden TLS variables leave .dynsym
# (TLSDESC symbol 0 + addend, the reference-linker hidden form);
# log-wrapper sinks complete the release log strip; leaf glue
# DeleteLocalRefs its String argument/result refs;
# p7_string_dup uses GetStringUTFLength + memcpy; the
# 安卓窗口 carrier no longer probes libandroid eagerly.
# Ondemand-pack (section 32, 2026-12-16): runtime module
# on-demand (release log strip completes over the JNI-cache
# per-slot line and the HAL-init failure log helper, so the
# log module unroots whole; --no-ondemand-pack opts out) +
# data packing (.dynstr/.shstrtab suffix sharing, deflate
# optimal parse + block-split trials for entries <=256 KiB).
# Signing v1+v2+v3 and carrier default events untouched.
# Size2 (section 33, 2026-12-16): spill/reload peephole in the
# compaction pass, global addresses materialized into the
# destination temporary (GOT relaxation + weak patch + verifier
# audit accept any register), cmp/add/sub immediate forms,
# zero-register slot stores, minimal GNU hash in the compact
# layout. Tail outlining was measured and rejected (raw text
# -8,192 B, deflated package +893 B: identical epilogue bytes
# already compress to almost nothing).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-gc-sections.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
if [ ! -x "$ASTER" ]; then
    echo "== building compiler (flock, serial) =="
    flock /tmp/aster-build.lock g++ -std=c++17 -O1 -Wall -Wextra \
        -Wpedantic -Werror -Isrc src/aster.cpp src/common/common.cpp \
        src/common/ast.cpp src/lexer/cn_lexer.cpp \
        src/parser/cn_parser.cpp src/parser/cn_formatter.cpp \
        src/sema/sema.cpp src/backend-aarch64/linker.cpp \
        src/packaging/packaging.cpp src/cli/cli.cpp src/ir/ir.cpp \
        src/ir/t_lowering.cpp src/parser/t_frontend/t_lexer.cpp \
        src/parser/t_frontend/t_code_a.cpp \
        src/parser/t_frontend/t_parser.cpp \
        src/parser/t_frontend/t_frontend.cpp \
        src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp \
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp \
        src/backend-dex/tj_lower.cpp \
        src/parser/java_frontend/java_frontend.cpp \
        src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
# ASTER_OLD may be pre-native-gc or only pre-dex-gc; each old-fail
# section runs only against a binary that lacks its feature
# (usage line is the capability probe).
OLD_NO_NATIVE_GC=0
OLD_NO_DEX_GC=0
OLD_NO_DEEP_GC=0
OLD_NO_RUNTIME_GC=0
OLD_NO_ROUND5=0
OLD_NO_SHENTSIZE=0
OLD_NO_JOINT=0
OLD_NO_SLIM=0
OLD_NO_SLIM4=0
OLD_NO_SLIM5=0
OLD_NO_COMPRESS=0
OLD_NO_SEEDCLEAR=0
OLD_NO_EXCRELEASE=0
OLD_NO_TEXTLIST=0
OLD_NO_SLIM6=0
OLD_NO_SIGSCHEMES=0
OLD_NO_PERFREST=0
OLD_NO_COROFIX=0
OLD_NO_REGLOADER=0
OLD_NO_STATICPROXY=0
OLD_NO_DEFAULTEVENTS=0
OLD_NO_RUNTIMESLIM=0
OLD_NO_ONDEMAND=0
OLD_NO_SIZE2=0
OLD_NO_EC=0
OLD_NO_VOLUME3=0
OLD_NO_DEFAULTEVENTS2=0
OLD_NO_ATTACHBASE=0
OLD_NO_SIZENEXT=0
OLD_NO_SQUEEZE=0
OLD_NO_SQUEEZE_B=0
OLD_NO_NR=0
if [ -n "${ASTER_OLD:-}" ]; then
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--no-gc-sections"; then
        OLD_NO_NATIVE_GC=1
    fi
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--no-dex-gc"; then
        OLD_NO_DEX_GC=1
    fi
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--export-all"; then
        OLD_NO_DEEP_GC=1
    fi
    if ! "$ASTER_OLD" --help 2>&1 | grep -q -- "--gc-weak"; then
        OLD_NO_RUNTIME_GC=1
    fi
    # Round 5 has no new flag; its link log line in the binary
    # is the capability probe (a static-leaf old binary already
    # compacts, so its old-fail section must not run).
    if ! grep -aq "NOP compaction" "$ASTER_OLD"; then
        OLD_NO_ROUND5=1
    fi
    # e_shentsize verifier check (2026-12-14 device dlopen
    # rejection of sectionless compact ELF): the diagnostic
    # string is the capability probe.
    if ! grep -aq "unsupported e_shentsize" "$ASTER_OLD"; then
        OLD_NO_SHENTSIZE=1
    fi
    if ! grep -aq "joint peer method-level" "$ASTER_OLD"; then
        OLD_NO_JOINT=1
    fi
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--debug-log"; then
        OLD_NO_SLIM=1
    fi
    # Slim round 4 (2026-12-14): register groups / JS / HAL ops /
    # peer fill blob / bridge-task completion slots. The
    # fail-closed assertion string is the capability probe.
    if ! grep -aq "task creation surface" "$ASTER_OLD"; then
        OLD_NO_SLIM4=1
    fi
    # Slim R5 (2026-12-14): carrier-handler weak slots. The
    # fail-closed assertion string is the capability probe.
    if ! grep -aq "carrier creation surface" "$ASTER_OLD"; then
        OLD_NO_SLIM5=1
    fi
    # Default compression (2026-12-14): the --no-compress flag
    # in build-t-apk help is the capability probe.
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--no-compress"; then
        OLD_NO_COMPRESS=1
    fi
    # Context-seed exception clear (2026-12-14 bench device
    # abort): the verifier diagnostic string is the probe.
    if ! grep -aq "context-seed exception clear" "$ASTER_OLD"; then
        OLD_NO_SEEDCLEAR=1
    fi
    # Exception-slot global-ref release (2026-12-15 bench
    # global reference table overflow): verifier string probe.
    if ! grep -aq "exception slot global-ref release" "$ASTER_OLD"; then
        OLD_NO_EXCRELEASE=1
    fi
    # Shadow list (section 23) / slim round 6 (section 24):
    # capability probes so each old-fail leg runs only against
    # a binary that lacks its mechanism.
    if ! grep -aq "__aster_cn_t_textlist_add" "$ASTER_OLD"; then
        OLD_NO_TEXTLIST=1
    fi
    # (The log line is built as "resources.arsc " << "pruned
    # (no app resource referenced)", so probe the contiguous
    # second half -- "resources.arsc pruned" never appears in
    # the binary and the old leg ran against slim6 binaries.)
    if ! grep -aq "pruned (no app resource referenced)" "$ASTER_OLD"; then
        OLD_NO_SLIM6=1
    fi
    # Signing schemes by minSdk (section 25): the
    # --sign-schemes flag in build-t-apk help is the probe.
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--sign-schemes"; then
        OLD_NO_SIGSCHEMES=1
    fi
    # Perf-rest (section 26, 2026-12-15): view-family onInit
    # seeding + worker-thread classloader fallback; the
    # loadClass string in the bootstrap is the probe.
    if ! grep -aq "loadClass" "$ASTER_OLD"; then
        OLD_NO_PERFREST=1
    fi
    # Coroutine receiver fix (section 27, 2026-12-15): the
    # classloader fallback called getClassLoader on the Class
    # object instead of the Activity, so it always answered
    # null on device and the bench 协程 line never appeared
    # (section 26 only guarded the shipped strings). The
    # bootstrap template text is embedded in the compiler
    # binary, so it is the capability probe.
    if ! grep -aq "call_obj(env, g_p4_activity, loader_mid" \
            "$ASTER_OLD"; then
        OLD_NO_COROFIX=1
    fi
    # Register-common app loader (section 28, 2026-12-15):
    # p7_register_common used raw FindClass, so a peer first
    # used on an await worker never registered. The
    # bootstrap template comment is the capability probe.
    if ! grep -aq "p7_register_common app-loader FindClass" \
            "$ASTER_OLD"; then
        OLD_NO_REGLOADER=1
    fi
    # Static proxy receiver slot (section 29, 2026-12-15):
    # static proxy leaves packed parameters from slot 0 while
    # their DEX descriptor carries the receiver first, so
    # every parameter shifted and the last read leftover
    # jvalue garbage. Bootstrap comment is the probe.
    if ! grep -aq "static proxy receiver slot packed null" \
            "$ASTER_OLD"; then
        OLD_NO_STATICPROXY=1
    fi
    # Default window events (section 30, 2026-12-15): the
    # verifier diagnostic string is the probe.
    if ! grep -aq "carrier default events" "$ASTER_OLD"; then
        OLD_NO_DEFAULTEVENTS=1
    fi
    # Runtime-slim (section 31, 2026-12-15): peephole + T0 ICF +
    # hidden TLS + log-wrapper strip + leaf DeleteLocalRef; the
    # generated p7_delete_local helper name is the probe.
    if ! grep -aq "p7_delete_local" "$ASTER_OLD"; then
        OLD_NO_RUNTIMESLIM=1
    fi
    # Ondemand-pack (section 32, 2026-12-16): runtime module
    # on-demand (log-module strip completion) + data packing
    # (strtab suffix sharing, deflate optimal parse); the
    # --no-ondemand-pack flag in build-t-apk help is the probe.
    if ! "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q -- "--no-ondemand-pack"; then
        OLD_NO_ONDEMAND=1
    fi
    # Size2 (section 33, 2026-12-16): spill/reload peephole,
    # dest-reg global address, cmp/add/sub immediate, zero
    # store, minimal GNU hash; the weak-patch diagnostic string
    # is the capability probe.
    if ! grep -aq "ADRP Rd / ADD Rd,Rd" "$ASTER_OLD"; then
        OLD_NO_SIZE2=1
    fi
    # EC P-256 signing (section 34, 2026-12-16): generated debug
    # keys are EC P-256 (v1 CERT.EC, v2/v3 algorithm 0x0201);
    # RSA keys remain readable. The EC-only diagnostic string is
    # the capability probe.
    if ! grep -aq "only EC P-256 (prime256v1)" "$ASTER_OLD"; then
        OLD_NO_EC=1
    fi
    # Volume3 (section 35, 2026-12-16): cert/needed/entry-stub/
    # short-name/CBZ/code-item-sharing pack; the verifier
    # diagnostic string is the capability probe.
    if ! grep -aq "DT_NEEDED exact" "$ASTER_OLD"; then
        OLD_NO_VOLUME3=1
    fi
    # Default events round 2 (section 36, 2026-12-17): the
    # object-hook setter name in the bootstrap template is
    # the capability probe.
    if ! grep -aq "td_set_window_object_hook" "$ASTER_OLD"; then
        OLD_NO_DEFAULTEVENTS2=1
    fi
    # Detached window-peer attachBaseContext (section 36
    # fix, 2026-12-18): the method name in the bootstrap
    # template is the capability probe. The 2026-12-17
    # mBase-field seed is the old shape under test.
    if ! grep -aq "attachBaseContext" "$ASTER_OLD"; then
        OLD_NO_ATTACHBASE=1
    fi
    # Size-next (section 37, 2026-12-18): APS2 packed
    # relocations + two-entry section table + redundant
    # reload peephole; the verifier diagnostic string is the
    # capability probe.
    if ! grep -aq "compact elf shape" "$ASTER_OLD"; then
        OLD_NO_SIZENEXT=1
    fi
    # Size squeeze (section 38, 2026-12-19): deep-chain
    # deflate + truthful compact section table + carrier
    # RegisterNatives descriptor tables; the verifier
    # diagnostic string is the capability probe.
    if ! grep -aq "relocation sections truthful" "$ASTER_OLD"; then
        OLD_NO_SQUEEZE=1
    fi
    # Size squeeze round 2 (section 39, 2026-12-19): linker
    # pair fusion (stp/ldrsw) + redundant MOV Wd,Wd removal +
    # deflate Pareto-candidate DP; the parse-cache format
    # string is the capability probe.
    if ! grep -aq "pkg-deflate-v3" "$ASTER_OLD"; then
        OLD_NO_SQUEEZE_B=1
    fi
    # Carrier nr registration (section 40, 2026-12-19): the
    # verifier diagnostic string is the capability probe.
    if ! grep -aq "carrier nr registration" "$ASTER_OLD"; then
        OLD_NO_NR=1
    fi
fi

# Independent ELF64 reader (section headers + .dynsym + .rela.dyn
# from the ELF spec, not emitter tables). Prints one fact per line.
cat > "$WORK/elfprobe.py" <<'PYEOF'
import struct, sys, zipfile
path = sys.argv[1]
if path.endswith(".apk"):
    z = zipfile.ZipFile(path)
    so_name = [n for n in z.namelist() if n.endswith(".so")][0]
    so = z.read(so_name)
else:
    so = open(path, "rb").read()
print("so_size", len(so))
shoff, = struct.unpack_from("<Q", so, 0x28)
shnum, shstrndx = struct.unpack_from("<HH", so, 0x3c)
secs = []
if shoff and shnum and shstrndx:
    secs = [list(struct.unpack_from("<IIQQQQIIQQ", so, shoff + i * 64))
            for i in range(shnum)]
    shstr = secs[shstrndx]
    for s in secs:
        e = so.index(b"\0", shstr[4] + s[0])
        s.append(so[shstr[4] + s[0]:e].decode())
        print("section", s[-1], s[5])
else:
    # Compact release shape: two-entry section table (null +
    # .text, e_shstrndx=0; size-next). Read .dynsym through
    # PT_DYNAMIC + DT_GNU_HASH (ELF spec), the same surface
    # the loader binds through.
    print("section_headers minimal", shnum)
    phoff, = struct.unpack_from("<Q", so, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", so, 0x36)
    dyn_off = dyn_size = 0
    for i in range(phnum):
        p_type, _f, p_off, _v, _p, p_filesz, _m, _a = \
            struct.unpack_from("<IIQQQQQQ", so, phoff + i * phentsize)
        if p_type == 2:
            dyn_off, dyn_size = p_off, p_filesz
    tags = {}
    for off in range(dyn_off, dyn_off + dyn_size, 16):
        tag, val = struct.unpack_from("<qQ", so, off)
        if tag == 0:
            break
        tags[tag] = val
    # vaddr == file offset in these images (load base 0).
    symtab, strtab = tags[6], tags[5]
    gnu = tags[0x6ffffef5]
    nbuckets, symoffset, bloom_size, _shift = \
        struct.unpack_from("<IIII", so, gnu)
    buckets = gnu + 16 + 8 * bloom_size
    chain = buckets + 4 * nbuckets
    nsym = symoffset
    for i in range(nbuckets):
        start, = struct.unpack_from("<I", so, buckets + 4 * i)
        if not start:
            continue
        j = start
        while True:
            h, = struct.unpack_from("<I", so, chain + 4 * (j - symoffset))
            j += 1
            if h & 1:
                break
        nsym = max(nsym, j)
    # Undefined imports follow the defined run; walk until the
    # string table (dynsym ends where dynstr begins here, but
    # bound by DT_STRTAB only when it follows).
    if strtab > symtab:
        nsym = max(nsym, (strtab - symtab) // 24)
    dyn = []
    for i in range(nsym):
        nm, info, _o, shndx, val, size = struct.unpack_from(
            "<IBBHQQ", so, symtab + i * 24)
        e = so.index(b"\0", strtab + nm)
        dyn.append((so[strtab + nm:e].decode(), shndx, val, size))
    defined = {n: (v, sz) for n, sh, v, sz in dyn if sh != 0 and n}
    for pat in sys.argv[2:]:
        hits = [n for n in defined if pat in n]
        print("count", pat, len(hits))
        for n in sorted(hits):
            print("sym", n, defined[n][0], defined[n][1])
    sys.exit(0)
def syms(name):
    m = [x for x in secs if x[-1] == name]
    if not m:
        return []
    s = m[0]
    t = secs[s[6]]
    out = []
    for i in range(s[5] // 24):
        nm, info, _o, shndx, val, size = struct.unpack_from(
            "<IBBHQQ", so, s[4] + i * 24)
        e = so.index(b"\0", t[4] + nm)
        out.append((so[t[4] + nm:e].decode(), shndx, val, size))
    return out
dyn = syms(".dynsym")
defined = {n: (v, sz) for n, sh, v, sz in dyn if sh != 0 and n}
for pat in sys.argv[2:]:
    hits = [n for n in defined if pat in n]
    print("count", pat, len(hits))
    for n in sorted(hits):
        print("sym", n, defined[n][0], defined[n][1])
# RELATIVE relocations landing in .data: slot -> addend target value.
data = [x for x in secs if x[-1] == ".data"]
rela = [x for x in secs if x[-1] == ".rela.dyn"]
if data and rela:
    d, r = data[0], rela[0]
    by_val = {}
    for n, (v, _sz) in defined.items():
        by_val.setdefault(v, n)
    for i in range(r[5] // 24):
        off, info, add = struct.unpack_from("<QQq", so, r[4] + i * 24)
        if d[3] <= off < d[3] + d[5]:
            print("data_reloc", off - d[3], info & 0xffffffff,
                  by_val.get(add, add))
PYEOF

# --- 1. data-relocation edges (link-so) -----------------------------
cat > "$WORK/table.ast" <<'EOF'
struct Ops { run: ptr }
fn used_fn() : i32 { return 1; }
fn table_fn() : i32 { return 3; }
fn dead_fn() : i32 { return 2; }
fn dead_table_fn() : i32 { return 4; }
let ops : Ops = Ops { table_fn };
let dead_ops : Ops = Ops { dead_table_fn };
fn ANativeActivity_onCreate(a: ptr, b: ptr, c: i64) : void {
    let p: ptr = ops.run;
    let x: i32 = used_fn();
}
EOF
"$ASTER" build-obj --pic "$WORK/table.ast" -o "$WORK/table.o" >/dev/null
"$ASTER" link-so --gc-sections --verbose "$WORK/table.o" \
    -o "$WORK/table.so" > "$WORK/table.out" 2>&1 \
    || { cat "$WORK/table.out"; fail "table link-so"; }
grep -q "gc-sections kept" "$WORK/table.out" \
    || { cat "$WORK/table.out"; fail "gc skipped on data relocations"; }
python3 "$WORK/elfprobe.py" "$WORK/table.so" \
    used_fn table_fn dead_fn dead_table_fn ops dead_ops \
    > "$WORK/table.probe"
grep -q "^count used_fn 1$" "$WORK/table.probe" || fail "used_fn pruned"
grep -q "^count table_fn 1$" "$WORK/table.probe" \
    || fail "data-reloc target table_fn pruned"
grep -q "^count dead_fn 0$" "$WORK/table.probe" || fail "dead_fn kept"
grep -q "^count dead_table_fn 0$" "$WORK/table.probe" \
    || fail "dead table target kept"
grep -q "^count dead_ops 0$" "$WORK/table.probe" || fail "dead_ops kept"
# The kept slot must still relocate to table_fn after compaction:
# exactly one .data RELATIVE (1027) naming table_fn, none naming
# dead_table_fn.
grep -q "^data_reloc .* 1027 table_fn$" "$WORK/table.probe" \
    || { cat "$WORK/table.probe"; fail "data reloc slot not remapped to table_fn"; }
if grep -q "dead_table_fn$" "$WORK/table.probe"; then
    fail "dead data reloc survived"
fi
pass "data-relocation edges: live table target kept+remapped, dead table dropped"

# Same edges through the static linker (link-obj gc): the table
# slot must land on table_fn in the final image, dead code gone.
cat > "$WORK/table-main.ast" <<'EOF'
struct Ops { run: fn() : i32 }
fn table_fn() : i32 { return 3; }
fn dead_fn() : i32 { return 2; }
let ops : Ops = Ops { table_fn };
fn main() : i32 {
    return ops.run();
}
EOF
"$ASTER" build-obj "$WORK/table-main.ast" -o "$WORK/table-main.o" >/dev/null
"$ASTER" link-obj --gc-sections --verbose "$WORK/table-main.o" \
    -o "$WORK/table-main" > "$WORK/table-main.out" 2>&1 \
    || { cat "$WORK/table-main.out"; fail "table-main link-obj"; }
grep -q "gc-sections kept" "$WORK/table-main.out" \
    || { cat "$WORK/table-main.out"; fail "link-obj gc skipped"; }
if command -v qemu-aarch64 >/dev/null 2>&1; then
    set +e
    qemu-aarch64 "$WORK/table-main"
    rc=$?
    set -e
    [ "$rc" -eq 3 ] || fail "table-main exit $rc != 3 (slot target wrong)"
fi
pass "link-obj gc: data slot resolves to table_fn (exit 3 under qemu)"

if [ "$OLD_NO_NATIVE_GC" -eq 1 ]; then
    "$ASTER_OLD" build-obj --pic "$WORK/table.ast" \
        -o "$WORK/table-old.o" >/dev/null
    "$ASTER_OLD" link-so --gc-sections --verbose "$WORK/table-old.o" \
        -o "$WORK/table-old.so" > "$WORK/table-old.out" 2>&1 \
        || { cat "$WORK/table-old.out"; fail "old table link-so"; }
    grep -q "gc-sections skipped (data relocations present" \
        "$WORK/table-old.out" \
        || { cat "$WORK/table-old.out"; fail "old binary did not skip (old-fail shape gone)"; }
    python3 "$WORK/elfprobe.py" "$WORK/table-old.so" dead_fn \
        > "$WORK/table-old.probe"
    grep -q "^count dead_fn 1$" "$WORK/table-old.probe" \
        || fail "old binary pruned dead_fn (old-fail shape gone)"
    pass "old binary: gc skipped whole on data relocations, dead_fn exported"
fi

# --- 2. .t probe: dead class pruned, roots kept, stripped -----------
cat > "$WORK/probe.t" <<'EOF'
包名 示例.裁包探针
类 主窗口
    方法 用到的方法() : 整数
        返回 1
    结束 方法
    方法 没用到的方法() : 整数
        返回 2
    结束 方法
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类
类 死类
    方法 死方法甲() : 整数
        返回 3
    结束 方法
    方法 死方法乙() : 整数
        返回 4
    结束 方法
结束 类
EOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --package com.example.gc_probe --label probe --so-name probe \
        "$WORK/probe.t" -o "$WORK/probe-$carrier.apk" \
        > "$WORK/probe-$carrier.out" 2>&1 \
        || { cat "$WORK/probe-$carrier.out"; fail "probe $carrier build"; }
    grep -q "gc-sections kept" "$WORK/probe-$carrier.out" \
        || { cat "$WORK/probe-$carrier.out"; fail "probe $carrier no gc line"; }
    "$ASTER" verify-t-apk "$WORK/probe-$carrier.apk" \
        > "$WORK/probe-$carrier.verify" 2>&1 \
        || { cat "$WORK/probe-$carrier.verify"; fail "probe $carrier verify"; }
    grep -q "gc entry roots" "$WORK/probe-$carrier.verify" \
        || fail "probe $carrier verify lacks gc entry roots check"
    python3 "$WORK/elfprobe.py" "$WORK/probe-$carrier.apk" \
        class_thunk vtable_value Java_ ANativeActivity_onCreate \
        JNI_OnLoad > "$WORK/probe-$carrier.probe"
    # Export restriction: internal symbols are hidden by default;
    # only the platform entry names are in .dynsym.
    grep -q "^count class_thunk 0$" "$WORK/probe-$carrier.probe" \
        || { cat "$WORK/probe-$carrier.probe"; fail "probe $carrier internal thunks exported"; }
    grep -q "^count vtable_value 0$" "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier internal vtable exported"
    # Volume3: the activity carrier no longer exports the dead
    # ANativeActivity_onCreate stub; the native carrier keeps
    # it. The nr bootstrap is the only Java_ root (it binds
    # n0..nj by RegisterNatives): activity 2 (JNI_OnLoad+nr),
    # native 3 (+ANativeActivity_onCreate).
    if [ "$carrier" = native ]; then roots=3; else roots=2; fi
    grep -q "exports restricted to $roots platform entry" \
        "$WORK/probe-$carrier.out" \
        || fail "probe $carrier export restriction line missing"
    # Dead class gone, inspected through --export-all: only the
    # entry class's vtable survives pruning; its two thunks are
    # undispatched, so R2 slot reachability weakens them too
    # (section 10 covers the dispatched-kept leg).
    "$ASTER" build-t-apk --carrier $carrier --export-all \
        --package com.example.gc_probe --label probe --so-name probe \
        "$WORK/probe.t" -o "$WORK/probe-$carrier-exportall.apk" \
        > "$WORK/probe-$carrier-exportall.out" 2>&1 \
        || { cat "$WORK/probe-$carrier-exportall.out"; fail "probe $carrier export-all build"; }
    python3 "$WORK/elfprobe.py" "$WORK/probe-$carrier-exportall.apk" \
        class_thunk vtable_value > "$WORK/probe-$carrier-exportall.probe"
    grep -q "^count class_thunk 0$" "$WORK/probe-$carrier-exportall.probe" \
        || { cat "$WORK/probe-$carrier-exportall.probe"; fail "probe $carrier dead thunks kept"; }
    grep -q "^count vtable_value 1$" "$WORK/probe-$carrier-exportall.probe" \
        || fail "probe $carrier dead vtable kept"
    grep -q "^count Java_ 1$" "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier Java_ roots incomplete"
    grep -q "Java_com_example_gc_1probe_TieDirectActivity_nr" \
        "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier JNI underscore escaping wrong"
    if [ "$carrier" = native ]; then
        grep -q "^count ANativeActivity_onCreate 1$" \
            "$WORK/probe-$carrier.probe" || fail "probe $carrier native root missing"
    else
        grep -q "^count ANativeActivity_onCreate 0$" \
            "$WORK/probe-$carrier.probe" || fail "probe $carrier dead native stub exported"
    fi
    grep -q "^count JNI_OnLoad 1$" "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier JNI_OnLoad missing"
    if grep -q "^section .symtab" "$WORK/probe-$carrier.probe"; then
        fail "probe $carrier not stripped by default"
    fi
    pass "probe $carrier: dead class pruned, exports restricted to $roots roots, stripped, verify PASS"
done

# --- 3. opt-outs keep the whole library ------------------------------
"$ASTER" build-t-apk --carrier activity --no-gc-sections --no-strip --export-all \
    --package com.example.gc_probe --label probe --so-name probe \
    "$WORK/probe.t" -o "$WORK/probe-whole.apk" \
    > "$WORK/probe-whole.out" 2>&1 \
    || { cat "$WORK/probe-whole.out"; fail "probe whole build"; }
if grep -q "gc-sections kept" "$WORK/probe-whole.out"; then
    fail "--no-gc-sections still pruned"
fi
python3 "$WORK/elfprobe.py" "$WORK/probe-whole.apk" class_thunk \
    > "$WORK/probe-whole.probe"
grep -q "^count class_thunk 4$" "$WORK/probe-whole.probe" \
    || fail "--no-gc-sections dropped dead thunks"
grep -q "^section .symtab" "$WORK/probe-whole.probe" \
    || fail "--no-strip dropped .symtab"
"$ASTER" verify-t-apk "$WORK/probe-whole.apk" >/dev/null 2>&1 \
    || fail "probe whole verify"
pass "--no-gc-sections/--no-strip ship the whole library, verify PASS"

if [ "$OLD_NO_NATIVE_GC" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.gc_probe --label probe --so-name probe \
        "$WORK/probe.t" -o "$WORK/probe-old.apk" \
        > "$WORK/probe-old.out" 2>&1 \
        || { cat "$WORK/probe-old.out"; fail "old probe build"; }
    if grep -q "gc-sections kept" "$WORK/probe-old.out"; then
        fail "old binary pruned (old-fail shape gone)"
    fi
    python3 "$WORK/elfprobe.py" "$WORK/probe-old.apk" class_thunk \
        > "$WORK/probe-old.probe"
    grep -q "^count class_thunk 4$" "$WORK/probe-old.probe" \
        || fail "old binary dropped dead thunks (old-fail shape gone)"
    grep -q "^section .symtab" "$WORK/probe-old.probe" \
        || fail "old binary stripped (old-fail shape gone)"
    pass "old binary: no pruning, no strip, dead class shipped whole"
fi

# --- 4. greeting still builds + verifies both carriers ---------------
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --package com.example.greeting --label 问候 --so-name greeting \
        examples/t-greeting/main.t -o "$WORK/greeting-$carrier.apk" \
        > "$WORK/greeting-$carrier.out" 2>&1 \
        || { cat "$WORK/greeting-$carrier.out"; fail "greeting $carrier build"; }
    "$ASTER" verify-t-apk "$WORK/greeting-$carrier.apk" >/dev/null 2>&1 \
        || fail "greeting $carrier verify"
done
pass "greeting dual-carrier builds pruned + verify PASS"

# --- 5. P7 embedded demo: submit/monitor gates reachable -------------
# The known-jobject fail-closed strings for submit/monitor live in
# bootstrap helpers only a program using those paths keeps; the
# embedded demo does, so pruning must retain them (and the
# Runnable carrier registration) while dropping the rest.
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier --debug-log \
        --package com.example.p7embedded --label P7e嵌入演示 \
        --so-name p7embedded \
        examples/p7-embedded-demo/main.t \
        -o "$WORK/p7-embedded-$carrier.apk" \
        > "$WORK/p7-embedded-$carrier.out" 2>&1 \
        || { cat "$WORK/p7-embedded-$carrier.out"; fail "embedded $carrier build"; }
    "$ASTER" verify-t-apk "$WORK/p7-embedded-$carrier.apk" \
        >/dev/null 2>&1 || fail "embedded $carrier verify"
    python3 - "$WORK/p7-embedded-$carrier.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = [z.read(n) for n in z.namelist() if n.endswith(".so")][0]
for msg in (b"p7 submit: target is not a noted jobject",
            b"p7 monitor enter: unnoted value"):
    assert msg in so, msg
print("submit/monitor gate strings present")
PYEOF
done
pass "P7 embedded demo dual-carrier pruned + verify PASS, submit/monitor gates kept"

# --- 6. dex-gc: unreachable dependency classes pruned ---------------
# The annotation jar converts whole (66 classes); the greeting
# probe reaches none of them, so dex-gc must keep only the carrier
# class. --no-dex-gc ships all 67. Mutants rename a root class /
# a RegisterNatives target method inside the DEX string pool
# (sort order preserved, SHA-1/Adler32 repaired, in-place in the
# APK): the verifier must fail naming the missing root, where the
# pre-dex-gc verifier passed both mutants.
cat > "$WORK/dexprobe.py" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
dex = z.read("classes.dex")
def u32(o):
    return struct.unpack_from("<I", dex, o)[0]
print("dex_size", len(dex))
print("class_defs", u32(96))
PYEOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --package com.example.gc_probe --label probe --so-name probe \
        --dependency 依赖库/androidx/annotation-1.3.0.jar \
        examples/t-greeting/main.t -o "$WORK/dexgc-$carrier.apk" \
        > "$WORK/dexgc-$carrier.out" 2>&1 \
        || { cat "$WORK/dexgc-$carrier.out"; fail "dexgc $carrier build"; }
    grep -q "dex-gc kept 1/67 classes" "$WORK/dexgc-$carrier.out" \
        || { cat "$WORK/dexgc-$carrier.out"; fail "dexgc $carrier did not prune dependency classes"; }
    python3 "$WORK/dexprobe.py" "$WORK/dexgc-$carrier.apk" \
        > "$WORK/dexgc-$carrier.probe"
    grep -q "^class_defs 1$" "$WORK/dexgc-$carrier.probe" \
        || { cat "$WORK/dexgc-$carrier.probe"; fail "dexgc $carrier class_defs != 1"; }
    "$ASTER" verify-t-apk "$WORK/dexgc-$carrier.apk" \
        > "$WORK/dexgc-$carrier.verify" 2>&1 \
        || { cat "$WORK/dexgc-$carrier.verify"; fail "dexgc $carrier verify"; }
    grep -q "PASS dex gc roots" "$WORK/dexgc-$carrier.verify" \
        || fail "dexgc $carrier verify lacks dex gc roots check"
done
pass "dex-gc dual-carrier: 66 unreachable dependency classes pruned, carrier root kept, verify PASS"

"$ASTER" build-t-apk --carrier activity --no-dex-gc \
    --package com.example.gc_probe --label probe --so-name probe \
    --dependency 依赖库/androidx/annotation-1.3.0.jar \
    examples/t-greeting/main.t -o "$WORK/dexgc-whole.apk" \
    > "$WORK/dexgc-whole.out" 2>&1 \
    || { cat "$WORK/dexgc-whole.out"; fail "dexgc whole build"; }
grep -q "dex-gc disabled (--no-dex-gc): 67 classes" \
    "$WORK/dexgc-whole.out" \
    || { cat "$WORK/dexgc-whole.out"; fail "--no-dex-gc line missing"; }
python3 "$WORK/dexprobe.py" "$WORK/dexgc-whole.apk" \
    > "$WORK/dexgc-whole.probe"
grep -q "^class_defs 67$" "$WORK/dexgc-whole.probe" \
    || fail "--no-dex-gc dropped dependency classes"
"$ASTER" verify-t-apk "$WORK/dexgc-whole.apk" >/dev/null 2>&1 \
    || fail "dexgc whole verify"
pass "--no-dex-gc ships the whole DEX class set, verify PASS"

# Mutants: rename one string-pool entry in place (same length,
# sort order preserved), repair DEX SHA-1 + Adler32, splice back
# into the APK at the same offset. Everything else stays valid,
# so only the dex-gc root check can catch them. The splice needs
# a STORED dex entry, so the mutant source is built
# --no-compress (default packaging deflates entries).
"$ASTER" build-t-apk --carrier activity --no-compress \
    --package com.example.gc_probe --label probe --so-name probe \
    --dependency 依赖库/androidx/annotation-1.3.0.jar \
    examples/t-greeting/main.t -o "$WORK/dexgc-mutant-src.apk" \
    > "$WORK/dexgc-mutant-src.out" 2>&1 \
    || { cat "$WORK/dexgc-mutant-src.out"; fail "dexgc mutant source build"; }
cat > "$WORK/dexmutant.py" <<'PYEOF'
import hashlib, struct, sys, zipfile, zlib
apk_path, needle, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
apk = bytearray(open(apk_path, "rb").read())
z = zipfile.ZipFile(apk_path)
info = z.getinfo("classes.dex")
dex = bytearray(z.read("classes.dex"))
def u32(o):
    return struct.unpack_from("<I", dex, o)[0]
count, soff = u32(56), u32(60)
def pool_string(idx):
    o = u32(soff + 4 * idx)
    p = o
    while dex[p] & 0x80:
        p += 1
    p += 1
    e = dex.index(b"\0", p)
    return o, p, dex[p:e].decode()
strings = [pool_string(i) for i in range(count)]
target = [i for i, (_o, _p, s) in enumerate(strings) if s == needle]
assert len(target) == 1, (needle, target)
i = target[0]
_o, p, s = strings[i]
prev_s = strings[i - 1][2] if i > 0 else ""
next_s = strings[i + 1][2] if i + 1 < count else "\U0010ffff"
mutated = None
for pos in range(len(s) - 1, -1, -1):
    if not s[pos].isalnum():
        continue  # keep descriptor shape (L...;, slashes, dots)
    for ch in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789":
        if ch == s[pos]:
            continue
        cand = s[:pos] + ch + s[pos + 1:]
        if prev_s < cand < next_s and cand != s:
            mutated = cand
            break
    if mutated:
        break
assert mutated, needle
dex[p:p + len(s)] = mutated.encode()
# DEX header: magic[0:8], Adler32 checksum[8:12], SHA-1
# signature[12:32] over bytes[32:], file_size at 32.
dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
struct.pack_into("<I", dex, 8, zlib.adler32(bytes(dex[12:])))
# Splice into the APK: local header at header_offset, data after
# the name/extra fields; the entry is stored uncompressed.
lh = info.header_offset
assert apk[lh:lh + 4] == b"PK\x03\x04"
nlen, elen = struct.unpack_from("<HH", apk, lh + 26)
data_off = lh + 30 + nlen + elen
assert bytes(apk[data_off:data_off + len(dex)]) == z.read("classes.dex")
apk[data_off:data_off + len(dex)] = dex
# Repair the entry CRC32 in the local header and the central
# directory so only the root check can catch the mutant.
crc = zlib.crc32(bytes(dex))
struct.pack_into("<I", apk, lh + 14, crc)
pos = 0
while True:
    pos = apk.find(b"PK\x01\x02", pos)
    assert pos >= 0
    cnlen, celen, cclen = struct.unpack_from("<HHH", apk, pos + 28)
    cname = bytes(apk[pos + 46:pos + 46 + cnlen]).decode()
    if cname == "classes.dex":
        struct.pack_into("<I", apk, pos + 16, crc)
        break
    pos += 46 + cnlen + celen + cclen
open(out_path, "wb").write(apk)
print("mutated", needle, "->", mutated)
PYEOF
python3 "$WORK/dexmutant.py" "$WORK/dexgc-mutant-src.apk" \
    "Lcom/example/gc_probe/TieDirectActivity;" \
    "$WORK/dexgc-mutant-root.apk"
if "$ASTER" verify-t-apk "$WORK/dexgc-mutant-root.apk" \
        > "$WORK/dexgc-mutant-root.verify" 2>&1; then
    fail "mutant root class removal passed verify"
fi
grep -q "FAIL dex gc roots: missing root(s): <activity> com/example/gc_probe/TieDirectActivity" \
    "$WORK/dexgc-mutant-root.verify" \
    || { grep -E "FAIL" "$WORK/dexgc-mutant-root.verify"; fail "mutant root not named by dex gc roots check"; }
python3 "$WORK/dexmutant.py" "$WORK/dexgc-mutant-src.apk" \
    "na" "$WORK/dexgc-mutant-native.apk"
if "$ASTER" verify-t-apk "$WORK/dexgc-mutant-native.apk" \
        > "$WORK/dexgc-mutant-native.verify" 2>&1; then
    fail "mutant RegisterNatives target rename passed verify"
fi
grep -q "FAIL dex gc roots: missing root(s): RegisterNatives target com/example/gc_probe/TieDirectActivity.nA" \
    "$WORK/dexgc-mutant-native.verify" \
    || { grep -E "FAIL" "$WORK/dexgc-mutant-native.verify"; fail "mutant native target not named by dex gc roots check"; }
pass "mutants: removed root class and renamed RegisterNatives target fail verify by name"

if [ "$OLD_NO_DEX_GC" -eq 1 ]; then
    # Old binary: no dex pruning (67 classes shipped, no dex-gc
    # line) and its verifier passes both mutants (no root check).
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.gc_probe --label probe --so-name probe \
        --dependency 依赖库/androidx/annotation-1.3.0.jar \
        examples/t-greeting/main.t -o "$WORK/dexgc-old.apk" \
        > "$WORK/dexgc-old.out" 2>&1 \
        || { cat "$WORK/dexgc-old.out"; fail "old dexgc build"; }
    if grep -q "dex-gc kept" "$WORK/dexgc-old.out"; then
        fail "old binary pruned DEX (old-fail shape gone)"
    fi
    python3 "$WORK/dexprobe.py" "$WORK/dexgc-old.apk" \
        > "$WORK/dexgc-old.probe"
    grep -q "^class_defs 67$" "$WORK/dexgc-old.probe" \
        || fail "old binary dropped dependency classes (old-fail shape gone)"
    "$ASTER_OLD" verify-t-apk "$WORK/dexgc-mutant-root.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier caught root mutant (old-fail shape gone)"
    "$ASTER_OLD" verify-t-apk "$WORK/dexgc-mutant-native.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier caught native mutant (old-fail shape gone)"
    pass "old binary: DEX shipped whole, verifier passes both mutants"
fi


# --- 7. deep-gc: lazy peer registration, peer roots, exports -----
# link-so --export-only: only the named entry is in .dynsym, the
# internal call/table targets stay hidden but linked (the data
# slot still relocates into .text), and naming an undefined
# export fails closed.
"$ASTER" link-so --gc-sections --verbose \
    --export-only ANativeActivity_onCreate "$WORK/table.o" \
    -o "$WORK/table-export.so" > "$WORK/table-export.out" 2>&1 \
    || { cat "$WORK/table-export.out"; fail "table export-only link-so"; }
python3 "$WORK/elfprobe.py" "$WORK/table-export.so" \
    ANativeActivity_onCreate used_fn table_fn ops \
    > "$WORK/table-export.probe"
grep -q "^count ANativeActivity_onCreate 1$" "$WORK/table-export.probe" \
    || fail "export-only dropped the named entry"
grep -q "^count used_fn 0$" "$WORK/table-export.probe" \
    || fail "export-only exported internal used_fn"
grep -q "^count table_fn 0$" "$WORK/table-export.probe" \
    || fail "export-only exported internal table_fn"
grep -q "^count ops 0$" "$WORK/table-export.probe" \
    || fail "export-only exported internal ops global"
grep -q "^data_reloc .* 1027 " "$WORK/table-export.probe" \
    || { cat "$WORK/table-export.probe"; fail "export-only lost the data slot relocation"; }
if "$ASTER" link-so --gc-sections --export-only no_such_symbol \
        "$WORK/table.o" -o "$WORK/table-badexport.so" \
        > "$WORK/table-badexport.out" 2>&1; then
    fail "export-only accepted an undefined export name"
fi
grep -q "no_such_symbol" "$WORK/table-badexport.out" \
    || fail "undefined export not named"
pass "link-so --export-only: entry exported, internals hidden, undefined name fails closed"

# Peer fixture: two peer classes, entry reaches neither (no
# selftest). Both peers must prune from DEX and native (no
# nativeRegister export, carrier-only DEX). Naming one peer in
# a class_of-style string literal roots exactly that peer, with
# its <clinit> lazy-registration hook in DEX and its
# Java_..._nativeRegister export in .dynsym.
cat > "$WORK/peerprobe.t" <<'EOF'
包名 示例.裁包Peer探针
类 计数器
    变量 值 : 整数
    方法 增加(步长 : 整数) : 整数
        值 = 值 + 步长
        返回 值
    结束 方法
结束 类
类 未用类
    变量 值 : 整数
    方法 增加(步长 : 整数) : 整数
        值 = 值 + 步长
        返回 值
    结束 方法
结束 类
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --package com.example.gc_peer --label peer --so-name peer \
    --peer-class 计数器 --peer-class 未用类 \
    "$WORK/peerprobe.t" -o "$WORK/peer-pruned.apk" \
    > "$WORK/peer-pruned.out" 2>&1 \
    || { cat "$WORK/peer-pruned.out"; fail "peer pruned build"; }
grep -q "dex-gc kept 1/3 classes" "$WORK/peer-pruned.out" \
    || { grep "dex-gc" "$WORK/peer-pruned.out"; fail "unreached peers not pruned from DEX"; }
python3 "$WORK/elfprobe.py" "$WORK/peer-pruned.apk" nativeRegister \
    > "$WORK/peer-pruned.probe"
grep -q "^count nativeRegister 0$" "$WORK/peer-pruned.probe" \
    || fail "pruned peer nativeRegister exported"
"$ASTER" verify-t-apk "$WORK/peer-pruned.apk" >/dev/null 2>&1 \
    || fail "peer pruned verify"
pass "unreached peers pruned from DEX and native, verify PASS"

sed 's/显示问候("hi")/显示问候("计数器")/' "$WORK/peerprobe.t" \
    > "$WORK/peerprobe-named.t"
"$ASTER" build-t-apk --carrier activity \
    --package com.example.gc_peer --label peer --so-name peer \
    --peer-class 计数器 --peer-class 未用类 \
    "$WORK/peerprobe-named.t" -o "$WORK/peer-named.apk" \
    > "$WORK/peer-named.out" 2>&1 \
    || { cat "$WORK/peer-named.out"; fail "peer named build"; }
# Precise class-of (2026-12-14): a class-name string literal
# alone does not root the peer -- only a kept
# __aster_cn_t_class_of call site naming it does. The old
# source scan rooted 自定义组件 in the template from a dead
# library assignment and amplified to 20 peers via closure.
grep -q "dex-gc kept 1/3 classes" "$WORK/peer-named.out" \
    || { grep "dex-gc" "$WORK/peer-named.out"; fail "bare class-name literal still roots peer"; }
python3 "$WORK/elfprobe.py" "$WORK/peer-named.apk" nativeRegister \
    > "$WORK/peer-named.probe"
grep -q "^count nativeRegister 0$" "$WORK/peer-named.probe" \
    || { cat "$WORK/peer-named.probe"; fail "bare literal kept a nativeRegister export"; }
"$ASTER" verify-t-apk "$WORK/peer-named.apk" \
    > "$WORK/peer-named.verify" 2>&1 \
    || { cat "$WORK/peer-named.verify"; fail "peer named verify"; }
grep -q "PASS dex gc roots" "$WORK/peer-named.verify" \
    || fail "peer named verify lacks dex gc roots"
pass "bare class-name literal does not root peer (precise class-of)"

# DEX debug strip: dependency DEX carries debug_info by default
# in the old shape; deep-gc strips it, --keep-dex-debug keeps it.
cat > "$WORK/dexdebug.py" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
dex = z.read("classes.dex")
def u32(o):
    return struct.unpack_from("<I", dex, o)[0]
mo = u32(52)
types = set()
for i in range(u32(mo)):
    t, _u, _sz, _off = struct.unpack_from("<HHII", dex, mo + 4 + i * 12)
    types.add(t)
print("debug_info", 1 if 0x2003 in types else 0)
PYEOF
"$ASTER" build-t-apk --carrier activity --no-dex-gc \
    --package com.example.gc_probe --label probe --so-name probe \
    --dependency 依赖库/androidx/annotation-1.3.0.jar \
    examples/t-greeting/main.t -o "$WORK/dexdebug-strip.apk" \
    > "$WORK/dexdebug-strip.out" 2>&1 \
    || { cat "$WORK/dexdebug-strip.out"; fail "dex debug strip build"; }
grep -q "dex debug stripped" "$WORK/dexdebug-strip.out" \
    || fail "dex debug strip line missing"
python3 "$WORK/dexdebug.py" "$WORK/dexdebug-strip.apk" \
    > "$WORK/dexdebug-strip.probe"
grep -q "^debug_info 0$" "$WORK/dexdebug-strip.probe" \
    || fail "debug_info section survived strip"
"$ASTER" build-t-apk --carrier activity --no-dex-gc --keep-dex-debug \
    --package com.example.gc_probe --label probe --so-name probe \
    --dependency 依赖库/androidx/annotation-1.3.0.jar \
    examples/t-greeting/main.t -o "$WORK/dexdebug-keep.apk" \
    > "$WORK/dexdebug-keep.out" 2>&1 \
    || { cat "$WORK/dexdebug-keep.out"; fail "dex debug keep build"; }
python3 "$WORK/dexdebug.py" "$WORK/dexdebug-keep.apk" \
    > "$WORK/dexdebug-keep.probe"
grep -q "^debug_info 1$" "$WORK/dexdebug-keep.probe" \
    || fail "--keep-dex-debug dropped debug_info"
pass "DEX debug info stripped by default, --keep-dex-debug keeps it"

if [ "$OLD_NO_DEEP_GC" -eq 1 ]; then
    # Old binary: every peer rooted (3/3 classes), no
    # nativeRegister hook anywhere, internal symbols exported.
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.gc_peer --label peer --so-name peer \
        --peer-class 计数器 --peer-class 未用类 \
        "$WORK/peerprobe.t" -o "$WORK/peer-old.apk" \
        > "$WORK/peer-old.out" 2>&1 \
        || { cat "$WORK/peer-old.out"; fail "old peer build"; }
    grep -q "dex-gc kept 3/3 classes" "$WORK/peer-old.out" \
        || { grep "dex-gc" "$WORK/peer-old.out"; fail "old binary pruned peers (old-fail shape gone)"; }
    python3 - "$WORK/peer-old.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
assert b"nativeRegister" not in z.read("classes.dex")
print("old DEX has no lazy registration hook")
PYEOF
    python3 "$WORK/elfprobe.py" "$WORK/peer-old.apk" p7_register_ \
        > "$WORK/peer-old.probe"
    if grep -q "^count p7_register_ 0$" "$WORK/peer-old.probe"; then
        fail "old binary hid internal symbols (old-fail shape gone)"
    fi
    pass "old binary: peers all rooted, no lazy hook, internals exported"
fi

# --- 8. runtime-gc: wide fills, GOT relaxation, weak, arena ------
# Wide fill + GOT relaxation fixture: a u8[512] zero buffer, a
# u8[300] nonzero fill, and hidden globals read/written from the
# exported entry. Independent decode (AArch64 encodings + ELF
# section headers): shared output must not contain a long
# STRB WZR run, and under --export-only the .got/.rela.dyn must
# shrink to the exported/imported residue with ADRP+ADD direct
# sites present (the LDR is compacted away, section 9).
cat > "$WORK/rtgc.ast" <<'EOF'
let counter: i32 = 0;
let table: i32[4] = 10;
fn fill_sum() : i32 {
    let buf: u8[512] = 0;
    buf[0] = 7;
    buf[511] = 9;
    let five: u8[300] = 5;
    counter = counter + table[2];
    return buf[0] + buf[511] + five[299] + counter;
}
fn ANativeActivity_onCreate(a: ptr, b: ptr, c: i64) : void {
    let r: i32 = fill_sum();
    counter = r;
}
EOF
"$ASTER" build-obj --pic "$WORK/rtgc.ast" -o "$WORK/rtgc.o" >/dev/null
"$ASTER" link-so --gc-sections --export-only ANativeActivity_onCreate \
    "$WORK/rtgc.o" -o "$WORK/rtgc.so" > "$WORK/rtgc.out" 2>&1 \
    || { cat "$WORK/rtgc.out"; fail "rtgc link-so"; }
cat > "$WORK/rtgcprobe.py" <<'PYEOF'
import struct, sys
d = open(sys.argv[1], "rb").read()
shoff = struct.unpack_from("<Q", d, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3a)
secs = {}
for i in range(shnum):
    name, typ = struct.unpack_from("<II", d, shoff + i * shentsize)
    addr, off, size = struct.unpack_from("<QQQ", d, shoff + i * shentsize + 16)
    secs.setdefault(name, (addr, off, size))
strtab = shoff + shstrndx * shentsize
stroff = struct.unpack_from("<Q", d, strtab + 24)[0]
def secname(n):
    end = d.index(b"\0", stroff + n)
    return d[stroff + n:end].decode()
byname = {secname(n): v for n, v in secs.items()}
for want in (".text", ".got", ".rela.dyn", ".bss"):
    print("section", want, byname.get(want, (0, 0, 0))[2])
addr, off, size = byname[".text"]
words = struct.unpack_from("<%dI" % (size // 4), d, off)
run = best = 0
for w in words:
    run = run + 1 if (w & 0xffc003ff) == 0x390003ff else 0
    best = max(best, run)
print("strb_wzr_run", best)
# Wide zero stores to frame slots: str xzr,[sp,#k] counts one,
# stp xzr,xzr,[sp,#k] (size-20261219b pair fusion) counts two.
print("str_xzr_sp",
      sum(1 for w in words if (w & 0xffc003ff) == 0xf90003ff) +
      2 * sum(1 for w in words if (w & 0xffc07fff) == 0xa9007fff))
print("nop", sum(1 for w in words if w == 0xd503201f))
PYEOF
python3 "$WORK/rtgcprobe.py" "$WORK/rtgc.so" > "$WORK/rtgc.probe"
cat "$WORK/rtgc.probe"
python3 - "$WORK/rtgc.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    parts = line.split()
    if parts[0] == "section":
        facts[parts[1]] = int(parts[2])
    else:
        facts[parts[0]] = int(parts[1])
assert facts["strb_wzr_run"] < 16, facts          # was 512
assert facts["str_xzr_sp"] >= 60, facts           # 512/8 wide stores
assert facts[".got"] <= 64, facts                 # hidden globals: no slots
assert facts[".rela.dyn"] <= 24 * 4, facts        # no RELATIVE per global
assert facts["nop"] == 0, facts                   # relaxed LDR compacted away
print("rtgc fixture facts ok")
PYEOF
pass "wide fills + GOT relaxation: no STRB run, .got/.rela.dyn residue only"

# Weak gc: opt_fn is only address-taken into a table the entry
# reads; --gc-weak prunes it and patches the table slot + the
# address site to null. A direct call is a strong edge and keeps
# it. Without --gc-weak the table roots it (control).
cat > "$WORK/weak.ast" <<'EOF'
struct Ops { run: fn() : i32 }
fn opt_fn() : i32 { return 5; }
let ops: Ops = Ops { opt_fn };
fn ANativeActivity_onCreate(a: ptr, b: ptr, c: i64) : void {
    let p: i64 = i64(ops.run);
    if (p == 0) { return; }
}
EOF
"$ASTER" build-obj --pic "$WORK/weak.ast" -o "$WORK/weak.o" >/dev/null
"$ASTER" link-so --gc-sections --verbose --gc-weak opt_fn \
    --export-only ANativeActivity_onCreate "$WORK/weak.o" \
    -o "$WORK/weak.so" > "$WORK/weak.out" 2>&1 \
    || { cat "$WORK/weak.out"; fail "weak link-so"; }
grep -q "weak-pruned 1 symbol(s): opt_fn" "$WORK/weak.out" \
    || { cat "$WORK/weak.out"; fail "weak-pruned line missing"; }
python3 "$WORK/elfprobe.py" "$WORK/weak.so" opt_fn > "$WORK/weak.probe"
grep -q "^count opt_fn 0$" "$WORK/weak.probe" \
    || fail "weak opt_fn still exported/present"
if grep -q "^data_reloc" "$WORK/weak.probe"; then
    cat "$WORK/weak.probe"; fail "weak table slot still relocates"
fi
"$ASTER" link-so --gc-sections \
    "$WORK/weak.o" -o "$WORK/weak-ctl.so" > "$WORK/weak-ctl.out" 2>&1 \
    || { cat "$WORK/weak-ctl.out"; fail "weak control link-so"; }
python3 "$WORK/elfprobe.py" "$WORK/weak-ctl.so" opt_fn \
    > "$WORK/weak-ctl.probe"
grep -q "opt_fn$" "$WORK/weak-ctl.probe" \
    || fail "control (no --gc-weak) lost the table relocation"
sed 's/let p: i64 = i64(ops.run);/let p: i64 = i64(opt_fn());/' \
    "$WORK/weak.ast" > "$WORK/weak-strong.ast"
"$ASTER" build-obj --pic "$WORK/weak-strong.ast" \
    -o "$WORK/weak-strong.o" >/dev/null
"$ASTER" link-so --gc-sections --verbose --gc-weak opt_fn \
    --export-only ANativeActivity_onCreate "$WORK/weak-strong.o" \
    -o "$WORK/weak-strong.so" > "$WORK/weak-strong.out" 2>&1 \
    || { cat "$WORK/weak-strong.out"; fail "weak strong link-so"; }
if grep -q "weak-pruned" "$WORK/weak-strong.out"; then
    fail "directly called weak symbol was pruned"
fi
pass "weak gc: address-taken pruned+null-patched, control rooted, call keeps"

# Carrier weak integration: the greeting package has no
# WebView/TTS/overlay/receiver/debug DEX surface, so those
# handlers prune and the build log names them; verify audits
# the global-address sites (GOT loads relocated, relaxed
# targets in image, weak nulls counted).
"$ASTER" build-t-apk --carrier activity \
    --package com.example.greeting --label 问候 --so-name greeting \
    examples/t-greeting/main.t -o "$WORK/greeting-rtgc.apk" \
    > "$WORK/greeting-rtgc.out" 2>&1 \
    || { cat "$WORK/greeting-rtgc.out"; fail "greeting rtgc build"; }
# 17 handlers + slim4 slots (6 register groups, JS, 6 HAL ops,
# 5 completion impls) + R5 slots (touch/activity-result/
# task-event impls, receiver-unregister, JS-release) + HUI
# native-surface impls (surface/touch/config) = 43.
grep -q "weak-pruned 43 optional carrier handler" \
    "$WORK/greeting-rtgc.out" \
    || { grep weak "$WORK/greeting-rtgc.out"; fail "carrier weak line missing"; }
for h in td_on_debug_log td_on_page_finished td_on_tts_init \
         td_on_overlay_touch td_on_broadcast; do
    grep -q "$h" "$WORK/greeting-rtgc.out" \
        || fail "weak-pruned list missing $h"
done
"$ASTER" verify-t-apk "$WORK/greeting-rtgc.apk" \
    > "$WORK/greeting-rtgc.verify" 2>&1 \
    || { cat "$WORK/greeting-rtgc.verify"; fail "greeting rtgc verify"; }
grep -q "PASS .* global address sites" "$WORK/greeting-rtgc.verify" \
    || fail "verify lacks global address sites audit"
grep "global address sites" "$WORK/greeting-rtgc.verify"
pass "carrier handlers weak-pruned by absent DEX surface, verify audits sites"

# Arena: two 400k-element i32 arrays (1.6 MB each) plus string
# growth cross the old fixed 1 MiB arena; the mmap-chunked
# arena serves them. Old binary: allocation returns null past
# 1 MiB and the program traps/segfaults under qemu.
cat > "$WORK/arena.t" <<'EOF'
包名 示例.竞技场探针
类 数组检查
    @静态
    方法 计算() : 整数
        变量 甲 : 整数[400000]
        甲[399999] = 21
        变量 乙 : 整数[400000]
        乙[0] = 21
        变量 文本一 : 文本 = ""
        变量 i : 整数 = 0
        循环(i < 5000)
            文本一 = 文本一 + "0123456789"
            i = i + 1
        结束 循环
        如果 甲[399999] + 乙[0] != 42 则
            变量 空数组 : 整数[]? = 空
            返回 空数组[0]
        结束 如果
        如果 文本一.长度 != 50000 则
            变量 空数组 : 整数[]? = 空
            返回 空数组[0]
        结束 如果
        返回 42
    结束 方法
    @静态
    变量 校验 : 整数 = 计算()
结束 类
EOF
"$ASTER" build-t "$WORK/arena.t" -o "$WORK/arena" \
    > "$WORK/arena.log" 2>&1 \
    || { cat "$WORK/arena.log"; fail "arena build-t"; }
if command -v qemu-aarch64 >/dev/null 2>&1; then
    qemu-aarch64 "$WORK/arena" || fail "arena qemu (past-1MiB alloc failed)"
fi
pass "arena mmap chunks: >3 MiB of .t allocation under qemu"

if [ "$OLD_NO_RUNTIME_GC" -eq 1 ]; then
    "$ASTER_OLD" build-obj --pic "$WORK/rtgc.ast" \
        -o "$WORK/rtgc-old.o" >/dev/null
    "$ASTER_OLD" link-so --gc-sections --export-only ANativeActivity_onCreate \
        "$WORK/rtgc-old.o" -o "$WORK/rtgc-old.so" \
        > "$WORK/rtgc-old.out" 2>&1 \
        || { cat "$WORK/rtgc-old.out"; fail "old rtgc link-so"; }
    python3 "$WORK/rtgcprobe.py" "$WORK/rtgc-old.so" \
        > "$WORK/rtgc-old.probe"
    cat "$WORK/rtgc-old.probe"
    python3 - "$WORK/rtgc-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    parts = line.split()
    if parts[0] == "section":
        facts[parts[1]] = int(parts[2])
    else:
        facts[parts[0]] = int(parts[1])
assert facts["strb_wzr_run"] >= 512, facts        # byte-wise fill
assert facts[".got"] > 0, facts                   # slot per global
assert facts[".rela.dyn"] > 24, facts
print("old rtgc shape ok")
PYEOF
    if "$ASTER_OLD" link-so --gc-sections --gc-weak opt_fn \
            --export-only ANativeActivity_onCreate "$WORK/weak.o" \
            -o "$WORK/weak-old.so" > "$WORK/weak-old.out" 2>&1; then
        fail "old binary accepted --gc-weak (old-fail shape gone)"
    fi
    "$ASTER_OLD" build-t "$WORK/arena.t" -o "$WORK/arena-old" \
        > "$WORK/arena-old.log" 2>&1 \
        || { cat "$WORK/arena-old.log"; fail "old arena build-t"; }
    if command -v qemu-aarch64 >/dev/null 2>&1; then
        if qemu-aarch64 "$WORK/arena-old" >/dev/null 2>&1; then
            fail "old arena served >1 MiB (old-fail shape gone)"
        fi
    fi
    pass "old binary: STRB fill run, GOT slot per global, no --gc-weak, 1 MiB arena cap"
fi

# --- 9. round 5: NOP compaction, per-carrier HAL, member roots --
# Compaction fixture: loops and branches crossing relaxed
# global-address sites (forward b.cond, backward loop branch,
# unconditional B), plus a weak address site. Independent
# decode: no ADRP/ADD/NOP triple and no MOVZ/NOP pair may
# remain, every PC-relative branch target must land inside
# .text, and the verbose line must name the removed count.
cat > "$WORK/compact.ast" <<'EOF'
let counter: i32 = 0;
let table: i32[8] = 3;
fn opt_fn() : i32 { return 5; }
struct Ops { run: fn() : i32 }
let ops: Ops = Ops { opt_fn };
fn work(n: i32) : i32 {
    let acc: i32 = 0;
    let i: i32 = 0;
    while (i < n) {
        counter = counter + table[i & 7];
        if ((i & 1) == 0) {
            acc = acc + counter;
        } else {
            acc = acc - table[3];
        }
        i = i + 1;
    }
    if (acc > 1000000) { return acc; }
    counter = acc;
    return acc + counter;
}
fn ANativeActivity_onCreate(a: ptr, b: ptr, c: i64) : void {
    let p: i64 = i64(ops.run);
    let r: i32 = work(40);
    counter = r + i32(p);
}
EOF
"$ASTER" build-obj --pic "$WORK/compact.ast" -o "$WORK/compact.o" >/dev/null
"$ASTER" link-so --gc-sections --verbose --gc-weak opt_fn \
    --export-only ANativeActivity_onCreate "$WORK/compact.o" \
    -o "$WORK/compact.so" > "$WORK/compact.out" 2>&1 \
    || { cat "$WORK/compact.out"; fail "compact link-so"; }
grep -q "NOP compaction removed" "$WORK/compact.out" \
    || { cat "$WORK/compact.out"; fail "compaction line missing"; }
cat > "$WORK/compactprobe.py" <<'PYEOF'
import struct, sys
d = open(sys.argv[1], "rb").read()
shoff = struct.unpack_from("<Q", d, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3a)
secs = []
for i in range(shnum):
    name, typ = struct.unpack_from("<II", d, shoff + i * shentsize)
    addr, off, size = struct.unpack_from("<QQQ", d, shoff + i * shentsize + 16)
    secs.append((name, addr, off, size))
stroff = struct.unpack_from("<Q", d, shoff + shstrndx * shentsize + 24)[0]
def secname(n):
    return d[stroff + n:d.index(b"\0", stroff + n)].decode()
byname = {secname(n): (a, o, s) for n, a, o, s in secs}
addr, off, size = byname[".text"]
words = struct.unpack_from("<%dI" % (size // 4), d, off)
print("text_size", size)
print("nop", sum(1 for w in words if w == 0xd503201f))
triples = sum(1 for i in range(len(words) - 2)
              if (words[i] & 0x9f00001f) == 0x90000010
              and (words[i + 1] & 0xff8003ff) == 0x91000210
              and words[i + 2] == 0xd503201f)
print("adrp_add_nop", triples)
print("movz_nop", sum(1 for i in range(len(words) - 1)
                      if words[i] == 0xd2800010
                      and words[i + 1] == 0xd503201f))
def sext(v, bits):
    sign = 1 << (bits - 1)
    return (v ^ sign) - sign
bad = branches = 0
for i, w in enumerate(words):
    imm = None
    if (w >> 26) in (0x05, 0x25):
        imm = sext(w & 0x3ffffff, 26) * 4
    elif (w >> 24) == 0x54 and not (w & 0x10):
        imm = sext((w >> 5) & 0x7ffff, 19) * 4
    elif ((w >> 24) & 0x7e) == 0x34:
        imm = sext((w >> 5) & 0x7ffff, 19) * 4
    elif ((w >> 24) & 0x7e) == 0x36:
        imm = sext((w >> 5) & 0x3fff, 14) * 4
    if imm is not None:
        branches += 1
        tgt = i * 4 + imm
        if tgt < 0 or tgt >= size or tgt % 4:
            bad += 1
print("branches", branches)
print("bad_branches", bad)
PYEOF
python3 "$WORK/compactprobe.py" "$WORK/compact.so" > "$WORK/compact.probe"
cat "$WORK/compact.probe"
python3 - "$WORK/compact.probe" <<'PYEOF'
import sys
facts = dict((p[0], int(p[1])) for p in
             (line.split() for line in open(sys.argv[1])))
assert facts["nop"] == 0, facts
assert facts["adrp_add_nop"] == 0, facts
assert facts["movz_nop"] == 0, facts
assert facts["branches"] >= 4, facts
assert facts["bad_branches"] == 0, facts
print("compaction fixture facts ok")
PYEOF
pass "NOP compaction: relaxed/weak NOPs removed, branches land in .text"

# Per-carrier HAL + event dispatch + .bss: greeting inspection
# builds (--export-all --no-strip) name the driver impls in
# .dynsym. The activity package must carry no native/linux
# driver impl and no event-registry dispatch; the native
# package no activity/linux impl. Verify must PASS with the
# one-descriptor structural table on both carriers.
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier --export-all --no-strip \
        --package com.example.greeting --label 问候 \
        --so-name greeting examples/t-greeting/main.t \
        -o "$WORK/greeting-$carrier-inspect.apk" \
        > "$WORK/greeting-$carrier-inspect.out" 2>&1 \
        || { cat "$WORK/greeting-$carrier-inspect.out"; \
             fail "greeting $carrier inspect build"; }
    "$ASTER" verify-t-apk "$WORK/greeting-$carrier-inspect.apk" \
        > "$WORK/greeting-$carrier-inspect.verify" 2>&1 \
        || { cat "$WORK/greeting-$carrier-inspect.verify"; \
             fail "greeting $carrier inspect verify"; }
    grep -q "hal descriptor\[0\]" \
        "$WORK/greeting-$carrier-inspect.verify" \
        || fail "greeting $carrier verify lacks HAL descriptor"
    grep -q "hal descriptor\[1\] terminator" \
        "$WORK/greeting-$carrier-inspect.verify" \
        || fail "greeting $carrier HAL table is not one descriptor"
done
python3 "$WORK/elfprobe.py" "$WORK/greeting-activity-inspect.apk" \
    td_hal_impl_android_native_init td_hal_impl_linux_elf_init \
    td_event_dispatch_registered g_td_events td_log_buf_ptr \
    g_p7_known_refs > "$WORK/hal-activity.probe"
cat "$WORK/hal-activity.probe"
for sym in td_hal_impl_android_native_init td_hal_impl_linux_elf_init \
           td_event_dispatch_registered g_td_events td_log_buf_ptr; do
    grep -q "^count $sym 0$" "$WORK/hal-activity.probe" \
        || fail "activity package still carries $sym"
done
python3 "$WORK/elfprobe.py" "$WORK/greeting-native-inspect.apk" \
    td_hal_impl_android_activity_init td_hal_impl_linux_elf_init \
    > "$WORK/hal-native.probe"
cat "$WORK/hal-native.probe"
for sym in td_hal_impl_android_activity_init td_hal_impl_linux_elf_init; do
    grep -q "^count $sym 0$" "$WORK/hal-native.probe" \
        || fail "native package still carries $sym"
done
pass "per-carrier HAL: one driver/table per package, event dispatch pruned"

# DEX member roots: the named peer keeps nativeRegister and its
# native methods; unreferenced public Java members of an
# Object-super peer prune (member-gc line reports pruned > 0 on
# the peer fixture), while the carrier entry keeps its surface.
grep -q "dex member-gc kept" "$WORK/peer-named.out" \
    || fail "peer member-gc line missing"
grep "dex member-gc" "$WORK/peer-named.out"
python3 - "$WORK/greeting-activity-inspect.apk" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = z.read([n for n in z.namelist() if n.endswith(".so")][0])
shoff = struct.unpack_from("<Q", so, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", so, 0x3a)
secs = []
for i in range(shnum):
    name, typ = struct.unpack_from("<II", so, shoff + i * shentsize)
    addr, off, size = struct.unpack_from("<QQQ", so, shoff + i * shentsize + 16)
    secs.append((name, size))
stroff = struct.unpack_from("<Q", so, shoff + shstrndx * shentsize + 24)[0]
def secname(n):
    return so[stroff + n:so.index(b"\0", stroff + n)].decode()
byname = {secname(n): s for n, s in secs}
print("bss", byname.get(".bss", 0))
# known_refs 8 KiB + no event registry arrays: greeting .bss
# was ~73 KB before round 5 (32 KiB known_refs + 12 KiB
# g_td_events + 16 KiB .t event registry on top of the rest).
assert byname.get(".bss", 0) < 40000, byname
print("bss shrink ok")
PYEOF
pass "DEX member roots + .bss shrink (known_refs/event registry)"

if [ "$OLD_NO_ROUND5" -eq 1 ] && [ -n "${ASTER_OLD:-}" ]; then
    # Old binary (runtime-gc): compaction absent (NOPs remain),
    # both HAL drivers in the activity package, event dispatch
    # present. Only run when the old binary has --gc-weak, so
    # the fixture shapes line up.
    if [ "$OLD_NO_RUNTIME_GC" -eq 0 ]; then
        "$ASTER_OLD" link-so --gc-sections --verbose --gc-weak opt_fn \
            --export-only ANativeActivity_onCreate "$WORK/compact.o" \
            -o "$WORK/compact-old.so" > "$WORK/compact-old.out" 2>&1 \
            || { cat "$WORK/compact-old.out"; fail "old compact link-so"; }
        if grep -q "NOP compaction" "$WORK/compact-old.out"; then
            fail "old binary compacts NOPs (old-fail shape gone)"
        fi
        python3 "$WORK/compactprobe.py" "$WORK/compact-old.so" \
            > "$WORK/compact-old.probe"
        cat "$WORK/compact-old.probe"
        python3 - "$WORK/compact-old.probe" "$WORK/compact.probe" <<'PYEOF'
import sys
def facts(path):
    return dict((p[0], int(p[1])) for p in
                (line.split() for line in open(path)))
old, new = facts(sys.argv[1]), facts(sys.argv[2])
assert old["nop"] >= 3, old
assert old["text_size"] > new["text_size"], (old, new)
print("old compaction shape ok")
PYEOF
        "$ASTER_OLD" build-t-apk --carrier activity \
            --export-all --no-strip \
            --package com.example.greeting --label 问候 \
            --so-name greeting examples/t-greeting/main.t \
            -o "$WORK/greeting-old-inspect.apk" \
            > "$WORK/greeting-old-inspect.out" 2>&1 \
            || { cat "$WORK/greeting-old-inspect.out"; \
                 fail "old greeting inspect build"; }
        python3 "$WORK/elfprobe.py" "$WORK/greeting-old-inspect.apk" \
            td_hal_impl_android_native_init td_event_dispatch_registered \
            > "$WORK/hal-old.probe"
        cat "$WORK/hal-old.probe"
        grep -q "^count td_hal_impl_android_native_init 1$" \
            "$WORK/hal-old.probe" \
            || fail "old activity package lacks native HAL driver (old-fail shape gone)"
        pass "old binary: NOPs remain, both HAL drivers shipped"
    fi
fi

# --- 10. R0 report / R6 declared-class / R2 vtable slots -------
"$ASTER" build-t-apk --carrier activity \
    --package com.example.greeting --label 问候 \
    --so-name greeting --size-report "$WORK/greeting-report.md" \
    examples/t-greeting/main.t -o "$WORK/greeting-report.apk" \
    > "$WORK/greeting-report.out" 2>&1 \
    || { cat "$WORK/greeting-report.out"; fail "size-report build"; }
grep -q "size report .*reconciled diff 0" "$WORK/greeting-report.out" \
    || fail "size report did not reconcile"
grep -q "APK total .* diff 0" "$WORK/greeting-report.md" \
    || fail "report APK reconciliation diff not 0"
grep -q "signature overhead total" "$WORK/greeting-report.md" \
    || fail "report lacks signature overhead line"
grep -q "TieDirectActivity .*reason: root:carrier" \
    "$WORK/greeting-report.md" \
    || fail "report lacks carrier keep-alive reason"
grep -q "Native subsystem increments" "$WORK/greeting-report.md" \
    || fail "report lacks subsystem increments"
grep -q "permissions .*never pruned" "$WORK/greeting-report.md" \
    || fail "report lacks permissions note"
"$ASTER" verify-t-apk "$WORK/greeting-report.apk" >/dev/null 2>&1 \
    || fail "size-report package verify"
pass "R0 size report: reconciliation diff 0, keep-alive reasons, signature separate"

cat > "$WORK/svcprobe.t" <<'EOF'
包名 示例.服务探针
@输出名("ProbeService")
@附加清单([[<service android:name=".ProbeService" android:permission="android.permission.BIND_ACCESSIBILITY_SERVICE"><intent-filter><action android:name="android.accessibilityservice.AccessibilityService" /></intent-filter></service>]])
@导入Java("android.accessibilityservice.AccessibilityService")
@后缀代码("extends AccessibilityService")
类 探针服务
    @静态
    方法 标记() : 整数
        返回 7
    结束 方法
结束 类
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --package com.example.svc --label svc --so-name svc \
    --peer-class 探针服务 \
    "$WORK/svcprobe.t" -o "$WORK/svc-pruned.apk" \
    > "$WORK/svc-pruned.out" 2>&1 \
    || { cat "$WORK/svc-pruned.out"; fail "svc pruned build"; }
grep -q "declared-class component <service com/example/svc/ProbeService> from 探针服务 pruned" \
    "$WORK/svc-pruned.out" \
    || { grep declared "$WORK/svc-pruned.out"; fail "unused declared-class service not pruned"; }
grep -q "dex-gc kept 1/2 classes" "$WORK/svc-pruned.out" \
    || fail "pruned service peer still in DEX"
"$ASTER" verify-t-apk "$WORK/svc-pruned.apk" >/dev/null 2>&1 \
    || fail "svc pruned verify"
sed 's/显示问候("hi")/如果 探针服务.标记() == 7 则\n            显示问候("svc")\n        结束 如果/' \
    "$WORK/svcprobe.t" > "$WORK/svcprobe-used.t"
"$ASTER" build-t-apk --carrier activity \
    --package com.example.svc --label svc --so-name svc \
    --peer-class 探针服务 \
    "$WORK/svcprobe-used.t" -o "$WORK/svc-used.apk" \
    > "$WORK/svc-used.out" 2>&1 \
    || { cat "$WORK/svc-used.out"; fail "svc used build"; }
grep -q "declared-class component <service com/example/svc/ProbeService> from 探针服务 kept" \
    "$WORK/svc-used.out" \
    || { grep declared "$WORK/svc-used.out"; fail "used declared-class service not kept"; }
grep -q "dex-gc kept 2/2 classes" "$WORK/svc-used.out" \
    || fail "used service peer not in DEX"
"$ASTER" verify-t-apk "$WORK/svc-used.apk" >/dev/null 2>&1 \
    || fail "svc used verify"
pass "R6 declared-class component: unused pruned, used kept, verify PASS"

cat > "$WORK/slotprobe.t" <<'EOF'
包名 示例.槽探针
类 基类
    方法 打招呼() : 整数
        返回 1
    结束 方法
    方法 未用方法() : 整数
        返回 2
    结束 方法
结束 类
类 子类 : 基类
    方法 打招呼() : 整数
        返回 3
    结束 方法
结束 类
类 主窗口
    事件 主窗口:创建完毕()
        变量 对象 : 基类 = 创建 子类()
        如果 对象.打招呼() == 3 则
            显示问候("slot-ok")
        结束 如果
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity --export-all --no-strip \
    --package com.example.slot --label slot --so-name slot \
    "$WORK/slotprobe.t" -o "$WORK/slot.apk" \
    > "$WORK/slot.out" 2>&1 \
    || { cat "$WORK/slot.out"; fail "slot probe build"; }
grep -q "vtable slot pruning weakened 2 undispatched thunk(s), 1 dispatched slot name(s) kept" \
    "$WORK/slot.out" \
    || { grep "vtable slot" "$WORK/slot.out"; fail "vtable slot pruning counts wrong"; }
python3 "$WORK/elfprobe.py" "$WORK/slot.apk" __aster_cn_class_thunk_ \
    > "$WORK/slot.probe"
grep -q "^count __aster_cn_class_thunk_ 2$" "$WORK/slot.probe" \
    || { cat "$WORK/slot.probe"; fail "dispatched thunks not kept exactly"; }
"$ASTER" verify-t-apk "$WORK/slot.apk" >/dev/null 2>&1 \
    || fail "slot probe verify"
pass "R2 vtable slots: dispatched kept, undispatched weakened, verify PASS"


# --- 11. joint peer method-level + icon closure ---------------
grep -q "joint peer method-level" "$WORK/greeting-report.out" \
    || fail "joint peer method-level pass not in build log"
grep -q "joint-gc forwarding glue kept" "$WORK/greeting-report.out" \
    || fail "joint forwarding glue line missing"
grep -q "built-in launcher icon pruned" "$WORK/greeting-report.out" \
    || fail "unreferenced built-in icon not pruned"
python3 - "$WORK/greeting-report.apk" <<'PYEOF'
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
assert not any("ic_launcher" in n for n in names), names
print("icon entry absent ok")
PYEOF
pass "joint pass + icon closure: no ic_launcher entry, verify PASS above"
if [ "$OLD_NO_JOINT" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.greeting --label 问候 \
        --so-name greeting examples/t-greeting/main.t \
        -o "$WORK/greeting-old-icon.apk" \
        > "$WORK/greeting-old-icon.out" 2>&1 \
        || { cat "$WORK/greeting-old-icon.out"; \
             fail "old greeting icon build"; }
    if grep -q "joint peer method-level" "$WORK/greeting-old-icon.out"; then
        fail "old binary runs joint pass (old-fail shape gone)"
    fi
    python3 - "$WORK/greeting-old-icon.apk" <<'PYEOF'
import sys, zipfile
names = zipfile.ZipFile(sys.argv[1]).namelist()
assert any("ic_launcher" in n for n in names), names
print("old icon entry present ok")
PYEOF
    pass "old binary: no joint pass, icon shipped unreferenced"
fi

# --- 12. slim round: compact ELF layout (R8) ------------------------
# Release shape (export restriction + strip): .text right after
# the program headers, .rodata in the executable PT_LOAD, no
# SysV .hash (DT_GNU_HASH alone; bionic >= API 23, minSdk 26),
# no GNU version sections (exports unversioned), writable
# PT_LOAD/RELRO file size stops at .dynamic. The inspection
# shape (--export-all) keeps the historical layout byte for
# byte. Old-fail: a pre-slim binary ships .hash + version
# sections with .text page-aligned at 4096.
python3 - "$WORK/probe-activity.apk" "$WORK/probe-activity-exportall.apk" <<'PYEOF'
import struct, sys, zipfile
def load(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith(".so")][0]
    return z.read(name)
def sections(b):
    shoff, = struct.unpack_from("<Q", b, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x3a)
    raw = [struct.unpack_from("<IIQQQQIIQQ", b, shoff + i * shentsize)
           for i in range(shnum)]
    strtab = raw[shstrndx]
    out = {}
    for sh in raw:
        end = b.index(b"\0", strtab[4] + sh[0])
        out[b[strtab[4] + sh[0]:end].decode()] = sh
    return out
def phdrs(b):
    phoff, = struct.unpack_from("<Q", b, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", b, 0x36)
    return [struct.unpack_from("<IIQQQQQQ", b, phoff + i * phentsize)
            for i in range(phnum)]
def dyntags(b, secs):
    dyn = secs[".dynamic"]
    tags = []
    for off in range(dyn[4], dyn[4] + dyn[5], 16):
        tag, val = struct.unpack_from("<qQ", b, off)
        tags.append(tag)
        if tag == 0:
            break
    return tags
b = load(sys.argv[1])
shoff, = struct.unpack_from("<Q", b, 0x28)
shentsize, shnum = struct.unpack_from("<HH", b, 0x3a)
# Section headers stay (minimal table): bionic dlopen rejects
# e_shentsize=0 ("unsupported e_shentsize: 0x0 (expected
# 0x40)", device 2026-12-14) despite ELF spec allowing it.
assert shentsize == 0x40 and shoff != 0 and shnum != 0, \
    (shoff, shentsize, shnum)
assert shoff % 8 == 0 and shoff + shnum * shentsize <= len(b)
dyn_ph = [p for p in phdrs(b) if p[0] == 2][0]
tags = []
for off in range(dyn_ph[2], dyn_ph[2] + dyn_ph[5], 16):
    tag, val = struct.unpack_from("<qQ", b, off)
    tags.append(tag)
    if tag == 0:
        break
assert 0x6ffffef5 in tags and 4 not in tags, tags          # GNU_HASH, no HASH
assert 0x6ffffff0 not in tags and 0x6ffffffc not in tags, tags
loads = [p for p in phdrs(b) if p[0] == 1]
assert len(loads) == 2, loads                              # RX + RW, no R-only
assert loads[0][2] == 0 and loads[0][5] < len(b), loads[0]
relro = [p for p in phdrs(b) if p[0] == 0x6474e552][0]
assert relro[5] < relro[6], relro                          # filesz < memsz
b2 = load(sys.argv[2]); secs2 = sections(b2)
assert ".hash" in secs2 and ".gnu.version" in secs2, sorted(secs2)
assert secs2[".text"][4] == 4096, secs2[".text"][4]
print("compact ELF ok")
PYEOF
pass "compact ELF: minimal section headers (e_shentsize=0x40), GNU-hash only, 2 PT_LOAD; export-all keeps historical layout"
# Mutant: zero e_shentsize in the shipped .so (the exact
# sectionless shape bionic rejected on device) must fail
# verify by name; the pre-fix verifier passed it. The splice
# needs a STORED .so, so the mutant source is --no-compress.
"$ASTER" build-t-apk --carrier activity --no-compress \
    --package com.example.gc_probe --label probe --so-name probe \
    "$WORK/probe.t" -o "$WORK/probe-shentsize-src.apk" \
    > "$WORK/probe-shentsize-src.out" 2>&1 \
    || { cat "$WORK/probe-shentsize-src.out"; fail "shentsize mutant source build"; }
python3 - "$WORK/probe-shentsize-src.apk" "$WORK/probe-shentsize0.apk" <<'PYEOF'
import struct, sys, zipfile, zlib
src, out = sys.argv[1], sys.argv[2]
apk = bytearray(open(src, "rb").read())
z = zipfile.ZipFile(src)
info = [i for i in z.infolist() if i.filename.endswith(".so")][0]
assert info.compress_type == zipfile.ZIP_STORED
nlen, elen = struct.unpack_from("<HH", apk, info.header_offset + 26)
data_off = info.header_offset + 30 + nlen + elen
assert bytes(apk[data_off:data_off + 4]) == b"\x7fELF"
struct.pack_into("<Q", apk, data_off + 0x28, 0)   # e_shoff = 0
struct.pack_into("<H", apk, data_off + 0x3a, 0)   # e_shentsize = 0
struct.pack_into("<H", apk, data_off + 0x3c, 0)   # e_shnum = 0
struct.pack_into("<H", apk, data_off + 0x3e, 0)   # e_shstrndx = 0
crc = zlib.crc32(bytes(apk[data_off:data_off + info.file_size]))
struct.pack_into("<I", apk, info.header_offset + 14, crc)
pos = 0
while True:
    pos = apk.find(b"PK\x01\x02", pos)
    assert pos >= 0
    cnlen, celen, cclen = struct.unpack_from("<HHH", apk, pos + 28)
    cname = bytes(apk[pos + 46:pos + 46 + cnlen]).decode()
    if cname == info.filename:
        struct.pack_into("<I", apk, pos + 16, crc)
        break
    pos += 46 + cnlen + celen + cclen
open(out, "wb").write(apk)
print("mutated e_shentsize -> 0")
PYEOF
if "$ASTER" verify-t-apk "$WORK/probe-shentsize0.apk" \
        > "$WORK/probe-shentsize0.verify" 2>&1; then
    fail "e_shentsize=0 mutant passed verify"
fi
grep -q "FAIL elf\[.*\] section headers: .*unsupported e_shentsize" \
    "$WORK/probe-shentsize0.verify" \
    || { grep -E "FAIL" "$WORK/probe-shentsize0.verify"; \
         fail "e_shentsize mutant not named by section headers check"; }
pass "mutant: e_shentsize=0 fails verify by name (bionic dlopen shape)"
if [ "$OLD_NO_SHENTSIZE" -eq 1 ]; then
    "$ASTER_OLD" verify-t-apk "$WORK/probe-shentsize0.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier caught e_shentsize mutant (old-fail shape gone)"
    pass "old binary: verifier passes e_shentsize=0 mutant"
fi
if [ "$OLD_NO_SLIM" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.gc_probe --label probe --so-name probe \
        "$WORK/probe.t" -o "$WORK/probe-old-compact.apk" \
        > "$WORK/probe-old-compact.out" 2>&1 \
        || { cat "$WORK/probe-old-compact.out"; fail "old probe compact build"; }
    python3 - "$WORK/probe-old-compact.apk" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
b = z.read([n for n in z.namelist() if n.endswith(".so")][0])
shoff, = struct.unpack_from("<Q", b, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x3a)
raw = [struct.unpack_from("<IIQQQQIIQQ", b, shoff + i * shentsize)
       for i in range(shnum)]
strtab = raw[shstrndx]
names = {}
for sh in raw:
    end = b.index(b"\0", strtab[4] + sh[0])
    names[b[strtab[4] + sh[0]:end].decode()] = sh
assert ".hash" in names and ".gnu.version" in names, sorted(names)
assert names[".text"][4] == 4096, names[".text"][4]
print("old ELF layout ok")
PYEOF
    pass "old binary: .hash + version sections shipped, .text page-aligned"
fi

# --- 13. slim round: release log strip (R10) ------------------------
# Default packages ship no diagnostic log code/strings and no
# test-log.txt mirror; --debug-log restores them. Old-fail: a
# pre-slim binary has no --debug-log and ships the log strings.
"$ASTER" build-t-apk --carrier activity --debug-log \
    --package com.example.gc_probe --label probe --so-name probe \
    "$WORK/probe.t" -o "$WORK/probe-debuglog.apk" \
    > "$WORK/probe-debuglog.out" 2>&1 \
    || { cat "$WORK/probe-debuglog.out"; fail "probe debug-log build"; }
python3 - "$WORK/probe-activity.apk" "$WORK/probe-debuglog.apk" <<'PYEOF'
import sys, zipfile
def so(path):
    z = zipfile.ZipFile(path)
    return z.read([n for n in z.namelist() if n.endswith(".so")][0])
release, debug = so(sys.argv[1]), so(sys.argv[2])
for marker in (b"p4 n1", b"TieDirect warn: ",
               b"test-log.txt"):
    assert marker not in release, marker
    assert marker in debug, marker
assert len(release) < len(debug), (len(release), len(debug))
print("log strip ok", len(release), len(debug))
PYEOF
pass "release log strip: log strings + file mirror gone by default, --debug-log restores"
if [ "$OLD_NO_SLIM" -eq 1 ]; then
    python3 - "$WORK/probe-old-compact.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
b = z.read([n for n in z.namelist() if n.endswith(".so")][0])
assert b"p4 nativeOnStart" in b
print("old log strings ok")
PYEOF
    pass "old binary: no --debug-log, log strings shipped"
fi

# --- 14. slim round 4: weak-slot surfaces ---------------------------
# Register groups (WebView/TTS/...), JS registration, HAL ops and
# bridge/task completion sit behind weak table slots; a probe
# package with none of those surfaces ships none of their
# registration strings, and peer fill tables are packed
# "name|sig" blobs. Old-fail: a pre-slim4 binary ships the
# strings and no blob. Retention differential (creation surface
# keeps completion impls) is covered by the p7 await fixtures
# plus the build-time kept-creation => kept-impl assertion.
python3 - "$WORK/probe-activity.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
b = z.read([n for n in z.namelist() if n.endswith(".so")][0])
for marker in (b"nativeOnPageFinished", b"nativeOnTtsInit",
               b"ALooper_addFd"):
    assert marker not in b, marker
print("slim4 slots ok")
PYEOF
pass "slim4: register-group/HAL/task strings pruned (peer fill blob: template verify dex-gc-roots)"
if [ "$OLD_NO_SLIM4" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.gc_probe --label probe --so-name probe \
        "$WORK/probe.t" -o "$WORK/probe-old-slim4.apk" \
        > "$WORK/probe-old-slim4.out" 2>&1 \
        || { cat "$WORK/probe-old-slim4.out"; fail "old probe slim4 build"; }
    python3 - "$WORK/probe-old-slim4.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
b = z.read([n for n in z.namelist() if n.endswith(".so")][0])
for marker in (b"nativeOnPageFinished", b"nativeOnTtsInit",
               b"ALooper_addFd"):
    assert marker in b, marker
print("old slim4 strings ok")
PYEOF
    pass "old binary: register-group/HAL/task strings shipped"
fi

# --- 15. slim R5: conservative carrier surface ----------------------
# Touch / activity-result / task-event handlers and destroy-time
# cleanup (receiver unregister, JS release) sit behind weak
# slots re-armed by their creation surfaces; the probe package
# has none of those surfaces, so the impls prune while the DEX
# overrides, native declarations, the nr Java_ export and the
# permission/uiResume/key register entries stay. The UI handler is
# created lazily on first use, so its construction prunes with
# the task UI-wake path. Peer binary names are the short
# P<base36 depth><6 hex> form. Rodata string dedup also covers
# register-blob strings and suffix aliasing. Old-fail: a
# pre-R5 binary ships the handler strings and the long peer
# name. Retention differential (creation surface keeps impls)
# is covered by the p7 await/TTS fixtures plus the build-time
# kept-creation => kept-impl assertion.
for h in td_on_touch_event_impl td_on_activity_result_impl \
         td_on_task_event_impl td_unregister_receiver_impl \
         td_js_interface_release_all_impl; do
    grep -q "$h" "$WORK/probe-activity.out" \
        || fail "R5 weak-pruned list missing $h"
done
grep -q "TieDirectActivity_nr" "$WORK/probe-activity.probe" \
    || fail "R5 carrier nr export missing from dynsym"
python3 - "$WORK/probe-activity.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
so = z.read([n for n in z.namelist() if n.endswith(".so")][0])
# Conservative carrier surface: permission/uiResume/key and
# the weak-slotted touch/result/task natives all stay in
# nr's RegisterNatives blob even with no creation surface.
for pair in (b"n5\0(JI[Ljava/lang/String;[I)V\0",
             b"n9\0()V\0",
             b"n4\0(JLandroid/view/KeyEvent;)Z\0",
             b"n3\0(JLandroid/view/MotionEvent;)Z\0",
             b"n6\0(JIILandroid/content/Intent;)V\0",
             b"n7\0(JIJ)V\0"):
    assert pair in so, pair
print("R5 nr blob entries ok")
PYEOF
python3 - "$WORK/probe-activity.apk" "$WORK/probe-debuglog.apk" <<'PYEOF'
import sys, zipfile
def so(path):
    z = zipfile.ZipFile(path)
    return z.read([n for n in z.namelist() if n.endswith(".so")][0])
release, debug = so(sys.argv[1]), so(sys.argv[2])
for marker in (b"activity result: unknown request code",
               b"broadcast receiver unregistered"):
    assert marker not in release, marker
    assert marker not in debug, marker
# Lazy UI handler: construction pruned even in the debug shape.
assert b"ui handler created" not in debug
print("R5 carrier slots ok")
PYEOF
grep -Eq "/p/P[0-9a-z][0-9a-f]{6}([^0-9a-f]|$)" \
    "$WORK/peer-pruned.out" \
    || { grep -i "peer" "$WORK/peer-pruned.out" | head; \
         fail "peer short binary name missing"; }
if grep -Eq "peer/P" "$WORK/peer-pruned.out"; then
    fail "peer long binary name still emitted"
fi
cat > "$WORK/rodata-dedup.ast" <<'EOF'
fn use_strings() : i32 {
    let a: ptr = "R5DEDUP-longer-string-marker";
    let b: ptr = "string-marker";
    let c: ptr = "R5DEDUP-longer-string-marker";
    return load_u8(a) + load_u8(b) + load_u8(c);
}
fn ANativeActivity_onCreate(a: ptr, b: ptr, c: i64) : void {
    let r: i32 = use_strings();
    if (r == 0) { return; }
}
EOF
"$ASTER" build-obj --pic "$WORK/rodata-dedup.ast" \
    -o "$WORK/rodata-dedup.o" >/dev/null
"$ASTER" link-so --gc-sections \
    --export-only ANativeActivity_onCreate \
    "$WORK/rodata-dedup.o" -o "$WORK/rodata-dedup.so" \
    > "$WORK/rodata-dedup.out" 2>&1 \
    || { cat "$WORK/rodata-dedup.out"; fail "rodata dedup link-so"; }
python3 - "$WORK/rodata-dedup.so" <<'PYEOF'
import sys
b = open(sys.argv[1], "rb").read()
# Exact duplicate deduped and the suffix literal aliased into
# the longer string: the marker bytes occur exactly once.
assert b.count(b"string-marker") == 1, b.count(b"string-marker")
print("rodata suffix dedup ok")
PYEOF
pass "R5: carrier impls weak-pruned, entries kept, peer short name, rodata suffix dedup"
if [ "$OLD_NO_SLIM5" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.gc_probe --label probe --so-name probe \
        "$WORK/probe.t" -o "$WORK/probe-old-slim5.apk" \
        > "$WORK/probe-old-slim5.out" 2>&1 \
        || { cat "$WORK/probe-old-slim5.out"; fail "old probe slim5 build"; }
    if grep -q "td_on_touch_event_impl" "$WORK/probe-old-slim5.out"; then
        fail "old binary weak-pruned R5 impls (old-fail shape gone)"
    fi
    python3 - "$WORK/probe-old-slim5.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
b = z.read([n for n in z.namelist() if n.endswith(".so")][0])
for marker in (b"activity result: unknown request code",
               b"broadcast receiver unregistered"):
    assert marker in b, marker
print("old R5 strings ok")
PYEOF
    "$ASTER_OLD" build-obj --pic "$WORK/rodata-dedup.ast" \
        -o "$WORK/rodata-dedup-old.o" >/dev/null
    "$ASTER_OLD" link-so --gc-sections \
        --export-only ANativeActivity_onCreate \
        "$WORK/rodata-dedup-old.o" -o "$WORK/rodata-dedup-old.so" \
        > "$WORK/rodata-dedup-old.out" 2>&1 \
        || { cat "$WORK/rodata-dedup-old.out"; fail "old rodata dedup link-so"; }
    python3 - "$WORK/rodata-dedup-old.so" <<'PYEOF'
import sys
b = open(sys.argv[1], "rb").read()
assert b.count(b"string-marker") == 2, b.count(b"string-marker")
print("old rodata suffix separate ok")
PYEOF
    pass "old binary: R5 handler strings shipped, rodata suffix separate"
fi

# --- 16. default compression: deflate + extractNativeLibs ---------
# Entries deflate by default (self-written RFC 1951 encoder);
# resources.arsc stays STORED (platform mmaps it); the manifest
# declares extractNativeLibs=true so the installer extracts the
# deflated .so. --no-compress restores all-STORED with no
# extractNativeLibs attribute. Independent check: python zipfile
# (zlib inflate + CRC) reads the package, and verify-t-apk's
# compression-consistency checks pass on the real package and
# FAIL by name on mutants (deflated .so without
# extractNativeLibs, deflated resources.arsc). Old-fail: a
# pre-compression binary has no --no-compress and ships every
# entry STORED.
"$ASTER" build-t-apk --carrier activity --no-compress \
    --package com.example.gc_probe --label probe --so-name probe \
    "$WORK/probe.t" -o "$WORK/probe-nocompress.apk" \
    > "$WORK/probe-nocompress.out" 2>&1 \
    || { cat "$WORK/probe-nocompress.out"; fail "probe no-compress build"; }
python3 - "$WORK/probe-activity.apk" "$WORK/probe-nocompress.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
assert z.testzip() is None, "python zlib inflate/CRC failed"
methods = {i.filename: i.compress_type for i in z.infolist()}
# Slim6: arsc is omitted when unreferenced; when present it
# must stay STORED (platform mmaps it).
assert methods.get("resources.arsc", 0) == 0, methods
for name, m in methods.items():
    # An entry deflate would not shrink (the PNG icon) stays
    # STORED by design; everything else deflates.
    if name != "resources.arsc" and not name.endswith(".png"):
        assert m == 8, (name, m)
so = [i for i in z.infolist() if i.filename.endswith(".so")][0]
assert so.compress_size < so.file_size, (so.compress_size, so.file_size)
def has_extract(manifest):
    return (b"extractNativeLibs" in manifest or
            "extractNativeLibs".encode("utf-16-le") in manifest)
assert has_extract(z.read("AndroidManifest.xml"))
zn = zipfile.ZipFile(sys.argv[2])
assert zn.testzip() is None
assert all(i.compress_type == 0 for i in zn.infolist()), \
    [(i.filename, i.compress_type) for i in zn.infolist()]
assert not has_extract(zn.read("AndroidManifest.xml"))
print("compression ok", so.compress_size, so.file_size)
PYEOF
"$ASTER" verify-t-apk "$WORK/probe-activity.apk" \
    > "$WORK/probe-compress-verify.out" 2>&1 \
    || { cat "$WORK/probe-compress-verify.out"; \
         fail "verify compressed probe"; }
grep -q "PASS zip resources.arsc stored" \
    "$WORK/probe-compress-verify.out" \
    || fail "verifier arsc-stored check missing"
grep -q "PASS zip deflated .so vs extractNativeLibs" \
    "$WORK/probe-compress-verify.out" \
    || fail "verifier extractNativeLibs check missing"
python3 - "$WORK/probe-activity.apk" "$WORK/probe-nocompress.apk" \
    "$WORK/probe-mutant-extract.apk" "$WORK/probe-mutant-arsc.apk" <<'PYEOF'
import sys, zipfile
src = zipfile.ZipFile(sys.argv[1])
plain = zipfile.ZipFile(sys.argv[2])
# Mutant 1: deflated .so, manifest without extractNativeLibs.
with zipfile.ZipFile(sys.argv[3], "w") as out:
    for i in src.infolist():
        data = src.read(i.filename)
        if i.filename == "AndroidManifest.xml":
            data = plain.read(i.filename)
        out.writestr(i.filename, data,
                     compress_type=zipfile.ZIP_STORED
                     if i.filename == "resources.arsc"
                     else zipfile.ZIP_DEFLATED)
# Mutant 2: deflated resources.arsc (synthesized when slim6
# pruned the real entry; the stored check is about the ZIP
# method of any arsc entry present).
with zipfile.ZipFile(sys.argv[4], "w") as out:
    for i in src.infolist():
        out.writestr(i.filename, src.read(i.filename),
                     compress_type=zipfile.ZIP_DEFLATED)
    if "resources.arsc" not in src.namelist():
        out.writestr("resources.arsc", b"\0" * 64,
                     compress_type=zipfile.ZIP_DEFLATED)
print("compression mutants written")
PYEOF
if "$ASTER" verify-t-apk "$WORK/probe-mutant-extract.apk" \
        > "$WORK/probe-mutant-extract.out" 2>&1; then
    fail "verifier accepted deflated .so without extractNativeLibs"
fi
grep -q "FAIL zip deflated .so vs extractNativeLibs" \
    "$WORK/probe-mutant-extract.out" \
    || { cat "$WORK/probe-mutant-extract.out"; \
         fail "extractNativeLibs mutant not named"; }
if "$ASTER" verify-t-apk "$WORK/probe-mutant-arsc.apk" \
        > "$WORK/probe-mutant-arsc.out" 2>&1; then
    fail "verifier accepted deflated resources.arsc"
fi
grep -q "FAIL zip resources.arsc stored" \
    "$WORK/probe-mutant-arsc.out" \
    || { cat "$WORK/probe-mutant-arsc.out"; \
         fail "arsc mutant not named"; }
pass "default compression: deflate entries, arsc stored, extractNativeLibs, --no-compress stored, mutants named"
if [ "$OLD_NO_COMPRESS" -eq 1 ]; then
    python3 - "$WORK/probe-old-slim5.apk" <<'PYEOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
assert all(i.compress_type == 0 for i in z.infolist()), \
    [(i.filename, i.compress_type) for i in z.infolist()]
manifest = z.read("AndroidManifest.xml")
assert b"extractNativeLibs" not in manifest
assert "extractNativeLibs".encode("utf-16-le") not in manifest
print("old all-stored ok")
PYEOF
    pass "old binary: no --no-compress, all entries STORED, no extractNativeLibs"
fi

# --- 17. context-seed exception clear (bench abort 2026-12-14) ------
# A window subclass with a code leaf: its peer has no "context"
# field, so the creation-time GetFieldID probe throws
# NoSuchFieldError. The buggy bootstrap tested the null fid
# before p4_check with short-circuit ||, leaving the exception
# pending; ART aborted at the next JNI call. New shape checks
# (and clears) first; the verifier audits the probe site in
# the .so bytes.
cat > "$WORK/seedprobe.t" <<'EOF'
包名 示例.种子探针
类 主窗口
    方法 数到文本(值 : 长整数) : 文本
        code return String.valueOf(#值);
    结束 方法
    事件 主窗口:创建完毕()
        显示问候(数到文本(42))
    结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity \
    --package com.example.seedprobe --label seedprobe \
    --so-name seedprobe \
    "$WORK/seedprobe.t" -o "$WORK/seedprobe.apk" \
    > "$WORK/seedprobe.out" 2>&1 \
    || { cat "$WORK/seedprobe.out"; fail "seedprobe build"; }
"$ASTER" verify-t-apk "$WORK/seedprobe.apk" \
    > "$WORK/seedprobe.verify" 2>&1 \
    || { cat "$WORK/seedprobe.verify"; fail "seedprobe verify"; }
grep -q "PASS .* context-seed exception clear" \
    "$WORK/seedprobe.verify" \
    || { cat "$WORK/seedprobe.verify"; \
         fail "seedprobe verify lacks context-seed check"; }
pass "context-seed: exception cleared before branch, verify PASS"
if [ "$OLD_NO_SEEDCLEAR" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.seedprobe --label seedprobe \
        --so-name seedprobe \
        "$WORK/seedprobe.t" -o "$WORK/seedprobe-old.apk" \
        > "$WORK/seedprobe-old.out" 2>&1 \
        || { cat "$WORK/seedprobe-old.out"; \
             fail "old seedprobe build"; }
    if "$ASTER" verify-t-apk "$WORK/seedprobe-old.apk" \
            > "$WORK/seedprobe-old.verify" 2>&1; then
        fail "new verifier accepted old seedprobe (pending-exception shape)"
    fi
    grep -q "FAIL .* context-seed exception clear" \
        "$WORK/seedprobe-old.verify" \
        || { cat "$WORK/seedprobe-old.verify"; \
             fail "old seedprobe not named by context-seed check"; }
    "$ASTER_OLD" verify-t-apk "$WORK/seedprobe-old.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier rejected old seedprobe (old-fail shape gone)"
    pass "old binary: context-seed pending-exception shape, new verifier FAILs by name, old verifier PASSes"
fi

# --- 18. exception-slot global-ref release (bench overflow) -------
# p7_note_exc stored each throwable in the pending-exception
# slot as a NewGlobalRef and overwrote the slot on the next
# throw without DeleteGlobalRef: one leaked global ref per
# throw. Bench looped a throwing leaf 100k times and ART
# aborted at 50,792 leaked NPE refs (table max 51200). New
# shape releases the previous slot ref before overwriting;
# the verifier audits the capture site in the .so bytes
# ("unknown" xref anchor, DeleteGlobalRef offset load nearby).
grep -q "PASS .* exception slot global-ref release" \
    "$WORK/seedprobe.verify" \
    || { cat "$WORK/seedprobe.verify"; \
         fail "seedprobe verify lacks exception-slot release check"; }
pass "exception-slot: previous global ref released, verify PASS"
if [ "$OLD_NO_EXCRELEASE" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.seedprobe --label seedprobe \
        --so-name seedprobe \
        "$WORK/seedprobe.t" -o "$WORK/seedprobe-exc-old.apk" \
        > "$WORK/seedprobe-exc-old.out" 2>&1 \
        || { cat "$WORK/seedprobe-exc-old.out"; \
             fail "old seedprobe build (exc release)"; }
    if "$ASTER" verify-t-apk "$WORK/seedprobe-exc-old.apk" \
            > "$WORK/seedprobe-exc-old.verify" 2>&1; then
        fail "new verifier accepted old seedprobe (global-ref leak shape)"
    fi
    grep -q "FAIL .* exception slot global-ref release" \
        "$WORK/seedprobe-exc-old.verify" \
        || { cat "$WORK/seedprobe-exc-old.verify"; \
             fail "old seedprobe not named by exception-slot check"; }
    "$ASTER_OLD" verify-t-apk "$WORK/seedprobe-exc-old.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier rejected old seedprobe (exc old-fail shape gone)"
    pass "old binary: exception-slot global-ref leak shape, new verifier FAILs by name, old verifier PASSes"
fi

# --- 19. 文本.长度 native length (bench checksums 2026-12-15) ----
# 长度 is a property reader on 字符串 (CharSequence proxy), so
# findProp bound 文本.长度 to a placeholder external returning
# 0: bench string/collection checksums read 0 instead of
# 20000/100000 and the collection loop paid 100k placeholder
# calls. Native 文本 length now lowers through
# __aster_cn_t_str_length; the build log must carry no proxy
# placeholder note for the length property.
cat > "$WORK/lengthprobe.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		申请所有权限()
		变量 串 : 文本 = [[hello]]
		如果(串.长度 == 5)
			弹出提示([[长度正确]])
		结束 如果
	结束 事件
结束 类
EOF
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.lengthprobe --label lengthprobe \
    --so-name lengthprobe $STDLIB79 \
    "$WORK/lengthprobe.t" -o "$WORK/lengthprobe.apk" \
    > "$WORK/lengthprobe.out" 2>&1 \
    || { cat "$WORK/lengthprobe.out"; fail "lengthprobe build"; }
if grep -q "proxy scalar receiver '文本' cast to ptr for '字符串' property placeholder" \
        "$WORK/lengthprobe.out"; then
    cat "$WORK/lengthprobe.out"
    fail "lengthprobe still placeholder-lowers 文本.长度"
fi
"$ASTER" verify-t-apk "$WORK/lengthprobe.apk" >/dev/null 2>&1 \
    || fail "lengthprobe verify"
pass "文本.长度: native str_length, no placeholder note, verify PASS"
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.lengthprobe --label lengthprobe \
        --so-name lengthprobe $STDLIB79 \
        "$WORK/lengthprobe.t" -o "$WORK/lengthprobe-old.apk" \
        > "$WORK/lengthprobe-old.out" 2>&1 \
        || { cat "$WORK/lengthprobe-old.out"; \
             fail "old lengthprobe build"; }
    if grep -q "proxy scalar receiver '文本' cast to ptr for '字符串' property placeholder" \
            "$WORK/lengthprobe-old.out"; then
        pass "old binary: 文本.长度 placeholder note present (old-fail shape)"
    fi
fi


# --- 20. 集合 generic proxy leaf + auto-create (bench 2026-12-15) --
# Bench item 4 (变量 表 : 集合<文本>, 100k 添加成员/取成员) read
# 0 ms / checksum 0 on device. Two root causes: (1) leaf glue
# matched only the template-owner symbol, so every generic proxy
# leaf （集合/哈希表/双端队列/栈/并发集合/遍历器...) found "no
# native method body to rewrite" and the placeholder trap stayed;
# (2) declaration auto-create excluded @指代类, so 表 was null.
# Erased 模板类型1 arguments also cross as transient local-ref
# conversions (global-ref forms would overflow the global table
# at 100k elements). The probe exercises 集合<文本> add/get and
# 哈希表<文本,文本> put/get; the build log must show the generic
# instantiation rewrites and both proxy auto-create constructors,
# with no leaf-glue failure note for the exercised members.
cat > "$WORK/collectionprobe.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		申请所有权限()
		变量 表 : 集合<文本>
		表.添加成员([[x]])
		表.添加成员([[yy]])
		变量 哈希 : 哈希表<文本, 文本>
		哈希.添加项目([[k]], [[vvv]])
		如果(表.取成员(0).长度 + 表.取成员(1).长度 + 哈希.取项目([[k]]).长度 == 6)
			弹出提示([[集合正确]])
		结束 如果
	结束 事件
结束 类
EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.collectionprobe --label collectionprobe \
    --so-name collectionprobe $STDLIB79 \
    "$WORK/collectionprobe.t" -o "$WORK/collectionprobe.apk" \
    > "$WORK/collectionprobe.out" 2>&1 \
    || { cat "$WORK/collectionprobe.out"; fail "collectionprobe build"; }
for member in 集合.添加成员 集合.取成员 哈希表.添加项目 哈希表.取项目; do
    if grep -q "leaf glue for $member found no native method body" \
            "$WORK/collectionprobe.out"; then
        cat "$WORK/collectionprobe.out"
        fail "collectionprobe leaf glue still unrewritten: $member"
    fi
    grep -q "leaf glue for $member rewrote .* generic instantiation" \
        "$WORK/collectionprobe.out" \
        || { cat "$WORK/collectionprobe.out"; \
             fail "collectionprobe no generic rewrite log: $member"; }
done
grep -q "proxy auto-create 集合 -> java/util/ArrayList" \
    "$WORK/collectionprobe.out" \
    || { cat "$WORK/collectionprobe.out"; \
         fail "collectionprobe no 集合 auto-create constructor"; }
grep -q "proxy auto-create 哈希表 -> java/util/HashMap" \
    "$WORK/collectionprobe.out" \
    || { cat "$WORK/collectionprobe.out"; \
         fail "collectionprobe no 哈希表 auto-create constructor"; }
"$ASTER" verify-t-apk "$WORK/collectionprobe.apk" >/dev/null 2>&1 \
    || fail "collectionprobe verify"
pass "集合/哈希表: generic leaf glue rewritten, proxy auto-create, verify PASS"
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.collectionprobe \
        --label collectionprobe \
        --so-name collectionprobe $STDLIB79 \
        "$WORK/collectionprobe.t" \
        -o "$WORK/collectionprobe-old.apk" \
        > "$WORK/collectionprobe-old.out" 2>&1 \
        || { cat "$WORK/collectionprobe-old.out"; \
             fail "old collectionprobe build"; }
    if grep -q "leaf glue for 集合.添加成员 found no native method body" \
            "$WORK/collectionprobe-old.out" && \
       ! grep -q "proxy auto-create 集合" \
            "$WORK/collectionprobe-old.out"; then
        pass "old binary: 集合 leaf glue unrewritten + no auto-create (old-fail shape)"
    fi
fi

# --- 21. bench perf: word concat/length + JNI caches + \n ----
# Bench 2026-12-15: string append 20k took 946 ms vs Tiecode
# 255 ms (byte-wise length scan + byte-wise copy, ~200M byte
# iterations), collection add/get crossed AttachCurrentThread
# + GetMethodID + FindClass on every element, and the toast
# showed a literal \n because the bench source wrote [[\n]]
# (long text is raw in Tiecode: [[<newline>]] is a newline,
# [[\n]] is backslash+n -- the compiler must keep both).
# Length/concat are word-at-a-time now; env is TLS-cached,
# FindClass and leaf method IDs are cached. The probe runs
# under qemu: appends across word boundaries, content
# equality, unaligned literal length, long-text newline
# length 1 and raw [[\n]] length 2. Old-fail shape: the old
# binary's probe has no haszero constants (movk #0x101 /
# #0x8080) in disassembly and no cache slot names.
cat > "$WORK/concatprobe.t" <<'EOF'
类 检查
    @静态
    方法 计算() : 整数
        变量 串 : 文本 = [[]]
        变量 i : 整数 = 0
        循环(i < 100)
            串 = 串 + [[x]]
            i = i + 1
        结束 循环
        变量 合计 : 整数 = 串.长度
        变量 拼 : 文本 = [[0123456789abcdefg]] + [[h]]
        如果(拼 == [[0123456789abcdefgh]])
            合计 = 合计 + 拼.长度
        结束 如果
        变量 偏 : 文本 = [[x0123456789abcdef]]
        合计 = 合计 + 偏.长度
        变量 换行 : 文本 = [[
]]
        合计 = 合计 + 换行.长度
        变量 原样 : 文本 = [[\n]]
        合计 = 合计 + 原样.长度
        变量 空串 : 文本 = [[]] + [[]]
        合计 = 合计 + 空串.长度
        返回 合计
    结束 方法
    @静态
    方法 断言() : 整数
        如果 计算() != 138 则
            变量 空数组 : 整数[]? = 空
            返回 空数组[0]
        结束 如果
        返回 138
    结束 方法
    @静态
    变量 校验 : 整数 = 断言()
结束 类
EOF
"$ASTER" build-t "$WORK/concatprobe.t" \
    -o "$WORK/concatprobe" > "$WORK/concatprobe.out" 2>&1 \
    || { cat "$WORK/concatprobe.out"; fail "concatprobe build"; }
if [ -x /usr/bin/qemu-aarch64 ]; then
    /usr/bin/qemu-aarch64 "$WORK/concatprobe" \
        || fail "concatprobe qemu (checksum != 138)"
    pass "concat/length word paths + long-text newline/raw under qemu"
else
    pass "concatprobe build (qemu absent, run skipped)"
fi
OBJDUMP=$(command -v llvm-objdump || command -v llvm-objdump-18 \
    || command -v aarch64-linux-gnu-objdump || true)
if [ -n "$OBJDUMP" ]; then
    "$OBJDUMP" -d "$WORK/concatprobe" > "$WORK/concatprobe.dis" 2>/dev/null
    grep -q "movk.*#0x101" "$WORK/concatprobe.dis" \
        || fail "concatprobe no haszero 0x0101.. constant"
    grep -q "movk.*#0x8080" "$WORK/concatprobe.dis" \
        || fail "concatprobe no haszero 0x8080.. constant"
    pass "word length scan: haszero constants in disassembly"
fi
for marker in g_p7_env_tls g_p4_class_cache_refs g_p7_leaf_m_; do
    grep -aq "$marker" "$ASTER" \
        || fail "compiler lacks JNI cache marker $marker"
done
pass "JNI caches present (TLS env, FindClass, leaf method ID)"
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t "$WORK/concatprobe.t" \
        -o "$WORK/concatprobe-old" \
        > "$WORK/concatprobe-old.out" 2>&1 \
        || { cat "$WORK/concatprobe-old.out"; \
             fail "old concatprobe build"; }
    if [ -n "$OBJDUMP" ]; then
        "$OBJDUMP" -d "$WORK/concatprobe-old" \
            > "$WORK/concatprobe-old.dis" 2>/dev/null
        if ! grep -q "movk.*#0x101" "$WORK/concatprobe-old.dis" \
           && ! grep -aq "g_p7_env_tls" "$ASTER_OLD"; then
            pass "old binary: byte-loop concat + no JNI caches (old-fail shape)"
        fi
    fi
fi

# --- 22. 集合 text intern cache (2026-12-15) ------------------
# Bench item 4 after section 20/21: 156 ms vs Tiecode 7 ms.
# Every add paid NewStringUTF + DeleteLocalRef and every get
# paid IsInstanceOf + GetStringUTFChars + copy + release for
# the same literal element. The last converted text is now
# interned as one global jstring + native copy: repeat adds
# return the cached ref (delete-local is a no-op on it) and
# gets IsSameObject-probe (offset 192) and return the copy.
# One entry, replaced (old global released) on a different
# text. Device timing is the real gate; this section guards
# the mechanism's presence in the compiler and its absence
# in the old binary, plus collectionprobe verify above.
for marker in g_p7_intern_text g_p7_intern_ref; do
    grep -aq "$marker" "$ASTER" \
        || fail "compiler lacks intern cache marker $marker"
done
pass "集合 text intern cache present (add reuse + get IsSameObject)"
if [ -n "${ASTER_OLD:-}" ]; then
    if ! grep -aq "g_p7_intern_ref" "$ASTER_OLD"; then
        pass "old binary: no intern cache (old-fail shape)"
    fi
fi

# --- 23. native 集合<文本> shadow list (2026-12-15) ----------
# Bench item 4 after section 22: 70 ms vs Tiecode 7 ms. Every
# add/get still crossed JNI into a holder leaf that
# invokevirtual'd ArrayList, plus text<->jstring conversion.
# An auto-created 集合<文本> now keeps its elements in a
# native shadow array (owned text copies): the eleven common
# operations (add/get/set/insert/remove-at/remove-text/
# clear/size/is-empty/contains/index-of) are pure native.
# Escape to Java (leaf pack / object-to-text / forwarding
# return, all through p7_java_of_native) flushes the shadow
# into the ArrayList and unregisters; escaped or
# never-registered receivers fall back to direct ArrayList
# JNI. The probe exercises every operation, alias escape via
# 集合<对象>, object-to-text escape, post-escape fallback,
# 100 distinct texts (rotating-buffer alias guard) and an
# out-of-bounds get; checksum 3940 is the device gate. This
# section guards the mechanism in the build log + package
# bytes and its absence in the old binary.
cat > "$WORK/textlistprobe.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	方法 数到文本(值 : 长整数) : 文本
		code return String.valueOf(#值);
	结束 方法
	方法 记(行 : 文本)
		code android.util.Log.i([[TEXTLIST]], #行);
	结束 方法
	事件 启动窗口:创建完毕()
		变量 表 : 集合<文本>
		表.添加成员([[aa]])
		表.添加成员([[b]])
		表.插入成员(1, [[ccc]])
		表.置成员(0, [[dddd]])
		变量 和 : 长整数 = 表.长度 * 1000 + 表.取成员(0).长度 * 100 + 表.取成员(1).长度 * 10 + 表.取成员(2).长度
		如果(表.是否存在([[ccc]]))
			和 = 和 + 1
		结束 如果
		和 = 和 + 表.寻找成员([[b]])
		表.删除成员(1)
		表.删除成员2([[dddd]])
		和 = 和 + 表.长度 * 10 + 表.取成员(0).长度
		变量 别名 : 集合<对象> = 表
		和 = 和 + 别名.长度 * 100
		表.添加成员([[ee]])
		和 = 和 + 表.长度 + 表.取成员(1).长度
		变量 对象表 : 对象 = 表
		变量 文本表 : 文本 = 对象表
		和 = 和 + 文本表.长度
		表.清空()
		如果(表.是否为空())
			和 = 和 + 1
		结束 如果
		变量 表2 : 集合<文本>
		变量 i : 整数 = 0
		循环(i < 100)
			表2.添加成员(数到文本(i * 7))
			i = i + 1
		结束 循环
		i = 0
		循环(i < 100)
			和 = 和 + 表2.取成员(i).长度
			i = i + 1
		结束 循环
		如果(表2.是否存在([[693]]))
			和 = 和 + 1
		结束 如果
		和 = 和 + 表2.寻找成员([[693]])
		和 = 和 + 表2.取成员(1000).长度
		记([[集合快路径校验=]] + 数到文本(和))
		弹出提示([[集合快路径校验=]] + 数到文本(和), 真)
	结束 事件
结束 类
PROBE_EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.textlistprobe --label textlistprobe \
    --so-name textlistprobe $STDLIB79 \
    "$WORK/textlistprobe.t" -o "$WORK/textlistprobe.apk" \
    > "$WORK/textlistprobe.out" 2>&1 \
    || { cat "$WORK/textlistprobe.out"; fail "textlistprobe build"; }
for member in 添加成员 取成员 长度 是否存在 清空; do
    grep -q "leaf glue for 集合.$member native text-list fast path" \
        "$WORK/textlistprobe.out" \
        || { cat "$WORK/textlistprobe.out"; \
             fail "textlistprobe no native fast path: $member"; }
done
"$ASTER" verify-t-apk "$WORK/textlistprobe.apk" >/dev/null 2>&1 \
    || fail "textlistprobe verify"
mkdir -p "$WORK/textlistprobe-unzip"
unzip -o -q "$WORK/textlistprobe.apk" -d "$WORK/textlistprobe-unzip" \
    || fail "textlistprobe unzip"
grep -aq "p7 textlist" \
    "$WORK/textlistprobe-unzip/lib/arm64-v8a/libtextlistprobe.so" \
    || fail "textlistprobe .so lacks shadow runtime"
pass "集合<文本>: native shadow fast path, escape flush, verify PASS"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_TEXTLIST" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.textlistprobe --label textlistprobe \
        --so-name textlistprobe $STDLIB79 \
        "$WORK/textlistprobe.t" \
        -o "$WORK/textlistprobe-old.apk" \
        > "$WORK/textlistprobe-old.out" 2>&1 \
        || { cat "$WORK/textlistprobe-old.out"; \
             fail "old textlistprobe build"; }
    if grep -q "native text-list fast path" \
            "$WORK/textlistprobe-old.out"; then
        fail "old textlistprobe unexpectedly took fast path"
    fi
    mkdir -p "$WORK/textlistprobe-old-unzip"
    unzip -o -q "$WORK/textlistprobe-old.apk" \
        -d "$WORK/textlistprobe-old-unzip" \
        || fail "old textlistprobe unzip"
    if grep -aq "p7 textlist" \
        "$WORK/textlistprobe-old-unzip/lib/arm64-v8a/libtextlistprobe.so"; then
        fail "old textlistprobe .so unexpectedly has shadow runtime"
    fi
    pass "old binary: no native shadow list (old-fail shape)"
fi

# --- 24. slim round 6: glue/JNI data-ization, shadow gate, -----
# --- manifest/arsc slimming (2026-12-15) -----------------------
# Template (安卓窗口) 30,993 B at 9afb3c8 vs Tiecode 11,125 B.
# Mechanisms: (a) shadow escape/register emitted only when a
# shadow operation is reachable from entry roots -- the
# template defines the operations (stdlib) but never calls
# them, yet shipped escape/entry/method plus the intern
# conversion (~3.3 KB .text); (b) submit split per kind, so
# unused submission paths (thread/runOnUiThread/async
# holder/pools) prune instead of one 4,272 B dispatcher;
# (c) leaf glue descriptor helpers + peer register passing
# the packed fill blob directly (no per-peer fill wrapper);
# (d) class-name map as one packed blob, not an if-chain;
# (e) manifest: typed attributes carry no raw string
# (rawValue=NO_INDEX), default-valued hasCode/debuggable
# omitted, duplicate activity label omitted; (f)
# resources.arsc omitted when no app resource is referenced
# (icon already pruned, literal label, no declared
# resources/components/app references -- fail-closed in
# packaging when combined with a referencing input).
# The probe is template-shaped: 弹出提示 only, no 集合<文本>.
cat > "$WORK/slim6probe.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
PROBE_EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.slim6probe --label slim6probe \
    --so-name slim6probe $STDLIB79 \
    "$WORK/slim6probe.t" -o "$WORK/slim6probe.apk" \
    > "$WORK/slim6probe.out" 2>&1 \
    || { cat "$WORK/slim6probe.out"; fail "slim6probe build"; }
grep -q "resources.arsc pruned" "$WORK/slim6probe.out" \
    || { cat "$WORK/slim6probe.out"; \
         fail "slim6probe arsc not pruned"; }
"$ASTER" verify-t-apk "$WORK/slim6probe.apk" >/dev/null 2>&1 \
    || fail "slim6probe verify"
mkdir -p "$WORK/slim6probe-unzip"
unzip -o -q "$WORK/slim6probe.apk" -d "$WORK/slim6probe-unzip" \
    || fail "slim6probe unzip"
if [ -e "$WORK/slim6probe-unzip/resources.arsc" ]; then
    fail "slim6probe still carries resources.arsc"
fi
# No reachable shadow operation: the ArrayList registration
# check must not ship. Only submit kind 2 (Handler post, via
# 弹出提示) is used: the async-holder submit strings of the
# other kinds must not ship either.
if grep -aq "java/util/ArrayList" \
        "$WORK/slim6probe-unzip/lib/arm64-v8a/libslim6probe.so"; then
    fail "slim6probe .so still carries shadow registration"
fi
if grep -aq "submitGlobal" \
        "$WORK/slim6probe-unzip/lib/arm64-v8a/libslim6probe.so"; then
    fail "slim6probe .so still carries unused submit kinds"
fi
# Kind-2 submit evidence: the Handler post path strings. (This
# used to grep the TLS name g_p7_submit_env, which only appeared
# because TLS symbols leaked into .dynsym/.dynstr; section 31
# hides them, so the name must NOT be the probe any more.)
grep -aq "android/os/Handler" \
    "$WORK/slim6probe-unzip/lib/arm64-v8a/libslim6probe.so" \
    || fail "slim6probe .so lacks per-kind submit"
pass "slim6: arsc pruned, shadow gated, submit per-kind, verify PASS"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_SLIM6" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 \
        "$WORK/slim6probe.t" \
        -o "$WORK/slim6probe-old.apk" \
        > "$WORK/slim6probe-old.out" 2>&1 \
        || { cat "$WORK/slim6probe-old.out"; \
             fail "old slim6probe build"; }
    if grep -q "resources.arsc pruned" "$WORK/slim6probe-old.out"; then
        fail "old slim6probe unexpectedly pruned arsc"
    fi
    mkdir -p "$WORK/slim6probe-old-unzip"
    unzip -o -q "$WORK/slim6probe-old.apk" \
        -d "$WORK/slim6probe-old-unzip" \
        || fail "old slim6probe unzip"
    [ -e "$WORK/slim6probe-old-unzip/resources.arsc" ] \
        || fail "old slim6probe unexpectedly lacks arsc"
    grep -aq "java/util/ArrayList" \
        "$WORK/slim6probe-old-unzip/lib/arm64-v8a/libslim6probe.so" \
        || fail "old slim6probe .so unexpectedly lacks shadow"
    grep -aq "submitGlobal" \
        "$WORK/slim6probe-old-unzip/lib/arm64-v8a/libslim6probe.so" \
        || fail "old slim6probe .so unexpectedly lacks submit kinds"
    pass "old binary: arsc + shadow + all submit kinds (old-fail shape)"
fi


# --- 25. signing schemes: v1+v2+v3 default (2026-12-15) ------
# Template signature was 4,794 B of 28,356: v1 entries ~1,820 +
# v2 pair 1,465 + v3 pair 1,477 + block frame, each scheme
# carrying its own certificate + RSA-2048 signature. Platform
# rules: below API 24 only v1 verifies; API 24..27 verify v2
# and ignore v3; API 28+ verify v3 if present, else v2. The
# template declares minSdk 26, so v1 (no installable device
# reads it) and v3 (same, and no rotation lineage) were dead
# bytes. The minimal covering set shipped briefly, then the
# user restored the full v1+v2+v3 triple sign as default
# (2026-12-15, matching Tiecode); --sign-schemes still
# overrides with a subset and a subset missing a
# required scheme is refused by name. The independent
# verifier derives the requirement from the manifest minSdk
# + signing-block pair IDs; mutants below (v1 stripped from
# a minSdk-21 package, v2 pair stripped from a minSdk-26
# v2+v3 package) passed the old verifier and must fail the
# new one by name.
cat > "$WORK/sigprobe.py" <<'SIGPYEOF'
import struct, sys, zipfile
path = sys.argv[1]
data = open(path, 'rb').read()
z = zipfile.ZipFile(path)
names = z.namelist()
eocd = data.rfind(b'PK\x05\x06')
cd = struct.unpack('<I', data[eocd+16:eocd+20])[0]
pairs = []
if data[cd-16:cd] == b'APK Sig Block 42':
    size = struct.unpack('<Q', data[cd-24:cd-16])[0]
    start = cd - (size + 8)
    off = start + 8
    while off < cd - 24:
        pairlen = struct.unpack('<Q', data[off:off+8])[0]
        pairs.append(struct.unpack('<I', data[off+8:off+12])[0])
        off += pairlen + 8
print("v1", 1 if any(n.startswith("META-INF/") for n in names) else 0)
print("v2", 1 if 0x7109871a in pairs else 0)
print("v3", 1 if 0xf05368c0 in pairs else 0)
SIGPYEOF
cat > "$WORK/sigmutant.py" <<'SIGPYEOF'
import struct, sys
mode, src, dst = sys.argv[1], sys.argv[2], sys.argv[3]
data = bytearray(open(src, 'rb').read())
eocd = data.rfind(b'PK\x05\x06')
cd = struct.unpack('<I', data[eocd+16:eocd+20])[0]
cdsize = struct.unpack('<I', data[eocd+12:eocd+16])[0]
size = struct.unpack('<Q', data[cd-24:cd-16])[0]
sbstart = cd - (size + 8)
if mode == "strip-v2-pair":
    off = sbstart + 8
    keep = bytearray()
    while off < cd - 24:
        pairlen = struct.unpack('<Q', data[off:off+8])[0]
        pid = struct.unpack('<I', data[off+8:off+12])[0]
        if pid != 0x7109871a:
            keep += data[off:off+pairlen+8]
        off += pairlen + 8
    block = bytearray()
    newsize = len(keep) + 24
    block += struct.pack('<Q', newsize) + keep
    block += struct.pack('<Q', newsize) + b'APK Sig Block 42'
    out = data[:sbstart] + block + data[cd:]
    neweocd = len(out) - 22
    struct.pack_into('<I', out, neweocd+16, sbstart + len(block))
    open(dst, 'wb').write(out)
elif mode == "strip-signing-block":
    # Drop the whole Signing Block: a v1-only package whose
    # manifest still targets API 35 (Android 11+ refuses it).
    out = bytearray(data[:sbstart] + data[cd:])
    struct.pack_into('<I', out, len(out)-22+16, sbstart)
    open(dst, 'wb').write(out)
elif mode == "strip-v1-entries":
    # Rebuild local entries + CD without META-INF, keeping the
    # signing block bytes verbatim (digests go stale; the
    # independent verifier checks presence/shape, which is
    # exactly the surface under test).
    entries = []
    p = 0
    while p < sbstart:
        assert data[p:p+4] == b'PK\x03\x04'
        nl, el = struct.unpack('<HH', data[p+26:p+30])
        csize = struct.unpack('<I', data[p+18:p+22])[0]
        name = bytes(data[p+30:p+30+nl]).decode()
        entries.append((name, bytes(data[p:p+30+nl+el+csize])))
        p += 30 + nl + el + csize
    cdentries = {}
    p = cd
    while p < cd + cdsize:
        assert data[p:p+4] == b'PK\x01\x02'
        nl, el, cl = struct.unpack('<HHH', data[p+28:p+34])
        name = bytes(data[p+46:p+46+nl]).decode()
        cdentries[name] = bytearray(data[p:p+46+nl+el+cl])
        p += 46 + nl + el + cl
    out = bytearray()
    newcd = bytearray()
    count = 0
    for name, blob in entries:
        if name.startswith("META-INF/"):
            continue
        rec = cdentries[name]
        struct.pack_into('<I', rec, 42, len(out))
        out += blob
        newcd += rec
        count += 1
    out += data[sbstart:cd]
    cdoff = len(out)
    out += newcd
    out += struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, count, count,
                       len(newcd), cdoff, 0)
    open(dst, 'wb').write(out)
SIGPYEOF
sigbuild() {
    out=$1; shift
    "$ASTER" build-t-apk --carrier activity \
        --package com.example.sig_probe --label sig --so-name sig \
        "$@" "$WORK/probe.t" -o "$out" > "$out.log" 2>&1
}
sigbuild "$WORK/sig-default.apk" \
    || { cat "$WORK/sig-default.apk.log"; fail "sig default build"; }
python3 "$WORK/sigprobe.py" "$WORK/sig-default.apk" > "$WORK/sig-default.probe"
grep -q "^v1 1$" "$WORK/sig-default.probe" \
    || fail "minSdk 26 default lacks v1 (full triple sign)"
grep -q "^v2 1$" "$WORK/sig-default.probe" \
    || fail "minSdk 26 default lacks v2"
grep -q "^v3 1$" "$WORK/sig-default.probe" \
    || fail "minSdk 26 default lacks v3 (full triple sign)"
"$ASTER" verify-t-apk "$WORK/sig-default.apk" \
    > "$WORK/sig-default.verify" 2>&1 \
    || { cat "$WORK/sig-default.verify"; fail "sig default verify-t-apk"; }
grep -q "signing schemes cover minSdk range" "$WORK/sig-default.verify" \
    || fail "verify-t-apk lacks scheme coverage check"
"$ASTER" verify-apk "$WORK/sig-default.apk" >/dev/null 2>&1 \
    || fail "sig default verify-apk"
sigbuild "$WORK/sig-triple.apk" --sign-schemes 1,2,3 \
    || { cat "$WORK/sig-triple.apk.log"; fail "sig triple build"; }
python3 "$WORK/sigprobe.py" "$WORK/sig-triple.apk" > "$WORK/sig-triple.probe"
grep -q "^v1 1$" "$WORK/sig-triple.probe" \
    && grep -q "^v2 1$" "$WORK/sig-triple.probe" \
    && grep -q "^v3 1$" "$WORK/sig-triple.probe" \
    || fail "--sign-schemes 1,2,3 did not triple-sign"
"$ASTER" verify-t-apk "$WORK/sig-triple.apk" >/dev/null 2>&1 \
    || fail "sig triple verify-t-apk"
"$ASTER" verify-apk "$WORK/sig-triple.apk" >/dev/null 2>&1 \
    || fail "sig triple verify-apk"
sigbuild "$WORK/sig-v2only.apk" --sign-schemes 2 \
    || { cat "$WORK/sig-v2only.apk.log"; fail "sig v2-only build"; }
python3 "$WORK/sigprobe.py" "$WORK/sig-v2only.apk" > "$WORK/sig-v2only.probe"
grep -q "^v1 0$" "$WORK/sig-v2only.probe" \
    && grep -q "^v2 1$" "$WORK/sig-v2only.probe" \
    && grep -q "^v3 0$" "$WORK/sig-v2only.probe" \
    || fail "--sign-schemes 2 is not v2-only"
[ "$(stat -c%s "$WORK/sig-v2only.apk")" -lt \
  "$(stat -c%s "$WORK/sig-default.apk")" ] \
    || fail "explicit v2-only package is not smaller than default triple"
if sigbuild "$WORK/sig-bad.apk" --sign-schemes 3; then
    fail "--sign-schemes 3 at minSdk 26 was accepted"
fi
grep -q "scheme 2 is required" "$WORK/sig-bad.apk.log" \
    || { cat "$WORK/sig-bad.apk.log"; \
         fail "refusal does not name scheme 2"; }
# v1-only targeting API 30+ is refused (Android 11 rule),
# however old minSdk is.
if sigbuild "$WORK/sig-bad2.apk" --min-sdk 21 --target-sdk 35 \
        --sign-schemes 1; then
    fail "--sign-schemes 1 at targetSdk 35 was accepted"
fi
grep -q "Android 11" "$WORK/sig-bad2.apk.log" \
    || { cat "$WORK/sig-bad2.apk.log"; \
         fail "v1-only refusal does not name Android 11"; }
sigbuild "$WORK/sig-21.apk" --min-sdk 21 \
    || { cat "$WORK/sig-21.apk.log"; fail "sig minSdk21 build"; }
python3 "$WORK/sigprobe.py" "$WORK/sig-21.apk" > "$WORK/sig-21.probe"
grep -q "^v1 1$" "$WORK/sig-21.probe" \
    && grep -q "^v2 1$" "$WORK/sig-21.probe" \
    && grep -q "^v3 1$" "$WORK/sig-21.probe" \
    || fail "minSdk 21 default is not v1+v2+v3"
"$ASTER" verify-t-apk "$WORK/sig-21.apk" >/dev/null 2>&1 \
    || fail "sig minSdk21 verify-t-apk"
"$ASTER" verify-apk "$WORK/sig-21.apk" >/dev/null 2>&1 \
    || fail "sig minSdk21 verify-apk"
sigbuild "$WORK/sig-28.apk" --min-sdk 28 \
    || { cat "$WORK/sig-28.apk.log"; fail "sig minSdk28 build"; }
python3 "$WORK/sigprobe.py" "$WORK/sig-28.apk" > "$WORK/sig-28.probe"
grep -q "^v1 1$" "$WORK/sig-28.probe" \
    && grep -q "^v2 1$" "$WORK/sig-28.probe" \
    && grep -q "^v3 1$" "$WORK/sig-28.probe" \
    || fail "minSdk 28 default is not v1+v2+v3"
"$ASTER" verify-t-apk "$WORK/sig-28.apk" >/dev/null 2>&1 \
    || fail "sig minSdk28 verify-t-apk"
"$ASTER" verify-apk "$WORK/sig-28.apk" >/dev/null 2>&1 \
    || fail "sig minSdk28 verify-apk"
# Mutants: required scheme stripped after signing.
python3 "$WORK/sigmutant.py" strip-v1-entries \
    "$WORK/sig-21.apk" "$WORK/sig-21-mutant.apk"
if "$ASTER" verify-t-apk "$WORK/sig-21-mutant.apk" \
        > "$WORK/sig-21-mutant.verify" 2>&1; then
    fail "minSdk 21 package without v1 passed verify-t-apk"
fi
grep -q "verifies v1 only" "$WORK/sig-21-mutant.verify" \
    || fail "minSdk 21 mutant failure does not name v1"
sigbuild "$WORK/sig-23.apk" --sign-schemes 2,3 \
    || { cat "$WORK/sig-23.apk.log"; fail "sig 2,3 build"; }
python3 "$WORK/sigmutant.py" strip-v2-pair \
    "$WORK/sig-23.apk" "$WORK/sig-23-mutant.apk"
if "$ASTER" verify-t-apk "$WORK/sig-23-mutant.apk" \
        > "$WORK/sig-23-mutant.verify" 2>&1; then
    fail "minSdk 26 v3-only package passed verify-t-apk"
fi
grep -q "ignores v3" "$WORK/sig-23-mutant.verify" \
    || fail "v3-only mutant failure does not name the rule"
python3 "$WORK/sigmutant.py" strip-signing-block \
    "$WORK/sig-21.apk" "$WORK/sig-21-v1only.apk"
if "$ASTER" verify-t-apk "$WORK/sig-21-v1only.apk" \
        > "$WORK/sig-21-v1only.verify" 2>&1; then
    fail "v1-only targetSdk-35 package passed verify-t-apk"
fi
grep -q "Android 11" "$WORK/sig-21-v1only.verify" \
    || fail "v1-only mutant failure does not name Android 11"
pass "signing schemes: v1+v2+v3 default, explicit subsets, refusals + mutants named"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_SIGSCHEMES" -eq 1 ]; then
    # Old binary triple-signs the same probe and its verifier
    # accepts both mutants (presence-only signing checks) and
    # rejects the new v2-only package for missing META-INF.
    "$ASTER_OLD" build-t-apk --carrier activity \
        --package com.example.sig_probe --label sig --so-name sig \
        "$WORK/probe.t" -o "$WORK/sig-old.apk" \
        > "$WORK/sig-old.out" 2>&1 \
        || { cat "$WORK/sig-old.out"; fail "old sig build"; }
    python3 "$WORK/sigprobe.py" "$WORK/sig-old.apk" \
        > "$WORK/sig-old.probe"
    grep -q "^v1 1$" "$WORK/sig-old.probe" \
        && grep -q "^v3 1$" "$WORK/sig-old.probe" \
        || fail "old binary did not triple-sign (old-fail shape gone)"
    "$ASTER_OLD" verify-t-apk "$WORK/sig-21-mutant.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier rejects minSdk21-no-v1 mutant (old-fail shape gone)"
    "$ASTER_OLD" verify-t-apk "$WORK/sig-23-mutant.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier rejects v3-only mutant (old-fail shape gone)"
    "$ASTER_OLD" verify-t-apk "$WORK/sig-21-v1only.apk" \
        >/dev/null 2>&1 \
        || fail "old verifier rejects v1-only mutant (old-fail shape gone)"
    if "$ASTER_OLD" verify-apk "$WORK/sig-v2only.apk" \
            > "$WORK/sig-old-verify.out" 2>&1; then
        fail "old verify-apk accepts v2-only package (old-fail shape gone)"
    fi
    grep -q "META-INF" "$WORK/sig-old-verify.out" \
        || fail "old verify-apk failure does not name META-INF"
    pass "old binary: triple-signs, mutants pass, v2-only rejected (old-fail shape)"
fi

# --- 26. perf-rest: view init + worker class loading ---------
# Bench rest items (2026-12-15): 设文本10k measured the
# exception path -- 文本框.内容 threw NPE per call because
# p7_create's no-arg peer construction bypassed the
# (Context) ctor chain that ran onInit() (view =
# onCreateView(context)), and joint member-gc had pruned
# onInit/onCreateView from the shipped DEX (the broad .so
# name pool does not root generated peer members). And the
# 协程等待 line never appeared: 等待 线程.延时(...) runs
# its leaf on the await pool worker, where FindClass uses
# the system class loader and cannot see the 安卓线程
# holder peer, so the awaited task failed silently (a
# pure-native awaited call resumed fine on device).
# Fixes: p7_seed_context_field runs onInit() after context
# seeding when the view field is still null, the driver
# roots onInit for kept view-family peers, and
# p4_find_class retries through the carrier Activity's
# class loader. Device is the real gate (read-back text +
# coroutine resume); this section guards the shipped
# surface: DEX keeps onInit/onCreateView, .so carries the
# classloader fallback strings, old package has neither.
cat > "$WORK/perfrestprobe.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	@组件配置({内容="探针", 宽度=-1, 高度=-2}, 父布局=根布局)
	变量 结果框 : 文本框
	方法 休眠十毫秒() : 整数
		线程.延时(10)
		返回 1
	结束 方法
	@异步方法
	方法 协程流程() : 整数
		变量 值 : 整数 = 等待 休眠十毫秒()
		返回 值
	结束 方法
	事件 启动窗口:创建完毕()
		结果框.内容 = [[新文本]]
		变量 任务对象 : 任务<整数> = 协程流程()
	结束 事件
结束 类
PROBE_EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.perfrestprobe --label perfrestprobe \
    --so-name perfrestprobe $STDLIB79 \
    "$WORK/perfrestprobe.t" -o "$WORK/perfrestprobe.apk" \
    > "$WORK/perfrestprobe.out" 2>&1 \
    || { cat "$WORK/perfrestprobe.out"; fail "perfrestprobe build"; }
"$ASTER" verify-t-apk "$WORK/perfrestprobe.apk" >/dev/null 2>&1 \
    || fail "perfrestprobe verify"
mkdir -p "$WORK/perfrestprobe-unzip"
unzip -o -q "$WORK/perfrestprobe.apk" \
    -d "$WORK/perfrestprobe-unzip" || fail "perfrestprobe unzip"
grep -aq "onInit" "$WORK/perfrestprobe-unzip/classes.dex" \
    || fail "perfrestprobe DEX lacks onInit (view init pruned)"
grep -aq "onCreateView" "$WORK/perfrestprobe-unzip/classes.dex" \
    || fail "perfrestprobe DEX lacks onCreateView"
grep -aq "loadClass" \
    "$WORK/perfrestprobe-unzip/lib/arm64-v8a/libperfrestprobe.so" \
    || fail "perfrestprobe .so lacks classloader fallback"
grep -aq "getClassLoader" \
    "$WORK/perfrestprobe-unzip/lib/arm64-v8a/libperfrestprobe.so" \
    || fail "perfrestprobe .so lacks getClassLoader"
pass "perf-rest: onInit/onCreateView kept, classloader fallback shipped, verify PASS"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_PERFREST" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/perfrestprobe-old.apk" \
        > "$WORK/perfrestprobe-old.out" 2>&1 \
        || { cat "$WORK/perfrestprobe-old.out"; \
             fail "old perfrestprobe build"; }
    mkdir -p "$WORK/perfrestprobe-old-unzip"
    unzip -o -q "$WORK/perfrestprobe-old.apk" \
        -d "$WORK/perfrestprobe-old-unzip" \
        || fail "old perfrestprobe unzip"
    # onInit stays as a call-site string in the old DEX
    # （窗口.onCreate calls it); the pruned definition shows
    # as the missing onCreateView it alone referenced.
    if grep -aq "onCreateView" \
            "$WORK/perfrestprobe-old-unzip/classes.dex"; then
        fail "old perfrestprobe DEX unexpectedly keeps onCreateView"
    fi
    if grep -aq "loadClass" \
            "$WORK/perfrestprobe-old-unzip/lib/arm64-v8a/libperfrestprobe.so"; then
        fail "old perfrestprobe .so unexpectedly has classloader fallback"
    fi
    pass "old binary: onInit pruned + no classloader fallback (old-fail shape)"
fi

# --- 27. coroutine classloader receiver (2026-12-15) --------
# Full-sign bench on device (NX789J, virtual display, two
# runs): 设文本 fixed, but no 协程等待20x10ms BENCH line and
# no Toast. Root cause: p4_find_class_via_loader (521d67c)
# called getClassLoader with the Class object (act_cls) as
# receiver instead of the Activity (g_p4_activity); ART
# rejects the virtual call, p4_check clears it, the fallback
# answers null, the awaited 线程.延时 leaf fails, and the
# failure propagates silently -- the coroutine never
# resumes. Section 26 guarded only the shipped strings,
# which is how this shipped. Device is the real gate
# (coroutine BENCH line + Toast); this section guards the
# receiver in the embedded bootstrap template and that the
# probe package still builds/verifies with the fallback.
# The await-pool home half (dedicated==2 dead branch) is
# guarded functionally by check-p5-r6 awaitpool mode.
grep -aq "call_obj(env, g_p4_activity, loader_mid" "$ASTER" \
    || fail "bootstrap getClassLoader receiver is not the Activity"
if grep -aq "call_obj(env, act_cls, loader_mid" "$ASTER"; then
    fail "bootstrap still calls getClassLoader on the Class object"
fi
pass "coroutine fix: getClassLoader receiver is the Activity"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_COROFIX" -eq 1 ]; then
    if grep -aq "call_obj(env, g_p4_activity, loader_mid" \
            "$ASTER_OLD"; then
        fail "old binary unexpectedly has the receiver fix"
    fi
    pass "old binary: getClassLoader on Class object (old-fail shape)"
fi

# --- 28. register-common app class loader (2026-12-15) -----
# Probe package on device (NX789J, virtual display, two
# runs, sha256 07516231...): BENCH probe sync start /
# async start / before await / sync end / leaf enter /
# leaf exit (1 ms, Thread.sleep(10) never ran), then no
# after-await, no async done, no Toast. Root cause:
# p7_register_common looked the peer class up with raw
# FindClass, which on an await-pool worker uses the system
# class loader and cannot see app peer classes. The
# 安卓线程 holder's first native use is that worker leaf,
# so registration failed, p7_note_exc set the pending
# slot, the glue returned without calling, the await
# wrapper failed the task and the waiter propagated to
# FAILED silently. Section 27's receiver fix was in
# p4_find_class_via_loader, which this path never called.
# Fix: p7_register_common routes through p4_find_class
# (Activity classloader fallback, worker-safe), keeping
# the exc-slot failure signal for a truly missing class.
# Device is the real gate (probe after-await x3 + bench
# 协程等待 line); this section guards the bootstrap
# template shape, old binary lacks it.
grep -aq "p7_register_common app-loader FindClass" "$ASTER" \
    || fail "p7_register_common does not use the app class loader"
grep -aq "let cls: ptr = p4_find_class(env, binary);" "$ASTER" \
    || fail "bootstrap lacks p4_find_class(env, binary) register lookup"
pass "coroutine fix: peer registration uses app class loader"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_REGLOADER" -eq 1 ]; then
    if grep -aq "p7_register_common app-loader FindClass" \
            "$ASTER_OLD"; then
        fail "old binary unexpectedly has the register loader fix"
    fi
    pass "old binary: raw FindClass peer registration (old-fail shape)"
fi

# --- 29. static proxy receiver slot (2026-12-15) -----------
# Bench on device (virtual display, segmented probe): the
# coroutine resumed but each 线程.延时(10) slept 13415 ms
# after a Toast, 0 ms without one, and 延时(1000) slept
# far past 12 s, while direct code Thread.sleep(1000) was
# exact. Root cause: a static proxy leaf's DEX descriptor
# carries the receiver first （安卓线程.延时:
# (Ljava/lang/Thread;J)V) but its native glue has no self
# and packed parameters from jvalue slot 0, so the DEX
# body read the duration from slot 1 -- leftover garbage
# from the previous leaf call (Toast leaf: 13415, probe:
# 0). Every static proxy leaf shifted the same way.
# Fix: pack a null receiver slot when the descriptor has
# one more parameter than the glue. This section audits
# the generated bootstrap independently: descriptor
# parameter count (JNI spec) vs packed jvalue slots.
cat > "$WORK/slotaudit.py" <<'PYEOF'
import re, sys
s = open(sys.argv[1], encoding="utf-8", errors="replace").read()
bad = 0
abad = 0
total = 0
for m in re.finditer(r'fn (p7_leaf_\d+)\([^)]*\)[^{]*\{(.*?)\n\}', s, re.S):
    body = m.group(2)
    dm = re.search(r'p7_leaf_method\(env, [^,]+, [^,]+, "[^"]*", '
                   r'"([^"]*)", \d, "([^"]*)"\)', body)
    if not dm:
        continue
    total += 1
    desc = dm.group(1)
    params = desc[1:desc.index(')')]
    i = c = 0
    while i < len(params):
        while i < len(params) and params[i] == '[':
            i += 1
        if i < len(params) and params[i] == 'L':
            i = params.index(';', i) + 1
        else:
            i += 1
        c += 1
    slots = sorted(set(int(x) for x in
                       re.findall(r'g_p7_args \+ (\d+)', body)))
    if slots != [8 * k for k in range(c)]:
        bad += 1
        if bad <= 5:
            print("slot mismatch", m.group(1), dm.group(2),
                  desc, "slots", slots)
    # Merge interaction (runtime-slim x static-proxy receiver):
    # every a_str_<slot> the pack site assigns must be declared
    # by the predeclare site, and vice versa. The pre-fix merge
    # assigned a_str_2 with no declaration on static
    # String-receiver leaves and the bootstrap did not compile.
    declared = set(re.findall(r'let (a_str_\d+):', body))
    assigned = set(re.findall(r'(a_str_\d+) = p7_jstring', body))
    if declared != assigned:
        abad += 1
        if abad <= 5:
            print("a_str mismatch", m.group(1), dm.group(2),
                  desc, "declared", sorted(declared),
                  "assigned", sorted(assigned))
print("leaf glue audited", total, "slot mismatches", bad,
      "a_str mismatches", abad)
PYEOF
ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap29.ast" \
    "$ASTER" build-t-apk --carrier activity \
    --placeholder-externals --runtime-dir "$REPO/src/runtime" \
    --package com.example.perfrestprobe --label perfrestprobe \
    --so-name perfrestprobe $STDLIB79 \
    "$WORK/perfrestprobe.t" -o "$WORK/perfrestprobe29.apk" \
    > "$WORK/perfrestprobe29.out" 2>&1 \
    || { cat "$WORK/perfrestprobe29.out"; fail "section29 build"; }
python3 "$WORK/slotaudit.py" "$WORK/bootstrap29.ast" \
    > "$WORK/slotaudit29.txt" || fail "section29 slot audit run"
cat "$WORK/slotaudit29.txt"
grep -q "slot mismatches 0 a_str mismatches 0$" "$WORK/slotaudit29.txt" \
    || fail "leaf glue jvalue slots do not match descriptors"
pass "static proxy leaves pack receiver slot (descriptor audit)"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_STATICPROXY" -eq 1 ]; then
    ASTER_P7_DUMP_BOOTSTRAP="$WORK/bootstrap29-old.ast" \
        "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/perfrestprobe29-old.apk" \
        > "$WORK/perfrestprobe29-old.out" 2>&1 \
        || { cat "$WORK/perfrestprobe29-old.out"; \
             fail "old section29 build"; }
    python3 "$WORK/slotaudit.py" "$WORK/bootstrap29-old.ast" \
        > "$WORK/slotaudit29-old.txt" \
        || fail "old section29 slot audit run"
    cat "$WORK/slotaudit29-old.txt"
    if grep -q "slot mismatches 0 " "$WORK/slotaudit29-old.txt"; then
        fail "old binary unexpectedly packs receiver slots"
    fi
    pass "old binary: static proxy slot shift (old-fail shape)"
fi

# --- 30. default window events ------------------------------
# Audit (2026-12-15, user: 返回键默认事件被砍了，结绳没砍）:
# 窗口.返回键被按下 carries @输出名("onBackPressed") but the
# peer leaf shipped under the Chinese name and joint
# member-gc pruned it; the carrier Activity overrode only
# onCreate/onStart/onDestroy/dispatch*/permission/result, so
# onResume/onPause/onStop/onRestart/onConfigurationChanged/
# menu/onBackPressed never reached the window, and the
# dispatch* DEX bodies were inverted (handled fell to super,
# unhandled returned). Fixes: @输出名 honoured as the DEX
# name, full carrier default-event surface, dispatch
# semantics corrected, runtime window-event hook dispatching
# 返回键被按下/按下某键/被销毁 (RegisterNatives binds the
# runtime directly) and bootstrap dispatch for the rest.
# Device is the real gate (back key behaviour); this section
# guards the shipped surface + verifier old-fail.
cat > "$WORK/defaultevents.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好]])
	结束 事件
	事件 启动窗口:返回键被按下()
		弹出提示([[返回]])
	结束 事件
	事件 启动窗口:被恢复()
	结束 事件
结束 类
PROBE_EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.defaultevents --label defaultevents \
    --so-name defaultevents $STDLIB79 \
    "$WORK/defaultevents.t" -o "$WORK/defaultevents.apk" \
    > "$WORK/defaultevents.out" 2>&1 \
    || { cat "$WORK/defaultevents.out"; fail "defaultevents build"; }
"$ASTER" verify-t-apk "$WORK/defaultevents.apk" \
    > "$WORK/defaultevents-verify.out" 2>&1 \
    || { cat "$WORK/defaultevents-verify.out"; \
         fail "defaultevents verify"; }
grep -q "carrier default events" "$WORK/defaultevents-verify.out" \
    || fail "verify lacks carrier default events check"
mkdir -p "$WORK/defaultevents-unzip"
unzip -o -q "$WORK/defaultevents.apk" \
    -d "$WORK/defaultevents-unzip" || fail "defaultevents unzip"
for name in onBackPressed onResume onPause onStop onRestart \
            onConfigurationChanged onCreateOptionsMenu \
            onOptionsItemSelected nf; do
    grep -aq "$name" "$WORK/defaultevents-unzip/classes.dex" \
        || fail "defaultevents DEX lacks $name"
done
pass "default events: carrier surface + onBackPressed shipped, verify PASS"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_DEFAULTEVENTS" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.defaultevents --label defaultevents \
        --so-name defaultevents $STDLIB79 \
        "$WORK/defaultevents.t" \
        -o "$WORK/defaultevents-old.apk" \
        > "$WORK/defaultevents-old.out" 2>&1 \
        || { cat "$WORK/defaultevents-old.out"; \
             fail "old defaultevents build"; }
    mkdir -p "$WORK/defaultevents-old-unzip"
    unzip -o -q "$WORK/defaultevents-old.apk" \
        -d "$WORK/defaultevents-old-unzip" \
        || fail "old defaultevents unzip"
    if grep -aq "onBackPressed" \
            "$WORK/defaultevents-old-unzip/classes.dex"; then
        fail "old defaultevents DEX unexpectedly has onBackPressed"
    fi
    if "$ASTER" verify-t-apk "$WORK/defaultevents-old.apk" \
            > "$WORK/defaultevents-old-verify.out" 2>&1; then
        fail "new verify accepts old package without default events"
    fi
    grep -q "carrier default events" \
        "$WORK/defaultevents-old-verify.out" \
        || fail "old-package verify failure does not name default events"
    pass "old binary: onBackPressed pruned, new verifier rejects (old-fail shape)"
fi

# --- 31. runtime-slim: peephole/ICF/TLS/log/leaf refs ----------
# Template .text (64,756 B) carried 401 B .+4 and 327 identity
# MOVs (183 X form + 144 W form; the W form is the UXTW
# zero-extension and must stay), 11 TLS names leaked into
# .dynsym under export restriction, log-wrapper call sites kept
# their format strings in release packages, and leaf glue leaked
# the String argument/result local refs it created per call.
# Independent decode from ELF section headers + symtab/dynsym +
# relocation tables (AArch64 encodings, ELF spec), on a link-so
# fixture (identical hidden functions + two thread-locals) and
# on the section-26 stdlib probe package. Old-fail: a
# pre-runtime-slim binary keeps the dead instructions, the TLS
# dynsym entries, distinct duplicate bodies and the log strings.
cat > "$WORK/slim.ast" <<'EOF'
tls let tls_a: i64 = 7;
tls let tls_b: i32 = 0;
fn dup_a(x: i32) : i32 { return x * 3 + 1; }
fn dup_b(x: i32) : i32 { return x * 3 + 1; }
fn ANativeActivity_onCreate(a: ptr, b: ptr, c: i64) : void {
    tls_b = dup_a(2) + dup_b(3);
    tls_a = tls_a + i64(tls_b);
}
EOF
"$ASTER" build-obj --pic "$WORK/slim.ast" -o "$WORK/slim.o" >/dev/null
"$ASTER" link-so --gc-sections \
    --export-only ANativeActivity_onCreate "$WORK/slim.o" \
    -o "$WORK/slim.so" > "$WORK/slim.out" 2>&1 \
    || { cat "$WORK/slim.out"; fail "slim link-so"; }
cat > "$WORK/slimprobe.py" <<'PYEOF'
import re, struct, sys, zipfile
path = sys.argv[1]
if path.endswith(".apk"):
    z = zipfile.ZipFile(path)
    d = z.read([n for n in z.namelist() if n.endswith(".so")][0])
else:
    d = open(path, "rb").read()
shoff = struct.unpack_from("<Q", d, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3a)
secs = []
for i in range(shnum):
    name, typ = struct.unpack_from("<II", d, shoff + i * shentsize)
    addr, off, size = struct.unpack_from(
        "<QQQ", d, shoff + i * shentsize + 16)
    link, entsize = struct.unpack_from(
        "<IQ", d, shoff + i * shentsize + 40)[0], \
        struct.unpack_from("<Q", d, shoff + i * shentsize + 56)[0]
    secs.append((name, addr, off, size, link, entsize))
if shstrndx:
    stroff = struct.unpack_from(
        "<Q", d, shoff + shstrndx * shentsize + 24)[0]
    def secname(n):
        return d[stroff + n:d.index(b"\0", stroff + n)].decode()
    byname = {secname(n): (a, o, s, l, e)
              for n, a, o, s, l, e in secs}
# PT_DYNAMIC tags either way: compact ships APS2 packed
# relocations (DT_ANDROID_RELA) beside the full section
# table, so relas() below keys on the tag, not on the
# section-table shape.
phoff = struct.unpack_from("<Q", d, 0x20)[0]
phentsize, phnum = struct.unpack_from("<HH", d, 0x36)
tags = {}
for i in range(phnum):
    p = struct.unpack_from("<IIQQQQQQ", d,
                           phoff + i * phentsize)
    if p[0] == 2:
        for off in range(p[2], p[2] + p[5], 16):
            tag, val = struct.unpack_from("<qQ", d, off)
            if tag == 0:
                break
            tags[tag] = val
if not shstrndx:
    # Minimal two-entry table (device-rejected shape, kept
    # readable for old packages): derive the same facts
    # from PT_DYNAMIC + the .text entry (index 1).
    secs.append((0, tags[5], tags[5], tags[10], 0, 0))
    byname = {".text": secs[1][1:],
              ".dynsym": (tags[6], tags[6],
                          tags[5] - tags[6],
                          len(secs) - 1, tags.get(11, 24)),
              ".dynstr": (tags[5], tags[5], tags[10], 0, 0)}
def syms(sec):
    if sec not in byname:
        return []
    _a, off, size, link, entsize = byname[sec]
    strtab = secs[link]
    out = []
    for i in range(size // entsize):
        nm, info, _o, shndx, val, sz = struct.unpack_from(
            "<IBBHQQ", d, off + i * entsize)
        e = d.index(b"\0", strtab[2] + nm)
        out.append((d[strtab[2] + nm:e].decode(), info, shndx, val, sz))
    return out
dyn = syms(".dynsym")
tab = syms(".symtab")
print("dynsym_tls", sum(1 for _n, i, _s, _v, _z in dyn
                        if (i & 0xf) == 6))
def relas(sec):
    if 0x60000011 in tags:
        # APS2 packed stream (format description decode).
        if sec != ".rela.dyn" or 0x60000011 not in tags:
            return []
        off, size = tags[0x60000011], tags[0x60000012]
        assert d[off:off + 4] == b"APS2"
        pos = [off + 4]
        def sleb():
            result = shift = 0
            while True:
                byte = d[pos[0]]
                pos[0] += 1
                result |= (byte & 0x7f) << shift
                shift += 7
                if not byte & 0x80:
                    if byte & 0x40:
                        result -= 1 << shift
                    return result
        count = sleb()
        cur_off = sleb() % 2**64
        cur_add = 0
        out = []
        while len(out) < count:
            group, flags = sleb(), sleb()
            g_off = sleb() if flags & 2 else 0
            g_info = sleb() if flags & 1 else 0
            g_add = sleb() if flags & 4 else 0
            for _ in range(group):
                cur_off = (cur_off + (g_off if flags & 2
                                      else sleb())) % 2**64
                info = g_info if flags & 1 else sleb()
                if flags & 8:
                    cur_add += g_add if flags & 4 else sleb()
                out.append((cur_off, info % 2**64,
                            cur_add if flags & 8 else 0))
        assert pos[0] == off + size
        return out
    if sec not in byname:
        return []
    _a, off, size, _l, _e = byname[sec]
    return [struct.unpack_from("<QQq", d, off + i * 24)
            for i in range(size // 24)]
desc = [(info >> 32, add) for _o, info, add in
        relas(".rela.dyn") + relas(".rela.plt")
        if (info & 0xffffffff) == 1031]
print("tlsdesc", len(desc))
print("tlsdesc_sym0", sum(1 for s, _a in desc if s == 0))
print("tlsdesc_addends", ",".join(str(a) for _s, a in sorted(desc)))
addr, off, size = byname[".text"][:3]
words = struct.unpack_from("<%dI" % (size // 4), d, off)
print("text_size", size)
print("b_next", sum(1 for w in words if w == 0x14000001))
print("orr_x_id", sum(1 for w in words
                      if (w & 0xffe0ffe0) == 0xaa0003e0
                      and ((w >> 16) & 31) == (w & 31)))
named = {n: (v, sz) for n, _i, _s, v, sz in tab if n}
for fn in ("dup_a", "dup_b"):
    print(fn, named.get(fn, (-1, -1))[0], named.get(fn, (-1, -1))[1])
def bl_targets(lo, hi):
    out = []
    for i, w in enumerate(words):
        va = addr + i * 4
        if lo <= va < hi and (w >> 26) == 0x25:
            imm = w & 0x3ffffff
            if imm & (1 << 25):
                imm -= 1 << 26
            out.append(va + imm * 4)
    return out
def calls_to(fn, target_addr):
    if fn not in named:
        return -1
    if target_addr is None:
        return 0
    lo, sz = named[fn]
    return sum(1 for t in bl_targets(lo, lo + sz) if t == target_addr)
delete_addr = named.get("p7_delete_local", (None, 0))[0]
print("delete_local_present", 1 if delete_addr else 0)
leaf_calls = 0
for n, (v, sz) in named.items():
    if re.fullmatch(r"p7_leaf_\d+", n):
        leaf_calls += sum(1 for t in bl_targets(v, v + sz)
                          if t == delete_addr)
print("leaf_delete_calls", leaf_calls)
# memcpy PLT stub: rela.plt order is the stub order.
stub = None
if ".plt" in byname:
    for pos, (_o, info, _a) in enumerate(relas(".rela.plt")):
        si = info >> 32
        if si < len(dyn) and dyn[si][0] == "memcpy":
            stub = byname[".plt"][0] + 16 * pos
print("string_dup_memcpy", calls_to("p7_string_dup", stub))
probe_addr = named.get("td_rt_android_probe", (None, 0))[0]
print("activity_init_probe_calls",
      calls_to("td_activity_init", probe_addr))
for marker in (b"registered native ", b"register natives failed: "):
    print("marker", marker.decode().strip().replace(" ", "_"),
          1 if marker in d else 0)
PYEOF
python3 "$WORK/slimprobe.py" "$WORK/slim.so" > "$WORK/slim.probe"
cat "$WORK/slim.probe"
python3 - "$WORK/slim.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["dynsym_tls"][0]) == 0, facts
assert int(facts["tlsdesc"][0]) == 2, facts
assert int(facts["tlsdesc_sym0"][0]) == 2, facts
addends = [int(x) for x in facts["tlsdesc_addends"][0].split(",")]
assert len(set(addends)) == 2 and all(0 <= a < 64 for a in addends), facts
assert int(facts["b_next"][0]) == 0, facts
assert int(facts["orr_x_id"][0]) == 0, facts
assert facts["dup_a"][0] == facts["dup_b"][0], facts
assert int(facts["dup_a"][1]) > 0, facts
print("slim fixture facts ok")
PYEOF
pass "runtime-slim fixture: dup bodies folded, TLS hidden (sym0+addend), no dead instructions"
python3 "$WORK/slimprobe.py" "$WORK/perfrestprobe.apk" \
    > "$WORK/slim-perfrest.probe"
cat "$WORK/slim-perfrest.probe"
python3 - "$WORK/slim-perfrest.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["b_next"][0]) == 0, facts
assert int(facts["orr_x_id"][0]) == 0, facts
assert int(facts["dynsym_tls"][0]) == 0, facts
assert int(facts["tlsdesc"][0]) == int(facts["tlsdesc_sym0"][0]), facts
assert int(facts["tlsdesc"][0]) > 0, facts
markers = [l.split() for l in open(sys.argv[1])
           if l.startswith("marker ")]
assert markers and all(int(v) == 0 for _m, _n, v in markers), markers
print("slim perfrest facts ok")
PYEOF
pass "runtime-slim probe package: peephole clean, TLS hidden, log-wrapper strings stripped"
# Inspect probe: a String-returning @code method pulls
# p7_string_dup; the 内容 assignment pulls a String-parameter
# leaf glue. (The perfrest probe alone prunes p7_string_dup.)
cat > "$WORK/slimprobe.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	@组件配置({内容="探针", 宽度=-1, 高度=-2}, 父布局=根布局)
	变量 结果框 : 文本框
	方法 数到文本(值 : 长整数) : 文本
		code return String.valueOf(#值);
	结束 方法
	事件 启动窗口:创建完毕()
		结果框.内容 = 数到文本(42)
	结束 事件
结束 类
PROBE_EOF
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --no-strip --runtime-dir "$REPO/src/runtime" \
    --package com.example.slimprobe --label slimprobe \
    --so-name slimprobe $STDLIB79 \
    "$WORK/slimprobe.t" -o "$WORK/perfrestprobe-slim.apk" \
    > "$WORK/perfrestprobe-slim.out" 2>&1 \
    || { cat "$WORK/perfrestprobe-slim.out"; \
         fail "slimprobe slim inspect build"; }
python3 "$WORK/slimprobe.py" "$WORK/perfrestprobe-slim.apk" \
    > "$WORK/slim-inspect.probe"
cat "$WORK/slim-inspect.probe"
python3 - "$WORK/slim-inspect.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["delete_local_present"][0]) == 1, facts
assert int(facts["leaf_delete_calls"][0]) >= 1, facts
assert int(facts["string_dup_memcpy"][0]) >= 1, facts
assert int(facts["activity_init_probe_calls"][0]) == 0, facts
print("slim inspect facts ok")
PYEOF
pass "runtime-slim inspect: leaf glue DeleteLocalRefs, string_dup memcpy, no eager libandroid probe"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_RUNTIMESLIM" -eq 1 ]; then
    "$ASTER_OLD" build-obj --pic "$WORK/slim.ast" \
        -o "$WORK/slim-old.o" >/dev/null
    "$ASTER_OLD" link-so --gc-sections \
        --export-only ANativeActivity_onCreate "$WORK/slim-old.o" \
        -o "$WORK/slim-old.so" > "$WORK/slim-old.out" 2>&1 \
        || { cat "$WORK/slim-old.out"; fail "old slim link-so"; }
    python3 "$WORK/slimprobe.py" "$WORK/slim-old.so" \
        > "$WORK/slim-old.probe"
    cat "$WORK/slim-old.probe"
    python3 - "$WORK/slim-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["dynsym_tls"][0]) == 2, facts
assert int(facts["tlsdesc_sym0"][0]) == 0, facts
assert facts["dup_a"][0] != facts["dup_b"][0], facts
print("old slim fixture facts ok")
PYEOF
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/perfrestprobe-slim-old.apk" \
        > "$WORK/perfrestprobe-slim-old.out" 2>&1 \
        || { cat "$WORK/perfrestprobe-slim-old.out"; \
             fail "old perfrestprobe slim build"; }
    python3 "$WORK/slimprobe.py" \
        "$WORK/perfrestprobe-slim-old.apk" \
        > "$WORK/slim-perfrest-old.probe"
    cat "$WORK/slim-perfrest-old.probe"
    python3 - "$WORK/slim-perfrest-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["b_next"][0]) > 0, facts
assert int(facts["orr_x_id"][0]) > 0, facts
assert int(facts["dynsym_tls"][0]) > 0, facts
markers = [l.split() for l in open(sys.argv[1])
           if l.startswith("marker ")]
assert markers and all(int(v) == 1 for _m, _n, v in markers), markers
print("old slim perfrest facts ok")
PYEOF
    pass "old binary: dead instructions + TLS dynsym + distinct dups + log strings shipped (old-fail shape)"
fi

# --- 32. ondemand-pack: module on-demand + data packing -------
# Runtime module on-demand: the release log strip now completes
# over the JNI-cache per-slot success line (formatter arguments
# call the cache-item accessors) and the HAL-init failure log
# helper, so td_log_buf_str / p4_hal_fail_log and their strings
# unroot whole from release packages (--debug-log keeps them,
# --no-ondemand-pack restores the previous strip set). Data
# packing: .dynstr/.shstrtab suffix sharing (a name that is the
# tail of an already-pooled name reuses its offset) and a
# deflate optimal-parse + block-split second pass for entries
# up to 256 KiB, emitted only when strictly smaller. Signing
# (v1+v2+v3) and carrier default events are untouched and
# asserted below. Independent facts from ZIP + ELF section
# headers/dynsym name offsets (ELF spec), not emitter tables.
# Old-fail: a pre-ondemand binary ships both log strings, no
# suffix-shared dynstr names and a larger package.
cat > "$WORK/ondprobe.py" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
print("v1_entries", sum(1 for n in names
                        if n in ("META-INF/MANIFEST.MF",
                                 "META-INF/CERT.SF",
                                 "META-INF/CERT.RSA",
                                 "META-INF/CERT.EC")))
d = z.read([n for n in names if n.endswith(".so")][0])
print("so_size", len(d))
print("cache_slot_str", 1 if b"jni cache slot" in d else 0)
print("hal_fail_str", 1 if b"TD-HAL INIT FAIL" in d else 0)
shoff = struct.unpack_from("<Q", d, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3a)
secs = []
for i in range(shnum):
    nm, _t = struct.unpack_from("<II", d, shoff + i * shentsize)
    _a, off, size = struct.unpack_from(
        "<QQQ", d, shoff + i * shentsize + 16)
    link = struct.unpack_from("<I", d, shoff + i * shentsize + 40)[0]
    entsize = struct.unpack_from("<Q", d, shoff + i * shentsize + 56)[0]
    secs.append((nm, off, size, link, entsize))
if shstrndx:
    stroff = secs[shstrndx][1]
    def secname(n):
        return d[stroff + n:d.index(b"\0", stroff + n)].decode()
    byname = {secname(nm): (off, size, link, entsize)
              for nm, off, size, link, entsize in secs}
else:
    # Compact two-entry table (size-next): PT_DYNAMIC facts.
    phoff = struct.unpack_from("<Q", d, 0x20)[0]
    phentsize, phnum = struct.unpack_from("<HH", d, 0x36)
    tags = {}
    for i in range(phnum):
        p = struct.unpack_from("<IIQQQQQQ", d,
                               phoff + i * phentsize)
        if p[0] == 2:
            for off in range(p[2], p[2] + p[5], 16):
                tag, val = struct.unpack_from("<qQ", d, off)
                if tag == 0:
                    break
                tags[tag] = val
    secs.append((0, tags[5], tags[10], 0, 0))
    byname = {".dynsym": (tags[6], tags[5] - tags[6],
                          len(secs) - 1, tags.get(11, 24)),
              ".dynstr": (tags[5], tags[10], 0, 0),
              ".shstrtab": (0, 0, 0, 0)}
off, size, link, entsize = byname[".dynsym"]
strtab_off = secs[link][1]
entries = []
for i in range(size // entsize):
    nm = struct.unpack_from("<I", d, off + i * entsize)[0]
    e = d.index(b"\0", strtab_off + nm)
    entries.append((nm, d[strtab_off + nm:e].decode()))
shared = 0
for o1, n1 in entries:
    for o2, n2 in entries:
        if len(n2) > len(n1) and n2.endswith(n1) and n1 and \
                o1 == o2 + (len(n2) - len(n1)):
            shared += 1
print("dynstr_suffix_shared", shared)
sym_names = set()
if ".symtab" in byname:
    soff, ssize, slink, sentsize = byname[".symtab"]
    sstr = secs[slink][1]
    for i in range(ssize // sentsize):
        nm = struct.unpack_from("<I", d, soff + i * sentsize)[0]
        e = d.index(b"\0", sstr + nm)
        sym_names.add(d[sstr + nm:e].decode())
print("sym_td_log_buf_str", 1 if "td_log_buf_str" in sym_names else 0)
print("sym_p4_hal_fail_log", 1 if "p4_hal_fail_log" in sym_names else 0)
print("dynstr_size", byname[".dynstr"][1])
print("shstrtab_size", byname[".shstrtab"][1])
PYEOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/ondemand-$carrier.apk" \
        > "$WORK/ondemand-$carrier.out" 2>&1 \
        || { cat "$WORK/ondemand-$carrier.out"; \
             fail "ondemand $carrier build"; }
    grep -q "ondemand-pack" "$WORK/ondemand-$carrier.out" \
        || fail "ondemand $carrier log line missing"
    "$ASTER" verify-t-apk "$WORK/ondemand-$carrier.apk" \
        > "$WORK/ondemand-$carrier.verify" 2>&1 \
        || { cat "$WORK/ondemand-$carrier.verify"; \
             fail "ondemand $carrier verify"; }
    grep -q "carrier default events" \
        "$WORK/ondemand-$carrier.verify" \
        || fail "ondemand $carrier default events check missing"
    python3 "$WORK/ondprobe.py" "$WORK/ondemand-$carrier.apk" \
        > "$WORK/ondemand-$carrier.probe"
    cat "$WORK/ondemand-$carrier.probe"
    python3 - "$WORK/ondemand-$carrier.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["v1_entries"][0]) == 3, facts
assert int(facts["hal_fail_str"][0]) == 0, facts
assert int(facts["dynstr_suffix_shared"][0]) >= 1, facts
print("ondemand facts ok")
PYEOF
    pass "ondemand-pack $carrier: log module stripped, dynstr suffix-shared, v1 entries + default events kept, verify PASS"
done
# Opt-out restores the previous strip set (strings return).
"$ASTER" build-t-apk --carrier activity --no-ondemand-pack \
    --placeholder-externals --runtime-dir "$REPO/src/runtime" \
    --package com.example.perfrestprobe --label perfrestprobe \
    --so-name perfrestprobe $STDLIB79 \
    "$WORK/perfrestprobe.t" \
    -o "$WORK/ondemand-optout.apk" \
    > "$WORK/ondemand-optout.out" 2>&1 \
    || { cat "$WORK/ondemand-optout.out"; \
         fail "ondemand opt-out build"; }
python3 "$WORK/ondprobe.py" "$WORK/ondemand-optout.apk" \
    > "$WORK/ondemand-optout.probe"
cat "$WORK/ondemand-optout.probe"
python3 - "$WORK/ondemand-optout.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["hal_fail_str"][0]) == 1, facts
print("ondemand opt-out facts ok")
PYEOF
pass "ondemand-pack opt-out: previous log strip set restored"
# Inspect shape (--export-all --no-strip): the log-module
# functions themselves are gone from the new package's symtab
# and present under the opt-out. (The "jni cache slot" literal
# is not a usable fact: its formatter assign was already clean
# and stripped pre-ondemand; the kept assigns referenced no
# literal, only the cache-item accessors.)
for shape in new optout; do
    if [ "$shape" = new ]; then ONDFLAG=""; else ONDFLAG="--no-ondemand-pack"; fi
    "$ASTER" build-t-apk --carrier activity $ONDFLAG \
        --export-all --no-strip \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/ondemand-inspect-$shape.apk" \
        > "$WORK/ondemand-inspect-$shape.out" 2>&1 \
        || { cat "$WORK/ondemand-inspect-$shape.out"; \
             fail "ondemand inspect $shape build"; }
    python3 "$WORK/ondprobe.py" "$WORK/ondemand-inspect-$shape.apk" \
        > "$WORK/ondemand-inspect-$shape.probe"
    cat "$WORK/ondemand-inspect-$shape.probe"
done
python3 - "$WORK/ondemand-inspect-new.probe" \
    "$WORK/ondemand-inspect-optout.probe" <<'PYEOF'
import sys
def facts(path):
    out = {}
    for line in open(path):
        p = line.split()
        out[p[0]] = p[1:]
    return out
new, opt = facts(sys.argv[1]), facts(sys.argv[2])
assert int(new["sym_td_log_buf_str"][0]) == 0, new
assert int(new["sym_p4_hal_fail_log"][0]) == 0, new
assert int(opt["sym_td_log_buf_str"][0]) == 1, opt
assert int(opt["sym_p4_hal_fail_log"][0]) == 1, opt
print("ondemand inspect facts ok")
PYEOF
pass "ondemand-pack inspect: td_log_buf_str + p4_hal_fail_log unrooted, opt-out keeps both"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_ONDEMAND" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/ondemand-old.apk" \
        > "$WORK/ondemand-old.out" 2>&1 \
        || { cat "$WORK/ondemand-old.out"; \
             fail "old ondemand build"; }
    if grep -q "ondemand-pack" "$WORK/ondemand-old.out"; then
        fail "old binary unexpectedly logs ondemand-pack"
    fi
    python3 "$WORK/ondprobe.py" "$WORK/ondemand-old.apk" \
        > "$WORK/ondemand-old.probe"
    cat "$WORK/ondemand-old.probe"
    python3 - "$WORK/ondemand-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["hal_fail_str"][0]) == 1, facts
assert int(facts["dynstr_suffix_shared"][0]) == 0, facts
print("old ondemand facts ok")
PYEOF
    "$ASTER_OLD" build-t-apk --carrier activity \
        --export-all --no-strip \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/ondemand-inspect-old.apk" \
        > "$WORK/ondemand-inspect-old.out" 2>&1 \
        || { cat "$WORK/ondemand-inspect-old.out"; \
             fail "old ondemand inspect build"; }
    python3 "$WORK/ondprobe.py" "$WORK/ondemand-inspect-old.apk" \
        > "$WORK/ondemand-inspect-old.probe"
    cat "$WORK/ondemand-inspect-old.probe"
    python3 - "$WORK/ondemand-inspect-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["sym_td_log_buf_str"][0]) == 1, facts
assert int(facts["sym_p4_hal_fail_log"][0]) == 1, facts
print("old ondemand inspect facts ok")
PYEOF
    NEW_SIZE=$(stat -c%s "$WORK/ondemand-activity.apk")
    OLD_SIZE=$(stat -c%s "$WORK/ondemand-old.apk")
    echo "ondemand sizes: new=$NEW_SIZE old=$OLD_SIZE"
    [ "$NEW_SIZE" -lt "$OLD_SIZE" ] \
        || fail "ondemand package not smaller than old"
    pass "old binary: log strings shipped, no dynstr suffix sharing, larger package (old-fail shape)"
fi

# --- 33. size2: peephole + immediate forms + minimal hash ----
# Template package 27,701 -> 27,200 B (activity), 36,772 ->
# 36,117 (native), bench 44,365 -> 43,578, all full-sign with
# verify PASS and carrier default events kept. Per item on the
# activity template: spill/reload peephole -199, dest-reg
# address + cmp immediate -29, minimal GNU hash -57, zero
# store -115, add/sub immediate -101. Independent facts from
# ELF section headers + instruction words (AArch64 encodings)
# and the GNU hash header (ELF spec): adjacent spill/reload
# pairs and mov-#0/cmp pairs collapse, the compact GNU hash is
# one bucket / one bloom word. This round also fixed the
# deflate codeLengths overflow redistribution (overfull code,
# Kraft > 1, on skewed frequencies; package-merge now): the
# section-32 inspect opt-out build (234 KB .so) refused to
# package with a deflate round-trip mismatch before the fix
# and is the standing regression. Old-fail: a pre-size2 binary
# ships hundreds of spill/reload pairs, a full-size hash and a
# larger package.
cat > "$WORK/size2probe.py" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
print("v1_entries", sum(1 for n in names
                        if n in ("META-INF/MANIFEST.MF",
                                 "META-INF/CERT.SF",
                                 "META-INF/CERT.RSA",
                                 "META-INF/CERT.EC")))
d = z.read([n for n in names if n.endswith(".so")][0])
print("so_size", len(d))
shoff = struct.unpack_from("<Q", d, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x3a)
secs = []
for i in range(shnum):
    nm, _t = struct.unpack_from("<II", d, shoff + i * shentsize)
    _a, off, size = struct.unpack_from(
        "<QQQ", d, shoff + i * shentsize + 16)
    secs.append((nm, off, size))
if shstrndx:
    stroff = secs[shstrndx][1]
    def secname(n):
        return d[stroff + n:d.index(b"\0", stroff + n)].decode()
    byname = {secname(nm): (off, size) for nm, off, size in secs}
else:
    # Compact two-entry table (size-next): .text is entry 1,
    # .gnu.hash comes from DT_GNU_HASH (size from its header:
    # 16 + 8*bloom + 4*nbuckets + 4*chain entries).
    phoff = struct.unpack_from("<Q", d, 0x20)[0]
    phentsize, phnum = struct.unpack_from("<HH", d, 0x36)
    tags = {}
    for i in range(phnum):
        p = struct.unpack_from("<IIQQQQQQ", d,
                               phoff + i * phentsize)
        if p[0] == 2:
            for off in range(p[2], p[2] + p[5], 16):
                tag, val = struct.unpack_from("<qQ", d, off)
                if tag == 0:
                    break
                tags[tag] = val
    gnu = tags[0x6ffffef5]
    nbuckets, symoffset, bloom = struct.unpack_from(
        "<III", d, gnu)
    buckets = gnu + 16 + 8 * bloom
    chain = buckets + 4 * nbuckets
    maxsym = symoffset
    for i in range(nbuckets):
        start = struct.unpack_from("<I", d, buckets + 4 * i)[0]
        if not start:
            continue
        j = start
        while not struct.unpack_from(
                "<I", d, chain + 4 * (j - symoffset))[0] & 1:
            j += 1
        maxsym = max(maxsym, j + 1)
    gnu_size = 16 + 8 * bloom + 4 * nbuckets + \
        4 * (maxsym - symoffset)
    byname = {".text": (secs[1][1], secs[1][2]),
              ".gnu.hash": (gnu, gnu_size)}
off, size = byname[".text"]
words = struct.unpack_from("<%dI" % (size // 4), d, off)
print("text_size", size)
def ldst_sp(w):
    if ((w >> 27) & 7) != 7 or ((w >> 24) & 3) != 1:
        return None
    if ((w >> 5) & 31) != 31:
        return None
    opc = (w >> 22) & 3
    return opc if opc in (0, 1) else None
pairs = 0
for a, b in zip(words, words[1:]):
    oa, ob = ldst_sp(a), ldst_sp(b)
    if oa is not None and ob is not None and oa != ob and \
            (a & ~0x00c00000) == (b & ~0x00c00000):
        pairs += 1
print("spill_reload_pairs", pairs)
print("mov_cmp_zero", sum(1 for a, b in zip(words, words[1:])
                          if a == 0xd2800001 and b == 0xeb01001f))
print("mov_xd_x16", sum(1 for w in words
                        if (w & 0xffe0ffe0) == 0xaa0003e0
                        and ((w >> 16) & 31) == 16))
goff, gsize = byname[".gnu.hash"]
nbuckets, _symoff, bloom = struct.unpack_from("<III", d, goff)
print("gnu_hash_size", gsize)
print("gnu_buckets", nbuckets)
print("gnu_bloom", bloom)
PYEOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/size2-$carrier.apk" \
        > "$WORK/size2-$carrier.out" 2>&1 \
        || { cat "$WORK/size2-$carrier.out"; \
             fail "size2 $carrier build"; }
    "$ASTER" verify-t-apk "$WORK/size2-$carrier.apk" \
        > "$WORK/size2-$carrier.verify" 2>&1 \
        || { cat "$WORK/size2-$carrier.verify"; \
             fail "size2 $carrier verify"; }
    grep -q "carrier default events" \
        "$WORK/size2-$carrier.verify" \
        || fail "size2 $carrier default events check missing"
    python3 "$WORK/size2probe.py" "$WORK/size2-$carrier.apk" \
        > "$WORK/size2-$carrier.probe"
    cat "$WORK/size2-$carrier.probe"
    python3 - "$WORK/size2-$carrier.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["v1_entries"][0]) == 3, facts
assert int(facts["spill_reload_pairs"][0]) <= 64, facts
assert int(facts["gnu_buckets"][0]) == 1, facts
assert int(facts["gnu_bloom"][0]) == 1, facts
print("size2 facts ok")
PYEOF
    pass "size2 $carrier: spill/reload collapsed, minimal GNU hash, v1 + default events kept, verify PASS"
done
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_SIZE2" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/size2-old.apk" \
        > "$WORK/size2-old.out" 2>&1 \
        || { cat "$WORK/size2-old.out"; fail "old size2 build"; }
    python3 "$WORK/size2probe.py" "$WORK/size2-old.apk" \
        > "$WORK/size2-old.probe"
    cat "$WORK/size2-old.probe"
    python3 - "$WORK/size2-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert int(facts["spill_reload_pairs"][0]) > 200, facts
assert int(facts["gnu_buckets"][0]) > 1, facts
assert int(facts["gnu_bloom"][0]) > 1, facts
print("old size2 facts ok")
PYEOF
    NEW_SIZE=$(stat -c%s "$WORK/size2-activity.apk")
    OLD_SIZE=$(stat -c%s "$WORK/size2-old.apk")
    echo "size2 sizes: new=$NEW_SIZE old=$OLD_SIZE"
    [ "$NEW_SIZE" -lt "$OLD_SIZE" ] \
        || fail "size2 package not smaller than old"
    pass "old binary: spill/reload pairs + full GNU hash + larger package (old-fail shape)"
fi

# --- 34. EC P-256 signing (2026-12-16) -----------------------
# User decision: generated signing keys are EC P-256, still
# v1+v2+v3 full triple sign (signing itself is not cut). Each
# scheme carries its own certificate + signature copy, so the
# smaller EC certificate (~360 B vs ~840 B) and DER signature
# (~71 B vs 256 B) shrink the package by roughly 1.8 KB.
# Format facts derived independently from apksigner output
# (2026-12-16): v1 PKCS#7 lives in META-INF/CERT.EC with
# SignerInfo algorithm id-ecPublicKey; v2/v3 digest+signature
# algorithm ID is 0x0201 (ECDSA/SHA-256) with a DER signature.
# RSA keys (existing debug keys, release keys, explicit
# --key-bits 2048/3072/4096) must keep working -- section 25
# builds with the ambient key and signing-checks covers both.
# Old-fail: a pre-EC binary generates an RSA key in a fresh key
# directory (CERT.RSA, algorithm 0x0103, larger package).
cat > "$WORK/ecprobe.py" <<'PYEOF'
import struct, sys, zipfile
path = sys.argv[1]
data = open(path, 'rb').read()
z = zipfile.ZipFile(path)
names = z.namelist()
print("cert_ec", 1 if "META-INF/CERT.EC" in names else 0)
print("cert_rsa", 1 if "META-INF/CERT.RSA" in names else 0)
eocd = data.rfind(b'PK\x05\x06')
cd = struct.unpack('<I', data[eocd+16:eocd+20])[0]
size = struct.unpack('<Q', data[cd-24:cd-16])[0]
start = cd - (size + 8)
off = start + 8
algs = []
cert_len = 0
def lp(d, p):
    n = struct.unpack_from('<I', d, p)[0]
    return d[p+4:p+4+n], p+4+n
while off < cd - 24:
    pairlen = struct.unpack('<Q', data[off:off+8])[0]
    pid = struct.unpack('<I', data[off+8:off+12])[0]
    val = data[off+12:off+8+pairlen]
    if pid in (0x7109871a, 0xf05368c0):
        signers, _ = lp(val, 0)
        signer, _ = lp(signers, 0)
        sd, q = lp(signer, 0)
        if pid == 0xf05368c0:
            q += 8
        sigs, q = lp(signer, q)
        digs, r = lp(sd, 0)
        certs, r = lp(sd, r)
        cert, _ = lp(certs, 0)
        cert_len = len(cert)
        for blob in (digs, sigs):
            p = 0
            while p < len(blob):
                el, p = lp(blob, p)
                algs.append(struct.unpack_from('<I', el, 0)[0])
    off += pairlen + 8
print("algs", ",".join(hex(a) for a in sorted(set(algs))))
print("cert_len", cert_len)
PYEOF
mkdir -p "$WORK/eckeys"
ASTER_KEY_DIR="$WORK/eckeys" "$ASTER" build-t-apk --carrier activity \
    --placeholder-externals --runtime-dir "$REPO/src/runtime" \
    --package com.example.perfrestprobe --label perfrestprobe \
    --so-name perfrestprobe $STDLIB79 \
    "$WORK/perfrestprobe.t" \
    -o "$WORK/ec-activity.apk" \
    > "$WORK/ec-activity.out" 2>&1 \
    || { cat "$WORK/ec-activity.out"; fail "ec activity build"; }
"$ASTER" verify-t-apk "$WORK/ec-activity.apk" \
    > "$WORK/ec-activity.verify" 2>&1 \
    || { cat "$WORK/ec-activity.verify"; fail "ec activity verify-t-apk"; }
"$ASTER" verify-apk "$WORK/ec-activity.apk" \
    > "$WORK/ec-activity.verifyapk" 2>&1 \
    || { cat "$WORK/ec-activity.verifyapk"; fail "ec activity verify-apk"; }
grep -q "CERT.EC" "$WORK/ec-activity.verifyapk" \
    || fail "verify-apk does not name CERT.EC"
grep -q "ECDSA P-256" "$WORK/ec-activity.verifyapk" \
    || fail "verify-apk does not report ECDSA P-256"
python3 "$WORK/ecprobe.py" "$WORK/ec-activity.apk" > "$WORK/ec-activity.probe"
cat "$WORK/ec-activity.probe"
python3 - "$WORK/ec-activity.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert facts["cert_ec"] == ["1"], facts
assert facts["cert_rsa"] == ["0"], facts
assert facts["algs"] == ["0x201"], facts
assert int(facts["cert_len"][0]) < 500, facts
print("ec facts ok")
PYEOF
pass "ec signing: CERT.EC + v2/v3 alg 0x0201 + small certificate, verify PASS"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_EC" -eq 1 ]; then
    mkdir -p "$WORK/rsakeys"
    ASTER_KEY_DIR="$WORK/rsakeys" "$ASTER_OLD" build-t-apk \
        --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/ec-old.apk" \
        > "$WORK/ec-old.out" 2>&1 \
        || { cat "$WORK/ec-old.out"; fail "old ec build"; }
    python3 "$WORK/ecprobe.py" "$WORK/ec-old.apk" > "$WORK/ec-old.probe"
    cat "$WORK/ec-old.probe"
    python3 - "$WORK/ec-old.probe" <<'PYEOF'
import sys
facts = {}
for line in open(sys.argv[1]):
    p = line.split()
    facts[p[0]] = p[1:]
assert facts["cert_ec"] == ["0"], facts
assert facts["cert_rsa"] == ["1"], facts
assert facts["algs"] == ["0x103"], facts
assert int(facts["cert_len"][0]) > 700, facts
print("old ec facts ok")
PYEOF
    pass "old binary: RSA CERT.RSA + alg 0x0103 + large certificate (old-fail shape)"
fi

# --- 35. volume3: cert/needed/entry/short-names/CBZ/dex-share ---
# Structural size pack (2026-12-16), signatures and default
# events untouched: (a) fresh-key certificate drops the O RDN
# and halves the serial, MANIFEST.MF/CERT.SF drop Created-By;
# (b) DT_NEEDED is derived from the undefined symbols (no dead
# liblog) and the verifier now reads undefined imports past
# the GNU-hash-covered defined globals and checks the needed
# set is exactly their provider set; (c) the activity carrier
# no longer exports the dead ANativeActivity_onCreate stub
# (native carrier keeps it, lib_name is the contract marker);
# (d) carrier native methods are n0..ni, peer classes live
# under /p/ (Runnable /p/R with fields a..d), the manifest
# main activity is the relative ".TieDirectActivity";
# (e) zero compares fuse into CBZ/CBNZ; (f) identical DEX
# code_items share one offset. Independent probe below reads
# the APK bytes (ZIP/ELF/DEX formats), not emitter tables.
# Old-fail: a pre-volume3 binary ships every old shape.
cat > "$WORK/volume3probe.py" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
so = z.read([n for n in names if n.endswith(".so")][0])
dex = z.read("classes.dex")
man = z.read("AndroidManifest.xml")
certname = [n for n in names if n.startswith("META-INF/CERT.")
            and not n.endswith(".SF")][0]
cert = z.read(certname)
mf = z.read("META-INF/MANIFEST.MF")
sf = z.read([n for n in names if n.endswith(".SF")][0])
print("cert_o_rdn", 1 if b"Aster Bootstrap" in cert else 0)
print("cert_cn", 1 if b"Aster Dev Signing Key" in cert else 0)
print("created_by", 1 if b"Created-By" in mf + sf else 0)
# DT_NEEDED entries via PT_DYNAMIC (ELF spec); the liblog.so
# string also sits in .rodata for dlopen, so substring search
# would lie.
phoff, = struct.unpack_from("<Q", so, 0x20)
phentsize, phnum = struct.unpack_from("<HH", so, 0x36)
loads = []
dyn = None
for i in range(phnum):
    pt, _f, po, pv, _pp, pf, _pm, _pa = struct.unpack_from(
        "<IIQQQQQQ", so, phoff + i * phentsize)
    if pt == 1:
        loads.append((pv, po, pf))
    if pt == 2:
        dyn = (po, pf)
def v2o(va):
    for pv, po, pf in loads:
        if pv <= va < pv + pf:
            return po + (va - pv)
    return None
needed_offs = []
strtab = None
for off in range(dyn[0], dyn[0] + dyn[1], 16):
    tag, val = struct.unpack_from("<qQ", so, off)
    if tag == 0:
        break
    if tag == 1:
        needed_offs.append(val)
    if tag == 5:
        strtab = v2o(val)
needed = []
for o in needed_offs:
    e = so.index(b"\0", strtab + o)
    needed.append(so[strtab + o:e].decode())
print("needed", ",".join(sorted(needed)))
print("liblog_needed", 1 if "liblog.so" in needed else 0)
print("dead_entry", 1 if b"ANativeActivity_onCreate" in so else 0)
print("long_native", 1 if b"nativeOnStart" in so + dex else 0)
# nr bootstrap: the only TieDirectActivity_n* export name left
# in the .so is nr; n1 rides the RegisterNatives blob as a
# bare name, so its long export form must be absent.
print("short_native", 1 if b"TieDirectActivity_nr" in so else 0)
print("n1_export", 1 if b"TieDirectActivity_n1" in so else 0)
print("peer_long", 1 if b"peer/P" in dex else 0)
print("peer_short", 1 if b"/p/P" in dex else 0)
print("runnable_long", 1 if b"P7Runnable" in dex else 0)
print("runnable_short", 1 if b"/p/R" in dex else 0)
print("activity_relative",
      1 if b".TieDirectActivity" in man and
      b"perfrestprobe.TieDirectActivity" not in man else 0)
# CBZ/CBNZ count in .text (top byte 0x34/0x35/0xB4/0xB5).
shoff, = struct.unpack_from("<Q", so, 0x28)
shnum, shstr = struct.unpack_from("<HH", so, 0x3c)
secs = [struct.unpack_from("<IIQQQQIIQQ", so, shoff + i * 64)
        for i in range(shnum)]
cbz = 0
if shstr:
    st = secs[shstr]
    text_secs = [s for s in secs
                 if so[st[4] + s[0]:
                       so.index(b"\0", st[4] + s[0])] == b".text"]
else:
    text_secs = secs[1:2]  # compact two-entry table: .text
for s in text_secs:
    for off in range(s[4], s[4] + s[5], 4):
        w, = struct.unpack_from("<I", so, off)
        if (w >> 24) in (0x34, 0x35, 0xB4, 0xB5):
            cbz += 1
print("cbz", cbz)
# DEX code_item offsets from class_data: duplicates = sharing.
def uleb(d, p):
    r = 0; sh = 0
    while True:
        b = d[p]; p += 1; r |= (b & 0x7f) << sh; sh += 7
        if not b & 0x80:
            return r, p
cdefs, = struct.unpack_from("<I", dex, 0x60)
cdefs_off, = struct.unpack_from("<I", dex, 0x64)
offs = []
for i in range(cdefs):
    cdata, = struct.unpack_from("<I", dex, cdefs_off + i * 32 + 24)
    if not cdata:
        continue
    p = cdata
    sf_, p = uleb(dex, p); inf, p = uleb(dex, p)
    dm, p = uleb(dex, p); vm, p = uleb(dex, p)
    for _ in range(sf_ + inf):
        _, p = uleb(dex, p); _, p = uleb(dex, p)
    for _ in range(dm + vm):
        _, p = uleb(dex, p); _, p = uleb(dex, p); co, p = uleb(dex, p)
        if co:
            offs.append(co)
print("code_dup", len(offs) - len(set(offs)))
print("apk_size", len(open(sys.argv[1], "rb").read()))
PYEOF
python3 "$WORK/volume3probe.py" "$WORK/ec-activity.apk" \
    > "$WORK/volume3.probe"
cat "$WORK/volume3.probe"
python3 - "$WORK/volume3.probe" <<'PYEOF'
import sys
f = {}
for line in open(sys.argv[1]):
    p = line.split()
    if p[0] != "needed":
        f[p[0]] = int(p[1])
assert f["cert_o_rdn"] == 0 and f["cert_cn"] == 1, f
assert f["created_by"] == 0, f
assert f["liblog_needed"] == 0, f
assert f["dead_entry"] == 0, f
assert f["long_native"] == 0 and f["short_native"] == 1, f
assert f["n1_export"] == 0, f
assert f["peer_long"] == 0 and f["peer_short"] == 1, f
assert f["runnable_long"] == 0, f
assert f["activity_relative"] == 1, f
assert f["cbz"] > 50, f
assert f["code_dup"] >= 1, f
print("volume3 facts ok")
PYEOF
grep -q "PASS .* DT_NEEDED exact" "$WORK/ec-activity.verify" \
    || fail "volume3 verify lacks DT_NEEDED exact PASS"
grep -q "PASS .* gc entry roots" "$WORK/ec-activity.verify" \
    || fail "volume3 verify lacks gc entry roots PASS"
# Native carrier keeps the platform entry stub.
python3 - "$WORK/probe-native.apk" "$WORK/probe-activity.apk" <<'PYEOF'
import sys, zipfile
def so(path):
    z = zipfile.ZipFile(path)
    return z.read([n for n in z.namelist() if n.endswith(".so")][0])
assert b"ANativeActivity_onCreate" in so(sys.argv[1])
assert b"ANativeActivity_onCreate" not in so(sys.argv[2])
print("entry stub carrier split ok")
PYEOF
pass "volume3: slim cert, exact DT_NEEDED, dead entry pruned, short names, CBZ, shared code_items"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_VOLUME3" -eq 1 ]; then
    mkdir -p "$WORK/volume3keys"
    ASTER_KEY_DIR="$WORK/volume3keys" "$ASTER_OLD" build-t-apk \
        --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.perfrestprobe --label perfrestprobe \
        --so-name perfrestprobe $STDLIB79 \
        "$WORK/perfrestprobe.t" \
        -o "$WORK/volume3-old.apk" \
        > "$WORK/volume3-old.out" 2>&1 \
        || { cat "$WORK/volume3-old.out"; fail "old volume3 build"; }
    python3 "$WORK/volume3probe.py" "$WORK/volume3-old.apk" \
        > "$WORK/volume3-old.probe"
    cat "$WORK/volume3-old.probe"
    python3 - "$WORK/volume3-old.probe" "$WORK/volume3.probe" <<'PYEOF'
import sys
def facts(path):
    f = {}
    for line in open(path):
        p = line.split()
        if p[0] != "needed":
            f[p[0]] = int(p[1])
    return f
old, new = facts(sys.argv[1]), facts(sys.argv[2])
assert old["cert_o_rdn"] == 1 and old["created_by"] == 1, old
assert old["liblog_needed"] == 1, old
assert old["dead_entry"] == 1, old
assert old["long_native"] == 1 and old["short_native"] == 0, old
assert old["peer_long"] == 1, old
assert old["activity_relative"] == 0, old
assert old["cbz"] < new["cbz"] // 10, (old, new)
assert old["code_dup"] == 0, old
assert new["apk_size"] < old["apk_size"], (new, old)
print("old volume3 facts ok, size", old["apk_size"],
      "->", new["apk_size"])
PYEOF
    # The new verifier must FAIL the old package by name
    # (dead liblog + dead entry stub), not just differ.
    if "$ASTER" verify-t-apk "$WORK/volume3-old.apk" \
            > "$WORK/volume3-old.verify" 2>&1; then
        fail "new verifier passed old volume3 package"
    fi
    grep -q "FAIL .* DT_NEEDED exact" "$WORK/volume3-old.verify" \
        || fail "old package not failed by DT_NEEDED exact"
    grep -q "dead entry stub" "$WORK/volume3-old.verify" \
        || fail "old package not failed by dead entry stub check"
    pass "old binary: fat cert, dead liblog/entry, long names, no CBZ/share (old-fail shape)"
fi


# --- 36. default window events round 2 --------------------------
# The section-30 audit left named gaps: 菜单被创建（菜单）/
# 菜单项被选中（菜单项）/获得返回数据（启动信息）/申请权限完毕
# （文本[]/整数[]） had no Java-object conversion (build note,
# handler pruned), 窗口 onInit was never called, and the
# method-override spelling （子类 方法 返回键被按下） did not
# dispatch (only the event-block form did). Round 2 wires
# all of them: an object hook converts Menu/MenuItem/Intent
# proxy pointers (global ref + known-ref note, the forwarding
# shape) and String[]/int[] to .t heap arrays; the runtime
# dispatches 获得返回数据/申请权限完毕 before its registry
# lookup (RegisterNatives binds it directly, and the window
# event fires for unregistered codes too); the carrier gains
# onInit/nj and calls onInit between super and n0, with the
# entry handler dispatched between 即将创建 and 创建完毕;
# method overrides (incl. 方法 创建完毕 entry and @code
# onInit) dispatch beside the event form. The verifier's
# carrier default events surface grows to 16 (onInit) and
# gc entry roots gain nj, so an old package fails by name.
# Device is the real gate (menu/back/permission behaviour);
# this section guards the shipped handler surface: every
# probe handler's unique string must survive in the .so
# (pruned in the old shape, measured), with no conversion
# note in the build log.
# Probe Toasts are long-duration （长时显示=真） on purpose: the
# device gate polls uiautomator dumps on the virtual display and
# each dump takes seconds, so two back-to-back short Toasts
# (2 s each, queued inside onCreate) can both expire between
# dump snapshots -- the 2026-12-17 five-three round saw no
# startup Toast while host fake-JNI dispatch (below) proved
# both handlers reach the Toast leaf. Long Toasts queue for
# ~7 s total, wider than the dump cadence. Semantics under
# test (dispatch + text) are unchanged.
cat > "$WORK/default2probe.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[创建完毕探针]], 真)
	结束 事件
	方法 onInit()
		弹出提示([[onInit方法探针]], 真)
	结束 方法
	方法 返回键被按下()
		弹出提示([[方法返回探针]], 真)
	结束 方法
	事件 启动窗口:菜单被创建(菜单 : 菜单)
		菜单.添加菜单项([[探针菜单项]])
		弹出提示([[菜单创建探针]], 真)
	结束 事件
	事件 启动窗口:菜单项被选中(菜单项 : 菜单项)
		弹出提示([[菜单选中探针]], 真)
	结束 事件
	事件 启动窗口:获得返回数据(请求码 : 整数,结果码 : 整数,数据 : 启动信息)
		弹出提示([[返回数据探针]], 真)
	结束 事件
	事件 启动窗口:申请权限完毕(请求码 : 整数,权限集 : 文本[],允许结果 : 整数[])
		如果 权限集.长度 > 0 则
			弹出提示(权限集[0])
		结束 如果
		如果 允许结果.长度 > 0 则
			弹出提示([[权限完毕探针]], 真)
		结束 如果
	结束 事件
结束 类
PROBE_EOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier $carrier \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe --label default2probe \
        --so-name default2probe $STDLIB79 \
        "$WORK/default2probe.t" \
        -o "$WORK/default2probe-$carrier.apk" \
        > "$WORK/default2probe-$carrier.out" 2>&1 \
        || { cat "$WORK/default2probe-$carrier.out"; \
             fail "default2probe $carrier build"; }
    if grep -q "no carrier conversion yet" \
            "$WORK/default2probe-$carrier.out"; then
        fail "default2probe $carrier still notes unwired window event"
    fi
    "$ASTER" verify-t-apk "$WORK/default2probe-$carrier.apk" \
        > "$WORK/default2probe-$carrier.verify" 2>&1 \
        || { cat "$WORK/default2probe-$carrier.verify"; \
             fail "default2probe $carrier verify"; }
    grep -q "16 default-event override" \
        "$WORK/default2probe-$carrier.verify" \
        || fail "default2probe $carrier verify lacks 16 default events"
    mkdir -p "$WORK/default2probe-$carrier-unzip"
    unzip -o -q "$WORK/default2probe-$carrier.apk" \
        -d "$WORK/default2probe-$carrier-unzip" \
        || fail "default2probe $carrier unzip"
    for marker in 创建完毕探针 onInit方法探针 方法返回探针 \
                  菜单创建探针 菜单选中探针 返回数据探针 \
                  权限完毕探针 探针菜单项; do
        grep -aq "$marker" \
            "$WORK/default2probe-$carrier-unzip/lib/arm64-v8a/libdefault2probe.so" \
            || fail "default2probe $carrier .so lacks $marker (handler pruned)"
    done
    grep -aq "onInit" \
        "$WORK/default2probe-$carrier-unzip/classes.dex" \
        || fail "default2probe $carrier DEX lacks onInit"
done
pass "default events 2: object/method/onInit handlers shipped both carriers, verify 16/16"
# Method-form entry + @code onInit spelling.
cat > "$WORK/default2probe2.t" <<'PROBE_EOF'
类 启动窗口 : 窗口
	@code
	public void onInit() {
		android.widget.Toast.makeText(this, "onInitCodeProbe", android.widget.Toast.LENGTH_LONG).show();
	}
	@end
	方法 创建完毕()
		弹出提示([[方法创建探针]], 真)
	结束 方法
	方法 菜单被创建(菜单 : 菜单)
		弹出提示([[方法菜单探针]], 真)
	结束 方法
结束 类
PROBE_EOF
"$ASTER" build-t-apk --carrier activity \
    --placeholder-externals --runtime-dir "$REPO/src/runtime" \
    --package com.example.default2probe2 --label default2probe2 \
    --so-name default2probe2 $STDLIB79 \
    "$WORK/default2probe2.t" -o "$WORK/default2probe2.apk" \
    > "$WORK/default2probe2.out" 2>&1 \
    || { cat "$WORK/default2probe2.out"; \
         fail "default2probe2 build"; }
"$ASTER" verify-t-apk "$WORK/default2probe2.apk" >/dev/null 2>&1 \
    || fail "default2probe2 verify"
mkdir -p "$WORK/default2probe2-unzip"
unzip -o -q "$WORK/default2probe2.apk" \
    -d "$WORK/default2probe2-unzip" || fail "default2probe2 unzip"
grep -aq "方法创建探针" \
    "$WORK/default2probe2-unzip/lib/arm64-v8a/libdefault2probe2.so" \
    || fail "default2probe2 .so lacks method 创建完毕 handler"
grep -aq "方法菜单探针" \
    "$WORK/default2probe2-unzip/lib/arm64-v8a/libdefault2probe2.so" \
    || fail "default2probe2 .so lacks method 菜单被创建 handler"
grep -aq "onInitCodeProbe" "$WORK/default2probe2-unzip/classes.dex" \
    || fail "default2probe2 DEX lacks @code onInit body"
pass "default events 2: method 创建完毕 entry + @code onInit + method menu shipped"
# Host dispatch regression (2026-12-17 device round: startup
# Toasts not captured on the virtual display). String presence
# in the .so does not prove dispatch; run the shipped .so
# under qemu with a fake JNIEnv in carrier onCreate order
# (JNI_OnLoad -> [ANativeActivity_onCreate] -> nj -> n0 ->
# nh/ni/nf/n6) and assert the Toast leaf is reached with the
# probe text, long duration and the carrier as receiver. The
# methodform shape additionally asserts attachBaseContext on
# the detached window peer before its @code onInit Toast and
# the carrier (not the peer) as the 弹出提示 receiver: the
# pre-fix shape seeded ContextWrapper.mBase through
# GetFieldID(peerClass, "mBase"), which cannot resolve on
# device (package-private field in android.content, not
# inherited by an app-package peer, non-SDK besides), packed
# the unattached peer as the Context and Toast.makeText
# NPEd in getResources(), cleared by the leaf glue --
# dispatch fired, nothing showed (2026-12-18 device round:
# menu item + back handling worked, every Toast absent).
# The fake JNIEnv therefore models ART faithfully where it
# matters: GetFieldID mBase/context/view on the window peer
# fails with a pending exception, getBaseContext answers
# the attached base (null until attachBaseContext), a
# second attach throws, IsInstanceOf knows Context/Activity
# only for the carrier and the window peer. The previous
# harness answered every lookup with success and reported
# the broken seed working. Old-fail: an ASTER_OLD
# methodform build logs no ATTACH and packs the peer as the
# Toast receiver (below).
DE2_HARNESS_OK=0
if command -v qemu-aarch64 >/dev/null 2>&1 && \
   command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 && \
   [ -e /usr/aarch64-linux-gnu/lib/libc.so.6 ]; then
    DE2_HARNESS_OK=1
fi
if [ "$DE2_HARNESS_OK" -eq 1 ]; then
cat > "$WORK/de2-harness.c" <<'DE2_C_EOF'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
static void *env_table[512];
static void *vm_table[64];
static void *env_ptr = env_table;
static void *vm_ptr = vm_table;
struct Obj { const char *kind; char name[256];
             struct Obj *base; };
static int exc_pending;
static struct Obj *mkobj(const char *kind, const char *name) {
    struct Obj *o = calloc(1, sizeof *o);
    o->kind = kind;
    if (name) snprintf(o->name, sizeof o->name, "%s", name);
    return o;
}
static void *stub(void) { return NULL; }
static void *find_class(void *e, const char *n) {
    (void)e; return mkobj("class", n);
}
static void *get_object_class(void *e, void *o) {
    (void)e;
    return mkobj("class", o ? ((struct Obj *)o)->name
                            : "objclass");
}
static int is_instance(void *e, void *o, void *c) {
    (void)e;
    struct Obj *obj = o, *cls = c;
    if (!obj || !cls) return 0;
    if (strstr(cls->name, "android/content/Context") ||
        strstr(cls->name, "android/app/Activity")) {
        if (strcmp(obj->kind, "activity") == 0) return 1;
        /* Window peer half extends Activity. */
        return strcmp(obj->kind, "newobj") == 0 &&
               strstr(obj->name, "/p/P") != NULL;
    }
    if (strstr(cls->name, "java/lang/String"))
        return strcmp(obj->kind, "string") == 0;
    return 1;
}
static void *new_global(void *e, void *o) { (void)e; return o; }
static void del_ref(void *e, void *o) { (void)e; (void)o; }
static int exc_check(void *e) { (void)e; return exc_pending; }
static void exc_clear(void *e) { (void)e; exc_pending = 0; }
static void *exc_occurred(void *e) {
    (void)e; return exc_pending ? (void *)1 : NULL;
}
static void *get_method(void *e, void *c, const char *n,
                        const char *s) {
    (void)e; (void)s;
    /* getBaseContext/attachBaseContext exist only on
       ContextWrapper subclasses (carrier + window peer). */
    if (strcmp(n, "getBaseContext") == 0 ||
        strcmp(n, "attachBaseContext") == 0) {
        const char *cls = c ? ((struct Obj *)c)->name : "";
        if (!strstr(cls, "/p/P") &&
            !strstr(cls, "TieDirectActivity")) {
            exc_pending = 1;
            return NULL;
        }
    }
    return mkobj("method", n);
}
static void *get_field(void *e, void *c, const char *n,
                       const char *s) {
    (void)e; (void)s;
    const char *cls = c ? ((struct Obj *)c)->name : "";
    /* ART: ContextWrapper.mBase is package-private in
       android.content and not inherited by an app-package
       peer class (non-SDK besides); the window peer also
       declares no context/view field. Lookup fails with a
       pending NoSuchFieldError, exactly as on device. */
    if (strcmp(n, "mBase") == 0 ||
        (strstr(cls, "/p/P") &&
         (strcmp(n, "context") == 0 ||
          strcmp(n, "view") == 0))) {
        fprintf(stderr, "GETFIELD-FAIL %s %s\n", cls, n);
        exc_pending = 1;
        return NULL;
    }
    return mkobj("field", n);
}
static void *call_obj_a(void *e, void *o, void *m, void *a) {
    (void)e; (void)a;
    struct Obj *obj = o;
    if (strcmp(((struct Obj *)m)->name,
               "getBaseContext") == 0) {
        fprintf(stderr, "GETBASE recv=%s base=%s\n",
                obj ? obj->kind : "NULL",
                obj && obj->base ? obj->base->kind : "NULL");
        return obj ? obj->base : NULL;
    }
    return mkobj("retobj", ((struct Obj *)m)->name);
}
static void call_void_a(void *e, void *o, void *m, void *a) {
    (void)e;
    struct Obj *obj = o;
    if (strcmp(((struct Obj *)m)->name,
               "attachBaseContext") == 0) {
        struct Obj *base = a ? ((struct Obj **)a)[0] : NULL;
        if (obj && obj->base) {
            fprintf(stderr, "ATTACH-FAIL recv=%s already=%s\n",
                    obj->kind, obj->base->kind);
            exc_pending = 1;
            return;
        }
        if (obj) obj->base = base;
        fprintf(stderr, "ATTACH recv=%s base=%s\n",
                obj ? obj->kind : "NULL",
                base ? base->kind : "NULL");
        return;
    }
    fprintf(stderr, "CALLVOID %s\n", ((struct Obj *)m)->name);
}
static int call_int_a(void *e, void *o, void *m, void *a) {
    (void)e; (void)o; (void)m; (void)a; return 0;
}
static void call_static_void_a(void *e, void *c, void *m,
                               void *args) {
    (void)e; (void)c;
    long *a = args;
    struct Obj *recv = (struct Obj *)a[0];
    struct Obj *text = (struct Obj *)a[1];
    fprintf(stderr, "TOAST recv=%s text=%s dur=%ld\n",
            recv ? recv->kind : "NULL",
            text ? text->name : "NULL", a[2]);
    (void)m;
}
static void *new_string(void *e, const char *s) {
    (void)e; return mkobj("string", s);
}
static void *new_object_a(void *e, void *c, void *m, void *a) {
    (void)e; (void)m; (void)a;
    return mkobj("newobj", ((struct Obj *)c)->name);
}
/* ART simulation for the nr bootstrap: capture every
 * RegisterNatives table; carrier handlers are then resolved
 * from the captured entries by name, exactly as ART binds
 * them after onCreate calls nr. */
struct NativeEntry { const char *name; const char *sig; void *fn; };
static struct NativeEntry native_entries[128];
static int native_entry_count;
static int register_natives(void *e, void *c, void *m, int n) {
    (void)e; (void)c;
    struct NativeEntry *entries = m;
    for (int i = 0; i < n && native_entry_count < 128; i++) {
        native_entries[native_entry_count++] = entries[i];
        fprintf(stderr, "REGISTERED %s %s\n",
                entries[i].name, entries[i].sig);
    }
    return 0;
}
static void *lookup_native(const char *name) {
    for (int i = 0; i < native_entry_count; i++)
        if (strcmp(native_entries[i].name, name) == 0)
            return native_entries[i].fn;
    return NULL;
}
static int get_vm(void *e, void **out) {
    (void)e; *out = &vm_ptr; return 0;
}
static long get_long_field(void *e, void *o, void *f) {
    (void)e; (void)o; (void)f; return 0;
}
static void set_long_field(void *e, void *o, void *f, long v) {
    (void)e; (void)o; (void)f; (void)v;
}
static void *get_obj_field(void *e, void *o, void *f) {
    (void)e; (void)o; (void)f; return NULL;
}
static void set_obj_field(void *e, void *o, void *f, void *v) {
    (void)e; (void)o; (void)v;
    fprintf(stderr, "SETFIELD %s\n", ((struct Obj *)f)->name);
}
static int get_static_int_field(void *e, void *c, void *f) {
    (void)e; (void)c;
    return strcmp(((struct Obj *)f)->name, "SDK_INT") == 0
        ? 36 : 0;
}
static int is_same(void *e, void *a, void *b) {
    (void)e; return a == b;
}
static int monitor(void *e, void *o) {
    (void)e; (void)o; return 0;
}
static int attach(void *vm, void **out, void *a) {
    (void)vm; (void)a; *out = &env_ptr; return 0;
}
static int get_env(void *vm, void **out, int v) {
    (void)vm; (void)v; *out = &env_ptr; return 0;
}
#define SET(off, fn) env_table[(off) / 8] = (void *)(fn)
int main(int argc, char **argv) {
    for (int i = 0; i < 512; i++) env_table[i] = (void *)stub;
    SET(48, find_class);
    SET(120, exc_occurred);
    SET(128, exc_clear);
    SET(136, exc_clear);
    SET(168, new_global);
    SET(176, del_ref);
    SET(184, del_ref);
    SET(192, is_same);
    SET(224, new_object_a);
    SET(240, new_object_a);
    SET(248, get_object_class);
    SET(256, is_instance);
    SET(264, get_method);
    SET(272, call_obj_a);
    SET(288, call_obj_a);
    SET(408, call_int_a);
    SET(504, call_void_a);
    SET(752, get_field);
    SET(760, get_obj_field);
    SET(800, call_int_a);
    SET(808, get_long_field);
    SET(832, set_obj_field);
    SET(880, set_long_field);
    SET(904, get_method);
    SET(912, call_obj_a);
    SET(928, call_obj_a);
    SET(1144, call_static_void_a);
    SET(1152, get_field);
    SET(1200, get_static_int_field);
    SET(1336, new_string);
    SET(1368, call_int_a);
    SET(1384, call_obj_a);
    SET(1720, register_natives);
    SET(1736, monitor);
    SET(1744, monitor);
    SET(1752, get_vm);
    SET(1824, exc_check);
    vm_table[4] = (void *)attach;
    vm_table[5] = (void *)attach;
    vm_table[6] = (void *)get_env;
    const char *path = argv[1];
    const char *pkg = argv[2];
    int native = argc > 3 && strcmp(argv[3], "native") == 0;
    void *h = dlopen(path, RTLD_NOW);
    if (!h) {
        fprintf(stderr, "dlopen fail: %s\n", dlerror());
        return 1;
    }
    typedef int (*onload_fn)(void *, void *);
    onload_fn onload = (onload_fn)dlsym(h, "JNI_OnLoad");
    if (onload) onload(&vm_ptr, NULL);
    void *clazz = mkobj("class", "TieDirectActivity");
    void *activity = mkobj("activity", "TieDirectActivity");
    if (native) {
        typedef void (*ana_fn)(void *, void *, long);
        ana_fn ana = (ana_fn)dlsym(h, "ANativeActivity_onCreate");
        static void *ana_struct[16];
        static void *callbacks[16];
        ana_struct[0] = callbacks;
        ana_struct[1] = &vm_ptr;
        ana_struct[2] = &env_ptr;
        ana_struct[3] = activity;
        if (ana) ana(ana_struct, NULL, 0);
    }
    char sym[256];
    /* onCreate order: loadLibrary -> nr -> super -> onInit
     * (nj) -> n0. nr is the only Java_ lookup; the rest
     * resolve from its RegisterNatives table. */
    snprintf(sym, sizeof sym, "Java_%s_TieDirectActivity_nr", pkg);
    typedef void (*nr_fn)(void *, void *);
    nr_fn nr = (nr_fn)dlsym(h, sym);
    if (!nr) {
        fprintf(stderr, "NR MISSING %s\n", sym);
        return 1;
    }
    nr(&env_ptr, clazz);
    typedef void (*nj_fn)(void *, void *, long);
    nj_fn nj = (nj_fn)lookup_native("nj");
    if (nj) nj(&env_ptr, clazz, 0);
    typedef void (*n0_fn)(void *, void *, void *);
    n0_fn n0 = (n0_fn)lookup_native("n0");
    if (n0) n0(&env_ptr, clazz, activity);
    typedef int (*nh_fn)(void *, void *, long, void *);
    typedef int (*nf_fn)(void *, void *, long);
    typedef void (*n6_fn)(void *, void *, long, int, int, void *);
    void *menu = mkobj("menu", "Menu");
    void *item = mkobj("menuitem", "MenuItem");
    void *intent = mkobj("intent", "Intent");
    nh_fn nh = (nh_fn)lookup_native("nh");
    if (nh) nh(&env_ptr, clazz, 0, menu);
    nh_fn ni = (nh_fn)lookup_native("ni");
    if (ni) ni(&env_ptr, clazz, 0, item);
    nf_fn nf = (nf_fn)lookup_native("nf");
    if (nf) fprintf(stderr, "BACK ret=%d\n", nf(&env_ptr, clazz, 0));
    n6_fn n6 = (n6_fn)lookup_native("n6");
    if (n6) n6(&env_ptr, clazz, 0, 3, -1, intent);
    return 0;
}
DE2_C_EOF
    aarch64-linux-gnu-gcc -O1 -o "$WORK/de2-harness" \
        "$WORK/de2-harness.c" -ldl \
        || fail "default2probe dispatch harness build"
    mkdir -p "$WORK/de2-libs"
    ln -sf /usr/aarch64-linux-gnu/lib/libc.so.6 \
        "$WORK/de2-libs/libc.so"
    ln -sf /usr/aarch64-linux-gnu/lib/libdl.so.2 \
        "$WORK/de2-libs/libdl.so"
    # The probe .so DT_NEEDEDs bionic liblog.so (td_log /
    # p4_log retained); stub the one symbol for dlopen.
    printf 'int __android_log_print(int p,const char*t,'\
'const char*f,...){(void)p;(void)t;(void)f;return 0;}\n' \
        > "$WORK/de2-liblog.c"
    aarch64-linux-gnu-gcc -shared -fPIC \
        -o "$WORK/de2-libs/liblog.so" "$WORK/de2-liblog.c" \
        || fail "default2probe liblog stub build"
    de2_run() {
        LD_LIBRARY_PATH="$WORK/de2-libs" qemu-aarch64 \
            -L /usr/aarch64-linux-gnu "$WORK/de2-harness" "$@" \
            2>&1
    }
    # Size-next: the release .so ships APS2 packed relocations,
    # which only bionic applies; glibc's loader ignores
    # DT_ANDROID_RELA, so dlopening the release shape under
    # qemu segfaults on the first unfilled GOT slot (measured
    # 2026-12-18; the same build with plain tables dispatches
    # clean). Dispatch semantics are therefore exercised on
    # --no-strip copies (plain relocation/section tables, same
    # code); the release shape itself is gated by verify +
    # section 37 byte probes and the device.
    for carrier in activity native; do
        "$ASTER" build-t-apk --carrier $carrier --no-strip \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.default2probe \
            --label default2probe --so-name default2probe \
            $STDLIB79 "$WORK/default2probe.t" \
            -o "$WORK/default2probe-$carrier-dispatch.apk" \
            > "$WORK/default2probe-$carrier-dispatch.out" 2>&1 \
            || { cat "$WORK/default2probe-$carrier-dispatch.out"; \
                 fail "default2probe $carrier dispatch build"; }
        mkdir -p "$WORK/default2probe-$carrier-dispatch-unzip"
        unzip -o -q "$WORK/default2probe-$carrier-dispatch.apk" \
            -d "$WORK/default2probe-$carrier-dispatch-unzip" \
            || fail "default2probe $carrier dispatch unzip"
    done
    "$ASTER" build-t-apk --carrier activity --no-strip \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe2 \
        --label default2probe2 --so-name default2probe2 \
        $STDLIB79 "$WORK/default2probe2.t" \
        -o "$WORK/default2probe2-dispatch.apk" \
        > "$WORK/default2probe2-dispatch.out" 2>&1 \
        || { cat "$WORK/default2probe2-dispatch.out"; \
             fail "default2probe2 dispatch build"; }
    mkdir -p "$WORK/default2probe2-dispatch-unzip"
    unzip -o -q "$WORK/default2probe2-dispatch.apk" \
        -d "$WORK/default2probe2-dispatch-unzip" \
        || fail "default2probe2 dispatch unzip"
    for carrier in activity native; do
        de2_run "$WORK/default2probe-$carrier-dispatch-unzip/lib/arm64-v8a/libdefault2probe.so" \
            com_example_default2probe $carrier \
            > "$WORK/de2-$carrier.log" \
            || { cat "$WORK/de2-$carrier.log"; \
                 fail "default2probe $carrier dispatch run"; }
        grep -q "TOAST recv=activity text=onInit方法探针 dur=1" \
            "$WORK/de2-$carrier.log" \
            || { cat "$WORK/de2-$carrier.log"; \
                 fail "default2probe $carrier onInit Toast not dispatched to carrier"; }
        grep -q "TOAST recv=activity text=创建完毕探针 dur=1" \
            "$WORK/de2-$carrier.log" \
            || fail "default2probe $carrier 创建完毕 Toast not dispatched to carrier"
        oninit_line=$(grep -n "text=onInit方法探针" \
            "$WORK/de2-$carrier.log" | head -1 | cut -d: -f1)
        created_line=$(grep -n "text=创建完毕探针" \
            "$WORK/de2-$carrier.log" | head -1 | cut -d: -f1)
        [ "$oninit_line" -lt "$created_line" ] \
            || fail "default2probe $carrier onInit Toast not before 创建完毕"
        for marker in 菜单创建探针 菜单选中探针 方法返回探针 \
                      返回数据探针; do
            grep -q "TOAST recv=activity text=$marker dur=1" \
                "$WORK/de2-$carrier.log" \
                || fail "default2probe $carrier $marker Toast not dispatched"
        done
        grep -q "BACK ret=1" "$WORK/de2-$carrier.log" \
            || fail "default2probe $carrier back handler not handled"
        # nr registered the whole carrier surface before
        # dispatch: back, permission, uiResume included.
        for reg in "REGISTERED nf (J)Z" \
                   "REGISTERED n5 (JI[Ljava/lang/String;[I)V" \
                   "REGISTERED n9 ()V" \
                   "REGISTERED n0 (Landroid/app/Activity;)V"; do
            grep -qF "$reg" "$WORK/de2-$carrier.log" \
                || { cat "$WORK/de2-$carrier.log"; \
                     fail "default2probe $carrier nr did not register $reg"; }
        done
    done
    de2_run "$WORK/default2probe2-dispatch-unzip/lib/arm64-v8a/libdefault2probe2.so" \
        com_example_default2probe2 \
        > "$WORK/de2-methodform.log" \
        || { cat "$WORK/de2-methodform.log"; \
             fail "default2probe2 dispatch run"; }
    grep -q "ATTACH recv=newobj base=activity" \
        "$WORK/de2-methodform.log" \
        || { cat "$WORK/de2-methodform.log"; \
             fail "default2probe2 window peer not attached to carrier (detached Context)"; }
    if grep -q "SETFIELD mBase" "$WORK/de2-methodform.log"; then
        fail "default2probe2 still seeds mBase field directly"
    fi
    attach_line=$(grep -n "ATTACH recv=newobj" \
        "$WORK/de2-methodform.log" | head -1 | cut -d: -f1)
    oninit_call_line=$(grep -n "CALLVOID onInit" \
        "$WORK/de2-methodform.log" | head -1 | cut -d: -f1)
    method_line=$(grep -n "text=方法创建探针" \
        "$WORK/de2-methodform.log" | head -1 | cut -d: -f1)
    [ -n "$oninit_call_line" ] && \
        [ "$attach_line" -lt "$oninit_call_line" ] \
        || fail "default2probe2 @code onInit dispatched before attachBaseContext"
    [ -n "$method_line" ] && [ "$attach_line" -lt "$method_line" ] \
        || fail "default2probe2 方法创建探针 Toast missing or before attachBaseContext"
    grep -q "TOAST recv=activity text=方法创建探针 dur=1" \
        "$WORK/de2-methodform.log" \
        || fail "default2probe2 方法创建探针 Toast receiver not carrier"
    grep -q "TOAST recv=activity text=方法菜单探针 dur=1" \
        "$WORK/de2-methodform.log" \
        || fail "default2probe2 方法菜单探针 Toast receiver not carrier"
    [ "$(grep -c "CALLVOID onInit" \
        "$WORK/de2-methodform.log")" -eq 1 ] \
        || fail "default2probe2 @code onInit not dispatched exactly once"
    pass "default events 2: host fake-JNI dispatch Toast carrier both carriers + methodform peer attached"
else
    echo "SKIP: default events 2 host dispatch (qemu/cross-gcc unavailable)"
fi
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_ATTACHBASE" -eq 1 ] && \
   [ "$DE2_HARNESS_OK" -eq 1 ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --placeholder-externals --runtime-dir "$REPO/src/runtime" \
            --package com.example.default2probe2 \
            --label default2probe2 --so-name default2probe2 \
            $STDLIB79 "$WORK/default2probe2.t" \
            -o "$WORK/default2probe2-old.apk" \
            > "$WORK/default2probe2-old.out" 2>&1; then
        mkdir -p "$WORK/default2probe2-old-unzip"
        unzip -o -q "$WORK/default2probe2-old.apk" \
            -d "$WORK/default2probe2-old-unzip" \
            || fail "old default2probe2 unzip"
        de2_run "$WORK/default2probe2-old-unzip/lib/arm64-v8a/libdefault2probe2.so" \
            com_example_default2probe2 \
            > "$WORK/de2-methodform-old.log" || true
        if grep -q "ATTACH recv=newobj" \
                "$WORK/de2-methodform-old.log"; then
            fail "old default2probe2 unexpectedly attaches peer"
        fi
        grep -q "GETFIELD-FAIL .* mBase" \
            "$WORK/de2-methodform-old.log" \
            || { cat "$WORK/de2-methodform-old.log"; \
                 fail "old default2probe2 does not attempt mBase field seed"; }
        grep -q "TOAST recv=newobj text=方法创建探针" \
            "$WORK/de2-methodform-old.log" \
            || fail "old default2probe2 Toast receiver not detached peer"
        pass "old binary: mBase lookup fails, peer unattached, Toast receiver detached peer (old-fail)"
    else
        echo "SKIP: old binary cannot build methodform probe (pre-default-events2)"
    fi
fi
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_DEFAULTEVENTS2" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe --label default2probe \
        --so-name default2probe $STDLIB79 \
        "$WORK/default2probe.t" \
        -o "$WORK/default2probe-old.apk" \
        > "$WORK/default2probe-old.out" 2>&1 \
        || { cat "$WORK/default2probe-old.out"; \
             fail "old default2probe build"; }
    grep -q "菜单被创建 handler defined but its Java-object" \
        "$WORK/default2probe-old.out" \
        || fail "old default2probe build lacks unwired menu note"
    mkdir -p "$WORK/default2probe-old-unzip"
    unzip -o -q "$WORK/default2probe-old.apk" \
        -d "$WORK/default2probe-old-unzip" \
        || fail "old default2probe unzip"
    for marker in onInit方法探针 方法返回探针 菜单创建探针 \
                  菜单选中探针 返回数据探针 权限完毕探针; do
        if grep -aq "$marker" \
                "$WORK/default2probe-old-unzip/lib/arm64-v8a/libdefault2probe.so"; then
            fail "old default2probe .so unexpectedly keeps $marker"
        fi
    done
    if "$ASTER" verify-t-apk "$WORK/default2probe-old.apk" \
            > "$WORK/default2probe-old.verify" 2>&1; then
        fail "new verifier accepts old package without onInit/nj"
    fi
    grep -q "missing default-event override(s): onInit" \
        "$WORK/default2probe-old.verify" \
        || fail "old-package verify does not name onInit"
    grep -q "TieDirectActivity_nj" \
        "$WORK/default2probe-old.verify" \
        || fail "old-package verify does not name nj root"
    pass "old binary: object/method/onInit handlers pruned, new verifier rejects onInit/nj (old-fail shape)"
fi

# --- 37. size-next: APS2 packed relocations, full sections --
# Release shape (export restriction + strip) ships relocations
# APS2-packed (DT_ANDROID_RELA/RELASZ, bionic packed format,
# API 23+; JUMP_SLOTs included, no DT_RELA/DT_JMPREL family)
# and the full section table + .shstrtab (the two-entry table
# with e_shstrndx=0 was device-rejected by bionic, NX789J
# SDK 36, 2026-12-18, "has invalid e_shstrndx", both carriers,
# and reverted; the mutant leg below pins that shape as
# verifier-rejected); the compaction pass also drops redundant
# frame-slot reloads. The probe below decodes APS2 from the
# format description (grouped fields offset/info/addend,
# running offset/addend, absolute r_info, exact consumption),
# independent of emitter and verifier tables. Inspection
# shape (--export-all --no-strip) keeps plain tables and the
# full section table. Old-fail: a pre-size-next binary ships
# plain DT_RELA/DT_JMPREL + full sections, its package is
# larger, and the new verifier rejects it by name
# ("compact elf shape"). Device is the real gate for bionic
# accepting APS2 (the two-entry table already failed it).
cat > "$WORK/aps2probe.py" <<'PYEOF'
import struct, sys, zipfile
def load(path):
    z = zipfile.ZipFile(path)
    name = [n for n in z.namelist() if n.endswith(".so")][0]
    return z.read(name)
def dyntags(b):
    phoff, = struct.unpack_from("<Q", b, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", b, 0x36)
    tags = {}
    for i in range(phnum):
        p = struct.unpack_from("<IIQQQQQQ", b,
                               phoff + i * phentsize)
        if p[0] != 2:
            continue
        for off in range(p[2], p[2] + p[5], 16):
            tag, val = struct.unpack_from("<qQ", b, off)
            if tag == 0:
                break
            tags[tag] = val
    return tags
def decode_aps2(b, off, size):
    assert b[off:off + 4] == b"APS2", b[off:off + 4]
    pos = [off + 4]
    end = off + size
    def sleb():
        result = shift = 0
        while True:
            assert pos[0] < end, "truncated APS2"
            byte = b[pos[0]]
            pos[0] += 1
            result |= (byte & 0x7f) << shift
            shift += 7
            if not byte & 0x80:
                if byte & 0x40:
                    result -= 1 << shift
                return result
    count = sleb()
    cur_off = sleb() & (2**64 - 1)
    cur_add = 0
    rels = []
    while len(rels) < count:
        group = sleb()
        flags = sleb()
        assert group > 0 and flags & ~0xf == 0, (group, flags)
        assert not (flags & 4) or flags & 8, flags
        g_off = sleb() if flags & 2 else 0
        g_info = sleb() if flags & 1 else 0
        g_add = sleb() if flags & 4 else 0
        for _ in range(group):
            cur_off = (cur_off +
                       (g_off if flags & 2 else sleb())) % 2**64
            info = g_info if flags & 1 else sleb()
            if flags & 8:
                cur_add += g_add if flags & 4 else sleb()
            rels.append((cur_off, info & 0xffffffff,
                         info >> 32,
                         cur_add if flags & 8 else 0))
    assert pos[0] == end, (pos[0], end)
    return rels
mode, path = sys.argv[1], sys.argv[2]
b = load(path)
shoff, = struct.unpack_from("<Q", b, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x3a)
tags = dyntags(b)
if mode == "compact":
    assert shentsize == 64 and shoff != 0 and shoff % 8 == 0, \
        (shoff, shentsize)
    assert shnum > 2 and 0 < shstrndx < shnum, (shnum, shstrndx)
    assert shoff + shnum * shentsize <= len(b)
    # e_shstrndx names an SHT_STRTAB (ELF spec); bionic
    # rejects anything else at dlopen (2026-12-18).
    shstr_type, = struct.unpack_from(
        "<I", b, shoff + shstrndx * shentsize + 4)
    assert shstr_type == 3, shstr_type
    assert 0x60000011 in tags and 0x60000012 in tags, sorted(tags)
    assert 7 not in tags and 23 not in tags, sorted(tags)
    rels = decode_aps2(b, tags[0x60000011], tags[0x60000012])
    assert rels, "no packed relocations"
    types = {r[1] for r in rels}
    # JUMP_SLOT (1026) rides in the packed table; RELATIVE
    # (1027) covers the GOT/data slots.
    assert 1026 in types and 1027 in types, sorted(types)
    assert all(r[0] < len(b) + 2**24 for r in rels)
    print("aps2 compact ok", len(rels), "relocations,",
          tags[0x60000012], "packed bytes")
elif mode == "plain":
    assert shnum > 2, shnum
    assert 7 in tags, sorted(tags)
    assert 0x60000011 not in tags, sorted(tags)
    print("plain tables ok, shnum", shnum)
else:
    raise SystemExit("unknown mode " + mode)
PYEOF
for carrier in activity native; do
    python3 "$WORK/aps2probe.py" compact \
        "$WORK/default2probe-$carrier.apk" \
        || fail "size-next $carrier compact shape probe"
    grep -q "compact elf shape" \
        "$WORK/default2probe-$carrier.verify" \
        || fail "size-next $carrier verify lacks compact elf shape"
    grep -q "packed relocations" \
        "$WORK/default2probe-$carrier.verify" \
        || fail "size-next $carrier verify lacks packed relocations"
done
pass "size-next: APS2 packed relocations + full section table both carriers, verify named"
# Old-shape mutant: e_shstrndx=0 (the device-rejected
# two-entry-table marker) must fail verify by name.
python3 - "$WORK/default2probe-activity.apk" \
    "$WORK/default2probe-shstrndx0.apk" <<'PYEOF'
import struct, sys, zipfile
src, dst = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
for item in zin.infolist():
    data = zin.read(item.filename)
    if item.filename.endswith(".so"):
        data = bytearray(data)
        struct.pack_into("<H", data, 0x3e, 0)  # e_shstrndx = 0
        data = bytes(data)
    zout.writestr(item, data)
zout.close()
PYEOF
if "$ASTER" verify-t-apk "$WORK/default2probe-shstrndx0.apk" \
        > "$WORK/default2probe-shstrndx0.verify" 2>&1; then
    fail "verifier accepts e_shstrndx=0 mutant (device-rejected shape)"
fi
grep -q "invalid e_shstrndx" \
    "$WORK/default2probe-shstrndx0.verify" \
    || fail "e_shstrndx=0 mutant verify does not name invalid e_shstrndx"
pass "size-next: e_shstrndx=0 mutant rejected by name (old device-fail shape)"
"$ASTER" build-t-apk --carrier activity --export-all --no-strip \
    --placeholder-externals --runtime-dir "$REPO/src/runtime" \
    --package com.example.default2probe --label default2probe \
    --so-name default2probe $STDLIB79 \
    "$WORK/default2probe.t" \
    -o "$WORK/default2probe-inspect.apk" \
    > "$WORK/default2probe-inspect.out" 2>&1 \
    || { cat "$WORK/default2probe-inspect.out"; \
         fail "size-next inspection build"; }
"$ASTER" verify-t-apk "$WORK/default2probe-inspect.apk" \
    > "$WORK/default2probe-inspect.verify" 2>&1 \
    || { cat "$WORK/default2probe-inspect.verify"; \
         fail "size-next inspection verify"; }
python3 "$WORK/aps2probe.py" plain \
    "$WORK/default2probe-inspect.apk" \
    || fail "size-next inspection shape not plain"
pass "size-next: inspection shape keeps plain relocation/section tables, verify PASS"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_SIZENEXT" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe --label default2probe \
        --so-name default2probe $STDLIB79 \
        "$WORK/default2probe.t" \
        -o "$WORK/default2probe-sizenext-old.apk" \
        > "$WORK/default2probe-sizenext-old.out" 2>&1 \
        || { cat "$WORK/default2probe-sizenext-old.out"; \
             fail "old size-next probe build"; }
    python3 "$WORK/aps2probe.py" plain \
        "$WORK/default2probe-sizenext-old.apk" \
        || fail "old package unexpectedly compact"
    if "$ASTER" verify-t-apk \
            "$WORK/default2probe-sizenext-old.apk" \
            > "$WORK/default2probe-sizenext-old.verify" 2>&1; then
        fail "new verifier accepts old plain-table package"
    fi
    grep -q "compact elf shape: no DT_ANDROID_RELA" \
        "$WORK/default2probe-sizenext-old.verify" \
        || fail "old-package verify does not name compact elf shape"
    new_size=$(wc -c < "$WORK/default2probe-activity.apk")
    old_size=$(wc -c < "$WORK/default2probe-sizenext-old.apk")
    [ "$new_size" -lt "$old_size" ] \
        || fail "size-next package not smaller ($new_size >= $old_size)"
    pass "old binary: plain tables, larger package ($old_size -> $new_size), new verifier rejects compact elf shape (old-fail)"
fi

# --- 38. size squeeze: deflate/ELF sections/carrier tables --
# (2026-12-19) Three measured items, each probed from package
# bytes independent of emitter tables: (1) the .so entry's
# deflate stream beats zlib level 9 on the same bytes by a
# wide margin (deep-chain optimal parse + nearest-match DP
# candidate); (2) the compact section table is truthful --
# no .rela.plt/.got.plt headers, every SHT_RELA size is a
# whole number of entries, the APS2 section claims exactly
# DT_ANDROID_RELASZ (ELF spec + packed-relocation format);
# (3) carrier RegisterNatives name/signature pairs ride one
# NUL-separated blob in .rodata. Old-fail: a pre-squeeze
# binary's package fails the new verifier by name
# ("relocation sections truthful") and is larger. A peer
# register descriptor variant was measured and rejected
# (+96 B: repetitive wrapper code compresses better than
# descriptor data); it is not in the tree.
cat > "$WORK/squeezeprobe.py" <<'SQUEEZE_EOF'
import struct, sys, zipfile, zlib
path = sys.argv[1]
z = zipfile.ZipFile(path)
info = [i for i in z.infolist() if i.filename.endswith(".so")][0]
b = z.read(info.filename)
z9 = len(zlib.compress(b, 9)) - 6
assert info.compress_size < z9 - 200, (info.compress_size, z9)
blob = b"n5\x00(JI[Ljava/lang/String;[I)V\x00n6\x00"
assert blob in b, "carrier RegisterNatives blob missing"
shoff, = struct.unpack_from("<Q", b, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x3a)
secs = [struct.unpack_from("<IIQQQQIIQQ", b, shoff + i * shentsize)
        for i in range(shnum)]
shstr = secs[shstrndx]
def sname(s):
    o = shstr[4] + s[0]
    return b[o:b.index(b"\0", o)].decode()
names = [sname(s) for s in secs]
assert ".rela.plt" not in names, names
assert ".got.plt" not in names, names
assert ".got" in names and ".rela.dyn" in names, names
phoff, = struct.unpack_from("<Q", b, 0x20)
phentsize, phnum = struct.unpack_from("<HH", b, 0x36)
tags = {}
for i in range(phnum):
    p = struct.unpack_from("<IIQQQQQQ", b, phoff + i * phentsize)
    if p[0] != 2:
        continue
    for off in range(p[2], p[2] + p[5], 16):
        tag, val = struct.unpack_from("<qQ", b, off)
        if tag == 0:
            break
        tags[tag] = val
for s, nm in zip(secs, names):
    if s[1] != 4:
        continue
    assert s[9] == 0 or s[5] % s[9] == 0, (nm, s[5], s[9])
    if s[3] == tags.get(0x60000011):
        assert s[5] == tags[0x60000012], (nm, s[5], tags[0x60000012])
print("squeeze ok deflate", info.compress_size, "zlib9", z9,
      "sections", shnum)
SQUEEZE_EOF
for carrier in activity native; do
    python3 "$WORK/squeezeprobe.py" \
        "$WORK/default2probe-$carrier.apk" \
        || fail "size-squeeze $carrier probe"
    grep -q "relocation sections truthful" \
        "$WORK/default2probe-$carrier.verify" \
        || fail "size-squeeze $carrier verify lacks relocation sections truthful"
done
pass "size-squeeze: deflate margin + truthful sections + carrier blob both carriers, verify named"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_SQUEEZE" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe --label default2probe \
        --so-name default2probe $STDLIB79 \
        "$WORK/default2probe.t" \
        -o "$WORK/default2probe-squeeze-old.apk" \
        > "$WORK/default2probe-squeeze-old.out" 2>&1 \
        || { cat "$WORK/default2probe-squeeze-old.out"; \
             fail "old size-squeeze probe build"; }
    if "$ASTER" verify-t-apk \
            "$WORK/default2probe-squeeze-old.apk" \
            > "$WORK/default2probe-squeeze-old.verify" 2>&1; then
        fail "new verifier accepts old untruthful-section package"
    fi
    grep -q "relocation sections truthful" \
        "$WORK/default2probe-squeeze-old.verify" \
        || fail "old-package verify does not name relocation sections truthful"
    new_size=$(wc -c < "$WORK/default2probe-activity.apk")
    old_size=$(wc -c < "$WORK/default2probe-squeeze-old.apk")
    [ "$new_size" -lt "$old_size" ] \
        || fail "size-squeeze package not smaller ($new_size >= $old_size)"
    pass "old binary: larger package ($old_size -> $new_size), new verifier rejects relocation sections truthful (old-fail)"
fi

# --- 39. size squeeze round 2: pair fusion + deflate Pareto DP --
# (2026-12-19) Linker peephole in the NOP-compaction framework:
# adjacent frame-slot stores fuse to stp, ldr w + sxtw fuses to
# ldrsw, and MOV Wd,Wd right after a 32-bit write to Wd removes
# (every W write zero-extends; ARM ARM register semantics).
# Deflate DP gains nearest / longest-within-256 /
# longest-within-4096 candidates beside the overall longest.
# The probe below decodes .text from the package bytes (ELF
# section headers + AArch64 encodings, not emitter tables) and
# counts the three fusable/removable shapes with the same
# entry-point guard the linker applies (a branch target on the
# second instruction keeps the pair); the new package must
# hold none. Old-fail: a pre-round binary's package still
# holds the shapes and is larger. Measured and rejected this
# round, not in the tree: ADRP+ADD -> ADR (+159/+238 B),
# ldr pair -> ldp (+30/+37 B), cmp #0 + b.eq/ne -> cbz/cbnz
# (flag liveness unprovable at the linker layer).
cat > "$WORK/squeezebprobe.py" <<'SQUEEZEB_EOF'
import struct, sys, zipfile
path = sys.argv[1]
z = zipfile.ZipFile(path)
info = [i for i in z.infolist() if i.filename.endswith(".so")][0]
b = z.read(info.filename)
shoff, = struct.unpack_from("<Q", b, 0x28)
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x3a)
secs = [struct.unpack_from("<IIQQQQIIQQ", b, shoff + i * shentsize)
        for i in range(shnum)]
shstr = secs[shstrndx]
def sname(s):
    o = shstr[4] + s[0]
    return b[o:b.index(b"\0", o)].decode()
text = None
for s in secs:
    if sname(s) == ".text":
        text = b[s[4]:s[4] + s[5]]
assert text is not None and len(text) % 4 == 0
words = list(struct.unpack("<%dI" % (len(text) // 4), text))
def se(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v
targets = set()
for i, w in enumerate(words):
    off = i * 4
    if (w >> 26) in (0x05, 0x25):
        targets.add(off + se(w & 0x3ffffff, 26) * 4)
    elif (w >> 24) == 0x54 and not w & 0x10:
        targets.add(off + se((w >> 5) & 0x7ffff, 19) * 4)
    elif ((w >> 24) & 0x7e) == 0x34:
        targets.add(off + se((w >> 5) & 0x7ffff, 19) * 4)
    elif ((w >> 24) & 0x7e) == 0x36:
        targets.add(off + se((w >> 5) & 0x3fff, 14) * 4)
def writes_w(p, rd):
    if p >> 31 or (p & 31) != rd or rd == 31:
        return False
    if (p & 0x1f800000) in (0x11000000, 0x12000000, 0x12800000,
                            0x13000000, 0x13800000):
        return True
    if (p & 0x1f200000) == 0x0b000000 or \
       (p & 0x1fe00000) == 0x0b200000 or \
       (p & 0x1f000000) == 0x0a000000 or \
       (p & 0x1fe00c00) == 0x1a800000 or \
       (p & 0x1f000000) == 0x1b000000 or \
       (p & 0x1fe00000) == 0x1ac00000:
        return True
    if (p & 0x3b000000) == 0x39000000:
        size, opc = p >> 30, (p >> 22) & 3
        return (opc == 1 and size < 3) or (opc == 3 and size < 2)
    return (p & 0x3b000000) == 0x18000000 and (p >> 30) == 0
stp = ldrsw = movw = 0
for i in range(len(words) - 1):
    a, c = words[i], words[i + 1]
    if (i + 1) * 4 in targets:
        continue
    # cap is the STP imm7 range (ARM ARM: signed imm7 scaled,
    # X lo<=504, W lo<=252; aarch64-as rejects 512/256). The
    # old 4088/2044 cap shared the linker's mis-encoding that
    # fused sp+512 into stp [sp,#-512] (device23 startup
    # crash, 2026-12-21): pairs past imm7 are not fusable
    # residuals, they are the correct two-store form.
    for size, scale, cap in ((3, 8, 504), (2, 4, 252)):
        def is_str_sp(x):
            return (x & 0x3b000000) == 0x39000000 and \
                (x >> 30) == size and ((x >> 22) & 3) == 0 and \
                ((x >> 5) & 31) == 31
        if is_str_sp(a) and is_str_sp(c):
            oa = ((a >> 10) & 0xfff) * scale
            ob = ((c >> 10) & 0xfff) * scale
            if abs(ob - oa) == scale and min(oa, ob) <= cap:
                stp += 1
    if (a & 0x3b000000) == 0x39000000 and (a >> 30) == 2 and \
       ((a >> 22) & 3) == 1 and (a & 31) != 31 and \
       c == (0x93407c00 | ((a & 31) << 5) | (a & 31)):
        ldrsw += 1
for i in range(1, len(words)):
    w = words[i]
    if i * 4 in targets:
        continue
    if (w & 0xffe0ffe0) == 0x2a0003e0 and \
       ((w >> 16) & 31) == (w & 31) and \
       writes_w(words[i - 1], w & 31):
        movw += 1
print("squeezeb shapes stp", stp, "ldrsw", ldrsw, "movw", movw,
      "text", len(text))
if len(sys.argv) > 2 and sys.argv[2] == "expect-none":
    # A handful of stp pairs stay: the linker also guards
    # hidden-function starts and addend-relocation ranges,
    # which package bytes alone cannot show (1-3 on the
    # template, at function heads). ldrsw/movw residuals
    # are zero.
    assert stp <= 8 and ldrsw == 0 and movw == 0, \
        (stp, ldrsw, movw)
else:
    assert stp + ldrsw + movw > 100, (stp, ldrsw, movw)
SQUEEZEB_EOF
for carrier in activity native; do
    python3 "$WORK/squeezebprobe.py" \
        "$WORK/default2probe-$carrier.apk" expect-none \
        || fail "size-squeeze-b $carrier probe"
done
pass "size-squeeze-b: fusable shapes fused/removed in either carrier (guarded residuals only)"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_SQUEEZE_B" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe --label default2probe \
        --so-name default2probe $STDLIB79 \
        "$WORK/default2probe.t" \
        -o "$WORK/default2probe-squeezeb-old.apk" \
        > "$WORK/default2probe-squeezeb-old.out" 2>&1 \
        || { cat "$WORK/default2probe-squeezeb-old.out"; \
             fail "old size-squeeze-b probe build"; }
    python3 "$WORK/squeezebprobe.py" \
        "$WORK/default2probe-squeezeb-old.apk" \
        || fail "old package lacks the pre-round shapes (old-fail)"
    new_size=$(wc -c < "$WORK/default2probe-activity.apk")
    old_size=$(wc -c < "$WORK/default2probe-squeezeb-old.apk")
    [ "$new_size" -lt "$old_size" ] \
        || fail "size-squeeze-b package not smaller ($new_size >= $old_size)"
    pass "old binary: shapes present, larger package ($old_size -> $new_size) (old-fail)"
fi

# ---- 40. Carrier nr registration (size-20261219d) ----
# Independent byte probe (ZIP + ELF dynsym + DEX class_data,
# from the format specs): nr is the only Java_ export, the
# DEX carrier declares nr()V plus n0..nj, and every bound
# native's name/signature pair rides the .so blob that nr
# feeds RegisterNatives. The pre-nr package shape (twenty
# Java_ exports, no nr) fails the new verifier by name.
cat > "$WORK/nrprobe.py" <<'NR_EOF'
import struct, sys, zipfile

path, mode = sys.argv[1], sys.argv[2]
z = zipfile.ZipFile(path)
so = z.read([n for n in z.namelist() if n.endswith(".so")][0])
dex = z.read("classes.dex")

# ELF64 dynsym defined names.
assert so[:4] == b"\x7fELF" and so[4] == 2
shoff = struct.unpack_from("<Q", so, 0x28)[0]
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", so, 0x3a)
def sh(i):
    return struct.unpack_from("<IIQQQQIIQQ", so, shoff + i * shentsize)
strsh = sh(shstrndx)
shstr = so[strsh[4]:strsh[4] + strsh[5]]
def shname(i):
    o = sh(i)[0]
    return shstr[o:shstr.index(b"\0", o)].decode()
defined = []
for i in range(shnum):
    if shname(i) != ".dynsym":
        continue
    _, _, _, _, off, size, link, _, _, entsize = sh(i)
    stroff = sh(link)[4]
    for j in range(size // entsize):
        name_off, info, _, shndx = struct.unpack_from(
            "<IBBH", so, off + j * entsize)
        if shndx == 0 or name_off == 0:
            continue
        e = so.index(b"\0", stroff + name_off)
        defined.append(so[stroff + name_off:e].decode())
java = sorted(d for d in defined if d.startswith("Java_"))
nr_exports = [d for d in java if d.endswith("_TieDirectActivity_nr")]
old_exports = [d for d in java
               if "_TieDirectActivity_n" in d
               and not d.endswith("_TieDirectActivity_nr")]

# DEX carrier class native methods.
def u32(o):
    return struct.unpack_from("<I", dex, o)[0]
def uleb(o):
    r = s = 0
    while True:
        b = dex[o]; o += 1
        r |= (b & 0x7f) << s
        if not b & 0x80:
            return r, o
        s += 7
sids_off, tids_off = u32(0x3c), u32(0x44)
pids_off, mids_off = u32(0x4c), u32(0x5c)
cdefs_size, cdefs_off = u32(0x60), u32(0x64)
def string(i):
    o = u32(sids_off + 4 * i)
    _, o = uleb(o)
    return dex[o:dex.index(b"\0", o)].decode()
def type_name(i):
    return string(u32(tids_off + 4 * i))
def proto(i):
    shorty, ret, params = struct.unpack_from(
        "<III", dex, pids_off + 12 * i)
    ps = ""
    if params:
        n = struct.unpack_from("<I", dex, params)[0]
        ps = "".join(type_name(struct.unpack_from(
            "<H", dex, params + 4 + 2 * k)[0]) for k in range(n))
    return "(" + ps + ")" + type_name(ret)
def method(i):
    cls, pr, name = struct.unpack_from("<HHI", dex, mids_off + 8 * i)
    return type_name(cls), string(name), proto(pr)
natives = {}
for ci in range(cdefs_size):
    o = cdefs_off + 32 * ci
    class_idx = u32(o)
    if not type_name(class_idx).endswith("/TieDirectActivity;"):
        continue
    data_off = u32(o + 24)
    assert data_off
    p = data_off
    static_n, p = uleb(p)
    inst_n, p = uleb(p)
    direct_n, p = uleb(p)
    virtual_n, p = uleb(p)
    for _ in range(static_n + inst_n):
        _, p = uleb(p); _, p = uleb(p)
    idx = 0
    for _ in range(direct_n + virtual_n):
        diff, p = uleb(p); idx += diff
        access, p = uleb(p)
        _, p = uleb(p)
        if access & 0x100:  # ACC_NATIVE
            _, name, sig = method(idx)
            natives[name] = sig
print("nr_exports", len(nr_exports), "old_exports",
      len(old_exports), "dex_natives", len(natives))
if mode == "new":
    assert len(nr_exports) == 1, java
    assert old_exports == [], old_exports
    assert natives.get("nr") == "()V", natives
    bound = {k: v for k, v in natives.items() if k != "nr"}
    assert len(bound) == 19, sorted(bound)
    for name, sig in sorted(bound.items()):
        pair = name.encode() + b"\0" + sig.encode() + b"\0"
        assert pair in so, (name, sig)
else:
    assert len(nr_exports) == 0, nr_exports
    assert len(old_exports) == 20, old_exports
    assert "nr" not in natives, natives
print("nrprobe", mode, "ok")
NR_EOF
for carrier in activity native; do
    python3 "$WORK/nrprobe.py" \
        "$WORK/default2probe-$carrier.apk" new \
        || fail "nr registration probe $carrier"
done
pass "nr registration: single Java_ export, DEX nr()V, blob pairs for n0..nj (both carriers)"
if [ -n "${ASTER_OLD:-}" ] && [ "$OLD_NO_NR" -eq 1 ]; then
    "$ASTER_OLD" build-t-apk --carrier activity \
        --placeholder-externals --runtime-dir "$REPO/src/runtime" \
        --package com.example.default2probe --label default2probe \
        --so-name default2probe $STDLIB79 \
        "$WORK/default2probe.t" \
        -o "$WORK/default2probe-nr-old.apk" \
        > "$WORK/default2probe-nr-old.out" 2>&1 \
        || { cat "$WORK/default2probe-nr-old.out"; \
             fail "old nr probe build"; }
    python3 "$WORK/nrprobe.py" \
        "$WORK/default2probe-nr-old.apk" old \
        || fail "old package lacks the pre-nr shape (old-fail)"
    if "$ASTER" verify-t-apk "$WORK/default2probe-nr-old.apk" \
            > "$WORK/default2probe-nr-old.verify" 2>&1; then
        fail "new verifier passed pre-nr package"
    fi
    grep -q "dead carrier native exports" \
        "$WORK/default2probe-nr-old.verify" \
        || fail "old package not failed by dead carrier exports"
    # Size leg on the template shape (the default2probe
    # handler-rich shape is a wash within certificate
    # variance; the template is the measured win).
    cat > "$WORK/nrtemplate.t" <<'NR_T_EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
NR_T_EOF
    for leg in new old; do
        if [ "$leg" = new ]; then bin="$ASTER"; else bin="$ASTER_OLD"; fi
        "$bin" build-t-apk --carrier activity \
            --placeholder-externals \
            --runtime-dir "$REPO/src/runtime" \
            --package com.example.nrtemplate \
            --label nrtemplate --so-name nrtemplate \
            $STDLIB79 "$WORK/nrtemplate.t" \
            -o "$WORK/nrtemplate-$leg.apk" \
            > "$WORK/nrtemplate-$leg.out" 2>&1 \
            || { cat "$WORK/nrtemplate-$leg.out"; \
                 fail "nr template $leg build"; }
    done
    new_size=$(wc -c < "$WORK/nrtemplate-new.apk")
    old_size=$(wc -c < "$WORK/nrtemplate-old.apk")
    [ "$new_size" -lt "$old_size" ] \
        || fail "nr template package not smaller ($new_size >= $old_size)"
    pass "old binary: twenty Java_ exports, verifier FAILs by name, template larger ($old_size -> $new_size) (old-fail)"
fi

echo "ALL PASS: check-gc-sections"
