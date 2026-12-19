#!/usr/bin/env python3
"""R7 RegisterNatives table check, independent of the emitter:
1. .ast tables (7 groups) vs C td_runtime.c tables item-by-item
   (name/signature/function, counts 2/1/3/3/2/5/1). The
   activity group holds only the debug pair since the nr
   bootstrap (size-20261219d) registers carrier natives
   n0..nj; its entries must be a subset of the C
   kActivityNatives table with identical signature/handler,
   and the remaining C activity entries (n2..n9) must match
   carrier.cpp DEX declarations.
2. Every signature is a well-formed JNI method descriptor (grammar
   parsed here) and every referenced L...; class exists in
   android.jar (carrier-refs style; not copied from the C table).
3. carrier.cpp DEX nativeMethod declarations (activity+receiver)
   agree with the .ast entries for those names.
Exit 1 with named mismatches on any failure.
"""
import argparse, re, sys, zipfile

GROUPS = [
    ("g_td_k_activity_natives", "kActivityNatives", 2),
    ("g_td_k_broadcast_native", "kBroadcastNative", 1),
    ("g_td_k_webview_client_natives", "kWebViewClientNatives", 3),
    ("g_td_k_web_chrome_client_natives", "kWebChromeClientNatives", 3),
    ("g_td_k_tts_init_natives", "kTtsInitNatives", 2),
    ("g_td_k_tts_progress_natives", "kTtsProgressNatives", 5),
    ("g_td_k_overlay_natives", "kOverlayNatives", 1),
]

def parse_ast(path):
    # Descriptor form (2026-12-19): name/signature pairs ride a
    # NUL-separated blob per table and handler addresses a
    # g_td_<group>_fns data table; the fill call sites bind
    # table global + blob + fn table + count together.
    src = open(path).read()
    fn_tables = {}
    for m in re.finditer(
            r"let (g_td_\w+_fns): TdNativeFns\d+ = TdNativeFns\d+ "
            r"\{ ([^}]+) \};", src):
        fn_tables[m.group(1)] = [x.strip() for x in
                                 m.group(2).split(",")]
    tables = {g[0]: [] for g in GROUPS}
    cur = None
    for line in src.splitlines():
        m = re.search(r"let t: ptr = ptr\(&(\w+)\[0\]\)", line)
        if m:
            cur = m.group(1)
        m = re.search(
            r'td_rt_fill_natives\((?:t|ptr\(&(\w+)\[0\]\)),\s*'
            r'"((?:[^"\\]|\\.)*)",\s*ptr\(&(g_td_\w+_fns)\),\s*(\d+)\)',
            line)
        if not m:
            # activity fill wraps its blob across lines
            m = re.search(
                r'td_rt_fill_natives\(ptr\(&(\w+)\[0\]\),\s*$', line)
            if m:
                cur = m.group(1)
            continue
        table = m.group(1) or cur
        parts = m.group(2).split("\\0")
        assert parts[-1] == "", (table, parts[-1])
        parts = parts[:-1]
        assert len(parts) == 2 * int(m.group(4)), (table, parts)
        fns = fn_tables[m.group(3)]
        assert len(fns) == int(m.group(4)), (table, fns)
        for k in range(int(m.group(4))):
            tables[table].append((parts[2 * k], parts[2 * k + 1],
                                  fns[k]))
    # activity blob is on the line after the fill call opener
    if not tables["g_td_k_activity_natives"]:
        m = re.search(
            r'td_rt_fill_activity_natives\(\)[^}]*?'
            r'"((?:[^"\\]|\\.)*)",\s*ptr\(&(g_td_\w+_fns)\),\s*(\d+)\)',
            src, re.S)
        parts = m.group(1).split("\\0")[:-1]
        fns = fn_tables[m.group(2)]
        for k in range(int(m.group(3))):
            tables["g_td_k_activity_natives"].append(
                (parts[2 * k], parts[2 * k + 1], fns[k]))
    return tables

def parse_c(path):
    src = open(path).read()
    tables = {}
    for _, cname, _ in GROUPS:
        i = src.index(cname + "[] = {") if cname + "[] = {" in src \
            else src.index(cname + " = {")
        block = src[i:src.index("};", i)]
        entries = []
        for m in re.finditer(
                r'\{?\s*"(\w+)",\s*((?:"[^"]*"\s*)+),\s*\(void\*\)(\w+)\}?', block):
            sig = "".join(re.findall(r'"([^"]*)"', m.group(2)))
            entries.append((m.group(1), sig, m.group(3)))
        tables[cname] = entries
    return tables

def parse_descriptor(sig):
    """Return referenced class names or raise ValueError."""
    refs = []
    i = 0
    def field_type(i, allow_void):
        while i < len(sig) and sig[i] == "[":
            i += 1
            allow_void = False
        if i >= len(sig):
            raise ValueError("truncated")
        c = sig[i]
        if c in "ZBCSIJFD":
            return i + 1
        if c == "V" and allow_void:
            return i + 1
        if c == "L":
            j = sig.index(";", i)
            name = sig[i + 1:j]
            if not re.fullmatch(r"[\w$]+(/[\w$]+)*", name):
                raise ValueError("bad class name %r" % name)
            refs.append(name)
            return j + 1
        raise ValueError("bad type char %r" % c)
    if not sig.startswith("("):
        raise ValueError("no '('")
    i = 1
    while i < len(sig) and sig[i] != ")":
        i = field_type(i, False)
    if i >= len(sig):
        raise ValueError("no ')'")
    i = field_type(i + 1, True)
    if i != len(sig):
        raise ValueError("trailing garbage")
    return refs

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ast", required=True)
    ap.add_argument("--c", required=True)
    ap.add_argument("--carrier", required=True)
    ap.add_argument("--jar", required=True)
    a = ap.parse_args()
    errors = []
    ast = parse_ast(a.ast)
    c = parse_c(a.c)
    jar_classes = set()
    with zipfile.ZipFile(a.jar) as z:
        for n in z.namelist():
            if n.endswith(".class"):
                jar_classes.add(n[:-len(".class")])
    total = 0
    for ast_name, c_name, count in GROUPS:
        ae, ce = ast[ast_name], c[c_name]
        total += len(ae)
        # Activity group: .ast is the debug subset of the C
        # table (nr registers the carrier natives); every
        # other group matches the C table count exactly.
        if c_name == "kActivityNatives":
            if len(ae) != count:
                errors.append("%s: count ast=%d want=%d"
                              % (c_name, len(ae), count))
        elif len(ae) != count or len(ce) != count:
            errors.append("%s: count ast=%d c=%d want=%d"
                          % (c_name, len(ae), len(ce), count))
        # Deliberate slimming rename (carrier DEX native names
        # shortened to n2..n9 in the .ast tables; signature and
        # handler must still match the C reference exactly).
        renamed = {
            "nativeOnDestroy": "n2", "nativeOnTouchEvent": "n3",
            "nativeOnKeyEvent": "n4",
            "nativeOnPermissionResult": "n5",
            "nativeOnActivityResult": "n6",
            "nativeOnTaskEvent": "n7", "nativeOnBroadcast": "n8",
            "nativeOnUiResume": "n9",
        }
        ce = [(renamed.get(n, n), sig, fn) for n, sig, fn in ce]
        if c_name == "kActivityNatives":
            for x in ae:
                if x not in ce:
                    errors.append("%s: ast entry %r not in C table"
                                  % (c_name, x))
        else:
            for k, (x, y) in enumerate(zip(ae, ce)):
                if x != y:
                    errors.append("%s[%d]: ast=%r c=%r"
                                  % (c_name, k, x, y))
        for name, sig, fn in ae:
            try:
                refs = parse_descriptor(sig)
            except ValueError as e:
                errors.append("%s %s: descriptor %r invalid: %s"
                              % (c_name, name, sig, e))
                continue
            for r in refs:
                if r not in jar_classes:
                    errors.append("%s %s: class %s not in android.jar"
                                  % (c_name, name, r))
        print("  %s: %d entries (ast==c, descriptors ok, classes in jar)"
              % (c_name, len(ae)))
    carrier = open(a.carrier).read()
    declared = dict(re.findall(
        r'nativeMethod\(\s*"(\w+)",\s*"([^"]+)"\s*\)', carrier))
    declared.update(re.findall(
        r'"(nativeOn\w+)",\s*"(\([^"]+)"\)\)', carrier))
    ast_by_name = {}
    for entries in ast.values():
        for name, sig, fn in entries:
            ast_by_name.setdefault(name, sig)
    checked = 0
    for name, sig in sorted(declared.items()):
        if name in ast_by_name:
            checked += 1
            if ast_by_name[name] != sig:
                errors.append("carrier.cpp %s: dex=%r ast=%r"
                              % (name, sig, ast_by_name[name]))
    print("  carrier.cpp declarations cross-checked: %d" % checked)
    if checked == 0:
        errors.append("carrier.cpp: no declarations matched (parse broken?)")
    # Carrier natives n2..n9 left the .ast activity table for
    # the nr bootstrap; their C reference signatures must
    # still match the carrier.cpp DEX declarations nr binds.
    renamed = {
        "nativeOnDestroy": "n2", "nativeOnTouchEvent": "n3",
        "nativeOnKeyEvent": "n4",
        "nativeOnPermissionResult": "n5",
        "nativeOnActivityResult": "n6",
        "nativeOnTaskEvent": "n7", "nativeOnBroadcast": "n8",
        "nativeOnUiResume": "n9",
    }
    nr_checked = 0
    for name, sig, fn in c["kActivityNatives"]:
        short = renamed.get(name, name)
        if short in declared:
            nr_checked += 1
            if declared[short] != sig:
                errors.append("nr carrier %s: dex=%r c=%r"
                              % (short, declared[short], sig))
    print("  nr carrier declarations cross-checked: %d" % nr_checked)
    if nr_checked < 7:
        errors.append("nr carrier: only %d C activity entries "
                      "matched carrier.cpp" % nr_checked)
    if errors:
        for e in errors:
            print("FAIL: " + e)
        return 1
    print("signatures: PASS (%d entries, 7 groups)" % total)
    return 0

if __name__ == "__main__":
    sys.exit(main())
