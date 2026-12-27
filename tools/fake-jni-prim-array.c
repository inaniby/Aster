// Fake-JNI host harness for the primitive-array probe
// (tools/check-hui-p1.sh drawer-blur6 fixture, device141:
// 安卓抽屉玻璃小图透明/透镜快照 nonzero=0 -- the leaf pack
// converted only String/[Ljava/lang/Object;, a [I argument
// fell through to p7_java_of_native and packed null, so
// getPixels/setPixels threw NPE inside the leaf): dlopen the
// built libtpl.so under qemu-aarch64, install a logging JNIEnv
// whose reference VALUES follow ART's encoding (see below),
// set the carrier globals, and call the entry event
// (启动演示:创建完毕) directly. Leaf bodies implement the DEX
// semantics of the fixture (填充演示 checks the incoming
// contents then writes 目标[0]=99, 取像素演示 returns a fresh
// int[] {7,8,9}, Toast.makeText+show). Exit 0 iff the Toast
// fires with the exact expected text, which requires the
// native int[] contents to reach the leaf, the leaf write to
// copy back, and the returned int[] to land as a native
// array.
// Env: GLOBAL_BASE (first global-ref table index), LRT_ENTRY
// (local-ref entry size, ART: 4), LRT_BASE, PRE_NOTES (noted
// refs before the event, simulating startup registry load).
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <stdint.h>

typedef struct Obj {
    char cls[128];      // java class binary name, or "[Ljava/lang/Object;"
    char *str;          // String value / class name for Class objects
    long long num;      // Integer value / mNativeHandle
    struct Obj **elems; // array elements (refs)
    int32_t *ints; // primitive int[] elements
    int len;
    int is_array;
    int is_class;
    int id;
} Obj;
static int next_id = 1;
static Obj *new_obj(const char *cls) {
    Obj *o = calloc(1, sizeof(Obj));
    snprintf(o->cls, sizeof(o->cls), "%s", cls);
    o->id = next_id++;
    return o;
}
static Obj *new_string(const char *s) {
    Obj *o = new_obj("java/lang/String");
    o->str = strdup(s ? s : "");
    return o;
}
static void describe(Obj *o, char *buf, size_t n) {
    if (!o) { snprintf(buf, n, "null"); return; }
    if (o->is_class) snprintf(buf, n, "Class#%d(%s)", o->id, o->str);
    else if (o->is_array) snprintf(buf, n, "Array#%d(len=%d)", o->id, o->len);
    else if (!strcmp(o->cls, "java/lang/String")) snprintf(buf, n, "String#%d(\"%s\")", o->id, o->str);
    else if (!strcmp(o->cls, "java/lang/Integer")) snprintf(buf, n, "Integer#%d(%lld)", o->id, o->num);
    else snprintf(buf, n, "%s#%d", o->cls, o->id);
}
static char dbuf[512];
static const char *D(Obj *o) { describe(o, dbuf, sizeof(dbuf)); return dbuf; }

// ART ref encoding model (platform/art indirect_reference_table.h):
// global ref = (index << 5) | (serial << 2) | 2 ; local ref =
// LRT entry address | 1, entries LRT_ENTRY bytes apart, freed
// entries reused LIFO; global holes reused with serial+1.
static int lrt_entry = 4; // sizeof(LrtEntry)=sizeof(CompressedReference)
static long global_base = 1000;
typedef struct { uintptr_t value; Obj *obj; int alive; int kind; long idx; } RefMap;
static RefMap refmap[8192]; static int refmap_n = 0;
static long global_next_idx = -1;
static long global_holes[1024]; static int global_holes_n = 0;
static int global_serial[65536];
static uintptr_t lrt_base = 0x7000000000ULL;
static long lrt_next = 0;
static long lrt_free[4096]; static int lrt_free_n = 0;
static Obj *deref(Obj *r) {
    if (!r) return NULL;
    uintptr_t v = (uintptr_t)r;
    for (int i = refmap_n - 1; i >= 0; i--)
        if (refmap[i].value == v && refmap[i].alive) return refmap[i].obj;
    fprintf(stderr, "  !! deref of stale/unknown ref 0x%lx\n", (unsigned long)v);
    return NULL;
}
static Obj *mkref(Obj *o, int global) {
    if (!o) return NULL;
    uintptr_t v; long idx = -1;
    if (global) {
        if (global_next_idx < 0) global_next_idx = global_base;
        if (global_holes_n > 0) idx = global_holes[--global_holes_n];
        else idx = global_next_idx++;
        int serial = (idx < 65536) ? global_serial[idx] : 0;
        v = ((uintptr_t)idx << 5) | ((uintptr_t)serial << 2) | 2;
    } else {
        if (lrt_free_n > 0) idx = lrt_free[--lrt_free_n];
        else idx = lrt_next++;
        v = (lrt_base + (uintptr_t)idx * (uintptr_t)lrt_entry) | 1;
    }
    refmap[refmap_n].value = v; refmap[refmap_n].obj = o;
    refmap[refmap_n].alive = 1; refmap[refmap_n].kind = global;
    refmap[refmap_n].idx = idx; refmap_n++;
    return (Obj *)v;
}
static void kill_ref(Obj *r, int global, const char *what) {
    if (!r) return;
    uintptr_t v = (uintptr_t)r;
    for (int i = refmap_n - 1; i >= 0; i--) {
        if (refmap[i].value == v && refmap[i].alive) {
            if (refmap[i].kind != global)
                fprintf(stderr, "  !! %s on %s ref 0x%lx\n", what,
                        refmap[i].kind ? "GLOBAL" : "local", (unsigned long)v);
            refmap[i].alive = 0;
            if (global) {
                long idx = refmap[i].idx;
                if (idx >= 0 && idx < 65536) global_serial[idx] = (global_serial[idx] + 1) & 7;
                if (global_holes_n < 1024) global_holes[global_holes_n++] = idx;
            } else {
                if (lrt_free_n < 4096) lrt_free[lrt_free_n++] = refmap[i].idx;
            }
            return;
        }
    }
    fprintf(stderr, "  !! %s on stale/unknown ref 0x%lx\n", what, (unsigned long)v);
}

static int exc_pending = 0;
static char exc_name[128] = "";
static void throw_exc(const char *name, const char *msg) {
    exc_pending = 1;
    snprintf(exc_name, sizeof(exc_name), "%s", name);
    fprintf(stderr, "  !! throw %s: %s\n", name, msg);
}
typedef struct { char cls[128]; char name[128]; char sig[256]; } Method;
typedef struct { char cls[128]; char name[128]; char sig[256]; } Field;

static Obj *find_class(void *env, const char *name) {
    (void)env;
    fprintf(stderr, "FindClass(%s)\n", name);
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    Obj *o = new_obj("java/lang/Class");
    o->is_class = 1;
    o->str = strdup(name);
    return mkref(o, 0);
}
static Obj *new_global(void *env, Obj *r) {
    (void)env;
    Obj *o = deref(r);
    fprintf(stderr, "NewGlobalRef(%s)\n", D(o));
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    return mkref(o, 1);
}
static void delete_global(void *env, Obj *r) {
    (void)env; fprintf(stderr, "DeleteGlobalRef(%s)\n", D(deref(r)));
    kill_ref(r, 1, "DeleteGlobalRef");
}
static void delete_local(void *env, Obj *r) {
    (void)env; fprintf(stderr, "DeleteLocalRef(%s)\n", D(deref(r)));
    kill_ref(r, 0, "DeleteLocalRef");
}
static Obj *new_local(void *env, Obj *r) {
    (void)env; fprintf(stderr, "NewLocalRef(%s)\n", D(deref(r)));
    return mkref(deref(r), 0);
}
static int is_same(void *env, Obj *a, Obj *b) {
    (void)env; return deref(a) == deref(b) ||
        (deref(a) && deref(b) && deref(a)->id == deref(b)->id);
}
static Obj *get_object_class(void *env, Obj *r) {
    (void)env; Obj *o = deref(r);
    fprintf(stderr, "GetObjectClass(%s)\n", D(o));
    if (!o) { throw_exc("java/lang/NullPointerException", "GetObjectClass null"); return NULL; }
    Obj *c = new_obj("java/lang/Class"); c->is_class = 1; c->str = strdup(o->cls);
    return mkref(c, 0);
}
static int is_instance(void *env, Obj *r, Obj *clsref) {
    (void)env; Obj *o = deref(r), *c = deref(clsref);
    const char *want = c ? c->str : "?";
    int ok = 0;
    if (o) {
        if (!strcmp(want, "java/lang/Object")) ok = 1;
        else if (!strcmp(want, "[Ljava/lang/Object;")) ok = o->is_array;
        else if (!strcmp(want, "[I")) ok = o->is_array && o->ints;
        else if (!strcmp(o->cls, want)) ok = 1;
        else if (!strcmp(want, "android/content/Context") &&
                 (!strcmp(o->cls, "android/app/Activity") ||
                  !strcmp(o->cls, "com/example/primarray/TieDirectActivity"))) ok = 1;
        else if (!strcmp(want, "java/lang/Number") &&
                 !strcmp(o->cls, "java/lang/Integer")) ok = 1;
        else if (!strcmp(want, "java/lang/CharSequence") &&
                 !strcmp(o->cls, "java/lang/String")) ok = 1;
    }
    fprintf(stderr, "IsInstanceOf(%s, %s) = %d\n", D(o), want, ok);
    return ok;
}
static Method *get_method(void *env, Obj *clsref, const char *name, const char *sig) {
    (void)env; Obj *c = deref(clsref);
    fprintf(stderr, "GetMethodID(%s, %s, %s)\n", c ? c->str : "?", name, sig);
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    Method *m = calloc(1, sizeof(Method));
    snprintf(m->cls, sizeof(m->cls), "%s", c ? c->str : "?");
    snprintf(m->name, sizeof(m->name), "%s", name);
    snprintf(m->sig, sizeof(m->sig), "%s", sig);
    return m;
}
static Field *get_field(void *env, Obj *clsref, const char *name, const char *sig) {
    (void)env; Obj *c = deref(clsref);
    fprintf(stderr, "GetFieldID(%s, %s, %s)\n", c ? c->str : "?", name, sig);
    if (!strcmp(name, "mNativeHandle")) {
        Field *f = calloc(1, sizeof(Field));
        snprintf(f->cls, sizeof(f->cls), "%s", c ? c->str : "?");
        snprintf(f->name, sizeof(f->name), "%s", name);
        snprintf(f->sig, sizeof(f->sig), "%s", sig);
        return f;
    }
    throw_exc("java/lang/NoSuchFieldError", name);
    return NULL;
}
static Obj *new_object_a(void *env, Obj *clsref, Method *m, void *args) {
    (void)env; (void)args; Obj *c = deref(clsref);
    fprintf(stderr, "NewObjectA(%s, %s%s)\n", c ? c->str : "?", m->name, m->sig);
    Obj *o = new_obj(c ? c->str : "?");
    return mkref(o, 0);
}
static long long get_long_field(void *env, Obj *r, Field *f) {
    (void)env; fprintf(stderr, "GetLongField(%s, %s) = %lld\n", D(deref(r)), f->name, deref(r)->num);
    return deref(r)->num;
}
static void set_long_field(void *env, Obj *r, Field *f, long long v) {
    (void)env; fprintf(stderr, "SetLongField(%s, %s, %lld)\n", D(deref(r)), f->name, v);
    deref(r)->num = v;
}
static Obj *get_object_field(void *env, Obj *r, Field *f) {
    (void)env; fprintf(stderr, "GetObjectField(%s, %s) = null\n", D(deref(r)), f->name);
    return NULL;
}
static void set_object_field(void *env, Obj *r, Field *f, Obj *v) {
    (void)env; fprintf(stderr, "SetObjectField(%s, %s, %s)\n", D(deref(r)), f->name, D(deref(v)));
}
static Obj *new_string_utf(void *env, const char *s) {
    (void)env; fprintf(stderr, "NewStringUTF(\"%s\")\n", s ? s : "(null)");
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    return mkref(new_string(s), 0);
}
static int get_string_utf_length(void *env, Obj *r) {
    (void)env; Obj *o = deref(r);
    int n = o && o->str ? (int)strlen(o->str) : 0;
    fprintf(stderr, "GetStringUTFLength(%s) = %d\n", D(o), n);
    return n;
}
static const char *get_string_utf_chars(void *env, Obj *r, void *is_copy) {
    (void)env; (void)is_copy; Obj *o = deref(r);
    fprintf(stderr, "GetStringUTFChars(%s)\n", D(o));
    return o && o->str ? o->str : "";
}
static void release_string_utf_chars(void *env, Obj *r, const char *c) {
    (void)env; (void)r; (void)c;
}
static int get_array_length(void *env, Obj *r) {
    (void)env; Obj *o = deref(r);
    fprintf(stderr, "GetArrayLength(%s)\n", D(o));
    if (!o || !o->is_array) { throw_exc("java/lang/IllegalArgumentException", "not array"); return 0; }
    return o->len;
}
static Obj *new_object_array(void *env, int len, Obj *clsref, Obj *init) {
    (void)env; (void)clsref; (void)init;
    fprintf(stderr, "NewObjectArray(%d)\n", len);
    Obj *o = new_obj("[Ljava/lang/Object;");
    o->is_array = 1; o->len = len;
    o->elems = calloc(len > 0 ? len : 1, sizeof(Obj *));
    return mkref(o, 0);
}
static Obj *get_object_array_element(void *env, Obj *r, int i) {
    (void)env; Obj *o = deref(r);
    Obj *e = (o && o->is_array && i >= 0 && i < o->len) ? o->elems[i] : NULL;
    fprintf(stderr, "GetObjectArrayElement(%s, %d) = %s\n", D(o), i, D(deref(e)));
    if (!o || !o->is_array) throw_exc("java/lang/IllegalArgumentException", "not array");
    return e ? mkref(deref(e), 0) : NULL;
}
static void set_object_array_element(void *env, Obj *r, int i, Obj *v) {
    (void)env; Obj *o = deref(r);
    fprintf(stderr, "SetObjectArrayElement(%s, %d, %s)\n", D(o), i, D(deref(v)));
    if (!o || !o->is_array || i < 0 || i >= o->len) {
        throw_exc("java/lang/ArrayIndexOutOfBoundsException", "set elem");
        return;
    }
    o->elems[i] = v;
}
static Obj *new_int_array(void *env, int len) {
    (void)env;
    fprintf(stderr, "NewIntArray(%d)\n", len);
    Obj *o = new_obj("[I");
    o->is_array = 1; o->len = len;
    o->ints = calloc(len > 0 ? len : 1, sizeof(int32_t));
    return mkref(o, 0);
}
static void get_int_array_region(void *env, Obj *r, int start,
                                 int len, int32_t *buf) {
    (void)env; Obj *o = deref(r);
    fprintf(stderr, "GetIntArrayRegion(%s, %d, %d)\n", D(o), start, len);
    if (!o || !o->ints || start < 0 || len < 0 ||
        start + len > o->len) {
        throw_exc("java/lang/ArrayIndexOutOfBoundsException", "get region");
        return;
    }
    memcpy(buf, o->ints + start, (size_t)len * sizeof(int32_t));
}
static void set_int_array_region(void *env, Obj *r, int start,
                                 int len, const int32_t *buf) {
    (void)env; Obj *o = deref(r);
    fprintf(stderr, "SetIntArrayRegion(%s, %d, %d)\n", D(o), start, len);
    if (!o || !o->ints || start < 0 || len < 0 ||
        start + len > o->len) {
        throw_exc("java/lang/ArrayIndexOutOfBoundsException", "set region");
        return;
    }
    memcpy(o->ints + start, buf, (size_t)len * sizeof(int32_t));
}
static Obj *exc_occurred(void *env) {
    (void)env;
    if (!exc_pending) return NULL;
    Obj *o = new_obj(exc_name);
    o->str = strdup("fake exception message");
    return mkref(o, 0);
}
static void exc_clear(void *env) { (void)env; fprintf(stderr, "ExceptionClear\n"); exc_pending = 0; }
static int exc_check(void *env) { (void)env; return exc_pending; }
static int register_natives(void *env, Obj *clsref, void *methods, int n) {
    (void)env; (void)methods;
    fprintf(stderr, "RegisterNatives(%s, %d methods)\n", D(deref(clsref)), n);
    return 0;
}
static int get_java_vm(void *env, void **vm) { (void)env; *vm = NULL; return 0; }

// ---- Java semantics for leaf bodies (DEX) ----
static Obj *call_object_a(void *env, Obj *recv, Method *m, uint64_t *args) {
    (void)env;
    fprintf(stderr, "CallObjectMethodA(%s, %s.%s%s)\n", D(deref(recv)), m->cls, m->name, m->sig);
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    if (!strcmp(m->name, "取像素演示")) {
        Obj *o = new_obj("[I");
        o->is_array = 1; o->len = 3;
        o->ints = calloc(3, sizeof(int32_t));
        o->ints[0] = 7; o->ints[1] = 8; o->ints[2] = 9;
        return mkref(o, 0);
    }
    if (!strcmp(m->name, "toString")) {
        Obj *o = deref(recv);
        if (o && o->str) return mkref(new_string(o->str), 0);
        char b[192]; snprintf(b, sizeof(b), "%s@%d", o ? o->cls : "null", o ? o->id : 0);
        return mkref(new_string(b), 0);
    }
    if (!strcmp(m->name, "getName")) {
        Obj *o = deref(recv);
        return mkref(new_string(o && o->str ? o->str : "?"), 0);
    }
    if (!strcmp(m->name, "getMessage")) {
        Obj *o = deref(recv);
        return mkref(new_string(o && o->str ? o->str : ""), 0);
    }
    if (!strcmp(m->name, "getClassLoader")) {
        return mkref(new_obj("java/lang/ClassLoader"), 0);
    }
    if (!strcmp(m->name, "loadClass")) {
        Obj *nm = deref((Obj *)(uintptr_t)args[0]);
        char buf[256]; snprintf(buf, sizeof(buf), "%s", nm ? nm->str : "?");
        for (char *p = buf; *p; p++) if (*p == '.') *p = '/';
        Obj *c = new_obj("java/lang/Class"); c->is_class = 1; c->str = strdup(buf);
        return mkref(c, 0);
    }
    fprintf(stderr, "  !! unimplemented CallObjectMethodA %s\n", m->name);
    return NULL;
}
static void call_void_a(void *env, Obj *recv, Method *m, uint64_t *args) {
    (void)env;
    fprintf(stderr, "CallVoidMethodA(%s, %s.%s%s)\n", D(deref(recv)), m->cls, m->name, m->sig);
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    if (!strcmp(m->name, "填充演示")) {
        Obj *arr = deref((Obj *)(uintptr_t)args[0]);
        fprintf(stderr, "  填充演示 on %s\n", D(arr));
        if (!arr || !arr->ints) {
            throw_exc("java/lang/NullPointerException",
                      "填充演示 null int[] (drawer-blur6 raw/null pack)");
            return;
        }
        fprintf(stderr, "  incoming int[] = {%d,%d,%d} len=%d\n",
                arr->len > 0 ? arr->ints[0] : -1,
                arr->len > 1 ? arr->ints[1] : -1,
                arr->len > 2 ? arr->ints[2] : -1, arr->len);
        if (arr->len != 3 || arr->ints[0] != 11 ||
            arr->ints[1] != 22 || arr->ints[2] != 33) {
            throw_exc("java/lang/IllegalStateException",
                      "填充演示 contents did not cross");
            return;
        }
        arr->ints[0] = 99;
        return;
    }
    fprintf(stderr, "  !! unimplemented CallVoidMethodA %s\n", m->name);
}
static Obj *call_static_object_a(void *env, Obj *clsref, Method *m, uint64_t *args) {
    (void)env;
    fprintf(stderr, "CallStaticObjectMethodA(%s, %s.%s%s)\n", D(deref(clsref)), m->cls, m->name, m->sig);
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    if (!strcmp(m->name, "valueOf") && strstr(m->cls, "Integer")) {
        Obj *o = new_obj("java/lang/Integer");
        o->num = (int32_t)args[0];
        return mkref(o, 0);
    }
    if (!strcmp(m->name, "valueOf")) { // String.valueOf(Object)
        Obj *o = deref((Obj *)(uintptr_t)args[0]);
        return mkref(new_string(o && o->str ? o->str : "null"), 0);
    }
    fprintf(stderr, "  !! unimplemented CallStaticObjectMethodA %s\n", m->name);
    return NULL;
}
static char toast_text[512] = "";
static int toast_seen = 0;
static void call_static_void_a(void *env, Obj *clsref, Method *m, uint64_t *args) {
    (void)env;
    fprintf(stderr, "CallStaticVoidMethodA(%s, %s.%s%s)\n", D(deref(clsref)), m->cls, m->name, m->sig);
    if (exc_pending) fprintf(stderr, "  !! JNI call with pending exception!\n");
    if (!strcmp(m->name, "弹出提示")) {
        Obj *ctx = deref((Obj *)(uintptr_t)args[0]);
        Obj *content = deref((Obj *)(uintptr_t)args[1]);
        long long lng = (long long)args[2];
        snprintf(toast_text, sizeof(toast_text), "%s",
                 content && content->str ? content->str : "(null)");
        toast_seen = 1;
        fprintf(stderr, "*** TOAST ctx=%s text=\"%s\" long=%lld ***\n",
                D(ctx), toast_text, lng);
        if (!ctx) fprintf(stderr, "*** TOAST WOULD FAULT: null Context ***\n");
        return;
    }
    fprintf(stderr, "  !! unimplemented CallStaticVoidMethodA %s\n", m->name);
}
static int call_static_int_a(void *env, Obj *clsref, Method *m, uint64_t *args) {
    (void)env;
    fprintf(stderr, "CallStaticIntMethodA(%s, %s.%s%s)\n", D(deref(clsref)), m->cls, m->name, m->sig);
    if (!strcmp(m->name, "identityHashCode")) {
        Obj *o = deref((Obj *)(uintptr_t)args[0]);
        return o ? o->id * 2654435761u >> 8 : 0;
    }
    fprintf(stderr, "  !! unimplemented CallStaticIntMethodA %s\n", m->name);
    return 0;
}
static int call_boolean_a(void *env, Obj *recv, Method *m, uint64_t *args) {
    (void)env; (void)args;
    fprintf(stderr, "CallBooleanMethodA(%s, %s.%s%s) = 0\n", D(deref(recv)), m->cls, m->name, m->sig);
    return 0;
}
static long long call_long_a(void *env, Obj *recv, Method *m, uint64_t *args) {
    (void)env; (void)args;
    fprintf(stderr, "CallLongMethodA(%s, %s.%s%s) = 0\n", D(deref(recv)), m->cls, m->name, m->sig);
    return 0;
}

static void *jni_table[300];
static void *env_ptr;
static void set_fn(int offset, void *fn) { jni_table[offset / 8] = fn; }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <libtpl.so>\n", argv[0]); return 2; }
    const char *so_path = argv[1];
    const char *e1 = getenv("LRT_ENTRY"); if (e1) lrt_entry = atoi(e1);
    const char *e2 = getenv("GLOBAL_BASE"); if (e2) global_base = atol(e2);
    const char *e3 = getenv("LRT_BASE"); if (e3) lrt_base = strtoull(e3, NULL, 0);
    fprintf(stderr, "ART model lrt_entry=%d global_base=%ld lrt_base=0x%lx\n",
            lrt_entry, global_base, (unsigned long)lrt_base);
    // JNIEnv table offsets are JNINativeInterface index*8
    // (NDK jni.h; the product side asserts the same offsets in
    // tools/check-p4-jni-offsets.py).
    memset(jni_table, 0, sizeof(jni_table));
    set_fn(48, (void *)find_class);
    set_fn(120, (void *)exc_occurred);
    set_fn(136, (void *)exc_clear);
    set_fn(168, (void *)new_global);
    set_fn(176, (void *)delete_global);
    set_fn(184, (void *)delete_local);
    set_fn(192, (void *)is_same);
    set_fn(200, (void *)new_local);
    set_fn(240, (void *)new_object_a);
    set_fn(248, (void *)get_object_class);
    set_fn(256, (void *)is_instance);
    set_fn(264, (void *)get_method);
    set_fn(288, (void *)call_object_a);
    set_fn(312, (void *)call_boolean_a);   // CallBooleanMethodA
    set_fn(432, (void *)call_long_a);      // CallLongMethodA
    set_fn(504, (void *)call_void_a);
    set_fn(752, (void *)get_field);        // GetFieldID
    set_fn(760, (void *)get_object_field); // GetObjectField
    set_fn(808, (void *)get_long_field);   // GetLongField (index 101)
    set_fn(880, (void *)set_long_field);   // SetLongField (index 110)
    set_fn(832, (void *)set_object_field); // SetObjectField (index 104)
    set_fn(904, (void *)get_method);       // GetStaticMethodID
    set_fn(928, (void *)call_static_object_a);
    set_fn(1048, (void *)call_static_int_a); // CallStaticIntMethodA index 131
    set_fn(1144, (void *)call_static_void_a);
    set_fn(1336, (void *)new_string_utf);
    set_fn(1344, (void *)get_string_utf_length);
    set_fn(1352, (void *)get_string_utf_chars);
    set_fn(1360, (void *)release_string_utf_chars);
    set_fn(1368, (void *)get_array_length);
    set_fn(1376, (void *)new_object_array);
    set_fn(1384, (void *)get_object_array_element);
    set_fn(1392, (void *)set_object_array_element);
    set_fn(1432, (void *)new_int_array);        // NewIntArray index 179
    set_fn(1624, (void *)get_int_array_region); // GetIntArrayRegion index 203
    set_fn(1688, (void *)set_int_array_region); // SetIntArrayRegion index 211
    set_fn(1720, (void *)register_natives); // RegisterNatives index 215
    set_fn(1752, (void *)get_java_vm);
    set_fn(1824, (void *)exc_check);
    static void *env_storage;
    env_storage = jni_table;
    env_ptr = &env_storage;

    void *h = dlopen(so_path, RTLD_NOW);
    if (!h) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 2; }
    // globals
    void **g_env = dlsym(h, "g_p4_env");
    void **g_act = dlsym(h, "g_p4_activity");
    void *(*note)(void *) = dlsym(h, "p7_note_known_ref");
    fprintf(stderr, "g_p4_env=%p g_p4_activity=%p note=%p\n", (void *)g_env, (void *)g_act, (void *)note);
    if (g_env) *g_env = env_ptr;
    Obj *activity = new_obj("com/example/primarray/TieDirectActivity");
    Obj *act_ref = mkref(activity, 1);
    if (g_act) *g_act = act_ref;
    if (note) note(act_ref);
    // entry event: 启动演示:创建完毕
    const char *ev_name = "__aster_cn_method_e590afe58aa8e6bc94e7a4ba_event_e5889be5bbbae5ae8ce6af95";
    void (*event)(void *) = dlsym(h, ev_name);
    void *(*new_class)(void) = dlsym(h, "__aster_cn_new_class_e590afe58aa8e6bc94e7a4ba");
    fprintf(stderr, "event=%p new_class=%p\n", (void *)event, (void *)new_class);
    if (!event || !new_class) { fprintf(stderr, "missing symbols\n"); return 3; }
    const char *pre = getenv("PRE_NOTES");
    if (pre && note) {
        int n = atoi(pre);
        for (int i = 0; i < n; i++)
            note(mkref(new_obj("java/lang/Object"), (i % 3) != 0));
        fprintf(stderr, "pre-noted %d refs\n", n);
    }
    void *self = new_class();
    fprintf(stderr, "self=%p, calling event...\n", self);
    event(self);
    fprintf(stderr, "event returned, exc_pending=%d\n", exc_pending);
    if (!toast_seen || strcmp(toast_text, "99/22/33/7/8/9")) {
        fprintf(stderr, "FAIL: toast text \"%s\"\n", toast_text);
        return 4;
    }
    fprintf(stderr, "PASS: toast exact\n");
    return 0;
}
