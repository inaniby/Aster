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
void addServiceProviders(const std::vector<uint8_t>& bytes,
                         Archive& archive) {
    std::string text(bytes.begin(), bytes.end());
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
        archive.serviceProviders.push_back(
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

void addJarClasses(const std::vector<detail::ZipEntry>& entries,
                   const std::string& originPrefix, Archive& archive,
                   int jobs) {
    // Classify serially (service-provider and class order are
    // the entry order), then parse classes in parallel into
    // index slots; the merge appends in entry order, so the
    // archive is identical for any job count.
    std::vector<size_t> classEntries;
    classEntries.reserve(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (entry.name.rfind("META-INF/services/", 0) == 0 &&
            entry.name.size() > 18 &&
            entry.name.find('/', 18) == std::string::npos) {
            addServiceProviders(entry.bytes, archive);
            continue;
        }
        if (!detail::endsWith(entry.name, ".class")) continue;
        if (entry.name.rfind("META-INF/versions/", 0) == 0)
            continue;  // multi-release variant; base class already read
        classEntries.push_back(i);
    }
    std::vector<ClassFile> parsed(classEntries.size());
    detail::parallelForItems(classEntries.size(), jobs, [&](size_t at) {
        const auto& entry = entries[classEntries[at]];
        ClassFile cls = parseClassFile(
            entry.bytes, originPrefix + "!" + entry.name);
        cls.packaged = archive.packaged;
        cls.archivePath = archive.path;
        parsed[at] = std::move(cls);
    });
    archive.classes.reserve(archive.classes.size() + parsed.size());
    for (auto& cls : parsed)
        archive.classes.push_back(std::move(cls));
}

void addJarClasses(const std::vector<uint8_t>& jarBytes,
                   const std::string& originPrefix, Archive& archive) {
    int jobs = jobsForJar(jarBytes.size());
    addJarClasses(detail::readZip(jarBytes, originPrefix, jobs),
                  originPrefix, archive, jobs);
}

}  // namespace

Archive readArchive(const std::string& path, bool packaged) {
    Archive archive;
    archive.path = path;
    archive.packaged = packaged;
    std::vector<uint8_t> bytes = detail::readFileBytes(path);
    if (detail::endsWithNoCase(path, ".jar")) {
        // One readZip: the entry-name list and the classes come
        // from the same decompression. This used to inflate the
        // whole jar twice (once for names, once for classes) --
        // ~30 MB of android.jar entries on every cold build.
        int jobs = jobsForJar(bytes.size());
        auto entries = detail::readZip(bytes, path, jobs);
        addJarClasses(entries, path, archive, jobs);
        // Entry names move out after parsing (the parser
        // reads them for origins); copying ~6k names first
        // was pure allocation on the cold path.
        archive.entryNames.reserve(entries.size());
        for (auto& entry : entries)
            archive.entryNames.push_back(std::move(entry.name));
        return archive;
    }
    if (!detail::endsWithNoCase(path, ".aar"))
        throw Error("binding: not a .jar/.aar archive: " + path);
    auto entries = detail::readZip(bytes, path);
    bool sawClassJar = false;
    for (const auto& entry : entries) {
        archive.entryNames.push_back(entry.name);
        if (entry.name == "classes.jar") {
            sawClassJar = true;
            addJarClasses(entry.bytes, path + "!classes.jar", archive);
        } else if (entry.name.rfind("libs/", 0) == 0 &&
                   detail::endsWithNoCase(entry.name, ".jar") &&
                   entry.name.find('/', 5) == std::string::npos) {
            sawClassJar = true;
            addJarClasses(entry.bytes, path + "!" + entry.name, archive);
        } else if (entry.name == "R.txt") {
            archive.rEntries = parseRText(entry.bytes, path);
        } else if (entry.name == "AndroidManifest.xml") {
            archive.manifestBytes = entry.bytes;
        }
    }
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
