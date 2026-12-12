// P4 independent verifier: reads final APK/DEX/AXML/ELF bytes directly
// and checks them against the format specifications. It deliberately
// shares no tables or model code with the DEX emitter, the manifest
// generator, or the packager, so a shared wrong assumption cannot
// pass both sides.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace aster::verify {

struct Report {
    bool ok = false;
    std::vector<std::string> lines;    // one PASS/FAIL line per check
    std::vector<std::string> dexClassNames;  // all DEXes, binary names
    std::vector<std::string> entryNames;     // ZIP entries in order
    std::string packageName;
    std::string mainActivity;
    std::vector<std::string> permissions;
};

// P5c HAL expectation. Both fields empty (the default) means: check
// HAL structure in any .so that exports td_hal_targets, and skip
// (PASS) .so files without it. Setting either field forces HAL: a
// .so without td_hal_targets then FAILs by name. targetId, when
// non-empty, must name one of the contract targets
// (android-native-aarch64 / android-activity-aarch64 /
// linux-elf-aarch64) and that descriptor must be present.
// manifestPath, when non-empty, names a targets/<target>.mk style
// key=value file (target=/carrier=/driver=/m2=) whose contents must
// agree with the descriptors in the .so.
struct HalExpect {
    std::string targetId;
    std::string manifestPath;
};

// Verify one APK file. expectedCarrierClass, when non-empty, must be
// the only class defined across all DEX files (greeting criterion).
Report verifyApk(const std::string& path,
                 const std::string& expectedCarrierClass = "");
Report verifyApk(const std::string& path,
                 const std::string& expectedCarrierClass,
                 const HalExpect& halExpect);
// P7a peer expectation: each named DEX peer class (binary name,
// slash form) must be defined exactly once with the peer shape
// (private mNativeHandle:J, <init>/release/finalize with code,
// private static native nativeRelease(J)V, at least one more
// native forwarding/accessor method) and its RegisterNatives
// name/signature strings must be present in a packaged .so.
Report verifyApk(const std::string& path,
                 const std::string& expectedCarrierClass,
                 const HalExpect& halExpect,
                 const std::vector<std::string>& expectedPeers);

// Verify raw DEX bytes (header, tables, class defs, code items).
Report verifyDexBytes(const std::vector<uint8_t>& bytes,
                      const std::string& what);

}  // namespace aster::verify
