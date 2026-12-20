#!/bin/sh
# Linux 基本库 动态库 check: stdlib-t-linux/动态库.t (dlopen/dlsym/
# dlclose/dlerror + typed indirect calls).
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
# --linux-static 档: no interpreter, so 打开 must fail by name
# (invalid library + 取错误信息 naming the static shape), never
# crash; indirect calls through a 0 address answer 0/empty.
# No-regression: hello (no 动态库) keeps zero DT_NEEDED
# (check-t-linux-pie.py asserts it) and, when ASTER_OLD names a
# pre-动态库 binary, the exact same file size; the old binary must
# also fail to build the probe (old-fail / new-pass).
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
        控制台.输出行([[static-ok]])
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
                "strncmp=0" "strdup=你好abc" "fabs=2.5" "invalid-ok"; do
        case "$out" in
            *"$want"*) ;;
            *) echo "FAIL probe output missing: $want"; exit 1 ;;
        esac
    done
    echo "PASS --linux 动态库 qemu 真跑 (dlopen libc, strlen/atol/abs/getpid/strnlen/strncmp/strdup/fabs)"
else
    echo "SKIP qemu dlopen run: no aarch64 glibc sysroot / qemu-aarch64 on this host"
fi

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
        echo "PASS hello 体积不变 ($hello_size B, 字节有差)"
    fi
    # 旧败新过:旧二进制编探针必须失败
    set +e
    "$ASTER_OLD" build-t --linux stdlib-t-linux/动态库.t "$TMP/probe.t" -o "$TMP/probe-old" >"$TMP/build-probe-old.log" 2>&1
    code=$?
    set -e
    [ "$code" != 0 ] || { echo "FAIL old binary built the dl probe"; exit 1; }
    echo "PASS 旧二进制编动态库探针失败 (exit $code), 新二进制过"
fi
echo "PASS check-t-linux-dl all"
