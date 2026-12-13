#!/bin/sh
# tests/event-node-affiliation-checks.sh
#
# Cross-package same-name node ambiguity: an event block names only its
# node, so importing a package B whose layout holds a same-name node broke
# package A's event (ambiguity error on the program-wide name table).
# The parser now records the owning layout on EventBlockDeclaration
# (the single layout in the same source file holding such a node) and the
# lowering prefers that layout's node (see
# ~/workspace/cold-compile/event-node-affiliation/PROGRESS.md §2).
#
#   [E1] A/B packages: A has layout+event on 增加, B has layout with 增加
#        and no event — builds, links, runs 0, one event callback (A's).
#   [E2] single file, two layouts with 增加 + one event — STILL ambiguous
#        (genuine same-file ambiguity; the event has no owning layout).
#   [E3] event body uses 键(增加) under the same A/B conflict — builds
#        (the body folds against the event's own layout).
#   [E4] event BEFORE its layout in the root file + a conflicting package
#        layout — builds (affiliation is computed after parsing, order-free).
#   [E5] same package, two files: layout in ui.ast, event in extra.ast —
#        builds (no owner in the event's file; the global fallback resolves
#        the unique node). The event file must NOT redeclare the struct /
#        externals: two files of one package reject duplicate methods.
#   [E6] root event, node only in the package layout — builds (fallback).
#   [E7] both packages have layout+event on 增加 (old L10e) — builds, two
#        event callbacks, one per (prefixed) layout.
#   [E8] positive control: single package, layout+event, no conflict.
#   [E9] English mode: same A/B shape in English — builds.
#   [E10] unaffiliated event + two packages with the node — STILL ambiguous.
#   [E11] root 键(增加) with two packages — STILL ambiguous (L10b).
#   [E12] the event's own node is a Button while the other package's
#        same-name node is a Column (no callback): builds, so the (kind,
#        event) check ran against the OWN layout's node, not the other one.
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-ea, rebuilt from
#               src/aster.cpp unless EA_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-ea-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point EA_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN: with no
#               worktree change the suite would test the HEAD binary against itself.
#
# Override points (env vars): ASTER_BIN, EA_COLD_BIN, EA_NO_REBUILD=1,
# ASTER_KEY_DIR (fixed to $HOME/workspace/projects/Aster below; the signing
# key must be identical across every twin build).
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-ea}"
COLD_BIN="${EA_COLD_BIN:-$TMPD/aster-ea-base}"
RUNNER=${RUNNER:-$ROOT/tests/run-aarch64.sh}
W="$TMPD/ea-checks"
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
if [ "${EA_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "EA_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (EA_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${EA_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "EA_COLD_BIN is not executable: $COLD_BIN"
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
for needle in 'collectLayoutNodeNames'; do
    grep -qF -- "$needle" src/parser/cn_parser.cpp || fail "source guard missing: $needle"
done
for needle in 'event.layoutName' 'nodesByLayoutAndName.find(event.layoutName'; do
    grep -qF -- "$needle" src/ir/ir.cpp || fail "source guard missing: $needle"
done
ok 'source guards (affiliation: parser helper + merge rewrite + lowering lookup)'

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
link_run() {
    label=$1; dir=$2; expected=$3
    run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" link-obj "$dir/main.o" "$W/aui-stubs.o" -o "$dir/main"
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
# Event callbacks mangle to a hex starting with 5f5f61737465725f657674
# (the hex of "__aster_evt_").
expect_sym_count() { # <label> <casedir> <needle> <count>
    n=$(nm "$2/main.o" | awk '{print $NF}' | grep -cF -- "$3" || true)
    [ "$n" = "$4" ] || fail "$1: '$3' occurs $n times in $2/main.o, expected $4"
    ok "$1"
}
mkcase() { mkdir -p "$W/cases/$1/packages"; }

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
layout_yiyi_col() { # <file>: layout 页一 with a Column node 增加 (no callback).
    cat >> "$1" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 增加 {
        按钮 占位, 指针("占")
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
event_zengjia_key() { # <file>: event 增加:被单击 whose body uses 键(增加).
    cat >> "$1" <<'SRC'
事件 增加:被单击() {
    变量 k: 整数 = 键(增加)
    刷新()
}
SRC
}
main_two_imports() { # <file>
    cat > "$1" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
返回 0
结束 方法
SRC
}
main_one_import() { # <file>
    cat > "$1" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
返回 0
结束 方法
SRC
}
# Root file prelude: the struct + g_app + externals a root file needs when
# it carries its own layout/event (the package's copies are prefixed away).
root_prelude() { # <file>: appends the prelude to $1.
    cat >> "$1" <<'SRC'
结构 应用
计数: 整数
结束 结构
变量 g_app: 应用 = 应用 { 0 }
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
外部("aui_invalidate") 方法 刷新(): 整数
SRC
}
EVT=5f5f61737465725f657674

# ---------------------------------------------------------------------------
# [E1] A/B packages: A has layout+event on 增加, B has layout with 增加.
# ---------------------------------------------------------------------------
mkcase e1
pkg_head "$W/cases/e1/packages/ui.ast" demo.ui; event_zengjia "$W/cases/e1/packages/ui.ast"; layout_yiyi "$W/cases/e1/packages/ui.ast"
pkg_head "$W/cases/e1/packages/other.ast" demo.other; layout_yiyi "$W/cases/e1/packages/other.ast"
main_two_imports "$W/cases/e1/main.ast"
build_run 'E1 A event survives B same-name node' "$W/cases/e1" "$W/cases/e1/main.ast" 0
expect_sym_count 'E1 one event callback (A layout)' "$W/cases/e1" "$EVT" 1

# ---------------------------------------------------------------------------
# [E2] single file, two layouts with 增加 + one event — still ambiguous.
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/e2"
root_prelude "$W/cases/e2/main.ast"
cat >> "$W/cases/e2/main.ast" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
布局 页二(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
事件 增加:被单击() {
    刷新()
}
方法 启动方法(): 整数
返回 0
结束 方法
SRC
expect_fail 'E2 same-file two layouts still ambiguous' "$W/cases/e2" "$W/cases/e2/main.ast" "事件块引用的节点 '增加' 有歧义"

# ---------------------------------------------------------------------------
# [E3] event body uses 键(增加) under the same A/B conflict.
# ---------------------------------------------------------------------------
mkcase e3
pkg_head "$W/cases/e3/packages/ui.ast" demo.ui; event_zengjia_key "$W/cases/e3/packages/ui.ast"; layout_yiyi "$W/cases/e3/packages/ui.ast"
pkg_head "$W/cases/e3/packages/other.ast" demo.other; layout_yiyi "$W/cases/e3/packages/other.ast"
main_two_imports "$W/cases/e3/main.ast"
build_run 'E3 event-body 键(增加) resolves to own layout' "$W/cases/e3" "$W/cases/e3/main.ast" 0
expect_sym_count 'E3 one event callback (A layout)' "$W/cases/e3" "$EVT" 1

# ---------------------------------------------------------------------------
# [E4] event BEFORE its layout in the root file + a conflicting package.
# ---------------------------------------------------------------------------
mkcase e4
pkg_head "$W/cases/e4/packages/other.ast" demo.other; layout_yiyi "$W/cases/e4/packages/other.ast"
cat > "$W/cases/e4/main.ast" <<'SRC'
@导入("demo.other").别名("其他")
SRC
root_prelude "$W/cases/e4/main.ast"
cat >> "$W/cases/e4/main.ast" <<'SRC'
事件 增加:被单击() {
    刷新()
}
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
方法 启动方法(): 整数
返回 0
结束 方法
SRC
build_run 'E4 event before layout still finds own layout' "$W/cases/e4" "$W/cases/e4/main.ast" 0
expect_sym_count 'E4 one event callback (root layout)' "$W/cases/e4" "$EVT" 1

# ---------------------------------------------------------------------------
# [E5] same package, two files: layout in ui.ast, event in extra.ast.
# ---------------------------------------------------------------------------
mkcase e5
pkg_head "$W/cases/e5/packages/ui.ast" demo.ui; layout_yiyi "$W/cases/e5/packages/ui.ast"
cat > "$W/cases/e5/packages/extra.ast" <<'EOF'
包名 demo.ui
EOF
event_zengjia "$W/cases/e5/packages/extra.ast"
main_one_import "$W/cases/e5/main.ast"
build_run 'E5 same-package multi-file event (fallback)' "$W/cases/e5" "$W/cases/e5/main.ast" 0
expect_sym_count 'E5 one event callback' "$W/cases/e5" "$EVT" 1

# ---------------------------------------------------------------------------
# [E6] root event, node only in the package layout (fallback).
# ---------------------------------------------------------------------------
mkcase e6
pkg_head "$W/cases/e6/packages/ui.ast" demo.ui; layout_yiyi "$W/cases/e6/packages/ui.ast"
cat > "$W/cases/e6/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
SRC
root_prelude "$W/cases/e6/main.ast"
cat >> "$W/cases/e6/main.ast" <<'SRC'
事件 增加:被单击() {
    刷新()
}
方法 启动方法(): 整数
返回 0
结束 方法
SRC
build_run 'E6 root event to package node (fallback)' "$W/cases/e6" "$W/cases/e6/main.ast" 0
expect_sym_count 'E6 one event callback' "$W/cases/e6" "$EVT" 1

# ---------------------------------------------------------------------------
# [E7] both packages have layout+event on 增加 (old L10e).
# ---------------------------------------------------------------------------
mkcase e7
pkg_head "$W/cases/e7/packages/ui.ast" demo.ui; event_zengjia "$W/cases/e7/packages/ui.ast"; layout_yiyi "$W/cases/e7/packages/ui.ast"
pkg_head "$W/cases/e7/packages/other.ast" demo.other; event_zengjia "$W/cases/e7/packages/other.ast"; layout_yiyi "$W/cases/e7/packages/other.ast"
main_two_imports "$W/cases/e7/main.ast"
build_run 'E7 two packages each event on 增加' "$W/cases/e7" "$W/cases/e7/main.ast" 0
expect_sym_count 'E7 two event callbacks, one per layout' "$W/cases/e7" "$EVT" 2

# ---------------------------------------------------------------------------
# [E8] positive control: single package, layout+event, no conflict.
# ---------------------------------------------------------------------------
mkcase e8
pkg_head "$W/cases/e8/packages/ui.ast" demo.ui; event_zengjia "$W/cases/e8/packages/ui.ast"; layout_yiyi "$W/cases/e8/packages/ui.ast"
main_one_import "$W/cases/e8/main.ast"
build_run 'E8 single package control' "$W/cases/e8" "$W/cases/e8/main.ast" 0
expect_sym_count 'E8 one event callback' "$W/cases/e8" "$EVT" 1

# ---------------------------------------------------------------------------
# [E9] English mode: the same A/B shape in English.
# ---------------------------------------------------------------------------
mkcase e9
cat > "$W/cases/e9/packages/ui.ast" <<'SRC'
// aster:language=en
package demo.ui;
struct App {
    count: i32,
    tab: i32,
    lang: i32,
    notify: i32,
    promo: i32,
    slider: i32,
    sel_open: i32
}
let g_app: App = App { 0, 0, 0, 1, 0, 500, 0 };
extern fn aui_column(key: i32) : i32;
extern fn aui_button(key: i32, text: ptr, cb: fn(ptr): i32, user: ptr) : i32;
extern fn aui_end() : i32;
extern fn aui_invalidate() : i32;
layout PageOne(s: ptr<App>, user: ptr) : View {
    Column MainCol {
        Button Add, ptr("Add")
    }
}
event Add:tap() {
    aui_invalidate();
}
SRC
cat > "$W/cases/e9/packages/other.ast" <<'SRC'
// aster:language=en
package demo.other;
struct App {
    count: i32,
    tab: i32,
    lang: i32,
    notify: i32,
    promo: i32,
    slider: i32,
    sel_open: i32
}
let g_app: App = App { 0, 0, 0, 1, 0, 500, 0 };
extern fn aui_column(key: i32) : i32;
extern fn aui_button(key: i32, text: ptr, cb: fn(ptr): i32, user: ptr) : i32;
extern fn aui_end() : i32;
extern fn aui_invalidate() : i32;
layout PageOne(s: ptr<App>, user: ptr) : View {
    Column MainCol {
        Button Add, ptr("Add")
    }
}
SRC
cat > "$W/cases/e9/main.ast" <<'SRC'
// aster:language=en
@import("demo.ui").alias("ui")
@import("demo.other").alias("other")
fn main(): i32 { return 0; }
SRC
build_run 'E9 English A/B same-name node' "$W/cases/e9" "$W/cases/e9/main.ast" 0
expect_sym_count 'E9 one event callback (A layout)' "$W/cases/e9" "$EVT" 1

# ---------------------------------------------------------------------------
# [E10] unaffiliated event + two packages with the node — still ambiguous.
# ---------------------------------------------------------------------------
mkcase e10
pkg_head "$W/cases/e10/packages/ui.ast" demo.ui; layout_yiyi "$W/cases/e10/packages/ui.ast"
pkg_head "$W/cases/e10/packages/other.ast" demo.other; layout_yiyi "$W/cases/e10/packages/other.ast"
cat > "$W/cases/e10/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
SRC
root_prelude "$W/cases/e10/main.ast"
cat >> "$W/cases/e10/main.ast" <<'SRC'
事件 增加:被单击() {
    刷新()
}
方法 启动方法(): 整数
返回 0
结束 方法
SRC
expect_fail 'E10 unaffiliated event still ambiguous' "$W/cases/e10" "$W/cases/e10/main.ast" "事件块引用的节点 '增加' 有歧义"

# ---------------------------------------------------------------------------
# [E11] root 键(增加) with two packages — still ambiguous (L10b).
# ---------------------------------------------------------------------------
mkcase e11
pkg_head "$W/cases/e11/packages/ui.ast" demo.ui; layout_yiyi "$W/cases/e11/packages/ui.ast"
pkg_head "$W/cases/e11/packages/other.ast" demo.other; layout_yiyi "$W/cases/e11/packages/other.ast"
cat > "$W/cases/e11/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
变量 k: 整数 = 键(增加)
返回 k
结束 方法
SRC
expect_fail 'E11 root 键(增加) still ambiguous' "$W/cases/e11" "$W/cases/e11/main.ast" "键('增加') 有歧义"

# ---------------------------------------------------------------------------
# [E12] own node is a Button, the other package's same-name node is a
# Column (no callback): the (kind, event) check must run against the OWN
# layout's node, so the build passes instead of failing "no callback".
# ---------------------------------------------------------------------------
mkcase e12
pkg_head "$W/cases/e12/packages/ui.ast" demo.ui; event_zengjia "$W/cases/e12/packages/ui.ast"; layout_yiyi "$W/cases/e12/packages/ui.ast"
pkg_head "$W/cases/e12/packages/other.ast" demo.other; layout_yiyi_col "$W/cases/e12/packages/other.ast"
main_two_imports "$W/cases/e12/main.ast"
build_run 'E12 kind check runs against own node' "$W/cases/e12" "$W/cases/e12/main.ast" 0
expect_sym_count 'E12 one event callback (A layout)' "$W/cases/e12" "$EVT" 1

echo "PASS: event-node-affiliation-checks: $PASS_N cases"
