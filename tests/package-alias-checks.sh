#!/bin/sh
# tests/package-alias-checks.sh
#
# cnResolvePackageImports 丢 Program.aliases（~/workspace/cold-compile/package-aliases/ §1–§3）：
# 有模块导入时从头建 merged，只拷 structures/classes/interfaces/enums/methods/globals，
# 没拷 root.aliases；逐文件收集循环也没收 parsed.aliases。包内类型别名与根类型别名
# 在有 @导入 的程序里全部丢失，后端报 [A-060]（根/包内自用）或 [A-020]
# does not export type（限定写法 数学.Num）。
#
# §3 修复（只动 src/aster.cpp，+21/−0）：CnImportedModule 加 aliases 表（原名→加前缀名），
# 收集循环 emplace + `duplicate package type alias` 抛错，cnRewriteImportedProgram 加
# 别名循环（改名 + 改目标类型），cnRewriteImportedType 限定/属主两分支加别名表查询
# （struct/enum 优先，与 cnBackendType 一致），merged 两处 plain insert 补拷。
#
#   [1/7] 复现 a1/a2/b1/b2：有导入 + 别名，编 + 链 + qemu 实跑，均为 42（41+1）。
#   [2/7] 回归 c/d：无导入别名（41）、包名别名对照（42）。
#   [3/7] 冲突：同包两文件同名别名应错（`duplicate package type alias: Num`）；
#         两包同名别名各用限定应过（45 = 42+3）；根与包同名别名应过（42）。
#   [4/7] 别名链：包内 `Q = P`、根内 `乙 = 甲`，均为 42。
#   [5/7] 别名目标：指结构体（42）、指指针（42）；与同名结构体/枚举共存，
#         struct/enum 优先（均为 42）。
#   [6/7] 组合与工程路径：英文主文件 + 中文包文件（42）、别名指另一包别名
#         （`类型 X = 数学.Num` 写在包 B 内，42）、文件级导入对照（`导入 "x.ast"`，
#         42；与模块导入同在，42）、`aster test` 下别名可用（1 test, 0 failed）、
#         多 TU 工程路径（`aster build`，42）。
#   [7/7] complete 抽查：根别名与根结构体在类型位置均正常补全（旧成员
#         仍在）。包限定写法（`数学.` 值位置 / `几何.` 类型位置）的补全
#         属 B 项（§3.4），由 tests/package-complete-checks.sh 覆盖，
#         不在本套件内断言。
#
# Fixtures: a1/a2/b1/b2/c/d 与 §1 probes/ 逐字节相同；dup/twopkg/rootpkg/
# chain-pkg/chain-root/alias-struct/alias-ptr/multi-tu 与 §3 scratch/smoke/
# 逐字节相同；其余为 §4 新立（p-struct/p-enum/p-enmain/p-crosspkg/
# p-fileimport/p-fileimport2/p-test）。
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-pa, rebuilt from
#               src/aster.cpp unless PA_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-pa-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point PA_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN: with no
#               worktree change the suite would test the HEAD binary against itself.
#
# Override points (env vars): ASTER_BIN, PA_COLD_BIN, PA_NO_REBUILD=1,
# ASTER_KEY_DIR (fixed to $HOME/workspace/projects/Aster below; the signing
# key must be identical across every twin build).
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-pa}"
COLD_BIN="${PA_COLD_BIN:-$TMPD/aster-pa-base}"
RUNNER=${RUNNER:-$ROOT/tests/run-aarch64.sh}
W="$TMPD/pa-checks"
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
if [ "${PA_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "PA_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (PA_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${PA_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "PA_COLD_BIN is not executable: $COLD_BIN"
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
for needle in 'map<std::string, std::string> aliases;'; do
    grep -qF -- "$needle" src/ir/ir_types.h || fail "source guard missing: $needle"
done
for needle in 'duplicate package type alias: ' 'merged.aliases.insert' 'module.aliases.emplace'; do
    grep -qF -- "$needle" src/ir/ir.cpp || fail "source guard missing: $needle"
done
ok 'source guards (module aliases table + dup error + merged inserts + collect)'

# build_run <label> <casedir> <expected-exit>: build-cn-obj (+ --module-dir
# when the case ships packages/), link-obj, qemu run; expect <expected-exit>.
build_run() {
    label=$1; dir=$2; expected=$3
    if [ -d "$dir/packages" ]; then
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj --module-dir "$dir/packages" "$dir/main.ast" -o "$dir/main.o"
    else
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj "$dir/main.ast" -o "$dir/main.o"
    fi
    [ "$(cat "$W/r.rc")" = 0 ] || fail "$label: build rc=$(cat "$W/r.rc") (see $W/r.err)"
    run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" link-obj "$dir/main.o" -o "$dir/main"
    [ "$(cat "$W/r.rc")" = 0 ] || fail "$label: link rc=$(cat "$W/r.rc") (see $W/r.err)"
    rc=0; "$RUNNER" "$dir/main" >/dev/null 2>&1 || rc=$?
    [ "$rc" = "$expected" ] || fail "$label: run rc=$rc, expected $expected"
    ok "$label (build + link + run $expected)"
}
# expect_fail <label> <casedir> <needle>: build-cn-obj must fail rc=1 and
# the needle must appear in stderr.
expect_fail() {
    label=$1; dir=$2; needle=$3
    if [ -d "$dir/packages" ]; then
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj --module-dir "$dir/packages" "$dir/main.ast" -o "$dir/main.o"
    else
        run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$dir" "$ASTER_BIN" build-cn-obj "$dir/main.ast" -o "$dir/main.o"
    fi
    [ "$(cat "$W/r.rc")" = 1 ] || fail "$label: build rc=$(cat "$W/r.rc"), expected 1 (see $W/r.err)"
    grep -qF -- "$needle" "$W/r.err" || fail "$label: stderr lacks '$needle' (see $W/r.err)"
    ok "$label (rc=1, '$needle')"
}
mkcase() { mkdir -p "$W/cases/$1/packages"; }

# ---------------------------------------------------------------------------
# [1/7] §1 repro fixtures (byte-identical to probes/a1, a2, b1, b2).
# ---------------------------------------------------------------------------
mkcase a1
cat > "$W/cases/a1/main.ast" <<'SRC'
类型 用户编号 = 整数
@导入("demo.math").别名("数学")
方法 取值(值: 用户编号): 用户编号
返回 值
结束 方法
方法 启动方法(): 整数
变量 x: 用户编号 = 41
返回 数学.addOne(取值(x))
结束 方法
SRC
cat > "$W/cases/a1/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
fn addOne(value: i32): i32 {
return value + 1;
}
SRC
mkcase a2
cat > "$W/cases/a2/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
类型 用户编号 = 整数
方法 取值(值: 用户编号): 用户编号
返回 值
结束 方法
方法 启动方法(): 整数
变量 x: 用户编号 = 41
返回 数学.addOne(取值(x))
结束 方法
SRC
cp "$W/cases/a1/packages/math.ast" "$W/cases/a2/packages/math.ast"
mkcase b1
cat > "$W/cases/b1/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.addOne(41)
结束 方法
SRC
cat > "$W/cases/b1/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
type Num = i32;
fn addOne(value: Num): Num {
return value + 1;
}
SRC
mkcase b2
cat > "$W/cases/b2/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
变量 x: 数学.Num = 41
返回 数学.addOne(x)
结束 方法
SRC
cp "$W/cases/b1/packages/math.ast" "$W/cases/b2/packages/math.ast"

echo '[1/7] repro a1/a2/b1/b2: alias survives a module import'
build_run 'a1 root alias before @导入' "$W/cases/a1" 42
build_run 'a2 root alias after @导入' "$W/cases/a2" 42
build_run 'b1 alias inside package, package self-use' "$W/cases/b1" 42
build_run 'b2 qualified 数学.Num from importer' "$W/cases/b2" 42

# ---------------------------------------------------------------------------
# [2/7] regression c/d (§1 probes/c, probes/d).
# ---------------------------------------------------------------------------
mkdir -p "$W/cases/c"
cat > "$W/cases/c/main.ast" <<'SRC'
类型 用户编号 = 整数
方法 取值(值: 用户编号): 用户编号
返回 值
结束 方法
方法 启动方法(): 整数
变量 x: 用户编号 = 41
返回 取值(x)
结束 方法
SRC
mkcase d
cat > "$W/cases/d/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.addOne(41)
结束 方法
SRC
cp "$W/cases/a1/packages/math.ast" "$W/cases/d/packages/math.ast"

echo '[2/7] regression c/d: no-import alias, package-name alias'
build_run 'c no-import alias still works' "$W/cases/c" 41
build_run 'd package-name alias still works' "$W/cases/d" 42

# ---------------------------------------------------------------------------
# [3/7] conflicts (§3 scratch/smoke/dup, twopkg, rootpkg).
# ---------------------------------------------------------------------------
mkcase dup
cat > "$W/cases/dup/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.addOne(41)
结束 方法
SRC
cat > "$W/cases/dup/packages/math1.ast" <<'SRC'
// aster:language=en
package demo.math;
type Num = i32;
fn addOne(value: Num): Num {
return value + 1;
}
SRC
cat > "$W/cases/dup/packages/math2.ast" <<'SRC'
// aster:language=en
package demo.math;
type Num = i64;
SRC
mkcase twopkg
cat > "$W/cases/twopkg/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
变量 x: 数学.Num = 41
变量 y: 几何.Num = 1
返回 数学.addOne(x) + 几何.addTwo(y)
结束 方法
SRC
cp "$W/cases/b1/packages/math.ast" "$W/cases/twopkg/packages/math.ast"
cat > "$W/cases/twopkg/packages/geo.ast" <<'SRC'
// aster:language=en
package demo.geo;
type Num = i32;
fn addTwo(value: Num): Num {
return value + 2;
}
SRC
mkcase rootpkg
cat > "$W/cases/rootpkg/main.ast" <<'SRC'
类型 Num = 整数
@导入("demo.math").别名("数学")
方法 取值(值: Num): Num
返回 值
结束 方法
方法 启动方法(): 整数
变量 x: Num = 40
变量 y: 数学.Num = 0
返回 数学.addTwo(取值(x)) + y
结束 方法
SRC
cat > "$W/cases/rootpkg/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
type Num = i32;
fn addTwo(value: Num): Num {
return value + 2;
}
SRC

echo '[3/7] conflicts: dup errors, two packages / root+package coexist'
expect_fail 'dup same alias in two files of one package' "$W/cases/dup" 'duplicate package type alias: Num'
build_run 'twopkg same alias name, qualified each' "$W/cases/twopkg" 45
build_run 'rootpkg root and package alias share a name' "$W/cases/rootpkg" 42

# ---------------------------------------------------------------------------
# [4/7] alias chains (§3 scratch/smoke/chain-pkg, chain-root).
# ---------------------------------------------------------------------------
mkcase chain-pkg
cat > "$W/cases/chain-pkg/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 数学.addOne(41)
结束 方法
SRC
cat > "$W/cases/chain-pkg/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
type P = i32;
type Q = P;
fn addOne(value: Q): Q {
return value + 1;
}
SRC
mkcase chain-root
cat > "$W/cases/chain-root/main.ast" <<'SRC'
类型 甲 = 整数
类型 乙 = 甲
@导入("demo.math").别名("数学")
方法 取值(值: 乙): 乙
返回 值
结束 方法
方法 启动方法(): 整数
变量 x: 乙 = 41
返回 数学.addOne(取值(x))
结束 方法
SRC
cp "$W/cases/a1/packages/math.ast" "$W/cases/chain-root/packages/math.ast"

echo '[4/7] alias chains: package Q = P, root 乙 = 甲'
build_run 'chain-pkg package alias chain' "$W/cases/chain-pkg" 42
build_run 'chain-root root alias chain' "$W/cases/chain-root" 42

# ---------------------------------------------------------------------------
# [5/7] alias targets (§3 smoke/alias-struct, alias-ptr; §4 p-struct, p-enum).
# ---------------------------------------------------------------------------
mkcase alias-struct
cat > "$W/cases/alias-struct/main.ast" <<'SRC'
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
变量 pt: 几何.Pt = 几何.make(40, 2)
返回 几何.sum(pt)
结束 方法
SRC
cat > "$W/cases/alias-struct/packages/geo.ast" <<'SRC'
// aster:language=en
package demo.geo;
struct Point { x: i32, y: i32 }
type Pt = Point;
fn make(x: i32, y: i32): Pt {
let p: Pt;
p.x = x;
p.y = y;
return p;
}
fn sum(p: Pt): i32 {
return p.x + p.y;
}
SRC
mkcase alias-ptr
cat > "$W/cases/alias-ptr/main.ast" <<'SRC'
// aster:language=en
@import("demo.mem").alias("mem")
fn main(): i32 {
let v: i32 = 41;
let p: mem.P = ptr(&v);
return mem.check(p);
}
SRC
cat > "$W/cases/alias-ptr/packages/mem.ast" <<'SRC'
// aster:language=en
package demo.mem;
type P = ptr;
fn check(p: P): i32 {
return 42;
}
SRC
mkcase struct-coexist
cat > "$W/cases/struct-coexist/main.ast" <<'SRC'
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
变量 p: 几何.Num = 几何.make(41)
返回 几何.get(p) + 1
结束 方法
SRC
cat > "$W/cases/struct-coexist/packages/geo.ast" <<'SRC'
// aster:language=en
package demo.geo;
struct Num { x: i32 }
type Num = i32;
fn make(v: i32): Num { let p: Num; p.x = v; return p; }
fn get(p: Num): i32 { return p.x; }
SRC
mkcase enum-coexist
cat > "$W/cases/enum-coexist/main.ast" <<'SRC'
@导入("demo.col").别名("颜")
方法 启动方法(): 整数
返回 颜.val(颜.Kind.Red) + 38
结束 方法
SRC
cat > "$W/cases/enum-coexist/packages/col.ast" <<'SRC'
// aster:language=en
package demo.col;
enum Kind { Red = 4, Blue = 7 }
type Kind = i32;
fn val(k: Kind): i32 { return k; }
SRC

echo '[5/7] alias targets: struct, pointer, struct/enum priority'
build_run 'alias-struct alias to a struct' "$W/cases/alias-struct" 42
build_run 'alias-ptr alias to ptr' "$W/cases/alias-ptr" 42
build_run 'struct-coexist struct wins over same-name alias' "$W/cases/struct-coexist" 42
build_run 'enum-coexist enum wins over same-name alias' "$W/cases/enum-coexist" 42

# ---------------------------------------------------------------------------
# [6/7] combinations and project paths (§4 p-enmain, p-crosspkg,
# p-fileimport, p-fileimport2, p-test; §3 smoke/multi-tu).
# ---------------------------------------------------------------------------
mkcase enmain
cat > "$W/cases/enmain/main.ast" <<'SRC'
// aster:language=en
@import("demo.中文包").alias("pkg")
fn main(): i32 { return pkg.加一(41); }
SRC
cat > "$W/cases/enmain/packages/zhpkg.ast" <<'SRC'
包名 demo.中文包
类型 数 = 整数
方法 加一(值: 数): 数
返回 值 + 1
结束 方法
SRC
mkcase crosspkg
cat > "$W/cases/crosspkg/main.ast" <<'SRC'
@导入("demo.wrap").别名("包")
方法 启动方法(): 整数
变量 x: 包.X = 41
返回 包.inc(x)
结束 方法
SRC
cp "$W/cases/b1/packages/math.ast" "$W/cases/crosspkg/packages/math.ast"
cat > "$W/cases/crosspkg/packages/wrap.ast" <<'SRC'
// aster:language=en
package demo.wrap;
@import("demo.math").alias("math")
type X = math.Num;
fn inc(value: X): X { return value + 1; }
SRC
mkdir -p "$W/cases/fileimport"
cat > "$W/cases/fileimport/helper.ast" <<'SRC'
类型 用户编号 = 整数
方法 取值(值: 用户编号): 用户编号
返回 值
结束 方法
SRC
cat > "$W/cases/fileimport/main.ast" <<'SRC'
导入 "helper.ast"
方法 启动方法(): 整数
变量 x: 用户编号 = 41
返回 取值(x) + 1
结束 方法
SRC
mkcase fileimport2
cat > "$W/cases/fileimport2/helper.ast" <<'SRC'
类型 用户编号 = 整数
方法 取值(值: 用户编号): 用户编号
返回 值
结束 方法
SRC
cat > "$W/cases/fileimport2/main.ast" <<'SRC'
导入 "helper.ast"
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
变量 x: 用户编号 = 41
返回 数学.addOne(取值(x))
结束 方法
SRC
cp "$W/cases/a1/packages/math.ast" "$W/cases/fileimport2/packages/math.ast"

echo '[6/7] combinations: en main + zh package, cross-package alias, file imports'
build_run 'enmain English main + Chinese package file' "$W/cases/enmain" 42
build_run 'crosspkg alias to another package alias' "$W/cases/crosspkg" 42
build_run 'fileimport file-level import keeps its alias' "$W/cases/fileimport" 42
build_run 'fileimport2 file import beside a module import' "$W/cases/fileimport2" 42

# aster test: a test TU uses a package alias (type + call).
mkdir -p "$W/cases/test-proj/src" "$W/cases/test-proj/tests" "$W/cases/test-proj/packages"
cat > "$W/cases/test-proj/aster.proj" <<'SRC'
name alias_test
[language]
default = "zh"
allowed = ["zh", "en"]
src/lib.ast
test tests/basic.ast
SRC
cat > "$W/cases/test-proj/src/lib.ast" <<'SRC'
方法 库值(): 整数
返回 0
结束 方法
SRC
cp "$W/cases/b1/packages/math.ast" "$W/cases/test-proj/packages/math.ast"
cat > "$W/cases/test-proj/tests/basic.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
变量 x: 数学.Num = 41
返回 数学.addOne(x) - 42 + 库值()
结束 方法
SRC
run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$W/cases/test-proj" "$ASTER_BIN" test --module-dir packages
[ "$(cat "$W/r.rc")" = 0 ] || fail "aster-test alias: rc=$(cat "$W/r.rc") (see $W/r.err)"
grep -q '1 test, 0 failed' "$W/r.out" || fail "aster-test alias: no '1 test, 0 failed' in output (see $W/r.out)"
ok 'aster-test alias usable in a test TU'

# multi-TU project build (§3 smoke/multi-tu): helper TU imports the package,
# main TU uses a root alias; `aster build` must register the package alias.
mkdir -p "$W/cases/multi-tu/proj/src" "$W/cases/multi-tu/pkgs"
cat > "$W/cases/multi-tu/proj/aster.proj" <<'SRC'
name multi
[language]
default = "zh"
allowed = ["zh", "en"]
src/main.ast
src/helper.ast
SRC
cat > "$W/cases/multi-tu/proj/src/helper.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 助手(值: 数学.Num): 数学.Num
返回 数学.addOne(值)
结束 方法
SRC
cat > "$W/cases/multi-tu/proj/src/main.ast" <<'SRC'
类型 用户编号 = 整数
方法 取值(值: 用户编号): 用户编号
返回 值
结束 方法
方法 启动方法(): 整数
变量 x: 用户编号 = 41
返回 助手(取值(x))
结束 方法
SRC
cp "$W/cases/b1/packages/math.ast" "$W/cases/multi-tu/pkgs/math.ast"
run_logged "$W/r.rc" "$W/r.out" "$W/r.err" "$W/cases/multi-tu/proj" "$ASTER_BIN" build --module-dir ../pkgs
[ "$(cat "$W/r.rc")" = 0 ] || fail "multi-tu build: rc=$(cat "$W/r.rc") (see $W/r.err)"
grep -q '2 compiled, 0 reused' "$W/r.out" || fail "multi-tu build: no '2 compiled, 0 reused' in output (see $W/r.out)"
rc=0; "$RUNNER" "$W/cases/multi-tu/proj/build/multi" >/dev/null 2>&1 || rc=$?
[ "$rc" = 42 ] || fail "multi-tu run rc=$rc, expected 42"
ok 'multi-tu package alias registered per-source'

# ---------------------------------------------------------------------------
# [7/7] complete spot check: root alias/struct only. Package-qualified
# members are a B-item behaviour (B §3.4), covered by package-complete-checks.sh.
# A packed stdlib supplies the <package-dir> argument; the probe packages
# are installed the pkg way (packages/<canonical>/manifest.json + source),
# which is the layout complete resolves @导入 through. The cursor columns
# count Unicode code points (MEMORY: complete --cursor LINE:COL).
# ---------------------------------------------------------------------------
echo '[7/7] complete spot check: root alias/struct'
"$ASTER_BIN" pack --src-dir "$ROOT/stdlib" --out "$W/complete/pkg" > "$W/complete/pack.log" 2>&1 \
    || fail "complete pack failed (see $W/complete/pack.log)"
mkdir -p "$W/complete/proj3/src"
cat > "$W/complete/proj3/aster.proj" <<'SRC'
name complete_probe3
src/main.ast
SRC
cat > "$W/complete/proj3/src/main.ast" <<'SRC'
类型 用户编号 = 整数
结构 点
x: 整数
y: 整数
结束 结构
方法 启动方法(): 整数
变量 a: 用户
变量 b: 点
返回 0
结束 方法
SRC
# complete_run <outfile> <errfile> <bin> <format> <cursor> <file>:
# `complete --stdin` reads the unsaved text from stdin, so stdin MUST be
# the file itself (run_logged leaves stdin inherited, which would hang or
# read empty here). rc lands in $W/r.rc.
complete_run() {
    _cout=$1; _cerr=$2; _cbin=$3; _cfmt=$4; _ccur=$5; _cfile=$6
    _crc=0
    "$_cbin" complete --format "$_cfmt" --cursor "$_ccur" --stdin \
        --socket-dir "$W/complete/nodaemon" "$W/complete/pkg" "$_cfile" \
        < "$_cfile" > "$_cout" 2> "$_cerr" || _crc=$?
    echo "$_crc" > "$W/r.rc"
}
# Root alias in type position, prefix 用户 (line 7, after 用户 = col 9).
complete_run "$W/complete/c-root-alias.out" "$W/complete/c-root-alias.err" \
    "$ASTER_BIN" text 7:9 "$W/complete/proj3/src/main.ast"
[ "$(cat "$W/r.rc")" = 0 ] || fail "complete root alias rc=$(cat "$W/r.rc")"
grep -q '用户编号' "$W/complete/c-root-alias.out" || fail "complete root alias: no 用户编号 row (see $W/complete/c-root-alias.out)"
grep -q 'type 用户编号 = i32' "$W/complete/c-root-alias.out" || fail "complete root alias: no 'type 用户编号 = i32' signature"
ok 'complete root alias offers 用户编号 (type)'
# Root struct in type position, prefix 点 (line 8, after 点 = col 9).
complete_run "$W/complete/c-root-struct.out" "$W/complete/c-root-struct.err" \
    "$ASTER_BIN" text 8:9 "$W/complete/proj3/src/main.ast"
[ "$(cat "$W/r.rc")" = 0 ] || fail "complete root struct rc=$(cat "$W/r.rc")"
grep -q 'struct 点 { x: i32, y: i32 }' "$W/complete/c-root-struct.out" || fail "complete root struct: no struct 点 row (see $W/complete/c-root-struct.out)"
ok 'complete root struct offers 点 (struct)'

echo "PASS: package-alias-checks: $PASS_N cases"
