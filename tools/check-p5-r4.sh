#!/bin/sh
# P5 R4 check: differential vs C reference (register/fire/has_handler,
# seq latest-wins, events 1-19, bridge hook order) + 256-entry full
# registry behaviour (upsert-when-full ok, 257th distinct key panics).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=$(mktemp -d /tmp/p5-r4-check.XXXXXX)
trap 'rm -rf "$WORK"' EXIT

echo "== differential vs C reference =="
P5_WORK_OUT="$WORK" sh "$REPO/tools/p5-r34/run-differential.sh" r4 r4-full

echo "== exported symbols (nm) =="
for sym in td_event_register td_event_fire td_event_has_handler; do
  if nm "$WORK/td_runtime_r4.o" | grep -q " T $sym\$"; then
    echo "  T $sym"
  else
    echo "FAIL: $sym not a defined text symbol in td_runtime_r4.o"; exit 1
  fi
done
echo "check-p5-r4: PASS"
