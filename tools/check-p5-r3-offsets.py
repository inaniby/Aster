#!/usr/bin/env python3
# P5 R3 JNI table-offset check (independent derivation, AGENTS.md rule:
# never align the checker to the emitter -- derive from the spec).
#
# Three sources must agree, index by index:
#   1. NDK jni.h  struct JNINativeInterface / JNIInvokeInterface
#      (recounted here from the real header; $ASTER_JNI_H or the
#      workspace NDK fallback). This is the ground truth.
#   2. src/runtime/td_runtime_r3.ast  `const TD_JNI_IDX_* / TD_JVM_IDX_*`
#   3. TieDirect C reference td_runtime.c enum (read-only; $TD_RUNTIME_C
#      or ~/workspace/projects/TieDirect/src/runtime/td_runtime.c),
#      when present.
#
# A wrong index compiles fine and crashes on device (P4 round 4:
# NewStringUTF 165/GetStringChars instead of 167). The check script
# feeds a mutated copy (167 -> 165) and requires this to FAIL.
#
# Usage: check-p5-r3-offsets.py [path-to-td_runtime_r3.ast]
import os
import re
import sys

# const name -> jni.h member name. The member names are the spec;
# the indices are NOT written here -- they are recounted from jni.h.
JNI_MEMBERS = {
    "TD_JNI_IDX_FIND_CLASS": "FindClass",
    "TD_JNI_IDX_EXCEPTION_OCCURRED": "ExceptionOccurred",
    "TD_JNI_IDX_EXCEPTION_DESCRIBE": "ExceptionDescribe",
    "TD_JNI_IDX_EXCEPTION_CLEAR": "ExceptionClear",
    "TD_JNI_IDX_NEW_GLOBAL_REF": "NewGlobalRef",
    "TD_JNI_IDX_DELETE_GLOBAL_REF": "DeleteGlobalRef",
    "TD_JNI_IDX_DELETE_LOCAL_REF": "DeleteLocalRef",
    "TD_JNI_IDX_IS_SAME_OBJECT": "IsSameObject",
    "TD_JNI_IDX_NEW_OBJECT": "NewObject",
    "TD_JNI_IDX_GET_OBJECT_CLASS": "GetObjectClass",
    "TD_JNI_IDX_GET_METHOD_ID": "GetMethodID",
    "TD_JNI_IDX_CALL_OBJECT_METHOD": "CallObjectMethod",
    "TD_JNI_IDX_CALL_BOOLEAN_METHOD": "CallBooleanMethod",
    "TD_JNI_IDX_CALL_INT_METHOD": "CallIntMethod",
    "TD_JNI_IDX_CALL_FLOAT_METHOD": "CallFloatMethod",
    "TD_JNI_IDX_CALL_VOID_METHOD": "CallVoidMethod",
    "TD_JNI_IDX_GET_FIELD_ID": "GetFieldID",
    "TD_JNI_IDX_GET_OBJECT_FIELD": "GetObjectField",
    "TD_JNI_IDX_GET_BOOLEAN_FIELD": "GetBooleanField",
    "TD_JNI_IDX_GET_BYTE_FIELD": "GetByteField",
    "TD_JNI_IDX_GET_CHAR_FIELD": "GetCharField",
    "TD_JNI_IDX_GET_SHORT_FIELD": "GetShortField",
    "TD_JNI_IDX_GET_INT_FIELD": "GetIntField",
    "TD_JNI_IDX_GET_LONG_FIELD": "GetLongField",
    "TD_JNI_IDX_GET_FLOAT_FIELD": "GetFloatField",
    "TD_JNI_IDX_GET_DOUBLE_FIELD": "GetDoubleField",
    "TD_JNI_IDX_SET_OBJECT_FIELD": "SetObjectField",
    "TD_JNI_IDX_SET_BOOLEAN_FIELD": "SetBooleanField",
    "TD_JNI_IDX_SET_BYTE_FIELD": "SetByteField",
    "TD_JNI_IDX_SET_CHAR_FIELD": "SetCharField",
    "TD_JNI_IDX_SET_SHORT_FIELD": "SetShortField",
    "TD_JNI_IDX_SET_INT_FIELD": "SetIntField",
    "TD_JNI_IDX_SET_LONG_FIELD": "SetLongField",
    "TD_JNI_IDX_SET_FLOAT_FIELD": "SetFloatField",
    "TD_JNI_IDX_SET_DOUBLE_FIELD": "SetDoubleField",
    "TD_JNI_IDX_GET_STATIC_METHOD_ID": "GetStaticMethodID",
    "TD_JNI_IDX_CALL_STATIC_OBJECT_METHOD": "CallStaticObjectMethod",
    "TD_JNI_IDX_GET_STATIC_FIELD_ID": "GetStaticFieldID",
    "TD_JNI_IDX_GET_STATIC_INT_FIELD": "GetStaticIntField",
    "TD_JNI_IDX_NEW_STRING_UTF": "NewStringUTF",
    "TD_JNI_IDX_GET_STRING_UTF_LENGTH": "GetStringUTFLength",
    "TD_JNI_IDX_GET_STRING_UTF_CHARS": "GetStringUTFChars",
    "TD_JNI_IDX_RELEASE_STRING_UTF_CHARS": "ReleaseStringUTFChars",
    "TD_JNI_IDX_GET_ARRAY_LENGTH": "GetArrayLength",
    "TD_JNI_IDX_NEW_OBJECT_ARRAY": "NewObjectArray",
    "TD_JNI_IDX_GET_OBJECT_ARRAY_ELEMENT": "GetObjectArrayElement",
    "TD_JNI_IDX_SET_OBJECT_ARRAY_ELEMENT": "SetObjectArrayElement",
    "TD_JNI_IDX_NEW_INT_ARRAY": "NewIntArray",
    "TD_JNI_IDX_GET_INT_ARRAY_ELEMENTS": "GetIntArrayElements",
    "TD_JNI_IDX_RELEASE_INT_ARRAY_ELEMENTS": "ReleaseIntArrayElements",
    "TD_JNI_IDX_REGISTER_NATIVES": "RegisterNatives",
}
JVM_MEMBERS = {
    "TD_JVM_IDX_ATTACH_CURRENT_THREAD": "AttachCurrentThread",
    "TD_JVM_IDX_DETACH_CURRENT_THREAD": "DetachCurrentThread",
    "TD_JVM_IDX_GET_ENV": "GetEnv",
}

failures = []


def fail(msg):
    failures.append(msg)
    print("FAIL " + msg)


def recount(jni_h, struct):
    """Member name -> index, counted from the real jni.h struct body."""
    text = open(jni_h).read()
    m = re.search(r"struct " + struct + r" \{(.*?)\n\};", text, re.S)
    if not m:
        fail("jni.h: struct %s not found" % struct)
        return {}
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    body = re.sub(r"#.*", "", body)
    names = []
    for decl in body.split(";"):
        mm = re.search(r"\(\*(\w+)\)", decl)
        if mm:
            names.append(mm.group(1))
        elif "reserved" in decl:
            names += re.findall(r"\b(reserved\w*)\b", decl)
    return {name: i for i, name in enumerate(names)}


def find_jni_h():
    candidates = []
    if os.environ.get("ASTER_JNI_H"):
        candidates.append(os.environ["ASTER_JNI_H"])
    home = os.path.expanduser("~")
    candidates.append(os.path.join(
        home, "workspace/aster-tiecode-plugin/tools/ndk/toolchains/"
              "llvm/prebuilt/linux-x86_64/sysroot/usr/include/jni.h"))
    for path in candidates:
        if os.path.isfile(path):
            return path
    return None


def main():
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ast_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        repo, "src/runtime/td_runtime_r3.ast")
    jni_h = find_jni_h()
    if jni_h is None:
        fail("NDK jni.h not found (set $ASTER_JNI_H); offsets unverified")
        return 1
    jni_idx = recount(jni_h, "JNINativeInterface")
    jvm_idx = recount(jni_h, "JNIInvokeInterface")
    print("jni.h: %s (JNINativeInterface %d slots, JNIInvokeInterface %d)"
          % (jni_h, len(jni_idx), len(jvm_idx)))
    if len(jni_idx) != 233:
        fail("JNINativeInterface recount = %d slots, expected 233"
             % len(jni_idx))

    ast = open(ast_path).read()
    ast_consts = {name: int(val) for name, val in re.findall(
        r"const\s+(TD_(?:JNI|JVM)_IDX_\w+)\s*:\s*i32\s*=\s*(\d+)\s*;", ast)}

    c_path = os.environ.get("TD_RUNTIME_C") or os.path.join(
        os.path.expanduser("~"),
        "workspace/projects/TieDirect/src/runtime/td_runtime.c")
    c_consts = {}
    if os.path.isfile(c_path):
        c_consts = {name: int(val) for name, val in re.findall(
            r"\b(TD_(?:JNI|JVM)_IDX_\w+)\s*=\s*(\d+)", open(c_path).read())}
    else:
        print("note: C reference %s not found; two-way check only" % c_path)

    checked = 0
    for table, members, spec in (("JNI", JNI_MEMBERS, jni_idx),
                                 ("JVM", JVM_MEMBERS, jvm_idx)):
        for const_name, member in sorted(members.items()):
            want = spec.get(member)
            if want is None:
                fail("%s: member %s not in jni.h recount" % (table, member))
                continue
            got = ast_consts.get(const_name)
            if got is None:
                fail("%s: %s missing from %s" % (table, const_name, ast_path))
            elif got != want:
                fail("%s: %s = %d in .ast, jni.h %s is index %d"
                     "(byte offset %d, .ast uses %d)"
                     % (table, const_name, got, member, want,
                        want * 8, got * 8))
            if c_consts and const_name in c_consts \
                    and c_consts[const_name] != want:
                fail("%s: %s = %d in C reference, jni.h %s is index %d"
                     % (table, const_name, c_consts[const_name], member, want))
            checked += 1
            print("  %-42s %-28s idx %3d  byte %4d"
                  % (const_name, member, want, want * 8))
    extra = set(ast_consts) - set(JNI_MEMBERS) - set(JVM_MEMBERS)
    if extra:
        fail("unknown TD_*_IDX_* consts in .ast (not in spec table): %s"
             % ", ".join(sorted(extra)))
    if failures:
        print("check-p5-r3-offsets: %d FAILURES" % len(failures))
        return 1
    print("check-p5-r3-offsets: PASS (%d indices agree: jni.h == .ast%s)"
          % (checked, " == C reference" if c_consts else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
