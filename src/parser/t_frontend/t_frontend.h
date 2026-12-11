// .t frontend entry — src/parser/t_frontend/t_frontend.h
//
// The public face of the .t frontend: mode detection (extension-based,
// mirroring selectLanguage in the bilingual frontend), file parsing, and
// the `aster diagnose-t` command.
//
// Mode rule (P3): a source file is a .t file exactly when its path ends
// in `.t`. There is no per-file language directive for .t — the language
// IS .t — so no selectLanguage-style override chain is needed. The build
// dispatch (P4+) uses isTSourcePath to route .t files here instead of
// the .ast/.cn frontends.

#pragma once

#include <string>

#include "t_ast.h"

namespace aster {
namespace tfrontend {

// True when the path names a .t source file (extension `.t`).
bool isTSourcePath(const std::string& path);

// Parse a .t file from disk. Throws TParseError on the first error
// (lex or parse); throws std::runtime_error when the file cannot be read.
TProgram parseTFile(const std::string& path);

// Compact outline of a parsed program (package + classes + members),
// one line per class/member, for --dump and for eyeballing a parse.
std::string dumpTOutline(const TProgram& prog);

// `aster diagnose-t [--format text|json] [--dump] <file.t>...`
// Prints one PASS/FAIL line per file (text) or one JSON document, and
// returns 0 when every file parses, 1 when any file fails, 2 on a
// usage error.
int runDiagnoseT(int argc, char** argv);

} // namespace tfrontend
} // namespace aster
