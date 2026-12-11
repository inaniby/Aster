#!/bin/sh
# P5 R3 check: (1) JNI offsets recounted from NDK jni.h vs .ast consts
# vs C enum; (2) old-wrong-value mutation must FAIL the offset check
# (P4 round-4 regression: NewStringUTF 167 -> 165/GetStringChars);
# (3) differential vs C reference incl. panic modes; (4) exported
# symbols of this batch, nm-measured on both objects.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=$(mktemp -d /tmp/p5-r3-check.XXXXXX)
trap 'rm -rf "$WORK"' EXIT

echo "== offsets: jni.h recount =="
python3 "$REPO/tools/check-p5-r3-offsets.py"

echo "== offsets: mutated 167->165 must FAIL =="
sed 's/const TD_JNI_IDX_NEW_STRING_UTF: i32 = 167;/const TD_JNI_IDX_NEW_STRING_UTF: i32 = 165;/' \
  "$REPO/src/runtime/td_runtime_r3.ast" > "$WORK/mutated.ast"
if python3 "$REPO/tools/check-p5-r3-offsets.py" "$WORK/mutated.ast" >"$WORK/mut.out" 2>&1; then
  echo "FAIL: offset check accepted NewStringUTF=165"; cat "$WORK/mut.out"; exit 1
fi
grep -q "TD_JNI_IDX_NEW_STRING_UTF = 165" "$WORK/mut.out" || {
  echo "FAIL: offset check failed but did not name the mutation"; cat "$WORK/mut.out"; exit 1; }
echo "PASS mutation rejected and named"

echo "== differential vs C reference =="
P5_WORK_OUT="$WORK" sh "$REPO/tools/p5-r34/run-differential.sh" \
  r3 r3-panic-findclass r3-panic-global r3-panic-method

echo "== exported symbols (nm) =="
# Batch globals in the C reference (td_runtime.h declarations owned by
# R3) must all be defined globals in the .ast object.
for sym in JNI_OnLoad td_jni_env td_jni_detach_current_thread \
           td_jni_init_cache td_jni_cached_class td_jni_cached_method \
           td_jni_exception_code td_jni_load_app_class \
           td_last_jni_error td_set_last_jni_error \
           td_log_code_call_exception \
           td_test_reset_jni; do
  if nm "$WORK/td_runtime_r3.o" | grep -q " T $sym\$"; then
    echo "  T $sym"
  else
    echo "FAIL: $sym not a defined text symbol in td_runtime_r3.o"; exit 1
  fi
done
for sym in td_log_code_call_fail td_on_destroy td_is_current_activity; do
  if nm "$WORK/td_runtime_common.o" | grep -q " T $sym\$"; then
    echo "  T $sym (common)"
  else
    echo "FAIL: $sym not a defined text symbol in td_runtime_common.o"; exit 1
  fi
done
echo "check-p5-r3: PASS"
