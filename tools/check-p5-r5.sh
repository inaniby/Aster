#!/bin/sh
# P5 R5 check: (1) differential vs C reference in four libandroid
# legs (present/missing/partial/noformat); (2) exported symbols of
# this batch (td_runtime.h subset) nm-measured on the .ast object;
# (3) the amalgamated .so must NOT DT_NEEDED libandroid.so (weak
# symbols became a dlopen probe, P5a #8); (4) callback offsets and
# input/window constants re-derived from the NDK headers, not from
# the .ast source.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=$(mktemp -d /tmp/p5-r5-check.XXXXXX)
trap 'rm -rf "$WORK"' EXIT

echo "== NDK header constants/offsets vs .ast =="
REPO="$REPO" python3 - <<'PY'
import os, re, sys
repo = os.environ["REPO"]
ndk = os.path.expanduser(os.environ.get(
    "NDK_DIR", "~/workspace/aster-tiecode-plugin/tools/ndk"))
inc = os.path.join(
    ndk, "toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include")
ast = open(os.path.join(repo, "src/runtime/td_runtime_r5.ast")).read()

def read(p):
    with open(os.path.join(inc, p)) as f:
        return f.read()

fails = []
def check(name, got, want):
    if got != want:
        fails.append("%s: got %r want %r" % (name, got, want))
    else:
        print("  ok %s = %r" % (name, want))

# ANativeActivityCallbacks slot order -> byte offsets used in .ast
na = read("android/native_activity.h")
m = re.search(r"typedef struct ANativeActivityCallbacks \{(.*?)\} ANativeActivityCallbacks;",
              na, re.S)
slots = re.findall(r"\(\*(\w+)\)", m.group(1))
check("callbacks slot count", len(slots), 16)
wired = {"onDestroy": 40, "onNativeWindowCreated": 56,
         "onNativeWindowRedrawNeeded": 72,
         "onNativeWindowDestroyed": 80, "onInputQueueCreated": 88,
         "onInputQueueDestroyed": 96}
for name, off in wired.items():
    check("offset " + name, slots.index(name) * 8, off)
    if ("callbacks) + %d)" % off) not in ast:
        fails.append(".ast does not store at callbacks+%d (%s)" % (off, name))
# ANativeActivity field order: callbacks, vm, env, clazz
m = re.search(r"typedef struct ANativeActivity \{(.*?)\} ANativeActivity;",
              na, re.S)
fields = re.findall(r"(?:\*|jobject)\s*(\w+);", m.group(1))
check("ANativeActivity first fields", fields[:4],
      ["callbacks", "vm", "env", "clazz"])

inp = read("android/input.h")
def enum_val(text, name):
    m = re.search(r"\b%s\s*=\s*(0x[0-9a-fA-F]+|\d+)" % name, text)
    return int(m.group(1), 0) if m else None
check("AINPUT_EVENT_TYPE_KEY", enum_val(inp, "AINPUT_EVENT_TYPE_KEY"), 1)
check("AINPUT_EVENT_TYPE_MOTION",
      enum_val(inp, "AINPUT_EVENT_TYPE_MOTION"), 2)
check("AKEYCODE_BACK", enum_val(read("android/keycodes.h"), "AKEYCODE_BACK"), 4)
check("AKEY_EVENT_ACTION_DOWN",
      enum_val(inp, "AKEY_EVENT_ACTION_DOWN"), 0)
check("AKEY_EVENT_ACTION_UP", enum_val(inp, "AKEY_EVENT_ACTION_UP"), 1)
check("AMOTION_EVENT_ACTION_DOWN",
      enum_val(inp, "AMOTION_EVENT_ACTION_DOWN"), 0)
check("AMOTION_EVENT_ACTION_UP",
      enum_val(inp, "AMOTION_EVENT_ACTION_UP"), 1)
check("AMOTION_EVENT_ACTION_MOVE",
      enum_val(inp, "AMOTION_EVENT_ACTION_MOVE"), 2)
check("AMOTION_EVENT_ACTION_MASK",
      enum_val(inp, "AMOTION_EVENT_ACTION_MASK"), 0xff)

nw = read("android/native_window.h")
hb = read("android/hardware_buffer.h")
for name, want in [("WINDOW_FORMAT_RGBA_8888", 1),
                   ("WINDOW_FORMAT_RGBX_8888", 2),
                   ("WINDOW_FORMAT_RGB_565", 4)]:
    # WINDOW_FORMAT_* aliases AHARDWAREBUFFER_FORMAT_* in the NDK.
    m = re.search(r"\b%s\s*=\s*(\w+)" % name, nw)
    alias = m.group(1) if m else None
    check(name, enum_val(hb, alias) if alias else None, want)
# Format 3 (C WINDOW_FORMAT_RGB_888) lost its legacy name in this
# NDK; the value is AHARDWAREBUFFER_FORMAT_R8G8B8_UNORM.
check("AHARDWAREBUFFER_FORMAT_R8G8B8_UNORM (format 3)",
      enum_val(hb, "AHARDWAREBUFFER_FORMAT_R8G8B8_UNORM"), 3)
m = re.search(r"typedef struct ANativeWindow_Buffer \{(.*?)\} ANativeWindow_Buffer;",
              nw, re.S)
buf_fields = re.findall(r"^\s+(?:int32_t|void\*|uint32_t)\s+(\w+)",
                        m.group(1), re.M)
check("ANativeWindow_Buffer fields", buf_fields[:5],
      ["width", "height", "stride", "format", "bits"])

if fails:
    print("FAIL:")
    for f in fails:
        print("  " + f)
    sys.exit(1)
print("NDK constants/offsets: PASS")
PY

echo "== differential vs C reference (4 legs) =="
P5_WORK_OUT="$WORK" sh "$REPO/tools/p5-r5/run-differential.sh" \
  present missing partial noformat

echo "== exported symbols (nm) =="
for sym in td_input_init td_activity_init td_on_input_queue_created \
           td_on_input_queue_destroyed td_on_input \
           td_on_native_window_created td_on_native_window_destroyed \
           td_on_native_window_redraw_needed td_native_window \
           td_set_activity_handle td_activity_handle \
           td_activity_jobject td_ui_handler td_on_touch_event \
           td_on_key_event td_activity_destroy td_test_reset_activity; do
  if nm "$WORK/td_runtime_r5.o" | grep -q " T $sym\$"; then
    echo "  T $sym"
  else
    echo "FAIL: $sym not a defined text symbol in td_runtime_r5.o"
    exit 1
  fi
done

echo "== DT_NEEDED: probe, no libandroid link dependency =="
needed=$(readelf -d "$WORK/libtd_r5.so" | grep NEEDED || true)
echo "$needed"
if echo "$needed" | grep -q 'libandroid'; then
  echo "FAIL: libtd_r5.so DT_NEEDED libandroid.so (probe bypassed)"
  exit 1
fi
echo "  ok no libandroid DT_NEEDED"
echo "check-p5-r5: PASS"
