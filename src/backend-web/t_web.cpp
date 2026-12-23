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
        // Canvas/media/embed: 内容 falls to src for audio/video/
        // iframe (like 图片框); canvas keeps textContent fallback.
        {"画布", {"canvas", "", "text"}},
        {"音频框", {"audio", "", "src"}},
        {"视频框", {"video", "", "src"}},
        {"嵌入框", {"iframe", "", "src"}},
        // Table/list/dialog/details (extension): rows/cells and
        // list items are plain text-content components; the
        // convenience methods live in the on-demand runtime
        // chunk (kTableListDialogJs).
        {"表格", {"table", "", "text"}},
        {"表格行", {"tr", "", "text"}},
        {"表格单元格", {"td", "", "text"}},
        {"表头单元格", {"th", "", "text"}},
        {"无序列表", {"ul", "", "text"}},
        {"有序列表", {"ol", "", "text"}},
        {"列表项", {"li", "", "text"}},
        {"对话框", {"dialog", "", "text"}},
        {"详情框", {"details", "", "text"}},
        {"摘要", {"summary", "", "text"}},
        // Form completion: rich text (div contenteditable, 内容
        // is innerHTML) and the remaining input types.
        {"富文本框", {"div", "", "richtext"}},
        {"颜色框", {"input", "color", "value"}},
        {"时间框", {"input", "time", "value"}},
        {"日期时间框", {"input", "datetime-local", "value"}},
        {"月份框", {"input", "month", "value"}},
        {"周框", {"input", "week", "value"}},
        {"搜索框", {"input", "search", "value"}},
        {"电话框", {"input", "tel", "value"}},
        {"邮箱框", {"input", "email", "value"}},
        {"网址框", {"input", "url", "value"}},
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

// Canvas/media/embed members: only the matching component type
// may use them (wrong-type use fails by name, like 图片地址).
bool isCanvasProp(const std::string& prop) {
    static const std::set<std::string> props = {
        "画布宽度", "画布高度", "填充颜色", "描边颜色", "线宽", "字体"};
    return props.count(prop) != 0;
}
bool isMediaProp(const std::string& prop) {
    static const std::set<std::string> props = {
        "媒体地址", "显示控件", "循环播放", "自动播放", "静音",
        "当前时间", "总时长", "是否播放中"};
    return props.count(prop) != 0;
}
bool isEmbedProp(const std::string& prop) {
    return prop == "嵌入地址" || prop == "允许全屏";
}
bool isTypeSpecificProp(const std::string& prop) {
    return isCanvasProp(prop) || isMediaProp(prop) || isEmbedProp(prop);
}
// Read-only media properties: writing them (assignment or
// @布局配置) fails by name instead of a strict-mode TypeError.
bool isReadOnlyMediaProp(const std::string& prop) {
    return prop == "总时长" || prop == "是否播放中";
}
// Canvas method name -> argument count (-1: not a canvas method).
int canvasMethodArity(const std::string& name) {
    static const std::map<std::string, int> methods = {
        {"清除画布", 0}, {"填充矩形", 4}, {"描边矩形", 4},
        {"绘制线条", 4}, {"填充圆形", 3}, {"绘制文本", 3},
        {"设置字体", 1}};
    auto it = methods.find(name);
    return it == methods.end() ? -1 : it->second;
}
bool isMediaMethod(const std::string& name) {
    return name == "播放" || name == "暂停";
}
// Date/time input types whose min/max are text （日期框
// 最小值="2026-01-01"); 数字框/滑杆/进度条 min/max/step are
// 小数, consistent with the existing 滑杆/进度条 declarations.
bool isDateTimeType(const std::string& type) {
    return type == "日期框" || type == "时间框" ||
           type == "日期时间框" || type == "月份框" || type == "周框";
}
bool isFileType(const std::string& type) {
    return type == "文件上传框" || type == "文件上传";
}
// Text-like inputs + textarea honour maxLength; number/date/
// color/file/select do not in browsers, so 最大长度 is refused
// there by name instead of silently doing nothing.
bool isMaxLengthType(const std::string& type) {
    return type == "文本框" || type == "密码框" ||
           type == "密码输入框" || type == "密码文本框" ||
           type == "多行文本框" || type == "搜索框" ||
           type == "电话框" || type == "邮箱框" || type == "网址框";
}

bool propAllowed(const std::string& type, const std::string& prop) {
    if (baseProps().count(prop)) return true;
    auto it = componentTable().find(type);
    if (it == componentTable().end()) return false;
    if (isCanvasProp(prop)) return type == "画布";
    if (isMediaProp(prop)) return type == "音频框" || type == "视频框";
    if (isEmbedProp(prop)) return type == "嵌入框";
    if (isFlexProp(prop)) return it->second.flex;
    if (prop == "提交地址" || prop == "提交方式") return it->second.form;
    if (prop == "链接地址") return type == "超链接" || type == "链接";
    if (prop == "图片地址") return type == "图片框" || type == "图片";
    if (prop == "数值")
        return type == "进度条" || type == "滑杆" || type == "数字框";
    if (prop == "最小值" || prop == "最大值")
        return type == "进度条" || type == "滑杆" || type == "数字框" ||
               isDateTimeType(type);
    if (prop == "步长")
        return type == "滑杆" || type == "数字框" ||
               isDateTimeType(type);
    if (prop == "选中")
        return std::string(it->second.inputType) == "radio" ||
               std::string(it->second.inputType) == "checkbox";
    if (prop == "边框宽度" || prop == "单元格间距")
        return type == "表格";
    if (prop == "是否打开") return type == "对话框";
    if (prop == "展开") return type == "详情框";
    if (prop == "纯文本" || prop == "可编辑") return type == "富文本框";
    if (prop == "接受类型" || prop == "允许多选")
        return isFileType(type);
    if (prop == "最大长度") return isMaxLengthType(type);
    if (prop == "选中索引") return type == "下拉框";
    return false;
}

// Table/list/dialog/details members: only the matching
// component type may use them; anything else is a named
// compile error (method/property validation below).
bool isTableListDialogProp(const std::string& prop) {
    return prop == "是否打开" || prop == "展开" ||
           prop == "边框宽度" || prop == "单元格间距";
}
bool isTableListDialogMethod(const std::string& name) {
    static const std::set<std::string> methods = {
        "添加表头行", "添加行", "添加数据行", "清空表格", "取行数",
        "添加列表项", "清空列表", "取列表项数",
        "显示对话框", "显示模态对话框", "关闭对话框"};
    return methods.count(name) != 0;
}
// Methods every component receiver may call, plus the
// type-specific table/list/dialog ones. `type` is the builtin
// component type (for a custom component, its builtin base).
bool componentMethodAllowed(const std::string& type,
                            const std::string& name) {
    static const std::set<std::string> base = {
        "添加组件", "移除组件", "获得焦点", "失去焦点",
        "添加CSS样式", "移除CSS样式", "设置根布局", "取根布局",
        "添加到"};
    if (base.count(name)) return true;
    if (type == "表格")
        return name == "添加表头行" || name == "添加行" ||
               name == "添加数据行" || name == "清空表格" ||
               name == "取行数";
    if (type == "无序列表" || type == "有序列表")
        return name == "添加列表项" || name == "清空列表" ||
               name == "取列表项数";
    if (type == "对话框")
        return name == "显示对话框" || name == "显示模态对话框" ||
               name == "关闭对话框";
    return false;
}

// Form-completion runtime (kFormJs) is emitted only when the
// program uses it, so pages written against the previous
// library stay byte-identical. A property use needs it when it
// is one of the new properties, a min/max/step on the newly
// allowed types, or any property of a 富文本框 （内容 is
// innerHTML there, which the base wrapper does not know).
bool formPropUse(const std::string& type, const std::string& prop) {
    if (type == "富文本框") return true;
    if ((prop == "接受类型" || prop == "允许多选") &&
        isFileType(type))
        return true;
    if (prop == "最大长度" && isMaxLengthType(type)) return true;
    if (prop == "选中索引" && type == "下拉框") return true;
    if ((prop == "最小值" || prop == "最大值" || prop == "步长") &&
        (type == "数字框" || isDateTimeType(type)))
        return true;
    return false;
}

// Form methods and their exact arities, by receiver type:
// 下拉框 options and 文件上传框/文件上传 file access. Returns
// -1 when the method is not a form method for that type.
// 添加选项（文本）/添加选项值（文本，值） are two names because
// --web has no method overloads.
int formMethodArity(const std::string& type, const std::string& method) {
    if (type == "下拉框") {
        if (method == "添加选项") return 1;
        if (method == "添加选项值") return 2;
        if (method == "清空选项" || method == "取选项个数") return 0;
    }
    if (isFileType(type)) {
        if (method == "取文件个数") return 0;
        if (method == "取文件名" || method == "取文件大小" ||
            method == "读取文件文本")
            return 1;
    }
    return -1;
}
bool isFormMethodName(const std::string& method) {
    return formMethodArity("下拉框", method) >= 0 ||
           formMethodArity("文件上传框", method) >= 0;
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

struct HandlerInfo {
    std::string target; // field/local name, "" = self (bare form)
    std::string eventName;
    std::string methodName; // __事件_<target>_<event>
    int paramCount = 0;
    TNodePos pos;
};

// Entry: page （网页/页面/HTML网页）; Visual: gen2 可视化组件/
// 布局组件/线性布局/弹性布局 inheritance (mount lifecycle);
// Custom: gen2 自定义组件 inheritance (root-layout form);
// AnnCustom: routing @自定义组件 annotation form (wrapper root
// element, immediate 创建完毕）. All component kinds share
// isComponentClass; pages share isPage/isEntry.
enum class ClassKind { Plain, Entry, Visual, Custom, AnnCustom };

struct ClassModel {
    const TClassDecl* decl = nullptr;
    bool isPage = false; // : 网页 / : 页面, transitively
    bool isEntry = false; // gen2 spelling of isPage
    ClassKind kind = ClassKind::Plain;
    bool flexBase = false; // extends 线性/弹性/布局组件
    bool isRoutablePage = false;
    bool hasPageNameAnn = false;
    bool isDefaultPage = false;
    std::string pageName; // routable name (class name unless @页面名）
    bool isComponentClass = false; // any component kind
    bool hasComponentAnn = false;
    // Builtin component base type name ("" when none): a custom
    // component extending 表格/对话框/... keeps that type's
    // properties and methods.
    std::string componentBaseType;
    std::string componentTag; // root element tag (custom component)
    std::string componentInputType;
    std::string componentContentKind = "text";
    std::map<std::string, std::string> fieldTypes; // name -> type name
    std::set<std::string> componentFields;
    std::set<std::string> methods;
    std::set<std::string> staticMethods;
    std::set<std::string> staticFields;
    std::set<std::string> properties;   // 属性读/写 names (merged)
    std::set<std::string> customEvents; // 定义事件 names (merged)
    std::set<std::string> ownCustomEvents;
    // 定义事件 name -> declared parameter count.
    std::map<std::string, int> events;
    std::vector<HandlerInfo> handlers; // 事件 blocks of this class
    bool ownReadyMethod = false; // own 方法 创建完毕()
    std::string baseName;        // user-class base, "" otherwise
};

// DOM event name -> DOM listener name, shared by builtin and
// custom component fields.
const std::map<std::string, std::string>& domEventTable() {
    static const std::map<std::string, std::string> table = {
        {"被单击", "click"}, {"单击", "click"}, {"双击", "dblclick"},
        {"提交", "submit"}, {"改变", "change"}, {"输入", "input"},
        {"获得焦点", "focus"}, {"失去焦点", "blur"},
        {"鼠标移入", "mouseenter"}, {"鼠标移出", "mouseleave"},
        {"按键按下", "keydown"}, {"按键松开", "keyup"},
        {"开始播放", "play"}, {"播放结束", "ended"},
        {"关闭", "close"}};
    return table;
}

// Media events only fire on audio/video; subscribing them on
// another component is a named error, not a dead listener.
bool isMediaEvent(const std::string& name) {
    return name == "开始播放" || name == "播放结束";
}

// Members the __网页组件 wrapper already provides; a custom
// component field with one of these names would shadow the
// wrapper silently, so it is rejected by name.
const std::set<std::string>& wrapperMembers() {
    static const std::set<std::string> members = {
        "内容", "ID", "样式", "类名", "内联样式", "名称", "提示文本",
        "禁用", "可见", "只读", "背景颜色", "文字颜色", "字体大小",
        "外边距", "上外边距", "下外边距", "左外边距", "右外边距",
        "内边距", "上内边距", "下内边距", "左内边距", "右内边距",
        "宽度", "高度", "布局方向", "提交地址", "提交方式",
        "链接地址", "图片地址", "选中",
        "边框宽度", "单元格间距", "是否打开", "展开",
        "添加组件", "移除组件", "获得焦点", "失去焦点",
        "添加表头行", "添加行", "添加数据行", "清空表格", "取行数",
        "添加列表项", "清空列表", "取列表项数",
        "显示对话框", "显示模态对话框", "关闭对话框"};
    return members;
}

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
    if (n.rfind("__", 0) == 0)
        fail(pos, std::string(what) + " name '" + n +
                      "' starts with '__', the prefix reserved for "
                      "generated --web names （事件处理/路由/组件内部）");
}

struct Emitter {
    std::map<std::string, ClassModel> classes; // user classes by name
    std::string entryName; // default page class
    bool routerMode = false;
    bool anyCustomComponent = false;
    // Set when generated code uses a table/list/dialog/details
    // property or method, so the runtime chunk is emitted only
    // then (pages not using them stay byte-identical). Mutable:
    // layout validation runs through a const Emitter&.
    mutable bool needTableListDialog = false;
    std::vector<std::string> routablePages; // class names, decl order
    std::set<std::string> pageNames;        // routable page names
    // Current method scope.
    const ClassModel* curClass = nullptr;
    std::set<std::string> locals;
    std::map<std::string, std::string> localTypes;
    std::set<std::string> seenHandlers;
    bool inStatic = false;
    // Set when the program uses the form-completion runtime
    // (rich text / file / options / new form properties); the
    // kFormJs chunk is then emitted. Mutable: layoutOf and the
    // property checks take the emitter by const reference.
    mutable bool usesFormRuntime = false;

    std::string expr(const TExprPtr& e);
    std::string stmts(const std::vector<TStmtPtr>& body, int indent);
    std::string stmt(const TStmtPtr& s, int indent);
    std::string args(const std::vector<TCallArg>& list, const TNodePos& pos);
    // Embedded JS (code / @code): rewrite #引用 and .t literals,
    // reject Java-only shapes by name. See README 嵌入 JS.
    std::string embeddedJs(const std::string& raw, const TNodePos& pos);
    // Static type name of a receiver expression when known
    // (local/field/本对象/创建/field chain); "" when unknown.
    std::string receiverType(const TExprPtr& e);
    bool isDomHandler(const HandlerInfo& h) const;
    std::string subscribeStmt(const TStmtPtr& s, int indent,
                              bool unsubscribe);
};

// A type usable as a component: builtin table entry or a user
// @自定义组件 class.
bool isComponentType(const Emitter& em, const std::string& type) {
    if (componentTable().count(type)) return true;
    auto it = em.classes.find(type);
    return it != em.classes.end() && it->second.isComponentClass;
}

// Property write/read allowed on a component-typed receiver:
// builtin mapping table, or wrapper members plus the custom
// component's own fields/properties.
bool propAllowedFor(const Emitter& em, const std::string& type,
                    const std::string& prop) {
    if (componentTable().count(type)) return propAllowed(type, prop);
    auto it = em.classes.find(type);
    if (it == em.classes.end() || !it->second.isComponentClass)
        return false;
    if (baseProps().count(prop) || prop == "布局方向") return true;
    // A custom component rooted at canvas/audio/video/iframe
    // (subclass or @自定义组件([[canvas]]) etc.) exposes that
    // element's type-specific properties.
    const std::string& tag = it->second.componentTag;
    if (tag == "canvas" && isCanvasProp(prop)) return true;
    if ((tag == "audio" || tag == "video") && isMediaProp(prop))
        return true;
    if (tag == "iframe" && isEmbedProp(prop)) return true;
    if (!it->second.componentBaseType.empty() &&
        propAllowed(it->second.componentBaseType, prop))
        return true;
    return it->second.fieldTypes.count(prop) != 0 ||
           it->second.properties.count(prop) != 0;
}

// Root element tag of a builtin or custom component type.
std::string componentTagOf(const Emitter& em, const std::string& type) {
    auto builtin = componentTable().find(type);
    if (builtin != componentTable().end()) return builtin->second.tag;
    auto it = em.classes.find(type);
    return it == em.classes.end() ? "" : it->second.componentTag;
}
bool isMediaTag(const std::string& tag) {
    return tag == "audio" || tag == "video";
}
bool propMatchesTag(const std::string& tag, const std::string& prop) {
    if (tag == "canvas") return isCanvasProp(prop);
    if (isMediaTag(tag)) return isMediaProp(prop);
    if (tag == "iframe") return isEmbedProp(prop);
    return false;
}
// Builtin component type behind a receiver type: itself for
// builtin components, the extended builtin for a custom
// component subclass, "" otherwise.
std::string effectiveComponentType(const Emitter& em,
                                   const std::string& type) {
    if (componentTable().count(type)) return type;
    auto it = em.classes.find(type);
    if (it != em.classes.end() && it->second.isComponentClass)
        return it->second.componentBaseType;
    return "";
}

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
           h.eventName == "创建完毕" && curClass->isPage;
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
    if (e->kind == TExprKind::Name && em.locals.count(e->name)) {
        auto lt = em.localTypes.find(e->name);
        if (lt != em.localTypes.end() && isComponentType(em, lt->second))
            return lt->second;
        return "";
    }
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

// Declared type of a local variable receiver; "" when unknown.
std::string localTypeOf(const Emitter& em, const TExprPtr& e) {
    if (e->kind != TExprKind::Name || !em.locals.count(e->name)) return "";
    auto lt = em.localTypes.find(e->name);
    return lt == em.localTypes.end() ? "" : lt->second;
}

// Embedded native JS from `code ...;` / `@code ... @end` /
// `= code ...`. The .t parser has already accepted the fragment
// as its Java-like code subset, so JS-only syntax it rejects
// (===, arrow functions, template literals, array literals,
// ?./??) fails there by name. What reaches here is rewritten:
//   #名字   -> the .t local/parameter, field (this.名字）, method
//              or static member of that name; unknown names fail
//   本对象  -> this;  真/假/空 -> true/false/null
//   </script inside the fragment is escaped so it cannot end
//              the generated script block
// Java-only shapes that parse but are not JS (type declarations,
// casts, generics, modifiers, synchronized, System.out) fail by
// name instead of emitting invalid JS. Bare field names are NOT
// rewritten (they would be JS globals); use #字段 or this.字段.
std::string Emitter::embeddedJs(const std::string& raw,
                                const TNodePos& pos) {
    auto isIdentByte = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '$' ||
               c >= 0x80;
    };
    static const std::set<std::string> javaOnly = {
        "int", "long", "short", "byte", "double", "float", "boolean",
        "char", "void", "synchronized", "throws", "public", "private",
        "protected", "abstract", "final", "native", "transient",
        "volatile", "strictfp", "interface", "package", "implements",
        "goto"};
    static const std::set<std::string> javaTypes = {
        "String", "Integer", "Long", "Double", "Float", "Boolean",
        "Character", "Byte", "Short", "StringBuilder", "StringBuffer",
        "ArrayList", "HashMap", "HashSet", "LinkedList", "List", "Map",
        "Set", "Collection", "Exception", "RuntimeException", "Thread",
        "Runnable"};
    std::string out;
    std::string prevWord;   // last identifier word emitted
    char prevSig = 0;       // last significant char emitted
    int braceDepth = 0;
    bool anyCode = false;
    size_t i = 0;
    auto wordAt = [&](size_t at, size_t& end) {
        end = at;
        while (end < raw.size() &&
               isIdentByte(static_cast<unsigned char>(raw[end])))
            ++end;
        return raw.substr(at, end - at);
    };
    auto skipSpaces = [&](size_t at) {
        while (at < raw.size() &&
               (raw[at] == ' ' || raw[at] == '\t' || raw[at] == '\r' ||
                raw[at] == '\n'))
            ++at;
        return at;
    };
    while (i < raw.size()) {
        char c = raw[i];
        // Strings and comments pass through untouched (except the
        // </script escape, which is also valid inside a JS string).
        if (c == '"' || c == '\'' || c == '`') {
            size_t j = i + 1;
            while (j < raw.size() && raw[j] != c) {
                if (raw[j] == '\\') ++j;
                ++j;
            }
            if (j < raw.size()) ++j;
            std::string lit = raw.substr(i, j - i);
            size_t at = 0;
            while ((at = lit.find("</script", at)) != std::string::npos) {
                lit.replace(at, 8, "<\\/script");
                at += 9;
            }
            out += lit;
            anyCode = true;
            prevSig = c;
            prevWord.clear();
            i = j;
            continue;
        }
        if (c == '/' && i + 1 < raw.size() && raw[i + 1] == '/') {
            size_t j = raw.find('\n', i);
            if (j == std::string::npos) j = raw.size();
            out += raw.substr(i, j - i);
            i = j;
            continue;
        }
        if (c == '/' && i + 1 < raw.size() && raw[i + 1] == '*') {
            size_t j = raw.find("*/", i + 2);
            j = j == std::string::npos ? raw.size() : j + 2;
            out += raw.substr(i, j - i);
            i = j;
            continue;
        }
        if (c == '<' && raw.compare(i, 8, "</script") == 0) {
            out += "<\\/script";
            prevSig = 't';
            prevWord.clear();
            i += 8;
            continue;
        }
        if (c == '#') {
            size_t end = i + 1;
            std::string name = wordAt(i + 1, end);
            if (name.empty())
                fail(pos, "embedded JS: '#' must be followed by a .t "
                          "name (#变量/#字段/#方法）; JS private fields "
                          "(#x) are not supported in --web code");
            if ((name == "cls" || name == "sys") && end < raw.size() &&
                raw[end] == '<')
                fail(pos, "embedded JS: #" + name +
                              "<...> is the Android @code form and is "
                              "not supported in --web; write plain JS "
                              "with #名字 for .t names");
            std::string repl;
            if (locals.count(name)) {
                repl = name;
            } else if (curClass && curClass->staticFields.count(name)) {
                repl = curClass->decl->name + "." + name;
            } else if (curClass && curClass->staticMethods.count(name)) {
                repl = curClass->decl->name + "." + name;
            } else if (curClass && curClass->fieldTypes.count(name)) {
                if (inStatic)
                    fail(pos, "embedded JS: instance field #" + name +
                                  " used from a @静态 method");
                repl = "this." + name;
            } else if (curClass && curClass->methods.count(name)) {
                if (inStatic)
                    fail(pos, "embedded JS: instance method #" + name +
                                  " used from a @静态 method");
                repl = "this." + name;
            } else if (curClass && curClass->properties.count(name)) {
                if (inStatic)
                    fail(pos, "embedded JS: instance property #" + name +
                                  " used from a @静态 method");
                repl = "this." + name;
            } else if (curClass && curClass->customEvents.count(name)) {
                fail(pos, "embedded JS: #" + name +
                              " is a 定义事件； trigger it from .t with "
                              "触发" +
                              name + "(...) instead");
            } else {
                fail(pos, "embedded JS: unknown # reference '#" + name +
                              "' (not a local, parameter, field, or "
                              "method of the current class)");
            }
            out += repl;
            anyCode = true;
            prevSig = 'x';
            prevWord.clear();
            i = end;
            continue;
        }
        if (isIdentByte(static_cast<unsigned char>(c)) &&
            !(c >= '0' && c <= '9')) {
            size_t end = i;
            std::string word = wordAt(i, end);
            if (javaOnly.count(word))
                fail(pos, "embedded JS: '" + word +
                              "' is Java, not JS, in --web code; declare "
                              "with let/const/var and write plain JS");
            if (word == "System" && end < raw.size() && raw[end] == '.')
                fail(pos, "embedded JS: System.* is Java in --web "
                          "code; use console.log(...)");
            if (word == "import" &&
                !(skipSpaces(end) < raw.size() &&
                  raw[skipSpaces(end)] == '('))
                fail(pos, "embedded JS: import statements are not "
                          "supported in --web code (single-file page)");
            if (word == "super" && prevSig != '.' && curClass &&
                curClass->baseName.empty() && !curClass->isComponentClass)
                fail(pos, "embedded JS: 'super' in class '" +
                              curClass->decl->name +
                              "' which has no JS base class in --web");
            // Java declaration `Type name = ...;` / cast `(Type) x`:
            // two identifiers in a row, or a known Java type in
            // cast position, are never valid JS here.
            size_t after = skipSpaces(end);
            size_t nextEnd = after;
            std::string next =
                after < raw.size() &&
                        isIdentByte(
                            static_cast<unsigned char>(raw[after])) &&
                        !(raw[after] >= '0' && raw[after] <= '9')
                    ? wordAt(after, nextEnd)
                    : std::string();
            bool capitalized = !word.empty() && word[0] >= 'A' &&
                               word[0] <= 'Z';
            if (prevSig != '.' && !next.empty() &&
                (capitalized || javaTypes.count(word)) &&
                prevWord != "new" && prevWord != "instanceof" &&
                prevWord != "typeof" && prevWord != "return" &&
                prevWord != "throw" && prevWord != "case" &&
                prevWord != "delete" && prevWord != "void" &&
                word != "new" && word != "instanceof") {
                size_t tail = skipSpaces(nextEnd);
                if (tail >= raw.size() || raw[tail] == '=' ||
                    raw[tail] == ';' || raw[tail] == ',' ||
                    raw[tail] == ')')
                    fail(pos, "embedded JS: '" + word + " " + next +
                                  "' looks like a Java type declaration "
                                  "in --web code; declare with "
                                  "let/const/var");
            }
            if (prevSig == '(' && javaTypes.count(word) &&
                after < raw.size() && raw[after] == ')')
                fail(pos, "embedded JS: cast '(" + word +
                              ")' is Java, not JS, in --web code; use "
                              "Number(...)/String(...)");
            // Java generics `ArrayList<String> x`: Word<Word> then
            // an identifier.
            if (capitalized && after < raw.size() && raw[after] == '<') {
                size_t g = skipSpaces(after + 1);
                size_t gEnd = g;
                std::string gWord =
                    g < raw.size() ? wordAt(g, gEnd) : std::string();
                size_t gAfter = skipSpaces(gEnd);
                if (!gWord.empty() && gAfter < raw.size() &&
                    raw[gAfter] == '>') {
                    size_t tail = skipSpaces(gAfter + 1);
                    size_t tEnd = tail;
                    if (tail < raw.size() &&
                        isIdentByte(
                            static_cast<unsigned char>(raw[tail])) &&
                        !wordAt(tail, tEnd).empty())
                        fail(pos, "embedded JS: '" + word + "<" + gWord +
                                      ">' looks like Java generics in "
                                      "--web code; write plain JS");
                }
            }
            std::string repl = word;
            if (prevSig != '.') {
                if (word == "本对象") repl = "this";
                else if (word == "真") repl = "true";
                else if (word == "假") repl = "false";
                else if (word == "空") repl = "null";
            }
            out += repl;
            anyCode = true;
            prevSig = 'x';
            prevWord = word;
            i = end;
            continue;
        }
        if (c == '{') ++braceDepth;
        if (c == '}') {
            --braceDepth;
            if (braceDepth < 0)
                fail(pos, "embedded JS: unbalanced '}' in --web code; "
                          "paired-block fragments (try { ... } catch "
                          "across methods) are not supported, write "
                          "complete JS in one code/@code block");
        }
        out += c;
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            anyCode = true;
            prevSig = c;
            if (c != '.') prevWord.clear();
        }
        ++i;
    }
    if (!anyCode)
        fail(pos, "embedded JS: empty code block in --web");
    if (braceDepth != 0)
        fail(pos, "embedded JS: unbalanced '{' in --web code; "
                  "paired-block fragments (try { ... } catch across "
                  "methods) are not supported, write complete JS in "
                  "one code/@code block");
    return out;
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
        if (e->name == "网页路由")
            fail(e->pos, "网页路由 is used as 网页路由.跳转（页面名） / "
                         "网页路由.返回() / 网页路由.取参数（名称） in --web");
        if (e->name == "标题" && curClass && curClass->isPage)
            return "document.title";
        if (curClass && curClass->kind == ClassKind::Visual &&
            !inStatic &&
            (baseProps().count(e->name) ||
             (curClass->flexBase && isFlexProp(e->name))) &&
            !curClass->fieldTypes.count(e->name))
            return "this." + e->name;
        if (curClass && !inStatic &&
            (curClass->kind == ClassKind::Visual ||
             curClass->kind == ClassKind::AnnCustom) &&
            propMatchesTag(curClass->componentTag, e->name) &&
            !curClass->fieldTypes.count(e->name) &&
            !curClass->properties.count(e->name))
            return "this." + e->name;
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
        if (curClass && !inStatic &&
            !curClass->componentBaseType.empty() &&
            propAllowed(curClass->componentBaseType, e->name) &&
            !baseProps().count(e->name)) {
            if (formPropUse(curClass->componentBaseType, e->name))
                usesFormRuntime = true;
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
        if (!recvType.empty() && !propAllowedFor(*this, recvType, e->name))
            fail(e->pos, "component property '" + e->name +
                             "' is not in the webpage mapping for " +
                             recvType);
        if (e->object->kind == TExprKind::This && curClass &&
            curClass->isComponentClass &&
            isTypeSpecificProp(e->name) &&
            !propMatchesTag(curClass->componentTag, e->name) &&
            !curClass->fieldTypes.count(e->name) &&
            !curClass->properties.count(e->name))
            fail(e->pos, "component property '" + e->name +
                             "' is not in the webpage mapping for " +
                             curClass->decl->name);
        if (!recvType.empty() && isTableListDialogProp(e->name))
            needTableListDialog = true;
        if (e->object->kind == TExprKind::This && curClass &&
            curClass->isComponentClass &&
            isTableListDialogProp(e->name) &&
            !curClass->fieldTypes.count(e->name) &&
            !curClass->properties.count(e->name)) {
            if (!propAllowed(curClass->componentBaseType, e->name))
                fail(e->pos, "component property '" + e->name +
                                 "' is not in the webpage mapping for " +
                                 curClass->decl->name);
            needTableListDialog = true;
        }
        if (!recvType.empty() &&
            formPropUse(effectiveComponentType(*this, recvType),
                        e->name))
            usesFormRuntime = true;
        if (e->name == "标题" && e->object->kind == TExprKind::This &&
            curClass && curClass->isPage)
            return "document.title";
        if (e->object->kind == TExprKind::This && curClass &&
            curClass->methods.count(e->name) &&
            !curClass->fieldTypes.count(e->name))
            return "this." + e->name + ".bind(this)";
        if (e->object->kind == TExprKind::Name &&
            (e->object->name == "控制台" ||
             e->object->name == "网页路由" ||
             e->object->name == "网页工具" ||
             e->object->name == "本地存储"))
            fail(e->pos, e->object->name + "." + e->name +
                             " is a method; call it");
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
            if (lt != localTypes.end() && lt->second == "哈希表")
                return e->object->name + ".size";
        }
        if (e->object->kind == TExprKind::This && curClass &&
            curClass->staticFields.count(e->name))
            return curClass->decl->name + "." + e->name;
        // Known-typed receivers are checked by name so a typo is a
        // named error, not a silent undefined read.
        if (e->object->kind == TExprKind::This && curClass &&
            !curClass->componentBaseType.empty() &&
            propAllowed(curClass->componentBaseType, e->name) &&
            formPropUse(curClass->componentBaseType, e->name))
            usesFormRuntime = true;
        if (e->object->kind == TExprKind::This && curClass &&
            !curClass->fieldTypes.count(e->name) &&
            !curClass->properties.count(e->name) &&
            !(curClass->isComponentClass &&
              (wrapperMembers().count(e->name) ||
               propMatchesTag(curClass->componentTag, e->name))) &&
            !(!curClass->componentBaseType.empty() &&
              propAllowed(curClass->componentBaseType, e->name)))
            fail(e->pos, "本对象." + e->name + " is not a field or "
                         "property of '" + curClass->decl->name +
                         "' in --web");
        {
            std::string lt = localTypeOf(*this, e->object);
            if (lt.empty() && e->object->kind == TExprKind::Name &&
                curClass && !locals.count(e->object->name)) {
                auto fit = curClass->fieldTypes.find(e->object->name);
                if (fit != curClass->fieldTypes.end()) lt = fit->second;
            }
            auto cit = classes.find(lt);
            if (cit != classes.end() && recvType.empty() &&
                !cit->second.fieldTypes.count(e->name) &&
                !cit->second.properties.count(e->name))
                fail(e->pos, "'" + e->name + "' is not a field or "
                             "property of '" + lt + "' in --web");
            if (e->object->kind == TExprKind::Name &&
                !locals.count(e->object->name) &&
                !(curClass &&
                  curClass->fieldTypes.count(e->object->name))) {
                auto sit = classes.find(e->object->name);
                if (sit != classes.end() &&
                    !sit->second.staticFields.count(e->name))
                    fail(e->pos, "'" + e->object->name + "." + e->name +
                                     "' is not a @静态 field of '" +
                                     e->object->name + "' in --web");
            }
        }
        return expr(e->object) + "." + e->name;
    }
    case TExprKind::Call: {
        const TExprPtr& callee = e->object;
        if (!callee) fail(e->pos, "call without callee");
        if (callee->kind == TExprKind::Name) {
            const std::string& n = callee->name;
            if (n == "弹出提示") return "alert(" + args(e->args, e->pos) + ")";
            // 自定义组件内部触发定义事件：触发<事件名>(参数...)
            if (curClass && n.rfind("触发", 0) == 0 &&
                curClass->customEvents.count(n.substr(6))) {
                if (inStatic)
                    fail(e->pos, n + " (custom event trigger) used "
                                     "from a @静态 method");
                return "__事件触发(this, " + jsString(n.substr(6)) +
                       ", [" + args(e->args, e->pos) + "])";
            }
            if (curClass && n == "设置根布局" && curClass->isEntry)
                return "document.body.appendChild((" +
                       args(e->args, e->pos) + ").__el)";
            if (curClass && !inStatic &&
                (curClass->kind == ClassKind::Visual ||
                 curClass->kind == ClassKind::Custom ||
                 curClass->kind == ClassKind::AnnCustom) &&
                (n == "添加组件" || n == "移除组件" ||
                 n == "设置根布局" || n == "取根布局" ||
                 n == "添加CSS样式" || n == "移除CSS样式" ||
                 n == "添加到" || n == "获得焦点" || n == "失去焦点" ||
                 (isTableListDialogMethod(n) &&
                  componentMethodAllowed(curClass->componentBaseType,
                                         n)))) {
                if (isTableListDialogMethod(n))
                    needTableListDialog = true;
                return "this." + n + "(" + args(e->args, e->pos) + ")";
            }
            if (curClass && !inStatic &&
                (curClass->kind == ClassKind::Visual ||
                 curClass->kind == ClassKind::AnnCustom) &&
                !curClass->methods.count(n) &&
                ((curClass->componentTag == "canvas" &&
                  canvasMethodArity(n) >= 0) ||
                 (isMediaTag(curClass->componentTag) &&
                  isMediaMethod(n)))) {
                int arity = canvasMethodArity(n);
                if (arity >= 0 &&
                    static_cast<int>(e->args.size()) != arity)
                    fail(e->pos, "canvas method '" + n + "' takes " +
                                     std::to_string(arity) +
                                     " arguments in --web");
                if (isMediaMethod(n) && !e->args.empty())
                    fail(e->pos, "media method '" + n +
                                     "' takes no arguments in --web");
                return "this." + n + "(" + args(e->args, e->pos) + ")";
            }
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
            if (curClass && !inStatic && isFormMethodName(n)) {
                int arity = formMethodArity(
                    curClass->componentBaseType, n);
                if (arity < 0)
                    fail(e->pos, "component method '" + n +
                                     "' is not supported on '" +
                                     curClass->decl->name +
                                     "' in --web （添加选项/添加选项值/"
                                     "清空选项/取选项个数 are 下拉框 "
                                     "methods; 取文件个数/取文件名/"
                                     "取文件大小/读取文件文本 are "
                                     "文件上传框 methods)");
                if (static_cast<int>(e->args.size()) != arity)
                    fail(e->pos, n + " takes " +
                                     std::to_string(arity) +
                                     " argument(s) in --web");
                usesFormRuntime = true;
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
            if (recv->kind == TExprKind::Name &&
                recv->name == "网页路由" && !locals.count(recv->name)) {
                const std::string& m = callee->name;
                auto argc = [&](size_t lo, size_t hi, const char* shape) {
                    if (e->args.size() < lo || e->args.size() > hi)
                        fail(e->pos, std::string("网页路由.") + m +
                                         " takes " + shape +
                                         " in --web");
                };
                if (m == "跳转") {
                    argc(1, 2, "（页面名） or （页面名， 参数文本）");
                    const TExprPtr& target = e->args[0].expr;
                    if (target && target->kind == TExprKind::Literal &&
                        (target->literalKind == TLiteralKind::String ||
                         target->literalKind ==
                             TLiteralKind::LongString) &&
                        !pageNames.count(target->literalValue)) {
                        std::string known;
                        for (const std::string& n : pageNames)
                            known += (known.empty() ? "" : "、") + n;
                        fail(e->pos, "网页路由.跳转 to unknown page '" +
                                         target->literalValue +
                                         "' in --web (registered: " +
                                         known + ")");
                    }
                    return "__网页路由.跳转(" + args(e->args, e->pos) +
                           ")";
                }
                if (m == "返回") {
                    argc(0, 0, "no arguments");
                    return "__网页路由.返回()";
                }
                if (m == "取当前页面") {
                    argc(0, 0, "no arguments");
                    return "__网页路由.取当前页面()";
                }
                if (m == "取参数") {
                    argc(1, 1, "（参数名）");
                    return "__网页路由.取参数(" +
                           args(e->args, e->pos) + ")";
                }
                if (m == "取参数文本") {
                    argc(0, 0, "no arguments");
                    return "__网页路由.取参数文本()";
                }
                fail(e->pos, "网页路由." + m +
                                 " is not supported in --web （跳转/返回/"
                                 "取当前页面/取参数/取参数文本）");
            }
            if (recv->kind == TExprKind::This &&
                callee->name == "弹出提示")
                return "alert(" + args(e->args, e->pos) + ")";
            if (recv->kind == TExprKind::This && curClass) {
                const std::string& m = callee->name;
                if (m.rfind("触发", 0) == 0 &&
                    curClass->customEvents.count(m.substr(6))) {
                    if (inStatic)
                        fail(e->pos, "本对象." + m +
                                         " (custom event trigger) used "
                                         "from a @静态 method");
                    return "__事件触发(this, " +
                           jsString(m.substr(6)) + ", [" +
                           args(e->args, e->pos) + "])";
                }
                if (curClass->staticMethods.count(m))
                    return curClass->decl->name + "." + m + "(" +
                           args(e->args, e->pos) + ")";
                if ((canvasMethodArity(m) >= 0 || isMediaMethod(m)) &&
                    !curClass->methods.count(m)) {
                    bool tagOk =
                        canvasMethodArity(m) >= 0
                            ? curClass->componentTag == "canvas"
                            : isMediaTag(curClass->componentTag);
                    if (!tagOk)
                        fail(e->pos, "component method '" + m +
                                         "' is only for " +
                                         (canvasMethodArity(m) >= 0
                                              ? "画布"
                                              : "音频框/视频框") +
                                         " in --web, not '" +
                                         curClass->decl->name + "'");
                    int arity = canvasMethodArity(m);
                    if (arity >= 0 &&
                        static_cast<int>(e->args.size()) != arity)
                        fail(e->pos, "canvas method '" + m +
                                         "' takes " +
                                         std::to_string(arity) +
                                         " arguments in --web");
                    if (isMediaMethod(m) && !e->args.empty())
                        fail(e->pos, "media method '" + m +
                                         "' takes no arguments in --web");
                    return "this." + m + "(" + args(e->args, e->pos) +
                           ")";
                }
                if (curClass->isComponentClass &&
                    isTableListDialogMethod(m) &&
                    !curClass->methods.count(m)) {
                    if (!componentMethodAllowed(
                            curClass->componentBaseType, m))
                        fail(e->pos, "component method '" + m +
                                         "' is not in the webpage "
                                         "mapping for '" +
                                         curClass->decl->name +
                                         "' in --web");
                    needTableListDialog = true;
                    return "this." + m + "(" +
                           args(e->args, e->pos) + ")";
                }
                if (curClass->methods.count(m) ||
                    curClass->events.count(m) ||
                    (curClass->isComponentClass &&
                     wrapperMembers().count(m)))
                    return "this." + m + "(" + args(e->args, e->pos) +
                           ")";
                if (isFormMethodName(m)) {
                    int arity = formMethodArity(
                        curClass->componentBaseType, m);
                    if (arity < 0)
                        fail(e->pos, "component method '" + m +
                                         "' is not supported on '" +
                                         curClass->decl->name +
                                         "' in --web （添加选项/"
                                         "添加选项值/清空选项/"
                                         "取选项个数 are 下拉框 "
                                         "methods; 取文件个数/"
                                         "取文件名/取文件大小/"
                                         "读取文件文本 are 文件上传框 "
                                         "methods)");
                    if (static_cast<int>(e->args.size()) != arity)
                        fail(e->pos, m + " takes " +
                                         std::to_string(arity) +
                                         " argument(s) in --web");
                    usesFormRuntime = true;
                    return "this." + m + "(" +
                           args(e->args, e->pos) + ")";
                }
                fail(e->pos, "本对象." + m + " is not a method of '" +
                                 curClass->decl->name + "' in --web");
            }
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
                if (isFormMethodName(callee->name)) {
                    std::string eff =
                        effectiveComponentType(*this, recvType);
                    int arity = formMethodArity(eff, callee->name);
                    if (arity < 0)
                        fail(e->pos, "component method '" +
                                         callee->name +
                                         "' is not supported on " +
                                         recvType +
                                         " in --web （添加选项/"
                                         "添加选项值/清空选项/"
                                         "取选项个数 are 下拉框 "
                                         "methods; 取文件个数/"
                                         "取文件名/取文件大小/"
                                         "读取文件文本 are 文件上传框 "
                                         "methods)");
                    if (static_cast<int>(e->args.size()) != arity)
                        fail(e->pos, callee->name + " takes " +
                                         std::to_string(arity) +
                                         " argument(s) in --web");
                    usesFormRuntime = true;
                    return expr(recv) + "." + callee->name + "(" +
                           args(e->args, e->pos) + ")";
                }
                if (callee->name == "单击" || callee->name == "被单击")
                    return expr(recv) + ".__el.click()";
                std::string baseType = recvType;
                auto baseIt = classes.find(recvType);
                if (baseIt != classes.end() &&
                    !baseIt->second.componentBaseType.empty())
                    baseType = baseIt->second.componentBaseType;
                if (componentMethodAllowed(baseType, callee->name)) {
                    if (isTableListDialogMethod(callee->name))
                        needTableListDialog = true;
                    return expr(recv) + "." + callee->name + "(" +
                           args(e->args, e->pos) + ")";
                }
                if (canvasMethodArity(callee->name) >= 0 ||
                    isMediaMethod(callee->name)) {
                    auto ownCls = classes.find(recvType);
                    bool ownMethod =
                        ownCls != classes.end() &&
                        ownCls->second.methods.count(callee->name);
                    if (!ownMethod) {
                        std::string tag = componentTagOf(*this, recvType);
                        bool tagOk =
                            canvasMethodArity(callee->name) >= 0
                                ? tag == "canvas"
                                : isMediaTag(tag);
                        if (!tagOk)
                            fail(e->pos, "component method '" +
                                             callee->name +
                                             "' is only for " +
                                             (canvasMethodArity(
                                                  callee->name) >= 0
                                                  ? "画布"
                                                  : "音频框/视频框") +
                                             " in --web, not " +
                                             recvType);
                        int arity = canvasMethodArity(callee->name);
                        if (arity >= 0 &&
                            static_cast<int>(e->args.size()) != arity)
                            fail(e->pos, "canvas method '" +
                                             callee->name + "' takes " +
                                             std::to_string(arity) +
                                             " arguments in --web");
                        if (isMediaMethod(callee->name) &&
                            !e->args.empty())
                            fail(e->pos, "media method '" +
                                             callee->name +
                                             "' takes no arguments "
                                             "in --web");
                        return expr(recv) + "." + callee->name + "(" +
                               args(e->args, e->pos) + ")";
                    }
                }
                auto cit = classes.find(recvType);
                if (cit != classes.end() &&
                    cit->second.isComponentClass) {
                    if (cit->second.methods.count(callee->name) ||
                        cit->second.events.count(callee->name))
                        return expr(recv) + "." + callee->name + "(" +
                               args(e->args, e->pos) + ")";
                    if (callee->name.rfind("触发", 0) == 0 &&
                        cit->second.customEvents.count(
                            callee->name.substr(6)))
                        fail(e->pos, "'" + callee->name +
                                         "' triggers a custom event "
                                         "from inside '" + recvType +
                                         "' only; subscribe with "
                                         "事件 字段:" +
                                         callee->name.substr(6) +
                                         "(...) in --web");
                }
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
            // Known-typed receivers: a typo'd method name is a
            // named error, not a silent runtime TypeError.
            {
                std::string lt = localTypeOf(*this, recv);
                if (lt.empty() && recv->kind == TExprKind::Name &&
                    curClass && !locals.count(recv->name)) {
                    auto fit = curClass->fieldTypes.find(recv->name);
                    if (fit != curClass->fieldTypes.end())
                        lt = fit->second;
                }
                auto cit = classes.find(lt);
                bool trigForm =
                    callee->name.rfind("触发", 0) == 0 &&
                    cit != classes.end() &&
                    cit->second.events.count(callee->name.substr(6)) &&
                    !cit->second.isComponentClass;
                if (trigForm)
                    return "__事件触发(" + expr(recv) + ", " +
                           jsString(callee->name.substr(6)) + ", [" +
                           args(e->args, e->pos) + "])";
                if (cit != classes.end() &&
                    !cit->second.methods.count(callee->name) &&
                    !cit->second.events.count(callee->name))
                    fail(e->pos, "'" + callee->name +
                                     "' is not a method of '" + lt +
                                     "' in --web");
                if (recv->kind == TExprKind::Name &&
                    !locals.count(recv->name) &&
                    !(curClass &&
                      curClass->fieldTypes.count(recv->name))) {
                    auto sit = classes.find(recv->name);
                    if (sit != classes.end() &&
                        !sit->second.staticMethods.count(callee->name))
                        fail(e->pos, "'" + recv->name + "." +
                                         callee->name +
                                         "' is not a @静态 method of '" +
                                         recv->name + "' in --web");
                }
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
            std::string created =
                "new __网页组件(document.createElement(" +
                jsString(it->second.tag) + "), " +
                jsString(it->second.inputType) + ", " +
                jsString(it->second.contentKind) + ")";
            if (std::string(it->second.contentKind) == "richtext") {
                usesFormRuntime = true;
                return "__网页富文本(" + created + ")";
            }
            return created;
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
        if (type == "网页" || type == "页面")
            fail(e->pos, "创建 " + type +
                             " is not supported in --web; declare the "
                             "page class （类 X : 页面） and navigate "
                             "with 网页路由.跳转");
        if (type == "网页路由")
            fail(e->pos, "创建 网页路由 is not supported in --web; "
                         "call 网页路由.跳转（页面名） directly");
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
        if (type == "组件")
            return "(" + expr(e->object) + " instanceof __网页组件)";
        fail(e->pos, "属于 " + type + " is not supported in --web");
    }
    case TExprKind::Code: {
        std::string js = embeddedJs(e->javaRawText, e->pos);
        // `= code 表达式;` raw text may carry the trailing ';'.
        size_t last = js.find_last_not_of(" \t\r\n");
        if (last != std::string::npos && js[last] == ';')
            js = js.substr(0, last);
        return "(" + js + ")";
    }
    case TExprKind::Assign: {
        // Validate component property writes by name.
        if (e->object && e->object->kind == TExprKind::Field) {
            std::string recvType =
                componentFieldType(*this, e->object->object);
            if (!recvType.empty() &&
                !propAllowedFor(*this, recvType, e->object->name))
                fail(e->pos, "component property '" + e->object->name +
                                 "' is not in the webpage mapping for " +
                                 recvType);
            if (!recvType.empty() &&
                isReadOnlyMediaProp(e->object->name) &&
                isMediaTag(componentTagOf(*this, recvType)))
                fail(e->pos, "component property '" + e->object->name +
                                 "' is read-only for " + recvType +
                                 " in --web");
            if (e->object->object->kind == TExprKind::This &&
                curClass && isReadOnlyMediaProp(e->object->name) &&
                isMediaTag(curClass->componentTag) &&
                !curClass->fieldTypes.count(e->object->name) &&
                !curClass->properties.count(e->object->name))
                fail(e->pos, "component property '" + e->object->name +
                                 "' is read-only for " +
                                 curClass->decl->name + " in --web");
            // 是否打开 is read-only (dialog open state changes
            // through 显示对话框/显示模态对话框/关闭对话框）.
            if (e->object->name == "是否打开" && !recvType.empty()) {
                auto cls = classes.find(recvType);
                if (cls == classes.end() ||
                    !cls->second.properties.count("是否打开"))
                    fail(e->pos, "component property '是否打开' is "
                                 "read-only for " +
                                     recvType +
                                     " in --web (use 显示对话框/"
                                     "显示模态对话框/关闭对话框）");
            }
            if (e->object->name == "是否打开" &&
                e->object->object->kind == TExprKind::This &&
                curClass && curClass->isComponentClass &&
                !curClass->properties.count("是否打开") &&
                !curClass->fieldTypes.count("是否打开"))
                fail(e->pos, "component property '是否打开' is "
                             "read-only in --web (use 显示对话框/"
                             "显示模态对话框/关闭对话框）");
            if (!recvType.empty() &&
                formPropUse(effectiveComponentType(*this, recvType),
                            e->object->name))
                usesFormRuntime = true;
            if (e->object->object->kind == TExprKind::This &&
                curClass &&
                formPropUse(curClass->componentBaseType,
                            e->object->name))
                usesFormRuntime = true;
        }
        if (e->object && e->object->kind == TExprKind::Name &&
            curClass && !locals.count(e->object->name) &&
            isReadOnlyMediaProp(e->object->name) &&
            isMediaTag(curClass->componentTag) &&
            !curClass->fieldTypes.count(e->object->name) &&
            !curClass->properties.count(e->object->name))
            fail(e->pos, "component property '" + e->object->name +
                             "' is read-only for " +
                             curClass->decl->name + " in --web");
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
        if (type == "网页" || type == "页面" || type == "网页路由")
            fail(s->pos, "local variable type '" + type +
                             "' is not supported in --web; pages are "
                             "reached with 网页路由.跳转（页面名）");
        if (!type.empty() && !basicTypes().count(type) &&
            !componentTable().count(type) && !classes.count(type) &&
            type != "集合" && type != "哈希表" && type != "任务" &&
            type != "变体型" && type != "闭包" && type != "异常" &&
            type != "HTML网页" && type != "自定义组件" &&
            !isWebValueType(type))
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
                 {"按键按下", "keydown"}, {"按键松开", "keyup"},
                 {"开始播放", "play"}, {"播放结束", "ended"},
                 {"关闭", "close"}};
            auto dit = domEvents.find(ev.eventName);
            if (!compType.empty() && dit != domEvents.end() &&
                isMediaEvent(ev.eventName) &&
                !isMediaTag(componentTagOf(*this, compType)))
                fail(s->pos, "component event '" + ev.eventName +
                                 "' is only for 音频框/视频框 in --web, "
                                 "not " +
                                 compType);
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
    case TStmtKind::CodeStmt: {
        if (!s->javaMarker.empty())
            fail(s->pos, "@code(" + s->javaMarker +
                             ") markers are not supported in --web; "
                             "write complete JS in one @code block");
        std::string js = embeddedJs(s->javaRawText, s->pos);
        std::string out = p;
        for (size_t k = 0; k < js.size(); ++k) {
            out += js[k];
            if (js[k] == '\n' && k + 1 < js.size()) out += p;
        }
        size_t last = out.find_last_not_of(" \t\r\n");
        if (last != std::string::npos && out[last] != ';' &&
            out[last] != '}')
            out += ";";
        return out + "\n";
    }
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

struct LayoutItem {
    const TFieldDecl* field;
    LayoutConfig cfg;
    bool userComp;
};

LayoutConfig layoutOf(const Emitter& em, const TFieldDecl& field,
                      const std::string& type,
                      bool userComponent = false,
                      bool userFlex = false) {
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
                   arg.value->kind == TExprKind::ArrayLiteral &&
                   arg.value->elements.empty()) {
            // Empty {} = empty property table (see t_lowering);
            // a non-empty array still fails below.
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
            if (!propAllowedFor(em, type, e.name) &&
                !(userComponent && baseProps().count(e.name)) &&
                !(userFlex && isFlexProp(e.name)))
                fail(e.pos, "@布局配置 property '" + e.name +
                                "' is not in the webpage mapping for " + type);
            if (isReadOnlyMediaProp(e.name) &&
                isMediaTag(componentTagOf(em, type)))
                fail(e.pos, "@布局配置 property '" + e.name +
                                "' is read-only for " + type +
                                " in --web");
            if (e.name == "是否打开")
                fail(e.pos, "@布局配置 property '是否打开' is "
                            "read-only in --web (use 显示对话框/"
                            "显示模态对话框/关闭对话框）");
            if (isTableListDialogProp(e.name))
                em.needTableListDialog = true;
            if (formPropUse(effectiveComponentType(em, type), e.name))
                em.usesFormRuntime = true;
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
// User-class event / exception helpers, emitted only when the
// generated code references them so plain single-page output
// stays byte-identical to the previous release.
const char* kEventHelpersJs = R"JS(// User-class events （定义事件/订阅事件）: per-instance registry.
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

// Does any user code reference 网页路由？ That alone switches a
// single page into router mode so 网页路由.跳转/取参数 work.
bool exprUsesRoute(const TExprPtr& e) {
    if (!e) return false;
    if (e->kind == TExprKind::Name && e->name == "网页路由") return true;
    if (exprUsesRoute(e->object) || exprUsesRoute(e->rhs) ||
        exprUsesRoute(e->index))
        return true;
    for (const auto& a : e->args)
        if (exprUsesRoute(a.expr)) return true;
    for (const auto& el : e->elements)
        if (exprUsesRoute(el)) return true;
    for (const auto& t : e->tableEntries)
        if (exprUsesRoute(t.value)) return true;
    return false;
}
bool stmtsUseRoute(const std::vector<TStmtPtr>& body) {
    for (const auto& s : body) {
        if (exprUsesRoute(s->expr) || exprUsesRoute(s->cond) ||
            exprUsesRoute(s->matchValue) ||
            (s->field.hasInit && exprUsesRoute(s->field.init)) ||
            exprUsesRoute(s->loop.start) || exprUsesRoute(s->loop.end) ||
            exprUsesRoute(s->loop.step) ||
            exprUsesRoute(s->loop.iterable) ||
            exprUsesRoute(s->loop.cond))
            return true;
        if (stmtsUseRoute(s->thenStmts) || stmtsUseRoute(s->elseStmts) ||
            stmtsUseRoute(s->body))
            return true;
        for (const auto& b : s->elseIfs)
            if (exprUsesRoute(b.cond) || stmtsUseRoute(b.stmts))
                return true;
        for (const auto& c : s->cases) {
            for (const auto& m : c.matches)
                if (exprUsesRoute(m)) return true;
            if (stmtsUseRoute(c.stmts)) return true;
        }
        if (s->eventBlock && stmtsUseRoute(s->eventBlock->body))
            return true;
    }
    return false;
}

// One string-literal annotation argument (@页面名([[详情]]) /
// @自定义组件([[section]])); anything else fails by name.
std::string annotationStringArg(const TAnnotation& ann,
                                const std::string& clsName) {
    if (ann.args.size() != 1 || !ann.args[0].name.empty() ||
        !ann.args[0].value ||
        ann.args[0].value->kind != TExprKind::Literal ||
        (ann.args[0].value->literalKind != TLiteralKind::String &&
         ann.args[0].value->literalKind != TLiteralKind::LongString) ||
        !ann.chain.empty())
        fail(ann.pos, "annotation @" + ann.name + " on class '" +
                          clsName +
                          "' takes one long-text argument, e.g. @" +
                          ann.name + "([[值]]) in --web");
    return ann.args[0].value->literalValue;
}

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
)JS";
// Split out so form pages can skip it: defineProperties
// descriptors are not configurable, and the form runtime
// defines type-aware 最小值/最大值/步长 instead. Concatenated
// head+this+tail is byte-identical to the previous chunk.
const char* kGen2MinMaxStepJs = R"JS(  最小值: { get() { return Number(this.__el.min || 0); },
    set(v) { this.__el.min = v; } },
  最大值: { get() { return Number(this.__el.max || 0); },
    set(v) { this.__el.max = v; } },
  步长: { get() { return Number(this.__el.step || 0); },
    set(v) { this.__el.step = v; } },
)JS";
const char* kGen2PropsTailJs = R"JS(});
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

// Canvas/media/embed runtime, emitted only when the program
// creates that element (createElement marker in the generated
// body), so pages using none of them stay byte-identical.
const char* kCanvasJs = R"JS(Object.defineProperties(__网页组件.prototype, {
  画布宽度: { get() { return Number(this.__el.width || 0); },
    set(v) { this.__el.width = v; } },
  画布高度: { get() { return Number(this.__el.height || 0); },
    set(v) { this.__el.height = v; } },
  填充颜色: { get() { return this.__画布上下文().fillStyle; },
    set(v) { this.__画布上下文().fillStyle = v; } },
  描边颜色: { get() { return this.__画布上下文().strokeStyle; },
    set(v) { this.__画布上下文().strokeStyle = v; } },
  线宽: { get() { return Number(this.__画布上下文().lineWidth || 0); },
    set(v) { this.__画布上下文().lineWidth = v; } },
  字体: { get() { return this.__画布上下文().font; },
    set(v) { this.__画布上下文().font = v; } },
});
__网页组件.prototype.__画布上下文 = function () {
  return this.__ctx ?? (this.__ctx = this.__el.getContext("2d"));
};
__网页组件.prototype.清除画布 = function () {
  this.__画布上下文().clearRect(0, 0, this.__el.width, this.__el.height);
};
__网页组件.prototype.填充矩形 = function (x, y, 宽, 高) {
  this.__画布上下文().fillRect(x, y, 宽, 高);
};
__网页组件.prototype.描边矩形 = function (x, y, 宽, 高) {
  this.__画布上下文().strokeRect(x, y, 宽, 高);
};
__网页组件.prototype.绘制线条 = function (x1, y1, x2, y2) {
  const 上下文 = this.__画布上下文();
  上下文.beginPath();
  上下文.moveTo(x1, y1);
  上下文.lineTo(x2, y2);
  上下文.stroke();
};
__网页组件.prototype.填充圆形 = function (x, y, 半径) {
  const 上下文 = this.__画布上下文();
  上下文.beginPath();
  上下文.arc(x, y, 半径, 0, Math.PI * 2);
  上下文.fill();
};
__网页组件.prototype.绘制文本 = function (文本, x, y) {
  this.__画布上下文().fillText(文本, x, y);
};
__网页组件.prototype.设置字体 = function (字体) {
  this.__画布上下文().font = 字体;
};
)JS";

const char* kMediaJs = R"JS(Object.defineProperties(__网页组件.prototype, {
  媒体地址: { get() { return this.__el.src || ""; },
    set(v) { this.__el.src = v; } },
  显示控件: { get() { return !!this.__el.controls; },
    set(v) { this.__el.controls = !!v; } },
  循环播放: { get() { return !!this.__el.loop; },
    set(v) { this.__el.loop = !!v; } },
  自动播放: { get() { return !!this.__el.autoplay; },
    set(v) { this.__el.autoplay = !!v; } },
  静音: { get() { return !!this.__el.muted; },
    set(v) { this.__el.muted = !!v; } },
  当前时间: { get() { return Number(this.__el.currentTime || 0); },
    set(v) { this.__el.currentTime = v; } },
  总时长: { get() { return Number(this.__el.duration || 0); } },
  是否播放中: { get() { return !this.__el.paused && !this.__el.ended; } },
});
__网页组件.prototype.播放 = function () { return this.__el.play(); };
__网页组件.prototype.暂停 = function () { this.__el.pause(); };
)JS";

const char* kEmbedJs = R"JS(Object.defineProperties(__网页组件.prototype, {
  嵌入地址: { get() { return this.__el.src || ""; },
    set(v) { this.__el.src = v; } },
  允许全屏: { get() { return !!this.__el.allowFullscreen; },
    set(v) { this.__el.allowFullscreen = !!v; } },
});
)JS";

// Table/list/dialog/details runtime, emitted only when the
// program uses one of their properties/methods (tracked by
// Emitter::needTableListDialog), so pages not using them stay
// byte-identical. Dialog show/showModal/close are guarded so
// environments without them (old browsers, fake DOMs) fall
// back to setting `open` and dispatching close by hand.
const char* kTableListDialogJs = R"JS(Object.defineProperties(__网页组件.prototype, {
  是否打开: { get() { return !!this.__el.open; } },
  展开: { get() { return !!this.__el.open; },
    set(v) { this.__el.open = !!v; } },
  边框宽度: { get() { return this.__el.style.borderWidth || ""; },
    set(v) { this.__el.style.borderWidth = __网页尺寸(v);
      if (v && !this.__el.style.borderStyle)
        this.__el.style.borderStyle = "solid"; } },
  单元格间距: { get() { return this.__el.style.borderSpacing || ""; },
    set(v) { this.__el.style.borderSpacing = __网页尺寸(v); } },
});
function __网页添加行(表格, 单元格集合, 标签) {
  if (!Array.isArray(单元格集合))
    throw new Error("表格.添加行/添加表头行 需要 集合参数");
  const 行 = document.createElement("tr");
  for (const 值 of 单元格集合) {
    const 格 = document.createElement(标签);
    格.textContent = 值 == null ? "" : String(值);
    行.appendChild(格);
  }
  表格.__el.appendChild(行);
  return new __网页组件(行, "", "text");
}
__网页组件.prototype.添加表头行 = function (单元格集合) {
  return __网页添加行(this, 单元格集合, "th");
};
__网页组件.prototype.添加行 = function (单元格集合) {
  return __网页添加行(this, 单元格集合, "td");
};
__网页组件.prototype.添加数据行 = function (单元格集合) {
  return __网页添加行(this, 单元格集合, "td");
};
function __网页移除子元素(父, 标签集) {
  for (const 子 of Array.from(父.children || []))
    if (标签集.includes(子.tagName)) 父.removeChild(子);
}
__网页组件.prototype.清空表格 = function () {
  __网页移除子元素(this.__el, ["TR", "THEAD", "TBODY", "TFOOT"]);
};
__网页组件.prototype.取行数 = function () {
  if (this.__el.rows) return this.__el.rows.length;
  let 数 = 0;
  for (const 子 of Array.from(this.__el.children || [])) {
    if (子.tagName === "TR") 数++;
    else if (["THEAD", "TBODY", "TFOOT"].includes(子.tagName))
      for (const 行 of Array.from(子.children || []))
        if (行.tagName === "TR") 数++;
  }
  return 数;
};
__网页组件.prototype.添加列表项 = function (文本) {
  const 项 = document.createElement("li");
  项.textContent = 文本 == null ? "" : String(文本);
  this.__el.appendChild(项);
  return new __网页组件(项, "", "text");
};
__网页组件.prototype.清空列表 = function () {
  __网页移除子元素(this.__el, ["LI"]);
};
__网页组件.prototype.取列表项数 = function () {
  let 数 = 0;
  for (const 子 of Array.from(this.__el.children || []))
    if (子.tagName === "LI") 数++;
  return 数;
};
__网页组件.prototype.显示对话框 = function () {
  if (this.__el.open) return;
  if (typeof this.__el.show === "function") this.__el.show();
  else this.__el.open = true;
};
__网页组件.prototype.显示模态对话框 = function () {
  if (this.__el.open) return;
  if (typeof this.__el.showModal === "function") this.__el.showModal();
  else this.__el.open = true;
};
__网页组件.prototype.关闭对话框 = function () {
  if (!this.__el.open) return;
  if (typeof this.__el.close === "function") this.__el.close();
  else {
    this.__el.open = false;
    if (typeof this.__el.dispatchEvent === "function" &&
        typeof Event === "function")
      this.__el.dispatchEvent(new Event("close"));
  }
};
)JS";

// Form-completion runtime, emitted only when the program uses
// it (Emitter::usesFormRuntime): rich text （内容 is innerHTML,
// 纯文本/可编辑）, file access （接受类型/允许多选/取文件*/
 // 读取文件文本）, select options （添加选项/选中索引/...),
// 最大长度, and type-aware 最小值/最大值/步长 (text for
// date/time inputs, number otherwise; replaces the gen2
// number-only accessors, which are then not emitted).
const char* kFormJs = R"JS(function __网页富文本(组件) {
  组件.__el.contentEditable = true;
  return 组件;
}
Object.defineProperties(__网页组件.prototype, {
  内容: {
    get() {
      if (this.__contentKind === "richtext") return this.__el.innerHTML;
      if (this.__contentKind === "value") return this.__el.value;
      if (this.__contentKind === "src") return this.__el.src;
      return this.__el.textContent;
    },
    set(v) {
      if (this.__contentKind === "richtext") this.__el.innerHTML = v;
      else if (this.__contentKind === "value") {
        if (this.__el.type !== "file") this.__el.value = v;
      } else if (this.__contentKind === "src") this.__el.src = v;
      else this.__el.textContent = v;
    } },
  纯文本: {
    get() {
      return this.__el.innerText !== undefined
        ? this.__el.innerText : this.__el.textContent;
    },
    set(v) { this.__el.textContent = v; } },
  可编辑: {
    get() {
      return this.__el.contentEditable === true ||
        this.__el.contentEditable === "true";
    },
    set(v) { this.__el.contentEditable = !!v; } },
  接受类型: { get() { return this.__el.accept || ""; },
    set(v) { this.__el.accept = v; } },
  允许多选: { get() { return !!this.__el.multiple; },
    set(v) { this.__el.multiple = !!v; } },
  最大长度: {
    get() {
      return typeof this.__el.maxLength === "number"
        ? this.__el.maxLength : -1;
    },
    set(v) { this.__el.maxLength = v; } },
  选中索引: { get() { return this.__el.selectedIndex; },
    set(v) { this.__el.selectedIndex = v; } },
  最小值: {
    get() {
      return ["date", "time", "datetime-local", "month", "week"]
          .includes(this.__el.type)
        ? (this.__el.min || "") : Number(this.__el.min || 0);
    },
    set(v) { this.__el.min = v; } },
  最大值: {
    get() {
      return ["date", "time", "datetime-local", "month", "week"]
          .includes(this.__el.type)
        ? (this.__el.max || "") : Number(this.__el.max || 0);
    },
    set(v) { this.__el.max = v; } },
  步长: { get() { return Number(this.__el.step || 0); },
    set(v) { this.__el.step = v; } },
});
__网页组件.prototype.添加选项 = function (文本) {
  this.添加选项值(文本, 文本);
};
__网页组件.prototype.添加选项值 = function (文本, 值) {
  const 选项 = document.createElement("option");
  选项.textContent = 文本;
  选项.value = 值;
  this.__el.appendChild(选项);
};
__网页组件.prototype.清空选项 = function () {
  while (this.__el.firstChild)
    this.__el.removeChild(this.__el.firstChild);
};
__网页组件.prototype.取选项个数 = function () {
  return this.__el.options ? this.__el.options.length
                            : this.__el.children.length;
};
__网页组件.prototype.取文件个数 = function () {
  return this.__el.files ? this.__el.files.length : 0;
};
__网页组件.prototype.取文件名 = function (索引) {
  const 文件 = this.__el.files && this.__el.files[索引];
  return 文件 ? 文件.name : "";
};
__网页组件.prototype.取文件大小 = function (索引) {
  const 文件 = this.__el.files && this.__el.files[索引];
  return 文件 ? 文件.size : 0;
};
__网页组件.prototype.读取文件文本 = function (索引) {
  const 文件 = this.__el.files && this.__el.files[索引];
  if (!文件)
    return Promise.reject(new Error(
      "文件上传框：没有第 " + 索引 + " 个文件（共 " +
      this.取文件个数() + " 个）"));
  return 文件.text();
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
        if (ann.name == "嵌入式代码") {
            if (!ann.args.empty() || !ann.chain.empty())
                fail(ann.pos, "@嵌入式代码 with arguments （语句块标记/"
                              "成对块） is not supported in --web; "
                              "write complete JS with code/@code "
                              "inside the method");
            continue;
        }
        if (ann.name == "静态" || ann.name == "虚拟事件" ||
            ann.name == "虚拟方法" || ann.name == "异步方法")
            continue;
        fail(ann.pos, "annotation @" + ann.name + " on method '" + m.name +
                          "' is not supported in --web");
    }
    if (m.name.rfind("触发", 0) == 0 &&
        model.customEvents.count(m.name.substr(6)))
        fail(m.pos, "method '" + m.name +
                        "' collides with the generated trigger for "
                        "定义事件 " +
                        m.name.substr(6) + " in --web");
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
    } else if (m.bodyKind == TMethodBodyKind::SingleCode) {
        std::string js = em.embeddedJs(m.singleCodeRaw, m.pos);
        size_t last = js.find_last_not_of(" \t\r\n");
        if (last != std::string::npos && js[last] == ';')
            js = js.substr(0, last);
        body = "    return (" + js + ");\n";
    } else {
        fail(m.pos, "method '" + m.name +
                        "' placeholder body (= ...) is not supported "
                        "in --web");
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
            cls.name == "网页" || cls.name == "页面" ||
            cls.name == "网页路由" || cls.name == "控制台" ||
            cls.name == "网页工具" || cls.name == "本地存储" ||
            cls.name == "JSON" || cls.name == "集合" ||
            cls.name == "哈希表" || cls.name == "异常" ||
            cls.name == "闭包" || cls.name == "自定义组件" ||
            cls.name == "HTML网页" || cls.name == "异步调度器" ||
            cls.name == "基本工具" || cls.name == "CSS样式" ||
            cls.name == "图片资源" || cls.name == "遍历器" ||
            cls.name == "集合遍历器" || cls.name == "键值表条目")
            fail(cls.pos, "class name '" + cls.name +
                              "' collides with the webpage 基本库");
        if (em.classes.count(cls.name))
            fail(cls.pos, "duplicate class '" + cls.name + "'");
        ClassModel model;
        model.decl = &cls;
        checkIdent(cls.pos, cls.name, "class");
        em.classes[cls.name] = model;
        userClasses.push_back(&cls);
    }
    // Class annotations (@页面名/@默认页面/@自定义组件) and the
    // direct base kind decide page/component-ness; inheritance
    // through user classes is merged below.
    for (const auto* cls : userClasses) {
        ClassModel& model = em.classes[cls->name];
        std::string annTag;
        for (const auto& ann : cls->annotations) {
            if (ann.name == "页面名") {
                if (model.hasPageNameAnn)
                    fail(ann.pos, "duplicate @页面名 on class '" +
                                      cls->name + "'");
                model.hasPageNameAnn = true;
                model.pageName = annotationStringArg(ann, cls->name);
                if (model.pageName.empty() ||
                    model.pageName.find_first_of("/?# \t\r\n") !=
                        std::string::npos)
                    fail(ann.pos, "@页面名 value '" + model.pageName +
                                      "' on class '" + cls->name +
                                      "' must be non-empty without "
                                      "/ ? # or whitespace (it becomes "
                                      "the #/页面名 hash route)");
            } else if (ann.name == "默认页面") {
                if (!ann.args.empty() || !ann.chain.empty())
                    fail(ann.pos, "@默认页面 on class '" + cls->name +
                                      "' takes no arguments in --web");
                model.isDefaultPage = true;
            } else if (ann.name == "自定义组件") {
                if (model.hasComponentAnn)
                    fail(ann.pos, "duplicate @自定义组件 on class '" +
                                      cls->name + "'");
                model.hasComponentAnn = true;
                if (!ann.args.empty())
                    annTag = annotationStringArg(ann, cls->name);
                else if (!ann.chain.empty())
                    fail(ann.pos, "@自定义组件 on class '" + cls->name +
                                      "' takes no chained suffix in "
                                      "--web");
                if (!annTag.empty()) {
                    bool okTag = (annTag[0] >= 'a' && annTag[0] <= 'z') ||
                                 (annTag[0] >= 'A' && annTag[0] <= 'Z');
                    for (char ch : annTag)
                        okTag = okTag &&
                                ((ch >= 'a' && ch <= 'z') ||
                                 (ch >= 'A' && ch <= 'Z') ||
                                 (ch >= '0' && ch <= '9') || ch == '-');
                    if (!okTag)
                        fail(ann.pos, "@自定义组件 root tag '" + annTag +
                                          "' on class '" + cls->name +
                                          "' is not a valid HTML tag "
                                          "name in --web");
                }
            } else {
                fail(ann.pos, "annotation @" + ann.name + " on class '" +
                                  cls->name +
                                  "' is not supported in --web");
            }
        }
        if (!cls->genericParams.empty())
            fail(cls->pos, "generic class '" + cls->name +
                               "' is not supported in --web");
        std::string base = cls->hasBase ? baseTypeName(cls->base) : "";
        if (base == "网页" || base == "页面" || base == "HTML网页") {
            model.isPage = true;
            model.isEntry = true;
            model.kind = ClassKind::Entry;
        } else if (base == "自定义组件") {
            // Gen2 root-layout form; @自定义组件 annotation is
            // accepted as redundant, a tag argument is not.
            if (!annTag.empty())
                fail(cls->pos, "@自定义组件([[tag]]) on class '" +
                                   cls->name +
                                   "' extending 自定义组件 in --web "
                                   "(the root element comes from "
                                   "设置根布局/根布局 field)");
            model.isComponentClass = true;
            model.kind = ClassKind::Custom;
            model.componentTag = "div";
        } else if (componentTable().count(base)) {
            bool visualBase = base == "可视化组件" ||
                              base == "组件" || base == "布局组件" ||
                              base == "线性布局" || base == "弹性布局";
            // Gen2 visual bases need no annotation; other builtin
            // components only as @自定义组件 (routing form).
            if (!model.hasComponentAnn && !visualBase)
                fail(cls->pos, "base class '" + base + "' of '" +
                                   cls->name +
                                   "' needs @自定义组件 in --web "
                                   "(custom components extend 组件 or "
                                   "a builtin component)");
            model.isComponentClass = true;
            model.kind = model.hasComponentAnn
                             ? ClassKind::AnnCustom
                             : ClassKind::Visual;
            model.componentBaseType = base;
            model.flexBase = base == "布局组件" ||
                             base == "线性布局" || base == "弹性布局";
            const ComponentInfo& info = componentTable().at(base);
            model.componentTag = info.tag;
            model.componentInputType = info.inputType;
            model.componentContentKind = info.contentKind;
            model.componentBaseType = base;
        } else if (!base.empty() && base != "对象" &&
                   !em.classes.count(base)) {
            fail(cls->pos, "base class '" + base + "' of '" + cls->name +
                               "' is not supported in --web (pages "
                               "extend 网页/页面/HTML网页, components "
                               "extend 可视化组件/布局组件/线性布局/"
                               "弹性布局/自定义组件 or a builtin "
                               "component with @自定义组件, plain "
                               "classes extend 对象 or another user "
                               "class)");
        }
        if (!annTag.empty()) {
            model.componentTag = annTag;
            model.componentBaseType = "";
            model.componentInputType = "";
            model.componentContentKind =
                annTag == "img" ? "src"
                : (annTag == "input" || annTag == "textarea" ||
                   annTag == "select")
                    ? "value"
                    : "text";
        }
        if (model.hasComponentAnn && model.isPage)
            fail(cls->pos, "class '" + cls->name +
                               "' is both a page （: 网页/页面） and "
                               "@自定义组件 in --web; pick one");
        if ((model.hasPageNameAnn || model.isDefaultPage) &&
            model.hasComponentAnn)
            fail(cls->pos, "@页面名/@默认页面 on @自定义组件 class '" +
                               cls->name + "' in --web");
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
            } else if (member.kind == TMemberKind::Property) {
                checkIdent(member.pos, member.property.name, "property");
                model.properties.insert(member.property.name);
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
                               ((h.target.empty() || h.target == "本对象")
                                                 ? cls->name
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
                else if (member.method.name == "创建完毕")
                    model.ownReadyMethod = true;
            } else if (member.kind == TMemberKind::Property) {
                checkIdent(member.pos, member.property.name, "property");
                model.properties.insert(member.property.name);
            } else if (member.kind == TMemberKind::EventDecl) {
                checkIdent(member.pos, member.eventDecl.name, "event");
                if (model.isComponentClass &&
                    domEventTable().count(member.eventDecl.name))
                    fail(member.pos, "定义事件 '" +
                                         member.eventDecl.name +
                                         "' collides with the builtin "
                                         "component event of the same "
                                         "name in --web");
                if (!model.ownCustomEvents
                         .insert(member.eventDecl.name)
                         .second)
                    fail(member.pos, "duplicate 定义事件 '" +
                                         member.eventDecl.name +
                                         "' in '" + cls->name + "'");
                model.customEvents.insert(member.eventDecl.name);
                model.events[member.eventDecl.name] =
                    static_cast<int>(member.eventDecl.params.size());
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
                    if (base.isPage) model.isPage = true;
                    if (base.isComponentClass) {
                        if (!model.componentTag.empty() &&
                            model.componentTag != base.componentTag)
                            fail(model.decl->pos,
                                 "@自定义组件 root tag '" +
                                     model.componentTag + "' of '" +
                                     name +
                                     "' differs from base component "
                                     "tag '" +
                                     base.componentTag +
                                     "' in --web (the root element "
                                     "is created by the base class)");
                        model.isComponentClass = true;
                        if (model.componentBaseType.empty())
                            model.componentBaseType =
                                base.componentBaseType;
                        if (model.componentTag.empty()) {
                            model.componentTag = base.componentTag;
                            model.componentInputType =
                                base.componentInputType;
                            model.componentContentKind =
                                base.componentContentKind;
                        }
                    }
                    if (base.isEntry) model.isEntry = true;
                    if (model.kind == ClassKind::Plain &&
                        base.kind != ClassKind::Plain) {
                        model.kind = base.kind;
                        model.isEntry = model.kind == ClassKind::Entry;
                        model.isPage = model.isEntry;
                    }
                    if (base.flexBase) model.flexBase = true;
                    for (const auto& kv : base.fieldTypes)
                        model.fieldTypes.emplace(kv.first, kv.second);
                    model.methods.insert(base.methods.begin(),
                                         base.methods.end());
                    model.staticMethods.insert(base.staticMethods.begin(),
                                               base.staticMethods.end());
                    model.staticFields.insert(base.staticFields.begin(),
                                              base.staticFields.end());
                    model.properties.insert(base.properties.begin(),
                                            base.properties.end());
                    model.customEvents.insert(base.customEvents.begin(),
                                              base.customEvents.end());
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
    }
    // Post-merge validation and component-field computation.
    for (const auto* cls : userClasses) {
        ClassModel& model = em.classes[cls->name];
        if (model.hasComponentAnn && !model.isComponentClass)
            fail(cls->pos, "@自定义组件 class '" + cls->name +
                               "' must extend 组件, 可视化组件, "
                               "自定义组件, a builtin component, or "
                               "another custom component in --web");
        model.isEntry = model.isPage;
        if (model.isPage && model.isComponentClass)
            fail(cls->pos, "class '" + cls->name +
                               "' is both a page and a custom "
                               "component in --web; pick one");
        if ((model.hasPageNameAnn || model.isDefaultPage) &&
            !model.isPage)
            fail(cls->pos, "@页面名/@默认页面 on class '" + cls->name +
                               "' which does not extend 网页/页面 "
                               "in --web");
        if (model.isComponentClass) {
            em.anyCustomComponent = true;
            if (model.kind == ClassKind::Custom) {
                // root-layout form: no wrapper members to shadow
            } else
            for (const auto& member : cls->members) {
                if (member.kind != TMemberKind::Field) continue;
                if (wrapperMembers().count(member.field.name))
                    fail(member.pos, "field '" + member.field.name +
                                         "' in custom component '" +
                                         cls->name +
                                         "' shadows the builtin "
                                         "component member of the same "
                                         "name in --web; rename it");
            }
        }
        for (const auto& kv : model.fieldTypes)
            if (isComponentType(em, kv.second))
                model.componentFields.insert(kv.first);
    }
    // Routable pages: a page class used as another page's base is
    // a shared base page, not itself routable, unless @页面名
    // says otherwise (keeps the old single-entry inheritance
    // shape a single page).
    {
        std::set<std::string> pageBases;
        for (const auto* cls : userClasses) {
            const ClassModel& model = em.classes[cls->name];
            if (model.isPage && !model.baseName.empty())
                pageBases.insert(model.baseName);
        }
        std::map<std::string, std::string> seenPageNames;
        bool anyRouteAnn = false;
        for (const auto* cls : userClasses) {
            ClassModel& model = em.classes[cls->name];
            if (!model.isPage) continue;
            if (model.hasPageNameAnn || model.isDefaultPage)
                anyRouteAnn = true;
            if (pageBases.count(cls->name) && !model.hasPageNameAnn) {
                if (model.isDefaultPage)
                    fail(cls->pos, "@默认页面 on base page '" +
                                       cls->name +
                                       "' which is not routable "
                                       "(it is another page's base); "
                                       "add @页面名 to make it a "
                                       "routable page in --web");
                continue;
            }
            model.isRoutablePage = true;
            if (model.pageName.empty()) model.pageName = cls->name;
            auto dup = seenPageNames.find(model.pageName);
            if (dup != seenPageNames.end())
                fail(cls->pos, "duplicate page name '" + model.pageName +
                                   "' for pages '" + dup->second +
                                   "' and '" + cls->name +
                                   "' in --web; rename one with @页面名");
            seenPageNames[model.pageName] = cls->name;
            em.routablePages.push_back(cls->name);
            em.pageNames.insert(model.pageName);
        }
        if (em.routablePages.empty())
            fail("no entry class found (expected 类 启动页 : 网页, or "
                 "page classes 类 X : 页面 for multi-page routing)");
        std::string defaultPage;
        for (const std::string& name : em.routablePages) {
            if (!em.classes[name].isDefaultPage) continue;
            if (!defaultPage.empty())
                fail(em.classes[name].decl->pos,
                     "multiple @默认页面 pages: '" + defaultPage +
                         "' and '" + name + "' in --web");
            defaultPage = name;
        }
        if (defaultPage.empty()) {
            for (const std::string& name : em.routablePages)
                if (name == "启动页") defaultPage = name;
        }
        if (defaultPage.empty()) defaultPage = em.routablePages[0];
        em.entryName = defaultPage;
        bool usesRoute = false;
        for (const auto* cls : userClasses) {
            for (const auto& member : cls->members) {
                if (member.kind == TMemberKind::Field &&
                    member.field.hasInit &&
                    exprUsesRoute(member.field.init))
                    usesRoute = true;
                if (member.kind == TMemberKind::Method &&
                    (stmtsUseRoute(member.method.body) ||
                     exprUsesRoute(member.method.singleExpr)))
                    usesRoute = true;
                if (member.kind == TMemberKind::Property &&
                    stmtsUseRoute(member.property.body))
                    usesRoute = true;
                if (member.kind == TMemberKind::EventBlock &&
                    stmtsUseRoute(member.eventBlock.body))
                    usesRoute = true;
            }
        }
        em.routerMode = em.routablePages.size() > 1 || anyRouteAnn ||
                        usesRoute;
    }
    // Base-first emission order.
    {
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

    std::string js = "\"use strict\";\n";
    js += kWrapperJs;
    const size_t helpersPos = js.size(); // helpers inserted here
                                          // when referenced below
    // Per page class: listener registrations and 创建完毕 lines
    // (both use the __page placeholder; the driver and the router
    // register functions share them).
    std::map<std::string, std::vector<std::string>> pageRegs;
    std::map<std::string, std::vector<std::string>> pageReady;

    for (const auto* cls : userClasses) {
        const ClassModel& model = em.classes[cls->name];
        bool baseIsPage = !model.baseName.empty() &&
                          em.classes[model.baseName].isPage;
        bool baseIsComponent = !model.baseName.empty() &&
                               em.classes[model.baseName].isComponentClass;
        std::string baseName =
            cls->hasBase ? baseTypeName(cls->base) : "";
        bool directVisual = baseName == "可视化组件" ||
                            baseName == "组件" || baseName == "布局组件" ||
                            baseName == "线性布局" || baseName == "弹性布局";
        bool directCustom = baseName == "自定义组件";
        std::string extendsClause;
        if (!model.baseName.empty())
            extendsClause = " extends " + model.baseName;
        else if (model.isComponentClass &&
                 model.kind != ClassKind::Custom)
            extendsClause = " extends __网页组件";
        js += "class " + cls->name + extendsClause + " {\n";

        // Pre-scan event blocks: validate targets/events and build
        // registration lines before the constructor (custom
        // components register internal listeners in the ctor;
        // pages register in the driver / router).
        std::vector<std::string> ctorListeners;
        bool ownReadyEvent = false;
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::EventBlock) continue;
            const TEventBlock& ev = member.eventBlock;
            for (const auto& ann : ev.annotations) {
                if (ann.name == "嵌入式代码" && ann.args.empty() &&
                    ann.chain.empty())
                    continue;
                fail(ann.pos, "annotation @" + ann.name +
                                  " on an event block is not "
                                  "supported in --web");
            }
            std::string target;
            if (!ev.target)
                target = cls->name; // bare 事件 创建完毕()/事件名()
            else if (ev.target->kind == TExprKind::Name)
                target = ev.target->name == "本对象" ? cls->name
                                                     : ev.target->name;
            else if (ev.target->kind == TExprKind::This)
                target = cls->name;
            else
                fail(member.pos, "event target shape is not supported "
                                 "in --web (field name, 本对象, or "
                                 "bare event name)");
            std::string handler = "__事件_" + target + "_" + ev.eventName;
            {
                std::string key = cls->name + "/" + handler;
                if (em.seenHandlers.count(key))
                    fail(member.pos, "duplicate event handler for '" +
                                         target + ":" + ev.eventName +
                                         "' in --web");
                em.seenHandlers.insert(key);
            }
            if (target == cls->name) {
                if (ev.eventName == "创建完毕") {
                    ownReadyEvent = true;
                    if (model.isPage)
                        pageReady[cls->name].push_back("__page." +
                                                       handler +
                                                       "();\n");
                } else if (model.customEvents.count(ev.eventName)) {
                    // Own 定义事件 handler: registered by
                    // 订阅事件()/订阅事件 本对象 (full user-class
                    // event support); trigger with 触发<名>(...)
                    // or <名>(...).
                } else {
                    fail(member.pos, "class event '" + ev.eventName +
                                         "' is not supported in "
                                         "--web (创建完毕 or a 定义事件 "
                                         "of '" + cls->name + "')");
                }
                continue;
            }
            if (!model.componentFields.count(target))
                continue; // user-class event handler: validated at
                          // emission, registered by 订阅事件
            std::string targetType = model.fieldTypes.at(target);
            auto dom = domEventTable().find(ev.eventName);
            bool isCustomEvent =
                em.classes.count(targetType) &&
                em.classes[targetType].isComponentClass &&
                em.classes[targetType].customEvents.count(ev.eventName);
            if (dom == domEventTable().end() && !isCustomEvent)
                fail(member.pos, "component event '" + ev.eventName +
                                     "' is not supported in --web "
                                     "（被单击/单击/双击/提交/改变/输入/"
                                     "获得焦点/失去焦点/鼠标移入/"
                                     "鼠标移出/按键按下/按键松开/关闭/"
                                     "开始播放/播放结束， or a "
                                     "定义事件 of " +
                                     targetType + ")");
            if (dom != domEventTable().end() &&
                isMediaEvent(ev.eventName) &&
                !isMediaTag(componentTagOf(em, targetType)))
                fail(member.pos, "component event '" + ev.eventName +
                                     "' is only for 音频框/视频框 in "
                                     "--web, not " +
                                     targetType);
            std::string prevent = ev.eventName == "提交"
                                      ? "e.preventDefault(); "
                                      : "";
            if (model.isPage) {
                if (isCustomEvent)
                    pageRegs[cls->name].push_back(
                        "__page." + target + ".__订阅事件(" +
                        jsString(ev.eventName) +
                        ", (...__参数) => { __page." + handler +
                        "(...__参数); });\n");
                else
                    pageRegs[cls->name].push_back(
                        "__page." + target + ".__el.addEventListener(" +
                        jsString(dom->second) + ", (e) => { " + prevent +
                        "__page." + handler + "(e); });\n");
            } else {
                if (isCustomEvent)
                    ctorListeners.push_back(
                        "    this." + target + ".__订阅事件(" +
                        jsString(ev.eventName) +
                        ", (...__参数) => { this." + handler +
                        "(...__参数); });\n");
                else
                    ctorListeners.push_back(
                        "    this." + target +
                        ".__el.addEventListener(" +
                        jsString(dom->second) + ", (e) => { " + prevent +
                        "this." + handler + "(e); });\n");
            }
        }

        // Constructor: component elements first, then field inits,
        // then layout props + DOM attachment (page and custom
        // component classes; component fields elsewhere stay
        // detached until used).
        em.curClass = &model;
        em.inStatic = false;
        em.locals.clear();
        em.localTypes.clear();
        std::string ctor = "  constructor() {\n";
        if (!model.baseName.empty()) {
            ctor += "    super();\n";
        } else if (model.isComponentClass &&
                   model.kind != ClassKind::Custom) {
            ctor += "    super(document.createElement(" +
                    jsString(model.componentTag) + "), " +
                    jsString(model.componentInputType) + ", " +
                    jsString(model.componentContentKind) + ");\n";
            if (model.componentContentKind == "richtext") {
                em.usesFormRuntime = true;
                ctor += "    this.__el.contentEditable = true;\n";
            }
            if (model.flexBase)
                ctor += "    this.__el.style.display = \"flex\";\n";
        }
        if (model.isComponentClass && !baseIsComponent)
            ctor += "    this.__事件表 = {};\n";
        if (directVisual && model.kind == ClassKind::Visual)
            ctor += "    this.__已挂载 = false;\n"
                    "    this.__待挂载子组件 = [];\n";
        if (directCustom)
            ctor += "    this.__root = null;\n"
                    "    this.__已挂载 = false;\n"
                    "    this.__待挂载子组件 = [];\n";
        if (em.routerMode && model.isPage && !baseIsPage) {
            ctor += "    this.__容器 = document.createElement(\"div\");\n";
            ctor += "    this.__容器.style.display = \"none\";\n";
            ctor += "    document.body.appendChild(this.__容器);\n";
        }
        std::vector<LayoutItem> layout;
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::Field) continue;
            const TFieldDecl& f = member.field;
            std::string type = f.hasType ? baseTypeName(f.type) : "";
            bool isComponent = componentTable().count(type) != 0;
            auto typeIt = em.classes.find(type);
            bool userComp = typeIt != em.classes.end() &&
                            typeIt->second.isComponentClass;
            bool userFlex =
                typeIt != em.classes.end() && typeIt->second.flexBase;
            if (hasAnn(f.annotations, "静态") && !isComponent && !userComp)
                continue; // emitted as a JS static field below
            LayoutConfig cfg = layoutOf(em, f, type, userComp, userFlex);
            if (isComponent) {
                if (f.hasInit)
                    fail(f.pos, "component field '" + f.name +
                                    "' must not have an initializer in --web");
                if (hasAnn(f.annotations, "静态"))
                    fail(f.pos, "component field '" + f.name +
                                    "' must not be @静态 in --web");
                auto builtin = componentTable().find(type);
                if (builtin != componentTable().end()) {
                    const ComponentInfo& info = builtin->second;
                    ctor += "    this." + f.name +
                            " = new __网页组件(document.createElement(" +
                            jsString(info.tag) + "), " +
                            jsString(info.inputType) + ", " +
                            jsString(info.contentKind) + ");\n";
                    if (std::string(info.contentKind) == "richtext") {
                        em.usesFormRuntime = true;
                        ctor += "    this." + f.name +
                                ".__el.contentEditable = true;\n";
                    }
                    if (info.flex)
                        ctor += "    this." + f.name +
                                ".__el.style.display = \"flex\";\n";
                }
                layout.push_back({&f, cfg, false});
            } else if (userComp) {
                if (hasAnn(f.annotations, "静态"))
                    fail(f.pos, "component field '" + f.name +
                                    "' must not be @静态 in --web");
                ctor += "    this." + f.name + " = " +
                        (f.hasInit ? em.expr(f.init)
                                   : "new " + type + "()") +
                        ";\n";
                layout.push_back({&f, cfg, true});
            } else {
                if (!cfg.props.empty() || cfg.isRoot || !cfg.parent.empty())
                    fail(f.pos, "@布局配置 on non-component field '" +
                                    f.name + "' (type " + type + ")");
                if (type == "网页" || type == "页面" ||
                    type == "网页路由")
                    fail(f.pos, "field '" + f.name + "' type '" + type +
                                    "' is not supported in --web; "
                                    "pages are reached with "
                                    "网页路由.跳转（页面名）");
                if (!type.empty() && !basicTypes().count(type) &&
                    !em.classes.count(type) && type != "集合" &&
                    type != "哈希表" && type != "任务" &&
                    type != "变体型" && type != "闭包" &&
                    type != "异常" && !isWebValueType(type) &&
                    type != "自定义组件" && type != "HTML网页")
                    fail(f.pos, "field '" + f.name + "' type '" + type +
                                    "' is not supported in --web");
                ctor += "    this." + f.name + " = " +
                        (f.hasInit ? em.expr(f.init)
                                   : defaultInitFor(type)) +
                        ";\n";
            }
        }
        if (model.isPage || model.isComponentClass) {
            std::string rootName;
            for (const auto& item : layout)
                if (item.cfg.isRoot && rootName.empty())
                    rootName = item.field->name;
            for (const auto& item : layout) {
                const TFieldDecl& f = *item.field;
                const LayoutConfig& cfg = item.cfg;
                if (cfg.isRoot && model.kind == ClassKind::AnnCustom)
                    fail(f.pos, "根布局 on field '" + f.name +
                                    "' inside @自定义组件 '" +
                                    cls->name +
                                    "' in --web (internal components "
                                    "attach to the component root "
                                    "element by default)");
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
                                       pc->second.isComponentClass;
                        }
                    }
                    if (!parentOk)
                        fail(f.pos, "父布局 '" + cfg.parent + "' of '" +
                                        f.name +
                                        "' is not a component field");
                    if (cfg.parent == f.name)
                        fail(f.pos, "父布局 of '" + f.name + "' is itself");
                    parentEl = "this." + cfg.parent + ".__el";
                } else if (!cfg.isRoot && !rootName.empty() &&
                           rootName != f.name) {
                    parentEl = "this." + rootName + ".__el";
                } else if (model.isComponentClass &&
                           model.kind != ClassKind::Custom) {
                    parentEl = "this.__el";
                } else if (model.kind == ClassKind::Custom) {
                    parentEl = ""; // detached until mounted / root set
                } else if (em.routerMode) {
                    parentEl = "this.__容器";
                } else {
                    parentEl = "document.body";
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
                         "@布局配置 is only supported on page "
                         "（: 网页/页面） and component classes "
                         "in --web");
        }
        for (const std::string& line : ctorListeners) ctor += line;
        if (model.kind == ClassKind::AnnCustom) {
            // 创建完毕： method form runs once, in the most-derived
            // component constructor; event form runs per class,
            // base first (subclass fields are not yet initialized
            // during the base handler).
            if (model.methods.count("创建完毕"))
                ctor += "    if (this.constructor === " + cls->name +
                        ") this.创建完毕();\n";
            if (ownReadyEvent)
                ctor += "    this.__事件_" + cls->name +
                        "_创建完毕();\n";
        } else if (model.kind == ClassKind::Visual ||
                   model.kind == ClassKind::Custom) {
            // Gen2 mount lifecycle: 创建完毕 runs on __挂载 (a
            // rootless Custom sets its root inside 创建完毕, so
            // it runs at construction instead).
            bool hasReadyMethod = model.methods.count("创建完毕") != 0;
            if (hasReadyMethod || ownReadyEvent) {
                ctor += "    this.__创建完毕回调 = () => {\n";
                if (hasReadyMethod)
                    ctor += "      if (typeof this.创建完毕 === "
                            "\"function\") this.创建完毕();\n";
                if (ownReadyEvent)
                    ctor += "      this.__事件_" + cls->name +
                            "_创建完毕();\n";
                ctor += "    };\n";
                bool hasRootField = false;
                for (const auto& item : layout)
                    if (item.cfg.isRoot) hasRootField = true;
                if (model.kind == ClassKind::Custom && !hasRootField)
                    ctor += "    this.__创建完毕已调用 = true;\n"
                            "    this.__创建完毕回调();\n";
            }
        }
        ctor += "  }\n";
        js += ctor;
        for (const auto& member : cls->members) {
            if (member.kind != TMemberKind::Field) continue;
            const TFieldDecl& f = member.field;
            if (!hasAnn(f.annotations, "静态")) continue;
            std::string type = f.hasType ? baseTypeName(f.type) : "";
            if (isComponentType(em, type))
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

        // Members: methods, properties, event handler methods.
        for (const auto& member : cls->members) {
            switch (member.kind) {
            case TMemberKind::Field:
                break;
            case TMemberKind::Method:
                js += emitMethod(em, model, member.method);
                break;
            case TMemberKind::Property: {
                const TPropertyDecl& p = member.property;
                for (const auto& ann : p.annotations) {
                    if (ann.name == "嵌入式代码" && ann.args.empty() &&
                        ann.chain.empty())
                        continue;
                    fail(ann.pos, "annotation @" + ann.name +
                                      " on property '" + p.name +
                                      "' is not supported in --web");
                }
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
                fail(member.pos, "@code block at class level in '" +
                                     cls->name +
                                     "' is not supported in --web; "
                                     "put embedded JS inside a method "
                                     "with code/@code");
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
                    ((target.empty() || target == "本对象") ? cls->name : target) +
                    "_" + ev.eventName;
                js += "  " + handler + "(" + params + ") {\n" +
                      em.stmts(ev.body, 2) + "  }\n";
                bool selfTarget =
                    target.empty() || target == cls->name ||
                    target == "本对象";
                if (selfTarget && ev.eventName == "创建完毕") {
                    // Registered by the page driver (pre-scan).
                } else if (model.componentFields.count(target)) {
                    // DOM / custom-component listener registered
                    // by the pre-scan (page driver or ctor).
                } else if (selfTarget) {
                    if (!model.events.count(ev.eventName))
                        fail(member.pos, "event '" + ev.eventName +
                                             "' is not declared （定义事件） "
                                             "in '" + cls->name + "'");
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
            } else if (directVisual &&
                       model.kind == ClassKind::Visual &&
                       !ownMethods.count("__挂载")) {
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
        js += injected + "}\n";
    }

    if (em.anyCustomComponent) {
        js += "__网页组件.prototype.__订阅事件 = function(名,  处理) {\n"
              "  const 表 = this.__事件表 || (this.__事件表 = {});\n"
              "  (表[名] || (表[名] = [])).push(处理);\n"
              "};\n"
              "__网页组件.prototype.__触发事件 = function(名,  ...参数) {\n"
              "  const 表 = this.__事件表 || {};\n"
              "  for (const 处理 of 表[名] || []) 处理(...参数);\n"
              "};\n";
    }

    // Registration + ready lines for one page instance, base
    // classes first; listeners before 创建完毕 so a ready handler
    // may click its own buttons.
    auto pageDriverLines = [&](const std::string& pageClass) {
        std::vector<std::string> chain;
        for (std::string at = pageClass; !at.empty();
             at = em.classes[at].baseName)
            chain.push_back(at);
        std::string regs, ready;
        bool readyMethod = false;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            for (const std::string& line : pageRegs[*it]) regs += line;
            for (const std::string& line : pageReady[*it])
                ready += line;
            if (em.classes[*it].ownReadyMethod) readyMethod = true;
        }
        if (readyMethod) ready = "__page.创建完毕();\n" + ready;
        return regs + ready;
    };

    if (!em.routerMode) {
        js += "const __page = new " + em.entryName + "();\n";
        js += pageDriverLines(em.entryName);
    } else {
        for (const std::string& pageClass : em.routablePages) {
            js += "function __注册页面_" + pageClass + "(__page) {\n";
            js += pageDriverLines(pageClass);
            js += "}\n";
        }
        js += "const __网页页面表 = new Map([";
        for (size_t i = 0; i < em.routablePages.size(); ++i) {
            const std::string& pageClass = em.routablePages[i];
            if (i) js += ", ";
            js += "[" + jsString(em.classes[pageClass].pageName) +
                  ", () => new " + pageClass + "()]";
        }
        js += "]);\n";
        js += "const __网页页面注册表 = new Map([";
        for (size_t i = 0; i < em.routablePages.size(); ++i) {
            const std::string& pageClass = em.routablePages[i];
            if (i) js += ", ";
            js += "[" + jsString(em.classes[pageClass].pageName) +
                  ", __注册页面_" + pageClass + "]";
        }
        js += "]);\n";
        js += "const __网页默认页面 = " +
              jsString(em.classes[em.entryName].pageName) + ";\n";
        js += R"JS(const __网页页面实例 = new Map();
let __网页当前页面名 = "";
let __网页当前参数 = new URLSearchParams("");
function __网页显示页面(名,  参数文本) {
  if (!__网页页面表.has(名))
    throw new Error("网页路由：未知页面 " + 名);
  const 旧页 = __网页页面实例.get(__网页当前页面名);
  if (旧页 && __网页当前页面名 !== 名) {
    旧页.__容器.style.display = "none";
    if (旧页.页面隐藏) 旧页.页面隐藏();
  }
  let 页 = __网页页面实例.get(名);
  if (!页) {
    页 = __网页页面表.get(名)();
    __网页页面实例.set(名,  页);
    __网页页面注册表.get(名)(页);
  }
  __网页当前页面名 = 名;
  __网页当前参数 = new URLSearchParams(参数文本 || "");
  页.__容器.style.display = "";
  if (页.页面显示) 页.页面显示();
}
function __网页解析哈希() {
  const 哈希 = location.hash.startsWith("#/") ? location.hash.slice(2) : "";
  const 问号 = 哈希.indexOf("?");
  const 原名 = 问号 >= 0 ? 哈希.slice(0, 问号) : 哈希;
  const 参数 = 问号 >= 0 ? 哈希.slice(问号 + 1) : "";
  let 名 = 原名;
  try { 名 = decodeURIComponent(原名); } catch (e) { 名 = 原名; }
  if (__网页页面表.has(名)) __网页显示页面(名,  参数);
  else __网页显示页面(__网页默认页面,  参数);
}
const __网页路由 = {
  跳转(名,  参数) {
    if (!__网页页面表.has(名))
      throw new Error("网页路由.跳转：未知页面 " + 名 +
        "(已注册：" + [...__网页页面表.keys()].join("、") + ")");
    const 目标 = "#/" + encodeURIComponent(名) +
      (参数 ? "?" + 参数 : "");
    if (location.hash === 目标) __网页解析哈希();
    else location.hash = 目标;
  },
  返回() { history.back(); },
  取当前页面() { return __网页当前页面名; },
  取参数(名) { return __网页当前参数.get(名) ?? ""; },
  取参数文本() { return __网页当前参数.toString(); }
};
window.addEventListener("hashchange", __网页解析哈希);
__网页解析哈希();
)JS";
    }

    {
        // Conditional runtime chunks (gen2 props/mount/scheduler/
        // iterator + event/exception helpers): searched in the
        // generated body only, inserted after the wrapper, so
        // pages using none of them stay byte-identical.
        std::string body = js.substr(helpersPos);
        std::string chunks;
        static const char* markers[] = {
            "边距", "CSS样式", "权重", "纵向布局", "对齐方式",
            "间距", "换行", "数值", "最小值", "最大值", "步长",
            "添加CSS样式", "移除CSS样式", "设置根布局", "取根布局",
            "添加到",
        };
        bool needProps = false;
        for (const char* m : markers)
            if (body.find(m) != std::string::npos) needProps = true;
        if (needProps) {
            chunks += kGen2PropsJs;
            if (!em.usesFormRuntime) chunks += kGen2MinMaxStepJs;
            chunks += kGen2PropsTailJs;
        }
        if (em.usesFormRuntime) chunks += kFormJs;
        if (body.find("__挂载") != std::string::npos)
            chunks += kGen2MountJs;
        if (body.find("createElement(\"canvas\")") !=
            std::string::npos)
            chunks += kCanvasJs;
        if (body.find("createElement(\"audio\")") !=
                std::string::npos ||
            body.find("createElement(\"video\")") !=
                std::string::npos)
            chunks += kMediaJs;
        if (body.find("createElement(\"iframe\")") !=
            std::string::npos)
            chunks += kEmbedJs;
        if (em.needTableListDialog) chunks += kTableListDialogJs;
        if (body.find("__异步调度器") != std::string::npos)
            chunks += kSchedulerJs;
        if (body.find("__集合遍历器") != std::string::npos)
            chunks += kIteratorJs;
        if (body.find("__事件订阅(") != std::string::npos ||
            body.find("__事件取消(") != std::string::npos ||
            body.find("__事件触发(") != std::string::npos ||
            body.find("__抛出值(") != std::string::npos ||
            body.find("__异常信息(") != std::string::npos)
            chunks += kEventHelpersJs;
        js.insert(helpersPos, chunks);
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
