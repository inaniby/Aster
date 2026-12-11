// AAR AndroidManifest.xml parsing (text XML and binary AXML forms)
// and merging into the app declaration. Merge rules: the app wins
// component conflicts, the first AAR wins AAR-vs-AAR conflicts,
// permissions / uses-features / queries are deduplicated, and
// label/icon/theme only fill empty app slots.
#include <algorithm>
#include <set>

#include "manifest/axml.h"
#include "manifest/internal.h"
#include "manifest/manifest.h"
#include "manifest/xml.h"

namespace aster::manifest {
namespace {

using namespace detail;

int parseSdkInt(const std::string& value, const std::string& what) {
    if (value.empty()) return -1;
    try {
        size_t used = 0;
        int v = std::stoi(value, &used, 0);
        if (used != value.size()) throw Error("trailing characters");
        return v;
    } catch (...) {
        throw Error(what + ": bad integer '" + value + "'");
    }
}

std::string componentKey(const Node& node, const std::string& packageName) {
    return node.name + " " +
           expandClassName(packageName, node.attribute("android:name"));
}

}  // namespace

AarManifest parseAarManifest(const std::vector<uint8_t>& bytes,
                             const std::string& path) {
    std::string what = "AAR manifest " + path;
    Node root;
    if (axml::looksLikeAxml(bytes)) {
        root = axml::decode(bytes, what);
    } else {
        std::string text(bytes.begin(), bytes.end());
        root = xml::parse(text, what);
    }
    if (root.name != "manifest")
        throw Error(what + ": root element is <" + root.name +
                    ">, expected <manifest>");
    AarManifest out;
    out.path = path;
    out.packageName = root.attribute("package");
    for (const Node& child : root.children) {
        if (child.name == "uses-sdk") {
            out.minSdk = parseSdkInt(
                child.attribute("android:minSdkVersion"), what);
        } else if (child.name == "uses-permission" ||
                   child.name == "uses-permission-sdk-23" ||
                   child.name == "uses-permission-sdk-m") {
            std::string name = child.attribute("android:name");
            if (!name.empty()) addUnique(out.permissions, name);
        } else if (child.name == "uses-feature") {
            std::string gl = child.attribute("android:glEsVersion");
            std::string name = child.attribute("android:name");
            std::string required = child.attribute("android:required");
            if (!gl.empty())
                addUnique(out.usesFeatures, "glEsVersion=" + gl);
            else if (!name.empty())
                addUnique(out.usesFeatures,
                          required.empty() ? name
                                           : name + "=" + required);
        } else if (child.name == "queries") {
            for (const Node& q : child.children) out.queries.push_back(q);
        } else if (child.name == "application") {
            out.label = child.attribute("android:label");
            out.icon = child.attribute("android:icon");
            out.theme = child.attribute("android:theme");
            for (const Node& appChild : child.children) {
                if (isComponentTag(appChild.name))
                    out.components.push_back(appChild);
                else
                    out.applicationChildren.push_back(appChild);
            }
        }
        // supports-screens / uses-configuration describe the
        // library's own screens and are not merged (the app's
        // declaration governs). Anything else top-level has no Decl
        // slot and is recorded so the merge can reject it by name.
        else if (child.name != "supports-screens" &&
                 child.name != "uses-configuration") {
            out.manifestChildren.push_back(child);
        }
    }
    return out;
}

void mergeAarManifests(Decl& decl, const std::vector<AarManifest>& aars) {
    if (aars.empty()) return;
    decl.aarMerged = true;

    // Keys the app already declares: its components, its fragment
    // components, and the generated main activity. The app wins.
    std::set<std::string> taken;
    for (const Node& c : decl.components)
        taken.insert(componentKey(c, decl.packageName));
    for (const Fragment& f : decl.fragments) {
        if (f.mount != "application") continue;
        Node node = parseFragment(f.content, f.mount);
        if (isComponentTag(node.name))
            taken.insert(componentKey(node, decl.packageName));
    }
    std::string mainName = decl.hasCode
                               ? decl.packageName + ".TieDirectActivity"
                               : "android.app.NativeActivity";
    taken.insert("activity " + mainName);

    std::set<std::string> queryKeys;
    for (const Node& q : decl.queries) queryKeys.insert(xml::serialise(q));

    for (const AarManifest& aar : aars) {
        std::string where = "AAR manifest " + aar.path;
        if (aar.minSdk > decl.minSdk)
            throw Error(where + ": minSdkVersion " +
                        std::to_string(aar.minSdk) +
                        " is higher than the app's minSdk " +
                        std::to_string(decl.minSdk) +
                        " (the library would not install on the app's "
                        "oldest supported devices)");
        for (const std::string& p : aar.permissions)
            addUnique(decl.permissions, p);
        for (const std::string& f : aar.usesFeatures) {
            std::string name = f.substr(0, f.find('='));
            bool clash = false;
            for (const std::string& existing : decl.usesFeatures)
                if (existing.substr(0, existing.find('=')) == name &&
                    existing != f)
                    clash = true;
            if (clash)
                throw Error(where + ": uses-feature '" + f +
                            "' conflicts with an earlier declaration");
            addUnique(decl.usesFeatures, f);
        }
        for (Node component : aar.components) {
            // Relative names in an AAR are relative to the AAR's
            // own package, not the app's.
            std::string name = component.attribute("android:name");
            if (name.empty())
                throw Error(where + ": <" + component.name +
                            "> has no android:name");
            setAttribute(component, "android:name",
                         expandClassName(aar.packageName, name));
            std::string target =
                component.attribute("android:targetActivity");
            if (!target.empty())
                setAttribute(component, "android:targetActivity",
                             expandClassName(aar.packageName, target));
            std::string key = componentKey(component, decl.packageName);
            if (taken.count(key)) continue;  // app / first AAR wins
            taken.insert(key);
            decl.components.push_back(component);
        }
        for (const Node& q : aar.queries)
            if (queryKeys.insert(xml::serialise(q)).second)
                decl.queries.push_back(q);
        // meta-data / uses-library / property etc. from the AAR's
        // <application>: carry as application fragments so nothing
        // is dropped.
        for (const Node& child : aar.applicationChildren) {
            Fragment f;
            f.content = xml::serialise(child);
            f.mount = "application";
            f.owner = aar.path;
            decl.fragments.push_back(f);
        }
        for (const Node& child : aar.manifestChildren)
            throw Error(where + ": top-level <" + child.name +
                        "> has no manifest declaration slot; refusing "
                        "to silently drop it");
        if (decl.label.empty()) decl.label = aar.label;
        if (decl.icon.empty()) decl.icon = aar.icon;
        if (decl.theme.empty()) decl.theme = aar.theme;
    }
}

}  // namespace aster::manifest
