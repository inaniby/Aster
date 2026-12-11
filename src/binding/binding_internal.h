// Internal helpers shared by the binding module translation units.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "binding/binding.h"

namespace aster::binding::detail {

// SHA-256 hex digest (self-written; no external crypto dependency).
std::string sha256Hex(const uint8_t* data, size_t size);
inline std::string sha256Hex(const std::vector<uint8_t>& bytes) {
    return sha256Hex(bytes.data(), bytes.size());
}

// One ZIP entry, decompressed.
struct ZipEntry {
    std::string name;
    std::vector<uint8_t> bytes;
};

// Read a ZIP archive (stored + deflate; self-written inflate, no zlib).
// `origin` names the archive in diagnostics. Throws aster::Error.
std::vector<ZipEntry> readZip(const std::vector<uint8_t>& bytes,
                              const std::string& origin);

// Read a whole file; throws aster::Error naming the path.
std::vector<uint8_t> readFileBytes(const std::string& path);

bool endsWith(const std::string& s, const std::string& suffix);
bool endsWithNoCase(const std::string& s, const std::string& suffix);
std::string toLowerAscii(std::string s);

// Descriptor of a binary name: "a/b/C" -> "La/b/C;"; array and
// primitive descriptors pass through unchanged.
std::string descriptorOf(const std::string& binaryName);

// Width in words of one field descriptor at `pos`; advances pos past it.
// Throws aster::Error on a malformed descriptor.
int descriptorWidth(const std::string& descriptor, size_t& pos,
                    const std::string& context);

// Parameter word count of a method descriptor (excluding `this`).
int methodParamWords(const std::string& descriptor,
                     const std::string& context);
// Return type descriptor of a method descriptor ("V", "I", "La/b;", ...).
std::string methodReturnType(const std::string& descriptor,
                             const std::string& context);

}  // namespace aster::binding::detail
