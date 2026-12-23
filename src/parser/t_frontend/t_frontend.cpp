// .t frontend entry — src/parser/t_frontend/t_frontend.cpp

#include "t_frontend.h"

#include <cstdio>
#include <iostream>
#include <sstream>

#include "t_lexer.h"
#include "t_parser.h"

namespace aster {
namespace tfrontend {
namespace {

std::string jsonEscape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                const char* hex = "0123456789abcdef";
                out += "\\u00";
                out += hex[(c >> 4) & 0xF];
                out += hex[c & 0xF];
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

std::string readFileOrThrow(const std::string& path) {
    // Sized fread (2026-12-19 energy): ostringstream<<rdbuf
    // copied every source byte through streambuf machinery.
    std::FILE* in = std::fopen(path.c_str(), "rb");
    if (!in)
        throw std::runtime_error("无法读取文件: " + path);
    std::string bytes;
    if (std::fseek(in, 0, SEEK_END) == 0) {
        long size = std::ftell(in);
        if (size > 0) bytes.resize(static_cast<size_t>(size));
        std::fseek(in, 0, SEEK_SET);
    }
    size_t got = bytes.empty()
        ? 0
        : std::fread(bytes.data(), 1, bytes.size(), in);
    bool ok = got == bytes.size();
    if (ok) {
        // File grew between ftell and fread: append the rest.
        char chunk[65536];
        size_t more;
        while ((more = std::fread(chunk, 1, sizeof(chunk), in)) > 0)
            bytes.append(chunk, more);
        ok = std::feof(in) != 0;
    }
    std::fclose(in);
    if (!ok)
        throw std::runtime_error("无法读取文件: " + path);
    return bytes;
}

const char* memberKindName(TMemberKind kind) {
    switch (kind) {
    case TMemberKind::Field: return "field";
    case TMemberKind::Method: return "method";
    case TMemberKind::Property: return "property";
    case TMemberKind::EventDecl: return "event";
    case TMemberKind::EventBlock: return "eventblock";
    case TMemberKind::CodeBlock: return "codeblock";
    }
    return "?";
}

std::string memberName(const TMember& m) {
    switch (m.kind) {
    case TMemberKind::Field: return m.field.name;
    case TMemberKind::Method: return m.method.name;
    case TMemberKind::Property: return m.property.name;
    case TMemberKind::EventDecl: return m.eventDecl.name;
    case TMemberKind::EventBlock:
        return m.eventBlock.eventName;
    case TMemberKind::CodeBlock: return m.javaMarker;
    }
    return "";
}

} // namespace

bool isTSourcePath(const std::string& path) {
    if (path.size() < 2) return false;
    return path.compare(path.size() - 2, 2, ".t") == 0;
}

TProgram parseTFile(const std::string& path) {
    TProgram program = parseTProgram(readFileOrThrow(path), path);
    for (auto& cls : program.classes) cls.sourceFile = path;
    return program;
}

std::string dumpTOutline(const TProgram& prog) {
    std::ostringstream out;
    out << "package: "
        << (prog.packageName.empty() ? "(none)" : prog.packageName)
        << "\n";
    for (const auto& cls : prog.classes) {
        out << "class " << cls.name;
        if (cls.hasBase) out << " : " << cls.base.name;
        if (!cls.genericParams.empty()) {
            out << "<";
            bool first = true;
            for (const auto& gp : cls.genericParams) {
                if (!first) out << ", ";
                first = false;
                out << gp.name;
            }
            out << ">";
        }
        out << " (" << cls.members.size() << " members)\n";
        for (const auto& m : cls.members) {
            out << "  " << memberKindName(m.kind) << " "
                << memberName(m) << "\n";
        }
    }
    return out.str();
}

int runDiagnoseT(int argc, char** argv) {
    std::string format = "text";
    bool dump = false;
    std::vector<std::string> files;
    auto usageError = [&]() {
        std::cerr << "aster diagnose-t: usage: aster diagnose-t "
                     "[--format text|json] [--dump] <file.t>...\n";
        return 2;
    };
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") {
            std::cout << "aster diagnose-t: parse .t (Tiecode) files "
                         "with the .t frontend.\n"
                         "usage: aster diagnose-t [--format text|json] "
                         "[--dump] <file.t>...\n";
            return 0;
        }
        if (a == "--format") {
            if (i + 1 >= argc) return usageError();
            format = argv[++i];
        } else if (a.rfind("--format=", 0) == 0) {
            format = a.substr(9);
        } else if (a == "--dump") {
            dump = true;
        } else if (a.rfind("--", 0) == 0) {
            return usageError();
        } else {
            files.push_back(a);
        }
    }
    if (files.empty()) return usageError();
    if (format != "text" && format != "json") return usageError();

    struct Result {
        std::string file;
        bool ok = false;
        std::string code;
        unsigned line = 0;
        unsigned column = 0;
        std::string message;
        TProgram prog;
    };
    std::vector<Result> results;
    bool allOk = true;
    for (const auto& file : files) {
        Result r;
        r.file = file;
        try {
            r.prog = parseTFile(file);
            r.ok = true;
        } catch (const TParseError& e) {
            r.ok = false;
            r.code = e.code();
            r.line = e.line();
            r.column = e.column();
            r.message = e.message();
        } catch (const std::exception& e) {
            r.ok = false;
            r.code = "TD-F-001";
            r.line = 0;
            r.column = 0;
            r.message = e.what();
        }
        if (!r.ok) allOk = false;
        results.push_back(std::move(r));
    }

    if (format == "json") {
        std::cout << "{\"files\":[";
        bool first = true;
        for (const auto& r : results) {
            if (!first) std::cout << ",";
            first = false;
            std::cout << "{\"file\":\"" << jsonEscape(r.file)
                      << "\",\"ok\":" << (r.ok ? "true" : "false")
                      << ",\"warnings\":[";
            bool wfirst = true;
            for (const auto& w : r.prog.warnings) {
                if (!wfirst) std::cout << ",";
                wfirst = false;
                std::cout << "\"" << jsonEscape(w) << "\"";
            }
            std::cout << "]";
            if (!r.ok) {
                std::cout << ",\"code\":\"" << jsonEscape(r.code)
                          << "\",\"line\":" << r.line
                          << ",\"column\":" << r.column
                          << ",\"message\":\"" << jsonEscape(r.message)
                          << "\"";
            }
            std::cout << "}";
        }
        std::cout << "]}\n";
        return allOk ? 0 : 1;
    }

    for (const auto& r : results) {
        if (r.ok) {
            std::cout << "PASS " << r.file << "\n";
            for (const auto& w : r.prog.warnings)
                std::cout << "warning " << w << "\n";
            if (dump) std::cout << dumpTOutline(r.prog);
        } else {
            std::cout << "FAIL " << r.file << " " << r.code << " at "
                      << r.line << ":" << r.column << ": " << r.message
                      << "\n";
        }
    }
    return allOk ? 0 : 1;
}

} // namespace tfrontend
} // namespace aster
