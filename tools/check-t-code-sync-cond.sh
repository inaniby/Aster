#!/bin/sh
# @code degrade regression: compound-condition reference !=
# inversion + synchronized(Class) silent lock drop.
#   1. Probe .t: `x != null` / `x == null` / compound
#      `x instanceof Integer && x != null` / `x == null || x
#      instanceof Float` leaves, a synchronized instance member
#      method, a static synchronized member method (locks the
#      declaring Class object), and synchronized (String.class)
#      / synchronized (String) lock forms. A spec-derived mini
#      DEX interpreter simulates the condition leaves for
#      null/Integer/String inputs; access flags + monitor
#      enter/exit balance are asserted from the DEX bytes.
#      The old emitter inverted reference != (preset == result,
#      flip on fallthrough) and emitted bare ACC_SYNCHRONIZED
#      (native-only in DEX; ART strips it, lock silently gone)
#      with no monitor pair.
#   2. verify-t-apk PASS on the new package (verifier derives
#      the bare-synchronized rule from the DEX access_flags
#      table).
#   3. Old-fail: with ASTER_OLD set (pre-fix binary) the same
#      probe must FAIL the simulation/flag assertions, and the
#      new verifier must reject the old package by name
#      (bare ACC_SYNCHRONIZED).
# Env: ASTER (default build/aster), ASTER_OLD (optional).
set -eu
export ASTER_DEBUG_LOG=1
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
WORK=$(mktemp -d "$REPO/build/check-t-code-sync-cond.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$REPO/build"
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

cat > "$WORK/main.t" <<'EOF'
包名 示例.同步条件
类 主窗口
    @code
    private int counter;
    public synchronized int inc() { return ++counter; }
    public static synchronized int stat() { return 9; }
    @end
    事件 主窗口:创建完毕()
        变量 x: 整数 = 甲(空) + 乙(空) + 丙(空) + 丁(空) + 己(空, 空) + 测()
        显示问候([[x]])
    结束 事件
    方法 甲(v: 对象): 整数
        @code
        if (#v instanceof Integer && #v != null) { return 1; }
        return 0;
        @end
    结束 方法
    方法 乙(v: 对象): 整数
        @code
        return #v != null ? 1 : 0;
        @end
    结束 方法
    方法 丙(v: 对象): 整数
        @code
        return #v == null ? 1 : 0;
        @end
    结束 方法
    方法 丁(v: 对象): 整数
        @code
        if (#v == null || #v instanceof Float) { return 1; }
        return 0;
        @end
    结束 方法
    方法 己(a: 对象, b: 对象): 整数
        @code
        if (#a != null && #b == null) { return 1; }
        return 0;
        @end
    结束 方法
    方法 测(): 整数
        @code
        int s = inc() + stat();
        synchronized (String.class) { s += 1; }
        synchronized (String) { s += 2; }
        return s;
        @end
    结束 方法
结束 类
EOF

cat > "$WORK/sim.py" <<'PYEOF'
import struct, sys, zipfile

# Mini DEX interpreter (instruction lengths / handler dispatch
# from the DEX format spec) for the probe leaves. Values: None,
# ("Integer", n), ("Float", n), ("String", s), ("Class", desc),
# ("this",). Monitor enter/exit counted per method.

def insn_len(op):
    if op in (0x02, 0x05, 0x08, 0x13, 0x15, 0x16, 0x19, 0x1a,
              0x1c, 0x29): return 2
    if op in (0x03, 0x06, 0x09, 0x14, 0x17, 0x1b, 0x24, 0x25,
              0x26, 0x2a, 0x2b, 0x2c): return 3
    if op == 0x18: return 5
    if 0x1f <= op <= 0x23: return 2
    if 0x2d <= op <= 0x3d: return 2
    if 0x44 <= op <= 0x6d: return 2
    if 0x6e <= op <= 0x78: return 3
    if 0x90 <= op <= 0xaf: return 2
    if 0xd0 <= op <= 0xe2: return 2
    return 1

class Dex:
    def __init__(self, data):
        self.d = data
        def u32(o): return struct.unpack_from("<I", data, o)[0]
        self.u32 = u32
        ssz, soff = u32(56), u32(60)
        self.strings = []
        for i in range(ssz):
            o = u32(soff + i * 4)
            while data[o] & 0x80: o += 1
            o += 1
            end = data.index(b"\x00", o)
            self.strings.append(data[o:end].decode("utf-8", "replace"))
        tsz, toff = u32(64), u32(68)
        self.types = [self.strings[u32(toff + i * 4)]
                      for i in range(tsz)]
        msz, moff = u32(88), u32(92)
        self.methods = []
        for i in range(msz):
            cls, proto, name = struct.unpack_from(
                "<HHI", data, moff + i * 8)
            self.methods.append((self.types[cls],
                                 self.strings[name]))
        fsz, foff = u32(80), u32(84)
        self.fields = []
        for i in range(fsz):
            cls, typ, name = struct.unpack_from(
                "<HHI", data, foff + i * 8)
            self.fields.append((self.types[cls],
                                self.strings[name]))
    def uleb(self, o):
        r = s = 0
        while True:
            b = self.d[o]; o += 1
            r |= (b & 0x7f) << s
            if not b & 0x80: return r, o
            s += 7
    def defined(self):
        u32 = self.u32
        csz, coff = u32(96), u32(100)
        out = {}
        for ci in range(csz):
            class_data = u32(coff + ci * 32 + 24)
            if not class_data: continue
            p = class_data
            sf, p = self.uleb(p); inf, p = self.uleb(p)
            dm, p = self.uleb(p); vm, p = self.uleb(p)
            for _ in range(sf + inf):
                _, p = self.uleb(p); _, p = self.uleb(p)
            for count in (dm, vm):
                midx = 0
                for _ in range(count):
                    diff, p = self.uleb(p); midx += diff
                    access, p = self.uleb(p)
                    code, p = self.uleb(p)
                    out[self.methods[midx][1]] = (access, code)
        return out
    def code_item(self, code):
        regs, ins, outs, tries_n = struct.unpack_from(
            "<HHHH", self.d, code)
        insns_n = self.u32(code + 12)
        insns = list(struct.unpack_from(
            "<%dH" % insns_n, self.d, code + 16))
        return regs, ins, insns

def simulate(dex, code, args):
    regs_n, ins_n, insns = dex.code_item(code)
    regs = [0] * regs_n
    for i, a in enumerate(args):
        regs[regs_n - ins_n + i] = a
    pc = 0
    result = None
    monitors = []
    steps = 0
    while True:
        steps += 1
        assert steps < 10000, "simulation did not terminate"
        unit = insns[pc]
        op = unit & 0xff
        a = (unit >> 8) & 0xf
        b = (unit >> 12) & 0xf
        aa = (unit >> 8) & 0xff
        nxt = pc + insn_len(op)
        if op == 0x00:
            pass
        elif op in (0x01, 0x04, 0x07):
            regs[a] = regs[b]
        elif op in (0x02, 0x05, 0x08):
            regs[aa] = regs[insns[pc + 1]]
        elif op in (0x03, 0x06, 0x09):
            regs[insns[pc + 1]] = regs[insns[pc + 2]]
        elif op in (0x0a, 0x0b, 0x0c):
            regs[aa] = result
        elif op == 0x0e:
            return None, monitors
        elif op in (0x0f, 0x10, 0x11):
            return regs[aa], monitors
        elif op == 0x12:
            v = b - 16 if b & 0x8 else b
            regs[a] = v
        elif op == 0x13:
            regs[aa] = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
        elif op == 0x1c:  # const-class
            regs[aa] = ("Class", dex.types[insns[pc + 1]])
        elif op == 0x1d:  # monitor-enter
            assert regs[aa] is not None, "monitor-enter null"
            monitors.append(("enter", regs[aa]))
        elif op == 0x1e:  # monitor-exit
            monitors.append(("exit", regs[aa]))
        elif op == 0x20:  # instance-of
            t = dex.types[insns[pc + 1]]
            v = regs[b]
            regs[a] = 1 if (isinstance(v, tuple) and
                            t == "Ljava/lang/%s;" % v[0]) else 0
        elif op == 0x28:
            off = aa - 256 if aa & 0x80 else aa
            nxt = pc + off
        elif op == 0x29:
            nxt = pc + struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
        elif op == 0x2a:
            nxt = pc + struct.unpack_from(
                "<i", struct.pack("<HH", insns[pc + 1],
                                  insns[pc + 2]))[0]
        elif 0x32 <= op <= 0x37:
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            x, y = regs[a], regs[b]
            # const 0 is the null reference in DEX object regs
            if x == 0: x = None
            if y == 0: y = None
            take = (x == y if op == 0x32 else x != y if op == 0x33
                    else x < y if op == 0x34 else x >= y
                    if op == 0x35 else x > y if op == 0x36
                    else x <= y)
            if take: nxt = pc + off
        elif 0x38 <= op <= 0x3d:
            off = struct.unpack_from(
                "<h", struct.pack("<H", insns[pc + 1]))[0]
            x = regs[aa]
            take = (not x if op == 0x38 else bool(x)
                    if op == 0x39 else x < 0 if op == 0x3a
                    else x >= 0 if op == 0x3b else x > 0
                    if op == 0x3c else x <= 0)
            if take: nxt = pc + off
        elif op in (0x52, 0x59):  # iget / iput (counter field)
            if op == 0x52: regs[a] = 0
        elif 0x6e <= op <= 0x78:  # invoke*: modelled results
            cls, mname = dex.methods[insns[pc + 1]]
            result = {"inc": 1, "stat": 9}.get(mname, 0)
        elif op == 0x90:  # add-int
            regs[aa] = regs[insns[pc + 1] & 0xff] + \
                regs[(insns[pc + 1] >> 8) & 0xff]
        elif 0xd8:  # add-int/lit8
            v = insns[pc + 1] >> 8
            if v & 0x80: v -= 256
            regs[aa] = regs[insns[pc + 1] & 0xff] + v
        else:
            raise AssertionError(
                "unmodelled opcode %#04x at pc %d" % (op, pc))
        pc = nxt

path = sys.argv[1]
z = zipfile.ZipFile(path)
dex = Dex(z.read("classes.dex"))
defined = dex.defined()
for name in ("甲", "乙", "丙", "丁", "己", "测", "inc", "stat"):
    assert name in defined and defined[name][1], \
        ("method missing or codeless (placeholder?)", name)

NULL, INT, FLOAT, STR = None, ("Integer", 5), ("Float", 1), \
    ("String", "s")
cases = {
    # instanceof Integer && != null
    "甲": [(NULL, 0), (INT, 1), (STR, 0)],
    # != null
    "乙": [(NULL, 0), (INT, 1), (STR, 1)],
    # == null
    "丙": [(NULL, 1), (INT, 0), (STR, 0)],
    # == null || instanceof Float
    "丁": [(NULL, 1), (FLOAT, 1), (INT, 0), (STR, 0)],
}
for name, table in cases.items():
    code = defined[name][1]
    for arg, want in table:
        got, _ = simulate(dex, code, [("this",), arg])
        assert got == want, (name, arg, got, want)
# Exact reported shape: context != null && appContext == null
code = defined["己"][1]
for a, b, want in [(NULL, NULL, 0), (STR, NULL, 1),
                   (STR, INT, 0), (NULL, INT, 0)]:
    got, _ = simulate(dex, code, [("this",), a, b])
    assert got == want, ("己", a, b, got, want)
print("compound/reference conditions simulate correctly")

# Synchronized member methods: declared-synchronized, never
# bare ACC_SYNCHRONIZED, monitor pair balanced; static locks
# the declaring Class object, instance locks this.
for name, want_lock in (("inc", ("this",)),
                        ("stat", None)):
    access, code = defined[name]
    assert not (access & 0x0020), \
        (name, "bare ACC_SYNCHRONIZED", hex(access))
    assert access & 0x20000, \
        (name, "missing ACC_DECLARED_SYNCHRONIZED", hex(access))
    args = [("this",)] if name == "inc" else []
    _, monitors = simulate(dex, code, args)
    enters = [m for m in monitors if m[0] == "enter"]
    exits = [m for m in monitors if m[0] == "exit"]
    assert len(enters) == 1 and len(exits) == 1, \
        (name, "monitor pair", monitors)
    assert enters[0][1] == exits[0][1], (name, monitors)
    if want_lock is not None:
        assert enters[0][1] == want_lock, (name, monitors)
    else:
        assert isinstance(enters[0][1], tuple) and \
            enters[0][1][0] == "Class", (name, monitors)
print("synchronized methods desugared (declared + monitor pair)")

# synchronized (String.class) and synchronized (String):
# both materialise const-class and balance monitors; the
# bare-type form must degrade, not placeholder.
access, code = defined["测"]
got, monitors = simulate(dex, code, [("this",)])
assert got == 1 + 9 + 1 + 2, ("测", got)
enters = [m[1] for m in monitors if m[0] == "enter"]
exits = [m[1] for m in monitors if m[0] == "exit"]
assert enters == [("Class", "Ljava/lang/String;")] * 2, monitors
assert exits == enters, monitors
print("synchronized (Class) lock forms degrade with monitor pair")
PYEOF

build_probe() {
    bin=$1; out=$2; log=$3
    "$bin" build-t-apk --carrier activity \
        --package com.example.synccond --no-cache \
        "$WORK/main.t" -o "$out" >"$log" 2>&1
}

build_probe "$ASTER" "$WORK/new.apk" "$WORK/new.log" \
    || { cat "$WORK/new.log" >&2; fail "probe build (new)"; }
grep -q "@code block leaves degraded 6/6" "$WORK/new.log" \
    || { cat "$WORK/new.log" >&2; \
         fail "probe @code leaves not 6/6 degraded"; }
python3 "$WORK/sim.py" "$WORK/new.apk" \
    || fail "probe simulation (new)"
pass "compound condition + synchronized(Class) simulation (new-pass)"
"$ASTER" verify-t-apk "$WORK/new.apk" >"$WORK/verify.out" 2>&1 \
    || { cat "$WORK/verify.out" >&2; fail "verify-t-apk (new)"; }
pass "verify-t-apk (new-pass)"

if [ -n "${ASTER_OLD:-}" ]; then
    if build_probe "$ASTER_OLD" "$WORK/old.apk" "$WORK/old.log"; then
        if python3 "$WORK/sim.py" "$WORK/old.apk" \
                >"$WORK/old-sim.out" 2>&1; then
            fail "probe simulation unexpectedly passes on old binary"
        fi
        pass "probe simulation fails on old binary (old-fail)"
        if "$ASTER" verify-t-apk "$WORK/old.apk" \
                >"$WORK/old-verify.out" 2>&1; then
            fail "new verifier unexpectedly passes old package"
        fi
        grep -q "bare ACC_SYNCHRONIZED" "$WORK/old-verify.out" \
            || { cat "$WORK/old-verify.out" >&2; \
                 fail "old package failure not named synchronized"; }
        pass "new verifier rejects old package by name (old-fail)"
    else
        pass "probe build fails on old binary (old-fail)"
    fi
fi
echo "check-t-code-sync-cond: all PASS"
