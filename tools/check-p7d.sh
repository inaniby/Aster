#!/bin/sh
# P7d check: class-level @code member injection + anonymous
# classes / lambda desugaring.
#   1. 77-file program: @code members injected >= 642 of 700
#      (691 binding:code-member records + 9 class-level
#      statements), remaining members classified by category
#      with per-category ceilings (sum = total - injected),
#      anonymous classes >= 80, lambda classes >= 4,
#      code-placeholder-external ceiling 574 (P7c 904; monotonic
#      downward only), single-line leaves >= 1,639/1,845 and
#      block leaves >= 649/756 (no P7b/P7c regression).
#   2. Member demo (examples/p7-member-demo) dual-carrier APKs
#      （安卓窗口/安卓原生窗口） with NO --peer-class: members
#      injected 23/23, anon-classes=2, lambda-classes=1, build,
#      verify-t-apk --expect-peer for the three peers, dexdump
#      cross-check (nested $Inner/$Greeter/$Kind, anonymous $1..
#      $3, <clinit>, enum values/valueOf, constructor chain
#      invoke-direct this(10)). Device result NOT claimed;
#      screen criterion is TD-P7D PASS (see demo).
#   3. Old-fail/new-pass: --no-peer-auto demo build must FAIL;
#      mutant APKs whose <clinit> loses its static flag and
#      whose <init> gains a static flag must FAIL verify by
#      name on the constructor/clinit shape check while the new
#      demo PASSes; with ASTER_OLD set (pre-P7d binary) the demo
#      build must fail.
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary), P7_DEMO_OUT (optional
# directory to copy the demo APKs into for device handoff).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7d.XXXXXX")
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

echo "== 77-file program member injection counts =="
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program $PROGRAM62 $AN15 \
    > "$WORK/program77.out" 2>&1 \
    || { cat "$WORK/program77.out" >&2; fail "lower-t --program 77"; }
head -4 "$WORK/program77.out"
python3 - "$WORK/program77.out" <<'PYEOF' || fail "member injection count assertions"
import re, sys
text = open(sys.argv[1]).read()
m = re.search(r"code-placeholder-external=(\d+).*?"
              r"code-degraded=(\d+)/(\d+) code-degraded-external=(\d+) "
              r"code-block-degraded=(\d+)/(\d+) "
              r"code-member-injected=(\d+)/(\d+) "
              r"anon-classes=(\d+) lambda-classes=(\d+)", text)
assert m, "degradation counts missing"
(placeholder, degraded, total, degraded_ext,
 block_degraded, block_total, member_injected, member_total,
 anon_classes, lambda_classes) = map(int, m.groups())
assert total == 1845, total
assert degraded >= 1639, degraded
assert block_total == 756, block_total
assert block_degraded >= 649, block_degraded
assert placeholder <= 574, placeholder
assert degraded_ext >= 2616, degraded_ext
assert member_total == 700, member_total
assert member_injected >= 642, member_injected
assert anon_classes >= 80, anon_classes
assert lambda_classes >= 4, lambda_classes
cm = re.search(r"^code-member-categories (.*)$", text, re.M)
assert cm, "member categories line missing"
cats = dict((k, int(v)) for k, v in
            re.findall(r"([\w-]+)=(\d+)", cm.group(1)))
ceilings = {
    "class-level-statement": 9, "conversion": 1, "hash-ref": 13,
    "missing-return": 2, "register-overflow": 2,
    "unresolved-field": 8, "unresolved-method": 4,
    "unresolved-name": 6, "unresolved-type": 13,
}
for k, v in cats.items():
    assert k in ceilings, ("unknown member category", k, v)
    assert v <= ceilings[k], (k, v, ceilings[k])
assert sum(cats.values()) == member_total - member_injected, \
    (cats, member_injected, member_total)
print("member injected %d/%d anon %d lambda %d placeholder %d "
      "member categories %s" % (member_injected, member_total,
                                anon_classes, lambda_classes,
                                placeholder, cats))
PYEOF
pass "77-file member injection counts"

echo "== member demo dual-carrier APKs (on-demand peers) =="
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7member --label P7d成员演示 \
        --so-name p7member \
        examples/p7-member-demo/main.t \
        -o "$WORK/p7-member-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "member demo $carrier build"; }
    grep -q "@code members injected 23/23 anon-classes=2 lambda-classes=1" \
        "$WORK/apk-$carrier.log" || fail "demo members not 23/23 injected"
    peer1=$(sed -n 's/.*peer 成员盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer2=$(sed -n 's/.*peer 基盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer3=$(sed -n 's/.*peer 子盒 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    [ -n "$peer1" ] && [ -n "$peer2" ] && [ -n "$peer3" ] \
        || fail "demo peers not generated"
    echo "peers: $peer1 $peer2 $peer3"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        --expect-peer "$peer1" --expect-peer "$peer2" \
        --expect-peer "$peer3" \
        "$WORK/p7-member-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "member demo $carrier verify"; }
    grep -q "PASS peer\[$peer1\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer1 shape check missing"
    grep -q "PASS .*class_defs/class_data" "$WORK/verify-$carrier.out" \
        || fail "class_defs/class_data check missing"
    grep -q "PASS .*return types" "$WORK/verify-$carrier.out" \
        || fail "return types check missing"
    grep -q "PASS .*register types" "$WORK/verify-$carrier.out" \
        || fail "register types check missing"
    grep -q "PASS .*field-access types" "$WORK/verify-$carrier.out" \
        || fail "field-access types check missing"
    echo "p7-member-$carrier.apk $(sha256sum "$WORK/p7-member-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-member-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-member-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "member demo dual-carrier build + verify --expect-peer"

echo "== dexdump cross-check (external tool) =="
DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-member-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    for needle in '$Inner;' '$Greeter;' '$Kind;' '$1;' '$2;' '$3;' \
                  '<clinit>' 'values:' 'valueOf:' \
                  'Ljava/util/concurrent/Callable;' \
                  'Ljava/util/function/IntSupplier;'; do
        grep -qF "$needle" "$WORK/dexdump.txt" \
            || fail "dexdump: $needle missing"
    done
    # Constructor chain: 成员盒() delegates this(10) via
    # invoke-direct to its own <init>(I)V.
    grep -q "invoke-direct.*<init>:(I)V" "$WORK/dexdump.txt" \
        || fail "dexdump: constructor chain invoke-direct missing"
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== FAIL actual-values strings =="
python3 - "$WORK/p7-member-activity.apk" "$WORK/p7-member-native.apk" <<'PYEOF' \
    || fail "FAIL actual-values strings in new packages"
import sys, zipfile
for path in sys.argv[1:]:
    z = zipfile.ZipFile(path)
    so = [n for n in z.namelist() if n.endswith(".so")][0]
    data = z.read(so)
    for needle in (b"TD-P7D FAIL score=", b"TD-P7D PASS score=",
                   b" total=26 compute=58 static=7 child=42 base=10"):
        assert needle in data, (path, needle)
print("new packages carry PASS/FAIL actual-values format")
PYEOF
pass "FAIL actual-values strings present (new-pass)"

echo "== old-fail / new-pass =="
if "$ASTER" build-t-apk --carrier activity \
        --package com.example.p7member --label P7d成员演示 \
        --so-name p7member --no-peer-auto \
        examples/p7-member-demo/main.t \
        -o "$WORK/noauto.apk" >"$WORK/noauto.log" 2>&1; then
    fail "--no-peer-auto demo unexpectedly builds"
fi
grep -q "unresolved external" "$WORK/noauto.log" \
    || { cat "$WORK/noauto.log" >&2; fail "--no-peer-auto failure shape"; }
pass "--no-peer-auto fails closed (rollback leg)"
# Constructor/clinit shape mutants: rewrite one <clinit> access
# flags uleb128 dropping ACC_STATIC (0x10008 -> 0x10000, same
# encoded length) and one <init> gaining ACC_STATIC
# (0x10001 -> 0x10009); verifier must FAIL each by name (DEX
# constructor shape rules; ART rejects both at class load).
python3 - "$WORK/p7-member-activity.apk" "$WORK" <<'PYEOF' \
    || fail "mutant construction"
import hashlib, struct, sys, zipfile, zlib
src, work = sys.argv[1], sys.argv[2]
zin = zipfile.ZipFile(src)
dex0 = zin.read("classes.dex")
def u32(dex, o): return struct.unpack_from("<I", dex, o)[0]
def uleb(dex, o):
    r = s = 0
    while True:
        b = dex[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7
# method_ids: class_idx u16, proto_idx u16, name_idx u32.
# string_ids: u32 offsets to uleb len + MUTF-8.
def string_at(dex, idx):
    off = u32(dex, u32(dex, 60) + idx * 4)
    _, p = uleb(dex, off)
    end = dex.index(b"\x00", p)
    return dex[p:end].decode("utf-8", "replace")
def method_name(dex, idx):
    name_idx = u32(dex, u32(dex, 92) + idx * 8 + 4)
    return string_at(dex, name_idx)
def find_access(dex, want_name, want_access):
    class_size, class_off = u32(dex, 96), u32(dex, 100)
    for ci in range(class_size):
        class_data = u32(dex, class_off + ci * 32 + 24)
        if not class_data: continue
        p = class_data
        sf, p = uleb(dex, p); inf, p = uleb(dex, p)
        dm, p = uleb(dex, p); vm, p = uleb(dex, p)
        for _ in range(sf + inf):
            _, p = uleb(dex, p); _, p = uleb(dex, p)
        for count in (dm, vm):
            idx = 0
            for _ in range(count):
                diff, p = uleb(dex, p)
                idx += diff
                access_at = p
                access, p = uleb(dex, p)
                _, p = uleb(dex, p)
                if (method_name(dex, idx) == want_name and
                        access == want_access):
                    return access_at
    return None
def write_mutant(dst, want_name, want_access, new_access):
    dex = bytearray(dex0)
    at = find_access(dex, want_name, want_access)
    assert at is not None, (want_name, hex(want_access))
    # Rewrite uleb128 in place; encoded length must not change.
    enc = []
    v = new_access
    while True:
        b = v & 0x7f; v >>= 7
        if v: enc.append(b | 0x80)
        else: enc.append(b); break
    _, end = uleb(dex, at)
    assert len(enc) == end - at, (enc, end - at)
    dex[at:end] = bytes(enc)
    dex[12:32] = hashlib.sha1(bytes(dex[32:])).digest()
    struct.pack_into("<I", dex, 8,
                     zlib.adler32(bytes(dex[12:])) & 0xffffffff)
    zout = zipfile.ZipFile(dst, "w", zipfile.ZIP_DEFLATED)
    for item in zin.infolist():
        data = bytes(dex) if item.filename == "classes.dex" \
            else zin.read(item.filename)
        zout.writestr(item, data)
    zout.close()
    print("mutant written", dst)
# <clinit> public? no: static|constructor = 0x10008 -> 0x10000.
write_mutant(work + "/mutant-clinit.apk", "<clinit>", 0x10008, 0x10000)
# <init> public|constructor = 0x10001 -> static added 0x10009.
write_mutant(work + "/mutant-init.apk", "<init>", 0x10001, 0x10009)
PYEOF
if "$ASTER" verify-t-apk "$WORK/mutant-clinit.apk" \
        >"$WORK/mutant-clinit-verify.out" 2>&1; then
    fail "clinit mutant unexpectedly passes verifier"
fi
grep -q "<clinit> is not static" "$WORK/mutant-clinit-verify.out" \
    || { cat "$WORK/mutant-clinit-verify.out" >&2; \
         fail "clinit mutant failure is not named"; }
pass "clinit-not-static mutant fails by name (old-fail)"
if "$ASTER" verify-t-apk "$WORK/mutant-init.apk" \
        >"$WORK/mutant-init-verify.out" 2>&1; then
    fail "init mutant unexpectedly passes verifier"
fi
grep -q "<init> has disallowed access flags" \
    "$WORK/mutant-init-verify.out" \
    || { cat "$WORK/mutant-init-verify.out" >&2; \
         fail "init mutant failure is not named"; }
pass "init-static mutant fails by name (old-fail)"
grep -q "PASS .*class_defs/class_data" "$WORK/verify-activity.out" \
    || fail "new demo class_defs/class_data check missing"
pass "new demo passes constructor/clinit shape (new-pass)"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7member --label P7d成员演示 \
            --so-name p7member \
            examples/p7-member-demo/main.t \
            -o "$WORK/old-member.apk" >"$WORK/old-member.log" 2>&1; then
        fail "member demo unexpectedly builds on pre-P7d binary"
    fi
    pass "member demo fails on pre-P7d binary"
fi
echo "check-p7d: all PASS"
