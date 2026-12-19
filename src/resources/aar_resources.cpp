// AAR resource merging: collect / references / compile / R
// classes. Formats from the Android resource specification
// (ResTable, Res_value, ResTable_config) cross-checked
// against aapt2 output on a probe package (attr/style/
// array/plurals bags, night/density configs, colour and
// complex dimension encodings).
#include "resources/aar_resources.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#include "manifest/axml.h"
#include "manifest/xml.h"

namespace aster::resources {
namespace {

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.rfind(prefix, 0) == 0;
}
bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
std::string trim(const std::string& s) {
    size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}
std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t begin = 0;
    while (true) {
        size_t at = s.find(sep, begin);
        out.push_back(s.substr(begin, at == std::string::npos
                                          ? at
                                          : at - begin));
        if (at == std::string::npos) break;
        begin = at + 1;
    }
    return out;
}

void addVariant(Set& set, const std::string& type,
                const std::string& name, Variant variant) {
    std::string key = type + "/" + name;
    Entry& entry = set.entries[key];
    if (entry.type.empty()) {
        entry.type = type;
        entry.name = name;
    }
    for (const Variant& existing : entry.variants) {
        if (existing.qualifier == variant.qualifier) {
            set.notes.push_back(
                "resource " + key +
                (variant.qualifier.empty()
                     ? std::string()
                     : " (" + variant.qualifier + ")") +
                " from " + variant.source +
                " shadowed by earlier " + existing.source +
                " (first packaged AAR wins)");
            return;
        }
    }
    ++set.totalVariants;
    entry.variants.push_back(std::move(variant));
}

// Values element -> (type, name). Empty type = not a
// resource definition (eat-comment, public, ...).
std::pair<std::string, std::string> valueEntryKey(
    const manifest::Node& node) {
    std::string name = node.attribute("name");
    if (name.empty()) return {};
    const std::string& tag = node.name;
    if (tag == "string" || tag == "color" || tag == "dimen" ||
        tag == "integer" || tag == "bool" || tag == "fraction" ||
        tag == "style" || tag == "attr" || tag == "plurals" ||
        tag == "drawable" || tag == "id")
        return {tag, name};
    if (tag == "declare-styleable") return {"styleable", name};
    if (tag == "string-array" || tag == "integer-array" ||
        tag == "array")
        return {"array", name};
    if (tag == "item") {
        std::string type = node.attribute("type");
        if (!type.empty()) return {type, name};
    }
    return {};
}

}  // namespace

Set collect(const std::vector<binding::Archive>& archives) {
    return collect(archives.data(), archives.size());
}

Set collect(const binding::Archive* archives, size_t count) {
    Set set;
    std::map<std::string, std::string> extraOwner;
    for (size_t archiveIndex = 0; archiveIndex < count;
         archiveIndex++) {
        const binding::Archive& archive = archives[archiveIndex];
        if (!archive.packaged) continue;
        std::string packageBinary;
        if (!archive.manifestBytes.empty()) {
            manifest::AarManifest aar = manifest::parseAarManifest(
                archive.manifestBytes, archive.path);
            packageBinary = aar.packageName;
            for (char& c : packageBinary)
                if (c == '.') c = '/';
        }
        if (!packageBinary.empty() && !archive.rEntries.empty()) {
            auto& slot = set.rByPackage[packageBinary];
            std::set<std::pair<std::string, std::string>> seen;
            for (const auto& e : slot) seen.insert({e.type, e.name});
            for (const auto& e : archive.rEntries)
                if (seen.insert({e.type, e.name}).second)
                    slot.push_back(e);
        }
        for (const auto& payload : archive.payloadEntries) {
            const std::string& name = payload.name;
            if (startsWith(name, "assets/")) {
                if (name.size() <= 7) continue;
                auto it = extraOwner.find(name);
                if (it != extraOwner.end()) {
                    set.notes.push_back(
                        "asset " + name + " from " + archive.path +
                        " shadowed by earlier " + it->second +
                        " (first packaged AAR wins)");
                    continue;
                }
                extraOwner[name] = archive.path;
                set.extraEntries.push_back({name, payload.bytes, 0});
                continue;
            }
            if (startsWith(name, "jni/")) {
                // jni/<abi>/<lib>.so -> lib/<abi>/<lib>.so.
                std::vector<std::string> parts = split(name, '/');
                if (parts.size() == 3 && endsWith(parts[2], ".so")) {
                    std::string path =
                        "lib/" + parts[1] + "/" + parts[2];
                    auto it = extraOwner.find(path);
                    if (it != extraOwner.end()) {
                        set.notes.push_back(
                            "jni library " + path + " from " +
                            archive.path + " shadowed by earlier " +
                            it->second +
                            " (first packaged AAR wins)");
                        continue;
                    }
                    extraOwner[path] = archive.path;
                    // Page-aligned like the app .so so the
                    // loader can mmap it from the APK.
                    set.extraEntries.push_back(
                        {path, payload.bytes, 4096});
                } else {
                    set.notes.push_back(
                        "jni entry " + name + " from " + archive.path +
                        " not packaged (only jni/<abi>/*.so merges)");
                }
                continue;
            }
            if (!startsWith(name, "res/")) continue;
            std::string rest = name.substr(4);
            size_t slash = rest.find('/');
            if (slash == std::string::npos) {
                set.notes.push_back("res entry " + name + " from " +
                                    archive.path +
                                    " has no type directory; skipped");
                continue;
            }
            std::string dir = rest.substr(0, slash);
            std::string file = rest.substr(slash + 1);
            if (file.empty() || file.find('/') != std::string::npos) {
                set.notes.push_back("res entry " + name + " from " +
                                    archive.path +
                                    " is nested; skipped");
                continue;
            }
            size_t dash = dir.find('-');
            std::string type = dash == std::string::npos
                                   ? dir
                                   : dir.substr(0, dash);
            std::string qualifier = dash == std::string::npos
                                        ? ""
                                        : dir.substr(dash + 1);
            if (type == "values") {
                if (!endsWith(file, ".xml")) {
                    set.notes.push_back(
                        "values entry " + name + " from " +
                        archive.path + " is not XML; skipped");
                    continue;
                }
                std::string text(payload.bytes.begin(),
                                 payload.bytes.end());
                manifest::Node root = manifest::xml::parse(
                    text, archive.path + "!" + name);
                if (root.name != "resources")
                    throw Error("aar resources: " + archive.path +
                                "!" + name + " root is <" + root.name +
                                ">, not <resources>");
                for (const manifest::Node& child : root.children) {
                    auto key = valueEntryKey(child);
                    if (key.first.empty()) {
                        if (child.name != "eat-comment" &&
                            child.name != "public" &&
                            child.name != "skip")
                            set.notes.push_back(
                                "values element <" + child.name +
                                "> in " + archive.path + "!" + name +
                                " is not a resource definition; "
                                "skipped");
                        continue;
                    }
                    Variant variant;
                    variant.qualifier = qualifier;
                    variant.source = archive.path + "!" + name;
                    variant.isValue = true;
                    variant.node = child;
                    addVariant(set, key.first, key.second,
                               std::move(variant));
                    // <attr> enum/flag names become id
                    // resources (aapt2 behaviour, probe-
                    // verified: attr/mode enum off/on also
                    // creates id/off, id/on).
                    // An <attr> defined inside
                    // <declare-styleable> (format/enum/flag
                    // present, e.g. core ColorStateListItem
                    // alpha) is an attr resource definition
                    // in aapt2, not just a styleable slot.
                    if (key.first == "styleable") {
                        for (const manifest::Node& sub :
                             child.children) {
                            if (sub.name != "attr") continue;
                            std::string attrName =
                                sub.attribute("name");
                            if (attrName.empty() ||
                                startsWith(attrName, "android:") ||
                                (sub.attribute("format").empty() &&
                                 sub.children.empty()))
                                continue;
                            if (set.entries.count("attr/" +
                                                  attrName))
                                continue;
                            Variant attrVariant;
                            attrVariant.qualifier = qualifier;
                            attrVariant.source =
                                archive.path + "!" + name;
                            attrVariant.isValue = true;
                            attrVariant.node = sub;
                            addVariant(set, "attr", attrName,
                                       std::move(attrVariant));
                            for (const manifest::Node& sub2 :
                                 sub.children) {
                                if (sub2.name != "enum" &&
                                    sub2.name != "flag")
                                    continue;
                                std::string enumName =
                                    sub2.attribute("name");
                                if (enumName.empty() ||
                                    set.entries.count(
                                        "id/" + enumName))
                                    continue;
                                Variant idVariant;
                                idVariant.qualifier = qualifier;
                                idVariant.source =
                                    archive.path + "!" + name;
                                idVariant.isValue = true;
                                idVariant.node.name = "item";
                                idVariant.node.attributes = {
                                    {"type", "id"},
                                    {"name", enumName}};
                                addVariant(set, "id", enumName,
                                           std::move(idVariant));
                            }
                        }
                    }
                    if (key.first == "attr") {
                        for (const manifest::Node& sub :
                             child.children) {
                            if (sub.name != "enum" &&
                                sub.name != "flag")
                                continue;
                            std::string enumName =
                                sub.attribute("name");
                            if (enumName.empty()) continue;
                            Variant idVariant;
                            idVariant.qualifier = qualifier;
                            idVariant.source =
                                archive.path + "!" + name;
                            idVariant.isValue = true;
                            idVariant.node.name = "item";
                            idVariant.node.attributes = {
                                {"type", "id"}, {"name", enumName}};
                            addVariant(set, "id", enumName,
                                       std::move(idVariant));
                        }
                    }
                }
                continue;
            }
            std::string resName = file;
            if (endsWith(resName, ".9.png"))
                resName = resName.substr(0, resName.size() - 6);
            else {
                size_t dot = resName.rfind('.');
                if (dot != std::string::npos)
                    resName = resName.substr(0, dot);
            }
            if (resName.empty()) {
                set.notes.push_back("res entry " + name + " from " +
                                    archive.path +
                                    " has no resource name; skipped");
                continue;
            }
            Variant variant;
            variant.qualifier = qualifier;
            variant.source = archive.path + "!" + name;
            variant.apkPath = name;
            variant.bytes = payload.bytes;
            addVariant(set, type, resName, std::move(variant));
        }
    }
    // @+id/<name> in a merged layout/drawable/values file
    // declares the id resource (aapt2 behaviour): without a
    // synthesised id entry the reference resolves to nothing
    // and layout compilation fails naming android:id.
    {
        std::vector<std::pair<std::string, std::string>> declared;
        auto scanPlusIds = [&](const std::string& text,
                               const std::string& source) {
            const std::string needle = "@+id/";
            for (size_t at = text.find(needle);
                 at != std::string::npos;
                 at = text.find(needle, at + needle.size())) {
                size_t begin = at + needle.size(), end = begin;
                while (end < text.size() &&
                       ((text[end] >= 'a' && text[end] <= 'z') ||
                        (text[end] >= 'A' && text[end] <= 'Z') ||
                        (text[end] >= '0' && text[end] <= '9') ||
                        text[end] == '_' || text[end] == '.'))
                    ++end;
                if (end > begin)
                    declared.push_back(
                        {text.substr(begin, end - begin), source});
            }
        };
        std::function<void(const manifest::Node&,
                           const std::string&)>
            scanNode = [&](const manifest::Node& node,
                           const std::string& source) {
                for (const auto& kv : node.attributes)
                    scanPlusIds(kv.second, source);
                scanPlusIds(node.text, source);
                for (const manifest::Node& child : node.children)
                    scanNode(child, source);
            };
        for (const auto& kv : set.entries)
            for (const Variant& variant : kv.second.variants) {
                if (variant.isValue)
                    scanNode(variant.node, variant.source);
                else if (endsWith(variant.apkPath, ".xml"))
                    scanPlusIds(
                        std::string(variant.bytes.begin(),
                                    variant.bytes.end()),
                        variant.source);
            }
        for (const auto& idDecl : declared) {
            if (set.entries.count("id/" + idDecl.first)) continue;
            Variant idVariant;
            idVariant.source = idDecl.second;
            idVariant.isValue = true;
            idVariant.node.name = "item";
            idVariant.node.attributes = {{"type", "id"},
                                         {"name", idDecl.first}};
            addVariant(set, "id", idDecl.first,
                       std::move(idVariant));
        }
    }
    return set;
}

std::set<std::string> referencesInText(const std::string& text) {
    std::set<std::string> out;
    auto isNameChar = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_' || c == '.';
    };
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] != '@' && text[i] != '?') continue;
        size_t begin = i + 1;
        if (begin < text.size() && text[begin] == '+') ++begin;
        size_t slash = text.find('/', begin);
        if (slash == std::string::npos || slash == begin) continue;
        std::string type = text.substr(begin, slash - begin);
        size_t colon = type.rfind(':');
        if (colon != std::string::npos) {
            if (type.substr(0, colon) == "android") continue;
            type = type.substr(colon + 1);
        }
        size_t end = slash + 1;
        while (end < text.size() && isNameChar(text[end])) ++end;
        if (end == slash + 1) continue;
        bool typeOk = !type.empty();
        for (char c : type)
            if (!isNameChar(c)) typeOk = false;
        if (!typeOk) continue;
        out.insert(type + "/" + text.substr(slash + 1, end - slash - 1));
    }
    return out;
}

namespace {

void referencesInNode(const manifest::Node& node,
                      std::set<std::string>& out) {
    for (const auto& kv : node.attributes) {
        std::set<std::string> refs = referencesInText(kv.second);
        out.insert(refs.begin(), refs.end());
        // res-auto attribute use references the attr resource.
        if (startsWith(kv.first, "app:")) {
            out.insert("attr/" + kv.first.substr(4));
        }
    }
    std::set<std::string> textRefs = referencesInText(node.text);
    out.insert(textRefs.begin(), textRefs.end());
    for (const manifest::Node& child : node.children)
        referencesInNode(child, out);
}

}  // namespace

std::set<std::string> referencesOf(const Set& set,
                                   const Entry& entry) {
    std::set<std::string> out;
    for (const Variant& variant : entry.variants) {
        if (variant.isValue) {
            referencesInNode(variant.node, out);
            if (entry.type == "style") {
                std::string parent =
                    variant.node.attribute("parent");
                if (!parent.empty() &&
                    !startsWith(parent, "@android:") &&
                    !startsWith(parent, "@")) {
                    out.insert("style/" + parent);
                }
                for (const manifest::Node& item :
                     variant.node.children) {
                    if (item.name != "item") continue;
                    std::string itemName = item.attribute("name");
                    if (startsWith(itemName, "android:")) continue;
                    if (!itemName.empty())
                        out.insert("attr/" + itemName);
                }
                // Implicit parent: style/Foo.Bar inherits
                // style/Foo when no parent is written.
                if (parent.empty()) {
                    size_t dot = entry.name.rfind('.');
                    if (dot != std::string::npos) {
                        std::string implicit =
                            "style/" + entry.name.substr(0, dot);
                        if (set.entries.count(implicit))
                            out.insert(implicit);
                    }
                }
            }
            if (entry.type == "styleable") {
                for (const manifest::Node& attr :
                     variant.node.children) {
                    if (attr.name != "attr") continue;
                    std::string attrName = attr.attribute("name");
                    if (attrName.empty() ||
                        startsWith(attrName, "android:"))
                        continue;
                    out.insert("attr/" + attrName);
                }
            }
            if (entry.type == "attr") {
                for (const manifest::Node& sub :
                     variant.node.children)
                    if (sub.name == "enum" || sub.name == "flag") {
                        std::string enumName =
                            sub.attribute("name");
                        if (!enumName.empty())
                            out.insert("id/" + enumName);
                    }
            }
        } else if (endsWith(variant.apkPath, ".xml")) {
            std::string text(variant.bytes.begin(),
                             variant.bytes.end());
            std::set<std::string> refs = referencesInText(text);
            out.insert(refs.begin(), refs.end());
            // app:attr use in layout/drawable XML.
            try {
                manifest::Node root =
                    manifest::xml::parse(text, variant.source);
                referencesInNode(root, out);
            } catch (...) {
                // Compile of a kept entry reports the parse
                // error by name; reference scanning stays
                // best-effort for unkept entries.
            }
        }
    }
    out.erase(entry.type + "/" + entry.name);
    return out;
}

namespace {

// ResTable_config (56 bytes) from a qualifier string such
// as "night", "hdpi-v4", "sw600dp-land", "zh-rCN". Field
// offsets from the format specification, cross-checked
// against aapt2 probe output (density u16@14, sdkVersion
// u16@24, uiMode@29 night=0x20). An unknown qualifier is
// an error naming the resource: guessing a configuration
// would silently ship a variant Android never selects.
std::vector<uint8_t> configForQualifier(const std::string& qualifier,
                                        const std::string& where) {
    std::vector<uint8_t> cfg(56, 0);
    if (qualifier.empty()) return cfg;
    auto put16 = [&](size_t at, uint32_t v) {
        cfg[at] = static_cast<uint8_t>(v);
        cfg[at + 1] = static_cast<uint8_t>(v >> 8);
    };
    static const std::map<std::string, uint32_t> densities = {
        {"ldpi", 120}, {"mdpi", 160}, {"tvdpi", 213},
        {"hdpi", 240}, {"xhdpi", 320}, {"xxhdpi", 480},
        {"xxxhdpi", 640}, {"nodpi", 0xFFFF}, {"anydpi", 0xFFFE}};
    std::vector<std::string> tokens = split(qualifier, '-');
    for (size_t i = 0; i < tokens.size(); ++i) {
        const std::string& token = tokens[i];
        auto fail = [&]() {
            throw Error("aar resources: " + where +
                        " qualifier '" + qualifier +
                        "' token '" + token +
                        "' is not a supported configuration "
                        "qualifier; refusing to guess its "
                        "ResTable_config");
        };
        if (token.empty()) fail();
        if (densities.count(token)) {
            put16(14, densities.at(token));
        } else if (token.size() > 3 && endsWith(token, "dpi") &&
                   std::isdigit((unsigned char)token[0])) {
            put16(14, std::stoul(token.substr(0, token.size() - 3)));
        } else if (token[0] == 'v' && token.size() > 1 &&
                   token.find_first_not_of("0123456789", 1) ==
                       std::string::npos) {
            put16(24, std::stoul(token.substr(1)));  // sdkVersion
        } else if (token == "land") {
            cfg[12] = 2;  // orientation landscape
        } else if (token == "port") {
            cfg[12] = 1;
        } else if (token == "night") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 0x20);
        } else if (token == "notnight") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 0x10);
        } else if (token == "ldrtl") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 0x80);
        } else if (token == "ldltr") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 0x40);
        } else if (token == "small") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 1);
        } else if (token == "normal") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 2);
        } else if (token == "large") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 3);
        } else if (token == "xlarge") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 4);
        } else if (token == "long") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 0x20);
        } else if (token == "notlong") {
            cfg[28] = static_cast<uint8_t>(cfg[28] | 0x10);
        } else if (token == "round") {
            cfg[48] = static_cast<uint8_t>(cfg[48] | 2);
        } else if (token == "notround") {
            cfg[48] = static_cast<uint8_t>(cfg[48] | 1);
        } else if (token == "widecg") {
            cfg[49] = static_cast<uint8_t>(cfg[49] | 2);
        } else if (token == "nowidecg") {
            cfg[49] = static_cast<uint8_t>(cfg[49] | 1);
        } else if (token == "highdr") {
            cfg[49] = static_cast<uint8_t>(cfg[49] | 8);
        } else if (token == "lowdr") {
            cfg[49] = static_cast<uint8_t>(cfg[49] | 4);
        } else if (token == "car") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 3);
        } else if (token == "desk") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 2);
        } else if (token == "television") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 4);
        } else if (token == "appliance") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 5);
        } else if (token == "watch") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 6);
        } else if (token == "vrheadset") {
            cfg[29] = static_cast<uint8_t>(cfg[29] | 7);
        } else if (token == "notouch") {
            cfg[13] = 1;
        } else if (token == "stylus") {
            cfg[13] = 2;
        } else if (token == "finger") {
            cfg[13] = 3;
        } else if (token == "keysexposed") {
            cfg[18] = static_cast<uint8_t>(cfg[18] | 1);
        } else if (token == "keyshidden") {
            cfg[18] = static_cast<uint8_t>(cfg[18] | 2);
        } else if (token == "keyssoft") {
            cfg[18] = static_cast<uint8_t>(cfg[18] | 4);
        } else if (token == "nokeys") {
            cfg[16] = 1;
        } else if (token == "qwerty") {
            cfg[16] = 2;
        } else if (token == "12key") {
            cfg[16] = 3;
        } else if (token == "navexposed") {
            cfg[18] = static_cast<uint8_t>(cfg[18] | 4);
        } else if (token == "navhidden") {
            cfg[18] = static_cast<uint8_t>(cfg[18] | 8);
        } else if (token == "nonav") {
            cfg[17] = 1;
        } else if (token == "dpad") {
            cfg[17] = 2;
        } else if (token == "trackball") {
            cfg[17] = 3;
        } else if (token == "wheel") {
            cfg[17] = 4;
        } else if (startsWith(token, "sw") && endsWith(token, "dp")) {
            put16(30, std::stoul(token.substr(2, token.size() - 4)));
        } else if (startsWith(token, "w") && endsWith(token, "dp") &&
                   token.size() > 3 &&
                   std::isdigit((unsigned char)token[1])) {
            put16(32, std::stoul(token.substr(1, token.size() - 3)));
        } else if (startsWith(token, "h") && endsWith(token, "dp") &&
                   token.size() > 3 &&
                   std::isdigit((unsigned char)token[1])) {
            put16(34, std::stoul(token.substr(1, token.size() - 3)));
        } else if (startsWith(token, "mcc") && token.size() == 6) {
            put16(4, std::stoul(token.substr(3)));
        } else if (startsWith(token, "mnc") && token.size() >= 5) {
            put16(6, std::stoul(token.substr(3)));
        } else if (startsWith(token, "b+")) {
            // b+zh+Hans+CN: language, script, region.
            std::vector<std::string> parts = split(token, '+');
            if (parts.size() < 2 || parts[1].size() < 2) fail();
            cfg[8] = static_cast<uint8_t>(parts[1][0]);
            cfg[9] = static_cast<uint8_t>(parts[1][1]);
            for (size_t k = 2; k < parts.size(); ++k) {
                if (parts[k].size() == 4) {
                    for (size_t j = 0; j < 4; ++j)
                        cfg[36 + j] =
                            static_cast<uint8_t>(parts[k][j]);
                } else if (parts[k].size() == 2) {
                    cfg[10] = static_cast<uint8_t>(parts[k][0]);
                    cfg[11] = static_cast<uint8_t>(parts[k][1]);
                } else {
                    fail();
                }
            }
        } else if (token.size() == 2 &&
                   std::islower((unsigned char)token[0]) &&
                   std::islower((unsigned char)token[1]) &&
                   cfg[8] == 0) {
            cfg[8] = static_cast<uint8_t>(token[0]);
            cfg[9] = static_cast<uint8_t>(token[1]);
        } else if (token.size() == 3 && token[0] == 'r' &&
                   std::isupper((unsigned char)token[1])) {
            cfg[10] = static_cast<uint8_t>(token[1]);
            cfg[11] = static_cast<uint8_t>(token[2]);
        } else {
            fail();
        }
    }
    return cfg;
}

uint32_t encodeComplex(double value, uint32_t unit) {
    static const double kScale[4] = {1.0, 128.0, 32768.0,
                                     8388608.0};
    for (uint32_t radix = 0; radix < 4; ++radix) {
        double scaled = value * kScale[radix];
        double rounded = std::round(scaled);
        if (std::fabs(scaled - rounded) < 1e-9 &&
            rounded >= -8388608.0 && rounded <= 8388607.0) {
            int32_t mantissa = static_cast<int32_t>(rounded);
            return (static_cast<uint32_t>(mantissa) << 8) |
                   (radix << 4) | unit;
        }
    }
    int32_t mantissa =
        static_cast<int32_t>(std::round(value * kScale[3]));
    return (static_cast<uint32_t>(mantissa) << 8) | (3u << 4) | unit;
}

struct Typed {
    uint8_t type = 0x03;
    uint32_t data = 0;
    std::string stringValue;
    bool hasString = false;
};

// Flatten mixed markup content in document order: xliff
// <g> placeholders keep only their inner text (aapt2);
// styling tags (<b>/<i>/<u>/...) likewise flatten to text
// -- span styling is not carried into the string pool yet,
// the text itself is exact.
std::string flattenText(const manifest::Node& node) {
    if (node.content.empty()) {
        std::string out = node.text;
        for (const manifest::Node& child : node.children)
            out += flattenText(child);
        return out;
    }
    std::string out;
    for (const auto& segment : node.content) {
        if (segment.first < 0)
            out += segment.second;
        else if (static_cast<size_t>(segment.first) <
                 node.children.size())
            out += flattenText(node.children[segment.first]);
    }
    return out;
}

// aapt string-resource unescaping: surrounding whitespace is
// stripped unless the value is double-quoted; \' \" \\ \n
// \t \@ \? and \uXXXX are escapes.
std::string unescapeString(const std::string& raw) {
    std::string value = trim(raw);
    bool quoted = value.size() >= 2 && value.front() == '"' &&
                  value.back() == '"';
    if (quoted) value = value.substr(1, value.size() - 2);
    std::string out;
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size()) {
            char next = value[++i];
            switch (next) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'u': {
                    if (i + 4 < value.size()) {
                        unsigned cp = 0;
                        bool ok = true;
                        for (int k = 1; k <= 4; ++k) {
                            char c = value[i + k];
                            cp <<= 4;
                            if (c >= '0' && c <= '9') cp += c - '0';
                            else if (c >= 'a' && c <= 'f')
                                cp += c - 'a' + 10;
                            else if (c >= 'A' && c <= 'F')
                                cp += c - 'A' + 10;
                            else ok = false;
                        }
                        if (ok) {
                            i += 4;
                            if (cp < 0x80) {
                                out += static_cast<char>(cp);
                            } else if (cp < 0x800) {
                                out += static_cast<char>(0xC0 |
                                                         (cp >> 6));
                                out += static_cast<char>(
                                    0x80 | (cp & 0x3F));
                            } else {
                                out += static_cast<char>(0xE0 |
                                                         (cp >> 12));
                                out += static_cast<char>(
                                    0x80 | ((cp >> 6) & 0x3F));
                                out += static_cast<char>(
                                    0x80 | (cp & 0x3F));
                            }
                            break;
                        }
                    }
                    out += 'u';
                    break;
                }
                default: out += next; break;
            }
        } else {
            out += value[i];
        }
    }
    return out;
}

}  // namespace

namespace {

// Framework R field lookup: resource names with dots
// (@android:style/Theme.Material) are R fields with
// underscores (Theme_Material).
uint32_t frameworkId(const Framework& framework,
                     const std::string& type,
                     const std::string& name) {
    if (!framework.resource) return 0;
    uint32_t id = framework.resource(type, name);
    if (!id && name.find('.') != std::string::npos) {
        std::string underscored = name;
        for (char& c : underscored)
            if (c == '.') c = '_';
        id = framework.resource(type, underscored);
    }
    return id;
}

// Type one values/style/array item text. `where` names the
// resource for diagnostics; an unresolvable reference or
// malformed literal is an error, never a string-typed
// guess the runtime would misread.
Typed typeValueText(
    const std::string& raw, const std::string& where,
    const std::map<std::string, uint32_t>& idMap,
    const Framework& framework,
    const std::map<std::string, int64_t>* enumValues = nullptr) {
    std::string value = trim(raw);
    Typed typed;
    auto fail = [&](const std::string& why) {
        throw Error("aar resources: " + where + " value '" + raw +
                    "' " + why);
    };
    if (value == "@null") {
        typed.type = 0x00;
        return typed;
    }
    if (value.size() > 1 && (value[0] == '@' || value[0] == '?')) {
        std::string rest = value.substr(1);
        if (startsWith(rest, "+id/")) rest = rest.substr(1);
        size_t slash = rest.find('/');
        std::string pkg, type, name;
        if (slash != std::string::npos) {
            std::string head = rest.substr(0, slash);
            size_t colon = head.rfind(':');
            if (colon != std::string::npos) {
                pkg = head.substr(0, colon);
                type = head.substr(colon + 1);
            } else {
                type = head;
            }
            name = rest.substr(slash + 1);
            // Legacy @style/android:Widget spelling.
            if (pkg.empty() && startsWith(name, "android:")) {
                pkg = "android";
                name = name.substr(8);
            }
        } else if (value[0] == '?') {
            type = "attr";
            name = rest;
        }
        if (!type.empty() && !name.empty()) {
            uint32_t id = 0;
            if (value[0] == '?') {
                // ?android:textColorPrimary / ?attr/android:x
                if (startsWith(name, "android:")) {
                    pkg = "android";
                    name = name.substr(8);
                }
                if (pkg.empty()) {
                    auto it = idMap.find("attr/" + name);
                    if (it != idMap.end()) id = it->second;
                }
                if (!id && framework.attr) id = framework.attr(name);
                if (!id) fail("references unknown attribute " + name);
                typed.type = 0x02;  // TYPE_ATTRIBUTE
                typed.data = id;
                return typed;
            }
            if (pkg == "android") {
                id = frameworkId(framework, type, name);
                if (!id)
                    fail("references unknown framework resource @" +
                         type + "/" + name);
            } else {
                auto it = idMap.find(type + "/" + name);
                if (it == idMap.end())
                    fail("references resource " + type + "/" + name +
                         " which is not in the merged set");
                id = it->second;
            }
            typed.type = 0x01;  // TYPE_REFERENCE
            typed.data = id;
            return typed;
        }
        fail("is a malformed resource reference");
    }
    if (enumValues) {
        int64_t combined = 0;
        bool ok = true;
        for (const std::string& part : split(value, '|')) {
            auto it = enumValues->find(trim(part));
            if (it == enumValues->end()) {
                ok = false;
                break;
            }
            combined |= it->second;
        }
        if (ok) {
            typed.type = 0x10;
            typed.data = static_cast<uint32_t>(combined);
            return typed;
        }
    }
    if (value == "true" || value == "false") {
        typed.type = 0x12;
        typed.data = value == "true" ? 0xFFFFFFFFu : 0u;
        return typed;
    }
    if (!value.empty() && value[0] == '#') {
        std::string hex = value.substr(1);
        auto isHex = [](const std::string& s) {
            return !s.empty() &&
                   s.find_first_not_of(
                       "0123456789abcdefABCDEF") == std::string::npos;
        };
        if (isHex(hex) && (hex.size() == 3 || hex.size() == 4 ||
                           hex.size() == 6 || hex.size() == 8)) {
            uint32_t v = std::stoul(hex, nullptr, 16);
            if (hex.size() == 3) {
                typed.type = 0x1F;  // TYPE_INT_COLOR_RGB4
                typed.data = 0xFF000000u | ((v & 0xF00) << 12) |
                             ((v & 0xF00) << 8) | ((v & 0x0F0) << 8) |
                             ((v & 0x0F0) << 4) | ((v & 0x00F) << 4) |
                             (v & 0x00F);
            } else if (hex.size() == 4) {
                typed.type = 0x1E;  // TYPE_INT_COLOR_ARGB4
                typed.data = ((v & 0xF000) << 16) |
                             ((v & 0xF000) << 12) |
                             ((v & 0x0F00) << 12) |
                             ((v & 0x0F00) << 8) | ((v & 0x00F0) << 8) |
                             ((v & 0x00F0) << 4) | ((v & 0x000F) << 4) |
                             (v & 0x000F);
            } else if (hex.size() == 6) {
                typed.type = 0x1D;  // TYPE_INT_COLOR_RGB8
                typed.data = 0xFF000000u | v;
            } else {
                typed.type = 0x1C;  // TYPE_INT_COLOR_ARGB8
                typed.data = v;
            }
            return typed;
        }
        fail("is not a #rgb/#argb/#rrggbb/#aarrggbb colour");
    }
    static const std::map<std::string, uint32_t> units = {
        {"px", 0}, {"dp", 1}, {"dip", 1}, {"sp", 2},
        {"pt", 3}, {"in", 4}, {"mm", 5}};
    for (const auto& unit : units) {
        if (value.size() > unit.first.size() &&
            endsWith(value, unit.first)) {
            std::string num =
                value.substr(0, value.size() - unit.first.size());
            try {
                size_t used = 0;
                double d = std::stod(num, &used);
                if (used == num.size()) {
                    typed.type = 0x05;  // TYPE_DIMENSION
                    typed.data = encodeComplex(d, unit.second);
                    return typed;
                }
            } catch (...) {
            }
        }
    }
    if (endsWith(value, "%p") || endsWith(value, "%")) {
        bool parent = endsWith(value, "%p");
        std::string num =
            value.substr(0, value.size() - (parent ? 2 : 1));
        try {
            size_t used = 0;
            double d = std::stod(num, &used);
            if (used == num.size()) {
                typed.type = 0x06;  // TYPE_FRACTION
                typed.data =
                    encodeComplex(d / 100.0, parent ? 1 : 0);
                return typed;
            }
        } catch (...) {
        }
    }
    {
        bool hex = startsWith(value, "0x") ||
                   startsWith(value, "-0x");
        try {
            size_t used = 0;
            long long v = std::stoll(value, &used, hex ? 16 : 10);
            if (used == value.size() &&
                value.find_first_not_of("-0123456789xabcdefABCDEF") ==
                    std::string::npos) {
                typed.type = hex ? 0x11 : 0x10;
                typed.data = static_cast<uint32_t>(v);
                return typed;
            }
        } catch (...) {
        }
        try {
            size_t used = 0;
            float f = std::stof(value, &used);
            if (used == value.size() &&
                value.find_first_of(".eE") != std::string::npos) {
                typed.type = 0x04;  // TYPE_FLOAT
                std::memcpy(&typed.data, &f, 4);
                return typed;
            }
        } catch (...) {
        }
    }
    typed.type = 0x03;  // TYPE_STRING
    typed.stringValue = unescapeString(raw);
    typed.hasString = true;
    return typed;
}

// Framework style-item enum values for the attributes
// library themes commonly set (public attrs.xml constants).
const std::map<std::string, int64_t>* frameworkItemEnums(
    const std::string& attrName) {
    static const std::map<std::string,
                          std::map<std::string, int64_t>>
        table = {
            {"windowSoftInputMode",
             {{"stateUnspecified", 0x00}, {"stateUnchanged", 0x01},
              {"stateHidden", 0x02}, {"stateAlwaysHidden", 0x03},
              {"stateVisible", 0x04}, {"stateAlwaysVisible", 0x05},
              {"adjustUnspecified", 0x00}, {"adjustResize", 0x10},
              {"adjustPan", 0x20}, {"adjustNothing", 0x30}}},
            {"gravity",
             {{"top", 0x30}, {"bottom", 0x50}, {"left", 0x03},
              {"right", 0x05}, {"center_vertical", 0x10},
              {"fill_vertical", 0x70}, {"center_horizontal", 0x01},
              {"fill_horizontal", 0x07}, {"center", 0x11},
              {"fill", 0x77}, {"start", 0x00800003},
              {"end", 0x00800005}}},
            {"textStyle",
             {{"normal", 0}, {"bold", 1}, {"italic", 2}}},
            {"visibility",
             {{"visible", 0}, {"invisible", 4}, {"gone", 8}}},
            {"orientation",
             {{"horizontal", 0}, {"vertical", 1}}},
            {"ellipsize",
             {{"none", 0}, {"start", 1}, {"middle", 2},
              {"end", 3}, {"marquee", 4}}},
        };
    auto it = table.find(attrName);
    return it == table.end() ? nullptr : &it->second;
}

uint32_t attrFormatFlags(const manifest::Node& node,
                         const std::string& where) {
    static const std::map<std::string, uint32_t> formats = {
        {"reference", 1 << 0}, {"string", 1 << 1},
        {"integer", 1 << 2},   {"boolean", 1 << 3},
        {"color", 1 << 4},     {"float", 1 << 5},
        {"dimension", 1 << 6}, {"fraction", 1 << 7},
        {"enum", 1 << 16},     {"flags", 1 << 17}};
    uint32_t flags = 0;
    std::string format = node.attribute("format");
    if (!format.empty()) {
        for (const std::string& part : split(format, '|')) {
            auto it = formats.find(trim(part));
            if (it == formats.end())
                throw Error("aar resources: " + where +
                            " attr format '" + trim(part) +
                            "' is unknown");
            flags |= it->second;
        }
    }
    for (const manifest::Node& child : node.children) {
        if (child.name == "enum") flags |= 1 << 16;
        if (child.name == "flag") flags |= 1 << 17;
    }
    if (flags == 0) flags = (1 << 0) | (1 << 1);  // reference|string
    return flags;
}

}  // namespace

std::map<std::string, std::map<std::string, int64_t>> attrEnums(
    const Set& set) {
    std::map<std::string, std::map<std::string, int64_t>> out;
    for (const auto& kv : set.entries) {
        const Entry& entry = kv.second;
        if (entry.type != "attr") continue;
        for (const Variant& variant : entry.variants) {
            if (!variant.isValue) continue;
            for (const manifest::Node& child :
                 variant.node.children) {
                if (child.name != "enum" && child.name != "flag")
                    continue;
                std::string name = child.attribute("name");
                std::string value = child.attribute("value");
                if (name.empty() || value.empty()) continue;
                try {
                    out[entry.name][name] =
                        std::stoll(value, nullptr, 0);
                } catch (...) {
                }
            }
        }
    }
    return out;
}

std::vector<ApkExtras::Resource> compileKept(
    const Set& set, const std::vector<std::string>& keptInOrder,
    const std::map<std::string, uint32_t>& idMap,
    const Framework& framework) {
    std::vector<ApkExtras::Resource> out;
    auto enums = attrEnums(set);
    for (const std::string& key : keptInOrder) {
        auto entryIt = set.entries.find(key);
        if (entryIt == set.entries.end())
            throw Error("aar resources: kept resource " + key +
                        " is not in the merged set");
        const Entry& entry = entryIt->second;
        if (entry.type == "styleable") continue;  // R only, no arsc
        auto idIt = idMap.find(key);
        if (idIt == idMap.end())
            throw Error("aar resources: kept resource " + key +
                        " has no assigned id");
        ApkExtras::Resource resource;
        resource.type = entry.type;
        resource.name = entry.name;
        resource.expectedId = idIt->second;
        for (const Variant& variant : entry.variants) {
            std::string where = key + " from " + variant.source;
            ApkExtras::Resource::ConfigValue cv;
            cv.config = configForQualifier(variant.qualifier, where);
            if (!variant.isValue) {
                cv.path = variant.apkPath;
                cv.valueType = 0x03;
                cv.stringValue = variant.apkPath;
                cv.hasString = true;
                if (endsWith(variant.apkPath, ".xml") &&
                    entry.type != "raw") {
                    std::string text(variant.bytes.begin(),
                                     variant.bytes.end());
                    manifest::Node root =
                        manifest::xml::parse(text, where);
                    manifest::axml::EncodeOptions options;
                    options.resourceIds = idMap;
                    options.frameworkAttr = framework.attr;
                    options.frameworkResource =
                        [&framework](const std::string& type,
                                     const std::string& name) {
                            return frameworkId(framework, type,
                                               name);
                        };
                    options.appAttrEnums = enums;
                    cv.bytes = manifest::axml::encode(root, options);
                } else {
                    cv.bytes = variant.bytes;
                }
                resource.configs.push_back(std::move(cv));
                continue;
            }
            const manifest::Node& node = variant.node;
            const std::string& tag = node.name;
            if (entry.type == "style") {
                cv.isComplex = true;
                std::string parent = node.attribute("parent");
                if (!parent.empty()) {
                    Typed parentRef = typeValueText(
                        startsWith(parent, "@") ? parent
                                                : "@style/" + parent,
                        where + " parent", idMap, framework);
                    cv.parentId = parentRef.data;
                } else {
                    size_t dot = entry.name.rfind('.');
                    if (dot != std::string::npos) {
                        auto pit = idMap.find(
                            "style/" + entry.name.substr(0, dot));
                        if (pit != idMap.end())
                            cv.parentId = pit->second;
                    }
                }
                for (const manifest::Node& item : node.children) {
                    if (item.name != "item") continue;
                    std::string itemName = item.attribute("name");
                    if (itemName.empty())
                        throw Error("aar resources: " + where +
                                    " style item has no name");
                    uint32_t attrId = 0;
                    const std::map<std::string, int64_t>* itemEnums =
                        nullptr;
                    if (startsWith(itemName, "android:")) {
                        std::string local = itemName.substr(8);
                        if (framework.attr)
                            attrId = framework.attr(local);
                        if (!attrId)
                            throw Error(
                                "aar resources: " + where +
                                " style item '" + itemName +
                                "' is not a framework attribute in "
                                "android.jar");
                        itemEnums = frameworkItemEnums(local);
                    } else {
                        auto ait = idMap.find("attr/" + itemName);
                        if (ait != idMap.end()) {
                            attrId = ait->second;
                            auto eit = enums.find(itemName);
                            if (eit != enums.end())
                                itemEnums = &eit->second;
                        } else if (framework.attr) {
                            attrId = framework.attr(itemName);
                            itemEnums = frameworkItemEnums(itemName);
                        }
                        if (!attrId)
                            throw Error(
                                "aar resources: " + where +
                                " style item '" + itemName +
                                "' is neither a merged attr nor a "
                                "framework attribute");
                    }
                    Typed value = typeValueText(
                        item.text, where + " item " + itemName, idMap,
                        framework, itemEnums);
                    ApkExtras::Resource::MapItem mapItem;
                    mapItem.key = attrId;
                    mapItem.valueType = value.type;
                    mapItem.data = value.data;
                    mapItem.stringValue = value.stringValue;
                    mapItem.hasString = value.hasString;
                    cv.mapItems.push_back(std::move(mapItem));
                }
            } else if (entry.type == "attr") {
                cv.isComplex = true;
                cv.parentId = 0;
                ApkExtras::Resource::MapItem typeItem;
                typeItem.key = 0x01000000;  // ResTable_map ATTR_TYPE
                typeItem.valueType = 0x10;
                typeItem.data = attrFormatFlags(node, where);
                cv.mapItems.push_back(typeItem);
                for (const manifest::Node& child : node.children) {
                    if (child.name != "enum" && child.name != "flag")
                        continue;
                    std::string enumName = child.attribute("name");
                    auto idEntry = idMap.find("id/" + enumName);
                    if (idEntry == idMap.end())
                        throw Error("aar resources: " + where +
                                    " enum '" + enumName +
                                    "' has no id resource");
                    ApkExtras::Resource::MapItem mapItem;
                    mapItem.key = idEntry->second;
                    mapItem.valueType = 0x10;
                    try {
                        mapItem.data = static_cast<uint32_t>(
                            std::stoll(child.attribute("value"),
                                       nullptr, 0));
                    } catch (...) {
                        throw Error("aar resources: " + where +
                                    " enum '" + enumName +
                                    "' value '" +
                                    child.attribute("value") +
                                    "' is not an integer");
                    }
                    cv.mapItems.push_back(mapItem);
                }
            } else if (entry.type == "array" ||
                       entry.type == "plurals") {
                cv.isComplex = true;
                cv.parentId = 0;
                static const std::map<std::string, uint32_t>
                    quantities = {{"other", 0x01000004},
                                  {"zero", 0x01000005},
                                  {"one", 0x01000006},
                                  {"two", 0x01000007},
                                  {"few", 0x01000008},
                                  {"many", 0x01000009}};
                uint32_t index = 0;
                for (const manifest::Node& item : node.children) {
                    if (item.name != "item") continue;
                    ApkExtras::Resource::MapItem mapItem;
                    if (entry.type == "plurals") {
                        std::string quantity =
                            item.attribute("quantity");
                        auto qit = quantities.find(quantity);
                        if (qit == quantities.end())
                            throw Error("aar resources: " + where +
                                        " plurals quantity '" +
                                        quantity + "' is unknown");
                        mapItem.key = qit->second;
                    } else {
                        mapItem.key = 0x01000001 + index;
                    }
                    ++index;
                    Typed value = typeValueText(flattenText(item), where,
                                                idMap, framework);
                    // Array items written as plain text are
                    // strings even when they look numeric,
                    // unless the array is integer-array.
                    if (tag == "string-array" &&
                        value.type != 0x01 && value.type != 0x02) {
                        value.type = 0x03;
                        value.stringValue =
                            unescapeString(flattenText(item));
                        value.hasString = true;
                    }
                    mapItem.valueType = value.type;
                    mapItem.data = value.data;
                    mapItem.stringValue = value.stringValue;
                    mapItem.hasString = value.hasString;
                    cv.mapItems.push_back(std::move(mapItem));
                }
            } else if (entry.type == "id") {
                cv.valueType = 0x12;  // TYPE_INT_BOOLEAN false
                cv.data = 0;
                cv.entryFlags = 0x0004;  // FLAG_WEAK (aapt2 ids)
            } else if (entry.type == "string") {
                cv.valueType = 0x03;
                cv.stringValue =
                    unescapeString(flattenText(node));
                cv.hasString = true;
            } else {
                // color/dimen/integer/bool/fraction and
                // generic <item type="..."> values.
                if (!node.children.empty())
                    throw Error("aar resources: " + where +
                                " value contains child elements");
                Typed value = typeValueText(node.text, where, idMap,
                                            framework);
                cv.valueType = value.type;
                cv.data = value.data;
                cv.stringValue = value.stringValue;
                cv.hasString = value.hasString;
            }
            resource.configs.push_back(std::move(cv));
        }
        out.push_back(std::move(resource));
    }
    return out;
}

std::vector<dex::DexClass> buildRClasses(
    const Set& set, const std::string& appPackageBinary,
    const std::map<std::string, uint32_t>& idMap,
    const std::set<std::string>& skipPackages,
    std::vector<std::string>& notes) {
    // package -> type -> fields (name -> id or styleable attrs)
    struct FieldSpec {
        std::string name;
        bool isArray = false;
        uint32_t id = 0;
        std::vector<uint32_t> arrayIds;
    };
    // Energy (2026-12-19): addField used to dedup by linear
    // scan over the (package, type) field list -- quadratic
    // in the largest R$type (the app R$attr/R$id lists run
    // to ~1k fields, ~0.5M name compares per build, the
    // single largest pre-bootstrap CPU item). Duplicates
    // are now dropped at emit time: fields are stable-sorted
    // by name there anyway, so an adjacent unique keeps the
    // first-added field of each name, exactly the old
    // first-wins rule. The last (package, type) list is
    // cached (adds arrive grouped by package, and the app
    // pass walks idMap in type order), so the common add
    // skips both map tree walks; map nodes are stable, so
    // the cached pointer stays valid across inserts.
    std::map<std::string,
             std::map<std::string, std::vector<FieldSpec>,
                      std::less<>>,
             std::less<>>
        byPackage;
    std::string_view lastPackage, lastType;
    std::vector<FieldSpec>* lastFields = nullptr;
    auto addField = [&](std::string_view package,
                        std::string_view type,
                        FieldSpec&& field) {
        // R field names: aapt turns '.'/'-' in resource
        // names into '_' (style/AlertDialog.AppCompat ->
        // R$style.AlertDialog_AppCompat); a dotted field
        // name is not a legal DEX member name.
        for (char& c : field.name)
            if (c == '.' || c == '-') c = '_';
        if (!lastFields || package != lastPackage ||
            type != lastType) {
            auto pkgIt = byPackage.find(package);
            if (pkgIt == byPackage.end())
                pkgIt = byPackage
                            .emplace(std::string(package),
                                     std::map<std::string,
                                              std::vector<FieldSpec>,
                                              std::less<>>())
                            .first;
            auto typeIt = pkgIt->second.find(type);
            if (typeIt == pkgIt->second.end())
                typeIt = pkgIt->second
                             .emplace(std::string(type),
                                      std::vector<FieldSpec>())
                             .first;
            lastPackage = pkgIt->first;
            lastType = typeIt->first;
            lastFields = &typeIt->second;
        }
        lastFields->push_back(std::move(field));
    };
    auto styleableAttrs = [&](const std::string& name,
                              std::vector<uint32_t>& attrIds,
                              std::vector<std::string>& attrNames) {
        auto it = set.entries.find("styleable/" + name);
        if (it == set.entries.end()) return false;
        for (const Variant& variant : it->second.variants) {
            if (!variant.isValue) continue;
            for (const manifest::Node& attr :
                 variant.node.children) {
                if (attr.name != "attr") continue;
                std::string attrName = attr.attribute("name");
                if (attrName.empty()) continue;
                attrNames.push_back(attrName);
                uint32_t attrId = 0;
                if (startsWith(attrName, "android:")) {
                    // Framework attr id comes from the caller
                    // through idMap's android:attr/ entries.
                    auto ait =
                        idMap.find("android:attr/" +
                                   attrName.substr(8));
                    if (ait != idMap.end()) attrId = ait->second;
                } else {
                    auto ait = idMap.find("attr/" + attrName);
                    if (ait != idMap.end()) attrId = ait->second;
                }
                attrIds.push_back(attrId);
            }
            return true;
        }
        return false;
    };
    // R.txt names are already sanitised (AlertDialog_AppCompat
    // for style/AlertDialog.AppCompat): map back to the
    // resource key for the id lookup.
    std::map<std::string, std::string> sanitisedKeys;
    for (const auto& kv : set.entries) {
        if (kv.first.find_first_of(".-") == std::string::npos)
            continue;
        std::string alias = kv.first;
        for (char& c : alias)
            if (c == '.' || c == '-') c = '_';
        sanitisedKeys[alias] = kv.first;
    }
    for (const auto& pkg : set.rByPackage) {
        if (skipPackages.count(pkg.first)) continue;
        for (const binding::REntry& entry : pkg.second) {
            std::string key = entry.type + "/" + entry.name;
            if (entry.kind == "int[]") {
                std::vector<uint32_t> attrIds;
                std::vector<std::string> attrNames;
                if (!styleableAttrs(entry.name, attrIds, attrNames)) {
                    notes.push_back(
                        "R.txt styleable " + entry.name + " from " +
                        entry.sourceAar +
                        " has no declare-styleable in the merged "
                        "set; R field skipped");
                    continue;
                }
                FieldSpec field;
                field.name = entry.name;
                field.isArray = true;
                field.arrayIds = std::move(attrIds);
                addField(pkg.first, entry.type, std::move(field));
                for (size_t i = 0; i < attrNames.size(); ++i) {
                    std::string local = attrNames[i];
                    if (startsWith(local, "android:"))
                        local = "android_" + local.substr(8);
                    FieldSpec index;
                    index.name = entry.name + "_" + local;
                    index.id = static_cast<uint32_t>(i);
                    addField(pkg.first, entry.type, std::move(index));
                }
                continue;
            }
            auto idIt = idMap.find(key);
            if (idIt == idMap.end()) {
                auto ait = sanitisedKeys.find(key);
                if (ait != sanitisedKeys.end())
                    idIt = idMap.find(ait->second);
            }
            if (idIt == idMap.end()) {
                // Styleable index entries (Widget_customColor)
                // are generated from declare-styleable above.
                if (entry.type == "styleable" &&
                    entry.name.find('_') != std::string::npos)
                    continue;
                notes.push_back(
                    "R.txt entry " + key + " from " +
                    entry.sourceAar +
                    " has no merged resource; R field skipped");
                continue;
            }
            FieldSpec field;
            field.name = entry.name;
            field.id = idIt->second;
            addField(pkg.first, entry.type, std::move(field));
        }
    }
    // App package R over every merged/app resource.
    if (!skipPackages.count(appPackageBinary)) {
        for (const auto& kv : idMap) {
            size_t slash = kv.first.find('/');
            if (slash == std::string::npos) continue;
            std::string_view type(kv.first.data(), slash);
            if (type == "android:attr" || type == "styleable")
                continue;
            FieldSpec field;
            field.name = kv.first.substr(slash + 1);
            field.id = kv.second;
            addField(appPackageBinary, type, std::move(field));
        }
        for (const auto& kv : set.entries) {
            if (kv.second.type != "styleable") continue;
            std::vector<uint32_t> attrIds;
            std::vector<std::string> attrNames;
            if (!styleableAttrs(kv.second.name, attrIds, attrNames))
                continue;
            FieldSpec field;
            field.name = kv.second.name;
            field.isArray = true;
            field.arrayIds = std::move(attrIds);
            addField(appPackageBinary, "styleable",
                         std::move(field));
            for (size_t i = 0; i < attrNames.size(); ++i) {
                std::string local = attrNames[i];
                if (startsWith(local, "android:"))
                    local = "android_" + local.substr(8);
                FieldSpec index;
                index.name = kv.second.name + "_" + local;
                index.id = static_cast<uint32_t>(i);
                addField(appPackageBinary, "styleable",
                         std::move(index));
            }
        }
    }
    std::vector<dex::DexClass> classes;
    {
        size_t classCount = 0;
        for (const auto& pkg : byPackage)
            classCount += 1 + pkg.second.size();
        classes.reserve(classCount);
    }
    for (auto& pkg : byPackage) {
        // Outer R class (empty) so R$type's outer resolves.
        {
            dex::DexClass outer;
            outer.binaryName = pkg.first + "/R";
            outer.superName = "java/lang/Object";
            outer.accessFlags = 0x0011;  // public final
            outer.sourceFile = "R.java";
            dex::DexMethod ctor;
            ctor.name = "<init>";
            ctor.descriptor = "()V";
            ctor.accessFlags = 0x10002;  // private constructor
            ctor.registersSize = 1;
            ctor.insSize = 1;
            ctor.outsSize = 1;
            ctor.code = {0x1070, 0, 0, 0x000E};
            dex::DexRefFixup fix;
            fix.kind = dex::DexRefFixup::Kind::Method;
            fix.codeUnitOffset = 1;
            fix.owner = "Ljava/lang/Object;";
            fix.name = "<init>";
            fix.descriptor = "()V";
            ctor.fixups.push_back(fix);
            outer.methods.push_back(std::move(ctor));
            classes.push_back(std::move(outer));
        }
        for (auto& type : pkg.second) {
            dex::DexClass cls;
            cls.binaryName = pkg.first + "/R$" + type.first;
            cls.superName = "java/lang/Object";
            cls.accessFlags = 0x0019;  // public static final
            cls.sourceFile = "R.java";
            dex::DexMethod ctor;
            ctor.name = "<init>";
            ctor.descriptor = "()V";
            ctor.accessFlags = 0x10002;  // private constructor
            ctor.registersSize = 1;
            ctor.insSize = 1;
            ctor.outsSize = 1;
            ctor.code = {0x1070, 0, 0, 0x000E};
            dex::DexRefFixup fix;
            fix.kind = dex::DexRefFixup::Kind::Method;
            fix.codeUnitOffset = 1;
            fix.owner = "Ljava/lang/Object;";
            fix.name = "<init>";
            fix.descriptor = "()V";
            ctor.fixups.push_back(fix);
            cls.methods.push_back(std::move(ctor));
            std::vector<FieldSpec> fields =
                std::move(type.second);
            // Stable sort + adjacent unique: the first-added
            // field of a name wins (the old addField rule),
            // and unique names sort exactly as std::sort
            // ordered them before.
            std::stable_sort(
                fields.begin(), fields.end(),
                [](const FieldSpec& a, const FieldSpec& b) {
                    return a.name < b.name;
                });
            fields.erase(
                std::unique(fields.begin(), fields.end(),
                            [](const FieldSpec& a,
                               const FieldSpec& b) {
                                return a.name == b.name;
                            }),
                fields.end());
            cls.fields.reserve(fields.size());
            // Styleable int[] fields initialise in <clinit>
            // (javac shape). An encoded-array static value is
            // legal DEX but dexdump aborts on it
            // (EncodedArrayValueIterator: type Array
            // unimplemented) and d8 never emits it.
            dex::DexMethod clinit;
            clinit.name = "<clinit>";
            clinit.descriptor = "()V";
            clinit.accessFlags = 0x10008;  // static constructor
            clinit.registersSize = 3;
            for (const FieldSpec& field : fields) {
                dex::DexField dexField;
                dexField.name = field.name;
                dexField.accessFlags = 0x0019;  // public static final
                if (field.isArray) {
                    dexField.type = "[I";
                    auto& code = clinit.code;
                    code.push_back(0x0013);  // const/16 v0, #size
                    code.push_back(static_cast<uint16_t>(
                        field.arrayIds.size()));
                    code.push_back(0x0023);  // new-array v0, v0, [I
                    dex::DexRefFixup typeFix;
                    typeFix.kind = dex::DexRefFixup::Kind::Type;
                    typeFix.codeUnitOffset =
                        static_cast<uint32_t>(code.size());
                    typeFix.descriptor = "[I";
                    clinit.fixups.push_back(typeFix);
                    code.push_back(0);
                    for (size_t i = 0; i < field.arrayIds.size();
                         ++i) {
                        code.push_back(0x0114);  // const v1, #id
                        code.push_back(static_cast<uint16_t>(
                            field.arrayIds[i] & 0xFFFF));
                        code.push_back(static_cast<uint16_t>(
                            field.arrayIds[i] >> 16));
                        code.push_back(0x0213);  // const/16 v2, #i
                        code.push_back(static_cast<uint16_t>(i));
                        code.push_back(0x014B);  // aput v1, v0, v2
                        code.push_back(0x0200);
                    }
                    code.push_back(0x0069);  // sput-object v0, field
                    dex::DexRefFixup fieldFix;
                    fieldFix.kind = dex::DexRefFixup::Kind::Field;
                    fieldFix.codeUnitOffset =
                        static_cast<uint32_t>(code.size());
                    fieldFix.owner = "L" + cls.binaryName + ";";
                    fieldFix.name = field.name;
                    fieldFix.descriptor = "[I";
                    clinit.fixups.push_back(fieldFix);
                    code.push_back(0);
                } else {
                    dexField.type = "I";
                    dex::DexValue value;
                    value.kind = dex::DexValue::Kind::Int;
                    value.integer = static_cast<int32_t>(field.id);
                    dexField.constantValue = value;
                }
                cls.fields.push_back(std::move(dexField));
            }
            if (!clinit.code.empty()) {
                clinit.code.push_back(0x000E);  // return-void
                cls.methods.push_back(std::move(clinit));
            }
            classes.push_back(std::move(cls));
        }
    }
    return classes;
}

}  // namespace aster::resources
