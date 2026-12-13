#!/bin/sh
# tests/package-layouts-events-checks.sh
#
# 包文件布局/事件跨包导入静默丢失（~/workspace/cold-compile/package-layouts-events-complete/ §1–§3）：
# cnResolvePackageImports 从头建 merged，只拷 structures/classes/interfaces/enums/methods/globals/aliases，
# 没拷 layouts/events；CnImportedModule 也没有 layouts/events 容器；文件级导入
# cnMergeFileImportInto 同样丢。包内布局/事件与主文件自己的布局/事件在有
# @导入 的程序里全部丢失（不引用时静默丢，引用布局方法时报 [A-020]）。
#
# §3 修复（只动 src/aster.cpp，+141/−15）：CnImportedModule 加 layouts 表
# （原名→{前缀名, 可见性}），收集循环 emplace + `duplicate package layout: `
# 抛错，cnRewriteImportedProgram 加布局/事件重写循环（含 NodeRow 子块递归与
# 修饰符感知），限定/裸调用分支加 layouts 查询（非公开报
# `layout '…' is not public in package '…'`；未知成员 A-020 文本补 `layout, `），
# merged 两处与 cnMergeFileImportInto 各补 layouts/events insert，
# cnRewriteImportedType 补泛型内层改写（3b，方法与布局共有缺口）。
#
#   [P1] §1 回归 L1/L2/L3/L4/L4b：包布局/事件符号出现（qemu 42/0），L3 由硬错
#        转限定调用正例，L4 包事件遇根同名节点各解析到自家布局（事件归属修复；
#        旧行为报 26312 歧义错），L4b 根布局保留。
#   [P2] 包内自用 L6/L6b：包方法裸调包布局、布局子块裸调包方法、事件体读包
#        全局、布局参数用包内类型、包布局限定调另一包方法。
#   [P3] 限定访问 L7：公开布局限定调用过；隐藏布局报 layout … is not public；
#        未知成员报 A-020 新文本。
#   [P4] 同名 L8a/L8b/L8c：两包同名布局各调各的；根与包同名布局各调各的；
#        同包两文件同名布局报 duplicate package layout: 页一。
#   [P5] 同名跨种 L9a/L9b/L9c：包内布局与方法同名报 26240 行错；布局与类
#        同名单文件与包版均报 class name conflicts with a method。
#   [P6] 值位置 L5：单文件与包版布局作函数值均过。
#   [P7] 歧义 L10a/L10b/L10c/L10e：两包同名节点无人引用过；根 键(增加) 报
#        25745 歧义错；布局体内 键(增加) 本布局胜出；两包同名节点各有事件
#        各解析到自家布局（事件归属修复；旧行为报 26312 歧义错）。
#   [P8] 程序级检查 L11a–d：包布局名 main 通过且限定调用成立；包布局返回
#        整数报 26245 行错；同包重复事件块报 26368 行错；跨包同事件种节点名
#        不同时两事件并存。
#   [P9] 修饰符 L12a/L12b：包方法与修饰符同名时修饰符不被改写、位置参数被
#        改写；赋值形态行内项解析层即不可构造（[A-011]）。
#   [P10] 文件级导入 L13a/L13b：导入带布局/事件的文件保留布局；两文件同名
#         布局经文件导入合并报 26236 行错。
#   [P11] 显式 key L14a：两包节点同一 键 = 7 报 key 碰撞错。
#   [P12] 隐藏布局事件 L14b：隐藏布局的事件随布局合并（符号存在），包内自用过。
#   [P13] 回归（aliases/registry/diag/sema 旧套件重跑）不在本套件内，由 §4
#         在套件外逐项跑并记录；本套件只覆盖布局/事件行为本身。
#   [P14] complete 记录：包布局在 complete 里显示为原名（B 项 §2.8）由
#         tests/package-complete-checks.sh 覆盖，不在本套件内断言。
#
# Fixtures: 与 §1/§3 probes/L1–L14 逐字节相同（L10b 除外：探针夹具的
# packages/packages/ 嵌套副本致收集层先报 `duplicate package method: 列`，
# 永不到达 25745 检查；本套件用干净夹具断言 25745 歧义错，见 §3.5 更正）。
# L12b 的赋值形态在解析层即报 [A-011]，不可构造（§3.2 P9）。
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-le, rebuilt from
#               src/aster.cpp unless LE_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-le-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point LE_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN: with no
#               worktree change the suite would test the HEAD binary against itself.
#
# Override points (env vars): ASTER_BIN, LE_COLD_BIN, LE_NO_REBUILD=1,
# ASTER_KEY_DIR (fixed to $HOME/workspace/projects/Aster below; the signing
# key must be identical across every twin build).
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-le}"
COLD_BIN="${LE_COLD_BIN:-$TMPD/aster-le-base}"
RUNNER=${RUNNER:-$ROOT/tests/run-aarch64.sh}
W="$TMPD/le-checks"
rm -rf "$W"; mkdir -p "$W/cases" "$W/complete"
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
if [ "${LE_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "LE_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (LE_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${LE_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "LE_COLD_BIN is not executable: $COLD_BIN"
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
for needle in \
    'CnImportedLayout' \
    'duplicate package layout: ' \
    'merged.layouts' \
    'merged.events' \
    'cnMergeFileImportInto' \
    'target.layouts.insert' \
    'target.events.insert'; do
    grep -qF -- "$needle" src/ir/ir.cpp || fail "source guard missing: $needle"
done
ok 'source guards (layout table + dup error + merged/file inserts)'

# aui framework stubs: lowered layouts call aui_column / aui_button /
# aui_end / aui_invalidate / aui_gap. Real behaviour lives in the
# framework; stubs only return 0 so link+qemu can verify return codes.
# Assembled with aarch64-linux-gnu-as; the .o must have .data/.bss
# stripped, otherwise link-obj rejects the section attributes (§3).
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
# Layout symbols are mangled __aster_cn_<utf8 hex>; a prefixed (package)
# layout's hex starts with the hex of "__aster_mod_…" and ends with the
# hex of the layout name, while a root layout mangles to exactly
# __aster_cn_<name hex>. Event callbacks mangle to a hex starting with
# 5f5f61737465725f657674 (the hex of "__aster_evt_").
expect_sym() { # <label> <casedir> <needle>
    nm "$2/main.o" | awk '{print $NF}' | grep -qF -- "$3" || fail "$1: symbol '$3' absent from $2/main.o"
    ok "$1"
}
expect_no_sym() { # <label> <casedir> <needle>
    if nm "$2/main.o" | awk '{print $NF}' | grep -qF -- "$3"; then fail "$1: symbol '$3' unexpectedly present in $2/main.o"; fi
    ok "$1"
}
expect_sym_prefixed_layout() { # <label> <casedir> <name-hex> [prefix-hex]:
    # a symbol exists whose mangled form is __aster_cn_<hex of
    # "__aster_mod_<pkghex>_<name>">. The package name is hexed twice
    # (once into the prefix string, once by the ABI mangler), so the
    # default prefix hex below is the double-hexed demo.ui prefix.
    # (A bare root layout of the same name may legitimately coexist.)
    label=$1; dir=$2; hex=$3
    prefixhex=${4:-5f5f61737465725f6d6f645f36343635366436663265373536395f}
    nm "$dir/main.o" | awk '{print $NF}' | grep -qF -- "${prefixhex}${hex}" || fail "$label: no prefixed layout symbol for '$hex' in $dir/main.o"
    ok "$label"
}
expect_sym_count() { # <label> <casedir> <needle> <count>
    n=$(nm "$2/main.o" | awk '{print $NF}' | grep -cF -- "$3" || true)
    [ "$n" = "$4" ] || fail "$1: '$3' occurs $n times in $2/main.o, expected $4"
    ok "$1"
}
mkcase() { mkdir -p "$W/cases/$1/packages"; }

# The 应用 struct + g_app + the four aui externals shared by most package
# fixtures (byte-identical to probes/L1/packages/ui.ast head).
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
# The full L1 package: struct + g_app + externals + 加一 + event + layout.
pkg_ui_full() { pkg_head "$1" demo.ui; method_jiayi "$1"; event_zengjia "$1"; layout_yiyi "$1"; }
# L2 package: same but no 加一 method.
pkg_ui_only() { pkg_head "$1" demo.ui; event_zengjia "$1"; layout_yiyi "$1"; }
# L7 package: full package + a hidden layout 页藏 (node 增加藏, so it does
# not trip the Q6 same-node ambiguity against 页一's 增加).
pkg_ui_hidden() {
    pkg_ui_full "$1"
    cat >> "$1" <<'SRC'
@隐藏
布局 页藏(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加藏, 指针("加")
    }
}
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
# [P1] §1 regression L1/L2/L3/L4/L4b.
# ---------------------------------------------------------------------------
mkcase l1
pkg_ui_full "$W/cases/l1/packages/ui.ast"
main_import_ui "$W/cases/l1/main.ast"
cat >> "$W/cases/l1/main.ast" <<'SRC'
返回 界面.加一(41)
SRC
main_tail "$W/cases/l1/main.ast"
mkcase l2
pkg_ui_only "$W/cases/l2/packages/ui-only.ast"
main_import_ui "$W/cases/l2/main.ast"
cat >> "$W/cases/l2/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l2/main.ast"
mkcase l3
pkg_ui_full "$W/cases/l3/packages/ui.ast"
main_import_ui "$W/cases/l3/main.ast"
cat >> "$W/cases/l3/main.ast" <<'SRC'
变量 v: 指针 = 0
返回 界面.页一(v, v)
SRC
main_tail "$W/cases/l3/main.ast"
mkcase l4
pkg_ui_full "$W/cases/l4/packages/ui.ast"
cat > "$W/cases/l4/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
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
布局 页二(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
方法 启动方法(): 整数
返回 界面.加一(41)
结束 方法
SRC
mkcase l4b
pkg_ui_full "$W/cases/l4b/packages/ui.ast"
cat > "$W/cases/l4b/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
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
布局 页二(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 加二, 指针("加")
    }
}
方法 启动方法(): 整数
返回 界面.加一(41)
结束 方法
SRC

echo '[P1] §1 regression: package layout/event survive a module import'
build_only 'L1 package layout+event+method builds' "$W/cases/l1" "$W/cases/l1/main.ast"
expect_sym_prefixed_layout 'L1 layout 页一 is the prefixed symbol' "$W/cases/l1" 'e9a1b5e4b880'
expect_sym 'L1 event callback symbol present' "$W/cases/l1" '5f5f61737465725f657674'
link_run 'L1 run returns 42' "$W/cases/l1" 42
build_only 'L2 layout/event-only package builds' "$W/cases/l2" "$W/cases/l2/main.ast"
expect_sym_prefixed_layout 'L2 layout 页一 is the prefixed symbol' "$W/cases/l2" 'e9a1b5e4b880'
expect_sym 'L2 event callback symbol present' "$W/cases/l2" '5f5f61737465725f657674'
link_run 'L2 run returns 0' "$W/cases/l2" 0
build_run 'L3 qualified layout call is now legal' "$W/cases/l3" "$W/cases/l3/main.ast" 0
build_run 'L4 package event + root same node resolves to own layout' "$W/cases/l4" "$W/cases/l4/main.ast" 42
expect_sym_count 'L4 one event callback (package layout)' "$W/cases/l4" '5f5f61737465725f657674' 1
build_only 'L4b root layout builds' "$W/cases/l4b" "$W/cases/l4b/main.ast"
expect_sym 'L4b root layout 页二 kept (bare symbol)' "$W/cases/l4b" '__aster_cn_e9a1b5e4ba8c'
expect_sym_prefixed_layout 'L4b package layout 页一 prefixed' "$W/cases/l4b" 'e9a1b5e4b880'
expect_sym 'L4b package event callback present' "$W/cases/l4b" '5f5f61737465725f657674'
link_run 'L4b run returns 42' "$W/cases/l4b" 42

# ---------------------------------------------------------------------------
# [P2] 包内自用 L6/L6b.
# ---------------------------------------------------------------------------
mkcase l6
cat > "$W/cases/l6/packages/ui.ast" <<'SRC'
包名 demo.ui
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
方法 加一(值: 整数): 整数
返回 值 + 1
结束 方法
方法 调用页(v: 指针<应用>): 整数
返回 页一(v, v)
结束 方法
事件 增加:被单击() {
    刷新()
    变量 c: 整数 = g_app.计数
    返回 c
}
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
        刷新()
    }
}
SRC
main_import_ui "$W/cases/l6/main.ast"
cat >> "$W/cases/l6/main.ast" <<'SRC'
返回 界面.调用页(0)
SRC
main_tail "$W/cases/l6/main.ast"
mkcase l6b
cat > "$W/cases/l6b/packages/ui.ast" <<'SRC'
包名 demo.ui
@导入("demo.other").别名("其他")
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
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
        其他.加二(1)
    }
}
SRC
cat > "$W/cases/l6b/packages/other.ast" <<'SRC'
包名 demo.other
方法 加二(值: 整数): 整数
返回 值 + 2
结束 方法
SRC
main_import_ui "$W/cases/l6b/main.ast"
cat >> "$W/cases/l6b/main.ast" <<'SRC'
返回 界面.页一(0, 0)
SRC
main_tail "$W/cases/l6b/main.ast"

echo '[P2] package self-use: bare calls, event reads a global, typed params'
build_run 'L6 method calls package layout bare' "$W/cases/l6" "$W/cases/l6/main.ast" 0
build_run 'L6b layout row calls another package qualified' "$W/cases/l6b" "$W/cases/l6b/main.ast" 0

# ---------------------------------------------------------------------------
# [P3] 限定访问 L7.
# ---------------------------------------------------------------------------
mkcase l7
pkg_ui_hidden "$W/cases/l7/packages/ui.ast"
main_import_ui "$W/cases/l7/main-a.ast"
cat >> "$W/cases/l7/main-a.ast" <<'SRC'
变量 v: 指针 = 0
返回 界面.页一(v, v)
SRC
main_tail "$W/cases/l7/main-a.ast"
main_import_ui "$W/cases/l7/main-b.ast"
cat >> "$W/cases/l7/main-b.ast" <<'SRC'
变量 v: 指针 = 0
返回 界面.页藏(v, v)
SRC
main_tail "$W/cases/l7/main-b.ast"
main_import_ui "$W/cases/l7/main-c.ast"
cat >> "$W/cases/l7/main-c.ast" <<'SRC'
变量 v: 指针 = 0
返回 界面.没有(v, v)
SRC
main_tail "$W/cases/l7/main-c.ast"

echo '[P3] qualified access: public passes, hidden and unknown error'
build_run 'L7a public layout qualified call' "$W/cases/l7" "$W/cases/l7/main-a.ast" 0
expect_fail 'L7b hidden layout is not public' "$W/cases/l7" "$W/cases/l7/main-b.ast" "layout '页藏' is not public in package 'demo.ui'"
expect_fail 'L7c unknown member A-020 lists layout' "$W/cases/l7" "$W/cases/l7/main-c.ast" "has no method, layout, global, or class named '没有'"

# ---------------------------------------------------------------------------
# [P4] 同名 L8a/L8b/L8c.
# ---------------------------------------------------------------------------
mkcase l8a
pkg_head "$W/cases/l8a/packages/ui.ast" demo.ui
layout_yiyi "$W/cases/l8a/packages/ui.ast"
pkg_head "$W/cases/l8a/packages/other.ast" demo.other
layout_yiyi "$W/cases/l8a/packages/other.ast"
cat > "$W/cases/l8a/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
变量 v: 指针 = 0
变量 a: 整数 = 界面.页一(v, v)
返回 其他.页一(v, v)
结束 方法
SRC
mkcase l8b
pkg_head "$W/cases/l8b/packages/ui.ast" demo.ui
layout_yiyi "$W/cases/l8b/packages/ui.ast"
cat > "$W/cases/l8b/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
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
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
方法 启动方法(): 整数
变量 v: 指针 = 0
变量 a: 整数 = 界面.页一(v, v)
返回 页一(v, v)
结束 方法
SRC
mkcase l8c
cat > "$W/cases/l8c/packages/a.ast" <<'SRC'
包名 demo.ui
结构 应用
计数: 整数
页: 整数
语言: 整数
提醒: 整数
推广: 整数
滑杆: 整数
选择打开: 整数
结束 结构
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
外部("aui_invalidate") 方法 刷新(): 整数
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
cat > "$W/cases/l8c/packages/b.ast" <<'SRC'
包名 demo.ui
布局 页一(s: 指针, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
main_import_ui "$W/cases/l8c/main.ast"
cat >> "$W/cases/l8c/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l8c/main.ast"

echo '[P4] same name: two packages / root+package coexist, dup errors'
build_only 'L8a two same-name package layouts build' "$W/cases/l8a" "$W/cases/l8a/main.ast"
expect_sym_count 'L8a both prefixed 页一 symbols present' "$W/cases/l8a" 'e9a1b5e4b880' 2
link_run 'L8a run returns 0' "$W/cases/l8a" 0
build_only 'L8b root and package same-name layouts build' "$W/cases/l8b" "$W/cases/l8b/main.ast"
expect_sym 'L8b root layout 页一 kept (bare symbol)' "$W/cases/l8b" '__aster_cn_e9a1b5e4b880'
expect_sym_prefixed_layout 'L8b package layout 页一 prefixed' "$W/cases/l8b" 'e9a1b5e4b880'
link_run 'L8b run returns 0' "$W/cases/l8b" 0
expect_fail 'L8c duplicate package layout in two files' "$W/cases/l8c" "$W/cases/l8c/main.ast" 'duplicate package layout: 页一'

# ---------------------------------------------------------------------------
# [P5] 同名跨种 L9a/L9b/L9c.
# ---------------------------------------------------------------------------
mkcase l9a
pkg_ui_full "$W/cases/l9a/packages/ui.ast"
cat >> "$W/cases/l9a/packages/ui.ast" <<'SRC'
方法 页一(值: 整数): 整数
返回 值
结束 方法
SRC
main_import_ui "$W/cases/l9a/main.ast"
cat >> "$W/cases/l9a/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l9a/main.ast"
mkdir -p "$W/cases/l9b"
cat > "$W/cases/l9b/single.ast" <<'SRC'
结构 应用
计数: 整数
页: 整数
语言: 整数
提醒: 整数
推广: 整数
滑杆: 整数
选择打开: 整数
结束 结构
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
外部("aui_invalidate") 方法 刷新(): 整数
类 同名
变量 值: 整数
结束 类
布局 同名(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
方法 启动方法(): 整数
返回 0
结束 方法
SRC
mkcase l9c
pkg_head "$W/cases/l9c/packages/ui.ast" demo.ui
cat >> "$W/cases/l9c/packages/ui.ast" <<'SRC'
类 同名
变量 值: 整数
结束 类
布局 同名(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
main_import_ui "$W/cases/l9c/main.ast"
cat >> "$W/cases/l9c/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l9c/main.ast"

echo '[P5] same name across kinds: lowering checks, package matches single'
expect_fail 'L9a package layout vs method same name' "$W/cases/l9a" "$W/cases/l9a/main.ast" '与已有方法同名'
expect_fail 'L9b single-file layout vs class same name' "$W/cases/l9b" "$W/cases/l9b/single.ast" 'class name conflicts with a method: 同名'
expect_fail 'L9c package layout vs class same name' "$W/cases/l9c" "$W/cases/l9c/main.ast" 'class name conflicts with a method:'

# ---------------------------------------------------------------------------
# [P6] 值位置 L5 (package + single-file).
# ---------------------------------------------------------------------------
mkcase l5
pkg_ui_full "$W/cases/l5/packages/ui.ast"
cat > "$W/cases/l5/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
类型 应用别名 = 界面.应用
方法 启动方法(): 整数
变量 f: 方法(指针<应用别名>, 指针): 整数 = 界面.页一
返回 f(0, 0)
结束 方法
SRC
mkdir -p "$W/cases/l5s"
cat > "$W/cases/l5s/p6-single.ast" <<'SRC'
结构 应用
计数: 整数
结束 结构
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
方法 启动方法(): 整数
变量 f: 方法(指针<应用>, 指针): 整数 = 页一
返回 f(0, 0)
结束 方法
SRC

echo '[P6] value position: a layout used as a function value'
build_run 'L5 package layout as a function value' "$W/cases/l5" "$W/cases/l5/main.ast" 0
build_run 'L5 single-file layout as a function value' "$W/cases/l5s" "$W/cases/l5s/p6-single.ast" 0

# ---------------------------------------------------------------------------
# [P7] 歧义 L10a/L10b/L10c/L10e.
# ---------------------------------------------------------------------------
mkcase l10a
pkg_head "$W/cases/l10a/packages/ui.ast" demo.ui
layout_yiyi "$W/cases/l10a/packages/ui.ast"
pkg_head "$W/cases/l10a/packages/other.ast" demo.other
layout_yiyi "$W/cases/l10a/packages/other.ast"
cat > "$W/cases/l10a/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
返回 0
结束 方法
SRC
mkcase l10b
cp "$W/cases/l10a/packages/ui.ast" "$W/cases/l10b/packages/ui.ast"
cp "$W/cases/l10a/packages/other.ast" "$W/cases/l10b/packages/other.ast"
cat > "$W/cases/l10b/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
变量 k: 整数 = 键(增加)
返回 k
结束 方法
SRC
mkcase l10c
pkg_head "$W/cases/l10c/packages/ui.ast" demo.ui
cat >> "$W/cases/l10c/packages/ui.ast" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
    变量 k: 整数 = 键(增加)
}
SRC
pkg_head "$W/cases/l10c/packages/other.ast" demo.other
layout_yiyi "$W/cases/l10c/packages/other.ast"
cat > "$W/cases/l10c/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
返回 0
结束 方法
SRC
mkcase l10e
pkg_head "$W/cases/l10e/packages/ui.ast" demo.ui
event_zengjia "$W/cases/l10e/packages/ui.ast"
layout_yiyi "$W/cases/l10e/packages/ui.ast"
pkg_head "$W/cases/l10e/packages/other.ast" demo.other
event_zengjia "$W/cases/l10e/packages/other.ast"
layout_yiyi "$W/cases/l10e/packages/other.ast"
cat > "$W/cases/l10e/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
返回 0
结束 方法
SRC

echo '[P7] ambiguity: same node name across packages'
build_run 'L10a same node, nobody references it' "$W/cases/l10a" "$W/cases/l10a/main.ast" 0
expect_fail 'L10b root 键(增加) is ambiguous' "$W/cases/l10b" "$W/cases/l10b/main.ast" "键('增加') 有歧义"
build_run 'L10c in-layout 键(增加) wins its own layout' "$W/cases/l10c" "$W/cases/l10c/main.ast" 0
build_run 'L10e two packages each event on 增加' "$W/cases/l10e" "$W/cases/l10e/main.ast" 0
expect_sym_count 'L10e two event callbacks, one per layout' "$W/cases/l10e" '5f5f61737465725f657674' 2

# ---------------------------------------------------------------------------
# [P8] 程序级检查 L11a–d.
# ---------------------------------------------------------------------------
mkcase l11a
pkg_head "$W/cases/l11a/packages/ui.ast" demo.ui
cat >> "$W/cases/l11a/packages/ui.ast" <<'SRC'
布局 main(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
main_import_ui "$W/cases/l11a/main.ast"
cat >> "$W/cases/l11a/main.ast" <<'SRC'
变量 v: 指针 = 0
返回 界面.main(v, v)
SRC
main_tail "$W/cases/l11a/main.ast"
mkcase l11b
pkg_head "$W/cases/l11b/packages/ui.ast" demo.ui
cat >> "$W/cases/l11b/packages/ui.ast" <<'SRC'
布局 页坏(s: 指针<应用>, 用户: 指针): 整数 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
main_import_ui "$W/cases/l11b/main.ast"
cat >> "$W/cases/l11b/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l11b/main.ast"
mkcase l11c
pkg_ui_full "$W/cases/l11c/packages/ui.ast"
event_zengjia "$W/cases/l11c/packages/ui.ast"
main_import_ui "$W/cases/l11c/main.ast"
cat >> "$W/cases/l11c/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l11c/main.ast"
mkcase l11d
pkg_head "$W/cases/l11d/packages/ui.ast" demo.ui
event_zengjia "$W/cases/l11d/packages/ui.ast"
layout_yiyi "$W/cases/l11d/packages/ui.ast"
pkg_head "$W/cases/l11d/packages/other.ast" demo.other
cat >> "$W/cases/l11d/packages/other.ast" <<'SRC'
事件 减少:被单击() {
    刷新()
}
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 减少, 指针("减")
    }
}
SRC
cat > "$W/cases/l11d/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
返回 0
结束 方法
SRC

echo '[P8] program-level checks on package layouts'
build_run 'L11a package layout named main passes' "$W/cases/l11a" "$W/cases/l11a/main.ast" 0
expect_fail 'L11b package layout must return 视图' "$W/cases/l11b" "$W/cases/l11b/main.ast" '须返回 视图'
expect_fail 'L11c duplicate event block in one package' "$W/cases/l11c" "$W/cases/l11c/main.ast" '事件块重复'
build_run 'L11d same event kind, different nodes coexist' "$W/cases/l11d" "$W/cases/l11d/main.ast" 0

# ---------------------------------------------------------------------------
# [P9] 修饰符 L12a/L12b.
# ---------------------------------------------------------------------------
mkcase l12a
cat > "$W/cases/l12a/packages/ui.ast" <<'SRC'
包名 demo.ui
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
外部("aui_gap") 方法 间距(尺寸: 整数): 整数
方法 间隙(值: 整数): 整数
返回 值
结束 方法
方法 取文(): 指针
返回 指针("加")
结束 方法
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 取文(), 间隙(10)
    }
}
SRC
main_import_ui "$W/cases/l12a/main.ast"
cat >> "$W/cases/l12a/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l12a/main.ast"
mkcase l12b
pkg_head "$W/cases/l12b/packages/ui.ast" demo.ui
cat >> "$W/cases/l12b/packages/ui.ast" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加"), 间隙 = 10
    }
}
SRC
main_import_ui "$W/cases/l12b/main.ast"
cat >> "$W/cases/l12b/main.ast" <<'SRC'
返回 0
SRC
main_tail "$W/cases/l12b/main.ast"

echo '[P9] modifiers: same-named package method is not rewritten as one'
build_only 'L12a modifier call survives, positional arg rewritten' "$W/cases/l12a" "$W/cases/l12a/main.ast"
expect_sym 'L12a aui_gap stays an undefined framework symbol' "$W/cases/l12a" 'aui_gap'
link_run 'L12a run returns 0' "$W/cases/l12a" 0
expect_fail 'L12b assignment-shaped row item is unparseable' "$W/cases/l12b" "$W/cases/l12b/main.ast" 'expected an expression'

# ---------------------------------------------------------------------------
# [P10] 文件级导入 L13a/L13b.
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/l13a"
cat > "$W/cases/l13a/defs.ast" <<'SRC'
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
cat > "$W/cases/l13a/main.ast" <<'SRC'
导入 "defs.ast"
方法 启动方法(): 整数
返回 页外(0, 0)
结束 方法
SRC
mkdir -p "$W/cases/l13b"
cat > "$W/cases/l13b/a.ast" <<'SRC'
结构 应用
计数: 整数
页: 整数
语言: 整数
提醒: 整数
推广: 整数
滑杆: 整数
选择打开: 整数
结束 结构
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_button") 方法 按钮(键: 整数, 文本: 指针, 回调: 方法(指针): 整数, 用户: 指针): 整数
外部("aui_end") 方法 结束节点(): 整数
外部("aui_invalidate") 方法 刷新(): 整数
布局 页同(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
cat > "$W/cases/l13b/b.ast" <<'SRC'
布局 页同(s: 指针, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
cat > "$W/cases/l13b/main.ast" <<'SRC'
导入 "a.ast"
导入 "b.ast"
方法 启动方法(): 整数
返回 0
结束 方法
SRC

echo '[P10] file-level imports keep layouts/events, dup errors'
build_only 'L13a file-imported layout builds' "$W/cases/l13a" "$W/cases/l13a/main.ast"
expect_sym 'L13a file-imported layout 页外 kept (bare symbol)' "$W/cases/l13a" '__aster_cn_e9a1b5e5a496'
expect_sym 'L13a file-imported event callback present' "$W/cases/l13a" '5f5f61737465725f657674'
link_run 'L13a run returns 0' "$W/cases/l13a" 0
expect_fail 'L13b same layout via two file imports' "$W/cases/l13b" "$W/cases/l13b/main.ast" "布局 '页同' 重复声明"

# ---------------------------------------------------------------------------
# [P11] 显式 key L14a.
# ---------------------------------------------------------------------------
mkcase l14a
pkg_head "$W/cases/l14a/packages/ui.ast" demo.ui
cat >> "$W/cases/l14a/packages/ui.ast" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列, 键 = 7 {
        按钮 增加, 指针("加")
    }
}
SRC
pkg_head "$W/cases/l14a/packages/other.ast" demo.other
cat >> "$W/cases/l14a/packages/other.ast" <<'SRC'
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列, 键 = 7 {
        按钮 增加, 指针("加")
    }
}
SRC
cat > "$W/cases/l14a/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
@导入("demo.other").别名("其他")
方法 启动方法(): 整数
返回 0
结束 方法
SRC

echo '[P11] explicit keys still collide across packages'
expect_fail 'L14a two packages share 键 = 7' "$W/cases/l14a" "$W/cases/l14a/main.ast" '节点 key 碰撞'

# ---------------------------------------------------------------------------
# [P12] 隐藏布局事件 L14b.
# ---------------------------------------------------------------------------
mkcase l14b
cat > "$W/cases/l14b/packages/ui.ast" <<'SRC'
包名 demo.ui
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
方法 调用藏(v: 指针<应用>): 整数
返回 页藏(v, v)
结束 方法
事件 增加:被单击() {
    刷新()
}
@隐藏
布局 页藏(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
main_import_ui "$W/cases/l14b/main.ast"
cat >> "$W/cases/l14b/main.ast" <<'SRC'
返回 界面.调用藏(0)
SRC
main_tail "$W/cases/l14b/main.ast"

echo '[P12] hidden layout: its event merges with it, in-package use works'
build_only 'L14b hidden layout builds' "$W/cases/l14b" "$W/cases/l14b/main.ast"
expect_sym_prefixed_layout 'L14b hidden layout 页藏 symbol present' "$W/cases/l14b" 'e9a1b5e8978f'
expect_sym 'L14b hidden layout event callback present' "$W/cases/l14b" '5f5f61737465725f657674'
link_run 'L14b run returns 0' "$W/cases/l14b" 0

echo "PASS: package-layouts-events-checks: $PASS_N cases"
