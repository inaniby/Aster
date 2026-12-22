// Manifest declaration handling: record consumption (@附加权限 /
// @附加清单 in its three decided forms, themes, @全局应用),
// validation, and building the manifest Node tree that axml::encode
// turns into binary AndroidManifest.xml. Carriers are named as the
// user decided: 安卓原生窗口 (NativeActivity) and 安卓窗口
// (Activity).
#include "manifest/manifest.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>

#include "manifest/axml.h"
#include "manifest/internal.h"
#include "manifest/xml.h"

namespace aster::manifest {
namespace {

using namespace detail;

bool isIdentSegment(const std::string& s, bool allowDigitStart) {
    if (s.empty()) return false;
    unsigned char first = static_cast<unsigned char>(s[0]);
    if (!std::isalpha(first) && first != '_' &&
        !(allowDigitStart && std::isdigit(first)))
        return false;
    for (char ch : s) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (!std::isalnum(c) && c != '_') return false;
    }
    return true;
}

std::vector<std::string> splitDots(const std::string& s) {
    std::vector<std::string> parts;
    size_t begin = 0;
    for (;;) {
        size_t dot = s.find('.', begin);
        parts.push_back(s.substr(
            begin, dot == std::string::npos ? dot : dot - begin));
        if (dot == std::string::npos) break;
        begin = dot + 1;
    }
    return parts;
}

std::string recordWhere(const Record& r) {
    std::string where = "manifest record " + r.kind;
    if (!r.owner.empty()) where += " on " + r.owner;
    if (r.line) where += " (line " + std::to_string(r.line) + ")";
    return where;
}

// Mount values: the three decided forms (manifest / application /
// activity / queries) plus the 结绳语法 documented 节点 values
// (P6 third segment, 组件/安卓_浏览框组件.t): "default" and
// "application" mount a component fragment inside <application>,
// "application.property" sets attributes on <application>,
// "component.property" sets attributes on component elements
// (activity/service/receiver/provider), "component.child" mounts
// child nodes inside component elements.
bool isValidMount(const std::string& mount) {
    return mount == "manifest" || mount == "application" ||
           mount == "activity" || mount == "queries" ||
           mount == "default" || mount == "application.property" ||
           mount == "component.property" ||
           mount == "component.child";
}

bool isPropertyMount(const std::string& mount) {
    return mount == "application.property" ||
           mount == "component.property";
}

void checkMount(const std::string& mount, const std::string& where) {
    if (!isValidMount(mount))
        throw Error(where + ": illegal @附加清单 mount '" + mount +
                    "' (expected manifest, application, activity, "
                    "queries, default, application.property, "
                    "component.property or component.child)");
}

// Split one @附加清单 record value into fragment content and mount.
// Decided forms (user, 2026-12-10): no node defaults to
// "application"; the named form 节点="..." and the chained form
// .节点("...") are both accepted. P3 lowering renders them as
//   <.../> [节点=application]      (default)
//   <.../> [节点=activity]         (named, rendered by lowering)
//   <.../>.节点(manifest)          (chained)
// The unrendered spellings 节点="activity" / .节点("activity") are
// accepted too so either rendering works.
std::pair<std::string, std::string> splitFragmentValue(
    const std::string& valueIn, const std::string& where) {
    std::string value = trim(valueIn);
    auto unquote = [](std::string s) {
        s = trim(s);
        if (s.size() >= 2 &&
            ((s.front() == '"' && s.back() == '"') ||
             (s.front() == '\'' && s.back() == '\'')))
            return s.substr(1, s.size() - 2);
        return s;
    };
    // Chained form: <.../>.节点(manifest) / .节点("manifest")
    size_t chain = value.rfind(".节点(");
    if (chain != std::string::npos && !value.empty() &&
        value.back() == ')') {
        std::string mount =
            unquote(value.substr(chain + 8, value.size() - chain - 9));
        std::string content = trim(value.substr(0, chain));
        if (!content.empty() && content.back() == '>')
            return {content, mount};
    }
    // Bracketed form: <.../> [节点=activity]
    if (!value.empty() && value.back() == ']') {
        size_t open = value.rfind("[节点=");
        if (open != std::string::npos) {
            std::string mount = unquote(
                value.substr(open + 8, value.size() - open - 9));
            return {trim(value.substr(0, open)), mount};
        }
    }
    // Bare named form: <.../> 节点="activity" / 节点=activity
    size_t named = value.rfind("节点=");
    if (named != std::string::npos && named > 0 &&
        std::isspace(static_cast<unsigned char>(value[named - 1]))) {
        std::string content = trim(value.substr(0, named));
        if (!content.empty() && content.back() == '>')
            return {content, unquote(value.substr(named + 7))};
    }
    (void)where;
    return {value, "application"};
}

void setOnce(std::string& slot, const std::string& value,
             const std::string& what, const std::string& where) {
    if (value.empty())
        throw Error(where + ": " + what + " has an empty value");
    if (!slot.empty() && slot != value)
        throw Error(where + ": conflicting " + what + " '" + value +
                    "' (already '" + slot + "')");
    slot = value;
}

bool hasIntentFilter(const Node& node) {
    for (const Node& child : node.children)
        if (child.name == "intent-filter") return true;
    return false;
}

// Expand relative component names in place and enforce the
// Android 12+ rule: a component with an intent-filter must declare
// android:exported explicitly or installation fails.
void prepareComponent(Node& node, const std::string& packageName,
                      const std::string& where) {
    std::string name = node.attribute("android:name");
    if (name.empty())
        throw Error(where + ": <" + node.name +
                    "> has no android:name");
    setAttribute(node, "android:name", expandClassName(packageName, name));
    std::string target = node.attribute("android:targetActivity");
    if (!target.empty())
        setAttribute(node, "android:targetActivity",
                     expandClassName(packageName, target));
    // P6 batch 3: an accessibility service (工具类/安卓_无障碍.t
    // fragment) is bound by the system and protected by
    // BIND_ACCESSIBILITY_SERVICE; Android requires exported=true
    // for it, so the platform rule fills it in when omitted.
    if (node.name == "service" &&
        node.attribute("android:permission") ==
            "android.permission.BIND_ACCESSIBILITY_SERVICE" &&
        !hasAttribute(node, "android:exported"))
        setAttribute(node, "android:exported", "true");
    if (hasIntentFilter(node) && !hasAttribute(node, "android:exported"))
        throw Error(where + ": <" + node.name + " android:name=\"" +
                    node.attribute("android:name") +
                    "\"> has an <intent-filter> but no android:exported "
                    "(required since Android 12; installation would fail)");
}

void prepareComponentsUnder(Node& parent, const std::string& packageName,
                            const std::string& where) {
    for (Node& child : parent.children)
        if (isComponentTag(child.name))
            prepareComponent(child, packageName, where);
}

// android:configChanges is a flag set, not a scalar: a
// component.property fragment declaring the changes it handles
// must UNION with the carrier's generated value, never replace
// it. Replacement silently dropped the carrier's density /
// screenLayout / smallestScreenSize bits (device72: the
// 浏览框组件 fragment "orientation|screenSize|keyboardHidden|
// uiMode" overwrote the generated 0x1F90 with 0x6A0, and the
// activity then ran in density-compat scaling on a 420dpi
// virtual display -- resources/metrics reported 320dpi and
// a11y bounds px no longer matched display touch px).
// Values arrive as flag names joined by '|' or as a hex/dec
// integer; unknown names are a named error.
uint32_t parseConfigChanges(const std::string& value,
                            const std::string& where) {
    static const std::map<std::string, uint32_t> flags = {
        {"mcc", 0x0001}, {"mnc", 0x0002}, {"locale", 0x0004},
        {"touchscreen", 0x0008}, {"keyboard", 0x0010},
        {"keyboardHidden", 0x0020}, {"navigation", 0x0040},
        {"orientation", 0x0080}, {"screenLayout", 0x0100},
        {"uiMode", 0x0200}, {"screenSize", 0x0400},
        {"smallestScreenSize", 0x0800}, {"density", 0x1000},
        {"layoutDirection", 0x2000}, {"colorMode", 0x4000},
        {"fontScale", 0x40000000u},
    };
    std::string text = trim(value);
    if (text.empty())
        throw Error(where + ": empty android:configChanges value");
    if (text[0] >= '0' && text[0] <= '9') {
        try {
            size_t used = 0;
            unsigned long v = std::stoul(text, &used, 0);
            if (used != text.size()) throw std::invalid_argument("");
            return uint32_t(v);
        } catch (...) {
            throw Error(where + ": invalid android:configChanges '" +
                        value + "'");
        }
    }
    uint32_t out = 0;
    size_t begin = 0;
    for (;;) {
        size_t bar = text.find('|', begin);
        std::string name = trim(text.substr(
            begin, bar == std::string::npos ? bar : bar - begin));
        auto it = flags.find(name);
        if (it == flags.end())
            throw Error(where + ": unknown android:configChanges "
                                "flag '" +
                        name + "'");
        out |= it->second;
        if (bar == std::string::npos) break;
        begin = bar + 1;
    }
    return out;
}

std::string formatConfigChanges(uint32_t value) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%X", value);
    return buf;
}

// Apply one component.property attribute; configChanges unions
// with any value already on the element.
void applyComponentProp(Node& node, const std::string& name,
                        const std::string& value,
                        const std::string& where) {
    if (name == "android:configChanges") {
        std::string existing = node.attribute(name);
        uint32_t merged = parseConfigChanges(value, where);
        if (!existing.empty())
            merged |= parseConfigChanges(existing, where);
        setAttribute(node, name, formatConfigChanges(merged));
        return;
    }
    setAttribute(node, name, value);
}

}  // namespace

bool isValidPackageName(const std::string& name) {
    std::vector<std::string> parts = splitDots(name);
    if (parts.size() < 2) return false;
    for (const std::string& part : parts)
        if (!isIdentSegment(part, false)) return false;
    return true;
}

bool isValidPermissionName(const std::string& name) {
    std::vector<std::string> parts = splitDots(name);
    if (parts.size() < 2) return false;
    for (const std::string& part : parts)
        if (!isIdentSegment(part, false)) return false;
    return true;
}

Node parseFragment(const std::string& content, const std::string& mount) {
    checkMount(mount, "manifest fragment");
    std::string text = trim(content);
    if (isPropertyMount(mount)) {
        // Attribute-list fragment, e.g.
        // `android:configChanges="orientation|screenSize"`. Parse it
        // wrapped in a synthetic element; the attributes are what
        // the caller applies to the target element.
        if (text.empty())
            throw Error("manifest fragment for mount '" + mount +
                        "' is empty (expected attributes such as "
                        "android:configChanges=\"...\")");
        if (text[0] == '<')
            return xml::parse(text, "manifest fragment (mount " +
                                        mount + ")");
        return xml::parse("<fragment " + text + " />",
                          "manifest fragment (mount " + mount + ")");
    }
    if (text.empty() || text[0] != '<')
        throw Error(
            "manifest fragment for mount '" + mount +
            "' is not an XML element: '" + text +
            "' (a constant reference such as 常用清单属性.X must be "
            "resolved to XML text by lowering before it reaches the "
            "manifest module)");
    return xml::parse(text, "manifest fragment (mount " + mount + ")");
}

// @主题配置 item aliases (结绳语法 alias table) and the Android
// item names they map to; ids are android.R.attr public
// constants (verified against android.jar R$attr, 2026-12-13).
uint32_t themeAttrId(const std::string& name) {
    static const std::map<std::string, uint32_t> table = {
        {"主题色", 0x01010433},       // colorPrimary
        {"colorPrimary", 0x01010433},
        {"强调色", 0x01010434},       // colorPrimaryDark
        {"colorPrimaryDark", 0x01010434},
        {"组件选中色", 0x01010435},   // colorAccent
        {"colorAccent", 0x01010435},
        {"按钮背景色", 0x0101042b},   // colorButtonNormal
        {"colorButtonNormal", 0x0101042b},
        {"组件前景色", 0x01010030},   // colorForeground
        {"colorForeground", 0x01010030},
        {"组件背景色", 0x01010031},   // colorBackground
        {"colorBackground", 0x01010031},
        {"组件默认色", 0x01010429},   // colorControlNormal
        {"colorControlNormal", 0x01010429},
        {"状态栏颜色", 0x01010451},   // statusBarColor
        {"statusBarColor", 0x01010451},
        {"导航栏颜色", 0x01010452},   // navigationBarColor
        {"navigationBarColor", 0x01010452},
        {"窗口背景色", 0x01010054},   // windowBackground
        {"windowBackground", 0x01010054},
        {"文本主题色", 0x01010036},   // textColorPrimary
        {"textColorPrimary", 0x01010036},
    };
    auto it = table.find(name);
    return it == table.end() ? 0 : it->second;
}

// #RGB / #ARGB / #RRGGBB / #AARRGGBB -> ARGB word.
bool parseThemeColor(const std::string& text, uint32_t& argb) {
    if (text.size() < 2 || text[0] != '#') return false;
    std::string hex = text.substr(1);
    for (char c : hex)
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    auto nib = [](char c) -> uint32_t {
        if (c >= '0' && c <= '9') return uint32_t(c - '0');
        if (c >= 'a' && c <= 'f') return uint32_t(c - 'a' + 10);
        return uint32_t(c - 'A' + 10);
    };
    auto byteAt = [&](size_t i) {
        return (nib(hex[i]) << 4) | nib(hex[i + 1]);
    };
    if (hex.size() == 3) {
        argb = 0xff000000u | (nib(hex[0]) * 0x11u << 16) |
               (nib(hex[1]) * 0x11u << 8) | nib(hex[2]) * 0x11u;
    } else if (hex.size() == 4) {
        argb = (nib(hex[0]) * 0x11u << 24) |
               (nib(hex[1]) * 0x11u << 16) |
               (nib(hex[2]) * 0x11u << 8) | nib(hex[3]) * 0x11u;
    } else if (hex.size() == 6) {
        argb = 0xff000000u | (byteAt(0) << 16) | (byteAt(2) << 8) |
               byteAt(4);
    } else if (hex.size() == 8) {
        argb = (byteAt(0) << 24) | (byteAt(2) << 16) |
               (byteAt(4) << 8) | byteAt(6);
    } else {
        return false;
    }
    return true;
}

// Pull a trailing " [key=value]" group (lowering's rendering of
// named annotation arguments) out of a record value.
bool extractBracket(std::string& value, const std::string& key,
                    std::string& out) {
    std::string marker = " [" + key + "=";
    size_t at = value.rfind(marker);
    if (at == std::string::npos || value.empty() ||
        value.back() != ']')
        return false;
    out = trim(value.substr(at + marker.size(),
                            value.size() - at - marker.size() - 1));
    value = trim(value.substr(0, at));
    return true;
}

Decl::ThemeDecl& themeFor(Decl& decl, const std::string& name) {
    for (auto& theme : decl.themes)
        if (theme.name == name) return theme;
    decl.themes.push_back(Decl::ThemeDecl{});
    decl.themes.back().name = name;
    return decl.themes.back();
}

void setThemeParent(Decl::ThemeDecl& theme, const std::string& rawIn,
                    const std::string& where) {
    std::string raw = trim(rawIn);
    std::string name = raw;
    for (const char* prefix :
         {"@android:style/", "android:style/", "@style/", "style/",
          "android:"}) {
        std::string p = prefix;
        if (name.rfind(p, 0) == 0) {
            name = name.substr(p.size());
            break;
        }
    }
    uint32_t frameworkId = axml::frameworkStyleId(name);
    std::string appName = frameworkId ? "" : name;
    if (name.empty())
        throw Error(where + ": @主题配置 parent theme is empty");
    if ((theme.parentId && theme.parentId != frameworkId) ||
        (!theme.parentApp.empty() && theme.parentApp != appName) ||
        (theme.parentId && !appName.empty()) ||
        (!theme.parentApp.empty() && frameworkId))
        throw Error(where + ": conflicting @主题配置 parent '" + raw +
                    "' for theme '" + theme.name + "'");
    theme.parentId = frameworkId;
    theme.parentApp = appName;
}

void addThemeItem(Decl::ThemeDecl& theme, const std::string& itemName,
                  const std::string& rawValue,
                  const std::string& where) {
    uint32_t attrId = themeAttrId(itemName);
    if (!attrId)
        throw Error(where + ": @主题配置 item '" + itemName +
                    "' is not a known theme item (结绳 alias or "
                    "Android item name); refusing to drop it");
    std::string value = trim(rawValue);
    if (value.size() >= 2 && value.front() == '"' &&
        value.back() == '"')
        value = value.substr(1, value.size() - 2);
    uint32_t argb = 0;
    if (!parseThemeColor(value, argb))
        throw Error(where + ": @主题配置 item '" + itemName +
                    "' value '" + value +
                    "' is not a colour (#RGB/#ARGB/#RRGGBB/"
                    "#AARRGGBB); other value forms are not "
                    "packaged yet, refusing to drop it");
    for (const auto& item : theme.items) {
        if (item.attrId != attrId) continue;
        if (item.colorArgb != argb)
            throw Error(where + ": conflicting @主题配置 item '" +
                        itemName + "' for theme '" + theme.name +
                        "'");
        return;
    }
    theme.items.push_back({attrId, argb, itemName});
}

void consumeRecords(Decl& decl, const std::vector<Record>& records) {
    for (const Record& r : records) {
        std::string where = recordWhere(r);
        std::string value = trim(r.value);
        if (r.kind == "manifest:附加权限") {
            if (!isValidPermissionName(value))
                throw Error(
                    where + ": '" + value +
                    "' is not a permission name (a constant reference "
                    "such as 安卓权限.文件权限_读取 must be resolved "
                    "to e.g. android.permission.READ_EXTERNAL_STORAGE "
                    "by lowering before it reaches the manifest module)");
            addUnique(decl.permissions, value);
        } else if (r.kind == "manifest:附加清单") {
            auto [content, mount] = splitFragmentValue(value, where);
            checkMount(mount, where);
            // P6 batch 3: an attribute fragment with the default
            // application mount (`@附加清单(常用清单属性.申请更大内存)`
            // in 组件/安卓_画板.t:75, resolving to
            // `android:largeHeap="true"`) sets attributes on
            // <application>; the docs allow 片段或属性 with the
            // node omitted. Element fragments keep the mount.
            if ((mount == "application" || mount == "default") &&
                !trim(content).empty() && trim(content)[0] != '<')
                mount = "application.property";
            // Parse now so a malformed fragment fails at the record,
            // not later during generation.
            try {
                (void)parseFragment(content, mount);
            } catch (const Error& e) {
                throw Error(where + ": " + e.what());
            }
            Fragment f;
            f.content = content;
            f.mount = mount;
            f.owner = r.owner;
            f.line = r.line;
            f.column = r.column;
            decl.fragments.push_back(f);
        } else if (r.kind == "manifest:窗口主题") {
            setOnce(decl.windowTheme, value, "@窗口主题", where);
        } else if (r.kind == "manifest:全局主题") {
            setOnce(decl.theme, value, "@全局主题", where);
        } else if (r.kind == "manifest:全局应用") {
            // The Application subclass: the annotation argument when
            // given, otherwise the annotated class. A .t class name
            // still needs its DEX name from the binding module, so a
            // non-ASCII name is an error here, not a guess.
            std::string name = value.empty() ? r.owner : value;
            bool ascii = true;
            for (unsigned char c : name)
                if (c >= 0x80) ascii = false;
            if (!ascii || name.empty())
                throw Error(
                    where + ": @全局应用 class '" + name +
                    "' has no DEX class name yet (the binding module "
                    "must map the .t class to its generated name)");
            setOnce(decl.applicationName, name, "@全局应用", where);
        } else if (r.kind == "manifest:主题配置" ||
                   r.kind.rfind("manifest:主题配置.", 0) == 0) {
            // Theme creation (template-fix): chain form
            // @主题配置.主题类型(parent) / @主题配置.主题色("#..")
            // and table form @主题配置({主题色=#..}, 类型=parent)
            // both land in decl.themes; the driver packages each
            // as a style resource. The theme name rides in the
            // record as [主题名=Name] (lowering, from the
            // annotated variable's constant initializer).
            std::string rest = value;
            std::string themeName;
            if (!extractBracket(rest, "主题名", themeName) ||
                themeName.empty())
                throw Error(where +
                            ": @主题配置 record carries no theme "
                            "name ([主题名=..] from the annotated "
                            "variable's initializer); refusing to "
                            "create an unnamed style");
            Decl::ThemeDecl& theme = themeFor(decl, themeName);
            if (r.kind == "manifest:主题配置") {
                std::string parent;
                if (extractBracket(rest, "类型", parent))
                    setThemeParent(theme, parent, where);
                std::string table = trim(rest);
                if (table.size() < 2 || table.front() != '{' ||
                    table.back() != '}')
                    throw Error(where +
                                ": @主题配置 argument '" + table +
                                "' is not a {item=value} table");
                std::string inner =
                    table.substr(1, table.size() - 2);
                size_t begin = 0;
                while (begin <= inner.size()) {
                    size_t comma = inner.find(',', begin);
                    std::string entry = trim(inner.substr(
                        begin, comma == std::string::npos
                                   ? comma
                                   : comma - begin));
                    if (!entry.empty()) {
                        size_t eq = entry.find('=');
                        if (eq == std::string::npos)
                            throw Error(where +
                                        ": @主题配置 entry '" +
                                        entry +
                                        "' is not item=value");
                        addThemeItem(theme,
                                     trim(entry.substr(0, eq)),
                                     entry.substr(eq + 1), where);
                    }
                    if (comma == std::string::npos) break;
                    begin = comma + 1;
                }
            } else {
                std::string sub = r.kind.substr(
                    std::string("manifest:主题配置.").size());
                if (sub == "主题类型")
                    setThemeParent(theme, rest, where);
                else
                    addThemeItem(theme, sub, rest, where);
            }
        } else if (r.kind == "manifest:国际化") {
            throw Error(
                where +
                ": @国际化 writes string resources, which belong to "
                "the resource module, not the manifest; refusing to "
                "silently drop it");
        } else {
            throw Error(where + ": unrecognised manifest record kind '" +
                        r.kind + "'; refusing to silently drop it");
        }
    }
    // Every declared theme needs a parent (@主题配置.主题类型 or
    // 类型=): a parentless style would silently lose the base
    // theme the author named.
    for (const auto& theme : decl.themes)
        if (!theme.parentId && theme.parentApp.empty())
            throw Error("manifest: theme '" + theme.name +
                        "' declared by @主题配置 has no parent "
                        "theme (@主题配置.主题类型 / 类型=..)");
    // @全局主题("Blue") / @窗口主题("Blue") name a declared
    // theme (or a framework theme) by bare name; map it to the
    // resource reference the manifest must carry. A bare name
    // matching neither is an error, not a string-typed theme
    // attribute Android would silently ignore.
    auto normalizeThemeRef = [&](std::string& slot,
                                 const char* what) {
        if (slot.empty() || slot[0] == '@' || slot[0] == '?') return;
        if (axml::frameworkStyleId(slot)) {
            slot = "@android:style/" + slot;
            return;
        }
        for (const auto& theme : decl.themes)
            if (theme.name == slot) {
                slot = "@style/" + slot;
                return;
            }
        throw Error(std::string("manifest: ") + what + " theme '" +
                    slot +
                    "' names no @主题配置-declared theme and no "
                    "tabled framework theme; refusing to emit it "
                    "as a string-typed android:theme");
    };
    normalizeThemeRef(decl.theme, "@全局主题");
    normalizeThemeRef(decl.windowTheme, "@窗口主题");
}

std::vector<std::string> staticReceiverNames(const Decl& decl) {
    std::vector<std::string> names;
    for (const Fragment& f : decl.fragments) {
        if (f.mount != "application") continue;
        Node node = parseFragment(f.content, f.mount);
        if (node.name != "receiver") continue;
        std::string name = node.attribute("android:name");
        if (!name.empty())
            addUnique(names, expandClassName(decl.packageName, name));
    }
    return names;
}

std::vector<uint8_t> generateAxml(const Decl& decl) {
    if (!isValidPackageName(decl.packageName))
        throw Error("manifest: invalid package name '" + decl.packageName +
                    "' (expected dotted segments such as com.example.app)");
    if (decl.versionCode <= 0)
        throw Error("manifest: versionCode must be positive");
    if (decl.minSdk <= 0 || decl.targetSdk < decl.minSdk)
        throw Error("manifest: bad SDK range minSdk=" +
                    std::to_string(decl.minSdk) + " targetSdk=" +
                    std::to_string(decl.targetSdk));
    bool nativeCarrier = decl.carrierKind == CarrierKind::NativeActivity;
    if (!decl.hasCode && !nativeCarrier)
        throw Error(
            "manifest: the 安卓窗口 carrier needs a classes.dex "
            "(hasCode is false); only 安卓原生窗口 can run without one");
    if (nativeCarrier && decl.soName.empty())
        throw Error(
            "manifest: the 安卓原生窗口 carrier needs soName for the "
            "android.app.lib_name meta-data");

    std::string label = decl.label.empty() ? decl.packageName : decl.label;
    // Volume3: the relative form ".TieDirectActivity" (the
    // platform expands it against the manifest package, the
    // aapt2 default spelling) keeps the package prefix out of
    // the AXML string pool a second time.
    std::string mainActivityName =
        decl.hasCode ? ".TieDirectActivity"
                     : "android.app.NativeActivity";

    Node root = makeNode("manifest");
    setAttribute(root, "xmlns:android",
                 "http://schemas.android.com/apk/res/android");
    setAttribute(root, "package", decl.packageName);
    setAttribute(root, "android:versionCode",
                 std::to_string(decl.versionCode));
    setAttribute(root, "android:versionName", decl.versionName);

    Node usesSdk = makeNode("uses-sdk");
    setAttribute(usesSdk, "android:minSdkVersion",
                 std::to_string(decl.minSdk));
    setAttribute(usesSdk, "android:targetSdkVersion",
                 std::to_string(decl.targetSdk));
    root.children.push_back(usesSdk);

    // Permissions: validated, deduplicated, sorted for determinism.
    std::vector<std::string> permissions = decl.permissions;
    std::sort(permissions.begin(), permissions.end());
    permissions.erase(
        std::unique(permissions.begin(), permissions.end()),
        permissions.end());
    for (const std::string& p : permissions) {
        if (!isValidPermissionName(p))
            throw Error("manifest: invalid permission name '" + p + "'");
        Node node = makeNode("uses-permission");
        setAttribute(node, "android:name", p);
        root.children.push_back(node);
    }

    // Uses-features: "name", "name=true/false", or
    // "glEsVersion=0x00030000".
    {
        std::map<std::string, std::string> seen;
        for (const std::string& entry : decl.usesFeatures) {
            std::string name = entry, required;
            size_t eq = entry.find('=');
            if (eq != std::string::npos) {
                name = entry.substr(0, eq);
                required = entry.substr(eq + 1);
            }
            auto it = seen.find(name);
            if (it != seen.end()) {
                if (it->second != required)
                    throw Error("manifest: conflicting uses-feature '" +
                                entry + "'");
                continue;
            }
            seen[name] = required;
            Node node = makeNode("uses-feature");
            if (name == "glEsVersion") {
                if (required.empty())
                    throw Error(
                        "manifest: glEsVersion uses-feature needs a "
                        "value such as glEsVersion=0x00030000");
                setAttribute(node, "android:glEsVersion", required);
            } else {
                if (!isValidPermissionName(name))
                    throw Error("manifest: invalid uses-feature name '" +
                                name + "'");
                setAttribute(node, "android:name", name);
                if (!required.empty()) {
                    if (required != "true" && required != "false")
                        throw Error("manifest: uses-feature '" + entry +
                                    "' required flag must be true/false");
                    setAttribute(node, "android:required", required);
                }
            }
            root.children.push_back(node);
        }
    }

    Node queries = makeNode("queries");
    for (const Node& q : decl.queries) queries.children.push_back(q);

    Node application = makeNode("application");
    setAttribute(application, "android:label", label);
    if (!decl.icon.empty())
        setAttribute(application, "android:icon", decl.icon);
    if (!decl.theme.empty())
        setAttribute(application, "android:theme", decl.theme);
    if (!decl.applicationName.empty())
        setAttribute(application, "android:name",
                     expandClassName(decl.packageName,
                                     decl.applicationName));
    // Slim (2026-12-15): omit attributes carrying their
    // platform default (hasCode defaults true, debuggable
    // defaults false); only the non-default form is emitted.
    if (!decl.hasCode)
        setAttribute(application, "android:hasCode", "false");
    if (decl.debuggable)
        setAttribute(application, "android:debuggable", "true");
    if (decl.extractNativeLibs)
        setAttribute(application, "android:extractNativeLibs", "true");

    Node mainActivity = makeNode("activity");
    setAttribute(mainActivity, "android:name", mainActivityName);
    setAttribute(mainActivity, "android:exported", "true");
    setAttribute(mainActivity, "android:configChanges", "0x1F90");
    // No activity android:label: it duplicated the
    // application label, which is the platform fallback for
    // the launcher entry (slim 2026-12-15).
    if (!decl.windowTheme.empty())
        setAttribute(mainActivity, "android:theme", decl.windowTheme);
    {
        Node filter = makeNode("intent-filter");
        Node action = makeNode("action");
        setAttribute(action, "android:name", "android.intent.action.MAIN");
        Node category = makeNode("category");
        setAttribute(category, "android:name",
                     "android.intent.category.LAUNCHER");
        filter.children.push_back(action);
        filter.children.push_back(category);
        mainActivity.children.push_back(filter);
    }
    if (nativeCarrier) {
        Node meta = makeNode("meta-data");
        setAttribute(meta, "android:name", "android.app.lib_name");
        setAttribute(meta, "android:value", decl.soName);
        mainActivity.children.push_back(meta);
    }

    // Fragments first pass: activity-mount fragments join the main
    // activity, queries-mount fragments join <queries>, the rest are
    // placed after the components are known.
    std::vector<Node> applicationFragments;
    std::vector<Node> manifestFragments;
    // component.property attributes, applied to the main activity
    // and every declared component below.
    std::vector<std::pair<std::string, std::string>> componentProps;
    std::map<std::string, std::string> seenComponentProps;
    std::map<std::string, std::string> seenApplicationProps;
    for (const Fragment& f : decl.fragments) {
        std::string where = "manifest fragment";
        if (!f.owner.empty()) where += " from " + f.owner;
        if (f.line) where += " (line " + std::to_string(f.line) + ")";
        checkMount(f.mount, where);
        Node node = parseFragment(f.content, f.mount);
        if (f.mount == "application.property") {
            for (const auto& kv : node.attributes) {
                if (kv.first == "xmlns" ||
                    startsWith(kv.first, "xmlns:"))
                    continue;
                auto seen = seenApplicationProps.find(kv.first);
                if (seen != seenApplicationProps.end() &&
                    seen->second != kv.second)
                    throw Error(where + ": conflicting <application> "
                                        "attribute " +
                                kv.first + "='" + kv.second +
                                "' (already '" + seen->second + "')");
                // extractNativeLibs is decided by the packaging
                // compression switch, not by source fragments: a
                // deflated .so with extractNativeLibs=false fails
                // to load, and a stored .so declaring extraction
                // misstates the package. A fragment restating the
                // decided value is fine; contradicting it is a
                // named build error.
                if (kv.first == "android:extractNativeLibs" &&
                    kv.second !=
                        (decl.extractNativeLibs ? "true" : "false"))
                    throw Error(where + ": <application> attribute " +
                                kv.first + "='" + kv.second +
                                "' conflicts with the packaging "
                                "compression decision (extractNativeLibs=" +
                                (decl.extractNativeLibs ? "true" : "false") +
                                "); use --compress/--no-compress");
                seenApplicationProps[kv.first] = kv.second;
                setAttribute(application, kv.first, kv.second);
            }
        } else if (f.mount == "component.property") {
            for (const auto& kv : node.attributes) {
                if (kv.first == "xmlns" ||
                    startsWith(kv.first, "xmlns:"))
                    continue;
                auto seen = seenComponentProps.find(kv.first);
                if (kv.first == "android:configChanges") {
                    // Flag set: fragments union, never conflict.
                    uint32_t merged =
                        parseConfigChanges(kv.second, where);
                    if (seen != seenComponentProps.end())
                        merged |=
                            parseConfigChanges(seen->second, where);
                    std::string text = formatConfigChanges(merged);
                    if (seen == seenComponentProps.end()) {
                        seenComponentProps[kv.first] = text;
                        componentProps.emplace_back(kv.first, text);
                    } else {
                        seen->second = text;
                        for (auto& prop : componentProps)
                            if (prop.first == kv.first)
                                prop.second = text;
                    }
                    continue;
                }
                if (seen != seenComponentProps.end() &&
                    seen->second != kv.second)
                    throw Error(where + ": conflicting component "
                                        "attribute " +
                                kv.first + "='" + kv.second +
                                "' (already '" + seen->second + "')");
                if (seen == seenComponentProps.end()) {
                    seenComponentProps[kv.first] = kv.second;
                    componentProps.push_back(kv);
                }
            }
        } else if (f.mount == "activity" ||
                   f.mount == "component.child") {
            if (isComponentTag(node.name) || node.name == "application" ||
                node.name == "manifest" ||
                startsWith(node.name, "uses-"))
                throw Error(where + ": <" + node.name +
                            "> cannot mount on the main activity");
            mainActivity.children.push_back(node);
        } else if (f.mount == "queries") {
            if (node.name == "queries") {
                for (Node& child : node.children)
                    queries.children.push_back(child);
            } else {
                queries.children.push_back(node);
            }
        } else if (f.mount == "application" || f.mount == "default") {
            if (node.name == "application" || node.name == "manifest" ||
                node.name == "queries" || startsWith(node.name, "uses-"))
                throw Error(where + ": <" + node.name +
                            "> cannot mount on <application> (mount it "
                            "on manifest instead)");
            applicationFragments.push_back(node);
        } else {  // manifest
            if (node.name == "queries") {
                for (Node& child : node.children)
                    queries.children.push_back(child);
            } else if (node.name == "application") {
                // Merge attributes/children into the generated
                // <application>; a conflicting attribute is an error.
                for (const auto& kv : node.attributes) {
                    if (kv.first == "xmlns" ||
                        startsWith(kv.first, "xmlns:"))
                        continue;
                    if (kv.first == "android:extractNativeLibs" &&
                        kv.second !=
                            (decl.extractNativeLibs ? "true" : "false"))
                        throw Error(where + ": <application> attribute " +
                                    kv.first + "='" + kv.second +
                                    "' conflicts with the packaging "
                                    "compression decision "
                                    "(extractNativeLibs=" +
                                    (decl.extractNativeLibs ? "true"
                                                             : "false") +
                                    "); use --compress/--no-compress");
                    std::string existing = application.attribute(kv.first);
                    if (!existing.empty() && existing != kv.second)
                        throw Error(where + ": <application> attribute " +
                                    kv.first + "='" + kv.second +
                                    "' conflicts with the generated '" +
                                    existing + "'");
                    setAttribute(application, kv.first, kv.second);
                }
                for (Node& child : node.children)
                    applicationFragments.push_back(child);
            } else if (node.name == "manifest") {
                throw Error(where +
                            ": a <manifest> fragment cannot mount on "
                            "manifest; mount its children instead");
            } else if (isComponentTag(node.name)) {
                throw Error(where + ": <" + node.name +
                            "> belongs under <application>, not "
                            "directly under <manifest>");
            } else {
                manifestFragments.push_back(node);
            }
        }
    }

    for (const auto& kv : componentProps)
        applyComponentProp(mainActivity, kv.first, kv.second,
                           "manifest component.property");
    application.children.push_back(mainActivity);
    for (Node component : decl.components) {
        for (const auto& kv : componentProps)
            applyComponentProp(component, kv.first, kv.second,
                               "manifest component.property");
        if (!isComponentTag(component.name))
            throw Error("manifest: Decl component <" + component.name +
                        "> is not an activity/service/receiver/provider");
        prepareComponent(component, decl.packageName, "manifest component");
        application.children.push_back(component);
    }
    for (Node& fragment : applicationFragments) {
        if (isComponentTag(fragment.name)) {
            for (const auto& kv : componentProps)
                applyComponentProp(fragment, kv.first, kv.second,
                                   "manifest component.property");
            prepareComponent(fragment, decl.packageName,
                             "manifest fragment");
        }
        application.children.push_back(fragment);
    }
    prepareComponentsUnder(application, decl.packageName, "manifest");

    // Duplicate component declarations are an error (the manifest
    // merger's rule), including a second declaration of the main
    // activity. AAR merging has already applied app-wins, so a
    // duplicate here is a genuine conflict in the app's own input.
    {
        std::set<std::string> seen;
        for (const Node& child : application.children) {
            if (!isComponentTag(child.name)) continue;
            std::string key =
                child.name + " " + child.attribute("android:name");
            if (!seen.insert(key).second)
                throw Error("manifest: duplicate <" + child.name +
                            " android:name=\"" +
                            child.attribute("android:name") +
                            "\"> declaration");
        }
    }

    // Volume3: prepareComponentsUnder expanded the generated
    // main activity to the full class name; restore the
    // relative spelling for the encoded manifest (duplicate
    // detection above already ran on the expanded form, so a
    // user component colliding with the main activity still
    // errors by its full name).
    if (decl.hasCode)
        for (Node& child : application.children)
            if (child.name == "activity" &&
                child.attribute("android:name") ==
                    decl.packageName + ".TieDirectActivity")
                setAttribute(child, "android:name",
                             ".TieDirectActivity");
    for (const Node& q : queries.children) {
        if (q.name != "package" && q.name != "intent" &&
            q.name != "provider")
            throw Error("manifest: <" + q.name +
                        "> cannot appear inside <queries> (expected "
                        "package, intent or provider)");
    }
    if (!queries.children.empty()) root.children.push_back(queries);
    root.children.push_back(application);
    for (const Node& fragment : manifestFragments)
        root.children.push_back(fragment);

    return axml::encode(root, decl.resourceIds);
}

}  // namespace aster::manifest
