#!/usr/bin/env python3
# P7a coverage probe (S4-AT-42): name resolution + type inference
# trial over every Java leaf in stdlib-t (@code blocks + single-line
# `code`), against android.jar + the dependency jars/aars.
#
# This is a probe, not the P7 compiler: it answers "how far do
# import-based simple-name resolution and a shallow receiver-type
# inference get on the real 3,005 leaves?" before P7b/P7c segment
# boundaries are fixed. Method:
#   * Class index: parse .class headers/members (name, super,
#     interfaces, field/method name+descriptor+access) straight
#     from android.jar and every jar/aar under 依赖库 (JVMS class
#     file format; no javap, no emitter tables).
#   * Leaves: @code..@end blocks and single-line `code` outside
#     them, with the enclosing .t class, its @导入Java / @指代类
#     annotations, and the enclosing method's .t parameter types.
#   * Simple-name resolution follows Java order: fully-qualified >
#     single-type import > java.lang > wildcard imports (multiple
#     wildcard candidates = conflict). @指代类 maps the owner .t
#     class (and .t type names) to its Java class.
#   * Type inference is deliberately shallow: literals, locals
#     declared in the leaf, #this/#param, new/cast, and field /
#     method-call chains resolved through the class index
#     (superclass + interface walk, arity + rough argument-type
#     compatibility for overloads). Anything it cannot type is
#     counted by shape, never silently dropped.
#
# Output: human summary on stdout; --json <path> for the machine
# record. Exit 0 always (it reports; the suite asserts baselines).
import argparse
import collections
import io
import json
import pathlib
import re
import struct
import sys
import zipfile

PRIMITIVES = {"boolean", "byte", "char", "short", "int", "long",
              "float", "double", "void"}
# .t type name -> Java type (only the scalar/text core; class types
# resolve through the @指代类 map built from the library itself).
T_SCALARS = {
    "整数": "int", "长整数": "long", "小数": "double",
    "单精度小数": "float", "逻辑型": "boolean", "布尔": "boolean",
    "字符": "char", "字节": "byte", "短整数": "short",
    "文本": "java.lang.String", "对象": "java.lang.Object",
}
JAVA_KEYWORDS = {
    "abstract", "assert", "boolean", "break", "byte", "case",
    "catch", "char", "class", "const", "continue", "default", "do",
    "double", "else", "enum", "extends", "final", "finally",
    "float", "for", "goto", "if", "implements", "import",
    "instanceof", "int", "interface", "long", "native", "new",
    "package", "private", "protected", "public", "return", "short",
    "static", "strictfp", "super", "switch", "synchronized",
    "this", "throw", "throws", "transient", "try", "void",
    "volatile", "while", "var", "yield", "record", "sealed",
    "permits", "true", "false", "null",
}


# ------------------------------------------------------------------
# Class-file index (JVMS §4)
# ------------------------------------------------------------------
class ClassInfo:
    __slots__ = ("name", "super_name", "interfaces", "access",
                 "fields", "methods", "origin")

    def __init__(self, name, super_name, interfaces, access,
                 fields, methods, origin):
        self.name = name              # dotted, $ for inner
        self.super_name = super_name  # dotted or None
        self.interfaces = interfaces
        self.access = access
        self.fields = fields          # name -> [(desc, access)]
        self.methods = methods        # name -> [(desc, access)]
        self.origin = origin


def _u2(b, p):
    return struct.unpack_from(">H", b, p)[0], p + 2


def parse_class(b, origin):
    if len(b) < 10 or b[:4] != b"\xca\xfe\xba\xbe":
        return None
    p = 8
    cp_count, p = _u2(b, p)
    cp = [None] * cp_count
    i = 1
    while i < cp_count:
        tag = b[p]
        p += 1
        if tag == 1:  # Utf8
            ln, p = _u2(b, p)
            cp[i] = b[p:p + ln].decode("utf-8", "replace")
            p += ln
        elif tag in (7, 8, 16, 19, 20):
            v, p = _u2(b, p)
            cp[i] = (tag, v)
        elif tag in (9, 10, 11, 12, 17, 18):
            a, p = _u2(b, p)
            c, p = _u2(b, p)
            cp[i] = (tag, a, c)
        elif tag in (3, 4):
            p += 4
        elif tag in (5, 6):
            p += 8
            i += 1
        elif tag == 15:
            p += 3
        else:
            return None
        i += 1

    def class_name(idx):
        e = cp[idx]
        if isinstance(e, tuple) and e[0] == 7:
            return cp[e[1]].replace("/", ".")
        return None

    access, p = _u2(b, p)
    this_idx, p = _u2(b, p)
    super_idx, p = _u2(b, p)
    name = class_name(this_idx)
    if not name:
        return None
    super_name = class_name(super_idx) if super_idx else None
    n_if, p = _u2(b, p)
    interfaces = []
    for _ in range(n_if):
        idx, p = _u2(b, p)
        nm = class_name(idx)
        if nm:
            interfaces.append(nm)

    def members(p):
        out = collections.defaultdict(list)
        count, p = _u2(b, p)
        for _ in range(count):
            acc, p = _u2(b, p)
            name_idx, p = _u2(b, p)
            desc_idx, p = _u2(b, p)
            n_attr, p = _u2(b, p)
            for _ in range(n_attr):
                _ai, p = _u2(b, p)
                ln = struct.unpack_from(">I", b, p)[0]
                p += 4 + ln
            out[cp[name_idx]].append((cp[desc_idx], acc))
        return out, p

    fields, p = members(p)
    methods, p = members(p)
    return ClassInfo(name, super_name, interfaces, access,
                     dict(fields), dict(methods), origin)


def load_archive(data, origin, index, stats):
    try:
        zf = zipfile.ZipFile(io.BytesIO(data))
    except zipfile.BadZipFile:
        stats["bad_archives"] += 1
        return
    for entry in zf.namelist():
        if entry.endswith(".class"):
            info = parse_class(zf.read(entry), origin)
            if info is None:
                stats["bad_class_files"] += 1
                continue
            if info.name in index:
                stats["duplicate_classes"] += 1
                continue
            index[info.name] = info
        elif entry.endswith((".jar", ".aar")):
            load_archive(zf.read(entry), origin + "!" + entry,
                         index, stats)


def load_index(android_jar, dep_dir):
    index = {}
    stats = collections.Counter()
    load_archive(pathlib.Path(android_jar).read_bytes(),
                 "android.jar", index, stats)
    stats["android_jar_classes"] = len(index)
    dep_files = []
    if dep_dir and pathlib.Path(dep_dir).is_dir():
        dep_files = sorted(
            p for p in pathlib.Path(dep_dir).rglob("*")
            if p.suffix in (".jar", ".aar"))
    for p in dep_files:
        load_archive(p.read_bytes(), p.name, index, stats)
    stats["dependency_files"] = len(dep_files)
    stats["total_classes"] = len(index)
    stats["dependency_classes"] = (len(index)
                                   - stats["android_jar_classes"])
    return index, stats


# ------------------------------------------------------------------
# Descriptor helpers
# ------------------------------------------------------------------
def desc_type(desc, pos=0):
    """One descriptor type at pos -> (java type name, next pos)."""
    c = desc[pos]
    prim = {"Z": "boolean", "B": "byte", "C": "char", "S": "short",
            "I": "int", "J": "long", "F": "float", "D": "double",
            "V": "void"}
    if c in prim:
        return prim[c], pos + 1
    if c == "L":
        end = desc.index(";", pos)
        return desc[pos + 1:end].replace("/", "."), end + 1
    if c == "[":
        inner, nxt = desc_type(desc, pos + 1)
        return inner + "[]", nxt
    return "?", pos + 1


def method_sig(desc):
    """(param types, return type) from a method descriptor."""
    assert desc[0] == "("
    params = []
    pos = 1
    while desc[pos] != ")":
        t, pos = desc_type(desc, pos)
        params.append(t)
    ret, _ = desc_type(desc, pos + 1)
    return params, ret


# ------------------------------------------------------------------
# .t source scan: classes, annotations, leaves
# ------------------------------------------------------------------
ANN_RE = re.compile(r"@(导入Java|指代类|后缀代码|前缀代码)\s*\(\s*\"([^\"]*)\"")
CLASS_RE = re.compile(r"^类\s+([^\s:<（(]+)")
METHOD_RE = re.compile(
    r"^(?:方法|属性读|属性写)\s+([^\s(（]+)\s*[(（]([^)）]*)[)）]"
    r"\s*(?::\s*([^\s=]+))?")
FIELD_RE = re.compile(r"^(?:变量|常量)\s+([^\s:：=]+)\s*[:：]\s*([^\s=]+)")
PARAM_RE = re.compile(r"([^\s:：,，]+)\s*[:：]\s*([^\s,，=]+)")


class Leaf:
    __slots__ = ("file", "line", "kind", "owner", "code", "params",
                 "imports", "proxy", "suffix", "file_imports", "t_locals")

    def __init__(self, **kw):
        for k, v in kw.items():
            setattr(self, k, v)


def strip_t_comments(lines):
    """Blank /* */ and // comments outside @code blocks.

    String-aware ("..." and [[...]] long strings) so a literal
    like "audio/*" does not open a comment. @code bodies pass
    through verbatim (strip_code handles Java comments later).
    Line count is preserved.
    """
    out = []
    in_block = False
    in_code = False
    in_long = False
    for line in lines:
        s = line.strip()
        if in_code:
            out.append(line)
            if s == "@end":
                in_code = False
            continue
        if not in_block and (s == "@code" or s.startswith("@code(")):
            in_code = True
            out.append(line)
            continue
        buf = []
        i, n = 0, len(line)
        in_str = False
        while i < n:
            if in_block:
                j = line.find("*/", i)
                if j < 0:
                    i = n
                else:
                    in_block = False
                    i = j + 2
                continue
            if in_long:
                j = line.find("]]", i)
                if j < 0:
                    buf.append(line[i:])
                    i = n
                else:
                    buf.append(line[i:j + 2])
                    in_long = False
                    i = j + 2
                continue
            if in_str:
                buf.append(line[i])
                if line[i] == "\\" and i + 1 < n:
                    buf.append(line[i + 1])
                    i += 2
                    continue
                if line[i] == '"':
                    in_str = False
                i += 1
                continue
            if line.startswith("[[", i):
                in_long = True
                buf.append("[[")
                i += 2
            elif line[i] == '"':
                in_str = True
                buf.append(line[i])
                i += 1
            elif line.startswith("/*", i):
                in_block = True
                i += 2
            elif line.startswith("//", i):
                break
            else:
                buf.append(line[i])
                i += 1
        out.append("".join(buf))
    return out


CLASS_DECL_RE = re.compile(
    r"^类\s+([^\s:<（(]+)\s*(?:<([^>]*)>)?\s*(?::\s*([^\s<（(]+))?")


def scan_library(root):
    """Returns (leaves, proxy_map, t_classes, stats).

    t_classes: .t class name -> registry entry (base, proxy,
    suffix, imports, .t methods/fields, Java members declared in
    class-level @code, nested Java type names). This is the peer
    class model the probe resolves peer receivers against.
    """
    files = sorted(pathlib.Path(root).rglob("*.t"))
    leaves = []
    proxy_map = {}
    t_classes = {}
    stats = collections.Counter()
    stats["files"] = len(files)
    for path in files:
        text = path.read_text(encoding="utf-8", errors="replace")
        lines = strip_t_comments(text.splitlines())
        rel = str(path)
        file_imports = []
        for line in lines:
            for kind, value in ANN_RE.findall(line.strip()):
                if kind == "导入Java":
                    file_imports.append(value)
        # Annotations attach to the next declaration: 类 (class
        # imports/proxy/suffix) or 方法/属性 (method imports, e.g.
        # @导入Java on 打开严格模式 in 安卓_窗口.t).
        pending = []
        class_ann = {}
        method_ann = {}  # line index -> imports
        for idx, line in enumerate(lines):
            s = line.strip()
            if s == "@code" or s.startswith("@code("):
                # Skip the Java body for annotation purposes.
                continue
            for kind, value in ANN_RE.findall(s):
                pending.append((kind, value))
                stats["ann_" + kind] += 1
                if kind == "导入Java" and value.endswith(".*"):
                    stats["ann_导入Java_wildcard"] += 1
            m = CLASS_DECL_RE.match(s)
            if m:
                ann = {"imports": [], "proxy": None, "suffix": [],
                       "base": m.group(3),
                       "generic_params": [
                           g.strip().split("=")[0].strip()
                           for g in (m.group(2) or "").split(",")
                           if g.strip()]}
                for kind, value in pending:
                    if kind == "导入Java":
                        ann["imports"].append(value)
                    elif kind == "指代类":
                        ann["proxy"] = value
                    elif kind == "后缀代码":
                        ann["suffix"].append(value)
                class_ann[m.group(1)] = ann
                if ann["proxy"]:
                    proxy_map[m.group(1)] = ann["proxy"]
                entry = t_classes.setdefault(m.group(1), {
                    "base": ann["base"], "proxy": ann["proxy"],
                    "suffix": ann["suffix"],
                    "imports": ann["imports"],
                    "generic_params": ann["generic_params"],
                    "methods": collections.defaultdict(list),
                    "fields": {}, "java_fields": {},
                    "java_methods": collections.defaultdict(list),
                    "nested_types": set(), "file": rel})
                if entry["file"] != rel:
                    stats["duplicate_t_classes"] += 1
                pending = []
                continue
            if METHOD_RE.match(s) or FIELD_RE.match(s) or \
                    s.startswith(("事件 ", "定义事件")):
                imports = [v for k, v in pending if k == "导入Java"]
                if imports:
                    method_ann[idx] = imports
                    stats["method_level_imports"] += len(imports)
                pending = []
        # Leaves with enclosing class/method context.
        owner = None
        params = {}
        t_locals = {}
        in_method = False
        cur_method_imports = []
        i = 0
        while i < len(lines):
            s = lines[i].strip()
            m = CLASS_DECL_RE.match(s)
            if m:
                owner = m.group(1)
                in_method = False
                i += 1
                continue
            if s.startswith("结束 类"):
                owner = None
                in_method = False
                i += 1
                continue
            mm = METHOD_RE.match(s)
            if mm and not s.startswith("结束"):
                params = {pn: pt for pn, pt in
                          PARAM_RE.findall(mm.group(2))}
                t_locals = {}
                in_method = True
                cur_method_imports = method_ann.get(i, [])
                if owner in t_classes:
                    t_classes[owner]["methods"][mm.group(1)].append(
                        mm.group(3) or "")
                i += 1
                continue
            if s.startswith(("结束 方法", "结束 属性读", "结束 属性写",
                             "结束 事件")):
                in_method = False
                params = {}
                t_locals = {}
                cur_method_imports = []
                i += 1
                continue
            if owner and not in_method:
                fm = FIELD_RE.match(s)
                if fm and owner in t_classes:
                    t_classes[owner]["fields"][fm.group(1)] = \
                        fm.group(2)
            if in_method:
                fm = FIELD_RE.match(s)
                if fm:
                    t_locals[fm.group(1)] = fm.group(2)
                else:
                    lm = re.match(r"^(?:变量|常量)\s+([^\s:=]+)\s*=",
                                  s)
                    if lm:
                        t_locals.setdefault(lm.group(1), "")
            ann = class_ann.get(owner, {"imports": [], "proxy": None,
                                        "suffix": []})
            imports = list(ann["imports"]) + list(cur_method_imports)
            if s == "@code" or s.startswith("@code("):
                body = []
                start = i + 1
                i += 1
                while i < len(lines) and lines[i].strip() != "@end":
                    body.append(lines[i])
                    i += 1
                i += 1  # skip @end
                leaves.append(Leaf(
                    file=rel, line=start, kind="block", owner=owner,
                    code="\n".join(body), params=dict(params),
                    imports=imports, proxy=ann["proxy"],
                    suffix=list(ann["suffix"]),
                    file_imports=file_imports,
                    t_locals=dict(t_locals)))
                stats["leaves_block"] += 1
                if not in_method:
                    stats["leaves_block_class_level"] += 1
                continue
            code_text = None
            if s.startswith("code ") or s == "code":
                code_text = s[4:].strip()
            elif "= code " in s:
                code_text = s.split("= code ", 1)[1].strip()
            if code_text is not None:
                leaves.append(Leaf(
                    file=rel, line=i + 1, kind="line", owner=owner,
                    code=code_text, params=dict(params),
                    imports=imports, proxy=ann["proxy"],
                    suffix=list(ann["suffix"]),
                    file_imports=file_imports,
                    t_locals=dict(t_locals)))
                stats["leaves_line"] += 1
            i += 1
    stats["leaves_total"] = len(leaves)
    stats["proxy_classes"] = len(proxy_map)
    stats["t_classes"] = len(t_classes)
    # Java members / nested types declared inside @code. Class-level
    # blocks declare peer members; nested type names anywhere are
    # resolvable simple names in their file's leaves.
    member_field = re.compile(
        r"(?:^|[;{}]\s*)(?:public|private|protected|static|final|"
        r"volatile|transient|\s)+?"
        r"([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)"
        r"(?:\s*<[^;{}()]*>)?(\s*\[\s*\])*\s+"
        r"([A-Za-z_$][\w$]*)\s*(?=[=;,])")
    member_method = re.compile(
        r"(?:^|[;{}]\s*)(?:@\w+\s*)?(?:public|private|protected|"
        r"static|final|abstract|synchronized|native|\s)+?"
        r"([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)"
        r"(?:\s*<[^;{}()]*>)?(\s*\[\s*\])*\s+"
        r"([A-Za-z_$][\w$]*)\s*\([^;{}]*\)\s*"
        r"(?:throws[^{;]*)?[{;]")
    nested = re.compile(
        r"\b(?:class|interface|enum)\s+([A-Za-z_$][\w$]*)")
    for leaf in leaves:
        code = strip_code(leaf.code)
        entry = t_classes.get(leaf.owner)
        if entry is None:
            continue
        for name in nested.findall(code):
            entry["nested_types"].add(name)
        # Member fragments live in class-level blocks; method-body
        # blocks only contribute nested/anon types. Heuristic: a
        # block whose owner method params are empty and which
        # declares modifiers at line starts. The scan marked
        # class-level blocks only in aggregate, so re-derive: a
        # block leaf with no .t params may still be a method body;
        # member regexes require access modifiers, which method
        # bodies rarely carry on locals.
        for m in member_field.finditer(code):
            if m.group(1) not in JAVA_KEYWORDS or \
                    m.group(1) in PRIMITIVES:
                entry["java_fields"].setdefault(
                    m.group(3),
                    m.group(1) + ("[]" if m.group(2) else ""))
        for m in member_method.finditer(code):
            if m.group(3) not in JAVA_KEYWORDS:
                entry["java_methods"][m.group(3)].append(
                    m.group(1) + ("[]" if m.group(2) else ""))
    return leaves, proxy_map, t_classes, stats


# ------------------------------------------------------------------
# Name resolution
# ------------------------------------------------------------------
class Resolver:
    def __init__(self, index):
        self.index = index
        # simple name -> [fqcn] for wildcard candidate lookup, and
        # package -> {simple: [fqcn]} (direct members only; inner
        # classes keyed by Outer$Inner under their package).
        self.by_package = collections.defaultdict(
            lambda: collections.defaultdict(list))
        for name in index:
            if "." in name:
                pkg, simple = name.rsplit(".", 1)
            else:
                pkg, simple = "", name
            self.by_package[pkg][simple].append(name)

    def lookup_fqcn(self, dotted):
        """Exact class, trying $-joins for inner classes."""
        if dotted in self.index:
            return dotted
        cand = dotted
        while "." in cand:
            head, _, tail = cand.rpartition(".")
            if head.count(".") < 1:
                break
            cand = head + "$" + tail
            if cand in self.index:
                return cand
        return None

    def resolve(self, name, imports):
        """-> (status, fqcn_or_candidates).

        status: resolved / conflict / unresolved / primitive /
        type-param. Java order: single-type import shadows
        java.lang shadows wildcard; >1 wildcard candidate is a
        conflict only when nothing earlier matched.
        """
        if name in PRIMITIVES:
            return "primitive", name
        if len(name) == 1 and name.isupper():
            return "type-param", name
        if "." in name:
            hit = self.lookup_fqcn(name)
            if hit:
                return "resolved", hit
            # Outer.Inner with Outer imported / in java.lang /
            # wildcard: resolve the head, then $-join the rest.
            head, _, rest = name.partition(".")
            status, fq = self.resolve(head, imports)
            if status == "resolved":
                cand = fq + "$" + rest.replace(".", "$")
                if cand in self.index:
                    return "resolved", cand
                return "unresolved", name + " (inner of " + fq + ")"
            return "unresolved", name
        # Single-type imports (incl. inner-class imports).
        for imp in imports:
            if imp.endswith(".*"):
                continue
            if imp.rsplit(".", 1)[-1] == name:
                hit = self.lookup_fqcn(imp)
                if hit:
                    return "resolved", hit
                return "unresolved", imp + " (imported, not in index)"
        # java.lang implicit.
        if "java.lang." + name in self.index:
            return "resolved", "java.lang." + name
        # Wildcard imports.
        candidates = []
        for imp in imports:
            if not imp.endswith(".*"):
                continue
            pkg = imp[:-2]
            # Package wildcard: direct members. Inner-class
            # wildcard (a.b.Outer.*): members Outer$X.
            hit = self.lookup_fqcn(pkg)
            if hit and "$" in hit or (hit and pkg.count(".") >= 2
                                      and hit in self.index
                                      and self._is_class_pkg(pkg)):
                prefix = hit + "$"
                for fq in self.index:
                    if fq.startswith(prefix) and "$" not in \
                            fq[len(prefix):]:
                        if fq[len(prefix):] == name:
                            candidates.append(fq)
                continue
            for fq in self.by_package.get(pkg, {}).get(name, []):
                candidates.append(fq)
        candidates = sorted(set(candidates))
        if len(candidates) == 1:
            return "resolved", candidates[0]
        if len(candidates) > 1:
            return "conflict", candidates
        return "unresolved", name

    def _is_class_pkg(self, pkg):
        # a.b.Outer.* where Outer is a class, not a package: the
        # package a.b has no direct member named Outer's package
        # path... approximated by: pkg itself is a known class.
        return self.lookup_fqcn(pkg) is not None


# ------------------------------------------------------------------
# Leaf analysis
# ------------------------------------------------------------------
def strip_code(code):
    """Blank comments and literal contents, keep literal markers.

    Strings become "" (type String), chars '' , numbers stay.
    """
    out = []
    i, n = 0, len(code)
    while i < n:
        c = code[i]
        if code.startswith("//", i):
            j = code.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif code.startswith("/*", i):
            j = code.find("*/", i)
            j = n if j < 0 else j + 2
            out.append("".join("\n" if ch == "\n" else " "
                               for ch in code[i:j]))
            i = j
        elif c == '"' and code.startswith('"""', i):
            j = code.find('"""', i + 3)
            j = n if j < 0 else j + 3
            out.append('""' + " " * max(0, j - i - 2))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and code[j] != c:
                if code[j] == "\\":
                    j += 1
                j += 1
            j = min(n, j + 1)
            marker = '""' if c == '"' else "''"
            out.append(marker + " " * max(0, j - i - 2))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


TOKEN_RE = re.compile(r"""
    (?P<hash>\#[\w]+|\#[^\s\w<>(){}[\];,.]+)
  | (?P<ident>[A-Za-z_$][\w$]*)
  | (?P<number>\d[\w.]*)
  | (?P<string>"")
  | (?P<char>'')
  | (?P<op>::|->|\+\+|--|==|!=|<=|>=|&&|\|\||<<|>>|>>>|\+=|-=|\*=|/=|%=|&=|\|=|\^=|\.\.\.)
  | (?P<punct>[^\s])
""", re.VERBOSE)


def tokenize(code):
    toks = []
    for m in TOKEN_RE.finditer(code):
        kind = m.lastgroup
        toks.append((kind, m.group(), m.start()))
    return toks


class Analyzer:
    def __init__(self, index, resolver, proxy_map, t_classes):
        self.index = index
        self.resolver = resolver
        self.proxy_map = proxy_map
        self.t_classes = t_classes
        self.counts = collections.Counter()
        self.unresolved_types = collections.Counter()
        self.conflict_types = collections.Counter()
        self.unresolved_calls = collections.Counter()
        self.unknown_receiver_shapes = collections.Counter()
        self.examples = collections.defaultdict(list)

    # -- type lattice helpers ------------------------------------
    def t_type_to_java(self, tname, leaf):
        tname = tname.strip().rstrip("?")
        dims = ""
        while tname.endswith("[]"):
            dims += "[]"
            tname = tname[:-2]
        if tname in T_SCALARS:
            return T_SCALARS[tname] + dims
        if tname in self.proxy_map:
            target = self.proxy_map[tname]
            hit = self.resolver.lookup_fqcn(target)
            if hit:
                return hit + dims
            if target in PRIMITIVES:
                return target + dims
            if "." not in target:
                return "java.lang." + target + dims
            return target + dims
        # A .t class with no proxy: its peer type is not in the
        # index; mark it so receiver inference reports peer shape.
        return "peer:" + tname + dims

    def owner_type(self, leaf):
        if leaf.proxy:
            hit = self.resolver.lookup_fqcn(leaf.proxy)
            if hit:
                return hit
            if leaf.proxy in PRIMITIVES:
                return leaf.proxy
            if "." not in leaf.proxy:
                return "java.lang." + leaf.proxy
            return leaf.proxy
        # Peer class: supertype from @后缀代码 extends/implements.
        for suffix in leaf.suffix:
            m = re.match(r"extends\s+([\w.]+)", suffix)
            if m:
                status, fq = self.resolver.resolve(m.group(1),
                                                   leaf.imports)
                if status == "resolved":
                    return fq
        return "peer:" + (leaf.owner or "?")

    def peer_chain(self, tname):
        """[.t class names] from tname up its .t base chain."""
        chain = []
        cur = tname
        while cur and cur in self.t_classes and cur not in chain:
            chain.append(cur)
            cur = self.t_classes[cur]["base"]
        return chain

    def peer_java_supertypes(self, tname):
        """Java supertypes of a peer class: proxy target, suffix
        extends/implements, and the same up the .t base chain."""
        out = []
        for name in self.peer_chain(tname):
            entry = self.t_classes[name]
            if entry["proxy"]:
                hit = self.resolver.lookup_fqcn(entry["proxy"])
                if hit:
                    out.append(hit)
                elif "." not in entry["proxy"] and \
                        entry["proxy"] not in PRIMITIVES:
                    out.append("java.lang." + entry["proxy"])
            for suffix in entry["suffix"]:
                for m in re.finditer(
                        r"(?:extends|implements)\s+([\w.]+"
                        r"(?:\s*,\s*[\w.]+)*)", suffix):
                    for part in m.group(1).split(","):
                        status, fq = self.resolver.resolve(
                            part.strip(), entry["imports"])
                        if status == "resolved":
                            out.append(fq)
        return out

    def peer_lookup_method(self, tname, name, leaf):
        """Return type (Java/peer) of a peer method, or None.

        Searches .t methods and @code members up the base chain,
        then Java supertypes (proxy/suffix)."""
        for cls in self.peer_chain(tname):
            entry = self.t_classes[cls]
            if name in entry["methods"]:
                ret = entry["methods"][name][0]
                return self.t_type_to_java(ret, leaf) if ret \
                    else "void"
            if name in entry["java_methods"]:
                ret = entry["java_methods"][name][0]
                status, fq = self.resolver.resolve(
                    ret.replace("[]", ""), entry["imports"])
                if status in ("resolved", "primitive"):
                    return fq + ("[]" if ret.endswith("[]") else "")
                return "unknown:" + ret
        for sup in self.peer_java_supertypes(tname):
            cands = self.lookup_methods(sup, name)
            if cands:
                return method_sig(cands[0][1])[1]
        return None

    def peer_lookup_field(self, tname, name, leaf):
        for cls in self.peer_chain(tname):
            entry = self.t_classes[cls]
            if name in entry["fields"]:
                return self.t_type_to_java(entry["fields"][name],
                                           leaf)
            if name in entry["java_fields"]:
                t = entry["java_fields"][name]
                status, fq = self.resolver.resolve(
                    t.replace("[]", ""), entry["imports"])
                if status in ("resolved", "primitive"):
                    return fq + ("[]" if t.endswith("[]") else "")
                return "unknown:" + t
        for sup in self.peer_java_supertypes(tname):
            hit = self.lookup_field(sup, name)
            if hit:
                return hit[1]
        return None

    def ancestors(self, fqcn):
        """Class + superclasses + interfaces (BFS, index only)."""
        seen = []
        queue = [fqcn]
        visited = set()
        while queue:
            cur = queue.pop(0)
            if cur in visited:
                continue
            visited.add(cur)
            info = self.index.get(cur)
            if info is None:
                continue
            seen.append(info)
            if info.super_name:
                queue.append(info.super_name)
            queue.extend(info.interfaces)
        return seen

    def is_subtype(self, sub, sup):
        if sub == sup:
            return True
        if sup == "java.lang.Object" and sub not in PRIMITIVES:
            return True
        return any(info.name == sup for info in self.ancestors(sub))

    def arg_compatible(self, arg, param):
        if arg is None or arg.startswith("unknown"):
            return True  # unknown args do not veto an overload
        if param.endswith("[]") and not arg.endswith("[]"):
            param = param[:-2]  # varargs element
        if arg == param:
            return True
        widen = {"byte": {"short", "int", "long", "float", "double"},
                 "short": {"int", "long", "float", "double"},
                 "char": {"int", "long", "float", "double"},
                 "int": {"long", "float", "double"},
                 "long": {"float", "double"},
                 "float": {"double"}}
        if param in widen.get(arg, ()):
            return True
        box = {"int": "java.lang.Integer", "long": "java.lang.Long",
               "double": "java.lang.Double",
               "float": "java.lang.Float",
               "boolean": "java.lang.Boolean",
               "char": "java.lang.Character",
               "byte": "java.lang.Byte",
               "short": "java.lang.Short"}
        if box.get(arg) == param or box.get(param) == arg:
            return True
        if arg == "null":
            return param not in PRIMITIVES
        if arg.endswith("[]") or param.endswith("[]"):
            return param == "java.lang.Object"
        if arg.startswith("peer:") or param.startswith("peer:"):
            return True
        return self.is_subtype(arg, param)

    # -- member lookup --------------------------------------------
    def lookup_methods(self, fqcn, name):
        out = []
        for info in self.ancestors(fqcn):
            for desc, access in info.methods.get(name, []):
                out.append((info.name, desc, access))
        return out

    def lookup_field(self, fqcn, name):
        for info in self.ancestors(fqcn):
            if name in info.fields:
                desc, access = info.fields[name][0]
                return info.name, desc_type(desc)[0], access
        return None

    # -- per-leaf --------------------------------------------------
    def analyze(self, leaf):
        code = strip_code(leaf.code)
        toks = tokenize(code)
        self._leaf = leaf
        self._toks = toks
        self._code = code
        self._locals = {}
        self._collect_locals(leaf, code)
        self._type_names(leaf, code)
        self._calls_and_fields(leaf, toks)
        self._hash_refs(leaf, code)

    def _note_example(self, key, leaf, detail):
        if len(self.examples[key]) < 5:
            self.examples[key].append(
                "%s:%d %s" % (leaf.file, leaf.line, detail))

    def _collect_locals(self, leaf, code):
        # Declared locals / params / catch vars / enhanced-for vars.
        pat = re.compile(
            r"(?:^|[;{(,}\n]\s*)(?:final\s+)?"
            r"([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)"
            r"(?:\s*<[^;{}()]*>)?(\s*\[\s*\])*\s+"
            r"([A-Za-z_$][\w$]*)\s*(?=[=;,):])")
        for m in pat.finditer(code):
            tname, dims, var = m.group(1), m.group(2), m.group(3)
            if tname in JAVA_KEYWORDS and tname not in PRIMITIVES:
                continue
            if var in JAVA_KEYWORDS:
                continue
            status, fq = self.resolver.resolve(tname, leaf.imports)
            if status == "resolved":
                self._locals[var] = fq + ("[]" if dims else "")
            elif status == "primitive":
                self._locals[var] = tname + ("[]" if dims else "")
            elif tname in self.t_classes:
                self._locals[var] = "peer:" + tname
            else:
                self._locals.setdefault(var, "unknown:" + tname)
        # var x = expr: type from initializer shape (new/cast/call
        # typing happens lazily through _expr_type on the RHS span
        # is overkill for the probe; record the name as unknown).
        for m in re.finditer(r"\bvar\s+([A-Za-z_$][\w$]*)\s*=",
                             code):
            self._locals.setdefault(m.group(1), "unknown:var")
        # Lambda parameters: (a, b) -> / a -> . Names known, types
        # come from the functional interface (not inferred here).
        for m in re.finditer(
                r"\(\s*([A-Za-z_$][\w$]*(?:\s*,\s*"
                r"[A-Za-z_$][\w$]*)*)\s*\)\s*->", code):
            for var in m.group(1).split(","):
                self._locals.setdefault(var.strip(),
                                        "unknown:lambda-param")
        # Owner-class Java fields (@code members) and .t fields are
        # in scope unqualified.
        entry = self.t_classes.get(leaf.owner, {})
        for name, t in entry.get("java_fields", {}).items():
            status, fq = self.resolver.resolve(
                t.replace("[]", ""), leaf.imports)
            if status in ("resolved", "primitive"):
                self._locals.setdefault(
                    name, fq + ("[]" if t.endswith("[]") else ""))
        for name, t in entry.get("fields", {}).items():
            self._locals.setdefault(
                name, self.t_type_to_java(t, leaf))
        for name, tname in leaf.params.items():
            self._locals["#" + name] = self.t_type_to_java(tname, leaf)
        for name, tname in leaf.t_locals.items():
            self._locals.setdefault(
                "#" + name,
                self.t_type_to_java(tname, leaf) if tname
                else "unknown:t-local")

    # Type-position occurrences.
    TYPE_PATTERNS = [
        ("new", re.compile(r"\bnew\s+([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)\s*(?:<[^;{}()]*>)?\s*\(")),
        ("cast", re.compile(r"\(\s*([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)(?:\s*<[^;{}()]*>)?(?:\s*\[\s*\])*\s*\)\s*(?=[\w\"'(#])")),
        ("instanceof", re.compile(r"\binstanceof\s+([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)")),
        ("decl", re.compile(r"(?:^|[;{(,]\s*)(?:final\s+)?([A-Z][\w$]*(?:\.[A-Za-z_$][\w$]*)*)(?:\s*<[^;{}()]*>)?(?:\s*\[\s*\])*\s+[A-Za-z_$][\w$]*\s*(?=[=;,):])")),
        ("static-receiver", re.compile(r"(?<![\w$.#])([A-Z][\w$]*(?:\.[A-Za-z_$][\w$]*)*)\s*\.\s*[A-Za-z_$][\w$]*\s*(?:\(|(?![\w(]))")),
        ("generic-arg", re.compile(r"<\s*([A-Z][\w$]*(?:\.[A-Za-z_$][\w$]*)*)\s*(?:,|>|extends|super)")),
        ("throws-catch", re.compile(r"\b(?:throws|catch\s*\()\s*([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)")),
        ("extends-implements", re.compile(r"\b(?:extends|implements)\s+([A-Za-z_$][\w$]*(?:\.[A-Za-z_$][\w$]*)*)")),
        ("annotation", re.compile(r"@([A-Z][\w$]*(?:\.[A-Za-z_$][\w$]*)*)")),
        ("array-type", re.compile(r"\b([A-Z][\w$]*(?:\.[A-Za-z_$][\w$]*)*)\s*\[\s*\]")),
        ("method-ref", re.compile(r"(?<![\w$.#])([A-Z][\w$]*(?:\.[A-Za-z_$][\w$]*)*)\s*::")),
        ("cls-ref", re.compile(r"#(?:cls|ncls)<([^<>]+)>")),
    ]

    def _type_names(self, leaf, code):
        seen_spans = []
        for shape, pat in self.TYPE_PATTERNS:
            for m in pat.finditer(code):
                name = m.group(1)
                span = m.span(1)
                if any(span[0] < e and s < span[1]
                       for s, e in seen_spans):
                    continue
                seen_spans.append(span)
                if shape == "cls-ref":
                    # #cls<.t 类型> / #cls<java.type>
                    inner = name.strip()
                    self.counts["type_total"] += 1
                    self.counts["type_shape_" + shape] += 1
                    if inner in self.proxy_map:
                        self.counts["type_resolved"] += 1
                    elif inner in self.t_classes:
                        self.counts["type_peer"] += 1
                    elif inner.rstrip("0123456789") in (
                            "模板类型", "类型", "T", "E", "K", "V"):
                        self.counts["type_type-param"] += 1
                    else:
                        status, _r = self.resolver.resolve(
                            inner, leaf.imports)
                        self.counts["type_" + status] += 1
                        if status == "unresolved":
                            self.unresolved_types[inner] += 1
                    continue
                if name.split(".")[0] in JAVA_KEYWORDS and \
                        name not in PRIMITIVES:
                    continue
                if name in self.t_classes:
                    self.counts["type_total"] += 1
                    self.counts["type_peer"] += 1
                    self.counts["type_shape_" + shape] += 1
                    continue
                entry = self.t_classes.get(leaf.owner, {})
                if name in entry.get("nested_types", ()):
                    self.counts["type_total"] += 1
                    self.counts["type_nested"] += 1
                    self.counts["type_shape_" + shape] += 1
                    continue
                status, result = self.resolver.resolve(
                    name, leaf.imports)
                if status == "unresolved":
                    # Would file-scope imports resolve it? (Scope
                    # question: class/method annotation vs file.)
                    fstatus, _fr = self.resolver.resolve(
                        name, leaf.file_imports)
                    if fstatus == "resolved":
                        self.counts[
                            "type_unresolved_file_scope_would_fix"] += 1
                self.counts["type_total"] += 1
                self.counts["type_" + status] += 1
                self.counts["type_shape_" + shape] += 1
                if status == "unresolved":
                    self.unresolved_types[name] += 1
                    self._note_example("type_unresolved", leaf, name)
                elif status == "conflict":
                    self.conflict_types[
                        name + " -> " + ",".join(result)] += 1
                    self._note_example("type_conflict", leaf,
                                       name + " " + str(result))

    def _hash_refs(self, leaf, code):
        for m in re.finditer(r"#([\w]+|[^\s\w<>(){}[\];,.]+)",
                             code):
            ref = m.group(1)
            self.counts["hash_total"] += 1
            if ref == "this":
                self.counts["hash_this"] += 1
            elif ref in ("cls", "ncls", "mem", "expr", "get", "set",
                         "sys"):
                self.counts["hash_" + ref] += 1
            elif ref in leaf.params:
                self.counts["hash_param"] += 1
            elif ref in leaf.t_locals:
                self.counts["hash_t_local"] += 1
            else:
                found = any(
                    ref in self.t_classes.get(cls, {}).get(
                        "fields", {})
                    for cls in self.peer_chain(leaf.owner or ""))
                member = any(
                    ref in self.t_classes.get(cls, {}).get(
                        "methods", {})
                    for cls in self.peer_chain(leaf.owner or ""))
                if found:
                    self.counts["hash_field"] += 1
                elif member:
                    self.counts["hash_member"] += 1
                else:
                    self.counts["hash_other"] += 1
                    self._note_example("hash_other", leaf, "#" + ref)

    # -- receiver typing -------------------------------------------
    def _match_backward(self, toks, close_idx):
        pairs = {")": "(", "]": "[", "}": "{"}
        open_tok = pairs[toks[close_idx][1]]
        depth = 0
        for i in range(close_idx, -1, -1):
            if toks[i][1] == toks[close_idx][1]:
                depth += 1
            elif toks[i][1] == open_tok:
                depth -= 1
                if depth == 0:
                    return i
        return -1

    def _arg_count_and_types(self, toks, open_idx):
        """Args between parens at open_idx: (count, [types])."""
        close = self._match_forward(toks, open_idx)
        if close < 0:
            return 0, []
        spans = []
        depth = 0
        start = open_idx + 1
        for i in range(open_idx + 1, close):
            t = toks[i][1]
            if t in ("(", "[", "{", "<"):
                depth += 1
            elif t in (")", "]", "}", ">"):
                depth -= 1
            elif t == "," and depth == 0:
                spans.append((start, i))
                start = i + 1
        if close > start or spans:
            spans.append((start, close))
        spans = [(a, b) for a, b in spans if a < b]
        types = [self._expr_type(toks, a, b) for a, b in spans]
        return len(spans), types

    def _match_forward(self, toks, open_idx):
        pairs = {"(": ")", "[": "]", "{": "}"}
        close_tok = pairs[toks[open_idx][1]]
        depth = 0
        for i in range(open_idx, len(toks)):
            if toks[i][1] == toks[open_idx][1]:
                depth += 1
            elif toks[i][1] == close_tok:
                depth -= 1
                if depth == 0:
                    return i
        return -1

    def _expr_type(self, toks, a, b):
        """Shallow type of token span [a,b); None = unknown."""
        if a >= b:
            return None
        # Strip wrapping parens.
        while b - a >= 3 and toks[a][1] == "(" and \
                self._match_forward(toks, a) == b - 1:
            # Cast? (Type) expr has the close before b-1.
            a += 1
            b -= 1
        # Cast: (Type) rest
        if toks[a][1] == "(":
            close = self._match_forward(toks, a)
            if 0 < close < b - 1:
                inner = "".join(t[1] for t in toks[a + 1:close])
                inner = re.sub(r"<.*>", "", inner)
                dims = inner.count("[]")
                inner = inner.replace("[]", "")
                status, fq = self.resolver.resolve(
                    inner, self._leaf.imports)
                if status in ("resolved", "primitive"):
                    return fq + "[]" * dims
                return None
        # Top-level binary operator: boolean / numeric / concat.
        depth = 0
        for i in range(a, b):
            t = toks[i][1]
            if t in ("(", "[", "{"):
                depth += 1
            elif t in (")", "]", "}"):
                depth -= 1
            elif depth == 0 and t in ("==", "!=", "<", ">", "<=",
                                      ">=", "&&", "||"):
                return "boolean"
            elif depth == 0 and t == "+" and i > a:
                lt = self._expr_type(toks, a, i)
                if lt == "java.lang.String":
                    return "java.lang.String"
                rt = self._expr_type(toks, i + 1, b)
                if rt == "java.lang.String":
                    return "java.lang.String"
                return lt if lt in PRIMITIVES else rt
            elif depth == 0 and t in ("-", "*", "/", "%", "&", "|",
                                      "^", "<<", ">>", ">>>") and i > a:
                lt = self._expr_type(toks, a, i)
                return lt if lt in PRIMITIVES else "int"
        kind, text = toks[a][0], toks[a][1]
        if kind == "string":
            # "x".method() / "x".field handled by postfix below.
            base, pos = "java.lang.String", a + 1
        elif kind == "char":
            base, pos = "char", a + 1
        elif kind == "number":
            base = ("long" if text.endswith(("l", "L")) else
                    "double" if any(c in text for c in ".eE") and
                    not text.lower().startswith("0x") else
                    "float" if text.endswith(("f", "F")) else "int")
            pos = a + 1
        elif text in ("true", "false"):
            base, pos = "boolean", a + 1
        elif text == "null":
            base, pos = "null", a + 1
        elif text == "this":
            base, pos = self.owner_type(self._leaf), a + 1
        elif text == "super":
            owner = self.owner_type(self._leaf)
            info = self.index.get(owner)
            base = info.super_name if info and info.super_name \
                else "unknown:super"
            pos = a + 1
        elif text == "new":
            # new Type(...) / new Type[...] / new Type[]{...}
            j = a + 1
            parts = []
            while j < b and (toks[j][0] == "ident" or toks[j][1] == "."):
                parts.append(toks[j][1])
                j += 1
            if j < b and toks[j][1] == "<":
                depth = 0
                while j < b:
                    if toks[j][1] == "<":
                        depth += 1
                    elif toks[j][1] == ">":
                        depth -= 1
                        if depth == 0:
                            j += 1
                            break
                    j += 1
            status, fq = self.resolver.resolve(
                "".join(parts), self._leaf.imports)
            if status not in ("resolved", "primitive"):
                return None
            base = fq
            pos = j
            if pos < b and toks[pos][1] == "(":
                close = self._match_forward(toks, pos)
                pos = close + 1 if close >= 0 else b
                # Anonymous class body { ... } after the ctor call.
                if pos < b and toks[pos][1] == "{":
                    close = self._match_forward(toks, pos)
                    pos = close + 1 if close >= 0 else b
            while pos < b and toks[pos][1] == "[":
                close = self._match_forward(toks, pos)
                base += "[]"
                pos = close + 1 if close >= 0 else b
            if pos < b and toks[pos][1] == "{":
                close = self._match_forward(toks, pos)
                pos = close + 1 if close >= 0 else b
        elif kind == "hash":
            if text == "#this":
                base = self.owner_type(self._leaf)
            elif text in self._locals:
                base = self._locals[text]
            elif text.startswith(("#cls", "#ncls")):
                base = None
            else:
                entry = self.t_classes.get(self._leaf.owner, {})
                fields = entry.get("fields", {})
                ref = text[1:]
                if ref in fields:
                    base = self.t_type_to_java(fields[ref],
                                               self._leaf)
                else:
                    base = None
            pos = a + 1
            # #cls<T>.member / #mem<...>: skip <...> span.
            if pos < b and toks[pos][1] == "<":
                depth = 0
                while pos < b:
                    if toks[pos][1] == "<":
                        depth += 1
                    elif toks[pos][1] == ">":
                        depth -= 1
                        if depth == 0:
                            pos += 1
                            break
                    pos += 1
                if text.startswith(("#cls", "#ncls")):
                    inner = "".join(t[1] for t in toks[a + 2:pos - 1])
                    if inner in self.proxy_map:
                        hit = self.resolver.lookup_fqcn(
                            self.proxy_map[inner])
                        base = hit
                    else:
                        status, fq = self.resolver.resolve(
                            inner, self._leaf.imports)
                        base = fq if status == "resolved" else None
        elif kind == "ident":
            if text in self._locals:
                base, pos = self._locals[text], a + 1
            elif text[:1].isupper() or True:
                # Dotted chain: longest prefix that resolves as a
                # type (android.graphics.Color, Outer.Inner, or a
                # simple imported name); remaining segments are
                # member accesses handled by the postfix loop.
                parts = [text]
                pos = a + 1
                while pos + 1 < b and toks[pos][1] == "." and \
                        toks[pos + 1][0] == "ident":
                    parts.append(toks[pos + 1][1])
                    pos += 2
                base = None
                for k in range(len(parts), 0, -1):
                    status, fq = self.resolver.resolve(
                        ".".join(parts[:k]), self._leaf.imports)
                    if status == "resolved":
                        base = fq
                        pos = a + 2 * k - 1
                        break
                if base is None:
                    pos = a + 1
                    if text[:1].isupper():
                        entry = self.t_classes.get(
                            self._leaf.owner, {})
                        if text in entry.get("nested_types", ()):
                            base = "unknown:nested:" + text
                    if base is None:
                        owner = self.owner_type(self._leaf)
                        if owner.startswith("peer:"):
                            base = self.peer_lookup_field(
                                owner[5:], text, self._leaf)
                        else:
                            hit = self.lookup_field(owner, text)
                            if hit:
                                base = hit[1]
            else:
                owner = self.owner_type(self._leaf)
                hit = self.lookup_field(owner, text) \
                    if not owner.startswith("peer:") else None
                base = hit[1] if hit else None
                pos = a + 1
        elif text in ("!", "-", "+", "~", "++", "--"):
            inner = self._expr_type(toks, a + 1, b)
            return "boolean" if text == "!" else inner
        else:
            return None
        # Postfix chain: .field / .method(args) / [index]
        while pos < b:
            if toks[pos][1] == "." and pos + 1 < b and \
                    toks[pos + 1][0] == "ident":
                member = toks[pos + 1][1]
                if pos + 2 < b and toks[pos + 2][1] == "(":
                    argc, argtypes = self._arg_count_and_types(
                        toks, pos + 2)
                    base = self._call_return(base, member, argc,
                                             argtypes)
                    close = self._match_forward(toks, pos + 2)
                    pos = close + 1 if close >= 0 else b
                else:
                    base = self._field_type(base, member)
                    pos += 2
            elif toks[pos][1] == "[":
                close = self._match_forward(toks, pos)
                if base and base.endswith("[]"):
                    base = base[:-2]
                elif base == "java.lang.String":
                    base = None
                pos = close + 1 if close >= 0 else b
            elif toks[pos][1] in ("++", "--"):
                pos += 1
            else:
                break
        return base

    def _field_type(self, recv, name):
        if not recv or recv.startswith("unknown"):
            return None
        if name == "length" and recv.endswith("[]"):
            return "int"
        if recv.startswith("peer:"):
            return self.peer_lookup_field(recv[5:], name,
                                          self._leaf)
        if recv in PRIMITIVES or recv.endswith("[]"):
            return None
        hit = self.lookup_field(recv, name)
        if hit:
            return hit[1]
        if (recv + "$" + name) in self.index:
            return recv + "$" + name  # inner class as a type
        return None

    def _call_return(self, recv, name, argc, argtypes):
        if recv and recv.startswith("peer:"):
            return self.peer_lookup_method(recv[5:], name,
                                           self._leaf)
        chosen = self._choose_method(recv, name, argc, argtypes)
        if chosen is None:
            return None
        return method_sig(chosen[1])[1]

    def _choose_method(self, recv, name, argc, argtypes):
        """(owner, desc, access) or None; also records ambiguity
        via the returned sentinel in _last_ambiguous."""
        self._last_ambiguous = False
        if not recv or recv.startswith(("unknown", "peer:")) or \
                recv in PRIMITIVES or recv.endswith("[]"):
            return None
        cands = self.lookup_methods(recv, name)
        if not cands:
            return None
        arity = []
        for cand in cands:
            params, _ = method_sig(cand[1])
            varargs = bool(cand[2] & 0x0080)
            if len(params) == argc or \
                    (varargs and argc >= len(params) - 1):
                arity.append(cand)
        if not arity:
            return None
        compat = []
        for cand in arity:
            params, _ = method_sig(cand[1])
            ok = True
            for i, at in enumerate(argtypes):
                pt = params[min(i, len(params) - 1)] if params \
                    else None
                if pt is None or not self.arg_compatible(at, pt):
                    ok = False
                    break
            if ok:
                compat.append(cand)
        pool = compat if compat else arity
        # Dedupe identical descriptors (override chains).
        descs = {c[1] for c in pool}
        if len(descs) > 1:
            self._last_ambiguous = True
        return pool[0]

    def _calls_and_fields(self, leaf, toks):
        owner = self.owner_type(leaf)
        for i, (kind, text, _pos) in enumerate(toks):
            # Member call / field: .name[(]
            if text == "." and i + 1 < len(toks) and \
                    toks[i + 1][0] == "ident":
                member = toks[i + 1][1]
                is_call = i + 2 < len(toks) and toks[i + 2][1] == "("
                # new Outer.Inner(...) / a.b.C(...) constructor
                # chains and package/type segments are counted in
                # the ctor/type tallies, not as member calls.
                if member[:1].isupper() and is_call:
                    start0 = self._receiver_start(toks, i)
                    if start0 is not None and \
                            toks[start0][1] == "new":
                        continue
                if not is_call and member[:1].isupper() and \
                        not member.isupper():
                    # Outer.Inner type segment (or unresolved
                    # nested): type tally covers it.
                    start0 = self._receiver_start(toks, i)
                    recv0 = self._expr_type(toks, start0, i) \
                        if start0 is not None else None
                    if recv0 and not recv0.startswith(
                            ("unknown", "peer:")) and \
                            recv0 not in PRIMITIVES:
                        self.counts["field_inner_class"] += 1
                        continue
                # Package segments (android.view.View.X): the
                # receiver span is an all-lowercase dotted chain
                # and extending it reaches a type; counted in the
                # type tally, not as a field access.
                start = self._receiver_start(toks, i)
                if start is not None:
                    span = "".join(t[1] for t in toks[start:i])
                    if re.fullmatch(r"[a-z][\w]*(\.[a-z][\w]*)*",
                                    span):
                        status, _fq = self.resolver.resolve(
                            span + "." + member, leaf.imports)
                        if status == "resolved" or \
                                member[:1].isupper():
                            continue
                if member == "class" and not is_call:
                    self.counts["field_total"] += 1
                    self.counts["field_resolved"] += 1
                    continue
                recv = self._expr_type(toks, start, i) \
                    if start is not None else None
                if is_call:
                    argc, argtypes = self._arg_count_and_types(
                        toks, i + 2)
                    self._record_call(leaf, recv, member, argc,
                                      argtypes, toks, start, i)
                else:
                    self._record_field(leaf, recv, member)
            # Bare call: name( not preceded by . / new / keyword.
            elif kind == "ident" and text not in JAVA_KEYWORDS and \
                    i + 1 < len(toks) and toks[i + 1][1] == "(" and \
                    (i == 0 or toks[i - 1][1] not in (".", "new")):
                # Declaration shape (Type name(...) { or ;) inside
                # member fragments: prev token is a type/modifier.
                prev = toks[i - 1][1] if i else ""
                if prev in ("public", "private", "protected",
                            "static", "final", "abstract",
                            "synchronized", "native", "void",
                            "int", "long", "boolean", "double",
                            "float", "char", "byte", "short") or \
                        (i and toks[i - 1][0] == "ident" and
                         toks[i - 1][1][:1].isupper()):
                    self.counts["member_decl"] += 1
                    continue
                argc, argtypes = self._arg_count_and_types(toks, i + 1)
                self._record_call(leaf, owner, text, argc, argtypes,
                                  toks, None, i, bare=True)
            # Constructor: new Type(
            elif text == "new" and i + 1 < len(toks):
                j = i + 1
                parts = []
                while j < len(toks) and \
                        (toks[j][0] == "ident" or toks[j][1] == "."):
                    parts.append(toks[j][1])
                    j += 1
                if j < len(toks) and toks[j][1] == "<":
                    depth = 0
                    while j < len(toks):
                        if toks[j][1] == "<":
                            depth += 1
                        elif toks[j][1] == ">":
                            depth -= 1
                            if depth == 0:
                                j += 1
                                break
                        j += 1
                if j < len(toks) and toks[j][1] == "(" and parts:
                    argc, argtypes = self._arg_count_and_types(toks, j)
                    status, fq = self.resolver.resolve(
                        "".join(parts), leaf.imports)
                    self.counts["ctor_total"] += 1
                    if status != "resolved":
                        self.counts["ctor_type_" + status] += 1
                    else:
                        chosen = self._choose_method(
                            fq, "<init>", argc, argtypes)
                        if chosen is not None:
                            self.counts["ctor_resolved"] += 1
                            if self._last_ambiguous:
                                self.counts["ctor_ambiguous"] += 1
                        elif self.lookup_methods(fq, "<init>"):
                            self.counts["ctor_arity_mismatch"] += 1
                            self._note_example(
                                "ctor_arity", leaf,
                                "%s argc=%d" % (fq, argc))
                        else:
                            self.counts["ctor_not_found"] += 1

    def _receiver_start(self, toks, dot_idx):
        """Start index of the receiver expression before dot_idx."""
        i = dot_idx - 1
        if i < 0:
            return None
        while i >= 0:
            kind, text = toks[i][0], toks[i][1]
            if text in (")", "]"):
                open_idx = self._match_backward(toks, i)
                if open_idx < 0:
                    return None
                i = open_idx - 1
                # Method name / new Type / cast before the parens:
                # keep walking over ident(.ident)* and #refs.
                continue
            if kind in ("ident", "hash", "string", "char", "number"):
                # Walk over a dotted chain a.b.c / #cls<T> handled
                # by the '>' case below.
                if i >= 2 and toks[i - 1][1] == "." and \
                        toks[i - 2][0] in ("ident", "hash"):
                    i -= 2
                    continue
                if i >= 1 and toks[i - 1][1] == "new":
                    return i - 1
                return i
            if text == ">":
                depth = 0
                while i >= 0:
                    if toks[i][1] == ">":
                        depth += 1
                    elif toks[i][1] == "<":
                        depth -= 1
                        if depth == 0:
                            break
                    i -= 1
                i -= 1
                continue
            if text == "}":
                open_idx = self._match_backward(toks, i)
                if open_idx < 0:
                    return None
                i = open_idx - 1
                continue
            return i + 1 if i + 1 < dot_idx else None
        return 0

    def _record_call(self, leaf, recv, name, argc, argtypes, toks,
                     start, dot_idx, bare=False):
        self.counts["call_total"] += 1
        if bare:
            self.counts["call_bare"] += 1
        if recv is None or recv.startswith("unknown"):
            self.counts["call_receiver_unknown"] += 1
            shape = "bare" if bare else self._shape(toks, start,
                                                    dot_idx)
            self.unknown_receiver_shapes[shape] += 1
            self._note_example("call_receiver_unknown", leaf,
                               "%s.%s/%d" % (shape, name, argc))
            return
        if recv.startswith("peer:"):
            self.counts["call_receiver_peer"] += 1
            if self.peer_lookup_method(recv[5:], name, leaf) \
                    is not None:
                self.counts["call_peer_resolved"] += 1
            else:
                self.counts["call_peer_not_found"] += 1
                self.unresolved_calls[recv + "." + name] += 1
                self._note_example("call_peer_not_found", leaf,
                                   "%s.%s/%d" % (recv, name, argc))
            return
        if recv in PRIMITIVES or recv.endswith("[]"):
            self.counts["call_receiver_primitive_or_array"] += 1
            self._note_example("call_receiver_prim", leaf,
                               "%s.%s" % (recv, name))
            return
        cands = self.lookup_methods(recv, name)
        if not cands:
            self.counts["call_not_found"] += 1
            self.unresolved_calls[recv + "." + name] += 1
            self._note_example("call_not_found", leaf,
                               "%s.%s/%d" % (recv, name, argc))
            return
        chosen = self._choose_method(recv, name, argc, argtypes)
        if chosen is None:
            self.counts["call_arity_mismatch"] += 1
            self.unresolved_calls[recv + "." + name + " (arity)"] += 1
            self._note_example("call_arity", leaf,
                               "%s.%s/%d" % (recv, name, argc))
            return
        self.counts["call_resolved"] += 1
        if self._last_ambiguous:
            self.counts["call_ambiguous_overload"] += 1
            self._note_example("call_ambiguous", leaf,
                               "%s.%s/%d" % (recv, name, argc))

    def _record_field(self, leaf, recv, name):
        self.counts["field_total"] += 1
        if recv is None or recv.startswith("unknown"):
            self.counts["field_receiver_unknown"] += 1
            self.unknown_receiver_shapes[
                "field:" + (recv or "none")] += 1
            return
        if recv.startswith("peer:"):
            self.counts["field_receiver_peer"] += 1
            if self.peer_lookup_field(recv[5:], name, leaf) \
                    is not None:
                self.counts["field_peer_resolved"] += 1
            else:
                self.counts["field_peer_not_found"] += 1
                self.unresolved_calls[recv + "." + name +
                                      " (field)"] += 1
            return
        if name == "length" and recv.endswith("[]"):
            self.counts["field_resolved"] += 1
            return
        if recv in PRIMITIVES or recv.endswith("[]"):
            self.counts["field_receiver_primitive_or_array"] += 1
            return
        if self.lookup_field(recv, name):
            self.counts["field_resolved"] += 1
        else:
            # Inner-class access Outer.Inner reads as a field here.
            if (recv + "$" + name) in self.index:
                self.counts["field_inner_class"] += 1
            else:
                self.counts["field_not_found"] += 1
                self.unresolved_calls[recv + "." + name +
                                      " (field)"] += 1
                self._note_example("field_not_found", leaf,
                                   "%s.%s" % (recv, name))

    def _shape(self, toks, start, dot_idx):
        if start is None or start >= dot_idx:
            return "empty"
        first = toks[start][1]
        if first == "new":
            return "new-expr"
        if first == "(":
            return "paren/cast"
        if toks[start][0] == "hash":
            return first
        if toks[dot_idx - 1][1] == ")":
            return "call-chain"
        if toks[dot_idx - 1][1] == "]":
            return "index"
        if toks[start][0] == "ident":
            return "ident:" + ("upper" if first[:1].isupper()
                               else "lower")
        return toks[start][0]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--stdlib-t", default="stdlib-t")
    ap.add_argument("--android-jar",
                    default=str(pathlib.Path.home() /
                                "workspace/aster-tiecode-plugin/"
                                "tools/android.jar"))
    ap.add_argument("--deps", default="依赖库")
    ap.add_argument("--json", default="")
    args = ap.parse_args()

    index, index_stats = load_index(args.android_jar, args.deps)
    resolver = Resolver(index)
    leaves, proxy_map, t_classes, scan_stats = scan_library(
        args.stdlib_t)
    analyzer = Analyzer(index, resolver, proxy_map, t_classes)
    leaf_outcomes = collections.Counter()
    for leaf in leaves:
        before = dict(analyzer.counts)
        analyzer.analyze(leaf)
        bad = sum(analyzer.counts[k] - before.get(k, 0) for k in
                  ("type_unresolved", "type_conflict",
                   "call_not_found", "call_arity_mismatch",
                   "call_receiver_unknown", "field_not_found",
                   "field_receiver_unknown", "ctor_arity_mismatch",
                   "call_peer_not_found", "field_peer_not_found",
                   "ctor_not_found"))
        leaf_outcomes["leaf_clean" if bad == 0 else
                      "leaf_with_unresolved"] += 1
        leaf_outcomes["leaf_" + leaf.kind +
                      ("_clean" if bad == 0 else "_unresolved")] += 1

    c = analyzer.counts
    report = {
        "index": dict(index_stats),
        "scan": dict(scan_stats),
        "counts": dict(c),
        "leaf_outcomes": dict(leaf_outcomes),
        "unresolved_types_top": analyzer.unresolved_types.most_common(40),
        "conflict_types": analyzer.conflict_types.most_common(40),
        "unresolved_members_top":
            analyzer.unresolved_calls.most_common(40),
        "unknown_receiver_shapes":
            analyzer.unknown_receiver_shapes.most_common(),
        "examples": {k: v for k, v in analyzer.examples.items()},
    }
    if args.json:
        pathlib.Path(args.json).write_text(
            json.dumps(report, ensure_ascii=False, indent=1),
            encoding="utf-8")

    def pct(a, b):
        return "%.1f%%" % (100.0 * a / b) if b else "-"

    print("== P7a coverage probe ==")
    print("index: android.jar %d classes, dependencies %d files / "
          "%d new classes, total %d (duplicates %d, bad %d)"
          % (index_stats["android_jar_classes"],
             index_stats["dependency_files"],
             index_stats["dependency_classes"],
             index_stats["total_classes"],
             index_stats["duplicate_classes"],
             index_stats["bad_class_files"]))
    print("scan: %d files, leaves %d (block %d + line %d), "
          "@导入Java %d (wildcard %d), @指代类 %d"
          % (scan_stats["files"], scan_stats["leaves_total"],
             scan_stats["leaves_block"], scan_stats["leaves_line"],
             scan_stats["ann_导入Java"],
             scan_stats["ann_导入Java_wildcard"],
             scan_stats["ann_指代类"]))
    print("leaves clean (no unresolved name/member/receiver): "
          "%d/%d (%s); block %d/%d, line %d/%d"
          % (leaf_outcomes["leaf_clean"], scan_stats["leaves_total"],
             pct(leaf_outcomes["leaf_clean"],
                 scan_stats["leaves_total"]),
             leaf_outcomes["leaf_block_clean"],
             scan_stats["leaves_block"],
             leaf_outcomes["leaf_line_clean"],
             scan_stats["leaves_line"]))
    print("type names: %d total, resolved %d (%s), peer %d, "
          "nested-defined %d, conflict %d, unresolved %d "
          "(file-scope imports would fix %d), primitive %d, "
          "type-param %d"
          % (c["type_total"], c["type_resolved"],
             pct(c["type_resolved"], c["type_total"]),
             c["type_peer"], c["type_nested"], c["type_conflict"],
             c["type_unresolved"],
             c["type_unresolved_file_scope_would_fix"],
             c["type_primitive"], c["type_type-param"]))
    print("calls: %d total (bare %d), resolved %d (%s), "
          "ambiguous-overload %d, not-found %d, arity-mismatch %d, "
          "receiver-unknown %d, receiver-peer %d, "
          "receiver-primitive/array %d"
          % (c["call_total"], c["call_bare"], c["call_resolved"],
             pct(c["call_resolved"], c["call_total"]),
             c["call_ambiguous_overload"], c["call_not_found"],
             c["call_arity_mismatch"], c["call_receiver_unknown"],
             c["call_receiver_peer"],
             c["call_receiver_primitive_or_array"]))
    print("peer calls: %d resolved / %d not-found; peer fields: "
          "%d resolved / %d not-found"
          % (c["call_peer_resolved"], c["call_peer_not_found"],
             c["field_peer_resolved"], c["field_peer_not_found"]))
    print("fields: %d total, resolved %d (%s), inner-class %d, "
          "not-found %d, receiver-unknown %d, receiver-peer %d"
          % (c["field_total"], c["field_resolved"],
             pct(c["field_resolved"], c["field_total"]),
             c["field_inner_class"], c["field_not_found"],
             c["field_receiver_unknown"], c["field_receiver_peer"]))
    print("ctors: %d total, resolved %d (%s), ambiguous %d, "
          "arity-mismatch %d, not-found %d, type-unresolved %d, "
          "type-conflict %d"
          % (c["ctor_total"], c["ctor_resolved"],
             pct(c["ctor_resolved"], c["ctor_total"]),
             c["ctor_ambiguous"], c["ctor_arity_mismatch"],
             c["ctor_not_found"], c["ctor_type_unresolved"],
             c["ctor_type_conflict"]))
    print("hash refs: %d total, #this %d, #param %d, #field %d, "
          "#cls %d, #ncls %d, #mem %d, #expr %d, #get %d, #set %d, "
          "#sys %d, #t-local %d, #member %d, other %d"
          % (c["hash_total"], c["hash_this"], c["hash_param"],
             c["hash_field"], c["hash_cls"], c["hash_ncls"],
             c["hash_mem"], c["hash_expr"], c["hash_get"],
             c["hash_set"], c["hash_sys"], c["hash_t_local"],
             c["hash_member"], c["hash_other"]))
    print("unknown-receiver shapes: %s"
          % ", ".join("%s=%d" % kv for kv in
                      analyzer.unknown_receiver_shapes.most_common()))
    print("unresolved types (top 25): %s"
          % ", ".join("%s=%d" % kv for kv in
                      analyzer.unresolved_types.most_common(25)))
    print("conflict types: %s"
          % (", ".join("%s=%d" % kv for kv in
                       analyzer.conflict_types.most_common(25))
             or "none"))
    print("unresolved members (top 25): %s"
          % ", ".join("%s=%d" % kv for kv in
                      analyzer.unresolved_calls.most_common(25)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
