# VALIDATION — v0.24.0-dev

P8 merge validation record (2026-12-13). The `aster-t` branch (P0–P7)
merges into `main` by fast-forward from `6218d21`, tagged
`pre-t-merge-6218d21` before the merge. Version positions:
`#define ASTER_VERSION_STRING "0.24.0-dev"` in `src/common/common.h`;
`project(aster_bootstrap VERSION 0.24.0 LANGUAGES CXX)` in
`CMakeLists.txt`; 21 suite version guards re-pinned to the new version
and repointed at `src/common/common.h`; package suites track the
standard-library version; `tests/baseline/v0.24.0-dev/example-hashes.txt`
is a byte-identical copy of the v0.23.82-dev 393-row snapshot (no row is
an APK, and elf/obj/so products embed no version string).

## Evidence

- Per-phase device evidence P4–P7g: both carriers （安卓窗口 /
  安卓原生窗口） passed on the user's phone at each phase; P7g closed
  79/79 basic-library files in program, placeholders 17 named.
- `tests/tls-checks.sh` updated to the TLSDESC form and run green
  (9 layers, qemu + 3-thread dlopen witness, old-IE-form FAIL legs
  permanent).
- Post-merge directed verification (strict -O2 -Werror rebuild,
  tools/check-*.sh directed suites, 8-sample three-diff) is recorded in
  `~/workspace/aster-adapt-t/P8-LOG.md`.
- The full gate (tests/ci.sh, 196 suites) runs at the nightly 01:00
  slot; push to origin follows a green gate (S4-AT-44/45). Known
  pre-existing staleness the gate will surface: ~540 source-guard greps
  in 64 suites still name `src/aster.cpp` for strings that moved to
  modules in P1 — a mechanical repoint segment is the follow-up, not a
  merge blocker recorded here.
