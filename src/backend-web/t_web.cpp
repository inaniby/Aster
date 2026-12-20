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
    };
    return props;
}

bool propAllowed(const std::string& type, const std::string& prop) {
    if (baseProps().count(prop)) return true;
    auto it = componentTable().find(type);
    if (it == componentTable().end()) return false;
    if (prop == "布局方向") return it->second.flex;
    if (prop == "提交地址" || prop == "提交方式") return it->second.form;
    if (prop == "链接地址") return type == "超链接";
    if (prop == "图片地址") return type == "图片框";
    if (prop == "选中")
        return std::string(it->second.inputType) == "radio" ||
               std::string(it->second.inputType) == "checkbox";
    return false;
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

struct HandlerInfo {
    std::string target; // field/local name, "" = self (bare form)
    std::string eventName;
    std::string methodName; // __事件_<target>_<event>
    int paramCount = 0;
    TNodePos pos;
};

struct ClassModel {
    const TClassDecl* decl = nullptr;
    bool isEntry = false;
    std::map<std::string, std::string> fieldTypes; // name -> type name
    std::set<std::string> componentFields;
    std::set<std::string> methods;
    std::set<std::string> staticMethods;
    std::set<std::string> staticFields;
    std::set<std::string> properties;
    // 定义事件 name -> declared parameter count.
    std::map<std::string, int> events;
    std::vector<HandlerInfo> handlers; // 事件 blocks of this class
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
    // Static type name of a receiver expression when known
    // (local/field/本对象/创建/field chain); "" when unknown.
    std::string receiverType(const TExprPtr& e);
    bool isDomHandler(const HandlerInfo& h) const;
    std::string subscribeStmt(const TStmtPtr& s, int indent,
                              bool unsubscribe);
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

std::string Emitter::receiverType(const TExprPtr& e) {
    if (!e) return "";
    switch (e->kind) {
    case TExprKind::This:
        return curClass ? curClass->decl->name : "";
    case TExprKind::Name: {
        auto lt = localTypes.find(e->name);
        if (lt != localTypes.end() && locals.count(e->name))
            return lt->second;
        if (curClass) {
            auto ft = curClass->fieldTypes.find(e->name);
            if (ft != curClass->fieldTypes.end()) return ft->second;
        }
        return "";
    }
    case TExprKind::Field: {
        std::string recv = receiverType(e->object);
        auto it = classes.find(recv);
        if (it == classes.end()) return "";
        auto ft = it->second.fieldTypes.find(e->name);
        return ft == it->second.fieldTypes.end() ? "" : ft->second;
    }
    case TExprKind::Create:
        return baseTypeName(e->type);
    default:
        return "";
    }
}

bool Emitter::isDomHandler(const HandlerInfo& h) const {
    if (!curClass) return false;
    if (curClass->componentFields.count(h.target)) return true;
    return (h.target.empty() || h.target == curClass->decl->name) &&
           h.eventName == "创建完毕" && curClass->isEntry;
}

// 订阅事件 / 取消订阅事件 statement: register (or remove) this
// class's 事件 handlers for the named target. DOM component
// handlers and 创建完毕 subscribe automatically and are skipped.
std::string Emitter::subscribeStmt(const TStmtPtr& s, int indent,
                                   bool unsubscribe) {
    std::string p = pad(indent);
    const char* verb = unsubscribe ? "取消订阅事件" : "订阅事件";
    if (!curClass)
        fail(s->pos, std::string(verb) + " outside a class in --web");
    std::vector<const HandlerInfo*> selected;
    std::string targetExpr;
    std::string targetType;
    if (s->subscribeTargets.empty()) {
        for (const auto& h : curClass->handlers)
            if (!isDomHandler(h)) selected.push_back(&h);
        if (selected.empty()) {
            if (curClass->handlers.empty())
                fail(s->pos, std::string(verb) +
                                 "() but class '" + curClass->decl->name +
                                 "' declares no 事件 handler");
            return ""; // only auto-subscribed DOM/创建完毕 handlers
        }
    } else {
        const std::string& target = s->subscribeTargets[0];
        for (const auto& h : curClass->handlers)
            if (h.target == target) selected.push_back(&h);
        if (selected.empty())
            fail(s->pos, std::string(verb) + " " + target +
                             ": no 事件 " + target +
                             ":... handler in class '" +
                             curClass->decl->name + "'");
        if (target == "本对象" || target == curClass->decl->name) {
            targetExpr = "this";
            targetType = curClass->decl->name;
        } else if (locals.count(target)) {
            targetExpr = target;
            auto lt = localTypes.find(target);
            targetType = lt == localTypes.end() ? "" : lt->second;
        } else if (curClass->fieldTypes.count(target)) {
            if (curClass->componentFields.count(target))
                fail(s->pos, std::string(verb) + " " + target +
                                 ": component events subscribe "
                                 "automatically in --web");
            targetExpr = curClass->staticFields.count(target)
                             ? curClass->decl->name + "." + target
                             : "this." + target;
            targetType = curClass->fieldTypes.at(target);
        } else {
            fail(s->pos, std::string(verb) + " target '" + target +
                             "' is not a local variable or field");
        }
    }
    std::string out;
    for (const HandlerInfo* h : selected) {
        std::string recv = targetExpr;
        std::string recvType = targetType;
        if (s->subscribeTargets.empty()) {
            if (h->target.empty() ||
                h->target == curClass->decl->name) {
                recv = "this";
                recvType = curClass->decl->name;
            } else if (curClass->fieldTypes.count(h->target)) {
                recv = "this." + h->target;
                recvType = curClass->fieldTypes.at(h->target);
            } else {
                fail(h->pos, std::string(verb) +
                                 "() cannot resolve handler target '" +
                                 h->target +
                                 "' (not a field; use " + verb + " " +
                                 h->target + " where that variable "
                                 "is in scope)");
            }
        }
        auto cls = classes.find(recvType);
        if (cls != classes.end()) {
            auto ev = cls->second.events.find(h->eventName);
            if (ev == cls->second.events.end())
                fail(h->pos, "event '" + h->eventName +
                                 "' is not declared （定义事件） in '" +
                                 recvType + "'");
            if (ev->second != h->paramCount)
                fail(h->pos, "handler for event '" + h->eventName +
                                 "' takes " +
                                 std::to_string(h->paramCount) +
                                 " parameters but its 定义事件 in '" +
                                 recvType + "' declares " +
                                 std::to_string(ev->second));
        }
        std::string callback = "(this.__回调_" + h->methodName +
                               " ?" "?= (...__参数) => this." +
                               h->methodName + "(...__参数))";
        out += p + (unsubscribe ? "__事件取消(" : "__事件订阅(") + recv +
               ", " + jsString(h->eventName) + ", " + callback + ");\n";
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
        if (curClass && curClass->staticFields.count(e->name))
            return curClass->decl->name + "." + e->name;
        if (curClass && curClass->fieldTypes.count(e->name)) {
            if (inStatic)
                fail(e->pos, "instance field '" + e->name +
                                 "' used from a @静态 method");
            return "this." + e->name;
        }
        if (curClass && (curClass->methods.count(e->name) ||
                         curClass->events.count(e->name))) {
            // Method/event reference as a value: bound closure.
            if (curClass->staticMethods.count(e->name))
                return "((...__参数) => " + curClass->decl->name + "." +
                       e->name + "(...__参数))";
            if (inStatic)
                fail(e->pos, "instance method '" + e->name +
                                 "' referenced from a @静态 method");
            return "((...__参数) => this." + e->name + "(...__参数))";
        }
        if (classes.count(e->name)) return e->name;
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
        if (e->object->kind == TExprKind::Name &&
            e->object->name == "控制台")
            fail(e->pos, "控制台." + e->name + " is a method; call it");
        if (e->name == "异常信息" && receiverType(e->object) == "异常")
            return "__异常信息(" + expr(e->object) + ")";
        {
            std::string recvType = receiverType(e->object);
            auto cls = classes.find(recvType);
            if (cls != classes.end() &&
                !cls->second.fieldTypes.count(e->name) &&
                !cls->second.properties.count(e->name) &&
                (cls->second.methods.count(e->name) ||
                 cls->second.events.count(e->name))) {
                if (e->object->kind != TExprKind::Name &&
                    e->object->kind != TExprKind::Field &&
                    e->object->kind != TExprKind::This)
                    fail(e->pos, "method reference '" + e->name +
                                     "' needs a variable/field receiver "
                                     "in --web");
                return "((...__参数) => " + expr(e->object) + "." +
                       e->name + "(...__参数))";
            }
            if (e->object->kind == TExprKind::Name &&
                classes.count(e->object->name) &&
                classes[e->object->name].staticMethods.count(e->name))
                return "((...__参数) => " + e->object->name + "." +
                       e->name + "(...__参数))";
        }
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
            if (locals.count(n))
                return n + "(" + args(e->args, e->pos) + ")";
            if (curClass && curClass->events.count(n)) {
                if (inStatic)
                    fail(e->pos, "event '" + n +
                                     "' triggered from a @静态 method");
                return "this." + n + "(" + args(e->args, e->pos) + ")";
            }
            if (curClass && curClass->fieldTypes.count(n) &&
                curClass->fieldTypes.at(n) == "闭包") {
                if (inStatic)
                    fail(e->pos, "closure field '" + n +
                                     "' called from a @静态 method");
                return "this." + n + "(" + args(e->args, e->pos) + ")";
            }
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
            std::string recvType = componentFieldType(*this, recv);
            if (!recvType.empty()) {
                if (callee->name == "单击" || callee->name == "被单击")
                    return expr(recv) + ".__el.click()";
                if (callee->name == "添加组件" ||
                    callee->name == "移除组件" ||
                    callee->name == "获得焦点" ||
                    callee->name == "失去焦点")
                    return expr(recv) + "." + callee->name + "(" +
                           args(e->args, e->pos) + ")";
                fail(e->pos, "component method '" + callee->name +
                                 "' is not supported in --web");
            }
            if (callee->name == "添加事件监听" ||
                callee->name == "移除事件监听") {
                std::string recvType = receiverType(recv);
                auto cls = classes.find(recvType);
                bool ownMethod = cls != classes.end() &&
                                 cls->second.methods.count(callee->name);
                if (!ownMethod) {
                    if (e->args.size() != 2 || e->args[0].isHole ||
                        e->args[1].isHole)
                        fail(e->pos, callee->name +
                                         "（事件名， 回调） takes 2 arguments");
                    if (cls != classes.end() &&
                        e->args[0].expr->kind == TExprKind::Literal &&
                        !cls->second.events.count(
                            e->args[0].expr->literalValue))
                        fail(e->pos, "event '" +
                                         e->args[0].expr->literalValue +
                                         "' is not declared （定义事件） in '" +
                                         recvType + "'");
                    return std::string(callee->name == "添加事件监听"
                                           ? "__事件订阅("
                                           : "__事件取消(") +
                           expr(recv) + ", " + expr(e->args[0].expr) +
                           ", " + expr(e->args[1].expr) + ")";
                }
            }
            if (callee->name == "取异常信息") {
                std::string recvType = receiverType(recv);
                auto cls = classes.find(recvType);
                if (cls == classes.end() ||
                    !cls->second.methods.count("取异常信息")) {
                    if (!e->args.empty())
                        fail(e->pos, "取异常信息() takes no arguments");
                    return "__异常信息(" + expr(recv) + ")";
                }
            }
            // Basic-type members (原版 对象.到文本 / 文本.取文本长度
            // plus the scalar conversions the other libraries have):
            // lower at the call site so values never need wrappers.
            {
                const std::string& m = callee->name;
                std::string r = expr(recv);
                std::string a = args(e->args, e->pos);
                if (m == "到文本")
                    return receiverType(recv) == "异常"
                               ? "__异常信息(" + r + ")"
                               : "String(" + r + ")";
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
        if (type == "异常") {
            if (e->args.size() > 1)
                fail(e->pos, "创建 异常（信息） takes at most 1 argument");
            return "new Error(" + args(e->args, e->pos) + ")";
        }
        if (type == "闭包")
            fail(e->pos, "创建 闭包 is not supported; write an "
                         "anonymous 方法(...) ... 结束 方法 instead");
        if (type == "集合") return "[]";
        if (type == "哈希表") return "new Map()";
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
    case TExprKind::Closure: {
        std::set<std::string> savedLocals = locals;
        std::map<std::string, std::string> savedTypes = localTypes;
        std::string params;
        for (size_t i = 0; i < e->closureParams.size(); ++i) {
            const TParam& param = e->closureParams[i];
            checkIdent(param.pos, param.name, "parameter");
            if (i) params += ", ";
            params += param.name;
            locals.insert(param.name);
            if (param.hasType)
                localTypes[param.name] = baseTypeName(param.type);
            if (param.hasDefault)
                params += " = " + expr(param.defaultExpr);
        }
        std::string body = stmts(e->closureBody, 1);
        locals = savedLocals;
        localTypes = savedTypes;
        return "((" + params + ") => {\n" + body + "})";
    }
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
            type != "网页" && type != "集合" && type != "哈希表" &&
            type != "任务" && type != "变体型" && type != "闭包" &&
            type != "异常")
            fail(s->pos, "local variable type '" + type +
                             "' is not supported in --web");
        std::string init = f.hasInit ? expr(f.init)
                                     : (type == "集合" ? "[]"
                                        : type == "哈希表" ? "new Map()"
                                                           : "null");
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
    case TStmtKind::EventBlock: {
        // Local event block: subscribes immediately, capturing
        // enclosing locals (closure semantics).
        const TEventBlock& ev = *s->eventBlock;
        for (const auto& ann : ev.annotations)
            fail(ann.pos, "annotation @" + ann.name +
                              " on an event block is not supported "
                              "in --web");
        std::string targetExpr;
        std::string targetType;
        bool dom = false;
        std::string domName;
        if (!ev.target) {
            if (!curClass || !curClass->events.count(ev.eventName))
                fail(s->pos, "local event '" + ev.eventName +
                                 "' is not declared （定义事件） in '" +
                                 (curClass ? curClass->decl->name
                                           : std::string("?")) +
                                 "'");
            targetExpr = "this";
            targetType = curClass->decl->name;
        } else {
            if (ev.target->kind != TExprKind::Name &&
                ev.target->kind != TExprKind::Field &&
                ev.target->kind != TExprKind::This)
                fail(s->pos, "local event target shape is not "
                             "supported in --web (variable or field)");
            if (ev.target->kind == TExprKind::Name &&
                classes.count(ev.target->name) &&
                !locals.count(ev.target->name) &&
                !(curClass &&
                  curClass->fieldTypes.count(ev.target->name)))
                fail(s->pos, "local event target '" + ev.target->name +
                                 "' is a class name; subscribe to an "
                                 "instance variable or 本对象");
            targetType = receiverType(ev.target);
            std::string compType = componentFieldType(*this, ev.target);
            static const std::map<std::string, std::string> domEvents =
                {{"被单击", "click"}, {"单击", "click"},
                 {"双击", "dblclick"}, {"提交", "submit"},
                 {"改变", "change"}, {"输入", "input"},
                 {"获得焦点", "focus"}, {"失去焦点", "blur"},
                 {"鼠标移入", "mouseenter"},
                 {"鼠标移出", "mouseleave"},
                 {"按键按下", "keydown"}, {"按键松开", "keyup"}};
            auto dit = domEvents.find(ev.eventName);
            if (!compType.empty() && dit != domEvents.end()) {
                dom = true;
                domName = dit->second;
            } else {
                auto cls = classes.find(targetType);
                if (cls != classes.end()) {
                    auto eit = cls->second.events.find(ev.eventName);
                    if (eit == cls->second.events.end())
                        fail(s->pos, "event '" + ev.eventName +
                                         "' is not declared （定义事件） in '" +
                                         targetType + "'");
                    if (eit->second !=
                        static_cast<int>(ev.params.size()))
                        fail(s->pos, "handler for event '" +
                                         ev.eventName + "' parameter "
                                         "count does not match its 定义事件");
                } else if (!compType.empty()) {
                    fail(s->pos, "component event '" + ev.eventName +
                                     "' is not supported in --web");
                }
            }
            targetExpr = expr(ev.target);
        }
        std::set<std::string> savedLocals = locals;
        std::map<std::string, std::string> savedTypes = localTypes;
        std::string params;
        for (size_t i = 0; i < ev.params.size(); ++i) {
            if (i) params += ", ";
            params += ev.params[i].name;
            locals.insert(ev.params[i].name);
            if (ev.params[i].hasType)
                localTypes[ev.params[i].name] =
                    baseTypeName(ev.params[i].type);
        }
        std::string body = stmts(ev.body, indent + 1);
        locals = savedLocals;
        localTypes = savedTypes;
        if (dom) {
            std::string prevent;
            if (ev.eventName == "提交")
                prevent = pad(indent + 1) +
                          (ev.params.empty()
                               ? "__事件对象.preventDefault();\n"
                               : ev.params[0].name +
                                     ".preventDefault();\n");
            if (ev.params.empty() && ev.eventName == "提交")
                params = "__事件对象";
            return p + targetExpr + ".__el.addEventListener(" +
                   jsString(domName) + ", (" + params + ") => {\n" +
                   prevent + body + p + "});\n";
        }
        return p + "__事件订阅(" + targetExpr + ", " +
               jsString(ev.eventName) + ", (" + params + ") => {\n" +
               body + p + "});\n";
    }
    case TStmtKind::CodeBlock:
    case TStmtKind::CodeStmt:
        fail(s->pos, "@code / code is not supported in --web");
    case TStmtKind::SubscribeEvent:
        return subscribeStmt(s, indent, false);
    case TStmtKind::UnsubscribeEvent:
        return subscribeStmt(s, indent, true);
    case TStmtKind::Throw:
        return p + "throw __抛出值(" + expr(s->expr) + ");\n";
    case TStmtKind::Try: {
        std::string out = p + "try {\n" + stmts(s->body, indent + 1) +
                          p + "}";
        if (s->hasCatch) {
            std::string catchType =
                s->catchHasType ? baseTypeName(s->catchType) : "异常";
            if (catchType != "异常" && catchType != "对象")
                fail(s->pos, "捕获 variable type '" + catchType +
                                 "' is not supported in --web "
                                 "（异常 or 对象 only; JavaScript "
                                 "catches every thrown value)");
            checkIdent(s->pos, s->catchName, "variable");
            std::set<std::string> savedLocals = locals;
            std::map<std::string, std::string> savedTypes = localTypes;
            locals.insert(s->catchName);
            localTypes[s->catchName] = "异常";
            std::string body = stmts(s->catchBody, indent + 1);
            locals = savedLocals;
            localTypes = savedTypes;
            out += " catch (" + s->catchName + ") {\n" + body + p + "}";
        }
        if (s->hasFinally)
            out += " finally {\n" + stmts(s->finallyBody, indent + 1) +
                   p + "}";
        return out + "\n";
    }
    }
    fail(s->pos, "statement shape is not supported in --web subset");
}

// Layout config of one component field.
struct LayoutConfig {
    bool isRoot = false;
    std::string parent; // component field name, "" = none
    std::vector<TTableEntry> props;
};

LayoutConfig layoutOf(const TFieldDecl& field, const std::string& type) {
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
            if (!propAllowed(type, e.name))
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
// User-class events （定义事件/订阅事件）: per-instance registry.
// Subscribing the same callback twice is a no-op; triggering
// returns the last handler's result (null when none).
function __事件订阅(目标, 名, 回调) {
  if (!目标 || typeof 目标 !== "object")
    throw new Error("订阅事件目标为空: " + 名);
  const 表 = 目标.__事件表 ?? (目标.__事件表 = {});
  const 列 = 表[名] ?? (表[名] = []);
  if (!列.includes(回调)) 列.push(回调);
  return 回调;
}
function __事件取消(目标, 名, 回调) {
  const 列 = 目标 && 目标.__事件表 && 目标.__事件表[名];
  if (!列) return;
  const i = 列.indexOf(回调);
  if (i >= 0) 列.splice(i, 1);
}
function __事件触发(目标, 名, 参数) {
  const 列 = 目标.__事件表 && 目标.__事件表[名];
  let 结果 = null;
  if (列) for (const 回调 of [...列]) 结果 = 回调(...参数);
  return 结果;
}
// 抛出/捕获： text becomes Error(message), an Error passes
// through, anything else keeps its value on 原始值.
function __抛出值(值) {
  if (值 instanceof Error) return 值;
  const 错误 = new Error(typeof 值 === "string" ? 值 : String(值));
  错误.原始值 = 值;
  return 错误;
}
function __异常信息(值) {
  return 值 instanceof Error ? 值.message : String(值);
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
            cls.name == "异常" || cls.name == "闭包")
            fail(cls.pos, "class name '" + cls.name +
                              "' collides with the webpage 基本库");
        if (em.classes.count(cls.name))
            fail(cls.pos, "duplicate class '" + cls.name + "'");
        ClassModel model;
        model.decl = &cls;
        model.isEntry = cls.hasBase && baseTypeName(cls.base) == "网页";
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
                   baseTypeName(cls->base) != "对象") {
            fail(cls->pos, "base class '" + baseTypeName(cls->base) +
                               "' of '" + cls->name +
                               "' is not supported in --web (entry class "
                               "extends 网页, plain classes extend 对象 or "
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
                    type != "集合" && type != "哈希表" && type != "任务")
                    fail(member.pos, "field '" + member.field.name +
                                         "' generic type '" + type +
                                         "' is not supported in --web");
                if (hasAnn(member.field.annotations, "静态"))
                    model.staticFields.insert(member.field.name);
                model.fieldTypes[member.field.name] = type;
                if (componentTable().count(type))
                    model.componentFields.insert(member.field.name);
            } else if (member.kind == TMemberKind::Property) {
                model.properties.insert(member.property.name);
            } else if (member.kind == TMemberKind::EventDecl) {
                const TEventDecl& ev = member.eventDecl;
                checkIdent(member.pos, ev.name, "event");
                if (model.events.count(ev.name))
                    fail(member.pos, "duplicate 定义事件 '" + ev.name +
                                         "' in '" + cls->name + "'");
                model.events[ev.name] =
                    static_cast<int>(ev.params.size());
            } else if (member.kind == TMemberKind::EventBlock) {
                const TEventBlock& ev = member.eventBlock;
                HandlerInfo h;
                if (ev.target &&
                    ev.target->kind == TExprKind::Name)
                    h.target = ev.target->name;
                else if (ev.target &&
                         ev.target->kind == TExprKind::This)
                    h.target = cls->name;
                else if (ev.target)
                    fail(member.pos, "event target shape is not "
                                     "supported in --web (field name, "
                                     "本对象, or bare event name)");
                h.eventName = ev.eventName;
                h.methodName = "__事件_" +
                               (h.target.empty() ? std::string("本对象")
                                                 : h.target) +
                               "_" + ev.eventName;
                h.paramCount = static_cast<int>(ev.params.size());
                h.pos = member.pos;
                model.handlers.push_back(h);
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
    for (const auto* cls : userClasses) {
        const ClassModel& model = em.classes[cls->name];
        for (const auto& kv : model.events) {
            if (model.methods.count(kv.first) ||
                model.fieldTypes.count(kv.first) ||
                model.properties.count(kv.first))
                fail(cls->pos, "定义事件 '" + kv.first + "' in '" +
                                   cls->name +
                                   "' collides with a method/field/"
                                   "property of the same name in --web");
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
                    model.properties.insert(base.properties.begin(),
                                            base.properties.end());
                    for (const auto& kv : base.events)
                        model.events.emplace(kv.first, kv.second);
                    for (const auto& h : base.handlers) {
                        bool overridden = false;
                        for (const auto& own : model.handlers)
                            if (own.target == h.target &&
                                own.eventName == h.eventName)
                                overridden = true;
                        if (!overridden) model.handlers.push_back(h);
                    }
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

    std::string js = "\"use strict\";\n";
    js += kWrapperJs;
    std::string readyCall; // 创建完毕 invocation for the entry instance
    bool readySeen = false;

    for (const auto* cls : userClasses) {
        const ClassModel& model = em.classes[cls->name];
        std::string extendsClause;
        if (cls->hasBase && em.classes.count(baseTypeName(cls->base)))
            extendsClause = " extends " + baseTypeName(cls->base);
        js += "class " + cls->name + extendsClause + " {\n";

        // Constructor: component elements first, then field inits,
        // then layout props + DOM attachment (entry class only;
        // component fields elsewhere stay detached until used).
        em.curClass = &model;
        em.inStatic = false;
        em.locals.clear();
        em.localTypes.clear();
        std::string ctor = "  constructor() {\n";
        if (!extendsClause.empty()) ctor += "    super();\n";
        std::vector<std::pair<const TFieldDecl*, LayoutConfig>> layout;
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::Field) continue;
            const TFieldDecl& f = member.field;
            std::string type = f.hasType ? baseTypeName(f.type) : "";
            bool isComponent = componentTable().count(type) != 0;
            if (hasAnn(f.annotations, "静态") && !isComponent)
                continue; // emitted as a JS static field below
            LayoutConfig cfg = layoutOf(f, type);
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
                layout.push_back({&f, cfg});
            } else {
                if (!cfg.props.empty() || cfg.isRoot || !cfg.parent.empty())
                    fail(f.pos, "@布局配置 on non-component field '" +
                                    f.name + "' (type " + type + ")");
                if (!type.empty() && !basicTypes().count(type) &&
                    !em.classes.count(type) && type != "集合" &&
                    type != "哈希表" && type != "任务" &&
                    type != "变体型" && type != "闭包" &&
                    type != "异常")
                    fail(f.pos, "field '" + f.name + "' type '" + type +
                                    "' is not supported in --web");
                ctor += "    this." + f.name + " = " +
                        (f.hasInit ? em.expr(f.init)
                                   : (type == "集合" ? std::string("[]")
                                      : type == "哈希表"
                                          ? std::string("new Map()")
                                          : std::string("null"))) +
                        ";\n";
            }
        }
        if (model.isEntry) {
            std::string rootName;
            for (const auto& item : layout)
                if (item.second.isRoot && rootName.empty())
                    rootName = item.first->name;
            for (const auto& item : layout) {
                const TFieldDecl& f = *item.first;
                const LayoutConfig& cfg = item.second;
                for (const auto& prop : cfg.props)
                    ctor += "    this." + f.name + "." + prop.name + " = " +
                            em.expr(prop.value) + ";\n";
                std::string parentEl;
                if (!cfg.parent.empty()) {
                    if (!model.componentFields.count(cfg.parent))
                        fail(f.pos, "父布局 '" + cfg.parent + "' of '" +
                                        f.name +
                                        "' is not a component field");
                    if (cfg.parent == f.name)
                        fail(f.pos, "父布局 of '" + f.name + "' is itself");
                    parentEl = "this." + cfg.parent + ".__el";
                } else if (!cfg.isRoot && !rootName.empty() &&
                           rootName != f.name) {
                    parentEl = "this." + rootName + ".__el";
                } else {
                    parentEl = "document.body";
                }
                ctor += "    " + parentEl + ".appendChild(this." + f.name +
                        ".__el);\n";
            }
        } else {
            for (const auto& item : layout)
                if (item.second.isRoot || !item.second.parent.empty() ||
                    !item.second.props.empty())
                    fail(item.first->pos,
                         "@布局配置 is only supported on the entry "
                         "（: 网页） class in --web");
        }
        ctor += "  }\n";
        js += ctor;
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
            em.localTypes.clear();
            js += "  static " + f.name + " = " +
                  (f.hasInit ? em.expr(f.init) : std::string("null")) +
                  ";\n";
        }

        // Members: methods, properties, event blocks (entry only).
        for (const auto& member : cls->members) {
            switch (member.kind) {
            case TMemberKind::Field:
                break;
            case TMemberKind::Method:
                js += emitMethod(em, model, member.method);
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
                js += std::string("  ") +
                      (p.kind == TPropertyKind::Read ? "get " : "set ") +
                      p.name + "(" + params + ") {\n" +
                      em.stmts(p.body, 2) + "  }\n";
                break;
            }
            case TMemberKind::EventDecl: {
                const TEventDecl& ev = member.eventDecl;
                for (const auto& ann : ev.annotations)
                    fail(ann.pos, "annotation @" + ann.name +
                                      " on 定义事件 '" + ev.name +
                                      "' is not supported in --web");
                // Trigger method: 变化（值） / 对象.变化（值） dispatch
                // to subscribers, returning the last result.
                js += "  " + ev.name +
                      "(...__参数) { return __事件触发(this, " +
                      jsString(ev.name) + ", __参数); }\n";
                break;
            }
            case TMemberKind::CodeBlock:
                fail(member.pos, "@code block in class '" + cls->name +
                                     "' is not supported in --web");
            case TMemberKind::EventBlock: {
                const TEventBlock& ev = member.eventBlock;
                for (const auto& ann : ev.annotations)
                    fail(ann.pos, "annotation @" + ann.name +
                                      " on an event block is not supported "
                                      "in --web");
                std::string target;
                if (ev.target && ev.target->kind == TExprKind::Name)
                    target = ev.target->name;
                else if (ev.target && ev.target->kind == TExprKind::This)
                    target = cls->name;
                else if (ev.target)
                    fail(member.pos, "event target shape is not supported "
                                     "in --web (field name, 本对象, or "
                                     "bare event name)");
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
                std::string handler =
                    "__事件_" +
                    (target.empty() ? std::string("本对象") : target) +
                    "_" + ev.eventName;
                {
                    std::string key = cls->name + "/" + handler;
                    if (em.seenHandlers.count(key))
                        fail(member.pos, "duplicate event handler for '" +
                                             target + ":" + ev.eventName +
                                             "' in --web");
                    em.seenHandlers.insert(key);
                }
                js += "  " + handler + "(" + params + ") {\n" +
                      em.stmts(ev.body, 2) + "  }\n";
                bool selfTarget =
                    target.empty() || target == cls->name ||
                    target == "本对象";
                if (selfTarget && ev.eventName == "创建完毕" &&
                    model.isEntry) {
                    if (readySeen)
                        fail(member.pos, "duplicate 创建完毕 event block");
                    readySeen = true;
                    readyCall += "__page." + handler + "();\n";
                } else if (model.componentFields.count(target)) {
                    if (!model.isEntry)
                        fail(member.pos, "component event handler in "
                                         "non-entry class '" + cls->name +
                                         "' is not supported in --web");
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
                    readyCall += "__page." + target +
                                 ".__el.addEventListener(" +
                                 jsString(it->second) +
                                 ", (e) => { " +
                                 (ev.eventName == "提交"
                                      ? std::string("e.preventDefault(); ")
                                      : std::string()) +
                                 "__page." + handler + "(e); });\n";
                } else if (selfTarget) {
                    if (!model.events.count(ev.eventName))
                        fail(member.pos, "event '" + ev.eventName +
                                             "' is not declared （定义事件） "
                                             "in '" + cls->name + "'" +
                                             (ev.eventName == "创建完毕"
                                                  ? " (创建完毕 is the "
                                                    "entry-page event)"
                                                  : ""));
                    if (model.events.at(ev.eventName) !=
                        static_cast<int>(ev.params.size()))
                        fail(member.pos, "handler for event '" +
                                             ev.eventName +
                                             "' parameter count does "
                                             "not match its 定义事件");
                    // Registered by 订阅事件()/订阅事件 本对象.
                } else if (model.fieldTypes.count(target)) {
                    std::string targetType = model.fieldTypes.at(target);
                    auto tcls = em.classes.find(targetType);
                    if (tcls == em.classes.end())
                        fail(member.pos, "event target '" + target +
                                             "' has type '" + targetType +
                                             "', which declares no 定义事件 "
                                             "in --web");
                    auto eit = tcls->second.events.find(ev.eventName);
                    if (eit == tcls->second.events.end())
                        fail(member.pos, "event '" + ev.eventName +
                                             "' is not declared （定义事件） "
                                             "in '" + targetType + "'");
                    if (eit->second !=
                        static_cast<int>(ev.params.size()))
                        fail(member.pos, "handler for event '" +
                                             ev.eventName +
                                             "' parameter count does "
                                             "not match its 定义事件 in '" +
                                             targetType + "'");
                    // Registered by 订阅事件 <target>.
                } else {
                    // Target names a variable at the 订阅事件 site
                    // (Android form); the event must exist somewhere.
                    bool known = false;
                    for (const auto& kv : em.classes)
                        if (kv.second.events.count(ev.eventName))
                            known = true;
                    if (!known)
                        fail(member.pos, "event '" + ev.eventName +
                                             "' is not declared （定义事件） "
                                             "in any user class");
                }
                break;
            }
            }
        }
        js += "}\n";
    }

    js += "const __page = new " + em.entryName + "();\n";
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
        js += registrations;
        // A 创建完毕 method override also runs (before the event
        // block handler when both are defined).
        const ClassModel& entry = em.classes[em.entryName];
        if (entry.methods.count("创建完毕"))
            ready = "__page.创建完毕();\n" + ready;
        js += ready;
    }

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
