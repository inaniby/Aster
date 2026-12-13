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
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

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
secs = [list(struct.unpack_from("<IIQQQQIIQQ", so, shoff + i * 64))
        for i in range(shnum)]
shstr = secs[shstrndx]
for s in secs:
    e = so.index(b"\0", shstr[4] + s[0])
    s.append(so[shstr[4] + s[0]:e].decode())
    print("section", s[-1], s[5])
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

if [ -n "${ASTER_OLD:-}" ]; then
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
    # Dead class gone: only the entry class's two thunks + vtable.
    grep -q "^count class_thunk 2$" "$WORK/probe-$carrier.probe" \
        || { cat "$WORK/probe-$carrier.probe"; fail "probe $carrier dead thunks kept"; }
    grep -q "^count vtable_value 1$" "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier dead vtable kept"
    grep -q "^count Java_ 11$" "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier Java_ roots incomplete"
    grep -q "Java_com_example_gc_1probe_TieDirectActivity_nativeOnFrame" \
        "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier JNI underscore escaping wrong"
    grep -q "^count ANativeActivity_onCreate 1$" \
        "$WORK/probe-$carrier.probe" || fail "probe $carrier native root missing"
    grep -q "^count JNI_OnLoad 1$" "$WORK/probe-$carrier.probe" \
        || fail "probe $carrier JNI_OnLoad missing"
    if grep -q "^section .symtab" "$WORK/probe-$carrier.probe"; then
        fail "probe $carrier not stripped by default"
    fi
    pass "probe $carrier: dead class pruned, 13 roots in dynsym, stripped, verify PASS"
done

# --- 3. opt-outs keep the whole library ------------------------------
"$ASTER" build-t-apk --carrier activity --no-gc-sections --no-strip \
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

if [ -n "${ASTER_OLD:-}" ]; then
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
    "$ASTER" build-t-apk --carrier $carrier \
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

echo "ALL PASS: check-gc-sections"
