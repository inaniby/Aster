#!/bin/sh
# P5 R7 check: differential vs C reference (bridge/JS, permission/
# broadcast/activity-result, TTS/WebView/Overlay/notification,
# 7 RegisterNatives tables, reset_jni extension) + signature
# independent check + exported symbols vs td_runtime.h R7 subset.
# Usage: sh tools/check-p5-r7.sh [android.jar]
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
JAR=${1:-$HOME/workspace/aster-tiecode-plugin/tools/android.jar}
WORK=$(mktemp -d /tmp/p5-r7-check.XXXXXX)
trap 'rm -rf "$WORK"' EXIT

echo "== differential vs C reference =="
P5_WORK_OUT="$WORK" sh "$REPO/tools/p5-r7/run-differential.sh"

echo "== RegisterNatives signatures (independent) =="
python3 "$REPO/tools/check-p5-r7-signatures.py" \
  --ast "$REPO/src/runtime/td_runtime_r7.ast" \
  --c "${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}/td_runtime.c" \
  --carrier "$REPO/src/backend-dex/carrier.cpp" \
  --jar "$JAR"
# Mutation regression: corrupt one signature, checker must fail named.
# (n5 left the .ast table for the nr bootstrap; mutate the
# broadcast n8 signature instead.)
sed 's/(JLjava\/lang\/String;Landroid\/content\/Intent;)V/(JLjava\/lang\/String;Landroid\/content\/Intent;)I/' \
  "$REPO/src/runtime/td_runtime_r7.ast" > "$WORK/mutated.ast"
if python3 "$REPO/tools/check-p5-r7-signatures.py" \
    --ast "$WORK/mutated.ast" \
    --c "${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}/td_runtime.c" \
    --carrier "$REPO/src/backend-dex/carrier.cpp" \
    --jar "$JAR" > "$WORK/mutation.out" 2>&1; then
  echo "FAIL: mutated signature was accepted"; exit 1
fi
grep -q "n8" "$WORK/mutation.out" || {
  echo "FAIL: mutation not named"; cat "$WORK/mutation.out"; exit 1; }
echo "  mutation (broadcast sig V->I) rejected and named"

echo "== exported symbols (nm, td_runtime.h R7 subset) =="
for sym in td_register_carrier_natives td_register_natives_for_class \
  td_js_interface_hold td_js_interface_release_all \
  td_js_interface_hold_count td_js_arg_string td_js_result_string \
  td_js_interface_wrap td_request_register td_request_lookup \
  td_request_remove td_receiver_register td_receiver_lookup \
  td_receiver_action_count td_on_permission_result \
  td_on_activity_result td_on_broadcast td_on_page_finished \
  td_on_received_error td_on_should_override_url_loading \
  td_on_progress_changed td_on_js_alert td_on_js_confirm \
  td_on_tts_init td_on_tts_start td_on_tts_done td_on_tts_error \
  td_on_tts_stop td_on_overlay_touch td_request_permission \
  td_check_permission td_should_show_rationale td_register_receiver \
  td_unregister_receiver_action td_broadcast_send \
  td_start_activity_for_result td_request_permission_task \
  td_task_dispatch_permission_result td_tts_speak_task \
  td_task_dispatch_tts_done td_task_dispatch_tts_error \
  td_task_dispatch_tts_stop td_test_reset_tts td_notify_post_task \
  td_test_reset_receiver; do
  if nm "$WORK/td_runtime_r7.o" | grep -q " T $sym\$"; then
    echo "  T $sym"
  else
    echo "FAIL: $sym not a defined text symbol in td_runtime_r7.o"; exit 1
  fi
done
echo "check-p5-r7: PASS"
