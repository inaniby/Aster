#!/bin/sh
# tests/closure-body-rewrite-checks.sh
#
# Closure bodies were not rewritten on package import:
# cnRewriteImportedExpression had no ClosureExpression branch — its generic
# fall-through only recurses into expression.children, while a closure body
# lives in expression.closure->body — so package symbols used inside a
# closure kept their bare names and lowering failed with [A-099]/[A-060]
# (see ~/workspace/cold-compile/closure-body-rewrite/PROGRESS.md §1–§2).
# A second, smaller gap lived in cnRewriteImportedType: a closure/function
# type string `closure(P): R` / `fn(P): R` naming a package type was returned
# unchanged (A-060), since only the `X<...>` generic form was understood.
#
# §3 fix (only src/aster.cpp, +59/−0):
# - cnRewriteImportedExpression gains a ClosureExpression branch: the
#   closure's return type and parameter types go through
#   cnRewriteImportedType, and the body statements go through
#   cnRewriteImportedStatement (same rules as method bodies; captures are
#   local names and are never renamed). A forward declaration is added
#   above it (the statement rewriter is defined below the expression one).
# - cnRewriteImportedType gains a `closure(`/`fn(` branch: split the
#   parameter list on top-level commas, rewrite each parameter type and the
#   return type after `):` recursively, reassemble in the same spelling.
#   It composes with the generic form through the recursion.
#
#   [C1] control: closure uses only a local (capture) — 42.
#   [C2] bare package-method call inside a closure — 42.
#   [C3] qualified call of another package's method inside a closure — 43.
#   [C4] bare package-global read inside a closure — 41.
#   [C5] closure parameter type is a package type alias — 42.
#   [C6] variable declared with a closure type naming a package alias — 42.
#   [C7] method parameter of closure type naming a package alias — 41.
#   [C8] method returning a closure type naming a package alias — 42.
#   [C9] bare layout call inside a closure — 0.
#   [C10] 键() inside a closure in an event body — build + callback symbol + 0
#         (already worked on the baseline: folding descends into closure
#         bodies and KeyRef values are never renamed — control).
#   [C11] nested closure, inner calls a package method — 41.
#   [C12] closure literal as a direct argument (English) — 42.
#   [C13] closure as a return value — 42.
#   [C14] closure assigned to a local, then passed as a value — 42.
#   [C15] closure in a helper file (file import), calling the helper's method — 42.
#   [C16] closure in a helper file, calling a method defined in ui.ast — 42.
#   [C17] English package file with a closure calling a package fn — 42.
#   [C18] closure captures a local AND calls a package method — 43.
#   [C19] negative: closure capturing a package global is still rejected
#         at parse time ('unknown closure capture: 计数').
#   [C20] closure in an event body calling a package method — build +
#         callback symbol + 0.
#   [C21] closure assigned inside a layout body — 0.
#   [C22] root control: closure calling a root method — 42.
#   [C23] package control: package method body (no closure) — 42.
#   [C24] root control (English): closure literal as a direct argument — 42.
#   [C25] root negative control: closure capturing a root global is still
#         rejected ('global variable cannot be captured; access it directly').
#   [C26] variable declared with a two-parameter closure type, both
#         parameters package aliases — 42.
#   [C27] method parameter of two-parameter closure type — 42.
#   [C28] method returning a two-parameter closure type — 42.
#   [C29] nested closure type: comma inside nested parens — 42.
#   [C30] generic parameter inside a two-parameter closure type — 42.
#   [C31] English two-parameter closure type with a package alias — 42.
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-cb, rebuilt from
#               src/aster.cpp unless CB_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-cb-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point CB_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN: with no
#               worktree change the suite would test the HEAD binary against itself.
#
# Override points (env vars): ASTER_BIN, CB_COLD_BIN, CB_NO_REBUILD=1,
# ASTER_KEY_DIR (fixed to $HOME/workspace/projects/Aster below; the signing
# key must be identical across every twin build).
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-cb}"
COLD_BIN="${CB_COLD_BIN:-$TMPD/aster-cb-base}"
RUNNER=${RUNNER:-$ROOT/tests/run-aarch64.sh}
W="$TMPD/cb-checks"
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
if [ "${CB_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "CB_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (CB_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${CB_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "CB_COLD_BIN is not executable: $COLD_BIN"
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
for needle in 'expression.closure->returnType' 'prefixLen'; do
    grep -qF -- "$needle" src/aster.cpp || fail "source guard missing: $needle"
done
ok 'source guards (closure-body branch + closure-type rewrite)'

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
# stdlib object: closures need `alloc`, so every run links it.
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
# link_run <label> <casedir> <expected-exit>: link-obj (+ stdlib + stubs) + qemu.
link_run() {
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
# [C1] control: closure uses only a local (capture).
# ---------------------------------------------------------------------------
mkcase c1
pkg_head "$W/cases/c1/packages/ui.ast" demo.ui
cat >> "$W/cases/c1/packages/ui.ast" <<'SRC'
方法 恒回调(): 整数
    变量 步长: 整数 = 2
    变量 回调: 闭包(整数): 整数 = 方法 [步长] (数值: 整数): 整数
        返回 数值 + 步长
    结束 方法
    返回 回调(40)
结束 方法
SRC
main_import_ui "$W/cases/c1/main.ast"; echo '返回 界面.恒回调()' >> "$W/cases/c1/main.ast"; main_tail "$W/cases/c1/main.ast"
echo '[C1] control: closure uses only a local'
build_run 'C1 closure, local only' "$W/cases/c1" "$W/cases/c1/main.ast" 42

# ---------------------------------------------------------------------------
# [C2] bare package-method call inside a closure.
# ---------------------------------------------------------------------------
mkcase c2
pkg_head "$W/cases/c2/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c2/packages/ui.ast"
cat >> "$W/cases/c2/packages/ui.ast" <<'SRC'
方法 调用加一(值: 整数): 整数
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    返回 回调(值)
结束 方法
SRC
main_import_ui "$W/cases/c2/main.ast"; echo '返回 界面.调用加一(41)' >> "$W/cases/c2/main.ast"; main_tail "$W/cases/c2/main.ast"
echo '[C2] bare package-method call inside a closure'
build_run 'C2 closure, bare method call' "$W/cases/c2" "$W/cases/c2/main.ast" 42

# ---------------------------------------------------------------------------
# [C3] qualified call of another package's method inside a closure.
# ---------------------------------------------------------------------------
mkcase c3
pkg_head "$W/cases/c3/packages/ui.ast" demo.ui
cat >> "$W/cases/c3/packages/ui.ast" <<'SRC'
@导入("demo.other").别名("其他")
方法 调用加二(值: 整数): 整数
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 其他.加二(数值)
    结束 方法
    返回 回调(值)
结束 方法
SRC
cat > "$W/cases/c3/packages/other.ast" <<'SRC'
包名 demo.other
方法 加二(值: 整数): 整数
返回 值 + 2
结束 方法
SRC
main_import_ui "$W/cases/c3/main.ast"; echo '返回 界面.调用加二(41)' >> "$W/cases/c3/main.ast"; main_tail "$W/cases/c3/main.ast"
echo '[C3] qualified call of another package inside a closure'
build_run 'C3 closure, qualified other-package call' "$W/cases/c3" "$W/cases/c3/main.ast" 43

# ---------------------------------------------------------------------------
# [C4] bare package-global read inside a closure.
# ---------------------------------------------------------------------------
mkcase c4
pkg_head "$W/cases/c4/packages/ui.ast" demo.ui
cat >> "$W/cases/c4/packages/ui.ast" <<'SRC'
变量 计数: 整数 = 41
方法 读计数(): 整数
    变量 回调: 闭包(): 整数 = 方法 [] (): 整数
        返回 计数
    结束 方法
    返回 回调()
结束 方法
SRC
main_import_ui "$W/cases/c4/main.ast"; echo '返回 界面.读计数()' >> "$W/cases/c4/main.ast"; main_tail "$W/cases/c4/main.ast"
echo '[C4] bare package-global read inside a closure'
build_run 'C4 closure, bare global read' "$W/cases/c4" "$W/cases/c4/main.ast" 41

# ---------------------------------------------------------------------------
# [C5] closure parameter type is a package type alias.
# ---------------------------------------------------------------------------
mkcase c5
pkg_head "$W/cases/c5/packages/ui.ast" demo.ui
cat >> "$W/cases/c5/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 分数回调(): 整数
    变量 回调: 闭包(分数): 整数 = 方法 [] (值: 分数): 整数
        返回 值 + 1
    结束 方法
    返回 回调(41)
结束 方法
SRC
main_import_ui "$W/cases/c5/main.ast"; echo '返回 界面.分数回调()' >> "$W/cases/c5/main.ast"; main_tail "$W/cases/c5/main.ast"
echo '[C5] closure parameter type is a package alias'
build_run 'C5 closure, alias parameter type' "$W/cases/c5" "$W/cases/c5/main.ast" 42

# ---------------------------------------------------------------------------
# [C6] variable declared with a closure type naming a package alias.
# ---------------------------------------------------------------------------
mkcase c6
pkg_head "$W/cases/c6/packages/ui.ast" demo.ui
cat >> "$W/cases/c6/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 声明回调(): 整数
    变量 回调: 闭包(分数): 整数 = 方法 [] (值: 分数): 整数
        返回 值 + 1
    结束 方法
    返回 回调(41)
结束 方法
SRC
main_import_ui "$W/cases/c6/main.ast"; echo '返回 界面.声明回调()' >> "$W/cases/c6/main.ast"; main_tail "$W/cases/c6/main.ast"
echo '[C6] variable declared with a closure type naming an alias'
build_run 'C6 closure, alias in declaration type' "$W/cases/c6" "$W/cases/c6/main.ast" 42

# ---------------------------------------------------------------------------
# [C7] method parameter of closure type naming a package alias.
# ---------------------------------------------------------------------------
mkcase c7
pkg_head "$W/cases/c7/packages/ui.ast" demo.ui
cat >> "$W/cases/c7/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 应用回调(回调: 闭包(分数): 整数): 整数
返回 回调(41)
结束 方法
SRC
cat > "$W/cases/c7/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 回调: 闭包(整数): 整数 = 方法 [] (值: 整数): 整数
    返回 值
结束 方法
返回 界面.应用回调(回调)
结束 方法
SRC
echo '[C7] method parameter of closure type naming an alias'
build_run 'C7 closure, alias in parameter type' "$W/cases/c7" "$W/cases/c7/main.ast" 41

# ---------------------------------------------------------------------------
# [C8] method returning a closure type naming a package alias.
# ---------------------------------------------------------------------------
mkcase c8
pkg_head "$W/cases/c8/packages/ui.ast" demo.ui
cat >> "$W/cases/c8/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 取分数回调(): 闭包(分数): 整数
返回 方法 [] (值: 分数): 整数
    返回 值 + 1
结束 方法
结束 方法
SRC
cat > "$W/cases/c8/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 回调: 闭包(整数): 整数 = 界面.取分数回调()
返回 回调(41)
结束 方法
SRC
echo '[C8] method returning a closure type naming an alias'
build_run 'C8 closure, alias in return type' "$W/cases/c8" "$W/cases/c8/main.ast" 42

# ---------------------------------------------------------------------------
# [C9] bare layout call inside a closure.
# ---------------------------------------------------------------------------
mkcase c9
pkg_head "$W/cases/c9/packages/ui.ast" demo.ui
layout_yiyi "$W/cases/c9/packages/ui.ast"
cat >> "$W/cases/c9/packages/ui.ast" <<'SRC'
方法 布局回调(): 整数
    变量 回调: 闭包(): 整数 = 方法 [] (): 整数
        返回 页一(0, 0)
    结束 方法
    返回 回调()
结束 方法
SRC
main_import_ui "$W/cases/c9/main.ast"; echo '返回 界面.布局回调()' >> "$W/cases/c9/main.ast"; main_tail "$W/cases/c9/main.ast"
echo '[C9] bare layout call inside a closure'
build_run 'C9 closure, bare layout call' "$W/cases/c9" "$W/cases/c9/main.ast" 0

# ---------------------------------------------------------------------------
# [C10] 键() inside a closure in an event body (control: already worked).
# ---------------------------------------------------------------------------
mkcase c10
pkg_head "$W/cases/c10/packages/ui.ast" demo.ui
layout_yiyi "$W/cases/c10/packages/ui.ast"
cat >> "$W/cases/c10/packages/ui.ast" <<'SRC'
事件 增加:被单击() {
    变量 回调: 闭包(): 整数 = 方法 [] (): 整数
        返回 键(增加)
    结束 方法
    变量 k: 整数 = 回调()
    刷新()
}
SRC
main_import_ui "$W/cases/c10/main.ast"; echo '返回 0' >> "$W/cases/c10/main.ast"; main_tail "$W/cases/c10/main.ast"
echo '[C10] 键() inside a closure in an event body'
build_only 'C10 closure with 键() in event body' "$W/cases/c10" "$W/cases/c10/main.ast"
expect_sym 'C10 event callback symbol present' "$W/cases/c10" "$EVT"
link_run 'C10 link + run' "$W/cases/c10" 0

# ---------------------------------------------------------------------------
# [C11] nested closure, inner calls a package method.
# ---------------------------------------------------------------------------
mkcase c11
pkg_head "$W/cases/c11/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c11/packages/ui.ast"
cat >> "$W/cases/c11/packages/ui.ast" <<'SRC'
方法 嵌套回调(): 整数
    变量 外: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        变量 内: 闭包(整数): 整数 = 方法 [] (值: 整数): 整数
            返回 加一(值)
        结束 方法
        返回 内(数值)
    结束 方法
    返回 外(40)
结束 方法
SRC
main_import_ui "$W/cases/c11/main.ast"; echo '返回 界面.嵌套回调()' >> "$W/cases/c11/main.ast"; main_tail "$W/cases/c11/main.ast"
echo '[C11] nested closure'
build_run 'C11 nested closure' "$W/cases/c11" "$W/cases/c11/main.ast" 41

# ---------------------------------------------------------------------------
# [C12] closure literal as a direct argument (English).
# ---------------------------------------------------------------------------
mkcase c12
cat > "$W/cases/c12/packages/ui.ast" <<'SRC'
// aster:language=en
package demo.math;
fn addOne(value: i32): i32 { return value + 1; }
fn apply(cb: closure(i32): i32): i32 { return cb(41); }
fn callApply(): i32 { return apply(fn [](n: i32): i32 { return addOne(n); }); }
SRC
cat > "$W/cases/c12/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.callApply()
结束 方法
SRC
echo '[C12] closure literal as a direct argument (English)'
build_run 'C12 closure, direct argument' "$W/cases/c12" "$W/cases/c12/main.ast" 42

# ---------------------------------------------------------------------------
# [C13] closure as a return value.
# ---------------------------------------------------------------------------
mkcase c13
pkg_head "$W/cases/c13/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c13/packages/ui.ast"
cat >> "$W/cases/c13/packages/ui.ast" <<'SRC'
方法 取回调(): 闭包(整数): 整数
返回 方法 [] (数值: 整数): 整数
    返回 加一(数值)
结束 方法
结束 方法
SRC
cat > "$W/cases/c13/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 回调: 闭包(整数): 整数 = 界面.取回调()
返回 回调(41)
结束 方法
SRC
echo '[C13] closure as a return value'
build_run 'C13 closure, return value' "$W/cases/c13" "$W/cases/c13/main.ast" 42

# ---------------------------------------------------------------------------
# [C14] closure assigned to a local, then passed as a value.
# ---------------------------------------------------------------------------
mkcase c14
pkg_head "$W/cases/c14/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c14/packages/ui.ast"
cat >> "$W/cases/c14/packages/ui.ast" <<'SRC'
方法 应用回调(回调: 闭包(整数): 整数): 整数
返回 回调(41)
结束 方法
方法 调用应用(): 整数
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    返回 应用回调(回调)
结束 方法
SRC
main_import_ui "$W/cases/c14/main.ast"; echo '返回 界面.调用应用()' >> "$W/cases/c14/main.ast"; main_tail "$W/cases/c14/main.ast"
echo '[C14] closure passed as a value'
build_run 'C14 closure, passed as value' "$W/cases/c14" "$W/cases/c14/main.ast" 42

# ---------------------------------------------------------------------------
# [C15] closure in a helper file, calling the helper's method.
# ---------------------------------------------------------------------------
mkcase c15
pkg_head "$W/cases/c15/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/c15/packages/ui.ast"
cat >> "$W/cases/c15/packages/ui.ast" <<'SRC'
方法 用闭包(值: 整数): 整数
返回 用助手闭包(值)
结束 方法
SRC
cat > "$W/cases/c15/packages/helper.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
方法 用助手闭包(值: 整数): 整数
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    返回 回调(值)
结束 方法
SRC
main_import_ui "$W/cases/c15/main.ast"; echo '返回 界面.用闭包(41)' >> "$W/cases/c15/main.ast"; main_tail "$W/cases/c15/main.ast"
echo '[C15] closure in a helper file'
build_run 'C15 helper closure' "$W/cases/c15" "$W/cases/c15/main.ast" 42

# ---------------------------------------------------------------------------
# [C16] closure in a helper file, calling a method defined in ui.ast.
# ---------------------------------------------------------------------------
mkcase c16
pkg_head "$W/cases/c16/packages/ui.ast" demo.ui
echo '导入 "helper.ast"' >> "$W/cases/c16/packages/ui.ast"
method_jiayi "$W/cases/c16/packages/ui.ast"
cat >> "$W/cases/c16/packages/ui.ast" <<'SRC'
方法 用闭包(值: 整数): 整数
返回 用助手闭包(值)
结束 方法
SRC
cat > "$W/cases/c16/packages/helper.ast" <<'SRC'
方法 用助手闭包(值: 整数): 整数
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    返回 回调(值)
结束 方法
SRC
main_import_ui "$W/cases/c16/main.ast"; echo '返回 界面.用闭包(41)' >> "$W/cases/c16/main.ast"; main_tail "$W/cases/c16/main.ast"
echo '[C16] helper closure calling a ui.ast method'
build_run 'C16 helper closure, ui.ast method' "$W/cases/c16" "$W/cases/c16/main.ast" 42

# ---------------------------------------------------------------------------
# [C17] English package file with a closure calling a package fn.
# ---------------------------------------------------------------------------
mkcase c17
cat > "$W/cases/c17/packages/ui.ast" <<'SRC'
// aster:language=en
package demo.math;
fn addOne(value: i32): i32 { return value + 1; }
fn callAddOne(value: i32): i32 {
let cb: closure(i32): i32 = fn [] (n: i32): i32 { return addOne(n); };
return cb(value);
}
SRC
cat > "$W/cases/c17/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.callAddOne(41)
结束 方法
SRC
echo '[C17] English package closure'
build_run 'C17 English closure' "$W/cases/c17" "$W/cases/c17/main.ast" 42

# ---------------------------------------------------------------------------
# [C18] closure captures a local AND calls a package method.
# ---------------------------------------------------------------------------
mkcase c18
pkg_head "$W/cases/c18/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c18/packages/ui.ast"
cat >> "$W/cases/c18/packages/ui.ast" <<'SRC'
方法 捕获调用(值: 整数): 整数
    变量 步长: 整数 = 2
    变量 回调: 闭包(整数): 整数 = 方法 [步长] (数值: 整数): 整数
        返回 加一(数值) + 步长
    结束 方法
    返回 回调(值)
结束 方法
SRC
main_import_ui "$W/cases/c18/main.ast"; echo '返回 界面.捕获调用(40)' >> "$W/cases/c18/main.ast"; main_tail "$W/cases/c18/main.ast"
echo '[C18] closure captures a local and calls a package method'
build_run 'C18 closure, capture + call' "$W/cases/c18" "$W/cases/c18/main.ast" 43

# ---------------------------------------------------------------------------
# [C19] negative: closure capturing a package global is still rejected.
# ---------------------------------------------------------------------------
mkcase c19
pkg_head "$W/cases/c19/packages/ui.ast" demo.ui
cat >> "$W/cases/c19/packages/ui.ast" <<'SRC'
变量 计数: 整数 = 41
方法 捕获全局(): 整数
    变量 回调: 闭包(): 整数 = 方法 [计数] (): 整数
        返回 计数
    结束 方法
    返回 回调()
结束 方法
SRC
main_import_ui "$W/cases/c19/main.ast"; echo '返回 界面.捕获全局()' >> "$W/cases/c19/main.ast"; main_tail "$W/cases/c19/main.ast"
echo '[C19] negative: closure capturing a package global'
expect_fail 'C19 global capture still rejected' "$W/cases/c19" "$W/cases/c19/main.ast" 'unknown closure capture: 计数'

# ---------------------------------------------------------------------------
# [C20] closure in an event body calling a package method.
# ---------------------------------------------------------------------------
mkcase c20
pkg_head "$W/cases/c20/packages/ui.ast" demo.ui
layout_yiyi "$W/cases/c20/packages/ui.ast"
method_jiayi "$W/cases/c20/packages/ui.ast"
cat >> "$W/cases/c20/packages/ui.ast" <<'SRC'
事件 增加:被单击() {
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    变量 结果: 整数 = 回调(41)
    刷新()
}
SRC
main_import_ui "$W/cases/c20/main.ast"; echo '返回 0' >> "$W/cases/c20/main.ast"; main_tail "$W/cases/c20/main.ast"
echo '[C20] closure in an event body'
build_only 'C20 closure in event body' "$W/cases/c20" "$W/cases/c20/main.ast"
expect_sym 'C20 event callback symbol present' "$W/cases/c20" "$EVT"
link_run 'C20 link + run' "$W/cases/c20" 0

# ---------------------------------------------------------------------------
# [C21] closure assigned inside a layout body.
# ---------------------------------------------------------------------------
mkcase c21
pkg_head "$W/cases/c21/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c21/packages/ui.ast"
cat >> "$W/cases/c21/packages/ui.ast" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    列 主列 {
        按钮 增加, 指针("加")
    }
}
方法 布局回调(): 整数
返回 0
结束 方法
SRC
main_import_ui "$W/cases/c21/main.ast"; echo '返回 界面.布局回调()' >> "$W/cases/c21/main.ast"; main_tail "$W/cases/c21/main.ast"
echo '[C21] closure inside a layout body'
build_run 'C21 closure in layout body' "$W/cases/c21" "$W/cases/c21/main.ast" 0

# ---------------------------------------------------------------------------
# [C22] root control: closure calling a root method.
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/c22"
cat > "$W/cases/c22/main.ast" <<'SRC'
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
方法 启动方法(): 整数
    变量 回调: 闭包(整数): 整数 = 方法 [] (数值: 整数): 整数
        返回 加一(数值)
    结束 方法
    返回 回调(41)
结束 方法
SRC
echo '[C22] root control'
build_run 'C22 root closure' "$W/cases/c22" "$W/cases/c22/main.ast" 42

# ---------------------------------------------------------------------------
# [C23] package control: package method body (no closure).
# ---------------------------------------------------------------------------
mkcase c23
pkg_head "$W/cases/c23/packages/ui.ast" demo.ui
method_jiayi "$W/cases/c23/packages/ui.ast"
cat >> "$W/cases/c23/packages/ui.ast" <<'SRC'
方法 调用加一(值: 整数): 整数
返回 加一(值)
结束 方法
SRC
main_import_ui "$W/cases/c23/main.ast"; echo '返回 界面.调用加一(41)' >> "$W/cases/c23/main.ast"; main_tail "$W/cases/c23/main.ast"
echo '[C23] package control (no closure)'
build_run 'C23 package method, no closure' "$W/cases/c23" "$W/cases/c23/main.ast" 42

# ---------------------------------------------------------------------------
# [C24] root control (English): closure literal as a direct argument.
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/c24"
cat > "$W/cases/c24/main.ast" <<'SRC'
// aster:language=en
fn addOne(value: i32): i32 { return value + 1; }
fn apply(cb: closure(i32): i32): i32 { return cb(41); }
fn main(): i32 {
return apply(fn [](n: i32): i32 { return addOne(n); });
}
SRC
echo '[C24] root control (English direct argument)'
build_run 'C24 root English direct argument' "$W/cases/c24" "$W/cases/c24/main.ast" 42

# ---------------------------------------------------------------------------
# [C25] root negative control: closure capturing a root global.
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/c25"
cat > "$W/cases/c25/main.ast" <<'SRC'
变量 计数: 整数 = 41
方法 启动方法(): 整数
    变量 回调: 闭包(): 整数 = 方法 [计数] (): 整数
        返回 计数
    结束 方法
    返回 回调()
结束 方法
SRC
echo '[C25] root negative control (global capture)'
expect_fail 'C25 root global capture still rejected' "$W/cases/c25" "$W/cases/c25/main.ast" 'global variable cannot be captured; access it directly: 计数'

# ---------------------------------------------------------------------------
# [C26] variable declared with a two-parameter closure type, both
# parameters package aliases (multi-parameter closure types: the
# closure-type branch splits on top-level commas).
# ---------------------------------------------------------------------------
mkcase c26
pkg_head "$W/cases/c26/packages/ui.ast" demo.ui
cat >> "$W/cases/c26/packages/ui.ast" <<'SRC'
类型 分数 = 整数
类型 步长 = 整数
方法 双参回调(): 整数
    变量 回调: 闭包(分数, 步长): 整数 = 方法 [] (值: 分数, 步: 步长): 整数
        返回 值 + 步
    结束 方法
    返回 回调(41, 1)
结束 方法
SRC
main_import_ui "$W/cases/c26/main.ast"; echo '返回 界面.双参回调()' >> "$W/cases/c26/main.ast"; main_tail "$W/cases/c26/main.ast"
echo '[C26] variable declared with closure(分数, 步长): 整数'
build_run 'C26 two-param closure type, declaration' "$W/cases/c26" "$W/cases/c26/main.ast" 42

# ---------------------------------------------------------------------------
# [C27] method parameter of two-parameter closure type (alias first).
# ---------------------------------------------------------------------------
mkcase c27
pkg_head "$W/cases/c27/packages/ui.ast" demo.ui
cat >> "$W/cases/c27/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 应用回调(回调: 闭包(分数, 整数): 整数): 整数
返回 回调(41, 1)
结束 方法
SRC
cat > "$W/cases/c27/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 回调: 闭包(整数, 整数): 整数 = 方法 [] (值: 整数, 步: 整数): 整数
    返回 值 + 步
结束 方法
返回 界面.应用回调(回调)
结束 方法
SRC
echo '[C27] method parameter of closure(分数, 整数): 整数'
build_run 'C27 two-param closure type, parameter' "$W/cases/c27" "$W/cases/c27/main.ast" 42

# ---------------------------------------------------------------------------
# [C28] method returning a two-parameter closure type.
# ---------------------------------------------------------------------------
mkcase c28
pkg_head "$W/cases/c28/packages/ui.ast" demo.ui
cat >> "$W/cases/c28/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 取回调(): 闭包(分数, 整数): 整数
返回 方法 [] (值: 分数, 步: 整数): 整数
    返回 值 + 步
结束 方法
结束 方法
SRC
cat > "$W/cases/c28/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 回调: 闭包(整数, 整数): 整数 = 界面.取回调()
返回 回调(41, 1)
结束 方法
SRC
echo '[C28] method returning closure(分数, 整数): 整数'
build_run 'C28 two-param closure type, return' "$W/cases/c28" "$W/cases/c28/main.ast" 42

# ---------------------------------------------------------------------------
# [C29] nested closure type: the comma inside nested parens must not split.
# ---------------------------------------------------------------------------
mkcase c29
pkg_head "$W/cases/c29/packages/ui.ast" demo.ui
cat >> "$W/cases/c29/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 嵌套回调(): 整数
    变量 内: 闭包(分数): 整数 = 方法 [] (值: 分数): 整数
        返回 值 + 1
    结束 方法
    变量 回调: 闭包(闭包(分数): 整数, 整数): 整数 = 方法 [] (内闭: 闭包(分数): 整数, 步: 整数): 整数
        返回 内闭(41) + 步
    结束 方法
    返回 回调(内, 0)
结束 方法
SRC
main_import_ui "$W/cases/c29/main.ast"; echo '返回 界面.嵌套回调()' >> "$W/cases/c29/main.ast"; main_tail "$W/cases/c29/main.ast"
echo '[C29] nested closure type closure(closure(分数): 整数, 整数): 整数'
build_run 'C29 nested closure type' "$W/cases/c29" "$W/cases/c29/main.ast" 42

# ---------------------------------------------------------------------------
# [C30] generic parameter inside a two-parameter closure type.
# ---------------------------------------------------------------------------
mkcase c30
pkg_head "$W/cases/c30/packages/ui.ast" demo.ui
cat >> "$W/cases/c30/packages/ui.ast" <<'SRC'
类型 分数 = 整数
方法 指针回调(): 整数
    变量 回调: 闭包(指针<分数>, 整数): 整数 = 方法 [] (值: 指针<分数>, 步: 整数): 整数
        返回 步 + 41
    结束 方法
    返回 回调(空, 1)
结束 方法
SRC
main_import_ui "$W/cases/c30/main.ast"; echo '返回 界面.指针回调()' >> "$W/cases/c30/main.ast"; main_tail "$W/cases/c30/main.ast"
echo '[C30] closure(指针<分数>, 整数): 整数'
build_run 'C30 generic inside two-param closure type' "$W/cases/c30" "$W/cases/c30/main.ast" 42

# ---------------------------------------------------------------------------
# [C31] English two-parameter closure type with a package alias.
# ---------------------------------------------------------------------------
mkcase c31
cat > "$W/cases/c31/packages/ui.ast" <<'SRC'
// aster:language=en
package demo.math;
type Fraction = i32;
fn apply(cb: closure(Fraction, i32): i32): i32 { return cb(41, 1); }
fn callApply(): i32 {
let cb: closure(Fraction, i32): i32 = fn [] (v: Fraction, s: i32): i32 { return v + s; };
return apply(cb);
}
SRC
cat > "$W/cases/c31/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.callApply()
结束 方法
SRC
echo '[C31] English closure(Fraction, i32): i32'
build_run 'C31 English two-param closure type' "$W/cases/c31" "$W/cases/c31/main.ast" 42

echo "PASS: closure-body-rewrite-checks: $PASS_N cases"
