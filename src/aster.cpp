#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>          // waitpid/WIFEXITED for `aster run`
#include <csignal>             // kill/SIGTERM/SIGKILL for the run/test timeout (v0.23.81-dev CLI-P2-12)
#include <sys/utsname.h>        // `aster doctor`: host description
#include <sys/statvfs.h>        // `aster doctor`: free space
#include <dirent.h>             // `aster doctor`: cache entries
#include <cstring>
#include <ctime>
#include <fstream>
#include <fcntl.h>              // open/mkstemp flags for key files
#include <sys/socket.h>          // Phase 1 daemon: Unix domain socket
#include <sys/un.h>              // Phase 1 daemon: sockaddr_un
#include <poll.h>                // Phase 1 daemon: poll() for worker pipes
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <set>
#include <sstream>
#include <cstdlib>
#include <string>
#include <vector>
#include <functional>            // AXML builder uses std::function
#include <cassert>              // Typed IR guard (P3.1 follow-up)
#include <chrono>               // steady_clock for build --verbose timings
#include <filesystem>
#if __has_include("cn_parser.hpp") && __has_include("lexer/cn_lexer.hpp") && \
    __has_include("lexer/cn_lexer.cpp") && __has_include("parser/cn_parser.cpp") && \
    __has_include("parser/cn_formatter.hpp") && __has_include("parser/cn_formatter.cpp") && \
    __has_include("cn_diagnostics.hpp")
#define ASTER_CN_FRONTEND_AVAILABLE 1
#include "cn_parser.hpp"
#include "lexer/cn_lexer.hpp"
#include "parser/cn_formatter.hpp"
#include "cn_diagnostics.hpp"
// P1: the bilingual frontend files (cn_lexer/cn_parser/cn_formatter) are
// separate translation units now (src/lexer/, src/parser/); no unity includes.
#else
#define ASTER_CN_FRONTEND_AVAILABLE 0
#endif

// P1 backend-aarch64: ASTER_VERSION_STRING + kVersion -> src/common/common.h
// v0.23.77-dev: the content hash the build cache and `aster deps` are keyed on.
// Declared at file scope because both the parser (inside the anonymous
// namespace) and main() use it. P1: moved above the module includes so
// src/parser/parser.h (included at the top) sees the declarations too.
// The definitions live in src/packaging/packaging.cpp (they need struct SHA256);
// the declarations stay here, above the module includes, because
// src/parser/parser.h (included at the top) also needs them. They name
// aster::sha256Hex (same declaration as packaging.h) — a global-scope
// declaration here would make every call site ambiguous.
namespace aster {
std::string sha256Hex(const uint8_t* p,size_t n);
std::string sha256Hex(const std::string& s);
std::string sha256Hex(const std::vector<uint8_t>& v);
} // namespace aster

#include "common/common.h"
#include "common/ast.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "backend-aarch64/codegen.h"
#include "backend-aarch64/linker.h"
#include "packaging/packaging.h"
#include "cli/cli.h"
#include "ir/ir.h"  // P2: Cn* types + g_cn* registry externs (namespace aster)
#include "parser/t_frontend/t_frontend.h"  // P3: .t frontend (diagnose-t)
#include "ir/t_lowering.h"  // P3: .t lowering (lower-t / build-t)
#include "backend-dex/carrier.h"  // P4: carrier DEX classes
#include "backend-dex/peer.h"  // P7a: generated DEX peer classes
#include "backend-dex/tj_lower.h"  // P7b: single-line code leaf degradation
#include "backend-dex/dex_emit.h"  // P4: DEX emission + multidex
#include "binding/binding.h"  // P4: binding table / dependencies
#include "binding/d8_convert.h"  // P4: D8 subset conversion
#include "manifest/manifest.h"  // P4: manifest merge + AXML
#include "manifest/axml.h"  // resource XML -> binary AXML
#include "manifest/xml.h"   // text XML parse for resources
#include "verify/apk_dex_verify.h"  // P4: independent APK/DEX verifier

using namespace aster;
// P1 common: dirNameOf -> src/common/common.h + src/common/common.cpp

// v0.23.16-dev: the e2e suite is finally executed on every host instead of
// being skipped on non-AArch64 machines. ci.sh now always compiles the test
// hosts with aarch64-linux-gnu-gcc and runs them through qemu-user via
// tests/run-aarch64.sh; the guest's Bionic-style "libc.so" DT_NEEDED is
// satisfied on glibc hosts by the guest-libc-alias.sh symlink farm. No
// compiler codegen change — A/B builds stay byte-identical.
// v0.23.24-dev: an indirect call — a call whose callee is a ptr variable
// holding a function's address, not a function name — finally branches
// through a register (BLR X9) instead of a relocated BL. No existing example
// could contain one (the shape was a compile error before), so the byte
// baseline holds by construction; the new example adds its rows.
// v0.23.25-dev: conditions grew up. `true` and `false` are now Bool literals
// (the language had none — bool constants were 0 and 1), and an if/while/for
// condition accepts any integer as well as a bool or a comparison: zero is
// false, non-zero is true, tested at the integer's own width. `?:`, `&&`,
// `||` and `!` keep their strict bool-only rule; the truthiness coercion
// lives at control-flow conditions only. The literals also exposed an old
// hole — arithmetic never rejected a bool operand, invisible while bool had
// no spelling of its own — so this round closes that too.
// v0.23.26-dev: a ptr can now be tested for null. The literal `0` becomes the
// language's null pointer constant (as in C: it may initialize, be assigned
// to, be passed to and be returned from a ptr, and nothing else crosses the
// integer/ptr line), and `==`/`!=` are defined for a ptr — against another ptr
// or against `0`. Ordering two addresses (`< <= > >=`) stays rejected, and so
// does `if (p)`: a ptr is still not a truthy type. The codegen needed no new
// encoding — `tyIs64` already counts a ptr, so the comparison path was already
// emitting `CMP Xn, Xm` at full width; the round is entirely a matter of
// which programs the type rules let through.
// v0.23.27-dev: four places where Aster's own reference disagreed with C, all
// found by writing that reference down and running every claim against the
// binary, and all corrected here.
//
//   1. `&&` and `||` shared one precedence level, so `a || b && c` read as
//      `(a || b) && c`. They are two levels now, with `&&` the tighter one.
//   2. `-` `!` `~` `*` took their operand at primary() depth, so `-s.v` read
//      as `(-s).v` and `*p.f` as `(*p).f`. A new unary() level fixes the
//      binding; `&` moves to it too, where it already behaved correctly.
//   3. `a < b == c` was rejected by the anti-chaining check even though the
//      comment above relational() said it parsed as `(a < b) == c`. The check
//      now refuses a chain within a level, not across the two.
//   4. A local `let` skipped the range check a global `let` applies, so
//      `let b: u8 = 300;` truncated to 44 inside a function while the same
//      declaration at file scope was an error. Sema applies it in both, and
//      so does codegen.
//
// None of the four changes the bytes of any program that compiled before: no
// shipped example mixes `&&` with `||`, none writes `*x.y` or `-x.y`, no
// program could previously contain `a < b == c` (it did not compile), and no
// shipped example initializes a narrow local with an out-of-range constant.
// v0.23.28-dev: an array's element type is the type that is written before the
// `[N]` — for every type, in every position. Until this release the grammar
// accepted a length only after an integer type, so `bool[N]`, a struct `S[N]`
// and a local `ptr[N]` were not declarations Aster could parse at all, and
// the type checker answered `i32` for every subscript whatever the element
// really was. The three holes and the wrong answer have one cause between
// them: the element type was never carried. It is now — in the local binding,
// in `typeOf(a[i])`, and in the address computation, which reaches a struct
// element whose size is not a power of two through MADD instead of a shift.

namespace {
// P1 common: Error -> src/common/common.h
// A depth counter for recursively walking the AST. The parser bounds nesting
// it builds directly, but a long left-associative chain (`a+a+a+...`) is deep
// on the left while the parser builds it iteratively; sema/codegen then walk
// that depth. This turns a stack overflow into a diagnostic.
// P1 common: RecursionGuard -> src/common/common.h
// v0.23.85-dev (limits batch 3): the parser/lowering nesting caps, now
// configurable instead of hard-coded. --max-nesting-depth (default 256,
// like Clang's -fbracket-depth) bounds how deep the recursive-descent
// parsers nest (mainline DepthGuard and the bilingual cn_parser guard);
// --max-lowering-depth (default 2048) bounds the sema/codegen/lowering
// walks over the tree the parser built (RecursionGuard and
// CnLoweringDepthGuard). The lowering cap is floored at the parse cap:
// a tree the parser accepted must never be refused by a later walk, so
// the effective lowering limit is max(--max-lowering-depth,
// --max-nesting-depth). Defaults are unchanged, so every program that
// compiled before still compiles. Set once per process from main()
// (applyDepthOpts) before any compile runs.
// P1 common: g_maxParseDepth -> src/common/common.h + src/common/common.cpp
// P1 common: g_maxLoweringDepth -> src/common/common.h + src/common/common.cpp
// P1 common: readFile -> src/common/common.h + src/common/common.cpp

// P1 common: execAarch64Image -> src/common/common.h + src/common/common.cpp

// Source-line cache so that diagnostics can show the offending line and a caret.
// Every parser/lexer diagnostic ends its message with " at L:C"; the top-level
// handler parses that suffix and renders the context. The AST compile entry
// points call setSourceCache() right before parsing.
// P1 common: g_srcFile -> src/common/common.h + src/common/common.cpp
// P1 common: g_srcLines -> src/common/common.h + src/common/common.cpp
// v0.23.77-dev (audit A-15): when a diagnostic comes out of an included file,
// the reporter must name that file and echo its line. The include parser
// fills these in as the exception passes through it: by the time main prints
// the message the sub-parse has already been unwound, so a swap would be
// undone before anyone read it.
// P1 common: g_diagFile -> src/common/common.h + src/common/common.cpp
// Diag-cache sharing (§2): g_diagLines used to be an owning vector, so every
// cnLoadDiagnosticLines hit copied the whole cached line table into it and
// every switch first destroyed the previous table (~8.6 ms/file, §1). It is
// now a borrowed view instead:
//   - g_diagLinesPtr points at the lines of the current diagnostic file: either
//     the `.lines` of a diagCache entry (hit, or a miss that was just stored),
//     or g_diagLinesOwned (the two paths that never enter the cache, below).
//     Switching files is one pointer store: no copy, no destruction.
//   - g_diagLinesOwned is the owned fallback, used only by the include-parser
//     catch (it already holds the file text) and by a miss whose stat failed
//     (lines are still echoed, just not cached, exactly as before). It is
//     empty on the hot path, so clearing it is ~free.
// Lifetime (the load-bearing invariant): diagCache is a function-static
// std::map that is never cleared or erased anywhere, and std::map is
// node-based, so insertion never invalidates pointers to existing elements;
// the map lives for the process lifetime and fork children inherit it, so a
// pointer into an entry cannot dangle while the process lives. The pointer
// is only ever set after the object it names is fully filled, and it is
// const-qualified: renderError is the only reader and never writes through
// it. If diagCache ever gains an erase/clear, this pointer must be
// re-audited first. cnClearDiagLines nulls the pointer BEFORE clearing the
// owned vector, so the pointer can never name a just-destroyed buffer.
// P1 common: g_diagLinesPtr -> src/common/common.h + src/common/common.cpp
// P1 common: g_diagLinesOwned -> src/common/common.h + src/common/common.cpp
// P1 common: kEmptyDiagLines -> src/common/common.h + src/common/common.cpp
// P1 common: cnClearDiagLines -> src/common/common.h + src/common/common.cpp
// CN semantic and package errors are raised after parsing, where the source
// language is still known only by the CN command path.  Keep that context for
// the common top-level reporter so those errors receive the same code and
// localized summary as lexer/parser errors.
// P1 common: g_cnDiagnosticActive -> src/common/common.h + src/common/common.cpp
// P1 common: g_cnDiagnosticLanguage -> src/common/common.h + src/common/common.cpp
// P1 common: setSourceCache -> src/common/common.h + src/common/common.cpp
// Expand tabs to 8-column stops; returns the visual width alongside the text.
// P1 common: expandTabs -> src/common/common.h + src/common/common.cpp
// Print a compiler diagnostic. When `msg` ends with " at L:C" and that line is
// known, also print the source line and a caret under column C. Otherwise the
// message is printed verbatim. The exact message text is preserved (it still
// carries " at L:C"), so existing `grep -F` assertions in the test suite keep
// passing unchanged.
// Append " at L:C" when a node carries a source location, so reportError() can
// render the offending source line and a caret. Nodes without a location
// (line==0) keep the bare message and fall back to the single-line diagnostic.
// The reported message text is preserved (it still carries " at L:C"), so the
// existing `grep -F` assertions in the test suite keep passing unchanged.
// P1 common: loc -> src/common/common.h + src/common/common.cpp
// Render a compiler diagnostic to text — the exact bytes reportError()
// prints. Parallel-build workers render the diagnostic in the child
// (where the source-line globals are set) and hand the text to the
// parent to print, so a parallel failure reads exactly like a serial one.
// P1 common: renderError -> src/common/common.h + src/common/common.cpp
// P1 common: reportError -> src/common/common.h + src/common/common.cpp

// ---- Phase 3: structured diagnostics (`aster diagnose`, DESIGN.md §6.3) ----
// A diagnostic is the same error `aster build` would print, in structured
// form: the file/line/column renderError derives from the exception text's
// trailing " at L:C" plus g_diagFile/g_srcFile, and the message is the
// decorated diagnostic text with that trailing location stripped (it is
// redundant with the line/column fields). A location-less error has an
// empty file and line/column 0 — the driver's current file is NOT
// substituted, so a missing-main style error never misattributes a file.
// diagnose reports the same FIRST error build would report (parse in
// aster.proj order, then the front half, then the first TU in source
// order); it never aggregates multiple errors, because build stops at the
// first one too.
// P1 common: DiagEntry -> src/common/common.h
// P1 common: diagFromException -> src/common/common.h + src/common/common.cpp
// B-P4: an error raised while parsing or lowering a file that is not the
// driver's current source must still name the file it came from.
// reportError() prints g_diagFile when it is set (audit A-15, which did
// this for the mainline `include` parser), so the bilingual paths record
// the file here instead of leaving the driver's file in place. Loading
// the lines is best-effort: a file that cannot be read still gets its
// name right, only the caret echo is lost.
// P1 common: cnLoadDiagnosticLines -> src/common/common.h + src/common/common.cpp
// Set-if-empty, for an error already propagating out of a nested parse:
// the innermost file owns the diagnostic and an outer one must not
// overwrite it (the A-15 rule).
// P1 common: cnNoteDiagnosticFile -> src/common/common.h + src/common/common.cpp
// Overwrite-if-changed, for lowering: as the merged program is walked one
// declaration at a time, the file of the declaration being lowered is the
// file any error it raises belongs to — direct throws and nested helpers
// alike, since the helpers only ever see line/column. Re-reading is
// skipped while the file does not change.
// P1 common: cnSetDiagnosticFile -> src/common/common.h + src/common/common.cpp
// P1 common: alignUp -> src/common/common.h

// P1 common: TK -> src/common/ast.h
// v0.23.77-dev: a hint for a misspelt callee. The diagnostic keeps its exact
// prefix ("call to undeclared function: NAME") so every suite that greps for it
// still matches; the hint is appended, and only when a declared function is
// within two edits or starts with the name (a unique prefix). Nothing is added
// when nothing is close, so an unknown name reads exactly as it always did.
// P1 common: nearestFrom -> src/common/common.h + src/common/common.cpp
// P1 common: nearestDeclared -> src/common/common.h + src/common/common.cpp

// P1 common: Token -> src/common/ast.h
// P1 lexer: Lexer -> src/lexer/lexer.h (included at file scope above)
// P1 common: Ty -> src/common/ast.h
// Comparing a Ty against a Kind is what nearly every call site does. Both
// argument orders are spelled out so no call ever resolves through the
// implicit Kind -> Ty conversion and turns into an ambiguity.
// The reverse order and the Ty-vs-Ty forms exist so no call site has to spell
// a conversion; which of them a given release happens to use varies, so the
// unused ones are marked rather than deleted -- clang's -Wunused-function does
// fire on an inline function that nothing calls (gcc's does not), and this file
// is built with -Werror on both.
// P1 common: Ty operators -> src/common/ast.h
// v0.23.37-dev: a function type, carried *beside* a ptr variable rather than
// as a distinct Ty. A fn-pointer keeps the storage type Ty::Ptr, so gen(Var)
// addressing and the default byte width are untouched; this parallel record
// holds the signature an indirect call may consult (parameter types and the
// return type), exactly as the element type rides beside a ptr<…>.
// P1 common: FuncSig -> src/common/ast.h
// v0.23.38-dev: one parameter's function type — whether it declares one at
// all, and the signature if it does. The flag is needed because `fn() : i32`
// is a real signature whose parameter list is empty, and "no signature
// declared" has to stay distinguishable from it.
// P1 common: ParamSig -> src/common/ast.h
// B2: a first-class CN string (`string`/`字符串`, Ty::string()) and a bare
// traditional pointer (`ptr`/`指针`, Ty::Ptr) are the same value at runtime:
// an eight-byte pointer at UTF-8 text (A-7 verified byte-identical under
// qemu). Two declarations that spell a text slot one way and the other still
// declare the SAME slot — an `extern` declaration may spell the parameter
// `string` while the definition spells it `ptr` — so declaration matching
// uses this predicate. It is NOT an implicit conversion rule: the design
// (§1.2, §5.1 S4, A-22) forbids `字符串` and `指针` interchanging implicitly
// in a value flow — assignment, parameter passing, return, comparison —
// and a string value reaches a `ptr` slot only through an explicit
// `ptr(...)`/`指针(...)` conversion (a literal also decays per D-3 (i)).
// The test spells out the fields: `Ty::Ptr` is only the Kind, so a bare
// Kind comparison would also match a `ptr<S>`, a strided `ptr<T>` and a
// string target — none of which is a bare text pointer — and
// `Ty::operator==` does not compare the strided-pointer fields
// (ew/ekind/esid), so exact equality is spelled out here too. A string
// still does not match a typed pointer, and a typed pointer still does
// not match a string.
// P1 common: tyTextPtrEquivalent -> src/common/ast.h
// B2: a function type compares by its signature under the same string/ptr
// equivalence (the bare backend type `ptr` does not carry it), mirroring
// cnGlobalDeclarationsMatch.
// P1 common: tyFuncSigEquivalent -> src/common/ast.h
// ---------------------------------------------------------------------------
// Struct types (v0.23.5-dev, P3.3)
//
// One table per translation unit. The layout is the C layout, which on
// AArch64 is the AAPCS64 one: every field starts at the next offset that is a
// multiple of its own alignment, the struct's alignment is the largest field
// alignment (at least 1), and the size is rounded up to that alignment so an
// array of them would keep every element aligned. A field may itself be a
// struct — the rules are applied recursively, so a nested struct contributes
// its own alignment and occupies its own size.
//
// There are no floating-point types, so the HFA (homogeneous aggregate) rules
// never apply; a composite is classified by size alone.
// v0.23.29-dev: a field may itself be a fixed-length array (`xs: i32[4]`),
// so the field carries the element type in `ty` and the length in `len`
// (0 means a scalar field). An array field's storage is `tySize(ty) * len`
// bytes at `offset`, aligned to `tyAlign(ty)` — the same bytes an array of the
// same element type would own.
// v0.23.31-dev: the field may be multi-dimensional (`xs: i32[2][3]`), and then
// `dims` carries each length outermost first while `len` stays the total
// element count — the number the layout already multiplies by.
// v0.23.38-dev: a field may be a fn-pointer (`onClick: fn(i32) : i32`), and
// then `funcSig` carries the signature beside the ptr storage type, the same
// way a variable, a parameter and a global have carried one since
// v0.23.37-dev. The layout is untouched — a fn-pointer field is an eight-byte
// ptr — but a call through the field can now be checked and staged by the
// signature, which is the whole point of writing the type down.
// P1 common: StructField -> src/common/ast.h
// P1 common: StructDef -> src/common/ast.h
// v0.23.70-dev: one place decides the noun in a diagnostic, so a union never
// has to say "struct" while the struct spelling stays byte-for-byte what every
// existing suite asserts.
// P1 common: structKindName -> src/common/ast.h

// v0.23.77-dev: the same nearest-name hint for a misspelt *field* - the
// candidates are that struct's own field names. The message keeps its exact
// prefix ("struct 'S' has no field named 'x'"), so the substring-pinned suites
// still match, and nothing is appended when no field is close.
// P1 common: nearestFieldName -> src/common/ast.h
// P1 common: noFieldMsg -> src/common/ast.h
// v0.23.61-dev: an enum is a nominal i32. Its enumerators are compile-time
// integer constants (folded to Num at parse time in primary()), and the enum
// name is a type spelling that resolves to Ty::Enum(sid). Two enums are
// distinct nominal types even though both are four-byte signed integers.
// P1 common: EnumConst -> src/common/ast.h
// P1 common: EnumDef -> src/common/ast.h
// Filled in by the parser as it reads the declarations, before any type is
// measured: a field's struct type must already be in the table, so a struct
// has to be declared before it is used, exactly as in C.
// P1 common: g_structs -> src/common/ast.h + src/common/ast.cpp
// P1 common: g_structIndex -> src/common/ast.h + src/common/ast.cpp
// P1 common: structOf -> src/common/ast.h
// v0.23.61-dev: the enum tables, mirroring the struct tables.
// P1 common: g_enums -> src/common/ast.h + src/common/ast.cpp
// P1 common: g_enumIndex -> src/common/ast.h + src/common/ast.cpp
// Enumerator name -> folded value. Populated during parsing so primary() can
// fold `Red` to its integer at the very first reference.
// P1 common: g_enumConsts -> src/common/ast.h + src/common/ast.cpp
// P1 common: enumOf -> src/common/ast.h
// P1 common: enumNameOf -> src/common/ast.h
// v0.23.67-dev: a type alias, `type P = ptr<Point>;`. There is no Ty::Alias —
// an alias is *expanded* at the moment its name is read by parseType, so every
// later pass (layout, Sema, codegen) sees the type it stands for and none of
// them learns that a name was ever involved. That is the whole design: a Ty is
// a (kind, index) pair with no room for a spelling, and giving it one would
// mean teaching ~40 call sites to see through a name. The one thing a Ty cannot
// carry is a *function* signature, which rides beside one in a parallel record
// (as it does beside a ptr binding), so an alias to `fn(...) -> ...` keeps the
// signature here and hands it back at every use.
// P1 common: TypeAlias -> src/common/ast.h
// P1 common: g_typeAlias -> src/common/ast.h + src/common/ast.cpp
// The type an alias name stands for, or null when the name is not one.
// P1 common: typeAliasOf -> src/common/ast.h
// Width in bytes of one value of this type as it sits in memory.
// P1 common: tySize -> src/common/ast.h
// Alignment in bytes. Structs carry their own; every scalar is naturally
// aligned. This is the number AAPCS64 rounds a field offset up to.
// P1 common: tyAlign -> src/common/ast.h
// P1 common: tyIsStruct -> src/common/ast.h
// v0.23.77-dev: the floating-point family, one query for every rule that treats
// f32 and f64 together (same-type-only arithmetic, the FP register bank).
// P1 common: tyIsFloat -> src/common/ast.h
// A `ptr<S>`: still a 64-bit address with the ordinary pointer ABI, but field
// accesses through it know which struct they are reading.
// P1 common: tyIsPtrToStruct -> src/common/ast.h
// v0.23.34-dev: a pointer that names the element type it strides over
// (`&arr`, an array parameter's decayed form).  Distinct from `ptr<S>` (which
// sets sid).  An untyped `ptr` has ew < 0 and is not one.  Defined after
// tySize because the width is the element's, measured the same way every
// other width in the file is.
// P1 common: tyIsPtrToElem -> src/common/ast.h
// P1 common: ptrElemType -> src/common/ast.h
// P1 common: tyPtrToElem -> src/common/ast.h
// v0.23.57-dev: the element type a pointer strides over for `p[i]` and
// `p - q` — the same one emitElemAddr chooses (its `pe`). A typed pointer
// (`ptr<T>` or `ptr<S>`) names its element; an untyped `ptr` keeps the
// one-i32 stride every untyped pointer has always used so that `p - q` agrees
// with `p[i]` on the same base. Returns the element type, never the pointer.
// P1 common: ptrStrideType -> src/common/ast.h
// v0.23.35-dev: the product of a dimension list. Empty means "one element"
// (a scalar type spelling), so the same helper serves sizeof's byte count and
// len's element count.
// P1 common: dimsProduct -> src/common/ast.h
// optional array dimensions: `sizeof(i32[4])` = tySize(i32) * 4. The scalar /
// struct / ptr variants all collapse to tySize through this same path.
// P1 common: sizeofTypeValue -> src/common/ast.h
// The byte stride `p[i]` applies: the element width when known, else the
// legacy one-i32 stride every untyped `ptr` has always used.
// P1 common: ptrElemWidth -> src/common/ast.h
// True for the types that occupy an 8-byte slot and use X registers (and, for
// pointers, the existing 64-bit load/store forms). A struct is not one of
// them: it is copied by address, never materialized in a single register.
// P1 common: tyIs64 -> src/common/ast.h
// I32/U32/U8/U16/I64/U64: arithmetic and comparison operands that are not bool,
// not an address, and not a composite.
// P1 common: tyIsSignedNarrow -> src/common/ast.h
// P1 common: tyNeedsSignExtend64 -> src/common/ast.h
// P1 common: tyIsInteger -> src/common/ast.h
// U32/U8/U16/U64 compare with the unsigned condition codes (LO/LS/HI/HS) and divide
// with UDIV, unlike i32/i64. For a mixed pair the promoted result type decides —
// see opIsUnsigned (v0.23.75-dev, F-07).
// P1 common: tyIsUnsigned -> src/common/ast.h
// v0.23.28-dev: log2(tySize(t)) when the size is a power of two — or -1 when
// it is not. Only a struct reaches the second case: a struct's size is a
// multiple of its alignment, which need not be a power of two
// (`{ i32, i32, i32 }` is 12).
// This replaces the old tyShift, which answered 2 for every type it did not
// name and so could not scale a struct element at all; for every scalar the
// two agree, which is why no pre-existing element address moves.
//
// v0.23.73-dev (F-02): a non-negative answer does NOT mean the value can be
// fed to UXTW's imm3 — that field is three bits and the extension is only
// defined for sh = 0..4. emitScaledAdd owns that check; the other caller here
// (pointer difference) uses ASR #sh, whose imm6 has no such limit, so sh>=5
// remains valid on that path.
// P1 common: elemShiftOf -> src/common/ast.h
// P1 common: tyName -> src/common/ast.h
// A type name for diagnostics: `ptr` for a plain address, `ptr<S>` for one
// that knows what it points at. tyName cannot tell them apart, because the
// pointer path is deliberately identical for both.
// P1 common: tyNameFull -> src/common/ast.h
// Give every field its offset and the struct its size and alignment.
//
// A field starts at the next offset that is a multiple of its own alignment;
// the struct's alignment is the largest of its fields'; the size is the
// final offset rounded up to that alignment. This is the AAPCS64 (and C)
// layout, and because a nested struct contributes its own alignment and size,
// one pass over the fields in declaration order computes it.
//
// The table is consulted through tySize/tyAlign while the struct is being
// built, so the struct must already be in it — which it is: the caller appends
// the (still empty) definition first, then lays it out, so a struct that
// contains itself is rejected rather than recursing forever.
// v0.23.65-dev: the accumulation is 64-bit and the span limit is checked
// *as the fields are placed*, not after. Both changes came out of the same
// finding: a struct of 8192 fields of 512 x 1024 bytes each reaches exactly
// 2^32, which a uint32_t accumulator wraps to **0** — and 0 passes any
// after-the-fact size check, so the compiler accepted a 4 GiB struct,
// reported `sizeof` as 0 and laid every field over whatever the zero-size
// slot happened to sit on. Accumulating in 64 bits removes the wrap;
// checking the limit at the first field that crosses it removes the window in
// which a nonsense size is held at all, and names the field that crossed.
// v0.23.83-dev (limits batch 1): the 1024-byte cap that used to sit beside
// this guard is gone — a struct is now as large as its fields make it. What
// remains is the structural limit: `f.offset` is a uint32_t, so no running
// offset (and no final size) may exceed the 32-bit span. The field-address
// sites (emitStructAddr, emitStructStore) and the copy loop (emitStructCopy)
// handle large offsets with base-register addressing instead of a single
// immediate, so a struct past 4 KiB still lays out, passes and returns
// correctly; only a field offset that cannot be a uint32_t is refused.
// P1 common: layoutStruct -> src/common/ast.h + src/common/ast.cpp
// P1 common: kTypeExpected -> src/common/ast.h
// P1 common: Expr -> src/common/ast.h
// P1 common: using E -> src/common/ast.h
// v0.23.63-dev: an enum is an i32 underneath, so every value that becomes one
// — an explicit `= value`, an auto-increment, or a constant assigned into an
// enum slot — has to sit in i32's signed range. One predicate, because three
// places ask the same question and each of them used to answer "yes".
// P1 common: enumValueFits -> src/common/ast.h

// Does a folded constant initializer fit in `t`? Used where the value is known
// at compile time, so a silent truncation would be a bug in the program rather
// than a wrapping operation.
//
// `folded` is the signed result of constantInteger, which sign-extends a
// literal: `4000000000` folds to -294967296 although a u32 slot holds it
// exactly. A bare literal is therefore accepted for every 32-bit-and-wider
// type and only checked for the narrow ones. i32 keeps its historical
// behaviour (the low 32 bits are stored) so no existing program changes.
//
// v0.23.48-dev: the i64 upper bound moved here from primary(), which used to
// reject any literal past 2^63-1 outright. With u64 in the language the parser
// accepts the full unsigned range, and the declaration site is where a too-wide
// value is caught — `let x: i64 = 9223372036854775808;` reports the slot it was
// meant for instead of the token it was written at.
// P1 common: initializerFits -> src/common/ast.h + src/common/ast.cpp
// v0.23.49-dev: the range a switch case value must sit in for the subject's
// type — the same table initializerFits applies to a slot's initializer, and
// for the same reason: the case value is loaded into the subject's width
// before the comparison, so a value outside the range would silently compare
// against its own truncation. i32 is the one entry that differs from a let
// initializer's (which truncates): a case label is chosen by value, so a
// label that does not fit the subject is refused instead of folded away.
// P1 common: caseValueFits -> src/common/ast.h
// v0.23.77-dev (audit A-06b): the value a folded constant really has, read at
// the type the expression itself names. constantInteger() and foldConst() fold
// in i64, so a u32 expression's wrap never happens there: `4294967295u + 1u`
// folds to 4294967296 and a u32 slot then refused it ("local initializer does
// not fit in u32"), while the 32-bit ADD the compiler emits stores 0. Both
// operands are u32, so the wrap is the language's own rule (an unsigned-width
// operation wraps modulo its width) and the fit check must see the value the
// program will store. i32 and i64 keep their historical i64 folding — the
// overflow errors are pinned by operator-checks.sh — and u64 wraps through
// foldConst()'s u64Target. A u32 cast already folds by castConstValue(), which
// is why `u32(4294967295u + 1u)` was the workaround before this helper.
// P1 common: foldAtExprType -> src/common/ast.h
// The promotion rule is defined with the type helpers further down; the parser
// needs it early, for the constant-expression type below.
// P1 common: promoteInt fwd decl (superseded by inline def) -> src/common/ast.h (superseded)
// v0.23.77-dev (audit A-06b): the type a *constant* expression has, computed
// before Sema exists. Global initializers are folded inside the parser, where
// exprType() is not available, and the shapes a constant can take are few, so
// the same answer is derived here. Only the u32 answer is consumed today (by
// the global fold's wrap), and an unrecognised shape answers i32 — the same
// default exprType gives a literal.
// P1 common: constExprType -> src/common/ast.h
// P1 common: Stmt -> src/common/ast.h
// P1 common: Global -> src/common/ast.h
// P1 common: Function -> src/common/ast.h
// Declared here so the parser can fold a struct literal's field values;
// defined below, next to the other shared helpers.
// P1 common: constantInteger -> src/common/ast.h + src/common/ast.cpp
// The struct a `.field` reads through: a struct value, or the struct a ptr<S>
// points at. An untyped ptr has no layout to index into. One definition,
// shared by the semantic pass and codegen, so the two cannot disagree about
// which fields exist.
// P1 common: structBaseId -> src/common/ast.h
// The field itself, or null when the name is not one of the struct's.
// P1 common: structFieldOf -> src/common/ast.h
// v0.23.29-dev: a struct literal (`S { … }`) supplies one value per field, so
// it cannot set an array field (which needs N values) or any array field
// nested inside a struct field. Such a struct is populated at runtime instead.
// P1 common: structHasArrayField -> src/common/ast.h
// An lvalue — something whose address can be taken: a variable, an array
// element, a field of one, or a dereferenced pointer. A call result or an
// arithmetic result is not. v0.23.28-dev adds the element, which is what makes
// `&a[i]` a `ptr<S>` for a struct array — and which lets a composite argument
// be passed by address rather than copied, exactly as `&s` already did.
// P1 common: isLValue -> src/common/ast.h
// v0.23.29-dev: if `field` is a Field node whose field is a fixed-length array
// field (len > 0), return that field; otherwise nullptr. This is how every
// Index site tells a struct array field element access `s.xs[i]` apart from a
// plain scalar/struct field access and from a named-array Index, whose base is
// the index expression rather than a Field node, so it never lands here as a
// Field. `base` is the type of `field`'s OWN base (field.a) — the struct the
// array field is read from — computed by the caller as exprType or typeOf,
// since this is a free function both Sema and Codegen can call. The first line
// short-circuits on `field.k != Field`, so an unused `base` is never read.
// P1 common: arrayFieldOf -> src/common/ast.h
// Where a relative path written inside a source file resolves: the file's own
// directory by default, or the directory one of these flags names. Build-wide
// rather than threaded through every signature between main() and the parser,
// so that the top-level source and every file it includes resolve by the same
// rule — the same reasoning that made the source cache a global.
// P1 common: SrcPathOpts -> src/common/ast.h
// P1 common: g_srcPathOpts -> src/common/ast.h + src/common/ast.cpp
// ---------------------------------------------------------------------------
// `include` — v0.23.13-dev (P3.4)
//
// One translation unit's view of which files it has already pulled in. It is
// shared by the parser and every sub-parser it spawns, which is the whole point:
// a file that includes itself, directly or through a chain, is only detectable
// if the *stack* outlives the sub-parser that is part-way through it. Including
// the same file twice is not an error — it is a no-op, the same rule @embed
// uses for "the same file embedded twice is embedded once".
// ---------------------------------------------------------------------------
// P1 common: IncludeState -> src/common/ast.h
// v0.23.48-dev: the value of a cast applied to a folded integer constant: the
// operand's bits narrowed to the target width, then read back with the
// target's signedness. u8/u16/u32 take the zero-extended view, i32 the
// sign-extended one, i64/u64 keep every bit — exactly what the four
// normalization instructions gen(Cast) emits do at run time, so the compile
// time and run time answers cannot drift apart.
// P1 common: castConstValue -> src/common/ast.h
// v0.23.77-dev: what a build read. `include` and `@embed` record the resolved
// path and a content hash here, so `aster deps` can print a make rule and
// `aster build` can tell that nothing going into an object changed. Content,
// not mtime: a fresh checkout or a `cp -p` keeps the bytes and still rebuilds.
// P1 common: g_buildDeps -> src/common/common.h + src/common/common.cpp

// Phase 2 (decl-level invalidation, incremental-design §4.2/§4.3): the
// (struct/class, field) pairs one TU's lowering touched, as "Type.field"
// with the canonical field name (the one the lowered Field node carries,
// so a `string_view` data/len access records 数据/长度 like the
// declaration). Recorded only at the user-visible Member branch of
// cnExpressionToAster — reads and writes both flow through it; static
// fields take the global-symbol path instead, and vtable/closure/
// adapter fields belong to generated types, not user declarations.
// cachedCnProjectObject clears this before each TU's lowering and takes
// the snapshot after, exactly like g_buildDeps.
// P1 common: g_cnEmittedFieldAccesses -> src/common/common.h + src/common/common.cpp

// v0.23.84-dev (limits batch 2): the frame and array ceilings the second
// limits batch establishes. A function's frame is 8192 bytes by default and
// grows past it only for a function with large local arrays: the historical
// tail (spill, call grid, struct scratch, return address) stays where it
// was, the arrays live above it, and the return address moves to the new
// top. The 32768 cap is the return-address immediate — STR/LDR X30,
// [SP, #off] scales its imm12 by 8, so frame-8 tops out at 32760. The
// high-array budget is what is left above the historical frame once the
// return address has its 8 bytes: 32768 - 8192 - 8 = 24568. A single local
// array may use at most that many bytes, which is why its element cap is
// byte-derived (24568/sizeof(T): 6142 for i32, 3071 for i64, 24568 for u8).
// Parameters and struct fields cost no frame, so they share the
// non-frame cap the globals already use (4194304 elements): the only thing
// it guards is the dims product staying in 32 bits. v0.23.85-dev (limits
// batch 3): raised from 1048576 so the bootstrap's enlarged 4 MiB source
// buffers (u8[4194304] globals in bootstrap/aster.ast) can compile at all
// under this host; a 4 MiB-element u8 array is 4 MiB of .bss.
// P1 common: kMax*Bytes/Elements -> src/common/ast.h
// One local array's element cap, from its byte size (see above).
// P1 common: localArrayElemLimit -> src/common/ast.h

// P1 common: constantInteger (definition) -> src/common/ast.cpp
// P1 sema: constant folding helpers -> src/sema/sema.h + src/sema/sema.cpp
// P1 backend-aarch64: comparisonCond/gatSymbol/gatTlsSymbol/kRelTlsOff/kRelTlsTprel/
// kTlsBlockAlign/DebugVar/Codegen -> src/backend-aarch64/codegen.h; Ehdr/Phdr/Shdr/
// Sym/OutSym/CompiledFunction/kInitSymbol/exprYieldsPtr -> src/backend-aarch64/linker.h
// + linker.cpp.
// P1 sema: Sema -> src/sema/sema.h

std::vector<CompiledFunction> compileProgram(const std::vector<Function>& functions,std::vector<Global>& globals,bool sharedObject=false,bool chainTail=true,bool boundsCheck=false,bool debugLine=false,bool compactFrames=false){
    std::map<std::string,size_t> arities;for(const auto& f:functions)arities[f.name]=f.params.size();
    std::set<std::string> globalNames,externGlobals,externFunctions,arrayGlobals,pointerFunctions,pointerReturnFunctions;
    std::set<std::string> boolGlobals,boolReturnFunctions;
    // v0.23.67-dev: the file-scope `const` bindings, for Sema to refuse a store to.
    std::set<std::string> constGlobals;
    for(const auto& g:globals)if(g.isConst)constGlobals.insert(g.name);
    std::map<std::string,std::vector<bool>> functionParamPointers,functionParamBools;
    std::map<std::string,uint32_t> arrayLengths;
    std::map<std::string,std::vector<uint32_t>> arrayDims;
    for(const auto& f:functions){functionParamPointers[f.name]=f.paramPtr;functionParamBools[f.name]=f.paramBool;if(f.returnPtr||std::find(f.paramPtr.begin(),f.paramPtr.end(),true)!=f.paramPtr.end())pointerFunctions.insert(f.name);if(f.returnPtr)pointerReturnFunctions.insert(f.name);if(f.returnBool)boolReturnFunctions.insert(f.name);}
    // v0.23.21-dev: `load_ptr` yields a ptr, and the intrinsic check lives in
    // exprYieldsPtr's Call case — a free function that cannot see the function
    // table. Registering the name here instead makes the shadow work for free:
    // a program that defines its own `load_ptr` (which shadows the intrinsic
    // everywhere else — see the Call cases in checkCall and gen) simply does
    // not get the name inserted, and the special case disappears with it.
    if(!arities.count("load_ptr"))pointerReturnFunctions.insert("load_ptr");
    for(const auto& g:globals){globalNames.insert(g.name);if(g.external)externGlobals.insert(g.name);if(g.isBool)boolGlobals.insert(g.name);if(g.isArray){arrayGlobals.insert(g.name);arrayLengths[g.name]=g.dims[0];arrayDims[g.name]=g.dims;}}
    // v0.23.2-dev (P3.2): the type facts the code generator needs to pick load/store
    // widths and comparison condition codes. They come straight from the parsed
    // declarations, so every consumer (slot, global, parameter, return) agrees.
    std::map<std::string,Ty> globalTypeMap,returnTypeMap;
    std::map<std::string,std::vector<Ty>> argTypeMap;
    for(const auto& g:globals)globalTypeMap[g.name]=g.ty;
    for(const auto& f:functions){returnTypeMap[f.name]=f.retType;argTypeMap[f.name]=f.paramTypes;}
    // v0.23.37-dev: the signature of every fn-pointer global, collected once
    // and shared by Sema and every Codegen instance.
    std::map<std::string,FuncSig> globalFuncSigMap;
    for(const auto& g:globals)if(g.isFunc)globalFuncSigMap[g.name]=g.funcSig;
    // v0.23.82-dev [fv]: the signature each fn-pointer global's fn type
    // returns, collected beside globalFuncSigMap and shared by Sema the same
    // way (locals/parameters carry theirs on the Binding instead).
    std::map<std::string,FuncSig> globalReturnFuncSigMap;
    for(const auto& g:globals)if(g.returnIsFunc)globalReturnFuncSigMap[g.name]=g.returnFuncSig;
    // v0.23.51-dev: the thread-local globals, threaded into every Codegen so a
    // global address can be emitted as a TPIDR_EL0-relative access.
    std::set<std::string> tlsGlobalNames;for(const auto& g:globals)if(g.tls)tlsGlobalNames.insert(g.name);
    // v0.23.38-dev: the function type each function returns (by name), and the
    // one each of its parameters asks for (by name and position). Collected
    // once here, beside the maps they parallel, and shared by every check.
    std::map<std::string,FuncSig> returnFuncSigMap;
    // v0.23.82-dev [c10]: one level further — the signature of the fn value
    // the returned fn itself returns, by function name. Collected beside
    // the first-order map and handed to sema the same way.
    std::map<std::string,FuncSig> returnReturnFuncSigMap;
    std::map<std::string,std::vector<ParamSig>> paramFuncSigMap;
    for(const auto& f:functions){
        if(f.returnIsFunc)returnFuncSigMap[f.name]=f.returnFuncSig;
        if(f.returnReturnIsFunc)returnReturnFuncSigMap[f.name]=f.returnReturnFuncSig;
        std::vector<ParamSig> ps(f.params.size());
        for(size_t i=0;i<f.params.size();++i)
            if(i<f.paramIsFunc.size()&&f.paramIsFunc[i]){
                ps[i].isFunc=true;
                ps[i].sig=i<f.paramFuncSig.size()?f.paramFuncSig[i]:FuncSig();
            }
        paramFuncSigMap[f.name]=std::move(ps);
    }
    for(const auto& f:functions)if(f.external)externFunctions.insert(f.name);
    bool needInit=false;for(const auto& g:globals)if(!g.external&&g.runtimeInit)needInit=true;
    if(needInit&&chainTail)arities[kInitNextSymbol]=0;
    std::vector<const Function*> order;
    if(sharedObject){for(const auto& f:functions)if(!f.external)order.push_back(&f);}
    else{for(const auto& f:functions)if(!f.external&&f.name=="main")order.push_back(&f);for(const auto& f:functions)if(!f.external&&f.name!="main")order.push_back(&f);}
    // P3.1: type-check every emitted function first, in its own pass. Codegen
    // still carries its own checks, so this pass can only report a type error
    // earlier — never accept something codegen would have rejected.
    Sema sema{arities,globalNames,externFunctions,arrayGlobals,boolGlobals,constGlobals,pointerReturnFunctions,boolReturnFunctions,
              functionParamPointers,functionParamBools,arrayLengths,arrayDims,globalTypeMap,argTypeMap,returnTypeMap,globalFuncSigMap,
              globalReturnFuncSigMap,
              returnFuncSigMap,returnReturnFuncSigMap,paramFuncSigMap};
    std::vector<CompiledFunction> out;out.reserve(order.size()+1);
    for(const Function* f:order){
        // Sema 报错归属（§3 清单 8）：逐函数把诊断文件置为该函数的源文件；
        // 正常返回后恢复旧值，抛错时不恢复（sticky-on-throw：渲染发生在
        // 完全 unwind 之后，读的就是这里留下的文件）。空 sourceFile 时
        // 不置位，走现有 g_srcFile 回退。
        const std::string prevDiagFile = g_diagFile;
        const std::vector<std::string>* prevDiagLines = g_diagLinesPtr;
        if (!f->sourceFile.empty()) cnSetDiagnosticFile(f->sourceFile);
        try {
        sema.check(*f);
        Codegen cg(f->name,arities,globalNames,externGlobals,externFunctions,arrayGlobals,pointerFunctions,pointerReturnFunctions,functionParamPointers,boolGlobals,boolReturnFunctions,functionParamBools,arrayLengths,arrayDims,globalTypeMap,argTypeMap,returnTypeMap,globalFuncSigMap,tlsGlobalNames,sharedObject,needInit&&f->name=="main",kInitSymbol,boundsCheck,debugLine,compactFrames);
        CompiledFunction cf;cf.name=f->name;cf.code=cg.run(*f);cf.relocs=std::move(cg.relocations);cf.lineRows=std::move(cg.lineRows);cf.debugVars=std::move(cg.debugVars);cf.frameBytes=cg.frameBytesUsed;cf.frameWords=cg.frameWordsUsed;
        cf.preservesRa=!cg.isMain;out.push_back(std::move(cf));
        } catch (...) {
            throw;  // 不恢复：见上
        }
        g_diagFile = prevDiagFile;
        g_diagLinesPtr = prevDiagLines;}
    if(needInit){
        // Synthetic initializer: assignments in source declaration order, followed by a chained
        // call to the next object's initializer (link order) or a plain return for shared objects.
        Function init;init.name=kInitSymbol;init.external=false;
        for(auto& g:globals)if(!g.external&&g.runtimeInit){
            // A ptr global may be initialized with a pointer: the synthetic
            // initializer stores one exactly as any other function would. The
            // check is here for the other widths, where an address would be
            // silently truncated to its low 32 bits — and for a ptr global it
            // used to also fire, which is why `let g: ptr = "text";` was
            // rejected while the same statement inside a function worked.
            if(g.ty!=Ty::Ptr&&g.initExpr&&exprYieldsPtr(*g.initExpr,pointerReturnFunctions,arrayGlobals))
                throw Error("type mismatch initializing global '"+g.name+"': expected "+tyNameFull(g.ty)+", got ptr");
            // v0.23.82-dev [x1]: a fn-pointer global is initialized by
            // signature, not merely by "both sides are eight bytes of
            // address" — the same check a `let` initializer gets in Sema
            // (v0.23.38-dev). The synthetic initializer's Assign would
            // otherwise sail through Sema's Assign case, which has no
            // checkPtrSig call: `let g: fn(i32): i32 = inc2;` built and
            // ran. Reuse Sema's helper here, at the one place that only
            // ever sees global initializers, so a hand-written assignment
            // to the same global keeps today's behaviour. A value with no
            // known signature (the null constant, a closure literal) is
            // unchecked, as at `let`.
            if (g.isFunc && g.initExpr)
                sema.checkPtrSig(&g.funcSig, *g.initExpr,
                                 "type mismatch initializing global '"+g.name+"'");
            // v0.23.82-dev [fv-init] (A): and one order deeper — when the
            // global's fn type itself returns a fn, the initializer's R
            // has to match the global's return signature too.
            if (g.isFunc && g.returnIsFunc && g.initExpr)
                sema.checkReturnPtrSig(&g.returnFuncSig, *g.initExpr,
                                 "type mismatch initializing global '"+g.name+"'");
            if (!g.runtimeInitStatements.empty()) {
                for (auto& statement : g.runtimeInitStatements)
                    init.body.push_back(std::move(statement));
                g.runtimeInitStatements.clear();
            } else {
                Stmt st(Stmt::Assign);st.name=g.name;st.expr=std::move(g.initExpr);
                init.body.push_back(std::move(st));
            }
            g.runtimeInit=false;}
        Stmt r(Stmt::Return);
        if(chainTail){E c(new Expr(Expr::Call));c->name=kInitNextSymbol;r.expr=std::move(c);}
        else r.expr=E(new Expr(Expr::Num,0));
        init.body.push_back(std::move(r));
        sema.check(init);   // the synthetic initializer is type-checked too
        Codegen cg(init.name,arities,globalNames,externGlobals,externFunctions,arrayGlobals,pointerFunctions,pointerReturnFunctions,functionParamPointers,boolGlobals,boolReturnFunctions,functionParamBools,arrayLengths,arrayDims,globalTypeMap,argTypeMap,returnTypeMap,globalFuncSigMap,tlsGlobalNames,sharedObject,false,kInitSymbol,boundsCheck,debugLine,compactFrames);
        CompiledFunction cf;cf.name=init.name;cf.code=cg.run(init);cf.relocs=std::move(cg.relocations);cf.lineRows=std::move(cg.lineRows);cf.debugVars=std::move(cg.debugVars);cf.frameBytes=cg.frameBytesUsed;cf.frameWords=cg.frameWordsUsed;
        cf.preservesRa=!cg.isMain;
        out.push_back(std::move(cf));
    }
    return out;
}
// P1 backend-aarch64: ObjectLayout/layoutObject/debug blobs/writeObject/parseObject/
// resolveRelocations/writeSharedObject/writeSharedObjectDyn/linkSharedObjects/linkObjects
// -> src/backend-aarch64/linker.h + linker.cpp.
}
#if ASTER_CN_FRONTEND_AVAILABLE
static void writeFormattedSourceAtomic(const std::string& path, const std::string& data) {
    struct stat info;
    if (::lstat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode))
        throw Error("cannot format-write a non-regular source file: " + path);
    std::string tmpl = path + ".tmp.XXXXXX";
    std::vector<char> name(tmpl.begin(), tmpl.end()); name.push_back('\0');
    const int fd = ::mkstemp(name.data());
    if (fd < 0)
        throw Error("cannot create a temporary file next to " + path + ": " + std::strerror(errno));
    const std::string tmp(name.data());
    bool ok = ::fchmod(fd, info.st_mode & 07777) == 0;
    int saved = ok ? 0 : errno;
    size_t off = 0;
    while (ok && off < data.size()) {
        const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0) { if (errno == EINTR) continue; ok = false; saved = errno; break; }
        if (n == 0) { ok = false; saved = EIO; break; }
        off += static_cast<size_t>(n);
    }
    if (ok && ::fsync(fd) != 0) { ok = false; saved = errno; }
    if (::close(fd) != 0 && ok) { ok = false; saved = errno; }
    if (!ok) {
        ::unlink(tmp.c_str());
        throw Error("cannot write " + tmp + ": " + std::strerror(saved));
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        saved = errno; ::unlink(tmp.c_str());
        throw Error("cannot move " + tmp + " into place: " + std::strerror(saved));
    }
    const std::string dir = dirNameOf(path);
    const int dfd = ::open(dir.empty() ? "." : dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
}
#endif

// The build-so pipeline, factored out of main() so that build-apk can compile a
// .ast source straight into an APK. Compilation/linking and packaging/signing
// stay separate concerns (and the .so stays a first-class, inspectable
// artifact); this only removes the manual two-command dance for the common
// "source -> installable APK" case.
static int buildSoFromSource(const std::string& src, const std::string& output,
                             const std::string& soname, const std::vector<std::string>& needed,
                             bool boundsCheck=false,
                             bool debugLine=false, const std::string& sourcePath="",
                             // v0.23.54-dev: page size for the loadable segments (see writeElfBytes
                             // for the Android 16 KB reasoning). Default 4096 keeps bytes identical.
                             uint64_t pageSize=4096,
                             bool compactFrames=false){
    Parser p(src,false,dirNameOf(sourcePath),nullptr,sourcePath);p.parse();
    // v0.23.52-dev: `tls let` is a first-class global in a shared object too —
    // each thread that dlopen's the module gets its own copy out of PT_TLS,
    // reached through a TLSDESC descriptor + loader resolver call
    // (P5 device rounds 1-3: bionic dlopen refuses initial-exec
    // TPREL64, and trad global-dynamic returned a small integer).
    // `extern tls let` still has no meaning here: there is no way to name
    // another module's thread-local through .dynsym, so it stays rejected above.
    for(const auto& g:p.globals)if(g.tls&&g.external)throw Error("an external thread-local (`extern tls let`) is not supported in a shared object: global '"+g.name+"'");
    auto funcs=compileProgram(p.functions,p.globals,true,false,boundsCheck,debugLine,compactFrames);
    if(funcs.empty())throw Error("shared object must define at least one function");
    ObjectLayout L=layoutObject(funcs,p.globals);
    std::vector<uint8_t> text=instructionBytes(L.ins);
    std::vector<LinkPending> pending;std::vector<SoExport> exports;
    for(const auto& f:funcs){auto it=L.functions.find(f.name);uint64_t at=it->second.first;
        for(const auto& r:f.relocs)pending.push_back({at+r.offset,r.symbol,0,r.type});
        exports.push_back({f.name,it->second.first,it->second.second});}
    int64_t initOffset=-1;auto initIt=L.functions.find(kInitSymbol);if(initIt!=L.functions.end())initOffset=(int64_t)initIt->second.first;
    // Split the still-undefined references into functions (PLT) and objects (GOT).
    SoDynSpec spec;spec.soname=soname;spec.needed=needed;spec.exports=exports;spec.globals=L.globals;
    spec.data=L.data;spec.dataRelocs=L.dataRelocs;spec.rodata=L.rodata;spec.bssSize=L.bssSize;spec.initOffset=initOffset;
    spec.rodataAlign=L.rodataAlign;
    // v0.23.52-dev: the thread-local block, handed to the writer the same way a
    // link-so does — .tdata bytes plus the size of the .tbss tail behind them.
    spec.tls=L.tls;spec.tbssSize=L.tbssSize;spec.tlsAlign=L.tlsAlign;
    std::set<std::string> defFuncs,defObjs,ifSeen,ioSeen,funcAddrSeen;
    for(const auto& e:exports)defFuncs.insert(e.name);
    for(const auto& g:L.globals)defObjs.insert(g.name);
    for(const auto& r:pending){
        if(r.type==Codegen::kRelCall26){
            if(r.symbol==kInitNextSymbol||defFuncs.count(r.symbol))continue;
            // v0.23.81-dev (ELF-P2-2): same kind-conflict guard as link-so —
            // a call to a name defined as data must never become an UND FUNC
            // import duplicating a defined OBJECT .dynsym entry.
            if(defObjs.count(r.symbol))throw Error("symbol '"+r.symbol+"' is defined as a global but called as a function");
            if(ifSeen.insert(r.symbol).second)spec.importFuncs.push_back(r.symbol);
        } else {
            if(r.symbol.compare(0,12,"__aster_gat_")!=0)throw Error("internal error: unexpected shared-object relocation symbol: "+r.symbol);
            const std::string src=r.symbol.substr(12);
            // v0.23.52-dev: a thread-local's slot is the GAT of `__aster_tls_<name>`;
            // the global itself is defined under its source name, so the prefix is
            // stripped before the definition is looked up.
            const std::string base=(src.compare(0,12,"__aster_tls_")==0)?src.substr(12):src;
            if(defObjs.count(base))continue;
            if(defFuncs.count(base)){ if(funcAddrSeen.insert(base).second) spec.funcAddrRefs.push_back(base); continue; }
            if(ioSeen.insert(base).second)spec.importObjects.push_back(base);
        }
    }
    // Auto-emit DT_NEEDED for extern NDK/system imports so the on-device
    // linker can resolve PLT/GOT stubs at dlopen() time. This is what keeps
    // a NativeActivity APK from crashing on launch ("cannot locate symbol").
    // User-supplied --needed entries are preserved and de-duplicated.
    // -g: one line program for the whole library. A shared object has no fixed
    // load address, but that is exactly what a line table stores anyway: the
    // addresses are offsets in the image and the debugger adds the slide.
    DebugLineBlob dl;
    if(debugLine){
        const size_t sl=sourcePath.find_last_of('/');
        dl=encodeDebugLine(L.lineRows,L.ins.size()*4,sl==std::string::npos?std::string():sourcePath.substr(0,sl),baseNameOf(sourcePath));
    }
    spec.debugLine=dl.bytes;
    for(uint64_t site:dl.patchSites)dbgPatchAddress(spec.debugLine,site,pageSize);
    // v0.23.32-dev: the same unit's names and types. Its addresses are left as
    // placeholders: a shared object's segment addresses are decided inside
    // writeSharedObjectDyn, which is where the patches are resolved.
    DebugInfoBlob di;
    if(debugLine){
        const size_t sl=sourcePath.find_last_of('/');
        di=encodeDebugInfo(L,funcs,p.functions,p.globals,sl==std::string::npos?std::string():sourcePath.substr(0,sl),baseNameOf(sourcePath));
    }
    spec.debugInfo=di.bytes;spec.debugAbbrev=di.abbrev;spec.debugInfoPatches=di.patches;
    // v0.23.33-dev: and the unit's unwind table. Its FDEs stay placeholders for
    // the same reason — a displacement is written against the section's own
    // address, which only the writer knows.
    EhFrameBlob ef;
    if(debugLine)ef=encodeEhFrame(L,funcs);
    spec.ehFrame=ef.bytes;spec.ehFramePatches=ef.patches;spec.ehFrameFdes=ehFrameFdeList(ef);
    // P5c: a data-relocation target not defined here is an object import.
    for(const auto& r:L.dataRelocs){
        if(defFuncs.count(r.symbol)||defObjs.count(r.symbol))continue;
        if(ioSeen.insert(r.symbol).second)spec.importObjects.push_back(r.symbol);
    }
    {
        std::set<std::string> have(spec.needed.begin(), spec.needed.end());
        auto addNeeded=[&](const std::string& lib){ if(have.insert(lib).second) spec.needed.push_back(lib); };
        for (const auto& s : spec.importFuncs) addNeeded(ndkLibraryFor(s));
        for (const auto& s : spec.importObjects) addNeeded(ndkLibraryFor(s));
    }
    const bool dynamic=!spec.importFuncs.empty()||!spec.importObjects.empty()||!spec.needed.empty()||!soname.empty()||!spec.rodata.empty();
    if(dynamic){
        if(spec.soname.empty())spec.soname=baseNameOf(output);
        writeSharedObjectDyn(output,text,pending,spec,pageSize);
        std::cout<<"Aster v"<<kVersion<<": emitted AArch64 ELF64 ET_DYN shared object ("<<L.ins.size()<<" instructions, "<<exports.size()<<" exported functions, "
            <<L.globals.size()<<" globals, "<<spec.importFuncs.size()<<" PLT imports, "<<spec.importObjects.size()<<" GOT imports, SONAME "<<spec.soname<<"): "<<output<<"\n";
    } else {
        writeSharedObject(output,text,pending,exports,L.data,L.bssSize,L.globals,initOffset,dl,di,
                          ef.bytes,ef.patches,ehFrameFdeList(ef),
                          // v0.23.52-dev: the thread-local block, same as the
                          // dynamic writer gets.
                          L.tls,L.tbssSize,pageSize,L.tlsAlign,L.dataRelocs);
        std::cout<<"Aster v"<<kVersion<<": emitted AArch64 ELF64 ET_DYN shared object ("<<L.ins.size()<<" instructions, "<<exports.size()<<" exported functions, "<<L.globals.size()<<" globals, "<<L.data.size()<<" data bytes, "<<L.bssSize<<" bss bytes): "<<output<<"\n";
    }
    return 0;
}

// P1 cli: parseCliUInt -> src/cli/cli.h + src/cli/cli.cpp (moved verbatim,
// no semantic change; now namespace aster, declared in cli.h).

// v0.23.81-dev (CLI-P2-12): `aster run`/`aster test` used to block forever in
// waitpid(pid,&st,0): a hanging child hung aster too, and a signal arriving
// while waiting made waitpid fail with EINTR instead of resuming the wait.
// waitChildWithTimeout polls with WNOHANG, so EINTR is retried and the wait
// is bounded: on timeout the child gets SIGTERM, then SIGKILL after a
// 5-second grace period if it is still alive, and is always reaped.
// Returns 0 when the child exited (st filled), 1 on timeout (child killed
// and reaped, message already printed), -1 on a waitpid error.
static int waitChildWithTimeout(pid_t pid, int& st, long timeoutSec, const char* label) {
    struct timespec start{};
    ::clock_gettime(CLOCK_MONOTONIC, &start);
    auto elapsedMs = [&]() -> long {
        struct timespec now{};
        ::clock_gettime(CLOCK_MONOTONIC, &now);
        return (long)((now.tv_sec - start.tv_sec) * 1000 +
                      (now.tv_nsec - start.tv_nsec) / 1000000);
    };
    auto sleepMs = [](long ms) {
        struct timespec ts{ms / 1000, (ms % 1000) * 1000000};
        while (::nanosleep(&ts, &ts) < 0 && errno == EINTR) { }
    };
    for (;;) {
        const int r = ::waitpid(pid, &st, WNOHANG);
        if (r == pid) return 0;
        if (r < 0) {
            if (errno == EINTR) continue;
            std::cerr << label << ": waitpid failed\n";
            return -1;
        }
        if (timeoutSec > 0 && elapsedMs() >= timeoutSec * 1000) {
            std::cerr << label << ": timed out after " << timeoutSec
                      << "s; terminating the child process\n";
            ::kill(pid, SIGTERM);
            const long graceStart = elapsedMs();
            bool reaped = false;
            while (elapsedMs() - graceStart < 5000) {
                const int g = ::waitpid(pid, &st, WNOHANG);
                if (g == pid) { reaped = true; break; }
                if (g < 0) {
                    if (errno == EINTR) continue;
                    std::cerr << label << ": waitpid failed\n";
                    return -1;
                }
                sleepMs(10);
            }
            if (!reaped) {
                ::kill(pid, SIGKILL);
                while (::waitpid(pid, &st, 0) < 0) {
                    if (errno == EINTR) continue;
                    std::cerr << label << ": waitpid failed\n";
                    return -1;
                }
            }
            return 1;
        }
        sleepMs(10);
    }
}

// v0.23.81-dev (CLI-P2-12): --timeout wins, then $ASTER_RUN_TIMEOUT, then
// 60 seconds. 0 disables the timeout. Returns false (after printing) when
// the configured value is not a decimal integer in 0..86400.
static bool resolveRunTimeout(long cliTimeout, long& out, const char* label) {
    if (cliTimeout >= 0) { out = cliTimeout; return true; }
    const char* env = std::getenv("ASTER_RUN_TIMEOUT");
    if (env && *env) {
        uint64_t v = 0;
        if (!parseCliUInt(env, 86400, v)) {
            std::cerr << label << ": $ASTER_RUN_TIMEOUT must be a decimal integer between 0 and 86400 (got \""
                      << env << "\")\n";
            return false;
        }
        out = (long)v;
        return true;
    }
    out = 60;
    return true;
}


// ---------------------------------------------------------------- project build
// v0.23.77-dev: sha256Hex, the project file and the incremental cache.

// v0.23.77-dev: one source through the project object cache. The key hashes
// the compiler version, the flags (including whether the object is PIC) and the
// source path; the meta records the source's content hash and one line per
// input the compilation read, each with its own hash.
static std::string cachedProjectObject(const std::string& sp,bool pic,bool dbg,bool bc,uint64_t page,
                                       const std::string& cacheDir,int& compiled,int& reused,bool noCache){
    const std::string src=readFile(sp);
    const std::string srcHash=sha256Hex(src);
    const std::string flags=std::string(dbg?"g":"-")+std::string(bc?"b":"-")+(pic?"p":"-")+"|"+std::to_string(page);
    const std::string key=sha256Hex(std::string(kVersion)+"|"+flags+"|"+sp);
    const std::string objPath=cacheDir+"/"+key+".o";
    const std::string metaPath=cacheDir+"/"+key+".meta";
    bool reuse=false;
    if(!noCache&&fileExists(objPath)&&fileExists(metaPath)){
        reuse=readProjectCacheMetaForReuse(metaPath,objPath,flags,sp,srcHash);
    }
    if(!reuse){
        g_buildDeps.clear();
        setSourceCache(sp,src);
        Parser p(src,true,dirNameOf(sp),nullptr,sp);p.parse();
        auto funcs=compileProgram(p.functions,p.globals,pic,true,bc,dbg);
        auto mkDL=[&]()->DebugLineBlob{
            if(!dbg)return DebugLineBlob{};
            ObjectLayout L=layoutObject(funcs,p.globals);
            const size_t sl=sp.find_last_of('/');
            return encodeDebugLine(L.lineRows,L.ins.size()*4,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
        };
        auto mkDI=[&]()->DebugInfoBlob{
            if(!dbg)return DebugInfoBlob{};
            ObjectLayout L=layoutObject(funcs,p.globals);
            const size_t sl=sp.find_last_of('/');
            return encodeDebugInfo(L,funcs,p.functions,p.globals,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
        };
        auto mkEH=[&]()->EhFrameBlob{
            if(!dbg)return EhFrameBlob{};
            ObjectLayout L=layoutObject(funcs,p.globals);
            return encodeEhFrame(L,funcs);
        };
        const std::string tmp=mkTempPath(cacheDir,".aster-tmp");   // v0.23.80-dev (P1-12): unpredictable, O_EXCL-created
        writeObject(tmp,funcs,p.globals,pic,mkDL(),mkDI(),mkEH());
        // v0.23.81-dev (CLI-P2-1): publish the object by renaming the
        // mkstemp-created file into place, and record its sha256 in the meta
        // so reuse can verify it. A meta without an `obj` line is never
        // trusted (see the reuse check above): it recompiles instead.
        const std::string objBytes=readFile(tmp);
        if(std::rename(tmp.c_str(),objPath.c_str())!=0){const int e=errno;std::remove(tmp.c_str());throw Error("cannot move "+tmp+" into place: "+std::strerror(e));}
        writeFileAtomic(metaPath,projectCacheMetaText(flags,sp,srcHash,sha256Hex(objBytes),g_buildDeps),
                        false);  // Step 4: cache meta, not durable (hash-gated reuse).
        g_buildDeps.clear();
        ++compiled;
    } else ++reused;
    return objPath;
}
#if ASTER_CN_FRONTEND_AVAILABLE
// P2: bilingual lowering (Cn* types, g_cn* globals, cn* functions) -> src/ir/ (ir.h / ir_types.h / ir.cpp).
// P2: CnRegistryWriter / CnRegistryReader moved with the chunk into src/ir/ir.cpp (namespace aster).

// ---- Bilingual per-source object cache (design (b)) ----
// One cached object per project source, built from the merged program by
// lowering only that source's declarations (cnProgramToAster, onlySource)
// and adding external stubs for the foreign symbols it references, so the
// objects link exactly like the merged build's single object. The cache
// key/meta format mirrors the mainline project cache (§3 of the design);
// the meta's dep lines are the foreign sources this TU's lowering actually
// consulted, so a body-only edit to a used file recompiles its users.

struct CnPerSourceContext {
    const aster_cn::Program* program = nullptr;  // merged + package-resolved
    // Step 1: the merged program already ran cnPreprocessMergedProgram once
    // (build/test drivers); per-TU lowering then skips D2a + string-literal
    // validation. False for single-shot callers (build-cn-obj), which still
    // preprocess inside cnProgramToAster.
    bool programPreprocessed = false;
    // Package file -> owning TU (first TU in link order importing the
    // file's module; see cnPackageFileOwners). The owner emits the
    // file's declarations and is the only TU that records it as a dep.
    std::map<std::string, std::string> packageFileOwners;
    // P1-3: file-import ownership, canonical imported file -> owning TU
    // (first importer in link order, transitive), mirroring
    // packageFileOwners; the owning TU emits the imported file's
    // declarations and records it as a dep.
    std::map<std::string, std::string> fileImportOwners;
    std::string ownersHash;  // sha256 of the serialised packageFileOwners
    // plus fileImportOwners: which TU owns a package/imported file is a
    // merged-level lowering input (the owning TU emits the definitions), so
    // a TU must recompile when the assignment changes even if its own
    // source did not — without this, a TU cached while another TU owned a
    // package is reused after ownership moves, and the link loses the
    // definitions.
    const std::set<std::string>* packageFiles = nullptr;
    std::set<std::string> forceConstructedClasses;  // class names constructed anywhere
    std::string constructedHash;  // sha256 of the sorted forceConstructedClasses:
    // which classes are constructed is a merged-level lowering input (the
    // defining TU emits the factory only for constructed classes), so a TU
    // must recompile when the set changes even if its own source did not —
    // without this, a TU cached while a class was unconstructed is reused
    // after another TU starts constructing it, and the link loses the
    // factory. Part of the cache key, like langHash.
    // Type/enum-member name -> defining project source (from the parsed
    // programs, where struct/enum provenance still exists).
    std::map<std::string, std::string> typeNameToSource;
    std::string langHash;   // hash of the serialised effective [language] config
    // Registry-sharing step 2: the driver-computed key for this build's
    // merged + preprocessed program (empty = sharing off). cnProgramToAster
    // compares it against the built front's key on every call; a mismatch
    // rebuilds. Never a bare "already built" boolean (R5): a test driver
    // lowering a second program in this process must not reuse the first
    // program's front. The test driver and single-shot callers never set
    // this, so they keep today's per-TU registration.
    std::string registryKey;
    // Language gate (§2.1 (a)): per-file resolved languages for this
    // build (driver table, completed by cnResolvePackageImports with
    // merged file-import/package files). Null = gate off (fail-open).
    // A pointer into the driver-owned table, which outlives the whole
    // build; fork workers inherit the snapshot.
    const std::map<std::string, aster_cn::Language>* sourceLanguages = nullptr;
    std::string keySalt;    // "" for build; the test file path for test links
    std::string cacheDir;
    bool dbg = false, bc = false;
    // C-1: an APK project links the per-source objects into a shared
    // object, so they must be PIC (compileProgram sharedObject=true,
    // writeObject pic=true, no main -> _start aliasing). Part of the
    // cache flags, so an exe object is never reused for an APK build.
    bool sharedObject = false;
    uint64_t page = 4096;
    // v0.23.85-dev (limits batch 3): the nesting caps this TU was compiled
    // with. Part of the cache flags, like dbg/bc/page: an object compiled
    // under one cap must never be reused for a run under another.
    unsigned maxParseDepth = 256, maxLoweringDepth = 2048;
    // Phase 2: declaration-level invalidation. When declEnabled, a TU not in
    // declDirtyTus may reuse its object even when its source/deps changed on
    // disk, provided the meta's version/flags/object hash still validate and
    // every non-project-source dep line still hash-matches (see
    // readProjectCacheMetaForReuse). declSkipDepFiles holds the canonical
    // paths of project sources (the only dep lines the decl table covers).
    // Null pointers mean "decl invalidation off".
    bool declEnabled = false;
    const std::set<std::string>* declDirtyTus = nullptr;
    const std::set<std::string>* declSkipDepFiles = nullptr;
};

// Package-declaration ownership, per file (design §7.2): the first TU in
// link order that imports the module a package file belongs to emits that
// file's declarations; a file no linked TU imports directly (it was pulled
// in transitively by another package) falls back to the first linked TU
// that imports any package, else the first linked TU. Every loaded package
// file gets exactly one owner, so the definitions are emitted once, and
// only the owner records the file as a dep — a TU that neither imports nor
// references a package recompiles nothing when the package changes. An
// `@import` spelled with a package alias resolves through
// g_cnPackageCanonicalByName, like the canonical spelling.
static std::map<std::string, std::string> cnPackageFileOwners(
    const std::vector<std::pair<std::string, const aster_cn::Program*>>& linkSet) {
    std::map<std::string, std::string> owners;
    auto canonicalOf = [](const std::string& requested) {
        const auto found = g_cnPackageCanonicalByName.find(requested);
        return found == g_cnPackageCanonicalByName.end() ? requested : found->second;
    };
    for (const auto& tu : linkSet) {
        if (!tu.second) continue;
        for (const auto& import : tu.second->imports) {
            const auto files = g_cnPackageFilesByModule.find(canonicalOf(import.moduleName));
            if (files == g_cnPackageFilesByModule.end()) continue;
            for (const auto& file : files->second)
                if (!owners.count(file)) owners[file] = tu.first;
        }
    }
    std::string fallback;
    for (const auto& tu : linkSet) {
        if (tu.second && !tu.second->imports.empty()) { fallback = tu.first; break; }
    }
    if (fallback.empty() && !linkSet.empty()) fallback = linkSet.front().first;
    if (!fallback.empty())
        for (const auto& file : g_cnPackageFilesLoaded)
            if (!owners.count(file)) owners[file] = fallback;
    return owners;
}

// P1-3: file-import ownership, mirroring cnPackageFileOwners. Every file
// in g_cnFileImporters is attributed to the listed TU that (transitively)
// imports it first in link order; the walk climbs the importer chain
// until it reaches a listed source. An imported file that is itself a
// listed source owns itself.
static std::map<std::string, std::string> cnFileImportOwners(
    const std::vector<std::pair<std::string, const aster_cn::Program*>>& linkSet) {
    std::set<std::string> listed;
    for (const auto& tu : linkSet) listed.insert(cnCanonicalPath(tu.first));
    // P1-3 (package file imports): the chain may end at a package file,
    // which is not a listed TU — the package file's owning TU (first TU
    // importing its module) then owns the chain, mirroring
    // cnPackageFileOwners. Without this, a helper imported by a package
    // file has no owner and no TU emits its declarations in per-source
    // builds (see cnOwnsSource), and no TU records it as a dep.
    const std::map<std::string, std::string> packageOwners = cnPackageFileOwners(linkSet);
    std::map<std::string, std::string> owners;
    for (const auto& entry : g_cnFileImporters) {
        std::string file = entry.first;
        std::set<std::string> seen;
        std::string owner;
        while (true) {
            if (listed.count(file)) { owner = file; break; }
            const auto packageOwned = packageOwners.find(file);
            if (packageOwned != packageOwners.end()) { owner = packageOwned->second; break; }
            const auto next = g_cnFileImporters.find(file);
            if (next == g_cnFileImporters.end() || !seen.insert(file).second) break;
            file = next->second;
        }
        if (!owner.empty()) owners[entry.first] = owner;
    }
    return owners;
}

// P1-3: owners hash over both ownership maps (package + file imports).
static std::string cnCombinedOwnersHash(
    const std::map<std::string, std::string>& packageOwners,
    const std::map<std::string, std::string>& fileOwners) {
    std::string text;
    for (const auto& entry : packageOwners) {
        text += entry.first;
        text.push_back('\n');
        text += entry.second;
        text.push_back('\n');
    }
    text += "---\n";
    for (const auto& entry : fileOwners) {
        text += entry.first;
        text.push_back('\n');
        text += entry.second;
        text.push_back('\n');
    }
    return sha256Hex(text);
}

static void cnVisitCnExpression(const aster_cn::Expression& expression,
                                const std::function<void(const aster_cn::Expression&)>& visit);
static void cnVisitCnStatement(const aster_cn::Statement& statement,
                               const std::function<void(const aster_cn::Expression&)>& visit) {
    if (statement.hasExpression) cnVisitCnExpression(statement.expression, visit);
    for (const auto& e : statement.expressions) cnVisitCnExpression(e, visit);
    for (const auto& s : statement.body) cnVisitCnStatement(s, visit);
    for (const auto& e : statement.conditions) cnVisitCnExpression(e, visit);
    for (const auto& values : statement.caseValues)
        for (const auto& e : values) cnVisitCnExpression(e, visit);
    for (const auto& branch : statement.branches)
        for (const auto& s : branch) cnVisitCnStatement(s, visit);
    for (const auto& s : statement.elseBody) cnVisitCnStatement(s, visit);
}
static void cnVisitCnExpression(const aster_cn::Expression& expression,
                                const std::function<void(const aster_cn::Expression&)>& visit) {
    visit(expression);
    for (const auto& child : expression.children) cnVisitCnExpression(child, visit);
    if (expression.closure)
        for (const auto& s : expression.closure->body) cnVisitCnStatement(s, visit);
}
static void cnVisitCnProgramExpressions(const aster_cn::Program& program,
                                        const std::function<void(const aster_cn::Expression&)>& visit) {
    for (const auto& method : program.methods)
        for (const auto& s : method.body) cnVisitCnStatement(s, visit);
    for (const auto& global : program.globals) cnVisitCnStatement(global, visit);
    for (const auto& declaration : program.classes) {
        for (const auto& field : declaration.fields)
            if (field.hasInitializer) cnVisitCnExpression(field.initializer, visit);
        for (const auto& method : declaration.methods)
            for (const auto& s : method.body) cnVisitCnStatement(s, visit);
    }
    for (const auto& declaration : program.structures)
        for (const auto& field : declaration.fields)
            if (field.hasInitializer) cnVisitCnExpression(field.initializer, visit);
    for (const auto& declaration : program.enums)
        for (const auto& member : declaration.members)
            if (member.hasExpression) cnVisitCnExpression(member.expression, visit);
}

// Every identifier/type name a source's own declarations mention: the
// over-approximating half of dep tracking (a merely mentioned name counts
// as a use). Resolved against the symbol/type maps by the caller.
static void cnCollectCnProgramNames(const aster_cn::Program& program, std::set<std::string>& out) {
    auto addType = [&](const std::string& typeName) { if (!typeName.empty()) out.insert(typeName); };
    for (const auto& method : program.methods) {
        addType(method.returnType);
        for (const auto& p : method.parameters) addType(p.typeName);
    }
    for (const auto& global : program.globals) addType(global.typeName);
    for (const auto& declaration : program.classes) {
        addType(declaration.baseName);
        for (const auto& field : declaration.fields) addType(field.typeName);
        for (const auto& method : declaration.methods) {
            addType(method.returnType);
            for (const auto& p : method.parameters) addType(p.typeName);
        }
    }
    for (const auto& declaration : program.structures)
        for (const auto& field : declaration.fields) addType(field.typeName);
    for (const auto& declaration : program.interfaceClasses) {
        addType(declaration.baseName);
        for (const auto& method : declaration.methods) {
            addType(method.returnType);
            for (const auto& p : method.parameters) addType(p.typeName);
        }
    }
    cnVisitCnProgramExpressions(program, [&](const aster_cn::Expression& e) {
        if (!e.value.empty()) out.insert(e.value);
        if (e.closure) {
            addType(e.closure->returnType);
            for (const auto& p : e.closure->parameters) addType(p.typeName);
            for (const auto& capture : e.closure->captures) out.insert(capture);
        }
    });
}

// Classes constructed anywhere in the merged program (Call whose first
// child names a class). This is the exact syntactic condition the lowering
// uses to record a construction (cnExpressionToAster), so the defining TU
// of each such class emits its factory/initializer.
static std::set<std::string> cnFindConstructedClasses(const aster_cn::Program& program) {
    std::set<std::string> classNames;
    for (const auto& declaration : program.classes) classNames.insert(declaration.name);
    std::set<std::string> constructed;
    cnVisitCnProgramExpressions(program, [&](const aster_cn::Expression& expression) {
        if (expression.kind != "Call" || expression.children.empty()) return;
        const aster_cn::Expression& first = expression.children.front();
        if ((first.kind == "Identifier" || first.kind == "TypeName") && classNames.count(first.value))
            constructed.insert(first.value);
    });
    return constructed;
}

static void cnCollectEmittedExprRefs(const Expr& expression, std::set<std::string>& symbols,
                                     std::set<std::string>& typeNames) {
    switch (expression.k) {
        case Expr::Call: symbols.insert(expression.name); break;
        case Expr::Var: symbols.insert(expression.name); break;
        case Expr::StructLit: if (!expression.name.empty()) typeNames.insert(expression.name); break;
        case Expr::Cast: case Expr::SizeOf: case Expr::Len:
            if (tyIsStruct(expression.ty)) typeNames.insert(structOf(expression.ty.sid).name);
            break;
        default: break;
    }
    if (expression.a) cnCollectEmittedExprRefs(*expression.a, symbols, typeNames);
    if (expression.b) cnCollectEmittedExprRefs(*expression.b, symbols, typeNames);
    for (const auto& arg : expression.args)
        if (arg) cnCollectEmittedExprRefs(*arg, symbols, typeNames);
}
static void cnCollectEmittedStmtRefs(const Stmt& statement, std::set<std::string>& symbols,
                                     std::set<std::string>& typeNames) {
    if (tyIsStruct(statement.ty)) typeNames.insert(structOf(statement.ty.sid).name);
    switch (statement.k) {
        case Stmt::Assign: case Stmt::FieldAssign: case Stmt::IndexAssign: case Stmt::DerefAssign:
            if (!statement.name.empty()) symbols.insert(statement.name);
            break;
        default: break;
    }
    if (statement.expr) cnCollectEmittedExprRefs(*statement.expr, symbols, typeNames);
    if (statement.idx) cnCollectEmittedExprRefs(*statement.idx, symbols, typeNames);
    for (const auto& s : statement.thenBody) cnCollectEmittedStmtRefs(s, symbols, typeNames);
    for (const auto& s : statement.elseBody) cnCollectEmittedStmtRefs(s, symbols, typeNames);
    for (const auto& s : statement.forInit) cnCollectEmittedStmtRefs(s, symbols, typeNames);
    for (const auto& s : statement.forStep) cnCollectEmittedStmtRefs(s, symbols, typeNames);
    for (const auto& e : statement.caseExprs)
        if (e) cnCollectEmittedExprRefs(*e, symbols, typeNames);
    for (const auto& body : statement.caseBodies)
        for (const auto& s : body) cnCollectEmittedStmtRefs(s, symbols, typeNames);
}
// The exact half of dep tracking: every symbol/type the TU's own lowered
// code references (calls, global reads/writes, struct literals, signature
// types). Combined with the AST name scan, this is what makes a body-only
// edit to a used file recompile its users.
static void cnCollectEmittedReferences(const std::vector<Function>& functions,
                                       const std::vector<Global>& globals,
                                       std::set<std::string>& symbols,
                                       std::set<std::string>& typeNames) {
    for (const auto& function : functions) {
        if (tyIsStruct(function.retType)) typeNames.insert(structOf(function.retType.sid).name);
        for (const auto& paramType : function.paramTypes)
            if (tyIsStruct(paramType)) typeNames.insert(structOf(paramType.sid).name);
        for (const auto& s : function.body) cnCollectEmittedStmtRefs(s, symbols, typeNames);
    }
    for (const auto& global : globals) {
        if (tyIsStruct(global.ty)) typeNames.insert(structOf(global.ty.sid).name);
        if (global.initExpr) cnCollectEmittedExprRefs(*global.initExpr, symbols, typeNames);
        for (const auto& s : global.runtimeInitStatements) cnCollectEmittedStmtRefs(s, symbols, typeNames);
    }
}

// Emitted-symbol name -> defining source file, from the merged tables the
// lowering just populated. Covers top-level methods/globals (by source and
// external symbol name), class methods, static fields, vtable/interface
// tables and thunks, and class factories/initializers.
static std::map<std::string, std::shared_ptr<const std::string>> cnSymbolToSourceMap(const aster_cn::Program& program) {
    std::map<std::string, std::shared_ptr<const std::string>> result;
    for (const auto& entry : g_cnTopLevelMethods) {
        result[entry.first] = entry.second.sourceFile;
        result[cnFunctionSymbolName(entry.first)] = entry.second.sourceFile;
    }
    for (const auto& entry : g_cnTopLevelGlobals) {
        result[entry.first] = entry.second.sourceFile;
        // B-P3: an `extern` declaration's emitted symbol belongs to its
        // definition, not to the declaring TU. When the definition is
        // registered under the symbol name (a cross-language pair), the
        // definition's entry maps the symbol to its own file, so the
        // declaration must not overwrite it with the declaring TU. An
        // `extern`-only global has no definition entry and keeps its
        // declaring TU as the symbol's source.
        const std::string symbol = cnGlobalSymbolName(entry.first);
        if (symbol == entry.first || !g_cnTopLevelGlobals.count(symbol))
            result[symbol] = entry.second.sourceFile;
    }
    // Step 2: class name -> defining file, built once per call (the
    // classSourceFile lookup below used to linearly scan all classes per
    // entry in every table loop).
    std::map<std::string, std::shared_ptr<const std::string>> classSourceByName;
    for (const auto& declaration : program.classes)
        classSourceByName.emplace(declaration.name,
                                  std::make_shared<const std::string>(declaration.sourceFile));
    auto classSourceFile = [&](int sid) -> std::shared_ptr<const std::string> {
        const std::string className = structOf(sid).name;
        const auto found = classSourceByName.find(className);
        return found == classSourceByName.end() ? nullptr : found->second;
    };
    for (const auto& classEntry : g_cnClassMethods)
        for (const auto& methodEntry : classEntry.second)
            result[methodEntry.second.functionName] =
                std::make_shared<const std::string>(methodEntry.second.sourceFile);
    for (const auto& classEntry : g_cnClassStaticFields)
        for (const auto& fieldEntry : classEntry.second)
            result[fieldEntry.second.globalName] = classSourceFile(classEntry.first);
    for (const auto& entry : g_cnClassVtableGlobals)
        result[entry.second] = classSourceFile(entry.first);
    for (const auto& entry : g_cnInterfaceTableGlobals)
        result[entry.second] = classSourceFile(entry.first.first);
    for (const auto& classEntry : g_cnClassMethods) {
        const int sid = classEntry.first;
        for (const auto& methodEntry : classEntry.second) {
            if (!methodEntry.second.isStatic && !methodEntry.second.isConstructor)
                result[cnClassVtableThunkName(sid, methodEntry.first)] =
                    std::make_shared<const std::string>(methodEntry.second.sourceFile);
        }
        result[cnClassConstructorName(sid)] = classSourceFile(sid);
        result[cnClassInitializerName(sid)] = classSourceFile(sid);
    }
    for (const auto& entry : g_cnInterfaceTableGlobals) {
        const auto order = g_cnInterfaceMethodOrder.find(entry.first.second);
        if (order == g_cnInterfaceMethodOrder.end()) continue;
        for (const auto& methodName : order->second)
            result[cnInterfaceThunkName(entry.first.first, entry.first.second, methodName)] =
                classSourceFile(entry.first.first);
    }
    return result;
}

// Foreign sources a TU depends on: the union of the emitted-reference scan
// and the AST name scan, resolved through the symbol/type maps. Package
// files are deps when the TU references a package symbol (any referenced
// name with a module prefix) or emits package declarations itself.
static std::set<std::string> cnForeignSourcesForTu(const CnPerSourceContext& ctx,
                                                   const std::string& sp,
                                                   const aster_cn::Program& ownParsed,
                                                   const std::set<std::string>& referencedSymbols,
                                                   const std::set<std::string>& referencedTypes) {
    std::set<std::string> files;
    const std::map<std::string, std::shared_ptr<const std::string>> symbolToSource = cnSymbolToSourceMap(*ctx.program);
    auto addFile = [&](const std::string& file) { if (!file.empty() && file != sp) files.insert(file); };
    auto addPackageFiles = [&]() {
        if (ctx.packageFiles)
            for (const auto& file : *ctx.packageFiles) addFile(file);
    };
    for (const auto& name : referencedSymbols) {
        const auto found = symbolToSource.find(name);
        if (found != symbolToSource.end()) addFile(*found->second);
        else if (name.compare(0, 12, "__aster_mod_") == 0) addPackageFiles();
    }
    for (const auto& name : referencedTypes) {
        const auto found = ctx.typeNameToSource.find(name);
        if (found != ctx.typeNameToSource.end()) addFile(found->second);
        else if (name.compare(0, 12, "__aster_mod_") == 0) addPackageFiles();
    }
    std::set<std::string> mentioned;
    cnCollectCnProgramNames(ownParsed, mentioned);
    for (const auto& name : mentioned) {
        const auto found = symbolToSource.find(name);
        if (found != symbolToSource.end()) { addFile(*found->second); continue; }
        const auto typeFound = ctx.typeNameToSource.find(name);
        if (typeFound != ctx.typeNameToSource.end()) { addFile(typeFound->second); continue; }
        if (name.compare(0, 12, "__aster_mod_") == 0) addPackageFiles();
    }
    // The owner of a package file emits its declarations, so it depends
    // on that file even when it references none of its symbols. Every
    // other TU records a package file only when it references one of its
    // symbols (above): a TU that neither owns nor references a package
    // file records no package dep, so a package edit leaves it reused.
    for (const auto& entry : ctx.packageFileOwners)
        if (entry.second == sp) addFile(entry.first);
    // P1-3: same rule for file imports: the owning TU depends on its
    // imported files even when it references none of their symbols.
    // Owners are canonical paths; compare canonically with the TU path.
    for (const auto& entry : ctx.fileImportOwners)
        if (cnCanonicalPath(entry.second) == cnCanonicalPath(sp)) addFile(entry.first);
    return files;
}

// For every foreign symbol this TU's lowered code references, add an
// external stub with the exact signature and emitted symbol name the
// defining TU produces, so Sema accepts the calls and Codegen emits the
// relocations the linker resolves. Symbols this TU defines (or already
// carries as an external declaration) are left alone; unknown names are
// locals, enum constants or field names and need no stub.
static void cnAddExternalStubs(std::vector<Function>& functions, std::vector<Global>& globals,
                               const aster_cn::Program& program,
                               const std::set<std::string>& referenced) {
    std::set<std::string> definedFunctions, definedGlobals;
    for (const auto& f : functions) definedFunctions.insert(f.name);
    for (const auto& g : globals) definedGlobals.insert(g.name);
    // Step 2: reverse indexes built once per call. The per-name loops below
    // used to scan whole tables for every referenced name — including a
    // find_if over all globals that re-mangled every global's name per
    // name (a gprof hotspot: cnMangleAbiSymbol ran ~13.7M times per
    // build). First match in iteration order wins, exactly like the scans.
    std::map<std::string, const aster_cn::Statement*> stubGlobalBySymbol;
    for (const auto& declaration : program.globals) {
        stubGlobalBySymbol.emplace(cnMangleAbiSymbol(declaration.name), &declaration);
        if (declaration.isExternal)
            stubGlobalBySymbol.emplace(cnMangleAbiSymbol(declaration.externalName), &declaration);
    }
    // Emitted class-method name -> (class sid, isStatic).
    std::map<std::string, std::pair<int, bool>> stubClassMethodByFunction;
    for (const auto& classEntry : g_cnClassMethods)
        for (const auto& methodEntry : classEntry.second)
            stubClassMethodByFunction.emplace(methodEntry.second.functionName,
                                            std::make_pair(classEntry.first,
                                                           methodEntry.second.isStatic));
    // Constructor / initializer emitted name -> class sid.
    std::map<std::string, int> stubCtorByName, stubInitByName;
    for (const auto& classEntry : g_cnClassIndex) {
        stubCtorByName.emplace(cnClassConstructorName(classEntry.second), classEntry.second);
        stubInitByName.emplace(cnClassInitializerName(classEntry.second), classEntry.second);
    }
    // Static-field emitted global name -> field info.
    std::map<std::string, const CnStaticClassFieldInfo*> stubStaticFieldByGlobal;
    for (const auto& classEntry : g_cnClassStaticFields)
        for (const auto& fieldEntry : classEntry.second)
            stubStaticFieldByGlobal.emplace(fieldEntry.second.globalName, &fieldEntry.second);
    // Vtable / interface-table global name -> class sid / (sid, interface).
    std::map<std::string, int> stubVtableGlobalByName;
    for (const auto& entry : g_cnClassVtableGlobals)
        stubVtableGlobalByName.emplace(entry.second, entry.first);
    std::map<std::string, std::pair<int, std::string>> stubIfaceTableByName;
    for (const auto& entry : g_cnInterfaceTableGlobals)
        stubIfaceTableByName.emplace(entry.second, entry.first);
    for (const auto& name : referenced) {
        if (name.empty() || definedFunctions.count(name) || definedGlobals.count(name)) continue;
        if (name.compare(0, 15, "__aster_string_") == 0 || name == "__aster_empty_string") continue;
        // Generated per-TU helpers are only ever referenced by the TU that
        // minted them; a missing one is an internal error, not a stub.
        if (name.compare(0, 20, "__aster_cn_closure_") == 0 ||
            name.compare(0, 25, "__aster_cn_make_closure_") == 0 ||
            name.compare(0, 25, "__aster_cn_adapter_thunk_") == 0 ||
            name.compare(0, 31, "__aster_cn_interface_upcast_") == 0)
            throw Error("internal error: per-source build references a generated helper it did not emit: " + name);
        const auto signature = g_cnFunctionSignatures.find(name);
        if (signature != g_cnFunctionSignatures.end()) {
            Function stub;
            stub.name = name;
            stub.external = true;
            stub.retType = signature->second.returnType;
            stub.returnPtr = stub.retType.k == Ty::Ptr;
            stub.returnBool = stub.retType == Ty::Bool;
            stub.returnIsFunc = signature->second.returnIsFunc;
            stub.returnFuncSig = signature->second.returnFuncSig;
            stub.returnReturnIsFunc = signature->second.returnReturnIsFunc;
            stub.returnReturnFuncSig = signature->second.returnReturnFuncSig;
            // An instance method's emitted function takes an implicit
            // `this` first parameter, but g_cnFunctionSignatures records
            // only the declared parameters. A stub built from the
            // signature alone is one parameter short, and every foreign
            // call fails Sema's arity check ("expected 0, got 1" for a
            // no-arg method). Static methods have no `this`.
            // Step 2: instance-method lookup by emitted name (was a scan
            // of every class method per referenced name).
            const auto instanceMethod = stubClassMethodByFunction.find(name);
            if (instanceMethod != stubClassMethodByFunction.end() && !instanceMethod->second.second) {
                stub.params.push_back("__aster_cn_this");
                stub.paramTypes.push_back(Ty::ptrTo(instanceMethod->second.first));
                stub.paramPtr.push_back(true);
                stub.paramBool.push_back(false);
                stub.paramDims.emplace_back();
                stub.paramFuncSig.emplace_back();
                stub.paramIsFunc.push_back(false);
                // v0.23.82-dev [fv]: keep the return vectors aligned — a
                // stub body is not checked in this TU, so the receiver's
                // return slot stays empty.
                stub.paramReturnFuncSig.emplace_back();
                stub.paramReturnIsFunc.push_back(false);
            }
            for (size_t i = 0; i < signature->second.parameterTypes.size(); ++i) {
                stub.params.push_back("__aster_cn_stub_arg_" + std::to_string(i));
                stub.paramTypes.push_back(signature->second.parameterTypes[i]);
                stub.paramPtr.push_back(!signature->second.parameterDims[i].empty() ||
                                        signature->second.parameterTypes[i].k == Ty::Ptr);
                stub.paramBool.push_back(signature->second.parameterDims[i].empty() &&
                                         signature->second.parameterTypes[i] == Ty::Bool);
                stub.paramDims.push_back(signature->second.parameterDims[i]);
                stub.paramFuncSig.push_back(signature->second.parameterFuncSigs[i]);
                stub.paramIsFunc.push_back(signature->second.parameterIsFunc[i]);
                // v0.23.82-dev [fv]: keep the return vectors aligned — the
                // signature record carries no parameter return signature.
                stub.paramReturnFuncSig.emplace_back();
                stub.paramReturnIsFunc.push_back(false);
            }
            functions.push_back(std::move(stub));
            definedFunctions.insert(name);
            continue;
        }
        bool handled = false;
        // Step 2: constructor/initializer lookup by emitted name (was a
        // scan of every class per referenced name).
        const auto ctorIt = stubCtorByName.find(name);
        const auto initIt = ctorIt == stubCtorByName.end()
            ? stubInitByName.find(name) : stubInitByName.end();
        if (ctorIt != stubCtorByName.end() || initIt != stubInitByName.end()) {
            const bool isFactory = ctorIt != stubCtorByName.end();
            const int sid = isFactory ? ctorIt->second : initIt->second;
            const CnClassMethodInfo* userConstructor = cnFindClassConstructor(sid);
            Function stub;
            stub.name = name;
            stub.external = true;
            if (isFactory) {
                stub.retType = Ty::ptrTo(sid);
                stub.returnPtr = true;
            } else {
                stub.retType = Ty::Void;
                stub.params.push_back("__aster_cn_stub_arg_0");
                stub.paramTypes.push_back(Ty::ptrTo(sid));
                stub.paramPtr.push_back(true);
                stub.paramBool.push_back(false);
                stub.paramDims.emplace_back();
                stub.paramFuncSig.emplace_back();
                stub.paramIsFunc.push_back(false);
                // v0.23.82-dev [fv]: keep the return vectors aligned — a
                // stub body is not checked in this TU, so the object
                // parameter's return slot stays empty.
                stub.paramReturnFuncSig.emplace_back();
                stub.paramReturnIsFunc.push_back(false);
            }
            const size_t firstArg = isFactory ? 0 : 1;
            if (userConstructor) {
                for (size_t i = 0; i < userConstructor->parameterTypes.size(); ++i) {
                    stub.params.push_back("__aster_cn_stub_arg_" + std::to_string(firstArg + i));
                    stub.paramTypes.push_back(userConstructor->parameterTypes[i]);
                    stub.paramPtr.push_back(!userConstructor->parameterDims[i].empty() ||
                                            userConstructor->parameterTypes[i].k == Ty::Ptr);
                    stub.paramBool.push_back(userConstructor->parameterDims[i].empty() &&
                                             userConstructor->parameterTypes[i] == Ty::Bool);
                    stub.paramDims.push_back(userConstructor->parameterDims[i]);
                    stub.paramFuncSig.push_back(userConstructor->parameterFuncSigs[i]);
                    stub.paramIsFunc.push_back(userConstructor->parameterIsFunc[i]);
                    // v0.23.82-dev [fv]: keep the return vectors aligned —
                    // the constructor record carries no parameter return
                    // signature.
                    stub.paramReturnFuncSig.emplace_back();
                    stub.paramReturnIsFunc.push_back(false);
                }
            }
            functions.push_back(std::move(stub));
            definedFunctions.insert(name);
            handled = true;
        }
        if (handled) continue;
        if (name == "alloc") {
            Function stub;
            stub.name = "alloc";
            stub.params = {"n"};
            stub.paramTypes = {Ty::I32};
            stub.paramPtr = {false};
            stub.paramBool = {false};
            stub.paramDims.resize(1);
            stub.paramFuncSig.resize(1);
            stub.paramIsFunc = {false};
            stub.retType = Ty::Ptr;
            stub.returnPtr = true;
            stub.external = true;
            functions.push_back(std::move(stub));
            definedFunctions.insert(name);
            continue;
        }
        if (name == "__aster_cn_str_concat" || name == "__aster_cn_str_order" ||
            name == "__aster_cn_str_view" || name == "__aster_cn_string_from_view") {
            const Ty bytePointer = tyPtrToElem(Ty::U8);
            Function stub;
            stub.name = name;
            stub.external = true;
            if (name == "__aster_cn_string_from_view") {
                stub.params = {"view"};
                stub.paramTypes = {cnBackendType("string_view", 0, 0)};
                stub.retType = Ty::string();
                stub.returnPtr = true;
            } else if (name == "__aster_cn_str_view") {
                stub.params = {"source"};
                stub.paramTypes = {bytePointer};
                stub.retType = cnBackendType("string_view", 0, 0);
            } else {
                stub.params = {"left", "right"};
                stub.paramTypes = {bytePointer, bytePointer};
                stub.retType = name == "__aster_cn_str_concat" ? bytePointer : Ty::I32;
                stub.returnPtr = name == "__aster_cn_str_concat";
            }
            stub.paramPtr.assign(stub.params.size(), true);
            if (name == "__aster_cn_string_from_view") stub.paramPtr.assign(stub.params.size(), false);
            stub.paramBool.assign(stub.params.size(), false);
            stub.paramDims.resize(stub.params.size());
            stub.paramFuncSig.resize(stub.params.size());
            stub.paramIsFunc.assign(stub.params.size(), false);
            functions.push_back(std::move(stub));
            definedFunctions.insert(name);
            continue;
        }
        bool handledGlobal = false;
        // Step 2: global lookup by emitted symbol (was a find_if that
        // re-mangled every global's name per referenced name).
        const auto globalDeclIt = stubGlobalBySymbol.find(name);
        if (globalDeclIt != stubGlobalBySymbol.end()) {
            const aster_cn::Statement* globalDecl = globalDeclIt->second;
            Global stub;
            stub.name = name;
            stub.external = true;
            stub.ty = cnBackendType(globalDecl->typeName, globalDecl->line, globalDecl->column);
            stub.align = tyAlign(stub.ty);
            stub.isBool = stub.ty == Ty::Bool;
            bool stubIsFunc = cnPointerElementFunctionSignature(globalDecl->typeName, stub.ty,
                                                                globalDecl->line, globalDecl->column,
                                                                stub.funcSig);
            stub.isFunc = stubIsFunc;
            // v0.23.82-dev [fv]: the return slot beside funcSig, so a call
            // through this cross-TU global is checked for what it returns.
            FuncSig stubReturnSig;
            if (cnVariableReturnFunctionSignature(globalDecl->typeName, stub.ty,
                                                  globalDecl->line, globalDecl->column,
                                                  stubReturnSig)) {
                stub.returnIsFunc = true;
                stub.returnFuncSig = stubReturnSig;
            }
            if (!globalDecl->arrayDimensions.empty()) {
                Expr::LitSuffix suffix = Expr::LSNone;
                const uint64_t length = cnIntegerValue(globalDecl->arrayDimensions.front(), suffix,
                                                       globalDecl->line, globalDecl->column);
                stub.isArray = true;
                stub.count = static_cast<uint32_t>(length);
                stub.dims.push_back(static_cast<uint32_t>(length));
            }
            globals.push_back(std::move(stub));
            definedGlobals.insert(name);
            handledGlobal = true;
        }
        if (!handledGlobal) {
            // Step 2: static-field lookup by emitted global name (was a
            // scan of every class's static fields per referenced name).
            const auto staticFieldIt = stubStaticFieldByGlobal.find(name);
            if (staticFieldIt != stubStaticFieldByGlobal.end()) {
                const CnStaticClassFieldInfo& fieldInfo = *staticFieldIt->second;
                Global stub;
                stub.name = name;
                stub.external = true;
                stub.ty = fieldInfo.type;
                stub.align = tyAlign(stub.ty);
                stub.isBool = stub.ty == Ty::Bool;
                stub.isFunc = fieldInfo.isFunc;
                stub.funcSig = fieldInfo.funcSig;
                // v0.23.82-dev [fv]: the return slot from the field info.
                stub.returnFuncSig = fieldInfo.returnFuncSig;
                stub.returnIsFunc = fieldInfo.returnIsFunc;
                if (fieldInfo.arrayLength != 0) {
                    stub.isArray = true;
                    stub.count = fieldInfo.arrayLength;
                    stub.dims.push_back(fieldInfo.arrayLength);
                }
                globals.push_back(std::move(stub));
                definedGlobals.insert(name);
                handledGlobal = true;
            }
        }
        if (!handledGlobal) {
            // Step 2: vtable-global lookup by name (was a scan per name).
            const auto vtableIt = stubVtableGlobalByName.find(name);
            if (vtableIt != stubVtableGlobalByName.end()) {
                Global stub;
                stub.name = name;
                stub.external = true;
                stub.ty = Ty::ofStruct(g_cnClassVtableIndex.at(vtableIt->second));
                stub.align = tyAlign(stub.ty);
                globals.push_back(std::move(stub));
                definedGlobals.insert(name);
                handledGlobal = true;
            }
        }
        if (!handledGlobal) {
            // Step 2: interface-table lookup by name (was a scan per name).
            const auto ifaceIt = stubIfaceTableByName.find(name);
            if (ifaceIt != stubIfaceTableByName.end()) {
                const std::string typeName =
                    cnInterfaceTableTypeName(ifaceIt->second.first, ifaceIt->second.second);
                const auto sidIt = g_structIndex.find(typeName);
                if (sidIt != g_structIndex.end()) {
                    Global stub;
                    stub.name = name;
                    stub.external = true;
                    stub.ty = Ty::ofStruct(sidIt->second);
                    stub.align = tyAlign(stub.ty);
                    globals.push_back(std::move(stub));
                    definedGlobals.insert(name);
                    handledGlobal = true;
                }
            }
        }
        // Anything else (a local, an enum constant, a field name) needs no stub.
    }
}

// One bilingual source through the per-source cache: lower only this TU,
// record its foreign-source deps, stub its foreign references, compile and
// publish with the mainline cache's meta format and publish path. Returns
// the object path, or "" for a TU that defines nothing emittable (a
// struct/enum-only TU still gets a meta entry and still counts, so its own
// edits are detected; it just contributes no object to the link).
// ---- Phase 2: declaration-level invalidation (DESIGN.md §4.2/§4.3) ----
// A build with --decl-invalidation decides per-TU reuse from declaration
// content hashes instead of whole-file hashes, so a comment edit recompiles
// nothing and a method-body edit recompiles only the defining TU and its
// direct callers. The index below is an accelerator only: it lives in
// build/.cache/decl-index.json (versioned; unknown/corrupt/missing reads as
// absent), the .o/.meta cache stays authoritative, and any doubt fails
// closed to the file-hash path (or to a full recompile).
//
// Hashing is over a canonical serialization of the parsed declaration, not
// over source text: the AST carries no comments or whitespace, declarations
// only record a start line/column (no end position exists to slice by), and
// positions, sourceFile and sourceLanguage (diagnostic wording only) are
// excluded, so a comment or a blank line can never move a hash. The table is
// built from the merged program BEFORE cnPreprocessMergedProgram runs (D2a
// synthesis is not idempotent and must never see an already-preprocessed
// program), and the daemon never holds a preprocessed merged program across
// requests — each request re-merges from its raw cached parses.
//
// Invalidation rules (§4.2, with the two documented tightenings):
//   * comment/whitespace/newline -> 0 TUs (hash unchanged);
//   * method body (signature unchanged) -> defining TU + direct callers;
//   * method signature -> same 1 hop (a signature change does not change the
//     caller's signature, so the caller's callers are unaffected; a method
//     used as a value is a direct symbol reference, already in the set);
//   * global initial value/type -> defining TU + direct readers/writers;
//   * type (struct/enum/class/interface) change -> all TUs referencing the
//     type, plus the transitive closure over field/alias/base edges (a field
//     layout change moves every holder's layout);
//   * type alias change -> all referencers; layout change -> referencers
//     plus TUs mentioning its node names (`键(节点名)` folds to a key that
//     depends on the layout's node set); event change -> referencers of any
//     event callback (synthesised `__aster_evt_*` names cannot be mapped back
//     to one event, so all event callbacks invalidate together);
//   * added declaration whose name collides with a name some TU references
//     -> those TUs (resolution may have moved); removed declaration -> its
//     defining TU plus every TU that referenced it (via the previous index's
//     name maps, or via its recorded dep files);
//   * `aster.proj` content change or constructed-class set change -> all TUs;
//   * a @embed asset change -> the embedding TU (recorded hashes).
// Only project-source dep lines are skipped by the decl-aware reuse check:
// package/file-import/embed dep lines are still hash-checked every build,
// which is what closes the import-alias hole for files the table cannot
// attribute module imports to (ImportDeclaration carries no sourceFile).

struct DeclTuRefs {
    std::set<std::string> symbols;    // emitted names from cnCollectEmittedReferences
    std::set<std::string> types;      // type names from cnCollectEmittedReferences
    std::set<std::string> fields;     // "Type.field" from g_cnEmittedFieldAccesses
    std::set<std::string> mentioned;  // source names the TU's own AST mentions
    std::set<std::string> files;      // foreign-source dep files (cnForeignSourcesForTu)
    std::map<std::string, std::string> embeds;  // @embed asset path -> content hash
};

// One TU's fresh refs, serialised for the fork-worker pipe (TuWorkResult's
// trailing field). Lines are "S name" / "T name" / "F name" / "M name" /
// "D path" / "E path<TAB>hash". Names are identifiers or mangled symbols and
// cannot contain a newline; a line that fails to parse is skipped, and a
// payload that parses to nothing is treated as unknown refs.
static std::string declSerializeRefs(const DeclTuRefs& refs) {
    std::string out;
    for (const auto& s : refs.symbols) { out += "S "; out += s; out.push_back('\n'); }
    for (const auto& s : refs.types) { out += "T "; out += s; out.push_back('\n'); }
    for (const auto& s : refs.fields) { out += "F "; out += s; out.push_back('\n'); }
    for (const auto& s : refs.mentioned) { out += "M "; out += s; out.push_back('\n'); }
    for (const auto& s : refs.files) { out += "D "; out += s; out.push_back('\n'); }
    for (const auto& kv : refs.embeds) {
        out += "E "; out += kv.first; out.push_back('\t'); out += kv.second; out.push_back('\n');
    }
    return out;
}

static bool declParseRefs(const std::string& text, DeclTuRefs& out) {
    if (text.empty()) return false;
    std::set<std::string> symbols, types, fields, mentioned, files;
    std::map<std::string, std::string> embeds;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        if (nl == std::string::npos) pos = text.size(); else pos = nl + 1;
        if (line.size() < 2 || line[1] != ' ') continue;
        const std::string val = line.substr(2);
        if (val.empty()) continue;
        switch (line[0]) {
            case 'S': symbols.insert(val); break;
            case 'T': types.insert(val); break;
            case 'F': fields.insert(val); break;
            case 'M': mentioned.insert(val); break;
            case 'D': files.insert(val); break;
            case 'E': {
                const size_t tab = val.find('\t');
                if (tab != std::string::npos && tab + 1 < val.size() && val.size() - tab - 1 == 64)
                    embeds[val.substr(0, tab)] = val.substr(tab + 1);
                break;
            }
            default: break;
        }
    }
    if (symbols.empty() && types.empty() && fields.empty() && mentioned.empty() && files.empty() &&
        embeds.empty())
        return false;
    out.symbols = std::move(symbols);
    out.types = std::move(types);
    out.fields = std::move(fields);
    out.mentioned = std::move(mentioned);
    out.files = std::move(files);
    out.embeds = std::move(embeds);
    return true;
}

// ---- Canonical AST serialization (positions excluded) ----
// Every string is length-prefixed ("<len>:<bytes>") so no input can blur a
// boundary; counts are decimal with a ';' terminator. The serializers below
// enumerate every field of every declaration struct in cn_parser.hpp except
// line/column (positions), sourceFile (identity, not content) and
// sourceLanguage (diagnostic wording only).

static void declSerStr(std::string& out, const std::string& s) {
    out += std::to_string(s.size());
    out.push_back(':');
    out += s;
}

static void declSerNum(std::string& out, long long v) {
    out += std::to_string(v);
    out.push_back(';');
}

static void declSerBool(std::string& out, bool b) { out.push_back(b ? '1' : '0'); }

static void declSerDims(std::string& out, const std::vector<std::string>& dims) {
    declSerNum(out, (long long)dims.size());
    for (const auto& d : dims) declSerStr(out, d);
}

static void declSerParam(std::string& out, const aster_cn::Parameter& p) {
    out += "P ";
    declSerStr(out, p.name);
    declSerStr(out, p.typeName);
    declSerDims(out, p.arrayDimensions);
}

static void declSerParams(std::string& out, const std::vector<aster_cn::Parameter>& params) {
    declSerNum(out, (long long)params.size());
    for (const auto& p : params) declSerParam(out, p);
}

static void declSerExpr(const aster_cn::Expression& e, std::string& out);
static void declSerStmt(const aster_cn::Statement& s, std::string& out);

static void declSerStmts(std::string& out, const std::vector<aster_cn::Statement>& stmts) {
    declSerNum(out, (long long)stmts.size());
    for (const auto& s : stmts) declSerStmt(s, out);
}

static void declSerExprs(std::string& out, const std::vector<aster_cn::Expression>& exprs) {
    declSerNum(out, (long long)exprs.size());
    for (const auto& e : exprs) declSerExpr(e, out);
}

static void declSerExpr(const aster_cn::Expression& e, std::string& out) {
    out += "E ";
    declSerStr(out, e.kind);
    declSerStr(out, e.value);
    declSerStr(out, e.nodeName);
    declSerBool(out, e.hasKeyOverride);
    declSerNum(out, e.keyOverride);
    declSerStr(out, e.sourceFile);  // @embed paths resolve against it: semantic
    declSerExprs(out, e.children);
    declSerBool(out, e.closure != nullptr);
    if (e.closure) {
        declSerNum(out, (long long)e.closure->captures.size());
        for (const auto& c : e.closure->captures) declSerStr(out, c);
        declSerParams(out, e.closure->parameters);
        declSerStr(out, e.closure->returnType);
        declSerStmts(out, e.closure->body);
    }
    declSerExprs(out, e.modifiers);
    declSerExprs(out, e.childRows);
    declSerStmts(out, e.childStatements);
}

static void declSerStmt(const aster_cn::Statement& s, std::string& out) {
    out += "S ";
    declSerStr(out, s.kind);
    declSerStr(out, s.name);
    declSerStr(out, s.secondaryName);
    declSerStr(out, s.typeName);
    declSerStr(out, s.visibility);
    declSerStr(out, s.sourceFile);
    declSerDims(out, s.arrayDimensions);
    declSerBool(out, s.hasExpression);
    declSerBool(out, s.isExternal);
    declSerStr(out, s.externalName);
    declSerExpr(s.expression, out);
    declSerExprs(out, s.expressions);
    declSerStmts(out, s.body);
    declSerExprs(out, s.conditions);
    declSerNum(out, (long long)s.caseValues.size());
    for (const auto& values : s.caseValues) declSerExprs(out, values);
    declSerNum(out, (long long)s.branches.size());
    for (const auto& branch : s.branches) declSerStmts(out, branch);
    declSerBool(out, s.hasElse);
    declSerStmts(out, s.elseBody);
}

static void declSerField(std::string& out, const aster_cn::StructFieldDeclaration& f) {
    out += "F ";
    declSerStr(out, f.name);
    declSerStr(out, f.typeName);
    declSerDims(out, f.arrayDimensions);
    declSerBool(out, f.isStatic);
    declSerBool(out, f.hasInitializer);
    if (f.hasInitializer) declSerExpr(f.initializer, out);
    declSerStr(out, f.visibility);
}

// A method's signature (interface) versus its body: the split that lets the
// index tell a body-only edit from a signature edit. Parameter names ARE part
// of the signature even though calls are positional: a rename the body does
// not follow is a compile error (unknown variable), so a table blind to
// names would reuse stale objects and report success where the cold build
// fails (probe 7). A consistent rename over-invalidates the callers — the
// safe direction. declSerParams (shared with layouts/interfaces/closures)
// serialises name + type + dimensions per parameter.
static void declSerMethodSig(std::string& out, const aster_cn::MethodDeclaration& m) {
    out += "M ";
    declSerStr(out, m.name);
    declSerStr(out, m.returnType);
    declSerParams(out, m.parameters);
    declSerStr(out, m.visibility);
    declSerBool(out, m.isStatic);
    declSerBool(out, m.isConstructor);
    declSerBool(out, m.isOverride);
    declSerBool(out, m.isExternal);
    declSerStr(out, m.externalName);
}

static void declSerMethod(std::string& out, const aster_cn::MethodDeclaration& m, bool includeBody) {
    declSerMethodSig(out, m);
    declSerBool(out, includeBody);
    if (includeBody) declSerStmts(out, m.body);
}

static void declSerStruct(std::string& out, const aster_cn::StructDeclaration& s) {
    out += "Struct ";
    declSerStr(out, s.name);
    declSerStr(out, s.visibility);
    declSerNum(out, (long long)s.fields.size());
    for (const auto& f : s.fields) declSerField(out, f);
}

static void declSerEnum(std::string& out, const aster_cn::EnumDeclaration& e) {
    out += "Enum ";
    declSerStr(out, e.name);
    declSerStr(out, e.visibility);
    declSerNum(out, (long long)e.members.size());
    for (const auto& m : e.members) {
        declSerStr(out, m.name);
        declSerBool(out, m.hasExpression);
        if (m.hasExpression) declSerExpr(m.expression, out);
    }
}

// A class's hash covers its shape only — name, base, visibility, fields and
// the ORDERED method-name list (add/remove/rename changes the vtable). Method
// bodies and signatures live in their own classmethod entries, so a method
// body edit does not invalidate every holder of the class.
static void declSerClass(std::string& out, const aster_cn::ClassDeclaration& c) {
    out += "Class ";
    declSerStr(out, c.name);
    declSerStr(out, c.baseName);
    declSerStr(out, c.visibility);
    declSerNum(out, (long long)c.fields.size());
    for (const auto& f : c.fields) declSerField(out, f);
    declSerNum(out, (long long)c.methods.size());
    for (const auto& m : c.methods) declSerStr(out, m.name);
}

static void declSerIface(std::string& out, const aster_cn::InterfaceClassDeclaration& d) {
    out += "Iface ";
    declSerStr(out, d.name);
    declSerStr(out, d.baseName);
    declSerStr(out, d.visibility);
    declSerNum(out, (long long)d.methods.size());
    for (const auto& m : d.methods) {
        declSerStr(out, m.name);
        declSerStr(out, m.returnType);
        declSerParams(out, m.parameters);
    }
}

static void declSerAlias(std::string& out, const aster_cn::TypeAliasDeclaration& a) {
    out += "Alias ";
    declSerStr(out, a.name);
    declSerStr(out, a.typeName);
}

static void declSerLayout(std::string& out, const aster_cn::LayoutDeclaration& l, bool includeBody) {
    out += "Layout ";
    declSerStr(out, l.name);
    declSerParams(out, l.parameters);
    declSerStr(out, l.returnType);
    declSerStr(out, l.visibility);
    declSerBool(out, includeBody);
    if (includeBody) declSerStmts(out, l.body);
}

static void declSerEvent(std::string& out, const aster_cn::EventBlockDeclaration& e) {
    out += "Event ";
    declSerStr(out, e.nodeName);
    declSerStr(out, e.eventKind);
    declSerStr(out, e.visibility);
    declSerStmts(out, e.body);
}

static void declSerGlobalSig(std::string& out, const aster_cn::Statement& g) {
    out += "G ";
    declSerStr(out, g.name);
    declSerStr(out, g.typeName);
    declSerStr(out, g.visibility);
    declSerBool(out, g.isExternal);
    declSerStr(out, g.externalName);
    declSerDims(out, g.arrayDimensions);
}

static void declSerGlobal(std::string& out, const aster_cn::Statement& g, bool includeBody) {
    declSerGlobalSig(out, g);
    declSerBool(out, includeBody);
    if (includeBody) {
        declSerBool(out, g.hasExpression);
        declSerExpr(g.expression, out);
    }
}

// ---- Declaration table (current build) ----

struct DeclKey {
    std::string file;  // sourceFile as the merged program spells it
    std::string kind;  // method|global|struct|enum|class|classmethod|iface|alias|layout|event
    std::string name;  // method/global/type name; "Class.method" for classmethods;
                       // "node:kind" for events
    bool operator<(const DeclKey& o) const {
        if (file != o.file) return file < o.file;
        if (kind != o.kind) return kind < o.kind;
        return name < o.name;
    }
    bool operator==(const DeclKey& o) const { return file == o.file && kind == o.kind && name == o.name; }
};

struct DeclEntry {
    DeclKey key;
    std::string hash;     // sha256 of the canonical serialization (whole decl)
    std::string sigHash;  // sha256 of the signature only (methods/layouts/globals); "" otherwise
    std::string ext;      // externalName for extern methods/globals; "" otherwise
};

struct DeclTable {
    std::map<std::string, std::vector<DeclEntry>> byFile;  // file -> decls, program order
    std::map<std::string, std::string> importsHash;        // file -> imports hash ("" = unknown)
    std::map<std::string, std::vector<DeclKey>> byName;    // source/mangled name -> decls
    std::map<std::string, std::vector<DeclKey>> byTypeName;  // type name -> type decls
    std::map<std::string, std::vector<DeclKey>> byNodeName;  // layout node name -> layouts
    std::vector<DeclKey> eventDecls;
    std::map<std::string, std::set<std::string>> typeEdges;  // type name -> raw referenced type spellings
    std::map<DeclKey, std::vector<std::string>> answerNames;  // decl -> names it answers to (collision checks)
    std::set<std::string> files;
    std::set<std::string> constructed;
};

// A file's import identity: package name/aliases plus its module and file
// imports. Only computable for project sources (their per-file programs are
// in hand); package/imported files get "" (their import-alias corner is
// closed instead by always hash-checking their dep lines on reuse).
static std::string declFileImportsHash(const aster_cn::Program& fileProg) {
    std::string t;
    t += fileProg.packageName;
    t.push_back('\n');
    for (const auto& a : fileProg.packageAliases) { t += a; t.push_back('\n'); }
    t += "---\n";
    for (const auto& im : fileProg.imports) {
        t += im.moduleName;
        t.push_back('\t');
        t += im.alias;
        t.push_back('\n');
    }
    t += "---\n";
    for (const auto& fi : fileProg.fileImports) { t += fi.path; t.push_back('\n'); }
    return sha256Hex(t);
}

static void declTableAddName(std::map<std::string, std::vector<DeclKey>>& map,
                             const std::string& name, const DeclKey& key,
                             std::vector<std::string>& answers) {
    if (name.empty()) return;
    map[name].push_back(key);
    answers.push_back(name);
}

static void declCollectLayoutNodesExpr(const aster_cn::Expression& e, const DeclKey& key,
                                       DeclTable& table);
static void declCollectLayoutNodesStmt(const aster_cn::Statement& s, const DeclKey& key,
                                       DeclTable& table) {
    if (s.hasExpression) declCollectLayoutNodesExpr(s.expression, key, table);
    for (const auto& x : s.expressions) declCollectLayoutNodesExpr(x, key, table);
    for (const auto& b : s.body) declCollectLayoutNodesStmt(b, key, table);
    for (const auto& c : s.conditions) declCollectLayoutNodesExpr(c, key, table);
    for (const auto& values : s.caseValues)
        for (const auto& v : values) declCollectLayoutNodesExpr(v, key, table);
    for (const auto& branch : s.branches)
        for (const auto& b : branch) declCollectLayoutNodesStmt(b, key, table);
    for (const auto& b : s.elseBody) declCollectLayoutNodesStmt(b, key, table);
}

static void declCollectLayoutNodesExpr(const aster_cn::Expression& e, const DeclKey& key,
                                       DeclTable& table) {
    if (e.kind == "NodeRow" && !e.nodeName.empty()) table.byNodeName[e.nodeName].push_back(key);
    for (const auto& child : e.children) declCollectLayoutNodesExpr(child, key, table);
    if (e.closure)
        for (const auto& s : e.closure->body) declCollectLayoutNodesStmt(s, key, table);
    for (const auto& m : e.modifiers) declCollectLayoutNodesExpr(m, key, table);
    for (const auto& row : e.childRows) declCollectLayoutNodesExpr(row, key, table);
    for (const auto& s : e.childStatements) declCollectLayoutNodesStmt(s, key, table);
}

static DeclTable declBuildTable(const aster_cn::Program& program,
                                const std::map<std::string, std::string>& fileImportsHash) {
    DeclTable table;
    table.constructed = cnFindConstructedClasses(program);
    auto fileHash = [&](const std::string& file) -> std::string {
        const auto found = fileImportsHash.find(file);
        return found == fileImportsHash.end() ? std::string() : found->second;
    };
    auto noteFile = [&](const std::string& file) {
        if (file.empty()) return;
        table.files.insert(file);
        if (!table.importsHash.count(file)) table.importsHash[file] = fileHash(file);
    };
    for (const auto& m : program.methods) {
        DeclKey key{m.sourceFile, "method", m.name};
        std::string sig, whole;
        declSerMethod(sig, m, false);
        declSerMethod(whole, m, true);
        DeclEntry entry{key, sha256Hex(whole), sha256Hex(sig), m.isExternal ? m.externalName : std::string()};
        table.byFile[m.sourceFile].push_back(entry);
        noteFile(m.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, m.name, key, answers);
        declTableAddName(table.byName, cnMangleAbiSymbol(m.name), key, answers);
        if (!entry.ext.empty()) {
            declTableAddName(table.byName, entry.ext, key, answers);
            declTableAddName(table.byName, cnMangleAbiSymbol(entry.ext), key, answers);
        }
        table.answerNames[key] = answers;
    }
    for (const auto& g : program.globals) {
        DeclKey key{g.sourceFile, "global", g.name};
        std::string sig, whole;
        declSerGlobal(sig, g, false);
        declSerGlobal(whole, g, true);
        DeclEntry entry{key, sha256Hex(whole), sha256Hex(sig), g.isExternal ? g.externalName : std::string()};
        table.byFile[g.sourceFile].push_back(entry);
        noteFile(g.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, g.name, key, answers);
        declTableAddName(table.byName, cnMangleAbiSymbol(g.name), key, answers);
        if (!entry.ext.empty()) {
            declTableAddName(table.byName, entry.ext, key, answers);
            declTableAddName(table.byName, cnMangleAbiSymbol(entry.ext), key, answers);
        }
        table.answerNames[key] = answers;
    }
    for (const auto& s : program.structures) {
        DeclKey key{s.sourceFile, "struct", s.name};
        std::string whole;
        declSerStruct(whole, s);
        table.byFile[s.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), std::string(), std::string()});
        noteFile(s.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, s.name, key, answers);
        table.byTypeName[s.name].push_back(key);
        for (const auto& f : s.fields) table.typeEdges[s.name].insert(f.typeName);
        table.answerNames[key] = answers;
    }
    for (const auto& e : program.enums) {
        DeclKey key{e.sourceFile, "enum", e.name};
        std::string whole;
        declSerEnum(whole, e);
        table.byFile[e.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), std::string(), std::string()});
        noteFile(e.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, e.name, key, answers);
        table.byTypeName[e.name].push_back(key);
        for (const auto& m : e.members) declTableAddName(table.byName, m.name, key, answers);
        table.answerNames[key] = answers;
    }
    for (const auto& c : program.classes) {
        DeclKey key{c.sourceFile, "class", c.name};
        std::string whole;
        declSerClass(whole, c);
        table.byFile[c.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), std::string(), std::string()});
        noteFile(c.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, c.name, key, answers);
        table.byTypeName[c.name].push_back(key);
        for (const auto& f : c.fields) table.typeEdges[c.name].insert(f.typeName);
        if (!c.baseName.empty()) table.typeEdges[c.name].insert(c.baseName);
        table.answerNames[key] = answers;
        for (const auto& m : c.methods) {
            DeclKey mkey{m.sourceFile, "classmethod", c.name + "." + m.name};
            std::string sig, mwhole;
            declSerMethod(sig, m, false);
            declSerMethod(mwhole, m, true);
            table.byFile[m.sourceFile].push_back(
                DeclEntry{mkey, sha256Hex(mwhole), sha256Hex(sig), m.isExternal ? m.externalName : std::string()});
            noteFile(m.sourceFile);
            std::vector<std::string> manswers;
            manswers.push_back("__aster_cn_method_" + cnMangleSymbolPart(c.name) + "_" +
                               cnMangleSymbolPart(m.name));
            manswers.push_back(m.name);
            table.answerNames[mkey] = manswers;
        }
    }
    for (const auto& d : program.interfaceClasses) {
        DeclKey key{d.sourceFile, "iface", d.name};
        std::string whole;
        declSerIface(whole, d);
        table.byFile[d.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), std::string(), std::string()});
        noteFile(d.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, d.name, key, answers);
        table.byTypeName[d.name].push_back(key);
        if (!d.baseName.empty()) table.typeEdges[d.name].insert(d.baseName);
        table.answerNames[key] = answers;
    }
    for (const auto& a : program.aliases) {
        DeclKey key{a.sourceFile, "alias", a.name};
        std::string whole;
        declSerAlias(whole, a);
        table.byFile[a.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), std::string(), std::string()});
        noteFile(a.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, a.name, key, answers);
        table.byTypeName[a.name].push_back(key);
        table.typeEdges[a.name].insert(a.typeName);
        table.answerNames[key] = answers;
    }
    // Layouts: node names map to the layout (for `键(节点名)` folding).
    for (const auto& l : program.layouts) {
        DeclKey key{l.sourceFile, "layout", l.name};
        std::string sig, whole;
        declSerLayout(sig, l, false);
        declSerLayout(whole, l, true);
        table.byFile[l.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), sha256Hex(sig), std::string()});
        noteFile(l.sourceFile);
        std::vector<std::string> answers;
        declTableAddName(table.byName, l.name, key, answers);
        declTableAddName(table.byName, cnMangleAbiSymbol(l.name), key, answers);
        table.answerNames[key] = answers;
        for (const auto& st : l.body) declCollectLayoutNodesStmt(st, key, table);
    }
    for (const auto& e : program.events) {
        DeclKey key{e.sourceFile, "event", e.nodeName + ":" + e.eventKind};
        std::string whole;
        declSerEvent(whole, e);
        table.byFile[e.sourceFile].push_back(DeclEntry{key, sha256Hex(whole), std::string(), std::string()});
        noteFile(e.sourceFile);
        table.eventDecls.push_back(key);
        table.answerNames[key] = std::vector<std::string>();
    }
    return table;
}

// ---- Emitted-name resolution ----
// Every emitted name the lowering produces is either a plain source name, a
// `__aster_cn_<hex>` mangling of one (invertible: the hex is the UTF-8
// bytes), a structured `__aster_cn_*` name whose hex parts decode to a
// (class, method/field) pair, or a generated helper that never denotes a
// user declaration. The resolver maps a referenced name back to decl keys;
// unknown names resolve to nothing (builtins, or a name that was never a
// declaration — the caller checks the previous index separately for removed
// declarations).

static bool declHexDecode(const std::string& hex, std::string& out) {
    if (hex.empty() || (hex.size() % 2) != 0) return false;
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.clear();
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = val(hex[i]), lo = val(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back((char)(hi * 16 + lo));
    }
    return !out.empty();
}

static bool declIsHex(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

static void declAddTypeKeys(const std::map<std::string, std::vector<DeclKey>>& byTypeName,
                            const std::string& typeName, std::set<DeclKey>& out) {
    const auto found = byTypeName.find(typeName);
    if (found == byTypeName.end()) return;
    for (const auto& key : found->second) out.insert(key);
}

static void declAddNameKeys(const std::map<std::string, std::vector<DeclKey>>& byName,
                            const std::string& name, std::set<DeclKey>& out) {
    const auto found = byName.find(name);
    if (found == byName.end()) return;
    for (const auto& key : found->second) out.insert(key);
}

// Resolve one referenced (emitted) name against one table's maps. The
// class-name helper decodes the first hex part of a structured name and
// returns the class's decl keys.
static void declResolveInTable(const std::string& emitted,
                               const std::map<std::string, std::vector<DeclKey>>& byName,
                               const std::map<std::string, std::vector<DeclKey>>& byTypeName,
                               const std::vector<DeclKey>& eventDecls,
                               std::set<DeclKey>& out) {
    if (emitted.rfind("__aster_mod_", 0) == 0) {
        size_t i = 12;
        auto isHexChar = [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        };
        while (i < emitted.size() && isHexChar(emitted[i])) ++i;
        if (i > 12 && i < emitted.size() && emitted[i] == '_' && i + 1 < emitted.size())
            declResolveInTable(emitted.substr(i + 1), byName, byTypeName, eventDecls, out);
        return;
    }
    if (emitted.rfind("__aster_evt_", 0) == 0) {
        for (const auto& key : eventDecls) out.insert(key);
        return;
    }
    auto classFromHex = [&](const std::string& rest) {
        const size_t cut = rest.find('_');
        const std::string part = cut == std::string::npos ? rest : rest.substr(0, cut);
        std::string className;
        if (declHexDecode(part, className)) declAddTypeKeys(byTypeName, className, out);
    };
    static const std::string kNewClass = "__aster_cn_new_class_";
    static const std::string kInitClass = "__aster_cn_init_class_";
    if (emitted.rfind(kNewClass, 0) == 0) {
        std::string className;
        if (declHexDecode(emitted.substr(kNewClass.size()), className))
            declAddTypeKeys(byTypeName, className, out);
        return;
    }
    if (emitted.rfind(kInitClass, 0) == 0) {
        std::string className;
        if (declHexDecode(emitted.substr(kInitClass.size()), className))
            declAddTypeKeys(byTypeName, className, out);
        return;
    }
    static const std::string kMethod = "__aster_cn_method_";
    if (emitted.rfind(kMethod, 0) == 0) {
        const std::string rest = emitted.substr(kMethod.size());
        const size_t cut = rest.find('_');
        if (cut != std::string::npos) {
            std::string className, methodName;
            if (declHexDecode(rest.substr(0, cut), className) &&
                declHexDecode(rest.substr(cut + 1), methodName)) {
                std::set<DeclKey> classes;
                declAddTypeKeys(byTypeName, className, classes);
                for (const auto& c : classes)
                    out.insert(DeclKey{c.file, "classmethod", className + "." + methodName});
            }
        }
        return;
    }
    static const std::string kStaticField = "__aster_cn_static_field_";
    if (emitted.rfind(kStaticField, 0) == 0) {
        classFromHex(emitted.substr(kStaticField.size()));
        return;
    }
    static const std::string kClassThunk = "__aster_cn_class_thunk_";
    static const std::string kClassVtableValue = "__aster_cn_class_vtable_value_";
    static const std::string kClassVtable = "__aster_cn_class_vtable_";
    static const std::string kVtableValue = "__aster_cn_vtable_value_";
    static const std::string kVtable = "__aster_cn_vtable_";
    static const std::string kIfaceThunk = "__aster_cn_iface_thunk_";
    if (emitted.rfind(kClassThunk, 0) == 0) { classFromHex(emitted.substr(kClassThunk.size())); return; }
    if (emitted.rfind(kClassVtableValue, 0) == 0) { classFromHex(emitted.substr(kClassVtableValue.size())); return; }
    if (emitted.rfind(kClassVtable, 0) == 0) { classFromHex(emitted.substr(kClassVtable.size())); return; }
    if (emitted.rfind(kVtableValue, 0) == 0) { classFromHex(emitted.substr(kVtableValue.size())); return; }
    if (emitted.rfind(kVtable, 0) == 0) { classFromHex(emitted.substr(kVtable.size())); return; }
    if (emitted.rfind(kIfaceThunk, 0) == 0) { classFromHex(emitted.substr(kIfaceThunk.size())); return; }
    if (emitted.rfind("__aster_cn_", 0) == 0) {
        const std::string rest = emitted.substr(11);
        std::string decoded;
        if (declIsHex(rest) && declHexDecode(rest, decoded)) declAddNameKeys(byName, decoded, out);
        return;
    }
    if (emitted.rfind("__aster_", 0) == 0) return;  // generated helper: no declaration
    declAddNameKeys(byName, emitted, out);
}

// ---- Mentioned names (the over-approximating net) ----
// Every identifier/type name a TU's own AST mentions, including layout and
// event bodies and node-row modifiers/child rows (cnCollectCnProgramNames
// does not visit those). This closes the constant-folding gap: an enum
// member folded to a number leaves no lowered reference, but the mention
// still invalidates the TU when the enum changes.

static void declVisitExprMentions(const aster_cn::Expression& e, std::set<std::string>& out);
static void declVisitStmtMentions(const aster_cn::Statement& s, std::set<std::string>& out) {
    if (!s.typeName.empty()) out.insert(s.typeName);
    if (s.hasExpression) declVisitExprMentions(s.expression, out);
    for (const auto& x : s.expressions) declVisitExprMentions(x, out);
    for (const auto& b : s.body) declVisitStmtMentions(b, out);
    for (const auto& c : s.conditions) declVisitExprMentions(c, out);
    for (const auto& values : s.caseValues)
        for (const auto& v : values) declVisitExprMentions(v, out);
    for (const auto& branch : s.branches)
        for (const auto& b : branch) declVisitStmtMentions(b, out);
    for (const auto& b : s.elseBody) declVisitStmtMentions(b, out);
}

static void declVisitExprMentions(const aster_cn::Expression& e, std::set<std::string>& out) {
    if (!e.value.empty()) out.insert(e.value);
    if (!e.nodeName.empty()) out.insert(e.nodeName);
    for (const auto& child : e.children) declVisitExprMentions(child, out);
    if (e.closure) {
        for (const auto& c : e.closure->captures) out.insert(c);
        for (const auto& p : e.closure->parameters)
            if (!p.typeName.empty()) out.insert(p.typeName);
        if (!e.closure->returnType.empty()) out.insert(e.closure->returnType);
        for (const auto& s : e.closure->body) declVisitStmtMentions(s, out);
    }
    for (const auto& m : e.modifiers) declVisitExprMentions(m, out);
    for (const auto& r : e.childRows) declVisitExprMentions(r, out);
    for (const auto& s : e.childStatements) declVisitStmtMentions(s, out);
}

static void declCollectMentioned(const aster_cn::Program& ownParsed, std::set<std::string>& out) {
    for (const auto& m : ownParsed.methods) {
        if (!m.returnType.empty()) out.insert(m.returnType);
        for (const auto& p : m.parameters)
            if (!p.typeName.empty()) out.insert(p.typeName);
        for (const auto& s : m.body) declVisitStmtMentions(s, out);
    }
    for (const auto& g : ownParsed.globals) declVisitStmtMentions(g, out);
    for (const auto& c : ownParsed.classes) {
        if (!c.baseName.empty()) out.insert(c.baseName);
        for (const auto& f : c.fields) {
            if (!f.typeName.empty()) out.insert(f.typeName);
            if (f.hasInitializer) declVisitExprMentions(f.initializer, out);
        }
        for (const auto& m : c.methods) {
            if (!m.returnType.empty()) out.insert(m.returnType);
            for (const auto& p : m.parameters)
                if (!p.typeName.empty()) out.insert(p.typeName);
            for (const auto& s : m.body) declVisitStmtMentions(s, out);
        }
    }
    for (const auto& s : ownParsed.structures)
        for (const auto& f : s.fields) {
            if (!f.typeName.empty()) out.insert(f.typeName);
            if (f.hasInitializer) declVisitExprMentions(f.initializer, out);
        }
    for (const auto& e : ownParsed.enums)
        for (const auto& m : e.members)
            if (m.hasExpression) declVisitExprMentions(m.expression, out);
    for (const auto& d : ownParsed.interfaceClasses) {
        if (!d.baseName.empty()) out.insert(d.baseName);
        for (const auto& m : d.methods) {
            if (!m.returnType.empty()) out.insert(m.returnType);
            for (const auto& p : m.parameters)
                if (!p.typeName.empty()) out.insert(p.typeName);
        }
    }
    for (const auto& a : ownParsed.aliases)
        if (!a.typeName.empty()) out.insert(a.typeName);
    for (const auto& l : ownParsed.layouts) {
        if (!l.returnType.empty()) out.insert(l.returnType);
        for (const auto& p : l.parameters)
            if (!p.typeName.empty()) out.insert(p.typeName);
        for (const auto& s : l.body) declVisitStmtMentions(s, out);
    }
    for (const auto& e : ownParsed.events)
        for (const auto& s : e.body) declVisitStmtMentions(s, out);
}

// ---- decl-index.json (disk; preheat only, never a correctness input) ----

static const int kDeclIndexVersion = 1;

struct DeclIndex {
    bool present = false;
    std::string configHash;
    std::vector<std::string> constructed;
    // file -> (imports hash, decls)
    std::map<std::string, std::pair<std::string, std::vector<DeclEntry>>> files;
    std::map<std::string, DeclTuRefs> tus;
};

// Minimal strict JSON reader for exactly this schema. Any malformed input
// fails the whole read (the caller then treats the index as absent).
struct DeclJsonVal {
    enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
    bool boolean = false;
    std::string str;  // Str: decoded string; Num: raw number text
    std::vector<DeclJsonVal> arr;
    std::vector<std::pair<std::string, DeclJsonVal>> obj;
    const DeclJsonVal* find(const std::string& key) const {
        if (kind != Obj) return nullptr;
        for (const auto& kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

struct DeclJsonParser {
    const std::string& text;
    size_t pos = 0;
    int depth = 0;
    explicit DeclJsonParser(const std::string& t) : text(t) {}
    bool parse(DeclJsonVal& out) {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return pos == text.size();
    }
    void skipWs() {
        while (pos < text.size() &&
               (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r'))
            ++pos;
    }
    bool parseValue(DeclJsonVal& out) {
        if (depth > 32 || pos >= text.size()) return false;
        skipWs();
        if (pos >= text.size()) return false;
        const char c = text[pos];
        if (c == '{') return parseObj(out);
        if (c == '[') return parseArr(out);
        if (c == '"') {
            std::string s;
            if (!parseString(s)) return false;
            out.kind = DeclJsonVal::Str;
            out.str = s;
            return true;
        }
        if (c == 't') {
            if (text.compare(pos, 4, "true") != 0) return false;
            pos += 4;
            out.kind = DeclJsonVal::Bool;
            out.boolean = true;
            return true;
        }
        if (c == 'f') {
            if (text.compare(pos, 5, "false") != 0) return false;
            pos += 5;
            out.kind = DeclJsonVal::Bool;
            out.boolean = false;
            return true;
        }
        if (c == 'n') {
            if (text.compare(pos, 4, "null") != 0) return false;
            pos += 4;
            out.kind = DeclJsonVal::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const size_t start = pos;
            if (text[pos] == '-') ++pos;
            while (pos < text.size() &&
                   ((text[pos] >= '0' && text[pos] <= '9') || text[pos] == '.' ||
                    text[pos] == 'e' || text[pos] == 'E' || text[pos] == '+' || text[pos] == '-'))
                ++pos;
            if (pos == start) return false;
            out.kind = DeclJsonVal::Num;
            out.str = text.substr(start, pos - start);
            return true;
        }
        return false;
    }
    bool parseString(std::string& out) {
        if (text[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < text.size()) {
            const char c = text[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= text.size()) return false;
                const char e = text[pos++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!parseHex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos + 6 > text.size() || text[pos] != '\\' || text[pos + 1] != 'u')
                                return false;
                            pos += 2;
                            unsigned lo = 0;
                            if (!parseHex4(lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            return false;
                        }
                        if (cp < 0x80) {
                            out.push_back((char)cp);
                        } else if (cp < 0x800) {
                            out.push_back((char)(0xC0 | (cp >> 6)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (cp >> 12)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else if ((unsigned char)c < 0x20) {
                return false;
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parseHex4(unsigned& cp) {
        if (pos + 4 > text.size()) return false;
        cp = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text[pos++];
            cp *= 16;
            if (c >= '0' && c <= '9') cp += (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') cp += (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') cp += (unsigned)(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool parseArr(DeclJsonVal& out) {
        ++pos;  // '['
        ++depth;
        out.kind = DeclJsonVal::Arr;
        out.arr.clear();
        skipWs();
        if (pos < text.size() && text[pos] == ']') {
            ++pos;
            --depth;
            return true;
        }
        for (;;) {
            DeclJsonVal item;
            if (!parseValue(item)) {
                --depth;
                return false;
            }
            out.arr.push_back(std::move(item));
            skipWs();
            if (pos >= text.size()) {
                --depth;
                return false;
            }
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == ']') {
                ++pos;
                --depth;
                return true;
            }
            --depth;
            return false;
        }
    }
    bool parseObj(DeclJsonVal& out) {
        ++pos;  // '{'
        ++depth;
        out.kind = DeclJsonVal::Obj;
        out.obj.clear();
        skipWs();
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            --depth;
            return true;
        }
        for (;;) {
            skipWs();
            std::string key;
            if (!parseString(key)) {
                --depth;
                return false;
            }
            skipWs();
            if (pos >= text.size() || text[pos] != ':') {
                --depth;
                return false;
            }
            ++pos;
            DeclJsonVal val;
            if (!parseValue(val)) {
                --depth;
                return false;
            }
            out.obj.emplace_back(std::move(key), std::move(val));
            skipWs();
            if (pos >= text.size()) {
                --depth;
                return false;
            }
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == '}') {
                ++pos;
                --depth;
                return true;
            }
            --depth;
            return false;
        }
    }
};

static bool declJsonStr(const DeclJsonVal* v, std::string& out) {
    if (!v || v->kind != DeclJsonVal::Str) return false;
    out = v->str;
    return true;
}

static bool declJsonStrArray(const DeclJsonVal* v, std::vector<std::string>& out) {
    if (!v || v->kind != DeclJsonVal::Arr) return false;
    out.clear();
    for (const auto& item : v->arr) {
        if (item.kind != DeclJsonVal::Str) return false;
        out.push_back(item.str);
    }
    return true;
}

static bool declJsonIsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

static bool declIndexLoad(const std::string& path, DeclIndex& out) {
    DeclIndex idx;
    try {
        if (!fileExists(path)) return false;
        const std::string text = readFile(path);
        if (text.size() > 64u * 1024u * 1024u) return false;
        DeclJsonVal root;
        DeclJsonParser parser(text);
        if (!parser.parse(root) || root.kind != DeclJsonVal::Obj) return false;
        const DeclJsonVal* ver = root.find("version");
        if (!ver || ver->kind != DeclJsonVal::Num) return false;
        long version = 0;
        try {
            version = std::stol(ver->str);
        } catch (const std::exception&) {
            return false;
        }
        if (version != kDeclIndexVersion) return false;
        if (!declJsonStr(root.find("config"), idx.configHash)) return false;
        if (!declJsonStrArray(root.find("constructed"), idx.constructed)) return false;
        const DeclJsonVal* files = root.find("files");
        if (!files || files->kind != DeclJsonVal::Arr) return false;
        for (const auto& fval : files->arr) {
            if (fval.kind != DeclJsonVal::Obj) return false;
            std::string fpath, fimports;
            if (!declJsonStr(fval.find("path"), fpath)) return false;
            if (!declJsonStr(fval.find("imports"), fimports)) return false;
            const DeclJsonVal* decls = fval.find("decls");
            if (!decls || decls->kind != DeclJsonVal::Arr) return false;
            std::vector<DeclEntry> entries;
            for (const auto& dval : decls->arr) {
                if (dval.kind != DeclJsonVal::Obj) return false;
                std::string kind, name, hash, sig, ext;
                if (!declJsonStr(dval.find("kind"), kind)) return false;
                if (!declJsonStr(dval.find("name"), name)) return false;
                if (!declJsonStr(dval.find("hash"), hash) || !declJsonIsHex64(hash)) return false;
                if (!declJsonStr(dval.find("sig"), sig)) return false;
                if (!sig.empty() && !declJsonIsHex64(sig)) return false;
                const DeclJsonVal* extV = dval.find("ext");
                if (extV && !declJsonStr(extV, ext)) return false;
                entries.push_back(DeclEntry{DeclKey{fpath, kind, name}, hash, sig, ext});
            }
            idx.files[fpath] = std::make_pair(fimports, entries);
        }
        const DeclJsonVal* tus = root.find("tus");
        if (!tus || tus->kind != DeclJsonVal::Arr) return false;
        for (const auto& tval : tus->arr) {
            if (tval.kind != DeclJsonVal::Obj) return false;
            std::string tpath;
            if (!declJsonStr(tval.find("path"), tpath)) return false;
            DeclTuRefs refs;
            std::vector<std::string> tmp;
            if (!declJsonStrArray(tval.find("symbols"), tmp)) return false;
            refs.symbols = std::set<std::string>(tmp.begin(), tmp.end());
            if (!declJsonStrArray(tval.find("types"), tmp)) return false;
            refs.types = std::set<std::string>(tmp.begin(), tmp.end());
            if (!declJsonStrArray(tval.find("fields"), tmp)) return false;
            refs.fields = std::set<std::string>(tmp.begin(), tmp.end());
            if (!declJsonStrArray(tval.find("mentioned"), tmp)) return false;
            refs.mentioned = std::set<std::string>(tmp.begin(), tmp.end());
            if (!declJsonStrArray(tval.find("files"), tmp)) return false;
            refs.files = std::set<std::string>(tmp.begin(), tmp.end());
            const DeclJsonVal* embeds = tval.find("embeds");
            if (!embeds || embeds->kind != DeclJsonVal::Arr) return false;
            for (const auto& eval : embeds->arr) {
                if (eval.kind != DeclJsonVal::Obj) return false;
                std::string epath, ehash;
                if (!declJsonStr(eval.find("path"), epath)) return false;
                if (!declJsonStr(eval.find("hash"), ehash) || !declJsonIsHex64(ehash)) return false;
                refs.embeds[epath] = ehash;
            }
            idx.tus[tpath] = refs;
        }
    } catch (const std::exception&) {
        return false;
    }
    idx.present = true;
    out = idx;
    return true;
}

static bool declIndexSave(const std::string& path, const std::string& configHash,
                          const DeclTable& table,
                          const std::map<std::string, DeclTuRefs>& tus) {
    try {
        std::string j = "{\n  \"version\": 1,\n";
        j += "  \"config\": \"" + apkSidecarJsonEscape(configHash) + "\",\n";
        j += "  \"constructed\": [";
        bool first = true;
        for (const auto& c : table.constructed) {
            if (!first) j += ", ";
            first = false;
            j += "\"" + apkSidecarJsonEscape(c) + "\"";
        }
        j += "],\n  \"files\": [\n";
        first = true;
        for (const auto& kv : table.byFile) {
            if (!first) j += ",\n";
            first = false;
            const auto imp = table.importsHash.find(kv.first);
            j += "    {\"path\": \"" + apkSidecarJsonEscape(kv.first) + "\", \"imports\": \"" +
                 apkSidecarJsonEscape(imp == table.importsHash.end() ? std::string() : imp->second) +
                 "\", \"decls\": [";
            bool firstD = true;
            for (const auto& e : kv.second) {
                if (!firstD) j += ", ";
                firstD = false;
                j += "{\"kind\": \"" + apkSidecarJsonEscape(e.key.kind) + "\", \"name\": \"" +
                     apkSidecarJsonEscape(e.key.name) + "\", \"hash\": \"" + e.hash +
                     "\", \"sig\": \"" + e.sigHash + "\", \"ext\": \"" + apkSidecarJsonEscape(e.ext) + "\"}";
            }
            j += "]}";
        }
        j += "\n  ],\n  \"tus\": [\n";
        first = true;
        for (const auto& kv : tus) {
            if (!first) j += ",\n";
            first = false;
            auto arrStr = [](const std::set<std::string>& s) {
                std::string o = "[";
                bool f = true;
                for (const auto& x : s) {
                    if (!f) o += ", ";
                    f = false;
                    o += "\"" + apkSidecarJsonEscape(x) + "\"";
                }
                o += "]";
                return o;
            };
            j += "    {\"path\": \"" + apkSidecarJsonEscape(kv.first) +
                 "\", \"symbols\": " + arrStr(kv.second.symbols) +
                 ", \"types\": " + arrStr(kv.second.types) +
                 ", \"fields\": " + arrStr(kv.second.fields) +
                 ", \"mentioned\": " + arrStr(kv.second.mentioned) +
                 ", \"files\": " + arrStr(kv.second.files) + ", \"embeds\": [";
            bool firstE = true;
            for (const auto& ev : kv.second.embeds) {
                if (!firstE) j += ", ";
                firstE = false;
                j += "{\"path\": \"" + apkSidecarJsonEscape(ev.first) + "\", \"hash\": \"" + ev.second + "\"}";
            }
            j += "]}";
        }
        j += "\n  ]\n}\n";
        writeFileAtomic(path, j, false);  // cache entry, not durable (like .meta)
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// Name maps for the PREVIOUS index (removed declarations resolve here, so a
// TU that referenced a deleted declaration is still invalidated).
struct DeclPrevMaps {
    std::map<std::string, std::vector<DeclKey>> byName;
    std::map<std::string, std::vector<DeclKey>> byTypeName;
    std::vector<DeclKey> eventDecls;
};

static DeclPrevMaps declBuildPrevMaps(const DeclIndex& prev) {
    DeclPrevMaps maps;
    for (const auto& kv : prev.files) {
        for (const auto& e : kv.second.second) {
            const DeclKey& key = e.key;
            auto addName = [&](const std::string& n) {
                if (!n.empty()) maps.byName[n].push_back(key);
            };
            if (key.kind == "method" || key.kind == "global" || key.kind == "layout") {
                addName(key.name);
                addName(cnMangleAbiSymbol(key.name));
                if (!e.ext.empty()) {
                    addName(e.ext);
                    addName(cnMangleAbiSymbol(e.ext));
                }
            } else if (key.kind == "struct" || key.kind == "enum" || key.kind == "class" ||
                       key.kind == "iface" || key.kind == "alias") {
                addName(key.name);
                maps.byTypeName[key.name].push_back(key);
            } else if (key.kind == "event") {
                maps.eventDecls.push_back(key);
            }
        }
    }
    return maps;
}

// ---- Dirty computation ----

struct DeclDirty {
    std::set<DeclKey> dirtyDecls;
    std::set<std::string> dirtyTus;  // TU paths as listed in aster.proj
    bool allDirty = false;
    std::string reason;
    size_t changedDecls = 0;
    size_t sigChangedDecls = 0;
};

static DeclDirty declComputeDirty(const DeclTable& cur, const DeclIndex& prev,
                                  const std::vector<std::string>& tuPaths,
                                  const std::map<std::string, std::string>& packageOwners,
                                  const std::map<std::string, std::string>& fileImportOwners,
                                  const std::string& configHash) {
    DeclDirty result;
    auto markAll = [&](const std::string& reason) {
        result.allDirty = true;
        result.reason = reason;
        for (const auto& tu : tuPaths) result.dirtyTus.insert(tu);
        return result;
    };
    if (!prev.present) return markAll("no previous decl index");
    if (prev.configHash != configHash) return markAll("aster.proj changed");
    if (cur.byFile.count("")) return markAll("declaration without a source file");
    {
        std::set<std::string> prevConstructed(prev.constructed.begin(), prev.constructed.end());
        if (prevConstructed != cur.constructed)
            return markAll("constructed-class set changed");
    }
    // Canonical path maps: the table spells files as the merged program does,
    // owners spell them as the package loader does; compare canonically.
    std::map<std::string, std::string> canonTu, canonPkg, canonFile;
    for (const auto& tu : tuPaths) canonTu[cnCanonicalPath(tu)] = tu;
    for (const auto& kv : packageOwners) canonPkg[cnCanonicalPath(kv.first)] = kv.second;
    for (const auto& kv : fileImportOwners) canonFile[cnCanonicalPath(kv.first)] = kv.second;
    auto ownerOf = [&](const std::string& file, std::string& owner) -> bool {
        const std::string canon = cnCanonicalPath(file);
        const auto tu = canonTu.find(canon);
        if (tu != canonTu.end()) {
            owner = tu->second;
            return true;
        }
        const auto pkg = canonPkg.find(canon);
        if (pkg != canonPkg.end()) {
            owner = pkg->second;
            return true;
        }
        const auto imp = canonFile.find(canon);
        if (imp != canonFile.end()) {
            owner = imp->second;
            return true;
        }
        return false;
    };

    const DeclPrevMaps prevMaps = declBuildPrevMaps(prev);
    std::set<DeclKey> dirty = result.dirtyDecls;
    std::set<std::string> removedFiles;
    std::vector<DeclKey> addedDecls;
    size_t sigChanged = 0;
    auto declId = [](const DeclEntry& e) { return e.key.kind + "\n" + e.key.name; };
    // Files in the previous index but not the current program: every decl removed.
    for (const auto& kv : prev.files) {
        if (cur.byFile.count(kv.first)) continue;
        removedFiles.insert(kv.first);
        for (const auto& e : kv.second.second) dirty.insert(e.key);
    }
    for (const auto& kv : cur.byFile) {
        const std::string& file = kv.first;
        const auto prevFile = prev.files.find(file);
        if (prevFile == prev.files.end()) {
            for (const auto& e : kv.second) {
                dirty.insert(e.key);
                addedDecls.push_back(e.key);
            }
            continue;
        }
        // Import-list change: every decl in the file counts as changed
        // (resolution of its bodies may have moved). Unknown ("") means the
        // file is not a project source; those files are hash-checked on reuse
        // instead, so their import lists are not tracked here.
        const std::string& curImp = cur.importsHash.count(file) ? cur.importsHash.at(file) : std::string();
        const std::string& prevImp = prevFile->second.first;
        const bool importsChanged = !curImp.empty() && !prevImp.empty() && curImp != prevImp;
        std::map<std::string, const DeclEntry*> prevById;
        for (const auto& e : prevFile->second.second) prevById[declId(e)] = &e;
        std::set<std::string> curIds;
        for (const auto& e : kv.second) {
            curIds.insert(declId(e));
            const auto found = prevById.find(declId(e));
            if (found == prevById.end()) {
                dirty.insert(e.key);
                addedDecls.push_back(e.key);
                continue;
            }
            if (importsChanged || found->second->hash != e.hash) {
                dirty.insert(e.key);
                if (!importsChanged && found->second->hash != e.hash &&
                    !e.sigHash.empty() && found->second->sigHash != e.sigHash)
                    ++sigChanged;
            }
        }
        for (const auto& e : prevFile->second.second) {
            if (!curIds.count(declId(e))) {
                dirty.insert(e.key);
                removedFiles.insert(file);
            }
        }
    }
    result.changedDecls = dirty.size();
    result.sigChangedDecls = sigChanged;
    // Type closure: a changed type pulls in every type whose fields, alias
    // target or base mention it (exactly, or as a substring of a compound
    // spelling like "ptr<T>" that is not itself a known type name).
    {
        std::set<std::string> closure;
        for (const auto& key : dirty)
            if (key.kind == "struct" || key.kind == "enum" || key.kind == "class" ||
                key.kind == "iface" || key.kind == "alias")
                closure.insert(key.name);
        bool grew = true;
        while (grew) {
            grew = false;
            for (const auto& edge : cur.typeEdges) {
                if (closure.count(edge.first)) continue;
                for (const auto& ref : edge.second) {
                    bool hits = false;
                    if (closure.count(ref)) {
                        hits = true;
                    } else if (!cur.byTypeName.count(ref)) {
                        for (const auto& name : closure) {
                            if (ref.find(name) != std::string::npos) {
                                hits = true;
                                break;
                            }
                        }
                    }
                    if (hits) {
                        closure.insert(edge.first);
                        grew = true;
                        break;
                    }
                }
            }
        }
        for (const auto& name : closure)
            declAddTypeKeys(cur.byTypeName, name, dirty);
    }
    result.dirtyDecls = dirty;
    // Defining/owning TU of every dirty declaration.
    for (const auto& key : dirty) {
        std::string owner;
        if (!ownerOf(key.file, owner)) return markAll("declaration owner unknown for " + key.file);
        result.dirtyTus.insert(owner);
    }
    // Added declarations whose names collide with names some TU references:
    // resolution may have moved for those TUs.
    {
        std::set<std::string> addedNames;
        for (const auto& key : addedDecls) {
            const auto found = cur.answerNames.find(key);
            if (found != cur.answerNames.end())
                for (const auto& n : found->second) addedNames.insert(n);
        }
        const bool addedEvent = [&] {
            for (const auto& key : addedDecls)
                if (key.kind == "event") return true;
            return false;
        }();
        for (const auto& kv : prev.tus) {
            const DeclTuRefs& refs = kv.second;
            bool hit = false;
            for (const auto& n : refs.symbols)
                if (addedNames.count(n)) {
                    hit = true;
                    break;
                }
            if (!hit)
                for (const auto& n : refs.mentioned)
                    if (addedNames.count(n)) {
                        hit = true;
                        break;
                    }
            if (!hit)
                for (const auto& n : refs.types)
                    if (addedNames.count(n)) {
                        hit = true;
                        break;
                    }
            if (!hit && addedEvent)
                for (const auto& n : refs.symbols)
                    if (n.rfind("__aster_evt_", 0) == 0) {
                        hit = true;
                        break;
                    }
            if (hit) result.dirtyTus.insert(kv.first);
        }
    }
    // Per-TU references against the dirty set (current maps, then previous
    // maps for removed declarations).
    for (const auto& kv : prev.tus) {
        const std::string& tu = kv.first;
        if (result.dirtyTus.count(tu)) continue;
        const DeclTuRefs& refs = kv.second;
        bool hit = false;
        for (const auto& sym : refs.symbols) {
            std::set<DeclKey> keys;
            declResolveInTable(sym, cur.byName, cur.byTypeName, cur.eventDecls, keys);
            declResolveInTable(sym, prevMaps.byName, prevMaps.byTypeName, prevMaps.eventDecls, keys);
            for (const auto& key : keys)
                if (dirty.count(key)) {
                    hit = true;
                    break;
                }
            if (hit) break;
        }
        if (!hit)
            for (const auto& typeName : refs.types) {
                std::set<DeclKey> keys;
                declAddTypeKeys(cur.byTypeName, typeName, keys);
                declAddTypeKeys(prevMaps.byTypeName, typeName, keys);
                for (const auto& key : keys)
                    if (dirty.count(key)) {
                        hit = true;
                        break;
                    }
                if (hit) break;
            }
        if (!hit)
            for (const auto& field : refs.fields) {
                const size_t dot = field.find('.');
                if (dot == std::string::npos) continue;
                const std::string typeName = field.substr(0, dot);
                std::set<DeclKey> keys;
                declAddTypeKeys(cur.byTypeName, typeName, keys);
                declAddTypeKeys(prevMaps.byTypeName, typeName, keys);
                for (const auto& key : keys)
                    if (dirty.count(key)) {
                        hit = true;
                        break;
                    }
                if (hit) break;
            }
        if (!hit)
            for (const auto& name : refs.mentioned) {
                std::set<DeclKey> keys;
                declAddNameKeys(cur.byName, name, keys);
                declAddNameKeys(prevMaps.byName, name, keys);
                // A mentioned layout node name resolves through the layout map.
                const auto nodes = cur.byNodeName.find(name);
                if (nodes != cur.byNodeName.end())
                    for (const auto& key : nodes->second) keys.insert(key);
                for (const auto& key : keys)
                    if (dirty.count(key)) {
                        hit = true;
                        break;
                    }
                if (hit) break;
            }
        if (!hit)
            for (const auto& depFile : refs.files)
                if (removedFiles.count(depFile)) {
                    hit = true;
                    break;
                }
        if (!hit)
            for (const auto& embed : refs.embeds) {
                std::string currentHash;
                bool ok = false;
                try {
                    if (fileExists(embed.first)) {
                        currentHash = sha256Hex(readFile(embed.first));
                        ok = true;
                    }
                } catch (const std::exception&) {
                    ok = false;
                }
                if (!ok || currentHash != embed.second) {
                    hit = true;
                    break;
                }
            }
        if (hit) result.dirtyTus.insert(tu);
    }
    // TUs with no previous refs entry (new TU, or an index that predates them).
    for (const auto& tu : tuPaths)
        if (!prev.tus.count(tu)) result.dirtyTus.insert(tu);
    result.reason = std::to_string(result.changedDecls) + " decls changed (" +
                    std::to_string(result.sigChangedDecls) + " signature), " +
                    std::to_string(result.dirtyTus.size()) + " of " +
                    std::to_string(tuPaths.size()) + " TUs dirty";
    return result;
}

static std::string cachedCnProjectObject(const CnPerSourceContext& ctx,
                                         const aster_cn::Program& ownParsed,
                                         const std::string& sp, uint64_t poolSalt,
                                         int& compiled, int& reused, bool noCache,
                                         std::string* objHashOut = nullptr,
                                         // Phase 2: filled on the compile path with this
                                         // TU's fresh references (symbols/types/fields/
                                         // mentioned/deps/embeds); untouched on reuse.
                                         DeclTuRefs* freshRefsOut = nullptr) {
    const std::string src = readFile(sp);
    const std::string srcHash = sha256Hex(src);
    // C-1: the shared-object flag is part of the cache flags (like the
    // mainline project flags' "p"): an object compiled for an exe link
    // (main aliased to _start, non-PIC) must never be reused for an APK
    // link, and vice versa. Existing bilingual caches miss once.
    const std::string flags = std::string(ctx.dbg ? "g" : "-") + std::string(ctx.bc ? "b" : "-") +
        std::string(ctx.sharedObject ? "p" : "-") + "|" + std::to_string(ctx.page) +
        "|" + std::to_string(ctx.maxParseDepth) + "|" + std::to_string(ctx.maxLoweringDepth);
    const std::string key = sha256Hex(std::string(kVersion) + "|cn|" + flags + "|" + sp + "|" +
                                      ctx.langHash + "|" + ctx.constructedHash + "|" + ctx.keySalt +
                                      "|" + ctx.ownersHash);
    const std::string objPath = ctx.cacheDir + "/cn-" + key + ".o";
    const std::string metaPath = ctx.cacheDir + "/cn-" + key + ".meta";
    bool reuse = false;
    // Phase 2: when decl invalidation is on, the dirty set is authoritative.
    // A dirty TU must not reuse through the normal check: the cause of its
    // dirtiness may leave every .meta input hash untouched (an aster.proj
    // change is not a .meta input at all, and a newly added declaration can
    // move name resolution for a TU whose dep files did not change), so a
    // normal-reuse success would silently keep a stale object. Clean TUs
    // keep the fast normal path; the decl-aware branch below handles the
    // not-dirty-but-hash-moved case (e.g. a comment edit).
    const bool declDirtyTu = ctx.declEnabled && ctx.declDirtyTus &&
                             ctx.declDirtyTus->count(sp) != 0;
    if (!noCache && !declDirtyTu && fileExists(objPath) && fileExists(metaPath))
        reuse = readProjectCacheMetaForReuse(metaPath, objPath, flags, sp, srcHash, objHashOut);
    // Phase 2: a TU the decl decision cleared may reuse its object even
    // though a source/dep hash moved (a comment edit, or an unrelated
    // declaration's edit, in a file it depends on). Version, flags and the
    // object hash still validate, and non-project-source dep lines are
    // still hash-checked inside the decl-aware read.
    if (!reuse && !noCache && ctx.declEnabled && ctx.declDirtyTus &&
        ctx.declSkipDepFiles && !declDirtyTu &&
        fileExists(objPath) && fileExists(metaPath))
        reuse = readProjectCacheMetaForReuse(metaPath, objPath, flags, sp, srcHash, objHashOut,
                                             ctx.declSkipDepFiles);
    if (reuse) {
        ++reused;
        return readFile(objPath).empty() ? std::string() : objPath;
    }
    // B-P2: the assets this TU embeds are build inputs too — an edit to
    // one must recompile the TU, like an edit to a foreign source.
    // cnEmbedFile records each read in g_buildDeps (the mainline rule);
    // clear it here so the entries below are exactly this TU's reads.
    g_buildDeps.clear();
    // Phase 2: same discipline for the field-access set (see g_buildDeps).
    g_cnEmittedFieldAccesses.clear();
    std::vector<Global> globals;
    std::vector<Function> functions = cnProgramToAster(*ctx.program, globals, true, sp, false,
        &ctx.forceConstructedClasses, poolSalt, &ctx.packageFileOwners, &ctx.fileImportOwners,
        0, ctx.programPreprocessed,
        ctx.registryKey.empty() ? nullptr : &ctx.registryKey, ctx.sourceLanguages);
    // Take this TU's embed reads before the next TU's lowering
    // overwrites them, then clear so nothing leaks across TUs.
    const std::map<std::string, std::string> embedDeps = g_buildDeps;
    g_buildDeps.clear();
    // Phase 2: same snapshot for the field accesses this TU's lowering made.
    const std::set<std::string> fieldAccesses = g_cnEmittedFieldAccesses;
    g_cnEmittedFieldAccesses.clear();
    std::set<std::string> referencedSymbols, referencedTypes;
    cnCollectEmittedReferences(functions, globals, referencedSymbols, referencedTypes);
    const std::set<std::string> depFiles =
        cnForeignSourcesForTu(ctx, sp, ownParsed, referencedSymbols, referencedTypes);
    // Phase 2: the fresh references the next build's dirty computation
    // runs on. Reused TUs keep their previous entry (their declarations
    // did not change, so neither did their references).
    if (freshRefsOut) {
        std::set<std::string> mentioned;
        declCollectMentioned(ownParsed, mentioned);
        freshRefsOut->symbols = referencedSymbols;
        freshRefsOut->types = referencedTypes;
        freshRefsOut->fields = fieldAccesses;
        freshRefsOut->mentioned = std::move(mentioned);
        freshRefsOut->files = depFiles;
        for (const auto& dep : embedDeps)
            if (fileExists(dep.first)) freshRefsOut->embeds[dep.first] = dep.second;
    }
    cnAddExternalStubs(functions, globals, *ctx.program, referencedSymbols);
    std::vector<CompiledFunction> compiledFns =
        compileProgram(functions, globals, ctx.sharedObject, true, ctx.bc, ctx.dbg);
    bool emptyTu = compiledFns.empty();
    if (emptyTu) {
        // A TU with only constant-initialised globals still owns storage
        // the link needs; keep it alive with a dummy function (the bilingual
        // link runs without GC, so the dummy stays in the binary — it is a
        // single RET and never called).
        bool hasRealGlobal = false;
        for (const auto& g : globals) if (!g.external) { hasRealGlobal = true; break; }
        if (hasRealGlobal) {
            Function keepalive;
            keepalive.name = "__aster_cn_tu_keepalive_" + key.substr(0, 16);
            keepalive.retType = Ty::Void;
            keepalive.body.emplace_back(Stmt::Return);
            functions.push_back(std::move(keepalive));
            compiledFns = compileProgram(functions, globals, ctx.sharedObject, true, ctx.bc, ctx.dbg);
            emptyTu = compiledFns.empty();
        }
    }
    std::map<std::string, std::string> depHashes;
    for (const auto& dep : depFiles)
        if (fileExists(dep)) depHashes[dep] = sha256Hex(readFile(dep));
    // B-P2: the embedded assets, with the hash recorded when they were
    // read (an asset that vanished since is dropped — the reuse check
    // fails closed on a missing dep file anyway).
    for (const auto& dep : embedDeps)
        if (fileExists(dep.first)) depHashes[dep.first] = dep.second;
    if (emptyTu) {
        const std::string tmp = mkTempPath(ctx.cacheDir, ".aster-tmp");
        if (std::rename(tmp.c_str(), objPath.c_str()) != 0) {
            const int e = errno;
            std::remove(tmp.c_str());
            throw Error("cannot move " + tmp + " into place: " + std::strerror(e));
        }
        writeFileAtomic(metaPath, projectCacheMetaText(flags, sp, srcHash, sha256Hex(std::string()),
                                                       depHashes),
                        false);  // Step 4: cache meta, not durable (hash-gated reuse).
        ++compiled;
        // Phase 0: an empty TU still owns an (empty) object whose hash the
        // fast-path fingerprint needs.
        if (objHashOut) *objHashOut = sha256Hex(std::string());
        return std::string();
    }
    DebugLineBlob debugLine;
    DebugInfoBlob debugInfo;
    EhFrameBlob ehFrame;
    if (ctx.dbg) {
        const ObjectLayout layout = layoutObject(compiledFns, globals);
        const size_t slash = sp.find_last_of('/');
        debugLine = encodeDebugLine(layout.lineRows, layout.ins.size() * 4,
                                    slash == std::string::npos ? std::string() : sp.substr(0, slash),
                                    baseNameOf(sp));
        debugInfo = encodeDebugInfo(layout, compiledFns, functions, globals,
                                    slash == std::string::npos ? std::string() : sp.substr(0, slash),
                                    baseNameOf(sp));
        ehFrame = encodeEhFrame(layout, compiledFns);
    }
    const std::string tmp = mkTempPath(ctx.cacheDir, ".aster-tmp");
    // C-1: pic=true for an APK project (keeps source-level names, no main
    // -> _start aliasing); linkSharedObjects refuses a _start definition.
    writeObject(tmp, compiledFns, globals, ctx.sharedObject, debugLine, debugInfo, ehFrame);
    const std::string objBytes = readFile(tmp);
    if (std::rename(tmp.c_str(), objPath.c_str()) != 0) {
        const int e = errno;
        std::remove(tmp.c_str());
        throw Error("cannot move " + tmp + " into place: " + std::strerror(e));
    }
    // Phase 0: the object bytes are hashed once for the meta; the same hash
    // is handed back so the fast-path fingerprint does not re-read the file.
    const std::string objHash = sha256Hex(objBytes);
    writeFileAtomic(metaPath, projectCacheMetaText(flags, sp, srcHash, objHash, depHashes),
                    false);  // Step 4: cache meta, not durable (hash-gated reuse).
    ++compiled;
    if (objHashOut) *objHashOut = objHash;
    return objPath;
}

struct CnStableValueCandidate {
    std::string path;
    std::string englishDescription;
    std::string chineseDescription;
    unsigned line = 0;
    unsigned column = 0;
};

struct CnStableValueWarning {
    unsigned line = 0;
    unsigned column = 0;
    std::string message;
};

static bool cnStoragePath(const aster_cn::Expression& expression, std::string& path) {
    if (expression.kind == "Identifier") {
        path = expression.value;
        return true;
    }
    if (expression.kind == "Member" && expression.children.size() == 2 &&
        expression.children[1].kind == "Identifier") {
        if (!cnStoragePath(expression.children[0], path)) return false;
        path += "." + expression.children[1].value;
        return true;
    }
    if (expression.kind == "Index" && expression.children.size() == 2) {
        if (!cnStoragePath(expression.children[0], path)) return false;
        path += "[]";
        return true;
    }
    return false;
}

static void cnCollectAddressEscapes(const aster_cn::Expression& expression,
                                    std::vector<std::string>& escaped) {
    if (expression.kind == "Unary" && expression.value == "&" &&
        expression.children.size() == 1) {
        std::string path;
        if (cnStoragePath(expression.children[0], path)) escaped.push_back(std::move(path));
    }
    for (const auto& child : expression.children)
        cnCollectAddressEscapes(child, escaped);
}

static void cnCollectArrayValueUses(const aster_cn::Expression& expression,
                                   std::vector<std::string>& uses,
                                   bool isArrayBase = false) {
    if (!isArrayBase) {
        std::string path;
        if (cnStoragePath(expression, path)) uses.push_back(std::move(path));
    }
    if (expression.kind == "Index" && expression.children.size() == 2) {
        cnCollectArrayValueUses(expression.children[0], uses, true);
        cnCollectArrayValueUses(expression.children[1], uses);
        return;
    }
    for (const auto& child : expression.children)
        cnCollectArrayValueUses(child, uses, isArrayBase);
}

static void cnCollectStableValueFacts(const std::vector<aster_cn::Statement>& statements,
                                      std::vector<std::string>& assigned,
                                      std::vector<std::string>& escaped,
                                      std::vector<std::string>& arrayValueUses) {
    for (const auto& statement : statements) {
        if (statement.kind == "AssignmentStatement" &&
            statement.expression.kind == "Assignment" &&
            !statement.expression.children.empty()) {
            std::string path;
            if (cnStoragePath(statement.expression.children.front(), path))
                assigned.push_back(std::move(path));
        }
        cnCollectAddressEscapes(statement.expression, escaped);
        cnCollectArrayValueUses(statement.expression, arrayValueUses);
        for (const auto& expression : statement.expressions)
            cnCollectAddressEscapes(expression, escaped);
        for (const auto& expression : statement.expressions)
            cnCollectArrayValueUses(expression, arrayValueUses);
        for (const auto& condition : statement.conditions) {
            cnCollectAddressEscapes(condition, escaped);
            cnCollectArrayValueUses(condition, arrayValueUses);
        }
        for (const auto& arm : statement.caseValues) {
            for (const auto& expression : arm) {
                cnCollectAddressEscapes(expression, escaped);
                cnCollectArrayValueUses(expression, arrayValueUses);
            }
        }
        if (statement.kind == "EnumLoopStatement") {
            std::string path;
            if (statement.hasExpression && cnStoragePath(statement.expression, path))
                escaped.push_back(std::move(path));
        }
        cnCollectStableValueFacts(statement.body, assigned, escaped, arrayValueUses);
        for (const auto& branch : statement.branches)
            cnCollectStableValueFacts(branch, assigned, escaped, arrayValueUses);
        cnCollectStableValueFacts(statement.elseBody, assigned, escaped, arrayValueUses);
    }
}

static void cnCollectStableDeclarations(const std::vector<aster_cn::Statement>& statements,
                                        std::vector<CnStableValueCandidate>& candidates) {
    for (const auto& statement : statements) {
        if (statement.kind == "VariableDeclaration" && !statement.hasExpression) {
            const Ty type = cnBackendType(statement.typeName, statement.line, statement.column);
            if (type != Ty::Void) {
                if (cnIsInterfaceType(type)) continue;
                const std::string path = statement.arrayDimensions.empty()
                    ? statement.name : statement.name + "[]";
                const std::string shownPath = statement.arrayDimensions.empty()
                    ? statement.name : statement.name + "[*]";
                if (tyIsStruct(type) && !cnIsInterfaceType(type)) {
                    const auto addFields = [&](const auto& self, Ty structureType,
                                               const std::string& parentPath,
                                               const std::string& parentDisplay,
                                               unsigned depth) -> void {
                        if (!tyIsStruct(structureType) || depth > 64) return;
                        const StructDef& definition = structOf(structureType.sid);
                        for (const auto& field : definition.fields) {
                            if (definition.name == "字段信息" &&
                                (field.name == "name" || field.name == "value" ||
                                 field.name == "type")) continue;
                            const std::string fieldPath = parentPath + "." + field.name;
                            const std::string fieldDisplay = parentDisplay + "." + field.name;
                            if (tyIsStruct(field.ty) && !cnIsInterfaceType(field.ty)) {
                                self(self, field.ty,
                                     fieldPath + (field.len ? "[]" : ""),
                                     fieldDisplay + (field.len ? "[*]" : ""), depth + 1);
                            } else if (cnIsInterfaceType(field.ty)) {
                                continue;
                            } else {
                                candidates.push_back({fieldPath + (field.len ? "[]" : ""),
                                    "field '" + fieldDisplay + "'",
                                    "字段 '" + fieldDisplay + "'", statement.line,
                                    statement.column});
                            }
                        }
                    };
                    addFields(addFields, type, path, shownPath, 0);
                } else {
                    const std::string description = statement.arrayDimensions.empty()
                        ? "local variable '" + statement.name + "'"
                        : "local array '" + statement.name + "'";
                    const std::string chineseDescription = statement.arrayDimensions.empty()
                        ? "局部变量 '" + statement.name + "'"
                        : "局部数组 '" + statement.name + "'";
                    candidates.push_back({path, description, chineseDescription, statement.line,
                                          statement.column});
                }
            }
        }
        cnCollectStableDeclarations(statement.body, candidates);
        for (const auto& branch : statement.branches)
            cnCollectStableDeclarations(branch, candidates);
        cnCollectStableDeclarations(statement.elseBody, candidates);
    }
}

static bool cnStoragePathsOverlap(const std::string& left, const std::string& right) {
    if (left == right) return true;
    const auto ancestor = [](const std::string& parent, const std::string& child) {
        return child.size() > parent.size() && child.compare(0, parent.size(), parent) == 0 &&
               (child[parent.size()] == '.' || child[parent.size()] == '[');
    };
    return ancestor(left, right) || ancestor(right, left);
}

static std::vector<CnStableValueWarning> cnStableValueWarnings(
    const aster_cn::Program& program, aster_cn::Language language) {
    std::vector<CnStableValueWarning> warnings;
    for (const auto& method : program.methods) {
        std::vector<CnStableValueCandidate> candidates;
        cnCollectStableDeclarations(method.body, candidates);
        std::vector<std::string> assigned, escaped, arrayValueUses;
        cnCollectStableValueFacts(method.body, assigned, escaped, arrayValueUses);
        std::set<std::string> seen;
        for (const auto& candidate : candidates) {
            if (!seen.insert(candidate.path).second) continue;
            const bool modified = std::any_of(assigned.begin(), assigned.end(),
                [&](const std::string& path) {
                    return cnStoragePathsOverlap(candidate.path, path);
                });
            const bool addressEscaped = std::any_of(escaped.begin(), escaped.end(),
                [&](const std::string& path) {
                    return cnStoragePathsOverlap(candidate.path, path);
                });
            const size_t arrayMarker = candidate.path.find("[]");
            const bool arrayDecayed = arrayMarker != std::string::npos &&
                std::find(arrayValueUses.begin(), arrayValueUses.end(),
                          candidate.path.substr(0, arrayMarker)) != arrayValueUses.end();
            if (modified || addressEscaped || arrayDecayed) continue;
            const std::string description = language == aster_cn::Language::Zh
                ? candidate.chineseDescription : candidate.englishDescription;
            const std::string suffix = language == aster_cn::Language::Zh
                ? " 仅获得初始值，之后没有再次赋值，值保持不变"
                : " receives only its initial value and is never assigned again; its value remains unchanged";
            warnings.push_back({candidate.line, candidate.column,
                description + suffix});
        }
    }
    return warnings;
}
#endif

// ===================== Package format (stdlib §11) =====================
// A package is a manifest (machine-readable symbol index + content
// hashes) + the read-only canonical sources + a prebuilt object. The
// manifest is generated from the sources by `aster pack`, never
// hand-written, so it cannot drift from the code it describes.
struct PkgExport {
    std::string name;       // English name (always present)
    std::string nameZh;     // Chinese name, "" when the routine has none
    std::string kind;       // function | struct | enum | class | const | global
    std::string signature;
    std::string package;    // "standard" or "standard.text"
    std::string doc;        // the declaration's /** */ doc comment, Chinese text, "" when it has none
    std::string docEn;      // the same doc comment's English text, "" when it has none
};
struct PkgManifest {
    std::string name = "standard";
    std::string nameZh = "标准库";
    std::string version;
    std::vector<std::pair<std::string, std::string>> files;  // rel path -> sha256
    std::vector<PkgExport> exports;
};

// ---- Minimal JSON: one writer (manifest/complete output) and one reader
// (pack --check, complete, version lookup). No third-party dependency.
static std::string pkgJsonQuote(const std::string& s) {
    std::string out = "\"";
    for (const unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            const char* hex = "0123456789abcdef";
            out += "\\u00";
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        } else out.push_back((char)c);
    }
    out += "\"";
    return out;
}
static std::string pkgExportJson(const PkgExport& e) {
    return std::string("{\"name\": ") + pkgJsonQuote(e.name) +
        ", \"name_zh\": " + pkgJsonQuote(e.nameZh) +
        ", \"kind\": " + pkgJsonQuote(e.kind) +
        ", \"signature\": " + pkgJsonQuote(e.signature) +
        ", \"package\": " + pkgJsonQuote(e.package) +
        ", \"doc\": " + pkgJsonQuote(e.doc) +
        ", \"doc_en\": " + pkgJsonQuote(e.docEn) + "}";
}
static std::string pkgManifestJson(const PkgManifest& m) {
    std::string out = "{\n  \"name\": " + pkgJsonQuote(m.name) +
        ",\n  \"name_zh\": " + pkgJsonQuote(m.nameZh) +
        ",\n  \"version\": " + pkgJsonQuote(m.version) + ",\n  \"files\": [";
    for (size_t i = 0; i < m.files.size(); ++i) {
        if (i) out += ",";
        out += "\n    {\"path\": " + pkgJsonQuote(m.files[i].first) +
            ", \"sha256\": " + pkgJsonQuote(m.files[i].second) + "}";
    }
    out += m.files.empty() ? "],\n  \"exports\": [" : "\n  ],\n  \"exports\": [";
    for (size_t i = 0; i < m.exports.size(); ++i) {
        if (i) out += ",";
        out += "\n    " + pkgExportJson(m.exports[i]);
    }
    out += m.exports.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return out;
}
static void pkgAppendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) out.push_back((char)cp);
    else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}
struct PkgJson {
    enum class Kind { Null, Bool, Num, Str, Arr, Obj };
    Kind kind = Kind::Null;
    bool boolean = false;
    std::string str;  // Str value, or Num raw text
    std::vector<PkgJson> arr;
    std::vector<std::pair<std::string, PkgJson>> obj;
    const PkgJson* field(const std::string& key) const {
        if (kind != Kind::Obj) return nullptr;
        for (const auto& kv : obj) if (kv.first == key) return &kv.second;
        return nullptr;
    }
};
struct PkgJsonParser {
    const std::string& text;
    std::string where;
    size_t pos = 0;
    PkgJsonParser(const std::string& t, std::string w) : text(t), where(std::move(w)) {}
    [[noreturn]] void fail(const std::string& msg) const {
        throw Error(where + ": invalid JSON: " + msg);
    }
    void skipWs() {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' ||
                                     text[pos] == '\n' || text[pos] == '\r')) ++pos;
    }
    char peek() {
        skipWs();
        if (pos >= text.size()) fail("unexpected end of input");
        return text[pos];
    }
    unsigned parseHex4() {
        if (pos + 4 > text.size()) fail("truncated \\u escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text[pos++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else fail("bad hex digit in \\u escape");
        }
        return v;
    }
    std::string parseStringRaw() {
        if (pos >= text.size() || text[pos] != '"') fail("expected a string");
        ++pos;
        std::string out;
        while (pos < text.size()) {
            const unsigned char c = (unsigned char)text[pos++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos >= text.size()) fail("truncated escape");
                const char e = text[pos++];
                if (e == '"') out.push_back('"');
                else if (e == '\\') out.push_back('\\');
                else if (e == '/') out.push_back('/');
                else if (e == 'b') out.push_back('\b');
                else if (e == 'f') out.push_back('\f');
                else if (e == 'n') out.push_back('\n');
                else if (e == 'r') out.push_back('\r');
                else if (e == 't') out.push_back('\t');
                else if (e == 'u') {
                    unsigned cp = parseHex4();
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos + 1 < text.size() &&
                        text[pos] == '\\' && text[pos + 1] == 'u') {
                        pos += 2;
                        const unsigned lo = parseHex4();
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else fail("bad low surrogate in \\u escape");
                    }
                    pkgAppendUtf8(out, cp);
                } else fail(std::string("bad escape \\") + e);
            } else if (c < 0x20) fail("control character in string");
            else out.push_back((char)c);
        }
        fail("unterminated string");
    }
    PkgJson parseValue() {
        const char c = peek();
        PkgJson v;
        if (c == '"') { v.kind = PkgJson::Kind::Str; v.str = parseStringRaw(); return v; }
        if (c == '{') {
            ++pos;
            v.kind = PkgJson::Kind::Obj;
            if (peek() == '}') { ++pos; return v; }
            while (true) {
                if (peek() != '"') fail("expected an object key");
                std::string key = parseStringRaw();
                if (peek() != ':') fail("expected ':' after object key");
                ++pos;
                v.obj.emplace_back(std::move(key), parseValue());
                const char d = peek();
                if (d == ',') { ++pos; continue; }
                if (d == '}') { ++pos; return v; }
                fail("expected ',' or '}' in object");
            }
        }
        if (c == '[') {
            ++pos;
            v.kind = PkgJson::Kind::Arr;
            if (peek() == ']') { ++pos; return v; }
            while (true) {
                v.arr.push_back(parseValue());
                const char d = peek();
                if (d == ',') { ++pos; continue; }
                if (d == ']') { ++pos; return v; }
                fail("expected ',' or ']' in array");
            }
        }
        if (c == 't') {
            if (text.compare(pos, 4, "true") != 0) fail("bad literal");
            pos += 4; v.kind = PkgJson::Kind::Bool; v.boolean = true; return v;
        }
        if (c == 'f') {
            if (text.compare(pos, 5, "false") != 0) fail("bad literal");
            pos += 5; v.kind = PkgJson::Kind::Bool; v.boolean = false; return v;
        }
        if (c == 'n') {
            if (text.compare(pos, 4, "null") != 0) fail("bad literal");
            pos += 4; v.kind = PkgJson::Kind::Null; return v;
        }
        const size_t start = pos;
        if (pos < text.size() && text[pos] == '-') ++pos;
        while (pos < text.size() && ((text[pos] >= '0' && text[pos] <= '9') ||
               text[pos] == '.' || text[pos] == 'e' || text[pos] == 'E' ||
               text[pos] == '+' || text[pos] == '-')) ++pos;
        if (pos == start) fail("unexpected character");
        v.kind = PkgJson::Kind::Num;
        v.str = text.substr(start, pos - start);
        return v;
    }
    PkgJson parse() {
        PkgJson v = parseValue();
        skipWs();
        if (pos != text.size()) fail("trailing characters after value");
        return v;
    }
};
static std::string pkgJsonStringField(const PkgJson& obj, const std::string& key,
                                      const std::string& where) {
    const PkgJson* v = obj.field(key);
    if (!v || v->kind != PkgJson::Kind::Str)
        throw Error(where + ": manifest field \"" + key + "\" is missing or not a string");
    return v->str;
}
static PkgManifest pkgManifestFromJson(const PkgJson& root, const std::string& where) {
    if (root.kind != PkgJson::Kind::Obj)
        throw Error(where + ": manifest must be a JSON object");
    PkgManifest m;
    m.name = pkgJsonStringField(root, "name", where);
    m.nameZh = pkgJsonStringField(root, "name_zh", where);
    m.version = pkgJsonStringField(root, "version", where);
    const PkgJson* files = root.field("files");
    if (!files || files->kind != PkgJson::Kind::Arr)
        throw Error(where + ": manifest field \"files\" is missing or not an array");
    for (const auto& f : files->arr) {
        if (f.kind != PkgJson::Kind::Obj)
            throw Error(where + ": manifest \"files\" entries must be objects");
        m.files.emplace_back(pkgJsonStringField(f, "path", where),
                             pkgJsonStringField(f, "sha256", where));
    }
    const PkgJson* exports = root.field("exports");
    if (!exports || exports->kind != PkgJson::Kind::Arr)
        throw Error(where + ": manifest field \"exports\" is missing or not an array");
    for (const auto& e : exports->arr) {
        if (e.kind != PkgJson::Kind::Obj)
            throw Error(where + ": manifest \"exports\" entries must be objects");
        PkgExport ex;
        ex.name = pkgJsonStringField(e, "name", where);
        ex.nameZh = pkgJsonStringField(e, "name_zh", where);
        ex.kind = pkgJsonStringField(e, "kind", where);
        ex.signature = pkgJsonStringField(e, "signature", where);
        ex.package = pkgJsonStringField(e, "package", where);
        const PkgJson* doc = e.field("doc");
        ex.doc = (doc && doc->kind == PkgJson::Kind::Str) ? doc->str : std::string();
        // doc_en is new: manifests packed before it existed have no such
        // field, and they stay readable with an empty English doc.
        const PkgJson* docEn = e.field("doc_en");
        ex.docEn = (docEn && docEn->kind == PkgJson::Kind::Str) ? docEn->str : std::string();
        m.exports.push_back(std::move(ex));
    }
    return m;
}
static std::string pkgManifestDiff(const PkgManifest& expected, const PkgManifest& actual) {
    if (expected.name != actual.name)
        return "name differs: expected \"" + expected.name + "\", found \"" + actual.name + "\"";
    if (expected.nameZh != actual.nameZh)
        return "name_zh differs: expected \"" + expected.nameZh + "\", found \"" + actual.nameZh + "\"";
    if (expected.version != actual.version)
        return "version differs: expected \"" + expected.version + "\", found \"" + actual.version + "\"";
    if (expected.files.size() != actual.files.size())
        return "files differ: expected " + std::to_string(expected.files.size()) +
            " entries, found " + std::to_string(actual.files.size());
    for (size_t i = 0; i < expected.files.size(); ++i) {
        if (expected.files[i].first != actual.files[i].first)
            return "files[" + std::to_string(i) + "] path differs: expected \"" +
                expected.files[i].first + "\", found \"" + actual.files[i].first + "\"";
        if (expected.files[i].second != actual.files[i].second)
            return "files[" + std::to_string(i) + "] sha256 differs for \"" +
                expected.files[i].first + "\": expected " + expected.files[i].second +
                ", found " + actual.files[i].second;
    }
    if (expected.exports.size() != actual.exports.size())
        return "exports differ: expected " + std::to_string(expected.exports.size()) +
            " entries, found " + std::to_string(actual.exports.size());
    for (size_t i = 0; i < expected.exports.size(); ++i) {
        const PkgExport& a = expected.exports[i];
        const PkgExport& b = actual.exports[i];
        if (a.name != b.name || a.nameZh != b.nameZh || a.kind != b.kind ||
            a.signature != b.signature || a.package != b.package || a.doc != b.doc ||
            a.docEn != b.docEn)
            return "exports[" + std::to_string(i) + "] differs: expected \"" + a.name +
                "\" (" + a.kind + "), found \"" + b.name + "\" (" + b.kind + ")";
    }
    return "";
}

// ---- Package directory walk (stdlib §11.1): recursive enumeration of
// the files actually present under a package directory, as
// package-relative paths ("" prefix = the directory itself). Directories
// are walked, never listed as files; symlinks are reported as files
// (never followed: a link is package content, not a directory to enter).
// "" when the walk completed; a diagnostic otherwise.
static std::string pkgCollectPackageFiles(const std::string& dir, const std::string& rel,
                                          std::vector<std::string>& out) {
    DIR* d = ::opendir(dir.c_str());
    if (!d) return "cannot list package directory " + dir + ": " + std::strerror(errno);
    std::string err;
    while (struct dirent* e = ::readdir(d)) {
        if (e->d_name[0] == '.' &&
            (e->d_name[1] == '\0' || (e->d_name[1] == '.' && e->d_name[2] == '\0')))
            continue;
        const std::string name = e->d_name;
        const std::string childRel = rel.empty() ? name : rel + "/" + name;
        const std::string child = dir + "/" + name;
        struct stat st;
        if (::lstat(child.c_str(), &st) != 0) {
            err = "cannot stat " + child + ": " + std::strerror(errno);
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            err = pkgCollectPackageFiles(child, childRel, out);
            if (!err.empty()) break;
        } else {
            out.push_back(childRel);
        }
    }
    ::closedir(d);
    return err;
}

// ---- Package read-only enforcement (stdlib §11.1): pack leaves the
// package directory read-only on disk (all write bits cleared, files and
// directories alike, so no file can be added, removed or edited in place).
// stripWrite=false restores the owner write bit instead, so re-packing
// into the same directory can overwrite it; pack restores first, writes,
// then locks again, and never deletes the output directory (a --out
// directory may hold files pack did not create). Symlinks are skipped:
// chmod follows links, so touching one would chmod a file outside the
// package. Throws Error when a chmod fails: a half-locked package must
// not pass as locked.
static void pkgChmodTree(const std::string& path, bool stripWrite) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0)
        throw Error("cannot stat " + path + ": " + std::strerror(errno));
    if (S_ISLNK(st.st_mode)) return;
    if (S_ISDIR(st.st_mode)) {
        DIR* d = ::opendir(path.c_str());
        if (!d) throw Error("cannot list " + path + ": " + std::strerror(errno));
        while (struct dirent* e = ::readdir(d)) {
            if (e->d_name[0] == '.' &&
                (e->d_name[1] == '\0' || (e->d_name[1] == '.' && e->d_name[2] == '\0')))
                continue;
            pkgChmodTree(path + "/" + e->d_name, stripWrite);
        }
        ::closedir(d);
    }
    const mode_t mode = stripWrite ? (st.st_mode & ~mode_t(0222)) : (st.st_mode | mode_t(0200));
    if (::chmod(path.c_str(), mode) != 0)
        throw Error(std::string("cannot chmod ") + path + ": " + std::strerror(errno));
}

// ---- Package-file hash verification (stdlib §11.1): a package directory
// is read-only, so the compiler verifies every file the manifest lists
// against the copy inside the package directory itself, not just the
// canonical sources. "" when every listed file exists under pkgDir with
// the recorded sha256; a human-readable diagnostic otherwise. Paths are
// confined to the package directory: a manifest entry that escapes it
// is rejected rather than read.
static std::string pkgVerifyPackageFiles(const std::string& pkgDir, const PkgManifest& manifest) {
    for (const auto& f : manifest.files) {
        if (f.first.empty() || f.first[0] == '/' || f.first.find("..") != std::string::npos)
            return "manifest lists a file outside the package: \"" + f.first + "\"";
        const std::string full = pkgDir + "/" + f.first;
        if (!fileExists(full))
            return "package is incomplete: missing file \"" + f.first + "\" in " + pkgDir +
                " (package has been modified)";
        const std::string found = sha256Hex(readFile(full));
        if (found != f.second)
            return "files sha256 differs for \"" + f.first + "\": expected " + f.second +
                ", found " + found + " (package has been modified)";
    }
    // The hash loop only covers files the manifest lists: a file with no
    // recorded hash would pass it unseen. A package must contain exactly
    // the listed files plus the manifest itself, so enumerate the
    // directory (recursively: the package has a cn/ subdirectory) and
    // reject anything else. Sorted so the reported file is deterministic.
    // This is the shared check for both callers: `pack --check` below
    // and the [package] lookup in pkgFindPackage, so both paths reject
    // an extra file with the same diagnostic.
    std::set<std::string> listed;
    for (const auto& f : manifest.files) listed.insert(f.first);
    listed.insert("manifest.json");
    std::vector<std::string> actual;
    if (const std::string err = pkgCollectPackageFiles(pkgDir, "", actual); !err.empty())
        return err;
    std::sort(actual.begin(), actual.end());
    for (const auto& rel : actual) {
        if (listed.count(rel)) continue;
        return "package contains unexpected file \"" + rel + "\" (package has been modified)";
    }
    return "";
}

// ---- `aster pkg` (package manager): install / upgrade / list / remove
// a package from a local directory or a git repository into
// <project>/packages/<name>/, recording the source in the lock file
// <project>/packages/.aster-pkg-sources so `upgrade` can re-fetch it.
// The lock file lives beside the packages, never inside one, so it can
// never trip the extra-file check; and it is never part of a manifest.
struct PkgSourceEntry {
    std::string name;
    std::string source;
    std::string version;
};
static std::string pkgLockPath(const std::string& projectDir) {
    return projectDir + "/packages/.aster-pkg-sources";
}
// Lock file format version. The lock file <project>/packages/
// .aster-pkg-sources carries a top-level integer "version" field; the
// current format is v1. A lock file with no "version" field predates
// versioning and is read as v1 (backwards compatible).
static const int kPkgLockVersion = 1;
// Validate the top-level "version" field of a parsed lock file and
// return the version it declares. Missing -> 1 (legacy lock). The
// value must be a plain non-negative integer literal (digits only: no
// decimal point, exponent or sign); 0 is out of range (versions start
// at 1); a value above kPkgLockVersion is too new for this compiler
// and is refused rather than silently parsed as an old format.
static int pkgParseLockVersion(const PkgJson& root, const std::string& path) {
    const PkgJson* version = root.field("version");
    if (!version) return 1;
    if (version->kind != PkgJson::Kind::Num)
        throw Error("aster pkg: lock file " + path +
                    ": field \"version\" must be an integer, not a " +
                    (version->kind == PkgJson::Kind::Str ? "string" : "non-number"));
    const std::string& text = version->str;
    if (text.empty())
        throw Error("aster pkg: lock file " + path + ": field \"version\" is empty");
    for (const char c : text)
        if (c < '0' || c > '9')
            throw Error("aster pkg: lock file " + path + ": field \"version\" must be a plain integer, got \"" + text + "\"");
    unsigned long long value = 0;
    for (const char c : text) {
        const unsigned digit = (unsigned)(c - '0');
        if (value > (~0ULL - digit) / 10ULL)
            throw Error("aster pkg: lock file " + path + ": field \"version\" is too large: \"" + text + "\"");
        value = value * 10ULL + digit;
    }
    if (value == 0)
        throw Error("aster pkg: lock file " + path + ": field \"version\" must be at least 1, got 0");
    if (value > (unsigned long long)kPkgLockVersion)
        throw Error("aster pkg: lock file " + path + " has version " + text +
                    ", which is newer than this compiler supports (version " +
                    std::to_string(kPkgLockVersion) +
                    "); please upgrade the compiler (锁文件版本太新，请升级编译器)");
    return (int)value;
}
// Migration hook: normalize lock entries written by an older lock
// format to the current shape before they are returned. Today only
// v1 exists, so this is a pass-through; when a v2 format is added,
// bump kPkgLockVersion to 2, add a `case 2:` here that converts v2
// entries to the current shape (and keep `case 1:` for old locks),
// and have pkgWriteLock write the new version. pkgParseLockVersion
// above is the only other place that needs to change (it already
// accepts any version up to kPkgLockVersion).
static std::vector<PkgSourceEntry> pkgMigrateLockEntries(int version,
        std::vector<PkgSourceEntry> entries) {
    switch (version) {
        case 1: return entries;
        default:
            throw Error("aster pkg: unsupported lock file version " + std::to_string(version));
    }
}
// Version-only check for callers that do not read the lock entries
// (notably `pkg list`, which lists installed directories, not the
// lock). A missing lock file is fine; anything else is validated
// exactly as pkgReadLock validates it.
static void pkgCheckLockVersion(const std::string& projectDir) {
    const std::string path = pkgLockPath(projectDir);
    if (!fileExists(path)) return;
    PkgJson root;
    try {
        root = PkgJsonParser(readFile(path), path).parse();
    } catch (const std::exception& e) {
        throw Error(std::string("aster pkg: cannot read lock file ") + path + ": " + e.what());
    }
    if (root.kind != PkgJson::Kind::Obj)
        throw Error("aster pkg: lock file " + path + " must be a JSON object");
    (void)pkgParseLockVersion(root, path);
}
static std::vector<PkgSourceEntry> pkgReadLock(const std::string& projectDir) {
    const std::string path = pkgLockPath(projectDir);
    if (!fileExists(path)) return {};
    PkgJson root;
    try {
        root = PkgJsonParser(readFile(path), path).parse();
    } catch (const std::exception& e) {
        throw Error(std::string("aster pkg: cannot read lock file ") + path + ": " + e.what());
    }
    if (root.kind != PkgJson::Kind::Obj)
        throw Error("aster pkg: lock file " + path + " must be a JSON object");
    const int lockVersion = pkgParseLockVersion(root, path);
    const PkgJson* packages = root.field("packages");
    if (!packages || packages->kind != PkgJson::Kind::Arr)
        throw Error("aster pkg: lock file " + path + ": field \"packages\" is missing or not an array");
    std::vector<PkgSourceEntry> out;
    for (const auto& e : packages->arr) {
        if (e.kind != PkgJson::Kind::Obj)
            throw Error("aster pkg: lock file " + path + ": \"packages\" entries must be objects");
        PkgSourceEntry entry;
        entry.name = pkgJsonStringField(e, "name", path);
        entry.source = pkgJsonStringField(e, "source", path);
        entry.version = pkgJsonStringField(e, "version", path);
        out.push_back(std::move(entry));
    }
    return pkgMigrateLockEntries(lockVersion, std::move(out));
}
static void pkgWriteLock(const std::string& projectDir,
                         const std::vector<PkgSourceEntry>& entries) {
    if (!makeDirs(projectDir + "/packages"))
        throw Error("aster pkg: cannot create " + projectDir + "/packages");
    std::string out = "{\n  \"version\": " + std::to_string(kPkgLockVersion) + ",\n  \"packages\": [";
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i) out += ",";
        out += "\n    {\"name\": " + pkgJsonQuote(entries[i].name) +
            ", \"source\": " + pkgJsonQuote(entries[i].source) +
            ", \"version\": " + pkgJsonQuote(entries[i].version) + "}";
    }
    out += entries.empty() ? "]\n}\n" : "\n  ]\n}\n";
    writeFileAtomic(pkgLockPath(projectDir), out);
}
static void pkgUpsertLock(const std::string& projectDir, const PkgSourceEntry& entry) {
    std::vector<PkgSourceEntry> entries = pkgReadLock(projectDir);
    for (auto& e : entries) {
        if (e.name == entry.name) {
            e.source = entry.source;
            e.version = entry.version;
            pkgWriteLock(projectDir, entries);
            return;
        }
    }
    entries.push_back(entry);
    pkgWriteLock(projectDir, entries);
}
static void pkgRemoveLockEntry(const std::string& projectDir, const std::string& name) {
    std::vector<PkgSourceEntry> entries = pkgReadLock(projectDir);
    std::vector<PkgSourceEntry> kept;
    for (const auto& e : entries)
        if (e.name != name) kept.push_back(e);
    if (kept.size() != entries.size()) pkgWriteLock(projectDir, kept);
}

// Recursive delete. There is no such helper elsewhere in the file, so
// this one walks with opendir and removes files bottom-up. The caller
// must restore write permission first (pkgChmodTree(dir, false)): a
// read-only directory cannot be rmdir'd, and an installed package is
// read-only on disk. Symlinks are removed as links, never followed.
static void pkgRemoveTree(const std::string& path) {
    struct stat st;
    if (::lstat(path.c_str(), &st) != 0) return;  // already gone
    if (S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
        DIR* d = ::opendir(path.c_str());
        if (!d) throw Error("aster pkg: cannot list " + path + ": " + std::strerror(errno));
        std::vector<std::string> names;
        while (struct dirent* e = ::readdir(d)) {
            if (e->d_name[0] == '.' &&
                (e->d_name[1] == '\0' || (e->d_name[1] == '.' && e->d_name[2] == '\0')))
                continue;
            names.push_back(e->d_name);
        }
        ::closedir(d);
        for (const auto& n : names) pkgRemoveTree(path + "/" + n);
        if (::rmdir(path.c_str()) != 0)
            throw Error("aster pkg: cannot remove directory " + path + ": " + std::strerror(errno));
    } else {
        if (std::remove(path.c_str()) != 0)
            throw Error("aster pkg: cannot remove " + path + ": " + std::strerror(errno));
    }
}

// Install the package in srcDir (already verified to be a package
// directory) into <projectDir>/packages/<manifest name>/. The source is
// verified before anything is written, the installed copy is verified
// again before it is locked read-only, and a failure at any point after
// the target was created removes the target (and restores the lock
// file) so no half-installed package is left behind. Returns the
// installed manifest.
static PkgManifest pkgInstallFromDir(const std::string& srcDir, const std::string& projectDir,
                                     const std::string& sourceForLock) {
    const std::string manifestPath = srcDir + "/manifest.json";
    if (!fileExists(manifestPath))
        throw Error("aster pkg: no manifest.json in " + srcDir);
    const PkgManifest manifest = pkgManifestFromJson(
        PkgJsonParser(readFile(manifestPath), manifestPath).parse(), manifestPath);
    if (manifest.name.empty() || manifest.name == "." || manifest.name == ".." ||
        manifest.name.find('/') != std::string::npos ||
        manifest.name.find('\\') != std::string::npos)
        throw Error("aster pkg: manifest has an invalid package name \"" + manifest.name + "\"");
    if (const std::string err = pkgVerifyPackageFiles(srcDir, manifest); !err.empty())
        throw Error("aster pkg: package verification failed for " + srcDir + ": " + err);
    const std::string lockPath = pkgLockPath(projectDir);
    const bool lockExisted = fileExists(lockPath);
    const std::vector<PkgSourceEntry> oldLock = pkgReadLock(projectDir);
    const std::string target = projectDir + "/packages/" + manifest.name;
    if (dirExists(target) || fileExists(target)) {
        pkgChmodTree(target, false);
        pkgRemoveTree(target);
    }
    auto cleanupTarget = [&]() {
        if (dirExists(target) || fileExists(target)) {
            try { pkgChmodTree(target, false); } catch (...) {}
            try { pkgRemoveTree(target); } catch (...) {}
        }
    };
    try {
        if (!makeDirs(target))
            throw Error("aster pkg: cannot create " + target);
        // Copy exactly the files the manifest lists, plus the manifest
        // itself; never a whole-tree copy, so stray files in the source
        // never reach the installed package.
        for (const auto& f : manifest.files) {
            const std::string relDir = dirNameOf(f.first);
            if (!relDir.empty() && !makeDirs(target + "/" + relDir))
                throw Error("aster pkg: cannot create " + target + "/" + relDir);
            writeFileAtomic(target + "/" + f.first, readFile(srcDir + "/" + f.first));
        }
        writeFileAtomic(target + "/manifest.json", readFile(manifestPath));
    } catch (...) {
        cleanupTarget();
        throw;
    }
    pkgUpsertLock(projectDir, PkgSourceEntry{manifest.name, sourceForLock, manifest.version});
    if (const std::string err = pkgVerifyPackageFiles(target, manifest); !err.empty()) {
        cleanupTarget();
        if (lockExisted) pkgWriteLock(projectDir, oldLock);
        else std::remove(lockPath.c_str());
        throw Error("aster pkg: installed package failed verification: " + err);
    }
    pkgChmodTree(target, true);
    return manifest;
}

// Clone a git source into a fresh temporary directory and return its
// path. The caller owns the directory (including on failure: a failed
// clone may leave a partial tree). git is found on PATH first, so a
// missing git is a clear diagnostic instead of a silent fork failure.
static std::string pkgGitCloneToTemp(const std::string& source) {
    if (!haveProgram("git"))
        throw Error("aster pkg: 找不到 git: git is not installed or not on PATH");
    const std::string tmpDir = std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp";
    std::string cloneDir = mkTempPath(tmpDir, "aster-pkg-clone");
    std::remove(cloneDir.c_str());  // mkTempPath made a file; git clone needs a fresh path
    const pid_t pid = ::fork();
    if (pid < 0) {
        const int saved = errno;
        std::remove(cloneDir.c_str());
        throw Error(std::string("aster pkg: cannot fork to run git: ") + std::strerror(saved));
    }
    if (pid == 0) {
        const char* args[] = {"git", "clone", "--depth", "1",
                              source.c_str(), cloneDir.c_str(), nullptr};
        ::execvp("git", const_cast<char* const*>(args));
        std::cerr << "aster pkg: 找不到 git: failed to run git: " << std::strerror(errno) << "\n";
        ::_exit(127);
    }
    int st = 0;
    const int waited = waitChildWithTimeout(pid, st, 120, "aster pkg: git clone");
    if (waited != 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        if (dirExists(cloneDir) || fileExists(cloneDir)) {
            try { pkgRemoveTree(cloneDir); } catch (...) {}
        }
        if (waited == 1)
            throw Error("aster pkg: git clone timed out for " + source);
        throw Error("aster pkg: git clone failed for " + source +
                    (WIFEXITED(st) ? " (git exited with status " + std::to_string(WEXITSTATUS(st)) + ")"
                                   : " (git did not exit normally)"));
    }
    return cloneDir;
}

// Install from a git source: clone, drop the .git directory (a clone is
// not package content: its files would fail the extra-file check), then
// install from the clone exactly like a local directory source. The
// clone is removed whether the install succeeds or fails. Only a
// repository whose root holds a package is supported this round:
// sub-directory packages are not attempted.
static PkgManifest pkgInstallFromGit(const std::string& source, const std::string& projectDir) {
    const std::string cloneDir = pkgGitCloneToTemp(source);
    try {
        const std::string gitDir = cloneDir + "/.git";
        if (dirExists(gitDir) || fileExists(gitDir)) pkgRemoveTree(gitDir);
        if (!fileExists(cloneDir + "/manifest.json"))
            throw Error("aster pkg: cloned repository has no manifest.json at its root: " + source);
        const PkgManifest manifest = pkgInstallFromDir(cloneDir, projectDir, source);
        pkgRemoveTree(cloneDir);
        return manifest;
    } catch (...) {
        if (dirExists(cloneDir) || fileExists(cloneDir)) {
            try { pkgRemoveTree(cloneDir); } catch (...) {}
        }
        throw;
    }
}

// Source classification, in order: a URL or git@ address is git; a
// local path holding .git is git (cloned, never copied in place); a
// local directory holding manifest.json is a directory source; anything
// else is an error naming which case it fell into.
static bool pkgSourceLooksGit(const std::string& source) {
    return source.find("://") != std::string::npos || source.rfind("git@", 0) == 0;
}
static PkgManifest pkgInstallSource(const std::string& source, const std::string& projectDir) {
    if (pkgSourceLooksGit(source)) return pkgInstallFromGit(source, projectDir);
    if (!dirExists(source) && !fileExists(source))
        throw Error("aster pkg: 源不存在: " + source);
    if (!dirExists(source))
        throw Error("aster pkg: 源不是合法的包目录也不是 git 仓库: " + source);
    if (dirExists(source + "/.git") || fileExists(source + "/.git"))
        return pkgInstallFromGit(source, projectDir);
    if (!fileExists(source + "/manifest.json"))
        throw Error("aster pkg: 源不是合法的包目录也不是 git 仓库: " + source);
    return pkgInstallFromDir(source, projectDir, source);
}

// Fetch only the manifest of a source, for `upgrade`'s version
// comparison. A git source is cloned to a temporary directory the
// caller must remove (tempDir is empty for a local source).
struct PkgFetchedSource {
    PkgManifest manifest;
    std::string dir;      // the package directory to install from
    std::string tempDir;  // non-empty only for a git source
};
static PkgFetchedSource pkgFetchSource(const std::string& source) {
    if (pkgSourceLooksGit(source) ||
        (dirExists(source) && (dirExists(source + "/.git") || fileExists(source + "/.git")))) {
        PkgFetchedSource fetched;
        fetched.tempDir = pkgGitCloneToTemp(source);
        fetched.dir = fetched.tempDir;
        try {
            const std::string gitDir = fetched.tempDir + "/.git";
            if (dirExists(gitDir) || fileExists(gitDir)) pkgRemoveTree(gitDir);
            const std::string manifestPath = fetched.dir + "/manifest.json";
            if (!fileExists(manifestPath))
                throw Error("aster pkg: cloned repository has no manifest.json at its root: " + source);
            fetched.manifest = pkgManifestFromJson(
                PkgJsonParser(readFile(manifestPath), manifestPath).parse(), manifestPath);
        } catch (...) {
            pkgRemoveTree(fetched.tempDir);
            throw;
        }
        return fetched;
    }
    if (!dirExists(source) && !fileExists(source))
        throw Error("aster pkg: 源不存在: " + source);
    if (!dirExists(source) || !fileExists(source + "/manifest.json"))
        throw Error("aster pkg: 源不是合法的包目录也不是 git 仓库: " + source);
    PkgFetchedSource fetched;
    fetched.dir = source;
    const std::string manifestPath = source + "/manifest.json";
    fetched.manifest = pkgManifestFromJson(
        PkgJsonParser(readFile(manifestPath), manifestPath).parse(), manifestPath);
    return fetched;
}

// ---- Doc comments (/** ... */): extraction for `aster pack`.
//
// Only a block comment that opens with `/**` (two stars) is a doc
// comment; `/*` (one star) is an ordinary comment. The CN lexer drops
// comments before the parser ever sees them, so extraction runs here,
// on the source text, keyed by declaration line: a doc comment belongs
// to the declaration whose first line is the line right after the
// comment's closing `*/` — no blank line and no other code in between.
// A doc comment is cleaned line by line: surrounding whitespace is
// trimmed, a leading `*` on a continuation line is dropped (plus one
// following space), inner newlines are kept, and the whole text is
// trimmed; the result is plain text (no Markdown parsing this round).
// The scanner skips `//` line comments and string/character literals,
// so a `/**` inside either never counts as a doc comment.
//
// Bilingual form: a doc comment carries Chinese first, then English
// after an `@en` marker. The marker is either a line of its own
// (`@en` at the start of a cleaned line, after the continuation `*`
// is dropped) or, for a single-line comment, ` @en ` inside the line:
//   /** 中文一句。
//    * @en One English sentence.
//    */
//   /** 中文一句。 @en One English sentence. */
// Text before the marker is the Chinese doc, text after it the English
// doc; either side may be absent (no marker means Chinese only, a
// leading marker means English only). `@en` is reserved inside a doc
// comment: the first marker wins and the rest stays English text.
struct PkgDocText {
    std::string zh;
    std::string en;
};
static std::string pkgTrimDocText(const std::string& s) {
    size_t first = 0;
    while (first < s.size() && (s[first] == ' ' || s[first] == '\t' ||
                                s[first] == '\r' || s[first] == '\n')) ++first;
    size_t last = s.size();
    while (last > first && (s[last - 1] == ' ' || s[last - 1] == '\t' ||
                            s[last - 1] == '\r' || s[last - 1] == '\n')) --last;
    return s.substr(first, last - first);
}
static PkgDocText pkgSplitDocLanguages(const std::string& cleaned) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        const size_t nl = cleaned.find('\n', start);
        lines.push_back(cleaned.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    for (size_t k = 0; k < lines.size(); ++k) {
        const std::string& line = lines[k];
        if (line == "@en" || line.rfind("@en ", 0) == 0) {
            std::string zh, en;
            for (size_t j = 0; j < k; ++j) { if (j) zh += "\n"; zh += lines[j]; }
            en = line.size() > 4 ? line.substr(4) : std::string();
            for (size_t j = k + 1; j < lines.size(); ++j) { en += "\n"; en += lines[j]; }
            return {pkgTrimDocText(zh), pkgTrimDocText(en)};
        }
    }
    if (cleaned.rfind("@en ", 0) == 0)
        return {"", pkgTrimDocText(cleaned.substr(4))};
    const size_t at = cleaned.find(" @en ");
    if (at != std::string::npos)
        return {pkgTrimDocText(cleaned.substr(0, at)),
                pkgTrimDocText(cleaned.substr(at + 5))};
    return {pkgTrimDocText(cleaned), ""};
}
static PkgDocText pkgCleanDocComment(const std::string& raw) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        const size_t nl = raw.find('\n', start);
        lines.push_back(raw.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string line = lines[i];
        auto trimLine = [](std::string s) {
            size_t first = 0;
            while (first < s.size() && (s[first] == ' ' || s[first] == '\t' || s[first] == '\r')) ++first;
            size_t last = s.size();
            while (last > first && (s[last - 1] == ' ' || s[last - 1] == '\t' || s[last - 1] == '\r')) --last;
            return s.substr(first, last - first);
        };
        line = trimLine(line);
        if (!line.empty() && line[0] == '*') {
            line = trimLine(line.substr(1));
        }
        if (i) out += "\n";
        out += line;
    }
    return pkgSplitDocLanguages(out);
}
// End line (1-based, the line holding `*/`) -> bilingual doc text.
// An unterminated block comment ends the scan: the lexer reports it
// when the source is parsed, so extraction need not diagnose it here.
static std::map<unsigned, PkgDocText> pkgExtractDocComments(const std::string& source) {
    std::map<unsigned, PkgDocText> out;
    unsigned line = 1;
    const size_t n = source.size();
    size_t i = 0;
    while (i < n) {
        const char c = source[i];
        if (c == '\n') { ++line; ++i; continue; }
        if (c == '/' && i + 1 < n && source[i + 1] == '/') {
            i += 2;
            while (i < n && source[i] != '\n') ++i;
            continue;
        }
        if (c == '"' || c == '\'') {
            const char quote = c;
            ++i;
            while (i < n && source[i] != quote && source[i] != '\n') {
                if (source[i] == '\\' && i + 1 < n) i += 2;
                else ++i;
            }
            if (i < n && source[i] == quote) ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && source[i + 1] == '*') {
            const bool isDoc = i + 2 < n && source[i + 2] == '*';
            size_t j = i + 2;
            unsigned endLine = line;
            bool closed = false;
            while (j + 1 < n) {
                if (source[j] == '\n') ++endLine;
                if (source[j] == '*' && source[j + 1] == '/') { closed = true; break; }
                ++j;
            }
            if (!closed) break;
            if (isDoc) {
                const std::string raw = j > i + 3 ? source.substr(i + 3, j - (i + 3)) : std::string();
                const PkgDocText doc = pkgCleanDocComment(raw);
                if (!doc.zh.empty() || !doc.en.empty()) out[endLine] = doc;
            }
            line = endLine;
            i = j + 2;
            continue;
        }
        ++i;
    }
    return out;
}
static std::vector<std::string> pkgSplitLines(const std::string& source) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (true) {
        const size_t nl = source.find('\n', start);
        std::string line = source.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}
// The doc comment for the declaration starting on declLine (1-based):
// the comment whose `*/` sits on the line directly above it. A single
// visibility-annotation line (@private / @隐藏 / @受限) between the
// comment and the declaration is part of the declaration, so a comment
// ending two lines above still counts then; anything else in between
// (a blank line, other code) means the comment documents nothing.
static PkgDocText pkgDocForDecl(const std::map<unsigned, PkgDocText>& docs,
                                const std::vector<std::string>& lines, unsigned declLine) {
    if (declLine == 0) return {};
    const auto it = docs.find(declLine - 1);
    if (it != docs.end()) return it->second;
    if (declLine >= 2) {
        const auto jt = docs.find(declLine - 2);
        if (jt != docs.end() && declLine - 1 <= lines.size()) {
            std::string mid = lines[declLine - 2];
            size_t first = 0;
            while (first < mid.size() && (mid[first] == ' ' || mid[first] == '\t')) ++first;
            size_t last = mid.size();
            while (last > first && (mid[last - 1] == ' ' || mid[last - 1] == '\t')) --last;
            mid = mid.substr(first, last - first);
            if (mid == "@private" || mid == "@隐藏" || mid == "@受限") return jt->second;
        }
    }
    return {};
}
// public declarations only; never a text scan).
static aster_cn::Program pkgParseSource(const std::string& path) {
    const std::string src = readFile(path);
    aster_cn::ProjectLanguageConfig emptyConfig;
    const aster_cn::Language language = aster_cn::selectLanguage(
        src, false, aster_cn::Language::Zh, emptyConfig, path);
    try {
        return aster_cn::parseProgram(src, language, path);
    } catch (const std::exception& first) {
        // The canonical sources carry no language directive when they are
        // written in English syntax (aster_std.ast / aster_core.ast use
        // `fn`, not `方法`); the default zh parse then fails at the first
        // `fn`. Retry once in the other language: a file parses in
        // exactly one of the two, so the retry cannot silently accept a
        // broken file under the wrong language. The first error is the
        // diagnosis when both fail.
        const std::string firstError = first.what();
        const aster_cn::Language other = language == aster_cn::Language::Zh
            ? aster_cn::Language::En : aster_cn::Language::Zh;
        try {
            return aster_cn::parseProgram(src, other, path);
        } catch (const std::exception&) {
            throw Error(firstError);
        }
    }
}
static std::string pkgParamType(const aster_cn::Parameter& p) {
    std::string t = p.typeName;
    for (const auto& d : p.arrayDimensions) t += "[" + d + "]";
    return t;
}
static std::string pkgMethodSignature(const aster_cn::MethodDeclaration& m) {
    std::string s = m.name + "(";
    for (size_t i = 0; i < m.parameters.size(); ++i) {
        if (i) s += ", ";
        s += m.parameters[i].name + ": " + pkgParamType(m.parameters[i]);
    }
    s += ")";
    if (!m.returnType.empty()) s += ": " + m.returnType;
    return s;
}
static std::string pkgStructSignature(const aster_cn::StructDeclaration& s) {
    std::string out = "struct " + s.name + " { ";
    for (size_t i = 0; i < s.fields.size(); ++i) {
        if (i) out += ", ";
        out += s.fields[i].name + ": " + s.fields[i].typeName;
        for (const auto& d : s.fields[i].arrayDimensions) out += "[" + d + "]";
    }
    out += " }";
    return out;
}
static std::string pkgEnumSignature(const aster_cn::EnumDeclaration& e) {
    std::string out = "enum " + e.name + " { ";
    for (size_t i = 0; i < e.members.size(); ++i) {
        if (i) out += ", ";
        out += e.members[i].name;
    }
    out += " }";
    return out;
}
static std::string pkgClassSignature(const aster_cn::ClassDeclaration& c) {
    return "class " + c.name + (c.baseName.empty() ? std::string() : ": " + c.baseName);
}
static std::string pkgInterfaceSignature(const aster_cn::InterfaceClassDeclaration& c) {
    return "interface class " + c.name + (c.baseName.empty() ? std::string() : ": " + c.baseName);
}
static std::string pkgGlobalSignature(const aster_cn::Statement& g) {
    std::string t = g.typeName;
    for (const auto& d : g.arrayDimensions) t += "[" + d + "]";
    if (g.kind == "ConstantDeclaration") return "const " + g.name + ": " + t;
    return "let " + g.name + ": " + t;
}
static void pkgCollectExports(std::vector<PkgExport>& out, std::set<std::string>& seen,
                              const aster_cn::Program& prog, const std::string& package,
                              const std::map<unsigned, PkgDocText>& docs,
                              const std::vector<std::string>& lines) {
    auto add = [&](const std::string& name, const std::string& nameZh, const std::string& kind,
                   const std::string& sig, const PkgDocText& doc) {
        const std::string key = kind + "\n" + name + "\n" + nameZh;
        if (!seen.insert(key).second) return;
        out.push_back(PkgExport{name, nameZh, kind, sig, package, doc.zh, doc.en});
    };
    for (const auto& m : prog.methods)
        if (m.visibility == "public")
            add(m.name, "", "function", pkgMethodSignature(m), pkgDocForDecl(docs, lines, m.line));
    for (const auto& s : prog.structures)
        if (s.visibility == "public")
            add(s.name, "", "struct", pkgStructSignature(s), pkgDocForDecl(docs, lines, s.line));
    for (const auto& e : prog.enums)
        if (e.visibility == "public")
            add(e.name, "", "enum", pkgEnumSignature(e), pkgDocForDecl(docs, lines, e.line));
    for (const auto& c : prog.classes)
        if (c.visibility == "public")
            add(c.name, "", "class", pkgClassSignature(c), pkgDocForDecl(docs, lines, c.line));
    for (const auto& i : prog.interfaceClasses)
        if (i.visibility == "public")
            add(i.name, "", "class", pkgInterfaceSignature(i), pkgDocForDecl(docs, lines, i.line));
    for (const auto& g : prog.globals) {
        if (g.visibility != "public") continue;
        if (g.kind == "ConstantDeclaration")
            add(g.name, "", "const", pkgGlobalSignature(g), pkgDocForDecl(docs, lines, g.line));
        else if (g.kind == "VariableDeclaration")
            add(g.name, "", "global", pkgGlobalSignature(g), pkgDocForDecl(docs, lines, g.line));
    }
}
static PkgManifest pkgBuildManifest(const std::string& srcDir) {
    static const char* kPkgFiles[] = {
        "aster_std.ast", "aster_core.ast", "cn/string-zh.ast", "cn/string-en.ast"};
    PkgManifest manifest;
    manifest.version = ASTER_VERSION_STRING;
    for (const char* rel : kPkgFiles) {
        const std::string full = srcDir + "/" + rel;
        if (!fileExists(full))
            throw Error("aster pack: missing standard library source: " + full);
        manifest.files.emplace_back(rel, sha256Hex(readFile(full)));
    }
    std::vector<aster_cn::Program> programs;
    std::vector<std::map<unsigned, PkgDocText>> docsByFile;
    std::vector<std::vector<std::string>> linesByFile;
    for (const char* rel : kPkgFiles) {
        const std::string src = readFile(srcDir + "/" + rel);
        programs.push_back(pkgParseSource(srcDir + "/" + rel));
        docsByFile.push_back(pkgExtractDocComments(src));
        linesByFile.push_back(pkgSplitLines(src));
    }
    std::set<std::string> seen;
    pkgCollectExports(manifest.exports, seen, programs[0], "standard", docsByFile[0], linesByFile[0]);
    // aster_core.ast is the bootstrap subset of aster_std.ast: its 20
    // routines are byte-identical copies, so collecting them only adds
    // names the full library does not already export (today: none).
    pkgCollectExports(manifest.exports, seen, programs[1], "standard", docsByFile[1], linesByFile[1]);
    // The bilingual string files are mirrors: pair the n-th Chinese method
    // with the n-th English method into one export with two names.
    std::vector<const aster_cn::MethodDeclaration*> zhMethods, enMethods;
    for (const auto& m : programs[2].methods)
        if (m.visibility == "public") zhMethods.push_back(&m);
    for (const auto& m : programs[3].methods)
        if (m.visibility == "public") enMethods.push_back(&m);
    if (zhMethods.size() != enMethods.size())
        throw Error("aster pack: bilingual string sources disagree: cn/string-zh.ast has " +
                    std::to_string(zhMethods.size()) + " public methods, cn/string-en.ast has " +
                    std::to_string(enMethods.size()));
    for (size_t i = 0; i < zhMethods.size(); ++i) {
        const std::string key = std::string("function\n") + enMethods[i]->name + "\n" + zhMethods[i]->name;
        if (!seen.insert(key).second) continue;
        // One bilingual doc for a bilingual pair: the Chinese text from
        // the Chinese method and the English text from the English
        // method, each falling back to the other file when one side
        // carries only one language.
        PkgDocText doc = pkgDocForDecl(docsByFile[2], linesByFile[2], zhMethods[i]->line);
        const PkgDocText enDoc = pkgDocForDecl(docsByFile[3], linesByFile[3], enMethods[i]->line);
        if (doc.zh.empty()) doc.zh = enDoc.zh;
        if (doc.en.empty()) doc.en = enDoc.en;
        manifest.exports.push_back(PkgExport{enMethods[i]->name, zhMethods[i]->name, "function",
                                             pkgMethodSignature(*enMethods[i]), "standard.text",
                                             doc.zh, doc.en});
    }
    return manifest;
}
// std.o is package content too (stdlib §11.1): the manifest records its
// sha256 alongside the four sources, so a tampered std.o inside a package
// is caught by --check and by the [package] build check. The object is
// deterministic (the same bytes on every pack), so the hash is stable.
// The caller builds the object first and passes its path; the hash is
// appended last, after the four sources, in both the pack and the
// --check paths, so the two manifests agree.
static void pkgAppendStdObjectHash(PkgManifest& manifest, const std::string& stdObjectPath) {
    if (!fileExists(stdObjectPath))
        throw Error("aster pack: missing standard library object: " + stdObjectPath);
    manifest.files.emplace_back("std.o", sha256Hex(readFile(stdObjectPath)));
}
// std.o: the same path as `aster build-obj` for this file (mainline parser
// + compileProgram + writeObject), so the object is byte-identical to the
// one `build-obj` produces from the same source. aster_core.ast is NOT
// merged in: it duplicates aster_std.ast's routines and the compiler
// refuses a file that declares memcpy twice, so a literal merge fails;
// the core's 20 routines are already in std.o (byte-identical subset).
static void pkgBuildStdObject(const std::string& srcPath, const std::string& outPath) {
    const std::string src = readFile(srcPath);
    setSourceCache(srcPath, src);
    Parser p(src, true, dirNameOf(srcPath), nullptr, srcPath);
    p.parse();
    auto funcs = compileProgram(p.functions, p.globals, false, true, false, false, false);
    writeObject(outPath, funcs, p.globals, false);
}
static std::string pkgManifestPathFor(const std::string& dirOrFile) {
    if (dirExists(dirOrFile)) return dirOrFile + "/manifest.json";
    return dirOrFile;
}

// ---- [package] version lookup (stdlib §11.3).
static std::string pkgCanonicalPackageName(const std::string& name) {
    if (name == "标准库") return "standard";
    if (name == "标准库.文本") return "standard.text";
    return name;
}
// 0 = found, 1 = not found, 2 = a candidate manifest exists but is unusable.
static int pkgFindPackage(const std::string& canonical, const std::vector<std::string>& roots,
                          std::string& manifestPath, std::string& foundVersion,
                          std::string& error) {
    std::vector<std::string> candidates;
    for (const auto& root : roots) {
        candidates.push_back(root);
        candidates.push_back(root + "/packages/" + canonical);
        candidates.push_back(root + "/" + canonical);
    }
    for (const auto& dir : candidates) {
        const std::string path = dir + "/manifest.json";
        if (!fileExists(path)) continue;
        PkgJson parsed;
        try {
            parsed = PkgJsonParser(readFile(path), path).parse();
        } catch (const std::exception& e) {
            error = e.what();
            return 2;
        }
        const PkgJson* name = parsed.field("name");
        if (!name || name->kind != PkgJson::Kind::Str || name->str != canonical) continue;
        const PkgJson* version = parsed.field("version");
        if (!version || version->kind != PkgJson::Kind::Str) {
            error = path + ": manifest has no string \"version\"";
            return 2;
        }
        // §11.1: the package's own files must match the hashes its
        // manifest records; a tampered or incomplete package is unusable
        // even when the name and version look right.
        try {
            const PkgManifest manifest = pkgManifestFromJson(parsed, path);
            if (const std::string fileErr = pkgVerifyPackageFiles(dir, manifest); !fileErr.empty()) {
                error = fileErr;
                return 2;
            }
        } catch (const std::exception& e) {
            error = e.what();
            return 2;
        }
        manifestPath = path;
        foundVersion = version->str;
        return 0;
    }
    return 1;
}
// "" when every declared package resolves to its declared version; a
// human-readable diagnostic otherwise. Projects that declare no package
// are untouched (no lookup, no error).
static std::string pkgValidateProjectPackages(const ProjectSpec& spec,
                                              const std::vector<std::string>& roots) {
    for (const auto& req : spec.packages) {
        const std::string canonical = pkgCanonicalPackageName(req.first);
        std::string manifestPath, foundVersion, error;
        const int found = pkgFindPackage(canonical, roots, manifestPath, foundVersion, error);
        if (found == 2) return "package '" + req.first + "': " + error;
        if (found == 1) {
            std::string searched;
            for (size_t i = 0; i < roots.size(); ++i) {
                if (i) searched += ", ";
                searched += roots[i];
            }
            return "package '" + req.first + "' version \"" + req.second +
                "\" required by aster.proj was not found (searched: " + searched + ")";
        }
        if (foundVersion != req.second)
            return "package '" + req.first + "' version mismatch: aster.proj requires \"" +
                req.second + "\" but " + manifestPath + " has \"" + foundVersion + "\"";
    }
    return "";
}

// P1 cli: canonicalCliCommand, TuWorkResult, defaultJobsCount, parseJobsValue,
// the tu* pipe helpers and runTuJobs -> src/cli/cli.h + src/cli/cli.cpp
// (moved verbatim, no semantic change; now namespace aster, declared in cli.h).

// ---- Context-aware completion (`aster complete --cursor L:C [--stdin]`).
// The no-cursor path below keeps the old package-export listing (except
// D-ZH: zh no longer hides English-only exports). The cursor path parses
// the current file (unsaved stdin text when --stdin is given, never written
// back to disk) plus the aster.proj sources, and returns scoped candidates
// filtered by the cursor context. Every parse here is best-effort and
// silent: on any failure the completion degrades to the package exports
// (or, after a dot, to the union of known type members) instead of
// printing a diagnostic into the completion output.
struct CmpCandidate {
    std::string name;       // English / canonical spelling
    std::string nameZh;     // Chinese spelling, "" when the symbol has none
    std::string kind;       // function | struct | enum | class | const | global |
                            // variable | parameter | field | method | member |
                            // type | layout | module
    std::string signature;  // "name(params): Ret", "name: Type", "struct X { ... }"
    std::string package;    // manifest package for package/member candidates, else ""
    std::string doc;
    std::string docEn;
    std::string source;     // file | project | package | member | builtin
};
struct CmpTypeInfo {
    std::string name;
    std::string kind;       // struct | enum | class | type (alias)
    std::string signature;
    std::vector<CmpCandidate> members;  // fields (kind field), methods (method),
                                        // enum members (member)
};
struct CmpFileData {
    std::string path;
    aster_cn::Program prog;
    bool parsed = false;
    std::map<std::string, CmpTypeInfo> types;  // by type name
    std::vector<CmpCandidate> topLevel;        // functions, globals, consts,
                                              // layouts, type declarations
    std::map<std::string, std::string> fnReturns;  // top-level fn name -> return type
    // Phase 3: (name, typeName) of this file's globals. The receiver scope
    // only needs these, so a daemon-resident file can supply them without
    // copying its whole Program into CmpFileData (see the resident branch
    // in cmpCompleteWithCursor).
    std::vector<std::pair<std::string, std::string>> globalTypes;
};
// One package source file's fingerprint for the daemon package cache:
// the canonical path plus the content hash. Size+mtime ride along so
// the refresh can skip the hash when nothing moved, mirroring
// DaemonFileMeta; the hash is the authority, the stat is only a fast
// path (a moved file whose hash still matches keeps its cache entry).
struct CmpPkgFile {
    std::string path;  // canonical path
    std::string sha256;
    uint64_t size = 0;
    int64_t mtimeSec = 0, mtimeNsec = 0;
};
// Daemon-side cache for package completion data (DESIGN.md §2.7): the
// collected public members per canonical package name, plus the source
// files' fingerprints for invalidation. The cold path passes no cache
// and loads fresh on every request; the daemon passes its own cache,
// which cmpCompleteWithCursor fills on a miss (cache-aside write-back —
// the refresh below only revalidates entries, nothing else populates
// them, so a read-only pointer could never fill the cache).
struct CmpPkgCache {
    std::map<std::string, CmpFileData> data;  // canonical -> public members
    std::map<std::string, std::vector<CmpPkgFile>> files;  // canonical -> fingerprints
};

static bool cmpIsIdentByte(unsigned char c) {
    return c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') || c >= 0x80;
}
static size_t cmpUtf8Len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}
static size_t cmpCodePointCount(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); i += cmpUtf8Len((unsigned char)s[i])) ++n;
    return n;
}
// Byte offset of the (1-based) code-point column in one line, clamped to
// the line end so a cursor past EOL still completes at the line end.
static size_t cmpByteOffsetForCol(const std::string& line, long col) {
    if (col <= 1) return 0;
    size_t byte = 0, cp = 1;
    while (byte < line.size() && cp < (size_t)col) {
        byte += cmpUtf8Len((unsigned char)line[byte]);
        ++cp;
    }
    return byte;
}
static std::string cmpDisplayName(const CmpCandidate& c, bool zh) {
    if (zh && !c.nameZh.empty()) return c.nameZh;
    return c.name;
}
static std::string cmpDocFor(const CmpCandidate& c, bool zh) {
    if (zh) return c.doc.empty() ? c.docEn : c.doc;
    return c.docEn.empty() ? c.doc : c.docEn;
}
static std::string cmpCandidateJson(const CmpCandidate& c) {
    return std::string("{\"name\": ") + pkgJsonQuote(c.name) +
           ", \"name_zh\": " + pkgJsonQuote(c.nameZh) +
           ", \"kind\": " + pkgJsonQuote(c.kind) +
           ", \"signature\": " + pkgJsonQuote(c.signature) +
           ", \"package\": " + pkgJsonQuote(c.package) +
           ", \"doc\": " + pkgJsonQuote(c.doc) +
           ", \"doc_en\": " + pkgJsonQuote(c.docEn) +
           ", \"source\": " + pkgJsonQuote(c.source) + "}";
}

// Parse source text in place (never from disk): the file directive wins,
// then the project default, then zh; a file parses in exactly one of the
// two languages, so retry once in the other like pkgParseSource does.
static bool cmpParseText(const std::string& src, const std::string& path,
                         const aster_cn::ProjectLanguageConfig& cfg,
                         aster_cn::Program& out) {
    aster_cn::Language lang = aster_cn::Language::Zh;
    try {
        lang = aster_cn::selectLanguage(src, false, aster_cn::Language::Zh, cfg, path);
    } catch (...) {
        lang = aster_cn::Language::Zh;
    }
    try {
        out = aster_cn::parseProgram(src, lang, path);
        return true;
    } catch (...) {
        try {
            out = aster_cn::parseProgram(
                src, lang == aster_cn::Language::Zh ? aster_cn::Language::En
                                                    : aster_cn::Language::Zh,
                path);
            return true;
        } catch (...) {
            return false;
        }
    }
}
static std::string cmpFieldSignature(const aster_cn::StructFieldDeclaration& f) {
    std::string t = f.typeName;
    for (const auto& d : f.arrayDimensions) t += "[" + d + "]";
    return f.name + ": " + t;
}
static std::string cmpInterfaceMethodSignature(const aster_cn::InterfaceMethodSignature& m) {
    std::string s = m.name + "(";
    for (size_t i = 0; i < m.parameters.size(); ++i) {
        if (i) s += ", ";
        s += m.parameters[i].name + ": " + pkgParamType(m.parameters[i]);
    }
    s += ")";
    if (!m.returnType.empty()) s += ": " + m.returnType;
    return s;
}
// "name: Type" -> Type; "" when the signature carries no type.
static std::string cmpTypeOfFieldSignature(const std::string& sig) {
    const size_t colon = sig.find(": ");
    if (colon == std::string::npos) return std::string();
    return sig.substr(colon + 2);
}
// "name(params): Ret" -> Ret; "" when there is no return type.
static std::string cmpReturnOfMethodSignature(const std::string& sig) {
    const size_t close = sig.rfind("): ");
    if (close == std::string::npos) return std::string();
    return sig.substr(close + 3);
}
// Chinese display names for the built-in container fields, completion-only.
// The language itself spells these fields in English (cnCanonicalFieldName
// only maps string_view data/len in code), so this table feeds name_zh on
// member candidates: cmpFilterPrefix matches Chinese prefixes against it
// and cmpDisplayName shows it in zh mode. data/len agree with
// cnCanonicalFieldName; count is 数量 (not 长度, which len already owns —
// the stdlib doc prose calling count 长度 is loose wording); cap is 容量,
// ents is 条目. Any other field name gets "" (no Chinese name).
static std::string cmpFieldNameZh(const std::string& fieldName) {
    if (fieldName == "data") return "数据";
    if (fieldName == "len") return "长度";
    if (fieldName == "count") return "数量";
    if (fieldName == "cap") return "容量";
    if (fieldName == "ents") return "条目";
    return std::string();
}
// Alternate spellings of the manifest container structs, completion-only.
// Each alias is registered as an additional key in the types map (see
// cmpCompleteWithCursor), so every existing lookup resolves it with no
// lookup-site changes. Chinese names come from the structs' doc comments
// in stdlib/aster_std.ast — 字符串视图 (:149), 字节缓冲 (:1158),
// 向量 (:1257, "i32 向量"), 指针向量 (:1261) — and the spec §4.10 title
// for 映射 (its :2087 doc says 映射表); string_view is the language's own
// builtin spelling for AsterStringView (spec line 553), listed alongside
// its Chinese twin. The language accepts the four Chinese spellings in
// zh source too (cn_keywords.def maps them to the canonical struct names,
// exactly like 字符串视图); this table only teaches completion to resolve
// them, and stays unchanged by that.
static const char* kCmpTypeAliases[][2] = {
    {"AsterStringView", "字符串视图"},
    {"AsterStringView", "string_view"},
    {"Buf", "字节缓冲"},
    {"Vec32", "向量"},
    {"VecPtr", "指针向量"},
    {"Map", "映射"},
};
// Chinese display name of a manifest struct, for isType candidates: the
// alias whose first byte is non-ASCII is the Chinese spelling (the table
// also holds string_view, the language's English builtin spelling for
// AsterStringView). "" when the canonical name has no Chinese alias, so
// unrelated types (package types, user structs) are untouched.
static std::string cmpTypeNameZh(const std::string& canonical) {
    for (const auto& a : kCmpTypeAliases)
        if (canonical == a[0] && ((unsigned char)a[1][0] >= 0x80))
            return std::string(a[1]);
    return std::string();
}
// Manifest struct signatures carry their fields ("struct Buf { data: ptr,
// count: i32, cap: i32 }"), so stdlib struct members need no source read.
static void cmpStructFieldsFromSignature(const std::string& sig,
                                         std::vector<CmpCandidate>& members) {
    const size_t open = sig.find('{');
    const size_t close = sig.rfind('}');
    if (open == std::string::npos || close == std::string::npos || close <= open) return;
    const std::string inner = sig.substr(open + 1, close - open - 1);
    size_t pos = 0;
    while (pos < inner.size()) {
        const size_t comma = inner.find(',', pos);
        std::string field = trimWs(inner.substr(pos, comma == std::string::npos
                                                           ? std::string::npos
                                                           : comma - pos));
        const size_t colon = field.find(':');
        if (!field.empty() && colon != std::string::npos) {
            const std::string fname = trimWs(field.substr(0, colon));
            const std::string ftype = trimWs(field.substr(colon + 1));
            if (!fname.empty())
                members.push_back(CmpCandidate{fname, cmpFieldNameZh(fname), "field",
                                               fname + ": " + ftype, "", "", "", "member"});
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
}
static void cmpCollectFile(const aster_cn::Program& prog, const std::string& sourceLabel,
                           CmpFileData& data, bool onlyPublic = false,
                           const std::map<unsigned, PkgDocText>* docs = nullptr,
                           const std::vector<std::string>* docLines = nullptr) {
    data.parsed = true;
    // Package-side doc comments (pkgExtractDocComments / pkgDocForDecl,
    // same extraction as pkgCollectExports). Null on the file/project
    // paths, which never carried docs; only the package loader passes
    // them, so existing callers are byte-identical.
    auto docFor = [&](unsigned line) {
        if (!docs || !docLines) return PkgDocText{};
        return pkgDocForDecl(*docs, *docLines, line);
    };
    auto addType = [&](const std::string& name, const std::string& kind,
                       const std::string& sig, std::vector<CmpCandidate> members,
                       const PkgDocText& doc = PkgDocText{}) {
        if (name.empty() || data.types.count(name)) return;
        CmpTypeInfo info;
        info.name = name;
        info.kind = kind;
        info.signature = sig;
        info.members = std::move(members);
        data.types[name] = std::move(info);
        data.topLevel.push_back(
            CmpCandidate{name, "", kind, sig, "", doc.zh, doc.en, sourceLabel});
    };
    for (const auto& s : prog.structures) {
        if (onlyPublic && s.visibility != "public") continue;
        std::vector<CmpCandidate> members;
        for (const auto& f : s.fields)
            members.push_back(CmpCandidate{f.name, cmpFieldNameZh(f.name), "field", cmpFieldSignature(f),
                                           "", "", "", sourceLabel});
        addType(s.name, "struct", pkgStructSignature(s), std::move(members),
                docFor(s.line));
    }
    for (const auto& e : prog.enums) {
        if (onlyPublic && e.visibility != "public") continue;
        std::vector<CmpCandidate> members;
        for (const auto& m : e.members)
            members.push_back(
                CmpCandidate{m.name, "", "member", m.name, "", "", "", sourceLabel});
        addType(e.name, "enum", pkgEnumSignature(e), std::move(members),
                docFor(e.line));
    }
    for (const auto& c : prog.classes) {
        if (onlyPublic && c.visibility != "public") continue;
        std::vector<CmpCandidate> members;
        for (const auto& f : c.fields)
            members.push_back(CmpCandidate{f.name, cmpFieldNameZh(f.name), "field", cmpFieldSignature(f),
                                           "", "", "", sourceLabel});
        for (const auto& m : c.methods) {
            members.push_back(CmpCandidate{m.name, "", "method", pkgMethodSignature(m),
                                           "", "", "", sourceLabel});
            if (!data.fnReturns.count(m.name)) data.fnReturns[m.name] = m.returnType;
        }
        addType(c.name, "class", pkgClassSignature(c), std::move(members),
                docFor(c.line));
    }
    for (const auto& i : prog.interfaceClasses) {
        if (onlyPublic && i.visibility != "public") continue;
        std::vector<CmpCandidate> members;
        for (const auto& m : i.methods)
            members.push_back(CmpCandidate{m.name, "", "method",
                                           cmpInterfaceMethodSignature(m), "", "", "",
                                           sourceLabel});
        addType(i.name, "class", pkgInterfaceSignature(i), std::move(members),
                docFor(i.line));
    }
    for (const auto& a : prog.aliases)
        addType(a.name, "type", "type " + a.name + " = " + a.typeName, {},
                docFor(a.line));
    for (const auto& m : prog.methods) {
        if (onlyPublic && m.visibility != "public") continue;
        const PkgDocText doc = docFor(m.line);
        data.topLevel.push_back(
            CmpCandidate{m.name, "", "function", pkgMethodSignature(m), "", doc.zh,
                         doc.en, sourceLabel});
        if (!data.fnReturns.count(m.name)) data.fnReturns[m.name] = m.returnType;
    }
    for (const auto& l : prog.layouts) {
        if (onlyPublic && l.visibility != "public") continue;
        std::string sig = l.name + "(";
        for (size_t i = 0; i < l.parameters.size(); ++i) {
            if (i) sig += ", ";
            sig += l.parameters[i].name + ": " + pkgParamType(l.parameters[i]);
        }
        sig += ")";
        if (!l.returnType.empty()) sig += ": " + l.returnType;
        const PkgDocText doc = docFor(l.line);
        data.topLevel.push_back(
            CmpCandidate{l.name, "", "layout", sig, "", doc.zh, doc.en,
                         sourceLabel});
        if (!data.fnReturns.count(l.name)) data.fnReturns[l.name] = l.returnType;
    }
    for (const auto& g : prog.globals) {
        if (onlyPublic && g.visibility != "public") continue;
        const bool isConst = g.kind == "ConstantDeclaration";
        const PkgDocText doc = docFor(g.line);
        data.topLevel.push_back(CmpCandidate{g.name, "", isConst ? "const" : "global",
                                             pkgGlobalSignature(g), "", doc.zh, doc.en,
                                             sourceLabel});
        data.globalTypes.emplace_back(g.name, g.typeName);
    }
}
static void cmpAddManifestTypes(const PkgManifest& manifest,
                                std::map<std::string, CmpTypeInfo>& types) {
    for (const auto& e : manifest.exports) {
        if (e.kind != "struct" || types.count(e.name)) continue;
        CmpTypeInfo info;
        info.name = e.name;
        info.kind = "struct";
        info.signature = e.signature;
        cmpStructFieldsFromSignature(e.signature, info.members);
        types[e.name] = std::move(info);
    }
}
// The type of a member of a known type: a field's declared type, or a
// method's return type. "" when the member does not exist there.
static std::string cmpMemberType(const std::string& typeName, const std::string& member,
                                 const std::map<std::string, CmpTypeInfo>& types) {
    const auto it = types.find(typeName);
    if (it == types.end()) return std::string();
    for (const auto& m : it->second.members) {
        if (m.name != member) continue;
        if (m.kind == "field") return cmpTypeOfFieldSignature(m.signature);
        if (m.kind == "method") return cmpReturnOfMethodSignature(m.signature);
        return std::string();
    }
    return std::string();
}
static std::string cmpInferType(const aster_cn::Expression& expr,
                                const std::map<std::string, std::string>& scope,
                                const std::map<std::string, CmpTypeInfo>& types,
                                const std::map<std::string, std::string>& fnReturns) {
    if (expr.kind == "Identifier") {
        const auto it = scope.find(expr.value);
        if (it != scope.end()) return it->second;
        return std::string();
    }
    if (expr.kind == "StringLiteral") return "string";
    if (expr.kind == "IntegerLiteral") return "i64";
    if (expr.kind == "FloatLiteral") return "f64";
    if (expr.kind == "BoolLiteral" || expr.kind == "TrueLit" || expr.kind == "FalseLit")
        return "bool";
    if (expr.kind == "StructLiteral") return expr.value;
    if (expr.kind == "Call" && !expr.children.empty()) {
        const aster_cn::Expression& callee = expr.children[0];
        if (callee.kind == "Identifier") {
            if (types.count(callee.value)) return callee.value;
            const auto it = fnReturns.find(callee.value);
            if (it != fnReturns.end()) return it->second;
            return std::string();
        }
        if (callee.kind == "Member" && callee.children.size() == 2) {
            const std::string recv =
                cmpInferType(callee.children[0], scope, types, fnReturns);
            if (!recv.empty())
                return cmpMemberType(recv, callee.children[1].value, types);
        }
        return std::string();
    }
    if (expr.kind == "Member" && expr.children.size() == 2) {
        const std::string recv = cmpInferType(expr.children[0], scope, types, fnReturns);
        if (!recv.empty()) return cmpMemberType(recv, expr.children[1].value, types);
        return std::string();
    }
    if (expr.kind == "Index" && !expr.children.empty())
        return cmpInferType(expr.children[0], scope, types, fnReturns);
    return std::string();
}
static unsigned cmpMaxStmtLine(const std::vector<aster_cn::Statement>& stmts) {
    unsigned m = 0;
    for (const auto& s : stmts) {
        if (s.line > m) m = s.line;
        if (s.expression.line > m) m = s.expression.line;
        const unsigned b = cmpMaxStmtLine(s.body);
        if (b > m) m = b;
        const unsigned e = cmpMaxStmtLine(s.elseBody);
        if (e > m) m = e;
        for (const auto& br : s.branches) {
            const unsigned v = cmpMaxStmtLine(br);
            if (v > m) m = v;
        }
    }
    return m;
}
// Walk statements in source order, collecting locals declared strictly
// before the cursor (same line: strictly before the cursor column) into
// both the candidate list and the name->type scope map. Loop variables
// enter scope for their body. Closure bodies are not walked (see DESIGN).
static void cmpWalkScope(const std::vector<aster_cn::Statement>& stmts, long cursorLine,
                         long cursorCol,
                         const std::map<std::string, CmpTypeInfo>& types,
                         const std::map<std::string, std::string>& fnReturns,
                         std::map<std::string, std::string>& scope,
                         std::vector<CmpCandidate>& out) {
    for (const auto& s : stmts) {
        const bool before = (long)s.line < cursorLine ||
                            ((long)s.line == cursorLine && (long)s.column < cursorCol);
        if (s.kind == "VariableDeclaration" || s.kind == "ConstantDeclaration") {
            if (before && !s.name.empty() && !scope.count(s.name)) {
                std::string t = s.typeName;
                if (t.empty() && s.hasExpression)
                    t = cmpInferType(s.expression, scope, types, fnReturns);
                scope[s.name] = t;
                const bool isConst = s.kind == "ConstantDeclaration";
                out.push_back(CmpCandidate{s.name, "", isConst ? "const" : "variable",
                                           t.empty() ? s.name : s.name + ": " + t, "", "",
                                           "", "file"});
            }
            continue;
        }
        if (s.kind == "ForEachLoopStatement" || s.kind == "CountLoopStatement" ||
            s.kind == "EnumLoopStatement") {
            if (before && !s.name.empty() && !scope.count(s.name)) {
                scope[s.name] = s.kind == "CountLoopStatement" ? "i32" : std::string();
                out.push_back(CmpCandidate{s.name, "", "variable", s.name, "", "", "",
                                           "file"});
            }
        }
        cmpWalkScope(s.body, cursorLine, cursorCol, types, fnReturns, scope, out);
        cmpWalkScope(s.elseBody, cursorLine, cursorCol, types, fnReturns, scope, out);
        for (const auto& br : s.branches)
            cmpWalkScope(br, cursorLine, cursorCol, types, fnReturns, scope, out);
    }
}
// A module spelling as written in source (`文本`, `标准库.文本`,
// `standard.text`, an import alias target) -> the manifest package id.
static std::string cmpModulePackage(const std::string& name) {
    if (name == "标准库.文本" || name == "文本" || name == "standard.text")
        return "standard.text";
    if (name == "标准库" || name == "standard") return "standard";
    return std::string();
}
struct CmpReceiver {
    // Package: the receiver names an imported package (alias or
    // canonical name from the imports table); value is the name as
    // written, resolved to canonical at load time. The package's
    // sources are only loaded when this kind is reached, so naming a
    // package never touches the disk by itself.
    // Chain: a multi-segment chain (cmpResolveChainWalk) that ended at
    // a known type; members is that type's member list (possibly
    // empty, e.g. an integer field). ChainFailed: a multi-segment
    // chain whose middle segment did not resolve — the caller offers
    // zero rows, never the Unknown union.
    enum class Kind { Unknown, Module, Type, Package, Chain, ChainFailed } kind =
        Kind::Unknown;
    std::string value;  // package ("standard.text") or type name
    std::vector<CmpCandidate> members;  // Chain only
};
static CmpReceiver cmpResolveChain(const std::vector<std::string>& segments,
                                   const std::map<std::string, std::string>& scope,
                                   const std::map<std::string, CmpTypeInfo>& types,
                                   const std::map<std::string, std::string>& imports) {
    CmpReceiver out;
    if (segments.empty()) return out;
    std::string joined;
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i) joined += ".";
        joined += segments[i];
    }
    const std::string modulePkg = cmpModulePackage(joined);
    if (!modulePkg.empty()) {
        out.kind = CmpReceiver::Kind::Module;
        out.value = modulePkg;
        return out;
    }
    // An import alias or a canonical package name: the joined receiver
    // text is in the imports table (aliases and canonical names are
    // both keys there). This only names the package — whether its
    // sources load is decided at assembly time — so a stdlib alias
    // still resolves to Module above, and an unknown package falls
    // through to the variable/type chain below when it is not an
    // import at all.
    const auto impJoined = imports.find(joined);
    if (impJoined != imports.end()) {
        const std::string stdPkg = cmpModulePackage(impJoined->second);
        if (!stdPkg.empty()) {
            out.kind = CmpReceiver::Kind::Module;
            out.value = stdPkg;
            return out;
        }
        out.kind = CmpReceiver::Kind::Package;
        out.value = impJoined->second;
        return out;
    }
    std::string type;
    const auto var = scope.find(segments[0]);
    if (var != scope.end()) {
        type = var->second;
    } else if (types.count(segments[0])) {
        type = segments[0];
    } else {
        return out;
    }
    for (size_t i = 1; i < segments.size(); ++i) {
        if (type.empty()) return CmpReceiver();
        type = cmpMemberType(type, segments[i], types);
    }
    if (type.empty()) return CmpReceiver();
    out.kind = CmpReceiver::Kind::Type;
    out.value = type;
    return out;
}
// For one line, which byte positions are inside a string literal, a
// character literal, a `//` comment, or a `/* */` block comment — i.e.
// positions whose brackets and `;` are not code. A `"` or `'` opens a
// literal; `\` skips the next byte (the lexer's escape set); `//` masks
// the rest of the line; `/*` masks through the first `*/` (block
// comments do not nest, like the lexer). An unterminated literal or
// comment masks to the end of the string (the lexer rejects it anyway,
// so the caller falls back as before). The scan order mirrors the
// lexer: a `/*` inside a string does not open a comment, and a quote
// inside a comment does not open a literal.
static std::vector<char> cmpCodeMask(const std::string& s) {
    std::vector<char> mask(s.size(), 0);
    size_t i = 0;
    while (i < s.size()) {
        const char c = s[i];
        if (c == '"' || c == '\'') {
            mask[i] = 1;
            ++i;
            while (i < s.size() && s[i] != c) {
                mask[i] = 1;
                if (s[i] == '\\' && i + 1 < s.size()) {
                    ++i;
                    mask[i] = 1;
                }
                ++i;
            }
            if (i < s.size()) mask[i] = 1;
            ++i;
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            mask[i] = 1;
            mask[i + 1] = 1;
            i += 2;
            while (i < s.size()) {
                if (s[i] == '*' && i + 1 < s.size() && s[i + 1] == '/') {
                    mask[i] = 1;
                    mask[i + 1] = 1;
                    i += 2;
                    break;
                }
                mask[i] = 1;
                ++i;
            }
        } else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size()) mask[i++] = 1;
        } else {
            ++i;
        }
    }
    return mask;
}
// Mark a leading span of a line mask as non-code: the line starts
// inside a `/* */` block comment opened on an earlier line, and `n`
// is the byte length up to (and including) its closing `*/` — or the
// whole line when it never closes there.
static void cmpMaskLeading(std::vector<char>& mask, size_t n) {
    for (size_t k = 0; k < n && k < mask.size(); ++k) mask[k] = 1;
}
// Whether the line after `line` starts inside a `/* */` block comment,
// given whether `line` itself starts inside one. One line, lexer's
// rules: string/char literals (with `\` escapes) and `//` comments are
// honoured, so a `/*` inside them does not open a comment and a `"`
// inside a comment does not open a string; `*/` closes at the first
// occurrence (block comments do not nest).
static bool cmpLineEndsInBlockComment(const std::string& line,
                                      bool startsInComment) {
    bool inComment = startsInComment;
    size_t i = 0;
    while (i < line.size()) {
        if (inComment) {
            if (line[i] == '*' && i + 1 < line.size() && line[i + 1] == '/') {
                inComment = false;
                i += 2;
            } else {
                ++i;
            }
        } else if (line[i] == '"' || line[i] == '\'') {
            const char q = line[i];
            ++i;
            while (i < line.size() && line[i] != q) {
                if (line[i] == '\\' && i + 1 < line.size()) ++i;
                ++i;
            }
            if (i < line.size()) ++i;  // closing quote
        } else if (line[i] == '/' && i + 1 < line.size() &&
                   line[i + 1] == '/') {
            break;  // rest of the line is a line comment
        } else if (line[i] == '/' && i + 1 < line.size() &&
                   line[i + 1] == '*') {
            inComment = true;
            i += 2;
        } else {
            ++i;
        }
    }
    return inComment;
}
// True when the cursor sits inside a string literal, a character
// literal, a `//` comment, or a `/* */` block comment — i.e. no code
// completion applies there. Scans `prefix` (the line text before the
// cursor) from the block-comment state the cursor line begins in.
// A cursor just past a closing quote or `*/` is in code, not inside.
static bool cmpPrefixEndsInNonCode(const std::string& prefix,
                                   bool startsInComment) {
    bool inComment = startsInComment;
    size_t i = 0;
    while (i < prefix.size()) {
        if (inComment) {
            if (prefix[i] == '*' && i + 1 < prefix.size() &&
                prefix[i + 1] == '/') {
                inComment = false;
                i += 2;
            } else {
                ++i;
            }
        } else if (prefix[i] == '"' || prefix[i] == '\'') {
            const char q = prefix[i];
            ++i;
            while (i < prefix.size() && prefix[i] != q) {
                if (prefix[i] == '\\' && i + 1 < prefix.size()) ++i;
                ++i;
            }
            if (i >= prefix.size()) return true;  // unterminated: inside
            ++i;  // closing quote
        } else if (prefix[i] == '/' && i + 1 < prefix.size() &&
                   prefix[i + 1] == '/') {
            return true;  // rest of the prefix is a line comment
        } else if (prefix[i] == '/' && i + 1 < prefix.size() &&
                   prefix[i + 1] == '*') {
            inComment = true;
            i += 2;
        } else {
            ++i;
        }
    }
    return inComment;
}
// One segment of a dotted receiver chain: `name` (field, type or member),
// `name(...)` (a call; the argument text is never parsed, only skipped as
// a balanced-paren group), or `[...]` (an index; `name` empty when the
// index follows a call, e.g. `getArr()[0]`). A call after an index also
// has an empty name (`fns[0]()`).
struct CmpChainSeg {
    std::string name;
    bool isCall = false;
    bool isIndex = false;
};
// Parse receiver text before the trailing dot into chain segments, e.g.
// `界面.取应用().计数` -> [界面][取应用()][计数]. The text is scanned
// backwards first to find where the chain starts (identifiers, dots and
// balanced paren / bracket / angle groups belong to it); it is then split
// on top-level dots, and each piece is a base name (possibly carrying a
// balanced `<…>` generic suffix, e.g. `ptr<Math.App>`) followed by zero or
// more suffix groups: `(...)` (a call) or `[...]` (an index). Each group
// becomes its own segment. False on unbalanced groups or an empty piece:
// the caller then keeps the old single-segment extraction instead.
static bool cmpParseChainSegments(const std::string& chain,
                                  std::vector<CmpChainSeg>& out,
                                  size_t leadingMasked = 0) {
    out.clear();
    // Bracket positions inside a string/char literal or comment are
    // not code: a `(`/`)`/`[`/`]`/`<`/`>` there must not affect matching.
    // When the line has no literal or comment the mask is all false and
    // every scan below behaves exactly as before. `leadingMasked` is
    // the leading span the line starts inside a `/* */` comment from
    // (the chain is a prefix of the line, so it maps onto it directly).
    std::vector<char> mask = cmpCodeMask(chain);
    cmpMaskLeading(mask, leadingMasked);
    // The opener matching the closer at `closePos`, scanning backwards
    // (nested groups of the same kind count); npos when unbalanced.
    auto matchBack = [&](size_t closePos, char open, char close) -> size_t {
        size_t depth = 0;
        size_t j = closePos;
        for (;;) {
            if (!mask[j]) {
                if (chain[j] == close) ++depth;
                else if (chain[j] == open) {
                    if (--depth == 0) return j;
                }
            }
            if (j == 0) break;
            --j;
        }
        return std::string::npos;
    };
    size_t i = chain.size();
    while (i > 0) {
        const unsigned char c = (unsigned char)chain[i - 1];
        if (cmpIsIdentByte(c)) {
            size_t start = i - 1;
            while (start > 0 && ((unsigned char)chain[start - 1] & 0xC0) == 0x80)
                --start;
            i = start;
        } else if (c == ')') {
            const size_t j = matchBack(i - 1, '(', ')');
            if (j == std::string::npos) return false;
            i = j;
        } else if (c == ']') {
            // An index group: pair back to its `[`, as for `)`.
            const size_t j = matchBack(i - 1, '[', ']');
            if (j == std::string::npos) return false;
            i = j;
        } else if (c == '>') {
            // A generic suffix (`ptr<…>`): pair back to its `<`.
            const size_t j = matchBack(i - 1, '<', '>');
            if (j == std::string::npos) return false;
            i = j;
        } else if (c == '.') {
            --i;
        } else {
            break;
        }
    }
    const size_t textOff = i;
    const std::string text = chain.substr(i);
    if (text.empty()) return false;
    // Find the closer matching the opener at `openPos` (nested groups of
    // the same kind count); npos when unbalanced. `m` is the code mask for
    // `s`, indexed like `s` — masked positions are string/comment content.
    auto balancedFrom = [&](const std::string& s, size_t openPos, char open,
                            char close, const std::vector<char>& m) -> size_t {
        size_t depth = 0;
        for (size_t k = openPos; k < s.size(); ++k) {
            if (m[k]) continue;
            if (s[k] == open) ++depth;
            else if (s[k] == close) {
                if (--depth == 0) return k;
            }
        }
        return std::string::npos;
    };
    auto pushPiece = [&](size_t begin, size_t end) -> bool {
        const std::string piece = text.substr(begin, end - begin);
        if (piece.empty()) return false;
        // The piece's code mask, sliced from the chain mask.
        const std::vector<char> pmask(mask.begin() + textOff + begin,
                                      mask.begin() + textOff + end);
        size_t k = 0;
        while (k < piece.size() && cmpIsIdentByte((unsigned char)piece[k])) ++k;
        std::string name = piece.substr(0, k);
        if (k < piece.size() && piece[k] == '<') {
            // A generic suffix belongs to the name (`ptr<Math.App>`).
            const size_t close = balancedFrom(piece, k, '<', '>', pmask);
            if (close == std::string::npos) return false;
            name = piece.substr(0, close + 1);
            k = close + 1;
        }
        if (name.empty() && k >= piece.size()) return false;
        if (name.empty() && piece[k] != '(' && piece[k] != '[') return false;
        bool firstGroup = true;
        while (k < piece.size()) {
            if (piece[k] == '(') {
                const size_t close = balancedFrom(piece, k, '(', ')', pmask);
                if (close == std::string::npos) return false;
                if (firstGroup && !name.empty())
                    out.push_back(CmpChainSeg{name, true, false});
                else
                    out.push_back(CmpChainSeg{"", true, false});
                k = close + 1;
            } else if (piece[k] == '[') {
                const size_t close = balancedFrom(piece, k, '[', ']', pmask);
                if (close == std::string::npos) return false;
                if (firstGroup && !name.empty())
                    out.push_back(CmpChainSeg{name, false, false});
                out.push_back(CmpChainSeg{"", false, true});
                k = close + 1;
            } else {
                return false;
            }
            firstGroup = false;
        }
        if (firstGroup) {
            // No suffix groups: a plain name.
            if (name.empty()) return false;
            out.push_back(CmpChainSeg{name, false, false});
        }
        return true;
    };
    size_t parenDepth = 0;
    size_t bracketDepth = 0;
    size_t angleDepth = 0;
    size_t pieceStart = 0;
    for (size_t k = 0; k < text.size(); ++k) {
        if (mask[textOff + k]) continue;
        const char c = text[k];
        if (c == '(') {
            ++parenDepth;
        } else if (c == ')') {
            if (parenDepth == 0) return false;
            --parenDepth;
        } else if (c == '[') {
            ++bracketDepth;
        } else if (c == ']') {
            if (bracketDepth == 0) return false;
            --bracketDepth;
        } else if (c == '<' && parenDepth == 0 && bracketDepth == 0) {
            // A generic open outside any call/index group. Inside a
            // call's arguments `<` is the less-than operator, and the
            // paren depth already shields dots there.
            ++angleDepth;
        } else if (c == '>' && parenDepth == 0 && bracketDepth == 0) {
            if (angleDepth == 0) return false;
            --angleDepth;
        } else if (c == '.' && parenDepth == 0 && bracketDepth == 0 &&
                   angleDepth == 0) {
            if (!pushPiece(pieceStart, k)) return false;
            pieceStart = k + 1;
        }
    }
    if (parenDepth != 0 || bracketDepth != 0 || angleDepth != 0) return false;
    if (!pushPiece(pieceStart, text.size())) return false;
    return !out.empty();
}
// --- Type-string normalisation for chain receivers (leftover round). ---
// A type as written in a scope map, a field signature, or a fnReturns
// entry can be a pointer spelling, an array spelling, an alias, or a
// qualified package type. The one-layer helpers below peel a single layer
// each; cmpResolveTypeName loops them (bounded) until a named type in a
// known table is reached.
static std::string cmpDerefPtrType(const std::string& t) {
    std::string inner;
    if (t.rfind("ptr<", 0) == 0)
        inner = t.substr(4);
    else if (t.rfind("指针<", 0) == 0)
        inner = t.substr(7);  // "指针" is 6 bytes in UTF-8, plus '<'
    else
        return std::string();
    if (inner.empty() || inner.back() != '>') return std::string();
    inner.pop_back();
    int depth = 0;
    for (size_t k = 0; k < inner.size(); ++k) {
        if (inner[k] == '<') ++depth;
        else if (inner[k] == '>') {
            if (depth == 0) return std::string();
            --depth;
        }
    }
    if (depth != 0) return std::string();
    return inner;
}
static std::string cmpStripArrayDim(const std::string& t) {
    if (t.empty() || t.back() != ']') return std::string();
    const size_t open = t.rfind('[');
    if (open == std::string::npos) return std::string();
    return t.substr(0, open);
}
// The return type of a closure type spelling (`fn(…): R`,
// `closure(…): R`, `闭包(…): R`); "" when `t` is not a closure type. The
// matching close paren of the first `(` is found by balance counting, so
// a `): ` inside a parameter list cannot mislead it.
static std::string cmpClosureReturnType(const std::string& t) {
    size_t open = std::string::npos;
    if (t.rfind("fn(", 0) == 0) open = 2;
    else if (t.rfind("closure(", 0) == 0) open = 7;
    else if (t.rfind("闭包(", 0) == 0) open = 6;
    else return std::string();
    int depth = 0;
    for (size_t k = open; k < t.size(); ++k) {
        if (t[k] == '(') ++depth;
        else if (t[k] == ')') {
            if (--depth == 0) {
                // The return separator is `:` with an optional space:
                // closure type spellings render as `fn():Ret` (no space),
                // while source may write `fn(): Ret`.
                if (k + 1 < t.size() && t[k + 1] == ':') {
                    size_t start = k + 2;
                    if (start < t.size() && t[start] == ' ') ++start;
                    return t.substr(start);
                }
                return std::string();
            }
        }
    }
    return std::string();
}
// The target of an alias entry (`type X = Y` in the signature), or "".
static std::string cmpAliasTarget(const std::map<std::string, CmpTypeInfo>& table,
                                  const std::string& name) {
    const auto it = table.find(name);
    if (it == table.end() || it->second.kind != "type") return std::string();
    const size_t eq = it->second.signature.find(" = ");
    if (eq == std::string::npos) return std::string();
    std::string target = it->second.signature.substr(eq + 3);
    while (!target.empty() && (target.front() == ' ' || target.front() == '\t'))
        target.erase(target.begin());
    while (!target.empty() && (target.back() == ' ' || target.back() == '\t'))
        target.pop_back();
    return target;
}
// Resolve a type spelling to the table holding it and its canonical bare
// name. Peels pointer / array layers, follows aliases (bounded), and
// resolves qualified names through the imports table. Bare names never
// search other packages: the language does not resolve a bare imported
// type through an alias (verified §1.3: `let a: App` with only
// `@import("demo.math").alias("Math")` is A-060). `curTable` is where a
// bare name is tried first (the walker's current table); `extraTable` is
// tried after the global map (the walker's current package). Returns
// {nullptr, ""} when the spelling names no known type (builtin, closure,
// unknown).
static std::pair<const std::map<std::string, CmpTypeInfo>*, std::string>
cmpResolveTypeName(const std::string& type,
                   const std::map<std::string, CmpTypeInfo>& types,
                   const std::map<std::string, std::string>& imports,
                   const std::function<const CmpFileData*(const std::string&,
                                                          std::string*)>& loadPackage,
                   const std::map<std::string, CmpTypeInfo>* curTable,
                   const std::map<std::string, CmpTypeInfo>* extraTable) {
    std::string cur = type;
    const std::map<std::string, CmpTypeInfo>* table = curTable;
    for (int guard = 0; guard < 16; ++guard) {
        const std::string inner = cmpDerefPtrType(cur);
        if (!inner.empty()) {
            cur = inner;
            continue;
        }
        const std::string stripped = cmpStripArrayDim(cur);
        if (!stripped.empty()) {
            cur = stripped;
            continue;
        }
        if (!cmpClosureReturnType(cur).empty()) return {nullptr, std::string()};
        const size_t dot = cur.rfind('.');
        if (dot != std::string::npos) {
            const std::string head = cur.substr(0, dot);
            const std::string tail = cur.substr(dot + 1);
            const auto imp = imports.find(head);
            if (imp == imports.end()) return {nullptr, std::string()};
            std::string canonical;
            const CmpFileData* pkg = loadPackage(imp->second, &canonical);
            if (!pkg) return {nullptr, std::string()};
            const auto it = pkg->types.find(tail);
            if (it == pkg->types.end()) return {nullptr, std::string()};
            if (it->second.kind == "type") {
                const std::string target = cmpAliasTarget(pkg->types, tail);
                if (target.empty()) return {nullptr, std::string()};
                cur = target;
                table = &pkg->types;
                continue;
            }
            return {&pkg->types, tail};
        }
        const std::map<std::string, CmpTypeInfo>* found = nullptr;
        if (table && table->count(cur)) found = table;
        else if (types.count(cur)) found = &types;
        else if (extraTable && extraTable->count(cur)) found = extraTable;
        if (!found) return {nullptr, std::string()};
        const auto it = found->find(cur);
        if (it->second.kind == "type") {
            const std::string target = cmpAliasTarget(*found, cur);
            if (target.empty()) return {nullptr, std::string()};
            cur = target;
            table = found;
            continue;
        }
        return {found, cur};
    }
    return {nullptr, std::string()};
}
// The members of a known type from its own table, or empty when the type
// is not there.
static std::vector<CmpCandidate> cmpChainTypeMembers(
    const std::string& typeName,
    const std::map<std::string, CmpTypeInfo>* table) {
    if (!table) return {};
    const auto it = table->find(typeName);
    if (it == table->end()) return {};
    return it->second.members;
}
// Walk a multi-segment receiver chain left to right, resolving each
// segment against the module, package or type the previous one produced.
// One-segment chains also enter, but only when the caller established
// they are a shape the old paths cannot resolve at all (a pointer-type
// spelling, or a call on a closure-valued variable); every other
// single-segment receiver keeps the old cmpResolveChain / callCallee
// paths byte-for-byte.
// The loadPackage callback lazily loads one package by its requested
// name (alias or canonical) and reports the canonical name; it is the
// same loader the single-package branch below uses. Returns Chain (the
// final type's members, possibly empty), Module / Package when the whole
// chain is just a module / package head, ChainFailed when a segment after
// a resolved head did not resolve, or Unknown when the head itself did
// not resolve (an unimported package name, an unknown variable, an
// unloadable package) — only a failure after a resolved head suppresses
// the Unknown union.
static CmpReceiver cmpResolveChainWalk(
    const std::vector<CmpChainSeg>& segs,
    const std::map<std::string, std::string>& scope,
    const std::map<std::string, CmpTypeInfo>& types,
    const std::map<std::string, std::string>& imports,
    const std::map<std::string, std::string>& fnReturns,
    const PkgManifest& manifest,
    const std::function<const CmpFileData*(const std::string&,
                                           std::string*)>& loadPackage) {
    CmpReceiver failed;
    failed.kind = CmpReceiver::Kind::ChainFailed;
    if (segs.empty()) return failed;
    auto joinUpTo = [&](size_t n) {
        std::string j;
        for (size_t i = 0; i < n; ++i) {
            if (i) j += ".";
            j += segs[i].name;
        }
        return j;
    };
    enum class St { Start, Module, Package, Type };
    St st = St::Start;
    std::string modulePkg;            // Module state
    const CmpFileData* pkg = nullptr; // Package state
    std::string pkgRequested;         // Package state, name as written
    std::string typeName;             // Type state: raw type spelling
    // The table the current type's members live in (the global map, or
    // the package that defined the type), and the type's canonical bare
    // name in it. Null / empty when the current type string names
    // nothing known: later segments then fail, and a chain ending there
    // yields zero rows.
    const std::map<std::string, CmpTypeInfo>* typeTable = nullptr;
    std::string resolvedName;
    // Re-resolve the current raw type spelling (alias / pointer / array /
    // qualified spelling) to the table holding the named type. Bare names
    // prefer the current table, then the global map, then the current
    // package's table — the same order the old tableFor used.
    auto resolveCurrent = [&]() {
        const auto r = cmpResolveTypeName(typeName, types, imports, loadPackage,
                                          typeTable,
                                          pkg ? &pkg->types : nullptr);
        typeTable = r.first;
        resolvedName = r.second;
    };
    size_t i = 0;
    // --- Head: longest module / import prefix, else variable / type. ---
    size_t headLen = 0;
    for (size_t n = segs.size(); n >= 1; --n) {
        if (segs[n - 1].isCall) continue;  // a head never ends in a call
        const std::string joined = joinUpTo(n);
        const std::string module = cmpModulePackage(joined);
        if (!module.empty()) {
            modulePkg = module;
            st = St::Module;
            headLen = n;
            break;
        }
        // Mirror cmpResolveChain: an imports hit names the package by
        // its module name (the alias as written is only a key), and a
        // hit whose module is a stdlib module is a Module head.
        const auto imp = imports.find(joined);
        if (imp != imports.end()) {
            const std::string stdPkg = cmpModulePackage(imp->second);
            if (!stdPkg.empty()) {
                modulePkg = stdPkg;
                st = St::Module;
                headLen = n;
                break;
            }
            pkgRequested = imp->second;
            st = St::Package;
            headLen = n;
            break;
        }
    }
    if (headLen > 0) {
        i = headLen;
        if (st == St::Package) {
            std::string canonical;
            pkg = loadPackage(pkgRequested, &canonical);
            // The package is imported but unloadable (cf. C10 for a
            // single segment): its members are unknowable, so the
            // receiver is Unknown and the caller falls back to the
            // union — not a mid-chain failure.
            if (!pkg) return CmpReceiver();
        }
    } else {
        // No module / import head: the first segment must be a variable,
        // a type, a pointer-type spelling, or a call the current scope
        // can resolve. When it is none of those the receiver is genuinely
        // unknown (e.g. an unimported package's canonical name, C5) and
        // the caller falls back to the union — only a failure AFTER a
        // resolved head is a mid-chain failure.
        const std::string deref =
            segs[0].isCall ? std::string() : cmpDerefPtrType(segs[0].name);
        if (!deref.empty()) {
            // A pointer-type spelling as the whole receiver (`ptr<…>`,
            // g5): the members are the pointee's.
            typeName = deref;
            resolveCurrent();
        } else if (segs[0].isCall) {
            const auto it = fnReturns.find(segs[0].name);
            if (it != fnReturns.end() && !it->second.empty()) {
                typeName = it->second;
                resolveCurrent();
            } else {
                // A closure-valued variable as call head (c7): the scope
                // holds its closure type; take the return type.
                const auto vit = scope.find(segs[0].name);
                if (vit == scope.end()) return CmpReceiver();
                const std::string ret = cmpClosureReturnType(vit->second);
                if (ret.empty()) return CmpReceiver();
                typeName = ret;
                resolveCurrent();
            }
        } else {
            const auto var = scope.find(segs[0].name);
            if (var != scope.end()) {
                typeName = var->second;
            } else if (types.count(segs[0].name)) {
                typeName = segs[0].name;
            } else {
                return CmpReceiver();
            }
            resolveCurrent();
        }
        st = St::Type;
        i = 1;
    }
    // --- Fold the remaining segments. ---
    for (; i < segs.size(); ++i) {
        const CmpChainSeg& seg = segs[i];
        if (st == St::Module) {
            const PkgExport* found = nullptr;
            for (const auto& e : manifest.exports) {
                if (e.package == modulePkg && e.name == seg.name) {
                    found = &e;
                    break;
                }
            }
            if (!found) return failed;
            if (!seg.isCall) return failed;  // a function is not a value
            const auto ret = fnReturns.find(seg.name);
            if (ret == fnReturns.end() || ret->second.empty()) return failed;
            typeName = ret->second;
            resolveCurrent();
            st = St::Type;
        } else if (st == St::Package) {
            const auto typeIt = pkg->types.find(seg.name);
            if (typeIt != pkg->types.end()) {
                if (seg.isCall) return failed;  // a type is not callable
                if (typeIt->second.kind == "type") {
                    // A package alias names its target's members, not an
                    // empty list (a15). When the target does not resolve
                    // (alias to a builtin), the chain ends at the alias
                    // itself and yields zero rows.
                    const auto r = cmpResolveTypeName(
                        cmpAliasTarget(pkg->types, seg.name), types, imports,
                        loadPackage, &pkg->types, nullptr);
                    if (r.first != nullptr) {
                        typeName = r.second;
                        typeTable = r.first;
                        resolvedName = r.second;
                    } else {
                        typeName = seg.name;
                        typeTable = &pkg->types;
                        resolvedName = seg.name;
                    }
                    st = St::Type;
                    continue;
                }
                typeName = seg.name;
                typeTable = &pkg->types;
                resolvedName = seg.name;
                st = St::Type;
                continue;
            }
            const CmpCandidate* found = nullptr;
            for (const auto& c : pkg->topLevel) {
                if (c.name == seg.name) {
                    found = &c;
                    break;
                }
            }
            if (!found) return failed;
            if (found->kind == "function" || found->kind == "layout") {
                const auto ret = pkg->fnReturns.find(seg.name);
                if (ret == pkg->fnReturns.end() || ret->second.empty())
                    return failed;
                typeName = ret->second;
                resolveCurrent();
                st = St::Type;
            } else if (found->kind == "global" || found->kind == "const") {
                if (seg.isCall) return failed;  // a value is not callable
                const std::string t = cmpTypeOfFieldSignature(found->signature);
                if (t.empty()) return failed;
                typeName = t;
                resolveCurrent();
                st = St::Type;
            } else {
                return failed;
            }
        } else {  // St::Type
            if (seg.isIndex) {
                // Index: strip one array dimension, else dereference a
                // pointer, else keep the type (scope drops array
                // dimensions, so a plain element type is already right).
                const std::string stripped = cmpStripArrayDim(typeName);
                if (!stripped.empty()) {
                    typeName = stripped;
                } else {
                    const std::string inner = cmpDerefPtrType(typeName);
                    if (!inner.empty()) typeName = inner;
                }
                resolveCurrent();
                continue;
            }
            if (seg.name.empty()) {
                // A call with no name: only after an index (or another
                // call) — the current value must itself be a closure.
                if (!seg.isCall) return failed;
                const std::string ret = cmpClosureReturnType(typeName);
                if (ret.empty()) return failed;
                typeName = ret;
                resolveCurrent();
                continue;
            }
            if (!typeTable) return failed;
            const std::string next =
                cmpMemberType(resolvedName, seg.name, *typeTable);
            if (next.empty()) return failed;
            if (seg.isCall) {
                // A call segment must name a method — or a closure-valued
                // field, whose return type is the result type. A field
                // (or enum member) of the same spelling that is not a
                // closure is not callable.
                const auto typeIt = typeTable->find(resolvedName);
                if (typeIt == typeTable->end()) return failed;
                bool isMethod = false;
                bool isField = false;
                for (const auto& m : typeIt->second.members) {
                    if (m.name != seg.name) continue;
                    if (m.kind == "method") isMethod = true;
                    if (m.kind == "field") isField = true;
                }
                if (isMethod) {
                    typeName = next;
                } else if (isField) {
                    const std::string ret = cmpClosureReturnType(next);
                    if (ret.empty()) return failed;
                    typeName = ret;
                } else {
                    return failed;
                }
                resolveCurrent();
                continue;
            }
            typeName = next;
            resolveCurrent();
        }
    }
    CmpReceiver out;
    if (st == St::Module) {
        out.kind = CmpReceiver::Kind::Module;
        out.value = modulePkg;
        return out;
    }
    if (st == St::Package) {
        out.kind = CmpReceiver::Kind::Package;
        out.value = pkgRequested;
        return out;
    }
    out.kind = CmpReceiver::Kind::Chain;
    out.value = resolvedName.empty() ? typeName : resolvedName;
    out.members = cmpChainTypeMembers(resolvedName, typeTable);
    return out;
}
static std::vector<std::string> cmpSplitDots(const std::string& s) {
    std::vector<std::string> parts;
    size_t pos = 0;
    while (true) {
        const size_t dot = s.find('.', pos);
        parts.push_back(s.substr(pos, dot == std::string::npos ? std::string::npos
                                                               : dot - pos));
        if (dot == std::string::npos) break;
        pos = dot + 1;
    }
    return parts;
}
// Built-in type spellings, both languages; the display name follows
// --language, the other spelling stays matchable via the prefix filter.
static std::vector<CmpCandidate> cmpBuiltinTypes(bool zh) {
    static const char* kPairs[][2] = {
        {"i8", "字节"}, {"i16", "短整数"}, {"i32", "整数"}, {"i64", "长整数"},
        {"u8", "u字节"}, {"u16", "u短整数"}, {"u32", "u整数"}, {"u64", "u长整数"},
        {"f32", "单精度"}, {"f64", "小数"}, {"bool", "逻辑型"}, {"char", "字符"},
        {"string", "字符串"}, {"string_view", "字符串视图"}, {"ptr", "指针"},
        {"void", "空"},
    };
    std::vector<CmpCandidate> out;
    for (const auto& p : kPairs)
        out.push_back(CmpCandidate{p[0], p[1], "type", zh ? p[1] : p[0], "", "", "",
                                   "builtin"});
    return out;
}
static void cmpDedupeKeepFirst(std::vector<CmpCandidate>& cands) {
    std::set<std::string> seen;
    std::vector<CmpCandidate> kept;
    for (const auto& c : cands) {
        const std::string key = c.kind + "\n" + c.name + "\n" + c.nameZh;
        if (!seen.insert(key).second) continue;
        kept.push_back(c);
    }
    cands.swap(kept);
}
static std::vector<CmpCandidate> cmpFilterPrefix(std::vector<CmpCandidate> cands,
                                                 const std::string& prefix, bool zh) {
    if (prefix.empty()) return cands;
    std::vector<CmpCandidate> kept;
    for (const auto& c : cands) {
        const std::string disp = cmpDisplayName(c, zh);
        if (disp.rfind(prefix, 0) == 0 || c.name.rfind(prefix, 0) == 0 ||
            (!c.nameZh.empty() && c.nameZh.rfind(prefix, 0) == 0))
            kept.push_back(c);
    }
    return kept;
}

// Phase 3: completion timing in MICROseconds, split so the lookup budget is
// measured separately from the one-file incremental parse of the current
// file. parseUs = parsing the current file's (unsaved) text; lookupUs =
// everything else in the call (other files' collection + scope + assembly +
// render); totalUs = parseUs + lookupUs. The daemon reports its refresh
// time apart. Microsecond units: the whole lookup is sub-millisecond.
struct CmpTiming {
    long long parseUs = 0;
    long long lookupUs = 0;
    long long totalUs = 0;
};
// Stat one package file into its cache fingerprint (same fields as
// daemonStatFile, which lives further down; ::stat is enough here).
static bool cmpPkgStat(const std::string& path, CmpPkgFile& out) {
    struct stat sb;
    if (::stat(path.c_str(), &sb) != 0) return false;
    out.path = path;
    out.size = (uint64_t)sb.st_size;
    out.mtimeSec = (int64_t)sb.st_mtim.tv_sec;
    out.mtimeNsec = (int64_t)sb.st_mtim.tv_nsec;
    return true;
}
// Merge the package indexes of the search roots, first root winning
// per canonical name — the same first-found rule cnResolvePackageImports
// uses (its indexFirstFound), minus the hard errors: completion never
// reports a diagnostic, it silently takes the first package found
// (DESIGN.md §2.11 N14).
static CnPackageIndex cmpBuildPkgIndex(const std::vector<fs::path>& roots,
                                      const std::string& entry,
                                      const aster_cn::ProjectLanguageConfig& cfg) {
    CnPackageIndex merged;
    for (const auto& root : roots) {
        const CnPackageIndex found = cnIndexPackages(root, fs::path(entry), cfg);
        for (const auto& kv : found.filesByCanonical) {
            const std::string& canonical = kv.first;
            if (merged.filesByCanonical.count(canonical)) continue;
            merged.filesByCanonical.emplace(canonical, kv.second);
            merged.namesByCanonical.emplace(canonical,
                                            found.namesByCanonical.at(canonical));
            for (const auto& name : found.namesByCanonical.at(canonical))
                merged.canonicalByName.emplace(name, canonical);
        }
    }
    return merged;
}
// Load one package's public members for completion: parse each of its
// source files (best-effort, silent) and collect only public
// declarations, with doc comments. False when the package is not in the
// index or none of its files parses — the caller then falls back to the
// Unknown union. The parsed Program is deliberately not kept
// (data.prog stays empty): only the member tables are needed, so a
// daemon-cached package stays small. Package types never enter the
// global `types` map.
static bool cmpLoadPackage(const std::string& canonical, const CnPackageIndex& index,
                           const aster_cn::ProjectLanguageConfig& cfg,
                           CmpFileData& out, std::vector<CmpPkgFile>* filesOut) {
    const auto it = index.filesByCanonical.find(canonical);
    if (it == index.filesByCanonical.end() || it->second.empty()) return false;
    out.path = canonical;
    bool any = false;
    for (const auto& file : it->second) {
        std::string src;
        try {
            src = readFile(file);
        } catch (...) {
            continue;
        }
        aster_cn::Program prog;
        if (!cmpParseText(src, file, cfg, prog)) continue;
        const auto docs = pkgExtractDocComments(src);
        const auto lines = pkgSplitLines(src);
        cmpCollectFile(prog, "package", out, true, &docs, &lines);
        if (filesOut) {
            CmpPkgFile f;
            if (cmpPkgStat(file, f)) {
                f.sha256 = sha256Hex(src);
                filesOut->push_back(std::move(f));
            }
        }
        any = true;
    }
    return any;
}
// Whether the current file parses as English under its own configured
// language (file directive > project config > default zh). This is the
// language cmpParseText will use — NOT the --language CLI flag, which
// never reaches selectLanguage (a Chinese file with --language en still
// parses as Chinese; appending `;` to its repaired line would break it).
static bool cmpFileIsEnglish(const std::string& src, const std::string& path,
                             const aster_cn::ProjectLanguageConfig& cfg) {
    try {
        return aster_cn::selectLanguage(src, false, aster_cn::Language::Zh, cfg, path)
               == aster_cn::Language::En;
    } catch (...) {
        return false;
    }
}

// English statement terminator, shared by the member and type retries:
// closers owed by `base` + the already-typed structural tail after the
// cursor. `braceTail` also takes the tail from a `{` (function-header
// positions need the body opener, not a `;`); `semiFallback` appends `;`
// when the tail has no structural character (statements and aliases;
// never for headers — `;` after a header is a parse error). The scans
// are string-aware through the line's code mask (see cmpCodeMask): an
// opener inside a string literal no longer counts as owed, and a
// structural character inside a string no longer ends the tail.
static std::string cmpEnglishTerminator(const std::string& base,
                                        const std::string& lineText,
                                        long colNo, bool braceTail,
                                        bool semiFallback,
                                        size_t leadingMasked = 0) {
    // The mask is computed on the whole line: `base` is a prefix of it
    // (plus, for isType, the appended dummy type, which is code), and the
    // tail starts mid-line, so a literal opened before the cursor still
    // masks the tail correctly. `leadingMasked` is the leading span the
    // line starts inside a `/* */` comment from.
    std::vector<char> mask = cmpCodeMask(lineText);
    cmpMaskLeading(mask, leadingMasked);
    // Closers still owed by `base`, innermost first (stack top first).
    std::string owed;
    {
        std::string stack;
        for (size_t bi = 0; bi < base.size(); ++bi) {
            if (bi < mask.size() && mask[bi]) continue;
            const char c = base[bi];
            if (c == '(') stack += ')';
            else if (c == '[') stack += ']';
            else if ((c == ')' || c == ']') && !stack.empty() &&
                     stack.back() == c)
                stack.pop_back();
        }
        owed.assign(stack.rbegin(), stack.rend());
    }
    const size_t tailOff = cmpByteOffsetForCol(lineText, colNo);
    const std::string tail =
        tailOff < lineText.size() ? lineText.substr(tailOff) : std::string();
    size_t k = std::string::npos;
    for (size_t i = 0; i < tail.size(); ++i) {
        if (tailOff + i < mask.size() && mask[tailOff + i]) continue;
        const char c = tail[i];
        if (c == ';' || c == '}' || c == ')' || c == ']' ||
            (braceTail && c == '{')) { k = i; break; }
    }
    if (k == std::string::npos)
        return semiFallback ? base + owed + ";" : base + owed;
    if (tail[k] == ';') return base + owed + tail.substr(k);
    if (tail[k] == '}') return base + owed + ";" + tail.substr(k);
    if (tail[k] == '{') return base + owed + tail.substr(k);
    if (!owed.empty() && owed[0] == tail[k]) return base + owed.substr(1) + tail.substr(k);
    return base + owed + tail.substr(k);
}

// English member repair, second attempt only: `rest` minus its trailing
// `.`, plus the statement terminator / closers the plain repair dropped.
static std::string cmpRepairEnglishMember(const std::string& rest,
                                          const std::string& lineText,
                                          long colNo,
                                          size_t leadingMasked = 0) {
    // rest ends with '.'.
    return cmpEnglishTerminator(rest.substr(0, rest.size() - 1), lineText,
                                colNo, false, true, leadingMasked);
}

// English type repair, second attempt only: `rest` is a dangling type
// annotation (`let y:`, `fn f(x:`, `type T =`) completed with a dummy
// type; the plain repair has no terminator, so an English line never
// parses. The dummy is always `i32` here — the retry only runs for
// English files, whatever `--language` said.
static std::string cmpRepairEnglishType(const std::string& rest,
                                        const std::string& lineText,
                                        long colNo,
                                        size_t leadingMasked = 0) {
    // Header detection: the `:` belongs to a function header when `rest`
    // holds an unclosed `(` (`fn f(x:`) or ends in `()` (`fn f():`).
    // A `let` inside a one-liner header (`fn main(): i32 { let y:`) has
    // neither — its `(` is balanced and it does not end in `)`.
    bool isHeader = false;
    std::string s = rest;
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    if (!s.empty() && s.back() == ':') s.pop_back();
    if (!s.empty() && s.back() == ')') isHeader = true;
    else {
        // `rest` is a prefix of the line, so the line's code mask covers
        // `s` too: a `(` inside a string literal must not mark a `let`
        // line as a function header.
        std::vector<char> mask = cmpCodeMask(lineText);
        cmpMaskLeading(mask, leadingMasked);
        int depth = 0;
        for (size_t i = s.size(); i-- > 0;) {
            if (i < mask.size() && mask[i]) continue;
            if (s[i] == ')') ++depth;
            else if (s[i] == '(') {
                if (depth == 0) { isHeader = true; break; }
                --depth;
            }
        }
    }
    return cmpEnglishTerminator(rest + " i32", lineText, colNo, true,
                                !isHeader, leadingMasked);
}

// The offset just past the last `type`/`类型` keyword token in `s`
// (mask-aware: keywords inside strings/comments do not count), or
// npos. `type` needs a non-identifier byte before it and a blank after
// it (`typeName` is not a declaration); a Chinese name may abut `类型`
// directly, but the keyword itself must not be part of a longer
// identifier either.
static size_t cmpLastAliasKeywordEnd(const std::string& s,
                                     const std::vector<char>& mask) {
    size_t found = std::string::npos;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i < mask.size() && mask[i]) continue;
        if (i + 6 <= s.size() && s.compare(i, 6, "类型") == 0) {
            if (i > 0 && cmpIsIdentByte((unsigned char)s[i - 1])) continue;
            found = i + 6;
            i += 5;
        } else if (i + 4 <= s.size() && s.compare(i, 4, "type") == 0) {
            if (i > 0 && cmpIsIdentByte((unsigned char)s[i - 1])) continue;
            if (i + 4 >= s.size() || (s[i + 4] != ' ' && s[i + 4] != '\t'))
                continue;
            found = i + 4;
            i += 3;
        }
    }
    return found;
}
// After the alias keyword ending at `kwEnd`, the rest of `s` is
// ` <ident> =` (blanks allowed around the name): the cursor line
// declares an alias whose name is that identifier.
static bool cmpAliasKeywordTail(const std::string& s, size_t kwEnd) {
    size_t i = kwEnd;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    const size_t start = i;
    while (i < s.size() && cmpIsIdentByte((unsigned char)s[i])) ++i;
    if (i == start) return false;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return i + 1 == s.size() && s[i] == '=';
}
// The alias name declared on this line up to the cursor
// (`type T =` / `类型 点 =`), or "". The name follows the LAST alias
// keyword on the line: with two aliases on one line
// (`type A = i32; type T =`) the cursor-line one is T, not A. English
// needs a space/tab after `type` (`typeName` is not a declaration);
// a Chinese name may abut `类型` directly. The name is read with
// cmpIsIdentByte, so multi-byte (Chinese) identifiers work.
static std::string cmpCursorAliasName(const std::string& rest) {
    const std::vector<char> mask = cmpCodeMask(rest);
    const size_t kwEnd = cmpLastAliasKeywordEnd(rest, mask);
    if (kwEnd == std::string::npos) return "";
    size_t i = kwEnd;
    while (i < rest.size() && (rest[i] == ' ' || rest[i] == '\t')) ++i;
    const size_t start = i;
    while (i < rest.size() && cmpIsIdentByte((unsigned char)rest[i])) ++i;
    return rest.substr(start, i - start);
}

// The cursor-mode completion. Returns the process exit code (0; all
// failures degrade silently to a package-only listing, never to stderr).
static int cmpCompleteWithCursor(const PkgManifest& manifest, bool zh,
                                 const std::string& formatOpt,
                                 const std::string& projectPath,
                                 const aster_cn::ProjectLanguageConfig& projConfig,
                                 const std::string& fileArg,
                                 const std::string& fileSrc, long cursorLine,
                                 long cursorCol,
                                 // Phase 3: when non-null, the daemon's resident
                                 // parses (canonical path -> parsed program).
                                 // A project file missing from the table falls
                                 // back to a disk parse, so a stale daemon
                                 // state can only cost time, never candidates.
                                 const std::map<std::string, const aster_cn::Program*>* residentProgs = nullptr,
                                 // B: when non-null, the daemon's package
                                 // cache (canonical name -> collected public
                                 // members + file fingerprints). A cache hit
                                 // answers without touching the disk; a miss
                                 // loads the package and writes it back into
                                 // the cache, so the next request for the
                                 // same package is a hit. Null on the cold
                                 // path: every request loads fresh.
                                 CmpPkgCache* residentPkgs = nullptr,
                                 // Phase 3: when non-null, the rendered output
                                 // is written here instead of stdout (the
                                 // daemon ships it inside its result JSON).
                                 std::string* outText = nullptr,
                                 CmpTiming* timingOut = nullptr) {
    const auto cmpT0 = std::chrono::steady_clock::now();
    // --- Cursor context from the effective source text. ---
    const std::vector<std::string> lines = pkgSplitLines(fileSrc);
    long lineNo = cursorLine;
    if (lineNo < 1) lineNo = 1;
    if (!lines.empty() && lineNo > (long)lines.size()) lineNo = (long)lines.size();
    if (lines.empty()) lineNo = 1;
    std::string lineText = lines.empty() ? std::string() : lines[lineNo - 1];
    if (!lineText.empty() && lineText.back() == '\r') lineText.pop_back();
    long colNo = cursorCol;
    if (colNo < 1) colNo = 1;
    const long maxCol = (long)cmpCodePointCount(lineText) + 1;
    if (colNo > maxCol) colNo = maxCol;
    const std::string prefix =
        lineText.substr(0, cmpByteOffsetForCol(lineText, colNo));
    std::string partial;
    {
        size_t i = prefix.size();
        while (i > 0 && cmpIsIdentByte((unsigned char)prefix[i - 1])) {
            size_t start = i - 1;
            while (start > 0 && ((unsigned char)prefix[start - 1] & 0xC0) == 0x80) --start;
            i = start;
        }
        partial = prefix.substr(i);
    }
    std::string rest = prefix.substr(0, prefix.size() - partial.size());
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t')) rest.pop_back();
    const std::string trimmedLine = trimWs(lineText);
    const bool isImport = trimmedLine.rfind("导入", 0) == 0 ||
                          trimmedLine.rfind("include", 0) == 0;
    // --- Cursor-line code mask, including block comments. ---
    // The scans below (chain parsing, call-callee extraction, the
    // English repair) all work on prefixes of this line; they share
    // the leading-comment span so a bracket inside a comment never
    // counts as code. A block comment may start on an earlier line:
    // fold the block-comment state over the lines above the cursor.
    bool startsInBlockComment = false;
    for (long i = 0; i < lineNo - 1 && i < (long)lines.size(); ++i)
        startsInBlockComment =
            cmpLineEndsInBlockComment(lines[i], startsInBlockComment);
    size_t leadingMasked = 0;
    if (startsInBlockComment) {
        const size_t close = lineText.find("*/");
        leadingMasked =
            close == std::string::npos ? lineText.size() : close + 2;
    }
    bool isMember = false;
    std::string receiverText;
    std::string callCallee;  // bare identifier callee of a `f().x` receiver
    if (!rest.empty() && rest.back() == '.') {
        isMember = true;
        std::string chain = rest.substr(0, rest.size() - 1);
        while (!chain.empty() && (chain.back() == ' ' || chain.back() == '\t'))
            chain.pop_back();
        size_t i = chain.size();
        while (i > 0 &&
               (cmpIsIdentByte((unsigned char)chain[i - 1]) || chain[i - 1] == '.')) {
            size_t start = i - 1;
            while (start > 0 && ((unsigned char)chain[start - 1] & 0xC0) == 0x80) --start;
            i = start;
        }
        receiverText = chain.substr(i);
        // A call result as receiver: `makePoint().x` — record the
        // callee; its return type is resolved after parsing, below.
        // The backward paren match skips string/comment content (see
        // cmpCodeMask): a `)` inside a string argument must not count.
        if (i > 0 && chain[i - 1] == ')') {
            std::vector<char> chainMask = cmpCodeMask(chain);
            cmpMaskLeading(chainMask, leadingMasked);
            size_t depth = 0;
            size_t j = i - 1;
            size_t openPos = std::string::npos;
            for (;;) {
                if (!chainMask[j]) {
                    if (chain[j] == ')') ++depth;
                    if (chain[j] == '(') {
                        if (--depth == 0) {
                            openPos = j;
                            break;
                        }
                    }
                }
                if (j == 0) break;
                --j;
            }
            if (openPos != std::string::npos && openPos > 0) {
                size_t k = openPos;
                while (k > 0 && cmpIsIdentByte((unsigned char)chain[k - 1])) {
                    size_t start = k - 1;
                    while (start > 0 && ((unsigned char)chain[start - 1] & 0xC0) == 0x80)
                        --start;
                    k = start;
                }
                callCallee = chain.substr(k, openPos - k);
            }
        }
    }
    // Type position: the stripped prefix ends with ':' (variable /
// parameter / return-type / base-class annotation, or a type alias RHS
    // after '='), so only types are offered.
    bool isType = false;
    if (!isMember && !isImport) {
        std::string stripped = rest;
        while (!stripped.empty() && (stripped.back() == ' ' || stripped.back() == '\t'))
            stripped.pop_back();
        if (!stripped.empty() && stripped.back() == ':') isType = true;
        if (!isType && !stripped.empty() && stripped.back() == '=' &&
            (trimmedLine.rfind("类型", 0) == 0 || trimmedLine.rfind("type", 0) == 0))
            isType = true;
        // A mid-line alias (`fn h(): i32 { return 0; } type T =`): the
        // declaration starts at the last `type`/`类型` keyword on the
        // line, not necessarily at its start. The line-start rule above
        // is kept verbatim, so line-start cases are byte-identical.
        if (!isType && !stripped.empty() && stripped.back() == '=') {
            std::vector<char> smask = cmpCodeMask(stripped);
            cmpMaskLeading(smask, leadingMasked);
            const size_t kw = cmpLastAliasKeywordEnd(stripped, smask);
            if (kw != std::string::npos && cmpAliasKeywordTail(stripped, kw))
                isType = true;
        }
    }
    // Member type position: same rule as isType, but for a member access
    // (`变量 y: 几何.` vs `返回 数学.`). The text before the receiver
    // chain (the trailing '.' and the receiver itself stripped off)
    // decides: ':' ends a type annotation, '=' after a leading
    // `类型`/`type` ends an alias RHS. Anything else is a value position.
    bool isMemberType = false;
    if (isMember && !receiverText.empty()) {
        std::string before = rest;
        if (!before.empty() && before.back() == '.') before.pop_back();
        if (before.size() >= receiverText.size())
            before.resize(before.size() - receiverText.size());
        while (!before.empty() && (before.back() == ' ' || before.back() == '\t'))
            before.pop_back();
        if (!before.empty() && before.back() == ':') isMemberType = true;
        if (!isMemberType && !before.empty() && before.back() == '=' &&
            (trimmedLine.rfind("类型", 0) == 0 || trimmedLine.rfind("type", 0) == 0))
            isMemberType = true;
        // Mid-line alias, as in isType above (`... type T = Math.`):
        // the declaration starts at the last alias keyword on the line.
        if (!isMemberType && !before.empty() && before.back() == '=') {
            std::vector<char> bmask = cmpCodeMask(before);
            cmpMaskLeading(bmask, leadingMasked);
            const size_t kw = cmpLastAliasKeywordEnd(before, bmask);
            if (kw != std::string::npos && cmpAliasKeywordTail(before, kw))
                isMemberType = true;
        }
    }

    // The cursor sits inside a string/char literal or a comment: no code
    // completion applies there, so offer nothing instead of the
    // expression-position fallback (which would list scope members and
    // stdlib exports inside a string). Import lines are exempt:
    // `include "..."` still offers the known modules.
    if (!isImport && cmpPrefixEndsInNonCode(prefix, startsInBlockComment)) {
        std::string rendered;
        if (formatOpt == "json") rendered = "[\n\n]\n";
        if (outText) *outText = rendered;
        else std::cout << rendered;
        if (timingOut) {
            timingOut->parseUs = 0;
            timingOut->totalUs = usSince(cmpT0);
            timingOut->lookupUs = timingOut->totalUs;
        }
        return 0;
    }


    // The text at the cursor is, by construction, incomplete: `返回 p.`
    // and `变量 n:` do not parse. Repair only the cursor line (line
    // numbers are preserved) before parsing: cut a member access back to
    // its receiver, and complete a dangling type annotation with a dummy
    // type. Text after the cursor on that line is dropped — it is the
    // identifier/expression still being typed.
    // Rebuild the source with one repaired cursor line (line numbers are
    // preserved); the English retry below reuses it with a different
    // repaired line.
    auto buildParseSrc = [&](const std::string& repairedLine) {
        std::string rebuilt;
        for (size_t i = 0; i < lines.size(); ++i) {
            if ((long)i == lineNo - 1) rebuilt += repairedLine;
            else rebuilt += lines[i];
            rebuilt += "\n";
        }
        return rebuilt;
    };
    std::string parseSrc = fileSrc;
    if (isMember || isType) {
        std::string repaired = rest;
        if (isMember) repaired = rest.substr(0, rest.size() - 1);
        else repaired = rest + (zh ? " 整数" : " i32");
        parseSrc = buildParseSrc(repaired);
    }

    // --- Parse the current file and the project sources. ---
    std::map<std::string, CmpTypeInfo> types;
    cmpAddManifestTypes(manifest, types);
    std::map<std::string, std::string> fnReturns;
    for (const auto& e : manifest.exports) {
        if (e.kind == "function" && !fnReturns.count(e.name))
            fnReturns[e.name] = cmpReturnOfMethodSignature(e.signature);
    }
    CmpFileData current;
    current.path = fileArg;
    // Phase 3: the only parse in the daemon path — the current file's
    // (possibly unsaved) text. Everything else comes from the resident
    // table when the caller supplied one.
    const auto cmpParseT0 = std::chrono::steady_clock::now();
    if (cmpParseText(parseSrc, fileArg, projConfig, current.prog)) {
        cmpCollectFile(current.prog, "file", current);
    } else if ((isMember || isType) && cmpFileIsEnglish(fileSrc, fileArg, projConfig)) {
        // English repair retry: the plain repair drops the statement's
        // `;` (and any closers after the cursor), so an English member
        // or dangling-type line never parses and completion falls back
        // to the Unknown union (C11 for members) or the 21-row type
        // fallback (isType). Rebuild the cursor line with the terminator
        // and closers restored and parse again. This runs only when the
        // plain repair failed, so every case that parses today is
        // byte-identical (notably a struct field, where no `;` is needed
        // before `}` — appending one blindly would break it).
        const std::string repairedLine =
            isMember ? cmpRepairEnglishMember(rest, lineText, colNo, leadingMasked)
                     : cmpRepairEnglishType(rest, lineText, colNo, leadingMasked);
        parseSrc = buildParseSrc(repairedLine);
        if (cmpParseText(parseSrc, fileArg, projConfig, current.prog))
            cmpCollectFile(current.prog, "file", current);
        else
            current.parsed = false;
    } else {
        current.parsed = false;
    }
    const long long cmpParseUs = usSince(cmpParseT0);
    for (const auto& t : current.types)
        if (!types.count(t.first)) types[t.first] = t.second;
    for (const auto& f : current.fnReturns)
        if (!fnReturns.count(f.first)) fnReturns[f.first] = f.second;
    std::vector<CmpFileData> others;
    std::map<std::string, std::string> imports;  // alias/module name -> package
    if (current.parsed) {
        for (const auto& im : current.prog.imports) {
            if (!im.moduleName.empty())
                imports[im.moduleName] = im.moduleName;
            if (!im.alias.empty()) imports[im.alias] = im.moduleName;
        }
    }
    std::vector<std::string> projectFiles;
    if (!projectPath.empty()) {
        try {
            const ProjectSpec spec = parseProjectFile(projectPath);
            const std::string dir = parentDir(projectPath);
            for (const auto& s : spec.sources) {
                std::string full = s;
                if (full.empty() || full[0] != '/') full = dir + "/" + s;
                projectFiles.push_back(full);
            }
        } catch (...) {
            // A malformed aster.proj must not break completion.
        }
    }
    const std::string currentCanon = cnCanonicalPath(fileArg);
    for (const auto& full : projectFiles) {
        if (cnCanonicalPath(full) == currentCanon) continue;
        if (!fileExists(full)) continue;
        CmpFileData data;
        data.path = full;
        // Phase 3: the daemon's resident parse for this file, when the
        // caller supplied one. The resident Program is only read (its
        // globals reach the scope through globalTypes), never copied:
        // data.prog stays empty on this path, which is fine because
        // nothing below reads an `others` entry's prog anymore.
        // A stale or missing entry falls back to the disk parse below
        // (the cold path), so the daemon can only save time, never lose
        // a candidate.
        const aster_cn::Program* resident = nullptr;
        if (residentProgs) {
            const auto rit = residentProgs->find(cnCanonicalPath(full));
            if (rit != residentProgs->end()) resident = rit->second;
        }
        if (resident) {
            cmpCollectFile(*resident, "project", data);
        } else {
            aster_cn::Program prog;
            if (!cmpParseText(readFile(full), full, projConfig, prog)) continue;
            cmpCollectFile(prog, "project", data);
            data.prog = std::move(prog);
        }
        for (const auto& t : data.types)
            if (!types.count(t.first)) types[t.first] = t.second;
        for (const auto& f : data.fnReturns)
            if (!fnReturns.count(f.first)) fnReturns[f.first] = f.second;
        others.push_back(std::move(data));
    }

    // Alternate spellings of the manifest container structs
    // (kCmpTypeAliases): register each as an additional key in the types
    // map, copying the canonical entry (info.name stays canonical, so the
    // isType enumeration and the Unknown union dedupe the alias away).
    // This runs after the file and project merges, and only where the name
    // is still free, so a file's own declaration of that name (e.g.
    // `类型 向量 = Vec32`) still wins and keeps its isType candidate; the
    // alias is a fallback spelling, never a shadow.
    for (const auto& e : manifest.exports) {
        if (e.kind != "struct") continue;
        for (const auto& a : kCmpTypeAliases) {
            if (e.name == a[0] && !types.count(a[1]))
                types[a[1]] = types[e.name];
        }
    }

    // --- Scope at the cursor (current file only for locals). ---
    std::map<std::string, std::string> scope;
    std::vector<CmpCandidate> scopeCands;
    if (current.parsed) {
        const aster_cn::MethodDeclaration* method = nullptr;
        const aster_cn::ClassDeclaration* klass = nullptr;
        auto contains = [&](long startLine, const std::vector<aster_cn::Statement>& body) {
            if (lineNo < startLine) return false;
            const unsigned end = cmpMaxStmtLine(body);
            return end == 0 ? lineNo == startLine : lineNo <= (long)end;
        };
        for (const auto& m : current.prog.methods) {
            if (contains((long)m.line, m.body)) {
                method = &m;
                break;
            }
        }
        if (!method) {
            for (const auto& c : current.prog.classes) {
                for (const auto& m : c.methods) {
                    if (contains((long)m.line, m.body)) {
                        method = &m;
                        klass = &c;
                        break;
                    }
                }
                if (method) break;
            }
        }
        if (method) {
            for (const auto& p : method->parameters) {
                if (!scope.count(p.name)) {
                    scope[p.name] = p.typeName;
                    scopeCands.push_back(CmpCandidate{
                        p.name, "", "parameter",
                        p.typeName.empty() ? p.name : p.name + ": " + p.typeName, "", "",
                        "", "file"});
                }
            }
            if (klass) {
                for (const auto& f : klass->fields) {
                    if (!scope.count(f.name)) {
                        scope[f.name] = f.typeName;
                        scopeCands.push_back(CmpCandidate{
                            f.name, cmpFieldNameZh(f.name), "field", cmpFieldSignature(f), "", "", "",
                            "file"});
                    }
                }
            }
            if (klass) {
                // `this` / 本对象 name the enclosing class itself: the
                // walker resolves `this.` through the scope map, exactly
                // like a variable of the class type. Scope map only, not
                // the candidate list, so plain completion gains nothing.
                // Free functions have no klass, so `this` there stays
                // unknown (t4).
                if (!scope.count("this")) scope["this"] = klass->name;
                if (!scope.count("本对象")) scope["本对象"] = klass->name;
            }
            cmpWalkScope(method->body, lineNo, colNo, types, fnReturns, scope,
                         scopeCands);
        }
        for (const auto& g : current.prog.globals) {
            if (g.name.empty() || scope.count(g.name)) continue;
            scope[g.name] = g.typeName;
            scopeCands.push_back(CmpCandidate{
                g.name, "", g.kind == "ConstantDeclaration" ? "const" : "global",
                pkgGlobalSignature(g), "", "", "", "file"});
        }
    }
    // Receiver resolution needs the full visible scope: locals and params
    // above, plus every file's globals (a global from another project file
    // can be a member receiver too).
    std::map<std::string, std::string> fullScope = scope;
    for (const auto& o : others) {
        for (const auto& g : o.globalTypes)
            if (!fullScope.count(g.first)) fullScope[g.first] = g.second;
    }
    // Lazily built package index + loader, shared by the chain walker
    // below and the single-package load after it. Only the packages a
    // request actually names are loaded; a daemon cache hit answers
    // without touching the disk. This is the old load block's logic,
    // factored out unchanged: resident lookup by requested name first,
    // then canonical resolution through the index, then resident lookup
    // by canonical name, then a fresh load with cache write-back.
    std::map<std::string, CmpFileData> packages;  // canonical -> public members
    std::shared_ptr<CnPackageIndex> pkgIndex;     // built on first use
    auto loadPackage = [&](const std::string& requested,
                           std::string* canonicalOut) -> const CmpFileData* {
        std::string canonical = requested;
        if (residentPkgs) {
            const auto hit = residentPkgs->data.find(requested);
            if (hit != residentPkgs->data.end()) {
                packages[requested] = hit->second;
                if (canonicalOut) *canonicalOut = canonical;
                return &packages[requested];
            }
        }
        if (!pkgIndex) {
            std::vector<fs::path> roots;
            if (!fileArg.empty())
                roots.push_back(fs::path(parentDir(cnCanonicalPath(fileArg))));
            if (!projectPath.empty())
                roots.push_back(fs::path(parentDir(cnCanonicalPath(projectPath))));
            pkgIndex = std::make_shared<CnPackageIndex>(
                cmpBuildPkgIndex(roots, fileArg, projConfig));
        }
        const auto canonIt = pkgIndex->canonicalByName.find(requested);
        canonical = canonIt == pkgIndex->canonicalByName.end()
                        ? requested
                        : canonIt->second;
        if (canonicalOut) *canonicalOut = canonical;
        const auto cached = packages.find(canonical);
        if (cached != packages.end()) return &cached->second;
        if (residentPkgs) {
            const auto hit = residentPkgs->data.find(canonical);
            if (hit != residentPkgs->data.end()) {
                packages[canonical] = hit->second;
                return &packages[canonical];
            }
        }
        CmpFileData data;
        std::vector<CmpPkgFile> files;
        if (!cmpLoadPackage(canonical, *pkgIndex, projConfig, data, &files))
            return nullptr;
        packages[canonical] = data;
        if (residentPkgs) {
            residentPkgs->data[canonical] = data;
            residentPkgs->files[canonical] = files;
        }
        return &packages[canonical];
    };

    CmpReceiver receiver;
    if (isMember) {
        // Multi-segment chains go through the chain walker — but only
        // when the current file parsed. When it did not (the English
        // repair drops `;`, so the parse fails and imports/scope are
        // empty), nothing is known at all and the old paths keep the
        // Unknown union, exactly like single-segment receivers there.
        // A single segment keeps the old callCallee / cmpResolveChain
        // paths exactly, so single-segment completion is byte-identical —
        // except the two shapes the old paths cannot resolve at all: a
        // pointer-type spelling (`ptr<…>`, g5) or a call on a
        // closure-valued variable (c7). Those enter the walker; anything
        // else single-segment keeps the old paths.
        std::vector<CmpChainSeg> chainSegs;
        bool haveChain = false;
        if (!rest.empty() && rest.back() == '.') {
            haveChain = cmpParseChainSegments(rest.substr(0, rest.size() - 1),
                                              chainSegs, leadingMasked);
        }
        bool chainNeedsWalker = false;
        if (haveChain && current.parsed) {
            if (chainSegs.size() >= 2) {
                chainNeedsWalker = true;
            } else if (chainSegs.size() == 1) {
                const CmpChainSeg& only = chainSegs[0];
                if (!only.isCall && !cmpDerefPtrType(only.name).empty()) {
                    chainNeedsWalker = true;
                } else if (only.isCall && !fnReturns.count(only.name)) {
                    const auto vit = fullScope.find(only.name);
                    if (vit != fullScope.end() &&
                        !cmpClosureReturnType(vit->second).empty())
                        chainNeedsWalker = true;
                }
            }
        }
        if (chainNeedsWalker) {
            receiver = cmpResolveChainWalk(chainSegs, fullScope, types, imports,
                                           fnReturns, manifest, loadPackage);
        } else if (!callCallee.empty()) {
            // The callee's return type resolves like the walker's call
            // head does (fnReturns + cmpResolveTypeName): a qualified
            // (`Math.App`) or pointer (`ptr<Math.App>`) return resolves
            // to its table, while an unknown or builtin return (`i32`,
            // `Nope`) still resolves to nothing and the receiver stays
            // Unknown, so the caller falls back to the union as before.
            const auto it = fnReturns.find(callCallee);
            if (it != fnReturns.end() && !it->second.empty() &&
                cmpResolveTypeName(it->second, types, imports, loadPackage,
                                   nullptr, nullptr).first != nullptr) {
                receiver.kind = CmpReceiver::Kind::Type;
                receiver.value = it->second;
            }
        } else if (!receiverText.empty()) {
            receiver = cmpResolveChain(cmpSplitDots(receiverText), fullScope, types,
                                       imports);
        }
        // (B) Single-segment normalisation: a receiver the old paths
        // resolved to a type may still be spelled as a pointer, an
        // alias, or a qualified package type. Resolve it to the table
        // holding the named type and offer that type's members; when it
        // does not resolve (a builtin, an alias to a builtin) the
        // receiver is left exactly as it was.
        if (receiver.kind == CmpReceiver::Kind::Type) {
            const auto r = cmpResolveTypeName(receiver.value, types, imports,
                                              loadPackage, nullptr, nullptr);
            if (r.first != nullptr) {
                receiver.kind = CmpReceiver::Kind::Chain;
                receiver.value = r.second;
                receiver.members = cmpChainTypeMembers(r.second, r.first);
            }
        }
    }

    // --- Load the referenced package, if any. ---
    // Only the one package this request names is loaded — no other
    // imported package can appear in this request's candidates — and
    // only when the receiver actually is a package, so every other
    // completion pays nothing for the feature. The requested name
    // (alias or canonical) resolves to canonical through the package
    // index; a daemon cache hit on the canonical name skips the index
    // scan entirely, a miss loads fresh and writes the cache back.
    if (isMember && receiver.kind == CmpReceiver::Kind::Package) {
        std::string canonical;
        loadPackage(receiver.value, &canonical);
        // From here on the receiver names the canonical package, so the
        // assembly branch below keys the packages table directly.
        receiver.value = canonical;
    }

    // Pure type positions also offer the imported packages' public
    // types. Without this, `let y:` can never complete to Num/App even
    // when the file parses: the isType branch below only reads the
    // `types` table (current/project/stdlib) and never loads a package.
    // Unparsed files have an empty `imports` table, so the 21-row
    // fallback is untouched.
    if (isType && current.parsed) {
        for (const auto& kv : imports) {
            std::string canonical;
            loadPackage(kv.second, &canonical);
        }
    }

    // --- Assemble candidates by context. ---
    std::vector<CmpCandidate> cands;
    if (isMember) {
        if (receiver.kind == CmpReceiver::Kind::Module) {
            for (const auto& e : manifest.exports) {
                if (e.package != receiver.value) continue;
                cands.push_back(CmpCandidate{e.name, e.nameZh, e.kind, e.signature,
                                             e.package, e.doc, e.docEn, "member"});
            }
        } else if (receiver.kind == CmpReceiver::Kind::Package &&
                   packages.count(receiver.value)) {
            // Known package: only that package's public members, in
            // collection order, filtered by position — types in a type
            // position, values (plus constructible types) in a value
            // position. An empty package yields zero rows, not the
            // Unknown union below.
            const auto& pkg = packages[receiver.value];
            for (auto c : pkg.topLevel) {
                const bool typeKind = c.kind == "struct" || c.kind == "enum" ||
                                      c.kind == "class" || c.kind == "type";
                const bool valueKind = c.kind == "function" || c.kind == "layout" ||
                                       c.kind == "global" || c.kind == "const" ||
                                       c.kind == "class" || c.kind == "struct";
                if (isMemberType ? !typeKind : !valueKind) continue;
                c.package = receiver.value;
                c.source = "package";
                cands.push_back(std::move(c));
            }
        } else if (receiver.kind == CmpReceiver::Kind::Type) {
            const auto it = types.find(receiver.value);
            if (it != types.end()) {
                for (auto m : it->second.members) {
                    m.source = "member";
                    cands.push_back(std::move(m));
                }
            }
        } else if (receiver.kind == CmpReceiver::Kind::Chain) {
            for (auto m : receiver.members) {
                m.source = "member";
                cands.push_back(std::move(m));
            }
        } else if (receiver.kind == CmpReceiver::Kind::ChainFailed) {
            // A multi-segment chain whose middle segment did not
            // resolve: zero rows, never the Unknown union below.
        } else {
            // Unknown receiver: every known member, deduplicated. Noisy
            // but honest — the alternative (nothing) hides real members.
            for (const auto& t : types)
                for (auto m : t.second.members) {
                    m.source = "member";
                    cands.push_back(std::move(m));
                }
        }
    } else if (isImport) {
        cands.push_back(
            CmpCandidate{"standard", "标准库", "module", "standard", "standard", "",
                         "", "package"});
        cands.push_back(
            CmpCandidate{"text", "文本", "module", "standard.text", "standard.text",
                         "", "", "package"});
    } else if (isType) {
        for (const auto& t : types) {
            if (t.second.kind == "struct" || t.second.kind == "enum" ||
                t.second.kind == "class" || t.second.kind == "type")
                cands.push_back(CmpCandidate{t.second.name,
                                             cmpTypeNameZh(t.second.name),
                                             t.second.kind,
                                             t.second.signature, "", "", "", ""});
        }
        for (const auto& e : manifest.exports) {
            if (e.kind != "struct") continue;
            if (types.count(e.name)) continue;
            cands.push_back(CmpCandidate{e.name, e.nameZh, e.kind, e.signature,
                                         e.package, e.doc, e.docEn, "package"});
        }
        // Imported packages' public types (loaded above). A name already
        // in `types` keeps the earlier entry, mirroring the manifest loop.
        for (const auto& pk : packages) {
            for (auto c : pk.second.topLevel) {
                if (c.kind != "struct" && c.kind != "enum" &&
                    c.kind != "class" && c.kind != "type")
                    continue;
                if (types.count(c.name)) continue;
                c.package = pk.first;
                c.source = "package";
                cands.push_back(std::move(c));
            }
        }
        for (auto b : cmpBuiltinTypes(zh)) cands.push_back(std::move(b));
        // The types map lost each type's origin; restore it: current file,
        // then another project file, then a manifest-only struct.
        for (auto& c : cands) {
            if (!c.source.empty()) continue;
            if (current.types.count(c.name)) {
                c.source = "file";
                continue;
            }
            bool inProject = false;
            for (const auto& o : others)
                if (o.types.count(c.name)) inProject = true;
            c.source = inProject ? "project" : "package";
        }
        // The cursor line itself may declare an alias (`type T =` /
        // `类型 点 =`): the repair dummy (`i32` / `整数`) makes that alias
        // parse, so the alias itself lands in `types` and would be offered
        // as its own RHS candidate. Drop it, in both languages, from the
        // same helper — a type cannot be its own right-hand side.
        // A genuine alias of the same name declared elsewhere is filtered
        // too, but only at this cursor position, where the name is being
        // (re)declared; every other position still lists it. The name is
        // read from `rest` (the line up to the cursor), so with two
        // aliases on one line the cursor-line one is dropped, not the
        // first.
        const std::string selfAlias = cmpCursorAliasName(rest);
        if (!selfAlias.empty()) {
            cands.erase(std::remove_if(cands.begin(), cands.end(),
                [&](const CmpCandidate& c) {
                    return c.kind == "type" && c.name == selfAlias &&
                           c.source == "file";
                }), cands.end());
        }
    } else {
        // Expression position: everything except type names.
        for (const auto& c : scopeCands) cands.push_back(c);
        for (const auto& c : current.topLevel) {
            if (c.kind == "struct" || c.kind == "enum" || c.kind == "class" ||
                c.kind == "type")
                continue;
            cands.push_back(c);
        }
        for (const auto& o : others) {
            for (const auto& c : o.topLevel) {
                if (c.kind == "struct" || c.kind == "enum" || c.kind == "class" ||
                    c.kind == "type")
                    continue;
                cands.push_back(c);
            }
        }
        for (const auto& e : manifest.exports) {
            if (e.kind == "struct") continue;
            cands.push_back(CmpCandidate{e.name, e.nameZh, e.kind, e.signature,
                                         e.package, e.doc, e.docEn, "package"});
        }
    }
    cmpDedupeKeepFirst(cands);
    cands = cmpFilterPrefix(std::move(cands), partial, zh);
    // Phase 3: the rendered text is the daemon's result payload when the
    // caller asked for it; the cold CLI prints it, byte-identical.
    std::string rendered;
    if (formatOpt == "json") {
        rendered = "[\n";
        for (size_t i = 0; i < cands.size(); ++i) {
            if (i) rendered += ",\n";
            rendered += "  " + cmpCandidateJson(cands[i]);
        }
        rendered += "\n]\n";
    } else {
        for (const auto& c : cands) {
            std::string flat;
            for (const char ch : cmpDocFor(c, zh)) {
                if (ch == '\n' || ch == '\t') flat += ' ';
                else if (ch != '\r') flat += ch;
            }
            rendered += cmpDisplayName(c, zh) + "\t" + c.kind + "\t" + c.signature +
                        "\t" + flat + "\t" + c.source + "\n";
        }
    }
    if (outText) *outText = rendered;
    else std::cout << rendered;
    if (timingOut) {
        timingOut->parseUs = cmpParseUs;
        timingOut->totalUs = usSince(cmpT0);
        timingOut->lookupUs = timingOut->totalUs - timingOut->parseUs;
    }
    return 0;
}
// ---- Bilingual project build (extracted from main(), Phase 1) ----
// The former inline block of main()'s `build`/`run` branch, moved verbatim:
// the daemon's forked worker runs this same body over the daemon's cached
// parses, while the cold CLI parses fresh and calls it the same way, so the
// two paths cannot drift. main()'s locals arrive as BilingualBuildOpts
// fields, re-aliased to their old names at the top, so the body reads
// exactly as it did inline. The body still returns main()'s exit codes and
// still throws Error for the caller's handler; it never touches the daemon.
struct BilingualBuildReport {
    int compiled=0, reused=0;
    // (source, .o sha256) in aster.proj order — the Phase 0 fingerprint input.
    std::vector<std::pair<std::string, std::string>> objInputs;
    std::vector<long long> tuMs;        // per-TU verbose ms, aster.proj order
    std::vector<std::string> objPaths;  // per-TU .o path ("" when nothing emittable)
    std::string target;                 // output path (APK or exe)
    std::string fingerprint;            // Phase 0 APK fingerprint, "" when unavailable / exe
};
struct BilingualBuildOpts {
    std::string cmd="build";
    std::string out;
    bool dbg=false, bc2=false, noCache=false, verbose=false, noGcSections=false, noStrip=false;
    unsigned jobsCount=0;
    std::vector<std::string> moduleDirs;
    std::vector<std::string> gcKeep;
    std::vector<std::string> runArgs;
    uint64_t pageSize=4096;
    bool cliPageSet=false;
    bool isRun=false;
    long timeoutSec=60;
    uint64_t maxParseDepth=256, maxLoweringDepth=2048;
    BilingualBuildReport* report=nullptr;  // null on the cold CLI path
    // Phase 2: declaration-level invalidation (DESIGN.md §4.2). On by
    // default (user decision 2026-11-27); --no-decl-invalidation opts out.
    // The daemon forwards it through the build request.
    bool declInvalidation=true;
    // Registry-sharing step 3 (full, on by default per Q6, 2026-11-29):
    // share one built declaration registry across the build's TUs
    // instead of rebuilding it per TU. The parent builds the front
    // once before the TU loop and fork workers inherit it (CoW,
    // read-only); --jobs 1 runs inline against the same table and
    // key -- one path for both modes. --no-registry-sharing is the
    // permanent escape hatch (Q7); it is parsed in main() and always
    // wins over --registry-sharing. The daemon forwards the flag
    // per build request (Q5 step 1): the daemon worker is the
    // parent that builds the front once, so the ~17 ms/dirty TU
    // saving lands inside daemon builds too.
    bool registrySharing=true;
    // Phase 3: diagnose-only mode (DESIGN.md §6.3). The TU loop still runs
    // (type errors only surface in lowering), but the function returns
    // right after it — no link, no packaging, no signature — and every
    // early `cerr + return` below throws Error instead, so the caller can
    // turn it into a structured diagnostic. The TU loop is forced serial
    // (jobsCount 1) so the first error is deterministic in source order.
    // Diagnose never writes the decl index.
    bool diagnoseOnly=false;
};

// Registry-sharing step 2 (§3.1): registryKey = sha256(kVersion ‖
// langHash ‖ ownersHash ‖ constructedHash ‖ projHash ‖ full-program
// content hash), where the content hash covers every project source file,
// every loaded package source file, and every other file merged into the
// program (file imports), as (canonical path, content sha256) pairs
// sorted by path and hashed again. Content hashes, never size+mtime.
// Computed here, in the driver, from the merged + preprocessed program --
// never inside cnProgramToAster, which cannot see the driver inputs.
// Fail-closed: any unreadable input returns "" (no sharing this build,
// today's per-TU registration). The "rs1" tag is the key version: bump
// it whenever the registry layout changes, so an old key never matches.
static std::string cnComputeRegistryKey(const ProjectSpec& spec,
                                        const CnPerSourceContext& ctx,
                                        const aster_cn::Program& program,
                                        const std::string& declConfigHash) {
    std::string projHash = declConfigHash;
    if (projHash.empty()) {
        try {
            projHash = sha256Hex(readFile("aster.proj"));
        } catch (const std::exception&) {
            return std::string();
        }
    }
    std::map<std::string, std::string> fileHashes;  // canonical path -> content sha256
    auto addFile = [&](const std::string& path) -> bool {
        if (path.empty()) return true;  // no provenance: nothing to hash
        const std::string canon = cnCanonicalPath(path);
        if (fileHashes.count(canon) != 0) return true;
        std::string content;
        try {
            content = readFile(path);
        } catch (const std::exception&) {
            return false;
        }
        fileHashes.emplace(canon, sha256Hex(content));
        return true;
    };
    for (const auto& source : spec.sources)
        if (!addFile(source)) return std::string();
    if (ctx.packageFiles)
        for (const auto& packageFile : *ctx.packageFiles)
            if (!addFile(packageFile)) return std::string();
    for (const auto& declaration : program.structures)
        if (!addFile(declaration.sourceFile)) return std::string();
    for (const auto& declaration : program.enums)
        if (!addFile(declaration.sourceFile)) return std::string();
    for (const auto& declaration : program.classes)
        if (!addFile(declaration.sourceFile)) return std::string();
    for (const auto& declaration : program.interfaceClasses)
        if (!addFile(declaration.sourceFile)) return std::string();
    for (const auto& declaration : program.globals)
        if (!addFile(declaration.sourceFile)) return std::string();
    for (const auto& declaration : program.methods)
        if (!addFile(declaration.sourceFile)) return std::string();
    for (const auto& declaration : program.aliases)
        if (!addFile(declaration.sourceFile)) return std::string();
    std::string contentText;
    for (const auto& entry : fileHashes) {
        contentText += entry.first;
        contentText += '\n';
        contentText += entry.second;
        contentText += '\n';
    }
    return sha256Hex(std::string(kVersion) + "|rs1|" + ctx.langHash + "|" + ctx.ownersHash + "|" +
                     ctx.constructedHash + "|" + projHash + "|" + sha256Hex(contentText) + "|" +
                     std::to_string(ctx.maxParseDepth) + "|" + std::to_string(ctx.maxLoweringDepth));
}

static int runBilingualProjectBuild(const ProjectSpec& spec,
                                    const aster_cn::ProjectLanguageConfig& bilingualLanguage,
                                    const std::vector<aster_cn::Program>& parsedSources,
                                    const BilingualBuildOpts& opts) {
    // Local aliases: the body below is the former inline block in main().
    const std::string& cmd=opts.cmd;
    const std::string& out=opts.out;
    const bool dbg=opts.dbg;
    const bool bc2=opts.bc2;
    const bool noCache=opts.noCache;
    const bool verbose=opts.verbose;
    const bool noGcSections=opts.noGcSections;
    const bool noStrip=opts.noStrip;
    const unsigned jobsCount=opts.diagnoseOnly?1:opts.jobsCount;
    const std::vector<std::string>& bilingualModuleDirs=opts.moduleDirs;
    const std::vector<std::string>& gcKeep=opts.gcKeep;
    const std::vector<std::string>& runArgs=opts.runArgs;
    const uint64_t ps=opts.pageSize;
    const bool cliPageSet=opts.cliPageSet;
    const bool isRun=opts.isRun;
    const long timeoutSec=opts.timeoutSec;
    const uint64_t maxParseDepthOpt=opts.maxParseDepth;
    const uint64_t maxLoweringDepthOpt=opts.maxLoweringDepth;
    // Sema 报错归属（§3 清单 10，F8）：入口清一次诊断文件 / 行表，防止
    // daemon fork 继承与 `aster test` 同进程第二个程序继承上一个程序的残留。
    // 冷 CLI fresh 进程下这是 no-op。
    g_diagFile.clear();
    cnClearDiagLines();
    // C-1: a bilingual APK project now follows the same flow
    // as the mainline project build below (per-source PIC
    // objects -> one shared object -> buildApk) instead of
    // being refused. The rejection was itself an uncommitted
    // P0-10 addition, so this merges with that change rather
    // than conflicting with it.
    const bool bilingualIsApk = spec.kind=="apk";
    char bilingualCwdBuffer[4096];
    const std::string bilingualCwd=getcwd(bilingualCwdBuffer,sizeof bilingualCwdBuffer)
        ? bilingualCwdBuffer : std::string(".");
    if(bilingualIsApk&&spec.package.empty()){
        if(opts.diagnoseOnly)
            throw Error("an apk project needs `package <android.package>` in aster.proj");
        std::cerr<<"aster "<<cmd<<": an apk project needs `package <android.package>` in aster.proj\n";
        return 2;
    }
    if(isRun&&bilingualIsApk){
        std::cerr<<"aster run: this is an apk project — `aster build` writes build/"
                 <<(spec.name.empty()?baseNameOf(bilingualCwd):spec.name)
                 <<".apk; `aster run` runs an executable project\n";
        return 2;
    }
    const uint64_t bilingualPage = cliPageSet ? ps : (spec.pageSize ? spec.pageSize : ps);
    std::vector<std::string> packageRoots{bilingualCwd};
    packageRoots.insert(packageRoots.end(),bilingualModuleDirs.begin(),bilingualModuleDirs.end());
    aster_cn::Program roots;
    roots.language=parsedSources.front().language;
    roots.sourceFile=parsedSources.front().sourceFile;
    for(const auto& parsed:parsedSources) {
        roots.structures.insert(roots.structures.end(),parsed.structures.begin(),parsed.structures.end());
        roots.enums.insert(roots.enums.end(),parsed.enums.begin(),parsed.enums.end());
        roots.classes.insert(roots.classes.end(),parsed.classes.begin(),parsed.classes.end());
        roots.interfaceClasses.insert(roots.interfaceClasses.end(),parsed.interfaceClasses.begin(),parsed.interfaceClasses.end());
        roots.globals.insert(roots.globals.end(),parsed.globals.begin(),parsed.globals.end());
        roots.methods.insert(roots.methods.end(),parsed.methods.begin(),parsed.methods.end());
        roots.imports.insert(roots.imports.end(),parsed.imports.begin(),parsed.imports.end());
        roots.aliases.insert(roots.aliases.end(),parsed.aliases.begin(),parsed.aliases.end());
        roots.fileImports.insert(roots.fileImports.end(),parsed.fileImports.begin(),parsed.fileImports.end());
    }
    // P1-3: listed sources are known sources for file imports:
    // an imported file that is itself listed is supplied by its
    // own TU instead of being merged again.
    std::set<std::string> bilingualKnownSources;
    for(const auto& sourcePath:spec.sources)
        bilingualKnownSources.insert(cnCanonicalPath(sourcePath));
    // B-P1: each listed source's resolved language, so its file
    // imports inherit it (not the merged root's, which only
    // carries the first TU's language).
    std::map<std::string, aster_cn::Language> bilingualSourceLanguages;
    for(size_t i=0;i<spec.sources.size();++i)
        bilingualSourceLanguages[cnCanonicalPath(spec.sources[i])] = parsedSources[i].language;
    // Package format (§11.3): a project that declares a package
    // version must find that exact version before any import is
    // resolved, so a missing or mismatched package reports
    // itself instead of surfacing as a missing package source.
    if(const std::string pkgErr=pkgValidateProjectPackages(spec,packageRoots);!pkgErr.empty()){
        if(opts.diagnoseOnly) throw Error(pkgErr);
        std::cerr<<"aster "<<cmd<<": "<<pkgErr<<"\n";return 1;
    }
    aster_cn::Program program=cnResolvePackageImports(
        roots,bilingualLanguage,packageRoots,bilingualKnownSources,bilingualSourceLanguages,
        &bilingualSourceLanguages);
    std::string bilingualProjectName=spec.name.empty()?baseNameOf(bilingualCwd):spec.name;
    if(bilingualProjectName.empty()||bilingualProjectName=="."||bilingualProjectName=="..")
        bilingualProjectName="app";
    // C-1: an APK project's default output is build/<name>.apk,
    // like the mainline project build; the .so name below is
    // derived from the same name, so sanitise it the way the
    // mainline build does (a cwd fallback may contain spaces).
    if(bilingualIsApk){
        bilingualProjectName=sanitizeFileName(bilingualProjectName);
        if(bilingualProjectName.find_first_not_of('_')==std::string::npos)
            bilingualProjectName="app";
    }
    const std::string target=out.empty()
        ? "build/"+bilingualProjectName+(bilingualIsApk?".apk":"")
        : out;
    const std::string targetDir=dirNameOf(target);
    if(!targetDir.empty()&&!makeDirs(targetDir)){
        if(opts.diagnoseOnly) throw Error("cannot create "+targetDir);
        std::cerr<<"aster build: cannot create "<<targetDir<<"\n";return 1;
    }
    const std::string cacheDir="build/.cache";
    if(!makeDirs(cacheDir)){
        if(opts.diagnoseOnly) throw Error("cannot create "+cacheDir);
        std::cerr<<"aster "<<cmd<<": cannot create "<<cacheDir<<"\n";return 1;
    }
    // Per-source build: one cached object per deduplicated
    // source, linked in aster.proj order. The whole-project
    // fingerprint and its fileExists-only reuse are gone: each
    // TU's validity comes from its own meta (src + obj hashes
    // + foreign-source dep hashes). The exactly-one-main check
    // stays at merged level, as before — for exe projects only:
    // an APK project has no main (its entry is
    // ANativeActivity_onCreate in the sources — the symbol
    // android.app.NativeActivity looks up at launch; a bare
    // aster_main is never called).
    bool bilingualHasMain=bilingualIsApk;
    for(const auto& method:program.methods) if(method.name=="main") bilingualHasMain=true;
    if(!bilingualHasMain)
        throw Error(program.language==aster_cn::Language::Zh
            ? "程序必须定义 启动方法" : "program must define main");
    std::map<std::string, std::string> bilingualTypeToSource;
    for(const auto& parsed:parsedSources) {
        for(const auto& s:parsed.structures) bilingualTypeToSource[s.name]=parsed.sourceFile;
        for(const auto& e:parsed.enums) {
            bilingualTypeToSource[e.name]=parsed.sourceFile;
            for(const auto& m:e.members) bilingualTypeToSource[m.name]=parsed.sourceFile;
        }
        for(const auto& c:parsed.classes) bilingualTypeToSource[c.name]=parsed.sourceFile;
        for(const auto& i:parsed.interfaceClasses) bilingualTypeToSource[i.name]=parsed.sourceFile;
        // P1-3: aliases are type names too (see testAddTypes).
        for(const auto& a:parsed.aliases) bilingualTypeToSource[a.name]=parsed.sourceFile;
    }
    std::string bilingualLangText=std::string("default=")+
        (bilingualLanguage.hasDefault
            ? (bilingualLanguage.defaultLanguage==aster_cn::Language::Zh?"zh":"en") : "-")+
        ";zhAllowed="+(bilingualLanguage.zhAllowed?"1":"0")+
        ";enAllowed="+(bilingualLanguage.enAllowed?"1":"0");
    // B-P1: per-file entries change how sources parse, so they
    // are part of the cache key.
    bilingualLangText+=aster_cn::projectLanguageFileEntries(bilingualLanguage);
    for(const auto& moduleDir:bilingualModuleDirs)
        bilingualLangText+=";module-dir="+moduleDir;
    const std::set<std::string> bilingualPackageFiles=g_cnPackageFilesLoaded;
    CnPerSourceContext bilingualCtx;
    bilingualCtx.program=&program;
    bilingualCtx.sourceLanguages=&bilingualSourceLanguages;
    {
        // Package declarations are emitted by the first
        // source importing each file's module, so a source
        // that neither imports nor references a package
        // records no package dep.
        std::vector<std::pair<std::string, const aster_cn::Program*>> bilingualLinkSet;
        for (size_t i = 0; i < spec.sources.size(); ++i)
            bilingualLinkSet.emplace_back(spec.sources[i], &parsedSources[i]);
        bilingualCtx.packageFileOwners = cnPackageFileOwners(bilingualLinkSet);
        bilingualCtx.fileImportOwners = cnFileImportOwners(bilingualLinkSet);
        bilingualCtx.ownersHash = cnCombinedOwnersHash(bilingualCtx.packageFileOwners,
                                                       bilingualCtx.fileImportOwners);
    }
    bilingualCtx.packageFiles=&bilingualPackageFiles;
    bilingualCtx.forceConstructedClasses=cnFindConstructedClasses(program);
    {
        std::string constructedText;
        for(const auto& name:bilingualCtx.forceConstructedClasses){constructedText+=name;constructedText+='\n';}
        bilingualCtx.constructedHash=sha256Hex(constructedText);
    }
    bilingualCtx.typeNameToSource=bilingualTypeToSource;
    bilingualCtx.langHash=sha256Hex(bilingualLangText);
    bilingualCtx.keySalt="";
    bilingualCtx.cacheDir=cacheDir;
    bilingualCtx.dbg=dbg;
    bilingualCtx.bc=bc2;
    bilingualCtx.page=bilingualPage;
    bilingualCtx.maxParseDepth=(unsigned)maxParseDepthOpt;
    bilingualCtx.maxLoweringDepth=(unsigned)std::max(maxLoweringDepthOpt,maxParseDepthOpt);
    bilingualCtx.sharedObject=bilingualIsApk;
    // Phase 2: declaration-level invalidation. The table is built from the
    // raw merged program (before D2a synthesis below, which is not
    // idempotent); the previous index is loaded from
    // build/.cache/decl-index.json. When the flag is off, or the index is
    // absent/corrupt, every TU takes the file-hash path exactly as before.
    // declTable/declConfigHash/declNewRefs live at this scope so the index
    // write after the TU loop can use them.
    DeclTable declTable;
    DeclDirty declDirty;
    std::string declConfigHash;
    std::map<std::string, DeclTuRefs> declNewRefs;
    std::set<std::string> declSkipDepFiles;
    const std::string declIndexPath = cacheDir + "/decl-index.json";
    if (opts.declInvalidation) {
        std::map<std::string, std::string> declFileImports;
        for (size_t i = 0; i < spec.sources.size() && i < parsedSources.size(); ++i)
            declFileImports[parsedSources[i].sourceFile] = declFileImportsHash(parsedSources[i]);
        declTable = declBuildTable(program, declFileImports);
        try {
            declConfigHash = sha256Hex(readFile("aster.proj"));
        } catch (const std::exception&) {
            declConfigHash.clear();  // unreadable config: every TU dirty (fail-closed)
        }
        DeclIndex declPrev;
        const bool havePrev = declIndexLoad(declIndexPath, declPrev);
        declDirty = declComputeDirty(
            declTable, declPrev, spec.sources,
            bilingualCtx.packageFileOwners, bilingualCtx.fileImportOwners, declConfigHash);
        for (const auto& tu : spec.sources) {
            declSkipDepFiles.insert(tu);
            declSkipDepFiles.insert(cnCanonicalPath(tu));
        }
        bilingualCtx.declEnabled = true;
        bilingualCtx.declDirtyTus = &declDirty.dirtyTus;
        bilingualCtx.declSkipDepFiles = &declSkipDepFiles;
        // Reused TUs keep their previous refs; compiled TUs replace them
        // below as the loops report fresh refs.
        for (const auto& kv : declPrev.tus) declNewRefs[kv.first] = kv.second;
        if (verbose)
            std::cout << "aster: verbose: decl-invalidation: " << declDirty.reason
                      << (havePrev ? "" : " (no previous index)") << "\n" << std::flush;
    }
    // Step 1: D2a + string-literal validation once for the merged
    // program (after cnFindConstructedClasses above, which must
    // see the raw program — see cnPreprocessMergedProgram).
    // Runs even when every TU is cached: one pass (~80 ms) is
    // the price of not re-doing it 21 times on a clean build.
    cnPreprocessMergedProgram(program);
    bilingualCtx.programPreprocessed=true;
    // Registry-sharing step 3: the key is computed here, in the driver,
    // from the merged + preprocessed program, for any jobs count -- the
    // parent builds the front once below, before the TU loop, so fork
    // workers inherit it (CoW, read-only) and --jobs 1 runs inline
    // against the same table and key: one path, no serial/parallel
    // fork. The gate is the driver-computed decl dirty set: with decl
    // invalidation on, an empty dirty set means no TU will lower, so
    // neither the key nor the front is built and a no-change rebuild
    // pays nothing for sharing (the APK fast path reuses the APK after
    // the loop, and the TU loop's reuse check is what gates lowering).
    // --no-cache forces every TU to compile, and with decl
    // invalidation off there is no precomputed dirty set, so both cases
    // build -- fail-closed toward correctness (a no-change build with
    // decl off pays one ~28 ms front build; the default decl-on path
    // never does). The lazy build inside cnProgramToAster stays as the
    // fallback for any caller that sets a key without a parent
    // pre-build; the R6 fallback below clears the key, so a failed
    // parent build can never leave a half-built front behind.
    const bool registryHasDirtyTu =
        noCache || !opts.declInvalidation || !declDirty.dirtyTus.empty();
    if (opts.registrySharing && registryHasDirtyTu)
        bilingualCtx.registryKey = cnComputeRegistryKey(spec, bilingualCtx, program, declConfigHash);
    if (opts.registrySharing && !bilingualCtx.registryKey.empty()) {
        // Q5 (b): the daemon parent may already hold this program's
        // front (restored from the previous worker's blob and inherited
        // via fork). On a key hit there is nothing to build: skip the
        // clear + front build and only re-derive the parent-constructor
        // arguments the blob cannot carry. Any inconsistency falls back
        // to a full rebuild, exactly like the R6 path below.
        const bool registryRestoredHit = g_cnSharedRegistry.built &&
            g_cnSharedRegistry.key == bilingualCtx.registryKey;
        if (registryRestoredHit) {
            try {
                cnRegistryRederiveParentCtorArgs(program);
            } catch (...) {
                g_cnSharedRegistry = CnSharedRegistry{};
                cnClearRegistryEntryTables();
                bilingualCtx.registryKey.clear();
            }
        } else {
            try {
                cnClearRegistryEntryTables();
                std::map<std::string, Ty> parentMethodReturns;
                cnBuildRegistryFront(program, parentMethodReturns);
                g_cnSharedRegistry.built = true;
                g_cnSharedRegistry.key = bilingualCtx.registryKey;
                cnRegistryCapture();
            } catch (...) {
                // R6 (parallel): discard the half-built front and fall back
                // to today's per-TU rebuild. Nothing is printed here: the
                // first dirty TU's worker re-reports the error with today's
                // timing and attribution (runTuJobs reports the first error
                // in source order), and the error is never cached.
                g_cnSharedRegistry = CnSharedRegistry{};
                cnClearRegistryEntryTables();
                bilingualCtx.registryKey.clear();
            }
        }
    }
    std::vector<std::string> bilingualObjs;
    // Phase 1: per-TU timings and .o paths, in aster.proj order, for
    // the daemon's fast-path replay and .o/.meta stat checks. Filled
    // by both TU loops below; reported through opts.report.
    std::vector<long long> bilingualTuMs(spec.sources.size(),0);
    std::vector<std::string> bilingualObjPaths(spec.sources.size());
    int bilingualCompiled=0, bilingualReused=0;
    // Phase 0: (source, .o sha256) in aster.proj order, for the
    // no-change APK fingerprint. The hashes are the ones the
    // per-TU reuse check / fresh compile already computed.
    std::vector<std::pair<std::string, std::string>> bilingualObjInputs;
    if(jobsCount>1){
        // v0.23.85-dev: parallel per-TU build (fork workers).
        // One job per source; the parent collects in source
        // order, so link order and counts match the serial loop
        // below, and the first failure in source order is the
        // one reported (see runTuJobs).
        std::vector<std::function<TuWorkResult()>> tuJobs;
        tuJobs.reserve(spec.sources.size());
        for(size_t i=0;i<spec.sources.size();++i){
            tuJobs.push_back([&,i]{
                const auto t0=std::chrono::steady_clock::now();
                int c=0,r=0;
                std::string objHash;
                DeclTuRefs freshRefs;
                std::string obj=cachedCnProjectObject(
                    bilingualCtx,parsedSources[i],spec.sources[i],
                    (i+1)*1000000,c,r,noCache,&objHash,&freshRefs);
                TuWorkResult res;
                res.objPath=std::move(obj);
                res.compiled=c>0;
                res.ms=msSince(t0);
                res.objHash=std::move(objHash);
                // Phase 2: only a compiled TU has fresh refs to report.
                if (c>0) res.declRefs=declSerializeRefs(freshRefs);
                return res;
            });
        }
        std::string firstError;
        const bool tuOk=runTuJobs(tuJobs,jobsCount,
            [&](size_t idx,const TuWorkResult& res){
                if(res.compiled)++bilingualCompiled; else ++bilingualReused;
                if(verbose)
                    std::cout<<"aster: verbose: "<<(res.compiled?"compiled ":"reused ")
                             <<spec.sources[idx]<<" in "<<res.ms<<" ms\n"<<std::flush;
                bilingualObjInputs.emplace_back(spec.sources[idx], res.objHash);
                if(!res.objPath.empty()) bilingualObjs.push_back(res.objPath);
                bilingualTuMs[idx]=res.ms; bilingualObjPaths[idx]=res.objPath;
                // Phase 2: a compiled TU replaces its refs entry with the
                // fresh set; a refs payload that fails to parse drops the
                // entry instead (the next build then treats the TU as dirty
                // rather than trusting stale references).
                if (opts.declInvalidation && res.compiled) {
                    DeclTuRefs parsed;
                    if (declParseRefs(res.declRefs, parsed)) declNewRefs[spec.sources[idx]] = parsed;
                    else declNewRefs.erase(spec.sources[idx]);
                }
            },firstError,spec.sources);
        if(!tuOk){std::cerr<<firstError;return 1;}
    } else
    for(size_t i=0;i<spec.sources.size();++i) {
        const auto fileT0=std::chrono::steady_clock::now();
        const int c0=bilingualCompiled;
        std::string objHash;
        DeclTuRefs freshRefs;
        const std::string obj=cachedCnProjectObject(
            bilingualCtx,parsedSources[i],spec.sources[i],
            (i+1)*1000000,bilingualCompiled,bilingualReused,noCache,&objHash,&freshRefs);
        // Phase 2: same replacement as the parallel path, in-process.
        if (opts.declInvalidation && bilingualCompiled>c0)
            declNewRefs[spec.sources[i]] = freshRefs;
        // v0.23.82-dev: flush every verbose line. stdout is
        // block-buffered through a pipe, so without this all
        // 21 lines arrive in one burst at process exit and a
        // live log reader (e.g. the Tiecode plugin) sees
        // nothing while the build runs.
        if(verbose)
            std::cout<<"aster: verbose: "<<(bilingualCompiled>c0?"compiled ":"reused ")
                     <<spec.sources[i]<<" in "<<msSince(fileT0)<<" ms\n"<<std::flush;
        bilingualObjInputs.emplace_back(spec.sources[i], objHash);
        if(!obj.empty()) bilingualObjs.push_back(obj);
        bilingualTuMs[i]=msSince(fileT0); bilingualObjPaths[i]=obj;
    }
    // Phase 2: persist the declaration index for the next build. Only once
    // the TU loop succeeded: a failed build keeps the previous index, and
    // the next build simply recompiles more. A failed write is a warning,
    // not an error — the index is never a correctness input.
    // Phase 3: diagnose never writes the index (it must not mutate build
    // state beyond the .o cache the TU loop itself already maintains).
    if (opts.declInvalidation && !opts.diagnoseOnly) {
        if (!declIndexSave(declIndexPath, declConfigHash, declTable, declNewRefs) && verbose)
            std::cerr << "aster: warning: could not write " << declIndexPath << "\n";
    }
    // Phase 3: diagnose stops here — after the TU loop, before any link,
    // packaging or signing. An empty object list is the only non-throwing
    // failure left, and it becomes a structured diagnostic too.
    if (opts.diagnoseOnly) {
        if (bilingualObjs.empty()) throw Error("no objects to link");
        return 0;
    }
    if(bilingualObjs.empty()){std::cerr<<"aster "<<cmd<<": no objects to link\n";return 1;}
    if(bilingualIsApk){
        // C-1: the same packaging as the mainline project build
        // below — one shared object, then buildApk (v1 + v2 + v3
        // triple-signed, self-verified). The per-source objects
        // are PIC (ctx.sharedObject), so linkSharedObjects
        // accepts them (it refuses a _start definition); the
        // __aster_init chain is rooted by the shared-object
        // linker, as in the mainline path.
        // v0.23.82-dev: an APK project links with gc-sections and
        // --strip on by default (the .so is an app, not a library:
        // only ANativeActivity_onCreate is looked up by name, and
        // the packaged .so needs no source-level .symtab).
        // --no-gc-sections / --no-strip keep the whole-object
        // shape for debugging.
        const std::string bilingualSoPath=cacheDir+"/"+bilingualProjectName+".so";
        std::string bilingualApkErr;
        if(!validateApkInputs(spec.package,spec.abi,bilingualProjectName,bilingualApkErr)){
            std::cerr<<"aster build: "<<bilingualApkErr<<"\n";return 2;
        }
        // Phase 0: no-change APK fast path. The fingerprint
        // covers every input of the link+package+sign steps
        // (see apkFastPathCanonicalText); the .o hashes are
        // the ones the TU loop already computed. The icon is
        // loaded here, once, and reused for buildApk below.
        // The certificate hash comes from the cert file, not
        // from loading the key (that parse costs ~150 ms).
        const std::string bilingualLabel=spec.label.empty()?bilingualProjectName:spec.label;
        const std::vector<uint8_t> bilingualIconBytes=spec.icon.empty()?std::vector<uint8_t>{}:loadIconBytes(spec.icon,"aster build: icon");
        const std::string bilingualSidecarPath=cacheDir+"/last-apk.json";
        auto computeBilingualFingerprint=[&]() -> std::string {
            ApkFastPathInputs fp;
            fp.objects=bilingualObjInputs;
            fp.gcSections=!noGcSections;
            fp.stripSymtab=!noStrip;
            fp.pageSize=bilingualPage;
            fp.gcKeep=gcKeep;
            fp.signMode=spec.signMode;
            std::string certSha;
            const std::string certPath=spec.signMode=="release"
                ? spec.cert : debugCertPath(projectKeyDir(""));
            if(apkFastPathCertSha256(certPath,certSha)) fp.certSha256=certSha;
            fp.packageName=spec.package;
            fp.libname=bilingualProjectName;
            fp.abi=spec.abi;
            fp.label=bilingualLabel;
            fp.versionCode=spec.versionCode;
            fp.versionName=spec.versionName;
            fp.minSdk=spec.minSdk;
            fp.targetSdk=spec.targetSdk;
            ManifestCaps::resolve(spec.capabilities, fp.manifestPermissions, fp.manifestQueryIntents);
            fp.hasIcon=!spec.icon.empty();
            if(fp.hasIcon) fp.iconSha256=sha256Hex(bilingualIconBytes);
            if(!apkFastPathInputsReady(fp)) return std::string();
            return apkFastPathFingerprint(fp);
        };
        std::string bilingualFingerprint=computeBilingualFingerprint();
        // Phase 1: report the build's identity to the caller (the daemon
        // records it for its no-change fast path); a null report is the cold CLI.
        auto fillBilingualReport=[&](){
            if(!opts.report)return;
            opts.report->compiled=bilingualCompiled;
            opts.report->reused=bilingualReused;
            opts.report->objInputs=bilingualObjInputs;
            opts.report->tuMs=bilingualTuMs;
            opts.report->objPaths=bilingualObjPaths;
            opts.report->target=target;
            opts.report->fingerprint=bilingualFingerprint;
        };
        if(!bilingualFingerprint.empty()){
            const auto fpT0=std::chrono::steady_clock::now();
            if(apkFastPathHit(bilingualSidecarPath,target,bilingualFingerprint)){
                if(verbose)
                    std::cout<<"aster: verbose: fast-path: reused "<<target
                             <<" (fingerprint match) in "<<msSince(fpT0)<<" ms\n"<<std::flush;
                std::cout<<"Aster v"<<kVersion<<": built bilingual project "<<target
                         <<" ("<<bilingualCompiled<<" compiled, "<<bilingualReused<<" reused)\n"<<std::flush;
                fillBilingualReport();
                return 0;
            }
        }
        const auto linkT0=std::chrono::steady_clock::now();
        linkSharedObjects(bilingualObjs,bilingualSoPath,"lib"+bilingualProjectName+".so",{},bilingualPage,!noGcSections,!noStrip,verbose,gcKeep);
        if(verbose)
            std::cout<<"aster: verbose: linked "<<bilingualObjs.size()<<" objects into "<<bilingualSoPath
                     <<" in "<<msSince(linkT0)<<" ms\n"<<std::flush;
        const std::string bilingualKeyPath=debugKeyPath(projectKeyDir(""));
        const bool bilingualKeyExisted=fileExists(bilingualKeyPath);
        const auto keyT0=std::chrono::steady_clock::now();
        SigningKey bilingualKey;
        if(spec.signMode=="release"){
            if(spec.keystore.empty()||spec.cert.empty()){
                std::cerr<<"aster build: sign-mode release needs `keystore <path>` and `cert <path>` in aster.proj\n";
                return 2;
            }
            bilingualKey=releaseKey(spec.keystore,spec.cert);
        } else {
            if(!spec.keystore.empty()||!spec.cert.empty()){
                std::cerr<<"aster build: keystore/cert are release settings — add `sign-mode release` or remove them\n";
                return 2;
            }
            bilingualKey=debugKeyFor(projectKeyDir(""), spec.keyBits);
        }
        if(verbose)
            std::cout<<"aster: verbose: signing key "
                     <<(spec.signMode=="release"?"loaded":(bilingualKeyExisted?"reused":"generated"))
                     <<" in "<<msSince(keyT0)<<" ms\n"<<std::flush;
        const std::string bilingualSoText=readFile(bilingualSoPath);
        std::vector<uint8_t> bilingualSo(bilingualSoText.begin(),bilingualSoText.end());
        int bilingualApkResult=buildApk(target,spec.package,bilingualProjectName,spec.abi,bilingualSo,
            spec.minSdk,spec.targetSdk,bilingualLabel,
            spec.versionCode,spec.versionName,{},bilingualKey,true,false,false,bilingualPage,bilingualIconBytes,!noStrip,verbose,spec.capabilities);
        if(bilingualApkResult!=0)return bilingualApkResult;
        // Phase 0: record the fresh APK. The fingerprint may
        // have been unavailable before the link (e.g. the debug
        // key did not exist yet and this build generated it),
        // so recompute it now that the key is on disk.
        if(bilingualFingerprint.empty()) bilingualFingerprint=computeBilingualFingerprint();
        if(!bilingualFingerprint.empty())
            apkFastPathRecord(bilingualSidecarPath,target,bilingualFingerprint);
        if(verbose){
            std::error_code ec;
            const uint64_t apkBytes=std::filesystem::file_size(target,ec);
            std::cout<<"aster: verbose: size: "<<target<<" "<<(ec?0:apkBytes)<<" bytes; .so "
                     <<bilingualSo.size()<<" bytes (.text "<<elfSectionSize(bilingualSo,".text")<<" bytes); "
                     <<bilingualCompiled<<" compiled, "<<bilingualReused<<" reused\n"<<std::flush;
        }
        std::cout<<"Aster v"<<kVersion<<": built bilingual project "<<target
                 <<" ("<<bilingualCompiled<<" compiled, "<<bilingualReused<<" reused)\n"<<std::flush;
        fillBilingualReport();
        return 0;
    }
    // No GC here, like the mainline project build: GC prunes
    // from _start, and a foreign TU's __aster_init is unreachable
    // from main (only the entry TU's own init is called from its
    // prologue), so GC drops it before the linker can synthesize
    // the entry stub that walks the chain — every foreign
    // runtime-initialized global would silently stay zero.
    // Without GC the chain survives and the A-21 order check
    // still runs.
    const auto exeLinkT0=std::chrono::steady_clock::now();
    linkObjects(bilingualObjs,target,0x400000,2,bilingualPage,false);
    if(verbose)
        std::cout<<"aster: verbose: linked "<<bilingualObjs.size()<<" objects into "<<target
                 <<" in "<<msSince(exeLinkT0)<<" ms\n"<<std::flush;
    std::cout<<"Aster v"<<kVersion<<": built bilingual project "<<target
             <<" ("<<bilingualCompiled<<" compiled, "<<bilingualReused<<" reused)\n"<<std::flush;
    // Phase 1: report (no fingerprint: the exe path has no fast path).
    if(opts.report){opts.report->compiled=bilingualCompiled; opts.report->reused=bilingualReused; opts.report->objInputs=bilingualObjInputs; opts.report->tuMs=bilingualTuMs; opts.report->objPaths=bilingualObjPaths; opts.report->target=target;}
    if(isRun){
        pid_t pid=::fork();
        if(pid==0){execAarch64Image(target,runArgs);std::perror("aster run");::_exit(127);}
        int st=0;
        if(pid<0){std::cerr<<"aster run: cannot fork\n";return 1;}
        // v0.23.82-dev (bilingual): the same bounded wait as the
        // original-parser run path below; a hanging program is
        // killed and reported instead of hanging aster.
        const int wr=waitChildWithTimeout(pid,st,timeoutSec,"aster run");
        if(wr<0)return 1;
        if(wr==1)return 124;
        if(WIFEXITED(st))return WEXITSTATUS(st);
        if(WIFSIGNALED(st))return 128+WTERMSIG(st);
        return 1;
    }
    return 0;
}

// ---- Phase 3: structured-diagnostic rendering (needs pkgJsonQuote) ----
static std::string diagEntryJson(const DiagEntry& d) {
    std::ostringstream o;
    o << "{\"file\": " << pkgJsonQuote(d.file)
      << ", \"line\": " << d.line
      << ", \"column\": " << d.col
      << ", \"message\": " << pkgJsonQuote(d.message)
      << ", \"level\": " << pkgJsonQuote(d.level) << "}";
    return o.str();
}
static std::string diagListJson(const std::vector<DiagEntry>& diags) {
    std::string out = "{\"diagnostics\": [";
    for (size_t i = 0; i < diags.size(); ++i) {
        if (i) out += ", ";
        out += diagEntryJson(diags[i]);
    }
    out += "]}\n";
    return out;
}
// Text form mirrors build's first diagnostic line, without the source echo.
static std::string diagListText(const std::vector<DiagEntry>& diags) {
    std::string out;
    for (const auto& d : diags) {
        if (!d.file.empty() && d.line > 0)
            out += d.file + ":" + std::to_string(d.line) + ":" + std::to_string(d.col) +
                   ": " + d.level + ": " + d.message + "\n";
        else
            out += d.level + ": " + d.message + "\n";
    }
    return out;
}

// ---- Phase 1 daemon: `aster serve` + Unix socket + NDJSON (DESIGN.md §2, §7.2) ----
// The daemon is an accelerator, never a correctness dependency (DESIGN.md §0):
// it holds per-file parses in memory and forks one worker per build request;
// the worker runs runBilingualProjectBuild(), the same body the cold CLI
// runs. Any doubt fails closed: the client cold-runs, the worker's .o/.meta
// cache is the authority on disk, and the daemon never invents output.
//
// Protocol (DESIGN.md §2.3): Unix domain socket, one request per connection.
// First line: {"method":"hello","params":{"protocol":1,"bin":"<exe stat identity>",
// "project":"<dir>"}} — a mismatch closes the connection and the client
// cold-runs. Second line: one method call: ping | stats | shutdown | build
// | complete | diagnose.
// The identity is the exe's stat identity (dev:ino:size:mtime), not the full
// sha256: hashing the 3 MB binary costs ~50 ms per side on this VM (measured
// 2026-11-27), which alone would blow the 10-50 ms no-change budget. The full
// sha256 is still recorded in the lock file at daemon startup, and any normal
// rebuild/reinstall changes the inode or mtime.
// The build's stdout/stderr stream back as progress notifications
// ({"method":"progress","params":{"stream":"stdout"|"stderr","line":"...",
// "nl":true}}), then a final {"result":{"exitCode":N,...}}.
//
// Honest scope note: the daemon's no-change fast path replays the last
// build's per-TU `--verbose` timings from memory (no TU ran, so there are no
// fresh timings); the summary line, the counts and the APK are exact. Any
// output comparison must normalise timings, exactly as cold-vs-cold does.
// Two clients are served sequentially: one build at a time, the next
// connection waits in the listen backlog (Phase 1 keeps the parent
// single-threaded so its cached state is never raced).
//
// Lifecycle (DESIGN.md §2.2): one service per project, socket + lock in
// <project>/build/.cache (or --socket-dir: the plugin's private dir, where
// the project dir cannot hold a socket). The lock holds pid + binary sha256
// + start time. A changed binary kills the old service; a dead parent
// (getppid()==1, non-detached only) or 10 idle minutes exits the daemon.
static volatile std::sig_atomic_t g_daemonStopFlag=0;
static void daemonOnSignal(int){ g_daemonStopFlag=1; }
static void daemonLog(const std::string& msg){
    const std::time_t t=std::time(nullptr);
    char buf[32];
    std::strftime(buf,sizeof buf,"%Y-%m-%d %H:%M:%S",std::localtime(&t));
    std::cerr<<"["<<buf<<"] asterd: "<<msg<<"\n"<<std::flush;
}

// ---- Minimal JSON (our own protocol; both sides are this file) ----
static std::string daemonJsonEscape(const std::string& s){
    std::string out;
    out.reserve(s.size()+2);
    for(unsigned char ch : s){
        switch(ch){
            case '"': out+="\\\""; break;
            case '\\': out+="\\\\"; break;
            case '\n': out+="\\n"; break;
            case '\r': out+="\\r"; break;
            case '\t': out+="\\t"; break;
            case '\b': out+="\\b"; break;
            case '\f': out+="\\f"; break;
            default:
                if(ch<0x20){ char buf[8]; std::snprintf(buf,sizeof buf,"\\u%04x",ch); out+=buf; }
                else out.push_back((char)ch);
        }
    }
    return out;
}
static std::string daemonJsonString(const std::string& s){ return "\""+daemonJsonEscape(s)+"\""; }
// Locate `"key": <value>` (keys are unique in our messages) and return the
// value's start offset. False when absent or malformed.
static bool daemonJsonFindValue(const std::string& json, const std::string& key, size_t& valuePos){
    const std::string pat="\""+key+"\"";
    size_t at=json.find(pat);
    if(at==std::string::npos) return false;
    at=json.find(':',at+pat.size());
    if(at==std::string::npos) return false;
    ++at;
    while(at<json.size()&&(json[at]==' '||json[at]=='\t')) ++at;
    if(at>=json.size()) return false;
    valuePos=at;
    return true;
}
static bool daemonJsonReadStringAt(const std::string& json, size_t& at, std::string& out){
    if(at>=json.size()||json[at]!='"') return false;
    ++at;
    out.clear();
    for(;at<json.size();++at){
        const char ch=json[at];
        if(ch=='"'){ ++at; return true; }
        if(ch=='\\'&&at+1<json.size()){
            const char e=json[++at];
            switch(e){
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case '/': out.push_back('/'); break;
                case '\\': out.push_back('\\'); break;
                case '"': out.push_back('"'); break;
                case 'u': {
                    if(at+4>=json.size()) return false;
                    unsigned cp=0;
                    for(int k=0;k<4;++k){ const char h=json[++at]; cp<<=4; cp+=(h>='0'&&h<='9')?h-'0':(h>='a'&&h<='f')?h-'a'+10:(h>='A'&&h<='F')?h-'A'+10:0; }
                    if(cp<0x80) out.push_back((char)cp);
                    else if(cp<0x800){ out.push_back((char)(0xC0|(cp>>6))); out.push_back((char)(0x80|(cp&0x3F))); }
                    else { out.push_back((char)(0xE0|(cp>>12))); out.push_back((char)(0x80|((cp>>6)&0x3F))); out.push_back((char)(0x80|(cp&0x3F))); }
                    break;
                }
                default: return false;
            }
        } else out.push_back(ch);
    }
    return false;
}
static bool daemonJsonGetString(const std::string& json, const std::string& key, std::string& out){
    size_t at=0;
    if(!daemonJsonFindValue(json,key,at)) return false;
    return daemonJsonReadStringAt(json,at,out);
}
static bool daemonJsonGetInt(const std::string& json, const std::string& key, long long& out){
    size_t at=0;
    if(!daemonJsonFindValue(json,key,at)) return false;
    char* end=nullptr;
    const long long v=std::strtoll(json.c_str()+at,&end,10);
    if(end==json.c_str()+at) return false;
    out=v;
    return true;
}
static bool daemonJsonGetBool(const std::string& json, const std::string& key, bool& out){
    size_t at=0;
    if(!daemonJsonFindValue(json,key,at)) return false;
    if(json.compare(at,4,"true")==0){ out=true; return true; }
    if(json.compare(at,5,"false")==0){ out=false; return true; }
    return false;
}
static bool daemonJsonGetStringArray(const std::string& json, const std::string& key, std::vector<std::string>& out){
    size_t at=0;
    if(!daemonJsonFindValue(json,key,at)) return false;
    if(json[at]!='[') return false;
    ++at;
    out.clear();
    auto skipWs=[&](){ while(at<json.size()&&(json[at]==' '||json[at]=='\t'||json[at]=='\n'||json[at]=='\r')) ++at; };
    skipWs();
    if(at<json.size()&&json[at]==']'){ ++at; return true; }
    for(;;){
        std::string one;
        if(!daemonJsonReadStringAt(json,at,one)) return false;
        out.push_back(one);
        skipWs();
        if(at<json.size()&&json[at]==','){ ++at; skipWs(); continue; }
        if(at<json.size()&&json[at]==']'){ ++at; return true; }
        return false;
    }
}

// ---- Socket line I/O ----
static bool daemonWriteAll(int fd, const std::string& data){
    size_t off=0;
    while(off<data.size()){
        const ssize_t n=::write(fd,data.data()+off,data.size()-off);
        if(n<0){ if(errno==EINTR) continue; return false; }
        if(n==0) return false;
        off+=(size_t)n;
    }
    return true;
}
// Buffered '\n'-terminated line reader. Returns 1 = line read (without the
// newline), 0 = clean EOF, -1 = timeout / error / line over maxLen.
struct DaemonLineReader {
    int fd=-1;
    std::string pending;
    int readLine(std::string& line, int timeoutMs, size_t maxLen=4*1024*1024){
        line.clear();
        for(;;){
            const size_t nl=pending.find('\n');
            if(nl!=std::string::npos){
                line=pending.substr(0,nl);
                pending.erase(0,nl+1);
                return 1;
            }
            if(pending.size()>maxLen) return -1;
            struct pollfd pfd; pfd.fd=fd; pfd.events=POLLIN; pfd.revents=0;
            const int pr=::poll(&pfd,1,timeoutMs);
            if(pr<0){ if(errno==EINTR) continue; return -1; }
            if(pr==0) return -1;
            if(pfd.revents&POLLNVAL) return -1;
            char buf[65536];
            const ssize_t n=::read(fd,buf,sizeof buf);
            if(n<0){ if(errno==EINTR) continue; return -1; }
            if(n==0){
                if(pending.empty()) return 0;
                line=pending;
                pending.clear();
                return 1;
            }
            pending.append(buf,(size_t)n);
        }
    }
};

// Existence regardless of file type: fileExists() requires S_ISREG, so it
// is always false for a Unix socket. The socket checks must use this.
static bool daemonPathExists(const std::string& path){
    struct stat st;
    return ::stat(path.c_str(),&st)==0;
}
// ---- Paths, binary identity, lock file ----
static std::string daemonExePath(){
    char buf[4096];
    const ssize_t n=::readlink("/proc/self/exe",buf,sizeof buf-1);
    if(n<0) return std::string();
    buf[n]='\0';
    return std::string(buf);
}
// stat identity (dev:ino:size:mtime) — cheap; the full hash below is the
// authoritative identity and costs ~2 ms for this binary (measured).
static bool daemonStatIdentity(const std::string& path, std::string& out){
    struct stat sb;
    if(::stat(path.c_str(),&sb)!=0) return false;
    std::ostringstream o;
    o<<sb.st_dev<<':'<<sb.st_ino<<':'<<sb.st_size<<':'<<sb.st_mtim.tv_sec<<'.'<<sb.st_mtim.tv_nsec;
    out=o.str();
    return true;
}
static std::string daemonBinaryIdentity(){
    const std::string exe=daemonExePath();
    std::string id;
    if(exe.empty()||!daemonStatIdentity(exe,id)) return std::string();
    return id;
}
static std::string daemonBinarySha256(){
    const std::string exe=daemonExePath();
    if(exe.empty()) return std::string();
    try { return sha256Hex(readFile(exe)); } catch(const std::exception&){ return std::string(); }
}
static std::string daemonCanonicalDir(const std::string& path){
    char* resolved=::realpath(path.c_str(),nullptr);
    if(!resolved) return path;
    std::string out(resolved);
    std::free(resolved);
    return out;
}
static std::string daemonHash16(const std::string& s){ return sha256Hex(s).substr(0,16); }
// Socket directory: --socket-dir when given, else <project>/build/.cache.
// `create` is false for `serve stop`/`status`, which must never create
// directories in a project that has no service.
static std::string daemonSocketDir(const std::string& projectDir, const std::string& socketDirOpt, bool create=true){
    const std::string dir=socketDirOpt.empty()?projectDir+"/build/.cache":daemonCanonicalDir(socketDirOpt);
    if(create&&!makeDirs(dir)) return std::string();
    if(!create&&!dirExists(dir)) return std::string();
    return dir;
}
static std::string daemonSocketPath(const std::string& socketDir, const std::string& projectDir){
    const std::string name="asterd-"+daemonHash16(projectDir)+".sock";
    std::string p=socketDir+"/"+name;
    if(p.size()>=sizeof(((struct sockaddr_un*)0)->sun_path)){
        // AF_UNIX sun_path is 108 bytes: a deep project path does not fit.
        // Fall back to TMPDIR under the same hash, so one project still
        // maps to one socket; the lock file follows the socket.
        const char* tmp=std::getenv("TMPDIR");
        const std::string td=tmp&&*tmp?tmp:"/tmp";
        p=td+"/"+name;
    }
    return p;
}
static std::string daemonSiblingPath(const std::string& socketPath, const std::string& suffix){
    const size_t slash=socketPath.rfind('/');
    const std::string dir=slash==std::string::npos?std::string("."):socketPath.substr(0,slash);
    const std::string base=socketPath.substr(slash==std::string::npos?0:slash+1);
    const std::string stem=base.size()>5&&base.compare(base.size()-5,5,".sock")==0
        ? base.substr(0,base.size()-5) : base;
    return dir+"/"+stem+suffix;
}
static std::string daemonLockPath(const std::string& socketPath){ return daemonSiblingPath(socketPath,".lock"); }
static std::string daemonLogPath(const std::string& socketPath){ return daemonSiblingPath(socketPath,".log"); }
struct DaemonLockInfo { long pid=0; std::string binIdentity, binSha; long long started=0; std::string project; };
static bool daemonReadLock(const std::string& lockPath, DaemonLockInfo& info){
    if(!fileExists(lockPath)) return false;
    std::string text;
    try { text=readFile(lockPath); } catch(const std::exception&){ return false; }
    std::istringstream in(text);
    std::string line;
    bool any=false;
    while(std::getline(in,line)){
        if(line.rfind("pid ",0)==0){ info.pid=std::strtol(line.c_str()+4,nullptr,10); any=true; }
        else if(line.rfind("bin ",0)==0){ info.binIdentity=line.substr(4); any=true; }
        else if(line.rfind("binSha256 ",0)==0){ info.binSha=line.substr(10); any=true; }
        else if(line.rfind("started ",0)==0){ info.started=std::strtoll(line.c_str()+8,nullptr,10); any=true; }
        else if(line.rfind("project ",0)==0){ info.project=line.substr(8); any=true; }
    }
    return any;
}
static void daemonWriteLock(const std::string& lockPath, const DaemonLockInfo& info){
    std::ostringstream o;
    o<<"pid "<<info.pid<<"\nbin "<<info.binIdentity<<"\nbinSha256 "<<info.binSha
     <<"\nstarted "<<info.started<<"\nproject "<<info.project<<"\n";
    try { writeFileAtomic(lockPath,o.str()); } catch(const std::exception&){}
}
static bool daemonPidAlive(long pid){
    if(pid<=0) return false;
    if(::kill((pid_t)pid,0)==0) return true;
    return errno==EPERM;
}
static bool daemonConnect(const std::string& socketPath, int& fdOut){
    const int fd=::socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0) return false;
    struct sockaddr_un addr;
    std::memset(&addr,0,sizeof addr);
    addr.sun_family=AF_UNIX;
    if(socketPath.size()>=sizeof(addr.sun_path)){ ::close(fd); return false; }
    std::strncpy(addr.sun_path,socketPath.c_str(),sizeof(addr.sun_path)-1);
    if(::connect(fd,(struct sockaddr*)&addr,sizeof addr)!=0){ ::close(fd); return false; }
    fdOut=fd;
    return true;
}
// The key directory the *client* would use: its ASTER_KEY_DIR when set,
// else the projectKeyDir("") upward walk from the project dir. The daemon
// parent must not use its own environment here — it may have been launched
// under a different ASTER_KEY_DIR than the client calling it.
static std::string daemonKeyDirForClient(const std::string& keyDir, const std::string& projectDir){
    if(!keyDir.empty()) return keyDir;
    std::string dir=projectDir;
    for(;;){
        if(dirExists(dir+"/.git")||dirExists(dir+"/.aster")) return dir;
        const std::string up=parentDir(dir);
        if(up==dir) break;
        dir=up;
    }
    return projectDir;
}

// ---- Daemon state: per-file parses + last build identity ----
// Disk (.o/.meta + sidecar) stays the authority; this memory only accelerates.
// The merged program is rebuilt per request from these parses (a vector
// splice, ~ms); the preprocess step still runs per request in the worker
// (DESIGN.md §4.1: Phase 1 accepts that ~80 ms).
struct DaemonFileMeta {
    std::string path;   // as listed in aster.proj, relative to the project dir
    std::string canon;  // cnCanonicalPath(path)
    std::string sha256;
    uint64_t size=0;
    int64_t mtimeSec=0, mtimeNsec=0;
    aster_cn::Language language=aster_cn::Language::Zh;
};
struct DaemonObjStat {
    std::string path;   // .o or .meta path, relative to the project dir
    uint64_t size=0;
    int64_t mtimeSec=0, mtimeNsec=0;
    std::string sha256;
};
struct DaemonDepRec {
    std::string path;   // a TU dependency from a .meta "dep <hash> <path>" line
    std::string hash;
    uint64_t size=0;
    int64_t mtimeSec=0, mtimeNsec=0;
};
struct DaemonState {
    std::string projectDir;  // canonical
    std::string projHash;    // sha256 of the aster.proj content
    std::string binIdentity;
    unsigned parseMaxDepth=256, parseMaxLowering=2048;
    std::vector<DaemonFileMeta> metas;  // parallel to progs, spec.sources order
    std::vector<aster_cn::Program> progs;
    // Last successful build, for the no-change fast path (DESIGN.md §5.1:
    // the .o hashes are already in memory here).
    bool haveLastBuild=false;
    std::vector<std::pair<std::string,std::string>> objInputs;
    std::vector<long long> lastTuMs;
    std::vector<std::string> lastObjPaths;
    std::vector<DaemonObjStat> lastObjStats;  // .o + .meta, per TU order
    std::vector<std::string> lastSources;
    std::vector<std::string> lastSourceHashes;  // st.metas' sha256 at the last build
    std::vector<DaemonDepRec> lastDeps;         // merged TU deps, deduped by path
    std::string lastOptsKey, lastTarget;
    // Q5 (b): the previous worker's serialized registry front, keyed by
    // its program key. Opaque bytes only: the parent never builds from
    // them, it only restores them into its tables before forking the
    // next worker. Empty when no worker has sent one yet, or after a
    // config drift / failed restore cleared it.
    std::string cachedRegistryKey;
    std::string cachedRegistryBlob;
    int lastCompiled=0, lastReused=0;
    uint64_t requests=0;       // build requests served
    uint64_t completeRequests=0;  // Phase 3: complete requests served
    // B: cached package completions (canonical name -> collected public
    // members + source-file fingerprints), refreshed by
    // daemonRefreshPackages. Populated on demand by the first complete
    // request that names a package (see CmpPkgCache).
    CmpPkgCache pkgCache;
    uint64_t diagnoseRequests=0;  // Phase 3: diagnose requests served
    uint64_t sinceFullHash=0;  // requests since the last full-hash check
    // Q8: resident-memory budget (DESIGN.md §2.5): degrade at 256 MB,
    // refuse at 512 MB, source-text degrade at 10 MB. Test-only env
    // overrides are read once at daemon startup (daemonMemLimitsFromEnv).
    // Both latches are sticky until a config drift clears the resident
    // state or the daemon restarts.
    uint64_t memDegradeMB=256, memRefuseMB=512, memSourceMB=10;
    bool registryDegraded=false, memoryRefused=false;
    uint64_t residentKb=0;  // last measured VmRSS (0 = never measured)
    uint64_t memoryDegrades=0, memoryRefusals=0;  // transition counts
    std::chrono::steady_clock::time_point startedAt=std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastActivity=std::chrono::steady_clock::now();
};
static bool daemonStatFile(const std::string& path, uint64_t& size, int64_t& mSec, int64_t& mNsec){
    struct stat sb;
    if(::stat(path.c_str(),&sb)!=0) return false;
    size=(uint64_t)sb.st_size;
    mSec=(int64_t)sb.st_mtim.tv_sec;
    mNsec=(int64_t)sb.st_mtim.tv_nsec;
    return true;
}
// A .meta dep path is relative to the project dir unless absolute.
static std::string daemonResolveDepPath(const std::string& dep, const std::string& projectDir){
    if(!dep.empty()&&dep[0]=='/') return dep;
    return projectDir+"/"+dep;
}
// The project name exactly as runBilingualProjectBuild derives it (spec.name
// or the project dir's basename, sanitised for APK projects).
static std::string daemonProjectName(const ProjectSpec& spec, const std::string& projectDir){
    std::string name=spec.name.empty()?baseNameOf(projectDir):spec.name;
    if(name.empty()||name=="."||name=="..") name="app";
    if(spec.kind=="apk"){
        name=sanitizeFileName(name);
        if(name.find_first_not_of('_')==std::string::npos) name="app";
    }
    return name;
}
// CLI-side flags that change .o bytes but are NOT in the Phase 0 fingerprint
// (the fingerprint is built from .o hashes, so a flag change is invisible to
// it until the .o files are rebuilt). The daemon fast path requires the
// last build's key to match, or it runs the worker. `jobs` and `verbose`
// do not affect output and are deliberately absent.
static std::string daemonOptsKey(const BilingualBuildOpts& opts){
    std::ostringstream o;
    o<<"dbg="<<opts.dbg<<";bc="<<opts.bc2
     <<";noGc="<<opts.noGcSections<<";noStrip="<<opts.noStrip
     <<";page="<<opts.pageSize<<";cliPage="<<opts.cliPageSet
     <<";decl="<<opts.declInvalidation
     <<";regShr="<<opts.registrySharing
     <<";maxP="<<opts.maxParseDepth<<";maxL="<<opts.maxLoweringDepth
     <<";out="<<opts.out;
    for(const auto& d : opts.moduleDirs) o<<";mod="<<d;
    for(const auto& g : opts.gcKeep) o<<";keep="<<g;
    return o.str();
}
// Refresh the per-file parses for the current spec (DESIGN.md §4.1):
// stat every source; only a file whose size+mtime moved is read, and a moved
// file whose sha256 still matches (touch / mtime jitter) keeps its parse.
// Returns false + err when a file cannot be read or parsed — the caller
// replies an error and the client cold-runs, which reports the real
// diagnostic. A failed file keeps its old meta, so the next request retries.
static bool daemonRefreshParses(DaemonState& st, const ProjectSpec& spec,
                                const aster_cn::ProjectLanguageConfig& langCfg,
                                const BilingualBuildOpts& opts, const std::string& projHash,
                                std::string& err){
    // Config drift voids everything: a new aster.proj, or different
    // --max-*-depth caps (the caps shape parsing itself).
    if(st.projHash.empty()||st.projHash!=projHash||
       st.parseMaxDepth!=opts.maxParseDepth||st.parseMaxLowering!=opts.maxLoweringDepth){
        st.metas.clear();
        st.progs.clear();
        st.haveLastBuild=false;
        // Q5 (b): the cached front belongs to the old configuration's
        // program key; drop it so the next build does not pay a wasted
        // restore for a key that cannot match.
        st.cachedRegistryKey.clear();
        st.cachedRegistryBlob.clear();
        // Q8: a config drift clears the resident state, so the memory
        // latches reset with it; a smaller new project starts clean.
        // First contact (empty previous hash) is not drift: the accept
        // loop may already have latched a transition for this project.
        if(!st.projHash.empty()&&(st.projHash!=projHash||
           st.parseMaxDepth!=opts.maxParseDepth||st.parseMaxLowering!=opts.maxLoweringDepth)){
            st.registryDegraded=false;
            st.memoryRefused=false;
        }
        st.projHash=projHash;
        st.parseMaxDepth=(unsigned)opts.maxParseDepth;
        st.parseMaxLowering=(unsigned)opts.maxLoweringDepth;
        g_maxParseDepth=st.parseMaxDepth;
        g_maxLoweringDepth=(unsigned)std::max(opts.maxLoweringDepth,opts.maxParseDepth);
        aster_cn::setMaxNestingDepth(st.parseMaxDepth);
    }
    // Reorder by canonical path, moving cached parses; dropped files are
    // discarded, new files are parsed below.
    std::map<std::string,size_t> byCanon;
    for(size_t i=0;i<st.metas.size();++i) byCanon[st.metas[i].canon]=i;
    std::vector<DaemonFileMeta> newMetas;
    std::vector<aster_cn::Program> newProgs;
    std::vector<char> needParse(spec.sources.size(),0);
    newMetas.reserve(spec.sources.size());
    newProgs.reserve(spec.sources.size());
    for(size_t i=0;i<spec.sources.size();++i){
        const std::string canon=cnCanonicalPath(spec.sources[i]);
        auto it=byCanon.find(canon);
        if(it!=byCanon.end()){
            newMetas.push_back(std::move(st.metas[it->second]));
            newProgs.push_back(std::move(st.progs[it->second]));
            byCanon.erase(it);
        } else {
            DaemonFileMeta m;
            m.path=spec.sources[i];
            m.canon=canon;
            newMetas.push_back(std::move(m));
            newProgs.emplace_back();
            needParse[i]=1;
        }
    }
    st.metas.swap(newMetas);
    st.progs.swap(newProgs);
    // DESIGN.md §4.1 guard 2: every 50th request re-hashes every source.
    const bool fullHash=st.sinceFullHash>=50;
    for(size_t i=0;i<spec.sources.size();++i){
        const std::string& src=spec.sources[i];
        uint64_t size=0;
        int64_t ms=0, mn=0;
        if(!daemonStatFile(src,size,ms,mn)){ err="missing source "+src; return false; }
        DaemonFileMeta& meta=st.metas[i];
        const bool statSame=!needParse[i]&&meta.size==size&&meta.mtimeSec==ms&&meta.mtimeNsec==mn;
        if(statSame&&!fullHash) continue;
        std::string text;
        try { text=readFile(src); } catch(const std::exception& e){ err=e.what(); return false; }
        const std::string h=sha256Hex(text);
        if(!needParse[i]&&h==meta.sha256){
            meta.size=size; meta.mtimeSec=ms; meta.mtimeNsec=mn;
            continue;
        }
        try {
            setSourceCache(src,text);
            const aster_cn::Language lang=aster_cn::selectLanguage(
                text,false,aster_cn::Language::Zh,langCfg,src);
            st.progs[i]=aster_cn::parseProgram(text,lang,src);
            meta.language=lang;
        } catch(const std::exception& e){ err=e.what(); return false; }
        meta.sha256=h;
        meta.size=size;
        meta.mtimeSec=ms;
        meta.mtimeNsec=mn;
    }
    if(fullHash){
        st.sinceFullHash=0;
        // The full-hash guard also re-hashes the recorded .o/.meta files:
        // a tampered object invalidates the fast-path memory (the worker's
        // own .meta check would catch it on the next real build anyway).
        for(const auto& rec : st.lastObjStats){
            std::string bytes;
            try { bytes=readFile(rec.path); } catch(const std::exception&){ st.haveLastBuild=false; break; }
            if(sha256Hex(bytes)!=rec.sha256){ st.haveLastBuild=false; break; }
        }
        // ... and the recorded TU dependencies: a dep whose content moved
        // invalidates the fast-path memory the same way.
        if(st.haveLastBuild){
            for(const auto& dep : st.lastDeps){
                std::string bytes;
                try { bytes=readFile(daemonResolveDepPath(dep.path,st.projectDir)); }
                catch(const std::exception&){ st.haveLastBuild=false; break; }
                if(sha256Hex(bytes)!=dep.hash){ st.haveLastBuild=false; break; }
            }
        }
    }
    return true;
}
// Refresh the daemon's cached package completions (DESIGN.md §2.7):
// the same invalidation skeleton as daemonRefreshParses — stat
// (size+mtime) per recorded file, a full content re-hash every 50th
// request, and a clear when aster.proj changed. Callers run this before
// daemonRefreshParses, while st.projHash still holds the previous
// project hash, so a drift is visible here. A package whose file
// vanished, or whose reload fails, drops out of the cache; the next
// request that names it cold-loads (or falls back to the Unknown
// union), so a stale cache can only cost time, never candidates. A
// newly added package file is noticed on the full-hash pass, when the
// recorded file list is compared against a fresh index.
static void daemonRefreshPackages(DaemonState& st, const std::string& projHash,
                                  const std::string& fileArg,
                                  const aster_cn::ProjectLanguageConfig& langCfg) {
    if (st.projHash != projHash) {
        st.pkgCache.data.clear();
        st.pkgCache.files.clear();
        return;
    }
    if (st.pkgCache.data.empty()) return;
    const bool fullHash = st.sinceFullHash >= 50;
    // A changed package is reloaded from the package index; the index
    // is built lazily, only when some package actually needs a reload
    // (or on a full hash, to notice a newly added package file).
    bool indexBuilt = false;
    CnPackageIndex pkgIndex;
    auto buildIndex = [&]() {
        if (indexBuilt) return;
        std::vector<fs::path> roots;
        if (!fileArg.empty())
            roots.push_back(fs::path(parentDir(cnCanonicalPath(fileArg))));
        roots.push_back(fs::path(st.projectDir));
        pkgIndex = cmpBuildPkgIndex(roots, fileArg, langCfg);
        indexBuilt = true;
    };
    for (auto it = st.pkgCache.data.begin(); it != st.pkgCache.data.end();) {
        const std::string canonical = it->first;
        auto fit = st.pkgCache.files.find(canonical);
        if (fit == st.pkgCache.files.end()) {
            it = st.pkgCache.data.erase(it);
            continue;
        }
        bool stale = false;
        for (auto& f : fit->second) {
            CmpPkgFile now;
            if (!cmpPkgStat(f.path, now)) { stale = true; break; }
            if (now.size == f.size && now.mtimeSec == f.mtimeSec &&
                now.mtimeNsec == f.mtimeNsec && !fullHash) continue;
            std::string text;
            try {
                text = readFile(f.path);
            } catch (...) {
                stale = true;
                break;
            }
            if (sha256Hex(text) != f.sha256) { stale = true; break; }
            f.size = now.size;
            f.mtimeSec = now.mtimeSec;
            f.mtimeNsec = now.mtimeNsec;
        }
        if (!stale && fullHash) {
            buildIndex();
            std::vector<std::string> indexed;
            const auto idxIt = pkgIndex.filesByCanonical.find(canonical);
            if (idxIt != pkgIndex.filesByCanonical.end()) indexed = idxIt->second;
            std::vector<std::string> recorded;
            for (const auto& f : fit->second) recorded.push_back(f.path);
            std::sort(indexed.begin(), indexed.end());
            std::sort(recorded.begin(), recorded.end());
            if (indexed != recorded) stale = true;
        }
        if (!stale) {
            ++it;
            continue;
        }
        buildIndex();
        CmpFileData data;
        std::vector<CmpPkgFile> files;
        if (cmpLoadPackage(canonical, pkgIndex, langCfg, data, &files)) {
            it->second = std::move(data);
            fit->second = std::move(files);
            ++it;
        } else {
            st.pkgCache.files.erase(fit);
            it = st.pkgCache.data.erase(it);
        }
    }
}
// Recompute the Phase 0 fingerprint from the in-memory .o hashes. Must stay
// in lock step with the worker's computeBilingualFingerprint in
// runBilingualProjectBuild: same inputs, same helpers. False when any input
// is unavailable (the caller then runs the worker).
static bool daemonComputeFingerprint(const ProjectSpec& spec, const BilingualBuildOpts& opts,
                                     const DaemonState& st, const std::string& target,
                                     const std::string& projectName, const std::string& keyDir,
                                     std::string& fpOut){
    if(spec.kind!="apk") return false;
    if(st.objInputs.empty()) return false;
    ApkFastPathInputs fp;
    fp.objects=st.objInputs;
    fp.gcSections=!opts.noGcSections;
    fp.stripSymtab=!opts.noStrip;
    fp.pageSize=opts.cliPageSet?opts.pageSize:(spec.pageSize?spec.pageSize:opts.pageSize);
    fp.gcKeep=opts.gcKeep;
    fp.signMode=spec.signMode;
    std::string certSha;
    const std::string certPath=spec.signMode=="release"
        ? spec.cert : debugCertPath(daemonKeyDirForClient(keyDir,st.projectDir));
    if(apkFastPathCertSha256(certPath,certSha)) fp.certSha256=certSha;
    fp.packageName=spec.package;
    fp.libname=projectName;
    fp.abi=spec.abi;
    fp.label=spec.label.empty()?projectName:spec.label;
    fp.versionCode=spec.versionCode;
    fp.versionName=spec.versionName;
    fp.minSdk=spec.minSdk;
    fp.targetSdk=spec.targetSdk;
    ManifestCaps::resolve(spec.capabilities, fp.manifestPermissions, fp.manifestQueryIntents);
    fp.hasIcon=!spec.icon.empty();
    if(fp.hasIcon){
        try { fp.iconSha256=sha256Hex(loadIconBytes(spec.icon,"aster build: icon")); }
        catch(const std::exception&){ return false; }
    }
    (void)target;
    if(!apkFastPathInputsReady(fp)) return false;
    fpOut=apkFastPathFingerprint(fp);
    return true;
}
// Read the "dep <hash> <path>" lines out of every TU's .meta file and merge
// them (deduped by path). False on any unreadable meta, missing dep file, or
// conflicting hash for one path — the caller then fails closed.
static bool daemonCollectDeps(const std::vector<std::string>& objPaths,
                              const std::string& projectDir,
                              std::vector<DaemonDepRec>& depsOut){
    std::map<std::string,std::string> byPath;
    for(const auto& objPath : objPaths){
        if(objPath.empty()) continue;
        std::string metaPath=objPath;
        if(metaPath.size()>2&&metaPath.compare(metaPath.size()-2,2,".o")==0)
            metaPath.replace(metaPath.size()-2,2,".meta");
        else
            metaPath+=".meta";
        std::string bytes;
        try { bytes=readFile(metaPath); } catch(const std::exception&){ return false; }
        std::istringstream in(bytes);
        std::string line;
        while(std::getline(in,line)){
            if(line.rfind("dep ",0)!=0) continue;
            const std::string rest=line.substr(4);
            const size_t cut=rest.find(' ');
            if(cut==std::string::npos||cut!=64) continue;
            const std::string hash=rest.substr(0,cut);
            const std::string dep=rest.substr(cut+1);
            auto it=byPath.find(dep);
            if(it==byPath.end()) byPath.emplace(dep,hash);
            else if(it->second!=hash) return false;
        }
    }
    depsOut.clear();
    for(const auto& kv : byPath){
        uint64_t size=0;
        int64_t ms=0, mn=0;
        if(!daemonStatFile(daemonResolveDepPath(kv.first,projectDir),size,ms,mn)) return false;
        DaemonDepRec rec;
        rec.path=kv.first; rec.hash=kv.second;
        rec.size=size; rec.mtimeSec=ms; rec.mtimeNsec=mn;
        depsOut.push_back(rec);
    }
    return true;
}
// The recorded deps must still be the ones the last build saw (stat fast
// path, same accepted risk class as §4.1; the 50-request full hash re-hashes
// them).
static bool daemonDepsStatMatch(const DaemonState& st){
    for(const auto& dep : st.lastDeps){
        uint64_t size=0;
        int64_t ms=0, mn=0;
        if(!daemonStatFile(daemonResolveDepPath(dep.path,st.projectDir),size,ms,mn)) return false;
        if(size!=dep.size||ms!=dep.mtimeSec||mn!=dep.mtimeNsec) return false;
    }
    return true;
}
// No source may have changed since the last build: even a comment-only edit
// makes a cold build recompile that TU (its source hash moved), so the
// daemon must run the worker for the output to stay byte-identical.
static bool daemonSourcesUnchanged(const DaemonState& st){
    if(st.lastSourceHashes.size()!=st.metas.size()) return false;
    for(size_t i=0;i<st.metas.size();++i)
        if(st.metas[i].sha256!=st.lastSourceHashes[i]) return false;
    return true;
}
// The recorded .o/.meta files must still be the ones the last build wrote
// (stat fast path, same accepted risk class as DESIGN.md §4.1; the 50-request
// full hash above re-hashes them).
static bool daemonObjStatsMatch(const DaemonState& st){
    for(const auto& rec : st.lastObjStats){
        uint64_t size=0;
        int64_t ms=0, mn=0;
        if(!daemonStatFile(rec.path,size,ms,mn)) return false;
        if(size!=rec.size||ms!=rec.mtimeSec||mn!=rec.mtimeNsec) return false;
    }
    return true;
}

// ---- NDJSON replies ----
static void daemonSendResult(int fd, long long id, const std::string& resultJson){
    daemonWriteAll(fd,"{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"result\":"+resultJson+"}\n");
}
static void daemonSendError(int fd, long long id, int code, const std::string& message){
    daemonWriteAll(fd,"{\"jsonrpc\":\"2.0\",\"id\":"+std::to_string(id)+",\"error\":{\"code\":"+std::to_string(code)+",\"message\":"+daemonJsonString(message)+"}}\n");
}
static void daemonSendProgress(int fd, const std::string& stream, const std::string& line, bool nl){
    daemonWriteAll(fd,"{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"progress\",\"params\":{\"stream\":"+daemonJsonString(stream)+",\"line\":"+daemonJsonString(line)+",\"nl\":"+(nl?"true":"false")+"}}\n");
}

// ---- One build worker ----
// The worker inherits the daemon's cached parses and runs the same body the
// cold CLI runs; it reports a framed record (u32 LE length + lines) on a
// separate pipe so the result never mixes with the build's own output.
struct DaemonWorkerOutcome {
    int exitCode=-1;
    bool signaled=false;   // killed by signal, or by the silence watchdog
    BilingualBuildReport report;
    bool haveReport=false;
    // Phase 3: diagnose mode — the worker's single structured diagnostic
    // (empty when the diagnose found nothing, or when this is a build).
    std::vector<DiagEntry> diags;
    bool haveDiag=false;
    // Q5 (b): the worker's serialized registry front (present only when
    // this worker built the front for its program key and exited 0).
    std::string registryKey;
    std::string registryBlob;
    bool haveRegistry=false;
};
// Returns 0 = worker finished (outcome filled), 1 = client went away
// (worker killed, no reply possible), -1 = fork/pipe failure.
// Phase 3: with diagnose=true the worker runs the build's front half only
// (opts.diagnoseOnly) and frames its single structured diagnostic as a
// `diag {...}` payload line instead of printing renderError to stderr, so
// the parent can return it as data. A diagnose worker that exits nonzero
// without a diag line is a failure, not a diagnostic (the caller then
// fails closed to the cold CLI).
static int daemonRunBuildWorker(int clientFd, int listenFd, DaemonState& st,
                                const ProjectSpec& spec,
                                const aster_cn::ProjectLanguageConfig& langCfg,
                                const BilingualBuildOpts& opts, const std::string& keyDir,
                                DaemonWorkerOutcome& outcome, bool diagnose=false){
    int outPipe[2]={-1,-1}, errPipe[2]={-1,-1}, resPipe[2]={-1,-1};
    if(::pipe(outPipe)!=0||::pipe(errPipe)!=0||::pipe(resPipe)!=0){
        if(outPipe[0]>=0){ ::close(outPipe[0]); ::close(outPipe[1]); }
        if(errPipe[0]>=0){ ::close(errPipe[0]); ::close(errPipe[1]); }
        if(resPipe[0]>=0){ ::close(resPipe[0]); ::close(resPipe[1]); }
        return -1;
    }
    const pid_t pid=::fork();
    if(pid<0){
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        ::close(resPipe[0]); ::close(resPipe[1]);
        return -1;
    }
    if(pid==0){
        // Worker: never return into daemon code.
        ::close(outPipe[0]); ::close(errPipe[0]); ::close(resPipe[0]);
        ::close(listenFd);
        ::close(clientFd);
        ::dup2(outPipe[1],STDOUT_FILENO);
        ::dup2(errPipe[1],STDERR_FILENO);
        ::close(outPipe[1]);
        ::close(errPipe[1]);
        // The worker builds under the *client's* key dir, not the daemon's
        // launch environment (a different ASTER_KEY_DIR must not change
        // which key signs the APK).
        if(keyDir.empty()) ::unsetenv("ASTER_KEY_DIR");
        else ::setenv("ASTER_KEY_DIR",keyDir.c_str(),1);
        g_maxParseDepth=(unsigned)opts.maxParseDepth;
        g_maxLoweringDepth=(unsigned)std::max(opts.maxLoweringDepth,opts.maxParseDepth);
        aster_cn::setMaxNestingDepth((unsigned)opts.maxParseDepth);
        // Cold-equivalent diagnostic state: the cold CLI ends its parse loop
        // with the last source in g_srcFile/g_srcLines; the daemon parent's
        // refresh may have ended on a different (re-parsed) file.
        if(!spec.sources.empty()){
            try { setSourceCache(spec.sources.back(),readFile(spec.sources.back())); }
            catch(const std::exception&){}
        }
        BilingualBuildReport report;
        BilingualBuildOpts wopts=opts;
        wopts.report=&report;
        int rc=1;
        std::string diagPayload;
        try {
            rc=runBilingualProjectBuild(spec,langCfg,st.progs,wopts);
        } catch(const std::exception& e){
            if(diagnose){
                // Phase 3: the diagnostic travels as data, not stderr.
                diagPayload="diag "+diagEntryJson(diagFromException(e.what()))+"\n";
                rc=1;
            } else {
                std::cerr<<renderError(e.what());
                rc=1;
            }
        } catch(...){
            std::cerr<<"aster: error: unknown error\n";
            rc=1;
        }
        std::string payload;
        payload+="exit "+std::to_string(rc)+"\n";
        if(diagnose) payload+=diagPayload;
        payload+="compiled "+std::to_string(report.compiled)+"\n";
        payload+="reused "+std::to_string(report.reused)+"\n";
        payload+="target "+report.target+"\n";
        payload+="fingerprint "+report.fingerprint+"\n";
        for(size_t i=0;i<report.objInputs.size();++i){
            payload+="obj "+report.objInputs[i].first+"\t"+report.objInputs[i].second+"\t";
            payload+=std::to_string(i<report.tuMs.size()?report.tuMs[i]:0)+"\t";
            payload+=i<report.objPaths.size()?report.objPaths[i]:std::string();
            payload+="\n";
        }
        // Q5 (b): hand the front this worker built back to the daemon
        // parent for the next request with the same program key. Only
        // when this worker built it (a restore-hit worker sends nothing:
        // the parent already holds these exact bytes) and only on a
        // successful build.
        if(!diagnose&&rc==0&&wopts.registrySharing&&g_cnRegistryCache.present){
            payload+="registry "+g_cnRegistryCache.key+" "+
                cnRegistryBase64Encode(g_cnRegistryCache.blob)+"\n";
        }
        std::string framed;
        tuPutU32(framed,(uint32_t)payload.size());
        framed+=payload;
        tuWriteAll(resPipe[1],framed.data(),framed.size());
        ::close(resPipe[1]);
        ::_exit(rc);
    }
    ::close(outPipe[1]); ::close(errPipe[1]); ::close(resPipe[1]);
    std::string outBuf, errBuf, resBytes;
    bool outOpen=true, errOpen=true;
    bool workerDone=false, clientGone=false;
    int status=0;
    auto lastProgress=std::chrono::steady_clock::now();
    auto forwardLines=[&](std::string& buf, const std::string& stream, bool eof){
        for(;;){
            const size_t nl=buf.find('\n');
            if(nl==std::string::npos) break;
            daemonSendProgress(clientFd,stream,buf.substr(0,nl),true);
            buf.erase(0,nl+1);
            lastProgress=std::chrono::steady_clock::now();
        }
        if(eof&&!buf.empty()){
            daemonSendProgress(clientFd,stream,buf,false);
            buf.clear();
            lastProgress=std::chrono::steady_clock::now();
        }
    };
    auto killWorker=[&](){
        ::kill(pid,SIGTERM);
        for(int i=0;i<20;++i){
            pid_t w=::waitpid(pid,&status,WNOHANG);
            if(w==pid){ workerDone=true; return; }
            ::usleep(100000);
        }
        ::kill(pid,SIGKILL);
        ::waitpid(pid,&status,0);
        workerDone=true;
    };
    while(!workerDone||outOpen||errOpen){
        struct pollfd pfds[4];
        pfds[0].fd=clientFd; pfds[0].events=POLLIN; pfds[0].revents=0;
        pfds[1].fd=outOpen?outPipe[0]:-1; pfds[1].events=POLLIN; pfds[1].revents=0;
        pfds[2].fd=errOpen?errPipe[0]:-1; pfds[2].events=POLLIN; pfds[2].revents=0;
        pfds[3].fd=resPipe[0]; pfds[3].events=POLLIN; pfds[3].revents=0;
        const int pr=::poll(pfds,4,200);
        if(pr<0){
            if(errno==EINTR) continue;
            break;
        }
        if(pr>0){
            if(pfds[0].revents&(POLLIN|POLLHUP|POLLERR)){
                // The client never sends anything mid-build: anything
                // readable here is a disconnect (or stray bytes, drained).
                char tmp[1024];
                const ssize_t n=::recv(clientFd,tmp,sizeof tmp,MSG_DONTWAIT);
                if(n==0){ clientGone=true; killWorker(); break; }
                if(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK){ clientGone=true; killWorker(); break; }
            }
            if(pfds[1].revents&(POLLIN|POLLHUP|POLLERR)){
                char buf[65536];
                const ssize_t n=::read(outPipe[0],buf,sizeof buf);
                if(n>0){ outBuf.append(buf,(size_t)n); forwardLines(outBuf,"stdout",false); }
                else if(n==0){ outOpen=false; forwardLines(outBuf,"stdout",true); }
            }
            if(pfds[2].revents&(POLLIN|POLLHUP|POLLERR)){
                char buf[65536];
                const ssize_t n=::read(errPipe[0],buf,sizeof buf);
                if(n>0){ errBuf.append(buf,(size_t)n); forwardLines(errBuf,"stderr",false); }
                else if(n==0){ errOpen=false; forwardLines(errBuf,"stderr",true); }
            }
            if(pfds[3].revents&(POLLIN|POLLHUP|POLLERR)){
                char buf[65536];
                const ssize_t n=::read(resPipe[0],buf,sizeof buf);
                if(n>0) resBytes.append(buf,(size_t)n);
            }
        }
        if(!workerDone){
            pid_t w=::waitpid(pid,&status,WNOHANG);
            if(w==pid) workerDone=true;
        }
        // DESIGN.md §7.5 watchdog: a verbose build prints a line per TU,
        // so 120 s of silence means the worker is stuck. Without --verbose
        // a clean build is silent by design, so no watchdog there (a build
        // has no timeout, DESIGN.md §2.3).
        if(opts.verbose&&!workerDone){
            const auto quiet=std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now()-lastProgress).count();
            if(quiet>=120){
                daemonLog("build worker silent for 120 s in verbose mode; killing it");
                killWorker();
                outcome.signaled=true;
                outcome.exitCode=-1;
                ::close(outPipe[0]); ::close(errPipe[0]); ::close(resPipe[0]);
                return 0;
            }
        }
    }
    ::close(outPipe[0]); ::close(errPipe[0]);
    {
        // Drain any result bytes that arrived with the worker's exit.
        char buf[65536];
        ssize_t n;
        while((n=::read(resPipe[0],buf,sizeof buf))>0) resBytes.append(buf,(size_t)n);
    }
    ::close(resPipe[0]);
    if(clientGone) return 1;
    if(workerDone&&WIFEXITED(status)){
        outcome.exitCode=WEXITSTATUS(status);
        if(resBytes.size()>=4){
            const uint32_t len=tuGetU32(resBytes.data());
            if(len<=resBytes.size()-4){
                const std::string payload=resBytes.substr(4,len);
                std::istringstream in(payload);
                std::string line;
                bool sawExit=false;
                while(std::getline(in,line)){
                    if(line.rfind("exit ",0)==0){ sawExit=true; }
                    else if(line.rfind("diag ",0)==0){
                        // Phase 3: one structured diagnostic from a
                        // diagnose worker, as a JSON object.
                        DiagEntry d;
                        std::string f, m;
                        long long li=0, co=0;
                        if(daemonJsonGetString(line,"file",f)) d.file=f;
                        if(daemonJsonGetInt(line,"line",li)) d.line=(long)li;
                        if(daemonJsonGetInt(line,"column",co)) d.col=(long)co;
                        if(daemonJsonGetString(line,"message",m)) d.message=m;
                        d.level="error";
                        outcome.diags.push_back(d);
                        outcome.haveDiag=true;
                    }
                    else if(line.rfind("compiled ",0)==0){ outcome.report.compiled=std::atoi(line.c_str()+9); }
                    else if(line.rfind("reused ",0)==0){ outcome.report.reused=std::atoi(line.c_str()+7); }
                    else if(line.rfind("registry ",0)==0){
                        // Q5 (b): the worker's serialized front for the
                        // next request. Validated here only for header
                        // (magic/version/checksum); the full structural
                        // parse runs at restore time. A corrupt frame is
                        // dropped silently: the next build just rebuilds.
                        const std::string rest=line.substr(9);
                        const size_t sp=rest.find(' ');
                        if(sp!=std::string::npos){
                            const std::string rkey=rest.substr(0,sp);
                            std::string blob;
                            if(rkey.size()==64&&
                               cnRegistryBase64Decode(rest.substr(sp+1),blob)&&
                               cnRegistryBlobHeaderOk(blob)){
                                outcome.registryKey=rkey;
                                outcome.registryBlob=std::move(blob);
                                outcome.haveRegistry=true;
                            }
                        }
                    }
                    else if(line.rfind("target ",0)==0){ outcome.report.target=line.substr(7); }
                    else if(line.rfind("fingerprint ",0)==0){ outcome.report.fingerprint=line.substr(12); }
                    else if(line.rfind("obj ",0)==0){
                        const std::string rest=line.substr(4);
                        const size_t t1=rest.find('\t');
                        const size_t t2=t1==std::string::npos?std::string::npos:rest.find('\t',t1+1);
                        const size_t t3=t2==std::string::npos?std::string::npos:rest.find('\t',t2+1);
                        if(t1==std::string::npos||t2==std::string::npos||t3==std::string::npos) continue;
                        outcome.report.objInputs.emplace_back(rest.substr(0,t1),rest.substr(t1+1,t2-t1-1));
                        long long ms=0;
                        try { ms=std::stoll(rest.substr(t2+1,t3-t2-1)); } catch(...){}
                        outcome.report.tuMs.push_back(ms);
                        outcome.report.objPaths.push_back(rest.substr(t3+1));
                    }
                }
                outcome.haveReport=sawExit;
            }
        }
    } else if(workerDone&&WIFSIGNALED(status)){
        outcome.signaled=true;
        outcome.exitCode=-1;
    }
    return 0;
}

// ---- Build request (daemon side) ----
// The cold TU loop reads build/.cache/decl-index.json before deciding
// reuse; a missing or corrupt index makes it recompile every TU and print
// a different decl line ("no previous decl index"). The daemon fast path
// must run the worker in that case, or its replayed output would differ
// from cold (serve-checks [4/7] compares them byte-for-byte modulo ms).
static bool daemonDeclIndexUsable() {
    DeclIndex tmp;
    return declIndexLoad("build/.cache/decl-index.json", tmp);
}

// Returns false only when the client went away mid-build (no reply is
// possible then). Every other failure is answered with an error, and the
// client cold-runs (DESIGN.md §2.4).
// ---- Q8: daemon resident-memory budget (DESIGN.md §2.5) ----
// The daemon parent's current resident set (VmRSS, KiB) from
// /proc/self/status. Works on Linux and Android (bionic); getrusage
// ru_maxrss is a peak, not the current resident state, so it cannot
// express "the daemon is holding this much now". 0 on any failure
// (fail-open: the thresholds simply do not fire).
static uint64_t daemonResidentKb(){
    std::ifstream in("/proc/self/status");
    if(!in) return 0;
    std::string line;
    while(std::getline(in,line)){
        if(line.rfind("VmRSS:",0)!=0) continue;
        const char* p=line.c_str()+6;
        while(*p==' '||*p=='\t') ++p;
        char* end=nullptr;
        const unsigned long long v=std::strtoull(p,&end,10);
        if(end==p||v==0) return 0;
        return (uint64_t)v;
    }
    return 0;
}
static uint64_t daemonSourceBytes(const DaemonState& st){
    uint64_t n=0;
    for(const auto& m : st.metas) n+=m.size;
    return n;
}
// Drop the lowering-IR resident state: the cached registry blob plus
// the deserialized front tables in this process. Mirrors the
// restore-failure cleanup in daemonHandleBuild.
static void daemonDropRegistryCache(DaemonState& st){
    st.cachedRegistryKey.clear();
    st.cachedRegistryBlob.clear();
    g_cnSharedRegistry=CnSharedRegistry{};
    cnRegistryClearAllTables();
}
// Drop all resident state except identity, thresholds, counters and
// the project hash (kept so a later refresh does not mistake this for
// a config drift and reset the latches behind the refuse).
static void daemonDropResidentState(DaemonState& st){
    st.metas.clear();
    st.progs.clear();
    st.haveLastBuild=false;
    st.objInputs.clear();
    st.lastTuMs.clear();
    st.lastObjPaths.clear();
    st.lastObjStats.clear();
    st.lastSources.clear();
    st.lastSourceHashes.clear();
    st.lastDeps.clear();
    st.lastOptsKey.clear();
    st.lastTarget.clear();
    st.lastCompiled=0;
    st.lastReused=0;
    st.pkgCache=CmpPkgCache{};
    daemonDropRegistryCache(st);
}
static void daemonMemoryDegrade(DaemonState& st, const std::string& why){
    if(st.registryDegraded) return;
    daemonDropRegistryCache(st);
    st.registryDegraded=true;
    ++st.memoryDegrades;
    daemonLog("memory degrade: "+why+"; registry cache dropped, degraded mode");
}
static void daemonMemoryRefuse(DaemonState& st, const std::string& why){
    if(st.memoryRefused) return;
    daemonDropResidentState(st);
    st.memoryRefused=true;
    ++st.memoryRefusals;
    daemonLog("memory refuse: "+why+"; resident state dropped");
}
// RSS check: refuse wins over degrade; both latches are sticky.
static void daemonMemoryCheckRss(DaemonState& st){
    const uint64_t kb=daemonResidentKb();
    if(kb==0) return;
    st.residentKb=kb;
    if(!st.memoryRefused && kb > st.memRefuseMB*1024){
        daemonMemoryRefuse(st,"resident "+std::to_string(kb)+" KiB over refuse limit ("+std::to_string(st.memRefuseMB)+" MB)");
    } else if(!st.memoryRefused && !st.registryDegraded && kb > st.memDegradeMB*1024){
        daemonMemoryDegrade(st,"resident "+std::to_string(kb)+" KiB over degrade limit ("+std::to_string(st.memDegradeMB)+" MB)");
    }
}
// Source-text pre-check: degrade before the worker forks, so an
// over-limit project never builds a registry blob.
static void daemonMemoryCheckSource(DaemonState& st){
    if(st.registryDegraded) return;
    const uint64_t bytes=daemonSourceBytes(st);
    if(bytes > st.memSourceMB*1024*1024){
        daemonMemoryDegrade(st,"source text "+std::to_string(bytes)+" B over source limit ("+std::to_string(st.memSourceMB)+" MB)");
    }
}
// Test-only threshold overrides, read once at daemon startup. Each bad
// value falls back to its own default; refuse <= degrade falls both
// back to the defaults (a refuse that fires first would be nonsense).
static uint64_t daemonMemEnvMb(const char* name, uint64_t def, bool& ok){
    const char* v=std::getenv(name);
    if(!v||!*v) return def;
    char* end=nullptr;
    const unsigned long long n=std::strtoull(v,&end,10);
    if(end==v||*end!='\0'||n==0||n>1000000){ ok=false; return def; }
    return (uint64_t)n;
}
static void daemonMemLimitsFromEnv(DaemonState& st){
    bool okD=true, okR=true, okS=true;
    const uint64_t d=daemonMemEnvMb("ASTER_TEST_DAEMON_MEM_DEGRADE_MB",256,okD);
    const uint64_t r=daemonMemEnvMb("ASTER_TEST_DAEMON_MEM_REFUSE_MB",512,okR);
    const uint64_t s=daemonMemEnvMb("ASTER_TEST_DAEMON_MEM_SOURCE_MB",10,okS);
    if(!okD||!okR||!okS)
        daemonLog("memory limits: invalid ASTER_TEST_DAEMON_MEM_* value; using the default for that item");
    st.memDegradeMB=d; st.memRefuseMB=r; st.memSourceMB=s;
    if(st.memRefuseMB<=st.memDegradeMB){
        daemonLog("memory limits: refuse limit must exceed degrade limit; using defaults 256/512 MB");
        st.memDegradeMB=256; st.memRefuseMB=512;
    }
}

static bool daemonHandleBuild(int clientFd, long long id, int listenFd, DaemonState& st,
                              const std::string& reqJson){
    ++st.requests;
    ++st.sinceFullHash;
    st.lastActivity=std::chrono::steady_clock::now();
    BilingualBuildOpts opts;
    std::string s;
    long long v=0;
    bool b=false;
    if(daemonJsonGetString(reqJson,"project",s)&&daemonCanonicalDir(s)!=st.projectDir){
        daemonSendError(clientFd,id,-32002,"daemon: this service serves a different project ("+st.projectDir+")");
        return true;
    }
    if(daemonJsonGetInt(reqJson,"jobs",v)) opts.jobsCount=(unsigned)v;
    else opts.jobsCount=defaultJobsCount();
    if(daemonJsonGetBool(reqJson,"verbose",b)) opts.verbose=b;
    if(daemonJsonGetBool(reqJson,"noCache",b)) opts.noCache=b;
    if(daemonJsonGetBool(reqJson,"noGcSections",b)) opts.noGcSections=b;
    if(daemonJsonGetBool(reqJson,"noStrip",b)) opts.noStrip=b;
    if(daemonJsonGetBool(reqJson,"dbg",b)) opts.dbg=b;
    if(daemonJsonGetBool(reqJson,"bc",b)) opts.bc2=b;
    if(daemonJsonGetBool(reqJson,"cliPageSet",b)) opts.cliPageSet=b;
    if(daemonJsonGetBool(reqJson,"declInvalidation",b)) opts.declInvalidation=b;
    // Q5 step 1: the per-request registry-sharing flag, forwarded by
    // the client (daemonTryBuild) from the command line. The daemon
    // is long-lived, so the flag is read per request, never from
    // daemon startup state; absent means off (the default).
    if(daemonJsonGetBool(reqJson,"registrySharing",b)) opts.registrySharing=b;
    if(daemonJsonGetInt(reqJson,"pageSize",v)) opts.pageSize=(uint64_t)v;
    if(daemonJsonGetInt(reqJson,"maxParseDepth",v)) opts.maxParseDepth=(uint64_t)v;
    if(daemonJsonGetInt(reqJson,"maxLoweringDepth",v)) opts.maxLoweringDepth=(uint64_t)v;
    if(daemonJsonGetString(reqJson,"out",s)) opts.out=s;
    std::string keyDir;
    daemonJsonGetString(reqJson,"keyDir",keyDir);
    daemonJsonGetStringArray(reqJson,"gcKeep",opts.gcKeep);
    daemonJsonGetStringArray(reqJson,"moduleDirs",opts.moduleDirs);
    opts.cmd="build";
    opts.isRun=false;
    ProjectSpec spec;
    aster_cn::ProjectLanguageConfig langCfg;
    std::string projHash, err;
    try {
        spec=parseProjectFile("aster.proj");
        langCfg=aster_cn::readProjectLanguage("aster.proj");
        projHash=sha256Hex(readFile("aster.proj"));
    } catch(const std::exception& e){
        daemonSendError(clientFd,id,-32000,std::string("daemon: cannot read aster.proj: ")+e.what());
        return true;
    }
    // Q8: a config drift (new aster.proj or different depth caps)
    // resets the memory latches — the refresh below clears the resident
    // state anyway. Without this a refused daemon could never recover
    // for a new, smaller project. An empty previous hash is first
    // contact, not drift: the accept loop may already have latched a
    // transition for this very project, and it must stand.
    if(!st.projHash.empty()&&(st.projHash!=projHash||
       st.parseMaxDepth!=opts.maxParseDepth||st.parseMaxLowering!=opts.maxLoweringDepth)){
        st.registryDegraded=false;
        st.memoryRefused=false;
    }
    // Q8: a refused daemon serves no more builds; the client cold-runs
    // (daemonTryBuild treats any error reply as a cold fallback).
    // Complete/diagnose are unaffected: they refresh parses on demand.
    if(st.memoryRefused){
        daemonSendError(clientFd,id,-32000,"daemon: resident memory limit exceeded ("+std::to_string(st.memRefuseMB)+" MB); refusing to keep state");
        return true;
    }
    if(spec.sources.empty()){
        daemonSendError(clientFd,id,-32000,"daemon: aster.proj lists no sources");
        return true;
    }
    if(!daemonRefreshParses(st,spec,langCfg,opts,projHash,err)){
        daemonLog("build: refresh failed: "+err);
        daemonSendError(clientFd,id,-32000,"daemon: refresh failed: "+err);
        return true;
    }
    // Q8: source-text pre-check — degrade before the worker forks,
    // so an over-limit project never builds a registry blob.
    daemonMemoryCheckSource(st);
    const std::string projectName=daemonProjectName(spec,st.projectDir);
    const std::string target=opts.out.empty()
        ? ("build/"+projectName+(spec.kind=="apk"?".apk":"")) : opts.out;
    // No-change fast path (DESIGN.md §5.1): the .o hashes are in memory, so
    // this costs a stat sweep + one APK hash instead of a full build. The
    // sidecar check is the same one the worker uses, so a stale memory can
    // only miss, never hit wrongly. Verbose per-TU lines are replayed from
    // the last build's stored timings (see the header note). The gate must
    // also cover what the cold TU loop would have seen: any source whose
    // hash moved (even a comment) makes cold recompile that TU, and any dep
    // whose stat moved makes cold re-check it — so the daemon runs the
    // worker in those cases and only fast-paths a genuinely unchanged build.
    if(spec.kind=="apk"&&!opts.noCache&&st.haveLastBuild&&st.lastTarget==target&&
       st.lastSources==spec.sources&&daemonOptsKey(opts)==st.lastOptsKey&&
       daemonSourcesUnchanged(st)&&daemonDepsStatMatch(st)&&
       daemonObjStatsMatch(st)&&
       (!opts.declInvalidation||daemonDeclIndexUsable())){
        std::string fp;
        if(daemonComputeFingerprint(spec,opts,st,target,projectName,keyDir,fp)){
            const auto fpT0=std::chrono::steady_clock::now();
            if(apkFastPathHit("build/.cache/last-apk.json",target,fp)){
                if(opts.verbose){
                    // The cold build prints this line from the decl
                    // computation before the TU loop; the gate above
                    // guarantees a genuinely unchanged build, so the
                    // dirty set is empty by construction and the line is
                    // exactly this. Replay it, or the daemon's verbose
                    // output differs from cold by one line.
                    if(opts.declInvalidation)
                        daemonSendProgress(clientFd,"stdout","aster: verbose: decl-invalidation: 0 decls changed (0 signature), 0 of "+std::to_string(spec.sources.size())+" TUs dirty",true);
                    for(size_t i=0;i<spec.sources.size();++i){
                        const long long ms=i<st.lastTuMs.size()?st.lastTuMs[i]:0;
                        daemonSendProgress(clientFd,"stdout","aster: verbose: reused "+spec.sources[i]+" in "+std::to_string(ms)+" ms",true);
                    }
                    daemonSendProgress(clientFd,"stdout","aster: verbose: fast-path: reused "+target+" (fingerprint match) in "+std::to_string(msSince(fpT0))+" ms",true);
                }
                // The fast path ran no TU work: nothing was compiled and
                // every source was reused by this run (the stored counts
                // describe the last *real* build, not this one).
                daemonSendProgress(clientFd,"stdout","Aster v"+std::string(kVersion)+": built bilingual project "+target+" (0 compiled, "+std::to_string(spec.sources.size())+" reused)",true);
                daemonSendResult(clientFd,id,"{\"exitCode\":0,\"fastPath\":true,\"viaDaemon\":true}");
                daemonLog("build: fast-path hit "+target);
                st.lastActivity=std::chrono::steady_clock::now();
                return true;
            }
        }
    }
    // Q5 (b): restore the previous worker's registry into this process's
    // tables before forking, so the worker inherits it and skips its own
    // front build when the program key matches. The no-change fast path
    // above already returned, so this never runs for a no-change request.
    // A failed restore drops the cache and wipes the tables: the worker
    // then rebuilds the front exactly as before.
    if(opts.registrySharing&&!st.registryDegraded&&!st.cachedRegistryBlob.empty()&&
       !st.cachedRegistryKey.empty()){
        if(!cnRegistryDeserialize(st.cachedRegistryBlob,st.cachedRegistryKey)){
            st.cachedRegistryKey.clear();
            st.cachedRegistryBlob.clear();
            g_cnSharedRegistry=CnSharedRegistry{};
            cnRegistryClearAllTables();
        }
    }
    DaemonWorkerOutcome outcome;
    const int wr=daemonRunBuildWorker(clientFd,listenFd,st,spec,langCfg,opts,keyDir,outcome);
    st.lastActivity=std::chrono::steady_clock::now();
    if(wr==1) return false;  // client went away; the worker was killed
    if(wr!=0){
        daemonSendError(clientFd,id,-32000,"daemon: cannot start build worker");
        return true;
    }
    if(outcome.signaled){
        daemonLog("build: worker died");
        daemonSendError(clientFd,id,-32001,"daemon: build worker died");
        return true;
    }
    // Q5 (b): keep the worker's front for the next request with the same
    // program key. Independent of the fast-path recording below: the blob
    // is keyed by program content, not by target. Only on success.
    if(outcome.exitCode==0&&outcome.haveRegistry&&!st.registryDegraded){
        st.cachedRegistryKey=outcome.registryKey;
        st.cachedRegistryBlob=outcome.registryBlob;
    }
    if(outcome.exitCode==0&&outcome.haveReport&&!outcome.report.fingerprint.empty()&&
       outcome.report.target==target){
        // Record the build's identity for the next no-change request. The
        // .o hashes come from the worker's report (no re-read); the .meta
        // files are small and are re-hashed here.
        st.objInputs=outcome.report.objInputs;
        st.lastTuMs=outcome.report.tuMs;
        st.lastObjPaths=outcome.report.objPaths;
        st.lastSources=spec.sources;
        st.lastOptsKey=daemonOptsKey(opts);
        st.lastTarget=outcome.report.target;
        st.lastCompiled=outcome.report.compiled;
        st.lastReused=outcome.report.reused;
        st.lastObjStats.clear();
        bool statsOk=true;
        for(size_t i=0;i<outcome.report.objPaths.size();++i){
            const std::string& objPath=outcome.report.objPaths[i];
            if(objPath.empty()) continue;
            uint64_t size=0;
            int64_t ms=0, mn=0;
            if(!daemonStatFile(objPath,size,ms,mn)){ statsOk=false; break; }
            DaemonObjStat rec;
            rec.path=objPath;
            rec.size=size; rec.mtimeSec=ms; rec.mtimeNsec=mn;
            rec.sha256=i<outcome.report.objInputs.size()?outcome.report.objInputs[i].second:std::string();
            if(rec.sha256.size()!=64){ statsOk=false; break; }
            st.lastObjStats.push_back(rec);
            std::string metaPath=objPath;
            if(metaPath.size()>2&&metaPath.compare(metaPath.size()-2,2,".o")==0)
                metaPath.replace(metaPath.size()-2,2,".meta");
            else
                metaPath+=".meta";
            if(!daemonStatFile(metaPath,size,ms,mn)){ statsOk=false; break; }
            std::string metaBytes;
            try { metaBytes=readFile(metaPath); } catch(const std::exception&){ statsOk=false; break; }
            DaemonObjStat mrec;
            mrec.path=metaPath;
            mrec.size=size; mrec.mtimeSec=ms; mrec.mtimeNsec=mn;
            mrec.sha256=sha256Hex(metaBytes);
            st.lastObjStats.push_back(mrec);
        }
        if(statsOk){
            st.lastSourceHashes.clear();
            for(const auto& m : st.metas) st.lastSourceHashes.push_back(m.sha256);
            if(!daemonCollectDeps(outcome.report.objPaths,st.projectDir,st.lastDeps))
                statsOk=false;
        }
        st.haveLastBuild=statsOk&&!st.lastObjStats.empty();
    }
    // Q8: check the resident budget before reporting success, so the
    // state a status query sees afterwards is final.
    daemonMemoryCheckRss(st);
    daemonSendResult(clientFd,id,"{\"exitCode\":"+std::to_string(outcome.exitCode)+",\"fastPath\":false,\"viaDaemon\":true}");
    daemonLog("build: exit "+std::to_string(outcome.exitCode));
    return true;
}

// ---- Complete request (daemon side, Phase 3, DESIGN.md §6.2) ----
// Answered in the parent process, never forked: completion is a read-only
// query over the resident parses, and a fork's 1-2 ms would eat the whole
// ~1 ms lookup budget. Any failure is answered with an error and the client
// cold-runs `aster complete` (same bytes: the cold path is the same function
// over disk parses). The current file is parsed here from the client's text
// (unsaved stdin text when --stdin was given); every other file comes from
// the resident table, with a disk-parse fallback inside
// cmpCompleteWithCursor. The parent never touches the g_* global tables:
// cmpCompleteWithCursor only reads the merged state it is handed.
static bool daemonHandleComplete(int clientFd, long long id, DaemonState& st,
                                 const std::string& reqJson) {
    ++st.requests;
    ++st.completeRequests;
    ++st.sinceFullHash;
    st.lastActivity=std::chrono::steady_clock::now();
    std::string s;
    bool b=false;
    if(daemonJsonGetString(reqJson,"project",s)&&daemonCanonicalDir(s)!=st.projectDir){
        daemonSendError(clientFd,id,-32002,"daemon: this service serves a different project ("+st.projectDir+")");
        return true;
    }
    std::string fileArg, text, manifestPath, format="json";
    long long cursorLine=0, cursorCol=0;
    bool zh=true;
    if(!daemonJsonGetString(reqJson,"file",fileArg)||
       !daemonJsonGetString(reqJson,"text",text)||
       !daemonJsonGetString(reqJson,"manifest",manifestPath)||
       !daemonJsonGetInt(reqJson,"cursorLine",cursorLine)||
       !daemonJsonGetInt(reqJson,"cursorCol",cursorCol)){
        daemonSendError(clientFd,id,-32000,"daemon: complete request is missing fields");
        return true;
    }
    daemonJsonGetString(reqJson,"format",format);
    if(daemonJsonGetBool(reqJson,"zh",b)) zh=b;
    if(format!="json"&&format!="text"){
        daemonSendError(clientFd,id,-32000,"daemon: complete: bad format");
        return true;
    }
    PkgManifest manifest;
    ProjectSpec spec;
    aster_cn::ProjectLanguageConfig langCfg;
    std::string projHash;
    try {
        manifest=pkgManifestFromJson(
            PkgJsonParser(readFile(manifestPath),manifestPath).parse(),manifestPath);
        spec=parseProjectFile("aster.proj");
        langCfg=aster_cn::readProjectLanguage("aster.proj");
        projHash=sha256Hex(readFile("aster.proj"));
    } catch(const std::exception& e){
        daemonSendError(clientFd,id,-32000,
            std::string("daemon: complete: cannot read project inputs: ")+e.what());
        return true;
    }
    if(spec.sources.empty()){
        daemonSendError(clientFd,id,-32000,"daemon: aster.proj lists no sources");
        return true;
    }
    BilingualBuildOpts opts;
    opts.maxParseDepth=st.parseMaxDepth;
    opts.maxLoweringDepth=st.parseMaxLowering;
    std::string err;
    const auto refreshT0=std::chrono::steady_clock::now();
    daemonRefreshPackages(st,projHash,fileArg,langCfg);
    if(!daemonRefreshParses(st,spec,langCfg,opts,projHash,err)){
        daemonLog("complete: refresh failed: "+err);
        daemonSendError(clientFd,id,-32000,"daemon: refresh failed: "+err);
        return true;
    }
    const long long refreshUs=usSince(refreshT0);
    std::map<std::string, const aster_cn::Program*> resident;
    for(size_t i=0;i<spec.sources.size()&&i<st.progs.size();++i)
        resident[cnCanonicalPath(spec.sources[i])]=&st.progs[i];
    std::string outText;
    CmpTiming timing;
    const int rc=cmpCompleteWithCursor(manifest,zh,format,
                                       st.projectDir+"/aster.proj",langCfg,
                                       fileArg,text,cursorLine,cursorCol,
                                       &resident,&st.pkgCache,&outText,&timing);
    if(rc!=0){
        daemonSendError(clientFd,id,-32000,"daemon: complete failed");
        return true;
    }
    std::ostringstream r;
    r<<"{\"exitCode\":0,\"output\":"<<daemonJsonString(outText)
     <<",\"parseUs\":"<<timing.parseUs
     <<",\"lookupUs\":"<<timing.lookupUs
     <<",\"totalUs\":"<<timing.totalUs
     <<",\"refreshUs\":"<<refreshUs
     <<",\"viaDaemon\":true}";
    daemonSendResult(clientFd,id,r.str());
    daemonLog("complete: "+fileArg+" @"+std::to_string(cursorLine)+":"+std::to_string(cursorCol)+
              " lookup "+std::to_string(timing.lookupUs)+" us parse "+std::to_string(timing.parseUs)+
              " us refresh "+std::to_string(refreshUs)+" us");
    st.lastActivity=std::chrono::steady_clock::now();
    return true;
}

// ---- Diagnose request (daemon side, Phase 3, DESIGN.md §6.3) ----
// Unlike complete, diagnose forks a worker (DESIGN.md §6.2): it runs the
// build's front half, which moves the g_* global tables. The worker runs
// runBilingualProjectBuild with diagnoseOnly over the daemon's resident
// parses and stops after the TU loop — no link, packaging or signing —
// framing its single structured diagnostic as a `diag {...}` payload line.
// Any worker failure without a diagnostic is answered with an error and
// the client cold-runs `aster diagnose` (same bytes).
static bool daemonHandleDiagnose(int clientFd, long long id, int listenFd, DaemonState& st,
                                 const std::string& reqJson) {
    ++st.requests;
    ++st.diagnoseRequests;
    ++st.sinceFullHash;
    st.lastActivity=std::chrono::steady_clock::now();
    std::string s;
    bool b=false;
    if(daemonJsonGetString(reqJson,"project",s)&&daemonCanonicalDir(s)!=st.projectDir){
        daemonSendError(clientFd,id,-32002,"daemon: this service serves a different project ("+st.projectDir+")");
        return true;
    }
    bool decl=true;
    if(daemonJsonGetBool(reqJson,"declInvalidation",b)) decl=b;
    std::string format="json";
    daemonJsonGetString(reqJson,"format",format);
    if(format!="json"&&format!="text"){
        daemonSendError(clientFd,id,-32000,"daemon: diagnose: bad format");
        return true;
    }
    ProjectSpec spec;
    aster_cn::ProjectLanguageConfig langCfg;
    std::string projHash;
    try {
        spec=parseProjectFile("aster.proj");
        langCfg=aster_cn::readProjectLanguage("aster.proj");
        projHash=sha256Hex(readFile("aster.proj"));
    } catch(const std::exception& e){
        daemonSendError(clientFd,id,-32000,std::string("daemon: cannot read aster.proj: ")+e.what());
        return true;
    }
    if(spec.sources.empty()){
        daemonSendError(clientFd,id,-32000,"daemon: aster.proj lists no sources");
        return true;
    }
    BilingualBuildOpts opts;
    opts.cmd="diagnose";
    opts.diagnoseOnly=true;
    opts.jobsCount=1;
    opts.declInvalidation=decl;
    opts.maxParseDepth=st.parseMaxDepth;
    opts.maxLoweringDepth=st.parseMaxLowering;
    std::string err;
    const auto refreshT0=std::chrono::steady_clock::now();
    if(!daemonRefreshParses(st,spec,langCfg,opts,projHash,err)){
        daemonLog("diagnose: refresh failed: "+err);
        daemonSendError(clientFd,id,-32000,"daemon: refresh failed: "+err);
        return true;
    }
    const long long refreshUs=usSince(refreshT0);
    const auto workerT0=std::chrono::steady_clock::now();
    DaemonWorkerOutcome outcome;
    const int wr=daemonRunBuildWorker(clientFd,listenFd,st,spec,langCfg,opts,std::string(),outcome,true);
    const long long workerUs=usSince(workerT0);
    st.lastActivity=std::chrono::steady_clock::now();
    if(wr==1) return false;  // client went away; the worker was killed
    if(wr!=0){
        daemonSendError(clientFd,id,-32000,"daemon: cannot start diagnose worker");
        return true;
    }
    if(outcome.signaled){
        daemonLog("diagnose: worker died");
        daemonSendError(clientFd,id,-32001,"daemon: diagnose worker died");
        return true;
    }
    if(outcome.exitCode==1&&!outcome.haveDiag){
        daemonLog("diagnose: worker failed without a diagnostic");
        daemonSendError(clientFd,id,-32000,"daemon: diagnose worker failed without a diagnostic");
        return true;
    }
    const std::string outText = format=="json" ? diagListJson(outcome.diags)
                                               : diagListText(outcome.diags);
    std::ostringstream r;
    r<<"{\"exitCode\":"<<outcome.exitCode<<",\"output\":"<<daemonJsonString(outText)
     <<",\"refreshUs\":"<<refreshUs
     <<",\"workerUs\":"<<workerUs
     <<",\"viaDaemon\":true}";
    daemonSendResult(clientFd,id,r.str());
    daemonLog("diagnose: exit "+std::to_string(outcome.exitCode)+
              " diags "+std::to_string(outcome.diags.size())+
              " refresh "+std::to_string(refreshUs)+" us worker "+std::to_string(workerUs)+" us");
    st.lastActivity=std::chrono::steady_clock::now();
    return true;
}

// ---- One connection: hello + one method call ----
static bool daemonHandleConnection(int fd, DaemonState& st, int listenFd){
    DaemonLineReader reader;
    reader.fd=fd;
    std::string line;
    if(reader.readLine(line,10000)!=1) return false;
    std::string method;
    long long id=0, proto=0;
    std::string bin, project;
    daemonJsonGetString(line,"method",method);
    daemonJsonGetInt(line,"id",id);
    daemonJsonGetInt(line,"protocol",proto);
    daemonJsonGetString(line,"bin",bin);
    daemonJsonGetString(line,"project",project);
    // DESIGN.md §2.3: the first message carries protocol version 1 and the
    // binary hash; anything else closes the connection (the client then
    // cold-runs — no error text is owed to a stale client).
    if(method!="hello"||proto!=1||bin.empty()||bin!=st.binIdentity||
       (!project.empty()&&daemonCanonicalDir(project)!=st.projectDir)){
        return false;
    }
    daemonSendResult(fd,id,"{\"protocol\":1,\"pid\":"+std::to_string((long long)::getpid())+",\"project\":"+daemonJsonString(st.projectDir)+"}");
    if(reader.readLine(line,10000)!=1) return false;
    daemonJsonGetString(line,"method",method);
    daemonJsonGetInt(line,"id",id);
    if(method=="ping"){
        const auto up=std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now()-st.startedAt).count();
        daemonSendResult(fd,id,"{\"status\":\"ok\",\"pid\":"+std::to_string((long long)::getpid())+
            ",\"requests\":"+std::to_string(st.requests)+
            ",\"cachedFiles\":"+std::to_string(st.progs.size())+
            ",\"uptimeSec\":"+std::to_string(up)+"}");
        return false;
    }
    if(method=="stats"){
        const auto now=std::chrono::steady_clock::now();
        const auto up=std::chrono::duration_cast<std::chrono::seconds>(now-st.startedAt).count();
        const auto idle=std::chrono::duration_cast<std::chrono::seconds>(now-st.lastActivity).count();
        daemonSendResult(fd,id,"{\"pid\":"+std::to_string((long long)::getpid())+
            ",\"project\":"+daemonJsonString(st.projectDir)+
            ",\"requests\":"+std::to_string(st.requests)+
            ",\"completeRequests\":"+std::to_string(st.completeRequests)+
            ",\"diagnoseRequests\":"+std::to_string(st.diagnoseRequests)+
            ",\"cachedFiles\":"+std::to_string(st.progs.size())+
            ",\"haveLastBuild\":"+(st.haveLastBuild?"true":"false")+
            // Q8: resident-memory budget state.
            ",\"residentKb\":"+std::to_string(st.residentKb)+
            ",\"memoryState\":\""+std::string(st.memoryRefused?"refused":(st.registryDegraded?"degraded":"normal"))+"\""+
            ",\"memoryDegrades\":"+std::to_string(st.memoryDegrades)+
            ",\"memoryRefusals\":"+std::to_string(st.memoryRefusals)+
            ",\"lastCompiled\":"+std::to_string(st.lastCompiled)+
            ",\"lastReused\":"+std::to_string(st.lastReused)+
            ",\"uptimeSec\":"+std::to_string(up)+
            ",\"idleSec\":"+std::to_string(idle)+"}");
        return false;
    }
    if(method=="shutdown"){
        daemonSendResult(fd,id,"{\"status\":\"shutting down\"}");
        return true;
    }
    if(method=="build"){
        daemonHandleBuild(fd,id,listenFd,st,line);
        return false;
    }
    if(method=="complete"){
        daemonHandleComplete(fd,id,st,line);
        return false;
    }
    if(method=="diagnose"){
        daemonHandleDiagnose(fd,id,listenFd,st,line);
        return false;
    }
    daemonSendError(fd,id,-32601,"daemon: unknown method "+method);
    return false;
}

// ---- `aster serve` ----
static int daemonServeMain(const std::string& projectDirOpt, const std::string& socketDirOpt, bool detached){
    const std::string projectDir=daemonCanonicalDir(projectDirOpt);
    if(!dirExists(projectDir)){
        std::cerr<<"aster serve: project directory does not exist: "<<projectDirOpt<<"\n";
        return 2;
    }
    if(!fileExists(projectDir+"/aster.proj")){
        std::cerr<<"aster serve: no aster.proj in "<<projectDir<<"\n";
        return 2;
    }
    const std::string socketDir=daemonSocketDir(projectDir,socketDirOpt);
    if(socketDir.empty()){
        std::cerr<<"aster serve: cannot create socket directory\n";
        return 1;
    }
    const std::string socketPath=daemonSocketPath(socketDir,projectDir);
    const std::string lockPath=daemonLockPath(socketPath);
    if(daemonPathExists(socketPath)){
        int probeFd=-1;
        if(daemonConnect(socketPath,probeFd)){
            ::close(probeFd);
            std::cerr<<"aster serve: a service is already running for "<<projectDir<<" ("<<socketPath<<")\n";
            return 1;
        }
        DaemonLockInfo old;
        if(daemonReadLock(lockPath,old)&&daemonPidAlive(old.pid)){
            std::cerr<<"aster serve: socket "<<socketPath<<" is unresponsive but pid "<<old.pid
                     <<" is alive; run `aster serve stop` first\n";
            return 1;
        }
        std::remove(socketPath.c_str());
        std::remove(lockPath.c_str());
    }
    const int listenFd=::socket(AF_UNIX,SOCK_STREAM,0);
    if(listenFd<0){
        std::cerr<<"aster serve: cannot create socket: "<<std::strerror(errno)<<"\n";
        return 1;
    }
    struct sockaddr_un addr;
    std::memset(&addr,0,sizeof addr);
    addr.sun_family=AF_UNIX;
    if(socketPath.size()>=sizeof(addr.sun_path)){
        std::cerr<<"aster serve: socket path too long: "<<socketPath<<"\n";
        return 1;
    }
    std::strncpy(addr.sun_path,socketPath.c_str(),sizeof(addr.sun_path)-1);
    if(::bind(listenFd,(struct sockaddr*)&addr,sizeof addr)!=0){
        std::cerr<<"aster serve: cannot bind "<<socketPath<<": "<<std::strerror(errno)<<"\n";
        ::close(listenFd);
        return 1;
    }
    if(::listen(listenFd,16)!=0){
        std::cerr<<"aster serve: cannot listen on "<<socketPath<<": "<<std::strerror(errno)<<"\n";
        ::close(listenFd);
        return 1;
    }
    DaemonLockInfo info;
    info.pid=(long)::getpid();
    info.binIdentity=daemonBinaryIdentity();
    info.binSha=daemonBinarySha256();
    info.started=(long long)std::time(nullptr);
    info.project=projectDir;
    daemonWriteLock(lockPath,info);
    std::signal(SIGPIPE,SIG_IGN);
    std::signal(SIGTERM,daemonOnSignal);
    std::signal(SIGINT,daemonOnSignal);
    if(::chdir(projectDir.c_str())!=0){
        std::cerr<<"aster serve: cannot enter "<<projectDir<<"\n";
        ::close(listenFd);
        return 1;
    }
    DaemonState st;
    st.projectDir=projectDir;
    st.binIdentity=info.binIdentity;
    // Q8: read the test-only memory thresholds once, at startup.
    daemonMemLimitsFromEnv(st);
    g_maxParseDepth=256;
    g_maxLoweringDepth=2048;
    aster_cn::setMaxNestingDepth(256);
    daemonLog("listening on "+socketPath+" (pid "+std::to_string(info.pid)+", project "+projectDir+")");
    auto lastBinCheck=std::chrono::steady_clock::now();
    bool shutdown=false;
    while(!shutdown&&!g_daemonStopFlag){
        struct pollfd pfd;
        pfd.fd=listenFd; pfd.events=POLLIN; pfd.revents=0;
        const int pr=::poll(&pfd,1,1000);
        if(pr<0){
            if(errno==EINTR) continue;
            break;
        }
        if(pr>0&&(pfd.revents&POLLIN)){
            const int cfd=::accept(listenFd,nullptr,nullptr);
            if(cfd>=0){
                st.lastActivity=std::chrono::steady_clock::now();
                if(daemonHandleConnection(cfd,st,listenFd)) shutdown=true;
                ::close(cfd);
            }
        }
        // Lifecycle checks, once a second (DESIGN.md §2.2). The parent-death
        // check only applies to a directly launched daemon: a detached one
        // (client auto-launch) is already reparented to init, so it relies
        // on the idle timeout instead.
        if(!detached&&::getppid()==1){
            daemonLog("parent process is gone (getppid()==1); exiting");
            break;
        }
        const auto now=std::chrono::steady_clock::now();
        if(std::chrono::duration_cast<std::chrono::seconds>(now-st.lastActivity).count()>=600){
            daemonLog("idle for 10 minutes; exiting");
            break;
        }
        // Q8: resident-budget backstop — covers growth the build
        // handler's synchronous check does not see (failed builds).
        daemonMemoryCheckRss(st);
        if(std::chrono::duration_cast<std::chrono::seconds>(now-lastBinCheck).count()>=60){
            lastBinCheck=now;
            if(daemonBinaryIdentity()!=st.binIdentity){
                daemonLog("aster binary changed; exiting");
                break;
            }
        }
    }
    ::close(listenFd);
    std::remove(socketPath.c_str());
    std::remove(lockPath.c_str());
    daemonLog("stopped");
    return 0;
}

// ---- Client side: launch, ensure, build ----
// Detached launch: double fork + setsid, stdio to the daemon log file.
static bool daemonLaunch(const std::string& projectDir, const std::string& socketDir, const std::string& logPath){
    const std::string exe=daemonExePath();
    if(exe.empty()) return false;
    const pid_t pid=::fork();
    if(pid<0) return false;
    if(pid==0){
        ::setsid();
        const pid_t pid2=::fork();
        if(pid2<0) ::_exit(127);
        if(pid2>0) ::_exit(0);
        const int devNull=::open("/dev/null",O_RDONLY);
        if(devNull>=0) ::dup2(devNull,STDIN_FILENO);
        const int logFd=::open(logPath.c_str(),O_WRONLY|O_CREAT|O_APPEND,0644);
        if(logFd>=0){ ::dup2(logFd,STDOUT_FILENO); ::dup2(logFd,STDERR_FILENO); }
        ::execl(exe.c_str(),exe.c_str(),"serve","--project",projectDir.c_str(),
                "--socket-dir",socketDir.c_str(),"--detached",nullptr);
        ::_exit(127);
    }
    int st=0;
    ::waitpid(pid,&st,0);
    return true;
}
// Make sure a daemon for this project is up. True when the socket is
// connectable afterwards. A live lock with a different binary hash kills
// the old service first (DESIGN.md §2.2); a lock younger than 30 s with a
// live pid is a daemon still starting — this request cold-runs instead of
// waiting on it.
static bool daemonEnsure(const std::string& projectDir, const std::string& socketDir,
                         const std::string& socketPath, const std::string& lockPath,
                         const std::string& myBinIdentity, std::string& whyNot){
    int fd=-1;
    DaemonLockInfo lock;
    const bool haveLock=daemonReadLock(lockPath,lock);
    const long long now=(long long)std::time(nullptr);
    auto killStale=[&](){
        ::kill((pid_t)lock.pid,SIGTERM);
        for(int i=0;i<20;++i){ if(!daemonPidAlive(lock.pid)) break; ::usleep(100000); }
        if(daemonPidAlive(lock.pid)) ::kill((pid_t)lock.pid,SIGKILL);
        ::usleep(200000);
        std::remove(socketPath.c_str());
        std::remove(lockPath.c_str());
    };
    // The binary check must run before the "socket answers" fast path: a
    // connect alone proves nothing about which binary is listening, and
    // without this the hello mismatch below would only ever cold-run while
    // the stale daemon kept its socket forever (found by the lifecycle
    // probe, 2026-11-27: a rebuilt binary never replaced the old service).
    if(haveLock&&daemonPidAlive(lock.pid)&&
       !lock.binIdentity.empty()&&lock.binIdentity!=myBinIdentity){
        killStale();
    } else if(daemonConnect(socketPath,fd)){ ::close(fd); return true; }
    if(haveLock&&daemonPidAlive(lock.pid)){
        if(!lock.binIdentity.empty()&&lock.binIdentity!=myBinIdentity){
            killStale();
        } else if(now-lock.started<30){
            for(int i=0;i<20;++i){
                if(daemonConnect(socketPath,fd)){ ::close(fd); return true; }
                ::usleep(100000);
            }
            whyNot="daemon is starting";
            return false;
        } else {
            killStale();
        }
    } else if(haveLock){
        std::remove(socketPath.c_str());
        std::remove(lockPath.c_str());
    }
    if(!daemonLaunch(projectDir,socketDir,daemonLogPath(socketPath))){
        whyNot="cannot launch daemon";
        return false;
    }
    for(int i=0;i<50;++i){
        if(daemonConnect(socketPath,fd)){ ::close(fd); return true; }
        ::usleep(100000);
    }
    whyNot="daemon did not come up";
    return false;
}
// Try one build through the daemon. Returns the build's exit code when the
// daemon handled it, or -1 to cold-run. Any failure at all fails closed;
// `warn` names it for the --verbose fallback warning.
static int daemonTryBuild(const BilingualBuildOpts& opts, const std::string& projectDir,
                          const std::string& socketDirOpt, const std::string& keyDir,
                          std::string& warn){
    const std::string socketDir=daemonSocketDir(projectDir,socketDirOpt);
    if(socketDir.empty()){ warn="cannot create socket directory"; return -1; }
    const std::string socketPath=daemonSocketPath(socketDir,projectDir);
    const std::string lockPath=daemonLockPath(socketPath);
    const std::string myBinIdentity=daemonBinaryIdentity();
    if(myBinIdentity.empty()){ warn="cannot identify own binary"; return -1; }
    std::string whyNot;
    if(!daemonEnsure(projectDir,socketDir,socketPath,lockPath,myBinIdentity,whyNot)){ warn=whyNot; return -1; }
    int fd=-1;
    if(!daemonConnect(socketPath,fd)){ warn="cannot connect to daemon"; return -1; }
    DaemonLineReader reader;
    reader.fd=fd;
    const std::string hello="{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"hello\",\"params\":{\"protocol\":1,\"bin\":"+daemonJsonString(myBinIdentity)+",\"project\":"+daemonJsonString(projectDir)+"}}\n";
    if(!daemonWriteAll(fd,hello)){ ::close(fd); warn="cannot write hello"; return -1; }
    std::string line;
    if(reader.readLine(line,5000)!=1){ ::close(fd); warn="no hello reply"; return -1; }
    long long proto=0;
    if(!daemonJsonGetInt(line,"protocol",proto)||proto!=1||line.find("\"result\"")==std::string::npos){
        ::close(fd); warn="protocol mismatch"; return -1;
    }
    std::ostringstream p;
    p<<"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"build\",\"params\":{";
    p<<"\"project\":"+daemonJsonString(projectDir);
    p<<",\"jobs\":"+std::to_string(opts.jobsCount);
    p<<",\"verbose\":"<<(opts.verbose?"true":"false");
    p<<",\"noCache\":"<<(opts.noCache?"true":"false");
    p<<",\"noGcSections\":"<<(opts.noGcSections?"true":"false");
    p<<",\"noStrip\":"<<(opts.noStrip?"true":"false");
    p<<",\"dbg\":"<<(opts.dbg?"true":"false");
    p<<",\"bc\":"<<(opts.bc2?"true":"false");
    p<<",\"cliPageSet\":"<<(opts.cliPageSet?"true":"false");
    p<<",\"pageSize\":"+std::to_string(opts.pageSize);
    p<<",\"declInvalidation\":"<<(opts.declInvalidation?"true":"false");
    p<<",\"registrySharing\":"<<(opts.registrySharing?"true":"false");
    p<<",\"maxParseDepth\":"+std::to_string(opts.maxParseDepth);
    p<<",\"maxLoweringDepth\":"+std::to_string(opts.maxLoweringDepth);
    p<<",\"out\":"+daemonJsonString(opts.out);
    p<<",\"keyDir\":"+daemonJsonString(keyDir);
    p<<",\"gcKeep\":[";
    for(size_t i=0;i<opts.gcKeep.size();++i){ if(i) p<<","; p<<daemonJsonString(opts.gcKeep[i]); }
    p<<"],\"moduleDirs\":[";
    for(size_t i=0;i<opts.moduleDirs.size();++i){ if(i) p<<","; p<<daemonJsonString(opts.moduleDirs[i]); }
    p<<"]}}\n";
    if(!daemonWriteAll(fd,p.str())){ ::close(fd); warn="cannot write build request"; return -1; }
    // Stream progress lines until the final result. A build has no timeout
    // (DESIGN.md §2.3); a line that takes over 10 minutes to arrive is
    // treated as a dead daemon and the request cold-runs.
    for(;;){
        if(reader.readLine(line,600000)!=1){ ::close(fd); warn="daemon went away mid-build"; return -1; }
        std::string method;
        if(daemonJsonGetString(line,"method",method)&&method=="progress"){
            std::string stream, text;
            bool nl=true;
            daemonJsonGetString(line,"stream",stream);
            daemonJsonGetString(line,"line",text);
            daemonJsonGetBool(line,"nl",nl);
            if(stream=="stderr"){
                std::cerr<<text; if(nl) std::cerr<<"\n";
                std::cerr<<std::flush;
            } else {
                std::cout<<text; if(nl) std::cout<<"\n";
                std::cout<<std::flush;
            }
            continue;
        }
        if(line.find("\"error\"")!=std::string::npos){
            std::string msg;
            daemonJsonGetString(line,"message",msg);
            ::close(fd);
            warn=msg.empty()?"daemon reported an error":msg;
            return -1;
        }
        if(line.find("\"result\"")!=std::string::npos){
            long long ec=-1;
            if(!daemonJsonGetInt(line,"exitCode",ec)){ ::close(fd); warn="malformed daemon result"; return -1; }
            ::close(fd);
            return (int)ec;
        }
        // Unknown line: ignore (forward-compatible).
    }
}
// Try one completion through the daemon. Returns 0 with the completion
// text in `outText` when the daemon answered, or -1 to cold-run. Probe-only:
// unlike daemonTryBuild this never launches a daemon — a completion must
// not spawn a background service for one keystroke; when no service is
// already running for this project the cold path is the right answer.
// DESIGN.md §2.3 gives completion a 5 s timeout.
static int daemonTryComplete(const std::string& projectDir,
                             const std::string& socketDirOpt,
                             const std::string& fileArg, const std::string& fileSrc,
                             long cursorLine, long cursorCol, bool zh,
                             const std::string& format, const std::string& manifestPath,
                             std::string& outText, CmpTiming& timingOut) {
    const std::string socketDir=daemonSocketDir(projectDir,socketDirOpt,false);
    if(socketDir.empty()) return -1;
    const std::string socketPath=daemonSocketPath(socketDir,projectDir);
    const std::string myBinIdentity=daemonBinaryIdentity();
    if(myBinIdentity.empty()) return -1;
    int fd=-1;
    if(!daemonConnect(socketPath,fd)) return -1;  // no service: cold-run
    DaemonLineReader reader;
    reader.fd=fd;
    const std::string hello="{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"hello\",\"params\":{\"protocol\":1,\"bin\":"+daemonJsonString(myBinIdentity)+",\"project\":"+daemonJsonString(projectDir)+"}}\n";
    if(!daemonWriteAll(fd,hello)){ ::close(fd); return -1; }
    std::string line;
    if(reader.readLine(line,5000)!=1){ ::close(fd); return -1; }
    long long proto=0;
    if(!daemonJsonGetInt(line,"protocol",proto)||proto!=1||line.find("\"result\"")==std::string::npos){
        ::close(fd); return -1;
    }
    std::ostringstream p;
    p<<"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"complete\",\"params\":{";
    p<<"\"project\":"<<daemonJsonString(projectDir);
    p<<",\"file\":"<<daemonJsonString(fileArg);
    p<<",\"cursorLine\":"<<cursorLine;
    p<<",\"cursorCol\":"<<cursorCol;
    p<<",\"text\":"<<daemonJsonString(fileSrc);
    p<<",\"zh\":"<<(zh?"true":"false");
    p<<",\"format\":"<<daemonJsonString(format);
    p<<",\"manifest\":"<<daemonJsonString(manifestPath);
    p<<"}}\n";
    if(!daemonWriteAll(fd,p.str())){ ::close(fd); return -1; }
    if(reader.readLine(line,5000)!=1){ ::close(fd); return -1; }
    if(line.find("\"error\"")!=std::string::npos){ ::close(fd); return -1; }
    if(line.find("\"result\"")==std::string::npos){ ::close(fd); return -1; }
    std::string output;
    if(!daemonJsonGetString(line,"output",output)){ ::close(fd); return -1; }
    long long v=0;
    if(daemonJsonGetInt(line,"parseUs",v)) timingOut.parseUs=v;
    if(daemonJsonGetInt(line,"lookupUs",v)) timingOut.lookupUs=v;
    if(daemonJsonGetInt(line,"totalUs",v)) timingOut.totalUs=v;
    ::close(fd);
    outText=output;
    return 0;
}
// Try one diagnose through the daemon. Returns 0 with the rendered output
// in `outText` and the diagnose exit code in `exitCodeOut` when the daemon
// answered, or -1 to cold-run. Probe-only like daemonTryComplete: this
// never launches a daemon. DESIGN.md §2.3 gives diagnose a 30 s timeout.
static int daemonTryDiagnose(const std::string& projectDir,
                             const std::string& socketDirOpt,
                             bool declInvalidation, const std::string& format,
                             std::string& outText, int& exitCodeOut) {
    const std::string socketDir=daemonSocketDir(projectDir,socketDirOpt,false);
    if(socketDir.empty()) return -1;
    const std::string socketPath=daemonSocketPath(socketDir,projectDir);
    const std::string myBinIdentity=daemonBinaryIdentity();
    if(myBinIdentity.empty()) return -1;
    int fd=-1;
    if(!daemonConnect(socketPath,fd)) return -1;  // no service: cold-run
    DaemonLineReader reader;
    reader.fd=fd;
    const std::string hello="{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"hello\",\"params\":{\"protocol\":1,\"bin\":"+daemonJsonString(myBinIdentity)+",\"project\":"+daemonJsonString(projectDir)+"}}\n";
    if(!daemonWriteAll(fd,hello)){ ::close(fd); return -1; }
    std::string line;
    if(reader.readLine(line,5000)!=1){ ::close(fd); return -1; }
    long long proto=0;
    if(!daemonJsonGetInt(line,"protocol",proto)||proto!=1||line.find("\"result\"")==std::string::npos){
        ::close(fd); return -1;
    }
    std::ostringstream p;
    p<<"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"diagnose\",\"params\":{";
    p<<"\"project\":"<<daemonJsonString(projectDir);
    p<<",\"declInvalidation\":"<<(declInvalidation?"true":"false");
    p<<",\"format\":"<<daemonJsonString(format);
    p<<"}}\n";
    if(!daemonWriteAll(fd,p.str())){ ::close(fd); return -1; }
    if(reader.readLine(line,30000)!=1){ ::close(fd); return -1; }
    if(line.find("\"error\"")!=std::string::npos){ ::close(fd); return -1; }
    if(line.find("\"result\"")==std::string::npos){ ::close(fd); return -1; }
    std::string output;
    long long ec=-1;
    if(!daemonJsonGetString(line,"output",output)){ ::close(fd); return -1; }
    if(!daemonJsonGetInt(line,"exitCode",ec)){ ::close(fd); return -1; }
    ::close(fd);
    outText=output;
    exitCodeOut=(int)ec;
    return 0;
}
// One-shot request (hello + one method) for `serve stop` / `serve status`.
static bool daemonOneShot(const std::string& socketPath, const std::string& myBinIdentity,
                          const std::string& method, std::string& replyOut){
    int fd=-1;
    if(!daemonConnect(socketPath,fd)) return false;
    DaemonLineReader reader;
    reader.fd=fd;
    const std::string hello="{\"jsonrpc\":\"2.0\",\"id\":0,\"method\":\"hello\",\"params\":{\"protocol\":1,\"bin\":"+daemonJsonString(myBinIdentity)+",\"project\":\"\"}}\n";
    if(!daemonWriteAll(fd,hello)){ ::close(fd); return false; }
    std::string line;
    if(reader.readLine(line,5000)!=1){ ::close(fd); return false; }
    long long proto=0;
    if(!daemonJsonGetInt(line,"protocol",proto)||proto!=1||line.find("\"result\"")==std::string::npos){
        ::close(fd); return false;
    }
    const std::string req="{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\""+method+"\",\"params\":{}}\n";
    if(!daemonWriteAll(fd,req)){ ::close(fd); return false; }
    if(reader.readLine(line,5000)!=1){ ::close(fd); return false; }
    replyOut=line;
    ::close(fd);
    return line.find("\"result\"")!=std::string::npos;
}
static int daemonStopCommand(const std::string& projectDir, const std::string& socketDirOpt){
    const std::string socketDir=daemonSocketDir(projectDir,socketDirOpt,false);
    if(socketDir.empty()){
        std::cout<<"aster serve: no service running for "<<projectDir<<"\n";
        return 0;
    }
    const std::string socketPath=daemonSocketPath(socketDir,projectDir);
    const std::string lockPath=daemonLockPath(socketPath);
    std::string reply;
    if(daemonOneShot(socketPath,daemonBinaryIdentity(),"shutdown",reply)){
        for(int i=0;i<20;++i){ if(!daemonPathExists(socketPath)) break; ::usleep(100000); }
        std::cout<<"aster serve: stopped the service for "<<projectDir<<"\n";
        return 0;
    }
    // No live service on the socket: reap a stale lock by pid, then remove
    // the leftovers so the next `serve` starts clean.
    DaemonLockInfo lock;
    if(daemonReadLock(lockPath,lock)&&daemonPidAlive(lock.pid)){
        ::kill((pid_t)lock.pid,SIGTERM);
        for(int i=0;i<20;++i){ if(!daemonPidAlive(lock.pid)) break; ::usleep(100000); }
        if(daemonPidAlive(lock.pid)) ::kill((pid_t)lock.pid,SIGKILL);
    }
    std::remove(socketPath.c_str());
    std::remove(lockPath.c_str());
    std::cout<<"aster serve: no service running for "<<projectDir<<"\n";
    return 0;
}
static int daemonStatusCommand(const std::string& projectDir, const std::string& socketDirOpt){
    const std::string socketDir=daemonSocketDir(projectDir,socketDirOpt,false);
    if(socketDir.empty()){
        std::cout<<"aster serve: no service running for "<<projectDir<<"\n";
        return 1;
    }
    const std::string socketPath=daemonSocketPath(socketDir,projectDir);
    std::string reply;
    if(!daemonOneShot(socketPath,daemonBinaryIdentity(),"stats",reply)){
        std::cout<<"aster serve: no service running for "<<projectDir<<"\n";
        return 1;
    }
    long long pid=0, requests=0, cached=0, uptime=0, idle=0, compiled=0, reused=0;
    long long residentKb=0;
    std::string memState;
    bool haveLast=false;
    daemonJsonGetInt(reply,"pid",pid);
    daemonJsonGetInt(reply,"requests",requests);
    daemonJsonGetInt(reply,"cachedFiles",cached);
    daemonJsonGetInt(reply,"uptimeSec",uptime);
    daemonJsonGetInt(reply,"idleSec",idle);
    daemonJsonGetInt(reply,"lastCompiled",compiled);
    daemonJsonGetInt(reply,"lastReused",reused);
    daemonJsonGetInt(reply,"residentKb",residentKb);
    daemonJsonGetString(reply,"memoryState",memState);
    daemonJsonGetBool(reply,"haveLastBuild",haveLast);
    std::cout<<"aster serve: running (pid "<<pid<<", project "<<projectDir<<")\n"
             <<"  requests: "<<requests<<", cached files: "<<cached
             <<(haveLast?(", last build: "+std::to_string(compiled)+" compiled, "+std::to_string(reused)+" reused"):", no build yet")<<"\n"
             <<"  uptime: "<<uptime<<" s, idle: "<<idle<<" s\n"
             // Q8: only shown when the memory budget has tripped, so
             // the normal-state output is byte-identical to before.
             <<(memState.empty()||memState=="normal"?"":("  memory: "+memState+" (resident "+std::to_string(residentKb)+" KiB)\n"))
             <<"  socket: "<<socketPath<<"\n";
    return 0;
}

// P3 .t lowering commands. lower-t lowers each .t file on its own
// and prints the对照 summary (cross-file references are recorded as
// notes, TD-F-301 class); build-t merges the given .t files, lowers
// once, and runs the existing Sema -> Codegen -> compileProgram ->
// writeObject -> linkObjects/linkSharedObjects pipeline, exactly the
// tail build-elf/build-so use for classic sources.
//
// P6 program-level: lower-t --program, build-t and build-t-apk all
// merge their inputs through mergeTProgramFiles into ONE program and
// lower once, so cross-file class/constant/method references resolve
// to their definitions (per-class sourceFile provenance is kept for
// diagnostics). References to classes outside the program remain
// TD-F-301 notes; @code blocks remain scheme-A placeholders (P7).
static aster::TProgram mergeTProgramFiles(const std::vector<std::string>& files,
                                          const char* cmd){
    aster::TProgram merged;
    for(const auto& file:files){
        if(!aster::tfrontend::isTSourcePath(file))
            throw Error(std::string(cmd)+" input is not a .t file: "+file);
        aster::TProgram program=aster::tfrontend::parseTFile(file);
        if(merged.sourceFile.empty()){
            merged.sourceFile=program.sourceFile;
            merged.packageName=program.packageName;
        }
        for(auto& ann:program.packageAnnotations)
            merged.packageAnnotations.push_back(std::move(ann));
        for(auto& cls:program.classes)merged.classes.push_back(std::move(cls));
    }
    return merged;
}
// External-symbol classes in a lowering result: @code placeholders
// (scheme A, P7), unresolved references to outside the program
// (TD-F-301), lowering runtime primitives with no definition yet
// (__aster_cn_str_order and friends; since P6 batch 2
// __aster_cn_t_array_length and __aster_cn_str_concat have true
// definitions in the lowering and no longer appear here), and
// everything else.
static std::string tExternalClass(const Function& fn){
    if(fn.name.rfind("__aster_cn_t_code_",0)==0)return "code-placeholder";
    if(fn.name.rfind("__aster_cn_t_unresolved_",0)==0)return "unresolved";
    if(fn.name.rfind("__aster_cn_t_",0)==0||
       fn.name.rfind("__aster_cn_str_",0)==0)return "runtime-primitive";
    return "other-external";
}
// P6 explicit placeholder traps: define @code/unresolved externals as
// functions returning the zero value, so a program whose Java bodies
// land in P7 (and whose later-batch references are not yet migrated)
// can link and run its pure-.t paths. This is registration, not
// implementation: every trapped symbol is printed by the caller, the
// symbol names stay greppable in the output, and without the opt-in
// flag builds stay fail-closed. Other externals are never trapped.
static std::vector<std::string> trapTPlaceholderExternals(
        std::vector<Function>& functions){
    std::vector<std::string> trapped;
    for(auto& fn:functions){
        if(!fn.external)continue;
        std::string cls=tExternalClass(fn);
        if(cls=="other-external")continue;
        // Carrier primitives are supplied by the APK bootstrap, never
        // trapped (trapping 显示问候 would silently eat the greeting).
        if(fn.sourceName=="显示问候"||fn.sourceName=="内容"||
           fn.sourceName=="宽度"||fn.sourceName=="高度"||
           fn.sourceName=="根布局"||fn.sourceName=="运行平台自检"||
           fn.sourceName=="运行Peer自检"||fn.sourceName=="整数到文本"||
           fn.name=="__aster_cn_t_layout_set_root")continue;
        if(fn.retType.k==Ty::Struct)continue; // no zero literal; stays external
        fn.external=false; // params/paramTypes already set by lowering
        Stmt ret(Stmt::Return);
        if(fn.retType.k!=Ty::Void){
            ret.expr=E(new Expr(Expr::Num,0));
            if(fn.retType.k==Ty::F32||fn.retType.k==Ty::F64){
                ret.expr->isFloat=true;ret.expr->fv=0;
                E cast(new Expr(Expr::Cast));
                cast->ty=fn.retType;
                cast->a=std::move(ret.expr);
                ret.expr=std::move(cast);
            }
        }
        fn.body.clear();
        fn.body.push_back(std::move(ret));
        trapped.push_back(cls+" "+fn.name+
            (fn.sourceName.empty()?"":" ("+fn.sourceName+")"));
    }
    return trapped;
}
// P7b: single-line leaf degradation summary for lower-t --program
// (defined with the peer machinery below; loads android.jar + the
// program's @外部依赖库 archives, attempts every whole-body
// single-line leaf, and maps degraded leaves back to placeholder
// symbols). available=false when android.jar cannot be found, in
// which case placeholder counts are reported unchanged.
struct P7DegradeSummary {
    bool available = false;
    int degradedLeaves = 0;
    int totalLeaves = 0;
    int degradedBlockLeaves = 0;  // P7c @code method/property blocks
    int totalBlockLeaves = 0;
    int degradedSymbols = 0;
    std::map<std::string, int> categories;
    std::map<std::string, int> blockCategories;
    // P7d member injection + generated inner classes.
    int memberInjected = 0;
    int memberTotal = 0;
    std::map<std::string, int> memberCategories;
    std::map<std::string, int> memberKindTotal, memberKindInjected;
    int anonClasses = 0;
    int lambdaClasses = 0;
    // Private nestmate access sites rewritten to synthetic
    // access$ accessor calls, by kind (DEX has no nestmates).
    std::map<std::string, int> nestAccess;
    int nestAccessors = 0;  // distinct accessors requested
};
static P7DegradeSummary p7DegradeSummary(
        const aster::TProgram& program,
        const aster::TLoweringResult& result);
static int runLowerT(int argc,char**argv){
    bool dump=false,program=false;std::vector<std::string> files;
    for(int i=2;i<argc;++i){std::string a=argv[i];
        if(a=="-h"||a=="--help"){std::cout<<"aster lower-t: lower .t (Tiecode) files to classic AST and print the lowering summary.\nusage: aster lower-t [--dump] <file.t>...\n       aster lower-t --program [--dump] <file.t>...  (one program, cross-file resolution)\n";return 0;}
        else if(a=="--dump")dump=true;
        else if(a=="--program")program=true;
        else if(a.rfind("--",0)==0){std::cerr<<"aster lower-t: usage: aster lower-t [--program] [--dump] <file.t>...\n";return 2;}
        else files.push_back(a);}
    if(files.empty()){std::cerr<<"aster lower-t: usage: aster lower-t [--program] [--dump] <file.t>...\n";return 2;}
    if(program){
        // P6: all files as one program; cross-file references resolve
        // to definitions, remaining TD-F-301 notes point outside the
        // program, @code placeholders are listed separately.
        aster::TProgram merged=mergeTProgramFiles(files,"lower-t");
        aster::TLoweringResult result=aster::tLowerProgram(merged);
        int codeExt=0,unresolvedExt=0,runtimeExt=0,otherExt=0;
        for(const auto& fn:result.functions){
            if(!fn.external)continue;
            std::string cls=tExternalClass(fn);
            if(cls=="code-placeholder")++codeExt;
            else if(cls=="unresolved")++unresolvedExt;
            else if(cls=="runtime-primitive")++runtimeExt;
            else ++otherExt;
        }
        P7DegradeSummary degrade=p7DegradeSummary(merged,result);
        if(degrade.available)codeExt-=degrade.degradedSymbols;
        std::cout<<"PASS program files="<<files.size()
                 <<" classes="<<result.classCount
                 <<" structs="<<result.structs.size()
                 <<" functions="<<result.functions.size()
                 <<" methods="<<result.methodCount
                 <<" external="<<result.externalCount
                 <<" code-placeholder-external="<<codeExt
                 <<" unresolved-external="<<unresolvedExt
                 <<" runtime-primitive-external="<<runtimeExt
                 <<" other-external="<<otherExt
                 <<" globals="<<result.globals.size()
                 <<" strings="<<result.stringLiteralCount
                 <<" code-blocks="<<result.codeBlockCount
                 <<" events="<<result.events.size()
                 <<" layouts="<<result.layouts.size()
                 <<" bindings="<<result.bindings.size()
                 <<" resolved-annotation-constants="
                 <<result.resolvedAnnotationConstants
                 <<" notes="<<result.notes.size()
                 <<" code-degraded="<<degrade.degradedLeaves<<"/"
                 <<degrade.totalLeaves
                 <<" code-degraded-external="<<degrade.degradedSymbols
                 <<" code-block-degraded="<<degrade.degradedBlockLeaves
                 <<"/"<<degrade.totalBlockLeaves
                 <<" code-member-injected="<<degrade.memberInjected
                 <<"/"<<degrade.memberTotal
                 <<" anon-classes="<<degrade.anonClasses
                 <<" lambda-classes="<<degrade.lambdaClasses
                 <<"\n";
        if(degrade.available){
            std::cout<<"code-leaf-categories";
            for(const auto& kv:degrade.categories)
                std::cout<<" "<<kv.first<<"="<<kv.second;
            std::cout<<"\n";
            std::cout<<"code-block-categories";
            for(const auto& kv:degrade.blockCategories)
                std::cout<<" "<<kv.first<<"="<<kv.second;
            std::cout<<"\n";
            std::cout<<"code-member-categories";
            for(const auto& kv:degrade.memberCategories)
                std::cout<<" "<<kv.first<<"="<<kv.second;
            std::cout<<"\n";
            std::cout<<"code-member-kinds";
            for(const auto& kv:degrade.memberKindTotal)
                std::cout<<" "<<kv.first<<"="
                         <<degrade.memberKindInjected[kv.first]
                         <<"/"<<kv.second;
            std::cout<<"\n";
            std::cout<<"code-nest-access accessors="
                     <<degrade.nestAccessors;
            for(const auto& kv:degrade.nestAccess)
                std::cout<<" "<<kv.first<<"="<<kv.second;
            std::cout<<"\n";
        }
        for(const auto& note:result.notes)
            std::cout<<"note "<<note<<"\n";
        for(const auto& fn:result.functions)
            if(fn.external)
                std::cout<<"external "<<tExternalClass(fn)<<" "<<fn.name
                         <<(fn.sourceName.empty()?"":" ("+fn.sourceName+")")
                         <<"\n";
        if(dump)std::cout<<aster::tLoweringDump(merged,result);
        return 0;
    }
    bool allOk=true;
    for(const auto& file:files){
        try{
            aster::TProgram program=aster::tfrontend::parseTFile(file);
            aster::TLoweringResult result=aster::tLowerProgram(program);
            std::cout<<"PASS "<<file<<" classes="<<result.classCount
                     <<" structs="<<result.structs.size()
                     <<" functions="<<result.functions.size()
                     <<" methods="<<result.methodCount
                     <<" external="<<result.externalCount
                     <<" globals="<<result.globals.size()
                     <<" strings="<<result.stringLiteralCount
                     <<" code-blocks="<<result.codeBlockCount
                     <<" events="<<result.events.size()
                     <<" layouts="<<result.layouts.size()
                     <<" bindings="<<result.bindings.size()
                     <<" resolved-annotation-constants="
                     <<result.resolvedAnnotationConstants
                     <<" notes="<<result.notes.size()<<"\n";
            if(dump)std::cout<<aster::tLoweringDump(program,result);
        }catch(const std::exception& e){
            allOk=false;
            std::cout<<"FAIL "<<file<<" "<<e.what()<<"\n";
        }
    }
    return allOk?0:1;
}
static int runBuildT(int argc,char**argv){
    bool shared=false,strict=false,placeholder=false;std::string output;std::vector<std::string> files;
    for(int i=2;i<argc;++i){std::string a=argv[i];
        if(a=="-h"||a=="--help"){std::cout<<"aster build-t: compile .t (Tiecode) files through .t lowering and the AArch64 backend.\nusage: aster build-t [--so] [--strict] [--placeholder-externals] <file.t>... -o <output>\n";return 0;}
        else if(a=="--so")shared=true;
        else if(a=="--strict")strict=true;
        else if(a=="--placeholder-externals")placeholder=true;
        else if(a=="-o"){if(i+1>=argc){std::cerr<<"aster build-t: usage: aster build-t [--so] [--strict] [--placeholder-externals] <file.t>... -o <output>\n";return 2;}output=argv[++i];}
        else if(a.rfind("--",0)==0){std::cerr<<"aster build-t: usage: aster build-t [--so] [--strict] [--placeholder-externals] <file.t>... -o <output>\n";return 2;}
        else files.push_back(a);}
    if(files.empty()||output.empty()){std::cerr<<"aster build-t: usage: aster build-t [--so] [--strict] [--placeholder-externals] <file.t>... -o <output>\n";return 2;}
    aster::TProgram merged=mergeTProgramFiles(files,"build-t");
    aster::TLoweringOptions options;options.strictUnresolved=strict;
    aster::TLoweringResult result=aster::tLowerProgram(merged,options);
    for(const auto& note:result.notes)std::cerr<<"aster build-t: note: "<<note<<"\n";
    if(placeholder){
        for(const auto& t:trapTPlaceholderExternals(result.functions))
            std::cerr<<"aster build-t: placeholder trap "<<t<<"\n";
    }
    bool hasMain=false;
    for(const auto& fn:result.functions)if(fn.name=="main"&&!fn.external)hasMain=true;
    if(!shared&&!hasMain){
        // Library .t files declare no entry point; synthesize a main
        // returning 0 so the ELF links and runs (the lowered library
        // code and its runtime initializers still execute first).
        Function mainFn;mainFn.name="main";mainFn.retType=Ty::I32;
        Stmt ret(Stmt::Return);ret.expr=E(new Expr(Expr::Num,0));
        mainFn.body.push_back(std::move(ret));
        result.functions.push_back(std::move(mainFn));
        std::cerr<<"aster build-t: note: no entry point in .t sources; synthesized main returning 0\n";
    }
    auto funcs=compileProgram(result.functions,result.globals,shared,!shared,false,false,false);
    if(funcs.empty())throw Error("build-t produced no functions");
    std::string temp=output+".aster-tmp.o";
    try{
        writeObject(temp,funcs,result.globals,shared);
        if(shared)linkSharedObjects({temp},output,output,{});
        else linkObjects({temp},output,0x400000,2);
    }catch(...){std::remove(temp.c_str());throw;}
    std::remove(temp.c_str());
    size_t instructions=0;for(const auto& fn:funcs)instructions+=fn.code.size();
    std::cout<<"Aster v"<<kVersion<<": built .t "<<(shared?"shared object":"ELF")
             <<" ("<<instructions<<" instructions, "<<funcs.size()<<" functions, "
             <<result.globals.size()<<" globals, "<<result.notes.size()<<" notes): "<<output<<"\n";
    return 0;
}

// P4 .t APK driver: build-t-apk. Lowers .t sources, consumes the P3
// binding/manifest records through src/binding + src/manifest, builds
// the carrier DEX (src/backend-dex), synthesizes the P4 carrier
// bootstrap (JNI entry points + greeting display; the full runtime is
// P5), links the .so, and packages/signs the APK. The DEX contains
// carrier classes only unless --d8 converts packaged dependencies.
static std::string p4TyAstName(Ty t){
    switch(t.k){
        case Ty::I8: return "i8"; case Ty::I16: return "i16";
        case Ty::I32: return "i32"; case Ty::U32: return "u32";
        case Ty::U8: return "u8"; case Ty::U16: return "u16";
        case Ty::I64: return "i64"; case Ty::U64: return "u64";
        case Ty::Ptr: return "ptr"; case Ty::Bool: return "bool";
        case Ty::F32: return "f32"; case Ty::F64: return "f64";
        case Ty::Void: return "void";
        default: return "ptr";
    }
}
static std::string p4EscapeAstString(const std::string& s){
    std::string out;
    for(char c:s){
        if(c=='\\')out+="\\\\";
        else if(c=='"')out+="\\\"";
        else if(c=='\n')out+="\\n";
        else out+=c;
    }
    return out;
}
static std::vector<uint8_t> p4ReadBytes(const std::string& path){
    std::ifstream in(path,std::ios::binary);
    if(!in)throw Error("build-t-apk: cannot read "+path);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                 std::istreambuf_iterator<char>());
}

// P5 R8: the .ast runtime (src/runtime/td_runtime_common.ast +
// td_runtime_r1..r8.ast) is spliced into the app .so by single-source
// amalgamation: .ast has no private symbols and two separately
// compiled objects collide on __aster_string_<n> under GNU ld (the
// custom relocations are not GNU-ld consumable), so the runtime
// sources are concatenated with duplicate extern/const
// declarations stripped and parsed once as their own translation
// unit. tools/p5-r8/amalgamate.py is the same rule for the
// standalone runtime .so check. The runtime object then links
// with the app object through Aster's own link-so (which renames
// __aster_string_* per object); merging the runtime into the app
// TU instead would collide struct-type indices between the
// lowering result and the runtime (TdRt6Bits vs the app classes).
// The bootstrap defines the 26 __td_jni_class/method cache slots
// the runtime declares extern (the backend-emitted .bss pairs of
// the C shape).
static std::string p5RuntimeDir(const std::string& cliDir,
                                const char* argv0){
    auto hasRuntime=[&](const std::string& dir){
        if(dir.empty())return false;
        std::ifstream in(dir+"/td_runtime_r1.ast");
        return in.good();
    };
    if(hasRuntime(cliDir))return cliDir;
    if(const char* env=std::getenv("ASTER_RUNTIME_DIR"))
        if(hasRuntime(env))return env;
    std::string exe=argv0?argv0:"";
    size_t slash=exe.rfind('/');
    if(slash!=std::string::npos){
        std::string dir=exe.substr(0,slash)+"/src/runtime";
        if(hasRuntime(dir))return dir;
    }
    if(hasRuntime("src/runtime"))return "src/runtime";
    return "";
}
static std::string p5AmalgamateRuntime(const std::string& dir){
    // Runtime common+r1..r8, then the P5c HAL module (src/hal,
    // sibling of src/runtime) in the same single-source merge:
    // common, the three drivers, M2. The HAL tables are address-
    // valued aggregate globals, so they land in the .so as .data
    // bytes + RELATIVE relocations (see src/hal/README.md).
    std::vector<std::pair<std::string,std::string>> files;
    files.push_back({dir,"td_runtime_common.ast"});
    for(int i=1;i<=8;++i)
        files.push_back({dir,"td_runtime_r"+std::to_string(i)+".ast"});
    for(const char* name:{"td_hal_common.ast",
                          "td_hal_android_native.ast",
                          "td_hal_android_activity.ast",
                          "td_hal_linux_elf.ast","td_hal_m2.ast"})
        files.push_back({dir+"/../hal",name});
    std::vector<std::string> sources;
    for(const auto& file:files){
        std::ifstream in(file.first+"/"+file.second);
        if(!in)throw Error("build-t-apk: cannot read runtime/HAL source "+
                           file.first+"/"+file.second);
        sources.push_back(std::string(
            std::istreambuf_iterator<char>(in),
            std::istreambuf_iterator<char>()));
    }
    auto declName=[&](const std::string& line,const std::string& kw,
                      std::string& name)->bool{
        if(line.rfind(kw,0)!=0)return false;
        size_t b=kw.size(),e=b;
        while(e<line.size()&&(std::isalnum((unsigned char)line[e])||
                              line[e]=='_'))++e;
        if(e==b)return false;
        name=line.substr(b,e-b);
        return true;
    };
    std::set<std::string> definedFn,definedLet;
    for(const auto& src:sources){
        std::istringstream lines(src);std::string line,name;
        while(std::getline(lines,line)){
            if(declName(line,"fn ",name))definedFn.insert(name);
            else if(declName(line,"let ",name))definedLet.insert(name);
            else if(declName(line,"tls let ",name))
                definedLet.insert(name);
        }
    }
    std::set<std::string> seenFn,seenLet,seenConst;
    std::string out;
    for(const auto& src:sources){
        std::istringstream lines(src);std::string line,name;
        while(std::getline(lines,line)){
            if(declName(line,"extern fn ",name)){
                if(seenFn.count(name)||definedFn.count(name))continue;
                seenFn.insert(name);
            }else if(declName(line,"extern let ",name)){
                if(seenLet.count(name)||definedLet.count(name))continue;
                seenLet.insert(name);
            }else if(declName(line,"const ",name)){
                if(seenConst.count(name))continue;
                seenConst.insert(name);
            }
            out+=line+"\n";
        }
    }
    return out;
}
// ------------------------------------------------------------------
// P7a peer skeleton: --peer-class <类名> (repeatable) selects .t
// classes that get a generated DEX peer class (backend-dex/peer)
// plus generated native glue in the bootstrap TU: slot table
// (mNativeHandle = slot+1, native half ptr + peer global ref),
// RegisterNatives forwarding to the .t method symbols, generated
// field accessors, explicit release + finalize 兜底 (S4-AT-32),
// and a generic self-test the 运行Peer自检 primitive runs.
// On-demand peer generation for every qualifying class is P7b+;
// P7a is the explicit opt-in skeleton, fail-closed outside the
// scalar subset it supports (整数/长整数/逻辑型 methods and
// fields, Java-typed @code fields, suffix extends/implements).
// Without --peer-class nothing here runs and builds are unchanged.
// ------------------------------------------------------------------
struct P7PeerMethod {
    std::string dexName, descriptor, glueFn, symbol;
    bool isStatic = false;
    bool isAccessor = false;
    bool isDeclaredTrap = false;  // @code member declared native (P7d)
    bool isEventNoHandler = false;  // 定义事件 with no subscriber
    std::vector<std::string> astParams;   // .ast param types
    std::string astRet = "void";
    std::vector<std::string> paramDescs;  // Java descriptors
    std::string retDesc = "V";
};
struct P7PeerField {
    std::string name, descriptor;  // Java field descriptor
    bool isJavaField = false;      // @code field (peer storage)
    bool isStatic = false;
    uint32_t accessFlags = 0x0002;
    int offset = -1;               // .t field offset in native struct
    std::string globalName;        // static .t field native global
    std::string astType;           // i32/i64/bool for scalar fields
};
struct P7LeafGlue {
    std::string glueFn;
    std::string dexName;
    std::string descriptor;
    bool isStatic = false;    // DEX method is static
    bool ownerIsProxy = false;
    bool hasSelf = false;     // native fn takes self ptr first
    std::vector<std::string> paramDescs;
    std::string retDesc = "V";
    std::string owner;
    std::string member;
    std::string kind;  // method/property-read/property-write
    unsigned line = 0;
};
struct P7Peer {
    std::string tName, binaryName, superBinary, newSymbol;
    aster::dex::PeerSpec spec;
    std::vector<P7PeerMethod> methods;  // incl. accessors
    std::vector<P7PeerField> fields;    // .t fields + Java fields
    std::vector<P7LeafGlue> leafGlues;  // P7b degraded leaves
    // P7d generated inner/anonymous/lambda classes of this owner.
    std::vector<aster::dex::DexClass> extraClasses;
    bool isHolder = false;  // proxy owner: static holder peer
    bool isAbstract = false;  // abstract peer: no instantiation
};

static std::string p7AnnText(const aster::TAnnotation& ann) {
    if (ann.args.empty() || !ann.args[0].value) return "";
    return ann.args[0].value->literalValue;
}
static bool p7HasAnn(const std::vector<aster::TAnnotation>& anns,
                     const std::string& name) {
    for (const auto& a : anns) if (a.name == name) return true;
    return false;
}
// Java simple/dotted name -> binary name, Java resolution order:
// fully-qualified > single-type import > java.lang > wildcard
// imports (probe: tools/p7-probe.py, same rules). Returns "" and
// sets err on unresolved/conflict; never guesses.
static std::string p7ResolveBinary(
        const std::string& name, const std::vector<std::string>& imports,
        const aster::binding::BindingTable& table, std::string& err) {
    return aster::dex::resolveJavaBinary(name, imports, table, err);
}
// ------------------------------------------------------------------
// P7b single-line code leaf degradation: peer model + leaf inventory
// + TJ -> DEX attempts (backend-dex/tj_lower). The model covers every
// .t class in the program: proxy classes map to their Java target,
// other classes to their generated peer binary (package/peer/P<hex>),
// with members from .t methods/properties, @code member signatures,
// and nativeGet/nativeSet accessors for .t fields. Leaves are whole
// method/property bodies that are a single-line `code` statement (or
// a SingleCode expression); code statements mixed with .t statements,
// event-body code, and class-level code expressions are counted by
// category and stay placeholders (never silently dropped).
// ------------------------------------------------------------------
struct P7Leaf {
    std::string owner;       // .t class name
    std::string member;      // method/property name
    std::string kind;        // method/property-read/property-write
    unsigned line = 0;
    bool isStatic = false;
    bool singleCode = false;
    bool isBlock = false;  // P7c: whole-body @code ... @end block
    std::vector<aster::TJStmtPtr> stmts;
    aster::TJExprPtr singleExpr;
    std::vector<std::pair<std::string, std::string>> params;  // name, desc
    std::string returnDesc = "V";
    std::vector<std::string> imports;
    std::string raw;
};
// P7d class-level @code member injection result for one .t class:
// real DEX methods (member method/constructor/<clinit> bodies,
// abstract/native declarations, trap constructors for failures),
// static-final field constants, and generated inner/anonymous/
// lambda classes from member and leaf bodies of this owner.
struct P7MemberResult {
    std::vector<aster::dex::DexMethod> methods;
    std::map<std::string, aster::dex::DexValue> fieldConstants;
    std::vector<aster::dex::DexClass> generatedClasses;
    int total = 0;
    int injected = 0;
    std::map<std::string, int> categories;
    std::vector<std::string> failures;
    // Degraded member methods for placeholder mapping:
    // (member name, source line) of methods with real bodies.
    struct DegradedMethod {
        std::string name;
        unsigned line = 0;
        std::string descriptor;
    };
    std::vector<DegradedMethod> degradedMethods;
    std::vector<aster::dex::TjAccessor> accessors;
    std::map<std::string, int> nestAccess;
};
struct P7DegradeResult {
    std::map<std::string, aster::dex::TjClassModel> peers;
    std::map<std::string, std::string> tClassBinary;
    std::map<std::string, std::string> proxyTarget;   // .t name -> binary
    std::map<std::string, std::string> receiverDesc;  // primitive proxy
    std::map<std::string, std::string> valueTypes;  // @常量类型 -> desc
    std::vector<P7Leaf> leaves;
    std::vector<aster::dex::TjResult> results;  // parallel to leaves
    std::map<std::string, int> categories;      // failure + shape counts
    std::map<std::string, int> blockCategories;  // P7c @code blocks
    int degraded = 0;        // single-line leaves degraded
    int degradedBlock = 0;   // P7c @code block leaves degraded
    int singleLineTotal = 0;  // leaves + categorised shapes
    int blockTotal = 0;       // P7c block leaves + categorised shapes
    // P7d member injection + generated inner classes.
    std::map<std::string, P7MemberResult> memberResults;
    std::map<std::string, std::map<std::string, std::string>>
        nestedTypesByOwner;
    std::map<std::string, std::string> holderBinary;  // proxy -> holder
    int memberTotal = 0;
    int memberInjected = 0;
    std::map<std::string, int> memberCategories;
    std::map<std::string, int> memberKindTotal, memberKindInjected;
    int anonClasses = 0;
    int lambdaClasses = 0;
    // Synthetic nest accessors requested by member/leaf bodies
    // (deduplicated at injection) + rewritten site counts.
    std::vector<aster::dex::TjAccessor> accessors;
    std::map<std::string, int> nestAccess;
};

static std::string p7TypeNameOf(const aster::TTypeRef& type) {
    std::string out = type.name;
    if (!type.genericArgs.empty()) {
        out += "<";
        for (size_t i = 0; i < type.genericArgs.size(); ++i) {
            if (i) out += ",";
            out += p7TypeNameOf(type.genericArgs[i]);
        }
        out += ">";
    }
    for (size_t i = 0; i < type.arrayDims.size(); ++i) out += "[]";
    return out;
}
// .t type name -> Java descriptor; "" when unmappable (caller counts
// the leaf/member as outside the subset, never guesses).
static std::string p7TTypeDesc(
        const std::string& typeName,
        const std::map<std::string, std::string>& tClassBinary,
        const std::map<std::string, std::string>& valueTypes = {}) {
    std::string base = typeName;
    if (!base.empty() && base.back() == '?')
        base.pop_back();  // nullable marker 位图配置?
    int dims = 0;
    while (base.size() > 2 &&
           base.compare(base.size() - 2, 2, "[]") == 0) {
        dims++;
        base = base.substr(0, base.size() - 2);
    }
    size_t lt = base.find('<');
    if (lt != std::string::npos) base = base.substr(0, lt);
    static const std::map<std::string, std::string> kScalars = {
        {"整数", "I"}, {"整型", "I"}, {"int", "I"},
        {"长整数", "J"}, {"长整型", "J"}, {"long", "J"},
        {"短整数", "S"}, {"short", "S"},
        {"字节", "B"}, {"byte", "B"},
        {"字符", "C"}, {"char", "C"},
        {"小数", "D"}, {"双精度小数", "D"}, {"double", "D"},
        {"单精度小数", "F"}, {"float", "F"},
        {"逻辑型", "Z"}, {"布尔", "Z"}, {"bool", "Z"},
        {"boolean", "Z"},
        {"文本", "Ljava/lang/String;"},
        {"字符串", "Ljava/lang/String;"},
        {"String", "Ljava/lang/String;"},
        {"对象", "Ljava/lang/Object;"},
        {"Object", "Ljava/lang/Object;"},
        {"指针", "Ljava/lang/Object;"},
        {"变体型", "Ljava/lang/Object;"},
        {"空", "V"}, {"无", "V"}, {"void", "V"}};
    std::string desc;
    auto it = kScalars.find(base);
    if (it != kScalars.end()) desc = it->second;
    else if (valueTypes.count(base)) desc = valueTypes.at(base);
    else {
        auto cit = tClassBinary.find(base);
        if (cit == tClassBinary.end()) return "";
        desc = "L" + cit->second + ";";
    }
    if (desc == "V" && dims > 0) return "";
    return std::string(static_cast<size_t>(dims), '[') + desc;
}
static std::vector<std::string> p7ImportsOf(
        const std::vector<aster::TAnnotation>& anns) {
    std::vector<std::string> imports;
    for (const auto& ann : anns)
        if (ann.name == "导入Java") imports.push_back(p7AnnText(ann));
    return imports;
}
static std::string p7AnnValue(const std::vector<aster::TAnnotation>& anns,
                              const std::string& name) {
    for (const auto& ann : anns)
        if (ann.name == name) return p7AnnText(ann);
    return "";
}
// Parse @后缀代码 extends/implements lists into binary names.
static void p7SuffixRelations(
        const aster::TClassDecl& decl,
        const std::vector<std::string>& imports,
        const aster::binding::BindingTable& table,
        std::string& superBinary, std::vector<std::string>& interfaces) {
    for (const auto& ann : decl.annotations) {
        if (ann.name != "后缀代码") continue;
        std::string text = p7AnnText(ann);
        auto parseList = [&](const std::string& keyword, bool isExtends) {
            size_t at = text.find(keyword);
            if (at == std::string::npos) return;
            std::string rest = text.substr(at + keyword.size());
            size_t end = rest.find_first_of("{;");
            if (end != std::string::npos) rest = rest.substr(0, end);
            size_t start = 0;
            while (start <= rest.size()) {
                size_t comma = rest.find(',', start);
                std::string part = rest.substr(
                    start, comma == std::string::npos
                               ? std::string::npos
                               : comma - start);
                size_t b = part.find_first_not_of(" \t\r\n<");
                size_t e = part.find_last_not_of(" \t\r\n>");
                if (b != std::string::npos) {
                    part = part.substr(b, e - b + 1);
                    size_t lt = part.find('<');
                    if (lt != std::string::npos)
                        part = part.substr(0, lt);
                    std::string err;
                    std::string binary =
                        p7ResolveBinary(part, imports, table, err);
                    if (!binary.empty()) {
                        if (isExtends) superBinary = binary;
                        else interfaces.push_back(binary);
                    }
                }
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        };
        parseList("extends", true);
        parseList("implements", false);
    }
}


// Peer binary name with hierarchy-depth prefix. DEX class_defs
// are sorted by type_idx (descriptor string order) and a
// superclass defined in the same dex must appear before its
// subclasses; the zero-padded depth prefix makes descriptor
// order respect the .t base chain (dexdump rejects a dex where
// a subclass precedes its superclass).
static int p7PeerDepth(
        const std::string& name,
        const std::map<std::string, const aster::TClassDecl*>& byName,
        std::set<std::string>& visiting) {
    auto it = byName.find(name);
    if (it == byName.end() || !it->second->hasBase) return 0;
    const std::string& base = it->second->base.name;
    if (!byName.count(base) || visiting.count(base)) return 0;
    visiting.insert(name);
    int depth = p7PeerDepth(base, byName, visiting) + 1;
    visiting.erase(name);
    return depth > 999 ? 999 : depth;
}
static std::string p7PeerBinary(
        const std::string& packageBinary, const std::string& name,
        const std::map<std::string, const aster::TClassDecl*>& byName) {
    std::set<std::string> visiting;
    int depth = p7PeerDepth(name, byName, visiting);
    std::string prefix = std::to_string(depth);
    prefix = std::string(3 - prefix.size(), '0') + prefix;
    return packageBinary + "/peer/P" + prefix +
           aster::cnMangleSymbolPart(name);
}

static P7DegradeResult p7DegradeLeaves(
        const aster::TProgram& program,
        const aster::binding::BindingTable& table,
        const std::string& packageName) {
    P7DegradeResult out;
    std::string packageBinary = packageName;
    for (auto& c : packageBinary) if (c == '.') c = '/';
    if (packageBinary.empty()) packageBinary = "aster/t";
    std::map<std::string, const aster::TClassDecl*> byName;
    for (const auto& cls : program.classes) byName[cls.name] = &cls;
    static const std::map<std::string, std::string> kPrimProxy = {
        {"boolean", "Z"}, {"byte", "B"}, {"char", "C"}, {"short", "S"},
        {"int", "I"}, {"long", "J"}, {"float", "F"}, {"double", "D"}};
    static const std::map<std::string, std::string> kBoxed = {
        {"Z", "java/lang/Boolean"}, {"B", "java/lang/Byte"},
        {"C", "java/lang/Character"}, {"S", "java/lang/Short"},
        {"I", "java/lang/Integer"}, {"J", "java/lang/Long"},
        {"F", "java/lang/Float"}, {"D", "java/lang/Double"}};
    // Pass 1: binary names.
    for (const auto& cls : program.classes) {
        std::string valueType = p7AnnValue(cls.annotations, "常量类型");
        if (!valueType.empty()) {
            std::string desc = p7TTypeDesc(valueType, {});
            if (!desc.empty()) out.valueTypes[cls.name] = desc;
        }
        std::string proxy = p7AnnValue(cls.annotations, "指代类");
        if (!proxy.empty()) {
            auto pit = kPrimProxy.find(proxy);
            if (pit != kPrimProxy.end()) {
                out.receiverDesc[cls.name] = pit->second;
                out.proxyTarget[cls.name] = kBoxed.at(pit->second);
                out.tClassBinary[cls.name] = kBoxed.at(pit->second);
                out.holderBinary[cls.name] =
                    p7PeerBinary(packageBinary, cls.name, byName);
                continue;
            }
            std::vector<std::string> imports =
                p7ImportsOf(cls.annotations);
            std::string err;
            std::string binary =
                p7ResolveBinary(proxy, imports, table, err);
            if (binary.empty()) {
                // Unresolvable proxy target: leaves on it count as
                // unresolved-type; the class still gets a peer binary
                // so type references elsewhere do not cascade.
                binary = p7PeerBinary(packageBinary, cls.name,
                                      byName);
            }
            out.proxyTarget[cls.name] = binary;
            out.tClassBinary[cls.name] = binary;
            out.holderBinary[cls.name] =
                p7PeerBinary(packageBinary, cls.name, byName);
        } else {
            out.tClassBinary[cls.name] =
                p7PeerBinary(packageBinary, cls.name, byName);
        }
    }
    // Nested type simple names per owner (P7d): a nested type
    // declared in class-level @code is visible unqualified in the
    // owner and inherited by subclasses (binary stays with the
    // declaring class). Proxy owners nest under the holder.
    for (const auto& cls : program.classes) {
        std::string ownerBinary = out.holderBinary.count(cls.name)
                                      ? out.holderBinary[cls.name]
                                      : out.tClassBinary[cls.name];
        for (const auto& member : cls.members) {
            if (member.kind != aster::TMemberKind::CodeBlock)
                continue;
            for (const auto& stmt : member.javaStmts) {
                if (!stmt || stmt->kind != aster::TJStmtKind::Member)
                    continue;
                if (stmt->member.kind ==
                    aster::TJMemberKind::NestedClass)
                    out.nestedTypesByOwner[cls.name][stmt->member.name] =
                        ownerBinary + "$" + stmt->member.name;
            }
        }
    }
    for (const auto& cls : program.classes) {
        std::set<std::string> seen;
        const aster::TClassDecl* cur = &cls;
        while (cur && cur->hasBase && byName.count(cur->base.name) &&
               seen.insert(cur->name).second) {
            cur = byName[cur->base.name];
            for (const auto& kv : out.nestedTypesByOwner[cur->name])
                out.nestedTypesByOwner[cls.name].emplace(kv.first,
                                                        kv.second);
        }
    }
    auto memberAccess = [](const aster::TJMemberDecl& jm,
                           uint32_t defaultAccess) {
        uint32_t access = defaultAccess;
        for (const auto& mod : jm.modifiers) {
            if (mod == "public") access = (access & ~0x0007u) | 0x0001;
            else if (mod == "private") access = (access & ~0x0007u) | 0x0002;
            else if (mod == "protected") access = (access & ~0x0007u) | 0x0004;
            else if (mod == "static") access |= 0x0008;
            else if (mod == "final") access |= 0x0010;
            else if (mod == "synchronized") access |= 0x0020;
            else if (mod == "volatile") access |= 0x0040;
            else if (mod == "transient") access |= 0x0080;
            else if (mod == "native") access |= 0x0100;
            else if (mod == "abstract") access |= 0x0400;
            else if (mod == "strictfp") access |= 0x0800;
            else if (mod == "default") access &= ~0x0400u;
        }
        return access;
    };
    auto hasMod = [](const aster::TJMemberDecl& jm, const char* word) {
        for (const auto& mod : jm.modifiers)
            if (mod == word) return true;
        return false;
    };
    // Pass 2: peer models (members for resolution).
    for (const auto& cls : program.classes) {
        std::string binary = out.tClassBinary[cls.name];
        bool isProxy = out.proxyTarget.count(cls.name) > 0;
        std::string holderBinary =
            isProxy ? out.holderBinary[cls.name] : "";
        if (out.peers.count(binary) &&
            (!isProxy || out.peers.count(holderBinary)))
            continue;
        aster::dex::TjClassModel model;
        model.binaryName = binary;
        std::vector<std::string> imports = p7ImportsOf(cls.annotations);
        std::string superBinary;
        p7SuffixRelations(cls, imports, table, superBinary,
                          model.interfaces);
        if (superBinary.empty() && cls.hasBase) {
            std::string baseName = cls.base.name;
            auto bit = out.tClassBinary.find(baseName);
            if (bit != out.tClassBinary.end()) superBinary = bit->second;
        }
        model.superBinary =
            superBinary.empty() ? "java/lang/Object" : superBinary;
        aster::dex::TjClassModel holderModel;
        holderModel.binaryName = holderBinary;
        holderModel.superBinary = "java/lang/Object";
        const std::map<std::string, std::string>& nestedTypes =
            out.nestedTypesByOwner[cls.name];
        auto addMemberTo = [](aster::dex::TjClassModel& target,
                              const std::string& name,
                              const std::string& desc, bool isStatic,
                              bool isField,
                              uint32_t access = 0x0001) {
            if (name.empty() || desc.empty()) return;
            for (const auto& m : target.members)
                if (m.name == name && m.descriptor == desc &&
                    m.isField == isField)
                    return;
            aster::dex::TjPeerMember member;
            member.name = name;
            member.descriptor = desc;
            member.isStatic = isStatic;
            member.isField = isField;
            member.accessFlags = access;
            target.members.push_back(member);
        };
        auto addMember = [&](const std::string& name,
                             const std::string& desc, bool isStatic,
                             bool isField, uint32_t access = 0x0001) {
            // Proxy static members live on the holder peer (the
            // Java target class cannot gain members); instance
            // members stay on the target model for resolution.
            if (isProxy && isStatic)
                addMemberTo(holderModel, name, desc, isStatic,
                            isField, access);
            else
                addMemberTo(model, name, desc, isStatic, isField,
                            access);
        };
        // Generated peer <init>()V plus @code constructors below.
        {
            aster::dex::TjPeerMember ctor;
            ctor.name = "<init>";
            ctor.descriptor = "()V";
            model.members.push_back(ctor);
            if (isProxy) holderModel.members.push_back(ctor);
        }
        // Nested type models (recursive): signatures only, so leaf
        // and member bodies resolve nested members before the
        // nested class itself is generated in the member pass.
        std::function<void(const aster::TJMemberDecl&,
                           const std::string&, bool,
                           std::map<std::string, std::string>,
                           const std::string&)>
            addNestedModel =
                [&](const aster::TJMemberDecl& decl,
                    const std::string& nestedBinary,
                    bool outerInstance,
                    std::map<std::string, std::string> scope,
                    const std::string& outerBinary) {
                    if (out.peers.count(nestedBinary)) return;
                    aster::dex::TjClassModel nested;
                    nested.binaryName = nestedBinary;
                    nested.isInterface =
                        decl.nestedKind == "interface" ||
                        decl.nestedKind == "@interface";
                    nested.isEnum = decl.nestedKind == "enum";
                    bool isEnum = decl.nestedKind == "enum";
                    for (const auto& m : decl.nestedMembers)
                        if (m.kind ==
                            aster::TJMemberKind::NestedClass)
                            scope[m.name] =
                                nestedBinary + "$" + m.name;
                    scope[decl.name] = nestedBinary;
                    auto resolveName =
                        [&](const std::string& typeName) {
                            aster::TJTypeRef type;
                            type.name = typeName;
                            std::string err;
                            std::string desc =
                                aster::dex::javaTypeDescriptor(
                                    type, imports, table,
                                    out.tClassBinary, err, scope);
                            if (desc.size() >= 3 && desc[0] == 'L')
                                return desc.substr(1,
                                                   desc.size() - 2);
                            return std::string();
                        };
                    if (isEnum) {
                        nested.superBinary = "java/lang/Enum";
                    } else if (!decl.extendsType.empty()) {
                        std::string super =
                            resolveName(decl.extendsType);
                        if (nested.isInterface) {
                            if (!super.empty())
                                nested.interfaces.push_back(super);
                            nested.superBinary = "java/lang/Object";
                        } else {
                            nested.superBinary =
                                super.empty() ? "java/lang/Object"
                                              : super;
                        }
                    } else {
                        nested.superBinary = "java/lang/Object";
                    }
                    for (const auto& iface : decl.implementsTypes) {
                        std::string resolved = resolveName(iface);
                        if (!resolved.empty())
                            nested.interfaces.push_back(resolved);
                    }
                    if (decl.nestedKind == "@interface")
                        nested.interfaces.push_back(
                            "java/lang/annotation/Annotation");
                    std::string prefix;
                    if (outerInstance)
                        prefix += "L" + outerBinary + ";";
                    if (isEnum) prefix += "Ljava/lang/String;I";
                    bool hasCtor = false;
                    for (const auto& m : decl.nestedMembers) {
                        uint32_t access = memberAccess(
                            m, nested.isInterface ? 0x0001 : 0);
                        bool isStatic = (access & 0x0008) != 0;
                        std::string err;
                        if (m.kind == aster::TJMemberKind::Field) {
                            std::string desc =
                                aster::dex::javaTypeDescriptor(
                                    m.type, imports, table,
                                    out.tClassBinary, err, scope);
                            if (desc.empty()) continue;
                            if (nested.isInterface)
                                access |= 0x0001 | 0x0008 | 0x0010;
                            for (const auto& d : m.declarators) {
                                std::string fd = desc;
                                for (int k = 0; k < d.arrayDims; k++)
                                    fd = "[" + fd;
                                addMemberTo(nested, d.name, fd,
                                            (access & 0x0008) != 0,
                                            true, access);
                            }
                        } else if (m.kind ==
                                       aster::TJMemberKind::Method ||
                                   m.kind == aster::TJMemberKind::
                                                 Constructor) {
                            std::string rd =
                                m.kind == aster::TJMemberKind::
                                              Constructor
                                    ? "V"
                                    : m.hasType
                                          ? aster::dex::
                                                javaTypeDescriptor(
                                                    m.type, imports,
                                                    table,
                                                    out.tClassBinary,
                                                    err, scope)
                                          : "V";
                            if (rd.empty()) continue;
                            std::string desc = "(";
                            if (m.kind ==
                                aster::TJMemberKind::Constructor)
                                desc += prefix;
                            bool ok = true;
                            for (const auto& param : m.params) {
                                std::string pd =
                                    aster::dex::javaTypeDescriptor(
                                        param.type, imports, table,
                                        out.tClassBinary, err, scope);
                                if (pd.empty() || pd == "V") {
                                    ok = false;
                                    break;
                                }
                                if (param.isVarArgs) {
                                    pd = "[" + pd;
                                    access |= 0x0080;
                                }
                                desc += pd;
                            }
                            if (!ok) continue;
                            desc += ")" + rd;
                            if (nested.isInterface &&
                                m.kind ==
                                    aster::TJMemberKind::Method &&
                                !isStatic &&
                                !(access & 0x0002) &&
                                !hasMod(m, "default"))
                                access |= 0x0400;
                            if (m.kind ==
                                aster::TJMemberKind::Constructor)
                                hasCtor = true;
                            addMemberTo(
                                nested,
                                m.kind == aster::TJMemberKind::
                                              Constructor
                                    ? "<init>"
                                    : m.name,
                                desc, isStatic, false, access);
                        }
                    }
                    if (!hasCtor && !nested.isInterface)
                        addMemberTo(nested, "<init>",
                                    "(" + prefix + ")V", false,
                                    false,
                                    isEnum ? 0x0002 : 0x0001);
                    if (isEnum) {
                        for (const auto& name : decl.enumConstants)
                            addMemberTo(nested, name,
                                        "L" + nestedBinary + ";",
                                        true, true,
                                        0x0001 | 0x0008 | 0x0010 |
                                            0x4000);
                        addMemberTo(nested, "values",
                                    "()[L" + nestedBinary + ";",
                                    true, false, 0x0001 | 0x0008);
                        addMemberTo(
                            nested, "valueOf",
                            "(Ljava/lang/String;)L" + nestedBinary +
                                ";",
                            true, false, 0x0001 | 0x0008);
                    }
                    out.peers[nestedBinary] = nested;
                    for (const auto& m : decl.nestedMembers)
                        if (m.kind ==
                            aster::TJMemberKind::NestedClass) {
                            bool innerOuter =
                                !hasMod(m, "static") &&
                                !nested.isInterface && !isEnum &&
                                m.nestedKind != "interface" &&
                                m.nestedKind != "enum" &&
                                m.nestedKind != "@interface";
                            addNestedModel(
                                m, nestedBinary + "$" + m.name,
                                innerOuter, scope, nestedBinary);
                        }
                };
        for (const auto& member : cls.members) {
            if (member.kind == aster::TMemberKind::Field) {
                const auto& field = member.field;
                if (!field.hasType) continue;
                if (field.isConst) {
                    std::string desc = p7TTypeDesc(
                        p7TypeNameOf(field.type), out.tClassBinary, out.valueTypes);
                    if (!desc.empty() && desc != "V")
                        addMember(field.name, desc, true, true);
                    continue;
                }
                std::string desc = p7TTypeDesc(p7TypeNameOf(field.type),
                                               out.tClassBinary, out.valueTypes);
                if (desc.empty() || desc == "V") continue;
                bool isStatic = p7HasAnn(field.annotations, "静态");
                addMember("nativeGet" + field.name, "()" + desc,
                          isStatic, false);
                addMember("nativeSet" + field.name,
                          "(" + desc + ")V", isStatic, false);
            } else if (member.kind == aster::TMemberKind::Method) {
                const auto& method = member.method;
                if (method.isOperator) continue;
                std::string desc = "(";
                bool ok = true;
                for (const auto& param : method.params) {
                    std::string pd = param.hasType
                        ? p7TTypeDesc(p7TypeNameOf(param.type),
                                      out.tClassBinary, out.valueTypes)
                        : "";
                    if (pd.empty() || pd == "V") { ok = false; break; }
                    desc += pd;
                }
                if (!ok) continue;
                std::string rd = method.hasReturnType
                    ? p7TTypeDesc(p7TypeNameOf(method.returnType),
                                  out.tClassBinary, out.valueTypes)
                    : "V";
                if (rd.empty()) continue;
                desc += ")" + rd;
                addMember(method.name, desc,
                          p7HasAnn(method.annotations, "静态"), false);
            } else if (member.kind == aster::TMemberKind::Property) {
                const auto& prop = member.property;
                std::string desc;
                if (prop.kind == aster::TPropertyKind::Read) {
                    std::string rd = prop.hasReturnType
                        ? p7TTypeDesc(p7TypeNameOf(prop.returnType),
                                      out.tClassBinary, out.valueTypes)
                        : "";
                    if (rd.empty() || rd == "V") continue;
                    desc = "()" + rd;
                } else {
                    if (prop.params.empty() || !prop.params[0].hasType)
                        continue;
                    std::string pd = p7TTypeDesc(
                        p7TypeNameOf(prop.params[0].type),
                        out.tClassBinary, out.valueTypes);
                    if (pd.empty() || pd == "V") continue;
                    desc = "(" + pd + ")V";
                }
                addMember(prop.name, desc, false, false);
            } else if (member.kind ==
                       aster::TMemberKind::EventDecl) {
                // 定义事件: #事件(args) in @code bodies dispatches
                // to a peer native method forwarding to the .t
                // event handler (or no-op without a subscriber).
                // Proxy classes cannot gain instance methods on
                // the Java target, so their events stay unresolved
                // and fail by name in member bodies.
                if (!isProxy) {
                    const auto& event = member.eventDecl;
                    std::string desc = "(";
                    bool ok = true;
                    for (const auto& param : event.params) {
                        std::string pd = param.hasType
                            ? p7TTypeDesc(p7TypeNameOf(param.type),
                                          out.tClassBinary,
                                          out.valueTypes)
                            : "";
                        if (pd.empty() || pd == "V") {
                            ok = false;
                            break;
                        }
                        desc += pd;
                    }
                    std::string rd = event.hasReturnType
                        ? p7TTypeDesc(p7TypeNameOf(event.returnType),
                                      out.tClassBinary,
                                      out.valueTypes)
                        : "V";
                    if (ok && !rd.empty()) {
                        desc += ")" + rd;
                        addMember(event.name, desc, false, false);
                    }
                }
            } else if (member.kind == aster::TMemberKind::CodeBlock) {
                for (const auto& stmt : member.javaStmts) {
                    if (!stmt || stmt->kind != aster::TJStmtKind::Member)
                        continue;
                    const auto& jm = stmt->member;
                    uint32_t access = memberAccess(jm, 0x0001);
                    bool isStatic = (access & 0x0008) != 0;
                    if (jm.kind == aster::TJMemberKind::Field) {
                        std::string err;
                        std::string desc = aster::dex::javaTypeDescriptor(
                            jm.type, imports, table, out.tClassBinary,
                            err, nestedTypes);
                        if (desc.empty()) continue;
                        for (const auto& declarator : jm.declarators) {
                            std::string d = desc;
                            for (int i = 0; i < declarator.arrayDims; i++)
                                d = "[" + d;
                            addMember(declarator.name, d, isStatic, true,
                                      access);
                        }
                    } else if (jm.kind ==
                                   aster::TJMemberKind::Constructor ||
                               jm.kind == aster::TJMemberKind::Method) {
                        std::string err;
                        std::string rd =
                            jm.kind == aster::TJMemberKind::Constructor
                                ? "V"
                                : jm.hasType
                                      ? aster::dex::javaTypeDescriptor(
                                            jm.type, imports, table,
                                            out.tClassBinary, err,
                                            nestedTypes)
                                      : "V";
                        if (rd.empty()) continue;
                        std::string desc = "(";
                        bool ok = true;
                        for (const auto& param : jm.params) {
                            std::string pd =
                                aster::dex::javaTypeDescriptor(
                                    param.type, imports, table,
                                    out.tClassBinary, err, nestedTypes);
                            if (pd.empty() || pd == "V") {
                                ok = false;
                                break;
                            }
                            if (param.isVarArgs) {
                                pd = "[" + pd;
                                access |= 0x0080;
                            }
                            desc += pd;
                        }
                        if (!ok) continue;
                        desc += ")" + rd;
                        addMember(jm.kind ==
                                          aster::TJMemberKind::Constructor
                                      ? "<init>"
                                      : jm.name,
                                  desc, isStatic, false, access);
                    } else if (jm.kind ==
                               aster::TJMemberKind::NestedClass) {
                        bool outerInstance =
                            !isProxy && !hasMod(jm, "static") &&
                            jm.nestedKind != "interface" &&
                            jm.nestedKind != "enum" &&
                            jm.nestedKind != "@interface";
                        std::string ownerBinary =
                            isProxy ? holderBinary : binary;
                        addNestedModel(jm,
                                       ownerBinary + "$" + jm.name,
                                       outerInstance, nestedTypes,
                                       ownerBinary);
                    }
                }
            }
        }
        out.peers[binary] = model;
        if (isProxy) out.peers[holderBinary] = holderModel;
    }
    // .t fields on the owner chain (for #字段).
    auto tFieldsOf = [&](const aster::TClassDecl& cls) {
        std::map<std::string, std::string> fields;
        std::map<std::string, bool> statics;
        const aster::TClassDecl* cur = &cls;
        std::set<std::string> seen;
        while (cur && seen.insert(cur->name).second) {
            for (const auto& member : cur->members) {
                if (member.kind != aster::TMemberKind::Field) continue;
                const auto& field = member.field;
                if (!field.hasType || fields.count(field.name))
                    continue;
                std::string desc = p7TTypeDesc(p7TypeNameOf(field.type),
                                               out.tClassBinary, out.valueTypes);
                if (desc.empty() || desc == "V") continue;
                fields[field.name] = desc;
                statics[field.name] =
                    p7HasAnn(field.annotations, "静态");
            }
            cur = cur->hasBase && byName.count(cur->base.name)
                      ? byName[cur->base.name]
                      : nullptr;
        }
        return std::pair(fields, statics);
    };
    // Pass 2.5: class-level @code member injection (P7d). Each
    // class's member fragments lower into real DEX fields/methods
    // for its peer (or, for @指代类 proxy owners, the static
    // holder peer; instance members of a proxy have no Java class
    // to inject into and are counted proxy-owner, never silently
    // dropped). Nested types generate Outer$Inner classes;
    // anonymous/lambda classes inside member bodies generate
    // deterministic inner classes collected per owner.
    for (const auto& cls : program.classes) {
        std::vector<aster::TJMemberDecl> decls;
        int nonMemberStmts = 0;
        for (const auto& member : cls.members) {
            if (member.kind != aster::TMemberKind::CodeBlock)
                continue;
            for (const auto& stmt : member.javaStmts) {
                if (stmt && stmt->kind == aster::TJStmtKind::Member)
                    decls.push_back(stmt->member);
                else
                    nonMemberStmts++;
            }
        }
        if (decls.empty() && nonMemberStmts == 0) continue;
        P7MemberResult& result = out.memberResults[cls.name];
        bool isProxy = out.proxyTarget.count(cls.name) > 0;
        std::string ownerBinary = isProxy
                                      ? out.holderBinary[cls.name]
                                      : out.tClassBinary[cls.name];
        std::vector<aster::TJMemberDecl> injectDecls;
        for (const auto& decl : decls) {
            bool isStatic = false;
            for (const auto& mod : decl.modifiers)
                if (mod == "static") isStatic = true;
            bool injectable = !isProxy || isStatic ||
                              decl.kind ==
                                  aster::TJMemberKind::StaticInit ||
                              (decl.kind ==
                                   aster::TJMemberKind::NestedClass &&
                               (decl.nestedKind == "interface" ||
                                decl.nestedKind == "enum" ||
                                decl.nestedKind == "@interface"));
            if (injectable) {
                injectDecls.push_back(decl);
            } else {
                result.total++;
                result.categories["proxy-owner"]++;
                result.failures.push_back(
                    cls.name + "." + decl.name +
                    " [proxy-owner] instance @code member of a "
                    "@指代类 proxy has no peer class to inject into");
            }
        }
        if (nonMemberStmts > 0) {
            result.total += nonMemberStmts;
            result.categories["class-level-statement"] +=
                nonMemberStmts;
            result.failures.push_back(
                cls.name + " [class-level-statement] " +
                std::to_string(nonMemberStmts) +
                " non-member statement(s) in class-level @code");
        }
        if (!injectDecls.empty()) {
            aster::dex::TjLeafContext ctx;
            ctx.table = &table;
            ctx.peers = out.peers;
            ctx.tClassBinary = out.tClassBinary;
            ctx.ownerTName = cls.name;
            ctx.ownerBinary = ownerBinary;
            ctx.imports = p7ImportsOf(cls.annotations);
            ctx.nestedTypes = out.nestedTypesByOwner[cls.name];
            auto fields = tFieldsOf(cls);
            ctx.tFields = fields.first;
            ctx.tFieldStatic = fields.second;
            ctx.anonSeed = ownerBinary + "$members";
            ctx.nestRoot = ownerBinary;
            for (const auto& kv : out.holderBinary)
                ctx.holderByTarget[out.tClassBinary[kv.first]] =
                    kv.second;
            if (isProxy)
                ctx.staticFallbackBinary = out.tClassBinary[cls.name];
            std::string superBinary = "java/lang/Object";
            std::vector<std::string> interfaces;
            auto modelIt = out.peers.find(ownerBinary);
            if (modelIt != out.peers.end()) {
                superBinary = modelIt->second.superBinary;
                interfaces = modelIt->second.interfaces;
            }
            uint32_t accessFlags = 0x0001;
            for (const auto& ann : cls.annotations) {
                if (ann.name != "前缀代码") continue;
                std::string prefix = p7AnnText(ann);
                if (prefix.find("abstract") != std::string::npos)
                    accessFlags |= 0x0400;
                if (prefix.find("final") != std::string::npos)
                    accessFlags |= 0x0010;
            }
            aster::dex::TjClassResult lowered =
                aster::dex::lowerClassMembers(
                    injectDecls, ctx, ownerBinary, superBinary,
                    interfaces, accessFlags, !isProxy);
            result.methods = lowered.cls.methods;
            for (const auto& field : lowered.cls.fields)
                if (field.constantValue)
                    result.fieldConstants[field.name] =
                        *field.constantValue;
            result.generatedClasses = lowered.generatedClasses;
            result.accessors = lowered.accessors;
            result.nestAccess = lowered.nestAccess;
            for (const auto& accessor : lowered.accessors)
                out.accessors.push_back(accessor);
            for (const auto& kv : lowered.nestAccess)
                out.nestAccess[kv.first] += kv.second;
            result.total += lowered.membersTotal;
            result.injected += lowered.membersInjected;
            for (const auto& kv : lowered.memberCategories)
                result.categories[kv.first] += kv.second;
            for (const std::string& failure :
                 lowered.memberFailures)
                result.failures.push_back(cls.name + ": " + failure);
            out.anonClasses += lowered.anonClasses;
            out.lambdaClasses += lowered.lambdaClasses;
            for (const auto& kv : lowered.kindTotal)
                out.memberKindTotal[kv.first] += kv.second;
            for (const auto& kv : lowered.kindInjected)
                out.memberKindInjected[kv.first] += kv.second;
            // Map degraded member methods back to placeholder
            // symbols (code-member records) by name+descriptor.
            for (const auto& decl : injectDecls) {
                if (decl.kind != aster::TJMemberKind::Method ||
                    !decl.hasBody)
                    continue;
                bool isAbstract = false, isNative = false;
                for (const auto& mod : decl.modifiers) {
                    if (mod == "abstract") isAbstract = true;
                    if (mod == "native") isNative = true;
                }
                if (isAbstract || isNative) continue;
                std::string err;
                std::string rd = decl.hasType
                    ? aster::dex::javaTypeDescriptor(
                          decl.type, ctx.imports, table,
                          out.tClassBinary, err, ctx.nestedTypes)
                    : "V";
                if (rd.empty()) continue;
                std::string desc = "(";
                bool ok = true;
                for (const auto& param : decl.params) {
                    std::string pd =
                        aster::dex::javaTypeDescriptor(
                            param.type, ctx.imports, table,
                            out.tClassBinary, err, ctx.nestedTypes);
                    if (pd.empty() || pd == "V") { ok = false; break; }
                    if (param.isVarArgs) pd = "[" + pd;
                    desc += pd;
                }
                if (!ok) continue;
                desc += ")" + rd;
                for (const auto& method : result.methods)
                    if (method.name == decl.name &&
                        method.descriptor == desc &&
                        !method.code.empty() &&
                        !(method.accessFlags & 0x0100)) {
                        result.degradedMethods.push_back(
                            {decl.name, decl.pos.line, desc});
                        break;
                    }
            }
        }
        out.memberTotal += result.total;
        out.memberInjected += result.injected;
        if (std::getenv("ASTER_P7_DEBUG"))
            for (const std::string& failure : result.failures)
                std::cerr << "p7 member fail " << failure << "\n";
        for (const auto& kv : result.categories)
            out.memberCategories[kv.first] += kv.second;
    }
    // Pass 3: leaf inventory.
    auto countCodeStmts =
        [](const std::vector<aster::TStmtPtr>& body) {
            int n = 0;
            for (const auto& stmt : body)
                if (stmt && stmt->kind == aster::TStmtKind::CodeStmt)
                    n++;
            return n;
        };
    auto countCodeBlocks =
        [](const std::vector<aster::TStmtPtr>& body) {
            int n = 0;
            for (const auto& stmt : body)
                if (stmt && stmt->kind == aster::TStmtKind::CodeBlock)
                    n++;
            return n;
        };
    for (const auto& cls : program.classes) {
        std::vector<std::string> classImports =
            p7ImportsOf(cls.annotations);
        for (const auto& member : cls.members) {
            if (member.kind == aster::TMemberKind::Field) {
                if (member.field.hasInit && member.field.init &&
                    member.field.init->kind ==
                        aster::TExprKind::Code) {
                    out.categories["class-level"]++;
                    out.singleLineTotal++;
                }
                continue;
            }
            if (member.kind == aster::TMemberKind::EventBlock) {
                int n = countCodeStmts(member.eventBlock.body);
                if (n > 0) {
                    out.categories["event-body"] += n;
                    out.singleLineTotal += n;
                }
                int nb = countCodeBlocks(member.eventBlock.body);
                if (nb > 0) {
                    out.blockCategories["event-body"] += nb;
                    out.blockTotal += nb;
                }
                continue;
            }
            if (member.kind == aster::TMemberKind::Method) {
                const auto& method = member.method;
                if (method.isOperator) continue;
                bool isStatic = p7HasAnn(method.annotations, "静态");
                std::vector<std::string> imports = classImports;
                for (const auto& imp : p7ImportsOf(method.annotations))
                    imports.push_back(imp);
                if (method.bodyKind ==
                    aster::TMethodBodyKind::SingleCode) {
                    P7Leaf leaf;
                    leaf.owner = cls.name;
                    leaf.member = method.name;
                    leaf.kind = "method";
                    leaf.line = method.pos.line;
                    leaf.isStatic = isStatic;
                    leaf.singleCode = true;
                    leaf.singleExpr = method.singleCode;
                    leaf.imports = imports;
                    leaf.raw = method.singleCodeRaw;
                    bool ok = true;
                    for (const auto& param : method.params) {
                        std::string pd = param.hasType
                            ? p7TTypeDesc(p7TypeNameOf(param.type),
                                          out.tClassBinary, out.valueTypes)
                            : "";
                        if (pd.empty() || pd == "V") { ok = false; break; }
                        leaf.params.push_back({param.name, pd});
                    }
                    leaf.returnDesc = method.hasReturnType
                        ? p7TTypeDesc(p7TypeNameOf(method.returnType),
                                      out.tClassBinary, out.valueTypes)
                        : "V";
                    if (!ok || leaf.returnDesc.empty()) {
                        out.categories["signature"]++;
                        out.singleLineTotal++;
                        continue;
                    }
                    out.leaves.push_back(leaf);
                    out.singleLineTotal++;
                    continue;
                }
                int n = countCodeStmts(method.body);
                int nb = countCodeBlocks(method.body);
                if (n == 0 && nb == 0) continue;
                if (method.body.size() != 1 || n + nb != 1) {
                    if (n > 0) {
                        out.categories["mixed-body"] += n;
                        out.singleLineTotal += n;
                    }
                    if (nb > 0) {
                        out.blockCategories["mixed-body"] += nb;
                        out.blockTotal += nb;
                    }
                    continue;
                }
                const auto& stmt = method.body[0];
                P7Leaf leaf;
                leaf.owner = cls.name;
                leaf.member = method.name;
                leaf.kind = "method";
                leaf.line = stmt->pos.line;
                leaf.isStatic = isStatic;
                leaf.isBlock = nb == 1;
                leaf.stmts = stmt->javaStmts;
                leaf.imports = imports;
                leaf.raw = stmt->javaRawText;
                bool ok = true;
                for (const auto& param : method.params) {
                    std::string pd = param.hasType
                        ? p7TTypeDesc(p7TypeNameOf(param.type),
                                      out.tClassBinary, out.valueTypes)
                        : "";
                    if (pd.empty() || pd == "V") { ok = false; break; }
                    leaf.params.push_back({param.name, pd});
                }
                leaf.returnDesc = method.hasReturnType
                    ? p7TTypeDesc(p7TypeNameOf(method.returnType),
                                  out.tClassBinary, out.valueTypes)
                    : "V";
                if (!ok || leaf.returnDesc.empty()) {
                    if (leaf.isBlock) {
                        out.blockCategories["signature"]++;
                        out.blockTotal++;
                    } else {
                        out.categories["signature"]++;
                        out.singleLineTotal++;
                    }
                    continue;
                }
                out.leaves.push_back(leaf);
                if (leaf.isBlock) out.blockTotal++;
                else out.singleLineTotal++;
            } else if (member.kind == aster::TMemberKind::Property) {
                const auto& prop = member.property;
                int n = countCodeStmts(prop.body);
                int nb = countCodeBlocks(prop.body);
                if (n == 0 && nb == 0) continue;
                if (prop.body.size() != 1 || n + nb != 1) {
                    if (n > 0) {
                        out.categories["mixed-body"] += n;
                        out.singleLineTotal += n;
                    }
                    if (nb > 0) {
                        out.blockCategories["mixed-body"] += nb;
                        out.blockTotal += nb;
                    }
                    continue;
                }
                const auto& stmt = prop.body[0];
                P7Leaf leaf;
                leaf.owner = cls.name;
                leaf.member = prop.name;
                leaf.kind = prop.kind == aster::TPropertyKind::Read
                                ? "property-read"
                                : "property-write";
                leaf.line = stmt->pos.line;
                leaf.isBlock = nb == 1;
                leaf.stmts = stmt->javaStmts;
                leaf.imports = classImports;
                leaf.raw = stmt->javaRawText;
                bool ok = true;
                if (prop.kind == aster::TPropertyKind::Read) {
                    leaf.returnDesc = prop.hasReturnType
                        ? p7TTypeDesc(p7TypeNameOf(prop.returnType),
                                      out.tClassBinary, out.valueTypes)
                        : "";
                    if (leaf.returnDesc.empty() ||
                        leaf.returnDesc == "V")
                        ok = false;
                } else {
                    leaf.returnDesc = "V";
                    if (prop.params.empty() || !prop.params[0].hasType) {
                        ok = false;
                    } else {
                        std::string pd = p7TTypeDesc(
                            p7TypeNameOf(prop.params[0].type),
                            out.tClassBinary, out.valueTypes);
                        if (pd.empty() || pd == "V") ok = false;
                        else leaf.params.push_back(
                            {prop.params[0].name, pd});
                    }
                }
                if (!ok) {
                    if (leaf.isBlock) {
                        out.blockCategories["signature"]++;
                        out.blockTotal++;
                    } else {
                        out.categories["signature"]++;
                        out.singleLineTotal++;
                    }
                    continue;
                }
                out.leaves.push_back(leaf);
                if (leaf.isBlock) out.blockTotal++;
                else out.singleLineTotal++;
            }
        }
    }
    // Pass 4: attempt degradation.
    for (const P7Leaf& leaf : out.leaves) {
        aster::dex::TjLeafContext ctx;
        ctx.table = &table;
        ctx.peers = out.peers;
        ctx.tClassBinary = out.tClassBinary;
        ctx.ownerTName = leaf.owner;
        ctx.ownerBinary = out.tClassBinary[leaf.owner];
        ctx.ownerIsProxy = out.proxyTarget.count(leaf.owner) > 0;
        auto rit = out.receiverDesc.find(leaf.owner);
        if (rit != out.receiverDesc.end()) ctx.receiverDesc = rit->second;
        ctx.imports = leaf.imports;
        ctx.methodName = leaf.member;
        ctx.isStatic = leaf.isStatic;
        ctx.params = leaf.params;
        ctx.returnDesc = leaf.returnDesc;
        auto fields = tFieldsOf(*byName[leaf.owner]);
        ctx.tFields = fields.first;
        ctx.tFieldStatic = fields.second;
        ctx.nestedTypes = out.nestedTypesByOwner[leaf.owner];
        // Nest host is the peer (or proxy holder), and generated
        // anonymous/lambda/local classes are seeded from it so
        // they live in the peer package, not the proxy target's
        // package (a class defined in android.* from a leaf of
        // a Context proxy could not reach the holder's private
        // members even through an accessor on the holder if the
        // accessor were package-private, and its binary name
        // would not carry the nest host as prefix).
        ctx.nestRoot = ctx.ownerIsProxy
                           ? out.holderBinary[leaf.owner]
                           : ctx.ownerBinary;
        ctx.anonSeed = ctx.nestRoot + "$" +
                       aster::cnMangleSymbolPart(leaf.member) +
                       std::to_string(leaf.line);
        if (ctx.ownerIsProxy)
            ctx.staticFallbackBinary = out.holderBinary[leaf.owner];
        for (const auto& kv : out.holderBinary)
            ctx.holderByTarget[out.tClassBinary[kv.first]] =
                kv.second;
        aster::dex::TjResult result =
            leaf.singleCode
                ? aster::dex::lowerSingleCodeExpr(leaf.singleExpr, ctx)
                : aster::dex::lowerSingleLineLeaf(leaf.stmts, ctx);
        if (result.ok) {
            if (leaf.isBlock) out.degradedBlock++;
            else out.degraded++;
            P7MemberResult& ownerResult =
                out.memberResults[leaf.owner];
            for (const auto& generated : result.generatedClasses)
                ownerResult.generatedClasses.push_back(generated);
            for (const auto& accessor : result.accessors) {
                ownerResult.accessors.push_back(accessor);
                out.accessors.push_back(accessor);
            }
            for (const auto& kv : result.nestAccess) {
                ownerResult.nestAccess[kv.first] += kv.second;
                out.nestAccess[kv.first] += kv.second;
            }
            out.anonClasses += result.anonClasses;
            out.lambdaClasses += result.lambdaClasses;
        } else if (leaf.isBlock) {
            out.blockCategories[result.category]++;
        } else {
            out.categories[result.category]++;
        }
        out.results.push_back(std::move(result));
    }
    return out;
}


static P7DegradeSummary p7DegradeSummary(
        const aster::TProgram& program,
        const aster::TLoweringResult& result) {
    P7DegradeSummary summary;
    aster::binding::BindingTable table;
    try {
        std::set<std::string> depPaths;
        for (const auto& cls : program.classes) {
            for (const auto& ann : cls.annotations) {
                if (ann.name != "外部依赖库") continue;
                std::string path = p7AnnText(ann);
                if (path.empty()) continue;
                std::filesystem::path resolved(path);
                if (resolved.is_relative() && !cls.sourceFile.empty())
                    resolved = std::filesystem::path(
                                   dirNameOf(cls.sourceFile)) /
                               resolved;
                depPaths.insert(
                    resolved.lexically_normal().string());
            }
        }
        for (const std::string& path : depPaths) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec)) continue;
            try {
                table.addArchive(
                    aster::binding::readArchive(path, false));
            } catch (const std::exception&) {
                // A dependency that cannot be read leaves its
                // leaves unresolved-type; lower-t stays a report.
            }
        }
        std::string jarPath =
            aster::binding::findAndroidJar("", 26);
        table.addArchive(aster::binding::readArchive(jarPath, false));
    } catch (const std::exception&) {
        return summary;  // available=false
    }
    P7DegradeResult degraded =
        p7DegradeLeaves(program, table, program.packageName);
    summary.available = true;
    summary.degradedLeaves = degraded.degraded;
    summary.totalLeaves = degraded.singleLineTotal;
    summary.degradedBlockLeaves = degraded.degradedBlock;
    summary.totalBlockLeaves = degraded.blockTotal;
    summary.categories = degraded.categories;
    summary.blockCategories = degraded.blockCategories;
    summary.memberInjected = degraded.memberInjected;
    summary.memberTotal = degraded.memberTotal;
    summary.memberCategories = degraded.memberCategories;
    summary.memberKindTotal = degraded.memberKindTotal;
    summary.memberKindInjected = degraded.memberKindInjected;
    summary.anonClasses = degraded.anonClasses;
    summary.lambdaClasses = degraded.lambdaClasses;
    summary.nestAccess = degraded.nestAccess;
    {
        std::set<std::tuple<std::string, std::string, std::string>>
            distinct;
        for (const auto& accessor : degraded.accessors)
            distinct.insert({accessor.owner, accessor.method.name,
                             accessor.method.descriptor});
        summary.nestAccessors = static_cast<int>(distinct.size());
    }
    if (std::getenv("ASTER_P7_DEBUG")) {
        for (const auto& kv : degraded.memberResults)
            for (const std::string& failure : kv.second.failures)
                std::cerr << "p7 member fail " << failure << "\n";
        for (size_t i = 0; i < degraded.leaves.size(); i++) {
            if (degraded.results[i].ok) continue;
            const P7Leaf& leaf = degraded.leaves[i];
            std::cerr << "p7 leaf fail " << leaf.owner << "."
                      << leaf.member << ":" << leaf.line << " ["
                      << degraded.results[i].category << "] "
                      << degraded.results[i].detail << " :: "
                      << leaf.raw << "\n";
        }
    }
    // Map degraded leaves to placeholder symbols: a lowering record
    // matches when owner (generic instantiation suffix stripped),
    // member and line agree with a degraded leaf. SingleCode leaves
    // record the method line; CodeStmt leaves the statement line.
    std::set<std::tuple<std::string, std::string, unsigned>> keys;
    for (size_t i = 0; i < degraded.leaves.size(); i++) {
        if (!degraded.results[i].ok) continue;
        const P7Leaf& leaf = degraded.leaves[i];
        keys.insert({leaf.owner, leaf.member, leaf.line});
    }
    std::set<std::tuple<std::string, std::string, unsigned>>
        memberKeys;
    for (const auto& kv : degraded.memberResults)
        for (const auto& degradedMethod :
             kv.second.degradedMethods)
            memberKeys.insert(
                {kv.first, degradedMethod.name,
                 degradedMethod.line});
    for (const auto& record : result.codeLeaves) {
        if (record.kind != "single-line" &&
            record.kind != "single-code" &&
            record.kind != "code-block" &&
            record.kind != "code-member")
            continue;
        std::string owner = record.owner;
        size_t lt = owner.find('<');
        if (lt != std::string::npos) owner = owner.substr(0, lt);
        if (record.kind == "code-member"
                ? memberKeys.count({owner, record.member,
                                    record.line}) > 0
                : keys.count({owner, record.member,
                              record.line}) > 0)
            summary.degradedSymbols++;
    }
    return summary;
}

// P7b peer derivation: explicit --peer-class plus on-demand peers
// for every class with a degraded single-line leaf (proxy owners get
// a static holder peer; their Java class keeps its identity). Base
// classes of selected peers are pulled in so the peer hierarchy is
// complete. Forwarding/accessor subset is descriptor-driven
// (scalars, 文本/String, 对象/class references, arrays); members
// outside it are noted and skipped, never silently dropped. Degraded
// leaves become real DEX method bodies (spec.extraMethods) and the
// native .t method body is rewritten to call generated JNI glue, so
// the placeholder external is replaced by a true call path.
// @code member methods/constructors are declared native on the peer
// with trap glue (bodies land in P7d); leaf bodies may call them.
static std::string p7AstTypeOfDesc(const std::string& desc) {
    if (desc == "V") return "void";
    if (desc == "J") return "i64";
    if (desc == "F") return "f32";
    if (desc == "D") return "f64";
    if (desc == "Z") return "bool";
    if (desc == "I" || desc == "B" || desc == "S" || desc == "C")
        return "i32";
    return "ptr";  // L...; / [...]
}
static Ty p7TyOfDesc(const std::string& desc) {
    if (desc == "V") return Ty::Void;
    if (desc == "J") return Ty::I64;
    if (desc == "F") return Ty::F32;
    if (desc == "D") return Ty::F64;
    if (desc == "Z") return Ty::Bool;
    if (desc == "I" || desc == "B" || desc == "S" || desc == "C")
        return Ty::I32;
    return Ty::Ptr;
}

static std::vector<P7Peer> p7DerivePeers(
        const std::vector<std::string>& peerClassNames,
        const aster::TProgram& program,
        aster::TLoweringResult& result,
        const aster::binding::BindingTable& table,
        const std::string& packageName,
        const P7DegradeResult& degrade, bool autoPeers) {
    std::vector<P7Peer> peers;
    std::string packageBinary = packageName;
    for (auto& c : packageBinary) if (c == '.') c = '/';
    std::map<std::string, const aster::TClassDecl*> byName;
    for (const auto& cls : program.classes) byName[cls.name] = &cls;
    std::set<std::string> explicitNames(peerClassNames.begin(),
                                        peerClassNames.end());
    std::vector<std::string> selected;
    std::set<std::string> selectedSet;
    auto select = [&](const std::string& name) {
        if (byName.count(name) && selectedSet.insert(name).second)
            selected.push_back(name);
    };
    for (const std::string& name : peerClassNames) {
        if (!byName.count(name))
            throw Error("build-t-apk: --peer-class " + name +
                        " not found in the .t program");
        select(name);
    }
    if (autoPeers) {
        for (size_t i = 0; i < degrade.leaves.size(); i++)
            if (degrade.results[i].ok) select(degrade.leaves[i].owner);
        // P7d: a class with injected @code members needs its peer
        // (field storage, constructors, clinit, nested classes).
        for (const auto& kv : degrade.memberResults)
            if (kv.second.injected > 0) select(kv.first);
    }
    // Pull in .t base classes (peer hierarchy completeness).
    for (size_t i = 0; i < selected.size(); i++) {
        const aster::TClassDecl* decl = byName[selected[i]];
        if (decl->hasBase && byName.count(decl->base.name) &&
            !degrade.proxyTarget.count(decl->base.name))
            select(decl->base.name);
    }
    // Degraded leaves by owner.
    std::map<std::string, std::vector<size_t>> leavesByOwner;
    for (size_t i = 0; i < degrade.leaves.size(); i++)
        if (degrade.results[i].ok)
            leavesByOwner[degrade.leaves[i].owner].push_back(i);
    int glueIndex = 0;
    static const std::map<std::string, std::string> emptyNested;
    for (const std::string& tName : selected) {
        const aster::TClassDecl& decl = *byName[tName];
        bool isExplicit = explicitNames.count(tName) > 0;
        bool isProxy = degrade.proxyTarget.count(tName) > 0;
        if (isProxy && isExplicit && !leavesByOwner.count(tName))
            throw Error("build-t-apk: --peer-class " + tName +
                        " is a @指代类 proxy; the Java class itself "
                        "is the identity, no peer is generated");
        std::vector<std::string> imports = p7ImportsOf(decl.annotations);
        P7Peer peer;
        peer.tName = tName;
        peer.isHolder = isProxy;
        peer.binaryName =
            p7PeerBinary(packageBinary, tName, byName);
        peer.spec.binaryName = peer.binaryName;
        peer.superBinary = "java/lang/Object";
        if (!isProxy) {
            std::string superBinary;
            p7SuffixRelations(decl, imports, table, superBinary,
                              peer.spec.interfaces);
            if (!superBinary.empty()) peer.superBinary = superBinary;
            else if (decl.hasBase && byName.count(decl.base.name)) {
                auto bit = degrade.tClassBinary.find(decl.base.name);
                if (bit != degrade.tClassBinary.end())
                    peer.superBinary = bit->second;
            }
            for (const auto& ann : decl.annotations) {
                if (ann.name != "前缀代码") continue;
                std::string prefix = p7AnnText(ann);
                if (prefix.find("abstract") != std::string::npos) {
                    peer.spec.accessFlags |= 0x0400;
                    peer.isAbstract = true;
                }
                if (prefix.find("final") != std::string::npos)
                    peer.spec.accessFlags |= 0x0010;
            }
        }
        peer.spec.superBinary = peer.superBinary;
        for (const auto& fn : result.functions)
            if (!fn.external && fn.sourceName == tName &&
                fn.name.rfind("__aster_cn_new_class_", 0) == 0)
                peer.newSymbol = fn.name;
        const StructDef* layout = nullptr;
        for (const auto& s : result.structs)
            if (s.name == tName) { layout = &s; break; }
        int methodIndex = 0;
        std::set<std::pair<std::string, std::string>> dexMethodKeys;
        auto noteSkip = [&](const std::string& what) {
            std::cerr << "aster build-t-apk: note: peer " << tName
                      << " " << what << " not forwarded\n";
        };
        // Degraded leaves first: real DEX bodies + glue records.
        for (size_t leafIdx : leavesByOwner[tName]) {
            const P7Leaf& leaf = degrade.leaves[leafIdx];
            aster::dex::DexMethod method =
                degrade.results[leafIdx].method;
            auto key = std::make_pair(method.name, method.descriptor);
            if (!dexMethodKeys.insert(key).second) continue;
            peer.spec.extraMethods.push_back(method);
            P7LeafGlue glue;
            glue.glueFn = "p7_leaf_" + std::to_string(glueIndex++);
            glue.dexName = method.name;
            glue.descriptor = method.descriptor;
            glue.isStatic = leaf.isStatic || isProxy;
            glue.ownerIsProxy = isProxy;
            glue.hasSelf = !leaf.isStatic;
            for (const auto& param : leaf.params)
                glue.paramDescs.push_back(param.second);
            glue.retDesc = leaf.returnDesc;
            glue.owner = leaf.owner;
            glue.member = leaf.member;
            glue.kind = leaf.kind;
            glue.line = leaf.line;
            peer.leafGlues.push_back(glue);
        }
        // P7d injected @code member methods/constructors/clinit:
        // real DEX bodies (or abstract/native declarations and
        // trap constructors for counted failures) from the member
        // pass. Lifecycle names keep the generated peer surface.
        {
            auto memberIt = degrade.memberResults.find(tName);
            if (memberIt != degrade.memberResults.end()) {
                const P7MemberResult& memberResult = memberIt->second;
                for (const auto& method : memberResult.methods) {
                    if (method.name == "release" ||
                        method.name == "finalize" ||
                        method.name == "nativeRelease") {
                        noteSkip("@code method " + method.name +
                                 " (peer lifecycle name)");
                        continue;
                    }
                    auto key =
                        std::make_pair(method.name, method.descriptor);
                    if (!dexMethodKeys.insert(key).second) continue;
                    peer.spec.extraMethods.push_back(method);
                    if (method.accessFlags & 0x0400) {
                        peer.spec.accessFlags |= 0x0400;
                        peer.isAbstract = true;
                    }
                    if ((method.accessFlags & 0x0100) &&
                        method.code.empty()) {
                        // Native declaration without a body:
                        // register a trap so a call logs and
                        // returns zero instead of UnsatisfiedLink.
                        P7PeerMethod trap;
                        trap.dexName = method.name;
                        trap.descriptor = method.descriptor;
                        trap.isStatic =
                            (method.accessFlags & 0x0008) != 0;
                        trap.isDeclaredTrap = true;
                        trap.retDesc =
                            method.descriptor.substr(
                                method.descriptor.rfind(')') + 1);
                        trap.glueFn =
                            "p7_peer_" +
                            std::to_string(peers.size()) + "_trap_" +
                            std::to_string(methodIndex++);
                        peer.methods.push_back(trap);
                    }
                }
                // Native glue for degraded member methods: .t code
                // calling the @code member method reaches the peer
                // DEX body through JNI, replacing the placeholder
                // external (transformed in the rewrite pass below).
                for (const auto& degradedMethod :
                     memberResult.degradedMethods) {
                    for (const auto& method : memberResult.methods) {
                        if (method.name != degradedMethod.name ||
                            method.descriptor !=
                                degradedMethod.descriptor ||
                            method.code.empty() ||
                            (method.accessFlags & 0x0100))
                            continue;
                        P7LeafGlue glue;
                        glue.glueFn = "p7_leaf_" +
                                      std::to_string(glueIndex++);
                        glue.dexName = method.name;
                        glue.descriptor = method.descriptor;
                        glue.isStatic =
                            (method.accessFlags & 0x0008) != 0;
                        glue.ownerIsProxy = false;
                        glue.hasSelf = !glue.isStatic;
                        // Parse descriptor parameter types.
                        size_t pos = 1;
                        while (pos < method.descriptor.size() &&
                               method.descriptor[pos] != ')') {
                            size_t start = pos;
                            while (pos < method.descriptor.size() &&
                                   method.descriptor[pos] == '[')
                                pos++;
                            if (pos < method.descriptor.size() &&
                                method.descriptor[pos] == 'L') {
                                while (pos <
                                           method.descriptor.size() &&
                                       method.descriptor[pos] != ';')
                                    pos++;
                                if (pos < method.descriptor.size())
                                    pos++;
                            } else if (pos <
                                       method.descriptor.size()) {
                                pos++;
                            }
                            glue.paramDescs.push_back(
                                method.descriptor.substr(
                                    start, pos - start));
                        }
                        glue.retDesc = method.descriptor.substr(
                            method.descriptor.rfind(')') + 1);
                        glue.owner = tName;
                        glue.member = method.name;
                        glue.kind = "code-member";
                        glue.line = degradedMethod.line;
                        peer.leafGlues.push_back(glue);
                        break;
                    }
                }
                std::set<std::string> extraClassNames;
                for (const auto& generated :
                     memberResult.generatedClasses)
                    if (extraClassNames.insert(generated.binaryName)
                            .second)
                        peer.extraClasses.push_back(generated);
            }
        }
        {
            for (const auto& member : decl.members) {
                if (member.kind == aster::TMemberKind::Field) {
                    const auto& field = member.field;
                    if (!field.hasType) continue;
                    // Proxy holder carries only static members.
                    if (isProxy && !field.isConst &&
                        !p7HasAnn(field.annotations, "静态"))
                        continue;
                    std::string desc = p7TTypeDesc(
                        p7TypeNameOf(field.type), degrade.tClassBinary,
                        degrade.valueTypes);
                    if (desc.empty() || desc == "V") continue;
                    if (field.isConst) {
                        // .t constant -> static final peer field with
                        // a constant value when the initializer is a
                        // literal (leaf bodies sget it).
                        if (!field.hasInit || !field.init ||
                            field.init->kind != aster::TExprKind::Literal)
                            continue;
                        P7PeerField pf;
                        pf.name = field.name;
                        pf.descriptor = desc;
                        pf.isJavaField = true;
                        pf.isStatic = true;
                        pf.accessFlags = 0x0001 | 0x0008 | 0x0010;
                        pf.astType = p7AstTypeOfDesc(desc);
                        peer.fields.push_back(pf);
                        aster::dex::PeerFieldSpec spec;
                        spec.name = pf.name;
                        spec.descriptor = desc;
                        spec.accessFlags = pf.accessFlags;
                        const auto& lit = *field.init;
                        using aster::dex::DexValue;
                        if (desc == "Ljava/lang/String;")
                            spec.constantValue =
                                DexValue::string(lit.literalValue);
                        else if (desc == "Z")
                            spec.constantValue = DexValue::boolean(
                                lit.literalValue == "真" ||
                                lit.literalText == "true" ||
                                lit.literalText == "真");
                        else if (desc == "J")
                            spec.constantValue = DexValue::integerValue(
                                DexValue::Kind::Long,
                                std::strtoll(lit.literalText.c_str(),
                                             nullptr, 0));
                        else if (desc == "F" || desc == "D") {
                            double dv =
                                std::strtod(lit.literalText.c_str(),
                                            nullptr);
                            DexValue v;
                            v.kind = desc == "F" ? DexValue::Kind::Float
                                                 : DexValue::Kind::Double;
                            if (desc == "F") {
                                float fv = static_cast<float>(dv);
                                std::memcpy(&v.bits, &fv, 4);
                            } else {
                                std::memcpy(&v.bits, &dv, 8);
                            }
                            spec.constantValue = v;
                        } else {
                            // Colour-style constants are written as
                            // unsigned hex (0XFFFFFFFF); wrap to the
                            // field width like Java literal typing.
                            long long v = std::strtoll(
                                lit.literalText.c_str(), nullptr, 0);
                            if (desc == "B")
                                v = static_cast<int8_t>(v);
                            else if (desc == "S")
                                v = static_cast<int16_t>(v);
                            else if (desc == "C")
                                v = static_cast<uint16_t>(v);
                            else
                                v = static_cast<int32_t>(v);
                            spec.constantValue = DexValue::integerValue(
                                DexValue::Kind::Int, v);
                        }
                        peer.spec.fields.push_back(spec);
                        continue;
                    }
                    if (p7HasAnn(field.annotations, "静态")) {
                        // Static .t field: accessor pair over the
                        // native global (leaf #字段 reads/writes go
                        // through it, so both sides see one value).
                        std::string globalName =
                            "__aster_cn_static_field_" +
                            aster::cnMangleSymbolPart(tName) + "_" +
                            aster::cnMangleSymbolPart(field.name);
                        bool globalFound = false;
                        for (const auto& g : result.globals)
                            if (g.name == globalName) globalFound = true;
                        if (!globalFound) {
                            noteSkip("static field " + field.name +
                                     " (no native global)");
                            continue;
                        }
                        P7PeerField pf;
                        pf.name = field.name;
                        pf.descriptor = desc;
                        pf.isStatic = true;
                        pf.globalName = globalName;
                        pf.astType = p7AstTypeOfDesc(desc);
                        peer.fields.push_back(pf);
                        for (int get = 1; get >= 0; --get) {
                            P7PeerMethod acc;
                            acc.isAccessor = true;
                            acc.isStatic = true;
                            acc.dexName =
                                (get ? "nativeGet" : "nativeSet") +
                                field.name;
                            acc.descriptor =
                                get ? "()" + desc : "(" + desc + ")V";
                            acc.retDesc = get ? desc : "V";
                            if (!get) acc.paramDescs = {desc};
                            acc.astRet = get ? pf.astType : "void";
                            if (!get) acc.astParams = {pf.astType};
                            acc.glueFn =
                                "p7_peer_" +
                                std::to_string(peers.size()) + "_acc_" +
                                std::to_string(methodIndex++);
                            peer.methods.push_back(acc);
                        }
                        continue;
                    }
                    int offset = -1;
                    if (layout) {
                        const StructField* sf = layout->find(field.name);
                        if (sf) offset = static_cast<int>(sf->offset);
                    }
                    if (offset < 0) {
                        noteSkip("field " + field.name +
                                 " (no native struct offset)");
                        continue;
                    }
                    P7PeerField pf;
                    pf.name = field.name;
                    pf.descriptor = desc;
                    pf.offset = offset;
                    pf.astType = p7AstTypeOfDesc(desc);
                    peer.fields.push_back(pf);
                    for (int get = 1; get >= 0; --get) {
                        P7PeerMethod acc;
                        acc.isAccessor = true;
                        acc.dexName = (get ? "nativeGet" : "nativeSet") +
                                      field.name;
                        acc.descriptor = get ? "()" + desc
                                             : "(" + desc + ")V";
                        acc.retDesc = get ? desc : "V";
                        if (!get) acc.paramDescs = {desc};
                        acc.astRet = get ? pf.astType : "void";
                        if (!get) acc.astParams = {pf.astType};
                        acc.glueFn = "p7_peer_" +
                                     std::to_string(peers.size()) +
                                     "_acc_" +
                                     std::to_string(methodIndex++);
                        peer.methods.push_back(acc);
                    }
                } else if (member.kind == aster::TMemberKind::Method ||
                           member.kind == aster::TMemberKind::Property) {
                    // Leaf methods/properties already emitted above;
                    // forward the rest when the signature maps.
                    std::string name;
                    bool isStatic = false;
                    std::vector<std::string> paramDescs;
                    std::string retDesc = "V";
                    std::string symbol;
                    bool isLeafBody = false;
                    if (member.kind == aster::TMemberKind::Method) {
                        const auto& method = member.method;
                        if (method.isOperator) continue;
                        name = method.name;
                        isStatic = p7HasAnn(method.annotations, "静态");
                        isLeafBody =
                            method.bodyKind ==
                                aster::TMethodBodyKind::SingleCode ||
                            (method.body.size() == 1 && method.body[0] &&
                             (method.body[0]->kind ==
                                  aster::TStmtKind::CodeStmt ||
                              method.body[0]->kind ==
                                  aster::TStmtKind::CodeBlock));
                        bool ok = true;
                        for (const auto& param : method.params) {
                            std::string pd = param.hasType
                                ? p7TTypeDesc(p7TypeNameOf(param.type),
                                              degrade.tClassBinary,
                                              degrade.valueTypes)
                                : "";
                            if (pd.empty() || pd == "V") {
                                ok = false;
                                break;
                            }
                            paramDescs.push_back(pd);
                        }
                        if (!ok) {
                            noteSkip("method " + name +
                                     " (unmappable parameter type)");
                            continue;
                        }
                        retDesc = method.hasReturnType
                            ? p7TTypeDesc(p7TypeNameOf(method.returnType),
                                          degrade.tClassBinary,
                                          degrade.valueTypes)
                            : "V";
                        if (retDesc.empty()) {
                            noteSkip("method " + name +
                                     " (unmappable return type)");
                            continue;
                        }
                        symbol = "__aster_cn_method_" +
                                 aster::cnMangleSymbolPart(tName) + "_" +
                                 aster::cnMangleSymbolPart(name);
                    } else {
                        const auto& prop = member.property;
                        name = prop.name;
                        isLeafBody =
                            prop.body.size() == 1 && prop.body[0] &&
                            (prop.body[0]->kind ==
                                 aster::TStmtKind::CodeStmt ||
                             prop.body[0]->kind ==
                                 aster::TStmtKind::CodeBlock);
                        if (prop.kind == aster::TPropertyKind::Read) {
                            retDesc = prop.hasReturnType
                                ? p7TTypeDesc(
                                      p7TypeNameOf(prop.returnType),
                                      degrade.tClassBinary,
                                      degrade.valueTypes)
                                : "";
                            symbol = "__aster_cn_method_" +
                                     aster::cnMangleSymbolPart(tName) +
                                     "_get_" +
                                     aster::cnMangleSymbolPart(name);
                        } else {
                            if (!prop.params.empty() &&
                                prop.params[0].hasType)
                                paramDescs.push_back(p7TTypeDesc(
                                    p7TypeNameOf(prop.params[0].type),
                                    degrade.tClassBinary,
                                    degrade.valueTypes));
                            symbol = "__aster_cn_method_" +
                                     aster::cnMangleSymbolPart(tName) +
                                     "_set_" +
                                     aster::cnMangleSymbolPart(name);
                        }
                        if (retDesc.empty() ||
                            (!paramDescs.empty() &&
                             paramDescs[0].empty())) {
                            noteSkip("property " + name +
                                     " (unmappable type)");
                            continue;
                        }
                    }
                    std::string descriptor = "(";
                    for (const std::string& pd : paramDescs)
                        descriptor += pd;
                    descriptor += ")" + retDesc;
                    if (isProxy && !isStatic) continue;
                    if (dexMethodKeys.count({name, descriptor})) {
                        if (!isLeafBody)
                            noteSkip("method " + name +
                                     " (duplicate peer descriptor)");
                        continue;
                    }
                    if (isLeafBody) {
                        std::cerr
                            << "aster build-t-apk: note: peer " << tName
                            << " method " << name
                            << " code leaf not degraded "
                               "(placeholder remains)\n";
                        continue;
                    }
                    bool symbolFound = false;
                    for (const auto& fn : result.functions)
                        if ((fn.name == symbol ||
                             fn.name.rfind(symbol + "_", 0) == 0) &&
                            !fn.external) {
                            symbol = fn.name;
                            symbolFound = true;
                            break;
                        }
                    if (!symbolFound) {
                        noteSkip("method " + name +
                                 " (no lowering symbol)");
                        continue;
                    }
                    dexMethodKeys.insert({name, descriptor});
                    P7PeerMethod pm;
                    pm.dexName = name;
                    pm.descriptor = descriptor;
                    pm.isStatic = isStatic;
                    pm.symbol = symbol;
                    pm.paramDescs = paramDescs;
                    pm.retDesc = retDesc;
                    for (const std::string& pd : paramDescs)
                        pm.astParams.push_back(p7AstTypeOfDesc(pd));
                    pm.astRet = p7AstTypeOfDesc(retDesc);
                    pm.glueFn = "p7_peer_" +
                                std::to_string(peers.size()) + "_m_" +
                                std::to_string(methodIndex++);
                    peer.methods.push_back(pm);
                } else if (member.kind ==
                           aster::TMemberKind::EventDecl) {
                    if (isProxy) continue;
                    const auto& event = member.eventDecl;
                    std::vector<std::string> paramDescs;
                    bool ok = true;
                    for (const auto& param : event.params) {
                        std::string pd = param.hasType
                            ? p7TTypeDesc(p7TypeNameOf(param.type),
                                          degrade.tClassBinary,
                                          degrade.valueTypes)
                            : "";
                        if (pd.empty() || pd == "V") {
                            ok = false;
                            break;
                        }
                        paramDescs.push_back(pd);
                    }
                    std::string retDesc = event.hasReturnType
                        ? p7TTypeDesc(p7TypeNameOf(event.returnType),
                                      degrade.tClassBinary,
                                      degrade.valueTypes)
                        : "V";
                    if (!ok || retDesc.empty()) continue;
                    std::string descriptor = "(";
                    for (const std::string& pd : paramDescs)
                        descriptor += pd;
                    descriptor += ")" + retDesc;
                    if (dexMethodKeys.count({event.name, descriptor}))
                        continue;
                    dexMethodKeys.insert({event.name, descriptor});
                    P7PeerMethod pm;
                    pm.dexName = event.name;
                    pm.descriptor = descriptor;
                    pm.paramDescs = paramDescs;
                    pm.retDesc = retDesc;
                    for (const std::string& pd : paramDescs)
                        pm.astParams.push_back(p7AstTypeOfDesc(pd));
                    pm.astRet = p7AstTypeOfDesc(retDesc);
                    // Handler defined for this class wins; else
                    // any subscriber handler of the same event
                    // name (derived-class 事件 block). No
                    // subscriber: native no-op.
                    for (const auto& handler : result.eventHandlers)
                        if (handler.name == event.name &&
                            handler.ownerClass == tName)
                            pm.symbol = handler.symbol;
                    if (pm.symbol.empty())
                        for (const auto& handler :
                             result.eventHandlers)
                            if (handler.name == event.name) {
                                pm.symbol = handler.symbol;
                                break;
                            }
                    pm.isEventNoHandler = pm.symbol.empty();
                    pm.glueFn = "p7_peer_" +
                                std::to_string(peers.size()) +
                                "_ev_" +
                                std::to_string(methodIndex++);
                    peer.methods.push_back(pm);
                } else if (member.kind ==
                           aster::TMemberKind::CodeBlock) {
                    for (const auto& stmt : member.javaStmts) {
                        if (!stmt ||
                            stmt->kind != aster::TJStmtKind::Member)
                            continue;
                        const auto& jm = stmt->member;
                        bool isStatic = false;
                        uint32_t access = 0x0001;
                        for (const auto& mod : jm.modifiers) {
                            if (mod == "public") access = 0x0001;
                            else if (mod == "protected") access = 0x0004;
                            else if (mod == "private") access = 0x0002;
                            else if (mod == "static") isStatic = true;
                            else if (mod == "final") access |= 0x0010;
                            else if (mod == "abstract") access |= 0x0400;
                            else if (mod == "volatile") access |= 0x0040;
                            else if (mod == "transient") access |= 0x0080;
                        }
                        if (jm.kind == aster::TJMemberKind::Field) {
                            if (isProxy && !isStatic) continue;
                            std::string err;
                            std::string desc =
                                aster::dex::javaTypeDescriptor(
                                    jm.type, imports, table,
                                    degrade.tClassBinary, err,
                                    (degrade.nestedTypesByOwner.count(tName) ? degrade.nestedTypesByOwner.at(tName) : emptyNested));
                            if (desc.empty()) {
                                noteSkip("@code field " + jm.name +
                                         " (" + err + ")");
                                continue;
                            }
                            for (const auto& declarator :
                                 jm.declarators) {
                                std::string d = desc;
                                for (int i = 0;
                                     i < declarator.arrayDims; i++)
                                    d = "[" + d;
                                bool duplicate = false;
                                for (const auto& f : peer.fields)
                                    if (f.isJavaField &&
                                        f.name == declarator.name)
                                        duplicate = true;
                                if (duplicate) continue;
                                if (declarator.name ==
                                    "mNativeHandle") {
                                    noteSkip("@code field " +
                                             declarator.name +
                                             " (peer handle name)");
                                    continue;
                                }
                                P7PeerField pf;
                                pf.name = declarator.name;
                                pf.descriptor = d;
                                pf.isJavaField = true;
                                pf.isStatic = isStatic;
                                pf.accessFlags =
                                    access | (isStatic ? 0x0008 : 0);
                                pf.astType = p7AstTypeOfDesc(d);
                                peer.fields.push_back(pf);
                                aster::dex::PeerFieldSpec spec;
                                spec.name = pf.name;
                                spec.descriptor = d;
                                spec.accessFlags = pf.accessFlags;
                                auto memberIt =
                                    degrade.memberResults.find(tName);
                                if (memberIt !=
                                    degrade.memberResults.end()) {
                                    auto constIt =
                                        memberIt->second
                                            .fieldConstants.find(
                                                pf.name);
                                    if (constIt !=
                                        memberIt->second
                                            .fieldConstants.end())
                                        spec.constantValue =
                                            constIt->second;
                                }
                                peer.spec.fields.push_back(spec);
                            }
                        } else if (jm.kind ==
                                       aster::TJMemberKind::Method ||
                                   jm.kind ==
                                       aster::TJMemberKind::Constructor) {
                            if (isProxy && !isStatic) continue;
                            // Not covered by member injection
                            // (descriptor unresolved there): declared
                            // native trap, counted in the member
                            // pass categories.
                            std::string err;
                            std::string rd =
                                jm.kind ==
                                        aster::TJMemberKind::Constructor
                                    ? "V"
                                    : jm.hasType
                                          ? aster::dex::
                                                javaTypeDescriptor(
                                                    jm.type, imports,
                                                    table,
                                                    degrade.tClassBinary,
                                                    err,
                                                    (degrade.nestedTypesByOwner.count(tName) ? degrade.nestedTypesByOwner.at(tName) : emptyNested))
                                          : "V";
                            if (rd.empty()) continue;
                            std::string descriptor = "(";
                            std::vector<std::string> paramDescs;
                            bool ok = true;
                            for (const auto& param : jm.params) {
                                std::string pd =
                                    aster::dex::javaTypeDescriptor(
                                        param.type, imports, table,
                                        degrade.tClassBinary, err,
                                        (degrade.nestedTypesByOwner.count(tName) ? degrade.nestedTypesByOwner.at(tName) : emptyNested));
                                if (pd.empty() || pd == "V") {
                                    ok = false;
                                    break;
                                }
                                if (param.isVarArgs) pd = "[" + pd;
                                paramDescs.push_back(pd);
                                descriptor += pd;
                            }
                            if (!ok) continue;
                            descriptor += ")" + rd;
                            std::string name =
                                jm.kind ==
                                        aster::TJMemberKind::Constructor
                                    ? "<init>"
                                    : jm.name;
                            if (name == "<init>" &&
                                descriptor == "()V")
                                continue;  // generated peer ctor
                            if (!dexMethodKeys
                                     .insert({name, descriptor})
                                     .second)
                                continue;
                            aster::dex::DexMethod declared;
                            declared.name = name;
                            declared.descriptor = descriptor;
                            if (name == "<init>") {
                                // Constructors cannot be native.
                                // P7b trap body: chain to the
                                // superclass ()V constructor and
                                // ignore arguments; the real @code
                                // constructor body lands in P7d.
                                // No RegisterNatives trap entry.
                                int ins = 1;
                                for (const std::string& pd : paramDescs)
                                    ins += (pd == "J" || pd == "D")
                                               ? 2
                                               : 1;
                                declared.accessFlags =
                                    access | 0x10000;
                                declared.registersSize =
                                    static_cast<uint16_t>(ins);
                                declared.insSize =
                                    static_cast<uint16_t>(ins);
                                declared.outsSize = 1;
                                declared.code = {0x1070, 0x0000,  // invoke-direct {v0}
                                                 0x0000, 0x000e};
                                aster::dex::DexRefFixup fix;
                                fix.kind = aster::dex::DexRefFixup::
                                    Kind::Method;
                                fix.codeUnitOffset = 1;
                                fix.owner = "L" + peer.superBinary +
                                            ";";
                                fix.name = "<init>";
                                fix.descriptor = "()V";
                                declared.fixups.push_back(fix);
                                peer.spec.extraMethods.push_back(
                                    declared);
                                continue;
                            }
                            if (access & 0x0400) {
                                // Abstract methods cannot be
                                // native (DEX access-flag rules;
                                // dexdump rejects abstract+native)
                                // and have no implementation to
                                // register: declare abstract, make
                                // the peer class abstract, skip the
                                // trap entry. The body/override
                                // lands in P7d.
                                declared.accessFlags = access;
                                peer.spec.accessFlags |= 0x0400;
                                peer.isAbstract = true;
                                peer.spec.extraMethods.push_back(
                                    declared);
                                continue;
                            }
                            declared.accessFlags =
                                access | 0x0100 |
                                (isStatic ? 0x0008 : 0);
                            peer.spec.extraMethods.push_back(declared);
                            P7PeerMethod trap;
                            trap.dexName = name;
                            trap.descriptor = descriptor;
                            trap.isStatic = isStatic;
                            trap.isDeclaredTrap = true;
                            trap.paramDescs = paramDescs;
                            trap.retDesc = rd;
                            for (const std::string& pd : paramDescs)
                                trap.astParams.push_back(
                                    p7AstTypeOfDesc(pd));
                            trap.astRet = p7AstTypeOfDesc(rd);
                            trap.glueFn = "p7_peer_" +
                                          std::to_string(peers.size()) +
                                          "_trap_" +
                                          std::to_string(methodIndex++);
                            peer.methods.push_back(trap);
                        }
                    }
                }
            }
        }
        for (const auto& pm : peer.methods) {
            if (pm.isDeclaredTrap) continue;  // already in extraMethods
            aster::dex::PeerNativeMethodSpec nm;
            nm.name = pm.dexName;
            nm.descriptor = pm.descriptor;
            nm.isStatic = pm.isStatic;
            peer.spec.nativeMethods.push_back(nm);
        }
        std::cerr << "aster build-t-apk: peer " << tName << " -> "
                  << peer.binaryName << " extends " << peer.superBinary
                  << " (" << peer.methods.size()
                  << " native methods incl. accessors, "
                  << peer.leafGlues.size() << " degraded leaves, "
                  << peer.spec.fields.size() << " Java fields"
                  << (peer.isHolder ? ", holder" : "") << ")\n";
        peers.push_back(std::move(peer));
    }
    // Rewrite native leaf method bodies to call the JNI glue, and
    // declare the glue functions external for the bootstrap TU.
    for (const P7Peer& peer : peers) {
        for (const P7LeafGlue& glue : peer.leafGlues) {
            std::string symbol = "__aster_cn_method_" +
                                 aster::cnMangleSymbolPart(glue.owner);
            if (glue.kind == "property-read") symbol += "_get_";
            else if (glue.kind == "property-write") symbol += "_set_";
            else symbol += "_";
            symbol += aster::cnMangleSymbolPart(glue.member);
            // Code-member glue rewrites the placeholder external
            // itself into a defined function calling the JNI glue
            // (native call sites already call that symbol).
            std::set<std::string> memberSymbols;
            if (glue.kind == "code-member") {
                for (const auto& record : result.codeLeaves) {
                    if (record.kind != "code-member" ||
                        record.member != glue.member ||
                        record.line != glue.line)
                        continue;
                    std::string owner = record.owner;
                    size_t lt = owner.find('<');
                    if (lt != std::string::npos)
                        owner = owner.substr(0, lt);
                    if (owner == glue.owner)
                        memberSymbols.insert(record.symbol);
                }
            }
            int rewritten = 0;
            for (auto& fn : result.functions) {
                if (glue.kind == "code-member") {
                    if (!memberSymbols.count(fn.name)) continue;
                } else {
                    if (fn.external) continue;
                    if (fn.name != symbol &&
                        fn.name.rfind(symbol + "_", 0) != 0)
                        continue;
                }
                if (fn.params.size() !=
                    glue.paramDescs.size() + (glue.hasSelf ? 1 : 0))
                    continue;
                E call(new Expr(Expr::Call));
                call->name = glue.glueFn;
                call->sourceName = glue.member;
                // Native .t types (文本 = Ty::string, class refs =
                // ptr<sid>) cross to the glue's descriptor types
                // (ptr) through explicit casts; representation is
                // one machine word either way.
                std::vector<Ty> glueTys;
                if (glue.hasSelf) glueTys.push_back(Ty::Ptr);
                for (const std::string& pd : glue.paramDescs)
                    glueTys.push_back(p7TyOfDesc(pd));
                for (size_t pi2 = 0; pi2 < fn.params.size(); pi2++) {
                    E arg(new Expr(Expr::Var));
                    arg->name = fn.params[pi2];
                    if (pi2 < fn.paramTypes.size() &&
                        pi2 < glueTys.size() &&
                        (!(fn.paramTypes[pi2] == glueTys[pi2]) ||
                         fn.paramTypes[pi2].ew != glueTys[pi2].ew)) {
                        E cast(new Expr(Expr::Cast));
                        cast->ty = glueTys[pi2];
                        cast->a = std::move(arg);
                        arg = std::move(cast);
                    }
                    call->args.push_back(std::move(arg));
                }
                Stmt stmt(glue.retDesc == "V" ? Stmt::Expr
                                              : Stmt::Return);
                stmt.expr = std::move(call);
                if (glue.retDesc != "V" &&
                    (!(fn.retType == p7TyOfDesc(glue.retDesc)) ||
                     fn.retType.ew != p7TyOfDesc(glue.retDesc).ew)) {
                    E cast(new Expr(Expr::Cast));
                    cast->ty = fn.retType;
                    cast->a = std::move(stmt.expr);
                    stmt.expr = std::move(cast);
                }
                fn.body.clear();
                fn.body.push_back(std::move(stmt));
                fn.external = false;
                if (glue.retDesc == "V") {
                    Stmt ret(Stmt::Return);
                    fn.body.push_back(std::move(ret));
                }
                rewritten++;
            }
            if (rewritten == 0)
                std::cerr << "aster build-t-apk: note: leaf glue for "
                          << glue.owner << "." << glue.member
                          << " found no native method body to rewrite\n";
            Function ext;
            ext.name = glue.glueFn;
            ext.external = true;
            ext.retType = p7TyOfDesc(glue.retDesc);
            ext.returnPtr = ext.retType.k == Ty::Ptr;
            ext.returnBool = ext.retType == Ty::Bool;
            auto addExtParam = [&](const std::string& name, Ty ty) {
                ext.params.push_back(name);
                ext.paramTypes.push_back(ty);
                ext.paramPtr.push_back(ty.k == Ty::Ptr);
                ext.paramBool.push_back(ty == Ty::Bool);
                ext.paramDims.emplace_back();
                ext.paramFuncSig.emplace_back();
                ext.paramIsFunc.push_back(false);
                ext.paramReturnFuncSig.emplace_back();
                ext.paramReturnIsFunc.push_back(false);
            };
            if (glue.hasSelf) addExtParam("self", Ty::Ptr);
            for (size_t i = 0; i < glue.paramDescs.size(); i++)
                addExtParam("a" + std::to_string(i),
                            p7TyOfDesc(glue.paramDescs[i]));
            result.functions.push_back(std::move(ext));
        }
    }
    {
        std::set<std::tuple<std::string, std::string, unsigned>> keys;
        for (const P7Peer& peer : peers)
            for (const P7LeafGlue& glue : peer.leafGlues)
                keys.insert({glue.owner, glue.member, glue.line});
        std::set<std::string> degradedSymbols;
        for (const auto& record : result.codeLeaves) {
            if (record.kind != "single-line" &&
                record.kind != "single-code" &&
                record.kind != "code-block" &&
                record.kind != "code-member")
                continue;
            std::string owner = record.owner;
            size_t lt = owner.find('<');
            if (lt != std::string::npos) owner = owner.substr(0, lt);
            if (keys.count({owner, record.member, record.line}))
                degradedSymbols.insert(record.symbol);
        }
        result.functions.erase(
            std::remove_if(result.functions.begin(),
                           result.functions.end(),
                           [&](const Function& fn) {
                               return fn.external &&
                                      degradedSymbols.count(fn.name) > 0;
                           }),
            result.functions.end());
    }
    return peers;
}

// Generated bootstrap glue (.ast) for the peer set. JNI offsets
// (JNINativeInterface index * 8, NDK jni.h; asserted by
// tools/check-p4-jni-offsets.py): FindClass 48, IsAssignableFrom
// 88, ExceptionOccurred 120, ExceptionClear 136, NewGlobalRef
// 168, DeleteGlobalRef 176, NewObjectA 240, GetObjectClass 248,
// GetMethodID 264, CallObjectMethodA 288, CallBooleanMethodA
// 312, CallIntMethodA 408, CallLongMethodA 432, CallVoidMethodA
// 504, GetFieldID 752, GetBooleanField 768, GetIntField 800,
// GetLongField 808, SetBooleanField 840, SetIntField 872,
// SetLongField 880, GetStaticMethodID 904,
// CallStaticObjectMethodA 928, CallStaticBooleanMethodA 952,
// CallStaticByteMethodA 976, CallStaticCharMethodA 1000,
// CallStaticShortMethodA 1024, CallStaticIntMethodA 1048,
// CallStaticLongMethodA 1072, CallStaticFloatMethodA 1096,
// CallStaticDoubleMethodA 1120, CallStaticVoidMethodA 1144,
// NewStringUTF 1336, GetStringUTFChars 1352,
// ReleaseStringUTFChars 1360, RegisterNatives 1720,
// ExceptionCheck 1824, CallFloatMethodA 456,
// CallDoubleMethodA 480. (Indices verified against NDK jni.h
// JNINativeInterface order, reserved slots included.)
static std::string p7PeerBootstrap(const std::vector<P7Peer>& peers) {
    std::string out;
    out += "// P7a peer glue (generated; see p7DerivePeers)\n";
    bool needStringDup = false;
    for (const auto& peer : peers) {
        for (const auto& pm : peer.methods) {
            if (pm.retDesc == "Ljava/lang/String;")
                needStringDup = true;
            for (const auto& pd : pm.paramDescs)
                if (pd == "Ljava/lang/String;") needStringDup = true;
        }
        for (const auto& glue : peer.leafGlues)
            if (glue.retDesc == "Ljava/lang/String;")
                needStringDup = true;
        for (const auto& field : peer.fields)
            if (!field.isJavaField &&
                field.descriptor == "Ljava/lang/String;")
                needStringDup = true;
    }
    if (needStringDup)
        out += "extern fn td_alloc(size: i64) : ptr;\n";
    std::set<std::string> declaredExterns;
    for (const auto& peer : peers) {
        if (!peer.newSymbol.empty() &&
            declaredExterns.insert(peer.newSymbol).second)
            out += "extern fn " + peer.newSymbol + "() : ptr;\n";
        for (const auto& field : peer.fields)
            if (!field.globalName.empty() &&
                declaredExterns.insert(field.globalName).second)
                out += "extern let " + field.globalName + ": " +
                       field.astType + ";\n";
        for (const auto& pm : peer.methods) {
            if (pm.isAccessor || pm.isDeclaredTrap ||
                pm.isEventNoHandler)
                continue;
            if (!declaredExterns.insert(pm.symbol).second)
                continue;
            out += "extern fn " + pm.symbol + "(";
            bool first = true;
            if (!pm.isStatic) { out += "self: ptr"; first = false; }
            for (size_t i = 0; i < pm.astParams.size(); ++i) {
                if (!first) out += ", ";
                first = false;
                out += "a" + std::to_string(i) + ": " + pm.astParams[i];
            }
            out += ") : " + pm.astRet + ";\n";
        }
    }
    out += R"AST(
let g_p7_native: u8[512] = 0;
let g_p7_ref: u8[512] = 0;
let g_p7_args: u8[256] = 0;
let g_p7_exc: u8[256] = 0;
let g_p7_exc_msg: u8[512] = 0;
let g_p7_fail_buf: u8[1024] = 0;
fn p7_copy_str(dst: ptr, pos: i32, src: ptr) : i32 {
    let i: i32 = 0;
    while (load_u8(src + i) != 0) {
        store_u8(dst + pos, load_u8(src + i));
        pos = pos + 1;
        i = i + 1;
    }
    store_u8(dst + pos, 0);
    return pos;
}
// Append a signed decimal i32 at dst+pos (NUL-terminated);
// returns the new pos. Self-test verdicts log actual values so a
// device FAIL shows the numbers, not just a mismatch (P7b round:
// score was 8416 vs the expected 416 and the log could not say).
fn p7_append_i32(dst: ptr, pos: i32, v: i32) : i32 {
    let x: i64 = i64(v);
    if (x < 0) {
        store_u8(dst + pos, 45);
        pos = pos + 1;
        x = 0 - x;
    }
    let rev: u8[16] = 0;
    let n: i32 = 0;
    if (x == 0) {
        store_u8(rev + n, 48);
        n = n + 1;
    }
    while (x > 0) {
        store_u8(rev + n, u8(48 + i32(x % 10)));
        n = n + 1;
        x = x / 10;
    }
    let i: i32 = n - 1;
    while (i >= 0) {
        store_u8(dst + pos, load_u8(rev + i));
        pos = pos + 1;
        i = i - 1;
    }
    store_u8(dst + pos, 0);
    return pos;
}
fn p7_exc_pending(env: ptr) : i32 {
    let f: fn(ptr) : i32 = p4_fn(env, 1824);
    return f(env);
}
// Call a no-arg String method (Class.getName on the exception
// class, Throwable.getMessage on the exception) and copy the
// result into dst (cap bytes incl. NUL; newlines flattened so
// the log stays one line). Leaves dst untouched on any failure
// and clears any secondary exception, so no pending exception
// survives. GetMethodID on the exception class finds the
// inherited Throwable.getMessage.
fn p7_exc_string(env: ptr, method_cls: ptr, receiver: ptr,
                 name: ptr, dst: ptr, cap: i32) : void {
    let z: ptr = 0;
    let mid: ptr = p4_method(env, method_cls, name,
                              "()Ljava/lang/String;");
    if (mid == z) { return; }
    let call_obj: fn(ptr, ptr, ptr, ptr) : ptr = p4_fn(env, 288);
    let str_obj: ptr = call_obj(env, receiver, mid, g_p7_args);
    if (p4_check(env) != 0 || str_obj == z) { return; }
    let get_chars: fn(ptr, ptr, ptr) : ptr = p4_fn(env, 1352);
    let chars: ptr = get_chars(env, str_obj, z);
    if (p4_check(env) != 0 || chars == z) { return; }
    let i: i32 = 0;
    while (i < cap - 1 && load_u8(chars + i) != 0) {
        let c: i32 = i32(load_u8(chars + i));
        if (c == 10 || c == 13) { c = 32; }
        store_u8(dst + i, u8(c));
        i = i + 1;
    }
    store_u8(dst + i, 0);
    let release: fn(ptr, ptr, ptr) : void = p4_fn(env, 1360);
    release(env, str_obj, chars);
    let bad: i32 = p4_check(env);
}
// Capture the pending exception's class name into g_p7_exc
// ("none" if no exception, "unknown" if the name lookup fails)
// and its getMessage() text into g_p7_exc_msg ("" if none; the
// ART VerifyError message names the rejected class/method and
// the reason, which the second P7a device run could not show),
// and clear the exception. This must run before p4_check, which
// clears without recording: that is how the first P7a device
// run lost its VerifyError and reported only "create FAILED".
// The throwable is captured first, then cleared, because most
// JNI calls are illegal with an exception pending.
fn p7_note_exc(env: ptr) : void {
    let z: ptr = 0;
    let pos: i32 = 0;
    pos = p7_copy_str(g_p7_exc_msg, 0, "");
    let occurred: fn(ptr) : ptr = p4_fn(env, 120);
    let exc: ptr = occurred(env);
    if (exc == z) {
        pos = p7_copy_str(g_p7_exc, 0, "none");
        return;
    }
    let clear: fn(ptr) : void = p4_fn(env, 136);
    clear(env);
    pos = p7_copy_str(g_p7_exc, 0, "unknown");
    let get_class: fn(ptr, ptr) : ptr = p4_fn(env, 248);
    let exc_cls: ptr = get_class(env, exc);
    if (p4_check(env) != 0 || exc_cls == z) { return; }
    let cls_cls: ptr = p4_find_class(env, "java/lang/Class");
    if (cls_cls != z) {
        p7_exc_string(env, cls_cls, exc_cls, "getName",
                      g_p7_exc, 256);
    }
    p7_exc_string(env, exc_cls, exc, "getMessage",
                  g_p7_exc_msg, 400);
    let bad: i32 = p4_check(env);
}
// Log one create-step failure with the captured exception class
// and message and return null, e.g. "p7 selftest: create <name>
// FAILED step=ctor exc=java.lang.VerifyError msg=Verifier
// rejected class ...". Bounded: exc <= 255, msg <= 399 chars.
fn p7_create_fail(peer_name: ptr, step: ptr) : ptr {
    let pos: i32 = 0;
    pos = p7_copy_str(g_p7_fail_buf, pos, "p7 selftest: create ");
    pos = p7_copy_str(g_p7_fail_buf, pos, peer_name);
    pos = p7_copy_str(g_p7_fail_buf, pos, " FAILED step=");
    pos = p7_copy_str(g_p7_fail_buf, pos, step);
    pos = p7_copy_str(g_p7_fail_buf, pos, " exc=");
    pos = p7_copy_str(g_p7_fail_buf, pos, g_p7_exc);
    pos = p7_copy_str(g_p7_fail_buf, pos, " msg=");
    pos = p7_copy_str(g_p7_fail_buf, pos, g_p7_exc_msg);
    p4_show_log(g_p7_fail_buf);
    let z: ptr = 0;
    return z;
}
// Log one leaf/selftest throw with the captured exception class
// and message (p7_note_exc must run first), e.g. "p7 selftest
// leaf <owner>.<member> threw exc=java.lang.AbstractMethodError
// msg=...". The P7d device run logged only "threw", which hid
// that an Error (not an Exception) escaped the source catch.
fn p7_threw_log(prefix: ptr) : void {
    let pos: i32 = 0;
    pos = p7_copy_str(g_p7_fail_buf, pos, prefix);
    pos = p7_copy_str(g_p7_fail_buf, pos, " threw exc=");
    pos = p7_copy_str(g_p7_fail_buf, pos, g_p7_exc);
    pos = p7_copy_str(g_p7_fail_buf, pos, " msg=");
    pos = p7_copy_str(g_p7_fail_buf, pos, g_p7_exc_msg);
    p4_show_log(g_p7_fail_buf);
}
fn p7_load_i32(p: ptr) : i32 {
    let v: i64 = i64(load_u8(p)) + i64(load_u8(p + 1)) * 256 +
        i64(load_u8(p + 2)) * 65536 + i64(load_u8(p + 3)) * 16777216;
    if (v >= 2147483648) { v = v - 4294967296; }
    return i32(v);
}
fn p7_store_i32(p: ptr, v: i32) : void {
    let x: i64 = i64(v);
    if (x < 0) { x = x + 4294967296; }
    store_u8(p, u8(x % 256));
    store_u8(p + 1, u8((x / 256) % 256));
    store_u8(p + 2, u8((x / 65536) % 256));
    store_u8(p + 3, u8((x / 16777216) % 256));
}
fn p7_handle_of(env: ptr, self: ptr) : i64 {
    let z: ptr = 0;
    if (env == z || self == z) { return 0; }
    let get_class: fn(ptr, ptr) : ptr = p4_fn(env, 248);
    let cls: ptr = get_class(env, self);
    if (p4_check(env) != 0 || cls == z) { return 0; }
    let get_field: fn(ptr, ptr, ptr, ptr) : ptr = p4_fn(env, 752);
    let fid: ptr = get_field(env, cls, "mNativeHandle", "J");
    if (p4_check(env) != 0 || fid == z) { return 0; }
    let get_long: fn(ptr, ptr, ptr) : i64 = p4_fn(env, 808);
    let handle: i64 = get_long(env, self, fid);
    let bad: i32 = p4_check(env);
    return handle;
}
fn p7_native_of(env: ptr, self: ptr) : ptr {
    let z: ptr = 0;
    let handle: i64 = p7_handle_of(env, self);
    if (handle < 1 || handle > 64) { return z; }
    return load_ptr(g_p7_native + i32((handle - 1) * 8));
}
fn p7_release_handle(env: ptr, handle: i64) : void {
    if (handle < 1 || handle > 64) { return; }
    let slot: i64 = handle - 1;
    let z: ptr = 0;
    store_i64(g_p7_native + i32(slot * 8), 0);
    let ref: ptr = load_ptr(g_p7_ref + i32(slot * 8));
    store_i64(g_p7_ref + i32(slot * 8), 0);
    if (ref != z) {
        let del: fn(ptr, ptr) : void = p4_fn(env, 176);
        del(env, ref);
        let bad: i32 = p4_check(env);
    }
}
fn p7_native_release(env: ptr, clazz: ptr, handle: i64) : void {
    p7_release_handle(env, handle);
}
fn p7_alloc_slot(native: ptr, ref: ptr) : i64 {
    let z: ptr = 0;
    let i: i64 = 0;
    while (i < 64) {
        if (load_ptr(g_p7_native + i32(i * 8)) == z) {
            *(g_p7_native + i32(i * 8)) = native;
            *(g_p7_ref + i32(i * 8)) = ref;
            return i + 1;
        }
        i = i + 1;
    }
    return 0;
}
fn p7_set_handle(env: ptr, self: ptr, handle: i64) : i32 {
    let z: ptr = 0;
    let get_class: fn(ptr, ptr) : ptr = p4_fn(env, 248);
    let cls: ptr = get_class(env, self);
    if (cls == z || p7_exc_pending(env) != 0) {
        p7_note_exc(env);
        return 0;
    }
    let get_field: fn(ptr, ptr, ptr, ptr) : ptr = p4_fn(env, 752);
    let fid: ptr = get_field(env, cls, "mNativeHandle", "J");
    if (fid == z || p7_exc_pending(env) != 0) {
        p7_note_exc(env);
        return 0;
    }
    let set_long: fn(ptr, ptr, ptr, i64) : void = p4_fn(env, 880);
    set_long(env, self, fid, handle);
    if (p7_exc_pending(env) != 0) {
        p7_note_exc(env);
        return 0;
    }
    return 1;
}
fn p7_register(env: ptr, cls: ptr, table: ptr, count: i32) : i32 {
    let f: fn(ptr, ptr, ptr, i32) : i32 = p4_fn(env, 1720);
    let r: i32 = f(env, cls, table, count);
    if (r != 0 || p7_exc_pending(env) != 0) {
        p7_note_exc(env);
        return 0;
    }
    return 1;
}
fn p7_native_set(table: ptr, i: i32, name: ptr, sig: ptr, fn_ptr: ptr) : void {
    let e: ptr = table + i * 24;
    *(e + 0) = name;
    *(e + 8) = sig;
    *(e + 16) = fn_ptr;
}
// Bit casts via a stack buffer + typed pointer (a union declared
// in the bootstrap TU would register into the lowering struct
// table that is restored away after parsing, so it cannot be used
// here; verified shape: f32 1.5 <-> 1069547520 under qemu).
fn p7_f32_bits(v: f32) : i64 { let buf: u8[8] = 0; let p: ptr = buf; let q: ptr<f32> = p; *q = v; return load_i64(p); }
fn p7_bits_f32(v: i64) : f32 { let buf: u8[8] = 0; let p: ptr = buf; store_i64(p, v); let q: ptr<f32> = p; return *q; }
fn p7_f64_bits(v: f64) : i64 { let buf: u8[8] = 0; let p: ptr = buf; let q: ptr<f64> = p; *q = v; return load_i64(p); }
fn p7_bits_f64(v: i64) : f64 { let buf: u8[8] = 0; let p: ptr = buf; store_i64(p, v); let q: ptr<f64> = p; return *q; }
// Reverse slot lookup: native half -> peer global ref (instance
// leaf glue entry; a native object with no peer half returns null
// and the glue logs + returns the zero value, never dereferences).
fn p7_ref_of_native(native: ptr) : ptr {
    let z: ptr = 0;
    if (native == z) { return z; }
    let i: i64 = 0;
    while (i < 64) {
        if (load_ptr(g_p7_native + i32(i * 8)) == native) {
            return load_ptr(g_p7_ref + i32(i * 8));
        }
        i = i + 1;
    }
    return z;
}
fn p7_jstring(env: ptr, text: ptr) : ptr {
    let z: ptr = 0;
    if (text == z) { return z; }
    let f: fn(ptr, ptr) : ptr = p4_fn(env, 1336);
    let r: ptr = f(env, text);
    let bad: i32 = p4_check(env);
    return r;
}
)AST";
    if (needStringDup) {
        out += R"AST(
// jstring -> owned NUL-terminated copy (arena allocation, matching
// the .t string model: no GC, no free).
fn p7_string_dup(env: ptr, str_obj: ptr) : ptr {
    let z: ptr = 0;
    if (str_obj == z) { return z; }
    let get_chars: fn(ptr, ptr, ptr) : ptr = p4_fn(env, 1352);
    let chars: ptr = get_chars(env, str_obj, z);
    if (p4_check(env) != 0 || chars == z) { return z; }
    let nbytes: i64 = 0;
    while (load_u8(chars + i32(nbytes)) != 0) { nbytes = nbytes + 1; }
    let copy: ptr = td_alloc(nbytes + 1);
    let i: i64 = 0;
    while (i < nbytes) {
        store_u8(copy + i32(i), load_u8(chars + i32(i)));
        i = i + 1;
    }
    store_u8(copy + i32(nbytes), 0);
    let release: fn(ptr, ptr, ptr) : void = p4_fn(env, 1360);
    release(env, str_obj, chars);
    let bad: i32 = p4_check(env);
    return copy;
}
)AST";
    }
    // Forwarding functions.
    for (size_t pi = 0; pi < peers.size(); ++pi) {
        const P7Peer& peer = peers[pi];
        for (const auto& pm : peer.methods) {
            out += "fn " + pm.glueFn + "(env: ptr, self: ptr";
            for (size_t i = 0; i < pm.astParams.size(); ++i)
                out += ", a" + std::to_string(i) + ": " + pm.astParams[i];
            out += ") : " + pm.astRet + " {\n";
            auto zeroRet = [&]() {
                if (pm.astRet == "bool") return std::string("false");
                if (pm.astRet == "f32") return std::string("f32(0.0)");
                if (pm.astRet == "f64") return std::string("0.0");
                return std::string("0");
            };
            if (pm.isEventNoHandler) {
                if (pm.astRet != "void")
                    out += "    return " + zeroRet() + ";\n";
                else
                    out += "    return;\n";
            } else if (pm.isDeclaredTrap) {
                out += "    p4_show_log(\"p7 @code member " +
                       p4EscapeAstString(peer.tName + "." + pm.dexName) +
                       " not degraded yet (P7d)\");\n";
                if (pm.astRet != "void")
                    out += "    return " + zeroRet() + ";\n";
            } else if (pm.isAccessor) {
                // Accessor for one .t field; find its offset/type.
                std::string fieldName = pm.dexName.substr(9);
                const P7PeerField* field = nullptr;
                for (const auto& f : peer.fields)
                    if (!f.isJavaField && f.name == fieldName)
                        field = &f;
                std::string off = std::to_string(field->offset);
                if (!field->globalName.empty()) {
                    const std::string& d = field->descriptor;
                    if (pm.astRet != "void") {
                        if (d == "Ljava/lang/String;")
                            out += "    return p7_jstring(env, " +
                                   field->globalName + ");\n";
                        else
                            out += "    return " + field->globalName +
                                   ";\n";
                    } else {
                        if (d == "Ljava/lang/String;")
                            out += "    " + field->globalName +
                                   " = p7_string_dup(env, a0);\n";
                        else
                            out += "    " + field->globalName +
                                   " = a0;\n";
                    }
                    out += "}\n";
                    continue;
                }
                out += "    let native: ptr = p7_native_of(env, self);\n"
                       "    let z: ptr = 0;\n";
                if (pm.astRet != "void") {
                    out += "    if (native == z) { return " + zeroRet() +
                           "; }\n";
                    const std::string& d = field->descriptor;
                    if (d == "I" || d == "B" || d == "S" || d == "C")
                        out += "    return p7_load_i32(native + " + off +
                               ");\n";
                    else if (d == "J")
                        out += "    return load_i64(native + " + off +
                               ");\n";
                    else if (d == "F")
                        out += "    return p7_bits_f32(i64(p7_load_i32("
                               "native + " + off + ")));\n";
                    else if (d == "D")
                        out += "    return p7_bits_f64(load_i64(native + " +
                               off + "));\n";
                    else if (d == "Ljava/lang/String;")
                        out += "    return p7_jstring(env, load_ptr("
                               "native + " + off + "));\n";
                    else if (d == "Z")
                        out += "    if (load_u8(native + " + off +
                               ") != 0) { return true; }\n"
                               "    return false;\n";
                    else
                        out += "    return load_ptr(native + " + off +
                               ");\n";
                } else {
                    out += "    if (native == z) { return; }\n";
                    const std::string& d = field->descriptor;
                    if (d == "I" || d == "B" || d == "S" || d == "C")
                        out += "    p7_store_i32(native + " + off +
                               ", a0);\n";
                    else if (d == "J")
                        out += "    store_i64(native + " + off +
                               ", a0);\n";
                    else if (d == "F")
                        out += "    p7_store_i32(native + " + off +
                               ", i32(p7_f32_bits(a0)));\n";
                    else if (d == "D")
                        out += "    store_i64(native + " + off +
                               ", p7_f64_bits(a0));\n";
                    else if (d == "Ljava/lang/String;")
                        out += "    *(native + " + off +
                               ") = p7_string_dup(env, a0);\n";
                    else if (d == "Z")
                        out += "    if (a0) { store_u8(native + " + off +
                               ", 1); } else { store_u8(native + " + off +
                               ", 0); }\n";
                    else
                        out += "    *(native + " + off + ") = a0;\n";
                }
            } else {
                // Forward to the .t method; String parameters cross
                // as owned copies, String results as jstrings.
                std::string callArgs;
                if (!pm.isStatic) {
                    out += "    let native: ptr = p7_native_of(env, "
                           "self);\n    let z: ptr = 0;\n";
                    if (pm.astRet != "void")
                        out += "    if (native == z) { return " +
                               zeroRet() + "; }\n";
                    else
                        out += "    if (native == z) { return; }\n";
                    callArgs = "native";
                }
                for (size_t i = 0; i < pm.astParams.size(); ++i) {
                    std::string arg = "a" + std::to_string(i);
                    if (i < pm.paramDescs.size() &&
                        pm.paramDescs[i] == "Ljava/lang/String;") {
                        out += "    let s" + std::to_string(i) +
                               ": ptr = p7_string_dup(env, " + arg +
                               ");\n";
                        arg = "s" + std::to_string(i);
                    }
                    if (!callArgs.empty()) callArgs += ", ";
                    callArgs += arg;
                }
                // Call through a descriptor-typed function pointer:
                // the native .t signature may spell 文本 as
                // Ty::string or arrays as element-typed ptr, which
                // .ast cannot name; representation is one word.
                std::string fnSig = "fn(";
                bool sigFirst = true;
                if (!pm.isStatic) { fnSig += "ptr"; sigFirst = false; }
                for (const std::string& ap : pm.astParams) {
                    if (!sigFirst) fnSig += ", ";
                    sigFirst = false;
                    fnSig += ap;
                }
                fnSig += ") : " + pm.astRet;
                out += "    let call_fwd: " + fnSig + " = ptr(" +
                       pm.symbol + ");\n";
                if (pm.retDesc == "Ljava/lang/String;") {
                    out += "    let text: ptr = call_fwd(" + callArgs +
                           ");\n"
                           "    return p7_jstring(env, text);\n";
                } else if (pm.astRet != "void") {
                    out += "    return call_fwd(" + callArgs + ");\n";
                } else {
                    out += "    call_fwd(" + callArgs + ");\n";
                }
            }
            out += "}\n";
        }
    }
    // Per-peer class globals, registration, creation.
    for (size_t pi = 0; pi < peers.size(); ++pi) {
        const P7Peer& peer = peers[pi];
        std::string idx = std::to_string(pi);
        size_t tableEntries = peer.methods.size() + 1;  // +nativeRelease
        out += "let g_p7_class_" + idx + ": ptr = 0;\n";
        out += "let g_p7_table_" + idx + ": u8[" +
               std::to_string(tableEntries * 24) + "] = 0;\n";
        // Registration and creation log every failure step with
        // the pending exception's class name (p7_note_exc before
        // any p4_check clears it).
        std::string failName = "\"" + p4EscapeAstString(peer.tName) +
                               "\"";
        out += "fn p7_register_" + idx + "(env: ptr) : i32 {\n"
               "    let z: ptr = 0;\n"
               "    if (g_p7_class_" + idx + " != z) { return 1; }\n"
               "    let find_class: fn(ptr, ptr) : ptr = "
               "p4_fn(env, 48);\n"
               "    let cls: ptr = find_class(env, \"" +
               peer.binaryName + "\");\n"
               "    if (cls == z || p7_exc_pending(env) != 0) {\n"
               "        p7_note_exc(env);\n"
               "        p4_show_log(\"p7 peer " + peer.tName +
               " class not found\");\n"
               "        return 0;\n"
               "    }\n"
               "    let new_global: fn(ptr, ptr) : ptr = p4_fn(env, 168);\n"
               "    let gcls: ptr = new_global(env, cls);\n"
               "    if (gcls == z || p7_exc_pending(env) != 0) {\n"
               "        p7_note_exc(env);\n"
               "        return 0;\n"
               "    }\n"
               "    let t: ptr = g_p7_table_" + idx + ";\n";
        out += "    p7_native_set(t, 0, \"nativeRelease\", \"(J)V\", "
               "ptr(p7_native_release));\n";
        for (size_t mi = 0; mi < peer.methods.size(); ++mi) {
            const P7PeerMethod& pm = peer.methods[mi];
            out += "    p7_native_set(t, " + std::to_string(mi + 1) +
                   ", \"" + p4EscapeAstString(pm.dexName) + "\", \"" +
                   pm.descriptor + "\", ptr(" + pm.glueFn + "));\n";
        }
        out += "    if (p7_register(env, gcls, t, " +
               std::to_string(tableEntries) + ") == 0) {\n"
               "        p4_show_log(\"p7 peer " + peer.tName +
               " RegisterNatives FAILED\");\n"
               "        return 0;\n"
               "    }\n"
               "    g_p7_class_" + idx + " = gcls;\n"
               "    p4_show_log(\"p7 peer " + peer.tName +
               " registered " + peer.binaryName + "\");\n"
               "    return 1;\n"
               "}\n";
        out += "fn p7_create_" + idx +
               "(env: ptr, native_in: ptr) : ptr {\n"
               "    let z: ptr = 0;\n"
               "    if (p7_register_" + idx + "(env) == 0) {\n"
               "        return p7_create_fail(" + failName +
               ", \"register\");\n"
               "    }\n"
               "    let cls: ptr = g_p7_class_" + idx + ";\n"
               "    let get_method: fn(ptr, ptr, ptr, ptr) : ptr = "
               "p4_fn(env, 264);\n"
               "    let ctor: ptr = get_method(env, cls, \"<init>\", "
               "\"()V\");\n"
               "    if (ctor == z || p7_exc_pending(env) != 0) {\n"
               "        p7_note_exc(env);\n"
               "        return p7_create_fail(" + failName +
               ", \"ctor\");\n"
               "    }\n"
               "    let new_object: fn(ptr, ptr, ptr, ptr) : ptr = "
               "p4_fn(env, 240);\n"
               "    let peer: ptr = new_object(env, cls, ctor, "
               "g_p7_args);\n"
               "    if (peer == z || p7_exc_pending(env) != 0) {\n"
               "        p7_note_exc(env);\n"
               "        return p7_create_fail(" + failName +
               ", \"new-object\");\n"
               "    }\n"
               + "    let native: ptr = native_in;\n"
               + (peer.newSymbol.empty()
                    ? std::string("")
                    : "    if (native == z) { native = " +
                          peer.newSymbol + "(); }\n")
               + "    if (native == z && " +
               (peer.newSymbol.empty() ? "0" : "1") + " == 1) {\n"
               "        p7_note_exc(env);\n"
               "        return p7_create_fail(" + failName +
               ", \"native-alloc\");\n"
               "    }\n"
               "    let new_global: fn(ptr, ptr) : ptr = p4_fn(env, 168);\n"
               "    let ref: ptr = new_global(env, peer);\n"
               "    if (ref == z || p7_exc_pending(env) != 0) {\n"
               "        p7_note_exc(env);\n"
               "        return p7_create_fail(" + failName +
               ", \"global-ref\");\n"
               "    }\n"
               "    let handle: i64 = p7_alloc_slot(native, ref);\n"
               "    if (handle == 0) {\n"
               "        let del: fn(ptr, ptr) : void = p4_fn(env, 176);\n"
               "        del(env, ref);\n"
               "        p7_note_exc(env);\n"
               "        return p7_create_fail(" + failName +
               ", \"slot\");\n"
               "    }\n"
               "    if (p7_set_handle(env, peer, handle) == 0) {\n"
               "        p7_release_handle(env, handle);\n"
               "        return p7_create_fail(" + failName +
               ", \"set-handle\");\n"
               "    }\n"
               "    return peer;\n"
               "}\n";
    }

    // P7b leaf glue: native .t method -> JNI call into the degraded
    // DEX leaf body on the peer/holder class. Instance leaves need a
    // peer-backed receiver (slot reverse lookup); a native object
    // with no peer half logs and returns the zero value (recorded
    // limitation, never a wild dereference). Proxy leaves pass self
    // as the holder's first (receiver) argument. String parameters
    // cross as jstrings, String results as owned copies.
    auto descParams = [](const std::string& descriptor) {
        std::vector<std::string> params;
        size_t i = 1;
        while (i < descriptor.size() && descriptor[i] != ')') {
            size_t start = i;
            while (i < descriptor.size() && descriptor[i] == '[') i++;
            if (i < descriptor.size() && descriptor[i] == 'L') {
                while (i < descriptor.size() && descriptor[i] != ';') i++;
                i++;
            } else {
                i++;
            }
            params.push_back(descriptor.substr(start, i - start));
        }
        return params;
    };
    for (size_t pi = 0; pi < peers.size(); ++pi) {
        const P7Peer& peer = peers[pi];
        std::string idx = std::to_string(pi);
        for (const P7LeafGlue& glue : peer.leafGlues) {
            std::string astRet = p7AstTypeOfDesc(glue.retDesc);
            std::string zero = astRet == "bool" ? "false"
                               : astRet == "f32" ? "f32(0.0)"
                               : astRet == "f64" ? "0.0"
                                                 : "0";
            auto failRet = [&]() {
                return astRet == "void"
                           ? std::string("return;")
                           : "return " + zero + ";";
            };
            out += "fn " + glue.glueFn + "(";
            bool first = true;
            if (glue.hasSelf) { out += "self: ptr"; first = false; }
            for (size_t i = 0; i < glue.paramDescs.size(); ++i) {
                if (!first) out += ", ";
                first = false;
                out += "a" + std::to_string(i) + ": " +
                       p7AstTypeOfDesc(glue.paramDescs[i]);
            }
            out += ") : " + astRet + " {\n";
            out += "    let env: ptr = g_p4_env;\n"
                   "    let z: ptr = 0;\n"
                   "    if (env == z) { p4_show_log(\"p7 leaf " +
                   p4EscapeAstString(glue.owner + "." + glue.member) +
                   ": no JNIEnv\"); " + failRet() + " }\n"
                   "    if (p7_register_" + idx + "(env) == 0) { " +
                   failRet() + " }\n"
                   "    let cls: ptr = g_p7_class_" + idx + ";\n";
            // Method lookup.
            if (glue.isStatic) {
                out += "    let get_static: fn(ptr, ptr, ptr, ptr) : "
                       "ptr = p4_fn(env, 904);\n"
                       "    let m: ptr = get_static(env, cls, \"" +
                       p4EscapeAstString(glue.dexName) + "\", \"" +
                       glue.descriptor + "\");\n"
                       "    if (m == z || p7_exc_pending(env) != 0) {\n"
                       "        p7_note_exc(env);\n"
                       "        p4_show_log(\"p7 leaf " +
                       p4EscapeAstString(glue.owner + "." +
                                         glue.member) +
                       ": method not found\");\n"
                       "        " + failRet() + "\n"
                       "    }\n";
            } else {
                out += "    let m: ptr = p4_method(env, cls, \"" +
                       p4EscapeAstString(glue.dexName) + "\", \"" +
                       glue.descriptor + "\");\n"
                       "    if (m == z) { p4_show_log(\"p7 leaf " +
                       p4EscapeAstString(glue.owner + "." +
                                         glue.member) +
                       ": method not found\"); " + failRet() + " }\n";
            }
            // Receiver for instance (non-proxy) leaves. A
            // native-created object (no peer half yet) gets one
            // attached lazily around the existing native half, so
            // @code field state lives on the peer from then on.
            if (!glue.isStatic) {
                out += "    let receiver: ptr = p7_ref_of_native(self);\n"
                       "    if (receiver == z && self != z) {\n"
                       "        receiver = p7_create_" + idx +
                       "(env, self);\n"
                       "    }\n"
                       "    if (receiver == z) {\n"
                       "        p4_show_log(\"p7 leaf " +
                       p4EscapeAstString(glue.owner + "." +
                                         glue.member) +
                       ": no peer-backed receiver\");\n"
                       "        " + failRet() + "\n"
                       "    }\n";
            }
            // Pack jvalue arguments (8-byte slots).
            int slot = 0;
            auto pack = [&](const std::string& desc,
                            const std::string& expr, bool isSelf) {
                std::string at = "g_p7_args + " +
                                 std::to_string(slot * 8);
                slot++;
                if (desc == "Z") {
                    if (isSelf)
                        return "    store_i64(" + at +
                               ", i64(self));\n";
                    return "    if (" + expr + ") { store_i64(" + at +
                           ", 1); } else { store_i64(" + at +
                           ", 0); }\n";
                }
                if (desc == "J")
                    return "    store_i64(" + at + ", " +
                           (isSelf ? std::string("i64(self)") : expr) +
                           ");\n";
                if (desc == "F")
                    return isSelf
                               ? "    store_i64(" + at +
                                     ", i64(self));\n"
                               : "    store_i64(" + at +
                                     ", p7_f32_bits(" + expr + "));\n";
                if (desc == "D")
                    return isSelf
                               ? "    store_i64(" + at +
                                     ", i64(self));\n"
                               : "    store_i64(" + at +
                                     ", p7_f64_bits(" + expr + "));\n";
                if (desc == "Ljava/lang/String;")
                    return "    *(" + at + ") = p7_jstring(env, " +
                           expr + ");\n";
                if (desc == "I" || desc == "B" || desc == "S" ||
                    desc == "C")
                    return "    store_i64(" + at + ", i64(" +
                           (isSelf ? std::string("i32(self)") : expr) +
                           "));\n";
                return "    *(" + at + ") = " + expr + ";\n";
            };
            if (glue.ownerIsProxy && glue.hasSelf) {
                std::vector<std::string> dp = descParams(glue.descriptor);
                std::string recvDesc = dp.empty() ? "Ljava/lang/Object;"
                                                  : dp[0];
                out += pack(recvDesc, "self", true);
            }
            for (size_t i = 0; i < glue.paramDescs.size(); ++i)
                out += pack(glue.paramDescs[i],
                            "a" + std::to_string(i), false);
            // Call by return descriptor.
            struct CallInfo { const char* astType; int instOff; int statOff; };
            CallInfo ci{"void", 504, 1144};
            const std::string& rd = glue.retDesc;
            if (rd == "Z") ci = {"i32", 312, 952};
            else if (rd == "B") ci = {"i32", 336, 976};
            else if (rd == "C") ci = {"i32", 360, 1000};
            else if (rd == "S") ci = {"i32", 384, 1024};
            else if (rd == "I") ci = {"i32", 408, 1048};
            else if (rd == "J") ci = {"i64", 432, 1072};
            else if (rd == "F") ci = {"f32", 456, 1096};
            else if (rd == "D") ci = {"f64", 480, 1120};
            else if (rd != "V") ci = {"ptr", 288, 928};
            std::string target = glue.isStatic ? "cls" : "receiver";
            int off = glue.isStatic ? ci.statOff : ci.instOff;
            out += "    let call_leaf: fn(ptr, ptr, ptr, ptr) : " +
                   std::string(ci.astType) + " = p4_fn(env, " +
                   std::to_string(off) + ");\n";
            if (rd == "V") {
                out += "    call_leaf(env, " + target +
                       ", m, g_p7_args);\n"
                       "    if (p7_exc_pending(env) != 0) {\n"
                       "        p7_note_exc(env);\n"
                       "        p7_threw_log(\"p7 leaf " +
                       p4EscapeAstString(glue.owner + "." +
                                         glue.member) +
                       "\");\n"
                       "    }\n"
                       "    return;\n";
            } else {
                out += "    let got: " + std::string(ci.astType) +
                       " = call_leaf(env, " + target +
                       ", m, g_p7_args);\n"
                       "    if (p7_exc_pending(env) != 0) {\n"
                       "        p7_note_exc(env);\n"
                       "        p7_threw_log(\"p7 leaf " +
                       p4EscapeAstString(glue.owner + "." +
                                         glue.member) +
                       "\");\n"
                       "        " + failRet() + "\n"
                       "    }\n";
                if (rd == "Z")
                    out += "    if (got != 0) { return true; }\n"
                           "    return false;\n";
                else if (rd == "Ljava/lang/String;")
                    out += "    return p7_string_dup(env, got);\n";
                else
                    out += "    return got;\n";
            }
            out += "}\n";
        }
    }
    // One reused local: a let per peer would hit the .ast
    // local-declaration limit (500) at stdlib scale (253 peers).
    out += "fn p7_peer_register_all(env: ptr) : void {\n"
           "    let z: ptr = 0;\n"
           "    let ok: i32 = 0;\n"
           "    if (env == z) { return; }\n";
    for (size_t pi = 0; pi < peers.size(); ++pi)
        out += "    ok = p7_register_" + std::to_string(pi) +
               "(env);\n";
    out += "}\n";
    // Generic self-test: register each peer; holder peers (proxy
    // owners) and static-only peers get registration + static leaf
    // calls, instance peers are created, round-trip field accessors
    // and Java fields, call forwarded methods and degraded leaves
    // with argument 2 ("Aster" for String, null for references,
    // 2.0 for float/double), then release and verify the handle is
    // dead. Returns sum*100 + checks (sum = forwarded integer
    // method results; leaf results are checked for exceptions and
    // counted, not summed, so colour-style leaves cannot overflow
    // the score).
    // Per-peer self-test functions: one giant function would hit
    // the .ast local-declaration limit on stdlib-scale programs.
    out += "let g_p7_selftest_sum: i32 = 0;\n"
           "let g_p7_selftest_checks: i32 = 0;\n";
    // JNI Call*MethodA offsets by return descriptor (instance /
    // static), JNINativeInterface order; see header table.
    auto callOffsets = [](const std::string& rd, int& inst, int& stat,
                          std::string& astType) {
        inst = 504; stat = 1144; astType = "void";
        if (rd == "Z") { inst = 312; stat = 952; astType = "i32"; }
        else if (rd == "B") { inst = 336; stat = 976; astType = "i32"; }
        else if (rd == "C") { inst = 360; stat = 1000; astType = "i32"; }
        else if (rd == "S") { inst = 384; stat = 1024; astType = "i32"; }
        else if (rd == "I") { inst = 408; stat = 1048; astType = "i32"; }
        else if (rd == "J") { inst = 432; stat = 1072; astType = "i64"; }
        else if (rd == "F") { inst = 456; stat = 1096; astType = "f32"; }
        else if (rd == "D") { inst = 480; stat = 1120; astType = "f64"; }
        else if (rd != "V") { inst = 288; stat = 928; astType = "ptr"; }
    };
    auto packDummy = [&](const std::vector<std::string>& descs) {
        std::string code;
        for (size_t ai = 0; ai < descs.size(); ++ai) {
            std::string at = "g_p7_args + " + std::to_string(ai * 8);
            const std::string& d = descs[ai];
            if (d == "Ljava/lang/String;")
                code += "    *(" + at +
                        ") = p7_jstring(env, \"Aster\");\n";
            else if (d == "F")
                code += "    store_i64(" + at +
                        ", p7_f32_bits(f32(2.0)));\n";
            else if (d == "D")
                code += "    store_i64(" + at +
                        ", p7_f64_bits(2.0));\n";
            else if (d == "Z")
                code += "    store_i64(" + at + ", 1);\n";
            else if (!d.empty() && (d[0] == 'L' || d[0] == '['))
                code += "    store_i64(" + at + ", 0);\n";
            else
                code += "    store_i64(" + at + ", 2);\n";
        }
        return code;
    };
    for (size_t pi = 0; pi < peers.size(); ++pi) {
        const P7Peer& peer = peers[pi];
        std::string idx = std::to_string(pi);
        bool instancePeer = !peer.isHolder && !peer.isAbstract &&
                            !peer.newSymbol.empty();
        out += "fn p7_selftest_" + idx + "(env: ptr) : i32 {\n"
               "    let z: ptr = 0;\n"
               "    let sum: i32 = g_p7_selftest_sum;\n"
               "    let checks: i32 = g_p7_selftest_checks;\n"
               "    if (1 == 1) {\n";
        if (!instancePeer) {
            out += "    if (p7_register_" + idx + "(env) == 0) { "
                   "return -2; }\n"
                   "    checks = checks + 1;\n"
                   "    let cls: ptr = g_p7_class_" + idx + ";\n";
        } else {
            out += "    let peer: ptr = p7_create_" + idx +
                   "(env, z);\n"
                   "    if (peer == z) { return -2; }\n"
                   "    checks = checks + 1;\n"
                   "    let cls: ptr = g_p7_class_" + idx + ";\n";
            if (peer.superBinary != "java/lang/Object") {
                out += "    let super_cls: ptr = p4_find_class(env, \"" +
                       peer.superBinary + "\");\n"
                       "    if (super_cls == z) { return -3; }\n"
                       "    let assignable: fn(ptr, ptr, ptr) : i32 = "
                       "p4_fn(env, 88);\n"
                       "    if (assignable(env, cls, super_cls) == 0) {\n"
                       "        p4_show_log(\"p7 selftest: " + peer.tName +
                       " not assignable to " + peer.superBinary + "\");\n"
                       "        return -4;\n"
                       "    }\n"
                       "    let bad_super: i32 = p4_check(env);\n"
                       "    checks = checks + 1;\n";
            }
            // .t field accessor round-trips (set 40, get 40, then
            // restore the original value; scalar descriptors only,
            // String/reference accessors are exercised through
            // leaf/forwarded calls). The restore matters: the
            // P7b device run failed with score 8416 instead of the
            // expected 416 because the probe value 40 stayed in
            // the field and the forwarded 增加(2)/取值 then
            // returned 42/42 (sum 84) instead of 2/2 (sum 4).
            // A self-test probe must not pollute the state later
            // checks (and their expected score) depend on.
            for (const auto& field : peer.fields) {
                if (field.isJavaField) continue;
                const std::string& d = field.descriptor;
                if (d != "I" && d != "J" && d != "Z" && d != "B" &&
                    d != "S" && d != "C" && d != "F" && d != "D")
                    continue;
                std::string setDesc = "(" + d + ")V";
                std::string getDesc = "()" + d;
                out += "    if (1 == 1) {\n"
                       "    let set_m: ptr = p4_method(env, cls, "
                       "\"nativeSet" + p4EscapeAstString(field.name) +
                       "\", \"" + setDesc + "\");\n"
                       "    let get_m: ptr = p4_method(env, cls, "
                       "\"nativeGet" + p4EscapeAstString(field.name) +
                       "\", \"" + getDesc + "\");\n"
                       "    if (set_m == z || get_m == z) { return -5; }\n";
                int inst, stat;
                std::string astType;
                callOffsets(d, inst, stat, astType);
                out += "    let call_get: fn(ptr, ptr, ptr, ptr) : " +
                       astType + " = p4_fn(env, " +
                       std::to_string(inst) + ");\n"
                       "    let orig: " + astType +
                       " = call_get(env, peer, get_m, g_p7_args);\n"
                       "    if (p4_check(env) != 0) { return -6; }\n";
                if (d == "Z")
                    out += "    store_i64(g_p7_args + 0, 1);\n";
                else if (d == "F")
                    out += "    store_i64(g_p7_args + 0, "
                           "p7_f32_bits(f32(40.0)));\n";
                else if (d == "D")
                    out += "    store_i64(g_p7_args + 0, "
                           "p7_f64_bits(40.0));\n";
                else
                    out += "    store_i64(g_p7_args + 0, 40);\n";
                out += "    p4_call_void(env, peer, set_m, g_p7_args);\n";
                out += "    let got: " + astType +
                       " = call_get(env, peer, get_m, g_p7_args);\n";
                if (d == "Z")
                    out += "    if (p4_check(env) != 0 || got == 0) { "
                           "return -6; }\n";
                else if (d == "F")
                    out += "    if (p4_check(env) != 0 || got != f32(40.0)) { "
                           "return -6; }\n";
                else if (d == "D")
                    out += "    if (p4_check(env) != 0 || got != 40.0) { "
                           "return -6; }\n";
                else
                    out += "    if (p4_check(env) != 0 || got != 40) { "
                           "return -6; }\n";
                // Restore the original field value (probe must not
                // pollute later forwarded/leaf checks).
                if (d == "Z")
                    out += "    if (orig != 0) { store_i64(g_p7_args + 0, "
                           "1); } else { store_i64(g_p7_args + 0, 0); }\n";
                else if (d == "F")
                    out += "    store_i64(g_p7_args + 0, "
                           "p7_f32_bits(orig));\n";
                else if (d == "D")
                    out += "    store_i64(g_p7_args + 0, "
                           "p7_f64_bits(orig));\n";
                else if (d == "J")
                    out += "    store_i64(g_p7_args + 0, orig);\n";
                else
                    out += "    store_i64(g_p7_args + 0, i64(orig));\n";
                out += "    p4_call_void(env, peer, set_m, g_p7_args);\n"
                       "    if (p4_check(env) != 0) { return -6; }\n"
                       "    checks = checks + 1;\n    }\n";
            }
            // Java field round-trips via JNI field access (set 7,
            // then restore the original value, same no-pollution
            // rule as the accessor round-trip above).
            for (const auto& field : peer.fields) {
                if (!field.isJavaField || field.isStatic) continue;
                const std::string& d = field.descriptor;
                if (d != "I" && d != "J" && d != "Z") continue;
                out += "    if (1 == 1) {\n"
                       "    let get_field: fn(ptr, ptr, ptr, ptr) : ptr = "
                       "p4_fn(env, 752);\n"
                       "    let fid: ptr = get_field(env, cls, \"" +
                       p4EscapeAstString(field.name) + "\", \"" + d +
                       "\");\n"
                       "    if (p4_check(env) != 0 || fid == z) { "
                       "return -7; }\n";
                if (d == "I") {
                    out += "    let set_int: fn(ptr, ptr, ptr, i32) : void "
                           "= p4_fn(env, 872);\n"
                           "    let get_int: fn(ptr, ptr, ptr) : i32 = "
                           "p4_fn(env, 800);\n"
                           "    let orig: i32 = get_int(env, peer, fid);\n"
                           "    set_int(env, peer, fid, 7);\n"
                           "    if (get_int(env, peer, fid) != 7) { "
                           "return -8; }\n"
                           "    set_int(env, peer, fid, orig);\n";
                } else if (d == "J") {
                    out += "    let set_long: fn(ptr, ptr, ptr, i64) : void "
                           "= p4_fn(env, 880);\n"
                           "    let get_long: fn(ptr, ptr, ptr) : i64 = "
                           "p4_fn(env, 808);\n"
                           "    let orig: i64 = get_long(env, peer, fid);\n"
                           "    set_long(env, peer, fid, 7);\n"
                           "    if (get_long(env, peer, fid) != 7) { "
                           "return -8; }\n"
                           "    set_long(env, peer, fid, orig);\n";
                } else {
                    out += "    let set_bool: fn(ptr, ptr, ptr, i32) : void "
                           "= p4_fn(env, 840);\n"
                           "    let get_bool: fn(ptr, ptr, ptr) : i32 = "
                           "p4_fn(env, 768);\n"
                           "    let orig: i32 = get_bool(env, peer, fid);\n"
                           "    set_bool(env, peer, fid, 1);\n"
                           "    if (get_bool(env, peer, fid) == 0) { "
                           "return -8; }\n"
                           "    set_bool(env, peer, fid, orig);\n";
                }
                out += "    let bad_field: i32 = p4_check(env);\n"
                       "    checks = checks + 1;\n    }\n";
            }
        }
        // Forwarded .t method calls (instance and static).
        for (const auto& pm : peer.methods) {
            if (pm.isAccessor || pm.isDeclaredTrap ||
                pm.isEventNoHandler)
                continue;
            if (!instancePeer && !pm.isStatic) continue;
            out += "    if (1 == 1) {\n";
            if (pm.isStatic) {
                out += "    let get_static: fn(ptr, ptr, ptr, ptr) : ptr "
                       "= p4_fn(env, 904);\n"
                       "    let m: ptr = get_static(env, cls, \"" +
                       p4EscapeAstString(pm.dexName) + "\", \"" +
                       pm.descriptor + "\");\n"
                       "    if (m == z || p7_exc_pending(env) != 0) { "
                       "p7_note_exc(env); return -9; }\n";
            } else {
                out += "    let m: ptr = p4_method(env, cls, \"" +
                       p4EscapeAstString(pm.dexName) + "\", \"" +
                       pm.descriptor + "\");\n"
                       "    if (m == z) { return -9; }\n";
            }
            out += packDummy(pm.paramDescs);
            int inst, stat;
            std::string astType;
            callOffsets(pm.retDesc, inst, stat, astType);
            std::string target = pm.isStatic ? "cls" : "peer";
            out += "    let call_m: fn(ptr, ptr, ptr, ptr) : " + astType +
                   " = p4_fn(env, " +
                   std::to_string(pm.isStatic ? stat : inst) + ");\n";
            if (astType == "void") {
                out += "    call_m(env, " + target + ", m, g_p7_args);\n"
                       "    if (p4_check(env) != 0) { return -10; }\n";
            } else {
                out += "    let got: " + astType + " = call_m(env, " +
                       target + ", m, g_p7_args);\n"
                       "    if (p4_check(env) != 0) { return -10; }\n";
                if (pm.retDesc == "I" || pm.retDesc == "B" ||
                    pm.retDesc == "S" || pm.retDesc == "C")
                    out += "    sum = sum + got;\n";
                else if (pm.retDesc == "J")
                    out += "    sum = sum + i32(got);\n";
                else if (pm.retDesc == "Z")
                    out += "    if (got != 0) { sum = sum + 1; }\n";
            }
            out += "    checks = checks + 1;\n    }\n";
        }
        // Degraded leaf calls. Holder leaves take a receiver we do
        // not have here, so they are registration-checked only.
        if (!peer.isHolder) {
            for (const P7LeafGlue& glue : peer.leafGlues) {
                if (glue.kind == "code-member") continue;
                if (!instancePeer && !glue.isStatic) continue;
                out += "    if (1 == 1) {\n";
                if (glue.isStatic) {
                    out += "    let get_static: fn(ptr, ptr, ptr, ptr) : "
                           "ptr = p4_fn(env, 904);\n"
                           "    let m: ptr = get_static(env, cls, \"" +
                           p4EscapeAstString(glue.dexName) + "\", \"" +
                           glue.descriptor + "\");\n"
                           "    if (m == z || p7_exc_pending(env) != 0) { "
                           "p7_note_exc(env); return -14; }\n";
                } else {
                    out += "    let m: ptr = p4_method(env, cls, \"" +
                           p4EscapeAstString(glue.dexName) + "\", \"" +
                           glue.descriptor + "\");\n"
                           "    if (m == z) { return -14; }\n";
                }
                out += packDummy(glue.paramDescs);
                int inst, stat;
                std::string astType;
                callOffsets(glue.retDesc, inst, stat, astType);
                std::string target = glue.isStatic ? "cls" : "peer";
                out += "    let call_leaf: fn(ptr, ptr, ptr, ptr) : " +
                       astType + " = p4_fn(env, " +
                       std::to_string(glue.isStatic ? stat : inst) +
                       ");\n";
                if (astType == "void") {
                    out += "    call_leaf(env, " + target +
                           ", m, g_p7_args);\n";
                } else {
                    out += "    let got: " + astType +
                           " = call_leaf(env, " + target +
                           ", m, g_p7_args);\n";
                }
                out += "    if (p7_exc_pending(env) != 0) {\n"
                       "        p7_note_exc(env);\n"
                       "        p7_threw_log(\"p7 selftest leaf " +
                       p4EscapeAstString(glue.owner + "." + glue.member) +
                       "\");\n"
                       "        return -15;\n"
                       "    }\n"
                       "    checks = checks + 1;\n    }\n";
            }
        }
        if (instancePeer) {
            // Explicit release, then the handle must read dead and a
            // forwarded accessor must return the zero value.
            out += "    if (1 == 1) {\n"
                   "    let rel: ptr = p4_method(env, cls, \"release\", "
                   "\"()V\");\n"
                   "    if (rel == z) { return -11; }\n"
                   "    p4_call_void(env, peer, rel, g_p7_args);\n"
                   "    if (p7_handle_of(env, peer) != 0) { return -12; }\n"
                   "    checks = checks + 1;\n";
            for (const auto& field : peer.fields) {
                if (field.isJavaField || field.descriptor != "I")
                    continue;
                out += "    let get_m: ptr = p4_method(env, cls, "
                       "\"nativeGet" + p4EscapeAstString(field.name) +
                       "\", \"()I\");\n"
                       "    let call_int: fn(ptr, ptr, ptr, ptr) : i32 = "
                       "p4_fn(env, 408);\n"
                       "    if (call_int(env, peer, get_m, g_p7_args) != 0) "
                       "{ return -13; }\n"
                       "    let bad_dead: i32 = p4_check(env);\n"
                       "    checks = checks + 1;\n";
                break;
            }
            out += "    }\n";
        }
        out += "    }\n"
               "    g_p7_selftest_sum = sum;\n"
               "    g_p7_selftest_checks = checks;\n"
               "    return 0;\n"
               "}\n";
    }
    out += "fn p7_peer_selftest() : i32 {\n"
           "    let env: ptr = g_p4_env;\n"
           "    let z: ptr = 0;\n"
           "    if (env == z) { p4_show_log(\"p7 selftest: no JNIEnv\"); "
           "return -1; }\n"
           "    g_p7_selftest_sum = 0;\n"
           "    g_p7_selftest_checks = 0;\n";
    out += "    let r: i32 = 0;\n"
           "    let pos: i32 = 0;\n";
    for (size_t pi = 0; pi < peers.size(); ++pi)
        out += "    r = p7_selftest_" + std::to_string(pi) +
               "(env);\n"
               "    if (r != 0) {\n"
               "        pos = 0;\n"
               "        pos = p7_copy_str(g_p7_fail_buf, pos, "
               "\"p7 selftest FAILED code=\");\n"
               "        pos = p7_append_i32(g_p7_fail_buf, pos, r);\n"
               "        pos = p7_copy_str(g_p7_fail_buf, pos, \" sum=\");\n"
               "        pos = p7_append_i32(g_p7_fail_buf, pos, "
               "g_p7_selftest_sum);\n"
               "        pos = p7_copy_str(g_p7_fail_buf, pos, "
               "\" checks=\");\n"
               "        pos = p7_append_i32(g_p7_fail_buf, pos, "
               "g_p7_selftest_checks);\n"
               "        p4_show_log(g_p7_fail_buf);\n"
               "        return r;\n"
               "    }\n";
    out += "    pos = 0;\n"
           "    pos = p7_copy_str(g_p7_fail_buf, pos, "
           "\"p7 selftest done sum=\");\n"
           "    pos = p7_append_i32(g_p7_fail_buf, pos, "
           "g_p7_selftest_sum);\n"
           "    pos = p7_copy_str(g_p7_fail_buf, pos, \" checks=\");\n"
           "    pos = p7_append_i32(g_p7_fail_buf, pos, "
           "g_p7_selftest_checks);\n"
           "    pos = p7_copy_str(g_p7_fail_buf, pos, \" score=\");\n"
           "    pos = p7_append_i32(g_p7_fail_buf, pos, "
           "g_p7_selftest_sum * 100 + g_p7_selftest_checks);\n"
           "    p4_show_log(g_p7_fail_buf);\n"
           "    return g_p7_selftest_sum * 100 + "
           "g_p7_selftest_checks;\n"
           "}\n";
    return out;
}

static int runBuildTApk(int argc,char**argv){
    std::string carrier="activity",packageName,label,soName="greeting",output;
    std::string androidJar;int minSdk=26,targetSdk=35,versionCode=1;
    std::string versionName="1.0";bool debuggable=false,useD8=false;
    std::string runtimeDir;bool useRuntime=true;bool placeholder=false;
    std::vector<std::string> files,cliDeps,cliDepsCompileOnly,peerClassNames;
    bool peerAuto=true;
    auto usage=[&](){std::cerr<<"aster build-t-apk: usage: aster build-t-apk [--carrier activity|native] --package <dotted.package> [--label <label>] [--so-name <name>] [--min-sdk N] [--target-sdk N] [--android-jar <path>] [--dependency <jar|aar|dir>]... [--dependency-compile-only <path>]... [--d8] [--debuggable] [--runtime-dir <dir>] [--no-runtime] [--placeholder-externals] [--peer-class <类名>]... [--no-peer-auto] <file.t>... -o <output.apk>\n";return 2;};
    for(int i=2;i<argc;++i){std::string a=argv[i];
        auto need=[&](std::string& dst)->bool{if(i+1>=argc)return false;dst=argv[++i];return true;};
        if(a=="-h"||a=="--help"){std::cout<<"aster build-t-apk: build a .t (Tiecode) program into a signed APK on the 安卓窗口 (activity) or 安卓原生窗口 (native) carrier.\n";return usage()==2?0:0;}
        else if(a=="--carrier"){if(!need(carrier))return usage();}
        else if(a=="--package"){if(!need(packageName))return usage();}
        else if(a=="--label"){if(!need(label))return usage();}
        else if(a=="--so-name"){if(!need(soName))return usage();}
        else if(a=="--android-jar"){if(!need(androidJar))return usage();}
        else if(a=="--dependency"){std::string v;if(!need(v))return usage();cliDeps.push_back(v);}
        else if(a=="--dependency-compile-only"){std::string v;if(!need(v))return usage();cliDepsCompileOnly.push_back(v);}
        else if(a=="--min-sdk"){std::string v;if(!need(v))return usage();minSdk=std::stoi(v);}
        else if(a=="--target-sdk"){std::string v;if(!need(v))return usage();targetSdk=std::stoi(v);}
        else if(a=="--version-code"){std::string v;if(!need(v))return usage();versionCode=std::stoi(v);}
        else if(a=="--version-name"){if(!need(versionName))return usage();}
        else if(a=="--runtime-dir"){if(!need(runtimeDir))return usage();}
        else if(a=="--no-runtime")useRuntime=false;
        else if(a=="--placeholder-externals")placeholder=true;
        else if(a=="--peer-class"){std::string v;if(!need(v))return usage();peerClassNames.push_back(v);}
        else if(a=="--no-peer-auto"){peerAuto=false;}
        else if(a=="--d8")useD8=true;
        else if(a=="--debuggable")debuggable=true;
        else if(a=="-o"){if(!need(output))return usage();}
        else if(a.rfind("--",0)==0)return usage();
        else files.push_back(a);}
    if(files.empty()||output.empty()||packageName.empty())return usage();
    if(carrier!="activity"&&carrier!="native"){
        std::cerr<<"aster build-t-apk: --carrier must be activity （安卓窗口） or native （安卓原生窗口）\n";return 2;}
    if(label.empty())label=packageName;
    const CarrierKind carrierKind=carrier=="native"?CarrierKind::NativeActivity:CarrierKind::Activity;

    aster::TProgram merged=mergeTProgramFiles(files,"build-t-apk");
    aster::TLoweringResult result=aster::tLowerProgram(merged);
    for(const auto& note:result.notes)std::cerr<<"aster build-t-apk: note: "<<note<<"\n";
    if(placeholder){
        for(const auto& t:trapTPlaceholderExternals(result.functions))
            std::cerr<<"aster build-t-apk: placeholder trap "<<t<<"\n";
    }

    // Split P3 records by consumer. Resource records are packaged
    // (below); other records are reported, never silently dropped.
    std::vector<aster::binding::Record> bindingRecords;
    std::vector<aster::manifest::Record> manifestRecords;
    std::vector<aster::manifest::Record> resourceRecords;
    for(const auto& r:result.bindings){
        if(r.kind.rfind("manifest:",0)==0)
            manifestRecords.push_back({r.kind,r.owner,r.name,r.value,r.line,r.column});
        else if(r.kind.rfind("resource:",0)==0)
            resourceRecords.push_back({r.kind,r.owner,r.name,r.value,r.line,r.column});
        else if(r.kind.rfind("binding:",0)==0||r.kind=="interface-relation"||
                r.kind.rfind("interface-passthrough:",0)==0)
            bindingRecords.push_back({r.kind,r.owner,r.name,r.value,r.line,r.column});
        else
            std::cerr<<"aster build-t-apk: note: record "<<r.kind<<" "<<r.owner
                     <<" recorded for a later phase (not consumed in P4): "<<r.value<<"\n";
    }
    std::string baseDir=dirNameOf(files[0]);
    if(baseDir.empty())baseDir=".";
    aster::binding::Consumption consumption=
        aster::binding::consumeRecords(bindingRecords,baseDir);
    // P6 batch 3: @外部Java文件 extra_java sources (S4-M-5: the
    // dex form must be jar/aar; .java sources are not compiled
    // here). Their declared classes are known import targets only
    // as explicit placeholders under --placeholder-externals;
    // without it a missing extra_java class still fails closed.
    std::set<std::string> extraJavaClasses;
    for(const auto& record:consumption.other){
        if(record.kind!="binding:外部Java文件")continue;
        std::filesystem::path p(record.value);
        if(p.is_relative())p=std::filesystem::path(baseDir)/p;
        p=p.lexically_normal();
        std::vector<std::filesystem::path> sources;
        std::error_code ec;
        if(std::filesystem::is_directory(p,ec)){
            for(const auto& entry:std::filesystem::directory_iterator(p,ec))
                if(entry.path().extension()==".java")
                    sources.push_back(entry.path());
        }else if(std::filesystem::is_regular_file(p,ec)){
            sources.push_back(p);
        }else{
            throw Error("build-t-apk: @外部Java文件 not found: "+
                        p.string()+" (from "+record.value+")");
        }
        for(const auto& source:sources){
            std::ifstream in(source);
            std::string packageName,line;
            while(std::getline(in,line)){
                size_t b=line.find_first_not_of(" \t\r");
                if(b==std::string::npos)continue;
                if(line.compare(b,8,"package ")==0){
                    size_t semi=line.find(';',b);
                    packageName=line.substr(b+8,semi-(b+8));
                    size_t pb=packageName.find_first_not_of(" \t");
                    size_t pe=packageName.find_last_not_of(" \t\r");
                    packageName=packageName.substr(pb,pe-pb+1);
                    break;
                }
            }
            std::string className=source.stem().string();
            extraJavaClasses.insert(packageName.empty()
                                        ?className
                                        :packageName+"."+className);
        }
    }
    auto extraJavaPlaceholder=[&](const std::string& dotted)->bool{
        if(!extraJavaClasses.count(dotted))return false;
        if(!placeholder)
            throw Error("build-t-apk: @导入Java "+dotted+
                        " is an extra_java source class; jar/aar form "
                        "required for dex (S4-M-5), or "
                        "--placeholder-externals to register it as a "
                        "placeholder");
        std::cerr<<"aster build-t-apk: placeholder trap extra-java "
                 <<dotted<<" (@外部Java文件 source, not in dex)\n";
        return true;
    };
    std::vector<aster::binding::Dependency> dependencies=consumption.dependencies;
    for(const auto& d:cliDeps)dependencies.push_back({d,"",true,{}});
    for(const auto& d:cliDepsCompileOnly)dependencies.push_back({d,"",false,{}});
    dependencies=aster::binding::expandDependencies(dependencies);

    aster::binding::BindingTable table;
    std::vector<aster::binding::Archive> archives;
    for(const auto& dep:dependencies){
        aster::binding::Archive archive=
            aster::binding::readArchive(dep.resolvedPath,dep.packaged);
        table.addArchive(archive);
        archives.push_back(std::move(archive));
    }
    const std::string jarPath=aster::binding::findAndroidJar(androidJar,minSdk);
    {
        aster::binding::Archive platform=aster::binding::readArchive(jarPath,false);
        std::cerr<<"aster build-t-apk: android.jar "<<jarPath<<" ("
                 <<platform.classes.size()<<" platform classes, compile-only)\n";
        table.addArchive(std::move(platform));
    }
    // Inner classes are written with dots in .t (@指代类(
    // "android.content.pm.ActivityInfo.WindowLayout")) but stored
    // with $ in the jar; try progressively $-joining trailing
    // segments before declaring the target missing.
    auto findBinaryClass=[&](const std::string& dotted){
        std::string binary=dotted;
        for(auto& c:binary)if(c=='.')c='/';
        std::string candidate=binary;
        while(true){
            if(table.findClass(candidate))return true;
            size_t slash=candidate.rfind('/');
            if(slash==std::string::npos)break;
            // Only $-join segments after the package: keep at
            // least two slashes (package + outer class).
            if(candidate.find('/')==slash)break;
            candidate[slash]='$';
        }
        return false;
    };
    for(const auto& kv:consumption.proxyTargets){
        if(findBinaryClass(kv.second))continue;
        // P6 fifth segment: JVM_基本类型 proxy targets are Java
        // primitives (@指代类("int"/"float"/...)) and bare
        // java.lang names (@指代类("Object"/"String"/...)).
        // Primitives have no class file; bare names resolve
        // against java.lang in android.jar. Anything else still
        // fails closed below.
        static const std::set<std::string> kPrimitiveTargets={
            "boolean","byte","char","short","int","long","float",
            "double","void"};
        if(kPrimitiveTargets.count(kv.second)){
            std::cerr<<"aster build-t-apk: note: @指代类 target "
                     <<kv.second<<" (owner "<<kv.first
                     <<") is a Java primitive, no class file\n";
            continue;
        }
        if(kv.second.find('.')==std::string::npos&&
           findBinaryClass("java.lang."+kv.second)){
            std::cerr<<"aster build-t-apk: note: @指代类 target "
                     <<kv.second<<" (owner "<<kv.first
                     <<") resolved as java.lang."<<kv.second<<"\n";
            continue;
        }
        throw Error("build-t-apk: @指代类 target "+kv.second+" (owner "+kv.first+
                    ") not found in android.jar/dependencies");
    }
    for(const auto& imp:consumption.javaImports){
        std::string binary=imp;
        for(auto& c:binary)if(c=='.')c='/';
        // P6: wildcard package imports (@导入Java("android.graphics.*"),
        // common in the stdlib) resolve when the package exists in
        // android.jar/dependencies; a missing package still errors.
        if(binary.size()>2&&binary.compare(binary.size()-2,2,"/*")==0){
            std::string prefix=binary.substr(0,binary.size()-1);
            bool found=false;
            // Inner-class wildcard (android.widget.AdapterView.*):
            // binary names join inner classes with $, not /.
            std::string innerPrefix=prefix;
            if(!innerPrefix.empty()&&innerPrefix.back()=='/')
                innerPrefix.back()='$';
            for(const auto& cls:table.classes())
                if(cls.binaryName.rfind(prefix,0)==0||
                   cls.binaryName.rfind(innerPrefix,0)==0){
                    found=true;break;
                }
            if(!found){
                std::string dottedPrefix=imp.substr(0,imp.size()-1);
                for(const auto& cls:extraJavaClasses)
                    if(cls.rfind(dottedPrefix,0)==0){
                        extraJavaPlaceholder(cls);
                        found=true;
                        break;
                    }
            }
            if(!found)
                throw Error("build-t-apk: @导入Java "+imp+" package not found in android.jar/dependencies");
            continue;
        }
        if(!findBinaryClass(imp)&&!extraJavaPlaceholder(imp)){
            // P6 fifth segment: an import whose class is in no
            // jar/aar (tdr.util.TDRSender from 结绳_调试工具,
            // the Tiecode debug sender) registers as a
            // placeholder trap under the explicit
            // --placeholder-externals switch, like extra_java;
            // without the switch it stays fail-closed.
            if(!placeholder)
                throw Error("build-t-apk: @导入Java "+imp+" not found in android.jar/dependencies");
            std::cerr<<"aster build-t-apk: placeholder trap java-import "
                     <<imp<<" (not in android.jar/dependencies)\n";
        }
    }
    if(!consumption.codeBlocks.empty())
        std::cerr<<"aster build-t-apk: note: "<<consumption.codeBlocks.size()
                 <<" @code block(s) recorded; Java lowering is P7\n";

    aster::manifest::Decl decl;
    decl.packageName=packageName;decl.label=label;decl.soName=soName;
    decl.versionCode=versionCode;decl.versionName=versionName;
    decl.minSdk=minSdk;decl.targetSdk=targetSdk;
    decl.carrierKind=carrierKind;decl.hasCode=true;decl.debuggable=debuggable;
    aster::manifest::consumeRecords(decl,manifestRecords);
    // Declared app resources (@安卓资源.XML etc.): compile and
    // package them for real -- assign ids (packaging table rule:
    // drawable=1, string=2 built-ins, then resource types in
    // first-appearance order from 3), register the ids on the
    // manifest declaration so symbolic references (@xml/...) emit
    // as TYPE_REFERENCE, and hand the bytes to the packager for
    // resources.arsc + res/ entries. Before this, the reference
    // was emitted string-typed and the file was not packaged at
    // all: the installer rejected P6 demo4 on device
    // (INSTALL_PARSE_FAILED_MANIFEST_MALFORMED, meta-data
    // android:resource). Unsupported resource kinds fail closed.
    std::vector<ApkExtras::Resource> apkResources;
    {
        std::vector<std::string> resTypes;
        std::map<std::string,uint32_t> resCount;
        for(const auto& rec:resourceRecords){
            std::string where=rec.kind+" from "+rec.owner;
            if(rec.line)where+=" (line "+std::to_string(rec.line)+")";
            std::string type;
            if(rec.kind=="resource:安卓资源.XML")type="xml";
            else throw Error("build-t-apk: "+where+": resource kind "+
                             rec.kind+" is not packaged yet (only "+
                             "@安卓资源.XML); refusing to drop it silently");
            // Value is the declared path, e.g.
            // ../extra_xml/accessibility_config.xml (relative to
            // the library root in the upstream layout). Resolve
            // against each input file's directory and its parents.
            std::string declared=rec.value;
            std::string found;
            {
                std::vector<std::string> candidates;
                candidates.push_back(declared);
                for(const auto& f:files){
                    std::string dir=dirNameOf(f);
                    for(int up=0;up<4;++up){
                        candidates.push_back(dir.empty()?declared:
                                             dir+"/"+declared);
                        std::string parent=dirNameOf(dir);
                        if(parent==dir)break;
                        dir=parent;
                    }
                }
                for(const auto& c:candidates)
                    if(fileExists(c)){found=c;break;}
            }
            if(found.empty())
                throw Error("build-t-apk: "+where+": resource file '"+
                            declared+"' not found (searched relative "+
                            "to the input files and their parents)");
            std::string base=found.substr(found.find_last_of('/')+1);
            std::string name=base;
            size_t dot=name.find_last_of('.');
            if(dot!=std::string::npos)name=name.substr(0,dot);
            if(name.empty())
                throw Error("build-t-apk: "+where+": cannot derive "+
                            "resource name from '"+declared+"'");
            std::string key=type+"/"+name;
            if(decl.resourceIds.count(key))
                throw Error("build-t-apk: "+where+": duplicate "+
                            "resource "+key);
            if(std::find(resTypes.begin(),resTypes.end(),type)==
               resTypes.end())
                resTypes.push_back(type);
            uint32_t typeId=3;
            for(size_t i=0;i<resTypes.size();++i)
                if(resTypes[i]==type)typeId=3+(uint32_t)i;
            uint32_t id=(0x7fu<<24)|(typeId<<16)|resCount[type]++;
            decl.resourceIds[key]=id;
            std::vector<uint8_t> raw=p4ReadBytes(found);
            std::string text(raw.begin(),raw.end());
            aster::manifest::Node node=
                aster::manifest::xml::parse(text,found);
            ApkExtras::Resource res;
            res.type=type;res.name=name;
            res.path="res/"+type+"/"+name+".xml";
            res.bytes=aster::manifest::axml::encode(node);
            res.expectedId=id;
            apkResources.push_back(std::move(res));
            std::cerr<<"aster build-t-apk: resource "<<key<<" <- "
                     <<found<<" (id 0x"<<std::hex<<id<<std::dec<<")\n";
        }
    }
    std::vector<aster::manifest::AarManifest> aarManifests;
    for(const auto& archive:archives)
        if(archive.packaged&&!archive.manifestBytes.empty())
            aarManifests.push_back(aster::manifest::parseAarManifest(
                archive.manifestBytes,archive.path));
    if(!aarManifests.empty())aster::manifest::mergeAarManifests(decl,aarManifests);
    const bool includeReceiver=!aster::manifest::staticReceiverNames(decl).empty();

    aster::dex::CarrierOptions carrierOptions;
    carrierOptions.packageName=packageName;carrierOptions.soName=soName;
    carrierOptions.carrierKind=carrierKind;carrierOptions.includeReceiver=includeReceiver;
    std::vector<aster::dex::DexClass> dexClasses=
        aster::dex::buildCarrierClasses(carrierOptions);
    P7DegradeResult degrade=p7DegradeLeaves(merged,table,packageName);
    std::cerr<<"aster build-t-apk: single-line code leaves degraded "
             <<degrade.degraded<<"/"<<degrade.singleLineTotal<<"\n";
    std::cerr<<"aster build-t-apk: @code block leaves degraded "
             <<degrade.degradedBlock<<"/"<<degrade.blockTotal<<"\n";
    std::cerr<<"aster build-t-apk: @code members injected "
             <<degrade.memberInjected<<"/"<<degrade.memberTotal
             <<" anon-classes="<<degrade.anonClasses
             <<" lambda-classes="<<degrade.lambdaClasses<<"\n";
    std::vector<P7Peer> peers=p7DerivePeers(peerClassNames,merged,result,table,packageName,degrade,peerAuto);
    for(const auto& peer:peers){
        dexClasses.push_back(aster::dex::buildPeerClass(peer.spec));
        for(const auto& extra:peer.extraClasses)
            dexClasses.push_back(extra);
    }
    std::string carrierBinary=packageName;
    for(auto& c:carrierBinary)if(c=='.')c='/';
    carrierBinary+="/TieDirectActivity";
    if(useD8){
        aster::binding::D8Result converted=
            aster::binding::convertArchivesToDex(archives);
        std::cerr<<"aster build-t-apk: D8 subset converted "
                 <<converted.stats.convertedClasses<<" classes / "
                 <<converted.stats.convertedMethods<<" methods, excluded "
                 <<converted.stats.excludedClasses<<" classes\n";
        for(auto& cls:converted.classes)dexClasses.push_back(std::move(cls));
    }
    // Synthetic nest accessors: private nestmate accesses in
    // degraded bodies call access$ methods on the declaring
    // class (DEX/ART has no nestmate access). Inject each
    // requested accessor into its owner class definition now
    // that every peer/generated class is assembled; a request
    // whose owner is not in the APK is a build error, never a
    // dangling call site.
    {
        int injectedAccessors = 0;
        std::set<std::tuple<std::string, std::string, std::string>>
            seenAccessors;
        // Only accessors requested by bodies of selected peers:
        // degrade lowers every leaf/member, but bodies of
        // unselected classes are not emitted (--no-peer-auto),
        // so their accessor requests must not dangle either.
        std::vector<aster::dex::TjAccessor> wantedAccessors;
        for (const auto& peer : peers) {
            auto memberIt = degrade.memberResults.find(peer.tName);
            if (memberIt == degrade.memberResults.end()) continue;
            for (const auto& accessor : memberIt->second.accessors)
                wantedAccessors.push_back(accessor);
        }
        for (const auto& accessor : wantedAccessors) {
            auto key = std::make_tuple(accessor.owner,
                                       accessor.method.name,
                                       accessor.method.descriptor);
            if (!seenAccessors.insert(key).second) continue;
            aster::dex::DexClass* ownerClass = nullptr;
            for (auto& cls : dexClasses)
                if (cls.binaryName == accessor.owner)
                    ownerClass = &cls;
            if (!ownerClass)
                throw Error(
                    "build-t-apk: nest accessor " +
                    accessor.method.name +
                    accessor.method.descriptor + " owner class " +
                    accessor.owner +
                    " is not in the APK (private nestmate access "
                    "would dangle)");
            bool duplicate = false;
            for (const auto& method : ownerClass->methods)
                if (method.name == accessor.method.name &&
                    method.descriptor ==
                        accessor.method.descriptor)
                    duplicate = true;
            if (duplicate) continue;
            ownerClass->methods.push_back(accessor.method);
            injectedAccessors++;
        }
        if (injectedAccessors > 0) {
            int nestSites = 0;
            for (const auto& peer : peers) {
                auto memberIt =
                    degrade.memberResults.find(peer.tName);
                if (memberIt == degrade.memberResults.end())
                    continue;
                for (const auto& kv : memberIt->second.nestAccess)
                    nestSites += kv.second;
            }
            std::cerr << "aster build-t-apk: nest accessors "
                      << injectedAccessors << " injected for "
                      << nestSites
                      << " private nestmate access site(s)\n";
        }
    }
    std::vector<aster::dex::DexFile> dexFiles=
        aster::dex::emitDexFiles(dexClasses,{carrierBinary});
    std::vector<std::vector<uint8_t>> dexBytes;
    for(const auto& f:dexFiles){
        dexBytes.push_back(f.bytes);
        std::cerr<<"aster build-t-apk: dex "<<f.bytes.size()<<" bytes, "
                 <<f.classNames.size()<<" class(es):";
        for(const auto& n:f.classNames)std::cerr<<" "<<n;
        std::cerr<<"\n";
    }
    std::vector<uint8_t> manifestBytes=aster::manifest::generateAxml(decl);

    // Layout records: 内容 text + 宽度/高度 in the .t encoding (-1 fill,
    // -2 wrap), consumed verbatim (S4-AT-10 (a)).
    std::string layoutText;long long layoutWidth=-1,layoutHeight=-2;bool haveLayout=false;
    for(const auto& rec:result.layouts){
        if(rec.property=="内容"){layoutText=rec.valueText;haveLayout=true;}
        else if(rec.property=="宽度"&&rec.hasIntValue)layoutWidth=rec.intValue;
        else if(rec.property=="高度"&&rec.hasIntValue)layoutHeight=rec.intValue;
    }
    // Event entry: the 创建完毕 handler of the first class that
    // defines one. Key on the handler records, NOT on
    // result.events: that table holds 定义事件 signatures (T-04),
    // and a handler normally has no signature declaration. Keying
    // on signatures (the pre-P5c-fix code) found no owner for the
    // greeting/M2 examples, silently fell back to showing the
    // layout text, and the handler body never ran -- on device the
    // M2 self-check thread was never started and no TD-M2 verdict
    // was ever emitted (P5c device round 1).
    std::string eventSymbol,newSymbol,eventOwner;
    for(const auto& handler:result.eventHandlers)
        if(handler.name=="创建完毕"){
            eventOwner=handler.ownerClass;
            eventSymbol=handler.symbol;
            break;
        }
    if(!eventOwner.empty()){
        for(const auto& fn:result.functions){
            if(!fn.external&&fn.sourceName==eventOwner&&
               fn.name.rfind("__aster_cn_new_class_",0)==0)newSymbol=fn.name;
        }
        if(newSymbol.empty())
            throw Error("build-t-apk: 创建完毕 handler of '"+eventOwner+
                        "' has no constructor symbol; refusing to "
                        "fall back to layout text silently");
        std::cerr<<"aster build-t-apk: 创建完毕 handler "<<eventOwner
                 <<" -> "<<eventSymbol<<"\n";
    }
    // External stubs the P4 bootstrap supplies; anything else is a named
    // error (fail-closed), not a link-time surprise.
    struct Primitive{std::string symbol,sourceName;std::vector<Ty> params;Ty ret;};
    std::vector<Primitive> primitives;
    std::vector<Function> keptFunctions;
    for(auto& fn:result.functions){
        if(fn.external&&(fn.sourceName=="显示问候"||fn.sourceName=="内容"||
                         fn.sourceName=="宽度"||fn.sourceName=="高度"||
                         fn.sourceName=="根布局"||
                         fn.name=="__aster_cn_t_layout_set_root"||
                         fn.sourceName=="运行平台自检"||
                         fn.sourceName=="运行Peer自检"||
                         fn.sourceName=="整数到文本")){
            // 整数到文本 returns 文本 (Ty::string) at the .t
            // call site, but the bootstrap definition can only
            // spell ptr (classic .ast has no string type/cast);
            // representation is one word and the concat call
            // site casts to ptr<u8> either way, so strip the
            // string flag for the primitive signature.
            Ty primRet=fn.retType;
            if(fn.sourceName=="整数到文本")primRet=Ty::Ptr;
            primitives.push_back({fn.name,fn.sourceName,fn.paramTypes,primRet});
            continue;
        }
        if(fn.external&&fn.name.rfind("p7_leaf_",0)==0){
            keptFunctions.push_back(std::move(fn));
            continue;
        }
        if(fn.external)
            throw Error("build-t-apk: unresolved external '"+fn.sourceName+
                        "' ("+fn.name+") has no P4 carrier primitive; "+
                        "pass --placeholder-externals to trap @code/"+
                        "unresolved placeholders explicitly (P6/P7), "+
                        "other externals need the runtime/standard library");
        keptFunctions.push_back(std::move(fn));
    }
    result.functions=std::move(keptFunctions);
    // Fail-closed: a program that asks for the platform self-check
    // must have its 创建完毕 handler wired, or the package would
    // run with no TD-M2 verdict at all (the P5c round-1 failure
    // shape). Never ship that silently.
    for(const auto& prim:primitives)
        if(prim.sourceName=="运行平台自检"&&eventSymbol.empty())
            throw Error("build-t-apk: 运行平台自检 needs a 创建完毕 "
                        "event handler to start it; none found");

    std::string jniPrefix=aster::dex::jniExportName(packageName,"TieDirectActivity","x");
    jniPrefix.pop_back();  // strip the placeholder method name, keep Java_<pkg>_TieDirectActivity_
    std::string bootstrap;
    bootstrap+="extern fn __android_log_print(prio: i32, tag: ptr, fmt: ptr) : i32;\n";
    if(!eventSymbol.empty()&&!newSymbol.empty()){
        // The peer bootstrap (appended below) already declares
        // externs for peer new symbols and forwarded .t method /
        // event handler symbols; redeclaring one is a duplicate
        // function declaration in the bootstrap TU. This bites
        // when the 创建完毕 owner class is itself auto-selected
        // as a peer (P7d member injection widened selection).
        bool newDeclared=false,eventDeclared=false;
        for(const auto& peer:peers){
            if(peer.newSymbol==newSymbol)newDeclared=true;
            for(const auto& pm:peer.methods)
                if(pm.symbol==eventSymbol)eventDeclared=true;
        }
        if(!newDeclared)
            bootstrap+="extern fn "+newSymbol+"() : ptr;\n";
        if(!eventDeclared)
            bootstrap+="extern fn "+eventSymbol+"(self: ptr) : void;\n";
    }
    // Bootstrap JNI table offsets (byte offset = index * 8 in
    // JNINativeInterface, NDK jni.h). tools/check-p4-jni-offsets.py
    // asserts this table against jni.h indices and every p4_fn call
    // below against this table; keep all three in sync.
    //   FindClass       index 6    offset 48
    //   IsAssignableFrom index 11  offset 88
    //   ExceptionOccurred index 15 offset 120
    //   ExceptionClear  index 17   offset 136
    //   NewGlobalRef    index 21   offset 168
    //   DeleteGlobalRef index 22   offset 176
    //   NewObjectA      index 30   offset 240
    //   GetObjectClass  index 31   offset 248
    //   GetMethodID     index 33   offset 264
    //   CallObjectMethodA index 36 offset 288
    //   CallBooleanMethodA index 39 offset 312
    //   CallByteMethodA index 42   offset 336
    //   CallCharMethodA index 45   offset 360
    //   CallShortMethodA index 48  offset 384
    //   CallIntMethodA  index 51   offset 408
    //   CallLongMethodA index 54   offset 432
    //   CallFloatMethodA index 57  offset 456
    //   CallDoubleMethodA index 60 offset 480
    //   CallVoidMethodA index 63   offset 504
    //   GetStaticMethodID index 113 offset 904
    //   CallStaticObjectMethodA index 116 offset 928
    //   CallStaticBooleanMethodA index 119 offset 952
    //   CallStaticByteMethodA index 122 offset 976
    //   CallStaticCharMethodA index 125 offset 1000
    //   CallStaticShortMethodA index 128 offset 1024
    //   CallStaticIntMethodA index 131 offset 1048
    //   CallStaticLongMethodA index 134 offset 1072
    //   CallStaticFloatMethodA index 137 offset 1096
    //   CallStaticDoubleMethodA index 140 offset 1120
    //   CallStaticVoidMethodA index 143 offset 1144
    //   GetFieldID      index 94   offset 752
    //   GetBooleanField index 96   offset 768
    //   GetIntField     index 100  offset 800
    //   GetLongField    index 101  offset 808
    //   SetBooleanField index 105  offset 840
    //   SetIntField     index 109  offset 872
    //   SetLongField    index 110  offset 880
    //   NewStringUTF    index 167  offset 1336
    //   GetStringUTFChars index 169 offset 1352
    //   ReleaseStringUTFChars index 170 offset 1360
    //   RegisterNatives index 215  offset 1720
    //   ExceptionCheck  index 228  offset 1824
    // (1320 is GetStringChars, index 165: the fourth-round device
    // SIGSEGV came from using it for NewStringUTF.)
    bootstrap+=R"AST(
let g_p4_env: ptr = 0;
let g_p4_activity: ptr = 0;
let g_p4_vm: ptr = 0;
let g_p4_args: u8[64] = 0;
let g_p4_width: i64 = -1;
let g_p4_height: i64 = -2;
let g_p4_shown: i32 = 0;
let g_p4_sv_added: i32 = 0;
let g_p4_hal_ok: i32 = 0;
let g_p4_hal_ctx: u8[64] = 0;
let g_p4_itoa_buf: u8[256] = 0;
let g_p4_itoa_idx: i32 = 0;
fn p4_log(msg: ptr) : void { let r: i32 = __android_log_print(4, "AsterP4", msg); }
// Signed decimal i32 -> text in a rotating 16-slot buffer (the
// 整数到文本 carrier primitive; several calls in one string
// concatenation each keep their own slot). .t 文本 + 整数 does
// not convert (it would cast the integer to a pointer), so demo
// FAIL lines format actual values through this instead.
fn p4_itoa(v: i32) : ptr {
    let slot: i32 = g_p4_itoa_idx * 16;
    g_p4_itoa_idx = (g_p4_itoa_idx + 1) % 16;
    let dst: ptr = g_p4_itoa_buf + slot;
    let x: i64 = i64(v);
    let pos: i32 = 0;
    if (x < 0) {
        store_u8(dst + pos, 45);
        pos = pos + 1;
        x = 0 - x;
    }
    let rev: u8[16] = 0;
    let n: i32 = 0;
    if (x == 0) {
        store_u8(rev + n, 48);
        n = n + 1;
    }
    while (x > 0) {
        store_u8(rev + n, u8(48 + i32(x % 10)));
        n = n + 1;
        x = x / 10;
    }
    let i: i32 = n - 1;
    while (i >= 0) {
        store_u8(dst + pos, load_u8(rev + i));
        pos = pos + 1;
        i = i - 1;
    }
    store_u8(dst + pos, 0);
    return dst;
}
)AST";
    // Show-path verdicts must reach test-log.txt (the file the user
    // returns from the device), not only logcat: in runtime mode
    // p4_show_log also goes through td_log (extern declared in the
    // runtime prelude below); --no-runtime keeps logcat only.
    if(useRuntime){
        bootstrap+="fn p4_show_log(msg: ptr) : void { td_log(0, msg); "
                   "p4_log(msg); }\n";
    }else{
        bootstrap+="fn p4_show_log(msg: ptr) : void { p4_log(msg); }\n";
    }
    bootstrap+=R"AST(
fn p4_fn(env: ptr, off: i32) : ptr { let t: ptr = load_ptr(env); return load_ptr(t + off); }
fn p4_check(env: ptr) : i32 {
    let f: fn(ptr) : i32 = p4_fn(env, 1824);
    let r: i32 = f(env);
    if (r != 0) { let c: fn(ptr) : void = p4_fn(env, 136); c(env); return 1; }
    return 0;
}
fn p4_find_class(env: ptr, name: ptr) : ptr {
    let f: fn(ptr, ptr) : ptr = p4_fn(env, 48);
    let r: ptr = f(env, name);
    if (p4_check(env) != 0) { let z: ptr = 0; return z; }
    return r;
}
fn p4_method(env: ptr, cls: ptr, name: ptr, sig: ptr) : ptr {
    let f: fn(ptr, ptr, ptr, ptr) : ptr = p4_fn(env, 264);
    let r: ptr = f(env, cls, name, sig);
    if (p4_check(env) != 0) { let z: ptr = 0; return z; }
    return r;
}
fn p4_new_object(env: ptr, cls: ptr, ctor: ptr, args: ptr) : ptr {
    let f: fn(ptr, ptr, ptr, ptr) : ptr = p4_fn(env, 240);
    let r: ptr = f(env, cls, ctor, args);
    if (p4_check(env) != 0) { let z: ptr = 0; return z; }
    return r;
}
fn p4_call_void(env: ptr, obj: ptr, method: ptr, args: ptr) : void {
    let f: fn(ptr, ptr, ptr, ptr) : void = p4_fn(env, 504);
    f(env, obj, method, args);
    let bad: i32 = p4_check(env);
}
fn p4_call_obj(env: ptr, obj: ptr, method: ptr, args: ptr) : ptr {
    let f: fn(ptr, ptr, ptr, ptr) : ptr = p4_fn(env, 288);
    let r: ptr = f(env, obj, method, args);
    if (p4_check(env) != 0) { let z: ptr = 0; return z; }
    return r;
}
fn p4_show_text(text: ptr) : void {
    // The shown verdict text itself goes to test-log.txt, so a
    // device FAIL line (with actual values) is in the returned
    // log, not only in a screenshot.
    p4_show_log(text);
    let env: ptr = g_p4_env;
    let activity: ptr = g_p4_activity;
    let z: ptr = 0;
    if (env == z) { p4_log("p4 show: no JNIEnv"); return; }
    if (activity == z) { p4_log("p4 show: no Activity"); return; }
    let tv_class: ptr = p4_find_class(env, "android/widget/TextView");
    if (tv_class == z) { p4_log("p4 show: TextView class not found"); return; }
    let tv_ctor: ptr = p4_method(env, tv_class, "<init>", "(Landroid/content/Context;)V");
    if (tv_ctor == z) { p4_log("p4 show: TextView ctor not found"); return; }
    *(g_p4_args + 0) = activity;
    let tv: ptr = p4_new_object(env, tv_class, tv_ctor, g_p4_args);
    if (tv == z) { p4_log("p4 show: TextView creation failed"); return; }
    let set_text: ptr = p4_method(env, tv_class, "setText", "(Ljava/lang/CharSequence;)V");
    let new_string: fn(ptr, ptr) : ptr = p4_fn(env, 1336);
    let jtext: ptr = new_string(env, text);
    let bad: i32 = p4_check(env);
    *(g_p4_args + 0) = jtext;
    p4_call_void(env, tv, set_text, g_p4_args);
    let set_size: ptr = p4_method(env, tv_class, "setTextSize", "(F)V");
    store_i64(g_p4_args + 0, 1107296256);
    p4_call_void(env, tv, set_size, g_p4_args);
    let set_gravity: ptr = p4_method(env, tv_class, "setGravity", "(I)V");
    store_i64(g_p4_args + 0, 17);
    p4_call_void(env, tv, set_gravity, g_p4_args);
    let set_padding: ptr = p4_method(env, tv_class, "setPadding", "(IIII)V");
    store_i64(g_p4_args + 0, 48); store_i64(g_p4_args + 8, 48);
    store_i64(g_p4_args + 16, 48); store_i64(g_p4_args + 24, 48);
    p4_call_void(env, tv, set_padding, g_p4_args);
    let set_color: ptr = p4_method(env, tv_class, "setTextColor", "(I)V");
    store_i64(g_p4_args + 0, -15653551);
    p4_call_void(env, tv, set_color, g_p4_args);
    let set_bg: ptr = p4_method(env, tv_class, "setBackgroundColor", "(I)V");
    store_i64(g_p4_args + 0, -1);
    p4_call_void(env, tv, set_bg, g_p4_args);
    let get_class: fn(ptr, ptr) : ptr = p4_fn(env, 248);
    let act_class: ptr = get_class(env, activity);
    let lp_class: ptr = p4_find_class(env, "android/view/ViewGroup$LayoutParams");
)AST";
    // Carrier split (P5c rounds 2-3): 安卓窗口 keeps setContentView
    // (bootstrap text byte-identical to before). 安卓原生窗口:
    // round 2 assumed NativeActivity puts a SurfaceView in the
    // tree; AOSP NativeActivity.java setContentView()s a plain
    // NativeContentView and takes the window surface via
    // getWindow().takeSurface(this), which the carrier DEX nulls
    // so the View tree self-draws -- no SurfaceView ever existed,
    // step 7 could only report E_NO_WINDOW, and the round-2
    // WRAP_CONTENT-height TextView strip sat at the content top
    // under the caption bar (device screenshots: title bar +
    // white body, no text). Fix: the bootstrap creates its own
    // SurfaceView (MATCH_PARENT x MATCH_PARENT, holder format
    // RGBA_8888=1 before attach, VISIBLE) via addContentView,
    // then the TextView MATCH_PARENT x MATCH_PARENT + VISIBLE +
    // bringToFront() over it, so the HAL frame target exists and
    // the greeting text is centred on top of it (the SurfaceView
    // layer composites below the window surface, so a presented
    // frame cannot cover the text). Show verdicts go through
    // p4_show_log so they land in test-log.txt in runtime mode.
    if(carrier=="native"){
        bootstrap+=R"AST(    let add_content: ptr = p4_method(env, act_class, "addContentView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V");
    let lp_ctor: ptr = z;
    if (lp_class != z) {
        lp_ctor = p4_method(env, lp_class, "<init>", "(II)V");
    }
    if (add_content == z || lp_ctor == z) {
        p4_show_log("p4 show: addContentView unavailable, setContentView fallback");
        let set_content: ptr = p4_method(env, act_class, "setContentView", "(Landroid/view/View;)V");
        if (set_content == z) { p4_show_log("p4 show: setContentView not found"); return; }
        *(g_p4_args + 0) = tv;
        p4_call_void(env, activity, set_content, g_p4_args);
        g_p4_shown = 1;
        p4_show_log("p4 show: greeting TextView installed (setContentView fallback)");
        return;
    }
    if (g_p4_sv_added == 0) {
        let sv_class: ptr = p4_find_class(env, "android/view/SurfaceView");
        let sv: ptr = z;
        if (sv_class != z) {
            let sv_ctor: ptr = p4_method(env, sv_class, "<init>", "(Landroid/content/Context;)V");
            if (sv_ctor != z) {
                *(g_p4_args + 0) = activity;
                sv = p4_new_object(env, sv_class, sv_ctor, g_p4_args);
            }
        }
        if (sv == z) {
            p4_show_log("p4 show: SurfaceView creation FAILED");
        } else {
            let get_holder: ptr = p4_method(env, sv_class, "getHolder", "()Landroid/view/SurfaceHolder;");
            let holder: ptr = z;
            if (get_holder != z) {
                holder = p4_call_obj(env, sv, get_holder, g_p4_args);
            }
            if (holder != z) {
                let holder_class: ptr = get_class(env, holder);
                let bad_holder: i32 = p4_check(env);
                if (holder_class != z) {
                    let set_format: ptr = p4_method(env, holder_class, "setFormat", "(I)V");
                    if (set_format != z) {
                        store_i64(g_p4_args + 0, 1);
                        p4_call_void(env, holder, set_format, g_p4_args);
                    }
                }
            } else {
                p4_show_log("p4 show: SurfaceView holder unavailable");
            }
            let sv_vis: ptr = p4_method(env, sv_class, "setVisibility", "(I)V");
            if (sv_vis != z) {
                store_i64(g_p4_args + 0, 0);
                p4_call_void(env, sv, sv_vis, g_p4_args);
            }
            store_i64(g_p4_args + 0, -1);
            store_i64(g_p4_args + 8, -1);
            let sv_lp: ptr = p4_new_object(env, lp_class, lp_ctor, g_p4_args);
            if (sv_lp != z) {
                *(g_p4_args + 0) = sv;
                *(g_p4_args + 8) = sv_lp;
                p4_call_void(env, activity, add_content, g_p4_args);
                g_p4_sv_added = 1;
                p4_show_log("p4 show: SurfaceView installed (addContentView MATCH_PARENT)");
            } else {
                p4_show_log("p4 show: SurfaceView LayoutParams FAILED");
            }
        }
    }
    let tv_vis: ptr = p4_method(env, tv_class, "setVisibility", "(I)V");
    if (tv_vis != z) {
        store_i64(g_p4_args + 0, 0);
        p4_call_void(env, tv, tv_vis, g_p4_args);
    }
    store_i64(g_p4_args + 0, -1);
    store_i64(g_p4_args + 8, -1);
    let lp: ptr = p4_new_object(env, lp_class, lp_ctor, g_p4_args);
    if (lp == z) {
        p4_show_log("p4 show: TextView LayoutParams FAILED");
        return;
    }
    *(g_p4_args + 0) = tv;
    *(g_p4_args + 8) = lp;
    p4_call_void(env, activity, add_content, g_p4_args);
    let bring_front: ptr = p4_method(env, tv_class, "bringToFront", "()V");
    if (bring_front != z) {
        p4_call_void(env, tv, bring_front, g_p4_args);
    }
    g_p4_shown = 1;
    p4_show_log("p4 show: greeting TextView installed (addContentView MATCH_PARENT bringToFront)");
}
)AST";
    }else{
        bootstrap+=R"AST(    if (lp_class != z) {
        let lp_ctor: ptr = p4_method(env, lp_class, "<init>", "(II)V");
        store_i64(g_p4_args + 0, g_p4_width);
        store_i64(g_p4_args + 8, g_p4_height);
        let lp: ptr = p4_new_object(env, lp_class, lp_ctor, g_p4_args);
        let set_lp: ptr = p4_method(env, tv_class, "setLayoutParams", "(Landroid/view/ViewGroup$LayoutParams;)V");
        *(g_p4_args + 0) = lp;
        p4_call_void(env, tv, set_lp, g_p4_args);
    }
    let set_content: ptr = p4_method(env, act_class, "setContentView", "(Landroid/view/View;)V");
    if (set_content == z) { p4_log("p4 show: setContentView not found"); return; }
    *(g_p4_args + 0) = tv;
    p4_call_void(env, activity, set_content, g_p4_args);
    g_p4_shown = 1;
    p4_log("p4 show: greeting TextView installed");
}
)AST";
    }
    if(!peers.empty())bootstrap+=p7PeerBootstrap(peers);
    // Primitive definitions, renamed to the lowering stub symbols below.
    std::vector<std::pair<std::string,std::string>> renames;
    int primIndex=0;
    for(const auto& prim:primitives){
        std::string name="p4_prim_"+std::to_string(primIndex++);
        bootstrap+="fn "+name+"(";
        for(size_t i=0;i<prim.params.size();++i){
            if(i)bootstrap+=", ";
            bootstrap+="a"+std::to_string(i)+": "+p4TyAstName(prim.params[i]);
        }
        bootstrap+=") : "+p4TyAstName(prim.ret)+" {\n";
        if(prim.sourceName=="显示问候"&&!prim.params.empty())
            bootstrap+="    let slot: ptr<ptr> = &a0;\n    let text: ptr = load_ptr(slot);\n    p4_show_text(text);\n";
        if(prim.sourceName=="运行Peer自检"){
            if(peers.empty())
                throw Error("build-t-apk: 运行Peer自检 needs at least "
                            "one --peer-class to self-test");
            bootstrap+="    return p7_peer_selftest();\n";
        }
        if(prim.sourceName=="整数到文本"&&!prim.params.empty())
            bootstrap+="    return p4_itoa(a0);\n";
        if(prim.sourceName=="运行平台自检"){
            // P5c M2: starts the device self-check thread and
            // returns at once. Needs the runtime+HAL; fail-closed
            // under --no-runtime instead of a link surprise.
            if(!useRuntime)
                throw Error("build-t-apk: 运行平台自检 needs the .ast "
                            "runtime+HAL (drop --no-runtime)");
            bootstrap+="    let started: i32 = td_hal_m2_start();\n";
            bootstrap+="    if (started == 0) { p4_log(\"p4 m2 start FAILED\"); }\n";
        }
        if(prim.ret.k!=Ty::Void&&prim.sourceName!="整数到文本")
            bootstrap+="    return 0;\n";
        else if(prim.sourceName!="显示问候"&&prim.sourceName!="运行平台自检"&&prim.sourceName!="运行Peer自检"&&prim.sourceName!="整数到文本")bootstrap+="    let captured: i32 = 0;\n";
        bootstrap+="}\n";
        renames.push_back({name,prim.symbol});
    }
    bootstrap+="fn p4_on_create() : void {\n";
    if(!peers.empty())
        bootstrap+="    p7_peer_register_all(g_p4_env);\n";
    bootstrap+="    g_p4_width = "+std::to_string(layoutWidth)+";\n";
    bootstrap+="    g_p4_height = "+std::to_string(layoutHeight)+";\n";
    if(!eventSymbol.empty()&&!newSymbol.empty()){
        bootstrap+="    let self: ptr = "+newSymbol+"();\n";
        bootstrap+="    "+eventSymbol+"(self);\n";
    }else if(haveLayout){
        bootstrap+="    p4_show_text(\""+p4EscapeAstString(layoutText)+"\");\n";
    }else{
        bootstrap+="    p4_log(\"p4 create: no 创建完毕 event and no layout 内容\");\n";
    }
    bootstrap+="}\n";
    if(useRuntime){
        // P5c: carrier entry goes through the HAL wrappers only.
        // 安卓原生窗口 selects android-native-aarch64 here (its init
        // claims td_input_init + td_activity_init(env, clazz)); the
        // DEX nativeOnActivityCreate then only runs the app event,
        // never a second td_activity_init. 安卓窗口 selects
        // android-activity-aarch64 in nativeOnActivityCreate below.
        bootstrap+=R"AST(
fn p4_hal_fail_log(code: i32) : void {
    let buf: u8[32] = 0;
    let msg: ptr = "TD-HAL INIT FAIL ";
    let i: i32 = 0;
    while (load_u8(msg + i) != 0) { store_u8(buf + i, load_u8(msg + i)); i = i + 1; }
    store_u8(buf + i, 48 + code);
    store_u8(buf + i + 1, 0);
    p4_log(buf);
}
fn p4_hal_init(target: ptr, carrier_name: ptr, env: ptr, activity: ptr, native_activity: ptr) : i32 {
    if (td_hal_select_target(target) == 0) {
        p4_hal_fail_log(td_hal_last_error());
        return 0;
    }
    let ctx: ptr = g_p4_hal_ctx;
    let i: i32 = 0;
    while (i < 64) { store_u8(ctx + i, 0); i = i + 1; }
    store_i64(ctx + 0, i64(target));
    store_i64(ctx + 8, i64(carrier_name));
    store_i64(ctx + 16, i64(env));
    store_i64(ctx + 24, i64(activity));
    store_i64(ctx + 32, i64(native_activity));
    if (td_hal_init(ctx) == 0) {
        p4_hal_fail_log(td_hal_last_error());
        return 0;
    }
    g_p4_hal_ok = 1;
    return 1;
}
)AST";
        if(carrier=="native"){
            bootstrap+=R"AST(
fn ANativeActivity_onCreate(activity: ptr, saved: ptr, saved_size: i64) : void {
    g_p4_vm = load_ptr(activity + 8);
    g_p4_env = load_ptr(activity + 16);
    g_p4_activity = load_ptr(activity + 24);
    let ok: i32 = p4_hal_init("android-native-aarch64", "native", g_p4_env, g_p4_activity, activity);
    p4_log("p4 ANativeActivity_onCreate （安卓原生窗口）");
}
)AST";
        }else{
            bootstrap+=R"AST(
fn ANativeActivity_onCreate(activity: ptr, saved: ptr, saved_size: i64) : void {
    p4_log("p4 ANativeActivity_onCreate unexpected on 安卓窗口 carrier");
}
)AST";
        }
    }else{
    bootstrap+=R"AST(
fn p4_native_start(activity: ptr) : void { p4_log("p4 onStart"); }
fn p4_native_resume(activity: ptr) : void { p4_log("p4 onResume"); }
fn p4_native_pause(activity: ptr) : void { p4_log("p4 onPause"); }
fn p4_native_stop(activity: ptr) : void { p4_log("p4 onStop"); }
fn p4_native_destroy(activity: ptr) : void { p4_log("p4 onDestroy"); g_p4_shown = 0; }
fn p4_native_low_memory(activity: ptr) : void { p4_log("p4 onLowMemory"); }
fn ANativeActivity_onCreate(activity: ptr, saved: ptr, saved_size: i64) : void {
    g_p4_vm = load_ptr(activity + 8);
    g_p4_env = load_ptr(activity + 16);
    g_p4_activity = load_ptr(activity + 24);
    let callbacks: ptr = load_ptr(activity + 0);
    let z: ptr = 0;
    if (callbacks != z) {
        *(callbacks + 0) = p4_native_start;
        *(callbacks + 8) = p4_native_resume;
        *(callbacks + 24) = p4_native_pause;
        *(callbacks + 32) = p4_native_stop;
        *(callbacks + 40) = p4_native_destroy;
        *(callbacks + 104) = p4_native_low_memory;
    }
    p4_log("p4 ANativeActivity_onCreate （安卓原生窗口）");
}
)AST";
    }
    auto jniFn=[&](const std::string& method,const std::string& params,
                   const std::string& ret,const std::string& body){
        bootstrap+="fn "+jniPrefix+method+"("+params+") : "+ret+" {\n"+body+"}\n";
    };
    if(useRuntime){
        // Symbol-lookup fallbacks forwarding to the runtime; when
        // td_activity_init's RegisterNatives probe hits, ART binds
        // the runtime functions directly and these are not called.
        if(carrier=="native"){
            // HAL native init already claimed td_input_init +
            // td_activity_init in ANativeActivity_onCreate; do not
            // init twice. On HAL failure the app event must not run.
            jniFn("nativeOnActivityCreate","env: ptr, clazz: ptr, activity: ptr","void",
                  "    g_p4_env = env;\n    g_p4_activity = activity;\n"
                  "    p4_log(\"p4 nativeOnActivityCreate\");\n"
                  "    if (g_p4_hal_ok != 0) { p4_on_create(); }\n");
        }else{
            jniFn("nativeOnActivityCreate","env: ptr, clazz: ptr, activity: ptr","void",
                  "    g_p4_env = env;\n    g_p4_activity = activity;\n"
                  "    let z: ptr = 0;\n"
                  "    let ok: i32 = p4_hal_init(\"android-activity-aarch64\", \"activity\", env, activity, z);\n"
                  "    p4_log(\"p4 nativeOnActivityCreate\");\n"
                  "    if (ok != 0) { p4_on_create(); }\n");
        }
        jniFn("nativeOnStart","env: ptr, clazz: ptr, handle: i64","void",
              "    p4_log(\"p4 nativeOnStart\");\n");
        jniFn("nativeOnDestroy","env: ptr, clazz: ptr, activity: ptr","void",
              "    p4_log(\"p4 nativeOnDestroy\");\n    g_p4_shown = 0;\n"
              "    td_activity_destroy(env, clazz, activity);\n");
        jniFn("nativeOnTouchEvent","env: ptr, clazz: ptr, handle: i64, event: ptr","bool",
              "    if (td_on_touch_event(env, clazz, handle, event) != 0) { return true; }\n"
              "    return false;\n");
        jniFn("nativeOnKeyEvent","env: ptr, clazz: ptr, handle: i64, event: ptr","bool",
              "    if (td_on_key_event(env, clazz, handle, event) != 0) { return true; }\n"
              "    return false;\n");
        jniFn("nativeOnPermissionResult","env: ptr, clazz: ptr, handle: i64, request: i32, perms: ptr, results: ptr","void",
              "    td_on_permission_result(env, clazz, handle, request, perms, results);\n");
        jniFn("nativeOnActivityResult","env: ptr, clazz: ptr, handle: i64, request: i32, result: i32, data: ptr","void",
              "    td_on_activity_result(env, clazz, handle, request, result, data);\n");
        jniFn("nativeOnTaskEvent","env: ptr, clazz: ptr, handle: i64, kind: i32, task: i64","void",
              "    td_on_task_event(env, clazz, handle, kind, task);\n");
        jniFn("nativeOnBroadcast","env: ptr, clazz: ptr, handle: i64, action: ptr, intent: ptr","void",
              "    td_on_broadcast(env, clazz, handle, action, intent);\n");
        jniFn("nativeOnUiResume","env: ptr, clazz: ptr","void",
              "    td_on_ui_resume();\n");
        jniFn("nativeOnFrame","env: ptr, clazz: ptr, frame_time: i64","void",
              "    td_hal_on_frame_presented(frame_time);\n");
    }else{
        jniFn("nativeOnActivityCreate","env: ptr, clazz: ptr, activity: ptr","void",
              "    g_p4_env = env;\n    g_p4_activity = activity;\n"
              "    p4_log(\"p4 nativeOnActivityCreate\");\n    p4_on_create();\n");
        jniFn("nativeOnStart","env: ptr, clazz: ptr, handle: i64","void",
              "    p4_log(\"p4 nativeOnStart\");\n");
        jniFn("nativeOnDestroy","env: ptr, clazz: ptr, activity: ptr","void",
              "    p4_log(\"p4 nativeOnDestroy\");\n    g_p4_shown = 0;\n");
        jniFn("nativeOnTouchEvent","env: ptr, clazz: ptr, handle: i64, event: ptr","bool",
              "    p4_log(\"p4 touch\");\n    return true;\n");
        jniFn("nativeOnKeyEvent","env: ptr, clazz: ptr, handle: i64, event: ptr","bool",
              "    p4_log(\"p4 key\");\n    return true;\n");
        jniFn("nativeOnPermissionResult","env: ptr, clazz: ptr, handle: i64, request: i32, perms: ptr, results: ptr","void",
              "    p4_log(\"p4 permission result\");\n");
        jniFn("nativeOnActivityResult","env: ptr, clazz: ptr, handle: i64, request: i32, result: i32, data: ptr","void",
              "    p4_log(\"p4 activity result\");\n");
        jniFn("nativeOnTaskEvent","env: ptr, clazz: ptr, handle: i64, kind: i32, task: i64","void",
              "    p4_log(\"p4 task event\");\n");
        jniFn("nativeOnBroadcast","env: ptr, clazz: ptr, handle: i64, context: ptr, intent: ptr","void",
              "    p4_log(\"p4 broadcast\");\n");
        jniFn("nativeOnUiResume","env: ptr, clazz: ptr","void",
              "    p4_log(\"p4 ui resume (no runtime)\");\n");
        jniFn("nativeOnFrame","env: ptr, clazz: ptr, frame_time: i64","void",
              "    p4_log(\"p4 frame (no runtime)\");\n");
    }

    // The classic Parser resets the process-global type tables; the
    // lowering result indexes structs through them, so save/restore.
    auto savedStructs=g_structs;auto savedStructIndex=g_structIndex;
    auto savedEnums=g_enums;auto savedEnumIndex=g_enumIndex;
    auto savedEnumConsts=g_enumConsts;auto savedTypeAlias=g_typeAlias;
    // Runtime TU (amalgamated common+r1..r8), parsed separately;
    // its type tables are snapshotted for its own compileProgram.
    std::string runtimeSource;
    if(useRuntime){
        std::string dir=p5RuntimeDir(runtimeDir,argv[0]);
        if(dir.empty())
            throw Error("build-t-apk: .ast runtime sources not found "
                        "(--runtime-dir <dir> with td_runtime_r1.ast, "
                        "or --no-runtime for the P4 bootstrap only)");
        std::cerr<<"aster build-t-apk: splicing .ast runtime from "
                 <<dir<<" (single-source amalgamation, own TU)\n";
        runtimeSource=p5AmalgamateRuntime(dir);
        std::string prelude;
        for(int i=0;i<13;++i){
            prelude+="let __td_jni_class_"+std::to_string(i)+
                     ": ptr = 0;\n";
            prelude+="let __td_jni_method_"+std::to_string(i)+
                     ": ptr = 0;\n";
        }
        prelude+=
            "extern fn td_log(is_warn: i32, msg: ptr) : void;\n"
            "extern fn td_hal_select_target(target: ptr) : i32;\n"
            "extern fn td_hal_init(ctx: ptr) : i32;\n"
            "extern fn td_hal_last_error() : i32;\n"
            "extern fn td_hal_m2_start() : i32;\n"
            "extern fn td_hal_on_frame_presented(frame_time: i64) : void;\n"
            "extern fn td_on_ui_resume() : void;\n"
            "extern fn td_activity_destroy(env: ptr, clazz: ptr, activity: ptr) : void;\n"
            "extern fn td_on_touch_event(env: ptr, clazz: ptr, handle: i64, event: ptr) : u8;\n"
            "extern fn td_on_key_event(env: ptr, clazz: ptr, handle: i64, event: ptr) : u8;\n"
            "extern fn td_on_permission_result(env: ptr, clazz: ptr, handle: i64, request: i32, perms: ptr, results: ptr) : void;\n"
            "extern fn td_on_activity_result(env: ptr, clazz: ptr, handle: i64, request: i32, result: i32, data: ptr) : void;\n"
            "extern fn td_on_task_event(env: ptr, clazz: ptr, handle: i64, kind: i32, task: i64) : void;\n"
            "extern fn td_on_broadcast(env: ptr, clazz: ptr, handle: i64, action: ptr, intent: ptr) : void;\n";
        bootstrap=prelude+bootstrap;
    }
    if(const char* dumpPath=std::getenv("ASTER_P7_DUMP_BOOTSTRAP")){
        std::ofstream dump(dumpPath); dump<<bootstrap;
    }
    Parser parser(bootstrap,false,"",nullptr,"<p4-bootstrap>");
    parser.parse();
    g_structs=savedStructs;g_structIndex=savedStructIndex;
    g_enums=savedEnums;g_enumIndex=savedEnumIndex;
    g_enumConsts=savedEnumConsts;g_typeAlias=savedTypeAlias;
    // Bootstrap string literals share the __aster_string_N namespace
    // with lowering's; rename them apart (globals + Expr::String refs).
    // This must run BEFORE the parser.functions are moved into
    // result.functions below: the rename walks fn.body, and a moved-from
    // Function has an empty body, so renaming after the move left every
    // bootstrap reference pointing at __aster_string_N -- resolving to
    // lowering's unrelated strings where the numbers overlapped and to
    // undefined __aster_string_obj0_N symbols past them (device dlopen
    // failure, P4 round 3). The globals were renamed either way, which
    // is why __aster_p4_string_* definitions existed with no references.
    {
        std::map<std::string,std::string> stringRenames;
        for(auto& g:parser.globals)
            if(g.name.rfind("__aster_string_",0)==0){
                std::string renamed="__aster_p4_string_"+g.name.substr(15);
                stringRenames[g.name]=renamed;g.name=renamed;
            }
        std::function<void(Expr*)> fixExpr=[&](Expr* e){
            if(!e)return;
            if(e->k==Expr::String){
                auto it=stringRenames.find(e->name);
                if(it!=stringRenames.end())e->name=it->second;
            }
            fixExpr(e->a.get());fixExpr(e->b.get());
            for(auto& arg:e->args)fixExpr(arg.get());
        };
        std::function<void(std::vector<Stmt>&)> fixStmts=
            [&](std::vector<Stmt>& body){
                for(auto& stmt:body){
                    fixExpr(stmt.expr.get());fixExpr(stmt.idx.get());
                    for(auto& ce:stmt.caseExprs)fixExpr(ce.get());
                    fixStmts(stmt.thenBody);fixStmts(stmt.elseBody);
                    fixStmts(stmt.forInit);fixStmts(stmt.forStep);
                    for(auto& cb:stmt.caseBodies)fixStmts(cb);
                }
            };
        for(auto& fn:parser.functions)fixStmts(fn.body);
        for(auto& g:parser.globals){
            fixExpr(g.initExpr.get());fixStmts(g.runtimeInitStatements);
        }
    }
    for(auto& fn:parser.functions){
        for(const auto& rn:renames)if(fn.name==rn.first){
            fn.name=rn.second;
            // Match the lowering stub signature exactly (e.g. a 文本
            // parameter is Ty::string, not a bare ptr).
            for(const auto& prim:primitives)if(prim.symbol==rn.second){
                fn.paramTypes=prim.params;fn.retType=prim.ret;
                fn.paramPtr.assign(prim.params.size(),false);
                for(size_t i=0;i<prim.params.size();++i)
                    fn.paramPtr[i]=prim.params[i].k==Ty::Ptr;
            }
        }
        bool duplicate=false;
        for(const auto& existing:result.functions)
            if(existing.name==fn.name&&!existing.external)duplicate=true;
        if(!duplicate)result.functions.push_back(std::move(fn));
    }
    for(auto& g:parser.globals)result.globals.push_back(std::move(g));

    auto funcs=compileProgram(result.functions,result.globals,true,false,false,false,false);
    if(funcs.empty())throw Error("build-t-apk produced no functions");
    std::string tempObj=output+".aster-tmp.o";
    std::string tempRuntimeObj=output+".aster-tmp-runtime.o";
    std::string tempSo=output+".aster-tmp.so";
    std::vector<std::string> linkObjs={tempObj};
    try{
        writeObject(tempObj,funcs,result.globals,true);
        if(useRuntime){
            Parser runtimeParser(runtimeSource,false,"",nullptr,
                                 "<td-runtime>");
            runtimeParser.parse();
            auto runtimeFuncs=compileProgram(
                runtimeParser.functions,runtimeParser.globals,
                true,false,false,false,false);
            if(runtimeFuncs.empty())
                throw Error("build-t-apk: runtime produced no functions");
            writeObject(tempRuntimeObj,runtimeFuncs,
                        runtimeParser.globals,true);
            g_structs=savedStructs;g_structIndex=savedStructIndex;
            g_enums=savedEnums;g_enumIndex=savedEnumIndex;
            g_enumConsts=savedEnumConsts;g_typeAlias=savedTypeAlias;
            linkObjs.push_back(tempRuntimeObj);
        }
        linkSharedObjects(linkObjs,tempSo,"lib"+soName+".so",
                          useRuntime
                              ? std::vector<std::string>{
                                    "liblog.so","libc.so","libdl.so"}
                              : std::vector<std::string>{
                                    "liblog.so","libandroid.so",
                                    "libc.so","libm.so","libdl.so"});
    }catch(...){
        std::remove(tempObj.c_str());
        std::remove(tempRuntimeObj.c_str());
        throw;
    }
    std::remove(tempObj.c_str());
    std::remove(tempRuntimeObj.c_str());
    std::vector<uint8_t> soBytes=p4ReadBytes(tempSo);
    std::remove(tempSo.c_str());

    ApkExtras extras;
    extras.dexFiles=dexBytes;
    extras.manifestOverride=manifestBytes;
    extras.resources=apkResources;
    SigningKey key=debugKeyFor(projectKeyDir(""),2048);
    int rc=buildApk(output,packageName,soName,"arm64-v8a",soBytes,minSdk,targetSdk,
                    label,versionCode,versionName,{},key,true,false,debuggable,
                    4096,{},true,false,{},extras);
    if(rc!=0)return rc;
    std::vector<uint8_t> apkBytes=p4ReadBytes(output);
    std::cout<<"Aster v"<<kVersion<<": built .t APK ("<<carrier
             <<" carrier, "<<dexFiles.size()<<" dex, "<<apkBytes.size()
             <<" bytes, sha256 "<<sha256Hex(apkBytes)<<"): "<<output<<"\n";
    return 0;
}


// P4 independent verification command: reads the final APK bytes with
// src/verify (no shared tables with the emitter/packager).
static int runVerifyTApk(int argc,char**argv){
    std::string apk,expectCarrier,halTarget,halManifest;
    std::vector<std::string> expectPeers;
    for(int i=2;i<argc;++i){std::string a=argv[i];
        if(a=="-h"||a=="--help"){std::cout<<"aster verify-t-apk [--expect-carrier <binary/name>] [--hal-target <target-id>] [--hal-manifest <targets/x.mk>] [--expect-peer <binary/name>]... <app.apk>\n";return 0;}
        else if(a=="--expect-carrier"){if(i+1>=argc)return 2;expectCarrier=argv[++i];}
        else if(a=="--hal-target"){if(i+1>=argc)return 2;halTarget=argv[++i];}
        else if(a=="--hal-manifest"){if(i+1>=argc)return 2;halManifest=argv[++i];}
        else if(a=="--expect-peer"){if(i+1>=argc)return 2;expectPeers.push_back(argv[++i]);}
        else if(a.rfind("--",0)==0)return 2;
        else apk=a;}
    if(apk.empty()){std::cerr<<"aster verify-t-apk: usage: aster verify-t-apk [--expect-carrier <binary/name>] [--hal-target <target-id>] [--hal-manifest <targets/x.mk>] [--expect-peer <binary/name>]... <app.apk>\n";return 2;}
    aster::verify::HalExpect halExpect{halTarget,halManifest};
    aster::verify::Report report=aster::verify::verifyApk(apk,expectCarrier,halExpect,expectPeers);
    for(const auto& line:report.lines)std::cout<<line<<"\n";
    std::cout<<(report.ok?"PASS":"FAIL")<<" verify-t-apk "<<apk
             <<" package="<<report.packageName
             <<" main="<<report.mainActivity
             <<" dex-classes="<<report.dexClassNames.size()<<"\n";
    return report.ok?0:1;
}

int main(int argc,char**argv){
    const std::string cmd=canonicalCliCommand(argc>1?argv[1]:"");
    std::string output,soname;std::vector<std::string> needed,sources;bool pic=false,haveOutput=false,haveSoname=false,boundsCheck=false,debugLine=false,compactFrames=false,gcSections=false,stripSymtab=false,verbose=false;
    std::vector<std::string> gcKeep; // v0.23.82-dev: extra GC roots, see --gc-keep.
    // v0.23.54-dev: load-segment page size. 4096 is the default (and the historical
    // value); 16384 is required so an app with targetSdk >= 35 loads on Android 15+
    // 16 KB-page devices. Only these two are accepted.
    uint64_t pageSize=4096;
    // Where @embed("...") and `include "..."` resolve their relative paths:
    // --embed-dir / --include-dir when given, otherwise the directory the file
    // that wrote the path lives in.
    std::string embedDir;
    std::string includeDir;   // v0.23.13-dev (P3.4)
    // Path resolution is build-wide, so the two directories are published once
    // and every file (the top-level source and each file it includes) resolves
    // its relative paths by the same rule. It has to happen *after* the
    // arguments are read: publishing before the parse is how --embed-dir and
    // --include-dir would both silently do nothing.
    auto publishPathOpts=[&](){ g_srcPathOpts.embedDir=embedDir;g_srcPathOpts.includeDir=includeDir; };
    // v0.23.85-dev (limits batch 3): nesting caps, configurable per run.
    // --max-nesting-depth N: parser nesting, default 256 (Clang's
    // -fbracket-depth default), accepted 16..2048. --max-lowering-depth N:
    // sema/codegen/lowering walks, default 2048, accepted 64..3072. The
    // effective lowering cap is max(lower, parse): a tree the parser
    // accepted must never be refused by a later walk. The upper bounds
    // are measured, not guessed: on the 8 MiB process stack the parser
    // segfaults past ~3500 guard units (zh parens: clean at 3072,
    // segfault at 4096; en parens clean at 5120, segfault at 6144;
    // en ifs clean at 4096, segfault at 5120), so 2048 keeps at least
    // 40% margin on every path; the lowering walks segfault past ~3350
    // flat-chain terms (3300 compiles and runs, 3400 segfaults), so
    // 3072 is the largest verified-safe value. The lower bounds keep a
    // mistyped value from silently refusing ordinary programs.
    uint64_t maxParseDepthOpt=256, maxLoweringDepthOpt=2048;
    auto effectiveLoweringDepth=[&]()->unsigned{ return (unsigned)std::max(maxLoweringDepthOpt,maxParseDepthOpt); };
    auto applyDepthOpts=[&](){
        g_maxParseDepth=(unsigned)maxParseDepthOpt;
        g_maxLoweringDepth=effectiveLoweringDepth();
        aster_cn::setMaxNestingDepth((unsigned)maxParseDepthOpt);
    };
    // Parses one --max-*-depth value; false means out of range or not a
    // decimal integer (the caller prints the command's own message).
    auto parseDepthValue=[&](const char* v,uint64_t lo,uint64_t hi,uint64_t& out)->bool{
        uint64_t parsed=0;
        if(!parseCliUInt(v,hi,parsed)||parsed<lo)return false;
        out=parsed; return true;
    };
    // v0.23.82-dev: --gc-keep NAME[,NAME...], repeatable. Names an extra
    // garbage-collection root (a function or data symbol) kept alongside the
    // entry points: dlopen/dlsym entry points such as a headless test harness
    // (headless_init, aui_headless_render, aui_debug_rect) are unreachable
    // from ANativeActivity_onCreate, so a GC'd .so drops them unless named
    // here. Unknown names are silently ignored: a root that no input object
    // defines simply never matches.
    auto addGcKeep=[&](const std::string& v){
        size_t at=0;
        while(at<=v.size()){
            const size_t comma=v.find(',',at);
            const std::string name=v.substr(at,comma==std::string::npos?std::string::npos:comma-at);
            if(!name.empty())gcKeep.push_back(name);
            if(comma==std::string::npos)break;
            at=comma+1;
        }
    };
    auto parseArgs=[&](int from)->bool{
        for(int i=from;i<argc;++i){const std::string a=argv[i];
            if(a=="-o"){if(i+1>=argc)return false;output=argv[++i];haveOutput=true;}
            else if(a=="--pic")pic=true;
            else if(a=="--bounds-check")boundsCheck=true;
            else if(a=="--gc-sections")gcSections=true;
            else if(a=="--gc-keep"){if(i+1>=argc)return false;addGcKeep(argv[++i]);}
            else if(a.rfind("--gc-keep=",0)==0)addGcKeep(a.substr(10));
            else if(a=="--strip")stripSymtab=true;
            else if(a=="--verbose")verbose=true;
            else if(a=="-g"||a=="--debug-line")debugLine=true;
            else if(a=="--compact-frames")compactFrames=true;
            else if(a=="--max-nesting-depth"){if(i+1>=argc){std::cerr<<"aster: --max-nesting-depth requires an argument\n";return false;} if(!parseDepthValue(argv[++i],16,2048,maxParseDepthOpt)){std::cerr<<"aster: --max-nesting-depth must be a decimal integer between 16 and 2048\n";return false;}}
            else if(a.rfind("--max-nesting-depth=",0)==0){if(!parseDepthValue(a.c_str()+20,16,2048,maxParseDepthOpt)){std::cerr<<"aster: --max-nesting-depth must be a decimal integer between 16 and 2048\n";return false;}}
            else if(a=="--max-lowering-depth"){if(i+1>=argc){std::cerr<<"aster: --max-lowering-depth requires an argument\n";return false;} if(!parseDepthValue(argv[++i],64,3072,maxLoweringDepthOpt)){std::cerr<<"aster: --max-lowering-depth must be a decimal integer between 64 and 3072\n";return false;}}
            else if(a.rfind("--max-lowering-depth=",0)==0){if(!parseDepthValue(a.c_str()+21,64,3072,maxLoweringDepthOpt)){std::cerr<<"aster: --max-lowering-depth must be a decimal integer between 64 and 3072\n";return false;}}
            else if(a=="--soname"){if(i+1>=argc)return false;soname=argv[++i];haveSoname=true;}
            else if(a=="--needed"){if(i+1>=argc)return false;needed.emplace_back(argv[++i]);}
            else if(a.rfind("--soname=",0)==0){soname=a.substr(9);haveSoname=true;}
            else if(a.rfind("--needed=",0)==0)needed.emplace_back(a.substr(9));
            else if(a=="--embed-dir"){if(i+1>=argc)return false;embedDir=argv[++i];}
            else if(a.rfind("--embed-dir=",0)==0)embedDir=a.substr(12);
            else if(a=="--include-dir"){if(i+1>=argc)return false;includeDir=argv[++i];}
            else if(a.rfind("--include-dir=",0)==0)includeDir=a.substr(14);
            else if(a=="--page-size"){if(i+1>=argc){std::cerr<<"aster: --page-size requires an argument\n";return false;} if(!parseCliUInt(argv[++i],16384,pageSize)){std::cerr<<"aster: --page-size must be a decimal integer between 0 and 16384\n";return false;}}
            else if(a.rfind("--page-size=",0)==0){if(!parseCliUInt(a.c_str()+12,16384,pageSize)){std::cerr<<"aster: --page-size must be a decimal integer between 0 and 16384\n";return false;}}
            else if(!a.empty()&&a[0]=='-')return false;
            else sources.push_back(a);
        }
        if(haveSoname&&soname.empty()){std::cerr<<"Aster: --soname requires a non-empty library name\n";return false;}
        for(const auto& lib:needed)if(lib.empty()){std::cerr<<"Aster: --needed requires a non-empty library name\n";return false;}
        // v0.23.77-dev (audit A-16): a repeated --needed used to become a
        // repeated DT_NEEDED, which no linker emits and readers treat as a
        // mistake. Keep the first occurrence and the order it was given in.
        {
            std::vector<std::string> unique;
            for(const auto& lib:needed){
                bool seen=false;
                for(const auto& u:unique)if(u==lib){seen=true;break;}
                if(!seen)unique.push_back(lib);
            }
            needed.swap(unique);
        }
        if(pageSize!=4096&&pageSize!=16384){std::cerr<<"Aster: --page-size must be 4096 or 16384 (got "<<pageSize<<")\n";return false;}
        publishPathOpts();
        applyDepthOpts();
        return haveOutput;
    };
    try{
        if(cmd=="help"){
            std::cout<<kUsage;
            return 0;
        }
        // Phase 1 daemon: `aster serve` (foreground by default),
        // `aster serve stop`, `aster serve status`. The daemon serves one
        // project; see the service layer just above main().
        if(cmd=="serve"){
            std::string sub, projectOpt=".", socketDirOpt;
            bool detached=false;
            auto usageError=[&](){
                std::cerr<<"aster serve: usage: aster serve [--project DIR] [--socket-dir DIR]\n"
                            "             aster serve stop [--project DIR] [--socket-dir DIR]\n"
                            "             aster serve status [--project DIR] [--socket-dir DIR]\n";
                return 2;
            };
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                else if(a=="stop"||a=="status"){ if(!sub.empty()) return usageError(); sub=a; }
                else if(a=="--project"){ if(i+1>=argc) return usageError(); projectOpt=argv[++i]; }
                else if(a.rfind("--project=",0)==0) projectOpt=a.substr(10);
                else if(a=="--socket-dir"){ if(i+1>=argc) return usageError(); socketDirOpt=argv[++i]; }
                else if(a.rfind("--socket-dir=",0)==0) socketDirOpt=a.substr(13);
                else if(a=="--detached") detached=true;
                else return usageError();
            }
            const std::string projectDir=daemonCanonicalDir(projectOpt);
            if(sub=="stop") return daemonStopCommand(projectDir,socketDirOpt);
            if(sub=="status") return daemonStatusCommand(projectDir,socketDirOpt);
            return daemonServeMain(projectDir,socketDirOpt,detached);
        }
#if ASTER_CN_FRONTEND_AVAILABLE
        if (cmd == "fmt") {
            bool writeBack = false, checkOnly = false, hasLanguageOverride = false;
            aster_cn::Language languageOverride = aster_cn::Language::Zh;
            std::string input;
            auto usageError = [&]() {
                std::cerr << "aster fmt: usage: aster fmt [--language zh|en] [--check|--write] <source.ast>\n";
                return 2;
            };
            for (int i = 2; i < argc; ++i) {
                const std::string argument = argv[i];
                if (argument == "-h" || argument == "--help") {
                    std::cout << "Usage: aster fmt [--language zh|en] [--check|--write] <source.ast>\n"
                                 "Formats indentation with four spaces; default output is stdout.\n";
                    return 0;
                } else if (argument == "--check") {
                    if (writeBack) return usageError();
                    checkOnly = true;
                } else if (argument == "--write") {
                    if (checkOnly) return usageError();
                    writeBack = true;
                } else if (argument == "--language") {
                    if (i + 1 >= argc) return usageError();
                    const std::string value = argv[++i];
                    if (value == "zh") languageOverride = aster_cn::Language::Zh;
                    else if (value == "en") languageOverride = aster_cn::Language::En;
                    else return usageError();
                    hasLanguageOverride = true;
                } else if (argument.rfind("--language=", 0) == 0) {
                    const std::string value = argument.substr(11);
                    if (value == "zh") languageOverride = aster_cn::Language::Zh;
                    else if (value == "en") languageOverride = aster_cn::Language::En;
                    else return usageError();
                    hasLanguageOverride = true;
                } else if (!argument.empty() && argument[0] == '-') {
                    return usageError();
                } else if (input.empty()) {
                    input = argument;
                } else {
                    return usageError();
                }
            }
            if (input.empty()) return usageError();
            const std::string source = readFile(input);
            g_cnDiagnosticActive = true;
            g_cnDiagnosticLanguage = hasLanguageOverride ? languageOverride : aster_cn::Language::Zh;
            const aster_cn::Language language = aster_cn::selectLanguage(
                source, hasLanguageOverride, languageOverride);
            g_cnDiagnosticLanguage = language;
            const std::string formatted = aster_cn::formatSource(source, language);
            if (checkOnly) {
                if (formatted != source) {
                    std::cerr << "aster fmt: formatting required: " << input << "\n";
                    return 1;
                }
                std::cout << "aster fmt: already formatted: " << input << "\n";
                return 0;
            }
            if (writeBack) {
                if (formatted != source) writeFormattedSourceAtomic(input, formatted);
                std::cout << "aster fmt: formatted " << input << "\n";
            } else {
                std::cout.write(formatted.data(), static_cast<std::streamsize>(formatted.size()));
            }
            return 0;
        }
#endif
        if(cmd=="pack"){
            std::string srcDir="stdlib", outDir="./packages/standard";
            bool checkOnly=false; std::string checkDir;
            auto usageError=[&](){
                std::cerr<<"aster pack: usage: aster pack [--src-dir DIR] [--out DIR] [--check DIR]\n";
                return 2;
            };
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                else if(a=="--src-dir"){if(i+1>=argc)return usageError();srcDir=argv[++i];}
                else if(a.rfind("--src-dir=",0)==0)srcDir=a.substr(10);
                else if(a=="--out"){if(i+1>=argc)return usageError();outDir=argv[++i];}
                else if(a.rfind("--out=",0)==0)outDir=a.substr(6);
                else if(a=="--check"){if(i+1>=argc)return usageError();checkOnly=true;checkDir=argv[++i];}
                else if(a.rfind("--check=",0)==0){checkOnly=true;checkDir=a.substr(8);}
                else return usageError();
            }
            PkgManifest manifest=pkgBuildManifest(srcDir);
            if(checkOnly){
                // --check regenerates the manifest from the canonical
                // sources, std.o included: build the object to a scratch
                // file (never inside the package under check), hash it
                // into the manifest, then remove the scratch file.
                const std::string tmpDir=std::getenv("TMPDIR")?std::getenv("TMPDIR"):"/tmp";
                std::string tmpStdObject;
                try {
                    tmpStdObject=mkTempPath(tmpDir,"aster-pack-std");
                    pkgBuildStdObject(srcDir+"/aster_std.ast",tmpStdObject);
                    pkgAppendStdObjectHash(manifest,tmpStdObject);
                } catch (...) {
                    if(!tmpStdObject.empty()) std::remove(tmpStdObject.c_str());
                    throw;
                }
                std::remove(tmpStdObject.c_str());
                const std::string storedPath=pkgManifestPathFor(checkDir);
                if(!fileExists(storedPath)){std::cerr<<"aster pack: no manifest in "<<checkDir<<"\n";return 1;}
                const PkgManifest stored=pkgManifestFromJson(
                    PkgJsonParser(readFile(storedPath),storedPath).parse(),storedPath);
                const std::string diff=pkgManifestDiff(manifest,stored);
                if(!diff.empty()){
                    std::cerr<<"aster pack: manifest check failed for "<<checkDir<<": "<<diff<<"\n";
                    return 1;
                }
                // §11.1: the diff above only compares the stored manifest
                // against the canonical sources; also verify the package
                // directory's own files against the hashes the manifest
                // records, so a tampered copy inside the package fails.
                // pkgManifestPathFor accepts a directory or a manifest.json
                // path, so the package dir is its dirname ("." when the
                // path has no directory part).
                const std::string pkgDir=dirNameOf(storedPath);
                if(const std::string fileErr=pkgVerifyPackageFiles(
                       pkgDir.empty()?std::string("."):pkgDir,stored);!fileErr.empty()){
                    std::cerr<<"aster pack: manifest check failed for "<<checkDir<<": "<<fileErr<<"\n";
                    return 1;
                }
                std::cout<<"aster pack: manifest OK: "<<checkDir<<" matches the sources in "<<srcDir<<"\n";
                return 0;
            }
            // §11.1: the output directory is left read-only by a previous
            // pack, so restore the owner write bit (recursively) before
            // overwriting it; re-packing into the same directory must work.
            // Pack never deletes the directory: it only overwrites the
            // five files it owns. The --check scratch file above is
            // untouched: it is a temporary file that is deleted, not
            // package content.
            if (dirExists(outDir)) pkgChmodTree(outDir, false);
            if(!makeDirs(outDir)){std::cerr<<"aster pack: cannot create "<<outDir<<"\n";return 1;}
            if(!makeDirs(outDir+"/cn")){std::cerr<<"aster pack: cannot create "<<outDir<<"/cn\n";return 1;}
            // Copy the four sources while manifest.files still holds only
            // them: std.o is a build product, not a file in srcDir, so it
            // must never be read from there. It is built next and its
            // hash appended to the manifest before manifest.json is
            // written, so the stored manifest and the file agree.
            for(const auto& f:manifest.files)
                writeFileAtomic(outDir+"/"+f.first,readFile(srcDir+"/"+f.first));
            pkgBuildStdObject(srcDir+"/aster_std.ast",outDir+"/std.o");
            pkgAppendStdObjectHash(manifest,outDir+"/std.o");
            writeFileAtomic(outDir+"/manifest.json",pkgManifestJson(manifest));
            // §11.1: the package is read-only on disk. Lock the directory
            // tree (files and subdirectories alike, so nothing can be
            // added inside cn/ either) only after every write succeeded.
            pkgChmodTree(outDir, true);
            std::cout<<"Aster v"<<kVersion<<": packed "<<manifest.name<<" ("<<manifest.nameZh<<") "
                     <<manifest.version<<" ("<<(manifest.files.size()-1)<<" sources + std.o, "
                     <<manifest.exports.size()<<" exports) into "<<outDir<<"\n";
            return 0;
        }
        if(cmd=="complete"){
            std::string languageOpt, formatOpt="text", packageArg, fileArg, projectOpt;
            std::string cursorOpt, socketDirOpt;
            bool hasLanguageOpt=false, hasProjectOpt=false, hasCursor=false, hasStdin=false;
            auto usageError=[&](){
                std::cerr<<"aster complete: usage: aster complete [--language zh|en] [--format json|text] [--project DIR] [--socket-dir DIR] [--cursor LINE:COL] [--stdin] <package-dir|manifest.json> [file.ast]\n";
                return 2;
            };
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                else if(a=="--language"){if(i+1>=argc)return usageError();languageOpt=argv[++i];hasLanguageOpt=true;}
                else if(a.rfind("--language=",0)==0){languageOpt=a.substr(11);hasLanguageOpt=true;}
                else if(a=="--format"){if(i+1>=argc)return usageError();formatOpt=argv[++i];}
                else if(a.rfind("--format=",0)==0)formatOpt=a.substr(9);
                else if(a=="--project"){if(i+1>=argc)return usageError();projectOpt=argv[++i];hasProjectOpt=true;}
                else if(a.rfind("--project=",0)==0){projectOpt=a.substr(10);hasProjectOpt=true;}
                else if(a=="--cursor"){if(i+1>=argc)return usageError();cursorOpt=argv[++i];hasCursor=true;}
                else if(a.rfind("--cursor=",0)==0){cursorOpt=a.substr(9);hasCursor=true;}
                else if(a=="--socket-dir"){if(i+1>=argc)return usageError();socketDirOpt=argv[++i];}
                else if(a.rfind("--socket-dir=",0)==0)socketDirOpt=a.substr(13);
                else if(a=="--stdin"){hasStdin=true;}
                else if(!a.empty()&&a[0]=='-')return usageError();
                else if(packageArg.empty())packageArg=a;
                else if(fileArg.empty())fileArg=a;
                else return usageError();
            }
            if(packageArg.empty())return usageError();
            if(hasStdin&&!hasCursor)return usageError();
            if(hasCursor&&fileArg.empty())return usageError();
            long cursorLine=0, cursorCol=0;
            if(hasCursor){
                const size_t colon=cursorOpt.find(':');
                if(colon==std::string::npos)return usageError();
                char* end=nullptr;
                cursorLine=std::strtol(cursorOpt.substr(0,colon).c_str(),&end,10);
                if(!end||*end||cursorLine<1)return usageError();
                cursorCol=std::strtol(cursorOpt.substr(colon+1).c_str(),&end,10);
                if(!end||*end||cursorCol<1)return usageError();
            }
            if(hasLanguageOpt&&(languageOpt!="zh"&&languageOpt!="en"))return usageError();
            if(formatOpt!="json"&&formatOpt!="text")return usageError();
            // --project names the project directory whose aster.proj
            // supplies the [language] default (pkg style: a missing
            // directory is a clear rc=1 diagnostic, not a crash).
            // A directory without aster.proj inside is the same kind of
            // error, naming the directory.
            std::string projectPath;
            if(hasProjectOpt){
                if(!dirExists(projectOpt)){std::cerr<<"aster complete: 项目目录不存在: "<<projectOpt<<"\n";return 1;}
                const std::string candidate=projectOpt+"/aster.proj";
                if(!fileExists(candidate)){std::cerr<<"aster complete: no aster.proj in project directory: "<<projectOpt<<"\n";return 1;}
                projectPath=candidate;
            }
            const std::string manifestPath=pkgManifestPathFor(packageArg);
            if(!fileExists(manifestPath)){std::cerr<<"aster complete: no manifest: "<<manifestPath<<"\n";return 1;}
            const PkgManifest manifest=pkgManifestFromJson(
                PkgJsonParser(readFile(manifestPath),manifestPath).parse(),manifestPath);
            // Language chain: --language > file directive > per-file
            // entry > project [language] default > built-in zh. The
            // --language flag wins outright over a file directive, so it
            // is applied first and never passed to selectLanguage as an
            // override (an override would throw on a directive conflict,
            // as build still does); selectLanguage is only called with
            // hasOverride=false for the rest of the chain.
            if(projectPath.empty()){
                // No --project: the nearest aster.proj in the completed
                // file's own ancestors wins over the working directory
                // (same order as build-cn-obj's LIB8 lookup), then cwd.
                if(!fileArg.empty()){
                    std::string dir=parentDir(cnCanonicalPath(fileArg));
                    while(true){
                        const std::string candidate=dir+"/aster.proj";
                        if(fileExists(candidate)){projectPath=candidate;break;}
                        const std::string up=parentDir(dir);
                        if(up==dir)break;
                        dir=up;
                    }
                }
                if(projectPath.empty()&&fileExists("aster.proj"))projectPath="aster.proj";
            }
            aster_cn::ProjectLanguageConfig projConfig;
            if(!projectPath.empty())projConfig=aster_cn::readProjectLanguage(projectPath);
            aster_cn::Language language=aster_cn::Language::Zh;
            // --stdin carries the editor's unsaved text for this file; it
            // is parsed in place and never written back to disk. It is
            // read once, up front, so the cursor path below and the
            // language chain share the same effective source.
            std::string stdinText;
            if(hasStdin)stdinText=std::string(std::istreambuf_iterator<char>(std::cin),
                                               std::istreambuf_iterator<char>());
            const std::string fileSrc=hasStdin?stdinText:(!fileArg.empty()?readFile(fileArg):std::string());
            if(hasLanguageOpt){
                language=languageOpt=="en"?aster_cn::Language::En:aster_cn::Language::Zh;
            }else if(!fileArg.empty()){
                language=aster_cn::selectLanguage(fileSrc,false,aster_cn::Language::Zh,projConfig,fileArg);
            }else{
                // No file and no flag: the project default, if any, via
                // the same selectLanguage chain (empty source, so only
                // the project default and the allowed check apply).
                language=aster_cn::selectLanguage(std::string(),false,aster_cn::Language::Zh,projConfig);
            }
            if(hasCursor){
                // Phase 3: when a service is already running for this
                // project, answer from its resident parses; any failure
                // falls through to the cold path below (same bytes).
                // Probe-only: this never launches a daemon (see
                // daemonTryComplete).
                if(!projectPath.empty()){
                    char cwdBuf[4096];
                    const std::string cwd=getcwd(cwdBuf,sizeof cwdBuf)?cwdBuf:std::string(".");
                    auto absPath=[&](const std::string& p){
                        if(p.empty()||p[0]=='/') return p;
                        return cwd+"/"+p;
                    };
                    const std::string projectDir=daemonCanonicalDir(absPath(parentDir(projectPath)));
                    std::string daemonOut;
                    CmpTiming daemonTiming;
                    if(daemonTryComplete(projectDir,socketDirOpt,absPath(fileArg),fileSrc,
                                         cursorLine,cursorCol,
                                         language==aster_cn::Language::Zh,formatOpt,
                                         absPath(manifestPath),daemonOut,daemonTiming)==0){
                        std::cout<<daemonOut;
                        return 0;
                    }
                }
                return cmpCompleteWithCursor(manifest,language==aster_cn::Language::Zh,
                                             formatOpt,projectPath,projConfig,fileArg,
                                             fileSrc,cursorLine,cursorCol);
            }
            const bool zh=language==aster_cn::Language::Zh;
            std::vector<const PkgExport*> shown;
            for(const auto& e:manifest.exports)shown.push_back(&e);
            if(formatOpt=="json"){
                std::string out="[\n";
                for(size_t i=0;i<shown.size();++i){
                    if(i)out+=",\n";
                    out+="  "+pkgExportJson(*shown[i]);
                }
                out+="\n]\n";
                std::cout<<out;
            }else{
                // Text mode is one tab-separated row per export, so a
                // multi-line doc is flattened to one line here (JSON
                // above keeps the raw newlines). The doc column follows
                // the selected language: Chinese for a zh file, English
                // for an en file, falling back to the other language
                // when the selected one is empty.
                for(const auto* e:shown){
                    const std::string& docText = zh ? (e->doc.empty() ? e->docEn : e->doc)
                                                    : (e->docEn.empty() ? e->doc : e->docEn);
                    std::string flat;
                    for(const char c:docText){
                        if(c=='\n'||c=='\t')flat+=' ';
                        else if(c!='\r')flat+=c;
                    }
                    std::cout<<(zh&&!e->nameZh.empty()?e->nameZh:e->name)<<"\t"<<e->kind<<"\t"<<e->signature<<"\t"<<flat<<"\n";
                }
            }
            return 0;
        }
        if(cmd=="diagnose-t"){
            // P3: .t frontend only — parse .t files, print per-file
            // PASS/FAIL + first error, exit non-zero on any FAIL.
            return aster::tfrontend::runDiagnoseT(argc,argv);
        }
        if(cmd=="lower-t"){
            // P3: .t lowering对照 — lower each file, print counts.
            return runLowerT(argc,argv);
        }
        if(cmd=="build-t"){
            // P3: .t lowering + existing backend -> ELF/.so.
            return runBuildT(argc,argv);
        }
        if(cmd=="build-t-apk"){
            // P4: .t lowering + carrier DEX + binding/manifest -> APK.
            return runBuildTApk(argc,argv);
        }
        if(cmd=="verify-t-apk"){
            // P4: independent byte-level APK/DEX verification.
            return runVerifyTApk(argc,argv);
        }
        if(cmd=="diagnose"){
            // Phase 3 (DESIGN.md §6.3): structured diagnostics from the
            // build's front half — parse + merge + preprocess + the TU
            // loop — with no link, packaging or signing. The output is
            // the same first error `aster build` would report, as JSON
            // (default) or text. A daemon attempt is added in segment 4;
            // any daemon failure falls through to this cold path.
            std::string projectOpt=".", socketDirOpt, formatOpt="json";
            bool declInvalidationDiag=true;
            auto usageError=[&](){
                std::cerr<<"aster diagnose: usage: aster diagnose [--project DIR] [--socket-dir DIR] [--format json|text] [--decl-invalidation] [--no-decl-invalidation]\n";
                return 2;
            };
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                else if(a=="--project"){if(i+1>=argc)return usageError();projectOpt=argv[++i];}
                else if(a.rfind("--project=",0)==0)projectOpt=a.substr(10);
                else if(a=="--socket-dir"){if(i+1>=argc)return usageError();socketDirOpt=argv[++i];}
                else if(a.rfind("--socket-dir=",0)==0)socketDirOpt=a.substr(13);
                else if(a=="--format"){if(i+1>=argc)return usageError();formatOpt=argv[++i];}
                else if(a.rfind("--format=",0)==0)formatOpt=a.substr(9);
                else if(a=="--decl-invalidation")declInvalidationDiag=true;
                else if(a=="--no-decl-invalidation")declInvalidationDiag=false;
                else return usageError();
            }
            if(formatOpt!="json"&&formatOpt!="text")return usageError();
            const std::string projectDir=daemonCanonicalDir(projectOpt);
            if(!dirExists(projectDir)){std::cerr<<"aster diagnose: 项目目录不存在: "<<projectOpt<<"\n";return 2;}
            if(!fileExists(projectDir+"/aster.proj")){std::cerr<<"aster diagnose: no aster.proj in project directory: "<<projectOpt<<"\n";return 2;}
            // Phase 3: when a service is already running for this project,
            // answer from it; any failure falls through to the cold path
            // below (same bytes). Probe-only: this never launches a daemon
            // (see daemonTryDiagnose).
            {
                std::string daemonOut;
                int daemonRc=-1;
                if(daemonTryDiagnose(projectDir,socketDirOpt,declInvalidationDiag,formatOpt,
                                     daemonOut,daemonRc)==0){
                    std::cout<<daemonOut;
                    return daemonRc;
                }
            }
            if(::chdir(projectDir.c_str())!=0){std::cerr<<"aster diagnose: cannot enter "<<projectDir<<"\n";return 1;}
            auto printDiags=[&](const std::vector<DiagEntry>& diags){
                std::cout<<(formatOpt=="json"?diagListJson(diags):diagListText(diags));
            };
            ProjectSpec spec;
            aster_cn::ProjectLanguageConfig langCfg;
            try {
                spec=parseProjectFile("aster.proj");
                langCfg=aster_cn::readProjectLanguage("aster.proj");
            } catch(const std::exception& e){
                printDiags(std::vector<DiagEntry>{diagFromException(e.what())});
                return 1;
            }
            if(spec.sources.empty()){
                printDiags(std::vector<DiagEntry>{
                    DiagEntry{"",0,0,"aster.proj lists no sources","error"}});
                return 1;
            }
            std::vector<aster_cn::Program> parsedSources;
            parsedSources.reserve(spec.sources.size());
            std::vector<DiagEntry> diags;
            for(const auto& sourcePath:spec.sources){
                if(!fileExists(sourcePath)){
                    diags.push_back(DiagEntry{sourcePath,0,0,"missing source "+sourcePath,"error"});
                    printDiags(diags);
                    return 1;
                }
                try {
                    const std::string source=readFile(sourcePath);
                    setSourceCache(sourcePath,source);
                    const aster_cn::Language language=aster_cn::selectLanguage(
                        source,false,aster_cn::Language::Zh,langCfg,sourcePath);
                    parsedSources.push_back(aster_cn::parseProgram(source,language,sourcePath));
                } catch(const std::exception& e){
                    diags.push_back(diagFromException(e.what()));
                    printDiags(diags);
                    return 1;
                }
            }
            BilingualBuildOpts opts;
            opts.cmd="diagnose";
            opts.diagnoseOnly=true;
            opts.jobsCount=1;
            opts.declInvalidation=declInvalidationDiag;
            try {
                const int rc=runBilingualProjectBuild(spec,langCfg,parsedSources,opts);
                if(rc!=0) return rc;  // unreachable in diagnose mode (failures throw)
            } catch(const std::exception& e){
                diags.push_back(diagFromException(e.what()));
                printDiags(diags);
                return 1;
            }
            printDiags(diags);
            return 0;
        }
        if(cmd=="pkg"){
            auto usageError=[&](){
                std::cerr<<"aster pkg: usage: aster pkg install <source> [--project DIR]\n"
                    "       aster pkg upgrade <package> [--project DIR]\n"
                    "       aster pkg list [--project DIR]\n"
                    "       aster pkg remove <package> [--project DIR]\n";
                return 2;
            };
            if(argc<3)return usageError();
            std::string sub=argv[2];
            if(sub=="-h"||sub=="--help"){std::cout<<kUsage;return 0;}
            if(sub=="安装")sub="install";
            else if(sub=="升级")sub="upgrade";
            else if(sub=="列表")sub="list";
            else if(sub=="删除")sub="remove";
            if(sub!="install"&&sub!="upgrade"&&sub!="list"&&sub!="remove")return usageError();
            std::string projectDir=".", operand;
            for(int i=3;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                else if(a=="--project"){if(i+1>=argc)return usageError();projectDir=argv[++i];}
                else if(a.rfind("--project=",0)==0)projectDir=a.substr(10);
                else if(!a.empty()&&a[0]=='-')return usageError();
                else if(operand.empty())operand=a;
                else return usageError();
            }
            if(!dirExists(projectDir)){
                std::cerr<<"aster pkg: 项目目录不存在: "<<projectDir<<"\n";return 1;
            }
            if(sub=="install"){
                if(operand.empty())return usageError();
                const PkgManifest manifest=pkgInstallSource(operand,projectDir);
                std::cout<<"aster pkg: installed "<<manifest.name<<" ("<<manifest.nameZh<<") "
                         <<manifest.version<<" from "<<operand<<"\n";
                return 0;
            }
            if(sub=="upgrade"){
                if(operand.empty())return usageError();
                const std::vector<PkgSourceEntry> entries=pkgReadLock(projectDir);
                const PkgSourceEntry* entry=nullptr;
                for(const auto& e:entries)if(e.name==operand)entry=&e;
                if(!entry){
                    std::cerr<<"aster pkg: 未记录来源，请用 install 重新安装: "<<operand<<"\n";
                    return 1;
                }
                const std::string target=projectDir+"/packages/"+operand;
                const std::string installedManifestPath=target+"/manifest.json";
                if(!fileExists(installedManifestPath)){
                    std::cerr<<"aster pkg: 包未安装: "<<operand<<"\n";return 1;
                }
                const PkgManifest installed=pkgManifestFromJson(
                    PkgJsonParser(readFile(installedManifestPath),installedManifestPath).parse(),
                    installedManifestPath);
                PkgFetchedSource fetched=pkgFetchSource(entry->source);
                const std::string fetchedDir=fetched.dir;
                const std::string fetchedTemp=fetched.tempDir;
                const std::string fetchedVersion=fetched.manifest.version;
                const std::string fetchedName=fetched.manifest.name;
                const std::string fetchedNameZh=fetched.manifest.nameZh;
                auto cleanupFetched=[&](){
                    if(!fetchedTemp.empty()&&(dirExists(fetchedTemp)||fileExists(fetchedTemp))){
                        try{pkgRemoveTree(fetchedTemp);}catch(...){}
                    }
                };
                if(fetchedName!=operand){
                    cleanupFetched();
                    std::cerr<<"aster pkg: 源里的包名是 \""<<fetchedName<<"\"，不是 \""<<operand<<"\"\n";
                    return 1;
                }
                if(fetchedVersion==installed.version){
                    cleanupFetched();
                    std::cout<<"aster pkg: "<<operand<<" ("<<installed.nameZh<<") 已是最新 "
                             <<installed.version<<" (already up to date)\n";
                    return 0;
                }
                try{
                    pkgInstallFromDir(fetchedDir,projectDir,entry->source);
                }catch(...){
                    cleanupFetched();
                    throw;
                }
                cleanupFetched();
                std::cout<<"aster pkg: upgraded "<<operand<<" ("<<fetchedNameZh<<") "
                         <<installed.version<<" -> "<<fetchedVersion<<"\n";
                return 0;
            }
            if(sub=="list"){
                if(!operand.empty())return usageError();
                // `list` enumerates installed directories, not the lock
                // file, so validate the lock version explicitly: a lock
                // written by a newer compiler must fail here too.
                try { pkgCheckLockVersion(projectDir); }
                catch(const std::exception& e){ std::cerr<<e.what()<<"\n"; return 1; }
                const std::string packagesDir=projectDir+"/packages";
                std::vector<std::string> names;
                if(dirExists(packagesDir)){
                    DIR* d=::opendir(packagesDir.c_str());
                    if(!d){std::cerr<<"aster pkg: cannot list "<<packagesDir<<"\n";return 1;}
                    while(struct dirent* e=::readdir(d)){
                        if(e->d_name[0]=='.'&&(e->d_name[1]=='\0'||(e->d_name[1]=='.'&&e->d_name[2]=='\0')))
                            continue;
                        if(e->d_name[0]=='.')continue;  // the lock file, never a package
                        names.push_back(e->d_name);
                    }
                    ::closedir(d);
                }
                std::sort(names.begin(),names.end());
                size_t shown=0;
                for(const auto& name:names){
                    const std::string dir=packagesDir+"/"+name;
                    if(!dirExists(dir))continue;
                    const std::string manifestPath=dir+"/manifest.json";
                    PkgManifest manifest;
                    try{
                        if(!fileExists(manifestPath))
                            throw Error("no manifest.json");
                        manifest=pkgManifestFromJson(
                            PkgJsonParser(readFile(manifestPath),manifestPath).parse(),manifestPath);
                    }catch(const std::exception& e){
                        std::cerr<<"aster pkg: 警告: 跳过 "<<name<<": "<<e.what()<<"\n";
                        continue;
                    }
                    std::cout<<manifest.name<<" ("<<manifest.nameZh<<") "<<manifest.version<<"\n";
                    ++shown;
                }
                if(shown==0)std::cout<<"aster pkg: 未安装包 (no packages installed)\n";
                return 0;
            }
            // remove
            if(operand.empty())return usageError();
            const std::string target=projectDir+"/packages/"+operand;
            if(!dirExists(target)){
                std::cerr<<"aster pkg: 包未安装: "<<operand<<"\n";return 1;
            }
            pkgChmodTree(target,false);
            pkgRemoveTree(target);
            try{
                pkgRemoveLockEntry(projectDir,operand);
            }catch(const std::exception& e){
                std::cerr<<"aster pkg: 警告: 锁文件未更新: "<<e.what()<<"\n";
            }
            std::cout<<"aster pkg: removed "<<operand<<" (已删除)\n";
            return 0;
        }
        // v0.23.77-dev: a project is a directory holding aster.proj. `new`
        // scaffolds one (optionally an APK project), `add` appends a source,
        // `build` compiles it with a content-keyed object cache into an
        // executable or a signed APK, `run` runs the executable, and `deps`
        // prints the make rules the same information gives a build tool.
        if(cmd=="new"){
            bool apk=false; std::string dir;
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                if(a=="--apk"){apk=true;continue;}
                if(!a.empty()&&a[0]=='-'){std::cerr<<"aster new: unknown option "<<a<<"\n";return 2;}
                if(!dir.empty()){std::cerr<<"aster new: usage: aster new [--apk] <dir>\n";return 2;}
                dir=a;
            }
            if(dir.empty()){std::cerr<<"aster new: usage: aster new [--apk] <dir>\n";return 2;}
            if(fileExists(dir)){std::cerr<<"aster new: "<<dir<<" is a file\n";return 1;}
            if(fileExists(dir+"/aster.proj")){std::cerr<<"aster new: "<<dir<<" already holds a project\n";return 1;}
            // v0.23.81-dev (CLI-P2-13): `new` used to take the directory
            // basename as the project/package name unchecked, so `foo bar`,
            // `foo-bar` and `123abc` scaffolded projects whose package
            // `com.example.<name>` only failed later at `aster build`
            // (validateApkInputs). The project name and the package name are
            // different things: the project name is the directory name and
            // may be Chinese, so `new` only requires it to be a usable
            // directory name; the Android package is derived from it with
            // packageSuffixFromProjectName and validated before anything is
            // created. A `name` line is written only when the directory name
            // is not already a plain file name, so the build output and the
            // .so keep a readable ASCII name instead of all underscores.
            const std::string name=baseNameOf(dir);
            if(name.empty()||name=="."||name==".."){
                std::cerr<<"aster new: \""<<dir<<"\" is not a usable project name: give a directory name\n";
                return 2;
            }
            std::string fileName=sanitizeFileName(name);
            if(fileName.find_first_not_of('_')==std::string::npos)fileName="app";
            std::string pkgSuffix;
            if(apk){
                pkgSuffix=packageSuffixFromProjectName(name);
                if(!validApkPackageName("com.example."+pkgSuffix)){
                    std::cerr<<"aster new: internal error: derived package \"com.example."<<pkgSuffix<<"\" is not valid\n";
                    return 2;
                }
            }
            if(!makeDirs(dir+"/src")){std::cerr<<"aster new: cannot create "<<dir<<"/src\n";return 1;}
            if(apk){
                std::string proj="# aster.proj — an APK project.\n"
                    "# kind apk compiles the sources into one shared object and wraps it\n"
                    "# in a signed NativeActivity APK; `aster build` writes build/<name>.apk.\n"
                    "kind apk\n"
                    "# The scaffolded sources are English; the default is explicit so\n"
                    "# the project builds under the compiler's Chinese default.\n"
                    "[language]\n"
                    "default = \"en\"\n"
                    "package com.example." + pkgSuffix + "\n"
                    "label " + name + "\n"
                    "# icon assets/icon.png — a PNG file (relative to this project) to use\n"
                    "# as the launcher icon instead of the built-in one; without it the\n"
                    "# built-in icon is used.\n"
                    "# Capability ticks declare the manifest entries a feature needs —\n"
                    "# notify (POST_NOTIFICATIONS), wifi-scan (location + wifi state),\n"
                    "# tts (<queries> for the TTS service), webview (INTERNET). Uncomment\n"
                    "# one to enable it, e.g.:\n"
                    "# capability notify\n";
                if(fileName!=name)proj+="name " + fileName + "\n";
                proj+="src/main.ast\n";
                writeFileAtomic(dir+"/aster.proj",proj);
                writeFileAtomic(dir+"/src/main.ast",
                    "// The shared object inside the APK. `aster build` compiles these\n"
                    "// sources for Android (PIC), links them, and signs the result.\n"
                    "// The entry must be ANativeActivity_onCreate: the manifest uses\n"
                    "// android.app.NativeActivity, which looks up exactly this symbol\n"
                    "// at launch — a bare aster_main is never called and the app\n"
                    "// crashes on start without it.\n"
                    "fn ANativeActivity_onCreate(activity: ptr, saved: ptr, savedSize: i64): i32 {\n"
                    "    return 0;\n"
                    "}\n");
            } else {
                std::string proj="# aster.proj — one source per line, in link order.\n"
                    "# Initializers run in this order, and the object holding main must\n"
                    "# hold at least one run-time initialized global (see A-21/A-22).\n"
                    "# The scaffolded sources are English; the default is explicit so\n"
                    "# the project builds under the compiler's Chinese default.\n"
                    "[language]\n"
                    "default = \"en\"\n";
                if(fileName!=name)proj+="name " + fileName + "\n";
                proj+="src/main.ast\n"
                    "src/util.ast\n"
                    "test tests/util_test.ast\n";
                writeFileAtomic(dir+"/aster.proj",proj);
                writeFileAtomic(dir+"/src/main.ast",
                    "// `aster build` compiles the sources in aster.proj and links them\n"
                    "// into build/" + fileName + ".\n"
                    "fn main(): i32 {\n"
                    "    return add(40, 2) - 42;\n"
                    "}\n");
                writeFileAtomic(dir+"/src/util.ast",
                    "fn add(a: i32, b: i32): i32 {\n"
                    "    return a + b;\n"
                    "}\n");
                if(!makeDirs(dir+"/tests")){std::cerr<<"aster new: cannot create "<<dir<<"/tests\n";return 1;}
                writeFileAtomic(dir+"/tests/util_test.ast",
                    "// `aster test` builds this against the project's non-main sources\n"
                    "// and runs it: exit 0 is a pass.\n"
                    "fn main(): i32 {\n"
                    "    if (add(2, 3) != 5) { return 1; }\n"
                    "    if (add(0, 0) != 0) { return 2; }\n"
                    "    return 0;\n"
                    "}\n");
            }
            writeFileAtomic(dir+"/.gitignore","build/\n");
            // v0.23.82-dev: an APK project signs with a per-project debug key
            // that used to be generated lazily by the first build (~3 s of
            // RSA-2048 generation inside the build). Generate it here, while
            // the scaffold is being laid down, so the first build only reuses
            // it. debugKeyFor is the same generation the build and `keygen`
            // share: it reuses an existing key pair, so a key that is already
            // there is never regenerated. A failure here must not fail the
            // scaffold — the build still generates lazily — so it only warns.
            if(apk){
                try{
                    debugKeyFor(dir,2048);
                }catch(const std::exception& e){
                    std::cerr<<"aster new: warning: the debug key was not generated ("
                             <<e.what()<<"); the first build will generate it\n";
                }
            }
            std::cout<<"Aster v"<<kVersion<<": created "<<(apk?"APK ":"")<<"project "<<dir
                     <<(apk?" (aster.proj, src/main.ast)":" (aster.proj, src/main.ast, src/util.ast)")<<"\n"
                     <<"  cd "<<dir<<" && aster build"
                     <<(apk?"":"   # or aster test");
            if(apk)std::cout<<"   # build/"<<name<<".apk";
            std::cout<<"\n";
            return 0;
        }
        if(cmd=="add"){
            std::string src, proj="aster.proj";
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                if(a=="-f"||a=="--file"){if(i+1>=argc){std::cerr<<"aster add: --file needs a path\n";return 2;}proj=argv[++i];}
                else if(!a.empty()&&a[0]=='-'){std::cerr<<"aster add: unknown option "<<a<<"\n";return 2;}
                else if(src.empty())src=a;
                else {std::cerr<<"aster add: usage: aster add <source.ast>\n";return 2;}
            }
            if(src.empty()){std::cerr<<"aster add: usage: aster add <source.ast>\n";return 2;}
            if(!fileExists(proj)){std::cerr<<"aster add: no "<<proj<<" here (create one with `aster new NAME`)\n";return 2;}
            if(!fileExists(src)){std::cerr<<"aster add: no such source: "<<src<<"\n";return 1;}
            // v0.23.81-dev (CLI-P2-3 / D-06): compare (and store) the
            // normalised path, so `./src/util.ast` and
            // `src/../src/util.ast` are recognised as the `src/util.ast`
            // that is already listed instead of being appended again.
            const std::string norm=normalizeProjPath(src);
            const ProjectSpec spec=parseProjectFile(proj);
            for(const auto& s:spec.sources)
                if(s==norm){std::cout<<"aster add: "<<norm<<" is already in "<<proj<<"\n";return 0;}
            std::string text=readFile(proj);
            if(!text.empty()&&text.back()!='\n')text.push_back('\n');
            text+=norm+"\n";
            writeFileAtomic(proj,text);
            std::cout<<"Aster v"<<kVersion<<": added "<<norm<<" to "<<proj<<" ("
                     <<(spec.sources.size()+1)<<" sources)\n";
            return 0;
        }
        if(cmd=="deps"){
            std::string obj; std::vector<std::string> srcs;
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                if(a=="-o"){if(i+1>=argc){std::cerr<<"aster deps: -o needs a path\n";return 2;}obj=argv[++i];}
                else if(!a.empty()&&a[0]=='-'){std::cerr<<"aster deps: unknown option "<<a<<"\n";return 2;}
                else srcs.push_back(a);
            }
            // With no sources, `deps` reads aster.proj and names every object the
            // project build would produce — the make -include form.
            if(srcs.empty()&&fileExists("aster.proj")){
                const ProjectSpec spec=parseProjectFile("aster.proj");
                for(const auto& s:spec.sources)srcs.push_back(s);
                if(srcs.empty()){std::cerr<<"aster deps: aster.proj lists no sources\n";return 2;}
            }
            if(srcs.empty()){
                std::cerr<<"aster deps: usage: aster deps <source.ast> [...] [-o <object.o>]\n";
                return 2;
            }
            // Bilingual name -> file map for the dep scan: every project
            // source (when in a project) plus every requested source.
            aster_cn::ProjectLanguageConfig depsLanguage;
            if(fileExists("aster.proj"))depsLanguage=aster_cn::readProjectLanguage("aster.proj");
            std::map<std::string, std::string> depsNameToFile;
            {
                std::vector<std::string> depsAll=srcs;
                if(fileExists("aster.proj")){
                    const ProjectSpec depsSpec=parseProjectFile("aster.proj");
                    for(const auto& s:depsSpec.sources)depsAll.push_back(s);
                }
                std::sort(depsAll.begin(),depsAll.end());
                depsAll.erase(std::unique(depsAll.begin(),depsAll.end()),depsAll.end());
                std::vector<aster_cn::Program> depsPrograms;
                bool depsHasImports=false;
                for(const auto& path:depsAll){
                    if(!fileExists(path))continue;
                    try{
                        const std::string src=readFile(path);
                        const aster_cn::Language language=aster_cn::selectLanguage(
                            src,false,aster_cn::Language::Zh,depsLanguage,path);
                        aster_cn::Program parsed=aster_cn::parseProgram(src,language,path);
                        if(!parsed.imports.empty())depsHasImports=true;
                        depsPrograms.push_back(std::move(parsed));
                    }catch(const std::exception&){/* not a bilingual source; per-file mainline fallback below */}
                }
                for(const auto& parsed:depsPrograms){
                    for(const auto& m:parsed.methods)depsNameToFile.emplace(m.name,parsed.sourceFile);
                    for(const auto& g:parsed.globals)depsNameToFile.emplace(g.name,parsed.sourceFile);
                    for(const auto& s:parsed.structures)depsNameToFile.emplace(s.name,parsed.sourceFile);
                    for(const auto& e:parsed.enums){
                        depsNameToFile.emplace(e.name,parsed.sourceFile);
                        for(const auto& m:e.members)depsNameToFile.emplace(m.name,parsed.sourceFile);
                    }
                    for(const auto& c:parsed.classes){
                        depsNameToFile.emplace(c.name,parsed.sourceFile);
                        for(const auto& m:c.methods)depsNameToFile.emplace(m.name,parsed.sourceFile);
                    }
                    for(const auto& i:parsed.interfaceClasses)depsNameToFile.emplace(i.name,parsed.sourceFile);
                }
                if(depsHasImports){
                    try{
                        aster_cn::Program depsRoots;
                        if(!depsPrograms.empty()){
                            depsRoots.language=depsPrograms.front().language;
                            depsRoots.sourceFile=depsPrograms.front().sourceFile;
                        }
                        for(const auto& parsed:depsPrograms){
                            depsRoots.structures.insert(depsRoots.structures.end(),parsed.structures.begin(),parsed.structures.end());
                            depsRoots.enums.insert(depsRoots.enums.end(),parsed.enums.begin(),parsed.enums.end());
                            depsRoots.classes.insert(depsRoots.classes.end(),parsed.classes.begin(),parsed.classes.end());
                            depsRoots.interfaceClasses.insert(depsRoots.interfaceClasses.end(),parsed.interfaceClasses.begin(),parsed.interfaceClasses.end());
                            depsRoots.globals.insert(depsRoots.globals.end(),parsed.globals.begin(),parsed.globals.end());
                            depsRoots.methods.insert(depsRoots.methods.end(),parsed.methods.begin(),parsed.methods.end());
                            depsRoots.imports.insert(depsRoots.imports.end(),parsed.imports.begin(),parsed.imports.end());
                            depsRoots.aliases.insert(depsRoots.aliases.end(),parsed.aliases.begin(),parsed.aliases.end());
                            depsRoots.fileImports.insert(depsRoots.fileImports.end(),parsed.fileImports.begin(),parsed.fileImports.end());
                        }
                        char depsCwdBuffer[4096];
                        const std::string depsCwd=getcwd(depsCwdBuffer,sizeof depsCwdBuffer)?depsCwdBuffer:std::string(".");
                        std::set<std::string> depsKnownSources;
                        for(const auto& parsed:depsPrograms)
                            depsKnownSources.insert(cnCanonicalPath(parsed.sourceFile));
                        // B-P1: each scanned source's resolved language, so
                        // its file imports inherit it (not the merged root's).
                        std::map<std::string, aster_cn::Language> depsSourceLanguages;
                        for(const auto& parsed:depsPrograms)
                            depsSourceLanguages[cnCanonicalPath(parsed.sourceFile)] = parsed.language;
                        cnResolvePackageImports(depsRoots,depsLanguage,std::vector<std::string>{depsCwd},depsKnownSources,depsSourceLanguages);
                    }catch(const std::exception&){/* package resolution failed; deps lists project sources only */}
                }
            }
            for(const auto& sp:srcs){
                std::string target=obj;
                if(target.empty()){
                    target="build/"+baseNameOf(sp);
                    if(target.size()>4&&target.compare(target.size()-4,4,".ast")==0)target=target.substr(0,target.size()-4);
                    target+=".o";
                }
                // Bilingual first: the default frontend parses `:` sources
                // the mainline parser rejects. A file that is not bilingual
                // falls back to the mainline parser, so `->` sources keep
                // working exactly as before.
                bool bilingual=false;
                aster_cn::Program parsed;
                try{
                    const std::string src=readFile(sp);
                    setSourceCache(sp,src);
                    const aster_cn::Language language=aster_cn::selectLanguage(
                        src,false,aster_cn::Language::Zh,depsLanguage,sp);
                    parsed=aster_cn::parseProgram(src,language,sp);
                    bilingual=true;
                }catch(const std::exception&){bilingual=false;}
                if(bilingual){
                    std::set<std::string> deps;
                    std::set<std::string> mentioned;
                    cnCollectCnProgramNames(parsed,mentioned);
                    for(const auto& name:mentioned){
                        const auto found=depsNameToFile.find(name);
                        if(found!=depsNameToFile.end()&&found->second!=sp)deps.insert(found->second);
                    }
                    for(const auto& import:parsed.imports){
                        const auto files=g_cnPackageFilesByModule.find(import.moduleName);
                        if(files!=g_cnPackageFilesByModule.end())
                            for(const auto& file:files->second)deps.insert(file);
                    }
                    std::cout<<target<<": "<<sp;
                    for(const auto& dep:deps)std::cout<<" "<<dep;
                    std::cout<<"\n";
                    continue;
                }
                g_buildDeps.clear();
                const std::string src=readFile(sp);
                setSourceCache(sp,src);
                Parser p(src,false,dirNameOf(sp),nullptr,sp);p.parse();
                std::cout<<target<<": "<<sp;
                for(const auto& kv:g_buildDeps)std::cout<<" "<<kv.first;
                std::cout<<"\n";
            }
            return 0;
        }
        if(cmd=="test"){
            bool dbg=false,bc2=false,noCache=false; uint64_t ps=4096; bool cliPageSet=false; std::string filter;
            uint64_t timeoutVal=0; bool timeoutSet=false;
            std::vector<std::string> bilingualModuleDirs;
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                if(a=="-g"||a=="--debug-line")dbg=true;
                else if(a=="--bounds-check")bc2=true;
                else if(a=="--no-cache")noCache=true;
                else if(a=="--max-nesting-depth"){if(i+1>=argc||!parseDepthValue(argv[++i],16,2048,maxParseDepthOpt)){std::cerr<<"aster test: --max-nesting-depth must be a decimal integer between 16 and 2048\n";return 2;}}
                else if(a.rfind("--max-nesting-depth=",0)==0){if(!parseDepthValue(a.c_str()+20,16,2048,maxParseDepthOpt)){std::cerr<<"aster test: --max-nesting-depth must be a decimal integer between 16 and 2048\n";return 2;}}
                else if(a=="--max-lowering-depth"){if(i+1>=argc||!parseDepthValue(argv[++i],64,3072,maxLoweringDepthOpt)){std::cerr<<"aster test: --max-lowering-depth must be a decimal integer between 64 and 3072\n";return 2;}}
                else if(a.rfind("--max-lowering-depth=",0)==0){if(!parseDepthValue(a.c_str()+21,64,3072,maxLoweringDepthOpt)){std::cerr<<"aster test: --max-lowering-depth must be a decimal integer between 64 and 3072\n";return 2;}}
                else if(a=="--timeout"){
                    if(i+1>=argc||!parseCliUInt(argv[++i],86400,timeoutVal)){
                        std::cerr<<"aster test: --timeout must be a decimal integer between 0 and 86400\n";return 2;
                    }
                    timeoutSet=true;
                }
                else if(a.rfind("--timeout=",0)==0){
                    if(!parseCliUInt(a.c_str()+10,86400,timeoutVal)){
                        std::cerr<<"aster test: --timeout must be a decimal integer between 0 and 86400\n";return 2;
                    }
                    timeoutSet=true;
                }
                else if(a=="--module-dir"||a=="--模块目录"){
                    if(i+1>=argc){std::cerr<<"aster test: --module-dir needs a path\n";return 2;}
                    bilingualModuleDirs.push_back(argv[++i]);
                }
                else if(a.rfind("--module-dir=",0)==0)bilingualModuleDirs.push_back(a.substr(13));
                else if(a=="--page-size"){
                    if(i+1>=argc||!parseCliUInt(argv[++i],16384,ps)){
                        std::cerr<<"aster test: --page-size must be 4096 or 16384\n";return 2;
                    }
                    cliPageSet=true;
                }
                else if(!a.empty()&&a[0]=='-'){std::cerr<<"aster test: unknown option "<<a<<"\n";return 2;}
                else if(filter.empty())filter=a;
                else {std::cerr<<"aster test: usage: aster test [-g] [--bounds-check] [--module-dir DIR] [--page-size N] [--no-cache] [filter]\n";return 2;}
            }
            if(ps!=4096&&ps!=16384){std::cerr<<"aster test: --page-size must be 4096 or 16384\n";return 2;}
            applyDepthOpts();
            long timeoutSec=60;
            if(!resolveRunTimeout(timeoutSet?(long)timeoutVal:-1,timeoutSec,"aster test"))return 2;
            if(!fileExists("aster.proj")){
                std::cerr<<"aster test: no aster.proj in this directory (create one with `aster new NAME`)\n";
                return 2;
            }
            const ProjectSpec spec=parseProjectFile("aster.proj");
            // v0.23.79-dev (D-04): the same project default as build|run.
            const uint64_t filePage = cliPageSet ? ps : (spec.pageSize?spec.pageSize:ps);
            if(spec.kind=="apk"){
                std::cerr<<"aster test: an apk project is a shared object; list `test` sources in a program project instead\n";
                return 2;
            }
            if(spec.tests.empty()){
                std::cerr<<"aster test: aster.proj lists no `test` sources (a line `test tests/foo.ast`)\n";
                return 2;
            }
            // P0-10: same default as build|run — the bilingual frontend is
            // the default (design docs/ASTER-CN-DESIGN.md §0.1/§3.1: default
            // zh). A project with no [language] config and no per-file
            // directive is still a bilingual test project and its sources
            // are parsed as zh; explicit en keeps working via [language] or
            // a per-file directive. No aster.proj ancestor lookup is added
            // here. The original-parser test path below is now unreachable
            // and is left in place, unmodified, so this stays a minimal
            // routing-default flip.
            aster_cn::ProjectLanguageConfig testLanguage;
            if(fileExists("aster.proj")) testLanguage=aster_cn::readProjectLanguage("aster.proj");
            bool bilingualTestProject=true;
            if(bilingualTestProject) {
                // C-1: the bilingual-APK rejection that used to sit here
                // is gone — it was unreachable anyway (an apk project is
                // refused above, like the mainline test path: an apk
                // project is a shared object and cannot run `aster test`).
                const uint64_t testPage=cliPageSet?ps:(spec.pageSize?spec.pageSize:ps);
                if(!makeDirs("build/.cache")){std::cerr<<"aster test: cannot create build/.cache\n";return 1;}
                char testCwdBuffer[4096];
                const std::string testCwd=getcwd(testCwdBuffer,sizeof testCwdBuffer)
                    ? testCwdBuffer : std::string(".");
                std::vector<std::string> packageRoots{testCwd};
                packageRoots.insert(packageRoots.end(),bilingualModuleDirs.begin(),bilingualModuleDirs.end());
                // Package format (§11.3): a project that declares a package
                // version must find that exact version before any test runs.
                if(const std::string pkgErr=pkgValidateProjectPackages(spec,packageRoots);!pkgErr.empty()){
                    std::cerr<<"aster test: "<<pkgErr<<"\n";return 1;
                }
                std::map<std::string,std::string> testExecutables;
                int ran=0,failed=0,compiled=0,reused=0;
                for(const auto& testPath:spec.tests) {
                    if(!filter.empty()&&testPath.find(filter)==std::string::npos)continue;
                    if(!fileExists(testPath)){std::cerr<<"aster test: missing test source "<<testPath<<"\n";return 1;}
                    std::string exe="build/tests/"+baseNameOf(testPath).substr(
                        0,baseNameOf(testPath).size()>4&&baseNameOf(testPath).compare(baseNameOf(testPath).size()-4,4,".ast")==0
                            ? baseNameOf(testPath).size()-4 : baseNameOf(testPath).size());
                    const auto existingExecutable=testExecutables.find(exe);
                    if(existingExecutable!=testExecutables.end()&&existingExecutable->second!=testPath)
                        exe+="-"+sha256Hex(testPath).substr(0,12);
                    testExecutables[exe]=testPath;
                    if(!makeDirs(dirNameOf(exe))){std::cerr<<"aster test: cannot create "<<dirNameOf(exe)<<"\n";return 1;}
                    // Per-source test link: library sources (entry source
                    // excluded, as before) plus this test file, each through
                    // the per-source cache. The key is salted with the test
                    // file path: a library object is only ever linked with
                    // the test it was lowered against, so a library that
                    // references a test-file symbol can never be reused
                    // under a different test.
                    std::vector<std::pair<std::string, aster_cn::Program>> testLibraries;
                    for(const auto& path:spec.sources) {
                        if(!fileExists(path)){std::cerr<<"aster test: missing source "<<path<<"\n";return 1;}
                        const std::string source=readFile(path);
                        const aster_cn::Language language=aster_cn::selectLanguage(
                            source,false,aster_cn::Language::Zh,testLanguage,path);
                        aster_cn::Program program=aster_cn::parseProgram(source,language,path);
                        // The program's own entry source is not a library: a test defines
                        // its own main, so the file that supplies the app's is left out.
                        // Detected by parsing, not guessed from a file name (mirrors the
                        // original-parser test path below).
                        bool hasEntry=false;
                        for(const auto& m:program.methods)
                            if(m.name=="main"||m.name=="启动方法")hasEntry=true;
                        if(hasEntry)continue;
                        testLibraries.emplace_back(path,std::move(program));
                    }
                    const std::string testSource=readFile(testPath);
                    const aster_cn::Language testSourceLanguage=aster_cn::selectLanguage(
                        testSource,false,aster_cn::Language::Zh,testLanguage,testPath);
                    const aster_cn::Program testProgram=aster_cn::parseProgram(
                        testSource,testSourceLanguage,testPath);
                    aster_cn::Program roots;
                    roots.language=testProgram.language;
                    roots.sourceFile=testProgram.sourceFile;
                    for(const auto& library:testLibraries) {
                        roots.structures.insert(roots.structures.end(),library.second.structures.begin(),library.second.structures.end());
                        roots.enums.insert(roots.enums.end(),library.second.enums.begin(),library.second.enums.end());
                        roots.classes.insert(roots.classes.end(),library.second.classes.begin(),library.second.classes.end());
                        roots.interfaceClasses.insert(roots.interfaceClasses.end(),library.second.interfaceClasses.begin(),library.second.interfaceClasses.end());
                        roots.globals.insert(roots.globals.end(),library.second.globals.begin(),library.second.globals.end());
                        roots.methods.insert(roots.methods.end(),library.second.methods.begin(),library.second.methods.end());
                        roots.imports.insert(roots.imports.end(),library.second.imports.begin(),library.second.imports.end());
                        roots.aliases.insert(roots.aliases.end(),library.second.aliases.begin(),library.second.aliases.end());
                        roots.fileImports.insert(roots.fileImports.end(),library.second.fileImports.begin(),library.second.fileImports.end());
                    }
                    roots.structures.insert(roots.structures.end(),testProgram.structures.begin(),testProgram.structures.end());
                    roots.enums.insert(roots.enums.end(),testProgram.enums.begin(),testProgram.enums.end());
                    roots.classes.insert(roots.classes.end(),testProgram.classes.begin(),testProgram.classes.end());
                    roots.interfaceClasses.insert(roots.interfaceClasses.end(),testProgram.interfaceClasses.begin(),testProgram.interfaceClasses.end());
                    roots.globals.insert(roots.globals.end(),testProgram.globals.begin(),testProgram.globals.end());
                    roots.methods.insert(roots.methods.end(),testProgram.methods.begin(),testProgram.methods.end());
                    roots.imports.insert(roots.imports.end(),testProgram.imports.begin(),testProgram.imports.end());
                    roots.aliases.insert(roots.aliases.end(),testProgram.aliases.begin(),testProgram.aliases.end());
                    roots.fileImports.insert(roots.fileImports.end(),testProgram.fileImports.begin(),testProgram.fileImports.end());
                    // P1-3: listed library/test sources are known sources
                    // for file imports (see the build driver).
                    std::set<std::string> testKnownSources;
                    for(const auto& library:testLibraries)
                        testKnownSources.insert(cnCanonicalPath(library.first));
                    testKnownSources.insert(cnCanonicalPath(testPath));
                    // B-P1: each library/test source's resolved language, so
                    // its file imports inherit it (not the merged root's).
                    std::map<std::string, aster_cn::Language> testSourceLanguages;
                    for(const auto& library:testLibraries)
                        testSourceLanguages[cnCanonicalPath(library.first)] = library.second.language;
                    testSourceLanguages[cnCanonicalPath(testPath)] = testProgram.language;
                    aster_cn::Program resolved=cnResolvePackageImports(roots,testLanguage,packageRoots,testKnownSources,testSourceLanguages,&testSourceLanguages);
                    // The exactly-one-main check, at merged level: the test
                    // file supplies main; the libraries must not.
                    bool testHasMain=false;
                    for(const auto& method:resolved.methods) if(method.name=="main") testHasMain=true;
                    if(!testHasMain)
                        throw Error(resolved.language==aster_cn::Language::Zh
                            ? "程序必须定义 启动方法" : "program must define main");
                    std::map<std::string, std::string> testTypeToSource;
                    auto testAddTypes=[&](const aster_cn::Program& parsed) {
                        for(const auto& s:parsed.structures) testTypeToSource[s.name]=parsed.sourceFile;
                        for(const auto& e:parsed.enums) {
                            testTypeToSource[e.name]=parsed.sourceFile;
                            for(const auto& m:e.members) testTypeToSource[m.name]=parsed.sourceFile;
                        }
                        for(const auto& c:parsed.classes) testTypeToSource[c.name]=parsed.sourceFile;
                        for(const auto& i:parsed.interfaceClasses) testTypeToSource[i.name]=parsed.sourceFile;
                        // P1-3: aliases are type names too: a TU using an
                        // alias must recompile when the defining TU changes it.
                        for(const auto& a:parsed.aliases) testTypeToSource[a.name]=parsed.sourceFile;
                    };
                    for(const auto& library:testLibraries) testAddTypes(library.second);
                    testAddTypes(testProgram);
                    std::string testLangText=std::string("default=")+
                        (testLanguage.hasDefault
                            ? (testLanguage.defaultLanguage==aster_cn::Language::Zh?"zh":"en") : "-")+
                        ";zhAllowed="+(testLanguage.zhAllowed?"1":"0")+
                        ";enAllowed="+(testLanguage.enAllowed?"1":"0");
                    // B-P1: per-file entries change how sources parse, so
                    // they are part of the cache key.
                    testLangText+=aster_cn::projectLanguageFileEntries(testLanguage);
                    for(const auto& moduleDir:bilingualModuleDirs)
                        testLangText+=";module-dir="+moduleDir;
                    const std::set<std::string> testPackageFiles=g_cnPackageFilesLoaded;
                    CnPerSourceContext testCtx;
                    testCtx.program=&resolved;
                    testCtx.sourceLanguages=&testSourceLanguages;
                    {
                        // Package declarations are emitted by the first
                        // linked TU importing each file's module (the
                        // test file here when no library imports it), so
                        // a library that neither imports nor references a
                        // package records no package dep.
                        std::vector<std::pair<std::string, const aster_cn::Program*>> testLinkSet;
                        for (const auto& library : testLibraries)
                            testLinkSet.emplace_back(library.first, &library.second);
                        testLinkSet.emplace_back(testPath, &testProgram);
                        testCtx.packageFileOwners = cnPackageFileOwners(testLinkSet);
                        testCtx.fileImportOwners = cnFileImportOwners(testLinkSet);
                        testCtx.ownersHash = cnCombinedOwnersHash(testCtx.packageFileOwners,
                                                                  testCtx.fileImportOwners);
                    }
                    testCtx.packageFiles=&testPackageFiles;
                    testCtx.forceConstructedClasses=cnFindConstructedClasses(resolved);
                    {
                        std::string constructedText;
                        for(const auto& name:testCtx.forceConstructedClasses){constructedText+=name;constructedText+='\n';}
                        testCtx.constructedHash=sha256Hex(constructedText);
                    }
                    testCtx.typeNameToSource=testTypeToSource;
                    testCtx.langHash=sha256Hex(testLangText);
                    testCtx.keySalt=testPath;
                    testCtx.cacheDir="build/.cache";
                    testCtx.dbg=dbg;
                    testCtx.bc=bc2;
                    testCtx.page=testPage;
                    testCtx.maxParseDepth=(unsigned)maxParseDepthOpt;
                    testCtx.maxLoweringDepth=effectiveLoweringDepth();
                    // Step 1: D2a + string-literal validation once for the
                    // merged program (after cnFindConstructedClasses above).
                    cnPreprocessMergedProgram(resolved);
                    testCtx.programPreprocessed=true;
                    std::vector<std::string> testObjs;
                    for(size_t i=0;i<testLibraries.size();++i) {
                        const std::string obj=cachedCnProjectObject(
                            testCtx,testLibraries[i].second,testLibraries[i].first,
                            (i+1)*1000000,compiled,reused,noCache);
                        if(!obj.empty()) testObjs.push_back(obj);
                    }
                    {
                        const std::string obj=cachedCnProjectObject(
                            testCtx,testProgram,testPath,
                            (testLibraries.size()+1)*1000000,compiled,reused,noCache);
                        if(!obj.empty()) testObjs.push_back(obj);
                    }
                    if(testObjs.empty()){std::cerr<<"aster test: no objects to link\n";return 1;}
                    // No GC here, like the mainline project build: GC prunes
                    // from _start, and a foreign TU's __aster_init is
                    // unreachable from main (only the entry TU's own init is
                    // called from its prologue), so GC drops it before the
                    // linker can synthesize the entry stub that walks the
                    // chain — every foreign runtime-initialized global would
                    // silently stay zero. Without GC the chain survives and
                    // the A-21 order check still runs.
                    linkObjects(testObjs,exe,0x400000,2,testPage,false);
                    pid_t pid=::fork();
                    if(pid<0){std::cerr<<"aster test: cannot fork\n";return 1;}
                    if(pid==0){execAarch64Image(exe,{});std::perror("aster test");::_exit(127);}
                    int st=0;
                    // v0.23.82-dev (bilingual): the same bounded wait as the
                    // original-parser test path below; a hanging test is killed
                    // and reported instead of hanging aster.
                    const int wr=waitChildWithTimeout(pid,st,timeoutSec,"aster test");
                    if(wr<0)return 1;
                    if(wr==1){++ran;++failed;std::cout<<"FAIL "<<testPath<<" (timed out after "<<timeoutSec<<"s)\n";continue;}
                    const int rc=WIFEXITED(st)?WEXITSTATUS(st):(WIFSIGNALED(st)?128+WTERMSIG(st):1);
                    ++ran;
                    if(rc==0)std::cout<<"PASS "<<testPath<<"\n";
                    else {std::cout<<"FAIL "<<testPath<<" (exit "<<rc<<")\n";++failed;}
                }
                if(ran==0&&!filter.empty()){
                    std::cerr<<"aster test: no test matched \""<<filter<<"\"\n";return 1;
                }
                std::cout<<"Aster v"<<kVersion<<": "<<ran<<" test"<<(ran==1?"":"s")<<", "<<failed
                         <<" failed ("<<compiled<<" compiled, "<<reused<<" reused)\n";
                return failed==0?0:1;
            }
            const std::string cacheDir="build/.cache";
            if(!makeDirs(cacheDir)){std::cerr<<"aster test: cannot create "<<cacheDir<<"\n";return 1;}
            int compiled=0,reused=0;
            std::vector<std::string> libs;
            for(const auto& sp:spec.sources){
                if(!fileExists(sp)){std::cerr<<"aster test: missing source "<<sp<<"\n";return 1;}
                // The program's own entry source is not a library: a test defines
                // its own main, so the file that supplies the app's is left out.
                // Detected by parsing, not guessed from a file name.
                bool hasMain=false;
                {
                    g_buildDeps.clear();
                    const std::string src=readFile(sp);
                    setSourceCache(sp,src);
                    Parser p(src,false,dirNameOf(sp),nullptr,sp);p.parse();
                    for(const auto& f:p.functions)if(f.name=="main")hasMain=true;
                }
                g_buildDeps.clear();
                if(hasMain)continue;
                libs.push_back(cachedProjectObject(sp,false,dbg,bc2,filePage,cacheDir,compiled,reused,noCache));
            }
            int ran=0,failed=0;
            for(const auto& tp:spec.tests){
                if(!filter.empty()&&tp.find(filter)==std::string::npos)continue;
                if(!fileExists(tp)){std::cerr<<"aster test: missing test source "<<tp<<"\n";return 1;}
                std::vector<std::string> objs=libs;
                objs.push_back(cachedProjectObject(tp,false,dbg,bc2,filePage,cacheDir,compiled,reused,noCache));
                std::string exe="build/tests/"+baseNameOf(tp);
                if(exe.size()>4&&exe.compare(exe.size()-4,4,".ast")==0)exe=exe.substr(0,exe.size()-4);
                if(!makeDirs(dirNameOf(exe))){std::cerr<<"aster test: cannot create "<<dirNameOf(exe)<<"\n";return 1;}
                linkObjects(objs,exe,0x400000,2,filePage);
                pid_t pid=::fork();
                if(pid<0){std::cerr<<"aster test: cannot fork\n";return 1;}
                if(pid==0){execAarch64Image(exe,{});std::perror("aster test");::_exit(127);}
                int st=0;
                // v0.23.81-dev (CLI-P2-12): bounded wait with EINTR retry; a
                // hanging test is killed and reported instead of hanging aster.
                const int wr=waitChildWithTimeout(pid,st,timeoutSec,"aster test");
                if(wr<0)return 1;
                if(wr==1){++ran;++failed;std::cout<<"FAIL "<<tp<<" (timed out after "<<timeoutSec<<"s)\n";continue;}
                const int rc=WIFEXITED(st)?WEXITSTATUS(st):(WIFSIGNALED(st)?128+WTERMSIG(st):1);
                ++ran;
                if(rc==0)std::cout<<"PASS "<<tp<<"\n";
                else {std::cout<<"FAIL "<<tp<<" (exit "<<rc<<")\n";++failed;}
            }
            if(ran==0&&!filter.empty()){
                std::cerr<<"aster test: no test matched \""<<filter<<"\"\n";
                return 1;
            }
            std::cout<<"Aster v"<<kVersion<<": "<<ran<<" test"<<(ran==1?"":"s")<<", "<<failed
                     <<" failed ("<<compiled<<" compiled, "<<reused<<" reused)\n";
            return failed==0?0:1;
        }
        if(cmd=="doctor"){
            bool strict=false;
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                if(a=="--strict"){strict=true;continue;}
                std::cerr<<"aster doctor: unknown option "<<a<<"\n";return 2;
            }
            int okCount=0,warnCount=0,failCount=0;
            auto say=[&](const char* raw,const std::string& msg){
                const std::string level=trimWs(raw);
                std::cout<<"["<<(level=="ok"?"ok  ":level)<<"] "<<msg<<"\n";
                if(level=="ok")++okCount;
                else if(level=="warn")++warnCount;
                else ++failCount;
            };
            std::cout<<"Aster doctor v"<<kVersion<<"\n";
            // --- the compiler itself
            {
                uint16_t probe=1;
                const bool little=*(const uint8_t*)&probe==1;
                say(" ok ",std::string("compiler: ")+kVersion+", "+
                    (sizeof(void*)==8?"64-bit":"32-bit")+", "+(little?"little-endian":"big-endian"));
            }
            // --- the host
            std::string machine;
            {
                struct utsname u{};
                if(::uname(&u)==0){
                    machine=u.machine;
                    say(" ok ",std::string("host: ")+u.sysname+" "+u.release+" "+u.machine);
                } else say("warn","host: uname failed");
            }
            // --- page size, and the Android story it implies
            {
                const long ps=::sysconf(_SC_PAGESIZE);
                if(ps==16384)say(" ok ",std::string("page size 16384 — pass --page-size 16384 for Android 15+ devices"));
                else if(ps==4096)say(" ok ",std::string("page size 4096 — the default --page-size matches this host"));
                else say("warn","page size "+std::to_string(ps)+" — neither 4096 nor 16384; --page-size accepts only those two");
            }
            const bool android=fileExists("/system/build.prop")||std::getenv("ANDROID_ROOT")!=nullptr;
            if(android){
                say("ok  ","android runtime detected");
                if(haveProgram("pm"))say("ok  ","pm found — `pm install` can install a built APK");
                else say("warn","pm not on PATH — an APK must be installed another way");
            }
            // --- can this host run an AArch64 output?
            {
                const bool native=(machine=="aarch64"||machine=="arm64");
                if(native)say("ok  ","outputs are AArch64 and this host is "+machine+" — run them directly");
                else if(haveProgram("qemu-aarch64"))say("ok  ","outputs are AArch64; qemu-aarch64 will run them");
                else say("warn","outputs are AArch64 but this host is "+machine+" and qemu-aarch64 is missing");
            }
            // --- scratch space
            {
                std::string tmp=std::getenv("TMPDIR")?std::getenv("TMPDIR"):"/tmp";
                // v0.23.80-dev (P1-11): the old probe opened the fixed name
                // `.aster-doctor-probe` through ofstream, which truncates
                // whatever a pre-planted symlink points at. mkstemp creates
                // a unique file with O_EXCL and never follows a link.
                std::string tmpl=tmp+"/.aster-doctor-probe-XXXXXX";
                std::vector<char> pname(tmpl.begin(),tmpl.end());pname.push_back('\0');
                const int pfd=::mkstemp(pname.data());
                if(pfd>=0){
                    const std::string probe(pname.data());
                    const bool okw=::write(pfd,"x",1)==1;
                    ::close(pfd);std::remove(probe.c_str());
                    if(okw)say("ok  ","writable scratch: "+tmp);
                    else say("fail","scratch directory is not writable: "+tmp+" (set TMPDIR)");
                } else {
                    say("fail","scratch directory is not writable: "+tmp+" (set TMPDIR)");
                }
            }
            // --- the optional tools the suites and C interop use
            struct Tool{const char* name;const char* why;bool must;};
            const Tool tools[]={
                {"cc","the host C compiler — C interop and the differential suites",false},
                {"python3","validate_apk.py and the tooling suites",false},
                {"openssl","keygen's independent oracle",false},
                {"readelf","ELF inspection",false},
                {"objdump","disassembly checks",false},
                {"llvm-dwarfdump","-g output verification",false},
            };
            for(const auto& t:tools){
                if(haveProgram(t.name))say("ok  ",std::string(t.name)+" found — "+t.why);
                else if(t.must)say("fail",std::string(t.name)+" missing — "+t.why);
                else say("warn",std::string(t.name)+" missing — optional: "+t.why);
            }
            // --- the project, when there is one
            if(fileExists("aster.proj")){
                ProjectSpec spec;
                bool parsed=true;
                try{ spec=parseProjectFile("aster.proj"); }
                catch(const Error& e){ parsed=false; say("fail",std::string("aster.proj does not parse: ")+e.what()); }
                if(parsed){
                    say(" ok ",std::string("project: kind ")+spec.kind+
                        (spec.name.empty()?"":" name "+spec.name)+
                        (spec.package.empty()?"":" package "+spec.package));
                    // v0.23.82-dev: the version an apk build stamps into the
                    // manifest, so a project that forgot it shows up here
                    // before the installer refuses the "downgrade".
                    if(spec.kind=="apk")
                        say("ok  ",std::string("version ")+std::to_string(spec.versionCode)+
                            " ("+spec.versionName+")");
                    int missing=0;
                    for(const auto& sp:spec.sources)if(!fileExists(sp)){++missing;say("fail","missing source: "+sp);}
                    if(missing==0)say("ok  ",std::to_string(spec.sources.size())+" source"+((spec.sources.size()==1)?"":"s")+" present");
                    // exactly one entry expected for a program; an APK has none
                    int mains=0;
                    if(spec.kind=="exe"){
                        for(const auto& sp:spec.sources){
                            if(!fileExists(sp))continue;
                            try{
                                const std::string src=readFile(sp);
                                g_buildDeps.clear();
                                Parser p(src,false,dirNameOf(sp),nullptr,sp);p.parse();
                                for(const auto& f:p.functions)if(f.name=="main")++mains;
                            }catch(...){
                                // Bilingual sources use `:` return types, which
                                // the mainline parser rejects; count a bilingual
                                // entry instead, so doctor works on bilingual
                                // projects too.
                                try{
                                    const std::string src=readFile(sp);
                                    aster_cn::ProjectLanguageConfig lang;
                                    if(fileExists("aster.proj"))lang=aster_cn::readProjectLanguage("aster.proj");
                                    const aster_cn::Language language=aster_cn::selectLanguage(src,false,aster_cn::Language::Zh,lang,sp);
                                    aster_cn::Program prog=aster_cn::parseProgram(src,language,sp);
                                    for(const auto& m:prog.methods)if(m.name=="main"||m.name=="\u542f\u52a8\u65b9\u6cd5")++mains;
                                }catch(...){}
                            }
                        }
                        g_buildDeps.clear();
                        if(mains==0)say("fail","no source defines `main` — an exe project needs one");
                        else if(mains>1)say("warn",std::to_string(mains)+" sources define `main` — the link will refuse them");
                        else say("ok  ","exactly one source defines `main`");
                    }
                    if(!spec.tests.empty()){
                        int tmissing=0;
                        for(const auto& tp:spec.tests)if(!fileExists(tp)){++tmissing;say("fail","missing test source: "+tp);}
                        if(tmissing==0){
                            if(spec.kind=="apk")say("warn",std::to_string(spec.tests.size())+" test line(s) but an apk project cannot run `aster test`");
                            else say("ok  ",std::to_string(spec.tests.size())+" test"+((spec.tests.size()==1)?"":"s")+" present");
                        }
                    }
                    // --- signing
                    if(spec.kind=="apk"){
                        if(spec.signMode=="release"){
                            if(spec.keystore.empty()||spec.cert.empty())
                                say("fail","sign-mode release needs keystore and cert in aster.proj");
                            else if(!fileExists(spec.keystore))say("fail","release keystore missing: "+spec.keystore);
                            else if(!fileExists(spec.cert))say("fail","release certificate missing: "+spec.cert);
                            else {
                                try{
                                    SigningKey k=releaseKey(spec.keystore,spec.cert);
                                    say("ok  ",std::string("release signing: key and certificate load (")+
                                        std::to_string(k.n.size()*8)+"-bit RSA)");
                                }catch(const std::exception& e){
                                    say("fail",std::string("release signing does not load: ")+e.what());
                                }
                            }
                        } else {
                            if(!spec.keystore.empty()||!spec.cert.empty())
                                say("fail","keystore/cert are release settings — add `sign-mode release` or remove them");
                            else {
                                const std::string kd=projectKeyDir("");
                                if(fileExists(debugKeyPath(kd))&&fileExists(debugCertPath(kd)))
                                    say("ok  ","debug signing key present: "+debugKeyPath(kd));
                                else say("warn","no project debug key yet — the first APK build creates one in "+kd);
                            }
                        }
                    } else if(spec.signMode=="release") {
                        say("warn","sign-mode release has no effect on an exe project");
                    }
                }
            } else {
                say("ok  ","no aster.proj here — nothing to check; `aster new <dir>` starts a project");
            }
            // --- room to build
            {
                struct statvfs vf{};
                if(::statvfs(".",&vf)==0){
                    const double free=(double)vf.f_bavail*(double)vf.f_frsize;
                    char buf[64];
                    std::snprintf(buf,sizeof buf,"%.1f MiB",free/(1024.0*1024.0));
                    if(free<50.0*1024.0*1024.0)say("warn",std::string("low disk space in this directory: ")+buf);
                    else say("ok  ",std::string("free space here: ")+buf);
                } else say("warn","cannot read free space for this directory");
            }
            if(fileExists("build/.cache")&&dirExists("build/.cache")){
                int entries=0;
                DIR* d=::opendir("build/.cache");
                if(d){while(struct dirent* e=::readdir(d))if(e->d_name[0]!='.')++entries;::closedir(d);}
                say("ok  ",std::to_string(entries)+" files in build/.cache (safe to delete)");
            }
            std::cout<<"Aster doctor: "<<okCount<<" ok, "<<warnCount<<" warning"<<(warnCount==1?"":"s")
                     <<", "<<failCount<<" failure"<<(failCount==1?"":"s")<<"\n";
            if(failCount>0)return 1;
            if(strict&&warnCount>0)return 1;
            return 0;
        }
        if(cmd=="build"||cmd=="run"){
            const bool isRun=cmd=="run";
            std::string out; bool dbg=false,bc2=false,noCache=false,afterDash=false,verbose=false,noGcSections=false,noStrip=false;
            // Phase 1: --daemon / ASTER_DAEMON=1 routes `build` through the
            // daemon; --no-daemon always wins (the escape hatch).
            bool daemonOpt=false, noDaemon=false;
            // Phase 2: --decl-invalidation is on by default (user decision
            // 2026-11-27); --no-decl-invalidation opts out.
            bool declInvalidation=true;
            // Registry-sharing step 2: on by default (Q6, 2026-11-29);
            // --no-registry-sharing always wins and is the permanent
            // escape hatch (Q7). Forwarded to the daemon per build
            // request (Q5 step 1), so daemon builds share the
            // registry inside the worker exactly like cold builds.
            bool registrySharing=true, noRegistrySharing=false;
            std::string socketDirOpt;
            unsigned jobs=0; // 0 = default (online CPUs); --jobs 1 restores the serial build
            std::vector<std::string> bilingualModuleDirs;
            uint64_t ps=4096; bool cliPageSet=false; std::vector<std::string> runArgs;
            uint64_t timeoutVal=0; bool timeoutSet=false;
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(isRun&&afterDash){runArgs.push_back(a);continue;}
                if(a=="--"){afterDash=true;continue;}
                if(a=="-h"||a=="--help"){std::cout<<kUsage;return 0;}
                if(a=="-o"){if(i+1>=argc){std::cerr<<"aster "<<cmd<<": -o needs a path\n";return 2;}out=argv[++i];}
                else if(a=="-g"||a=="--debug-line")dbg=true;
                else if(a=="--bounds-check")bc2=true;
                else if(a=="--max-nesting-depth"){if(i+1>=argc||!parseDepthValue(argv[++i],16,2048,maxParseDepthOpt)){std::cerr<<"aster "<<cmd<<": --max-nesting-depth must be a decimal integer between 16 and 2048\n";return 2;}}
                else if(a.rfind("--max-nesting-depth=",0)==0){if(!parseDepthValue(a.c_str()+20,16,2048,maxParseDepthOpt)){std::cerr<<"aster "<<cmd<<": --max-nesting-depth must be a decimal integer between 16 and 2048\n";return 2;}}
                else if(a=="--max-lowering-depth"){if(i+1>=argc||!parseDepthValue(argv[++i],64,3072,maxLoweringDepthOpt)){std::cerr<<"aster "<<cmd<<": --max-lowering-depth must be a decimal integer between 64 and 3072\n";return 2;}}
                else if(a.rfind("--max-lowering-depth=",0)==0){if(!parseDepthValue(a.c_str()+21,64,3072,maxLoweringDepthOpt)){std::cerr<<"aster "<<cmd<<": --max-lowering-depth must be a decimal integer between 64 and 3072\n";return 2;}}
                else if(a=="--no-cache")noCache=true;
                else if(a=="--verbose")verbose=true;
                else if(a=="--jobs"||a=="-j"){
                    if(i+1>=argc){std::cerr<<"aster "<<cmd<<": --jobs needs a number\n";return 2;}
                    if(!parseJobsValue(argv[++i],jobs)){std::cerr<<"aster "<<cmd<<": --jobs must be a decimal integer between 1 and 64\n";return 2;}
                }
                else if(a.rfind("--jobs=",0)==0){if(!parseJobsValue(a.c_str()+7,jobs)){std::cerr<<"aster "<<cmd<<": --jobs must be a decimal integer between 1 and 64\n";return 2;}}
                else if(a.rfind("-j",0)==0&&a.size()>2){if(!parseJobsValue(a.c_str()+2,jobs)){std::cerr<<"aster "<<cmd<<": --jobs must be a decimal integer between 1 and 64\n";return 2;}}
                else if(a=="--no-gc-sections")noGcSections=true;
                else if(a=="--no-strip")noStrip=true;
                else if(a=="--gc-keep"){
                    if(i+1>=argc){std::cerr<<"aster "<<cmd<<": --gc-keep needs a symbol name\n";return 2;}
                    addGcKeep(argv[++i]);
                }
                else if(a.rfind("--gc-keep=",0)==0)addGcKeep(a.substr(10));
                else if(a=="--timeout"){
                    if(i+1>=argc||!parseCliUInt(argv[++i],86400,timeoutVal)){
                        std::cerr<<"aster "<<cmd<<": --timeout must be a decimal integer between 0 and 86400\n";return 2;
                    }
                    timeoutSet=true;
                }
                else if(a.rfind("--timeout=",0)==0){
                    if(!parseCliUInt(a.c_str()+10,86400,timeoutVal)){
                        std::cerr<<"aster "<<cmd<<": --timeout must be a decimal integer between 0 and 86400\n";return 2;
                    }
                    timeoutSet=true;
                }
                else if(a=="--module-dir"||a=="--模块目录"){
                    if(i+1>=argc){std::cerr<<"aster "<<cmd<<": --module-dir needs a path\n";return 2;}
                    bilingualModuleDirs.push_back(argv[++i]);
                }
                else if(a.rfind("--module-dir=",0)==0)bilingualModuleDirs.push_back(a.substr(13));
                else if(a=="--daemon")daemonOpt=true;
                else if(a=="--no-daemon")noDaemon=true;
                else if(a=="--decl-invalidation")declInvalidation=true;
                else if(a=="--no-decl-invalidation")declInvalidation=false;
                else if(a=="--registry-sharing")registrySharing=true;
                else if(a=="--no-registry-sharing")noRegistrySharing=true;
                else if(a=="--socket-dir"){
                    if(i+1>=argc){std::cerr<<"aster "<<cmd<<": --socket-dir needs a path\n";return 2;}
                    socketDirOpt=argv[++i];
                }
                else if(a.rfind("--socket-dir=",0)==0)socketDirOpt=a.substr(13);
                else if(a=="--page-size"){
                    if(i+1>=argc||!parseCliUInt(argv[++i],16384,ps)){
                        std::cerr<<"aster "<<cmd<<": --page-size must be 4096 or 16384\n";return 2;
                    }
                    cliPageSet=true;
                }
                else {std::cerr<<"aster "<<cmd<<": unknown option "<<a<<"\n";return 2;}
            }
            if(!isRun&&timeoutSet){std::cerr<<"aster build: --timeout only applies to `aster run` (and `aster test`)\n";return 2;}
            if(ps!=4096&&ps!=16384){std::cerr<<"aster "<<cmd<<": --page-size must be 4096 or 16384\n";return 2;}
            applyDepthOpts();
            // v0.23.85-dev: parallel per-TU builds (fork workers); the
            // default is the online CPU count (clamped to 32), --jobs 1
            // is the serial build.
            const unsigned jobsCount=jobs==0?defaultJobsCount():jobs;
            long timeoutSec=60;
            if(isRun&&!resolveRunTimeout(timeoutSet?(long)timeoutVal:-1,timeoutSec,"aster run"))return 2;
            if(!fileExists("aster.proj")){
                std::cerr<<"aster "<<cmd<<": no aster.proj in this directory (create one with `aster new NAME`)\n";
                return 2;
            }
            // Phase 1: opt-in daemon builds (ASTER_DAEMON=1 or --daemon;
            // --no-daemon always wins). `run` never routes through the
            // daemon: it executes the built program locally. Any daemon
            // failure fails closed to the cold build below.
            if(cmd=="build"){
                const char* envDaemon=std::getenv("ASTER_DAEMON");
                const bool daemonEnabled=!noDaemon&&(daemonOpt||(envDaemon&&(std::string(envDaemon)=="1"||std::string(envDaemon)=="true")));
                if(daemonEnabled){
                    BilingualBuildOpts daemonBuildOpts;
                    daemonBuildOpts.cmd=cmd;
                    daemonBuildOpts.out=out;
                    daemonBuildOpts.dbg=dbg;
                    daemonBuildOpts.bc2=bc2;
                    daemonBuildOpts.noCache=noCache;
                    daemonBuildOpts.verbose=verbose;
                    daemonBuildOpts.noGcSections=noGcSections;
                    daemonBuildOpts.noStrip=noStrip;
                    daemonBuildOpts.jobsCount=jobsCount;
                    daemonBuildOpts.moduleDirs=bilingualModuleDirs;
                    daemonBuildOpts.pageSize=ps;
                    daemonBuildOpts.cliPageSet=cliPageSet;
                    daemonBuildOpts.isRun=false;
                    daemonBuildOpts.runArgs=runArgs;
                    daemonBuildOpts.timeoutSec=timeoutSec;
                    daemonBuildOpts.gcKeep=gcKeep;
                    daemonBuildOpts.maxParseDepth=maxParseDepthOpt;
                    daemonBuildOpts.maxLoweringDepth=maxLoweringDepthOpt;
                    daemonBuildOpts.declInvalidation=declInvalidation;
                    daemonBuildOpts.registrySharing=registrySharing&&!noRegistrySharing;
                    char daemonCwdBuf[4096];
                    const std::string daemonProjectDir=daemonCanonicalDir(
                        getcwd(daemonCwdBuf,sizeof daemonCwdBuf)?daemonCwdBuf:".");
                    const char* keyDirEnv=std::getenv("ASTER_KEY_DIR");
                    const std::string keyDir=keyDirEnv?keyDirEnv:std::string();
                    std::string daemonWarn;
                    const int daemonRc=daemonTryBuild(daemonBuildOpts,daemonProjectDir,socketDirOpt,keyDir,daemonWarn);
                    if(daemonRc>=0) return daemonRc;
                    if(verbose)
                        std::cerr<<"aster: warning: daemon unavailable ("<<daemonWarn<<"), falling back to a cold build\n";
                }
            }
            ProjectSpec spec=parseProjectFile("aster.proj");
            if(spec.sources.empty()){std::cerr<<"aster "<<cmd<<": aster.proj lists no sources\n";return 2;}
            // P0-10: the bilingual frontend is the default (design
            // docs/ASTER-CN-DESIGN.md §0.1/§3.1: compiler default zh). A
            // project with no [language] config and no per-file directive is
            // still a bilingual project and its sources are parsed as zh;
            // explicit en keeps working through [language] default/allowed
            // or a per-file `aster:language=en` directive (selectLanguage
            // below). No aster.proj ancestor lookup is added here. The
            // original-parser path below is now unreachable for build/run;
            // it is left in place, unmodified, so this stays a minimal
            // routing-default flip.
            bool bilingualProject=true;
            aster_cn::ProjectLanguageConfig bilingualLanguage;
            if(fileExists("aster.proj")) {
                bilingualLanguage=aster_cn::readProjectLanguage("aster.proj");
            }
            if(bilingualProject) {
                std::vector<aster_cn::Program> parsedSources;
                parsedSources.reserve(spec.sources.size());
                for(const auto& sourcePath:spec.sources) {
                    if(!fileExists(sourcePath)){std::cerr<<"aster "<<cmd<<": missing source "<<sourcePath<<"\n";return 1;}
                    const std::string source=readFile(sourcePath);
                    setSourceCache(sourcePath,source);
                    const aster_cn::Language language=aster_cn::selectLanguage(
                        source,false,aster_cn::Language::Zh,bilingualLanguage,sourcePath);
                    parsedSources.push_back(aster_cn::parseProgram(source,language,sourcePath));
                }
                // Phase 1: the build itself lives in
                // runBilingualProjectBuild() (just above main) so the
                // daemon's worker can run the same body over cached parses.
                BilingualBuildOpts bilingualOpts;
                bilingualOpts.cmd=cmd;
                bilingualOpts.out=out;
                bilingualOpts.dbg=dbg;
                bilingualOpts.bc2=bc2;
                bilingualOpts.noCache=noCache;
                bilingualOpts.verbose=verbose;
                bilingualOpts.noGcSections=noGcSections;
                bilingualOpts.noStrip=noStrip;
                bilingualOpts.jobsCount=jobsCount;
                bilingualOpts.moduleDirs=bilingualModuleDirs;
                bilingualOpts.pageSize=ps;
                bilingualOpts.cliPageSet=cliPageSet;
                bilingualOpts.isRun=isRun;
                bilingualOpts.runArgs=runArgs;
                bilingualOpts.timeoutSec=timeoutSec;
                bilingualOpts.gcKeep=gcKeep;
                bilingualOpts.maxParseDepth=maxParseDepthOpt;
                bilingualOpts.maxLoweringDepth=maxLoweringDepthOpt;
                bilingualOpts.declInvalidation=declInvalidation;
                bilingualOpts.registrySharing=registrySharing&&!noRegistrySharing;
                return runBilingualProjectBuild(spec,bilingualLanguage,parsedSources,bilingualOpts);
            }
            char cwdbuf[4096];
            const std::string cwd=getcwd(cwdbuf,sizeof cwdbuf)?cwdbuf:".";
            std::string name=spec.name;
            if(name.empty())name=baseNameOf(cwd);
            if(name.empty()||name=="."||name=="..")name="app";
            name=sanitizeFileName(name);   // v0.23.80-dev (P1-10): the cwd
            // fallback may contain spaces or other characters that are not
            // safe in a file name; an explicit `name` was validated at parse.
            const bool isApk=spec.kind=="apk";
            if(isApk&&spec.package.empty()){
                std::cerr<<"aster "<<cmd<<": an apk project needs `package <android.package>` in aster.proj\n";
                return 2;
            }
            if(isRun&&isApk){
                std::cerr<<"aster run: this is an apk project — `aster build` writes build/"<<name
                         <<".apk; `aster run` runs an executable project\n";
                return 2;
            }
            if(spec.pageSize!=0){ if(spec.pageSize!=4096&&spec.pageSize!=16384){std::cerr<<"aster "<<cmd<<": page-size in aster.proj must be 4096 or 16384\n";return 2;} }
            // v0.23.79-dev (D-04): `page-size` in aster.proj is the default;
            // an explicit --page-size overrides it. Previously the project
            // setting was parsed, range-checked and then silently discarded.
            const uint64_t filePage = cliPageSet ? ps : (spec.pageSize?spec.pageSize:ps);
            if(out.empty())out = isApk ? ("build/"+name+".apk") : ("build/"+name);
            const std::string outDir=dirNameOf(out);
            if(!outDir.empty()&&!makeDirs(outDir)){std::cerr<<"aster "<<cmd<<": cannot create "<<outDir<<"\n";return 1;}
            const std::string cacheDir="build/.cache";
            if(!makeDirs(cacheDir)){std::cerr<<"aster "<<cmd<<": cannot create "<<cacheDir<<"\n";return 1;}
            const std::string flags=std::string(dbg?"g":"-")+std::string(bc2?"b":"-")+(isApk?"p":"-")+"|"+std::to_string(filePage);
            std::vector<std::string> objs; int compiled=0,reused=0;
            for(const auto& sp:spec.sources){
                if(!fileExists(sp)){std::cerr<<"aster "<<cmd<<": missing source "<<sp<<"\n";return 1;}
                const std::string src=readFile(sp);
                const std::string srcHash=sha256Hex(src);
                const std::string key=sha256Hex(std::string(kVersion)+"|"+flags+"|"+sp);
                const std::string objPath=cacheDir+"/"+key+".o";
                const std::string metaPath=cacheDir+"/"+key+".meta";
                bool reuse=false;
                if(!noCache&&fileExists(objPath)&&fileExists(metaPath)){
                    const std::string meta=readFile(metaPath);
                    // v0.23.81-dev (CLI-P2-1): the cached object itself is hashed, so a
                    // planted or damaged .o is never trusted on the meta alone. An
                    // unreadable object fails closed (recompile) instead of aborting.
                    std::string objHash;
                    try{objHash=sha256Hex(readFile(objPath));}catch(const std::exception&){objHash.clear();}
                    bool ok=true,sawSrc=false,sawObj=false;
                    std::string cur; std::vector<std::string> lines;
                    for(char ch:meta){if(ch=='\n'){lines.push_back(cur);cur.clear();}else cur.push_back(ch);}
                    if(!cur.empty())lines.push_back(cur);
                    for(const auto& ln:lines){
                        const std::string l=trimWs(ln);
                        if(l.rfind("version ",0)==0){if(l.substr(8)!=kVersion)ok=false;}
                        else if(l.rfind("flags ",0)==0){if(trimWs(l.substr(6))!=flags)ok=false;}
                        else if(l.rfind("src ",0)==0){
                            // v0.23.81-dev (CLI-P2-4/D-07): split at the LAST
                            // space, not the first: the hash is a fixed
                            // 64-hex suffix, while the path may contain
                            // spaces. The writer format is unchanged, so
                            // .meta files written by older versions still read.
                            const std::string rest=l.substr(4);
                            const size_t cut=rest.rfind(' ');
                            if(cut==std::string::npos){ok=false;continue;}
                            const std::string q=rest.substr(0,cut),h=rest.substr(cut+1);
                            if(h.size()!=64||q!=sp||h!=srcHash)ok=false; else sawSrc=true;
                        }
                        else if(l.rfind("obj ",0)==0){
                            const std::string h=trimWs(l.substr(4));
                            if(objHash.empty()||h!=objHash)ok=false; else sawObj=true;
                        }
                        else if(l.rfind("dep ",0)==0){
                            const std::string rest=l.substr(4);
                            const size_t cut=rest.find(' ');
                            if(cut==std::string::npos){ok=false;continue;}
                            const std::string h=rest.substr(0,cut),q=rest.substr(cut+1);
                            if(!fileExists(q)||sha256Hex(readFile(q))!=h)ok=false;
                        }
                    }
                    if(ok&&sawSrc&&sawObj)reuse=true;
                }
                if(!reuse){
                    g_buildDeps.clear();
                    setSourceCache(sp,src);
                    Parser p(src,true,dirNameOf(sp),nullptr,sp);p.parse();
                    auto funcs=compileProgram(p.functions,p.globals,isApk,true,bc2,dbg);
                    auto mkDL=[&]()->DebugLineBlob{
                        if(!dbg)return DebugLineBlob{};
                        ObjectLayout L=layoutObject(funcs,p.globals);
                        const size_t sl=sp.find_last_of('/');
                        return encodeDebugLine(L.lineRows,L.ins.size()*4,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
                    };
                    auto mkDI=[&]()->DebugInfoBlob{
                        if(!dbg)return DebugInfoBlob{};
                        ObjectLayout L=layoutObject(funcs,p.globals);
                        const size_t sl=sp.find_last_of('/');
                        return encodeDebugInfo(L,funcs,p.functions,p.globals,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
                    };
                    auto mkEH=[&]()->EhFrameBlob{
                        if(!dbg)return EhFrameBlob{};
                        ObjectLayout L=layoutObject(funcs,p.globals);
                        return encodeEhFrame(L,funcs);
                    };
                    const std::string tmp=mkTempPath(cacheDir,".aster-tmp");   // v0.23.80-dev (P1-12): unpredictable, O_EXCL-created
                    writeObject(tmp,funcs,p.globals,isApk,mkDL(),mkDI(),mkEH());
                    // v0.23.81-dev (CLI-P2-1): publish the object by renaming the
                    // mkstemp-created file into place, and record its sha256 in the meta
                    // so reuse can verify it. A meta without an `obj` line is never
                    // trusted (see the reuse check above): it recompiles instead.
                    const std::string objBytes=readFile(tmp);
                    if(std::rename(tmp.c_str(),objPath.c_str())!=0){const int e=errno;std::remove(tmp.c_str());throw Error("cannot move "+tmp+" into place: "+std::strerror(e));}
                    std::string meta="version "+std::string(kVersion)+"\nflags "+flags+"\nsrc "+sp+" "+srcHash+"\nobj "+sha256Hex(objBytes)+"\n";
                    for(const auto& kv:g_buildDeps)meta+="dep "+kv.second+" "+kv.first+"\n";
                    writeFileAtomic(metaPath,meta,false);  // Step 4: cache meta, not durable (hash-gated reuse).
                    g_buildDeps.clear();
                    ++compiled;
                } else ++reused;
                objs.push_back(objPath);
            }
            if(isApk){
                const std::string soPath=cacheDir+"/"+name+".so";
                // v0.23.82-dev: same defaults as the bilingual path above
                // (GC + strip on, --no-gc-sections / --no-strip to keep the
                // whole-object shape); this path is unreachable while the
                // bilingual frontend is the default, but it must not
                // silently keep shipping unpruned .so files if it ever is.
                linkSharedObjects(objs,soPath,"lib"+name+".so",{},filePage,!noGcSections,!noStrip,verbose,gcKeep);
                std::string err;
                if(!validateApkInputs(spec.package,spec.abi,name,err)){
                    std::cerr<<"aster build: "<<err<<"\n";return 2;
                }
                // v0.23.77-dev: the project may configure signing; release
                // needs both files and debug must not carry them, exactly as
                // build-apk's own options behave.
                SigningKey key;
                if(spec.signMode=="release"){
                    if(spec.keystore.empty()||spec.cert.empty()){
                        std::cerr<<"aster build: sign-mode release needs `keystore <path>` and `cert <path>` in aster.proj\n";
                        return 2;
                    }
                    key=releaseKey(spec.keystore,spec.cert);
                } else {
                    if(!spec.keystore.empty()||!spec.cert.empty()){
                        std::cerr<<"aster build: keystore/cert are release settings — add `sign-mode release` or remove them\n";
                        return 2;
                    }
                    key=debugKeyFor(projectKeyDir(""), spec.keyBits);
                }
                const std::string soText=readFile(soPath);
                std::vector<uint8_t> so(soText.begin(),soText.end());
                const std::string label=spec.label.empty()?name:spec.label;
                const std::vector<uint8_t> iconBytes=spec.icon.empty()?std::vector<uint8_t>{}:loadIconBytes(spec.icon,"aster build: icon");
                int r=buildApk(out,spec.package,name,spec.abi,so,spec.minSdk,spec.targetSdk,label,
                               spec.versionCode,spec.versionName,{},key,true,false,false,filePage,iconBytes,!noStrip,verbose,spec.capabilities);
                if(r!=0)return r;
                std::cout<<"Aster v"<<kVersion<<": built "<<out<<" ("<<compiled<<" compiled, "<<reused<<" reused)\n"<<std::flush;
                return 0;
            }
            linkObjects(objs,out,0x400000,2,filePage);
            std::cout<<"Aster v"<<kVersion<<": built "<<out<<" ("<<compiled<<" compiled, "<<reused<<" reused)\n"<<std::flush;
            if(isRun){
                pid_t pid=::fork();
                if(pid==0){execAarch64Image(out,runArgs);std::perror("aster run");::_exit(127);}
                int st=0;
                if(pid<0){std::cerr<<"aster run: cannot fork\n";return 1;}
                // v0.23.81-dev (CLI-P2-12): bounded wait with EINTR retry; a
                // hanging program is killed and reported instead of hanging aster.
                const int wr=waitChildWithTimeout(pid,st,timeoutSec,"aster run");
                if(wr<0)return 1;
                if(wr==1)return 124;
                if(WIFEXITED(st))return WEXITSTATUS(st);
                if(WIFSIGNALED(st))return 128+WTERMSIG(st);
                return 1;
            }
            return 0;
        }
        if(cmd=="build-apk"){
            std::string inSo, package, libname, abi="arm64-v8a", label="AsterApp", verName="1.0", emitSo, soSoname, iconPath;
            std::string signMode="debug", keystore, cert, keystoreDir;
            int minSdk=21, targetSdk=30, verCode=1, keyBits=2048; bool havePkg=false, selfVerify=true;
            bool labelAsReference=false, debuggable=false, strip=true, verboseApk=false;
            auto parseNum=[&](const char* opt, const char* text, uint64_t max, uint64_t& out)->bool {
                if (!parseCliUInt(text, max, out)) {
                    std::cerr << "aster: build-apk: " << opt << " must be a decimal integer between 0 and "
                              << max << " (got \"" << text << "\")\n";
                    return false;
                }
                return true;
            };
            std::vector<std::pair<std::string,std::string>> extraStrings;
            std::vector<std::string> capabilities;  // --capability <name>, repeatable
            for(int i=2;i<argc;++i){const std::string a=argv[i];
                auto next=[&]()->const char*{ return (i+1<argc)?argv[++i]:nullptr; };
                if(a=="-o"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: -o requires an argument\n";return 2;} output=v; haveOutput=true;}
                else if(a=="--package"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --package requires an argument\n";return 2;} package=v; havePkg=true;}
                else if(a=="--libname"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --libname requires an argument\n";return 2;} libname=v;}
                else if(a=="--abi"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --abi requires an argument\n";return 2;} abi=v;}
                else if(a=="--label"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --label requires an argument\n";return 2;} label=v;}
                else if(a=="--icon"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --icon requires an argument\n";return 2;} iconPath=v;}
                else if(a.rfind("--icon=",0)==0)iconPath=a.substr(7);
                else if(a=="--string"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --string requires an argument\n";return 2;} addStringResource(v,extraStrings,"aster: build-apk");}
                // v0.23.82-dev: Manifest capability tick (SYSTEM-CAPABILITIES-
                // DESIGN.md §4 item 8). An unknown name fails here, naming
                // the name, so a typo never becomes a silently missing
                // declaration.
                else if(a=="--capability"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --capability requires an argument\n";return 2;} if(!ManifestCaps::isKnown(v)){std::cerr<<"aster: build-apk: unknown capability '"<<v<<"' (known: "<<ManifestCaps::knownList()<<")\n";return 2;} capabilities.push_back(v);}
                else if(a.rfind("--capability=",0)==0){const std::string v=a.substr(13); if(!ManifestCaps::isKnown(v)){std::cerr<<"aster: build-apk: unknown capability '"<<v<<"' (known: "<<ManifestCaps::knownList()<<")\n";return 2;} capabilities.push_back(v);}
                else if(a=="--label-as-reference")labelAsReference=true;
                // v0.23.61-dev: android:debuggable is off unless asked for.
                else if(a=="--debuggable")debuggable=true;
                else if(a.rfind("--string=",0)==0)addStringResource(a.substr(9),extraStrings,"aster: build-apk");
                else if(a=="--embed-dir"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --embed-dir requires an argument\n";return 2;} embedDir=v;}
                else if(a.rfind("--embed-dir=",0)==0)embedDir=a.substr(12);
                else if(a=="--include-dir"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --include-dir requires an argument\n";return 2;} includeDir=v;}
                else if(a.rfind("--include-dir=",0)==0)includeDir=a.substr(14);
                else if(a=="--page-size"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --page-size requires an argument\n";return 2;} uint64_t n; if(!parseNum("--page-size",v,16384,n))return 2; pageSize=n;}
                else if(a.rfind("--page-size=",0)==0){uint64_t n; if(!parseNum("--page-size",a.c_str()+12,16384,n))return 2; pageSize=n;}
                else if(a=="--version-name"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --version-name requires an argument\n";return 2;} verName=v;}
                else if(a=="--min-sdk"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --min-sdk requires an argument\n";return 2;} uint64_t n; if(!parseNum("--min-sdk",v,2147483647ULL,n))return 2; minSdk=(int)n;}
                else if(a=="--target-sdk"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --target-sdk requires an argument\n";return 2;} uint64_t n; if(!parseNum("--target-sdk",v,2147483647ULL,n))return 2; targetSdk=(int)n;}
                else if(a=="--version-code"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --version-code requires an argument\n";return 2;} uint64_t n; if(!parseNum("--version-code",v,2100000000ULL,n))return 2; verCode=(int)n;}
                // --emit-so keeps the intermediate shared object when compiling
                // from .ast input (the inspection artifact objdump/readelf/qemu
                // all want); without it the intermediate is built and discarded.
                else if(a=="--emit-so"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --emit-so requires an argument\n";return 2;} emitSo=v;}
                // --soname only affects .ast input (the DT_SONAME of the library
                // compiled on the fly); a prebuilt .so keeps its own.
                else if(a=="--soname"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --soname requires an argument\n";return 2;} soSoname=v;}
                // --- signing: which key signs the APK, and where it comes from
                else if(a=="--sign-mode"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --sign-mode requires an argument\n";return 2;} signMode=v;}
                else if(a=="--keystore"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --keystore requires an argument\n";return 2;} keystore=v;}
                else if(a=="--cert"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --cert requires an argument\n";return 2;} cert=v;}
                else if(a=="--keystore-dir"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --keystore-dir requires an argument\n";return 2;} keystoreDir=v;}
                else if(a=="--key-bits"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --key-bits requires an argument\n";return 2;} uint64_t n; if(!parseNum("--key-bits",v,8192,n))return 2; keyBits=(int)n;}
                else if(a.rfind("--sign-mode=",0)==0)signMode=a.substr(12);
                else if(a.rfind("--keystore-dir=",0)==0)keystoreDir=a.substr(15);
                else if(a.rfind("--keystore=",0)==0)keystore=a.substr(11);
                else if(a.rfind("--cert=",0)==0)cert=a.substr(7);
                else if(a.rfind("--key-bits=",0)==0){uint64_t n; if(!parseNum("--key-bits",a.c_str()+11,8192,n))return 2; keyBits=(int)n;}
                // --no-verify is an escape hatch for the (rare) case where the
                // built APK has to be inspected precisely because signing went
                // wrong. It never changes what is signed, only whether Aster
                // checks its own work before writing.
                else if(a=="--no-verify")selfVerify=false;
                // v0.23.82-dev: --strip is the default (the packaged .so
                // needs no source-level .symtab); --no-strip keeps it.
                // --verbose prints one line per build-apk phase with its time.
                else if(a=="--strip")strip=true;
                else if(a=="--no-strip")strip=false;
                else if(a=="--verbose")verboseApk=true;
                else if(a=="--bounds-check")boundsCheck=true;
                else if(a=="--max-nesting-depth"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --max-nesting-depth requires an argument\n";return 2;} if(!parseDepthValue(v,16,2048,maxParseDepthOpt)){std::cerr<<"aster: build-apk: --max-nesting-depth must be a decimal integer between 16 and 2048\n";return 2;}}
                else if(a.rfind("--max-nesting-depth=",0)==0){if(!parseDepthValue(a.c_str()+20,16,2048,maxParseDepthOpt)){std::cerr<<"aster: build-apk: --max-nesting-depth must be a decimal integer between 16 and 2048\n";return 2;}}
                else if(a=="--max-lowering-depth"){const char* v=next(); if(!v){std::cerr<<"aster: build-apk: --max-lowering-depth requires an argument\n";return 2;} if(!parseDepthValue(v,64,3072,maxLoweringDepthOpt)){std::cerr<<"aster: build-apk: --max-lowering-depth must be a decimal integer between 64 and 3072\n";return 2;}}
                else if(a.rfind("--max-lowering-depth=",0)==0){if(!parseDepthValue(a.c_str()+21,64,3072,maxLoweringDepthOpt)){std::cerr<<"aster: build-apk: --max-lowering-depth must be a decimal integer between 64 and 3072\n";return 2;}}
                else if(a=="-g"||a=="--debug-line")debugLine=true;
                else if(a.rfind("--soname=",0)==0){soSoname=a.substr(9);}
                else if(!a.empty()&&a[0]=='-'){std::cerr<<"aster: build-apk: unknown option "<<a<<"\n";return 2;}
                else if(inSo.empty()) inSo=a;
                else {std::cerr<<"aster: build-apk: only one input file is allowed\n";return 2;}
            }
            if(!haveOutput){std::cerr<<"aster: build-apk: missing -o <output.apk>\n";return 2;}
            if(!havePkg){std::cerr<<"aster: build-apk: missing --package <android.package.name>\n";return 2;}
            if(inSo.empty()){std::cerr<<"aster: build-apk: missing input .so or .ast file\n";return 2;}
            if(pageSize!=4096&&pageSize!=16384){std::cerr<<"aster: build-apk: --page-size must be 4096 or 16384 (got "<<pageSize<<")\n";return 2;}
            if(libname.empty()){libname=baseNameOf(output); size_t dp=libname.rfind(".apk"); if(dp==libname.size()-4) libname=libname.substr(0,dp);}
            // Check the names that become ZIP paths and manifest identifiers
            // before generating a key or compiling anything: a rejected build
            // should cost one message, not a temp .so and a debug key.
            std::string inputErr;
            if(!validateApkInputs(package,abi,libname,inputErr)){
                std::cerr<<"aster: build-apk: "<<inputErr<<"\n";return 2;}
            if(!emitSo.empty()&&emitSo==output){std::cerr<<"aster: build-apk: --emit-so must differ from -o\n";return 2;}
            if(signMode!="debug"&&signMode!="release"){
                std::cerr<<"aster: build-apk: --sign-mode must be debug or release (got \""<<signMode<<"\")\n";return 2;}
            if(signMode=="debug"&&(!keystore.empty()||!cert.empty())){
                std::cerr<<"aster: build-apk: --keystore/--cert are release options; for a debug build put the key in\n"
                         <<"aster: build-apk: <keystore-dir>/.aster/ (see --keystore-dir) or use --sign-mode release\n";return 2;}
            if(keyBits!=2048&&keyBits!=3072&&keyBits!=4096){
                std::cerr<<"aster: build-apk: --key-bits must be 2048, 3072 or 4096 (got "<<keyBits<<")\n";return 2;}
            // Resolve the key before doing any work: a missing release key must
            // cost one failed command, not a compiled library and a dead end.
            const SigningKey key = (signMode=="release")
                ? releaseKey(keystore, cert)
                : debugKeyFor(projectKeyDir(keystoreDir), keyBits);
            // build-apk reads its own argv (a different set of options), so the
            // path options are published here rather than by parseArgs above.
            publishPathOpts();
            applyDepthOpts();
            std::vector<uint8_t> so;
            if(inSo.size()>4&&inSo.compare(inSo.size()-4,4,".ast")==0){
                // Convenience path: compile the Aster source into the packaged
                // library with the very same build-so pipeline (kept on disk
                // when --emit-so is given, otherwise a temp file is removed).
                std::string src=readFile(inSo);
                setSourceCache(inSo, src);
                std::string soPath=emitSo.empty()?(output+".aster-tmp.so"):emitSo;
                try{ buildSoFromSource(src,soPath,soSoname.empty()?("lib"+libname+".so"):soSoname,{},boundsCheck,debugLine,inSo,pageSize); }
                catch(...){ if(emitSo.empty())std::remove(soPath.c_str()); throw; }
                std::string soText=readFile(soPath); so.assign(soText.begin(),soText.end());
                if(emitSo.empty())std::remove(soPath.c_str());
            } else {
                std::string soText=readFile(inSo); so.assign(soText.begin(),soText.end());
                if(so.size()<4||so[0]!=0x7f||so[1]!='E'||so[2]!='L'||so[3]!='F'){
                    std::cerr<<"aster: build-apk: input is not an ELF shared object (expected a .so or a .ast): "<<inSo<<"\n";return 2;
                }
            }
            const std::vector<uint8_t> iconBytes=iconPath.empty()?std::vector<uint8_t>{}:loadIconBytes(iconPath,"aster: build-apk: --icon");
            // Phase 0: no-change APK fast path (same fingerprint as the
            // project build; the packaged .so itself is the link input
            // here, and the key is already loaded, so its certificate
            // hash costs nothing extra). selfVerify and --emit-so do not
            // change the APK bytes, so they are not fingerprint inputs.
            // The sidecar sits next to the output: a standalone build-apk
            // has no project cache directory to put it in.
            const std::string apkSidecarPath=output+".last-apk.json";
            std::string apkFingerprint;
            {
                ApkFastPathInputs fp;
                fp.soSha256=sha256Hex(so);
                fp.stripSymtab=strip;
                fp.pageSize=pageSize;
                fp.signMode=signMode;
                fp.certSha256=sha256Hex(key.certDER);
                fp.packageName=package;
                fp.libname=libname;
                fp.abi=abi;
                fp.label=label;
                fp.versionCode=verCode;
                fp.versionName=verName;
                fp.minSdk=minSdk;
                fp.targetSdk=targetSdk;
                fp.debuggable=debuggable;
                fp.labelAsReference=labelAsReference;
                fp.extraStrings=extraStrings;
                ManifestCaps::resolve(capabilities, fp.manifestPermissions, fp.manifestQueryIntents);
                fp.hasIcon=!iconPath.empty();
                if(fp.hasIcon) fp.iconSha256=sha256Hex(iconBytes);
                if(apkFastPathInputsReady(fp)) apkFingerprint=apkFastPathFingerprint(fp);
            }
            if(!apkFingerprint.empty()){
                const auto fpT0=std::chrono::steady_clock::now();
                if(apkFastPathHit(apkSidecarPath,output,apkFingerprint)){
                    if(verboseApk)
                        std::cout<<"aster: verbose: fast-path: reused "<<output
                                 <<" (fingerprint match) in "<<msSince(fpT0)<<" ms\n"<<std::flush;
                    std::cout<<"Aster v"<<kVersion<<": built APK (NativeActivity, v1+v2+v3 triple-signed, "
                        <<(signMode=="release"?"release":"debug")<<" key from "<<key.source<<"): "<<output<<"\n"<<std::flush;
                    return 0;
                }
            }
            int r=buildApk(output,package,libname,abi,so,minSdk,targetSdk,label,verCode,verName,extraStrings,key,selfVerify,labelAsReference,debuggable,pageSize,iconBytes,strip,verboseApk,capabilities);
            if(r==0){
                if(!apkFingerprint.empty()) apkFastPathRecord(apkSidecarPath,output,apkFingerprint);
                std::cout<<"Aster v"<<kVersion<<": built APK (NativeActivity, v1+v2+v3 triple-signed, "
                    <<(signMode=="release"?"release":"debug")<<" key from "<<key.source<<"): "<<output<<"\n"<<std::flush;
            }
            return r;
        }
        // keygen writes the project's debug key without building anything, so
        // that "make me a key" and "build me an APK" stay separate decisions.
        if(cmd=="keygen"){
            std::string dir; int bits=2048; bool force=false;
            for(int i=2;i<argc;++i){const std::string a=argv[i];
                auto next=[&]()->const char*{ return (i+1<argc)?argv[++i]:nullptr; };
                if(a=="--dir"){const char* v=next(); if(!v){std::cerr<<"aster: keygen: --dir requires an argument\n";return 2;} dir=v;}
                else if(a=="--bits"){const char* v=next(); if(!v){std::cerr<<"aster: keygen: --bits requires an argument\n";return 2;} uint64_t n; if(!parseCliUInt(v,8192,n)){std::cerr<<"aster: keygen: --bits must be a decimal integer between 0 and 8192 (got \""<<v<<"\")\n";return 2;} bits=(int)n;}
                else if(a.rfind("--dir=",0)==0)dir=a.substr(6);
                else if(a.rfind("--bits=",0)==0){uint64_t n; if(!parseCliUInt(a.c_str()+7,8192,n)){std::cerr<<"aster: keygen: --bits must be a decimal integer between 0 and 8192 (got \""<<a.substr(7)<<"\")\n";return 2;} bits=(int)n;}
                else if(a=="--force")force=true;
                else {std::cerr<<"aster: keygen: unknown option "<<a<<"\naster: keygen usage: aster keygen [--dir DIR] [--bits 2048] [--force]\n";return 2;}
            }
            if(bits!=2048&&bits!=3072&&bits!=4096){
                std::cerr<<"aster: keygen: --bits must be 2048, 3072 or 4096 (got "<<bits<<")\n";return 2;}
            return keygenCommand(projectKeyDir(dir),bits,force);
        }
        // verify-apk answers the question an installer asks: is this APK's
        // signature intact, and does it cover the bytes actually in the file.
        // v0.23.80-dev (P1-14): --expect-sha256 adds a trust anchor — the
        // caller pins the exact bytes it expects, so a correctly signed but
        // different build (a swapped APK, a stale download) is refused
        // instead of merely "a valid signature on some APK".
        if(cmd=="verify-apk"){
            std::string expectSha,apkPath;
            for(int i=2;i<argc;++i){
                const std::string a=argv[i];
                if(a=="--expect-sha256"){
                    if(i+1>=argc){std::cerr<<"aster: verify-apk: --expect-sha256 requires a 64-hex-digit argument\n";return 2;}
                    expectSha=argv[++i];
                } else if(a.rfind("--expect-sha256=",0)==0){
                    expectSha=a.substr(16);   // "--expect-sha256=" is 16 chars
                } else if(apkPath.empty()){
                    apkPath=a;
                } else {
                    std::cerr<<"aster: verify-apk usage: aster verify-apk [--expect-sha256 <hex>] <app.apk>\n";return 2;
                }
            }
            if(apkPath.empty()){std::cerr<<"aster: verify-apk usage: aster verify-apk [--expect-sha256 <hex>] <app.apk>\n";return 2;}
            if(!expectSha.empty()){
                auto isHex=[&](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F');};
                bool bad=expectSha.size()!=64;
                for(char c:expectSha)if(!isHex(c))bad=true;
                if(bad){std::cerr<<"aster: verify-apk: --expect-sha256 must be 64 hex digits (got \""<<expectSha<<"\")\n";return 2;}
                for(char& c:expectSha)c=(char)std::tolower((unsigned char)c);
            }
            std::string apkText=readFile(apkPath);
            std::vector<uint8_t> apk(apkText.begin(),apkText.end());
            std::ostringstream log;
            const bool ok=Verify::verify(apk,log);
            std::cout<<log.str();
            if(!ok){std::cerr<<"aster: verify-apk: "<<apkPath<<": signature verification FAILED\n";return 1;}
            if(!expectSha.empty()){
                const std::string got=sha256Hex(apk);
                if(got!=expectSha){
                    std::cerr<<"aster: verify-apk: "<<apkPath<<": signature OK but sha256 mismatch: expected "<<expectSha<<", got "<<got<<"\n";
                    return 1;
                }
                std::cout<<"aster: verify-apk: "<<apkPath<<": OK (v1 + v2 + v3 signatures verified, sha256 matches --expect-sha256)\n";
                return 0;
            }
            std::cout<<"aster: verify-apk: "<<apkPath<<": OK (v1 + v2 + v3 signatures verified)\n";
            return 0;
        }
#if ASTER_CN_FRONTEND_AVAILABLE
        if (cmd == "build-cn-obj") {
            std::string input, outputPath, projectPath;
            std::vector<std::string> packageRoots;
            bool haveOutputPath = false, hasLanguageOverride = false;
            bool withDebugInfo = false, withBoundsCheck = false, withCountCheck = true;
            aster_cn::Language languageOverride = aster_cn::Language::Zh;
            auto usageError = [&]() {
                std::cerr << "Aster: build-cn-obj usage: aster build-cn-obj [--language zh|en] [--project FILE] [--module-dir DIR] [-g] [--bounds-check] [--no-count-check] [--max-nesting-depth N] [--max-lowering-depth N] <source.ast> -o <output.o>\n";
                return 2;
            };
            for (int i = 2; i < argc; ++i) {
                const std::string argument = argv[i];
                if (argument == "-h" || argument == "--help") {
                    std::cout << kUsage;
                    return 0;
                } else if (argument == "-o") {
                    if (i + 1 >= argc) return usageError();
                    outputPath = argv[++i];
                    haveOutputPath = true;
                } else if (argument == "--language") {
                    if (i + 1 >= argc) return usageError();
                    const std::string value = argv[++i];
                    if (value == "zh") languageOverride = aster_cn::Language::Zh;
                    else if (value == "en") languageOverride = aster_cn::Language::En;
                    else return usageError();
                    hasLanguageOverride = true;
                } else if (argument.rfind("--language=", 0) == 0) {
                    const std::string value = argument.substr(11);
                    if (value == "zh") languageOverride = aster_cn::Language::Zh;
                    else if (value == "en") languageOverride = aster_cn::Language::En;
                    else return usageError();
                    hasLanguageOverride = true;
                } else if (argument == "--project") {
                    if (i + 1 >= argc) return usageError();
                    projectPath = argv[++i];
                } else if (argument.rfind("--project=", 0) == 0) {
                    projectPath = argument.substr(10);
                } else if (argument == "--module-dir" || argument == "--模块目录") {
                    if (i + 1 >= argc) return usageError();
                    packageRoots.push_back(argv[++i]);
                } else if (argument.rfind("--module-dir=", 0) == 0) {
                    packageRoots.push_back(argument.substr(13));
                } else if (argument == "-g" || argument == "--debug-line") {
                    withDebugInfo = true;
                } else if (argument == "--bounds-check") {
                    withBoundsCheck = true;
                } else if (argument == "--no-count-check") {
                    withCountCheck = false;
                } else if (argument == "--max-nesting-depth") {
                    if (i + 1 >= argc) return usageError();
                    if (!parseDepthValue(argv[++i], 16, 2048, maxParseDepthOpt)) return usageError();
                } else if (argument.rfind("--max-nesting-depth=", 0) == 0) {
                    if (!parseDepthValue(argument.c_str() + 20, 16, 2048, maxParseDepthOpt)) return usageError();
                } else if (argument == "--max-lowering-depth") {
                    if (i + 1 >= argc) return usageError();
                    if (!parseDepthValue(argv[++i], 64, 3072, maxLoweringDepthOpt)) return usageError();
                } else if (argument.rfind("--max-lowering-depth=", 0) == 0) {
                    if (!parseDepthValue(argument.c_str() + 21, 64, 3072, maxLoweringDepthOpt)) return usageError();
                } else if (!argument.empty() && argument[0] == '-') {
                    return usageError();
                } else if (input.empty()) {
                    input = argument;
                } else {
                    return usageError();
                }
            }
            if (input.empty() || !haveOutputPath || outputPath.empty()) return usageError();
            applyDepthOpts();
            const std::string source = readFile(input);
            setSourceCache(input, source);
            g_cnDiagnosticActive = true;
            g_cnDiagnosticLanguage = hasLanguageOverride ? languageOverride : aster_cn::Language::Zh;
            if (projectPath.empty()) {
                // LIB8: the project a file belongs to is the nearest
                // aster.proj in the INPUT file's own ancestors — that
                // wins over the working directory, which is incidental
                // (building a zh Gallery file from inside the en Gallery
                // directory must still find the zh project, not the en
                // one). The working directory and the source's own
                // directory stay as fallbacks, in the old order.
                std::string dir = parentDir(cnCanonicalPath(input));
                while (true) {
                    const std::string candidate = dir + "/aster.proj";
                    if (fileExists(candidate)) { projectPath = candidate; break; }
                    const std::string up = parentDir(dir);
                    if (up == dir) break;
                    dir = up;
                }
                if (projectPath.empty() && fileExists("aster.proj")) projectPath = "aster.proj";
                else if (projectPath.empty()) {
                    const std::string besideSource = dirNameOf(input) + "/aster.proj";
                    if (fileExists(besideSource)) projectPath = besideSource;
                }
            }
            aster_cn::ProjectLanguageConfig projectLanguage;
            if (!projectPath.empty()) projectLanguage = aster_cn::readProjectLanguage(projectPath);
            const aster_cn::Language language = aster_cn::selectLanguage(
                source, hasLanguageOverride, languageOverride, projectLanguage, input);
            g_cnDiagnosticLanguage = language;
            std::vector<Global> globals;
            const aster_cn::Program parsed = aster_cn::parseProgram(source, language, input);
            if (!projectPath.empty()) packageRoots.push_back(dirNameOf(projectPath));
            // LIB8: when the input is a listed source of its project,
            // merge the whole project for registration context before
            // lowering — exactly the merge `aster build` does. A TU may
            // reference declarations from a sibling project source it
            // does not import (Gallery page files use struct 应用 from
            // app.ast); without the sibling's declaration the type is
            // unknown and lowering fails with [A-060], even though the
            // same TU builds fine inside `aster build`. Emission is
            // still per-source (onlySource=input below, no owners maps),
            // so the sibling's definitions stay in the sibling's own
            // object. This is best-effort: if any listed source is
            // missing or fails to parse, fall back to the single-file
            // program (the old behaviour) instead of failing a build
            // whose input alone is fine — `aster build` is the place
            // that reports a broken project. Standalone files (no
            // project, or not listed in it) are unaffected.
            aster_cn::Program resolved;
            // Language gate (§2.1 (a)): the resolve below completes this
            // table (merged-project or single-file branch) and lowering
            // reads it through the pointer. The map itself is declared
            // here — a pointer into a branch-local map would dangle by
            // the time cnProgramToAster runs below.
            std::map<std::string, aster_cn::Language> cnObjSourceLanguagesMap;
            const std::map<std::string, aster_cn::Language>* cnObjSourceLanguages = nullptr;
            bool mergedProject = false;
            std::vector<std::string> objSources;
            std::vector<aster_cn::Program> objParsedSources;
            if (!projectPath.empty()) {
                try {
                    const ProjectSpec objSpec = parseProjectFile(projectPath);
                    // Package format (§11.3): the same version check `aster
                    // build` runs before any import resolves — a project
                    // that declares a package version must find that exact
                    // version, with its files unmodified, before this TU
                    // compiles. The roots are the same ones the import
                    // resolution below uses (--module-dir plus this
                    // project's directory; build runs inside the project
                    // directory, so its cwd root is the same directory).
                    // A project that declares no package is untouched
                    // (pkgValidateProjectPackages returns ""), and a
                    // project file too broken to parse still falls through
                    // to the single-file fallback below — `aster build` is
                    // the place that reports a broken project.
                    if (const std::string pkgErr =
                            pkgValidateProjectPackages(objSpec, packageRoots);
                        !pkgErr.empty()) {
                        std::cerr << "aster build-cn-obj: " << pkgErr << "\n";
                        return 1;
                    }
                    const std::string projDir = dirNameOf(projectPath);
                    for (const auto& specSource : objSpec.sources)
                        objSources.push_back(projDir.empty() ? specSource
                                                             : projDir + "/" + specSource);
                    size_t inputIndex = objSources.size();
                    for (size_t i = 0; i < objSources.size(); ++i)
                        if (cnCanonicalPath(objSources[i]) == cnCanonicalPath(input)) {
                            inputIndex = i;
                            break;
                        }
                    if (inputIndex < objSources.size()) {
                        bool allPresent = true;
                        for (const auto& specSource : objSources)
                            if (!fileExists(specSource)) { allPresent = false; break; }
                        if (allPresent) {
                            objParsedSources.reserve(objSources.size());
                            // Language gate: the branch-local name is an
                            // alias of the hoisted map, so the pointer set
                            // below stays valid past this block.
                            std::map<std::string, aster_cn::Language>& objSourceLanguages =
                                cnObjSourceLanguagesMap;
                            std::set<std::string> objKnownSources;
                            for (size_t i = 0; i < objSources.size(); ++i) {
                                if (i == inputIndex) {
                                    objParsedSources.push_back(parsed);
                                } else {
                                    const std::string siblingSource = readFile(objSources[i]);
                                    setSourceCache(objSources[i], siblingSource);
                                    const aster_cn::Language siblingLanguage =
                                        aster_cn::selectLanguage(siblingSource, false,
                                                                 aster_cn::Language::Zh,
                                                                 projectLanguage, objSources[i]);
                                    objParsedSources.push_back(aster_cn::parseProgram(
                                        siblingSource, siblingLanguage, objSources[i]));
                                }
                                objSourceLanguages[cnCanonicalPath(objSources[i])] =
                                    objParsedSources.back().language;
                                objKnownSources.insert(cnCanonicalPath(objSources[i]));
                            }
                            aster_cn::Program roots;
                            roots.language = parsed.language;
                            // LIB8: the merged root's file is the FIRST
                            // listed source, exactly as `aster build`
                            // sets it — NOT the input. cnResolveFileImports
                            // seeds its cycle-detection set with the root
                            // file; seeding it with the input makes any
                            // other project source that includes the input
                            // (font_runtime includes text/truetype/embeds)
                            // look like a cycle, throws, and the
                            // best-effort fallback silently rebuilds the
                            // input merged — which re-emits the imported
                            // definitions and duplicates them at link.
                            roots.sourceFile = objParsedSources.front().sourceFile;
                            for (const auto& parsedSource : objParsedSources) {
                                roots.structures.insert(roots.structures.end(),
                                    parsedSource.structures.begin(), parsedSource.structures.end());
                                roots.enums.insert(roots.enums.end(),
                                    parsedSource.enums.begin(), parsedSource.enums.end());
                                roots.classes.insert(roots.classes.end(),
                                    parsedSource.classes.begin(), parsedSource.classes.end());
                                roots.interfaceClasses.insert(roots.interfaceClasses.end(),
                                    parsedSource.interfaceClasses.begin(),
                                    parsedSource.interfaceClasses.end());
                                roots.globals.insert(roots.globals.end(),
                                    parsedSource.globals.begin(), parsedSource.globals.end());
                                roots.methods.insert(roots.methods.end(),
                                    parsedSource.methods.begin(), parsedSource.methods.end());
                                roots.imports.insert(roots.imports.end(),
                                    parsedSource.imports.begin(), parsedSource.imports.end());
                                roots.aliases.insert(roots.aliases.end(),
                                    parsedSource.aliases.begin(), parsedSource.aliases.end());
                                roots.fileImports.insert(roots.fileImports.end(),
                                    parsedSource.fileImports.begin(),
                                    parsedSource.fileImports.end());
                            }
                            resolved = cnResolvePackageImports(roots, projectLanguage,
                                                               packageRoots, objKnownSources,
                                                               objSourceLanguages,
                                                               &objSourceLanguages);
                            cnObjSourceLanguages = &cnObjSourceLanguagesMap;
                            mergedProject = true;
                        }
                    }
                } catch (...) {
                    mergedProject = false;
                }
            }
            if (!mergedProject) {
                // B-P1: this file's resolved language, so its file imports
                // inherit it (not the project default). The hoisted map is
                // cleared first: a merged attempt that threw halfway may
                // have left entries behind.
                cnObjSourceLanguagesMap.clear();
                cnObjSourceLanguagesMap[cnCanonicalPath(input)] = parsed.language;
                const std::map<std::string, aster_cn::Language>& singleSourceLanguages =
                    cnObjSourceLanguagesMap;
                resolved = cnResolvePackageImports(
                    parsed, projectLanguage, packageRoots, {}, singleSourceLanguages,
                    &cnObjSourceLanguagesMap);
                cnObjSourceLanguages = &cnObjSourceLanguagesMap;
            }
            // LIB8: package files have no TU of their own in a
            // build-cn-obj link, so the importing TU emits their
            // definitions (the old merged behaviour) — without an owner
            // they are emitted nowhere and the link reports undefined
            // symbols for the package's methods/factories. The link set
            // is the whole project when the input is listed in it (the
            // same owners `aster build` computes, so a package imported
            // by two project sources is still emitted once), else just
            // the input TU.
            std::map<std::string, std::string> cnObjPackageOwners;
            std::map<std::string, std::string> cnObjFileImportOwners;
            {
                std::vector<std::pair<std::string, const aster_cn::Program*>> objLinkSet;
                if (mergedProject) {
                    for (size_t i = 0; i < objSources.size(); ++i)
                        objLinkSet.emplace_back(objSources[i], &objParsedSources[i]);
                } else {
                    objLinkSet.emplace_back(input, &parsed);
                }
                cnObjPackageOwners = cnPackageFileOwners(objLinkSet);
                if (mergedProject) {
                    // A file imported by a project source but not listed
                    // in aster.proj has no TU of its own: the first
                    // listed TU importing it (transitively) emits it,
                    // exactly as `aster build` assigns it. A listed
                    // imported file is never merged in the first place
                    // (knownSources), so it keeps its own TU.
                    cnObjFileImportOwners = cnFileImportOwners(objLinkSet);
                } else {
                    // Standalone build-cn-obj has no project link set:
                    // the input TU is the only object that can carry
                    // its transitive file imports, so it owns all of
                    // them (the old merged behaviour for a lone file).
                    // This is what the B-P1 import tests pin: they build
                    // only the importer and link only its object.
                    for (const auto& entry : g_cnFileImporters)
                        cnObjFileImportOwners[entry.first] = input;
                }
            }
            // LIB8 (治本): build-cn-obj now emits per-source, like the
            // project build's cachedCnProjectObject: only the input TU's
            // own definitions are emitted; declarations from files it
            // includes/imports (or packages) are referenced through
            // external stubs instead of being emitted again, so separately
            // built objects of one file and its imports no longer define
            // the same symbol twice (e.g. font_runtime.o used to carry
            // ui_tt_set_clock from truetype.ast). Merged parsing and
            // registration are untouched — only the emission boundary
            // moves. `forceConstructedClasses` is the merged program's
            // set, so the TU that defines a class emits its factory /
            // initializer even when another TU constructs it. `helperSalt`
            // is a deterministic hash of the canonical input path, so
            // two separately built objects can never mint the same
            // generated helper symbol (closure factories, adapter
            // thunks, interface upcasts); it salts only those helpers —
            // the string pool, enum tables and embed blobs keep
            // sequential numbering, so two spellings of one file still
            // produce byte-identical objects. The project build's index
            // salts are in a different range and the two paths' objects
            // are never linked together. File imports are owned per
            // cnObjFileImportOwners above: a listed imported file keeps
            // its own TU, an unlisted one is emitted by its importing
            // TU, and a standalone build's imports are all emitted by
            // the input TU; package files are owned per
            // cnObjPackageOwners above, since no separate object emits
            // them.
            // requireMain=false (C-3) is unchanged: a file without
            // 启动方法/main still builds as a library object (no _start),
            // and a file that does define an entry still emits _start —
            // hasMain is only set when this TU itself defines main.
            const std::set<std::string> constructedClasses = cnFindConstructedClasses(resolved);
            uint64_t helperSalt = 1000000000ULL;
            {
                const std::string saltHex = sha256Hex(cnCanonicalPath(input));
                uint64_t saltValue = 0;
                for (size_t i = 0; i < 12 && i < saltHex.size(); ++i) {
                    const char c = saltHex[i];
                    unsigned nibble = 0;
                    if (c >= '0' && c <= '9') nibble = static_cast<unsigned>(c - '0');
                    else if (c >= 'a' && c <= 'f') nibble = static_cast<unsigned>(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') nibble = static_cast<unsigned>(c - 'A' + 10);
                    saltValue = (saltValue << 4) | nibble;
                }
                helperSalt += saltValue % 1000000000000ULL;
            }
            std::vector<Function> functions = cnProgramToAster(resolved, globals, withCountCheck,
                                                                input, false, &constructedClasses,
                                                                0, &cnObjPackageOwners,
                                                                &cnObjFileImportOwners, helperSalt,
                                                                false, nullptr, cnObjSourceLanguages);
            std::set<std::string> referencedSymbols, referencedTypes;
            cnCollectEmittedReferences(functions, globals, referencedSymbols, referencedTypes);
            cnAddExternalStubs(functions, globals, resolved, referencedSymbols);
            const auto compiled = compileProgram(functions, globals, false, true,
                                                 withBoundsCheck, withDebugInfo);
            const auto stableWarnings = cnStableValueWarnings(resolved, language);
            DebugLineBlob debugLine;
            DebugInfoBlob debugInfo;
            EhFrameBlob ehFrame;
            if (withDebugInfo) {
                const ObjectLayout layout = layoutObject(compiled, globals);
                debugLine = encodeDebugLine(layout.lineRows, layout.ins.size() * 4,
                                             dirNameOf(input), baseNameOf(input));
                debugInfo = encodeDebugInfo(layout, compiled, functions, globals,
                                             dirNameOf(input), baseNameOf(input));
                ehFrame = encodeEhFrame(layout, compiled);
            }
            writeObject(outputPath, compiled, globals, false, debugLine, debugInfo, ehFrame);
            size_t instructionCount = 0;
            for (const auto& function : compiled) instructionCount += function.code.size();
            std::cout << "Aster v" << kVersion << ": emitted AArch64 ELF64 ET_REL object ("
                      << instructionCount << " instructions, " << compiled.size()
                      << " functions, " << globals.size() << " globals): " << outputPath << "\n";
            std::cout.flush();
            for (const auto& warning : stableWarnings) {
                std::cerr << input << ":" << warning.line << ":" << warning.column
                          << ": warning: " << warning.message << "\n";
            }
            return 0;
        }
#endif
        if(cmd=="link-obj"||cmd=="link-pie"){
            if(!parseArgs(2)||sources.empty()||pic||boundsCheck||stripSymtab||!soname.empty()||!needed.empty()||maxParseDepthOpt!=256||maxLoweringDepthOpt!=2048){std::cerr<<kUsage;return 2;}
            if(cmd=="link-obj")linkObjects(sources,output,0x400000,2,pageSize,gcSections,verbose,gcKeep);else linkObjects(sources,output,0,3,pageSize,gcSections,verbose,gcKeep);
            return 0;
        }
        if(cmd=="link-so"){
            // v0.23.82-dev: --gc-sections and --strip reach link-so. GC roots
            // are ANativeActivity_onCreate/main/JNI_OnLoad plus every
            // __aster_init plus --gc-keep names; a library .so whose API is
            // many entry points must NOT pass --gc-sections, or its public
            // functions go away.
            if(!parseArgs(2)||sources.empty()||pic||boundsCheck||maxParseDepthOpt!=256||maxLoweringDepthOpt!=2048){std::cerr<<kUsage;return 2;}
            linkSharedObjects(sources,output,soname,needed,pageSize,gcSections,stripSymtab,verbose,gcKeep);
            return 0;
        }
        if(cmd!="build-elf"&&cmd!="build-pie"&&cmd!="build-obj"&&cmd!="build-so"){std::cerr<<kUsage;return 2;}
        if(gcSections&&cmd!="build-elf"&&cmd!="build-pie"){std::cerr<<kUsage;return 2;}
        if(stripSymtab){std::cerr<<kUsage;return 2;}
        if(!parseArgs(2)||sources.empty()){std::cerr<<kUsage;return 2;}
        // v0.23.77-dev: build-elf / build-pie / build-so take one or more
        // sources (and prebuilt .o files); build-obj still compiles exactly one,
        // because one command cannot write two outputs without inventing a
        // naming rule.
        if(cmd=="build-obj"&&sources.size()!=1){
            std::cerr<<"Aster: build-obj compiles one source file; for several files use build-elf, build-pie or build-so, or run build-obj once per file\n";
            return 2;
        }
        if(pic&&cmd!="build-obj"){std::cerr<<kUsage;return 2;}
        if((!soname.empty()||!needed.empty())&&cmd!="build-so"){std::cerr<<kUsage;return 2;}
        if(cmd=="build-obj"){
            // exactly one source, exactly one object — the historical path
            const std::string& sp=sources[0];
            const std::string src=readFile(sp);
            setSourceCache(sp,src);
            Parser p(src,true,dirNameOf(sp),nullptr,sp);p.parse();
            auto funcs=compileProgram(p.functions,p.globals,pic,true,boundsCheck,debugLine,compactFrames);
            auto makeDebugLine=[&]()->DebugLineBlob{
                if(!debugLine)return DebugLineBlob{};
                ObjectLayout L=layoutObject(funcs,p.globals);
                const size_t sl=sp.find_last_of('/');
                return encodeDebugLine(L.lineRows,L.ins.size()*4,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
            };
            auto makeDebugInfo=[&]()->DebugInfoBlob{
                if(!debugLine)return DebugInfoBlob{};
                ObjectLayout L=layoutObject(funcs,p.globals);
                const size_t sl=sp.find_last_of('/');
                return encodeDebugInfo(L,funcs,p.functions,p.globals,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
            };
            auto makeEhFrame=[&]()->EhFrameBlob{
                if(!debugLine)return EhFrameBlob{};
                ObjectLayout L=layoutObject(funcs,p.globals);
                return encodeEhFrame(L,funcs);
            };
            writeObject(output,funcs,p.globals,pic,makeDebugLine(),makeDebugInfo(),makeEhFrame());
            size_t n=0;for(const auto&f:funcs)n+=f.code.size();size_t g=0;for(const auto&x:p.globals)if(!x.external)++g;
            std::cout<<"Aster v"<<kVersion<<": emitted AArch64 ELF64 ET_REL object"<<" ("<<n<<" instructions, "<<funcs.size()<<" functions, "<<g<<" globals"<<(pic?", PIC":"")<<(debugLine?", with .debug_line":"")<<"): "<<output<<"\n";
            return 0;
        }
        // v0.23.77-dev: one command may compile several sources and link them,
        // and may mix sources with prebuilt objects. Every non-.o argument is
        // compiled to a private temporary object; the linker receives the inputs
        // in argument order, which is also the order run-time global initializers
        // run in (see A-21/A-22 in AUDIT-v0.23.76-dev.md).
        if(cmd=="build-so"&&sources.size()==1&&
           !(sources[0].size()>2&&sources[0].compare(sources[0].size()-2,2,".o")==0)){
            // one source straight to .so keeps the historical byte-identical path
            auto src=readFile(sources[0]);
            setSourceCache(sources[0], src);
            return buildSoFromSource(src,output,soname,needed,boundsCheck,debugLine,sources[0],pageSize,compactFrames);
        }
        {
            const bool multi = sources.size()>1;
            std::vector<std::string> linkerInputs,temps;
            auto removeTemps=[&](){for(const auto& t:temps)std::remove(t.c_str());};
            try{
                for(size_t si=0;si<sources.size();++si){
                    const std::string sp=sources[si];
                    if(sp.size()>2&&sp.compare(sp.size()-2,2,".o")==0){linkerInputs.push_back(sp);continue;}
                    const std::string src=readFile(sp);
                    setSourceCache(sp,src);
                    const bool soObject = cmd=="build-so";
                    Parser p(src,true,dirNameOf(sp),nullptr,sp);p.parse();
                    if(soObject)
                        for(const auto& g:p.globals)
                            if(g.tls&&g.external)
                                throw Error("an external thread-local (`extern tls let`) is not supported in a shared object: global '"+g.name+"'");
                    auto funcs=compileProgram(p.functions,p.globals,soObject,true,boundsCheck,debugLine,compactFrames);
                    auto makeDebugLine=[&]()->DebugLineBlob{
                        if(!debugLine)return DebugLineBlob{};
                        ObjectLayout L=layoutObject(funcs,p.globals);
                        const size_t sl=sp.find_last_of('/');
                        return encodeDebugLine(L.lineRows,L.ins.size()*4,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
                    };
                    auto makeDebugInfo=[&]()->DebugInfoBlob{
                        if(!debugLine)return DebugInfoBlob{};
                        ObjectLayout L=layoutObject(funcs,p.globals);
                        const size_t sl=sp.find_last_of('/');
                        return encodeDebugInfo(L,funcs,p.functions,p.globals,sl==std::string::npos?std::string():sp.substr(0,sl),baseNameOf(sp));
                    };
                    auto makeEhFrame=[&]()->EhFrameBlob{
                        if(!debugLine)return EhFrameBlob{};
                        ObjectLayout L=layoutObject(funcs,p.globals);
                        return encodeEhFrame(L,funcs);
                    };
                    std::string temp = multi ? output+".aster-tmp"+std::to_string(si)+".o" : output+".aster-tmp.o";
                    writeObject(temp,funcs,p.globals,soObject,makeDebugLine(),makeDebugInfo(),makeEhFrame());
                    if(multi){
                        size_t n=0;for(const auto&f:funcs)n+=f.code.size();size_t g=0;for(const auto&x:p.globals)if(!x.external)++g;
                        std::cout<<"Aster v"<<kVersion<<": emitted AArch64 ELF64 ET_REL object ("<<n<<" instructions, "<<funcs.size()<<" functions, "<<g<<" globals"<<(soObject?", PIC":"")<<(debugLine?", with .debug_line":"")<<"): "<<temp<<" (from "<<sp<<")\n";
                    }
                    temps.push_back(temp);
                    linkerInputs.push_back(temp);
                }
                if(cmd=="build-so")linkSharedObjects(linkerInputs,output,soname,needed,pageSize);
                else if(cmd=="build-pie")linkObjects(linkerInputs,output,0,3,pageSize,gcSections,verbose,gcKeep);
                else linkObjects(linkerInputs,output,0x400000,2,pageSize,gcSections,verbose,gcKeep);
                removeTemps();
            }catch(...){removeTemps();throw;}
        }
        return 0;
    }catch(const std::exception&e){reportError(e.what());return 1;}
}
