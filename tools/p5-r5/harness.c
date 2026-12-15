// P5 R5 differential harness. One main, two builds:
//   C reference:  gcc -DC_REF harness.c [libandroid_stub.c]
//                 (includes the extracted td_runtime.c fragment;
//                 stub linked = success leg, omitted = weak-NULL
//                 missing leg, variant = partial leg)
//   .ast version: aarch64 gcc harness.c -ltd_r5 (R3+R4+R5
//                 amalgamated), qemu-aarch64; libandroid.so stub
//                 on LD_LIBRARY_PATH = probe success leg, absent =
//                 missing leg, variant dir = partial leg.
// Same input sequence both sides; transcripts (stub libandroid
// calls + fake-JNI calls + td_log lines + CASE results, pointers
// symbolic) must diff empty per mode.
//
// Android-only C call sites (td_log_file_init_from_context in
// td_input_init / td_activity_init) are simulated on the C side by
// calling the extracted function at the same point the __ANDROID__
// guard would; the .ast single form calls it unconditionally.
// Callback-slot identity is checked against dlsym'd addresses of
// the named runtime functions (the .so definitions, not PLT stubs).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <dlfcn.h>
#include <pthread.h>

#include "td_runtime.h"
#include "td_jni_cache.h"

// ---- cross-batch stubs (R1/R2/R6/R7 stand-ins, identical both sides)
void* td_alloc(int64_t size) {
  if (size <= 0) size = 1;
  return malloc((size_t)size);
}
TdArray* td_array_new(int64_t elem_size, int64_t len) {
  if (elem_size <= 0 || len < 0) return NULL;
  TdArray* a = (TdArray*)calloc(1, 16 + (size_t)(elem_size * len));
  if (a) a->len = len;
  return a;
}
static void print_log_line(int is_warn, const char* msg) {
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
static void td_log_file_open(const char* dir) {
  printf("LOGFILE open dir=%s\n", dir);
  fflush(stdout);
}
#else
void td_log(int is_warn, const char* msg) { print_log_line(is_warn, msg); }
void td_rt_log_file_open(const char* dir) {
  printf("LOGFILE open dir=%s\n", dir);
  fflush(stdout);
}
void* td_rt_at(void* p, int64_t off) { return (char*)p + off; }
int64_t td_rt_load_i32(const void* p) {
  int32_t v;
  memcpy(&v, p, 4);
  return v;
}
void td_panic(const char* kind, int32_t file_id, int32_t line) {
  fprintf(stderr, "TieDirect panic: %s at file %d:%d\n", kind,
          (int)file_id, (int)line);
  fflush(stderr);
  abort();
}
void td_panic_alloc(int32_t file_id, int32_t line) {
  td_panic("allocation failed", file_id, line);
}
#endif
int td_bridge_complete(void* handle, int32_t event_no, void* args) {
  printf("BRIDGE complete handle=%d event=%d args=%s -> 0\n",
         handle ? *(int32_t*)handle : -1, (int)event_no,
         args ? "pack" : "null");
  fflush(stdout);
  return 0;
}
int32_t td_task_on_ui_thread(void) { return 1; }
int32_t td_task_drain_ui_resumes(void) { return 0; }
#ifdef C_REF
static void td_task_record_ui_thread(void) {
#else
void td_task_record_ui_thread(void) {
#endif
  printf("TASK record_ui_thread\n");
  fflush(stdout);
}
#ifdef C_REF
static void td_task_ui_attach_looper(void* looper) {
#else
void td_task_ui_attach_looper(void* looper) {
#endif
  printf("TASK ui_attach_looper looper=%d\n",
         looper ? *(int32_t*)looper : -1);
  fflush(stdout);
}
#ifdef C_REF
static void td_bridge_fail_handle(void* handle) {
#else
void td_bridge_fail_handle(void* handle) {
#endif
  printf("BRIDGE fail_handle handle=%d\n",
         handle ? *(int32_t*)handle : -1);
  fflush(stdout);
}
void td_test_set_ui_post_fn(TdUiPostFn fn) {
  printf("TASK set_ui_post_fn %s\n", fn ? "nonnull" : "NULL");
  fflush(stdout);
}
void td_register_carrier_natives(void) {
  printf("R7 register_carrier_natives\n");
  fflush(stdout);
}
#ifdef C_REF
static void td_register_js_methods(void) {
#else
void td_register_js_methods_maybe(void) {
#endif
  printf("R7 register_js_methods\n");
  fflush(stdout);
}
void td_unregister_receiver(void* activity_obj);
void td_js_interface_release_all(void) {
  printf("R7 js_interface_release_all\n");
  fflush(stdout);
}
/* R8: td_test_reset_jni calls both reset halves; the R7 half is
   stubbed here (R5 half is the real one under test, and vice versa
   in the R7 differential). */
void td_rt_reset_jni_r7(void) {}
static void td_receiver_clear_state(void) {
  printf("R7 receiver_clear_state\n");
  fflush(stdout);
}

// R7-owned globals (contract names; R7 will define them).
void* g_td_receiver_owner = NULL;
#ifndef C_REF
int32_t g_td_carrier_natives_registered = 0;
int32_t g_td_js_methods_registered = 0;
void* g_td_js_interfaces[16];
int32_t g_td_js_interface_count = 0;
#else
static void* g_td_js_interfaces[16];
static int32_t g_td_js_interface_count = 0;
#endif

// backend-emitted cache slots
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

// ---- symbolic tokens for fake JNI refs
typedef struct {
  char name[128];
  char str[160];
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

#ifdef C_REF
#include "td_ref_fragment.c"
#else
// .ast exports used directly (some static in C)
void td_on_destroy(void*);
void td_on_destroy_host(void*);
int32_t td_input_fns_available(void);
int32_t td_native_window_fns_available(void);
void td_log_file_init_from_context(void*, void*);
#endif
void td_unregister_receiver(void* activity_obj) {
  printf("R7 unregister_receiver activity=%s\n", sym(activity_obj));
  fflush(stdout);
}

// ---- fake JNI environment
static void* g_pending_exc = NULL;
static const char* g_fail_method = NULL;  // GetMethodID name -> NULL+exc
static const char* g_files_path = "/data/files";
static int32_t g_key_action = 0, g_key_code = 0, g_motion_action = 0;
static float g_motion_x = 0, g_motion_y = 0;
static int g_exc_on_call_int = 0;    // CallIntMethod leaves exception
static int g_exc_on_call_float = 0;  // first CallFloatMethod leaves exc
static int g_global_ref_fail = 0;

static void* make_jstring(const char* s) {
  char name[160];
  snprintf(name, sizeof(name), "jstr(%s)", s);
  void* t = token_for(name);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", s);
  return t;
}
static void* method_token(void* clazz, const char* name, const char* sig) {
  char buf[256];
  snprintf(buf, sizeof(buf), "mid(%s.%s%s)", sym(clazz), name, sig);
  void* t = token_for(buf);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", name);
  snprintf(as_token(t)->sig, sizeof(as_token(t)->sig), "%s", sig);
  return t;
}

static void* fake_FindClass(void* env, const char* name) {
  (void)env;
  printf("JNI FindClass(%s)\n", name);
  fflush(stdout);
  char buf[160];
  snprintf(buf, sizeof(buf), "class(%s)", name);
  return token_for(buf);
}
static void* fake_ExceptionOccurred(void* env) {
  (void)env;
  printf("JNI ExceptionOccurred -> %s\n", sym(g_pending_exc));
  fflush(stdout);
  return g_pending_exc;
}
static void fake_ExceptionDescribe(void* env) {
  (void)env;
  printf("JNI ExceptionDescribe\n");
  fflush(stdout);
}
static void fake_ExceptionClear(void* env) {
  (void)env;
  printf("JNI ExceptionClear\n");
  fflush(stdout);
  g_pending_exc = NULL;
}
static void* fake_NewGlobalRef(void* env, void* obj) {
  (void)env;
  printf("JNI NewGlobalRef(%s)\n", sym(obj));
  fflush(stdout);
  if (g_global_ref_fail) return NULL;
  char buf[160];
  snprintf(buf, sizeof(buf), "global(%s)", sym(obj));
  return token_for(buf);
}
static void fake_DeleteGlobalRef(void* env, void* obj) {
  (void)env;
  printf("JNI DeleteGlobalRef(%s)\n", sym(obj));
  fflush(stdout);
}
static void fake_DeleteLocalRef(void* env, void* obj) {
  (void)env;
  printf("JNI DeleteLocalRef(%s)\n", sym(obj));
  fflush(stdout);
}
static int fake_IsSameObject(void* env, void* a, void* b) {
  (void)env;
  // Model local/global refs to one object: strip global(...) wrap.
  char na[160], nb[160];
  snprintf(na, sizeof(na), "%s", sym(a));
  snprintf(nb, sizeof(nb), "%s", sym(b));
  const char* pa = na, *pb = nb;
  if (strncmp(pa, "global(", 7) == 0) { pa += 7; na[strlen(na) - 1] = 0; }
  if (strncmp(pb, "global(", 7) == 0) { pb += 7; nb[strlen(nb) - 1] = 0; }
  int same = (a == NULL && b == NULL) ||
             (a != NULL && b != NULL && strcmp(pa, pb) == 0);
  printf("JNI IsSameObject(%s,%s) -> %d\n", sym(a), sym(b), same);
  fflush(stdout);
  return same;
}
static void* fake_NewObject(void* env, void* clazz, void* mid, void* arg) {
  (void)env;
  printf("JNI NewObject(%s,%s,%s)\n", sym(clazz), sym(mid), sym(arg));
  fflush(stdout);
  return token_for("handlerLocal");
}
static void* fake_GetObjectClass(void* env, void* obj) {
  (void)env;
  printf("JNI GetObjectClass(%s)\n", sym(obj));
  fflush(stdout);
  char buf[160];
  snprintf(buf, sizeof(buf), "classOf(%s)", sym(obj));
  return token_for(buf);
}
static void* fake_GetMethodID(void* env, void* clazz, const char* name,
                              const char* sig) {
  (void)env;
  printf("JNI GetMethodID(%s,%s,%s)\n", sym(clazz), name, sig);
  fflush(stdout);
  if (g_fail_method && strcmp(g_fail_method, name) == 0) {
    g_pending_exc = token_for("exc");
    return NULL;
  }
  return method_token(clazz, name, sig);
}
static void* fake_GetStaticMethodID(void* env, void* clazz,
                                    const char* name, const char* sig) {
  (void)env;
  printf("JNI GetStaticMethodID(%s,%s,%s)\n", sym(clazz), name, sig);
  fflush(stdout);
  return method_token(clazz, name, sig);
}
static void* fake_CallObjectMethod(void* env, void* obj, void* mid) {
  (void)env;
  Token* m = as_token(mid);
  printf("JNI CallObjectMethod(%s,%s)\n", sym(obj), sym(mid));
  fflush(stdout);
  if (m && strcmp(m->str, "getFilesDir") == 0)
    return token_for("file");
  if (m && strcmp(m->str, "getAbsolutePath") == 0)
    return make_jstring(g_files_path);
  return token_for("callObjectResult");
}
static void* fake_CallStaticObjectMethod(void* env, void* clazz,
                                         void* mid) {
  (void)env;
  Token* m = as_token(mid);
  printf("JNI CallStaticObjectMethod(%s,%s)\n", sym(clazz), sym(mid));
  fflush(stdout);
  if (m && strcmp(m->str, "getMainLooper") == 0)
    return token_for("mainLooper");
  return token_for("callStaticResult");
}
static int32_t fake_CallIntMethod(void* env, void* obj, void* mid) {
  (void)env;
  Token* m = as_token(mid);
  printf("JNI CallIntMethod(%s,%s)\n", sym(obj), sym(mid));
  fflush(stdout);
  if (g_exc_on_call_int) {
    g_exc_on_call_int = 0;
    g_pending_exc = token_for("exc");
  }
  if (m && strcmp(m->str, "getAction") == 0) {
    // MotionEvent.getAction (cache slot) vs KeyEvent.getAction:
    // distinguished by the event token name.
    if (strstr(sym(obj), "motion")) return g_motion_action;
    return g_key_action;
  }
  if (m && strcmp(m->str, "getKeyCode") == 0) return g_key_code;
  return 0;
}
static float fake_CallFloatMethod(void* env, void* obj, void* mid) {
  (void)env;
  Token* m = as_token(mid);
  printf("JNI CallFloatMethod(%s,%s)\n", sym(obj), sym(mid));
  fflush(stdout);
  if (g_exc_on_call_float) {
    g_exc_on_call_float = 0;
    g_pending_exc = token_for("exc");
  }
  if (m && strcmp(m->str, "getX") == 0) return g_motion_x;
  if (m && strcmp(m->str, "getY") == 0) return g_motion_y;
  return 0;
}
static void fake_CallVoidMethod(void* env, void* obj, void* mid) {
  (void)env;
  printf("JNI CallVoidMethod(%s,%s)\n", sym(obj), sym(mid));
  fflush(stdout);
}
static void* fake_GetFieldID(void* env, void* clazz, const char* name,
                             const char* sig) {
  (void)env;
  printf("JNI GetFieldID(%s,%s,%s)\n", sym(clazz), name, sig);
  fflush(stdout);
  if (g_fail_method && strcmp(g_fail_method, name) == 0) {
    g_pending_exc = token_for("exc");
    return NULL;
  }
  return method_token(clazz, name, sig);
}
static void fake_SetLongField(void* env, void* obj, void* fid,
                              int64_t value) {
  (void)env;
  printf("JNI SetLongField(%s,%s,handle=%d)\n", sym(obj), sym(fid),
         value ? *(int32_t*)(intptr_t)value : -1);
  fflush(stdout);
}
static void* fake_NewStringUTF(void* env, const char* s) {
  (void)env;
  printf("JNI NewStringUTF(%s)\n", s);
  fflush(stdout);
  return make_jstring(s);
}
static int32_t fake_GetStringUTFLength(void* env, void* jstr) {
  (void)env;
  Token* t = as_token(jstr);
  printf("JNI GetStringUTFLength(%s)\n", sym(jstr));
  fflush(stdout);
  return t ? (int32_t)strlen(t->str) : 0;
}
static const char* fake_GetStringUTFChars(void* env, void* jstr,
                                          void* is_copy) {
  (void)env; (void)is_copy;
  Token* t = as_token(jstr);
  printf("JNI GetStringUTFChars(%s)\n", sym(jstr));
  fflush(stdout);
  return t ? t->str : "";
}
static void fake_ReleaseStringUTFChars(void* env, void* jstr,
                                       const char* chars) {
  (void)env; (void)chars;
  printf("JNI ReleaseStringUTFChars(%s)\n", sym(jstr));
  fflush(stdout);
}

static void* g_env_table[233];
static void* g_env_cell;
static void* g_vm_table[8];
static void* g_vm_cell;
static int32_t fake_GetEnv(void* vm, void** out, int32_t version) {
  printf("VM GetEnv(vm=%s,version=%d)\n",
         vm == (void*)&g_vm_cell ? "vm" : "other", (int)version);
  fflush(stdout);
  *out = &g_env_cell;
  return 0;
}
static int32_t fake_Attach(void* vm, void** out, void* args) {
  (void)args;
  printf("VM AttachCurrentThread(vm=%s)\n",
         vm == (void*)&g_vm_cell ? "vm" : "other");
  fflush(stdout);
  *out = &g_env_cell;
  return 0;
}
static int32_t fake_Detach(void* vm) {
  printf("VM DetachCurrentThread(vm=%s)\n",
         vm == (void*)&g_vm_cell ? "vm" : "other");
  fflush(stdout);
  return 0;
}
static void build_tables(void) {
  memset(g_env_table, 0, sizeof(g_env_table));
  g_env_table[6] = (void*)fake_FindClass;
  g_env_table[15] = (void*)fake_ExceptionOccurred;
  g_env_table[16] = (void*)fake_ExceptionDescribe;
  g_env_table[17] = (void*)fake_ExceptionClear;
  g_env_table[21] = (void*)fake_NewGlobalRef;
  g_env_table[22] = (void*)fake_DeleteGlobalRef;
  g_env_table[23] = (void*)fake_DeleteLocalRef;
  g_env_table[24] = (void*)fake_IsSameObject;
  g_env_table[28] = (void*)fake_NewObject;
  g_env_table[31] = (void*)fake_GetObjectClass;
  g_env_table[33] = (void*)fake_GetMethodID;
  g_env_table[34] = (void*)fake_CallObjectMethod;
  g_env_table[49] = (void*)fake_CallIntMethod;
  g_env_table[55] = (void*)fake_CallFloatMethod;
  g_env_table[61] = (void*)fake_CallVoidMethod;
  g_env_table[94] = (void*)fake_GetFieldID;
  g_env_table[110] = (void*)fake_SetLongField;
  g_env_table[113] = (void*)fake_GetStaticMethodID;
  g_env_table[114] = (void*)fake_CallStaticObjectMethod;
  g_env_table[167] = (void*)fake_NewStringUTF;
  g_env_table[168] = (void*)fake_GetStringUTFLength;
  g_env_table[169] = (void*)fake_GetStringUTFChars;
  g_env_table[170] = (void*)fake_ReleaseStringUTFChars;
  g_env_cell = g_env_table;
  memset(g_vm_table, 0, sizeof(g_vm_table));
  g_vm_table[4] = (void*)fake_Attach;
  g_vm_table[5] = (void*)fake_Detach;
  g_vm_table[6] = (void*)fake_GetEnv;
  g_vm_cell = g_vm_table;
}

// ---- libandroid stub control (present legs only)
typedef void (*StubResetFn)(void);
typedef void (*StubPushFn)(int32_t, int32_t, int32_t, double, double,
                           int32_t);
typedef void (*StubVoidFn)(void);
typedef void (*StubIntFn)(int32_t);
typedef void (*StubWindowFn)(int32_t, int32_t, int32_t, int32_t,
                             int32_t, int32_t, int32_t);
static StubResetFn stub_reset_fn;
static StubPushFn stub_push_fn;
static StubVoidFn stub_push_null_fn, stub_dump_fn;
static StubIntFn stub_looper_fn;
static StubWindowFn stub_window_fn;
static void resolve_stub(void) {
  void* h = dlopen("libandroid.so", RTLD_NOW);
  if (!h) h = RTLD_DEFAULT;
  stub_reset_fn = (StubResetFn)dlsym(h, "td_stub_reset");
  stub_push_fn = (StubPushFn)dlsym(h, "td_stub_push");
  stub_push_null_fn = (StubVoidFn)dlsym(h, "td_stub_push_null");
  stub_dump_fn = (StubVoidFn)dlsym(h, "td_stub_dump_pixels");
  stub_looper_fn = (StubIntFn)dlsym(h, "td_stub_set_looper");
  stub_window_fn = (StubWindowFn)dlsym(h, "td_stub_set_window");
}
static void stub_reset(void) { if (stub_reset_fn) stub_reset_fn(); }
static void stub_push(int32_t type, int32_t action, int32_t code,
                      double x, double y, int32_t pre) {
  if (stub_push_fn) stub_push_fn(type, action, code, x, y, pre);
}
static void stub_push_null(void) {
  if (stub_push_null_fn) stub_push_null_fn();
}
static void stub_dump(void) { if (stub_dump_fn) stub_dump_fn(); }
static void stub_looper(int32_t mode) {
  if (stub_looper_fn) stub_looper_fn(mode);
}
static void stub_window(int32_t w, int32_t h, int32_t fmt, int32_t stride,
                        int32_t lock_rc, int32_t bits_null,
                        int32_t geom_rc) {
  if (stub_window_fn)
    stub_window_fn(w, h, fmt, stride, lock_rc, bits_null, geom_rc);
}

// ---- scenario helpers
#define P_INT(name, expr) \
  printf("CASE %s -> %lld\n", name, (long long)(expr)); fflush(stdout)
#define P_PTR(name, expr) \
  printf("CASE %s -> %s\n", name, sym(expr)); fflush(stdout)
#define P_VOID(name, expr) \
  do { expr; printf("CASE %s -> void\n", name); fflush(stdout); } while (0)

// ANativeActivity layout: callbacks@0 vm@8 env@16 clazz@24 ... the
// fake puts id where callbacks belongs for the stub's oid(); the
// harness therefore builds the struct by byte offsets instead.
static unsigned char g_activity_buf[80];
static void* g_callbacks[16];
static void make_activity(void* vm, void* clazz, int with_callbacks) {
  memset(g_activity_buf, 0, sizeof(g_activity_buf));
  *(int32_t*)g_activity_buf = 77;  // stub oid() reads first int32
  // callbacks pointer overlaps id field in this fake only when the
  // runtime reads it; keep them separate: use a second buffer whose
  // first 8 bytes are the callbacks pointer and teach oid() via a
  // wrapper object is impossible, so store id in callbacks[0] slot
  // sentinel instead and accept finish printing the low bits.
  (void)with_callbacks;
  memcpy(g_activity_buf, &(void*){g_callbacks}, 8);
  memcpy(g_activity_buf + 8, &vm, 8);
  void* env = &g_env_cell;
  memcpy(g_activity_buf + 16, &env, 8);
  memcpy(g_activity_buf + 24, &clazz, 8);
  for (int i = 0; i < 16; i++)
    g_callbacks[i] = (void*)(intptr_t)(0x5000 + i * 16);
}
static void* activity_ptr(void) { return g_activity_buf; }

static const char* slot_classify(void* slot, const char* expect_name,
                                 int index) {
  void* expect = dlsym(RTLD_DEFAULT, expect_name);
  if (slot == expect && expect) return "expected";
  if (slot == (void*)(intptr_t)(0x5000 + index * 16)) return "sentinel";
  return "other";
}
static void print_slots(void) {
  static const char* names[16] = {
      "onStart", "onResume", "onSaveInstanceState", "onPause",
      "onStop", "onDestroy", "onWindowFocusChanged",
      "onNativeWindowCreated", "onNativeWindowResized",
      "onNativeWindowRedrawNeeded", "onNativeWindowDestroyed",
      "onInputQueueCreated", "onInputQueueDestroyed",
      "onContentRectChanged", "onConfigurationChanged", "onLowMemory"};
  static const char* expect[16] = {
      "", "", "", "", "", "td_on_destroy_host", "",
      "td_on_native_window_created", "",
      "td_on_native_window_redraw_needed",
      "td_on_native_window_destroyed", "td_on_input_queue_created",
      "td_on_input_queue_destroyed", "", "", ""};
  for (int i = 0; i < 16; i++) {
    const char* cls = i == 5
        ? (g_callbacks[i] == (void*)(intptr_t)(0x5000 + i * 16)
               ? "sentinel" : "destroy-shim")
        : expect[i][0]
        ? slot_classify(g_callbacks[i], expect[i], i)
        : (g_callbacks[i] == (void*)(intptr_t)(0x5000 + i * 16)
               ? "sentinel" : "other");
    printf("SLOT %s %s\n", names[i], cls);
  }
  fflush(stdout);
}

static int64_t handler_fn(void* handle, int64_t a0, int64_t a1,
                          int64_t a2, int64_t a3, int64_t a4,
                          int64_t a5, int64_t a6) {
  printf("HANDLER handle=%d args=%lld,%lld,%lld,%lld,%lld,%lld,%lld\n",
         handle ? *(int32_t*)handle : -1, (long long)a0, (long long)a1,
         (long long)a2, (long long)a3, (long long)a4, (long long)a5,
         (long long)a6);
  fflush(stdout);
  return 42;
}
static void register_handler(void* handle, int32_t event_no) {
  TdString name;
  name.vtable = NULL;
  name.len = 4;
  name.data = "Main";
  td_event_register(handle, &name, event_no, (void*)handler_fn);
}

static void reset_all(void) {
  g_pending_exc = NULL;
  g_fail_method = NULL;
  g_files_path = "/data/files";
  g_key_action = g_key_code = g_motion_action = 0;
  g_motion_x = g_motion_y = 0;
  g_exc_on_call_int = g_exc_on_call_float = 0;
  g_global_ref_fail = 0;
  g_td_receiver_owner = NULL;
  td_test_reset_jni();
  td_test_reset_activity();
  stub_reset();
  printf("RESET done\n");
  fflush(stdout);
}

// Android-guard simulation for the C side (see header comment).
static void maybe_log_init_input(void* clazz) {
#ifdef C_REF
  if (clazz) {
    void* env = td_jni_env();
    if (env) td_log_file_init_from_context(env, clazz);
  }
#else
  (void)clazz;
#endif
}
static void do_input_init(const char* name, void* clazz) {
  td_input_init(activity_ptr());
  maybe_log_init_input(clazz);
  printf("CASE %s -> void\n", name);
  fflush(stdout);
}
static void maybe_log_init_activity(void* env, void* activity) {
#ifdef C_REF
  if (env && activity) td_log_file_init_from_context(env, activity);
#else
  (void)env; (void)activity;
#endif
}

static int32_t g_handle1 = 101, g_handle2 = 102, g_handle3 = 103;
static int32_t g_queue1 = 201, g_queue2 = 202;
static int32_t g_window1 = 301, g_window2 = 302;

static void run_present(void) {
  void* clazz = token_for("activityClazz");
  void* activity_obj = token_for("activityObj");

  // -- td_input_init: full native carrier wiring
  reset_all();
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("input_init", clazz);
  print_slots();
  P_PTR("jobject/native", td_activity_jobject());
  P_INT("input_fns", td_input_fns_available());
  P_INT("window_fns", td_native_window_fns_available());

  // -- window lifecycle: geometry ok (format becomes RGBA_8888)
  stub_window(4, 3, 4, 6, 0, 0, 0);
  P_VOID("window_created", td_on_native_window_created(activity_ptr(),
                                                       &g_window1));
  stub_dump();
  P_INT("native_window/is1", td_native_window() == &g_window1);
  P_VOID("window_redraw", td_on_native_window_redraw_needed(
                              activity_ptr(), &g_window2));
  P_INT("native_window/is2", td_native_window() == &g_window2);
  P_VOID("window_destroyed/other",
         td_on_native_window_destroyed(activity_ptr(), &g_window1));
  P_INT("native_window/still2", td_native_window() == &g_window2);
  P_VOID("window_destroyed/same",
         td_on_native_window_destroyed(activity_ptr(), &g_window2));
  P_INT("native_window/null", td_native_window() == NULL);
  P_VOID("window_created/null",
         td_on_native_window_created(activity_ptr(), NULL));
  P_VOID("window_redraw/null",
         td_on_native_window_redraw_needed(activity_ptr(), NULL));
  P_VOID("window_destroyed/null",
         td_on_native_window_destroyed(activity_ptr(), NULL));

  // -- first-frame formats (geometry fails: format stays as set)
  const int fmts[5] = {1, 2, 3, 4, 99};
  for (int i = 0; i < 5; i++) {
    char name[64];
    snprintf(name, sizeof(name), "window_format/%d", fmts[i]);
    stub_window(3, 2, fmts[i], 5, 0, 0, -1);
    P_VOID(name, td_on_native_window_created(activity_ptr(), &g_window1));
    stub_dump();
  }
  stub_window(0, 3, 1, 6, 0, 0, -1);
  P_VOID("window/bad_width",
         td_on_native_window_created(activity_ptr(), &g_window1));
  stub_window(4, -2, 1, 6, 0, 0, -1);
  P_VOID("window/bad_height",
         td_on_native_window_created(activity_ptr(), &g_window1));
  stub_window(4, 3, 1, 6, -5, 0, -1);
  P_VOID("window/lock_fail",
         td_on_native_window_created(activity_ptr(), &g_window1));
  stub_window(4, 3, 1, 6, 0, 1, -1);
  P_VOID("window/bits_null",
         td_on_native_window_created(activity_ptr(), &g_window1));

  // -- input queue attach/detach + pump chain
  register_handler(&g_handle1, TD_EVENT_KEY_DOWN);
  register_handler(&g_handle1, TD_EVENT_KEY_UP);
  register_handler(&g_handle1, TD_EVENT_TOUCH_DOWN);
  register_handler(&g_handle1, TD_EVENT_TOUCH_MOVE);
  // TOUCH_UP deliberately unsubscribed on handle1.
  td_set_activity_handle(&g_handle1);
  P_INT("activity_handle/is1", td_activity_handle() == &g_handle1);
  stub_looper(0);
  P_VOID("queue_created/thread",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  stub_push(1, 0, 29, 0, 0, 0);        // key down A
  stub_push(1, 1, 29, 0, 0, 0);        // key up A
  stub_push(1, 2, 29, 0, 0, 0);        // key multiple: unconsumed
  stub_push(2, 0, 0, 10.9, 20.1, 0);   // touch down
  stub_push(2, 0x102, 0, -3.7, 5.5, 0);  // touch move, ptr idx byte
  stub_push(2, 1, 0, 1, 2, 0);         // touch up unsubscribed
  stub_push(2, 3, 0, 1, 2, 0);         // touch cancel: no event
  stub_push(3, 0, 0, 0, 0, 0);         // other type
  stub_push(1, 0, 30, 0, 0, 1);        // pre-dispatched key
  stub_push(2, 0, 0, 7, 8, 1);         // pre-dispatched motion
  P_INT("pump/drain", td_on_input(0, 1, NULL));
  // NULL event breaks the drain; the next event waits for next pump.
  stub_push_null();
  stub_push(1, 0, 31, 0, 0, 0);
  P_INT("pump/null_break", td_on_input(0, 1, NULL));
  P_INT("pump/after_null", td_on_input(0, 1, NULL));
  // BACK down finishes once; second BACK consumed without finish.
  stub_push(1, 0, 4, 0, 0, 0);
  stub_push(1, 0, 4, 0, 0, 0);
  stub_push(1, 1, 4, 0, 0, 0);  // BACK up dispatches as key up
  P_INT("pump/back", td_on_input(0, 1, NULL));
  P_VOID("queue_destroyed/other",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue2));
  P_INT("pump/after_destroy_other", td_on_input(0, 1, NULL));
  P_VOID("queue_destroyed/same",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));
  P_INT("pump/no_queue", td_on_input(0, 1, NULL));
  P_VOID("queue_created/null",
         td_on_input_queue_created(activity_ptr(), NULL));
  P_VOID("queue_destroyed/null",
         td_on_input_queue_destroyed(activity_ptr(), NULL));
  // Looper prepare path and both-NULL path.
  stub_looper(1);
  P_VOID("queue_created/prepare",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  P_VOID("queue_destroyed/prepare",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));
  stub_looper(2);
  P_VOID("queue_created/no_looper",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  stub_push(1, 0, 32, 0, 0, 0);
  P_INT("pump/queue_stored_no_looper", td_on_input(0, 1, NULL));
  P_VOID("queue_destroyed/no_looper",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));
  stub_looper(0);

  // -- second instance: BACK guard resets (D-INT-64)
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("input_init/second", clazz);
  P_VOID("queue_created/second",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  stub_push(1, 0, 4, 0, 0, 0);
  P_INT("pump/back_second", td_on_input(0, 1, NULL));
  P_VOID("queue_destroyed/second",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));

  // -- td_input_init edges: NULL, no VM, no callbacks, no clazz
  reset_all();
  P_VOID("input_init/null", td_input_init(NULL));
  make_activity(NULL, clazz, 1);
  do_input_init("input_init/no_vm", clazz);
  print_slots();
  reset_all();
  make_activity(&g_vm_cell, NULL, 1);
  do_input_init("input_init/no_clazz", NULL);
  P_PTR("jobject/no_clazz", td_activity_jobject());
  reset_all();
  make_activity(&g_vm_cell, clazz, 1);
  memcpy(g_activity_buf, &(void*){NULL}, 8);
  do_input_init("input_init/no_callbacks", clazz);
  // log-init failure shapes via input_init
  reset_all();
  g_fail_method = "getFilesDir";
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("input_init/filesdir_fail", clazz);
  reset_all();
  g_files_path = "relative/path";
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("input_init/relative_path", clazz);

  // -- Activity carrier: td_activity_init + dispatchers
  reset_all();
  P_INT("activity_init/null_env", td_activity_init(NULL, activity_obj));
  maybe_log_init_activity(NULL, activity_obj);
  P_INT("activity_init/null_act",
        td_activity_init(&g_env_cell, NULL));
  maybe_log_init_activity(&g_env_cell, NULL);
  maybe_log_init_activity(&g_env_cell, activity_obj);
  P_INT("activity_init/no_vm",
        td_activity_init(&g_env_cell, activity_obj));
  // JNI_OnLoad saves the VM (Activity path), then init succeeds.
  P_INT("jni_onload", JNI_OnLoad(&g_vm_cell, NULL));
  maybe_log_init_activity(&g_env_cell, activity_obj);
  P_INT("activity_init/ok", td_activity_init(&g_env_cell, activity_obj));
  P_PTR("jobject/activity", td_activity_jobject());
  P_PTR("ui_handler", td_ui_handler());
  void* activity_obj2 = token_for("activityObj2");
  maybe_log_init_activity(&g_env_cell, activity_obj2);
  P_INT("activity_init/second",
        td_activity_init(&g_env_cell, activity_obj2));
  P_PTR("jobject/activity2", td_activity_jobject());
  P_PTR("ui_handler/reused", td_ui_handler());
  g_global_ref_fail = 1;
  maybe_log_init_activity(&g_env_cell, activity_obj);
  P_INT("activity_init/global_fail",
        td_activity_init(&g_env_cell, activity_obj));
  g_global_ref_fail = 0;
  P_PTR("jobject/after_global_fail", td_activity_jobject());

  // set_activity_handle on the Activity carrier
  P_VOID("set_handle/activity", td_set_activity_handle(&g_handle2));
  g_fail_method = "mNativeHandle";
  P_VOID("set_handle/fid_fail", td_set_activity_handle(&g_handle2));
  g_fail_method = NULL;
  P_VOID("set_handle/null", td_set_activity_handle(NULL));
  P_INT("activity_handle/null", td_activity_handle() == NULL);
  td_set_activity_handle(&g_handle2);

  // Java touch/key dispatch (handle 0 falls back to activity handle)
  register_handler(&g_handle2, TD_EVENT_TOUCH_DOWN);
  register_handler(&g_handle2, TD_EVENT_KEY_DOWN);
  void* motion_ev = token_for("motionEvent");
  void* key_ev = token_for("keyEvent");
  g_motion_action = 0; g_motion_x = 12.9f; g_motion_y = -4.2f;
  P_INT("touch/down", td_on_touch_event(&g_env_cell, clazz, 0, motion_ev));
  g_motion_action = 1;
  P_INT("touch/up_unsubscribed",
        td_on_touch_event(&g_env_cell, clazz, 0, motion_ev));
  g_motion_action = 3;
  P_INT("touch/cancel", td_on_touch_event(&g_env_cell, clazz, 0,
                                          motion_ev));
  P_INT("touch/null_env", td_on_touch_event(NULL, clazz, 0, motion_ev));
  P_INT("touch/null_event",
        td_on_touch_event(&g_env_cell, clazz, 0, NULL));
  g_motion_action = 0;
  g_exc_on_call_int = 1;  // getAction throws: action reads 0 (down)
  P_INT("touch/action_exc",
        td_on_touch_event(&g_env_cell, clazz, 0, motion_ev));
  g_exc_on_call_float = 1;  // getX throws: fy stays 0
  P_INT("touch/x_exc", td_on_touch_event(&g_env_cell, clazz, 0,
                                         motion_ev));
  g_fail_method = "getX";
  P_INT("touch/getx_lookup_fail",
        td_on_touch_event(&g_env_cell, clazz, 0, motion_ev));
  g_fail_method = NULL;
  g_key_action = 0; g_key_code = 29;
  P_INT("key/down", td_on_key_event(&g_env_cell, clazz, 0, key_ev));
  g_key_action = 1;
  P_INT("key/up_unsubscribed",
        td_on_key_event(&g_env_cell, clazz, 0, key_ev));
  g_key_action = 2;
  P_INT("key/multiple", td_on_key_event(&g_env_cell, clazz, 0, key_ev));
  P_INT("key/null_env", td_on_key_event(NULL, clazz, 0, key_ev));
  g_key_action = 0; g_key_code = 4;
  P_INT("key/back", td_on_key_event(&g_env_cell, clazz, 0, key_ev));
  P_INT("key/back_again", td_on_key_event(&g_env_cell, clazz, 0, key_ev));
  g_exc_on_call_int = 1;  // getAction throws: action/code read 0
  P_INT("key/action_exc", td_on_key_event(&g_env_cell, clazz, 0, key_ev));

  // -- destroy teardown via the wired onDestroy slot + direct entry
  reset_all();
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("destroy/input_init", clazz);
  td_set_activity_handle(&g_handle3);
  g_td_receiver_owner = clazz;
  typedef void (*DestroyFn)(void*);
  DestroyFn on_destroy = (DestroyFn)g_callbacks[5];
  P_VOID("destroy/owner", on_destroy(activity_ptr()));
  P_INT("destroy/handle_cleared", td_activity_handle() == NULL);
  td_set_activity_handle(&g_handle3);
  g_td_receiver_owner = token_for("otherOwner");
  P_VOID("destroy/other_owner", on_destroy(activity_ptr()));
  P_INT("destroy/handle_kept_or_cleared",
        td_activity_handle() == NULL);
  g_td_receiver_owner = NULL;
  P_VOID("destroy/no_owner", on_destroy(activity_ptr()));
  P_VOID("destroy/null_activity", on_destroy(NULL));
  P_VOID("activity_destroy",
         td_activity_destroy(&g_env_cell, clazz, clazz));

  // -- td_test_reset_jni carrier half + td_test_reset_activity
  reset_all();
  P_INT("reset/jni_onload", JNI_OnLoad(&g_vm_cell, NULL));
  maybe_log_init_activity(&g_env_cell, activity_obj);
  P_INT("reset/activity_init",
        td_activity_init(&g_env_cell, activity_obj));
  P_PTR("reset/ui_before", td_ui_handler());
#ifdef C_REF
  g_td_carrier_natives_registered = 7;
  g_td_js_methods_registered = 9;
#else
  g_td_carrier_natives_registered = 7;
  g_td_js_methods_registered = 9;
#endif
  g_td_js_interfaces[0] = token_for("js0");
  g_td_js_interfaces[1] = token_for("js1");
  g_td_js_interface_count = 2;
  td_set_activity_handle(&g_handle1);
  P_VOID("reset/jni", td_test_reset_jni());
  P_PTR("reset/ui_after", td_ui_handler());
#ifdef C_REF
  P_INT("reset/carrier_guard", g_td_carrier_natives_registered);
  P_INT("reset/js_guard", g_td_js_methods_registered);
#else
  P_INT("reset/carrier_guard", g_td_carrier_natives_registered);
  P_INT("reset/js_guard", g_td_js_methods_registered);
#endif
  P_INT("reset/js_count", g_td_js_interface_count);
  P_INT("reset/js_entries_null",
        g_td_js_interfaces[0] == NULL && g_td_js_interfaces[1] == NULL);
  P_PTR("reset/jobject_kept", td_activity_jobject());
  P_INT("reset/handle_kept", td_activity_handle() == &g_handle1);
  P_VOID("reset/activity", td_test_reset_activity());
  P_PTR("reset/jobject_cleared", td_activity_jobject());
  P_INT("reset/handle_cleared", td_activity_handle() == NULL);
  // BACK guard cleared by reset_activity: key BACK finishes again
  // through the Activity path after a fresh init.
  P_INT("reset/jni_onload2", JNI_OnLoad(&g_vm_cell, NULL));
  maybe_log_init_activity(&g_env_cell, activity_obj);
  P_INT("reset/activity_init2",
        td_activity_init(&g_env_cell, activity_obj));
  g_key_action = 0; g_key_code = 4;
  P_INT("reset/back_after", td_on_key_event(&g_env_cell, clazz, 0,
                                            key_ev));
}

static void run_missing(void) {
  void* clazz = token_for("activityClazz");
  void* activity_obj = token_for("activityObj");
  reset_all();
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("missing/input_init", clazz);
  print_slots();
  P_INT("missing/input_fns", td_input_fns_available());
  P_INT("missing/window_fns", td_native_window_fns_available());
  P_VOID("missing/queue_created",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  P_INT("missing/pump", td_on_input(0, 1, NULL));
  P_VOID("missing/queue_destroyed",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));
  P_VOID("missing/window_created",
         td_on_native_window_created(activity_ptr(), &g_window1));
  P_INT("missing/native_window", td_native_window() == &g_window1);
  P_VOID("missing/window_redraw",
         td_on_native_window_redraw_needed(activity_ptr(), &g_window2));
  P_VOID("missing/window_destroyed",
         td_on_native_window_destroyed(activity_ptr(), &g_window2));
  // Activity carrier still works without libandroid; BACK finishes
  // through JNI (the native finish symbol is absent -- see the
  // documented widening in td_runtime_r5.ast; C host would call
  // through the NULL weak symbol, so that path is not driven here).
  reset_all();
  P_INT("missing/jni_onload", JNI_OnLoad(&g_vm_cell, NULL));
  maybe_log_init_activity(&g_env_cell, activity_obj);
  P_INT("missing/activity_init",
        td_activity_init(&g_env_cell, activity_obj));
  P_PTR("missing/jobject", td_activity_jobject());
  void* key_ev = token_for("keyEvent");
  g_key_action = 0; g_key_code = 4;
  P_INT("missing/key_back", td_on_key_event(&g_env_cell, clazz, 0,
                                            key_ev));
}

static void run_partial(void) {
  // AMotionEvent_getY absent: input family unavailable, window ok.
  void* clazz = token_for("activityClazz");
  reset_all();
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("partial/input_init", clazz);
  P_INT("partial/input_fns", td_input_fns_available());
  P_INT("partial/window_fns", td_native_window_fns_available());
  P_VOID("partial/queue_created",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  P_INT("partial/pump", td_on_input(0, 1, NULL));
  P_VOID("partial/queue_destroyed",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));
  stub_window(4, 3, 4, 6, 0, 0, 0);
  P_VOID("partial/window_created",
         td_on_native_window_created(activity_ptr(), &g_window1));
  stub_dump();
}

static void run_noformat(void) {
  // getFormat/setBuffersGeometry absent: no geometry log, frame
  // still drawn in the window's own format.
  void* clazz = token_for("activityClazz");
  reset_all();
  make_activity(&g_vm_cell, clazz, 1);
  do_input_init("noformat/input_init", clazz);
  P_INT("noformat/input_fns", td_input_fns_available());
  P_INT("noformat/window_fns", td_native_window_fns_available());
  stub_window(3, 2, 4, 5, 0, 0, 0);
  P_VOID("noformat/window_created",
         td_on_native_window_created(activity_ptr(), &g_window1));
  stub_dump();
  P_VOID("noformat/queue_created",
         td_on_input_queue_created(activity_ptr(), &g_queue1));
  register_handler(&g_handle1, TD_EVENT_KEY_DOWN);
  td_set_activity_handle(&g_handle1);
  stub_push(1, 0, 29, 0, 0, 0);
  P_INT("noformat/pump", td_on_input(0, 1, NULL));
  P_VOID("noformat/queue_destroyed",
         td_on_input_queue_destroyed(activity_ptr(), &g_queue1));
}

int main(int argc, char** argv) {
  build_tables();
  resolve_stub();
  const char* mode = argc > 1 ? argv[1] : "present";
  if (strcmp(mode, "present") == 0) run_present();
  else if (strcmp(mode, "missing") == 0) run_missing();
  else if (strcmp(mode, "partial") == 0) run_partial();
  else if (strcmp(mode, "noformat") == 0) run_noformat();
  else {
    fprintf(stderr, "unknown mode %s\n", mode);
    return 2;
  }
  printf("DONE %s\n", mode);
  return 0;
}
