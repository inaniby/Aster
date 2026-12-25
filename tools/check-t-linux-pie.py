#!/usr/bin/env python3
"""Independent structural check for build-t --linux Android PIE output.

Derived from the ELF64 spec and bionic linker requirements, not from
the emitter: ET_DYN, PT_INTERP=/system/bin/linker64, PT_PHDR,
PT_DYNAMIC with DT_GNU_HASH/DT_STRTAB/DT_SYMTAB/DT_FLAGS_1(PIE) and
no DT_NEEDED/DT_TEXTREL, PT_TLS (when present) p_align>=64 with its
address/offset aligned for ARM64 bionic, PT_LOAD p_align>=16384 with vaddr==offset
(mod align), entry inside an executable PT_LOAD, .interp/.dynamic
sections agreeing with the program headers.
Usage: check-t-linux-pie.py [--static] <elf>
  --static: static PIE instead — ET_DYN, no PT_INTERP/PT_DYNAMIC,
  kernel loads it directly (aarch64 Linux + Android terminal).
"""
import struct
import sys

static = "--static" in sys.argv
path = [a for a in sys.argv[1:] if a != "--static"][0]
data = open(path, "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 1, "not ELF64 LE"
(e_type, e_machine) = struct.unpack_from("<HH", data, 16)
assert e_type == 3, f"e_type={e_type}, want ET_DYN(3)"
assert e_machine == 183, f"e_machine={e_machine}, want AArch64(183)"
e_entry, e_phoff = struct.unpack_from("<QQ", data, 24)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
assert e_phentsize == 56 and e_phnum > 0
phdrs = []
for i in range(e_phnum):
    p_type, p_flags, p_off, p_vaddr, _p_paddr, p_filesz, p_memsz, p_align = (
        struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * 56))
    phdrs.append((p_type, p_flags, p_off, p_vaddr, p_filesz, p_memsz, p_align))
by_type = {}
for p in phdrs:
    by_type.setdefault(p[0], []).append(p)

loads = by_type.get(1, [])
assert loads, "no PT_LOAD"
for _, flags, off, vaddr, filesz, memsz, align in loads:
    assert align >= 16384, f"PT_LOAD p_align={align} < 16384 (16 KB-page devices)"
    assert vaddr % align == off % align, "PT_LOAD vaddr/offset congruence broken"
    assert filesz <= memsz
assert any(f & 1 and v <= e_entry < v + m for _, f, _, v, _, m, _ in loads), \
    "entry not inside an executable PT_LOAD"
# PT_LOAD page ranges (16 KB pages) with different permissions must
# not overlap: the loader maps segments in order, so a later
# read-only segment sharing the writable segment's tail page (the
# .bss tail past .data's file end) remaps that page read-only and
# writes to tail globals fault (2026-12-25 semantic-probe crash:
# .rela.dyn PT_LOAD started on the page .bss ended in).
PAGE = 16384
for i in range(len(loads)):
    for j in range(i + 1, len(loads)):
        _, fi, _, vi, _, mi, _ = loads[i]
        _, fj, _, vj, _, mj, _ = loads[j]
        if fi == fj or mi == 0 or mj == 0:
            continue
        pi = (vi // PAGE, (vi + mi - 1) // PAGE)
        pj = (vj // PAGE, (vj + mj - 1) // PAGE)
        assert pi[1] < pj[0] or pj[1] < pi[0], (
            f"PT_LOAD page overlap with different flags: "
            f"[{vi:#x}+{mi:#x} f={fi}] vs [{vj:#x}+{mj:#x} f={fj}]")
for _, _, off, vaddr, filesz, memsz, align in by_type.get(7, []):  # PT_TLS
    assert filesz <= memsz, "PT_TLS p_filesz exceeds p_memsz"
    assert align and align & (align - 1) == 0, f"PT_TLS p_align={align} is not a power of two"
    assert vaddr % align == off % align, "PT_TLS vaddr/offset congruence broken"
    if not static:
        # Bionic on ARM64 rejects the whole image below this floor, even
        # when every TLS variable itself needs only 16-byte alignment.
        assert align >= 64, f"PT_TLS p_align={align} < 64 (ARM64 bionic minimum)"
        assert vaddr % align == 0 and off % align == 0, \
            "PT_TLS address/offset is not aligned to p_align"
if static:
    assert 3 not in by_type, "static PIE must have no PT_INTERP"
else:
    assert 6 in by_type, "missing PT_PHDR"
    assert 3 in by_type, "missing PT_INTERP"
    _, _, off, _, filesz, _, _ = by_type[3][0]
    interp = data[off:off + filesz].rstrip(b"\0").decode()
    assert interp == "/system/bin/linker64", f"interp={interp!r}"
assert 2 in by_type, "missing PT_DYNAMIC (bionic prelink refuses without it)"
_, _, doff, dvaddr, dfilesz, _, _ = by_type[2][0]
tags = {}
for i in range(dfilesz // 16):
    tag, val = struct.unpack_from("<qQ", data, doff + i * 16)
    tags[tag] = val
    if tag == 0:
        break
assert 0 in tags, "DT_NULL missing"
assert 0x6FFFFEF5 in tags, "DT_GNU_HASH missing (bionic prelink refuses without it)"
assert 5 in tags and 6 in tags and 10 in tags and 11 in tags, "DT_STRTAB/SYMTAB/STRSZ/SYMENT missing"
assert tags[11] == 24, "DT_SYMENT != 24"
assert tags.get(0x6FFFFFFB, 0) & 0x08000000, "DT_FLAGS_1 PIE bit missing"
assert 1 not in tags, "unexpected DT_NEEDED (syscall-only image)"
assert 22 not in tags, "DT_TEXTREL present"
# Dynamic pointers are vaddrs; base is 0 so vaddr == file offset here.
for tag in (0x6FFFFEF5, 5, 6):
    assert tags[tag] < len(data), f"dynamic tag {tag:#x} points outside file"
nrela = 0
if 7 in tags:  # DT_RELA: every entry R_AARCH64_RELATIVE, slot writable
    assert tags.get(9) == 24, "DT_RELAENT != 24"
    assert tags[8] % 24 == 0
    nrela = tags[8] // 24
    assert tags.get(0x6FFFFFF9, nrela) == nrela, "DT_RELACOUNT mismatch"
    for i in range(nrela):
        r_off, r_info, r_add = struct.unpack_from("<QQq", data, tags[7] + i * 24)
        assert r_info == 1027, f"rela[{i}] type={r_info & 0xffffffff}, want RELATIVE"
        assert any(f & 2 and v <= r_off < v + m for _, f, _, v, _, m, _ in loads), \
            f"rela[{i}] slot {r_off:#x} not in a writable PT_LOAD"
        assert any(v <= r_add < v + m for _, _, _, v, _, m, _ in loads), \
            f"rela[{i}] addend {r_add:#x} not inside any PT_LOAD"
# Section headers must agree with program headers for .interp/.dynamic.
e_shoff, = struct.unpack_from("<Q", data, 40)
e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 58)
assert e_shoff and e_shentsize == 64 and e_shnum > e_shstrndx
secs = [struct.unpack_from("<IIQQQQIIQQ", data, e_shoff + i * 64)
        for i in range(e_shnum)]
shstr_off, shstr_size = secs[e_shstrndx][4], secs[e_shstrndx][5]
shstr = data[shstr_off:shstr_off + shstr_size]
def sec_name(s):
    end = shstr.index(b"\0", s[0])
    return shstr[s[0]:end].decode()
names = {sec_name(s): s for s in secs}
for want in (".dynamic", ".dynsym", ".dynstr", ".gnu.hash", ".text"):
    assert want in names, f"missing section {want}"
if not static:
    assert ".interp" in names, "missing section .interp"
    assert names[".interp"][4] == off and names[".interp"][5] == filesz
    for tls_name in (".tdata", ".tbss"):
        if tls_name in names:
            sec = names[tls_name]
            assert sec[8] >= 64, f"{tls_name} sh_addralign={sec[8]} < 64 (ARM64 bionic minimum)"
            assert sec[3] % sec[8] == 0 and sec[4] % sec[8] == 0, \
                f"{tls_name} address/offset is not aligned to sh_addralign"
if nrela:
    assert ".rela.dyn" in names, "missing section .rela.dyn"
    assert names[".rela.dyn"][3] == tags[7] and names[".rela.dyn"][5] == tags[8]
assert names[".dynamic"][4] == doff and names[".dynamic"][3] == dvaddr
kind = "static PIE" if static else f"android PIE interp={interp}"
print(f"PASS {kind} structure: ET_DYN "
      f"phnum={e_phnum} loads={len(loads)} rela={nrela} entry={e_entry:#x} size={len(data)}")
