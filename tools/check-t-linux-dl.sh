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
# Edge probe (ext2, 2026-12-20 dl3): 单精度小数 sqrtf/fabsf
# (s registers), 逻辑型 isalpha (nonzero normalized to 真) and
# bool-as-int argument, variadic snprintf （变参=真， mixed
# 整数/文本/小数/长整数/字符 plus 单精度/逻辑型 promotion),
# callback pointer 动态库.取方法地址 feeding qsort, @外部变量
# environ/optind/optarg (GOT + GLOB_DAT), and the dynamic
# 调用单精度函数 shape. Named refusals cover variadic arity/
# type errors, non-variadic extra arguments, @外部变量 static
# shape and callback non-@静态/ambiguous overloads; an unused
# declaration probe proves gc drops the import and DT_NEEDED.
# --linux-static 档: no interpreter, so 打开 must fail by name
# (invalid library + 取错误信息 naming the static shape), never
# crash; indirect calls through a 0 address answer 0/empty.
# No-regression: hello (no 动态库) keeps zero DT_NEEDED
# (check-t-linux-pie.py asserts it) and, when ASTER_OLD names a
# pre-@外部函数 binary, the exact same file size; the old binary
# must also fail to build the @外部函数 probe (old-fail / new-pass).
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

# 边角具名拒绝:变参少参/变参坏类型/非变参多参/外部变量静态档/
# 回调非静态/回调重载歧义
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
expect_fail "回调非静态" "静态" \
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
    # 旧二进制 (dl2 基线,已有基础 @外部函数) 编不过。
    set +e
    "$ASTER_OLD" build-t --linux "$TMP/ext2.t" -o "$TMP/ext2-old" >"$TMP/build-ext2-old.log" 2>&1
    code=$?
    set -e
    [ "$code" != 0 ] || { echo "FAIL old binary built the edge probe"; exit 1; }
    echo "PASS 旧二进制编边角探针失败 (exit $code), 新二进制过"
fi
echo "PASS check-t-linux-dl all"
