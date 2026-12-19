#!/bin/sh
# P7c check: @code method/property block degradation (TJ AST ->
# DEX method bodies with control flow: for/enhanced-for/while/
# switch/try-catch-finally/synchronized, locals with scope reuse).
#   1. 77-file program: @code block leaves degraded >= 649
#      of 756, code-placeholder-external ceiling 574
#      (P7b 1,521; P7d member injection lowered it; monotonic
#      downward only), single-line leaves still >= 1,639 of
#      1,845 (no P7b regression), remaining
#      block leaves classified by category with per-category
#      ceilings (sum must equal total - degraded).
#   2. Block demo (examples/p7-block-demo) dual-carrier APKs
#      （安卓窗口/安卓原生窗口） with NO --peer-class: build,
#      verify-t-apk --expect-peer for both peers, try handler
#      shape / register-types / return-types / field-access
#      checks PASS, dexdump cross-check (BigInteger.multiply,
#      Pattern.compile, MessageDigest.getInstance,
#      move-exception, monitor-enter). Device result NOT
#      claimed; screen criterion is TD-P7C PASS (see demo).
#   3. Old-fail/new-pass: --no-peer-auto demo build must FAIL;
#      a mutant APK whose first move-exception opcode is flipped
#      to move-result-object must FAIL verify by name on the
#      try handler shape check while the new demo PASSes; with
#      ASTER_OLD set (pre-P7c binary) the demo build must fail.
#   4. Finally exactly-once: a spec-derived mini DEX interpreter
#      simulates the demo leaf 异常路径(I)I from the built dex;
#      mode 0 (throw/catch/finally) must count 7 and mode 1
#      (normal/finally) 3. The first device packages simulated
#      8/3 (finally inlined before throw, then run again after
#      catch) and must FAIL by name when supplied.
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary), P7_DEMO_OUT (optional
# directory to copy the demo APKs into for device handoff),
# OLD_P7_BLOCK_ACTIVITY_APK / OLD_P7_BLOCK_NATIVE_APK (optional
# first-device block demo packages).
set -eu
# Release log strip (R10) removes diagnostic log strings by
# default; this suite asserts on them as host-visible evidence
# the helpers were emitted and kept, so build with them.
export ASTER_DEBUG_LOG=1
# P7e: placeholder ceiling 5 (placeholder-clear; 13 at P7g, 145 at P7f) (148 at P7e, 574 at P7d; P7f member tFields fix); leaf/block totals
# grew (1845->1997, 756->819) because synthetic mixed/event/
# nested/operator code records now enter the inventory instead
# of being uncounted shapes; degraded floors rose with them.
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7c.XXXXXX")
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

echo "== 77-file program block degradation counts =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -3 "$WORK/program77.out"
python3 - "$WORK/program77.out" <<'PYEOF' || fail "block degradation count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(r"code-placeholder-external=(\d+).*?"
              r"code-degraded=(\d+)/(\d+) code-degraded-external=(\d+) "
              r"code-block-degraded=(\d+)/(\d+)", text)
assert m, "degradation counts missing"
(placeholder, degraded, total, degraded_ext,
 block_degraded, block_total) = map(int, m.groups())
assert total == 1885, total  # P7g: extra_java real peers reclassify leaves
assert degraded >= 1875, degraded
assert block_total == 814, block_total
assert block_degraded >= 807, block_degraded
assert placeholder <= 5, placeholder
assert degraded_ext >= 3126, degraded_ext
cm = re.search(r"^code-block-categories(?: (.*))?$", text, re.M)
assert cm, "block categories line missing"
cats = dict((k, int(v)) for k, v in
            re.findall(r"([\w-]+)=(\d+)", cm.group(1) or ""))
# P7e ceilings: event-body/fragment/mixed-body gone;
# unresolved-type/write-back-multi are measured counts of the
# expanded synthetic inventory (see header note).
ceilings = {
    "conversion": 0, "event-body": 0,
    "fragment": 0, "hash-ref": 0, "mixed-body": 0,
    "signature": 0, "unresolved-field": 0, "t-field": 0,
    "unresolved-method": 0, "unresolved-name": 0,
    "upstream-missing": 0,  # TDRSender synthesised true implementation
    "unresolved-type": 0, "write-back-multi": 0,
}
for k, v in cats.items():
    assert k in ceilings, ("unknown block category", k, v)
    assert v <= ceilings[k], (k, v, ceilings[k])
assert sum(cats.values()) == block_total - block_degraded, \
    (cats, block_degraded, block_total)
print("block degraded %d/%d single-line %d/%d placeholder %d "
      "block categories %s" % (block_degraded, block_total,
                               degraded, total, placeholder, cats))
PYEOF
pass "77-file block degradation counts"

echo "== block demo dual-carrier APKs (on-demand peers) =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7block --label P7c块演示 \
        --so-name p7block \
        examples/p7-block-demo/main.t \
        -o "$WORK/p7-block-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "block demo $carrier build"; }
    grep -q "@code block leaves degraded 9/9" \
        "$WORK/apk-$carrier.log" || fail "demo block leaves not 9/9 degraded"
    peer1=$(sed -n 's/.*peer 块工具 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer2=$(sed -n 's/.*peer 计数盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    [ -n "$peer1" ] && [ -n "$peer2" ] || fail "demo peers not generated"
    echo "peers: $peer1 $peer2"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        --expect-peer "$peer1" --expect-peer "$peer2" \
        "$WORK/p7-block-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "block demo $carrier verify"; }
    grep -q "PASS peer\[$peer1\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer1 shape check missing"
    grep -q "PASS peer\[$peer2\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer2 shape check missing"
    grep -q "PASS .*try handler shape" "$WORK/verify-$carrier.out" \
        || fail "try handler shape check missing"
    grep -q "PASS .*return types" "$WORK/verify-$carrier.out" \
        || fail "return types check missing"
    grep -q "PASS .*register types" "$WORK/verify-$carrier.out" \
        || fail "register types check missing"
    grep -q "PASS .*field-access types" "$WORK/verify-$carrier.out" \
        || fail "field-access types check missing"
    echo "p7-block-$carrier.apk $(sha256sum "$WORK/p7-block-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-block-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-block-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "block demo dual-carrier build + verify --expect-peer"

echo "== dexdump cross-check (external tool) =="
DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-block-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    grep -q "invoke-virtual.*Ljava/math/BigInteger;.multiply:" \
        "$WORK/dexdump.txt" || fail "dexdump: BigInteger.multiply missing"
    grep -q "invoke-static.*Ljava/util/regex/Pattern;.compile:" \
        "$WORK/dexdump.txt" || fail "dexdump: Pattern.compile missing"
    grep -q "invoke-static.*Ljava/security/MessageDigest;.getInstance:" \
        "$WORK/dexdump.txt" || fail "dexdump: MessageDigest.getInstance missing"
    grep -q "move-exception" "$WORK/dexdump.txt" \
        || fail "dexdump: move-exception missing"
    grep -q "monitor-enter" "$WORK/dexdump.txt" \
        || fail "dexdump: monitor-enter missing"
    grep -q "monitor-exit" "$WORK/dexdump.txt" \
        || fail "dexdump: monitor-exit missing"
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== FAIL actual-values strings =="
python3 - "$WORK/p7-block-activity.apk" "$WORK/p7-block-native.apk" <<'PYEOF' \
    || fail "FAIL actual-values strings in new packages"
import sys, zipfile
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7C FAIL score=", b"p7 selftest done sum="):
        assert needle in data, (path, needle)
print("new packages carry FAIL actual-values format + selftest sum log")
PYEOF
pass "FAIL actual-values strings present (new-pass)"

echo "== finally exactly-once simulation (block demo leaf) =="
# Host reproduction of the P7c device FAIL (exc=8/3, expected
# 7/3): a mini DEX interpreter (instruction lengths and handler
# dispatch from the DEX format spec, not the emitter) executes
# the demo leaf 异常路径(I)I from the built dex for mode 0
# (throw -> catch -> finally: "caught!" = 7) and mode 1
# ("ok!" = 3), counting StringBuilder appends along the real
# handler dispatch. Throw must not inline the finally before
# dispatching, and an inlined finally copy must not be covered
# by its own handlers, or the finally runs twice and the count
# is 8. New packages must simulate 7/3; with
# OLD_P7_BLOCK_*_APK set (first device packages) they must
# simulate 8/3 and FAIL by name (old-fail).
cat > "$WORK/finally-sim.py" <<'PYEOF'
import struct, sys, zipfile

# Mini DEX interpreter for the p7-block demo leaf 异常路径(I)I.
# Instruction lengths and handler dispatch follow the DEX format
# specification (code_item try_item / encoded_catch_handler_list),
# not the emitter. Concrete registers: ints, strings, a
# StringBuilder as a list of appended strings, exception objects
# as ("exc", type-descriptor). Only the opcode subset this leaf
# uses is implemented; anything else fails loudly.

def insn_len(op):
    if op in (0x02, 0x05, 0x08): return 2
    if op in (0x03, 0x06, 0x09): return 3
    if op in (0x13, 0x15, 0x16, 0x19, 0x1a, 0x1c): return 2
    if op in (0x14, 0x17, 0x1b): return 3
    if op == 0x18: return 5
    if 0x1f <= op <= 0x23: return 2
    if op in (0x24, 0x25, 0x26): return 3
    if op == 0x29: return 2
    if op in (0x2a, 0x2b, 0x2c): return 3
    if 0x2d <= op <= 0x3d: return 2
    if 0x44 <= op <= 0x6d: return 2
    if 0x6e <= op <= 0x72: return 3
    if 0x74 <= op <= 0x78: return 3
    if 0x90 <= op <= 0xaf: return 2
    if 0xd0 <= op <= 0xe2: return 2
    return 1

class Dex:
    def __init__(self, data):
        self.d = data
        def u32(o): return struct.unpack_from("<I", data, o)[0]
        self.u32 = u32
        ssz, soff = u32(56), u32(60)
        self.strings = []
        for i in range(ssz):
            o = u32(soff + i * 4)
            # uleb128 utf16 length, then MUTF-8 bytes
            while data[o] & 0x80: o += 1
            o += 1
            end = data.index(b"\x00", o)
            self.strings.append(data[o:end].decode("utf-8", "replace"))
        tsz, toff = u32(64), u32(68)
        self.types = [self.strings[u32(toff + i * 4)] for i in range(tsz)]
        msz, moff = u32(88), u32(92)
        self.methods = []
        for i in range(msz):
            cls, proto, name = struct.unpack_from("<HHI", data, moff + i * 8)
            self.methods.append((self.types[cls], self.strings[name]))
    def uleb(self, o):
        r = s = 0
        while True:
            b = self.d[o]; o += 1
            r |= (b & 0x7f) << s
            if not b & 0x80: return r, o
            s += 7
    def find_method(self, name):
        u32 = self.u32
        csz, coff = u32(96), u32(100)
        for ci in range(csz):
            class_data = u32(coff + ci * 32 + 24)
            if not class_data: continue
            p = class_data
            sf, p = self.uleb(p); inf, p = self.uleb(p)
            dm, p = self.uleb(p); vm, p = self.uleb(p)
            for _ in range(sf + inf):
                _, p = self.uleb(p); _, p = self.uleb(p)
            for count in (dm, vm):
                midx = 0
                for _ in range(count):
                    diff, p = self.uleb(p); midx += diff
                    _, p = self.uleb(p); code, p = self.uleb(p)
                    if code and self.methods[midx][1] == name:
                        return code
        raise AssertionError("method %s not found" % name)
    def code_item(self, code):
        d = self.d
        regs, ins, outs, tries_n = struct.unpack_from("<HHHH", d, code)
        insns_n = self.u32(code + 12)
        insns = list(struct.unpack_from("<%dH" % insns_n, d, code + 16))
        tries = []
        if tries_n:
            toff = code + 16 + insns_n * 2 + (2 if insns_n % 2 else 0)
            hoff = toff + tries_n * 8
            q = hoff
            list_size, q = self.uleb(q)
            handlers = {}
            for _ in range(list_size):
                handlers[q - hoff] = None  # placeholder, filled below
                start_q = q
                # sleb128 count
                shift = cnt = 0
                while True:
                    b = d[q]; q += 1
                    cnt |= (b & 0x7f) << shift; shift += 7
                    if not b & 0x80:
                        if b & 0x40: cnt -= 1 << shift
                        break
                typed = []
                for _ in range(abs(cnt)):
                    tidx, q = self.uleb(q); addr, q = self.uleb(q)
                    typed.append((self.types[tidx], addr))
                catch_all = None
                if cnt <= 0:
                    catch_all, q = self.uleb(q)
                handlers[start_q - hoff] = (typed, catch_all)
            for i in range(tries_n):
                start, count, hoff_i = struct.unpack_from(
                    "<IHH", d, toff + i * 8)
                tries.append((start, start + count, handlers[hoff_i]))
        return regs, ins, insns, tries

def simulate(dex, code, arg):
    regs_n, ins_n, insns, tries = dex.code_item(code)
    regs = [None] * regs_n
    regs[regs_n - ins_n] = arg
    pc = 0
    result = None
    pending_exc = None
    steps = 0
    while True:
        steps += 1
        assert steps < 10000, "simulation did not terminate"
        unit = insns[pc]
        op = unit & 0xff
        a = (unit >> 8) & 0xf
        b = (unit >> 12) & 0xf
        nxt = pc + insn_len(op)
        if op == 0x00:  # nop
            pass
        elif op in (0x01, 0x04, 0x07):  # move* 12x
            regs[a] = regs[b]
        elif op in (0x02, 0x05, 0x08):  # move*/from16
            regs[(unit >> 8) & 0xff] = regs[insns[pc + 1]]
        elif op in (0x03, 0x06, 0x09):  # move*/16
            regs[insns[pc + 1]] = regs[insns[pc + 2]]
        elif op in (0x0a, 0x0b, 0x0c):  # move-result*
            regs[(unit >> 8) & 0xff] = result
        elif op == 0x0d:  # move-exception
            regs[(unit >> 8) & 0xff] = pending_exc
            pending_exc = None
        elif op == 0x0e:
            return None
        elif op in (0x0f, 0x10, 0x11):
            return regs[(unit >> 8) & 0xff]
        elif op == 0x12:  # const/4
            v = b
            if v & 0x8: v -= 16
            regs[a] = v
        elif op == 0x13:  # const/16
            regs[(unit >> 8) & 0xff] = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
        elif op == 0x14:  # const
            regs[(unit >> 8) & 0xff] = struct.unpack_from(
                "<i", struct.pack("<HH", insns[pc + 1], insns[pc + 2]))[0]
        elif op == 0x1a:  # const-string
            regs[(unit >> 8) & 0xff] = dex.strings[insns[pc + 1]]
        elif op == 0x22:  # new-instance
            t = dex.types[insns[pc + 1]]
            if t == "Ljava/lang/StringBuilder;":
                regs[(unit >> 8) & 0xff] = []
            else:
                regs[(unit >> 8) & 0xff] = ("exc", t)
        elif op == 0x27:  # throw
            exc = regs[(unit >> 8) & 0xff]
            assert isinstance(exc, tuple) and exc[0] == "exc", exc
            target = None
            for start, end, (typed, catch_all) in tries:
                if start <= pc < end:
                    for tdesc, addr in typed:
                        if tdesc == exc[1] or tdesc == "Ljava/lang/Throwable;":
                            target = addr; break
                    if target is None and catch_all is not None:
                        target = catch_all
                    break
            if target is None:
                raise AssertionError("uncaught %s at pc %d" % (exc[1], pc))
            pending_exc = exc
            nxt = target
        elif op == 0x28:  # goto
            off = (unit >> 8) & 0xff
            if off & 0x80: off -= 256
            nxt = pc + off
        elif op == 0x29:  # goto/16
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            nxt = pc + off
        elif op == 0x2a:  # goto/32
            off = struct.unpack_from(
                "<i", struct.pack("<HH", insns[pc + 1], insns[pc + 2]))[0]
            nxt = pc + off
        elif 0x32 <= op <= 0x37:  # if-test
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            x, y = regs[a], regs[b]
            take = {0x32: x == y, 0x33: x != y, 0x34: x < y,
                    0x35: x >= y, 0x36: x > y, 0x37: x <= y}[op]
            if take: nxt = pc + off
        elif 0x38 <= op <= 0x3d:  # if-testz
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            x = regs[(unit >> 8) & 0xff]
            take = {0x38: not x, 0x39: bool(x), 0x3a: x is not None and x < 0,
                    0x3b: x is not None and x >= 0,
                    0x3c: x is not None and x > 0,
                    0x3d: x is not None and x <= 0}[op]
            if take: nxt = pc + off
        elif 0x6e <= op <= 0x72 or 0x74 <= op <= 0x78:  # invoke*
            midx = insns[pc + 1]
            cls, mname = dex.methods[midx]
            if op >= 0x74:  # range
                count = (unit >> 8) & 0xff
                args = regs[insns[pc + 2]:insns[pc + 2] + count]
            else:
                count = b
                nib = insns[pc + 2]
                argregs = [nib & 0xf, (nib >> 4) & 0xf, (nib >> 8) & 0xf,
                           (nib >> 12) & 0xf, a][:count]
                args = [regs[r] for r in argregs]
            if mname == "<init>":
                result = None
            elif cls == "Ljava/lang/StringBuilder;" and mname == "append":
                args[0].append(args[1])
                result = args[0]
            elif cls == "Ljava/lang/StringBuilder;" and mname == "length":
                result = sum(len(s) for s in args[0])
            else:
                raise AssertionError("unmodelled invoke %s.%s" % (cls, mname))
        else:
            raise AssertionError("unmodelled opcode %#04x at pc %d" % (op, pc))
        pc = nxt

expected = (int(sys.argv[1]), int(sys.argv[2]))
for path in sys.argv[3:]:
    z = zipfile.ZipFile(path)
    dex = Dex(z.read("classes.dex"))
    code = dex.find_method("异常路径")
    got = (simulate(dex, code, 0), simulate(dex, code, 1))
    assert got == expected, (path, "exc simulation", got, expected)
    print("%s exc simulation %d/%d" % (path, got[0], got[1]))
PYEOF
python3 "$WORK/finally-sim.py" 7 3 \
    "$WORK/p7-block-activity.apk" "$WORK/p7-block-native.apk" \
    || fail "finally exactly-once simulation (new packages)"
pass "finally runs exactly once on catch/normal paths (new-pass)"
for old_var in OLD_P7_BLOCK_ACTIVITY_APK OLD_P7_BLOCK_NATIVE_APK; do
    eval "old_apk=\${$old_var:-}"
    if [ -n "$old_apk" ]; then
        python3 "$WORK/finally-sim.py" 8 3 "$old_apk" \
            || fail "old block APK ($old_var) does not reproduce exc=8/3"
        pass "old block APK finally double-run exc=8/3 ($old_var, old-fail)"
    fi
done

echo "== old-fail / new-pass =="
if "$ASTER" build-t-apk --carrier activity \
        --package com.example.p7block --label P7c块演示 \
        --so-name p7block --no-peer-auto \
        examples/p7-block-demo/main.t \
        -o "$WORK/noauto.apk" >"$WORK/noauto.log" 2>&1; then
    fail "--no-peer-auto demo unexpectedly builds"
fi
grep -q "unresolved external 'code'" "$WORK/noauto.log" \
    || { cat "$WORK/noauto.log" >&2; fail "--no-peer-auto failure shape"; }
pass "--no-peer-auto fails closed (rollback leg)"
# Try-handler mutant: flip the first move-exception (0x0d) in a
# peer method to move-result-object (0x0c), fix dex header
# SHA-1/Adler32, rezip; verifier must FAIL it by name on the
# try handler shape check.
python3 - "$WORK/p7-block-activity.apk" "$WORK/mutant.apk" <<'PYEOF' \
    || fail "mutant construction"
import hashlib, struct, sys, zipfile, zlib
src, dst = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
dex = bytearray(zin.read("classes.dex"))
# Find a move-exception at a handler: scan code items via the
# try tables is overkill; the first 0x0d opcode byte at an even
# code-unit boundary inside a peer class method is located by
# walking class_data like check-p7b's mutant does for release().
def u32(o): return struct.unpack_from("<I", dex, o)[0]
def u16(o): return struct.unpack_from("<H", dex, o)[0]
class_size, class_off = u32(96), u32(100)
def uleb(o):
    r = s = 0
    while True:
        b = dex[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7
found = None
for ci in range(class_size):
    class_data = u32(class_off + ci * 32 + 24)
    if not class_data: continue
    p = class_data
    sf, p = uleb(p); inf, p = uleb(p); dm, p = uleb(p); vm, p = uleb(p)
    for _ in range(sf + inf):
        _, p = uleb(p); _, p = uleb(p)
    for count in (dm, vm):
        for _ in range(count):
            _, p = uleb(p); _, p = uleb(p); code, p = uleb(p)
            if not code: continue
            tries = u16(code + 6)
            if not tries: continue
            insns = u32(code + 12)
            tries_off = code + 16 + insns * 2
            if insns % 2: tries_off += 2
            handlers_off = tries_off + tries * 8
            # Parse encoded_catch_handler_list for handler addrs.
            q = handlers_off
            list_size, q = uleb(q)
            addrs = []
            for _ in range(list_size):
                # sleb128 count
                shift = 0; cnt = 0
                while True:
                    b = dex[q]; q += 1
                    cnt |= (b & 0x7f) << shift; shift += 7
                    if not b & 0x80:
                        if b & 0x40: cnt -= 1 << shift
                        break
                for _ in range(abs(cnt)):
                    _, q = uleb(q); addr, q = uleb(q)
                    addrs.append(addr)
                if cnt <= 0:
                    addr, q = uleb(q)
                    addrs.append(addr)
            for addr in addrs:
                at = code + 16 + addr * 2
                if dex[at] == 0x0d:
                    found = at
                    break
            if found: break
        if found: break
    if found: break
assert found, "no move-exception in a try-carrying method"
dex[found] = 0x0c
dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
struct.pack_into("<I", dex, 8, zlib.adler32(bytes(dex[12:])) & 0xffffffff)
zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
for item in zin.infolist():
    data = bytes(dex) if item.filename == "classes.dex" \
        else zin.read(item.filename)
    zout.writestr(item, data)
zout.close()
print("mutant written")
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant.apk" \
        >"$WORK/mutant-verify.out" 2>&1; then
    fail "try-handler mutant unexpectedly passes verifier"
fi
grep -q "FAIL .*try handler shape: catch handler at .* does not start with move-exception" \
    "$WORK/mutant-verify.out" \
    || { cat "$WORK/mutant-verify.out" >&2; \
         fail "mutant failure is not named try handler shape"; }
pass "try-handler mutant fails by name (old-fail)"
grep -q "PASS .*try handler shape" "$WORK/verify-activity.out" \
    || fail "new demo try handler shape check missing"
pass "new demo passes try handler shape (new-pass)"
# Class-ordering mutant: point the first class_def's
# superclass_idx at a class defined later in the same dex;
# verifier must FAIL it by name (DEX class definition ordering;
# dexdump rejects such a dex). Peer descriptors carry a
# hierarchy-depth prefix so real packages never trip this.
python3 - "$WORK/p7-block-activity.apk" "$WORK/mutant-order.apk" <<'PYEOF' \
    || fail "order mutant construction"
import hashlib, struct, sys, zipfile, zlib
src, dst = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
dex = bytearray(zin.read("classes.dex"))
def u32(o): return struct.unpack_from("<I", dex, o)[0]
class_size, class_off = u32(96), u32(100)
assert class_size >= 2, "need at least two class_defs"
later = u32(class_off + 32)
struct.pack_into("<I", dex, class_off + 8, later)
dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
struct.pack_into("<I", dex, 8, zlib.adler32(bytes(dex[12:])) & 0xffffffff)
zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
for item in zin.infolist():
    data = bytes(dex) if item.filename == "classes.dex" \
        else zin.read(item.filename)
    zout.writestr(item, data)
zout.close()
print("order mutant written")
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant-order.apk" \
        >"$WORK/mutant-order-verify.out" 2>&1; then
    fail "class-ordering mutant unexpectedly passes verifier"
fi
grep -q "superclass defined after subclass" \
    "$WORK/mutant-order-verify.out" \
    || { cat "$WORK/mutant-order-verify.out" >&2; \
         fail "order mutant failure is not named"; }
pass "class-ordering mutant fails by name (old-fail)"
# Abstract+native mutant: rewrite one public native peer method's
# access_flags uleb128 (0x101 -> 0x501, same encoded length);
# verifier must FAIL it by name (DEX abstract-method flag rules;
# dexdump rejects abstract+native).
python3 - "$WORK/p7-block-activity.apk" "$WORK/mutant-abstract.apk" <<'PYEOF' \
    || fail "abstract mutant construction"
import hashlib, struct, sys, zipfile, zlib
src, dst = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
dex = bytearray(zin.read("classes.dex"))
def u32(o): return struct.unpack_from("<I", dex, o)[0]
class_size, class_off = u32(96), u32(100)
def uleb(o):
    r = s = 0
    while True:
        b = dex[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7
found = None
for ci in range(class_size):
    class_data = u32(class_off + ci * 32 + 24)
    if not class_data: continue
    p = class_data
    sf, p = uleb(p); inf, p = uleb(p); dm, p = uleb(p); vm, p = uleb(p)
    for _ in range(sf + inf):
        _, p = uleb(p); _, p = uleb(p)
    for count in (dm, vm):
        for _ in range(count):
            _, p = uleb(p)
            access_at = p
            access, p = uleb(p)
            _, p = uleb(p)
            if access == 0x101:
                found = access_at
                break
        if found: break
    if found: break
assert found, "no public native method to mutate"
dex[found] = 0x81
dex[found + 1] = 0x0a  # uleb128 0x501 = public|native|abstract
dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
struct.pack_into("<I", dex, 8, zlib.adler32(bytes(dex[12:])) & 0xffffffff)
zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
for item in zin.infolist():
    data = bytes(dex) if item.filename == "classes.dex" \
        else zin.read(item.filename)
    zout.writestr(item, data)
zout.close()
print("abstract mutant written")
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant-abstract.apk" \
        >"$WORK/mutant-abstract-verify.out" 2>&1; then
    fail "abstract+native mutant unexpectedly passes verifier"
fi
grep -q "abstract method .* has disallowed access flags" \
    "$WORK/mutant-abstract-verify.out" \
    || { cat "$WORK/mutant-abstract-verify.out" >&2; \
         fail "abstract mutant failure is not named"; }
pass "abstract+native mutant fails by name (old-fail)"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7block --label P7c块演示 \
            --so-name p7block \
            examples/p7-block-demo/main.t \
            -o "$WORK/old-block.apk" >"$WORK/old-block.log" 2>&1; then
        fail "block demo unexpectedly builds on pre-P7c binary"
    fi
    pass "block demo fails on pre-P7c binary"
fi
echo "check-p7c: all PASS"
