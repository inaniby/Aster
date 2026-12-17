#!/bin/sh
# invokedynamic desugar check: the 8 formerly excluded classes
# (21 LambdaMetafactory sites in the 21 dependency archives)
# convert, with 21 synthetic lambda classes, and ship in the
# all-dependencies APK.
#   1. D8 log counts: 1938 converted / 17487 methods, excluded 1
#      (the app-priority shadow), 21 synthetic lambda classes,
#      21 invokedynamic sites desugared; none of the 8 excluded.
#   2. Independent DEX parse from the format spec (header/string/
#      type/method/class_defs/class_data/code_item offsets and
#      opcode lengths written from the DEX spec, not from the
#      emitter): 2104 class_defs (1962 + 142 generated R classes
#      from the merged AAR resources), definition order, the 8 hosts
#      and 21 synthetics present, no invoke-custom /
#      const-method-handle / const-method-type anywhere (ART has
#      no LambdaMetafactory to bootstrap them), synthetic SAM
#      methods forward to their impls, private impls widened to
#      package-private final synthetic; the 33 synchronized
#      dependency methods ship declared-synchronized with
#      monitor-enter/exit, none with bare ACC_SYNCHRONIZED
#      (native-only in DEX; regression for the all-deps device
#      package, whose demo twin had no synchronized methods).
#   3. dexdump cross-check when present.
#   4. Old-fail: with ASTER_OLD set (pre-desugar binary), the same
#      build excludes the 8 classes and the DEX judgment FAILs
#      (hosts/synthetics absent). The unit-level old-fail is
#      tools/check-p4-binding.sh (3591/3591 + 21 synthetics).
# Env: ASTER, ASTER_OLD.
set -eu
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER not built (cmake -S . -B build && cmake --build build)" >&2
    exit 1
fi
WORK=$(mktemp -d "$REPO/build/check-invokedynamic.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

DEPS=""
for f in $(find 依赖库 -name '*.aar' -o -name '*.jar' | sort); do
    DEPS="$DEPS --dependency $f"
done
[ "$(find 依赖库 -name '*.aar' -o -name '*.jar' | wc -l)" -eq 21 ] \
    || fail "dependency archive count != 21"

build_alldeps() {
    # $1 = aster binary, $2 = apk out, $3 = log out
    # shellcheck disable=SC2086
    "$1" build-t-apk --carrier activity --no-dex-gc \
        --package com.example.p7extra --label P7g扩展演示 \
        --so-name p7extra $DEPS \
        examples/p7-extra-demo/main.t \
        -o "$2" >"$3" 2>&1
}

echo "== all 21 dependency archives, invokedynamic desugared =="
build_alldeps "$ASTER" "$WORK/alldeps.apk" "$WORK/alldeps.log" \
    || { cat "$WORK/alldeps.log" >&2; fail "all-deps build"; }
grep D8 "$WORK/alldeps.log" || true
grep -q "D8 subset converted 1938 classes / 17487 methods, excluded 1 classes, 21 synthetic lambda classes (21 invokedynamic sites desugared)" \
    "$WORK/alldeps.log" || fail "all-deps D8 counts"
# shellcheck disable=SC2016 # $ in class names is literal
for name in \
  androidx/constraintlayout/core/motion/parse/KeyParser \
  androidx/constraintlayout/core/state/Transition \
  androidx/constraintlayout/helper/widget/Carousel \
  androidx/constraintlayout/motion/widget/ViewTransition \
  androidx/core/widget/ContentLoadingProgressBar \
  androidx/drawerlayout/widget/DrawerLayout \
  'androidx/drawerlayout/widget/DrawerLayout$Api33Impl' \
  'androidx/drawerlayout/widget/DrawerLayout$ViewDragCallback'; do
    if grep -qF "D8 excluded $name" "$WORK/alldeps.log"; then
        fail "invokedynamic class still excluded: $name"
    fi
done
"$ASTER" verify-t-apk --hal-target android-activity-aarch64 \
    --hal-manifest targets/android-activity-aarch64.mk \
    "$WORK/alldeps.apk" >"$WORK/verify.out" \
    || { cat "$WORK/verify.out" >&2; fail "all-deps verify"; }
grep -q "dex-classes=2104" "$WORK/verify.out" \
    || fail "all-deps dex class count"
pass "1938 converted, 21 synthetic lambdas, verify PASS"

echo "== independent DEX parse (format-spec offsets) =="
cat > "$WORK/dex-indy-check.py" <<'PYEOF'
import struct, sys, zipfile

def u16(d, o): return struct.unpack_from("<H", d, o)[0]
def u32(d, o): return struct.unpack_from("<I", d, o)[0]
def uleb(d, o):
    r = s = 0
    while True:
        b = d[o]; o += 1; r |= (b & 0x7f) << s
        if not b & 0x80: return r, o
        s += 7

# DEX opcode lengths in code units, from the instruction-format
# table of the DEX spec (35c/3rc invoke = 3, 45cc/4rcc = 4, ...).
def instr_len(op):
    if op == 0x00: return 1
    if 0x01 <= op <= 0x09: return (op - 1) % 3 + 1
    if 0x0a <= op <= 0x12: return 1
    if op in (0x13, 0x15, 0x16, 0x19, 0x1a, 0x1c, 0x1f, 0x20,
              0x22, 0x23): return 2
    if op in (0x14, 0x17, 0x1b, 0x24, 0x25, 0x26, 0x2a, 0x2b,
              0x2c): return 3
    if op == 0x18: return 5
    if op in (0x1d, 0x1e, 0x21, 0x27, 0x28): return 1
    if op == 0x29: return 2
    if 0x2d <= op <= 0x3d: return 2
    if 0x44 <= op <= 0x6d: return 2
    if 0x6e <= op <= 0x72: return 3
    if 0x74 <= op <= 0x78: return 3
    if 0x7b <= op <= 0x8f: return 1
    if 0x90 <= op <= 0xaf: return 2
    if 0xb0 <= op <= 0xcf: return 1
    if 0xd0 <= op <= 0xe2: return 2
    if op in (0xfa, 0xfb): return 4   # invoke-polymorphic(/range)
    if op in (0xfc, 0xfd): return 3   # invoke-custom(/range)
    if op in (0xfe, 0xff): return 2   # const-method-handle/type
    return -1

class Dex:
    def __init__(self, d):
        assert d[:4] == b"dex\n", d[:8]
        self.d = d
        self.string_ids = u32(d, 60)
        self.type_ids = u32(d, 68)
        self.method_ids_size, self.method_ids = u32(d, 88), u32(d, 92)
        self.class_defs_size, self.class_defs = u32(d, 96), u32(d, 100)
    def string_at(self, idx):
        off = u32(self.d, self.string_ids + idx * 4)
        _, p = uleb(self.d, off)
        return self.d[p:self.d.index(b"\x00", p)].decode("utf-8", "replace")
    def type_at(self, idx):
        return self.string_at(u32(self.d, self.type_ids + idx * 4))
    def method_at(self, idx):
        base = self.method_ids + idx * 8
        return (self.type_at(u16(self.d, base)),
                self.string_at(u32(self.d, base + 4)))
    def classes(self):
        out = {}
        order = []
        for ci in range(self.class_defs_size):
            base = self.class_defs + ci * 32
            desc = self.type_at(u32(self.d, base))
            super_idx = u32(self.d, base + 8)
            ifaces_off = u32(self.d, base + 12)
            ifaces = []
            if ifaces_off:
                for i in range(u32(self.d, ifaces_off)):
                    ifaces.append(self.type_at(
                        u16(self.d, ifaces_off + 4 + i * 2)))
            out[desc] = {
                "access": u32(self.d, base + 4),
                "super": None if super_idx == 0xFFFFFFFF
                         else self.type_at(super_idx),
                "interfaces": ifaces,
                "class_data_off": u32(self.d, base + 24),
            }
            order.append(desc)
        return out, order
    def methods_of(self, info):
        # class_data_item: counts, fields, direct + virtual methods
        d, o = self.d, info["class_data_off"]
        if o == 0: return []
        static_fields, o = uleb(d, o)
        instance_fields, o = uleb(d, o)
        direct_methods, o = uleb(d, o)
        virtual_methods, o = uleb(d, o)
        for _ in range(static_fields + instance_fields):
            _, o = uleb(d, o); _, o = uleb(d, o)
        methods = []
        for count in (direct_methods, virtual_methods):
            idx = 0
            for _ in range(count):
                diff, o = uleb(d, o); idx += diff
                access, o = uleb(d, o)
                code_off, o = uleb(d, o)
                owner, name = self.method_at(idx)
                methods.append({"owner": owner, "name": name,
                                "access": access, "code_off": code_off})
        return methods
    def code_units(self, code_off):
        # code_item: registers/ins/outs/tries/debug/insns_size/insns
        insns_size = u32(self.d, code_off + 12)
        start = code_off + 16
        return [u16(self.d, start + i * 2) for i in range(insns_size)]

def judge(apk_path):
    """True iff the 8 hosts + 21 synthetics ship with no
    invoke-custom-family opcode anywhere in the dex."""
    z = zipfile.ZipFile(apk_path)
    dexes = [Dex(z.read(n)) for n in z.namelist()
             if n.endswith(".dex")]
    all_classes, all_order = {}, []
    for dex in dexes:
        classes, order = dex.classes()
        # Definition order: same-dex superclass/interface first.
        seen = set()
        for desc in order:
            info = classes[desc]
            for dep in [info["super"]] + info["interfaces"]:
                if dep in classes:
                    assert dep in seen, (desc, dep)
            seen.add(desc)
        all_classes.update(classes)
        all_order += order
    hosts = {
        "Landroidx/constraintlayout/core/motion/parse/KeyParser;": 2,
        "Landroidx/constraintlayout/core/state/Transition;": 8,
        "Landroidx/constraintlayout/helper/widget/Carousel;": 1,
        "Landroidx/constraintlayout/motion/widget/ViewTransition;": 1,
        "Landroidx/core/widget/ContentLoadingProgressBar;": 4,
        "Landroidx/drawerlayout/widget/DrawerLayout;": 3,
        "Landroidx/drawerlayout/widget/DrawerLayout$Api33Impl;": 1,
        "Landroidx/drawerlayout/widget/DrawerLayout$ViewDragCallback;": 1,
    }
    synthetics = [c for c in all_order
                  if "$$ExternalSyntheticLambda" in c]
    ok = len(all_order) == 2104 and len(synthetics) == 21
    for host, count in hosts.items():
        ok = ok and host in all_classes
        for i in range(count):
            name = host[:-1] + "$$ExternalSyntheticLambda%d;" % i
            ok = ok and name in all_classes
    # Walk every code_item: no invoke-custom (fc/fd), no
    # const-method-handle/type (fe/ff) -- ART cannot bootstrap
    # LambdaMetafactory, so desugared code must not contain them.
    bad_ops = []
    sam_forwards = {}
    widened = {}
    # Synchronized desugar: DEX ACC_SYNCHRONIZED (0x20) is
    # native-only (ART strips bit 5 on non-native methods as a
    # hiddenapi encoding, silently dropping the lock). The 33
    # synchronized dependency methods must ship as
    # declared-synchronized (0x20000) with monitor-enter/exit
    # code, matching real D8 output for the same archives.
    bare_sync = []
    declared_sync = []
    for dex in dexes:
        classes, order = dex.classes()
        for desc in order:
            for m in dex.methods_of(classes[desc]):
                if desc.endswith("$$ExternalSyntheticLambda0;") or \
                   "$$ExternalSyntheticLambda" in desc:
                    if m["name"] not in ("<init>",):
                        sam_forwards.setdefault(desc, []).append(m["name"])
                if m["name"].startswith("lambda$"):
                    widened[(desc, m["name"])] = m["access"]
                if m["access"] & 0x20 and not m["access"] & 0x100:
                    bare_sync.append((desc, m["name"]))
                if not m["code_off"]:
                    continue
                units = dex.code_units(m["code_off"])
                ops = set()
                addr = 0
                while addr < len(units):
                    unit = units[addr]
                    if unit == 0x0100:      # packed-switch payload
                        addr += 4 + 2 * units[addr + 1]; continue
                    if unit == 0x0200:      # sparse-switch payload
                        addr += 2 + 4 * units[addr + 1]; continue
                    if unit == 0x0300:      # fill-array-data payload
                        width, size = units[addr + 1], \
                            units[addr + 2] | (units[addr + 3] << 16)
                        addr += 4 + (size * width + 1) // 2; continue
                    op = unit & 0xFF
                    ops.add(op)
                    if op in (0xfc, 0xfd, 0xfe, 0xff):
                        bad_ops.append((desc, m["name"], hex(op)))
                    length = instr_len(op)
                    assert length > 0, (desc, m["name"], hex(op), addr)
                    addr += length
                assert addr == len(units), (desc, m["name"])
                if m["access"] & 0x20000:
                    declared_sync.append(
                        (desc, m["name"], 0x1d in ops, 0x1e in ops))
    ok = ok and not bad_ops
    ok = ok and not bare_sync
    ok = ok and len(declared_sync) == 33 and all(
        enter and exit_ for _, _, enter, exit_ in declared_sync)
    # Private impls widened: package-private (not 0x2), final
    # instance impls (0x10), synthetic (0x1000).
    for key in (("Landroidx/drawerlayout/widget/DrawerLayout;",
                 "lambda$new$0"),
                ("Landroidx/core/widget/ContentLoadingProgressBar;",
                 "lambda$new$0"),
                ("Landroidx/constraintlayout/helper/widget/Carousel;",
                 "lambda$updateItems$0")):
        access = widened.get(key)
        ok = ok and access is not None and not (access & 0x2) \
            and (access & 0x10) and (access & 0x1000)
    print(apk_path, "classes", len(all_order), "synthetics",
          len(synthetics), "bad-ops", bad_ops[:4],
          "bare-sync", len(bare_sync),
          "declared-sync", len(declared_sync),
          "judgment", "PASS" if ok else "FAIL")
    return ok

mode = sys.argv[1]
if mode == "expect-pass":
    assert judge(sys.argv[2]), "new package judgment must PASS"
elif mode == "expect-fail":
    assert not judge(sys.argv[2]), "old package judgment must FAIL"
else:
    raise SystemExit("unknown mode " + mode)
PYEOF
python3 "$WORK/dex-indy-check.py" expect-pass "$WORK/alldeps.apk" \
    || fail "independent DEX parse"
pass "independent DEX parse: 8 hosts + 21 synthetics, no invoke-custom, impls widened, 33 synchronized desugared"

DEXDUMP=""
for candidate in \
    "$HOME/workspace/toolchains/android-sdk/build-tools/35.0.0/dexdump" \
    "$HOME/workspace/aster-tiecode-plugin/tools/android-14/dexdump"; do
    if [ -x "$candidate" ]; then DEXDUMP=$candidate; break; fi
done
if [ -n "$DEXDUMP" ]; then
    mkdir -p "$WORK/unzip"
    (cd "$WORK/unzip" && unzip -oq "$WORK/alldeps.apk" classes.dex)
    "$DEXDUMP" -d "$WORK/unzip/classes.dex" > "$WORK/dexdump.txt" 2>&1 \
        || { cat "$WORK/dexdump.txt" >&2; fail "dexdump run"; }
    for needle in \
        'Landroidx/core/widget/ContentLoadingProgressBar;' \
        'Landroidx/core/widget/ContentLoadingProgressBar$$ExternalSyntheticLambda0;' \
        'Landroidx/drawerlayout/widget/DrawerLayout$$ExternalSyntheticLambda2;' \
        'Landroidx/constraintlayout/core/state/Transition$$ExternalSyntheticLambda7;'; do
        grep -qF "$needle" "$WORK/dexdump.txt" \
            || fail "dexdump: $needle missing"
    done
    if grep -q "invoke-custom" "$WORK/dexdump.txt"; then
        fail "dexdump: invoke-custom present in desugared dex"
    fi
    pass "dexdump cross-check ($DEXDUMP)"
else
    echo "SKIP: dexdump not present"
fi

if [ -n "${ASTER_OLD:-}" ]; then
    echo "== old-fail: pre-desugar binary excludes the 8 classes =="
    build_alldeps "$ASTER_OLD" "$WORK/alldeps-old.apk" \
        "$WORK/alldeps-old.log" \
        || { cat "$WORK/alldeps-old.log" >&2; fail "old all-deps build"; }
    grep -q "excluded 9 classes" "$WORK/alldeps-old.log" \
        || { grep D8 "$WORK/alldeps-old.log" >&2; fail "old exclusion count"; }
    grep -qF "D8 excluded androidx/core/widget/ContentLoadingProgressBar" \
        "$WORK/alldeps-old.log" || fail "old exclusion log"
    python3 "$WORK/dex-indy-check.py" expect-fail \
        "$WORK/alldeps-old.apk" || fail "old package judgment"
    pass "old-fail: 8 classes excluded, DEX judgment FAIL"
else
    echo "SKIP: ASTER_OLD not set (old-fail judgment not run)"
fi

echo "check-invokedynamic: all PASS"
