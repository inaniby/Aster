# tests/lib/srcs.sh — the multi-file compiler source tree, for suites that
# guard, mutate or rebuild compiler sources.
#
# Since the P1 module split the compiler is no longer the single translation
# unit src/aster.cpp: the driver remains there, but the lexer, parser, sema,
# codegen, linker, packaging and the .t/DEX/binding/manifest modules live in
# their own files under src/.  A suite that greps src/aster.cpp for a string
# that moved, or that seds a copy of src/aster.cpp and compiles it alone,
# asserts on a tree that no longer exists.  This library is the one place
# that knows the new shape:
#
#   . tests/lib/srcs.sh
#
#   ASTER_SRCS                     the README build command's TU list
#   aster_count_cF  PAT FILE...    lines matching fixed PAT, summed
#   aster_count_oF  PAT FILE...    occurrences of fixed PAT, summed
#   aster_count_c   PAT FILE...    lines matching regex PAT, summed
#   aster_count_o   PAT FILE...    occurrences of regex PAT, summed
#   aster_shadow_init DIR          copy src/ to DIR/src (a mutant tree)
#   aster_shadow_build DIR OUT     build the compiler from DIR/src; only the
#                                  TUs a changed file reaches are recompiled,
#                                  the rest link from the object cache.
#                                  Returns 3 when DIR/src is identical to
#                                  src/ (the mutation did not apply: blind),
#                                  0 on success, other on compile failure.
#   aster_mutant_sed SCRIPT OUT DIR
#                                  shadow + sed SCRIPT on every source file
#                                  + shadow_build.  Applying the script to
#                                  every file is the post-split equivalent
#                                  of applying it to the old single file:
#                                  twin copies (sema/codegen) both mutate.
#   aster_mutant_replace OUT DIR OLD NEW [OLD NEW...]
#                                  shadow + literal replace in every source
#                                  file + shadow_build; 3 if an OLD is
#                                  nowhere in the tree.
#   aster_cold_build OUT DIR       build the compiler from HEAD's src/ tree
#                                  (the cold binary the complete/registry
#                                  suites compare the worktree build against)
#
# The object cache holds one -O2 object per TU, keyed by a hash of the whole
# src/ tree plus the compiler identity, under $ASTER_OBJ_CACHE (ci.sh points
# it at its artifact dir so suites share it; standalone runs default to
# ${TMPDIR:-/tmp}/aster-obj-cache).  Objects are built with -MMD so a mutant
# header recompiles exactly the TUs whose dependency files name it.  The
# cache build uses -w: strictness is ci.sh's one strict build and each
# suite's own $CXX build (served by cxx-cache.sh); these objects exist so a
# mutant relinks in one TU instead of thirty-three.

ASTER_SRCS='src/aster.cpp src/common/common.cpp src/common/ast.cpp
src/lexer/cn_lexer.cpp src/parser/cn_parser.cpp src/parser/cn_formatter.cpp
src/sema/sema.cpp src/backend-aarch64/linker.cpp src/packaging/packaging.cpp
src/cli/cli.cpp src/ir/ir.cpp src/ir/t_lowering.cpp
src/parser/t_frontend/t_lexer.cpp src/parser/t_frontend/t_code_a.cpp
src/parser/t_frontend/t_parser.cpp src/parser/t_frontend/t_frontend.cpp
src/backend-dex/dex_emit.cpp src/backend-dex/multidex.cpp
src/backend-dex/carrier.cpp src/backend-dex/peer.cpp
src/backend-dex/tj_lower.cpp src/parser/java_frontend/java_frontend.cpp
src/backend-dex/java_compile.cpp src/binding/zip_reader.cpp
src/binding/class_file.cpp src/binding/archive.cpp
src/binding/binding_table.cpp src/binding/d8_convert.cpp
src/binding/sha256.cpp src/manifest/xml.cpp src/manifest/axml.cpp
src/manifest/manifest.cpp src/manifest/aar_manifest.cpp
src/verify/apk_dex_verify.cpp src/resources/aar_resources.cpp'

# Every compiler source file (guards, shadow copies, hashes walk this set).
aster_src_files() {
    find src -type f \( -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \
        -o -name '*.def' \) | LC_ALL=C sort
}

aster_src_hash() { # [root] — hash of the src/ tree under root (default .)
    (cd "${1:-.}" && aster_src_files | xargs sha256sum | sha256sum \
        | awk '{print $1}')
}

aster_cxx() { printf '%s\n' "${REAL_CXX:-${CXX:-c++}}"; }

# --- counting guards -------------------------------------------------------
# grep -c on several files prints file:count lines; a count guard that used
# to read one file now sums the files the string lives in, keeping the
# expected total (twins included) exactly what it was.
aster_count_cF() { _p=$1; shift; grep -cF -- "$_p" "$@" 2>/dev/null \
    | awk -F: '{s+=$NF} END {print s+0}'; }
aster_count_oF() { _p=$1; shift; grep -oF -- "$_p" "$@" 2>/dev/null \
    | wc -l | tr -d ' '; }
aster_count_c() { _p=$1; shift; grep -c -- "$_p" "$@" 2>/dev/null \
    | awk -F: '{s+=$NF} END {print s+0}'; }
aster_count_o() { _p=$1; shift; grep -o -- "$_p" "$@" 2>/dev/null \
    | wc -l | tr -d ' '; }

# --- object cache ----------------------------------------------------------
aster_obj_dir() {
    _base=${ASTER_OBJ_CACHE:-${TMPDIR:-/tmp}/aster-obj-cache}
    _key=$( { aster_src_hash; aster_cxx; $(aster_cxx) --version 2>/dev/null \
        | head -1; } | sha256sum | cut -c1-16)
    printf '%s/%s\n' "$_base" "$_key"
}

aster_obj_name() { printf '%s.o\n' "$(printf '%s' "$1" | tr / _)"; }

# Build any missing cache objects (serially; flock when available so
# parallel suites sharing the cache do not compile the same TU twice).
aster_ensure_objs() {
    _dir=$(aster_obj_dir)
    mkdir -p "$_dir" || return 1
    if command -v flock >/dev/null 2>&1; then
        exec 9>"$_dir.lock" || return 1
        flock 9 || return 1
    fi
    _rc=0
    for _src in $ASTER_SRCS; do
        _obj="$_dir/$(aster_obj_name "$_src")"
        if [ ! -f "$_obj" ] || [ ! -f "$_obj.d" ]; then
            if ! $(aster_cxx) -std=c++17 -O2 -w -Isrc -MMD -MF "$_obj.d" \
                    -c "$_src" -o "$_obj.tmp.$$" 2>"$_obj.log"; then
                cat "$_obj.log" >&2
                rm -f "$_obj.tmp.$$"
                _rc=1
                break
            fi
            mv "$_obj.tmp.$$" "$_obj"
        fi
    done
    if command -v flock >/dev/null 2>&1; then
        flock -u 9
        exec 9>&-
    fi
    [ "$_rc" -eq 0 ] && printf '%s\n' "$_dir"
    return $_rc
}

# --- shadow (mutant) trees -------------------------------------------------
aster_shadow_init() { # DIR
    rm -rf "$1"
    mkdir -p "$1" || return 1
    cp -r src "$1/src"
}

# aster_shadow_build DIR OUT — see header.  Changed files are found by
# comparing DIR/src against src/; affected TUs are those changed themselves
# or whose cache dependency file names a changed file.
aster_shadow_build() {
    _dir=$1; _out=$2
    _changed=''
    for _f in $(aster_src_files); do
        if ! cmp -s "$_f" "$_dir/$_f"; then
            _changed="$_changed $_f"
        fi
    done
    [ -n "$_changed" ] || return 3
    _cache=$(aster_ensure_objs) || return 1
    mkdir -p "$_dir/obj" || return 1
    _objs=''
    for _src in $ASTER_SRCS; do
        _obj="$_cache/$(aster_obj_name "$_src")"
        _affected=0
        for _f in $_changed; do
            case " $_src " in *" $_f "*) _affected=1 ;; esac
            if [ "$_affected" -eq 0 ] && [ -f "$_obj.d" ] \
                    && grep -qF " $_f " "$_obj.d"; then
                _affected=1
            fi
            if [ "$_affected" -eq 0 ] && [ -f "$_obj.d" ] \
                    && grep -qF " $_f\\" "$_obj.d"; then
                _affected=1
            fi
        done
        if [ "$_affected" -eq 1 ]; then
            _mobj="$_dir/obj/$(aster_obj_name "$_src")"
            # -O0: a mutant compiler's emitted code does not depend on
            # how the mutant itself was optimised, and -O0 recompiles
            # the driver TU in roughly half the -O2 time.
            if ! $(aster_cxx) -std=c++17 -O0 -w -I"$_dir/src" \
                    -c "$_dir/$_src" -o "$_mobj" 2>"$_mobj.log"; then
                cat "$_mobj.log" >&2
                return 1
            fi
            _objs="$_objs $_mobj"
        else
            _objs="$_objs $_obj"
        fi
    done
    $(aster_cxx) $_objs -o "$_out"
}

aster_mutant_sed() { # SCRIPT OUT DIR
    aster_shadow_init "$3" || return 1
    for _f in $(cd "$3" && aster_src_files); do
        sed -i "$1" "$3/$_f" || return 1
    done
    aster_shadow_build "$3" "$2"
}

aster_mutant_replace() { # OUT DIR OLD NEW [OLD NEW...]
    _out=$1; _dir=$2; shift 2
    aster_shadow_init "$_dir" || return 1
    while [ $# -ge 2 ]; do
        OLD=$1 NEW=$2; shift 2
        if ! grep -rqF -- "$OLD" "$_dir/src"; then
            return 3
        fi
        OLD=$OLD NEW=$NEW python3 - "$_dir" <<'PY' || return 1
import os, pathlib, sys
old = os.environ['OLD']; new = os.environ['NEW']
for p in sorted(pathlib.Path(sys.argv[1], 'src').rglob('*')):
    if p.suffix in ('.cpp', '.h', '.hpp', '.def') and p.is_file():
        s = p.read_text(encoding='utf-8', errors='replace')
        if old in s:
            p.write_text(s.replace(old, new), encoding='utf-8')
PY
    done
    aster_shadow_build "$_dir" "$_out"
}

# aster_mutant_perl SCRIPT OUT DIR — shadow + perl -0pi -e SCRIPT on
# every source file + shadow_build (the perl mutant suites).
aster_mutant_perl() {
    aster_shadow_init "$3" || return 1
    for _f in $(cd "$3" && aster_src_files); do
        perl -0pi -e "$1" "$3/$_f" || return 1
    done
    aster_shadow_build "$3" "$2"
}

# aster_mutant_replace_triples OUT DIR OLD NEW WANT [OLD NEW WANT...]
# Like aster_mutant_replace, but each OLD must occur exactly WANT times
# across the whole src/ tree (the count the old single-file python
# mutants asserted on src/aster.cpp; twin copies count together).
# Returns 4 on a count mismatch.  ASTER_REPLACE_DECODE_NL=1 decodes
# literal \n in OLD/NEW to newlines (stack-arg-abi's spelling).
aster_mutant_replace_triples() {
    _out=$1; _dir=$2; shift 2
    aster_shadow_init "$_dir" || return 1
    python3 - "$_dir" "$@" <<'PY' || return $?
import os, pathlib, sys
root = pathlib.Path(sys.argv[1], 'src')
args = sys.argv[2:]
assert len(args) % 3 == 0, args
decode = os.environ.get('ASTER_REPLACE_DECODE_NL') == '1'
files = [p for p in sorted(root.rglob('*'))
         if p.is_file() and p.suffix in ('.cpp', '.h', '.hpp', '.def')]
texts = {p: p.read_text(encoding='utf-8', errors='replace') for p in files}
for i in range(0, len(args), 3):
    old, new, want = args[i], args[i + 1], int(args[i + 2])
    if decode:
        old = old.replace('\\n', '\n')
        new = new.replace('\\n', '\n')
    got = sum(s.count(old) for s in texts.values())
    if got != want:
        print('FAIL: mutation anchor %r occurs %d times across src/, '
              'expected %d' % (old[:70], got, want), file=sys.stderr)
        sys.exit(4)
    for p in files:
        if old in texts[p]:
            texts[p] = texts[p].replace(old, new)
for p in files:
    p.write_text(texts[p], encoding='utf-8')
PY
    aster_shadow_build "$_dir" "$_out"
}

# aster_build_all OUT OBJDIR [CXXFLAGS...] — compile every TU serially
# with the given flags and link OUT.  For builds whose flags must reach
# every TU (ASan/UBSan, --coverage): the object cache holds plain -O2
# objects, so an instrumented build cannot reuse them.  Serial on
# purpose (the box starves under parallel compiler builds).
aster_build_all() {
    _out=$1; _objdir=$2; shift 2
    # Instrumented objects for 33 TUs are hundreds of MB; suites whose
    # scratch is a small tmpfs cannot hold them, so the objects live in
    # the shared object cache keyed by tree hash + flags (the OBJDIR
    # argument is kept for call-site compatibility and for the
    # --coverage caller, which needs its .gcno files beside the binary
    # and sets ASTER_BUILD_ALL_NOCACHE=1).
    if [ "${ASTER_BUILD_ALL_NOCACHE:-0}" != 1 ]; then
        _key=$( { aster_src_hash; printf '%s\n' "$@"; aster_cxx; } \
            | sha256sum | cut -c1-16)
        _objdir="${ASTER_OBJ_CACHE:-${TMPDIR:-/tmp}/aster-obj-cache}/build-all-$_key"
        if [ -x "$_objdir/aster" ]; then
            cp "$_objdir/aster" "$_out" && return 0
        fi
    fi
    mkdir -p "$_objdir" || return 1
    _objs=''
    for _src in $ASTER_SRCS; do
        _obj="$_objdir/$(aster_obj_name "$_src")"
        if [ ! -f "$_obj" ] || [ "${ASTER_BUILD_ALL_NOCACHE:-0}" = 1 ]; then
            $(aster_cxx) -std=c++17 "$@" -Isrc -c "$_src" -o "$_obj.tmp.$$" || return 1
            mv "$_obj.tmp.$$" "$_obj"
        fi
        _objs="$_objs $_obj"
    done
    $(aster_cxx) "$@" $_objs -o "$_out" || return 1
    if [ "${ASTER_BUILD_ALL_NOCACHE:-0}" != 1 ]; then
        cp "$_out" "$_objdir/aster" 2>/dev/null || true
    fi
}

# --- cold (HEAD) build -----------------------------------------------------
# The complete/registry suites build HEAD's compiler as the cold binary and
# assert it differs from the worktree build.  Post-split that means HEAD's
# whole src/ tree, not the one file.  When HEAD's tree is the worktree tree
# (the CI case) only the driver TU is recompiled, from its absolute path in
# the extracted tree, and the link drops the build-id note: the old
# single-file cold build differed from the worktree build by its input
# path ($W/aster.cpp vs src/aster.cpp), but a multi-TU object carries no
# path, so without this the two binaries would be byte-identical and the
# suites' ASTER_BIN != COLD_BIN assertion would fire on a clean tree.
# The generated code is HEAD's either way.  When the trees differ,
# every TU is compiled from the extracted tree.
aster_cold_build() { # OUT DIR
    _out=$1; _dir=$2
    rm -rf "$_dir"
    mkdir -p "$_dir" || return 1
    git archive HEAD src | tar -x -C "$_dir" || return 1
    _abs=$(cd "$_dir" && pwd)
    if [ "$(aster_src_hash "$_dir")" = "$(aster_src_hash .)" ]; then
        _cache=$(aster_ensure_objs) || return 1
        mkdir -p "$_dir/obj" || return 1
        $(aster_cxx) -std=c++17 -O2 -w -I"$_abs/src" \
            -c "$_abs/src/aster.cpp" -o "$_dir/obj/aster.o" || return 1
        _objs="$_dir/obj/aster.o"
        for _src in $ASTER_SRCS; do
            [ "$_src" = src/aster.cpp ] && continue
            _objs="$_objs $_cache/$(aster_obj_name "$_src")"
        done
        $(aster_cxx) -Wl,--build-id=none $_objs -o "$_out"
    else
        _objs=''
        mkdir -p "$_dir/obj" || return 1
        for _src in $ASTER_SRCS; do
            _obj="$_dir/obj/$(aster_obj_name "$_src")"
            $(aster_cxx) -std=c++17 -O2 -w -I"$_abs/src" \
                -c "$_abs/$_src" -o "$_obj" || return 1
            _objs="$_objs $_obj"
        done
        $(aster_cxx) -Wl,--build-id=none $_objs -o "$_out"
    fi
}
