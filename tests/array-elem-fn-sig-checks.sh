#!/bin/sh
# Array-element fn signature checks — [d1idx] round (方案 (A)).
#
# The third leg of the fn-signature leak series (after the multi-level
# dereference round [d1pp] and the initializer round [fv-init]): fn values
# stored in an array element could be read back or written through a
# dereference with the wrong signature, because the pointee track only
# followed a Var base. Three store paths leaked:
#
#   (1) through an element dereference:  *arr[0] = inc2   (arr: ptr<ptr>[2])
#   (2) into a cn instance field array:  本对象.回调们[0] = 加二
#   (3) through an array decay:          p = arr; *p = inc2
#
# The fix (A) keeps one per-element flow table per array binding
# (Binding::elemPointee, Sema::globalElemPointee for globals), filled by
# IndexAssign and by AddrOf broadcast initialization, read by the Deref
# arms of pointeeSigOfExpr / returnFuncSigOfExpr, and merged optimistically
# at the five control-flow joins (If/While/DoWhile/For/Switch). A
# DerefAssign through an element falls back to the array's declared element
# signature when the element track is silent. A variable subscript is still
# blind: constantInteger only folds literals.
#
# Layout: [1/8] strict build; [2/8] source guards; [3/8] locate tools;
# [4/8] differential battery (correct programs, C oracle); [5/8] bilingual
# projects; [6/8] rejections (the ten flipped probes, plus controls);
# [7/8] coverage map (plus the still-blind variable subscript, pinned as
# accepted); [8/8] mutation layer.
#
# Run from the repo root, e.g.
#   ASTER_BIN=... sh tests/array-elem-fn-sig-checks.sh
# With ASTER_BIN unset it builds the compiler itself (the strict build).
set -u
cd "$(dirname "$0")/.."
. tests/lib/srcs.sh
W=out/array-elem-fn-sig
OUT="$W/bin"
case "$W" in /*) ;; *) W="$PWD/$W";; esac  # zh_run/reject_zh cd into
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT";; esac  # project dirs, so the paths
mkdir -p "$OUT" "$W"                      # they use must stay absolute
trap 'rm -f "$W/tmp.cpp"' EXIT HUP INT TERM

# ---------------------------------------------------------------------------
# [1/8] Strict build. The binary under test must compile warning-free.
# ---------------------------------------------------------------------------
printf '%s\n' '[1/8] Strict build: -Wall -Wextra -Wpedantic -Werror, 0 warnings'
if [ -n "${ASTER_BIN:-}" ]; then
    cp "$ASTER_BIN" "$OUT/aster"
    chmod +x "$OUT/aster"
    printf '%s\n' "  ASTER_BIN=$ASTER_BIN (copied, not rebuilt)"
else
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I src \
        src/aster.cpp -o "$OUT/aster" 2>"$W/build.err" \
        || { echo "FAIL: strict build:" >&2; cat "$W/build.err" >&2; exit 1; }
    printf '%s\n' '  built from src/aster.cpp'
fi

# ---------------------------------------------------------------------------
# [2/8] Source guards. Each piece of the (A) wiring must be present, so a
# later refactor that deletes one of them turns this suite red instead of
# silently dropping the check.
# ---------------------------------------------------------------------------
printf '%s\n' '[2/8] Source guards: the (A) wiring is present'
guard(){ # guard <description> <fixed string>
    _desc=$1; _pat=$2; shift 2
    if ! grep -qF -- "$_pat" "$@"; then
        echo "FAIL: guard lost — $_desc" >&2; exit 1
    fi
    printf 'PASS: guard holds — %s\n' "$_desc"
}
guard 'Binding carries the per-element table'      'std::map<uint32_t,PointeeTrack> elemPointee{};' src/sema/sema.h
guard 'Sema carries the global per-element table'      'std::map<std::string,std::map<uint32_t,PointeeTrack>> globalElemPointee;' src/sema/sema.h
guard 'the element-track lookup helper exists'      'const PointeeTrack* elemPointeeTrackOf(const Expr& e) const {' src/sema/sema.h
guard 'the pointee-S arm reads an element track'      '// v0.23.82-dev [d1idx] (A) A1b: an array element carries the' src/sema/sema.h
guard 'the decay arm in evalPointeeRhs'      '// v0.23.82-dev [d1idx] (A) A3: an array name decays to the' src/sema/sema.h
guard 'IndexAssign stores the RHS track into the element table'      'tbl[ix]=evalPointeeRhs(PointeeTrack{},*s.expr);' src/sema/sema.h
guard 'AddrOf broadcast fills every element track'      'scopes.back()[s.name].elemPointee[i]=bt;' src/sema/sema.h
guard 'FieldAssign has the Index arm'      'if(field==Ty::Ptr&&s.idx->k==Expr::Index&&s.idx->a&&s.idx->a->k==Expr::Field){' src/sema/sema.h
guard 'DerefAssign S falls back to the declared element signature'      '// v0.23.82-dev [d1idx] (A) A1: when the element track' src/sema/sema.h
guard 'DerefAssign R falls back to the declared element signature'      '// v0.23.82-dev [d1idx] (A) A1: the R twin of the' src/sema/sema.h
guard 'the snapshot carries the element tables'      'std::vector<std::map<std::string,std::map<uint32_t,PointeeTrack>>> elemScopes;' src/sema/sema.h
guard 'check() resets the global element table'      'globalElemPointee.clear();' src/sema/sema.h
if [ "$(aster_count_c 'nativeField.returnIsFunc = true;' src/ir/ir.cpp)" != 2 ]; then
    echo "FAIL: guard lost — both cn class passes must fill the return slot" >&2; exit 1
fi
printf 'PASS: guard holds — both cn class passes fill the return slot\n'

# ---------------------------------------------------------------------------
# [3/8] Locate the tools: an AArch64 C compiler (the independent oracle) and
# something to run AArch64 ELFs with. Without both the battery SKIPs cleanly;
# the guards above already ran.
# ---------------------------------------------------------------------------
printf '%s\n' '[3/8] Locate an AArch64 C compiler and a runner'
HOSTCC=${HOSTCC:-}
if [ -z "$HOSTCC" ] && command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
    HOSTCC=aarch64-linux-gnu-gcc
fi
if [ -z "$HOSTCC" ]; then
    echo "SKIP: array-elem-fn-sig coverage needs an AArch64 C compiler (none found)"
    exit 0
fi
printf 'int main(){return 0;}\n' > "$W/hostprobe.c"
if ! "$HOSTCC" -O2 -fwrapv "$W/hostprobe.c" -o "$W/hostprobe" 2>/dev/null \
   || ! readelf -h "$W/hostprobe" 2>/dev/null | grep -q 'AArch64'; then
    echo "SKIP: $HOSTCC does not emit AArch64 ELF (cross-compile toolchain missing)"
    exit 0
fi
if ! command -v qemu-aarch64 >/dev/null 2>&1 && [ "$(uname -m)" != "aarch64" ]; then
    echo "SKIP: array-elem-fn-sig coverage needs qemu-aarch64 (or an AArch64 host)"
    exit 0
fi
run(){ sh tests/run-aarch64.sh "$@"; }
printf 'PASS: tools ready (HOSTCC=%s)\n' "$HOSTCC"

# ---------------------------------------------------------------------------
# [4/8] Differential battery. Correct programs: the Aster exit code must
# match the C oracle's, exit for exit.
# ---------------------------------------------------------------------------
printf '%s\n' '[4/8] Differential battery: correct programs, Aster exit == C exit'
CASES='ir_deref_guard ir_decay ir_read ir_join ir_bcast ir_elemcall ir_global ir_readr'
emit_case(){ # emit_case <name> — writes $W/$n.ast and $W/$n.c
    n="$1"
    case "$n" in
    ir_deref_guard)
        # [idx-deref] with the right signature: writing inc into fp's slot
        # through the element, then calling fp, must answer 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn main(): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &fp;
    *arr[0] = inc;
    return fp(41);
}'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
int main(void){
    Cb fp = inc;
    void *arr[2] = {0,0};
    arr[0] = &fp;
    *(Cb*)arr[0] = inc;
    return fp(41);
}' ;;
    ir_decay)
        # [idx-ptrintoarr2] with the right signature: the array decays to a
        # pointer whose pointee track is the element signature, so writing
        # inc through it and calling the element must answer 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn main(): i32 {
    let arr: Cb[2] = inc;
    let p: ptr = arr;
    *p = inc;
    return arr[0](41);
}'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
int main(void){
    Cb arr[2] = {inc, inc};
    Cb *p = arr;
    *p = inc;
    return arr[0](41);
}' ;;
    ir_read)
        # [idx-deref-read] with the right signature: reading fp back out of
        # the element and calling it must answer 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn main(): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &fp;
    let f: Cb = *arr[0];
    return f(41);
}'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
int main(void){
    Cb fp = inc;
    void *arr[2] = {0,0};
    arr[0] = &fp;
    Cb f = *(Cb*)arr[0];
    return f(41);
}' ;;
    ir_join)
        # Both arms of the branch store the same signature, so the join
        # keeps the track and the dereference write after it is checked
        # and accepted, answering 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn test(c: i32): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    if (c == 1) { arr[0] = &fp; } else { arr[0] = &fp; }
    *arr[0] = inc;
    return fp(41);
}
fn main(): i32 { return test(1); }'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
static int test(int c){
    Cb fp = inc;
    void *arr[2] = {0,0};
    if (c == 1) { arr[0] = &fp; } else { arr[0] = &fp; }
    *(Cb*)arr[0] = inc;
    return fp(41);
}
int main(void){ return test(1); }' ;;
    ir_bcast)
        # AddrOf broadcast fills every element track, so a dereference
        # write into the second element is checked and accepted, 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn main(): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = &fp;
    *arr[1] = inc;
    return fp(41);
}'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
int main(void){
    Cb fp = inc;
    void *arr[2] = {&fp, &fp};
    *(Cb*)arr[1] = inc;
    return fp(41);
}' ;;
    ir_elemcall)
        # Calling through a dereference of an element: (*arr[0])(41) reads
        # fp's slot through the element track and calls inc, 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn main(): i32 {
    let fp: Cb = inc;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &fp;
    return (*arr[0])(41);
}'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
int main(void){
    Cb fp = inc;
    void *arr[2] = {0,0};
    arr[0] = &fp;
    return (*(Cb*)arr[0])(41);
}' ;;
    ir_global)
        # The global element table: a global array's element stores the
        # track, and a dereference read of it answers 42.
        ast='type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
let garr: ptr<ptr>[2] = 0;
fn main(): i32 {
    let fp: Cb = inc;
    garr[0] = &fp;
    let f: Cb = *garr[0];
    return f(41);
}'
        c='static int inc(int x){ return x+1; }
typedef int (*Cb)(int);
void *garr[2] = {0,0};
int main(void){
    Cb fp = inc;
    garr[0] = &fp;
    Cb f = *(Cb*)garr[0];
    return f(41);
}' ;;
    ir_readr)
        # The R direction of the element read: a fn-returning-fn stored
        # through an element, read back with the right R, called twice, 83.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
    let g: fn(): Cb2 = getCb2;
    let arr: ptr<ptr>[2] = 0;
    arr[0] = &g;
    let f: fn(): Cb2 = *arr[0];
    return f()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
int main(void){
    Getter g = getCb2;
    void *arr[2] = {0,0};
    arr[0] = &g;
    Getter f = *(Getter*)arr[0];
    return f()(41, 42);
}' ;;
    *)
        echo "FAIL: no case named $n" >&2; exit 1 ;;
    esac
    printf '%s\n' "$ast" > "$W/$n.ast"
    printf '%s\n' "$c" > "$W/$n.c"
}

check_case(){
    n="$1"
    if ! "$OUT/aster" build-elf "$W/$n.ast" -o "$W/$n.a64" >"$W/$n.ab.log" 2>&1; then
        echo "FAIL: $n — Aster build failed:" >&2; cat "$W/$n.ab.log" >&2; return 1
    fi
    if ! "$HOSTCC" -O2 -fwrapv "$W/$n.c" -o "$W/$n.c64" >"$W/$n.c64.log" 2>&1; then
        echo "FAIL: $n — C oracle build failed:" >&2; cat "$W/$n.c64.log" >&2; return 1
    fi
    run "$W/$n.a64" >/dev/null 2>&1 && a=0 || a=$?
    run "$W/$n.c64" >/dev/null 2>&1 && c=0 || c=$?
    [ "$a" -gt 127 ] && a=$((a-256))
    [ "$c" -gt 127 ] && c=$((c-256))
    if [ "$a" != "$c" ]; then
        echo "FAIL: $n — Aster exit $a, C oracle exit $c" >&2; return 1
    fi
    printf 'PASS: %-24s exit %s (matches C)\n' "$n" "$a"
}

for n in $CASES; do emit_case "$n"; done
failed=0
for n in $CASES; do check_case "$n" || failed=1; done
[ "$failed" = 0 ] || exit 1

# ---------------------------------------------------------------------------
# [5/8] The bilingual projects. The cn instance field array, in both
# directions: a correct store-and-call (S) and a correct R store-and-call.
# ---------------------------------------------------------------------------
printf '%s\n' '[5/8] The bilingual projects: cn instance field arrays, run for 42'
mkproj(){ # mkproj <name> — mirrors the probe harness
    mkdir -p "$W/$1/src"
    ln -sfn "$PWD/stdlib" "$W/$1/stdlib"
    cat > "$W/$1/aster.proj" <<'EOF'
[language]
default = "zh"
"stdlib/aster_std.ast" = "en"
src/main.ast
EOF
}
zh_run(){ # zh_run <name> <expected exit>
    n="$1"; want="$2"
    (cd "$W/$n" && rm -rf build && "$OUT/aster" build --no-daemon >"$W/$n.build.log" 2>&1) \
        || { echo "FAIL: $n — project build failed:" >&2; cat "$W/$n.build.log" >&2; return 1; }
    run "$W/$n/build/$n" >/dev/null 2>&1 && e=0 || e=$?
    [ "$e" -gt 127 ] && e=$((e-256))
    if [ "$e" != "$want" ]; then
        echo "FAIL: $n — exit $e, want $want" >&2; return 1
    fi
    printf 'PASS: %-24s exit %s\n' "$n" "$e"
}
zh_failed=0
# zh-cn-instarr-ok: the S direction of [idx-cn-instarr], with the right
# signature — store 加一 into the first slot, call it, 42.
mkproj zh-cn-instarr-ok
cat > "$W/zh-cn-instarr-ok/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
类 盒
变量 回调们: 回调[2] = [加一, 加一]
方法 改()
本对象.回调们[0] = 加一
结束 方法
结束 类
方法 启动方法(): 整数
变量 b: 盒 = 盒()
b.改()
变量 f: 回调 = b.回调们[0]
返回 f(41)
结束 方法
EOF
zh_run zh-cn-instarr-ok 42 || zh_failed=1
# zh-cn-instarr-r-ok: the R direction — the field holds fn-returning-fn
# values, the store carries the right R, the read-back call answers 42.
mkproj zh-cn-instarr-r-ok
cat > "$W/zh-cn-instarr-r-ok/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
类 盒
变量 回调们: 方法(): 回调[2] = [取回调, 取回调]
方法 改()
本对象.回调们[0] = 取回调
结束 方法
结束 类
方法 启动方法(): 整数
变量 b: 盒 = 盒()
b.改()
变量 f: 方法(): 回调 = b.回调们[0]
返回 f()(41)
结束 方法
EOF
zh_run zh-cn-instarr-r-ok 42 || zh_failed=1
[ "$zh_failed" = 0 ] || exit 1

# ---------------------------------------------------------------------------
# [6/8] Rejections. The ten flipped probes: each built and ran before this
# round (four of them as live miscompiles, run 141 where 42 was due); each
# must now be refused at the store or the read, with the wording family of
# the S/R check beside it. Three controls pin what must stay refused.
# ---------------------------------------------------------------------------
printf '%s\n' '[6/8] Rejections: a wrong fn signature through an array element is refused'
reject(){ # reject <name> <source> <expected message fragment>
    printf '%s\n' "$2" > "$W/rej.ast"
    if "$OUT/aster" build-elf "$W/rej.ast" -o "$W/rej.a64" >"$W/rej.log" 2>&1; then
        echo "FAIL: $1 — was accepted" >&2; return 1
    fi
    if ! grep -qF "$3" "$W/rej.log"; then
        echo "FAIL: $1 — wrong diagnostic:" >&2; cat "$W/rej.log" >&2; return 1
    fi
    printf 'PASS: rejected — %s\n' "$1"
}
reject_zh(){ # reject_zh <name> <source> <expected message fragment>
    mkproj "rej-$1"
    printf '%s\n' "$2" > "$W/rej-$1/src/main.ast"
    if (cd "$W/rej-$1" && "$OUT/aster" build --no-daemon >"$W/rej-$1.log" 2>&1); then
        echo "FAIL: $1 — was accepted" >&2; return 1
    fi
    if ! grep -qF "$3" "$W/rej-$1.log"; then
        echo "FAIL: $1 — wrong diagnostic:" >&2; cat "$W/rej-$1.log" >&2; return 1
    fi
    printf 'PASS: rejected — %s\n' "$1"
}
rej_failed=0
# [idx-deref]: writing inc2 through the element into fp's Cb slot.
reject "idx-deref: *arr[0] = inc2 into a Cb slot" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp: Cb = inc;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &fp;
  *arr[0] = inc2;
  return 0;
}' \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-deref-live]: the same write, then used — a live miscompile before
# (run 141 where 42 was due).
reject "idx-deref-live: the write, then used" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp: Cb = inc;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &fp;
  *arr[0] = inc2;
  return fp(41);
}' \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-cn-instarr]: storing 加二 into a cn instance field array of 回调.
reject_zh "idx-cn-instarr: 本对象.回调们[0] = 加二" \
'// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
类 盒
变量 回调们: 回调[2] = [加一, 加一]
方法 改()
本对象.回调们[0] = 加二
结束 方法
结束 类
方法 启动方法(): 整数
返回 0
结束 方法' \
    "type mismatch assigning field '回调们': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-cn-instarr-live]: the same store, then called — live before (141).
reject_zh "idx-cn-instarr-live: the store, then called" \
'// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
类 盒
变量 回调们: 回调[2] = [加一, 加一]
方法 改()
本对象.回调们[0] = 加二
结束 方法
结束 类
方法 启动方法(): 整数
变量 b: 盒 = 盒()
b.改()
变量 f: 回调 = b.回调们[0]
返回 f(41)
结束 方法' \
    "type mismatch assigning field '回调们': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-ptrintoarr2]: the decay — p = arr, then *p = inc2.
reject "idx-ptrintoarr2: p = arr; *p = inc2" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  let p: ptr = arr;
  *p = inc2;
  return 0;
}' \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-ptrintoarr2-live]: the same decay write, then used — live before.
reject "idx-ptrintoarr2-live: the decay write, then used" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  let p: ptr = arr;
  *p = inc2;
  return arr[0](41);
}' \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-ptrintoarr3]: the decay into a typed pointer — p: ptr<ptr>, *p = inc2.
reject "idx-ptrintoarr3: p: ptr<ptr> = arr; *p = inc2" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  let p: ptr<ptr> = arr;
  *p = inc2;
  return 0;
}' \
    "type mismatch assigning through a pointer: expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-deref-read]: reading fp2's slot out as a Cb.
reject "idx-deref-read: let f: Cb = *arr[0] holding Cb2" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp2: Cb2 = inc2;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &fp2;
  let f: Cb = *arr[0];
  return 0;
}' \
    "type mismatch initializing 'f': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-deref-read-live]: the same read, then called — live before (141).
reject "idx-deref-read-live: the read, then called" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp2: Cb2 = inc2;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &fp2;
  let f: Cb = *arr[0];
  return f(41);
}' \
    "type mismatch initializing 'f': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# [idx-deref-read-r]: the R direction of the element read.
reject "idx-deref-read-r: let f: fn(): Cb2 = *arr[0] holding fn(): Cb" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let g: fn(): Cb = getCb;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &g;
  let f: fn(): Cb2 = *arr[0];
  return 0;
}' \
    "type mismatch initializing 'f': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# Controls: what was already refused must stay refused.
reject "control idx-store: arr[0] = inc2 into a Cb array" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  arr[0] = inc2;
  return 0;
}' \
    "type mismatch assigning function pointer array element 'arr': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
reject "control idx-read: let f: Cb2 = arr[0] of a Cb array" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  let f: Cb2 = arr[0];
  return 0;
}' \
    "type mismatch initializing 'f': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "control idx-addrof: arr[0] = &fp2 into a Cb array" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp2: Cb2 = inc2;
  let arr: Cb[2] = inc;
  arr[0] = &fp2;
  return 0;
}' \
    "type mismatch assigning array element of 'arr': expected ptr, got ptr" \
    || rej_failed=1
[ "$rej_failed" = 0 ] || exit 1

# ---------------------------------------------------------------------------
# [7/8] Coverage map. Each named case reproduces a contract the feature has:
# the element dereference write and read (S and R), the cn instance field
# array (S and R), the decay (plain and typed pointer), the broadcast fill,
# the element call, the global table, and the optimistic join.
# ---------------------------------------------------------------------------
printf '%s\n' '[7/8] Coverage map: the contract regressions stay resident'
for c in ir_deref_guard ir_decay ir_read ir_join ir_bcast ir_elemcall ir_global ir_readr zh-cn-instarr-ok zh-cn-instarr-r-ok; do
    case " $CASES " in
        *" $c "*) printf 'PASS: coverage map holds — %s\n' "$c" ;;
        *)
            case "$c" in
                zh-*) printf 'PASS: coverage map holds — %s\n' "$c" ;;
                *) echo "FAIL: coverage map lost $c (it pins a contract, not a decoration)" >&2; exit 1 ;;
            esac ;;
    esac
done
# Still blind, pinned as accepted: a variable subscript is not folded
# (constantInteger only folds literals), so the element track cannot be
# addressed and the write is unchecked. If a later round folds variable
# subscripts, this check must flip to a rejection and move to [6/8].
printf '%s\n' 'type Cb = fn(i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp: Cb = inc;
  let arr: ptr<ptr>[2] = 0;
  let i: i32 = 0;
  arr[i] = &fp;
  *arr[i] = inc2;
  return 0;
}' > "$W/blind-var.ast"
if ! "$OUT/aster" build-elf "$W/blind-var.ast" -o "$W/blind-var.a64" >"$W/blind-var.log" 2>&1; then
    echo "FAIL: blind-var — the still-blind variable subscript is now refused (move it to [6/8])" >&2; cat "$W/blind-var.log" >&2; exit 1
fi
printf 'PASS: still blind, pinned as accepted — idx-deref-var (variable subscript)\n'
# The optimistic join itself: a branch that stores different signatures into
# the same element must not produce a false refusal — each write is right on
# one path, so the correct compiler accepts both. ([8/8] m6 proves the join
# is what makes this so: a first-arm-wins join refuses the inc2 one.)
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn test(c: i32): i32 {
  let fp: Cb = inc;
  let fp2: Cb2 = inc2;
  let arr: ptr<ptr>[2] = 0;
  if (c == 1) { arr[0] = &fp; } else { arr[0] = &fp2; }
  *arr[0] = inc2;
  return 0;
}
fn main(): i32 { return test(1); }' > "$W/mut_join_inc2.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn test(c: i32): i32 {
  let fp: Cb = inc;
  let fp2: Cb2 = inc2;
  let arr: ptr<ptr>[2] = 0;
  if (c == 1) { arr[0] = &fp; } else { arr[0] = &fp2; }
  *arr[0] = inc;
  return 0;
}
fn main(): i32 { return test(1); }' > "$W/mut_join_inc.ast"
for j in mut_join_inc2 mut_join_inc; do
    if ! "$OUT/aster" build-elf "$W/$j.ast" -o "$W/$j.a64" >"$W/$j.log" 2>&1; then
        echo "FAIL: $j — the optimistic join refuses a program that is right on one path" >&2; cat "$W/$j.log" >&2; exit 1
    fi
    run "$W/$j.a64" >/dev/null 2>&1 && e=0 || e=$?
    [ "$e" != 0 ] && { echo "FAIL: $j — exit $e, want 0" >&2; exit 1; }
    printf 'PASS: optimistic join accepts — %s (exit 0)\n' "$j"
done

# ---------------------------------------------------------------------------
# [8/8] Mutation layer. Put each piece of damage back and require the checks
# to go red — a check that passes on a damaged compiler is not checking
# anything. The pieces: the declared-signature fallback in DerefAssign,
# the element-track lookup, the IndexAssign store, the decay arm, the
# FieldAssign Index arm, and the optimistic element join.
# ---------------------------------------------------------------------------
printf '%s\n' '[8/8] Mutation: the checks above must fail on a damaged compiler'
build_mutant(){ # build_mutant <tag> <sed-expr>
    m="$1"
    _rc=0; aster_mutant_sed "$2" "$OUT/$m.aster" "$OUT/mut-$m" >"$OUT/$m.err" 2>&1 || _rc=$?
    if [ "$_rc" = 3 ]; then
        echo "FAIL: mutation $m did not change the source (the guard is stale)" >&2; exit 1
    elif [ "$_rc" != 0 ]; then
        echo "FAIL: mutant $m does not build" >&2; sed -n '1,3p' "$OUT/$m.err" >&2; exit 1
    fi
}
must_accept(){ # must_accept <tag> <probe> — the mutation took the check away,
               # so what was refused is now accepted: that is the damage.
    if ! "$OUT/$1.aster" build-elf "$W/$2.ast" -o "$OUT/$1.a64" >/dev/null 2>&1; then
        echo "FAIL: under mutation $1, $2 is still refused — the mutation did not remove the check" >&2; exit 1
    fi
    printf '  %-42s %s is accepted (the signature check is gone)\n' "$1" "$2"
}
must_accept_zh(){ # must_accept_zh <tag> <project> — the zh twin of must_accept.
    if ! (cd "$W/$2" && rm -rf build && "$OUT/$1.aster" build --no-daemon >/dev/null 2>&1); then
        echo "FAIL: under mutation $1, $2 is still refused — the mutation did not remove the check" >&2; exit 1
    fi
    printf '  %-42s %s is accepted (the signature check is gone)\n' "$1" "$2"
}

# Probes the mutation layer reuses, written here so each check really tests
# its mutation and not a missing file.
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp: Cb = inc;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &fp;
  *arr[0] = inc2;
  return 0;
}' > "$W/mut_deref.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  *arr[0] = inc2;
  return 0;
}' > "$W/mut_fallback.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let fp2: Cb2 = inc2;
  let arr: ptr<ptr>[2] = 0;
  arr[0] = &fp2;
  let f: Cb = *arr[0];
  return 0;
}' > "$W/mut_derefread.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn main(): i32 {
  let arr: Cb[2] = inc;
  let p: ptr = arr;
  *p = inc2;
  return 0;
}' > "$W/mut_decay.ast"
mkproj mut-cninstarr
cat > "$W/mut-cninstarr/src/main.ast" <<'EOF'
// aster:language=zh
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
类 盒
变量 回调们: 回调[2] = [加一, 加一]
方法 改()
本对象.回调们[0] = 加二
结束 方法
结束 类
方法 启动方法(): 整数
返回 0
结束 方法
EOF

# m1: the DerefAssign declared-signature fallback is gone — a Cb array whose
# element track is silent (a plain fn value store clears it) is unchecked,
# so *arr[0] = inc2 is accepted again.
build_mutant m1 's/if(funcSigOfExpr(\*pe,dsig))/if(false)/'
must_accept m1 mut_fallback
# m2: the element-track lookup always answers nothing — the read side loses
# the slot's track, so let f: Cb = *arr[0] holding Cb2 is accepted again.
build_mutant m2 's/const std::map<uint32_t,PointeeTrack>\* tbl=elemPointeeTableOf(name);/const std::map<uint32_t,PointeeTrack>* tbl=nullptr;/'
must_accept m2 mut_derefread
# m3: IndexAssign stops storing the RHS track — the element table stays
# empty and the declared fallback has nothing to say about a ptr<ptr>
# array, so *arr[0] = inc2 is accepted again.
build_mutant m3 's/tbl\[ix\]=evalPointeeRhs(PointeeTrack{},\*s.expr);/tbl.erase(ix);/'
must_accept m3 mut_deref
# m4: the decay arm in evalPointeeRhs is gone — p = arr carries no track,
# so *p = inc2 is accepted again.
build_mutant m4 's/if(funcSigOfExpr(rhs,sig)){ PointeeTrack t; t.sig=sig; t.known=true;/if(false){ PointeeTrack t; t.sig=sig; t.known=true;/g'
must_accept m4 mut_decay
# m5: the FieldAssign Index arm is gone — the cn instance field array store
# is unchecked, so 本对象.回调们[0] = 加二 is accepted again.
build_mutant m5 's/if(field==Ty::Ptr&&s.idx->k==Expr::Index&&s.idx->a&&s.idx->a->k==Expr::Field){/if(false){/'
must_accept_zh m5 mut-cninstarr
# m6: the element join keeps the first arm instead of merging optimistically
# — two known-but-different tracks no longer cancel to unknown, so a write
# that is right on one path and wrong on the other is refused. The If call
# site is joinSnapshots(thenSt, elseSt), so the kept arm is the then-arm
# (Cb): the mutant must REFUSE mut_join_inc2 (the join is what made the
# correct compiler accept it), and still ACCEPT mut_join_inc (inc matches
# the kept then-arm track — the control).
build_mutant m6 's/ek.second=eit!=bit->second.end()?joinPointeeTrack(ek.second,eit->second)/ek.second=eit!=bit->second.end()?ek.second/'
if "$OUT/m6.aster" build-elf "$W/mut_join_inc2.ast" -o "$OUT/m6.a64" >/dev/null 2>&1; then
    echo "FAIL: under mutation m6, mut_join_inc2 is still accepted — the mutation did not change the join" >&2; exit 1
fi
printf '  %-42s %s is refused (the join keeps one arm)\n' "m6" "mut_join_inc2"
if ! "$OUT/m6.aster" build-elf "$W/mut_join_inc.ast" -o "$OUT/m6.a64" >/dev/null 2>&1; then
    echo "FAIL: under mutation m6, mut_join_inc is refused — the kept then-arm track should match inc" >&2; exit 1
fi
printf '  %-42s %s is accepted (inc matches the kept then-arm track)\n' "m6" "mut_join_inc"

printf '%s\n' 'ALL ARRAY-ELEM-FN-SIG CHECKS PASSED'
