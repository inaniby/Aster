// Shared helpers inside the manifest module (not a public header).
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "manifest/manifest.h"

namespace aster::manifest::detail {

inline std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

inline bool startsWith(const std::string& s, const char* prefix) {
    size_t n = 0;
    while (prefix[n]) ++n;
    return s.compare(0, n, prefix) == 0;
}

inline bool contains(const std::vector<std::string>& v,
                     const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

// Insert keeping first occurrence; returns true when newly added.
inline bool addUnique(std::vector<std::string>& v, const std::string& s) {
    if (contains(v, s)) return false;
    v.push_back(s);
    return true;
}

inline bool hasAttribute(const Node& node, const std::string& name) {
    for (const auto& kv : node.attributes)
        if (kv.first == name) return true;
    return false;
}

inline void setAttribute(Node& node, const std::string& name,
                         const std::string& value) {
    for (auto& kv : node.attributes)
        if (kv.first == name) {
            kv.second = value;
            return;
        }
    node.attributes.emplace_back(name, value);
}

inline Node makeNode(const std::string& name) {
    Node n;
    n.name = name;
    return n;
}

// Android component-name resolution: ".Foo" and bare "Foo" are
// relative to the package, a dotted name is already absolute.
inline std::string expandClassName(const std::string& packageName,
                                   const std::string& name) {
    if (name.empty()) return name;
    if (name[0] == '.') return packageName + name;
    if (name.find('.') == std::string::npos)
        return packageName + "." + name;
    return name;
}

inline bool isComponentTag(const std::string& tag) {
    return tag == "activity" || tag == "activity-alias" ||
           tag == "service" || tag == "receiver" || tag == "provider";
}

}  // namespace aster::manifest::detail
