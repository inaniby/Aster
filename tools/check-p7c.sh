#!/bin/sh
# P7c check: @code method/property block degradation (TJ AST ->
# DEX method bodies with control flow: for/enhanced-for/while/
# switch/try-catch-finally/synchronized, locals with scope reuse).
#   1. 77-file program: @code block leaves degraded >= 615
#      of 756, code-placeholder-external ceiling 904
#      (P7b 1,521; monotonic downward only), single-line leaves
#      still >= 1,636 of 1,845 (no P7b regression), remaining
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
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary), P7_DEMO_OUT (optional
# directory to copy the demo APKs into for device handoff).
set -eu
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
        src/backend-dex/carrier.cpp src/backend-dex/peer.cpp src/backend-dex/tj_lower.cpp \
        src/binding/zip_reader.cpp \
        src/binding/class_file.cpp src/binding/archive.cpp \
        src/binding/binding_table.cpp src/binding/d8_convert.cpp \
        src/binding/sha256.cpp src/manifest/xml.cpp \
        src/manifest/axml.cpp src/manifest/manifest.cpp \
        src/manifest/aar_manifest.cpp src/verify/apk_dex_verify.cpp \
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
assert total == 1845, total
assert degraded >= 1638, degraded
assert block_total == 756, block_total
assert block_degraded >= 615, block_degraded
assert placeholder <= 904, placeholder
assert degraded_ext >= 2286, degraded_ext
cm = re.search(r"^code-block-categories (.*)$", text, re.M)
assert cm, "block categories line missing"
cats = dict((k, int(v)) for k, v in
            re.findall(r"([\w-]+)=(\d+)", cm.group(1)))
ceilings = {
    "anon-class": 35, "conversion": 4, "event-body": 2,
    "fragment": 11, "lambda": 2, "mixed-body": 44,
    "signature": 1, "unresolved-field": 8,
    "unresolved-method": 9, "unresolved-name": 7,
    "unresolved-type": 18,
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
