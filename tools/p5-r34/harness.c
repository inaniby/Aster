// P5 R3/R4 differential harness. One main, two builds:
//   C reference:  gcc -DC_REF harness.c   (includes the extracted
//                 td_runtime.c fragment; static wrappers visible)
//   .ast version: aarch64 gcc -DAST_BUILD harness.c td_runtime_r3.o
//                 td_runtime_r4.o, run under qemu-aarch64.
// Same input sequence both sides; transcripts (fake-JNI call log +
// results + td_log lines, pointers symbolic) must diff empty.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>

#include "td_runtime.h"
#include "td_jni_cache.h"

// ---- cross-batch stubs (R1/R2/R5/R6 stand-ins, identical both sides)
void* td_alloc(int64_t size) {
  if (size <= 0) size = 1;
  return malloc((size_t)size);
}
static void print_log_line(int is_warn, const char* msg) {
  // Normalize 0x... addresses (the %p log line) to 0xPTR.
  printf("LOG %s ", is_warn ? "warn" : "info");
  for (const char* p = msg; *p; p++) {
    if (p[0] == '0' && p[1] == 'x' &&
        ((p[2] >= '0' && p[2] <= '9') || (p[2] >= 'a' && p[2] <= 'f'))) {
      printf("0xPTR");
      p += 2;
      while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')) p++;
      p--;
    } else {
      putchar(*p);
    }
  }
  printf("\n");
  fflush(stdout);
}
#ifdef C_REF
static void td_log(int is_warn, const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  print_log_line(is_warn, buf);
}
#else
void td_log(int is_warn, const char* msg) { print_log_line(is_warn, msg); }
void td_panic(const char* kind, int32_t file_id, int32_t line) {
  fprintf(stderr, "TieDirect panic: %s at file %d:%d\n", kind,
          (int)file_id, (int)line);
  fflush(stderr);
  abort();
}
void td_rt_reset_jni_r7(void) {} // R7 hook; R3/R4 check has no R7 state
void td_panic_alloc(int32_t file_id, int32_t line) {
  td_panic("allocation failed", file_id, line);
}
#endif

static const char* sym(void* p);
static int g_bridge_completed = 0;
static int g_on_ui = 1;
int td_bridge_complete(void* handle, int32_t event_no, void* args) {
  printf("BRIDGE complete handle=%s event=%d args=%s -> %d\n",
         sym(handle), (int)event_no, args ? "pack" : "null",
         g_bridge_completed);
  return g_bridge_completed;
}
int32_t td_task_on_ui_thread(void) {
  printf("TASK on_ui -> %d\n", g_on_ui);
  return g_on_ui;
}
int32_t td_task_drain_ui_resumes(void) {
  printf("TASK drain\n");
  return 0;
}

// ---- symbolic tokens for fake JNI refs
typedef struct {
  char name[96];
  char str[160];   // jstring contents / method name
  char sig[160];
} Token;
static Token g_tokens[512];
static int g_token_count = 0;
static void* token_for(const char* name) {
  for (int i = 0; i < g_token_count; i++)
    if (strcmp(g_tokens[i].name, name) == 0) return &g_tokens[i];
  Token* t = &g_tokens[g_token_count++];
  snprintf(t->name, sizeof(t->name), "%s", name);
  t->str[0] = 0;
  t->sig[0] = 0;
  return t;
}
static const char* sym(void* p) {
  if (!p) return "NULL";
  for (int i = 0; i < g_token_count; i++)
    if ((void*)&g_tokens[i] == p) return g_tokens[i].name;
  return "UNKNOWN-PTR";
}
static Token* as_token(void* p) {
  for (int i = 0; i < g_token_count; i++)
    if ((void*)&g_tokens[i] == p) return &g_tokens[i];
  return NULL;
}

// Varargs JNI slots are called with varying arity; registers past
// the passed args are garbage and differ host vs qemu. The harness
// declares how many varargs each direct wrapper call passes
// (g_arity); internal runtime calls infer from the method name.
static int g_arity = -1;
static char g_symbuf[128];
static const char* sym_or_int(void* p) {
  const char* s = sym(p);
  if (strcmp(s, "UNKNOWN-PTR") != 0) return s;
  snprintf(g_symbuf, sizeof(g_symbuf), "%lld", (long long)(intptr_t)p);
  return g_symbuf;
}

// activity stub (R5): token or NULL, harness-controlled
static void* g_activity = NULL;
void* td_activity_jobject(void) { return g_activity; }
// R5 carrier half of td_test_reset_jni: no carrier state exists in
// this harness (R5 differential covers it), so the hook is a no-op.
void td_rt_reset_carrier_jni_state(void) {}
/* td_runtime_common.ast (R8) td_on_destroy deps: not exercised by
   the R3/R4 differential; weak stubs satisfy the link. */
__attribute__((weak)) void td_unregister_receiver(void* a) { (void)a; }
__attribute__((weak)) void* td_activity_handle(void) { return NULL; }
__attribute__((weak)) void td_set_activity_handle(void* h) { (void)h; }
__attribute__((weak)) void td_js_interface_release_all(void) {}
__attribute__((weak)) void td_bridge_fail_handle(void* h) { (void)h; }
__attribute__((weak)) void* g_td_receiver_owner = NULL;

// backend-emitted cache slots (C reference leg only; the .ast
// runtime owns g_td_jni_class_slots/g_td_jni_method_slots arrays)
#ifdef C_REF
void* __td_jni_class_0; void* __td_jni_method_0;
void* __td_jni_class_1; void* __td_jni_method_1;
void* __td_jni_class_2; void* __td_jni_method_2;
void* __td_jni_class_3; void* __td_jni_method_3;
void* __td_jni_class_4; void* __td_jni_method_4;
void* __td_jni_class_5; void* __td_jni_method_5;
void* __td_jni_class_6; void* __td_jni_method_6;
void* __td_jni_class_7; void* __td_jni_method_7;
void* __td_jni_class_8; void* __td_jni_method_8;
void* __td_jni_class_9; void* __td_jni_method_9;
void* __td_jni_class_10; void* __td_jni_method_10;
void* __td_jni_class_11; void* __td_jni_method_11;
void* __td_jni_class_12; void* __td_jni_method_12;
static void** slot_class[13] = {
  &__td_jni_class_0,&__td_jni_class_1,&__td_jni_class_2,&__td_jni_class_3,
  &__td_jni_class_4,&__td_jni_class_5,&__td_jni_class_6,&__td_jni_class_7,
  &__td_jni_class_8,&__td_jni_class_9,&__td_jni_class_10,&__td_jni_class_11,
  &__td_jni_class_12};
static void** slot_method[13] = {
  &__td_jni_method_0,&__td_jni_method_1,&__td_jni_method_2,&__td_jni_method_3,
  &__td_jni_method_4,&__td_jni_method_5,&__td_jni_method_6,&__td_jni_method_7,
  &__td_jni_method_8,&__td_jni_method_9,&__td_jni_method_10,
  &__td_jni_method_11,&__td_jni_method_12};
#endif

#ifdef C_REF
#include "td_ref_fragment.c"
#else
// .ast exports (static in C, global in the .ast object -- see report)
void* td_jni_table_fn(void*, int32_t);
void* td_jni_find_class(void*, const char*);
void* td_jni_new_global_ref(void*, void*);
void td_jni_delete_global_ref(void*, void*);
int td_jni_is_same_object(void*, void*, void*);
void* td_jni_get_method_id(void*, void*, const char*, const char*);
void* td_jni_get_static_method_id(void*, void*, const char*, const char*);
void* td_jni_get_static_field_id(void*, void*, const char*, const char*);
int32_t td_jni_get_static_int_field(void*, void*, void*);
void* td_jni_get_field_id(void*, void*, const char*, const char*);
int32_t td_jni_register_natives(void*, void*, const void*, int32_t);
void* td_jni_get_object_class(void*, void*);
void td_jni_set_long_field(void*, void*, void*, int64_t);
void* td_jni_get_object_field(void*, void*, void*);
int32_t td_jni_get_boolean_field(void*, void*, void*);
int32_t td_jni_get_byte_field(void*, void*, void*);
int32_t td_jni_get_char_field(void*, void*, void*);
int32_t td_jni_get_short_field(void*, void*, void*);
int32_t td_jni_get_int_field(void*, void*, void*);
int64_t td_jni_get_long_field(void*, void*, void*);
float td_jni_get_float_field(void*, void*, void*);
double td_jni_get_double_field(void*, void*, void*);
void td_jni_set_object_field(void*, void*, void*, void*);
void td_jni_set_boolean_field(void*, void*, void*, int32_t);
void td_jni_set_byte_field(void*, void*, void*, int32_t);
void td_jni_set_char_field(void*, void*, void*, int32_t);
void td_jni_set_short_field(void*, void*, void*, int32_t);
void td_jni_set_int_field(void*, void*, void*, int32_t);
void td_jni_set_float_field(void*, void*, void*, float);
void td_jni_set_double_field(void*, void*, void*, double);
int32_t td_jni_get_array_length(void*, void*);
void* td_jni_get_object_array_element(void*, void*, int32_t);
int32_t* td_jni_get_int_array_elements(void*, void*);
void td_jni_release_int_array_elements(void*, void*, int32_t*, int32_t);
void* td_jni_call_object_method(void*, void*, void*);
unsigned char td_jni_call_boolean_method(void*, void*, void*, void*);
unsigned char td_jni_call_boolean_method0(void*, void*, void*);
void td_jni_delete_local_ref(void*, void*);
void* td_jni_new_string_utf(void*, const char*);
void* td_jni_new_int_array(void*, int32_t);
void* td_jni_new_object0(void*, void*, void*);
void* td_jni_new_object1(void*, void*, void*, void*);
void* td_jni_new_object_long(void*, void*, void*, int64_t);
void* td_jni_new_object2(void*, void*, void*, void*, void*);
void* td_jni_new_object3(void*, void*, void*, void*, void*, int32_t);
void* td_jni_new_object_array(void*, int32_t, void*, void*);
void td_jni_set_object_array_element(void*, void*, int32_t, void*);
int32_t td_jni_call_int_method(void*, void*, void*, void*);
int32_t td_jni_call_int_method4(void*, void*, void*, void*, int32_t, void*, void*);
int32_t td_jni_call_int_method0(void*, void*, void*);
float td_jni_call_float_method(void*, void*, void*);
void td_jni_call_void_method(void*, void*, void*, void*, int32_t);
void td_jni_call_void_method0(void*, void*, void*);
void td_jni_call_void_method1(void*, void*, void*, void*);
void td_jni_call_void_method_int_object(void*, void*, void*, int32_t, void*);
void* td_jni_call_object_method2(void*, void*, void*, void*, void*);
void* td_jni_call_object_method3(void*, void*, void*, void*, void*, int32_t);
void* td_jni_call_object_method1(void*, void*, void*, void*);
void* td_jni_call_object_method_int(void*, void*, void*, int32_t);
void* td_jni_call_static_object_method(void*, void*, void*);
char* td_cstr_from_td(const TdString*);
int td_jni_check_exception(void*);
void td_jni_clear_exception(void*);
void td_jni_describe_exception(void*);
int td_jni_check_exception_logged(void*, const char*);
int td_dotted_equals_slashes(const char*, const char*);
int td_jni_failed(void*, void*, const char*);
char* td_jni_copy_string(void*, void*, int64_t*);
int32_t td_jni_read_static_int(void*, const char*, const char*);
#endif

// ---- fake JNI environment
static void* g_pending_exc = NULL;
static const char* g_exc_class_dotted = "java.io.IOException";
static int g_fail_find_class = 0;      // FindClass -> NULL + pending
static int g_fail_global_ref = 0;
static const char* g_fail_method = NULL; // Get*MethodID name -> NULL+pending
static int g_fail_get_chars = 0;
static int g_call_object_null = 0;     // CallObjectMethod -> NULL+pending

static void* make_jstring(const char* s) {
  char name[96];
  snprintf(name, sizeof(name), "jstr(%s)", s);
  void* t = token_for(name);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", s);
  return t;
}
static void* method_token(void* clazz, const char* name, const char* sig) {
  char buf[192];
  snprintf(buf, sizeof(buf), "mid(%s.%s%s)", sym(clazz), name, sig);
  void* t = token_for(buf);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", name);
  snprintf(as_token(t)->sig, sizeof(as_token(t)->sig), "%s", sig);
  return t;
}

static void* fake_FindClass(void* env, const char* name) {
  (void)env;
  printf("JNI FindClass(%s)\n", name);
  if (g_fail_find_class) {
    g_pending_exc = token_for("exc");
    return NULL;
  }
  char buf[128];
  snprintf(buf, sizeof(buf), "class(%s)", name);
  return token_for(buf);
}
static void* fake_ExceptionOccurred(void* env) {
  (void)env;
  printf("JNI ExceptionOccurred -> %s\n", sym(g_pending_exc));
  return g_pending_exc;
}
static void fake_ExceptionDescribe(void* env) {
  (void)env;
  printf("JNI ExceptionDescribe (pending=%s)\n", sym(g_pending_exc));
}
static void fake_ExceptionClear(void* env) {
  (void)env;
  printf("JNI ExceptionClear\n");
  g_pending_exc = NULL;
}
static void* fake_NewGlobalRef(void* env, void* obj) {
  (void)env;
  printf("JNI NewGlobalRef(%s)\n", sym(obj));
  if (g_fail_global_ref) {
    g_pending_exc = token_for("exc");
    return NULL;
  }
  char buf[128];
  snprintf(buf, sizeof(buf), "global(%s)", sym(obj));
  return token_for(buf);
}
static void fake_DeleteGlobalRef(void* env, void* obj) {
  (void)env; printf("JNI DeleteGlobalRef(%s)\n", sym(obj));
}
static void fake_DeleteLocalRef(void* env, void* obj) {
  (void)env; printf("JNI DeleteLocalRef(%s)\n", sym(obj));
}
static unsigned char fake_IsSameObject(void* env, void* a, void* b) {
  (void)env;
  printf("JNI IsSameObject(%s,%s)\n", sym(a), sym(b));
  // global(X) is the same object as X
  char buf[128];
  snprintf(buf, sizeof(buf), "global(%s)", sym(a));
  if (strcmp(sym(b), buf) == 0) return 1;
  snprintf(buf, sizeof(buf), "global(%s)", sym(b));
  if (strcmp(sym(a), buf) == 0) return 1;
  return a == b ? 1 : 0;
}
static void* fake_NewObject(void* env, void* clazz, void* method,
                            void* a0, void* a1, void* a2) {
  (void)env;
  printf("JNI NewObject(%s,%s,%s,%s,%s)\n", sym(clazz), sym(method),
         g_arity >= 1 ? sym_or_int(a0) : "-",
         g_arity >= 2 ? sym(a1) : "-",
         g_arity >= 3 ? sym_or_int(a2) : "-");
  return token_for("newObject");
}
static void* fake_GetObjectClass(void* env, void* obj) {
  (void)env;
  printf("JNI GetObjectClass(%s)\n", sym(obj));
  char buf[128];
  snprintf(buf, sizeof(buf), "classOf(%s)", sym(obj));
  return token_for(buf);
}
static void* get_mid_common(const char* what, void* clazz,
                            const char* name, const char* sig) {
  printf("JNI %s(%s,%s,%s)\n", what, sym(clazz), name, sig);
  if (g_fail_method && strcmp(g_fail_method, name) == 0) {
    g_pending_exc = token_for("exc");
    return NULL;
  }
  return method_token(clazz, name, sig);
}
static void* fake_GetMethodID(void* env, void* c, const char* n, const char* s) {
  (void)env; return get_mid_common("GetMethodID", c, n, s);
}
static void* fake_GetStaticMethodID(void* env, void* c, const char* n, const char* s) {
  (void)env; return get_mid_common("GetStaticMethodID", c, n, s);
}
static void* fake_CallObjectMethod(void* env, void* obj, void* method,
                                   void* a0, void* a1, void* a2) {
  (void)env;
  Token* m = as_token(method);
  const char* mname = m ? m->str : "?";
  int arity = g_arity >= 0 ? g_arity
              : (strcmp(mname, "loadClass") == 0 ? 1 : 0);
  printf("JNI CallObjectMethod(%s,%s,%s,%s,%s)\n", sym(obj), sym(method),
         arity >= 1 ? sym_or_int(a0) : "-",
         arity >= 2 ? sym(a1) : "-",
         arity >= 3 ? sym_or_int(a2) : "-");
  if (g_call_object_null) {
    g_pending_exc = token_for("exc");
    return NULL;
  }
  if (strcmp(mname, "getName") == 0) return make_jstring(g_exc_class_dotted);
  if (strcmp(mname, "getMessage") == 0) return make_jstring("boom msg");
  if (strcmp(mname, "getClassLoader") == 0) return token_for("loader");
  if (strcmp(mname, "loadClass") == 0) {
    Token* a = as_token(a0);
    char buf[256];
    snprintf(buf, sizeof(buf), "loadedClass(%s)", a ? a->str : "?");
    return token_for(buf);
  }
  return token_for("callObjectResult");
}
static unsigned char fake_CallBooleanMethod(void* env, void* obj, void* m, void* a) {
  (void)env;
  printf("JNI CallBooleanMethod(%s,%s,%s)\n", sym(obj), sym(m),
         g_arity >= 1 ? sym(a) : "-");
  return 200; // u8 passthrough check
}
static int32_t fake_CallIntMethod(void* env, void* obj, void* m,
                                  void* a0, void* a1, void* a2, void* a3) {
  (void)env;
  printf("JNI CallIntMethod(%s,%s,%s,%s,%s,%s)\n", sym(obj), sym(m),
         g_arity >= 1 ? sym(a0) : "-",
         g_arity >= 2 ? sym_or_int(a1) : "-",
         g_arity >= 3 ? sym(a2) : "-",
         g_arity >= 4 ? sym(a3) : "-");
  return 4242;
}
static float fake_CallFloatMethod(void* env, void* obj, void* m) {
  (void)env;
  printf("JNI CallFloatMethod(%s,%s)\n", sym(obj), sym(m));
  return 1.5f;
}
static void fake_CallVoidMethod(void* env, void* obj, void* m,
                                void* a0, void* a1) {
  (void)env;
  printf("JNI CallVoidMethod(%s,%s,%s,%s)\n", sym(obj), sym(m),
         g_arity >= 1 ? sym_or_int(a0) : "-",
         g_arity >= 2 ? sym_or_int(a1) : "-");
}
static void* fake_GetFieldID(void* env, void* c, const char* n, const char* s) {
  (void)env;
  printf("JNI GetFieldID(%s,%s,%s)\n", sym(c), n, s);
  char buf[160];
  snprintf(buf, sizeof(buf), "fid(%s.%s%s)", sym(c), n, s);
  return token_for(buf);
}
static void* fake_GetObjectField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetObjectField(%s,%s)\n", sym(o), sym(f));
  return token_for("fieldObject");
}
static int32_t fake_GetBooleanField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetBooleanField(%s,%s)\n", sym(o), sym(f)); return 1;
}
static int32_t fake_GetByteField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetByteField(%s,%s)\n", sym(o), sym(f)); return -5;
}
static int32_t fake_GetCharField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetCharField(%s,%s)\n", sym(o), sym(f)); return 0x4E2D;
}
static int32_t fake_GetShortField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetShortField(%s,%s)\n", sym(o), sym(f)); return -1234;
}
static int32_t fake_GetIntField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetIntField(%s,%s)\n", sym(o), sym(f)); return 777;
}
static int64_t fake_GetLongField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetLongField(%s,%s)\n", sym(o), sym(f));
  return -9876543210LL;
}
static float fake_GetFloatField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetFloatField(%s,%s)\n", sym(o), sym(f)); return 2.5f;
}
static double fake_GetDoubleField(void* env, void* o, void* f) {
  (void)env; printf("JNI GetDoubleField(%s,%s)\n", sym(o), sym(f)); return -0.25;
}
static void fake_SetObjectField(void* env, void* o, void* f, void* v) {
  (void)env; printf("JNI SetObjectField(%s,%s,%s)\n", sym(o), sym(f), sym(v));
}
static void fake_SetBooleanField(void* env, void* o, void* f, int32_t v) {
  (void)env; printf("JNI SetBooleanField(%s,%s,%d)\n", sym(o), sym(f), v);
}
static void fake_SetByteField(void* env, void* o, void* f, int32_t v) {
  (void)env; printf("JNI SetByteField(%s,%s,%d)\n", sym(o), sym(f), v);
}
static void fake_SetCharField(void* env, void* o, void* f, int32_t v) {
  (void)env; printf("JNI SetCharField(%s,%s,%d)\n", sym(o), sym(f), v);
}
static void fake_SetShortField(void* env, void* o, void* f, int32_t v) {
  (void)env; printf("JNI SetShortField(%s,%s,%d)\n", sym(o), sym(f), v);
}
static void fake_SetIntField(void* env, void* o, void* f, int32_t v) {
  (void)env; printf("JNI SetIntField(%s,%s,%d)\n", sym(o), sym(f), v);
}
static void fake_SetFloatField(void* env, void* o, void* f, float v) {
  uint32_t bits; memcpy(&bits, &v, 4);
  (void)env; printf("JNI SetFloatField(%s,%s,bits=%08x)\n", sym(o), sym(f), bits);
}
static void fake_SetDoubleField(void* env, void* o, void* f, double v) {
  uint64_t bits; memcpy(&bits, &v, 8);
  (void)env;
  printf("JNI SetDoubleField(%s,%s,bits=%016llx)\n", sym(o), sym(f),
         (unsigned long long)bits);
}
static void fake_SetLongField(void* env, void* o, void* f, int64_t v) {
  (void)env;
  printf("JNI SetLongField(%s,%s,%lld)\n", sym(o), sym(f), (long long)v);
}
static void* fake_GetStaticFieldID(void* env, void* c, const char* n, const char* s) {
  (void)env;
  printf("JNI GetStaticFieldID(%s,%s,%s)\n", sym(c), n, s);
  char buf[160];
  snprintf(buf, sizeof(buf), "sfid(%s.%s%s)", sym(c), n, s);
  return token_for(buf);
}
static int32_t fake_GetStaticIntField(void* env, void* c, void* f) {
  (void)env; printf("JNI GetStaticIntField(%s,%s)\n", sym(c), sym(f)); return 35;
}
static void* fake_CallStaticObjectMethod(void* env, void* c, void* m) {
  (void)env;
  printf("JNI CallStaticObjectMethod(%s,%s)\n", sym(c), sym(m));
  return token_for("staticObjectResult");
}
static void* fake_NewStringUTF(void* env, const char* s) {
  (void)env;
  printf("JNI NewStringUTF(%s)\n", s);
  return make_jstring(s);
}
static int32_t fake_GetStringUTFLength(void* env, void* jstr) {
  (void)env;
  Token* t = as_token(jstr);
  printf("JNI GetStringUTFLength(%s)\n", sym(jstr));
  return t ? (int32_t)strlen(t->str) : -1;
}
static const char* fake_GetStringUTFChars(void* env, void* jstr, unsigned char* is_copy) {
  (void)env;
  Token* t = as_token(jstr);
  printf("JNI GetStringUTFChars(%s,isCopy=%s)\n", sym(jstr),
         is_copy ? "set" : "null");
  if (g_fail_get_chars) return NULL;
  return t ? t->str : NULL;
}
static void fake_ReleaseStringUTFChars(void* env, void* jstr, const char* chars) {
  (void)env;
  printf("JNI ReleaseStringUTFChars(%s,%s)\n", sym(jstr), chars);
}
static int32_t fake_GetArrayLength(void* env, void* a) {
  (void)env; printf("JNI GetArrayLength(%s)\n", sym(a)); return 9;
}
static void* fake_NewObjectArray(void* env, int32_t len, void* cls, void* init) {
  (void)env;
  printf("JNI NewObjectArray(%d,%s,%s)\n", len, sym(cls), sym(init));
  return token_for("objectArray");
}
static void* fake_GetObjectArrayElement(void* env, void* a, int32_t i) {
  (void)env;
  printf("JNI GetObjectArrayElement(%s,%d)\n", sym(a), i);
  char buf[96];
  snprintf(buf, sizeof(buf), "elem%d", i);
  return token_for(buf);
}
static void fake_SetObjectArrayElement(void* env, void* a, int32_t i, void* v) {
  (void)env;
  printf("JNI SetObjectArrayElement(%s,%d,%s)\n", sym(a), i, sym(v));
}
static void* fake_NewIntArray(void* env, int32_t len) {
  (void)env;
  printf("JNI NewIntArray(%d)\n", len);
  return token_for("intArray");
}
static int32_t g_int_elems[3] = {11, 22, 33};
static int32_t* fake_GetIntArrayElements(void* env, void* a, unsigned char* is_copy) {
  (void)env;
  printf("JNI GetIntArrayElements(%s,isCopy=%s)\n", sym(a),
         is_copy ? "set" : "null");
  return g_int_elems;
}
static void fake_ReleaseIntArrayElements(void* env, void* a, int32_t* e, int32_t mode) {
  (void)env;
  printf("JNI ReleaseIntArrayElements(%s,elems=%s,mode=%d)\n", sym(a),
         e == g_int_elems ? "g_int_elems" : "other", mode);
}
static int32_t fake_RegisterNatives(void* env, void* clazz,
                                    const TdJNINativeMethod* methods,
                                    int32_t n) {
  (void)env;
  printf("JNI RegisterNatives(%s,n=%d", sym(clazz), n);
  for (int32_t i = 0; i < n; i++)
    printf(",[%s %s]", methods[i].name, methods[i].signature);
  printf(")\n");
  return 3;
}

static void* g_jni_table[233];
static void* g_env_cell; // holds table ptr, like JNIEnv*
static void build_jni_table(void) {
  memset(g_jni_table, 0, sizeof(g_jni_table));
  g_jni_table[6] = (void*)fake_FindClass;
  g_jni_table[15] = (void*)fake_ExceptionOccurred;
  g_jni_table[16] = (void*)fake_ExceptionDescribe;
  g_jni_table[17] = (void*)fake_ExceptionClear;
  g_jni_table[21] = (void*)fake_NewGlobalRef;
  g_jni_table[22] = (void*)fake_DeleteGlobalRef;
  g_jni_table[23] = (void*)fake_DeleteLocalRef;
  g_jni_table[24] = (void*)fake_IsSameObject;
  g_jni_table[28] = (void*)fake_NewObject;
  g_jni_table[31] = (void*)fake_GetObjectClass;
  g_jni_table[33] = (void*)fake_GetMethodID;
  g_jni_table[34] = (void*)fake_CallObjectMethod;
  g_jni_table[37] = (void*)fake_CallBooleanMethod;
  g_jni_table[49] = (void*)fake_CallIntMethod;
  g_jni_table[55] = (void*)fake_CallFloatMethod;
  g_jni_table[61] = (void*)fake_CallVoidMethod;
  g_jni_table[94] = (void*)fake_GetFieldID;
  g_jni_table[95] = (void*)fake_GetObjectField;
  g_jni_table[96] = (void*)fake_GetBooleanField;
  g_jni_table[97] = (void*)fake_GetByteField;
  g_jni_table[98] = (void*)fake_GetCharField;
  g_jni_table[99] = (void*)fake_GetShortField;
  g_jni_table[100] = (void*)fake_GetIntField;
  g_jni_table[101] = (void*)fake_GetLongField;
  g_jni_table[102] = (void*)fake_GetFloatField;
  g_jni_table[103] = (void*)fake_GetDoubleField;
  g_jni_table[104] = (void*)fake_SetObjectField;
  g_jni_table[105] = (void*)fake_SetBooleanField;
  g_jni_table[106] = (void*)fake_SetByteField;
  g_jni_table[107] = (void*)fake_SetCharField;
  g_jni_table[108] = (void*)fake_SetShortField;
  g_jni_table[109] = (void*)fake_SetIntField;
  g_jni_table[110] = (void*)fake_SetLongField;
  g_jni_table[111] = (void*)fake_SetFloatField;
  g_jni_table[112] = (void*)fake_SetDoubleField;
  g_jni_table[113] = (void*)fake_GetStaticMethodID;
  g_jni_table[114] = (void*)fake_CallStaticObjectMethod;
  g_jni_table[144] = (void*)fake_GetStaticFieldID;
  g_jni_table[150] = (void*)fake_GetStaticIntField;
  g_jni_table[167] = (void*)fake_NewStringUTF;
  g_jni_table[168] = (void*)fake_GetStringUTFLength;
  g_jni_table[169] = (void*)fake_GetStringUTFChars;
  g_jni_table[170] = (void*)fake_ReleaseStringUTFChars;
  g_jni_table[171] = (void*)fake_GetArrayLength;
  g_jni_table[172] = (void*)fake_NewObjectArray;
  g_jni_table[173] = (void*)fake_GetObjectArrayElement;
  g_jni_table[174] = (void*)fake_SetObjectArrayElement;
  g_jni_table[179] = (void*)fake_NewIntArray;
  g_jni_table[187] = (void*)fake_GetIntArrayElements;
  g_jni_table[195] = (void*)fake_ReleaseIntArrayElements;
  g_jni_table[215] = (void*)fake_RegisterNatives;
  g_env_cell = g_jni_table;
}

// ---- fake JavaVM
static int g_getenv_rc = 0;
static int g_attach_rc = 0;
static void* g_vm_table[8];
static void* g_vm_cell;
static int32_t fake_GetEnv(void* vm, void** env, int32_t version) {
  printf("VM GetEnv(vm=%s,version=0x%x) -> rc=%d\n",
         vm == (void*)&g_vm_cell ? "vm" : "other", version, g_getenv_rc);
  if (g_getenv_rc == 0) *env = &g_env_cell;
  return g_getenv_rc;
}
typedef struct { int32_t version; const char* name; void* group; } AttachArgs;
static int32_t fake_Attach(void* vm, void** env, void* args_) {
  AttachArgs* a = (AttachArgs*)args_;
  printf("VM AttachCurrentThread(vm=%s,version=0x%x,name=%s,group=%s) -> rc=%d\n",
         vm == (void*)&g_vm_cell ? "vm" : "other", a->version, a->name,
         a->group ? "set" : "null", g_attach_rc);
  if (g_attach_rc == 0) *env = &g_env_cell;
  return g_attach_rc;
}
static int32_t fake_Detach(void* vm) {
  printf("VM DetachCurrentThread(vm=%s)\n",
         vm == (void*)&g_vm_cell ? "vm" : "other");
  return 0;
}
static void build_vm_table(void) {
  memset(g_vm_table, 0, sizeof(g_vm_table));
  g_vm_table[4] = (void*)fake_Attach;
  g_vm_table[5] = (void*)fake_Detach;
  g_vm_table[6] = (void*)fake_GetEnv;
  g_vm_cell = g_vm_table;
}

static void reset_state(void) {
  g_pending_exc = NULL;
  g_fail_find_class = 0;
  g_fail_global_ref = 0;
  g_fail_method = NULL;
  g_fail_get_chars = 0;
  g_call_object_null = 0;
  g_getenv_rc = 0;
  g_attach_rc = 0;
  g_activity = NULL;
  g_arity = -1;
#ifdef C_REF
  g_td_java_vm = NULL;
  g_td_env = NULL;
  g_td_env_attached = 0;
  g_td_jni_cache_ready = 0;
  for (int i = 0; i < 13; i++) { *slot_class[i] = NULL; *slot_method[i] = NULL; }
#else
  td_test_reset_jni();
#endif
  td_set_last_jni_error(0);
}

#define P_PTR(name, expr) printf("CASE %s -> %s\n", name, sym(expr))
#define P_INT(name, expr) printf("CASE %s -> %lld\n", name, (long long)(expr))
#define P_VOID(name, expr) do { expr; printf("CASE %s -> void\n", name); } while (0)
static void p_f32(const char* name, float v) {
  uint32_t bits; memcpy(&bits, &v, 4);
  printf("CASE %s -> f32bits=%08x\n", name, bits);
}
static void p_f64(const char* name, double v) {
  uint64_t bits; memcpy(&bits, &v, 8);
  printf("CASE %s -> f64bits=%016llx\n", name, (unsigned long long)bits);
}

static void call_all_wrappers(void* env, const char* tag) {
  void* obj = token_for("obj");
  void* clazz = token_for("clazz");
  void* method = token_for("method");
  void* field = token_for("field");
  void* arg = token_for("arg");
  char name[128];
#define N(s) (snprintf(name, sizeof(name), "%s/%s", tag, s), name)
  P_PTR(N("find_class"), td_jni_find_class(env, "java/lang/String"));
  P_PTR(N("new_global_ref"), td_jni_new_global_ref(env, obj));
  P_VOID(N("delete_global_ref"), td_jni_delete_global_ref(env, obj));
  P_INT(N("is_same_object/self"), td_jni_is_same_object(env, obj, obj));
  P_INT(N("is_same_object/global"), td_jni_is_same_object(env, obj, token_for("global(obj)")));
  P_INT(N("is_same_object/other"), td_jni_is_same_object(env, obj, arg));
  P_PTR(N("get_method_id"), td_jni_get_method_id(env, clazz, "m", "()V"));
  P_PTR(N("get_static_method_id"), td_jni_get_static_method_id(env, clazz, "sm", "()V"));
  P_PTR(N("get_static_field_id"), td_jni_get_static_field_id(env, clazz, "F", "I"));
  P_INT(N("get_static_int_field"), td_jni_get_static_int_field(env, clazz, field));
  P_PTR(N("get_field_id"), td_jni_get_field_id(env, clazz, "f", "I"));
  {
    TdJNINativeMethod ms[2] = {{"n1", "()V", NULL}, {"n2", "(I)V", NULL}};
    P_INT(N("register_natives"), td_jni_register_natives(env, clazz, ms, 2));
  }
  P_PTR(N("get_object_class"), td_jni_get_object_class(env, obj));
  P_VOID(N("set_long_field"), td_jni_set_long_field(env, obj, field, -1234567890123LL));
  P_PTR(N("get_object_field"), td_jni_get_object_field(env, obj, field));
  P_INT(N("get_boolean_field"), td_jni_get_boolean_field(env, obj, field));
  P_INT(N("get_byte_field"), td_jni_get_byte_field(env, obj, field));
  P_INT(N("get_char_field"), td_jni_get_char_field(env, obj, field));
  P_INT(N("get_short_field"), td_jni_get_short_field(env, obj, field));
  P_INT(N("get_int_field"), td_jni_get_int_field(env, obj, field));
  P_INT(N("get_long_field"), td_jni_get_long_field(env, obj, field));
  p_f32(N("get_float_field"), td_jni_get_float_field(env, obj, field));
  p_f64(N("get_double_field"), td_jni_get_double_field(env, obj, field));
  P_VOID(N("set_object_field"), td_jni_set_object_field(env, obj, field, arg));
  P_VOID(N("set_boolean_field"), td_jni_set_boolean_field(env, obj, field, 1));
  P_VOID(N("set_byte_field"), td_jni_set_byte_field(env, obj, field, -5));
  P_VOID(N("set_char_field"), td_jni_set_char_field(env, obj, field, 0x4E2D));
  P_VOID(N("set_short_field"), td_jni_set_short_field(env, obj, field, -1234));
  P_VOID(N("set_int_field"), td_jni_set_int_field(env, obj, field, 777));
  P_VOID(N("set_float_field"), td_jni_set_float_field(env, obj, field, 2.5f));
  P_VOID(N("set_double_field"), td_jni_set_double_field(env, obj, field, -0.25));
  P_INT(N("get_array_length"), td_jni_get_array_length(env, obj));
  P_PTR(N("get_object_array_element"), td_jni_get_object_array_element(env, obj, 4));
  {
    int32_t* elems = td_jni_get_int_array_elements(env, obj);
    printf("CASE %s -> %s\n", N("get_int_array_elements"),
           elems == g_int_elems ? "g_int_elems" :
           elems ? "other" : "NULL");
    P_VOID(N("release_int_array_elements"),
           td_jni_release_int_array_elements(env, obj, elems, 2));
  }
  g_arity = 0; P_PTR(N("call_object_method"), td_jni_call_object_method(env, obj, method));
  g_arity = 1; P_INT(N("call_boolean_method"), td_jni_call_boolean_method(env, obj, method, arg));
  g_arity = 0; P_INT(N("call_boolean_method0"), td_jni_call_boolean_method0(env, obj, method));
  P_VOID(N("delete_local_ref"), td_jni_delete_local_ref(env, obj));
  P_PTR(N("new_string_utf"), td_jni_new_string_utf(env, "hello"));
  P_PTR(N("new_int_array"), td_jni_new_int_array(env, 3));
  g_arity = 0; P_PTR(N("new_object0"), td_jni_new_object0(env, clazz, method));
  g_arity = 1; P_PTR(N("new_object1"), td_jni_new_object1(env, clazz, method, arg));
  // new_object_long: fake reads a2 slot; value rides in a0 position
  g_arity = 1; P_PTR(N("new_object_long"), td_jni_new_object_long(env, clazz, method, 9876543210LL));
  g_arity = 2; P_PTR(N("new_object2"), td_jni_new_object2(env, clazz, method, arg, obj));
  g_arity = 3; P_PTR(N("new_object3"), td_jni_new_object3(env, clazz, method, arg, obj, 7));
  P_PTR(N("new_object_array"), td_jni_new_object_array(env, 5, clazz, arg));
  P_VOID(N("set_object_array_element"), td_jni_set_object_array_element(env, obj, 2, arg));
  g_arity = 1; P_INT(N("call_int_method"), td_jni_call_int_method(env, obj, method, arg));
  g_arity = 4; P_INT(N("call_int_method4"), td_jni_call_int_method4(env, obj, method, arg, 9, obj, clazz));
  g_arity = 0; P_INT(N("call_int_method0"), td_jni_call_int_method0(env, obj, method));
  p_f32(N("call_float_method"), td_jni_call_float_method(env, obj, method));
  g_arity = 2; P_VOID(N("call_void_method"), td_jni_call_void_method(env, obj, method, arg, 3));
  g_arity = 0; P_VOID(N("call_void_method0"), td_jni_call_void_method0(env, obj, method));
  g_arity = 1; P_VOID(N("call_void_method1"), td_jni_call_void_method1(env, obj, method, arg));
  g_arity = 2; P_VOID(N("call_void_method_int_object"), td_jni_call_void_method_int_object(env, obj, method, 8, arg));
  g_arity = 2; P_PTR(N("call_object_method2"), td_jni_call_object_method2(env, obj, method, arg, obj));
  g_arity = 3; P_PTR(N("call_object_method3"), td_jni_call_object_method3(env, obj, method, arg, obj, 6));
  g_arity = 1; P_PTR(N("call_object_method1"), td_jni_call_object_method1(env, obj, method, arg));
  g_arity = 1; P_PTR(N("call_object_method_int"), td_jni_call_object_method_int(env, obj, method, 5));
  P_PTR(N("call_static_object_method"), td_jni_call_static_object_method(env, clazz, method));
g_arity = -1;
#undef N
}

static int run_r3(void) {
  void* env = &g_env_cell;
  // table_fn itself
  printf("CASE table_fn/null-env -> %s\n",
         td_jni_table_fn(NULL, 6) ? "nonnull" : "NULL");
  {
    void* null_table_cell = NULL;
    printf("CASE table_fn/null-table -> %s\n",
           td_jni_table_fn(&null_table_cell, 6) ? "nonnull" : "NULL");
  }
  printf("CASE table_fn/findclass-slot -> %s\n",
         td_jni_table_fn(env, 6) == (void*)fake_FindClass ? "fake_FindClass" : "other");
  printf("CASE table_fn/empty-slot -> %s\n",
         td_jni_table_fn(env, 100) ? "nonnull" : "NULL");

  call_all_wrappers(env, "wrappers");
  call_all_wrappers(NULL, "null-env");
  {
    static void* empty_table[233];
    void* empty_cell = empty_table;
    call_all_wrappers(&empty_cell, "empty-table");
  }

  // exception helpers
  reset_state();
  td_set_last_jni_error(77);
  P_INT("check_exception/none", td_jni_check_exception(env));
  P_INT("last_error/untouched", td_last_jni_error());
  g_pending_exc = token_for("exc");
  P_INT("check_exception/pending", td_jni_check_exception(env));
  P_INT("last_error/generic", td_last_jni_error());
  P_INT("pending/cleared", g_pending_exc != NULL);
  td_set_last_jni_error(55);
  g_pending_exc = token_for("exc");
  P_VOID("clear_exception/pending", td_jni_clear_exception(env));
  P_INT("last_error/kept-after-clear", td_last_jni_error());
  P_VOID("clear_exception/none", td_jni_clear_exception(env));
  P_VOID("describe_exception/none", td_jni_describe_exception(env));
  P_INT("last_error/describe-sets-1", td_last_jni_error());
  g_pending_exc = token_for("exc");
  P_INT("check_logged/pending", td_jni_check_exception_logged(env, "some call"));
  P_INT("check_logged/none", td_jni_check_exception_logged(env, "some call"));
  P_INT("failed/null-no-exc", td_jni_failed(env, NULL, "lookup X"));
  P_INT("failed/value-no-exc", td_jni_failed(env, token_for("obj"), "lookup X"));
  g_pending_exc = token_for("exc");
  P_INT("failed/value-with-exc", td_jni_failed(env, token_for("obj"), "lookup X"));
  g_pending_exc = token_for("exc");
  P_INT("failed/null-with-exc", td_jni_failed(env, NULL, "lookup X"));

  // dotted vs slashes
  P_INT("dotted/eq", td_dotted_equals_slashes("java.io.IOException", "java/io/IOException"));
  P_INT("dotted/neq", td_dotted_equals_slashes("java.io.IOException", "java/io/FileNotFound"));
  P_INT("dotted/prefix", td_dotted_equals_slashes("java.io", "java/io/IOException"));
  P_INT("dotted/null-a", td_dotted_equals_slashes(NULL, "x"));
  P_INT("dotted/null-b", td_dotted_equals_slashes("x", NULL));
  P_INT("dotted/empty", td_dotted_equals_slashes("", ""));

  // exception_code mapping
  {
    TdExceptionMapping maps[3] = {
      {"java/lang/NullPointerException", 10},
      {NULL, 11},
      {"java/io/IOException", 42},
    };
    reset_state();
    td_set_last_jni_error(77);
    P_INT("exception_code/none", td_jni_exception_code(env, maps, 3));
    P_INT("exception_code/none-last", td_last_jni_error());
    g_pending_exc = token_for("exc");
    g_exc_class_dotted = "java.io.IOException";
    P_INT("exception_code/mapped", td_jni_exception_code(env, maps, 3));
    P_INT("exception_code/mapped-last", td_last_jni_error());
    g_pending_exc = token_for("exc");
    g_exc_class_dotted = "java.lang.RuntimeException";
    P_INT("exception_code/unmapped", td_jni_exception_code(env, maps, 3));
    g_pending_exc = token_for("exc");
    g_fail_method = "getName";
    P_INT("exception_code/getname-fails", td_jni_exception_code(env, maps, 3));
    g_fail_method = NULL;
    g_pending_exc = token_for("exc");
    g_call_object_null = 1;
    P_INT("exception_code/getname-null", td_jni_exception_code(env, maps, 3));
    g_call_object_null = 0;
    g_pending_exc = token_for("exc");
    g_fail_get_chars = 1;
    P_INT("exception_code/chars-null", td_jni_exception_code(env, maps, 3));
    g_fail_get_chars = 0;
    P_INT("exception_code/null-env", td_jni_exception_code(NULL, maps, 3));
  }

  // copy_string / cstr_from_td
  {
    int64_t len = -1;
    char* s = td_jni_copy_string(env, make_jstring("copy me"), &len);
    printf("CASE copy_string -> %s len=%lld\n", s ? s : "NULL", (long long)len);
    free(s);
    s = td_jni_copy_string(env, make_jstring("x"), NULL);
    printf("CASE copy_string/no-len-out -> %s\n", s ? s : "NULL");
    free(s);
    printf("CASE copy_string/null-env -> %s\n",
           td_jni_copy_string(NULL, make_jstring("x"), &len) ? "nonnull" : "NULL");
    TdString ts = {NULL, 5, "hello world"};
    s = td_cstr_from_td(&ts);
    printf("CASE cstr_from_td -> %s\n", s ? s : "NULL");
    free(s);
    TdString ts2 = {NULL, -3, "abc"};
    s = td_cstr_from_td(&ts2);
    printf("CASE cstr_from_td/neg-len -> [%s]\n", s ? s : "NULL");
    free(s);
    printf("CASE cstr_from_td/null -> %s\n", td_cstr_from_td(NULL) ? "nonnull" : "NULL");
    TdString ts3 = {NULL, 3, NULL};
    printf("CASE cstr_from_td/null-data -> %s\n", td_cstr_from_td(&ts3) ? "nonnull" : "NULL");
  }

  // log_code_call_fail / exception
  P_VOID("log_code_call_fail/1", td_log_code_call_fail("m1", 1));
  P_VOID("log_code_call_fail/2", td_log_code_call_fail("m2", 2));
  P_VOID("log_code_call_fail/other", td_log_code_call_fail(NULL, 9));

  // env / OnLoad / cache: no VM
  reset_state();
  P_PTR("env/no-vm", td_jni_env());
  P_VOID("init_cache/no-vm", td_jni_init_cache());
  P_PTR("cached_class/0-empty", td_jni_cached_class(0));
  P_PTR("cached_class/-1", td_jni_cached_class(-1));
  P_PTR("cached_class/13", td_jni_cached_class(13));
  P_PTR("cached_method/12-empty", td_jni_cached_method(12));
  P_VOID("detach/not-attached", td_jni_detach_current_thread());
  P_VOID("log_code_call_exception/no-env", td_log_code_call_exception("m", "()V"));

  // OnLoad happy path: GetEnv ok, 13 slots filled
  reset_state();
  P_INT("onload/rc", JNI_OnLoad(&g_vm_cell, NULL));
  for (int i = 0; i < 13; i++) {
#ifdef C_REF
    void* raw_class = *slot_class[i];
    void* raw_method = *slot_method[i];
#else
    // .ast leg: slot storage is the runtime-owned pointer arrays
    // (slim 2026-12-14), read raw to keep the accessor-vs-storage
    // agreement check the __td_jni_class_<n> form had.
    extern void* g_td_jni_class_slots[13];
    extern void* g_td_jni_method_slots[13];
    void* raw_class = g_td_jni_class_slots[i];
    void* raw_method = g_td_jni_method_slots[i];
#endif
    printf("CASE cache/slot%d class=%s method=%s rawclass=%s rawmethod=%s\n",
           i, sym(td_jni_cached_class(i)), sym(td_jni_cached_method(i)),
           sym(raw_class), sym(raw_method));
  }
  P_VOID("init_cache/idempotent", td_jni_init_cache());
  P_PTR("env/cached", td_jni_env() == &g_env_cell ? token_for("env") : NULL);
  P_VOID("detach/getenv-thread", td_jni_detach_current_thread());
  P_PTR("env/still-cached", td_jni_env() == &g_env_cell ? token_for("env") : NULL);

  // log_code_call_exception with env
  g_pending_exc = NULL;
  P_VOID("log_code_call_exception/none", td_log_code_call_exception("m", "()V"));
  g_pending_exc = token_for("exc");
  g_exc_class_dotted = "java.io.IOException";
  P_VOID("log_code_call_exception/pending", td_log_code_call_exception("m", "()V"));
  g_pending_exc = token_for("exc");
  g_fail_method = "getMessage";
  P_VOID("log_code_call_exception/no-message", td_log_code_call_exception(NULL, NULL));
  g_fail_method = NULL;

  // read_static_int + load_app_class (env cached from OnLoad)
  P_INT("read_static_int/ok", td_jni_read_static_int(env, "android/os/Build$VERSION", "SDK_INT"));
  g_fail_find_class = 1;
  P_INT("read_static_int/findclass-fails", td_jni_read_static_int(env, "x/Y", "F"));
  g_fail_find_class = 0;
  P_PTR("load_app_class/null", td_jni_load_app_class(NULL));
  P_PTR("load_app_class/empty", td_jni_load_app_class(""));
  P_PTR("load_app_class/no-activity", td_jni_load_app_class("com.example.Foo"));
  g_activity = token_for("activity");
  P_PTR("load_app_class/ok", td_jni_load_app_class("com.example.Foo"));
  g_fail_method = "loadClass";
  P_PTR("load_app_class/loadclass-missing", td_jni_load_app_class("com.example.Foo"));
  g_fail_method = NULL;
  g_activity = NULL;
  g_arity = -1;

  // reset, then GetEnv detached -> attach -> detach
  reset_state();
  P_PTR("cache/after-reset", td_jni_cached_class(0));
  g_getenv_rc = -2;
  P_INT("onload/attach-path-rc", JNI_OnLoad(&g_vm_cell, NULL));
  P_PTR("cache/slot0-after-attach", td_jni_cached_class(0));
  P_VOID("detach/attached", td_jni_detach_current_thread());
  // env cleared by detach; next env() re-runs GetEnv+attach
  P_PTR("env/reattach", td_jni_env() == &g_env_cell ? token_for("env") : NULL);
  P_VOID("detach/attached-again", td_jni_detach_current_thread());

  // GetEnv version error + attach failure -> no env, cache skipped
  reset_state();
  g_getenv_rc = -3;
  g_attach_rc = -1;
  P_INT("onload/no-env-rc", JNI_OnLoad(&g_vm_cell, NULL));
  P_PTR("cache/no-env-slot0", td_jni_cached_class(0));
  // retry after failure: cache_ready must still be clear
  g_getenv_rc = 0;
  g_attach_rc = 0;
  P_VOID("init_cache/retry", td_jni_init_cache());
  P_PTR("cache/retry-slot12", td_jni_cached_class(12));

  // VM table NULL
  reset_state();
  {
    void* null_vm_cell = NULL;
    P_INT("onload/null-vm-table-rc", JNI_OnLoad(&null_vm_cell, NULL));
  }
  printf("R3 DONE\n");
  return 0;
}

static int run_r3_panic(const char* mode) {
  reset_state();
  if (strcmp(mode, "r3-panic-findclass") == 0) g_fail_find_class = 1;
  if (strcmp(mode, "r3-panic-global") == 0) g_fail_global_ref = 1;
  if (strcmp(mode, "r3-panic-method") == 0) g_fail_method = "post";
  printf("CASE panic-mode %s start\n", mode);
  fflush(stdout);
  JNI_OnLoad(&g_vm_cell, NULL);
  printf("CASE panic-mode %s SURVIVED (unexpected)\n", mode);
  return 0;
}

// ---- R4
static int64_t handler_a(void* h, int64_t a0, int64_t a1, int64_t a2,
                         int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
  printf("HANDLER a handle=%s args=%lld,%lld,%lld,%lld,%lld,%lld,%lld\n",
         sym(h), (long long)a0, (long long)a1, (long long)a2,
         (long long)a3, (long long)a4, (long long)a5, (long long)a6);
  return 1000 + a0;
}
static int64_t handler_b(void* h, int64_t a0, int64_t a1, int64_t a2,
                         int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
  (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
  printf("HANDLER b handle=%s arg0=%lld\n", sym(h), (long long)a0);
  return 2000 + a0;
}
static TdString* make_td_string(const char* s) {
  TdString* t = malloc(sizeof(TdString));
  t->vtable = NULL;
  t->len = (int64_t)strlen(s);
  t->data = s;
  return t;
}
static void* make_pack(int64_t n, const int64_t* vals) {
  TdArray* a = malloc(sizeof(TdArray) + sizeof(int64_t) * 16);
  a->vtable = NULL;
  a->len = n;
  int64_t* e = (int64_t*)a->elems;
  for (int i = 0; i < 16; i++) e[i] = vals ? vals[i] : 0;
  return a;
}

static int run_r4(void) {
  void* h1 = token_for("handle1");
  void* h2 = token_for("handle2");
  TdString* cls_a = make_td_string("ClassA");
  TdString* cls_b = make_td_string("ClassB");
  int64_t vals[16] = {10, 20, 30, 40, 50, 60, 70, 80, 90};
  void* pack3 = make_pack(3, vals);
  void* pack9 = make_pack(9, vals);
  void* pack_neg = make_pack(-2, vals);
  void* pack0 = make_pack(0, vals);

  P_INT("has_handler/empty", td_event_has_handler(h1, 1));
  P_INT("has_handler/null", td_event_has_handler(NULL, 1));
  g_bridge_completed = 0;
  P_INT("fire/no-handler", td_event_fire(h1, 1, pack3));
  P_INT("fire/null-handle", td_event_fire(NULL, 1, pack3));

  P_VOID("register/null-handle", td_event_register(NULL, cls_a, 1, (void*)handler_a));
  P_VOID("register/null-fn", td_event_register(h1, cls_a, 1, NULL));
  P_INT("has_handler/after-nulls", td_event_has_handler(h1, 1));

  // events 1..19 on h1/ClassA -> handler_a
  for (int ev = 1; ev <= 19; ev++) {
    td_event_register(h1, cls_a, ev, (void*)handler_a);
    printf("CASE has_handler/ev%d -> %d\n", ev, td_event_has_handler(h1, ev));
  }
  P_INT("fire/ev1-pack3", td_event_fire(h1, 1, pack3));
  P_INT("fire/ev19-pack9-clamped", td_event_fire(h1, 19, pack9));
  P_INT("fire/ev2-null-args", td_event_fire(h1, 2, NULL));
  P_INT("fire/ev3-neg-pack", td_event_fire(h1, 3, pack_neg));
  P_INT("fire/ev4-pack0", td_event_fire(h1, 4, pack0));
  P_INT("fire/ev0-unregistered", td_event_fire(h1, 0, pack3));
  P_INT("fire/ev20-unregistered", td_event_fire(h1, 20, pack3));
  P_INT("fire/other-handle", td_event_fire(h2, 1, pack3));

  // seq: same (handle,event) different class -> latest wins;
  // re-registering the older key makes it latest again (upsert+seq)
  td_event_register(h1, cls_b, 1, (void*)handler_b);
  P_INT("fire/seq-latest-b", td_event_fire(h1, 1, pack3));
  td_event_register(h1, cls_a, 1, (void*)handler_a);
  P_INT("fire/seq-upsert-a-latest", td_event_fire(h1, 1, pack3));
  td_event_register(h1, cls_b, 1, (void*)handler_b);
  P_INT("fire/seq-upsert-b-latest", td_event_fire(h1, 1, pack3));

  // NULL class name / empty name / non-NUL-terminated name bytes
  td_event_register(h2, NULL, 5, (void*)handler_a);
  P_INT("fire/null-class", td_event_fire(h2, 5, pack3));
  TdString empty = {NULL, 0, NULL};
  td_event_register(h2, &empty, 5, (void*)handler_b);
  P_INT("fire/empty-class-upserts-null", td_event_fire(h2, 5, pack3));
  TdString partial = {NULL, 6, "ClassAXYZ"};
  td_event_register(h2, &partial, 6, (void*)handler_a);
  P_INT("fire/partial-name", td_event_fire(h2, 6, pack3));
  TdString neglen = {NULL, -1, "ClassA"};
  td_event_register(h2, &neglen, 7, (void*)handler_b);
  P_INT("fire/neg-len-name", td_event_fire(h2, 7, pack3));

  // bridge hook ordering / drain conditions
  g_bridge_completed = 1;
  g_on_ui = 1;
  P_INT("fire/bridge-completed-ui", td_event_fire(h1, 1, pack3));
  g_on_ui = 0;
  P_INT("fire/bridge-completed-not-ui", td_event_fire(h1, 1, pack3));
  g_bridge_completed = 2;
  g_on_ui = 1;
  P_INT("fire/bridge-no-handler-completed", td_event_fire(h2, 99, pack3));
  g_bridge_completed = 0;
  printf("R4 DONE\n");
  return 0;
}

static int run_r4_full(void) {
  void* h = token_for("handleFull");
  char buf[32];
  for (int i = 0; i < 256; i++) {
    snprintf(buf, sizeof(buf), "Cls%d", i);
    TdString* s = make_td_string(strdup(buf));
    td_event_register(h, s, 1, (void*)handler_a);
  }
  printf("CASE full/registered-256 has=%d\n", td_event_has_handler(h, 1));
  // upsert existing key while full: must succeed
  TdString* again = make_td_string("Cls0");
  td_event_register(h, again, 1, (void*)handler_b);
  printf("CASE full/upsert-existing ok\n");
  int64_t vals[16] = {1};
  void* pack = make_pack(1, vals);
  printf("CASE full/fire-latest -> %lld\n",
         (long long)td_event_fire(h, 1, pack));
  // 257th distinct key: panic
  printf("CASE full/register-257th start\n");
  fflush(stdout);
  TdString* extra = make_td_string("Cls256");
  td_event_register(h, extra, 1, (void*)handler_a);
  printf("CASE full/register-257th SURVIVED (unexpected)\n");
  return 0;
}

int main(int argc, char** argv) {
  build_jni_table();
  build_vm_table();
  const char* mode = argc > 1 ? argv[1] : "r3";
  if (strcmp(mode, "r3") == 0) return run_r3();
  if (strncmp(mode, "r3-panic", 8) == 0) return run_r3_panic(mode);
  if (strcmp(mode, "r4") == 0) return run_r4();
  if (strcmp(mode, "r4-full") == 0) return run_r4_full();
  fprintf(stderr, "unknown mode %s\n", mode);
  return 2;
}
