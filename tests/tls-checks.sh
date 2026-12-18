#!/bin/sh
# v0.23.52-dev structural + behavioral checks for thread-local storage (`tls`).
#
# There are two models this round, and the split is the whole point:
#
#   * a STATIC image (build-elf / build-pie / link-obj / link-pie) owns one
#     PT_TLS block for the process. main's entry stub points TPIDR_EL0 at its
#     base (ADRP/ADD __aster_tls_block -> MSR TPIDR_EL0), so an access is
#     LOCAL-EXEC: `MRS X16,TPIDR_EL0` then `ADD X16,X16,X17`, where X17 holds a
#     link-time constant the linker fills into a MOVZ/MOVK pair (kRelTlsOff).
#
#   * a SHARED OBJECT (build-so / link-so) has no base of its own — the loader
#     decides where this module's block sits. So an access is TLSDESC (the
#     P5 device rounds 1-3 settlement, 2026-12-11/12): ADRP/ADD form the
#     address of a 16-byte descriptor pair {resolver, arg} in X0, `LDR X1,[X0]`
#     loads the loader's resolver, `BLR X1` calls it, and `MRS X16,TPIDR_EL0` /
#     `ADD X16,X16,X0` adds its TP-relative answer. One R_AARCH64_TLSDESC
#     (1031) per variable fills the descriptor at load time; it references the
#     variable's defined STT_TLS .dynsym entry (st_value = block offset) with
#     addend 0 — the form NDK clang emits for arm64. The two earlier forms are
#     dead and must stay dead: initial-exec (one GOT slot + R_AARCH64_TLS_
#     TPREL64 1030, STN_UNDEF, addend = block offset) is refused by bionic
#     dlopen outright, and trad global-dynamic (DTPMOD64 1028 / DTPREL64 1029
#     + __tls_get_addr) returned a small integer instead of an address on the
#     SDK 36 device. Layer 5 asserts no 1028/1029/1030 survives; layer 9c
#     proves the old IE form still FAILS these assertions (old-fail/new-pass,
#     kept permanently).
#
# The block is two sections now, not one: non-zero initializers go in .tdata
# (SHT_PROGBITS), zero-initialized ones in .tbss (SHT_NOBITS), and .tbss starts
# at the first block-aligned offset past .tdata — the .data/.bss split applied
# to the per-thread block, which is what GNU ld does. PT_TLS reports
# p_filesz = .tdata and p_memsz = the whole block; the difference is .tbss, and
# a loader zeroes it per thread. There is **no compile-time cap** on the block
# size: under TLSDESC the loader (glibc and bionic alike) allocates a dlopen'd
# module's block dynamically per thread, so no static-TLS surplus bounds it —
# a fixed surplus constant would only reject modules that load fine.
#
# `tls` is a *context keyword* — only special at the start of a top-level
# declaration — so it stays a usable identifier elsewhere and is absent from the
# reserved-word list. The reserved-word count is 31: v0.23.61-dev added `enum`,
# v0.23.67-dev added `type` and `const`, v0.23.68-dev added `void` (a
# return-slot keyword), and v0.23.69-dev added `char` — see
# docs/language-reference.md §2.
#
# Layers (the project 9-layer shape): strict build, source guards, parse
# acceptance, static-image ELF structure, the two access models' relocations,
# independent readers, the rejection matrix, qemu self-checks plus a dlopen
# witness from three threads (scalars AND tls arrays), and mutations that prove
# the suite can still fail.
set -eu
cd "$(dirname "$0")/.."
. tests/lib/tools.sh
OUT=${OUT:-tmp-tls-checks}
mkdir -p "$OUT"; trap 'rm -rf "$OUT"' EXIT HUP INT TERM
RUNNER=${RUNNER:-tests/run-aarch64.sh}
# The dlopen witness needs a C compiler that emits AArch64 for the *target*,
# not the host: the host program is executed through RUNNER.
if [ -n "${HOSTCC:-}" ]; then :
elif command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then HOSTCC=aarch64-linux-gnu-gcc
else HOSTCC=cc; fi
if [ -n "${OBJDUMP:-}" ]; then :
elif command -v aarch64-linux-gnu-objdump >/dev/null 2>&1; then OBJDUMP=aarch64-linux-gnu-objdump
else OBJDUMP=objdump; fi
fail(){ echo "FAIL: $*" >&2; exit 1; }

# ---------------------------------------------------------------- 1. strict build
printf '%s\n' '[1/9] Strictly build Aster compiler'
# The compiler is multi-file since the P1 module split; the source list is the
# README build command's. Objects are kept so the layer-9 mutations relink
# against them and only recompile the one mutated TU.
ASTER_SRCS='src/aster.cpp src/common/common.cpp src/common/ast.cpp
src/lexer/cn_lexer.cpp src/parser/cn_parser.cpp src/parser/cn_formatter.cpp
src/sema/sema.cpp src/backend-aarch64/linker.cpp src/packaging/packaging.cpp
src/cli/cli.cpp src/ir/ir.cpp src/ir/t_lowering.cpp
src/parser/t_frontend/t_lexer.cpp src/parser/t_frontend/t_code_a.cpp
src/parser/t_frontend/t_parser.cpp src/parser/t_frontend/t_frontend.cpp
src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp
src/backend-dex/carrier.cpp src/backend-dex/peer.cpp
src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp
src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp
src/binding/class_file.cpp src/binding/archive.cpp
src/binding/binding_table.cpp src/binding/d8_convert.cpp
src/binding/sha256.cpp src/manifest/xml.cpp src/manifest/axml.cpp
src/manifest/manifest.cpp src/manifest/aar_manifest.cpp
src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp'
mkdir -p "$OUT/obj"
OBJS=''
for src in $ASTER_SRCS; do
    obj="$OUT/obj/$(echo "$src" | tr / _).o"
    ${CXX:-c++} -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -Isrc -c "$src" -o "$obj"
    OBJS="$OBJS $obj"
done
${CXX:-c++} $OBJS -o "$OUT/aster"
A="$OUT/aster"

# ---------------------------------------------------------------- 2. source guards
printf '%s\n' '[2/9] Source guard: both access models, .tbss, PT_TLS'
# A regression that drops the `tls` context keyword, either access shape, the
# .tdata/.tbss split, or the PT_TLS segment must fail here first, before any
# behavioral check runs.
grep -qF 'if(cur().k==TK::Ident&&identIs(cur().s,"tls")){' src/parser/parser.h \
    || fail "the tls context keyword is missing from the top-level declaration parser"
grep -qF 'need(TK::Let,"expected '"'"'let'"'"' after '"'"'tls'"'"'");' src/parser/parser.h \
    || fail "tls no longer requires a following let"
# kRelTlsOff must be 4096 — the internal relocation type. 1024 collides with the
# ELF-standard R_AARCH64_COPY and made readelf mislabel the fill.
grep -qF 'inline constexpr uint32_t kRelTlsOff=4096;' src/backend-aarch64/codegen.h \
    || fail "kRelTlsOff is not 4096 (a collision with R_AARCH64_COPY crept back in)"
# Local-exec: MRS X16,TPIDR_EL0 (0xd53bd050) then ADD X16,X16,X17.
grep -qF 'emit(0xd53bd050u);' src/backend-aarch64/codegen.h \
    || fail "the TPIDR_EL0 read (MRS X16,TPIDR_EL0) is missing from a TLS access"
grep -qF 'emit(0x8b110210u);' src/backend-aarch64/codegen.h \
    || fail "the local-exec ADD X16,X16,X17 is missing"
# The entry stub: ADRP X17,__aster_tls_block / ADD / MSR TPIDR_EL0,X17 (0xd51bd051).
grep -qF 'emit(0xd51bd051u);' src/backend-aarch64/codegen.h \
    || fail "the entry stub does not set TPIDR_EL0 (MSR TPIDR_EL0,X17 missing)"
grep -qF 'relocations.push_back({uint64_t(adrp)*4,"__aster_tls_block",kRelAdrp});' src/backend-aarch64/codegen.h \
    || fail "the entry stub no longer addresses __aster_tls_block"
# TLSDESC: ADRP/ADD form the descriptor address in X0 (relocated against the
# gat slot), LDR X1,[X0] loads the resolver, BLR X1 calls it, and the answer
# in X0 is added to TPIDR_EL0.
grep -qF 'relocations.push_back({uint64_t(adrp)*4,gatTlsSymbol(std::string(name)),kRelAdrp});' src/backend-aarch64/codegen.h \
    || fail "the TLSDESC descriptor ADRP is missing from the shared-object access"
grep -qF 'emit(0xf9400001u);' src/backend-aarch64/codegen.h \
    || fail "the TLSDESC LDR X1,[X0] (resolver load) is missing"
grep -qF 'emit(0xd63f0020u);' src/backend-aarch64/codegen.h \
    || fail "the TLSDESC BLR X1 (resolver call) is missing"
grep -qF 'emit(0x8b000210u);' src/backend-aarch64/codegen.h \
    || fail "the TLSDESC ADD X16,X16,X0 is missing"
grep -qF 'inline constexpr uint32_t kRelTlsDesc=1031;' src/backend-aarch64/codegen.h \
    || fail "R_AARCH64_TLSDESC (1031) is no longer a named relocation type"
# Both shared writers (build-so and link-so) emit the descriptor relocation
# against the defined STT_TLS dynsym entry with addend 0 (link-so: local
# TLS uses symbol 0 with addend = the variable offset).
[ "$(grep -c 'kRelTlsDesc;rm.addend=0;' src/backend-aarch64/linker.cpp)" = 1 ] && grep -qF 'rm.addend=tlsExported[i]?0:(int64_t)tlsGlobals[i].offset;' src/backend-aarch64/linker.cpp \
    || fail "a shared writer no longer emits R_AARCH64_TLSDESC with addend 0"
# The dead forms stay dead in the access sequence: no initial-exec
# ADRP/ADD/LDR into X17 may come back (bionic dlopen refuses IE outright).
for dead in 'emit(0x90000011u);' 'emit(0x91000231u);' 'emit(0xf9400231u);'; do
    [ "$(grep -cF "$dead" src/backend-aarch64/codegen.h)" = 0 ] \
        || fail "the initial-exec access $dead is back — bionic dlopen refuses IE TLS"
done
grep -qF 'inline constexpr uint64_t kTlsBlockAlign=16;' src/backend-aarch64/codegen.h \
    || fail "kTlsBlockAlign is not 16 — .tbss no longer starts at the block-aligned end of .tdata"
# The static writer's PT_TLS and the shared writers' PT_TLS, and the two sections.
grep -qF 'Phdr tl{};if(hasTlsSection){tl.type=7;' src/backend-aarch64/linker.cpp \
    || fail "writeElfBytes no longer emits a PT_TLS program header (type 7)"
grep -qF 'Phdr ptls{};if(hasTls){ptls.type=7;' src/backend-aarch64/linker.cpp \
    || fail "the shared-object writers no longer emit a PT_TLS program header (type 7)"
grep -qF 'e.type=1;e.flags=0x1|0x2|0x400;e.addr=tlsVaddr;' src/backend-aarch64/linker.cpp \
    || fail "the .tdata section is not SHF_WRITE|SHF_ALLOC|SHF_TLS (0x1|0x2|0x400)"
grep -qF 'e.type=8;e.flags=0x1|0x2|0x400;' src/backend-aarch64/linker.cpp \
    || fail "the .tbss section is not SHT_NOBITS with SHF_WRITE|SHF_ALLOC|SHF_TLS"
# The kRelTlsOff fill must subtract the PT_TLS base (block-relative offset).
grep -qF 'const uint32_t val=uint32_t(off);' src/backend-aarch64/linker.cpp \
    || fail "kRelTlsOff no longer fills the block-relative offset (target-tlsVaddr)"
# v0.23.65-dev: the offset used to be masked with `& 0xffffffffu`, which aliased
# a variable whose offset passed 4 GiB onto another one 4 GiB earlier in the
# block. It is refused now, so the mask must stay gone. (The witness lives in
# layout-boundary-checks.sh; this guard is what stops the mask coming back.)
grep -qF 'if(off>0xffffffffULL)' src/backend-aarch64/linker.cpp \
    || fail "kRelTlsOff no longer refuses an offset that overflows the 32-bit MOVZ/MOVK pair"
[ "$(grep -c '& 0xffffffffu)' src/backend-aarch64/linker.cpp)" = 0 ] \
    || fail "the 32-bit mask is back — a thread-local past 4 GiB would alias again"
# What a shared object still refuses: an `extern tls let`, which has no way to
# name another module's thread-local through .dynsym.
grep -qF 'is not supported in a shared object: global' src/aster.cpp \
    || fail "build-so no longer rejects an external tls global with a clear diagnostic"

# ---------------------------------------------------------------- 3. parse acceptance
printf '%s\n' '[3/9] Parse acceptance: tls globals, and tls stays a usable identifier'
cat > "$OUT/ok.ast" <<'AST'
tls let counter: i32 = 7;
tls let table: i32[4] = 0;
tls let flag: i32 = 0;
fn main() : i32 {
    let tls: i32 = 5;      // `tls` is a context keyword: still an ordinary name here
    counter = counter + tls;
    table[3] = counter;
    return counter + table[3] + flag;
}
AST
"$A" build-elf "$OUT/ok.ast" -o "$OUT/ok" >/dev/null \
    || fail "a tls global (scalar and array, initialized and not) plus a local named tls must compile"
# `tls` must still be absent from the reserved-word list: it is a context
# keyword, not a reserved word. The authoritative list is
# bootstrap/gen_lexer_names.py's KEYWORDS (the generator asserts its own length
# is 30: `enum` in v0.23.61-dev, `type`+`const` in v0.23.67-dev, `void` in
# v0.23.68-dev); `tls` must be absent from it.
python3 - <<'PY' || exit 1
import re
src = open('bootstrap/gen_lexer_names.py').read()
m = re.search(r'KEYWORDS = \[(.*?)\]', src, re.S)
entries = re.findall(r'\("([^"]+)",', m.group(1))
assert len(entries) == 35, ("reserved-word count moved", len(entries), entries)
assert 'tls' not in entries, 'tls became a reserved word — it must stay a context keyword'
print('PASS: 35 reserved words, tls absent (context keyword)')
PY

# ---------------------------------------------------------------- 4. static structure
printf '%s\n' '[4/9] Static image: PT_TLS filesz/memsz, .tdata WAT, .tbss NOBITS WAT'
# a=10 and b=20 are initialized, so they land in .tdata; `zero` is not, so it
# lands in .tbss — which starts at the first 16-byte-aligned offset past .tdata.
cat > "$OUT/split.ast" <<'AST'
tls let a: i32 = 10;
tls let b: i32 = 20;
tls let zero: i32 = 0;
fn main() : i32 {
    a = a + 5;
    b = b * 2;
    return a + b + zero;
}
AST
"$A" build-elf "$OUT/split.ast" -o "$OUT/split.elf" >/dev/null
python3 - "$OUT/split.elf" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert b[:6] == b'\x7fELF\x02\x01'
phoff = struct.unpack_from('<Q', b, 32)[0]
phentsize, phnum = struct.unpack_from('<HH', b, 54)
segs = [struct.unpack_from('<IIQQQQQQ', b, phoff + i*phentsize) for i in range(phnum)]
tls = [s for s in segs if s[0] == 7]
assert len(tls) == 1, ('expected exactly one PT_TLS segment', [hex(s[0]) for s in segs])
t = tls[0]
assert t[1] & 0x6 == 0x6, ('PT_TLS must be RW', hex(t[1]))
# 8 bytes of initializers, then .tbss to a 16-byte-aligned 0x10, so the block is 0x14.
assert t[5] == 8, ('PT_TLS filesz must be the .tdata part', t[5])
assert t[6] == 0x14, ('PT_TLS memsz must be the whole block (.tdata + .tbss)', hex(t[6]))
assert t[6] > t[5], 'a .tbss part must make memsz exceed filesz'
shoff = struct.unpack_from('<Q', b, 40)[0]
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 58)
raw = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
shstr = raw[shstrndx]; names = b[shstr[4]:shstr[4]+shstr[5]]
def nm(s): return names[s[0]:names.index(b'\0', s[0])].decode()
sec = {nm(s): s for s in raw}
td, tb = sec['.tdata'], sec['.tbss']
assert td[1] == 1, '.tdata must be SHT_PROGBITS'
assert td[2] == (0x1 | 0x2 | 0x400), ('.tdata must be WAT', hex(td[2]))
assert td[3] == t[3], ('.tdata addr must equal PT_TLS vaddr', hex(td[3]), hex(t[3]))
assert td[5] == t[5], '.tdata size must equal PT_TLS filesz'
assert tb[1] == 8, '.tbss must be SHT_NOBITS'
assert tb[2] == (0x1 | 0x2 | 0x400), ('.tbss must be WAT', hex(tb[2]))
assert tb[3] == td[3] + 0x10, ('.tbss must start at the block-aligned end of .tdata', hex(tb[3]))
assert tb[5] == 4, ('.tbss holds `zero` alone', tb[5])
blob = b[td[4]:td[4]+td[5]]
vals = struct.unpack_from('<%di' % (td[5]//4), blob, 0)
assert vals == (10, 20), ('the tls initializers are missing from .tdata', vals)
print('PASS: PT_TLS 0x8/0x14, .tdata WAT (a=10,b=20), .tbss NOBITS WAT at +0x10')
PY

# A TLS block followed by an ordinary .bss: the .bss section and its symbols
# must land inside the same RW PT_LOAD, past p_filesz. A units mistake in the
# static writer (treating a file offset as an address) puts them at 0x2004
# instead of 0x402004: still mapped by luck in one test, but outside the
# segment's declared range and wrong for every symbol consumer.
cat > "$OUT/tlsbss.ast" <<'AST'
tls let t: i32 = 3;
let big: i32[1000] = 0;
fn main() : i32 {
    big[123] = 7;
    return t + big[123] - 7;
}
AST
"$A" build-elf "$OUT/tlsbss.ast" -o "$OUT/tlsbss.elf" >/dev/null
python3 - "$OUT/tlsbss.elf" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read()
phoff = struct.unpack_from('<Q', b, 32)[0]
phentsize, phnum = struct.unpack_from('<HH', b, 54)
segs = [struct.unpack_from('<IIQQQQQQ', b, phoff + i*phentsize) for i in range(phnum)]
loads = [s for s in segs if s[0] == 1 and (s[1] & 0x2)]
assert len(loads) == 1, ('expected one RW PT_LOAD', loads)
rw = loads[0]
shoff = struct.unpack_from('<Q', b, 40)[0]
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 58)
raw = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
shstr = raw[shstrndx]; names = b[shstr[4]:shstr[4]+shstr[5]]
def nm(s): return names[s[0]:names.index(b'\0', s[0])].decode()
sec = {nm(s): s for s in raw}
bs = sec['.bss']
assert bs[5] == 4000, ('expected 1000 i32 of .bss', bs[5])
assert rw[3] <= bs[3] and bs[3] + bs[5] <= rw[3] + rw[6], \
    ('the .bss must be inside the RW PT_LOAD', hex(bs[3]), hex(rw[3]), hex(rw[6]))
# The symbol's address must agree with the section it lives in, not with a
# file offset that happens to look plausible.
sym = sec['.symtab']; strs = sec['.strtab']
for off in range(24, sym[5], 24):
    n, info, other, shndx, val, size = struct.unpack_from('<IBBHQQ', b, sym[4] + off)
    end = b.index(b'\0', strs[4] + n)
    if b[strs[4]+n:end].decode() == 'big':
        assert raw[shndx][0] == bs[0], ('symbol big must live in .bss', shndx)
        assert val == bs[3], ('symbol big must name the .bss address', hex(val), hex(bs[3]))
        break
else:
    raise SystemExit('symbol big is missing')
print('PASS: a TLS block plus 4000-byte .bss keeps .bss and its symbols inside the RW PT_LOAD')
PY

# ---------------------------------------------------------------- 5. the two models
printf '%s\n' '[5/9] The relocations: kRelTlsOff (local-exec) and TLSDESC (shared object)'
"$A" build-obj "$OUT/split.ast" -o "$OUT/split.o" >/dev/null
python3 - "$OUT/split.o" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert b[:6] == b'\x7fELF\x02\x01'
shoff = struct.unpack_from('<Q', b, 40)[0]
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 58)
raw = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
shstr = raw[shstrndx]; names = b[shstr[4]:shstr[4]+shstr[5]]
def nm(s): return names[s[0]:names.index(b'\0', s[0])].decode()
sec = {nm(s): s for s in raw}
sym, st = sec['.symtab'], sec['.strtab']
strs = b[st[4]:st[4]+st[5]]
def symname(i):
    o = struct.unpack_from('<I', b, sym[4]+i*24)[0]
    return strs[o:].split(b'\0')[0].decode()
# A relocatable object stores a symbol's value relative to its own section, the
# way gcc does (`__thread int a = 7; __thread int b;` gives a at 0 in .tdata and
# b at 0 in .tbss) — so `zero`, the only .tbss variable, sits at 0 here.
tlsvals = {}
for i in range(sym[5] // 24):
    base = sym[4] + i*24
    n = struct.unpack_from('<I', b, base)[0]
    shndx = struct.unpack_from('<H', b, base + 6)[0]
    val = struct.unpack_from('<Q', b, base + 8)[0]
    name = strs[n:].split(b'\0')[0].decode()
    if name.startswith('__aster_tls_'): tlsvals[name] = (shndx, val)
assert tlsvals['__aster_tls_zero'][1] == 0, ('.tbss offsets must be section-relative', tlsvals)
KRELTLSOFF = 4096
seen = {}
for off in range(sec['.rela.text'][4], sec['.rela.text'][4]+sec['.rela.text'][5], 24):
    r_off, r_info, r_add = struct.unpack_from('<QQq', b, off)
    if (r_info & 0xffffffff) == KRELTLSOFF:
        seen[symname(r_info >> 32)] = r_off
for want in ('__aster_tls_a', '__aster_tls_b', '__aster_tls_zero'):
    assert want in seen, ('no kRelTlsOff relocation for', want, sorted(seen))
print('PASS: kRelTlsOff names __aster_tls_a/b/zero; .tbss offsets are section-relative')
PY
# The shared object: one R_AARCH64_TLSDESC (1031) per thread-local, referencing
# its defined STT_TLS .dynsym entry (st_value = block offset) with addend 0,
# the 16-byte descriptor pair left zeroed in the file for the loader to fill —
# and none of the dead forms (DTPMOD64 1028 / DTPREL64 1029 / TPREL64 1030).
# The checker is a file so layer 9 can run it against mutated/old-form
# artifacts and require it to FAIL there (old-fail/new-pass).
cat > "$OUT/check_tlsdesc.py" <<'PY'
import struct, sys
# usage: check_tlsdesc.py <so>...  — exit 0 iff every .so is TLSDESC-form
for path in sys.argv[1:]:
    b = open(path, 'rb').read()
    assert b[:6] == b'\x7fELF\x02\x01', path
    phoff = struct.unpack_from('<Q', b, 32)[0]
    phentsize, phnum = struct.unpack_from('<HH', b, 54)
    segs = [struct.unpack_from('<IIQQQQQQ', b, phoff + i*phentsize) for i in range(phnum)]
    tls = [s for s in segs if s[0] == 7]
    assert len(tls) == 1, ('expected exactly one PT_TLS per .so', path)
    t = tls[0]
    assert t[5] == 16 and t[6] == 0x20, ('PT_TLS must be 0x10/0x20', path, t[5], hex(t[6]))
    shoff = struct.unpack_from('<Q', b, 40)[0]
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 58)
    raw = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
    shstr = raw[shstrndx]; names = b[shstr[4]:shstr[4]+shstr[5]]
    def nm(s): return names[s[0]:names.index(b'\0', s[0])].decode()
    sec = {nm(s): s for s in raw}
    assert sec['.tdata'][1] == 1 and sec['.tdata'][2] == (0x1|0x2|0x400), ('.tdata', path)
    assert sec['.tbss'][1] == 8 and sec['.tbss'][2] == (0x1|0x2|0x400) and sec['.tbss'][5] == 16, ('.tbss', path)
    assert sec['.tbss'][3] == sec['.tdata'][3] + 0x10, ('.tbss must follow .tdata', path)
    # .dynsym entries: (name, info, shndx, value, size)
    dsym, dstr = sec['.dynsym'], sec['.dynstr']
    dstrs = b[dstr[4]:dstr[4]+dstr[5]]
    dyn = []
    for i in range(dsym[5] // 24):
        n, info, other, shndx, val, size = struct.unpack_from('<IBBHQQ', b, dsym[4] + i*24)
        dyn.append((dstrs[n:].split(b'\0')[0].decode(), info, shndx, val, size))
    rela = sec['.rela.dyn']
    desc, dead = [], []
    for off in range(rela[4], rela[4]+rela[5], 24):
        r_off, r_info, r_add = struct.unpack_from('<QQq', b, off)
        rtype = r_info & 0xffffffff
        if rtype == 1031: desc.append((r_off, r_info >> 32, r_add))
        if rtype in (1028, 1029, 1030): dead.append(rtype)
    assert not dead, ('dead TLS relocation form(s) present (1028/1029/1030)', path, dead)
    assert len(desc) == 5, ('expected one TLSDESC per thread-local (scalars + 2 arrays)', path, len(desc))
    assert all(add == 0 for _, _, add in desc), ('TLSDESC addend must be 0', path, desc)
    # Each descriptor relocation references a defined GLOBAL STT_TLS entry
    # whose st_value is the block offset: hits 0, total 4, acc (i32[2] base)
    # 8, spare 0x10, zeros (i32[3] base) 0x14 — the array's base, not an element.
    vals = []
    for r_off, sym, _ in desc:
        assert 0 < sym < len(dyn), ('TLSDESC must reference a real dynsym entry', path, sym)
        name, info, shndx, val, size = dyn[sym]
        assert (info & 0xf) == 6, ('TLSDESC symbol must be STT_TLS', path, name, hex(info))
        assert (info >> 4) == 1, ('TLSDESC symbol must be GLOBAL', path, name)
        assert shndx != 0, ('TLSDESC symbol must be defined', path, name)
        vals.append(val)
        # The descriptor pair is 16 bytes, zeroed in the file (the loader
        # fills {resolver, arg}); r_offset is its vaddr, file offset = vaddr
        # in these writers' layout only via its section — resolve through
        # the section that contains it.
        for sname, s in sec.items():
            if s[1] == 1 and s[3] <= r_off < s[3] + s[5]:
                foff = s[4] + (r_off - s[3])
                assert b[foff:foff+16] == b'\0' * 16, \
                    ('descriptor pair must be zeroed in the file', path, name)
                break
        else:
            raise AssertionError(('descriptor offset in no PROGBITS section', path, hex(r_off)))
    assert sorted(vals) == [0, 4, 8, 0x10, 0x14], ('STT_TLS st_values must be block offsets', path, vals)
    # Descriptor pairs do not overlap: offsets are 16-byte spaced at least.
    offs = sorted(o for o, _, _ in desc)
    assert all(offs[i+1] - offs[i] >= 16 for i in range(len(offs)-1)), \
        ('descriptor pairs overlap', path, [hex(o) for o in offs])
print('PASS: both .so writers carry 5 TLSDESC (defined STT_TLS, addend 0, zeroed 16-byte descriptors, no 1028/1029/1030)')
PY
"$A" build-so examples/so_tls_demo.ast -o "$OUT/demo.so" >/dev/null
"$A" build-obj --pic examples/so_tls_demo.ast -o "$OUT/demo.o" >/dev/null
"$A" link-so "$OUT/demo.o" -o "$OUT/demo-linked.so" >/dev/null
python3 "$OUT/check_tlsdesc.py" "$OUT/demo.so" "$OUT/demo-linked.so" || exit 1

# ---------------------------------------------------------------- 6. independent readers
printf '%s\n' '[6/9] Independent readers (readelf, objdump) agree on the segments and the code'
if command -v readelf >/dev/null 2>&1 && readelf -h "$OUT/split.elf" >/dev/null 2>&1; then
    readelf -lW "$OUT/split.elf" > "$OUT/ph.txt"
    [ "$(grep -Ec '^[[:space:]]*TLS[[:space:]]+0x' "$OUT/ph.txt")" = 1 ] \
        || fail "readelf -l does not show exactly one TLS segment"
    readelf -SW "$OUT/split.elf" > "$OUT/sh.txt"
    grep -Eq '\.tdata[[:space:]]+PROGBITS.*[[:space:]]WAT([[:space:]]|$)' "$OUT/sh.txt" \
        || fail "readelf -S does not show .tdata as WAT (write, alloc, TLS)"
    grep -Eq '\.tbss[[:space:]]+NOBITS.*[[:space:]]WAT([[:space:]]|$)' "$OUT/sh.txt" \
        || fail "readelf -S does not show .tbss as NOBITS WAT"
    readelf -sW "$OUT/split.o" > "$OUT/sym.txt"
    for s in __aster_tls_block __aster_tls_a __aster_tls_b __aster_tls_zero; do
        grep -q "$s" "$OUT/sym.txt" || fail "readelf -s is missing $s"
    done
    printf '  %-40s %s\n' 'readelf: TLS segment, WAT .tdata/.tbss, symbols' 'agree'
else
    printf '  %-40s %s\n' 'readelf' 'skipped (not usable); python readers above cover this'
fi
if "$OBJDUMP" -d "$OUT/demo.so" >/dev/null 2>&1; then
    "$OBJDUMP" -d "$OUT/demo.so" > "$OUT/dis.txt"
    # The TLSDESC shape, in order: ADRP, ADD (descriptor address in X0), LDR
    # (resolver), BLR (call it), MRS (TPIDR_EL0), ADD — the BLR is what says
    # the descriptor holds a resolver to call, not an offset to load.
    python3 - "$OUT/dis.txt" <<'PY' || exit 1
import re, sys
rows = re.findall(r'^\s*[0-9a-f]+:\s+([0-9a-f]{8})\s+(\S+)', open(sys.argv[1]).read(), re.M)
ops = [o for _, o in rows]
want = ['adrp', 'add', 'ldr', 'blr', 'mrs', 'add']
found = any(ops[i:i+6] == want for i in range(len(ops) - 5))
assert found, 'the TLSDESC sequence (adrp/add/ldr/blr/mrs/add) is not in the .so text'
print('PASS: objdump shows the TLSDESC sequence (ADRP, ADD, LDR, BLR, MRS, ADD)')
PY
    printf '  %-40s %s\n' 'objdump: TLSDESC instruction sequence' 'agree'
else
    printf '  %-40s %s\n' 'objdump' 'skipped (no AArch64 objdump)'
fi

# ---------------------------------------------------------------- 7. rejection matrix
printf '%s\n' '[7/9] Rejection matrix: extern tls still refused; a large block builds and stays well-formed'
# `extern tls let` — a shared object has no way to name another module's
# thread-local, so it is still refused (a plain `tls let` is not).
cat > "$OUT/ext.ast" <<'AST'
tls extern let other: i32;
fn use() : i32 { return other; }
AST
if "$A" build-so "$OUT/ext.ast" -o "$OUT/ext.so" >"$OUT/rej1.txt" 2>&1; then
    fail "build-so accepted an external tls global; it must reject it"
fi
grep -q 'external thread-local (`extern tls let`) is not supported in a shared object' "$OUT/rej1.txt" \
    || fail "build-so's rejection message is not the documented one: $(cat "$OUT/rej1.txt")"
# There is no compile-time cap on the block size (glibc allocates a dlopen'd
# module's block dynamically), so a large block must BUILD and stay well-formed
# — its PT_TLS segment present and its PT_TLS memsz covering the whole block
# (.tdata + .tbss). 500 i32 = 2000 bytes is the writer-exercise case.
cat > "$OUT/big.ast" <<'AST'
tls let big: i32[500] = 0;
fn bump() : i32 { big[0] = big[0] + 1; return big[0]; }
AST
"$A" build-so "$OUT/big.ast" -o "$OUT/big.so" >/dev/null \
    || fail "a 2000-byte TLS block must still build (no compile-time surplus cap)"
python3 - "$OUT/big.so" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read()
phoff = struct.unpack_from('<Q', b, 32)[0]
phentsize, phnum = struct.unpack_from('<HH', b, 54)
segs = [struct.unpack_from('<IIQQQQQQ', b, phoff + i*phentsize) for i in range(phnum)]
tls = [s for s in segs if s[0] == 7]
assert len(tls) == 1 and tls[0][6] >= 2000, ('large block PT_TLS missing/short', tls)
print('PASS: a 2000-byte TLS block builds with a full-size PT_TLS')
PY
# A plain (non-tls) program is unaffected and still builds as a .so.
cat > "$OUT/plain.ast" <<'AST'
let g: i32 = 3;
fn bump() : i32 { g = g + 1; return g; }
AST
"$A" build-so "$OUT/plain.ast" -o "$OUT/plain.so" >/dev/null \
    || fail "a non-tls program must still build as a shared object"
printf '  %-40s %s\n' 'extern tls refused; large block builds + well-formed; plain .so fine' 'ok'

# ---------------------------------------------------------------- 8. qemu self-check
printf '%s\n' '[8/9] qemu self-check: the static block, and a dlopen witness from 3 threads'
can_run=no
if [ "$(uname -m)" = aarch64 ] || command -v qemu-aarch64 >/dev/null 2>&1; then
    can_run=yes
fi
if [ "$can_run" = yes ]; then
    # a = 10+5 = 15, b = 20*2 = 40, zero = 0, exit = 55 — every value round-trips
    # through the per-thread block, so a wrong TPIDR_EL0 base is caught, and a
    # .tbss that was not zeroed would add to it.
    for m in build-elf build-pie "build-elf -g"; do
        tag=$(echo "$m" | tr ' ' '_')
        "$A" $m "$OUT/split.ast" -o "$OUT/tls.$tag" >/dev/null
        set +e
        "$PWD/$RUNNER" "$OUT/tls.$tag" >"$OUT/out.$tag" 2>&1; rc=$?
        set -e
        [ "$rc" = 55 ] || fail "$m: the TLS program exited $rc, expected 55 (a=15,b=40,zero=0)"
    done
    printf '  %-40s %s\n' 'qemu: build-elf/build-pie/-g all exit 55' 'ok'
else
    printf '  %-40s %s\n' 'qemu: read/write the TLS block' 'skipped (no runner)'
fi
if [ "$can_run" = yes ] && ! aster_can_dlopen_ie_tls; then
    # The witness host links glibc (libc.so.6 + pthread), so it skips on
    # Android hosts even though TLSDESC itself is bionic's native model and
    # the device rounds proved it there; the static block, the structural
    # layers and the executable witnesses above all ran.
    printf '  %-40s %s\n' 'dlopen: scalars + tls arrays per-thread' 'skipped (no glibc dlopen host here)'
elif [ "$can_run" = yes ] && command -v "$HOSTCC" >/dev/null 2>&1 \
   && echo 'int main(){return 0;}' | "$HOSTCC" -x c - -o "$OUT/probe" 2>/dev/null; then
    "$HOSTCC" -O2 -o "$OUT/so-tls-host" tests/so-tls-host.c -ldl -lpthread
    # The dlopen trio, three times over: a scalar (bump: 33 then 36), a mutable
    # .tdata array (accsum: 13 then 16) and a mutable .tbss array (zerosum: 1
    # then 2). Each runs on the main thread twice and on each of two pthreads;
    # every one of those six calls must match, so the block is per-thread for
    # scalars AND arrays alike. A shared block would make the later threads
    # continue where the main thread left off (39, 42, ... or 19, 22, ...).
    for lib in "$OUT/demo.so" "$OUT/demo-linked.so"; do
        for trip in "bump 33 36" "accsum 13 16" "zerosum 1 2"; do
            set +e
            out=$("$PWD/$RUNNER" "$OUT/so-tls-host" "$lib" $trip 2>&1); rc=$?
            set -e
            [ "$rc" = 0 ] || fail "dlopen witness failed for $lib $trip (rc=$rc): $out"
            printf '%s\n' "$out" | grep -q 'PASS: every thread got its own block' \
                || fail "the dlopen witness did not report per-thread state for $lib $trip: $out"
        done
    done
    printf '  %-40s %s\n' 'dlopen: scalars + tls arrays per-thread (3 syms x 2 libs)' 'ok'
else
    printf '  %-40s %s\n' 'dlopen witness' 'skipped (no AArch64 host toolchain)'
fi

# ---------------------------------------------------------------- 9. the suite can still fail
# v0.23.77-dev (audit A-17): a thread-local's offset is where the merge put it,
# so each input's .tbss block must start on a boundary its own alignment asks
# for. Linking a 4-byte thread-local *before* an 8-byte one used to place the u64
# at offset 4 — legal for LDR, a fault for LDAXR/STLXR, and not the alignment
# the ABI promises. Both orders are checked, because only one of them can hide
# the bug.
printf '%s\n' '[8b/9] TLS merge keeps each input aligned, in both link orders'
cat > "$OUT/al_i32.ast" <<'AST'
tls let small: i32 = 0;
fn fs() : i32 { small = small + 2; return small; }
AST
cat > "$OUT/al_u64.ast" <<'AST'
tls let big: u64 = 0;
fn fb() : i32 { big = big + 1; return i32(big & 255); }
AST
"$A" build-obj --pic "$OUT/al_i32.ast" -o "$OUT/al_i32.o" >/dev/null
"$A" build-obj --pic "$OUT/al_u64.ast" -o "$OUT/al_u64.o" >/dev/null
for pair in "al_i32.o al_u64.o" "al_u64.o al_i32.o"; do
    set -- $pair
    "$A" link-so --soname libal.so "$OUT/$1" "$OUT/$2" -o "$OUT/al.so" >/dev/null
    # Under TLSDESC the block offset rides in the STT_TLS entry's st_value.
    python3 - "$OUT/al.so" "$pair" <<'PY' || exit 1
import struct, sys
b = open(sys.argv[1], 'rb').read()
shoff = struct.unpack_from('<Q', b, 40)[0]
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 58)
raw = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
shstr = raw[shstrndx]; names = b[shstr[4]:shstr[4]+shstr[5]]
def nm(s): return names[s[0]:names.index(b'\0', s[0])].decode()
sec = {nm(s): s for s in raw}
dsym = sec['.dynsym']
vals = []
for i in range(dsym[5] // 24):
    n, info, other, shndx, val, size = struct.unpack_from('<IBBHQQ', b, dsym[4] + i*24)
    if (info & 0xf) == 6: vals.append(val)
assert len(vals) == 2, ('expected 2 STT_TLS entries in the merge', sys.argv[2], vals)
for v in vals:
    assert v % 8 == 0, ('the %s merge left a thread-local at offset %d, not 8-aligned' % (sys.argv[2], v))
PY
done
printf '  %-40s %s\n' 'both link orders: every STT_TLS offset 8-aligned' 'ok'

printf '%s\n' '[9/9] The suite can still fail (two mutations)'
# (a) Halve the local-exec offset fill: layer 8 must notice (wrong value ->
# wrong exit code), and so must the static structural layers.
# v0.23.65-dev: the fill is `const uint32_t val=uint32_t(off);` now — `off` being
# the checked block-relative offset, not `(target-tlsVaddr)&0xffffffffu`.
sed 's|const uint32_t val=uint32_t(off);|const uint32_t val=uint32_t(off/2);|' \
    src/backend-aarch64/linker.cpp > "$OUT/mutant-linker.cpp"
grep -q 'const uint32_t val=uint32_t(off/2);' "$OUT/mutant-linker.cpp" \
    || fail "the local-exec mutation stopped applying — the [9/9] guard is stale"
${CXX:-c++} -std=c++17 -O2 -Isrc -c "$OUT/mutant-linker.cpp" -o "$OUT/mutant-linker.o" 2>/dev/null \
    || fail "the local-exec mutation no longer compiles"
${CXX:-c++} $(echo "$OBJS" | sed "s|$OUT/obj/src_backend-aarch64_linker.cpp.o|$OUT/mutant-linker.o|") \
    -o "$OUT/mutant" 2>/dev/null \
    || fail "the local-exec mutation no longer links"
if [ "$can_run" = yes ]; then
    "$OUT/mutant" build-elf "$OUT/split.ast" -o "$OUT/mut.elf" >/dev/null 2>&1
    set +e
    "$PWD/$RUNNER" "$OUT/mut.elf" >/dev/null 2>&1; mrc=$?
    set -e
    [ "$mrc" != 55 ] || fail "the halved-offset mutation still exited 55 — the suite is not really checking the offset"
    printf '  %-40s %s\n' "mutation a) local-exec offset halved (exited $mrc)" 'noticed'
else
    printf '  %-40s %s\n' 'mutation a) local-exec offset halved' 'skipped (no runner)'
fi
# (b) Regress the shared writer to the dead initial-exec form: emit
# R_AARCH64_TLS_TPREL64 (1030) where TLSDESC belongs. Layer 5's checker must
# reject the product exactly (dead form present, no TLSDESC) — this is the
# old-form FAIL leg for the P5 settlement.
sed 's#rm.info=(tlsSymIdx<<32)|kRelTlsDesc;#rm.info=(tlsSymIdx<<32)|kRelTlsTprel;#' \
    src/backend-aarch64/linker.cpp > "$OUT/mutant2-linker.cpp"
grep -q 'rm.info=(tlsSymIdx<<32)|kRelTlsTprel;' "$OUT/mutant2-linker.cpp" \
    || fail "the initial-exec mutation stopped applying — the [9/9] guard is stale"
${CXX:-c++} -std=c++17 -O2 -Isrc -c "$OUT/mutant2-linker.cpp" -o "$OUT/mutant2-linker.o" 2>/dev/null \
    || fail "the initial-exec mutation no longer compiles"
${CXX:-c++} $(echo "$OBJS" | sed "s|$OUT/obj/src_backend-aarch64_linker.cpp.o|$OUT/mutant2-linker.o|") \
    -o "$OUT/mutant2" 2>/dev/null \
    || fail "the initial-exec mutation no longer links"
"$OUT/mutant2" build-so examples/so_tls_demo.ast -o "$OUT/mut2.so" >/dev/null 2>&1
if python3 "$OUT/check_tlsdesc.py" "$OUT/mut2.so" >/dev/null 2>&1; then
    fail "the initial-exec (TPREL64) mutation passed the TLSDESC checker — layer 5 is not really checking the form"
fi
printf '  %-40s %s\n' 'mutation b) TLSDESC regressed to TPREL64 (old IE form)' 'noticed'
# (c) Old assertions against the new product, and the new checker against an
# old-form artifact, must both FAIL (old-fail/new-pass, P8): the pre-P5 suite
# demanded 5 TPREL64 with STN_UNDEF; the current .so has none. And patching a
# current .so's descriptor relocations back to 1030 (the old IE artifact
# shape) must fail the TLSDESC checker, while the unpatched .so passes it.
python3 - "$OUT/demo.so" "$OUT/old-form.so" <<'PY' || exit 1
import struct, sys
b = bytearray(open(sys.argv[1], 'rb').read())
shoff = struct.unpack_from('<Q', b, 40)[0]
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', b, 58)
raw = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + i*shentsize) for i in range(shnum)]
shstr = raw[shstrndx]; names = bytes(b[shstr[4]:shstr[4]+shstr[5]])
def nm(s): return names[s[0]:names.index(b'\0', s[0])].decode()
sec = {nm(s): s for s in raw}
rela = sec['.rela.dyn']
patched = 0
for off in range(rela[4], rela[4]+rela[5], 24):
    r_off, r_info, r_add = struct.unpack_from('<QQq', b, off)
    if (r_info & 0xffffffff) == 1031:
        struct.pack_into('<Q', b, off+8, (r_info & ~0xffffffff) | 1030)
        patched += 1
assert patched == 5, ('expected 5 TLSDESC to patch back to TPREL64', patched)
open(sys.argv[2], 'wb').write(b)
# The old IE assertion (5 TPREL64, sym 0, addends = block offsets) against
# the NEW product must fail: there is no TPREL64 left to find.
tp = []
for off in range(rela[4], rela[4]+rela[5], 24):
    r_off, r_info, r_add = struct.unpack_from('<QQq', open(sys.argv[1], 'rb').read(), off)
    if (r_info & 0xffffffff) == 1030: tp.append((r_info >> 32, r_add))
assert not (len(tp) == 5 and all(sym == 0 for sym, _ in tp)
            and sorted(a for _, a in tp) == [0, 4, 8, 0x10, 0x14]), \
    'the old initial-exec assertion still passes on the TLSDESC product'
print('PASS: old IE assertion FAILS on the new TLSDESC product')
PY
if python3 "$OUT/check_tlsdesc.py" "$OUT/old-form.so" >/dev/null 2>&1; then
    fail "the TLSDESC checker passed an old-form (TPREL64) artifact — old-fail leg is broken"
fi
python3 "$OUT/check_tlsdesc.py" "$OUT/demo.so" >/dev/null \
    || fail "the TLSDESC checker failed the current product — new-pass leg is broken"
printf '  %-40s %s\n' 'old-form artifact FAIL / new product PASS (permanent)' 'ok'
echo "PASS: all thread-local-storage checks (local-exec static + TLSDESC shared)"
