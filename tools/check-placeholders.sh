#!/bin/sh
# Placeholder-clear check: 79-file placeholder 17 -> 3.
# Cleared 14 (true implementations, not silent drops):
#   cross-fragment Java local spill x7 (manager x2,
#   runnable x4, list x1), nested anonymous re-capture x2
#   (ipAddress/port), multi write-back pack x3
#   (颜色加深/颜色变浅/简单适配器.取项目布局), lambda
#   generic inference x1 (文本.分割文本 trim), explicit
#   receiver .t field load x1 (悬浮窗 ViewContainer).
# Retained 3, named upstream/API mismatches:
#   可扩展文本构建器.插入字符代码 insert(int,int) absent on
#   SpannableStringBuilder, 调试操作.发送调试信息
#   tdr.util.TDRSender absent, 高级列表项目触摸辅助器
#   .取消项目操作 ItemTouchHelper.cancel() absent in the
#   bundled recyclerview-1.2.1 (no such method at all;
#   verified against the AAR classes.jar).
#   1. 79/79 program placeholder=3, categories exactly
#      leaf unresolved-method=2, block unresolved-name=1,
#      synthetic 250/250; 77-file placeholder=5.
#   2. Demo dual-carrier APKs （安卓窗口/安卓原生窗口）:
#      build + verify-t-apk, independent DEX string parse
#      (pack Object[] descriptor, lambda bridge + narrowed
#      descriptors, nativeGet/nativeSet accessor names,
#      val$ capture fields); screen criterion
#      TD-PLACEHOLDER PASS text=4 run=42 list=3 nested=42
#      pack=383 ret=42 filter=3 recv=42. Device result
#      NOT claimed here.
#   3. Pack-read gate (device SIGSEGV 2026-12-17, both
#      carriers): the leaf glue converts the pack Object[]
#      result to the native arena array, but pack_get read it
#      back through GetObjectArrayElement -- an untrusted
#      native heap pointer probed as a jobject. Independent
#      ELF parse of --export-all demo .so files: pack_get
#      gates on the native-array header + known-ref registry,
#      and p7_ensure_native (Java-first peer native-half bind,
#      recv=42 path) is called from accessor glue. Old-fail:
#      with ASTER_OLD_PACK set (pre-fix binary) pack_get has
#      neither gate and p7_ensure_native is absent.
#   4. Filter predicate gate (device filter=0 2026-12-18):
#      simulate the narrowed lambda test(String) DEX
#      (s != null && !s.trim().isEmpty()) over the split
#      parts; kept count must be 3. Old-fail: ASTER_OLD_PACK
#      predicate inverts reference != and keeps 0.
#   5. Register-table fill gate (device recv=0 2026-12-18,
#      both carriers): p7_fill_common pointed every
#      JNINativeMethod entry at one reused parse buffer, so
#      all entries aliased the last blob name/sig and
#      RegisterNatives bound only that method (计数盒:
#      nativeGet值 unbound, first fw.#值 threw
#      UnsatisfiedLinkError, leaf returned 0). Merged form
#      (four-fix2): NUL-separated blob, entries point into
#      the static literal -- no per-entry copy/allocation,
#      superseding this branch's owned td_alloc copies.
#      Independent ELF parse: p7_fill_common must not BL
#      td_alloc; the 计数盒 blob in the .so must carry
#      nativeRelease/nativeGet值/nativeSet值 as distinct
#      NUL name\0sig\0 pairs and no pipe-packed form.
#      Old-fail: ASTER_OLD_PACK blob is pipe-packed with no
#      NUL pairs (buffer aliasing shape).
#   6. Old-fail: with ASTER_OLD set (pre-clear binary) the
#      79-file program reports placeholder=17.
# Env: ASTER, ASTER_OLD, ASTER_OLD_PACK, P7_DEMO_OUT.
set -eu
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-placeholders.XXXXXX")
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
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp src/backend-dex/java_compile.cpp \
        src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp \
        -o "$ASTER"
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

echo "== 79/79 program placeholder=3 =="
find stdlib-t -name '*.t' | sort > "$WORK/files79.txt"
[ "$(wc -l < "$WORK/files79.txt")" -eq 79 ] \
    || fail "stdlib-t file count != 79"
# shellcheck disable=SC2046
ASTER_P7_DEBUG=1 "$ASTER" lower-t --program $(cat "$WORK/files79.txt") \
    > "$WORK/program79.out" 2> "$WORK/program79.err" \
    || { cat "$WORK/program79.out" "$WORK/program79.err" >&2; fail "lower-t --program 79"; }
head -1 "$WORK/program79.out"
python3 - "$WORK/program79.out" "$WORK/program79.err" <<'PYEOF' || fail "79 placeholder assertions"
import re, sys
text = open(sys.argv[1]).read()
err = open(sys.argv[2]).read()
m = re.search(r"code-placeholder-external=(\d+).*?"
              r"code-degraded=(\d+)/1962 .*?"
              r"code-block-degraded=(\d+)/849 .*?"
              r"code-synthetic-degraded=(\d+)/250", text)
assert m, "79 summary mismatch"
placeholder, degraded, block, synthetic = map(int, m.groups())
assert placeholder == 3, placeholder
assert degraded >= 1960 and block >= 848 and synthetic == 250, m.groups()
assert "code-leaf-categories unresolved-method=2\n" in text
assert "code-block-categories unresolved-name=1\n" in text
fails = [l for l in err.splitlines() if "p7 leaf fail" in l]
assert len(fails) == 3, fails
joined = "\n".join(fails)
for name in ("取消项目操作", "插入字符代码", "发送调试信息"):
    assert name in joined, (name, fails)
for gone in ("runnable", "manager", "list.add", "ViewContainer",
             "trim", "write-back"):
    assert gone not in joined, (gone, fails)
print("79/79 placeholder 3, retained named:", len(fails))
PYEOF
pass "79/79 placeholder=3 (was 17), retained 3 named"

echo "== 77-file placeholder=5 =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -1 "$WORK/program77.out"
grep -q "files=77 .*code-placeholder-external=5 " \
    "$WORK/program77.out" || fail "77 placeholder line"
pass "77-file placeholder=5 (was 13)"

echo "== placeholder demo dual-carrier APKs =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.placeholder --label 占位演示 \
        --so-name placeholder \
        examples/placeholder-demo/main.t \
        -o "$WORK/placeholder-$carrier.apk" \
        >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "demo $carrier build"; }
    grep -q "synthetic mixed/event leaves degraded 13/13" \
        "$WORK/apk-$carrier.log" || fail "demo synthetic leaves not 13/13"
    grep -q "@code block leaves degraded 9/9" \
        "$WORK/apk-$carrier.log" || fail "demo block leaves not 9/9"
    if grep -q "found no placeholder call site" "$WORK/apk-$carrier.log"; then
        fail "demo synthetic glue found no placeholder call site"
    fi
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        "$WORK/placeholder-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "demo $carrier verify"; }
    grep -q "PASS .*class_defs/class_data" "$WORK/verify-$carrier.out" \
        || fail "class_defs/class_data check missing"
    echo "placeholder-$carrier.apk $(sha256sum "$WORK/placeholder-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/placeholder-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/placeholder-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "placeholder demo dual-carrier build + verify"

echo "== independent DEX string parse (demo) =="
mkdir -p "$WORK/unzip"
(cd "$WORK/unzip" && unzip -oq "$WORK/placeholder-activity.apk" classes.dex)
python3 - "$WORK/unzip/classes.dex" <<'PYEOF' || fail "demo DEX assertions"
import struct, sys
data = open(sys.argv[1], "rb").read()
assert data[:4] == b"dex\n", data[:8]
# DEX header: string_ids_size @56, string_ids_off @60,
# class_defs_size @96, class_defs_off @100 (format spec).
string_size, string_off = struct.unpack_from("<II", data, 56)
class_size, class_off = struct.unpack_from("<II", data, 96)
def uleb(off):
    result = shift = 0
    while True:
        byte = data[off]; off += 1
        result |= (byte & 0x7f) << shift
        if not byte & 0x80:
            return result, off
        shift += 7
strings = []
for i in range(string_size):
    (off,) = struct.unpack_from("<I", data, string_off + 4 * i)
    length, start = uleb(off)
    # uleb length is UTF-16 code units, not bytes: read the
    # MUTF-8 payload to its NUL terminator instead.
    end = data.index(b"\0", start)
    strings.append(data[start:end].decode("utf-8", "replace"))
assert strings == sorted(strings), "string_ids not sorted"
# class_defs class_idx must be strictly increasing (spec).
class_idx = [struct.unpack_from("<I", data, class_off + 32 * i)[0]
             for i in range(class_size)]
assert class_idx == sorted(class_idx) and \
    len(set(class_idx)) == len(class_idx), "class_defs not sorted/unique"
joined = "\n".join(strings)
for needle in ("[Ljava/lang/Object;",
               "Ljava/lang/String;",
               "nativeGet值", "nativeSet值",
               "val$port", "val$box"):
    assert needle in joined, needle
print("dex strings", string_size, "class_defs", class_size,
      "sorted, pack/bridge/accessor/capture present")
PYEOF
pass "independent DEX parse (sorted, pack/bridge/accessor/capture)"

echo "== filter predicate DEX simulation =="
# Device filter=0 (2026-12-18): the narrowed lambda
# test(String) body is s != null && !s.trim().isEmpty().
# Simulate its DEX bytecode (spec-derived mini interpreter,
# String.trim/isEmpty stubbed by name) over the split parts;
# an inverted reference != (pre-c1430c4 shape) keeps nothing.
cat > "$WORK/check-filter-dex.py" <<'PYEOF'
import struct, sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
data = z.read("classes.dex")
def u32(o):
    return struct.unpack_from("<I", data, o)[0]
def uleb(o):
    r = s = 0
    while True:
        b = data[o]; o += 1
        r |= (b & 0x7f) << s
        if not b & 0x80:
            return r, o
        s += 7
strings = []
for i in range(u32(56)):
    _, start = uleb(u32(u32(60) + 4 * i))
    end = data.index(b"\0", start)
    strings.append(data[start:end].decode("utf-8", "replace"))
types = [strings[u32(u32(68) + 4 * i)] for i in range(u32(64))]
def proto_desc(idx):
    off = u32(76) + 12 * idx
    ret = types[u32(off + 4)]
    params_off = u32(off + 8)
    params = ""
    if params_off:
        for i in range(u32(params_off)):
            tidx = struct.unpack_from(
                "<H", data, params_off + 4 + 2 * i)[0]
            params += types[tidx]
    return "(" + params + ")" + ret
methods = []
for i in range(u32(88)):
    cls, proto, name = struct.unpack_from(
        "<HHI", data, u32(92) + 8 * i)
    methods.append((types[cls], strings[name],
                    proto_desc(proto)))
defined = {}
for ci in range(u32(96)):
    class_idx = u32(u32(100) + 32 * ci)
    class_data = u32(u32(100) + 32 * ci + 24)
    if not class_data:
        continue
    p = class_data
    sf, p = uleb(p); inf, p = uleb(p)
    dm, p = uleb(p); vm, p = uleb(p)
    for _ in range(sf + inf):
        _, p = uleb(p); _, p = uleb(p)
    for count in (dm, vm):
        midx = 0
        for _ in range(count):
            diff, p = uleb(p); midx += diff
            access, p = uleb(p)
            code, p = uleb(p)
            owner, name, desc = methods[midx]
            assert owner == types[class_idx]
            defined[(name, desc)] = code
code = defined.get(("test", "(Ljava/lang/String;)Z"))
assert code, "narrowed predicate test(String) missing"
assert ("test", "(Ljava/lang/Object;)Z") in defined, \
    "predicate bridge test(Object) missing"
regs_n, ins_n = struct.unpack_from("<HH", data, code)
insns_n = u32(code + 12)
insns = list(struct.unpack_from("<%dH" % insns_n, data,
                                code + 16))
def simulate(s):
    regs = [0] * regs_n
    regs[regs_n - ins_n] = ("this",)
    regs[regs_n - ins_n + 1] = s
    pc = 0
    result = None
    for _ in range(10000):
        unit = insns[pc]
        op = unit & 0xff
        a = (unit >> 8) & 0xf
        b = (unit >> 12) & 0xf
        aa = (unit >> 8) & 0xff
        if op in (0x01, 0x04, 0x07):  # move*
            regs[a] = regs[b]; pc += 1
        elif op in (0x02, 0x05, 0x08):  # move*/from16
            regs[aa] = regs[insns[pc + 1]]; pc += 2
        elif op in (0x0a, 0x0b, 0x0c):  # move-result*
            regs[aa] = result; pc += 1
        elif op == 0x0f:  # return
            return regs[aa]
        elif op == 0x12:  # const/4
            regs[a] = b - 16 if b & 0x8 else b; pc += 1
        elif op == 0x13:  # const/16
            regs[aa] = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            pc += 2
        elif 0x32 <= op <= 0x37:  # if-test
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            x = None if regs[a] == 0 else regs[a]
            y = None if regs[b] == 0 else regs[b]
            take = (x == y if op == 0x32 else x != y
                    if op == 0x33 else x < y if op == 0x34
                    else x >= y if op == 0x35 else x > y
                    if op == 0x36 else x <= y)
            pc = pc + off if take else pc + 2
        elif 0x38 <= op <= 0x3d:  # if-testz
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            x = regs[aa]
            take = (not x if op == 0x38 else bool(x)
                    if op == 0x39 else x < 0 if op == 0x3a
                    else x >= 0 if op == 0x3b else x > 0
                    if op == 0x3c else x <= 0)
            pc = pc + off if take else pc + 2
        elif 0x6e <= op <= 0x72:  # invoke-* (35c)
            owner, name, desc = methods[insns[pc + 1]]
            recv = regs[insns[pc + 2] & 0xf]
            assert recv is not None and recv != 0, \
                ("invoke on null (missing short-circuit)",
                 name)
            if name == "trim":
                result = recv.strip(
                    " \t\n\r\f\x0b")
            elif name == "isEmpty":
                result = 1 if len(recv) == 0 else 0
            else:
                raise AssertionError(
                    "unmodelled invoke " + name)
            pc += 3
        elif op == 0x28:  # goto
            off = aa - 256 if aa & 0x80 else aa
            pc += off
        elif op == 0x29:  # goto/16
            pc += struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
        else:
            raise AssertionError(
                "unmodelled opcode %#04x at pc %d" % (op, pc))
    raise AssertionError("simulation did not terminate")
cases = [(" a", 1), (" ", 0), ("b ", 1), ("c", 1),
         ("", 0), (None, 0)]
for s, want in cases:
    got = simulate(s)
    assert got == want, ("predicate", s, got, want)
kept = sum(simulate(p) for p in
           " a, ,b ,c".split(","))
assert kept == 3, ("filter count", kept)
print("predicate test(String) simulation: cases ok, "
      "filter count 3")
PYEOF
python3 "$WORK/check-filter-dex.py" \
    "$WORK/placeholder-activity.apk" \
    || fail "filter predicate simulation"
pass "filter predicate DEX simulation (filter=3 shape)"

echo "== pack-read gate + ensure-native (export-all .so) =="
cat > "$WORK/check-pack-so.py" <<'PYEOF'
import struct, sys, zipfile
# usage: check-pack-so.py <apk> <new|old>
z = zipfile.ZipFile(sys.argv[1])
so = z.read("lib/arm64-v8a/libplaceholder.so")
mode = sys.argv[2]
e_shoff = struct.unpack_from("<Q", so, 0x28)[0]
e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", so, 0x3A)
secs = []
for i in range(e_shnum):
    off = e_shoff + i * e_shentsize
    name, typ = struct.unpack_from("<II", so, off)
    addr, offset, size = struct.unpack_from("<QQQ", so, off + 16)
    link = struct.unpack_from("<I", so, off + 40)[0]
    entsize = struct.unpack_from("<Q", so, off + 56)[0]
    secs.append((name, typ, addr, offset, size, link, entsize))
shstr = secs[e_shstrndx]
def sec_name(sec):
    start = shstr[3] + sec[0]
    end = so.index(b"\0", start)
    return so[start:end].decode()
syms = {}
text = None
for sec in secs:
    if sec_name(sec) == ".text":
        text = sec
    if sec[1] in (2, 11):  # SHT_SYMTAB / SHT_DYNSYM
        strsec = secs[sec[5]]
        for j in range(sec[4] // sec[6]):
            off = sec[3] + j * sec[6]
            nm = struct.unpack_from("<I", so, off)[0]
            shndx = struct.unpack_from("<H", so, off + 6)[0]
            val, size = struct.unpack_from("<QQ", so, off + 8)
            if nm and shndx:
                start = strsec[3] + nm
                end = so.index(b"\0", start)
                syms[so[start:end].decode()] = (val, size)
assert text is not None, "no .text"
def bl_targets(lo, hi):
    out = []
    for k in range(0, text[4] - 3, 4):
        at = text[2] + k
        if not (lo <= at < hi):
            continue
        w = struct.unpack_from("<I", so, text[3] + k)[0]
        if w & 0xFC000000 == 0x94000000:  # BL
            imm = w & 0x03FFFFFF
            if imm & 0x02000000:
                imm -= 0x04000000
            out.append(at + imm * 4)
    return out
assert "__aster_cn_t_pack_get" in syms, "pack_get missing"
lo, size = syms["__aster_cn_t_pack_get"]
targets = bl_targets(lo, lo + size)
def calls(fn_targets, name):
    return name in syms and syms[name][0] in fn_targets
if mode == "new":
    assert calls(targets, "p7_object_array_native_len"), \
        "pack_get does not gate on native pack header"
    assert calls(targets, "p7_is_known_ref"), \
        "pack_get does not gate JNI array read on known-ref"
    assert b"p7 pack-get: unnoted value is not a native pack, null" in so
    print("pack_get gates on native header + known-ref")
    assert "p7_ensure_native" in syms, "p7_ensure_native missing"
    elo, esize = syms["p7_ensure_native"]
    etargets = bl_targets(elo, elo + esize)
    for name in ("p7_native_of", "p7_alloc_slot", "p7_set_handle"):
        assert calls(etargets, name), \
            "ensure_native does not call " + name
    n = bl_targets(text[2], text[2] + text[4]).count(
        syms["p7_ensure_native"][0])
    assert n >= 2, ("ensure_native call sites", n)
    print("p7_ensure_native: %d BL call site(s), binds slot+handle" % n)
    # Register-table fill: distinct NUL-terminated name/sig
    # per entry (entries point into the static blob), or
    # every JNINativeMethod aliases the last blob entry and
    # only that peer native binds (recv=0 device shape).
    assert "p7_fill_common" in syms, "p7_fill_common missing"
    flo, fsize = syms["p7_fill_common"]
    ftargets = bl_targets(flo, flo + fsize)
    assert not calls(ftargets, "td_alloc"), \
        "p7_fill_common allocates per entry (NUL form must not)"
    entries = (("nativeRelease", "(J)V"),
               ("nativeGet值", "()I"),
               ("nativeSet值", "(I)V"))
    for name, sig in entries:
        assert (name + "\0" + sig + "\0").encode() in so, \
            ("计数盒 NUL pair missing", name, sig)
        assert (name + "|" + sig).encode() not in so, \
            ("计数盒 pipe form present", name, sig)
    print("p7_fill_common NUL blob, no alloc; "
          "计数盒 entries:", list(entries))
else:
    assert not calls(targets, "p7_object_array_native_len"), \
        "old pack_get unexpectedly gates on native header"
    assert not calls(targets, "p7_is_known_ref"), \
        "old pack_get unexpectedly gates on known-ref"
    assert "p7_ensure_native" not in syms, \
        "old .so unexpectedly has p7_ensure_native"
    assert "p7_fill_common" in syms, "old p7_fill_common missing"
    assert "nativeRelease|(J)V|".encode() in so, \
        "old pipe-packed register blob missing"
    assert "nativeRelease\0(J)V\0".encode() not in so, \
        "old blob unexpectedly NUL-separated"
    print("old crash shape confirmed: pack_get ungated, "
          "no ensure_native, pipe blob fill aliases buffer")
PYEOF
for carrier in activity native; do
    "$ASTER" build-t-apk --carrier "$carrier" --export-all \
        --no-cache \
        --package com.example.placeholder --label 占位演示 \
        --so-name placeholder \
        examples/placeholder-demo/main.t \
        -o "$WORK/placeholder-$carrier-export.apk" \
        >"$WORK/apk-$carrier-export.log" 2>&1 \
        || { cat "$WORK/apk-$carrier-export.log" >&2; \
             fail "demo $carrier export-all build"; }
    python3 "$WORK/check-pack-so.py" \
        "$WORK/placeholder-$carrier-export.apk" new \
        || fail "pack-read gate $carrier"
    pass "pack_get gated + ensure_native + NUL fill ($carrier)"
done

if [ -n "${ASTER_OLD_PACK:-}" ]; then
    echo "== old-fail: pre-fix pack_get ungated (both carriers) =="
    for carrier in activity native; do
        "$ASTER_OLD_PACK" build-t-apk --carrier "$carrier" \
            --export-all --no-cache \
            --package com.example.placeholder --label 占位演示 \
            --so-name placeholder \
            examples/placeholder-demo/main.t \
            -o "$WORK/placeholder-$carrier-oldpack.apk" \
            >"$WORK/apk-$carrier-oldpack.log" 2>&1 \
            || { cat "$WORK/apk-$carrier-oldpack.log" >&2; \
                 fail "old demo $carrier build"; }
        python3 "$WORK/check-pack-so.py" \
            "$WORK/placeholder-$carrier-oldpack.apk" old \
            || fail "old pack shape $carrier"
        if python3 "$WORK/check-filter-dex.py" \
            "$WORK/placeholder-$carrier-oldpack.apk" \
            >"$WORK/filter-old-$carrier.out" 2>&1; then
            fail "old predicate unexpectedly passes simulation"
        fi
        echo "old predicate simulation FAIL as expected ($carrier):"
        tail -1 "$WORK/filter-old-$carrier.out"
    done
    pass "old-fail: ungated pack_get + no ensure_native + fill alias + inverted predicate, new gated"
fi

if [ -n "${ASTER_OLD:-}" ]; then
    echo "== old-fail: pre-clear binary placeholder=17 =="
    # shellcheck disable=SC2046
    "$ASTER_OLD" lower-t --program $(cat "$WORK/files79.txt") \
        > "$WORK/old79.out" 2>&1 \
        || { cat "$WORK/old79.out" >&2; fail "old lower-t 79"; }
    grep -q "code-placeholder-external=17" "$WORK/old79.out" \
        || { head -1 "$WORK/old79.out" >&2; fail "old placeholder != 17"; }
    pass "old-fail placeholder=17, new=3"
fi

echo "check-placeholders: all PASS"
