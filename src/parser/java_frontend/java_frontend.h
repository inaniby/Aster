// Java source frontend (P7g) — src/parser/java_frontend/java_frontend.h
//
// Whole-file Java compilation unit -> TJ AST, reusing the scheme-A
// member parser (t_code_a) that already parses @code class-member
// fragments: a top-level class/interface/enum/@interface declaration
// is exactly a TJMemberDecl of kind NestedClass, with nested types,
// fields, methods, constructors and initializer blocks inside.
// This frontend only adds the compilation-unit shell Java has and
// @code fragments do not: the package declaration and the import
// declarations (single-type, wildcard, and static). Everything
// after them is handed to parseCodeBlock in member context, so the
// accepted Java surface is precisely the TJ surface tj_lower
// degrades (classes/interfaces/enums/annotations, generics erased,
// inner/anonymous classes, lambda desugaring) — one Java subset,
// two entry points (@code fragments and .java files), never two
// parsers drifting apart.
//
// Fail-closed: a top-level form that is not a type declaration, a
// missing package/import terminator, or a lex/parse error throws
// TParseError naming the file position; nothing is silently dropped.
#pragma once

#include <string>
#include <vector>

#include "parser/t_frontend/t_ast.h"

namespace aster::javafrontend {

struct JavaUnit {
    std::string sourceFile;   // path as given
    std::string packageName;  // dotted, "" for the unnamed package
    // Single-type and wildcard imports, dotted as written
    // ("android.view.View", "android.graphics.*").
    std::vector<std::string> imports;
    // Static imports, dotted as written: "rn_1.Foo.bar" imports the
    // static member bar of rn_1.Foo; "rn_1.Foo.*" imports all of
    // its static members.
    std::vector<std::string> staticImports;
    // Top-level type declarations in source order (usually one;
    // package-private helper types may follow the public one).
    std::vector<TJMemberDecl> types;
};

// Parse one .java file from disk. Throws TParseError (or
// std::runtime_error for an unreadable file).
JavaUnit parseJavaFile(const std::string& path);

// Parse Java source text (sourceFile is only a diagnostic label).
JavaUnit parseJavaSource(const std::string& source,
                         const std::string& sourceFile);

}  // namespace aster::javafrontend
