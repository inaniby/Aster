#!/bin/sh
# .t native plugin check (2026-12-22): build-t --so --native-plugin
# contract template + @导出 generic exports + --rope/--soname/
# --gc-keep/--strip.
#
# Evidence is external-tool based, not compiler self-report:
# readelf (dynsym/soname/symtab) for the export surface and a
# qemu-aarch64 C host that dlopens the .so and drives
# query/call/set_host, host callback, exception -> rc != 0,
# unknown op, out-cap overflow, and a generic @导出 library.
# The example plugin (examples/t-native-plugin) brings JSON via
# --rope (pure .t JSON rope) plus the Linux 基本库 rope
# (stdlib-t-linux, ten files); gc must prune the unused library
# and keep exactly the three contract symbols in .dynsym.
#
# Old-fail leg: ASTER_OLD=<pre-feature aster> must fail to build
# the example (no --native-plugin) -- capability-probed via
# build-t --help, the check-gc-sections pattern. Without
# ASTER_OLD the leg is reported as skipped, never as passed.
# Usage: sh tools/check-t-native-plugin.sh [aster-binary]
set -eu
BIN="${1:-build-linux/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d "${TMPDIR:-/tmp}/check-t-native-plugin.XXXXXX")
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
PASS=0
pass() { PASS=$((PASS + 1)); echo "PASS: $1"; }
fail() { echo "FAIL: $1" >&2; exit 1; }

# --- example plugin: contract template + ropes -------------------
"$BIN" build-t --so --soname plugin.so --strip \
    --native-plugin example.t-native-hello \
    --rope examples/t-native-plugin/rope \
    --rope stdlib-t-linux \
    examples/t-native-plugin/main.t -o "$TMP/plugin.so" \
    >"$TMP/build.log" 2>&1 || { cat "$TMP/build.log" >&2; fail "example plugin build"; }
pass "example plugin builds (--native-plugin + --rope JSON + Linux 基本库)"
grep -q "tiehuxer_native_query_v1" "$TMP/build.log" || fail "build log missing query export note"
pass "build notes name the contract exports"

# readelf: SONAME, no .symtab under --strip, dynsym defined set
# is exactly the three contract symbols (no __aster_* leakage).
readelf -d "$TMP/plugin.so" >"$TMP/dynamic.txt"
grep -q "SONAME.*plugin.so" "$TMP/dynamic.txt" || fail "DT_SONAME is not plugin.so"
pass "DT_SONAME plugin.so (--soname)"
if readelf -S "$TMP/plugin.so" | grep -q '\.symtab'; then
    fail "--strip left .symtab in plugin.so"
fi
pass "--strip drops .symtab"
readelf --dyn-syms -W "$TMP/plugin.so" >"$TMP/dynsym.txt"
python3 - "$TMP/dynsym.txt" <<'PY' || fail "dynsym defined set is not exactly the contract symbols"
import sys
defined = []
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    parts = line.split()
    # Num Value Size Type Bind Vis Ndx Name
    if len(parts) >= 8 and parts[0][:-1].isdigit() and parts[6] != "UND":
        defined.append(parts[7].split("@")[0])
want = {"tiehuxer_native_query_v1", "tiehuxer_native_call_v1",
        "tiehuxer_native_set_host_v1"}
if set(defined) != want:
    print("defined dynsym:", sorted(defined), file=sys.stderr)
    sys.exit(1)
PY
pass "dynsym defined set == contract three symbols (hidden rest)"
size=$(wc -c <"$TMP/plugin.so")
echo "plugin.so size: $size B"

# --- C host under qemu: query/call/set_host/callback/errors -----
cat >"$TMP/host.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
typedef struct { int abi_version; const char* id; } Info;
typedef struct {
  int abi_version;
  int (*call)(const char*, const char*, char*, int);
} Host;
static int host_call(const char* op, const char* params, char* out, int cap) {
  if (strcmp(op, "host.ping") != 0) {
    snprintf(out, cap, "host: unknown op %s", op);
    return 7;
  }
  if (!strstr(params, "example.t-native-hello")) {
    snprintf(out, cap, "host: bad params %s", params);
    return 8;
  }
  snprintf(out, cap, "{\"message\":\"pong\"}");
  return 0;
}
static int checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
  fprintf(stderr, "FAIL host: %s\n", msg); return 1; } \
  printf("PASS host: %s\n", msg); } while (0)
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  const Info* (*query)(void) = (void*)dlsym(h, "tiehuxer_native_query_v1");
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  void (*set_host)(const Host*) = (void*)dlsym(h, "tiehuxer_native_set_host_v1");
  CHECK(query && call && set_host, "dlsym contract three symbols");
  const Info* info = query();
  CHECK(info && info->abi_version == 1, "query abi=1");
  CHECK(info && strcmp(info->id, "example.t-native-hello") == 0, "query id");
  char out[4096];
  /* Before set_host: menu_action must fail by name, not crash. */
  int rc = call("menu_action",
      "{\"selected_text\":\"abc\"}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "原生宿主未设置") != NULL,
        "host callback before set_host fails by name");
  Host host = {1, host_call};
  set_host(&host);
  /* JSON parse (escapes + unicode) + host callback + generate. */
  rc = call("menu_action",
      "{\"selected_text\":\"a\\\"b\\u7ed3\\u7ef3\",\"n\":42}",
      out, sizeof out);
  CHECK(rc == 0, "menu_action rc=0");
  CHECK(strstr(out, "\"message\"") != NULL, "result has message");
  CHECK(strstr(out, "pong") != NULL, "host callback result in message");
  CHECK(strstr(out, "结绳") != NULL, "JSON \\u escape decoded");
  CHECK(strstr(out, "a\\\"b") != NULL, "JSON quote escape round-trips");
  /* Exception -> rc != 0 + error text. */
  rc = call("explode", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "explode") != NULL,
        "exception becomes rc!=0 + error text");
  /* Host non-zero -> rc != 0 carrying the host error text. */
  rc = call("host_fail", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "host: unknown op") != NULL,
        "host callback failure becomes rc!=0 + host text");
  /* Unknown op must fail. */
  rc = call("no_such_op", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未知操作") != NULL, "unknown op fails");
  /* Bad params JSON fails by name. */
  rc = call("menu_action", "{oops", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "JSON") != NULL, "bad params JSON fails");
  /* Out cap overflow: rc != 0, NUL-terminated inside cap, and
     never a truncated result claiming success. */
  char small[16];
  memset(small, 'x', sizeof small);
  rc = call("menu_action", "{\"selected_text\":\"abc\"}",
            small, sizeof small);
  CHECK(rc != 0, "cap overflow rc!=0");
  CHECK(memchr(small, '\0', sizeof small) != NULL,
        "cap overflow out NUL-terminated in cap");
  CHECK(strstr(small, "message") == NULL,
        "cap overflow is error text, not truncated result");
  printf("host checks: %d\n", checks);
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/host" "$TMP/host.c" -ldl
# qemu needs the aarch64 sysroot for the host's libc; the plugin
# itself has no DT_NEEDED (zero libc) and loads anywhere.
SYSROOT=$(aarch64-linux-gnu-gcc -print-sysroot)
[ -e "$SYSROOT/lib/ld-linux-aarch64.so.1" ] || SYSROOT=/usr/aarch64-linux-gnu
qemu-aarch64 -L "$SYSROOT" "$TMP/host" "$TMP/plugin.so" >"$TMP/host.log" 2>&1 \
    || { cat "$TMP/host.log" >&2; fail "qemu C host contract run"; }
cat "$TMP/host.log"
pass "qemu C host: query/call/set_host/callback/exception/cap"

# --- generic @导出 library ---------------------------------------
cat >"$TMP/lib.t" <<'EOF'
类 工具
    @静态
    方法 内部加倍(值 : 整数) : 整数
        返回 值 * 2
    结束 方法

    @静态
    @导出([[aster_add]])
    方法 加(左 : 整数, 右 : 整数) : 整数
        返回 左 + 右
    结束 方法

    @静态
    @导出([[aster_answer]])
    方法 答案() : 长整数
        返回 42
    结束 方法
结束 类
EOF
# --gc-keep the (mangled) internal method: kept in the image,
# still hidden from .dynsym. No --strip here so .symtab proves it.
INTERNAL=$(python3 -c "
name='工具'.encode().hex(); meth='内部加倍'.encode().hex()
print(f'__aster_cn_method_{name}_{meth}')")
"$BIN" build-t --so --soname libtool.so --gc-keep "$INTERNAL" \
    "$TMP/lib.t" -o "$TMP/libtool.so" >"$TMP/lib-build.log" 2>&1 \
    || { cat "$TMP/lib-build.log" >&2; fail "generic @导出 build"; }
readelf --dyn-syms -W "$TMP/libtool.so" >"$TMP/lib-dynsym.txt"
python3 - "$TMP/lib-dynsym.txt" <<'PY' || fail "generic dynsym defined set wrong"
import sys
defined = []
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    parts = line.split()
    if len(parts) >= 8 and parts[0][:-1].isdigit() and parts[6] != "UND":
        defined.append(parts[7].split("@")[0])
if set(defined) != {"aster_add", "aster_answer"}:
    print("defined dynsym:", sorted(defined), file=sys.stderr)
    sys.exit(1)
PY
pass "generic @导出 dynsym == exported set only"
# The internal method is unreferenced: without --gc-keep gc
# prunes it, with --gc-keep its body stays in .text (still
# hidden from .dynsym, checked above). .text size is the
# external evidence (the linker .symtab lists exports only).
"$BIN" build-t --so --soname libtool.so \
    "$TMP/lib.t" -o "$TMP/libtool-nokeep.so" >"$TMP/lib-build2.log" 2>&1 \
    || { cat "$TMP/lib-build2.log" >&2; fail "generic @导出 build (no gc-keep)"; }
text_size() {
    readelf -S -W "$1" 2>/dev/null | awk '$3 == ".text" {print $7}'
}
keep_text=$(text_size "$TMP/libtool.so")
nokeep_text=$(text_size "$TMP/libtool-nokeep.so")
python3 -c "
import sys
keep, nokeep = int(sys.argv[1], 16), int(sys.argv[2], 16)
sys.exit(0 if keep > nokeep else 1)" "$keep_text" "$nokeep_text" \
    || fail "--gc-keep did not keep internal body (.text keep=$keep_text nokeep=$nokeep_text)"
pass "--gc-keep keeps internal body in .text (hidden from dynsym)"
cat >"$TMP/libhost.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  int (*add)(int, int) = (void*)dlsym(h, "aster_add");
  long (*answer)(void) = (void*)dlsym(h, "aster_answer");
  if (!add || !answer) { fprintf(stderr, "dlsym failed\n"); return 1; }
  if (add(19, 23) != 42) { fprintf(stderr, "aster_add wrong\n"); return 1; }
  if (answer() != 42) { fprintf(stderr, "aster_answer wrong\n"); return 1; }
  printf("PASS host: generic @导出 calls\n");
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/libhost" "$TMP/libhost.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/libhost" "$TMP/libtool.so" \
    || fail "qemu generic @导出 host"
pass "qemu C host: generic @导出 symbols callable"

# --- named-error legs ---------------------------------------------
expect_fail() {
    desc="$1"; needle="$2"; shift 2
    if "$@" >"$TMP/err.log" 2>&1; then
        fail "$desc: build unexpectedly succeeded"
    fi
    grep -q "$needle" "$TMP/err.log" \
        || { cat "$TMP/err.log" >&2; fail "$desc: error does not name '$needle'"; }
    pass "$desc"
}
cat >"$TMP/dup.t" <<'EOF'
类 甲
    @静态
    @导出([[same_name]])
    方法 一() : 整数
        返回 1
    结束 方法
    @静态
    @导出([[same_name]])
    方法 二() : 整数
        返回 2
    结束 方法
结束 类
EOF
expect_fail "duplicate @导出 named error" "duplicate @导出" \
    "$BIN" build-t --so "$TMP/dup.t" -o "$TMP/dup.so"
cat >"$TMP/badsig.t" <<'EOF'
类 甲
    @静态
    @导出([[bad_sig]])
    方法 一(内容 : 文本) : 整数
        返回 1
    结束 方法
结束 类
EOF
expect_fail "@导出 文本 parameter named error" "指针/整数/长整数" \
    "$BIN" build-t --so "$TMP/badsig.t" -o "$TMP/badsig.so"
cat >"$TMP/nonstatic.t" <<'EOF'
类 甲
    @导出([[not_static]])
    方法 一() : 整数
        返回 1
    结束 方法
结束 类
EOF
expect_fail "@导出 non-static named error" "requires @静态" \
    "$BIN" build-t --so "$TMP/nonstatic.t" -o "$TMP/nonstatic.so"
cat >"$TMP/noplugin.t" <<'EOF'
类 甲
    @静态
    方法 一() : 整数
        返回 1
    结束 方法
结束 类
EOF
expect_fail "--native-plugin missing 原生插件 named error" "no class 原生插件" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/noplugin.t" -o "$TMP/noplugin.so"
cat >"$TMP/nocall.t" <<'EOF'
类 原生插件
    @静态
    方法 标识() : 文本
        返回 [[example.x]]
    结束 方法
结束 类
EOF
expect_fail "--native-plugin missing 调用 named error" "原生插件.调用 is missing" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/nocall.t" -o "$TMP/nocall.so"
expect_fail "--rope missing directory named error" "rope directory not found" \
    "$BIN" build-t --so --rope "$TMP/no-such-rope" "$TMP/lib.t" -o "$TMP/rope.so"
mkdir -p "$TMP/empty-rope"
expect_fail "--rope empty directory named error" "no .t files in rope" \
    "$BIN" build-t --so --rope "$TMP/empty-rope" "$TMP/lib.t" -o "$TMP/rope.so"
expect_fail "--native-plugin without --so named error" "only apply to --so" \
    "$BIN" build-t --native-plugin example.x "$TMP/lib.t" -o "$TMP/noso"

cat >"$TMP/badident.t" <<'EOF'
类 原生插件
    @静态
    方法 标识() : 整数
        返回 1
    结束 方法
    @静态
    方法 调用(操作 : 文本, 参数 : 文本) : 文本
        返回 [[{}]]
    结束 方法
结束 类
EOF
expect_fail "--native-plugin 标识 wrong signature named error" "标识(): 文本" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/badident.t" -o "$TMP/badident.so"
cat >"$TMP/prim.t" <<'EOF'
类 甲
    @静态
    @导出([[prim_entry]])
    方法 一() : 整数
        原生插件抛出([[x]])
        返回 1
    结束 方法
结束 类
EOF
expect_fail "contract primitive without --native-plugin named error" "原生宿主.调用" \
    "$BIN" build-t --so "$TMP/prim.t" -o "$TMP/prim.so"
expect_fail "@导出 in lower-t named error" "only supported in build-t --so" \
    "$BIN" lower-t --program "$TMP/lib.t"

# JSON rope alone: nested object/array/number/bool/null/escapes
# parse + generate round-trip in a static PIE under qemu.
cat >"$TMP/jsontest.t" <<'EOF'
类 启动类
    @静态
    方法 启动方法() : 整数
        变量 入参 : JSON对象 = JSON对象.解析([[{"a":{"b":[1,2.5,true,null,"x\ny"]},"c":"结绳"}]])
        如果 入参.是否有效() == 假 则
            控制台.输出错误行(入参.取错误())
            返回 1
        结束 如果
        变量 子 : JSON对象 = 入参.取对象([[a]])
        变量 数组 : JSON数组 = 子.取数组([[b]])
        如果 数组.长度() != 5 则
            返回 2
        结束 如果
        如果 数组.取整数(0, -1) != 1 则
            返回 3
        结束 如果
        如果 数组.取文本(4, [[]]) != [[x]] + Linux字符到文本(10) + [[y]] 则
            返回 4
        结束 如果
        变量 结果 : JSON对象 = 创建 JSON对象
        结果.置入对象([[a]], 子)
        结果.置入文本([[c]], 入参.取文本([[c]], [[]]))
        控制台.输出行(结果.到文本())
        返回 0
    结束 方法
结束 类
EOF
"$BIN" build-t --linux-static examples/t-native-plugin/rope/JSON.t \
    "$TMP/jsontest.t" -o "$TMP/jsontest" >"$TMP/json-build.log" 2>&1 \
    || { cat "$TMP/json-build.log" >&2; fail "JSON rope static build"; }
json_out=$(qemu-aarch64 "$TMP/jsontest") || fail "JSON rope qemu run"
[ "$json_out" = '{"a":{"b":[1,2.5,true,null,"x\ny"]},"c":"结绳"}' ] \
    || fail "JSON round-trip mismatch: $json_out"
pass "JSON rope nested/array/escape parse+generate round-trip"

# Default id: no 标识 method -> query answers --native-plugin id.
cat >"$TMP/min.t" <<'EOF'
类 原生插件
    @静态
    方法 调用(操作 : 文本, 参数 : 文本) : 文本
        返回 [[{"message":"hi"}]]
    结束 方法
结束 类
EOF
"$BIN" build-t --so --soname plugin.so --strip \
    --native-plugin example.default-id "$TMP/min.t" \
    -o "$TMP/min.so" >"$TMP/min-build.log" 2>&1 \
    || { cat "$TMP/min-build.log" >&2; fail "default-id plugin build"; }
cat >"$TMP/minhost.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
typedef struct { int abi_version; const char* id; } Info;
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  const Info* (*query)(void) = (void*)dlsym(h, "tiehuxer_native_query_v1");
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  if (!query || !call) return 1;
  const Info* info = query();
  if (!info || info->abi_version != 1 ||
      strcmp(info->id, "example.default-id") != 0) return 1;
  char out[256];
  if (call("anything", "{}", out, sizeof out) != 0) return 1;
  if (!strstr(out, "hi")) return 1;
  printf("PASS host: default id + stripped plugin call\n");
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/minhost" "$TMP/minhost.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/minhost" "$TMP/min.so" \
    || fail "qemu default-id plugin host"
pass "default id (no 标识) + --strip plugin callable under qemu"

# --- old-fail leg --------------------------------------------------
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --help 2>&1 | grep -q -- "--native-plugin"; then
        echo "SKIP old-fail: ASTER_OLD already has --native-plugin"
    else
        if "$ASTER_OLD" build-t --so --soname plugin.so \
            --native-plugin example.t-native-hello \
            --rope examples/t-native-plugin/rope \
            examples/t-native-plugin/main.t -o "$TMP/old-plugin.so" \
            >"$TMP/old.log" 2>&1; then
            fail "old aster unexpectedly built the native plugin"
        fi
        pass "old aster FAIL leg (no --native-plugin/--rope/@导出)"
    fi
else
    echo "SKIP old-fail: ASTER_OLD not set"
fi

echo "check-t-native-plugin: $PASS PASS"
