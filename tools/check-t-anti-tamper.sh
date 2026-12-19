#!/bin/sh
# Anti-tamper encoding (2026-12-19): formal (release)
# build-t-apk packages carry equivalent instruction
# encodings (scaled store -> STUR, MOV reg -> ADD reg,#0,
# STP/LDP -> STNP/LDNP, MOVZ W -> MOVZ X; RET stays RET --
# BR into a BTI-guarded caller faults, phone-measured
# 2026-12-19), XOR-encoded
# immediates restored at run time (MOVZ imm^0xffff + EOR
# #0xffff), and a rotated function/data layout. Debug
# packages (--debuggable) keep the plain encoding. Both
# modes write the mapping side file (original vs final
# offsets) for crash localisation; the mapping is not
# packaged. The checker below is independent of the
# emitter: it parses the shipped APK/.so ELF bytes and the
# mapping text and asserts the shapes, the counts, the
# layout rank changes and the mapping completeness.
# Old-fail: ASTER_OLD (pre-change binary) writes no mapping
# and ships none of the encoded shapes.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO"
ASTER=${ASTER:-$REPO/build/aster}
mkdir -p "$REPO/build"
WORK=$(mktemp -d "$REPO/build/check-t-anti-tamper.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
if [ ! -x "$ASTER" ]; then
    echo "FAIL: $ASTER missing (build the aster target first)" >&2
    exit 1
fi
pass() { echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

cat > "$WORK/probe.t" <<'EOF'
类 启动窗口 : 窗口
	事件 启动窗口:创建完毕()
		弹出提示([[你好，结绳！]], 真)
	结束 事件
结束 类
EOF
mkdir -p "$WORK/keys"
STDLIB79=$(find "$REPO/stdlib-t" -name '*.t' | sort)
build() { # build <bin> <carrier> <cache-dir> <out.apk> <log> [extra...]
    _bin=$1; _carrier=$2; _cache=$3; _out=$4; _log=$5; shift 5
    ASTER_KEY_DIR="$WORK/keys" "$_bin" build-t-apk \
        --carrier "$_carrier" "$@" \
        --placeholder-externals \
        --runtime-dir "$REPO/src/runtime" \
        --cache-dir "$_cache" \
        --package com.example.slim6probe --label slim6probe \
        --so-name slim6probe $STDLIB79 "$WORK/probe.t" \
        -o "$_out" > "$_log" 2>&1 \
        || { cat "$_log"; fail "build $_out"; }
}
sha() { sha256sum "$1" | cut -d' ' -f1; }

cat > "$WORK/check.py" <<'PYEOF'
import struct, sys, zipfile

def load(apk):
    z = zipfile.ZipFile(apk)
    names = z.namelist()
    so_name = [n for n in names if n.endswith('.so')][0]
    b = z.read(so_name)
    assert b[:4] == b'\x7fELF', 'not ELF'
    shoff, = struct.unpack_from('<Q', b, 0x28)
    shnum, shstrndx = struct.unpack_from('<HH', b, 60)
    secs = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i * 64)
            for i in range(shnum)]
    shstr = secs[shstrndx]
    def nm(n):
        e = b.index(b'\0', shstr[4] + n)
        return b[shstr[4] + n:e].decode()
    sec = {}
    for s in secs:
        sec[nm(s[0])] = s
    text = sec['.text']
    words = struct.unpack_from('<%dI' % (text[5] // 4), b, text[4])
    return z, names, b, sec, words

def shapes(words):
    c = dict(stur=0, mov_equiv=0, br_x30=0, ret=0, pair_nt=0,
             pair_signed=0, eor_ffff=0, mov_reg=0)
    for w in words:
        if (w & 0x3b000000) == 0x38000000 and ((w >> 22) & 3) == 0:
            c['stur'] += 1
        if (w & 0xffc00000) in (0x91000000, 0x11000000,
                                0xd1000000, 0x51000000) and \
           ((w >> 10) & 0xfff) == 0 and \
           ((w >> 5) & 31) != 31 and (w & 31) != 31:
            c['mov_equiv'] += 1
        if (w & 0xfffffc00) in (0xca1f0000, 0x4a1f0000):
            c['mov_equiv'] += 1
        if (w & 0xffe0ffe0) in (0xaa0003e0, 0x2a0003e0):
            c['mov_reg'] += 1
        if w == 0xd61f03c0:
            c['br_x30'] += 1
        if (w & 0xfffffc1f) == 0xd65f0000:
            c['ret'] += 1
        if (w & 0xffc00000) in (0xa8000000, 0xa8400000, 0x28000000,
                                0x28400000, 0x6c000000, 0x6c400000,
                                0x2c000000, 0x2c400000, 0xac000000,
                                0xac400000):
            c['pair_nt'] += 1
        if (w & 0xffc00000) in (0xa9000000, 0xa9400000, 0x29000000,
                                0x29400000, 0x6d000000, 0x6d400000,
                                0x2d000000, 0x2d400000, 0xad000000,
                                0xad400000):
            c['pair_signed'] += 1
        if (w & 0xfffffc00) in (0x52003c00, 0xd2403c00) and \
           ((w >> 5) & 31) == (w & 31):
            c['eor_ffff'] += 1
    return c

def parse_mapping(path):
    hdr = {}
    funcs = []
    globs = []
    for line in open(path, encoding='utf-8'):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        parts = line.split(' ')
        if parts[0] == 'function':
            kv = dict(p.split('=', 1) for p in parts[2:])
            funcs.append((parts[1], int(kv['final'], 16),
                          int(kv['size'], 16),
                          int(kv['original'], 16)))
        elif parts[0] == 'global':
            kv = dict(p.split('=', 1) for p in parts[2:])
            globs.append((parts[1], int(kv['kind']),
                          int(kv['final'], 16),
                          int(kv['size'], 16),
                          int(kv['original'], 16)))
        elif parts[0] == 'counts':
            hdr['counts'] = dict(p.split('=', 1) for p in parts[1:])
        elif parts[0] == 'section':
            kv = dict(p.split('=', 1) for p in parts[2:])
            hdr['section ' + parts[1]] = kv
        else:
            hdr[parts[0]] = parts[1] if len(parts) > 1 else ''
    return hdr, funcs, globs

mode, apk, mapping = sys.argv[1], sys.argv[2], sys.argv[3]
z, names, b, sec, words = load(apk)
c = shapes(words)
print(mode, c)
# Signing stays v1+v2+v3 in both modes.
assert any(n.startswith('META-INF/') and n.endswith(('.SF',))
           for n in names), names
raw = open(apk, 'rb').read()
assert b'APK Sig Block 42' in raw, 'no signing block'
if mode == 'old':
    assert c['stur'] == 0 and c['eor_ffff'] == 0 and \
        c['br_x30'] == 0 and c['pair_nt'] == 0 and \
        c['mov_equiv'] <= 8, c
    print('old shapes absent')
    sys.exit(0)
hdr, funcs, globs = parse_mapping(mapping)
text_size = sec['.text'][5]
assert int(hdr['section .text']['size'], 16) == text_size
assert len(funcs) > 100, len(funcs)
assert len(globs) > 50, len(globs)
names_seen = [f[0] for f in funcs]
assert len(names_seen) == len(set(names_seen)), 'dup function lines'
for name, final, size, orig in funcs:
    assert final + size <= text_size, (name, final, size, text_size)
    assert final % 4 == 0 and size % 4 == 0, name
# Rank order: original vs final, over functions whose
# final offset is unique (identical-code folding shares a
# canonical offset, which is not a layout move).
from collections import Counter
final_counts = Counter(f[1] for f in funcs)
uniq = [f for f in funcs if final_counts[f[1]] == 1
        and f[0] != '__aster_init_end']
by_orig = [f[0] for f in sorted(uniq, key=lambda f: (f[3], f[0]))]
by_final = [f[0] for f in sorted(uniq, key=lambda f: (f[1], f[0]))]
rank_changed = sum(1 for a, bb in zip(by_orig, by_final) if a != bb)
counts = {k: int(v) for k, v in hdr['counts'].items()}
print('mapping', hdr.get('mode'), hdr.get('anti-tamper'),
      'funcs', len(funcs), 'globs', len(globs),
      'rank-changed', rank_changed, counts)
if mode == 'release':
    assert hdr['mode'] == 'release' and hdr['anti-tamper'] == 'on'
    assert c['stur'] > 100, c
    assert c['mov_equiv'] > 100, c
    assert c['mov_reg'] == 0, c
    assert c['br_x30'] == 0 and c['ret'] > 100, c
    assert c['pair_nt'] > 100 and c['pair_signed'] == 0, c
    assert c['eor_ffff'] > 0, c
    assert c['eor_ffff'] == counts['xor'], (c, counts)
    assert c['stur'] == counts['stur'], (c, counts)
    # One pre-existing ADD #0 in the plain image is not a
    # rewrite; allow a small constant slack.
    assert counts['mov'] <= c['mov_equiv'] <= counts['mov'] + 8, \
        (c, counts)
    assert c['pair_nt'] == counts['pair'], (c, counts)
    assert counts['movz'] > 100, counts
    assert counts['equiv'] == counts['stur'] + counts['mov'] + \
        counts['pair'] + counts['movz'], counts
    assert rank_changed > len(uniq) // 2, rank_changed
    assert counts['layout-moved'] > len(funcs) // 2, counts
elif mode == 'debug':
    assert hdr['mode'] == 'debug' and hdr['anti-tamper'] == 'off'
    assert c['stur'] == 0 and c['eor_ffff'] == 0 and \
        c['br_x30'] == 0 and c['pair_nt'] == 0 and \
        c['mov_equiv'] <= 8, c
    assert c['ret'] > 100 and c['pair_signed'] > 100, c
    assert counts['equiv'] == 0 and counts['movz'] == 0 and \
        counts['xor'] == 0 and \
        counts['layout-moved'] == 0, counts
    assert rank_changed == 0, rank_changed
else:
    raise SystemExit('unknown mode ' + mode)
print('OK', mode)
PYEOF

# Formal packages, both carriers.
for carrier in activity native; do
    build "$ASTER" "$carrier" "$WORK/cache-$carrier" \
        "$WORK/release-$carrier.apk" "$WORK/release-$carrier.log"
    grep -q "anti-tamper on" "$WORK/release-$carrier.log" \
        || { cat "$WORK/release-$carrier.log"; \
             fail "release $carrier log lacks anti-tamper on"; }
    [ -f "$WORK/release-$carrier.apk.mapping" ] \
        || fail "release $carrier mapping missing"
    python3 "$WORK/check.py" release \
        "$WORK/release-$carrier.apk" \
        "$WORK/release-$carrier.apk.mapping" \
        || fail "release $carrier shape/mapping check"
    "$ASTER" verify-t-apk "$WORK/release-$carrier.apk" \
        > "$WORK/release-$carrier-verify.log" 2>&1 \
        || { cat "$WORK/release-$carrier-verify.log"; \
             fail "release $carrier verify"; }
done
pass "formal packages: encoded shapes + mapping, both carriers"

# Hot rebuild: byte-identical APK and mapping.
build "$ASTER" activity "$WORK/cache-activity" \
    "$WORK/release-hot.apk" "$WORK/release-hot.log"
[ "$(sha "$WORK/release-hot.apk")" = \
  "$(sha "$WORK/release-activity.apk")" ] \
    || fail "hot release APK differs from cold"
cmp -s "$WORK/release-hot.apk.mapping" \
    "$WORK/release-activity.apk.mapping" \
    || fail "hot mapping differs from cold"
pass "hot rebuild byte-identical (APK + mapping)"

# Debug package sharing the formal cache dir must not
# cross-serve the encoded image.
build "$ASTER" activity "$WORK/cache-activity" \
    "$WORK/debug.apk" "$WORK/debug.log" --debuggable
grep -q "anti-tamper off" "$WORK/debug.log" \
    || { cat "$WORK/debug.log"; fail "debug log lacks anti-tamper off"; }
python3 "$WORK/check.py" debug "$WORK/debug.apk" \
    "$WORK/debug.apk.mapping" || fail "debug shape/mapping check"
"$ASTER" verify-t-apk "$WORK/debug.apk" \
    > "$WORK/debug-verify.log" 2>&1 \
    || { cat "$WORK/debug-verify.log"; fail "debug verify"; }
pass "debug package: plain encoding + mapping, no cache cross-serve"

# Size guard: zero increment -- the encoded formal
# package must not exceed the plain formal package.
build "$ASTER" activity "$WORK/cache-plain" \
    "$WORK/plain.apk" "$WORK/plain.log" --no-anti-tamper
rel_size=$(wc -c < "$WORK/release-activity.apk")
plain_size=$(wc -c < "$WORK/plain.apk")
echo "release $rel_size plain $plain_size"
[ "$rel_size" -le "$plain_size" ] \
    || fail "release package grew ($plain_size -> $rel_size)"
pass "release size not above plain (zero increment)"

if [ -n "${ASTER_OLD:-}" ]; then
    build "$ASTER_OLD" activity "$WORK/cache-old" \
        "$WORK/old.apk" "$WORK/old.log"
    [ ! -f "$WORK/old.apk.mapping" ] \
        || fail "old binary unexpectedly wrote a mapping"
    python3 "$WORK/check.py" old "$WORK/old.apk" /dev/null \
        || fail "old package already carries encoded shapes"
    pass "old binary: no mapping, no encoded shapes (old-fail)"
fi

echo "ALL PASS: check-t-anti-tamper"
