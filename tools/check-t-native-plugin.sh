#!/bin/sh
# .t native plugin check (2026-12-22, typed API 2026-12-23):
# build-t --so --native-plugin contract template (typed entries
# 菜单动作/补全/工具链构建 + 原生宿主 named methods, JSON inside
# the shim; legacy 调用 JSON entry compatible) + @导出 generic
# exports + --rope/--soname/--gc-keep/--strip.
#
# Evidence is external-tool based, not compiler self-report:
# readelf (dynsym/soname/symtab) for the export surface and a
# qemu-aarch64 C host that dlopens the .so and drives
# query/call/set_host, host callback, exception -> rc != 0,
# unknown op, out-cap overflow, and a generic @导出 library.
# The example plugin (examples/t-native-plugin) is typed and
# builds with no rope at all (shim JSON is self-contained);
# gc must keep exactly the three contract symbols in .dynsym.
# A typed-only plugin below tours every 原生宿主 named method.
#
# Old-fail leg: ASTER_OLD=<pre-typed aster> must fail to build
# the typed example (no 菜单动作参数/插件结果 types, or no
# --native-plugin at all). Without ASTER_OLD the leg is
# reported as skipped, never as passed.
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

# --- example plugin: typed contract, no rope ---------------------
"$BIN" build-t --so --soname plugin.so --strip \
    --native-plugin example.t-native-hello \
    examples/t-native-plugin/main.t -o "$TMP/plugin.so" \
    >"$TMP/build.log" 2>&1 || { cat "$TMP/build.log" >&2; fail "example plugin build"; }
pass "typed example plugin builds (--native-plugin, no rope)"
# Host chain (f-round regression): the host always passes the Linux
# basic library as --rope; its 逻辑型 proxy class made the shim emit
# a bool->bool identity cast that sema rejected. Same build + rope
# must succeed.
"$BIN" build-t --so --soname plugin.so \
    --native-plugin example.t-native-hello \
    --rope stdlib-t-linux \
    examples/t-native-plugin/main.t -o "$TMP/plugin-rope.so" \
    >"$TMP/build-rope.log" 2>&1 || { cat "$TMP/build-rope.log" >&2; fail "typed example plugin build with stdlib-t-linux rope"; }
pass "typed example plugin builds with stdlib-t-linux rope (host chain)"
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
static int seen_progress = 0, seen_notify = 0;
static int host_call(const char* op, const char* params, char* out, int cap) {
  if (strcmp(op, "project.info") == 0) {
    snprintf(out, cap, "{\"name\":\"演示工程\",\"type\":\"tie\",\"path\":\"/proj\"}");
    return 0;
  }
  if (strcmp(op, "progress.report") == 0) {
    if (!strstr(params, "\"percent\":50")) {
      snprintf(out, cap, "host: bad progress params %s", params);
      return 8;
    }
    seen_progress = 1;
    snprintf(out, cap, "{\"shown\":true}");
    return 0;
  }
  if (strcmp(op, "diagnostics.notify") == 0) {
    seen_notify = 1;
    snprintf(out, cap, "{}");
    return 0;
  }
  snprintf(out, cap, "host: unknown op %s", op);
  return 7;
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
  char out[8192];
  /* Before set_host: typed menu_action must fail by name. */
  int rc = call("menu_action",
      "{\"qualified_id\":\"example.hello\",\"selected_text\":\"abc\"}",
      out, sizeof out);
  CHECK(rc != 0 && strstr(out, "原生宿主未设置") != NULL,
        "host callback before set_host fails by name");
  Host host = {1, host_call};
  set_host(&host);
  /* Typed menu: params fields + settings + host named methods
     (project.info/progress.report) + result message/effects.
     Escapes + \u in selected_text must decode and re-escape. */
  rc = call("menu_action",
      "{\"qualified_id\":\"example.hello\","
      "\"class_name\":\"example.HelloAction\","
      "\"project_type\":\"tie\",\"file_extension\":\"t\","
      "\"selected_text\":\"a\\\"b\\u7ed3\\u7ef3\","
      "\"target_rel_path\":\"src/main.t\",\"target_kind\":\"file\","
      "\"settings\":{\"问候\":\"您好\"}}",
      out, sizeof out);
  CHECK(rc == 0, "typed menu_action rc=0");
  CHECK(strstr(out, "\"message\"") != NULL, "result has message");
  CHECK(strstr(out, "您好") != NULL, "settings 取文本 in message");
  CHECK(strstr(out, "演示工程") != NULL, "原生宿主.项目信息 in message");
  CHECK(strstr(out, "结绳") != NULL, "JSON \\u escape decoded");
  CHECK(strstr(out, "a\\\"b") != NULL, "JSON quote escape round-trips");
  CHECK(strstr(out, "\"effects\"") != NULL &&
        strstr(out, "\"type\":\"notify\"") != NULL &&
        strstr(out, "example.hello") != NULL,
        "插件结果 添加通知 effect serialized");
  CHECK(seen_progress, "原生宿主.报告进度 reached host with percent");
  /* Typed completion: items with kinds. */
  rc = call("completion",
      "{\"class_name\":\"example.Complete\",\"prefix\":\"输\","
      "\"file_path\":\"src/main.t\",\"language_id\":\"tiecode\","
      "\"line\":3,\"column\":5,\"settings\":{}}",
      out, sizeof out);
  CHECK(rc == 0, "typed completion rc=0");
  CHECK(strstr(out, "\"items\"") != NULL, "completion items present");
  CHECK(strstr(out, "\"kind\":\"keyword\"") != NULL, "添加关键字 kind");
  CHECK(strstr(out, "\"kind\":\"function\"") != NULL, "添加函数 kind");
  CHECK(strstr(out, "\"kind\":\"snippet\"") != NULL, "添加片段 kind");
  CHECK(strstr(out, "\"insert_text\"") != NULL, "insert_text present");
  /* Typed toolchain: nested project + sources[] + settings. */
  rc = call("toolchain_build",
      "{\"tool\":\"example.tool\",\"class_name\":\"example.Build\","
      "\"build_target\":\"apk\",\"action\":\"build\",\"kind\":\"debug\","
      "\"release\":false,\"config_id\":\"example.debug\","
      "\"config_title\":\"调试\",\"project\":{\"name\":\"演示工程\","
      "\"type\":\"tie\",\"path\":\"/proj\",\"package_name\":\"com.example\"},"
      "\"output_dir\":\"/proj/build\",\"output_rel_path\":\"build\","
      "\"entry_file\":\"src/main.t\","
      "\"sources\":[\"src/main.t\",\"src/util.t\"],\"settings\":{}}",
      out, sizeof out);
  CHECK(rc == 0, "typed toolchain_build rc=0");
  CHECK(strstr(out, "\"ok\":true") != NULL, "toolchain ok=true");
  CHECK(strstr(out, "演示工程") != NULL, "toolchain project name parsed");
  CHECK(strstr(out, "\"log\":[") != NULL &&
        strstr(out, "源文件 2 个") != NULL,
        "toolchain sources count + log serialized");
  CHECK(strstr(out, "\"package_name\":\"com.example\"") != NULL,
        "toolchain package_name serialized");
  CHECK(strstr(out, "\"diagnostics\":[]") != NULL,
        "toolchain diagnostics array present");
  rc = call("toolchain_build",
      "{\"tool\":\"example.tool\",\"sources\":[],\"settings\":{}}",
      out, sizeof out);
  CHECK(rc == 0 && strstr(out, "\"ok\":false") != NULL,
        "toolchain empty sources -> 失败 ok=false");
  /* Legacy entry still reachable for non-typed ops. */
  rc = call("explode", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "explode") != NULL,
        "legacy explode exception rc!=0 + error text");
  rc = call("host_fail", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "host: unknown op") != NULL,
        "legacy host failure rc!=0 + host text");
  /* Unknown op falls to legacy entry, which throws by name. */
  rc = call("no_such_op", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未知操作") != NULL, "unknown op fails");
  /* Bad params JSON fails by name on typed entries. */
  rc = call("menu_action", "{oops", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "参数 JSON 无效") != NULL,
        "bad menu params JSON fails by name");
  rc = call("completion", "[1,2]", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "参数 JSON 无效") != NULL,
        "non-object completion params fails by name");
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
pass "qemu C host: typed menu/completion/toolchain + legacy + cap"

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
expect_fail "--native-plugin no entry named error" "no plugin entry" \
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
cat >"$TMP/badmenu.t" <<'EOF'
类 原生插件
    @静态
    方法 菜单动作(参数 : 文本) : 插件结果
        返回 插件结果.空()
    结束 方法
结束 类
EOF
expect_fail "typed 菜单动作 wrong param type named error" "菜单动作参数" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/badmenu.t" -o "$TMP/badmenu.so"
cat >"$TMP/badreturn.t" <<'EOF'
类 原生插件
    @静态
    方法 补全(参数 : 补全参数) : 文本
        返回 [[{}]]
    结束 方法
结束 类
EOF
expect_fail "typed 补全 wrong return type named error" "补全结果" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/badreturn.t" -o "$TMP/badreturn.so"
cat >"$TMP/reserved.t" <<'EOF'
类 插件结果
    变量 消息 : 文本
结束 类
类 原生插件
    @静态
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        返回 插件结果.空()
    结束 方法
结束 类
EOF
expect_fail "reserved typed class redefinition named error" "reserved" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/reserved.t" -o "$TMP/reserved.so"
cat >"$TMP/dupentry.t" <<'EOF'
类 原生插件
    @静态
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        返回 插件结果.空()
    结束 方法
    @静态
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        返回 插件结果.空()
    结束 方法
结束 类
EOF
expect_fail "duplicate typed entry named error" "more than once" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/dupentry.t" -o "$TMP/dupentry.so"
cat >"$TMP/nonstaticentry.t" <<'EOF'
类 原生插件
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        返回 插件结果.空()
    结束 方法
结束 类
EOF
expect_fail "typed entry non-static named error" "requires @静态" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/nonstaticentry.t" -o "$TMP/nonstaticentry.so"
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
  /* Typed op with only the legacy entry falls back to it. */
  if (call("menu_action", "{}", out, sizeof out) != 0) return 1;
  if (call("completion", "{}", out, sizeof out) != 0) return 1;
  if (!strstr(out, "hi")) return 1;
  printf("PASS host: default id + stripped plugin call\n");
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/minhost" "$TMP/minhost.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/minhost" "$TMP/min.so" \
    || fail "qemu default-id plugin host"
pass "legacy-only plugin: default id + typed ops fall back to 调用"

# --- typed-only plugin: 原生宿主 named-method tour ----------------
# No legacy entry, no rope: menu tours every named host method
# and all four effect kinds; missing typed entry and unknown op
# must throw by name; settings 取整数/取逻辑值 exercised.
cat >"$TMP/typed.t" <<'EOF'
类 原生插件
    @静态
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        变量 摘要 : 文本 = [[]]
        变量 工程 : 项目信息 = 原生宿主.项目信息()
        摘要 = 摘要 + 工程.名称 + [[|]] + 工程.类型 + [[|]] + 工程.路径
        变量 设置 : 插件设置 = 原生宿主.项目设置()
        摘要 = 摘要 + [[|]] + 设置.取文本([[主题]], [[无]])
        摘要 = 摘要 + [[|]] + Linux长整数到文本(参数.设置.取整数([[次数]], 0))
        如果 参数.设置.取逻辑值([[开关]], 假) 则
            摘要 = 摘要 + [[|开]]
        否则
            摘要 = 摘要 + [[|关]]
        结束 如果
        原生宿主.通知([[巡游通知]])
        原生宿主.上报诊断([[警告]], [[巡游诊断]])
        原生宿主.上报位置诊断([[错误]], [[巡游位置诊断]], [[src/main.t]], 7, 9)
        摘要 = 摘要 + [[|]] + 原生宿主.读取工作区文本([[README.md]])
        原生宿主.写入工作区文本([[out.txt]], [[写出内容]])
        原生宿主.请求删除工作区文件([[old.txt]])
        变量 目标 : 工作区目标 = 原生宿主.工作区目标()
        摘要 = 摘要 + [[|]] + 目标.路径 + [[|]] + 目标.类型
        摘要 = 摘要 + [[|]] + 原生宿主.选中文本()
        变量 文档 : 文档快照 = 原生宿主.文档文本()
        摘要 = 摘要 + [[|]] + 文档.路径 + [[|]] + 文档.文本内容
        如果 文档.是否截断 则
            摘要 = 摘要 + [[|截断]]
        结束 如果
        原生宿主.替换选中文本([[替换后]])
        变量 上下文 : 补全上下文 = 原生宿主.补全上下文()
        摘要 = 摘要 + [[|]] + 上下文.前缀 + [[|]] + 上下文.语言标识
        摘要 = 摘要 + [[|]] + Linux长整数到文本(上下文.行)
        变量 快照 : 设计器快照 = 原生宿主.设计器快照()
        如果 快照.是否已加载 则
            摘要 = 摘要 + [[|]] + 快照.文件名 + [[|]] + Linux长整数到文本(快照.节点数量) + [[|]] + 快照.选中标识
        结束 如果
        变量 结果 : 插件结果 = 插件结果.通知(摘要)
        结果.添加通知([[效果通知]])
        结果.替换选中文本([[效果替换]])
        结果.写入文件([[gen.txt]], [[生成内容]])
        结果.请求删除文件([[del.txt]])
        返回 结果
    结束 方法
结束 类
EOF
"$BIN" build-t --so --soname typed.so --strip \
    --native-plugin example.typed "$TMP/typed.t" \
    -o "$TMP/typed.so" >"$TMP/typed-build.log" 2>&1 \
    || { cat "$TMP/typed-build.log" >&2; fail "typed-only plugin build"; }
pass "typed-only plugin builds (no legacy entry, no rope)"
cat >"$TMP/typedhost.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
typedef struct { int abi_version; const char* id; } Info;
typedef struct {
  int abi_version;
  int (*call)(const char*, const char*, char*, int);
} Host;
static int seen = 0;
#define SEEN(n) seen |= (1 << (n))
static int host_call(const char* op, const char* params, char* out, int cap) {
  if (strcmp(op, "project.info") == 0) {
    snprintf(out, cap, "{\"name\":\"巡游工程\",\"type\":\"tie\",\"path\":\"/p\"}");
  } else if (strcmp(op, "project.settings") == 0) {
    snprintf(out, cap, "{\"settings\":{\"主题\":\"深色\"}}");
  } else if (strcmp(op, "diagnostics.notify") == 0) {
    if (!strstr(params, "巡游通知")) return 8;
    SEEN(0); snprintf(out, cap, "{}");
  } else if (strcmp(op, "diagnostics.report") == 0) {
    if (strstr(params, "\"line\":7") && strstr(params, "\"column\":9") &&
        strstr(params, "src/main.t")) SEEN(2);
    else if (strstr(params, "\"level\":\"警告\"")) SEEN(1);
    else return 8;
    snprintf(out, cap, "{}");
  } else if (strcmp(op, "workspace.read_text") == 0) {
    if (!strstr(params, "README.md")) return 8;
    snprintf(out, cap, "{\"content\":\"文件内容\",\"truncated\":false}");
  } else if (strcmp(op, "workspace.write_text") == 0) {
    if (!strstr(params, "out.txt") || !strstr(params, "写出内容")) return 8;
    SEEN(3); snprintf(out, cap, "{\"queued\":false}");
  } else if (strcmp(op, "workspace.request_delete") == 0) {
    if (!strstr(params, "old.txt")) return 8;
    SEEN(4); snprintf(out, cap, "{\"queued\":true}");
  } else if (strcmp(op, "workspace.target") == 0) {
    snprintf(out, cap, "{\"path\":\"src\",\"kind\":\"dir\"}");
  } else if (strcmp(op, "editor.selected_text") == 0) {
    snprintf(out, cap, "{\"text\":\"选中词\"}");
  } else if (strcmp(op, "editor.document_text") == 0) {
    snprintf(out, cap, "{\"path\":\"src/main.t\",\"text\":\"文档正文\",\"truncated\":true}");
  } else if (strcmp(op, "editor.replace_selection") == 0) {
    if (!strstr(params, "替换后")) return 8;
    SEEN(5); snprintf(out, cap, "{\"queued\":false}");
  } else if (strcmp(op, "complete.context") == 0) {
    snprintf(out, cap, "{\"prefix\":\"输\",\"file_path\":\"src/main.t\","
             "\"language_id\":\"tiecode\",\"line\":11,\"column\":2,"
             "\"class_name\":\"example.Complete\"}");
  } else if (strcmp(op, "designer.snapshot") == 0) {
    snprintf(out, cap, "{\"loaded\":true,\"file_name\":\"main.layout\","
             "\"class_name\":\"example.Main\",\"node_count\":12,"
             "\"selected_id\":\"node-3\"}");
  } else {
    snprintf(out, cap, "host: unknown op %s", op);
    return 7;
  }
  return 0;
}
static int checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
  fprintf(stderr, "FAIL typedhost: %s (out=%s)\n", msg, out); return 1; } \
  printf("PASS typedhost: %s\n", msg); } while (0)
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  void (*set_host)(const Host*) = (void*)dlsym(h, "tiehuxer_native_set_host_v1");
  char out[8192] = "";
  CHECK(call && set_host, "dlsym call/set_host");
  Host host = {1, host_call};
  set_host(&host);
  int rc = call("menu_action",
      "{\"qualified_id\":\"example.tour\",\"settings\":{\"次数\":42,\"开关\":true}}",
      out, sizeof out);
  CHECK(rc == 0, "typed tour menu_action rc=0");
  CHECK(strstr(out, "巡游工程|tie|/p|深色|42|开") != NULL,
        "project/settings/取整数/取逻辑值 in summary");
  CHECK(strstr(out, "文件内容|src|dir|选中词") != NULL,
        "read_text/target/selected_text in summary");
  CHECK(strstr(out, "src/main.t|文档正文|截断") != NULL,
        "文档快照 路径/文本内容/是否截断 in summary");
  CHECK(strstr(out, "输|tiecode|11") != NULL, "补全上下文 in summary");
  CHECK(strstr(out, "main.layout|12|node-3") != NULL,
        "设计器快照 in summary");
  CHECK(seen == 0x3f, "all void named host methods reached host");
  CHECK(strstr(out, "\"type\":\"notify\"") != NULL &&
        strstr(out, "\"type\":\"replace_selection\"") != NULL &&
        strstr(out, "\"type\":\"write_text\"") != NULL &&
        strstr(out, "\"type\":\"request_delete\"") != NULL,
        "all four effect kinds serialized");
  CHECK(strstr(out, "gen.txt") != NULL && strstr(out, "del.txt") != NULL,
        "effect paths serialized");
  rc = call("completion", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未实现补全入口") != NULL,
        "missing typed entry throws by name");
  rc = call("toolchain_build", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未实现工具链构建入口") != NULL,
        "missing toolchain entry throws by name");
  rc = call("whatever", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未知操作") != NULL,
        "typed-only unknown op throws by name");
  printf("typedhost checks: %d\n", checks);
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/typedhost" "$TMP/typedhost.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/typedhost" "$TMP/typed.so" \
    >"$TMP/typedhost.log" 2>&1 \
    || { cat "$TMP/typedhost.log" >&2; fail "qemu typed-only host tour"; }
cat "$TMP/typedhost.log"
pass "qemu C host: 原生宿主 named-method tour + effects + missing entry"

# Effects overflow (17th) and null typed return throw by name.
cat >"$TMP/overflow.t" <<'EOF'
类 原生插件
    @静态
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        变量 结果 : 插件结果 = 插件结果.空()
        变量 i : 整数 = 0
        循环(i < 17)
            结果.添加通知([[n]])
            i = i + 1
        结束 循环
        返回 结果
    结束 方法
结束 类
EOF
cat >"$TMP/nullret.t" <<'EOF'
类 原生插件
    @静态
    方法 补全(参数 : 补全参数) : 补全结果
        返回 空
    结束 方法
结束 类
EOF
for pair in "overflow menu_action 上限" "nullret completion 返回了空"; do
    set -- $pair
    "$BIN" build-t --so --soname "$1.so" --strip \
        --native-plugin "example.$1" "$TMP/$1.t" \
        -o "$TMP/$1.so" >"$TMP/$1-build.log" 2>&1 \
        || { cat "$TMP/$1-build.log" >&2; fail "$1 plugin build"; }
    cat >"$TMP/errhost.c" <<EOF
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) return 1;
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  char out[1024];
  int rc = call("$2", "{}", out, sizeof out);
  if (rc == 0 || !strstr(out, "$3")) {
    fprintf(stderr, "rc=%d out=%s\n", rc, out);
    return 1;
  }
  printf("PASS errhost: $1 -> %s\n", out);
  return 0;
}
EOF
    aarch64-linux-gnu-gcc -O1 -o "$TMP/errhost" "$TMP/errhost.c" -ldl
    qemu-aarch64 -L "$SYSROOT" "$TMP/errhost" "$TMP/$1.so" \
        || fail "qemu $1 named-throw host"
    pass "$1 throws by name under qemu host"
done

# --- old-fail leg --------------------------------------------------
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --so --soname plugin.so \
        --native-plugin example.t-native-hello \
        examples/t-native-plugin/main.t -o "$TMP/old-plugin.so" \
        >"$TMP/old.log" 2>&1; then
        fail "old aster unexpectedly built the typed native plugin"
    fi
    pass "old aster FAIL leg (no typed plugin API)"
else
    echo "SKIP old-fail: ASTER_OLD not set"
fi

echo "check-t-native-plugin: $PASS PASS"
