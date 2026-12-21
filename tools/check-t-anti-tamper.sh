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
# and ships none of the encoded shapes. The probe carries
# the back-key handler and the checker asserts its Toast
# string ships in the .so: on 2026-12-19 the phone verdict
# packages were built from the size probe without the
# handler, so the back Toast could never appear and the
# encoding was wrongly blamed; a differential check below
# (plain vs encoded, canonicalised from the shipped bytes
# and mapping alone) proves the transforms preserve every
# function's semantics, branch targets and data pointers.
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
	事件 启动窗口:返回键被按下()
		弹出提示([[返回]], 真)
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
# The back-key handler's Toast string must ship standalone
# in the .so (a package built from a probe without the
# handler fails here -- the 2026-12-19 phone-verdict mixup).
assert b'\x00' + '返回'.encode('utf-8') + b'\x00' in b, \
    'back Toast string missing from .so'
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

cat > "$WORK/diff.py" <<'PYEOF'
# Differential equivalence, plain vs encoded, derived only
# from the shipped APK bytes and the two mapping files:
# every function canonicalises to the same token stream
# (equivalent encodings folded back, XOR restores removed
# and immediates un-complemented, branch targets named by
# function + canonical word index, ADRP pairs named by the
# global/section they address, PLT calls named by stub
# rank), .rodata and the DEX are byte-identical, and every
# changed .data pointer slot still names the same function.
import re, struct, sys, zipfile

def load(apk, mapping):
    z = zipfile.ZipFile(apk)
    so = z.read([n for n in z.namelist() if n.endswith('.so')][0])
    fns, sec, glob = {}, {}, {}
    for line in open(mapping, encoding='utf-8'):
        m = re.match(r'function (\S+) final=([0-9a-f]+) size=([0-9a-f]+)', line)
        if m: fns[m.group(1)] = (int(m.group(2), 16), int(m.group(3), 16))
        m = re.match(r'global (\S+) kind=(\d) final=([0-9a-f]+) size=([0-9a-f]+)', line)
        if m: glob[m.group(1)] = (int(m.group(2)), int(m.group(3), 16), int(m.group(4), 16))
        m = re.match(r'section (\S+) vaddr=([0-9a-f]+) size=([0-9a-f]+)', line)
        if m: sec[m.group(1)] = (int(m.group(2), 16), int(m.group(3), 16))
    return z, so, fns, sec, glob

def sext(v, b): return v - (1 << b) if v >> (b - 1) else v

class Img:
    def __init__(s, apk, mapping, encoded):
        s.z, s.so, s.fns, s.sec, s.glob = load(apk, mapping)
        s.encoded = encoded
        s.starts = {}
        for k, (o, sz) in s.fns.items(): s.starts.setdefault(o, k)
        s.ranges = sorted((o, o + sz, k) for k, (o, sz) in s.fns.items())
        # PLT stub rank: BL targets past .text, in address order.
        ext = set()
        tv, ts = s.sec['.text']
        for o, sz in s.fns.values():
            for j, w in enumerate(struct.unpack_from(
                    '<%dI' % (sz // 4), s.so, tv + o)):
                if (w >> 26) == 0x25:
                    t = o + j * 4 + sext(w & 0x3ffffff, 26) * 4
                    if t >= ts: ext.add(t)
        s.ext_rank = {t: i for i, t in enumerate(sorted(ext))}
    def addr_ident(s, addr):
        tv, ts = s.sec['.text']
        if tv <= addr < tv + ts:
            off = addr - tv
            if off in s.starts: return ('fn', s.starts[off])
            for a, b, k in s.ranges:
                if a <= off < b: return ('fn+off', k, off - a)
            return ('text', off)
        for name in ('.rodata', '.data', '.bss'):
            v, sz = s.sec[name]
            if v <= addr < v + sz:
                off = addr - v
                if name in ('.data', '.bss'):
                    kind = 1 if name == '.data' else 2
                    for g, (gk, go, gs) in s.glob.items():
                        if gk == kind and go <= off < go + gs:
                            return ('global', g, off - go)
                    for g, (gk, go, gs) in s.glob.items():
                        if gk == kind and gs and off == go + gs:
                            return ('global-end', g)
                return (name, off)
        # The GOT/dynamic/TLSDESC-descriptor area between
        # .data and .bss is not named in the mapping; its
        # slots keep their order across plain/encoded (layout
        # rotation moves globals, not GOT slots), so identity
        # is the offset from .data's end. Absolute addresses
        # shift by a page when .text growth crosses a page
        # boundary in one mode only (exposed 2026-12-21 when
        # the pair-fusion imm7 fix unfused >504 stores).
        dv, dsz = s.sec['.data']
        if dv + dsz <= addr < s.sec['.bss'][0]:
            return ('post-data', addr - (dv + dsz))
        return ('abs', addr)
    def canon_fn(s, name):
        off0, sz = s.fns[name]
        words = list(struct.unpack_from('<%dI' % (sz // 4), s.so,
                                        s.sec['.text'][0] + off0))
        xor_at = set()
        if s.encoded:
            for j, w in enumerate(words[:-1]):
                if (w & 0xffe00000) in (0x52800000, 0xd2800000):
                    rd = w & 31
                    if words[j + 1] in (0xd2403c00 | (rd << 5) | rd,
                                        0x52003c00 | (rd << 5) | rd):
                        xor_at.add(j)
        raw2canon, ci = {}, 0
        for j in range(len(words)):
            if j - 1 in xor_at:
                raw2canon[j] = ci - 1
                continue
            raw2canon[j] = ci; ci += 1
        def branch_ident(t):
            if t >= s.sec['.text'][1]:
                return ('plt', s.ext_rank.get(t, t))
            if t in s.starts: return (s.starts[t], 0)
            for a, b, k in s.ranges:
                if a <= t < b:
                    if k == name:
                        return (k, raw2canon.get((t - off0) // 4, '?'))
                    return (k, t - a)
                if t == b: return (k, 'end')
            return ('plt', s.ext_rank.get(t, t))
        out, i = [], 0
        while i < len(words):
            w, off = words[i], off0 + i * 4
            if i in xor_at:
                imm = ((w >> 5) & 0xffff) ^ 0xffff
                out.append(s.canon_word((w & ~0x1fffe0) | (imm << 5),
                                        off, branch_ident))
                i += 2; continue
            if (w & 0x9f000000) == 0x90000000 and i + 1 < len(words):
                imm21 = ((w >> 5) & 0x7ffff) << 2 | ((w >> 29) & 3)
                page = ((s.sec['.text'][0] + off) & ~0xfff) + \
                    sext(imm21, 21) * 4096
                rd, nw = w & 31, words[i + 1]
                if (nw & 0xffc00000) == 0x91000000 and ((nw >> 5) & 31) == rd:
                    out.append(('ADRP+ADD', nw & 31,
                                s.addr_ident(page + ((nw >> 10) & 0xfff))))
                    i += 2; continue
                scale = {0xf9:8, 0xb9:4, 0x39:1, 0x79:2,
                         0xfd:8, 0xbd:4, 0x3d:1, 0x7d:2}.get(nw >> 24)
                if scale and ((nw >> 5) & 31) == rd:
                    addr = page + ((nw >> 10) & 0xfff) * scale
                    out.append(('ADRP+MEM', nw >> 24, nw & 31,
                                s.addr_ident(addr)))
                    i += 2; continue
            out.append(s.canon_word(w, off, branch_ident)); i += 1
        return out
    def canon_word(s, w, off, branch_ident):
        if (w >> 26) in (0x05, 0x25):
            return ('B' if (w >> 26) == 0x05 else 'BL',
                    branch_ident(off + sext(w & 0x3ffffff, 26) * 4))
        if (w >> 24) == 0x54 and not (w & 0x10):
            return ('B.cond', w & 0xf,
                    branch_ident(off + sext((w >> 5) & 0x7ffff, 19) * 4))
        if ((w >> 24) & 0x7e) == 0x34:
            return ('CB', w >> 24, w & 31,
                    branch_ident(off + sext((w >> 5) & 0x7ffff, 19) * 4))
        if ((w >> 24) & 0x7e) == 0x36:
            return ('TB', w >> 24, (w >> 19) & 31, w & 31,
                    branch_ident(off + sext((w >> 5) & 0x3fff, 14) * 4))
        if (w & 0x9f000000) == 0x90000000:
            imm21 = ((w >> 5) & 0x7ffff) << 2 | ((w >> 29) & 3)
            page = ((s.sec['.text'][0] + off) & ~0xfff) + \
                sext(imm21, 21) * 4096
            return ('ADRP-solo', w & 31, page)
        if (w & 0x1f000000) == 0x10000000:
            imm21 = ((w >> 5) & 0x7ffff) << 2 | ((w >> 29) & 3)
            return ('ADR', w & 31, branch_ident(off + sext(imm21, 21)))
        for base, scale, scaled in (
                (0xf8000000,8,0xf9000000),(0xb8000000,4,0xb9000000),
                (0x38000000,1,0x39000000),(0x78000000,2,0x79000000),
                (0xbc000000,4,0xbd000000),(0xfc000000,8,0xfd000000)):
            if (w & 0xffe00c00) == base:
                imm9 = sext((w >> 12) & 0x1ff, 9)
                if imm9 >= 0 and imm9 % scale == 0:
                    return scaled | ((imm9 // scale) << 10) | (w & 0x3ff)
                return ('STUR-neg', w)
        if (w & 0xffc00000) in (0x91000000, 0x11000000) and \
           ((w >> 10) & 0xfff) == 0:
            sf, rm, rd = w >> 31, (w >> 5) & 31, w & 31
            return (0xaa0003e0 if sf else 0x2a0003e0) | (rm << 16) | rd
        if (w & 0xffe0fc00) in (0xca000000, 0x4a000000) and \
           ((w >> 16) & 31) == 31:
            sf, rm, rd = w >> 31, (w >> 5) & 31, w & 31
            return (0xaa0003e0 if sf else 0x2a0003e0) | (rm << 16) | rd
        if (w & 0xff800000) in (0xa8000000,0xa8400000,0x28000000,
                0x28400000,0x6c000000,0x6c400000,0x2c000000,
                0x2c400000,0xac000000,0xac400000):
            return w | 0x01000000
        if (w & 0xffe00000) == 0xd2800000:
            return w & 0x7fffffff
        return w

plain = Img(sys.argv[1], sys.argv[2], False)
enc = Img(sys.argv[3], sys.argv[4], True)
assert set(plain.fns) == set(enc.fns), 'function sets differ'
bad = []
for name in sorted(plain.fns):
    if plain.canon_fn(name) != enc.canon_fn(name):
        bad.append(name)
assert not bad, 'canonical streams differ: %s' % bad[:8]
for part in ('classes.dex', 'AndroidManifest.xml'):
    assert plain.z.read(part) == enc.z.read(part), part + ' differs'
pv, ps = plain.sec['.rodata']; av, asz = enc.sec['.rodata']
assert plain.so[pv:pv+ps] == enc.so[av:av+asz], '.rodata differs'
slots = 0
for g, (kind, po, psz) in plain.glob.items():
    if kind != 1 or psz % 8: continue
    ao = enc.glob[g][1]
    for i in range(0, psz, 8):
        pval, = struct.unpack_from('<Q', plain.so,
                                   plain.sec['.data'][0] + po + i)
        aval, = struct.unpack_from('<Q', enc.so,
                                   enc.sec['.data'][0] + ao + i)
        if pval == aval: continue
        slots += 1
        assert plain.addr_ident(pval) == enc.addr_ident(aval), \
            ('data pointer identity', g, i, hex(pval), hex(aval))
print('differential equivalence OK: %d functions, %d moved '
      'pointer slots' % (len(plain.fns), slots))
PYEOF

# Differential equivalence plain vs encoded, both carriers.
build "$ASTER" native "$WORK/cache-plain-native" \
    "$WORK/plain-native.apk" "$WORK/plain-native.log" \
    --no-anti-tamper
for carrier in activity native; do
    _plain="$WORK/plain.apk"
    [ "$carrier" = native ] && _plain="$WORK/plain-native.apk"
    python3 "$WORK/diff.py" "$_plain" "$_plain.mapping" \
        "$WORK/release-$carrier.apk" \
        "$WORK/release-$carrier.apk.mapping" \
        || fail "differential equivalence $carrier"
done
pass "plain vs encoded differential equivalence, both carriers"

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
