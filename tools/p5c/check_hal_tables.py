#!/usr/bin/env python3
# P5c independent HAL table check: read the final .so bytes alone
# (ELF64 sections + symtab + .rela.dyn, parsed here from the ELF
# spec, sharing no code with the emitter) and prove:
#   * the three td_hal_ops_table_* are 64B, every slot carries an
#     R_AARCH64_RELATIVE relocation whose addend is the expected
#     impl symbol address, and the file bytes at the slot already
#     hold that link-time address;
#   * td_hal_targets is 192B: three descriptors (target_id string,
#     flags, name/arch strings, ops pointer) + a NULL terminator
#     with no relocations;
#   * the wrapper symbols exist.
# Mutation self-test (--mutate <so> <out>): remove one ops slot
# in a copy (zero its RELATIVE addend and file bytes; zeroing the
# file bytes alone would not be a semantic mutation, since the
# loader recomputes the slot from the addend); checking the copy
# must FAIL naming the slot, and so must the independent verifier
# in src/verify on an APK carrying the mutated .so.
import struct
import sys

SLOTS = ["probe", "init", "alloc", "copy", "submit", "wait_fence",
         "fill_launch", "query_info"]
TABLES = {
    "td_hal_ops_table_android_native": [
        "td_hal_impl_android_native_probe",
        "td_hal_impl_android_native_init",
        "td_hal_impl_common_alloc",
        "td_hal_impl_common_copy",
        "td_hal_impl_android_native_submit",
        "td_hal_impl_common_wait_fence",
        "td_hal_impl_android_native_fill_launch",
        "td_hal_impl_common_query_info",
    ],
    "td_hal_ops_table_android_activity": [
        "td_hal_impl_android_activity_probe",
        "td_hal_impl_android_activity_init",
        "td_hal_impl_common_alloc",
        "td_hal_impl_common_copy",
        "td_hal_impl_android_activity_submit",
        "td_hal_impl_common_wait_fence",
        "td_hal_impl_android_activity_fill_launch",
        "td_hal_impl_common_query_info",
    ],
    "td_hal_ops_table_linux_elf": [
        "td_hal_impl_linux_elf_probe",
        "td_hal_impl_linux_elf_init",
        "td_hal_impl_common_alloc",
        "td_hal_impl_common_copy",
        "td_hal_impl_linux_elf_submit",
        "td_hal_impl_common_wait_fence",
        "td_hal_impl_linux_elf_fill_launch",
        "td_hal_impl_common_query_info",
    ],
}
TARGETS = [
    ("android-native-aarch64", 2, "td_hal_ops_table_android_native"),
    ("android-activity-aarch64", 5, "td_hal_ops_table_android_activity"),
    ("linux-elf-aarch64", 8, "td_hal_ops_table_linux_elf"),
]
WRAPPERS = ["td_hal_probe", "td_hal_init", "td_hal_alloc", "td_hal_copy",
            "td_hal_submit", "td_hal_wait_fence", "td_hal_fill_launch",
            "td_hal_query_info", "td_hal_free", "td_hal_last_error",
            "td_hal_select_target", "td_hal_on_frame_presented",
            "td_hal_m2_start", "td_hal_m2_run_host", "td_hal_m2_run_device",
            "td_hal_ops_table", "td_hal_current_target"]


class Elf:
    def __init__(self, data):
        self.data = data
        if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
            raise ValueError("not ELF64 little-endian")
        (self.shoff,) = struct.unpack_from("<Q", data, 0x28)
        (self.shentsize, self.shnum, self.shstrndx) = \
            struct.unpack_from("<HHH", data, 0x3A)
        self.sections = []
        for i in range(self.shnum):
            off = self.shoff + i * self.shentsize
            name, typ, flags, addr, offset, size, link, info, align, \
                entsize = struct.unpack_from("<IIQQQQIIQQ", data, off)
            self.sections.append(dict(name=name, type=typ, addr=addr,
                                      offset=offset, size=size, link=link,
                                      entsize=entsize))
        shstr = self.sections[self.shstrndx]
        for sec in self.sections:
            sec["sname"] = self.cstr(shstr["offset"] + sec["name"])
        self.symbols = {}
        for sec in self.sections:
            if sec["type"] != 2:  # SHT_SYMTAB
                continue
            strtab = self.sections[sec["link"]]
            for i in range(sec["size"] // sec["entsize"]):
                off = sec["offset"] + i * sec["entsize"]
                name, info, other, shndx, value, size = \
                    struct.unpack_from("<IBBHQQ", data, off)
                if name:
                    self.symbols[self.cstr(strtab["offset"] + name)] = \
                        dict(value=value, size=size, shndx=shndx)
        self.relocs = {}  # offset -> (type, addend)
        for sec in self.sections:
            if sec["sname"] != ".rela.dyn":
                continue
            for i in range(sec["size"] // sec["entsize"]):
                off = sec["offset"] + i * sec["entsize"]
                r_offset, r_info, r_addend = \
                    struct.unpack_from("<QQq", data, off)
                self.relocs[r_offset] = (r_info & 0xFFFFFFFF, r_addend)

    def cstr(self, off):
        end = self.data.index(b"\0", off)
        return self.data[off:end].decode()

    def file_off(self, vaddr):
        for sec in self.sections:
            if sec["addr"] and sec["addr"] <= vaddr < \
                    sec["addr"] + sec["size"]:
                return sec["offset"] + (vaddr - sec["addr"])
        raise ValueError(f"vaddr {vaddr:#x} not in any section")

    def u64_at_vaddr(self, vaddr):
        return struct.unpack_from("<Q", self.data,
                                  self.file_off(vaddr))[0]

    def string_at_vaddr(self, vaddr):
        return self.cstr(self.file_off(vaddr))


def check(path):
    errors = []
    elf = Elf(open(path, "rb").read())

    def sym(name):
        s = elf.symbols.get(name)
        if s is None:
            errors.append(f"missing symbol {name}")
        return s

    for name in WRAPPERS:
        sym(name)
    for table, impls in TABLES.items():
        t = sym(table)
        if t is None:
            continue
        if t["size"] != 64:
            errors.append(f"{table}: size {t['size']} != 64")
        for i, impl in enumerate(impls):
            slot_addr = t["value"] + i * 8
            want = sym(impl)
            if want is None:
                continue
            rel = elf.relocs.get(slot_addr)
            if rel is None:
                errors.append(f"{table}.{SLOTS[i]}: no relocation")
                continue
            if rel[0] != 1027:
                errors.append(f"{table}.{SLOTS[i]}: reloc type "
                              f"{rel[0]} != R_AARCH64_RELATIVE")
            if rel[1] != want["value"]:
                errors.append(f"{table}.{SLOTS[i]}: addend "
                              f"{rel[1]:#x} != {impl} {want['value']:#x}")
            file_bytes = elf.u64_at_vaddr(slot_addr)
            if file_bytes != want["value"]:
                errors.append(f"{table}.{SLOTS[i]}: file bytes "
                              f"{file_bytes:#x} != {impl} "
                              f"{want['value']:#x} (zeroed or stale slot)")
    targets = sym("td_hal_targets")
    if targets is not None:
        if targets["size"] != 192:
            errors.append(f"td_hal_targets: size {targets['size']} != 192")
        for i, (tid, flags, table) in enumerate(TARGETS):
            base = targets["value"] + i * 48
            for field, off in (("target_id", 0), ("name", 16),
                               ("arch", 24), ("ops", 32)):
                rel = elf.relocs.get(base + off)
                if rel is None or rel[0] != 1027:
                    errors.append(f"descriptor {tid}.{field}: "
                                  "no RELATIVE relocation")
                    continue
                if elf.u64_at_vaddr(base + off) != rel[1]:
                    errors.append(f"descriptor {tid}.{field}: file "
                                  "bytes != relocation addend")
                if field == "target_id" and \
                        elf.string_at_vaddr(rel[1]) != tid:
                    errors.append(f"descriptor {i}.target_id: "
                                  f"{elf.string_at_vaddr(rel[1])!r} "
                                  f"!= {tid!r}")
                if field == "arch" and \
                        elf.string_at_vaddr(rel[1]) != "aarch64":
                    errors.append(f"descriptor {tid}.arch != aarch64")
                if field == "name" and not elf.string_at_vaddr(rel[1]):
                    errors.append(f"descriptor {tid}.name empty")
                if field == "ops":
                    want = sym(table)
                    if want and rel[1] != want["value"]:
                        errors.append(f"descriptor {tid}.ops != {table}")
            got_flags = struct.unpack_from(
                "<I", elf.data, elf.file_off(base + 8))[0]
            if got_flags != flags:
                errors.append(f"descriptor {tid}.flags {got_flags} "
                              f"!= {flags}")
        term = targets["value"] + 3 * 48
        for off in range(0, 48, 8):
            if elf.u64_at_vaddr(term + off) != 0:
                errors.append(f"NULL terminator +{off} nonzero")
            if term + off in elf.relocs:
                errors.append(f"NULL terminator +{off} has relocation")
    return errors


def main(argv):
    if len(argv) == 4 and argv[1] == "--mutate":
        # Remove the submit slot of the native table: zero the
        # RELATIVE addend that fills it and the file bytes.
        data = bytearray(open(argv[2], "rb").read())
        elf = Elf(bytes(data))
        table = elf.symbols["td_hal_ops_table_android_native"]
        slot = table["value"] + 4 * 8
        off = elf.file_off(slot)
        data[off:off + 8] = b"\0" * 8
        found = False
        for sec in elf.sections:
            if sec["sname"] != ".rela.dyn":
                continue
            for i in range(sec["size"] // sec["entsize"]):
                roff = sec["offset"] + i * sec["entsize"]
                r_offset, r_info, r_addend = \
                    struct.unpack_from("<QQq", data, roff)
                if r_offset == slot:
                    struct.pack_into("<q", data, roff + 16, 0)
                    found = True
        if not found:
            print("mutate: no relocation for submit slot",
                  file=sys.stderr)
            return 1
        open(argv[3], "wb").write(data)
        print(f"mutated copy written: {argv[3]} "
              "(td_hal_ops_table_android_native.submit removed)")
        return 0
    if len(argv) != 2:
        print(__doc__)
        return 2
    errors = check(argv[1])
    if errors:
        for e in errors:
            print(f"FAIL {e}")
        return 1
    print(f"PASS HAL tables/descriptors in {argv[1]} "
          "(3x8 slots RELATIVE->impl, 3 descriptors + NULL)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
