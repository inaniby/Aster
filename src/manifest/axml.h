// Binary AndroidManifest.xml (AXML): encode a Node tree to the
// ResXMLTree chunk format and decode it back. Attribute values are
// typed by attribute name and value shape (bool/int/hex/reference/
// colour/float/string); android: attributes carry their framework
// resource id in the resource map. An android: attribute with no
// known resource id is an error, never emitted with id 0 (Android
// would silently ignore it).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "manifest/manifest.h"

namespace aster::manifest::axml {

std::vector<uint8_t> encode(const Node& root);

// Decode binary AXML to a Node tree. Attribute names come back as
// written ("android:name"); values come back in their raw text form
// when the file carries one, otherwise in a canonical rendering of
// the typed value ("true", "42", "0x00001f90", "@0x7f010001", ...).
Node decode(const std::vector<uint8_t>& bytes, const std::string& what);

bool looksLikeAxml(const std::vector<uint8_t>& bytes);

}  // namespace aster::manifest::axml
