// AAR resource merging (feature-aar-resources, the S4-AT-49
// demand-triggered gap): packaged AAR res/**, assets/** and
// jni/** payloads merge into the APK. Classes already
// packaged through the D8 subset; before this the resource
// payload inflated into scratch and dropped, so an AAR
// layout/string/drawable referenced from code or the
// manifest resolved to nothing on device.
//
// Merge semantics, matching the manifest merge and the
// dex/native gc already in build-t-apk:
//   * priority: app-declared resources win, then the first
//     packaged AAR wins per (type, name, configuration);
//     later conflicts are logged by name, never silent.
//   * reachability: only resources reachable from roots
//     (manifest references, R-field references in kept DEX
//     classes, app declarations) plus their transitive
//     references are packaged -- the resource analogue of
//     dex-gc/shrinkResources. An unreferenced appcompat
//     layout does not bloat a toast demo; a referenced one
//     is compiled for real or the build fails naming the
//     unsupported shape. Assets and jni libraries are
//     name-addressed at runtime and merge whole.
//   * R classes are generated per AAR package (and the app
//     package) from R.txt + the merged set, so sget
//     R$layout.x resolves to the merged id.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "backend-dex/dex_model.h"
#include "binding/binding.h"
#include "manifest/manifest.h"
#include "packaging/packaging.h"

namespace aster::resources {

struct Variant {
    std::string qualifier;  // "" = default, "night", "hdpi-v4", ...
    std::string source;     // AAR path, for diagnostics
    // File variant (res/layout/main.xml, res/drawable/x.png):
    std::string apkPath;    // res/<dir>/<file>; empty for values
    std::vector<uint8_t> bytes;
    // Values variant (one <resources> child element):
    bool isValue = false;
    manifest::Node node;
};

struct Entry {
    std::string type, name;
    std::vector<Variant> variants;  // distinct qualifiers
};

struct Set {
    std::map<std::string, Entry> entries;  // "type/name" -> entry
    // assets/** and lib/<abi>/*.so plain entries, first wins.
    std::vector<ApkExtras::ExtraEntry> extraEntries;
    // AAR package (binary form) -> its R.txt entries.
    std::map<std::string, std::vector<binding::REntry>> rByPackage;
    std::vector<std::string> notes;
    size_t totalVariants = 0;
};

// Collect the merged set from packaged archives (compile-only
// archives contribute nothing). Malformed values XML in a
// packaged AAR is an error naming the archive and file.
Set collect(const std::vector<binding::Archive>& archives);
// Span form: the build-t-apk archive stage collects over
// the dependency prefix of the binding table's archive
// shells without copying them into a second vector.
Set collect(const binding::Archive* archives, size_t count);

// Resource keys ("type/name") an entry references: symbolic
// references in its XML/values, style parent and item attrs,
// declare-styleable attrs, attr enum ids, implicit style
// parents. Keys not in the set are included; the caller
// filters (a reference to a missing resource fails at
// compile time when the referencing entry is kept).
std::set<std::string> referencesOf(const Set& set, const Entry& entry);

// Scan free text (manifest fragments, component XML) for
// @type/name and @+id/name references.
std::set<std::string> referencesInText(const std::string& text);

struct Framework {
    // android.R.<type>.<name> / android.R.attr.<name>, 0 unknown.
    std::function<uint32_t(const std::string& type,
                           const std::string& name)>
        resource;
    std::function<uint32_t(const std::string& name)> attr;
};

// Compile the kept entries to packager resources. idMap must
// carry every kept key (and attr/* for app attributes);
// entries are emitted in the order given, which is also the
// packager's id-assignment order. styleable entries produce
// no arsc entry (they exist only as R$styleable arrays) and
// are skipped here; they must not consume an id.
std::vector<ApkExtras::Resource> compileKept(
    const Set& set, const std::vector<std::string>& keptInOrder,
    const std::map<std::string, uint32_t>& idMap,
    const Framework& framework);

// App attr enum/flag values by attr name, from merged <attr>
// definitions (for typing layout/style values).
std::map<std::string, std::map<std::string, int64_t>> attrEnums(
    const Set& set);

// Generate R$<type> classes for every AAR package plus the
// app package. idMap gives the (provisional or final) id per
// "type/name"; fields for resources outside the map are
// skipped and noted. Packages in skipPackages (an R class
// already defined by a dependency jar) are left alone.
std::vector<dex::DexClass> buildRClasses(
    const Set& set, const std::string& appPackageBinary,
    const std::map<std::string, uint32_t>& idMap,
    const std::set<std::string>& skipPackages,
    std::vector<std::string>& notes);

}  // namespace aster::resources
