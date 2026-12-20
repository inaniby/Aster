#!/bin/sh
# 网页基本库 check: build-t --web transpiles the webpage template
# shape to a single-file HTML page. The generated JS is executed
# under node with a minimal fake DOM (independent of the emitter:
# elements, listeners, textContent/value/style are plain objects),
# asserting DOM structure, 创建完毕, click handling, 内容 read/write,
# 弹出提示 -> alert and 控制台.输出行 -> console.log. Unsupported
# shapes must fail closed with a named error. Old binary
# (ASTER_OLD, dc47c7c) must reject the gen2 app and produce
# byte-identical template HTML.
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
cat >"$TMP/neg-sched.t" <<'EOF'
类 启动页 : 网页
    事件 启动页:创建完毕()
        异步调度器.不存在的方法()
    结束 事件
结束 类
EOF
expect_fail "unknown scheduler method" "不存在的方法" "$TMP/neg-sched.t"
cat >"$TMP/neg-plain-event.t" <<'EOF'
类 普通类
    变量 按钮1 : 按钮
    事件 按钮1:被单击()
    结束 事件
结束 类
类 启动页 : 网页
结束 类
EOF
expect_fail "event block in plain class" "plain class" "$TMP/neg-plain-event.t"

# 旧二进制（dc47c7c）旧败新过：第二代用例须被旧版具名拒绝，
# 旧模板产物新旧逐字节一致（第二代运行时按需发射）。
if [ -n "${ASTER_OLD:-}" ]; then
    if "$ASTER_OLD" build-t --web "$TMP/app-gen2.t" \
            -o "$TMP/old-gen2.html" >"$TMP/old.log" 2>&1; then
        echo "FAIL old binary accepted gen2 superset app"; exit 1
    fi
    echo "PASS old binary rejects gen2 app (old FAIL / new PASS)"
    "$ASTER_OLD" build-t --web examples/t-webpage/main.t \
        -o "$TMP/old-template.html" >"$TMP/old2.log" 2>&1
    cmp "$TMP/old-template.html" "$TMP/index.html" || {
        echo "FAIL template HTML differs from old binary"; exit 1; }
    echo "PASS template HTML byte-identical to old binary"
fi

echo "PASS check-t-web"
