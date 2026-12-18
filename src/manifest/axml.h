// Binary AndroidManifest.xml (AXML): encode a Node tree to the
// ResXMLTree chunk format and decode it back. Attribute values are
// typed by attribute name and value shape (bool/int/hex/reference/
// colour/float/string); android: attributes carry their framework
// resource id in the resource map. An android: attribute with no
// known resource id is an error, never emitted with id 0 (Android
// would silently ignore it).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "manifest/manifest.h"

namespace aster::manifest::axml {

// resourceIds maps declared app resources "type/name" to their
// assigned ids; symbolic references (@xml/foo, @style/Bar) resolve
// through it (plus built-in drawable/ic_launcher, string/app_name
// and tabled framework @android:style/* themes) and are emitted as
// TYPE_REFERENCE. Unresolved symbolic references throw.
std::vector<uint8_t> encode(
    const Node& root,
    const std::map<std::string, uint32_t>& resourceIds = {});

// Res-XML form (AAR layout/drawable/anim/... compilation):
// framework attribute/resource ids resolve through the
// caller's android.jar R classes (0 = unknown, an error at
// encode time, never id 0), app attributes (res-auto
// namespace) through resourceIds["attr/<name>"], and values
// type by shape (dimension/fraction/float/colour/bool/
// enum-flag tables for the common framework attributes).
struct EncodeOptions {
    std::map<std::string, uint32_t> resourceIds;
    std::function<uint32_t(const std::string& attrName)> frameworkAttr;
    std::function<uint32_t(const std::string& type,
                           const std::string& name)>
        frameworkResource;
    // App attr enum/flag values by attr name (from merged
    // <attr> definitions), for typing style/layout values
    // such as app:mode="on".
    std::map<std::string, std::map<std::string, int64_t>> appAttrEnums;
};
std::vector<uint8_t> encode(const Node& root,
                            const EncodeOptions& options);

// Decode binary AXML to a Node tree. Attribute names come back as
// written ("android:name"); values come back in their raw text form
// when the file carries one, otherwise in a canonical rendering of
// the typed value ("true", "42", "0x00001f90", "@0x7f010001", ...).
Node decode(const std::vector<uint8_t>& bytes, const std::string& what);

bool looksLikeAxml(const std::vector<uint8_t>& bytes);

// Framework style id (android.R.style) for a bare style name
// such as "Theme.Material.Light.DarkActionBar", 0 when the
// name is not in the tabled set. Used for @主题配置 parents.
uint32_t frameworkStyleId(const std::string& name);

}  // namespace aster::manifest::axml
