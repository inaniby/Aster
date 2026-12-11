#!/usr/bin/env python3
# P5c HAL verifier fixture builder (tools/check-p5c-verify.sh).
#
# Hand-builds a minimal AArch64 ELF64 shared object carrying the HAL
# ABI contract (three 64-byte ops tables, 4x48-byte td_hal_targets
# descriptors with NULL terminator, wrapper/impl symbols, data
# relocations, one PLT stub) byte by byte from the contract, with
# no HAL implementation code involved, then swaps it into a copy of
# the P1 sample APK (manifest/resources/signing entries reused, so
# the APK stays structurally valid and only the .so changes).
#
# Variants:
#   good.apk          contract-conforming HAL .so
#   slot-zero.apk     native submit slot: relocation dropped, slot 0
#   desc-nonnull.apk  descriptor[3].target_id points at a string
#   direct-impl.apk   app_main BLs td_hal_impl_common_alloc directly
# Plus good.mk / bad.mk target manifests (bad.mk names the activity
# target while the driver expects native).
#
# Usage: check-p5c-fixture.py <sample.apk> <out-dir>
import os
import struct
import sys
import zipfile

RET = 0xD65F03C0
NOP = 0xD503201F

SLOTS = ["probe", "init", "alloc", "copy", "submit", "wait_fence",
         "fill_launch", "query_info"]
# (target_id, carrier, table symbol, driver prefix, flags, reloc form)
TARGETS = [
    ("android-native-aarch64", "native",
     "td_hal_ops_table_android_native", "td_hal_impl_android_native_",
     0x2, "relative"),
    ("android-activity-aarch64", "activity",
     "td_hal_ops_table_android_activity",
     "td_hal_impl_android_activity_", 0x1 | 0x4, "abs64"),
    ("linux-elf-aarch64", "elf",
     "td_hal_ops_table_linux_elf", "td_hal_impl_linux_elf_",
     0x8, "globdat"),
]
WRAPPERS = ["td_hal_probe", "td_hal_init", "td_hal_alloc",
            "td_hal_copy", "td_hal_submit", "td_hal_wait_fence",
            "td_hal_fill_launch", "td_hal_query_info", "td_hal_free",
            "td_hal_last_error", "td_hal_select_target",
            "td_hal_on_frame_presented", "td_hal_m2_start",
            "td_hal_m2_run_host", "td_hal_m2_run_device"]
COMMON_IMPLS = ["probe", "alloc", "copy", "wait_fence", "query_info"]
DRIVER_IMPLS = ["probe", "init", "submit", "fill_launch"]
NAMES = ["Android native window (AArch64)",
         "Android activity window (AArch64)",
         "Linux ELF (AArch64)"]


def expected_impl(target, slot):
    _, carrier, _, prefix, _, _ = target
    if slot in ("init", "submit", "fill_launch"):
        return prefix + slot
    if slot == "probe" and carrier != "elf":
        return prefix + "probe"
    return "td_hal_impl_common_" + slot


def bl(pc, target):
    return 0x94000000 | (((target - pc) // 4) & 0x3FFFFFF)


def build_so(variant):
    funcs = []  # (name, size)
    for s in COMMON_IMPLS:
        funcs.append(("td_hal_impl_common_" + s, 16))
    for t in TARGETS:
        for s in DRIVER_IMPLS:
            funcs.append((t[3] + s, 16))
    for w in WRAPPERS:
        funcs.append((w, 16))
    funcs.append(("app_main", 32))
    objects = [(t[2], 64) for t in TARGETS] + [
        ("td_hal_targets", 192), ("td_hal_ops_table", 8),
        ("td_hal_current_target", 8)]
    sym_names = [f[0] for f in funcs] + [o[0] for o in objects]
    sym_count = 1 + len(sym_names)
    sym_index = {n: i + 1 for i, n in enumerate(sym_names)}

    strings = [t[0] for t in TARGETS] + NAMES + ["aarch64"]
    # Relocation count is fixed per variant; sizes must be known
    # before layout because addresses depend on table sizes.
    rela_count = 24 + 12 + 1  # slots + descriptor ptrs + current
    if variant == "slot-zero":
        rela_count -= 1
    if variant == "desc-nonnull":
        rela_count += 1

    # --- strtab ---
    strtab = b"\x00"
    str_off = {}
    for n in sym_names + ["libc.so"]:
        str_off[n] = len(strtab)
        strtab += n.encode() + b"\x00"

    # --- layout (vaddr == file offset throughout) ---
    phnum = 4
    off = 64 + phnum * 56
    def align(o, a):
        return (o + a - 1) // a * a
    dyn_off = align(off, 8); off = dyn_off + 13 * 16
    hash_off = off; off += 8 + 4 + 4 * sym_count
    sym_off = align(off, 8); off = sym_off + sym_count * 24
    str_off_file = off; off += len(strtab)
    rela_off = align(off, 8); off = rela_off + rela_count * 24
    jmprel_off = off; off += 24
    rodata_off = off
    string_va = {}
    for s in strings:
        string_va[s] = off
        off += len(s.encode()) + 1
    text_off = align(off, 16)
    func_va = {}
    o = text_off
    for name, size in funcs:
        func_va[name] = o
        o += size
    plt_va = o; o += 16
    text_size = o - text_off
    data_off = align(o, 8)
    obj_va = {}
    o = data_off
    for name, size in objects:
        obj_va[name] = o
        o += size
    got_va = o; o += 8
    data_size = o - data_off
    shstr = (b"\x00.text\x00.data\x00.dynamic\x00.dynsym\x00"
             b".dynstr\x00.rela.dyn\x00.shstrtab\x00")
    shstr_off = o; o += len(shstr)
    sh_off = align(o, 8)
    total = sh_off + 8 * 64

    buf = bytearray(total)
    def w16(at, v): struct.pack_into("<H", buf, at, v)
    def w32(at, v): struct.pack_into("<I", buf, at, v & 0xFFFFFFFF)
    def w64(at, v): struct.pack_into("<Q", buf, at, v & 0xFFFFFFFFFFFFFFFF)

    # --- ELF header ---
    buf[0:4] = b"\x7fELF"
    buf[4] = 2; buf[5] = 1; buf[6] = 1  # 64-bit, LE, version
    w16(16, 3)      # ET_DYN
    w16(18, 183)    # AArch64
    w32(20, 1)      # version
    w64(24, 0)      # entry
    w64(32, 64)     # phoff
    w64(40, sh_off)
    w16(52, 64); w16(54, 56); w16(56, phnum)
    w16(58, 64); w16(60, 8); w16(62, 7)
    # --- program headers: LOAD R (whole file), LOAD RX (text),
    #     LOAD RW (data), PT_DYNAMIC ---
    phdrs = [
        (1, 4, 0, 0, total, total, 0x1000),
        (1, 5, text_off, text_off, text_size, text_size, 0x1000),
        (1, 6, data_off, data_off, data_size, data_size, 0x1000),
        (2, 4, dyn_off, dyn_off, 13 * 16, 13 * 16, 8),
    ]
    for i, (ptype, flags, poff, vaddr, filesz, memsz, al) in \
            enumerate(phdrs):
        p = 64 + i * 56
        w32(p, ptype); w32(p + 4, flags)
        w64(p + 8, poff); w64(p + 16, vaddr); w64(p + 24, vaddr)
        w64(p + 32, filesz); w64(p + 40, memsz); w64(p + 48, al)
    # --- dynamic ---
    dyn = [
        (1, str_off["libc.so"]),          # DT_NEEDED
        (4, hash_off),                    # DT_HASH
        (5, str_off_file),                # DT_STRTAB
        (6, sym_off),                     # DT_SYMTAB
        (10, len(strtab)),                # DT_STRSZ
        (11, 24),                         # DT_SYMENT
        (7, rela_off),                    # DT_RELA
        (8, rela_count * 24),             # DT_RELASZ
        (9, 24),                          # DT_RELAENT
        (23, jmprel_off),                 # DT_JMPREL
        (2, 24),                          # DT_PLTRELSZ
        (20, 7),                          # DT_PLTREL = DT_RELA
        (0, 0),                           # DT_NULL
    ]
    for i, (tag, val) in enumerate(dyn):
        w64(dyn_off + i * 16, tag)
        w64(dyn_off + i * 16 + 8, val)
    # --- hash: nbucket=1, nchain=sym_count ---
    w32(hash_off, 1); w32(hash_off + 4, sym_count)
    # --- dynsym ---
    def sym(at, name, info, shndx, value, size):
        w32(at, str_off[name]); buf[at + 4] = info; buf[at + 5] = 0
        w16(at + 6, shndx); w64(at + 8, value); w64(at + 16, size)
    for name, size in funcs:
        sym(sym_off + sym_index[name] * 24, name, 0x12, 1,
            func_va[name], size)  # GLOBAL FUNC, .text
    for name, size in objects:
        sym(sym_off + sym_index[name] * 24, name, 0x11, 2,
            obj_va[name], size)  # GLOBAL OBJECT, .data
    buf[str_off_file:str_off_file + len(strtab)] = strtab
    for s in strings:
        b = s.encode() + b"\x00"
        buf[string_va[s]:string_va[s] + len(b)] = b

    # --- text: every function is `ret` except app_main, which calls
    #     td_hal_init and td_hal_m2_start directly and td_hal_submit
    #     through the PLT stub. The direct-impl variant adds a direct
    #     BL to td_hal_impl_common_alloc. ---
    for name, size in funcs:
        va = func_va[name]
        for i in range(size // 4):
            w32(va + i * 4, NOP)
        w32(va, RET)
    app = func_va["app_main"]
    w32(app + 0, bl(app + 0, func_va["td_hal_init"]))
    w32(app + 4, bl(app + 4, func_va["td_hal_m2_start"]))
    w32(app + 8, bl(app + 8, plt_va))
    if variant == "direct-impl":
        w32(app + 12, bl(app + 12,
                         func_va["td_hal_impl_common_alloc"]))
    w32(app + 16, RET)
    # PLT stub for td_hal_submit: adrp x16, GOT page;
    # ldr x17, [x16, #off]; br x17; nop.
    imm = (got_va & ~0xFFF) - (plt_va & ~0xFFF)
    imm >>= 12
    w32(plt_va + 0, 0x90000010 | ((imm & 3) << 29) |
        (((imm >> 2) & 0x7FFFF) << 5))
    w32(plt_va + 4, 0xF9400000 | (((got_va & 0xFFF) // 8) << 10) |
        (16 << 5) | 17)
    w32(plt_va + 8, 0xD61F0220)  # br x17
    w32(plt_va + 12, NOP)

    # --- data initial values: descriptor flags; td_hal_ops_table
    #     points at the native table via file initial value (the
    #     other pointers go through relocations). ---
    targets_va = obj_va["td_hal_targets"]
    for i, t in enumerate(TARGETS):
        w32(targets_va + i * 48 + 8, t[4])
    w64(obj_va["td_hal_ops_table"],
        obj_va["td_hal_ops_table_android_native"])

    # --- relocations ---
    relas = []  # (offset, sym_index, type, addend)
    for t in TARGETS:
        table_va = obj_va[t[2]]
        for i, slot in enumerate(SLOTS):
            if variant == "slot-zero" and t[1] == "native" \
                    and slot == "submit":
                continue  # dropped: slot stays zero
            impl = expected_impl(t, slot)
            if t[5] == "relative":
                relas.append((table_va + i * 8, 0, 1027,
                              func_va[impl]))
            elif t[5] == "abs64":
                relas.append((table_va + i * 8, sym_index[impl],
                              257, 0))
            else:
                relas.append((table_va + i * 8, sym_index[impl],
                              1025, 0))
    for i, t in enumerate(TARGETS):
        base = targets_va + i * 48
        relas.append((base + 0, 0, 1027, string_va[t[0]]))
        relas.append((base + 16, 0, 1027, string_va[NAMES[i]]))
        relas.append((base + 24, 0, 1027, string_va["aarch64"]))
        relas.append((base + 32, 0, 1027, obj_va[t[2]]))
    if variant == "desc-nonnull":
        relas.append((targets_va + 3 * 48, 0, 1027,
                      string_va[TARGETS[0][0]]))
    relas.append((obj_va["td_hal_current_target"], 0, 1027,
                  targets_va))
    assert len(relas) == rela_count, (len(relas), rela_count)
    for i, (roff, rsym, rtype, radd) in enumerate(relas):
        p = rela_off + i * 24
        w64(p, roff); w64(p + 8, (rsym << 32) | rtype); w64(p + 16, radd)
    # JUMP_SLOT for the PLT GOT slot.
    w64(jmprel_off, got_va)
    w64(jmprel_off + 8, (sym_index["td_hal_submit"] << 32) | 1026)
    w64(jmprel_off + 16, 0)

    # --- section headers: null, .text, .data, .dynamic, .dynsym,
    #     .dynstr, .rela.dyn, .shstrtab ---
    buf[shstr_off:shstr_off + len(shstr)] = shstr
    def shdr(idx, name, shtype, flags, addr, off_, size, al,
             link=0, info=0, entsize=0):
        p = sh_off + idx * 64
        w32(p, shstr.index(name.encode())); w32(p + 4, shtype)
        w64(p + 8, flags)
        w64(p + 16, addr); w64(p + 24, off_); w64(p + 32, size)
        w32(p + 40, link); w32(p + 44, info)
        w64(p + 48, al); w64(p + 56, entsize)
    shdr(1, ".text", 1, 0x6, text_off, text_off, text_size, 16)
    shdr(2, ".data", 1, 0x3, data_off, data_off, data_size, 8)
    shdr(3, ".dynamic", 6, 0x3, dyn_off, dyn_off, 13 * 16, 8,
         link=5, entsize=16)
    shdr(4, ".dynsym", 11, 0x2, sym_off, sym_off, sym_count * 24, 8,
         link=5, info=1, entsize=24)
    shdr(5, ".dynstr", 3, 0x2, str_off_file, str_off_file,
         len(strtab), 1)
    shdr(6, ".rela.dyn", 4, 0x2, rela_off, rela_off,
         rela_count * 24 + 24, 8, link=4, entsize=24)
    shdr(7, ".shstrtab", 3, 0, 0, shstr_off, len(shstr), 1)
    return bytes(buf)


def write_apk(sample_path, so_bytes, out_path):
    src = zipfile.ZipFile(sample_path)
    align = {"AndroidManifest.xml": 4, "resources.arsc": 4}
    with open(out_path, "wb") as f:
        dst = zipfile.ZipFile(f, "w", zipfile.ZIP_STORED)
        for info in src.infolist():
            data = src.read(info.filename)
            if info.filename.endswith(".so"):
                data = so_bytes
            want = 4096 if info.filename.endswith(".so") \
                else align.get(info.filename, 1)
            zi = zipfile.ZipInfo(info.filename,
                                 date_time=(1980, 1, 1, 0, 0, 0))
            zi.compress_type = zipfile.ZIP_STORED
            zi.create_system = 3
            if want > 1:
                pos = f.tell()
                pad = (-(pos + 30 + len(info.filename))) % want
                if 0 < pad < 4:
                    pad += want
                if pad:
                    zi.extra = struct.pack("<HH", 0xD935, pad - 4) \
                        + b"\x00" * (pad - 4)
            dst.writestr(zi, data)
        dst.close()


def main():
    sample, outdir = sys.argv[1], sys.argv[2]
    os.makedirs(outdir, exist_ok=True)
    for variant, name in [("good", "good.apk"),
                          ("slot-zero", "slot-zero.apk"),
                          ("desc-nonnull", "desc-nonnull.apk"),
                          ("direct-impl", "direct-impl.apk")]:
        write_apk(sample, build_so(variant),
                  os.path.join(outdir, name))
    with open(os.path.join(outdir, "good.mk"), "w") as f:
        f.write("# fixture target manifest\n"
                "target=android-native-aarch64\n"
                "carrier=native\n"
                "driver=src/hal/android_native.ast\n"
                "m2=examples/hal-m2\n")
    with open(os.path.join(outdir, "bad.mk"), "w") as f:
        f.write("target=android-activity-aarch64\n"
                "carrier=activity\n"
                "driver=src/hal/android_activity.ast\n"
                "m2=examples/hal-m2\n")
    print("fixtures written to", outdir)


if __name__ == "__main__":
    main()
