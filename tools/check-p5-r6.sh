#!/bin/sh
# P5 R6 check: task/coroutine runtime differential vs C reference,
# .ast-only delay/canary, atomic intrinsics (encoding re-derived with
# the aarch64 assembler + qemu behaviour), coroutine demo assertions,
# rejected await forms, exported-symbol subset vs td_runtime.h.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
ASTER=${ASTER:-$REPO/build/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
WORK=$(mktemp -d /tmp/p5-r6-check.XXXXXX)
if [ -z "${KEEP_WORK:-}" ]; then trap 'rm -rf "$WORK"' EXIT; fi
QEMU=/usr/bin/qemu-aarch64
QEMU_SYSROOT=/usr/aarch64-linux-gnu
echo "work: $WORK"

echo "== differential vs C reference =="
P5_R6_WORK="$WORK" ASTER="$ASTER" TD_RUNTIME_DIR="$TD_DIR" \
  sh "$REPO/tools/p5-r6/run-differential.sh" core bridge timer group pool dedicated ui

echo "== .ast-only delay + mutex canary =="
for mode in delay awaitpool canary; do
  LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/harness_ast" "$mode" >"$WORK/ast-$mode.out" 2>"$WORK/ast-$mode.err"
  cat "$WORK/ast-$mode.out"
done
grep -q "delay after state=1 elapsed_ge_120=1" "$WORK/ast-delay.out"
grep -q "await_suspend pending=1" "$WORK/ast-delay.out"
grep -q "await_suspend done=0" "$WORK/ast-delay.out"
# Await-pool home (2026-12-15): dedicated==2 was dead behind
# dedicated!=0, awaited calls spawned dedicated threads.
grep -q "awaitpool home in await range=1" "$WORK/ast-awaitpool.out"
grep -q "awaitpool state=1 result=77 live_workers=1 dedicated_live=0" \
  "$WORK/ast-awaitpool.out"
grep -q "mutex storage untouched=1" "$WORK/ast-canary.out"
grep -q "cond storage untouched=1" "$WORK/ast-canary.out"

echo "== atomic intrinsics: encoding from assembler =="
cat >"$WORK/atomic_ref.s" <<'ASM'
ldar w1,[x2]
ldar x1,[x2]
stlr w1,[x2]
stlr x1,[x2]
stlrb w1,[x2]
ldxr w1,[x2]
stxr w3,w1,[x2]
cbnz w3,.-4
ASM
aarch64-linux-gnu-as -o "$WORK/atomic_ref.o" "$WORK/atomic_ref.s"
aarch64-linux-gnu-objdump -d "$WORK/atomic_ref.o" | grep -E 'ldar|stlr|ldxr|stxr|cbnz'
"$ASTER" build-so "$REPO/tools/p5-r6/atomic_case.ast" -o "$WORK/libatomic_case.so" \
  --soname libatomic_case.so
# The emitted .so must contain the same instruction forms (register
# allocation differs, so compare mnemonics via objdump, not words).
aarch64-linux-gnu-objdump -d "$WORK/libatomic_case.so" >"$WORK/atomic_case.dump"
for insn in "ldar w" "ldar x" "stlr w" "stlr x" "stlrb" "ldxr" "stxr"; do
  grep -Eq "$(echo "$insn" | sed "s/ /[[:space:]]+/")" "$WORK/atomic_case.dump" || {
    echo "FAIL: $insn not in atomic_case.so"; exit 1; }
  echo "  instruction present: $insn"
done
aarch64-linux-gnu-gcc -O1 -Wall -Wextra -Werror -o "$WORK/atomic_main" \
  "$REPO/tools/p5-r6/atomic_main.c" -pthread -ldl
LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" "$WORK/atomic_main" \
  "$WORK/libatomic_case.so" >"$WORK/atomic.out"
cat "$WORK/atomic.out"
grep -q "atomic contention total=80000 after_sub=0" "$WORK/atomic.out"
grep -q "atomic release-acquire seen=424242" "$WORK/atomic.out"

echo "== coroutine demo =="
"$ASTER" build-t --so "$REPO/examples/t-async/main.t" -o "$WORK/libdemo.so"
aarch64-linux-gnu-gcc -O1 -Wall -Wextra -Werror -fno-stack-protector -o "$WORK/demo_main" \
  "$REPO/tools/p5-r6/demo_main.c" -L"$WORK" -ltd_r6 \
  -Wl,--export-dynamic -pthread -ldl -lc
sym_for() {
  python3 - "$WORK/libdemo.so" "$1" <<'PY'
import subprocess, sys
lib, method = sys.argv[1], sys.argv[2]
suffix = "_" + method.encode().hex()
out = subprocess.check_output(["nm", "-D", lib], text=True)
hits = [l.split()[-1].split("@")[0] for l in out.splitlines()
        if l.split() and l.split()[-1].split("@")[0].endswith(suffix)]
if len(hits) != 1:
    sys.exit("FAIL: symbol for %s: %r" % (method, hits))
print(hits[0])
PY
}
ORDER_SYM=$(sym_for 读取顺序码)
run_demo() {
  mode=$1; method=$2
  sym=$(sym_for "$method")
  LD_LIBRARY_PATH="$WORK" timeout 30 "$QEMU" -L "$QEMU_SYSROOT" \
    "$WORK/demo_main" "$mode" "$WORK/libdemo.so" "$sym" "$ORDER_SYM" \
    >"$WORK/demo-$mode.out" 2>"$WORK/demo-$mode.err"
  cat "$WORK/demo-$mode.out"
}
run_demo flow 启动流程
grep -q "demo flow after-start order=132 state=0" "$WORK/demo-flow.out"
grep -q "demo flow final order=132465 state=1 err=0 result=42" "$WORK/demo-flow.out"
run_demo sum 启动累加
grep -q "demo sum final order=666 state=1 err=0 result=109" "$WORK/demo-sum.out"
run_demo fail 启动等待失败
grep -q "demo fail final order=0 state=2 err=7" "$WORK/demo-fail.out"
grep -q "demo fail errmsg=演示失败" "$WORK/demo-fail.out"
run_demo cancel 启动流程
grep -q "demo cancel final order=132 state=3 err=-1" "$WORK/demo-cancel.out"

echo "== rejected await forms (explicit errors, no silent degrade) =="
reject() {
  name=$1; file=$2; pattern=$3
  if "$ASTER" lower-t "$file" >"$WORK/reject-$name.out" 2>&1; then
    echo "FAIL: $name was accepted"; cat "$WORK/reject-$name.out"; exit 1
  fi
  grep -q "$pattern" "$WORK/reject-$name.out" || {
    echo "FAIL: $name error lacks /$pattern/:"; cat "$WORK/reject-$name.out"; exit 1; }
  echo "  rejected $name: $(grep -m1 "$pattern" "$WORK/reject-$name.out")"
}
mkdir -p "$WORK/reject"
cat >"$WORK/reject/nested.t" <<'T'
包名 示例.拒绝
@全局类
类 拒绝
    @异步方法
    方法 流程(): 整数
        变量 值: 整数 = 等待 延迟任务(1) + 1
        返回 值
    结束 方法
结束 类
T
# P7f: 等待 <同步调用> is now the await-sync wrapper (legal);
# a non-call, non-task operand stays rejected.
cat >"$WORK/reject/sync.t" <<'T'
包名 示例.拒绝
@全局类
类 拒绝
    @异步方法
    方法 流程(): 整数
        变量 值: 整数 = 等待 41
        返回 值
    结束 方法
结束 类
T
cat >"$WORK/reject/outside.t" <<'T'
包名 示例.拒绝
@全局类
类 拒绝
    @静态
    方法 流程(): 整数
        变量 值: 整数 = 等待 延迟任务(1)
        返回 值
    结束 方法
结束 类
T
reject nested "$WORK/reject/nested.t" "等待"
reject sync "$WORK/reject/sync.t" "任务"
reject outside "$WORK/reject/outside.t" "等待"

echo "== exported symbols vs td_runtime.h R6 subset =="
for sym in td_task_new td_task_new_dedicated td_task_complete td_task_fail \
  td_task_cancel td_task_await_register td_task_await_register_f32 \
  td_task_await_register_f64 td_task_resume td_task_finish td_task_is_done \
  td_task_home_sched td_task_state td_task_error_code \
  td_task_error_message td_task_registry_register td_task_registry_lookup \
  td_task_registry_remove td_task_new_platform td_task_complete_with_result \
  td_task_on_ui_thread td_bridge_register td_bridge_lookup \
  td_bridge_remove_task td_bridge_complete td_test_reset_bridge \
  td_test_timer_started td_test_reset_timer td_task_group_start \
  td_task_group_all_done td_task_group_cancel_all td_task_pool_size \
  td_task_pool_stop td_task_pool_wait_stopped td_task_pool_live_workers \
  td_task_dedicated_live_count td_task_drain_ui_resumes \
  td_task_ui_queue_depth td_on_ui_resume td_test_reset_tasks \
  td_test_set_ui_post_fn td_task_delay_ms; do
  grep -q "$sym" "$TD_DIR/td_runtime.h" || [ "$sym" = td_task_delay_ms ] || {
    echo "FAIL: $sym not declared in td_runtime.h"; exit 1; }
  if nm "$WORK/td_runtime_r6.o" | grep -q " T $sym\$"; then
    echo "  T $sym"
  else
    echo "FAIL: $sym not a defined text symbol in td_runtime_r6.o"; exit 1
  fi
done
echo "check-p5-r6: PASS"
