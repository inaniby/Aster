#!/bin/sh
# tests/init-point-return-sig-checks.sh — an initializer into a slot whose
# fn type itself returns a fn, differentially.
#
# v0.23.82-dev [fv-init]: an initializer (or store, or return) is checked
# one order deeper than before. Beside the call signature (S) — "what
# signature is the fn value" — the value's return signature (R) — "what
# signature is the fn value the value returns" — must match the slot's,
# whenever the slot's fn type itself returns a fn. Before this round the
# initializer point only compared S, so `let g: fn(): Cb2 = getCb;` built
# and ran: `g()(41, 42)` type-checked as Cb2 but ran `inc(41)` — a live
# miscompile, 42 where 83 was due. The check lands at all twelve classic
# sites (let scalar and array broadcast, struct literal, local/global
# assignment, index/field/dereference assignment, return, global
# initializer) and the two cn sites (class-field initializer, static
# fn-array element), with the same wording family as the S-check beside
# it; a value with no known R stays unchecked ("unknown, do not check").
#
# The data rides on two new slots: PointeeTrack::returnSig (filled by
# evalPointeeRhs, merged by the same optimistic join as the signature,
# cleared by poison) and StructField::returnReturnFuncSig (classic parser
# third pending slot; cn lowering copies it from the method record beside
# the first order; the registry blob moves 3 -> 4). `(*p)()` is refused at
# S through the same track slot ([fv-derefcall]), and `(*p)()(41, 42)` is
# newly accepted and checked, like [c10]'s array-nest. A `*p` read into an
# R slot through a `ptr<fn()>` chain, a variable/array-element call, and a
# cn class-field Deref initializer have no second-order slot and stay
# unchecked.
#
# Discipline: every behavioural case has an Aster source AND a C source, and
# the oracle is aarch64-linux-gnu-gcc -O2 -fwrapv under qemu — never a
# hand-computed expectation. The zh cases run as bilingual projects (the
# lowering is the thing under test there) and are pinned by their exit
# status and diagnostic text, not by a C twin.
#
# Layers: strict build; source guards pinning each piece of the new
# machinery; the differential battery; the bilingual projects; the
# rejection matrix; the coverage map; and a mutation layer that damages
# each piece and requires the checks to go red.

set -eu
cd "$(dirname "$0")/.."
. tests/lib/srcs.sh
OUT=${OUT:-tmp-init-point-return-sig-checks}
case "$OUT" in /*) ;; *) OUT="$PWD/$OUT";; esac  # zh_run/reject_zh cd into
W="$OUT/work"                                     # project dirs, so the paths
mkdir -p "$W"; trap 'rm -rf "$OUT"' EXIT HUP INT TERM   # they use must stay absolute

# ---------------------------------------------------------------------------
# [1/8] Strictly build the Aster compiler
printf '%s\n' '[1/8] Strictly build Aster compiler'
${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -pedantic -Werror src/aster.cpp -o "$OUT/aster"

# ---------------------------------------------------------------------------
# [2/8] Source guards. Each piece of the machinery is pinned by its exact text.
printf '%s\n' '[2/8] Source guards: the initializer return-signature machinery is pinned'
# The R helper itself, and its wrapper beside checkPtrSig.
grep -qF 'bool returnFuncSigOfExpr(const Expr& e,FuncSig& out){' src/sema/sema.h \
    || { echo 'FAIL: the R helper returnFuncSigOfExpr is missing' >&2; exit 1; }
grep -qF 'void checkReturnPtrSig(const FuncSig* toSig,const Expr& e,const std::string& what){' src/sema/sema.h \
    || { echo 'FAIL: the R wrapper checkReturnPtrSig is missing' >&2; exit 1; }
# R of a bare function name is S of calling it — the first-order map, not
# the second. (The second-order map is what the Call arm reads.)
grep -qF 'auto it=returnFuncSig.find(e.name);' src/sema/sema.h \
    || { echo 'FAIL: R of a bare name no longer reads the first-order map' >&2; exit 1; }
# The pointee track's return slot, and the join that merges it optimistically.
grep -qF 'FuncSig returnSig; bool returnKnown=false; };' src/sema/sema.h \
    || { echo 'FAIL: PointeeTrack no longer carries a return slot' >&2; exit 1; }
grep -qF 'static bool joinReturnSlot(const PointeeTrack& a,const PointeeTrack& b,FuncSig& out){' src/sema/sema.h \
    || { echo 'FAIL: the return-slot join is missing' >&2; exit 1; }
# The struct field's second-order slot, and the classic parser's third
# pending slot that fills it.
grep -qF 'bool returnReturnIsFunc = false; FuncSig returnReturnFuncSig{}; };' src/common/ast.h \
    || { echo 'FAIL: StructField no longer carries a second-order slot' >&2; exit 1; }
grep -qF 'bool pendingReturnReturnFuncType=false; FuncSig pendingReturnReturnFuncSig;' src/parser/parser.h \
    || { echo 'FAIL: the third pending slot is missing' >&2; exit 1; }
# The registry blob carries the second-order slot, at format version 4.
grep -qF 'put32(4);  // format version' src/ir/ir.cpp \
    || { echo 'FAIL: the registry blob is no longer version 4' >&2; exit 1; }
grep -qF 'if (version != 4) return false;' src/ir/ir.cpp \
    || { echo 'FAIL: the registry blob header no longer requires version 4' >&2; exit 1; }
# The twelve classic wiring lines (a representative pin each: let scalar,
# let broadcast, struct literal, assign, index assign, field assign,
# dereference assign, return, global initializer).
grep -qF 'if(s.returnIsFunc)checkReturnPtrSig(&s.returnFuncSig,*s.expr,' src/sema/sema.h \
    || { echo 'FAIL: a let initializer is no longer R-checked' >&2; exit 1; }
grep -qF 'if(s.returnIsFunc)checkReturnPtrSig(&s.returnFuncSig,*s.expr,"array initializer type mismatch: "+s.name);' src/sema/sema.h \
    || { echo 'FAIL: an array broadcast initializer is no longer R-checked' >&2; exit 1; }
grep -qF 'if(f.returnIsFunc)checkReturnPtrSig(&f.returnFuncSig,*e.args[i],' src/sema/sema.h \
    || { echo 'FAIL: a struct literal field is no longer R-checked' >&2; exit 1; }
grep -qF 'if(const FuncSig* rsig=returnFuncSigOfVar(s.name))' src/sema/sema.h \
    || { echo 'FAIL: an assignment is no longer R-checked' >&2; exit 1; }
grep -qF 'if(retIsFunc&&retReturnIsFunc&&actual==Ty::Ptr)' src/sema/sema.h \
    || { echo 'FAIL: a return is no longer R-checked' >&2; exit 1; }
grep -qF 'if (g.isFunc && g.returnIsFunc && g.initExpr)' src/aster.cpp \
    || { echo 'FAIL: a global initializer is no longer R-checked' >&2; exit 1; }
# Sema's second-order return slot, seeded per function beside the first.
grep -qF 'bool retReturnIsFunc=false; FuncSig retReturnFuncSig;' src/sema/sema.h \
    || { echo 'FAIL: sema no longer holds a second-order return slot' >&2; exit 1; }
grep -qF 'retReturnIsFunc=f.returnReturnIsFunc;retReturnFuncSig=f.returnReturnFuncSig;' src/sema/sema.h \
    || { echo 'FAIL: sema no longer seeds the second-order return slot' >&2; exit 1; }
# The Deref arm that refuses [fv-derefcall] at S: `(*p)()` answers the
# pointee track's return slot.
grep -qF 'if(e.a->k==Expr::Deref&&e.a->a){' src/sema/sema.h \
    || { echo 'FAIL: the unnamed-call Deref arm is missing' >&2; exit 1; }
# The cn side: G's Index arm, the field-initializer R helper, and the
# static fn-array element R-check.
grep -qF 'if (callee.kind == "Index" && callee.children.size() == 2) {' src/ir/ir.cpp      || { echo 'FAIL: cnReturnedFunctionSignature no longer handles an index callee' >&2; exit 1; }
grep -qF 'static bool cnInitializerReturnFunctionSignature(const aster_cn::Expression& source,' src/ir/ir.cpp \
    || { echo 'FAIL: the cn field-initializer R helper is missing' >&2; exit 1; }
grep -qF 'if (info.returnIsFunc &&' src/ir/ir.cpp \
    || { echo 'FAIL: a static fn-array element is no longer R-checked' >&2; exit 1; }

# ---------------------------------------------------------------------------
# [3/8] Locate the tools: an AArch64 C compiler (the independent oracle) and
# something to run AArch64 ELFs with. Without both the battery SKIPs cleanly;
# the guards above already ran.
printf '%s\n' '[3/8] Locate an AArch64 C compiler and a runner'
HOSTCC=${HOSTCC:-}
if [ -z "$HOSTCC" ] && command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
    HOSTCC=aarch64-linux-gnu-gcc
fi
if [ -z "$HOSTCC" ]; then
    echo "SKIP: init-point-return-sig coverage needs an AArch64 C compiler (none found)"
    exit 0
fi
printf 'int main(){return 0;}\n' > "$W/hostprobe.c"
if ! "$HOSTCC" -O2 -fwrapv "$W/hostprobe.c" -o "$W/hostprobe" 2>/dev/null \
   || ! readelf -h "$W/hostprobe" 2>/dev/null | grep -q 'AArch64'; then
    echo "SKIP: $HOSTCC does not emit AArch64 ELF (cross-compile toolchain missing)"
    exit 0
fi
if ! command -v qemu-aarch64 >/dev/null 2>&1 && [ "$(uname -m)" != "aarch64" ]; then
    echo "SKIP: init-point-return-sig coverage needs qemu-aarch64 (or an AArch64 host)"
    exit 0
fi
run(){ sh tests/run-aarch64.sh "$@"; }

# ---------------------------------------------------------------------------
# [4/8] Differential battery. Each case writes $W/<name>.ast and $W/<name>.c,
# compiles both, runs both, and compares exit statuses — the oracle is gcc.
# Every case is a correct program whose R matches its slot, so the value it
# computes is the one the slot declares: g()(41, 42) is 83 wherever a call
# is the point of the case.
printf '%s\n' '[4/8] Differential battery: correct return signatures, against the C oracle'
CASES="ir_let ir_assign ir_ret ir_field ir_arr ir_global ir_deref ir_f2 ir_derefnest"

emit_case(){
    n="$1"
    case "$n" in
    ir_let)
        # The round itself: a let into a slot whose fn type returns a fn,
        # with the right R — the value is used, and answers 83.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
    let g: fn(): Cb2 = getCb2;
    return g()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb)(int);
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
int main(void){
    Getter g = getCb2;
    return g()(41, 42);
}' ;;
    ir_assign)
        # A hand-written assignment into the same slot, with the right R.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
    let g: fn(): Cb2 = getCb2;
    g = getCb2;
    return g()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb)(int);
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
int main(void){
    Getter g = getCb2;
    g = getCb2;
    return g()(41, 42);
}' ;;
    ir_ret)
        # A return of the right R from a function that promised it.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn get(): fn(): Cb2 { return getCb2; }
fn main(): i32 {
    let g: fn(): Cb2 = get();
    return g()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb)(int);
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
static Getter get(void){ return getCb2; }
int main(void){
    Getter g = get();
    return g()(41, 42);
}' ;;
    ir_field)
        # A struct literal field with the right R.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
struct H { get: fn(): Cb2 }
fn main(): i32 {
    let h: H = H { getCb2 };
    let g: fn(): Cb2 = h.get;
    return g()(41, 42);
}'
        c='struct H { int (*(*get)(void))(int, int); };
static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
int main(void){
    struct H h = { getCb2 };
    Cb2 (*g)(void) = h.get;
    return g()(41, 42);
}' ;;
    ir_arr)
        # An array element store with the right R, then a read back.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
    let arr: fn(): Cb2[2] = getCb2;
    arr[0] = getCb2;
    return arr[0]()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
int main(void){
    Getter arr[2] = { getCb2, getCb2 };
    arr[0] = getCb2;
    Getter g = arr[0];
    return g()(41, 42);
}' ;;
    ir_global)
        # A global initialized with the right R, then called through.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
let gslot: fn(): Cb2 = getCb2;
fn main(): i32 {
    return gslot()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
static Getter gslot = getCb2;
int main(void){
    return gslot()(41, 42);
}' ;;
    ir_deref)
        # A dereference read with the right R, through the track.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
    let h: fn(): Cb2 = getCb2;
    let p: ptr<fn(): Cb2> = &h;
    let g: fn(): Cb2 = *p;
    return g()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
int main(void){
    Getter h = getCb2;
    Getter *p = &h;
    Getter g = *p;
    return g()(41, 42);
}' ;;
    ir_f2)
        # The three-level field: F2's third pending slot carries Cb2, so
        # the correct program is not mis-rejected.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn makeGet(): fn(): Cb2 { return getCb2; }
struct H { get: fn(): fn(): Cb2 }
fn main(): i32 {
    let h: H = H { makeGet };
    let g: fn(): Cb2 = h.get();
    return g()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
static Getter makeGet(void){ return getCb2; }
struct H { Getter (*get)(void); };
int main(void){
    struct H h = { makeGet };
    Getter g = h.get();
    return g()(41, 42);
}' ;;
    ir_derefnest)
        # The bonus: a nested dereference call `(*p)()(41, 42)` is accepted
        # and checked against Cb2, like [c10]'s array nest.
        ast='type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
    let h: fn(): Cb2 = getCb2;
    let p: ptr<fn(): Cb2> = &h;
    return (*p)()(41, 42);
}'
        c='static int inc(int x){ return x+1; }
static int inc2(int x, int y){ return x+y; }
typedef int (*Cb2)(int, int);
static Cb2 getCb2(void){ return inc2; }
typedef Cb2 (*Getter)(void);
int main(void){
    Getter h = getCb2;
    Getter *p = &h;
    return (*p)()(41, 42);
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
# [5/8] The bilingual projects. The four zh guards run as real projects
# (the lowering is the thing under test there), plus a cn class-field
# initializer with the right R — the pass direction of the same check that
# [init-cn-field] below pins in the reject direction. Each must build and
# exit 83.
printf '%s\n' '[5/8] The bilingual projects: zh guards, run for 83'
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
# zh-let guard ([init-g-let]).
mkproj zh-let
cat > "$W/zh-let/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取回调二
返回 g()(41, 42)
结束 方法
EOF
zh_run zh-let 83 || zh_failed=1
# zh-assign guard ([init-g-assign]).
mkproj zh-assign
cat > "$W/zh-assign/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取回调二
g = 取回调二
返回 g()(41, 42)
结束 方法
EOF
zh_run zh-assign 83 || zh_failed=1
# zh-ret guard ([init-g-ret]).
mkproj zh-ret
cat > "$W/zh-ret/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 取(): 方法(): 回调二
返回 取回调二
结束 方法
方法 启动方法(): 整数
返回 取()()(41, 42)
结束 方法
EOF
zh_run zh-ret 83 || zh_failed=1
# zh-fieldcall guard ([init-g-fieldcall]): a method returning fn(): Cb2,
# called through an object, stored, called.
mkproj zh-fieldcall
cat > "$W/zh-fieldcall/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
类 盒
方法 取方法(): 方法(): 回调二
返回 取回调二
结束 方法
结束 类
方法 启动方法(): 整数
变量 b: 盒 = 盒()
变量 g: 方法(): 回调二 = b.取方法()
返回 g()(41, 42)
结束 方法
EOF
zh_run zh-fieldcall 83 || zh_failed=1
# cn-field-ok: a class field initialized with the right R, read back into a
# variable and called. (A field-read call result cannot be called on the
# spot in cn — "cannot determine the type of this expression for match
# lowering" — so the value is staged first, as in the classic battery.)
mkproj cn-field-ok
cat > "$W/cn-field-ok/src/main.ast" <<'EOF'
// aster:language=zh
导入 "../stdlib/aster_std.ast"
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
类 盒
变量 f: 方法(): 回调二 = 取回调二
结束 类
方法 启动方法(): 整数
变量 b: 盒 = 盒()
变量 g: 方法(): 回调二 = b.f
返回 g()(41, 42)
结束 方法
EOF
zh_run cn-field-ok 83 || zh_failed=1
[ "$zh_failed" = 0 ] || exit 1

# ---------------------------------------------------------------------------
# [6/8] Rejections. Each of these built and ran before this round (or, for
# the live one, built and ran wrong); each must now be refused at the
# initializer point, with the wording family of the S-check beside it.
# The classic cases go through build-elf, the zh cases through a project.
printf '%s\n' '[6/8] Rejections: a wrong return signature is refused at the initializer'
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
mkproj_en(){ # mkproj_en <name> — the English twin of mkproj
    mkdir -p "$W/$1/src"
    ln -sfn "$PWD/stdlib" "$W/$1/stdlib"
    cat > "$W/$1/aster.proj" <<'EOF'
[language]
default = "en"
"stdlib/aster_std.ast" = "en"
src/main.ast
EOF
}
reject_en(){ # reject_en <name> <source> <expected message fragment>
    mkproj_en "rej-$1"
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
# The live miscompile itself: g()(41, 42) answered 42 where 83 was due.
reject_zh "init-live: a live miscompile, used at the wrong width" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取回调
返回 g()(41, 42)
结束 方法' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# The bare-name initializer, in both languages and in the classic form.
reject_zh "fv-init: a bare name into a fn-returning-fn slot" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取回调
返回 0
结束 方法' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "init-let-var-classic: a fn variable into a fn-returning-fn slot" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let h: fn(): Cb = getCb;
  let g: fn(): Cb2 = h;
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject_zh "init-let-var: a fn variable into a fn-returning-fn slot (zh)" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 h: 方法(): 回调 = 取回调
变量 g: 方法(): 回调二 = h
返回 0
结束 方法' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject_en "init-let-var-en: a fn variable into a fn-returning-fn slot (en project)" \
'// aster:language=en
include "../stdlib/aster_std.ast";
type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 {
  return x + 1;
}
fn inc2(x: i32, y: i32): i32 {
  return x + y;
}
fn getCb(): Cb {
  return inc;
}
fn getCb2(): Cb2 {
  return inc2;
}
fn main(): i32 {
  let h: fn(): Cb = getCb;
  let g: fn(): Cb2 = h;
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# A call result into the slot.
reject "init-let-call2: a call returning a fn into a fn-returning-fn slot" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn getFn(): fn(): Cb { return getCb; }
fn main(): i32 {
  let g: fn(): Cb2 = getFn();
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject_zh "init-let-call2-zh: a call returning a fn into a fn-returning-fn slot (zh)" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 取方法(): 方法(): 回调
返回 取回调
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取方法()
返回 0
结束 方法' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# A hand-written assignment, in both languages.
reject_zh "init-assign: a hand-written assignment of the wrong return signature" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取回调二
g = 取回调
返回 0
结束 方法' \
    "type mismatch assigning variable: g: expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject_en "init-assign-en: a hand-written assignment of the wrong return signature (en project)" \
'// aster:language=en
include "../stdlib/aster_std.ast";
type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 {
  return x + 1;
}
fn inc2(x: i32, y: i32): i32 {
  return x + y;
}
fn getCb(): Cb {
  return inc;
}
fn getCb2(): Cb2 {
  return inc2;
}
fn main(): i32 {
  let g: fn(): Cb2 = getCb2;
  g = getCb;
  return 0;
}' \
    "type mismatch assigning variable: g: expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# A return of the wrong R, in both languages and through a call.
reject_zh "init-ret: a return of the wrong return signature" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 取(): 方法(): 回调二
返回 取回调
结束 方法
方法 启动方法(): 整数
返回 0
结束 方法' \
    "return type mismatch in function" \
    || rej_failed=1
reject "init-ret-var: a return of a fn variable with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn get(): fn(): Cb2 {
  let h: fn(): Cb = getCb;
  return h;
}
fn main(): i32 { return 0; }' \
    "return type mismatch in function get: expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "init-ret-call: a return of a call result with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn getFn(): fn(): Cb { return getCb; }
fn get(): fn(): Cb2 { return getFn(); }
fn main(): i32 { return 0; }' \
    "return type mismatch in function get: expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# A struct literal field, and a field read.
reject "init-field: a struct literal field with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
struct H { get: fn(): Cb2 }
fn main(): i32 {
  let h: H = H { getCb };
  return 0;
}' \
    "type mismatch in struct literal for 'H' field 'get': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "init-field-read: a field read with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
struct H { get: fn(): Cb }
fn main(): i32 {
  let h: H = H { getCb };
  let g: fn(): Cb2 = h.get;
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# Array broadcast and array-element assignment.
reject "init-arr-bcast: an array broadcast initializer with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let arr: fn(): Cb2[2] = getCb;
  return 0;
}' \
    "array initializer type mismatch: arr: expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "init-arr-elem: an array-element assignment with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let arr: fn(): Cb2[2] = getCb2;
  arr[0] = getCb;
  return 0;
}' \
    "type mismatch assigning function pointer array element 'arr': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# A global initializer, and a dereference read.
reject "init-global: a global initializer with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
let g: fn(): Cb2 = getCb;
fn main(): i32 { return 0; }' \
    "type mismatch initializing global 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "init-deref: a dereference read with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let h: fn(): Cb = getCb;
  let p: ptr<fn(): Cb> = &h;
  let g: fn(): Cb2 = *p;
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
reject "init-index: an array-element read with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let arr: fn(): Cb[2] = getCb;
  let g: fn(): Cb2 = arr[0];
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# The cn class-field initializer, and the static fn-array element.
reject_zh "init-cn-field: a cn class-field initializer with the wrong R" \
'// aster:language=zh
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
类 盒
变量 f: 方法(): 回调二 = 取回调
结束 类
方法 启动方法(): 整数
返回 0
结束 方法' \
    "类字段 'f' 的函数签名不匹配" \
    || rej_failed=1
reject_zh "init-cn-static-arr: a static fn-array element with the wrong R" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
类 静态回调
@静态
变量 回调们: 方法(): 回调二[2] = [取回调, 取回调]
结束 类
方法 启动方法(): 整数
返回 0
结束 方法' \
    "类字段 '回调们' 的函数签名不匹配" \
    || rej_failed=1
# A FieldCall result with the wrong R.
reject_zh "init-fieldcall: a FieldCall result with the wrong R" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
类 盒
方法 取方法(): 方法(): 回调
返回 取回调
结束 方法
结束 类
方法 启动方法(): 整数
变量 b: 盒 = 盒()
变量 g: 方法(): 回调二 = b.取方法()
返回 0
结束 方法' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# [fv-derefcall], as written: `(*p)()` answers the pointee track's return
# slot, and the slot it lands in wants the other signature.
reject "init-derefcall: [fv-derefcall], a dereference call with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let g: fn(): Cb2 = getCb2;
  let p: ptr<fn(): Cb2> = &g;
  let f: Cb = (*p)();
  return 0;
}' \
    "type mismatch initializing 'f': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
# The three-level field: the FieldCall's R is Cb, the slot wants Cb2.
reject "init-f2-bad: a three-level field with the wrong R" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn makeGet(): fn(): Cb { return getCb; }
struct H { get: fn(): fn(): Cb }
fn main(): i32 {
  let h: H = H { makeGet };
  let g: fn(): Cb2 = h.get();
  return 0;
}' \
    "type mismatch initializing 'g': expected fn(i32, i32) : i32, got fn(i32) : i32" \
    || rej_failed=1
# The three controls, already refused before this round and still refused
# with the same wording: a call result into an ordinary fn slot.
reject "init-call: control, a call result into an ordinary fn slot" \
'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let f: Cb = getCb2();
  return 0;
}' \
    "type mismatch initializing 'f': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
reject_zh "init-call2: control, a nested call result into an ordinary fn slot" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 取回调三(): 方法(): 回调二
返回 取回调二
结束 方法
方法 启动方法(): 整数
变量 f: 回调 = 取回调三()()
返回 0
结束 方法' \
    "type mismatch initializing 'f': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
reject_zh "init-call-var: control, a call through an fn variable into an ordinary fn slot" \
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
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
方法 启动方法(): 整数
变量 g: 方法(): 回调二 = 取回调二
变量 f: 回调 = g()
返回 0
结束 方法' \
    "type mismatch initializing 'f': expected fn(i32) : i32, got fn(i32, i32) : i32" \
    || rej_failed=1
[ "$rej_failed" = 0 ] || exit 1

# ---------------------------------------------------------------------------
# [7/8] Coverage map. Each named case reproduces a contract the feature has:
# the let, the assignment, the return, the field, the array, the global, the
# field call, the dereference read, the three-level field, the nested
# dereference call, the bilingual projects, and the live miscompile.
printf '%s\n' '[7/8] Coverage map: the contract regressions stay resident'
for c in ir_let ir_assign ir_ret ir_field ir_arr ir_global ir_deref ir_f2 ir_derefnest zh-let zh-assign zh-ret zh-fieldcall cn-field-ok; do
    case " $CASES " in
        *" $c "*) printf 'PASS: coverage map holds — %s\n' "$c" ;;
        *)
            case "$c" in
                zh-*|cn-*) printf 'PASS: coverage map holds — %s\n' "$c" ;;
                *) echo "FAIL: coverage map lost $c (it pins a contract, not a decoration)" >&2; exit 1 ;;
            esac ;;
    esac
done

# ---------------------------------------------------------------------------
# [8/8] Mutation layer. Put each piece of damage back and require the checks to
# go red — a check that passes on a damaged compiler is not checking anything.
# The pieces: the let initializer's R-check, the R helper's Var arm (the
# §3 order bug, in reverse), the AddrOf arm's return-slot fill, the third
# pending slot, the cn field-initializer R-check, and the Deref arm that
# refuses [fv-derefcall] at S.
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
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let h: fn(): Cb = getCb;
  let g: fn(): Cb2 = h;
  return 0;
}' > "$W/mut_let.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let g: fn(): Cb2 = getCb;
  return 0;
}' > "$W/mut_bare.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn getFn(): fn(): Cb { return getCb; }
fn main(): i32 {
  let g: fn(): Cb2 = getFn();
  return 0;
}' > "$W/mut_call.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let h: fn(): Cb = getCb;
  let p: ptr<fn(): Cb> = &h;
  let g: fn(): Cb2 = *p;
  return 0;
}' > "$W/mut_track.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn makeGet(): fn(): Cb { return getCb; }
struct H { get: fn(): fn(): Cb }
fn main(): i32 {
  let h: H = H { makeGet };
  let g: fn(): Cb2 = h.get();
  return 0;
}' > "$W/mut_f2.ast"
printf '%s\n' 'type Cb = fn(i32): i32;
type Cb2 = fn(i32, i32): i32;
fn inc(x: i32): i32 { return x + 1; }
fn inc2(x: i32, y: i32): i32 { return x + y; }
fn getCb(): Cb { return inc; }
fn getCb2(): Cb2 { return inc2; }
fn main(): i32 {
  let g: fn(): Cb2 = getCb2;
  let p: ptr<fn(): Cb2> = &g;
  let f: Cb = (*p)();
  return 0;
}' > "$W/mut_derefcall.ast"
mkproj mut-cnfield
cat > "$W/mut-cnfield/src/main.ast" <<'EOF'
// aster:language=zh
类型 回调 = 方法(整数): 整数
类型 回调二 = 方法(整数, 整数): 整数
方法 加一(x: 整数): 整数
返回 x + 1
结束 方法
方法 加二(x: 整数, y: 整数): 整数
返回 x + y
结束 方法
方法 取回调(): 回调
返回 加一
结束 方法
方法 取回调二(): 回调二
返回 加二
结束 方法
类 盒
变量 f: 方法(): 回调二 = 取回调
结束 类
方法 启动方法(): 整数
返回 0
结束 方法
EOF

# m1: the let initializer stops R-checking — both arms (scalar and array
# broadcast share the gate), so a fn variable into the slot is accepted.
build_mutant m1 's/if(s.returnIsFunc)checkReturnPtrSig/if(false)checkReturnPtrSig/'
must_accept m1 mut_let
# m2: the R helper's Var arm reads the second-order map instead of the
# first — the §3 order bug, in reverse: R of a bare name is now "what the
# name's fn returns when called", which `getCb` does not even have, so the
# bare-name initializer is unchecked. (The range pins the R helper, which
# starts at `bool returnFuncSigOfExpr`; the S helper's identical-looking
# Var arm above it is untouched — the two were once confused here, and the
# range sed is what distinguishes them. The find AND its end() comparison
# must move together: an iterator from one map compared against another
# map's end() is undefined behaviour — the first draft of this mutant did
# exactly that and ICE'd in sigName instead of accepting.)
build_mutant m2 '/bool returnFuncSigOfExpr/,/case Expr::Deref:/{s/auto it=returnFuncSig.find(e.name);/auto it=returnReturnFuncSig.find(e.name);/; s/if(it!=returnFuncSig.end()){out=it->second;return true;}/if(it!=returnReturnFuncSig.end()){out=it->second;return true;}/}'
must_accept m2 mut_bare
# m3: the AddrOf arm stops filling the return slot — `&h` carries no R, so
# a dereference read of it is unchecked.
build_mutant m3 's/if(returnFuncSigOfExpr(\*op,rsig)){t.returnSig=rsig;t.returnKnown=true;}/if(false){t.returnSig=rsig;t.returnKnown=true;}/'
must_accept m3 mut_track
# m4: the parser stops capturing the third pending slot — a three-level
# field's R is forgotten, and the wrong one is accepted.
build_mutant m4 's/fieldReturnReturnIsFunc=pendingReturnReturnFuncType;fieldReturnReturnFuncSig=pendingReturnReturnFuncSig;/fieldReturnReturnIsFunc=false;fieldReturnReturnFuncSig=FuncSig();/'
must_accept m4 mut_f2
# m5: the cn field initializer stops R-checking — the helper still runs, but
# its answer is never consulted.
build_mutant m5 's/cnInitializerReturnFunctionSignature(source, context, actualReturnFuncSig)/false/'
must_accept_zh m5 mut-cnfield
# m6: the unnamed-call Deref arm is gone — `(*p)()` no longer answers the
# pointee track's return slot, so [fv-derefcall] is accepted again.
build_mutant m6 's/if(e.a->k==Expr::Deref&&e.a->a){/if(false){/'
must_accept m6 mut_derefcall

printf '%s\n' 'ALL INIT-POINT-RETURN-SIG CHECKS PASSED'
