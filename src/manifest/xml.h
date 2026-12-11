// Text XML for manifest fragments and text-form AAR manifests:
// single-root documents/fragments with elements, attributes, child
// elements, self-closing tags, comments, processing instructions,
// CDATA and entity references. Written for this module; no external
// XML library is linked into the compiler.
#pragma once

#include <string>

#include "manifest/manifest.h"

namespace aster::manifest::xml {

// Parse one XML root element (a whole text manifest or one
// @附加清单 fragment). Leading/trailing misc (whitespace, comments,
// processing instructions, a DOCTYPE) is allowed; anything else
// after the root is an error. Throws aster::Error on malformed
// input, naming the byte offset.
Node parse(const std::string& text, const std::string& what);

// Serialise a Node back to text XML (used to carry AAR application
// children such as <meta-data> through Decl::fragments).
std::string serialise(const Node& node);

}  // namespace aster::manifest::xml
