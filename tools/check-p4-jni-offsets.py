#!/usr/bin/env python3
# P4 bootstrap JNI offset check: the .ast bootstrap in src/aster.cpp
# calls JNIEnv functions through hardcoded byte offsets
# (p4_fn(env, OFF), OFF = JNINativeInterface index * 8). A wrong
# offset compiles fine and crashes on device (fourth round:
# NewStringUTF used 1320 = GetStringChars index 165 instead of
# 1336 = index 167, SIGSEGV in p4_show_text).
#
# This check asserts three things agree:
#   1. the offset table in the C++ comment above the bootstrap,
#   2. every p4_fn(env, OFF) call in src/aster.cpp,
#   3. the JNINativeInterface indices from NDK jni.h (embedded
#      below; recounted from a real jni.h when one is found via
#      $ASTER_JNI_H or the workspace NDK fallback).
# Usage: python3 tools/check-p4-jni-offsets.py [path-to-aster.cpp]
import os
import re
import sys
from collections import Counter

# JNINativeInterface indices, counted from NDK jni.h
# (toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/jni.h,
# struct JNINativeInterface, 233 entries) on 2026-12-11.
JNI_INDEX = {
    "FindClass": 6,
    "IsAssignableFrom": 11,
    "ExceptionOccurred": 15,
    "ExceptionClear": 17,
    "NewGlobalRef": 21,
    "DeleteGlobalRef": 22,
    "DeleteLocalRef": 23,
    "IsSameObject": 24,
    "NewLocalRef": 25,
    "NewObjectA": 30,
    "GetObjectClass": 31,
    "IsInstanceOf": 32,
    "GetMethodID": 33,
    "CallObjectMethodA": 36,
    "CallBooleanMethodA": 39,
    "CallByteMethodA": 42,
    "CallCharMethodA": 45,
    "CallShortMethodA": 48,
    "CallIntMethodA": 51,
    "CallLongMethodA": 54,
    "CallFloatMethodA": 57,
    "CallDoubleMethodA": 60,
    "CallVoidMethodA": 63,
    "GetStaticMethodID": 113,
    "CallStaticObjectMethodA": 116,
    "CallStaticBooleanMethodA": 119,
    "CallStaticByteMethodA": 122,
    "CallStaticCharMethodA": 125,
    "CallStaticShortMethodA": 128,
    "CallStaticIntMethodA": 131,
    "CallStaticLongMethodA": 134,
    "CallStaticFloatMethodA": 137,
    "CallStaticDoubleMethodA": 140,
    "CallStaticVoidMethodA": 143,
    "GetFieldID": 94,
    "GetObjectField": 95,
    "GetBooleanField": 96,
    "GetIntField": 100,
    "GetLongField": 101,
    "SetObjectField": 104,
    "SetBooleanField": 105,
    "SetIntField": 109,
    "SetLongField": 110,
    "RegisterNatives": 215,
    "MonitorEnter": 217,
    "MonitorExit": 218,
    "GetJavaVM": 219,
    "GetStaticFieldID": 144,
    "GetStaticObjectField": 145,
    "GetStaticIntField": 150,
    "GetStringChars": 165,
    "ReleaseStringChars": 166,
    "NewStringUTF": 167,
    "GetStringUTFLength": 168,
    "GetStringUTFChars": 169,
    "ReleaseStringUTFChars": 170,
    "GetArrayLength": 171,
    "NewObjectArray": 172,
    "GetObjectArrayElement": 173,
    "SetObjectArrayElement": 174,
    "GetIntArrayElements": 187,
    "ReleaseIntArrayElements": 195,
    # Primitive-array crossing family bases (drawer-blur6):
    # kind Z=0..D=7 adds to each base index.
    "NewBooleanArray": 175,
    "NewDoubleArray": 182,
    "GetBooleanArrayRegion": 199,
    "GetDoubleArrayRegion": 206,
    "SetBooleanArrayRegion": 207,
    "SetDoubleArrayRegion": 214,
    "ExceptionCheck": 228,
}
# Functions the bootstrap is expected to call.
EXPECTED = {
    "FindClass", "IsAssignableFrom", "ExceptionOccurred",
    "IsInstanceOf",
    "ExceptionClear",
    "NewGlobalRef", "DeleteGlobalRef", "DeleteLocalRef",
    "IsSameObject", "NewLocalRef",
    "NewObjectA",
    "GetObjectClass", "GetMethodID", "CallObjectMethodA",
    "CallBooleanMethodA", "CallByteMethodA", "CallCharMethodA",
    "CallShortMethodA", "CallIntMethodA", "CallLongMethodA",
    "CallFloatMethodA", "CallDoubleMethodA", "CallVoidMethodA",
    "GetStaticMethodID", "CallStaticObjectMethodA",
    "CallStaticBooleanMethodA", "CallStaticByteMethodA",
    "CallStaticCharMethodA", "CallStaticShortMethodA",
    "CallStaticIntMethodA", "CallStaticLongMethodA",
    "CallStaticFloatMethodA", "CallStaticDoubleMethodA",
    "CallStaticVoidMethodA",
    "GetFieldID", "GetObjectField", "GetBooleanField",
    "GetIntField", "GetLongField", "SetObjectField",
    "SetBooleanField",
    "SetIntField", "SetLongField", "NewStringUTF",
    "GetStringUTFLength",
    "GetStringUTFChars", "ReleaseStringUTFChars",
    "GetArrayLength", "NewObjectArray",
    "GetObjectArrayElement", "SetObjectArrayElement",
    "GetIntArrayElements", "ReleaseIntArrayElements",
    "NewBooleanArray", "NewDoubleArray",
    "GetBooleanArrayRegion", "GetDoubleArrayRegion",
    "SetBooleanArrayRegion", "SetDoubleArrayRegion",
    "RegisterNatives", "ExceptionCheck", "MonitorEnter",
    "MonitorExit", "GetJavaVM", "GetStaticFieldID",
    "GetStaticObjectField", "GetStaticIntField",
}

failures = []


def fail(msg):
    failures.append(msg)
    print("FAIL " + msg)


def recount_jni_h():
    """Recount indices from a real jni.h if one is available."""
    candidates = []
    env = os.environ.get("ASTER_JNI_H")
    if env:
        candidates.append(env)
    home = os.path.expanduser("~")
    candidates.append(os.path.join(
        home, "workspace/aster-tiecode-plugin/tools/ndk/toolchains/"
              "llvm/prebuilt/linux-x86_64/sysroot/usr/include/jni.h"))
    for path in candidates:
        if not os.path.isfile(path):
            continue
        lines = open(path).read().splitlines()
        start = None
        for i, line in enumerate(lines):
            if line.strip() == "struct JNINativeInterface {":
                start = i
                break
        if start is None:
            fail("jni.h at %s: JNINativeInterface struct not found" % path)
            return
        end = None
        for i in range(start + 1, len(lines)):
            if lines[i].strip() == "};":
                end = i
                break
        body = "\n".join(lines[start + 1:end])
        body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
        body = re.sub(r"#.*", "", body)
        entries = []
        for chunk in body.split(";"):
            chunk = " ".join(chunk.split())
            if not chunk:
                continue
            m = re.search(r"\(\*(\w+)\)", chunk)
            if m:
                entries.append(m.group(1))
                continue
            m = re.search(r"void\s*\*\s*(\w+)", chunk)
            entries.append(m.group(1) if m else "??" + chunk[:40])
        for name, index in sorted(JNI_INDEX.items()):
            if index >= len(entries) or entries[index] != name:
                got = entries[index] if index < len(entries) else "<none>"
                fail("jni.h recount: %s embedded index %d but jni.h "
                     "entry %d is %s (%s)" % (name, index, index, got, path))
        print("jni.h recount ok: %d entries from %s"
              % (len(entries), path))
        return
    print("jni.h recount skipped: no jni.h found "
          "(set ASTER_JNI_H to enable)")


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        root, "src/aster.cpp")
    src = open(path).read()

    recount_jni_h()

    # 1. Comment table above the bootstrap.
    table = {}
    for m in re.finditer(
            r"//\s+(\w+)\s+index\s+(\d+)\s+offset\s+(\d+)", src):
        name, index, offset = m.group(1), int(m.group(2)), int(m.group(3))
        table[name] = (index, offset)
    if set(table) != EXPECTED:
        fail("bootstrap JNI comment table names %s != expected %s"
             % (sorted(table), sorted(EXPECTED)))
    for name, (index, offset) in sorted(table.items()):
        want = JNI_INDEX.get(name)
        if want is None:
            fail("bootstrap JNI table: %s not in jni.h index table" % name)
        elif index != want or offset != want * 8:
            fail("bootstrap JNI table: %s index %d offset %d, jni.h "
                 "index is %d (offset %d)"
                 % (name, index, offset, want, want * 8))

    # 2. Every p4_fn(env, OFF) call site.
    calls = [int(m.group(1))
             for m in re.finditer(r"p4_fn\(env,\s*(\d+)\)", src)]
    # P7b leaf/self-test glue selects Call*MethodA offsets from
    # generated tables (descriptor -> instance/static offset) and
    # emits p4_fn(env, <off>) through std::to_string, so the table
    # literals are call sites too.
    for m in re.finditer(r'ci = \{"\w+", (\d+), (\d+)\}', src):
        calls += [int(m.group(1)), int(m.group(2))]
    for m in re.finditer(r'ci\{"void", (\d+), (\d+)\}', src):
        calls += [int(m.group(1)), int(m.group(2))]
    for m in re.finditer(r"\b(?:inst|stat) = (\d+)", src):
        calls.append(int(m.group(1)))
    # Primitive-array crossing (drawer-blur6) selects the
    # family member arithmetically: p4_fn(env, (BASE + kind)
    # * 8) with kind Z=0..D=7. The base and base+7 offsets
    # are the call sites; both must be table entries (the
    # jni.h recount above pins every family index between).
    for m in re.finditer(
            r"p4_fn\(env, \((\d+) \+ kind\) \* 8\)", src):
        base = int(m.group(1))
        calls += [base * 8, (base + 7) * 8]
    # P7a peer glue calls the same offsets from many generated
    # sites: every call offset must be in the table, and every
    # table entry must be used at least once (not an exact
    # multiset any more).
    # GetJavaVM is called through p4_fn since the P7e device fix:
    # p4_capture_activity captures the JavaVM on the 安卓窗口
    # carrier too (no ANativeActivity struct to read it from) so
    # a deferred show can AttachCurrentThread.
    want_offsets = {JNI_INDEX[name] * 8 for name in EXPECTED}
    got_offsets = set(calls)
    by_offset = {v * 8: k for k, v in JNI_INDEX.items()}
    for off in sorted(got_offsets - want_offsets):
        fail("p4_fn offset %d is %s (index %d), not a bootstrap "
             "JNI function" % (off, by_offset.get(off, "?"), off // 8))
    for off in sorted(want_offsets - got_offsets):
        fail("p4_fn offset %d (%s, index %d) missing from bootstrap"
             % (off, by_offset.get(off, "?"), off // 8))

    if failures:
        print("check-p4-jni-offsets: %d failure(s)" % len(failures))
        return 1
    print("check-p4-jni-offsets: ok (%d bootstrap JNI offsets match "
          "jni.h indices)" % len(calls))
    return 0


if __name__ == "__main__":
    sys.exit(main())
