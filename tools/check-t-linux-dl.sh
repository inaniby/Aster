#!/bin/sh
# Linux 基本库 动态库 check: stdlib-t-linux/动态库.t (dlopen/dlsym/
# dlclose/dlerror + typed indirect calls, incl. the C int
# 调用整数函数 shape) and the @外部函数 declaration form
# (direct PLT import, DT_NEEDED from the declared library name
# through the linker's explicit-needed channel).
#
# --linux 档: the probe references the dl primitives, so the linker
# must emit PLT imports for dlopen/dlsym/dlclose/dlerror with
# DT_NEEDED libdl.so + libc.so (libdl derived by ndkLibraryFor,
# same table the .so; libc.so rides along so bionic loads it at
# startup — dlopen of a not-yet-loaded libc.so is refused with a
# TLS IE access model error, device-verified),
# writer uses) and eager binding (DT_BIND_NOW). Verified two ways:
#   1. structurally, by the independent ELF parser below (derived
#      from the ELF64 spec: DT_NEEDED set, undefined .dynsym entries,
#      R_AARCH64_JUMP_SLOT relocations naming them, .gnu.hash chain
#      covering every dynsym index a relocation uses);
#   2. by running it under qemu-aarch64 with a crafted sysroot:
#      /system/bin/linker64 is the host aarch64 glibc ld.so and
#      lib/libdl.so symlinks the host glibc libc.so.6 (glibc >= 2.34
#      exports dlopen from libc itself), so the exact artifact bytes
#      run against a real dynamic linker + real libc. The probe then
#      dlopens libc by path and calls strlen/atol/abs/labs/getpid/
#      strnlen/strncmp/strdup/fabs for real. On the phone the same
#      artifact runs against bionic linker64 + libdl.so and dlopens
#      /system/lib64/libc.so (the probe tries that path first).
# @外部函数 probe: declarations for strlen/atol/abs/atoi/
# strncmp/strdup/srand/rand (libc.so), fabs/pow (libm.so.6 — a
# name the symbol-derivation table would never produce, proving
# the explicit-needed channel: DT_NEEDED must carry libm.so.6
# and not libm.so) and labs (library omitted, derived libc.so).
# Covers 整数/长整数/文本/小数/空 parameter and return types,
# positional and named (函数名=/库名=) spellings. The static
# shape must refuse the declaration by name; unknown types,
# non-@静态 and non-empty bodies are named compile errors.
# Cold-item probe (ext3, 2026-12-20 外部函数线): stack-passed
# arguments (integer/FP/mixed/variadic/callback), @外部结构体
# pass/return (8/12/24B, HFA double/float/quad, mixed, bool-as-
# int, composite/HFA spill and stack forms, null as zero),
# TLS @外部变量 (线程局部=真: TLSDESC + undefined STT_TLS,
# pthread isolation) against a self-built C probe
# library (aarch64-linux-gnu-gcc; named SKIP without it), and
# instance-method context callbacks (qsort_r). The C probe is
# the independent AAPCS64 witness: it is compiled by GCC from
# the C declarations, never derived from the emitter. Named
# refusals cover struct text/nested/array/base/generic fields,
# struct+variadic, struct external variable, TLS static shape
# and TLS/non-TLS conflict, virtual instance callback and
# misplaced @外部结构体. ASTER_OLD (a pre-this-line binary,
# e.g. built from the base commit in a clean worktree with
# cmake -S. -B build-cmake -DCMAKE_CXX_FLAGS="-O2 -Werror"
# && cmake --build build-cmake -j1 --target aster) must fail
# ext3 and keep hello byte-identical (old-fail / new-pass).
# Edge probe (ext2, 2026-12-20 dl3): 单精度小数 sqrtf/fabsf
# (s registers), 逻辑型 isalpha (nonzero normalized to 真) and
# bool-as-int argument, variadic snprintf （变参=真， mixed
# 整数/文本/小数/长整数/字符 plus 单精度/逻辑型 promotion),
# callback pointer 动态库.取方法地址 feeding qsort, @外部变量
# environ/optind/optarg (GOT + GLOB_DAT), and the dynamic
# 调用单精度函数 shape. Named refusals cover variadic arity/
# type errors, non-variadic extra arguments, @外部变量 static
# shape and callback virtual/ambiguous overloads; an unused
# declaration probe proves gc drops the import and DT_NEEDED.
# --linux-static 档: no interpreter, so 打开 must fail by name
# (invalid library + 取错误信息 naming the static shape), never
# crash; indirect calls through a 0 address answer 0/empty.
# No-regression: hello (no 动态库) keeps zero DT_NEEDED
# (check-t-linux-pie.py asserts it) and, when ASTER_OLD names a
# pre-@外部函数 binary, the exact same file size; the old binary
# must also fail to build the @外部函数 probe (old-fail / new-pass).
# bionic errno (2026-12-20 真机 CANNOT LINK: bionic exports
# no errno variable, errno is (*__errno())): @外部变量
# ([[errno]], [[libc.so]], 线程局部=真) must lower to a
# __errno() PLT import + i32 load/store, never an undefined
# errno TLS/data symbol; @外部函数 __errno_location against
# libc.so imports __errno likewise. The qemu sysroot's
# libc.so is therefore a tiny bionic stand-in shim (defines
# __errno forwarding to glibc __errno_location, DT_NEEDED
# libc.so.6 for everything else), so the exact Android-target
# bytes run on the host. ASTER_OLD_ERRNO (a pre-fix binary,
# e.g. 07fd824/d2bd100) must FAIL the errno structural check
# the new binary passes (old-fail / new-pass).
# Usage: sh tools/check-t-linux-dl.sh [aster-binary]
set -eu
BIN="${1:-build-linux/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-linux-dl.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"

cat >"$TMP/probe.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 库 : 动态库 = 动态库.打开([[/system/lib64/libc.so]])
        如果 库.是否有效() == 假 则
            库 = 动态库.打开([[/lib/aarch64-linux-gnu/libc.so.6]])
        结束 如果
        如果 库.是否有效() == 假 则
            库 = 动态库.打开([[libc.so.6]])
        结束 如果
        如果 库.是否有效() == 假 则
            库 = 动态库.打开([[libc.so]])
        结束 如果
        如果 库.是否有效() == 假 则
            控制台.输出行([[打开失败:]] + 动态库.取错误信息())
            返回 11
        结束 如果
        变量 地址 : 长整数 = 库.取函数地址([[strlen]])
        如果 地址 == 0 则
            返回 12
        结束 如果
        变量 长度 : 长整数 = 动态库.以文本调用长整数函数(地址, [[hello]])
        控制台.输出行([[strlen=]] + 类型转换.长整数到文本(长度))
        如果 长度 != 5 则
            返回 13
        结束 如果
        地址 = 库.取函数地址([[atol]])
        变量 数值 : 长整数 = 动态库.以文本调用长整数函数(地址, [[12345]])
        控制台.输出行([[atol=]] + 类型转换.长整数到文本(数值))
        如果 数值 != 12345 则
            返回 14
        结束 如果
        地址 = 库.取函数地址([[abs]])
        数值 = 动态库.调用长整数函数(地址, -7)
        控制台.输出行([[abs=]] + 类型转换.长整数到文本(数值))
        如果 数值 != 7 则
            返回 15
        结束 如果
        地址 = 库.取函数地址([[labs]])
        数值 = 动态库.调用长整数函数(地址, -9)
        如果 数值 != 9 则
            返回 16
        结束 如果
        地址 = 库.取函数地址([[getpid]])
        数值 = 动态库.调用长整数函数(地址)
        如果 数值 <= 0 则
            返回 17
        结束 如果
        控制台.输出行([[getpid-ok]])
        地址 = 库.取函数地址([[strnlen]])
        数值 = 动态库.调用长整数函数(地址, 动态库.文本地址([[hello]]), 3)
        控制台.输出行([[strnlen=]] + 类型转换.长整数到文本(数值))
        如果 数值 != 3 则
            返回 18
        结束 如果
        地址 = 库.取函数地址([[strncmp]])
        数值 = 动态库.调用长整数函数(地址, 动态库.文本地址([[abc]]), 动态库.文本地址([[abd]]), 2)
        控制台.输出行([[strncmp=]] + 类型转换.长整数到文本(数值))
        如果 数值 != 0 则
            返回 19
        结束 如果
        地址 = 库.取函数地址([[strdup]])
        变量 副本 : 文本 = 动态库.调用文本函数(地址, [[你好abc]])
        控制台.输出行([[strdup=]] + 副本)
        如果 副本 != [[你好abc]] 则
            返回 20
        结束 如果
        地址 = 库.取函数地址([[fabs]])
        如果 地址 == 0 则
            变量 数学库 : 动态库 = 动态库.打开([[libm.so.6]])
            如果 数学库.是否有效() == 假 则
                数学库 = 动态库.打开([[libm.so]])
            结束 如果
            如果 数学库.是否有效() 则
                地址 = 数学库.取函数地址([[fabs]])
            结束 如果
        结束 如果
        如果 地址 == 0 则
            返回 21
        结束 如果
        变量 小数值 : 小数 = 动态库.调用小数函数(地址, -2.5)
        控制台.输出行([[fabs=]] + 类型转换.小数到文本(小数值))
        如果 小数值 != 2.5 则
            返回 22
        结束 如果
        // 单精度小数动态调用:sqrtf 走 s0
        地址 = 库.取函数地址([[sqrtf]])
        如果 地址 == 0 则
            变量 数学库2 : 动态库 = 动态库.打开([[libm.so.6]])
            如果 数学库2.是否有效() == 假 则
                数学库2 = 动态库.打开([[libm.so]])
            结束 如果
            如果 数学库2.是否有效() 则
                地址 = 数学库2.取函数地址([[sqrtf]])
            结束 如果
        结束 如果
        如果 地址 == 0 则
            返回 60
        结束 如果
        变量 单精度入参 : 单精度小数 = 9.0
        变量 单精度结果 : 单精度小数 = 动态库.调用单精度函数(地址, 单精度入参)
        如果 单精度结果 != 3.0 则
            返回 65
        结束 如果
        控制台.输出行([[sqrtf-ok]])
        // C int 返回:调用整数函数从 w0 读并符号扩展,负数正确
        地址 = 库.取函数地址([[atoi]])
        变量 整数值 : 整数 = 动态库.以文本调用整数函数(地址, [[-123]])
        控制台.输出行([[atoi=]] + 类型转换.整数到文本(整数值))
        如果 整数值 != -123 则
            返回 51
        结束 如果
        变量 扩展值 : 长整数 = 整数值
        如果 扩展值 != -123 则
            返回 52
        结束 如果
        地址 = 库.取函数地址([[abs]])
        整数值 = 动态库.调用整数函数(地址, -7)
        如果 整数值 != 7 则
            返回 53
        结束 如果
        地址 = 库.取函数地址([[strncmp]])
        整数值 = 动态库.调用整数函数(地址, 动态库.文本地址([[abc]]), 动态库.文本地址([[abd]]), 3)
        控制台.输出行([[strncmp-int=]] + 类型转换.整数到文本(整数值))
        如果 整数值 >= 0 则
            返回 54
        结束 如果
        如果 动态库.调用整数函数(0, 1) != 0 则
            返回 55
        结束 如果
        如果 动态库.以文本调用整数函数(0, [[-1]]) != 0 则
            返回 56
        结束 如果
        // 不存在的符号:地址 0,错误信息非空
        地址 = 库.取函数地址([[aster_no_such_symbol_xyz]])
        如果 地址 != 0 则
            返回 23
        结束 如果
        如果 动态库.取错误信息() == "" 则
            返回 24
        结束 如果
        // 空地址调用不跳空
        如果 动态库.调用长整数函数(0, 1) != 0 则
            返回 25
        结束 如果
        如果 动态库.调用文本函数(0, [[x]]) != "" 则
            返回 26
        结束 如果
        如果 库.关闭() == 假 则
            返回 27
        结束 如果
        如果 库.是否有效() 则
            返回 28
        结束 如果
        如果 库.取函数地址([[strlen]]) != 0 则
            返回 29
        结束 如果
        如果 库.关闭() 则
            返回 30
        结束 如果
        // 不存在的库:无效 + 错误信息
        变量 坏库 : 动态库 = 动态库.打开([[/不存在/libaster_no_such.so]])
        如果 坏库.是否有效() 则
            返回 31
        结束 如果
        控制台.输出行([[invalid-ok]])
        返回 0
    结束 方法
结束 类
EOF
cat >"$TMP/static.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 库 : 动态库 = 动态库.打开([[/system/lib64/libc.so]])
        如果 库.是否有效() 则
            返回 41
        结束 如果
        变量 错误 : 文本 = 动态库.取错误信息()
        控制台.输出行([[static-open-failed:]] + 错误)
        如果 错误 == "" 则
            返回 42
        结束 如果
        如果 库.取函数地址([[strlen]]) != 0 则
            返回 43
        结束 如果
        如果 库.关闭() 则
            返回 44
        结束 如果
        如果 动态库.调用长整数函数(0) != 0 则
            返回 45
        结束 如果
        如果 动态库.调用长整数函数(0, 1, 2, 3) != 0 则
            返回 46
        结束 如果
        如果 动态库.以文本调用长整数函数(0, [[hello]]) != 0 则
            返回 47
        结束 如果
        如果 动态库.调用文本函数(0, [[x]]) != "" 则
            返回 48
        结束 如果
        如果 动态库.调用小数函数(0, -2.5) != 0.0 则
            返回 49
        结束 如果
        如果 动态库.调用整数函数(0) != 0 则
            返回 57
        结束 如果
        如果 动态库.调用整数函数(0, 1, 2, 3) != 0 则
            返回 58
        结束 如果
        如果 动态库.以文本调用整数函数(0, [[-1]]) != 0 则
            返回 59
        结束 如果
        变量 零单精度 : 单精度小数 = 1.5
        如果 动态库.调用单精度函数(0, 零单精度) != 0 则
            返回 66
        结束 如果
        控制台.输出行([[static-ok]])
        返回 0
    结束 方法
结束 类
EOF
cat >"$TMP/ext.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[strlen]], [[libc.so]])
    方法 长度(内容: 文本): 长整数
    结束 方法

    @静态
    @外部函数([[atol]], [[libc.so]])
    方法 文本到长整数(内容: 文本): 长整数
    结束 方法

    @静态
    @外部函数([[atoi]], [[libc.so]])
    方法 文本到整数(内容: 文本): 整数
    结束 方法

    @静态
    @外部函数([[abs]], [[libc.so]])
    方法 整数绝对值(数值: 整数): 整数
    结束 方法

    @静态
    @外部函数([[labs]])
    方法 长整数绝对值(数值: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[strncmp]], [[libc.so]])
    方法 比较文本(左: 文本, 右: 文本, 个数: 长整数): 整数
    结束 方法

    @静态
    @外部函数([[strdup]], [[libc.so]])
    方法 复制文本(内容: 文本): 文本
    结束 方法

    @静态
    @外部函数(函数名=[[fabs]], 库名=[[libm.so.6]])
    方法 小数绝对值(数值: 小数): 小数
    结束 方法

    @静态
    @外部函数([[pow]], [[libm.so.6]])
    方法 幂(底数: 小数, 指数: 小数): 小数
    结束 方法

    @静态
    @外部函数([[srand]], [[libc.so]])
    方法 设置随机种子(种子: 整数)
    结束 方法

    @静态
    @外部函数([[rand]], [[libc.so]])
    方法 随机数(): 整数
    结束 方法
结束 类

类 启动类
    @静态
    方法 启动方法(): 整数
        如果 外部C.长度([[hello]]) != 5 则
            返回 61
        结束 如果
        控制台.输出行([[ext-strlen=]] + 类型转换.长整数到文本(外部C.长度([[hello]])))
        如果 外部C.文本到长整数([[12345]]) != 12345 则
            返回 62
        结束 如果
        变量 整数值 : 整数 = 外部C.文本到整数([[-123]])
        控制台.输出行([[ext-atoi=]] + 类型转换.整数到文本(整数值))
        如果 整数值 != -123 则
            返回 63
        结束 如果
        如果 外部C.整数绝对值(-7) != 7 则
            返回 64
        结束 如果
        如果 外部C.长整数绝对值(-9) != 9 则
            返回 65
        结束 如果
        如果 外部C.比较文本([[abc]], [[abd]], 3) >= 0 则
            返回 66
        结束 如果
        如果 外部C.比较文本([[abc]], [[abd]], 2) != 0 则
            返回 67
        结束 如果
        变量 副本 : 文本 = 外部C.复制文本([[你好abc]])
        控制台.输出行([[ext-strdup=]] + 副本)
        如果 副本 != [[你好abc]] 则
            返回 68
        结束 如果
        如果 外部C.小数绝对值(-2.5) != 2.5 则
            返回 69
        结束 如果
        如果 外部C.幂(2.0, 10.0) != 1024.0 则
            返回 70
        结束 如果
        外部C.设置随机种子(42)
        变量 第一 : 整数 = 外部C.随机数()
        外部C.设置随机种子(42)
        如果 外部C.随机数() != 第一 则
            返回 71
        结束 如果
        控制台.输出行([[ext-ok]])
        返回 0
    结束 方法
结束 类
EOF

# ---- --linux 档:构建 + 独立结构校验 ----
"$BIN" build-t --linux "$TMP/probe.t" -o "$TMP/probe" >"$TMP/build.log" 2>&1
python3 - "$TMP/probe" <<'PY'
import struct, sys
path = sys.argv[1]
data = open(path, "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 1
(e_type, e_machine) = struct.unpack_from("<HH", data, 16)
assert e_type == 3 and e_machine == 183, (e_type, e_machine)
e_phoff, = struct.unpack_from("<Q", data, 32)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
ph = [struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * 56)
      for i in range(e_phnum)]
# vaddr -> file offset through PT_LOAD (base 0 here, but do it properly)
def off_of(vaddr):
    for t, f, off, va, pa, fsz, msz, al in ph:
        if t == 1 and va <= vaddr < va + fsz:
            return off + (vaddr - va)
    raise AssertionError(f"vaddr {vaddr:#x} not in any PT_LOAD")
interp = [p for p in ph if p[0] == 3]
assert interp, "missing PT_INTERP"
_, _, ioff, _, _, ifsz, _, _ = interp[0]
assert data[ioff:ioff + ifsz].rstrip(b"\0") == b"/system/bin/linker64"
dyn = [p for p in ph if p[0] == 2]
assert dyn, "missing PT_DYNAMIC"
_, _, doff, _, _, dfsz, _, _ = dyn[0]
tags = []
for i in range(dfsz // 16):
    tag, val = struct.unpack_from("<qQ", data, doff + i * 16)
    tags.append((tag, val))
    if tag == 0:
        break
tagmap = {}
for tag, val in tags:
    tagmap.setdefault(tag, []).append(val)
assert 0 in tagmap, "DT_NULL missing"
strtab = off_of(tagmap[5][0]); strsz = tagmap[10][0]
def dynstr(n):
    end = data.index(b"\0", strtab + n)
    return data[strtab + n:end].decode()
needed = [dynstr(v) for v in tagmap.get(1, [])]
assert needed == ["libdl.so", "libc.so"], f"DT_NEEDED={needed}, want [libdl.so, libc.so]"
assert 24 in tagmap or (30 in tagmap and tagmap[30][0] & 8), \
    "no DT_BIND_NOW / DT_FLAGS DF_BIND_NOW (eager binding)"
assert tagmap.get(0x6FFFFFFB, [0])[0] & 0x08000000, "DT_FLAGS_1 PIE missing"
assert 22 not in tagmap, "DT_TEXTREL present"
# .dynsym: undefined GLOBAL FUNC imports for the four dl entry points
symtab = off_of(tagmap[6][0])
# dynsym count from .gnu.hash (the way loaders derive it):
# nbuckets, symoffset, bloom_size, bloom_shift, bloom[], buckets[], chain[]
ghoff = off_of(tagmap[0x6FFFFEF5][0])
nbuckets, symoffset, bloom_size, bloom_shift = struct.unpack_from(
    "<IIII", data, ghoff)
buckets_at = ghoff + 16 + bloom_size * 8
buckets = struct.unpack_from("<%dI" % nbuckets, data, buckets_at)
chain_at = buckets_at + nbuckets * 4
count = symoffset
for b in buckets:
    if b == 0:
        continue
    i = b
    while True:
        h, = struct.unpack_from("<I", data, chain_at + (i - symoffset) * 4)
        i += 1
        if h & 1:
            break
    count = max(count, i)
def gnu_hash(name):
    h = 5381
    for c in name.encode():
        h = (h * 33 + c) & 0xFFFFFFFF
    return h
syms = []
for i in range(count):
    name, info, other, shndx, value, size = struct.unpack_from(
        "<IBBHQQ", data, symtab + i * 24)
    syms.append((dynstr(name) if name else "", info, shndx))
undef = {n for n, info, shndx in syms if n and shndx == 0}
assert undef == {"dlopen", "dlsym", "dlclose", "dlerror"}, \
    f"undefined dynsym={sorted(undef)}"
for n, info, shndx in syms:
    if n in undef:
        assert info == 0x12, f"{n} st_info={info:#x}, want GLOBAL FUNC"
        # gnu.hash chain must carry this symbol's hash (loaders walk it)
        idx = [s[0] for s in syms].index(n)
        h, = struct.unpack_from("<I", data,
                                chain_at + (idx - symoffset) * 4)
        assert (h & ~1) == (gnu_hash(n) & ~1), f"{n} gnu.hash chain wrong"
# .rela.dyn: one R_AARCH64_JUMP_SLOT (1026) per import, slots in a
# writable PT_LOAD; RELATIVE (1027) entries, if any, come first and
# DT_RELACOUNT counts exactly them.
assert 7 in tagmap and 8 in tagmap, "DT_RELA/DT_RELASZ missing"
rela = off_of(tagmap[7][0]); relasz = tagmap[8][0]
assert tagmap[9][0] == 24, "DT_RELAENT != 24"
slots = {}
relcount = 0
seen_nonrelative = False
for i in range(relasz // 24):
    r_off, r_info, r_add = struct.unpack_from("<QQq", data, rela + i * 24)
    r_sym, r_type = r_info >> 32, r_info & 0xFFFFFFFF
    if r_type == 1027:
        assert not seen_nonrelative, "RELATIVE after JUMP_SLOT"
        assert r_sym == 0
        relcount += 1
    elif r_type == 1026:
        seen_nonrelative = True
        assert r_sym < count, f"JUMP_SLOT sym {r_sym} >= dynsym count {count}"
        slots[syms[r_sym][0]] = r_off
        assert any(t == 1 and (f & 2) and va <= r_off < va + msz
                   for t, f, off, va, pa, fsz, msz, al in ph), \
            f"GOT slot for {syms[r_sym][0]} not in a writable PT_LOAD"
    else:
        raise AssertionError(f"unexpected rela type {r_type}")
assert set(slots) == undef, f"JUMP_SLOT symbols={sorted(slots)}"
assert tagmap.get(0x6FFFFFF9, [0])[0] == relcount, \
    f"DT_RELACOUNT={tagmap.get(0x6FFFFFF9)} vs {relcount} RELATIVE"
print(f"structure ok: DT_NEEDED={needed} imports={sorted(undef)} "
      f"dynsym={count} rela={relasz // 24} (relative={relcount})")
PY
echo "PASS --linux 动态库 PLT 导入结构 (DT_NEEDED libdl.so+libc.so + JUMP_SLOT + BIND_NOW)"

# ---- --linux 档:qemu + glibc sysroot 真跑 ----
SYSROOT_SRC=/usr/aarch64-linux-gnu/lib
if [ -f "$SYSROOT_SRC/ld-linux-aarch64.so.1" ] && [ -f "$SYSROOT_SRC/libc.so.6" ] \
   && command -v qemu-aarch64 >/dev/null 2>&1; then
    SYS="$TMP/sysroot"
    mkdir -p "$SYS/system/bin" "$SYS/lib/aarch64-linux-gnu" "$SYS/usr/lib"
    cp "$SYSROOT_SRC/ld-linux-aarch64.so.1" "$SYS/system/bin/linker64"
    ln -s "$SYSROOT_SRC/libc.so.6" "$SYS/lib/libdl.so"
    ln -s "$SYSROOT_SRC/libc.so.6" "$SYS/lib/libc.so"
    if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
        # bionic libc.so stand-in: bionic exports __errno()
        # and no errno variable; glibc is the mirror image.
        # The shim defines __errno forwarding to glibc's
        # __errno_location (same TLS slot the C probe library
        # writes through errno), and its DT_NEEDED libc.so.6
        # keeps every other libc symbol resolvable through
        # the transitive scope, exactly as bionic's libc.so
        # would provide them itself.
        cat >"$TMP/bionic-libc-shim.c" <<'EOF'
extern int *__errno_location(void);
int *__errno(void) { return __errno_location(); }
EOF
        rm "$SYS/lib/libc.so"
        aarch64-linux-gnu-gcc -O2 -fPIC -shared -nostdlib \
            -Wl,-soname,libc.so -o "$SYS/lib/libc.so" \
            "$TMP/bionic-libc-shim.c" -L"$SYSROOT_SRC" -lc
    fi
    ln -s "$SYSROOT_SRC/libc.so.6" "$SYS/lib/aarch64-linux-gnu/libc.so.6"
    ln -s "$SYSROOT_SRC/ld-linux-aarch64.so.1" "$SYS/lib/ld-linux-aarch64.so.1"
    if [ -e "$SYSROOT_SRC/libm.so.6" ]; then
        ln -s "$SYSROOT_SRC/libm.so.6" "$SYS/lib/aarch64-linux-gnu/libm.so.6"
        ln -s "$SYSROOT_SRC/libm.so.6" "$SYS/lib/libm.so.6"
    fi
    set +e
    out=$(qemu-aarch64 -L "$SYS" "$TMP/probe" 2>"$TMP/probe.err")
    code=$?
    set -e
    echo "$out"
    [ "$code" = 0 ] || { echo "FAIL probe exit=$code"; cat "$TMP/probe.err"; exit 1; }
    for want in "strlen=5" "atol=12345" "abs=7" "getpid-ok" "strnlen=3" \
                "strncmp=0" "strdup=你好abc" "fabs=2.5" "atoi=-123" \
                "invalid-ok"; do
        case "$out" in
            *"$want"*) ;;
            *) echo "FAIL probe output missing: $want"; exit 1 ;;
        esac
    done
    echo "PASS --linux 动态库 qemu 真跑 (dlopen libc, strlen/atol/abs/getpid/strnlen/strncmp/strdup/fabs/atoi 整数符号扩展)"
else
    echo "SKIP qemu dlopen run: no aarch64 glibc sysroot / qemu-aarch64 on this host"
fi

# ---- @外部函数:--linux 档构建 + 结构校验 + qemu 真跑 ----
"$BIN" build-t --linux "$TMP/ext.t" -o "$TMP/ext" >"$TMP/build-ext.log" 2>&1
python3 - "$TMP/ext" <<'PY'
import struct, sys
path = sys.argv[1]
data = open(path, "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 1
(e_type, e_machine) = struct.unpack_from("<HH", data, 16)
assert e_type == 3 and e_machine == 183, (e_type, e_machine)
e_phoff, = struct.unpack_from("<Q", data, 32)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
ph = [struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * 56)
      for i in range(e_phnum)]
def off_of(vaddr):
    for t, f, off, va, pa, fsz, msz, al in ph:
        if t == 1 and va <= vaddr < va + fsz:
            return off + (vaddr - va)
    raise AssertionError(f"vaddr {vaddr:#x} not in any PT_LOAD")
dyn = [p for p in ph if p[0] == 2]
assert dyn, "missing PT_DYNAMIC"
_, _, doff, _, _, dfsz, _, _ = dyn[0]
tagmap = {}
for i in range(dfsz // 16):
    tag, val = struct.unpack_from("<qQ", data, doff + i * 16)
    tagmap.setdefault(tag, []).append(val)
    if tag == 0:
        break
strtab = off_of(tagmap[5][0])
def dynstr(n):
    end = data.index(b"\0", strtab + n)
    return data[strtab + n:end].decode()
needed = [dynstr(v) for v in tagmap.get(1, [])]
# Declared library names win over symbol derivation: fabs/pow
# name libm.so.6 (derivation would say libm.so); labs omits the
# library and derives libc.so. No dlopen import, so no libdl.so.
assert needed == ["libc.so", "libm.so.6"], \
    f"DT_NEEDED={needed}, want [libc.so, libm.so.6]"
symtab = off_of(tagmap[6][0])
ghoff = off_of(tagmap[0x6FFFFEF5][0])
nbuckets, symoffset, bloom_size, bloom_shift = struct.unpack_from(
    "<IIII", data, ghoff)
buckets_at = ghoff + 16 + bloom_size * 8
buckets = struct.unpack_from("<%dI" % nbuckets, data, buckets_at)
chain_at = buckets_at + nbuckets * 4
count = symoffset
for b in buckets:
    if b == 0:
        continue
    i = b
    while True:
        h, = struct.unpack_from("<I", data, chain_at + (i - symoffset) * 4)
        i += 1
        if h & 1:
            break
    count = max(count, i)
syms = []
for i in range(count):
    name, info, other, shndx, value, size = struct.unpack_from(
        "<IBBHQQ", data, symtab + i * 24)
    syms.append((dynstr(name) if name else "", info, shndx))
undef = {n for n, info, shndx in syms if n and shndx == 0}
want = {"strlen", "atol", "atoi", "abs", "labs", "strncmp",
        "strdup", "fabs", "pow", "srand", "rand"}
assert undef == want, f"undefined dynsym={sorted(undef)}"
rela = off_of(tagmap[7][0]); relasz = tagmap[8][0]
slots = set()
for i in range(relasz // 24):
    r_off, r_info, r_add = struct.unpack_from("<QQq", data, rela + i * 24)
    r_sym, r_type = r_info >> 32, r_info & 0xFFFFFFFF
    if r_type == 1026:
        slots.add(syms[r_sym][0])
assert slots == want, f"JUMP_SLOT symbols={sorted(slots)}"
print(f"ext structure ok: DT_NEEDED={needed} imports={sorted(undef)}")
PY
echo "PASS @外部函数 PLT 导入结构 (DT_NEEDED libc.so+libm.so.6 显式库名, 无 libm.so/libdl.so)"
if [ -f "$SYSROOT_SRC/ld-linux-aarch64.so.1" ] && [ -f "$SYSROOT_SRC/libc.so.6" ] \
   && command -v qemu-aarch64 >/dev/null 2>&1; then
    set +e
    out=$(qemu-aarch64 -L "$SYS" "$TMP/ext" 2>"$TMP/ext.err")
    code=$?
    set -e
    echo "$out"
    [ "$code" = 0 ] || { echo "FAIL ext exit=$code"; cat "$TMP/ext.err"; exit 1; }
    for want in "ext-strlen=5" "ext-atoi=-123" "ext-strdup=你好abc" "ext-ok"; do
        case "$out" in
            *"$want"*) ;;
            *) echo "FAIL ext output missing: $want"; exit 1 ;;
        esac
    done
    echo "PASS @外部函数 qemu 真跑 (strlen/atol/atoi/abs/labs/strncmp/strdup/fabs/pow/srand/rand)"
else
    echo "SKIP qemu @外部函数 run: no aarch64 glibc sysroot / qemu-aarch64 on this host"
fi

# @外部函数 具名拒绝:静态档 / 未知类型 / 非静态 / 非空方法体
expect_fail() {
    desc="$1"; needle="$2"; shift 2
    set +e
    "$@" >"$TMP/expect-fail.log" 2>&1
    code=$?
    set -e
    [ "$code" != 0 ] || { echo "FAIL $desc unexpectedly succeeded"; exit 1; }
    case "$(cat "$TMP/expect-fail.log")" in
        *"$needle"*) ;;
        *) echo "FAIL $desc error does not name '$needle':"; cat "$TMP/expect-fail.log"; exit 1 ;;
    esac
    echo "PASS @外部函数 具名拒绝: $desc"
}
expect_fail "静态档" "动态链接器" \
    "$BIN" build-t --linux-static "$TMP/ext.t" -o "$TMP/ext-static"
cat >"$TMP/ext-bad-type.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[strlen]], [[libc.so]])
    方法 长度(内容: 字符): 长整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "未知参数类型 字符" "字符" \
    "$BIN" build-t --linux "$TMP/ext-bad-type.t" -o "$TMP/ext-bad-type"
cat >"$TMP/ext-bad-static.t" <<'EOF'
类 外部C
    @外部函数([[strlen]], [[libc.so]])
    方法 长度(内容: 文本): 长整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "非静态" "静态" \
    "$BIN" build-t --linux "$TMP/ext-bad-static.t" -o "$TMP/ext-bad-static"
cat >"$TMP/ext-bad-body.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[strlen]], [[libc.so]])
    方法 长度(内容: 文本): 长整数
        返回 0
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "非空方法体" "空" \
    "$BIN" build-t --linux "$TMP/ext-bad-body.t" -o "$TMP/ext-bad-body"

cat >"$TMP/ext2.t" <<'EOF'
类 外部C2
    @静态
    @外部函数([[sqrtf]], [[libm.so.6]])
    方法 单精度开方(数值: 单精度小数): 单精度小数
    结束 方法

    @静态
    @外部函数([[fabsf]], [[libm.so.6]])
    方法 单精度绝对值(数值: 单精度小数): 单精度小数
    结束 方法

    @静态
    @外部函数([[isalpha]], [[libc.so]])
    方法 是字母(字符码: 整数): 逻辑型
    结束 方法

    @静态
    @外部函数([[abs]], [[libc.so]])
    方法 逻辑到整数(值: 逻辑型): 整数
    结束 方法

    @静态
    @外部函数([[malloc]], [[libc.so]])
    方法 分配内存(大小: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[memcmp]], [[libc.so]])
    方法 比较内存(左: 长整数, 右: 长整数, 个数: 长整数): 整数
    结束 方法

    @静态
    @外部函数([[strdup]], [[libc.so]])
    方法 指针到文本(指针: 长整数): 文本
    结束 方法

    @静态
    @外部函数([[snprintf]], [[libc.so]], 变参=真)
    方法 格式化(缓冲区: 长整数, 大小: 长整数, 格式: 文本): 整数
    结束 方法

    @静态
    @外部函数([[qsort]], [[libc.so]])
    方法 快速排序(基址: 长整数, 个数: 长整数, 元素大小: 长整数, 比较器: 长整数)
    结束 方法
结束 类

类 外部变量表
    @静态
    @外部变量([[environ]], [[libc.so]])
    变量 环境表: 长整数

    @静态
    @外部变量(变量名=[[optind]], 库名=[[libc.so]])
    变量 选项索引: 整数

    @静态
    @外部变量([[optarg]], [[libc.so]])
    变量 选项参数: 文本
结束 类

类 排序
    @静态
    方法 比较字节(左: 长整数, 右: 长整数): 整数
        返回 外部C2.比较内存(左, 右, 1)
    结束 方法
结束 类

类 启动类
    @静态
    方法 启动方法(): 整数
        // 单精度小数:s 寄存器入参/返回
        变量 单精度值 : 单精度小数 = 9.0
        变量 开方 : 单精度小数 = 外部C2.单精度开方(单精度值)
        如果 开方 != 3.0 则
            返回 81
        结束 如果
        变量 负单精度 : 单精度小数 = -2.5
        如果 外部C2.单精度绝对值(负单精度) != 2.5 则
            返回 82
        结束 如果
        控制台.输出行([[ext2-sqrtf-ok]])
        // 逻辑型:返回非零规范化为真(isalpha 返回 1024,== 真 成立)
        如果 外部C2.是字母(65) != 真 则
            返回 83
        结束 如果
        如果 外部C2.是字母(48) != 假 则
            返回 84
        结束 如果
        如果 外部C2.逻辑到整数(真) != 1 则
            返回 85
        结束 如果
        如果 外部C2.逻辑到整数(假) != 0 则
            返回 86
        结束 如果
        控制台.输出行([[ext2-bool-ok]])
        // 变参:整数/文本/小数/长整数/字符混排
        变量 缓冲区 : 长整数 = 外部C2.分配内存(128)
        如果 缓冲区 == 0 则
            返回 87
        结束 如果
        变量 长数值 : 长整数 = 1234567890123
        变量 写入 : 整数 = 外部C2.格式化(缓冲区, 128, [[%d-%s-%.2f-%ld-%c]], -42, [[hi]], 2.5, 长数值, 65)
        变量 结果 : 文本 = 外部C2.指针到文本(缓冲区)
        控制台.输出行([[ext2-snprintf=]] + 结果)
        如果 结果 != [[-42-hi-2.50-1234567890123-A]] 则
            返回 88
        结束 如果
        如果 写入 != 27 则
            返回 89
        结束 如果
        // 变参提升:单精度小数提升为小数,逻辑型提升为整数,
        // 整数/浮点寄存器计数独立交错
        变量 单精度参数 : 单精度小数 = 1.5
        外部C2.格式化(缓冲区, 128, [[%d %.1f %d %.1f %s %d]], 1, 单精度参数, 3, 4.5, [[x]], 真)
        结果 = 外部C2.指针到文本(缓冲区)
        控制台.输出行([[ext2-promote=]] + 结果)
        如果 结果 != [[1 1.5 3 4.5 x 1]] 则
            返回 90
        结束 如果
        // 变参零个变参实参
        外部C2.格式化(缓冲区, 128, [[plain]])
        如果 外部C2.指针到文本(缓冲区) != [[plain]] 则
            返回 91
        结束 如果
        控制台.输出行([[ext2-variadic-ok]])
        // 回调指针:qsort 比较器回调 .t @静态 方法
        外部C2.格式化(缓冲区, 128, [[edcba]])
        变量 比较器地址 : 长整数 = 动态库.取方法地址(排序.比较字节)
        如果 比较器地址 == 0 则
            返回 92
        结束 如果
        外部C2.快速排序(缓冲区, 5, 1, 比较器地址)
        结果 = 外部C2.指针到文本(缓冲区)
        控制台.输出行([[ext2-qsort=]] + 结果)
        如果 结果 != [[abcde]] 则
            返回 93
        结束 如果
        控制台.输出行([[ext2-callback-ok]])
        // 外部变量:environ 读,optind 读写,optarg 文本读写
        如果 外部变量表.环境表 == 0 则
            返回 94
        结束 如果
        变量 原索引 : 整数 = 外部变量表.选项索引
        外部变量表.选项索引 = 5
        如果 外部变量表.选项索引 != 5 则
            返回 95
        结束 如果
        外部变量表.选项索引 = 原索引
        如果 外部变量表.选项索引 != 原索引 则
            返回 96
        结束 如果
        外部变量表.选项参数 = [[hello-optarg]]
        如果 外部变量表.选项参数 != [[hello-optarg]] 则
            返回 97
        结束 如果
        控制台.输出行([[ext2-extvar-ok]])
        返回 0
    结束 方法
结束 类
EOF

# ---- @外部函数边角:--linux 档构建 + 结构校验 + qemu 真跑 ----
"$BIN" build-t --linux "$TMP/ext2.t" -o "$TMP/ext2" >"$TMP/build-ext2.log" 2>&1
python3 - "$TMP/ext2" <<'PY'
import struct, sys
path = sys.argv[1]
data = open(path, "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 1
e_phoff, = struct.unpack_from("<Q", data, 32)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
ph = [struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * 56)
      for i in range(e_phnum)]
def off_of(vaddr):
    for t, f, off, va, pa, fsz, msz, al in ph:
        if t == 1 and va <= vaddr < va + fsz:
            return off + (vaddr - va)
    raise AssertionError(f"vaddr {vaddr:#x} not in any PT_LOAD")
dyn = [p for p in ph if p[0] == 2]
assert dyn, "missing PT_DYNAMIC"
_, _, doff, _, _, dfsz, _, _ = dyn[0]
tagmap = {}
for i in range(dfsz // 16):
    tag, val = struct.unpack_from("<qQ", data, doff + i * 16)
    tagmap.setdefault(tag, []).append(val)
    if tag == 0:
        break
strtab = off_of(tagmap[5][0])
def dynstr(n):
    end = data.index(b"\0", strtab + n)
    return data[strtab + n:end].decode()
needed = [dynstr(v) for v in tagmap.get(1, [])]
assert needed == ["libc.so", "libm.so.6"], \
    f"DT_NEEDED={needed}, want [libc.so, libm.so.6]"
symtab = off_of(tagmap[6][0])
ghoff = off_of(tagmap[0x6FFFFEF5][0])
nbuckets, symoffset, bloom_size, bloom_shift = struct.unpack_from(
    "<IIII", data, ghoff)
buckets_at = ghoff + 16 + bloom_size * 8
buckets = struct.unpack_from("<%dI" % nbuckets, data, buckets_at)
chain_at = buckets_at + nbuckets * 4
count = symoffset
for b in buckets:
    if b == 0:
        continue
    i = b
    while True:
        h, = struct.unpack_from("<I", data, chain_at + (i - symoffset) * 4)
        i += 1
        if h & 1:
            break
    count = max(count, i)
syms = []
for i in range(count):
    name, info, other, shndx, value, size = struct.unpack_from(
        "<IBBHQQ", data, symtab + i * 24)
    syms.append((dynstr(name) if name else "", info, shndx))
undef = {n for n, info, shndx in syms if n and shndx == 0}
want_func = {"sqrtf", "fabsf", "isalpha", "abs", "malloc",
             "memcmp", "strdup", "snprintf", "qsort"}
want_obj = {"environ", "optind", "optarg"}
assert undef == want_func | want_obj, \
    f"undefined dynsym={sorted(undef)}"
for n, info, shndx in syms:
    if n in want_func:
        assert info == 0x12, f"{n} st_info={info:#x}, want GLOBAL FUNC"
    if n in want_obj:
        assert info == 0x11, f"{n} st_info={info:#x}, want GLOBAL OBJECT"
rela = off_of(tagmap[7][0]); relasz = tagmap[8][0]
jump, glob = set(), set()
for i in range(relasz // 24):
    r_off, r_info, r_add = struct.unpack_from("<QQq", data, rela + i * 24)
    r_sym, r_type = r_info >> 32, r_info & 0xFFFFFFFF
    if r_type == 1026:
        jump.add(syms[r_sym][0])
    elif r_type == 1025:
        glob.add(syms[r_sym][0])
assert jump == want_func, f"JUMP_SLOT symbols={sorted(jump)}"
assert glob == want_obj, f"GLOB_DAT symbols={sorted(glob)}"
print(f"ext2 structure ok: DT_NEEDED={needed} func={sorted(jump)} obj={sorted(glob)}")
PY
echo "PASS @外部函数边角结构 (JUMP_SLOT 函数 + GLOB_DAT 外部变量, DT_NEEDED libc.so+libm.so.6)"
if [ -f "$SYSROOT_SRC/ld-linux-aarch64.so.1" ] && [ -f "$SYSROOT_SRC/libc.so.6" ] \
   && command -v qemu-aarch64 >/dev/null 2>&1; then
    set +e
    out=$(qemu-aarch64 -L "$SYS" "$TMP/ext2" 2>"$TMP/ext2.err")
    code=$?
    set -e
    echo "$out"
    [ "$code" = 0 ] || { echo "FAIL ext2 exit=$code"; cat "$TMP/ext2.err"; exit 1; }
    for want in "ext2-sqrtf-ok" "ext2-bool-ok" \
                "ext2-snprintf=-42-hi-2.50-1234567890123-A" \
                "ext2-promote=1 1.5 3 4.5 x 1" "ext2-variadic-ok" \
                "ext2-qsort=abcde" "ext2-callback-ok" "ext2-extvar-ok"; do
        case "$out" in
            *"$want"*) ;;
            *) echo "FAIL ext2 output missing: $want"; exit 1 ;;
        esac
    done
    echo "PASS @外部函数边角 qemu 真跑 (单精度/逻辑型/变参 snprintf/回调 qsort/外部变量)"
else
    echo "SKIP qemu @外部函数边角 run: no aarch64 glibc sysroot / qemu-aarch64 on this host"
fi


# ---- 外部函数冷门项 ext3:栈参/结构体/TLS/实例回调 ----
cat >"$TMP/ext3.t" <<'EOF'
@外部结构体
类 点
    变量 横: 整数
    变量 纵: 整数
结束 类

@外部结构体
类 三元组
    变量 甲: 整数
    变量 乙: 整数
    变量 丙: 整数
结束 类

@外部结构体
类 大三元组
    变量 甲: 长整数
    变量 乙: 长整数
    变量 丙: 长整数
结束 类

@外部结构体
类 双小数
    变量 甲: 小数
    变量 乙: 小数
结束 类

@外部结构体
类 三单精度
    变量 甲: 单精度小数
    变量 乙: 单精度小数
    变量 丙: 单精度小数
结束 类

@外部结构体
类 双单精度
    变量 甲: 单精度小数
    变量 乙: 单精度小数
结束 类

@外部结构体
类 混合体
    变量 值: 小数
    变量 数: 长整数
结束 类

@外部结构体
类 带逻辑
    变量 标志: 逻辑型
    变量 值: 长整数
结束 类

@外部结构体
类 四小数
    变量 甲: 小数
    变量 乙: 小数
    变量 丙: 小数
    变量 丁: 小数
结束 类

类 探针
    @静态
    @外部函数([[sum10l]], [[libextprobe.so]])
    方法 十长和(甲: 长整数, 乙: 长整数, 丙: 长整数, 丁: 长整数, 戊: 长整数, 己: 长整数, 庚: 长整数, 辛: 长整数, 壬: 长整数, 癸: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[mix_stack]], [[libextprobe.so]])
    方法 混排栈(甲: 长整数, 乙: 长整数, 丙: 长整数, 丁: 长整数, 戊: 长整数, 己: 长整数, 庚: 长整数, 辛: 长整数, 壬: 整数, 小一: 小数, 单一: 单精度小数, 癸: 整数, 小二: 小数): 长整数
    结束 方法

    @静态
    @外部函数([[fsum_stack]], [[libextprobe.so]])
    方法 浮点栈(小一: 小数, 小二: 小数, 小三: 小数, 小四: 小数, 小五: 小数, 小六: 小数, 小七: 小数, 小八: 小数, 单九: 单精度小数, 长一: 长整数, 小九: 小数, 整一: 整数): 长整数
    结束 方法

    @静态
    @外部函数([[snprintf]], [[libc.so]], 变参=真)
    方法 格式化(缓冲区: 长整数, 大小: 长整数, 格式: 文本): 整数
    结束 方法

    @静态
    @外部函数([[malloc]], [[libc.so]])
    方法 分配内存(大小: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[strdup]], [[libc.so]])
    方法 指针到文本(指针: 长整数): 文本
    结束 方法

    @静态
    @外部函数([[call_cb10]], [[libextprobe.so]])
    方法 调十参回调(回调: 长整数, 基数: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[call_cb_mix]], [[libextprobe.so]])
    方法 调混排回调(回调: 长整数, 基数: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[sum_p]], [[libextprobe.so]])
    方法 点和(值: 点): 长整数
    结束 方法

    @静态
    @外部函数([[mk_p]], [[libextprobe.so]])
    方法 造点(值: 整数): 点
    结束 方法

    @静态
    @外部函数([[sum_t]], [[libextprobe.so]])
    方法 三元和(值: 三元组): 长整数
    结束 方法

    @静态
    @外部函数([[mk_t]], [[libextprobe.so]])
    方法 造三元(值: 整数): 三元组
    结束 方法

    @静态
    @外部函数([[sum_b]], [[libextprobe.so]])
    方法 大三元和(值: 大三元组): 长整数
    结束 方法

    @静态
    @外部函数([[mk_b]], [[libextprobe.so]])
    方法 造大三元(值: 长整数): 大三元组
    结束 方法

    @静态
    @外部函数([[sum_h2d]], [[libextprobe.so]])
    方法 双小数和(值: 双小数): 长整数
    结束 方法

    @静态
    @外部函数([[mk_h2d]], [[libextprobe.so]])
    方法 造双小数(值: 小数): 双小数
    结束 方法

    @静态
    @外部函数([[sum_h3f]], [[libextprobe.so]])
    方法 三单和(值: 三单精度): 长整数
    结束 方法

    @静态
    @外部函数([[mk_h3f]], [[libextprobe.so]])
    方法 造三单(值: 单精度小数): 三单精度
    结束 方法

    @静态
    @外部函数([[sum_mix]], [[libextprobe.so]])
    方法 混合和(值: 混合体): 长整数
    结束 方法

    @静态
    @外部函数([[mk_mix]], [[libextprobe.so]])
    方法 造混合(值: 长整数): 混合体
    结束 方法

    @静态
    @外部函数([[sum_wb]], [[libextprobe.so]])
    方法 带逻辑和(值: 带逻辑): 长整数
    结束 方法

    @静态
    @外部函数([[t_at7]], [[libextprobe.so]])
    方法 七后三元(甲: 长整数, 乙: 长整数, 丙: 长整数, 丁: 长整数, 戊: 长整数, 己: 长整数, 庚: 长整数, 值: 三元组, 尾: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[h2f_partial]], [[libextprobe.so]])
    方法 部分双单(小一: 小数, 小二: 小数, 小三: 小数, 小四: 小数, 小五: 小数, 小六: 小数, 小七: 小数, 值: 双单精度, 尾: 小数, 长一: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[t_stack]], [[libextprobe.so]])
    方法 栈上三元(甲: 长整数, 乙: 长整数, 丙: 长整数, 丁: 长整数, 戊: 长整数, 己: 长整数, 庚: 长整数, 辛: 长整数, 值: 三元组, 尾: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[h3f_stack]], [[libextprobe.so]])
    方法 栈上三单(小一: 小数, 小二: 小数, 小三: 小数, 小四: 小数, 小五: 小数, 小六: 小数, 小七: 小数, 小八: 小数, 值: 三单精度, 尾: 小数): 长整数
    结束 方法

    @静态
    @外部函数([[sum_h4d]], [[libextprobe.so]])
    方法 四小数和(值: 四小数): 长整数
    结束 方法

    @静态
    @外部函数([[mk_h4d]], [[libextprobe.so]])
    方法 造四小数(值: 小数): 四小数
    结束 方法

    @静态
    @外部函数([[tls_thread_isolated]], [[libextprobe.so]])
    方法 线程隔离(): 长整数
    结束 方法

    @静态
    @外部函数([[tls_set]], [[libextprobe.so]])
    方法 设置线程计数(值: 整数)
    结束 方法

    @静态
    @外部函数([[tls_get]], [[libextprobe.so]])
    方法 读取线程计数(): 整数
    结束 方法

    @静态
    @外部函数([[set_errno42]], [[libextprobe.so]])
    方法 设置错误号()
    结束 方法

    @静态
    @外部函数([[get_errno]], [[libextprobe.so]])
    方法 读取错误号(): 整数
    结束 方法

    @静态
    @外部函数([[call_ctx]], [[libextprobe.so]])
    方法 调上下文回调(回调: 长整数, 上下文: 长整数, 甲: 长整数, 乙: 长整数): 长整数
    结束 方法

    @静态
    @外部函数([[qsort_r]], [[libc.so]])
    方法 带上下文排序(基址: 长整数, 个数: 长整数, 元素大小: 长整数, 比较器: 长整数, 上下文: 长整数)
    结束 方法

    @静态
    @外部函数([[memcmp]], [[libc.so]])
    方法 比较内存(左: 长整数, 右: 长整数, 个数: 长整数): 整数
    结束 方法
结束 类

类 线程变量表
    @静态
    @外部变量([[ext_tls_counter]], [[libextprobe.so]], 线程局部=真)
    变量 线程计数: 整数

    @静态
    @外部变量([[ext_tls_long]], [[libextprobe.so]], 线程局部=真)
    变量 线程长数: 长整数

    @静态
    @外部变量([[errno]], [[libc.so]], 线程局部=真)
    变量 错误号: 整数
结束 类

类 回调表
    @静态
    方法 十参和(甲: 长整数, 乙: 长整数, 丙: 长整数, 丁: 长整数, 戊: 长整数, 己: 长整数, 庚: 长整数, 辛: 长整数, 壬: 长整数, 癸: 长整数): 长整数
        返回 甲 + 2 * 乙 + 3 * 丙 + 4 * 丁 + 5 * 戊 + 6 * 己 + 7 * 庚 + 8 * 辛 + 9 * 壬 + 10 * 癸
    结束 方法

    @静态
    方法 混排和(小一: 小数, 小二: 小数, 小三: 小数, 小四: 小数, 小五: 小数, 小六: 小数, 小七: 小数, 小八: 小数, 小九: 小数, 长一: 长整数): 长整数
        如果 小九 != 9.5 则
            返回 -1
        结束 如果
        返回 长一 + 9
    结束 方法
结束 类

类 比较器
    变量 方向: 长整数
    变量 偏移: 长整数

    方法 比较(左: 长整数, 右: 长整数): 整数
        变量 结果: 整数 = 探针.比较内存(左, 右, 1)
        如果 本对象.方向 < 0 则
            结果 = 0 - 结果
        结束 如果
        返回 结果
    结束 方法

    方法 相加(甲: 长整数, 乙: 长整数): 长整数
        返回 甲 + 乙 + 本对象.偏移
    结束 方法
结束 类

类 启动类
    @静态
    方法 启动方法(): 整数
        // 栈上传参:10 个长整数,第 9/10 个在栈上
        如果 探针.十长和(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) != 385 则
            返回 101
        结束 如果
        控制台.输出行([[ext3-stack10-ok]])
        // 混排:整数栈槽与浮点寄存器独立
        变量 单一: 单精度小数 = 2.5
        如果 探针.混排栈(1, 2, 3, 4, 5, 6, 7, 8, 9, 1.5, 单一, 10, 2.5) != 8 + 900 + 10000 + 15 + 250 + 2500 则
            返回 102
        结束 如果
        控制台.输出行([[ext3-stack-mix-ok]])
        // 浮点栈:第 9 个浮点在栈上,整数仍走寄存器
        变量 单九: 单精度小数 = 3.5
        如果 探针.浮点栈(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 单九, 7, 1.5, 9) != 36 + 35 + 700 + 1500 + 90000 则
            返回 103
        结束 如果
        控制台.输出行([[ext3-stack-fp-ok]])
        // 变参栈部分:8 个长整数变参,后 3 个在栈上;小数走 d 寄存器
        变量 缓冲区: 长整数 = 探针.分配内存(256)
        如果 缓冲区 == 0 则
            返回 104
        结束 如果
        探针.格式化(缓冲区, 256, [[%d %d %d %d %d %d %d %d %.1f %.1f]], 1, 2, 3, 4, 5, 6, 7, 8, 2.5, 3.5)
        如果 探针.指针到文本(缓冲区) != [[1 2 3 4 5 6 7 8 2.5 3.5]] 则
            控制台.输出行([[ext3-variadic-stack=]] + 探针.指针到文本(缓冲区))
            返回 105
        结束 如果
        控制台.输出行([[ext3-variadic-stack-ok]])
        // 回调栈参:C 调 .t 十参方法
        变量 回调地址: 长整数 = 动态库.取方法地址(回调表.十参和)
        如果 探针.调十参回调(回调地址, 0) != 385 则
            返回 106
        结束 如果
        变量 混排回调地址: 长整数 = 动态库.取方法地址(回调表.混排和)
        如果 探针.调混排回调(混排回调地址, 100) != 109 则
            返回 107
        结束 如果
        控制台.输出行([[ext3-callback-stack-ok]])
        // 结构体:8 字节寄存器
        变量 点值: 点 = 创建 点
        点值.横 = 3
        点值.纵 = 4
        如果 探针.点和(点值) != 34 则
            返回 111
        结束 如果
        变量 新点: 点 = 探针.造点(5)
        如果 新点.横 != 5 或 新点.纵 != 6 则
            返回 112
        结束 如果
        // 结构体:12 字节寄存器对
        变量 三元值: 三元组 = 创建 三元组
        三元值.甲 = 1
        三元值.乙 = 2
        三元值.丙 = 3
        如果 探针.三元和(三元值) != 123 则
            返回 113
        结束 如果
        变量 新三元: 三元组 = 探针.造三元(4)
        如果 新三元.甲 != 4 或 新三元.乙 != 5 或 新三元.丙 != 6 则
            返回 114
        结束 如果
        // 结构体:24 字节间接传参 + sret 返回
        变量 大值: 大三元组 = 创建 大三元组
        大值.甲 = 1
        大值.乙 = 2
        大值.丙 = 3
        如果 探针.大三元和(大值) != 123 则
            返回 115
        结束 如果
        变量 新大值: 大三元组 = 探针.造大三元(7)
        如果 新大值.甲 != 7 或 新大值.乙 != 8 或 新大值.丙 != 9 则
            返回 116
        结束 如果
        控制台.输出行([[ext3-struct-basic-ok]])
        // HFA:双小数走 d0/d1
        变量 双值: 双小数 = 创建 双小数
        双值.甲 = 1.5
        双值.乙 = 2.0
        如果 探针.双小数和(双值) != 17 则
            返回 117
        结束 如果
        变量 新双值: 双小数 = 探针.造双小数(3.0)
        如果 新双值.甲 != 3.0 或 新双值.乙 != 3.5 则
            返回 118
        结束 如果
        // HFA:三单精度走 s0/s1/s2
        变量 三单值: 三单精度 = 创建 三单精度
        三单值.甲 = 1.0
        三单值.乙 = 2.0
        三单值.丙 = 3.0
        如果 探针.三单和(三单值) != 123 则
            返回 119
        结束 如果
        变量 单基: 单精度小数 = 4.0
        变量 新三单: 三单精度 = 探针.造三单(单基)
        如果 新三单.甲 != 4.0 或 新三单.乙 != 5.0 或 新三单.丙 != 6.0 则
            返回 120
        结束 如果
        // 非 HFA 混合:小数+长整数走 x 寄存器对
        变量 混合值: 混合体 = 创建 混合体
        混合值.值 = 1.5
        混合值.数 = 7
        如果 探针.混合和(混合值) != 22 则
            返回 121
        结束 如果
        变量 新混合: 混合体 = 探针.造混合(10)
        如果 新混合.值 != 10.5 或 新混合.数 != 20 则
            返回 122
        结束 如果
        // 逻辑型字段按 C int 占 4 字节
        变量 逻辑值: 带逻辑 = 创建 带逻辑
        逻辑值.标志 = 真
        逻辑值.值 = 5
        如果 探针.带逻辑和(逻辑值) != 1005 则
            返回 123
        结束 如果
        // HFA:四小数 32 字节仍走 d0-d3,不走 sret
        变量 四值: 四小数 = 创建 四小数
        四值.甲 = 1.0
        四值.乙 = 2.0
        四值.丙 = 3.0
        四值.丁 = 4.0
        如果 探针.四小数和(四值) != 1234 则
            返回 129
        结束 如果
        变量 新四值: 四小数 = 探针.造四小数(5.0)
        如果 新四值.甲 != 5.0 或 新四值.乙 != 6.0 或 新四值.丙 != 7.0 或 新四值.丁 != 8.0 则
            返回 130
        结束 如果
        控制台.输出行([[ext3-struct-hfa-ok]])
        // 复合溢出:ngrn=7 时 12 字节结构体整块上栈,尾参也上栈
        如果 探针.七后三元(1, 2, 3, 4, 5, 6, 7, 三元值, 9) != 7 + 123 + 90000 则
            返回 124
        结束 如果
        // HFA 部分溢出:NSRN=7 时双单精度整块上栈,尾小数也上栈
        变量 双单值: 双单精度 = 创建 双单精度
        双单值.甲 = 1.0
        双单值.乙 = 2.0
        如果 探针.部分双单(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 双单值, 2.5, 9) != 7 + 12 + 250 + 90000 则
            返回 125
        结束 如果
        // 结构体在栈上
        如果 探针.栈上三元(1, 2, 3, 4, 5, 6, 7, 8, 三元值, 9) != 8 + 123 + 90000 则
            返回 126
        结束 如果
        如果 探针.栈上三单(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 三单值, 2.5) != 8 + 123 + 2500 则
            返回 127
        结束 如果
        // 空对象按零结构体传入
        变量 空点: 点 = 空
        如果 探针.点和(空点) != 0 则
            返回 128
        结束 如果
        控制台.输出行([[ext3-struct-stack-ok]])
        // TLS 外部变量:C 写 .t 读,.t 写 C 读
        探针.设置线程计数(111)
        如果 线程变量表.线程计数 != 111 则
            返回 131
        结束 如果
        线程变量表.线程计数 = 222
        如果 探针.读取线程计数() != 222 则
            返回 132
        结束 如果
        线程变量表.线程长数 = 1234567890123
        如果 线程变量表.线程长数 != 1234567890123 则
            返回 133
        结束 如果
        探针.设置错误号()
        如果 线程变量表.错误号 != 42 则
            返回 134
        结束 如果
        线程变量表.错误号 = 7
        如果 探针.读取错误号() != 7 则
            返回 135
        结束 如果
        // 子线程改自己的 TLS/errno,主线程不受影响
        如果 探针.线程隔离() != 1 则
            返回 136
        结束 如果
        如果 线程变量表.线程计数 != 222 或 线程变量表.错误号 != 7 则
            返回 137
        结束 如果
        控制台.输出行([[ext3-tls-ok]])
        // 实例方法回调:上下文即对象地址
        变量 比较器实例: 比较器 = 创建 比较器
        比较器实例.方向 = 1
        比较器实例.偏移 = 1000
        变量 实例回调: 长整数 = 动态库.取方法地址(比较器.相加, [[上下文在前]])
        如果 探针.调上下文回调(实例回调, 比较器实例.取地址(), 3, 4) != 1007 则
            返回 141
        结束 如果
        // qsort_r:方向字段决定升降序
        探针.格式化(缓冲区, 256, [[edcba]])
        变量 比较地址: 长整数 = 动态库.取方法地址(比较器.比较)
        比较器实例.方向 = 1
        探针.带上下文排序(缓冲区, 5, 1, 比较地址, 比较器实例.取地址())
        如果 探针.指针到文本(缓冲区) != [[abcde]] 则
            返回 142
        结束 如果
        探针.格式化(缓冲区, 256, [[edcba]])
        比较器实例.方向 = -1
        探针.带上下文排序(缓冲区, 5, 1, 比较地址, 比较器实例.取地址())
        如果 探针.指针到文本(缓冲区) != [[edcba]] 则
            返回 143
        结束 如果
        控制台.输出行([[ext3-instance-callback-ok]])
        返回 0
    结束 方法
结束 类
EOF
cat >"$TMP/extprobe.c" <<'EOF'
#include <errno.h>
#include <stdlib.h>
long sum10l(long a1,long a2,long a3,long a4,long a5,long a6,long a7,long a8,long a9,long a10){
  return a1+2*a2+3*a3+4*a4+5*a5+6*a6+7*a7+8*a8+9*a9+10*a10; }
long mix_stack(long a1,long a2,long a3,long a4,long a5,long a6,long a7,long a8,
               int i9, double d1, float f1, int i10, double d2){
  return a8 + i9*100 + i10*1000 + (long)(d1*10) + (long)(f1*100) + (long)(d2*1000); }
long fsum_stack(double d1,double d2,double d3,double d4,double d5,double d6,double d7,double d8,
                float f9, long l1, double d9, int i1){
  return (long)(d1+d2+d3+d4+d5+d6+d7+d8) + (long)(f9*10) + l1*100 + (long)(d9*1000) + i1*10000; }
long call_cb10(long (*cb)(long,long,long,long,long,long,long,long,long,long), long base){
  return cb(base+1,base+2,base+3,base+4,base+5,base+6,base+7,base+8,base+9,base+10); }
long call_cb_mix(long (*cb)(double,double,double,double,double,double,double,double,double,long), long base){
  return cb(1,2,3,4,5,6,7,8,9.5,base); }
struct P { int x, y; };
struct T { int a, b, c; };
struct B { long a, b, c; };
struct H2d { double a, b; };
struct H3f { float a, b, c; };
struct H2f { float a, b; };
struct Mix { double d; long l; };
struct WithBool { int flag; long v; };
long sum_p(struct P p){ return p.x*10+p.y; }
struct P mk_p(int v){ struct P p={v, v+1}; return p; }
long sum_t(struct T t){ return t.a*100+t.b*10+t.c; }
struct T mk_t(int v){ struct T t={v, v+1, v+2}; return t; }
long sum_b(struct B b){ return b.a*100+b.b*10+b.c; }
struct B mk_b(long v){ struct B b={v, v+1, v+2}; return b; }
long sum_h2d(struct H2d h){ return (long)(h.a*10+h.b); }
struct H2d mk_h2d(double v){ struct H2d h={v, v+0.5}; return h; }
long sum_h3f(struct H3f h){ return (long)(h.a*100+h.b*10+h.c); }
struct H3f mk_h3f(float v){ struct H3f h={v, v+1, v+2}; return h; }
long sum_mix(struct Mix m){ return (long)(m.d*10)+m.l; }
struct Mix mk_mix(long v){ struct Mix m={v+0.5, v*2}; return m; }
long sum_wb(struct WithBool w){ return w.flag*1000+w.v; }
long t_at7(long a1,long a2,long a3,long a4,long a5,long a6,long a7, struct T t, long tail){
  return a7 + t.a*100+t.b*10+t.c + tail*10000; }
long h2f_partial(double d1,double d2,double d3,double d4,double d5,double d6,double d7,
                 struct H2f h, double tail, long l){
  return (long)(d7) + (long)(h.a*10+h.b) + (long)(tail*100) + l*10000; }
long t_stack(long a1,long a2,long a3,long a4,long a5,long a6,long a7,long a8, struct T t, long tail){
  return a8 + t.a*100+t.b*10+t.c + tail*10000; }
long h3f_stack(double d1,double d2,double d3,double d4,double d5,double d6,double d7,double d8,
               struct H3f h, double tail){
  return (long)d8 + (long)(h.a*100+h.b*10+h.c) + (long)(tail*1000); }
__thread int ext_tls_counter;
__thread long ext_tls_long;
void tls_set(int v){ ext_tls_counter=v; }
int tls_get(void){ return ext_tls_counter; }
void set_errno42(void){ errno=42; }
int get_errno(void){ return errno; }
long call_ctx(long (*cb)(void*,long,long), void* ctx, long a, long b){ return cb(ctx,a,b); }
#include <pthread.h>
static void* tls_worker(void* arg){ (void)arg; ext_tls_counter=999; errno=99; return 0; }
long tls_thread_isolated(void){
  int before_c=ext_tls_counter; int before_e=errno;
  pthread_t th; if(pthread_create(&th,0,tls_worker,0)!=0) return -1;
  pthread_join(th,0);
  return (ext_tls_counter==before_c && errno==before_e) ? 1 : 0;
}
struct H4d { double a,b,c,d; };
long sum_h4d(struct H4d h){ return (long)(h.a*1000+h.b*100+h.c*10+h.d); }
struct H4d mk_h4d(double v){ struct H4d h={v,v+1,v+2,v+3}; return h; }
EOF
"$BIN" build-t --linux "$TMP/ext3.t" -o "$TMP/ext3" >"$TMP/build-ext3.log" 2>&1
python3 - "$TMP/ext3" <<'PY'
import struct, sys
path = sys.argv[1]
data = open(path, "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 1
e_phoff, = struct.unpack_from("<Q", data, 32)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
ph = [struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * 56)
      for i in range(e_phnum)]
def off_of(vaddr):
    for t, f, off, va, pa, fsz, msz, al in ph:
        if t == 1 and va <= vaddr < va + fsz:
            return off + (vaddr - va)
    raise AssertionError(f"vaddr {vaddr:#x} not in any PT_LOAD")
dyn = [p for p in ph if p[0] == 2]
assert dyn, "missing PT_DYNAMIC"
_, _, doff, _, _, dfsz, _, _ = dyn[0]
tagmap = {}
for i in range(dfsz // 16):
    tag, val = struct.unpack_from("<qQ", data, doff + i * 16)
    tagmap.setdefault(tag, []).append(val)
    if tag == 0:
        break
strtab = off_of(tagmap[5][0])
def dynstr(n):
    end = data.index(b"\0", strtab + n)
    return data[strtab + n:end].decode()
needed = [dynstr(v) for v in tagmap.get(1, [])]
assert set(needed) == {"libc.so", "libextprobe.so"}, \
    f"DT_NEEDED={needed}, want libc.so+libextprobe.so"
symtab = off_of(tagmap[6][0])
ghoff = off_of(tagmap[0x6FFFFEF5][0])
nbuckets, symoffset, bloom_size, bloom_shift = struct.unpack_from(
    "<IIII", data, ghoff)
buckets_at = ghoff + 16 + bloom_size * 8
buckets = struct.unpack_from("<%dI" % nbuckets, data, buckets_at)
chain_at = buckets_at + nbuckets * 4
count = symoffset
for b in buckets:
    if b == 0:
        continue
    i = b
    while True:
        h, = struct.unpack_from("<I", data, chain_at + (i - symoffset) * 4)
        i += 1
        if h & 1:
            break
    count = max(count, i)
syms = []
for i in range(count):
    name, info, other, shndx, value, size = struct.unpack_from(
        "<IBBHQQ", data, symtab + i * 24)
    syms.append((dynstr(name) if name else "", info, shndx, size))
undef = {n for n, info, shndx, size in syms if n and shndx == 0}
want_func = {"sum10l", "mix_stack", "fsum_stack", "snprintf",
             "malloc", "strdup", "call_cb10", "call_cb_mix",
             "sum_p", "mk_p", "sum_t", "mk_t", "sum_b", "mk_b",
             "sum_h2d", "mk_h2d", "sum_h3f", "mk_h3f", "sum_mix",
             "mk_mix", "sum_wb", "t_at7", "h2f_partial", "t_stack",
             "h3f_stack", "sum_h4d", "mk_h4d", "tls_thread_isolated",
             "tls_set", "tls_get", "set_errno42", "get_errno",
             "call_ctx", "qsort_r", "memcmp", "__errno"}
want_tls = {"ext_tls_counter", "ext_tls_long"}
assert undef == want_func | want_tls, \
    f"undefined dynsym={sorted(undef)}"
for n, info, shndx, size in syms:
    if n in want_func:
        assert info == 0x12, f"{n} st_info={info:#x}, want GLOBAL FUNC"
    if n in want_tls:
        assert info == 0x16, f"{n} st_info={info:#x}, want GLOBAL TLS"
rela = off_of(tagmap[7][0]); relasz = tagmap[8][0]
jump, glob, tlsdesc = set(), set(), {}
for i in range(relasz // 24):
    r_off, r_info, r_add = struct.unpack_from("<QQq", data, rela + i * 24)
    r_sym, r_type = r_info >> 32, r_info & 0xFFFFFFFF
    if r_type == 1026:
        jump.add(syms[r_sym][0])
    elif r_type == 1025:
        glob.add(syms[r_sym][0])
    elif r_type == 1031:
        tlsdesc[syms[r_sym][0]] = r_off
        assert r_add == 0, f"TLSDESC {syms[r_sym][0]} addend={r_add}"
assert jump == want_func, f"JUMP_SLOT symbols={sorted(jump)}"
assert not (glob & want_tls), f"TLS via GLOB_DAT: {sorted(glob & want_tls)}"
assert set(tlsdesc) == want_tls, f"TLSDESC symbols={sorted(tlsdesc)}"
for n, slot in tlsdesc.items():
    ok = any(t == 1 and (f & 2) and va <= slot and slot + 16 <= va + fsz
             for t, f, off, va, pa, fsz, msz, al in ph)
    assert ok, f"TLSDESC descriptor for {n} at {slot:#x} not in a writable PT_LOAD"
print(f"ext3 structure ok: DT_NEEDED={needed} func={len(jump)} tls={sorted(tlsdesc)}")
PY
echo "PASS ext3 结构 (DT_NEEDED libc.so+libextprobe.so, STT_TLS+TLSDESC, errno 经 __errno 导入无 errno 符号)"
if command -v aarch64-linux-gnu-gcc >/dev/null 2>&1 \
   && [ -f "$SYSROOT_SRC/ld-linux-aarch64.so.1" ] \
   && [ -f "$SYSROOT_SRC/libc.so.6" ] \
   && command -v qemu-aarch64 >/dev/null 2>&1; then
    aarch64-linux-gnu-gcc -O2 -fPIC -shared \
        -o "$SYS/lib/libextprobe.so" "$TMP/extprobe.c"
    set +e
    out=$(qemu-aarch64 -L "$SYS" "$TMP/ext3" 2>"$TMP/ext3.err")
    code=$?
    set -e
    echo "$out"
    [ "$code" = 0 ] || { echo "FAIL ext3 exit=$code"; cat "$TMP/ext3.err"; exit 1; }
    for want in "ext3-stack10-ok" "ext3-stack-mix-ok" "ext3-stack-fp-ok" \
                "ext3-variadic-stack-ok" "ext3-callback-stack-ok" \
                "ext3-struct-basic-ok" "ext3-struct-hfa-ok" \
                "ext3-struct-stack-ok" "ext3-tls-ok" \
                "ext3-instance-callback-ok"; do
        case "$out" in
            *"$want"*) ;;
            *) echo "FAIL ext3 output missing: $want"; exit 1 ;;
        esac
    done
    echo "PASS ext3 qemu 真跑 (栈参/结构体 HFA/TLS errno/实例回调 qsort_r)"
else
    echo "SKIP qemu ext3 run: no aarch64-linux-gnu-gcc / glibc sysroot / qemu-aarch64 on this host"
fi


# ---- bionic errno: __errno() 降级,无 errno 未定义符号 ----
# 真机回归 (2026-12-20 NX789J):旧产物导入未定义 STT_TLS
# errno,bionic 无此符号,启动即 CANNOT LINK。判据从 ELF
# 字节独立读 (ELF64 规范:.dynsym 未定义项 + .rela.dyn
# 类型),不与发射器共用表。
cat >"$TMP/errno.t" <<'EOF'
类 探针
    @静态
    @外部函数([[open]], [[libc.so]])
    方法 打开(路径: 文本, 标志: 整数): 整数
    结束 方法

    @静态
    @外部函数([[__errno_location]], [[libc.so]])
    方法 错误号地址(): 长整数
    结束 方法

    @静态
    @外部函数([[memcmp]], [[libc.so]])
    方法 比较内存(左: 长整数, 右: 长整数, 个数: 长整数): 整数
    结束 方法
结束 类

类 线程变量表
    @静态
    @外部变量([[errno]], [[libc.so]], 线程局部=真)
    变量 错误号: 整数
结束 类

类 启动类
    @静态
    方法 启动方法(): 整数
        线程变量表.错误号 = 0
        变量 描述符: 整数 = 探针.打开([[/nonexistent-aster-errno-probe]], 0)
        如果 描述符 != -1 则
            返回 151
        结束 如果
        如果 线程变量表.错误号 != 2 则
            返回 152
        结束 如果
        线程变量表.错误号 = 42
        变量 槽地址: 长整数 = 探针.错误号地址()
        如果 槽地址 == 0 则
            返回 153
        结束 如果
        变量 期望: 字节缓冲 = 字节缓冲.创建(4)
        期望.置字节(0, 42)
        如果 探针.比较内存(槽地址, 动态库.文本地址(期望.数据), 4) != 0 则
            返回 154
        结束 如果
        线程变量表.错误号 = 线程变量表.错误号 + 1
        如果 线程变量表.错误号 != 43 则
            返回 155
        结束 如果
        控制台.输出行([[errno-bionic-ok]])
        返回 0
    结束 方法
结束 类
EOF
cat >"$TMP/check-errno-elf.py" <<'PYEOF'
import struct, sys
# Independent ELF64 reader (spec-derived): undefined .dynsym
# names, DT_NEEDED, and relocation types per symbol.
path, mode = sys.argv[1], sys.argv[2]
data = open(path, "rb").read()
assert data[:4] == b"\x7fELF" and data[4] == 2 and data[5] == 1
e_phoff, = struct.unpack_from("<Q", data, 32)
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 54)
ph = [struct.unpack_from("<IIQQQQQQ", data, e_phoff + i * 56)
      for i in range(e_phnum)]
def off_of(vaddr):
    for t, f, off, va, pa, fsz, msz, al in ph:
        if t == 1 and va <= vaddr < va + fsz:
            return off + (vaddr - va)
    raise AssertionError(f"vaddr {vaddr:#x} not in any PT_LOAD")
dyn = [p for p in ph if p[0] == 2]
assert dyn, "missing PT_DYNAMIC"
_, _, doff, _, _, dfsz, _, _ = dyn[0]
tagmap = {}
for i in range(dfsz // 16):
    tag, val = struct.unpack_from("<qQ", data, doff + i * 16)
    tagmap.setdefault(tag, []).append(val)
    if tag == 0:
        break
strtab = off_of(tagmap[5][0])
def dynstr(n):
    end = data.index(b"\0", strtab + n)
    return data[strtab + n:end].decode()
needed = [dynstr(v) for v in tagmap.get(1, [])]
symtab = off_of(tagmap[6][0])
# Symbol count from the SHT_DYNSYM section header (sh_size /
# sh_entsize); the .gnu.hash chain walk undercounts a .so
# whose defined exports follow the imports.
e_shoff, = struct.unpack_from("<Q", data, 40)
e_shentsize, e_shnum = struct.unpack_from("<HH", data, 58)
count = None
for i in range(e_shnum):
    sh_name, sh_type = struct.unpack_from(
        "<II", data, e_shoff + i * e_shentsize)
    if sh_type == 11:  # SHT_DYNSYM
        sh_size, = struct.unpack_from(
            "<Q", data, e_shoff + i * e_shentsize + 32)
        count = sh_size // 24
assert count, "no SHT_DYNSYM section"
syms = []
for i in range(count):
    name, info, other, shndx, value, size = struct.unpack_from(
        "<IBBHQQ", data, symtab + i * 24)
    syms.append((dynstr(name) if name else "", info, shndx))
undef = {n for n, info, shndx in syms if n and shndx == 0}
rela_types = {}
# DT_RELA, plus DT_JMPREL where the .so writer splits the
# JUMP_SLOTs out (the PIE writer keeps them in DT_RELA).
for rela_tag, size_tag in ((7, 8), (23, 2)):
    if rela_tag not in tagmap:
        continue
    rela = off_of(tagmap[rela_tag][0]); relasz = tagmap[size_tag][0]
    for i in range(relasz // 24):
        r_off, r_info, r_add = struct.unpack_from(
            "<QQq", data, rela + i * 24)
        rela_types.setdefault(syms[r_info >> 32][0], set()).add(
            r_info & 0xFFFFFFFF)
if mode == "used":
    assert "errno" not in undef, \
        f"undefined errno imported (bionic has no such symbol): {sorted(undef)}"
    assert "__errno_location" not in undef, \
        "__errno_location imported (glibc-only spelling)"
    assert "__errno" in undef, f"__errno not imported: {sorted(undef)}"
    assert rela_types.get("__errno") == {1026}, \
        f"__errno relocations={rela_types.get('__errno')}, want JUMP_SLOT only"
    assert needed == ["libc.so"], f"DT_NEEDED={needed}, want [libc.so]"
    print(f"errno structure ok: needed={needed} undef={sorted(undef)}")
elif mode == "unused":
    assert not (undef & {"errno", "__errno", "__errno_location"}), \
        f"unused errno declaration imported: {sorted(undef)}"
    assert needed == [], f"DT_NEEDED={needed}, want []"
    print("errno unused structure ok: no import, no DT_NEEDED")
else:
    raise AssertionError(f"unknown mode {mode}")
PYEOF
"$BIN" build-t --linux "$TMP/errno.t" -o "$TMP/errno" >"$TMP/build-errno.log" 2>&1
python3 "$TMP/check-errno-elf.py" "$TMP/errno" used
echo "PASS errno 结构 (无未定义 errno/__errno_location, __errno JUMP_SLOT, DT_NEEDED libc.so)"
if [ -n "${SYS:-}" ] && command -v qemu-aarch64 >/dev/null 2>&1 \
   && command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
    set +e
    out=$(qemu-aarch64 -L "$SYS" "$TMP/errno" 2>"$TMP/errno.err")
    code=$?
    set -e
    echo "$out"
    [ "$code" = 0 ] || { echo "FAIL errno exit=$code"; cat "$TMP/errno.err"; exit 1; }
    case "$out" in
        *"errno-bionic-ok"*) ;;
        *) echo "FAIL errno output: $out"; exit 1 ;;
    esac
    echo "PASS errno qemu 真跑 (bionic shim __errno: C 写 .t 读, .t 写同槽, 读改写)"
else
    echo "SKIP qemu errno run: no glibc sysroot shim / qemu-aarch64 on this host"
fi
# --so 档同路:bionic .so 同样无 errno 变量符号
cat >"$TMP/errno-so.t" <<'EOF'
类 线程变量表
    @静态
    @外部变量([[errno]], [[libc.so]], 线程局部=真)
    变量 错误号: 整数

    @静态
    方法 读(): 整数
        返回 线程变量表.错误号
    结束 方法

    @静态
    方法 写(值: 整数)
        线程变量表.错误号 = 值
    结束 方法
结束 类
EOF
"$BIN" build-t --so "$TMP/errno-so.t" -o "$TMP/errno.so" >"$TMP/build-errno-so.log" 2>&1
python3 "$TMP/check-errno-elf.py" "$TMP/errno.so" used
echo "PASS errno --so 结构 (无未定义 errno, __errno JUMP_SLOT, DT_NEEDED libc.so)"
# 未用 errno 声明 (含无 线程局部 拼写) 不进产物
cat >"$TMP/errno-unused.t" <<'EOF'
类 线程变量表
    @静态
    @外部变量([[errno]], [[libc.so]])
    变量 错误号: 整数
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        控制台.输出行([[errno-unused-ok]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux "$TMP/errno-unused.t" -o "$TMP/errno-unused" >"$TMP/build-errno-unused.log" 2>&1
python3 "$TMP/check-errno-elf.py" "$TMP/errno-unused" unused
echo "PASS 未用 errno 声明 gc 裁掉 (无导入无 DT_NEEDED)"
# errno 非整数类型具名拒绝 (bionic errno 是 int)
cat >"$TMP/errno-badtype.t" <<'EOF'
类 线程变量表
    @静态
    @外部变量([[errno]], [[libc.so]], 线程局部=真)
    变量 错误号: 长整数
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 线程变量表.错误号
    结束 方法
结束 类
EOF
expect_fail "errno 长整数类型" "__errno" \
    "$BIN" build-t --linux "$TMP/errno-badtype.t" -o "$TMP/errno-badtype"
# 旧败新过:修复前二进制编同一探针,结构判据必须 FAIL
if [ -n "${ASTER_OLD_ERRNO:-}" ]; then
    "$ASTER_OLD_ERRNO" build-t --linux "$TMP/errno.t" -o "$TMP/errno-old" >"$TMP/build-errno-old.log" 2>&1
    set +e
    python3 "$TMP/check-errno-elf.py" "$TMP/errno-old" used >"$TMP/errno-old-check.log" 2>&1
    code=$?
    set -e
    [ "$code" != 0 ] || { echo "FAIL old binary passed the errno structural check"; exit 1; }
    echo "PASS 旧二进制 errno 结构判据 FAIL, 新二进制过"
else
    echo "SKIP errno 旧败腿: ASTER_OLD_ERRNO 未设置 (修复前二进制)"
fi

# 边角具名拒绝:变参少参/变参坏类型/非变参多参/外部变量静态档/
# 回调虚方法/回调重载歧义
cat >"$TMP/ext2-bad-varargs.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[snprintf]], [[libc.so]], 变参=真)
    方法 格式化(缓冲区: 长整数, 大小: 长整数, 格式: 文本): 整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 外部C.格式化(0, 128)
    结束 方法
结束 类
EOF
expect_fail "变参少于固定参数" "实参太少" \
    "$BIN" build-t --linux "$TMP/ext2-bad-varargs.t" -o "$TMP/ext2-bad-varargs"
cat >"$TMP/ext2-bad-vartype.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[snprintf]], [[libc.so]], 变参=真)
    方法 格式化(缓冲区: 长整数, 大小: 长整数, 格式: 文本): 整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 对象值 : 对象 = 空
        返回 外部C.格式化(0, 128, [[%p]], 对象值)
    结束 方法
结束 类
EOF
expect_fail "变参不支持类型 对象" "对象" \
    "$BIN" build-t --linux "$TMP/ext2-bad-vartype.t" -o "$TMP/ext2-bad-vartype"
cat >"$TMP/ext2-bad-extra.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[abs]], [[libc.so]])
    方法 绝对值(数值: 整数): 整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 外部C.绝对值(-1, 2)
    结束 方法
结束 类
EOF
expect_fail "非变参多传实参" "非变参" \
    "$BIN" build-t --linux "$TMP/ext2-bad-extra.t" -o "$TMP/ext2-bad-extra"
expect_fail "外部变量静态档" "动态链接器" \
    "$BIN" build-t --linux-static "$TMP/ext2.t" -o "$TMP/ext2-static"
cat >"$TMP/ext2-bad-callback.t" <<'EOF'
类 排序
    @虚拟方法
    方法 比较(左: 长整数, 右: 长整数): 整数
        返回 0
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 地址 : 长整数 = 动态库.取方法地址(排序.比较)
        如果 地址 == 0 则
            返回 1
        结束 如果
        返回 0
    结束 方法
结束 类
EOF
expect_fail "回调虚方法" "virtual" \
    "$BIN" build-t --linux "$TMP/ext2-bad-callback.t" -o "$TMP/ext2-bad-callback"
cat >"$TMP/ext2-bad-overload.t" <<'EOF'
类 排序
    @静态
    方法 比较(左: 长整数): 整数
        返回 0
    结束 方法
    @静态
    方法 比较(左: 长整数, 右: 长整数): 整数
        返回 0
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        变量 地址 : 长整数 = 动态库.取方法地址(排序.比较)
        如果 地址 == 0 则
            返回 1
        结束 如果
        返回 0
    结束 方法
结束 类
EOF
expect_fail "回调重载歧义" "ambiguous" \
    "$BIN" build-t --linux "$TMP/ext2-bad-overload.t" -o "$TMP/ext2-bad-overload"


# ext3 具名拒绝:结构体坏字段/变参组合/结构体变量/TLS 冲突等
cat >"$TMP/ext3-bad-struct-text.t" <<'EOF'
@外部结构体
类 坏体
    变量 名: 文本
结束 类
类 外部C
    @静态
    @外部函数([[sum_p]], [[libextprobe.so]])
    方法 和(值: 坏体): 长整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体文本字段" "外部结构体" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-text.t" -o "$TMP/ext3-bad-struct-text"
cat >"$TMP/ext3-bad-struct-nested.t" <<'EOF'
@外部结构体
类 内体
    变量 甲: 整数
结束 类
@外部结构体
类 坏体
    变量 内: 内体
结束 类
类 外部C
    @静态
    @外部函数([[sum_p]], [[libextprobe.so]])
    方法 和(值: 坏体): 长整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体嵌套字段" "外部结构体" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-nested.t" -o "$TMP/ext3-bad-struct-nested"
cat >"$TMP/ext3-bad-struct-array.t" <<'EOF'
@外部结构体
类 坏体
    变量 甲: 整数[]
结束 类
类 外部C
    @静态
    @外部函数([[sum_p]], [[libextprobe.so]])
    方法 和(值: 坏体): 长整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体数组字段" "外部结构体" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-array.t" -o "$TMP/ext3-bad-struct-array"
cat >"$TMP/ext3-bad-struct-base.t" <<'EOF'
类 父类
    变量 甲: 整数
结束 类
@外部结构体
类 坏体: 父类
    变量 乙: 整数
结束 类
类 外部C
    @静态
    @外部函数([[sum_p]], [[libextprobe.so]])
    方法 和(值: 坏体): 长整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体父类" "外部结构体" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-base.t" -o "$TMP/ext3-bad-struct-base"
cat >"$TMP/ext3-bad-struct-generic.t" <<'EOF'
@外部结构体
类 坏体<模板类型1>
    变量 甲: 整数
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体泛型" "外部结构体" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-generic.t" -o "$TMP/ext3-bad-struct-generic"
cat >"$TMP/ext3-bad-struct-variadic.t" <<'EOF'
@外部结构体
类 点
    变量 横: 整数
    变量 纵: 整数
结束 类
类 外部C
    @静态
    @外部函数([[snprintf]], [[libc.so]], 变参=真)
    方法 格式化(值: 点, 格式: 文本): 整数
    结束 方法
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体变参组合" "变参" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-variadic.t" -o "$TMP/ext3-bad-struct-variadic"
cat >"$TMP/ext3-bad-struct-var.t" <<'EOF'
@外部结构体
类 点
    变量 横: 整数
    变量 纵: 整数
结束 类
类 外部C
    @静态
    @外部变量([[ext_point]], [[libextprobe.so]])
    变量 全局点: 点
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "结构体外部变量" "外部变量" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-var.t" -o "$TMP/ext3-bad-struct-var"
expect_fail "TLS 外部变量静态档" "动态链接器" \
    "$BIN" build-t --linux-static "$TMP/ext3.t" -o "$TMP/ext3-static"
cat >"$TMP/ext3-bad-tls-conflict.t" <<'EOF'
类 甲表
    @静态
    @外部变量([[errno]], [[libc.so]], 线程局部=真)
    变量 错误号: 整数
结束 类
类 乙表
    @静态
    @外部变量([[errno]], [[libc.so]])
    变量 错误号: 整数
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 甲表.错误号 + 乙表.错误号
    结束 方法
结束 类
EOF
expect_fail "TLS 与非 TLS 同符号冲突" "errno" \
    "$BIN" build-t --linux "$TMP/ext3-bad-tls-conflict.t" -o "$TMP/ext3-bad-tls-conflict"
cat >"$TMP/ext3-bad-struct-place.t" <<'EOF'
类 坏类
    @外部结构体
    变量 甲: 整数
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        返回 0
    结束 方法
结束 类
EOF
expect_fail "外部结构体错位" "外部结构体" \
    "$BIN" build-t --linux "$TMP/ext3-bad-struct-place.t" -o "$TMP/ext3-bad-struct-place"

# 未调用声明 gc:未用的 @外部函数/@外部变量 不带导入与 DT_NEEDED
cat >"$TMP/ext2-unused.t" <<'EOF'
类 外部C
    @静态
    @外部函数([[sqrtf]], [[libm.so.6]])
    方法 单精度开方(数值: 单精度小数): 单精度小数
    结束 方法
    @静态
    @外部变量([[environ]], [[libm.so.6]])
    变量 环境表: 长整数
结束 类
类 启动类
    @静态
    方法 启动方法(): 整数
        控制台.输出行([[unused-ok]])
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux "$TMP/ext2-unused.t" -o "$TMP/ext2-unused" >"$TMP/build-ext2-unused.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/ext2-unused" >/dev/null
echo "PASS 未调用外部声明 gc 裁掉 (无 DT_NEEDED)"

# ---- --linux-static 档:具名失败不崩 ----
"$BIN" build-t --linux-static "$TMP/static.t" -o "$TMP/static" >"$TMP/build-static.log" 2>&1
python3 tools/check-t-linux-pie.py --static "$TMP/static" >/dev/null
set +e
out=$(qemu-aarch64 "$TMP/static" 2>"$TMP/static.err")
code=$?
set -e
echo "$out"
[ "$code" = 0 ] || { echo "FAIL static exit=$code"; cat "$TMP/static.err"; exit 1; }
case "$out" in *"static-ok"*) ;; *) echo "FAIL static output"; exit 1 ;; esac
case "$out" in *"静态"*) ;; *) echo "FAIL static error not named: $out"; exit 1 ;; esac
echo "PASS --linux-static 动态库具名失败 (无效库 + 静态档原因, 空地址调用答 0)"

# 同一探针静态档:打开失败具名退出 11,不崩
"$BIN" build-t --linux-static "$TMP/probe.t" -o "$TMP/probe-static" >"$TMP/build-probe-static.log" 2>&1
set +e
out=$(qemu-aarch64 "$TMP/probe-static" 2>"$TMP/probe-static.err")
code=$?
set -e
echo "$out"
[ "$code" = 11 ] || { echo "FAIL probe-static exit=$code, want 11"; cat "$TMP/probe-static.err"; exit 1; }
case "$out" in *"打开失败:"*"静态"*) ;; *) echo "FAIL probe-static message: $out"; exit 1 ;; esac
echo "PASS --linux-static 同探针打开失败具名 (exit 11)"

# ---- 无新 API 不回归:hello 无 DT_NEEDED,体积不变 ----
"$BIN" build-t --linux examples/t-linux/main.t -o "$TMP/hello" >"$TMP/build-hello.log" 2>&1
python3 tools/check-t-linux-pie.py "$TMP/hello" >/dev/null
hello_size=$(wc -c <"$TMP/hello")
echo "hello size $hello_size (no DT_NEEDED, check-t-linux-pie.py)"
if [ -n "${ASTER_OLD:-}" ]; then
    "$ASTER_OLD" build-t --linux examples/t-linux/main.t -o "$TMP/hello-old" >"$TMP/build-hello-old.log" 2>&1
    old_size=$(wc -c <"$TMP/hello-old")
    [ "$hello_size" = "$old_size" ] || {
        echo "FAIL hello size changed: old=$old_size new=$hello_size"; exit 1; }
    if cmp -s "$TMP/hello" "$TMP/hello-old"; then
        echo "PASS hello 与旧二进制逐字节一致 ($hello_size B)"
    else
        echo "FAIL hello 字节有差"; exit 1
    fi
    # hello 静态档同样逐字节一致
    "$BIN" build-t --linux-static examples/t-linux/main.t -o "$TMP/hello-static" >"$TMP/build-hello-static.log" 2>&1
    "$ASTER_OLD" build-t --linux-static examples/t-linux/main.t -o "$TMP/hello-static-old" >"$TMP/build-hello-static-old.log" 2>&1
    if cmp -s "$TMP/hello-static" "$TMP/hello-static-old"; then
        echo "PASS hello 静态档与旧二进制逐字节一致 ($(wc -c <"$TMP/hello-static") B)"
    else
        echo "FAIL hello 静态档字节有差"; exit 1
    fi
    # 旧败新过:边角探针 (单精度/逻辑型/变参/回调/外部变量)
    # 只对 dl2 基线旧二进制成立 (已有基础 @外部函数、未有
    # 边角);本线基底已含边角,故以 ASTER_OLD_PRE_EDGE=1
    # 显式声明旧二进制早于边角线时才断言。
    if [ -n "${ASTER_OLD_PRE_EDGE:-}" ]; then
        set +e
        "$ASTER_OLD" build-t --linux "$TMP/ext2.t" -o "$TMP/ext2-old" >"$TMP/build-ext2-old.log" 2>&1
        code=$?
        set -e
        [ "$code" != 0 ] || { echo "FAIL old binary built the edge probe"; exit 1; }
        echo "PASS 旧二进制编边角探针失败 (exit $code), 新二进制过"
    else
        echo "SKIP ext2 旧败腿: ASTER_OLD 未声明为边角线之前 (ASTER_OLD_PRE_EDGE)"
    fi
    # 旧败新过:冷门项探针 (栈参/结构体/TLS/实例回调)
    # 旧二进制 (本线基底) 编不过 @外部结构体。
    set +e
    "$ASTER_OLD" build-t --linux "$TMP/ext3.t" -o "$TMP/ext3-old" >"$TMP/build-ext3-old.log" 2>&1
    code=$?
    set -e
    [ "$code" != 0 ] || { echo "FAIL old binary built the ext3 probe"; exit 1; }
    echo "PASS 旧二进制编 ext3 探针失败 (exit $code), 新二进制过"
fi
echo "PASS check-t-linux-dl all"
