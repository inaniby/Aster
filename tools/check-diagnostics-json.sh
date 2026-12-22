#!/bin/sh
# --diagnostics-json check (build-t / build-t-apk / lower-t):
# one JSON line as the last stderr line,
# {"success":bool,"diagnostics":[{severity,level,message,file,
# line,column,endLine,endColumn,code,suggestion}]}, stdout and
# artifact bytes unchanged, text diagnostics unchanged without
# the flag. Probes: syntax error (TD-F-201 with
# file/line/column), type error (file/line/column of the user
# file), warning (TD-F-301 unresolved type, build still
# succeeds), clean success (empty diagnostics), lower-t syntax
# error, usage error, unclosed string, named-refusal
# suggestion. endLine/endColumn carry the real token/node span
# when the producer knows it (0 otherwise); suggestion is a
# fix hint string or null, never omitted. ASTER_OLD optionally
# names a pre-flag binary that must reject the flag;
# ASTER_OLD_DIAG optionally names a pre-span/suggestion binary
# whose syntax JSON must show endLine 0 and no suggestion
# field (old-fail/new-pass). ASTER_OLD_OPERAND optionally
# names a pre-missing-operand binary whose JSON for the
# line-end `+` example must fail the new criteria (error
# blamed on the following 结束 类 line, suggestion null).
# A missing operand after an operator reports just after the
# operator on its own line (表达式没有结束：「+」后缺少操作数);
# an unclosed bracket before 结束 reports at the end of the
# previous token, not on the 结束 line.
# Usage: sh tools/check-diagnostics-json.sh [aster-binary]
set -eu
BIN="${1:-build/aster}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
TMP=$(mktemp -d /tmp/check-diagnostics-json.XXXXXX)
trap 'rm -rf "$TMP"' EXIT
cd "$ROOT"
BIN=$(CDPATH= cd -- "$(dirname -- "$BIN")" && pwd)/$(basename -- "$BIN")

cat >"$TMP/syntax.t" <<'EOF'
类 启动类
    方法 启动方法()
        控制台.输出行([[你好]]
    结束 方法
结束 类
EOF
cat >"$TMP/type.t" <<'EOF'
类 启动类
    方法 启动方法()
        变量 数量 : 整数 = [[文本]]
        控制台.输出行(数量)
    结束 方法
结束 类
EOF
cat >"$TMP/warn.t" <<'EOF'
类 启动类
    方法 启动方法()
        变量 东西 : 不存在的类型
        控制台.输出行([[你好]])
    结束 方法
结束 类
EOF
cat >"$TMP/ok.t" <<'EOF'
类 启动类
    方法 启动方法()
        控制台.输出行([[你好]])
    结束 方法
结束 类
EOF

# $1=stderr file; prints the JSON document (last stderr line).
json_of() { tail -n 1 "$1"; }

# --- syntax error: TD-F-201, file/line/column on the user file ---
set +e
"$BIN" build-t --linux --diagnostics-json "$TMP/syntax.t" \
    -o "$TMP/syntax.out" >"$TMP/syntax.stdout" 2>"$TMP/syntax.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL syntax rc=$rc"; cat "$TMP/syntax.stderr"; exit 1; }
[ ! -s "$TMP/syntax.stdout" ] || { echo "FAIL syntax stdout not empty"; cat "$TMP/syntax.stdout"; exit 1; }
json_of "$TMP/syntax.stderr" >"$TMP/syntax.json"
python3 - "$TMP/syntax.json" "$TMP/syntax.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is False, doc
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
assert e["code"] == "TD-F-201", e
assert e["file"] == sys.argv[2], e
assert e["line"] == 3 and e["column"] > 0, e
assert e["message"], e
for k in ("level", "endLine", "endColumn", "suggestion"):
    assert k in e, e
# unclosed paren: position is the end of line 3 (where `)`
# belongs), not the 结束 line 4; span past its start
assert e["endLine"] == 3 and e["endColumn"] > e["column"], e
assert e["suggestion"] and "补上" in e["suggestion"], e
print("syntax ok:", e)
PYEOF
echo "PASS syntax error JSON (TD-F-201 file/line/column)"

# --- type error: user file attribution, line 3 ---
set +e
"$BIN" build-t --linux --diagnostics-json "$TMP/type.t" \
    -o "$TMP/type.out" >"$TMP/type.stdout" 2>"$TMP/type.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL type rc=$rc"; cat "$TMP/type.stderr"; exit 1; }
json_of "$TMP/type.stderr" >"$TMP/type.json"
python3 - "$TMP/type.json" "$TMP/type.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is False, doc
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
assert e["file"] == sys.argv[2], e
assert e["line"] == 3 and e["column"] > 0, e
assert "类型不匹配" in e["message"], e
assert e["suggestion"] and "整数" in e["suggestion"], e
print("type ok:", e)
PYEOF
echo "PASS type error JSON (user file/line/column)"

# --- warning: TD-F-301 unresolved type, build succeeds ---
"$BIN" build-t --linux --diagnostics-json "$TMP/warn.t" \
    -o "$TMP/warn.out" >"$TMP/warn.stdout" 2>"$TMP/warn.stderr"
json_of "$TMP/warn.stderr" >"$TMP/warn.json"
python3 - "$TMP/warn.json" "$TMP/warn.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is True, doc
warns = [d for d in doc["diagnostics"]
         if d["severity"] == "warning" and d["code"] == "TD-F-301"
         and d["file"] == sys.argv[2]]
assert warns, doc
assert warns[0]["line"] == 3 and warns[0]["column"] > 0, warns
assert warns[0]["suggestion"] and "拼写" in warns[0]["suggestion"], warns
assert all("suggestion" in d for d in doc["diagnostics"]), doc
print("warning ok:", warns[0])
PYEOF
echo "PASS warning JSON (TD-F-301, success=true)"

# --- cast-precedence warning TD-W-101 (2026-12-22 device73
# bounds): `a * b : 整数` converts only b (cast binds
# tighter than *), `(a * b) : 整数` and `a * (b : 整数)`
# stay silent. Old binary: no TD-W-101 anywhere (old FAIL).
cat >"$TMP/cast.t" <<'EOF'
类 启动类
    方法 启动方法()
        变量 密度 : 小数 = 2.625
        变量 左 : 整数 = 411
        变量 坏 : 整数 = 左 * 密度 : 整数
        变量 好一 : 整数 = (左 * 密度) : 整数
        变量 好二 : 整数 = 左 * (密度 : 整数)
        控制台.输出行(坏 + 好一 + 好二)
    结束 方法
结束 类
EOF
"$BIN" diagnose-t "$TMP/cast.t" >"$TMP/cast.diag" 2>&1
[ "$(grep -c 'TD-W-101' "$TMP/cast.diag")" = 1 ] || {
    echo "FAIL cast diagnose-t warning count"; cat "$TMP/cast.diag"; exit 1; }
grep -q "cast.t:5:" "$TMP/cast.diag" || {
    echo "FAIL cast warning line"; cat "$TMP/cast.diag"; exit 1; }
"$BIN" build-t --linux --diagnostics-json "$TMP/cast.t" \
    -o "$TMP/cast.out" >"$TMP/cast.stdout" 2>"$TMP/cast.stderr"
json_of "$TMP/cast.stderr" >"$TMP/cast.json"
python3 - "$TMP/cast.json" "$TMP/cast.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is True, doc
warns = [d for d in doc["diagnostics"]
         if d["severity"] == "warning" and d["code"] == "TD-W-101"]
assert len(warns) == 1, doc
assert warns[0]["file"] == sys.argv[2], warns
assert warns[0]["line"] == 5 and warns[0]["column"] > 0, warns
print("cast warning ok:", warns[0])
PYEOF
# text form without the flag carries the same warning
"$BIN" build-t --linux "$TMP/cast.t" -o "$TMP/cast2.out" \
    >"$TMP/cast2.stdout" 2>"$TMP/cast2.stderr"
grep -q "aster: warning: TD-W-101" "$TMP/cast2.stderr" || {
    echo "FAIL cast text warning"; cat "$TMP/cast2.stderr"; exit 1; }
echo "PASS cast-precedence warning (TD-W-101, parens silent)"

# --- clean success: empty diagnostics, artifact byte-identical ---
# (empty entry, no library: a --linux build always carries the
# library's own TD-F-301 变体型 warnings, asserted below.)
cat >"$TMP/empty.t" <<'EOF'
类 启动类
    方法 启动方法()
    结束 方法
结束 类
EOF
"$BIN" build-t --diagnostics-json "$TMP/empty.t" \
    -o "$TMP/ok-json.out" >"$TMP/ok.stdout" 2>"$TMP/ok.stderr"
json_of "$TMP/ok.stderr" >"$TMP/ok.json"
python3 - "$TMP/ok.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc == {"success": True, "diagnostics": []}, doc
print("clean ok:", doc)
PYEOF
"$BIN" build-t "$TMP/empty.t" -o "$TMP/ok-text.out" \
    >"$TMP/ok-text.stdout" 2>"$TMP/ok-text.stderr"
cmp "$TMP/ok-json.out" "$TMP/ok-text.out" || {
    echo "FAIL artifact bytes changed by --diagnostics-json"; exit 1; }
echo "PASS clean success JSON (empty diagnostics, artifact identical)"
"$BIN" build-t --linux --diagnostics-json "$TMP/ok.t" \
    -o "$TMP/ok-linux.out" >"$TMP/ok-linux.stdout" 2>"$TMP/ok-linux.stderr"
json_of "$TMP/ok-linux.stderr" >"$TMP/ok-linux.json"
python3 - "$TMP/ok-linux.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is True, doc
assert all(d["severity"] == "warning" for d in doc["diagnostics"]), doc
assert all("stdlib-t-linux" in d["file"] for d in doc["diagnostics"]), doc
print("linux hello warnings only from library:", len(doc["diagnostics"]))
PYEOF
echo "PASS --linux hello JSON (success, library warnings only)"

# --- text diagnostics unchanged without the flag ---
set +e
"$BIN" build-t --linux "$TMP/syntax.t" -o "$TMP/syntax-text.out" \
    >"$TMP/syntax-text.stdout" 2>"$TMP/syntax-text.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL syntax text rc=$rc"; exit 1; }
grep -q 'aster: error:' "$TMP/syntax-text.stderr" || {
    echo "FAIL text diagnostic shape changed"; cat "$TMP/syntax-text.stderr"; exit 1; }
if grep -q '"success"' "$TMP/syntax-text.stderr"; then
    echo "FAIL JSON leaked into text mode"; exit 1
fi
echo "PASS text diagnostics unchanged without flag"

# --- lower-t syntax error ---
set +e
"$BIN" lower-t --diagnostics-json "$TMP/syntax.t" \
    >"$TMP/lower.stdout" 2>"$TMP/lower.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL lower-t rc=$rc"; cat "$TMP/lower.stderr"; exit 1; }
json_of "$TMP/lower.stderr" >"$TMP/lower.json"
python3 - "$TMP/lower.json" "$TMP/syntax.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is False, doc
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert errs and errs[0]["code"] == "TD-F-201", doc
assert errs[0]["file"] == sys.argv[2] and errs[0]["line"] == 3, errs
print("lower-t ok:", errs[0])
PYEOF
echo "PASS lower-t syntax error JSON"

# --- build-t-apk syntax error: same structured entry ---
set +e
"$BIN" build-t-apk --diagnostics-json --package com.example.diag \
    "$TMP/syntax.t" -o "$TMP/x.apk" \
    >"$TMP/apk.stdout" 2>"$TMP/apk.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL build-t-apk rc=$rc"; cat "$TMP/apk.stderr"; exit 1; }
json_of "$TMP/apk.stderr" >"$TMP/apk.json"
python3 - "$TMP/apk.json" "$TMP/syntax.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is False, doc
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert errs and errs[0]["code"] == "TD-F-201", doc
assert errs[0]["file"] == sys.argv[2] and errs[0]["line"] == 3, errs
print("build-t-apk ok:", errs[0])
PYEOF
echo "PASS build-t-apk syntax error JSON"

# --- usage error: exit 2, generic error entry ---
set +e
"$BIN" build-t --diagnostics-json --no-such-flag "$TMP/ok.t" \
    -o "$TMP/usage.out" >"$TMP/usage.stdout" 2>"$TMP/usage.stderr"
rc=$?
set -e
[ "$rc" = 2 ] || { echo "FAIL usage rc=$rc"; cat "$TMP/usage.stderr"; exit 1; }
json_of "$TMP/usage.stderr" >"$TMP/usage.json"
python3 - "$TMP/usage.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
assert doc["success"] is False, doc
assert any(d["severity"] == "error" for d in doc["diagnostics"]), doc
print("usage ok:", doc)
PYEOF
echo "PASS usage error JSON (exit 2)"

# --- unclosed string: lexer span + close-it suggestion ---
cat >"$TMP/unclosed.t" <<'EOF2'
类 启动类
    方法 启动方法()
        控制台.输出行("你好)
    结束 方法
结束 类
EOF2
set +e
"$BIN" build-t --linux --diagnostics-json "$TMP/unclosed.t" \
    -o "$TMP/unclosed.out" >"$TMP/unclosed.stdout" 2>"$TMP/unclosed.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL unclosed rc=$rc"; cat "$TMP/unclosed.stderr"; exit 1; }
json_of "$TMP/unclosed.stderr" >"$TMP/unclosed.json"
python3 - "$TMP/unclosed.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
assert e["code"] == "TD-F-201", e
assert e["endLine"] == e["line"] and e["endColumn"] == e["column"] + 1, e
assert e["suggestion"] and "补上" in e["suggestion"], e
print("unclosed ok:", e)
PYEOF
echo "PASS unclosed string JSON (span + suggestion)"

# --- named refusal: @外部函数 on the static shape ---
cat >"$TMP/extstatic.t" <<'EOF2'
类 探针
    @静态
    @外部函数([[strlen]], [[libc.so]])
    方法 长度(内容: 文本): 长整数
    结束 方法
结束 类
类 启动类
    方法 启动方法()
        控制台.输出行(探针.长度([[abc]]))
    结束 方法
结束 类
EOF2
set +e
"$BIN" build-t --linux-static --diagnostics-json "$TMP/extstatic.t" \
    -o "$TMP/extstatic.out" >"$TMP/extstatic.stdout" 2>"$TMP/extstatic.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL extstatic rc=$rc"; cat "$TMP/extstatic.stderr"; exit 1; }
json_of "$TMP/extstatic.stderr" >"$TMP/extstatic.json"
python3 - "$TMP/extstatic.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
assert "动态链接器" in e["message"], e
assert e["suggestion"] and "--linux" in e["suggestion"], e
print("extstatic ok:", e)
PYEOF
echo "PASS named-refusal JSON (suggestion names the alternative)"

# --- missing operand after line-end operator: true position ---
# The reported case: `= [[Blue]] +` then a comment line then
# 结束 类. The old parse swallowed 结束 as the operand name
# and blamed 类 on line 4 with suggestion null; the error
# belongs just after the `+` on line 2 (column 32, the `+`
# itself is column 31).
cat >"$TMP/operand.t" <<'EOF2'
类 启动类
    变量 蓝色主题 : 主题资源 = [[Blue]] +
    // 注释
结束 类
EOF2
set +e
"$BIN" build-t --linux --diagnostics-json "$TMP/operand.t" \
    -o "$TMP/operand.out" >"$TMP/operand.stdout" 2>"$TMP/operand.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL operand rc=$rc"; cat "$TMP/operand.stderr"; exit 1; }
json_of "$TMP/operand.stderr" >"$TMP/operand.json"
python3 - "$TMP/operand.json" "$TMP/operand.t" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
assert e["code"] == "TD-F-201", e
assert e["file"] == sys.argv[2], e
assert e["line"] == 2 and e["column"] == 32, e
assert e["endLine"] == 2 and e["endColumn"] == 33, e
assert "缺少操作数" in e["message"] and "+" in e["message"], e
assert e["suggestion"] and "删除" in e["suggestion"], e
print("operand ok:", e)
PYEOF
echo "PASS missing operand JSON (line 2 after +, suggestion)"
# text diagnostic carries the same message
set +e
"$BIN" build-t --linux "$TMP/operand.t" -o "$TMP/operand-text.out" \
    >"$TMP/operand-text.stdout" 2>"$TMP/operand-text.stderr"
rc=$?
set -e
[ "$rc" = 1 ] || { echo "FAIL operand text rc=$rc"; exit 1; }
grep -q '表达式没有结束：「+」后缺少操作数' "$TMP/operand-text.stderr" || {
    echo "FAIL operand text message"; cat "$TMP/operand-text.stderr"; exit 1; }
echo "PASS missing operand text diagnostic (same message)"

# --- missing-operand family + legal cross-line expressions ---
python3 - "$BIN" "$TMP" <<'PYEOF'
import json, subprocess, sys
BIN, TMP = sys.argv[1], sys.argv[2]
def run(name, src):
    path = f"{TMP}/{name}.t"
    open(path, "w").write(src)
    r = subprocess.run([BIN, "build-t", "--linux",
                        "--diagnostics-json", path,
                        "-o", f"{TMP}/{name}.out"],
                       capture_output=True, text=True)
    doc = json.loads(r.stderr.strip().splitlines()[-1])
    errs = [d for d in doc["diagnostics"]
            if d["severity"] == "error"]
    return r.returncode, errs
def body(inner):
    return ("类 启动类\n    方法 启动方法()\n" + inner +
            "\n    结束 方法\n结束 类\n")
# every binary operator family, then 结束 方法: error on the
# operator line (3), naming the operator, with a suggestion
for i, op in enumerate(["+", "-", "*", "/", "%", "==", "!=",
                        "<", ">", "<=", ">=", "&&", "||",
                        "&", "|", "^", "且", "或", "?"]):
    rc, errs = run(f"op{i}", body(
        f"        变量 x : 整数 = 1 {op}"))
    assert rc == 1 and len(errs) == 1, (op, rc, errs)
    e = errs[0]
    assert e["line"] == 3 and "缺少操作数" in e["message"], (op, e)
    assert op in e["message"] and e["suggestion"], (op, e)
# assign / unary / cast / comma / dot / else / next-decl / EOF
cases = [
    ("assign", body("        变量 x : 整数 ="), 3, "缺少操作数"),
    ("unary", body("        变量 x : 整数 = -"), 3, "缺少操作数"),
    ("cast", body("        变量 x : 整数 = a :"), 3, "缺少类型名"),
    ("comma", body("        控制台.输出行(1,"), 3, "缺少参数"),
    ("dot", body("        控制台."), 3, "期望成员名"),
    ("nextdecl", body("        变量 x : 整数 = 1 +\n"
                      "        变量 y : 整数 = 2"),
     3, "缺少操作数"),
    ("eofop", "类 启动类\n    变量 x : 整数 = 1 +",
     2, "缺少操作数"),
    ("unclosed", body("        控制台.输出行([[a]]"),
     3, "期望)"),
]
for name, src, line, needle in cases:
    rc, errs = run(name, src)
    assert rc == 1 and len(errs) == 1, (name, rc, errs)
    e = errs[0]
    assert e["line"] == line and needle in e["message"], (name, e)
    assert e["suggestion"], (name, e)
# 否则 must not be swallowed as the operand (was silently OK)
rc, errs = run("elseop",
    "类 启动类\n    方法 启动方法()\n"
    "        如果 真 则\n"
    "            变量 x : 整数 = 1 +\n"
    "        否则\n"
    "            控制台.输出行([[a]])\n"
    "        结束 如果\n    结束 方法\n结束 类\n")
assert rc == 1 and errs and errs[0]["line"] == 4, (rc, errs)
assert "缺少操作数" in errs[0]["message"], errs
# legal cross-line: operand on the next line, comment between,
# and operator leading the next line all still build
for name, src in [
    ("crossline", body(
        "        变量 x : 文本 = [[a]] +\n"
        "        // 注释\n"
        "            [[b]]\n"
        "        控制台.输出行(x)")),
    ("crossline2", body(
        "        变量 x : 文本 = [[a]]\n"
        "            + [[b]]\n"
        "        控制台.输出行(x)")),
    ("kwparam",
     "类 启动类\n"
     "    方法 取值(方法: 长整数): 长整数\n"
     "        返回 方法 + 1\n"
     "    结束 方法\n"
     "    方法 启动方法()\n"
     "        控制台.输出行(取值(1))\n"
     "    结束 方法\n结束 类\n"),
]:
    rc, errs = run(name, src)
    assert rc == 0 and not errs, (name, rc, errs)
print("missing-operand family ok")
PYEOF
echo "PASS missing-operand family (ops/assign/unary/cast/comma/dot/else/EOF, cross-line legal)"

# --- old-fail leg: pre-fix binary blames 结束 类, no suggestion ---
if [ -n "${ASTER_OLD_OPERAND:-}" ]; then
    set +e
    "$ASTER_OLD_OPERAND" build-t --linux --diagnostics-json \
        "$TMP/operand.t" -o "$TMP/oldoperand.out" \
        >"$TMP/oldoperand.stdout" 2>"$TMP/oldoperand.stderr"
    rc=$?
    set -e
    [ "$rc" = 1 ] || { echo "FAIL old-operand rc=$rc"; cat "$TMP/oldoperand.stderr"; exit 1; }
    json_of "$TMP/oldoperand.stderr" >"$TMP/oldoperand.json"
    python3 - "$TMP/oldoperand.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
# old shape fails every new criterion: line 4 (the 类 of
# 结束 类), no 缺少操作数, suggestion null
assert e["line"] == 4, e
assert "缺少操作数" not in e["message"], e
assert e["suggestion"] is None, e
print("old-operand ok (blames 结束 类, no suggestion):", e)
PYEOF
    echo "PASS old binary fails missing-operand criteria (old-fail/new-pass)"
fi

# --- old-fail leg: pre-span/suggestion binary ---
if [ -n "${ASTER_OLD_DIAG:-}" ]; then
    set +e
    "$ASTER_OLD_DIAG" build-t --linux --diagnostics-json "$TMP/syntax.t" \
        -o "$TMP/olddiag.out" >"$TMP/olddiag.stdout" 2>"$TMP/olddiag.stderr"
    rc=$?
    set -e
    [ "$rc" = 1 ] || { echo "FAIL old-diag rc=$rc"; cat "$TMP/olddiag.stderr"; exit 1; }
    json_of "$TMP/olddiag.stderr" >"$TMP/olddiag.json"
    python3 - "$TMP/olddiag.json" <<'PYEOF'
import json, sys
doc = json.load(open(sys.argv[1]))
errs = [d for d in doc["diagnostics"] if d["severity"] == "error"]
assert len(errs) == 1, doc
e = errs[0]
assert e["endLine"] == 0 and e["endColumn"] == 0, e
assert "suggestion" not in e, e
print("old-diag ok (no span, no suggestion):", e)
PYEOF
    echo "PASS old binary lacks span/suggestion (old-fail/new-pass)"
fi

# --- old-fail leg: pre-flag binary rejects the flag ---
if [ -n "${ASTER_OLD:-}" ]; then
    set +e
    "$ASTER_OLD" build-t --linux --diagnostics-json "$TMP/ok.t" \
        -o "$TMP/old.out" >"$TMP/old.stdout" 2>"$TMP/old.stderr"
    rc=$?
    set -e
    [ "$rc" != 0 ] || { echo "FAIL old binary accepted --diagnostics-json"; exit 1; }
    echo "PASS old binary rejects --diagnostics-json (old-fail/new-pass)"
fi

echo "PASS check-diagnostics-json all"
