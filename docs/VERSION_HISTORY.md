## v0.24.0-dev — the .t （结绳） line merges: .t frontend, DEX backend, Android carriers, rewritten runtime

> **Status**: P8 merge of the `aster-t` branch (P0–P7, S4-AT-43–53 all as
> recommended, 2026-12-13). `main` fast-forwards from `6218d21` (tagged
> `pre-t-merge-6218d21`) — it had not advanced since the fork, so the merge
> is conflict-free and history stays linear. Not pushed yet: the full gate
> runs first (nightly 01:00), push follows a green gate. See
> `validations/VALIDATION-v0.24.0-dev.md`.

### What this version adds

| Area | Change |
| --- | --- |
| .t frontend | `src/parser/t_frontend/` parses 结绳 `.t` source (79/79 basic-library files, zero-change migration into `stdlib-t/`); `@code` member fragments, annotations, generics, anonymous classes and lambdas lower through `src/ir/t_lowering.cpp` onto the classic AST. 3,005 Java leaf fragments lower for real; 17 named placeholders remain (14 clearable, 2 upstream registrations, 1 accessor). |
| DEX + carriers | `src/backend-dex/` emits DEX directly (peer classes + native logic, handle pairs), D8-subset conversion for dependency jars/aars (3,591/3,591 classes; invokedynamic desugared — LambdaMetafactory to synthetic lambda classes, StringConcatFactory to StringBuilder chains), `src/binding/` + `src/manifest/` merge aar manifests and emit binary AXML with resource-ID-sorted attribute tables. Both carriers ship: 安卓窗口 (Activity) and 安卓原生窗口 (NativeActivity), each device-verified per phase P4–P7g. |
| Runtime | The TieDirect C runtime is rewritten in `.ast` (`src/runtime/`, 8,377 lines, 160/160 exports, differential-equal to the C original, which stays frozen in the TieDirect repo as the differential baseline — S4-AT-47). Shared-object TLS is TLSDESC (bionic's native arm64 model; initial-exec and trad global-dynamic both failed on device). `src/hal/` carries the 8-function HAL table + M2 smoke, device-passed on both carriers. |
| Verification | `src/verify/` is an independent APK/DEX/AXML verifier derived from the format specs and external tools, never aligned to the emitter; every device bug fix carries an old-package-FAIL / new-package-PASS regression that stays in the suite. `tests/tls-checks.sh` moves to TLSDESC assertions with the old IE form kept as a permanent FAIL leg (S4-AT-50). |
| Structure | The single-file compiler is split into modules (`src/common`, `lexer`, `parser`, `sema`, `ir`, `backend-aarch64`, `backend-dex`, `binding`, `manifest`, `verify`, `hal`, `runtime`, `packaging`, `cli`); `src/aster.cpp` (20,073 lines) remains the driver — S4-AT-17 (delete it) is closed as moot (S4-AT-52). `tests/ci.sh` builds the multi-file compiler; `tests/lib/baseline.sh` and `tests/version-checks.sh` read the version from its new home. |
| Version | `ASTER_VERSION_STRING` (`src/common/common.h`) and the CMake project version move to `0.24.0-dev` / `0.24.0`; 21 hard version guards re-pinned and repointed; a byte-identical 393-row snapshot under `tests/baseline/v0.24.0-dev/` (elf/obj/so rows carry no version string; APK `Created-By` does, and no baseline row is an APK). |

## v0.23.82-dev — §6.3 linker/DWARF/ABI, and the project-mode DT_NEEDED fix

> **Status**: the §6.3 round of the audit report (linker/DWARF/ABI hardening, plus the audit-remediation batches it carries: F1–F6, E-01/E-02, the P1 batch, §6.2 P2, H-1–H-4, gate hardening and governance), the post-gate re-pins and `resources.arsc` alignment, `version-code`/`version-name` in `aster.proj`, the AsterUI submodule pointer to v2.10, and a `DT_NEEDED` derivation fix for project-mode APKs that the AsterUI migration caught. See `validations/VALIDATION-v0.23.82-dev.md`.

### What this version adds

| Area | Change |
| --- | --- |
| §6.3 linker | ELF-P2-1: `writeSharedObject` gains GOT slots for function addresses (`R_AARCH64_RELATIVE`); ELF-P2-2: `dynIndex` de-duplicated by name, both classifiers gain kind-conflict guards; ELF-P2-3: `buildSymbolTable` gains a TLS branch (`STT_TLS`); ELF-P2-4/S-11: `writeElfBytes` gains a `.rodata` alignment invariant; ELF-P2-5/S-01: `resolveRelocations` gains a bounds check at the loop top; S-10: DWARF short-form fields and exprloc wraparound fixed; S-04: `buildApk` gains an ELF64 `PT_LOAD` check; D-01 root fix: `emitIncomingBase` + `framePairX16`, a two-word `ADD`/`SUB` pair, bound 4095 → 8191. The suspected i64 live-temp `STR W` truncation was verified not to exist (`storeLocal`/`loadLocal` are dead code). |
| Audit remediation | F1/F2/F3: frontend recursion guards (`DepthGuard`, 256) on `parseType`/`unary`/`ifStatement`; F4/F5/F6: constant folding (float global initializers refused, unsigned Div/Mod/Shr, `u64` cast through `double`); E-01/E-02: local-array slot accounting fixed in host and bootstrap twin (length 1..1000, constant initializers); P1 batch: DWARF bounds, compact-frame spill rebase, bare-`ptr` parameter cap, project-name sanitization, doctor/cache `mkstemp`, `build-apk`/`verify-apk` write-out checks; gate hardening: `ci.sh` fail-closed verdicts, APK-gate skip guard, `CRITICAL` 27 → 35; governance: `SECURITY.md`, `CONTRIBUTING.md`, GitHub CI, issue/PR templates, Apache-2.0 `LICENSE` (copyright `inaniby`). |
| §6.2 P2 | Cache integrity (`.meta` stores `obj <sha256>`, fail-closed reuse), `writeObject`/`writeSharedObject`/`writeSharedObjectDyn` close checks, `aster.proj`/`.meta` de-duplication, `waitChildWithTimeout` with `--timeout` (default 60 s), `aster new` name/package decoupling (a project name may be Chinese; the APK package is derived). |
| H-1–H-4 | `configChanges` 0x490 → 0x1F90; `link-so` function-address classification (GLOB_DAT → RELATIVE); C-1 full-object initializers (synthetic 8-byte entry stub); C-2 `@embed` per-source isolation (basename + path-hash symbol prefix). |
| Re-pins | Five `.build-so` baseline rows re-pinned (`call-stmt`, `cb_table`, `fn_ret`, `fn_type`, `type_alias` — ELF-P2-1 fixed those builds, each verified by `dlopen` + `main()` matching its `build-elf`); `frame-slot-contract` follows the D-01 two-word encoding; `ci.sh` tolerates `tar` rc=1 (file changed as read) after the archive lists cleanly; `buildApk` aligns `resources.arsc`/`AndroidManifest` via extra fields (no raw gaps), `Verify` and `validate_apk.py` gain contiguity checks. |
| Project | `version-code` (1..2100000000) and `version-name` in `aster.proj` (defaults 1 / `"1.0"`); `aster build` passes both to `buildApk`; `doctor` reports the version for APK projects; pinned by `project-checks.sh` [13/19]. |
| DT_NEEDED | `linkSharedObjects` derives `DT_NEEDED` from imports through `ndkLibraryFor` — the same derivation `buildSoFromSource` already applies — so a project-mode APK `.so` no longer carries 0 `DT_NEEDED` while its PLT/GOT stubs reference `liblog`/`libandroid`/`libc`/`libm`; user `--needed` entries are preserved and de-duplicated. `link-so` is fixed by the same change. Pinned by a `project-checks.sh` [13/19] regression (a project-mode APK importing `__android_log_print` must validate). |
| Submodule | `stdlib/asterui` pointer `ceebcad` → `225bccf` (AsterUI v2.10: DEBUG overlay, delay API, variable-height virtual list + Badge). |
| Version | `ASTER_VERSION_STRING` and the CMake project version move to `0.23.82-dev` / `0.23.82`; 21 hard version guards re-pinned; a byte-identical 393-row snapshot under `tests/baseline/v0.23.82-dev/`. |
| Gate | `DEFAULT_SUITES` 152 → 153 (the mounted `../stdlib/asterui/tests/ui-checks.sh` added); `CRITICAL` 27 → 35. |
| Call result | A call's result may now itself be called when it carries a fn signature — `pick(0)(20)`, `getCb2()(41, 42)`, `arr[0](41)`, `(*p)(41)`, `h.onGet()(41)` and the two-level `getGetCb2()()(41, 42)` are accepted and checked (argument count and each argument, against the returned signature; the call answers the signature's return type, staged at that width). A result with no signature is still refused with the old wording (*"cannot call the result of this expression: assign it to a fn(...) variable or a fn(...) field first"*). The second order rides beside the first (`Function::returnReturnFuncSig`, Sema's `returnReturnFuncSigMap`, the cn signature records' `returnReturn*` slots); the signature is stamped on the call node by Sema and read by Codegen, which is what covers the dereference shape. Pinned by `tests/function-return-fn-checks.sh` (13 gcc-differential cases, 5 rejections, an 8-row coverage map, 6 mutants — the on-the-spot case is now differential, the mutation layer now damages Sema's new branch) and `tests/callback-table-checks.sh` (13 cases, 7 rejections, an 8-row map, 6 mutants); the callback-table suite stays red at its [2/8] source guard (pre-existing, unrelated to this round). The bootstrap twin is not synced this round, so the self-hosted compiler still refuses these programs. |
| Initializer return signature | An initializer (or store, or return) into a slot whose fn type itself returns a fn is now checked one order deeper: beside the call signature (S), the value's return signature (R) must match the slot's — `let g: fn(): Cb2 = getCb;` is refused when `getCb` returns Cb, and the live miscompile it hid (`g()(41, 42)` type-checked as Cb2 but ran `inc(41)`) is closed. The check lands at all twelve classic sites (`let` scalar and array broadcast, struct literal, local/global assignment, index/field/dereference assignment, `return`, global initializer) and the two cn sites (class-field initializer, static fn-array element), with the same wording family as the S-check beside it; a value with no known R stays unchecked. The data rides on `PointeeTrack::returnSig` (filled by `evalPointeeRhs`, merged by the same optimistic join as the signature, cleared by poison) and `StructField::returnReturnFuncSig` (classic parser third pending slot; cn lowering copies it from the method record beside the first order; the registry blob moves 3 → 4). `(*p)()` is refused at S through the same track slot (`[fv-derefcall]`). A `*p` read into an R slot through a `ptr<fn()>` chain, a variable/array-element call, and a cn class-field Deref initializer have no second-order slot and stay unchecked. Pinned by `tests/init-point-return-sig-checks.sh`. |
| Array-element fn signature | A wrong fn value can no longer be smuggled into an array element through the three store paths the array-level check never saw: a dereference through an element (`*arr[0] = inc2`, `let f: Cb = *arr[0]`), a cn instance-field array element (`本对象.回调们[0] = 加二`), and a decayed array (`p = arr; *p = inc2`). The element's own flow state is now tracked per constant subscript (`Binding::elemPointee`, `Sema::globalElemPointee`), filled by `IndexAssign` and broadcast initialization from `evalPointeeRhs`, merged at control-flow joins by the same optimistic rule as the pointee track, and cleared whole-table on a variable-subscript store; a `DerefAssign` through an element checks the element track first and the array's declared element signature when the track says nothing (a variable subscript stays unchecked when the array itself carries no signature). `evalPointeeRhs` now answers an array name by decay (`p = arr` points at a slot of the declared element signature, with the return slot beside it); `FieldAssign` checks an index into a fn-array field against the field's signature (classic stays dead code — `:3511` refuses fn array fields at declaration — only cn instance fields hit it, with the return slot now filled at both class-registration passes beside the static path's fill). Four live miscompiles close (`*arr[0] = inc2` etc. ran 141, should be 42). A variable subscript (`*arr[i] = inc2`), a cn class-field Deref initializer, and multi-dimensional arrays stay unchecked. Pinned by `tests/array-elem-fn-sig-checks.sh`. |
| JSON link (Stage 1 fix) | Any project that merges the standard library failed at link time with `undefined function symbol 'json_parse'`: Stage 1 put the `extern fn json_parse` declaration in `aster_std.ast` (KV's `kv_json_ok` calls it) while the project build only linked each TU's own object. The build now appends a separately compiled `json.o` to the link set whenever the link set contains the standard library (listed source, merged file import, or loaded package file), compiled with the `pkgBuildJsonObject` recipe (byte-identical to `build-cn-obj` and `pack`), cached in `build/.cache` by content hash with a `.meta` under the same version/flags/src/obj discipline as a TU, covered by the APK fingerprint and the daemon's dep sweep; a standard library without a neighbouring `json.ast` (the old 1728-line copy) is skipped silently and the old link error stands. `aster test` links the same object. Pinned by `tests/json-link-checks.sh`. |

## v0.23.79-dev — Link and project-config contract

> **Status**: closes the three audit defects that v0.23.78-dev deliberately left open — D-03 (`checkInitOrder` false refusal of an `extern fn` call across objects), D-04 (a parsed `page-size` project key silently discarded), D-05 (SysV `.so` `.tbss` `sh_offset != sh_addr` and hard-coded `PT_TLS p_align=16`). Six source edits, a new 9-layer resident suite in `DEFAULT_SUITES` and `CRITICAL` (152 suites), and a byte-identical 393-row snapshot. See `validations/VALIDATION-v0.23.79-dev.md`.

### What this version adds

| Area | Change |
| --- | --- |
| D-03 | `initRefs` skips a relocation target that is a function symbol (`.info & 0xf == STT_FUNC`) and, independently, a `CALL26`/`JUMP26` relocation type; both linkers' `checkInitOrder` mirrors the same filter, so a plain `extern fn` call no longer trips a false "initializers must run in link order" error. A genuine cross-object data read is still refused (A-21 kept). |
| D-04 | `parseProjectFile` records an explicit `page-size` into `spec.pageSize`; `filePage` becomes `cliPageSet ? ps : (spec.pageSize ? spec.pageSize : ps)`, so the project key reaches `pageSize` for all four writers and the `PT_LOAD` alignment. An out-of-range value is still refused by `pageSizeOr`. |
| D-05 | `layoutObject` derives `L.tlsAlign` from the declared `@align` of each TLS global; `writeSharedObject` maps `.tbss` at `sh_offset == sh_addr` and forwards `tlsAlign` to `PT_TLS p_align`; the static and `build-so` paths' headers now read `tdataAlign`/`tbssAlign` back from the section table, so every writer agrees. A 9-value TLS spectrum (16..16384) is covered. |
| Version | `ASTER_VERSION_STRING` and the CMake project version move to `0.23.79-dev` / `0.23.79`; 21 hard version guards re-pinned; a byte-identical 393-row snapshot under `tests/baseline/v0.23.79-dev/`. |
| Gate | `tests/link-project-contract-checks.sh`, a 9-layer resident suite registered in `DEFAULT_SUITES` **and** `CRITICAL` (151 → 152 suites). Source guards pin the two `initRefs` filters, the `filePage` derivation, the `L.tlsAlign` derivation, the `.tbss` identity map, and the `PT_TLS` alignment; a pure-Python ELF reader checks `.tbss off==addr` and the TLS section/program alignment across the 9-value spectrum and both writers; the behavioural matrix covers the D-03 order matrix, the D-04 project matrix (exe/apk/test, project vs CLI priority), and the D-05 writer matrix; GNU `ld` is the third-party witness; 34 invariants (floor 30); 6/6 mutations caught; all 393 frozen rows reproduced. |

## v0.23.78-dev — The audit repairs get a resident gate

> **Status**: the three defects an external review reproduced (D-01, D-02, D-09 of `audits/AUDIT-v0.23.77-dev.md` §3) were fixed upstream in three commits on the `v0.23.77-dev` line — `e9bb50d` (bootstrap `char`), `f6dc30a` (the three repairs), `a235ed2` (the touch-example comment). This round **changes no compiler behaviour**; it promotes those repairs to a numbered release and gives them the gate they lacked. See `validations/VALIDATION-v0.23.78-dev.md`.

### What this version adds

| Area | Change |
| --- | --- |
| Version | `ASTER_VERSION_STRING` and the CMake project version move to `0.23.78-dev` / `0.23.78`; 19 hard version guards re-pinned; a byte-identical 393-row snapshot under `tests/baseline/v0.23.78-dev/`. |
| Gate | `tests/frame-slot-contract-checks.sh`, a 9-layer resident suite registered in `DEFAULT_SUITES` **and** `CRITICAL` (151 suites). Source guards pin the two `if(want<=4095u)` bounds, the unscaled `f64` immediate and `seenDot`/`seenExp`; a pure-Python ELF `.text` reader rejects any overflowing `ADD X16,SP,#imm`; the behavioural matrix covers eight compact frame sizes, `f64` slots 0/1/7/128 with a caller-stack sentinel, the nine-FP-argument path, and the D-09 refusal/acceptance controls; a C oracle runs through `$HOSTCC` / `$RUNNER`; every writer and link; 59 invariants (floor 55); 6/6 mutations caught; all 393 frozen rows reproduced. |
| D-02 consequence | A high-slot `f64` store used to land at `[sp,#8192]` — outside the 8 KiB frame, in the caller's stack. A caller sentinel returned 20 before and 0 after; it is now a resident assertion. |
| D-01 strategy | The upstream fallback is kept: a compact frame whose size would exceed the 12-bit `ADD` immediate stays at the default 8192 frame. No two-word `ADD` split is reintroduced, so neither the non-compact byte stream nor the small-frame compact byte stream moves. |

### Zero drift

No shipped example uses `--compact-frames`, and none uses `f64`/`f32`, so the frozen 393-row snapshot needed no re-recording. `cmp -s` against `v0.23.77-dev` is byte-identical, and the new suite reproduces all 393 rows against this build.

### Still open

D-03 (`checkInitOrder`), D-04 (dead `page-size`), D-05 (SysV `.tbss`), the three lower-severity observations and all eight gate meta-findings (G-01 … G-08) keep their queued themes in `audits/AUDIT-v0.23.77-dev.md` §7. The frozen snapshot still has no row exercising `--compact-frames` or `f64`; the resident suite is the nail, which is a deliberate trade-off rather than a claim that the baseline now covers them.

## v0.23.77-dev — The audit round ships: sixteen defects, Termux CI, and a new snapshot

> **Fourth full source audit (this checkout, `HEAD 6e7a148`)** — see `audits/AUDIT-v0.23.77-dev.md` and `tests/audit-evidence/v0.23.77-dev/`. A pure audit round on the fully green 150-suite gate: six confirmed defects (D-01/D-02 P0: compact-frame `ADD` immediate overflow and an eightfold f64 slot scale; D-03 P1: `checkInitOrder` confuses a `CALL26` helper with a cross-object global read; D-04 P1: `aster.proj`'s `page-size` is parsed, validated and discarded; D-05 P2: the SysV `.so` writer's `.tbss` offset/`p_align` split; D-09 P2: the lexer silently truncates `1e2e3` and `1.5.2` although gcc rejects both), three lower-severity reproductions, and eight gate meta-findings including the new G-08 (the 17 new suites are all outside `CRITICAL`). No compiler behaviour, gate, or frozen snapshot row was changed; fixes are routed one theme per version in the report's §7.

The release that carries the audit round (A-01 … A-16). It is a version bump and
a process step, not a new feature round: `src/aster.cpp` is the audited compiler,
`ASTER_VERSION_STRING` and the CMake project version move together, and this
version owns its own frozen snapshot under `tests/baseline/v0.23.77-dev/`.

### What changed in the product

| Id | Defect | Repair |
| --- | --- | --- |
| A-01 | An unsuffixed literal past `2^63-1` kept the `I32` type, so `18446744073709551615 > 0` compared as a negative value. | Such a literal types as `u64`, as C types a decimal constant too large for `long long`. |
| A-06 | `constExceedsI32` ignored the `u` suffix, forcing u32 arithmetic to 64 bits (`4294967295u * 2u` = 8589934590). | The suffix wins: a `u` literal stays 32-bit. |
| A-06b | Constant initializers folded in i64, so `let q: u32 = 4294967295u + 1u;` was refused although the emitted ADD stores 0. | `foldAtExprType` folds at the expression's type, gated on the consumer's width, in all eight places a constant lands in a slot. |
| A-08 | A `switch` case label folded in i64, so a u32 label was refused. | The same fold rule for labels. |
| A-09 | `DW_AT_stmt_list` used `DW_FORM_data4` in a DWARF4 unit; LLVM rejects the unit. | `DW_FORM_sec_offset`. |
| A-10 | A type DIE could be emitted inside another DIE's attribute stream, corrupting the unit. | References are resolved before the DIE header is written. |
| A-11 | Every operator asked `exprType` for both operands twice, so a chain of n operators cost 2^n type computations (20 terms = 200 ms, 30 terms never finished). | `exprType` is memoised; 1000-term chains compile instantly. |
| A-12 | A multi-object `-g` link left every unit pointing at the first unit's line program. | The link rebases each unit's `DW_AT_stmt_list` to its own line blob. |
| A-13 | The link kept the first input's `.debug_abbrev` without comparing the rest, silently corrupting stale objects. | A differing table is refused with "rebuild every -g input with the same compiler". |
| A-14 | `build-apk --abi` never looked at the library's `e_machine`, producing APKs no device would install. | The ABI is checked against the ELF header; a mismatch writes nothing. |
| A-15 | Diagnostics inside an included file named the including file and dropped the source-line echo. | The include parser hands the reporter the file it is really about. |
| A-16 | Every shared object declared a `VERNEED` for `libc.so.6` it did not depend on; bionic refuses to load such a library, and a repeated `--needed` duplicated `DT_NEEDED`. | `DT_VERNEED` is registered only when `libc.so.6` is a real dependency; `--needed` collapses duplicates. |
| A-17 | Each input's `.tdata` was aligned to its own boundary when the TLS block was merged, but `.tbss` was simply concatenated: linking a 4-byte thread-local before an 8-byte one put the `u64` at TPREL offset 4 — readable with LDR, a fault for LDAXR/STLXR, and not the alignment the ABI promises. The bug was invisible in the other link order. | Both linkers advance the merged `.tbss` to each input's own alignment before placing its symbols, exactly as `.tdata` already did. Both orders now give 8-aligned offsets, and `tls-checks.sh` pins the rule for both orders. |
| A-21 | Run-time global initializers are chained in link order, so an initializer that reads a global another object initializes sees the linker's zero when that object comes later — silently. `link-obj B.o A.o` returned a null-derived value where `A.o B.o` returned the right one. | Both linkers check the initializer's own code range for references to symbols another init-bearing input defines, and refuse the inverted order with both file names and the symbol. Reading another object's global from `main` is unaffected. |
| A-22 | The initializer chain is entered by the `bl __aster_init` in the *entry object's* main prologue, so an object whose initializer lives elsewhere never ran: its runtime-initialized globals stayed zero, silently. | The link is refused with "it defines _start, but the run-time global initializers live in …; put one there, or build a single object that holds both". A trampoline before `_start` would collide with the TLS setup the prologue performs and move every executable's byte, so the link says what is wrong instead of shipping zeros. |

A-02, A-04 and A-07 were documentation corrections, A-03 was retracted after
re-checking both CLI paths, and A-05 is the formatting fix that had been
breaking this project's own `-Werror` build.

### Added

* **One command compiles several sources.** `build-elf`, `build-pie` and
  `build-so` take one or more inputs — `aster build-elf main.ast defs.ast -o
  demo` — and accept prebuilt `.o` files alongside sources, so
  `build-elf main.ast defs.o -o demo` never recompiles what did not change.
  Each source is compiled to a private temporary object next to the output and
  removed afterwards; the inputs reach the linker in argument order, which is
  also the order run-time initializers run in. `build-obj` still compiles
  exactly one file. Single-source invocations go through the historical path
  unchanged: the v0.23.77-dev snapshot reproduces 393/393 rows, and
  `tests/linker-checks.sh` pins the new shape (elf, pie, `.so`, mixed with a
  prebuilt object, the `build-obj` refusal, and no leftover temporaries).
* **Projects** — `aster new [--apk] <dir>` scaffolds `aster.proj` plus `src/`;
  `aster add` appends a source; `aster build` compiles the listed sources into
  `build/<directory>` (a program) or `build/<directory>.apk` (a signed
  NativeActivity APK, when the project says `kind apk` with a `package`), with an
  object cache under `build/.cache/`; and `aster run` builds and executes a
  program, forwarding `-- args` and returning its exit code. Cache entries
  are keyed by compiler version, flags and source path, and validated against
  the content hash of the source plus every input the compilation read (each
  `include` file and each `@embed` asset). Content, not mtime: a fresh checkout
  or a rewritten-identical file does not rebuild; an edited asset does, and only
  the object that embeds it. `--no-cache` bypasses the cache, and `aster deps`
  prints the same inputs as make rules for external build tools — naming every
  source of the project when given none. The existing
  writers are untouched — the v0.23.77-dev snapshot still reproduces 393/393
  rows — and `tests/project-checks.sh` covers scaffolding, reuse, both kinds of
  invalidation, `deps`, `--no-cache`, the error paths and a mutation that proves
  the meta validation is load-bearing.
  The project file also carries the APK signing configuration — `sign-mode
  debug|release`, `keystore`, `cert`, `key-bits` — with the same fail-closed
  rules as the command-line options, and `test` lines give the project a test
  suite: `aster test` links each test against the non-entry sources, runs it,
  and reports pass/fail by exit code, with an optional substring filter and the
  same object cache. APK projects refuse `test` (they are shared objects).
* **`aster doctor`** checks the environment before anything is built: the
  compiler and host descriptions (word size, endianness, and whether this host
  runs AArch64 output or needs qemu), the page size and the `--page-size` it
  implies, `pm` on Android, a writable scratch directory, the optional tools the
  suites use (`cc`, `python3`, `openssl`, `readelf`, `objdump`,
  `llvm-dwarfdump` — warnings, not failures), and, inside a project, its kind,
  sources, entry source, tests, signing configuration and free space. It exits 1
  on any failure, and `--strict` turns warnings into failures too.

* **`do { … } while (cond);`** — the test-last loop. The body runs once, then
  the condition decides; `continue` jumps to the condition (not to the body),
  `break` leaves the loop, and the statement may be labeled like `while`/`for`.
  `do` becomes the 33rd reserved word; the token generator was regenerated
  (83 → 84 kinds) and its `--check` gate stays green.
* **`main(argc: i32, argv: ptr[, envp: ptr])`** — the entry may take the
  kernel's arguments. The AArch64 static-image contract puts `argc` at `[sp]`
  and `argv` at `[sp+8]` (x0/x1 are unspecified at process entry; they are set
  only when a dynamic loader hands over), so the entry prologue reads the three
  values from the initial stack — the frame is a documented 8 KiB, so the
  initial SP is `sp + 8192` — before storing them like any other parameters.
  `argv` is a plain `ptr` (nested `ptr<…>` is not a type), so an argument
  string is `ptr(load_i64(argv + i * 8))`. Anything else is refused with
  "main must take no parameters, or (argc: i32, argv: ptr[, envp: ptr])".
  No existing program moved a byte: the v0.23.77-dev snapshot reproduces
  393/393 rows. `tests/lang-completion-checks.sh` (nine layers) covers the loop
  semantics, labeled continue, the refusals, both entry forms with real
  arguments, the generator's agreement, and a mutation that points `continue`
  at the body — which the suite must catch.

* **Standard library, second slice** — `stdlib/aster_std.ast` grows from 13 to
  27 routines with no compiler change: `memmove` (overlap-safe, choosing the
  backward copy from the addresses), `strncmp`/`strchr`/`strstr`/`strcat`,
  `atoi`, `is_digit`/`is_space`/`is_alpha`, the fixed-arity formatters
  `fmt_i32`/`fmt_hex` (returning the byte count — there is no variadic call),
  `sort_i32`, and a 64 KiB `mmap` bump allocator (`malloc`/`free`). The C twin
  `tests/aster-std2-twin.c` prints the same eleven lines as the demo, and the
  edge fixture pins the misses, clamps, INT32_MIN, overlapping copies and
  allocator exhaustion; `tests/stdlib2-checks.sh` (nine layers) also proves the
  library object still imports nothing and that a mutant with memmove's
  backward path removed is caught.

* **`--compact-frames`** — the frame is sized per function: with the flag, a
  function that neither calls nor copies or returns an aggregate allocates only
  its locals plus the saved return address (16-byte aligned), so a leaf accessor
  drops from 8192 bytes to as little as 16; everything else keeps the historical
  8 KiB layout, whose call-argument scratch (4160…8000) and compiler tail
  (8024…8184) still live there. The frame move becomes a two-instruction
  SUB/ADD pair (imm12 tops out at 4095), the saved `x30` moves to `frame-8`,
  the incoming stack-argument base is patched to the frame, and `-g`'s FDEs
  report each function's own `DW_CFA_def_cfa_offset` (advancing two
  instructions). The default is off, so the snapshot reproduces 393/393 rows;
  `tests/frame-size-checks.sh` (nine layers) pins the default shape, the compact
  leaf shape, the 8 KiB rule for callers, twelve examples' exit-status equality,
  stack arguments, the CFA list, `main(argc, argv)` and a mutation that drops
  the guard.
  Milestone 2 moves the call/syscall argument grid as well: for a function
  without aggregate scratch it moves from the historical 4160 down to just
  above the locals, with every instruction that embeds a grid offset adjusted
  once the frame is known (a site that cannot be adjusted falls back to the
  8 KiB layout). A recursive counter is now 32 bytes and depth 20000 runs,
  where the 8 KiB layout overflows the stack; functions that need the
  aggregate tail (struct arguments, returns or copies) keep 8 KiB.

* **`f64`, the first slice** — an IEEE-754 double with fractional literals
  (`1.5`), `+ - * /`, unary `-`, the six relations (as a branch and as a bool),
  conversions `f64(x)`/`i32(x)`/`i64(x)` that truncate toward zero, and storage
  in locals, struct fields and array elements through the FP register bank
  (`LDR D`/`STR D`). There is no implicit conversion: an f64 and an integer
  never mix without a cast, and `%`, the shifts and the bitwise operators answer
  a diagnostic. Parameters, returns, global initializers and `f32` are refused
  with a message that names the ABI slice, so nothing is marshalled wrongly
  while the `d0`-`d15` calling convention is still to come.
  `tests/float-checks.sh` (seven layers) pins the arithmetic, the relations,
  the conversions, the storage and six refusals; the snapshot still reproduces
  393/393 rows, because no shipped program uses a double.
  **The FP calling convention** (same release): an f64 parameter rides in
  `d0`-`d7`, allocated independently of `x0`-`x7` (AAPCS64's two banks), with
  the ninth and later doubles on the stack in the outgoing area; an f64 result
  comes back in `d0`. Mixed integer/FP calls, a function returning an f64, and
  an f64 operation that calls on both sides (up to four nested levels, parked
  in the frame gap) are supported. Global initializers fold
  through a float constant folder (a literal, a cast of a constant, or
  `+ - * /` on them): `let g: f64 = 1.5;`, `let g: f64 = 0.1 + 0.2;` and
  `let t: f64[4] = 0.5;` produce .data (or .bss for an all-zero pattern, repeated
  once per element); a non-constant initializer is refused as it is for an
  integer global. `f32` and printing remain deferred.

* **`f32`, the four-byte single** — the same machinery one width down: a
  `f32` type (`f32(x)`/`f64(x)` conversions, one rounding at the narrowing),
  arithmetic and the six relations on the S registers, unary negation, storage
  in slots/fields/elements, parameters in the same `d0`-`d7` bank and an f32
  result in `s0`, plus a folding f32 global. Mixing f32 with f64 or with an
  integer needs an explicit cast, exactly as f64 does.
  `tests/float-checks.sh` grows an f32 layer (arithmetic, relations, four
  conversions, a parameter, a global, an array and a struct) and three mixing
  refusals.

* **Printing a double** — `stdlib/aster_std.ast` grows `fmt_f64(buf, v,
  digits)` and `fmt_f32`, fixed-arity writers in the shape the integer
  formatters already use: `digits` is clamped to 0..9, the value is rounded
  half-up on its binary value, the fraction is zero-padded, a carry out of it
  reaches the integer part, and `nan`/`inf` are spelled as a C printf spells
  them. The library is 29 routines and still imports nothing;
  `tests/stdlib3-checks.sh` (eight layers) pins the demo's thirteen lines, diffs
  them against printf's `%.*f` byte for byte, covers the clamps, whole values,
  negative zero, `-inf`, an exactly representable single, the rounding rule on a
  tie and just below it, and a mutant whose fraction is no longer padded.
  **A compiler bug fell out of writing it:** an f64 argument was copied to the
  outgoing stack area as well as loaded into its `d` register — the stack loop
  only asked whether the argument had an *integer* register — so a call with no
  stack arguments wrote the caller's frame (observable as a clobbered local
  right after the call). The loop now skips an argument that took an FP
  register, and `tests/float-checks.sh`'s FP layer covers the shape.

* **A differential harness** — `tests/difftest/gen.ast` emits the *same* program
  in Aster and in C syntax from one traversal (differing only in the tokens the
  two languages spell differently), and `tests/difftest-checks.sh` compiles and
  runs both and compares output and exit status over 24 seeds in each of three
  families: u32 expressions (wrapping arithmetic, shifts, bitwise, division and
  remainder), i64 expressions, and call shapes (nine scalars so the ninth is a
  stack argument, a 12-byte aggregate in registers, a 24-byte aggregate in
  memory). The suite's last layer builds a compiler with `^` mutated to `|` and
  requires the harness to catch it, so a green run is evidence rather than the
  absence of a test. Writing the generator surfaced one more real defect: the
  generated declarations are the only place the two languages' syntax differs,
  which is exactly the property the comparison needs.
* **Documentation calibration** — `ROADMAP.md` and `FEATURE_STATUS.md` are
  stamped v0.23.77-dev; the roadmap no longer claims a build system is
  "deliberately not planned" (it shipped this release as
  `aster new/add/build/run/test/deps/doctor` — what stays out is fetching and
  version solving), and `FEATURE_STATUS.md` gained a section listing this
  release's additions plus the one **known gap**: `static` locals.

* **`static` locals** — `static let n: T = e;` in a function body gives a
  binding whose storage is a global and whose name stays private to the
  function. The declaration is parsed by the *global* path after the parser
  rewrites the name to a unique mangled symbol, so every rule a global has —
  any type, a constant initializer folded into `.data`/`.bss`, an array, a
  struct, an `f64` fold — applies unchanged, and the function's frame does not
  grow. Sema rebinds the source name and renames every reference (the indexed
  read's name field included) so Codegen only ever sees the mangled global; the
  two statement forms that take a name (assignment and indexed assignment)
  resolve it through an alias. An initializer that needs code runs **once at
  program start**, before `main`, exactly as a global's does. `static` is a
  context keyword, so the reserved-word count stays 33.
  `tests/static-checks.sh` (nine layers) covers a counter, two functions'
  independent copies, shadowing a file-scope global, `u8`/`i64`/`f64`/an array
  element/the address of one, once-only initialization, the symbol in
  `.data`/`.bss`, two refusals, and a mutation that drops the sequence number
  from the mangled name.

* **Exponent-form float literals** — `1e9`, `1.5e-3`, `2E+2`, `2.5e0`. The
  lexer takes an exponent only when it really is one (e/E, an optional sign, at
  least one digit), so a letter that merely follows a number is still the next
  token; a malformed `1e` or `1.5e+` is now reported as a malformed exponent at
  the literal instead of surfacing as `expected ';'` two tokens later, and a hex
  or binary literal keeps its `e`/`E` digits (`0x1e9` is still 489). An integer
  suffix on a floating literal is refused by name. `tests/float-literal-checks.sh`
  (eight layers) pins the four shapes, equality with the long spelling, the
  integer spellings, three refusals, a folded global (1500 lands in `.data` as
  `0x4097700000000000`) and a mutation that drops the sign.

* **The basic library** — `stdlib/aster_std.ast` grows from 29 to **60
  routines**, still one object that imports nothing: file helpers (`fd_open`,
  `fd_read`, `fd_write`, `fd_close`, `write_all`, `file_size`, `slurp`,
  `slurp_bytes`), a **growable arena** (`alloc`/`ralloc` — when the current
  mapping fills, another is mapped and nothing is returned to the kernel, so a
  pointer stays valid; `malloc`/`free` keep their frozen 64 KiB contract), a
  **byte buffer** (`struct Buf` + eight operations) and **two vectors**
  (`struct Vec32`, `struct VecPtr`), plus `eputs`/`panic` for diagnostics.
  Consumers take the declarations — the struct types included — through
  `include` and the bodies through `link-obj`; `tests/stdlib-io-checks.sh`
  (nine layers) runs a demo against a POSIX C twin byte for byte, and pins the
  files round trip, the arena past its first chunk, the include path and a
  mutation.
  **Two defects fell out of building it.** `include` of any file that declares
  an *array* global crashed the compiler: `mergeIncluded` copied a declaration's
  name and type but not its per-dimension lengths, and the first reader of
  `dims[0]` ran off the end — the merge now carries `dims`, `isConst`,
  `isString` and a fn-pointer's signature. And a *library* object cannot carry a
  string literal: literals become `__aster_string_<n>` symbols with a per-file
  counter, so two objects that each have one collide at link time; fixing that
  properly (local symbols or content-derived names) re-records the frozen byte
  baseline, so it is recorded as audit A-25 and the library assembles its one
  message from bytes.

* **The basic library, second slice** — 60 → **71 routines**: `fmt_i64`
  (decimal, `INT64_MIN` through u64 arithmetic because its magnitude does not
  fit an i64), `fmt_hex64` (sixteen digits), `strtoi(s, base, out)` (base 2–36
  or 0 for `0x`/`0b`/decimal auto-detect, sign and leading spaces, the bytes
  consumed as the answer, -1 when there is no digit), `atof(s, out)` (digits,
  fraction and exponent, the double written through a `ptr<f64>` because the
  language has no bit-reinterpretation), and the string helpers `streq`,
  `starts_with`, `ends_with`, `trim` (in place), `next_line` (in place, CRLF
  aware) and `str_dup` (in the arena). `tests/stdlib-str-checks.sh` (eight
  layers) diffs a demo against a `strtoll`/`strtod`/`snprintf` twin byte for
  byte, then pins the parser edges (prefixes, signs, out-of-range bases,
  `INT64_MAX`, `.5`, `1.`, `1e2`, `-0.5`), the iterator's boundaries, the
  baseline and a mutation.

* **The basic library, third slice** — 71 → **87 routines**: a `struct Map`
  (string keys to pointer values, open addressing over a power-of-two table of
  16-byte slots, growing by rehashing past a half load; the map never copies a
  key) and a width-generic sort — `sort_bytes(base, count, width, cmp)` with C's
  `qsort` comparator contract as a function pointer, capped at 256-byte elements,
  with typed wrappers `sort_i32`/`sort_i64`/`sort_u8`/`sort_str`. `sort_i32`
  keeps its name and contract and is now a wrapper over the general form.
  `tests/stdlib-map-checks.sh` (eight layers) diffs a demo against a C twin with
  its own table and C's `qsort` byte for byte, then covers 502 entries across six
  rehashes with every key findable, the degenerate sort sizes, a refused width,
  a reverse input with a duplicate, and a comparator-direction mutation.
  Writing it surfaced a rule worth stating: **the address of an extern function
  cannot be taken**, so a consumer supplies its own comparator rather than the
  library's.

* **The subset-safe core, and a stage defect it found** — `stdlib/aster_core.ast`:
  18 of the library's routines (memory, strings, `atoi`, the character classes,
  `reverse_digits`, `utoa`/`itoa`/`utohex`) that a *self-hosted* compiler can
  actually compile — no `struct`, no `f64`, no `ptr<S>`, no local arrays, no
  pointer-to-integer casts, no globals — as byte-identical copies of the
  library's. `tests/library-core-checks.sh` asserts the extraction is verbatim,
  links a host-built consumer against it, and then builds the *same* consumer
  with the self-hosted stage (core bodies prepended, `extern fn` lines stripped
  because the stage has no linker): the stage accepts it, which is the proof the
  core really is inside the bootstrap's subset. That last layer found **A-26** —
  the stage's image prints `13|-42|8|9|11` where the host prints `13|-42|8|9|101`,
  a zero digit lost in `utoa` — and pins the difference so it stays visible until
  the stage is fixed.

* **The bootstrap stage carries the library core** — the last piece of "let the
  bootstrap use the library". A standalone ET_EXEC cannot reference an external
  symbol (CODEGEN-SPEC §10 C9), so the stage can never *link* `std.o`; M4 had
  therefore inlined the helpers. They are now a **generated region** of
  `bootstrap/aster.ast`, owned by `bootstrap/gen_core_region.py` and copied from
  `stdlib/aster_core.ast` — the same marker pattern as the token and node
  tables, so there is one source of truth and a drift between the host's `std.o`
  and the stage's own copy fails the generator instead of forking silently. The
  stage's seven hand-written copies (`is_space`, `is_digit`, `is_alpha`,
  `reverse_digits`, `utoa`, `itoa`, `memcmp`) are gone; `is_alnum`/`is_xdigit`
  stay (the core has no such pair) and now call the library's. `is_alpha` became
  C's `isalpha` — no `_` — which is what the stage's scanner already assumed
  (`is_alpha(c) || c == 95`), so the lexer's behaviour is untouched.
  Verified: `codegen-checks.sh` passes in full (twin and stage still agree on
  the corpus; 7/7 mutation probes diverge), `bootstrap-loop-checks.sh` passes
  (the stage compiles its own core-carrying source and runs the result), and the
  library suites are green with the `is_alpha` change.

* **`do-while` moves into the bootstrap subset** — the first control shape the
  stage gained after the ones it was born with. `bootstrap/aster.ast` parses
  `do { … } while (cond);` (children `[body, cond]`, the host's field order),
  checks the condition in the M3c pass, and lowers it with three labels —
  `lbody`, `ltest` (the `continue` target), `lexit` — so a `continue` re-tests
  instead of restarting the body. `tests/codegen-twin.c` implements the same
  three pieces with the same label order, `gen_parser_names.py` grows the
  `S_*` set to ten (`S_DoWhile` = 77), and the new corpus fixture
  `tests/codegen-fixtures/dowhile.ast` pins the three behaviours (a body that
  runs once against a false condition, the trailing `;`, `continue` re-testing):
  the stage and the twin agree byte for byte, and both images print `18`.

* **Labeled loops move into the bootstrap subset** — `name: while (...) { }`,
  `name: do { … } while (...);`, and `break name` / `continue name` that reach an
  *outer* loop from within an inner one. The stage resolves a name at parse time,
  innermost-first (`lname[]`), so a missing label is a parse error rather than a
  run-time goto, and the code generator carries a parallel `lp_name[]` beside
  `lp_exit`/`lp_cont` so a labeled jump emits the branch to *that* loop's target.
  One trap, recorded: two writings of the same name are two different tokens, so
  the resolution compares token *text* (`name_eq`), not indices — the first cut
  compared indices and refused `break outer` outright. The twin carries the same
  pieces with the same order (a new `lab` field on its node), the new corpus
  fixture `tests/codegen-fixtures/labeled.ast` exercises an inner `continue
  outer` and a `break outer` through two loops, and the stage and the twin emit
  byte-identical ELFs for it; both images print `33`.

* **`static let` moves into the bootstrap subset** — the third shape, and the
  last one smaller than `switch`. At statement position `static let name: T =
  init;` registers a **file-scope** global (the declaration joins the program's
  item list, so its initializer runs before `main` like any other global's) and
  leaves an `S_Nop` (78) where the statement stood; `gen_stmt` emits nothing for
  it. The stage keeps the name as written, so at most one function may own a
  given static name — the host's per-declaration mangling is what lets two
  functions each have a `static let x`, and that refinement stays host-only.
  The twin carries the same pieces (`prog_node`, the `S_Nop` arms), the new
  corpus fixture `tests/codegen-fixtures/static_let.ast` counts three calls
  through one counter, and the stage and the twin emit byte-identical ELFs for
  it; both images print `3`.

* **`switch` moves into the bootstrap subset — and with it the two-part
  milestone closes.** The stage parses `switch (subject) { case V: … default: … }`
  (a `Case` structural kind at 133, appended after the host-shaped five so the
  frozen numbering does not move; a value case holds `[value, body]`, a default
  is a Case with `count` 1 and only a body), checks it (i32 subject, case values
  that fold, fit and differ) and lowers it to a comparison chain — subject into
  one temporary that stays live across the bodies, then per case
  `MOVZ/MOVK; CMP; B.NE skip; body; B end; skip:`, the default last. Pascal rule:
  no fallthrough. The twin carries the same pieces — including the one thing that
  caught the port out: an expression's type lives in the twin's `ety[]`, not in
  `nodes[].ty`, so the subject check has to read `ety[sub]` — and the new corpus
  fixture `tests/codegen-fixtures/switch.ast` (a `default` in the middle, a case
  after it, a subject with a side effect) makes the stage and the twin emit
  byte-identical ELFs; both images print `0121`. With `do-while`, labeled jumps
  and `static let` already in, the bootstrap's control-flow subset now matches
  the host's.

* **`map_del`** — the map can now give a key back. 87 → **90 routines**: a deleted
  slot becomes a *tombstone* (`ptr(1)`, which no key can be) rather than an empty
  one, because a probe run that passed through it has to keep going;
  `map_find` is the read-only probe (stops at the first empty slot), `map_slot`
  prefers the first tombstone on its run so a re-put reuses it, and
  `map_put`'s "new" answer distinguishes a tombstone from a live key.
  `tests/stdlib-map-checks.sh` [5/8] covers delete/re-delete/re-put with 500
  neighbours still findable, and the suites' shape assertions moved to 90.

* **A-25 fixed: a string blob is private to its object.** The compiler names a
  literal's bytes `__aster_string_<n>` with a per-file counter, so two objects
  that each embed one both define `__aster_string_0` — and the ET_EXEC linker's
  duplicate check refused the link (`duplicate global symbol '__aster_string_0'
  across input objects`) while the `.so` linker had been remapping those names
  per input for releases. The fix teaches `linkObjects` the same remap the `.so`
  path already had: each input's `__aster_string_*` (and its
  `__aster_gat___aster_string_*` anchor) gains `_obj<input>_` before the
  definitions map or the duplicate check sees it, and the relocation symbols go
  through the same function. No object file changes, so no product changes —
  the frozen baseline stays at 393 rows byte for byte, and the row reproduction
  in `tests/string-symbol-checks.sh` [4/4] proves it. That new suite also pins
  both halves: two objects with literals link into one image that prints both,
  and the `.so` path still `dlopen`s and finds its literal.

* **`for` moves into the bootstrap subset** — the last loop shape, and the one
  that cannot be desugared: `for (init; cond; step) body` lowers with four
  parts (`init` block, `lcond`, the body, `lstep`, back to `lcond`, `lexit`) so a
  `continue` lands on the **step**, which a plain `while` desugaring would get
  wrong. One statement per clause (the init may be empty, the condition is
  required) and the step's `;` is stood in for by the closing `)`, a flag the
  parser sets while it parses that clause; `S_For` (72) joins the subset so the
  dump and the code generator both know it. The twin mirrors the four parts with
  the same label order, and the new corpus fixture
  `tests/codegen-fixtures/for.ast` — a `continue` that must still advance, an
  empty init, and a `for` nested in a `while` — makes the stage and the twin emit
  byte-identical ELFs; both images print `434`.

* **`++`/`--` move into the bootstrap subset — and the subset's gap closes.**
  Statement position only (`x++;`, `++x;`, and the two `--` spellings), and its
  own node: `IncDec` (134), a stage-only structural kind whose `tok` is the
  variable and whose `count` is +1 or -1. That shape is forced, not chosen — the
  stage cannot fabricate the literal `1` a desugaring to `x = x + 1` would need,
  because a node's value comes from a token's text. The lowering is load,
  `ADD/SUB #1`, store, at the variable's width (locals inline on the frame,
  globals through `ADRP/ADD` first). In a `for` step the clause's `)` stands in
  for the `;`, exactly as it does for `let` and assignment. As an *expression*
  (`a[i++]`) the operator stays outside the subset, which is documented as the
  boundary. The new corpus fixture `tests/codegen-fixtures/incdec.ast` covers
  both spellings on a local and a global and `i++` in a `for` step; the stage and
  the twin emit byte-identical ELFs for it and both images print `513`.

* **`fmt_i32_w`** — 90 → **91 routines**: decimal right-aligned in a field of
  `width` columns, space padded, answering the bytes written. A value wider than
  the field is written in full (the width is a minimum, like C's `%*d` with a
  positive width), and a negative value keeps its sign inside the padding.
  `tests/stdlib-str-checks.sh` [5/8] covers `7` in 3, `-12` in 4 and the
  over-wide case; the suites' shape assertions moved to 91.

* **A misspelt callee gets a hint** — `call to undeclared function: prnt` now
  reads `... (did you mean 'print'?)`. The diagnostic keeps its exact prefix, so
  every older grep still matches, and nothing is appended when nothing is close
  (`missing` is unchanged) — a two-edit Levenshtein match over the declared
  functions, or a unique prefix. Applied at both throw sites (the semantic pass
  and the code generator, which hold the arity maps under different names).
  `tests/error-checks.sh` grew three cases: a typo (`prnt` → `print`), a unique
  prefix (`parse` → `parse_thing`), and the negative — a name nothing is close
  to gets no hint.

  The same hint now covers an unknown **variable**: the candidates are the
  bindings of every scope live at that point plus the declared functions, so
  `cuonter` answers `(did you mean 'counter'?)` while `zzzz` stays silent. Two
  new `tests/error-checks.sh` cases (one positive, one negative) pin it, and the
  helper was split into a candidate-vector form (`nearestFrom`) that both
  diagnostics share.

* **The hint covers a misspelt field too** — `struct 'P' has no field named
  'btea' (did you mean 'beta'?)`, with that struct's own field names as the
  candidates. The accept rule was also tightened while it was being shared: an
  edit distance of at most two, and **strictly less than the shorter of the two
  names**, so a one-character field is never suggested for a two-letter typo
  (`p.zz` on `struct P { x }` now says nothing, where the first cut offered
  `x`). Two more `tests/error-checks.sh` cases pin both halves.
  **Also fixed:** `tests/struct-checks.sh`'s source guard pinned `Void };` as the
  last `Ty::Kind` member, which the float round invalidated when it appended
  `F32/F64` — the same stale-guard trap as the union suite's `Union };`. It pins
  the members now; the suite still fails later on its own pre-existing staleness
  (the sret prologue guard), which is queued separately.

* **`struct` in the bootstrap subset, end to end** (slices 1-2c) - a named
  group of `i32` fields, up to eight of them, that can be declared, initialised
  by a literal, stored in a local or a global, read and written through a
  field, passed by value and returned. AAPCS64's three composite cases are all
  there: one register (<= 8 bytes), a register pair (9..16), and memory with the
  hidden `X8` pointer (17..32). Both directions of a call walk a register
  cursor, because a pair consumes two registers and a memory argument consumes
  none. Nine fixtures hold it to the twin, and `docs/language-spec.md` carries
  the chapter.

* **Library: `to_upper`, `to_lower`, `strrchr`** - 91 -> 94 routines. ASCII case
  conversion in place, and the index of the *last* occurrence (strchr's
  companion, answering an index rather than a pointer like the rest of the
  library). The round began with a full symbol inventory, because the previous
  one had added `starts_with`/`ends_with` that were already there.
* **Library: `i32_abs`, `memchr`, `strncat`** - 94 -> 97. Each carries the trap it
  avoids: INT32_MIN for the absolute value, no terminator needed and a hard stop
  at n for `memchr`, and a bounded append for `strncat`. A new layer in
  `stdlib-str-checks` exercises all six additions end to end, answering a
  distinct code per mismatch.
* **`union-checks` passes on this phone** - its differential layer needs a
  static-capable C compiler and an AArch64 runner, so it SKIPs here; the coverage
  layer nevertheless demanded six cases and turned that skip into a failure. The
  floor now applies only to a layer that actually ran, and the suite's other
  eight layers all pass: 15+ guards, 13 refusals, 6 mutations noticed, 3 baseline
  rows reproduced.

### f64, u64 and the twin (later slices of the same version)

The slices below were taken after the audit round shipped and keep the version
number: they are additions to the bootstrap subset, not a new product version.

* **f64 reaches the subset** - a float literal converts to its exact bits during
  parsing (`f64_from_dec`: integer-only, a 128-bit window, round-half-to-even, the
  whole binary64 range verified against the host's own bits); a local stores and
  loads through the D file; comparisons are FCMP with their own condition map;
  `+ - * /` are FADD/FSUB/FMUL/FDIV; a double crosses a call in a V register and
  returns in D0. **Seven fixtures** hold it to the twin, byte for byte.
* **`u64` in the subset, with wide literals** - the converters need it, because
  their window uses the top bit and a signed shift would fill it. `ty_is_uns` and
  `ty_is64` learn the tag; UDIV, LSR and the unsigned condition codes follow. A
  literal in (i64 max, 2^64-1] keeps its exact value instead of saturating.
* **The converters live in the subset-safe core** - the stage compiles itself, so
  the code that decodes a literal must be code it can compile. That meant removing
  every cast expression, which the language does not have.
* **A host defect found by having a second implementation: FCMP.** The constant the
  host built its float compare from carried bit 16 - the first bit of the Rm field
  - so it compared one register higher than intended. Writing the same comparison
  twice exposed it; the stage, written from the encoding table, was right.
  `tests/f64-short-circuit-checks.sh` pins it.
* **The call result's register file is explicit** - the stage's float calls used to
  work only because X0 and D0 happened to hold the same bits.
* **`bool`, `u16` and `u32`** - the three types the host has always had and the
  subset refused by name. `bool` is one byte with `true`/`false` literals, is a
  condition, and may hold a comparison (which is the type's whole purpose);
  `u16` and `u32` are two and four bytes with unsigned division and comparisons.
  None of them needed new machinery - the width table, the unsigned flag and the
  store/load scaling already handled those sizes - so each was five small edits.
* **Pointers to anything** (four slices) - `&x` takes the address of a local or a
  global, `*p` reads through it at the pointee's width, `ptr<S>` is a type whose
  fields are reached directly (`p.f` implies the dereference), and `*p = v` /
  `p.f = v` write through one. Pointers to structs get their own tag range above
  the struct values, so no predicate ever has to guess which sort of number it
  was handed. Three fixtures hold it to the twin.
* **A note on where a new node kind has to be registered.** Every prefix node
  needs the same five places: the parser's prefix path, a semantic arm, a code
  generator arm that reuses the child's temporary (a unary node owns exactly one),
  the two tree walks that must not read a second child, and the dispatcher that
  decides unary from binary. Missing the walks segfaults the compiler; missing the
  dispatcher produced a silent failure; returning a register number where the
  caller wanted a status produced "temporary register leak". All three happened
  while landing `&`, and all three are now written down in the spec.
* **Two desktop-only suites now run here** - a native-disassembler resolver for
  `stride-scale-checks` and the shared `tests/lib/linkmode.sh` link-mode probe for
  both it and `stack-arg-abi-checks`.

### Byte baseline

`v0.23.77-dev` owns a fresh snapshot. Against it the 132 examples reproduce
exactly in all three writer modes. The previous snapshot is left untouched, as
the process requires; note that A-16 changes **every `build-so` product** (126
of 393 rows: the dynamic tags and the string table move), while all 267
`build-elf` / `build-obj --pic` rows are byte-identical — the repair only
touches shared objects.

### Evidence

- `-g` over all 78 examples: `llvm-dwarfdump --verify` reports no errors (78/78
  rejected before A-09/A-10, clean after).
- Multi-object `-g` links in all three shapes (link-pie, link-so, three objects)
  verify clean after A-12.
- A cross-.so chain now dlopens on Android after A-16 (`callable` through
  `--needed`), and `e2e-pie-so` / `e2e-symtab` pass there without their skip.
- Differential and fuzz evidence: struct layout 60/60 against the C compiler,
  440 arithmetic/comparison cases against `gcc -O2 -fwrapv`, and an ASAN build
  of the compiler surviving 200 malformed sources, 260 mutated APKs and 220
  mutated object files.
- On a native AArch64 host the suites run without a cross toolchain: `TMPDIR`
  defaults to `$HOME/tmp` on Termux (`tests/lib/tmpdir.sh`), so `apk-checks.sh`
  and the rest run on the phone.

### Cross-host CI adaptation (this checkout)

`origin/main` was synced at `4d94ddb` and the full gate was run on an x86_64
box with the AArch64 cross toolchain and qemu-user, without
`CI_ALLOW_MISSING` or `CI_SKIP_APK_GATE`. The first run reported 47 red suites
out of 150. The Termux run recorded in `validations/VALIDATION-v0.23.77-dev.md` had a
*different* set of environment-bound failures, so the repair adapts to both
hosts rather than relaxing an assertion for either one:

| Class | Cause | Repair |
| --- | --- | --- |
| A | Suites executed AArch64 ELFs directly (`Exec format error`), plus generator and second-run calls and `dlopen()` consumers hidden inside otherwise-fixed suites. | Every execution goes through `tests/run-aarch64.sh`, resolved to an absolute path before any `cd`; C hosts are built with `$HOSTCC` so the loader and the `.so` share an architecture. |
| B | Frozen-baseline suites: `writeSharedObject()` reserved 15 `.dynamic` slots but A-16 left only 13 registered, so 32 bytes of uninitialised heap (ASLR pointers) landed in every single-source `build-so` image. | Pad the vector with `DT_NULL` to `kDynEntries` and guard `dyn.size()>kDynEntries`; same offsets, deterministic bytes, no baseline re-pin. |
| C–H | mawk's missing `strtonum()`, `readelf -r` truncation, a stale mutation anchor, one C twin's `-Werror` indentation, the coverage corpus, and the A-21 initialiser-order case. | POSIX `hexval()`, `readelf -rW`, refreshed anchors, a larger coverage corpus with `FLOOR=80` unchanged, and a test that now asserts the refusal. |
| Product | `aster run` / `aster test` `execv()` an AArch64 image directly; `aster doctor` walked up to a parent checkout's `.aster` to decide a project's debug-key warning. | `execAarch64Image()` retries the same image under qemu only when the kernel returns `ENOEXEC`; the doctor layer pins `ASTER_KEY_DIR` to a private directory. |

On a native AArch64/Termux host `execv()` succeeds directly and the runner
execs natively, so none of the qemu paths run: the device behaviour is
unchanged. Full-gate evidence is in `validations/VALIDATION-v0.23.77-dev.md`.

## v0.23.76-dev — Audit round: literal typing, constant folding, switch labels, and `-g` DWARF

An audit round on top of v0.23.76-dev (see `audits/AUDIT-v0.23.76-dev.md`). It finds and
fixes **fifteen defects** — four in the constant-folding path and two in the debug
writer — corrects three documentation statements, repairs one formatting bug
that was already breaking this project's own `-Werror` build, adds one 9-layer
suite, and makes the suites runnable on a native AArch64 host where no
`aarch64-linux-gnu-*` toolchain exists.

### The fifteen defects

| Id | Defect | Repair |
| --- | --- | --- |
| A-01 | An unsuffixed literal past `2^63-1` kept the `I32` type every rule reads, so `constExceedsI32` widened the *operation* to 64 bits while the condition code stayed signed: `if (18446744073709551615 > 0)` answered false. | `primary()` types such a literal `u64` — what C does with a decimal constant too large for `long long` — so comparisons, `UDIV`/`LSR` and `initializerFits` all follow the type. |
| A-06 | `constExceedsI32` looked only at the value, so a `u`-suffixed literal (always past `2^31` when interesting) forced 64-bit arithmetic and defeated the 32-bit wrap its type promises: `4294967295u * 2u` was 8589934590. | The suffix wins: `if(p->suffix==Expr::LSU)return false;`. |
| A-06b | `constantInteger`/`foldConst` fold in i64, so a u32 expression never wrapped at compile time: `let q: u32 = 4294967295u + 1u;` was refused as 4294967296 although the emitted `ADD` stores 0. Assignments, local arrays and global initializers hit the same check. | `foldAtExprType(t, slot, v)` wraps a U32-typed constant at 32 bits before the fit check, in all eight places a constant lands in a slot. The wrap is gated on the consumer: with a 64-bit slot the operation runs at 64 bits (`wideOp` rule 3), so `let q: u64 = 0u - 1u;` keeps `2^64-1`. `constExprType` derives the type of a constant expression where Sema does not exist yet (parser-side global folds). |
| A-08 | A `switch` case label was folded with `constantInteger` and then checked against the subject width, so a u32 label written as an expression was refused: `case 0u - 1u` on a u32 subject. The emitted comparison already ran at the subject's width and matched. | The label goes through the same `foldAtExprType(constExprType(c), subj, v)`. A bare literal keeps the i64 reading, so `case 4294967296` is still refused. |
| A-09 | `DW_AT_stmt_list` used `DW_FORM_data4` in a DWARF v4 unit. The attribute names a section offset, which is `DW_FORM_sec_offset` in DWARF4/5, and `llvm-dwarfdump --verify` rejects the data4 spelling outright: `DIE has invalid DW_AT_stmt_list encoding`. | Form `0x17`; the value stays the 4-byte offset a 32-bit DWARF section uses. |
| A-10 | A type's DIE could be emitted *inside* another DIE's attribute stream: `typeRef()` appends to the same buffer and was called in the argument list of `dbgPut32`, so a type the warm-up pass had not cached (a pointer to an array, say) landed between the DIE's attributes and the unit parsed as garbage. `fn f(a: i32[4])` produced `DW_AT_type = 0x5404` in a 0xd9-byte unit. | All four sites resolve their references before the DIE header is written: subroutine_type return type and parameters, globals, subprogram return-type fallback and variables. |
| A-11 | Every operator asked `exprType` for both operands twice — once in the void check above the type switch and once in its own arm — so a left-deep chain of n operators cost 2^n type computations: `1+1+...+1` with 20 terms ran 11,010,020 of them (200 ms), 22 terms 782 ms, 30 terms never finished, and a 3000-term chain died of stack exhaustion under ASAN. | `exprType` is split into a memoised wrapper and `exprTypeUncached`, keyed by the AST node pointer; the result depends only on the node and the AST is stable for the whole codegen pass, so it is pure memoisation. 1000-term chains now compile instantly; 3000 terms give the existing clean `expression is nested too deeply (max 2048)` diagnostic. |
| A-12 | Every object's unit carries `DW_AT_stmt_list = 0`, and the link concatenates the `.debug_line` sections while rebasing only the addresses inside them — so after a multi-object `-g` link every unit still pointed at the first unit's program. `llvm-dwarfdump --verify`: "Identical DW_AT_stmt_list section offset occurred"; a debugger read the second source file against the first file's line numbers. | `parseObject` locates the field with a small DWARF reader (CU header → abbrev table → attribute list; unrecognised forms are refused rather than merged) and `linkObjects` / `linkSharedObjects` rewrite it to that object's own line-program offset. Two objects: `0x0` / `0x71`; three: `0x0` / `0x71` / `0xd7`; verify clean in all three link shapes. |
| A-13 | The link keeps the first input's `.debug_abbrev` and never compares the rest, so a stale object (built before an abbreviations change) was merged silently: its unit decoded through the wrong table and every following unit was garbage. | Both linkers now compare each input's table and refuse a mismatch with "rebuild every -g input with the same compiler", matching what a differing `.eh_frame` CIE already did. |
| A-14 | `--abi` only checked that the string looked like an ABI, never the library's ELF header: `--abi x86_64` around an AArch64 `.so` built silently and produced `lib/x86_64/` holding an `e_machine = AArch64` file, which every device rejects with `INSTALL_FAILED_NO_MATCHING_ABIS`. | `buildApk` reads the shared object's class and `e_machine` and compares them against the ABI (arm64-v8a/arm64, armeabi-v7a/armeabi, x86, x86_64, riscv64, mips, mips64); a mismatch is an error and no APK is written; an unknown ABI name lists the known set. `tests/apk-checks.sh` pins the refusal. |
| A-15 | A diagnostic raised inside an included file named the *including* file and dropped the source-line echo, because the reporter reads one global file/line cache that the include sub-parse had already restored by unwinding. `include "bad2.ast"` at line 5 reported `m5.ast:5:36` with no caret. | The include parser stashes that file and its lines in a pending-diagnostic global as the exception passes through (innermost include wins) and `reportError()` prefers it, so the message names the real file and echoes its line. |
| A-16 | Every shared object declared `.gnu.version_r` entry `File: libc.so.6 / GLIBC_2.17`, even when no symbol used that index and libc was not among its `DT_NEEDED` entries. Loaders check VERNEED against the dependency list before mapping: bionic refuses the library (`cannot find "libc.so.6" from verneed[0] in DT_NEEDED list`), which is why cross-.so chains could not be dlopen'ed on Android. A repeated `--needed` also produced duplicate `DT_NEEDED` entries. | Both writers register `DT_VERNEED`/`DT_VERNEEDNUM` only when `libc.so.6` is one of the actual dependencies (the section stays where it was, so no offset moves), and `--needed` collapses duplicates keeping first-mention order. A `--needed liba.so` chain now dlopens on Android (`callval=8`), and the e2e dlopen layers no longer need their Android skip. |
| A-17 | Each input's `.tdata` was aligned to its own boundary when the TLS block was merged, but `.tbss` was simply concatenated: linking a 4-byte thread-local before an 8-byte one put the `u64` at TPREL offset 4 — readable with LDR, a fault for LDAXR/STLXR, and not the alignment the ABI promises. The bug was invisible in the other link order. | Both linkers advance the merged `.tbss` to each input's own alignment before placing its symbols, exactly as `.tdata` already did. Both orders now give 8-aligned offsets, and `tls-checks.sh` pins the rule for both orders. |
| A-21 | Run-time global initializers are chained in link order, so an initializer that reads a global another object initializes sees the linker's zero when that object comes later — silently. `link-obj B.o A.o` returned a null-derived value where `A.o B.o` returned the right one. | Both linkers check the initializer's own code range for references to symbols another init-bearing input defines, and refuse the inverted order with both file names and the symbol. Reading another object's global from `main` is unaffected. |
| A-22 | The initializer chain is entered by the `bl __aster_init` in the *entry object's* main prologue, so an object whose initializer lives elsewhere never ran: its runtime-initialized globals stayed zero, silently. | The link is refused with "it defines _start, but the run-time global initializers live in …; put one there, or build a single object that holds both". A trampoline before `_start` would collide with the TLS setup the prologue performs and move every executable's byte, so the link says what is wrong instead of shipping zeros. |

### Documentation corrections

- **A-02** `docs/language-spec.md` said u8/u16 arithmetic "wraps modulo the type
  width". It promotes to i32 inside the expression, exactly as C does, and only
  the store back into a narrow slot truncates. The paragraph now says so and
  carries a runnable example.
- **A-04** "a literal must fit the target" has one historical exception: an i32
  target stores the low 32 bits instead of refusing the literal, and the same
  silent truncation applies to `return` and to arguments. The exception is
  documented rather than changed, because existing programs depend on it.
- **A-07** the overflow message a user sees is `integer literal is too large at
  L:C` (`unsignedLiteral`), not `integer literal exceeds u64 range` — the guard
  in `primary()` that names the u64 range is unreachable. Both docs now quote
  the real message and the spec notes the dead branch.

### Suite and native-host support

`tests/u64-literal-compare-checks.sh` joins `DEFAULT_SUITES`: 9 layers, 28
behavioural cases (unsigned range, `u`-suffix wrap, mixed i64/u64 reads, u32
switch labels, the u64-consumer gate), five C differential cases, five
refusals, four mutants (each must be caught), and the 312-row byte baseline.

Six assumptions in the suites said "x86 CI with `aarch64-linux-gnu-*`"; each one
either skipped a layer or failed it on a native AArch64 host: the `HOSTCC` probe
treated an empty flag list as failure; `-static` C twins need a `libc.a` a
native toolchain does not ship (`aster_hostcc_link` tries `-static`, then a plain
link); `objcopy` was derived with `s/gcc$/objcopy/`, which leaves `cc`/`clang`
unchanged; the binutils names were hard-coded (`tests/lib/tools.sh` now resolves
`AST_READELF`/`AST_OBJDUMP`/`AST_OBJCOPY`); LLVM spells the unsigned aliases
`b.hs`/`b.lo` where GNU prints `b.cs`/`b.cc` and prints `#0x10` where GNU prints
`#16`; and an Aster `.so` carries a glibc `DT_NEEDED`, which Android's bionic
loader cannot resolve (`aster_can_dlopen_glibc_so` skips those layers on
Android). The `.eh_frame` reader layer skips cleanly when the only `readelf` is
LLVM's, which has no `--debug-dump=frames`.

### Evidence

- `-g` over every example: **78 units, 78 rejected before, 0 after**
  (`llvm-dwarfdump --verify`).
- `debugline-checks.sh`, `debug-info-checks.sh` and `eh-frame-checks.sh` pass;
  the in-tree decoder learns `DW_FORM_sec_offset`.
- 27 suites pass on the phone (native aarch64, `HOSTCC=cc`, no qemu), including
  `literals-checks`, `wide-int-literal-checks`, `const-fold-u64-checks`,
  `front-sema-checks`, `signedness-checks`, `stack-arg-abi-checks`,
  `section-align-contract-checks`, `switch-checks` and the new suite.
- Differential: struct layout 60/60 against the C compiler; 440
  arithmetic/comparison cases against `gcc -O2 -fwrapv`.
- ASAN build of the compiler: 200 malformed sources, 260 mutated APKs through
  `verify-apk`, 220 mutated object files through `link-so` — no crash, no
  sanitizer report, no hang. `--bounds-check`: negative and out-of-range
  indices trap, valid ones do not.

### Byte baseline

**Zero drift.** 132 examples × 3 writer modes still reproduce the frozen
`v0.23.76-dev` rows exactly, and the 312 pre-existing rows every suite pins are
unchanged. `-g` products change by design (A-09/A-10).

---

## v0.23.76-dev — ELF section-alignment contracts: declared alignment is the layout

The fourth repair round after `audits/AUDIT-v0.23.72-dev.md`. It closes **F-08**,
**F-09**, **F-10** and **F-12** (three P1 and one P2), the §8 "ELF 对齐契约"
item: one coherent theme, one rule — a section's declared `sh_addralign` is a
promise its `sh_addr` must keep.

### The four defects

| Id | Defect | Repair |
| --- | --- | --- |
| F-08 | `.tbss` started at the fixed `kTlsBlockAlign` (16) while its header declared the merged `tlsAlign`. | `writeElfBytes` starts `.tbss` at `alignUp(tlsFileEnd,tlsAlign)`; `linkObjects` aligns `tbssVaddr` to `maxTlsAlign`; the merged `.tbss` symbol base follows the same alignment. |
| F-09 | `.data`/`.bss` started at `alignUp(afterRodata,pageSize)` while their headers declared the input object's alignment. | Both writers compute `dataStartAlign = max(pageSize, dataAlign, bssAlign, tlsAlign)` for the data PT_LOAD start. |
| F-10 | `link-so` computed `maxTlsAlign` but never used it: `SoDynSpec` had no field, so `PT_TLS p_align` and both TLS headers stayed 16. | `SoDynSpec` gains `tlsAlign`, `linkSharedObjects` forwards the merged maximum, and `writeSharedObjectDyn` uses it for `tdataVaddr`, `tbssVaddr`, `ptls.align` and both `setSh` calls. |
| F-12 | `parseObject` rejected `sh_addralign = 0`, which ELF64 defines as "no alignment requirement", while `.rodata` already exempted it. | `sectionAlignOrMinimum(a,minimum)` normalises 0 to the section's minimum (16 for `.tdata`/`.tbss`, 4 for `.data`/`.bss`); illegal values are still refused. |

A fifth, adjacent defect surfaced while validating the spectrum: `linkObjects`
resolved kind-5 symbols as `tbssVaddr + off` where `off` already contained the
block base, so the base was counted twice. At 16 the doubled offset landed in
zero padding and merely looked correct; at 4096 the TLS load ran past the
PT_LOAD and the program took SIGSEGV. `linkObjects` now drops the extra base;
`linkSharedObjects` keeps it, because its writer resolves TLS offsets as
`tlsVaddr + off`. The 16..16384 spectrum now returns 17 at every step.

### Evidence

- `tests/section-align-contract-checks.sh`: 9 layers — strict build; 19 source
  guards; eight refusal diagnostics; a behavioural matrix of 10 TLS alignments,
  7 `.data` alignments, five zero-alignment normalisations and 5 `link-so`
  alignments, each asserting `Addr % Align == 0`; an independent ELF64 binary
  parser cross-checked against GNU readelf; four writers and two links; a
  coverage census (71 invariants); six mutations (6/6 caught); the byte
  baseline. The suite carries its own ELF section-header surgery, so it does
  not depend on the read-only audit evidence directory.
- `tls-checks.sh`, `elf-metadata-checks.sh` and `embed-align-checks.sh` still
  pass with one stale source pin realigned.

### Byte baseline

**Zero drift.** 132 examples × 3 writer modes were rebuilt with the committed
v0.23.75-dev compiler and with v0.23.76-dev: no row moved, no example stopped
building. `tests/baseline/v0.23.76-dev/example-hashes.txt` is byte-identical
to the 393-row v0.23.75-dev baseline. No new shipped example was added: these
defects only appear when a *link* consumes an object whose section headers
declare a stricter alignment, which no `.ast` source can express. The suite's
constructed-input evidence is what pins the contract instead.

### Realignment

18 version guards, six `prev_rows` assertions (390 → 393), one stale source pin
in `elf-metadata-checks.sh`, and `tests/ci.sh` registering the new suite in
`DEFAULT_SUITES` and `CRITICAL`. All row-count assertions stay put because the
example count did not change.

### Full CI

`LC_ALL=C CXX=g++ HOSTCC=aarch64-linux-gnu-gcc CI_JOBS=3 bash tests/ci.sh`:
**134 passed, 0 skipped, 0 failed** (of 134 suites), **APK 3 passed**,
`CI_EXIT=0`, one run with no restart and no fix-up. Full record in
`validations/VALIDATION-v0.23.76-dev.md` §7a.

### Still open

The seven gate meta-findings (G-01…G-07), the dynamic observation items
(S-01/S-03…S-07), the `K-01` semantic decision and `F-13` remain as recorded
in `audits/AUDIT-v0.23.72-dev.md` §8 / §9. Every code-level defect from the second
full source audit is now closed.

## v0.23.75-dev — signedness: the promoted result type decides

The third repair round after `audits/AUDIT-v0.23.72-dev.md`. It closes **F-07** (P1),
the §8 "符号性" item: one coherent theme, one type-system rule, four code
generation sites.

### The defect

`promoteInt(i64, u32)` answers `I64` — a signed 64-bit value represents every
`u32` — and `exprType` used that answer for every arithmetic and comparison
node. The condition codes and the divide opcode ignored it and instead asked
`tyIsUnsigned(ta) || tyIsUnsigned(tb)`. A negative `i64` was therefore read as
`2^64 - |a|`:

| Probe | Before | After | gcc oracle |
| --- | --- | --- | --- |
| `a:i64=-84; b:u32=5; a < b` | `EXIT=0` | `EXIT=1` | `1` |
| `a:i64=-84; b:u32=5; a / b == -16` | `EXIT=0` | `EXIT=1` | `1` |
| `a:i64=-84; b:u32=5; a % b == -4` | `EXIT=0` | `EXIT=1` | `1` |
| `a:u32=84; b:i64=-5; a > b` | `EXIT=0` | `EXIT=1` | `1` |

`==` / `!=` were unaffected: their condition codes do not depend on
signedness. Across a 121-case matrix, **48 cases** (32 ordered comparisons +
16 div/mod) were wrong. All eight affected type pairs share one shape: a
64-bit signed operand mixed with a narrower unsigned one, in either order.

### What changed in `src/aster.cpp`

| Edit | Detail |
| --- | --- |
| `opIsUnsigned(Ty,Ty)` | New helper beside `promoteInt`: `tyIsUnsigned(promoteInt(a,b))`. The single source of truth for the signedness of a binary result. |
| Four decision sites | `genBool`'s CSET condition, `emitCondition`'s inverted branch condition, `Expr::Mod`'s SDIV/UDIV and `Expr::Div`'s opcode bit 10 all call it. The old `tyIsUnsigned(ta)||tyIsUnsigned(tb)` spelling is gone. |
| Comments | The `tyIsUnsigned` header comment, the `%` promotion note and the division opcode comment now describe the promoted-result rule. |

No syntax, no Sema rule and no new rejection. Operand widths are unchanged:
only condition codes and the UDIV/SDIV bit move.

### Evidence

- **Strict build**: `g++ -std=c++17 -O2 -Wall -Wextra -pedantic -Werror src/aster.cpp` — `BUILD_EXIT=0`.
- **One new 9-layer resident suite**: `tests/signedness-checks.sh` — strict build, eight source guards, six instruction-level `objdump` invariants, a **121-case** behavioural matrix, a shipped-example C twin and a generated **121-case gcc matrix oracle**, all four ELF writers, a coverage census, six mutations and the byte baseline. **6/6 mutations caught**; 139 invariants exercised (floor 130).
- **One shipped example**: `examples/signedness.ast` → **63** (1+2+4+8+16+32), `tests/signedness-twin.c` → 63; the same program returns **0** under v0.23.74-dev.
- **Instruction-level before/after**: `b.cs → b.ge`, `udiv x0 → sdiv x0`, `cset cc → cset lt`; the genuinely unsigned `u32 × u32` controls keep `b.cs` and `udiv w0`.
- **One stale source pin realigned**: `tests/bool-checks.sh` pins `comparisonCond(c.k,opIsUnsigned(ta,tb))^1`.
- **Zero drift**: `tests/baseline/v0.23.75-dev/example-hashes.txt` has **393 rows** — all **390** inherited rows are byte-identical (an A/B over 131 examples × 3 writers found zero moved rows), plus the 3 rows for the new example.
- **Gate census**: 133 suites, 132 examples, 393 baseline rows, 47 mutation suites, 37 suites declaring 230 mutant builds (100% caught), and 84.91% line coverage (floor 80%).
- **Full CI**: recorded in `validations/VALIDATION-v0.23.75-dev.md` §7a after the run.

---

## v0.23.74-dev — frontend semantics: u64 folding, tag namespaces, case ranges, pointer stores

The second repair round after `audits/AUDIT-v0.23.72-dev.md`. It closes **F-03**,
**F-04**, **F-05**, **F-06** and **F-11** — the four frontend-semantics items
grouped in §8 as "前端语义四项", plus the P2 `DerefAssign` check. One coherent
theme: every one is a *static* rule the compiler applied to the wrong type,
applied in the wrong declaration order, or skipped entirely. No syntax is
added, code generation is untouched, and no program written before this round
compiles to different bytes.

### What changed in `src/aster.cpp`

| Fix | Edit |
| --- | --- |
| **F-03** | `foldConst(const Expr&, bool u64Target = false)`. Only the two `u64` global-initializer slots pass `ty.k==Ty::U64`; in that mode `Add`/`Sub`/`Mul`/`Shl` fold through `uint64_t` wrap. `i32`/`i64`/`u32` keep the historical "overflows i64 in global variable initializer" refusals, so the widening cannot leak. |
| **F-06** | New `constantShape(const Expr&)` (AST-shape only, never a value) and `foldedIndex(const Expr&, int64_t&)`. All three `checkArrayBounds()` sites now call `foldedIndex`: a genuinely dynamic index stays dynamic, a constant-shaped index that cannot fold raises `array index constant expression overflows or is invalid` instead of silently skipping the bounds check. |
| **F-04** | New `rejectTagConflict(const Token&, const std::string&)` called from `structDeclaration()` (both struct and union), `enumDeclaration()` and `typeAliasDeclaration()`. Cross-checks `g_structIndex` / `g_enumIndex` / `g_typeAlias` regardless of declaration order; the historical messages (`type alias conflicts with a struct: P`, `duplicate type alias: P`) are preserved. |
| **F-05** | `caseValueFits()` gains `case Ty::Enum: return enumValueFits(folded);` — an enum is an i32 underneath, matching `initializerFits()`. |
| **F-11** | Sema's `Stmt::DerefAssign` calls `checkValue(ptrElemType(inner), …, false)` for a typed pointer, matching the element Codegen already uses to pick the store width. An untyped `ptr` keeps its historical 64-bit store. |

### Evidence

- **Strict build**: `g++ -std=c++17 -O2 -Wall -Wextra -pedantic -Werror src/aster.cpp` — `BUILD_EXIT=0`.
- **Audit probes, before → after**: `F03_u64_global_const` `REJECTED → BUILD_OK`; `F04_label_shadow` `type mismatch → struct name conflicts with a type alias: P`; `F05_switch_enum_case` `BUILD_OK EXIT=1 → REJECTED`; `F06_overflow_index` `BUILD_OK EXIT=11 → REJECTED`; `F11_deref_bool` `BUILD_OK EXIT=1 → REJECTED`. All eight controls are unchanged, including the historical `F04_ctl_reverse` message.
- **Two new 9-layer resident suites**: `tests/const-fold-u64-checks.sh` (F-03 + F-06) and `tests/front-sema-checks.sh` (F-04 + F-05 + F-11). Each covers strict build, source guards, static diagnostics with position + caret, an accept/refuse behavioural matrix, a gcc C twin, all four ELF writers, a coverage census, six mutations and the byte baseline. **12/12 mutations caught**.
- **Two shipped examples**: `examples/const_fold_u64.ast` (→ 15) and `examples/front_sema.ast` (→ 28), with `tests/const-fold-u64-twin.c` and `tests/front-sema-twin.c` as host oracles.
- **Four stale source pins realigned**: `operator-checks.sh` and `integer-cast-checks.sh` pin the new `foldConst(..., u64Target)` call shapes; `alias-const-checks.sh`'s m6 mutation targets `rejectTagConflict`'s alias-table branch; `type-strictness-checks.sh`'s carve-out census goes from two `checkValue(..., false)` sites to three. 18 high-risk existing suites were re-run individually and all pass.
- **Zero drift**: `tests/baseline/v0.23.74-dev/example-hashes.txt` has **390 rows** — all **384** inherited v0.23.73-dev rows are byte-identical, plus the 6 rows for the two new examples.
- **Gate census**: 132 suites, 131 examples, 390 baseline rows, 46 mutation suites, 36 suites declaring 224 mutant builds (100% caught), and 84.88% line coverage (floor 80%).

### Still open

F-07 (signedness), F-08/F-09/F-10/F-12 (ELF alignment contracts), the seven
gate meta-findings, six static observations and K-01 stay queued on §8's
route, one theme per version. See `validations/VALIDATION-v0.23.74-dev.md`.

## v0.23.73-dev — fix the two P0s: AAPCS64 stack arguments and the UXTW scale

The first repair round after `audits/AUDIT-v0.23.72-dev.md`. It fixes **F-01** and
**F-02**, the two P0 defects that a fully green `128 passed / APK 3 passed`
gate with 378 zero-drift baseline rows had hidden. One coherent theme: both are
code-generation bugs in the *caller* / *address-scaling* path, neither adds
syntax, and neither changes a single byte of any program written before this
round.

### What changed in `src/aster.cpp`

| Fix | Edit |
| --- | --- |
| F-01 | `layoutArgs` now sets `ngrn = 8` in its spill branch (AAPCS64 C.12), so once an argument cannot fit in registers every later argument goes on the stack. The caller's stack loop changed from `for (i = 8; i < nargs; ++i)` to a full walk that skips `lay.reg[i] >= 0`: a slot *below* 8 can itself be a stack argument, and starting at 8 lost it entirely. |
| F-02 | New `emitScaledAdd(idxReg, scale)` owns the one scaling rule. Only a power of two with `sh <= 4` keeps `ADD X16,X16,Widx,UXTW #sh`; every other scale takes `UMADDL` with an explicit 32-bit multiplier emitted by MOVZ/MOVK. `emitElemIndex` (element size) and `emitElemStride` (outer row stride) both call it, so a 2^5 row and a 32-byte struct element cannot disagree. |

Before F-02, `sh = 5..7` produced a reserved AArch64 encoding (SIGILL under
qemu) and `sh >= 8` carried into the option field, turning UXTW into LSL/UXTX
so the scale disappeared — `i32[2][64]` wrote `a[1][0]` at `base+1`. The
non-power-of-two `UMADDL` path was already correct, which is why the bug only
hit power-of-two strides at or above 2^5. Before F-01, seven scalars followed
by a 9–16-byte aggregate left `ngrn = 7`; the aggregate was written by neither
loop and the next scalar landed in x7, where no AAPCS64 callee looks.

The audit's field evidence all flips on this build: `F01_stack_arg_lost` goes
from `EXIT=0` to `60`, and every `F02_stride_sh5/sh8/sh10/struct32` probe goes
from `132`/`1` to `0`, while the three F-01 controls (88 / 60 / 9) and the F-02
controls (`uxtw #4`, non-power-of-two) stay correct. `objdump` confirms `2^5`
now emits `umaddl` and `2^4` still emits `uxtw #4`.

### Resident coverage

Two new 9-layer suites, both registered in `DEFAULT_SUITES` and `CRITICAL`:

- `tests/stack-arg-abi-checks.sh` — source guards on both edits; a static
  disassembly assertion that the `aggOnStack` call reserves a 32-byte outgoing
  area and stores the aggregate plus two scalars at `[sp,#0/16/24]`; a
  seven-case behavioural matrix of register/stack boundaries (8-byte, 12-byte
  and 16-byte aggregates at every position, two aggregates, 16 scalars, a
  nested call); a **real `aarch64-linux-gnu-gcc` callee linked by `link-obj`
  against an Aster caller** plus a pure-C oracle; cross-object, `build-pie` and
  `build-so` paths; six mutations; and the byte baseline.
- `tests/stride-scale-checks.sh` — an instruction-encoding sweep over
  `2^0..2^12` plus a 100000-byte row, decoding every `ADD (extended register)`
  word to assert `option == UXTW` and `imm3 <= 4` with no `undefined` or
  `uxtx`; 17 behavioural cases with variable indexes and asymmetric
  write-then-read probes; a gcc twin; five addressing paths (local, global,
  struct field, array parameter, typed pointer, 3-D chain); six mutations; and
  the byte baseline.

The asymmetric probes matter: a wrong scale that is used for *both* the write
and the read agrees with itself. Three mutations (`pow2 = true`, no MOVK, and
the non-power-of-two case) initially survived for exactly that reason, so the
probes now also read a neighbouring element that a wrong scale would corrupt,
and `mut_check` asserts the emitted `umaddl` / `movk` directly. All twelve
mutations are caught.

Two shipped examples: `examples/stack_arg_abi.ast` (four AAPCS64 witnesses,
returns 15) and `examples/stride_scale.ast` (six stride/element witnesses,
returns 63). Every result uses a conditional return — `1041 & 0xff == 17`, so
returning a sum directly would mask a wrong answer.

### Zero drift

All **378** baseline rows inherited from v0.23.72-dev are byte-identical; the
v0.23.73-dev baseline is those 378 rows plus the 6 rows for the two new
examples (384 total, 58 expected `FAILED`). `audits/AUDIT-v0.23.72-dev.md` §8 had
warned that fixing these paths might move a few existing examples; no example
in the corpus exercises a spilled eighth aggregate or a stride at/above 2^5, so
the drift range is exactly zero. The 9-layer baseline layers in both new
suites assert the inherited rows are unchanged.

### Gates and bookkeeping

- `tests/ci.sh`: `DEFAULT_SUITES` 128 → **130**, `CRITICAL` 19 → **21**.
- `tests/alias-const-checks.sh` and `tests/elf-metadata-checks.sh`: their
  current-baseline row assertions 378 → 384. Thirteen suites that census
  "pre-existing output" rows assert 297 → 303, because the two new examples
  are not in their historical FILTER. The three `prev_rows = 378` assertions
  stay — PREV resolves to v0.23.72-dev.
- The 13 per-suite version guards are realigned to `0.23.73-dev` (26 lines).
  Three full CI runs: the first was stopped at three suites when a pre-flight
  sweep found the row-count assertions; the second went end to end and reported
  `128 passed, 2 failed` because two resident suites pinned source text that
  F-02's new `emitScaledAdd` leaf had retired (an XZR/SP wording guard, m1/m2
  driven through the now ASR-only `elemShiftOf`, and m5's removed MOVZ
  immediate). All were re-pinned to `emitScaledAdd`, both `mutate()` helpers
  gained a "sed changed nothing" guard, and the two suites re-ran standalone
  9/9 before the third, green run. See `validations/VALIDATION-v0.23.73-dev.md` §7.
- `tests/ci-protocol-checks.sh`: 130 suites, 129 examples, 384 rows, 44
  mutation suites, no orphans. `tests/mutation-score-checks.sh`: 34 suites,
  212 declared mutant builds, 100% caught.
- Full CI: `130 passed, 0 skipped, 0 failed` / `APK GATES: 3 passed`.

The remaining 11 defects (8 P1, 3 P2), the 7 gate meta-findings and the
structural `typeOf` debt are **still open** and keep their
`audits/AUDIT-v0.23.72-dev.md` §8 route: v0.23.74-dev for front-end semantics,
v0.23.75-dev for signedness, v0.23.76-dev for the ELF alignment contract, and
a later round for gate hardening.

Evidence in `validations/VALIDATION-v0.23.73-dev.md`.

## v0.23.72-dev — the second full source audit

A **pure audit round**. The compiler source is byte-for-byte v0.23.71-dev
(`d5f073b9`) except for `ASTER_VERSION_STRING` and the CMake project version:
no behaviour changes, no new resident suite, no gate changes. The finding is
about the gate, not about a feature — a build that reports `128 passed,
0 failed / APK 3 passed` with 378 frozen baseline rows at zero drift still
hides two P0 defects.

### Method

Five parallel read-only source reviews — front end and semantics, codegen and
the call ABI, ELF writers and the linker, DWARF/APK/periphery, and gate
effectiveness plus the self-hosting chain — produced 30 candidates (20 marked
"confirmed", 10 "to be measured"). Two of route two's items merged into one
root cause, so there are 29 independent verdicts.

Every candidate was then compiled into a probe and executed on `qemu-aarch64`
with a control group: C semantics against `aarch64-linux-gnu-gcc -static -O2`,
emitted encodings read back with `aarch64-linux-gnu-objdump -d`, ELF contracts
with `readelf -SW/-lW`, and the high-alignment object path reached by rewriting
the ELF64 `Shdr+48 sh_addralign` field with `bump_align.py`. An inference from
reading source was never counted as a defect. Process exit codes are only eight
bits wide, so every read-back check uses
`if (v == expected) { return 0; } return 1;` — two early probes were false
negatives because `10852 & 0xff = 100` and `10752 & 0xff = 0`.

### Result

| # | Defect | Level |
| --- | --- | --- |
| F-01 | `layoutArgs` does not set `ngrn = 8` on spill, so the eighth argument is written by neither loop | **P0** |
| F-02 | `sh << 10` overflows imm3 / the option field: reserved encoding (SIGILL) or lost scaling | **P0** |
| F-03 | A `u64` global constant expression is refused under signed-`i64` overflow rules | P1 |
| F-04 | Tag-namespace collision is order-dependent; a struct silently shadows an alias | P1 |
| F-05 | `switch(enum)` does not range-check case values, so they are silently truncated | P1 |
| F-06 | An overflowing constant skips the compile-time bounds check and wraps to the array's start | P1 |
| F-07 | Wide compare/divide/modulo pick the condition code from "either operand is unsigned" | P1 |
| F-08 | `.tbss` starts at fixed 16-byte alignment while declaring `maxTlsAlign` | P1 |
| F-09 | `.data`/`.bss` start only `pageSize`-aligned while declaring a larger alignment | P1 |
| F-10 | `link-so`'s `maxTlsAlign` is dead; `PT_TLS p_align` is always 16 | P1 |
| F-11 | `DerefAssign` does not type-check its right-hand side | P2 |
| F-12 | `parseObject` wrongly rejects legal `sh_addralign = 0` on TLS/data sections | P2 |
| F-13 | `@embed` has no absolute-path / traversal / symlink constraint (threat-model dependent) | P2 |

Also: **7 gate meta-findings** (G-01…G-07), 6 static observations awaiting
dynamic reproduction, 2 items not reported, 1 refuted inference (`0x_a` is
rejected, not accepted), and 1 known structural debt (`typeOf` / `exprType`
divergence plus the TypedIR exemption list) carried forward from the previous
audit. Nothing here repeats the 10 findings of `audits/AUDIT-v0.23.61-dev.md`: those
were closed across v0.23.62–v0.23.71.

The two P0s are the ones a green gate should have caught. F-01 needs only a
runtime argument (`sum(1,…,7,T{10,20,30})`); F-02 needs only a variable index
into an array with a 2^5-or-larger power-of-two row stride. Existing suites
almost all use constant indexes and constant right-hand sides.

### Why the green gate did not catch them

G-01: `ci.sh`'s `classify_suite` calls a suite with `rc == 0`, zero `PASS`
marks and zero `SKIP` marks a `PASS`, so a script containing only `exit 0` is
green (reproduced). G-02: `CI_SKIP_APK_GATE=1` skips all three APK gates while
the final verdict stays green (reproduced). G-03: the three-way differential has
no oracle for the "both reject" path, so byte agreement cannot prove
correctness. G-04: the coverage ratchet is a static grep with a hard-coded
floor (`suite_count >= 121`), so deleting 7 of 128 suites would still pass.
G-05: the 378-row baseline pins only three writers (`build-so`, `build-elf`,
`build-obj --pic`); F-08/F-09/F-10 change no example's bytes at all. G-06 and
G-07 record weaker mutation evidence and a `/tmp/`-based parallel grouping.

### Deliverables and non-changes

- `audits/AUDIT-v0.23.72-dev.md` — the report: scope, method, grading, all 13 defects
  with reproduction / control / oracle, the meta-findings, document drift, and
  the repair route.
- `tests/audit-evidence/v0.23.72-dev/` — 32 probe files (30 `.ast`, one C
  oracle, one `.bin`), `EVIDENCE.md`, and `bump_align.py`. **Deliberately not
  registered** in `tests/ci.sh`'s `DEFAULT_SUITES`: these programs intentionally
  retain the defects, so a green run would assert the bug. The repair rounds
  convert them into real resident suites.
- `tests/baseline/v0.23.72-dev/example-hashes.txt` — a byte-for-byte copy of
  v0.23.71-dev's 378 rows.
- No change to `tests/ci.sh` (128 suites), `CRITICAL` (19),
  `tests/version-checks.sh`, `tests/ci-protocol-checks.sh`, `examples/` (127),
  or the three APK gates. The green `128/128` result is itself the field
  evidence for meta-findings 1 and 4. The 13 per-suite version guards and one
  previous-baseline row-count assertion are realigned as release bookkeeping,
  not behaviour changes; no assertion is added, removed or weakened.
- `audits/AUDIT-v0.23.61-dev.md` gains a top note pointing here, since its original
  status line still reads as a live summary. `ROADMAP.md`'s backlog row that
  still called the `ET_REL` branch "never executed" is corrected; that item was
  closed in v0.23.71-dev.

### Repair route (one theme per version)

| Version | Theme |
| --- | --- |
| v0.23.73-dev | Fix F-01 + F-02 (both P0), with 9-layer resident suites |
| v0.23.74-dev | Front-end semantics: F-03/F-04/F-05/F-06 + F-11 |
| v0.23.75-dev | Signedness: F-07 |
| v0.23.76-dev | ELF alignment contract: F-08/F-09/F-10/F-12 |
| later | Gate hardening G-01…G-07; dynamic evidence for S-01…S-07; F-13 as a design decision; K-01 needs a semantic ruling first |

Evidence in `validations/VALIDATION-v0.23.72-dev.md`.

## v0.23.71-dev — close the last two audit items (`@embed` alignment, the `ET_REL` blind spot)

The audit's second part left two items "still open": `.rodata` carried
`addralign 1` where GNU ld uses 8, so `@embed` data could not ask for more
than byte alignment; and `regression-symtab.sh`'s `ET_REL` branch had never
run. Both are closed here, with no byte change to any pre-existing program.

**`@embed("path", N)`.** The optional second argument is an integer literal,
a power of two in `1..4096` — exactly `@align(N)`'s rule, 4096 being Aster's
minimum page size. A non-literal, a non-power of two, a value above 4096, a
negative literal, an empty argument and a third argument are each refused with
its own message; `@embed_len` takes no alignment argument. The compiler
already had half the contract: `parseObject` read `rodataAlign` back from the
section header and both linkers padded the merged `.rodata` to it. What was
missing was the producing end — `embedFile` pinned `g.align` to 1,
`layoutObject` forced string-like globals to `a=1`, and `writeObject`
hard-coded both `alignUp(..., 1)` and `sh_addralign = 1`. v0.23.71-dev adds
`Global::align`, `ObjectLayout::rodataAlign` and `SoDynSpec::rodataAlign`,
wires them through `layoutObject()` / `writeObject()` / `build-so` /
`link-so` / `writeSharedObjectDyn()`, and makes the dyn writer reject a
non-congruent `.rodata` address instead of silently declaring a lie. The
default of 1 keeps the old layout byte-for-byte.

One path stays one object (the dedup rule since v0.23.7-dev): a second
`@embed` of the same file with a different request **raises** that blob's
alignment to the maximum, so no include combination is broken by a conflict.

**The `ET_REL` blind spot.** `CASES` has eleven products but only seven
v0.16.0 fixtures were ever committed. The Python loop iterated
`os.listdir(refdir)`, so `so_math`, `so_rtinit`, `obj_globals` and `obj_array`
were built and then never looked at — and both `ET_REL` products were among
them. There is no v0.16.0 tag or commit to regenerate a real reference from,
so the four are committed as an explicitly-labelled **v0.23.71-dev frozen
snapshot** in `tests/baseline/symtab-frozen/`, never passed off as v0.16.0
images. Against that snapshot the `ET_REL` assertion is the honest
section-level invariant (same section set, same header fields, same section
bytes, `.symtab`/`.strtab` present, no `.debug_*`) rather than whole-file
equality, which would be a tautology for a same-version snapshot. The loop now
walks all eleven products, asserts the fixture set is complete and asserts the
`ET_REL` branch ran at least twice; both guards were mutation-tested.

`tests/embed-align-checks.sh` [9/9] is added and registered in `tests/ci.sh`
(`DEFAULT_SUITES` 127 → 128, `CRITICAL` 18 → 19).
`tests/baseline/v0.23.71-dev/example-hashes.txt` is **378 rows**: the 375
unchanged rows of v0.23.70-dev plus the three `embed_align` rows. No reserved
word is added (32 unchanged, `tls` still contextual).

## v0.23.70-dev — close the language gaps (`union`)

The audit's third part listed the language's gaps in order of
cost-effectiveness — `typedef` (1), `const` (2), `void` (3), `char` (4),
`union` (5) — and asked for them to be closed in turn. v0.23.67-dev closed the
first two, v0.23.68-dev the third, v0.23.69-dev the fourth, and this round
closes the fifth. **All five gaps are now closed.**

No image bytes move for the other 124+1 examples: `tests/baseline/v0.23.70-dev/`
is this version's snapshot at **375 rows**, and the byte-baseline layer asserts
all **372 pre-existing rows** are unchanged (the three `union_layout` rows this
round adds are pinned separately by `tests/union-checks.sh`).

### `union` — the struct layout with the offsets overlapped

The audit's prescription was: reuse the struct layout, only overlap the offsets,
for C header interop. That is exactly the implementation. A union stays a
`Ty::Struct` in the type lattice and shares `g_structs` / `g_structIndex`, so it
shares the struct tag namespace (as C does). `StructDef` gains one `isUnion`
bit; `layoutStruct` takes an early branch that sets every `f.offset = 0`, takes
the widest member's alignment and rounds the widest member's size up to it.
Everything else — `emitStructAddr`'s `if (f->offset)` gate (naturally skipped at
0), `tySize` / `tyAlign` / `sizeofTypeValue` / `elemShiftOf`, and the AAPCS64
aggregate classification (`aapcs64Slots` / `structInMemory` / `argBytes`, which
look only at `tyIsStruct(t) && tySize(t)`) — is inherited untouched. A C `main`
therefore links an Aster function taking or returning a union with no shim.

### The three semantics the user confirmed

1. **One-value literal, first member, rest zero.** `U { 5 }` is C's
   `union U u = {5};`. `checkStructLit`, `structConstantImage` and
   `emitStructStore` each fork their value count to exactly one; the constant
   image is `std::vector<uint8_t> raw(sd.size, 0)` so the tail is zero by
   construction, and the run-time store emits `STR XZR/WZR` over the whole
   object (`storeAtT(31, 17, b, …)`) before the single member write. The
   zeroing is behind `if (sd.isUnion)`, so no struct byte can move.
2. **Type punning is allowed.** Writing `q` and reading `w` / `lo` is pure byte
   reinterpretation; there is no active-member tracking, as in C.
3. **A real `DW_TAG_union_type (0x17)`.** `kAbbrUnion = 15` is added to the
   abbrev table **unconditionally** — the linker keeps only the first
   `.debug_abbrev`, so a conditional entry would silently corrupt other
   objects — and `typeRef` selects it via `sd.isUnion ? kAbbrUnion :
   kAbbrStruct`. `tests/debuginfo-decode.py` learns `0x17`.

### The refusals, each with a `union`-worded diagnostic

Zero or multiple literal values, a field type mismatch, an empty union, a
duplicate field, a self-containing union, a duplicate declaration, a name
colliding with a global or a function, a first member that is an array, a union
too large for the 1024-byte limit, a non-literal global initializer, and a
union literal in a non-aggregate slot. The "contains an array field" rule looks
**only at the first member** for a union, so an array in a later member does
not block a literal — a positive witness asserts exactly that.

### The 9-layer suite and the gate

`tests/union-checks.sh` [9/9]: 24 source guards (including the generated
32-word reserved list and the `0x17` decoder entry), a C-ABI interop witness
(Aster `pack` / `widen` linked into a C `main`, qemu exit 0, plus a pure-C
mirror), a 6-case gcc differential, 13 refusals, the shipped example against
`tests/union-layout-twin.c`, coverage counting, six mutations (declaration bit,
value-count fork, XZR zeroing, first-member-only array rule, layout branch,
DWARF tag — each witnessed by a build flip or a product hash change), and the
three baseline rows. Registered in both `CRITICAL` and `DEFAULT_SUITES`:
**126 → 127 suites**. Full gate: 127 suites, 0 failed, APK 3/3.

## v0.23.69-dev — close the language gaps (`char`)

The audit's third part listed the language's gaps in order of
cost-effectiveness — `typedef` (1), `const` (2), `void` (3), `char` (4),
`union` (5) — and asked for them to be closed in turn. v0.23.67-dev closed the
first two, v0.23.68-dev the third, and this round closes the fourth. `union`
stays queued.

No image bytes move for the other 124 examples: `tests/baseline/v0.23.69-dev/`
is this version's snapshot and its byte-baseline layer asserts every
pre-existing row is unchanged (the three `char_return` rows this round adds are
pinned separately by `tests/char-checks.sh`).

### `char` — an unsigned 8-bit type riding on `u8`

`char` is the smallest gap: a character literal already exists (`'a'` folds to
an `i32` since v0.23.50-dev) and the compiler already carries a full unsigned
8-bit type — `u8` — with its own load/store/extend machinery, its own
constant-folding, and its own ABI rules. `char` joins as a thin synonym:
a `Ty::Char` that reuses every `u8` code path (`LDRB`/`STRB`, `UXTB`, one-byte
size/align, zero-extension on load). Because it is `u8` underneath, `char` is
byte-for-byte ABI-identical to C `unsigned char`.

`char` is a distinct spelling from the character *literal*: `'a'` is a
`TK::Char` token (a value, folded to `i32`), while `char` is a `TK::CharType`
keyword that names the type — the audit line "char literal already lands, add a
`Ty::Char`" is exactly this split. `char` widens losslessly to any wider integer
(so `let w: i32 = c;` is allowed), a narrower narrowing (`char = 300`,
`char = -1`) is refused with `does not fit in char`, and a compile-time
constant still assigns when `initializerFits`, so `char(300)` truncates to 44.
`char` is first-class everywhere `u8` is — local, global, `const`, array
element, struct field, parameter, return type — and `char(x)` is a legal
narrowing cast.

### The refusals, Aster's own (stricter than C)

C only *warns* on out-of-range narrowing of `unsigned char`, so gcc does not
reject these; they are pinned here as Aster's stricter rule, each by its exact
message: `does not fit in char` (local/global/`const`/assignment initializers,
and folded expressions like `300 + 1`), `expected char, got i32` (a return or
struct-field or parameter that would need a silent truncation), and `case value
does not fit the switch subject type` (a switch over a `char`).

### Why this round, and the C-ABI point

`char` is the model of C `unsigned char`, so the most valuable check is a real
cross-language link: an Aster `char`/`i32` function is compiled to an object and
linked into a C `main` that calls it; under qemu the hybrid exits 0, exactly as
a pure-C twin does. The Aster `char` function's ABI — argument truncated to a
byte in `W0`, return `UXTB W0`, one-byte struct fields and array strides — is
C's, so no shim is needed on either side.

### The suite

`tests/char-checks.sh` is nine layers: strict build; 15 source guards pinning
every piece of the feature plus the reserved-word list (now 31 words, `tls`
still a context keyword); a C-ABI interop witness (C `main` links an Aster
`char` fn, runs under qemu, exits 0); a gcc differential over six cases; an
11-entry refusal matrix; the shipped example `examples/char_return.ast` against
its C twin; coverage counting; six mutations; and the byte baseline pinning the
three `char_return` rows. Evidence in `validations/VALIDATION-v0.23.69-dev.md`.

## v0.23.68-dev — close the language gaps (`void`)

The audit's third part listed the language's gaps in order of
cost-effectiveness — `typedef` (1), `const` (2), `void` (3), `char` (4),
`union` (5) — and asked for them to be closed in turn. v0.23.67-dev closed the
first two; this round closes the third. `char` and `union` stay queued.

No image bytes move for the other 123 examples: `tests/baseline/v0.23.68-dev/`
is this version's snapshot and its byte-baseline layer asserts every
pre-existing row is unchanged (the three `void_return` rows this round adds are
pinned separately by `tests/void-checks.sh`).

### `void` — a return-slot property, never a value

`void` is the one gap that is *subtractive*: it names the absence of a result,
not a new thing to compute. The compiler gains a `Ty::Void`, and `parseType`
accepts the `void` keyword only behind `needType`'s `allowVoid` gate — a
function's `->` return and a `fn` type's `->`. Everywhere else `void` is
refused with `void is only a function return type`:

- as a parameter type (`fn f(a: void)`);
- as a local variable type (`let x: void`);
- as a struct field;
- as a type alias (`type V = void` is refused with `a type alias cannot be void`).

A `void` function still gets a prologue, an epilogue, and the same AAPCS64 ABI
as any other function — it takes arguments, loops, and calls other functions
for their effects. The only rule that moves is the fall-through check: a `void`
function may reach the end of its body without a `return` (there is no value to
be missing), while a value-returning function must still definitely return.

### The refusals, singly located

- `return e;` in a `void` function — refused at Sema with `cannot return a value
  from a void function` (and, defensively, by the integer return path's
  `checkValue`, so disabling one still leaves the other);
- a `void` result used as a value — `let x = f()`, `return f()`, `g(f())`, and
  `f() + 1` — refused because `tyAssignable(_, Void)` is false (`got void`),
  except the operand form `f() + 1`, which `isVoidUsingOp` catches first with
  `a void value cannot be used in an expression`;
- `type V = void` — refused at the alias declaration with `a type alias cannot
  be void`.

Five of these have a C twin gcc refuses (the `void`-as-value ones, plus the
`void`-as-type ones where gcc agrees `void` is not a complete object type); the
rest are Aster-only.

### Why this round, and the C-ABI point

`void` is the missing piece that lets Aster code call, and be called by, C
functions that return nothing — the most common shape in any C library. The
suite proves it with a real cross-language link: a C `main` is compiled, linked
against an Aster-provided `void` function, and run under qemu, exiting 0. The
Aster `void` function's ABI — argument in `W0`, no value returned — is exactly
C's, so no shim is needed on either side.

### The suite

`tests/void-checks.sh` is nine layers: strict build; 24 source guards pinning
every piece of the feature plus the reserved-word list (now 30 words, `tls`
still a context keyword); a C-ABI interop witness (C `main` links an Aster
`void` fn, runs under qemu, exits 0); a gcc differential over five cases; an
11-entry refusal matrix; the shipped example `examples/void_return.ast` against
its C twin; coverage counting; six mutations; and the byte baseline pinning the
three `void_return` rows. Evidence in `validations/VALIDATION-v0.23.68-dev.md`.

## v0.23.67-dev — close the language gaps (`type` and `const`)

The audit's third part listed the language's gaps in order of
cost-effectiveness — `typedef` (1), `const` (2), `void` (3), `char` (4),
`union` (5) — and asked for them to be closed in turn. This round closes the
first two; `void` stays queued.

No image bytes move: all 123 examples compile to the same bytes as
v0.23.66-dev, so `tests/baseline/v0.23.67-dev/` is this version's snapshot and
the byte-baseline layer asserts every pre-existing row is unchanged.

### `type Name = T ;` — a type alias, not a new type

A `Ty` is a `(kind, index)` pair with no room for a spelling. There is no
`Ty::Alias`: `typeAliasOf` hands `parseType` the underlying `Ty` the moment the
name is read, so the alias is gone before layout, Sema or codegen ever run.
Two names for `i32` are `i32`; a value of one is a value of the other. Only the
spelling was ever abbreviated.

The one thing a `Ty` cannot carry — a function signature — travels in the alias
record (`TypeAlias{ Ty ty; bool isFunc; FuncSig sig; }`) and is handed back at
every use through `pendingFuncType`/`pendingFuncSig`. That is what makes
`type Op = fn(i32) -> i64;` a *real* signature at every declaration that names
it. Without it `op` is a bare `ptr` to a function, the result is read at `i32`
width, and a 64-bit answer comes back truncated (the `alias_fn_i64_ret` case:
22 instead of 11).

An alias cannot stand for an array (`i32[4]` is a declaration form, not a type)
and is not a cast spelling (`T(x)` is the type keywords alone, so an identifier
there stays a call). The declaration is refused when the right-hand side is not
a type, when the name is already taken (by another alias, a struct, or a global
variable), and when it is used before it is declared.

### `const x : T = e ;` — a read-only binding

At file scope and in a function body, a const is a `let` whose `isConst` bit is
set in the `Binding` (locals) or in `constGlobals` (globals). One question —
`isConstName` — answers for every store site, so the five refusals cannot drift
apart:

- `x = e` and `x += e` and `x++` (all rebuilt as `x = x op e`) at the
  assignment site, local and global;
- `a[i] = e` at the element-store site — a const *array* is read-only element by
  element, not only as a whole;
- `s.f = e` at the field-store site — the store lands in one field of the
  binding, so the *base* `s` is refused;
- `&x` at address-of, because an Aster `ptr` carries no read-only bit of its own
  and `*p = v` would be the one way back in.

A const must be given a value; reading one is reading a `let`. The guarantee is
the compiler's, not the image's — a const global occupies the same `.data`
bytes a `let` global does.

### The two refusals gcc does not share

C hands out a `const int *` happily, because its type system can say "pointer to
const" and `*p = v` stays forbidden there too. Aster's `ptr` cannot, so refusing
`&const` is the one refusal this round records as Aster's alone rather than
pretending gcc agrees. Every other refusal in the matrix has a C twin gcc
refuses as well.

### The suite

`tests/alias-const-checks.sh` is nine layers: strict build; 26 source guards
pinning every piece of both features plus the reserved-word list (now 29 words,
`tls` still a context keyword); an independent reader that expands every alias
out of the source by hand and requires **byte-identical** output — byte equality
is the proof the alias is a spelling and not a type; a gcc differential over ten
cases; a 16-entry refusal matrix; the two shipped examples against their C
twins; coverage counting; six mutations; and the byte baseline. Evidence in
`validations/VALIDATION-v0.23.67-dev.md`.

## v0.23.66-dev — the parts of an ELF image nobody runs

`audits/AUDIT-v0.23.61-dev.md`'s second part listed seven ELF/linker findings marked
「待验」— located by reading the source, **never reproduced**. v0.23.65-dev took
the two that were already known (the `.eh_frame` page alignment and the
`kRelTlsOff` truncation). This round reproduces the rest: five real defects,
one defensive gap, and one item where the audit itself was wrong.

Only `.so` bytes move, and only inside the section header table: every one of
the 121 examples builds to a file of exactly the same length, differing in at
most four bytes.

### A relocation that reads past the end of `.text`

`kRelTlsOff` fills a `MOVZ`/`MOVK` **pair** — eight bytes, two instructions —
but `parseObject` proved only four:

```cpp
if(r.offset>result.text.size()||result.text.size()-r.offset<4||r.offset%4)
    throw Error(input+": relocation offset is out of bounds or unaligned");
```

Four bytes of `.text` in bounds satisfies that check and does **not** satisfy
the fill, which reads `text[patch+4 .. patch+7]` and then writes it. A
relocation pointing at the last four bytes made both go past the end. ASAN, on
a hand-made object:

```
==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x50d000000198
READ of size 1 at 0x50d000000198 thread T0
    #0 resolveRelocations src/aster.cpp:9071
0x50d000000198 is located 0 bytes after 136-byte region
```

No object Aster itself writes puts a pair there, but `parseObject` is the
reader for anything handed to `link-*`, and reading past a `std::vector` is
undefined whether or not it is reachable today. The footprint is per-type now:

```
error: /tmp/t.o: relocation at offset 132 needs 8 bytes of .text and
only 4 remain
```

### Four section-header fields

| Field | Was | Now | Authority |
|---|---|---|---|
| `.symtab` `sh_info` (with `-g`) | `1`, with a local `STT_SECTION` symbol written in the middle of the globals | the first global index | `readelf`: *"local symbol 2 found at index >= .symtab's sh_info value of 1"* |
| `.hash` `sh_entsize` | `0` | `4` | GNU ld prints `04`; the table is `uint32[]` |
| `.rela.plt` `sh_info` | `0` | `.got.plt`'s index | GNU ld — see below |
| `.bss` / `.tbss` `sh_offset` | the end of whatever was written last | `sh_addr` − the segment's delta | GNU ld: its `.bss` reads `Off 0x10038` / `Address 0x20038`, and `0x10000` is exactly its `PT_LOAD` delta |

The `-g` symbol order needed the section symbol to move to slot 1, right after
the null entry, with the globals starting after it — so `.symtab` carries
`sh_info = symBase` rather than a constant.

The NOBITS pair is the one that changes what a reader sees: with a thread-local
block present, `.bss`'s address sits past `.tbss` (which owns address space but
no file bytes) while its offset stopped at the end of RELRO.

### Where the audit was wrong

It said `.rela.plt`'s `sh_info` should name `.plt`. GNU ld names
**`.got.plt`** — on a `ld`-linked `.so`, readelf shows `Inf 20` where `.plt` is
section **8** and `.got.plt` is section 20. That is right, too: a
`R_AARCH64_JUMP_SLOT` fills a slot in the GOT, not a stub in `.plt`. The
suite's GNU ld differential asserts the invariant on `ld`'s own output first,
so the fix follows the tool rather than the guess — the same correction the
page-size suite needed last round, where the *assertion* was wrong rather than
the code.

`.gnu.hash` is recorded as **not** a defect: it carries `sh_entsize 0` and so
does GNU ld's. The suite asserts 0 there too, to stop a later round "fixing" it.

### One defensive gap

The PLT's `ADRP x16` truncated its 21-bit immediate with no range check, while
`resolveRelocations` applies exactly that check (`±2^20` pages) to the same
instruction everywhere else. Unreachable today — `.plt` and `.got.plt` sit tens
of bytes apart — but the two paths should not disagree, so the PLT refuses
now. Pure `.tbss` objects also got their alignment back: `maxTlsAlign` was only
updated from `tdataAlign`, so a block whose thread-locals were all
zero-initialized contributed nothing to where the merged block had to start.

### New resident suite

`tests/elf-metadata-checks.sh` (9 layers), registered in `tests/ci.sh`:
strict build, 21 source guards, an independent reader (`readelf` for what it
can say, a decoder for what it cannot — `readelf` will not tell you the
offset/address delta of the segment a NOBITS section belongs to), a **GNU ld
differential** that runs the same invariants over two `ld`-linked `.so`s so
"right" is fixed from outside the project, a refusal matrix under an **ASAN
build** (the tampered object must be refused with no sanitizer report — a
refusal that came from luck would not do), qemu witnesses that the corrected
images still load and run, coverage counting, three mutations, and the byte
baseline.

## v0.23.65-dev — where the layout arithmetic runs out

`audits/AUDIT-v0.23.61-dev.md` items 9 and 10. Both turned out to be the same defect
wearing two costumes: a layout number that **silently wrapped** instead of
refusing. No byte change — every example compiles to what it compiled to in
v0.23.64-dev; what changed is which programs are accepted.

### A thread-local offset that did not fit the instruction carrying it

Local-exec TLS addresses a variable as `TPIDR_EL0 + offset`, and the offset
travels in the immediate of a `MOVZ X17,#imm16` / `MOVK X17,#imm16,LSL#16`
pair — 32 bits. The relocation that fills it computed

```cpp
const uint32_t val=uint32_t((target-tlsVaddr)&0xffffffffu);
```

and a mask is not a check. A variable at offset 2^32 was moved to offset 0,
onto whatever thread-local lived there. Reachable with a 10 KB source: 513
declarations of `tls let gN: i64[1048576] = 0;`. The observable consequence is
not a crash but a wrong answer — `g512[0] = 1; return i32(g0[0]);` returns
**1**, because the write and the read address the same eight bytes. One stride
less (512 declarations, last offset `0xFF800000`) still works, and that is now
a witness rather than a coincidence.

The mask is gone; the check is at the point of the lossy conversion, and it
names the variable, the offset and the ceiling:

```
error: thread-local variable '__aster_tls_g512' sits at offset 4294967296 in
the thread-local block, which does not fit the 32-bit MOVZ/MOVK pair a
local-exec access carries (limit 4294967295)
```

### A struct whose size wrapped to zero

`layoutStruct` accumulated field offsets in a `uint32_t` and the 1024-byte
limit was checked *after* the loop. A struct of 8192 fields of `L1[512]` —
`L1` being 1024 bytes — reaches `8192 × 524288 = 2^32` exactly, which wraps to
**0**, and 0 is not `> 1024`. So the compiler accepted a 4 GiB struct, reported
`sizeof` as 0, and laid every field over whatever the zero-size slot happened
to sit on. A 4195-field variant (`L1[1000]`) wrapped to 712704 and was refused
with a size that had never existed — a diagnostic that named a number no part
of the program held.

The accumulation is 64-bit now, and the limit is enforced **while the fields
are placed**, so there is no window in which a nonsense size is held at all.
The message names the field that crossed:

```
error: struct Big is too large: field 'f0' reaches offset 524288 (limit 1024 bytes)
```

That required `kMaxStructSize` to move to namespace scope, because the check
now lives in `layoutStruct` rather than in its caller — the caller passes its
declaration token in, so the refusal still carries `at L:C`. A 32-bit span
ceiling guards `f.offset` independently, so raising the size limit later cannot
quietly reintroduce the wrap. The final round-up is still asserted, though with
`kMaxStructSize = 1024` and every alignment a divisor of it, the per-field
check has always fired first — the invariant is kept because it is the one that
says what `s.size` is, not because it currently fires.

### Item 9's other half was measured, and it is sound

`.so` `.eh_frame` page alignment was the audit's first priority for Android
15+ 16 KB-page devices. It is fine — and finding that out corrected the suite
that was supposed to be checking it. `tests/page-size-checks.sh` asserted that
every `PT_LOAD` *starts* on a page boundary. The contract is **congruence**:
`p_vaddr == p_offset (mod p_align)`, which is what a loader needs, since it
mmaps from `p_vaddr & ~(page-1)` at file offset `p_offset & ~(page-1)`. GNU ld
settles which reading is real — `gcc -shared -fPIC -Wl,-z,max-page-size=16384`
emits a second `PT_LOAD` at off `0x3e30` / vaddr `0x7e30` with `p_align
0x4000`: congruent, not start-aligned. At the default 4 KB it is congruent mod
`0x1000` and *not* even mod `0x4000`, which is precisely why `--page-size`
exists.

The stronger assertion could never have failed, because no image in the corpus
carried a `.eh_frame`: `build-so -g` at 16 KB emits a fourth segment at
`0x10840`, which is congruent but not start-aligned. The matrix now runs with
`-g` as well (24 images instead of 12), the assertion is congruence, the suite
asserts that `-g` really does add a segment (so the paragraph above stays
true), and the GNU ld differential is asserted beside it so the correction
cannot rot into "anything goes".

### New resident suite

`tests/layout-boundary-checks.sh` (9 layers) and its C twin
`tests/layout-boundary-twin.c`: strict build, source guards pinning both
ceilings, 7 qemu witnesses (including the last thread-local offset the pair can
carry, and the four struct layouts unchanged by the new accumulation), a 6-case
C differential, a 6-refusal matrix, coverage counting on both sides, a
3-mutant layer, the 360-row byte baseline, and one shape through all three
modes. The twin is explicit about what it does *not* twin: reproducing a 4 GiB
thread-local block in C would ask a C compiler for a 4 GiB per-thread
allocation, and the property under test belongs to Aster's own code sequence.
The three mutants withdraw one ceiling each and must be caught by a program the
real compiler refuses — including one that restores the defect exactly (32-bit
accumulator **and** no per-field check, so the only remaining check runs on a
size that has already wrapped).

## v0.23.64-dev — every suite runs: the orphan gate's blind spot

No compiler change, and no byte change. This round is about the gate.

### An orphan suite was defined by a naming convention

`tests/ci-protocol-checks.sh` decided whether a suite was orphaned like this:

```sh
for f in "$ROOT"/tests/*-checks.sh; do
    printf '%s\n' "$registered" | grep -qxF "$(basename "$f")" || orphans="$orphans $b"
done
```

`tests/*-checks.sh` is a convention, not a property. Four scripts in
`tests/` fail that glob, so the gate has never seen them:

| script | what it is | first run |
| --- | --- | --- |
| `c-ptr-memory-structural.sh` | the structural twin of `e2e-c-ptr-memory.sh` — `.so` exports and `LDR/STR W` encodings | PASS |
| `e2e-so-scope.sh` | DSO symbol scopes, loader recovery, close-order and lifecycle, executed through the target toolchain | PASS (SKIP without an AArch64 `HOSTCC`) |
| `regression-symtab.sh` | the v0.17.0 proof that the source-level symbol table is append-only | **FAIL** — see below |
| `smoke.sh` | the local driver `FEATURE_STATUS.md` credited with covering 32-argument calls, arithmetic, comparisons, `while`/`break`/`continue` and `build-elf` | driver |

The gate now enumerates every `tests/*.sh` and subtracts an explicit
allowlist, so a new script is either registered or declared here with a
reason: `host-toolchain-probe.sh` and `guest-libc-alias.sh` (sourced as
libraries), `run-aarch64.sh` and `ci.sh` (the qemu prefix and the runner
itself), `run-on-device.sh` (needs a real target), and `smoke.sh`. Verified
by adding a throwaway `tests/zzz-orphan-probe.sh`: the gate fails, and passes
again once it is removed.

A driver is only allowed to stay unregistered while **everything it invokes is
registered** — now asserted, so "it is just a driver" cannot become a way to
add a suite nobody runs.

### The one that failed: a frozen reference, not a regression

`regression-symtab.sh` asserted that each product's loaded image still matches
a committed v0.16.0 fixture byte for byte. Two products differ:

- `examples/hello.ast` — `str w0,[sp,#4]` / `ldr w1,[sp,#4]` became `#8`;
- `examples/pie_global_rw.ast` — a spill moved from `str w0,[sp,#4080]` to
  `str x0,[sp,#4032]`.

Both are the documented 8-byte scalar slot (`ARCHITECTURE.md`: "Scalars occupy
one 8-byte slot each (`slot*8` byte offsets)"), which arrived with the wide
integers of v0.23.2-dev. Not a regression, and regenerating the fixtures would
have hidden the change instead of recording it.

That assertion was never what the suite is named for, and an exemption list
would only grow — every later legitimate frame change would have to be added
to it by hand. So it is replaced by the invariant the suite exists to hold and
which still holds everywhere: **the section table is append-only**. The
program headers are already compared field by field; what is added is that
`e_shoff` begins at or after `p_offset + p_filesz` of the last `PT_LOAD`, so
`.symtab`/`.strtab`/`.shstrtab` can never sit inside bytes the program writes
to.

Two smaller repairs came with it: the suite required a pre-built `./aster`
instead of building its own (no other suite does that, and a fresh checkout has
none), and the committed fixtures cover 7 of its 11 cases — the four `obj_*`
and `so_*` ones were never committed, so its `ET_REL` branch (byte-for-byte
identity) has still never executed. That gap is recorded rather than papered
over: regenerating v0.16.0 objects would need a v0.16.0 compiler.

### The claim that pointed at a suite that never ran

`FEATURE_STATUS.md` credited five capabilities to `smoke.sh`. Four had real
coverage elsewhere and now say so (32-argument calls →
`e2e-c-abi-32-args.sh`; arithmetic → `operator-checks.sh` and
`precedence-checks.sh`; comparisons → `bool-checks.sh`; `build-elf` →
`write-output-checks.sh`). The fifth was a genuine hole:

> no resident suite had an executed `while` loop with an **unlabeled**
> `break;` or `continue;`. Every case used the *labeled* form (`break outer;`,
> from the switch round) or put `continue;` inside a `switch`.

Three witnesses now live in `tests/condition-checks.sh` [3/9]: `while` +
`break;` (5), `while` + `continue;` (18), and a nested loop whose unlabeled
`break;` leaves only the inner loop while the outer counter still reaches 3
(33) — the case that distinguishes the two forms at all.

---

## v0.23.63-dev — semantic strictness: the audit's P1 batch

The second batch of `audits/AUDIT-v0.23.61-dev.md`, and a different kind of defect
from the first. The P0 round was "computes the wrong answer"; this one is
"answers the wrong thing about a program" — a legal program refused, an
illegal one accepted. Quieter, and correspondingly harder to notice. No
language change and, unusually for a round that touches Sema, **no byte
change**: every one of the 121 examples compiles to exactly the bytes
v0.23.62-dev produced.

### A legal program no longer aborts the compiler

`let c: i64 = (a + b) << 2;` on two `i64` operands died with `TypedIR MISMATCH
kind=25` (kind 25 is `Shl`). The TypedIR contract asserts that Sema's type for
a node agrees with Codegen's, and the arithmetic family is exempt because Sema
types it `i32` while Codegen promotes to the operand width — but the exemption
listed `Add/Sub/Mul/Div/Neg/Mod/BitAnd/BitOr/BitXor` and never the shift
family or `BitNot`. They join it.

The root cause is left alone on purpose: unifying `typeOf` with `exprType`
would change what Sema accepts, and that is a decision of its own rather than a
bug fix. It is recorded as the next P1 item.

### enum: nominal isolation reaches a comparison, and one predicate guards the range

- **Two enums compare only when they are the same enum.** The comparison branch
  refused a `ptr` and a struct and let everything else through, and
  `tyIsInteger` counts an enum as an integer — so `c == f` between a `Color` and
  a `Fruit` compiled and answered true. Two enums now compare only at equal
  `sid`; an enum still compares against an `i32`, whose storage it shares; every
  other integer width is refused, as it is in an assignment. `tests/enum-checks.sh`
  had written the defect down as an expectation ("distinct enums, same value,
  compared" — returning 1); that case is a refusal now, which is the suite doing
  its job a round late.
- **One predicate guards the enum range.** `enumValueFits` is asked at the three
  places a value becomes an enum: an explicit `= value`, the auto-increment
  (`next = val + 1`, which had no check at all — `enum E { A = 2147483647, B }`
  produced `B = 2147483648`), and a constant assigned into an enum slot
  (`initializerFits` had no `Ty::Enum` case and fell through to `return true`,
  so `let c: Color = 4294967296;` was accepted and truncated). One predicate
  because three places asked the same question and each used to answer "yes".

### No implicit narrowing, wherever a value is bound

`fn f() -> u8 { let x: i64 = 300; return x; }` compiled and returned `44`.
`checkArgument` had always refused the same narrowing at a call — the language
disagreed with itself about its own rule. `tyAssignable` now covers a `let`, a
local assignment, a global assignment and a return, with the same message
telling you to write the cast.

A store through a subscript or a field is deliberately left as it was.
`bootstrap/aster.ast` — the program the self-hosting loop recompiles with its own
output — stores an `i64` instruction word into an `i32[262144]` stream
(`textw[textlen] = w;`), and the bootstrap subset's parser rejects every type
keyword in operand position, so there is no cast to spell that truncation with;
tightening those two sites would break self-hosting with no way to fix the
source. The exemption is a named parameter (`checkValue`'s `refuseNarrow`), and
the honest fix is to give the bootstrap subset a cast.

The one place the change *is* visible in the self-host is
`data_size = align_up(data_size, w)` — an `i64` result landing in an `i32` slot,
twice. It now calls a new `align_up32`, so the arithmetic happens at the width the
slot is and nothing truncates at all.

**An arithmetic result is exempt, and the exemption is the interesting part.**
Sema answers `Ty::I32` for every arithmetic node (the placeholder the TypedIR
exemption exists because of), so a naive check refuses
`fn add_u8(a: u8, b: u8) -> u8 { return a + b; }` — legal since narrow types
were introduced, and shipped in `examples/narrow_so.ast`. `semaTypeIsPlaceholder`
names the class and exempts it: the strict rule applies to a value that carries a
width of its own — a variable, a field, a call, a literal — and an arithmetic
result keeps its historical treatment until the two resolvers are unified.

A constant that does not fit its slot is still diagnosed as a range problem
first (`local initializer does not fit in u8: x (300)`), because that says more
than "the slot will not take an i32".

### Tests

- **`tests/type-strictness-checks.sh`** (9 layers, registered in `DEFAULT_SUITES`
  and `CRITICAL`). It is **two-sided on purpose**: a suite for this kind of
  defect that only refuses would pass by refusing everything, and one that only
  accepts would not be testing a rule at all. [3/9] 17 witnesses prove the
  strictness did not break a program that has always compiled (this layer is
  what caught the first draft of the narrowing fix); [5/9] 13 refusals, each
  asserted against its own diagnostic; [4/9] a 9-case gcc differential
  (`tests/type-strictness-twin.c`) over the accepting half, with a header that
  says why the refusing half has no twin — C accepts an implicit narrowing with
  a warning; [6/9] counts **both** sides; [7/9] six mutants, and because two of
  the rules refuse and four admit, the layer asserts both directions (`mutant_accepts`
  and `mutant_refuses`) — a mutant that agrees with the real compiler has not
  been tested, whichever way it agrees.
- `tests/enum-checks.sh`: the cross-enum case moves from legal to refused and
  gains four more (cross-enum `!=`, enum vs `i64`, auto-increment past `i32`, a
  constant past `i32`); its witness count is preserved by an enum-vs-`i32` case.
- **Byte baseline.** Zero rows change. `tests/baseline/v0.23.63-dev/` is the
  previous snapshot under this version's name, and the suite's [8/9] asserts the
  288 pre-existing rows are byte-identical — which is the round's claim, made
  mechanically: it answers questions about programs, not about bytes.
- Five version guards bumped to `0.23.63-dev`. Evidence in
  `validations/VALIDATION-v0.23.63-dev.md`.

## v0.23.62-dev — evaluation order and operand width in codegen

Round driven by the full source-level audit recorded in `audits/AUDIT-v0.23.61-dev.md`:
four P0 defects, each confirmed by execution on qemu with a control group, all
of them in codegen's handling of **when an operand is evaluated** and **at what
width**. No language change; no new surface.

### The shared root mechanism

`X16` is the register codegen parks a destination address in: `emitIndexAddr`,
`emitStructAddr` and `emitElemAddrField` all leave the address they computed in
`X16`, and the store that follows writes through it. Evaluating an operand is
not inert with respect to `X16` — materializing a **global**'s address
(`emitGlobalAddress`) writes `X16` too. So any store that evaluates its
right-hand side *after* computing its address silently retargets itself at
whatever global the right-hand side happened to mention. Two of the four
defects are exactly that, and the other two are the same story told about
width: an operand generated at the default width instead of its own.

### The four fixes

- **A multi-dimensional scalar element store generates the value before the address** (`Stmt::IndexAssign`, the `s.idx->k==Expr::Index && s.idx->name.empty()` branch). It used to run `emitIndexAddr` first and `gen(*s.expr)` second, so `arr[i][j] = g` — with `g` a global — stored into the global's address instead of the element's. Now: `int v=gen(*s.expr,elem); emitIndexAddr(*s.idx); emit(storeGlobalT(v,elem)); releaseTemp(v);`. The **struct** branch of the same `if` keeps addressing first, and the comment says why: `emitStructStore` parks the destination in the frame and reloads `X16` per field, so it never holds an address across the value's evaluation. Splitting that branch out is the reason the fix is a two-line reordering rather than a rewrite.
- **A struct field's array subscript is evaluated before the field's base address** (`emitElemAddrField`). It called `emitStructAddr(fbase)` and then `gen(index)`, so `s.xs[f()]` or any subscript that touches a global overwrote the base it had just computed. Now `gen(index)` runs first, then `emitStructAddr`, then `emitBoundsCheck` and `emitElemIndex` — the order `emitIndexAddr` already documents and uses for the non-field case.
- **`*p = -5` on a `ptr<i64>` stores `-5`** (`Stmt::DerefAssign`). The value was generated with the default `i32` width, which sign-extends a negative into the low half, and then stored with a 64-bit `STR` — writing `4294967291`. Now `int value=gen(*s.expr,elem);`, at the element's own width, the way `Let`, `Assign`, `FieldAssign` and `IndexAssign` already do.
- **An integer→`bool` cast compares at the operand's own width** (`gen(Cast)`). It always emitted a 32-bit `CMP`, so a 64-bit source whose low half is zero — `0x1_0000_0000`, or any `i64`/`u64` multiple of `2^32` — was read as `false`. Now `emit(tyIs64(from)?cmpZeroX(a):cmpZero(a));`, the width `emitCondition` has always picked this way.

### Tests

- **`tests/eval-order-checks.sh`** (9 layers, registered in `tests/ci.sh` both in `DEFAULT_SUITES` and in `CRITICAL`). Its spine is an **operand-kind matrix** rather than a list of shapes: every fixed store form is exercised with a constant, a local, a global and a call on the right-hand side, because the defect is a property of the operand's *evaluation*, not of the shape. Layers: [1/9] strict `-Werror` build; [2/9] 5 source guards pinning the version and each of the four fixes; [3/9] 19 qemu witnesses, each a distinct exit code; [4/9] 9 gcc differential cases against `tests/eval-order-twin.c`; [5/9] a 4-rejection matrix proving the array bounds checks still fire after the reordering (a reordering that moved the bounds check after the store would be a new bug); [6/9] coverage counting (≥19 witnesses, ≥4 refusals) so a shrunken corpus cannot pass vacuously; [7/9] a 4-mutant layer, each mutant restoring exactly one defect — `m1`/`m2` swap the two orderings back, `m3` drops the `elem` width from the deref store, `m4` restores the 32-bit `CMP` — with `cmp -s` asserting the mutant really changed the source; [8/9] byte baseline over the 288 pre-existing rows; [9/9] the four fixed shapes through `build-elf`/`build-so`/`build-obj --pic`.
- **`tests/eval-order-twin.c`**: the C differential twin — the same nine cases written in C with `int64_t`/`struct S { int32_t xs[4]; }`, so "Aster agrees with gcc" is a measured fact rather than an argument. Cases `A2 A3 A6 B2 B5 C1 C3 D2 D4`; the twin exits with the case value.
- **Byte baseline.** Three examples changed bytes in all three modes — `array_address`, `multi_dim_array`, `struct_array_field`, 9 of 360 rows — which is the fixes being visible. `tests/baseline/v0.23.62-dev/example-hashes.txt` freezes the new snapshot; every row that changed went hash→hash, none hash→`FAILED`, and the eight suites carrying `FILTER` lists already exclude all three names, so no suite sees an unexpected row count.
- Four version guards bumped to `0.23.62-dev` (`enum-checks.sh`, `integer-cast-checks.sh`, `literals-checks.sh`, `cast-conversions-checks.sh`). Evidence in `validations/VALIDATION-v0.23.62-dev.md`.

## v0.23.61-dev — `enum` plus correctness and security hardening

### Enumerations

- **A new nominal type, `enum Name { … }`, carrying named `i32` constants.** Aster already had every integer width, structs, and pointers; enumerations close the last gap in the *scalar* type vocabulary with a C-style completion: `enum Color { Red, Green, Blue }` names three `i32` constants (`0, 1, 2`), `enum Dir { North=10, East=20, South=-1 }` allows explicit values (any compile-time integer `constantInteger` can fold, so `= -1` works), enumerators auto-increment from `0`, a trailing comma is allowed, at least one enumerator is required, and the enumerator namespace is global (a duplicate enumerator, or an enumerator name reused across two enums, is refused).
- **Enumerators are real `i32` constants.** `primary()` rewrites an `Ident` that names an enumerator into a `Num` of that value (flagged `enumConst`) *before* any other interpretation, so `Red + Green` is plain `i32` addition and `Red == Green` a plain `i32` comparison — the values flow through the existing integer machinery unchanged.
- **The enum type is nominal — stricter than C.** `enum Color` and `enum Dir` are different types even when their values coincide. `tyAssignable` gained an enum branch (resolved ahead of the `Ptr`/`Bool` gates, right after the identity short-circuit): `enum<->enum` is allowed only for the **same** `sid`; `enum <- i32` is allowed only from an `i32` **constant** that `initializerFits` (so `let c: Color = 99;` compiles if it fits, but `let c: Color = someVar;` does not — a variable is not a compile-time constant); `i32 <- enum` is **free** (an enum value is already `i32`); everything else (cross-enum, `enum <- i32 variable`, `enum <- ptr/bool`, `ptr <- enum`) is refused. This also closes a real gap: `checkStmt`'s `Let`/`Assign` scalar paths had previously bypassed `tyAssignable` and only scatteredly rejected `ptr`/`bool`, so a cross-enum assignment or an `i32` variable into an enum slipped through — both paths now route the enum case through `tyAssignable`.
- **Storage, size, and debug info.** `Ty::Enum` is a new `Kind` inserted *before* `Struct` (so the `enum Kind { I32,` prefix and `Struct };` suffix guards the struct suites pin are untouched), carrying its enum `sid`; `Ty::ofEnum(id)` mirrors `ofStruct`. `tyIsInteger` now includes `Ty::Enum`, so an enum value is a legal `if`/`while` condition (zero vs non-zero) and a legal arithmetic operand alongside `i32`; `tySize`/`tyAlign` land on `default: 4`, so `sizeof(Color)` is `4` and codegen treats the slot as signed 32-bit throughout. The DWARF emitter names each enum with `DW_TAG_enumeration_type`, `DW_AT_byte_size 4`, `DW_AT_type_encoding 0x05` (signed).
- **Tests.** `tests/enum-checks.sh` (9 layers: strict compile, source guards, 9 qemu witnesses each returning a distinct exit code — auto-increment, explicit values, negative, enum→i32, i32-const→enum, arithmetic, sizeof, comparison, distinct-enums-equal — the `examples/enum_demo.ast` gcc differential via `tests/enum-demo-twin.c` (exit 255), a 5-rejection matrix, a coverage count ≥ 9, a 2-mutant layer each losing exactly one rule and caught by a named case, the byte baseline with `enum_demo.ast` in the pre-existing set, and an end-to-end `examples/enum_demo.ast` exit 255). The ten byte-baseline suites gained `^enum_demo\.` filters (the three whole-baseline suites balance the new rows directly), and the three `0.23.60-dev` version guards were bumped to `0.23.61-dev`. Registered in `tests/ci.sh`. Evidence in `validations/VALIDATION-v0.23.61-dev.md`.

### Correctness and security hardening

- **One width rule in codegen.** Call-clobbered temporaries are spilled and restored at their real width (`STR X`/`LDR X` for 64-bit values and pointers, `STR W`/`LDR W` otherwise), and the same decision is shared by expression temporaries, syscall argument staging and the `write` builtin. A narrow struct return stores exactly `tySize` bytes instead of a full 8-byte `STR X`, `u8`/`u16` returns are truncated at the call boundary, and dereference/assignment pick `LDRB`/`LDRH`/`LDR`/`LDRSW`/`LDR X` and `STRB`/`STRH`/`STR`/`STR X` from the pointee type. Global assignment now applies the same pointer rules as local assignment, and `u32` literals are bounded to their 32-bit range.
- **Front-end robustness.** Syntax parsing is guarded at depth 256, expression/Sema/codegen walks at 2048, includes detect cycles through their resolved canonical path, and `INT64_MIN` division, zero divisors and oversized array dimensions produce diagnostics instead of UB or stack overflow.
- **Untrusted APK input.** `readZip` cross-checks every local-header name against the central directory and rejects NUL or unsafe names; `verify-apk` requires v1 to cover every payload entry, fails closed on compressed entries it cannot digest, consumes every v2 signer sequence completely, and applies size/count limits. `build-apk` validates package, ABI and library names, rejects duplicate resource names and duplicate ZIP entries, and writes `android:debuggable=false` unless `--debuggable` is passed.
- **Crypto and keys.** BigInt `divmod` rejects a one-limb divisor path that could index out of range, shifts by zero/oversized counts are handled, RSA keys below 2048 bits are refused, and debug keys are created through `mkstemp` with mode 0600. The random certificate serial is trimmed to minimal DER, closing a ~1-in-256 case where OpenSSL rejected the generated certificate as `illegal padding`.
- **Linker.** Signed relocation addends are checked for overflow and underflow, `ADD_LO12` is restricted to its type, `__aster_tls_block` markers are validated for shape, location, offset and extent, input `R_AARCH64_TLS_TPREL64` is refused explicitly, one CIE per link is enforced, section alignment is capped at 64 KiB, `_start` must be a `.text` function, and the layout is `.data | .tdata | .tbss | .bss`, which also keeps `.bss` out of the file when TLS is present. Object emission now aligns a global by its type's natural alignment rather than its size (a 24-byte struct no longer produced the illegal `sh_addralign=24`), and the static writer tracks the TLS tail in file-offset space so `.bss` lands at `base+offset` inside the RW `PT_LOAD` instead of at a bare file offset.
- **Tests and docs.** Version pins, CMake, README, VERSION_HISTORY, FEATURE_STATUS and ROADMAP all name `0.23.61-dev`; `tests/resource-table-checks.sh` follows the multi-line `nativeActivity` call. Evidence in `validations/VALIDATION-v0.23.61-dev.md`.

### CI trust layer

- **A green run now means a suite ran.** `tests/ci.sh` enforces `0` = PASS, `77` = whole-suite SKIP with a mandatory `SKIP: <reason>`, anything else = FAIL. A skip in a critical suite (APK, signing, TLS, linker, codegen, struct, enum, resource tables, page size, version) is red; optional layers may skip inside a green suite. `tests/lib/verdict.sh` provides `aster_skip`/`aster_fail`/`aster_require_cmd`/`aster_require_file`.
- **Sanitizer coverage is resident, not a manual audit step.** `tests/sanitizer-checks.sh` builds the compiler with `-fsanitize=address,undefined -fno-sanitize-recover=all` and runs six deterministic corpora through it: every shipped example, a generated syntax corpus, and targeted mutations of real ELF objects (`link-obj`), APKs (`verify-apk`) and DER/PEM keys (`build-apk --sign-mode release`). Only exit 0 (accepted) and exit 1 (rejected with a diagnostic) pass; a sanitizer abort, signal or timeout fails. `tests/fuzz-bin.py` writes the binary mutations from a seed, so failures reproduce. Step [7/8] re-injects the historical `readZip` missing-`nameLen`-bound bug into a copy of `src/aster.cpp` and requires ASan to catch the 0xffff-nameLen read, so the harness is proven able to fail. The suite is registered in `ci.sh` and the coverage ratchet now requires 116 suites.
- **Dependencies are classified before the suites run.** Required tools (`CXX`, `python3`, `readelf`, `objdump`, `sha256sum`, qemu or native AArch64) are probed once; a missing one exits 2 instead of surfacing as a fake assertion failure. `CI_ALLOW_MISSING=1` converts that to warnings, while critical skips still fail.
- **The strict compiler is built once.** `tests/lib/cxx-cache.sh` gives any suite asking for exactly `src/aster.cpp` with the strict flags a copy of the cached `-Werror` binary and forwards `-c`, `-g`, `-D`, sanitizers, `-O0`/`-O3`, `-static`, multiple translation units, mutated sources and unknown flags to the real compiler. `tests/apk-checks.sh` and `tests/signing-checks.sh` build through `${CXX:-c++}`, so their main compile step also hits the cache.
- **The mechanisms test themselves.** `tests/ci-protocol-checks.sh` exercises 32 protocol/cache/baseline/ratchet cases (skip with/without reason, critical policy classification, cache hit/miss/forward paths, baseline resolution and malformed snapshots, invalid `CI_JOBS` values, and the coverage ratchet) and is registered in the gate. The ratchet floors the suite list (115, every `*-checks.sh` registered and present), examples (120), baseline rows (360) and mutation-bearing suites (30), so a suite or corpus cannot silently shrink. Focused validation: 4/4 suites on the first strict build (2m11s), 2/2 in 0.096s from cache, signing+APK 2/2 in 39.9s, APK gate 3/3 in 2.8s, baseline suites 4/4. Evidence in `validations/VALIDATION-v0.23.61-dev.md` Part III.
- **Byte baselines are frozen per release.** The one in-place file named `v0.23.5-dev` was renamed to `tests/baseline/v0.23.61-dev/example-hashes.txt` (which is what its 360 rows actually describe) and is immutable. `tests/lib/baseline.sh` resolves `tests/baseline/v<ASTER_VERSION_STRING>/example-hashes.txt`, validates row shape, mode suffix, digest/`FAILED`, duplicate keys and example existence, and fails a version bump that has no snapshot instead of comparing against the old release. All 14 baseline consumers use it; `ci-protocol-checks.sh` rejects any new hardcoded versioned path.
- **The codegen differential has a floor.** `tests/codegen-checks.sh` [5/6] now requires at least 40 accepted programs with byte-identical ELF and at least 55 rejected by both sides (current: 48 accepted / 78 rejected / 126 total). A shrunken corpus or one that rejects everything can no longer pass vacuously by reporting zero divergences; the floors are source constants, not environment knobs. A negative run with the floors raised to 1000 fails at [5/6] with the measured counts. [6/6] likewise keeps a floor of 7 mutation probes, so its 100% kill score cannot be earned over a shrunken probe set.
- **Source-line coverage has a floor.** `tests/coverage-checks.sh` builds `src/aster.cpp` with `--coverage -O0`, drives every example through `build-elf`/`build-pie`/`build-obj`/`build-obj --pic`/`build-so`, then the three link verbs, `keygen`, `build-apk`/`verify-apk`, `-g`, `--bounds-check`, `--page-size 16384` and the top-level error paths, and requires gcov line coverage of the compiler to stay at or above **80%**. Measured: **84.71% of 7526 executable lines**, about 28 s. gcov is optional (missing → whole-suite SKIP 77); an incompatible gcov is a failure. The gate now has 115 suites. The first complete run of that gate finished **115/115 PASS, 0 failed** with the APK gate 3/3 and two suites each keeping one optional SKIP layer, in 64 minutes.
- **Mutations are censused, not just scattered.** `tests/mutation-score-checks.sh` counts the mutant builds declared by the standardized helpers (`mutate`, `build_mutant`, `mutate_and_check`) — **24 suites / 155 mutants** — requires every declaring suite to keep a survivor assertion, and floors the result at 24 suites, 150 mutants and 2 per suite. Since a surviving mutant fails its own suite, a green gate reports **155/155 caught (100%)**; a suite that loses its kill path or its probes fails the census. Three negative runs failed as expected: the mutant floor raised to 1000, a fake one-mutant suite, and a fake suite without a survivor assertion. Bespoke mutation layers that build mutants by hand are not counted yet, so the floor is conservative.
- **Suites can run in isolated parallel worktrees.** `CI_JOBS=N` runs N suites at once, each in a private copy of the tree with its own `TMPDIR`; fixed repository-root names such as `tmp-g-rw.o` can no longer collide. The four suites with fixed `/tmp/aster-*` paths are detected and serialized. `CI_JOBS` defaults to 1, invalid values exit 2, and a custom suite directory, missing `tar`, or an in-tree `CI_OUT` other than `ci-artifacts` falls back to one job. The first four-job full run finished **115/115 PASS in 39.5 minutes**, against 64 minutes serial. `ci.sh` also refreshes the gitignored root `./aster` from the strict binary, so older suites that invoke it test the compiler under test.
- **The gate is proven on a clean checkout.** A fresh `git clone --depth=1` of `origin/main` at `ca7059d` — no root `./aster`, no build directory, no untracked files — ran the full four-job gate **115/115 PASS, 0 skipped, 0 failed**, APK gate 3/3, in **37m53s**. The clone's root `./aster` was provisioned by `ci.sh` from the strict build, and `ci-artifacts/work/` was empty afterwards. Fetching the doc-only follow-up into the same clone and running `version-checks.sh` + `ci-protocol-checks.sh` through the gate gave **2/2 PASS**. This is the clean-machine evidence P1 asked for; only the hosted nightly schedule remains blocked by token scope.
- **Self-hosted output is executed, not only compared.** `tests/bootstrap-loop-checks.sh` is now a seven-phase guard: after proving the M4 fixed point, phase [6/7] feeds `return_42.ast` and `globals_and_write.ast` to the self-host (`bootaster`), sets the executable bit qemu requires, and runs the emitted ELF images under the same AArch64 runner. `return_42` exits 42 with empty stdout; `globals_and_write` writes `s1ok` and exits 163. This closes the audit's M5 runtime claim and replaces the stale advisory that self-hosted products were "not qemu-loadable" — the real trap was the missing executable bit on files captured through `>` (qemu silently exits 1). A deliberately wrong expected status fails at [6/7].
- **Version and size claims are checked, not remembered.** `tests/version-checks.sh` now compares `CMakeLists.txt`'s `project(... VERSION ...)` with `ASTER_VERSION_STRING` (without the `-dev` suffix) and holds `ARCHITECTURE.md`'s "~13k lines" claim within 10% of `src/aster.cpp` (13,132 lines). The architecture map is now explicitly a structural overview, with `FEATURE_STATUS.md` as the authoritative feature inventory; its stale limitations (i32/ptr/bool only, APK v1 only, mandatory `else`, no `true`/`false`) were rewritten to the v0.23.61-dev reality, and `docs/TERMUX.md` no longer tells readers to unpack a v0.23.7-dev zip into a v0.22.38-dev directory.
- **The first full gate run found four stale tests, all test-side.** All 113 default suites ran under the new runner: 109 PASS, 4 FAIL, APK gate 3/3. `integer-cast`, `cast-conversions` and `literals` had missed the `^enum_demo\.` baseline filter and saw 291 rows where they asserted 288 (the frozen snapshot has 360; 24 filtered families leave 288). `so-scope` (and the shared `e2e-so-scope` host helper) used `RTLD_DEFAULT` without `_GNU_SOURCE`, which glibc hides under `-Werror`. `wide-int-literal` still pinned the pre-v0.23.61 deref leaf, and `include` still mutated the pre-refactor `full=resolveIncludePath(...)` line. After the fixes, the five affected suites reran **5/5 PASS**, and the follow-up complete run finished **113/113 PASS, 0 failed** with the APK gate 3/3; no compiler behavior changed. This is the trust layer doing its job: focused runs had missed assumptions that only a whole-tree run exposes.

## v0.23.60-dev — `T(x)` explicit cast widened beyond integers

- **The cast `T(x)` now spans bool↔integer, integer↔ptr, and ptr<S>↔ptr<U>.** Previously only the integer family was castable (`i32 i64 u8 u16 u32 u64`), so `bool(x)`, `ptr(x)`, and `ptr<S>(x)` were rejected with `cannot cast`. The widening keeps the narrow, low-lookahead, function-shaped syntax (e.g. `i32(x)`, `bool(a)`, `ptr(x)`, `ptr<i32>(p)`) and now answers: bool↔integer (the bool path is the integer low-bit rule, `x != 0`), integer↔ptr (the address is the low 32/64 bits, taken mod 256 for the exit code like every integer), and ptr<S>↔ptr<U> (a pure reinterpretation of the same address). **Still refused, by design:** any cast touching a struct (`u64(point)`, `point(i32)`) and any bool↔ptr crossing (`bool(ptr)`, `ptr(bool)`) — there is no meaningful bit rule across those boundaries, so they keep the `a cast must be between integers, between a bool and an integer, between an integer and a ptr, or between two pointers` diagnostic.
- **Type rule in both `typeOf`/`exprType` twins.** The `Cast` branch now answers `e.ty` for `toInt`, for `toPtr && !fromBool`, and for `toBool && fromInt`; anything else throws. `annotateExpr`/`gen` both read `e.ty`, so the Typed-IR contract (every expression carries its resolved type into codegen) is preserved. Codegen in `gen(Cast)`: an integer operand is `gen(*e.a, e.ty)` at the target width (narrowing answers the target width's low bits, widening extends by the **source** signedness — the producer-extends rule), then `if(e.ty==Ty::Bool){ emit(cmpZero(a)); emit(csetBool(a,1)); return a; }` turns a non-zero value into `1`; `castConstValue` gained `case Ty::Bool: return v!=0?1:0;`; and `genBool` opens with `if(e.k==Expr::Cast) return gen(e,Ty::Bool);` so `(bool)x` is a legal condition.
- **Tests.** `tests/cast-conversions-checks.sh` (9 layers: strict compile, source guards, 11 qemu witnesses covering every new conversion direction each returning a distinct exit code, gcc differential via `tests/cast-conversions-twin.c`, rejection matrix, cascade diagnostics, coverage count ≥ 11, 5 mutation survivors each losing exactly one rule, byte baseline with the new `cast-conversions.ast` in the pre-existing set, and an end-to-end `examples/cast-conversions.ast` exit 255). The twelve byte-baseline suites gained `^cast-conversions\.` filters and pinned `0.23.60-dev`; `tests/integer-cast-checks.sh` had its source guard and rejection matrix realigned to the new boundaries (it still refuses struct on either side and any bool↔ptr crossing). Both suites registered in `tests/ci.sh`. Evidence in `validations/VALIDATION-v0.23.60-dev.md`.

## v0.23.59-dev — `link-so` honors `--page-size` (Android 16 KB shared-object fix)

- **Bug fix: `link-so` silently dropped `--page-size`.** The `link-so` dispatch called `linkSharedObjects(sources,output,soname,needed)` without passing `pageSize`, so the shared-object writer always used its default `4096`. The flag was therefore a silent no-op for `link-so`: `link-so` produced 4 KB-aligned `PT_LOAD` segments regardless of `--page-size 16384`, which would make any shared object it built fail to load on Android 15+ devices (targetSdk >= 35) that require 16 KB-aligned load segments. The fix is a one-line pass-through: `linkSharedObjects(sources,output,soname,needed,pageSize)`. `link-obj`/`link-pie` already passed `pageSize` correctly; the shared-object path was the only gap.
- **Regression coverage.** `tests/page-size-checks.sh` now includes `link-so` in its command matrix (alongside `build-elf`/`build-pie`/`build-so`/`link-obj`/`link-pie`), using a PIC object built with `build-obj --pic`. The Python ELF reader asserts every `PT_LOAD` of `link-so` carries `Align 0x1000` by default and `Align 0x4000` under `--page-size 16384`, with `p_vaddr`/`p_offset` congruent to that page — the same contract the other verbs already satisfy. Verified directly: `link-so` default → `PT_LOAD Align 0x1000`; `link-so --page-size 16384` → `PT_LOAD Align 0x4000` (and the segment offsets/sizes shift to `0x4000` boundaries).
- **No behavior change for the default path.** With no `--page-size` flag the emitted `link-so` object is byte-for-byte what it was (the only edit is which default `pageSize` value reaches the writer). `page-size-checks.sh` asserts the 4 KB and 16 KB `build-elf` images differ, so a future silent no-op regression on any verb still trips. Evidence in `validations/VALIDATION-v0.23.59-dev.md`.

## v0.23.58-dev — `&` address-of completion: scalars, struct fields, and array elements

- **New feature: address-of for every lvalue.** `&` now takes the address of a scalar variable (`&x` → `ptr<T>`), a scalar struct field (`&s.f` / `&g.f` → `ptr<T>`), and an array element (`&a[i]` / `&w[k]` / `&p[i]`, any element width), answering `ptr<T>`. Previously `&` only worked on a whole array (`&arr` → `ptr`, v0.23.30-dev) and on a struct (`&s` → `ptr<S>`); a scalar, a scalar field, and an element fell under the old struct-only `'&' is only defined for a struct lvalue` / `'&' requires a variable, a field, or a dereferenced ptr<S>'` diagnostics, and `&p[i]` (element through a pointer base) was silently lost because `arrayOperandOf` only treated a `Var`/`Field` base.
- **Type rule in both `exprType`/`typeOf` twins** (the language carries two parallel type resolvers): a struct lvalue answers `Ty::ptrTo(sid)`; every other addressable operand answers `tyPtrToElem(inner)` (the element's kind/sid + `tySize` as `ew`). Codegen in `emitStructAddr`'s `Index` branch now takes any element type — a `ptr`-based element routes through `emitPtrElemAddr`, the rest scale by the element width through `emitElemAddr` (the same scaler a read/store/field-of-one uses). The old struct-only diagnostic is gone.
- **Still rejected, by design.** `&` on a `ptr`-typed operand (no stride can be named, so no `ptr<T>` can be formed) and `&` on a call result (not an lvalue) — the same two rejected cases the round inherits.
- **Tests.** `tests/address-of-checks.sh` (5 layers: strict compile, source guards with negative checks that the struct-only diagnostic did not regress, qemu self-checks with distinct element values proving the stride is right for `i32`/`i64`/through-ptr/chain, a reject matrix, and the `address_of.ast` checksum). `tests/e2e-c-address-of.sh` is a gcc differential over `examples/address_of_abi.ast` (`aster_elem`/`aster_elem_i64`/`aster_thru`/`aster_field_a`/`aster_field_b`) with `tests/c-address-of-host.c` dlsym-ing each and asserting Aster's address arithmetic matches C's. Both suites registered in `tests/ci.sh`; the nine byte-baseline suites gained `^address_of\.` / `^address_of_abi\.` filters and a `| sort` so glob order no longer breaks the 288-row byte-identity assert. Evidence in `validations/VALIDATION-v0.23.58-dev.md`.

## v0.23.57-dev — pointer difference `p - q`: signed element count between two pointers

- **New feature: pointer difference.** `p - q` between two pointers now yields the signed element count (an `i32`), having been the last missing pointer arithmetic after `p + i32` / `p[i]` shipped. The 64-bit byte gap (`SUB X`) is divided by each pointer's element stride — the same width `emitElemAddr` scales `p[i]` by — so the result agrees with `&p[n] - &p[0]`. A power-of-two stride folds into an arithmetic shift (`ASR X, #sh`, read off `aarch64-linux-gnu-gcc` output); a struct stride that is not a power of two (e.g. a 12-byte `V3`) uses a signed divide (`SDIV X`).
- **Stride resolution.** A `ptr<T>` or `ptr<S>` names its element; an untyped `ptr` strides over `i32` — exactly the one-i32 stride `p[i]` has always used on an untyped base — so `p - q` and `p[i]` can never disagree on the same base. Both pointers must share that stride (an untyped `ptr` and `ptr<i32>` do, since both stride four bytes); a stride mismatch (`ptr<i32> - ptr<u8>`, `ptr<i32> - ptr<Row>`) is refused with `pointer difference requires two pointers to the same element type`. `ptr + ptr`, `i32 - ptr` and `ptr + ptr` remain rejected, unchanged.
- **Type rule in both `exprType`/`typeOf` twins** (the language carries two parallel type resolvers) and codegen in the `gen()` `default` arithmetic branch, behind the shared `ptrStrideType` helper.
- **Tests.** `tests/pointer-difference-checks.sh` (source guards, rejection matrix, qemu self-checks over every stride: untyped/i32 `ASR #2`, `u8` no shift, `i64` `ASR #3`, `Row` `ASR #3`, `V3` `SDIV` by 12, cross-category). `tests/e2e-c-ptr-difference.sh` is a gcc differential: a C harness computes the count with its own pointer arithmetic and asserts Aster agrees for the i32/u8/i64/struct strides. New `examples/c_ptr_difference.ast` + `tests/c-ptr-difference-host.c`. Both suites registered in `tests/ci.sh`. Evidence in `validations/VALIDATION-v0.23.57-dev.md`.

## v0.23.56-dev — audit-driven hardening: `--page-size` documented, typed-IR status corrected, bootstrap-loop CI guard

- **No compiler change.** The only edit to `src/aster.cpp` is the version constant.
- **`--page-size` documented.** The flag (v0.23.54-dev ELF segments / v0.23.55-dev APK ZIP offset) was absent from `docs/language-reference.md` §11; it now has a full flag-table row covering its effect on every `PT_LOAD` `p_align` for `build*`/`link*` and on the embedded-`.so` ZIP offset for `build-apk`, the `4096`/`16384` acceptance rule, and the Android 15+ `targetSdk >= 35` requirement.
- **Feature status corrected.** `FEATURE_STATUS.md` listed the standalone semantic pass / typed IR as `planned (P3.1)`; it is shipped — the semantic pass in v0.23.0-dev (P3.1) and the typed IR (every expression carries its resolved type into codegen, guarded by a contract at `gen()`) in v0.23.53-dev, mutation-witnessed by `tests/typedir-mutation.sh` (commit `fabab31`).
- **Bootstrap-loop CI guard.** `tests/bootstrap-loop-checks.sh` guards the M4 self-hosting closed loop: it proves the host compiler reproduces `bootaster` byte-for-byte, that `bootaster` (run under qemu) recompiles `bootstrap/aster.ast` into `bootaster2` deterministically and into a valid ELF, and that host codegen is reproducible over a fixed corpus. It does not execute any product of the self-host (programs emitted by the self-hosted compiler are not currently qemu-loadable on this host — a known limitation, out of scope for the guard and covered by the differential suite against the C twin). Registered in `tests/ci.sh`.

## v0.23.55-dev — Android 16 KB-page support, completed: the `.so` ZIP-entry alignment

- **The gap.** v0.23.54-dev made the *ELF load segments* 16 KB-aligned, but it
  still emitted the `.so` entry at a hard-coded 4 KB boundary inside the APK.
  Android mmaps the shared object straight out of the archive, so the `.so`'s
  data offset *inside the ZIP* must also be congruent to the device page size —
  otherwise a 16 KB-page device cannot load it even though the ELF itself is
  correctly aligned.
- **The fix.** `buildApk()` now takes `pageSize` and the ZIP `append()` lambda
  pads the `.so` entry to that page size (default 4096, unchanged bytes; 16384
  for 16 KB devices). `main()`'s `build-apk` path forwards the parsed
  `--page-size`. `validate_apk.py` gains `--page-size 4096|16384` and asserts
  every `lib/*.so` entry's offset is congruent to it.
- **Why no baseline drift.** Only the inter-entry padding moves with `pageSize`;
  at `4096` the formula reduces exactly to the prior computation, so the APK —
  embedded `.so` and signature included — is byte-identical to v0.23.54-dev.
- **Test.** `tests/page-size-checks.sh` `[6/6]` builds a real NativeActivity APK
  at both page sizes and asserts (a) the embedded `.so`'s `PT_LOAD` `Align` is
  `0x1000`/`0x4000`, (b) the `.so`'s ZIP data offset is `0 (mod 4096)` /
  `0 (mod 16384)`, (c) the two APKs differ, and (d) `validate_apk.py` accepts
  each at its own page size (and would reject the 4 KB APK if asked for 16384).

## v0.23.54-dev — Android 15+ 16 KB-page support: a `--page-size` flag (4096 default, 16384 for 16 KB devices) threaded through every ELF writer, with the default path byte-identical to before

- **Where this came from.** A user building an Aster app for Android 15+ reported that both `PT_LOAD` segments carried `Align 0x1000`, and that a `targetSdk >= 35` app on a 16 KB-page device needs `0x4000`: bionic's dynamic linker rejects any ELF whose load segments are not aligned to the device page size. Aster's three ELF writers (`writeElfBytes`, `writeSharedObject`, `writeSharedObjectDyn`) hard-coded `0x1000` for every segment's align/offset/vaddr, and there was no way to emit anything else. Bumping the constant was rejected on purpose — the Linux output is pinned by a 348-row byte baseline, and one platform's requirement must not move a byte of the default path — so the change is a **parameter**, not a constant.
- **One parameter through the whole emit chain.** `pageSize` (default `4096`) is threaded from the argument parsers into `linkObjects`, `linkSharedObjects`, `buildSoFromSource` and the three writers; every layout-level `0x1000` (text file offset, each rodata/data/eh_frame `alignUp`, every `Phdr::align`) is now `pageSize`, and the dead `static constexpr uint64_t kSharedTextVaddr = 0x1000;` is removed — the two `.so` writers compute their `.text` base from `pageSize`. Both parsers reject anything but `4096`/`16384`; the `@align(N)` ceiling rises `4096 -> 16384`. A `4096` argument reproduces the previous bytes exactly, so the default path moves nothing.
- **No code-generation change, and it is proven.** The only relocation math that touches the page granularity is the `ADRP` encoding (`&~0xfff` / `>> 12`, a 4 KB scale); 16 KB is a superset of 4 KB, so `ADRP` resolves correctly with no edit. The 348-row example baseline reproduces byte-for-byte under the default page size (§"not one byte moved"), which is the proof that emitted instructions are untouched — an `ADRP` change would have moved every example that carries one.
- **The bug the round caught.** The first draft threaded `pageSize` through `linkObjects`' own layout but **forgot to forward it to the `writeElfBytes` call** at the end, so the writer always ran at its `4096` default while symbol addresses had been computed against `16384` — for a program with data/rodata/relocations that is a silent layout/relocation mismatch, and for a trivial one it is a no-op that still fails Android's check. The missing forward is restored, and `tests/page-size-checks.sh` asserts the `16384` image is **not byte-identical** to the default precisely to keep that bug dead.
- **The suites.** New `tests/page-size-checks.sh`: a strict `-Werror` rebuild; source guards (`kSharedTextVaddr` gone, no bare `0x1000` literal); the alignment contract — default keeps `Align 0x1000` and `16384` switches every `PT_LOAD` to `Align 0x4000` with `p_vaddr`/`p_offset` `0x4000`-aligned, across `build-elf`/`build-pie`/`build-so`/`link-obj`/`link-pie`, each emitting three-plus `PT_LOAD` segments; an executability check (the `16384` `build-elf`/`build-pie` run under `qemu-aarch64` and exit the expected code); and the "the two images differ" assertion. The corpus carries a global (data) and a string literal (rodata) so the check fires on every segment kind. Full CI green, zero baseline drift. Evidence — the alignment contract, the ADRP-superset argument, and the forward-bug — in `validations/VALIDATION-v0.23.54-dev.md`.

## v0.23.53-dev — Typed IR (P3.1 follow-up): every expression carries its resolved type, and the two resolvers' agreement becomes mechanical

- **Where this came from.** v0.23.0-dev moved type checking ahead of code generation and left the two passes each resolving expression types for themselves — `Sema::typeOf` and `Codegen::exprType`, *"two resolvers, one contract"*, kept honest by a comment and by the tests. A comment cannot fail a build. This round closes the gap: the semantic pass **annotates** every reachable `Expr` with the type it resolved, codegen **reads** the annotation at the structural sites where it used to recompute one, and gen()'s entry **guard** aborts the compile on the first node where the annotation and a fresh `exprType` disagree. It is a pure refactor — **348 of 348 baseline rows byte-identical**, zero drift across the 82 examples.
- **One new field, beside the old one.** `Expr` already had a `Ty ty`, but that member means *the Cast's target type* and *SizeOf/Len's type-form argument*, not *this node's type* — reusing it would have been a behavior change. The new `Expr::type` (default `I32`) is additive and means exactly one thing. The const-boundary problem the plan anticipated dissolves on its own: `*s.expr` on a `const unique_ptr<Expr>&` yields a non-const `Expr&`, so `checkStmt` annotates through its const signature with no signature changes at all.
- **Coverage by construction, proven by the bootstrap.** `annotateExpr` answers `typeOf(e)`, stores it, and recurses through `a`/`b`/`args` — the only edges an `Expr` has — and `checkStmt` calls it at every site that touches an expression. The proof is the self-compile: `bootstrap/aster.ast` builds 35,881 instructions across 210 functions and 644 globals with the guard live on every non-arithmetic node and **zero aborts** — 210 functions is every node kind the compiler can emit, and a node kind `checkStmt` reaches but annotate never fills would abort on the first function that used it.
- **The guard's first firing was the round's real finding.** It was not a bug in the annotation: for the arithmetic and bitwise family (`Add Sub Mul Div Mod Neg BitAnd BitOr BitXor`) `Sema::typeOf` answers `I32` unconditionally while `Codegen::exprType` answers `promoteInt(a, b)` — for `i64a + i64b`, `i32` versus `i64`. Unifying is behavioral, not cosmetic: `checkCall` refuses a narrowing argument, so teaching Sema to promote would turn the accepted `f(i64a + i64b)` (with `f` taking `i32`) into a compile error, and teaching Codegen to answer `I32` would change emitted instructions for every i64 arithmetic expression. So the disagreement is **recorded, not resolved**: the guard exempts the arithmetic family by name, the comment at the exemption says why, annotate still fills those nodes, and Codegen keeps reading `exprType` for them. Unifying the arithmetic width is future work — with a failing guard waiting to show the next editor where the seam is.
- **The suites.** New `tests/typedir-mutation.sh` **[3/3]**: the Typed IR mutation witness. It builds the compiler strictly three times — pristine, then two corrupted copies under a `mktemp` directory, `src/aster.cpp` never touched — and requires mutation 1 (annotate writes `Ty::I64` into every node) and mutation 2 (annotate stubbed out, every node left at the `I32` default) to each abort with `TypedIR MISMATCH`. The probe's order is load-bearing: an `i32` literal first so mutation 1 trips on the first checked node, then an `i64` field read (`let v: i64 = p.big;`) as mutation 2's discriminator — the `I32` default is wrong exactly there, while it would be accidentally right on the `i32` field that follows (the first draft of the probe failed for exactly that reason, caught by a `structFieldOf` error instead of the guard). `sema-checks.sh` [6/6] and the full CI green. Evidence — the coverage chain, the arithmetic-divergence decision, and the witness design — in `validations/VALIDATION-v0.23.53-dev.md`.

## v0.23.52-dev — Round E of the toolchain plan: thread-local storage in a shared object (`.tbss`, `PT_TLS` in a `.so`, initial-exec)

- **Where this came from.** Round D shipped `tls let` for the static image only, and shipped the refusal explicitly: a shared object rejected `tls` with `thread-local storage (`tls`) is not supported in shared objects`. The reason was real — a `.so` has no fixed load address, so `MRS Xt,TPIDR_EL0` plus a link-time constant cannot work — but it is a reason about the *access model*, not about thread-local storage itself, and the ELF/g ABI has an answer for exactly that case. This round lifts the refusal, splits the block into `.tdata` and `.tbss` the way GNU ld does, and moves **no byte of any example that does not declare `tls`**: 342 of 345 baseline rows are byte-identical, and the three that move are `tls_demo`'s own.
- **Two access models, one block layout.** A static image still uses **local-exec** (`MRS X16,TPIDR_EL0`; `MOVZ`/`MOVK X17,#offset`; `ADD X16,X16,X17`), because the linker knows the block's address. A shared object uses **initial-exec**: `MRS X16,TPIDR_EL0` / `ADRP X17,slot` / `ADD X17,X17,#:lo12:slot` / `LDR X17,[X17]` / `ADD X16,X16,X17` — five instructions instead of four, because the offset is no longer a link-time constant and the loader stores it in a GOT slot instead. That GOT slot is filled by one **R_AARCH64_TLS_TPREL64 (1030)** per variable, whose symbol index is 0 (`STN_UNDEF`) and whose `r_addend` is the variable's **block offset**: the form GNU ld emits for a local `static __thread` under `-ftls-model=initial-exec`, read off this machine's own toolchain rather than assumed. The closing `ADD` is the proof that the slot holds an *offset from TP* and not an address, and it is what makes each thread that dlopens the module get its own copy.
- **What E1 changed about the design.** The plan assumed aarch64's TLS variant I would make the addend `TCB_SIZE + offset` (16 + offset). It does not: `static __thread int b;` relocates with addend **8**, not 24 — a pure block offset, with the loader's own module offset already accounting for TP sitting at the TCB. So the `.so` and the static image share one offset algorithm, and no code anywhere adds a TCB size. The experiment was run before any of this was written, which is why the round is simpler than it was planned to be.
- **The block is two sections now.** `.tdata` (`SHT_PROGBITS`, `SHF_WRITE|SHF_ALLOC|SHF_TLS` — `WAT`, as GNU ld marks it) holds the non-zero initializers; `.tbss` (`SHT_NOBITS`, same flags) holds the zero-initialized tail, starts at the first **16-byte-aligned** offset past `.tdata`, and owns no file bytes. `PT_TLS` reports `p_filesz` = `.tdata` and `p_memsz` = the whole block; the difference is `.tbss`, which a loader zeroes per thread (and which, in a static image, the kernel zeroes as the part of the `PT_LOAD` past `p_filesz`). Both shared-object writers emit `PT_TLS` — it sits after `PT_DYNAMIC` and before `PT_GNU_RELRO`, deliberately outside RELRO, because `.tdata` is writable.
- **No compile-time size cap on a shared object's TLS block.** glibc 2.35+ allocates a dlopen'd module's block dynamically — measured here, a `.so` with a 1 MiB TLS block dlopens cleanly under qemu + glibc 2.39, and 1664-vs-2048 (the surplus wall from older glibc) does **not** reproduce. So the writer imposes no fixed limit; if a block genuinely cannot be placed, the loader still reports `cannot allocate memory in static TLS block` at load time. A compile-time constant would only reject modules that load fine and could not see the host process's own TLS footprint anyway, so the runtime error is the honest contract. (Round D's static-image path has no such concern — its block is in the executable's own TLS, sized at link time.)
- **What is still refused.** `tls extern let` inside a shared object: there is no way to name another module's thread-local through `.dynsym`, so the declaration is refused at `build-so` with `an external thread-local (`extern tls let`) is not supported in a shared object: global 'x'`. A plain `tls let` is fine.
- **Four defects found and fixed along the way.** D1: `layoutObject` decided "initialized" from `g.init` alone, so a thread-local array initializer (`rawData`) was treated as all-zero; D2: `mergeIncluded` copied every `Global` field except `tls`, so a `tls` let brought in through `include` silently became an ordinary global; D4: `.tdata`'s `addralign` was a hard-coded 16 rather than the named block alignment; D6: the merged `.tdata` alignment padding was applied *after* symbol offsets had been computed against the unpadded size, so a second object whose block needed stricter alignment placed every one of its thread-locals too low.
- **The suites.** `tests/tls-checks.sh` is rewritten for the round and stays **[9/9]**: strict build; 20 source guards covering both models' encodings and the measured constants; parse acceptance (`tls` still a context keyword, reserved words still **26**); the static image's `PT_TLS` 0x8/0x14 with `.tbss` at +0x10; both models' relocations (`kRelTlsOff` for local-exec, three `TPREL64` with addends 0 / 4 / 0x10 for initial-exec, `STN_UNDEF`); independent `readelf` + `objdump` readers (the latter disassembling the five-instruction initial-exec sequence out of the `.so`); the rejection matrix (`extern tls` still refused, and a 2000-byte block that must still build with a full-size `PT_TLS`); qemu self-checks plus a new **dlopen witness** (`tests/so-tls-host.c`) that calls the module from the main thread and two pthreads and requires each to see `33` then `36` — a shared block would give the later threads `39, 42`; and two mutations (a halved local-exec offset, and every `TPREL64` addend zeroed) that must both be caught.
- **The byte baseline moved only for this round's own rows.** `tests/rebuild-baseline-v0.23.52.sh` re-records `tests/baseline/v0.23.5-dev/example-hashes.txt` from **345 → 348 rows**: 228 of 230 static rows byte-identical (the two that move are `tls_demo`'s), 114 of 115 `build-so` rows byte-identical (the one that moves is `tls_demo`'s, which stops being **FAILED** and becomes a real hash — the lifted refusal, recorded rather than diffed), and one new example `examples/so_tls_demo.ast` with three new rows (its `build-elf` row is FAILED by design: it has no `main`, it is a library). Nine filtering suites add `^so_tls_demo\.` to the twenty families they skip, so the 288 pre-existing count stays 288. Evidence — the E1/E2/E3 experiments, and the GNU ld instruction and section shapes — in `validations/VALIDATION-v0.23.52-dev.md`.

## v0.23.51-dev — Round D of the toolchain plan: symbol versioning + thread-local storage + DWARF typing

- **Where this came from.** The fourth of the host-toolchain rounds (Round A `u64`+`T(x)`, Round B `switch`+labeled jumps, Round C the literal surface all shipped). The two `.so` writers (the SysV-`DT_HASH` path and the GNU-`DT_GNU_HASH` path) emitted **no** symbol versioning, so a `gcc`-linked Aster `.so` that imported `strlen` from libc had nothing for the dynamic loader's version check to bind against; and the language had no thread-local storage and a DWARF type model that described a function only by its return type. This round makes the `.so` output loader-correct and the language whole, and changes **no byte of any example that does not use the new features**.
- **Symbol versioning — the correct version graph.** Both `.so` writers now emit `.gnu.version` (one 2-byte `versym` per `dynsym` entry), `.gnu.version_d` (two `Verdef`: a `VER_FLG_BASE` BASE at index 1 named for the soname, or the output-file basename when there is no soname, and a named `aster` version at index 2), and `.gnu.version_r` (one `Verneed` against `GLIBC_2.17`, `vna_other` = 3), plus the five `DT_VER*` tags (`DT_VERDEF`, `DT_VERDEFNUM` = 2, `DT_VERNEED`, `DT_VERNEEDNUM` = 1, `DT_VERSYM`). Exports carry `versym` 2 → `name@@aster` under `readelf --version-info`; libc imports carry `versym` 1 (the form the loader treats as "no version"). **The BASE-index design was corrected against glibc 2.39's loader**: `elf/dl-version.c` `_dl_check_map_versions` only fills `l->l_versions[ndx]` for verdefs whose `vd_flags & VER_FLG_BASE` is **clear**, so the BASE verdef is skipped and its `versym` index stays calloc-zero — `elf/dl-runtime.c` `_dl_fixup` then sees `version->hash == 0` and treats the symbol as unversioned. Pinning an import to the `aster` index (the first wrong draft) produced `undefined symbol: strlen, version aster`; pinning it to the VERNEED aux index produced `undefined symbol: counter, version GLIBC_2.17`. `versym` 1 (BASE) is the only correct binding for a libc import from an Aster `.so`; an Aster `.so` importing from *another* Aster `.so` binds to the latter's default `aster` version. The naming was matched to `ld`'s (`gcc -shared` with no version script emits exactly one BASE@1 + the imported library's VERNEED, the BASE name = soname or the file basename).
- **Thread-local storage — `tls let`.** `tls let x: T = …;` and `tls extern let x: T;` place a global in a per-thread block laid out like a scalar/array slot. A static image (`build-elf` / `build-pie` / `link-obj` / `link-pie`) carries it as one `PT_TLS` segment (type 7, `RW`, `filesz == memsz`) plus a `SHF_ALLOC|SHF_TLS` (0x2|0x400) `.tdata` section holding the initializers, and main's entry stub points `TPIDR_EL0` at the block's base (`__aster_tls_block`). Accesses are **local-exec**: `MRS Xt,TPIDR_EL0` then `ADD Xt,Xt,#offset`, where the offset is the link-time constant the linker fills into the `MOVZ`/`MOVK` pair (`kRelTlsOff` is the block-relative `target - tlsVaddr`). The block is one per process this round — no `.tbss`, no multi-thread TLS. `tls` is a **context keyword** (special only at the start of a top-level declaration), so it stays a usable identifier elsewhere (`let tls: i32 = 5;`) and the reserved-word count does not move — still **26**. A shared object rejects `tls` at link time (`thread-local storage (`tls`) is not supported in shared objects; use a plain `let` or pass the value explicitly` for `link-so`, `…: global 'x'` for `build-so`/`build-apk`): a `.so` has no fixed load address and no single owner thread, so it cannot materialize a `TPIDR_EL0` access.
- **DWARF typing.** Each subprogram's `DW_AT_type` now names a `DW_TAG_subroutine_type` that carries the return type and the `DW_TAG_formal_parameter` types — not the bare return type — so a debugger reads `p foo` as the whole signature; and every DIE carries a `DW_AT_decl_file` (index 1, the single entry the line table emits). Both are emitted from the existing `-g` path and move no byte of `.text`.
- **The suites.** Two new resident suites: `tests/symbol-versioning-checks.sh` **[9/9]** (strict build, 10 shared literal guards across both writers, the two-verdef structure, the `VER_FLG_BASE` + `aster` names, the `vna_other` = 3, `readelf --version-info` `Flags: BASE` / `Name: aster` / `Version: 3` / `@@aster` export shape, the import `versym`-1 rule, the `vd_next` chain, and a `vna_other` mutant that must be caught) and `tests/tls-checks.sh` **[9/9]** (the `tls` context keyword, the per-thread block layout, the `MRS Xt,TPIDR_EL0` / `ADD` access, the entry stub, `kRelTlsOff`, `PT_TLS` + `SHF_TLS` `.tdata`, parse acceptance incl. `tls` as a local name, the rejection matrix, the single-thread qemu witnesses, and a mutation). New examples `examples/so_verstrlen.ast` and `examples/tls_demo.ast` (`tls_demo` records **FAILED** for `build-so` by design — a `.so` rejects `tls`; its `build-elf`/`build-obj --pic` hashes are recorded). `__aster_tls_block` and `__aster_tls_<name>` symbols are added to the defined set so a static link resolves them.
- **The byte baseline moved only for this round's own rows.** `tests/rebuild-baseline-v0.23.51.sh` re-records `tests/baseline/v0.23.5-dev/example-hashes.txt` from **339 → 345 rows**: the 288 core rows byte-identical, the sixteen earlier rounds' three-row families unchanged, and this round's six (`tls_demo` build-elf/build-obj/build-so-FAILED + `so_verstrlen` build-elf/build-obj/build-so). The `build-so` family changed wholesale (the version sections touch every `.so` line), recorded faithfully rather than diffed. Eighteen filtering suites now exclude `^tls_demo\.` and `^so_verstrlen\.` (the two new families) alongside the earlier rounds'; the 288 pre-existing count stays 288 on both sides. Full evidence — the glibc version-semantics chain, the two versioning design corrections, the libc/VERNEED naming difference, and the baseline-whole-change note — in `validations/VALIDATION-v0.23.51-dev.md`.

## v0.23.50-dev — Round C of the language-completion plan: the literal surface — character literals, numeric suffixes, digit separators, `0b` binary, extended escapes

- **Where this came from.** The third of three host-language rounds the plan froze after M4 (Round A `u64` + `T(x)`, Round B `switch` + labeled `break`/`continue` both shipped). The literal grammar had been frozen too small: integer and string tokens, the hex prefix, and a six-entry escape table that still refused `\'` and had no control codes beyond `n r t 0 \ "`. A `u32` literal could only be *made* `u32` by slot inference, so `0xFFFFFFFF` folded into `i64` and a `u32` slot had to widen to ask for it. This round fills the surface out — every shape in `examples/literals.ast` returns the value it is named for — and keeps the bytes of every program that compiled before, because a literal is a token, not an instruction.
- **A `Char` token joins the value tokens.** `enum TK` gains `Char` beside `String`; `bootstrap/gen_lexer_names.py` is the single source of truth, so `TOKENS` moves **76 → 77** and `KEYWORDS` stays 26 (a `Char` is a punctuation token, not a keyword — confirmed by `check_list()` asserting `TOKEN_COUNT == 77`). A character literal carries exactly one code unit: `'a'`, `'\n'`, `'\''`, `'\a'`, `'\x41'` all decode through the **shared `unescape`** table the strings already use, so the two literal kinds cannot drift. Empty (`''`) or multi-character (`'ab'`) literals are refused.
- **Numeric suffixes pin a literal's type.** `Expr` gains `enum LitSuffix { LSNone, LSU, LSL, LSUL } suffix=LSNone;`, and `primary()` answers the suffix: `1u` → `U32`, `2l` → `I64`, `3ul` → `U64`. The suffix ceiling is enforced at parse time — `0xFFFFFFFFu` is the `u32` max, `0x8000000000000000l` is the `i64` max, `0xFFFFFFFFFFFFFFFFul` is the `u64` max — and an unsupported suffix (`ll`, `uu`) is `invalid numeric suffix`. This is what makes the u64/cast round's type story complete: a literal's type stops being something only the destination slot decides.
- **Digit separators and binary literals.** `1_000_000` / `0xFF_FF` / `0b1111_1111_1111` drop the `_` between two digits from the value text, so a separator is pure readability and never changes the number; a separator not flanked by two digits (`1_`, `_1`, `1_0_`) is `digit separator '_' must be between two digits`. `0b1010` / `0B1010` is recognized by the lexer, the `0b`/`0B` prefix is stripped, and `unsignedLiteral` parses the body base 2; a bare `0b` is `binary literal has no digits`.
- **The escape table fills out.** `unescape` now handles `\' \a \b \f \v` plus the existing `\n \r \t \0 \\ \"` and `\xHH`, so a string can name itself (`"\'"`) and carry the control codes the table used to refuse (`"\a\b\f\v"` decodes to `7,8,12,11`). The shared table keeps string and character literals in lock-step.
- **The bootstrap subset deliberately did not grow.** A `Char` token is outside the subset `bootstrap/aster.ast` and `tests/codegen-twin.c` both hand-reject `'` ("character literals are not in the bootstrap subset"), so the differential suite stays in agreement on subset programs — both refuse — while the host compiler accepts the full surface. The subset's keyword line and its `TOKENS` count are untouched in the generator (only the host `aster.cpp` grows).
- **The suite.** New resident `tests/literals-checks.sh` **[9/9]**: strict build, 16 source guards (the version constant, the `Char` token, the `LitSuffix` state, `unescape`, the `Char`-token dispatch, the `isHex`/`isBin` flags, the separator rule, the three suffix pins, the two range ceilings, the three suffix type answers), **20 qemu behavioural cases** (each character literal and escape, character arithmetic, every suffix width, binary and separators, the extended-escape string), 2 gcc-differential pairs, a **9-row rejection matrix** (bad suffixes, over-long/empty char, lone separator, binary/hex with no digits, both suffix ceilings), a coverage floor (≥18), and a **3-mutant layer** (BEL mis-decoded, binary decode removed, u32 ceiling dropped — each pinned so it cannot return the good value silently). Shipped example `examples/literals.ast` exits **255** under `qemu-aarch64`, equal to its C twin `tests/literals-twin.c`.
- **The byte baseline is untouched except for this round's own row.** `tests/rebuild-baseline-v0.23.50.sh` re-records `tests/baseline/v0.23.5-dev/example-hashes.txt` from **336 → 339 rows**: the 288 core rows the v0.23.30 discipline fixed, plus the sixteen earlier rounds' three-row families and this round's three. Seventeen filtering suites now exclude `^literals\.` (this round's `literals-checks.sh`, plus the sixteen from `integer-cast-checks.sh` and `switch-checks.sh`), so the pre-existing count stays 288 on both sides; `literals.ast` imports nothing, so all three of its rows are real hashes. Full evidence in `validations/VALIDATION-v0.23.50-dev.md`.

## v0.23.49-dev — Round B of the language-completion plan: `switch` (Pascal) and labeled `break`/`continue`

- **Where this came from.** The second of three host-language rounds the plan froze after M4 (Round A `u64` + `T(x)` shipped; Round C character literals and numeric sugar still pending). The language's last control-flow shape gap was the multi-way branch: a dispatch on a small integer read as a staircase of equality `if`s, and a `break`/`continue` could only reach the innermost loop. This round closes both, and the bootstrap subset is deliberately left behind — `bootstrap/aster.ast` did not learn to emit or consume a `switch` or a loop label, and `tests/codegen-twin.c` was synchronized with **comments**, not code.
- **`switch`, Pascal semantics.** `enum TK` gains `Switch, Case, Default` grouped with the loop-control words; `enum Stmt::Kind` gains `Switch` between `Continue` and `Expr`; `Stmt` carries `caseExprs` / `caseBodies` / `hasDefault` and reuses the `label` string (the same field that names a `while`/`for` also names a `break`/`continue` target). The subject must be an **integer** type (`switch subject must be an integer, not X` — `bool` and `ptr` refused); each case value must be a **compile-time integer constant** that **fits the subject** (`case value does not fit the switch subject type`) and is **unique** (`duplicate case value N`); `default` appears at most once, in any position (`a second default case`). A matching case body **self-ends** — there is no fall-through and no per-case `break`. `switch` does **not** push a loop context, so a `break` inside a `switch` inside a `while` breaks the `while`, not the `switch`. `definitelyReturns` now learns `switch` (a `switch` with a covering `default` is a return).
- **Labeled `break` / `continue`.** A `while` or `for` may carry `name:`; `break name;` / `continue name;` read the following identifier as the target and resolve it innermost-first against a `loopNames` stack parallel to `loopDepth` — a name matching no enclosing loop is `no such loop label: X`, and a label on anything but a loop is `only a while or for loop may be labeled`. Codegen resolves the same way through `loopIndexFor(const Stmt&)` (unnamed → top of stack, named → innermost match); the labels are a **compile-time name resolution**, not a runtime `goto`.
- **Codegen adds zero new instructions and zero new label concepts.** The `switch` lowers to the comparison chain it would have been: the subject spilled to a frame slot, then per case `load subject; load case value; CMP; B.NE → skip body; body; B → end`, with a final `default` body and a single `end`. The mismatch branch is `B.NE` (`patchCond(skip, 1, …)`, cond `1`), so a non-match skips the body instead of falling into it. This is exactly why the byte baseline of every pre-existing example is unchanged.
- **A defect class the round caught in its own witnesses.** The first codegen emitted `B.EQ → body`, letting a non-match drop into the next arm (`no case matches` returned 10 instead of 99); the branch is now `B.NE`. A labeled jump that returned the top of the stack for any target made `continue outer` behave like the innermost loop (the double-label witness would return 6 instead of 3); `loopIndexFor` now does the name lookup. A mutant deleting `if(s.hasDefault)block(s.elseBody,true);` makes a no-match subject return the uninitialised accumulator; the same `99` witness catches it. Each is pinned by the mutation layer so it cannot return silently.
- **The exit-code mask is a trap.** `qemu-aarch64` returns the guest's `_exit(status & 0xff)` verbatim, so every value in `0..255` is observable directly — but a harness that folds `>127` to `value-256` corrupts a genuine return such as `200` or `255`. The suite compares raw exit codes, and the differential compares Aster's exit against C's, both raw.
- **The twin, synchronized by comment.** `bootstrap/aster.ast` and `tests/codegen-twin.c` both refuse the new forms in the bootstrap subset, with the same diagnostics: `switch` → "switch is not in the bootstrap subset", a labeled loop → "labeled loops are not in the bootstrap subset", a labeled `break`/`continue` → "labeled break/continue is not in the bootstrap subset". The subset stayed exactly as Round A left it; the C twin carries the same three rejections so the two stay in lock-step by comment.
- **Eleven resident/filtering suites were updated, and the round's own `[8/9]` re-records the baseline.** Sixteen filtering suites now exclude `^switch\.` alongside the fifteen earlier rounds' families (this round's `switch-checks.sh`, plus `sizeof-len`, `array-address`, `integer-cast`, `multi-dim-array`, `array-elem-types`, `precedence`, `struct-array-field` — each gains the exclusion; `condition`, `null-ptr`, `struct` do a full `diff` and need none). `integer-cast-checks.sh`'s version guard was bumped to `0.23.49-dev` alongside the constant. `tests/rebuild-baseline-v0.23.49.sh` re-records `tests/baseline/v0.23.5-dev/example-hashes.txt` from **333 → 336 rows**, the 288 pre-existing ones byte-identical; `switch.ast` imports nothing, so all three of its rows are real hashes.
- **The suite.** New resident `tests/switch-checks.sh` **[9/9]**: strict build, ~16 source guards (the `TK` trio, the lexer chain, `Stmt::Kind`, `caseBodies`/`label`, `caseValueFits`, `switchStatement`/`caseBody`, the label dispatch, the `break`/`continue` label read, the subject/duplicate/fit refusals, `loopNames`, `loopIndexFor`, the `patchCond(skip,1,…)` chain), **20 qemu behavioural cases** (basic match, default before/after the cases, an expression case value, chained empty cases, a nested `switch`, a `switch` in a loop, single- and double-label `break`/`continue`, `u8`/`i64`/`u64` subjects, the `definitelyReturns` case, a label on a `for`), 3 gcc-differential pairs, a **13-row rejection matrix**, a coverage floor (≥20), a **3-mutant layer** (mismatch branch inverted, labeled jump always innermost, `default` body dropped), and the byte-identity baseline. Shipped example `examples/switch.ast` exits **212** under `qemu-aarch64`, equal to its C twin `tests/switch-twin.c`. Full evidence in `validations/VALIDATION-v0.23.49-dev.md`.

## v0.23.48-dev — Round A of the language-completion plan: the `u64` type and the `T(x)` cast

- **Where this came from.** The first of three host-language rounds the plan froze after M4 (Round B `switch`, Round C character literals and numeric sugar — both still pending). The compiler's last two shape gaps were the missing 64-bit **unsigned** type and the absence of any explicit conversion; this round closes both, and the bootstrap subset is deliberately left behind — `bootstrap/aster.ast` did not grow a `u64` slot or a cast, and `tests/codegen-twin.c` was synchronized with **comments**, not code.
- **`u64`, the eighth integer type.** `enum Kind { I32, U32, U8, U16, I64, U64, Ptr, Bool, Struct }` — `u64` shares `i64`'s 8-byte slots, X registers and `MOVZ`+`MOVK` literals, and differs only in the reading: `tyIsUnsigned` learns `U64`, so comparisons take `LO/LS/HI/HS` and division is `UDIV`. `ptr<u64>` picks up its 8-byte stride through the existing `tyPtrToElem`, with no new edit.
- **`promoteInt` answers `U64` first.** The rule is tested *before* the `tyIs64` branch: were it reached after, `u64 + i64` would answer `I64` and a `u64` comparison would be emitted with signed condition codes — silently wrong for every value past 2^63−1, exactly the range `u64` exists for. This is the rule the round's mutation layer proved needs its own witness (below).
- **The cast `T(x)`.** Function-shaped at the primary level, the spelling `sizeof`/`len` already use: six spellings `i32 i64 u8 u16 u32 u64`, recognized with **zero lookahead** because an integer keyword followed by `(` can be nothing else. `ptr` and `bool` are deliberately neither spellings nor operand types — `ptr(x)` is `expected expression` exactly as before, and `u8(p)`/`u8(true)`/`u8(s)` are `cannot cast ptr to u8` / `cannot cast bool to u8` / `cannot cast Point to u8` from sema. A narrowing answers the target width's low bits (`u8(300)` = 44, `u16(70000)` = 4464); a widening extends by the **source** type's signedness.
- **The defect the round found in itself.** The `Cast` arm answered at the source width, violating the invariant every other producer follows — *a producer answers at the width the consumer asked for* (a Var load `SXTW`s an `i32` into an `i64` context, a BinOp reruns itself at 64 bits via `wideOp`, a literal materialises at full width). So `i64(i32(0 - 1))` answered **4294967295**, not −1: a zero-extended 32-bit register read at 64 bits. The fix is one `SXTW` at the end of the arm, guarded by `tyIs64(want) && e.ty==Ty::I32 && !(wf>wt)` so a genuine narrowing still answers in W. The example's first draft hid the bug twice behind the qemu exit-code mask (a 12-bit answer is 4095, and 4095 & 0xFF is 255) — which is why the shipped example is **exactly 8 bits**, one `if` per group, `return r;` = 255.
- **The literal ceiling moved to the declaration.** `primary()` now accepts anything up to 2^64−1 (past it: `integer literal exceeds u64 range at L:C`), and `initializerFits` — the site that knows which slot the value was meant for — carries the old i64 ceiling: `let x: i64 = 9223372036854775808;` is refused naming the **slot** (`local initializer does not fit in i64: x (9223372036854775808)`) where the old parser named the token. A `u64` slot takes a negative literal as the sign-extended view of a value near 2^64 (`-1` is 2^64−1), never a truncation.
- **Two lessons the suite now carries.** (1) The `promoteInt`-forgets-`u64` mutant first shipped **blind**: a bare `u64` comparison takes its signedness from its *operand* types, not from `promoteInt`'s answer, so the original witness passed anyway. The witness had to be re-aimed at a `u64` **sum**, whose type *is* that answer (`x + 0 > 9223372036854775807`). (2) A hand-computed `UDIV` witness was wrong by a factor of 1000 — (2^64−1)/10^12 is 18,446,**744**, not …073 — caught by re-deriving in Python and confirming `UDIV` in the disassembly; the compiler was innocent and the *test* was the bug.
- **The twin, synchronized by comment.** `tests/codegen-twin.c` refuses `u64` and `T(x)` exactly as `bootstrap/aster.ast`'s `primary` path does — both spellings start with a type keyword where an expression is expected, so the same refusal covers them — and its `convert_num` **keeps** the i64-max saturation, with a comment pinning the decision: the bootstrap subset has no `u64` slot, so its literal ceiling is `i64` by construction, not a gap to close. The corpus's largest literal is 2^63−1, so the three sides (host, twin, bootstrap) have nothing to disagree about.
- **Twelve resident suites were updated on the record, and the full CI run found the last four edits.** Known while the round was being built: six suites carry the byte-baseline filter (`array-address`, `array-elem-types`, `multi-dim-array`, `precedence`, `sizeof-len`, `struct-array-field`), which gained this round's family — the 288 assertion unchanged, the lineage comment extended; three pin the diagnostics the moved literal ceiling changed (`syntax-relief`, `wide-int`, `wide-int-literal`); `struct-checks.sh`'s expected type list names `u64`; and `callback-table-checks.sh`'s `Expr::FieldCall } k;` pin became `FieldCall,` when `Cast` joined the enum's tail — without the tail, the discipline `sizeof-len-checks.sh` documents. **The full CI then found four more of exactly the kind the history has recorded before** (v0.23.24-dev, v0.23.28-dev): three suites (`sema-checks.sh`, plus `struct-checks.sh` and `wide-int-checks.sh` a second time) pinned the whole `Ty::Kind` member list, which U64's insertion moved — they now pin the head and the tail, the same tail-free discipline, so a future kind cannot move them; and `wide-int-literal-checks.sh`'s SXTW site count moved **11 → 13**, the two new sites being the cast's. Every count was raised to the number the source has, with the new site named at the guard.
- **The suite.** New resident `tests/integer-cast-checks.sh` **[10/10]**: a strict build, ~22 source guards, **32 qemu behavioural cases** (every cast direction × every scope — locals, globals, parameters, arrays, struct fields, `ptr<u64>` — plus unsigned compare/`UDIV`/promotion), 3 gcc-differential pairs, a **13-row rejection matrix**, three migrated cascade diagnostics, a coverage floor, a **9-mutant layer** with a new `must_reject` helper (the true compiler accepts, the mutant must refuse), and the byte baseline. Shipped example `examples/integer_cast.ast` exits **255** under `qemu-aarch64`, equal to its from-specification C twin `tests/integer_cast-twin.c`. Baseline **330 → 333 rows**, the 288 pre-existing ones byte-identical; `tests/rebuild-baseline-v0.23.48.sh` asserts the old rows before it writes. Full evidence in `validations/VALIDATION-v0.23.48-dev.md`.

## v0.23.47-dev — the closed loop: the bootstrap compiler compiling itself, and the fixed point boot2 == boot3 == boot4

- **Where this came from.** M4 of `SELFHOSTING-PLAN.md` — the round the whole M0–M3 arc existed for, and like every round since M3a a round with **no compiler change** (the version constant is the only edit to `src/aster.cpp`). `CODEGEN-SPEC.md` §13 had parked the last step explicitly ("不在 M3d 范围（属 M4 闭环自举）") because the stage declared four `extern fn` and a standalone `ET_EXEC` cannot resolve an external symbol (§10 C9). M4 closes that — and closing it surfaced two latent codegen bugs no green suite could see, because the twin is a *byte* oracle and agrees with whatever the stage emits, including a wrong emission both sides share.
- **The fixed point, measured.** `aster build-elf bootstrap/aster.ast` → `boot.host`; `boot.host < aster.ast > boot2.elf` (**rc=0, no SIGSEGV**); `boot2.elf < aster.ast > boot3.elf`; `boot3.elf < aster.ast > boot4.elf` — and **`boot2 == boot3 == boot4` byte for byte** (md5 `039861a5347af8b7d9843ed14c68c6fb`). The stage is a fixed point of its own codegen: compiling its own source a second time changes nothing. The self-built `boot2.elf` run over the whole corpus against the C twin repeats the gate's numbers exactly — **115 programs, 48 byte-identical on accept, 67 both rejected, 0 divergence** — and its products are **47/47 runtime-identical** (exit code + stdout) to the host compiler's on every program both accept.
- **Fix 1 — the stage links against nothing.** `reverse_digits`/`utoa`/`itoa`/`memcmp` are written in the stage's own subset immediately above `bputraw`, the emitter that consumes them, with the same bodies the library had (`strlen` was declared but never called and is gone). `build-obj` now yields 35551 instructions / 210 functions / 628 globals (M3d's final: 35197/204/627) and `link-obj boot.o` alone succeeds with one UND symbol — the ELF null. The delivery shape of `tests/codegen-checks.sh` follows: `verifybin` links from `boot.o` alone, because the old two-object shape would now **fail** on duplicate `memcmp` — the self-containedization proving itself at link time. The library keeps its own suite (`tests/stdlib-checks.sh`).
- **Fix 2 — `a % b`.** `gen_combine` called `emit_msub(a, a, b, q)`, but the helper's signature is `emit_msub(rd, rn, rm, ra)` with `Ra` **last**, so the old call emitted `MSUB a, q, a, b` — `a = q − a*b`, not `a = a − q*b`. Every modulo answered a wrong number, on the stage **and** in the twin (same signature, same slip), which is precisely the bug class a byte differential is blind to. The call is now `emit_msub(a, q, b, a)`; `41 % 7` answers 6 from host-built and self-built binaries alike.
- **Fix 3 — `&&` / `||` really short-circuit.** `gx_push_bin` used to evaluate both operands of `E_And`/`E_Or` before the combine. The stage's own source guards its operator stack with `while (osp > bottom && oprec[osp - 1] == 11)`; with `osp == 0` the left conjunct decides and the right conjunct reads `oprec[-1]` — `uxtw` turns the garbage into a wild index and the self-compile **segfaults (rc=139) on any input**, which is exactly what the first self-built `boot2` did. The operators now push a state-2 logical frame carrying only the left operand (`gx_push_logical`) and evaluate the right operand inside the branch (new `gen_logical`, nested `gen_expr_at(r, TY_I32, gx_top)` per §6.1), so the skip is real; answers still normalise to 0/1 (§6.2). All four edits mirrored in `tests/codegen-twin.c`, and the gate stayed green through them.
- **One environmental trap, named.** `qemu-aarch64` **silently exits 1 on an ELF whose file mode is not executable** — no syscall, no diagnostic, the guest never starts; two files with the same md5 disagreed on exit status until `ls -l` showed `755` vs `644`. Any runtime comparison of a produced ELF must `chmod +x` it first. (M3d's notes record the same trap from the other side.)
- **The suite, unchanged in shape.** `tests/codegen-checks.sh` [6/6]: strict host build, generated-table freshness, the new single-object delivery shape + twin build, zero-dependency (exactly 1 UND — the ELF null), the differential (**115 programs, 48 byte-identical on accept, 67 both rejected, 0 divergence**) and **7/7 mutation probes** against the Aster source still diverging. No new example, so the baseline is untouched: 330 lines, byte-identical. Full evidence in `validations/VALIDATION-v0.23.47-dev.md`.

## v0.23.46-dev — the bootstrap compiler's code-generation and ELF-emission stage: a standalone AArch64 ELF out

- **Where this came from.** M3d of `SELFHOSTING-PLAN.md` — the fourth and final increment of the bootstrap compiler, and like M3a/M3b/M3c a round with **no compiler change** (the version constant is the only edit to `src/aster.cpp`). `bootstrap/aster.ast` keeps M3c's lexer+parser+semantic front end and grows a code generator and ELF writer behind it: one Aster source in on stdin, a static `ET_EXEC` AArch64 ELF out on stdout; on failure a single `aster: error: <Cxx> at L:C` on stderr and an empty stdout, exit 1. Built and linked exactly the way M3c's was: `build-obj bootstrap/aster.ast` + `build-obj stdlib/aster_std.ast` + `link-obj`, main object first.
- **The contract was frozen before the code.** `bootstrap/CODEGEN-SPEC.md` (13 sections, 526 lines, every instruction encoding verified against `aarch64-linux-gnu-as` + `objdump`) pins what both implementations must do: the three-pass design (`cg_collect` address/label allocation → `cg_gen_program` iterative lowering into `textw: i32[262144]` → `elf_emit` fixup backfill + section tables), the seven type tags and their width/sign rules (mirroring the host's `gen(want)` consumer-width propagation, `SXTW` extension, unsigned condition codes), the AAPCS64 subset (X0–X7 args, stack args at `[SP+8*(k-8)]`, `main`→`_start`, every return path → `MOV X8,#93; SVC #0`), the 1024-slot × 8 B frame layout, the 25 expression and 9 statement lowering rules, the 15 intrinsics (8 syscall + 7 memory, `exit=93` new to the bootstrap), the fixed-base ELF layout (`.text@0x401000`/`.rodata@0x600000`/`.data@0x800000`, no address fixup), the runtime-init entry stub (`BL __aster_init; B main`), and the `C1`–`C15` error catalog (with `C9`/`C10`/`C13`/`C14`/`C15` new).
- **The oracle is independent by construction.** `tests/codegen-twin.c` re-implements the same spec in C with a deliberately different shape (a 0-based node graph where the bootstrap's handles are 1-based, a LIFO temporary pool, an explicit fixup table) and — on every accepted program — produced a **byte-identical** ELF to `bootstrap/aster.ast`; on every program the two agree on accept/reject. The differential is the frozen contract (`CODEGEN-SPEC.md` §12/§13): the self-hosting criterion is that the twin and the bootstrap agree byte for byte on every accepted program, and that the bootstrap's own `build-obj` output reproduces byte-for-byte across the suite (no compiler change this round). The one real bootstrap bug the earlier stages surfaced — an extern-global address cursor that mis-counted when one global in the file was `extern` — is pinned by a fixture and was fixed before #261 closed.
- **The AST self-parse pin is replaced by an ELF differential.** `tests/codegen-checks.sh`, the new resident suite, builds the reference compiler (`bootstrap/aster.ast` + `stdlib/aster_std.ast` linked into `verifybin`) and the C twin, then runs a three-way differential over `examples/*.ast` + `tests/codegen-fixtures/*.ast`, requiring byte-identical ELF on every accepted program and matching accept/reject on every program. **115 programs: 48 byte-identical on accept, 67 both rejected, 0 divergence**, plus **7 mutation probes** against the Aster source (each asserted able to diverge; two first drafts shipped blind and were re-aimed). It is the successor to the retired `tests/parser-checks.sh` (deleted in #261 along with `tests/parser-twin.c`); `bootstrap/aster.ast`'s `main()` was rewired from the M3b AST-dump path to the codegen chain (`sema → cg_collect → cg_gen_program → elf_emit → flush_out`), so the bootstrap no longer dumps the AST. Five minimal accepted shapes (`tests/codegen-fixtures/`) keep the gate self-contained.
- **Zero dependency held.** `verifybin` links against `std.o` and imports nothing but the ELF null symbol; the linked binary is a static `ET_EXEC` with no `.dynamic`, no `DT_NEEDED`, no UND but the null. No new example, so the baseline is untouched: 330 lines, byte-identical.

## v0.23.45-dev — the bootstrap compiler's semantic stage: a pure type-check gate over the AST dump

- **Where this came from.** M3c of `SELFHOSTING-PLAN.md` — the third increment of the bootstrap compiler, and like M3a/M3b a round with **no compiler change** (the version constant is the only edit to `src/aster.cpp`). `bootstrap/aster.ast` keeps M3b's lexer+parser at the front and grows a semantic pass behind them: one Aster source in on stdin, and on success the **same AST dump** M3b produced out on stdout — a pure validation gate ahead of codegen; on failure a single `aster: error: <Sxx> at L:C` on stderr, empty stdout, exit 1. Built and linked exactly the way M3b's was: `build-obj bootstrap/aster.ast` + `build-obj stdlib/aster_std.ast` + `link-obj`, main object first.
- **The contract was frozen before the code.** `bootstrap/SEMANTIC-SPEC.md` (13 sections, 387 lines) pins what both implementations must do: the five-type vocabulary (`i32`/`i64`/`u8`/`ptr`/`ptr<u8>`, `ptr<i32>`/`ptr<i64>` accepted structurally), the symbol-table model (parallel `i32` arrays, handle-indexed, scope-chained, frames within 8 KB), the walk order (top-level collection → declaration checks → per-function scope → expression/statement typing → constant validation → capacity limits), the success-output rule that the dump is byte-identical to M3b's (§5), the `S1`–`S25` error catalog (§6/§9), the expression/statement typing rules (§7/§8), and the two-phase discipline (nothing reaches stdout until the walk fully succeeds). The divergences from the host's `Sema` are recorded, not fixed (§12): no struct/union/user types, no `bool`/`u16`/`u32`/`u64` storable, success re-emits the untyped dump rather than an IR, arity ceiling 32 not 500, no overloads/generics/modules.
- **The oracle is independent by construction.** `tests/parser-twin.c` — the M3a/M3b differential — gained a semantic pass of its own: a real C `struct` array for the AST and an array-indexed symbol table, mirroring the bootstrap's five-type rules and `S`-catalog; both sides share no type-checking code and agreed byte for byte on every accept (identical dump) and every reject (identical `S`-diagnostic), including the stage reading its own 10956-line source and the library's 555-line source — where the dump is provably identical to M3b's (§15 self-semantic). Resident suite `tests/parser-checks.sh` [12/11], **333 checks** including the 20-case semantic corpus (14 rejections with exact `S`-diagnostics, 6 acceptances byte-identical to M3b) and **13 mutation probes** against the Aster source — each asserted able to diverge. The linked binary imports nothing (one UND entry, the ELF null symbol). No new example, so the baseline is untouched: 330 lines, byte-identical.

## v0.23.44-dev — the bootstrap compiler's parser stage: Aster source in, the AST dump out

- **Where this came from.** M3b of `SELFHOSTING-PLAN.md` — the second increment of the bootstrap compiler, and like M3a a round with **no compiler change** (the version constant is the only edit to `src/aster.cpp`). `bootstrap/aster.ast` keeps M3a's scanner at the front and grows a parser behind it: one Aster source in on stdin, the AST dump out on stdout. The subset is the compiler's own — functions, globals, parameters, seven type spellings (`i32`/`i64`/`u8`/`ptr`/`ptr<u8>`/`ptr<i32>`/`ptr<i64>`), `let`/assignment/index-assignment/`return`/`if`/`else`/`while`/`break`/`continue`/expression statements, and the ten expression levels of §6.1 (`logical → logicalAnd → bitor → bitxor → bitand → equality → relational → shift → sum → product`, with equality and relational admitting exactly one operator per level, P54). Built and linked exactly the way M3a's was: `build-obj bootstrap/aster.ast` + `build-obj stdlib/aster_std.ast` + `link-obj`, main object first.
- **The contract was frozen before the code.** `bootstrap/PARSER-SPEC.md` (13 sections, 907 lines) pins what both implementations must do: the 40 node kinds (5 `N_*`, 10 `S_*`, 25 `E_*`) at the host's `enum Kind` numbers, the AST representation, the subset in three sections, the expression parser's work stack, the position conventions (a node sits at its **introducing token**; `Return` at its expression, `If` at its condition, a call statement at the callee; a group adds no node; a binary node inherits its left operand's token), the dump format with five worked examples, the two-phase discipline (nothing reaches stdout until the parse has fully succeeded), and **95 diagnostics byte for byte** — E1–E9, P1–P62, B1–B22. The five frozen §9 examples are extracted from the spec **at run time** by the suite, so the document stays the single source of truth and a stale copy cannot pass.
- **The AST has no structs to live in, because the language has none yet.** It rides in **seven parallel `i32` arrays of 65536 entries** addressed by handle (handle = index + 1; 0 is "no node"): `nkind`, `ntok` (the introducing token — the source of position, name, number text and string value), `nfirst`/`nlast`/`nnext` (one sibling chain per node, so one append helper serves every list in the language) and `nty`/`ncount`. The expression parser is an **explicit work-stack state machine** — `vstack`/`ostacl`/`oprec` (256 each) and a 128-entry marker stack — rather than the recursive descent the twin uses; §10 of the spec proves the caps bound every stack.
- **The names are data, not code.** `bootstrap/gen_parser_names.py` is the single source of truth for the node-kind names and numbers and the type spellings. It emits the generated region of `bootstrap/aster.ast` and the twin's `tests/parser_names.h`, and it **cross-checks `src/aster.cpp`** — extracting `enum Kind` inside `struct Expr` and `struct Stmt` and refusing to emit unless the subset is a subsequence of the host's, in the host's order. A node set that drifts between the two implementations fails the generator, and `parser-checks.sh` re-runs it in `--check` mode.
- **The twin is independent by construction, not by claim.** `tests/parser-twin.c` (1455 lines) implements the same spec with a different shape wherever the spec leaves room: a **recursive descent** against the bootstrap's work-stack state machine, a struct-array AST against the seven parallel arrays, and — carried over from M3a's twin — the same scanner, `ctype`-free byte ranges and stdio. It matched byte for byte on the five frozen §9 examples, all 95 diagnostics, a 59-case boundary corpus (27 accepted, 31 refused, one past each edge), the caps at their edges, and the entire repository — including **the parser reading its own source** (7961 AST lines) and the library's (555).
- **The differential earned its keep: one real bootstrap bug, one shared slip, one wrong spec.** P50 — the over-32-arguments diagnostic passed the **Call node's id** to the token-position lookup, two different id spaces, and reported `1:11` where the callee token sat at `1:20`; the twin caught it. P37/P40 — two array-assignment diagnostics used `die_name_at` and interpolated the array name into a sentence the host throws bare (`expected '=' in array element assignmenta`); holding both implementations against the host compiler caught it, on both sides at once. And the spec's own frozen §9.4 dump was wrong: it placed `Return` at the `return` keyword where the host and §9.1's conventions both put it at the expression — the document was corrected to match the implementations. The twin also had a bring-up bug of its own (a missing `sum` level, so `+` never parsed), which is the independence claim demonstrated rather than asserted.
- **The M3a lexer suite is retired, and what covers the loss is named.** The token dump M3a wrote to stdout is gone, so `tests/lexer-checks.sh` and `tests/lexer-twin.c` — written against that dump — are deleted (`PARSER-SPEC.md` §12.1 records the decision). The parser suite re-pins every lexer diagnostic (E1–E9, same words and positions), and the AST dump observes the tokenization itself: identifier text through `Var` names, number conversion through `Num` values, string decoding through `String` values, token boundaries through positions, and operator spelling through the diagnostics (`x <<= 1` is B10 precisely because `<<=` is one token). `tests/lexer_names.h` survives — still generated by `bootstrap/gen_lexer_names.py`, now consumed by `tests/parser-twin.c`.
- **Thirteen mutation probes, each asserted able to fail.** The probes patch `bootstrap/aster.ast` itself — the group marker's `)`, `+`'s precedence, the P50 position, the P37 name interpolation, the C1 cap, P54's one-operator rule, B13's second index, the empty-call guard, the saturating cast, the shift range, the call's `)`, the else-if desugaring, the division-by-zero folder — and each is rebuilt, relinked and required to diverge from the twin on a targeted input. A probe that still matches is blind, and blind is a failure; the suite asserts each edit applied before it even builds. Two of the thirteen shipped blind on the first attempt (a precedence flip that changed no grouping, an else-if probe aimed at text that did not exist) and were re-aimed — the probe layer is only as good as its last miss.
- Resident suite `tests/parser-checks.sh` [11/11], **312 checks**: generator freshness (both generators), the delivery chain and the twin's strict build, zero-dependency (one UND symbol — the ELF null), the five frozen examples extracted from the spec, 96 diagnostic pins, position and format semantics (End token, CRLF, no trailing newline, groups add no node, two-phase stdout silence), the 59-case boundary corpus, 112 self-parsing sources with the two pinned dump lengths, the caps at their edges (C1 96/97, C2 95/96, E8 at and one past 1 MiB, E9 at and one past 65536, the 32-argument edge, and the densest E9-legal source — 65529 nodes, which is why C3's 65536-node cap is defensive rather than reachable), and the thirteen probes. Registered in `tests/ci.sh`, replacing the retired `lexer-checks.sh`.
- **No new example, so the baseline is untouched**: 330 lines, byte-identical (`tests/rebuild-baseline-v0.23.44.sh` re-verifies all of them). This round rewrites `bootstrap/aster.ast` (2390 → 2400 lines, 14165 instructions, 87 functions, 354 globals), adds `bootstrap/PARSER-SPEC.md`, `bootstrap/gen_parser_names.py`, `tests/parser_names.h`, `tests/parser-twin.c`, `tests/parser-checks.sh` and the suite registration, edits `bootstrap/LEXER-SPEC.md` to record the retirement — and deletes two files.

## v0.23.43-dev — the bootstrap compiler's lexer stage: Aster source in, the token stream out

- **Where this came from.** M3 of `SELFHOSTING-PLAN.md` is the bootstrap compiler itself, and the plan's own note is that it needs no compiler change — M2 just proved that end to end. The first increment (M3a) is the lexer: the stage that needs no heap, no AST and no linker, only stdin, stdout and the byte intrinsics. `bootstrap/aster.ast` reads one Aster source from stdin and writes the token stream to stdout, one token per line, built by the host compiler and linked against the M2 library exactly the way M2's consumer is (`build-obj bootstrap/aster.ast` + `build-obj stdlib/aster_std.ast` + `link-obj`, main object first). Like M2, the only edit to `src/aster.cpp` is the version constant.
- **The contract was frozen before the code.** `bootstrap/LEXER-SPEC.md` (13 sections) pins what both implementations must do: 72 token kinds numbered exactly as `enum class TK`, the C-locale character classes as exact byte ranges, 1-based byte-column positions (a tab is one column), the comment/identifier/number/string/operator rules including the maximal-munch lookahead that keeps `<<=` one token, the dump format with a worked example, and the nine diagnostics byte for byte. The frozen example and the nine messages are pinned **absolutely** in the suite, not just differentially — "the two implementations agree" is not evidence that both are right.
- **The names are data, not code.** `bootstrap/gen_lexer_names.py` is the single source of truth for the kind names and numbers, the 22 keywords and the packed name table. It emits the generated region of `bootstrap/aster.ast` (72 `K_*` constants, the 72-record × 12-byte `ktab`, `ident_is` and the `keyword_kind` chain) and the C twin's `tests/lexer_names.h`, and it **cross-checks `src/aster.cpp`** — extracting `enum class TK` and the lexer's keyword chain and refusing to emit on a mismatch. A token set that drifts between the two implementations now fails the generator, and `lexer-checks.sh` re-runs it in `--check` mode so a stale table fails CI rather than the differential.
- **Three language limits shaped the design, and all three are documented rather than discovered late.** An array may not exceed 1 MiB, so the source buffer is exactly that with **no sentinel byte**: `peek()` answers end-of-input by comparing the cursor against the length, which has the side effect that an **embedded NUL ends the scan** — exactly what the host compiler's `peek()` does, so the two cannot drift on it. The same cap forced a 65536-token ceiling with its own diagnostic (E9, the `End` token excluded, so 65536 real tokens are accepted). And `len` turned out to be the element-count builtin, not a usable parameter name — the helpers spell it `n`, and `LEXER-SPEC.md` §13 lists every reserved name the stage must avoid.
- **The twin is independent by construction, not by claim.** `tests/lexer-twin.c` implements the same contract with a different shape wherever the spec leaves room: a struct array instead of five parallel arrays, `ctype` instead of byte-range comparisons, a `switch` instead of the if-chain, `snprintf` where the Aster side uses the library's `utoa`, stdio instead of `read`/`write`, and the whole dump built in memory and written once (the two phases then hold by construction). It matched byte for byte on the frozen §9 example, the nine diagnostics, a 32-case boundary corpus, the 1 MiB and 65536-token edges, 500 randomized inputs, and the entire repository — including **the stage reading its own source** (4716 token lines) and the library's (1176).
- **The first mutation probes to break the bootstrap compiler on purpose.** Ten probes patch `bootstrap/aster.ast` itself — the tab in the space class, the `true` keyword branch, the hexadecimal guard, the escape error's position, both fixed-array caps, the `\n` decoding, the `End` token's column, the unterminated-comment error, and the dump's identifier text — each rebuilt, relinked and required to diverge from the twin on a targeted input. A probe that still matches is blind, and blind is a failure; the suite asserts each edit applied before it even builds.
- Resident suite `tests/lexer-checks.sh` [11/11], 183 checks: generator freshness, the delivery chain, zero-dependency (the linked binary carries one UND symbol — the ELF null), the spec pinned absolutely (§9 example, E1–E7 with exact positions, End-token/tab/NUL/comment semantics), the operator and keyword tables pinned byte-exact, the 32-case boundary corpus differentially, 114 self-lexing sources, the SRCMAX/TOKMAX edges, and the ten probes. Registered in `tests/ci.sh`.
- **No new example, so the baseline is untouched**: 330 lines, byte-identical. This round adds `bootstrap/aster.ast`, `bootstrap/LEXER-SPEC.md`, `bootstrap/gen_lexer_names.py`, `tests/lexer_names.h`, `tests/lexer-twin.c`, `tests/lexer-checks.sh` and the suite registration — no example, no test and no documented behaviour is edited.

## v0.23.42-dev — the Aster standard library's first slice: thirteen routines, one object, zero dependencies

- **Where this came from.** M0 (v0.23.40-dev) gave a program the bytes in, M1 (v0.23.41-dev) gave it somewhere to put them — and `SELFHOSTING-PLAN.md` M2 is the question those two raise: *now what does a bootstrap compiler actually write with?* The answer is thirteen routines in `stdlib/aster_std.ast`, pure Aster over the byte intrinsics, **no compiler change at all**: `memcpy`/`memset`/`memcmp` (token and node bytes), `strlen`/`strcmp`/`strncpy` (identifier and keyword matching), `utoa`/`itoa`/`utohex` (ELF fields, diagnostics), and an open-addressing hash table `hash_str`/`hash_put`/`hash_get` over two global arrays (the symbol and label table). The version bump is the only edit to `src/aster.cpp`.
- **The delivery shape was decided by a rule written down nine versions ago.** `include` shares *declarations only* — a body and an initializer stay in the file that owns them (v0.23.13-dev) — so a library cannot be an include. It ships as a relocatable object and the consumer declares `extern fn`: `aster build-obj stdlib/aster_std.ast -o std.o && aster build-obj app.ast -o app.o && aster link-obj app.o std.o -o app`, exactly the two-object pattern `examples/global_shared_main.ast` has always demonstrated. The suite exercises the whole chain, plus the edges: a bare `ptr` parameter refuses `&arr` (only `ptr<u8>` takes both a string literal and an array address), a wrong arity is refused, an undeclared routine is refused, a second definition of `memcpy` is refused by the linker, and **`std.o` imports nothing** — one UND symbol, the ELF null at index 0, thirteen functions and two globals defined. That last check is the zero-dependency discipline made mechanical rather than promised.
- **The parameter spelling was measured, not chosen.** Three candidates were probed before a line of the library was written: a bare `ptr` parameter takes a string literal (whose type *is* a ptr to NUL-terminated rodata) but **refuses `&arr`**; a `ptr[N]` global element takes a literal but refuses `&arr` too (`expected ptr, got ptr` — a message that names neither, which is why the probe exists); and **`ptr<u8>` takes both**. Every byte-buffer parameter in the library is therefore `ptr<u8>`, and the suite's first rejection pins the rule so a future "simplification" to bare `ptr` fails CI rather than failing a consumer.
- **The differential twin found a constant three times wrong — in the author's arithmetic, not the compiler's.** FNV-1a's offset basis `0xcbf29ce484222325` does not fit an i64 literal, so it enters as its two's-complement value, and the first two attempts at that value were both wrong by a few billion (the suite's slot indices disagreed with the twin's). The proof that the *compiler* was innocent is the nice part: `itoa` printed back, digit for digit, the wrong constant the source had asked for. The correct value is **-3750763034362895579**, now carrying the derivation in a comment. The lesson generalises: any constant past i64 is generated with Python, never written by hand.
- **And it found the one class of bug a differential *cannot* find.** `strncpy`'s first cut returned `i` *after* the NUL-pad loop had walked it to `n`, so every short source answered `n` instead of its copied length — and the C twin, written from the same sentence, made the identical mistake, so the outputs matched byte for byte. What caught it was reading the documented contract (`min(strlen(src), n)`) against the printed line (`NP 8` for a two-character source). A differential catches *disagreement*; only a stated invariant catches *shared* error, which is why the suite's case set exists in prose before it exists in code.
- **This is the first suite whose mutation probes target Aster source rather than the compiler.** Eight probes patch the library itself — the copy offset, the fill constant, the comparison's sign, the digit base, the strncpy return, the FNV multiplier, the hash mask, the miss sentinel — rebuild `std.o`, relink and require divergence. One of them earned its keep twice: masking to 511 *passed as blind*, because all three demo keys hash below 512, and a probe that cannot fail is decoration. It now masks to 1024 (the classic forgotten `-1` on a power-of-two capacity), which collapses the table into the first slots and moves every index.
- **Baseline 327 → 330 lines, the other 327 byte-identical — and this round compares all of them.** `tests/rebuild-baseline-v0.23.42.sh` filters this round's `stdlib_demo` rows, asserts the **whole** recorded baseline reproduces before it writes anything, and lands the total at 330. Every earlier script since v0.23.37 compared only the 309-row core, filtering the carried `fn_type`/`cb_table`/`fn_ret`/`call-stmt`/`copy` rows (and last round's `arena`) out of both sides; with the baseline file carrying them, a full 327-line comparison costs nothing and catches more, so the filter list shrinks to just this round's addition. Re-recording is not optional bookkeeping: ten resident suites (`condition`, `null-ptr`, `precedence`, `sizeof-len`, `struct`, `struct-array-field`, `array-address`, `array-elem-types`, `multi-dim-array`, `narrow-value-coverage`) read `tests/baseline/v0.23.5-dev/example-hashes.txt`, so an unrecorded example fails the gate until the script runs — which is exactly the instruction those suites print (`re-recording is tests/rebuild-baseline-*.sh's job`). Eight full-file diff it; six of them (`precedence`, `array-elem-types`, `struct-array-field`, `array-address`, `multi-dim-array`, `sizeof-len`) additionally filter each round's own family out of both sides and assert the surviving count is **288**, so the new example joined six filter lists too — the count survives because the filtered total grows by exactly the round's three rows (330 recorded − 42 filtered = 288, measured on the file, not assumed). The library is new files; no example, no test and no documented behaviour is edited, and the empirical run says so: 327 for 327, byte for byte.
- Resident suite `tests/stdlib-checks.sh` [8/8]: strict rebuild, the delivery chain, 28 output lines byte-identical to `tests/aster-std-twin.c` (which checks its own `utoa`/`itoa`/`utohex` against `snprintf` before printing anything, so a routine wrong on both sides is a coincidence the suite refuses to rely on), 3 rejections, the self-containedness check, the duplicate-symbol refusal, and the 8-mutant layer. The library is 664 instructions, 13 functions, 2 globals; the shipped consumer `examples/stdlib_demo.ast` is both the readable example and the differential driver, as `examples/arena.ast` was for M1.

## v0.23.41-dev — a growable heap: `mmap`, `brk` (the memory side of self-hosting)

- **Where this came from.** v0.23.40-dev closed the first hard self-hosting blocker — a program can now read a byte in. The second was blunter still: **there was nowhere to put anything.** A no-libc program had exactly two kinds of memory, the 8 KiB stack frame and the `.bss`, and a compiler's token table, AST and symbol table do not fit in either. `SELFHOSTING-PLAN.md` M1 names the fix and its two shapes: a bump allocator over a global arena (zero compiler changes) or the two system calls that grow the address space — this round ships the second as `mmap`(222) and `brk`(214), and `examples/arena.ast` shows the first riding on top of it.
- **These are the first intrinsics whose *result* is an address, and that is the whole story of the round.** Every earlier syscall intrinsic answered an `i32` — a byte count, a descriptor, an `-errno` — so `syscallInsn` could always read its answer with `MOV Wd, W0`. `mmap` answers a pointer: under qemu the guest mapping lives around `0x4000_0081_2000`, far above 4 GiB, and reading it through `W` hands back `0x00000000_7fxxxxxx` — a plausible-looking address that faults on the first store. The helper now takes the answer's width from the intrinsic (`Ty::Ptr`/`Ty::I64` → `MOV Xd, X0`) and the two heap intrinsics are the only callers that ask for it. `m_mmap_result` narrows the read back to 32 bits on purpose and asserts the suite notices.
- **An i64 argument is the other half, and it was a silent bug waiting to happen.** `mmap(addr, length, prot, flags, fd, offset)` carries `length` and `offset` as 64-bit values — the first i64 arguments any intrinsic has taken — and the staging loop chose its `MOV` by "is it a ptr?". An i64 argument staged through `W` truncates, and the case that makes it visible is exactly the one the suite ships: a length of **`0x1_0000_0000` (4 GiB)** maps fine at full width (demand-zero, lazy) but truncates to **0**, and the kernel rejects a zero length with `EINVAL`. `mmap_huge` pins that value; `m_mmap_argwidth` reverts the staging to the ptr-only test and asserts the case diverges.
- **Six arguments is the widest any intrinsic carries, and the discipline did not change.** `mmap` needs x0..x5 — more than `write`'s three — but the hazards are the ones v0.23.40-dev already survived: all six destination temporaries are allocated up front and distinct, loaded, then released top-down (`releaseTemp` is strict LIFO). The pool is sixteen wide and `temp()` throws a clean "expression too complex" rather than aliasing, so the only way to exhaust it is an adversarially nested call.
- **The contract is the one the round before established, in both passes.** `checkCall` types all six arguments (a ptr address; i64 length and offset, where a literal widens exactly as `store_i64`'s value does and a ptr or bool is refused; i32 prot/flags/fd) and answers `ptr`; `gen` re-checks with `exprIsPtr` and funnels through `syscallInsn`. Codegen's `callType` — the lightweight "what does this call yield" that `exprType` reads — learns both names too, because without it a `let heap: ptr = mmap(…)` is typed `i32` and refused as a mismatch: the first time a non-`load_ptr` intrinsic has ever had to be registered there. A user `fn mmap`/`fn brk` still shadows the intrinsic, and both shadow cases assert the user function wins. A failing call answers **`-errno` as a pointer** (`mmap` with a bad offset returns `-22`, and poking through it faults) — the honest libc-free contract, same as `close`'s `-9`.
- **The allocator is not a builtin, and that is deliberate.** No `malloc`/`free` intrinsics ship: the bump allocator is *written in Aster* — `examples/arena.ast` maps one page, hands out `heap + cursor` with a moving cursor, and reclaims the whole arena with `cursor = 0`, which is exactly the shape a parse-emit-exit compiler wants. `ptr + i32` is a byte offset and `store_u8`/`load_u8`/`store_i64`/`load_i64` are the accessors, so everything above the mapping is ordinary language. `munmap` is not shipped either — the process exiting is the deallocator, which is the zero-dependency answer.
- **What it does *not* do.** It adds no `argc`/`argv` (`main` stays `() -> i32`, still `_start`), no `mprotect`/`munmap`, and no allocator of its own. It touches no existing path: for every pre-existing intrinsic the widened tests make the same decision the old ones did, so a program that never names `mmap`/`brk` compiles to the bytes it always did — **the 324-row baseline reproduces byte for byte** (see `tests/rebuild-baseline-v0.23.41.sh`; only `arena`'s three rows are new, total 327).
- **Coverage: `tests/heap-checks.sh`, registered in `ci.sh`, with the shipped example `examples/arena.ast` and its C twin `tests/arena-twin.c`.** (1) a strict `-Werror` rebuild; (2) **5 gcc-differential cases** — a 4 KiB anonymous page poked at five offsets (the page's last byte included), a 4 GiB mapping (the i64-width tripwire), the bootstrap's read-source pattern (`openat`→`fstat`→`mmap` a file at a page-aligned offset→`close`→read it back through `load_u8`), the `sbrk` shape (`brk(0)` to query, grow by a page, use and read back the fresh memory), and the arena example against its twin; (3) **10 rejections** — the argument contract for both intrinsics, including the bool-in-an-i64-slot refusal; (4) **2 shadow cases** — a user-defined `mmap`/`brk` wins, observed through a counter in the exit status; (5) **5 mutation probes** — renumber `mmap` 222→223 and `brk` 214→215, narrow the result read back to 32 bits, revert the i64 argument width, and delete the `mmap` dispatch; each asserts both the break and the "before" fact.

## v0.23.40-dev — raw system calls: `read`, `openat`, `close`, `fstat` (the input side of self-hosting)

- **Where this came from.** v0.23.39-dev shipped and closed its own record by naming the one thing Aster could not do: *"编译器距离自举还差什么？"* — the answer was a language that was **~80% of the way there in principle** but had two hard blockers, and the first was blunt: **there was no way to read a byte in.** `write` (x8=64) and `main`'s `exit` (x8=93) were the *only* system calls the compiler emitted; a program could print and quit but never receive. The answer's own minimal path — *"加一个 `read` syscall 内建… 保持零依赖"* — is this round, widened just enough to matter: the four system calls a self-hosting compiler needs to pull a source file in and push an ELF out, all still `SVC #0`, all still with no libc. `SELFHOSTING-PLAN.md` is written alongside it as the roadmap this is milestone M0 of.
- **The numbers are the AArch64 ones, and getting them wrong is the bug that shipped.** `read`=63, `close`=57, and `fstat`=**80** are asm-generic; but AArch64 has **no plain `open`** — 56 is `openat(dirfd, path, flags, mode)` (four arguments, `AT_FDCWD=-100` for the current directory), and **79 is `newfstatat`**, not `fstat`. The first cut used 79 for `fstat` and a three-argument `open`; the differential suite caught both — `fstat` silently stopped filling the stat buffer and `open` failed outright — and the resident `m_fstat` mutation probe renumbers 80→79 to prove the suite still notices. `exit`(93)/`write`(64) had already pinned this numbering; this round completes it.
- **`syscallInsn` is `write`'s staging, factored once.** Every intrinsic funnels through one helper — park every live temporary in the frame, generate each argument, stage it through the scratch grid, load x0..xn, `MOV X8, #num; SVC #0`, read the i32 result from w0, restore — the exact register dance `write` performs because x0/x1/x2 are simultaneously the syscall argument registers and the first three temporaries of the w0–w15 pool. Two of the hazards `write` had already survived were re-learned here: the destination temporaries must be **allocated up front and distinct** (releasing between arguments makes `temp()` hand back the same register, so loading argument *i* clobbers x0 already staged for an earlier one — the `read(256, buf, 256)` strace), and they must be **released top-down** (`releaseTemp` is strict LIFO — an out-of-order release is an internal error). Both are pinned in the suite.
- **The contract is the same as `write`'s, in Sema and in codegen.** `callType` types each argument and answers `i32`; `gen` re-checks with `exprIsPtr` (codegen has no `typeOf` — it reads the syntax) and dispatches only when the program has not defined a same-named function, so a user `fn read` still shadows the intrinsic exactly as it shadows `write`. `read(fd, buf, len)` / `openat(fd, path, flags, mode)` / `close(fd)` / `fstat(fd, buf)` are all refused on the wrong argument count or the wrong argument kind, naming the offending argument.
- **These are the raw kernel returns, not libc's.** A failing call answers **`-errno`** (a `close` of a never-open fd returns `-9`, which lands 247 in the exit status), because the intrinsic *is* the system call — there is no libc wrapper normalising it to `-1`. That is the honest libc-free contract, and it is why the `close_badfd` case's C oracle uses the same raw `SVC` in inline asm: every glibc entry point, `close()` and even `syscall()`, converts `-9` to `-1` and would diverge for a reason that is not a bug.
- **What it does *not* do.** It adds no heap — `SELFHOSTING-PLAN.md` M1 gets the bootstrap its memory from a global arena over `u8[1<<20]` buffers (or, later, `mmap`/`brk` intrinsics), never from an external allocator. It adds no `argc`/`argv` — `main` stays `() -> i32` and is still `_start`; the bootstrap reads its source from stdin (`read(0, …)`) and writes its ELF to stdout (`write(1, …)`), so the shell redirect supplies the filename. It touches no existing path: a program that never names `read`/`openat`/`close`/`fstat` compiles to the bytes it always did.
- **Coverage: `tests/syscall-io-checks.sh`, registered in `ci.sh`, with the shipped example `examples/copy.ast` and its C twin `tests/copy-twin.c` (both a stdin→stdout cat).** (1) a strict `-Werror` rebuild; (2) **5 gcc-differential cases** — a 256-byte stdin cat, a 7-byte-chunked cat (the count carried across loop iterations is what a clobbered x0 corrupts), `openat`+`read`+`write`+`close` of a real file, `fstat` dumping the 8 raw bytes of `st_size` (offset 48 on AArch64), and `close` of a bad fd returning raw `-EBADF`; (3) **7 rejections** — the argument contract for all four intrinsics; (4) **2 mutation probes** — renumber `fstat` 80→79 (must diverge from the C oracle) and delete the `read` dispatch (must stop compiling); each asserts both the break and the "before" fact.
- **Baseline 321 → 324 lines, the other 321 byte-identical.** `tests/rebuild-baseline-v0.23.40.sh` filters this round's `copy` rows (and `fn_type`/`cb_table`/`fn_ret`/`call-stmt`'s, which the 309-row comparison has always filtered), asserts the 309 pre-existing rows reproduce before it writes anything, and lands the total at 324. The new branches are keyed on the intrinsic names and reached only by a program that calls one, so no existing example moves a byte. One resident tripwire moved with the source: `narrow-int-abi-checks.sh`'s `loadStackOff(`/`storeStackOff(` call-site counts (16 → 17, 11 → 12), because `syscallInsn`'s staging loops add one of each — the same increment the suite recorded for `write` in v0.23.21-dev, now carrying both entries in its comment.

## v0.23.39-dev — a discarded-call statement: `foo();` and `h.onClick(41);`

- **Where this came from.** v0.23.38-dev shipped a callback table and was asked, three times, whether a function still needed a variable to catch its return: *"现在的函数执行还需要一个变量来接收吗？"* — the answer was yes, because Aster has **no expression statement at all**, and the follow-up *"那没返回值的函数也需要吗？"* surfaced the deeper fact — Aster has no `void` and no bare `ptr`'s way to mean "I don't care" — and *"有什么优劣？"* named the trade-off and the narrow form worth taking: allow a call written for its side effect alone, but only a call. This is that round: `foo();` and `h.onClick(41);` discard the result and run the callee; `x;`, `a+b;` and the assignment forms keep their readings, so the language gains no meaningless expression statement.
- **It is deliberately narrow — only a Call or a FieldCall reaches it.** `Statement()` gains a `Stmt::Expr` kind and a new branch that runs *before* the field-assign dispatch, gated by `isCallStatement()` — a peek that walks `h.x.y(` to the `(` without consuming a token, so `h.onClick(41)` (a discarded field call) is told from `h.field = v` (a field store) and from `h.field` (a bare read). `x;` and `a+b;` are not Calls, so they fall through to the existing dispatch and are still refused (*"expected let, assignment, return, if, while, for, break, or continue"*); the assignment forms (`=`, `+=`, `a[i].f = v`) are untouched. The narrowing is pinned in the source guard and in the rejection matrix — a bare variable and an arithmetic expression are still refused, and a discarded call is still checked for argument count (both forms) and for being a function field.
- **The type checker runs first, exactly as a kept call.** `Sema::checkStmt`'s `Stmt::Expr` case calls `typeOf(*s.expr)` and nothing else, so a discarded `f(1, 2);` is still refused (*"wrong argument count calling f: expected 1, got 2"*) and a discarded `h.tag(1);` is still refused (*"cannot call field 'tag': its type is i32, not a function type"*) — the argument-count check lives independently in codegen too, which is why the mutation layer (m2) proves the Sema check by removing the field-kind refusal, not the count. The "fire-and-forget" value of the feature is that the side effect runs; the dropped answer is never bound.
- **Codegen generates the call, then releases the result register.** `gen`'s `Stmt::Expr` arm is `int d=gen(*s.expr); releaseTemp(d);` — the call is emitted at the widths its own type declares (a discarded `i64` call still stages at full width and writes its global), and the temporary `gen` returned (the top of the X0–X15 pool) is released the same way an assignment releases the value it just stored, so the pool cannot leak across statements. The callee's side effects all run; only the answer is dropped.
- **What it does *not* relax.** It does not make `x;` or `a+b;` statements, it does not weaken the assignment/`++`/`+=` positions, and it does not touch the "expressions are side-effect-free" design for anything but a call (a call already runs its body, whether or not the caller keeps the answer — `let r = h.onClick(41) + 0;` was always legal). A discarded call is checked as hard as a kept one, so the only thing the old rule actually blocked was writing the discard explicitly.
- **Coverage: `tests/discard-call-checks.sh` [8/8], registered in `ci.sh`, with the shipped example `examples/call-stmt.ast` and its C twin `tests/call-stmt-twin.c` (both exit 56).** (1) a strict `-Werror` rebuild; (2) **9 source guards** — the `Stmt::Expr` kind, the `isCallStatement()` peek, the parser branch and the statement construction, the Sema case and its `typeOf`, the codegen arm and its `gen`/`releaseTemp`, and the narrowing comment; (3) **9 gcc-differential cases** — a direct call, a struct-field call, an `i64` result, zero arguments, a `bool` result, a `ptr` result, ten arguments with the last two on the stack, a loop, and a "harmless drop" case whose exit depends only on a nearby computation (proof the drop corrupts no register); (4) the example against its twin; (5) **4 rejections** — a bare variable, an arithmetic expression, and wrong argument count on a direct and a field discarded call; (6) a 6-row coverage map; (7) **4 mutants** — the parser branch (a discarded field call must stop compiling), the Sema check (a non-function field call must become accepted), the codegen emit (the side-effect-laden direct call must diverge from C), and the `isCallStatement()` peek (a discarded field call must stop compiling).
- **Baseline 318 → 321 lines, the other 318 byte-identical.** `tests/rebuild-baseline-v0.23.39.sh` filters this round's `call-stmt` rows (and `fn_type`/`cb_table`/`fn_ret`'s, which the 309-row comparison has always filtered), asserts the 309 pre-existing rows reproduce before it writes anything, and lands the total at 321. The discard is pure codegen on top of a normal call, so no existing program reaches a new branch: a kept call compiles to the same bytes, a bare `ptr` still stages at 64-bit width, and a struct's layout is unchanged.

## v0.23.38-dev — a callback table: `fn` fields in a struct, and a function that returns one

- **Where this came from.** v0.23.37-dev gave a function pointer a signature — `let fp: fn(i32) -> i32 = inc;` — and closed its own record by naming what it had deliberately left out: *"Two positions are refused with positioned diagnostics: a struct field of function type … and a function returning a function type"*. Those two refusals were the round's own scope line, not a verdict on the design, and they left the shape a callback table actually has unwritable: a `struct` of handlers (`struct Handlers { onClick: fn(i32) -> i32, onMove: fn(i32, i32) -> i32 }`) had to be a `struct` of bare `ptr`s, so every call site was unchecked and staged at the legacy 64-bit width. This round opens both positions, and adds the one call form that makes the field worth declaring — `h.onClick(x)`, a call written where the field is.
- **A field carries a signature beside its eight bytes, and the layout is unchanged.** `StructField` gains `FuncSig funcSig; bool isFunc=false;` — the same parallel-signature pattern `Binding`, the slot table and the globals already use — and `structDeclaration()` captures it where it used to throw. The field's storage type is still `Ty::Ptr` and its length is still 8, so every existing struct's layout, offset table and byte-for-byte codegen is untouched; what the signature buys is the **check** at every store into the field (a struct literal and a field assignment) and the **widths** at a call through it. An `fn` field may not be an array (*"an array of function pointers is not supported: Handlers.onClick"*) — a `cb[4]` would be a second, separate feature and a bare `ptr[4]` field is unaffected.
- **`h.onClick(x)` is its own expression kind, and that is the whole reason it works.** `Expr::FieldCall` is new, not `Expr::Call` with a flag, because every call site — `gen`, `checkCall`, `callType` — keys on `e.name`, and v0.23.24-dev's "the function always wins" rule would silently reroute a field whose name matches a function in scope: with `fn onClick` beside `Handlers.onClick`, `h.onClick(41)` would call the *function* and answer 100 instead of 42. The suite pins that case (`ct_clash`) and the mutation layer pins the parser branch that builds the kind. A `Field` node is reused as the callee (`e.a`), `e.name` stays empty, and `postfix()`'s loop admits a `(` after a field.
- **A call through a field is checked and staged by the field's own signature.** `Sema::checkFieldCall` looks the field up from the host struct's type: a field that is not `fn` is refused (*"cannot call field 'tag': its type is i32, not a function type"*), the **argument count** is checked (*"wrong argument count calling field 'cb': expected 1, got 2"*), each argument runs through the shared `checkArgument`, and the call's type is the signature's **return type**. The staging sequence already knew how to read a signature (v0.23.37-dev), so `gen`'s `FieldCall` arm is one line — `emitCallSeq(e, fs, 0, 0, true)` — and an `i64` return is read at full width, a `bool` one as a bool, a `ptr` one as eight bytes.
- **The callee is read *before* the arguments take X0–X7, and this is the one codegen decision the round had to get right.** `emitStructAddr` — the address of `h.cb`, whether `h` is a local, a `ptr<S>` parameter or a nested field — needs a temporary register, and the temporary pool **is** X0–X15. Reading the callee after the argument loads (the position an ordinary indirect call reads its own, from a symbol) would hand the field's address to a register that already holds argument 1, so the field callee is read into X9 immediately after `--callDepth` and before the register loop, and the ordinary path keeps its old instruction exactly (`if(indirect&&e.k!=Expr::FieldCall)emitCalleeAddr(9,e.name);` — a bare-ptr indirect call emits the same bytes it always did). The suite pins both arms and the mutation layer puts the read back in the wrong place.
- **A function may now return a function pointer, with the signature in the return slot.** `fn pick(which: i32) -> fn(i32) -> i32 { … return inc; }` captures the signature in `Function::returnFuncSig`/`returnIsFunc` where the parser used to refuse; the driver collects it into a `returnFuncSigMap` that Sema reads per function (`retIsFunc`/`retFuncSig`), and `Stmt::Return` checks a returned pointer against it — so `return wide;` where the function promised `fn(i32) -> i32` is a compile error at the `return`, not a mismatch discovered at the first call. The value a call hands back **answers** that signature too (`funcSigOfExpr` consults `returnFuncSig`), which is what makes `apply(pick(1), 20)` one check spanning two functions: the getter's promise and the callee's parameter, compared where the argument is written.
- **The parameter side is keyed by function name, because a callee's declaration has to be visible at every call site.** v0.23.37-dev carried parameter signatures *inside* the `Function` being checked, which is enough for the call sites in that function's own body and no others — a call in a different function could not see what `apply`'s parameter asked for. `ParamSig { bool isFunc; FuncSig sig; }` plus a `paramFuncSigMap` collected by the driver fixes that, and the record's `isFunc` flag is what distinguishes `fn() -> i32` (an empty parameter list, a real signature) from "no signature was declared".
- **What a returned address still cannot do.** `pick(0)(20)` is refused (*"cannot call the result of this expression: assign it to a fn(...) variable or a fn(...) field first"*), as is a call on a subscripted field's result — a call's result is not a value you can take an address of, and the refusal says where to put it instead. Assign it to a `fn(...)` variable, to a `fn(...)` field, or hand it to a `fn(...)` parameter: all three are covered, and all three carry the signature with them.
- **Coverage: `tests/callback-table-checks.sh` and `tests/function-return-fn-checks.sh`, both [8/8], both registered in `ci.sh`, with `examples/cb_table.ast` (exit 87, twin `tests/callback-table-twin.c`) and `examples/fn_ret.ast` (exit 108, twin `tests/function-return-fn-twin.c`).** The callback-table suite: (1) a strict `-Werror` rebuild; (2) **22 source guards** — the field's signature member, its capture and its arrival in the layout table, the array refusal, the `FieldCall` kind and the two parser branches, `funcSigOfExpr`/`sigEqual`/`checkPtrSig`, the field-call type check, the parameter map, and the three codegen arms including both sides of the callee-read position; (3) **12 gcc-differential cases** — a local host, a `ptr<H>` parameter called through and reassigned inside a helper, the **name-clash** case (42, not 100), the `i64` return width, zero arguments, ten with the last two on the stack, a nested host, a read-out into a `fn` variable, reassignment, a loop, and `bool`/`ptr` returns; (4) the example against its twin; (5) **8 rejections** — a literal and an assignment of the wrong signature, the wrong argument count, a non-`fn` field, an array of fn-pointers, a call on a call's result, a subscripted field, and a global struct constant holding one; (6) a 7-row coverage map; (7) **6 mutants** — the value resolver, the comparison, the field capture, `gen`'s signature hand-off (the `i64` case must diverge), the callee-read position (the `ptr<H>` case must diverge), and the parser's `FieldCall`. The function-return suite: (1)–(2) **16 source guards** pinning the return slot, its capture, sema's seed and check, the resolver that answers a call's result, the `ParamSig` record and the parameter map, the two driver collections, and the on-the-spot refusal; (3) **12 gcc-differential cases** — the getter itself, the **hand-off** (`apply(pick(1), 12)`, the case the return slot exists for), the `i64` width, the empty parameter list, `bool`/`ptr` returns, two getters of different signature, reassignment, a loop, ten arguments, a global `fn` slot, and a value landing in a `fn` **field** (both halves of the round in one line); (4) the example against its twin; (5) **6 rejections** — a returned fn-pointer of the wrong signature, wrong argument count, wrong return type only, handed to a parameter wanting another signature, stored into a field wanting another signature, and called on the spot; (6) a 7-row coverage map; (7) **6 mutants** — the return check, sema's seed, the parser's capture, the driver's collection, the parameter side, and the on-the-spot refusal.
- **Eight pre-existing suites moved a pin, and the full CI caught every one.** The round's first full run came back 8 red, and none of them was a behaviour: six suites count baseline rows and had to be told about the two new examples (each answered 294 instead of 288); `indirect-call-checks.sh` pinned `if(indirect)emitCalleeAddr(9,e.name);` in both a guard and its mutant m3; `wide-int-literal-checks.sh` counts SXTW sites and this round's field call added the eleventh (an `i32` result read at the field's declared return width); and `struct-array-field-checks.sh`, `multi-dim-array-checks.sh` and `sizeof-len-checks.sh` spelled a `StructField`, an `s.fields.push_back` and `Expr::Kind`'s tail that this round widened — the last of which is now pinned *without* the enum's tail, so a later round adding a kind does not have to move it again. `struct-array-field`'s m2 mutant spelled `postfix()`'s loop before it gained a `(` arm.
- **The v0.23.37 suite is re-pointed, not replaced.** `tests/function-type-checks.sh` pinned the two refusals this round retires, in its guard layer and in its rejection matrix, so both are now inverted: the guards assert the retired text **stays retired** (a refusal nobody watches for is worse than no refusal), the matrix refuses what the opened positions now allow *inside* them (a returned fn-pointer of the wrong signature, an array of fn-pointers), and its 8 mutants were re-pointed at the new lines (m7 is the return-slot check, m8 the array refusal). Its 15 differential cases and its 7-row coverage map are unchanged and still pass — the proof, from the other side, that opening a refused position did not disturb what the refusal was protecting.
- **Baseline 312 → 318 lines, the other 312 byte-identical.** `tests/rebuild-baseline-v0.23.38.sh` filters this round's `cb_table` and `fn_ret` rows (and `fn_type`'s, which the 309-row comparison has always filtered), asserts the 309 pre-existing rows reproduce before it writes anything, and lands the total at 318. Nothing that does not declare a function type reaches a new branch: a bare `ptr` still stages every scalar argument at 64-bit width and still answers `i32`, a bare-`ptr` indirect call walks exactly the instructions it always did, and a struct with no `fn` field lays out as it always has.
- **What this deliberately does *not* do.** It does not add an array of fn-pointers (`cb[4]`), a fn-pointer **parameter of a fn-pointer parameter**, a nested function type as an *argument* type (`fn(fn(i32) -> i32) -> i32`), or a call on a call's result; it does not make the signature part of `Ty` (it still rides beside the value, which is why every pre-existing row reproduces); and it does not change what a bare `ptr` does anywhere — the round widens where a signature may be *declared*, not what an undeclared pointer means.

## v0.23.37-dev — a function pointer that carries its signature: `fn(P1,..,Pn) -> R`

- **Where this came from.** The v0.23.24-dev round shipped *"the round the candidate queue had named as a language-design round of its own"* — `op(x)`, a call through a `ptr` variable — and closed it with one design decision stated outright: *"There is no function type, so there is no signature"*, hence every scalar argument rode at 64-bit width and the call answered `i32`, and its own "deliberately not included" line named the follow-up: *"a function type (typed variables, signature checking — the larger round that would retire the 64-bit staging rule)"*. This is that round. A function pointer may now be declared **with its signature** — `let fp: fn(i32) -> i32 = inc;` — and an indirect call through it is checked and code-generated exactly like the direct call it stands for.
- **The signature rides *beside* the ptr, never inside `Ty`.** The storage type of a typed fn-pointer is still `Ty::Ptr` — an address is an address — so `struct FuncSig { std::vector<Ty> params; Ty ret=Ty::I32; };` is carried in parallel to the binding, the slot and the global, following the exact pattern `paramDims`/`slotDims` set for array dimensions: `Stmt`/`Global`/`Binding` gain `FuncSig funcSig; bool isFunc=false;`, `Function` gains `paramFuncSig`/`paramIsFunc` for the parameter form, and Codegen gains `slotFuncSig`/`slotIsFunc` (frame slot → signature) plus a `globalFuncSig` map. Because the type itself is untouched, **a bare `ptr` behaves exactly as it did**: its `funcSigOf` answers null, the legacy 64-bit staging and `i32` answer stand, and every program written before this round compiles to the same bytes — 309 of 309 baseline rows reproduce.
- **The parser learns one type spelling, captured at three declaration sites.** `parseType`'s new `case TK::Fn:` branch reads `fn (` params `) -> R`, stashes the result in `pendingFuncType`/`pendingFuncSig` and answers `Ty::Ptr`; the local `let`, the parameter list and the global declaration each capture the pending signature into their record and reset the flags (`needType` clears them at entry so a stray pending value cannot leak into an unrelated type). Two positions are **refused with positioned diagnostics**: a struct field of function type (*"a struct field cannot have a function type (use a pointer instead)"*) and a function returning a function type (*"a function cannot return a function type"*). A global fn-pointer **may be left uninitialized** (`let gop: fn(i32) -> i32;` zero-fills into `.bss`, the one spelling the new branch had to add) — exactly as a global `ptr` always could.
- **Sema checks a typed call like the direct call it stands for.** `Sema` gained a `globalFuncSig` map (file-scope signatures) and a `funcSigOf` resolver (local binding, then global), and `checkCall`'s indirect branch now consults it: the **argument count** is checked, each argument runs through the same `checkArgument` a direct call uses (so an `i32` argument to an `i64` parameter is the same legal widening it always was, and a `bool` to an `i32` parameter is the same refusal), and the call's type is the signature's **return type**. A bare `ptr` callee keeps the v0.23.24 rule unchanged: a struct argument is still refused (*"a composite needs a signature to lay it out"*) and the answer is still `i32`.
- **Codegen stages by the signature and reads the result by it.** `emitCallSeq` takes `const FuncSig* sig` and its `at()` lambda answers `sig->params[i]` when there is one — which is what retires the 64-bit staging rule for typed callees: an `i32` argument rides in a `W` register, an `i64` one in a full `X` register, and a **struct argument is laid out as a composite** (the 12-byte `Tri` case splits across two registers) instead of being refused. The result type `rt` is the signature's `ret` for an indirect call, so an `i64` return is read at full width (the old rule collapsed it to `i32` — the suite pins this with a case nested inside an addition, because `emitCallSeq` only MOVs its result when the destination temporary register is non-zero), and `callType` answers the signature's return type so `let r: i64 = fp(x);` type-checks. The `at()` priority is load-bearing **only** for the struct case: for scalars the 64-bit stage already served both widths (the v0.23.24 design), which is why the mutant layer pins the struct witness rather than a scalar one.
- **Two independent resolvers, one contract.** Sema's `funcSigOf` reads `Binding`/`globalFuncSig` (`find`), Codegen's reads `slotFuncSig`/`globalFuncSig` (`lookup`) — the same split every other type property has, so the two passes cannot disagree about a signature any more than they can about a stride. `compileProgram` builds the file-scope map once (`if(g.isFunc) globalFuncSigMap[g.name]=g.funcSig;`) and hands it to both passes.
- **Coverage: `tests/function-type-checks.sh` [8/8], registered in `ci.sh`, with the shipped example `examples/fn_type.ast` and its C twin `tests/function-type-twin.c` (both exit 115).** (1) a strict `-Werror` rebuild; (2) **source guards** pinning every piece — the `FuncSig` record, the parser's `fn` branch and its capture at all three declaration sites, the two refusals, the uninitialized-global branch, `Binding`'s fields, both `funcSigOf` resolvers (and that there are exactly two), `checkCall`'s signature check, the `gen` call that hands the signature over, `emitCallSeq`'s signature-first `at()` and signature `rt`, `callType`'s typed answer, and the `globalFuncSigMap` wiring; (3) **15 gcc-differential cases** — a local, reassignment to two functions, the `i64`-argument width centrepiece, an `i64` return, a negative `i64`, `bool`/`u32` returns, a global (assigned at run time, and called at `i64` width), a fn-pointer **parameter** applied inside a helper, zero arguments, three mixed-class arguments, ten arguments with the ninth/tenth on the stack, a **struct by value** (12 bytes, two registers), a loop and nesting; (4) the shipped example against its twin; (5) **9 rejections** — wrong count (local and global), a `ptr`/`bool` argument to an `i32` parameter, a non-`bool` to a `bool` parameter, the two type misspellings (no arrow, no parentheses), and the two position refusals; (6) a 7-row coverage map; (7) **8 mutants** — sema's resolver (a struct argument must stop compiling), the staging width (a struct must stop compiling), the result width (the `i64` return must diverge), the `gen` hand-off (diverge), the parser's `fn` branch (a typed declaration must stop compiling), the global wiring (diverge), and the two refusals (each must lose its diagnostic).
- **The v0.23.24 suite is re-pointed, not replaced.** `tests/indirect-call-checks.sh`'s source guards followed `emitCallSeq`'s new signature and its `at()`/`rt` guards pin both arms — the signature-first width **and** the bare-`ptr` fallback (`return indirect?Ty::I64:…` stays pinned, because the fallback *is* the contract) — and its whole battery, differential cases and 8 mutants still pass unchanged. That is the proof of the round's central claim from the other side: the new feature did not disturb the old one.
- **Baseline 309 → 312 lines, the other 309 byte-identical.** `tests/rebuild-baseline-v0.23.37.sh` filters this round's `fn_type` rows, asserts the 309 pre-existing rows reproduce before it writes anything, and lands the total at 312. This closes the v0.23.24-dev *"no function type"* design decision — the 64-bit staging rule is retired for typed callees and stands, untouched, for bare `ptr`.

## v0.23.36-dev — `--bounds-check` now guards array *parameter* subscripts too

- **Where this came from.** Two rounds left this exact gap open on purpose: v0.23.34-dev noted *"the array length is not part of the parameter type … so there is no bounds check on a parameter — same as C"*, and v0.23.35-dev closed the length into the parameter only for `sizeof`/`len` — *"the dimensions answer these two operators and nothing else: a parameter subscript stays unchecked"* — and its validation report named the next round outright (*"a bounds-checked array parameter is the round that would close that"*). This is that round. It is **not** a language change: `--bounds-check` already existed and already trapped local and global subscripts; a parameter was the one array shape it could not see, because the two length tables everything else reads from — `localArrayLength[slot]` and `arrayLengths[name]` — were never filled for a parameter.
- **The fix is a third, narrow length table that nothing else reads.** `Codegen` gained `paramArrayLength[slot]` — frame slot → total element count of an **array parameter** — filled in the parameter-setup pass from the dimensions `f.paramDims[i]` the v0.23.35 round already carries (`paramArrayLength[slot] = dimsProduct(f.paramDims[i])`), and consulted **only** by the two bounds-check sites. It is deliberately *not* `localArrayLength`, because `gen(Var)` keys off `localArrayLength.count(slot)` to decide whether a bare `a` resolves to the frame slot or to the pointer value stored in the slot (v0.23.34-dev): handing the parameter a `localArrayLength` entry would make `a` silently resolve to the frame slot and silently break every call that relies on the decayed pointer. The existing `arrayLengthOf`/`gen(Var)`/`AddrOf` type machinery is untouched, which is exactly why a default build moves not a byte.
- **One read path and one write path, both guarded, identically to local/global.** A 1-D read `a[i]` routes through `emitElemAddr`'s pointer branch; after the index register is generated, the round calls `checkArrayBounds(paramArrayLength[slot], index)` then `emitBoundsCheck(paramArrayLength[slot], index, r)` — the same `CMP widx, #len` + `B.LO` over `BRK #1` (encoding `0xd4200020`) that local and global arrays emit, so an out-of-range parameter read raises **SIGTRAP, exit 133**, under exactly the same flag. A write `a[i] = v` routes through `gen(Stmt::Assign)`; the round adds the same pair of calls when the assigned name resolves to a slot holding a parameter length. A compile-time-constant out-of-range subscript (`a[4]` on an `i32[4]`) is still rejected by the always-on `checkArrayBounds` named-parameter overload, **with or without** the flag — same message, `array index out of bounds for 'a': index 4, length 4`.
- **Multi-dimensional parameters check per dimension for free.** A 2-D parameter `a[i][j]` already feeds `slotDims[slot]` from `f.paramDims[i]` (the same line that fills `paramArrayLength`), so the existing `emitIndexAddr` per-dimension walk (`indexChainOf` → one `emitBoundsCheck` per level) applies automatically — no second code path. The round's own suite proves a row OOB and a column OOB each trap under the flag while a valid `a[1][2]` runs clean.
- **Opt-in, and silent by default — structurally.** `emitBoundsCheck` opens with `if(!boundsCheck) return;`, so a default build emits no test and a parameter subscript behaves exactly as before (and exactly as C). The feature adds no example, no syntax and no change to the two length tables that codegen reads for addressing, so the byte baseline is unchanged: **309 of 309** rows reproduce, and the round adds no `examples/*.ast` row.
- **Coverage: `tests/array-param-bounds-checks.sh` [8/9], registered in `ci.sh` beside `array-address-checks.sh`, with `tests/array-param-bounds-twin.c` (the gcc twin `pick(int a[4], int k){return a[k];}`, both exiting 6).** (1) a strict `-Werror` rebuild; (2) **source guards** pinning the new member (`paramArrayLength`), its init fill (`slotDims[slot]=f.paramDims[i]` and `paramArrayLength[slot]=dimsProduct(...)`), the read-side guard (`if(paramArrayLength.count(slot)){`), the write-side guard (`if(!s.name.empty()){int aslot=lookup(s.name);`), and that `arrayLengthOf` still consults `localArrayLength` (the separation the design depends on); (3) **acceptance under qemu** — in-range read and write through a parameter return the same value with and without `--bounds-check`; (4) **trap acceptance** — out-of-range read, write and negative parameter subscripts raise SIGTRAP (133) under the flag and do not trap by default; (5) **multi-dimensional parameter** checked per dimension (valid index runs; row/col OOB trap); (6) **compile-time rejection** — a constant out-of-bounds parameter read is refused at compile time, flag or not; (7) **a gcc-differential pair** — Aster (`--bounds-check`) against the cross-compiled twin for in-range parameter reads; (8) **a 2-mutant layer** — dropping the `paramArrayLength` init must make the trap go away (the mutant no longer traps), and dropping the two read-side check calls must make the out-of-range read fall through without trapping.
- **What this deliberately does *not* do.** It does not change `gen(Var)`'s frame-slot/pointer resolution for a parameter, so `return a;` stays refused and a parameter subscript's *stride* is unchanged — only its *run-time bounds* gain a guard. It does not make a parameter subscript checked by default; the `--bounds-check` opt-in rule the v0.23.1 round set stands. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.36.sh` is unnecessary because there is no new example. This closes the v0.23.34-dev/v0.23.35-dev *"parameter bounds check absent"* line — the one item the previous two array rounds named as out of scope — for the run-time guard, while the compile-time `sizeof`/`len` answers were already closed in v0.23.35-dev.

## v0.23.35-dev — `sizeof` and `len`, and an array parameter that remembers its length

- **Where this came from.** The roadmap carried two "ask the compiler" questions a program could not ask: *"sizeof, and a way to ask an array for its length in an expression"* — the very item v0.23.31-dev had listed as out of scope. Both are small, both fix a real gap (a program had to hard-code `4`, `16`, `4` and re-derive them at every use), and they turned out to share almost all their machinery, so they are one round.
- **`sizeof` answers bytes; `len` answers the element count.** `sizeof(i32)` is 4, `sizeof(i64)` is 8, `sizeof(ptr)` is 8 (a pointer is an address, exactly as in C), `sizeof(i32[4])` is 16, `sizeof(S)` is the struct's laid-out size, and `sizeof(row.cells)` is an array field's. `len(i32[4])` is 4 and — the point that separates it from the row count — `len(i64[2][3])` is **6**, the product of the dimensions, not 2. Both spellings work: a **type** (`sizeof(i32[4])`, `len(P)`) or an **expression** (`sizeof(w)`, `sizeof(row)`, `len(a)`, `len(s.xs)`).
- **The two operators fold to an `i32` constant at compile time, and nothing downstream learns a new concept.** The type spelling folds in the parser (`primary()` already has the type and the array literal in hand); the expression spelling folds in `Sema::typeOf`, which is the one place that has the binding's dimensions. The folded value lands in `Expr::n`, so `gen` materialises it exactly like a `Num` and every constant path (`constantInteger`, `isConstExpr`, `foldConst`) reads it unchanged. Two `Expr::Kind`s (`SizeOf`, `Len`) and two fields (`ty`/`idims` for a type-form argument, `a` for an expression-form one) are the whole data-model change.
- **The real fix is that an array *parameter* now carries its length.** Before this round `fn f(a: i32[4])` decayed `a` to a bare pointer and threw the extent away (`Binding{pty, 0, …, {}}`), so `len(a)` inside `f` had nothing to answer from. `arrayParamType()` now hands back the dimension list it was already reading and the parser keeps it in `Function::paramDims`; `Sema::check` fills the binding with those dimensions (`len` = the product). This is what lets `len`/`sizeof` see a parameter at all, and it reuses the existing array queries — `arrayOperandOf` and a new `arrayElemCountOf` that returns the *grand total* rather than the outermost dimension. (C's own `sizeof` on such a parameter is still the pointer's 8; Aster answers the array's 16, which is what the caller passed — the C twin spells that out by measuring a real array type.)
- **It is new syntax only, so no program that compiled before changes by a byte.** The two identifiers are intercepted in `primary()` before the generic-name path; an existing program that never writes `sizeof` or `len` never reaches the new branches. Layer [8/9] asserts all **288** pre-existing baseline rows reproduce byte for byte, and `tests/rebuild-baseline-v0.23.35.sh` re-records with **306 → 309** rows (only `sizeof_len.ast` is new).
- **One honest refusal, in two spellings.** `len` of something with no element count is a compile error, not a silent answer: `len(x)` on a scalar, `len(p)` on a `ptr` (`len() requires an array, not a scalar or pointer`) and `len(i32)` / `len(P)` on a non-array *type* (`len() requires an array type, e.g. len(i32[4])`). `sizeof` of a scalar, a struct or a pointer is always well-defined, so it never refuses.
- **Coverage: `tests/sizeof-len-checks.sh` [9/9], registered in `ci.sh` beside `multi-dim-array-checks.sh`, with `examples/sizeof_len.ast` and its C twin `tests/sizeof-len-twin.c` (both exit 255).** (1) a strict `-Werror` rebuild; (2) **source guards** — the two kinds, the two fields, `dimsProduct`/`sizeofTypeValue`, the `primary()` intercept and its parse-time fold, the `len(i32)` refusal, `arrayParamType`'s out-parameter and its fill, `Function::paramDims`, the parse-loop collection, the `Binding{pty, plen, …, pd}` fill, `arrayElemCountOf`/`foldSizeOfExpr`, the `typeOf` fold, the two type-system `return Ty::I32` arms, the `gen` materialisation and the `constantInteger` fold; (3) **25 behavioural cases under qemu** — every spelling (type/expression) × every scope (type literal, local, parameter, global, struct instance, struct array field) × every width (i32/i64/u8/ptr), 1-D and 2-D, plus `len + sizeof` composition; (4) **3 gcc-differential pairs** — local and parameter arrays, struct and array-field scalar widths, and the shipped example against its twin; (5) **11 rejections** — `len` of a scalar/ptr/parameter-ptr/scalar-type/struct-type, four `sizeof` spelling errors (missing `(`, missing `)`, and a zero-length array type), and two contextual-keyword reads (`return len;` and `sizeof(len)` with `len` a local, both `expected '(' after len` — the names are not reserved, but nothing that reads them is anything but the operator); (6) a **25-row coverage floor**; (7) a **5-mutant layer** split across the three rule kinds (a parameter forgetting its length must now refuse, the expression-form not folding and the type-form ignoring its array literal must diverge, `len` reporting the outermost dimension must diverge, `len` of a scalar no longer refusing must now compile); (8) **306 of 306 pre-existing baseline rows byte-identical, 3 new** — `tests/rebuild-baseline-v0.23.35.sh` filters this round's `sizeof_len` rows, asserts the rest reproduce, and lands the total at 309; (9) the example's exit status.
- **One pre-existing guard moved its pin, and the full CI caught it.** `tests/operator-checks.sh` (the v0.23.17 round) pinned `Expr::Kind`'s tail as `…, BitNot, Cond } k;`; this round appends `SizeOf, Len` after `Cond`, so the guard now pins the kinds without the enum tail — the pair itself is guarded by `sizeof-len-checks.sh`'s own source-guard layer, so nothing is left unpinned. A full run's only red was that one guard: it is a test-only change, no compiler source moved.
- **What this deliberately does *not* do.** It does not make `sizeof` a **statement** or accept it without parentheses; it does not add a `typeof`, a `alignof`, or `sizeof` of a **function type**; and it does not change a **pointer's** `sizeof` away from 8 (the address is 8 bytes whatever it points at, which is the one place Aster and a decayed C parameter agree). The round also leaves the array-parameter **bounds check** absent, as it has been since v0.23.34-dev — a parameter is a pointer, and `sizeof`/`len` are the compile-time answers, not a runtime guard. That runtime guard is now closed by **v0.23.36-dev** (`--bounds-check` also traps an out-of-range parameter subscript).

## v0.23.34-dev — arrays as parameters and returns, strided `ptr<T>`, and a wired-up Lifecycle example

- **Where this came from.** The compiler could already hand an array to a function by reference (`&arr`, v0.23.30-dev) but only at four-byte stride, and could not take an array as a *parameter* at all — every array a function touched was a global for exactly that reason. The user was offered the next three items and answered *"把那三件一起补了"*: (1) arrays as parameters and return values, (2) pointers that carry their element's stride so `&i64[4]` / `&u8[4]` are no longer refused, and (3) the Lifecycle example that closes the README carry-forward about the `ANativeActivity` lifecycle callbacks.
- **Arrays as parameters decay to a typed pointer.** `fn sum(a: i32[4]) -> i32 { … a[i] … }` reads `a[i]` at the element's real width — `i32` at four bytes, `i64` at eight — because the parameter's element type is recorded once in `slotElemTypes` and read by both Sema (`typeOf`) and Codegen (`emitElemIndex`), so the two passes cannot disagree about the stride. A struct array parameter reaches its fields: `fn get(v: V3[2]) -> i32 { return v[1].a; }`. The array length is not part of the parameter type (a pointer carries no length), so there is no bounds check on a parameter — same as C (closed for `--bounds-check` in v0.23.36-dev).
- **`&arr` is no longer width-gated, and `ptr<T>` names the stride.** `Sema::arrayOperandOf()` in `typeOf(AddrOf)` now answers `tyPtrToElem(element)` for any element width, and `parseType` accepts `ptr<i64>` / `ptr<u8>` / `ptr<V3>` (the existing `ptr<S>` stays a struct pointer). A `ptr<T>` carries its element's byte width in `Ty::ew` plus the element's kind/sid, and `p[i]` strides at that width. `(&arr)[i]` indexes through the address directly — postfix now lets `[` follow an `&`, closing the chain with the named-array form. One honest guard: a strided pointer must not land in an **untyped** `ptr`, which would still stride four bytes and read the wrong element silently, so `let p: ptr = &w;` on an `i64[2]` is refused with a message that points at `ptr<i64>` or an array parameter; a `ptr<V3>` does not go into a `ptr<Q>` either.
- **Functions return a typed pointer.** `fn get(w: ptr<i64>) -> ptr<i64> { return w; }` round-trips a `ptr<i64>` through a call; `return a;` from an array parameter is still rejected as a dangling frame pointer. The `Ty` lattice gained three fields (`ew`/`ekind`/`esid`) and three free helpers (`tyPtrToElem`, `ptrElemType`, `tyIsPtrToElem`) because a pointer element cannot be a nested `Ty` (the element type is incomplete where the pointer is declared), so it is stored as kind+sid and reconstructed on use.
- **The Lifecycle example is wired and driven off-device.** `examples/lifecycle.ast` installs the seven `ANativeActivityCallbacks` lifecycle slots — `onStart`, `onResume`, `onPause`, `onStop`, `onDestroy`, `onConfigurationChanged`, `onLowMemory` — at offsets 0..48 (the window/input slots 56..96, which `native_render.ast` and `native_touch.ast` fill, are left alone), each bumping a counter that `aster_lifecycle_count(i)` reads back. `tests/lifecycle-callbacks.sh` builds it as an AArch64 `.so`, loads it under `qemu-aarch64` through a C host (`tests/lifecycle-harness.c`) with a host liblog stub (`tests/liblog-stub.c`) in place of liblog, calls `ANativeActivity_onCreate`, invokes each installed entry and asserts the counters — the same instructions Android runs, with only the loader (glibc, not bionic) and the log provider differing.
- **Coverage: `tests/array-address-checks.sh` [9/9] (updated) and `tests/lifecycle-callbacks.sh` [4/4] (new), both registered in `ci.sh`.** The array-address suite gained strided-pointer capability cases (u8/u16/i64 element widths through `&arr` and `ptr<T>`, a `ptr<V3>` reaching fields, a `ptr<i64>` returned and re-bound), a rejection matrix for the untyped-`ptr` stride guard, and an updated source guard plus the `[8/9]` filter for the new example; `tests/rebuild-baseline-v0.23.34.sh` asserts the 303 pre-existing baseline rows byte-identical and 3 new (the lifecycle example's three build modes). Two source guards elsewhere were re-aimed for the round's core edits (`postfix()`'s `[` after `&`, the `rejectBool`/`ptrToAssignable` call-site counts). No program that compiled before changes by a byte: **306 of 306** baseline rows reproduce, 0 regressions.

## v0.23.33-dev — `-g` grows a third section: `.eh_frame`, so a debugger can walk a stack

- **Where this came from.** It is the natural second half of the debug-information slice the roadmap had already scheduled as the line after `.debug_info`: *"The remaining debug-info work is call-frame information (`.eh_frame`), so a debugger can walk a stack rather than only print the frame it is in."* v0.23.32-dev made the frame base free (`DW_AT_frame_base = DW_OP_breg31 + 0`), which is exactly why this round is small: a debugger could already *read* every local, but it could not *unwind* — there was no `.eh_frame`. The round is again **not** a language change, so it is its own version, the rule v0.23.29-dev set when it split the four candidate rounds into one-theme versions. It reuses the patch-site / relocation mechanism v0.23.32-dev built, which is the whole reason it lands cleanly on all five consumers.
- **The core observation: a whole function's unwind table is six bytes.** Every Aster frame is a fixed **8192 bytes** (`SUB SP, SP, #8192`) and SP does not move again inside a body, so there is no frame pointer, no push/pop bookkeeping and no variable frame size — one CFA rule (from one instruction past the prologue, `CFA = r31 (sp) + 8192`) and, for a body that returns, one return-address rule (`r30` at `CFA − 8`). The entry, which *exits*, never stores `x30`, so its FDE has no such rule. The `preservesRa` flag (set opposite `Codegen::isMain`, and true for `main` in a shared object, where `main` is an ordinary returning function) is the only thing a function contributes to its FDE.
- **The CIE is copied from `aarch64-linux-gnu-gcc`'s real object, not the spec, and the suite checks it byte for byte.** Augmentation `zR`, code alignment 4, data alignment −8 (`SLEB128 0x78`), return-address column 30, augmentation data `0x1b` (`DW_EH_PE_pcrel | sdata4`), and the initial instruction `DW_CFA_def_cfa: r31, 0`. An FDE is `[length][cie_ptr][initial_location: pcrel sdata4][address_range: udata4][aug byte][cfi…][nop pad to 4]`; `initial_location` is a displacement from its own field, so a static image and a `.so` write it directly while an `ET_REL` object carries it as `R_AARCH64_PREL32` (261) against the function — confirming against gcc's own `.o` is what pins the layout.
- **The same patch-site idea serves the unwinder too.** `encodeEhFrame` writes each FDE's `initial_location` as a placeholder and records `(offset, symbol, addend)`; `writeObject` emits `R_AARCH64_PREL32` against the function, `writeElfBytes` and both `.so` writers resolve it from the segment addresses they compute, and `linkObjects` / `linkSharedObjects` rebuild one FDE per function with a `cie_ptr` back to the single merged CIE and an `initial_location` that points at the function's raised address. The `.eh_frame_hdr` is one sorted row per FDE (`function − header_vaddr`, `fde − header_vaddr`) under `PT_GNU_EH_FRAME`, and both sections sit in their **own `PT_LOAD`** because an unwinder reads them out of the running image — appending them to an existing load would move a boundary every other offset is computed from.
- **Four write paths and two linkers, all carrying the table.** `writeObject`, `writeElfBytes`, `writeSharedObject` (SysV-hash `.so`) and `writeSharedObjectDyn` (gnu-hash `.so`) each emit `.eh_frame` + `.eh_frame_hdr` + the two segments; `linkObjects` and `linkSharedObjects` merge them, one unit per input object, raised to that object's text address. Laid out after everything that already existed (and `SHF_ALLOC`, so the loader can find it), so **no pre-existing byte moves**: 303 of 303 baseline rows reproduce, with 0 new rows.
- **Coverage: `tests/eh-frame-checks.sh` [9/9], registered in `ci.sh` beside `debug-info-checks.sh`, with `tests/ehframe-decode.py` — a decoder written for this suite that reads the CIE/FDE bytes straight out of the ELF (no pyelftools, no objdump) and runs the CFI program.** (1) a strict `-Werror` rebuild; (2) **off by default** — no `.eh_frame`, no `.eh_frame_hdr`, no `PT_GNU_EH_FRAME` in any product without `-g` (checked across the 101 shipped examples too); (3) **additive** — `.text` compared byte for byte with and without the flag, and `.rela.eh_frame` carrying `R_AARCH64_PREL32` against every function; (4) **the CIE equals gcc's** — byte-for-byte against `aarch64-linux-gnu-gcc -O2 -c` for the same program; (5) **one FDE per function, agreeing with `.symtab`** — each `[begin, end)` equals its FUNC symbol's address and size; (6) **the CFI is tied to the code** — the CFA rule starts one instruction in (where `objdump` says `SUB SP, SP, #8192` ends) and `r30` is saved at `CFA − 8` by every returning body, never by the entry; (7) **the header is self-consistent and reachable** — `.eh_frame_hdr` names `.eh_frame`, carries one sorted row per FDE pointing at it, and both sections sit inside a `PT_LOAD` with a `PT_GNU_EH_FRAME` on the header; (8) **two independent readers agree** — `readelf --debug-dump=frames` and `llvm-dwarfdump --eh-frame` must describe the same functions and the same rules; (9) **it survives linking and running** — two objects produce one raised table, a shared object keeps every function's, and qemu says the images behave exactly as without `-g`; and a final mutation layer halves the CFA offset and drops the return-address rule and requires the suite to notice. Steps 4–6 are the ones that matter: they check the compiler against gcc, against the symbol table and against `objdump`, not against a number it produced.
- **What this deliberately does *not* do.** It does not emit **`DW_AT_call_frame_info`**, `DW_AT_call_file`/`DW_AT_call_line` on inlined work, location lists (an Aster local lives at one slot for its whole life) or a type DIE for a **function type**. It emits **DWARF v4, not v5**, and uses `SHF_ALLOC` `.eh_frame` rather than the `.eh_frame_hdr`-less compact form some linkers prefer. The byte baseline is not re-recorded: `tests/rebuild-baseline-v0.23.33.sh` asserts 303 pre-existing rows byte-identical and 0 new before it writes anything.

## v0.23.32-dev — `-g` grows a second section: DWARF v4 `.debug_info`

- **Where this came from.** The user was offered four candidate rounds at once — a struct array field, taking the address of a whole array, multi-dimensional arrays, and DWARF `.debug_info` — and answered *"这4项一起做"*. This is the fourth and last of them, and the only one that is **not** a language change: it adds nothing a program can write. It is therefore its own version rather than a slice of a language release, which is the rule v0.23.29-dev set when it split the four into three versions. The roadmap had carried it, in one line, since it scheduled the four: *"v0.23.32-dev | DWARF `.debug_info`: compilation unit, base types, function and variable DIEs (P4.2 follow-up)"* — and that line is also the scope, which is the useful part of writing it down in advance: the round emits exactly those four things and no more.
- **What was missing, in one sentence.** `-g` (v0.23.12-dev) let a debugger answer "which `.ast` line is this instruction?" and nothing else: the output held **no names, no types and no frame description**, so a local was an unnamed slot at an unnamed offset and a breakpoint by variable was impossible.
- **The interesting part: the frame base is free, and that is what makes the whole round small.** Every Aster frame is a fixed **8192 bytes** (`SUB SP, SP, #8192`) and SP does not move again inside a body, so `DW_AT_frame_base` is `DW_OP_breg31 + 0` — *SP itself* — and a variable's `DW_AT_location` is `DW_OP_fbreg(slot*8)`. No CFA rules, no `.eh_frame`, no return-address column: a debugger that can read SP can read every local. **Parameters ride the same rule**, because AAPCS64 arguments are spilled into slots 0..n-1 on entry (a struct taking `ceil(size/8)` of them), which is why a `DW_TAG_formal_parameter` is described exactly like a local and the encoder needs no separate notion of a parameter's home.
- **The second idea is that every address is *patched*, and each patch names a symbol.** The line table raised all of its addresses by one text base; `.debug_info` cannot, because a subprogram's `low_pc` is *that function's* address and a global's is *that object's*. So each address field is written as zero and recorded as `(offset, symbol, addend)` — `.text` for the unit, the function's own name for a subprogram, the object's for a global — and carried in **`.rela.debug_info`** as `R_AARCH64_ABS64` (257), the same relocation the line table uses, against a real symbol index. That is what makes one encoder serve five consumers: `writeObject` records the relocations, `linkObjects` and `linkSharedObjects` resolve them from the merged symbol map, and `writeSharedObject`/`writeSharedObjectDyn` resolve them from the segment addresses **they** compute. Nothing has to be told an address twice.
- **Types are emitted before anything that names them, and de-duplicated through one cache.** A `DW_FORM_ref4` is a *forward* offset — a DIE can only point at one that already exists — so `encodeDebugInfo` emits every type a function, a parameter, a local or a global will name before it emits the first variable, and `DwarfDieWriter::types` maps a type key to the DIE it already made. The keys make the C readings fall out: **an array is recursive** (`i32[2][3]` is two elements of `i32[3]`, not a flat six), a **`ptr<S>` reserves its reference and fills it after the recursive call** (a pointer may point at the struct it is a field of, whose DIE does not exist yet), and an untyped `ptr` points at a `DW_TAG_unspecified_type`.
- **Two constants were wrong the first time, and only an independent reader caught them.** `llvm-dwarfdump` rendered every type reference one DIE short — `i32[2]` where the source said `i32[2][3]` — because **a `DW_FORM_ref4` counts from the first byte of the unit *header*, not from the first DIE**, and the writer was handing out offsets into its own DIE buffer (the 11-byte header is prepended afterwards). And it printed `DW_TAG_partial_unit` where an unspecified type belonged: **`DW_TAG_unspecified_type` is `0x3b`**, and `0x3c` is the partial unit it was being confused with. Both are invisible to a decoder that trusts what it is given, which is the argument for `llvm-dwarfdump` being a witness in the suite and not just a debugging aid.
- **The linker's bug was the same class of mistake, and it is the one the suite was written to find.** Two `-g` objects linked to **two units whose `low_pc` were both the image's text base**: the second unit was raised to where *the image* starts rather than where *that object's* text landed, because the unit's patch names `.text` and the linker gives `.text` one address for the whole image. The line table never had this problem — it raises by an object-relative offset — so the fix is to carry the same thing: a `.text` patch's **addend becomes that object's offset in the merged text**, and the resolution `symbolVaddr[".text"] + addend` is then right for every object at once. `add2` sitting at `0x401030` while its unit claimed `0x401000` is the exact assertion that now pins it.
- **Four write paths, not one, and the two that were easy to forget are the ones that got wired last.** `writeObject` (an ET_REL) and `writeElfBytes` (a static image) came first; `writeSharedObjectDyn` (a gnu-hash `.so`) resolved its patches from the segment addresses it computes. But `build-so` has **two** paths — without a soname and without imports it takes `writeSharedObject`, the original SysV-hash writer — and `link-so` goes through `linkSharedObjects`, which is a *third* linker. Left alone, `-g` would have produced a `.so` with a line table and no `.debug_info`, which is the kind of inconsistency a user finds and a suite does not. All four now carry the sections, laid out after everything that already existed so that **no pre-existing byte moves**: 303 of 303 baseline rows reproduce, with 0 new rows (this round adds no example).
- **Coverage: `tests/debug-info-checks.sh` [9/9], registered in `ci.sh` beside `debugline-checks.sh`, with `tests/debuginfo-decode.py` — a decoder written for this suite that reads `.debug_abbrev` and `.debug_info` straight out of the ELF section table (no pyelftools, no objdump) and rebuilds the DIE tree.** (1) a strict `-Werror` rebuild; (2) **off by default** — no `.debug_info` and no `.debug_abbrev` in an executable, a PIE, an object or a shared object built without `-g`; (3) **additive** — `.text` compared byte for byte with and without the flag, and `.rela.debug_info` carrying `R_AARCH64_ABS64` against `.text`, a function and a global; (4) **the unit is anchored** — `low_pc`/`high_pc` read back from `readelf` rather than trusted, and `producer` naming the version the source says it is; (5) **one subprogram per function**, each `low_pc` and size equal to the values its own symbol has in the symbol table, its frame base `breg31+0`, its `decl_line` the line `fn` is written on; (6) **every variable reachable** — a local or parameter at an ascending 8-byte slot with the first at the frame base itself, on the source line it is declared on, with the type it was declared with; a global at `DW_OP_addr` equal to its symbol's address; (7) **the type DIEs are real** — a struct's byte size and each member's offset, an array's subrange, `i32[2][3]` spelled as an array *of* `i32[3]`, an 8-byte pointer, and no reference that points outside the unit; (8) **an independent reader agrees** — `llvm-dwarfdump` must produce the same functions and the same variables, DIE for DIE; (9) **the suite can still fail** — a copy of the source with every frame slot shifted by one must be caught. Steps 5 and 6 are the ones that matter: they check the compiler **against the symbol table and against the source**, not against a number the compiler also produced.
- **The suite's decoder found its own bug on the way, and it is the same bug as the linker's.** Reading the linked image, it printed `<bad-ref:70>` for every type in the second unit: a `DW_FORM_ref4` is relative to **the unit that holds it**, and the decoder was treating it as an offset into `.debug_info` — which is the same thing only for the first unit. `llvm-dwarfdump`, which parses unit by unit, resolved them correctly, and the disagreement is what identified which of the two was wrong.
- **What this deliberately does *not* do.** It does not emit **`DW_AT_call_frame_info`**, `DW_AT_call_file`/`DW_AT_decl_column` on inlined work, a `DW_TAG_lexical_block`, or a type DIE for a **function type** — `let fp: ptr = f;` still has no signature to print. It describes **a variable that moves** only as one slot for its whole life (no location lists) and nothing **optimized away** (there is no optimizer). It emits **DWARF v4, not v5**, and uses `DW_FORM_string` rather than a `.debug_str` section — one more section for a compiler whose debug output is a few hundred bytes. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.32.sh` asserts **303 pre-existing rows byte-identical and 0 new** before it writes anything. (The `.eh_frame` it deliberately left out — SP *is* the frame base, so a debugger could print locals without it, but could not *walk* a stack — is exactly what **v0.23.33-dev** adds.)

## v0.23.31-dev — a second subscript: `T[N][M]`, where `a[i]` is a row and `a[i][j]` the element

- **Where this came from.** The user was offered four candidate rounds at once — a struct array field, taking the address of a whole array, multi-dimensional arrays, and DWARF `.debug_info` — and answered *"这4项一起做"*. This is the third of them, and the one the roadmap kept rescheduling: v0.23.29-dev and v0.23.30-dev both carried `T[N][M]` in their plans, and v0.23.30-dev split it out again when building `&arr` showed the two share no code. It is the item two previous rounds each named as out of scope — v0.23.28-dev ended with *"no multi-dimensional array"* and v0.23.29-dev with *"a nested array field is multi-dimensional arrays, the next language round"* — so the language's arrays have been one-dimensional by design since v0.22.49-dev and this is the round that changes that, exactly once.
- **What was missing, in one sentence.** A subscript was the last thing you could do to an array: `a[i]` *was* the element, and that was the end of the expression, so `a[i][j]` was a syntax error and a grid had to be flattened by hand (`a[i*3+j]`, with the 3 written out and re-derived at every use).
- **The interesting part: it is the same decay one level in, and no new type carries it.** In C, `a[i]` on an `int[2][3]` is a *row* — the address of three ints — and `a[i][j]` is the element. Aster already has exactly that shape: an array name decays to a `ptr` (v0.23.30-dev made that address reachable by name and by `&`), so `a` is a `ptr`, `a[i]` is a `ptr`, and `a[i][j]` is `i32`. The round therefore adds **no `Ty::Kind`**, no array type in the lattice and no pointer-with-a-stride: the type system does not move at all. What changes is only *which number each subscript multiplies by*.
- **The stride rule is the whole feature.** A subscript at dimension *k* strides by `dims[k+1] * … * dims[L-1] * sizeof(elem)`. For the innermost subscript that is `sizeof(elem)` — the one stride a one-dimensional array has always had, which is why no pre-existing byte moves — and for an outer one it is the product of the dimensions below it: **12** for a row of a 2×3 `i32` grid, **24** for a row of a 2×3 `i64` one, **4** for a row of a 2×3 `u8` one. `count` and `len` stay the *total* element count and the outer length respectively, so the frame reservation, the broadcast initializer, `.data`/`.bss` sizing and `layoutStruct` are all untouched; the dimensions travel beside them in a new `dims` vector (a local `Binding`, the global `arrayDims` map, a `StructField`, and codegen's `slotDims`).
- **Five places moved together, and none of them is a new mechanism.** (1) **`arrayDimList()` reads one `[N]` per dimension** at every declaration site — a local, a global in all three branches, a struct field — while `dimsTotal()` bounds the total the way the one-dimensional spelling always did, so `i32[1000][1000]` is still refused by the same 1..1000 / 1..1048576 rule and `i32[0][3]` is refused where the length is read. (2) **One chain shape** serves assignment and expression alike: the array's name rides on the innermost `Index` node and each subscript above it is another `Index` whose `a` is the chain below and whose `b` is this subscript — which is why `a[i][j] = v` and `a[i][j]` reach the *same* address computation, and a single subscript still comes back as itself, leaving the one-dimensional path unchanged in every respect. (3) **Sema walks the chain** (`indexChainOf`): dimension *k*'s bounds come from `dims[k]`, the answer is a row unless this is the innermost subscript, and *every* subscript in the chain is checked. (4) **Codegen computes every subscript first and materializes the base address after** in `emitIndexAddr()`, because evaluating a subscript can materialize a global's address into X16 — which is exactly where the base is about to go — and then scales each subscript by `emitElemStride` (a shift for a power-of-two stride, a 32-bit materialize plus `UMADLL` otherwise, v0.23.28-dev's rule reused). (5) **A chain that stops short of the elements addresses a row, and a store to a row is refused**, in both assignment forms — including the single-subscript spelling, which arrives from the parser as itself and is told apart from a chain by the subscript count the parser records (`Stmt::subs`).
- **The round found four holes in its own first draft, and each one is a rejection-matrix row now.** `a[1] = 5` on a two-dimensional array was **accepted** — a single subscript comes back from the parser as a bare expression, so the row test that looks at the chain's shape never saw it, and the fix is the parser-recorded count (`s.subs < 2` is a one-dimensional store and must not be judged as a row). `a[true][0]` was accepted: the first version of the chain walk checked only the *outermost* subscript, so an inner `bool` literal rode through the hole the per-level loop exists to close. `x[0][1]` on a **scalar** reported "pointer indexing is not supported yet" instead of "cannot index non-array variable: x", because the ptr-chain check was placed before the inner subscript's own type error. And a one-dimensional read regressed to the *unnamed* bounds message (`array index out of bounds:` without the array's name), because the chain path took over the last remaining `checkArrayBounds(uint32_t, …)` call — the level-0 named base now calls the named overload again. All four were found by the suite, not by reading, which is the argument for the suite.
- **Coverage: `tests/multi-dim-array-checks.sh` [9/9], registered in `ci.sh` after `array-address-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — `arrayDimList`'s leading `[` consumption, four `dimsTotal` sites, `indexSubscripts` carrying the count, the interleaved `Dot || LBracket` postfix loop admitting a bracket above a bracket, `IndexChain`/`indexChainOf`/`indexChainIsRow`/`arrayDimsOfName`, the per-level loop, `Binding`'s `dims`, `emitIndexAddr`/`emitElemStride`/`slotDims`/`globalArrayDims`, the `levels = depth + 1` walk, the short-chain stride line, the row-store gate, `unsigned subs = 1;`, and the empty-name ptr-chain check; (3) **12 behavioural cases under qemu** — a 2-D write/read, computed subscripts on both levels, a row handed to a function (local and 3-D), a global grid, a struct field, an `i64` grid at stride 24, a `u8` grid at stride 1, a row as a `ptr` value, a compound assign through the chain, and chains inside two nested `for` loops; (4) **4 gcc-differential pairs** — 2-D and 3-D with rows to a function, `i64`/`u8`/field grids, a global grid written through a row, and `examples/multi_dim_array.ast` against its C twin `tests/multi-dim-array-twin.c`, both exiting **255**; (5) **22 rejections** — row stores in four spellings (single subscript, compound, 3-D, field) plus a `for` step, a row into an `i32` and into an `i32` parameter, two levels on a `ptr`, a bool subscript at either level, three bounds messages, a zero dimension, a too-large total, three bases that are not arrays (scalar, unknown, 1-D global/field in the too-many-subscripts spelling), and a row in a condition; (6) a **36-row coverage map**; (7) an **8-mutant layer**; (8) **288/288 pre-existing baseline rows byte-identical, 3 new**; (9) the example's exit status.
- **The mutants split three ways, because the rules are of three kinds.** Withdrawing a *refusal* (the row store, the per-level check) must **now compile** — the mutant accepts what the real compiler refuses, and the rejection matrix above is what pins the refusal. Withdrawing an *acceptance path* (the chain builder, the leading `[`, the local and global dimension registration) must **not compile** — a program that used to build now does not. And damaging *arithmetic* must **diverge**: m1 drops the short-chain stride so a row is one element wide, witnessed by a row-sum of 15 that becomes 9; m2 drops the outer stride multiply, and its witness deliberately reads `a[0][2]` rather than the element it just wrote — a read back through the same broken chain cancels the damage, so the witness lands on an element the broken *fill* had written last (3 real, 5 broken).
- **Ten resident suites were updated on the record, and the first full CI run is what found the second five.** The five that were known while the round was being built: `array-bounds-checks.sh` pinned the 1-D message and stays green only because the named overload is back on the level-0 path; `array-elem-types-checks.sh` refused `struct P { x: i32[2][2] }` — **legal now**, since a field may be multi-dimensional — and its m5/m10/m11/m12 mutants aimed at spellings this round rewrote (the element-type answer now comes from the chain branch, and the length arithmetic is spelled `dimsTotal`); `struct-array-field-checks.sh`'s `StructField` guard and its m4 both pointed at the pre-`dims` spellings; and `precedence-checks.sh` and `array-address-checks.sh` each carry the byte-baseline filter, which gained this round's family. **The full CI run then surfaced five more of exactly the kind the history has recorded before** (v0.23.24-dev, v0.23.28-dev): count guards whose subject this round legitimately grew — `condition-checks.sh` counted 17 `rejectBool(` occurrences and now counts 18, the 17th call being the per-level chain walk; `wide-int-literal-checks.sh` counted 8 SXTW leaves and now counts 9, the ninth being the chain read's own leaf, the twin of the one-dimensional statement two arms below it; `local-array-checks.sh` and `for-loop-checks.sh` each counted four `ADD Xd, SP, #slot*8` frame bases with `sh=0` and now count five, the fifth being `emitIndexAddr`'s — the chain path materializes the same local base, after its subscripts, which is the whole X16 ordering rule; and `sema-checks.sh` pinned `struct Binding { … }` and now pins the field it gained. Every count was raised to the number the source has, with the new site named at the guard — none was weakened, and the mechanical re-evaluation of the remaining count guards in the tree found no sixth casualty.
- **What this deliberately does *not* do.** It does not make an array **a parameter or a return value** — a row is a `ptr`, exactly the value `&buf` produced last round, and it travels the same way. It does not let a **row be stored to** (`a[1] = 5` is refused, because a store to a row is as meaningless as a store to the array itself) or used as a **condition** (a row is a ptr, and a ptr is not a truth value). It does not let a chain **run past the innermost dimension** (`a[0][1]` on an `i32[3]` is refused: `too many subscripts for 'a': it has 1 dimension`). It does not add a **pointer type that carries a stride**, a **`sizeof`**, or a way to ask an array for its length in an expression — so an `i64[N][M]`'s row still cannot be handed to a `ptr` parameter with a wrong stride; it is refused or used as a value, as before. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.31.sh` asserts 300 pre-existing rows before it writes 303.

## v0.23.30-dev — an array has an address: `&buf` is a `ptr`

- **Where this came from.** The user was offered four candidate rounds at once — a struct array field, taking the address of a whole array, multi-dimensional arrays, and DWARF `.debug_info` — and answered *"这4项一起做"*. The roadmap's first rule is that a version is **one coherent theme**, so the four were split into three versions, and this is the second of them. The roadmap had scheduled `&arr` **together with** `T[N][M]` in v0.23.30-dev, on the grounds that both are "an array is a thing with an address and a shape". Building it showed that they share no code at all: `&arr` is one branch in `Sema::typeOf` over an address that is already being computed, while `T[N][M]` is a recursive length carried through the parser (several `[N]` pairs), through sema (a length vector) and through codegen (nested scaling). Two changes with no line in common are two versions, so `T[N][M]` moves to **v0.23.31-dev** and the debug-info slice to **v0.23.32-dev**.
- **What was missing, in one sentence.** `&` got past its lvalue gate and then had exactly one branch: the operand had to be a struct, or it threw `'&' is only defined for a struct lvalue, not …`. An array was therefore the one thing in the language a function could not be handed — unless it lived at file scope, which is why every array a function touches in the shipped corpus is a global.
- **The interesting part: the address was already there.** A local `T[N]`'s `Binding.ty` *is* `Ty::Ptr` — the array has been decayed at declaration — and `gen(Var)` already emits `ADD Xd, SP, #slot*8` for it, which is what "an array name decays to its address in an expression" has always meant in bytes. A global `T[N]`'s `typeOf` answers `Ty::Ptr` too and `emitGlobalAddress` materializes it. So this round has **no parser change, no new instruction and no new encoding**: nothing had to learn to compute an address that was not already being computed. What was missing is only the rule that lets `&` ask for it.
- **So "is this an array?" is a question about the length, not the type.** Because a named array is decayed, an `i32[4]` and a `ptr` are the *same type* — `Ty::Ptr` — and no amount of looking at `Binding.ty` can tell them apart. `Sema::arrayOperandOf()` therefore answers by **length**, in three arms: a local (`b->len`), a file-scope array (`arrayGlobals` + `arrayElemTypeOf`/`arrayLengthOf`), and a struct's array field (`arrayFieldOf()`, the v0.23.29-dev free function, whose `StructField::len` is the same "has a length" test in a third place).
- **One new rule, and it is the honest one.** `p[i]` on a `ptr` has always been `*(p + i*4)`, and Aster has no pointer type that carries a stride — so handing over the address of an `i64[4]` would be silently lying about the distance between elements. The gate is `if (tySize(aelem) != 4u) throw …`, and the diagnostic names the element type and says why: `'&' on an array needs a 4-byte element type: this array's elements are i64, and a ptr indexes at 4 bytes`. That admits `i32[N]`, `u32[N]`, `bool[N]` (a 4-byte 0/1 slot an element) and an `S[N]` whose `sizeof(S)` is 4, and refuses `i64`, `u8`, `u16`, `ptr` and a 12-byte struct. Refusing is better than scaling wrongly, and the alternative — a fatter pointer — is a type-system change, not a one-line gate.
- **`&arr` answers a plain `ptr`, not a `ptr<T>`.** The address of an array is the address of its first element, and `ptr` is the type that can be indexed, stored and passed. A `ptr<S>` would also have brought struct-field syntax (`p.f`) to something whose fields are elements, which is not a thing the language has. The struct branch below it is untouched and still answers `ptr<S>`.
- **Coverage: `tests/array-address-checks.sh` [9/9], registered in `ci.sh` after `struct-array-field-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — `arrayOperandOf`'s definition and its three arms, the `if(arrayOperandOf(*e.a,aelem,alen))` call, the `tySize(aelem)!=4u` gate and its message, plus the two pre-existing `&` rules pinned again so a round that rewrites the `AddrOf` arm cannot quietly drop them; (3) **12 behavioural cases under qemu** — a local read through a reference, a store through one that the caller must see, a global, a `bool[3]`, a `u32[4]`, a 4-byte struct element, `&s.cells` behind a `ptr<S>`, the address kept in a variable and indexed at a computed offset, two arrays proving two slots do not alias, a reference handed to a second callee, and `&buf == buf` (the address equals the decayed name, which is the round's whole premise); (4) **3 gcc-differential pairs** — the three shapes, the field shapes, and `examples/array_address.ast` against its C twin `tests/array-address-twin.c`, both exiting **63**; (5) **14 rejections** — the 4-byte gate in all three shapes and for five element types, `&buf` into an `i32` parameter, and six rules that must **not** have moved (`&x` on a scalar, a ptr, a bool, a scalar field, a call result, and `&a[0]`); (6) an **18-row coverage map**; (7) a **7-mutant layer**; (8) **288/288 pre-existing baseline rows byte-identical, 3 new**; (9) the example's exit status.
- **Two mutants are worth naming.** **m2** makes the local arm answer the *decayed* type (`b->ty`, 8 bytes) instead of the element type — which is the mistake the round's central insight exists to prevent, and which shows up as a refusal of a perfectly ordinary `i32[4]`: it is a `must_not_compile`, because a mutant that cannot compile is a refusal and not a red battery. **m7** drops the `*8` from the frame address, so `&a` names the wrong place for every array past slot 0 — the exact shape of the v0.22.50-dev frame-base bug, with the same kind of invisibility (an array in slot 0 is unaffected), which is why its witness declares a `pad` local first and reads 7.
- **What this deliberately does *not* do.** It does not make an array **a parameter or a return value** — `&arr` hands the address over, and the callee still sees a `ptr`. It does not add a **pointer type that carries a stride**, so an array whose element is not 4 bytes wide still cannot be handed over at all (that is the gate above, not a bug). It does not let **`&a[0]`** through — an element is an lvalue but `&` is still defined for a struct element alone, so `&a[0]` on an `i32` array is refused exactly as it was. It does not add **multi-dimensional arrays** (`T[N][M]`, now v0.23.31-dev), **`sizeof`**, or a way to ask an array for its length in an expression. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.30.sh` asserts 297 pre-existing rows before it writes 300.

## v0.23.29-dev — a struct field may be an array: `xs: i32[4]`

- **Where this came from.** The user asked for four candidate rounds at once — a struct array field, taking the address of an array, multi-dimensional arrays, and DWARF `.debug_info` — and answered *"这4项一起做"*. The roadmap's first rule is that a version is **one coherent topic**, so the four are not one release: the three language features are this round and the next one (v0.23.30-dev: the address of a whole array, and `T[N][M]`), and the debug-info work is a toolchain round of its own after that (v0.23.31-dev). This round is the first of the three, and it is the one the previous round named as out of scope: v0.23.28-dev ended with *"a struct field is still not an array"*.
- **What was missing, in one sentence each.** `structDeclaration()` parsed `field: T` and stopped, so `nums: i32[4]` was a syntax error (`expected ',' or '}'`). The field type had nowhere to keep a length, so even parsing it would not have made it addressable. `postfix()` ran a `.` loop and then a `[` loop, two separate passes, so `s.pts[1].a` — a bracket *between* two dots — could not be built at all. And a struct's size was the sum of `tySize(field)` over its fields, with nothing to multiply by.
- **The data model is one field: `StructField::len`.** `layoutStruct()` lays an array field out at `sizeof(element) * len` bytes and records the offset; every later read, store and address computation reads `len` back from the field it named. A length is bounded to **1..1000**, the same range a local array takes, and it is checked where it is parsed (`array field length must be between 1 and 1000`). Named arrays and array fields stay two different paths on purpose: a named `Index` carries the array's name in `e.name` and its index in `e.a`, while a field `Index` carries the `Field` in `e.a`, the index in `e.b` and an empty `name` — so `arrayFieldOf()` can tell them apart without a new node kind.
- **Brackets and dots are one loop now.** `postfix()` interleaves them — `while (cur().k == TK::Dot || cur().k == TK::LBracket)` — which is what makes `s.pts[1].a`, `s.xs[i].f = v` and `&s.pts[1]` parse. The old two-loop shape could only ever have produced a dot chain followed by a bracket chain, and the first thing every real user of an array field writes is a bracket *followed by* a dot.
- **One new address emitter, and it is made of two that already existed.** `emitElemAddrField()` is `emitStructAddr()` (the field's base, whether the struct is a local, a global or behind a pointer) composed with `emitElemIndex()` (the index scaled by `elemShiftOf`, a shift for a power of two and `UMADDL` otherwise — v0.23.28-dev's rule, reused unchanged). So a 12-byte struct element inside a struct is scaled by a multiply for the same reason a 12-byte element of a named array is, and there is no second copy of that arithmetic to disagree.
- **Bounds checking split into two overloads by what it knows.** A named array is checked by *name* (the compiler looks the binding up); a field is checked by *length*, because the length is right there on the `StructField` and there is no binding to look up. `checkArrayBounds(uint32_t length, …)` and `emitBoundsCheck` acquired length forms next to the name forms they already had.
- **A struct that contains an array field cannot be built by a literal — and that is a rule, not a gap.** `S { … }` fills each field from one value, and an array field needs `N` of them; the language has no aggregate-of-repeated-values syntax, so the honest answer is to refuse at both scopes (`struct 'B' contains an array field and cannot be initialized by a literal`) and give the user the shape that does work: **declare without an initializer and write the elements**. `structHasArrayField()` is recursive, so a struct *containing* a struct with an array field is refused too. A struct local that has no initializer is now zero-filled — which is new in its own right, since until now every `let` had to have one.
- **The zero-fill was wrong the first time, and wrong in a way only a `ptr` field could see.** An uninitialized struct local emitted `STR X0, [SP, #imm]` where it meant `STR XZR, [SP, #imm]`: the zero-fill encoding had no `Rt` at all, and `Rt == 0` is `x0`, not XZR (`31`). Every uninitialized struct local was therefore filled with whatever `x0` happened to hold. The shipped example had survived this only by luck — the statement before it left `x0` at zero. The `ptr field element` battery case, which writes an address into `b.ptrs[1]` and then reads `b.ptrs[0]`, was the first witness that could see it; the encoding is now `0xf90003e0u | 31u | ((slot + i) << 10)` and a source guard pins the `31u`.
- **Two other defects surfaced on the way, both from the no-initializer shape.** `emitStructAddr()`'s `Index` arm threw `cannot take the address of this expression` for any non-struct element, which is a *Sema* rule about `&` that had been copied into codegen — it blocked the ordinary store path `b.ptrs[1] = &anchor`, not just `&b.ptrs[1]`. The throw is gone; the `AddrOf` rule in Sema still owns that boundary. And `Sema::checkStmt()`'s non-array `Let` branch dereferenced `*s.expr` unconditionally, so `let b: Buffers;` — legal now — segfaulted inside `typeOf()`; the branch begins with `if (!s.expr) { …; return; }`.
- **Coverage: `tests/struct-array-field-checks.sh` [9/9], registered in `ci.sh` after `relro-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — `StructField::len`, the 1..1000 message, `arrayFieldOf`, `emitElemAddrField`, `structHasArrayField` and the literal refusals, the interleaved `Dot || LBracket` loop, both `checkArrayBounds`/`emitBoundsCheck` length overloads, and the `31u` in the zero-fill encoding; (3) **8 behavioural cases under qemu** — `i32` (local and global), `bool` (as a condition), `ptr` (null fill, then an address), a 12-byte `struct` element, `&b.pts[1]` → `ptr<V3>` with a deref, an element written in both scopes, and a **whole struct element copied** into a struct variable; (4) **2 gcc-differential pairs**, one covering every element type in both scopes and one being `examples/struct_array_field.ast` against `tests/struct-array-field-twin.c` (both exit **63**); (5) **10 rejections** — indexing a scalar, struct or bool field, `s.x[0].y`, a constant out-of-bounds index, both literal initializers, both length bounds, and a struct element read into an `i32`; (6) a **14-row coverage map**; (7) a **6-mutant layer**; (8) **288/288 pre-existing baseline rows byte-identical**; (9) the example's exit status.
- **Three mutants had to be re-aimed, and each one is a lesson about what a witness can see.** **m4** (dropping the field length so the element stride collapses) had to become a `must_not_compile` — with the length gone the source no longer builds, which is a refusal, not a red battery. **m5** (scaling every element by 4 instead of by `sizeof(element)`) was first witnessed by reading back the element it had just written, which is exactly the one read that cannot see a wrong stride; the witness now writes `pts[1].a` and reads `pts[0].b`, a different element, where the wrong scale lands on a zero. **m6** (storing `x0` instead of XZR) is the bug above, re-created deliberately; the source guard on `31u` makes the obvious `sed` useless, so the mutant rewrites the encoding whole and the witness is the `ptr` case.
- **What this deliberately does *not* do.** It does not let a struct field be **a nested array** (`xs: i32[4][4]` — that is multi-dimensional arrays, the next language round). It does not let an array field be **initialized by a literal**, or a **whole array field be assigned** (`b.nums = …`). It does not let an array field be **a parameter or a return value**, or a struct containing one be **passed to C** as an aggregate — a struct with an array field is still copied by value under AAPCS64, but only Aster programs declare one. It does not add a **`sizeof`** or a way to ask a struct for its size. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.29.sh` asserts 294 pre-existing rows before it writes 297.

## v0.23.28-dev — an array's element type is the type written before the `[N]`

- **Where this came from.** The user asked what the basic types are and whether anything still needs filling in: *"现在编译器基本类型有哪些，需要扩充完善没？"* The honest answer came in two halves. The **types themselves are complete** — `i32` `u32` `i64` `u8` `u16` `ptr` `bool` and a struct, each with a size, an alignment and a set of rules — so the answer to "do the types need扩充" is no. What was incomplete is what a type means **inside an array**: `T[N]` was only ever `T = an integer`. Offered as three holes and one rule, with the lowest-risk item first, the user picked it: *"补齐数组元素类型（推荐）"*.
- **Hole (1): a local array's element type was gated on being an integer.** `letStatement()` opened the `[N]` suffix only when the type was one of the integer kinds, so a local `bool[4]`, `Point[4]` or `ptr[4]` was not a declaration Aster could parse at all — and a local `ptr[4]` carried a refusal of its own ("local pointer arrays are not supported"). The gate is gone: the element type is whatever stands before the `[`, and every later read, store and address computation reads it back from there.
- **Hole (2): neither of the two closed global branches looked for a `[`.** `globalDeclaration()` has three branches — Bool, Struct, and the scalar one — and only the third parsed a length. `let flags: bool[4] = true;` and `let pts: Point[4] = Point { … };` were syntax errors while `let xs: i32[4] = 0;` two dozen lines below them was fine. Both branches now parse `[N]` with the same 1..1048576 check, and `layoutObject()` repeats a struct's constant image once per element, which is what "every element is a copy" means in bytes.
- **Hole (3): the type checker answered `i32` for every subscript, whatever the element was.** `Sema::typeOf(Expr::Index)` was a hardcoded `Ty::I32`, while codegen loaded and stored at the element's real width — so the two halves of the compiler disagreed, and the disagreement was visible from the language: `let q: Point = a[1];` was a type error against itself. `Sema::Binding` carries the element type next to the length, `arrayElemTypeOf()` reads it back, and `typeOf(Index)` answers it.
- **The one rule underneath all three: a struct element is scaled by a multiply, not by a shift.** A struct's size is a multiple of its alignment and need not be a power of two — `{ i32, i32, i32 }` is 12 — so the old `tyShift`, which answered 2 for every type it did not name, could not scale a struct element at all. `elemShiftOf()` answers the log2 when the size is a power of two and **-1** when it is not, and `emitElemIndex()` falls back to `UMADDL X16, Wsize, Windex, X16`. For every scalar the two agree, which is why no pre-existing element address moves.
- **The fallback's first spelling was wrong, and it was wrong in the one way AArch64 punishes quietly.** The natural way to widen the index is `ADD Xt, XZR, Widx, UXTW #0` — but in the *extended* add `Rn == 31` is the **stack pointer**, not XZR, so every struct array read added SP and walked off the frame (a 12-byte element's read segfaulted before it was fixed). `UMADDL` reads both operands as the 32-bit values they are and needs no zero-extension of its own. The trap is recorded in a comment next to the emit, and a source guard asserts the comment is still there.
- **One address, not four.** Every path that reaches an element — a read, a store, a field of one, `&a[i]` — called its own copy of "materialize the base, scale the index, bounds-check". `emitElemAddr()` is now the single place that does it, over three bases (a local `T[N]` at its frame slot, a fixed-size global by `ADRP`+`ADD`, and a `ptr` local at the one `i32` stride it has always used). They cannot disagree about the base, the scale or the bounds check any more — which is the actual reason hole (3) was reachable.
- **`a[i].f = v` needed a dispatch of its own.** The token that distinguishes it from `a[i] = v` is the one *after* the closing bracket, and the subscript is an arbitrary expression that may contain another bracket (`p[i[0]].x`), so `indexedThenField()` matches brackets by depth before it decides. `isLValue` now admits an element, so `&a[i]` and a whole-element copy are addressable, and `emitStructAddr` reaches an element when — and only when — the element really is a struct.
- **The boundaries are the element's own rules, not the array's.** A bool element takes `true`/`false` or the 0/1 constant and nothing else (a new `boolArrayValue` reads the literal no integer folder can); a ptr element takes the null constant or another address; an integer element refuses both; a struct has no register form, so a whole element is still not a value. A **struct field is still not an array** (`array fields are not supported`), a ptr *local* still indexes at the `i32` stride rather than becoming an array of pointers, and the two length limits are unchanged.
- **No program that compiled before changes by a byte.** Every shipped example that indexes an array declares it with an integer element type, and `elemShiftOf` agrees with the old `tyShift` for every scalar — so the change is argued before it is measured, and then measured: **288 of 288 pre-existing rows reproduce byte for byte**, the three new rows are `examples/array_elem_types.ast`'s three output modes, and `tests/rebuild-baseline-v0.23.28.sh` refuses to write the baseline unless both hold (291 → 294 lines).
- **Coverage: `tests/array-elem-types-checks.sh` [9/9], registered in `ci.sh` after `precedence-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — the local extension and its missing gate, `Binding.elem` and `arrayElemTypeOf`, all three global `[N]` parsers counted at 3, the layout repetition, `elemShiftOf`'s -1 and the absence of the old `tyShift`, `emitElemIndex`/`emitElemAddr`, the `UMADDL` encoding, the XZR/SP comment, `isLValue`, `emitStructAddr`'s element arm, the condition walker's third form, `indexedThenField` and its dispatch, `boolArrayValue`, both `initializerFits` bool arms and the ptr address fill; (3) **24 behavioural cases under qemu** — bool/ptr/struct elements in both scopes, an 8-byte struct, a 12-byte one, a nested subscript in a field target, `&a[i]`, a whole-element copy and a whole-element parameter, plus the four widths that already worked (`i64` `u8` `u16` `i32`) and the ptr-local stride that must not become one; (4) **6 gcc-differential pairs**, including the example against `tests/array-elem-types-example-twin.c` (both exit 127); (5) **28 rejections**; (6) a **30-row coverage map**; (7) a **15-mutant layer**; (8) **288/288 of the A/B baseline**; (9) the example's exit status.
- **Two mutants earned their shape the hard way.** **m2** (a 12-byte element scaled by 1) was first pinned to `t[2].a = 5; return t[0].a` and survived: at one byte per element index 2 lands *two bytes into* `t[0].a`, and the only byte a process exit status carries is the low one — so the store was invisible. The witness moved to index 4, whose wrong address is `t[0].b`'s first byte (5, against the real 0). **m6** (an element is not an lvalue) was first pinned to `a[i].f = v` and survived too: `isLValue` is what `&` asks, and the field store runs through a different gate — so the witness is `&a[i]`, refused one layer above m7's codegen twin.
- **Eleven resident suites were updated on the record, not quietly broken.** `condition-checks.sh` pinned `genBool`'s two delegations and now pins three (an element is a condition); `for-loop-checks.sh` and `local-array-checks.sh` counted three `ADD Xd, SP, #slot*8` frame bases and now count four, the fourth being the shared element-address emitter; `precedence-checks.sh` counted two copies of the local array range message and now counts three, because sema's array branch answers the element type and a bool array carries the check too; `runtime-bounds-checks.sh` pinned the read path's `emitBoundsCheck(e.name,*e.a,r)` and now pins the two calls inside `emitElemAddr`; `sema-checks.sh` pinned `Binding` and now pins the field it gained; and `pointer-index-checks.sh` pinned the blanket refusal of a ptr store through `p[i]`, which has narrowed into the element-type rule (`p[0]` on a ptr still names an `i32`) — the refusal is unchanged, the message is specific now. The full CI run then surfaced four more of
  the same kind, where a guard's *subject* became legal or a site became shared: `local-array-checks.sh`
  refused `let p: ptr[2] = 0;` — legal now — and refuses `a[0] = true` on a local `i32[2]` instead;
  `wide-int-checks.sh` pinned `tyShift` and pins `elemShiftOf` now (the same numbers for every scalar,
  **-1** for a size that is not a power of two); `wide-int-literal-checks.sh` counted three index SXTW
  leaves and nine sites and counts one shared leaf — caught three times over, 54/57/58 — and seven
  sites, with `slotElemTypes` written in three places, `M6a`/`M6b` merged into `M6`, and `M11` re-aimed
  from the ptr leaf to the element's **load width** (81/82/87); `condition-checks.sh` refuses
  `array init = true` as a *type* mismatch rather than a non-constant initializer, and re-aims mutants
  **m4** and **m6** because both rules gained a twin this round (m4: the fold chokepoint is defence in
  depth now, so it withdraws the 0/1 constant a bool slot accepts; m6: the global gate and its
  `initializerFits` twin).
- **What this deliberately does *not* do.** It does not allow a **struct field to be an array** (`P.f[4]` is still refused — that is a different feature with its own layout questions). It does not give a **`ptr` local an element type** — `p[i]` still means `*(p + i*4)`, because making a pointer's stride depend on a declared type is a language-design question, not a gap. It does not let a **whole struct element be a value** (it has no register form; copy it field by field, or take `&a[i]`), or a **`ptr[N]` element be compared for ordering**, or an array be **a parameter or a return value** — unchanged. It does not add a **`sizeof`**, a **multi-dimensional array**, or **array assignment as a whole**. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.28.sh` asserts 291 pre-existing rows before it writes 294.

## v0.23.27-dev — four places Aster read an expression differently from C, closed

- **Where this came from.** The previous round was a document: `docs/language-reference.md`, written out of the source and then checked line by line against the binary. Its §9 recorded four divergences from C, found by *testing* and not by reading, and two of them were named as candidate rounds rather than design. The user's answer to the list was one line — *"好的，全部开始修"* — so all four closed in this round.
- **The four, and what each one was.** (1) **`&&` and `||` shared one precedence level**: one loop collected both, so `a || b && c` was read `(a || b) && c` — a different answer, silently. (2) **`-` `!` `~` `*` took a `primary()` operand**, so `-s.v` parsed as `(-s).v` and `*s.p` as `(*s).p`; in practice that made all four *rejected* whenever the operand was a struct, since `(-s)` is one. (3) **`a < b == c` was rejected** by the anti-chaining check, although the comment directly above `relational()` had always promised `(a < b) == c` — a comment/implementation mismatch, not a decision. (4) **A local `let` skipped the `initializerFits` range check a global `let` has always applied**, so `let b: u8 = 300;` stored 44 inside a function while the same line at file scope was an error.
- **(1) and (2) are grammar, and both are one new level.** `logicalAnd()` now collects `&&` over `equality()` and `logical()` collects `||` over that, so `&&` is the tighter one, as in C and as `docs/language-spec.md` had been claiming for releases. A new `unary()` level sits between `postfix()` and the multiplicative level and holds all five prefix operators — `&` moved onto it from `postfix()`, where it had been the odd one out and already behaved correctly. Both dereference-assignment targets (`*p = …`, `*p += …`) parse their target at `unary()` depth, so `*p.f = v` now means what C means.
- **(3) is a one-predicate narrowing that makes the comment true.** `isComparisonOp` split into `isRelationalOp` (`< <= > >=`) and `isEqualityOp` (`== !=`); each level now refuses a chain *within itself* and says nothing about the other. `a < b < c` and `a == b == c` are still refused — both levels are non-associating, so `(a < b) < c` would compare a Bool against an integer — while `a < b == c` reads `(a < b) == c` and `a == b < c` reads `a == (b < c)`.
- **(4) is the only one that needed a decision, and the decision is narrow.** A local `let` now runs `initializerFits` — for a scalar *and* for an array's element initializer — in sema and again in codegen, with the same message in both passes. **Only a constant initializer is checked**: narrowing a *value* (`let b: i32 = <an i64>;`, `let b: u8 = <an i32>;`) is still accepted, as it has always been, because that is a conversion the language offers rather than a constant that does not fit. `let b: u8 = 300;` is an error now; `let b: u8 = <an i32 holding 200>;` is not.
- **No program that compiled before changes by a byte, and the round carries no codegen at all.** Every one of the four is a parser or type rule, so the evidence is the A/B baseline: **288 of 288 pre-existing rows reproduce byte for byte**, and the only new rows are `examples/precedence.ast`'s three output modes (291 total). The zero-impact claim was also argued before it was measured — no shipped example mixes `&&` with `||`, none writes `*x.y` or `-x.y`, `a < b == c` did not compile at all, and none of the 411 `let` declarations in `examples/` and `tests/` initializes a narrow local out of range.
- **Coverage: `tests/precedence-checks.sh` [9/9], registered in `ci.sh` after `pointer-index-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — `logicalAnd()` exists and loops `&&`, `logical()` loops `||` over it, the old one-operator loop is gone from the source, `unary()` exists and all five prefixes take a `unary()` operand, `product()` starts there, both dereference-assignment targets parse there, `isRelationalOp`/`isEqualityOp` exist and `isComparisonOp` does not, and all four range checks plus both of their messages are counted (each message must appear twice, once per pass); (3) **33 behavioural cases under qemu**; (4) **5 gcc-differential pairs**, including `examples/precedence.ast` against its C twin `tests/precedence-example-twin.c` (both return 127); (5) **16 rejections** — six comparison chains, seven out-of-range locals, and three type rules the new `unary()` depth does not loosen (`-b` on a bool, `!` on an i32, `&` on an i32); (6) a **33-row coverage map** naming which rule each case is there for; (7) a **12-mutant layer**; (8) **288/288 of the A/B baseline**; (9) the example's exit status.
- **Three mutants earned their shape the hard way, and each one taught something about what "covered" means.** **m2** (the two levels swapped) was first pinned to a row whose answer the *grouping* decides — and the mutant still gave the right answer, because `&&` and `||` agree on that row under both groupings. It needed a row where the swapped *nodes* disagree as well: `T && F || F`, false under `(T && F) || F` and true under `T && (F || F)`. **m7** (equality() stops refusing a chain) showed that some rules are *diagnostics*, not gates: withdrawing it does not admit `a == b == c`, it just moves the failure one token later to "expected ')'", so what the mutant loses is the specific message — and that is what the rejection-matrix row is there to notice. **m8/m10** withdraw the range check from *one* pass only and must still be refused by the other, which is what proves the codegen twin is a live gate rather than dead code copied from sema; m9/m11 withdraw both and must be accepted.
- **What this deliberately does *not* do.** It does not accept a comparison **chain within one level** (`a < b < c` is still an error, and so is `a == b == c` — write `a < b && b < c`). It does not make a narrow local's **value narrowing** an error (only an out-of-range *constant* is). It does not add a `null` keyword, change `?:`, or touch the comparison fast path's codegen. And it does not re-record the byte baseline: `tests/rebuild-baseline-v0.23.27.sh` asserts 288 pre-existing rows before it writes 291.

## v0.23.26-dev (docs) — `docs/language-reference.md`

- **Where this came from.** The user asked for it in one line: *"现在编译器语法、关键字、保留字等编译器内容给我"*. The project had `docs/language-spec.md`, which argues feature by feature and explains *why*; it had no lookup table for *what*. The two are different documents and only one of them existed.
- **Nothing in the compiler changed.** No source edit, no test, no baseline row. The round is a document, and the version string stays `0.23.26-dev` because the behaviour it describes is v0.23.26-dev's.
- **Written from the source, not from memory.** The 21 reserved words come from the keyword chain in `Lexer::run()`; the operator set from its `switch`; precedence from the `primary()` → `postfix()` → `product()` → … → `expr()` ladder; the quotas from the literal limits scattered through `Parser`.
- **Every rule was then run against the binary.** All 21 keywords were tested one at a time as `let <kw>: i32 = 1;` and all 21 are rejected. Precedence was checked by execution (`1 + 2 * 3` = 7, `1 << 3 + 1` = 16, `a + b << c` = 12). Rejections quote the compiler's own message, copied from the output rather than paraphrased.
- **The four divergences from C in §9 were found by testing, not by reading.** (1) `&&` and `||` share one precedence level — `1==1 || 1==1 && 1==2` evaluates to false, where C would say true. (2) `-` `!` `~` `*` take a `primary()` operand, not a `postfix()` one, so `-s.v` reads as `(-s).v` and is rejected for a struct; `&` is the exception and takes a `postfix()`. (3) `a < b == c` is rejected by the anti-chaining check even though the comment above `relational()` says it parses as `(a < b) == c` — a comment/implementation mismatch. (4) A local `let` skips the `initializerFits` range check a global applies, so `let b: u8 = 300;` truncates locally and is rejected globally.
- **(3) and (4) are candidate rounds, not documented intent.** (3) is a one-line fix if the intent in the comment is the intent; (4) needs a decision about whether narrowing a local is a warning, an error, or allowed. Both are recorded in the reference rather than quietly fixed, because fixing either changes what existing programs compile.

## v0.23.26-dev — a pointer can finally be tested: the null constant and `==`/`!=` for `ptr`

- **Where this came from.** The user asked the question directly after the conditions round: *"null和非null可以判断吗"*. The honest answer was no, and in three ways at once — which is what made it a worthwhile round rather than a one-line patch.
- **The gap had three halves, and all three had to close together.** (1) **`==` was refused for a `ptr`**: three copies of `pointer comparison is not supported yet` (sema's `typeOf`, and codegen's `genBool` and `emitCondition`). (2) **There was no null to compare against**: `let p: ptr = 0;`, `f(0)` and `return 0;` from a `-> ptr` function were all type errors. (3) The conditions round had just refused `if (p)` on purpose, so truthiness was not the way out either. A round that fixed only the comparison would have shipped `p == 0` with no way to produce a null except a zero global in `.bss`.
- **The feature is one idea: the literal `0` in a pointer context is null.** `isNullConstant` — `Num`, not a bool literal, value 0 — is admitted by four gates (a local, an assignment, an argument, a return) in both passes, plus the two general assignment rules (`tyAssignable` on the value lattice and sema's `ptrToAssignable`, which gained the `Expr` it needed to tell `0` from any other integer). `==`/`!=` then accept a ptr against another ptr or against `0`, in either operand order.
- **The bool-literal trap is the reason the predicate looks the way it does.** `false` is a `Num` whose value is also `0`, so a predicate written as `e.n==0` would let a bool be an address. `isNullConstant` tests `boolLit` for exactly that, and mutant m3 (deleting the test) must make `let p: ptr = false;` compile — the mutation exists to prove the refusal is live.
- **No new codegen.** `tyIs64(Ty)` already returned true for `Ty::Ptr`, so the comparison path's existing width rule (`wide = tyIs64(ta)||tyIs64(tb)`) was already choosing `CMP Xn, Xm` — confirmed in the disassembly before a line of type rule was changed, which is why the round carries no encoding risk and why the byte baseline holds by construction.
- **Two boundaries are deliberate.** **Ordering two addresses stays rejected** — which of two unrelated objects "came first" is not a question the language answers — and **`if (p)` stays rejected**, keeping v0.23.25-dev's rule that a ptr is an address, not a truth value. Only the literal `0` crosses the integer/ptr line: `p == 1`, `p == -1`, `p == x` (an i32 variable), `let p: ptr = 1` and `let p: ptr = false` are all still errors.
- **Coverage: `tests/null-ptr-checks.sh` [9/9], registered in `ci.sh` after `condition-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — the predicate, `tyAssignable`, `ptrToAssignable`'s new signature and all 4 of its sites, the eight gates, both new messages (the ordering one counted at 3: sema plus both codegen twins), and an assertion that the old blanket refusal is gone from the source; (3) **19 behavioural cases under qemu** — the constant in every position it may appear, both equality directions (`p == 0` and `0 == p`), a comparison stored as a bool and composed with `&&`/`!`, the search shape (hit and miss), a pointer read out of memory with `load_ptr`, `ptr<S>` null and non-null, a loop driven by `p != 0`, a global null and an array name's address; (4) **5 gcc-differential cases** — the search shape, two names for one object, null through a parameter and a return, a null test stored as a value, and the shipped example against its twin; (5) **26 rejections**; (6) a 22-row coverage map; (7) an **8-mutant layer**; (8) **288/288 of the A/B baseline reproduces** — 285 pre-existing rows byte-identical; (9) the shipped example's exit status.
- **Two of the mutants earned their shape the hard way.** m2 was first aimed at `genBool`, but a condition runs through `emitCondition` (whose operand is named `c`), so `if (p == 0)` compiled unchanged — the mutant was split into m2 (conditions) and m2c (a comparison used as a *bool value*), proving both twins are live. m4 — allowing `p < q` — cannot be produced by damaging one pass, because the other still refuses: the round's rule lives in sema *and* in codegen, and the mutant records that both halves must be withdrawn, which is the point of having two.
- **Three test cases were my own mistakes, not the compiler's.** `0 == p` was written as a rejection when it is the same test as `p == 0` (it moved to the behavioural battery). `0 + p` was written as a rejection when pointer arithmetic has always been legal (replaced by a struct-against-0 case). And the mutation that drops the null-constant guard had `if(true)` where it needed `if(false)` — the guard reads `if (!null) throw`, so dropping it means making the condition unreachable. Each was found by the suite refusing to pass on a premise that was false.
- **One resident suite was updated on the record.** `sema-checks.sh` pinned `if (a > 0)` producing `pointer comparison is not supported yet`; that message no longer exists, having narrowed into two answers (ordering, and an integer that is not 0). The case now asserts the ordering message and a second case asserts the integer one — the boundary the old blanket refusal covered is still covered, just named precisely.
- **Byte-level: 285 of 285 pre-existing outputs reproduce byte for byte** — asserted by `struct-checks.sh` [4/8] — and the 3 new rows are `examples/null_ptr.ast`'s three output modes. `tests/rebuild-baseline-v0.23.26.sh` refuses to write the baseline unless every pre-existing row reproduces.
- **What this deliberately does *not* do.** It does not add a **`null` keyword** (the literal `0` is the spelling, as in C, and a keyword would be a second way to say the same thing). It does not make a **`ptr` truthy** — `if (p)` is still refused. It does not define **ordering** for addresses, or a ptr's **arithmetic** relationship to any integer but the offset it already had. It does not let a **non-zero integer** become an address, nor a **`bool`**, nor a **`ptr` become an integer** — every one of those refusals is in the matrix.

## v0.23.25-dev — conditions speak truth: `true`/`false` literals and integer truthiness in `if`/`while`/`for`

- **Where this came from.** The user named the round directly: *"下一步完善if、while条件表达式bool类型true/false，0和非0"*. Aster's conditions accepted exactly one form — a comparison — so `if (x)` with `x: bool` was a compile error, and a `bool` value could only be manufactured by a comparison operator because **the language had no `bool` literal at all**: `Expr::Num` was born carrying an `i32` and nothing else.
- **The language surface is two halves of one idea.** (1) `true`/`false` become keywords and `primary()` builds a `Num` carrying a `boolLit` flag, so the literal's *type* is `Bool` while its stored value stays 0/1 — the two `typeOf` twins (sema and codegen) are the only places a literal's type is decided, and both now answer `Ty::Bool` for the flag. (2) The condition machine — `checkCondition` (sema) and `emitCondition` (codegen), already shared by `if`/`while`/`for` — accepts a comparison (the pre-existing `CMP`/branch fast path, untouched so the byte baseline holds by construction), a `bool` expression (measured against zero, exactly as a comparison's answer already was), or **any integer, 0 = false, non-zero = true**.
- **The width rule is the round's one real codegen subtlety.** An integer condition must be tested against zero *at its own width*: `i32`/`u8`/`u16`/`u32` use the comparison path's existing `CMP Wn,#0`, but an `i64` needs the new `CMP Xn,#0` (`cmpZeroX`) — a 32-bit compare of an `i64` holding a value past four billion reads as zero, which is precisely the bug a 32-bit-only zero test would ship. The mutation layer pins this with a case that must diverge (1 → 0).
- **The boundary is deliberate: `?:`, `&&`, `||` and `!` stay strictly `bool`.** Truthiness coercion lives in control-flow conditions and nowhere else, so `a && b` still means "both true", not "both non-zero", and `if (a && b)` works because the `&&` answers a `bool` that the condition accepts — two layers, one clean. `ptr` and struct conditions remain rejected; only integers and `bool` are truthy types.
- **Promoting the literal exposed four real gaps, all filled in the same round.** (1) `genBool` had never handled `Field` or `Cond`, so `if (s.b)` and `c ? a : b` died in codegen with "expected a bool expression" although sema had already typed them `bool` — a pre-existing defect the literal work made impossible to ignore; both now delegate to `gen(e, Ty::Bool)`. (2) Arithmetic silently accepted `bool` operands through the integer-widening paths (`1 + true`, `~true`, `-true`, `a[true]` all compiled); one `rejectBool` guard now sits at all fifteen operator sites (negation, the five binary arithmetics, three shifts, four bitwise ops, bitwise not) and array indexing answers "cannot use a bool value in an array index". (3) `constantInteger` folded `true` to `1`, which let `let x: i32 = true` and `a[true]` compile; a `bool` literal is no longer a constant integer. (4) Global and struct-field initializers had no type gate for the new literal — `let n: i32 = true;` and a `bool` into a non-`bool` field are now positioned errors naming both types.
- **Dead code was removed on sight, not shipped untestable.** An `isBoolConstant` branch for `boolLit` is unreachable by construction: the function is consulted only when the actual type is *not* `Bool`, and a `boolLit`'s type always is. The draft was withdrawn rather than left as a branch no test can reach.
- **Coverage: `tests/condition-checks.sh` [9/9], registered in `ci.sh` after `comment-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** — the new tokens, the lexer mapping, the `boolLit` flag, both `typeOf` twins, the `constantInteger` guard, both new `genBool` forms, `cmpZeroX`, the integer condition path, the new diagnostic message (both copies), all 16 `rejectBool` sites, and both initializer gates; (3) **21 behavioural cases under qemu** — every literal branch shape, `i32`/`i64`/`u8`/`u16`/`u32` truthiness, `while(0)`, negative values, `while(true)` with an early return, a call as a condition, a `bool` struct field, `?:` arms, `&&`/`||`/`!`; (4) **4 gcc-differential cases** (wide zero, high-bit `u32`, literal branches, loop + `?:` conditions — exit statuses compared, no hand-computed expectations); (5) **31 rejections**; (6) a 17-row coverage map; (7) a **7-mutant layer** (drop integer conditions, narrow the 64-bit zero test, fold the literal into `constantInteger`, drop an operator's `rejectBool`, bypass the global gate, void the struct field's value — each must turn a battery red); (8) **285/285 of the A/B baseline reproduces** — 282 pre-existing rows byte-identical; (9) the shipped example's exit status.
- **Three resident suites were updated on the record, not quietly broken.** `bool-checks.sh` and `for-loop-checks.sh` each pinned the *old* rejection of a bare integer condition (`if (x)`, `for (…; i + 1; …)`) — assertions of the very restriction this round lifts. Both were inverted into acceptance checks, and their ptr-condition cases were rewritten to keep the "not a truthy type" boundary pinned. `struct-checks.sh`'s struct-condition rejection message was updated to the new wording. The old byte-hash assertions were never weakened: they passed with the round's compiler before any edit.
- **Byte-level: 282 of 282 pre-existing outputs reproduce byte for byte** — asserted by `struct-checks.sh` [4/8] with the round's compiler — and the 3 new rows are `examples/condition.ast`'s three output modes. A rebuild script (`tests/rebuild-baseline-v0.23.25.sh`) refuses to write the baseline unless every pre-existing row reproduces, so a silent re-recording is impossible.
- **What this deliberately does *not* do.** It does not make **`bool` a numeric type**: `bool` is not implicitly an `i32` anywhere (no `let x: i32 = true`), integers are not implicitly `bool` outside conditions, and the truthiness rule does not spread to `?:`/`&&`/`||`/`!` — those remain strictly typed, so `a || b` still requires both sides to be `bool`. It does not add a `bool`-typed `while`-else, `elif`/`elsif` keyword sugar, or a `truthy`/`falsy` intrinsic. It does not touch the comparison fast path's codegen, which is why the byte baseline holds.

## v0.23.24-dev — the missing half of function values: `op(x)`, a call through a `ptr` variable

- **Where this came from.** Taking a function's address has worked since the callback-table work: a function name in a value position *is* its address, and that `ptr` could be stored, passed as an argument and handed to C. What it could not do was be **called**. Every call site the compiler emitted branched through a relocated `BL`, and a `BLR` did not exist in the emitter — so the callback shape (`fn apply(op: ptr, x: i32) -> i32 { return op(x); }`, a table of operations, a dispatcher, a comparator) was one instruction away and unreachable. The roadmap's candidate queue named it explicitly: *"function-pointer calls (a language-design round of its own — taking a function's address shipped long ago, but Aster never emits a `BLR`, so it cannot call through one)."*
- **The language surface is one sentence: `fp(args)` where `fp` is a `ptr` variable — local, global, or parameter.** The parser needed **no change at all**: `primary()` has always produced `Call{name}` for `Ident(`, so the entire feature is dispatch in the three call sites that already exist. Codegen's `Call` case asks `functionArities` first (a function name in call position is still a **direct** call — the function always wins, exactly the rule by which a user function shadows an intrinsic) and, failing that, the new `indirectCallee()` asks whether the name is a `ptr` local (not an array) or a `ptr` global (not an array); only then does the call branch. `emitCallSeq` gained one parameter, `bool indirect=false`, and the direct path is byte-for-byte what it was.
- **There is no function type, so there is no signature — and that is the round's one real design decision.** *(Closed in v0.23.37-dev: a function pointer may now be declared `fn(P1,..,Pn) -> R`, its signature is checked and staged by, and the call answers its return type. A bare `ptr` keeps the rule below, unchanged.)* A `ptr` variable carries an address, not a signature, so no arity check, no parameter types, no return type beyond the fixed answer. The consequence for arguments: **every scalar argument rides at 64-bit width** (`at(i)` answers `Ty::I64` for an indirect call, whatever the expression's own type). One width serves both kinds of callee: one declaring `i32` reads the low half — exactly the bits a 32-bit stage would have put there — and one declaring `i64` reads a *properly extended* full register, because AAPCS64 leaves a sub-64-bit argument's upper half unspecified and `gen()` already extends each source type the right way (`SXTW` for an `i32`, free zero-extension for the unsigned widths through their load form, the pointer's own eight bytes). The call answers **`i32`**: a callee returning `i64` has its low half delivered, and a 64-bit consumer sign-extends it — the same contract a direct call's `i32` return has always had. The first cut of this rule staged only *over-wide literals* at 64 bits; that leaves an ABI hole the round's own probes found — an `i32` variable or a small negative literal into an `i64` parameter would ride with an unspecified upper half — so the rule is uniform, and the `call_var64`/`call_neg64` differential cases pin it (194=194, 47=47).
- **The callee's address lives in X9, and the window it needs is free.** `emitCalleeAddr` materializes it **after** the arguments are in their registers and **before** SP moves: X0–X7 hold the arguments, X8 is the hidden result pointer when there is one, and X9–X15 hold nothing live — every live temporary is parked in the frame and the staging's own temporaries have been released. The stack copies below touch only X16/X17, so X9 survives to the `BLR X9` (`0xd63f0000|(Rn<<5)`). No park/restore change, and therefore no risk to the direct path. The local case loads the slot (`LDR Xreg, [SP, #slot*8]`); the **global case must load what the global *holds***, not the global's own address — the first cut of this round shipped the `movX(reg,kGlobalBase)` form and segfaulted (branching into `.data`), caught by a smoke test before the suite existed and now pinned by mutation m6, which restores exactly that line and requires `call_global` to diverge.
- **The second half of the round is the static linker, and it was a reachability precondition, not an optimization.** `let fp: ptr = f;` at global scope failed to link with *"global address relocation references a function symbol 'f'"* — a restriction written for `.so` output, whose text cannot carry load-time relocations and whose function addresses therefore always travel through GOT slots. The restriction had never been visible because sema refused the *call* before the linker ever saw the program. Static images (ET_EXEC, static PIE) know function addresses at link time and `ADRP`/`ADD` is PC-relative, so `resolveRelocations` gained a `funcAddrDirect` parameter that `linkObjects` (and therefore `build-elf`/`build-pie`/`link-obj`/`link-pie`) passes as `true`; the `.so` path passes it as `false` and is untouched.
- **Sema's half of the contract is a rejection matrix, because a wrong callee is a branch to nowhere.** A non-`ptr` local (`i32`/`bool`/struct), a local or global *array*, an `i32` global, an undeclared name and a **struct argument** (a composite needs a signature to lay it out — register class, copy area, hidden result pointer — and a `ptr` variable has none) are each refused with a diagnostic that names the offending thing; a `bool` consumed from the result is refused by the existing assignment rule; and an **extern function's address** is refused explicitly ("its location is another object's business") rather than falling through to "unknown variable". The struct-argument refusal is a *diagnostic* layer, not the only guard — codegen's struct-as-value rule refuses the same program with a worse message — and mutation m8 pins exactly that: remove sema's line and the specific diagnostic must vanish (the program stays refused, with the worse message).
- **Coverage: `tests/indirect-call-checks.sh` [7/7], registered in `ci.sh` after `icon-text-demo-checks.sh`.** (1) a strict `-Werror` rebuild; (2) 16 source guards pinning `indirectCallee`, the `emitCallSeq(e,0,0,true)` dispatch, `emitCalleeAddr(9,e.name)`, the `BLR` encoding, the 64-bit staging line, the global load form, both sema messages, the extern diagnostic and the linker flag *including its call site*; (3) a probe that SKIPs cleanly without an AArch64 C compiler or a runner; (4) a **19-case differential battery**, every case an Aster source and a C twin compiled by `aarch64-linux-gnu-gcc -O2 -fwrapv` and run under qemu, exit statuses compared — never a hand-computed expectation: the five callee forms (local, reassignment, trampoline parameter, runtime-initialized global, and `load_ptr(&struct)` — the dlsym shape), argument forms (none, one, ten with the ninth/tenth on the stack, a wide literal and an `i32` variable into `i64` parameters, a small negative literal, a `ptr`, a `bool`, mixed widths, negatives), call forms (in a loop, nested as an argument, from a helper that calls through the pointer twice), and the precedence case where a function wins over a same-named `ptr` variable in call position; (4b) a shared-object structural check — the `.so` builds, contains a register branch, and its text carries **no** load-time relocation; (4c) the shipped example run against its C twin (`examples/indirect_call.ast` and `tests/indirect-call-example-twin.c` both exit 144 — the byte baseline records the example's build modes, this records that it still *runs* to the number its header claims); (5) the **10-rejection matrix** above; (6) a **coverage map** naming the ten contract regressions that must stay resident; (7) an **8-mutant layer** — dispatch dropped, `BLR` demoted to `BR`, callee not materialized, sema resolution dropped, 64-bit staging reverted to 32-bit, the global callee loading its own address, the linker's function-address permission withdrawn, and the sema struct-argument diagnostic removed.
- **Two mutation-layer corrections are on the record, because both were the layer doing its job.** m5 (staging reverted to 32-bit) initially pointed at `call_wide_literal` and **survived**: the probe's observable is the callee's `i64` result read at `i32` width, and addition is congruence-preserving mod 2^32, so the low half of the sum cannot see a truncated argument — a blind probe, not a weak mutant. The battery gained `call_wide_shift` (`a >> 32` — the answer *is* the argument's upper half, 232 vs 0) and m5 now diverges on it. m4's sed replacement (`if(const Binding* b=…)` → `if(false)`) also failed to build, because the block's body uses `b`; it now uses the C++17 if-init form (`if(const Binding* b=find(e.name);false)`), which keeps the declaration and skips the block.
- **Byte-level: 279 of 279 pre-existing outputs reproduce byte for byte** — asserted by `struct-checks.sh` [4/8] with the round's compiler — and 3 new rows record `examples/indirect_call.ast` across `build-so` / `build-elf` / `build-obj --pic`, taking the baseline from 279 to 282 lines with zero changes to the old 279. This holds *by construction*, not by re-measurement: the direct-call path is the `indirect=false` branch and is untouched, the `.so` path is untouched, the linker change only *permits* programs that were previously rejected, and no pre-existing example can contain an indirect call (it used to be a compile error).
- **The first full CI run failed one suite, and it was a count guard doing its job.** `wide-int-literal-checks.sh` [2/7] pins "total SXTW sites: expected 8 occurrences of `0x93407c00u`, found 9" — the round added a ninth: an indirect call's result is `i32` by contract, so a 64-bit consumer gets the same sign-extension the direct call's leaf has always given. That is a *leaf* widening itself from its own type, which is rule (2), not a post-hoc consumer widening — but the guard's comment said "eight leaf sites and nowhere else", and the letter of that claim was now false. The count is 9 with the reason recorded at the guard, and the mechanical re-evaluation of every other count guard in the tree found no second casualty. It is the third round in a row where a bulk-ish addition invalidated someone else's pin, which is why the re-evaluation is mechanical rather than remembered.
- **What this deliberately does *not* do.** It does not add a **function type** — `fn`-typed variables, typed parameters, signature checking — which is a larger language-design round and the thing that would make the 64-bit staging rule unnecessary. It does not support calling through a **computed** pointer: `tbl[0] = inc;` still meets the pre-existing "pointer indexing/assignment is not supported yet" limitation (recorded, not lifted — the memory-resident shape via `load_ptr(&struct)` works and is the documented route, exactly the dlsym shape). It does not deliver an `i64` result (the call answers `i32`; wrap the low half). And it does not touch the trampoline's *own* calling convention: `apply(op: ptr, x: i32)` is an ordinary direct call whose body contains the indirect one.

## v0.23.23-dev — the raw-memory width ladder is complete: `load_u16`/`store_u16` and `load_i64`/`store_i64`

- **Where this came from.** The round-4 difficulty audit ranked **narrow memory intrinsics** first, and for an honest reason: the byte pair (`load_u8`/`store_u8`, v0.22.6-dev) made raw memory reachable one byte at a time, and `load_ptr` (v0.22.9-dev's family) reads pointers — but the two widths real data actually arrives in, 16-bit and 64-bit, had no spelling. Reading an `i64` out of a buffer meant eight `load_u8`s, seven shifts and seven ors, and that assembly is **wrong in a way a self-comparison cannot see**: `<< 32` on an `i32` is a 32-bit shift whose hardware count wraps (`1 << 32` is `1`, measured this round: the isolated probe returns `(1<<32)%251 = 1`), so the high word comes back as the low word. In C the same read is one line. This is an "API-missing" difficulty rather than a deep one — the LDRH/STRH/LDR X/STR X *encodings* had existed since the stack-path work (`loadVar64`/`storeVar64`, the `u16` global and stack paths all emit them) — which is exactly why it survived: nothing was broken, four names simply did not exist.
- **The feature is four intrinsics in the established shape, dispatched at three sites each.** `checkCall` (sema), `callType` (codegen's type answer) and `gen` (the `Call` case) each gained a branch per intrinsic, every one behind the v0.23.21-dev shadow guard `&&!arities.count(e.name)` / `&&!functionArities.count(e.name)` — **the user's function wins, always**, now proven for eight intrinsic names. The contracts mirror the byte pair exactly: `load_u16(p) -> i32` zero-extends one halfword (0..65535, `LDRH Wa, [Xa]`); `store_u16(p, v) -> i32` writes `v & 0xFFFF` (`STRH Wv, [Xn]`) and answers the **original** `v` — the byte pair's documented contract, *not* C's assignment-expression value; `load_i64(p) -> i64` answers the full 64 bits (`LDR Xa, [Xa]`); `store_i64(p, v) -> i64` writes eight bytes (`STR Xv, [Xn]`) and answers the original `v`. `callType` answers `Ty::I64` for the two quadword names (the halfword pair shares the existing `i32` fallthrough, like the byte pair); the halfword and byte pairs need no `pointerReturnFunctions` registration because they answer integers, and `exprYieldsPtr` is untouched. No new encoding, no frame-layout change, no ABI change: the four edits are pure dispatch, which is why the A/B baseline holds by construction.
- **The one genuinely new rule: `store_i64` widens an `i32` by sign-extension.** `gen(*e.args[1], Ty::I64)` is what applies it — the same rule that stores an `i32` into an `i64` local (`Var`'s SXTW, `Num`'s `emitMov64`) — so `store_i64(p, -1)` lands eight `0xFF` bytes and reads back as `-1`. Without it the value is stored zero-extended (`0x00000000FFFFFFFF`) and the round's showcase case silently disagrees with C. `store_i64` also **rejects a `bool` second argument** (sema and codegen both): no `i64` slot accepts a bool anywhere else in the language, and this store is not where that changes. `store_u16` keeps the byte store's exact contract (a `ptr` second argument is rejected; an `i64` one truncates to its low 16 bits, the language's documented narrowing).
- **Coverage: `tests/narrow-memory-checks.sh` [7/7], registered in `ci.sh` after `syntax-relief-checks.sh`.** (1) a strict `-Werror` rebuild; (2) **source guards** pinning each of the four names in all three dispatch sites *with its shadow guard*, the `callType` i64 answer, the four encodings (including "`// LDR Xa, [Xa]` must now appear at least twice" — `load_ptr`'s and `load_i64`'s), and the exact widening call `int v=gen(*e.args[1],Ty::I64);…`; (3) a probe that SKIPs cleanly without an AArch64 C compiler or a runner; (4) a **24-case differential battery**, every case an Aster source and a C twin compiled by `aarch64-linux-gnu-gcc -O2 -fwrapv` and run under qemu, exit statuses compared — never a hand-computed expectation: `u16` round trip, truncation past 16 bits (`0x1BEEF`), zero-extension read as `i32` *and* as `i64`, an **unaligned** `blob+3` halfword, a loop, a helper; `i64` round trip, the **`0x100000000` trap value** the old shift-and-or lost, the negative and positive `i32` widenings, narrowing back to `i32`, a string literal's bytes at quadword width, read-modify-write, a loop at 1e9 scale, a helper with a `ptr` parameter, and a call result feeding arithmetic directly at `i32` width (the path `callType`'s i64 answer feeds); cross-width aliasing (a halfword store observed through a quadword load — endianness); and six **shadowing** cases — each intrinsic shadowed, a same-signature `load_i64`, and a *partial* shadow where `store_u16` is the user's function while `load_u16` stays intrinsic, proving the guard is per name and not a global switch; (5) an **8-rejection matrix** (an integer where a `ptr` belongs, wrong arity, a string or a `bool` value for `store_i64`, …), each demanding the diagnostic that names the offending argument; (6) a **coverage map** of the twelve contract regressions that must stay resident; (7) a **7-mutant layer** — each intrinsic's dispatch disabled (its case must stop compiling), the `callType` i64 answer removed, the widening call reverted to `gen(*e.args[1])`, and the `load_u16` shadow guard removed — each requiring the battery to go red. The battery earned its keep during authoring: the first `u16_trunc` twin used C's assignment-expression value and "failed" — the twin was wrong, not the compiler, because Aster's store answers the *original* value; the corrected twin (store and capture separated) is what pins the contract now.
- **Byte-level: 279 of 279 of the A/B baseline reproduces** — asserted by `struct-checks.sh` [4/8] with the round's compiler. The 276 pre-existing rows are byte-identical (the new code is reachable only through the four new names; the version constant is not embedded in generated objects), and 3 new rows record `examples/narrow_mem.ast` across `build-so` / `build-elf` / `build-obj --pic` — an example that demonstrates all four intrinsics, the truncation, and the negative-widening case the old assembly got wrong. Baseline file grew 276 → 279 lines; the diff against the previous recording is three additions and zero changes.
- **What this deliberately does *not* do.** It does not add `load_i16`/`load_i8` (a signed narrow load composes from the unsigned one plus the language's arithmetic shift, and the signed-16 spelling was never the felt gap), `load_u64` (there is no `u64` type to answer with), or `u16`-typed intrinsics generally — the byte pair's precedent is "the intrinsic answers `i32`, the width is the access", and expanding the narrow *types* into the expression lattice is a separate, larger round. It does not touch `*p` (the `i32` dereference) or pointer indexing, and it does not change any existing intrinsic's contract by one byte.

## v0.23.22-dev — the grammar's two most-felt gaps: `else` is optional, and literals may be hexadecimal

- **Where this came from.** Two pieces of friction the round-4 difficulty audit had already ranked first, and one the user named directly when approving this round: **`else` was mandatory**. `ifStatement()` ended in `need(TK::Else,"expected else branch")`, so the most common shape in C — `if (c) { … }` with no fallback — was a compile error, and shipped code carried filler: `examples/icon_text_demo.ast` contains an `} else { }` whose only purpose is to satisfy the grammar. Worse, `else { if … }` — the explicit spelling of what `else if` desugars to — did not parse at all unless the inner `if` dragged an else along too, so the desugaring's target was itself illegal. And the lexer only ever accepted decimal digits (the number scan was `while(std::isdigit(...))`, and `unsignedLiteral` was `stoull(…,10)`), so the bit patterns this compiler exists to emit — masks, addresses, wide integers — had to be written in base 10 or not at all; `0x0102030405060708` failed with `expected ';'`, which is how the gap was found in the first place.
- **The feature is two edits and no more.** Optional `else`: the parser's `need(TK::Else,…)` became `if(eat(TK::Else))`. That is the whole change — an absent else leaves `elseBody` empty, codegen's `block({})` emits nothing, and sema's `definitelyReturns` already demanded *both* branches, so a then-only return correctly stops proving that the function returns (the "may fall through without returning" diagnostic still fires, and a rejection case pins that). No codegen path is touched, which is what makes the byte baseline hold *by construction* rather than by re-measurement. Hexadecimal: the number scan takes an optional `0x`/`0X` prefix followed by at least one hex digit — a bare `0x` is a lexer error carrying a position, not a confusing parser error three tokens later — and `unsignedLiteral` selects base 16 for a prefixed token, so every caller (integer literals, array lengths) inherits hex for free. A hex literal's value rides the exact same paths a decimal one does: over-i32 values still make the operation 64-bit (v0.23.18-dev's rule) and still truncate into an `i32` slot exactly as the decimal spelling always did.
- **Coverage: `tests/syntax-relief-checks.sh` [7/7], registered in `ci.sh` after `write-output-checks.sh`.** (1) a strict `-Werror` rebuild; (2) source guards pinning the new parser and lexer shapes *and the absence of the two old ones* (`need(TK::Else,"expected else branch")` and `stoull(tok.s,&used,10)` must never come back); (3) a probe that SKIPs cleanly without an AArch64 C compiler or a runner; (4) an **if/else shape battery — 13 shapes**, each an Aster source and a C twin, both run under qemu, exit statuses compared: no else at all (condition true and false), else-if chains with and without a tail else, the explicit `else { if … }` spelling alone and nested two deep, the `} else { }` filler the icon demo carries, if-without-else nested inside a then branch / a `while` / a `for`, the early-return guard, and the both-branches-return form sema accepts with no trailing return; (5) a **hex battery — 14 values**, each reduced through arithmetic the C oracle computes (`% 251`, a mask, a shift, a call argument), so a mis-lexed nibble or a wrong base fails a case: zero, small, uppercase `0X`, negative, sums, masks, `0x7FFFFFFF`, the `0x80000000` truncation edge, `0x0102030405060708` and `0x7FFFFFFFFFFFFFFF` on the 64-bit path, hex array lengths in both cases, hex as a call argument, hex as a shift count; (6) a **rejection matrix** — a bare `0x` (as a literal and as an array length), a hex value past i64, `0x1G` adjacency, and the fall-through that optional else must *not* excuse — each demanding the diagnostic that names the offending thing; (7) a **mutation layer** that puts each old restriction back (else re-mandated; the hex branch disabled) and requires the batteries to go red. No expected value is hand-computed anywhere: gcc is the oracle.
- **Byte-level: 276 of 276 of the A/B baseline reproduces** — asserted by `struct-checks.sh` [4/8], which passed with the round's compiler. This is the round's structural claim: neither edit is reachable from any pre-existing example (no example has an else-less `if` — the parser used to reject it — and no example has a hex literal — the lexer used to reject it), and the codegen paths are literally untouched.
- **The first full CI run of this release failed one suite, and it was the right suite.** `bool-checks.sh`'s rejection matrix carried `if without else not rejected` — a case asserting that `if (a == 1) { return 0; } return 1;` must fail with `expected else branch`. That is not a regression; it is a test pinning the very restriction this round lifts, written when the restriction was the rule. The case was inverted into an acceptance check in the same suite's `[7/8]` (the early-return guard now compiles and exits 0), with a comment recording that the *remaining* half of the contract — the fall-through that optional else must not excuse — lives in `syntax-relief-checks.sh` [6/7]. A suite that pins a lifted rule is the system working: the round had to argue with the past on the record, not quietly break it.

## v0.23.21-dev — an ELF program prints without a host: `write(fd, buf, len)` is a system call, like `main`'s return

- **Where this came from.** The user asked the obvious question after the hello-world walkthrough — *"the ELF is already a process, why must printing go through a `.so` and a `dlopen` host?"* — and the answer was that it must not. `build-elf` emits static, libc-free binaries *by design* (that is what keeps them tiny and what the whole byte baseline pins), and its libc story is the Android one: `build-so --needed libc.so`, loaded by a NativeActivity host. But the process model was never the obstacle: `main` **is** `_start` (`elfNameOf`, `src/aster.cpp`), and `main`'s `return` already emits `MOV X8, #93; SVC #0` — `exit`. Output was the one capability outsourced to libc for no reason deeper than "there was no intrinsic for it yet".
- **The feature.** `write(fd: i32, buf: ptr, len: i32) -> i32` — one `write(2)` system call, `x8 = 64`, arguments in `x0/x1/x2`, the byte count returned in `x0`. It is the fourth intrinsic (after `load_ptr`/`load_u8`/`store_u8`), the first one that is a *system* primitive rather than a memory one, and the first that lets a single-file program speak: `examples/write_hello.ast` builds to a static ELF that prints **Hello, World!** and exits 0. The type system needed no change at all — `callType` already answers `Ty::I32` for any name not in `functionArities`, and the two checks (Sema's `checkCall`, codegen's `Call` case) follow the `store_u8` pattern exactly.
- **The round's real lesson: `x0/x1/x2` are two things at once.** They are the syscall argument registers *and* the first three temporaries of the `w0–w15` pool. The first implementation moved each argument into its syscall register as it was generated and freed the temporary — and the next argument's `gen` reused that very register: the fd sat in `x0`, the buffer's `gen` took `w0` for its own, and the syscall ran with the buffer as the fd (`EBADF`, exit 247). The second implementation staged all three through the frame's scratch grid (`4160 + callDepth*256`, as `emitCallSeq` does) but then **loaded straight into `x0`**, clobbering the surrounding expression's own `w0`: in `total = total + write(1,"ab",2)` the `gen(total)` result lived in `w0`, the argument load overwrote it, and the following `add w0, w0, w1` summed the byte count with itself — 4 instead of 6, three times in a row, and the same shape inside a loop where the corrupted value is carried across iterations. The shipped implementation parks every live temporary in the frame (`storeLocal(r, 1020+r)`, `emitCallSeq`'s own save area), stages and moves the arguments, runs the syscall, and restores (`loadLocal`) before handing out the result. A syscall preserves every register but `x0`, so the argument loading is the only thing that can hurt — but that is exactly what an expression's live temporaries are exposed to.
- **Coverage: `tests/write-output-checks.sh` [4/4], registered in `ci.sh` after `narrow-value-coverage.sh`.** (1) a strict `-Werror` rebuild; (2) a probe that locates an AArch64 C compiler and SKIPs cleanly without one; (3) **16 differential cases**, each an Aster source and a C twin compiled by `aarch64-linux-gnu-gcc -O2 -fwrapv` (the C twins of the shadowing cases with `-fno-builtin`, so gcc does not fold their calls), both run under qemu, compared on **three channels** — stdout bytes, stderr bytes and the exit status — so a wrong fd, a wrong length, a wrong buffer or a wrong count each fail a case: `hello_stdout`, `hello_stderr` (fd 2), `zero_len` (write of 0 bytes returns 0), `bss_bytes` (the buffer is a run-time-filled global array, not a literal), `offset_write` (`p + 2` is a byte offset — ptr+int does not scale), `rodata_two` (two literals, two bases), `i64_count` (the count consumed at 64-bit width), the three clobber regressions — `accumulate`, `loop_multi`, `nested_expr` — which are also the [4/4] **coverage map**: if any of the three is ever deleted from the case list, the map itself fails — and five **shadowing** cases (`shadow_write`, `shadow_write_same_sig`, `shadow_load_u8`, `shadow_load_ptr`, `shadow_store_u8`) proving a user-defined function of an intrinsic's name is an ordinary call, not the intrinsic. [3/4b] pins the argument contract with four rejections (a string length, a string fd, an integer buffer, two arguments), each demanding the diagnostic that names the offending argument. No expected value is hand-computed anywhere: gcc is the oracle, on all three channels.
- **The defect the first full CI run caught: an intrinsic used to swallow a user's function of the same name.** With the suite written and the baseline rebased, `ci.sh` came back **76 passed, 2 failed** — and one failure was not the new feature at all: `runtime-bounds-checks.sh`, whose helper function is literally named `write`, died with `error: write expects (fd: i32, buf: ptr, len: i32)`. The intrinsic dispatch (`callType`, Sema's `checkCall`, codegen's `gen` `Call` case) matched on the *name alone*, so any program defining `fn write(...)` — or `load_u8`, `load_ptr`, `store_u8` — had its own function silently replaced by the intrinsic. Four releases of the intrinsic family had never met this because nothing had ever called one `write`; the new primitive created the collision, and the CI was what found it. The fix is the same rule at all three sites: `&&!arities.count(e.name)` — **the user's function wins, always** — and `load_ptr`'s pointer-return registration in `compileProgram` became conditional on the same question instead of unconditional. The five shadowing cases in the new suite keep it fixed; the other failure was `narrow-int-abi-checks.sh`'s source-guard counts (`loadStackOff(` 13→16, `storeStackOff(` 10→11 — the write path adds three load sites and one stage site), which is the guard doing its job.
- **Byte-level: 276/276 of the A/B baseline reproduces** — the 273 pre-existing rows byte-identical (the version constant is not embedded in generated objects, so bumping it moves no byte; the new code path is only reachable through the new `write` name), and 3 new rows record `examples/write_hello.ast` across `build-so` / `build-elf` / `build-obj --pic`. `struct-checks.sh` [4/8] asserts the baseline; it passed.
- **What this deliberately does *not* do.** It does not link libc into `build-elf`. That road runs through `__libc_start_main` — TLS, stdio buffers, the atexit chain — and would trade the static-self-contained contract (and every existing ELF's structure) for one function. It does not add an `exit_group` (94) either: `exit` (93) is what `main`'s return has always emitted, and changing it would re-record every ELF row in the baseline for zero benefit while the language has no threads. And it does not touch the `.so` path: `--needed libc.so` + a host remains the Android story, unchanged.

## v0.23.20-dev — the A/B baseline could not see the narrow-argument path, so the v0.23.19-dev defect survived five releases

- **Where this came from.** Round 3 fixed the `u8`-parameter defect (`stackOffFits` + `loadStackOff`/`storeStackOff`, per `tests/narrow-int-abi-checks.sh` [7/7]). Round 4 then asked a harder question: *why did that defect survive five releases in the first place?* The 82-probe diagnosis answered it — and the answer was not another bug. **No example in the tree ever passed a `u8`/`u16`/`i64` argument.** Every one of the 87 `examples/*.ast` passes `i32`/`ptr` arguments; the narrow types appear only as locals, globals, array elements and struct fields. So the 261-line A/B byte baseline (`tests/baseline/v0.23.5-dev/example-hashes.txt`, asserted by `tests/struct-checks.sh` [4/8]) was **blind to the argument-passing path**: a regression there could not have been caught, because nothing in the baseline exercises it. The defect was invisible by construction, not by oversight.
- **The two-part repair is to make the blind spot visible and permanent.** (1) Four new examples now carry narrow values through the exact path the baseline could not see: `examples/narrow_args.ast` (narrow arguments in the eight registers), `examples/narrow_return.ast` (narrow return values), `examples/narrow_stack_arg.ast` (narrow arguments on the 9th and 10th stack slots — the `4160 + callDepth*256` scratch area that is past the 4095 unscaled-byte limit and is where the v0.23.19-dev defect actually lived), and `examples/narrow_so.ast` (a shared object exporting `u8`/`u16`/`i64` parameter and return functions, for cross-language calls). Re-running the baseline generator over all examples now records **273 lines (was 261); the other 261 are byte-identical**. (2) A new resident suite `tests/narrow-value-coverage.sh` [4/4] freezes the round-4 probes so the gap can never reopen.
- **The discipline that matters: expected values are generated by the compiler, never by hand.** `tests/narrow-value-coverage.sh` has, for each of its 16 cases, an Aster source *and* an equivalent C source. The C source is compiled by `aarch64-linux-gnu-gcc -O2 -fwrapv` and run under qemu; its 8-bit exit code is the expected value. Aster's exit code must equal it. No number is written down by the author. This is a direct response to round 4 itself: three of its five "failures" were the author's own miscalculated expectations (`4000000000 % 7` taken as 6, `load_u8(p)` read as `a[0]`, and a couple of syntax slips) — the suite would have reported a defect that did not exist. A gcc-generated oracle cannot make that mistake, because it has no expectation to get wrong: if Aster and gcc agree, the case passes; if they disagree, the case is a real defect.
- **Coverage: `tests/narrow-value-coverage.sh` [4/4], registered in `ci.sh` after `narrow-int-abi-checks.sh`.** (1) a strict `-Werror` rebuild; (2) a probe that locates an AArch64 C compiler and SKIPs cleanly without one; (3) **16 differential cases** — narrow arguments in registers, a second narrow argument, `u16`/`i64` passthrough, mixed narrow arguments returning `i64`, a narrow argument through a nested call, an `i64`+`u8` combination, the 9th/10th stack-slot narrow arguments, a narrow return consumed in `i32`, a `u8` struct field, a `u8` `while` loop, `u8` recursion, and `u8`/`u16` global arrays — each asserted equal to its C twin; (4) a **real cross-language `.so`**: Aster's `narrow_so.ast` is built into a shared object and loaded from a C host through `dlopen`/`dlsym`, which calls `add_u8(100,50)`, `add_u16(40000,25535)`, `scale_i64(1e6,7)`, `ninth_u8(0..0,200)`, `ret_u8()`, `ret_u16()` and asserts all six. That [4/4] test is the *only* one that proves Aster's narrow-argument **stack layout** — how far the 9th argument sits from the 10th, the register-to-stack split, the high bits of a returned `u8` — matches the platform's; an Aster-calls-Aster link would pass on a layout nothing else uses.
- **The other faces round 4 probed are clean and stay covered by their own suites.** The 82-probe sweep also exercised `bool` storage/passing, string/rodata boundaries, run-time global-initializer order, struct-array fields and multi-file link signature consistency; it found **zero real defects**. Those faces were already owned by `bool-checks.sh`, `c-string-literals-*` + `e2e-c-string-literals.sh`, `e2e-global-deep.sh`, `struct-checks.sh`, and `linker-checks.sh`/`symtab-checks.sh` respectively. The gap was narrow *values* and only narrow values, so this release closes exactly that and leaves the rest alone.
- **Byte-level: 273/273 of the A/B baseline reproduces** — the 261 pre-existing rows are byte-identical to v0.23.19-dev (the version constant is not embedded in generated objects, so bumping it moves no byte), and 12 new rows record the four new examples across `build-so` / `build-elf` / `build-obj --pic`. `struct-checks.sh` [4/8] asserts the baseline; it passed. No compiler codegen change was needed this round — the fix in round 3 already produced correct narrow-argument output, and this round makes that correctness *observable*.
- **The parallel-lineage note in the v0.23.18-dev entry refers to a *different* `v0.23.20-dev`** — the uploaded builds cut from this tree's ancestor. This entry is this tree's own v0.23.20-dev, whose only source delta beyond round 3 is the version constant, four example files, and the `tests/narrow-value-coverage.sh` suite.
- **Segment B — the "other faces" deep-dig (closure audit, no compiler delta).** The user's second instruction was to keep digging into the compiler's *other* faces. Reconnaissance found those faces were already owned by dedicated suites: `bool-checks.sh` (bool is type-strict — `bool<->i32` assignment is *rejected*, and a `bool` local array is unsupported by design, so no silent bool-width path exists), `c-string-literals-*` + `e2e-c-string-literals.sh` (strlen/memcmp across the C boundary, embedded NUL, escapes), `global-deep-checks.sh` + `runtime_init_order_*` (single- and cross-file runtime init), `narrow-value-coverage.sh` [3/4] `u8_struct_field` (struct `{i32,u8}` laid out + read, gcc-differential), and `linker-checks.sh` + `c_struct_abi` (i32/ptr and struct across link/cross-language). The only residual edges the existing suites had *not* exercised were: byte-indexing a string pointer passed to an Aster-defined function (`load_u8(s+i)`), two distinct rodata literals addressed independently by offset, and a narrow `u8` argument carried across a pure-Aster `link-obj` (segment A had proven the narrow-argument ABI only against gcc via a `.so`). A new resident suite `tests/compiler-other-faces-audit.sh` [4/4] closes exactly those, every case gcc-differential (no hand-computed expectation), plus a [4/4] coverage-map assertion that the seven dedicated suites and the two failure-mode-mirroring edges (`u8_struct_field`, cross-file `runtime_init_order_*`) still exist. The audit passes; full `tests/ci.sh` is **77 passed / 0 skipped / 0 failed (of 77 checks)**, up from 76, the one new check being the audit suite. The five "other faces" are now closed by evidence, not assertion.

## v0.23.19-dev — a `u8` argument never arrived: an unscaled byte offset above 4095 turned a store into a load

- **Where this came from.** v0.23.18-dev closed the wide-integer holes, and every one of its 54 cases used `i32` or `i64` values. What none of them did was *pass a narrow value across a call*. The moment that was tried, `fn g(a: u8) -> u8 { return a; }` called as `g(200)` returned **0** — not a wrong-width answer, nothing at all. A `u8` parameter had not worked since `u8` was introduced in v0.23.2-dev, five releases earlier, and no suite had ever called a function with one.
- **Why it did not look like an ABI problem.** `u8` locals, globals, array elements and struct fields were all correct, and `u16`, `u32` and `i64` parameters were all correct. What differed was not the type but the **offset**: AArch64's unsigned immediate is width-scaled, so its *range* differs per width. `LDRB`/`STRB` take the byte offset **unscaled** in 12 bits (0..4095); `LDRH`/`STRH` scale by 2 (0..8190, even); `LDR`/`STR W` by 4 (0..16380, 4-aligned); `LDR`/`STR X` by 8 (0..32760, 8-aligned). `loadStackT`/`storeStackT` shifted the byte offset left by 10 for *every* width, so a `u8` offset past 4095 was neither rejected nor wrapped onto a neighbour: its **bit 12 landed on bit 22**, the one bit that separates `STRB` (`0x39000000`) from `LDRB` (`0x39400000`).
- **The mechanism.** Every call argument is staged in the scratch area at `4160 + callDepth*256`, past 4095 for *every* call, so `storeStackOff(v, 4160, U8)` emitted `LDRB w0, [sp, #64]`: the caller **stored the argument by loading it**, and the callee read whatever the uninitialized stack held. `u16` survived on arithmetic alone (`4160/2 == 2080` fits; even the deepest scratch, `4160 + 14*256 + 31*8 == 7992`, is 3996 after the shift). Struct fields cannot reach it — a struct is capped at 1024 bytes. Locals and globals sit at small offsets. So the truthful statement is "unscaled byte offsets above 4095 are broken", not "u8 parameters are broken", and the two differ in where the fix belongs.
- **The repair.** `stackOffFits(off,t)` decides **per width** whether an offset is expressible. `loadStackOff`/`storeStackOff` emit the encoding that always was when it fits, and otherwise stage the address through `x16` — or `x17`, when `x16` is itself the operand, because `emitAddOff` would otherwise overwrite the value about to be stored — and use the `[x16]`/`[x17]` forms. All 23 previous direct `emit(loadStackT(...))` / `emit(storeStackT(...))` sites now go through the two helpers. A fitting offset keeps the encoding it always had, so nothing pre-existing moves.
- **Coverage: `tests/narrow-int-abi-checks.sh` [7/7], registered in `ci.sh`.** (1) a strict `-Werror` rebuild; (2) **15 source guards** — the four range tests, both fallback helpers, both `x16`-is-the-target branches, the counted call sites (13 loads, 10 stores) and the absence of any bare `emit()` of the raw encodings; (3) **2 rejections** — an `i64` argument into a `u8` or `u16` parameter; (4) **21 qemu-run cases in four groups** — narrow arguments in registers (A), on the stack from the 9th onward (B), mixed widths / nesting / recursion (C), and forward guards at small offsets that must *stay* correct (D); (5) **8 differential comparisons against cross-compiled C** plus **a real cross-language link** — Aster's object linked against an `aarch64-linux-gnu-gcc` object, stripped to `.text` because Aster's linker accepts only the sections it emits itself — which is the only witness that the *stack layout* of a narrow argument (how far the 9th sits from the 10th) agrees with the platform's; (6) **6 mutations**, each caught by a named case; (7) seven documented blind spots. The suite runs in 41 s.
- **Three of the first six mutants survived, and that was the informative part.** Removing the load-side `x16`-is-the-target branch is an *equivalent* mutant: `emitAddOff` leaves the address in `x16` and the very next instruction consumes `x16` as its base, so `LDRB W16, [X16]` is correct without `x17`. (The store-side branch is a different matter and is kept: there, staging through `x16` would destroy the value.) Changing `emitAddOff`'s chunk split slides the whole scratch area, and because every access to a slot goes through the same helper, the store and the load move together and the value still round-trips — visible in the object bytes, invisible in an exit code. And `g(0) == 0` passes under the defect too, because uninitialized stack usually reads as zero, so it is a forward guard and never a discriminator. All three are now stated in [7], and the two replaceable mutants were replaced with ones observable at the same sites: a wrong offset inside `loadAtT`, and a load side that skips the range test.
- **One regression this round introduced, caught by the full CI.** Routing all 23 call sites through the two helpers rewrote two lines `struct-checks.sh` had pinned by literal text — the prologue that saves the hidden result pointer and the reload that brings it back for a nested `sret` call — so the first full run was **74 passed / 1 failed**. Both guards now pin the new spelling. That is the second round in a row where a bulk rewrite invalidated someone else's pin, so the check is now mechanical rather than remembered: all 181 literal `grep -F` guards and 37 count guards in `tests/*.sh` were extracted and re-evaluated against the new source, and those two were the only casualties. It is also why [2] of the new suite pins the *absence* of a direct `emit()` of the raw encodings: a helper that is correct while one call site bypasses it is exactly the shape of this defect.
- **Byte-level: 261/261 outputs byte-identical to v0.23.18-dev** across `build-elf`, `build-so` and `build-obj --pic`. No example in the tree passes a `u8` or `u16` argument — which is exactly why the defect lasted five releases, and also why the fix moves no byte. The only source delta beyond the fix is the version constant.

## v0.23.18-dev — wide-integer correctness: the operators were right, the operands were being cut in half

- **Where this came from.** v0.23.17-dev shipped `%`, the shifts and the bitwise operators, and its suite proved the encodings with 30 qemu checks and 11 differential comparisons against C. What none of them tested was an operand wider than 32 bits, because every one of them used `i32` values. The moment the new operators met the `i64` type v0.23.2-dev had added, three defects surfaced at once — and one of them (`let x: i64 = 4294967297; return x % 7;` returning **1** instead of **5**) was a silent wrong answer in a plain program. This release fixes all three, and the fix is a set of rules rather than three patches, because the three defects had the same root: *width was decided at the wrong place*.
- **Defect A — a wide literal was chopped back to 32 bits.** `exprType(Num)` reported every numeric literal as `i32`, so the five arithmetic sites unconditionally sign-extended the operand *from i32* before operating on it. A literal reaching an `i64` slot was already materialized at full width (`emitMov64`, `MOVZ`+`MOVK`), so the extension was pure damage: `return 4294967296 / 1000;` computed `0 / 1000` and returned **0** instead of 4294967.
- **Defect B — an operation's width was decided by its consumer.** `const bool wide = tyIs64(want)`: an `i64` operand met by an `i32` context was computed in 32 bits. `let x: i64 = 4294967297; return x % 7;` truncated `x` to 1, and `1 % 7` is 1 — a wrong answer that looks plausible, which is the worst kind. The width of an operation is a property of the *values* flowing through it, not of whoever wants the result.
- **Defect C — local array element types were never recorded.** `slotElemTypes` was declared and read but never written, so `elementTypeOf` fell back to `i32` for every local array. A local `i64[2]` stored its elements 8 bytes wide while *addressing* them at 4-byte stride: `a[1]` read the top half of `a[0]`, and with one slot covering the whole array, `c[1]` even spilled into the neighbouring local. Global arrays were typed correctly; only locals lied.
- **The repair is three rules.** **(1)** A constant operand whose value exceeds `i32` makes the operation 64-bit (`constExceedsI32` — magnitude tested after peeling `Neg`, so `-4294967297` counts, with thresholds `0x7fffffff` / `0x80000000`). **(2)** Widening is the operand's own job, not the consumer's: every post-hoc `SXTW` is deleted, and each leaf form widens itself from its own type — eight sites in all (`Num`, `Neg`, local and global variables, a field, three index forms, `Deref`, a call, and a conditional arm). The now-dead `extendTo64` helper is removed, and a source guard pins its absence. **(3)** An operation is 64-bit if either operand is `i64` or over-wide, whatever the consumer asks for: `tyIs64(want) || tyIs64(ta) || tyIs64(tb) || constExceedsI32(e.a) || constExceedsI32(e.b)`. `Cond` takes its arm type from the expression itself when the consumer is `i32`, so `c ? 4294967297 : small` keeps both arms wide instead of truncating one.
- **Coverage: `tests/wide-int-literal-checks.sh` [7/7], registered in `ci.sh`.** (1) a strict `-Werror` rebuild; (2) **22 source guards** — each rule's helper and threshold, the wide-operation call sites and their shift/`BitNot` variants, each of the eight leaf widening sites (counted), `Cond`'s arm type, `Neg`'s `want` pass-through, `slotElemTypes` being *written* at array declaration, the element-width store bases, and the dead helper's absence; (3) **2 rejections** — an `i64` argument into an `i32` parameter, and a literal that overflows `i64`; (4) **54 qemu-run cases in eight groups** — wide literals consumed as `i32` (A), `i64` locals across every operator (B), `i64` operands with `i32` consumers (C), negative constants and `INT64_MIN` (D), each widening leaf (E), conditional arms (F), local array element types (G), and six cases that must *stay* 32-bit (H), where a spurious widening is as much a bug as a missing one; (5) **14 differential comparisons against cross-compiled C** (`aarch64-linux-gnu-gcc -O2 -fwrapv`), which is what catches an expectation that is wrong in the same way the compiler is; (6) a **16-mutation layer** that rebuilds the compiler with each rule broken in turn — drop the constant test from `wideOp`, drop it from the comparison paths (two: the materialized and the conditional), remove each leaf's widening, stop writing `slotElemTypes`, break `Cond`'s arm type, break the array element width, break `Neg`'s pass-through, raise the positive threshold, remove the `Neg` peel — and asserts a *named* case goes red for each; (7) the three blind spots, written down.
- **Three blind spots are documented rather than hidden.** A consistently-truncated expectation passes: `8589934593 == 8589934593` returns equal when both sides lose their high bits, so every expectation in the suite is a large *positive* constant compared for value, or compares against a small one. `&` cannot see a sign extension — `x & 7` discards the high half whichever way it is extended, so the bitwise cases lean on the other operators. And a `u32` return must *not* be widened, which is why case 52 sits in group H rather than being a "fix".
- **One test-infrastructure lesson is in the file too.** The mutation layer runs 16 full rebuilds of the compiler; launched all at once they starved the machine (all `cc1plus` processes in D state, 20 minutes without output). The suite now drains them four at a time and completes in 1:30.
- **Byte-level note: 259 of 261 outputs byte-identical to v0.23.17-dev, and the two that differ are provably equivalent.** Both are `c_struct_abi` (`build-so` and `build-obj --pic`), where the array-layout fix reaches a struct's `i64` field array: the stride is now the element width, which is the correction itself. `tests/e2e-c-struct.sh` links that example against a C host in both directions with 15 assertions and passes, so the change is behaviour-preserving; the two affected rows of the 261-line baseline in `tests/baseline/v0.23.5-dev/example-hashes.txt` were re-recorded, and the other 259 reproduce exactly (`struct-checks.sh` [8/8]). The i32 code paths are untouched: no example that does not use a wide value changed a single byte.
- **Parallel-lineage note.** The uploaded builds named v0.23.18-dev, v0.23.19-dev and v0.23.20-dev are a *separate lineage*: they were cut from this tree's ancestor and carry their own audit fixes, which this tree does not contain and does not claim. The working comparison is `/workspace/Aster v0.23.17-dev 与上传版 v0.23.20-dev 差异分析与下一步完善计划.md`; where the two lineages touch the same code the conflict is resolved in favour of this tree's rules above, and the divergence is recorded there rather than silently merged.

## v0.23.17-dev — the operators the language was missing (`% << >> & | ^ ~`, `OP=`, `++`/`--`, `?:`)

- **Where this came from.** The gap analysis that paused the touch line ranked the missing operators first, and the reason is not aesthetics: `%` cannot be written at all without division, a bit mask is unreachable, and `glyph_bit` in `examples/icon_text_demo.ast` is division-and-modulo *because the language had no `&`*. A language whose arithmetic vocabulary is `+ - * /` forces every user program to re-derive the rest, and every re-derivation is a place to get it wrong. This release adds `%`, `<<`, `>>`, `&`, `|`, `^`, `~`, the ten compound assignments, `++` / `--`, and the conditional operator.
- **The encodings were measured, not invented.** For every new operator the equivalent C expression was compiled with `aarch64-linux-gnu-gcc -O2` and the encoding read off the disassembly: `%` is `SDIV` followed by `MSUB` (`a - (a/b)*b`; there is no remainder instruction), `<<` is `LSL` (register form), `>>` is `ASR` for a signed left operand and `LSR` for an unsigned one, `& | ^` are `AND` / `ORR` / `EOR`, and `~x` is `ORN x, xzr` — which is what `mvn` is. The signed/unsigned choice in `>>` is decided from the *left* operand's type, because whether the sign survives is a property of the value being shifted, not of the count.
- **Precedence is a real chain now, not a flat list.** `primary → postfix → product(*,/,%) → sum(+,-) → shift(<<,>>) → relational → equality → bitand(&) → bitxor(^) → bitor(|) → logical(&&,||) → expr(?:)`, matching C's own order. `&` keeps its second job as the address-of operator without ambiguity: `primary()` takes `&x` only where an operand starts, and the `bitand_()` level consumes `&` only between operands. The lexer decides multi-character forms by lookahead, so `<<=` is one token (never `<<` followed by `=`) and `&&` never becomes two `&`. The rule that made `a < b < c` an error is intact.
- **Compound assignment is desugared in the parser, not in codegen.** `x OP= e` becomes `x = x OP e`, so no code-generation path changes and every target form (`x`, `a[i]`, `s.f`, `*p`) inherits the new operators for free. The desugaring has exactly one observable consequence: the target's address expression is evaluated twice. Rather than ship a silent miscompilation, `containsCall()` rejects the form that would show it — `a[f()] += 1` is a compile error telling the user to write the assignment out in full. A plain `a[f()] = 1` is still accepted, because it evaluates the subscript once.
- **`++` / `--` are statements, never expressions.** Both spellings compile to the same store (`name = name ± 1`), so `i++` and `++i` are the same instruction — but neither is allowed in expression position. That is a deliberate restriction: an Aster expression is side-effect free, which is what lets `containsCall()` be a sufficient guard above, and what keeps the constant folder honest. `return d++;` is rejected.
- **The constant folder had a silent bug, and it is fixed.** Folding a global initializer masked the shift count with `& 63`, so `let g: i32 = 1 << -1;` quietly became `1 << 63` — a value nobody wrote. A shift count outside `[0,63]`, and a left shift whose result leaves `i64`, are now compile errors, the same rule `constantInteger()` already applied everywhere else, so a shift cannot mean two different things depending on where it is written.
- **Coverage: `tests/operator-checks.sh` [8/8], registered in `ci.sh`.** (1) strict build; (2) source guards pinning every new token, AST kind, grammar level and encoding; (3) **14 rejections** — a pointer or struct in a bitwise operator, `++` in expression position, a non-bool `?:` condition, `?:` arms of different types, a compound assignment with a call in the subscript, `%` by zero, the three bad shift counts, and the chained comparison that must stay rejected; (4) **30 qemu-run semantic checks**, including one aggregate program whose value is the sum of nine independent sub-results so a wrong operator cannot be masked by another's accident; (5) precedence, every compound-assignment target form, both `++`/`--` spellings and a `for` step, `?:` nesting and right-associativity; (6) constant folding; (7) **11 differential comparisons against cross-compiled C**, the layer that would catch a precedence mistake that happens to agree with a hand-written expectation; (8) a **mutation layer** that rebuilds the compiler three times — `MSUB`→`MADD`, `ASR`→`LSR`, `ORN`→`ORR` — and asserts the checks now *fail*, which is what separates "the parser accepts `%`" from "the code is right".
- **One pre-existing defect found and left alone, on purpose.** `fn g(a: u8) -> u8 { return a; }` called as `g(200)` returns **0**: a `u8` *parameter* is not delivered, while a `u8` local variable, array element and struct field all work. It reproduces identically under v0.23.16-dev, so it is not a regression from this round, and it is not an operator bug — fixing it means changing the narrow-argument ABI, which is its own theme. It is recorded in the gap analysis as the next narrow-type item rather than folded into a release whose subject is operators. One more is recorded but not fixed: `let g: i32 = -9223372036854775808 / -1;` traps inside the compiler, because the folder divides before it checks.
- **Byte-level note:** the 261-line byte-identity baseline in `tests/baseline/v0.23.5-dev/example-hashes.txt` reproduces exactly (asserted by `struct-checks.sh` [4/8]), and a direct v0.23.16-vs-v0.23.17 A/B over every example in three modes is **214/214 byte-identical**. The new operators are additive: a program that does not use them compiles to exactly the bytes it did before.

## v0.23.16-dev — the e2e suite runs on the development machine too (test infrastructure)

- **The question this release answers: "what was CI actually proving on x86?"** Less than it looked. `ci.sh` picked its C host compiler with "what can execute on this machine", so on a non-AArch64 host the host-arch probe reported SKIP for **23 of 72 checks** — and the skipped set was not a random sample. It was the `e2e-c-*` family: the suites that link Aster's output against a C compiler and check the calling convention in both directions, the libc-string and rodata suites, the ABI edge cases. Those are precisely the suites a codegen change can break, and precisely the ones that were not running where the codegen gets developed. A green CI on the main machine meant "46 of the 69 suites ran and 3 APK gates passed; 23 suites did not run", and the report did not say which kind of green it was.
- **The contract changed, not the compiler.** A test host is now always compiled **for the target architecture**: `ci.sh` selects `aarch64-linux-gnu-gcc` whenever it exists, on any host, and the binaries are executed through the router `tests/run-aarch64.sh` — natively on an AArch64 machine, under `qemu-aarch64 -L /usr/aarch64-linux-gnu` everywhere else. "Must run on this machine" becomes "must run on the target", which is what an e2e suite for an AArch64 toolchain always should have meant. The router already existed (it detects an `EM_AARCH64` ELF and picks the path); what was missing was every suite using it — 11 of the 23 called the host binary directly, and `ci.sh` itself refused to cross-compile. Both are fixed; the `RUNNER=${RUNNER:-tests/run-aarch64.sh}` convention the other 12 suites already used is now universal.
- **One real defect surfaced, and it was not in the compiler.** Four suites died with `dlopen: /lib/libc.so: invalid ELF header`. Aster-emitted shared objects carry the **Android** spelling `libc.so` in `DT_NEEDED` — written explicitly with `--needed`, or added automatically by `ndkLibraryFor`'s fallback for libc imports — and on a glibc host `libc.so` is a **linker script**, not an ELF image, so the guest loader rejects it. The first fix attempt rewrote the spelling to the host's real `libc.so.6`; it failed, because `ndkLibraryFor` adds its own `libc.so` entry regardless, and changing the spelling would also have meant testing a different `.so` than the one that ships to the device. The fix that works touches neither the compiler nor the emitted bytes: `tests/guest-libc-alias.sh` — the symlink farm `touch-checks.sh` already used to satisfy the same Android spelling for `libm.so` under qemu — is now sourced by five suites, symlinking the guest's real `libc.so.6` to `libc.so` in the output directory and putting it on `LD_LIBRARY_PATH`. On a device the paths do not exist and the farm is a no-op; on a glibc host the loader finds a real ELF under the name the guest asks for.
- **The number that matters is the delta, not the total.** v0.23.15-dev on this machine: **49 passed, 23 skipped, 0 failed**. v0.23.16-dev: **72 passed, 0 skipped, 0 failed** (the first run reported 71/0/1, the one failure being `version-checks.sh` demanding the documentation this entry is part of — a gate doing its job). Twenty-three suites that reported SKIP now execute the guest and assert on its real output (22 `e2e-*` suites plus `icon-text-demo-checks.sh`), including `e2e-c-abi`, the suite that checks Aster's AAPCS64 conformance against a C compiler in both directions.
- **What this buys the next release.** The compiler gap analysis (kept beside this file) ranks the missing operators first — `%`, shifts, bitwise ops, compound assignment, `++`/`--`, `?:` — and every one of them lands in the arithmetic codegen path: `SDIV`+`MSUB` encoding, `LSL`/`LSR`/`ASR`, `AND`/`ORR`/`EOR`/`ORN`, register allocation, the i64 ABI. Before this release, changing any of that on the main development machine meant editing the C-ABI suites blind; now each operator ships with the Aster side executed under qemu **and** the C side as a differential oracle, in the same run.
- **Byte-level note:** no code-generation path is touched — the only source delta is the version constant, and the version string is embedded nowhere in any ELF/`.so`/`.o` Aster emits (it reaches stdout and the APK JAR manifest only). Two independent witnesses agree: the 261-line byte-identity baseline in `tests/baseline/v0.23.5-dev/example-hashes.txt` reproduces exactly (asserted by `struct-checks.sh` [4/8]), and a direct old-vs-new compiler A/B over every example in three modes is **212/212 byte-identical** (40/40 `build-elf`, 86/86 `build-obj`, 86/86 `build-so`).

## v0.23.15-dev — the touch example actually touches (P2.3 hotfix)

- **What happened.** v0.23.14-dev shipped `examples/native_touch.ast` as "the first interactive native app". On a real device it installed, launched and drew the gradient — and then ignored the finger completely: no dot, no response, nothing in logcat. Every off-device check had been green: the qemu suite, the APK gates, the byte-identity A/B. Three independent defects were stacked in the example, and each one alone would have produced exactly the reported symptom. This entry is the post-mortem; the release is the fix.
- **Defect 1 — the callbacks were written to the wrong slots.** `onInputQueueCreated` was wired at offset **80** and `onInputQueueDestroyed` at **88**, on the theory that the input-queue slots continue the `+8` cadence after the device-verified window slots at 56/64/72. They do not. `android/native_activity.h` declares `onNativeWindowDestroyed` *between* `onNativeWindowRedrawNeeded` and `onInputQueueCreated`, so the real layout is window 56/64/72, **`onNativeWindowDestroyed` 80, `onInputQueueCreated` 88, `onInputQueueDestroyed` 96**. The framework therefore called the "destroyed" handler when the queue appeared — it detached the looper and cleared the queue — so the attach never survived a single event. This is the v0.22.43-dev `callbacks`-offset bug one struct further along, and it is the whole argument for why the window slots were called "device-verified": a struct layout can be read from the header, never inferred from a cadence.
- **Defect 2 — the drain condition tested the wrong return value.** The event loop ran `while (got == 1)`, but `AInputQueue_getEvent` returns **0** when it filled in an event and a **negative** value when the queue is dry; the 1/0 convention belongs to `AInputQueue_hasEvents`. Even with the callback firing, the loop body would never have executed. The condition is now `got >= 0`, and `AInputQueue_preDispatchEvent`'s non-zero result — "the IME may consume this; abandon it *without* `finishEvent`, it will be reported again later" — is handled as its own branch instead of being ignored.
- **Defect 3 — the coordinate capture read the wrong register file.** `AMotionEvent_getX`/`getY` return a C `float`, which AAPCS64 delivers in **s0**. An `extern fn … -> i32` declaration makes Aster read the call result with `MOV Wd, W0` — **w0**, a general-purpose register. s0 and w0 are different physical register files with no aliasing between them, so the v0.23.14-dev code captured whatever happened to sit in w0 and decoded *that* as IEEE-754. The old qemu test fed the decoder hand-written bit patterns and never executed the capture path, which is exactly why it was green: it tested the half that was not broken.
- **The fix is a bridge, not a compiler feature.** Aster emits no SIMD/FP instruction of its own and the PLT is eagerly bound, so the s0 a C float-returning call leaves behind survives until the next call. `lrintf` takes its argument in **s0** and returns a `long` in **x0** — so a zero-argument `extern fn lrintf() -> i32;` issued *immediately* after `getX`/`getY` hands Aster the integer (x0's low 32 bits, exact for every screen coordinate). `event_x`/`event_y` in the example are two statements each, and `tests/touch-checks.sh` guards the adjacency structurally (an awk check that each float call is followed on the next line by its `lrintf`). The one real compiler edit: `ndkLibraryFor` now maps `lrintf` and the `lrint`/`llrint` family to **libm.so** — without that `DT_NEEDED` the on-device loader aborts `dlopen` with "cannot locate symbol". `lrintf` is exported by Android's `libm.so` with no API-level restriction (checked against bionic's `libm.map.txt`), so `--min-sdk 24` is safe.
- **The qemu test now tests the capture, not the decoder.** `tests/touch-coord-test.ast` is built as a shared object (extern calls go through the PLT, which only that path emits), dlopened by the new `tests/touch-coord-host.c`, and run under qemu with the `tests/guest-libc-alias.sh` aliases extended to `libm.so`. `strtof` — also a C function that returns a float into s0 — stands in for `getX`, and the chain must convert `0.0`, `1042.0`, `768.0`, `3000.0`, `123.0`, `1042.5`, `1919.5` and `-12.0` exactly (round-half-to-even included). The mutation layer now breaks the *bridge* — `return lrintf();` → `return junk;`, which is literally the v0.23.14-dev bug — and requires the test to go red.
- **The example now talks.** `tlog` wraps `__android_log_print` with fixed strings (Aster cannot format numbers): the input-queue creation, the looper attach, every motion action, every repaint and the pre-dispatch skip each log their own line, so a future "it does nothing" report comes back with evidence instead of a guess.
- **One latent bug fixed on the way.** The touch overlay's format test was inverted relative to the gradient's: it drew nothing in the two 4-byte formats it *could* draw, and drew 4-byte pixels into a 2-byte-per-pixel RGB_565 buffer otherwise (running off the end of the row). It now follows the same bytes-per-pixel rule as the gradient.
- **Byte-identity is unchanged for everything that already worked.** With both compilers building the v0.23.14-dev sources: **212/212** outputs byte-identical (40/40 `build-elf`, 86/86 `build-obj`, 86/86 `build-so`). On the current sources the single delta is `native_touch.build-so`: **23256 bytes on both sides, 670 bytes differing** — the added `libm.so` `DT_NEEDED` entry, its `.dynstr` string and the `DT_STRSZ` update, all absorbed by the alignment padding between the dynamic sections, so the file does not grow and no `.text` byte moves. The struct baseline's two `native_touch` lines were re-recorded; the other 259 lines are byte-identical.
- **Still device-only, and now said plainly.** The bridge is proven under qemu with real libc/libm; what remains unprovable off-device is the visible dot under a finger — the same boundary `native_render.ast` ships under, and the one this release exists to cross.

## v0.23.14-dev — touch input: an Aster-built app answers a finger (P2.3) — superseded by v0.23.15-dev

> **Corrigendum (v0.23.15-dev).** This release shipped `native_touch.ast` with three stacked defects — the input-queue callbacks wired at 80/88 instead of 88/96, an event drain that tested `got == 1` instead of `got >= 0`, and a coordinate capture that read `w0` where the C `float` actually sits in `s0` — plus an inverted pixel-format test in the touch overlay. The release installed and drew the gradient but ignored every touch. The corrected facts: the offsets are 88/96 with `onNativeWindowDestroyed` at 80; the drain condition is `got >= 0`; the capture is the `lrintf` s0→x0 bridge, not an `s0`/`w0` alias (there is no alias — they are different register files); `motion_coord` no longer exists. See the v0.23.15-dev entry above for the full post-mortem. The claims below are kept as written because that is what was believed and shipped; every one of them that touches those three points was wrong.

- **The question this release answers: "can an Aster program respond to input?"** Until now, no. `native_render.ast` (v0.22.38-dev) draws a gradient into an `ANativeWindow` — later an icon and text — but it is *display-only*: the `ANativeActivityCallbacks` slots it wires are the window ones at offsets 56/64/72, and the input-queue slots right behind them were never filled, so a tap on the screen did nothing at all. `examples/native_touch.ast` is the first interactive native app Aster can build: it fills the two remaining slots — `onInputQueueCreated` at **80** and `onInputQueueDestroyed` at **88** — attaches the `AInputQueue` to Android's main looper with `AInputQueue_attachLooper(queue, ALooper_forThread(), …)`, and on every motion event repaints a white 40×40 dot at the finger.
- **The offsets were not guessed.** The window callbacks at 56/64/72 are device-verified (`native_render.ast` renders on a real phone), and the callbacks struct is a plain array of function pointers in declaration order — `onNativeWindowCreated`, `onNativeWindowResized`, `onNativeWindowRedrawNeeded`, `onInputQueueCreated`, `onInputQueueDestroyed`, … — so the input-queue slots follow at 80/88 by the same +8 cadence. The looper model is the NDK's own: `attachLooper` registers the queue with the thread's `ALooper`, and the callback drains events with `getEvent`/`preDispatchEvent`/`finishEvent` until the queue is empty, which is the one shape that cannot miss an event between polls.
- **Aster has no `float`, so the example does not read a float.** `AMotionEvent_getX`/`getY` return a C `float`, and Aster has no floating-point type at all. The trick is that the float comes back in `s0`, which **aliases the low 32 bits of the `w0`** an `extern fn … -> i32` call reads — so declaring the NDK function `-> i32` captures the raw IEEE-754 bit pattern, and `motion_coord(bits)` decodes it back to an integer with division alone: sign and exponent from the top bits, the mantissa scaled down by a divide loop. `1042.0` arrives as `0x447C0000` and decodes to `1042`; the all-zero pattern is special-cased rather than divided by 2¹²⁷. There is no shift operator either, which is why the scaling is a loop of `v = v / 2`.
- **No compiler change is involved — and that is the point.** The version string is the only edit to `src/aster.cpp` this release. The `extern fn … -> i32` return path already reads `w0` (`MOV Wd, W0`); the NDK symbol map already routes `AInputQueue_*`, `AMotionEvent_*` and `ALooper_*` to `libandroid.so` with no manual `--needed`; and the callback offsets were anchored from the device-verified window slots. Everything the feature needs was already in the toolchain — which is itself a statement about the ABI slice: a pointer-argument, i32-returning C call into a system library is the whole surface.
- **The decode is pure integer math, so it is provable off-device.** The risky part of the feature is not the plumbing but the coordinate conversion, and because it is integer-only it can be executed here: `tests/touch-coord-test.ast` runs six known IEEE-754 bit patterns (`0.0`, `1042.0`, `768.0`, `3000.0`, `123.0`, `1042.5`) through an independent copy of `motion_coord` under qemu and exits non-zero on any disagreement. `tests/touch-checks.sh` [4/4] layers on it: source guards for the three externs, the 80/88 wiring and the looper attach; an APK gate that requires the `.so` to carry `libandroid.so` in `DT_NEEDED` (the auto-map, asserted rather than assumed); and a **mutation** — shifting the decode by one (`150 - exp` → `151 - exp`) — that the qemu test must catch. The suite is registered in `tests/ci.sh`, and `native_touch` joins the APK verification gate.
- **The one boundary that stays open is the on-screen response itself.** The decode, the wiring, the signing and the linking are all verified here; the *visible* dot under a finger is only observable on a real arm64 device — exactly the boundary `native_render.ast` ships under.
- **Code generation for pre-existing code is untouched: 212/212** outputs are byte-identical to v0.23.13-dev (40/40 `build-elf`, 86/86 `build-obj`, 86/86 `build-so`). One new example ships with it — `examples/native_touch.ast` — which the baseline now enumerates in all three modes (261 recorded outputs), and which the previous release builds identically.

## v0.23.13-dev — `include`: a multi-file program stops retyping its own signatures (P3.4)

- **The question this release answers: "who checks that my `extern` matches the function I actually wrote?"** Nobody. Before this release, a two-file Aster program shared a signature by *retyping* it — `extern fn add2(n: i32) -> i32;` in `main.ast`, `fn add2(n: i32) -> i32 { … }` in `defs.ast` — and nothing in the toolchain ever compared the two. Get the arity wrong, or the return type, or the name, and the linker is silent, because it matches by name: the program links, runs, and returns garbage. The README said as much ("imports are resolved by name only"). `include "PATH";` at the top level now brings another file's declarations into this one, and what crosses is **the signature read out of the file that holds the body** — so it cannot drift, because it is not a second copy.
- **Declarations only, and that is the whole design.** A body and an initializer stay in the file that owns them: an included function becomes `external` with its body dropped, and an included global arrives as a name and a type with its initializer left behind. This is C's header model rather than C's "`#include` a `.c` file" trick, and the reason is the one above — a textual copy can drift, a declaration read from the definition cannot. It also means the two files still compile to two objects and still link, exactly as they do today; nothing about the object format, the linkers or the ABI changes.
- **The proof is byte-identity, not "the build succeeded".** `tests/include-checks.sh` builds the same program two ways — one file that writes `include "sub/defs.ast";` and one that hand-writes the two `extern` lines the include stands for — and requires the two objects to be **`cmp`-identical**. An `include` that did anything more or less than supply those declarations cannot pass. The suite also checks the symbol table directly: `add2` and `total` must be `UND` in `main.o`, which is what "the body stayed in the other file" looks like.
- **Paths resolve against the file that wrote them** (C's `#include` rule), not against the working directory, with `--include-dir DIR` overriding and an absolute path ignoring both. The test is adversarial about it: the build runs from a directory holding a **decoy** `sub/defs.ast` that is not valid Aster source, so a cwd-based resolution fails loudly instead of quietly compiling the wrong file. A path that resolves to nothing is an error that names the path it looked for, in the v0.23.9-dev diagnostic format.
- **A cycle is an error that names the chain; a repeat is a no-op.** Those two look identical if you only track "have I seen this file": a file reached through a cycle is *part-way through being parsed*, while one reached twice through a diamond is finished. So the parser keeps both a `done` set and a **stack**, shared by every sub-parser through an `IncludeState` that outlives them — and the cycle check runs **before** the `done` check, because checking `done` first makes every cycle look like a repeat (it did, during development: a self-include was silently accepted). The message prints the chain: `include cycle: "cyc-b.ast" -> "cyc-c.ast" -> "cyc-a.ast" -> "cyc-b.ast"`. A diamond — two files that both include a third — still compiles, which is the case the `done` set exists for.
- **A definition in this file supersedes the included declaration**, which is what makes "include the header, then define the functions" legal. Only an *included* declaration gives way: two definitions or two declarations this file wrote itself are still an error. An included file's `@embed` bytes are that file's business and do not come across, so including a file that embeds a resource does not silently copy the resource.
- **`-g` is unaffected, and the suite asserts it.** An included file contributes declarations and therefore no code, so it contributes no line rows either: linking the two `-g` objects yields one unit per file, each naming only its own lines, and `-g` still does not move a single byte of `.text`. That is also the check that would catch a future change letting a body — and with it another file's line numbers — across.
- **A version string with two homes is a version string that drifts.** The usage banner carried its own copy of the version and still read `v0.23.12-dev` while the binary was v0.23.13-dev; nothing caught it, because nothing looked. Both places now expand one macro, and a new `tests/version-checks.sh` asserts the banner, the README title, the newest `VERSION_HISTORY` entry and the presence of `VALIDATION-v<version>.md` all agree with `kVersion` — and that the version literal appears exactly **once** in the source.
- **Code generation for pre-existing code is untouched: 210/210** outputs are byte-identical to v0.23.12-dev (40/40 `build-elf`, 85/85 `build-obj`, 85/85 `build-so`). Two new examples ship with it — `examples/include_demo_defs.ast` (the definitions) and `examples/include_demo_main.ast` (the file that includes them) — which the old compiler cannot parse at all and which are therefore outside the comparison, and `include` is new syntax, so no existing source takes any of these paths.

## v0.23.12-dev — `.debug_line`: the debugger can find your source (P4.2)

- **The question this release answers: "I can read the disassembly — so which `.ast` line produced this instruction?"** Until now the answer was "count backwards by hand". Every executable Aster emitted carried no line information at all, so `lldb`, `gdb`, `addr2line` and a crash reporter could name an address but never a line, and `b main.ast:12` was not expressible. `-g` / `--debug-line` now emits a real **DWARF v4 `.debug_line`** table: one row per statement, at the instruction that statement begins at, naming the source file that produced it.
- **Where the rows come from.** v0.23.10-dev gave every `Expr` and `Stmt` a `line`/`col`, so the raw material was already there. `Codegen` gains a `lineRows` vector and one line at the top of `execStmt`: if line info is on and the statement has a line, record `{current instruction index, statement line}`. Because every nested body goes through `execStmt`, a row exists for every statement at every depth. `Function` gains a declaration position (the `fn` token, or the `extern` in front of it) so the **prologue** is attributed to the line that declares the function rather than to its first statement — without that, stepping into a function lands you on the body's first line while the frame setup has already run. Rows live beside the instructions and never influence instruction selection.
- **Why the encoder, and not a byte-copy of someone else's table.** A line-number program is a small state machine (`set_address`, `advance_pc`, `advance_line`, `copy`, `end_sequence`) over ULEB/SLEB operands, and the header carries `line_base`/`line_range`/`opcode_base`, `include_directories` and `file_names`. It is ~120 lines to write and it is the one part of the object file where hand-rolling is *safer* than copying: Aster knows its own statement boundaries, and the header's file entry points at the `.ast` source by name and directory, so `path_of()` needs nothing from `.debug_info` to resolve. Rows with `line==0` or an address past `.text` are dropped, and repeated addresses are collapsed — a zero-length statement must not produce a row that claims the next one's line.
- **The one genuinely new problem: an object file does not know its own address.** An executable can write final vaddrs directly; a relocatable `.o` cannot, because only the linker knows where its `.text` will land. So each `set_address` operand is written as **0** and its offset recorded as a patch site, and `.rela.debug_line` carries one `R_AARCH64_ABS64` (257 — a relocation type Aster had never emitted before) per site against a local `STT_SECTION` symbol for `.text`. Both linkers then raise every site to `textVaddr + objectTextOffset`. This is also what makes `link-obj` of two `-g` objects come out as **one unit per object**, each covering its own address range — a unit's rows are relative to a text base that only exists after the merge.
- **Additive only, and proven so.** Every new section (`.debug_line`, `.rela.debug_line`) is laid out *after* everything that already existed, and their section indices are allocated last, so no existing offset or index moves. Without `-g` the compiler takes none of these paths and emits the bytes it always did. The A/B agrees: **40/40** `build-elf`, **84/84** `build-obj` and **84/84** `build-so` outputs are byte-identical to v0.23.11-dev. Inside a single build, `-g` cannot change the code either, and the suite asserts it: `readelf -x .text` of a `-g` build is `cmp`-identical to the same build without `-g`.
- **Two independent readers, because a standard format is only worth emitting if something else can read it.** `tests/debugline-decode.py` is written for this suite — it walks the ELF64 section table by hand, runs the state machine, and prints `addr line path` with no pyelftools and no objdump in the loop. Where `llvm-dwarfdump` is installed it decodes the same file and the two must agree **row for row**; the suite decoder was separately validated against `gcc -g -gdwarf-4` output as an external control. The end-sequence address is additionally required to equal the end of `.text` exactly.
- **The assertion that matters is the line set, not the presence of a section.** For a source whose statement lines are known by inspection (`1 2 3 6 7 8 9 10 12` — blank lines, closing braces and non-statement declarations excluded), the decoded set of lines must be **exactly** that: every statement line appears, and no line that holds no statement does. A table that is merely non-empty, or one that attributes a statement to a neighbouring line, fails. Addresses must ascend and every one must land inside `.text`.
- **Coverage: `tests/debugline-checks.sh` [9/9], registered in `ci.sh`.** (1) off by default — no `.debug_line` in an elf, a PIE, an object or a shared object; (2) `-g` adds it and `.text` does not move; (3) every row names our file and a line in range, the line set is exact, and addresses ascend inside `.text`; (4) `llvm-dwarfdump` agrees row for row and the sequence ends at `text_end`; (5) PIE rows carry small, image-relative addresses with the same line set; (6) the object carries both `.debug_line` and `.rela.debug_line` with `R_AARCH64_ABS64` against `.text`; (7) a two-object link yields one unit per object, the second starting at or after the first ends, with per-file line assertions; (8) `.so` keeps the table; (9) **the suite must still be able to fail** — it `sed`-injects `s.line+1` into a *copy* of the source, builds that, and requires the line-set assertion to notice (`table has [1 3 4 6 8 9 10 11 13], source has [1 2 3 6 7 8 9 10 12]`). Step 9 also fails if the injection no longer applies, so the guard cannot quietly rot.
- **Cost.** 34 s per run (two compiler builds, one of them the mutant). Plumbing verified on every path that emits an ELF: `build-elf`, `build-pie`, `build-obj`, `link-obj`, `build-so` (both the static and the dynamic shared-object writer) and `link-so`.
- **Byte-level note:** all new sections and all section indices for them are appended after the existing layout, and the flag is off by default; every recorded output of v0.23.11-dev is byte-identical.

## v0.23.11-dev — a syntax fuzzer, and proof that it can still fail (P4.4)

- **The question this release answers: "the compiler crashed on a legal program and nothing in the suite caught it — how do we make that impossible to repeat?"** v0.23.10-dev's move-then-deref bug (six sites reading a moved-from `unique_ptr`) segfaulted the compiler on a negative literal, a `!`, and a `*p = v`. The strict build was clean, and the focused diagnostics suite passed, because neither exercised a unary prefix; only the full `ci.sh` caught it, across nine suites. This release adds the guard for that whole class of bug: `tests/fuzz-checks.sh`, registered in `ci.sh`.
- **One property, asserted over 2,000 inputs:** every input must either **compile** (exit 0) or be **rejected cleanly** (exit 1). Anything else — a signal, an abort, a timeout — is a crash. The corpus is generated by `tests/fuzz-gen.py` from a fixed seed, so a run is reproducible, and it is four kinds deep rather than a stream of random bytes: **fixed seeds** spelling every unary/assignment path that has crashed; **mutations** of real examples, half of them a *single* edit (nearly valid, which is what gets past the parser into Sema and codegen); **token soup** for the lexer; and **valid frames** filled with random statements — the kind that actually reaches code generation. On this release: **0 crashes, 76 inputs compiled**, and a 300-input subset also run through `build-obj --pic` and `build-so` (different codegen: PLT/GOT entries, relocations, a different ELF header) with 0 crashes.
- **Two guards keep the suite from becoming decorative.** (a) It asserts a **nonzero share of the corpus compiles** — a corpus where everything is rejected at the first token would report "0 crashes" while testing nothing past the lexer; the light-mutation kind is what lifted that share from 33 to 76. (b) Step 6 **re-injects the v0.23.10-dev bug into a copy of `src/aster.cpp`** (never the real source), builds it, and requires the fuzzer to crash it — 44 inputs do. A fuzzer that cannot fail is not evidence, so the zero in step 4 only means something because step 6 is red.
- **One thing the fuzzer had to be taught about itself.** Step 6 crashes a compiler on purpose, and a crashing process leaves a core file behind: the first runs dropped **139 core dumps (~39 MB) into the project root**, once per run, including every CI run — the suite was polluting the very workspace it was guarding. `ulimit -c 0` at the top of the script fixes it (verified: a full run now leaves 0 core files, and the crash detection is unaffected because that reads the exit status, not the core). Worth recording precisely because it is the failure mode of a *successful* test: the green run was the thing making the mess.
- **Cost, and why it is acceptable in the gate.** 34 s per run, which takes `ci.sh` from ~8 to ~8.5 minutes. `FUZZ_COUNT` / `FUZZ_SUBSET` / `FUZZ_SEED` are environment-overridable, so a developer can run 300 inputs locally or dial the seed to a different region of the space.
- **Byte-level note:** no code-generation path was touched — the only source delta is the version constant. This release adds tests, not behavior.

## v0.23.10-dev — semantic errors point at the line too (P4.1 completion)

- **The question this release answers: "v0.23.9-dev draws a caret under parser errors — so why does `unknown variable: missing at 2:12` still print one bare line?"** Because only the parser had a source position to give. The AST nodes carried none, so the semantic pass — which is where a type error is actually detected — could only fall back to a single-line message. This release threads source positions through the AST itself, and every semantic diagnostic now renders the same way a parse error does: `file:L:C: error: <message>`, the source line, and a `^` under the exact column.
- **How the threading works, and what it deliberately did not do.** Every `Expr` and `Stmt` node gained two unsigned fields (`line`, `col`); the parser fills them at construction time from the token that *introduces* the node — for a binary expression that is its left operand, for a unary prefix it is the operand, for a call or index it is the callee/array token, for a statement it is the statement's leading token. A single helper `loc(line, col, msg)` appends ` at L:C` to a message — or returns it unchanged when `line==0`, which is how a genuinely location-less error stays compact. Every throw site in the semantic pass and in the global-declaration path was wrapped with it. **No diagnostic string was edited**: the suffix is appended, never substituted, so the message text a `grep -F` assertion matches (e.g. `type mismatch initializing 'b': expected bool`) is printed verbatim, exactly as in v0.23.9-dev.
- **The regression this release survived, and what caught it.** The first cut of the parser changes moved each child into its parent (`z->a = std::move(x)`) and *then* read the child's position (`z->line = x->line`) — reading a moved-from `unique_ptr`, i.e. a null dereference. Six sites (deref `*`, address-of `&`, negate `-`, not `!`, and the two assignment-target statements) crashed the compiler with SIGSEGV, and they crashed it on *valid programs* — a negative literal, a `!`, a `*p = v`. The strict rebuild was clean and the diagnostics suite passed, because neither exercises a unary prefix; **it was `tests/ci.sh` that caught it**, as nine suites segfaulted (bool, struct, sema, wide-int, array-bounds, local-array, runtime-bounds, linker, object, plus both APK gates). The fix was to read the position before the move (or from the new owner afterwards). This is the third release in a row where the one-command CI gate earned its keep: a change can compile warning-free, pass its own focused suite, and still be broken.
- **Coverage.** `tests/diagnostics-checks.sh` now has 6 checks: the original four (parse-error caret, message text preserved, non-first-line realignment, one-line fallback for location-less errors) plus a new **semantic caret** check — `let ok: bool = 5;` must print the `type mismatch initializing 'ok': expected bool` text, echo line 2, and align `^` to the column Aster itself reports — and a check that the fall-through diagnostic for `let x: i32 = 1;` (no return) stays exactly one line.
- **Byte-level note:** only the version constant and the JAR-manifest `Created-By` string changed; semantic errors abort compilation, so successful-compilation artifacts (`.text`, `.so`, APK payload) are unaffected and byte-identical to v0.23.9-dev.

## v0.23.9-dev — errors now point at the line (P4.1)

- **The question this release answers: "the compiler said `at 1:27` — but which `1:27`, and what does the code actually look like there?"** Previously every parser/lexer diagnostic printed only `L:C` and a message; you had to open the file yourself to see the offending text. Now those diagnostics also echo the source line and draw a `^` caret under the exact column, so the mistake is visible in the terminal. Semantic errors that did *not* already carry a location stay compact (a single line) — threading source positions through the AST is a deliberate follow-up, not part of this change.
- **Design, and why existing tests did not move:** the location was already encoded as a trailing ` at L:C` suffix on every message. The top-level handler now parses that suffix and renders `file:L:C: error: <message>` followed by the source line and caret. The message text itself is printed **verbatim** (suffix included), so every `grep -F` assertion in the suite (e.g. `error-checks.sh`, `bool-checks.sh`) keeps passing unchanged. This is a zero-intrusion change: no diagnostic string was edited, no throw site touched.
- **Coverage:** new `tests/diagnostics-checks.sh` verifies (a) the original message text is preserved, (b) the offending source line is echoed, (c) the `^` is aligned to the column Aster itself reports (parsed back out of the `file:L:C:` prefix, so the test is column-agnostic), (d) a non-first-line error still reports the right line and realigns, and (e) a non-located semantic error prints exactly one line.
- **What changed in `src/aster.cpp`:** added a source-line cache (`setSourceCache`) populated at the two AST compile entry points (`build-elf`/`build-pie`/`build-obj`/`build-so` and the `build-apk` `.ast` path), a `reportError` renderer, and rewired the single top-level `catch` to call it. Strict `-Werror` rebuild is clean.
- **Byte-level note:** only the version constant and the JAR-manifest `Created-By` string changed; generated code (`.text`, `.so`, APK payload) is byte-identical to v0.23.8-dev.

## v0.23.8-dev — one command proves the whole thing still works (P4.3)

- **The question this release answers: "did my change just break something, and how do I find out without running thirty shell scripts by hand?"** Aster's delivery discipline is already strict — a warning-free `-Werror` build, three layers of per-feature tests (negative / structural / qemu), byte-level A/B against the previous release, v1+v2 APK verification, and a written validation report. The gap was that *running* all of it was a manual ritual. `tests/ci.sh` is the one command that performs it end to end and exits non-zero the moment anything slips.
- **`tests/ci.sh` is the gate; it is not a new feature with its own tests.** It orchestrates what already exists: a strict compiler build, every test suite as a black box, and an APK validation gate. Nothing about code generation changes in this release — the only source edits are the version constant (see below) and the added script — so this version is, byte for byte, the same compiler v0.23.7-dev was, now with a button to prove it.
- **Step 1 — the build is the first thing that can fail, and it fails loud.** `ci.sh` compiles `src/aster.cpp` with `-std=c++17 -O2 -Wall -Wextra -pedantic -Werror`. A single warning is a hard error under `-Werror`, so "compiles cleanly" is enforced by the script, not hoped for. If the build fails, `ci.sh` prints the error and exits 1 before any suite runs.
- **Step 2 — every suite runs, and every suite gets a verdict.** `ci.sh` walks a fixed list of `*-checks.sh`, `*-structural.sh`, and `e2e-*.sh` suites. Each is invoked as a black box: exit 0 with a `SKIP` line in its output is counted as **SKIP** (a real, reported skip, not a hidden pass); exit 0 otherwise is **PASS**; non-zero is **FAIL**, and `ci.sh` keeps going so *all* suites are judged before it reports — one failing suite never hides behind another. The per-suite log is kept, and a FAIL prints the tail so the cause is visible without re-running.
- **The e2e suites are architecture-aware, and that is deliberate.** The end-to-end C-ABI suites compile a C host program that links Aster's AArch64 output and then run that host **natively**. So `HOSTCC` must emit binaries runnable on the machine running CI. `ci.sh` picks `HOSTCC` from the host architecture: on an AArch64 runner it uses the AArch64 toolchain so the e2e suites actually execute; on any other architecture (e.g. the x86_64 sandbox here) it defaults to `cc`, and the suites' own probe then **skips them cleanly**. The result is honest on both: full e2e coverage on a real AArch64 runner, no false red on a foreign one. (`HOSTCC=aarch64-linux-gnu-gcc` is honoured if you pass it; it only "fails" on a non-AArch64 box because those particular suites exec the AArch64 host directly — which is exactly the case the probe is meant to skip.)
- **Step 3 — an APK gate that does not need HOSTCC.** Independent of the suites, `ci.sh` builds two demo APKs (`examples/native_render.ast` and `examples/icon_text_demo.ast`) and verifies each two ways: `python3 tests/validate_apk.py … --label-literal` (manifest/cross-checks against `resources.arsc`, no `openssl` required) and `./aster verify-apk …` (the full v1+v2 chain: ZIP CRCs, JAR digests, PKCS#7, Signing Block, chunked content digest, RSA over signed-data). Neither step touches `HOSTCC`, so this gate runs on **every** runner, including the x86_64 sandbox — it is the part of "validate_apk" the plan calls for that needs no device or cross toolchain.
- **One small design note on the gate.** The gate is a shell function `gate_apk(name, src, pkg, lib, label, …extra)` so adding another demo later is a one-line call; it builds into the run's scratch dir with a per-run debug key (`--keystore-dir`), validates, verifies, and reports PASS/FAIL with the relevant log tail on failure.
- **Coverage / result on this runner.** `sh tests/ci.sh` here (x86_64) ends with **42 passed, 23 skipped, 0 failed (65 checks)** and `CI_EXIT=0`. The 23 skips are the e2e C-ABI suites (expected on a non-AArch64 box — they run on an AArch64 runner). The 42 passes cover the full AArch64-only suite set (compiled with `g++`, executed under `qemu-aarch64` via `tests/run-aarch64.sh`) **plus both APK gates**. `tests/smoke.sh` is untouched and remains the curated quick gate; `ci.sh` is the comprehensive one.
- **Regression.** Strict build (`-std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror`): zero warnings. `tests/ci.sh`: 42 passed / 23 skipped / 0 failed. **Code generation is unchanged** from v0.23.7-dev: the only source delta is the version constant — `kVersion` (line 23) and the `kUsage` string (line 3810) — plus the new `tests/ci.sh`; no emitted ELF/SO/APK byte is affected, so the v0.23.7-dev artifacts remain byte-identical and the existing `apk-checks` / `signing-checks` / `resource-table-checks` suites still pass. The shipped `icon-text-demo.apk` is therefore byte-for-byte the same APK v0.23.7-dev produced.

## v0.23.7-dev — a real resource table, and `@embed` for everything else (P2.2 follow-up)

- **The question this release answers: "can we skip `resources.arsc` and put the resources in one `.so`?"** No — for the resources the *Android framework* reads. `android:icon` and `android:label` are **resource ids** (`0xpptteeee`), not paths and not strings, and the id → value mapping lives in exactly one place. A resource the table does not hold resolves to 0: the app installs, `logcat` stays quiet, nothing crashes, and the launcher shows a generic icon under a blank name. There is no signal to debug from. Packing bytes into the `.so` does not help, because nothing looks there. **The way out is to make the table real, not to delete it** — which is what this release does — and to open a *second* path for the resources the program reads itself.
- **`resources.arsc` stops being "the icon's table" and becomes a table.** `ARSC::Table` holds entries (`type`, `name`, `value`, `isFile`) in insertion order plus the distinct type names in type-id order, and `Table::resId(type, name)` computes `(0x7f << 24) | ((typeId + 1) << 16) | entryIndex`. `build()` emits one `ResTable_typeSpec` and one `ResTable_type` per type. So the manifest no longer *agrees* with the table about what `0x7f020000` means — it **asks** the table. The delivered APK now carries two types and two entries; a build with `--string greeting=Hello --string app_subtitle="Two words"` carries four, at `0x7f010000 drawable/ic_launcher`, `0x7f020000 string/app_name`, `0x7f020001 string/greeting`, `0x7f020002 string/app_subtitle`.
- **The two kinds of entry are the same bytes on the wire, and that is the point.** Both are a `Res_value` with `dataType TYPE_STRING (0x03)` and a `data` that indexes the global string pool. The difference is only what that string *is*: a `drawable`'s value is a path inside the APK that `AssetManager` opens; a `string`'s value **is** the value, and there is nothing to open. Arsc is not "a table of files" — it is a table of values, and a file path is just one kind of value it can hold.
- **`android:label` is no longer a literal in the manifest.** It is a `TYPE_REFERENCE` to `string/app_name`, and the `--label` text lives in the resource table only. The bytes prove it: the manifest shrank from 1,560 to **1,544** (the literal left the string pool) while `resources.arsc` grew from 580 to **740**. `AXMLPrinter` renders `android:label="@7F020000"` on both `<application>` and `<activity>`, and the string "Aster Native" does not appear in `AndroidManifest.xml` at all. One name, one place — which is the whole reason resource tables exist.
- **`--string NAME=VALUE` (repeatable)** adds inline string resources. Names are validated (letters, digits, `_`, `.`; not starting with a digit) and duplicates are rejected at the command line, so the table cannot be built with two entries fighting over one id.
- **`@embed("path")` / `@embed_len("path")` — the second path.** This closes a genuine gap: there was no syntax that puts arbitrary bytes into a program. `@embed` reads the file **at compile time** and yields the address of its bytes in `.rodata` (a `ptr`); `@embed_len` folds to the byte count **as a compile-time constant**, so it works as an array bound or a global initializer. Relative paths resolve against the **source file's own directory** — C `#include` rules — so a source file finds its neighbours no matter where the compiler is invoked from; `--embed-dir` overrides the base, and an absolute path ignores both. The same path embedded twice is embedded **once** (blobs are interned in a `std::map`, deliberately not a `vector`, because a reference has already been handed out and a vector would move it). Errors are specific: a missing file names both the path written and the path it resolved to, a directory and an empty file get their own messages (a zero-byte resource is almost always the wrong path), and >16 MiB is refused.
- **One consequence worth calling out: `let g: ptr = @embed(...)` needed a rule relaxed.** The run-time initializer rejected any pointer-yielding initializer outright, which made a global embed impossible even though the same expression worked inside a function. The rejection is now conditional — a pointer-yielding initializer is refused only when the target is **not** a `ptr`. A global embed is initialized by `__aster_init` before `main`, which the qemu run proves (checksum 159, matching python).
- **A `ptr` is not a byte pointer.** `p[i]` is `*(p + i*8)`, so walking embedded bytes is `load_u8(p + i)`. Getting this wrong costs an afternoon: the first global-embed checksum came out 95 instead of 71.
- **Coverage.** Two new suites, both registered in `smoke.sh`. `tests/embed-checks.sh` [6/6]: 9 source guards, 10 rejections, byte-level `.rodata` comparison against the source file, dedup evidence (three `@embed` of two files → 15 rodata bytes, one copy each), a build from `cwd=/`, `--embed-dir`, `build-so`/`build-obj --pic`, qemu runs (global checksum 159, a function-local embed agreeing, `@embed_len` as a constant = 114, a NUL/`0xFF` round-trip = 255, an asset inside a `.so`), and four compiler mutations (off-by-one length, no dedup, an appended NUL, ignoring `--embed-dir`). `tests/resource-table-checks.sh` [5/5]: 9 guards, a 2-type / 4-entry APK re-derived by **an independently written arsc walker** (every typeSpec/type chunk, every entry, id order, a drawable value that must be a path in the APK, a string value that must not be, no duplicate pool strings), 8 `--string` rejections, and three compiler mutations — label as a literal, label pointing at the icon, one type instead of two. `validate_apk.py` gains **[4d]**, which resolves `android:label` through the table.
- **External witnesses.** androguard's `ARSCParser` resolves all four ids of the test APK by name (`0x7f010000 → drawable/ic_launcher`, `0x7f020000 → string/app_name`, `0x7f020001 → string/greeting`, `0x7f020002 → string/app_subtitle`); `AXMLPrinter` renders the label as a reference. No aapt, no apksigner, no NDK.
- **Sizes.** Payload 31,785 → **31,929** bytes (+144: +160 in `resources.arsc`, −16 in the manifest); the APK on disk is still **34,554** bytes, because the growth landed in alignment padding that was already there. `MANIFEST.MF` still covers all 7 entries, so the v1 signature is unaffected.
- **Regression.** Strict build (`-std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror`): zero warnings. `tests/smoke.sh`: **255 PASS / 0 FAIL** (215 for v0.23.6-dev, 251 before the demo suite). Code generation untouched: **249/249** recorded outputs byte-identical to the v0.23.5-dev baseline (`icon_text_demo.ast` adds three more, also byte-identical by construction). `example-nativeapp.apk` rebuilt and re-validated end to end (`validate_apk.py` ALL CHECKS PASSED, `aster verify-apk` OK v1 + v2).
- **A demo that puts both halves on screen at once (v0.23.7-dev, same release).** `examples/icon_text_demo.ast` is a NativeActivity that draws a **48×48 RGBA icon** and **three lines of bitmap text**, every byte of which comes from `@embed`: `demo_assets/icon48.bin` (9216 bytes), `demo_assets/font8x8.bin` (760 bytes = 95 glyphs of 8 rows × 8 bits), and three `.txt` files whose lengths arrive as `@embed_len` constants so the text can be centred. Two design decisions are worth recording. **Aster has no shift and no bit operators**, so "is bit `col` of this glyph row set?" is spelled with division and modulo — `p = 128 / 2^col`, then `(byte / p) mod 2` — and that four-line `glyph_bit` is the whole font renderer. **The drawing is a pure function**, `render_rgba(pixels, w, h, stride)`, with the NDK kept to a thin glue layer; that is what makes the frame checkable with no device in the loop. `tests/icon-text-host.c` `dlopen`s the `.so`, `calloc`s a buffer, **pre-fills it with magenta** so a pixel Aster forgets is counted instead of reading as a dark background, calls `render_rgba` under qemu, and writes a PPM; the pixel census is asserted (magenta 0, icon plate > 12000 px, white title > 1500 px, grey body > 1500 px), and `PREVIEW_OUT=…` turns the frame into a PNG. `tests/icon-text-demo-checks.sh` [5/5] wraps it: strict build, `build-so`, byte-level confirmation that all five assets are in the object **exactly once**, the render census, and `build-apk` → `validate_apk.py` → `verify-apk` with the assets re-found inside `lib/arm64-v8a/libicontext.so` and the app name proven absent from `AndroidManifest.xml`. The APK carries 4 resources at **876 bytes** of `resources.arsc` (`drawable/ic_launcher`, `string/app_name` = "Aster 图标文字", `string/app_subtitle`, `string/greeting`) — the name in the table, the picture in the `.so`, and nothing duplicated.
- **The app name is spelled out in the manifest by default; `--label-as-reference` asks for the aapt spelling.** Reported from use: a third-party APK viewer showed a **blank app name** for v0.23.7-dev’s APKs while the name displayed fine once installed, and the v0.23.6-dev ones were fine. The cause is the release’s own change — `android:label` was a `TYPE_REFERENCE` to `string/app_name`, and resolving it means opening `resources.arsc`. The framework does that on install; a viewer that parses the binary manifest and stops there does not, and shows nothing. Both spellings are valid AXML and both resolve on a device, so the default is now the one **every** consumer can read — the `TYPE_STRING` — and `--label-as-reference` writes the reference for anyone who wants the name to live in exactly one place. `res/` is untouched either way: **`resources.arsc` comes out byte-identical**, `string/app_name` is still there, and `validate_apk.py` [4d] now accepts either spelling and then fails if the manifest and the table disagree — so the two cannot drift apart. `--label-literal` / `--label-reference` pin the check to one spelling, which is how the suite proves the flag really changes the bytes. The mutation that used to be "label as a literal" is now **the literal drifting away from the table**, which is the failure mode the one-place argument actually warns about. Covered by `tests/resource-table-checks.sh` [6/6].
- **Building it also exposed a clang-only build failure, now fixed.** Termux's `c++` is clang++, and clang's `-Wunused-function` fires on an **inline** function that nothing calls, where gcc's does not: four of the seven `Ty` comparison operators were unused in this release and `-Werror` turned that into four errors, so the compiler would not build there at all. They are marked `[[maybe_unused]]` rather than deleted — the comment above them says both argument orders are spelled out deliberately, and which ones a release uses varies. Proof that the fix is inert: a **clang-built `aster` produces 252/252 outputs byte-identical** to the gcc-built one and to the v0.23.5-dev baseline.
- **`validate_apk.py` no longer fails when `openssl` is missing — and, more to the point, no longer needs it.** The v1 PKCS#7 signature was verified *only* by shelling out to `openssl smime -verify`, so on a machine without it (a bare Termux install) a perfectly good APK was reported as `FAIL: openssl smime -verify failed` plus `FAIL: unexpected cert subject: ''`. That was the validator confusing a missing witness for a broken artifact. The check now runs **in-process**: the signer's certificate rides inside `CERT.RSA`, so its RSA public key is lifted out of the DER and `pow(sig, e, n)` verifies the signature with nothing but the stdlib — over `signedAttrs`, whose `messageDigest` attribute is checked against `SHA-256(CERT.SF)`, which is what PKCS#7 actually signs. The certificate subject is read out of the same DER instead of being asked from `openssl` (this also fixed a latent bug: `AttributeTypeAndValue`'s value is a bare `UTF8String`, not a `SET` — the `SET` is the RDN one level up — so the first attempt read a subject shifted by two bytes). `openssl` stays, as a second opinion; when it is absent the run reports `SKIP` and still ends in ALL CHECKS PASSED. `signing-checks.sh` [9b/10] keeps the in-process path honest: the real signature verifies, a flipped byte in `encryptedDigest` is rejected, and a modified `CERT.SF` is rejected via the `messageDigest` attribute.
- **Two usability changes fell out of the same exercise.** `PREVIEW_OUT` no longer needs Pillow — the PNG is written with `zlib` and `struct` alone, so the preview works on a bare `pkg install python`. And `APK_OUT=…` copies the APK out of the scratch directory before it is cleaned up, which is how you get a file you can tap. `docs/TERMUX.md` is the phone-side walkthrough: the sources, every command, installing, and a troubleshooting table.

## v0.23.6-dev — launcher icon: a self-encoded PNG and a generated resource table (P2.2)

- **Backlog item P2.2 read "launcher icon in the manifest + a minimal embedded
  PNG", which undersells it by one file.** `android:icon` is not a path, it is a
  **resource id** (`0xpptteeee`: package, type, entry). The mapping from that id
  to a file exists in exactly one place — `resources.arsc` — and `AssetManager`
  reads that table, not the ZIP directory. Ship the PNG without the table and
  the id resolves to 0: the app installs, `logcat` stays quiet, nothing crashes,
  and the launcher shows the generic Android icon. It is the most expensive
  class of bug there is, because there is no signal to debug from. So this
  release is really **two generators Aster did not previously have** (a PNG
  encoder and a binary resource table) plus one attribute whose data type has to
  be right.
- **`res/drawable-nodpi/ic_launcher.png` is Aster's own PNG.** 192×192,
  **bit depth 2 / colour type 3** — a three-entry palette (indigo plate `283593`,
  white glyph, transparent) with a `tRNS` chunk carrying the alpha. IHDR, PLTE,
  tRNS, IDAT and IEND, each with the standard CRC-32, and an IDAT holding
  `78 01` + one **stored** (uncompressed) deflate block + the adler32 trailer.
  Every scanline uses filter 0 (None), which is the one filter with no neighbour
  arithmetic to get subtly wrong. **9,512 bytes.** The first version wrote
  32-bit RGBA — the same picture cost **147,726 bytes** and pushed the APK from
  26 KB to 170 KB. Two bits per pixel is enough for a three-state image and it
  keeps a real alpha channel, which is what a launcher icon actually needs.
- **`resources.arsc` is a from-scratch `ResTable`.** One `ResTable_header`
  (type `0x0002`, `packageCount` 1), a global UTF-8 string pool, one
  `ResTable_package` (`0x0200`, id `0x7f`, 288-byte header), a type pool
  (`"drawable"`), a key pool (`"ic_launcher"`), a `ResTable_typeSpec` (`0x0202`)
  and a `ResTable_type` (`0x0201`) whose `Res_value` is `TYPE_STRING` (`0x03`)
  pointing at `res/drawable-nodpi/ic_launcher.png`. Three details decide whether
  a reader accepts it: `ResTable_type.headerSize` is `20 + config.size` and
  aapt writes **`config.size = 56`** for the default configuration; `entriesStart`
  must point *past* the per-entry offset array (`headerSize + 4 * entryCount`),
  not at the chunk header; and the string-pool length is a two-byte varint read
  as `((first & 0x7F) << 8) | second`, so the high bits go in the *first* byte.
- **`android:icon` is written as `TYPE_REFERENCE` (0x01), and this matters more
  than it looks.** `TYPE_INT_HEX` (0x11) stores the identical 32-bit value, so a
  hex dump of the manifest cannot tell them apart — but only `0x01` makes the
  framework resolve the id. Wrong choice, and you get the silent-default-icon
  failure again, this time with a manifest that looks right byte for byte. The
  validator asserts the data type explicitly, and one of the five mutations
  flips it to `0x11` to prove the assertion has teeth.
- **The icon is part of the package, not an option.** There is no `--icon` flag:
  a launcher entry with no icon is the bug this release exists to remove, and
  `res/drawable-nodpi` keeps the bitmap exact rather than letting Android
  pre-scale it for a density. Adding two entries grew the deliverable APK from
  25,838 to **31,785 bytes** (7 entries), and `MANIFEST.MF` from 2 to 4
  entries so the v1 signature still covers everything.
- **One real bug found by rendering the picture instead of measuring it.** The
  glyph grid mapped a pixel to a cell with `(x - pad) / cell`, and C++ truncates
  towards zero — so every `x` in `[pad - cell + 1, pad]` produced cell **0**,
  stretching the leftmost column 17px further left than the rightmost column
  reaches right. The letter sat off-centre in an otherwise perfectly square
  icon, and every structural check passed. Fixed with an explicit `x >= pad`
  guard, and locked down by asserting the white pixels' bounding box is
  symmetric (`minX + maxX + 1 == w`): the old code gives `x[7,167]` in a
  192-wide image, the new one `x[24,167]`.
- **Coverage.** New `tests/icon-checks.sh` [6/6], registered in `smoke.sh`:
  source guards; a build validated end to end; a second, independently written
  byte-level reader of both new files (its own `resources.arsc` walk, its own
  zlib PNG decode, the rendered 16×16 glyph compared against a literal, and the
  centring invariant above); **five compiler mutations**, each a different way to
  ship an invisible icon — no `resources.arsc` at all, a `Res_value` that is not
  `TYPE_STRING`, the attribute as `TYPE_INT_HEX`, broken chunk CRC-32, and a
  table pointing at a file that was never added; and two external witnesses.
  Mutating the *compiler* rather than a finished APK is the only mutation that
  says anything here, since every APK entry is covered by both signatures.
  `validate_apk.py` gains sections **[4a]** (the reference attribute, including
  the data type), **[4b]** (a self-contained `resources.arsc` parser that
  resolves the id to a path) and **[4c]** (a self-contained PNG decoder: chunk
  CRCs, IHDR, palette/`tRNS`, and the inflated scanlines).
- **Independent witnesses, none of them involved in producing anything.**
  androguard 4.1.4's `ARSCParser` resolves `0x7f010000` to
  `drawable/ic_launcher` in the right package; Pillow decodes the PNG as
  `mode P`, `192×192`, three distinct colours, corner alpha 0. `openssl`,
  `aarch64-linux-gnu-gcc` and `qemu-aarch64` keep their usual roles. No aapt,
  no d8, no apksigner, no NDK.
- **Byte identity.** Code generation is untouched: **249/249** outputs of the 83
  examples (build-so, build-elf, build-obj --pic) are byte-identical to
  v0.23.5-dev, checked compiler binary against compiler binary. Only the APK
  changes, and only as described: the packaged `.so` is the same 17,824 bytes,
  the manifest grows by 36 (the one attribute), and the two new entries appear.

## v0.23.5-dev — structs: nominal composite types with a real AAPCS64 ABI (P3.3)

- **Aster can now name a composite.** `struct Point { x: i32, y: i32 }` declares a
  type; `let p: Point = Point { 3, 4 };` makes one, field by field; `p.x` reads a
  field and `p.x = 5;` writes one; `let q: Point = p;` copies the whole value.
  Four questions were settled up front and the answers drive the whole design:
  structs travel by value under the **full AAPCS64** rules (including the hidden
  X8 result pointer), **nesting is supported** (a field may be another struct,
  declared earlier), pointers to structs are a distinct type **`ptr<S>`** reached
  with **`&p`**, and **aggregate literals** (`Point { x: 1, y: 2 }`) exist.
- **Types are nominal.** Two structs with identical layouts are different types:
  `fn g(q: Q)` rejects a `P`, and `let q: Q = mk()` where `mk` returns `P` is an
  error. A struct is a value but deliberately not an integer — `p + 1`, `p == q`
  and `if (p)` are all rejected, each with its own message, rather than being
  given a meaning nobody asked for.
- **Layout is AAPCS64, computed once and shared.** `layoutStruct()` walks the
  fields, aligning each to its own alignment and padding the struct to its
  widest; a nested struct contributes its own size and alignment, computed
  recursively. The result is checked **byte for byte against a C compiler**:
  `tests/struct-checks.sh` [5/8] gives Aster and C the same struct and the same
  initializer and compares the images, including the padding bytes.
- **Three size classes cross a call, and both sides agree because they share one
  function.** `layoutArgs()` produces the assignment of arguments to registers
  and stack slots, and the caller and the callee both call it — the two halves
  cannot drift apart the way two hand-written loops would:
  - **≤ 8 bytes** — one general-purpose register.
  - **9..16 bytes** — two consecutive registers; returned in `x0`/`x1`.
  - **> 16 bytes** — the caller makes a copy in the outgoing area and passes its
    **address** (an 8-byte slot, even when the argument itself lands on the
    stack); a >16-byte result comes back through the buffer whose address the
    caller puts in **X8**, which the callee parks in its frame immediately
    because X8 is caller-saved scratch and a nested sret call would clobber it.
- **Two things the ABI does *not* do, both settled by asking GCC rather than
  remembering.** Composites are **not** padded to an even-numbered register —
  not even when the struct itself is 16-byte aligned. `aarch64-linux-gnu-gcc`
  13.3 at `-O0` puts `s1` in `x1/x2` and `s2` in `x3/x4` for
  `f4(int a, struct T s1, struct T s2)` (`struct T` = 12 bytes, align 4), and
  puts an `__attribute__((aligned(16)))` 16-byte `A16` in `x1/x2` for
  `h(char c, struct A16 s)` — straight from the next free register in both
  cases, with no rounding. Aster does the same and `tests/struct-checks.sh` runs
  the `f4` signature (`pairalloc.ast`); the `A16` half is GCC-only evidence,
  since Aster has no way to declare a 16-byte-aligned struct, and it is the case
  where a reader of the AAPCS64 text would most expect rounding. And the stack
  begin at the stack pointer **as the callee sees it**, so the caller's copies
  and the sret buffer — which have no fixed home, since their addresses travel
  in registers — sit *above* the stack area, not below it.
- **A struct is a memory value, so it moves through the frame.** A local struct
  takes `ceil(size/8)` eight-byte slots; a parameter arrives either in registers
  or as a copy the prologue makes from the address it was handed; a >16-byte call
  result with no address of its own (`use(mk(5))`) is staged in the scratch grid
  and copied out with the other composites. `emitStructCopy` does the byte
  movement, `emitStructStore` materializes a value into memory (literal field by
  field, anything else by copy), and `emitStructAddr` is the single place that
  answers "where does this struct live".
- **Global structs** are laid out like any other object: a constant initializer
  lands in `.data`, an all-zero one in `.bss`, and a nested aggregate is folded
  field by field into the bytes its own layout owns. A `ptr` field cannot be
  given a constant value and is rejected rather than silently zero-filled.
- **Four bugs found and fixed while testing, not by reading.** (1) `addImm` only
  reaches 4095, and the argument scratch area and the return buffer both sit
  above it — `emitAddOff` now takes the offset in chunks. (2) An aggregate
  literal stored its **destination register's old value** into the save slot
  instead of the destination, so a nested literal wrote through a garbage
  pointer (SIGSEGV). (3) Stack arguments were placed below the composite copies
  instead of at SP+0. (4) `use(mk(5))` — a >16-byte call result passed by value —
  had no address to hand over, so its bytes are now staged in the scratch grid.
- **`tests/run-aarch64.sh` had a latent detection bug.** Its ELF sniff assumed
  `EI_OSABI == 0`, which is true of Aster's own output and false of anything
  glibc linked (3), so an AArch64 host program was exec'd natively and failed
  with "Exec format error" on any other host. Only the class, endianness,
  version and `e_machine` are read now.
- **Coverage.** New `tests/struct-checks.sh` [8/8], registered in `smoke.sh`:
  source guards, a 20-case rejection matrix, the proof that every pre-existing
  example still compiles byte for byte, the C layout comparison, qemu runs of all
  three size classes in both directions plus nesting / `ptr<S>` / `&` /
  whole-struct copy / globals / a 9th-argument composite / call-result arguments,
  and a bit-level check that a >16-byte return really goes through X8 while a
  12-byte one really comes back in `x0`/`x1`. New `tests/e2e-c-struct.sh` links
  `examples/c_struct_abi.ast` against a C host **statically** and runs 15
  assertions in both directions; it skips (exit 0) without an AArch64-capable
  `$HOSTCC`.
- **Byte identity.** The 246 outputs the 82 pre-existing examples produced before
  this release are **unchanged**, one sha256 at a time; the golden file grows to
  249 lines only because the new `examples/c_struct_abi.ast` was added.

## v0.23.4-dev — signing keys as input: `aster keygen`, debug/release modes, `aster verify-apk`, self-verification (P2.5)

- **The signing key is no longer a constant.** Until now every APK Aster produced was signed with one RSA key compiled into `src/aster_apk_key.h`, so two developers' APKs carried the same identity and nobody could ship under their own. Signing now takes a `SigningKey` chosen at build time, and Aster ships with **no key of its own**: `src/aster_apk_key.h` is deleted.
- **`--sign-mode debug` (default)** uses the project's own key: `aster keygen` generates an RSA 2048/3072/4096 key with a self-signed X.509 v3 certificate into `<project>/.aster/debug.key.pem` + `debug.crt.pem` (plus a `.gitignore` holding `*`), and a build generates one on first use. **One key per project**, not per machine and not per build — two projects get two identities, and rebuilding a project does not rotate its key (which would break upgrades).
- **`--sign-mode release --keystore <key.pem> --cert <cert.pem>`** uses your key and **fails closed**: without both options the build stops with "a release key must be yours; Aster will not invent one for you" instead of quietly falling back to a debug key. A release build that silently used a generated key would be indistinguishable from a correctly signed one.
- **Key material is read, not assumed.** PEM or raw DER, PKCS#8 or traditional PKCS#1 private keys, X.509 certificates — so anything `openssl` or `keytool` wrote is used directly. An encrypted PEM is rejected with a message telling you to decrypt it first. `--keystore-dir` picks where debug keys live (default: `$ASTER_KEY_DIR`, else the nearest ancestor of the working directory holding `.git/` or `.aster/`, else the working directory).
- **Every loaded key is self-checked.** `keySelfCheck()` proves the certificate carries the private key's public half and then signs and verifies a probe, so a mismatched key/certificate pair fails immediately ("the certificate's public key does not match the private key") instead of producing an APK that installs nowhere. This needed `minimalBE()`: the same modulus is a 257-byte DER INTEGER (a `00` prefix because its top bit is set) and a 256-byte PKCS#1 value, and comparing them raw reports a false mismatch.
- **Aster can now verify, not only sign.** `rsaVerify()` is the mirror of `rsaSign()` — left-pads to the modulus width, rejects a signature of the wrong length or `>= N`, and compares the whole recovered block.
- **`aster verify-apk <app.apk>`** re-derives the entire v1 + v2 chain: ZIP structure and every entry CRC, MANIFEST.MF and CERT.SF digests, the PKCS#7 signature over `signedAttrs`, the Signing Block's framing and ID-value pairs, the chunked content digest over entries + Central Directory + EOCD, and the RSA signature over signed-data.
- **`build-apk` verifies the APK in memory before writing it.** The same `Verify::verify()` used by `verify-apk` runs on the bytes about to be written; on failure nothing reaches the disk and the failure log is printed. `--no-verify` bypasses only the check — never the signing.
- **Two encoding bugs found by making Aster read what it writes.** `b64()` dropped the final byte whenever `len % 3 == 1`, which truncated the generated private-key PEM by one byte (1215 instead of 1216) — invisible to `openssl rsa` but fatal to `openssl asn1parse` and to Aster's own loader. The APK Signing Block's ID-value pairs use a **64-bit** length prefix while the pairs nested inside a v2 block use a **32-bit** one; the reader used 32 bits for both, and each pair's value is itself length-prefixed and needed one layer unwrapped.
- **Coverage.** New `tests/signing-checks.sh` [10/10], registered in `smoke.sh`: `openssl` reads back what `keygen` wrote, `keygen` refuses to overwrite without `--force`, debug keys are per-project and distinct, release fails closed three ways, a release APK carries the developer's own certificate (checked with `openssl pkcs7`), mismatched pairs are rejected, PKCS#1 + raw DER load, `verify-apk` accepts good and rejects tampered APKs, and bad options are refused. `tests/apk-checks.sh` gains guards that no key material is compiled in and that the compiler mutation is caught by Aster's own verifier before the file is written. Full smoke: **152 PASS / 0 FAIL**. Codegen untouched: **204/204** outputs byte-identical to v0.23.3-dev.
- Structs (P3.3) move to **v0.23.5-dev**.

## v0.23.3-dev — APK v2 (APK Signing Block) signatures, v1 retained (P2.1)

- **`build-apk` now dual-signs.** An `APK Sig Block 42` is inserted between the
  last ZIP local entry and the ZIP Central Directory, carrying one APK Signature
  Scheme v2 signer. v1 (JAR/PKCS#7) signing is unchanged and kept, so the same
  APK installs and verifies on every Android version: pre-7.0 reads only v1,
  and 7.0+ prefers v2 and ignores v1.
- **Signing Block framing (all little-endian).** `uint64 size` (excluding
  itself), a sequence of `uint64`-length-prefixed ID-value pairs (`uint32` ID
  plus value), the same `uint64 size` again, then the 16-byte magic. v2's ID is
  `0x7109871a`. The size field is `pairs + 24`, so a reader can walk backwards
  from the Central Directory — which is exactly how Android finds it.
- **V2 block contents.** One signer, matching apksig byte for byte: `lp(lp(signer))`
  wrapping `lp(signedData) lp(signatures) lp(publicKey)`, where `signedData` is
  `lp(digests) lp(certificates) lp(attributes) lp(<empty>)` and each
  digest/signature is a `uint32` algorithm ID plus length-prefixed bytes.
- **Algorithm `0x0103`** = RSASSA-PKCS1-v1_5 with SHA2-256 over chunked SHA-256
  content. Chosen over `0x0101`/`0x0102` (PSS) because PKCS#1 v1.5 is
  deterministic — no salt, no nonce — so the same inputs produce the same APK
  twice, which `tests/apk-checks.sh` [6/7] asserts with `cmp`. It also reuses
  the existing `rsaSign()` path directly.
- **Content digest.** The ZIP entry region, the Central Directory and the EOCD
  are split into 1 MiB chunks; each chunk is hashed as
  `0xa5 || uint32 chunkLen || chunk`, and the result as
  `0x5a || uint32 chunkCount || chunkDigests...`.
- **The one subtle rule.** For digesting only, the EOCD's "offset of start of
  central directory" is rewritten to the offset at which the Signing Block
  starts; the record actually written into the file keeps the real Central
  Directory offset. Both records are the same size, so there is no ordering
  problem — but getting this wrong makes every verifier reject the APK while
  the file still looks like a perfectly good ZIP.
- **Anti-stripping.** `CERT.SF` now carries `X-Android-APK-Signed: 2`. Without
  it, deleting the v2 block leaves a valid v1-only APK and the downgrade is
  invisible; with it, Android and apksig both refuse the stripped APK
  ("no such signature was found. Signature stripped?").
- **Public key lifted from the certificate.** A minimal DER walker finds
  `SubjectPublicKeyInfo` inside the embedded X.509 certificate instead of
  storing a second copy, so the v2 public key cannot drift from the cert the
  signature is made with.
- **v3 deliberately not implemented.** v3 adds key rotation (plus per-signer
  `minSdk`/`maxSdk` attributes) over v2. Aster signs with a fixed embedded dev
  key, so there is nothing to rotate, and v3 is not a compliance gate — v1 + v2
  is. `tests/apk-checks.sh` [2/7] fails if any v3 code appears.
- **Verification.** Cross-checked against Google's own `apksig` 8.7.3
  `ApkVerifier`: at `minSdk 23` both v1 and v2 verify with 0 errors and
  0 warnings; at `minSdk 24`/`28`/`33` v2 verifies and v1 is (correctly)
  skipped. Five tampered APKs — a flipped entry byte, a flipped byte in the
  alignment padding that **no v1 digest covers**, the v2 block stripped, the
  signature corrupted, and a Central Directory field flipped — are all rejected
  with the expected reason. `tests/validate_apk.py` [6] re-derives all of it
  from scratch with the standard library only (structure, RSA verify via `pow`,
  chunked digest recomputation), and `tests/apk-checks.sh` adds a compiler
  mutation proving the anti-stripping check has teeth.
- **Code generation untouched.** All 204 outputs (`build-so`, `build-elf`,
  `build-obj --pic` over every example) are byte-identical to v0.23.2-dev; only
  packaging changed.

## v0.23.2-dev — wider integer types: i64 / u8 / u16 / u32 (P3.2)

- **The type system becomes one lattice.** The scattered `isPtr`/`isBool`/
  `paramPtr`/`paramBool` booleans are replaced by a single
  `enum class Ty { I32, U32, U8, U16, I64, Ptr, Bool }`, with one set of width
  helpers — `tySize`, `tyIs64`, `tyIsUnsigned`, `tyShift`, `tyName` — driving
  every load, store, arithmetic and comparison choice. `i32` is the default
  branch, so every pre-existing construct takes exactly the path it always did.
- **`i64`.** Literals up to `0x7fffffffffffffff` are accepted; values live in
  64-bit registers and 8-byte slots; `+ - * /`, unary minus, negative literals
  and all six comparisons work on the full width. Calls use the 8-byte AAPCS64
  ABI — `x0`–`x7` for the first eight integer arguments, `x0` for the result,
  and 8-byte stack slots from the ninth argument on — so a single `i64` is
  call-compatible with a C `long` on LP64 Android.
- **`u8` / `u16` / `u32`.** Zero-extending `LDRB`/`STRB` and `LDRH`/`STRH`
  accesses, unsigned condition codes `LO`/`LS`/`HI`/`HS` for the ordered
  comparisons, `UDIV` for division, and wrapping arithmetic at the type width.
  Wide and narrow globals and array element types are supported.
- **Rejections.** Narrowing (`i32` into `u8`, `i64` into `i32`) and sign
  mismatch are errors in initializers, assignments, arguments and returns. A
  literal must fit its target: `let g: u8 = 250;` is accepted and
  `let g: u8 = 300;` is rejected; a literal above the `i64` range is a parse
  error.
- **Latent wide-literal bug fixed.** `emitMov64` built its `MOVK` instructions
  from the base `0xf2a00000`, which already has `hw = 01` (`lsl #16`) baked in,
  so every chunk landed one shift too far — the `>>32` chunk was emitted as
  `lsl #48`, corrupting every i64 constant wider than 32 bits. The base is now
  `0xf2800000` (`hw = 00`) with the shift taken from the chunk index. GAS
  confirms the four forms (`lsl #0/#16/#32/#48` = `0xf2800020`/`0xf2a00020`/
  `0xf2c00020`/`0xf2e00020`), and the disassembly of `1000000000000`
  (`0xE8D4A51000`) now shows `movk #0xd4a5, lsl #16` + `movk #0xe8, lsl #32`.
- **Latent halfword-scaling bug fixed.** `LDRH`/`STRH` encode their unsigned
  immediate in units of the 2-byte access size, unlike the unscaled byte forms
  (GAS: `ldrh w16, [x16, #8]` assembles to `imm12 = 4`). The u16 load/store
  helpers passed a raw byte offset, so `slot*8` became an access at `slot*16` —
  a u16 local was written into its neighbour's slot. Both the slot-grid and the
  arbitrary-offset helpers now encode `bytes/2` (`slot*4`, `off/2`).
- **Byte-level regression caught and fixed.** The rewritten function prologue
  loaded every incoming stack argument (the 9th and later) with a hardcoded
  64-bit `LDR X16`, where the previous release chose the width from the
  parameter type (`LDR W16` for i32). Four examples changed bytes. The load now
  goes through `loadIncomingArgT`, which dispatches on the declared type.
  Verified by an A/B build of all 82 `examples/*.ast` with the v0.23.1-dev
  compiler and the v0.23.2-dev compiler: **82/82 byte-identical** after the fix.
- **Coverage.** `tests/wide-int-checks.sh` (8 steps): strict build → source
  guards (the type lattice, the width helpers, the `MOVK` base, the narrow
  encodings, `loadIncomingArgT` and the four halfword/burst scalings) → a
  rejection matrix → qemu self-checks for i64 arithmetic and comparisons, the
  i64 ABI (3-arg return, i64/u32 returns, 9-arg stack ABI), narrow unsigned
  wrap/`UDIV`/unsigned compare, wide and narrow globals and array elements →
  and a regression step for the halfword scaling and the u16 stack argument.
  The two new runtime cases were verified to *fail* when the bugs are
  reintroduced, so they are not vacuous.
- **Zero regression.** All 82 `examples/*.ast` compile byte-identically under
  `build-so` versus v0.23.1-dev (A/B, 82/82); full `tests/smoke.sh` passes.
- **Follow-up (not this release):** the unsigned narrow types are language-level
  only — they are not yet exposed as distinct C signatures across the ABI. A
  cast expression still does not exist, so there is no way to ask for a
  truncation.

## v0.23.1-dev — `--bounds-check`: run-time array bounds checking (P1.5)

- **The other half of array safety.** Constant out-of-bounds indexes have been
  a compile-time error since v0.22.48-dev; an index whose value is only known
  at run time still read or wrote neighbouring memory in silence. `--bounds-check`
  lowers every dynamic subscript into a fixed-size array — global `i32[N]` and
  local `i32[N]`, the read path `buf[i]` and the write path `buf[i] = v` alike —
  into one unsigned comparison plus a trap:

  ```asm
  cmp  w_index, #LENGTH   ; SUBS WZR, w_index, #LENGTH — flags only
  b.lo skip               ; unsigned < LENGTH: in range
  brk  #1                 ; out of range: SIGTRAP
  skip:
  ```

  One comparison covers both halves of the range: a negative index is a huge
  unsigned value, so `b.lo` fails for `index < 0` and `index >= LENGTH` alike.
  `BRK #1` arrives as `SIGTRAP` (exit status 133 under qemu), turning silent
  corruption into a loud, deterministic failure.
- **Opt-in, and provably so.** Off by default, so a default build emits no test
  at all: all 82 `examples/*.ast` still compile byte-identically versus
  v0.23.0-dev. Constant subscripts are skipped (the compile-time fold already
  proved them in range), so a program that only indexes with literals is
  byte-identical even with the flag on — `tests/runtime-bounds-checks.sh` [5/8]
  asserts both halves. `p[i]` on a pointer, and any array whose length is
  unknown here, has nothing to compare against and is left alone. Lengths above
  4095 exceed the 12-bit compare immediate and are a compile error with the flag
  on.
- **Flag routing.** Accepted by `build-elf`, `build-pie`, `build-obj`,
  `build-so` and `build-apk` (applied to the library compiled from `.ast`
  input). The `link-*` commands consume objects rather than sources and reject
  it with the usage banner, so the flag can never appear to work while doing
  nothing — `tests/runtime-bounds-checks.sh` [3/8].
- **Latent encoding bug fixed on the way.** `CMP Wn, #0` was encoded as `SUBS`
  with `Rd = 0` instead of `Rd = WZR` (31), i.e. `subs w0, Wn, #0`: it wrote the
  subtraction result into `w0`, a live expression temporary, instead of
  discarding it and keeping only the flags. Disassembly confirmed the fix
  (`cmp w1, #0x0`); the 82/82 byte-identical result shows the clobbered value
  was always immediately recomputed in the only shape that used it, so no
  existing artifact changes. `tests/bool-checks.sh` [2/8] now guards the
  encoding, and `cmpImm` (the 12-bit form) is the helper `--bounds-check` uses.
- **Coverage.** `tests/runtime-bounds-checks.sh` (8 steps): strict build →
  source guards (flag, `Codegen` plumbing, `emitBoundsCheck`, `BRK` encoding,
  the branch-over-the-trap condition, the constant-index skip) → flag routing →
  compile-time rejection still wins with the flag on → structural trap counts
  (0 by default, exactly 4 in the fixture) → qemu self-checks that in-range
  dynamic indexes behave identically (including index 0 and `LENGTH - 1`) → qemu
  proofs that `index == LENGTH`, a negative index, an out-of-range local write
  and an out-of-range global write all raise `SIGTRAP` while the default build
  does not → a bit-level check of `BRK #1` (`0xd4200020`), `B.LO +2`
  (`0x54000043`) and the length compares. Registered in `tests/smoke.sh`:
  **126 PASS / 0 FAIL / 3 SKIP** default host, **171 PASS / 0 FAIL / 0 SKIP**
  cross.
- **Zero regression.** All 82 `examples/*.ast` compile byte-identically under
  `build-so` (and the 40 `build-elf` ones too) versus v0.23.0-dev; all 82 also
  build with the flag on. APK rebuilt as versionCode 9 / versionName 1.0.53,
  validated `ALL CHECKS PASSED`, embedded `libnativeapp.so` sha256 unchanged at
  `75e0525b…`.
- **Follow-up (not this release):** the trap has no diagnostic of its own — a
  device run reports only the signal, not the array name or index. Emitting a
  message (or a distinct `BRK` immediate per site) is the next step; so is
  extending the check to pointer subscripts once arrays carry a runtime extent.

## v0.23.0-dev — standalone semantic pass (P3.1)

- **Type checking is now its own pass.** `struct Sema` walks every emitted
  function over the AST — with its own scope stack and a three-type lattice
  (`Ty::I32`, `Ty::Ptr`, `Ty::Bool`) — *before* `Codegen` is constructed. It
  owns the type rules: declarations and assignments, indexing (including the
  constant-folded bounds check), dereference read/write, call arity and argument
  types, return types (including the dangling-local-array rejection), and the
  `if`/`while`/`for` condition rule. A local `i32[N]` binds as a `Ptr` carrying
  its length, which is exactly how codegen treats the array's base slot, so the
  name-still-decays-to-its-frame-address rule is modelled rather than duplicated.
  A non-`extern` function name in a value position is its address (`Ptr`).
- **Codegen keeps its checks as a defensive backstop.** Nothing was removed from
  `Codegen`: a rule can now be applied twice, but it cannot be silently dropped.
  That is what makes the 82/82 byte-identical result meaningful — the pass
  proves the two agree on every example, and the suite fails if either side
  changes its mind.
- **One definition of the shared questions.** `constantInteger` and
  `isComparison` moved out of `Codegen` to file scope, so the semantic pass and
  codegen cannot disagree about whether an index folds to a constant or whether
  an expression is a comparison. `tests/sema-checks.sh` [2/6] asserts each
  helper exists exactly once.
- **Intended behavior change: diagnostic ordering.** A type error is now
  reported *instead of* a later codegen diagnostic. Concretely, a program with
  both a fall-through path and a type error used to report
  `may fall through without returning i32` (codegen checks that first); it now
  reports the type error. With no type error present, the fall-through
  diagnostic still fires. This is the observable proof that checking no longer
  happens during emission, and `tests/sema-checks.sh` [3/6] locks both halves
  down. Every pre-existing rejection message is unchanged — verified by the
  full suite going green without a single test edit.
- **Coverage.** `tests/sema-checks.sh` (6 steps): strict build → source guards
  (pass exists, wired ahead of both `Codegen` call sites including the synthetic
  run-time initializer, shared helpers defined once) → the ordering proof → a
  14-case type-rule matrix (ptr/i32/bool slots, deref, `ptr + ptr`, `i32 - ptr`,
  pointer comparison, argument count, undeclared call, scalar indexing,
  returning a local array, whole-array assignment, constant out-of-bounds) →
  two qemu self-checks that the pass's scope model matches codegen's (for-header
  scope, block shadowing of a global, ptr/array parameters) and that a program
  touching every type still compiles. Registered in `tests/smoke.sh`:
  **118 PASS / 0 FAIL / 3 SKIP** default host, **163 PASS / 0 FAIL / 0 SKIP**
  cross.
- **Zero regression.** All 82 `examples/*.ast` compile byte-identically under
  `build-so` (and the 40 `build-elf` ones too) versus v0.22.51-dev; the APK's
  embedded `libnativeapp.so` keeps sha256 `75e0525b…`. APK rebuilt as
  versionCode 8 / versionName 1.0.52 and validated `ALL CHECKS PASSED`.
- **Follow-up (not this release):** the pass infers types on the fly rather than
  producing a typed IR, so both passes still re-derive what they need. A
  `TypedExpr` carrying its type is the next step.

## v0.22.51-dev — `bool` type, `&&` / `||` / `!`, and `else if` chains (P1.3, P1.4)

- **`bool` is a first-class type.** Comparisons (`== != < <= > >=`) are no longer
  restricted to `if`/`while`/`for` conditions: they are ordinary bool
  expressions that can be stored in `let b: bool = …`, passed to a `bool`
  parameter, returned from a `fn … -> bool`, and held in a `let g: bool = 0;`
  global. A bool occupies a 4-byte slot and is materialized as 0/1 with
  `CSET Wd, <cond>` (`CSINC` with `Rn = Rm = WZR`:
  `0x1a9f07e0 | (cond^1) << 12 | Rd`). `bool` is deliberately **not**
  interchangeable with `i32` — an `i32` is never coerced to a truth value, the
  only integer literals assignable to a bool are `0` and `1`, and a bool global's
  initializer must be one of them.
- **Logical operators.** `&&` and `||` **short-circuit** (the right operand is
  evaluated only when the left does not already decide the result) and `!`
  negates. Precedence is `||` < `&&` < comparisons, so `a < b && b < c` groups
  as written; chained comparisons (`a < b < c`) remain a compile error — use
  `&&`. The `&&` shape preloads `MOV Wt, #0` (and `||` `#1`), evaluates the left
  operand, then `CMP #0` + a conditional branch that skips the right operand.
- **Conditions generalize.** `if`/`while`/`for` now accept a comparison *or* any
  bool expression. A comparison keeps the original `CMP` + conditional-branch
  shape (`emitCondition`'s fast path), so every pre-existing example still
  compiles byte-identically; anything else is materialized and tested with
  `CMP #0`. A non-bool condition is
  `condition must be a comparison or a bool expression` (this message replaces
  the for-specific `for condition must be a comparison`, which is why
  `tests/for-loop-checks.sh` was updated).
- **`else if` chains (P1.4).** After the mandatory `else`, an `if` is parsed as
  another if statement nested in the else branch, so `else if (c) { }` is sugar
  for `else { if (c) { } }` and produces the same code — chains nest to any
  depth and `if` still requires a final `else`.
- **Diagnostics.** Rejected with actionable messages: bool initialized/assigned
  from an `i32`, an `i32` initialized from a bool, an `i32` used as a condition,
  a bool returned from an `i32` function (and vice versa), an `i32` passed to a
  bool parameter, a non-`0`/`1` bool global initializer, `&&`/`||`/`!` on
  non-bool operands, and `fn main() -> bool`.
- **Bug found and fixed while unifying the condition path.** Routing `for`
  through the new `emitCondition` exposed a double inversion: the loop-exit
  branch was patched with `cond^1` while `emitCondition` already returns the
  inverted condition, so a `for` exited on the first test (`1+2+3+4+5` came out
  as `0`). `for` now patches with the same `cond` as `while`; caught by
  `tests/for-loop-checks.sh` [4/7], which fails with exit 241 (`-15`).
- **Coverage.** `tests/bool-checks.sh` (8 steps: strict build, source guard,
  a 13-case rejection matrix, qemu self-checks for `&&`, `!`/`||` with an
  observable short-circuit, bool returns/parameters/globals, and a four-arm
  `else if` chain, plus a bit-level assertion that `CSET` keeps `Rn = Rm = WZR`
  — the encoding trap that first produced `csinc w1, w24, wzr`). Registered in
  `tests/smoke.sh`: **113 PASS / 0 FAIL / 3 SKIP** on the default host and
  **158 PASS / 0 FAIL / 0 SKIP** with `HOSTCC=aarch64-linux-gnu-gcc`.
- **Zero regression.** All 82 `examples/*.ast` compile byte-identically under
  `build-so` (and the 40 that build as `build-elf` too) versus v0.22.50-dev; the
  APK's embedded `libnativeapp.so` keeps sha256 `75e0525b…`. APK rebuilt as
  versionCode 7 / versionName 1.0.51 and validated `ALL CHECKS PASSED`.
- **Known limitation.** There are no `true`/`false` keywords yet; bool literals
  are `0` and `1`.

## v0.22.50-dev — `for` loops, governance docs, and a local-array frame-base fix

- **`for` loops.** `for (init; cond; step) { body }` compiles to the observable
  semantics of `{ init; while (cond) { body; step; } }`: the initializer runs
  once inside the loop's own scope (a `let` there is invisible after the loop),
  the step sits between the body and the back-edge, and `continue` branches to
  the step — so a `continue` in a `for` still makes progress, while a `continue`
  in a `while` re-checks the condition, exactly as before. The initializer
  accepts a `let`, an assignment (`i = 0;`, `buf[i] = 0;`, `*p = 0;`), or
  nothing; the step accepts an assignment or nothing. The condition must be a
  comparison (`for condition must be a comparison`) and may not be empty.
  Header misuse is a parse error (`expected '(' after for`, `expected 'let',
  assignment, or ';' in for initializer`, `for step cannot declare a variable`,
  `expected ';' after for condition`, `expected ')' after for step`).
  Implementation: `Stmt::For` keeps the three clauses as statements; codegen
  places the step after the body, and `break`/`continue` sites — previously
  patched immediately — are now collected per loop and patched after the body
  (while → condition, for → step). The while code shape is unchanged.
- **Local-array frame-base fix (inherited from v0.22.49-dev).** The frame base
  was materialized with `ADD Xd, SP, #slot*8` encoded as `0x91400000|...`,
  whose `sh` bit (bit 22) scales the imm12 field by 4096 — so the base was
  `SP + (slot*8 << 12)`. Every v0.22.49-dev test declared its array first
  (slot 0, offset 0), which masked the bug; an array behind any other local
  wrote far outside the 8 KiB frame (SIGSEGV under qemu). All three base
  materializations (name decay, index read, index write) now use the `sh=0`
  encoding `0x91000000|...`, each site carries a comment naming the trap, and
  `tests/local-array-checks.sh` [2/8] asserts exactly three `sh=0` encodings
  while [8/8] runs an array deliberately placed behind a scalar local.
- **Governance docs (P0.3).** `ROADMAP.md` (planned versions, backlog,
  deliberate non-goals), `ARCHITECTURE.md` (pipeline, frame/register
  conventions, image formats, signing, test architecture — all describing the
  code as it is), and `FEATURE_STATUS.md` (per-feature status, introducing
  version, and covering suite) land in the repository root, indexed from
  `README.md`. They supersede the parallel branch's v0.23.4-perspective
  governance files, which never acknowledged the APK pipeline.
- **Zero codegen change for existing programs.** The 82 `examples/*.ast` all
  produce byte-identical `build-so` output under v0.22.49-dev and v0.22.50-dev
  (the fixed encoding path is only reachable through the new local-array
  layouts, which no shipped example uses). `tests/smoke.sh`: 106 PASS, 0 FAIL,
  3 SKIP on the default host (99 at v0.22.49-dev + 6 new `for-loop` + 1 new
  local-array regression); 151 PASS, 0 FAIL, 0 SKIP with
  `HOSTCC=aarch64-linux-gnu-gcc` (144 at v0.22.49-dev + the same 7).
- **Refreshed diagnostics.** `break`/`continue` outside a loop now report
  `break used outside a loop` / `continue used outside a loop` (they were
  while-specific), and the statement dispatcher lists `for`.

## v0.22.49-dev — local arrays and pointer indexing (P1 language capabilities)

- **Local arrays.** `let buf: i32[LENGTH] = <const>;` is now legal inside a
  function (1..1000 elements). The array lives in the function's existing
  8 KiB frame: elements are packed 4 bytes apart inside the 8-byte-per-slot
  local grid (`ceil(LENGTH / 2)` slots, element `i` at byte offset
  `slot*8 + i*4`), initialized by one constant store per element at the
  declaration point (a `let` inside a `while` body re-initializes each pass).
  Both index paths (`buf[i]`, `buf[i] = v`) materialize the frame base with
  `ADD X16, SP, #slot*8` and then reuse the existing scaled-index instruction
  (`ADD X16, X16, W(index), UXTW #2`) — the same encoding global arrays use.
- **Pointer indexing.** `p[i]` and `p[i] = v` on any ptr-typed local or
  parameter compile to `*(p + i*4)`: the base is loaded from its frame slot
  (`LDR X16, [SP, #slot*8]`) *after* the index is evaluated, then the same
  `UXTW #2` scaling applies. A ptr subscript, or storing a ptr through `p[i]`,
  is still rejected (`pointer indexing is not supported yet` /
  `pointer indexing/assignment is not supported yet`).
- **Safety rails on the new surface.** Constant subscripts on local arrays go
  through the v0.22.48-dev constant-folding bounds check, with shadowing
  resolved through the scope stack (a local `let g: i32[2]` makes `g[5]` an
  error even when a global `i32[8]` named `g` exists). Whole-array assignment
  (`cannot assign to an array as a whole`), indexing a non-array local
  (`cannot index non-array variable`), local pointer arrays
  (`local pointer arrays are not supported`), zero/oversized lengths, and
  non-constant initializers are all compile errors. Returning a local array is
  rejected (`cannot return a local array (its frame storage does not outlive
  the call)`) because the frame dies with the function; returning an element
  stays legal.
- **Zero codegen change for existing programs.** The smoke-suite log for
  v0.22.49-dev is identical to v0.22.48-dev except for version strings, and
  `examples/native_render.ast` compiles to a byte-identical `.so`
  (sha256 `2d077896…f6d619e`, same instruction/section counts) — the feature
  only adds a previously rejected construct.
- **Refreshed a stale test.** `tests/global-deep-checks.sh` asserted a
  diagnostic (`array 'x' must be indexed`) that no longer exists in the
  compiler; the rejection it guards now surfaces as a return/assignment type
  mismatch. The assertion was updated, and the script's old "local arrays are
  rejected" negative case became a positive qemu run (the feature now exists).
  That script is standalone (not part of `smoke.sh`), which is why the stale
  assertion had survived; it now passes end-to-end again.
- **Test coverage.** New `tests/local-array-checks.sh` (strict build, source
  guards, non-constant/OOB/whole-assign/scalar-index/ptr-array/zero-length/
  shadowed-bounds/return-array rejections, plus qemu self-checks of the
  dynamic-index loop and the array-name-decays-to-frame-address rule through
  an odd-length array) and `tests/pointer-index-checks.sh` (source guards,
  rejection matrix, qemu self-checks through parameters, aliases, and a
  pointer viewing a global array), both registered in `smoke.sh`.
  `tests/e2e-c-ptr-index.sh` + `examples/c_ptr_index.ast` +
  `tests/c-ptr-index-host.c` add the C ABI round-trip: a C `int32_t[4]` handed
  to Aster `p[i]` reads/writes, verifying the 4-byte stride and that stores
  through the pointer are visible to the C caller.
- **Device verification (user-confirmed):** 1.0.48 installed on the target
  device and the full-screen gradient renders correctly — the v0.22.46-dev
  pixel byte-offset fix (`(y * stride + x) * bpp`) is now confirmed working
  on hardware, closing the stripes/black-screen investigation loop.

## v0.22.48-dev — merged safety checks from the v0.23.4-dev branch + latent APK signature bug

- **Branch comparison.** A parallel development line (`aster-v0.23.4-dev`,
  uploaded to the project drive) had forked from this line around v0.22.38-dev
  and spent v0.23.0-dev..v0.23.4-dev on a semantic-analysis pass, a canonical
  type table, and constant global-array bounds diagnostics. A systematic
  comparison (all 16 of its semantic negative cases replayed against this
  compiler) showed this line already rejected 13/16; the three real gaps were
  constant out-of-bounds indexes on fixed-size global arrays (reads and writes)
  and pointer-typed global initializers. Those three were adopted; the branch's
  type-table refactor and source modularization were not (this line's
  single-file, zero-dependency build and the full Android APK path have no
  counterpart on that branch). The branch's C-ABI return examples
  (`c_abi_i32_return`, `c_abi_ptr_return`, `c_abi_32_nested_external_call`)
  already compile unmodified on this compiler — that capability predates the
  fork.
- **Constant-folded array bounds checks (from v0.23.4-dev).** The compiler now
  records declared lengths for fixed-size global `i32` arrays (including
  `extern let` declarations) and folds constant index expressions (literals,
  unary `-`, `+`, `-`, `*`, `/` with overflow and divide-by-zero rejection)
  before code generation. `values[2 + 2]` on `i32[4]` and `values[-1] = 7` are
  now compile errors naming the array, the index, and the length; dynamic
  indexes remain runtime-unchecked. Wired into both the read (`Expr::Index`)
  and write (`Stmt::IndexAssign`) paths.
- **Pointer-typed global initializers rejected.** `let value: i32 = get_ptr();`
  silently truncated a pointer to its low 32 bits before; it is now a type
  mismatch ("expected i32, got ptr"). Also fixed the fall-through diagnostic,
  which reported "returning i32" even for `-> ptr` functions.
- **Latent APK-signing bug found and fixed.** `rsaSign()` returned the bare
  big-endian integer of the RSA signature, which strips leading zero bytes:
  for ~1/256 of all signatures the result is shorter than the modulus, and
  every PKCS#7 verifier (openssl, Android's package verifier) rejects the APK
  with "wrong signature length". Bumping the version string to 0.22.48-dev
  happened to produce exactly such a signature and `tests/apk-checks.sh`
  caught it. Signatures are now left-padded to the modulus width, and
  `tests/validate_apk.py` asserts the width structurally ([5e]: embedded
  signature length == certificate modulus size) on every run, so the class of
  bug can no longer hide behind a lucky digest. Verified by mutation: a
  hand-stripped signature is rejected by both [5e] and openssl.
- **Zero code-generation change.** The `.so` emitted for
  `examples/native_render.ast` by v0.22.48-dev is byte-identical to the
  v0.22.47-dev output (same SONAME), so the delivered render APK carries the
  same already-validated rendering code.
- **Regression coverage.** New `tests/array-bounds-checks.sh` (registered in
  `tests/smoke.sh`): strict compiler build, a source guard that fails if either
  index path loses its bounds check, out-of-bounds read/write rejections with
  exact diagnostics, the ptr-global-init rejection, and a qemu-run acceptance
  case (folded write, dynamic-index copy, read-back assert). Smoke suite on the
  default host: 89 PASS, 0 FAIL (retroactively corrected at v0.22.49-dev from a
  non-reproducible "133"; 89 = the 99 measured at v0.22.49-dev minus the 10
  `PASS` lines that release added).
- `example-nativeapp.apk` rebuilt through the one-step `.ast` path
  (versionCode 4 / versionName 1.0.48); `validate_apk.py` passes all checks
  including the new fixed-width signature assertion.
- **Device verification (user-confirmed):** 1.0.48 installed on the target
  device and the full-screen gradient renders correctly — the v0.22.46-dev
  pixel byte-offset fix (`(y * stride + x) * bpp`) is now confirmed working
  on hardware, closing the stripes/black-screen investigation loop.

## v0.22.47-dev — `build-apk` accepts `.ast` directly (one-step APK builds)

- **Question from a device user:** "why does building an APK need a `build-so`
  first — isn't that redundant?" Fair challenge. The two steps are *not*
  redundant as an architecture: `build-so` compiles/links an AArch64 ELF shared
  object, `build-apk` packages/signs a ZIP+AXML container, and the intermediate
  `.so` is the artifact every verification step in this project actually inspects
  (`objdump`, `readelf -d`, qemu, `validate_apk.py`). But as *ergonomics* the
  manual two-command dance for the common "source → installable APK" case was
  pure friction.
- **`build-apk <input.ast>` now works.** The `build-so` pipeline was factored out
  of `main()` into `buildSoFromSource()` (byte-for-byte the same code path), and
  `build-apk` compiles `.ast` input through it before packaging. The compiled
  library gets `DT_SONAME lib<libname>.so` — matching the path it is packaged at,
  which is tidier than the old two-step default (the temp `.so`'s file name).
- **`--emit-so <path>`** keeps the intermediate `.so` (the inspection artifact);
  without it the intermediate is built in a temp file and removed, exactly like
  the existing `build-elf`/`build-pie` temp-object pattern.
- **`--soname` is now honored for `.ast` input** (previously accepted and
  ignored); a prebuilt `.so` input keeps its own `DT_SONAME`.
- A non-`.ast` input that is not an ELF is rejected with a clear diagnostic
  instead of being packaged as garbage.
- **Proof the refactor changed nothing:** `tests/apk-checks.sh` gained a 4th
  case that builds `examples/so_math.ast` one-step and asserts the packaged
  `.so` is **byte-identical** to the two-step build with the same `DT_SONAME`
  (4/4 cases, 56 OK). `tests/smoke.sh` stays 128 PASS / 0 FAIL; the delivered
  `example-nativeapp.apk` is now built through the one-step path itself
  (versionCode 3, versionName 1.0.47; `.so` code unchanged — verified by
  instruction-level diff against the v0.22.46 build).

## v0.22.46-dev — the real root cause of the striped/black render: pixel byte offsets (stride counts PIXELS)

- **The device screenshot after v0.22.45-dev still showed the artifact**: full-width vertical color bands over only the top ~25% of the screen, everything below black. Quantitative analysis of the screenshot pinned it down exactly — content ended at row ~675 of 2688 (= h/4), colors repeated every **304 px (= stride/4)**, the red channel ramped 0→62 within each 304-px period using the full **1216**-wide divisor, and the green ramp ran **4× too fast**.
- **Root cause**: `draw_frame` computed the pixel byte offset as `px = y * stride + x * 4` (and `x * 2`). `ANativeWindow_Buffer.stride` counts **pixels** per row, so the byte offset of pixel (x, y) is `(y * stride + x) * bpp`. Scaling only the x term wrote every row **1/bpp of the way down**: with stride 1216 the row-y write landed at byte `y·1216` instead of `y·4864`, so four consecutive source rows overlapped into each display row (the 304-px sawtooth — display column X shows the color of `x = X mod 304`) and only the top quarter of the buffer was ever covered (rows 672+ stayed black). No static check could see this: the v0.22.45 instruction census verified `strb` counts and the 565 encoder but never the *address arithmetic*.
- Fix in `examples/native_render.ast`: `px = (y * stride + x) * 4` and `px = (y * stride + x) * 2`, with the reasoning written into the source comments.
- **New regression coverage** (`tests/pixel-offset-checks.sh`, registered in `smoke.sh`):
  1. a source guard that rejects the unscaled form (`y * stride + x * bpp`) in `examples/native_render.ast`;
  2. `examples/pixel_offset_selfcheck.ast` — a qemu-run program that writes a tagged pattern with the correct formula into a simulated padded framebuffer (stride > width) and reads **every byte** back, for both the 4-byte and 2-byte paths, plus a **negative control** that re-runs the old formula and requires the layout check to still flag it (so the check cannot silently go blind).
- Verified on the delivered `.so`: the 4-byte path compiles to `mul(y,stride) → add x → mov #0x4 → mul` and the 565 path to `… → mov #0x2 → mul`; `strb` still 6; the three callback registrations (56/64/72) and three `bl <draw_frame>` call sites unchanged; `DT_NEEDED` stays `[libandroid.so, liblog.so]`.
- `example-nativeapp.apk` regenerated (356 instructions, versionCode 2, versionName 1.0.46); smoke **128 PASS / 0 FAIL**, apk-checks 3/3 cases (42 OK), validate_apk.py 5/5.

## v0.22.45-dev — pixel-format awareness in the render example + lock-failure check

> **Note (v0.22.46-dev):** the format-awareness work below was sound defense (a RGB_565
> window really would have smeared under a hard-coded 4-byte writer), but it was **not**
> the cause of the stripes/black the user actually saw — that was the byte-offset bug
> fixed in v0.22.46-dev. Both fixes are in the delivered example.

- **`draw_frame` no longer assumes 4 bytes per pixel.** It first calls the new extern
  `ANativeWindow_setBuffersGeometry(window, 0, 0, 1)` to *request* `WINDOW_FORMAT_RGBA_8888`,
  then reads the format the buffer actually reports (`ANativeWindow_Buffer.format@12`) and
  branches: `RGBA_8888`(1) / `RGBX_8888`(2) → 4 bytes per pixel; `RGB_565`(4) → 2 bytes per
  pixel, encoded as `r5 g6 b5` little-endian with division/multiplication standing in for
  the shifts Aster does not have (`(r/8)*2048 + (g/4)*32 + 16`, split into bytes via
  `v-(v/256)*256` and `v/256`); anything else (e.g. YV12) is skipped with a log line
  instead of writing a layout that would smear pixels.
- **`ANativeWindow_lock` is now checked.** On failure the buffer fields are not valid, so
  the function returns before touching them (previously it would have drawn into whatever
  the stale scratch area happened to contain).
- Verified by instruction census: the `.so` contains **6 `strb`** (4 for the 32-bit path,
  2 for the 565 path), the 565 encoder's `mov w1,#0x800` (2048 = r5<<11), and the new
  `bl ANativeWindow_setBuffersGeometry@plt`; `DT_NEEDED` stays `[libandroid.so, liblog.so]`.
  Disassembly also confirms the three callback registrations (56/64/72) and the three
  `bl <draw_frame>` call sites are unchanged from v0.22.44-dev.
- `example-nativeapp.apk` regenerated (356 instructions, 4 PLT imports); smoke 125 PASS /
  0 FAIL, apk-checks 3/3 PASS.

## v0.22.44-dev — redraw the frame when the window changes (resize / redraw callbacks)

- **Observed on a real device after v0.22.43-dev:** the render app launches and draws its gradient, but the picture only covers part of the screen — the rest stays black, and the drawn area shows wide horizontal stripes. Root cause: `onNativeWindowCreated` fires while the Surface is still small; the app drew **one** frame and never drew again, so when the window settled at its real (full-screen) size SurfaceFlinger simply scaled the tiny stale buffer up — smooth gradients compress into stripes, and the newly exposed area is black.
  > **Correction (v0.22.46-dev):** this root-cause analysis was **wrong**. The real cause was the pixel byte-offset bug (`y * stride + x * 4`, fixed in v0.22.46-dev): rows overlapped 4× and only the top quarter of the buffer was covered. The resize/redraw callbacks added here are still correct and useful (every notification repaints the whole buffer at the *current* geometry), but they were treating a symptom.
- `examples/native_render.ast` now factors the drawing code into `draw_frame(window)` and registers **three** window callbacks: `onNativeWindowCreated` (**offset 56**), `onNativeWindowResized` (**offset 64**), and `onNativeWindowRedrawNeeded` (**offset 72**). The callbacks receive the window pointer directly, so no global state is needed. Every resize or redraw notification repaints the whole buffer at the current geometry.
- Verified by disassembly: `ANativeActivity_onCreate` emits `ldr x0,[x0]` (callbacks@0) followed by three `mov w1,#imm / str x1,[x0]` pairs for offsets 56/64/72, each function address arriving through its own `.got` slot; all three callbacks tail-call the shared `draw_frame` (`bl 0x1000 <draw_frame>`).
- `example-nativeapp.apk` regenerated (229 instructions, 5 exported functions); `tests/smoke.sh` 125 PASS / 0 FAIL and `tests/apk-checks.sh` 3/3 cases PASS with `HOSTCC=aarch64-linux-gnu-gcc`.

## v0.22.43-dev — fix the render APK launch crash (callbacks@0, not @48) + comment syntax

- **Fixed the real root cause of "install the render APK, it crashes on launch".** `examples/native_render.ast` read the callback table pointer with `load_ptr(activity + 48)`, but in the NDK's `ANativeActivity` struct **offset 48 is `sdkVersion` (an `int32`), not a pointer** — the `callbacks` field is the *first* field, at **offset 0**. The loader therefore read a small integer (e.g. `33`) and executed `*(33+56) = on_native_window_created`, writing a function pointer to address ~89 → SIGSEGV, process dies before any frame is drawn. (`*(cb+56)` and `bits@16` were already correct.)
- **Struct layouts were pinned down from two independent sources** (the `ndk-sys` bindgen bindings on docs.rs, and the Rust `android_ffi` bindings), because a wrong offset assumption is invisible to every static check — only a device run exposes it:
  - `ANativeActivity`: `callbacks@0, vm@8, env@16, clazz@24, internalDataPath@32, externalDataPath@40, sdkVersion@48, instance@56, assetManager@64, obbPath@72`
  - `ANativeActivityCallbacks`: `onNativeWindowCreated` is the **8th** function pointer → **offset 56** (note the historical field order: `onStart, onResume, onSaveInstanceState, onPause, onStop, onDestroy, onWindowFocusChanged, onNativeWindowCreated, …` — `onSaveInstanceState` sits in 3rd place, which is what makes the offset 56 and not 48)
  - `ANativeWindow_Buffer`: `width@0, height@4, stride@8, format@12, bits@16, reserved@24`
- **New language feature: comments.** The lexer previously had no comment syntax at all (`/` was only the division token), so `.ast` sources could not carry any explanation. It now supports `//` line comments and `/* … */` block comments (unterminated block comments are an error). `examples/native_render.ast` documents both critical offsets inline.
- **Clearer diagnostics:** a non-ASCII byte in source now reports `non-ASCII character at L:C (Aster source must be ASCII)` instead of the generic `unexpected character` (a Chinese comment previously produced a confusing mid-line column).
- Bumped the compiler version string to match the history (it had stalled at `0.22.38-dev` while the history advanced to `0.22.42-dev`); the `v0.22.42-dev` entry's disassembly note ("reads `callbacks@48`") is corrected to offset 0.
- **Test-infrastructure debt paid off (the suite had never run end-to-end off-device).** `tests/smoke.sh` previously died at `global-checks.sh` with "Exec format error" (AArch64 binaries on an x86 host), which masked two further stale assertions behind it. Now:
  - `tests/run-aarch64.sh` executes an AArch64 ELF natively on ARM64 and under `qemu-aarch64` (adding the AArch64 sysroot when present) everywhere else; host binaries pass through untouched. The e2e scripts' `RUNNER` defaults to it.
  - `tests/host-toolchain-probe.sh` (sourced by every e2e suite) SKIPs with a visible reason when `$HOSTCC` cannot emit AArch64 ELF, so the suite ends green on machines without a cross toolchain (82 PASS / 2 SKIP / 0 FAIL) and fully green with `HOSTCC=aarch64-linux-gnu-gcc` (125 PASS / 0 FAIL).
  - `tests/guest-libc-alias.sh` bridges one semantic gap: auto-`DT_NEEDED` emits the Android soname `libc.so`, so on a glibc host the suites drop an AArch64 `libc.so` alias into the test directory for the guest loader.
  - Two stale `DT_NEEDED` assertions in `so-dyn-checks.sh` (`== ['libdyn.so']`, `== ['liblinked.so']`) were written before v0.22.40's auto-`DT_NEEDED` and now expect the `libc.so` fallback as well.
  - New `tests/comment-checks.sh` (3 checks) covers the comment syntax and the non-ASCII diagnostic.
- `example-nativeapp.apk` regenerated; `tests/apk-checks.sh` (3 end-to-end cases) and `tests/validate_apk.py` (5 checks, incl. the new `[3b]` `DT_NEEDED` guard) both PASS; `llvm-objdump` confirms the fixed `ANativeActivity_onCreate` is exactly `ldr x0,[x0]` (callbacks@0) + `mov w1,#0x38` + `str x1,[x0]` (slot@56), with the function address arriving through its `.got`/`R_AARCH64_RELATIVE` slot.

## v0.22.42-dev — visible rendering: function addresses, pointer stores, and a software-rendered NativeActivity

- **New language / codegen capabilities** so Aster can draw to the screen, not just log:
  - **A non-`extern` function name in a non-call position is its address (a `ptr`).** In shared-object mode the loader fills a GOT-style slot via `R_AARCH64_RELATIVE`, so a callback table can be populated at runtime.
  - **A global array name is its address (`ptr`).** Lets you hand a `&buffer` (e.g. an `ANativeWindow_Buffer` scratch area) to an `extern` call.
  - **`load_ptr(ptr) -> ptr`** intrinsic: `LDR X` — reads an 8-byte pointer out of memory (e.g. a stored function/window pointer).
  - **`*p = <ptr>`** now stores a pointer (`STR X`) instead of only an `i32`. Lets you write a function pointer into `activity->callbacks`.
- **Shared-object writer:** every function referenced by address gets its own `.got` slot + an `R_AARCH64_RELATIVE` relocation (addend = the function's link-time address), counted by `DT_RELACOUNT`. `build-so` classifies such references as `funcAddrRefs` rather than imports. Verified by disassembly: `ANativeActivity_onCreate` reads `callbacks` (struct offset 0), loads the `on_native_window_created` slot, and emits `str x1,[x0]` into the callback slot at offset 56.
- **`examples/native_render.ast`:** a `NativeActivity` that registers `onNativeWindowCreated`, then software-renders a gradient frame via `ANativeWindow_lock` / `store_u8` / `ANativeWindow_unlockAndPost` — **no EGL, no float ABI**, reusing existing `ptr` arithmetic and byte stores. The app now shows a visible picture instead of a black screen, so it can be verified by eye on a device **without `adb logcat`**.
- `example-nativeapp.apk` is regenerated from `native_render.ast`; `tests/apk-checks.sh` gains a `native_render` end-to-end case. All checks (ZIP/CRC, layout, 4-KiB alignment, `DT_NEEDED`, manifest semantics, v1 signature) PASS, and every involved instruction was confirmed against `llvm-objdump`.

## v0.22.41-dev — fix NativeActivity launch crash (real root cause): binary AXML string attribute encoding

- **Real root cause of "APK opens then immediately closes":** in the binary AXML `AndroidManifest.xml`, **string-valued attributes** (`package`, `android:name`, `android:label`, `android.app.lib_name`'s `value`, action/category names, …) were emitted with `typedValue.data` set to **0** — the real string-pool index was only written into `rawValue`. Android's manifest parser reads the string index from `typedValue.data`, so every string attribute resolved to pool index 0 (the literal `package`). That made `android:name="package"` (no such Activity class) and pointed `android.app.lib_name` at the wrong value, so `NativeActivity` could not find/load the `.so` and the process died on launch. The earlier `DT_NEEDED` fix was correct but only addressed a secondary issue.
- `attrBytes` now writes the string-pool index into `typedValue.data` for string attributes (matching the framework), keeping `rawValue` as a fallback.
- `validate_apk.py` originally read `rawValue` for string values — inconsistent with the framework's `data` read, which is exactly why this bug slipped through. It now reads `data` (like the loader) and adds a regression guard: every `TYPE_STRING` attribute's `data` must be non-zero, the manifest must contain `android.app.NativeActivity`, and `lib_name` must be non-empty.
- `tests/apk-checks.sh` gains a `native_activity` end-to-end case that builds the example, packages it, and runs the semantic `validate_apk.py` checks (with `--package`/`--libname`).
- `examples/native_activity.ast` no longer calls `ANativeActivity_finish` on create; it logs `Hello from Aster` and returns, leaving the activity alive so "it launched" is unambiguous (a black screen is expected — there is no UI toolkit).

## v0.22.40-dev — fix NativeActivity launch crash: auto DT_NEEDED for extern imports

- **Root cause of "APK opens then immediately closes":** a NativeActivity `.so` that calls extern NDK functions (`__android_log_print` from `liblog.so`, `ANativeActivity_finish` from `libandroid.so`, …) but is emitted with **no `DT_NEEDED`**. Android's loader binds PLT stubs eagerly (RTLD_NOW); `dlopen` then fails with `cannot locate symbol` and `NativeActivity` throws, killing the app on launch.
- `build-so` now **auto-emits `DT_NEEDED`** for every extern import via a built-in NDK symbol→library map (`__android_log*`→`liblog.so`, `ANativeActivity_*`/`A*`→`libandroid.so`, `dl*`→`libdl.so`, math→`libm.so`, everything else→`libc.so`). User `--needed` entries are preserved and de-duplicated, so the bare `build-so` command now yields a launchable APK without manual `--needed`.
- Fixed the map implementation: `std::string::compare(pos,count,cstr)` compares lengths first and is **not** a prefix test; switched to `rfind(prefix,0)==0` (starts-with), matching the pattern already used elsewhere in the compiler.
- `tests/validate_apk.py` gains a `[3b]` check that parses the `.so` ELF, lists `DT_NEEDED`, and fails if any **strict** NDK import (`liblog`/`libandroid`/`libdl`/`libm`) is missing its library — guarding against this regression.
- Regenerated `example-nativeapp.apk`; `tests/apk-checks.sh` and `validate_apk.py` both PASS (incl. the new `[3b]` check).

## v0.22.39-dev — native APK packager (`build-apk`)

- Adds `build-apk`: a self-contained Android APK packager with **no Java/Kotlin, NDK, aapt, d8, or Gradle**. Aster emits the native library and APK bytes directly and does not transpile to another language.
- Emits a `NativeActivity` APK: binary-XML `AndroidManifest.xml` (the `android.app.NativeActivity` launcher plus an `android.app.lib_name` meta-data), `lib/<abi>/lib<libname>.so` (4-KiB aligned via ZIP STORE), and `META-INF/{MANIFEST.MF, CERT.SF, CERT.RSA}` v1 (JAR) signature.
- Implements the full signing chain in `src/aster.cpp`: CRC-32, ZIP STORE, binary AXML (ResStringPool / ResXMLResourceMap / namespace + element/attribute chunks), SHA-256, an RSA bignum engine, RSASSA-PKCS1-v1_5, and PKCS#7 `SignedData`. Signed with an embedded RSA-2048 dev key/cert in `src/aster_apk_key.h`.
- Adds `examples/native_activity.ast` (an `ANativeActivity_onCreate` entry point using `extern` NDK calls) and `tests/run-native-activity.md` (device install/run, signature, and verification notes).
- Adds `tests/validate_apk.py`, a self-contained verifier (Python stdlib + `openssl`) that re-derives ZIP/CRC-32 integrity, APK layout, 4-KiB `.so` alignment, binary AXML fields, and the v1 signature chain (incl. `openssl smime -verify`).
- Adds `tests/apk-checks.sh`, which compiles Aster under `-Werror`, runs `build-so -> build-apk`, and validates the result. All checks PASS.

## v0.22.38-dev — 32-argument Aster-to-C PLT boundary coverage

- Adds a 32-argument mixed `ptr`/`i32` Aster wrapper that calls an imported C function through the PLT.
- Adds a host callback harness exported from the executable, validating Aster caller register/stack placement against a native C callee.
- Verifies the imported symbol, PLT relocation, AArch64 ELF64 architecture, SONAME, and strict C harness compilation.
- Adds separate structural and Android/Termux runtime scripts; runtime success must be confirmed on-device.

## v0.22.34-dev — live dependency chain integrity during loader failures

- Extends `tests/so-dependency-failure-host.c` to keep a valid client/base chain loaded while both a missing indirect dependency and an unresolved symbol in another chain fail to load.
- Mutates the live chain's shared state from 3 to 4 before the failed loads and verifies the existing chain remains callable and still reports 4 afterwards.
- Retains repeated failure/`dlerror()` consumption, recovery, and final-close/reload checks (fresh state returns to 3).
- User-confirmed Android/Termux PASS: both failed loads were rejected while the valid chain remained loaded, its state stayed 4, and final-close/reload restored state 3.

## v0.22.32-dev — repeated indirect dependency failure recovery

- Records user-confirmed Android/Termux PASS for v0.22.31-dev's corrected missing-library and unresolved-indirect-symbol fixtures, including recovery by a valid dependency chain.
- Repeats both failure classes three times each and checks that consumed `dlerror()` state does not linger.
- Revalidates a successful `client → middle → base` load and call after all six failed attempts.
- Container-only checks and Android/Termux runtime for the new repeated-failure coverage remain pending until executed/reported.

## v0.22.31-dev — correct indirect unresolved-symbol fixture

- Fixed the v0.22.30-dev indirect-failure test fixture: the middle DSO now defines all `middle_*` exports needed by the client and carries the intended unresolved `aster_missing_function` import itself.
- User-provided v0.22.30-dev Termux logs showed the missing-library rejection and valid-chain recovery passed, while the unresolved-symbol assertion exposed the fixture mismatch. Existing dependency-chain, dependency-lifecycle, import, and scope suites passed in that log.
- Android/Termux runtime for the corrected fixture remains pending.

# Version history

## v0.22.37-dev — 32-argument mixed AAPCS64 boundary coverage

- Adds a 32-parameter mixed `ptr`/`i32` fixture, exercising the compiler's maximum supported call arity across the eight register argument positions and 24 stack argument positions.
- Adds a reverse mixed signature with `ptr` as argument 32, so the final stack slot is validated as a 64-bit pointer rather than only as an `i32`.
- Adds strict structural validation for AArch64 ELF output, SONAME, exports, and the C harness, plus a separate Android/Termux runtime test script.
- Container structural test: PASS (strict C++17 build, shared-object emission, export checks, strict C harness compilation, ELF architecture and SONAME checks).
- Android/Termux runtime: pending; the structural test does not claim execution of AArch64 code.


## v0.22.36-dev — validate shared-object dependency metadata arguments

- Rejects explicitly empty `--soname` / `--soname=` values and empty `--needed` / `--needed=` values with a direct diagnostic, before compiling or writing an output file. This prevents accidental emission of empty `DT_SONAME` or `DT_NEEDED` strings.
- Corrects the CLI usage banner, which lagged behind the actual compiler version.
- Adds `tests/so-argument-checks.sh` covering both option spellings and ensuring rejected invocations create no output file.
- Container validation: strict C++17 build and new negative-argument tests PASS; dynamic shared-object, negative-loader-fixture, dependency-chain, C ABI structural, and C string-literal structural checks PASS. Android/Termux runtime for this new validation change is not required for the CLI-only behavior and was not claimed.
- User-confirmed Android/Termux PASS for the v0.22.35-dev baseline: repeated indirect missing-dependency and unresolved-symbol failures, per-failure live-chain state integrity (4 then 5), recovery, and final-close/reload to initial state 3.


## v0.22.35-dev — per-failure live dependency-chain integrity

- Extends the user-confirmed v0.22.34-dev test where both failed loads left a live valid chain callable with state 4.
- Checks state immediately after each individual failure: missing indirect dependency preserves 4; the still-live chain is then bumped to 5; unresolved indirect symbol preserves 5.
- Retains repeated negative loads, `dlerror()` consumption, recovery, and final-close/reload. New v0.22.35-dev device results are pending.

## v0.22.34-dev — live dependency chain integrity during loader failures

- User-confirmed Android/Termux PASS: while a valid client/base chain was loaded, both a missing indirect dependency and unresolved indirect symbol were rejected; the live chain remained callable with state 4, and final-close/reload restored state 3.


## v0.22.33-dev — dependency failure recovery and final-close reload

- Builds on the user-confirmed v0.22.32-dev Termux pass for six repeated indirect dependency failures and successful recovery.
- After successful recovery, closes the explicit base handle and client handle, then reloads the valid client chain and verifies `client_read() == 3` after full unload/reinitialization.
- User-confirmed Android/Termux PASS: three missing-indirect-dependency failures and three unresolved-indirect-symbol failures; valid-chain recovery; final-close/reload returns the base state to 3.


## v0.22.30-dev — indirect dependency failure and recovery

- Added `tests/so-dependency-failure-host.c` and `tests/e2e-so-dependency-failure.sh` to test failures encountered below the directly opened DSO: a missing `DT_NEEDED` library and an unresolved symbol in an indirect dependency.
- After both expected failures, the harness loads a valid `client → middle → base` chain and verifies the client can call through it, checking that failed loads do not poison later valid loads.
- Corrected the stale version banner in `tests/e2e-so-scope.sh` so it reports the current package version.
- Container structural/host-harness validation and Android/Termux runtime status are recorded in `VALIDATION-v0.22.30-dev.md`.


## v0.22.29-dev — multi-level DT_NEEDED chain and shared dependency lifetime

- Added base, middle, and client shared-object fixtures to exercise a two-edge `DT_NEEDED` chain (`client → middle → base`) using Aster-generated AArch64 DSOs.
- Added a target-runtime harness that loads two distinct clients sharing the same middle/base dependency chain, verifies function and global access across both edges, closes one client while the other remains usable, and closes the explicit base handle while the remaining client still works.
- After the final client closes, reloads the chain and verifies the base global returns to its initial value.
- Container checks and Android/Termux runtime status are recorded in `VALIDATION-v0.22.29-dev.md`.


## v0.22.28-dev — DT_NEEDED dependency lifetime coverage

- Added a target-runtime test that opens a dependency explicitly, then loads an importer with `DT_NEEDED` for that dependency and verifies imported function/global access.
- Closes the explicit dependency handle while the importer remains loaded and verifies the importer can still read, mutate, and call into the dependency.
- Closes the importer’s final handle, reloads it, and checks that the dependency’s mutable global returns to its initial value.
- Container validation and Android/Termux runtime status are recorded in `VALIDATION-v0.22.28-dev.md`.


## v0.22.27-dev — dynamic-loader error recovery and close-order coverage

- Added runtime checks that `dlopen` of a deliberately nonexistent path and `dlsym` of a deliberately nonexistent symbol report errors, after which a valid DSO load and valid exported-function calls still succeed.
- Added three-handle close-order coverage: close the middle handle first, then the first handle, confirm the last handle remains usable and sees shared state, close the final handle, and confirm a fresh load resets the zero-initialized global.
- Preserved all v0.22.26-dev repeated-handle, v0.22.25-dev lifecycle, `RTLD_GLOBAL`/`RTLD_LOCAL`, same-name isolation, cross-DSO import, and negative-linker regression tests.
- Container validation and Android/Termux runtime status are recorded in `VALIDATION-v0.22.27-dev.md`.


## v0.22.26-dev — repeated dlopen handles and final-reference lifecycle

- Added a runtime mode that opens the same DSO path twice with `RTLD_LOCAL`, verifies both handles resolve to the same live global state, verifies mutations are visible across handles, and verifies one `dlclose` does not invalidate the remaining handle.
- After both references are closed, the test reopens the DSO and checks the zero-initialized global state resets.
- Existing same-name symbol isolation and `RTLD_GLOBAL` visibility tests remain in the regression suite.
- Container validation and Android/Termux runtime status are recorded in `VALIDATION-v0.22.26-dev.md`.


## v0.22.25-dev — isolate DSO lifecycle validation from global scope

- Fixed the lifecycle regression harness after Android/Termux showed the reload state remained mutated when the same process had already loaded the DSO with `RTLD_GLOBAL`.
- Split the harness into `global` and `lifecycle` modes and run them as separate processes. The lifecycle mode uses `RTLD_LOCAL` from its first load so the test measures final-reference close/reopen behavior without assuming a globally loaded object must be unloaded.
- Preserved the v0.22.24-dev global lookup checks and v0.22.23-dev same-name symbol isolation tests.
- Container validation is recorded in `VALIDATION-v0.22.25-dev.md`; Android/Termux runtime validation is pending.


## v0.22.24-dev — RTLD_GLOBAL visibility and DSO reload lifecycle

- Extended the shared-object host regression with a `RTLD_GLOBAL` fixture whose function is resolved through `dlsym(RTLD_DEFAULT, ...)`.
- Verified that a second same-named DSO opened as `RTLD_LOCAL` keeps independent state and does not displace the first library's global lookup result.
- Added a `dlclose`/reopen test that checks the DSO's zero-initialized mutable global returns to its initial value after reload.
- Container validation is recorded in `VALIDATION-v0.22.24-dev.md`; device runtime remains pending until the e2e suite is run on Android/Termux.


## v0.22.23-dev — same-name DSO exports and RTLD_LOCAL isolation

- Added two shared-object fixtures that independently export the same names (`scope_state`, `scope_get`, `scope_bump`) but initialize and mutate their state differently.
- Added structural checks for each DSO's own defined dynamic symbols and explicit `DT_SONAME`.
- Added a strict C `dlopen`/`dlsym` harness checking handle-specific lookup, independent state, `RTLD_LOCAL` exclusion from `RTLD_DEFAULT`, and both load orders.
- Container validation covers strict compiler/harness builds and ELF structure. Android/Termux runtime validation remains pending until `tests/e2e-so-scope.sh` is run on device.


## v0.22.22-dev — shared-object negative diagnostics

- Added structural/link-time negative tests proving `link-so` rejects duplicate exported symbols with an actionable diagnostic.
- Added a missing-`DT_NEEDED` fixture and an unresolved dynamic function import fixture; structural checks verify their ELF metadata and undefined-symbol state.
- Added `tests/e2e-so-negative.sh` and a small `dlopen(RTLD_NOW)` host to verify the platform loader rejects both fixtures with diagnostics naming the missing dependency or symbol.
- Runtime negative tests require Android/Termux or an AArch64 runner; container validation only claims compiler/ELF structure checks unless execution evidence is available.

## v0.22.21-dev — cross-DSO imports from PIC ET_REL linked objects

- Extended `tests/so-dyn-checks.sh` to build the existing `extern fn`/`extern let` importer as PIC ET_REL and link it with `link-so`, then independently inspect `DT_NEEDED`, `R_AARCH64_JUMP_SLOT` and `R_AARCH64_GLOB_DAT` relocation targets.
- Extended `tests/e2e-so-import.sh` to load and exercise both the direct `build-so` importer and the PIC ET_REL → `link-so` importer through the same C ABI harness, checking external function calls plus reads and writes of the imported global.
- No new language syntax; this tightens verification of an existing dynamic-linking path.
- Container validation is recorded in `VALIDATION-v0.22.21-dev.md`. Android/Termux runtime validation is pending user execution of the updated e2e suite.

## v0.22.20-dev — five-object mutation and link-order regression

- Expanded multi-object PIC ET_REL linking to five independent objects.
- Added a cross-object mutation of `multi_shared` and verified that objects A and D observe the update after object E increments it.
- Added forward/reverse input-order shared-library builds and ABI harness checks for identical observable results.
- Container structural validation status is recorded in `VALIDATION-v0.22.20-dev.md`; Android/Termux runtime validation is pending.

## v0.22.19-dev — four-object `.rodata` and mutable-global regression

- Expanded the cross-object link test to four independent PIC ET_REL objects.
- Added a mutable global defined by object D and referenced from object A, alongside repeated private string literals and the existing cross-object function chain.
- Harness expects `multi_object_a=50`, `multi_object_helper=2`, `multi_object_b=8`, `multi_object_c=8`, `multi_object_chain_helper=1`, and `multi_object_d=40`.
- Container structural validation status is recorded in `VALIDATION-v0.22.19-dev.md`; Android/Termux runtime validation is pending.

## v0.22.18-dev — three-object .rodata and call-chain regression

- Expanded the multi-object regression to three independent PIC ET_REL objects, including a cross-object call chain and repeated private string-literal symbol names across objects.
- Extended the host ABI harness to verify five runtime results: `multi_object_a=10`, `multi_object_helper=2`, `multi_object_b=8`, `multi_object_c=8`, and `multi_object_chain_helper=1`.
- Container validation PASS: strict build, three-object `.rodata` structural suite, string-literal structural suite, and smoke checks through ELF structural/global layout validation. Full `tests/smoke.sh` reaches an expected host limitation when it attempts to execute AArch64 output (`Exec format error`); no runtime pass is claimed. Android/Termux runtime validation: pending user execution.


## v0.22.17-dev — fix live temporary preservation across calls

- Fixed AArch64 `MOV` encoding when copying a function-call return value from `w0`/`x0` into a nonzero temporary register. The old encoding reversed source and destination, corrupting expressions that keep an earlier value live across a later call.
- The v0.22.16-dev multi-object `.rodata` test exposed the defect: `helper() + strlen("object-A")` returned an unstable garbage value while isolated calls passed. The corrected move is now `MOV Wd, W0` or `MOV Xd, X0`.
- Updated the multi-object runtime regression to identify v0.22.17-dev and changed the e2e script to preserve build artifacts on failure for easier diagnosis.
- Container validation PASS: strict compiler build, multi-object and string-literal structural suites, linker/PIE/SO/RELRO/dynamic metadata/symbol-table/GNU-hash checks; disassembly confirms `mov w1, w0` is now encoded in the correct direction. The container cannot execute AArch64 output. Android/Termux runtime validation: pending user execution.

## v0.22.16-dev — multi-object .rodata merge regression coverage

- Added two independent PIC object examples, each with its own string literals; one object calls a function defined by the other.
- Added structural and Termux end-to-end scripts for one `link-so` command that merges both ET_REL objects. Checks cover exported symbols, `libc.so` dependency, AArch64 ELF identity, and an R-only `.rodata` load segment.
- Runtime harness expects `multi_object_a=9`, `multi_object_helper=1`, and `multi_object_b=8`, exercising each object's string offset plus a cross-object `CALL26` relocation.
- Container validation PASS: strict build, new multi-object `.rodata` structural suite, existing string-literal structural suite, and linker regression suite. The new test exposed and fixed duplicate private string-symbol names across input objects by namespacing symbols per object and remapping GOT relocation references.
- Android/Termux runtime validation: FAIL on first user run (`multi_object_a=435933185`, then `-1373868031` on rerun; helper and B functions returned expected values). The failure exposed a call-result register-move encoding bug, fixed in v0.22.17-dev.


## v0.22.15-dev — string literal escape regression coverage

- Extended end-to-end string-literal coverage for embedded NUL (`\\0`) and combined escaped quote/backslash sequences. The tests confirm C `strlen` stops at the first embedded NUL and that escaped quote/backslash bytes are emitted without accidental truncation or escape reinterpretation.
- Extended the strict C ABI harness to call the new wrappers through each supported shared-object path. Existing direct `build-so`, PIC ET_REL → `link-so`, `link-obj`, and `link-pie` checks remain in the suite.
- Container validation: pending in this working revision until the structural script is run.
- Android/Termux runtime validation: pending user execution.


## v0.22.14-dev — executable output permission fix

- Fixed executable ELF outputs written by `build-elf`, `build-pie`, `link-obj`, and `link-pie` lacking execute permission. The ELF writer now closes the file and applies executable mode; failures are reported instead of silently leaving an un-runnable output.
- Extended `tests/c-string-literals-structural.sh` to assert that linked ET_EXEC and static PIE outputs are executable files.
- Container validation PASS: strict compiler build, complete string-literal structural suite including execute-bit checks, pointer and pointer-memory structural suites. The mixed ptr/i32 suite was started in a combined run that hit the command time limit; it is not claimed as passed in this run.
- Android/Termux runtime validation: pending user execution.

## v0.22.13-dev — executable linker .rodata support

- `link-obj` and `link-pie` now accept ET_REL objects containing `.rodata` instead of rejecting them.
- Final ET_EXEC and static PIE writers place `.rodata` on its own page-aligned `PT_LOAD` segment with read-only, non-executable permissions; `.data`/`.bss` remain in the writable segment.
- Symbol values and ADRP/ADD relocations now resolve string-literal symbols in `.rodata`; linker summary reports merged rodata byte count.
- Added `examples/string_literal_exec.ast`; structural tests verify ET_EXEC/ET_DYN headers and R-only load segments, while the Termux e2e test executes both outputs and checks that `load_u8` reads the initial `A` byte (exit status 74).
- Container validation PASS: strict build, string-literal structural suite, pointer and pointer-memory structural suites, mixed ptr/i32 ABI structural suite, linker equivalence suite, dynamic shared-object checks, and RELRO checks. An earlier combined run timed out; key suites were subsequently run individually and passed.
- Android/Termux runtime validation: pending user execution of the updated e2e script.


## v0.22.12-dev — relocatable read-only string literal data

- `build-obj` now emits string literal symbols and bytes in an allocated, non-writable `.rodata` section, including for PIC objects.
- `link-so` reads `.rodata` from ET_REL PIC objects and merges it into the output shared object's dedicated read-only, non-executable `PT_LOAD` segment; symbol values and GOT relocations preserve the literal address.
- Added structural coverage for `build-obj --pic` → `link-so`, verifies the linked `.rodata` section and R-only load segment, and checks that `link-obj`/`link-pie` reject unsupported `.rodata` rather than misplacing it.
- Container validation PASS: strict compiler build, direct `build-so` literal tests, ET_REL `.rodata` structure, linked SO section/segment checks, and strict C harness compile.
- Android/Termux runtime validation: USER-CONFIRMED PASS. User reported both direct `build-so` and `build-obj --pic` + `link-so` runs passing, with lengths 17/6, comparisons 0, and internal pointer-call checks passing.
- At this version, `link-obj` and `link-pie` did not yet support `.rodata`; v0.22.13-dev adds those paths.


## v0.22.11-dev — read-only string literal storage

- User-confirmed Android/Termux runtime PASS: literal lengths, equality, escaped string, and internal pointer-signature call outputs all matched expectations.

- Direct `build-so` output now places string literals in `.rodata` with a dedicated read-only, non-executable `PT_LOAD` segment.
- Kept mutable `.data` in its own read/write segment; GOT-style literal address slots relocate to `.rodata` virtual addresses.
- At v0.22.11-dev, `build-obj` rejected string literals; v0.22.12-dev adds ET_REL `.rodata` for PIC objects and `link-so`.
- Container validation PASS: strict build, string-literal `.rodata`/R-only PT_LOAD structural check, strict C harness compile, mixed ptr/i32 structural regression, pointer and pointer-memory structural checks, dynamic-linker checks, and RELRO checks. Some additional legacy pointer/hash scripts were not completed due to execution timeout.
- Android/Termux runtime validation: pending user execution.


## v0.22.10-dev — mixed pointer/integer stack ABI regression

- Added a mixed-signature stress fixture with ten alternating `ptr` and `i32` parameters, forcing arguments beyond the first eight AAPCS64 argument slots onto the stack.
- Added internal forwarding calls and a pointer-return check for a pointer passed in a stack argument slot.
- Added `tests/c-mixed-ptr-stack-structural.sh`, `tests/c-mixed-ptr-stack-host.c`, and `tests/e2e-c-mixed-ptr-stack.sh`.
- Container validation PASS: strict compiler build, ET_DYN export checks, and strict C harness compilation.
- Android/Termux runtime validation: USER-CONFIRMED PASS. User reported `mixed_sum=31`, identical stack-passed pointer/expected addresses, and both mixed-ABI PASS lines.
- No new language syntax in this version. Relocatable-object `.rodata` and pointer bounds/lifetime analysis remain future work.


## v0.22.34-dev — live dependency chain integrity during loader failures

- Extends `tests/so-dependency-failure-host.c` to keep a valid client/base chain loaded while both a missing indirect dependency and an unresolved symbol in another chain fail to load.
- Mutates the live chain's shared state from 3 to 4 before the failed loads and verifies the existing chain remains callable and still reports 4 afterwards.
- Retains repeated failure/`dlerror()` consumption, recovery, and final-close/reload checks (fresh state returns to 3).
- Container strict-build, shell, ELF fixture, and ZIP checks: pending for this package. Android/Termux runtime: pending user execution.

## v0.22.9-dev — Aster-to-Aster pointer-signature calls

- Enabled calls between Aster functions with `ptr` parameters and/or `ptr` return types, reusing the existing AAPCS64 pointer-aware argument-slot lowering.
- Added string-literal wrappers that pass pointers through an Aster identity function before calling Bionic `strlen`/`memcmp`.
- Updated the earlier pointer structural regression test: pointer-signature internal calls are now expected to compile.
- Container validation PASS: strict compiler build; pointer structural test accepts internal ptr argument/return calls; string-literal ELF/import checks and strict C harness compile pass.
- Android/Termux runtime validation: USER-CONFIRMED PASS. User reported `literal_strlen=17`, `literal_compare=0`, `escaped_strlen=6`, `internal_literal_strlen=17`, `internal_literal_compare=0`, and both string-literal/pointer-call PASS lines.
- Limitations at this release: no pointer bounds/lifetime checks; literals still reside in `.data` until v0.22.11-dev.


## v0.22.8-dev — NUL-terminated string literals

- Added double-quoted string literal expressions that evaluate to `ptr`.
- Added common escapes (`\\`, `\"`, `\n`, `\r`, `\t`, `\0`) and a compiler-added trailing NUL byte.
- Literal bytes are emitted into static `.data`; calls into Bionic `strlen` and `memcmp` can consume them through external pointer arguments.
- Added strict structural and target-device C ABI test scripts.
- Container structural checks pass; Android/Termux runtime was confirmed PASS by user: `literal_strlen=17`, `literal_compare=0`, `escaped_strlen=6`, with both string-literal PASS lines.
- Limitation: data is not yet in a protected `.rodata` segment; bounds/lifetime checking remains unsupported; pointer-signature internal Aster calls are added in v0.22.9-dev.


## v0.22.7-dev — external pointer-argument calls into Bionic

- External `extern fn` declarations may now accept `ptr` arguments. Call lowering uses 64-bit X-register argument moves/stores for pointer parameters, preserves i32 W-register handling, and places stack arguments in AAPCS64 8-byte slots.
- Added `examples/c_libc_strings.ast`, wrapping `strlen(ptr) -> i32` and `memcmp(ptr, ptr, i32) -> i32`; C supplies NUL-terminated string buffers.
- Added `tests/c-libc-strings-host.c`, `tests/c-libc-strings-structural.sh`, and `tests/e2e-c-libc-strings.sh`.
- Container PASS: strict compiler build; generated AArch64 ET_DYN; exported wrapper and imported `strlen`/`memcmp` symbol checks; `DT_NEEDED libc.so`; strict C harness compile.
- Android/Termux runtime acceptance: USER-CONFIRMED PASS (`literal_strlen=17`, `literal_compare=0`, `escaped_strlen=6`, `internal_literal_strlen=17`, `internal_literal_compare=0`; pointer structural checks passed).
- Not implemented yet: Aster string-literal syntax/static string data, `size_t`, first-class `u8`, pointer-signature Aster-to-Aster calls, allocation/lifetime checks.

This file is the canonical compact milestone ledger. Keep it synchronized whenever the compiler version, language features, or acceptance status changes. “Device PASS” means the user supplied a successful Android/Termux run log; container-only checks are listed separately and are not device acceptance.

## v0.22.6-dev — unsigned byte memory intrinsics

- Added `load_u8(ptr) -> i32` and `store_u8(ptr, i32) -> i32` compiler intrinsics.
- `load_u8` emits `LDRB W`, zero-extending byte values; `store_u8` emits `STRB W`, writing only the low 8 bits.
- Added `examples/c_ptr_u8.ast`, `tests/c-ptr-u8-host.c`, `tests/c-ptr-u8-structural.sh`, and `tests/e2e-c-ptr-u8.sh`.
- Container checks: strict compiler build, AArch64 ELF/opcode inspection, strict C harness compile.
- User-confirmed Android/Termux PASS: `load_0x80=128`, `stored_low_byte=0xff`, LDRB/STRB and export checks, strict C harness.
- Not yet implemented: string literals, first-class `u8` type, pointer-signature Aster-to-Aster calls.

## v0.22.5-dev — byte-based pointer arithmetic

- Added `ptr + i32`, `i32 + ptr`, and `ptr - i32`; offsets are signed byte offsets, not element-scaled offsets.
- Code generation uses AArch64 `ADD/SUB Xd, Xn, Wm, SXTW` extended-register operations, preserving the 64-bit address and sign-extending negative offsets.
- Added `examples/c_ptr_arithmetic.ast`, `tests/c-ptr-arithmetic-host.c`, `tests/c-ptr-arithmetic-structural.sh`, and `tests/e2e-c-ptr-arithmetic.sh`.
- Container acceptance intended: strict C++ compiler build, AArch64 ELF/opcode/export inspection, and strict C harness compilation.
- User-confirmed Android/Termux PASS: byte-based pointer addition/subtraction, signed i32 offsets, reversed addition, ELF/opcode checks, and `ptr + ptr` diagnostic.
- Not included yet: byte loads/stores, string literals, Bionic string calls, Aster-to-Aster calls to pointer-signature functions, bounds/lifetime checking.

## v0.22.4-dev — raw i32 pointer memory access

- Added `*p` i32 load and `*p = value;` i32 store using AArch64 `LDR W`/`STR W`.
- User-confirmed Android/Termux PASS: load `19088743`; store `-123456789`; C memory reflects `-123456789`; type diagnostic and ELF checks passed.

## v0.22.3-dev — initial pointer ABI slice

- Added 64-bit `ptr` function arguments, local slots, and return values; pointer echo and null-pointer round-trip.
- User-confirmed Android/Termux PASS: C -> Aster -> C pointer identity; input and output address matched; null pointer round-trip passed.

## v0.22.2 — integer C ABI stack arguments and Bionic libc

- Added and tested 1/8/12-argument integer exports and Aster-to-Aster 12-argument calls, including stack-passed arguments 9–12.
- User-confirmed Android/Termux PASS: `aster_sum12(1..12)=78`, `aster_mix12(...)=94`, `aster_call_sum12()=78`; Bionic `abs(int)` import passed.

## v0.22.1 — 8-argument integer C ABI

- User-confirmed Android/Termux PASS: `aster_sum8(1..8)=36`, `aster_mix8(80,7,6,5,4,3,2,1)=76`, and Bionic `abs(int)`.

## v0.22.0 — initial integer C ABI / Bionic smoke test

- User-confirmed Android/Termux PASS: C called Aster `aster_abs`; Aster imported Bionic `abs(int)` through `libc.so`.

## Test-status policy

- Never promote “structural check”, “strict compile”, or “ELF inspection” to runtime PASS.
- AArch64 Android shared objects require execution on an Android/AArch64 host or a suitable emulator. The development container's `Exec format error` is an environment limitation, not a target-device test result.
- After a user reports device results, update this ledger and the current release notes with the exact observed outcomes.
