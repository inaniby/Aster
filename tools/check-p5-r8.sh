#!/bin/sh
# P5 R8 check: whole-package runtime swap.
#   1. Gap-batch differential (tools/p5-r8/run-differential.sh).
#   2. Amalgamated runtime .so (common+r1..r8 single source):
#      every td_runtime.h declaration defined; undefined symbols
#      only bionic system libraries + the 26 app-provided
#      __td_jni_class/method cache slots; no __errno_location
#      (glibc-only name, would not load on bionic); DT_NEEDED has
#      no libandroid (dlopen probe instead).
#   3. Greeting dual-carrier APKs rebuilt with the .ast runtime
#      spliced in (build-t-apk default), verify-t-apk PASS both,
#      hashes printed for the device checklist.
# Env: ASTER, TD_RUNTIME_DIR, BIONIC_DIR (stub .so dir for the
# undefined-symbol audit; skipped with a note when absent).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
ASTER=${ASTER:-$REPO/aster}
TD_DIR=${TD_RUNTIME_DIR:-$HOME/workspace/projects/TieDirect/src/runtime}
# P5 device round 1: audit against the NDK sysroot stubs (API 35).
# The renderscript intermediates libc.so this used before is an
# incomplete stub: it lacks __tls_get_addr (bionic libc exports it
# since API 30, LIBC_R), which the global-dynamic TLS model imports.
BIONIC_DIR=${BIONIC_DIR:-$HOME/workspace/aster-tiecode-plugin/tools/ndk/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/35}
WORK=$(mktemp -d "$REPO/build/check-p5-r8.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
if [ ! -x "$ASTER" ]; then echo "FAIL: aster not built at $ASTER" >&2; exit 1; fi

echo "== gap-batch differential =="
ASTER="$ASTER" TD_RUNTIME_DIR="$TD_DIR" \
  sh "$REPO/tools/p5-r8/run-differential.sh"

echo "== amalgamated runtime .so =="
python3 "$REPO/tools/p5-r8/amalgamate.py" "$REPO" "$WORK/td_runtime_all.ast"
"$ASTER" build-so "$WORK/td_runtime_all.ast" \
  -o "$WORK/libtd_runtime.so" --soname libtd_runtime.so \
  --needed libc.so --needed libdl.so --needed liblog.so >/dev/null
ls -l "$WORK/libtd_runtime.so"
if readelf -d "$WORK/libtd_runtime.so" | grep -q 'libandroid'; then
  echo "FAIL: libandroid in DT_NEEDED (must stay a dlopen probe)"; exit 1
fi
echo "PASS DT_NEEDED without libandroid"
TD_DIR="$TD_DIR" BIONIC_DIR="$BIONIC_DIR" WORK="$WORK" python3 - <<'PY'
import glob, os, re, subprocess, sys
td, bionic_dir, work = os.environ["TD_DIR"], os.environ["BIONIC_DIR"], os.environ["WORK"]
header = open(os.path.join(td, "td_runtime.h")).read()
decls = set(re.findall(r"\b(td_\w+|JNI_OnLoad)\s*\(", header))
out = subprocess.check_output(
    ["readelf", "--dyn-syms", "-W", os.path.join(work, "libtd_runtime.so")],
    text=True)
defined, undef = {}, set()
for line in out.splitlines():
    p = line.split()
    if len(p) >= 8 and p[0].endswith(":"):
        name = p[7].split("@")[0]
        if p[6] == "UND":
            undef.add(name)
        else:
            defined[name] = p[3]
missing = sorted(decls - set(defined))
print(f"header declarations: {len(decls)}, defined in .so: "
      f"{len(decls) - len(missing)}, missing: {missing}")
if missing:
    sys.exit("FAIL: header functions missing from runtime .so")
extra = sorted(set(defined) - decls)
print(f"defined total {len(defined)}; extra vs header {len(extra)} "
      "(internal td_rt*/td_ statics, globals, string literals, "
      "constants; .ast has no private symbols, recorded in README)")
if "__errno_location" in undef:
    sys.exit("FAIL: __errno_location undefined (glibc-only; bionic "
             "has __errno -- the R8 probe must resolve it)")
slots = {f"__td_jni_{kind}_{i}" for kind in ("class", "method")
         for i in range(13)}
system = undef - slots
print(f"undefined: {len(undef)} = {len(system)} system + "
      f"{len(undef & slots)} app __td_jni slots")
stubs = glob.glob(os.path.join(bionic_dir, "lib*.so"))
if stubs:
    bionic = set()
    for lib in stubs:
        # Some sysroot stubs are not ELF objects nm can read
        # (libc++.so); they provide no symbols to the audit.
        r = subprocess.run(["nm", "-D", lib], text=True,
                           capture_output=True)
        o = r.stdout if r.returncode == 0 else ""
        for line in o.splitlines():
            p = line.split()
            if p:
                bionic.add(p[-1].split("@")[0])
    bad = sorted(system - bionic)
    print(f"bionic stub audit ({len(stubs)} libs): "
          f"non-system undefined: {bad}")
    if bad:
        sys.exit("FAIL: undefined symbols outside bionic system libs")
else:
    print(f"NOTE: no bionic stubs at {bionic_dir}; system-symbol "
          "audit skipped")
print("PASS runtime .so symbol audit")
PY

echo "== greeting APKs with .ast runtime =="
for carrier in activity native; do
  "$ASTER" build-t-apk --carrier "$carrier" \
    --package com.example.greeting --label 问候 --so-name greeting \
    "$REPO/examples/t-greeting/main.t" \
    -o "$WORK/greeting-$carrier.apk" 2>"$WORK/build-$carrier.log"
  grep -q "splicing .ast runtime" "$WORK/build-$carrier.log" || {
    echo "FAIL: $carrier build did not splice the runtime"
    cat "$WORK/build-$carrier.log"; exit 1; }
  "$ASTER" verify-t-apk "$WORK/greeting-$carrier.apk" \
    >"$WORK/verify-$carrier.log"
  grep -q "^PASS verify-t-apk" "$WORK/verify-$carrier.log" || {
    echo "FAIL: verify-t-apk $carrier"; cat "$WORK/verify-$carrier.log"
    exit 1; }
  echo "PASS greeting $carrier verify-t-apk"
  sha256sum "$WORK/greeting-$carrier.apk"
  if [ -n "${P5_R8_OUT:-}" ]; then
    mkdir -p "$P5_R8_OUT"
    cp "$WORK/greeting-$carrier.apk" "$P5_R8_OUT/"
  fi
done
echo "check-p5-r8: PASS"
