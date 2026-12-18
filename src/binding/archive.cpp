// JAR/AAR archive reading and R.txt parsing. AAR: classes.jar plus
// libs/*.jar (direct children only; lint.jar and friends are not class
// sources), R.txt, and the raw AndroidManifest.xml bytes.
#include "binding/binding_internal.h"

#include <algorithm>
#include <cctype>

namespace aster::binding {
namespace {

// META-INF/services/<interface> files list provider class names,
// one per line ('#' comments). Record them for dex-gc rooting; a
// malformed line is kept verbatim and the root check names it
// rather than guessing.
void addServiceProviders(const uint8_t* data, size_t size,
                         std::vector<std::string>& providers) {
    std::string text(reinterpret_cast<const char*>(data), size);
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        std::string line = text.substr(
            pos, eol == std::string::npos ? std::string::npos
                                          : eol - pos);
        pos = eol == std::string::npos ? text.size() + 1 : eol + 1;
        size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        size_t last = line.find_last_not_of(" \t\r");
        providers.push_back(
            line.substr(first, last - first + 1));
    }
}

// Fan out internally only for a large jar: dependency archives
// already load in parallel across driver slots, but android.jar
// (~10 MB, ~6k classes) is a single slot on the cold critical
// path, so its entry inflate + class parse use every worker.
int jobsForJar(size_t jarBytes) {
    return jarBytes >= (2u << 20) ? detail::archiveJobs() : 1;
}

// Report zip-phase errors in the order the old two-phase
// reader did: lowest-index entry error, then the
// central-directory error. Handler (parse) errors come
// after both, lowest index first -- the fused reader
// collects all three kinds instead of throwing inline, so
// interleaving inflate and parse changes no diagnostic.
void throwZipErrors(const detail::ZipEachResult& result) {
    for (const auto& error : result.zipErrors)
        if (error) std::rethrow_exception(error);
    if (result.directoryError)
        std::rethrow_exception(result.directoryError);
}

void addJarClasses(const std::vector<uint8_t>& jarBytes,
                   const std::string& originPrefix,
                   Archive& archive,
                   std::vector<std::string>* entryNamesOut) {
    // Fused inflate+parse (2026-12-16 cold-archive2): each
    // entry inflates into a per-thread scratch and .class
    // entries parse in place into index slots; the merge
    // appends in entry order, so the archive is identical
    // for any job count.
    std::vector<std::optional<ClassFile>> classes;
    std::vector<std::vector<std::string>> providers;
    std::vector<std::exception_ptr> parseErrors;
    detail::ZipEachResult result = detail::readZipEach(
        jarBytes, originPrefix, jobsForJar(jarBytes.size()),
        [&](size_t i, const std::string& name,
            const uint8_t* data, size_t size, bool directory) {
            if (directory) return;
            if (name.rfind("META-INF/services/", 0) == 0 &&
                name.size() > 18 &&
                name.find('/', 18) == std::string::npos) {
                addServiceProviders(data, size, providers[i]);
                return;
            }
            if (!detail::endsWith(name, ".class")) return;
            if (name.rfind("META-INF/versions/", 0) == 0)
                return;  // multi-release variant; base already read
            try {
                ClassFile cls = parseClassFile(
                    data, size, originPrefix + "!" + name);
                cls.packaged = archive.packaged;
                cls.archivePath = archive.path;
                classes[i] = std::move(cls);
            } catch (...) {
                parseErrors[i] = std::current_exception();
            }
        },
        [&](size_t count) {
            classes.resize(count);
            providers.resize(count);
            parseErrors.assign(count, nullptr);
        });
    throwZipErrors(result);
    for (const auto& error : parseErrors)
        if (error) std::rethrow_exception(error);
    size_t classCount = 0;
    for (const auto& cls : classes)
        if (cls) ++classCount;
    archive.classes.reserve(archive.classes.size() + classCount);
    for (size_t i = 0; i < classes.size(); ++i) {
        for (auto& provider : providers[i])
            archive.serviceProviders.push_back(std::move(provider));
        if (classes[i])
            archive.classes.push_back(std::move(*classes[i]));
    }
    if (entryNamesOut) *entryNamesOut = std::move(result.names);
}

}  // namespace

Archive readArchive(const std::string& path, bool packaged) {
    Archive archive;
    archive.path = path;
    archive.packaged = packaged;
    std::vector<uint8_t> bytes = detail::readFileBytes(path);
    if (detail::endsWithNoCase(path, ".jar")) {
        // One fused pass: entry names and classes come from
        // the same decompression. This used to inflate the
        // whole jar twice (once for names, once for classes)
        // -- ~30 MB of android.jar entries on every cold
        // build.
        addJarClasses(bytes, path, archive, &archive.entryNames);
        return archive;
    }
    if (!detail::endsWithNoCase(path, ".aar"))
        throw Error("binding: not a .jar/.aar archive: " + path);
    // Outer AAR pass, also fused: only the entries the
    // archive model keeps (classes.jar, libs/*.jar, R.txt,
    // AndroidManifest.xml, and the res/assets/jni payload
    // the resource merger packages) copy out of the
    // scratch; the rest (lint.jar, annotations.zip, ...)
    // inflate + CRC into scratch and drop.
    std::vector<std::optional<std::vector<uint8_t>>> kept;
    detail::ZipEachResult result = detail::readZipEach(
        bytes, path, jobsForJar(bytes.size()),
        [&](size_t i, const std::string& name,
            const uint8_t* data, size_t size, bool directory) {
            if (directory) return;
            bool keep = name == "classes.jar" ||
                        name == "R.txt" ||
                        name == "AndroidManifest.xml" ||
                        name.rfind("res/", 0) == 0 ||
                        name.rfind("assets/", 0) == 0 ||
                        name.rfind("jni/", 0) == 0 ||
                        (name.rfind("libs/", 0) == 0 &&
                         detail::endsWithNoCase(name, ".jar") &&
                         name.find('/', 5) == std::string::npos);
            if (keep)
                kept[i].emplace(data, data + size);
        },
        [&](size_t count) { kept.resize(count); });
    throwZipErrors(result);
    bool sawClassJar = false;
    for (size_t i = 0; i < result.names.size(); ++i) {
        const std::string& name = result.names[i];
        if (!kept[i]) continue;
        if (name == "classes.jar") {
            sawClassJar = true;
            addJarClasses(*kept[i], path + "!classes.jar",
                          archive, nullptr);
        } else if (name.rfind("libs/", 0) == 0) {
            sawClassJar = true;
            addJarClasses(*kept[i], path + "!" + name, archive,
                          nullptr);
        } else if (name == "R.txt") {
            archive.rEntries = parseRText(*kept[i], path);
        } else if (name == "AndroidManifest.xml") {
            archive.manifestBytes = *kept[i];
        } else {
            archive.payloadEntries.push_back(
                {name, std::move(*kept[i])});
        }
    }
    archive.entryNames = std::move(result.names);
    if (!sawClassJar)
        throw Error("binding: " + path +
                    ": AAR has neither classes.jar nor libs/*.jar");
    return archive;
}

std::vector<REntry> parseRText(const std::vector<uint8_t>& bytes,
                               const std::string& sourceAar) {
    std::string text(bytes.begin(), bytes.end());
    std::vector<REntry> out;
    size_t pos = 0;
    unsigned lineNo = 0;
    auto fail = [&](const std::string& line, const std::string& why) {
        throw Error("binding: " + sourceAar + " R.txt line " +
                    std::to_string(lineNo) + ": " + why + ": " + line);
    };
    while (pos <= text.size()) {
        size_t eol = text.find('\n', pos);
        std::string line = text.substr(
            pos, eol == std::string::npos ? std::string::npos : eol - pos);
        ++lineNo;
        pos = eol == std::string::npos ? text.size() + 1 : eol + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Tokenize on whitespace; braces/commas are separate tokens.
        std::vector<std::string> tokens;
        std::string cur;
        for (char c : line) {
            if (c == ' ' || c == '\t' || c == '{' || c == '}' || c == ',') {
                if (!cur.empty()) { tokens.push_back(cur); cur.clear(); }
                if (c == '{' || c == '}' || c == ',')
                    tokens.emplace_back(1, c);
            } else {
                cur += c;
            }
        }
        if (!cur.empty()) tokens.push_back(cur);
        if (tokens.empty()) continue;  // blank line
        if (tokens.size() < 4 || (tokens[0] != "int" && tokens[0] != "int[]"))
            fail(line, "expected 'int <type> <name> <value>' or "
                       "'int[] <type> <name> { <values> }'");
        REntry entry;
        entry.kind = tokens[0];
        entry.type = tokens[1];
        entry.name = tokens[2];
        entry.sourceAar = sourceAar;
        auto parseValue = [&](const std::string& token) -> uint32_t {
            try {
                size_t used = 0;
                unsigned long v = std::stoul(token, &used, 0);
                if (used != token.size()) fail(line, "bad value '" + token + "'");
                return uint32_t(v);
            } catch (const Error&) {
                throw;
            } catch (...) {
                fail(line, "bad value '" + token + "'");
            }
            return 0;  // unreachable: fail() throws
        };
        if (entry.kind == "int") {
            if (tokens.size() != 4) fail(line, "int entry takes one value");
            entry.values.push_back(parseValue(tokens[3]));
        } else {
            if (tokens.size() < 5 || tokens[3] != "{" || tokens.back() != "}")
                fail(line, "int[] entry takes a braced value list");
            for (size_t i = 4; i + 1 < tokens.size(); ++i) {
                if (tokens[i] == ",") continue;
                entry.values.push_back(parseValue(tokens[i]));
            }
        }
        out.push_back(std::move(entry));
    }
    return out;
}

}  // namespace aster::binding
