#!/bin/sh
# Dev hot-patch (2026-12-16): --dev-hotpatch builds a
# debuggable activity-carrier APK whose carrier/receiver/peer
# <clinit> load files/hotpatch/lib<so>.so (pushed via run-as)
# when present and fall back to the packaged library;
# --patch-so-only stops after the final link and writes the
# .so, skipping DEX emit, packaging and signing. Invariants:
#   * formal package unchanged: no hpLoad/hotpatch strings in
#     its DEX, verify PASS, and (with ASTER_OLD) byte-identical
#     to the pre-hotpatch compiler's package;
#   * dev package carries the loader (hpLoad, baked patch
#     path) and verifies;
#   * a patch .so is byte-identical to the library inside the
#     APK the same (edited) inputs produce, dev or formal;
#   * through the daemon, dev and formal builds do not
#     cross-serve peer DEX, patch builds replay when unchanged
#     and match one-shot after an edit;
#   * --dev-hotpatch on the native carrier and
#     --patch-so-only with --size-report refuse by name.
# Old-fail: a pre-hotpatch binary rejects both flags.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-hotpatch.XXXXXX")
mkdir -p "$REPO/build"
DAEMON_PID=""
cleanup() {
    if [ -n "$DAEMON_PID" ]; then
        kill "$DAEMON_PID" 2>/dev/null || true
        wait "$DAEMON_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT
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
sha() { sha256sum "$1" | cut -d' ' -f1; }

"$ASTER" build-t-apk --help 2>&1 | grep -q "dev-hotpatch" \
    || fail "build-t-apk usage lacks --dev-hotpatch"
"$ASTER" build-t-apk --help 2>&1 | grep -q "patch-so-only" \
    || fail "build-t-apk usage lacks --patch-so-only"
pass "usage advertises --dev-hotpatch/--patch-so-only"

cat > "$WORK/leaf.t" <<'EOF'
包名 示例.热补丁探针
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法
结束 类
EOF
cat > "$WORK/probe.t" <<'EOF'
包名 示例.热补丁探针
类 主窗口
    事件 主窗口:创建完毕()
        显示问候("hi")
        变量 红 : 整数 = 颜色工具.取红(16711680)
    结束 事件
结束 类
EOF
export ASTER_KEY_DIR="$WORK/keys"
mkdir -p "$ASTER_KEY_DIR"
build() { # build <out> <log> [extra flags...]
    out=$1; log=$2; shift 2
    "$ASTER" build-t-apk --carrier activity --no-cache \
        --package com.example.hp_probe --label probe \
        --so-name probe "$@" "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$out" > "$log" 2>&1 \
        || { cat "$log"; fail "build $out"; }
}
dex_has() { # dex_has <apk> <needle> : success iff some dex contains it
    python3 - "$1" "$2" <<'PY'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
needle = sys.argv[2].encode()
found = any(needle in z.read(n) for n in z.namelist()
            if n.startswith("classes") and n.endswith(".dex"))
sys.exit(0 if found else 1)
PY
}
lib_sha() { # lib_sha <apk> : sha256 of packaged libprobe.so
    python3 - "$1" <<'PY'
import sys, zipfile, hashlib
z = zipfile.ZipFile(sys.argv[1])
print(hashlib.sha256(z.read("lib/arm64-v8a/libprobe.so")).hexdigest())
PY
}

# Formal package: no loader surface, verifies.
build "$WORK/formal.apk" "$WORK/formal.out"
if dex_has "$WORK/formal.apk" hpLoad; then
    fail "formal DEX contains hpLoad"
fi
if dex_has "$WORK/formal.apk" "/files/hotpatch/"; then
    fail "formal DEX contains hotpatch path"
fi
"$ASTER" verify-t-apk "$WORK/formal.apk" > "$WORK/formal.verify" 2>&1 \
    || { cat "$WORK/formal.verify"; fail "formal verify"; }
pass "formal package has no hotpatch loader, verify PASS"

# Formal invariance against the pre-hotpatch compiler.
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t-apk --help 2>&1 | grep -q "dev-hotpatch"; then
        echo "SKIP: ASTER_OLD already has hotpatch; old-fail N/A"
    else
        "$ASTER_OLD" build-t-apk --carrier activity --no-cache \
            --package com.example.hp_probe --label probe \
            --so-name probe "$WORK/leaf.t" "$WORK/probe.t" \
            -o "$WORK/formal-old.apk" > "$WORK/formal-old.out" 2>&1 \
            || { cat "$WORK/formal-old.out"; fail "old formal build"; }
        [ "$(sha "$WORK/formal.apk")" = "$(sha "$WORK/formal-old.apk")" ] \
            || fail "formal APK bytes changed vs pre-hotpatch compiler"
        pass "old-fail: pre-hotpatch binary lacks flags; formal bytes identical"
    fi
fi

# Dev package: loader present, debuggable implied, verifies.
build "$WORK/dev.apk" "$WORK/dev.out" --dev-hotpatch
dex_has "$WORK/dev.apk" hpLoad || fail "dev DEX lacks hpLoad"
dex_has "$WORK/dev.apk" \
    "/data/data/com.example.hp_probe/files/hotpatch/libprobe.so" \
    || fail "dev DEX lacks baked patch path"
grep -q "implies --debuggable" "$WORK/dev.out" \
    || fail "dev build did not log debuggable implication"
"$ASTER" verify-t-apk "$WORK/dev.apk" > "$WORK/dev.verify" 2>&1 \
    || { cat "$WORK/dev.verify"; fail "dev verify"; }
pass "dev package carries hpLoad + baked patch path, verify PASS"

# Patch .so for the same inputs == the dev packaged library
# (both debug encoding: anti-tamper is formal-only since
# 2026-12-19, so the patch differs from the formal packaged
# library and equals the --no-anti-tamper formal one), and
# after a string edit the patch tracks the edited packaged
# library.
build "$WORK/patch.so" "$WORK/patch.out" --patch-so-only
grep -q "hotpatch patch so" "$WORK/patch.out" \
    || fail "patch build did not log hotpatch patch so"
[ "$(sha "$WORK/patch.so")" = "$(lib_sha "$WORK/dev.apk")" ] \
    || fail "patch .so differs from dev packaged library"
[ "$(sha "$WORK/patch.so")" != "$(lib_sha "$WORK/formal.apk")" ] \
    || fail "patch .so equals formal packaged library (anti-tamper encoding missing?)"
build "$WORK/formal-plain.apk" "$WORK/formal-plain.out" --no-anti-tamper
[ "$(sha "$WORK/patch.so")" = "$(lib_sha "$WORK/formal-plain.apk")" ] \
    || fail "patch .so differs from --no-anti-tamper formal packaged library"
sed -i 's/"hi"/"yo"/' "$WORK/probe.t"
build "$WORK/patch-edit.so" "$WORK/patch-edit.out" --patch-so-only
build "$WORK/dev-edit.apk" "$WORK/dev-edit.out" --dev-hotpatch
[ "$(sha "$WORK/patch-edit.so")" != "$(sha "$WORK/patch.so")" ] \
    || fail "edited patch .so identical to pre-edit patch"
[ "$(sha "$WORK/patch-edit.so")" = "$(lib_sha "$WORK/dev-edit.apk")" ] \
    || fail "edited patch .so differs from edited packaged library"
pass "patch .so byte-identical to packaged library, before/after edit"

# Refusals by name.
if "$ASTER" build-t-apk --carrier native --dev-hotpatch \
        --package com.example.hp_probe --so-name probe \
        "$WORK/leaf.t" "$WORK/probe.t" -o "$WORK/native.apk" \
        > "$WORK/native.out" 2>&1; then
    fail "native carrier accepted --dev-hotpatch"
fi
grep -q "dev-hotpatch needs --carrier activity" "$WORK/native.out" \
    || { cat "$WORK/native.out"; fail "native refusal not named"; }
if "$ASTER" build-t-apk --carrier activity --patch-so-only \
        --size-report "$WORK/size.txt" \
        --package com.example.hp_probe --so-name probe \
        "$WORK/leaf.t" "$WORK/probe.t" -o "$WORK/x.so" \
        > "$WORK/size.out" 2>&1; then
    fail "--patch-so-only accepted --size-report"
fi
grep -q "patch-so-only writes no APK" "$WORK/size.out" \
    || { cat "$WORK/size.out"; fail "size-report refusal not named"; }
pass "native-carrier and size-report combinations refuse by name"

# Daemon: dev then formal (peer DEX must not cross-serve),
# patch, unchanged patch replay, edited patch == one-shot.
SOCK="$WORK/daemon.sock"
"$ASTER" serve-t-apk --socket "$SOCK" > "$WORK/daemon.out" 2>&1 &
DAEMON_PID=$!
i=0
while [ ! -S "$SOCK" ]; do
    i=$((i + 1))
    [ "$i" -lt 100 ] || { cat "$WORK/daemon.out"; fail "daemon socket never appeared"; }
    sleep 0.1
done
build_daemon() { # build_daemon <out> <log> [extra flags...]
    out=$1; log=$2; shift 2
    "$ASTER" build-t-apk --daemon-socket "$SOCK" \
        --carrier activity --cache-dir "$WORK/cache" \
        --package com.example.hp_probe --label probe \
        --so-name probe "$@" "$WORK/leaf.t" "$WORK/probe.t" \
        -o "$out" > "$log" 2>&1 \
        || { cat "$log"; fail "daemon build $out"; }
}
build_daemon "$WORK/d-dev.apk" "$WORK/d-dev.out" --dev-hotpatch
dex_has "$WORK/d-dev.apk" hpLoad || fail "daemon dev DEX lacks hpLoad"
build_daemon "$WORK/d-formal.apk" "$WORK/d-formal.out"
if dex_has "$WORK/d-formal.apk" hpLoad; then
    fail "daemon formal DEX cross-served dev peer classes (hpLoad)"
fi
build_daemon "$WORK/d-dev2.apk" "$WORK/d-dev2.out" --dev-hotpatch
dex_has "$WORK/d-dev2.apk" hpLoad \
    || fail "daemon dev DEX lost hpLoad after formal build"
build_daemon "$WORK/d-patch.so" "$WORK/d-patch.out" --patch-so-only
[ "$(sha "$WORK/d-patch.so")" = "$(sha "$WORK/patch-edit.so")" ] \
    || fail "daemon patch .so differs from one-shot patch .so"
build_daemon "$WORK/d-patch2.so" "$WORK/d-patch2.out" --patch-so-only
grep -q "daemon replay" "$WORK/d-patch2.out" \
    || { cat "$WORK/d-patch2.out"; fail "unchanged daemon patch was not a replay"; }
sed -i 's/"yo"/"hey"/' "$WORK/probe.t"
build_daemon "$WORK/d-patch3.so" "$WORK/d-patch3.out" --patch-so-only
build "$WORK/patch3.so" "$WORK/patch3.out" --patch-so-only
[ "$(sha "$WORK/d-patch3.so")" = "$(sha "$WORK/patch3.so")" ] \
    || fail "daemon edited patch .so differs from one-shot"
[ "$(sha "$WORK/d-patch3.so")" != "$(sha "$WORK/d-patch.so")" ] \
    || fail "daemon edited patch .so identical to pre-edit patch"
pass "daemon dev/formal peer DEX separated; patch replay + edit match one-shot"
python3 - "$SOCK" <<'PY'
import socket, json, sys
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rwb')
f.write(b'{"id":1,"cmd":"shutdown"}\n'); f.flush()
assert json.loads(f.readline()).get("shutdown") is True
PY
wait "$DAEMON_PID" || fail "daemon exited non-zero on shutdown"
DAEMON_PID=""
unset ASTER_KEY_DIR
echo "ALL PASS check-t-hotpatch"
