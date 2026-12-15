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
// method>. Peer classes live under <package>/peer/P<hex> (or an
// @输出名 simple name), so the package/class split above does
// not apply; the escaping is the same JNI rule.
std::string jniExportNameForBinary(const std::string& binaryName,
                                   const std::string& methodName);

}  // namespace aster::dex
