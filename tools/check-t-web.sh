#!/bin/sh
# 网页基本库 check: build-t --web transpiles the webpage template
# shape to a single-file HTML page. The generated JS is executed
# under node with a minimal fake DOM (independent of the emitter:
# elements, listeners, textContent/value/style are plain objects),
# asserting DOM structure, 创建完毕, click handling, 内容 read/write,
# 弹出提示 -> alert and 控制台.输出行 -> console.log. Unsupported
# shapes must fail closed with a named error. Old binary
# (ASTER_OLD) must reject --web (usage error).
# Usage: sh tools/check-t-web.sh [aster-binary]
set -eu
BIN="${1:-build-web/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-t-web.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"

# 基本库三文件须被 .t 前端 parse
"$BIN" diagnose-t stdlib-t-webpage/基本类型.t \
    stdlib-t-webpage/基本组件.t stdlib-t-webpage/工具.t >/dev/null
echo "PASS stdlib-t-webpage parses"

# 模板原文（examples/t-webpage/main.t）编出 HTML 含两按钮
"$BIN" build-t --web examples/t-webpage/main.t -o "$TMP/index.html" \
    >"$TMP/build.log" 2>&1
grep -q '内容 = "测试"' "$TMP/index.html"
grep -q '内容 = "测试2"' "$TMP/index.html"
grep -q 'createElement("button")' "$TMP/index.html"
grep -q 'flexDirection' "$TMP/index.html"
echo "PASS template -> HTML with 测试/测试2 buttons"

# 工程绳包副本形态（TieHuxer 构建优先 绳包/网页基本库/源代码）：
# 显式传库文件时不得再向上查找 stdlib-t-webpage（真机首轮后
# 三轮构建空产物根因），在无 stdlib-t-webpage 祖先的目录里编。
mkdir -p "$TMP/proj/绳包/网页基本库/源代码" "$TMP/proj/源代码"
cp stdlib-t-webpage/基本类型.t stdlib-t-webpage/基本组件.t \
   stdlib-t-webpage/工具.t "$TMP/proj/绳包/网页基本库/源代码/"
cp examples/t-webpage/main.t "$TMP/proj/源代码/初始代码.t"
(cd "$TMP/proj" && "$ROOT/$BIN" build-t --web \
    "绳包/网页基本库/源代码/基本类型.t" \
    "绳包/网页基本库/源代码/基本组件.t" \
    "绳包/网页基本库/源代码/工具.t" \
    "源代码/初始代码.t" -o index.html >build.log 2>&1)
grep -q '内容 = "测试2"' "$TMP/proj/index.html"
echo "PASS project 绳包 copy explicit library"

# 事件/内容赋值/方法/循环/如果 用例
cat >"$TMP/app.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,内容="点我"]])
    变量 按钮1 : 按钮
    @布局配置([[父布局=根,内容="初始"]])
    变量 文本框1 : 文本框
    @布局配置([[父布局=根,内容="标题"]])
    变量 标题1 : 一级标题
    变量 计数 : 整数 = 0

    事件 启动页:创建完毕()
        控制台.输出行([[就绪]])
        标题1.内容 = [[合计]] + 累加(4)
    结束 事件

    事件 按钮1:被单击()
        计数 = 计数 + 1
        按钮1.内容 = [[已点]] + 计数
        文本框1.内容 = 按钮1.内容
        如果 计数 >= 2 则
            弹出提示([[够了]])
        结束 如果
    结束 事件

    方法 累加(上限 : 整数) : 整数
        变量 和 : 整数 = 0
        循环(i, 0, 上限)
            和 = 和 + i
        结束 循环
        返回 和
    结束 方法
结束 类
EOF
"$BIN" build-t --web "$TMP/app.t" -o "$TMP/app.html" >"$TMP/build2.log" 2>&1

# node 假 DOM 跑 JS 逻辑（无 node 时 python 解析 + 断言兜底）
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El {
  constructor(tag) {
    this.tagName = tag.toUpperCase();
    this.children = [];
    this.style = {};
    this.listeners = {};
    this.textContent = "";
    this.value = "";
    this.id = "";
  }
  appendChild(c) { this.children.push(c); return c; }
  addEventListener(name, fn) { (this.listeners[name] ||= []).push(fn); }
  click() { for (const fn of this.listeners.click || []) fn({}); }
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
const alerts = [], logs = [];
global.alert = (m) => alerts.push(String(m));
const origLog = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
console.log = origLog;
function assert(cond, msg) { if (!cond) { console.error("FAIL " + msg); process.exit(1); } }
assert(body.children.length === 1, "one root in body");
const root = body.children[0];
assert(root.tagName === "DIV" && root.style.display === "flex", "flex root");
assert(root.style.flexDirection === "column", "纵向 -> column");
assert(root.children.length === 3, "three children");
const [btn, input, h1] = root.children;
assert(btn.tagName === "BUTTON" && btn.textContent === "点我", "button 内容");
assert(input.tagName === "INPUT" && input.type === "text" && input.value === "初始", "input 内容");
assert(h1.tagName === "H1" && h1.textContent === "合计6", "创建完毕 + 累加(4)=6, got " + h1.textContent);
assert(logs.join() === "就绪", "控制台.输出行 -> console.log");
btn.click();
assert(btn.textContent === "已点1" && input.value === "已点1", "click 1 内容读写");
assert(alerts.length === 0, "no alert yet");
btn.click();
assert(btn.textContent === "已点2" && alerts.join() === "够了", "click 2 弹出提示 -> alert");
console.log("PASS node fake-DOM JS logic");
EOF
    node "$TMP/run.js" "$TMP/app.html"
    # 模板页也跑一遍：横向 + 两按钮顺序
    cat >"$TMP/run-template.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = ""; this.value = ""; }
  appendChild(c) { this.children.push(c); return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
eval(js);
const root = body.children[0];
if (!(root.style.flexDirection === "row")) { console.error("FAIL 横向 -> row"); process.exit(1); }
const texts = root.children.map((c) => c.tagName + ":" + c.textContent).join(",");
if (texts !== "BUTTON:测试,BUTTON:测试2") { console.error("FAIL template buttons: " + texts); process.exit(1); }
console.log("PASS node template DOM");
EOF
    node "$TMP/run-template.js" "$TMP/index.html"
else
    python3 - "$TMP/app.html" <<'EOF'
import re, sys
html = open(sys.argv[1], encoding="utf-8").read()
for needle in ['addEventListener("click"', "alert(", "console.log(",
               "累加", "for (let i = 0; i <"]:
    assert needle in html, needle
print("PASS python HTML assertions (no node)")
EOF
fi

# 负例：不支持形态具名报错，不静默吞
expect_fail() {
    name="$1"; needle="$2"; file="$3"
    if "$BIN" build-t --web "$file" -o "$TMP/neg.html" >"$TMP/neg.log" 2>&1; then
        echo "FAIL $name: build unexpectedly succeeded"; exit 1
    fi
    grep -q "$needle" "$TMP/neg.log" || {
        echo "FAIL $name: error does not name '$needle':"; cat "$TMP/neg.log"; exit 1; }
    echo "PASS negative: $name"
}
cat >"$TMP/neg-code.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        code alert(1);
    结束 事件
结束 类
EOF
expect_fail "@code" "code is not supported" "$TMP/neg-code.t"
cat >"$TMP/neg-prop.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,不存在属性="x"]])
    变量 按钮1 : 按钮
结束 类
EOF
expect_fail "unknown layout property" "不存在属性" "$TMP/neg-prop.t"
cat >"$TMP/neg-entry.t" <<'EOF'
类 启动类
    方法 启动方法()
    结束 方法
结束 类
EOF
expect_fail "no entry class" "no entry class" "$TMP/neg-entry.t"
cat >"$TMP/neg-name.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        控制台.输出行(没这个变量)
    结束 事件
结束 类
EOF
expect_fail "unknown name" "没这个变量" "$TMP/neg-name.t"
cat >"$TMP/neg-event.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 按钮1:被拖动()
    结束 事件
结束 类
EOF
expect_fail "unknown event" "被拖动" "$TMP/neg-event.t"

# 旧二进制须拒绝 --web（旧败新过）
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --web examples/t-webpage/main.t \
            -o "$TMP/old.html" >"$TMP/old.log" 2>&1; then
        echo "FAIL old binary accepted --web"; exit 1
    fi
    echo "PASS old binary rejects --web"
fi

echo "PASS check-t-web"
