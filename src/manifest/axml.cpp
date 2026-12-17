#include "manifest/axml.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <utility>

#include "manifest/internal.h"

namespace aster::manifest::axml {
namespace {

const char* kAndroidNs = "http://schemas.android.com/apk/res/android";
const char* kToolsNs = "http://schemas.android.com/tools";
const char* kResAutoNs = "http://schemas.android.com/apk/res-auto";

// Framework attribute resource ids (android.R.attr values, public
// constants). Only manifest-relevant attributes are tabled; an
// android: attribute outside the table is an error at encode time
// so it can be added here deliberately instead of being dropped.
const std::map<std::string, uint32_t>& androidAttrIds() {
    static const std::map<std::string, uint32_t> table = {
        {"accountType", 0x0101028f},
        {"action", 0x0101002d},
        {"allowBackup", 0x01010280},
        {"allowClearUserData", 0x01010005},
        {"allowEmbedded", 0x010103f5},
        {"allowTaskReparenting", 0x01010204},
        {"alwaysRetainTaskState", 0x01010203},
        {"anyDensity", 0x0101026c},
        {"appCategory", 0x01010545},
        {"attributionTags", 0x01010642},
        {"authorities", 0x01010018},
        {"autoRemoveFromRecents", 0x01010447},
        {"autoRevokePermissions", 0x01010613},
        {"autoVerify", 0x010104ee},
        {"backupAgent", 0x0101027f},
        {"banner", 0x010103f2},
        {"canDisplayOnRemoteDevices", 0x01010650},
        // Accessibility-service config (res/xml) attributes;
        // ids from android.R.attr (javap android.jar, 2026-12-12).
        {"canPerformGestures", 0x0101050d},
        {"canRetrieveWindowContent", 0x01010385},
        {"category", 0x010103e8},
        {"clearTaskOnLaunch", 0x01010015},
        {"compatibleWidthLimitDp", 0x01010365},
        {"configChanges", 0x0101001f},
        {"data", 0x0101002e},
        {"dataExtractionRules", 0x0101063e},
        {"debuggable", 0x0101000f},
        {"defaultToDeviceProtectedStorage", 0x01010504},
        {"description", 0x01010020},
        {"directBootAware", 0x01010505},
        {"documentLaunchMode", 0x01010445},
        {"enableOnBackInvokedCallback", 0x0101066c},
        {"enabled", 0x0101000e},
        {"excludeFromRecents", 0x01010017},
        {"exported", 0x01010010},
        {"extractNativeLibs", 0x010104ea},
        {"finishOnCloseSystemDialogs", 0x010102a7},
        {"finishOnTaskLaunch", 0x01010014},
        {"forceQueryable", 0x01010608},
        {"foregroundServiceType", 0x01010599},
        {"fullBackupContent", 0x010104eb},
        {"fullBackupOnly", 0x01010473},
        {"functionalTest", 0x01010023},
        {"glEsVersion", 0x01010281},
        {"grantUriPermissions", 0x0101001b},
        {"handleProfiling", 0x01010022},
        {"hardwareAccelerated", 0x010102d3},
        {"hasCode", 0x0101000c},
        {"host", 0x01010028},
        {"icon", 0x01010002},
        {"initOrder", 0x0101001a},
        {"installLocation", 0x010102b7},
        {"isFeatureSplit", 0x0101055b},
        {"isGame", 0x010103f4},
        {"isolatedProcess", 0x010103a9},
        {"killAfterRestore", 0x0101029c},
        {"label", 0x01010001},
        {"largeHeap", 0x0101035a},
        {"largeScreens", 0x01010286},
        {"largestWidthLimitDp", 0x01010366},
        {"launchMode", 0x0101001d},
        {"localeConfig", 0x0101065b},
        {"logo", 0x010102be},
        {"manageSpaceActivity", 0x01010004},
        {"matchOrder", 0x0101044f},
        {"maxRecents", 0x01010446},
        {"maxSdkVersion", 0x01010271},
        {"mimeType", 0x01010026},
        {"minSdkVersion", 0x0101020c},
        {"multiArch", 0x0101048e},
        {"multiprocess", 0x01010013},
        {"name", 0x01010003},
        {"networkSecurityConfig", 0x01010527},
        {"noHistory", 0x0101022d},
        {"normalScreens", 0x01010285},
        {"order", 0x010101ea},
        {"path", 0x0101002a},
        {"pathAdvancedPattern", 0x01010620},
        {"pathPattern", 0x0101002c},
        {"pathPrefix", 0x0101002b},
        {"pathSuffix", 0x0101061e},
        {"permission", 0x01010006},
        {"permissionFlags", 0x010103c7},
        {"permissionGroup", 0x0101000a},
        {"persistableMode", 0x0101042d},
        {"persistent", 0x0101000d},
        {"port", 0x01010029},
        {"priority", 0x0101001c},
        {"process", 0x01010011},
        {"propertyName", 0x010102e1},
        {"protectionLevel", 0x01010009},
        {"readPermission", 0x01010007},
        {"relinquishTaskIdentity", 0x01010476},
        {"required", 0x0101028e},
        {"requiredAccountType", 0x010103d6},
        {"requiresSmallestWidthDp", 0x01010364},
        {"resizeableActivity", 0x010104f6},
        {"resource", 0x01010025},
        {"restoreAnyVersion", 0x010102ba},
        {"restrictedAccountType", 0x010103d5},
        {"roundIcon", 0x0101052c},
        {"scheme", 0x01010027},
        {"screenOrientation", 0x0101001e},
        {"sharedUserId", 0x0101000b},
        {"sharedUserLabel", 0x01010261},
        {"sharedUserMaxSdkVersion", 0x0101064d},
        {"showForAllUsers", 0x010104ef},
        {"showWhenLocked", 0x01010569},
        {"singleUser", 0x010103bf},
        {"smallScreens", 0x01010284},
        {"splitName", 0x01010549},
        {"stateNotNeeded", 0x01010016},
        {"stopWithTask", 0x0101036a},
        {"supportsRtl", 0x010103af},
        {"syncable", 0x01010019},
        {"targetActivity", 0x01010202},
        {"targetClass", 0x0101002f},
        {"targetPackage", 0x01010021},
        {"targetProcesses", 0x01010541},
        {"targetSandboxVersion", 0x0101054c},
        {"targetSdkVersion", 0x01010270},
        {"taskAffinity", 0x01010012},
        {"testOnly", 0x01010272},
        {"theme", 0x01010000},
        {"turnScreenOn", 0x0101056a},
        {"useEmbeddedDex", 0x0101059e},
        {"usesCleartextTraffic", 0x010104ec},
        {"usesPermissionFlags", 0x01010644},
        {"value", 0x01010024},
        {"versionCode", 0x0101021b},
        {"versionCodeMajor", 0x01010576},
        {"versionName", 0x0101021c},
        {"visibleToInstantApps", 0x01010531},
        {"vmSafeMode", 0x010102b8},
        {"windowLayoutInDisplayCutoutMode", 0x01010586},
        {"windowSoftInputMode", 0x0101022b},
        {"writePermission", 0x01010008},
        {"xlargeScreens", 0x010102bf},
    };
    return table;
}

const std::set<std::string>& boolAttrs() {
    static const std::set<std::string> s = {
        "allowAudioPlaybackCapture", "allowBackup", "allowClearUserData",
        "allowEmbedded", "allowTaskReparenting", "alwaysRetainTaskState",
        "anyDensity", "autoRemoveFromRecents", "autoRevokePermissions",
        "autoVerify", "clearTaskOnLaunch", "debuggable",
        "defaultToDeviceProtectedStorage", "directBootAware", "enabled",
        "excludeFromRecents", "exported", "extractNativeLibs",
        "finishOnCloseSystemDialogs", "finishOnTaskLaunch", "forceQueryable",
        "fullBackupOnly", "functionalTest", "grantUriPermissions",
        "handleProfiling", "hardwareAccelerated", "hasCode", "isGame",
        "isolatedProcess", "killAfterRestore", "largeHeap", "largeScreens",
        "multiprocess", "noHistory", "normalScreens", "persistent",
        "relinquishTaskIdentity", "required", "resizeableActivity",
        "restoreAnyVersion", "showForAllUsers",
        "showWhenLocked", "singleUser", "smallScreens", "stateNotNeeded",
        "stopWithTask", "supportsRtl", "syncable", "testOnly", "turnScreenOn",
        "useEmbeddedDex", "usesCleartextTraffic", "visibleToInstantApps",
        "vmSafeMode", "xlargeScreens", "enableOnBackInvokedCallback",
        "canPerformGestures", "canRetrieveWindowContent",
    };
    return s;
}

const std::set<std::string>& intAttrs() {
    static const std::set<std::string> s = {
        "appCategory", "compatibleWidthLimitDp", "configChanges",
        "documentLaunchMode", "foregroundServiceType", "glEsVersion",
        "initOrder", "installLocation", "largestWidthLimitDp", "launchMode",
        "matchOrder", "maxRecents", "maxSdkVersion", "minSdkVersion",
        "order", "persistableMode", "port", "priority", "protectionLevel",
        "requiresSmallestWidthDp", "screenOrientation", "sharedUserMaxSdkVersion",
        "targetSandboxVersion", "targetSdkVersion", "versionCode",
        "versionCodeMajor", "windowLayoutInDisplayCutoutMode",
        "windowSoftInputMode",
    };
    return s;
}

// Named enum / flag values for the integer attributes above, as
// written in text manifests. Unknown names are errors.
const std::map<std::string, std::map<std::string, int64_t>>& enumValues() {
    static const std::map<std::string, std::map<std::string, int64_t>> m = {
        {"launchMode",
         {{"standard", 0}, {"singleTop", 1}, {"singleTask", 2},
          {"singleInstance", 3}, {"singleInstancePerTask", 4}}},
        {"screenOrientation",
         {{"unspecified", -1}, {"landscape", 0}, {"portrait", 1},
          {"user", 2}, {"behind", 3}, {"sensor", 4}, {"nosensor", 5},
          {"sensorLandscape", 6}, {"sensorPortrait", 7},
          {"reverseLandscape", 8}, {"reversePortrait", 9},
          {"fullSensor", 10}, {"userLandscape", 11}, {"userPortrait", 12},
          {"fullUser", 13}, {"locked", 14}}},
        {"installLocation",
         {{"auto", 0}, {"internalOnly", 1}, {"preferExternal", 2}}},
        {"documentLaunchMode",
         {{"none", 0}, {"intoExisting", 1}, {"always", 2}, {"never", 3}}},
        {"persistableMode",
         {{"persistRootOnly", 0}, {"persistAcrossReboots", 1},
          {"persistNever", 2}}},
        {"appCategory",
         {{"game", 0}, {"audio", 1}, {"video", 2}, {"image", 3},
          {"social", 4}, {"news", 5}, {"maps", 6}, {"productivity", 7},
          {"accessibility", 8}}},
        {"windowLayoutInDisplayCutoutMode",
         {{"default", 0}, {"shortEdges", 1}, {"never", 2}, {"always", 3}}},
        {"protectionLevel",
         {{"normal", 0}, {"dangerous", 1}, {"signature", 2},
          {"signatureOrSystem", 3}, {"privileged", 0x10},
          {"development", 0x20}, {"appop", 0x40}, {"preinstalled", 0x80},
          {"setup", 0x100}, {"instant", 0x200}, {"runtime", 0x400},
          {"vendorPrivileged", 0x800}, {"textClassifier", 0x1000},
          {"configurator", 0x2000}, {"incidentReportApprover", 0x4000},
          {"appPredictor", 0x8000}, {"companion", 0x10000},
          {"retailDemo", 0x20000}, {"recents", 0x40000}, {"role", 0x80000},
          {"knownSigner", 0x100000}, {"module", 0x200000}}},
        {"configChanges",
         {{"mcc", 0x0001}, {"mnc", 0x0002}, {"locale", 0x0004},
          {"touchscreen", 0x0008}, {"keyboard", 0x0010},
          {"keyboardHidden", 0x0020}, {"navigation", 0x0040},
          {"orientation", 0x0080}, {"screenLayout", 0x0100},
          {"uiMode", 0x0200}, {"screenSize", 0x0400},
          {"smallestScreenSize", 0x0800}, {"density", 0x1000},
          {"layoutDirection", 0x2000}, {"colorMode", 0x4000},
          {"fontScale", 0x40000000}, {"fontWeightAdjustment", 0x80000000LL}}},
        {"windowSoftInputMode",
         {{"stateUnspecified", 0x00}, {"stateUnchanged", 0x01},
          {"stateHidden", 0x02}, {"stateAlwaysHidden", 0x03},
          {"stateVisible", 0x04}, {"stateAlwaysVisible", 0x05},
          {"adjustUnspecified", 0x00}, {"adjustResize", 0x10},
          {"adjustPan", 0x20}, {"adjustNothing", 0x30}}},
        {"foregroundServiceType",
         {{"dataSync", 0x0001}, {"mediaPlayback", 0x0002},
          {"phoneCall", 0x0004}, {"location", 0x0008},
          {"connectedDevice", 0x0010}, {"mediaProjection", 0x0020},
          {"camera", 0x0040}, {"microphone", 0x0080}, {"health", 0x0100},
          {"remoteMessaging", 0x0200}, {"systemExempted", 0x0400},
          {"shortService", 0x0800}, {"specialUse", 0x1000},
          {"mediaProcessing", 0x2000}}},
    };
    return m;
}

struct TypedValue {
    uint8_t type = 0x03;  // TYPE_STRING
    uint32_t data = 0;    // string-pool index when type is STRING
};

bool parseInt64(const std::string& s, int base, int64_t& out) {
    if (s.empty()) return false;
    try {
        size_t used = 0;
        long long v = std::stoll(s, &used, base);
        if (used != s.size()) return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

// Framework style ids (android.R.style public constants, javap
// android.jar 2026-12-12) for the themes the stdlib names. A
// framework reference outside this table is an error, not a
// string: add the id here deliberately.
const std::map<std::string, uint32_t>& frameworkStyleIds() {
    static const std::map<std::string, uint32_t> table = {
        {"Theme.Holo", 0x0103006b},
        {"Theme.Holo.Light", 0x0103006e},
        {"Theme.Holo.Light.DarkActionBar", 0x01030119},
        {"Theme.Holo.Light.NoActionBar", 0x010300f0},
        {"Theme.Holo.NoActionBar", 0x0103006c},
        {"Theme.Material", 0x01030224},
        {"Theme.Material.Light", 0x01030237},
        {"Theme.Material.Light.DarkActionBar", 0x01030238},
        {"Theme.Material.Light.NoActionBar", 0x01030241},
        {"Theme.Material.NoActionBar", 0x0103022e},
    };
    return table;
}

bool isRefNameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.';
}

// Resolve a symbolic resource reference to a typed reference, or
// return false when the value is not reference-shaped. Shapes:
//   @type/name  @android:type/name  @pkg:type/name
//   ?attr/name  ?android:attr/name  ?name
// A reference-shaped value that cannot be resolved throws: in
// binary AXML a reference must be TYPE_REFERENCE (0x01) /
// TYPE_ATTRIBUTE (0x02); emitting it TYPE_STRING makes the
// installer reject the package (meta-data android:resource) or
// silently ignore the attribute (icon/theme). This was the P4
// known deviation that failed P6 demo4 installation on device.
bool resolveSymbolicRef(const std::string& full, const std::string& value,
                        const EncodeOptions& options,
                        TypedValue& tv) {
    const std::map<std::string, uint32_t>& resourceIds =
        options.resourceIds;
    if (value.size() < 3 || (value[0] != '@' && value[0] != '?'))
        return false;
    std::string rest = value.substr(1);
    if (rest.rfind("0x", 0) == 0) return false;  // numeric, handled above
    if (value == "@null") {
        tv.type = 0x00;  // TYPE_NULL
        tv.data = 0;
        return true;
    }
    if (rest.rfind("+id/", 0) == 0) rest = rest.substr(1);  // @+id/x
    std::string pkg, type, name;
    size_t colon = rest.find(':');
    size_t slash = rest.find('/');
    if (slash != std::string::npos) {
        if (colon != std::string::npos && colon < slash) {
            pkg = rest.substr(0, colon);
            type = rest.substr(colon + 1, slash - colon - 1);
        } else {
            type = rest.substr(0, slash);
        }
        name = rest.substr(slash + 1);
    } else if (value[0] == '?') {
        type = "attr";
        name = rest;
    } else {
        return false;  // "@something" with no type is not a reference
    }
    if (type.empty() || name.empty()) return false;
    for (char c : type)
        if (!isRefNameChar(c)) return false;
    for (char c : name)
        if (!isRefNameChar(c)) return false;
    auto unresolved = [&]() {
        throw Error(
            "manifest: unresolved symbolic resource reference '" + value +
            "' for attribute " + full +
            " (no declared resource " + type + "/" + name +
            "; declare it via @安卓资源/@附加资源 so it is packaged "
            "with an id, or use a numeric @0x........ reference; "
            "refusing to emit it string-typed, which the installer "
            "rejects)");
    };
    if (value[0] == '?') {
        // Theme attribute reference: ?android:attr/name is a
        // framework attr, ?attr/name / ?name an app attr when
        // one is merged, else a framework attr.
        if (type != "attr") unresolved();
        uint32_t id = 0;
        if (pkg.empty()) {
            auto it = resourceIds.find("attr/" + name);
            if (it != resourceIds.end()) id = it->second;
        }
        if (!id && (pkg.empty() || pkg == "android")) {
            auto it = androidAttrIds().find(name);
            if (it != androidAttrIds().end()) id = it->second;
            else if (options.frameworkAttr)
                id = options.frameworkAttr(name);
        }
        if (!id) unresolved();
        tv.type = 0x02;  // TYPE_ATTRIBUTE
        tv.data = id;
        return true;
    }
    if (pkg == "android") {
        if (type == "style") {
            auto it = frameworkStyleIds().find(name);
            if (it != frameworkStyleIds().end()) {
                tv.type = 0x01;  // TYPE_REFERENCE
                tv.data = it->second;
                return true;
            }
        }
        if (options.frameworkResource) {
            uint32_t id = options.frameworkResource(type, name);
            if (id) {
                tv.type = 0x01;
                tv.data = id;
                return true;
            }
        }
        unresolved();
    }
    // A library's own res files may qualify references with
    // the library package (@androidx.appcompat:color/x);
    // after the merge those are app resources.
    (void)pkg;
    auto it = resourceIds.find(type + "/" + name);
    if (it != resourceIds.end()) {
        tv.type = 0x01;
        tv.data = it->second;
        return true;
    }
    // Packaging built-ins (packaging.cpp ARSC table: drawable is
    // type 1, string type 2, first entry each).
    if (type == "drawable" && name == "ic_launcher") {
        tv.type = 0x01;
        tv.data = 0x7f010000u;
        return true;
    }
    if (type == "string" && name == "app_name") {
        tv.type = 0x01;
        tv.data = 0x7f020000u;
        return true;
    }
    unresolved();
    return true;  // unreachable; unresolved() throws
}

// Res_value complex encoding (dimension/fraction):
// mantissa in the top 24 bits, radix in bits 4-5, unit in
// bits 0-3. Radices: 0 = 23p0 (integer), 1 = 16p7,
// 2 = 8p15, 3 = 0p23. Pick the coarsest radix that keeps
// the value exact, as aapt does (16dp -> 0x1001).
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
    double scaled = value * kScale[3];
    int32_t mantissa = static_cast<int32_t>(std::round(scaled));
    return (static_cast<uint32_t>(mantissa) << 8) | (3u << 4) | unit;
}

// Type one attribute value. `local` is the attribute name without a
// namespace prefix; `full` is as written, for diagnostics. The raw
// text is always kept in the string pool by the caller.
TypedValue typeValue(const std::string& full, const std::string& local,
                     const std::string& value, uint32_t rawIndex,
                     const EncodeOptions& options) {
    TypedValue tv;
    tv.data = rawIndex;
    // Numeric resource / attribute references (the form a binary
    // AAR manifest round-trips through): @0x7f010001, ?0x01010000.
    if (value.size() > 3 && (value[0] == '@' || value[0] == '?') &&
        value.compare(1, 2, "0x") == 0) {
        int64_t v = 0;
        if (parseInt64(value.substr(3), 16, v) && v >= 0 && v <= 0xFFFFFFFFLL) {
            tv.type = value[0] == '@' ? 0x01 : 0x02;
            tv.data = static_cast<uint32_t>(v);
            return tv;
        }
        throw Error("manifest: malformed resource reference '" + value +
                    "' for attribute " + full);
    }
    if (resolveSymbolicRef(full, value, options, tv)) return tv;
    if (boolAttrs().count(local) &&
        (value == "true" || value == "false")) {
        tv.type = 0x12;  // TYPE_INT_BOOLEAN
        tv.data = value == "true" ? 0xFFFFFFFFu : 0u;
        return tv;
    }
    if (intAttrs().count(local)) {
        int64_t v = 0;
        bool hex = value.compare(0, 2, "0x") == 0 ||
                   value.compare(0, 3, "-0x") == 0;
        if (parseInt64(hex ? value : value, hex ? 16 : 10, v)) {
            tv.type = hex ? 0x11 : 0x10;  // INT_HEX / INT_DEC
            tv.data = static_cast<uint32_t>(v);
            return tv;
        }
        auto eit = enumValues().find(local);
        if (eit != enumValues().end()) {
            // Single enum name or a '|'-joined flag set. The base
            // protectionLevel occupies the low bits, so OR-ing the
            // named parts is right for every tabled attribute.
            int64_t combined = 0;
            size_t begin = 0;
            bool ok = true;
            while (ok) {
                size_t bar = value.find('|', begin);
                std::string part = detail::trim(value.substr(
                    begin, bar == std::string::npos ? bar : bar - begin));
                auto pit = eit->second.find(part);
                if (pit == eit->second.end()) ok = false;
                else combined |= pit->second;
                if (bar == std::string::npos) break;
                begin = bar + 1;
            }
            if (ok) {
                tv.type = 0x10;
                tv.data = static_cast<uint32_t>(combined);
                return tv;
            }
        }
        throw Error("manifest: value '" + value + "' for integer attribute " +
                    full + " is not an integer or a known enum name");
    }
    if ((local == "maxAspectRatio" || local == "minAspectRatio")) {
        try {
            size_t used = 0;
            float f = std::stof(value, &used);
            if (used == value.size()) {
                tv.type = 0x04;  // TYPE_FLOAT
                std::memcpy(&tv.data, &f, 4);
                return tv;
            }
        } catch (...) {
        }
        throw Error("manifest: value '" + value + "' for float attribute " +
                    full + " is not a number");
    }
    if (value.size() > 1 && value[0] == '#') {
        // Colour literal #rgb / #argb / #rrggbb / #aarrggbb.
        std::string hex = value.substr(1);
        int64_t v = 0;
        if ((hex.size() == 3 || hex.size() == 4 || hex.size() == 6 ||
             hex.size() == 8) &&
            parseInt64(hex, 16, v)) {
            uint32_t argb = 0;
            if (hex.size() == 3)
                argb = 0xFF000000u | ((v & 0xF00) << 12) | ((v & 0xF00) << 8) |
                       ((v & 0x0F0) << 8) | ((v & 0x0F0) << 4) |
                       ((v & 0x00F) << 4) | (v & 0x00F);
            else if (hex.size() == 4)
                argb = ((v & 0xF000) << 16) | ((v & 0xF000) << 12) |
                       ((v & 0x0F00) << 12) | ((v & 0x0F00) << 8) |
                       ((v & 0x00F0) << 8) | ((v & 0x00F0) << 4) |
                       ((v & 0x000F) << 4) | (v & 0x000F);
            else if (hex.size() == 6)
                argb = 0xFF000000u | static_cast<uint32_t>(v);
            else
                argb = static_cast<uint32_t>(v);
            tv.type = 0x1C;  // TYPE_INT_COLOR_ARGB8
            tv.data = argb;
            return tv;
        }
        // Not a colour: fall through to string (e.g. a fragment id).
    }
    // Res-XML value shapes (AAR layout/drawable/anim/...):
    // type by shape the way aapt does from the attribute
    // format. String-typed framework attributes keep their
    // literal even when it looks like a bool/number
    // (android:text="true" is text, not a boolean).
    static const std::set<std::string> stringAttrs = {
        "text", "hint", "contentDescription", "title", "subtitle",
        "summary", "key", "name", "label", "tag", "fontFamily",
        "typeface", "entries", "prompt",
        "positiveButtonText", "negativeButtonText",
        "neutralButtonText", "dialogTitle", "dialogMessage",
        "id", "class", "package", "process",
        "permission", "authorities", "scheme", "host", "path",
        "mimeType", "action", "category", "data", "value",
        "propertyName", "fontVariationSettings", "stateListAnimator",
    };
    if (!stringAttrs.count(local)) {
        // App attr enum/flag values from merged <attr> defs.
        auto appEnum = options.appAttrEnums.find(local);
        if (appEnum != options.appAttrEnums.end()) {
            int64_t combined = 0;
            bool ok = true;
            size_t begin = 0;
            while (ok) {
                size_t bar = value.find('|', begin);
                std::string part = detail::trim(value.substr(
                    begin, bar == std::string::npos ? bar : bar - begin));
                auto pit = appEnum->second.find(part);
                if (pit == appEnum->second.end()) ok = false;
                else combined |= pit->second;
                if (bar == std::string::npos) break;
                begin = bar + 1;
            }
            if (ok) {
                tv.type = 0x10;
                tv.data = static_cast<uint32_t>(combined);
                return tv;
            }
        }
        // Common framework enum/flag attributes (values are
        // the public android.R / attrs.xml constants).
        static const std::map<std::string,
                              std::map<std::string, int64_t>>
            resEnums = {
                {"layout_width", {{"match_parent", -1},
                                  {"fill_parent", -1},
                                  {"wrap_content", -2}}},
                {"layout_height", {{"match_parent", -1},
                                   {"fill_parent", -1},
                                   {"wrap_content", -2}}},
                {"orientation", {{"horizontal", 0}, {"vertical", 1}}},
                {"visibility", {{"visible", 0},
                                {"invisible", 4},
                                {"gone", 8}}},
                {"gravity",
                 {{"top", 0x30}, {"bottom", 0x50}, {"left", 0x03},
                  {"right", 0x05}, {"center_vertical", 0x10},
                  {"fill_vertical", 0x70}, {"center_horizontal", 0x01},
                  {"fill_horizontal", 0x07}, {"center", 0x11},
                  {"fill", 0x77}, {"clip_vertical", 0x80},
                  {"clip_horizontal", 0x08}, {"start", 0x00800003},
                  {"end", 0x00800005}}},
                {"layout_gravity",
                 {{"top", 0x30}, {"bottom", 0x50}, {"left", 0x03},
                  {"right", 0x05}, {"center_vertical", 0x10},
                  {"fill_vertical", 0x70}, {"center_horizontal", 0x01},
                  {"fill_horizontal", 0x07}, {"center", 0x11},
                  {"fill", 0x77}, {"clip_vertical", 0x80},
                  {"clip_horizontal", 0x08}, {"start", 0x00800003},
                  {"end", 0x00800005}}},
                {"textStyle", {{"normal", 0}, {"bold", 1},
                               {"italic", 2}}},
                {"ellipsize", {{"none", 0}, {"start", 1},
                               {"middle", 2}, {"end", 3},
                               {"marquee", 4}}},
                {"scaleType", {{"matrix", 0}, {"fitXY", 1},
                               {"fitStart", 2}, {"fitCenter", 3},
                               {"fitEnd", 4}, {"center", 5},
                               {"centerCrop", 6},
                               {"centerInside", 7}}},
                {"importantForAccessibility",
                 {{"auto", 0}, {"yes", 1}, {"no", 2},
                  {"noHideDescendants", 4}}},
                {"layerType", {{"none", 0}, {"software", 1},
                               {"hardware", 2}}},
                {"textAlignment", {{"inherit", 0}, {"gravity", 1},
                                   {"textStart", 2}, {"textEnd", 3},
                                   {"center", 4}, {"viewStart", 5},
                                   {"viewEnd", 6}}},
                {"textDirection", {{"inherit", 0},
                                   {"firstStrong", 1},
                                   {"anyRtl", 2}, {"ltr", 3},
                                   {"rtl", 4}, {"locale", 5},
                                   {"firstStrongLtr", 6},
                                   {"firstStrongRtl", 7}}},
                {"layoutDirection", {{"ltr", 0}, {"rtl", 1},
                                     {"inherit", 2}, {"locale", 3}}},
                {"scrollbars", {{"none", 0}, {"horizontal", 0x100},
                                {"vertical", 0x200}}},
                {"fadingEdge", {{"none", 0}, {"horizontal", 0x1000},
                                {"vertical", 0x2000}}},
                {"descendantFocusability",
                 {{"beforeDescendants", 0}, {"afterDescendants", 1},
                  {"blocksDescendants", 2}}},
                {"overScrollMode", {{"always", 0},
                                    {"ifContentScrolls", 1},
                                    {"never", 2}}},
                {"inputType",
                 {{"none", 0}, {"text", 1}, {"textCapCharacters", 0x1001},
                  {"textCapWords", 0x2001},
                  {"textCapSentences", 0x4001},
                  {"textAutoCorrect", 0x8001},
                  {"textAutoComplete", 0x10001},
                  {"textMultiLine", 0x20001},
                  {"textImeMultiLine", 0x40001},
                  {"textNoSuggestions", 0x80001},
                  {"textUri", 0x10}, {"textEmailAddress", 0x20},
                  {"textEmailSubject", 0x30},
                  {"textShortMessage", 0x40},
                  {"textLongMessage", 0x50},
                  {"textPersonName", 0x60},
                  {"textPostalAddress", 0x70},
                  {"textPassword", 0x80},
                  {"textVisiblePassword", 0x90},
                  {"textWebEditText", 0xa0},
                  {"textFilter", 0xb0},
                  {"textPhonetic", 0xc0},
                  {"textWebEmailAddress", 0xd0},
                  {"textWebPassword", 0xe0},
                  {"number", 2}, {"numberSigned", 0x1002},
                  {"numberDecimal", 0x2002},
                  {"numberPassword", 0x12},
                  {"phone", 3}, {"datetime", 4}, {"date", 0x14},
                  {"time", 0x24}}},
                {"imeOptions",
                 {{"normal", 0}, {"actionUnspecified", 0},
                  {"actionNone", 1}, {"actionGo", 2},
                  {"actionSearch", 3}, {"actionSend", 4},
                  {"actionNext", 5}, {"actionDone", 6},
                  {"actionPrevious", 7},
                  {"flagNoExtractUi", 0x10000000},
                  {"flagNoFullscreen", 0x2000000},
                  {"flagNoAccessoryAction", 0x20000000},
                  {"flagNoEnterAction", 0x40000000}}},
                {"shape", {{"rectangle", 0}, {"oval", 1},
                           {"line", 2}, {"ring", 3}}},
                {"type", {{"linear", 0}, {"radial", 1},
                          {"sweep", 2}}},
                {"tileMode", {{"disabled", -1}, {"clamp", 0},
                              {"repeat", 1}, {"mirror", 2}}},
                {"interpolator", {}},
                {"repeatMode", {{"restart", 1}, {"reverse", 2}}},
                {"valueType", {{"floatType", 0}, {"intType", 1},
                               {"colorType", 3}, {"pathType", 4}}},
                {"fillType", {{"nonZero", 0}, {"evenOdd", 1}}},
                {"strokeLineCap", {{"butt", 0}, {"round", 1},
                                   {"square", 2}}},
                {"strokeLineJoin", {{"miter", 0}, {"round", 1},
                                    {"bevel", 2}}},
            };
        auto eit = resEnums.find(local);
        if (eit != resEnums.end() && !eit->second.empty()) {
            int64_t combined = 0;
            bool ok = true;
            size_t begin = 0;
            while (ok) {
                size_t bar = value.find('|', begin);
                std::string part = detail::trim(value.substr(
                    begin, bar == std::string::npos ? bar : bar - begin));
                auto pit = eit->second.find(part);
                if (pit == eit->second.end()) ok = false;
                else combined |= pit->second;
                if (bar == std::string::npos) break;
                begin = bar + 1;
            }
            if (ok) {
                tv.type = 0x10;
                tv.data = static_cast<uint32_t>(combined);
                return tv;
            }
        }
        if (value == "true" || value == "false") {
            tv.type = 0x12;  // TYPE_INT_BOOLEAN
            tv.data = value == "true" ? 0xFFFFFFFFu : 0u;
            return tv;
        }
        // Dimension: <float>(px|dp|dip|sp|pt|in|mm).
        // Complex encoding: mantissa<<8 | radix<<4 | unit,
        // radix 0 = integer, 1 = 16p7, 2 = 8p15, 3 = 0p23
        // (aapt2: 16dp -> 0x1001).
        static const std::map<std::string, uint32_t> units = {
            {"px", 0}, {"dp", 1}, {"dip", 1}, {"sp", 2},
            {"pt", 3}, {"in", 4}, {"mm", 5}};
        for (const auto& unit : units) {
            if (value.size() > unit.first.size() &&
                value.compare(value.size() - unit.first.size(),
                              unit.first.size(), unit.first) == 0) {
                std::string num =
                    value.substr(0, value.size() - unit.first.size());
                try {
                    size_t used = 0;
                    double d = std::stod(num, &used);
                    if (used == num.size()) {
                        tv.type = 0x05;  // TYPE_DIMENSION
                        tv.data = encodeComplex(d, unit.second);
                        return tv;
                    }
                } catch (...) {
                }
            }
        }
        // Fraction: <float>% or <float>%p.
        if (value.size() > 1 && value.back() == '%') {
            try {
                size_t used = 0;
                double d = std::stod(value.substr(0, value.size() - 1),
                                     &used);
                if (used == value.size() - 1) {
                    tv.type = 0x06;  // TYPE_FRACTION
                    tv.data = encodeComplex(d / 100.0, 0);
                    return tv;
                }
            } catch (...) {
            }
        }
        if (value.size() > 2 &&
            value.compare(value.size() - 2, 2, "%p") == 0) {
            try {
                size_t used = 0;
                double d = std::stod(value.substr(0, value.size() - 2),
                                     &used);
                if (used == value.size() - 2) {
                    tv.type = 0x06;
                    tv.data = encodeComplex(d / 100.0, 1);
                    return tv;
                }
            } catch (...) {
            }
        }
        // Plain integer / float shapes.
        {
            int64_t v = 0;
            bool hex = value.compare(0, 2, "0x") == 0 ||
                       value.compare(0, 3, "-0x") == 0;
            if (parseInt64(value, hex ? 16 : 10, v) &&
                (hex || value.find_first_not_of("-0123456789") ==
                            std::string::npos)) {
                tv.type = hex ? 0x11 : 0x10;
                tv.data = static_cast<uint32_t>(v);
                return tv;
            }
            try {
                size_t used = 0;
                float f = std::stof(value, &used);
                if (used == value.size() &&
                    value.find_first_of(".eE") != std::string::npos) {
                    tv.type = 0x04;  // TYPE_FLOAT
                    std::memcpy(&tv.data, &f, 4);
                    return tv;
                }
            } catch (...) {
            }
        }
    }
    // Everything else stays a string. Symbolic resource references
    // never reach here: resolveSymbolicRef above either types them
    // as references or throws.
    return tv;
}

// Split "prefix:local" / "{uri}local" / "local" attribute names.
// Returns {namespaceUri, local}; uri is "" for no namespace.
std::pair<std::string, std::string> splitAttrName(
    const std::string& name,
    const std::map<std::string, std::string>& prefixToUri) {
    if (!name.empty() && name[0] == '{') {
        size_t close = name.find('}');
        if (close == std::string::npos)
            throw Error("manifest: malformed attribute name '" + name + "'");
        return {name.substr(1, close - 1), name.substr(close + 1)};
    }
    size_t colon = name.find(':');
    if (colon == std::string::npos) return {"", name};
    std::string prefix = name.substr(0, colon);
    auto it = prefixToUri.find(prefix);
    if (it == prefixToUri.end())
        throw Error("manifest: attribute '" + name +
                    "' uses undeclared namespace prefix '" + prefix + "'");
    return {it->second, name.substr(colon + 1)};
}

void collectNamespaces(const Node& node,
                       std::map<std::string, std::string>& prefixToUri) {
    for (const auto& kv : node.attributes) {
        if (kv.first == "xmlns")
            prefixToUri[""] = kv.second;
        else if (detail::startsWith(kv.first, "xmlns:"))
            prefixToUri[kv.first.substr(6)] = kv.second;
    }
    for (const Node& child : node.children)
        collectNamespaces(child, prefixToUri);
}

struct StringPool {
    std::vector<std::string> strings;
    std::map<std::string, uint32_t> index;
    uint32_t intern(const std::string& s) {
        auto it = index.find(s);
        if (it != index.end()) return it->second;
        uint32_t i = static_cast<uint32_t>(strings.size());
        strings.push_back(s);
        index[s] = i;
        return i;
    }
};

struct Writer {
    std::vector<uint8_t> out;
    void u16(uint16_t v) {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
    }
    void u32(uint32_t v) {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
        out.push_back(static_cast<uint8_t>(v >> 16));
        out.push_back(static_cast<uint8_t>(v >> 24));
    }
    void patchU32(size_t at, uint32_t v) {
        out[at] = static_cast<uint8_t>(v);
        out[at + 1] = static_cast<uint8_t>(v >> 8);
        out[at + 2] = static_cast<uint8_t>(v >> 16);
        out[at + 3] = static_cast<uint8_t>(v >> 24);
    }
    void pad4() {
        while (out.size() % 4) out.push_back(0);
    }
};

size_t utf16Length(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        n += len == 4 ? 2 : 1;  // surrogate pair
        i += len;
    }
    return n;
}

void writePoolLength(Writer& w, size_t len) {
    if (len < 0x80) {
        w.out.push_back(static_cast<uint8_t>(len));
    } else {
        w.out.push_back(static_cast<uint8_t>(0x80 | (len >> 8)));
        w.out.push_back(static_cast<uint8_t>(len));
    }
}

struct Encoder {
    StringPool pool;
    EncodeOptions options;
    std::map<std::string, std::string> prefixToUri;
    // Id-bearing attribute names in pool order: the resource
    // map covers exactly pool indices [0, count). A local
    // name used with two different ids (android:foo and
    // app:foo) cannot share one pool slot; that is an error
    // here rather than a silently wrong id for one of them.
    std::vector<std::pair<std::string, uint32_t>> idAttrNames;
    std::set<std::string> namespacesUsed;       // uris needing decls

    uint32_t attrResId(const std::string& uri,
                       const std::string& local) const {
        if (uri == kAndroidNs) {
            auto it = androidAttrIds().find(local);
            if (it != androidAttrIds().end()) return it->second;
            if (options.frameworkAttr)
                return options.frameworkAttr(local);
            return 0;
        }
        if (uri == kResAutoNs ||
            detail::startsWith(
                uri, "http://schemas.android.com/apk/res/")) {
            auto it = options.resourceIds.find("attr/" + local);
            return it == options.resourceIds.end() ? 0 : it->second;
        }
        return 0;
    }

    // First pass: id-bearing attribute names are interned
    // first so the resource map covers pool [0, count).
    void collectAndroidAttrs(const Node& node) {
        for (const auto& kv : node.attributes) {
            if (kv.first == "xmlns" ||
                detail::startsWith(kv.first, "xmlns:"))
                continue;
            auto [uri, local] = splitAttrName(kv.first, prefixToUri);
            if (uri == kToolsNs) continue;  // compile-time only
            uint32_t resId = attrResId(uri, local);
            if (uri == kAndroidNs && !resId)
                throw Error(
                    "manifest: unknown android attribute 'android:" +
                    local +
                    "' (no resource id in the manifest table or "
                    "android.jar; refusing to emit it with id 0, "
                    "which Android would silently ignore)");
            if ((uri == kResAutoNs ||
                 detail::startsWith(
                     uri, "http://schemas.android.com/apk/res/")) &&
                uri != kAndroidNs && !resId)
                throw Error(
                    "res xml: unknown app attribute '" + kv.first +
                    "' (no merged attr/" + local +
                    " resource; refusing to emit it with id 0)");
            if (resId) {
                bool known = false;
                for (const auto& knownAttr : idAttrNames) {
                    if (knownAttr.first != local) continue;
                    known = true;
                    if (knownAttr.second != resId)
                        throw Error(
                            "res xml: attribute name '" + local +
                            "' is used with two resource ids (" +
                            std::to_string(knownAttr.second) +
                            " and " + std::to_string(resId) +
                            "); one string-pool slot cannot carry "
                            "both");
                }
                if (!known) {
                    idAttrNames.emplace_back(local, resId);
                    pool.intern(local);
                }
            }
            if (!uri.empty()) namespacesUsed.insert(uri);
        }
        for (const Node& child : node.children) collectAndroidAttrs(child);
    }

    void internNode(const Node& node) {
        pool.intern(node.name);
        for (const auto& kv : node.attributes) {
            if (kv.first == "xmlns" ||
                detail::startsWith(kv.first, "xmlns:"))
                continue;
            auto [uri, local] = splitAttrName(kv.first, prefixToUri);
            if (uri == kToolsNs) continue;
            if (!uri.empty()) pool.intern(uri);
            pool.intern(local);
            // Slim (2026-12-15): a non-string typed value
            // (boolean/int/enum/flags/reference/...) needs no
            // rawValue string: ResXMLTree_attribute.rawValue
            // may be NO_INDEX and the installer reads the
            // typed value. Interning "true"/"26"/
            // "orientation|screenSize|..." only to point
            // rawValue at them shipped dead pool strings in
            // every manifest. String-typed values keep both.
            TypedValue tv = typeValue(kv.first, local, kv.second,
                                      0, options);
            if (tv.type == 0x03) pool.intern(kv.second);
        }
        if (!node.text.empty()) pool.intern(node.text);
        for (const Node& child : node.children) internNode(child);
    }

    void writeElement(Writer& w, const Node& node) {
        struct Attr {
            uint32_t ns, name, raw;
            uint32_t resId;  // android.R.attr id, 0 when none
            TypedValue typed;
        };
        std::vector<Attr> attrs;
        for (const auto& kv : node.attributes) {
            if (kv.first == "xmlns" ||
                detail::startsWith(kv.first, "xmlns:"))
                continue;
            auto [uri, local] = splitAttrName(kv.first, prefixToUri);
            if (uri == kToolsNs) continue;
            Attr a;
            a.ns = uri.empty() ? 0xFFFFFFFFu : pool.index.at(uri);
            a.name = pool.index.at(local);
            // collectAndroidAttrs already refused id-bearing
            // names it could not resolve.
            a.resId = attrResId(uri, local);
            a.typed = typeValue(kv.first, local, kv.second, 0,
                                options);
            if (a.typed.type == 0x03) {
                a.raw = pool.index.at(kv.second);
                a.typed.data = a.raw;
            } else {
                a.raw = 0xFFFFFFFFu;  // NO_INDEX, see internNode
            }
            attrs.push_back(a);
        }
        // Attributes must be emitted in ascending resource-id
        // order: Android's TypedArray/ResXMLTree attribute lookup
        // binary-searches the id sequence, so an out-of-order
        // attribute is simply not found. P6 demo4 round 2: the
        // service element carried exported (0x01010010) after
        // configChanges (0x0101001f) and the installer reported
        // exported missing on a targetSdk 35 package. aapt2
        // output is always id-ascending; attributes with no id
        // (package=, other namespaces -- this emitter assigns
        // ids only to android:) sort first with id 0, matching
        // aapt2's package-first manifest element, and keep
        // their relative order (stable sort).
        std::stable_sort(attrs.begin(), attrs.end(),
                         [](const Attr& x, const Attr& y) {
                             return x.resId < y.resId;
                         });
        // AndroidManifest spec: <meta-data> requires android:value
        // or android:resource; the installer rejects the package
        // otherwise (INSTALL_PARSE_FAILED_MANIFEST_MALFORMED).
        // android:resource must additionally be reference-typed,
        // which resolveSymbolicRef/typeValue already enforce.
        if (node.name == "meta-data") {
            bool hasValue = false, hasResource = false;
            std::string metaName;
            for (const auto& kv : node.attributes) {
                if (kv.first == "android:value") hasValue = true;
                if (kv.first == "android:resource") hasResource = true;
                if (kv.first == "android:name") metaName = kv.second;
            }
            if (!hasValue && !hasResource)
                throw Error("manifest: <meta-data android:name=\"" +
                            metaName +
                            "\"> requires an android:value or "
                            "android:resource attribute");
        }
        // ResXMLTree_node + ResXMLTree_attrExt + attributes.
        w.u16(0x0102);  // RES_XML_START_ELEMENT_TYPE
        w.u16(16);  // headerSize: ResXMLTree_node; attrExt follows
        w.u32(36 + 20 * static_cast<uint32_t>(attrs.size()));
        w.u32(0);           // line number
        w.u32(0xFFFFFFFFu); // comment: none
        w.u32(0xFFFFFFFFu); // element namespace: none
        w.u32(pool.index.at(node.name));
        w.u16(20);  // attributeStart (from attrExt start)
        w.u16(20);  // attributeSize
        w.u16(static_cast<uint16_t>(attrs.size()));
        w.u16(0);  // idIndex
        w.u16(0);  // classIndex
        w.u16(0);  // styleIndex
        for (const Attr& a : attrs) {
            w.u32(a.ns);
            w.u32(a.name);
            w.u32(a.raw);
            w.u16(8);  // typed value size
            w.out.push_back(0);
            w.out.push_back(a.typed.type);
            w.u32(a.typed.data);
        }
        if (!node.text.empty()) {
            // ResXMLTree_node + ResXMLTree_cdataExt.
            w.u16(0x0104);  // RES_XML_CDATA_TYPE
            w.u16(16);
            w.u32(28);
            w.u32(0);
            w.u32(0xFFFFFFFFu);
            w.u32(pool.index.at(node.text));
            w.u16(8);
            w.out.push_back(0);
            w.out.push_back(0x03);
            w.u32(pool.index.at(node.text));
        }
        for (const Node& child : node.children) writeElement(w, child);
        // ResXMLTree_node + ResXMLTree_endElementExt.
        w.u16(0x0103);  // RES_XML_END_ELEMENT_TYPE
        w.u16(16);  // headerSize: ResXMLTree_node; ext follows
        w.u32(24);
        w.u32(0);
        w.u32(0xFFFFFFFFu);
        w.u32(0xFFFFFFFFu);
        w.u32(pool.index.at(node.name));
    }
};

std::string prefixForUri(const std::string& uri) {
    if (uri == kAndroidNs) return "android";
    if (uri == kToolsNs) return "tools";
    if (uri == kResAutoNs) return "app";
    return "";
}

}  // namespace

uint32_t frameworkStyleId(const std::string& name) {
    auto it = frameworkStyleIds().find(name);
    return it == frameworkStyleIds().end() ? 0 : it->second;
}

std::vector<uint8_t> encode(
    const Node& root,
    const std::map<std::string, uint32_t>& resourceIds) {
    EncodeOptions options;
    options.resourceIds = resourceIds;
    return encode(root, options);
}

std::vector<uint8_t> encode(const Node& root,
                            const EncodeOptions& options) {
    Encoder enc;
    enc.options = options;
    enc.prefixToUri = {{"android", kAndroidNs},
                       {"tools", kToolsNs},
                       {"app", kResAutoNs}};
    collectNamespaces(root, enc.prefixToUri);
    enc.collectAndroidAttrs(root);
    // Namespace declarations are emitted for every used namespace.
    for (const std::string& uri : enc.namespacesUsed) {
        std::string prefix = prefixForUri(uri);
        if (prefix.empty()) {
            for (const auto& kv : enc.prefixToUri)
                if (kv.second == uri && !kv.first.empty()) prefix = kv.first;
        }
        if (prefix.empty())
            throw Error("manifest: namespace '" + uri +
                        "' has no declared prefix");
        enc.pool.intern(prefix);
        enc.pool.intern(uri);
    }
    enc.internNode(root);

    Writer body;
    // String pool (UTF-8).
    {
        Writer poolData;
        std::vector<uint32_t> offsets;
        for (const std::string& s : enc.pool.strings) {
            offsets.push_back(static_cast<uint32_t>(poolData.out.size()));
            writePoolLength(poolData, utf16Length(s));
            writePoolLength(poolData, s.size());
            poolData.out.insert(poolData.out.end(), s.begin(), s.end());
            poolData.out.push_back(0);
        }
        while (poolData.out.size() % 4) poolData.out.push_back(0);
        uint32_t count = static_cast<uint32_t>(enc.pool.strings.size());
        uint32_t stringsStart = 28 + 4 * count;
        body.u16(0x0001);  // RES_STRING_POOL_TYPE
        body.u16(28);
        body.u32(stringsStart +
                 static_cast<uint32_t>(poolData.out.size()));
        body.u32(count);
        body.u32(0);       // style count
        body.u32(0x100);   // UTF-8 flag
        body.u32(stringsStart);
        body.u32(0);       // styles start
        for (uint32_t off : offsets) body.u32(off);
        body.out.insert(body.out.end(), poolData.out.begin(),
                        poolData.out.end());
    }
    // Resource map: entry i is the resource id of pool string i.
    if (!enc.idAttrNames.empty()) {
        body.u16(0x0180);  // RES_XML_RESOURCE_MAP_TYPE
        body.u16(8);
        body.u32(8 + 4 * static_cast<uint32_t>(enc.idAttrNames.size()));
        for (const auto& idAttr : enc.idAttrNames)
            body.u32(idAttr.second);
    }
    std::vector<std::pair<std::string, std::string>> nsDecls;
    for (const std::string& uri : enc.namespacesUsed) {
        std::string prefix = prefixForUri(uri);
        if (prefix.empty())
            for (const auto& kv : enc.prefixToUri)
                if (kv.second == uri && !kv.first.empty()) prefix = kv.first;
        nsDecls.emplace_back(prefix, uri);
    }
    auto writeNamespace = [&](uint16_t type,
                              const std::pair<std::string, std::string>& d) {
        body.u16(type);
        body.u16(16);
        body.u32(24);
        body.u32(0);
        body.u32(0xFFFFFFFFu);
        body.u32(enc.pool.index.at(d.first));
        body.u32(enc.pool.index.at(d.second));
    };
    for (const auto& d : nsDecls) writeNamespace(0x0100, d);
    enc.writeElement(body, root);
    for (auto it = nsDecls.rbegin(); it != nsDecls.rend(); ++it)
        writeNamespace(0x0101, *it);

    Writer out;
    out.u16(0x0003);  // RES_XML_TYPE
    out.u16(8);
    out.u32(8 + static_cast<uint32_t>(body.out.size()));
    out.out.insert(out.out.end(), body.out.begin(), body.out.end());
    return out.out;
}

bool looksLikeAxml(const std::vector<uint8_t>& bytes) {
    return bytes.size() >= 8 && bytes[0] == 0x03 && bytes[1] == 0x00 &&
           bytes[2] == 0x08 && bytes[3] == 0x00;
}

namespace {

struct Reader {
    const std::vector<uint8_t>& b;
    std::string what;
    [[noreturn]] void fail(const std::string& msg) const {
        throw Error(what + ": " + msg);
    }
    void need(size_t at, size_t n) const {
        if (at > b.size() || n > b.size() - at)
            fail("truncated binary XML");
    }
    uint16_t u16(size_t at) const {
        need(at, 2);
        return static_cast<uint16_t>(b[at] | (b[at + 1] << 8));
    }
    uint32_t u32(size_t at) const {
        need(at, 4);
        return static_cast<uint32_t>(b[at]) |
               (static_cast<uint32_t>(b[at + 1]) << 8) |
               (static_cast<uint32_t>(b[at + 2]) << 16) |
               (static_cast<uint32_t>(b[at + 3]) << 24);
    }
};

struct Pool {
    std::vector<std::string> strings;
    std::string get(const Reader& r, uint32_t i) const {
        if (i == 0xFFFFFFFFu) return "";
        if (i >= strings.size())
            r.fail("string pool index out of range");
        return strings[i];
    }
};

Pool readStringPool(const Reader& r, size_t chunk, uint32_t chunkSize) {
    uint32_t count = r.u32(chunk + 8);
    uint32_t flags = r.u32(chunk + 16);
    uint32_t stringsStart = r.u32(chunk + 20);
    bool utf8 = (flags & 0x100) != 0;
    Pool pool;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t off = r.u32(chunk + 28 + 4 * i);
        size_t at = chunk + stringsStart + off;
        if (at >= chunk + chunkSize) r.fail("string offset out of range");
        std::string s;
        if (utf8) {
            auto readLen = [&]() -> size_t {
                r.need(at, 1);
                uint8_t first = r.b[at++];
                if (first & 0x80) {
                    r.need(at, 1);
                    return ((first & 0x7F) << 8) | r.b[at++];
                }
                return first;
            };
            readLen();  // UTF-16 length, not needed
            size_t len = readLen();
            r.need(at, len);
            s.assign(reinterpret_cast<const char*>(r.b.data() + at), len);
        } else {
            auto readLen16 = [&]() -> size_t {
                uint16_t first = r.u16(at);
                at += 2;
                if (first & 0x8000) {
                    uint16_t second = r.u16(at);
                    at += 2;
                    return ((first & 0x7FFF) << 16) | second;
                }
                return first;
            };
            size_t len = readLen16();
            for (size_t k = 0; k < len; ++k) {
                uint16_t unit = r.u16(at);
                at += 2;
                uint32_t cp = unit;
                if (unit >= 0xD800 && unit <= 0xDBFF && k + 1 < len) {
                    uint16_t low = r.u16(at);
                    if (low >= 0xDC00 && low <= 0xDFFF) {
                        at += 2;
                        ++k;
                        cp = 0x10000 + ((unit - 0xD800) << 10) +
                             (low - 0xDC00);
                    }
                }
                if (cp < 0x80) s += static_cast<char>(cp);
                else if (cp < 0x800) {
                    s += static_cast<char>(0xC0 | (cp >> 6));
                    s += static_cast<char>(0x80 | (cp & 0x3F));
                } else if (cp < 0x10000) {
                    s += static_cast<char>(0xE0 | (cp >> 12));
                    s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    s += static_cast<char>(0x80 | (cp & 0x3F));
                } else {
                    s += static_cast<char>(0xF0 | (cp >> 18));
                    s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                    s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    s += static_cast<char>(0x80 | (cp & 0x3F));
                }
            }
        }
        pool.strings.push_back(s);
    }
    return pool;
}

std::string renderTyped(const Reader& r, const Pool& pool, uint8_t type,
                        uint32_t data) {
    char buf[64];
    switch (type) {
    case 0x00: return "";  // TYPE_NULL
    case 0x01:             // TYPE_REFERENCE
        std::snprintf(buf, sizeof buf, "@0x%08x", data);
        return buf;
    case 0x02:  // TYPE_ATTRIBUTE
        std::snprintf(buf, sizeof buf, "?0x%08x", data);
        return buf;
    case 0x03:  // TYPE_STRING
        return pool.get(r, data);
    case 0x04: {  // TYPE_FLOAT
        float f;
        std::memcpy(&f, &data, 4);
        std::snprintf(buf, sizeof buf, "%g", static_cast<double>(f));
        return buf;
    }
    case 0x10:  // TYPE_INT_DEC
        return std::to_string(static_cast<int32_t>(data));
    case 0x11:  // TYPE_INT_HEX
        std::snprintf(buf, sizeof buf, "0x%08x", data);
        return buf;
    case 0x12:  // TYPE_INT_BOOLEAN
        return data ? "true" : "false";
    case 0x1C: case 0x1D: case 0x1E: case 0x1F:  // colours
        std::snprintf(buf, sizeof buf, "#%08x", data);
        return buf;
    default:
        // Dimension/fraction and anything else: keep the raw bits
        // visible rather than inventing a rendering. Callers prefer
        // the raw text when the file carries one.
        std::snprintf(buf, sizeof buf, "0x%08x", data);
        return buf;
    }
}

}  // namespace

Node decode(const std::vector<uint8_t>& bytes, const std::string& what) {
    Reader r{bytes, what};
    if (!looksLikeAxml(bytes)) r.fail("not binary Android XML (AXML)");
    uint32_t total = r.u32(4);
    if (total > bytes.size()) r.fail("binary XML size exceeds the file");
    Pool pool;
    bool havePool = false;
    std::vector<Node> stack;
    Node root;
    bool haveRoot = false;
    size_t at = 8;
    while (at + 8 <= total) {
        uint16_t type = r.u16(at);
        uint16_t headerSize = r.u16(at + 2);
        uint32_t size = r.u32(at + 4);
        if (size < 8 || at + size > total)
            r.fail("bad chunk size in binary XML");
        switch (type) {
        case 0x0001:  // string pool
            pool = readStringPool(r, at, size);
            havePool = true;
            break;
        case 0x0180:  // resource map: ids are not needed to rebuild
            break;    // names, which the pool already carries
        case 0x0100:  // start namespace
        case 0x0101:  // end namespace
            break;
        case 0x0102: {  // start element
            if (!havePool) r.fail("element before the string pool");
            if (headerSize < 16 || size < uint32_t(headerSize) + 20)
                r.fail("short start-element chunk");
            size_t ext = at + headerSize;  // ResXMLTree_attrExt
            Node node;
            node.name = pool.get(r, r.u32(ext + 4));
            uint16_t attrStart = r.u16(ext + 8);
            uint16_t attrSize = r.u16(ext + 10);
            uint16_t attrCount = r.u16(ext + 12);
            size_t attrsAt = ext + attrStart;
            for (uint16_t i = 0; i < attrCount; ++i) {
                size_t a = attrsAt + static_cast<size_t>(i) * attrSize;
                if (a + 20 > at + size) r.fail("attribute out of range");
                std::string uri = pool.get(r, r.u32(a));
                std::string local = pool.get(r, r.u32(a + 4));
                uint32_t raw = r.u32(a + 8);
                uint8_t vtype = r.b[a + 15];
                uint32_t vdata = r.u32(a + 16);
                std::string name = local;
                if (!uri.empty()) {
                    std::string prefix = prefixForUri(uri);
                    name = prefix.empty() ? "{" + uri + "}" + local
                                          : prefix + ":" + local;
                }
                std::string value =
                    raw != 0xFFFFFFFFu
                        ? pool.get(r, raw)
                        : renderTyped(r, pool, vtype, vdata);
                node.attributes.emplace_back(name, value);
            }
            stack.push_back(std::move(node));
            break;
        }
        case 0x0103: {  // end element
            if (stack.empty()) r.fail("end element with no open element");
            Node done = std::move(stack.back());
            stack.pop_back();
            if (headerSize < 16 || size < uint32_t(headerSize) + 8)
                r.fail("short end-element chunk");
            std::string closeName =
                pool.get(r, r.u32(at + headerSize + 4));
            if (closeName != done.name)
                r.fail("end element </" + closeName + "> does not match <" +
                       done.name + ">");
            if (stack.empty()) {
                if (haveRoot) r.fail("more than one root element");
                root = std::move(done);
                haveRoot = true;
            } else {
                stack.back().children.push_back(std::move(done));
            }
            break;
        }
        case 0x0104: {  // CDATA
            if (!stack.empty() && size >= 28) {
                std::string text = pool.get(r, r.u32(at + 16));
                bool onlyWs = true;
                for (char c : text)
                    if (!std::isspace(static_cast<unsigned char>(c)))
                        onlyWs = false;
                if (!onlyWs) stack.back().text += text;
            }
            break;
        }
        default:
            // Unknown chunks are skipped by size, as Android does.
            break;
        }
        at += size;
    }
    if (!stack.empty()) r.fail("unterminated element in binary XML");
    if (!haveRoot) r.fail("no root element in binary XML");
    return root;
}

}  // namespace aster::manifest::axml
