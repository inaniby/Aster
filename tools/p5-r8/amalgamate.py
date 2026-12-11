#!/usr/bin/env python3
# Amalgamate the .ast runtime (common + r1..r8) into one source.
# R8 splice rule (see src/runtime/README.md): single-source merge.
# .ast has no private symbols and two separately compiled objects
# collide on __aster_string_<n> under GNU ld (custom relocations are
# not GNU-ld consumable), so the runtime is concatenated with
# duplicate extern/const declarations stripped and compiled once.
# Usage: amalgamate.py <repo-root> <out.ast> [extra.ast ...]
import os, re, sys
root, out = sys.argv[1], sys.argv[2]
names = ["td_runtime_common.ast"] + [f"td_runtime_r{i}.ast" for i in range(1, 9)]
paths = [os.path.join(root, "src/runtime", n) for n in names] + sys.argv[3:]
sources = [open(p).read() for p in paths]
defined_fn, defined_let = set(), set()
for src in sources:
    defined_fn |= set(re.findall(r"^fn (\w+)", src, re.M))
    defined_let |= set(re.findall(r"^(?:tls )?let (\w+)", src, re.M))
parts, seen_fn, seen_let, seen_const = [], set(), set(), set()
for src in sources:
    kept = []
    for line in src.splitlines():
        m = re.match(r"^extern fn (\w+)", line)
        if m:
            if m.group(1) in seen_fn or m.group(1) in defined_fn:
                continue
            seen_fn.add(m.group(1)); kept.append(line); continue
        m = re.match(r"^extern let (\w+)", line)
        if m:
            if m.group(1) in seen_let or m.group(1) in defined_let:
                continue
            seen_let.add(m.group(1)); kept.append(line); continue
        m = re.match(r"^const (\w+)", line)
        if m:
            if m.group(1) in seen_const:
                continue
            seen_const.add(m.group(1)); kept.append(line); continue
        kept.append(line)
    parts.append("\n".join(kept))
open(out, "w").write("\n".join(parts) + "\n")
print(f"amalgamated {len(paths)} files -> {out}")
