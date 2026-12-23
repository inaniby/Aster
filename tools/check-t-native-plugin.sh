#!/bin/sh
# .t native plugin check (2026-12-22, typed API + original
# form 2026-12-23): build-t --so --native-plugin contract
# template (original form: entry classes inheriting
# 菜单动作入口/补全入口/工具链入口/构建任务入口, events,
# 插件工具/插件提示,
# @插件配置 validation; typed entries 菜单动作/补全/工具链构建
# + 原生宿主 named methods, JSON inside the shim; legacy 调用
# JSON entry compatible) + @导出 generic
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
expect_fail "--native-plugin missing entry class named error" "no plugin entry class" \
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

# --- original form: entry classes + events + 插件工具 -----------
# Multi-file, one class per extension point, @插件配置 validated
# against the manifest id; menu event tours every 插件工具
# method: write/delete/replace/插件提示 must collect as effects
# (host must NOT see workspace.write_text etc. during the menu
# call), the rest go through host_call. A declaration-only SDK
# rope file (base classes + 扩展点名称) is consumed.
cat >"$TMP/sdk-decl.t" <<'EOF'
类 菜单动作入口
    定义事件 被点击(参数 : 菜单动作参数)
结束 类
类 补全入口
    定义事件 补全事件(参数 : 补全参数, 结果 : 补全结果)
结束 类
类 工具链入口
    定义事件 构建事件(参数 : 工具链参数, 结果 : 工具链结果)
结束 类
类 扩展点名称
    常量 编辑器菜单 : 文本 = [[editor.menu]]
    常量 代码补全 : 文本 = [[editor.completion]]
    常量 工具链 : 文本 = [[toolchain]]
结束 类
EOF
cat >"$TMP/orig-menu.t" <<'EOF'
@插件配置.ID([[example.original]])
@插件配置.名称([[原版形态巡游]])
@插件配置.描述([[注解只校验，清单为准]])
@插件配置.版本号([[1001]])
@插件配置.版本名称([[1.0]])
@插件配置.引擎([[plugin]])
@插件配置.扩展点(扩展点名称.编辑器菜单)
类 我的菜单动作 : 菜单动作入口
    变量 计数 : 整数 = 0

    事件 我的菜单动作:被点击(参数 : 菜单动作参数)
        本对象.计数 = 本对象.计数 + 1
        变量 摘要 : 文本 = [[计数]] + Linux长整数到文本(本对象.计数)
        变量 项目 : 项目信息 = 插件工具.取项目信息()
        摘要 = 摘要 + [[|]] + 项目.名称 + [[|]] + 项目.类型
        变量 设置 : 插件设置 = 插件工具.取项目设置()
        摘要 = 摘要 + [[|]] + 设置.取文本([[主题]], [[无]])
        插件工具.报告进度([[执行中]], 50)
        插件提示(摘要)
        插件工具.通知([[工具通知]])
        插件工具.上报诊断([[警告]], [[巡游诊断]])
        插件工具.上报位置诊断([[错误]], [[位置诊断]], [[src/main.t]], 7, 9)
        插件提示([[读：]] + 插件工具.读取工作区文本([[README.md]]))
        插件工具.写入工作区文本([[gen.txt]], [[生成内容]])
        插件工具.请求删除工作区文件([[del.txt]])
        变量 目标 : 工作区目标 = 插件工具.取工作区目标()
        插件提示([[目标：]] + 目标.路径 + [[|]] + 目标.类型)
        插件提示([[选中：]] + 插件工具.取选中文本())
        变量 文档 : 文档快照 = 插件工具.取文档文本()
        插件提示([[文档：]] + 文档.路径)
        插件工具.替换选中文本([[替换后]])
        变量 上下文 : 补全上下文 = 插件工具.取补全上下文()
        插件提示([[上下文：]] + 上下文.前缀)
        变量 快照 : 设计器快照 = 插件工具.取设计器快照()
        插件提示([[快照：]] + 快照.文件名)
    结束 事件
结束 类
EOF
cat >"$TMP/orig-rest.t" <<'EOF'
@插件配置.扩展点(扩展点名称.代码补全)
类 我的补全 : 补全入口
    事件 我的补全:补全事件(参数 : 补全参数, 结果 : 补全结果)
        // 菜单事件之外 插件提示 经宿主词表即时通知。
        插件提示([[补全开始：]] + 参数.前缀)
        结果.添加关键字([[如果]], [[如果 ]], [[条件分支]])
        结果.添加片段([[方法模板]], [[方法 名称()]], [[方法骨架]])
    结束 事件
结束 类

@插件配置.扩展点(扩展点名称.工具链)
类 我的构建 : 工具链入口
    事件 我的构建:构建事件(参数 : 工具链参数, 结果 : 工具链结果)
        如果 参数.源文件数量 == 0 则
            结果.消息 = [[没有源文件可构建]]
            结果.添加诊断([[错误]], [[无源文件]], [[]], 0, 0)
            返回
        结束 如果
        结果.是否成功 = 真
        结果.消息 = [[构建完成：]] + 参数.工程名称
        结果.输出路径 = 参数.输出目录
        结果.包名 = 参数.包名
        结果.添加日志([[源文件 ]] + Linux长整数到文本(参数.源文件数量) + [[ 个]])
    结束 事件
结束 类
EOF
"$BIN" build-t --so --soname original.so --strip \
    --native-plugin example.original \
    "$TMP/sdk-decl.t" "$TMP/orig-menu.t" "$TMP/orig-rest.t" \
    -o "$TMP/original.so" >"$TMP/original-build.log" 2>&1 \
    || { cat "$TMP/original-build.log" >&2; fail "original-form plugin build"; }
pass "original-form plugin builds (multi-file, SDK decl consumed)"
readelf --dyn-syms -W "$TMP/original.so" >"$TMP/original-dynsym.txt"
python3 - "$TMP/original-dynsym.txt" <<'PY' || fail "original-form dynsym defined set wrong"
import sys
defined = []
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    parts = line.split()
    if len(parts) >= 8 and parts[0][:-1].isdigit() and parts[6] != "UND":
        defined.append(parts[7].split("@")[0])
want = {"tiehuxer_native_query_v1", "tiehuxer_native_call_v1",
        "tiehuxer_native_set_host_v1"}
if set(defined) != want:
    print("defined dynsym:", sorted(defined), file=sys.stderr)
    sys.exit(1)
PY
pass "original-form dynsym == contract three symbols"
cat >"$TMP/orighost.c" <<'EOF'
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
  } else if (strcmp(op, "progress.report") == 0) {
    if (!strstr(params, "\"percent\":50")) return 8;
    SEEN(0); snprintf(out, cap, "{}");
  } else if (strcmp(op, "diagnostics.notify") == 0) {
    /* Only the completion event may notify immediately; menu
       插件提示 must arrive as effects, never here. */
    if (!strstr(params, "补全开始")) return 8;
    SEEN(1); snprintf(out, cap, "{}");
  } else if (strcmp(op, "diagnostics.report") == 0) {
    if (strstr(params, "\"line\":7")) SEEN(3);
    else if (strstr(params, "\"level\":\"警告\"")) SEEN(2);
    else return 8;
    snprintf(out, cap, "{}");
  } else if (strcmp(op, "workspace.read_text") == 0) {
    snprintf(out, cap, "{\"content\":\"文件内容\"}");
  } else if (strcmp(op, "workspace.target") == 0) {
    snprintf(out, cap, "{\"path\":\"src\",\"kind\":\"dir\"}");
  } else if (strcmp(op, "editor.selected_text") == 0) {
    snprintf(out, cap, "{\"text\":\"选中词\"}");
  } else if (strcmp(op, "editor.document_text") == 0) {
    snprintf(out, cap, "{\"path\":\"src/main.t\",\"text\":\"正文\",\"truncated\":false}");
  } else if (strcmp(op, "complete.context") == 0) {
    snprintf(out, cap, "{\"prefix\":\"输\",\"file_path\":\"src/main.t\","
             "\"language_id\":\"tiecode\",\"line\":1,\"column\":1,"
             "\"class_name\":\"example.Complete\"}");
  } else if (strcmp(op, "designer.snapshot") == 0) {
    snprintf(out, cap, "{\"loaded\":true,\"file_name\":\"main.layout\","
             "\"class_name\":\"example.Main\",\"node_count\":3,"
             "\"selected_id\":\"n1\"}");
  } else {
    /* workspace.write_text / request_delete /
       editor.replace_selection during a menu event must be
       effects, not host calls. */
    snprintf(out, cap, "host: unexpected op %s", op);
    return 7;
  }
  return 0;
}
static int checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
  fprintf(stderr, "FAIL orighost: %s (out=%s)\n", msg, out); return 1; } \
  printf("PASS orighost: %s\n", msg); } while (0)
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  const Info* (*query)(void) = (void*)dlsym(h, "tiehuxer_native_query_v1");
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  void (*set_host)(const Host*) = (void*)dlsym(h, "tiehuxer_native_set_host_v1");
  char out[8192] = "";
  CHECK(query && call && set_host, "dlsym contract three symbols");
  const Info* info = query();
  CHECK(info && strcmp(info->id, "example.original") == 0, "query id");
  Host host = {1, host_call};
  set_host(&host);
  int rc = call("menu_action",
      "{\"qualified_id\":\"example.tour\",\"selected_text\":\"abc\"}",
      out, sizeof out);
  CHECK(rc == 0, "original menu_action rc=0");
  CHECK(strstr(out, "\"effects\"") != NULL, "menu effects present");
  CHECK(strstr(out, "计数1|巡游工程|tie|深色") != NULL,
        "插件提示 summary effect (field init + 取项目信息/取项目设置)");
  CHECK(strstr(out, "工具通知") != NULL, "插件工具.通知 effect");
  CHECK(strstr(out, "读：文件内容") != NULL, "读取工作区文本 effect");
  CHECK(strstr(out, "\"type\":\"write_text\"") != NULL &&
        strstr(out, "gen.txt") != NULL,
        "写入工作区文本 collected as write_text effect");
  CHECK(strstr(out, "\"type\":\"request_delete\"") != NULL &&
        strstr(out, "del.txt") != NULL,
        "请求删除工作区文件 collected as request_delete effect");
  CHECK(strstr(out, "\"type\":\"replace_selection\"") != NULL &&
        strstr(out, "替换后") != NULL,
        "替换选中文本 collected as replace_selection effect");
  CHECK(strstr(out, "目标：src|dir") != NULL, "取工作区目标 effect");
  CHECK(strstr(out, "选中：选中词") != NULL, "取选中文本 effect");
  CHECK(strstr(out, "文档：src/main.t") != NULL, "取文档文本 effect");
  CHECK(strstr(out, "上下文：输") != NULL, "取补全上下文 effect");
  CHECK(strstr(out, "快照：main.layout") != NULL, "取设计器快照 effect");
  CHECK(seen == 0xd, "报告进度/上报诊断/上报位置诊断 reached host");
  /* Fresh instance per call: field counter restarts at 1. */
  rc = call("menu_action", "{}", out, sizeof out);
  CHECK(rc == 0 && strstr(out, "计数1|") != NULL &&
        strstr(out, "计数2") == NULL,
        "entry instance is fresh per call (no resident state)");
  rc = call("completion",
      "{\"prefix\":\"输\",\"settings\":{}}", out, sizeof out);
  CHECK(rc == 0, "original completion rc=0");
  CHECK(strstr(out, "\"kind\":\"keyword\"") != NULL &&
        strstr(out, "\"kind\":\"snippet\"") != NULL,
        "补全事件 结果.添加候选 serialized");
  CHECK(seen & 0x2, "插件提示 outside menu notifies via host");
  rc = call("toolchain_build",
      "{\"project\":{\"name\":\"巡游工程\",\"package_name\":\"com.example\"},"
      "\"output_dir\":\"/p/build\",\"sources\":[\"a.t\",\"b.t\"],"
      "\"settings\":{}}",
      out, sizeof out);
  CHECK(rc == 0 && strstr(out, "\"ok\":true") != NULL,
        "构建事件 success ok=true");
  CHECK(strstr(out, "构建完成：巡游工程") != NULL &&
        strstr(out, "\"package_name\":\"com.example\"") != NULL &&
        strstr(out, "源文件 2 个") != NULL,
        "构建事件 结果 fields + log serialized");
  rc = call("toolchain_build", "{\"sources\":[],\"settings\":{}}",
            out, sizeof out);
  CHECK(rc == 0 && strstr(out, "\"ok\":false") != NULL &&
        strstr(out, "没有源文件可构建") != NULL &&
        strstr(out, "\"severity\":\"错误\"") != NULL,
        "构建事件 failure message + diagnostic serialized");
  rc = call("no_such_op", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未知操作") != NULL,
        "original-form unknown op throws by name");
  printf("orighost checks: %d\n", checks);
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/orighost" "$TMP/orighost.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/orighost" "$TMP/original.so" \
    >"$TMP/orighost.log" 2>&1 \
    || { cat "$TMP/orighost.log" >&2; fail "qemu original-form host tour"; }
cat "$TMP/orighost.log"
pass "qemu C host: original-form menu/completion/toolchain + effects"

# The shipped original-form example builds as documented.
"$BIN" build-t --so --soname plugin.so --strip \
    --native-plugin example.t-native-original \
    examples/t-native-plugin/original-form.t \
    -o "$TMP/original-example.so" >"$TMP/original-example.log" 2>&1 \
    || { cat "$TMP/original-example.log" >&2; fail "original-form example build"; }
pass "original-form example builds (examples/t-native-plugin/original-form.t)"

# Toolchain event that sets nothing throws by name (no fake ok).
cat >"$TMP/unset.t" <<'EOF'
类 我的构建 : 工具链入口
    事件 我的构建:构建事件(参数 : 工具链参数, 结果 : 工具链结果)
        结果.添加日志([[只写日志]])
    结束 事件
结束 类
EOF
"$BIN" build-t --so --soname unset.so --strip \
    --native-plugin example.unset "$TMP/unset.t" \
    -o "$TMP/unset.so" >"$TMP/unset-build.log" 2>&1 \
    || { cat "$TMP/unset-build.log" >&2; fail "unset toolchain plugin build"; }
cat >"$TMP/unset-host.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) return 1;
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  char out[1024];
  int rc = call("toolchain_build", "{}", out, sizeof out);
  if (rc == 0 || !strstr(out, "未设置结果")) {
    fprintf(stderr, "rc=%d out=%s\n", rc, out);
    return 1;
  }
  printf("PASS unset-host: %s\n", out);
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/unset-host" "$TMP/unset-host.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/unset-host" "$TMP/unset.so" \
    || fail "qemu unset toolchain named-throw host"
pass "构建事件 unset result throws by name under qemu host"

# Typed form may also use 插件工具/插件提示 (shared surface).
cat >"$TMP/typed-tools.t" <<'EOF'
类 原生插件
    @静态
    方法 菜单动作(参数 : 菜单动作参数) : 插件结果
        变量 项目 : 项目信息 = 插件工具.取项目信息()
        插件提示([[类型化形态提示]])
        返回 插件结果.通知(项目.名称)
    结束 方法
结束 类
EOF
"$BIN" build-t --so --soname typed-tools.so --strip \
    --native-plugin example.typed-tools "$TMP/typed-tools.t" \
    -o "$TMP/typed-tools.so" >"$TMP/typed-tools-build.log" 2>&1 \
    || { cat "$TMP/typed-tools-build.log" >&2; fail "typed 插件工具 plugin build"; }
cat >"$TMP/typed-tools-host.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
typedef struct {
  int abi_version;
  int (*call)(const char*, const char*, char*, int);
} Host;
static int seen_notify = 0;
static int host_call(const char* op, const char* params, char* out, int cap) {
  if (strcmp(op, "project.info") == 0) {
    snprintf(out, cap, "{\"name\":\"工具工程\"}");
    return 0;
  }
  if (strcmp(op, "diagnostics.notify") == 0 &&
      strstr(params, "类型化形态提示")) {
    seen_notify = 1;
    snprintf(out, cap, "{}");
    return 0;
  }
  snprintf(out, cap, "host: unknown op %s", op);
  return 7;
}
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) return 1;
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  void (*set_host)(const Host*) = (void*)dlsym(h, "tiehuxer_native_set_host_v1");
  Host host = {1, host_call};
  set_host(&host);
  char out[1024];
  int rc = call("menu_action", "{}", out, sizeof out);
  if (rc != 0 || !strstr(out, "工具工程") || !seen_notify) {
    fprintf(stderr, "rc=%d out=%s notify=%d\n", rc, out, seen_notify);
    return 1;
  }
  printf("PASS typed-tools-host: 插件工具/插件提示 in typed form\n");
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/typed-tools-host" "$TMP/typed-tools-host.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/typed-tools-host" "$TMP/typed-tools.so" \
    || fail "qemu typed 插件工具 host"
pass "插件工具/插件提示 usable from typed form (host notify)"

# --- original-form named-error legs --------------------------------
cat >"$TMP/point-mismatch.t" <<'EOF'
@插件配置.扩展点(扩展点名称.代码补全)
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "扩展点 annotation vs base mismatch named error" "does not match base" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/point-mismatch.t" -o "$TMP/x.so"
cat >"$TMP/point-nobase.t" <<'EOF'
@插件配置.扩展点(扩展点名称.编辑器菜单)
类 我的菜单
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "扩展点 annotation without base named error" "inherit 菜单动作入口" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/point-nobase.t" -o "$TMP/x.so"
cat >"$TMP/id-conflict.t" <<'EOF'
@插件配置.ID([[example.other]])
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "@插件配置.ID vs --native-plugin conflict named error" "conflicts with --native-plugin" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/id-conflict.t" -o "$TMP/x.so"
cat >"$TMP/config-unknown.t" <<'EOF'
@插件配置.未知字段([[x]])
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "unknown @插件配置 field named error" "unknown @插件配置" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/config-unknown.t" -o "$TMP/x.so"
cat >"$TMP/config-helper.t" <<'EOF'
@插件配置.名称([[x]])
类 辅助
    @静态
    方法 一() : 整数
        返回 1
    结束 方法
结束 类
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "@插件配置 on helper class named error" "helper class" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/config-helper.t" -o "$TMP/x.so"
cat >"$TMP/config-member.t" <<'EOF'
类 我的菜单 : 菜单动作入口
    @插件配置.名称([[x]])
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "@插件配置 on member named error" "belongs on the entry class" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/config-member.t" -o "$TMP/x.so"
cat >"$TMP/dup-point.t" <<'EOF'
类 菜单一 : 菜单动作入口
    事件 菜单一:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
类 菜单二 : 菜单动作入口
    事件 菜单二:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "two entry classes one point named error" "one class per extension point" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/dup-point.t" -o "$TMP/x.so"
cat >"$TMP/mixed-forms.t" <<'EOF'
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
类 原生插件
    @静态
    方法 补全(参数 : 补全参数) : 补全结果
        返回 创建 补全结果
    结束 方法
结束 类
EOF
expect_fail "original + typed form mixing named error" "cannot be mixed" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/mixed-forms.t" -o "$TMP/x.so"
cat >"$TMP/lifecycle.t" <<'EOF'
@插件配置.扩展点(扩展点名称.插件应用)
类 启动窗口 : 插件入口
    事件 启动窗口:被启动()
        插件提示([[启动]])
    结束 事件
结束 类
EOF
expect_fail "插件入口 lifecycle not wired named error" "not wired" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/lifecycle.t" -o "$TMP/x.so"
cat >"$TMP/lifecycle2.t" <<'EOF'
类 启动窗口 : 项目组件
    事件 启动窗口:工程被打开(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "项目组件 lifecycle not wired named error" "not wired" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/lifecycle2.t" -o "$TMP/x.so"
cat >"$TMP/wrong-event.t" <<'EOF'
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被长按(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "wrong entry event name named error" "被点击" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/wrong-event.t" -o "$TMP/x.so"
cat >"$TMP/wrong-param.t" <<'EOF'
类 我的补全 : 补全入口
    事件 我的补全:补全事件(参数 : 补全参数, 结果 : 文本)
    结束 事件
结束 类
EOF
expect_fail "wrong entry event result type named error" "补全结果" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/wrong-param.t" -o "$TMP/x.so"
cat >"$TMP/event-return.t" <<'EOF'
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数) : 插件结果
        返回 插件结果.空()
    结束 事件
结束 类
EOF
expect_fail "entry event with return value named error" "return nothing" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/event-return.t" -o "$TMP/x.so"
cat >"$TMP/no-event.t" <<'EOF'
类 我的菜单 : 菜单动作入口
    方法 辅助() : 整数
        返回 1
    结束 方法
结束 类
EOF
expect_fail "entry class without event named error" "no entry event" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/no-event.t" -o "$TMP/x.so"
cat >"$TMP/reserved-tools.t" <<'EOF'
类 插件工具
    变量 消息 : 文本
结束 类
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "reserved 插件工具 redefinition named error" "reserved" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/reserved-tools.t" -o "$TMP/x.so"
cat >"$TMP/global-tip.t" <<'EOF'
@全局类
类 我的全局
    @静态
    方法 插件提示(消息 : 文本)
    结束 方法
结束 类
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "global 插件提示 redefinition named error" "插件提示 is the plugin global" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/global-tip.t" -o "$TMP/x.so"
cat >"$TMP/base-behaviour.t" <<'EOF'
类 菜单动作入口
    方法 做事() : 整数
        返回 1
    结束 方法
结束 类
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "base class with behaviour named error" "declaration-only" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/base-behaviour.t" -o "$TMP/x.so"

# --- build task point: 构建任务入口 + 被执行 (op build_task) -----
cat >"$TMP/buildtask.t" <<'EOF'
@插件配置.ID([[example.buildtask]])
@插件配置.扩展点(扩展点名称.构建任务)
类 生成版本号 : 构建任务入口
    事件 生成版本号:被执行(任务 : 构建任务参数) : 构建任务结果
        插件工具.报告进度([[生成版本号]], 50)
        如果 任务.锚点 == [[before_compile]] 则
            变量 结果 : 构建任务结果 = 构建任务结果.成功消息([[版本号已生成：]] + 任务.工程名称)
            结果.添加日志([[任务 ]] + 任务.任务标识 + [[/]] + 任务.标题)
            结果.添加日志([[输入 ]] + Linux长整数到文本(任务.输入数量) + [[：]] + 任务.输入列表)
            结果.添加日志([[输出 ]] + Linux长整数到文本(任务.输出数量) + [[：]] + 任务.输出列表)
            结果.添加日志([[配置 ]] + 任务.配置标识 + [[/]] + 任务.包名)
            如果 任务.是否正式版 则
                结果.添加日志([[正式版]])
            结束 如果
            结果.添加日志([[设置：]] + 任务.设置.取文本([[渠道]], [[无]]))
            返回 结果
        结束 如果
        如果 任务.锚点 == [[after_package]] 则
            变量 失败结果 : 构建任务结果 = 构建任务结果.失败([[产物校验未通过]])
            失败结果.添加诊断([[错误]], [[产物缺失]], [[build/app.apk]], 0, 0)
            返回 失败结果
        结束 如果
        返回 构建任务结果.失败([[未知锚点：]] + 任务.锚点)
    结束 事件
结束 类
EOF
"$BIN" build-t --so --soname buildtask.so --strip \
    --native-plugin example.buildtask "$TMP/buildtask.t" \
    -o "$TMP/buildtask.so" >"$TMP/buildtask-build.log" 2>&1 \
    || { cat "$TMP/buildtask-build.log" >&2; fail "build-task plugin build"; }
pass "build-task-only plugin builds (构建任务入口)"
cat >"$TMP/buildtask-host.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
typedef struct {
  int abi_version;
  int (*call)(const char*, const char*, char*, int);
} Host;
static int seen_progress = 0;
static int host_call(const char* op, const char* params, char* out, int cap) {
  if (strcmp(op, "progress.report") == 0 &&
      strstr(params, "\"percent\":50")) {
    seen_progress = 1;
    snprintf(out, cap, "{}");
    return 0;
  }
  snprintf(out, cap, "host: unknown op %s", op);
  return 7;
}
static int checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
  fprintf(stderr, "FAIL buildtask-host: %s (out=%s)\n", msg, out); \
  return 1; } printf("PASS buildtask-host: %s\n", msg); } while (0)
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
  int rc = call("build_task",
      "{\"task_id\":\"gen-version\",\"class_name\":\"example.GenVersion\","
      "\"title\":\"生成版本号\",\"anchor\":\"before_compile\","
      "\"config_id\":\"example.release\",\"config_title\":\"正式构建\","
      "\"release\":true,"
      "\"project\":{\"name\":\"演示工程\",\"type\":\"tie\",\"path\":\"/p\","
      "\"package_name\":\"com.example\"},"
      "\"inputs\":[\"version.txt\",\"src/main.t\"],"
      "\"outputs\":[\"gen/Version.t\"],"
      "\"settings\":{\"渠道\":\"官网\"}}",
      out, sizeof out);
  CHECK(rc == 0, "build_task before_compile rc=0");
  CHECK(strstr(out, "\"ok\":true") != NULL, "构建任务结果.成功 ok=true");
  CHECK(strstr(out, "版本号已生成：演示工程") != NULL,
        "成功消息 + 工程名称 in message");
  CHECK(strstr(out, "gen-version/生成版本号") != NULL,
        "任务标识/标题 in log");
  CHECK(strstr(out, "输入 2") != NULL &&
        strstr(out, "version.txt") != NULL &&
        strstr(out, "输出 1") != NULL &&
        strstr(out, "gen/Version.t") != NULL,
        "输入/输出列表+数量 in log");
  CHECK(strstr(out, "example.release/com.example") != NULL &&
        strstr(out, "正式版") != NULL && strstr(out, "设置：官网") != NULL,
        "配置标识/包名/是否正式版/设置 in log");
  CHECK(seen_progress, "插件工具.报告进度 reached host");
  rc = call("build_task",
      "{\"task_id\":\"verify\",\"anchor\":\"after_package\","
      "\"project\":{\"name\":\"演示工程\"},\"inputs\":[],\"outputs\":[],"
      "\"settings\":{}}",
      out, sizeof out);
  CHECK(rc == 0 && strstr(out, "\"ok\":false") != NULL &&
        strstr(out, "产物校验未通过") != NULL &&
        strstr(out, "\"severity\":\"错误\"") != NULL &&
        strstr(out, "build/app.apk") != NULL,
        "after_package 失败 + 诊断 serialized");
  rc = call("build_task", "{\"anchor\":\"middle\",\"settings\":{}}",
            out, sizeof out);
  CHECK(rc == 0 && strstr(out, "\"ok\":false") != NULL &&
        strstr(out, "未知锚点：middle") != NULL,
        "unknown anchor answered by author failure");
  rc = call("menu_action", "{}", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "未实现菜单动作入口") != NULL,
        "missing menu entry throws by name");
  rc = call("build_task", "{oops", out, sizeof out);
  CHECK(rc != 0 && strstr(out, "参数 JSON 无效") != NULL,
        "bad build_task params JSON fails by name");
  printf("buildtask-host checks: %d\n", checks);
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/buildtask-host" "$TMP/buildtask-host.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/buildtask-host" "$TMP/buildtask.so" \
    >"$TMP/buildtask-host.log" 2>&1 \
    || { cat "$TMP/buildtask-host.log" >&2; fail "qemu build-task host"; }
cat "$TMP/buildtask-host.log"
pass "qemu C host: build_task anchors/inputs/outputs/result"

# Null build-task result throws by name.
cat >"$TMP/buildtask-null.t" <<'EOF'
类 空任务 : 构建任务入口
    事件 空任务:被执行(任务 : 构建任务参数) : 构建任务结果
        返回 空
    结束 事件
结束 类
EOF
"$BIN" build-t --so --soname buildtask-null.so --strip \
    --native-plugin example.buildtask-null "$TMP/buildtask-null.t" \
    -o "$TMP/buildtask-null.so" >"$TMP/buildtask-null-build.log" 2>&1 \
    || { cat "$TMP/buildtask-null-build.log" >&2; fail "build-task null plugin build"; }
cat >"$TMP/buildtask-null-host.c" <<'EOF'
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char** argv) {
  void* h = dlopen(argv[1], RTLD_NOW);
  if (!h) return 1;
  int (*call)(const char*, const char*, char*, int) =
      (void*)dlsym(h, "tiehuxer_native_call_v1");
  char out[1024];
  int rc = call("build_task", "{}", out, sizeof out);
  if (rc == 0 || !strstr(out, "返回了空")) {
    fprintf(stderr, "rc=%d out=%s\n", rc, out);
    return 1;
  }
  printf("PASS buildtask-null-host: %s\n", out);
  return 0;
}
EOF
aarch64-linux-gnu-gcc -O1 -o "$TMP/buildtask-null-host" "$TMP/buildtask-null-host.c" -ldl
qemu-aarch64 -L "$SYSROOT" "$TMP/buildtask-null-host" "$TMP/buildtask-null.so" \
    || fail "qemu build-task null named-throw host"
pass "被执行 null result throws by name under qemu host"

cat >"$TMP/buildtask-mismatch.t" <<'EOF'
@插件配置.扩展点(扩展点名称.构建任务)
类 我的菜单 : 菜单动作入口
    事件 我的菜单:被点击(参数 : 菜单动作参数)
    结束 事件
结束 类
EOF
expect_fail "构建任务 annotation vs base mismatch named error" "inherit 构建任务入口" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/buildtask-mismatch.t" -o "$TMP/x.so"
cat >"$TMP/buildtask-noreturn.t" <<'EOF'
类 生成版本号 : 构建任务入口
    事件 生成版本号:被执行(任务 : 构建任务参数)
    结束 事件
结束 类
EOF
expect_fail "被执行 without result return named error" "构建任务结果" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/buildtask-noreturn.t" -o "$TMP/x.so"
cat >"$TMP/buildtask-wrongparam.t" <<'EOF'
类 生成版本号 : 构建任务入口
    事件 生成版本号:被执行(任务 : 工具链参数) : 构建任务结果
        返回 构建任务结果.成功()
    结束 事件
结束 类
EOF
expect_fail "被执行 wrong param type named error" "构建任务参数" \
    "$BIN" build-t --so --native-plugin example.x "$TMP/buildtask-wrongparam.t" -o "$TMP/x.so"

# --- old-fail leg --------------------------------------------------
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --so --soname plugin.so \
        --native-plugin example.t-native-hello \
        examples/t-native-plugin/main.t -o "$TMP/old-plugin.so" \
        >"$TMP/old.log" 2>&1; then
        fail "old aster unexpectedly built the typed native plugin"
    fi
    pass "old aster FAIL leg (no typed plugin API)"
    if "$ASTER_OLD" build-t --so --soname plugin.so \
        --native-plugin example.t-native-original \
        examples/t-native-plugin/original-form.t \
        -o "$TMP/old-original.so" >"$TMP/old-original.log" 2>&1; then
        fail "old aster unexpectedly built the original-form plugin"
    fi
    pass "old aster FAIL leg (no original-form plugin API)"
else
    echo "SKIP old-fail: ASTER_OLD not set"
fi

echo "check-t-native-plugin: $PASS PASS"
