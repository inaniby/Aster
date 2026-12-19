// Java source -> DEX compilation (P7g) —
// src/backend-dex/java_compile.h
//
// Compiles whole .java files (extra_java) to DEX classes by
// reusing the TJ AST -> Dalvik降解 (tj_lower) that @code leaves
// already use: the Java frontend parses each compilation unit
// into TJMemberDecl type declarations, this module builds their
// signature models, registers them in the binding table (so .t
// @code leaves resolve rn_1.CardView and friends as real types),
// and lowers every top-level type with lowerNestedClass.
//
// Conflict rule (app优先, never silent): a Java source class whose
// binary name is already defined by a dependency archive or the
// platform wins over the archive copy — the driver excludes the
// archive class from the packaged dex and logs the exclusion by
// name. A collision with a platform (android.jar) class is an
// error instead: boot-classpath classes cannot be shadowed from
// an app dex, so pretending otherwise would be a silent trap.
// Two Java source files defining the same binary name is an
// error naming both files.
//
// Member accounting is exact: every field/method/constructor/
// nested type is counted, failures are listed by class.member
// with category and detail, and a failed member is declared
// native/abstract by tj_lower so the class still loads — the
// failure is registered in the result, never hidden.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "backend-dex/dex_model.h"
#include "backend-dex/tj_lower.h"
#include "binding/binding.h"

namespace aster::dex {

struct JavaCompileResult {
    // Every DEX class defined: top-level types, nested types,
    // anonymous/lambda classes generated from their bodies.
    std::vector<DexClass> classes;
    // Binary names defined by the Java sources (top + nested),
    // for dependency-conflict exclusion by the driver.
    std::vector<std::string> definedBinaries;
    // Synthetic nest accessors requested by the bodies; the
    // driver injects them into the owner class definitions
    // (owners may be peer classes built by another pass).
    std::vector<TjAccessor> accessors;
    std::map<std::string, int> nestAccess;
    int filesTotal = 0;
    int filesOk = 0;
    std::vector<std::string> fileFailures;  // "path: reason"
    int membersTotal = 0;
    int membersInjected = 0;
    std::vector<std::string> memberFailures;
    int anonClasses = 0;
    int lambdaClasses = 0;
    // App-priority conflicts: "binary (replaced <origin>)" for
    // each archive class shadowed by a Java source definition.
    std::vector<std::string> conflicts;
    // Per-file outcome for the build log: "path classes=N
    // members=a/b" or the failure reason.
    std::vector<std::string> fileReports;
    // Final signature shells registered in the binding table, in
    // registration order: replaying replaceClass over these on a
    // cache hit reproduces the table mutation exactly.
    std::vector<binding::ClassFile> tableShells;
};

// Compile Java source files against `table` (android.jar +
// dependencies already loaded). Signature models of the compiled
// classes are added to `table` before bodies lower, so the
// sources can reference each other and later .t leaves resolve
// them. `extraPeers` are additional class models visible during
// body lowering (generated .t peers); may be empty.
//
// Throws aster::Error on duplicate definitions and platform
// collisions; per-file parse/lowering failures are collected in
// the result instead (the caller decides fail-closed vs report).
JavaCompileResult compileJavaSources(
    const std::vector<std::string>& files, binding::BindingTable& table,
    const std::map<std::string, TjClassModel>& extraPeers = {});

// Same compilation for in-memory sources: (diagnostic label,
// source text) pairs. Used for compiler-synthesised classes
// (tdr.util.TDRSender) that have no file on disk; the label is
// what fileReports/fileFailures/origin name.
JavaCompileResult compileJavaSourceTexts(
    const std::vector<std::pair<std::string, std::string>>& sources,
    binding::BindingTable& table,
    const std::map<std::string, TjClassModel>& extraPeers = {});

}  // namespace aster::dex
