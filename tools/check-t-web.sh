#!/bin/sh
# 网页基本库 check: build-t --web transpiles the webpage template
# shape to a single-file HTML page. The generated JS is executed
# under node with a minimal fake DOM (independent of the emitter:
# elements, listeners, textContent/value/style are plain objects),
# asserting DOM structure, 创建完毕, click handling, 内容 read/write,
# 弹出提示 -> alert and 控制台.输出行 -> console.log, plus
# multi-page hash routing, code-embedded JS and @自定义组件.
# Unsupported shapes must fail closed with a named error. Old
# binary (ASTER_OLD, main dc47c7c) must fail the new multi-page
# probe while producing byte-identical single-page template HTML.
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

# 旧二进制须拒绝 --web（旧败新过）
# 旧二进制（main dc47c7c）旧败新过：多页探针须具名失败，
# 单页模板产物与新版逐字节一致（旧行为回归）
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --web examples/t-webpage/multi.t \
            -o "$TMP/old-multi.html" >"$TMP/old.log" 2>&1; then
        echo "FAIL old binary accepted multi-page probe"; exit 1
    fi
    echo "PASS old binary rejects multi-page probe"
    "$ASTER_OLD" build-t --web examples/t-webpage/main.t \
        -o "$TMP/old-template.html" >"$TMP/old2.log" 2>&1
    cmp "$TMP/old-template.html" "$TMP/index.html" || {
        echo "FAIL single-page template HTML differs from old binary"
        exit 1; }
    echo "PASS single-page template byte-identical to old binary"
fi

# 旧败新过：上一版（dc47c7c，已有 --web）二进制对
# 事件/闭包/异常用例必须 FAIL，新二进制 PASS（上方 app4）。
if [ -n "${ASTER_OLD_WEB:-}" ]; then
    if "$ASTER_OLD_WEB" build-t --web "$TMP/app4.t" \
            -o "$TMP/old4.html" >"$TMP/old4.log" 2>&1; then
        echo "FAIL old-web binary accepted events/closure/exception"
        exit 1
    fi
    echo "PASS old-web binary rejects events/closure/exception (old-fail)"
fi

echo "PASS check-t-web"
