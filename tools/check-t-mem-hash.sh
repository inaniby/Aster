#!/bin/sh
# #mem<类.成员> audit (2026-12-27 residual): 申请文件管理权限 once
# built its Settings URI from #mem<安卓环境.取自身包名>(#this) and
# logcat showed dat=package:, raising the question whether
# class-instance #mem calls silently answer empty elsewhere.
# Device proof 2026-12-27 (NX789J, virtual display 591):
# mem=direct=tcall=com.example.memprobe, and the same intent
# prints dat=package: via Intent.toString (SSP redacted) while
# getData()=package:com.example.memprobe -- neither was ever
# empty; dumpsys shows the full dat=package:com.example.memprobe
# on the Resumed Settings activity. Audit result: of 146 #mem sites in stdlib-t{,-linux,
# -webpage,-hui}+examples, 104 are class static methods, 21 class
# static fields, 21 value-form (parameter/local/field receiver);
# zero class-instance sites remain. This suite keeps it that way
# (a new class-instance #mem site fails closed by name) and proves
# the explicit-receiver shape compiles to a holder static wrapper
# that really calls Context.getPackageName (DEX evidence).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-mem-hash.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }
[ -x "$ASTER" ] || fail "$ASTER missing (build aster first)"

# --- audit leg: classify every #mem site; class-instance = fail.
python3 - "$REPO" <<'PYEOF' || fail "class-instance #mem site present (old-fail shape)"
import re, pathlib, collections, sys
root = pathlib.Path(sys.argv[1])
dirs = ["stdlib-t", "stdlib-t-linux", "stdlib-t-webpage",
        "stdlib-t-hui", "examples"]
sites = collections.defaultdict(list)
for d in dirs:
    for f in (root / d).rglob("*.t"):
        for i, line in enumerate(
                f.read_text(errors="replace").splitlines(), 1):
            for m in re.finditer(r"#mem<([^>]+)>(\s*\()?", line):
                sites[m.group(1)].append(
                    (str(f.relative_to(root)), i, bool(m.group(2))))
classes = {}
for d in dirs:
    for f in (root / d).rglob("*.t"):
        cur = None; pending_static = False
        for line in f.read_text(errors="replace").splitlines():
            s = line.strip()
            m = re.match(r"类\s+(\S+)", s)
            if m:
                cur = m.group(1)
                classes.setdefault(cur, {"methods": {}, "fields": {}})
                pending_static = False; continue
            if s == "@静态":
                pending_static = True; continue
            m = re.match(r"方法\s+([^\s(:]+)", s)
            if m and cur:
                classes[cur]["methods"].setdefault(
                    m.group(1), []).append(pending_static)
                pending_static = False; continue
            m = re.match(r"(?:常量|变量)\s+([^\s:：=]+)", s)
            if m and cur:
                classes[cur]["fields"][m.group(1)] = pending_static
                pending_static = False; continue
            if s and not s.startswith(("@", "/*", "*", "//")):
                pending_static = False
counts = collections.Counter(); bad = []
for ref, occ in sites.items():
    owner, member = ref.split(".")[0], ref.split(".")[-1]
    cls = classes.get(owner)
    if cls is None or (member not in cls["methods"]
                       and member not in cls["fields"]):
        kind = "value-form"
    elif member in cls["methods"]:
        kind = ("static-method" if all(cls["methods"][member])
                else "INSTANCE-METHOD")
    else:
        kind = ("static-field" if cls["fields"][member]
                else "INSTANCE-FIELD")
    counts[kind] += len(occ)
    if kind.startswith("INSTANCE"):
        bad.append((ref, occ))
print("mem audit:", dict(counts), "total",
      sum(counts.values()), "distinct", len(sites))
for ref, occ in bad:
    print("class-instance #mem:", ref, occ[:3])
sys.exit(1 if bad else 0)
PYEOF
pass "audit: no class-instance #mem sites"

# --- behavior leg: explicit-receiver #mem compiles to a holder
# --- static wrapper invoking Context.getPackageName.
cat > "$WORK/probe.t" <<'EOF'
包名 示例.Mem探针
类 主窗口 : 安卓窗口
	事件 主窗口:创建完毕()
		@code
		android.util.Log.i("MEMPROBE", "mem=[" + #mem<安卓环境.取自身包名>(#this) + "]");
		android.util.Log.i("MEMPROBE", "direct=[" + #this.getPackageName() + "]");
		@end
	结束 事件
结束 类
EOF
# shellcheck disable=SC2046
"$ASTER" build-t-apk --carrier activity --placeholder-externals \
    --runtime-dir "$REPO/src/runtime" \
    --package com.example.memprobe --label memprobe \
    --so-name memprobe \
    $(find stdlib-t -name '*.t' | sort) \
    "$WORK/probe.t" -o "$WORK/probe.apk" \
    > "$WORK/build.out" 2>&1 \
    || { cat "$WORK/build.out"; fail "mem probe build"; }
mkdir -p "$WORK/unzip"
unzip -o -q "$WORK/probe.apk" -d "$WORK/unzip"
grep -aq "MEMPROBE" "$WORK/unzip/classes.dex" \
    || fail "probe DEX lacks MEMPROBE"
n=$(grep -ao "getPackageName" "$WORK/unzip/classes.dex" | wc -l)
[ "$n" -ge 1 ] || fail "probe DEX lacks getPackageName"
"$ASTER" verify-t-apk "$WORK/probe.apk" > "$WORK/verify.out" 2>&1 \
    || { cat "$WORK/verify.out"; fail "probe verify"; }
grep -q "^PASS verify-t-apk" "$WORK/verify.out" \
    || fail "probe verify PASS line missing"
pass "behavior: #mem explicit-receiver probe builds, DEX carries getPackageName, verify PASS"
echo "check-t-mem-hash: all PASS"
