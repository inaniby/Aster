#!/bin/sh
# P7a check: name/type resolution coverage probe (S4-AT-42) +
# DEX peer skeleton (S4-AT-30/31/32/33).
#   1. Probe (tools/p7-probe.py) over all 79 stdlib-t files /
#      3,005 Java leaves against android.jar + 依赖库: exact
#      scan counts, zero wildcard conflicts, unresolved-type and
#      receiver-unknown ceilings at the P7a measured baseline
#      (monotonic: later segments may only improve these).
#   2. Placeholder baseline: 77-file program code-placeholder
#      external count ceiling 200 (P7a baseline 3,190; P7b/P7c
#      leaf degradation and P7d member injection lowered it;
#      monotonic:
#      later segments may only lower it further).
#   3. Peer demo (examples/p7-peer-demo) dual-carrier APKs
#      （安卓窗口/安卓原生窗口） with --peer-class 计数器
#      --peer-class 消息处理器: build, verify-t-apk with
#      --expect-peer for both peer classes (shape +
#      RegisterNatives strings), dexdump cross-check when the
#      workspace dexdump is present. Device result NOT claimed;
#      screen criterion is TD-P7A PASS score=613 (P7b device fix:
#      the accessor round-trip now restores the original field
#      value instead of leaving its probe 40 behind, so the
#      forwarded sum is 2+2+2=6, not 42+42+42=126; see
#      check-p7b score simulation).
#   4. Old-fail/new-pass: with ASTER_OLD set (pre-P7a binary),
#      the demo build must fail there (--peer-class unknown /
#      运行Peer自检 has no primitive), and verify --expect-peer
#      on a peerless APK must FAIL while the new demo PASSes.
#      With OLD_P7_PEER_ACTIVITY_APK / OLD_P7_PEER_NATIVE_APK set
#      (the first device packages, whose peer release/finalize
#      wrote mNativeHandle:J with iput-object 0x5b instead of
#      iput-wide 0x5a), verify-t-apk must FAIL them by name on
#      the field-access types check while the new demo PASSes.
#      With OLD2_P7_PEER_ACTIVITY_APK / OLD2_P7_PEER_NATIVE_APK
#      set (the second device packages, whose peer release/
#      finalize tested the wide mNativeHandle pair with if-eqz
#      on its low half instead of cmp-long), verify-t-apk must
#      FAIL them by name on the register types check.
# Env: ASTER (default build/aster; built under flock if missing),
# ASTER_OLD (optional pre-segment binary), P7_DEMO_OUT (optional
# directory to copy the demo APKs into for device handoff),
# OLD_P7_PEER_ACTIVITY_APK / OLD_P7_PEER_NATIVE_APK and
# OLD2_P7_PEER_ACTIVITY_APK / OLD2_P7_PEER_NATIVE_APK (optional
# pre-fix device packages for the old-fail legs).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-p7a.XXXXXX")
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

echo "== coverage probe (3,005 leaves) =="
python3 tools/p7-probe.py --json "$WORK/probe.json" > "$WORK/probe.txt" \
    || fail "probe run"
cat "$WORK/probe.txt"
python3 - "$WORK/probe.json" <<'PYEOF' || fail "probe baseline assertions"
import json, sys
r = json.load(open(sys.argv[1]))
scan, c = r["scan"], r["counts"]
assert scan["files"] == 79, scan
assert scan["leaves_total"] == 3005, scan
assert scan["leaves_block"] == 1014 and scan["leaves_line"] == 1991
assert scan["ann_导入Java"] == 452
assert scan["ann_导入Java_wildcard"] == 198
assert scan["ann_指代类"] == 160
assert r["index"]["android_jar_classes"] == 5981
# Design assumption (P7-DESIGN §6.1/6.2): wildcard ambiguity is
# not a blocker and name resolution covers the leaves.
assert c.get("type_conflict", 0) == 0, c
assert c["type_unresolved"] <= 94, c
assert c["type_resolved"] >= 3623, c
assert c["call_resolved"] >= 4200, c
assert c["call_receiver_unknown"] <= 734, c
assert c["call_peer_resolved"] >= 870, c
assert c["ctor_resolved"] >= 787, c
assert r["leaf_outcomes"]["leaf_clean"] >= 2247, r["leaf_outcomes"]
print("probe baseline assertions ok")
PYEOF
pass "coverage probe"

echo "== placeholder baseline (77-file program) =="
# Program file list is check-p6-an.sh's PROGRAM77; reuse it by
# extracting the two variables so the lists cannot drift.
PROGRAM62=$(sed -n 's/^PROGRAM62="\(.*\)"$/\1/p' tools/check-p6-an.sh)
AN15=$(sed -n 's/^AN15="\(.*\)"$/\1/p' tools/check-p6-an.sh)
[ -n "$PROGRAM62" ] && [ -n "$AN15" ] || fail "program list extraction"
# shellcheck disable=SC2086
"$ASTER" lower-t --program --dump $PROGRAM62 $AN15 \
    > "$WORK/program77.dump" 2>&1 \
    || { cat "$WORK/program77.dump" >&2; fail "lower-t --program 77"; }
head -1 "$WORK/program77.dump"
grep -q "files=77" "$WORK/program77.dump" || fail "77 files"
placeholder=$(sed -n 's/.*code-placeholder-external=\([0-9]*\).*/\1/p' \
    "$WORK/program77.dump" | head -1)
echo "code-placeholder-external=$placeholder (ceiling 5 (placeholder-clear; 13 at P7g, 145 at P7f); P7e 148, P7a baseline 3190)"
[ -n "$placeholder" ] || fail "placeholder count missing"
[ "$placeholder" -le 5 ] \
    || fail "placeholder count $placeholder above ceiling 5 (placeholder-clear; 13 at P7g, 145 at P7f)"
pass "placeholder baseline"

echo "== peer demo dual-carrier APKs =="
# Peer binary names are package/p/P<hex of .t class name>;
# read them from the build log instead of hardcoding hex.
for carrier in activity native; do
    if [ "$carrier" = activity ]; then
        hal_target=android-activity-aarch64
    else
        hal_target=android-native-aarch64
    fi
    "$ASTER" build-t-apk --carrier "$carrier" \
        --package com.example.p7peer --label P7aPeer演示 \
        --so-name p7peer \
        --peer-class 计数器 --peer-class 消息处理器 \
        examples/p7-peer-demo/main.t \
        -o "$WORK/p7-peer-$carrier.apk" >"$WORK/apk-$carrier.log" 2>&1 \
        || { cat "$WORK/apk-$carrier.log" >&2; fail "peer demo $carrier build"; }
    grep -q "peer 计数器 -> com/example/p7peer/p/P" \
        "$WORK/apk-$carrier.log" || fail "peer 计数器 not generated"
    grep -q "peer 消息处理器 -> com/example/p7peer/p/P" \
        "$WORK/apk-$carrier.log" || fail "peer 消息处理器 not generated"
    grep -q "extends android/os/Handler" "$WORK/apk-$carrier.log" \
        || fail "peer 消息处理器 superclass is not Handler"
    peer1=$(sed -n 's/.*peer 计数器 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    peer2=$(sed -n 's/.*peer 消息处理器 -> \([^ ]*\).*/\1/p' \
        "$WORK/apk-$carrier.log" | head -1)
    echo "peers: $peer1 $peer2"
    "$ASTER" verify-t-apk --hal-target "$hal_target" \
        --hal-manifest "targets/$hal_target.mk" \
        --expect-peer "$peer1" --expect-peer "$peer2" \
        "$WORK/p7-peer-$carrier.apk" >"$WORK/verify-$carrier.out" \
        || { cat "$WORK/verify-$carrier.out" >&2; fail "peer demo $carrier verify"; }
    grep -q "PASS peer\[$peer1\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer1 shape check missing"
    grep -q "PASS peer\[$peer2\] shape" "$WORK/verify-$carrier.out" \
        || fail "peer2 shape check missing"
    grep -q "PASS peer\[$peer1\] RegisterNatives strings" \
        "$WORK/verify-$carrier.out" || fail "peer1 registration check"
    grep -q "PASS peer\[$peer2\] RegisterNatives strings" \
        "$WORK/verify-$carrier.out" || fail "peer2 registration check"
    echo "p7-peer-$carrier.apk $(sha256sum "$WORK/p7-peer-$carrier.apk" | cut -d' ' -f1) $(wc -c < "$WORK/p7-peer-$carrier.apk") bytes"
    if [ -n "${P7_DEMO_OUT:-}" ]; then
        mkdir -p "$P7_DEMO_OUT"
        cp "$WORK/p7-peer-$carrier.apk" "$P7_DEMO_OUT/"
    fi
done
pass "peer demo dual-carrier build + verify --expect-peer"

echo "== dexdump cross-check (external tool) =="
DEXDUMP="$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"
if [ -x "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/p7-peer-activity.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    grep -q "mNativeHandle" "$WORK/dexdump.txt" \
        || fail "dexdump: mNativeHandle missing"
    grep -q "nativeRelease" "$WORK/dexdump.txt" \
        || fail "dexdump: nativeRelease missing"
    grep -q "Landroid/os/Handler;" "$WORK/dexdump.txt" \
        || fail "dexdump: Handler superclass missing"
    grep -q "release:()V" "$WORK/dexdump.txt" \
        || fail "dexdump: release method missing"
    grep -q "iput-wide.*mNativeHandle:J" "$WORK/dexdump.txt" \
        || fail "dexdump: iput-wide mNativeHandle:J missing"
    if grep -q "iput-object.*mNativeHandle:J" "$WORK/dexdump.txt"; then
        fail "dexdump: iput-object on mNativeHandle:J (pre-fix opcode)"
    fi
    grep -q "cmp-long" "$WORK/dexdump.txt" \
        || fail "dexdump: cmp-long handle zero test missing"
    if grep -q "if-eqz v0," "$WORK/dexdump.txt"; then
        fail "dexdump: if-eqz on wide handle low half (pre-fix test)"
    fi
    pass "dexdump cross-check"
else
    echo "SKIP: dexdump not present at $DEXDUMP"
fi

echo "== old-fail / new-pass =="
# Peerless APK (greeting) must FAIL --expect-peer with the new
# verifier: the peer shape check is not vacuous.
"$ASTER" build-t-apk --carrier activity \
    --package com.example.p7peer --label P7aPeer演示 \
    --so-name p7peer examples/t-greeting/main.t \
    -o "$WORK/peerless.apk" >"$WORK/peerless.log" 2>&1 \
    || { cat "$WORK/peerless.log" >&2; fail "peerless build"; }
peer1=$(sed -n 's/.*peer 计数器 -> \([^ ]*\).*/\1/p' \
    "$WORK/apk-activity.log" | head -1)
if "$ASTER" verify-t-apk --expect-peer "$peer1" \
        "$WORK/peerless.apk" >"$WORK/peerless-verify.out" 2>&1; then
    fail "peerless APK unexpectedly passes --expect-peer"
fi
grep -q "FAIL peer\[$peer1\] shape" "$WORK/peerless-verify.out" \
    || fail "peerless failure is not the peer shape check"
pass "peerless APK fails --expect-peer (old shape)"
# Old-fail leg: the first P7a device packages wrote
# mNativeHandle:J with iput-object (0x5b) instead of iput-wide
# (0x5a); the field-access types check must FAIL them by name.
for old_var in OLD_P7_PEER_ACTIVITY_APK OLD_P7_PEER_NATIVE_APK; do
    eval "old_apk=\${$old_var:-}"
    if [ -n "$old_apk" ]; then
        if "$ASTER" verify-t-apk "$old_apk" \
                >"$WORK/verify-old-peer.out" 2>&1; then
            fail "old peer APK ($old_var) unexpectedly passes verifier"
        fi
        grep -q "FAIL .*field-access types: iput-object (0x0000005b) on J field .*mNativeHandle:J" \
            "$WORK/verify-old-peer.out" \
            || { cat "$WORK/verify-old-peer.out" >&2; \
                 fail "old peer APK ($old_var) field-access failure not named"; }
        pass "old peer APK ($old_var) fails field-access types (old-fail)"
    fi
done
grep -q "PASS .*field-access types" "$WORK/verify-activity.out" \
    || fail "new demo field-access types check missing"
pass "new demo passes field-access types (new-pass)"
# Old-fail leg 2: the second P7a device packages tested the
# wide mNativeHandle pair with if-eqz on its low half; the
# register types check must FAIL them by name.
for old_var in OLD2_P7_PEER_ACTIVITY_APK OLD2_P7_PEER_NATIVE_APK; do
    eval "old_apk=\${$old_var:-}"
    if [ -n "$old_apk" ]; then
        if "$ASTER" verify-t-apk "$old_apk" \
                >"$WORK/verify-old2-peer.out" 2>&1; then
            fail "old2 peer APK ($old_var) unexpectedly passes verifier"
        fi
        grep -q "FAIL .*register types: if-eqz (0x00000038) reads wide register v0" \
            "$WORK/verify-old2-peer.out" \
            || { cat "$WORK/verify-old2-peer.out" >&2; \
                 fail "old2 peer APK ($old_var) register-types failure not named"; }
        pass "old2 peer APK ($old_var) fails register types (old-fail)"
    fi
done
grep -q "PASS .*register types" "$WORK/verify-activity.out" \
    || fail "new demo register types check missing"
pass "new demo passes register types (new-pass)"
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --carrier activity \
            --package com.example.p7peer --label P7aPeer演示 \
            --so-name p7peer \
            --peer-class 计数器 --peer-class 消息处理器 \
            examples/p7-peer-demo/main.t \
            -o "$WORK/old-peer.apk" >"$WORK/old-peer.log" 2>&1; then
        fail "peer demo unexpectedly builds on pre-P7a binary"
    fi
    pass "peer demo fails on pre-P7a binary"
fi
echo "check-p7a: all PASS"
