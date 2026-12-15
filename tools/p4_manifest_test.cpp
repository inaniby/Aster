// P4 manifest module test: records (three @附加清单 forms),
// dual-carrier AXML generation with AXML read-back, AAR text/binary
// parsing and merge, and the negative cases (illegal mount, missing
// android:exported, duplicate activity, unknown android attribute).
#include <cstdio>
#include <string>
#include <vector>

#include "manifest/axml.h"
#include "manifest/manifest.h"

using namespace aster;
using namespace aster::manifest;

static int failures = 0;
static int checks = 0;

#define CHECK(cond, msg)                                              \
    do {                                                              \
        ++checks;                                                     \
        if (!(cond)) {                                                \
            ++failures;                                               \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, msg);  \
        }                                                             \
    } while (0)

static const Node* findChild(const Node& node, const std::string& name) {
    for (const Node& c : node.children)
        if (c.name == name) return &c;
    return nullptr;
}

static std::vector<const Node*> findChildren(const Node& node,
                                             const std::string& name) {
    std::vector<const Node*> out;
    for (const Node& c : node.children)
        if (c.name == name) out.push_back(&c);
    return out;
}

static const Node* findComponent(const Node& app, const std::string& tag,
                                 const std::string& name) {
    for (const Node& c : app.children)
        if (c.name == tag && c.attribute("android:name") == name) return &c;
    return nullptr;
}

template <typename F>
static bool throwsWith(F&& f, const std::string& needle) {
    try {
        f();
    } catch (const Error& e) {
        return std::string(e.what()).find(needle) != std::string::npos;
    }
    return false;
}

static Decl baseDecl(CarrierKind carrier) {
    Decl d;
    d.packageName = "com.example.app";
    d.label = "示例 & 应用";
    d.versionCode = 7;
    d.versionName = "1.2";
    d.minSdk = 26;
    d.targetSdk = 35;
    d.carrierKind = carrier;
    d.hasCode = true;
    d.soName = "tiedirect";
    return d;
}

int main() {
    // --- validators -------------------------------------------------
    CHECK(isValidPackageName("com.example.app"), "package ok");
    CHECK(!isValidPackageName("app"), "package needs a dot");
    CHECK(!isValidPackageName("com.1app"), "package segment digit start");
    CHECK(!isValidPackageName("com..app"), "package empty segment");
    CHECK(isValidPermissionName("android.permission.CAMERA"), "perm ok");
    CHECK(!isValidPermissionName("CAMERA"), "perm needs dots");
    CHECK(!isValidPermissionName("安卓权限.文件权限_读取"), "perm constant");

    // --- records: three @附加清单 forms + permission + themes -------
    {
        Decl d = baseDecl(CarrierKind::Activity);
        consumeRecords(d,
                       {{"manifest:附加权限", "类甲", "",
                         "android.permission.CAMERA", 1, 1},
                        {"manifest:附加权限", "类甲", "",
                         "android.permission.CAMERA", 2, 1},
                        {"manifest:附加清单", "类甲", "",
                         "<meta-data android:name=\"a\" "
                         "android:value=\"1\"/> [节点=application]",
                         3, 1},
                        {"manifest:附加清单", "类乙", "",
                         "<meta-data android:name=\"b\" "
                         "android:value=\"2\"/> [节点=activity]",
                         4, 1},
                        {"manifest:附加清单", "类丙", "",
                         "<uses-feature "
                         "android:name=\"android.hardware.camera\"/>"
                         ".节点(manifest)",
                         5, 1},
                        {"manifest:附加清单", "类丁", "",
                         "<package android:name=\"com.other\"/>"
                         ".节点(\"queries\")",
                         6, 1},
                        {"manifest:全局主题", "类甲", "",
                         "@android:style/Theme.Material", 7, 1},
                        {"manifest:窗口主题", "类甲", "",
                         "@style/WindowTheme", 8, 1}});
        CHECK(d.permissions.size() == 1, "permission deduped");
        CHECK(d.fragments.size() == 4, "four fragments");
        CHECK(d.fragments[0].mount == "application", "default mount");
        CHECK(d.fragments[1].mount == "activity", "named mount");
        CHECK(d.fragments[2].mount == "manifest", "chained mount");
        CHECK(d.fragments[3].mount == "queries", "chained quoted mount");
        CHECK(d.theme == "@android:style/Theme.Material", "global theme");
        CHECK(d.windowTheme == "@style/WindowTheme", "window theme");

        // Both carriers generate; read back with the AXML parser.
        for (CarrierKind carrier :
             {CarrierKind::Activity, CarrierKind::NativeActivity}) {
            Decl dd = d;
            dd.carrierKind = carrier;
            dd.permissions.push_back("android.permission.INTERNET");
            dd.icon = "@mipmap/ic_launcher";
            // Declared resources resolve symbolic references to
            // TYPE_REFERENCE ids; undeclared ones are build errors
            // (P6 demo4 install failure).
            dd.resourceIds["mipmap/ic_launcher"] = 0x7f030000;
            dd.resourceIds["style/WindowTheme"] = 0x7f040000;
            std::vector<uint8_t> bytes = generateAxml(dd);
            CHECK(axml::looksLikeAxml(bytes), "axml magic");
            Node root = axml::decode(bytes, "generated");
            CHECK(root.name == "manifest", "root manifest");
            CHECK(root.attribute("package") == "com.example.app",
                  "package read back");
            CHECK(root.attribute("android:versionCode") == "7",
                  "versionCode read back");
            CHECK(root.attribute("android:versionName") == "1.2",
                  "versionName read back");
            const Node* sdk = findChild(root, "uses-sdk");
            CHECK(sdk && sdk->attribute("android:minSdkVersion") == "26",
                  "minSdk read back");
            CHECK(sdk && sdk->attribute("android:targetSdkVersion") == "35",
                  "targetSdk read back");
            auto perms = findChildren(root, "uses-permission");
            CHECK(perms.size() == 2 &&
                      perms[0]->attribute("android:name") ==
                          "android.permission.CAMERA" &&
                      perms[1]->attribute("android:name") ==
                          "android.permission.INTERNET",
                  "permissions sorted + deduped");
            CHECK(findChild(root, "uses-feature") != nullptr,
                  "manifest-mount uses-feature at root");
            const Node* queries = findChild(root, "queries");
            CHECK(queries && findChild(*queries, "package") &&
                      findChild(*queries, "package")
                              ->attribute("android:name") == "com.other",
                  "queries-mount fragment inside <queries>");
            const Node* app = findChild(root, "application");
            CHECK(app != nullptr, "application present");
            CHECK(app->attribute("android:label") == "示例 & 应用",
                  "label utf8 + entity round trip");
            CHECK(app->attribute("android:icon") == "@0x7f030000",
                  "icon reference id read back");
            CHECK(app->attribute("android:theme") == "@0x01030224",
                  "theme reference id read back");
            CHECK(app->attribute("android:hasCode").empty(),
                  "hasCode default true omitted");
            const Node* meta = nullptr;
            for (const Node* m : findChildren(*app, "meta-data"))
                if (m->attribute("android:name") == "a") meta = m;
            CHECK(meta && meta->attribute("android:value") == "1",
                  "application-mount meta-data under <application>");
            const Node* main = findComponent(
                *app, "activity", "com.example.app.TieDirectActivity");
            CHECK(main != nullptr, "main activity TieDirectActivity");
            CHECK(main->attribute("android:exported") == "true",
                  "main exported");
            CHECK(main->attribute("android:configChanges") ==
                      "0x00001f90",
                  "main configChanges flag bits");
            CHECK(main->attribute("android:theme") == "@0x7f040000",
                  "window theme reference id on main activity");
            const Node* filter = findChild(*main, "intent-filter");
            CHECK(filter && findChild(*filter, "action") &&
                      findChild(*filter, "action")
                              ->attribute("android:name") ==
                          "android.intent.action.MAIN",
                  "MAIN action");
            CHECK(filter && findChild(*filter, "category") &&
                      findChild(*filter, "category")
                              ->attribute("android:name") ==
                          "android.intent.category.LAUNCHER",
                  "LAUNCHER category");
            const Node* actMeta = nullptr;
            const Node* libMeta = nullptr;
            for (const Node* m : findChildren(*main, "meta-data")) {
                if (m->attribute("android:name") == "b") actMeta = m;
                if (m->attribute("android:name") == "android.app.lib_name")
                    libMeta = m;
            }
            CHECK(actMeta && actMeta->attribute("android:value") == "2",
                  "activity-mount meta-data under main activity");
            if (carrier == CarrierKind::NativeActivity) {
                CHECK(libMeta &&
                          libMeta->attribute("android:value") == "tiedirect",
                      "安卓原生窗口 carries lib_name");
            } else {
                CHECK(libMeta == nullptr, "安卓窗口 has no lib_name");
            }
        }
    }

    // --- no-code native carrier --------------------------------------
    {
        Decl d = baseDecl(CarrierKind::NativeActivity);
        d.hasCode = false;
        Node root = axml::decode(generateAxml(d), "native no-code");
        const Node* app = findChild(root, "application");
        CHECK(app->attribute("android:hasCode") == "false", "hasCode false");
        const Node* main =
            findComponent(*app, "activity", "android.app.NativeActivity");
        CHECK(main != nullptr, "NativeActivity main when no code");
        bool lib = false;
        for (const Node* m : findChildren(*main, "meta-data"))
            if (m->attribute("android:name") == "android.app.lib_name" &&
                m->attribute("android:value") == "tiedirect")
                lib = true;
        CHECK(lib, "lib_name on NativeActivity");
        Decl bad = baseDecl(CarrierKind::Activity);
        bad.hasCode = false;
        CHECK(throwsWith([&] { generateAxml(bad); }, "安卓窗口"),
              "activity carrier without code is an error");
    }

    // --- record errors are named, never dropped -----------------------
    {
        Decl d = baseDecl(CarrierKind::Activity);
        CHECK(throwsWith(
                  [&] {
                      consumeRecords(d, {{"manifest:主题配置", "类甲", "",
                                          "x", 1, 1}});
                  },
                  "主题配置"),
              "主题配置 named error");
        CHECK(throwsWith(
                  [&] {
                      consumeRecords(d, {{"manifest:国际化", "类甲", "",
                                          "x", 1, 1}});
                  },
                  "国际化"),
              "国际化 named error");
        CHECK(throwsWith(
                  [&] {
                      consumeRecords(d, {{"manifest:附加权限", "类甲", "",
                                          "安卓权限.文件权限_读取", 1, 1}});
                  },
                  "附加权限"),
              "constant permission named error");
        CHECK(throwsWith(
                  [&] {
                      consumeRecords(d, {{"manifest:附加清单", "类甲", "",
                                          "常用清单属性.申请更大内存 "
                                          "[节点=application]",
                                          1, 1}});
                  },
                  "附加清单"),
              "constant fragment named error");
        CHECK(throwsWith(
                  [&] {
                      consumeRecords(d, {{"manifest:不存在的", "类甲", "",
                                          "x", 1, 1}});
                  },
                  "不存在的"),
              "unknown record named error");
        CHECK(throwsWith(
                  [&] {
                      consumeRecords(
                          d, {{"manifest:附加清单", "类甲", "",
                               "<meta-data android:name=\"a\"/>.节点(foo)",
                               1, 1}});
                  },
                  "illegal"),
              "illegal mount in record");
    }

    // --- 结绳语法 documented 节点 mounts (P6 third segment) ----------
    {
        Decl d = baseDecl(CarrierKind::Activity);
        consumeRecords(
            d, {{"manifest:附加清单", "浏览框", "",
                 "android:configChanges=\"orientation|screenSize|"
                 "keyboardHidden|uiMode\" [节点=component.property]",
                 7, 1},
                {"manifest:附加清单", "类甲", "",
                 "android:usesCleartextTraffic=\"true\" "
                 "[节点=application.property]",
                 8, 1},
                {"manifest:附加清单", "类乙", "",
                 "<intent-filter><action "
                 "android:name=\"x.Y\"/></intent-filter> "
                 "[节点=component.child]",
                 9, 1},
                {"manifest:附加清单", "类丙", "",
                 "<meta-data android:name=\"a.b\" "
                 "android:value=\"1\"/> [节点=default]",
                 10, 1}});
        std::vector<uint8_t> bytes = generateAxml(d);
        Node root = axml::decode(bytes, "documented mounts");
        const Node* app = findChild(root, "application");
        CHECK(app != nullptr, "application present (mounts)");
        CHECK(app->attribute("android:usesCleartextTraffic") == "true",
              "application.property attribute applied");
        const Node* act = findChild(*app, "activity");
        CHECK(act != nullptr, "activity present (mounts)");
        // 1696 = orientation|screenSize|keyboardHidden|uiMode bits.
        CHECK(act->attribute("android:configChanges") == "1696",
              "component.property attribute applied to activity");
        bool sawChild = false;
        for (const Node& child : act->children)
            if (child.name == "intent-filter")
                for (const Node& a : child.children)
                    if (a.attribute("android:name") == "x.Y")
                        sawChild = true;
        CHECK(sawChild, "component.child intent-filter under activity");
        CHECK(findChild(*app, "meta-data") != nullptr,
              "default mount meta-data under application");
        CHECK(throwsWith(
                  [&] {
                      Decl dd = baseDecl(CarrierKind::Activity);
                      consumeRecords(
                          dd,
                          {{"manifest:附加清单", "类甲", "",
                            "android:configChanges=\"orientation\" "
                            "[节点=component.property]",
                            1, 1},
                           {"manifest:附加清单", "类乙", "",
                            "android:configChanges=\"screenSize\" "
                            "[节点=component.property]",
                            2, 1}});
                      (void)generateAxml(dd);
                  },
                  "conflicting"),
              "conflicting component.property named error");
        // P6 batch 3: attribute fragment with the default
        // application mount (`@附加清单(常用清单属性.申请更大内存)`
        // in 组件/安卓_画板.t:75) lands on <application>.
        Decl d2 = baseDecl(CarrierKind::Activity);
        consumeRecords(
            d2, {{"manifest:附加清单", "表层画板", "",
                  "android:largeHeap=\"true\" [节点=application]",
                  75, 1}});
        std::vector<uint8_t> bytes2 = generateAxml(d2);
        Node root2 = axml::decode(bytes2, "default attribute mount");
        const Node* app2 = findChild(root2, "application");
        CHECK(app2 != nullptr &&
                  app2->attribute("android:largeHeap") == "true",
              "default-mount attribute fragment on application");
        // P6 batch 3: accessibility service fragment without
        // android:exported (工具类/安卓_无障碍.t) gets
        // exported=true (system-bound, BIND_ACCESSIBILITY_SERVICE).
        Decl d3 = baseDecl(CarrierKind::Activity);
        consumeRecords(
            d3, {{"manifest:附加清单", "简易无障碍", "",
                  "<service android:name=\".SimpleAccessibilityService\" "
                  "android:permission=\"android.permission."
                  "BIND_ACCESSIBILITY_SERVICE\">"
                  "<intent-filter><action android:name=\"android."
                  "accessibilityservice.AccessibilityService\"/>"
                  "</intent-filter></service> [节点=application]",
                  5, 1}});
        std::vector<uint8_t> bytes3 = generateAxml(d3);
        Node root3 = axml::decode(bytes3, "accessibility service");
        const Node* app3 = findChild(root3, "application");
        const Node* svc = app3 ? findChild(*app3, "service") : nullptr;
        CHECK(svc != nullptr &&
                  svc->attribute("android:exported") == "true",
              "accessibility service exported=true filled in");
    }

    // --- XML fragment parsing: entities, comments, nesting -----------
    {
        Node n = parseFragment(
            "<!-- c --><service android:name=\".Svc\" "
            "android:label=\"a &amp; b &#x4E2D;\">"
            "<intent-filter><action android:name=\"x.Y\"/>"
            "</intent-filter></service>",
            "application");
        CHECK(n.name == "service", "fragment root");
        CHECK(n.attribute("android:label") == "a & b 中",
              "entities decoded");
        CHECK(findChild(n, "intent-filter") != nullptr, "nested child");
        CHECK(throwsWith(
                  [] { parseFragment("<a></b>", "application"); },
                  "does not match"),
              "mismatched tag error");
        CHECK(throwsWith([] { parseFragment("<a/><b/>", "application"); },
                         "trailing"),
              "two roots error");
    }

    // --- AAR text manifest + merge ------------------------------------
    {
        const char* aarText =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<manifest xmlns:android="
            "\"http://schemas.android.com/apk/res/android\" "
            "package=\"com.lib.one\">\n"
            "  <uses-sdk android:minSdkVersion=\"24\"/>\n"
            "  <uses-permission "
            "android:name=\"android.permission.CAMERA\"/>\n"
            "  <uses-permission "
            "android:name=\"android.permission.RECORD_AUDIO\"/>\n"
            "  <uses-feature android:name=\"android.hardware.camera\" "
            "android:required=\"false\"/>\n"
            "  <queries><package android:name=\"com.other\"/></queries>\n"
            "  <application android:label=\"Lib One\" "
            "android:icon=\"@mipmap/lib_icon\" "
            "android:theme=\"@style/LibTheme\">\n"
            "    <activity android:name=\".LibActivity\" "
            "android:exported=\"true\"/>\n"
            "    <activity android:name=\"com.example.app.Shared\" "
            "android:exported=\"false\"/>\n"
            "    <meta-data android:name=\"lib.key\" "
            "android:value=\"v\"/>\n"
            "  </application>\n"
            "</manifest>\n";
        AarManifest aar = parseAarManifest(
            std::vector<uint8_t>(aarText, aarText + std::string(aarText).size()),
            "lib-one.aar");
        CHECK(aar.packageName == "com.lib.one", "aar package");
        CHECK(aar.minSdk == 24, "aar minSdk");
        CHECK(aar.permissions.size() == 2, "aar permissions");
        CHECK(aar.components.size() == 2, "aar components");
        CHECK(aar.label == "Lib One" && aar.icon == "@mipmap/lib_icon" &&
                  aar.theme == "@style/LibTheme",
              "aar label/icon/theme");

        Decl d = baseDecl(CarrierKind::Activity);
        d.label = "";  // empty slots get filled from the AAR
        d.permissions = {"android.permission.CAMERA"};
        Node shared;
        shared.name = "activity";
        shared.attributes = {{"android:name", ".Shared"},
                             {"android:exported", "true"}};
        d.components.push_back(shared);
        mergeAarManifests(d, {aar});
        d.resourceIds["mipmap/lib_icon"] = 0x7f030000;
        d.resourceIds["style/LibTheme"] = 0x7f040000;
        CHECK(d.aarMerged, "aarMerged set");
        CHECK(d.label == "Lib One", "label filled from AAR");
        CHECK(d.icon == "@mipmap/lib_icon", "icon filled from AAR");
        CHECK(d.theme == "@style/LibTheme", "theme filled from AAR");
        int cameraCount = 0;
        for (const std::string& p : d.permissions)
            if (p == "android.permission.CAMERA") ++cameraCount;
        CHECK(cameraCount == 1, "merged permission deduped");
        CHECK(d.permissions.size() == 2, "merged permission added");
        CHECK(d.usesFeatures.size() == 1 &&
                  d.usesFeatures[0] == "android.hardware.camera=false",
              "merged uses-feature");
        CHECK(d.queries.size() == 1, "merged queries");

        Node root = axml::decode(generateAxml(d), "merged");
        const Node* app = findChild(root, "application");
        const Node* libAct =
            findComponent(*app, "activity", "com.lib.one.LibActivity");
        CHECK(libAct != nullptr,
              "AAR relative name expanded with AAR package");
        const Node* sharedAct =
            findComponent(*app, "activity", "com.example.app.Shared");
        CHECK(sharedAct &&
                  sharedAct->attribute("android:exported") == "true",
              "app wins component conflict");
        bool libMeta = false;
        for (const Node* m : findChildren(*app, "meta-data"))
            if (m->attribute("android:name") == "lib.key") libMeta = true;
        CHECK(libMeta, "AAR meta-data carried into application");

        // First AAR wins AAR-vs-AAR; app label is not overwritten.
        Decl d2 = baseDecl(CarrierKind::Activity);
        mergeAarManifests(d2, {aar, aar});
        int libCount = 0;
        for (const Node& c : d2.components)
            if (c.attribute("android:name") == "com.lib.one.LibActivity")
                ++libCount;
        CHECK(libCount == 1, "first AAR wins, no duplicate component");
        CHECK(d2.label == "示例 & 应用", "app label not overwritten");
        CHECK(d2.queries.size() == 1, "queries deduped across AARs");

        // AAR minSdk above the app's is an error.
        Decl d3 = baseDecl(CarrierKind::Activity);
        d3.minSdk = 21;
        CHECK(throwsWith([&] { mergeAarManifests(d3, {aar}); }, "minSdk"),
              "aar minSdk above app error");
    }

    // --- binary AXML sample read back as an AAR manifest --------------
    {
        Decl d = baseDecl(CarrierKind::NativeActivity);
        d.permissions = {"android.permission.INTERNET"};
        Node svc;
        svc.name = "service";
        svc.attributes = {{"android:name", ".SyncService"},
                          {"android:exported", "false"}};
        d.components.push_back(svc);
        std::vector<uint8_t> bytes = generateAxml(d);
        AarManifest aar = parseAarManifest(bytes, "binary.aar");
        CHECK(aar.packageName == "com.example.app", "binary aar package");
        CHECK(aar.minSdk == 26, "binary aar minSdk");
        CHECK(aar.permissions.size() == 1 &&
                  aar.permissions[0] == "android.permission.INTERNET",
              "binary aar permission");
        bool sawSvc = false, sawMain = false;
        for (const Node& c : aar.components) {
            if (c.name == "service" &&
                c.attribute("android:name") ==
                    "com.example.app.SyncService")
                sawSvc = true;
            if (c.name == "activity" &&
                c.attribute("android:name") ==
                    "com.example.app.TieDirectActivity")
                sawMain = true;
        }
        CHECK(sawSvc && sawMain, "binary aar components read back");
        CHECK(aar.label == "示例 & 应用", "binary aar label");
    }

    // --- static receivers ----------------------------------------------
    {
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<receiver android:name=\".BootReceiver\" "
             "android:exported=\"true\"/>",
             "application", "类甲", 1, 1});
        d.fragments.push_back(
            {"<receiver android:name=\"com.other.R\" "
             "android:exported=\"true\"/>",
             "application", "类乙", 2, 1});
        std::vector<std::string> names = staticReceiverNames(d);
        CHECK(names.size() == 2 &&
                  names[0] == "com.example.app.BootReceiver" &&
                  names[1] == "com.other.R",
              "static receiver names resolved");
    }

    // --- negative generation cases --------------------------------------
    {
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<meta-data android:name=\"a\"/>", "nowhere", "", 1, 1});
        CHECK(throwsWith([&] { generateAxml(d); }, "illegal"),
              "illegal mount error");
    }
    {
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<receiver android:name=\".R\"><intent-filter>"
             "<action android:name=\"android.intent.action.BOOT_COMPLETED\"/>"
             "</intent-filter></receiver>",
             "application", "", 1, 1});
        CHECK(throwsWith([&] { generateAxml(d); }, "android:exported"),
              "missing exported error");
    }
    {
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<activity android:name=\".TieDirectActivity\" "
             "android:exported=\"true\"/>",
             "application", "", 1, 1});
        CHECK(throwsWith([&] { generateAxml(d); }, "duplicate"),
              "duplicate activity error");
    }
    {
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<meta-data android:name=\"a\" android:noSuchAttr=\"1\"/>",
             "application", "", 1, 1});
        CHECK(throwsWith([&] { generateAxml(d); }, "unknown android"),
              "unknown android attribute error");
    }
    {
        Decl d = baseDecl(CarrierKind::Activity);
        d.packageName = "not a package";
        CHECK(throwsWith([&] { generateAxml(d); }, "package"),
              "invalid package error");
    }
    {
        // Enum / flag attribute values type correctly and round-trip.
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<activity android:name=\".Second\" android:exported=\"true\" "
             "android:launchMode=\"singleTop\" "
             "android:screenOrientation=\"portrait\" "
             "android:configChanges=\"orientation|screenSize\"/>",
             "application", "", 1, 1});
        Node root = axml::decode(generateAxml(d), "enums");
        const Node* app = findChild(root, "application");
        const Node* second =
            findComponent(*app, "activity", "com.example.app.Second");
        CHECK(second &&
                  second->attribute("android:launchMode") == "1",
              "enum typed value round trip (singleTop=1)");
    }

    {
        // P6 demo4 device install failure: meta-data
        // android:resource="@xml/..." must be reference-typed and
        // the resource declared; string-typed emission is refused.
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<service android:name=\".Svc\">"
             "<meta-data android:name=\"android.accessibilityservice\" "
             "android:resource=\"@xml/accessibility_config\"/></service>",
             "application", "", 1, 1});
        CHECK(throwsWith([&] { generateAxml(d); },
                         "unresolved symbolic resource reference"),
              "undeclared @xml resource refused");
        d.resourceIds["xml/accessibility_config"] = 0x7f030000;
        Node root = axml::decode(generateAxml(d), "meta-resource");
        const Node* app = findChild(root, "application");
        const Node* svc = findComponent(*app, "service",
                                        "com.example.app.Svc");
        const Node* meta = svc ? findChild(*svc, "meta-data") : nullptr;
        CHECK(meta && meta->attribute("android:resource") ==
                          "@0x7f030000",
              "declared @xml resource round trip (reference id)");
    }
    {
        // meta-data with neither value nor resource: installer
        // rejects; generation must refuse.
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<meta-data android:name=\"a\"/>", "application", "", 1, 1});
        CHECK(throwsWith([&] { generateAxml(d); },
                         "requires an android:value or "
                         "android:resource"),
              "meta-data without value/resource refused");
    }
    {
        // Unresolved icon/theme symbolic references refuse too.
        Decl d = baseDecl(CarrierKind::Activity);
        d.icon = "@mipmap/missing";
        CHECK(throwsWith([&] { generateAxml(d); },
                         "unresolved symbolic resource reference"),
              "undeclared @mipmap icon refused");
        Decl d2 = baseDecl(CarrierKind::Activity);
        d2.theme = "@android:style/Theme.Material";
        CHECK(!generateAxml(d2).empty(),
              "framework theme resolves from R.style table");
    }

    {
        // P6 demo4 install failure round 2: attribute resource
        // ids must ascend strictly within an element (Android
        // binary-searches them; configChanges 0x0101001f before
        // exported 0x01010010 made exported read as absent).
        // Source order here is deliberately scrambled; decode
        // preserves emission order.
        Decl d = baseDecl(CarrierKind::Activity);
        d.fragments.push_back(
            {"<service android:configChanges=\"orientation\" "
             "android:name=\".Svc\" android:exported=\"true\" "
             "android:permission=\"android.permission.BIND\"/>",
             "application", "", 1, 1});
        Node root = axml::decode(generateAxml(d), "attr-order");
        const Node* app = findChild(root, "application");
        const Node* svc = findComponent(*app, "service",
                                        "com.example.app.Svc");
        std::string order;
        if (svc)
            for (const auto& kv : svc->attributes)
                order += (order.empty() ? "" : ",") + kv.first;
        CHECK(order == "android:name,android:permission,"
                       "android:exported,android:configChanges",
              "service attributes emitted in ascending id order");
    }

    std::printf("%s p4-manifest: %d checks, %d failures\n",
                failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
