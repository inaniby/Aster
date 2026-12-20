#!/bin/sh
# 网页基本库 check: build-t --web transpiles the webpage template
# shape to a single-file HTML page. The generated JS is executed
# under node with a minimal fake DOM (independent of the emitter:
# elements, listeners, textContent/value/style are plain objects),
# asserting DOM structure, 创建完毕, click handling, 内容 read/write,
# 弹出提示 -> alert and 控制台.输出行 -> console.log, plus
# multi-page hash routing, code-embedded JS, @自定义组件,
# user-class events/closures/exceptions and the gen2 sample
# superset （线性布局/可视化组件/自定义组件继承/异步调度器）,
# canvas/media/embed, table/list/dialog/details and form
# completion （富文本框/文件读取/下拉选项/表单控件）.
# Unsupported shapes must fail closed with a named error. Old
# binary (ASTER_OLD, previous release bb12e9d) must fail the
# canvas/media, table/list/dialog and form probes while
# producing byte-identical single-page template HTML;
# ASTER_OLD_WEB (dc47c7c) rejects multi-page/gen2/app4.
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


# P0/P1 完善：密码输入框正名、基本类型成员、样式=class、
# 名称/提示文本/禁用/可见、添加组件、双击、提交阻止默认、
# 异步延时、本地存储
cat >"$TMP/app2.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,名称="user",提示文本="用户名"]])
    变量 用户名框 : 文本框
    @布局配置([[父布局=根,名称="pwd"]])
    变量 密码框1 : 密码输入框
    @布局配置([[父布局=根,内容="提交"]])
    变量 提交钮 : 提交按钮
    @布局配置([[父布局=根,提交地址="/go",提交方式="POST"]])
    变量 表单1 : 表单布局
    变量 计数 : 整数 = 0

    事件 启动页:创建完毕()
        用户名框.样式 = [[field]]
        用户名框.内联样式 = [[color:red]]
        变量 动态钮 : 按钮 = 创建 按钮()
        动态钮.内容 = [[动态]]
        根.添加组件(动态钮)
        本地存储.保存([[k]], [[v1]])
        控制台.输出行([[长度]] + [[你好世界]].取文本长度())
        控制台.输出行(([[你好世界]] ? [[世界]]).到文本())
        控制台.输出行(本地存储.读取([[k]]))
        控制台.输出行(根.布局方向 + 表单1.提交方式)
        延时计数()
    结束 事件

    @异步方法
    方法 延时计数()
        等待 网页工具.延时(1)
        计数 = 计数 + 1
        控制台.输出行([[异步]] + 计数)
    结束 方法

    事件 用户名框:双击()
        用户名框.禁用 = 真
        密码框1.可见 = 假
    结束 事件

    事件 表单1:提交()
        控制台.输出行([[已提交]])
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app2.t" -o "$TMP/app2.html" >"$TMP/build3.log" 2>&1
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run2.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = "";
    this.value = ""; this.id = ""; this.className = ""; this.name = "";
    this.placeholder = ""; this.disabled = false; this.parentNode = null; }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c); }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const store = {};
global.localStorage = { setItem: (k, v) => store[k] = v,
  getItem: (k) => store[k] ?? null, removeItem: (k) => delete store[k],
  clear: () => {} };
const logs = []; const origLog = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m); process.exit(1); } }
const root = body.children[0];
const [user, pwd, submit, form] = root.children;
assert(user.name === "user" && user.placeholder === "用户名", "名称/提示文本");
assert(pwd.type === "password" && pwd.name === "pwd", "密码输入框正名");
assert(user.className === "field", "样式 -> class, got " + user.className);
assert(user.style.cssText === "color:red", "内联样式 -> cssText");
assert(root.children.length === 5 &&
  root.children[4].textContent === "动态", "添加组件动态挂载");
assert(logs.includes("长度4"), "取文本长度: " + logs.join(","));
assert(logs.includes("true"), "? 包含 + 到文本: " + logs.join(","));
assert(logs.includes("v1"), "本地存储读写");
assert(logs.includes("纵向POST"), "布局方向/提交方式读回原值: " + logs.join(","));
user.fire("dblclick");
assert(user.disabled === true, "双击 -> 禁用");
assert(pwd.style.display === "none", "可见=假 -> display none");
let prevented = false;
form.fire("submit", { preventDefault: () => prevented = true });
assert(prevented && logs.includes("已提交"), "提交阻止默认跳转");
setTimeout(() => {
  console.log = origLog;
  if (!logs.includes("异步1")) { console.error("FAIL 异步延时: " + logs.join(",")); process.exit(1); }
  console.log("PASS node P0/P1 web stdlib");
}, 50);
EOF
    node "$TMP/run2.js" "$TMP/app2.html"
fi


# 继承成员裸名/类顺序/集合/JSON/静态字段
cat >"$TMP/app3.t" <<'EOF'
类 子页 : 基页
    事件 子页:创建完毕()
        控制台.输出行(问候() + 基数)
        变量 列表 : 集合<文本> = 创建 集合()
        列表.添加成员([[甲]])
        列表.添加成员([[乙]])
        控制台.输出行(列表.取成员(1) + 列表.长度)
        变量 表 : 哈希表<文本, 整数> = 创建 哈希表()
        表.置入([[a]], 3)
        循环(表 -> 键, 值)
            控制台.输出行(键 + 值)
        结束 循环
        控制台.输出行(JSON.转文本(列表))
        本对象.弹出提示([[hi]])
    结束 事件
结束 类

类 基页 : 网页
    变量 基数 : 整数 = 7
    @静态
    变量 计数 : 整数 = 5
    方法 问候() : 文本
        返回 [[你好]] + 计数
    结束 方法
结束 类
EOF
"$BIN" build-t --web "$TMP/app3.t" -o "$TMP/app3.html" >"$TMP/build4.log" 2>&1 || {
    echo "FAIL inheritance build"; cat "$TMP/build4.log"; exit 1; }
grep -q 'class 基页' "$TMP/app3.html"
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run3.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El { constructor(t){this.tagName=t.toUpperCase();this.children=[];
  this.style={};this.listeners={};this.textContent="";this.value="";}
  appendChild(c){this.children.push(c);return c;}
  addEventListener(n,f){(this.listeners[n]||=[]).push(f);} }
global.document = { body: new El("body"), title: "",
  createElement: (t) => new El(t) };
const alerts = []; global.alert = (m) => alerts.push(String(m));
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js); console.log = o;
const want = ["你好57", "乙2", "a3", '["甲","乙"]'];
for (const w of want)
  if (!logs.includes(w)) { console.error("FAIL want " + w + " got " + logs.join(",")); process.exit(1); }
if (alerts.join() !== "hi") { console.error("FAIL 本对象.弹出提示"); process.exit(1); }
console.log("PASS node inheritance/集合/JSON");
EOF
    node "$TMP/run3.js" "$TMP/app3.html"
fi

# 多网页/哈希路由 + 自定义组件 + code 嵌入 JS（examples 原文）
"$BIN" build-t --web examples/t-webpage/multi.t -o "$TMP/multi.html" \
    >"$TMP/build5.log" 2>&1 || {
    echo "FAIL multi-page build"; cat "$TMP/build5.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-multi.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = "";
    this.value = ""; this.id = ""; this.className = ""; this.parentNode = null; }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c); }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  click() { this.fire("click"); }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const hashListeners = [];
global.window = { addEventListener: (n, f) => {
  if (n === "hashchange") hashListeners.push(f); } };
const historyStack = [""];
global.location = { hash: "" };
global.history = { back() {
  historyStack.pop();
  global.location.hash = historyStack[historyStack.length - 1] || "";
  for (const f of hashListeners) f();
} };
function setHash(h) { global.location.hash = h; historyStack.push(h);
  for (const f of hashListeners) f(); }
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m); process.exit(1); } }
assert(body.children.length === 1, "one page container initially");
const homeBox = body.children[0];
assert(homeBox.style.display === "", "home visible");
const homeRoot = homeBox.children[0];
const [h1, counter, goBtn, status] = homeRoot.children;
assert(h1.textContent === "首页", "home title");
assert(status.textContent === "就绪42",
  "创建完毕 + @嵌入式代码 加倍(21)=42, got " + status.textContent);
const counterBtn = counter.children[0];
assert(counterBtn.tagName === "BUTTON" &&
  counterBtn.textContent === "计数", "custom component internal button");
counterBtn.click();
assert(counterBtn.textContent === "点了1",
  "custom prop 标题文本 + count, got " + counterBtn.textContent);
assert(status.textContent === "次数1",
  "custom event 次数改变 -> page, got " + status.textContent);
counterBtn.click();
assert(status.textContent === "次数2", "custom event again");
goBtn.click();
assert(global.location.hash === "#/%E8%AF%A6%E6%83%85?id=7",
  "hash route encoded, got " + global.location.hash);
setHash(global.location.hash);
assert(body.children.length === 2, "detail container created lazily");
assert(homeBox.style.display === "none", "home hidden after navigate");
const detailBox = body.children[1];
assert(detailBox.style.display === "", "detail visible");
const paramLine = detailBox.children[0].children[1];
assert(paramLine.textContent === "id=7 当前详情",
  "页面显示 + 取参数/取当前页面, got " + paramLine.textContent);
detailBox.children[0].children[2].click();
assert(homeBox.style.display === "", "home visible after 返回");
assert(detailBox.style.display === "none", "detail hidden after 返回");
assert(status.textContent === "次数2", "home state preserved");
console.log("PASS node multi-page route/custom/code");
EOF
    node "$TMP/run-multi.js" "$TMP/multi.html"
fi

# code 嵌入 JS 全形态：code 语句读写局部、@code 块 #字段、
# 单行 = code 返回、code 表达式取值、this.字段
cat >"$TMP/app4.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 根 : 弹性布局
    变量 计数 : 整数 = 10

    事件 启动页:创建完毕()
        变量 值 : 整数 = 1
        code 值 = 值 + 41;
        @code
        let 倍 = #值 * 2;
        #计数 = 倍 + 1;
        console.log("code" + #计数);
        @end
        控制台.输出行([[单行]] + 加一(值))
        变量 最大 : 整数 = code Math.max(#值, 100);
        控制台.输出行([[最大]] + 最大)
        code if (true) { this.计数 = this.计数 + 1; }
        控制台.输出行([[计数]] + 计数)
    结束 事件

    方法 加一(入 : 整数) : 整数 = code #入 + 1
结束 类
EOF
"$BIN" build-t --web "$TMP/app4.t" -o "$TMP/app4.html" >"$TMP/build6.log" 2>&1

# 自定义组件全形态：根标签注解、继承内置组件、继承自定义
# 组件、创建+添加组件、自有属性/方法、DOM 事件、创建完毕
cat >"$TMP/app5.t" <<'EOF'
@自定义组件([[section]])
类 卡片 : 组件
    @布局配置([[内容="卡片标题"]])
    变量 标题行 : 二级标题
    变量 备注 : 文本 = [[]]

    事件 卡片:创建完毕()
        标题行.内容 = [[就绪卡片]]
    结束 事件

    方法 设备注(值 : 文本)
        备注 = 值
        标题行.内容 = 值
    结束 方法
结束 类

@自定义组件
类 我的按钮 : 按钮
    变量 点击数 : 整数 = 0
结束 类

类 大卡片 : 卡片
    变量 额外 : 整数 = 3
结束 类

类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,备注="初始备注"]])
    变量 卡片1 : 卡片
    @布局配置([[父布局=根,内容="按我"]])
    变量 钮1 : 我的按钮

    事件 启动页:创建完毕()
        变量 动态卡 : 大卡片 = 创建 大卡片()
        动态卡.设备注([[动态]])
        根.添加组件(动态卡)
        卡片1.设备注([[已设]])
        控制台.输出行(卡片1.备注 + 动态卡.额外)
    结束 事件

    事件 钮1:被单击()
        钮1.点击数 = 钮1.点击数 + 1
        钮1.内容 = [[按了]] + 钮1.点击数
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app5.t" -o "$TMP/app5.html" >"$TMP/build7.log" 2>&1
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run45.js" <<'EOF'
const fs = require("fs");
function run(file) {
  const html = fs.readFileSync(file, "utf8");
  const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
  class El { constructor(t){this.tagName=t.toUpperCase();this.children=[];
    this.style={};this.listeners={};this.textContent="";this.value="";
    this.className="";this.parentNode=null;}
    appendChild(c){c.parentNode=this;this.children.push(c);return c;}
    removeChild(c){this.children=this.children.filter(x=>x!==c);}
    addEventListener(n,f){(this.listeners[n]||=[]).push(f);}
    fire(n,e){for(const fn of this.listeners[n]||[])fn(e||{});}
    click(){this.fire("click");} focus(){} blur(){} }
  const body = new El("body");
  global.document = { body, title: "", createElement: (t) => new El(t) };
  global.alert = () => {};
  const logs = []; const o = console.log;
  console.log = (m) => logs.push(String(m));
  eval(js); console.log = o;
  return { body, logs };
}
function assert(c,m){ if(!c){console.error("FAIL "+m);process.exit(1);} }
let r = run(process.argv[2]);
assert(r.logs.join(",") === "code85,单行43,最大100,计数86",
  "code forms logs: " + r.logs.join(","));
r = run(process.argv[3]);
const root = r.body.children[0];
const [card, btn, dyn] = root.children;
assert(card.tagName === "SECTION", "custom tag section, got " + card.tagName);
assert(card.children[0].textContent === "已设",
  "custom method 设备注, got " + card.children[0].textContent);
assert(btn.tagName === "BUTTON" && btn.textContent === "按我",
  "custom : 按钮 root");
assert(dyn.tagName === "SECTION" &&
  dyn.children[0].textContent === "动态",
  "subclass of custom + 创建/添加组件");
assert(r.logs.join(",") === "已设3", "custom field read: " + r.logs.join(","));
btn.click();
assert(btn.textContent === "按了1",
  "DOM event on custom field + own field, got " + btn.textContent);
console.log("PASS node code forms + custom component forms");
EOF
    node "$TMP/run45.js" "$TMP/app4.html" "$TMP/app5.html"
fi

# 第二代样本超集：线性布局/可视化组件/自定义组件/组件容器/
# CSS样式/进度条/滑杆/异步调度器/集合遍历器/基本工具
cat >"$TMP/app-gen2.t" <<'EOF'
类 卡片 : 自定义组件
    @布局配置([[根布局=真,纵向布局=真,间距=4]])
    变量 根 : 线性布局
    @布局配置([[父布局=根,内容="卡片就绪"]])
    变量 标签1 : 标签
    @布局配置([[父布局=根,内容="卡片按钮"]])
    变量 按钮1 : 按钮
    变量 次数 : 整数 = 0

    事件 卡片:创建完毕()
        控制台.输出行([[卡片创建完毕]])
    结束 事件

    事件 按钮1:被单击()
        次数 = 次数 + 1
        标签1.内容 = [[已点]] + 次数
    结束 事件
结束 类

类 徽章 : 可视化组件
    方法 创建完毕()
        内容 = [[徽章]]
        边距 = 6
        CSS样式 = [[badge]]
        控制台.输出行([[徽章创建完毕]])
    结束 方法
结束 类

类 启动页 : 网页
    @布局配置([[根布局=真,纵向布局=真,间距=8,对齐方式="居中"]])
    变量 根 : 线性布局
    @布局配置([[父布局=根]])
    变量 卡片1 : 卡片
    @布局配置([[父布局=根,权重=1]])
    变量 徽章1 : 徽章
    @布局配置([[父布局=根,数值=30,最大值=100]])
    变量 进度1 : 进度条
    @布局配置([[父布局=根,数值=5,最小值=0,最大值=10,步长=1]])
    变量 滑杆1 : 滑杆
    @布局配置([[父布局=根,图片地址="a.png"]])
    变量 图片1 : 图片
    @布局配置([[父布局=根,内容="链接文字",链接地址="https://example.com"]])
    变量 链接1 : 链接
    @布局配置([[父布局=根,选中=真]])
    变量 复选1 : 复选框
    @布局配置([[父布局=根]])
    变量 容器1 : 组件容器
    变量 调度器 : 异步调度器
    变量 定时次数 : 整数 = 0

    事件 启动页:创建完毕()
        控制台.输出行([[页面创建完毕]])
        根.CSS样式 = [[panel main]]
        根.添加CSS样式([[extra]])
        根.移除CSS样式([[main]])
        变量 动态标签 : 标签 = 创建 标签()
        动态标签.内容 = [[容器内容]]
        容器1.设置根布局(动态标签)
        控制台.输出行(容器1.取根布局().内容)
        变量 列表 : 集合<整数> = 创建 集合()
        列表.添加成员(1)
        列表.添加成员(2)
        列表.插入成员(1, 10)
        列表.移除成员(0)
        控制台.输出行([[包含]] + 列表.是否包含成员(10).到文本() + 基本工具.取数组长度(列表))
        变量 遍历 : 集合遍历器<整数> = 列表.取遍历器()
        变量 和 : 整数 = 0
        循环(遍历.还有下一个())
            和 = 和 + 遍历.下一个()
        结束 循环
        控制台.输出行([[遍历和]] + 和)
        变量 表 : 哈希表<文本, 整数> = 创建 哈希表()
        表.置入([[甲]], 3)
        变量 条目遍历 : 遍历器<键值表条目<文本, 整数>> = 表.取遍历器()
        变量 条目 : 键值表条目<文本, 整数> = 条目遍历.下一个()
        控制台.输出行(条目.键 + 条目.值)
        基本工具.调试输出([[调试输出]])
        调度器.立即提交(立即任务)
        调度器.延时提交(延时任务, 1)
        变量 取消编号 : 整数 = 调度器.延时提交(取消任务, 1)
        调度器.取消(取消编号)
        调度器.定时提交(定时任务, 10)
        异步调度器.提交到主线程运行(全局任务)
        变量 样式值 : CSS样式 = [[themed]]
        变量 图源 : 图片资源 = [[b.png]]
        控制台.输出行(样式值 + 图源)
    结束 事件

    方法 立即任务()
        控制台.输出行([[立即]])
    结束 方法

    方法 延时任务()
        控制台.输出行([[延时]])
    结束 方法

    方法 取消任务()
        控制台.输出行([[不应出现]])
    结束 方法

    方法 定时任务()
        定时次数 = 定时次数 + 1
        如果 定时次数 >= 2 则
            调度器.取消全部()
            控制台.输出行([[定时]] + 定时次数)
        结束 如果
    结束 方法

    方法 全局任务()
        控制台.输出行([[全局]])
    结束 方法
结束 类
EOF
"$BIN" build-t --web "$TMP/app-gen2.t" -o "$TMP/app-gen2.html" >"$TMP/build-gen2.log" 2>&1 || {
    echo "FAIL gen2 build"; cat "$TMP/build-gen2.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-gen2.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = "";
    this.value = ""; this.id = ""; this.className = ""; this.name = "";
    this.placeholder = ""; this.disabled = false; this.parentNode = null;
    this.checked = false; this.min = ""; this.max = ""; this.step = "";
    const self = this;
    this.classList = {
      _set: new Set(),
      add(...ns) { for (const n of ns) this._set.add(n); self.className = [...this._set].join(" "); },
      remove(...ns) { for (const n of ns) this._set.delete(n); self.className = [...this._set].join(" "); },
      contains(n) { return this._set.has(n); },
    }; }
  get firstChild() { return this.children[0] || null; }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c); c.parentNode = null; return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  click() { this.fire("click"); }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const origLog = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
const root = body.children[0];
assert(root.style.display === "flex" && root.style.flexDirection === "column", "线性布局纵向");
assert(root.style.gap === "8px", "间距 gap, got " + root.style.gap);
assert(root.style.justifyContent === "center" && root.style.alignItems === "center", "对齐方式居中");
assert(root.classList.contains("panel") && root.classList.contains("extra") &&
  !root.classList.contains("main"), "CSS样式增删: " + root.className);
assert(logs.indexOf("卡片创建完毕") >= 0 &&
  logs.indexOf("卡片创建完毕") < logs.indexOf("页面创建完毕"), "自定义组件挂载先于页面创建完毕");
assert(logs.indexOf("徽章创建完毕") < logs.indexOf("页面创建完毕"), "可视化组件挂载创建完毕");
const cardRoot = root.children[0];
assert(cardRoot.style.flexDirection === "column" && cardRoot.style.gap === "4px", "卡片根线性布局");
const [cardLabel, cardBtn] = cardRoot.children;
assert(cardLabel.textContent === "卡片就绪", "卡片标签");
cardBtn.click();
assert(cardLabel.textContent === "已点1", "自定义组件内事件块: " + cardLabel.textContent);
const badge = root.children[1];
assert(badge.textContent === "徽章" && badge.style.padding === "6px", "徽章内容/边距");
assert(badge.classList.contains("badge"), "徽章CSS样式");
assert(badge.style.flexGrow === "1", "权重 flexGrow");
const progress = root.children[2];
assert(progress.tagName === "PROGRESS" && Number(progress.value) === 30 &&
  Number(progress.max) === 100, "进度条数值/最大值");
const slider = root.children[3];
assert(slider.tagName === "INPUT" && slider.type === "range" &&
  Number(slider.value) === 5 && Number(slider.max) === 10 &&
  Number(slider.step) === 1, "滑杆数值/最大值/步长");
assert(root.children[4].tagName === "IMG" && root.children[4].src === "a.png", "图片别名");
assert(root.children[5].tagName === "A" && root.children[5].href === "https://example.com" &&
  root.children[5].textContent === "链接文字", "链接别名");
assert(root.children[6].checked === true, "复选框选中");
const container = root.children[7];
assert(container.children.length === 1 &&
  container.children[0].textContent === "容器内容", "组件容器设置根布局");
for (const w of ["容器内容", "包含true2", "遍历和12", "甲3", "调试输出", "themedb.png"])
  assert(logs.includes(w), "want log " + w);
setTimeout(() => {
  console.log = origLog;
  for (const w of ["立即", "延时", "全局", "定时2"])
    if (!logs.includes(w)) { console.error("FAIL scheduler want " + w + " got " + logs.join(",")); process.exit(1); }
  if (logs.includes("不应出现")) { console.error("FAIL 取消任务仍执行"); process.exit(1); }
  if (!(logs.indexOf("立即") < logs.indexOf("延时"))) { console.error("FAIL 立即提交应先于延时"); process.exit(1); }
  console.log("PASS node gen2 superset （线性布局/自定义组件/调度器/遍历器）");
}, 90);
EOF
    node "$TMP/run-gen2.js" "$TMP/app-gen2.html"
fi


# 第二代形态二：HTML网页别名入口/线性布局子类/手工设置根布局
cat >"$TMP/app-gen2b.t" <<'EOF'
类 横排 : 线性布局
    @布局配置([[根布局=真,间距=2]])
    变量 根 : 线性布局
    @布局配置([[父布局=根,内容="左",权重=1]])
    变量 左钮 : 按钮
    @布局配置([[父布局=根,内容="右",权重=2]])
    变量 右钮 : 按钮
    方法 创建完毕()
        纵向布局 = 假
        换行 = 真
        控制台.输出行([[横排]] + 纵向布局.到文本() + 换行.到文本())
    结束 方法
结束 类

类 手工卡片 : 自定义组件
    方法 创建完毕()
        变量 布局1 : 线性布局 = 创建 线性布局()
        布局1.纵向布局 = 真
        变量 标签1 : 标签 = 创建 标签()
        标签1.内容 = [[手工根]]
        布局1.添加组件(标签1)
        设置根布局(布局1)
        控制台.输出行([[手工卡片]] + 取根布局().纵向布局.到文本())
    结束 方法
结束 类

类 启动页 : HTML网页
    @布局配置([[根布局=真,纵向布局=真]])
    变量 根 : 线性布局
    @布局配置([[父布局=根]])
    变量 横排1 : 横排
    变量 调度器 : 异步调度器 = 异步调度器.创建单线程调度器()

    事件 启动页:创建完毕()
        变量 卡片1 : 手工卡片 = 创建 手工卡片()
        卡片1.添加到(根)
        变量 任务1 : 对象 = 延时任务
        调度器.延时提交(任务1, 1)
        调度器.取消(任务1)
        控制台.输出行([[页面]] + 根.纵向布局.到文本())
    结束 事件

    方法 延时任务()
        控制台.输出行([[不应出现]])
    结束 方法
结束 类
EOF
"$BIN" build-t --web "$TMP/app-gen2b.t" -o "$TMP/app-gen2b.html" >"$TMP/build-gen2b.log" 2>&1 || {
    echo "FAIL gen2b build"; cat "$TMP/build-gen2b.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-gen2b.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El { constructor(t) { this.tagName = t.toUpperCase(); this.children = [];
  this.style = {}; this.listeners = {}; this.textContent = ""; this.value = "";
  this.className = ""; const s = this;
  this.classList = { _s: new Set(),
    add(...n) { n.forEach(x => this._s.add(x)); s.className = [...this._s].join(" "); },
    remove(...n) { n.forEach(x => this._s.delete(x)); s.className = [...this._s].join(" "); },
    contains(n) { return this._s.has(n); } }; }
  get firstChild() { return this.children[0] || null; }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c); return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  focus() {} blur() {} }
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
const root = body.children[0];
assert(root.style.flexDirection === "column", "HTML网页入口+纵向");
const row = root.children[0];
assert(row.style.display === "flex" && row.style.flexWrap === "wrap", "横排子类换行");
assert(row.children.length === 1 && row.children[0].style.gap === "2px", "横排根布局挂自身");
assert(row.children[0].children.map(c => c.textContent).join() === "左,右", "横排子按钮");
assert(row.children[0].children[1].style.flexGrow === "2", "右钮权重");
assert(root.children[1].children[0].textContent === "手工根", "手工卡片设置根布局+添加到");
for (const w of ["横排falsetrue", "手工卡片true", "页面true"])
  assert(logs.includes(w), "log " + w);
setTimeout(() => { console.log = o;
  if (logs.includes("不应出现")) { console.error("FAIL 按任务引用取消"); process.exit(1); }
  console.log("PASS node gen2b （HTML网页/线性子类/手工根布局）");
}, 50);
EOF
    node "$TMP/run-gen2b.js" "$TMP/app-gen2b.html"
fi


# 画布与媒体组件：画布（canvas 2d 绘制）/音频框/视频框
# （src/控件/播放暂停/当前时间/总时长/开始播放/播放结束）/
# 嵌入框（iframe src/允许全屏），含动态创建形态
cat >"$TMP/app-media.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,画布宽度=200,画布高度=120,填充颜色="red"]])
    变量 画布1 : 画布
    @布局配置([[父布局=根,媒体地址="a.mp3",显示控件=真,循环播放=真]])
    变量 音频1 : 音频框
    @布局配置([[父布局=根,显示控件=真,自动播放=真]])
    变量 视频1 : 视频框
    @布局配置([[父布局=根,嵌入地址="https://example.com/embed",允许全屏=真]])
    变量 嵌入1 : 嵌入框

    事件 音频1:开始播放()
        控制台.输出行([[音频开始播放]])
    结束 事件

    事件 视频1:播放结束()
        控制台.输出行([[视频播放结束]])
    结束 事件

    事件 启动页:创建完毕()
        画布1.填充矩形(10, 10, 50, 30)
        画布1.描边颜色 = [[blue]]
        画布1.线宽 = 2.5
        画布1.描边矩形(5, 5, 60, 40)
        画布1.绘制线条(0, 0, 200, 120)
        画布1.填充圆形(100, 60, 20)
        画布1.字体 = [[16px sans-serif]]
        画布1.绘制文本([[你好]], 10, 20)
        画布1.设置字体([[20px serif]])
        控制台.输出行([[画布]] + 画布1.画布宽度 + [[x]] + 画布1.画布高度 + [[ ]] + 画布1.填充颜色 + [[ ]] + 画布1.字体)
        画布1.清除画布()
        音频1.静音 = 真
        音频1.播放()
        控制台.输出行([[播放中]] + 音频1.是否播放中.到文本())
        音频1.当前时间 = 3.5
        控制台.输出行([[时间]] + 音频1.当前时间 + [[/]] + 音频1.总时长)
        音频1.暂停()
        控制台.输出行([[暂停后]] + 音频1.是否播放中.到文本() + 音频1.媒体地址)
        视频1.内容 = [[v.mp4]]
        控制台.输出行([[视频]] + 视频1.媒体地址 + [[ ]] + 视频1.总时长)
        控制台.输出行([[嵌入]] + 嵌入1.嵌入地址 + [[ ]] + 嵌入1.允许全屏.到文本())
        变量 动态画布 : 画布 = 创建 画布()
        动态画布.画布宽度 = 64
        动态画布.画布高度 = 48
        动态画布.填充圆形(32, 24, 10)
        根.添加组件(动态画布)
        变量 动态音频 : 音频框 = 创建 音频框()
        动态音频.媒体地址 = [[b.mp3]]
        动态音频.显示控件 = 真
        根.添加组件(动态音频)
        动态音频.播放()
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app-media.t" -o "$TMP/app-media.html" >"$TMP/build-media.log" 2>&1 || {
    echo "FAIL canvas/media build"; cat "$TMP/build-media.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-media.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class Ctx {
  constructor() { this.calls = []; this.fillStyle = "#000";
    this.strokeStyle = "#000"; this.lineWidth = 1;
    this.font = "10px sans-serif"; }
  fillRect(...a) { this.calls.push(["fillRect", ...a]); }
  strokeRect(...a) { this.calls.push(["strokeRect", ...a]); }
  clearRect(...a) { this.calls.push(["clearRect", ...a]); }
  beginPath() { this.calls.push(["beginPath"]); }
  moveTo(...a) { this.calls.push(["moveTo", ...a]); }
  lineTo(...a) { this.calls.push(["lineTo", ...a]); }
  stroke() { this.calls.push(["stroke"]); }
  arc(...a) { this.calls.push(["arc", ...a]); }
  fill() { this.calls.push(["fill"]); }
  fillText(...a) { this.calls.push(["fillText", ...a]); }
}
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = "";
    this.value = ""; this.id = ""; this.className = ""; this.parentNode = null;
    this.src = ""; this.controls = false; this.loop = false;
    this.autoplay = false; this.muted = false;
    this.allowFullscreen = false; this.currentTime = 0;
    this.paused = true; this.ended = false;
    this.duration = this.tagName === "AUDIO" ? 12.5
      : this.tagName === "VIDEO" ? 30 : NaN;
    if (this.tagName === "CANVAS") { this.width = 300; this.height = 150; } }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c); return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  getContext(kind) { this.ctxKind = kind;
    return this._ctx ||= new Ctx(); }
  play() { this.paused = false; this.ended = false; this.fire("play"); }
  pause() { this.paused = true; }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
const root = body.children[0];
assert(root.children.length === 6, "six children, got " + root.children.length);
const [canvas, audio, video, frame, dynCanvas, dynAudio] = root.children;
assert(canvas.tagName === "CANVAS" && canvas.width === 200 &&
  canvas.height === 120, "画布尺寸 el.width/height");
assert(canvas.ctxKind === "2d", "getContext 2d");
const ctx = canvas._ctx;
assert(ctx.fillStyle === "red" && ctx.strokeStyle === "blue" &&
  ctx.lineWidth === 2.5 && ctx.font === "20px serif",
  "填充/描边颜色/线宽/字体落 ctx");
const calls = JSON.stringify(ctx.calls);
const wantCalls = JSON.stringify([
  ["fillRect", 10, 10, 50, 30], ["strokeRect", 5, 5, 60, 40],
  ["beginPath"], ["moveTo", 0, 0], ["lineTo", 200, 120], ["stroke"],
  ["beginPath"], ["arc", 100, 60, 20, 0, Math.PI * 2], ["fill"],
  ["fillText", "你好", 10, 20], ["clearRect", 0, 0, 200, 120]]);
assert(calls === wantCalls, "canvas ctx calls: " + calls);
assert(audio.tagName === "AUDIO" && audio.src === "a.mp3" &&
  audio.controls === true && audio.loop === true &&
  audio.autoplay === false && audio.muted === true, "音频属性落 el");
assert(audio.paused === true && audio.currentTime === 3.5,
  "暂停后状态/当前时间写入");
assert(video.tagName === "VIDEO" && video.src === "v.mp4" &&
  video.controls === true && video.autoplay === true,
  "视频内容落 src/显示控件/自动播放");
assert(frame.tagName === "IFRAME" &&
  frame.src === "https://example.com/embed" &&
  frame.allowFullscreen === true, "嵌入地址/允许全屏");
assert(dynCanvas.tagName === "CANVAS" && dynCanvas.width === 64 &&
  dynCanvas.height === 48 &&
  JSON.stringify(dynCanvas._ctx.calls) === JSON.stringify(
    [["beginPath"], ["arc", 32, 24, 10, 0, Math.PI * 2], ["fill"]]),
  "动态创建画布");
assert(dynAudio.tagName === "AUDIO" && dynAudio.src === "b.mp3" &&
  dynAudio.controls === true && dynAudio.paused === false,
  "动态创建音频框+播放");
for (const w of ["画布200x120 red 20px serif", "音频开始播放",
    "播放中true", "时间3.5/12.5", "暂停后falsea.mp3",
    "视频v.mp4 30", "嵌入https://example.com/embed true"])
  assert(logs.includes(w), "log " + w);
assert(logs.indexOf("音频开始播放") < logs.indexOf("播放中true"),
  "开始播放事件先于播放中读回");
video.fire("ended");
assert(logs.includes("视频播放结束"), "播放结束事件");
console.log = o;
console.log("PASS node canvas/media/embed （画布/音频框/视频框/嵌入框）");
EOF
    node "$TMP/run-media.js" "$TMP/app-media.html"
fi


# 画布/媒体自定义子类：@自定义组件 继承 画布/音频框，
# 裸名与本对象专有成员、外部专有方法、局部事件块媒体事件
cat >"$TMP/app-media2.t" <<'EOF'
@自定义组件
类 我的画布 : 画布
    方法 画圆()
        填充颜色 = [[green]]
        填充圆形(10, 10, 5)
        本对象.描边矩形(1, 1, 8, 8)
        控制台.输出行([[我的画布]] + 本对象.画布宽度)
    结束 方法
结束 类

@自定义组件
类 我的播放器 : 音频框
    方法 开始()
        媒体地址 = [[c.mp3]]
        播放()
        控制台.输出行([[播放器]] + 是否播放中.到文本() + [[/]] + 总时长)
    结束 方法
结束 类

类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,画布宽度=40,画布高度=30]])
    变量 画布1 : 我的画布
    @布局配置([[父布局=根,显示控件=真]])
    变量 播放器1 : 我的播放器

    事件 启动页:创建完毕()
        画布1.画圆()
        画布1.填充矩形(0, 0, 2, 2)
        事件 播放器1:播放结束()
            控制台.输出行([[播放器结束]])
        结束 事件
        播放器1.开始()
        播放器1.暂停()
        控制台.输出行([[已暂停]] + 播放器1.是否播放中.到文本() + 播放器1.媒体地址)
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app-media2.t" -o "$TMP/app-media2.html" >"$TMP/build-media2.log" 2>&1 || {
    echo "FAIL canvas/media subclass build"; cat "$TMP/build-media2.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-media2.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = "";
    this.value = ""; this.className = ""; this.src = "";
    this.controls = false; this.currentTime = 0; this.paused = true;
    this.ended = false; this.duration = 9;
    if (this.tagName === "CANVAS") { this.width = 300; this.height = 150; } }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c); return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  getContext(kind) { this.ctxKind = kind;
    return this._ctx ||= { calls: [], fillStyle: "", strokeStyle: "",
      lineWidth: 1, font: "",
      fillRect(...a) { this.calls.push(["fillRect", ...a]); },
      strokeRect(...a) { this.calls.push(["strokeRect", ...a]); },
      beginPath() { this.calls.push(["beginPath"]); },
      arc(...a) { this.calls.push(["arc", ...a]); },
      fill() { this.calls.push(["fill"]); } }; }
  play() { this.paused = false; this.fire("play"); }
  pause() { this.paused = true; }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
const [canvas, player] = body.children[0].children;
assert(canvas.tagName === "CANVAS" && canvas.width === 40 &&
  canvas.height === 30 && canvas._ctx.fillStyle === "green",
  "我的画布布局尺寸+裸填充颜色");
assert(JSON.stringify(canvas._ctx.calls) === JSON.stringify([
  ["beginPath"], ["arc", 10, 10, 5, 0, Math.PI * 2], ["fill"],
  ["strokeRect", 1, 1, 8, 8], ["fillRect", 0, 0, 2, 2]]),
  "裸/本对象/外部画布方法: " + JSON.stringify(canvas._ctx.calls));
assert(player.tagName === "AUDIO" && player.src === "c.mp3" &&
  player.controls === true && player.paused === true,
  "我的播放器裸媒体地址/播放/外部暂停");
for (const w of ["我的画布40", "播放器true/9", "已暂停falsec.mp3"])
  assert(logs.includes(w), "log " + w);
player.fire("ended");
assert(logs.includes("播放器结束"), "局部事件块播放结束");
console.log = o;
console.log("PASS node canvas/media subclass （自定义子类裸名/本对象）");
EOF
    node "$TMP/run-media2.js" "$TMP/app-media2.html"
fi


# 表格/列表/对话框/详情框：添加表头行/添加行（集合与数组
# 字面量）、手工行/单元格、清空/取行数、添加列表项（返回项
# 继续添加组件）、对话框显示/模态/关闭/是否打开/关闭事件
# （含无 dialog 方法的假 DOM 容错腿）、详情框展开、
# @自定义组件 继承对话框、动态创建表格、非集合参数具名抛错
cat >"$TMP/app-table.t" <<'EOF'
@自定义组件
类 我的对话框 : 对话框
    方法 打开()
        本对象.内容 = [[自定义对话框]]
        本对象.显示对话框()
    结束 方法
    方法 状态() : 逻辑型
        返回 本对象.是否打开
    结束 方法
    方法 关上()
        本对象.关闭对话框()
    结束 方法
结束 类

类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,边框宽度="1px",单元格间距="2px"]])
    变量 表格1 : 表格
    @布局配置([[父布局=表格1]])
    变量 手工行 : 表格行
    @布局配置([[父布局=手工行,内容="手工格"]])
    变量 手工格 : 表格单元格
    @布局配置([[父布局=手工行,内容="手工表头"]])
    变量 手工表头 : 表头单元格
    @布局配置([[父布局=根]])
    变量 列表1 : 无序列表
    @布局配置([[父布局=根]])
    变量 有序1 : 有序列表
    @布局配置([[父布局=有序1,内容="手工项"]])
    变量 手工项 : 列表项
    @布局配置([[父布局=根,内容="你好"]])
    变量 对话框1 : 对话框
    @布局配置([[父布局=根,内容="容错"]])
    变量 对话框2 : 对话框
    @布局配置([[父布局=根]])
    变量 我的对话框1 : 我的对话框
    @布局配置([[父布局=根]])
    变量 详情1 : 详情框
    @布局配置([[父布局=详情1,内容="更多"]])
    变量 摘要1 : 摘要
    @布局配置([[父布局=详情1,内容="详情内容"]])
    变量 详情内容 : 段落布局
    变量 关闭次数 : 整数 = 0

    事件 对话框1:关闭()
        关闭次数 = 关闭次数 + 1
        控制台.输出行([[对话框已关闭]] + 关闭次数)
    结束 事件

    事件 启动页:创建完毕()
        变量 表头 : 集合 = 创建 集合()
        表头.添加成员([[姓名]])
        表头.添加成员([[年龄]])
        表格1.添加表头行(表头)
        变量 行一 : 集合 = 创建 集合()
        行一.添加成员([[小明]])
        行一.添加成员(18)
        变量 新行 : 表格行 = 表格1.添加行(行一)
        变量 小按钮 : 按钮 = 创建 按钮()
        小按钮.内容 = [[行内钮]]
        新行.添加组件(小按钮)
        表格1.添加数据行({[[小红]], 空})
        控制台.输出行([[行数]] + 表格1.取行数())
        控制台.输出行([[边框]] + 表格1.边框宽度 + [[间距]] + 表格1.单元格间距)
        尝试
            表格1.添加行([[不是集合]])
            控制台.输出行([[不该到]])
        捕获(错误 : 异常)
            控制台.输出行([[非集合]] + 错误.取异常信息())
        结束 尝试
        表格1.清空表格()
        控制台.输出行([[清空后行数]] + 表格1.取行数())
        表格1.添加表头行(表头)
        表格1.添加行(行一)

        列表1.添加列表项([[第一项]])
        变量 第二项 : 列表项 = 列表1.添加列表项([[第二项]])
        变量 项内钮 : 按钮 = 创建 按钮()
        项内钮.内容 = [[项内钮]]
        第二项.添加组件(项内钮)
        控制台.输出行([[列表项数]] + 列表1.取列表项数())
        列表1.清空列表()
        控制台.输出行([[清空后项数]] + 列表1.取列表项数())
        列表1.添加列表项([[保留项]])
        有序1.添加列表项([[有序一]])

        控制台.输出行([[初始打开]] + 对话框1.是否打开)
        对话框1.显示对话框()
        控制台.输出行([[显示后]] + 对话框1.是否打开)
        对话框1.显示模态对话框()
        对话框1.关闭对话框()
        控制台.输出行([[关闭后]] + 对话框1.是否打开)
        对话框1.关闭对话框()
        对话框1.显示模态对话框()
        控制台.输出行([[模态后]] + 对话框1.是否打开)
        对话框1.关闭对话框()

        事件 对话框2:关闭()
            控制台.输出行([[容错对话框已关闭]])
        结束 事件
        对话框2.显示模态对话框()
        控制台.输出行([[容错打开]] + 对话框2.是否打开)
        对话框2.关闭对话框()
        控制台.输出行([[容错关闭后]] + 对话框2.是否打开)

        我的对话框1.打开()
        控制台.输出行([[自定义打开]] + 我的对话框1.状态())
        我的对话框1.关上()
        控制台.输出行([[自定义关闭后]] + 我的对话框1.状态())

        控制台.输出行([[初始展开]] + 详情1.展开)
        详情1.展开 = 真
        控制台.输出行([[展开后]] + 详情1.展开)

        变量 动态表 : 表格 = 创建 表格()
        动态表.添加行({[[动态格]]})
        根.添加组件(动态表)
        控制台.输出行([[动态行数]] + 动态表.取行数())
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app-table.t" -o "$TMP/app-table.html" >"$TMP/build-table.log" 2>&1 || {
    echo "FAIL table/list/dialog build"; cat "$TMP/build-table.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-table.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
let dialogCount = 0;
class El { constructor(t) { this.tagName = t.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.textContent = ""; this.value = "";
    this.className = ""; this.parentNode = null; this.open = false;
    const self = this;
    this.classList = { _s: new Set(),
      add(...n) { n.forEach(x => this._s.add(x)); self.className = [...this._s].join(" "); },
      remove(...n) { n.forEach(x => this._s.delete(x)); self.className = [...this._s].join(" "); },
      contains(n) { return this._s.has(n); } };
    if (this.tagName === "DIALOG" && ++dialogCount !== 2) {
      // 第 2 个对话框不给 show/showModal/close，验包装容错腿
      this.__modal = false;
      this.show = () => { if (this.open) throw new Error("already open");
        this.open = true; this.__modal = false; };
      this.showModal = () => { if (this.open) throw new Error("already open");
        this.open = true; this.__modal = true; };
      this.close = () => { if (!this.open) return;
        this.open = false; this.__modal = false; this.fire("close"); };
    } }
  get firstChild() { return this.children[0] || null; }
  appendChild(c) { c.parentNode = this; this.children.push(c); return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c);
    c.parentNode = null; return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  dispatchEvent(e) { this.fire(e.type, e); return true; }
  click() { this.fire("click"); }
  focus() {} blur() {} }
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
for (const w of ["行数4", "边框1px间距2px", "清空后行数0",
    "列表项数2", "清空后项数0", "初始打开false", "显示后true",
    "对话框已关闭1", "关闭后false", "模态后true", "对话框已关闭2",
    "容错打开true", "容错对话框已关闭", "容错关闭后false",
    "自定义打开true", "自定义关闭后false",
    "初始展开false", "展开后true", "动态行数1"])
  assert(logs.includes(w), "log " + w);
assert(logs.some(l => l.startsWith("非集合") && l.includes("集合")),
  "非集合参数具名抛错: " + logs.join(","));
assert(!logs.some(l => l.includes("不该到")), "非集合未抛错");
assert(!logs.includes("对话框已关闭3"), "重复关闭不触发关闭事件");
const root = body.children[0];
const [table, ul, ol, dlg, dlg2, myDlg, details, dynTable] = root.children;
assert(table.tagName === "TABLE" && table.style.borderWidth === "1px" &&
  table.style.borderStyle === "solid" && table.style.borderSpacing === "2px",
  "表格边框/间距 style");
assert(table.children.length === 2, "清空后重加两行, got " + table.children.length);
const headRow = table.children[0], dataRow = table.children[1];
assert(headRow.tagName === "TR" &&
  headRow.children.map(c => c.tagName + ":" + c.textContent).join() === "TH:姓名,TH:年龄",
  "表头行 th 文本");
assert(dataRow.tagName === "TR" &&
  dataRow.children.map(c => c.tagName + ":" + c.textContent).join() === "TD:小明,TD:18",
  "数据行 td 文本");
assert(ul.tagName === "UL" && ul.children.length === 1 &&
  ul.children[0].tagName === "LI" && ul.children[0].textContent === "保留项",
  "无序列表清空后保留项");
assert(ol.tagName === "OL" &&
  ol.children.map(c => c.tagName + ":" + c.textContent).join() === "LI:手工项,LI:有序一",
  "有序列表手工项+添加列表项");
assert(dlg.tagName === "DIALOG" && dlg.textContent === "你好" &&
  dlg.open === false && dlg.__modal === false, "对话框关闭终态");
assert(dlg2.tagName === "DIALOG" && dlg2.open === false, "容错对话框关闭终态");
assert(myDlg.tagName === "DIALOG" && myDlg.textContent === "自定义对话框" &&
  myDlg.open === false, "自定义对话框根元素/内容");
assert(details.tagName === "DETAILS" && details.open === true &&
  details.children[0].tagName === "SUMMARY" &&
  details.children[0].textContent === "更多" &&
  details.children[1].textContent === "详情内容", "详情框展开+摘要");
assert(dynTable.tagName === "TABLE" && dynTable.children.length === 1 &&
  dynTable.children[0].children[0].textContent === "动态格", "动态创建表格");
console.log = o;
console.log("PASS node table/list/dialog/details");
EOF
    node "$TMP/run-table.js" "$TMP/app-table.html"
fi



# 表单补齐：富文本框（innerHTML/纯文本/可编辑）、下拉选项、
# 文件上传（accept/multiple/取文件*/异步读取文件文本）、
# 颜色/时间/日期时间/月份/周/搜索/电话/邮箱/网址框、
# 最大长度、数字/日期系最小值/最大值/步长
cat >"$TMP/app-form.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,内容="<b>粗</b>字"]])
    变量 富文本1 : 富文本框
    @布局配置([[父布局=根]])
    变量 下拉1 : 下拉框
    @布局配置([[父布局=根,接受类型="image/*,.txt",允许多选=真]])
    变量 文件1 : 文件上传框
    @布局配置([[父布局=根,内容="读取文件"]])
    变量 读取钮 : 按钮
    @布局配置([[父布局=根,内容="#ff0000"]])
    变量 颜色1 : 颜色框
    @布局配置([[父布局=根,内容="12:30",最小值="09:00",最大值="18:00",步长=60]])
    变量 时间1 : 时间框
    @布局配置([[父布局=根,内容="2026-12-21T10:00"]])
    变量 日期时间1 : 日期时间框
    @布局配置([[父布局=根,内容="2026-12",最小值="2026-01",最大值="2026-12"]])
    变量 月份1 : 月份框
    @布局配置([[父布局=根,内容="2026-W52"]])
    变量 周1 : 周框
    @布局配置([[父布局=根,内容="关键词",最大长度=10]])
    变量 搜索1 : 搜索框
    @布局配置([[父布局=根,内容="13800000000",最大长度=11]])
    变量 电话1 : 电话框
    @布局配置([[父布局=根,内容="a@example.com"]])
    变量 邮箱1 : 邮箱框
    @布局配置([[父布局=根,内容="https://example.com"]])
    变量 网址1 : 网址框
    @布局配置([[父布局=根,数值=42,最小值=0,最大值=100,步长=0.5]])
    变量 数字1 : 数字框
    @布局配置([[父布局=根,内容="2026-12-21",最小值="2026-01-01",最大值="2026-12-31",步长=1]])
    变量 日期1 : 日期框
    @布局配置([[父布局=根,最大长度=5]])
    变量 文本1 : 文本框
    @布局配置([[父布局=根,最大长度=20]])
    变量 多行1 : 多行文本框

    事件 启动页:创建完毕()
        控制台.输出行([[富内容]] + 富文本1.内容)
        控制台.输出行([[富纯文本]] + 富文本1.纯文本)
        控制台.输出行([[可编辑]] + 富文本1.可编辑.到文本())
        富文本1.纯文本 = [[纯字]]
        控制台.输出行([[纯写后]] + 富文本1.内容)
        富文本1.内容 = [[<i>斜</i>]]
        富文本1.可编辑 = 假
        控制台.输出行([[改后]] + 富文本1.纯文本 + 富文本1.可编辑.到文本())
        下拉1.添加选项([[苹果]])
        下拉1.添加选项值([[香蕉]], [[banana]])
        控制台.输出行([[选项数]] + 下拉1.取选项个数() + [[选中]] + 下拉1.选中索引 + [[值]] + 下拉1.内容)
        下拉1.选中索引 = 1
        控制台.输出行([[选香蕉]] + 下拉1.内容)
        下拉1.清空选项()
        控制台.输出行([[清空后]] + 下拉1.取选项个数() + [[索引]] + 下拉1.选中索引)
        下拉1.添加选项([[橙子]])
        控制台.输出行([[重加]] + 下拉1.内容 + 下拉1.选中索引)
        控制台.输出行([[接受]] + 文件1.接受类型 + [[多选]] + 文件1.允许多选.到文本() + [[文件数]] + 文件1.取文件个数())
        控制台.输出行([[越界名]] + 文件1.取文件名(9) + [[大小]] + 文件1.取文件大小(9))
        控制台.输出行([[颜色]] + 颜色1.内容)
        控制台.输出行([[时间]] + 时间1.内容 + [[范围]] + 时间1.最小值 + [[~]] + 时间1.最大值 + [[步]] + 时间1.步长)
        控制台.输出行([[日期时间]] + 日期时间1.内容 + [[月份]] + 月份1.内容 + 月份1.最小值 + [[周]] + 周1.内容)
        控制台.输出行([[搜索]] + 搜索1.内容 + 搜索1.最大长度 + [[电话]] + 电话1.内容 + 电话1.最大长度)
        控制台.输出行([[邮箱]] + 邮箱1.内容 + [[网址]] + 网址1.内容)
        控制台.输出行([[数字]] + 数字1.数值 + [[范围]] + 数字1.最小值 + [[~]] + 数字1.最大值 + [[步]] + 数字1.步长 + [[内容]] + 数字1.内容)
        控制台.输出行([[日期]] + 日期1.内容 + [[范围]] + 日期1.最小值 + [[~]] + 日期1.最大值 + [[步]] + 日期1.步长)
        控制台.输出行([[最大长度]] + 文本1.最大长度 + [[,]] + 多行1.最大长度)
        变量 动态富 : 富文本框 = 创建 富文本框()
        动态富.内容 = [[<u>下划线</u>]]
        根.添加组件(动态富)
        控制台.输出行([[动态富]] + 动态富.纯文本 + 动态富.可编辑.到文本())
    结束 事件

    事件 读取钮:被单击()
        读取文件()
    结束 事件

    @异步方法
    方法 读取文件()
        控制台.输出行([[文件数]] + 文件1.取文件个数())
        控制台.输出行([[文件名]] + 文件1.取文件名(0) + [[大小]] + 文件1.取文件大小(0))
        变量 文件文本 : 文本 = 等待 文件1.读取文件文本(0)
        控制台.输出行([[文件文本]] + 文件文本)
        尝试
            变量 无 : 文本 = 等待 文件1.读取文件文本(9)
            控制台.输出行([[不该到]] + 无)
        捕获(错误 : 异常)
            控制台.输出行([[读越界]] + 错误.取异常信息())
        结束 尝试
    结束 方法
结束 类
EOF
"$BIN" build-t --web "$TMP/app-form.t" -o "$TMP/app-form.html" >"$TMP/build-form.log" 2>&1 || {
    echo "FAIL form build"; cat "$TMP/build-form.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-form.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
const strip = (h) => String(h).replace(/<[^>]*>/g, "");
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.id = ""; this.className = "";
    this.name = ""; this.placeholder = ""; this.disabled = false;
    this.parentNode = null; this.checked = false;
    this.min = ""; this.max = ""; this.step = "";
    this.maxLength = -1; this.accept = ""; this.multiple = false;
    this.files = []; this.contentEditable = undefined;
    this._text = ""; this._html = ""; this._value = "";
    this._selectedIndex = -1;
    const self = this;
    this.classList = { _s: new Set(),
      add(...n) { n.forEach(x => this._s.add(x)); self.className = [...this._s].join(" "); },
      remove(...n) { n.forEach(x => this._s.delete(x)); self.className = [...this._s].join(" "); },
      contains(n) { return this._s.has(n); } }; }
  get textContent() { return this._text; }
  set textContent(v) { this._text = String(v); this._html = String(v); }
  get innerHTML() { return this._html; }
  set innerHTML(v) { this._html = String(v); this._text = strip(v); }
  get innerText() { return strip(this._html); }
  get options() { return this.children.filter(c => c.tagName === "OPTION"); }
  get selectedIndex() { return this._selectedIndex; }
  set selectedIndex(v) { this._selectedIndex = v; }
  get value() {
    if (this.tagName === "SELECT") {
      const o = this.options[this._selectedIndex];
      return o ? o.value : "";
    }
    return this._value;
  }
  set value(v) {
    if (this.tagName === "SELECT") {
      this._selectedIndex =
        this.options.findIndex(o => o.value === String(v));
    } else this._value = v;
  }
  get firstChild() { return this.children[0] || null; }
  appendChild(c) { c.parentNode = this; this.children.push(c);
    if (this.tagName === "SELECT" && c.tagName === "OPTION" &&
        this._selectedIndex < 0) this._selectedIndex = 0;
    return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c);
    c.parentNode = null;
    if (this.tagName === "SELECT") {
      if (!this.options.length) this._selectedIndex = -1;
      else if (this._selectedIndex >= this.options.length)
        this._selectedIndex = this.options.length - 1;
    }
    return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  fire(n, e) { for (const fn of this.listeners[n] || []) fn(e || {}); }
  click() { this.fire("click"); }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const origLog = console.log;
console.log = (m) => logs.push(String(m));
eval(js);
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
for (const w of ["富内容<b>粗</b>字", "富纯文本粗字", "可编辑true",
  "纯写后纯字", "改后斜false", "选项数2选中0值苹果", "选香蕉banana",
  "清空后0索引-1", "重加橙子0", "接受image/*,.txt多选true文件数0",
  "越界名大小0", "颜色#ff0000", "时间12:30范围09:00~18:00步60",
  "日期时间2026-12-21T10:00月份2026-122026-01周2026-W52",
  "搜索关键词10电话1380000000011", "邮箱a@example.com网址https://example.com",
  "数字42范围0~100步0.5内容42",
  "日期2026-12-21范围2026-01-01~2026-12-31步1", "最大长度5,20",
  "动态富下划线true"])
  assert(logs.includes(w), "want log " + w);
const root = body.children[0];
assert(root.children.length === 18, "18 children, got " + root.children.length);
const [rich, sel, file, readBtn, color, time, dt, month, week,
  search, tel, email, url, num, date, text, multi, dynRich] =
  root.children;
assert(rich.tagName === "DIV" && rich.innerHTML === "<i>斜</i>" &&
  rich.contentEditable === false, "富文本框 innerHTML/可编辑=假");
assert(sel.tagName === "SELECT" && sel.options.length === 1 &&
  sel.options[0].textContent === "橙子" && sel.value === "橙子",
  "下拉框选项");
assert(file.tagName === "INPUT" && file.type === "file" &&
  file.accept === "image/*,.txt" && file.multiple === true,
  "文件框 accept/multiple");
assert(color.type === "color" && color.value === "#ff0000", "颜色框");
assert(time.type === "time" && time.min === "09:00" &&
  time.max === "18:00" && Number(time.step) === 60, "时间框范围");
assert(dt.type === "datetime-local" && month.type === "month" &&
  week.type === "week", "日期时间/月份/周框 type");
assert(search.type === "search" && search.maxLength === 10 &&
  tel.type === "tel" && tel.maxLength === 11 &&
  email.type === "email" && url.type === "url", "搜索/电话/邮箱/网址框");
assert(num.type === "number" && Number(num.value) === 42 &&
  Number(num.min) === 0 && Number(num.max) === 100, "数字框数值/范围");
assert(date.type === "date" && date.min === "2026-01-01" &&
  date.max === "2026-12-31", "日期框范围文本");
assert(text.maxLength === 5 && multi.tagName === "TEXTAREA" &&
  multi.maxLength === 20, "最大长度");
assert(dynRich.tagName === "DIV" && dynRich.contentEditable === true &&
  dynRich.innerHTML === "<u>下划线</u>", "创建 富文本框默认可编辑");
file.files = [
  { name: "a.txt", size: 5, text: async () => "你好文件" },
  { name: "b.png", size: 99, text: async () => "" },
];
readBtn.click();
setTimeout(() => {
  console.log = origLog;
  for (const w of ["文件数2", "文件名a.txt大小5", "文件文本你好文件",
    "读越界文件上传框：没有第 9 个文件（共 2 个）"])
    if (!logs.includes(w)) { console.error("FAIL file want " + w + " got " + logs.join(",")); process.exit(1); }
  if (logs.some((l) => l.includes("不该到"))) { console.error("FAIL 读取越界未抛错"); process.exit(1); }
  console.log("PASS node form （富文本/下拉选项/文件读取/表单控件）");
}, 50);
EOF
    node "$TMP/run-form.js" "$TMP/app-form.html"
fi


# 表单补齐二：自定义组件继承富文本框/下拉框（裸名与字段
# 访问）、局部变量创建下拉/文件框、文件上传别名
cat >"$TMP/app-form2.t" <<'EOF'
@自定义组件
类 我的富文本 : 富文本框
    方法 设纯文本(值 : 文本)
        纯文本 = 值
        可编辑 = 假
    结束 方法
    方法 取纯文本() : 文本
        返回 本对象.纯文本
    结束 方法
结束 类

@自定义组件
类 我的下拉 : 下拉框
    方法 加两项()
        添加选项([[甲]])
        本对象.添加选项值([[乙]], [[b]])
    结束 方法
结束 类

类 启动页 : 网页
    @布局配置([[根布局=真,布局方向="纵向"]])
    变量 根 : 弹性布局
    @布局配置([[父布局=根,内容="<b>始</b>"]])
    变量 富1 : 我的富文本
    @布局配置([[父布局=根]])
    变量 下拉1 : 我的下拉
    @布局配置([[父布局=根,接受类型=".txt"]])
    变量 文件1 : 文件上传

    事件 启动页:创建完毕()
        控制台.输出行([[始纯]] + 富1.纯文本 + 富1.可编辑.到文本())
        富1.设纯文本([[新纯]])
        控制台.输出行([[新纯]] + 富1.取纯文本() + 富1.内容 + 富1.可编辑.到文本())
        下拉1.加两项()
        下拉1.选中索引 = 1
        控制台.输出行([[下拉]] + 下拉1.取选项个数() + 下拉1.内容)
        变量 局部下拉 : 下拉框 = 创建 下拉框()
        局部下拉.添加选项([[局部]])
        根.添加组件(局部下拉)
        控制台.输出行([[局部]] + 局部下拉.内容 + 局部下拉.选中索引)
        控制台.输出行([[别名]] + 文件1.接受类型 + 文件1.取文件个数())
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app-form2.t" -o "$TMP/app-form2.html" >"$TMP/build-form2.log" 2>&1 || {
    echo "FAIL form2 build"; cat "$TMP/build-form2.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run-form2.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
const strip = (h) => String(h).replace(/<[^>]*>/g, "");
class El {
  constructor(tag) { this.tagName = tag.toUpperCase(); this.children = [];
    this.style = {}; this.listeners = {}; this.className = "";
    this._text = ""; this._html = ""; this._value = "";
    this._selectedIndex = -1; this.files = []; this.accept = "";
    this.contentEditable = undefined; }
  get textContent() { return this._text; }
  set textContent(v) { this._text = String(v); this._html = String(v); }
  get innerHTML() { return this._html; }
  set innerHTML(v) { this._html = String(v); this._text = strip(v); }
  get innerText() { return strip(this._html); }
  get options() { return this.children.filter(c => c.tagName === "OPTION"); }
  get selectedIndex() { return this._selectedIndex; }
  set selectedIndex(v) { this._selectedIndex = v; }
  get value() {
    if (this.tagName === "SELECT") {
      const o = this.options[this._selectedIndex];
      return o ? o.value : "";
    }
    return this._value;
  }
  set value(v) {
    if (this.tagName === "SELECT")
      this._selectedIndex = this.options.findIndex(o => o.value === String(v));
    else this._value = v;
  }
  get firstChild() { return this.children[0] || null; }
  appendChild(c) { c.parentNode = this; this.children.push(c);
    if (this.tagName === "SELECT" && c.tagName === "OPTION" &&
        this._selectedIndex < 0) this._selectedIndex = 0;
    return c; }
  removeChild(c) { this.children = this.children.filter(x => x !== c);
    return c; }
  addEventListener(n, f) { (this.listeners[n] ||= []).push(f); }
  focus() {} blur() {}
}
const body = new El("body");
global.document = { body, title: "", createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js); console.log = o;
function assert(c, m) { if (!c) { console.error("FAIL " + m + " logs=" + logs.join(",")); process.exit(1); } }
for (const w of ["始纯始true", "新纯新纯新纯false", "下拉2b",
  "局部局部0", "别名.txt0"])
  assert(logs.includes(w), "want log " + w);
const root = body.children[0];
assert(root.children[0].tagName === "DIV" &&
  root.children[0].contentEditable === false, "自定义富文本根元素");
assert(root.children[1].tagName === "SELECT" &&
  root.children[1].options.length === 2, "自定义下拉根元素");
assert(root.children[2].type === "file", "文件上传别名");
assert(root.children[3].tagName === "SELECT", "局部下拉挂载");
console.log("PASS node form2 （自定义继承/局部变量/别名）");
EOF
    node "$TMP/run-form2.js" "$TMP/app-form2.html"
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
cat >"$TMP/neg-code-ref.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        code #没这个 = 1;
    结束 事件
结束 类
EOF
expect_fail "code unknown #ref" "unknown # reference" "$TMP/neg-code-ref.t"
cat >"$TMP/neg-code-java.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        code int x = 1;
    结束 事件
结束 类
EOF
expect_fail "code Java decl" "is Java, not JS" "$TMP/neg-code-java.t"
cat >"$TMP/neg-code-pair.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        code try {
    结束 事件
结束 类
EOF
expect_fail "code paired fragment" "unbalanced" "$TMP/neg-code-pair.t"
cat >"$TMP/neg-code-class.t" <<'EOF'
类 启动页 : 网页
    @code
    public int x = 1;
    @end
结束 类
EOF
expect_fail "class-level @code" "at class level" "$TMP/neg-code-class.t"
cat >"$TMP/neg-embedded-args.t" <<'EOF'
类 启动页 : 网页
    @嵌入式代码(语句块标记 = [[a]])
    方法 做()
        code console.log(1);
    结束 方法
结束 类
EOF
expect_fail "@嵌入式代码 args" "with arguments" "$TMP/neg-embedded-args.t"
cat >"$TMP/neg-page-dup.t" <<'EOF'
@页面名([[详情]])
类 甲页 : 页面
结束 类
@页面名([[详情]])
类 乙页 : 页面
结束 类
EOF
expect_fail "duplicate page name" "duplicate page name" "$TMP/neg-page-dup.t"
cat >"$TMP/neg-page-plain.t" <<'EOF'
@页面名([[详情]])
类 普通类
结束 类
类 启动页 : 网页
结束 类
EOF
expect_fail "@页面名 on plain class" "does not extend" "$TMP/neg-page-plain.t"
cat >"$TMP/neg-route-unknown.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        网页路由.跳转([[不存在页]])
    结束 事件
结束 类
EOF
expect_fail "跳转 unknown page" "unknown page" "$TMP/neg-route-unknown.t"
cat >"$TMP/neg-route-method.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        网页路由.飞过去([[首页]])
    结束 事件
结束 类
EOF
expect_fail "网页路由 unknown method" "飞过去" "$TMP/neg-route-method.t"
cat >"$TMP/neg-comp-base.t" <<'EOF'
@自定义组件
类 坏组件
结束 类
类 启动页 : 网页
结束 类
EOF
expect_fail "@自定义组件 no base" "must extend 组件" "$TMP/neg-comp-base.t"
cat >"$TMP/neg-comp-shadow.t" <<'EOF'
@自定义组件
类 坏组件 : 组件
    变量 内容 : 文本
结束 类
类 启动页 : 网页
结束 类
EOF
expect_fail "custom field shadow" "shadows the builtin" "$TMP/neg-comp-shadow.t"
cat >"$TMP/neg-event-plain.t" <<'EOF'
类 普通类
    定义事件 通知()
结束 类
类 启动页 : 网页
结束 类
EOF
# 普通用户类定义事件已由 events 线全支持（原 routing 负例改
# 正例）：触发<名> 与 <名>() 两形态同表分发，见 app4 与综合探针。
"$BIN" build-t --web "$TMP/neg-event-plain.t" -o "$TMP/plain-event.html" || {
    echo "FAIL plain-class 定义事件 rejected"; exit 1; }
echo "PASS plain-class 定义事件 accepted"
cat >"$TMP/neg-event-dom.t" <<'EOF'
@自定义组件
类 坏组件 : 组件
    定义事件 被单击()
结束 类
类 启动页 : 网页
结束 类
EOF
expect_fail "定义事件 DOM collision" "collides with the builtin" "$TMP/neg-event-dom.t"
cat >"$TMP/neg-comp-prop.t" <<'EOF'
@自定义组件
类 卡片 : 组件
    变量 备注 : 文本
结束 类
类 启动页 : 网页
    @布局配置([[根布局=真,没有的属性="x"]])
    变量 卡片1 : 卡片
结束 类
EOF
expect_fail "custom unknown layout prop" "没有的属性" "$TMP/neg-comp-prop.t"
cat >"$TMP/neg-trigger-out.t" <<'EOF'
@自定义组件
类 计数器 : 组件
    定义事件 次数改变(新次数 : 整数)
结束 类
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 计数器1 : 计数器
    事件 启动页:创建完毕()
        计数器1.触发次数改变(1)
    结束 事件
结束 类
EOF
expect_fail "trigger from outside" "from inside" "$TMP/neg-trigger-out.t"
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

cat >"$TMP/neg-dup.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 按钮1:被单击()
    结束 事件
    事件 按钮1:被单击()
    结束 事件
结束 类
EOF
expect_fail "duplicate event handler" "duplicate event handler" "$TMP/neg-dup.t"
cat >"$TMP/neg-overload.t" <<'EOF'
类 启动页 : 网页
    方法 算(值 : 整数) : 整数
        返回 值
    结束 方法
    方法 算(值 : 文本) : 文本
        返回 值
    结束 方法
结束 类
EOF
expect_fail "method overload" "overload" "$TMP/neg-overload.t"


# 用户类定义事件/订阅事件/闭包/异常（网页扩展形态）
cat >"$TMP/app4.t" <<'EOF'
类 计数器
    定义事件 变化(新值 : 整数) : 整数
    变量 值 : 整数 = 0
    方法 增加() : 整数
        值 = 值 + 1
        返回 变化(值)
    结束 方法
结束 类

类 观察者
    变量 收到 : 整数 = 0
    变量 目标 : 计数器
    事件 目标:变化(新值 : 整数) : 整数
        收到 = 收到 + 新值
        返回 新值 * 10
    结束 事件
    方法 开始观察(对象 : 计数器)
        目标 = 对象
        订阅事件 目标
    结束 方法
    方法 停止观察()
        取消订阅事件 目标
    结束 方法
结束 类

类 启动页 : 网页
    变量 计数器1 : 计数器
    变量 观察者1 : 观察者
    变量 总和 : 整数 = 0

    事件 计数器1:变化(新值 : 整数) : 整数
        总和 = 总和 + 新值
        返回 新值
    结束 事件

    方法 执行回调(回调 : 闭包, 值 : 整数) : 整数
        返回 回调(值)
    结束 方法

    方法 加倍(值 : 整数) : 整数
        返回 值 * 2
    结束 方法

    事件 启动页:创建完毕()
        计数器1 = 创建 计数器()
        观察者1 = 创建 观察者()
        订阅事件 计数器1
        订阅事件 计数器1
        观察者1.开始观察(计数器1)
        控制台.输出行([[触发]] + 计数器1.增加())
        控制台.输出行([[总和]] + 总和 + [[收到]] + 观察者1.收到)
        取消订阅事件 计数器1
        计数器1.增加()
        控制台.输出行([[取消后]] + 总和 + [[收到]] + 观察者1.收到)
        观察者1.停止观察()
        计数器1.增加()
        控制台.输出行([[全取消]] + 观察者1.收到)

        变量 基数 : 整数 = 10
        变量 累加 : 闭包 = 方法(增量 : 整数) : 整数
            基数 = 基数 + 增量
            返回 基数
        结束 方法
        控制台.输出行([[闭包]] + 累加(5) + [[基数]] + 基数)
        控制台.输出行([[传参]] + 执行回调(累加, 1))
        控制台.输出行([[方法引用]] + 执行回调(加倍, 21))
        变量 引用 : 闭包 = 观察者1.开始观察
        控制台.输出行([[引用类型]] + 引用.取类名())

        变量 本地收到 : 整数 = 0
        事件 计数器1:变化(新值 : 整数) : 整数
            本地收到 = 本地收到 + 新值
            返回 新值
        结束 事件
        计数器1.增加()
        控制台.输出行([[本地事件]] + 本地收到)

        变量 监听收到 : 整数 = 0
        变量 监听回调 : 闭包 = 方法(新值 : 整数) : 整数
            监听收到 = 监听收到 + 新值
            返回 新值
        结束 方法
        计数器1.添加事件监听([[变化]], 监听回调)
        计数器1.增加()
        计数器1.移除事件监听([[变化]], 监听回调)
        计数器1.增加()
        控制台.输出行([[监听]] + 监听收到)

        尝试
            抛出 [[出错了]]
        捕获(错误 : 异常)
            控制台.输出行([[捕获]] + 错误.取异常信息())
        最终
            控制台.输出行([[最终]])
        结束 尝试
        尝试
            变量 解析 : 对象 = JSON.解析文本([[不是JSON]])
            控制台.输出行([[不该到]])
        捕获(错误2 : 异常)
            控制台.输出行([[解析失败]] + (错误2.异常信息.取文本长度() > 0))
        结束 尝试
        尝试
            抛出 42
        捕获(错误3 : 异常)
            控制台.输出行([[原始值]] + 错误3.原始值)
        结束 尝试
    结束 事件
结束 类
EOF
"$BIN" build-t --web "$TMP/app4.t" -o "$TMP/app4.html" >"$TMP/build5.log" 2>&1 || {
    echo "FAIL events/closure/exception build"; cat "$TMP/build5.log"; exit 1; }
if command -v node >/dev/null 2>&1; then
    cat >"$TMP/run4.js" <<'EOF'
const fs = require("fs");
const html = fs.readFileSync(process.argv[2], "utf8");
const js = html.match(/<script>([\s\S]*)<\/script>/)[1];
class El { constructor(t){this.tagName=t.toUpperCase();this.children=[];
  this.style={};this.listeners={};this.textContent="";this.value="";}
  appendChild(c){this.children.push(c);return c;}
  addEventListener(n,f){(this.listeners[n]||=[]).push(f);} }
global.document = { body: new El("body"), title: "",
  createElement: (t) => new El(t) };
global.alert = () => {};
const logs = []; const o = console.log;
console.log = (m) => logs.push(String(m));
eval(js); console.log = o;
const want = ["触发10", "总和1收到1", "取消后1收到3", "全取消3",
  "闭包15基数15", "传参16", "方法引用42", "引用类型Function",
  "本地事件4", "监听5", "捕获出错了", "最终", "解析失败true",
  "原始值42"];
for (const w of want)
  if (!logs.includes(w)) { console.error("FAIL want " + w + " got " + logs.join(",")); process.exit(1); }
if (logs.some((l) => l.includes("不该到"))) { console.error("FAIL throw not caught"); process.exit(1); }
console.log("PASS node events/closure/exception");
EOF
    node "$TMP/run4.js" "$TMP/app4.html"
fi

cat >"$TMP/neg-event-unknown.t" <<'EOF'
类 计数器
    定义事件 变化(新值 : 整数)
结束 类
类 启动页 : 网页
    变量 计数器1 : 计数器
    事件 计数器1:没这个事件(新值 : 整数)
    结束 事件
结束 类
EOF
expect_fail "unknown user event" "没这个事件" "$TMP/neg-event-unknown.t"
cat >"$TMP/neg-subscribe.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        订阅事件 没这个变量
    结束 事件
结束 类
EOF
expect_fail "subscribe unknown target" "没这个变量" "$TMP/neg-subscribe.t"
cat >"$TMP/neg-catch-type.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        尝试
            抛出 [[x]]
        捕获(错误 : 文本)
        结束 尝试
    结束 事件
结束 类
EOF
expect_fail "catch type" "捕获" "$TMP/neg-catch-type.t"
cat >"$TMP/neg-event-conflict.t" <<'EOF'
类 计数器
    定义事件 变化(新值 : 整数)
    方法 变化(新值 : 整数)
    结束 方法
结束 类
类 启动页 : 网页
结束 类
EOF
expect_fail "event/method conflict" "collides" "$TMP/neg-event-conflict.t"

cat >"$TMP/neg-canvas-prop.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 启动页:创建完毕()
        按钮1.填充颜色 = [[red]]
    结束 事件
结束 类
EOF
expect_fail "填充颜色 on 按钮" "填充颜色" "$TMP/neg-canvas-prop.t"
cat >"$TMP/neg-media-prop.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 画布1 : 画布
    事件 启动页:创建完毕()
        画布1.媒体地址 = [[a.mp3]]
    结束 事件
结束 类
EOF
expect_fail "媒体地址 on 画布" "媒体地址" "$TMP/neg-media-prop.t"
cat >"$TMP/neg-embed-prop.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 音频1 : 音频框
    事件 启动页:创建完毕()
        音频1.嵌入地址 = [[https://example.com]]
    结束 事件
结束 类
EOF
expect_fail "嵌入地址 on 音频框" "嵌入地址" "$TMP/neg-embed-prop.t"
cat >"$TMP/neg-canvas-method.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 启动页:创建完毕()
        按钮1.填充矩形(1, 2, 3, 4)
    结束 事件
结束 类
EOF
expect_fail "填充矩形 on 按钮" "填充矩形" "$TMP/neg-canvas-method.t"
cat >"$TMP/neg-play-canvas.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 画布1 : 画布
    事件 启动页:创建完毕()
        画布1.播放()
    结束 事件
结束 类
EOF
expect_fail "播放 on 画布" "播放" "$TMP/neg-play-canvas.t"
cat >"$TMP/neg-canvas-unknown.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 画布1 : 画布
    事件 启动页:创建完毕()
        画布1.旋转画布()
    结束 事件
结束 类
EOF
expect_fail "unknown canvas method" "旋转画布" "$TMP/neg-canvas-unknown.t"
cat >"$TMP/neg-canvas-arity.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 画布1 : 画布
    事件 启动页:创建完毕()
        画布1.填充矩形(1, 2)
    结束 事件
结束 类
EOF
expect_fail "填充矩形 arity" "填充矩形" "$TMP/neg-canvas-arity.t"
cat >"$TMP/neg-duration-write.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 音频1 : 音频框
    事件 启动页:创建完毕()
        音频1.总时长 = 5
    结束 事件
结束 类
EOF
expect_fail "总时长 read-only write" "总时长" "$TMP/neg-duration-write.t"
cat >"$TMP/neg-media-event.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 按钮1:播放结束()
    结束 事件
结束 类
EOF
expect_fail "播放结束 on 按钮" "播放结束" "$TMP/neg-media-event.t"
# 旧二进制须拒绝 --web（旧败新过）
cat >"$TMP/neg-custom.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        变量 卡片1 : 自定义组件 = 创建 自定义组件()
    结束 事件
结束 类
EOF
expect_fail "create abstract 自定义组件" "自定义组件" "$TMP/neg-custom.t"
cat >"$TMP/neg-align.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 启动页:创建完毕()
        按钮1.对齐方式 = [[居中]]
    结束 事件
结束 类
EOF
expect_fail "对齐方式 on 按钮" "对齐方式" "$TMP/neg-align.t"
cat >"$TMP/neg-table-prop.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 启动页:创建完毕()
        按钮1.展开 = 真
    结束 事件
结束 类
EOF
expect_fail "展开 on 按钮" "展开" "$TMP/neg-table-prop.t"
cat >"$TMP/neg-dialog-readonly.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 对话框1 : 对话框
    事件 启动页:创建完毕()
        对话框1.是否打开 = 真
    结束 事件
结束 类
EOF
expect_fail "是否打开 read-only" "是否打开" "$TMP/neg-dialog-readonly.t"
cat >"$TMP/neg-table-method.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 表格1 : 表格
    事件 启动页:创建完毕()
        表格1.添加列表项([[x]])
    结束 事件
结束 类
EOF
expect_fail "添加列表项 on 表格" "添加列表项" "$TMP/neg-table-method.t"
cat >"$TMP/neg-list-method.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 列表1 : 无序列表
    事件 启动页:创建完毕()
        列表1.显示对话框()
    结束 事件
结束 类
EOF
expect_fail "显示对话框 on 无序列表" "显示对话框" "$TMP/neg-list-method.t"
cat >"$TMP/neg-dialog-layout.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,是否打开=真]])
    变量 对话框1 : 对话框
结束 类
EOF
expect_fail "是否打开 in @布局配置" "是否打开" "$TMP/neg-dialog-layout.t"
cat >"$TMP/neg-border-layout.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,边框宽度="1px"]])
    变量 列表1 : 无序列表
结束 类
EOF
expect_fail "边框宽度 on 无序列表 layout" "边框宽度" "$TMP/neg-border-layout.t"
cat >"$TMP/neg-sched.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        异步调度器.不存在的方法()
    结束 事件
结束 类
EOF
expect_fail "unknown scheduler method" "不存在的方法" "$TMP/neg-sched.t"
# gen2 负例已被 routing/events 线取代改证例：code 嵌入 JS 与
# 普通类事件块现均支持（见上方 multi/app4 实跑）。
cat >"$TMP/pos-code-plain.t" <<'EOF'
类 普通类
    变量 按钮1 : 按钮
    事件 按钮1:被单击()
        code alert(1);
    结束 事件
结束 类
类 启动页 : 网页
结束 类
EOF
"$BIN" build-t --web "$TMP/pos-code-plain.t" -o "$TMP/pos-code-plain.html" >/dev/null 2>&1 || {
    echo "FAIL code/plain-class event block rejected"; exit 1; }
echo "PASS code + plain-class event block accepted"

cat >"$TMP/neg-form-prop.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 按钮1 : 按钮
    事件 启动页:创建完毕()
        按钮1.纯文本 = [[x]]
    结束 事件
结束 类
EOF
expect_fail "纯文本 on 按钮" "纯文本" "$TMP/neg-form-prop.t"
cat >"$TMP/neg-form-accept.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 文本1 : 文本框
    事件 启动页:创建完毕()
        文本1.接受类型 = [[image/*]]
    结束 事件
结束 类
EOF
expect_fail "接受类型 on 文本框" "接受类型" "$TMP/neg-form-accept.t"
cat >"$TMP/neg-form-maxlen.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真,最大长度=5]])
    变量 颜色1 : 颜色框
结束 类
EOF
expect_fail "最大长度 on 颜色框" "最大长度" "$TMP/neg-form-maxlen.t"
cat >"$TMP/neg-form-method.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 下拉1 : 下拉框
    事件 启动页:创建完毕()
        控制台.输出行(下拉1.取文件个数())
    结束 事件
结束 类
EOF
expect_fail "取文件个数 on 下拉框" "取文件个数" "$TMP/neg-form-method.t"
cat >"$TMP/neg-form-method2.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 文件1 : 文件上传框
    事件 启动页:创建完毕()
        文件1.添加选项([[x]])
    结束 事件
结束 类
EOF
expect_fail "添加选项 on 文件上传框" "添加选项" "$TMP/neg-form-method2.t"
cat >"$TMP/neg-form-arity.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 下拉1 : 下拉框
    事件 启动页:创建完毕()
        下拉1.添加选项([[x]], [[y]])
    结束 事件
结束 类
EOF
expect_fail "添加选项 arity" "添加选项 takes 1" "$TMP/neg-form-arity.t"
cat >"$TMP/neg-form-index.t" <<'EOF'
类 启动页 : 网页
    @布局配置([[根布局=真]])
    变量 富文本1 : 富文本框
    事件 启动页:创建完毕()
        富文本1.选中索引 = 1
    结束 事件
结束 类
EOF
expect_fail "选中索引 on 富文本框" "选中索引" "$TMP/neg-form-index.t"


# 旧二进制（上一版 bb12e9d）旧败新过：画布/媒体、表格/列表/
# 对话框、表单探针须具名失败，单页模板产物逐字节一致。
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --web "$TMP/app-media.t" \
            -o "$TMP/old-media.html" >"$TMP/old-media.log" 2>&1; then
        echo "FAIL old binary accepted canvas/media app"; exit 1
    fi
    echo "PASS old binary rejects canvas/media app (old FAIL / new PASS)"
    if "$ASTER_OLD" build-t --web "$TMP/app-table.t" \
            -o "$TMP/old-table.html" >"$TMP/old-table.log" 2>&1; then
        echo "FAIL old binary accepted table/list/dialog app"; exit 1
    fi
    echo "PASS old binary rejects table/list/dialog app (old FAIL / new PASS)"
    if "$ASTER_OLD" build-t --web "$TMP/app-form.t" \
            -o "$TMP/old-form.html" >"$TMP/old-form.log" 2>&1; then
        echo "FAIL old binary accepted form app"; exit 1
    fi
    echo "PASS old binary rejects form app (old FAIL / new PASS)"
    "$ASTER_OLD" build-t --web examples/t-webpage/main.t \
        -o "$TMP/old-template.html" >"$TMP/old2.log" 2>&1
    cmp "$TMP/old-template.html" "$TMP/index.html" || {
        echo "FAIL single-page template HTML differs from old binary"
        exit 1; }
    echo "PASS single-page template byte-identical to old binary"
fi

# 旧败新过：更早版（dc47c7c）对多页/gen2/事件闭包异常 FAIL。
if [ -n "${ASTER_OLD_WEB:-}" ]; then
    if "$ASTER_OLD_WEB" build-t --web examples/t-webpage/multi.t \
            -o "$TMP/old-multi.html" >"$TMP/old.log" 2>&1; then
        echo "FAIL old-web binary accepted multi-page probe"; exit 1
    fi
    echo "PASS old-web binary rejects multi-page probe"
    if "$ASTER_OLD_WEB" build-t --web "$TMP/app-gen2.t" \
            -o "$TMP/old-gen2.html" >"$TMP/old-gen2.log" 2>&1; then
        echo "FAIL old-web binary accepted gen2 superset app"; exit 1
    fi
    echo "PASS old-web binary rejects gen2 app (old FAIL / new PASS)"
    if "$ASTER_OLD_WEB" build-t --web "$TMP/app4.t" \
            -o "$TMP/old4.html" >"$TMP/old4.log" 2>&1; then
        echo "FAIL old-web binary accepted events/closure/exception"
        exit 1
    fi
    echo "PASS old-web binary rejects events/closure/exception (old-fail)"
fi

echo "PASS check-t-web"
