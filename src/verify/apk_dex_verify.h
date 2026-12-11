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

// Verify one APK file. expectedCarrierClass, when non-empty, must be
// the only class defined across all DEX files (greeting criterion).
Report verifyApk(const std::string& path,
                 const std::string& expectedCarrierClass = "");

// Verify raw DEX bytes (header, tables, class defs, code items).
Report verifyDexBytes(const std::vector<uint8_t>& bytes,
                      const std::string& what);

}  // namespace aster::verify
