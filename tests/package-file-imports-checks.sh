#!/bin/sh
# tests/package-file-imports-checks.sh
#
# Package files' file imports were silently dropped: cnResolvePackageImports
# resolved file imports only for the root, and a package file's parsed
# fileImports were never loaded — methods, layouts, events, aliases,
# structs, globals, enums, classes and interface classes from the imported
# file all vanished without an error (see
# ~/workspace/cold-compile/package-file-imports/PROGRESS.md §1–§2).
#
# §3 fix (only src/aster.cpp, +44/−4): each package file's file imports
# resolve into it (same cnLoadFileImport/cnMergeFileImportInto as the root)
# before its declarations are collected, so they join the module with the
# same prefix, visibility, rewrite and event affiliation as the file's own;
# one merged/loading set is shared across the whole resolution (diamond
# merges once across root and packages, cycles are reported across the
# boundary); knownSources gains the module's own files so importing a
# same-module package file is a no-op (no duplicate error); the
# cnFileImportOwners chain continues through package files, so the owning
# TU emits the helper's declarations in per-source builds and records the
# helper as a dep.
#
#   [F1] method in helper, qualified call from main — 42.
#   [F2] method in helper, bare call from the package file — 42.
#   [F3] layout in helper, qualified call from main — 0 + prefixed symbol.
#   [F4] event in helper (layout in the package file) — callback symbol.
#   [F5] type alias in helper, used in a package method signature — 42.
#   [F6] struct in helper + factory in helper, package method reads a
#        field — 41. (A struct literal naming the struct must stay in the
#        helper file: literal recognition is per-file at parse time, and
#        the root file-import path fails the same way — not this bug.)
#   [F7] global in helper, bare read from the package file — 41.
#   [F8] global in helper, qualified read from main — 42.
#   [F9] enum in helper, bare member use from the package file — 41.
#   [F10] class in helper, constructed and called from the package file
#         — 41 (links the stdlib: construction needs `alloc`).
#   [F11] nested file import (a imports b) — 42.
#   [F12] root file import control (known-good path) + package import — 0.
#   [F13] package file imports a file outside packages/ — 42.
#   [F14] diamond: two files of one package import the same helper — 42,
#         merged once, no duplicate error.
#   [F15] helper carries the same package name (also indexed) — 42, no
#         duplicate error.
#   [F16] cyclic file import (a <-> b) — rc=1, 'cyclic file import
#         involving'.
#   [F17] English package file with include — 42.
#   [F18] interface class in helper, implemented by a package class — 11
#         (links the stdlib).
#   [F19] root and package import the same helper (one global) — 42: the
#         file merges once, the package's bare read sees the root's value.
#   [F20] helper has its own module import — 43.
#   [F21] positive control: no file imports — 42.
#   [F22] project build (aster build): the helper's definitions are emitted
#         by the TU importing the module (run 42), a second build reuses
#         the cache, and editing the helper rebuilds the TU (run 42).
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-pf, rebuilt from
#               src/aster.cpp unless PF_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-pf-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point PF_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN: with no
#               worktree change the suite would test the HEAD binary against itself.
#
# Override points (env vars): ASTER_BIN, PF_COLD_BIN, PF_NO_REBUILD=1,
# ASTER_KEY_DIR (fixed to $HOME/workspace/projects/Aster below; the signing
# key must be identical across every twin build).
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-pf}"
COLD_BIN="${PF_COLD_BIN:-$TMPD/aster-pf-base}"
RUNNER=${RUNNER:-$ROOT/tests/run-aarch64.sh}
W="$TMPD/pf-checks"
rm -rf "$W"; mkdir -p "$W/cases"
PASS_N=0

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { PASS_N=$((PASS_N + 1)); printf '  %-44s %s\n' "$1" 'ok'; }
sha_file() { sha256sum "$1" | cut -d' ' -f1; }
# run_logged <rcfile> <outfile> <errfile> <workdir> <cmd...>: run <cmd> in
# <workdir>, capturing rc/out/err to FILES (never a pipe: in a pipeline $?
# is the last stage's status, not the binary's). Failing commands are
# EXPECTED here (negative fixtures), so the failure must not trip set -e.
run_logged() {
    rl_rcfile=$1; rl_outfile=$2; rl_errfile=$3; rl_dir=$4; shift 4
    rl_rc=0
    (cd "$rl_dir" && "$@" > "$rl_outfile" 2> "$rl_errfile") || rl_rc=$?
    echo "$rl_rc" > "$rl_rcfile"
}

echo "setup: strict rebuilds + source guards"
if [ "${PF_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "PF_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (PF_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${PF_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "PF_COLD_BIN is not executable: $COLD_BIN"
else
    # The HEAD source must be compiled from a file NAMED aster.cpp: the
    # anonymous-namespace mangling seed follows the input file name.
    git show HEAD:src/aster.cpp > "$W/aster.cpp" || fail "could not read HEAD:src/aster.cpp for the cold binary"
    # NOTE: aster.cpp lives in $W, not src/, so the sibling cn_*.hpp
    # headers only resolve with -I src (same trap as the §1 probe build).
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I src -o "$COLD_BIN" "$W/aster.cpp"
    printf '  %-44s %s\n' 'strict rebuild (cold binary, HEAD)' 'ok'
fi
[ "$(sha_file "$ASTER_BIN")" != "$(sha_file "$COLD_BIN")" ] || fail "ASTER_BIN hashes identically to COLD_BIN: no worktree change"
printf '  %-44s %s\n' 'test binary md5' "$(md5sum "$ASTER_BIN" | cut -d' ' -f1)"
printf '  %-44s %s\n' 'cold binary md5' "$(md5sum "$COLD_BIN" | cut -d' ' -f1)"
for needle in 'fileImportMerged' 'moduleKnownSources' 'packageOwners.find(file)'; do
    grep -qF -- "$needle" src/aster.cpp || fail "source guard missing: $needle"
done
ok 'source guards (shared file-import sets + module knownSources + owner walk)'

# aui framework stubs: lowered layouts call aui_column / aui_button /
# aui_end / aui_invalidate / aui_gap. Real behaviour lives in the
# framework; stubs only return 0 so link+qemu can verify return codes.
# Assembled with aarch64-linux-gnu-as; the .o must have .data/.bss
# stripped, otherwise link-obj rejects the section attributes.
cat > "$W/aui-stubs.s" <<'ASM'
	.text
	.globl aui_column
	.type aui_column, %function
aui_column:
	mov w0, #0
	ret
	.globl aui_button
	.type aui_button, %function
aui_button:
	mov w0, #0
	ret
	.globl aui_end
	.type aui_end, %function
aui_end:
	mov w0, #0
	ret
	.globl aui_invalidate
	.type aui_invalidate, %function
aui_invalidate:
	mov w0, #0
	ret
	.globl aui_gap
	.type aui_gap, %function
aui_gap:
	mov w0, #0
	ret
ASM
aarch64-linux-gnu-as "$W/aui-stubs.s" -o "$W/aui-stubs.o" || fail "aui stubs assemble failed"
# NOTE: the host objcopy is x86-64-only and cannot read an AArch64 .o;
# use the cross objcopy (same trap as the §3 probe build).
aarch64-linux-gnu-objcopy --remove-section .data --remove-section .bss "$W/aui-stubs.o" || fail "aui stubs objcopy failed"
ok 'aui framework stubs assembled'
# stdlib object: class construction / interface dispatch need `alloc`.
"$ASTER_BIN" build-obj stdlib/aster_std.ast -o "$W/aster_std.o" > "$W/r.out" 2> "$W/r.err" || fail "stdlib build-obj failed (see $W/r.err)"
ok 'stdlib object built'
# json object: std.o carries a json_parse UND (KV calls it); link it too.
"$ASTER_BIN" build-cn-obj --language en stdlib/json.ast -o "$W/json.o" > "$W/r.out" 2> "$W/r.err" || fail "json build-obj failed (see $W/r.err)"
ok 'json object built'

# build_only <label> <casedir> <srcfile>: build-cn-obj must succeed rc=0.
# The .o is left at $casedir/main.o for the symbol checks below.
build_only() {
    label=$1; dir=$2; src=$3
    if [ -d "$dir/packages" ]; then
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj --module-dir "$dir/packages" "$src" -o "$dir/main.o"
    else
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj "$src" -o "$dir/main.o"
    fi
    [ "$(cat "$W/r.rc")" = 0 ] || fail "$label: build rc=$(cat "$W/r.rc") (see $W/r.err)"
    ok "$label (build rc=0)"
}
# link_run <label> <casedir> <expected-exit>: link-obj (+ stubs) + qemu.
# link_run_std links the stdlib too (class/interface cases need `alloc`).
link_run() {
    label=$1; dir=$2; expected=$3
    run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" link-obj "$dir/main.o" "$W/aui-stubs.o" -o "$dir/main"
    [ "$(cat "$W/r.rc")" = 0 ] || fail "$label: link rc=$(cat "$W/r.rc") (see $W/r.err)"
    rc=0; "$RUNNER" "$dir/main" >/dev/null 2>&1 || rc=$?
    [ "$rc" = "$expected" ] || fail "$label: run rc=$rc, expected $expected"
    ok "$label (link + run $expected)"
}
link_run_std() {
    label=$1; dir=$2; expected=$3
    run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" link-obj "$dir/main.o" "$W/aster_std.o" "$W/json.o" "$W/aui-stubs.o" -o "$dir/main"
    [ "$(cat "$W/r.rc")" = 0 ] || fail "$label: link rc=$(cat "$W/r.rc") (see $W/r.err)"
    rc=0; "$RUNNER" "$dir/main" >/dev/null 2>&1 || rc=$?
    [ "$rc" = "$expected" ] || fail "$label: run rc=$rc, expected $expected"
    ok "$label (link + run $expected)"
}
# build_run <label> <casedir> <srcfile> <expected-exit>: build + link + qemu.
build_run() {
    build_only "$1 (build)" "$2" "$3"
    link_run "$1 (link+run)" "$2" "$4"
}
build_run_std() {
    build_only "$1 (build)" "$2" "$3"
    link_run_std "$1 (link+run)" "$2" "$4"
}
# expect_fail <label> <casedir> <srcfile> <needle>: build-cn-obj must fail
# rc=1 and the needle must appear in stderr.
expect_fail() {
    label=$1; dir=$2; src=$3; needle=$4
    if [ -d "$dir/packages" ]; then
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj --module-dir "$dir/packages" "$src" -o "$dir/main.o"
    else
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj "$src" -o "$dir/main.o"
    fi
    [ "$(cat "$W/r.rc")" = 1 ] || fail "$label: build rc=$(cat "$W/r.rc"), expected 1 (see $W/r.err)"
    grep -qF -- "$needle" "$W/r.err" || fail "$label: stderr lacks '$needle' (see $W/r.err)"
    ok "$label (rc=1, '$needle')"
}
# Symbol checks on $casedir/main.o (nm output, one symbol per line).
expect_sym() { # <label> <casedir> <needle>
    nm "$2/main.o" | awk '{print $NF}' | grep -qF -- "$3" || fail "$1: symbol '$3' absent from $2/main.o"
    ok "$1"
}
expect_sym_count() { # <label> <casedir> <needle> <count>
    n=$(nm "$2/main.o" | awk '{print $NF}' | grep -cF -- "$3" || true)
    [ "$n" = "$4" ] || fail "$1: '$3' occurs $n times in $2/main.o, expected $4"
    ok "$1"
}
expect_sym_prefixed_layout() { # <label> <casedir> <name-hex>
    label=$1; dir=$2; hex=$3
    prefixhex=5f5f61737465725f6d6f645f36343635366436663265373536395f
    nm "$dir/main.o" | awk '{print $NF}' | grep -qF -- "${prefixhex}${hex}" || fail "$label: no prefixed layout symbol for '$hex' in $dir/main.o"
    ok "$label"
}
mkcase() { mkdir -p "$W/cases/$1/packages"; }
EVT='5f5f61737465725f657674'

# The 应用 struct + g_app + the four aui externals shared by most package
# fixtures (byte-identical to the LE suite's pkg_head).
pkg_head() { # <file> <pkgname>
    cat > "$1" <<EOF
包名 $2
结构 应用
计数: 整数
页: 整数
语言: 整数
提醒: 整数
推广: 整数
滑杆: 整数
选择打开: 整数
结束 结构
变量 g_app: 应用 = 应用 { 0, 0, 0, 1, 0, 500, 0 }
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
外部("aui_invalidate") 方法 刷新(): 整数
EOF
}
layout_yiyi() { # <file>: layout 页一 with node 增加 (appends to $1).
    cat >> "$1" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
}
event_zengjia() { # <file>: event 增加:被单击 calling 刷新().
    cat >> "$1" <<'SRC'
事件 增加:被单击() {
    刷新()
}
SRC
}
method_jiayi() { # <file>: method 加一.
    cat >> "$1" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
}
main_import_ui() { # <file>: @导入 demo.ui as 界面 + 启动方法 body lines.
    cat > "$1" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
SRC
}
main_tail() { cat >> "$1" <<'SRC'
结束 方法
SRC
}

# ---------------------------------------------------------------------------
# [F21] positive control: no file imports (L1 shape).
# ---------------------------------------------------------------------------
mkcase f21
pkg_head "$W/cases/f21/packages/ui.ast" demo.ui; method_jiayi "$W/cases/f21/packages/ui.ast"; event_zengjia "$W/cases/f21/packages/ui.ast"; layout_yiyi "$W/cases/f21/packages/ui.ast"
main_import_ui "$W/cases/f21/main.ast"; echo '返回 界面.加一(41)' >> "$W/cases/f21/main.ast"; main_tail "$W/cases/f21/main.ast"
echo '[F21] positive control: no file imports'
build_run 'F21 no file imports' "$W/cases/f21" "$W/cases/f21/main.ast" 42

# ---------------------------------------------------------------------------
# [F1] method in helper, qualified call from main.
# ---------------------------------------------------------------------------
mkcase f1
pkg_head "$W/cases/f1/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f1/packages/ui.ast"
cat > "$W/cases/f1/packages/helper.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
main_import_ui "$W/cases/f1/main.ast"; echo '返回 界面.加一(41)' >> "$W/cases/f1/main.ast"; main_tail "$W/cases/f1/main.ast"
echo '[F1] method in helper, qualified call from main'
build_run 'F1 helper method, qualified call' "$W/cases/f1" "$W/cases/f1/main.ast" 42

# ---------------------------------------------------------------------------
# [F2] method in helper, bare call from the package file.
# ---------------------------------------------------------------------------
mkcase f2
pkg_head "$W/cases/f2/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f2/packages/ui.ast"
cat >> "$W/cases/f2/packages/ui.ast" <<'SRC'
方法 调用加一(值: 整数): 整数
返回 加一(值)
结束 方法
SRC
cp "$W/cases/f1/packages/helper.ast" "$W/cases/f2/packages/helper.ast"
main_import_ui "$W/cases/f2/main.ast"; echo '返回 界面.调用加一(41)' >> "$W/cases/f2/main.ast"; main_tail "$W/cases/f2/main.ast"
echo '[F2] method in helper, bare call from the package file'
build_run 'F2 helper method, bare call' "$W/cases/f2" "$W/cases/f2/main.ast" 42

# ---------------------------------------------------------------------------
# [F3] layout in helper, qualified call from main.
# ---------------------------------------------------------------------------
mkcase f3
pkg_head "$W/cases/f3/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f3/packages/ui.ast"
cat > "$W/cases/f3/packages/helper.ast" <<'SRC'
布局 页辅(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
main_import_ui "$W/cases/f3/main.ast"
cat >> "$W/cases/f3/main.ast" <<'SRC'
变量 v: 指针 = 0
返回 界面.页辅(v, v)
SRC
main_tail "$W/cases/f3/main.ast"
echo '[F3] layout in helper, qualified call from main'
build_run 'F3 helper layout, qualified call' "$W/cases/f3" "$W/cases/f3/main.ast" 0
expect_sym_prefixed_layout 'F3 helper layout 页辅 is the prefixed symbol' "$W/cases/f3" 'e9a1b5e8be85'

# ---------------------------------------------------------------------------
# [F4] event in helper (layout in the package file): callback symbol.
# ---------------------------------------------------------------------------
mkcase f4
pkg_head "$W/cases/f4/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f4/packages/ui.ast"
layout_yiyi "$W/cases/f4/packages/ui.ast"
cat > "$W/cases/f4/packages/helper.ast" <<'SRC'
事件 增加:被单击() {
    刷新()
}
SRC
main_import_ui "$W/cases/f4/main.ast"; echo '返回 0' >> "$W/cases/f4/main.ast"; main_tail "$W/cases/f4/main.ast"
echo '[F4] event in helper, layout in the package file'
build_only 'F4 helper event builds' "$W/cases/f4" "$W/cases/f4/main.ast"
expect_sym_count 'F4 one event callback from the helper' "$W/cases/f4" "$EVT" 1
link_run 'F4 run returns 0' "$W/cases/f4" 0

# ---------------------------------------------------------------------------
# [F5] type alias in helper, used in a package method signature.
# ---------------------------------------------------------------------------
mkcase f5
pkg_head "$W/cases/f5/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f5/packages/ui.ast"
cat >> "$W/cases/f5/packages/ui.ast" <<'SRC'
方法 取分(值: 分数): 整数
返回 值 + 1
结束 方法
SRC
cat > "$W/cases/f5/packages/helper.ast" <<'SRC'
类型 分数 = 整数
SRC
main_import_ui "$W/cases/f5/main.ast"; echo '返回 界面.取分(41)' >> "$W/cases/f5/main.ast"; main_tail "$W/cases/f5/main.ast"
echo '[F5] type alias in helper'
build_run 'F5 helper alias in a signature' "$W/cases/f5" "$W/cases/f5/main.ast" 42

# ---------------------------------------------------------------------------
# [F6] struct in helper (+ factory in helper), package method reads a field.
# ---------------------------------------------------------------------------
mkcase f6
pkg_head "$W/cases/f6/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f6/packages/ui.ast"
cat >> "$W/cases/f6/packages/ui.ast" <<'SRC'
方法 取点(): 整数
变量 p: 点 = 作点()
返回 p.x
结束 方法
SRC
cat > "$W/cases/f6/packages/helper.ast" <<'SRC'
结构 点
x: 整数
y: 整数
结束 结构
方法 作点(): 点
返回 点 { 41, 1 }
结束 方法
SRC
main_import_ui "$W/cases/f6/main.ast"; echo '返回 界面.取点()' >> "$W/cases/f6/main.ast"; main_tail "$W/cases/f6/main.ast"
echo '[F6] struct in helper'
build_run 'F6 helper struct + factory' "$W/cases/f6" "$W/cases/f6/main.ast" 41

# ---------------------------------------------------------------------------
# [F7] global in helper, bare read from the package file.
# [F8] global in helper, qualified read from main.
# ---------------------------------------------------------------------------
mkcase f7
pkg_head "$W/cases/f7/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f7/packages/ui.ast"
cat >> "$W/cases/f7/packages/ui.ast" <<'SRC'
方法 读数(): 整数
返回 计数
结束 方法
SRC
cat > "$W/cases/f7/packages/helper.ast" <<'SRC'
变量 计数: 整数 = 41
SRC
main_import_ui "$W/cases/f7/main.ast"; echo '返回 界面.读数()' >> "$W/cases/f7/main.ast"; main_tail "$W/cases/f7/main.ast"
mkcase f8
cp "$W/cases/f7/packages/"* "$W/cases/f8/packages/"
main_import_ui "$W/cases/f8/main.ast"; echo '返回 界面.计数 + 1' >> "$W/cases/f8/main.ast"; main_tail "$W/cases/f8/main.ast"
echo '[F7/F8] global in helper'
build_run 'F7 helper global, bare read' "$W/cases/f7" "$W/cases/f7/main.ast" 41
build_run 'F8 helper global, qualified read' "$W/cases/f8" "$W/cases/f8/main.ast" 42

# ---------------------------------------------------------------------------
# [F9] enum in helper, bare member use from the package file.
# ---------------------------------------------------------------------------
mkcase f9
pkg_head "$W/cases/f9/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f9/packages/ui.ast"
cat >> "$W/cases/f9/packages/ui.ast" <<'SRC'
方法 取色(): 整数
返回 红
结束 方法
SRC
cat > "$W/cases/f9/packages/helper.ast" <<'SRC'
枚举 颜色
红 = 41
绿 = 42
结束 枚举
SRC
main_import_ui "$W/cases/f9/main.ast"; echo '返回 界面.取色()' >> "$W/cases/f9/main.ast"; main_tail "$W/cases/f9/main.ast"
echo '[F9] enum in helper'
build_run 'F9 helper enum member' "$W/cases/f9" "$W/cases/f9/main.ast" 41

# ---------------------------------------------------------------------------
# [F10] class in helper, constructed and called from the package file.
# ---------------------------------------------------------------------------
mkcase f10
pkg_head "$W/cases/f10/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f10/packages/ui.ast"
cat >> "$W/cases/f10/packages/ui.ast" <<'SRC'
方法 用类(): 整数
变量 c: 计数器 = 计数器()
返回 c.增加(41)
结束 方法
SRC
cat > "$W/cases/f10/packages/helper.ast" <<'SRC'
类 计数器
变量 值: 整数 = 0
方法 增加(甲: 整数): 整数
本对象.值 = 本对象.值 + 甲
返回 本对象.值
结束 方法
结束 类
SRC
main_import_ui "$W/cases/f10/main.ast"; echo '返回 界面.用类()' >> "$W/cases/f10/main.ast"; main_tail "$W/cases/f10/main.ast"
echo '[F10] class in helper'
build_run_std 'F10 helper class, construct + call' "$W/cases/f10" "$W/cases/f10/main.ast" 41

# ---------------------------------------------------------------------------
# [F11] nested file import (a imports b).
# ---------------------------------------------------------------------------
mkcase f11
pkg_head "$W/cases/f11/packages/ui.ast" demo.ui
echo '导入 "a.ast"' >> "$W/cases/f11/packages/ui.ast"
cat >> "$W/cases/f11/packages/ui.ast" <<'SRC'
方法 调用加一(值: 整数): 整数
返回 加一(值)
结束 方法
SRC
cat > "$W/cases/f11/packages/a.ast" <<'SRC'
导入 "b.ast"
SRC
cat > "$W/cases/f11/packages/b.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
main_import_ui "$W/cases/f11/main.ast"; echo '返回 界面.调用加一(41)' >> "$W/cases/f11/main.ast"; main_tail "$W/cases/f11/main.ast"
echo '[F11] nested file import'
build_run 'F11 nested file import a->b' "$W/cases/f11" "$W/cases/f11/main.ast" 42

# ---------------------------------------------------------------------------
# [F12] root file import control + package import.
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/f12/packages"
pkg_head "$W/cases/f12/packages/ui.ast" demo.ui; method_jiayi "$W/cases/f12/packages/ui.ast"; event_zengjia "$W/cases/f12/packages/ui.ast"; layout_yiyi "$W/cases/f12/packages/ui.ast"
cat > "$W/cases/f12/defs.ast" <<'SRC'
结构 应用
计数: 整数
页: 整数
语言: 整数
提醒: 整数
推广: 整数
滑杆: 整数
选择打开: 整数
结束 结构
变量 g_app: 应用 = 应用 { 0, 0, 0, 1, 0, 500, 0 }
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
外部("aui_invalidate") 方法 刷新(): 整数
事件 增加:被单击() {
    刷新()
}
布局 页外(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
cat > "$W/cases/f12/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
导入 "defs.ast"
方法 启动方法(): 整数
返回 页外(0, 0)
结束 方法
SRC
echo '[F12] root file import control'
build_run 'F12 root file import + package import' "$W/cases/f12" "$W/cases/f12/main.ast" 0

# ---------------------------------------------------------------------------
# [F13] package file imports a file outside packages/.
# ---------------------------------------------------------------------------
mkcase f13
pkg_head "$W/cases/f13/packages/ui.ast" demo.ui
echo '导入 "../shared.ast"' >> "$W/cases/f13/packages/ui.ast"
cat > "$W/cases/f13/shared.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
main_import_ui "$W/cases/f13/main.ast"; echo '返回 界面.加一(41)' >> "$W/cases/f13/main.ast"; main_tail "$W/cases/f13/main.ast"
echo '[F13] package file imports a file outside packages/'
build_run 'F13 import outside packages/' "$W/cases/f13" "$W/cases/f13/main.ast" 42

# ---------------------------------------------------------------------------
# [F14] diamond: two files of one package import the same helper.
# ---------------------------------------------------------------------------
mkcase f14
pkg_head "$W/cases/f14/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f14/packages/ui.ast"
cat >> "$W/cases/f14/packages/ui.ast" <<'SRC'
方法 调用加一(值: 整数): 整数
返回 加一(值)
结束 方法
SRC
cat > "$W/cases/f14/packages/extra.ast" <<'SRC'
包名 demo.ui
导入 "helper.ast"
方法 取二(): 整数
返回 2
结束 方法
SRC
cat > "$W/cases/f14/packages/helper.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
main_import_ui "$W/cases/f14/main.ast"; echo '返回 界面.调用加一(41)' >> "$W/cases/f14/main.ast"; main_tail "$W/cases/f14/main.ast"
echo '[F14] diamond: two files import the same helper'
build_run 'F14 diamond merged once' "$W/cases/f14" "$W/cases/f14/main.ast" 42

# ---------------------------------------------------------------------------
# [F15] helper carries the same package name (also indexed).
# ---------------------------------------------------------------------------
mkcase f15
pkg_head "$W/cases/f15/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f15/packages/ui.ast"
cat > "$W/cases/f15/packages/helper.ast" <<'SRC'
包名 demo.ui
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
main_import_ui "$W/cases/f15/main.ast"; echo '返回 界面.加一(41)' >> "$W/cases/f15/main.ast"; main_tail "$W/cases/f15/main.ast"
echo '[F15] helper carries the same package name'
build_run 'F15 same-name helper, no duplicate' "$W/cases/f15" "$W/cases/f15/main.ast" 42

# ---------------------------------------------------------------------------
# [F16] cyclic file import (a <-> b).
# ---------------------------------------------------------------------------
mkcase f16
pkg_head "$W/cases/f16/packages/ui.ast" demo.ui
echo '导入 "a.ast"' >> "$W/cases/f16/packages/ui.ast"
cat > "$W/cases/f16/packages/a.ast" <<'SRC'
导入 "b.ast"
SRC
cat > "$W/cases/f16/packages/b.ast" <<'SRC'
导入 "a.ast"
SRC
main_import_ui "$W/cases/f16/main.ast"; echo '返回 0' >> "$W/cases/f16/main.ast"; main_tail "$W/cases/f16/main.ast"
echo '[F16] cyclic file import'
expect_fail 'F16 cyclic file import' "$W/cases/f16" "$W/cases/f16/main.ast" "cyclic file import involving"

# ---------------------------------------------------------------------------
# [F17] English package file with include.
# ---------------------------------------------------------------------------
mkcase f17
cat > "$W/cases/f17/packages/ui.ast" <<'SRC'
// aster:language=en
package demo.math;
include "helper.ast";
fn callAddOne(value: i32): i32 { return addOne(value); }
SRC
cat > "$W/cases/f17/packages/helper.ast" <<'SRC'
fn addOne(value: i32): i32 { return value + 1; }
SRC
cat > "$W/cases/f17/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.callAddOne(41)
结束 方法
SRC
echo '[F17] English package file with include'
build_run 'F17 english include' "$W/cases/f17" "$W/cases/f17/main.ast" 42

# ---------------------------------------------------------------------------
# [F18] interface class in helper, implemented by a package class.
# ---------------------------------------------------------------------------
mkcase f18
pkg_head "$W/cases/f18/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/f18/packages/ui.ast"
cat >> "$W/cases/f18/packages/ui.ast" <<'SRC'
类 一号 : 可取值
方法 取值(): 整数
返回 11
结束 方法
结束 类
方法 取一号(): 整数
变量 v: 可取值 = 一号()
返回 v.取值()
结束 方法
SRC
cat > "$W/cases/f18/packages/helper.ast" <<'SRC'
接口类 可取值
方法 取值(): 整数
结束 接口类
SRC
main_import_ui "$W/cases/f18/main.ast"; echo '返回 界面.取一号()' >> "$W/cases/f18/main.ast"; main_tail "$W/cases/f18/main.ast"
echo '[F18] interface class in helper'
build_run_std 'F18 helper interface class' "$W/cases/f18" "$W/cases/f18/main.ast" 11

# ---------------------------------------------------------------------------
# [F19] root and package import the same helper (one global).
# ---------------------------------------------------------------------------
mkcase f19
pkg_head "$W/cases/f19/packages/ui.ast" demo.ui
echo '导入 "../shared.ast"' >> "$W/cases/f19/packages/ui.ast"
cat >> "$W/cases/f19/packages/ui.ast" <<'SRC'
方法 读数(): 整数
返回 计数
结束 方法
SRC
cat > "$W/cases/f19/shared.ast" <<'SRC'
变量 计数: 整数 = 41
SRC
cat > "$W/cases/f19/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
导入 "shared.ast"
方法 启动方法(): 整数
计数 = 42
返回 界面.读数()
结束 方法
SRC
echo '[F19] root and package import the same helper'
build_run 'F19 one shared global' "$W/cases/f19" "$W/cases/f19/main.ast" 42

# ---------------------------------------------------------------------------
# [F20] helper has its own module import.
# ---------------------------------------------------------------------------
mkcase f20
pkg_head "$W/cases/f20/packages/ui.ast" demo.ui
echo '导入 "helper2.ast"' >> "$W/cases/f20/packages/ui.ast"
cat > "$W/cases/f20/packages/helper2.ast" <<'SRC'
@导入("demo.other").别名("其他")
方法 调用加二(值: 整数): 整数
返回 其他.加二(值)
结束 方法
SRC
cat > "$W/cases/f20/packages/other.ast" <<'SRC'
包名 demo.other
方法 加二(值: 整数): 整数
返回 值 + 2
结束 方法
SRC
main_import_ui "$W/cases/f20/main.ast"; echo '返回 界面.调用加二(41)' >> "$W/cases/f20/main.ast"; main_tail "$W/cases/f20/main.ast"
echo '[F20] helper has its own module import'
build_run 'F20 helper module import' "$W/cases/f20" "$W/cases/f20/main.ast" 43

# ---------------------------------------------------------------------------
# [F22] project build: helper definitions are emitted by the TU importing
# the module; a second build reuses the cache; editing the helper rebuilds.
# ---------------------------------------------------------------------------
PROJ="$W/projbuild"
mkdir -p "$PROJ/src" "$PROJ/packages"
cat > "$PROJ/aster.proj" <<'EOF'
name pfproj
[language]
default = "zh"
allowed = ["zh", "en"]
src/main.ast
EOF
cat > "$PROJ/src/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
返回 界面.调用加一(41)
结束 方法
SRC
cat > "$PROJ/packages/ui.ast" <<'SRC'
包名 demo.ui
导入 "helper.ast"
方法 调用加一(值: 整数): 整数
返回 加一(值)
结束 方法
SRC
cat > "$PROJ/packages/helper.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
SRC
echo '[F22] project build with a package file import'
run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$PROJ" "$ASTER_BIN" build --module-dir packages
[ "$(cat "$W/r.rc")" = 0 ] || fail "F22 project build rc=$(cat "$W/r.rc") (see $W/r.err)"
grep -q '1 compiled, 0 reused' "$W/r.out" || fail "F22 first build did not compile 1 TU (see $W/r.out)"
ok 'F22 project build (1 compiled, 0 reused)'
rc=0; "$RUNNER" "$PROJ/build/pfproj" >/dev/null 2>&1 || rc=$?
[ "$rc" = 42 ] || fail "F22 project run rc=$rc, expected 42"
ok 'F22 project run returns 42'
run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$PROJ" "$ASTER_BIN" build --module-dir packages
[ "$(cat "$W/r.rc")" = 0 ] || fail "F22 second build rc=$(cat "$W/r.rc") (see $W/r.err)"
grep -q '0 compiled, 1 reused' "$W/r.out" || fail "F22 second build did not reuse the cache (see $W/r.out)"
ok 'F22 second build reuses the cache'
printf '\n' >> "$PROJ/packages/helper.ast"
run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$PROJ" "$ASTER_BIN" build --module-dir packages
[ "$(cat "$W/r.rc")" = 0 ] || fail "F22 rebuild after helper edit rc=$(cat "$W/r.rc") (see $W/r.err)"
grep -q '1 compiled, 0 reused' "$W/r.out" || fail "F22 helper edit did not rebuild the TU (see $W/r.out)"
ok 'F22 helper edit rebuilds the TU'
rc=0; "$RUNNER" "$PROJ/build/pfproj" >/dev/null 2>&1 || rc=$?
[ "$rc" = 42 ] || fail "F22 run after helper edit rc=$rc, expected 42"
ok 'F22 run after helper edit returns 42'

echo "PASS: package-file-imports-checks: $PASS_N cases"
