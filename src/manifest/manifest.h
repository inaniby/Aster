// P4 manifest: declaration table, @附加清单 fragment parsing (default
// node application, named 节点= form, chained .节点("") form), AAR
// manifest merge, and binary AXML generation. Written from the AXML
// format; tiecc's manifest module is a behavioural reference only.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "common/carrier_kind.h"
#include "common/common.h"

namespace aster::manifest {

struct Node {
    std::string name;
    // Attribute name as written: "android:name", "package", ...
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<Node> children;
    // Character data directly under this element ("" when only
    // whitespace / none). Manifest elements rarely carry text, but
    // the XML/AXML round trip keeps it instead of dropping it.
    std::string text;
    // Ordered mixed content: (-1, text segment) or
    // (child index, ""). `text` alone loses order when
    // markup interleaves character data (styled strings,
    // xliff <g> placeholders in AAR values).
    std::vector<std::pair<int, std::string>> content;
    std::string attribute(const std::string& name) const {
        for (const auto& kv : attributes)
            if (kv.first == name) return kv.second;
        return "";
    }
};

struct Fragment {
    std::string content;  // single XML root element
    std::string mount;    // manifest/application/activity/queries
    std::string owner;
    unsigned line = 0, column = 0;
};

struct Decl {
    std::string packageName, label, versionName = "1.0", soName;
    // Application icon/theme (resource references such as
    // "@mipmap/ic_launcher" or "@android:style/Theme.Material", or
    // numeric "@0x........" references from a binary AAR manifest),
    // the main activity's theme (@窗口主题), and the Application
    // subclass name (@全局应用 / android:name on <application>).
    // Empty means "not declared".
    std::string icon, theme, windowTheme, applicationName;
    int versionCode = 1, minSdk = 26, targetSdk = 35;
    CarrierKind carrierKind = CarrierKind::Activity;
    bool hasCode = true;       // a classes.dex is packaged
    bool debuggable = false;
    // Compressed packaging (default): the .so entry is deflated,
    // so <application> declares extractNativeLibs=true and the
    // installer extracts it. False (--no-compress) omits the
    // attribute, reproducing the historical manifest.
    bool extractNativeLibs = false;
    std::vector<std::string> permissions;
    std::vector<std::string> usesFeatures;
    std::vector<Fragment> fragments;
    // Merged AAR components (activity/service/receiver/provider nodes).
    std::vector<Node> components;
    std::vector<Node> queries;
    bool aarMerged = false;
    // Declared app resources, "type/name" -> assigned resource id
    // (0x7fTTNNNN). Symbolic references in fragments/attributes
    // (@xml/accessibility_config, @style/WindowTheme, ...) resolve
    // through this table at AXML encode time and are emitted as
    // TYPE_REFERENCE; an unresolved symbolic reference is a build
    // error, never a string-typed attribute (the installer rejects
    // e.g. <meta-data android:resource="@xml/..."> string-typed:
    // INSTALL_PARSE_FAILED_MANIFEST_MALFORMED, P6 demo4 device).
    // The driver assigns ids and packages the resource files;
    // packaging asserts the ids match its resources.arsc table.
    std::map<std::string, uint32_t> resourceIds;
    // Declared themes (@主题配置 / @主题配置.* on a 主题资源
    // variable): each becomes a style resource (complex arsc
    // entry: parent + colour items) packaged by the driver.
    // parentId is the framework parent (android.R.style) when
    // the parent names one; otherwise parentApp names another
    // declared theme whose id the driver resolves. Exactly one
    // of the two is set; a theme with neither is an error at
    // consumption time, never a parentless guess.
    struct ThemeItem {
        uint32_t attrId = 0;     // android.R.attr id
        uint32_t colorArgb = 0;  // TYPE_INT_COLOR_ARGB8 data
        std::string name;        // item name as written (alias)
    };
    struct ThemeDecl {
        std::string name;       // style name, e.g. "Blue"
        uint32_t parentId = 0;  // framework parent id, or 0
        std::string parentApp;  // declared-theme parent name, or ""
        std::vector<ThemeItem> items;
    };
    std::vector<ThemeDecl> themes;
};

// One P3 lowering record, copied by the driver.
struct Record {
    std::string kind, owner, name, value;
    unsigned line = 0, column = 0;
};

// Consume manifest records into the declaration: @附加权限,
// @附加清单 (all three decided forms), themes recorded as fragments
// only when they name a mountable node; anything unrecognised is an
// error, never silently dropped.
void consumeRecords(Decl& decl, const std::vector<Record>& records);

// Parse one @附加清单 fragment (single XML root) into a Node.
Node parseFragment(const std::string& content, const std::string& mount);

// Parsed AAR manifest facts for the merge.
struct AarManifest {
    std::string path, packageName, label, icon, theme;
    int minSdk = -1;
    std::vector<std::string> permissions;
    std::vector<Node> components;
    std::vector<Node> queries;
    std::vector<std::string> usesFeatures;
    // Non-component <application> children (meta-data, uses-library,
    // property, ...), carried into the merge as fragments, and
    // unrecognised top-level children, which the merge rejects by
    // name instead of dropping.
    std::vector<Node> applicationChildren;
    std::vector<Node> manifestChildren;
};

// Parse an AAR AndroidManifest.xml (binary AXML or text XML).
AarManifest parseAarManifest(const std::vector<uint8_t>& bytes,
                             const std::string& path);

// Merge AAR manifests into the declaration: app wins component
// conflicts, first AAR wins AAR-vs-AAR, permissions/features/queries
// deduped, label/icon/theme fill only empty app slots. This is the
// driver-wired merge (the deferred tiecc wiring, completed here).
void mergeAarManifests(Decl& decl, const std::vector<AarManifest>& aars);

// Generate binary AndroidManifest.xml (AXML) for the declaration.
// The main activity follows the carrier: 安卓窗口/安卓原生窗口 both
// declare <package>.TieDirectActivity when hasCode, with
// android.app.lib_name only on the native carrier. A duplicate
// component declaration (same tag and resolved android:name as the
// main activity or an earlier component) is an error, as is an
// android: attribute with no entry in the resource-id table:
// emitting it with id 0 would make Android silently ignore it.
std::vector<uint8_t> generateAxml(const Decl& decl);

// Static receivers declared through fragments (application mount),
// resolved to absolute names; used to decide TieDirectReceiver.
std::vector<std::string> staticReceiverNames(const Decl& decl);

bool isValidPackageName(const std::string& name);
bool isValidPermissionName(const std::string& name);

}  // namespace aster::manifest
