#!/bin/sh
# tests/chained-receiver-complete-checks.sh
#
# 链式接收者补全缺口（~/workspace/cold-compile/chained-receiver-complete/ §1）：
# complete 只解析单段接收者——`cmpResolveChain` 本身能折叠多段字段链，
# 但入口抽取只认 `[标识符.]` 串与裸调用名：包头链（`界面.应用.`）全串
# join 查 imports 表不中、首段又不在 scope/types 里，一律落入 Unknown
# 并集；调用段只在链尾且被调者在 fnReturns 里时才解析（包方法调用与
# 链中调用都不对，`取点().x.` 还会丢掉 `.x`）；中间段失败也回退并集。
#
# §3 修复（只动 src/aster.cpp，+375/−36）：CmpReceiver::Kind 加
# Chain/ChainFailed；新增 cmpParseChainSegments（往回扫找链首，正向按
# 顶层 `.` 切段，每段 `名字` 或 `名字(…)`）与 cmpResolveChainWalk
# （逐段状态机 Start/Module/Package/Type，头部最长前缀匹配模块与
# imports，包段查已加载包的 types/topLevel，调用段取返回类型）；
# 包索引 + loader 提至解析之前（旧加载块逻辑原样抽出，resident 缓存
# 语义不变）；≥2 段且当前文件解析成功时走 walker，单段与解析失败时走
# 旧路径；装配加 Chain/ChainFailed 分支（中间段失败 → 0 行，不回退
# 并集）。cmpResolveChain、cmpMemberType、cmpInferType、cmpLoadPackage、
# cmpCollectFile 一字未动。
#
#   [C1] `界面.应用.` → 应用成员 计数 名字。
#   [C2] `界面.取应用().` → 计数 名字。
#   [C3] `界面.应用.计数.` → 0 行（整数无成员）。
#   [C4] `界面.取应用().计数.` → 0 行。
#   [C5] `界面.不存在.计数.` → 0 行（中间段失败，不回退）。
#   [C6] 本地两段 `a.中.` → 值 名（旧路已能走，钉住）。
#   [C7] 本地三段 `a.中.值.` → 0 行（钉住）。
#   [C8] 本地 `a.中.不存在.` → 0 行（旧路出 8 行并集）。
#   [C9] 链中调用 `取点().x.` → 0 行（旧路丢 `.x` 出 x y）。
#   [C10] 规范名头 `demo.ui.应用.` → 计数 名字。
#   [C11] 三段包链 `界面.取应用().名字.` → 0 行。
#   [C12] 部分前缀 `界面.应用.计` → 只出 计数。
#   [C13] 类型位置 `变量 y: 界面.应用.` → 计数 名字（与 Type 分支同款）。
#   [C14] 组合：包方法返回闭包类型 `界面.取回调().` → 0 行。
#   [C15] 组合：泛型字段类型 `h.内容.`（指针<整数>）→ 0 行。
#   [C16] 模块链带调用 `文本.长度("x").` → 0 行。
#   [C17] 两段模块头 `标准库.文本.` → 6 行模块成员（最长前缀）。
#   [C18] 英文链：`Math.getApp().` → count、label（修补限制已修，
#         见 ~/workspace/cold-compile/chained-receiver-english/ §1–§2）。
#   [C19] 单段对照：`界面.` 冷热二进制输出逐字节一致。
#   [C20] 单段对照：`取点().` 冷热一致。
#   [C21] 英文单段：`Math.` → App、getApp（修补限制已修）。
#   [C22] 单段对照：`文本.` 冷热一致。
#   [C23] 英文链：`Math.App.` → count、label。
#   [C24] 英文链整数尾：`Math.getApp().count.` → 0 行。
#   [C25] 英文链中间段缺失：`Math.NonExistent.` → 0 行，不回退。
#   [C26] 英文类型位置单段：`let y: Math.` → App。
#   [C27] 英文类型位置链：`let y: Math.App.` → count、label（C13 同款）。
#   [C28]–[C34] 遗留 (1) 指针：`p.` / `p.count.` / `h.target.` / `h.target.count.` /
#         `let y: ptr<Math.App>.` / 中文 `p.`（指针<界面.应用>）/ `p[0].`。
#   [C35]–[C41] 遗留 (2) 索引：`arr[0].` / `arr[0].count.` / `b.items[0].` /
#         `b.items[0].count.` / `arr[1].label.` / 中文 `数组[0].` / `getPtr()[0].`。
#   [C42]–[C55] 遗留 (3) 别名：`h.p.` / `h.p.count.` / `h.q.`（Q=Pt）/ `x.`（x: Pt）/
#         `let y: Pt.` / `n.`（N=i32，对照 0 行）/ `m.`（MApp=Math.App）/ `h.app.` /
#         `x.`（x: Math.App）/ 本地 `h.p.` / 本地 `x.` / 本地 `h.q.` / 本地 `let y: Pt.` /
#         `let y: Math.Pt.`（包内别名作链段）。
#   [C56]–[C62] 遗留 (4) this：`this.` / `this.value.` / `this.app.` / 自由函数 `this.`
#         （对照，并集）/ 无字段类 `this.` / 中文 `本对象.` / 中文 `本对象.程序.`。
#   [C63]–[C71] 遗留 (5) 闭包字段调用段：`b.onTap().` / `b.onTap().count.` /
#         `b.onNum().`（返回 i32）/ `b.onTap.`（不调用）/ `b.onArg(1).` / 中文 `b.回调().` /
#         `f().`（局部闭包变量作调用头）/ `f().count.` / `fns[0]().`。
#   [C72]–[C73] 单段对照：`v.`（Vec32）与本地 `x.`（x: App）冷热逐字节一致（(B) 归一化
#         不改变已能走通的单段输出）。
#   [C74]–[C81] 遗留二轮 (1) callCallee 门：`f().`（f(): Math.App / ptr<Math.App> /
#         ptr<App>）/ 裸名对照 / i32 与未知返回对照（并集）/ `f().count.`（0 行）/
#         包函数调用头 `Math.getApp().`。
#   [C82]–[C88] 遗留二轮 (2) 字符串：`foo("a)b").` / `foo("a)b").`（裸返回）/
#         `foo("a(b").` / `arr["a]b"].` / 三个解析对照（先赋值再取成员）。
#   [C89]–[C94] 遗留三轮 (1) 块注释：`foo(/* ) */ "a").` / `foo(/* ( */ "a").` /
#         前导注释里的 `(`（正向切分）/ 无注释对照 / 跨行注释后干净行（对照）/
#         `type T = Math.`（同行别名成员位置，只出类型）。
#   [C95]–[C98] 遗留三轮 (2) 串内光标：`"a.`（成员点在串内）/ `foo("a.`（串内
#         参数）/ 串后成员访问（对照）/ `@import("demo.`（导入路径串内）。
#         见 ~/workspace/cold-compile/chained-receiver-leftovers-3/ §1–§2。
#   [C99]–[C102] 结构字段 name_zh（2026-11-29）：`v.数` → 数据/数量、
#         `v.数据` → 数据、`v.容量` → 容量；JSON 的 name_zh 同值。见
#         ~/workspace/cold-compile/struct-field-name-zh/ §1–§4。
#   [C103]–[C108] 中文类型名（2026-11-29）：`变量 v: 向量` + `v.` →
#         数据/数量/容量；裸 `向量.` 同为 3 行（非并集）；`字符串视图` /
#         `string_view` → 数据/长度；`映射` → 条目/数量/容量。见
#         ~/workspace/cold-compile/type-name-zh/ §1–§4。
#
# 遗留五项见 ~/workspace/cold-compile/chained-receiver-leftovers/PROGRESS.md §1–§4。
# 夹具说明：a1/a11/a13 的字段别名类型后端拒（A-060），夹具是 parse-only（能解析、
# 编不过），补全只要求解析；函数返回类型不能是数组（A-011），i7 用指针返回调用。
#
# Binaries (all strict -Wall -Wextra -Wpedantic -Werror, 0 warnings):
#   ASTER_BIN   binary under test (default $TMPD/aster-cr, rebuilt from
#               src/aster.cpp unless CR_NO_REBUILD=1)
#   COLD_BIN    cold-control binary (default $TMPD/aster-cr-base, rebuilt
#               from `git show HEAD:src/aster.cpp`; point CR_COLD_BIN at a
#               prebuilt baseline to skip the rebuild). The suite refuses
#               to run if it hashes identically to ASTER_BIN.
#
# Override points (env vars): ASTER_BIN, CR_COLD_BIN, CR_NO_REBUILD=1,
# ASTER_KEY_DIR (fixed to $HOME/workspace/projects/Aster below; the signing
# key must be identical across every twin build).
set -eu
. tests/lib/tmpdir.sh

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

export ASTER_KEY_DIR="$HOME/workspace/projects/Aster"
ASTER_BIN="${ASTER_BIN:-$TMPD/aster-cr}"
COLD_BIN="${CR_COLD_BIN:-$TMPD/aster-cr-base}"
W="$TMPD/cr-checks"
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
# cursor_for <src> <search> <replace-with-|> <out-stdin> — echoes LINE:COL
# for the `|` marker in the replaced text and writes the marker-free text
# (the editor's unsaved buffer) to <out-stdin>. Columns count Unicode
# code points.
cursor_for() {
    python3 - "$1" "$2" "$3" "$4" <<'PY'
import sys
src, old, new, out = sys.argv[1:5]
text = open(src).read()
assert old in text, "pattern not in %s: %r" % (src, old)
text = text.replace(old, new, 1)
lines = text.split("\n")
for i, ln in enumerate(lines):
    if "|" in ln:
        print("%d:%d" % (i + 1, ln.index("|") + 1))
        lines[i] = ln.replace("|", "", 1)
        break
else:
    raise SystemExit("no cursor marker in replacement")
open(out, "w").write("\n".join(lines))
PY
}

echo "setup: strict rebuilds + source guards"
if [ "${CR_NO_REBUILD:-0}" = 1 ]; then
    [ -x "$ASTER_BIN" ] || fail "CR_NO_REBUILD=1 but ASTER_BIN is not executable: $ASTER_BIN"
    printf '  %-44s %s\n' 'using prebuilt ASTER_BIN (CR_NO_REBUILD=1)' "$ASTER_BIN"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -o "$ASTER_BIN" src/aster.cpp
    printf '  %-44s %s\n' 'strict rebuild (test binary)' 'ok'
fi
if [ -n "${CR_COLD_BIN:-}" ]; then
    [ -x "$COLD_BIN" ] || fail "CR_COLD_BIN is not executable: $COLD_BIN"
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
for needle in 'cmpResolveChainWalk' 'ChainFailed' 'cmpParseChainSegments' 'cmpRepairEnglishMember'; do
    grep -qF -- "$needle" src/aster.cpp || fail "source guard missing: $needle"
done
ok 'source guards (chain walker + ChainFailed + chain parser + English repair)'

# A packed stdlib supplies the <package-dir> argument; the probe packages
# are flat (packages/*.ast), which is the layout complete resolves @导入
# through. Cursor columns count Unicode code points.
"$ASTER_BIN" pack --src-dir "$ROOT/stdlib" --out "$W/complete/pkg" > "$W/complete/pack.log" 2>&1 \
    || fail "complete pack failed (see $W/complete/pack.log)"
PKG="$W/complete/pkg"
ok 'packed stdlib for complete'

# run <tag> <bin> <format> <cursor> <file> [stdin-file]: complete with
# --stdin (stdin MUST be the file itself, or the marker-free editor text
# in <stdin-file>, which is byte-identical to the file), cold path
# (--socket-dir points at a nonexistent directory, so no daemon is
# involved). The <file> path itself is significant: the package index
# roots and the aster.proj walk start from it, so it must stay the
# case file, never a scratch copy.
run() {
    tag=$1; bin=$2; fmt=$3; cur=$4; file=$5; shift 5
    stdin_file=${1:-$file}
    rc=0
    "$bin" complete --format "$fmt" --cursor "$cur" --stdin \
        --socket-dir "$W/out/nodaemon-$tag" "$PKG" "$file" \
        < "$stdin_file" > "$W/out/$tag.out" 2> "$W/out/$tag.err" || rc=$?
    echo "$rc" > "$W/out/$tag.rc"
    [ "$rc" = 0 ] || fail "run $tag: complete rc=$rc (see $W/out/$tag.err)"
}
check_exact() { # <tag> <expected-file> <label>
    if cmp -s "$W/out/$1.out" "$2"; then ok "$3";
    else echo "FAIL exact: $3"; echo "--- got ($1) ---"; cat "$W/out/$1.out"; echo "--- want ---"; cat "$2"; fail "exact mismatch: $3"; fi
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
mkproj() { # <name>: case dir with aster.proj + src/ + packages/.
    mkdir -p "$W/cases/$1/src" "$W/cases/$1/packages"
    cat > "$W/cases/$1/aster.proj" <<EOF
name chained_probe_$1
[language]
default = "zh"
allowed = ["zh", "en"]
src/main.ast
EOF
}
exp_app_members() {
    cat > "$W/out/exp-app-members.txt" <<'EOF'
计数	field	计数: i32		member
名字	field	名字: string		member
EOF
}
exp_nei_members() {
    cat > "$W/out/exp-nei-members.txt" <<'EOF'
值	field	值: i32		member
名	field	名: string		member
EOF
}
exp_one_ji() {
    cat > "$W/out/exp-one-ji.txt" <<'EOF'
计数	field	计数: i32		member
EOF
}
exp_text_module() {
    cat > "$W/out/exp-text-module.txt" <<'EOF'
长度	function	length(value: string): i64	返回字符串的长度。	member
拼接	function	concat(left: string, right: string): string	把两个字符串拼接成一个新字符串。	member
相等	function	equals(left: string, right: string): bool	两字符串相等返回真，否则返回假。	member
更小	function	less(left: string, right: string): bool	左字符串按字节序小于右字符串返回真，否则返回假。	member
输出	function	print(s: string): i32	把串写到 stdout，返回写了多少字节。	member
输出错误	function	eprint(s: string): i32	把串写到 stderr，返回写了多少字节。	member
EOF
}
exp_five_rows() { # the pre-fix Unknown fallback: eighteen stdlib struct fields
    # (five pre-Stage-1 + thirteen JSON fields; Stage 1 grew the union).
    cat > "$W/out/exp-five-rows.txt" <<'EOF'
data	field	data: ptr<u8>		member
len	field	len: i64		member
count	field	count: i32		member
cap	field	cap: i32		member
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
ents	field	ents: ptr		member
EOF
}
exp_en_app_members() { # English App members (cr5 demo.math).
    cat > "$W/out/exp-en-app-members.txt" <<'EOF'
count	field	count: i32		member
label	field	label: string		member
EOF
}
exp_en_math_value() { # English Math. in value position (cr5 demo.math).
    cat > "$W/out/exp-en-math-value.txt" <<'EOF'
App	struct	struct App { count: i32, label: string }		package
getApp	function	getApp(): App		package
EOF
}
exp_en_math_type() { # English Math. in type position (cr5 demo.math).
    cat > "$W/out/exp-en-math-type.txt" <<'EOF'
App	struct	struct App { count: i32, label: string }		package
EOF
}
exp_en_math_type_num() { # English Math. in type position, mid-line alias (m4).
    cat > "$W/out/exp-en-math-type-num.txt" <<'EOF'
App	struct	struct App { count: i32, label: string }		package
Num	type	type Num = i32		package
EOF
}
exp_l3_23() { # leftover-3 isType rows: 8 stdlib structs + App + Num + 16 builtins.
    cat > "$W/out/exp-l3-23.txt" <<'EOF'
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
}
exp_counter_members() { # English class Counter members (cr6, `this.`).
    cat > "$W/out/exp-counter-members.txt" <<'EOF'
value	field	value: i32		member
app	field	app: Math.App		member
get	method	get(): i32		member
EOF
}
exp_get_only() { # English class with only a method (cr6, `this.`).
    cat > "$W/out/exp-get-only.txt" <<'EOF'
get	method	get(): i32		member
EOF
}
exp_counter_zh_members() { # Chinese class 计数器 members (cr7, `本对象.`).
    cat > "$W/out/exp-counter-zh-members.txt" <<'EOF'
值	field	值: i32		member
程序	field	程序: 界面.应用		member
取值	method	取值(): i32		member
EOF
}
exp_vec32_members() { # stdlib Vec32 members (C72 guard, `v.`).
    cat > "$W/out/exp-vec32-members.txt" <<'EOF'
data	field	data: ptr		member
count	field	count: i32		member
cap	field	cap: i32		member
EOF
}
exp_vec32_zh() { # struct-field name_zh (C99-C102): Chinese prefixes filter Vec32 fields.
    cat > "$W/out/exp-vec32-shu.txt" <<'EOF'
数据	field	data: ptr		member
数量	field	count: i32		member
EOF
    cat > "$W/out/exp-vec32-shuju.txt" <<'EOF'
数据	field	data: ptr		member
EOF
    cat > "$W/out/exp-vec32-rongliang.txt" <<'EOF'
容量	field	cap: i32		member
EOF
    cat > "$W/out/exp-vec32-shu-json.txt" <<'EOF'
[
  {"name": "data", "name_zh": "数据", "kind": "field", "signature": "data: ptr", "package": "", "doc": "", "doc_en": "", "source": "member"},
  {"name": "count", "name_zh": "数量", "kind": "field", "signature": "count: i32", "package": "", "doc": "", "doc_en": "", "source": "member"}
]
EOF
}
exp_type_name_zh() { # Chinese type names (C103-C108): alias spellings of manifest structs resolve to their members.
    cat > "$W/out/exp-type-xiangliang.txt" <<'EOF'
数据	field	data: ptr		member
数量	field	count: i32		member
容量	field	cap: i32		member
EOF
    cat > "$W/out/exp-type-stringview.txt" <<'EOF'
数据	field	data: ptr<u8>		member
长度	field	len: i64		member
EOF
    cat > "$W/out/exp-type-yingshe.txt" <<'EOF'
条目	field	ents: ptr		member
数量	field	count: i32		member
容量	field	cap: i32		member
EOF
}
exp_app_members
exp_nei_members
exp_one_ji
exp_text_module
exp_five_rows
exp_en_app_members
exp_en_math_value
exp_en_math_type
exp_en_math_type_num
exp_l3_23
exp_counter_members
exp_get_only
exp_counter_zh_members
exp_vec32_members
exp_vec32_zh
exp_type_name_zh

# ---------------------------------------------------------------------------
# Fixtures.
# ---------------------------------------------------------------------------
mkproj cr1
cat > "$W/cases/cr1/packages/ui.ast" <<'SRC'
包名 demo.ui
结构 应用
计数: 整数
名字: 字符串
结束 结构
变量 g_app: 应用 = 应用 { 41, "x" }
方法 取应用(): 应用
返回 g_app
结束 方法
方法 取回调(): 闭包(整数): 整数
返回 方法 [] (值: 整数): 整数
    返回 值 + 1
结束 方法
结束 方法
SRC
mkmain() { # <case> <file> <return-line>
    cat > "$W/cases/$1/src/$2" <<EOF
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
$3
结束 方法
EOF
}
mkmain cr1 main-b.ast '返回 界面.应用.'
mkmain cr1 main-c.ast '返回 界面.取应用().'
mkmain cr1 main-a.ast '返回 界面.应用.计数.'
mkmain cr1 main-d.ast '返回 界面.取应用().计数.'
mkmain cr1 main-e.ast '返回 界面.不存在.计数.'
mkmain cr1 main-f.ast '返回 界面.'
mkmain cr1 main-canon.ast '返回 demo.ui.应用.'
mkmain cr1 main-3seg.ast '返回 界面.取应用().名字.'
mkmain cr1 main-part.ast '返回 界面.应用.计'
mkmain cr1 main-closure.ast '返回 界面.取回调().'
cat > "$W/cases/cr1/src/main-type.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 y: 界面.应用.
返回 0
结束 方法
SRC
mkproj cr2
cat > "$W/cases/cr2/src/main.ast" <<'SRC'
结构 外
中: 内
结束 结构
结构 内
值: 整数
名: 字符串
结束 结构
结构 盒
内容: 指针<整数>
结束 结构
方法 启动方法(): 整数
变量 a: 外
变量 h: 盒
返回 a.中.
结束 方法
SRC
sed 's/返回 a.中./返回 a.中.值./' "$W/cases/cr2/src/main.ast" > "$W/cases/cr2/src/main-a.ast"
sed 's/返回 a.中./返回 a.中.不存在./' "$W/cases/cr2/src/main.ast" > "$W/cases/cr2/src/main-c.ast"
sed 's/返回 a.中./返回 h.内容./' "$W/cases/cr2/src/main.ast" > "$W/cases/cr2/src/main-gen.ast"
mkproj cr3
cat > "$W/cases/cr3/src/main.ast" <<'SRC'
结构 点
x: 整数
y: 整数
结束 结构
方法 取点(): 点
变量 p: 点
返回 p
结束 方法
方法 启动方法(): 整数
返回 取点().x.
结束 方法
SRC
sed 's/返回 取点().x./返回 取点()./' "$W/cases/cr3/src/main.ast" > "$W/cases/cr3/src/main-b.ast"
mkproj cr4
cat > "$W/cases/cr4/src/main.ast" <<'SRC'
方法 启动方法(): 整数
返回 文本.长度("x").
结束 方法
SRC
sed 's/返回 文本.长度("x")./返回 标准库.文本./' "$W/cases/cr4/src/main.ast" > "$W/cases/cr4/src/main-b.ast"
sed 's/返回 文本.长度("x")./返回 文本./' "$W/cases/cr4/src/main.ast" > "$W/cases/cr4/src/main-c.ast"
mkproj cr5
cat > "$W/cases/cr5/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
struct App { count: i32, label: string }
fn getApp(): App {
let a: App;
a.count = 41;
return a;
}
SRC
cat > "$W/cases/cr5/aster.proj" <<'SRC'
name chained_probe_en
[language]
default = "en"
allowed = ["zh", "en"]
src/main.ast
SRC
cat > "$W/cases/cr5/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 { return Math.getApp().; }
SRC
sed 's/return Math.getApp()./return Math./' "$W/cases/cr5/src/main.ast" > "$W/cases/cr5/src/main-b.ast"
sed 's/return Math.getApp()./return Math.App./' "$W/cases/cr5/src/main.ast" > "$W/cases/cr5/src/main-c.ast"
sed 's/return Math.getApp()./return Math.getApp().count./' "$W/cases/cr5/src/main.ast" > "$W/cases/cr5/src/main-d.ast"
sed 's/return Math.getApp()./return Math.NonExistent./' "$W/cases/cr5/src/main.ast" > "$W/cases/cr5/src/main-e.ast"
cat > "$W/cases/cr5/src/main-type.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let y: Math.
return 0;
}
SRC
cat > "$W/cases/cr5/src/main-type2.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let y: Math.App.
return 0;
}
SRC

# ---------------------------------------------------------------------------
# Fixtures for the leftover five (C28–C73).
# ---------------------------------------------------------------------------
mkproj cr6
cat > "$W/cases/cr6/packages/math.ast" <<'SRC'
// aster:language=en
package demo.math;
struct App { count: i32, label: string }
type Pt = App;
fn getApp(): App {
let a: App;
a.count = 41;
return a;
}
SRC
cat > "$W/cases/cr6/aster.proj" <<'SRC'
name chained_probe_leftover_en
[language]
default = "en"
allowed = ["zh", "en"]
src/main.ast
SRC
cat > "$W/cases/cr6/src/main-ptr.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Holder { target: ptr<Math.App> }
fn main(): i32 {
let a: Math.App = Math.getApp();
let p: ptr<Math.App> = &a;
let h: Holder;
return p.;
}
SRC
sed 's/return p\./return p.count./' "$W/cases/cr6/src/main-ptr.ast" > "$W/cases/cr6/src/main-ptr2.ast"
sed 's/return p\./return h.target./' "$W/cases/cr6/src/main-ptr.ast" > "$W/cases/cr6/src/main-ptr3.ast"
sed 's/return p\./return h.target.count./' "$W/cases/cr6/src/main-ptr.ast" > "$W/cases/cr6/src/main-ptr4.ast"
sed 's/return p\./return p[0]./' "$W/cases/cr6/src/main-ptr.ast" > "$W/cases/cr6/src/main-ptr5.ast"
cat > "$W/cases/cr6/src/main-ptrtype.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let y: ptr<Math.App>.
return 0;
}
SRC
cat > "$W/cases/cr6/src/main-idx.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Box { items: Math.App[2] }
fn getPtr(): ptr<Math.App> {
let a: Math.App = Math.getApp();
return &a;
}
fn main(): i32 {
let arr: Math.App[2] = [Math.getApp(), Math.getApp()];
let b: Box;
return arr[0].;
}
SRC
sed 's/return arr\[0\]\./return arr[0].count./' "$W/cases/cr6/src/main-idx.ast" > "$W/cases/cr6/src/main-idx2.ast"
sed 's/return arr\[0\]\./return b.items[0]./' "$W/cases/cr6/src/main-idx.ast" > "$W/cases/cr6/src/main-idx3.ast"
sed 's/return arr\[0\]\./return b.items[0].count./' "$W/cases/cr6/src/main-idx.ast" > "$W/cases/cr6/src/main-idx4.ast"
sed 's/return arr\[0\]\./return arr[1].label./' "$W/cases/cr6/src/main-idx.ast" > "$W/cases/cr6/src/main-idx5.ast"
sed 's/return arr\[0\]\./return getPtr()[0]./' "$W/cases/cr6/src/main-idx.ast" > "$W/cases/cr6/src/main-idx6.ast"
cat > "$W/cases/cr6/src/main-alias.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type Pt = Math.App;
type MApp = Math.App;
type N = i32;
struct Holder { p: Pt }
fn main(): i32 {
let x: Pt;
let m: MApp;
let n: N = 0;
let h: Holder;
return h.p.;
}
SRC
sed 's/return h\.p\./return h.p.count./' "$W/cases/cr6/src/main-alias.ast" > "$W/cases/cr6/src/main-alias2.ast"
sed 's/return h\.p\./return x./' "$W/cases/cr6/src/main-alias.ast" > "$W/cases/cr6/src/main-alias3.ast"
sed 's/return h\.p\./return m./' "$W/cases/cr6/src/main-alias.ast" > "$W/cases/cr6/src/main-alias4.ast"
sed 's/return h\.p\./return n./' "$W/cases/cr6/src/main-alias.ast" > "$W/cases/cr6/src/main-alias5.ast"
cat > "$W/cases/cr6/src/main-alias-chain.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type Pt = Math.App;
type Q = Pt;
struct Holder { q: Q }
fn main(): i32 {
let h: Holder;
return h.q.;
}
SRC
cat > "$W/cases/cr6/src/main-alias2f.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Holder { app: Math.App }
fn main(): i32 {
let x: Math.App;
let h: Holder;
return h.app.;
}
SRC
sed 's/return h\.app\./return x./' "$W/cases/cr6/src/main-alias2f.ast" > "$W/cases/cr6/src/main-alias2g.ast"
cat > "$W/cases/cr6/src/main-alias-type.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
type Pt = Math.App;
fn main(): i32 {
let y: Pt.
return 0;
}
SRC
cat > "$W/cases/cr6/src/main-alias-local.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
type Pt = App;
type Q = Pt;
struct Holder { p: Pt, q: Q }
fn main(): i32 {
let x: Pt;
let h: Holder;
return h.p.;
}
SRC
sed 's/return h\.p\./return x./' "$W/cases/cr6/src/main-alias-local.ast" > "$W/cases/cr6/src/main-alias-local2.ast"
sed 's/return h\.p\./return h.q./' "$W/cases/cr6/src/main-alias-local.ast" > "$W/cases/cr6/src/main-alias-local3.ast"
cat > "$W/cases/cr6/src/main-alias-local-type.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
type Pt = App;
fn main(): i32 {
let y: Pt.
return 0;
}
SRC
cat > "$W/cases/cr6/src/main-alias-pkg.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let y: Math.Pt.
return 0;
}
SRC
cat > "$W/cases/cr6/src/main-closure.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
struct Btn { onTap: fn(): Math.App, onNum: fn(): i32, onArg: fn(i32): Math.App }
fn main(): i32 {
let b: Btn;
return b.onTap().;
}
SRC
sed 's/return b\.onTap()\./return b.onTap().count./' "$W/cases/cr6/src/main-closure.ast" > "$W/cases/cr6/src/main-closure2.ast"
sed 's/return b\.onTap()\./return b.onNum()./' "$W/cases/cr6/src/main-closure.ast" > "$W/cases/cr6/src/main-closure3.ast"
sed 's/return b\.onTap()\./return b.onTap./' "$W/cases/cr6/src/main-closure.ast" > "$W/cases/cr6/src/main-closure4.ast"
sed 's/return b\.onTap()\./return b.onArg(1)./' "$W/cases/cr6/src/main-closure.ast" > "$W/cases/cr6/src/main-closure5.ast"
cat > "$W/cases/cr6/src/main-closure-var.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let f: fn(): Math.App = Math.getApp;
let fns: fn(): Math.App[2] = [Math.getApp, Math.getApp];
return f().;
}
SRC
sed 's/return f()\./return f().count./' "$W/cases/cr6/src/main-closure-var.ast" > "$W/cases/cr6/src/main-closure-var2.ast"
sed 's/return f()\./return fns[0]()./' "$W/cases/cr6/src/main-closure-var.ast" > "$W/cases/cr6/src/main-closure-var3.ast"
cat > "$W/cases/cr6/src/main-this.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
class Counter {
let value: i32 = 0;
let app: Math.App;
fn get(): i32 {
return this.;
}
}
fn main(): i32 {
let c: Counter = Counter();
return c.get();
}
SRC
sed 's/return this\./return this.value./' "$W/cases/cr6/src/main-this.ast" > "$W/cases/cr6/src/main-this2.ast"
sed 's/return this\./return this.app./' "$W/cases/cr6/src/main-this.ast" > "$W/cases/cr6/src/main-this3.ast"
cat > "$W/cases/cr6/src/main-this-empty.ast" <<'SRC'
// aster:language=en
class Empty {
fn get(): i32 {
return this.;
}
}
fn main(): i32 {
let e: Empty = Empty();
return e.get();
}
SRC
cat > "$W/cases/cr6/src/main-this-free.ast" <<'SRC'
// aster:language=en
fn main(): i32 {
return this.;
}
SRC
cat > "$W/cases/cr6/src/main-vec32.ast" <<'SRC'
// aster:language=en
fn main(): i32 {
let v: Vec32;
return v.;
}
SRC
cat > "$W/cases/cr6/src/main-vec32-zh-shu.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: Vec32
返回 v.数
结束 方法
SRC
cat > "$W/cases/cr6/src/main-vec32-zh-shuju.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: Vec32
返回 v.数据
结束 方法
SRC
cat > "$W/cases/cr6/src/main-vec32-zh-rongliang.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: Vec32
返回 v.容量
结束 方法
SRC
cat > "$W/cases/cr6/src/main-type-zh-xiangliang.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 向量
返回 v.
结束 方法
SRC
cat > "$W/cases/cr6/src/main-type-zh-xiangliang-bare.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
返回 向量.
结束 方法
SRC
cat > "$W/cases/cr6/src/main-type-zh-stringview.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 s: 字符串视图
返回 s.
结束 方法
SRC
cat > "$W/cases/cr6/src/main-type-zh-stringview-en.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 s: string_view
返回 s.
结束 方法
SRC
cat > "$W/cases/cr6/src/main-type-zh-yingshe.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 m: 映射
返回 m.
结束 方法
SRC
cat > "$W/cases/cr6/src/main-type-zh-xiangliang-shu.ast" <<'SRC'
// aster:language=zh
方法 启动方法(): 整数
变量 v: 向量
返回 v.数
结束 方法
SRC
cat > "$W/cases/cr6/src/main-local-app.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn main(): i32 {
let x: App;
return x.;
}
SRC
# Fixtures for leftovers-2 (1): callCallee gate (C74–C81).
cat > "$W/cases/cr6/src/main-callret.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn f(): Math.App {
let r: Math.App = Math.getApp();
return r;
}
fn main(): i32 {
return f().
}
SRC
cat > "$W/cases/cr6/src/main-callret-ptr.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn f(): ptr<Math.App> {
let r: Math.App = Math.getApp();
return &r;
}
fn main(): i32 {
return f().
}
SRC
cat > "$W/cases/cr6/src/main-callret-localptr.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn f(): ptr<App> {
let a: App;
return &a;
}
fn main(): i32 {
return f().
}
SRC
cat > "$W/cases/cr6/src/main-callret-bare.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn f(): App {
let a: App;
return a;
}
fn main(): i32 {
return f().
}
SRC
cat > "$W/cases/cr6/src/main-callret-i32.ast" <<'SRC'
// aster:language=en
fn f(): i32 { return 0; }
fn main(): i32 {
return f().
}
SRC
cat > "$W/cases/cr6/src/main-callret-unknown.ast" <<'SRC'
// aster:language=en
fn f(): Nope {
let x: i32 = 0;
return x;
}
fn main(): i32 {
return f().
}
SRC
sed 's/return f()\./return f().count./' "$W/cases/cr6/src/main-callret.ast" > "$W/cases/cr6/src/main-callret-then-i32.ast"
cat > "$W/cases/cr6/src/main-callret-pkg.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
return Math.getApp().
}
SRC
# Fixtures for leftovers-2 (2): strings in chain scans (C82–C88).
cat > "$W/cases/cr6/src/main-strcall.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
return foo("a)b").
}
SRC
cat > "$W/cases/cr6/src/main-strcall-bare.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn foo(s: string): App {
let a: App;
return a;
}
fn main(): i32 {
return foo("a)b").
}
SRC
cat > "$W/cases/cr6/src/main-strcall-open.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn foo(s: string): App {
let a: App;
return a;
}
fn main(): i32 {
return foo("a(b").
}
SRC
cat > "$W/cases/cr6/src/main-stridx.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let arr: Math.App[2] = [Math.getApp(), Math.getApp()];
return arr["a]b"].
}
SRC
cat > "$W/cases/cr6/src/main-strcall-qc.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
let q = foo("a)b");
return q.
}
SRC
cat > "$W/cases/cr6/src/main-strcall-oc.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn foo(s: string): App {
let a: App;
return a;
}
fn main(): i32 {
let q = foo("a(b");
return q.
}
SRC
cat > "$W/cases/cr6/src/main-stridx-qc.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
let arr: Math.App[2] = [Math.getApp(), Math.getApp()];
let q = arr["a]b"];
return q.
}
SRC
# Fixtures for leftover-3 (C89–C98): block comments in chain scans and a
# cursor inside a string. Own project (l3) with the probe's demo.math
# (Num + App + addOne + getApp); main.ast is a valid minimal file so the
# project sources always parse. Fixture texts are verbatim from
# ~/workspace/cold-compile/chained-receiver-leftovers-3/probes/probe.sh.
mkproj l3
cat > "$W/cases/l3/aster.proj" <<'SRC'
name leftover3_cr_l3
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
cat > "$W/cases/l3/src/main.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-b1b.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
return foo(/* ) */ "a").
}
SRC
cat > "$W/cases/l3/src/main-b1c.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
return foo(/* ( */ "a").
}
SRC
cat > "$W/cases/l3/src/main-b1g.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
return foo("a").
}
SRC
cat > "$W/cases/l3/src/main-b1h.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
/* (
*/
let y:
return 0;
}
SRC
cat > "$W/cases/l3/src/main-b1i.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
/* (
x( */ return foo("a").
}
SRC
cat > "$W/cases/l3/src/main-m4.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn h(): i32 { return 0; } type T = Math.
fn main(): i32 {
return 0;
}
SRC
cat > "$W/cases/l3/src/main-q1.ast" <<'SRC'
// aster:language=en
fn main(): i32 { let s: string = "a."; return 0; }
SRC
cat > "$W/cases/l3/src/main-q3.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn foo(s: string): Math.App {
return Math.getApp();
}
fn main(): i32 {
return foo("a.");
}
SRC
cat > "$W/cases/l3/src/main-q8.ast" <<'SRC'
// aster:language=en
@import("demo.math").alias("Math")
fn main(): i32 {
return foo("a");
}
fn foo(s: string): Math.App {
return Math.getApp();
}
SRC
cat > "$W/cases/l3/src/main-q9.ast" <<'SRC'
// aster:language=en
struct App { count: i32, label: string }
fn main(): i32 {
let x: App;
return "a" + x.
}
SRC
mkproj cr7
cat > "$W/cases/cr7/packages/ui.ast" <<'SRC'
包名 demo.ui
结构 应用
计数: 整数
名字: 字符串
结束 结构
变量 g_app: 应用 = 应用 { 41, "x" }
方法 取应用(): 应用
返回 g_app
结束 方法
SRC
cat > "$W/cases/cr7/src/main-ptr.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 a: 界面.应用 = 界面.取应用()
变量 p: 指针<界面.应用> = &a
返回 p.
结束 方法
SRC
cat > "$W/cases/cr7/src/main-idx.ast" <<'SRC'
@导入("demo.ui").别名("界面")
方法 启动方法(): 整数
变量 数组: 界面.应用[2] = [界面.取应用(), 界面.取应用()]
返回 数组[0].
结束 方法
SRC
cat > "$W/cases/cr7/src/main-this.ast" <<'SRC'
@导入("demo.ui").别名("界面")
类 计数器
变量 值: 整数 = 0
变量 程序: 界面.应用
方法 取值(): 整数
返回 本对象.
结束 方法
结束 类
方法 启动方法(): 整数
变量 c: 计数器 = 计数器()
返回 c.取值()
结束 方法
SRC
sed 's/返回 本对象\./返回 本对象.程序./' "$W/cases/cr7/src/main-this.ast" > "$W/cases/cr7/src/main-this2.ast"
cat > "$W/cases/cr7/src/main-closure.ast" <<'SRC'
@导入("demo.ui").别名("界面")
结构 按钮
回调: 闭包(): 界面.应用
结束 结构
方法 启动方法(): 整数
变量 b: 按钮
返回 b.回调().
结束 方法
SRC

# complete_at <tag> <bin> <srcfile> <needle> <replacement-with-|>:
# cursor_for + run, text format. The stdin text is the marker-free
# editor buffer (byte-identical to the case file on disk).
complete_at() {
    tag=$1; bin=$2; src=$3; needle=$4; repl=$5
    CUR=$(cursor_for "$src" "$needle" "$repl" "$W/out/$tag.stdin")
    run "$tag" "$bin" text "$CUR" "$src" "$W/out/$tag.stdin"
}

# ---------------------------------------------------------------------------
# [C1]–[C5] package chains.
# ---------------------------------------------------------------------------
echo '[C1] package struct members via a chain'
complete_at c1 "$ASTER_BIN" "$W/cases/cr1/src/main-b.ast" '返回 界面.应用.' '返回 界面.应用.|'
check_exact c1 "$W/out/exp-app-members.txt" 'C1 界面.应用. gives 计数 名字'
echo '[C2] package call result via a chain'
complete_at c2 "$ASTER_BIN" "$W/cases/cr1/src/main-c.ast" '返回 界面.取应用().' '返回 界面.取应用().|'
check_exact c2 "$W/out/exp-app-members.txt" 'C2 界面.取应用(). gives 计数 名字'
echo '[C3] integer field at the end of a chain'
complete_at c3 "$ASTER_BIN" "$W/cases/cr1/src/main-a.ast" '返回 界面.应用.计数.' '返回 界面.应用.计数.|'
check_empty c3 'C3 界面.应用.计数. gives 0 rows'
echo '[C4] call then field'
complete_at c4 "$ASTER_BIN" "$W/cases/cr1/src/main-d.ast" '返回 界面.取应用().计数.' '返回 界面.取应用().计数.|'
check_empty c4 'C4 界面.取应用().计数. gives 0 rows'
echo '[C5] missing middle segment'
complete_at c5 "$ASTER_BIN" "$W/cases/cr1/src/main-e.ast" '返回 界面.不存在.计数.' '返回 界面.不存在.计数.|'
check_empty c5 'C5 界面.不存在.计数. gives 0 rows, no fallback'

# ---------------------------------------------------------------------------
# [C6]–[C9] local chains.
# ---------------------------------------------------------------------------
echo '[C6] local two-segment chain'
complete_at c6 "$ASTER_BIN" "$W/cases/cr2/src/main.ast" '返回 a.中.' '返回 a.中.|'
check_exact c6 "$W/out/exp-nei-members.txt" 'C6 a.中. gives 值 名'
echo '[C7] local three-segment chain ending in an integer'
complete_at c7 "$ASTER_BIN" "$W/cases/cr2/src/main-a.ast" '返回 a.中.值.' '返回 a.中.值.|'
check_empty c7 'C7 a.中.值. gives 0 rows'
echo '[C8] local missing middle segment'
complete_at c8 "$ASTER_BIN" "$W/cases/cr2/src/main-c.ast" '返回 a.中.不存在.' '返回 a.中.不存在.|'
check_empty c8 'C8 a.中.不存在. gives 0 rows, no fallback'
echo '[C9] call in the middle of a chain'
complete_at c9 "$ASTER_BIN" "$W/cases/cr3/src/main.ast" '返回 取点().x.' '返回 取点().x.|'
check_empty c9 'C9 取点().x. gives 0 rows'

# ---------------------------------------------------------------------------
# [C10]–[C13] canonical head, three segments, prefix, type position.
# ---------------------------------------------------------------------------
echo '[C10] canonical-name head'
complete_at c10 "$ASTER_BIN" "$W/cases/cr1/src/main-canon.ast" '返回 demo.ui.应用.' '返回 demo.ui.应用.|'
check_exact c10 "$W/out/exp-app-members.txt" 'C10 demo.ui.应用. gives 计数 名字'
echo '[C11] three-segment package chain'
complete_at c11 "$ASTER_BIN" "$W/cases/cr1/src/main-3seg.ast" '返回 界面.取应用().名字.' '返回 界面.取应用().名字.|'
check_empty c11 'C11 界面.取应用().名字. gives 0 rows'
echo '[C12] partial prefix after a chain'
complete_at c12 "$ASTER_BIN" "$W/cases/cr1/src/main-part.ast" '返回 界面.应用.计' '返回 界面.应用.计|'
check_exact c12 "$W/out/exp-one-ji.txt" 'C12 界面.应用.计 gives only 计数'
echo '[C13] type position after a chain'
complete_at c13 "$ASTER_BIN" "$W/cases/cr1/src/main-type.ast" '变量 y: 界面.应用.' '变量 y: 界面.应用.|'
check_exact c13 "$W/out/exp-app-members.txt" 'C13 变量 y: 界面.应用. gives 计数 名字'

# ---------------------------------------------------------------------------
# [C14]–[C17] combinations and module chains.
# ---------------------------------------------------------------------------
echo '[C14] package method returning a closure type'
complete_at c14 "$ASTER_BIN" "$W/cases/cr1/src/main-closure.ast" '返回 界面.取回调().' '返回 界面.取回调().|'
check_empty c14 'C14 界面.取回调(). gives 0 rows'
echo '[C15] generic field type'
complete_at c15 "$ASTER_BIN" "$W/cases/cr2/src/main-gen.ast" '返回 h.内容.' '返回 h.内容.|'
check_empty c15 'C15 h.内容. (指针<整数>) gives 0 rows'
echo '[C16] module chain with a call'
complete_at c16 "$ASTER_BIN" "$W/cases/cr4/src/main.ast" '返回 文本.长度("x").' '返回 文本.长度("x").|'
check_empty c16 'C16 文本.长度("x"). gives 0 rows'
echo '[C17] two-segment module head'
complete_at c17 "$ASTER_BIN" "$W/cases/cr4/src/main-b.ast" '返回 标准库.文本.' '返回 标准库.文本.|'
check_exact c17 "$W/out/exp-text-module.txt" 'C17 标准库.文本. gives the 6 module members'

# ---------------------------------------------------------------------------
# [C18] English chain completes for real (repair fixed 2026-11-29).
# ---------------------------------------------------------------------------
echo '[C18] English chain completes for real'
complete_at c18 "$ASTER_BIN" "$W/cases/cr5/src/main.ast" 'return Math.getApp().' 'return Math.getApp().|'
check_exact c18 "$W/out/exp-en-app-members.txt" 'C18 Math.getApp(). gives count label'

# ---------------------------------------------------------------------------
# [C19]–[C22] single-segment receivers are byte-identical cold vs fix.
# ---------------------------------------------------------------------------
echo '[C19] single-segment package receiver, cold vs fix'
complete_at c19a "$ASTER_BIN" "$W/cases/cr1/src/main-f.ast" '返回 界面.' '返回 界面.|'
complete_at c19b "$COLD_BIN" "$W/cases/cr1/src/main-f.ast" '返回 界面.' '返回 界面.|'
check_identical c19a c19b 'C19 界面. is byte-identical cold vs fix'
echo '[C20] single-segment call receiver, cold vs fix'
complete_at c20a "$ASTER_BIN" "$W/cases/cr3/src/main-b.ast" '返回 取点().' '返回 取点().|'
complete_at c20b "$COLD_BIN" "$W/cases/cr3/src/main-b.ast" '返回 取点().' '返回 取点().|'
check_identical c20a c20b 'C20 取点(). is byte-identical cold vs fix'
echo '[C21] single-segment English receiver completes for real'
complete_at c21a "$ASTER_BIN" "$W/cases/cr5/src/main-b.ast" 'return Math.' 'return Math.|'
check_exact c21a "$W/out/exp-en-math-value.txt" 'C21 Math. gives App getApp'
echo '[C22] single-segment module receiver, cold vs fix'
complete_at c22a "$ASTER_BIN" "$W/cases/cr4/src/main-c.ast" '返回 文本.' '返回 文本.|'
complete_at c22b "$COLD_BIN" "$W/cases/cr4/src/main-c.ast" '返回 文本.' '返回 文本.|'
check_identical c22a c22b 'C22 文本. is byte-identical cold vs fix'

# ---------------------------------------------------------------------------
# [C23]–[C27] English chains (repair fixed 2026-11-29).
# ---------------------------------------------------------------------------
echo '[C23] English package struct members via a chain'
complete_at c23 "$ASTER_BIN" "$W/cases/cr5/src/main-c.ast" 'return Math.App.' 'return Math.App.|'
check_exact c23 "$W/out/exp-en-app-members.txt" 'C23 Math.App. gives count label'
echo '[C24] English chain ending in an integer'
complete_at c24 "$ASTER_BIN" "$W/cases/cr5/src/main-d.ast" 'return Math.getApp().count.' 'return Math.getApp().count.|'
check_empty c24 'C24 Math.getApp().count. gives 0 rows'
echo '[C25] English missing middle segment'
complete_at c25 "$ASTER_BIN" "$W/cases/cr5/src/main-e.ast" 'return Math.NonExistent.' 'return Math.NonExistent.|'
check_empty c25 'C25 Math.NonExistent. gives 0 rows, no fallback'
echo '[C26] English type position, single segment'
complete_at c26 "$ASTER_BIN" "$W/cases/cr5/src/main-type.ast" 'let y: Math.' 'let y: Math.|'
check_exact c26 "$W/out/exp-en-math-type.txt" 'C26 let y: Math. gives App'
echo '[C27] English type position after a chain'
complete_at c27 "$ASTER_BIN" "$W/cases/cr5/src/main-type2.ast" 'let y: Math.App.' 'let y: Math.App.|'
check_exact c27 "$W/out/exp-en-app-members.txt" 'C27 let y: Math.App. gives count label'

# ---------------------------------------------------------------------------
# [C28]–[C34] leftover (1): pointer receivers.
# ---------------------------------------------------------------------------
echo '[C28] pointer variable receiver'
complete_at c28 "$ASTER_BIN" "$W/cases/cr6/src/main-ptr.ast" 'return p.' 'return p.|'
check_exact c28 "$W/out/exp-en-app-members.txt" 'C28 p. (ptr<Math.App>) gives count label'
echo '[C29] pointer variable then integer field'
complete_at c29 "$ASTER_BIN" "$W/cases/cr6/src/main-ptr2.ast" 'return p.count.' 'return p.count.|'
check_empty c29 'C29 p.count. gives 0 rows'
echo '[C30] pointer field receiver'
complete_at c30 "$ASTER_BIN" "$W/cases/cr6/src/main-ptr3.ast" 'return h.target.' 'return h.target.|'
check_exact c30 "$W/out/exp-en-app-members.txt" 'C30 h.target. gives count label'
echo '[C31] pointer field then integer field'
complete_at c31 "$ASTER_BIN" "$W/cases/cr6/src/main-ptr4.ast" 'return h.target.count.' 'return h.target.count.|'
check_empty c31 'C31 h.target.count. gives 0 rows'
echo '[C32] pointer-type spelling in a type position'
complete_at c32 "$ASTER_BIN" "$W/cases/cr6/src/main-ptrtype.ast" 'let y: ptr<Math.App>.' 'let y: ptr<Math.App>.|'
check_exact c32 "$W/out/exp-en-app-members.txt" 'C32 let y: ptr<Math.App>. gives count label'
echo '[C33] pointer receiver, Chinese'
complete_at c33 "$ASTER_BIN" "$W/cases/cr7/src/main-ptr.ast" '返回 p.' '返回 p.|'
check_exact c33 "$W/out/exp-app-members.txt" 'C33 p. (指针<界面.应用>) gives 计数 名字'
echo '[C34] index on a pointer'
complete_at c34 "$ASTER_BIN" "$W/cases/cr6/src/main-ptr5.ast" 'return p[0].' 'return p[0].|'
check_exact c34 "$W/out/exp-en-app-members.txt" 'C34 p[0]. gives count label'

# ---------------------------------------------------------------------------
# [C35]–[C41] leftover (2): index receivers.
# ---------------------------------------------------------------------------
echo '[C35] index on an array variable'
complete_at c35 "$ASTER_BIN" "$W/cases/cr6/src/main-idx.ast" 'return arr[0].' 'return arr[0].|'
check_exact c35 "$W/out/exp-en-app-members.txt" 'C35 arr[0]. gives count label'
echo '[C36] index then integer field'
complete_at c36 "$ASTER_BIN" "$W/cases/cr6/src/main-idx2.ast" 'return arr[0].count.' 'return arr[0].count.|'
check_empty c36 'C36 arr[0].count. gives 0 rows'
echo '[C37] index on an array field'
complete_at c37 "$ASTER_BIN" "$W/cases/cr6/src/main-idx3.ast" 'return b.items[0].' 'return b.items[0].|'
check_exact c37 "$W/out/exp-en-app-members.txt" 'C37 b.items[0]. gives count label'
echo '[C38] index on an array field then integer field'
complete_at c38 "$ASTER_BIN" "$W/cases/cr6/src/main-idx4.ast" 'return b.items[0].count.' 'return b.items[0].count.|'
check_empty c38 'C38 b.items[0].count. gives 0 rows'
echo '[C39] index then string field'
complete_at c39 "$ASTER_BIN" "$W/cases/cr6/src/main-idx5.ast" 'return arr[1].label.' 'return arr[1].label.|'
check_empty c39 'C39 arr[1].label. gives 0 rows'
echo '[C40] index receiver, Chinese'
complete_at c40 "$ASTER_BIN" "$W/cases/cr7/src/main-idx.ast" '返回 数组[0].' '返回 数组[0].|'
check_exact c40 "$W/out/exp-app-members.txt" 'C40 数组[0]. gives 计数 名字'
echo '[C41] index on a call result'
complete_at c41 "$ASTER_BIN" "$W/cases/cr6/src/main-idx6.ast" 'return getPtr()[0].' 'return getPtr()[0].|'
check_exact c41 "$W/out/exp-en-app-members.txt" 'C41 getPtr()[0]. gives count label'

# ---------------------------------------------------------------------------
# [C42]–[C55] leftover (3): aliases.
# ---------------------------------------------------------------------------
echo '[C42] alias field receiver'
complete_at c42 "$ASTER_BIN" "$W/cases/cr6/src/main-alias.ast" 'return h.p.' 'return h.p.|'
check_exact c42 "$W/out/exp-en-app-members.txt" 'C42 h.p. (p: Pt = Math.App) gives count label'
echo '[C43] alias field then integer field'
complete_at c43 "$ASTER_BIN" "$W/cases/cr6/src/main-alias2.ast" 'return h.p.count.' 'return h.p.count.|'
check_empty c43 'C43 h.p.count. gives 0 rows'
echo '[C44] alias chain'
complete_at c44 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-chain.ast" 'return h.q.' 'return h.q.|'
check_exact c44 "$W/out/exp-en-app-members.txt" 'C44 h.q. (Q = Pt = Math.App) gives count label'
echo '[C45] alias local variable'
complete_at c45 "$ASTER_BIN" "$W/cases/cr6/src/main-alias3.ast" 'return x.' 'return x.|'
check_exact c45 "$W/out/exp-en-app-members.txt" 'C45 x. (x: Pt) gives count label'
echo '[C46] alias in a type position'
complete_at c46 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-type.ast" 'let y: Pt.' 'let y: Pt.|'
check_exact c46 "$W/out/exp-en-app-members.txt" 'C46 let y: Pt. gives count label'
echo '[C47] alias to a builtin, control'
complete_at c47 "$ASTER_BIN" "$W/cases/cr6/src/main-alias5.ast" 'return n.' 'return n.|'
check_empty c47 'C47 n. (N = i32) gives 0 rows'
echo '[C48] alias to a qualified type'
complete_at c48 "$ASTER_BIN" "$W/cases/cr6/src/main-alias4.ast" 'return m.' 'return m.|'
check_exact c48 "$W/out/exp-en-app-members.txt" 'C48 m. (MApp = Math.App) gives count label'
echo '[C49] qualified type field'
complete_at c49 "$ASTER_BIN" "$W/cases/cr6/src/main-alias2f.ast" 'return h.app.' 'return h.app.|'
check_exact c49 "$W/out/exp-en-app-members.txt" 'C49 h.app. (app: Math.App) gives count label'
echo '[C50] qualified type local variable'
complete_at c50 "$ASTER_BIN" "$W/cases/cr6/src/main-alias2g.ast" 'return x.' 'return x.|'
check_exact c50 "$W/out/exp-en-app-members.txt" 'C50 x. (x: Math.App) gives count label'
echo '[C51] alias field, local struct'
complete_at c51 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-local.ast" 'return h.p.' 'return h.p.|'
check_exact c51 "$W/out/exp-en-app-members.txt" 'C51 h.p. (p: Pt = App, local) gives count label'
echo '[C52] alias local variable, local struct'
complete_at c52 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-local2.ast" 'return x.' 'return x.|'
check_exact c52 "$W/out/exp-en-app-members.txt" 'C52 x. (x: Pt, local) gives count label'
echo '[C53] alias in a type position, local struct'
complete_at c53 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-local-type.ast" 'let y: Pt.' 'let y: Pt.|'
check_exact c53 "$W/out/exp-en-app-members.txt" 'C53 let y: Pt. (local) gives count label'
echo '[C54] package alias as a chain segment'
complete_at c54 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-pkg.ast" 'let y: Math.Pt.' 'let y: Math.Pt.|'
check_exact c54 "$W/out/exp-en-app-members.txt" 'C54 let y: Math.Pt. gives count label'
echo '[C55] alias chain, qualified'
complete_at c55 "$ASTER_BIN" "$W/cases/cr6/src/main-alias-local3.ast" 'return h.q.' 'return h.q.|'
check_exact c55 "$W/out/exp-en-app-members.txt" 'C55 h.q. (Q = Pt, local) gives count label'

# ---------------------------------------------------------------------------
# [C56]–[C62] leftover (4): this / 本对象.
# ---------------------------------------------------------------------------
echo '[C56] this in a method'
complete_at c56 "$ASTER_BIN" "$W/cases/cr6/src/main-this.ast" 'return this.' 'return this.|'
check_exact c56 "$W/out/exp-counter-members.txt" 'C56 this. gives value app get'
echo '[C57] this then integer field'
complete_at c57 "$ASTER_BIN" "$W/cases/cr6/src/main-this2.ast" 'return this.value.' 'return this.value.|'
check_empty c57 'C57 this.value. gives 0 rows'
echo '[C58] this then struct field'
complete_at c58 "$ASTER_BIN" "$W/cases/cr6/src/main-this3.ast" 'return this.app.' 'return this.app.|'
check_exact c58 "$W/out/exp-en-app-members.txt" 'C58 this.app. gives count label'
echo '[C59] this in a free function, control'
complete_at c59 "$ASTER_BIN" "$W/cases/cr6/src/main-this-free.ast" 'return this.' 'return this.|'
check_exact c59 "$W/out/exp-five-rows.txt" 'C59 this. in a free function stays the union'
echo '[C60] this in a class with only a method'
complete_at c60 "$ASTER_BIN" "$W/cases/cr6/src/main-this-empty.ast" 'return this.' 'return this.|'
check_exact c60 "$W/out/exp-get-only.txt" 'C60 this. gives get'
echo '[C61] 本对象 in a method, Chinese'
complete_at c61 "$ASTER_BIN" "$W/cases/cr7/src/main-this.ast" '返回 本对象.' '返回 本对象.|'
check_exact c61 "$W/out/exp-counter-zh-members.txt" 'C61 本对象. gives 值 程序 取值'
echo '[C62] 本对象 then struct field, Chinese'
complete_at c62 "$ASTER_BIN" "$W/cases/cr7/src/main-this2.ast" '返回 本对象.程序.' '返回 本对象.程序.|'
check_exact c62 "$W/out/exp-app-members.txt" 'C62 本对象.程序. gives 计数 名字'

# ---------------------------------------------------------------------------
# [C63]–[C71] leftover (5): call segments on closure fields.
# ---------------------------------------------------------------------------
echo '[C63] call on a closure field'
complete_at c63 "$ASTER_BIN" "$W/cases/cr6/src/main-closure.ast" 'return b.onTap().' 'return b.onTap().|'
check_exact c63 "$W/out/exp-en-app-members.txt" 'C63 b.onTap(). gives count label'
echo '[C64] closure call then integer field'
complete_at c64 "$ASTER_BIN" "$W/cases/cr6/src/main-closure2.ast" 'return b.onTap().count.' 'return b.onTap().count.|'
check_empty c64 'C64 b.onTap().count. gives 0 rows'
echo '[C65] closure field returning an integer'
complete_at c65 "$ASTER_BIN" "$W/cases/cr6/src/main-closure3.ast" 'return b.onNum().' 'return b.onNum().|'
check_empty c65 'C65 b.onNum(). gives 0 rows'
echo '[C66] closure field without a call'
complete_at c66 "$ASTER_BIN" "$W/cases/cr6/src/main-closure4.ast" 'return b.onTap.' 'return b.onTap.|'
check_empty c66 'C66 b.onTap. gives 0 rows'
echo '[C67] closure call with an argument'
complete_at c67 "$ASTER_BIN" "$W/cases/cr6/src/main-closure5.ast" 'return b.onArg(1).' 'return b.onArg(1).|'
check_exact c67 "$W/out/exp-en-app-members.txt" 'C67 b.onArg(1). gives count label'
echo '[C68] closure call, Chinese'
complete_at c68 "$ASTER_BIN" "$W/cases/cr7/src/main-closure.ast" '返回 b.回调().' '返回 b.回调().|'
check_exact c68 "$W/out/exp-app-members.txt" 'C68 b.回调(). gives 计数 名字'
echo '[C69] local closure variable as call head'
complete_at c69 "$ASTER_BIN" "$W/cases/cr6/src/main-closure-var.ast" 'return f().' 'return f().|'
check_exact c69 "$W/out/exp-en-app-members.txt" 'C69 f(). gives count label'
echo '[C70] local closure variable call then integer field'
complete_at c70 "$ASTER_BIN" "$W/cases/cr6/src/main-closure-var2.ast" 'return f().count.' 'return f().count.|'
check_empty c70 'C70 f().count. gives 0 rows'
echo '[C71] index then call on an array of closures'
complete_at c71 "$ASTER_BIN" "$W/cases/cr6/src/main-closure-var3.ast" 'return fns[0]().' 'return fns[0]().|'
check_exact c71 "$W/out/exp-en-app-members.txt" 'C71 fns[0](). gives count label'

# ---------------------------------------------------------------------------
# [C72]–[C73] single-segment guards: (B) must not change what already worked.
# ---------------------------------------------------------------------------
echo '[C72] single-segment stdlib struct, cold vs fix'
complete_at c72a "$ASTER_BIN" "$W/cases/cr6/src/main-vec32.ast" 'return v.' 'return v.|'
complete_at c72b "$COLD_BIN" "$W/cases/cr6/src/main-vec32.ast" 'return v.' 'return v.|'
check_identical c72a c72b 'C72 v. (Vec32) is byte-identical cold vs fix'
echo '[C73] single-segment local struct, cold vs fix'
complete_at c73a "$ASTER_BIN" "$W/cases/cr6/src/main-local-app.ast" 'return x.' 'return x.|'
complete_at c73b "$COLD_BIN" "$W/cases/cr6/src/main-local-app.ast" 'return x.' 'return x.|'
check_identical c73a c73b 'C73 x. (x: App) is byte-identical cold vs fix'

# ---------------------------------------------------------------------------
# [C74]–[C81] leftovers-2 (1): callCallee gate for qualified/pointer returns.
# ---------------------------------------------------------------------------
echo '[C74] call on a function returning a qualified type'
complete_at c74 "$ASTER_BIN" "$W/cases/cr6/src/main-callret.ast" 'return f().' 'return f().|'
check_exact c74 "$W/out/exp-en-app-members.txt" 'C74 f(). (f(): Math.App) gives count label'
echo '[C75] call on a function returning a pointer to a qualified type'
complete_at c75 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-ptr.ast" 'return f().' 'return f().|'
check_exact c75 "$W/out/exp-en-app-members.txt" 'C75 f(). (f(): ptr<Math.App>) gives count label'
echo '[C76] call on a function returning a pointer to a local type'
complete_at c76 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-localptr.ast" 'return f().' 'return f().|'
check_exact c76 "$W/out/exp-en-app-members.txt" 'C76 f(). (f(): ptr<App>) gives count label'
echo '[C77] call on a function returning a bare local type, control'
complete_at c77 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-bare.ast" 'return f().' 'return f().|'
check_exact c77 "$W/out/exp-en-app-members.txt" 'C77 f(). (f(): App) gives count label'
echo '[C78] call on a function returning i32, control'
complete_at c78 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-i32.ast" 'return f().' 'return f().|'
check_exact c78 "$W/out/exp-five-rows.txt" 'C78 f(). (f(): i32) stays the union'
echo '[C79] call on a function returning an unknown type, control'
complete_at c79 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-unknown.ast" 'return f().' 'return f().|'
check_exact c79 "$W/out/exp-five-rows.txt" 'C79 f(). (f(): Nope) stays the union'
echo '[C80] qualified return then integer field'
complete_at c80 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-then-i32.ast" 'return f().count.' 'return f().count.|'
check_empty c80 'C80 f().count. gives 0 rows'
echo '[C81] package function call head'
complete_at c81 "$ASTER_BIN" "$W/cases/cr6/src/main-callret-pkg.ast" 'return Math.getApp().' 'return Math.getApp().|'
check_exact c81 "$W/out/exp-en-app-members.txt" 'C81 Math.getApp(). gives count label'

# ---------------------------------------------------------------------------
# [C82]–[C88] leftovers-2 (2): strings in chain scans.
# ---------------------------------------------------------------------------
echo '[C82] call with a close paren inside a string argument'
complete_at c82 "$ASTER_BIN" "$W/cases/cr6/src/main-strcall.ast" 'return foo("a)b").' 'return foo("a)b").|'
check_exact c82 "$W/out/exp-en-app-members.txt" 'C82 foo("a)b"). gives count label'
echo '[C83] same, bare local return'
complete_at c83 "$ASTER_BIN" "$W/cases/cr6/src/main-strcall-bare.ast" 'return foo("a)b").' 'return foo("a)b").|'
check_exact c83 "$W/out/exp-en-app-members.txt" 'C83 foo("a)b"). (bare return) gives count label'
echo '[C84] call with an open paren inside a string argument'
complete_at c84 "$ASTER_BIN" "$W/cases/cr6/src/main-strcall-open.ast" 'return foo("a(b").' 'return foo("a(b").|'
check_exact c84 "$W/out/exp-en-app-members.txt" 'C84 foo("a(b"). gives count label'
echo '[C85] index with a bracket inside a string'
complete_at c85 "$ASTER_BIN" "$W/cases/cr6/src/main-stridx.ast" 'return arr["a]b"].' 'return arr["a]b"].|'
check_exact c85 "$W/out/exp-en-app-members.txt" 'C85 arr["a]b"]. gives count label'
echo '[C86] parse control: string-paren call assigned first'
complete_at c86 "$ASTER_BIN" "$W/cases/cr6/src/main-strcall-qc.ast" 'return q.' 'return q.|'
check_exact c86 "$W/out/exp-en-app-members.txt" 'C86 q. (q = foo("a)b")) gives count label'
echo '[C87] parse control: string-paren call assigned first, open paren'
complete_at c87 "$ASTER_BIN" "$W/cases/cr6/src/main-strcall-oc.ast" 'return q.' 'return q.|'
check_exact c87 "$W/out/exp-en-app-members.txt" 'C87 q. (q = foo("a(b")) gives count label'
echo '[C88] parse control: string-bracket index assigned first'
complete_at c88 "$ASTER_BIN" "$W/cases/cr6/src/main-stridx-qc.ast" 'return q.' 'return q.|'
check_exact c88 "$W/out/exp-en-app-members.txt" 'C88 q. (q = arr["a]b"]) gives count label'

# ---------------------------------------------------------------------------
# [C89]–[C94] leftover-3 (1): a paren inside a `/* */` block comment no
# longer fools the chain scans (same-line mask + cross-line comment state).
# b1g/b1h are controls that already worked and must stay exact.
# ---------------------------------------------------------------------------
echo '[C89] call with a close paren inside a block comment'
complete_at c89 "$ASTER_BIN" "$W/cases/l3/src/main-b1b.ast" 'return foo(/* ) */ "a").' 'return foo(/* ) */ "a").|'
check_exact c89 "$W/out/exp-en-app-members.txt" 'C89 foo(/* ) */ "a"). gives count label'
echo '[C90] call with an open paren inside a block comment'
complete_at c90 "$ASTER_BIN" "$W/cases/l3/src/main-b1c.ast" 'return foo(/* ( */ "a").' 'return foo(/* ( */ "a").|'
check_exact c90 "$W/out/exp-en-app-members.txt" 'C90 foo(/* ( */ "a"). gives count label'
echo '[C91] open paren inside a comment opened on an earlier line'
complete_at c91 "$ASTER_BIN" "$W/cases/l3/src/main-b1i.ast" 'return foo("a").' 'return foo("a").|'
check_exact c91 "$W/out/exp-en-app-members.txt" 'C91 foo("a"). after a leading comment gives count label'
echo '[C92] no-comment control: same call without a comment'
complete_at c92 "$ASTER_BIN" "$W/cases/l3/src/main-b1g.ast" 'return foo("a").' 'return foo("a").|'
check_exact c92 "$W/out/exp-en-app-members.txt" 'C92 foo("a"). gives count label (control)'
echo '[C93] clean line after a multi-line comment'
complete_at c93 "$ASTER_BIN" "$W/cases/l3/src/main-b1h.ast" 'let y:' 'let y:|'
check_exact c93 "$W/out/exp-l3-23.txt" 'C93 let y: after a closed comment gives App + Num (26 rows, control)'
echo '[C94] mid-line alias member position gives types only'
complete_at c94 "$ASTER_BIN" "$W/cases/l3/src/main-m4.ast" 'type T = Math.' 'type T = Math.|'
check_exact c94 "$W/out/exp-en-math-type-num.txt" 'C94 type T = Math. gives App Num (types only)'

# ---------------------------------------------------------------------------
# [C95]–[C98] leftover-3 (2): a cursor inside a string literal gives 0
# rows, whether the dot looks like a member access or sits in a call
# argument; q9 is the control (a member access after a closed string).
# ---------------------------------------------------------------------------
echo '[C95] dot inside a string literal'
complete_at c95 "$ASTER_BIN" "$W/cases/l3/src/main-q1.ast" 'let s: string = "a.' 'let s: string = "a.|'
check_empty c95 'C95 "a. inside a string gives 0 rows'
echo '[C96] dot inside a string argument'
complete_at c96 "$ASTER_BIN" "$W/cases/l3/src/main-q3.ast" 'return foo("a.' 'return foo("a.|'
check_empty c96 'C96 foo("a. inside a string gives 0 rows'
echo '[C97] member access after a closed string'
complete_at c97 "$ASTER_BIN" "$W/cases/l3/src/main-q9.ast" 'return "a" + x.' 'return "a" + x.|'
check_exact c97 "$W/out/exp-en-app-members.txt" 'C97 "a" + x. gives count label (control)'
echo '[C98] dot inside an import path string'
complete_at c98 "$ASTER_BIN" "$W/cases/l3/src/main-q8.ast" '@import("demo.' '@import("demo.|'
check_empty c98 'C98 @import("demo. inside a string gives 0 rows'

# ---------------------------------------------------------------------------
# [C99]-[C102] struct-field name_zh: a Chinese prefix after `v.` (v: Vec32)
# filters to the field whose name_zh it prefixes; JSON carries name_zh.
# ---------------------------------------------------------------------------
echo '[C99] Chinese prefix 数 matches data and count'
complete_at c99 "$ASTER_BIN" "$W/cases/cr6/src/main-vec32-zh-shu.ast" '返回 v.数' '返回 v.数|'
check_exact c99 "$W/out/exp-vec32-shu.txt" 'C99 v.数 gives 数据 数量'
echo '[C100] Chinese prefix 数据 matches data only'
complete_at c100 "$ASTER_BIN" "$W/cases/cr6/src/main-vec32-zh-shuju.ast" '返回 v.数据' '返回 v.数据|'
check_exact c100 "$W/out/exp-vec32-shuju.txt" 'C100 v.数据 gives 数据'
echo '[C101] Chinese prefix 容量 matches cap only'
complete_at c101 "$ASTER_BIN" "$W/cases/cr6/src/main-vec32-zh-rongliang.ast" '返回 v.容量' '返回 v.容量|'
check_exact c101 "$W/out/exp-vec32-rongliang.txt" 'C101 v.容量 gives 容量'
echo '[C102] JSON: v.数 carries name_zh'
CUR102=$(cursor_for "$W/cases/cr6/src/main-vec32-zh-shu.ast" '返回 v.数' '返回 v.数|' "$W/out/c102.stdin")
run c102 "$ASTER_BIN" json "$CUR102" "$W/cases/cr6/src/main-vec32-zh-shu.ast" "$W/out/c102.stdin"
check_exact c102 "$W/out/exp-vec32-shu-json.txt" 'C102 v.数 JSON has name_zh 数据/数量'

# ---------------------------------------------------------------------------
# [C103]-[C108] Chinese type names: a variable declared with a Chinese
# (or alternate-English) spelling of a manifest struct resolves to that
# struct's members; a bare Chinese type name resolves the same way.
# ---------------------------------------------------------------------------
echo '[C103] v: 向量 + v. gives Vec32 members'
complete_at c103 "$ASTER_BIN" "$W/cases/cr6/src/main-type-zh-xiangliang.ast" '返回 v.' '返回 v.|'
check_exact c103 "$W/out/exp-type-xiangliang.txt" 'C103 v: 向量 + v. gives 数据 数量 容量'
echo '[C104] bare 向量. gives Vec32 members, not the union'
complete_at c104 "$ASTER_BIN" "$W/cases/cr6/src/main-type-zh-xiangliang-bare.ast" '返回 向量.' '返回 向量.|'
check_exact c104 "$W/out/exp-type-xiangliang.txt" 'C104 bare 向量. gives 数据 数量 容量'
echo '[C105] s: 字符串视图 + s. gives AsterStringView members'
complete_at c105 "$ASTER_BIN" "$W/cases/cr6/src/main-type-zh-stringview.ast" '返回 s.' '返回 s.|'
check_exact c105 "$W/out/exp-type-stringview.txt" 'C105 s: 字符串视图 + s. gives 数据 长度'
echo '[C106] s: string_view + s. gives AsterStringView members'
complete_at c106 "$ASTER_BIN" "$W/cases/cr6/src/main-type-zh-stringview-en.ast" '返回 s.' '返回 s.|'
check_exact c106 "$W/out/exp-type-stringview.txt" 'C106 s: string_view + s. gives 数据 长度'
echo '[C107] m: 映射 + m. gives Map members'
complete_at c107 "$ASTER_BIN" "$W/cases/cr6/src/main-type-zh-yingshe.ast" '返回 m.' '返回 m.|'
check_exact c107 "$W/out/exp-type-yingshe.txt" 'C107 m: 映射 + m. gives 条目 数量 容量'
echo '[C108] v: 向量 + v.数 gives data and count'
complete_at c108 "$ASTER_BIN" "$W/cases/cr6/src/main-type-zh-xiangliang-shu.ast" '返回 v.数' '返回 v.数|'
check_exact c108 "$W/out/exp-vec32-shu.txt" 'C108 v: 向量 + v.数 gives 数据 数量'

echo "PASS: chained-receiver-complete-checks: $PASS_N cases"
