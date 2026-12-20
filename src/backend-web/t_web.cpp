// .t webpage backend — src/backend-web/t_web.cpp (see t_web.h).
#include "backend-web/t_web.h"

#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace aster {
namespace {

[[noreturn]] void fail(const TNodePos& pos, const std::string& msg) {
    throw std::runtime_error("build-t --web: " + msg + " (line " +
                             std::to_string(pos.line) + ")");
}
[[noreturn]] void fail(const std::string& msg) {
    throw std::runtime_error("build-t --web: " + msg);
}

std::string jsString(const std::string& s) {
    std::string out = "\"";
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '<':
            // Keep `</script>` inside a literal from ending the block.
            if (i + 1 < s.size() && s[i + 1] == '/') out += "<\\";
            else out += '<';
            break;
        default:
            if (c < 0x20) {
                const char* hex = "0123456789abcdef";
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out + "\"";
}

std::string htmlEscape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

// Component type -> DOM tag. contentKind: text (textContent),
// value (input value), src (img src).
struct ComponentInfo {
    const char* tag;
    const char* inputType; // "" when not an input
    const char* contentKind;
    bool flex = false;
    bool form = false;
};

const std::map<std::string, ComponentInfo>& componentTable() {
    static const std::map<std::string, ComponentInfo> table = {
        {"组件", {"div", "", "text"}},
        {"区域布局", {"div", "", "text"}},
        {"段落布局", {"p", "", "text"}},
        {"弹性布局", {"div", "", "text", true}},
        {"表单布局", {"form", "", "text", false, true}},
        {"按钮", {"button", "", "text"}},
        {"一级标题", {"h1", "", "text"}},
        {"二级标题", {"h2", "", "text"}},
        {"三级标题", {"h3", "", "text"}},
        {"四级标题", {"h4", "", "text"}},
        {"五级标题", {"h5", "", "text"}},
        {"六级标题", {"h6", "", "text"}},
        {"水平线", {"hr", "", "text"}},
        {"图片框", {"img", "", "src"}},
        {"超链接", {"a", "", "text"}},
        {"文本框", {"input", "text", "value"}},
        {"密码框", {"input", "password", "value"}},
        {"密码输入框", {"input", "password", "value"}},
        {"多行文本框", {"textarea", "", "value"}},
        {"下拉框", {"select", "", "value"}},
        {"标签", {"label", "", "text"}},
        {"数字框", {"input", "number", "value"}},
        {"日期框", {"input", "date", "value"}},
        {"密码文本框", {"input", "password", "value"}},
        {"单选框", {"input", "radio", "value"}},
        {"单选按钮", {"input", "radio", "value"}},
        {"多选框", {"input", "checkbox", "value"}},
        {"复选框", {"input", "checkbox", "value"}},
        {"文件上传框", {"input", "file", "value"}},
        {"文件上传", {"input", "file", "value"}},
        {"重置按钮", {"input", "reset", "value"}},
        {"提交按钮", {"input", "submit", "value"}},
        // Second-generation sample (superset): visual/layout base
        // components, linear layout, container; plus 进度条/滑杆
        // and 图片/链接 aliases. Existing mappings unchanged.
        {"可视化组件", {"div", "", "text"}},
        {"布局组件", {"div", "", "text", true}},
        {"线性布局", {"div", "", "text", true}},
        {"组件容器", {"div", "", "text"}},
        {"进度条", {"progress", "", "value"}},
        {"滑杆", {"input", "range", "value"}},
        {"图片", {"img", "", "src"}},
        {"链接", {"a", "", "text"}},
    };
    return table;
}

const std::set<std::string>& basicTypes() {
    static const std::set<std::string> types = {
        "对象", "文本", "逻辑型", "整数", "长整数", "小数",
        "单精度小数", "字符", "空", "void", "int", "long",
        "float", "double", "bool", "boolean", "string", "char",
    };
    return types;
}

// Properties every component wrapper exposes (mapping base table
// plus the documented 宽度/高度 extension).
const std::set<std::string>& baseProps() {
    static const std::set<std::string> props = {
        "内容", "ID", "样式",
        "外边距", "上外边距", "下外边距", "左外边距", "右外边距",
        "内边距", "上内边距", "下内边距", "左内边距", "右内边距",
        "宽度", "高度", "内联样式", "类名", "名称", "提示文本",
        "禁用", "可见", "只读", "背景颜色", "文字颜色", "字体大小",
        // Gen2 sample: 边距 (padding), CSS样式 (class set),
        // 权重 (flex-grow).
        "边距", "CSS样式", "权重",
    };
    return props;
}

bool isFlexProp(const std::string& prop) {
    return prop == "布局方向" || prop == "纵向布局" ||
           prop == "对齐方式" || prop == "间距" || prop == "换行";
}

bool propAllowed(const std::string& type, const std::string& prop) {
    if (baseProps().count(prop)) return true;
    auto it = componentTable().find(type);
    if (it == componentTable().end()) return false;
    if (isFlexProp(prop)) return it->second.flex;
    if (prop == "提交地址" || prop == "提交方式") return it->second.form;
    if (prop == "链接地址") return type == "超链接" || type == "链接";
    if (prop == "图片地址") return type == "图片框" || type == "图片";
    if (prop == "数值" || prop == "最小值" || prop == "最大值")
        return type == "进度条" || type == "滑杆";
    if (prop == "步长") return type == "滑杆";
    if (prop == "选中")
        return std::string(it->second.inputType) == "radio" ||
               std::string(it->second.inputType) == "checkbox";
    return false;
}

// Non-component value/object types the webpage library declares
// (gen2: scheduler, iterators, CSS/image values).
bool isWebValueType(const std::string& type) {
    static const std::set<std::string> types = {
        "集合", "哈希表", "任务", "变体型", "异步调度器",
        "遍历器", "集合遍历器", "键值表条目", "CSS样式", "图片资源",
    };
    return types.count(type) != 0;
}
std::string defaultInitFor(const std::string& type) {
    if (type == "集合") return "[]";
    if (type == "哈希表") return "new Map()";
    if (type == "异步调度器") return "new __异步调度器()";
    if (type == "CSS样式" || type == "图片资源") return "\"\"";
    return "null";
}

bool isStdlibClass(const TClassDecl& cls) {
    // Payload path (stdlib-t-webpage/...) or project 绳包 copy
    // (绳包/网页基本库/源代码/基本组件.t): the three library file
    // basenames decide, not the directory spelling.
    const std::string& p = cls.sourceFile;
    const size_t slash = p.rfind('/');
    const std::string base =
        slash == std::string::npos ? p : p.substr(slash + 1);
    return base == "基本类型.t" || base == "基本组件.t" ||
           base == "工具.t";
}

bool hasAnn(const std::vector<TAnnotation>& anns, const std::string& name) {
    for (const auto& a : anns)
        if (a.name == name) return true;
    return false;
}

std::string baseTypeName(const TTypeRef& t) {
    std::string n = t.name;
    size_t dot = n.rfind('.');
    if (dot != std::string::npos) n = n.substr(dot + 1);
    return n;
}

// @布局配置([[key=value,...]]) long-text table -> entries, same
// value shapes as the lowering parser (text / 真假 / int / decimal /
// bare name). Malformed entries fail by name.
std::vector<TTableEntry> parseLayoutText(const std::string& text,
                                         const TNodePos& pos) {
    auto trim = [](std::string s) {
        size_t b = s.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string();
        size_t e = s.find_last_not_of(" \t\r\n");
        return s.substr(b, e - b + 1);
    };
    std::vector<std::string> parts;
    std::string cur;
    bool inString = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (inString) {
            cur += c;
            if (c == '\\' && i + 1 < text.size()) cur += text[++i];
            else if (c == '"') inString = false;
        } else if (c == '"') {
            inString = true;
            cur += c;
        } else if (c == ',') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (inString)
        fail(pos, "@布局配置 table has an unterminated text value: " + text);
    if (!trim(cur).empty()) parts.push_back(cur);
    std::vector<TTableEntry> entries;
    for (const std::string& part : parts) {
        std::string item = trim(part);
        if (item.empty()) continue;
        size_t eq = item.find('=');
        if (eq == std::string::npos)
            fail(pos, "@布局配置 entry '" + item +
                          "' is not key=value; refusing to drop it");
        TTableEntry entry;
        entry.pos = pos;
        entry.name = trim(item.substr(0, eq));
        if (!entry.name.empty() && entry.name[0] == '$') {
            entry.isParentLayoutProp = true;
            entry.name = trim(entry.name.substr(1));
        }
        std::string raw = trim(item.substr(eq + 1));
        if (entry.name.empty() || raw.empty())
            fail(pos, "@布局配置 entry '" + item +
                          "' has an empty key or value");
        auto value = std::make_shared<TExpr>();
        value->pos = pos;
        if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
            value->kind = TExprKind::Literal;
            value->literalKind = TLiteralKind::String;
            value->literalText = raw;
            std::string decoded;
            for (size_t i = 1; i + 1 < raw.size(); ++i) {
                if (raw[i] == '\\' && i + 2 < raw.size()) {
                    char n = raw[++i];
                    decoded += n == 'n' ? '\n' : n == 't' ? '\t' : n;
                } else {
                    decoded += raw[i];
                }
            }
            value->literalValue = decoded;
        } else if (raw == "真" || raw == "假" || raw == "true" ||
                   raw == "false") {
            value->kind = TExprKind::Literal;
            value->literalKind = TLiteralKind::Bool;
            value->literalText = raw;
            value->literalValue = raw;
        } else if (raw.find_first_not_of("-0123456789") ==
                   std::string::npos) {
            if (raw[0] == '-') {
                value->kind = TExprKind::Unary;
                value->op = "-";
                auto inner = std::make_shared<TExpr>();
                inner->kind = TExprKind::Literal;
                inner->literalKind = TLiteralKind::Int;
                inner->literalText = raw.substr(1);
                inner->pos = pos;
                value->object = inner;
            } else {
                value->kind = TExprKind::Literal;
                value->literalKind = TLiteralKind::Int;
                value->literalText = raw;
            }
        } else if (raw.find_first_not_of("-0123456789.") ==
                       std::string::npos &&
                   raw.find('.') != std::string::npos) {
            value->kind = TExprKind::Literal;
            value->literalKind = TLiteralKind::Double;
            value->literalText = raw;
        } else {
            value->kind = TExprKind::Name;
            value->name = raw;
        }
        entry.value = value;
        entries.push_back(entry);
    }
    return entries;
}

enum class ClassKind { Plain, Entry, Visual, Custom };

struct ClassModel {
    const TClassDecl* decl = nullptr;
    bool isEntry = false;
    ClassKind kind = ClassKind::Plain;
    bool flexBase = false; // extends 线性/弹性/布局组件
    std::map<std::string, std::string> fieldTypes; // name -> type name
    std::set<std::string> componentFields;
    std::set<std::string> methods;
    std::set<std::string> staticMethods;
    std::set<std::string> staticFields;
    std::string baseName; // user-class base, "" otherwise
};

bool isJsReserved(const std::string& n) {
    static const std::set<std::string> words = {
        "break", "case", "catch", "class", "const", "continue",
        "debugger", "default", "delete", "do", "else", "export",
        "extends", "finally", "for", "function", "if", "import",
        "in", "instanceof", "new", "return", "super", "switch",
        "this", "throw", "try", "typeof", "var", "void", "while",
        "with", "yield", "let", "static", "enum", "await", "async",
        "of", "get", "set", "constructor", "prototype"};
    return words.count(n) != 0;
}
void checkIdent(const TNodePos& pos, const std::string& n,
                const char* what) {
    if (isJsReserved(n))
        fail(pos, std::string(what) + " name '" + n +
                      "' is a JavaScript reserved word in --web");
}

struct Emitter {
    std::map<std::string, ClassModel> classes; // user classes by name
    std::string entryName;
    // Current method scope.
    const ClassModel* curClass = nullptr;
    std::set<std::string> locals;
    std::map<std::string, std::string> localTypes;
    std::set<std::string> seenHandlers;
    bool inStatic = false;

    std::string expr(const TExprPtr& e);
    std::string stmts(const std::vector<TStmtPtr>& body, int indent);
    std::string stmt(const TStmtPtr& s, int indent);
    std::string args(const std::vector<TCallArg>& list, const TNodePos& pos);
};

std::string pad(int indent) { return std::string(indent * 2, ' '); }

std::string Emitter::args(const std::vector<TCallArg>& list,
                          const TNodePos& pos) {
    std::string out;
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].isHole || !list[i].expr)
            fail(pos, "empty call argument hole is not supported in --web");
        if (i) out += ", ";
        out += expr(list[i].expr);
    }
    return out;
}

// Receiver type when `e` names a component field of the current
// class (bare 按钮1 or 本对象.按钮1); "" otherwise.
std::string componentFieldType(const Emitter& em, const TExprPtr& e) {
    if (!em.curClass) return "";
    std::string name;
    if (e->kind == TExprKind::Name) name = e->name;
    else if (e->kind == TExprKind::Field && e->object &&
             e->object->kind == TExprKind::This)
        name = e->name;
    else
        return "";
    if (!em.curClass->componentFields.count(name)) return "";
    auto it = em.curClass->fieldTypes.find(name);
    return it == em.curClass->fieldTypes.end() ? "" : it->second;
}

std::string Emitter::expr(const TExprPtr& e) {
    if (!e) fail("missing expression");
    switch (e->kind) {
    case TExprKind::Literal: {
        switch (e->literalKind) {
        case TLiteralKind::Int:
        case TLiteralKind::Long:
        case TLiteralKind::Float:
        case TLiteralKind::Double: {
            std::string t = e->literalText;
            if (!t.empty() && (t.back() == 'l' || t.back() == 'L' ||
                               t.back() == 'f' || t.back() == 'F'))
                t.pop_back();
            return t;
        }
        case TLiteralKind::String:
        case TLiteralKind::LongString:
        case TLiteralKind::Char:
            return jsString(e->literalValue);
        case TLiteralKind::Bool:
            return (e->literalValue == "真" || e->literalValue == "true" ||
                    e->literalText == "真" || e->literalText == "true")
                       ? "true"
                       : "false";
        case TLiteralKind::Null:
            return "null";
        }
        fail(e->pos, "unsupported literal");
    }
    case TExprKind::Name: {
        if (e->name == "真" || e->name == "true") return "true";
        if (e->name == "假" || e->name == "false") return "false";
        if (e->name == "空" || e->name == "null") return "null";
        if (locals.count(e->name)) return e->name;
        if (e->name == "标题" && curClass && curClass->isEntry)
            return "document.title";
        if (curClass && curClass->kind == ClassKind::Visual &&
            !inStatic &&
            (baseProps().count(e->name) ||
             (curClass->flexBase && isFlexProp(e->name))) &&
            !curClass->fieldTypes.count(e->name))
            return "this." + e->name;
        if (curClass && curClass->staticFields.count(e->name))
            return curClass->decl->name + "." + e->name;
        if (curClass && curClass->fieldTypes.count(e->name)) {
            if (inStatic)
                fail(e->pos, "instance field '" + e->name +
                                 "' used from a @静态 method");
            return "this." + e->name;
        }
        if (classes.count(e->name)) return e->name;
        if (e->name == "异步调度器") return "__异步调度器";
        // Method reference as a task value (gen2 scheduler):
        // bare method name binds 本对象.
        if (curClass && curClass->methods.count(e->name)) {
            if (curClass->staticMethods.count(e->name))
                return curClass->decl->name + "." + e->name;
            if (inStatic)
                fail(e->pos, "instance method '" + e->name +
                                 "' referenced from a @静态 method");
            return "this." + e->name + ".bind(this)";
        }
        fail(e->pos, "unknown name '" + e->name +
                         "' (not a local, field, or class in --web subset)");
    }
    case TExprKind::This:
        return "this";
    case TExprKind::Field: {
        std::string recvType = componentFieldType(*this, e->object);
        if (!recvType.empty() && !propAllowed(recvType, e->name))
            fail(e->pos, "component property '" + e->name +
                             "' is not in the webpage mapping for " +
                             recvType);
        if (e->name == "标题" && e->object->kind == TExprKind::This &&
            curClass && curClass->isEntry)
            return "document.title";
        if (e->object->kind == TExprKind::This && curClass &&
            curClass->methods.count(e->name) &&
            !curClass->fieldTypes.count(e->name))
            return "this." + e->name + ".bind(this)";
        if (e->object->kind == TExprKind::Name &&
            e->object->name == "控制台")
            fail(e->pos, "控制台." + e->name + " is a method; call it");
        if (e->name == "长度" && e->object->kind == TExprKind::Name) {
            auto lt = localTypes.find(e->object->name);
            if (lt != localTypes.end() &&
                (lt->second == "集合" || lt->second == "文本"))
                return e->object->name + ".length";
        }
        return expr(e->object) + "." + e->name;
    }
    case TExprKind::Call: {
        const TExprPtr& callee = e->object;
        if (!callee) fail(e->pos, "call without callee");
        if (callee->kind == TExprKind::Name) {
            const std::string& n = callee->name;
            if (n == "弹出提示") return "alert(" + args(e->args, e->pos) + ")";
            if (curClass && n == "设置根布局" && curClass->isEntry)
                return "document.body.appendChild((" +
                       args(e->args, e->pos) + ").__el)";
            if (curClass && !inStatic &&
                (curClass->kind == ClassKind::Visual ||
                 curClass->kind == ClassKind::Custom) &&
                (n == "添加组件" || n == "移除组件" ||
                 n == "设置根布局" || n == "取根布局" ||
                 n == "添加CSS样式" || n == "移除CSS样式" ||
                 n == "添加到" || n == "获得焦点" || n == "失去焦点"))
                return "this." + n + "(" + args(e->args, e->pos) + ")";
            if (locals.count(n))
                return n + "(" + args(e->args, e->pos) + ")";
            if (curClass && curClass->methods.count(n)) {
                if (curClass->staticMethods.count(n))
                    return curClass->decl->name + "." + n + "(" +
                           args(e->args, e->pos) + ")";
                if (inStatic)
                    fail(e->pos, "instance method '" + n +
                                     "' called from a @静态 method");
                return "this." + n + "(" + args(e->args, e->pos) + ")";
            }
            fail(e->pos, "unknown function '" + n +
                             "' (not a method of the current class or "
                             "弹出提示 in --web subset)");
        }
        if (callee->kind == TExprKind::Field) {
            const TExprPtr& recv = callee->object;
            if (recv->kind == TExprKind::Name && recv->name == "控制台") {
                const std::string& m = callee->name;
                if (m == "输出" || m == "输出行")
                    return "console.log(" + args(e->args, e->pos) + ")";
                if (m == "输出错误" || m == "输出错误行")
                    return "console.error(" + args(e->args, e->pos) + ")";
                fail(e->pos, "控制台." + m + " is not supported in --web");
            }
            if (recv->kind == TExprKind::Name &&
                recv->name == "网页工具") {
                const std::string& m = callee->name;
                std::string a = args(e->args, e->pos);
                if (m == "弹出提示") return "alert(" + a + ")";
                if (m == "确认提示") return "confirm(" + a + ")";
                if (m == "输入提示") return "(prompt(" + a + ") ?? \"\")";
                if (m == "延时")
                    return "new Promise((r) => setTimeout(r, " + a + "))";
                if (m == "请求文本")
                    return "fetch(" + a + ").then((r) => r.text())";
                if (m == "取当前时间戳") return "Date.now()";
                if (m == "取随机数") return "Math.random()";
                fail(e->pos, "网页工具." + m + " is not supported in --web");
            }
            if (recv->kind == TExprKind::This &&
                callee->name == "弹出提示")
                return "alert(" + args(e->args, e->pos) + ")";
            if (recv->kind == TExprKind::Name && recv->name == "JSON") {
                const std::string& m = callee->name;
                std::string a = args(e->args, e->pos);
                if (m == "解析文本" || m == "解析")
                    return "JSON.parse(" + a + ")";
                if (m == "转文本" || m == "格式化")
                    return "JSON.stringify(" + a + ")";
                fail(e->pos, "JSON." + m + " is not supported in --web");
            }
            if (recv->kind == TExprKind::Name &&
                recv->name == "本地存储") {
                const std::string& m = callee->name;
                std::string a = args(e->args, e->pos);
                if (m == "保存") return "localStorage.setItem(" + a + ")";
                if (m == "读取")
                    return "(localStorage.getItem(" + a + ") ?? \"\")";
                if (m == "删除") return "localStorage.removeItem(" + a + ")";
                if (m == "清空") return "localStorage.clear()";
                fail(e->pos, "本地存储." + m + " is not supported in --web");
            }
            if (recv->kind == TExprKind::Name &&
                recv->name == "异步调度器") {
                const std::string& m = callee->name;
                std::string a = args(e->args, e->pos);
                if (m == "创建单线程调度器")
                    return "new __异步调度器()";
                if (m == "提交到全局调度器运行" ||
                    m == "提交到主线程运行" || m == "提交到主线程")
                    return "__异步调度器.全局().提交(" + a + ")";
                if (m == "延时提交到主线程")
                    return "__异步调度器.全局().延时提交(" + a + ")";
                fail(e->pos, "异步调度器." + m +
                                 " is not supported in --web");
            }
            if (recv->kind == TExprKind::Name &&
                recv->name == "基本工具") {
                const std::string& m = callee->name;
                std::string a = args(e->args, e->pos);
                if (m == "调试输出") return "console.log(" + a + ")";
                if (m == "取数组长度")
                    return "(" + a + ").length";
                fail(e->pos, "基本工具." + m +
                                 " is not supported in --web");
            }
            if (recv->kind == TExprKind::This &&
                callee->name == "设置根布局" && curClass &&
                curClass->isEntry)
                return "document.body.appendChild((" +
                       args(e->args, e->pos) + ").__el)";
            std::string recvType = componentFieldType(*this, recv);
            if (!recvType.empty()) {
                if (callee->name == "单击" || callee->name == "被单击")
                    return expr(recv) + ".__el.click()";
                if (callee->name == "添加组件" ||
                    callee->name == "移除组件" ||
                    callee->name == "获得焦点" ||
                    callee->name == "失去焦点" ||
                    callee->name == "添加CSS样式" ||
                    callee->name == "移除CSS样式" ||
                    callee->name == "设置根布局" ||
                    callee->name == "取根布局")
                    return expr(recv) + "." + callee->name + "(" +
                           args(e->args, e->pos) + ")";
                fail(e->pos, "component method '" + callee->name +
                                 "' is not supported in --web");
            }
            // User-class receiver: never hijack its methods with
            // basic-type lowering below.
            {
                std::string ut;
                if (recv->kind == TExprKind::Name) {
                    auto lt = localTypes.find(recv->name);
                    if (lt != localTypes.end()) ut = lt->second;
                    else if (curClass) {
                        auto ft = curClass->fieldTypes.find(recv->name);
                        if (ft != curClass->fieldTypes.end())
                            ut = ft->second;
                    }
                } else if (recv->kind == TExprKind::Field &&
                           recv->object->kind == TExprKind::This &&
                           curClass) {
                    auto ft = curClass->fieldTypes.find(recv->name);
                    if (ft != curClass->fieldTypes.end()) ut = ft->second;
                }
                if (!ut.empty() && classes.count(ut))
                    return expr(recv) + "." + callee->name + "(" +
                           args(e->args, e->pos) + ")";
            }
            // Basic-type members (原版 对象.到文本 / 文本.取文本长度
            // plus the scalar conversions the other libraries have):
            // lower at the call site so values never need wrappers.
            {
                const std::string& m = callee->name;
                std::string r = expr(recv);
                std::string a = args(e->args, e->pos);
                if (m == "到文本") return "String(" + r + ")";
                if (m == "取文本长度")
                    return "String(" + r + ").length";
                if (m == "到整数" || m == "到长整数")
                    return "Math.trunc(Number(" + r + "))";
                if (m == "到小数" || m == "到单精度小数")
                    return "Number(" + r + ")";
                if (m == "到逻辑值")
                    return "(typeof " + r + " === \"string\" ? (" + r +
                           " === \"真\" || " + r + " === \"true\" || " +
                           r + " === \"1\") : Boolean(" + r + "))";
                if (m == "查找文本")
                    return "String(" + r + ").indexOf(" + a + ")";
                if (m == "倒找文本")
                    return "String(" + r + ").lastIndexOf(" + a + ")";
                if (m == "是否包含")
                    return "String(" + r + ").includes(" + a + ")";
                if (m == "取字符")
                    return "String(" + r + ").charAt(" + a + ")";
                if (m == "替换")
                    return "String(" + r + ").split(" +
                           (e->args.size() > 0 ? expr(e->args[0].expr)
                                               : std::string("\"\"")) +
                           ").join(" +
                           (e->args.size() > 1 ? expr(e->args[1].expr)
                                               : std::string("\"\"")) +
                           ")";
                if (m == "分割" || m == "分割文本")
                    return "String(" + r + ").split(" + a + ")";
                if (m == "添加成员" || m == "添加")
                    return r + ".push(" + a + ")";
                if (m == "取成员")
                    return r + "[" + a + "]";
                if (m == "置入")
                    return r + ".set(" + a + ")";
                if (m == "取值")
                    return r + ".get(" + a + ")";
                if (m == "清空成员" || m == "清空")
                    return "(" + r + ".length = 0)";
                if (m == "取遍历器")
                    return "new __集合遍历器(" + r + ")";
                if (m == "插入成员")
                    return r + ".splice(" +
                           (e->args.size() > 0 ? expr(e->args[0].expr)
                                               : std::string("0")) +
                           ", 0, " +
                           (e->args.size() > 1 ? expr(e->args[1].expr)
                                               : std::string("null")) +
                           ")";
                if (m == "移除成员")
                    return r + ".splice(" + a + ", 1)";
                if (m == "是否包含成员")
                    return r + ".includes(" + a + ")";
                if (m == "取长度") return r + ".length";
                if (m == "取类名")
                    return "(" + r + " && " + r +
                           ".constructor ? " + r + ".constructor.name : \"\")";
            }
            return expr(recv) + "." + callee->name + "(" +
                   args(e->args, e->pos) + ")";
        }
        fail(e->pos, "unsupported call shape in --web");
    }
    case TExprKind::Index:
        return expr(e->object) + "[" + expr(e->index) + "]";
    case TExprKind::ArrayLiteral: {
        std::string out = "[";
        for (size_t i = 0; i < e->elements.size(); ++i) {
            if (i) out += ", ";
            out += expr(e->elements[i]);
        }
        return out + "]";
    }
    case TExprKind::Create: {
        std::string type = baseTypeName(e->type);
        auto it = componentTable().find(type);
        if (it != componentTable().end()) {
            if (!e->args.empty())
                fail(e->pos, "创建 " + type + " takes no arguments in --web");
            return "new __网页组件(document.createElement(" +
                   jsString(it->second.tag) + "), " +
                   jsString(it->second.inputType) + ", " +
                   jsString(it->second.contentKind) + ")";
        }
        if (type == "集合") return "[]";
        if (type == "哈希表") return "new Map()";
        if (type == "异步调度器") {
            if (!e->args.empty())
                fail(e->pos, "创建 异步调度器 takes no arguments in --web");
            return "new __异步调度器()";
        }
        if (type == "集合遍历器" || type == "遍历器") {
            if (e->args.size() != 1)
                fail(e->pos, "创建 " + type +
                                 " takes one 集合/哈希表 argument in --web");
            return "new __集合遍历器(" + args(e->args, e->pos) + ")";
        }
        if (type == "自定义组件" || type == "网页" ||
            type == "HTML网页")
            fail(e->pos, "创建 " + type +
                             " is not supported in --web (subclass it: "
                             "类 我的组件 : " +
                             type + ")");
        if (classes.count(type)) {
            if (!e->args.empty())
                fail(e->pos, "创建 " + type +
                                 " with constructor arguments is not "
                                 "supported in --web (no constructor "
                                 "parameters; assign fields after 创建)");
            return "new " + type + "()";
        }
        fail(e->pos, "创建 " + type +
                         " is not a webpage component or user class");
    }
    case TExprKind::Cast: {
        std::string type = baseTypeName(e->type);
        if (type == "文本") return "String(" + expr(e->object) + ")";
        if (basicTypes().count(type) && type != "对象" && type != "逻辑型")
            return "Number(" + expr(e->object) + ")";
        if (type == "逻辑型") return "Boolean(" + expr(e->object) + ")";
        return expr(e->object);
    }
    case TExprKind::Belongs: {
        std::string type = baseTypeName(e->type);
        if (classes.count(type))
            return "(" + expr(e->object) + " instanceof " + type + ")";
        fail(e->pos, "属于 " + type + " is not supported in --web");
    }
    case TExprKind::Assign: {
        // Validate component property writes by name.
        if (e->object && e->object->kind == TExprKind::Field) {
            std::string recvType =
                componentFieldType(*this, e->object->object);
            if (!recvType.empty() &&
                !propAllowed(recvType, e->object->name))
                fail(e->pos, "component property '" + e->object->name +
                                 "' is not in the webpage mapping for " +
                                 recvType);
        }
        return "(" + expr(e->object) + " = " + expr(e->rhs) + ")";
    }
    case TExprKind::Binary: {
        std::string op = e->op;
        if (op == "且") op = "&&";
        else if (op == "或") op = "||";
        else if (op == "==") op = "===";
        else if (op == "!=") op = "!==";
        else if (op == "?")
            return "(String(" + expr(e->object) + ").includes(String(" +
                   expr(e->rhs) + ")))";
        else if (op != "+" && op != "-" && op != "*" && op != "/" &&
                 op != "%" && op != "<" && op != ">" && op != "<=" &&
                 op != ">=" && op != "&&" && op != "||" && op != "&" &&
                 op != "|" && op != "^" && op != "<<" && op != ">>")
            fail(e->pos, "operator '" + e->op + "' is not supported in --web");
        return "(" + expr(e->object) + " " + op + " " + expr(e->rhs) + ")";
    }
    case TExprKind::Unary: {
        if (e->op != "-" && e->op != "+" && e->op != "!" && e->op != "~")
            fail(e->pos, "unary operator '" + e->op +
                             "' is not supported in --web");
        return "(" + e->op + expr(e->object) + ")";
    }
    case TExprKind::Await:
        return "(await " + expr(e->object) + ")";
    case TExprKind::Super:
        return "super";
    case TExprKind::Return:
        return e->object ? "return " + expr(e->object) : "return";
    default:
        fail(e->pos, "expression shape is not supported in --web subset");
    }
}

std::string Emitter::stmts(const std::vector<TStmtPtr>& body, int indent) {
    // Block scope: declarations inside do not leak out (JS let).
    std::set<std::string> savedLocals = locals;
    std::map<std::string, std::string> savedTypes = localTypes;
    std::string out;
    for (const auto& s : body) out += stmt(s, indent);
    locals = savedLocals;
    localTypes = savedTypes;
    return out;
}

std::string Emitter::stmt(const TStmtPtr& s, int indent) {
    std::string p = pad(indent);
    switch (s->kind) {
    case TStmtKind::VarDecl: {
        const TFieldDecl& f = s->field;
        for (const auto& ann : f.annotations)
            fail(s->pos, "annotation @" + ann.name +
                             " on a local variable is not supported in --web");
        checkIdent(s->pos, f.name, "variable");
        if (locals.count(f.name))
            fail(s->pos, "variable '" + f.name +
                             "' is already declared in this scope "
                             "in --web");
        std::string type = f.hasType ? baseTypeName(f.type) : "";
        if (!type.empty() && !basicTypes().count(type) &&
            !componentTable().count(type) && !classes.count(type) &&
            type != "网页" && type != "HTML网页" &&
            type != "自定义组件" && !isWebValueType(type))
            fail(s->pos, "local variable type '" + type +
                             "' is not supported in --web");
        std::string init = f.hasInit ? expr(f.init)
                                     : defaultInitFor(type);
        locals.insert(f.name);
        localTypes[f.name] = type;
        return p + (f.isConst ? "const " : "let ") + f.name + " = " + init +
               ";\n";
    }
    case TStmtKind::ExprStmt:
        return p + expr(s->expr) + ";\n";
    case TStmtKind::Return:
        return p + (s->expr ? "return " + expr(s->expr) : "return") + ";\n";
    case TStmtKind::If: {
        std::string out = p + "if (" + expr(s->cond) + ") {\n" +
                          stmts(s->thenStmts, indent + 1) + p + "}";
        for (const auto& branch : s->elseIfs)
            out += " else if (" + expr(branch.cond) + ") {\n" +
                   stmts(branch.stmts, indent + 1) + p + "}";
        if (s->hasElse)
            out += " else {\n" + stmts(s->elseStmts, indent + 1) + p + "}";
        return out + "\n";
    }
    case TStmtKind::Loop: {
        const TLoopForm& loop = s->loop;
        if (loop.kind == TLoopKind::While)
            return p + "while (" + expr(loop.cond) + ") {\n" +
                   stmts(s->body, indent + 1) + p + "}\n";
        if (loop.kind == TLoopKind::Count) {
            bool negative = loop.step &&
                            loop.step->kind == TExprKind::Unary &&
                            loop.step->op == "-";
            std::set<std::string> saved = locals;
            locals.insert(loop.varName);
            std::string out =
                p + "for (let " + loop.varName + " = " +
                (loop.start ? expr(loop.start) : std::string("0")) + "; " +
                loop.varName + (negative ? " > " : " < ") + expr(loop.end) +
                "; " + loop.varName + " += " +
                (loop.step ? expr(loop.step) : std::string("1")) + ") {\n" +
                stmts(s->body, indent + 1) + p + "}\n";
            locals = saved;
            return out;
        }
        // ForEach key+value over a Map / plain object.
        if (!loop.keyVar.empty()) {
            std::set<std::string> saved = locals;
            locals.insert(loop.keyVar);
            locals.insert(loop.valueVar);
            std::string iter = expr(loop.iterable);
            std::string out =
                p + "for (const [" + loop.keyVar + ", " + loop.valueVar +
                "] of (" + iter + " instanceof Map ? " + iter +
                " : Object.entries(" + iter + "))) {\n" +
                stmts(s->body, indent + 1) + p + "}\n";
            locals = saved;
            return out;
        }
        std::set<std::string> saved = locals;
        locals.insert(loop.valueVar);
        std::string out = p + "for (const " + loop.valueVar + " of " +
                          expr(loop.iterable) + ") {\n" +
                          stmts(s->body, indent + 1) + p + "}\n";
        locals = saved;
        return out;
    }
    case TStmtKind::BreakLoop:
        return p + "break;\n";
    case TStmtKind::ContinueLoop:
        return p + "continue;\n";
    case TStmtKind::Match: {
        std::string out = p + "switch (" + expr(s->matchValue) + ") {\n";
        bool hasDefault = false;
        for (const auto& c : s->cases) {
            if (c.matches.empty()) {
                hasDefault = true;
                out += p + "  default:\n";
            } else {
                for (const auto& m : c.matches)
                    out += p + "  case " + expr(m) + ":\n";
            }
            out += stmts(c.stmts, indent + 2);
            out += p + "    break;\n";
        }
        (void)hasDefault;
        return out + p + "}\n";
    }
    case TStmtKind::EventBlock:
        fail(s->pos, "local 事件 block is not supported in --web "
                     "(declare events at class level)");
    case TStmtKind::CodeBlock:
    case TStmtKind::CodeStmt:
        fail(s->pos, "@code / code is not supported in --web");
    case TStmtKind::SubscribeEvent:
        fail(s->pos, "订阅事件 is not supported in --web "
                     "(events subscribe automatically)");
    }
    fail(s->pos, "statement shape is not supported in --web subset");
}

// Layout config of one component field.
struct LayoutConfig {
    bool isRoot = false;
    std::string parent; // component field name, "" = none
    std::vector<TTableEntry> props;
};

struct LayoutItem {
    const TFieldDecl* field;
    LayoutConfig cfg;
    bool userComp;
};

LayoutConfig layoutOf(const TFieldDecl& field, const std::string& type,
                      bool userComponent = false, bool userFlex = false) {
    LayoutConfig cfg;
    const TAnnotation* ann = nullptr;
    for (const auto& a : field.annotations) {
        if (a.name == "布局配置" || a.name == "组件配置") {
            if (ann) fail(a.pos, "duplicate @" + a.name + " on field '" +
                                     field.name + "'");
            ann = &a;
        } else if (a.name != "静态") {
            fail(a.pos, "annotation @" + a.name + " on field '" + field.name +
                            "' is not supported in --web");
        }
    }
    if (!ann) return cfg;
    std::vector<TTableEntry> entries;
    for (const auto& arg : ann->args) {
        if (!arg.name.empty()) {
            TTableEntry e;
            e.name = arg.name;
            e.value = arg.value;
            e.pos = arg.pos;
            entries.push_back(e);
        } else if (arg.value && arg.value->kind == TExprKind::Table) {
            for (const auto& e : arg.value->tableEntries)
                entries.push_back(e);
        } else if (arg.value &&
                   arg.value->kind == TExprKind::Literal &&
                   (arg.value->literalKind == TLiteralKind::String ||
                    arg.value->literalKind == TLiteralKind::LongString)) {
            for (auto& e : parseLayoutText(arg.value->literalValue, ann->pos))
                entries.push_back(std::move(e));
        } else {
            fail(ann->pos, "@" + ann->name +
                               " argument is neither a [[key=value,...]] "
                               "long-text table nor a {..} property table");
        }
    }
    for (const auto& e : entries) {
        if (e.isParentLayoutProp)
            fail(e.pos, "@布局配置 parent-layout property $" + e.name +
                            " is not supported in --web");
        if (e.name == "根布局") {
            if (e.value->kind == TExprKind::Literal &&
                e.value->literalKind == TLiteralKind::Bool)
                cfg.isRoot = e.value->literalValue == "真" ||
                             e.value->literalValue == "true";
            else
                fail(e.pos, "根布局 value must be 真 or 假");
        } else if (e.name == "父布局") {
            if (e.value->kind != TExprKind::Name)
                fail(e.pos, "父布局 value must be a component field name");
            cfg.parent = e.value->name;
        } else {
            if (!propAllowed(type, e.name) &&
                !(userComponent && baseProps().count(e.name)) &&
                !(userFlex && isFlexProp(e.name)))
                fail(e.pos, "@布局配置 property '" + e.name +
                                "' is not in the webpage mapping for " + type);
            cfg.props.push_back(e);
        }
    }
    return cfg;
}

const char* kWrapperJs = R"JS(class __网页组件 {
  constructor(el, inputType, contentKind) {
    this.__el = el;
    this.__contentKind = contentKind;
    if (inputType) el.type = inputType;
  }
  get 内容() {
    if (this.__contentKind === "value") return this.__el.value;
    if (this.__contentKind === "src") return this.__el.src;
    return this.__el.textContent;
  }
  set 内容(v) {
    if (this.__contentKind === "value") {
      if (this.__el.type !== "file") this.__el.value = v;
    } else if (this.__contentKind === "src") this.__el.src = v;
    else this.__el.textContent = v;
  }
  get ID() { return this.__el.id; }
  set ID(v) { this.__el.id = v; }
  get 样式() { return this.__el.className; }
  set 样式(v) { this.__el.className = v; }
  get 类名() { return this.__el.className; }
  set 类名(v) { this.__el.className = v; }
  get 内联样式() { return this.__el.style.cssText; }
  set 内联样式(v) { this.__el.style.cssText = v; }
  get 名称() { return this.__el.name || ""; }
  set 名称(v) { this.__el.name = v; }
  get 提示文本() { return this.__el.placeholder || ""; }
  set 提示文本(v) { this.__el.placeholder = v; }
  get 禁用() { return !!this.__el.disabled; }
  set 禁用(v) { this.__el.disabled = !!v; }
  get 可见() { return this.__el.style.display !== "none"; }
  set 可见(v) { this.__el.style.display = v ? "" : "none"; }
  get 只读() { return !!this.__el.readOnly; }
  set 只读(v) { this.__el.readOnly = !!v; }
  get 背景颜色() { return this.__el.style.backgroundColor; }
  set 背景颜色(v) { this.__el.style.backgroundColor = v; }
  get 文字颜色() { return this.__el.style.color; }
  set 文字颜色(v) { this.__el.style.color = v; }
  get 字体大小() { return this.__el.style.fontSize; }
  set 字体大小(v) { this.__el.style.fontSize = __网页尺寸(v); }
  添加组件(子) { this.__el.appendChild(子.__el); return 子; }
  移除组件(子) { if (子.__el.parentNode) 子.__el.parentNode.removeChild(子.__el); }
  获得焦点() { this.__el.focus(); }
  失去焦点() { this.__el.blur(); }
  get 外边距() { return this.__el.style.margin; }
  set 外边距(v) { this.__el.style.margin = __网页尺寸(v); }
  get 上外边距() { return this.__el.style.marginTop; }
  set 上外边距(v) { this.__el.style.marginTop = __网页尺寸(v); }
  get 下外边距() { return this.__el.style.marginBottom; }
  set 下外边距(v) { this.__el.style.marginBottom = __网页尺寸(v); }
  get 左外边距() { return this.__el.style.marginLeft; }
  set 左外边距(v) { this.__el.style.marginLeft = __网页尺寸(v); }
  get 右外边距() { return this.__el.style.marginRight; }
  set 右外边距(v) { this.__el.style.marginRight = __网页尺寸(v); }
  get 内边距() { return this.__el.style.padding; }
  set 内边距(v) { this.__el.style.padding = __网页尺寸(v); }
  get 上内边距() { return this.__el.style.paddingTop; }
  set 上内边距(v) { this.__el.style.paddingTop = __网页尺寸(v); }
  get 下内边距() { return this.__el.style.paddingBottom; }
  set 下内边距(v) { this.__el.style.paddingBottom = __网页尺寸(v); }
  get 左内边距() { return this.__el.style.paddingLeft; }
  set 左内边距(v) { this.__el.style.paddingLeft = __网页尺寸(v); }
  get 右内边距() { return this.__el.style.paddingRight; }
  set 右内边距(v) { this.__el.style.paddingRight = __网页尺寸(v); }
  get 宽度() { return this.__el.style.width; }
  set 宽度(v) { this.__el.style.width = __网页尺寸(v); }
  get 高度() { return this.__el.style.height; }
  set 高度(v) { this.__el.style.height = __网页尺寸(v); }
  get 布局方向() {
    const d = this.__el.style.flexDirection;
    return d === "row" ? "横向" : d === "column" ? "纵向" : d;
  }
  set 布局方向(v) {
    this.__el.style.display = "flex";
    this.__el.style.flexDirection =
      v === "横向" || v === "row" ? "row" :
      v === "纵向" || v === "column" ? "column" : v;
  }
  get 提交地址() { return this.__el.action; }
  set 提交地址(v) { this.__el.action = v; }
  get 提交方式() { return (this.__el.method || "get").toUpperCase(); }
  set 提交方式(v) { this.__el.method = v; }
  get 链接地址() { return this.__el.href; }
  set 链接地址(v) { this.__el.href = v; }
  get 图片地址() { return this.__el.src; }
  set 图片地址(v) { this.__el.src = v; }
  get 选中() { return this.__el.checked; }
  set 选中(v) { this.__el.checked = !!v; }
}
function __网页尺寸(v) {
  return typeof v === "number" ? v + "px" : v;
}
)JS";

// Gen2 runtime, emitted only when the program uses it, so pages
// written against the previous library stay byte-identical.
const char* kGen2PropsJs = R"JS(Object.defineProperties(__网页组件.prototype, {
  边距: { get() { return this.__el.style.padding; },
    set(v) { this.__el.style.padding = __网页尺寸(v); } },
  CSS样式: { get() { return this.__cssStyle || ""; },
    set(v) {
      const old = String(this.__cssStyle || "").split(/\s+/).filter(Boolean);
      if (old.length) this.__el.classList.remove(...old);
      this.__cssStyle = v;
      const names = String(v || "").split(/\s+/).filter(Boolean);
      if (names.length) this.__el.classList.add(...names);
    } },
  权重: { get() { return Number(this.__el.style.flexGrow || 0); },
    set(v) { this.__el.style.flexGrow = String(v); } },
  纵向布局: { get() { return this.__el.style.flexDirection === "column"; },
    set(v) { this.__el.style.display = "flex";
      this.__el.style.flexDirection = v ? "column" : "row"; } },
  对齐方式: { get() { return this.__对齐方式 || ""; },
    set(v) {
      this.__对齐方式 = v;
      const col = this.__el.style.flexDirection === "column";
      const st = this.__el.style;
      if (v === "居中") { st.justifyContent = "center"; st.alignItems = "center"; }
      else if (v === "水平居中") { if (col) st.alignItems = "center"; else st.justifyContent = "center"; }
      else if (v === "垂直居中") { if (col) st.justifyContent = "center"; else st.alignItems = "center"; }
      else if (v === "起始") st.justifyContent = "flex-start";
      else if (v === "末端") st.justifyContent = "flex-end";
      else if (v === "两端对齐") st.justifyContent = "space-between";
      else if (v === "均匀分布") st.justifyContent = "space-around";
      else if (v === "拉伸") st.alignItems = "stretch";
      else st.justifyContent = v;
    } },
  间距: { get() { return this.__el.style.gap || ""; },
    set(v) { this.__el.style.gap = __网页尺寸(v); } },
  换行: { get() { return this.__el.style.flexWrap === "wrap"; },
    set(v) { this.__el.style.flexWrap = v ? "wrap" : "nowrap"; } },
  数值: { get() { return Number(this.__el.value || 0); },
    set(v) { this.__el.value = v; } },
  最小值: { get() { return Number(this.__el.min || 0); },
    set(v) { this.__el.min = v; } },
  最大值: { get() { return Number(this.__el.max || 0); },
    set(v) { this.__el.max = v; } },
  步长: { get() { return Number(this.__el.step || 0); },
    set(v) { this.__el.step = v; } },
});
__网页组件.prototype.添加CSS样式 = function (样式) {
  const names = String(样式 || "").split(/\s+/).filter(Boolean);
  if (names.length) this.__el.classList.add(...names);
};
__网页组件.prototype.移除CSS样式 = function (样式) {
  const names = String(样式 || "").split(/\s+/).filter(Boolean);
  if (names.length) this.__el.classList.remove(...names);
};
__网页组件.prototype.设置根布局 = function (子) {
  while (this.__el.firstChild) this.__el.removeChild(this.__el.firstChild);
  this.__根子组件 = 子;
  if (子) {
    this.__el.appendChild(子.__el);
    if (子.__挂载) 子.__挂载();
  }
};
__网页组件.prototype.取根布局 = function () {
  return this.__根子组件 || null;
};
__网页组件.prototype.添加到 = function (父) { 父.添加组件(this); };
)JS";

const char* kGen2MountJs = R"JS(__网页组件.prototype.添加组件 = function (子) {
  this.__el.appendChild(子.__el);
  if (子.__挂载) 子.__挂载();
  return 子;
};
)JS";

const char* kSchedulerJs = R"JS(class __异步调度器 {
  constructor() { this.__timers = new Map(); this.__next = 1; }
  static 全局() {
    if (!__异步调度器.__global)
      __异步调度器.__global = new __异步调度器();
    return __异步调度器.__global;
  }
  提交(任务) { return this.延时提交(任务, 0); }
  提交到调度器运行(任务) { return this.提交(任务); }
  延时提交(任务, 毫秒) {
    const id = this.__next++;
    const timer = setTimeout(() => {
      this.__timers.delete(id);
      任务();
    }, 毫秒);
    this.__timers.set(id, { task: 任务, timer, interval: false });
    return id;
  }
  立即提交(任务) {
    const id = this.__next++;
    let cancelled = false;
    this.__timers.set(id, { task: 任务, timer: null, interval: false,
      cancel: () => { cancelled = true; } });
    const run = () => {
      if (cancelled) return;
      this.__timers.delete(id);
      任务();
    };
    if (typeof queueMicrotask === "function") queueMicrotask(run);
    else Promise.resolve().then(run);
    return id;
  }
  定时提交(任务, 间隔毫秒) {
    const id = this.__next++;
    const timer = setInterval(任务, 间隔毫秒);
    this.__timers.set(id, { task: 任务, timer, interval: true });
    return id;
  }
  取消(编号或任务) {
    for (const [id, e] of Array.from(this.__timers)) {
      if (id !== 编号或任务 && e.task !== 编号或任务) continue;
      if (e.interval) clearInterval(e.timer);
      else if (e.timer) clearTimeout(e.timer);
      if (e.cancel) e.cancel();
      this.__timers.delete(id);
    }
  }
  取消全部() {
    for (const id of Array.from(this.__timers.keys())) this.取消(id);
  }
}
)JS";

const char* kIteratorJs = R"JS(class __集合遍历器 {
  constructor(源) {
    this.__items = 源 instanceof Map
      ? Array.from(源.entries()).map(([键, 值]) => ({ 键, 值 }))
      : Array.from(源 ?? []);
    this.__index = 0;
  }
  还有下一个() { return this.__index < this.__items.length; }
  下一个() { return this.__items[this.__index++]; }
}
)JS";

std::string emitMethod(Emitter& em, const ClassModel& model,
                       const TMethodDecl& m) {
    if (m.isOperator)
        fail(m.pos, "operator method '" + m.name +
                        "' is not supported in --web");
    for (const auto& ann : m.annotations) {
        if (ann.name == "静态" || ann.name == "虚拟事件" ||
            ann.name == "虚拟方法" || ann.name == "异步方法")
            continue;
        fail(ann.pos, "annotation @" + ann.name + " on method '" + m.name +
                          "' is not supported in --web");
    }
    bool isStatic = hasAnn(m.annotations, "静态");
    em.curClass = &model;
    em.inStatic = isStatic;
    em.locals.clear();
    em.localTypes.clear();
    std::string params;
    for (size_t i = 0; i < m.params.size(); ++i) {
        if (i) params += ", ";
        params += m.params[i].name;
        em.locals.insert(m.params[i].name);
        if (m.params[i].hasType)
            em.localTypes[m.params[i].name] =
                baseTypeName(m.params[i].type);
        if (m.params[i].hasDefault)
            params += " = " + em.expr(m.params[i].defaultExpr);
    }
    std::string body;
    if (m.bodyKind == TMethodBodyKind::Block) {
        body = em.stmts(m.body, 2);
    } else if (m.bodyKind == TMethodBodyKind::SingleExpr) {
        body = "    return " + em.expr(m.singleExpr) + ";\n";
    } else {
        fail(m.pos, "method '" + m.name +
                        "' body shape (code / placeholder) is not "
                        "supported in --web");
    }
    return std::string("  ") + (isStatic ? "static " : "") +
           (hasAnn(m.annotations, "异步方法") ? "async " : "") + m.name +
           "(" +
           params + ") {\n" + body + "  }\n";
}

} // namespace

std::string emitWebHtml(const TProgram& prog) {
    Emitter em;
    std::vector<const TClassDecl*> userClasses;
    for (const auto& cls : prog.classes) {
        if (isStdlibClass(cls)) continue;
        if (componentTable().count(cls.name) || basicTypes().count(cls.name) ||
            cls.name == "网页" || cls.name == "控制台" ||
            cls.name == "网页工具" || cls.name == "本地存储" ||
            cls.name == "自定义组件" || cls.name == "HTML网页" ||
            cls.name == "异步调度器" || cls.name == "基本工具" ||
            cls.name == "CSS样式" || cls.name == "图片资源" ||
            cls.name == "遍历器" || cls.name == "集合遍历器" ||
            cls.name == "键值表条目" || cls.name == "集合" ||
            cls.name == "哈希表" || cls.name == "JSON")
            fail(cls.pos, "class name '" + cls.name +
                              "' collides with the webpage 基本库");
        if (em.classes.count(cls.name))
            fail(cls.pos, "duplicate class '" + cls.name + "'");
        ClassModel model;
        model.decl = &cls;
        if (cls.hasBase) {
            std::string base = baseTypeName(cls.base);
            if (base == "网页" || base == "HTML网页")
                model.kind = ClassKind::Entry;
            else if (base == "自定义组件")
                model.kind = ClassKind::Custom;
            else if (base == "可视化组件" || base == "组件" ||
                     base == "布局组件" || base == "线性布局" ||
                     base == "弹性布局") {
                model.kind = ClassKind::Visual;
                model.flexBase = base == "布局组件" ||
                                 base == "线性布局" || base == "弹性布局";
            }
        }
        model.isEntry = model.kind == ClassKind::Entry;
        checkIdent(cls.pos, cls.name, "class");
        em.classes[cls.name] = model;
        userClasses.push_back(&cls);
    }
    for (const auto* cls : userClasses) {
        ClassModel& model = em.classes[cls->name];
        if (model.isEntry) {
            if (!em.entryName.empty())
                fail(cls->pos, "multiple entry classes (': 网页'): " +
                                   em.entryName + " and " + cls->name);
            em.entryName = cls->name;
        } else if (cls->hasBase && !em.classes.count(baseTypeName(cls->base)) &&
                   baseTypeName(cls->base) != "对象" &&
                   model.kind == ClassKind::Plain) {
            fail(cls->pos, "base class '" + baseTypeName(cls->base) +
                               "' of '" + cls->name +
                               "' is not supported in --web (entry class "
                               "extends 网页/HTML网页, component classes "
                               "extend 可视化组件/布局组件/线性布局/"
                               "自定义组件, plain classes extend 对象 or "
                               "another user class)");
        }
        for (const auto& ann : cls->annotations)
            fail(ann.pos, "annotation @" + ann.name + " on class '" +
                              cls->name + "' is not supported in --web");
        if (!cls->genericParams.empty())
            fail(cls->pos, "generic class '" + cls->name +
                               "' is not supported in --web");
        for (const auto& member : cls->members) {
            if (member.kind == TMemberKind::Field) {
                std::string type = member.field.hasType
                                       ? baseTypeName(member.field.type)
                                       : "";
                checkIdent(member.pos, member.field.name, "field");
                if (member.field.hasType &&
                    !member.field.type.genericArgs.empty() &&
                    !isWebValueType(type))
                    fail(member.pos, "field '" + member.field.name +
                                         "' generic type '" + type +
                                         "' is not supported in --web");
                if (hasAnn(member.field.annotations, "静态"))
                    model.staticFields.insert(member.field.name);
                model.fieldTypes[member.field.name] = type;
                if (componentTable().count(type))
                    model.componentFields.insert(member.field.name);
            } else if (member.kind == TMemberKind::Method) {
                checkIdent(member.pos, member.method.name, "method");
                if (model.methods.count(member.method.name) &&
                    !member.method.isOperator)
                    fail(member.pos, "method overload '" +
                                         member.method.name + "' in '" +
                                         cls->name +
                                         "' is not supported in --web "
                                         "(JavaScript has no overloads)");
                model.methods.insert(member.method.name);
                if (hasAnn(member.method.annotations, "静态"))
                    model.staticMethods.insert(member.method.name);
            }
        }
    }
    // Inheritance: merge base members (own wins), entry is
    // transitive through user bases, emission is base-first.
    for (const auto* cls : userClasses) {
        ClassModel& model = em.classes[cls->name];
        if (cls->hasBase && em.classes.count(baseTypeName(cls->base)))
            model.baseName = baseTypeName(cls->base);
    }
    {
        std::set<std::string> visiting;
        std::function<void(const std::string&)> merge =
            [&](const std::string& name) {
                if (!visiting.insert(name).second)
                    fail("cyclic class inheritance involving '" + name +
                         "' in --web");
                ClassModel& model = em.classes[name];
                if (!model.baseName.empty()) {
                    merge(model.baseName);
                    const ClassModel& base = em.classes[model.baseName];
                    if (base.isEntry) model.isEntry = true;
                    if (model.kind == ClassKind::Plain &&
                        base.kind != ClassKind::Plain) {
                        model.kind = base.kind;
                        model.isEntry = model.kind == ClassKind::Entry;
                    }
                    if (base.flexBase) model.flexBase = true;
                    for (const auto& kv : base.fieldTypes)
                        model.fieldTypes.emplace(kv.first, kv.second);
                    model.componentFields.insert(
                        base.componentFields.begin(),
                        base.componentFields.end());
                    model.methods.insert(base.methods.begin(),
                                         base.methods.end());
                    model.staticMethods.insert(base.staticMethods.begin(),
                                               base.staticMethods.end());
                    model.staticFields.insert(base.staticFields.begin(),
                                              base.staticFields.end());
                }
                visiting.erase(name);
            };
        for (const auto* cls : userClasses) merge(cls->name);
        // Recompute entry after transitive merge.
        em.entryName.clear();
        for (const auto* cls : userClasses) {
            if (!em.classes[cls->name].isEntry) continue;
            if (!em.entryName.empty() &&
                !em.classes[em.entryName].baseName.empty() &&
                em.classes[cls->name].baseName.empty()) {
                // entry subclass + its base page: subclass is entry
                continue;
            }
            if (!em.entryName.empty() &&
                em.classes[em.entryName].baseName.empty() &&
                !em.classes[cls->name].baseName.empty()) {
                em.entryName = cls->name;
                continue;
            }
            if (!em.entryName.empty())
                fail(cls->pos, "multiple entry classes (': 网页'): " +
                                   em.entryName + " and " + cls->name);
            em.entryName = cls->name;
        }
        // Base-first emission order.
        std::vector<const TClassDecl*> ordered;
        std::set<std::string> emitted;
        std::function<void(const TClassDecl*)> visit =
            [&](const TClassDecl* cls) {
                if (!emitted.insert(cls->name).second) return;
                const std::string& base = em.classes[cls->name].baseName;
                if (!base.empty()) visit(em.classes[base].decl);
                ordered.push_back(cls);
            };
        for (const auto* cls : userClasses) visit(cls);
        userClasses = ordered;
    }
    if (em.entryName.empty())
        fail("no entry class found (expected 类 启动页 : 网页)");

    std::string classJs;
    std::string readyCall; // 创建完毕 invocation for the entry instance

    for (const auto* cls : userClasses) {
        const ClassModel& model = em.classes[cls->name];
        std::string baseName =
            cls->hasBase ? baseTypeName(cls->base) : "";
        bool directVisual = baseName == "可视化组件" ||
                            baseName == "组件" || baseName == "布局组件" ||
                            baseName == "线性布局" || baseName == "弹性布局";
        bool directCustom = baseName == "自定义组件";
        std::string extendsClause;
        if (cls->hasBase && em.classes.count(baseName))
            extendsClause = " extends " + baseName;
        else if (directVisual)
            extendsClause = " extends __网页组件";
        std::string classHeader =
            "class " + cls->name + extendsClause + " {\n";
        std::string staticJs, memberJs, listenerJs, readyHandler;

        // Constructor: component elements first, then field inits,
        // then layout props + DOM attachment (entry class only;
        // component fields elsewhere stay detached until used).
        em.curClass = &model;
        em.inStatic = false;
        em.locals.clear();
        std::string ctor = "  constructor() {\n";
        if (!extendsClause.empty() && !directVisual)
            ctor += "    super();\n";
        if (directVisual) {
            ctor += "    super(document.createElement(\"div\"), \"\", "
                    "\"text\");\n";
            if (model.flexBase)
                ctor += "    this.__el.style.display = \"flex\";\n";
            ctor += "    this.__已挂载 = false;\n";
            ctor += "    this.__待挂载子组件 = [];\n";
        }
        if (directCustom)
            ctor += "    this.__root = null;\n"
                    "    this.__已挂载 = false;\n"
                    "    this.__待挂载子组件 = [];\n";
        std::vector<LayoutItem> layout;
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::Field) continue;
            const TFieldDecl& f = member.field;
            std::string type = f.hasType ? baseTypeName(f.type) : "";
            bool isComponent = componentTable().count(type) != 0;
            auto typeIt = em.classes.find(type);
            bool userComp = typeIt != em.classes.end() &&
                            (typeIt->second.kind == ClassKind::Visual ||
                             typeIt->second.kind == ClassKind::Custom);
            bool userFlex =
                typeIt != em.classes.end() && typeIt->second.flexBase;
            if (hasAnn(f.annotations, "静态") && !isComponent && !userComp)
                continue; // emitted as a JS static field below
            LayoutConfig cfg = layoutOf(f, type, userComp, userFlex);
            if (isComponent) {
                if (f.hasInit)
                    fail(f.pos, "component field '" + f.name +
                                    "' must not have an initializer in --web");
                if (hasAnn(f.annotations, "静态"))
                    fail(f.pos, "component field '" + f.name +
                                    "' must not be @静态 in --web");
                const ComponentInfo& info = componentTable().at(type);
                ctor += "    this." + f.name +
                        " = new __网页组件(document.createElement(" +
                        jsString(info.tag) + "), " +
                        jsString(info.inputType) + ", " +
                        jsString(info.contentKind) + ");\n";
                if (info.flex)
                    ctor += "    this." + f.name +
                            ".__el.style.display = \"flex\";\n";
                layout.push_back({&f, cfg, false});
            } else if (userComp) {
                if (hasAnn(f.annotations, "静态"))
                    fail(f.pos, "component field '" + f.name +
                                    "' must not be @静态 in --web");
                ctor += "    this." + f.name + " = " +
                        (f.hasInit ? em.expr(f.init)
                                   : "new " + type + "()") +
                        ";\n";
                if (cfg.isRoot || !cfg.parent.empty() || !cfg.props.empty())
                    layout.push_back({&f, cfg, true});
            } else {
                if (!cfg.props.empty() || cfg.isRoot || !cfg.parent.empty())
                    fail(f.pos, "@布局配置 on non-component field '" +
                                    f.name + "' (type " + type + ")");
                if (!type.empty() && !basicTypes().count(type) &&
                    !em.classes.count(type) && !isWebValueType(type) &&
                    type != "自定义组件" && type != "HTML网页" &&
                    type != "网页")
                    fail(f.pos, "field '" + f.name + "' type '" + type +
                                    "' is not supported in --web");
                ctor += "    this." + f.name + " = " +
                        (f.hasInit ? em.expr(f.init)
                                   : defaultInitFor(type)) +
                        ";\n";
            }
        }
        if (model.kind != ClassKind::Plain) {
            std::string rootName;
            for (const auto& item : layout)
                if (item.cfg.isRoot && rootName.empty())
                    rootName = item.field->name;
            for (const auto& item : layout) {
                const TFieldDecl& f = *item.field;
                const LayoutConfig& cfg = item.cfg;
                for (const auto& prop : cfg.props)
                    ctor += "    this." + f.name + "." + prop.name + " = " +
                            em.expr(prop.value) + ";\n";
                if (model.kind == ClassKind::Custom && cfg.isRoot) {
                    ctor += "    this.__root = this." + f.name + ";\n";
                    continue;
                }
                std::string parentEl;
                if (!cfg.parent.empty()) {
                    bool parentOk = model.componentFields.count(cfg.parent);
                    if (!parentOk) {
                        auto pf = model.fieldTypes.find(cfg.parent);
                        if (pf != model.fieldTypes.end()) {
                            auto pc = em.classes.find(pf->second);
                            parentOk = pc != em.classes.end() &&
                                       (pc->second.kind ==
                                            ClassKind::Visual ||
                                        pc->second.kind ==
                                            ClassKind::Custom);
                        }
                    }
                    if (!parentOk)
                        fail(f.pos, "父布局 '" + cfg.parent + "' of '" +
                                        f.name +
                                        "' is not a component field");
                    if (cfg.parent == f.name)
                        fail(f.pos, "父布局 of '" + f.name + "' is itself");
                    parentEl = "this." + cfg.parent + ".__el";
                } else if (model.kind == ClassKind::Entry) {
                    if (!cfg.isRoot && !rootName.empty() &&
                        rootName != f.name)
                        parentEl = "this." + rootName + ".__el";
                    else
                        parentEl = "document.body";
                } else if (model.kind == ClassKind::Visual) {
                    if (!cfg.isRoot && !rootName.empty() &&
                        rootName != f.name)
                        parentEl = "this." + rootName + ".__el";
                    else
                        parentEl = "this.__el";
                } else { // Custom: attach under root field if any
                    if (!rootName.empty() && rootName != f.name)
                        parentEl = "this." + rootName + ".__el";
                }
                if (parentEl.empty()) continue; // detached until mounted
                ctor += "    " + parentEl + ".appendChild(this." + f.name +
                        ".__el);\n";
                if (item.userComp) {
                    if (model.kind == ClassKind::Entry)
                        ctor += "    if (this." + f.name +
                                ".__挂载) this." + f.name +
                                ".__挂载();\n";
                    else
                        ctor += "    this.__待挂载子组件.push(this." +
                                f.name + ");\n";
                }
            }
        } else {
            for (const auto& item : layout)
                if (item.cfg.isRoot || !item.cfg.parent.empty() ||
                    !item.cfg.props.empty())
                    fail(item.field->pos,
                         "@布局配置 is only supported on entry "
                         "（: 网页）, 可视化组件 and 自定义组件 "
                         "classes in --web");
        }
        // ctor stays open: listener registration and the 创建完毕
        // callback are appended after members are known.
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::Field) continue;
            const TFieldDecl& f = member.field;
            if (!hasAnn(f.annotations, "静态")) continue;
            std::string type = f.hasType ? baseTypeName(f.type) : "";
            if (componentTable().count(type))
                fail(f.pos, "component field '" + f.name +
                                "' must not be @静态 in --web");
            em.curClass = &model;
            em.inStatic = true;
            em.locals.clear();
            staticJs += "  static " + f.name + " = " +
                  (f.hasInit ? em.expr(f.init) : std::string("null")) +
                  ";\n";
        }

        // Members: methods, properties, event blocks (entry only).
        for (const auto& member : cls->members) {
            switch (member.kind) {
            case TMemberKind::Field:
                break;
            case TMemberKind::Method:
                memberJs += emitMethod(em, model, member.method);
                break;
            case TMemberKind::Property: {
                const TPropertyDecl& p = member.property;
                for (const auto& ann : p.annotations)
                    fail(ann.pos, "annotation @" + ann.name +
                                      " on property '" + p.name +
                                      "' is not supported in --web");
                em.curClass = &model;
                em.inStatic = false;
                em.locals.clear();
                em.localTypes.clear();
                std::string params;
                for (size_t i = 0; i < p.params.size(); ++i) {
                    if (i) params += ", ";
                    params += p.params[i].name;
                    em.locals.insert(p.params[i].name);
                    if (p.params[i].hasType)
                        em.localTypes[p.params[i].name] =
                            baseTypeName(p.params[i].type);
                }
                memberJs += std::string("  ") +
                      (p.kind == TPropertyKind::Read ? "get " : "set ") +
                      p.name + "(" + params + ") {\n" +
                      em.stmts(p.body, 2) + "  }\n";
                break;
            }
            case TMemberKind::EventDecl:
                fail(member.pos, "定义事件 '" + member.eventDecl.name +
                                     "' in user class '" + cls->name +
                                     "' is not supported in --web");
            case TMemberKind::CodeBlock:
                fail(member.pos, "@code block in class '" + cls->name +
                                     "' is not supported in --web");
            case TMemberKind::EventBlock: {
                const TEventBlock& ev = member.eventBlock;
                if (model.kind == ClassKind::Plain)
                    fail(member.pos, "事件 block in plain class '" +
                                         cls->name +
                                         "' is not supported in --web "
                                         "(entry, 可视化组件 or "
                                         "自定义组件 classes only)");
                for (const auto& ann : ev.annotations)
                    fail(ann.pos, "annotation @" + ann.name +
                                      " on an event block is not supported "
                                      "in --web");
                std::string target;
                if (ev.target && ev.target->kind == TExprKind::Name)
                    target = ev.target->name;
                else if (ev.target && ev.target->kind == TExprKind::This)
                    target = cls->name;
                else
                    fail(member.pos, "event target shape is not supported "
                                     "in --web (component field or the "
                                     "entry class name)");
                em.curClass = &model;
                em.inStatic = false;
                em.locals.clear();
                em.localTypes.clear();
                std::string params;
                for (size_t i = 0; i < ev.params.size(); ++i) {
                    if (i) params += ", ";
                    params += ev.params[i].name;
                    em.locals.insert(ev.params[i].name);
                    if (ev.params[i].hasType)
                        em.localTypes[ev.params[i].name] =
                            baseTypeName(ev.params[i].type);
                }
                std::string handler = "__事件_" + target + "_" + ev.eventName;
                {
                    std::string key = cls->name + "/" + handler;
                    if (em.seenHandlers.count(key))
                        fail(member.pos, "duplicate event handler for '" +
                                             target + ":" + ev.eventName +
                                             "' in --web");
                    em.seenHandlers.insert(key);
                }
                memberJs += "  " + handler + "(" + params + ") {\n" +
                            em.stmts(ev.body, 2) + "  }\n";
                if (target == cls->name) {
                    if (ev.eventName != "创建完毕")
                        fail(member.pos, "entry event '" + ev.eventName +
                                             "' is not supported in --web "
                                             "(创建完毕 only)");
                    if (model.isEntry) {
                        if (!readyCall.empty() &&
                            readyCall.find("addEventListener") ==
                                std::string::npos)
                            fail(member.pos,
                                 "duplicate 创建完毕 event block");
                        readyCall += "__page." + handler + "();\n";
                    } else {
                        readyHandler = handler;
                    }
                } else {
                    bool targetOk = model.componentFields.count(target);
                    if (!targetOk) {
                        auto tf = model.fieldTypes.find(target);
                        if (tf != model.fieldTypes.end()) {
                            auto tc = em.classes.find(tf->second);
                            targetOk = tc != em.classes.end() &&
                                       (tc->second.kind ==
                                            ClassKind::Visual ||
                                        tc->second.kind ==
                                            ClassKind::Custom);
                        }
                    }
                    if (!targetOk)
                        fail(member.pos, "event target '" + target +
                                             "' is not a component field");
                    static const std::map<std::string, std::string> domEvents =
                        {{"被单击", "click"}, {"单击", "click"},
                         {"双击", "dblclick"}, {"提交", "submit"},
                         {"改变", "change"}, {"输入", "input"},
                         {"获得焦点", "focus"}, {"失去焦点", "blur"},
                         {"鼠标移入", "mouseenter"},
                         {"鼠标移出", "mouseleave"},
                         {"按键按下", "keydown"},
                         {"按键松开", "keyup"}};
                    auto it = domEvents.find(ev.eventName);
                    if (it == domEvents.end())
                        fail(member.pos, "component event '" + ev.eventName +
                                             "' is not supported in --web "
                                             "（被单击/单击/提交/改变/输入/"
                                             "获得焦点/失去焦点）");
                    if (model.isEntry) {
                        // Listener registration goes to the driver.
                        readyCall += "__page." + target +
                                     ".__el.addEventListener(" +
                                     jsString(it->second) +
                                     ", (e) => { " +
                                     (ev.eventName == "提交"
                                          ? std::string(
                                                "e.preventDefault(); ")
                                          : std::string()) +
                                     "__page." + handler + "(e); });\n";
                    } else {
                        listenerJs += "    this." + target +
                                      ".__el.addEventListener(" +
                                      jsString(it->second) +
                                      ", (e) => { " +
                                      (ev.eventName == "提交"
                                           ? std::string(
                                                 "e.preventDefault(); ")
                                           : std::string()) +
                                      "this." + handler + "(e); });\n";
                    }
                }
                break;
            }
            }
        }
        if (model.kind == ClassKind::Visual ||
            model.kind == ClassKind::Custom) {
            ctor += listenerJs;
            bool hasReadyMethod = model.methods.count("创建完毕") != 0;
            if (hasReadyMethod || !readyHandler.empty()) {
                ctor += "    this.__创建完毕回调 = () => {\n";
                if (hasReadyMethod)
                    ctor += "      if (typeof this.创建完毕 === "
                            "\"function\") this.创建完毕();\n";
                if (!readyHandler.empty())
                    ctor += "      this." + readyHandler + "();\n";
                ctor += "    };\n";
                // A custom component without a root-layout field
                // sets its root inside 创建完毕 (sample onInit
                // shape), so it must run at construction, before
                // mounting needs the root element.
                bool hasRootField = false;
                for (const auto& item : layout)
                    if (item.cfg.isRoot) hasRootField = true;
                if (model.kind == ClassKind::Custom && !hasRootField)
                    ctor += "    this.__创建完毕已调用 = true;\n"
                            "    this.__创建完毕回调();\n";
            }
        }
        ctor += "  }\n";
        std::string injected;
        {
            std::set<std::string> ownMethods;
            for (const auto& member : cls->members)
                if (member.kind == TMemberKind::Method)
                    ownMethods.insert(member.method.name);
            if (directCustom) {
                if (!ownMethods.count("设置根布局"))
                    injected += "  设置根布局(根) { this.__root = 根; }\n";
                if (!ownMethods.count("取根布局"))
                    injected +=
                        "  取根布局() { return this.__root; }\n";
                if (!ownMethods.count("添加到"))
                    injected +=
                        "  添加到(父) { 父.添加组件(this); }\n";
                injected +=
                    "  get __el() { if (!this.__root) throw new "
                    "Error(\"自定义组件未设置根布局\"); return "
                    "this.__root.__el; }\n";
                if (!ownMethods.count("__挂载"))
                    injected +=
                        "  __挂载() { if (this.__已挂载) return; "
                        "this.__已挂载 = true; if (this.__root && "
                        "this.__root.__挂载) this.__root.__挂载(); "
                        "for (const 子 of this.__待挂载子组件 || []) "
                        "if (子.__挂载) 子.__挂载(); "
                        "this.__待挂载子组件 = []; "
                        "if (this.__创建完毕回调 && "
                        "!this.__创建完毕已调用) { "
                        "this.__创建完毕已调用 = true; "
                        "this.__创建完毕回调(); } }\n";
            } else if (directVisual && !ownMethods.count("__挂载")) {
                injected +=
                    "  __挂载() { if (this.__已挂载) return; "
                    "this.__已挂载 = true; "
                    "for (const 子 of this.__待挂载子组件 || []) "
                    "if (子.__挂载) 子.__挂载(); "
                    "this.__待挂载子组件 = []; "
                    "if (this.__创建完毕回调 && "
                    "!this.__创建完毕已调用) { "
                    "this.__创建完毕已调用 = true; "
                    "this.__创建完毕回调(); } }\n";
            }
        }
        classJs += classHeader + ctor + staticJs + memberJs + injected +
                   "}\n";
    }

    classJs += "const __page = new " + em.entryName + "();\n";
    // Listeners first, 创建完毕 last: readyCall was built in member
    // order with 创建完毕 possibly before click registrations, so
    // split: registrations were appended after; re-emit in order is
    // fine because 创建完毕 semantics only need DOM built (done in
    // constructor) — but a 创建完毕 handler that clicks a button
    // needs listeners live, so registrations must come first.
    {
        std::string registrations, ready;
        size_t pos = 0;
        while (pos < readyCall.size()) {
            size_t nl = readyCall.find('\n', pos);
            std::string line = readyCall.substr(pos, nl - pos + 1);
            if (line.find("addEventListener") != std::string::npos)
                registrations += line;
            else
                ready += line;
            pos = nl + 1;
        }
        classJs += registrations;
        // A 创建完毕 method override also runs (before the event
        // block handler when both are defined).
        const ClassModel& entry = em.classes[em.entryName];
        if (entry.methods.count("创建完毕"))
            ready = "__page.创建完毕();\n" + ready;
        classJs += ready;
    }

    // Assemble: gen2 runtime chunks only when used, so pages
    // against the previous library stay byte-identical.
    std::string js = "\"use strict\";\n";
    js += kWrapperJs;
    {
        static const char* markers[] = {
            "边距", "CSS样式", "权重", "纵向布局", "对齐方式",
            "间距", "换行", "数值", "最小值", "最大值", "步长",
            "添加CSS样式", "移除CSS样式", "设置根布局", "取根布局",
            "添加到",
        };
        bool needProps = false;
        for (const char* m : markers)
            if (classJs.find(m) != std::string::npos) needProps = true;
        if (needProps) js += kGen2PropsJs;
        if (classJs.find("__挂载") != std::string::npos)
            js += kGen2MountJs;
        if (classJs.find("__异步调度器") != std::string::npos)
            js += kSchedulerJs;
        if (classJs.find("__集合遍历器") != std::string::npos)
            js += kIteratorJs;
    }
    js += classJs;

    std::string html = "<!DOCTYPE html>\n<html lang=\"zh-CN\">\n<head>\n"
                       "<meta charset=\"utf-8\">\n"
                       "<meta name=\"viewport\" content=\"width=device-width, "
                       "initial-scale=1\">\n<title>" +
                       htmlEscape(em.entryName) +
                       "</title>\n<style>body{margin:0;font-family:"
                       "sans-serif}</style>\n</head>\n<body>\n<script>\n" +
                       js + "</script>\n</body>\n</html>\n";
    return html;
}

} // namespace aster
