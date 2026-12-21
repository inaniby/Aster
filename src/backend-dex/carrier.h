// P4 carrier classes: TieDirectActivity (安卓窗口: superclass
// android.app.Activity; 安卓原生窗口: superclass
// android.app.NativeActivity) and TieDirectReceiver. The DEX side only
// forwards lifecycle/input/permission/result/broadcast events to
// native entry points in the packaged .so; application classes never
// enter the DEX.
#pragma once

#include <string>
#include <vector>

#include "backend-dex/dex_model.h"
#include "common/carrier_kind.h"

namespace aster::dex {

struct CarrierOptions {
    std::string packageName;  // dotted, e.g. com.example.greeting
    std::string soName;       // System.loadLibrary argument, e.g. greeting
    CarrierKind carrierKind = CarrierKind::Activity;
    bool includeReceiver = false;
    // Dev hot-patch (2026-12-16, --dev-hotpatch): the carrier
    // gains a public static synchronized hpLoad() that loads
    // /data/data/<package>/files/hotpatch/lib<soName>.so when
    // that file exists (a patch .so pushed into the debuggable
    // app's private files dir, skipping packaging/signing/
    // install) and falls back to System.loadLibrary(soName)
    // otherwise or on any load failure. onCreate and the
    // receiver call hpLoad instead of loadLibrary; peer
    // <clinit> prologues call it too (PeerSpec.
    // devHotpatchCarrier). Activity carrier only: the native
    // carrier's library is loaded by the framework from the
    // manifest lib_name meta-data before any of our code runs,
    // so a second load would double-copy the runtime --
    // buildCarrierClasses refuses the combination. Default
    // false keeps every formal package byte-identical.
    bool devHotpatch = false;
    // Native-surface channel (HUI 原生无 Java 通道): on the
    // 安卓原生窗口 carrier, omit takeSurface(null) /
    // takeInputQueue(null) so the framework delivers the
    // ANativeWindow + AInputQueue to the runtime callbacks.
    // Default false keeps every ordinary native package's DEX
    // byte-identical; ignored on the 安卓窗口 carrier.
    bool nativeSurface = false;
};

// Build the carrier class set for one APK. Always contains
// <package>.TieDirectActivity; contains TieDirectReceiver only when
// includeReceiver is set (static receiver / broadcast use).
std::vector<DexClass> buildCarrierClasses(const CarrierOptions& options);

// JNI short-name export for a carrier native method:
// Java_<package>_<class>_<method> with JNI escaping.
std::string jniExportName(const std::string& packageName,
                          const std::string& classSimpleName,
                          const std::string& methodName);

// JNI short-name export for a native method on a class named by
// its binary (slash) name: Java_<escaped binary>_<escaped
// method>. Peer classes live under <package>/p/P<hex> (or an
// @输出名 simple name), so the package/class split above does
// not apply; the escaping is the same JNI rule.
std::string jniExportNameForBinary(const std::string& binaryName,
                                   const std::string& methodName);

}  // namespace aster::dex
