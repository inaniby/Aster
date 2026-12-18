// .t webpage backend — src/backend-web/t_web.cpp (see t_web.h).
#include "backend-web/t_web.h"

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
        "宽度", "高度",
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

struct ClassModel {
    const TClassDecl* decl = nullptr;
    bool isEntry = false;
    std::map<std::string, std::string> fieldTypes; // name -> type name
    std::set<std::string> componentFields;
    std::set<std::string> methods;
    std::set<std::string> staticMethods;
};

struct Emitter {
    std::map<std::string, ClassModel> classes; // user classes by name
    std::string entryName;
    // Current method scope.
    const ClassModel* curClass = nullptr;
    std::set<std::string> locals;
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
        if (curClass && curClass->fieldTypes.count(e->name)) {
            if (inStatic)
                fail(e->pos, "instance field '" + e->name +
                                 "' used from a @静态 method");
            return "this." + e->name;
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
                recv->name == "网页工具" && callee->name == "弹出提示")
                return "alert(" + args(e->args, e->pos) + ")";
            std::string recvType = componentFieldType(*this, recv);
            if (!recvType.empty()) {
                if (callee->name == "单击" || callee->name == "被单击")
                    return expr(recv) + ".__el.click()";
                fail(e->pos, "component method '" + callee->name +
                                 "' is not supported in --web (properties "
                                 "and 被单击/单击 events only)");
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
        if (classes.count(type))
            return "new " + type + "(" + args(e->args, e->pos) + ")";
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
        else if (op != "+" && op != "-" && op != "*" && op != "/" &&
                 op != "%" && op != "<" && op != ">" && op != "<=" &&
                 op != ">=" && op != "&&" && op != "||" && op != "&" &&
                 op != "|" && op != "^")
            fail(e->pos, "operator '" + e->op + "' is not supported in --web");
        return "(" + expr(e->object) + " " + op + " " + expr(e->rhs) + ")";
    }
    case TExprKind::Unary: {
        if (e->op != "-" && e->op != "+" && e->op != "!")
            fail(e->pos, "unary operator '" + e->op +
                             "' is not supported in --web");
        return "(" + e->op + expr(e->object) + ")";
    }
    case TExprKind::Return:
        return e->object ? "return " + expr(e->object) : "return";
    default:
        fail(e->pos, "expression shape is not supported in --web subset");
    }
}

std::string Emitter::stmts(const std::vector<TStmtPtr>& body, int indent) {
    std::string out;
    for (const auto& s : body) out += stmt(s, indent);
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
        std::string type = f.hasType ? baseTypeName(f.type) : "";
        if (!type.empty() && !basicTypes().count(type) &&
            !componentTable().count(type) && !classes.count(type) &&
            type != "网页")
            fail(s->pos, "local variable type '" + type +
                             "' is not supported in --web");
        std::string init = f.hasInit ? expr(f.init) : "null";
        locals.insert(f.name);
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
        // ForEach: single value variable over an array-like.
        if (!loop.keyVar.empty())
            fail(s->pos, "循环 with key+value variables is not supported "
                         "in --web");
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
  get 样式() { return this.__el.style.cssText; }
  set 样式(v) { this.__el.style.cssText = v; }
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
  get 布局方向() { return this.__el.style.flexDirection; }
  set 布局方向(v) {
    this.__el.style.display = "flex";
    this.__el.style.flexDirection =
      v === "横向" || v === "row" ? "row" :
      v === "纵向" || v === "column" ? "column" : v;
  }
  get 提交地址() { return this.__el.action; }
  set 提交地址(v) { this.__el.action = v; }
  get 提交方式() { return this.__el.method; }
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

std::string emitMethod(Emitter& em, const ClassModel& model,
                       const TMethodDecl& m) {
    if (m.isOperator)
        fail(m.pos, "operator method '" + m.name +
                        "' is not supported in --web");
    for (const auto& ann : m.annotations) {
        if (ann.name == "静态" || ann.name == "虚拟事件" ||
            ann.name == "虚拟方法")
            continue;
        fail(ann.pos, "annotation @" + ann.name + " on method '" + m.name +
                          "' is not supported in --web");
    }
    bool isStatic = hasAnn(m.annotations, "静态");
    em.curClass = &model;
    em.inStatic = isStatic;
    em.locals.clear();
    std::string params;
    for (size_t i = 0; i < m.params.size(); ++i) {
        if (i) params += ", ";
        params += m.params[i].name;
        em.locals.insert(m.params[i].name);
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
    return std::string("  ") + (isStatic ? "static " : "") + m.name + "(" +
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
            cls.name == "网页工具")
            fail(cls.pos, "class name '" + cls.name +
                              "' collides with the webpage 基本库");
        if (em.classes.count(cls.name))
            fail(cls.pos, "duplicate class '" + cls.name + "'");
        ClassModel model;
        model.decl = &cls;
        model.isEntry = cls.hasBase && baseTypeName(cls.base) == "网页";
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
                if (member.field.hasType &&
                    (!member.field.type.genericArgs.empty() ||
                     !member.field.type.arrayDims.empty()))
                    fail(member.pos, "field '" + member.field.name +
                                         "' generic/array type is not "
                                         "supported in --web");
                model.fieldTypes[member.field.name] = type;
                if (componentTable().count(type))
                    model.componentFields.insert(member.field.name);
            } else if (member.kind == TMemberKind::Method) {
                model.methods.insert(member.method.name);
                if (hasAnn(member.method.annotations, "静态"))
                    model.staticMethods.insert(member.method.name);
            }
        }
    }
    if (em.entryName.empty())
        fail("no entry class found (expected 类 启动页 : 网页)");

    std::string js = "\"use strict\";\n";
    js += kWrapperJs;
    std::string readyCall; // 创建完毕 invocation for the entry instance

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
        std::string ctor = "  constructor() {\n";
        if (!extendsClause.empty()) ctor += "    super();\n";
        std::vector<std::pair<const TFieldDecl*, LayoutConfig>> layout;
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::Field) continue;
            const TFieldDecl& f = member.field;
            std::string type = f.hasType ? baseTypeName(f.type) : "";
            bool isComponent = componentTable().count(type) != 0;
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
                    !em.classes.count(type))
                    fail(f.pos, "field '" + f.name + "' type '" + type +
                                    "' is not supported in --web");
                ctor += "    this." + f.name + " = " +
                        (f.hasInit ? em.expr(f.init) : std::string("null")) +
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
                std::string params;
                for (size_t i = 0; i < p.params.size(); ++i) {
                    if (i) params += ", ";
                    params += p.params[i].name;
                    em.locals.insert(p.params[i].name);
                }
                js += std::string("  ") +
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
                if (!model.isEntry)
                    fail(member.pos, "事件 block in non-entry class '" +
                                         cls->name +
                                         "' is not supported in --web");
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
                std::string params;
                for (size_t i = 0; i < ev.params.size(); ++i) {
                    if (i) params += ", ";
                    params += ev.params[i].name;
                    em.locals.insert(ev.params[i].name);
                }
                std::string handler = "__事件_" + target + "_" + ev.eventName;
                js += "  " + handler + "(" + params + ") {\n" +
                      em.stmts(ev.body, 2) + "  }\n";
                if (target == cls->name) {
                    if (ev.eventName != "创建完毕")
                        fail(member.pos, "entry event '" + ev.eventName +
                                             "' is not supported in --web "
                                             "(创建完毕 only)");
                    if (!readyCall.empty())
                        fail(member.pos, "duplicate 创建完毕 event block");
                    readyCall = "__page." + handler + "();\n";
                } else {
                    if (!model.componentFields.count(target))
                        fail(member.pos, "event target '" + target +
                                             "' is not a component field");
                    static const std::map<std::string, std::string> domEvents =
                        {{"被单击", "click"}, {"单击", "click"},
                         {"提交", "submit"}, {"改变", "change"},
                         {"输入", "input"}, {"获得焦点", "focus"},
                         {"失去焦点", "blur"}};
                    auto it = domEvents.find(ev.eventName);
                    if (it == domEvents.end())
                        fail(member.pos, "component event '" + ev.eventName +
                                             "' is not supported in --web "
                                             "（被单击/单击/提交/改变/输入/"
                                             "获得焦点/失去焦点）");
                    // Listener registration goes to the driver below.
                    readyCall += "__page." + target +
                                 ".__el.addEventListener(" +
                                 jsString(it->second) +
                                 ", (e) => __page." + handler + "(e));\n";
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
