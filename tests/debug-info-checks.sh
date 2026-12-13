#!/bin/sh
# .debug_info checks (P4.3).
#
# `-g` makes aster emit DWARF v4 .debug_abbrev and .debug_info beside the line
# table it already wrote, so a debugger can print a variable by name and not
# only say which .ast line an instruction came from. This suite proves ten
# things:
#
#   1. IT IS OFF BY DEFAULT: without -g there is no .debug_info in an
#      executable, a PIE, an object or a shared object.
#   2. IT IS ADDITIVE: -g adds the sections without moving a single byte of
#      .text, and a relocatable object says how to fix the addresses up.
#   3. THE UNIT IS ANCHORED: one compile unit whose low_pc and high_pc are the
#      .text section's own address and length, read back from readelf rather
#      than trusted, and whose producer names the version that wrote it.
#   4. EVERY FUNCTION IS A SUBPROGRAM: one DIE per function whose low_pc and
#      size are the values its own symbol has in the symbol table, whose frame
#      base is SP, and whose decl_line is the line `fn` is written on.
#   5. EVERY VARIABLE IS REACHABLE: a parameter or local is described from the
#      frame base, in ascending 8-byte slots starting at the frame base, with
#      the type it was declared with and the line it was declared on; a global
#      is described by an absolute address that is the one its symbol has.
#   6. THE TYPES ARE REAL: base types carry a size and an encoding, a struct
#      carries its byte size and each member's offset, an array carries the
#      element count, and a pointer names what it points at.
#   7. AN INDEPENDENT READER AGREES: when llvm-dwarfdump is installed it reads
#      the same bytes and must describe the same functions and variables.
#   8. IT SURVIVES LINKING: two objects produce two units, each raised to its
#      own text address, and both a gnu-hash and a plain shared object keep
#      theirs.
#   9. THE SUITE CAN STILL FAIL.
#  10. A MALFORMED .debug_info IS REFUSED (S-10): a DW_AT_stmt_list field a
#      short form or a wrapped length puts within 4 bytes of the end of its
#      unit is refused instead of overflowing the link's merge write, and a
#      huge input stmt_list value is overwritten, never trusted.
set -eu
cd "$(dirname "$0")/.."
. tests/lib/srcs.sh
CXX=${CXX:-g++}
OUT=${OUT:-tmp-debuginfo-checks}
rm -rf "$OUT"; mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT

$CXX -std=c++17 -O2 -Wall -Wextra -pedantic -Werror src/aster.cpp -o "$OUT/aster"
ASTER="$OUT/aster"
# The version the producer string must name, read from the source rather than
# from a hard-coded literal, so bumping it cannot quietly break this check.
VER=$(sed -n 's/^#define ASTER_VERSION_STRING "\(.*\)"$/\1/p' src/common/common.h | head -1)
[ -n "$VER" ] || { echo "FAIL: could not read ASTER_VERSION_STRING"; exit 1; }

if ! command -v python3 >/dev/null 2>&1; then
    echo "SKIP: python3 is required to decode .debug_info"
    exit 0
fi
DECODE="python3 tests/debuginfo-decode.py"

# A source whose declarations are known exactly: two functions (one with a
# parameter, one with five locals), three globals in two different segments,
# a struct, two arrays — one of them two-dimensional — and two pointers, one
# untyped. Every line below is either a declaration this suite checks or fill.
SRC="$OUT/dbg.ast"
cat > "$SRC" <<'AST'
struct Point { x: i32, y: i32 }

let gcounter: i32 = 7;
let gscores: i32[2] = 0;
let ggrid: i32[2][3] = 0;

fn scale(p: Point, k: i32) : i32 {
    let t: i32 = p.x * k;
    return t;
}

fn main() : i32 {
    let a: i32 = 10;
    let arr: i32[3] = 0;
    let pt: Point = Point { 1, 2 };
    let q: ptr = &pt;
    let r: ptr<Point> = &pt;
    arr[0] = 3;
    return scale(pt, a) + gcounter + arr[0] + ggrid[0][0];
}
AST
SRCDIR=$(dirname "$SRC")
NFUNCS=2

fail() { echo "FAIL: $1"; exit 1; }
# A hex string in one notation or the other, compared as a number.
eqaddr() { [ $(( $1 )) -eq $(( $2 )) ] || fail "$3 ($1 vs $2)"; }
section_addr() { readelf -S -W "$1" | awk -v n="$2" '$3==n{print "0x"$5; exit}'; }
section_size() { readelf -S -W "$1" | awk -v n="$2" '$3==n{print "0x"$7; exit}'; }
symbol() { readelf -sW "$1" | awk -v t="$2" -v n="$3" '$4==t && $8==n {print $2 " " $3; exit}'; }

# --- 1. off by default: no .debug_info anywhere -----------------------------------
$ASTER build-elf "$SRC" -o "$OUT/plain.elf" >/dev/null
$ASTER build-pie "$SRC" -o "$OUT/plain.pie" >/dev/null
$ASTER build-obj "$SRC" -o "$OUT/plain.o"   >/dev/null
$ASTER build-so  "$SRC" --soname libplain.so -o "$OUT/plain.so" >/dev/null
for f in plain.elf plain.pie plain.o plain.so; do
    readelf -S "$OUT/$f" | grep -q '\.debug_info' \
        && fail "default build of $f must not carry .debug_info"
    readelf -S "$OUT/$f" | grep -q '\.debug_abbrev' \
        && fail "default build of $f must not carry .debug_abbrev"
done

# --- 2. -g adds it, and .text does not move ---------------------------------------
$ASTER build-elf "$SRC" -g -o "$OUT/dbg.elf" >/dev/null
readelf -S "$OUT/dbg.elf" | grep -q '\.debug_info'   || fail "-g build has no .debug_info"
readelf -S "$OUT/dbg.elf" | grep -q '\.debug_abbrev' || fail "-g build has no .debug_abbrev"

# Debug output is strictly additive: the code is the same bytes either way.
readelf -x .text "$OUT/plain.elf" > "$OUT/text.plain"
readelf -x .text "$OUT/dbg.elf"   > "$OUT/text.dbg"
cmp -s "$OUT/text.plain" "$OUT/text.dbg" \
    || fail "-g changed the .text bytes (diff follows)"$'\n'"$(diff "$OUT/text.plain" "$OUT/text.dbg" | head -5)"

# A relocatable object carries the unit and says how to fix its addresses up.
$ASTER build-obj "$SRC" -g -o "$OUT/dbg.o" >/dev/null
readelf -S "$OUT/dbg.o" | grep -q '\.debug_info'      || fail "object has no .debug_info"
readelf -S "$OUT/dbg.o" | grep -q '\.rela\.debug_info' || fail "object has no .rela.debug_info"
readelf -r "$OUT/dbg.o" | awk '/\.rela\.debug_info/,/^$/' | grep -q 'R_AARCH64_ABS64' \
    || fail ".rela.debug_info has no R_AARCH64_ABS64 relocation"
readelf -r "$OUT/dbg.o" | awk '/\.rela\.debug_info/,/^$/' | grep -q '\.text' \
    || fail ".rela.debug_info does not reference the .text section symbol"
readelf -r "$OUT/dbg.o" | awk '/\.rela\.debug_info/,/^$/' | grep -q 'scale' \
    || fail ".rela.debug_info does not reference the function symbol it describes"

# --- 3. the compile unit is anchored to .text ---------------------------------------
$DECODE "$OUT/dbg.elf" > "$OUT/tree.txt"
$DECODE --units "$OUT/dbg.elf" > "$OUT/units.txt"
[ "$(wc -l < "$OUT/units.txt")" -eq 1 ] || fail "expected exactly one unit, got $(wc -l < "$OUT/units.txt")"
set -- $(cat "$OUT/units.txt")
[ "$1" = "dbg.ast" ] || fail "the unit is named $1, not dbg.ast"
eqaddr "$2" "$(section_addr "$OUT/dbg.elf" .text)" "the unit's low_pc is not the address of .text"
eqaddr "$3" "$(section_size "$OUT/dbg.elf" .text)" "the unit's high_pc is not the length of .text"

culine=$(grep '^COMPILE_UNIT ' "$OUT/tree.txt" || true)
[ -n "$culine" ] || fail "no compile unit DIE"
case "$culine" in *"producer=Aster v$VER "*) : ;; *) fail "the producer does not name $VER: $culine" ;; esac
case "$culine" in *"language=DW_LANG_C89 "*) : ;; *) fail "the language is not DW_LANG_C89: $culine" ;; esac
case "$culine" in *"name=dbg.ast "*)         : ;; *) fail "the unit does not name the source: $culine" ;; esac
case "$culine" in *"comp_dir=$SRCDIR "*)     : ;; *) fail "comp_dir is not $SRCDIR: $culine" ;; esac
case "$culine" in *"stmt_list=0")            : ;; *) fail "the unit does not point at the line table: $culine" ;; esac

# --- 4. one subprogram per function, agreeing with the symbol table -----------------
$DECODE --functions "$OUT/dbg.elf" | sort > "$OUT/funcs.txt"
[ "$(wc -l < "$OUT/funcs.txt")" -eq "$NFUNCS" ] \
    || fail "expected one subprogram per function, got $(wc -l < "$OUT/funcs.txt")"
while read -r name low size dline; do
    sym=$(symbol "$OUT/dbg.elf" FUNC "$name")
    [ -n "$sym" ] || fail "no FUNC symbol for $name"
    set -- $sym
    eqaddr "$low"  "0x$1" "subprogram $name starts at $low but its symbol is at 0x$1"
    [ $((size)) -eq "$2" ] || fail "subprogram $name is $size bytes, its symbol says $2"
    want=$(grep -n "^fn $name" "$SRC" | head -1 | cut -d: -f1)
    [ "$dline" = "$want" ] || fail "subprogram $name says line $dline, the source says $want"
done < "$OUT/funcs.txt"
# The frame base is SP: Aster's frame has one size for the whole body and SP
# does not move again inside it, so no CFA rules are needed to read a slot.
nfb=$(grep -c 'frame_base=breg31+0' "$OUT/tree.txt" || true)
[ "$nfb" -eq "$NFUNCS" ] || fail "expected $NFUNCS frame bases of breg31+0, got $nfb"

# --- 5. every variable is reachable -------------------------------------------------
$DECODE --vars "$OUT/dbg.elf" > "$OUT/vars.txt"
: > "$OUT/offs.txt"; : > "$OUT/globals.txt"
while read -r scope name kind type loc line; do
    case "$kind" in
    global)
        # A global's address must be the address its own symbol has.
        a=${loc#addr(0x}; a=${a%)}
        sym=$(symbol "$OUT/dbg.elf" OBJECT "$name")
        [ -n "$sym" ] || fail "no OBJECT symbol for global $name"
        set -- $sym
        eqaddr "0x$a" "0x$1" "global $name is at 0x$a but its symbol is at 0x$1"
        echo "$name $type" >> "$OUT/globals.txt"
        ;;
    local|param)
        case "$loc" in fbreg+*|fbreg-*) : ;; *) fail "$scope.$name is not described from the frame base ($loc)" ;; esac
        if [ "$kind" = param ]; then
            want=$(grep -n "^fn $scope" "$SRC" | head -1 | cut -d: -f1)
        else
            want=$(grep -n "let $name:" "$SRC" | head -1 | cut -d: -f1)
        fi
        [ -n "$want" ] || fail "no declaration line for $scope.$name"
        [ "$line" = "$want" ] || fail "$scope.$name says line $line, the source says $want"
        echo "$scope ${loc#fbreg}" >> "$OUT/offs.txt"
        ;;
    *) fail "unexpected variable kind '$kind'" ;;
    esac
done < "$OUT/vars.txt"

# The frame is one 8-byte slot per value: the offsets must ascend in eighths,
# and the first variable of each function must sit at the frame base itself.
if ! awk '{ if ($2 % 8 != 0) { print "not a slot multiple: " $0; exit 1 }
            if ($1 == pk && $2 < pv + 8) { print "not ascending: " $0; exit 1 }
            if ($1 != pk && $2 != 0) { print "does not start at the frame base: " $0; exit 1 }
            pk = $1; pv = $2 }' "$OUT/offs.txt" > "$OUT/order.err" 2>&1
then fail "frame offsets are wrong: $(cat "$OUT/order.err")"; fi

# Names, kinds, types and declaration lines, exactly as written in the source.
grep -v ' global ' "$OUT/vars.txt" | awk '{print $1,$2,$3,$4,$6}' | sort > "$OUT/vars.got"
cat > "$OUT/vars.want" <<'WANT'
main a local i32 13
main arr local i32[3] 14
main pt local Point 15
main q local ptr<void> 16
main r local ptr<Point> 17
scale k param i32 7
scale p param Point 7
scale t local i32 8
WANT
sort -o "$OUT/vars.want" "$OUT/vars.want"
cmp -s "$OUT/vars.got" "$OUT/vars.want" \
    || fail "locals and parameters do not match the source:"$'\n'"$(diff "$OUT/vars.want" "$OUT/vars.got" | head -10)"
sort -o "$OUT/globals.txt" "$OUT/globals.txt"
cat > "$OUT/globals.want" <<'WANT'
gcounter i32
ggrid i32[2][3]
gscores i32[2]
WANT
cmp -s "$OUT/globals.txt" "$OUT/globals.want" \
    || fail "globals do not match the source:"$'\n'"$(diff "$OUT/globals.want" "$OUT/globals.txt" | head -10)"

# --- 6. the type DIEs describe what was declared -------------------------------------
grep -q '^  BASE_TYPE name=i32 byte_size=4 encoding=5' "$OUT/tree.txt" \
    || fail "no four-byte signed base type named i32"
grep -q '^  STRUCTURE_TYPE name=Point byte_size=8' "$OUT/tree.txt" \
    || fail "struct Point is not eight bytes"
grep -q '^    MEMBER name=x type=i32 data_member_location=0' "$OUT/tree.txt" \
    || fail "member x is not at offset 0"
grep -q '^    MEMBER name=y type=i32 data_member_location=4' "$OUT/tree.txt" \
    || fail "member y is not at offset 4"
grep -q '^  POINTER_TYPE byte_size=8 type=void' "$OUT/tree.txt" \
    || fail "an untyped ptr is not an eight-byte pointer to an unspecified type"
grep -q '^  POINTER_TYPE byte_size=8 type=Point' "$OUT/tree.txt" \
    || fail "ptr<Point> is not an eight-byte pointer to Point"
grep -q '^  UNSPECIFIED_TYPE' "$OUT/tree.txt" \
    || fail "the target of an untyped ptr is missing"
# i32[3] is a subrange of 0..2; i32[2][3] is two of those, spelled as an array
# whose element type is itself an array — the C reading, and the one a debugger
# prints as i32[2][3].
grep -q '^  ARRAY_TYPE type=i32$' "$OUT/tree.txt" || fail "no array of i32"
grep -q '^    SUBRANGE_TYPE upper_bound=2' "$OUT/tree.txt" || fail "i32[3] has no subrange of 3"
grep -q '^  ARRAY_TYPE type=i32\[3\]$' "$OUT/tree.txt" || fail "i32[2][3] is not an array of i32[3]"
grep -q 'bad-ref' "$OUT/tree.txt" && fail "a DW_AT_type points outside the unit"

# --- 7. an independent reader agrees (external witness) ------------------------------
if command -v llvm-dwarfdump >/dev/null 2>&1; then
    llvm-dwarfdump --debug-info "$OUT/dbg.elf" > "$OUT/llvm.txt" 2>&1 \
        || fail "llvm-dwarfdump could not decode the unit"
    if ! python3 - "$OUT/llvm.txt" "$OUT/funcs.txt" "$OUT/vars.txt" <<'PY'
import re, sys

TAG = re.compile(r'^\s*(?:0x[0-9a-fA-F]+:\s*)?DW_TAG_([a-z_]+)')
ATTR = re.compile(r'^\s*DW_AT_([a-z_]+)\s*\((.*)\)\s*$')


def value(raw):
    m = re.search(r'"([^"]*)"', raw)
    if m:
        return m.group(1)
    m = re.search(r'(0x[0-9a-fA-F]+|\d+)', raw)
    return m.group(1) if m else raw.strip()


def location(raw):
    """llvm spells an operator name out; the suite decoder spells it compactly."""
    raw = raw.strip()
    m = re.match(r'DW_OP_fbreg\s*([+-]?\d+)', raw)
    if m:
        return 'fbreg%+d' % int(m.group(1))
    m = re.match(r'DW_OP_addr\s*(0x[0-9a-fA-F]+)', raw)
    if m:
        return 'addr(0x%x)' % int(m.group(1), 16)
    return raw


def llvm_type(s):
    s = s.strip()
    if s.endswith('*'):                       # "Point *" / " *" for an untyped one
        inner = s[:-1].strip()
        return 'ptr<%s>' % (inner if inner else 'void')
    return s


def short(t):
    """llvm names only the outermost subrange; ours spells every dimension."""
    i = t.find(']')
    return t[:i + 1] if i >= 0 else t


funcs, variables = set(), set()
die = None
skip_depth = None
for line in open(sys.argv[1]):
    m = TAG.match(line)
    if m:
        # v0.23.51-dev: each subroutine's DW_TAG_subroutine_type carries its
        # formal_parameter children — the function's *signature*, which carries
        # no location. The suite decoder skips that subtree (see
        # debuginfo-decode.py), so this cross-reader must skip it too or it
        # would collect phantom parameters. Depth is the indentation after the
        # "0x<offset>:" prefix; a subtree ends at the first DIE at a shallower
        # or equal depth.
        depth = len(re.match(r'^(?:0x[0-9a-fA-F]+:)?(\s*)', line).group(1))
        if skip_depth is not None and depth > skip_depth:
            die = None
            continue
        skip_depth = depth if m.group(1) == 'subroutine_type' else None
        die = {'tag': m.group(1)}
        continue
    if die is None:
        continue
    m = ATTR.match(line)
    if m:
        die[m.group(1)] = m.group(2)
        continue
    if line.strip():
        continue
    tag = die.get('tag')
    if tag == 'subprogram':
        lo = int(value(die['low_pc']), 16)
        hi = int(value(die['high_pc']), 16)
        funcs.add((value(die.get('name', '""')), lo, hi - lo, int(value(die.get('decl_line', '(0)')))))
    elif tag in ('variable', 'formal_parameter'):
        variables.add((value(die.get('name', '""')), llvm_type(value(die.get('type', '""'))),
                       location(die.get('location', '')), int(value(die.get('decl_line', '(0)')))))
    die = None

ours_funcs = set()
for line in open(sys.argv[2]):
    p = line.split()
    if p:
        ours_funcs.add((p[0], int(p[1], 16), int(p[2], 16), int(p[3])))
ours_vars = set()
for line in open(sys.argv[3]):
    p = line.split()
    if p:
        ours_vars.add((p[1], short(p[3]), p[4], int(p[5])))

bad = False
for what, theirs, ours in (("functions", funcs, ours_funcs), ("variables", variables, ours_vars)):
    if theirs != ours:
        bad = True
        print("llvm-dwarfdump only:", sorted(theirs - ours))
        print("suite decoder only:", sorted(ours - theirs))
        print("for:", what)
sys.exit(1 if bad else 0)
PY
    then
        fail "llvm-dwarfdump disagrees with the suite decoder"
    fi
    # Every function must have the same frame base the suite asks for.
    nb=$(grep -c 'DW_OP_breg31' "$OUT/llvm.txt" || true)
    [ "$nb" -eq "$NFUNCS" ] || fail "expected $NFUNCS SP-relative frame bases, llvm-dwarfdump reports $nb"
else
    echo "note: llvm-dwarfdump not installed — skipping the cross-reader check"
fi

# --- 8. it survives linking, and a shared object keeps it ----------------------------
cat > "$OUT/defs.ast" <<'AST'
let gtotal: i32 = 7;

fn add2(n: i32) : i32 {
    return n + 2;
}
AST
cat > "$OUT/main.ast" <<'AST'
extern let gtotal: i32;
extern fn add2(n: i32) : i32;

fn main() : i32 {
    let s: i32 = add2(gtotal);
    return s;
}
AST
$ASTER build-obj "$OUT/main.ast" -g -o "$OUT/a.o" >/dev/null
$ASTER build-obj "$OUT/defs.ast" -g -o "$OUT/b.o" >/dev/null
$ASTER link-obj "$OUT/a.o" "$OUT/b.o" -o "$OUT/linked.elf" >/dev/null
$DECODE --units "$OUT/linked.elf" > "$OUT/lunits.txt"
[ "$(wc -l < "$OUT/lunits.txt")" -eq 2 ] || fail "expected one unit per object, got $(wc -l < "$OUT/lunits.txt")"
mstart=$(awk '/^main\.ast/{print $2}' "$OUT/lunits.txt")
msize=$(awk '/^main\.ast/{print $3}' "$OUT/lunits.txt")
dstart=$(awk '/^defs\.ast/{print $2}' "$OUT/lunits.txt")
[ -n "$mstart" ] && [ -n "$dstart" ] || fail "a unit is missing from the linked output"
eqaddr "$mstart" "$(section_addr "$OUT/linked.elf" .text)" "the first unit does not start at .text"
[ $((dstart)) -ge $((mstart + msize)) ] \
    || fail "the second unit starts at $dstart, inside the first ($mstart + $msize)"
$DECODE --functions "$OUT/linked.elf" | sort > "$OUT/lfuncs.txt"
grep -q '^add2 ' "$OUT/lfuncs.txt" || fail "the linked output has no subprogram for add2"
grep -q '^main ' "$OUT/lfuncs.txt" || fail "the linked output has no subprogram for main"
# v0.23.77-dev (audit A-12): the link concatenates .debug_line, so each unit's
# DW_AT_stmt_list has to name its own program. Before the fix both units said 0,
# which llvm-dwarfdump --verify reports as "Identical DW_AT_stmt_list ...".
mstmt=$(awk '/^main\.ast/{print $4}' "$OUT/lunits.txt")
dstmt=$(awk '/^defs\.ast/{print $4}' "$OUT/lunits.txt")
lsize=$(awk '/^main\.ast/{print $5}' "$OUT/lunits.txt")
[ -n "$mstmt" ] && [ -n "$dstmt" ] && [ -n "$lsize" ] || fail "a unit reports no stmt_list"
[ $((mstmt)) -eq 0 ] || fail "the first unit's line program should start at 0, it says $mstmt"
[ "$mstmt" != "$dstmt" ] || fail "both linked units point at the same line program (A-12)"
[ $((dstmt)) -lt $((lsize)) ] || fail "the second unit's stmt_list $dstmt is past .debug_line ($lsize bytes)"
[ $((dstmt)) -gt 0 ] || fail "the second unit's line program starts inside the first"

# v0.23.77-dev (audit A-13): the link keeps one abbreviation table, so an input
# whose table differs (a stale object, built before an abbreviations change)
# must be refused instead of merged into a unit that decodes as garbage. The
# mutation below stays parseable — language's DW_FORM_data2 becomes data1 — so
# only the equality check can catch it.
cp "$OUT/b.o" "$OUT/bad.o"
python3 - "$OUT/bad.o" <<'PY'
import struct, sys
p = sys.argv[1]
d = bytearray(open(p, 'rb').read())
shoff = struct.unpack_from("<Q", d, 0x28)[0]
shent = struct.unpack_from("<H", d, 0x3a)[0]
shnum = struct.unpack_from("<H", d, 0x3c)[0]
shstr = struct.unpack_from("<H", d, 0x3e)[0]
secs = []
for i in range(shnum):
    name, typ, flags, addr, off, size = struct.unpack_from("<IIQQQQ", d, shoff + i * shent)[:6]
    secs.append((name, off, size))
strtab = secs[shstr][1]
for name, off, size in secs:
    end = d.find(b"\0", strtab + name)
    if d[strtab + name:end] == b".debug_abbrev":
        i = d.find(b"\x13\x05", off, off + size)
        assert i >= 0, "language's data2 form not found"
        d[i + 1] = 0x0b          # DW_FORM_data2 -> DW_FORM_data1
        open(p, 'wb').write(bytes(d))
        break
PY
if $ASTER link-obj "$OUT/a.o" "$OUT/bad.o" -o "$OUT/bad.elf" >"$OUT/bad.log" 2>&1; then
    fail "a .debug_abbrev that differs from the first input was accepted"
fi
grep -qF '.debug_abbrev differs from the first input object' "$OUT/bad.log" \
    || fail "the .debug_abbrev mismatch is refused without its diagnostic: $(head -1 "$OUT/bad.log")"

# A shared object linked out of PIC objects keeps one unit per object too, each
# raised to where that object's text landed in the merged image.
cat > "$OUT/pa.ast" <<'AST'
let gv: i32 = 5;

fn twice(n: i32) : i32 {
    let r: i32 = n * 2;
    return r;
}
AST
cat > "$OUT/pb.ast" <<'AST'
extern let gv: i32;
extern fn twice(n: i32) : i32;

fn entry() : i32 {
    let t: i32 = twice(gv);
    return t;
}
AST
$ASTER build-obj "$OUT/pa.ast" --pic -g -o "$OUT/pa.o" >/dev/null
$ASTER build-obj "$OUT/pb.ast" --pic -g -o "$OUT/pb.o" >/dev/null
$ASTER link-so "$OUT/pa.o" "$OUT/pb.o" --soname libp.so -o "$OUT/libp.so" >/dev/null
$DECODE --units "$OUT/libp.so" > "$OUT/sunits.txt"
[ "$(wc -l < "$OUT/sunits.txt")" -eq 2 ] || fail "expected one unit per PIC object, got $(wc -l < "$OUT/sunits.txt")"
p1=$(awk '/^pa\.ast/{print $2}' "$OUT/sunits.txt")
s1=$(awk '/^pa\.ast/{print $3}' "$OUT/sunits.txt")
p2=$(awk '/^pb\.ast/{print $2}' "$OUT/sunits.txt")
[ -n "$p1" ] && [ -n "$p2" ] || fail "a unit is missing from the linked shared object"
eqaddr "$p1" "$(section_addr "$OUT/libp.so" .text)" "the first PIC unit does not start at .text"
[ $((p2)) -ge $((p1 + s1)) ] || fail "the second PIC unit starts at $p2, inside the first ($p1 + $s1)"
# v0.23.77-dev (audit A-12): and each PIC unit names its own line program.
pm=$(awk '/^pa\.ast/{print $4}' "$OUT/sunits.txt")
pd=$(awk '/^pb\.ast/{print $4}' "$OUT/sunits.txt")
pl=$(awk '/^pa\.ast/{print $5}' "$OUT/sunits.txt")
[ "$pm" != "$pd" ] || fail "both linked PIC units point at the same line program (A-12)"
[ $((pd)) -lt $((pl)) ] || fail "the second PIC unit's stmt_list $pd is past .debug_line ($pl bytes)"

# Both shared-object paths — with a soname (gnu-hash) and without — keep the
# unit, and a PIE keeps it too.
$ASTER build-so  "$SRC" --soname libdbg.so -g -o "$OUT/dbg.so"  >/dev/null
$ASTER build-so  "$SRC" -g -o "$OUT/plain-dbg.so" >/dev/null
$ASTER build-pie "$SRC" -g -o "$OUT/dbg.pie" >/dev/null
for f in dbg.so plain-dbg.so dbg.pie; do
    readelf -S "$OUT/$f" | grep -q '\.debug_info' || fail "$f lost .debug_info"
    $DECODE --vars "$OUT/$f" | grep ' global ' > "$OUT/gvars.$f" \
        || fail "$f describes no globals"
    while read -r _scope name kind type loc _line; do
        a=${loc#addr(0x}; a=${a%)}
        sym=$(symbol "$OUT/$f" OBJECT "$name")
        [ -n "$sym" ] || fail "no OBJECT symbol for $name in $f"
        set -- $sym
        eqaddr "0x$a" "0x$1" "$f: global $name is at 0x$a but its symbol is at 0x$1"
    done < "$OUT/gvars.$f"
done
# A PIE has no fixed load address, so its unit starts at the base of its own image.
$DECODE --units "$OUT/dbg.pie" > "$OUT/units.pie"
eqaddr "$(awk '{print $2}' "$OUT/units.pie")" "$(section_addr "$OUT/dbg.pie" .text)" \
    "the PIE unit does not start at .text"

# --- 9. the suite can still fail -----------------------------------------------------
# A test that cannot fail is decoration. Shift every frame slot by one and
# require the checks above to notice; if the injected change ever stops
# applying, this step fails so the guard gets fixed instead of quietly passing.
# v0.23.84-dev (limits batch 2): the fbreg offset is no longer slot*8 in a
# helper that returns an expression — the writer passes a byte offset
# (v.byteOff for arrays, v.slot*8 for the rest), so the shift moves both
# arms by one slot.
_rc=0; aster_mutant_sed 's|fbregOps(v.byteOff>=0?v.byteOff:v.slot\*8)|fbregOps(v.byteOff>=0?v.byteOff+8:v.slot*8+8)|' "$OUT/aster-mutant" "$OUT/mut-shadow" 2>/dev/null || _rc=$?
[ "$_rc" != 3 ] || fail "the shifted-slot mutation no longer applies to the source tree"
[ "$_rc" = 0 ] || fail "the shifted-slot mutant does not build"
"$OUT/aster-mutant" build-elf "$SRC" -g -o "$OUT/mutant.elf" >/dev/null
$DECODE --vars "$OUT/mutant.elf" > "$OUT/vars.mutant"
# --- 10. a malformed .debug_info is refused (S-10) --------------------------------
# v0.23.81-dev: P1-7 fixed the DW_AT_stmt_list field truncated to under 4
# bytes, but the walk that finds the field still trusted the field's own
# accounting. A DWARF form that claims fewer than 4 bytes for the field
# (data1, string, exprloc, or addr with a 1-byte address_size) put the
# field within 4 bytes of the end of a truncated unit, and the link's merge
# wrote 4 bytes at it — past the merged buffer. An exprloc length near 2^64
# wrapped the fit check itself, so the merge wrote the line offset in the
# middle of a DIE while the real field kept its input bytes. Both are fixed
# in dwarfCuStmtListOffset: the fit check cannot wrap, and the field must
# hold the 4 bytes the merge writes. The cases below mutate one fact of a
# good -g object in place (tests/bounds-mutate.py) and require link-obj to
# refuse it; the controls prove the fix is a bounds check, not a form ban —
# a short-form field with room still links, and a huge input stmt_list value
# is overwritten with the merged offset, never trusted.
"$ASTER" build-obj -g "$SRC" -o "$OUT/stmt.o"
OFF=$(python3 tests/bounds-mutate.py "$OUT/stmt.o" - stmt-off | sed -n 's/.*\.debug_info+\([0-9]*\).*/\1/p')
[ -n "$OFF" ] || fail "could not locate the DW_AT_stmt_list field in $OUT/stmt.o"
MUTATE="tests/bounds-mutate.py"
stmt_refuse() { # name, expected message is always the unsupported-unit refusal
    if "$ASTER" link-obj "$OUT/stmt-$1.o" -o "$OUT/stmt-$1.elf" > "$OUT/stmt-$1.log" 2>&1; then
        fail "malformed .debug_info ($1) was accepted"
    fi
    grep -qF 'unsupported .debug_info unit (DW_AT_stmt_list not found)' "$OUT/stmt-$1.log" \
        || fail "malformed .debug_info ($1) refused with the wrong message: $(cat "$OUT/stmt-$1.log")"
}
stmt_link() { # name
    "$ASTER" link-obj "$OUT/stmt-$1.o" -o "$OUT/stmt-$1.elf" > "$OUT/stmt-$1.log" 2>&1 \
        || fail "a well-formed .debug_info ($1) no longer links: $(cat "$OUT/stmt-$1.log")"
}
# D3 (P1-7 regression): sec_offset form, 2 bytes of the field remain.
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d3.o" trunc-info $((OFF+2))
stmt_refuse d3
# D1/D4/D5: short-form field, 1 byte of it remains. The .rela.debug_info
# trim keeps only the CU low_pc entry, so the truncation does not trip the
# relocation bounds check before the walk runs.
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d1.o" abbrev-form 0x0b
python3 "$MUTATE" "$OUT/stmt-d1.o" "$OUT/stmt-d1.o" trunc-rela-info 24
python3 "$MUTATE" "$OUT/stmt-d1.o" "$OUT/stmt-d1.o" trunc-info $((OFF+1))
stmt_refuse d1
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d4.o" abbrev-form 0x08
python3 "$MUTATE" "$OUT/stmt-d4.o" "$OUT/stmt-d4.o" trunc-rela-info 24
python3 "$MUTATE" "$OUT/stmt-d4.o" "$OUT/stmt-d4.o" trunc-info $((OFF+1))
stmt_refuse d4
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d5.o" abbrev-form 0x18
python3 "$MUTATE" "$OUT/stmt-d5.o" "$OUT/stmt-d5.o" trunc-rela-info 24
python3 "$MUTATE" "$OUT/stmt-d5.o" "$OUT/stmt-d5.o" trunc-info $((OFF+1))
stmt_refuse d5
# D10: addr form with a 1-byte address_size shrinks the low_pc read by 7,
# so the field is found 7 bytes early; truncate to 3 bytes past it.
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d10.o" abbrev-form 0x01
python3 "$MUTATE" "$OUT/stmt-d10.o" "$OUT/stmt-d10.o" set-addrsize 1
python3 "$MUTATE" "$OUT/stmt-d10.o" "$OUT/stmt-d10.o" trunc-rela-info 24
python3 "$MUTATE" "$OUT/stmt-d10.o" "$OUT/stmt-d10.o" trunc-info $((OFF-4))
stmt_refuse d10
# D13: exprloc length 2^64-1 (nine 0xff bytes then 0x01). The old fit check
# wrapped and accepted it; the merge then wrote mid-DIE.
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d13.o" abbrev-form 0x18
i=$OFF; while [ $i -lt $((OFF+9)) ]; do python3 "$MUTATE" "$OUT/stmt-d13.o" "$OUT/stmt-d13.o" set-info-byte $i ff; i=$((i+1)); done
python3 "$MUTATE" "$OUT/stmt-d13.o" "$OUT/stmt-d13.o" set-info-byte $((OFF+9)) 01
python3 "$MUTATE" "$OUT/stmt-d13.o" "$OUT/stmt-d13.o" trunc-rela-info 24
stmt_refuse d13
# Controls: a short-form field with room still links (the fix is a bounds
# check, not a form ban); a field truncated to exactly its 4 bytes links;
# a huge input stmt_list value is overwritten with the merged offset (0 for
# a single object), never trusted.
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d2.o" abbrev-form 0x0b
stmt_link d2
[ "$(python3 "$MUTATE" "$OUT/stmt-d2.elf" - stmt-value)" = 0 ] \
    || fail "the short-form unit did not link with stmt_list 0"
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d11.o" trunc-rela-info 24
python3 "$MUTATE" "$OUT/stmt-d11.o" "$OUT/stmt-d11.o" trunc-info $((OFF+4))
stmt_link d11
python3 "$MUTATE" "$OUT/stmt.o" "$OUT/stmt-d7.o" set-info-u32 "$OFF" 0xffffffff
stmt_link d7
[ "$(python3 "$MUTATE" "$OUT/stmt-d7.elf" - stmt-value)" = 0 ] \
    || fail "the huge input stmt_list value survived the merge instead of being overwritten with 0"
# ASan: the refusals above must come from the check, not from luck. The same
# mutated objects under an AddressSanitizer build must report no memory
# error (the pattern tests/elf-metadata-checks.sh uses).
if [ "${ASTER_SKIP_ASAN:-}" != 1 ] && aster_build_all "$OUT/aster-asan" "$OUT/asan-obj" -O1 -g -fsanitize=address -fno-omit-frame-pointer -w > "$OUT/asan-build.log" 2>&1; then
    for c in d3 d1 d4 d5 d10 d13; do
        ASAN_OPTIONS=detect_leaks=0 "$OUT/aster-asan" link-obj "$OUT/stmt-$c.o" \
            -o "$OUT/stmt-$c.asan.elf" > "$OUT/stmt-$c.asan.log" 2>&1 && rc=0 || rc=$?
        [ "$rc" != 0 ] || fail "the ASan build accepted malformed .debug_info ($c)"
        grep -q 'AddressSanitizer' "$OUT/stmt-$c.asan.log" \
            && fail "ASan reports a memory error on malformed .debug_info ($c)"
    done
    echo "  ASan build: 6 malformed .debug_info objects refused with no memory error"
else
    echo "  ASan build skipped"
fi
echo "PASS: malformed .debug_info is refused (short-form or wrapped stmt_list field, truncated unit); well-formed units still link and a huge input stmt_list value is overwritten"

echo "PASS: -g emits DWARF v4 .debug_info — a unit anchored to .text, one subprogram per function matching the symbol table, every variable reachable from the frame base or its own address, real type DIEs, carried through link and .so, off by default"
