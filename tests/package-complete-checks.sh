#!/bin/sh
# tests/package-complete-checks.sh
#
# 包限定成员补全缺口（~/workspace/cold-compile/package-layouts-events-complete/ §1–§3 B 项）：
# complete 的成员分支只认两类接收者（stdlib 模块名、本地类型名）；包名别名在
# cmpResolveChain 第二步即判为 Unknown，随后落入“全部已知成员取并集”的回退，
# 只出 5 行 stdlib struct 字段（data/len/count/cap/ents）；且 complete 的全部
# 输入里根本没有包成员（包源文件从未被解析，包 manifest 从未被加载）。
#
# §3 修复（只动 src/aster.cpp，+346/−24）：CmpReceiver::Kind 加 Package，
# cmpResolveChain 加 Package 分支（joined 全串先查 imports 表），
# cmpCollectFile 加 onlyPublic 参数（包侧只收 public），新增 cmpLoadPackage
# （cnIndexPackages 定位 + cmpParseText + cmpCollectFile，包 types 不进全局
# types 表），成员装配加 Package 分支（按 isMemberType 位置过滤，source 为
# "package"，空包出 0 行），DaemonState 加包缓存 + daemonRefreshPackages
# （stat + 50 次全哈希 + projHash 清空，照搬 daemonRefreshParses）。
#
#   [C1] §1 回归 B1/B1b/B2/B4 值/类型两位置出包成员（text 与 json 逐行断言）；
#        B3 本地对照与根别名/根结构体不变；B5-enflag 同款；无光标仍 207 行。
#   [C2] 平铺 vs 安装：B1（平铺）与 B1b（安装）输出逐行一致。
#   [C3] 可见性 B6a：隐藏方法/布局/全局/类型不出，公开成员出（含 doc）。
#   [C4] 位置过滤：B1 类型位置只出 Num；B2 值位置出 Point/make/sum 不出 Pt；
#        B4 两位置集合按 Q5 表。
#   [C5] 规范名接收者 B6b：demo.math. 与 数学. 输出一致；未导入的包规范名
#        回退 5 行。
#   [C6] 空包 B6c：隐藏成员包与无声明包均为 0 行，不回退。
#   [C7] 多包同名 B6d：限定词各出各的；同包两文件同名方法去重后只一行。
#   [C8] partial 前缀 B6e：数学.a 只出 addOne。
#   [C9] 别名冲突 B6f：同一别名指两包，后胜者；包声明别名作 @导入 参数可定位。
#   [C10] 包源解析失败 B6g：包文件语法错回退 5 行（静默，不报诊断）。
#   [C11] 英文成员位置出真成员（2026-11-29：修补限制已修——原修补解析
#         失败时按英文补 `;` 及收尾符再解析一次，旧回退期望退役；
#         见 ~/workspace/cold-compile/chained-receiver-english/ §1–§2）。
#         其它分支不变（B3/B4-local/无光标）仍由 [C1] 钉住。
#   [C12] daemon：常驻路径跑 C1 全部例，与冷路径逐字节一致；缓存命中 lookup
#         分项写入日志；包内加公开方法后下一次补全即出现、恢复后即消失；
#         daemon 起停干净（stop 后查 pid、仍活则 kill）。
#   [C13] 回归（aliases/registry/diag/sema/complete/phase3 旧套件重跑）不在
#         本套件内，由 §4 在套件外逐项跑并记录。
#   [C14] 纯 isType 英文（2026-11-29：修补限制已修——原修补缺 `;`，
#         解析失败时按英文补终结符再解析一次；isType 分支另接包加载，
#         否则修后仍出不了导入包类型；见
#         ~/workspace/cold-compile/isType-english-repair/ §1–§2）。
#         字段位置今天已解析、中文位置第一段即解析成功，不进重试；
#         中文 isType 也因此多出导入包类型（与 isMember 一致）。
#         （2026-11-29 遗留二轮：第 3 项修掉别名自身候选后，`type T =`
#         由 24 行变 23 行，T 不再列出；见 [C16]。）
#   [C15] 遗留二轮 (2) 修补侧：字符串/字符字面量里的括号不再骗过
#         修补扫描（owed closers / isHeader），`let y:` 修后出包类型。
#   [C16] 遗留二轮 (3)：`type T =` / `类型 点 =` 不再把自身列为候选；
#         别处真别名仍列出，只滤光标行声明的那个名。
#   [C17] 遗留三轮 (1) 修补侧：块注释里的括号不再骗过修补扫描（同行
#         掩码 + 跨行注释状态）；光标在注释内出 0 行。
#         见 ~/workspace/cold-compile/chained-receiver-leftovers-3/ §1–§2。
#   [C18] 遗留三轮 (2)：光标在字符串/字符字面量或注释内出 0 行；导入
#         行豁免（`导入 "` 仍给 [标准库 文本]）；闭合串之后对照不变。
#   [C19] 遗留三轮 (3)：同行多顶层项时 isType 认行内最后一个别名关键
#         字；两别名同行时滤光标行那个名、留另一个。
#   [C20] 遗留三轮 (4) 不变性：同名真别名/同名包类型仍按既有语义（光标
#         行重声明回退；本地遮挡包类型；限定名可用），只钉住现状。
#   [C21] 结构字段 name_zh（2026-11-29）：补全给内置结构字段补 name_zh
#         （data→数据、len→长度、count→数量、cap→容量、ents→条目），中文前缀
#         可滤到成员；中文模式文本显示随 name_zh 变，故 [C1] B4 本地布局对照
#         由冷热一致改逐行断言、exp-five-rows 显示更新——只变显示，成员集合
#         （名、签名、来源）不变。见
#         ~/workspace/cold-compile/struct-field-name-zh/ §1–§4。
#   [C22] 中文类型名（2026-11-29）：文件别名 `类型 向量 = Vec32` 在 isType
#         里仍提供 向量 候选（§2.3 的合并后注册，别名拼写文件优先）。见
#         ~/workspace/cold-compile/type-name-zh/ §1–§4。
#   [C23]–[C29] isType 中文前缀（2026-11-29）：`向|` → 向量 struct、
#         `映|` → 映射 struct、`字|` → 2 struct + 4 builtin、`字节|` → 2 行；
#         空前缀仍 21 行；英文 isType 与冷二进制逐字节一致；文件别名与
#         struct 行并存两行。见 ~/workspace/cold-compile/istype-type-name-zh/ §1–§4。
#         同轮改动：C14/C16 的 exp-ist-zh 五 struct 行显示改中文名（只变显示，
#         行数不变）；冷二进制（8e0b67e）对照另立 exp-ist-zh-cold（英文显示）。
#         本轮基线跟进（backend-type-name-zh）：冷二进制已是 6989c90（含
#         cmpTypeNameZh），冷对照与热端同用 exp-ist-zh，exp-ist-zh-cold 删去。
#
# Fixtures: 与 §1/§3 probes/B1/B1b/B2/B3/B4/B5-en/B6a–i 逐字节相同。
# 签名按 §3.1 第 6 项更正后的规范拼写（pkg*Signature 渲染，类型取英文拼写，
# 如 `加一(值: i32): i32`），不是 §2.11 示例的中文拼写。
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-pc, rebuilt from
#               src/aster.cpp unless PC_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-pc-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point PC_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN.
#
# Override points (env vars): ASTER_BIN, PC_COLD_BIN, PC_NO_REBUILD=1.
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

ASTER_BIN="${ASTER_BIN:-$TMPD/aster-pc}"
COLD_BIN="${PC_COLD_BIN:-$TMPD/aster-pc-base}"
W="$TMPD/pc-checks"
rm -rf "$W"; mkdir -p "$W/cases" "$W/out" "$W/complete"
PASS_N=0

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { PASS_N=$((PASS_N + 1)); printf '  %-44s %s\n' "$1" 'ok'; }
sha_file() { sha256sum "$1" | cut -d' ' -f1; }
run_logged() {
    rl_rcfile=$1; rl_outfile=$2; rl_errfile=$3; rl_dir=$4; shift 4
    rl_rc=0
    (cd "$rl_dir" && "$@" > "$rl_outfile" 2> "$rl_errfile") || rl_rc=$?
    echo "$rl_rc" > "$rl_rcfile"
}

echo "setup: strict rebuilds + source guards"
if [ "${PC_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "PC_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (PC_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${PC_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "PC_COLD_BIN is not executable: $COLD_BIN"
else
    git show HEAD:src/aster.cpp > "$W/aster.cpp" || fail "could not read HEAD:src/aster.cpp for the cold binary"
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I src -o "$COLD_BIN" "$W/aster.cpp"
    printf '  %-44s %s\n' 'strict rebuild (cold binary, HEAD)' 'ok'
fi
[ "$(sha_file "$ASTER_BIN")" != "$(sha_file "$COLD_BIN")" ] || fail "ASTER_BIN hashes identically to COLD_BIN: no worktree change, suite would pass vacuously"
printf '  %-44s %s\n' 'test binary md5' "$(md5sum "$ASTER_BIN" | cut -d' ' -f1)"
printf '  %-44s %s\n' 'cold binary md5' "$(md5sum "$COLD_BIN" | cut -d' ' -f1)"
for needle in 'enum class Kind { Unknown, Module, Type, Package, Chain, ChainFailed }' 'cmpLoadPackage' 'daemonRefreshPackages' 'onlyPublic' 'cmpRepairEnglishType' 'cmpEnglishTerminator'; do
    grep -qF -- "$needle" src/aster.cpp || fail "source guard missing: $needle"
done
ok 'source guards (Package Kind + cmpLoadPackage + daemonRefreshPackages + onlyPublic + isType repair)'

# A packed stdlib supplies the <package-dir> argument; the probe packages
# are installed the pkg way (packages/<canonical>/manifest.json + source)
# or flat (packages/*.ast), which is the layout complete resolves @导入
# through. Cursor columns count Unicode code points.
"$ASTER_BIN" pack --src-dir "$ROOT/stdlib" --out "$W/complete/pkg" > "$W/complete/pack.log" 2>&1 \
    || fail "complete pack failed (see $W/complete/pack.log)"
PKG="$W/complete/pkg"
ok 'packed stdlib for complete'

# run <tag> <bin> <format> <cursor> <file> [extra args...]: complete with
# --stdin (stdin MUST be the file itself), cold path (--socket-dir points
# at a nonexistent directory, so no daemon is involved).
run() {
    tag=$1; bin=$2; fmt=$3; cur=$4; file=$5; shift 5
    rc=0
    "$bin" complete --format "$fmt" --cursor "$cur" --stdin \
        --socket-dir "$W/out/nodaemon-$tag" "$PKG" "$file" "$@" \
        < "$file" > "$W/out/$tag.out" 2> "$W/out/$tag.err" || rc=$?
    echo "$rc" > "$W/out/$tag.rc"
    [ "$rc" = 0 ] || fail "run $tag: complete rc=$rc (see $W/out/$tag.err)"
}
check_exact() { # <tag> <expected-file> <label>
    if cmp -s "$W/out/$1.out" "$2"; then ok "$3";
    else echo "FAIL exact: $3"; echo "--- got ($1) ---"; cat "$W/out/$1.out"; echo "--- want ---"; cat "$2"; fail "exact mismatch: $3"; fi
}
check_contains() { # <tag> <needle> <label>
    if grep -qF "$2" "$W/out/$1.out"; then ok "$3";
    else echo "FAIL contains: $3 (missing [$2] in $1)"; cat "$W/out/$1.out"; fail "contains mismatch: $3"; fi
}
check_absent() { # <tag> <needle> <label>
    if grep -qF "$2" "$W/out/$1.out"; then echo "FAIL absent: $3 (found [$2] in $1)"; cat "$W/out/$1.out"; fail "absent mismatch: $3";
    else ok "$3"; fi
}
check_empty() { # <tag> <label>
    if [ ! -s "$W/out/$1.out" ]; then ok "$2";
    else echo "FAIL empty: $2"; cat "$W/out/$1.out"; fail "empty mismatch: $2"; fi
}
check_identical() { # <tag-a> <tag-b> <label>
    if cmp -s "$W/out/$1.out" "$W/out/$2.out"; then ok "$3";
    else echo "FAIL identical: $3"; echo "--- $1 ---"; cat "$W/out/$1.out"; echo "--- $2 ---"; cat "$W/out/$2.out"; fail "identical mismatch: $3"; fi
}
exp() { cat > "$W/out/exp-$1.txt"; }
mkproj() { # <name>: case dir with aster.proj (complete finds the project
    # by walking up from the file) + src/ + packages/.
    mkdir -p "$W/cases/$1/src" "$W/cases/$1/packages"
    cat > "$W/cases/$1/aster.proj" <<EOF
name complete_probe_$1
[language]
default = "zh"
allowed = ["zh", "en"]
src/main.ast
EOF
}
math_pkg() { # <file>: English demo.math package (Num + addOne).
    cat > "$1" <<'SRC'
// aster:language=en
package demo.math;
type Num = i32;
fn addOne(value: Num): Num {
return value + 1;
}
SRC
}
geo_pkg() { # <file>: English demo.geo package (Point/Pt/make/sum).
    cat > "$1" <<'SRC'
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
}
# install_pkg <casedir> <canonical> <srcfile>: pkg-style install of one
# package file (manifest.json with a live sha256, exports empty).
install_pkg() {
    mkdir -p "$1/packages/$2"
    cp "$3" "$1/packages/$2/$(basename "$3")"
    sha=$(sha256sum "$1/packages/$2/$(basename "$3")" | cut -d' ' -f1)
    cat > "$1/packages/$2/manifest.json" <<EOF
{
  "name": "$2",
  "version": "0.1.0",
  "files": [
    {"path": "$(basename "$3")", "sha256": "$sha"}
  ],
  "exports": []
}
EOF
}
exp_five_rows() { # the pre-B Unknown fallback: eighteen stdlib struct fields
# (five pre-Stage-1 + thirteen JSON fields; Stage 1 grew the union).
# (struct-field-name-zh: zh display follows name_zh now.)
    cat > "$W/out/exp-five-rows.txt" <<'EOF'
数据	field	data: ptr<u8>		member
长度	field	len: i64		member
数量	field	count: i32		member
容量	field	cap: i32		member
key	field	key: ptr<u8>		member
keylen	field	keylen: i32		member
val	field	val: ptr		member
src	field	src: ptr<u8>		member
pos	field	pos: i32		member
depth	field	depth: i32		member
种	field	种: i32		member
整数	field	整数: i64		member
小数	field	小数: i64		member
文本	field	文本: ptr		member
长度	field	长度: i32		member
子	field	子: ptr		member
数	field	数: i32		member
条目	field	ents: ptr		member
EOF
}
exp_five_rows

# ---------------------------------------------------------------------------
# Fixtures B1/B1b/B2/B3/B4/B5-en.
# ---------------------------------------------------------------------------
mkproj b1
math_pkg "$W/cases/b1/packages/math.ast"
geo_pkg "$W/cases/b1/packages/geo.ast"
cat > "$W/cases/b1/src/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
返回 数学.
结束 方法
SRC
cat > "$W/cases/b1/src/main-type.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
变量 y: 数学.
返回 0
结束 方法
SRC
mkproj b1b
math_pkg "$W/cases/b1b/packages/math.ast"
geo_pkg "$W/cases/b1b/packages/geo.ast"
install_pkg "$W/cases/b1b" demo.math "$W/cases/b1b/packages/math.ast"
install_pkg "$W/cases/b1b" demo.geo "$W/cases/b1b/packages/geo.ast"
rm "$W/cases/b1b/packages/math.ast" "$W/cases/b1b/packages/geo.ast"
cp "$W/cases/b1/src/main.ast" "$W/cases/b1b/src/main.ast"
mkproj b2
math_pkg "$W/cases/b2/packages/math.ast"
geo_pkg "$W/cases/b2/packages/geo.ast"
install_pkg "$W/cases/b2" demo.math "$W/cases/b2/packages/math.ast"
install_pkg "$W/cases/b2" demo.geo "$W/cases/b2/packages/geo.ast"
rm "$W/cases/b2/packages/math.ast" "$W/cases/b2/packages/geo.ast"
cat > "$W/cases/b2/src/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
变量 y: 几何.
返回 0
结束 方法
SRC
cat > "$W/cases/b2/src/main-value.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
返回 几何.
结束 方法
SRC
mkproj b3
cat > "$W/cases/b3/src/main.ast" <<'SRC'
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
cat > "$W/cases/b3/src/local.ast" <<'SRC'
结构 点
x: 整数
y: 整数
结束 结构
方法 启动方法(): 整数
变量 p: 点
返回 p.
结束 方法
SRC
mkproj b4
cat > "$W/cases/b4/packages/ui.ast" <<'SRC'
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
事件 增加:被单击() {
    刷新()
}
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
install_pkg "$W/cases/b4" demo.ui "$W/cases/b4/packages/ui.ast"
rm "$W/cases/b4/packages/ui.ast"
cat > "$W/cases/b4/src/main.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
返回 界面.
结束 方法
SRC
cat > "$W/cases/b4/src/main-type.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 y: 界面.
返回 0
结束 方法
SRC
cat > "$W/cases/b4/src/local.ast" <<'SRC'
结构 应用
计数: 整数
结束 结构
变量 g_app: 应用 = 应用 { 0 }
外部("aui_column") 方法 列(键: 整数): 整数
外部("aui_end") 方法 结束节点(): 整数
布局 页一(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
    }
}
方法 启动方法(): 整数
返回 页一.
结束 方法
SRC
mkproj b5en
math_pkg "$W/cases/b5en/packages/math.ast"
cat > "$W/cases/b5en/aster.proj" <<'SRC'
name complete_probe_en
[language]
default = "en"
allowed = ["zh", "en"]
src/main.ast
SRC
cat > "$W/cases/b5en/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { return Math.; }
SRC

# ---------------------------------------------------------------------------
# Fixtures [C14]: pure isType English (dangling type annotations, no member).
# The let fixture is main.ast (listed in aster.proj, as in b1); the others
# are extra files passed explicitly, as in main-type.ast. Every file also
# defines struct Mine in-file: the fix's observable is that a current-file
# type appears (other project files' types appear even unparsed, so they
# cannot discriminate). The package is demo.math (Num only, via math_pkg).
# ---------------------------------------------------------------------------
mkproj istype
math_pkg "$W/cases/istype/packages/math.ast"
cat > "$W/cases/istype/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
fn main(): i32 {
let y:
return 0;
}
SRC
cat > "$W/cases/istype/src/main-param.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
fn f(x: ) {
return 0;
}
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/istype/src/main-ret.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
fn f(): {
return 0;
}
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/istype/src/main-alias.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/istype/src/main-oneline.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
fn main(): i32 { let y:; }
SRC
cat > "$W/cases/istype/src/main-field.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct S {
x:
y: i32
}
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/istype/src/main-partial.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
fn main(): i32 {
let y: N
return 0;
}
SRC
cat > "$W/cases/istype/src/main-zh.ast" <<'SRC'
// aster:language=zh
@导入("demo.math").别名("数学")
结构 本地
x: 整数
结束 结构
方法 启动(): 整数
变量 y:
返回 0
结束 方法
SRC
# Fixtures [C15]: strings in the repair scan (leftover-2 (2), repair side).
# Same one-liner shape as main-oneline.ast, with a string/char literal
# holding a paren before the dangling `let y:` on the same line.
cat > "$W/cases/istype/src/main-str1.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { let s = "a("; let y:
}
SRC
cat > "$W/cases/istype/src/main-str1b.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { let s = "a("; let y: }
SRC
cat > "$W/cases/istype/src/main-str1c.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { let s = "ab"; let y:
}
SRC
cat > "$W/cases/istype/src/main-str6.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { let c: char = '('; let y:
}
SRC
cat > "$W/cases/istype/src/main-str6c.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { let c: char = 'x'; let y:
}
SRC
# Fixtures [C16]: alias self-candidate (leftover-2 (3)).
cat > "$W/cases/istype/src/main-zh-alias.ast" <<'SRC'
// aster:language=zh
@导入("demo.math").别名("数学")
结构 本地
x: 整数
结束 结构
类型 点 =
方法 启动(): 整数
返回 0
结束 方法
SRC
cat > "$W/cases/istype/src/main-alias-real.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
type T = i32;
fn main(): i32 {
let y:
return 0;
}
SRC
cat > "$W/cases/istype/src/main-alias-u.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Mine {
x: i32
}
type T = i32;
type U =
fn main(): i32 {
return 0;
}
SRC

# ---------------------------------------------------------------------------
# Fixtures [C17]–[C20]: leftover-3 (block comments, cursor in a string,
# mid-line aliases, same-name shadowing). One English project (l3) with the
# probe's demo.math (Num + App + addOne + getApp) and demo.conf (T, U);
# main.ast is a valid minimal file so the project sources always parse —
# every case file is an extra file passed explicitly, as in istype.
# The a6 case needs its own project (l3ax): its other.ast declares a real
# `type T = i32`, which must not leak into the other cases' type lists.
# ---------------------------------------------------------------------------
mkproj l3
cat > "$W/cases/l3/aster.proj" <<'SRC'
name leftover3_pc_l3
[language]
default = "en"
allowed = ["zh", "en"]
src/main.ast
SRC
cat > "$W/cases/l3/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
type Num = i32;
struct App { count: i32, label: string }
fn addOne(value: Num): Num {
return value + 1;
}
fn getApp(): App {
let a: App;
a.count = 41;
return a;
}
SRC
cat > "$W/cases/l3/packages/conf.ast" <<'SRC'
// aster:language=en
package demo.conf;
struct T { x: i32 }
struct U { y: i32 }
SRC
cat > "$W/cases/l3/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-b1a.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { /* ( */ let y:
}
SRC
cat > "$W/cases/l3/src/main-b1k.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
/* (
x( */ let y:
return 0;
}
SRC
cat > "$W/cases/l3/src/main-b1d.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
/* comment (
let y:
*/
return 0;
}
SRC
cat > "$W/cases/l3/src/main-b1f.ast" <<'SRC'
// aster:language=en
fn main(): i32 { let s: string = "x"; /*
more */
return 0; }
SRC
cat > "$W/cases/l3/src/main-b1e.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
/* (
*/ let y:
return 0;
}
SRC
cat > "$W/cases/l3/src/main-q2.ast" <<'SRC'
// aster:language=en
fn main(): i32 { let s: string = "
SRC
cat > "$W/cases/l3/src/main-q4.ast" <<'SRC'
// aster:language=en
fn main(): i32 { let c: char = '
return 0; }
SRC
cat > "$W/cases/l3/src/main-q5.ast" <<'SRC'
// aster:language=en
fn main(): i32 {
let count: i32 = 0;
// count
return count; }
SRC
cat > "$W/cases/l3/src/main-q6.ast" <<'SRC'
// aster:language=en
fn main(): i32 { let s: string = "a"; return 0; }
SRC
cat > "$W/cases/l3/src/main-q7.ast" <<'SRC'
方法 启动方法(): 整数
变量 s: 字符串 = "甲"
返回 0
结束 方法
SRC
cat > "$W/cases/l3/src/main-imp.ast" <<'SRC'
// aster:language=zh
导入 "
方法 启动方法(): 整数
返回 0
结束 方法
SRC
cat > "$W/cases/l3/src/main-m1.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn h(): i32 { return 0; } type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-m3.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
let x: i32 = 1; type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-m6.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
let xtype: i32 = 1; type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-m7.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn h(): string { return "type"; } type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-m2.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type A = i32; type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-m5.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-m10.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type T = i32; fn h(): i32 { return 0; } type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-a1.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type T = i32;
type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-a2.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
@import("demo.conf").alias("Conf")
type T =
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-a3.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
@import("demo.conf").alias("Conf")
fn main(): i32 {
let y:
return 0;
}
SRC
cat > "$W/cases/l3/src/main-a4.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
@import("demo.conf").alias("Conf")
type T = i32;
fn main(): i32 {
let y:
return 0;
}
SRC
cat > "$W/cases/l3/src/main-a5.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
@import("demo.conf").alias("Conf")
type T = i32;
type U =
fn main(): i32 {
return 0;
}
SRC
mkproj l3ax
cat > "$W/cases/l3ax/aster.proj" <<'SRC'
name leftover3_pc_l3ax
[language]
default = "en"
allowed = ["zh", "en"]
src/main.ast
src/other.ast
SRC
cat > "$W/cases/l3ax/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
type Num = i32;
struct App { count: i32, label: string }
fn addOne(value: Num): Num {
return value + 1;
}
fn getApp(): App {
let a: App;
a.count = 41;
return a;
}
SRC
cat > "$W/cases/l3ax/src/other.ast" <<'SRC'
// aster:language=en
type T = i32;
SRC
cat > "$W/cases/l3ax/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type T =
fn main(): i32 {
return 0;
}
SRC

# ---------------------------------------------------------------------------
# [C1] §1 regression + [C2] flat vs installed + [C4] position filtering.
# ---------------------------------------------------------------------------
echo '[C1] package-qualified completion, value and type positions'
run b1-math-v "$ASTER_BIN" text 4:7 "$W/cases/b1/src/main.ast"
run b1-math-t "$ASTER_BIN" text 4:10 "$W/cases/b1/src/main-type.ast"
run b1b-math-v "$ASTER_BIN" text 4:7 "$W/cases/b1b/src/main.ast"
run b2-geo-t "$ASTER_BIN" text 4:10 "$W/cases/b2/src/main.ast"
run b2-geo-v "$ASTER_BIN" text 4:7 "$W/cases/b2/src/main-value.ast"
run b4-ui-v "$ASTER_BIN" text 3:7 "$W/cases/b4/src/main.ast"
run b4-ui-t "$ASTER_BIN" text 3:10 "$W/cases/b4/src/main-type.ast"
run b1-math-v-json "$ASTER_BIN" json 4:7 "$W/cases/b1/src/main.ast"
run b2-geo-t-json "$ASTER_BIN" json 4:10 "$W/cases/b2/src/main.ast"
exp b1-math-v <<'EOF'
addOne	function	addOne(value: Num): Num		package
EOF
exp b1-math-t <<'EOF'
Num	type	type Num = i32		package
EOF
exp b2-geo-t <<'EOF'
Point	struct	struct Point { x: i32, y: i32 }		package
Pt	type	type Pt = Point		package
EOF
exp b2-geo-v <<'EOF'
Point	struct	struct Point { x: i32, y: i32 }		package
make	function	make(x: i32, y: i32): Pt		package
sum	function	sum(p: Pt): i32		package
EOF
exp b4-ui-v <<'EOF'
应用	struct	struct 应用 { 计数: i32, 页: i32, 语言: i32, 提醒: i32, 推广: i32, 滑杆: i32, 选择打开: i32 }		package
列	function	列(键: i32): i32		package
按钮	function	按钮(键: i32, 文本: ptr, 回调: fn(ptr):i32, 用户: ptr): i32		package
结束节点	function	结束节点(): i32		package
刷新	function	刷新(): i32		package
加一	function	加一(值: i32): i32		package
页一	layout	页一(s: ptr<应用>, 用户: ptr): 视图		package
g_app	global	let g_app: 应用		package
EOF
exp b4-ui-t <<'EOF'
应用	struct	struct 应用 { 计数: i32, 页: i32, 语言: i32, 提醒: i32, 推广: i32, 滑杆: i32, 选择打开: i32 }		package
EOF
exp b4-local-layout <<'EOF'
数据	field	data: ptr<u8>		member
长度	field	len: i64		member
数量	field	count: i32		member
容量	field	cap: i32		member
key	field	key: ptr<u8>		member
keylen	field	keylen: i32		member
val	field	val: ptr		member
src	field	src: ptr<u8>		member
pos	field	pos: i32		member
depth	field	depth: i32		member
种	field	种: i32		member
整数	field	整数: i64		member
小数	field	小数: i64		member
文本	field	文本: ptr		member
长度	field	长度: i32		member
子	field	子: ptr		member
数	field	数: i32		member
条目	field	ents: ptr		member
计数	field	计数: i32		member
EOF
check_exact b1-math-v "$W/out/exp-b1-math-v.txt" 'C1 B1 value: addOne only'
check_exact b1-math-t "$W/out/exp-b1-math-t.txt" 'C1/C4 B1 type: Num only, no addOne'
check_exact b1b-math-v "$W/out/exp-b1-math-v.txt" 'C1/C2 B1b installed == B1 flat'
check_exact b2-geo-t "$W/out/exp-b2-geo-t.txt" 'C1 B2 type: Point + Pt'
check_exact b2-geo-v "$W/out/exp-b2-geo-v.txt" 'C1/C4 B2 value: Point + make + sum, no Pt'
check_exact b4-ui-v "$W/out/exp-b4-ui-v.txt" 'C1 B4 value: full member set incl layout'
check_exact b4-ui-t "$W/out/exp-b4-ui-t.txt" 'C1/C4 B4 type: 应用 only'
check_contains b1-math-v-json '"name": "addOne"' 'C1 B1 json addOne'
check_contains b1-math-v-json '"package": "demo.math"' 'C1 B1 json package'
check_contains b1-math-v-json '"source": "package"' 'C1 B1 json source'
check_contains b2-geo-t-json '"name": "Point"' 'C1 B2 json Point'
check_contains b2-geo-t-json '"name": "Pt"' 'C1 B2 json Pt'
check_absent b2-geo-t-json 'addOne' 'C1/C4 B2 json type position has no addOne'
check_absent b1-math-t 'addOne' 'C4 B1 type position has no addOne'
check_absent b2-geo-v '	Pt	' 'C4 B2 value position has no Pt'

run b3-root-alias "$ASTER_BIN" text 7:9 "$W/cases/b3/src/main.ast"
run b3-root-struct "$ASTER_BIN" text 8:9 "$W/cases/b3/src/main.ast"
run b3-local-p "$ASTER_BIN" text 7:6 "$W/cases/b3/src/local.ast"
run b4-local-layout "$ASTER_BIN" text 12:7 "$W/cases/b4/src/local.ast"
run b5-enflag "$ASTER_BIN" text 4:7 "$W/cases/b1/src/main.ast" --language en
run b3-root-alias-b1 "$COLD_BIN" text 7:9 "$W/cases/b3/src/main.ast"
run b3-root-struct-b1 "$COLD_BIN" text 8:9 "$W/cases/b3/src/main.ast"
run b3-local-p-b1 "$COLD_BIN" text 7:6 "$W/cases/b3/src/local.ast"
check_identical b3-root-alias b3-root-alias-b1 'C1 B3 root alias unchanged'
check_identical b3-root-struct b3-root-struct-b1 'C1 B3 root struct unchanged'
check_identical b3-local-p b3-local-p-b1 'C1 B3 local p. unchanged'
check_exact b4-local-layout "$W/out/exp-b4-local-layout.txt" 'C1 B4 local layout: member set unchanged (zh display follows name_zh)'
check_exact b5-enflag "$W/out/exp-b1-math-v.txt" 'C1 B5-enflag addOne'
rc=0
"$ASTER_BIN" complete --format text --socket-dir "$W/out/nodaemon-nocursor" "$PKG" "$W/cases/b1/src/main.ast" \
    > "$W/out/b5-nocursor.out" 2> "$W/out/b5-nocursor.err" || rc=$?
[ "$rc" = 0 ] || fail "nocursor rc=$rc (see $W/out/b5-nocursor.err)"
rc=0
"$COLD_BIN" complete --format text --socket-dir "$W/out/nodaemon-nocursor-b1" "$PKG" "$W/cases/b1/src/main.ast" \
    > "$W/out/b5-nocursor-b1.out" 2> "$W/out/b5-nocursor-b1.err" || rc=$?
[ "$rc" = 0 ] || fail "nocursor baseline rc=$rc (see $W/out/b5-nocursor-b1.err)"
check_identical b5-nocursor b5-nocursor-b1 'C1 nocursor still 207 lines'
[ "$(wc -l < "$W/out/b5-nocursor.out")" = 207 ] || fail "nocursor: $(wc -l < "$W/out/b5-nocursor.out") lines, expected 207"
ok 'C1 nocursor lists exactly 207 stdlib rows'

# ---------------------------------------------------------------------------
# Fixtures B6a–i + [C3]–[C10].
# ---------------------------------------------------------------------------
mkproj b6a
cat > "$W/cases/b6a/packages/vis.ast" <<'SRC'
// aster:language=en
package demo.vis;
/** A public number. */
type Pub = i32;
struct PubRec { v: i32 }
@private
struct HidRec { v: i32 }
/** Adds nothing, documents the function. */
fn pubFn(x: Pub): Pub {
return x;
}
@private
fn hidFn(x: Pub): Pub {
return x;
}
let pubVal: Pub = 1;
@private
let hidVal: Pub = 2;
SRC
cat > "$W/cases/b6a/src/main.ast" <<'SRC'
@导入("demo.vis").别名("可见")
方法 启动方法(): 整数
返回 可见.
结束 方法
SRC
cat > "$W/cases/b6a/src/main-type.ast" <<'SRC'
@导入("demo.vis").别名("可见")
方法 启动方法(): 整数
变量 y: 可见.
返回 0
结束 方法
SRC

mkproj b6b
math_pkg "$W/cases/b6b/packages/math.ast"
geo_pkg "$W/cases/b6b/packages/geo.ast"
cat > "$W/cases/b6b/src/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 demo.math.
结束 方法
SRC
cat > "$W/cases/b6b/src/main-unimported.ast" <<'SRC'
@导入("demo.math").别名("数学")
方法 启动方法(): 整数
返回 demo.geo.
结束 方法
SRC

mkproj b6c
cat > "$W/cases/b6c/packages/empty.ast" <<'SRC'
// aster:language=en
package demo.empty;
@private
fn hidFn(x: i32): i32 {
return x;
}
@private
struct HidRec { v: i32 }
SRC
cat > "$W/cases/b6c/packages/void.ast" <<'SRC'
// aster:language=en
package demo.void;
SRC
cat > "$W/cases/b6c/src/main.ast" <<'SRC'
@导入("demo.empty").别名("空包")
方法 启动方法(): 整数
返回 空包.
结束 方法
SRC
cat > "$W/cases/b6c/src/main-type.ast" <<'SRC'
@导入("demo.empty").别名("空包")
方法 启动方法(): 整数
变量 y: 空包.
返回 0
结束 方法
SRC
cat > "$W/cases/b6c/src/main-void.ast" <<'SRC'
@导入("demo.void").别名("虚包")
方法 启动方法(): 整数
返回 虚包.
结束 方法
SRC

mkproj b6d
cat > "$W/cases/b6d/packages/a1.ast" <<'SRC'
// aster:language=en
package demo.a;
fn same(v: i32): i32 {
return v;
}
fn onlyA(v: i32): i32 {
return v;
}
SRC
cat > "$W/cases/b6d/packages/a2.ast" <<'SRC'
// aster:language=en
package demo.a;
fn same(v: i32): i32 {
return v + 1;
}
SRC
cat > "$W/cases/b6d/packages/b.ast" <<'SRC'
// aster:language=en
package demo.b;
fn same(v: i32, w: i32): i32 {
return v + w;
}
SRC
cat > "$W/cases/b6d/src/main.ast" <<'SRC'
@导入("demo.a").别名("甲")
@导入("demo.b").别名("乙")
方法 启动方法(): 整数
返回 甲.
结束 方法
SRC
cat > "$W/cases/b6d/src/main-b.ast" <<'SRC'
@导入("demo.a").别名("甲")
@导入("demo.b").别名("乙")
方法 启动方法(): 整数
返回 乙.
结束 方法
SRC

mkproj b6e
math_pkg "$W/cases/b6e/packages/math.ast"
geo_pkg "$W/cases/b6e/packages/geo.ast"
cat > "$W/cases/b6e/src/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("几何")
方法 启动方法(): 整数
返回 数学.a
结束 方法
SRC

mkproj b6f
math_pkg "$W/cases/b6f/packages/math.ast"
cat > "$W/cases/b6f/packages/geo.ast" <<'SRC'
// aster:language=en
package demo.geo = geo2;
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
cat > "$W/cases/b6f/src/main.ast" <<'SRC'
@导入("demo.math").别名("数学")
@导入("demo.geo").别名("数学")
方法 启动方法(): 整数
返回 数学.
结束 方法
SRC
cat > "$W/cases/b6f/src/main-alias.ast" <<'SRC'
@导入("geo2").别名("几何二")
方法 启动方法(): 整数
返回 几何二.
结束 方法
SRC

mkproj b6g
cat > "$W/cases/b6g/packages/bad.ast" <<'SRC'
// aster:language=en
package demo.bad;
fn broken( {
return 1;
}
SRC
cat > "$W/cases/b6g/src/main.ast" <<'SRC'
@导入("demo.bad").别名("坏")
方法 启动方法(): 整数
返回 坏.
结束 方法
SRC

mkproj b6h
cat > "$W/cases/b6h/packages/ui2.ast" <<'SRC'
包名 demo.ui2
结构 应用
计数: 整数
结束 结构
方法 公开方法(值: 整数): 整数
返回 值 + 1
结束 方法
@隐藏
方法 隐藏方法(值: 整数): 整数
返回 值 + 1
结束 方法
布局 公开页(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
@隐藏
布局 隐藏页(s: 指针<应用>, 用户: 指针): 视图 {
    列 主列 {
        按钮 增加, 指针("加")
    }
}
SRC
cat > "$W/cases/b6h/src/main.ast" <<'SRC'
@导入("demo.ui2").别名("界面二")
方法 启动方法(): 整数
返回 界面二.
结束 方法
SRC

mkproj b6i
math_pkg "$W/cases/b6i/packages/math.ast"
cat > "$W/cases/b6i/aster.proj" <<'SRC'
name complete_probe_en
[language]
default = "en"
allowed = ["zh", "en"]
src/main.ast
SRC
cat > "$W/cases/b6i/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
return Math.
}
SRC
cat > "$W/cases/b6i/src/main-type.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let y: Math.
return 0;
}
SRC

echo '[C3] visibility: hidden members never offered'
run b6a-vis-v "$ASTER_BIN" text 3:7 "$W/cases/b6a/src/main.ast"
run b6a-vis-t "$ASTER_BIN" text 3:10 "$W/cases/b6a/src/main-type.ast"
exp b6a-vis-v <<'EOF'
PubRec	struct	struct PubRec { v: i32 }		package
pubFn	function	pubFn(x: Pub): Pub	Adds nothing, documents the function.	package
pubVal	global	let pubVal: Pub		package
EOF
exp b6a-vis-t <<'EOF'
PubRec	struct	struct PubRec { v: i32 }		package
Pub	type	type Pub = i32	A public number.	package
EOF
check_exact b6a-vis-v "$W/out/exp-b6a-vis-v.txt" 'C3 B6a value public only + doc'
check_exact b6a-vis-t "$W/out/exp-b6a-vis-t.txt" 'C3 B6a type public only + doc'
check_absent b6a-vis-v 'hidFn' 'C3 B6a hidden fn absent'
check_absent b6a-vis-v 'HidRec' 'C3 B6a hidden struct absent'
check_absent b6a-vis-v 'hidVal' 'C3 B6a hidden global absent'

echo '[C5] canonical-name receiver'
run b6b-canon-v "$ASTER_BIN" text 3:14 "$W/cases/b6b/src/main.ast"
run b6b-unimp-v "$ASTER_BIN" text 3:14 "$W/cases/b6b/src/main-unimported.ast"
check_exact b6b-canon-v "$W/out/exp-b1-math-v.txt" 'C5 B6b demo.math. == 数学.'
check_exact b6b-unimp-v "$W/out/exp-five-rows.txt" 'C5 B6b unimported demo.geo. falls back to 18 rows'

echo '[C6] empty package: 0 rows, no fallback'
run b6c-empty-v "$ASTER_BIN" text 3:6 "$W/cases/b6c/src/main.ast"
run b6c-empty-t "$ASTER_BIN" text 3:10 "$W/cases/b6c/src/main-type.ast"
run b6c-void-v "$ASTER_BIN" text 3:6 "$W/cases/b6c/src/main-void.ast"
check_empty b6c-empty-v 'C6 B6c hidden-only package value 0 rows'
check_empty b6c-empty-t 'C6 B6c hidden-only package type 0 rows'
check_empty b6c-void-v 'C6 B6c declaration-free package 0 rows'

echo '[C7] same member name in two packages'
run b6d-a-v "$ASTER_BIN" text 4:6 "$W/cases/b6d/src/main.ast"
run b6d-b-v "$ASTER_BIN" text 4:6 "$W/cases/b6d/src/main-b.ast"
exp b6d-a-v <<'EOF'
same	function	same(v: i32): i32		package
onlyA	function	onlyA(v: i32): i32		package
EOF
exp b6d-b-v <<'EOF'
same	function	same(v: i32, w: i32): i32		package
EOF
check_exact b6d-a-v "$W/out/exp-b6d-a-v.txt" 'C7 B6d 甲 same deduped to one row + onlyA'
check_exact b6d-b-v "$W/out/exp-b6d-b-v.txt" 'C7 B6d 乙 same(v,w)'

echo '[C8] partial prefix'
run b6e-partial "$ASTER_BIN" text 4:8 "$W/cases/b6e/src/main.ast"
check_exact b6e-partial "$W/out/exp-b1-math-v.txt" 'C8 B6e 数学.a only addOne'

echo '[C9] alias conflicts'
run b6f-conflict "$ASTER_BIN" text 4:7 "$W/cases/b6f/src/main.ast"
run b6f-pkgalias "$ASTER_BIN" text 3:8 "$W/cases/b6f/src/main-alias.ast"
check_exact b6f-conflict "$W/out/exp-b2-geo-v.txt" 'C9 B6f second alias wins (geo members)'
check_exact b6f-pkgalias "$W/out/exp-b2-geo-v.txt" 'C9 B6f package-declared alias geo2 locates demo.geo'

echo '[C10] unparsable package falls back silently'
run b6g-bad-v "$ASTER_BIN" text 3:6 "$W/cases/b6g/src/main.ast"
check_exact b6g-bad-v "$W/out/exp-five-rows.txt" 'C10 B6g unparsable package falls back to 18 rows'

echo '[C3b] hidden layout'
run b6h-ui2-v "$ASTER_BIN" text 3:8 "$W/cases/b6h/src/main.ast"
exp b6h-ui2-v <<'EOF'
应用	struct	struct 应用 { 计数: i32 }		package
公开方法	function	公开方法(值: i32): i32		package
公开页	layout	公开页(s: ptr<应用>, 用户: ptr): 视图		package
EOF
check_exact b6h-ui2-v "$W/out/exp-b6h-ui2-v.txt" 'C3 B6h hidden layout/method absent, public layout shown'
check_absent b6h-ui2-v '隐藏方法' 'C3 B6h hidden method absent'
check_absent b6h-ui2-v '隐藏页' 'C3 B6h hidden layout absent'

echo '[C11] English member positions complete for real (repair fixed)'
run b5-en "$ASTER_BIN" text 3:30 "$W/cases/b5en/src/main.ast"
run b6i-en-v "$ASTER_BIN" text 4:13 "$W/cases/b6i/src/main.ast"
run b6i-en-t "$ASTER_BIN" text 4:13 "$W/cases/b6i/src/main-type.ast"
check_exact b5-en "$W/out/exp-b1-math-v.txt" 'C11 B5-en one-liner now gives addOne'
check_exact b6i-en-v "$W/out/exp-b1-math-v.txt" 'C11 B6i en value now gives addOne'
check_exact b6i-en-t "$W/out/exp-b1-math-t.txt" 'C11 B6i en type now gives Num'

echo '[C14] pure isType English completes for real (repair + package load)'
exp ist-let <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Mine	struct	struct Mine { x: i32 }		file
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp ist-alias <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Mine	struct	struct Mine { x: i32 }		file
T	type	type T = i32		file
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp ist-field <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
S	struct	struct S { x: i32, y: i32 }		file
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp ist-partial <<'EOF'
Num	type	type Num = i32		package
EOF
exp ist-zh <<'EOF'
字符串视图	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
字节缓冲	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
映射	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
向量	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
指针向量	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
本地	struct	struct 本地 { x: i32 }		file
Num	type	type Num = i32		package
字节	type	字节		builtin
短整数	type	短整数		builtin
整数	type	整数		builtin
长整数	type	长整数		builtin
u字节	type	u字节		builtin
u短整数	type	u短整数		builtin
u整数	type	u整数		builtin
u长整数	type	u长整数		builtin
单精度	type	单精度		builtin
小数	type	小数		builtin
逻辑型	type	逻辑型		builtin
字符	type	字符		builtin
字符串	type	字符串		builtin
字符串视图	type	字符串视图		builtin
指针	type	指针		builtin
空	type	空		builtin
EOF
run ist-let "$ASTER_BIN" text 7:7 "$W/cases/istype/src/main.ast"
run ist-param "$ASTER_BIN" text 6:8 "$W/cases/istype/src/main-param.ast"
run ist-ret "$ASTER_BIN" text 6:8 "$W/cases/istype/src/main-ret.ast"
run ist-oneline "$ASTER_BIN" text 6:24 "$W/cases/istype/src/main-oneline.ast"
run ist-alias "$ASTER_BIN" text 6:9 "$W/cases/istype/src/main-alias.ast"
run ist-field "$ASTER_BIN" text 4:3 "$W/cases/istype/src/main-field.ast"
run ist-partial "$ASTER_BIN" text 7:9 "$W/cases/istype/src/main-partial.ast"
run ist-zh "$ASTER_BIN" text 7:6 "$W/cases/istype/src/main-zh.ast"
check_exact ist-let "$W/out/exp-ist-let.txt" 'C14 let y: now gives Mine + Num (26 rows)'
check_exact ist-param "$W/out/exp-ist-let.txt" 'C14 fn f(x: now gives Mine + Num'
check_exact ist-ret "$W/out/exp-ist-let.txt" 'C14 fn f(): now gives Mine + Num'
check_exact ist-oneline "$W/out/exp-ist-let.txt" 'C14 one-liner let y: now gives Mine + Num'
check_exact ist-alias "$W/out/exp-ist-let.txt" 'C14 type T = now gives Mine + Num, no T (26 rows)'
check_exact ist-field "$W/out/exp-ist-field.txt" 'C14 struct field x: now gives S + Num (26 rows)'
check_exact ist-partial "$W/out/exp-ist-partial.txt" 'C14 let y: N prefix filters to Num only'
check_exact ist-zh "$W/out/exp-ist-zh.txt" 'C14 Chinese let y: now also gives Num (26 rows)'
# Cold controls: HEAD (62a4e37) already contains the isType package load,
# so the cold binary now gives the same 26 rows as the fix — these pin the
# current HEAD baseline instead of the old 21-row fallback.
run ist-let-cold "$COLD_BIN" text 7:7 "$W/cases/istype/src/main.ast"
run ist-field-cold "$COLD_BIN" text 4:3 "$W/cases/istype/src/main-field.ast"
run ist-zh-cold "$COLD_BIN" text 7:6 "$W/cases/istype/src/main-zh.ast"
check_exact ist-let-cold "$W/out/exp-ist-let.txt" 'C14 cold: let y: also gives Mine + Num (26 rows)'
check_exact ist-field-cold "$W/out/exp-ist-field.txt" 'C14 cold: struct field also gives S + Num'
check_contains ist-field-cold 'struct S { x: i32, y: i32 }' 'C14 cold: struct field still gives S'
check_exact ist-zh-cold "$W/out/exp-ist-zh.txt" 'C14 cold: Chinese let y: also gives Num (26 rows, same as hot)'
check_contains ist-zh-cold '本地' 'C14 cold: Chinese let y: still gives 本地'

# ---------------------------------------------------------------------------
# [C15] leftover-2 (2): strings in the repair scan. A paren inside a string
# (or char) literal before the dangling `let y:` on the same line must not
# count as an unclosed opener (owed closers / isHeader). The no-paren
# controls pin the repair itself; the cold control pins the old 21-row
# fallback on the string case.
# ---------------------------------------------------------------------------
echo '[C15] string paren before a dangling type annotation'
exp ist-str <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp ist-fallback <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
run ist-str1 "$ASTER_BIN" text 3:38 "$W/cases/istype/src/main-str1.ast"
run ist-str1b "$ASTER_BIN" text 3:38 "$W/cases/istype/src/main-str1b.ast"
run ist-str1c "$ASTER_BIN" text 3:38 "$W/cases/istype/src/main-str1c.ast"
run ist-str6 "$ASTER_BIN" text 3:43 "$W/cases/istype/src/main-str6.ast"
run ist-str6c "$ASTER_BIN" text 3:43 "$W/cases/istype/src/main-str6c.ast"
check_exact ist-str1 "$W/out/exp-ist-str.txt" 'C15 let y: after "a(" now gives Num (25 rows)'
check_exact ist-str1b "$W/out/exp-ist-str.txt" 'C15 let y: after "a(" (same line }) now gives Num'
check_exact ist-str1c "$W/out/exp-ist-str.txt" 'C15 let y: after "ab" still gives Num (control)'
check_exact ist-str6 "$W/out/exp-ist-str.txt" 'C15 let y: after a paren char now gives Num'
check_exact ist-str6c "$W/out/exp-ist-str.txt" 'C15 let y: after a plain char still gives Num (control)'
run ist-str1-cold "$COLD_BIN" text 3:38 "$W/cases/istype/src/main-str1.ast"
# Cold baseline moved: HEAD (63e8c97) already contains the leftover-2
# string-mask repair fix, so the cold binary now gives the same 25 rows
# as the fix — this pins the current HEAD baseline, not the old 21-row
# fallback (same pattern as the C14 cold controls above).
check_exact ist-str1-cold "$W/out/exp-ist-str.txt" 'C15 cold: let y: after "a(" also gives Num (25 rows)'

# ---------------------------------------------------------------------------
# [C16] leftover-2 (3): `type T =` no longer lists T itself. The alias
# line's repair dummy makes T parse, so the candidate list used to include
# the alias being declared; the filter drops it in both languages. A real
# alias declared elsewhere still lists (u3), and only the cursor-line
# alias is dropped when both exist (u4). The cold control pins the old
# 24-row list with T.
# ---------------------------------------------------------------------------
echo '[C16] alias line no longer lists the alias itself'
run ist-alias-fix "$ASTER_BIN" text 6:9 "$W/cases/istype/src/main-alias.ast"
run ist-zh-alias "$ASTER_BIN" text 6:7 "$W/cases/istype/src/main-zh-alias.ast"
run ist-alias-real "$ASTER_BIN" text 8:7 "$W/cases/istype/src/main-alias-real.ast"
run ist-alias-u "$ASTER_BIN" text 7:9 "$W/cases/istype/src/main-alias-u.ast"
check_exact ist-alias-fix "$W/out/exp-ist-let.txt" 'C16 type T = now gives Mine + Num, no T (26 rows)'
check_exact ist-zh-alias "$W/out/exp-ist-zh.txt" 'C16 Chinese 类型 点 = now gives 本地 + Num, no 点 (26 rows)'
check_exact ist-alias-real "$W/out/exp-ist-alias.txt" 'C16 let y: still lists a real alias T elsewhere (27 rows)'
check_exact ist-alias-u "$W/out/exp-ist-alias.txt" 'C16 type U = lists T but not U (27 rows)'
run ist-alias-cold "$COLD_BIN" text 6:9 "$W/cases/istype/src/main-alias.ast"
# Cold baseline moved: HEAD (63e8c97) already contains the leftover-2
# alias self-filter, so the cold binary now gives the same 26 rows as the
# fix — this pins the current HEAD baseline, not the old 24-row list
# with T (same pattern as the C14 cold controls above).
check_exact ist-alias-cold "$W/out/exp-ist-let.txt" 'C16 cold: type T = also drops T (26 rows)'

# ---------------------------------------------------------------------------
# [C17] leftover-3 (1), repair side: a paren inside a `/* */` block comment
# no longer fools the repair scans (same-line mask + cross-line comment
# state); a cursor inside a comment gives 0 rows. The b1e control (comment
# closes on the cursor line) already worked and must stay 26 rows.
# ---------------------------------------------------------------------------
echo '[C17] block comment paren before a dangling type annotation'
exp l3-23 <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
run l3-b1a "$ASTER_BIN" text 3:32 "$W/cases/l3/src/main-b1a.ast"
run l3-b1k "$ASTER_BIN" text 5:13 "$W/cases/l3/src/main-b1k.ast"
run l3-b1d "$ASTER_BIN" text 5:7 "$W/cases/l3/src/main-b1d.ast"
run l3-b1f "$ASTER_BIN" text 2:41 "$W/cases/l3/src/main-b1f.ast"
run l3-b1e "$ASTER_BIN" text 5:10 "$W/cases/l3/src/main-b1e.ast"
check_exact l3-b1a "$W/out/exp-l3-23.txt" 'C17 let y: after /* ( */ now gives App + Num (26 rows)'
check_exact l3-b1k "$W/out/exp-l3-23.txt" 'C17 let y: after a comment opened earlier now gives App + Num'
check_empty l3-b1d 'C17 cursor inside a multi-line comment gives 0 rows'
check_empty l3-b1f 'C17 cursor inside a same-line comment gives 0 rows'
check_exact l3-b1e "$W/out/exp-l3-23.txt" 'C17 comment closes on the cursor line still gives 26 rows (control)'

# ---------------------------------------------------------------------------
# [C18] leftover-3 (2): a cursor inside a string/char literal or a comment
# gives 0 rows; import lines are exempt (`导入 "` still offers the known
# modules); a cursor just past a closed string is unaffected (q6 control —
# the row count follows the project, so only non-empty + the `s` row are
# pinned, as in the §2 design).
# ---------------------------------------------------------------------------
echo '[C18] cursor inside a string literal gives nothing'
exp l3-imp <<'EOF'
标准库	module	standard		package
文本	module	standard.text		package
EOF
run l3-q2 "$ASTER_BIN" text 2:35 "$W/cases/l3/src/main-q2.ast"
run l3-q4 "$ASTER_BIN" text 2:33 "$W/cases/l3/src/main-q4.ast"
run l3-q5 "$ASTER_BIN" text 4:9 "$W/cases/l3/src/main-q5.ast"
run l3-q7 "$ASTER_BIN" text 2:14 "$W/cases/l3/src/main-q7.ast"
run l3-imp "$ASTER_BIN" text 2:5 "$W/cases/l3/src/main-imp.ast"
run l3-q6 "$ASTER_BIN" text 2:37 "$W/cases/l3/src/main-q6.ast"
check_empty l3-q2 'C18 cursor in an unterminated string gives 0 rows'
check_empty l3-q4 'C18 cursor in an unterminated char literal gives 0 rows'
check_empty l3-q5 'C18 cursor in a // comment gives 0 rows'
check_empty l3-q7 'C18 cursor in a Chinese string gives 0 rows'
check_exact l3-imp "$W/out/exp-l3-imp.txt" 'C18 import line still offers [标准库 文本] (exempt)'
[ -s "$W/out/l3-q6.out" ] || fail 'C18 control: cursor after a closed string gave 0 rows'
check_contains l3-q6 's	variable	s: string		file' 'C18 control: cursor after a closed string still lists s'

# ---------------------------------------------------------------------------
# [C19] leftover-3 (3): a mid-line alias (`... } type T =`) is now a type
# position: the last alias keyword on the line decides, not the line start.
# Two aliases on one line drop the cursor-line name and keep the other;
# `xtype` and a string holding "type" do not count as keywords. The m10
# control (a real alias redeclared mid-line) still falls back to 24 rows.
# ---------------------------------------------------------------------------
echo '[C19] mid-line alias is a type position'
exp l3-24a <<'EOF'
A	type	type A = i32		file
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
run l3-m1 "$ASTER_BIN" text 3:35 "$W/cases/l3/src/main-m1.ast"
run l3-m3 "$ASTER_BIN" text 3:25 "$W/cases/l3/src/main-m3.ast"
run l3-m6 "$ASTER_BIN" text 3:29 "$W/cases/l3/src/main-m6.ast"
run l3-m7 "$ASTER_BIN" text 3:43 "$W/cases/l3/src/main-m7.ast"
run l3-m2 "$ASTER_BIN" text 3:23 "$W/cases/l3/src/main-m2.ast"
run l3-m5 "$ASTER_BIN" text 3:9 "$W/cases/l3/src/main-m5.ast"
run l3-m10 "$ASTER_BIN" text 3:49 "$W/cases/l3/src/main-m10.ast"
check_exact l3-m1 "$W/out/exp-l3-23.txt" 'C19 mid-line alias after a function now gives 26 rows'
check_exact l3-m3 "$W/out/exp-l3-23.txt" 'C19 mid-line alias after a global now gives 26 rows'
check_exact l3-m6 "$W/out/exp-l3-23.txt" 'C19 xtype is not a keyword: mid-line alias gives 26 rows'
check_exact l3-m7 "$W/out/exp-l3-23.txt" 'C19 "type" in a string is not a keyword: mid-line alias gives 26 rows'
check_exact l3-m2 "$W/out/exp-l3-24a.txt" 'C19 two aliases on one line: T dropped, A kept (27 rows)'
check_exact l3-m5 "$W/out/exp-l3-23.txt" 'C19 line-start alias still gives 26 rows (control)'
check_exact l3-m10 "$W/out/exp-ist-fallback.txt" 'C19 real alias redeclared mid-line still falls back (24 rows)'

# ---------------------------------------------------------------------------
# [C20] leftover-3 (4) invariance: same-name shadowing keeps the existing
# semantics — a cursor-line redeclaration of a real alias falls back (a1);
# a package type shadowed by a cursor-line alias stays hidden (a2); a
# cross-file alias stays hidden at the cursor line (a6); a package type is
# still offered at `let y:` (a3), a local alias still wins there (a4), and
# another alias still keeps T (a5, where the file's own `type T = i32`
# shadows the package struct — local wins, as in L4a).
# ---------------------------------------------------------------------------
echo '[C20] same-name shadowing is unchanged'
exp l3-24u <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
U	struct	struct U { y: i32 }		package
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp l3-25 <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
T	struct	struct T { x: i32 }		package
U	struct	struct U { y: i32 }		package
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp l3-25t <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
T	type	type T = i32		file
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
U	struct	struct U { y: i32 }		package
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
exp l3-24t <<'EOF'
AsterStringView	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
Buf	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
Map	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
T	type	type T = i32		file
Vec32	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
VecPtr	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
i8	type	i8		builtin
i16	type	i16		builtin
i32	type	i32		builtin
i64	type	i64		builtin
u8	type	u8		builtin
u16	type	u16		builtin
u32	type	u32		builtin
u64	type	u64		builtin
f32	type	f32		builtin
f64	type	f64		builtin
bool	type	bool		builtin
char	type	char		builtin
string	type	string		builtin
string_view	type	string_view		builtin
ptr	type	ptr		builtin
void	type	void		builtin
EOF
run l3-a1 "$ASTER_BIN" text 4:9 "$W/cases/l3/src/main-a1.ast"
run l3-a2 "$ASTER_BIN" text 4:9 "$W/cases/l3/src/main-a2.ast"
run l3-a6 "$ASTER_BIN" text 3:9 "$W/cases/l3ax/src/main.ast"
run l3-a3 "$ASTER_BIN" text 5:7 "$W/cases/l3/src/main-a3.ast"
run l3-a4 "$ASTER_BIN" text 6:7 "$W/cases/l3/src/main-a4.ast"
run l3-a5 "$ASTER_BIN" text 5:9 "$W/cases/l3/src/main-a5.ast"
check_exact l3-a1 "$W/out/exp-ist-fallback.txt" 'C20 redeclared real alias still falls back (24 rows)'
check_exact l3-a2 "$W/out/exp-l3-24u.txt" 'C20 package T shadowed by cursor-line alias stays hidden (27 rows, U only)'
check_exact l3-a6 "$W/out/exp-l3-23.txt" 'C20 cross-file alias stays hidden at the cursor line (26 rows)'
check_exact l3-a3 "$W/out/exp-l3-25.txt" 'C20 package T still offered at let y: (28 rows, struct T)'
check_exact l3-a4 "$W/out/exp-l3-25t.txt" 'C20 local alias still wins at let y: (28 rows, type T = i32)'
check_exact l3-a5 "$W/out/exp-l3-24t.txt" 'C20 other alias keeps T as the file alias (27 rows)'

# ---------------------------------------------------------------------------
# [C22] Chinese type names: a file alias `向量 = Vec32` still offers its
# 向量 candidate at `变量 v:` — the manifest alias spelling must not shadow
# a file's own declaration (post-merge registration, §2.3). Backend follow-up
# (backend-type-name-zh): 向量 is now a reserved word in zh files, so the
# alias can no longer be declared in a zh file — it lives in alias-en.ast
# (en: 向量 is still an ordinary identifier) and is offered as a `project`
# row in the zh file. The zh-declaration rejection is pinned by
# cn-backend-checks [20/20] case g.
# ---------------------------------------------------------------------------
mkproj l4
cat > "$W/cases/l4/src/main.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
返回 0
结束 方法
SRC
cat > "$W/cases/l4/src/alias-en.ast" <<'SRC'
// aster:language=en
type 向量 = Vec32;
fn helper(): i32 {
return 0;
}
SRC
printf '%s\n' 'src/alias-en.ast' >> "$W/cases/l4/aster.proj"
cat > "$W/cases/l4/src/main-t14.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v:
结束 方法
SRC
exp l4-t14 <<'EOF'
字符串视图	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
字节缓冲	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
映射	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
向量	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
指针向量	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
向量	type	type 向量 = Vec32		project
字节	type	字节		builtin
短整数	type	短整数		builtin
整数	type	整数		builtin
长整数	type	长整数		builtin
u字节	type	u字节		builtin
u短整数	type	u短整数		builtin
u整数	type	u整数		builtin
u长整数	type	u长整数		builtin
单精度	type	单精度		builtin
小数	type	小数		builtin
逻辑型	type	逻辑型		builtin
字符	type	字符		builtin
字符串	type	字符串		builtin
字符串视图	type	字符串视图		builtin
指针	type	指针		builtin
空	type	空		builtin
EOF
echo '[C22] file alias 向量 (en file) still offered at 变量 v:'
run l4-t14 "$ASTER_BIN" text 3:6 "$W/cases/l4/src/main-t14.ast"
check_exact l4-t14 "$W/out/exp-l4-t14.txt" 'C22 file alias 向量 keeps its isType candidate (25 rows)'

# ---------------------------------------------------------------------------
# [C23]-[C29] isType Chinese prefixes: a Chinese prefix at `变量 v:` offers
# the manifest struct whose name_zh it prefixes (cmpTypeNameZh); the empty
# prefix still lists 24 rows, and English isType is byte-identical to cold.
# l5 has no alias file (an alias in any project file would leak into the
# no-alias checks); l6 holds only the alias case. See
# ~/workspace/cold-compile/istype-type-name-zh/ §1–§4.
# ---------------------------------------------------------------------------
mkproj l5
cat > "$W/cases/l5/src/main.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
返回 0
结束 方法
SRC
cat > "$W/cases/l5/src/main-i-xiang.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 向
结束 方法
SRC
cat > "$W/cases/l5/src/main-i-ying.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 映
结束 方法
SRC
cat > "$W/cases/l5/src/main-i-zi.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 字
结束 方法
SRC
cat > "$W/cases/l5/src/main-i-jie.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 字节
结束 方法
SRC
cat > "$W/cases/l5/src/main-i-empty.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v:
结束 方法
SRC
cat > "$W/cases/l5/src/main-i7-en.ast" <<'SRC'
// aster:language=en
fn main(): i32
let v:
end fn
SRC
mkproj l6
cat > "$W/cases/l6/src/main.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
返回 0
结束 方法
SRC
# l6 alias lives in an en file: 向量 is a reserved word in zh files since
# backend-type-name-zh, so a zh `类型 向量 = Vec32` no longer parses; the en
# declaration still offers the alias row (source `project`) at `变量 v: 向`.
cat > "$W/cases/l6/src/alias-en.ast" <<'SRC'
// aster:language=en
type 向量 = Vec32;
fn helper(): i32 {
return 0;
}
SRC
printf '%s\n' 'src/alias-en.ast' >> "$W/cases/l6/aster.proj"
cat > "$W/cases/l6/src/main-i9-xiang.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 向
结束 方法
SRC
exp i-xiang <<'EOF'
向量	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
EOF
exp i-ying <<'EOF'
映射	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
EOF
exp i-zi <<'EOF'
字符串视图	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
字节缓冲	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
字节	type	字节		builtin
字符	type	字符		builtin
字符串	type	字符串		builtin
字符串视图	type	字符串视图		builtin
EOF
exp i-jie <<'EOF'
字节缓冲	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
字节	type	字节		builtin
EOF
exp i-empty <<'EOF'
字符串视图	struct	struct AsterStringView { data: ptr<u8>, len: i64 }		package
字节缓冲	struct	struct Buf { data: ptr, count: i32, cap: i32 }		package
JsonMember	struct	struct JsonMember { key: ptr<u8>, keylen: i32, val: ptr }		package
JsonParser	struct	struct JsonParser { src: ptr<u8>, len: i32, pos: i32, depth: i32 }		package
Json值	struct	struct Json值 { 种: i32, 整数: i64, 小数: i64, 文本: ptr, 长度: i32, 子: ptr, 数: i32 }		package
映射	struct	struct Map { ents: ptr, count: i32, cap: i32 }		package
向量	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
指针向量	struct	struct VecPtr { data: ptr, count: i32, cap: i32 }		package
字节	type	字节		builtin
短整数	type	短整数		builtin
整数	type	整数		builtin
长整数	type	长整数		builtin
u字节	type	u字节		builtin
u短整数	type	u短整数		builtin
u整数	type	u整数		builtin
u长整数	type	u长整数		builtin
单精度	type	单精度		builtin
小数	type	小数		builtin
逻辑型	type	逻辑型		builtin
字符	type	字符		builtin
字符串	type	字符串		builtin
字符串视图	type	字符串视图		builtin
指针	type	指针		builtin
空	type	空		builtin
EOF
exp i9-xiang <<'EOF'
向量	struct	struct Vec32 { data: ptr, count: i32, cap: i32 }		package
向量	type	type 向量 = Vec32		project
EOF
echo '[C23] isType prefix 向 offers 向量 struct'
run i-xiang "$ASTER_BIN" text 3:8 "$W/cases/l5/src/main-i-xiang.ast"
check_exact i-xiang "$W/out/exp-i-xiang.txt" 'C23 isType 向 gives 向量 struct'
echo '[C24] isType prefix 映 offers 映射 struct'
run i-ying "$ASTER_BIN" text 3:8 "$W/cases/l5/src/main-i-ying.ast"
check_exact i-ying "$W/out/exp-i-ying.txt" 'C24 isType 映 gives 映射 struct'
echo '[C25] isType prefix 字 offers 2 struct rows + 4 builtin rows'
run i-zi "$ASTER_BIN" text 3:8 "$W/cases/l5/src/main-i-zi.ast"
check_exact i-zi "$W/out/exp-i-zi.txt" 'C25 isType 字 gives 6 rows'
echo '[C26] isType prefix 字节 offers Buf struct + 字节 builtin'
run i-jie "$ASTER_BIN" text 3:9 "$W/cases/l5/src/main-i-jie.ast"
check_exact i-jie "$W/out/exp-i-jie.txt" 'C26 isType 字节 gives 2 rows'
echo '[C27] isType empty prefix still lists 24 rows'
run i-empty "$ASTER_BIN" text 3:6 "$W/cases/l5/src/main-i-empty.ast"
check_exact i-empty "$W/out/exp-i-empty.txt" 'C27 isType empty prefix lists 24 rows'
echo '[C28] file alias + 向 offers struct and alias rows'
run i9-xiang "$ASTER_BIN" text 3:8 "$W/cases/l6/src/main-i9-xiang.ast"
check_exact i9-xiang "$W/out/exp-i9-xiang.txt" 'C28 isType 向 with file alias gives 2 向量 rows'
echo '[C29] English isType empty prefix identical to cold'
run i7-en "$ASTER_BIN" text 3:7 "$W/cases/l5/src/main-i7-en.ast"
run i7-en-cold "$COLD_BIN" text 3:7 "$W/cases/l5/src/main-i7-en.ast"
check_identical i7-en i7-en-cold 'C29 English isType empty prefix unchanged'

# ---------------------------------------------------------------------------
# [C12] daemon: cold == daemon, cache hit lookup, refresh, clean stop.
# Each §1 project is copied to $W/daemon-<name> and served from there so
# the probe fixtures stay clean. The on-disk probe files bake the cursor
# dot in (`返回 数学.`), which does not parse — the daemon reads project
# sources from disk, so its refresh would fail and every request would
# cold-fall-back. Sanitize the copy's disk files to a parseable form (the
# real editor state: disk = last saved, stdin = unsaved cursor text);
# stdin below still carries the original dotted text.
# ---------------------------------------------------------------------------
echo '[C12] daemon: cold == daemon, cache hit, refresh, clean stop'
DM="$W/daemon"
mkdir -p "$DM"
stop_all() {
    for p in b1 b1b b2 b3 b4 b5en istype; do
        "$ASTER_BIN" serve stop --project "$DM/daemon-$p" > /dev/null 2>&1 || true
    done
}
trap stop_all EXIT
serve_case() {
    name=$1
    rm -rf "$DM/daemon-$name"
    cp -r "$W/cases/$name" "$DM/daemon-$name"
    sed -i -e 's/返回 数学\./返回 0/' -e 's/返回 几何\./返回 0/' \
           -e 's/返回 界面\./返回 0/' \
           -e 's/变量 y: 数学\./变量 y: 整数/' -e 's/变量 y: 几何\./变量 y: 整数/' \
           -e 's/变量 y: 界面\./变量 y: 整数/' -e 's/return Math\.;/return 0;/' \
           -e 's/^let y:$/let y: i32;/' \
           "$DM/daemon-$name/src/"*.ast
    setsid "$ASTER_BIN" serve --project "$DM/daemon-$name" \
        --socket-dir "$DM/daemon-$name/build/.cache" --detached \
        > "$DM/serve-$name.log" 2>&1 < /dev/null &
    sleep 2
    "$ASTER_BIN" serve status --project "$DM/daemon-$name" > /dev/null \
        || fail "daemon did not come up: $name"
    ok "daemon up: $name"
}
cmp_case() {
    tag=$1; proj=$2; fmt=$3; cur=$4; rel=$5; shift 5
    file="$DM/daemon-$proj/$rel"
    orig="$W/cases/$proj/$rel"
    rc=0
    "$ASTER_BIN" complete --format "$fmt" --cursor "$cur" --stdin \
        "$PKG" "$file" "$@" < "$orig" > "$W/out/$tag.daemon.out" 2> "$W/out/$tag.daemon.err" || rc=$?
    [ "$rc" = 0 ] || fail "daemon complete $tag rc=$rc (see $W/out/$tag.daemon.err)"
    rc=0
    "$ASTER_BIN" complete --format "$fmt" --cursor "$cur" --stdin \
        --socket-dir "$W/out/nodaemon-d-$tag" "$PKG" "$file" "$@" \
        < "$orig" > "$W/out/$tag.cold.out" 2> "$W/out/$tag.cold.err" || rc=$?
    [ "$rc" = 0 ] || fail "cold complete $tag rc=$rc (see $W/out/$tag.cold.err)"
    if cmp -s "$W/out/$tag.daemon.out" "$W/out/$tag.cold.out"; then ok "cold==daemon: $tag";
    else echo "FAIL cold!=daemon: $tag"; echo "--- daemon ---"; cat "$W/out/$tag.daemon.out"; echo "--- cold ---"; cat "$W/out/$tag.cold.out"; fail "cold!=daemon: $tag"; fi
}
serve_case b1
cmp_case b1-math-v b1 text 4:7 src/main.ast
cmp_case b1-math-t b1 text 4:10 src/main-type.ast
cmp_case b1-math-v2 b1 text 4:7 src/main.ast
cmp_case b1-math-v-json b1 json 4:7 src/main.ast
# Cache invalidation: add a public fn to the package, complete again —
# the new member must appear without restarting the daemon.
printf '\nfn addTwo(value: Num): Num {\nreturn value + 2;\n}\n' >> "$DM/daemon-b1/packages/math.ast"
sleep 1
cmp_case b1-math-v-after-edit b1 text 4:7 src/main.ast
grep -q 'addTwo' "$W/out/b1-math-v-after-edit.daemon.out" || fail 'cache refresh: addTwo missing after package edit'
ok 'cache refresh: addTwo appears after package edit'
# Restore the package file, complete again — addTwo must disappear.
cp "$W/cases/b1/packages/math.ast" "$DM/daemon-b1/packages/math.ast"
sleep 1
cmp_case b1-math-v-after-restore b1 text 4:7 src/main.ast
if grep -q 'addTwo' "$W/out/b1-math-v-after-restore.daemon.out"; then fail 'cache refresh: addTwo still present after restore'; fi
ok 'cache refresh: addTwo gone after restore'

serve_case b1b
cmp_case b1b-math-v b1b text 4:7 src/main.ast
serve_case b2
cmp_case b2-geo-t b2 text 4:10 src/main.ast
cmp_case b2-geo-v b2 text 4:7 src/main-value.ast
serve_case b3
cmp_case b3-root-alias b3 text 7:9 src/main.ast
cmp_case b3-local-p b3 text 7:6 src/local.ast
serve_case b4
cmp_case b4-ui-v b4 text 3:7 src/main.ast
cmp_case b4-ui-t b4 text 3:10 src/main-type.ast
serve_case b5en
cmp_case b5-en b5en text 3:30 src/main.ast
serve_case istype
cmp_case ist-let istype text 7:7 src/main.ast
if grep -l 'refresh failed' "$DM"/serve-*.log > /dev/null 2>&1; then
    grep -H 'refresh failed' "$DM"/serve-*.log; fail 'daemon refresh failed somewhere'
fi
ok 'no daemon refresh failures'
# Cache-hit lookup timings, written to the suite log: first request for a
# package pays the load, later ones are one map lookup + assembly.
grep -h 'complete: .* lookup ' "$DM"/serve-*.log | sed 's/^.*complete: //' > "$W/daemon-lookup.log"
[ -s "$W/daemon-lookup.log" ] || fail 'no complete: lookup lines in serve logs'
ok 'daemon lookup timings logged'
first_lookup=$(grep 'complete: .* lookup ' "$DM/serve-b1.log" | head -1 | sed 's/.*lookup \([0-9]*\) us.*/\1/')
second_lookup=$(grep 'complete: .* lookup ' "$DM/serve-b1.log" | sed -n '3p' | sed 's/.*lookup \([0-9]*\) us.*/\1/')
[ -n "$first_lookup" ] && [ -n "$second_lookup" ] || fail "could not parse lookupUs from serve-b1.log (first=$first_lookup second=$second_lookup)"
[ "$second_lookup" -lt "$first_lookup" ] || fail "cache hit lookup ($second_lookup us) not below first load ($first_lookup us)"
ok "daemon cache hit: lookup $second_lookup us < first load $first_lookup us"
# Clean stop: stop every daemon, then check no serve process survives.
stop_all
trap - EXIT
sleep 1
ps -ef | grep -F "$ASTER_BIN serve" | grep -v grep > "$W/daemon-ps-after-stop.log" || true
if [ -s "$W/daemon-ps-after-stop.log" ]; then
    cat "$W/daemon-ps-after-stop.log"
    pkill -f "$ASTER_BIN serve" || true
    fail 'daemon processes survived serve stop (killed above)'
fi
ok 'daemons stopped cleanly (ps shows no residue)'
for p in b1 b1b b2 b3 b4 b5en istype; do
    if "$ASTER_BIN" serve status --project "$DM/daemon-$p" > /dev/null 2>&1; then
        fail "daemon still answers status after stop: $p"
    fi
done
ok 'serve status fails for every stopped daemon'

echo "PASS: package-complete-checks: $PASS_N cases"