#!/bin/sh
# Dev hot-patch push (2026-12-16): push a --patch-so-only .so
# into a --dev-hotpatch (debuggable) install's private files
# dir and restart the process, skipping APK packaging,
# signing and PackageManager install. The carrier's hpLoad
# picks files/hotpatch/lib<so>.so up on the next start; any
# load failure falls back to the packaged library, and
# --clear removes the patch, restoring the packaged library.
#
# usage: hotpatch-push.sh [--adb <adb>] [--clear] [--no-start]
#          <package> <so-name> [patch.so]
#   hotpatch-push.sh com.example.app tmpl patch.so
#   hotpatch-push.sh --clear com.example.app tmpl
set -eu
ADB=${ADB:-adb}
CLEAR=0
START=1
while [ $# -gt 0 ]; do
    case "$1" in
        --adb) ADB=$2; shift 2 ;;
        --clear) CLEAR=1; shift ;;
        --no-start) START=0; shift ;;
        --) shift; break ;;
        -*) echo "hotpatch-push: unknown option $1" >&2; exit 2 ;;
        *) break ;;
    esac
done
if [ $# -lt 2 ] || { [ "$CLEAR" -eq 0 ] && [ $# -lt 3 ]; }; then
    echo "usage: hotpatch-push.sh [--adb <adb>] [--clear] [--no-start] <package> <so-name> [patch.so]" >&2
    exit 2
fi
PKG=$1
SO=$2
PATCH=${3:-}
DEST="files/hotpatch/lib$SO.so"

if [ "$CLEAR" -eq 1 ]; then
    "$ADB" shell run-as "$PKG" rm -f "$DEST"
    echo "hotpatch: cleared $PKG $DEST (packaged library restored)"
else
    [ -f "$PATCH" ] || { echo "hotpatch-push: no such file $PATCH" >&2; exit 1; }
    TMP="/data/local/tmp/aster-hotpatch-$$.so"
    "$ADB" push "$PATCH" "$TMP" >/dev/null
    "$ADB" shell run-as "$PKG" mkdir -p files/hotpatch
    "$ADB" shell run-as "$PKG" cp "$TMP" "$DEST"
    "$ADB" shell rm -f "$TMP"
    echo "hotpatch: pushed $PATCH ($(stat -c%s "$PATCH") bytes) -> $PKG $DEST"
fi
"$ADB" shell am force-stop "$PKG"
if [ "$START" -eq 1 ]; then
    "$ADB" shell am start -n "$PKG/.TieDirectActivity" >/dev/null
    echo "hotpatch: restarted $PKG/.TieDirectActivity"
fi
