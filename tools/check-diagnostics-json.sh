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
# field (old-fail/new-pass).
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
assert e["line"] == 4 and e["column"] > 0, e
assert e["message"], e
for k in ("level", "endLine", "endColumn", "suggestion"):
    assert k in e, e
# real token span: 结束 on line 4, end past its start
assert e["endLine"] == 4 and e["endColumn"] > e["column"], e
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
assert "type mismatch" in e["message"], e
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
assert errs[0]["file"] == sys.argv[2] and errs[0]["line"] == 4, errs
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
assert errs[0]["file"] == sys.argv[2] and errs[0]["line"] == 4, errs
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
assert "dynamic linker" in e["message"], e
assert e["suggestion"] and "--linux" in e["suggestion"], e
print("extstatic ok:", e)
PYEOF
echo "PASS named-refusal JSON (suggestion names the alternative)"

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
