// P4 DEX emitter + multidex partition. Written from the DEX format
// specification against the DexClass model; tiecc's backend-dex is a
// behavioural reference only (S4-AT-19 (a): no code copied).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "backend-dex/dex_model.h"
#include "common/common.h"

namespace aster::dex {

// Exact reference-table sizes a class set would produce in one DEX.
DexRefCounts countDexRefs(const std::vector<DexClass>& classes);

// Emit one dex 038 file. Throws aster::Error on a malformed model or a
// reference table over the u16 index limit; never truncates silently.
DexFile emitDexFile(const std::vector<DexClass>& classes,
                    uint32_t dexVersion = 38);

// Partition into DEX-sized groups. Classes named in mainClassNames
// (binary names) are forced into the first group; every group stays at
// or under maxRefs for types/protos/fields/methods. Deterministic for
// a given input order. Throws when one class alone exceeds the limit
// or the forced main set does.
std::vector<std::vector<DexClass>> partitionDexClasses(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames,
    uint32_t maxRefs = 65535);

// Partition + emit. classes[0] of the result is classes.dex.
std::vector<DexFile> emitDexFiles(
    const std::vector<DexClass>& classes,
    const std::vector<std::string>& mainClassNames,
    uint32_t maxRefs = 65535, uint32_t dexVersion = 38);

}  // namespace aster::dex
