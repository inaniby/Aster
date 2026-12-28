#!/bin/sh
# Build stage hooks (--stage-hooks, 2026-12-27): aster pauses at
# declared fine anchors (after_lower/after_resources/after_dex/
# before_package), prints one event line per anchor to stderr and
# blocks on one stdin ack line (continue / continue
# {"assets_dir":...} / fail <msg>). Invariants:
#   * anchors fire in pipeline order with stage context counts;
#   * before_package assets_dir files enter the APK assets/,
#     package verifies;
#   * hooks with plain continue produce a byte-identical APK to
#     the no-hooks build (no pipeline perturbation);
#   * fail ack / stdin EOF abort by name, no APK;
#   * unknown anchor and --patch-so-only + after_dex/
#     before_package refuse by name.
# Old-fail: a pre-stage-hooks binary rejects --stage-hooks.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-stage-hooks.XXXXXX")
mkdir -p "$REPO/build"
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build the compiler first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }

"$ASTER" build-t-apk --help 2>&1 | grep -q "stage-hooks" \
    || fail "build-t-apk usage lacks --stage-hooks"
pass "usage advertises --stage-hooks"

cat > "$WORK/probe.t" <<'EOF'
包名 示例.阶段钩子探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
    结束 事件
结束 类
EOF
export ASTER_KEY_DIR="$WORK/keys"
mkdir -p "$ASTER_KEY_DIR"
build() { # build <out> <log> [extra flags...] ; acks on stdin
    out=$1; log=$2; shift 2
    "$ASTER" build-t-apk --carrier activity --no-cache \
        --package com.example.stage_probe --label probe \
        --so-name probe "$@" "$WORK/probe.t" \
        -o "$out" > "$log" 2>&1
}

# No-hooks baseline.
build "$WORK/plain.apk" "$WORK/plain.out" < /dev/null \
    || { cat "$WORK/plain.out"; fail "plain build"; }
pass "plain build"

# All four anchors, plain continue: order + context + identical.
printf 'continue\ncontinue\ncontinue\ncontinue\n' | \
    build "$WORK/hooks.apk" "$WORK/hooks.out" \
        --stage-hooks after_lower,after_resources,after_dex,before_package \
    || { cat "$WORK/hooks.out"; fail "hooks build"; }
order=$(grep -o '"anchor":"[a-z_]*"' "$WORK/hooks.out" | tr '\n' ' ')
[ "$order" = '"anchor":"after_lower" "anchor":"after_resources" "anchor":"after_dex" "anchor":"before_package" ' ] \
    || fail "anchor order: $order"
grep -q '"dex_bytes":[1-9]' "$WORK/hooks.out" \
    || fail "after_dex context lacks dex_bytes"
grep -q '"so_bytes":[1-9]' "$WORK/hooks.out" \
    || fail "before_package context lacks so_bytes"
[ "$(sha "$WORK/plain.apk")" = "$(sha "$WORK/hooks.apk")" ] \
    || fail "hooks APK bytes differ from plain APK"
pass "anchors in order with context; APK byte-identical"

# before_package assets injection.
mkdir -p "$WORK/stage/sub"
printf 'build-info-v1' > "$WORK/stage/build-info.txt"
printf 'nested' > "$WORK/stage/sub/nested.txt"
printf 'continue {"assets_dir":"%s"}\n' "$WORK/stage" | \
    build "$WORK/assets.apk" "$WORK/assets.out" \
        --stage-hooks before_package \
    || { cat "$WORK/assets.out"; fail "assets build"; }
python3 - "$WORK/assets.apk" <<'PY' || fail "assets entries missing/wrong"
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
assert z.read("assets/build-info.txt") == b"build-info-v1"
assert z.read("assets/sub/nested.txt") == b"nested"
PY
"$ASTER" verify-t-apk "$WORK/assets.apk" > "$WORK/assets.verify" 2>&1 \
    || { cat "$WORK/assets.verify"; fail "assets verify"; }
pass "before_package assets injected, verify PASS"

# Fail ack aborts by name, no APK.
if printf 'continue\nfail dex over budget\n' | \
    build "$WORK/fail.apk" "$WORK/fail.out" \
        --stage-hooks after_lower,after_dex; then
    fail "fail ack build unexpectedly succeeded"
fi
grep -q "stage hook after_dex refused by host: dex over budget" \
    "$WORK/fail.out" || { cat "$WORK/fail.out"; fail "fail ack unnamed"; }
[ ! -e "$WORK/fail.apk" ] || fail "fail ack produced an APK"
pass "fail ack aborts by name, no APK"

# EOF ack aborts by name.
if build "$WORK/eof.apk" "$WORK/eof.out" \
        --stage-hooks after_lower < /dev/null; then
    fail "EOF ack build unexpectedly succeeded"
fi
grep -q "stage hook after_lower ack missing" "$WORK/eof.out" \
    || { cat "$WORK/eof.out"; fail "EOF ack unnamed"; }
pass "EOF ack aborts by name"

# Unknown anchor + patch-so-only combination refuse by name.
if build "$WORK/bad.apk" "$WORK/bad.out" \
        --stage-hooks middle < /dev/null; then
    fail "unknown anchor accepted"
fi
grep -q "anchor 'middle' is invalid" "$WORK/bad.out" \
    || fail "unknown anchor unnamed"
if build "$WORK/bad2.so" "$WORK/bad2.out" \
        --patch-so-only --stage-hooks before_package < /dev/null; then
    fail "patch-so-only + before_package accepted"
fi
grep -q "never fire" "$WORK/bad2.out" \
    || fail "patch-so-only combination unnamed"
pass "unknown anchor / patch-so-only combination refused by name"

echo "check-t-stage-hooks: ALL PASS"
