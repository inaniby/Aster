#!/bin/sh
# v0.23.13-dev: version/doc-sync regression checks.
#
# The version string is one of the few things in this project that is written
# down in more than one place, and it drifted once: the usage banner carried
# its own copy and still read v0.23.12-dev while the binary was v0.23.13-dev.
# Nothing caught it, because nothing looked. These checks are the thing that
# looks. They need no compiler, no qemu and no toolchain, so they run on every
# runner — which is the point, since a version is exactly the kind of detail a
# skipped suite would let rot.
set -eu
cd "$(dirname "$0")/.."

# The single source of truth: the macro both kVersion and the usage banner
# expand. It is read out of the source rather than out of the binary so that a
# banner that disagrees with the source is a finding, not the thing measured.
VER=$(sed -n 's/^#define ASTER_VERSION_STRING "\(.*\)"$/\1/p' src/common/common.h | head -1)
if [ -z "$VER" ]; then
    echo "FAIL: could not read ASTER_VERSION_STRING from src/common/common.h" >&2
    exit 1
fi

# 1) The banner the user actually sees must name that version.
banner=$(./aster --help 2>&1 | head -1)
case "$banner" in
    *"$VER"*) : ;;
    *) echo "FAIL: usage banner '$banner' does not name $VER" >&2; exit 1 ;;
esac
echo "OK: usage banner names the version the binary was built with ($VER)"

# 2) kVersion must be *that macro*, not a second literal someone has to remember
#    to edit — which is exactly how the banner came to name a version the binary
#    did not have.
grep -q '^inline constexpr const char\* kVersion = ASTER_VERSION_STRING;$' src/common/common.h \
    || { echo "FAIL: kVersion is no longer defined from ASTER_VERSION_STRING" >&2; exit 1; }
echo "OK: kVersion expands the shared version macro"

# CMake carries the same version for its project() metadata. It is the one
# build system file that names a version, and a bump that forgets it would
# ship a CMake project claiming an older release than the binary it builds.
cmake_ver=$(sed -n 's/^project(aster_bootstrap VERSION \([0-9][0-9.]*\) .*/\1/p' \
    CMakeLists.txt | head -1)
expect_ver=${VER%-dev}
if [ -z "$cmake_ver" ]; then
    echo "FAIL: could not read the project version from CMakeLists.txt" >&2
    exit 1
fi
if [ "$cmake_ver" != "$expect_ver" ]; then
    echo "FAIL: CMakeLists.txt project version is $cmake_ver, source is $expect_ver" >&2
    exit 1
fi
echo "OK: CMakeLists.txt project version matches the source ($expect_ver)"

# 3) The version literal must appear exactly once in the source: in the macro
#    itself. A second copy is a second chance to forget to update it.
# Quoted, because the version is also mentioned in comments ("// v0.23.13-dev:
# ...") and those are not copies of the literal -- only a `"..."` occurrence is.
count=$(grep -c "\"$VER\"" src/common/common.h || true)
if [ "$count" != "1" ]; then
    echo "FAIL: the literal \"$VER\" appears $count times in src/common/common.h; it must appear once (the shared macro)" >&2
    exit 1
fi
echo "OK: the version literal has exactly one home in the source"

# 3) README's title must carry it — the first thing anyone reads.
if ! head -1 README.md | grep -q "$VER"; then
    echo "FAIL: README.md title does not name $VER: $(head -1 README.md)" >&2
    exit 1
fi
echo "OK: README.md title names $VER"

# The architecture map states the size of the translation unit. It once said
# "~2.5k lines" while the file had grown past 13k; a stale size is how a reader
# concludes the document is about a compiler that no longer exists. Keep the
# claim within 10% of the real file so a major change forces a doc review.
arch_k=$(sed -n 's/^One C++17 driver translation unit, ~\([0-9][0-9]*\)k lines,.*/\1/p' \
    docs/ARCHITECTURE.md | head -1)
if [ -z "$arch_k" ]; then
    echo "FAIL: could not read the line-count claim from docs/ARCHITECTURE.md" >&2
    exit 1
fi
actual_lines=$(wc -l < src/aster.cpp | tr -d ' ')
arch_lo=$((arch_k * 900))
arch_hi=$((arch_k * 1100))
if [ "$actual_lines" -lt "$arch_lo" ] || [ "$actual_lines" -gt "$arch_hi" ]; then
    echo "FAIL: docs/ARCHITECTURE.md claims ~${arch_k}k lines; src/aster.cpp has $actual_lines (allowed ${arch_lo}-${arch_hi})" >&2
    exit 1
fi
echo "OK: docs/ARCHITECTURE.md line-count claim (~${arch_k}k) matches src/aster.cpp ($actual_lines)"

# 4) VERSION_HISTORY's newest entry must be this version (its first heading).
top=$(grep -m1 '^## ' docs/VERSION_HISTORY.md)
case "$top" in
    *"$VER"*) : ;;
    *) echo "FAIL: newest docs/VERSION_HISTORY.md entry is '$top', not $VER" >&2; exit 1 ;;
esac
echo "OK: docs/VERSION_HISTORY.md's newest entry is $VER"

# 5) Every shipped version ships its own validation report (named with the
#    version's own "v" prefix, as every report in this project is).
if [ ! -f "docs/validations/VALIDATION-v$VER.md" ]; then
    echo "FAIL: docs/validations/VALIDATION-v$VER.md does not exist" >&2
    exit 1
fi
echo "OK: docs/validations/VALIDATION-v$VER.md exists"

# 6) The feature summary must not regress to the pre-Android text. It was true
#    at v0.18 and has been false since v0.23.46-dev; a reader who lands on that
#    sentence concludes the project does not do what every section above it
#    demonstrates. The same sentence was copied into docs/language-spec.md, so
#    both files are checked.
stale_claim='Android NativeActivity, APK packaging/signing, runtime APIs, and self-hosting are'
if grep -q "$stale_claim.*not implemented" README.md; then
    echo "FAIL: README still claims Android/APK/runtime/self-hosting are not implemented" >&2
    exit 1
fi
if grep -q "$stale_claim.*not implemented" docs/language-spec.md; then
    echo "FAIL: docs/language-spec.md still claims Android/APK/runtime/self-hosting are not implemented" >&2
    exit 1
fi
echo "OK: neither README nor docs/language-spec.md claims the shipped products are unimplemented"

# The call-nesting limit was 124 in the pre-pointer-ABI compiler and is 14 (or
# 4 for struct results) now. A stale number is worse than no number: it sends a
# reader debugging a limit the compiler no longer has.
if grep -Eq 'pointer-signature Aster-to-Aster calls are not yet supported|124 levels of nested calls' README.md docs/language-spec.md; then
    echo "FAIL: a document still carries a retired call-nesting/pointer-call limit" >&2
    exit 1
fi
echo "OK: the retired 124-level / pointer-signature-call claims are gone"

# 7) Four documents open with a "this document describes version X" status
#    line. They are prose, not metadata, so a version bump has to edit them by
#    hand — and v0.23.70-dev proved the point: docs/ROADMAP.md and
#    docs/language-reference.md still opened with v0.23.69-dev while everything
#    else said v0.23.70-dev. Check the first such line in the first eight lines
#    of each file, so a historical mention further down cannot satisfy it.
check_status_line() {
    doc=$1; prefix=$2
    line=$(sed -n '1,8p' "$doc" | grep -m1 "^\*\*$prefix" || true)
    if [ -z "$line" ]; then
        echo "FAIL: $doc has no '$prefix' status line in its opening" >&2
        exit 1
    fi
    case "$line" in
        *"v$VER"*) : ;;
        *) echo "FAIL: $doc opens with '$line', which does not name $VER" >&2
           exit 1 ;;
    esac
    echo "OK: $doc status line names $VER"
}
check_status_line docs/ROADMAP.md              'Status as of'
check_status_line docs/ARCHITECTURE.md         'As of'
check_status_line docs/FEATURE_STATUS.md       'As of'
check_status_line docs/language-reference.md 'Applies to:'

# 8) The gate paragraph in README states the current suite count and the size
#    of src/aster.cpp. Both drifted silently once: the paragraph still said
#    115 suites when DEFAULT_SUITES had grown to 153, and quoted a coverage
#    measurement from the 115-suite era. The suite count is exact — it is
#    cheap to keep in step, and the count is the thing that changed — while
#    the line count is checked within the same 10% band as the docs/ARCHITECTURE.md
#    claim above, because a one-line compiler edit must not redden this suite.
readme_suites=$(grep -A1 'The gate now runs' README.md | tr '\n' ' ' \
    | sed -n 's/.*The gate now runs \*\*\([0-9][0-9]*\)\*\* suites.*/\1/p' | head -1)
if [ -z "$readme_suites" ]; then
    echo "FAIL: could not read the suite count from README.md ('The gate now runs **N** suites')" >&2
    exit 1
fi
suite_total=$(sed -n '/^DEFAULT_SUITES="/,/^"$/p' tests/ci.sh | sed '1d;$d' | wc -w | tr -d ' ')
if [ "$readme_suites" != "$suite_total" ]; then
    echo "FAIL: README.md says the gate runs $readme_suites suites; DEFAULT_SUITES in tests/ci.sh has $suite_total" >&2
    exit 1
fi
echo "OK: README.md suite count ($readme_suites) matches DEFAULT_SUITES in tests/ci.sh"

readme_lines=$(sed -n 's/.*src\/aster.cpp[`]* is \([0-9][0-9,]*\) lines.*/\1/p' README.md | head -1 | tr -d ',')
if [ -z "$readme_lines" ]; then
    echo "FAIL: could not read the line count from README.md ('src/aster.cpp is N lines')" >&2
    exit 1
fi
actual_lines=$(wc -l < src/aster.cpp | tr -d ' ')
readme_lo=$((readme_lines * 9 / 10))
readme_hi=$((readme_lines * 11 / 10))
if [ "$actual_lines" -lt "$readme_lo" ] || [ "$actual_lines" -gt "$readme_hi" ]; then
    echo "FAIL: README.md says src/aster.cpp is $readme_lines lines; it has $actual_lines (allowed ${readme_lo}-${readme_hi})" >&2
    exit 1
fi
echo "OK: README.md line-count claim ($readme_lines) matches src/aster.cpp ($actual_lines)"

# 9) The same paragraph states the mutation census (suites declaring mutant
#    builds, and the caught figure a green gate reports). The census is a
#    static grep over the suites — no toolchain — so it is re-derived here
#    with the same pattern tests/mutation-score-checks.sh uses, and the README
#    numbers must match it exactly. The coverage percentage next to it cannot
#    be pinned this way: it needs a --coverage build and a full corpus drive,
#    which is what tests/coverage-checks.sh itself does on every gate run.
readme_mut_suites=$(sed -n 's/.* \([0-9][0-9]*\) suites declaring \([0-9][0-9]*\) mutant builds.*/\1/p' README.md | head -1)
readme_mutants=$(sed -n 's/.* \([0-9][0-9]*\) suites declaring \([0-9][0-9]*\) mutant builds.*/\2/p' README.md | head -1)
readme_caught=$(sed -n 's/.*reports \*\*\([0-9][0-9]*\)\/\([0-9][0-9]*\) caught.*/\1 \2/p' README.md | head -1)
if [ -z "$readme_mut_suites" ] || [ -z "$readme_mutants" ] || [ -z "$readme_caught" ]; then
    echo "FAIL: could not read the mutation census from README.md" >&2
    exit 1
fi
mut_suites=0
mut_total=0
for f in tests/*-checks.sh; do
    n=$(grep -cE '^[[:space:]]*(mutate|build_mutant|mutate_and_check)[[:space:]]+["'"'"'$A-Za-z0-9_]' "$f" || true)
    [ "$n" -gt 0 ] || continue
    mut_suites=$((mut_suites + 1))
    mut_total=$((mut_total + n))
done
if [ "$readme_mut_suites" != "$mut_suites" ] || [ "$readme_mutants" != "$mut_total" ]; then
    echo "FAIL: README.md says $readme_mut_suites suites declare $readme_mutants mutant builds; the census over tests/*-checks.sh is $mut_suites suites, $mut_total mutants" >&2
    exit 1
fi
if [ "$readme_caught" != "$mut_total $mut_total" ]; then
    echo "FAIL: README.md reports '$readme_caught' caught; a green gate means $mut_total/$mut_total" >&2
    exit 1
fi
echo "OK: README.md mutation census ($mut_suites suites, $mut_total mutants, $mut_total/$mut_total caught) matches the suite census"

echo "=== version checks: ALL PASSED ==="
