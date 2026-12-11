// P5 R7 differential harness. One main, two builds:
//   C reference:  gcc -DC_REF (extracted td_runtime.c fragment:
//                 R3/R4 ranges + R7 ranges, statics visible)
//   .ast version: aarch64 gcc -DAST_BUILD, amalgamated r3+r4+r7 .so,
//                 qemu-aarch64. Same inputs; fake-JNIEnv transcript +
//                 logs + stub calls + results must diff empty.
// Cross-batch stubs (R1/R2/R5/R6) are identical both sides.
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <pthread.h>
#include "td_runtime.h"
#include "td_jni_cache.h"

static const char* sym(void* p);
static void print_log_line(int is_warn, const char* msg) {
  printf("LOG %s ", is_warn ? "warn" : "info");
  for (const char* p = msg; *p; p++) {
    if (p[0] == '0' && p[1] == 'x' &&
        ((p[2] >= '0' && p[2] <= '9') || (p[2] >= 'a' && p[2] <= 'f'))) {
      printf("0xPTR"); p += 2;
      while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f')) p++;
      p--;
    } else putchar(*p);
  }
  printf("\n"); fflush(stdout);
}
#ifdef C_REF
static void td_log(int is_warn, const char* fmt, ...) {
  char buf[512]; va_list ap; va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
  print_log_line(is_warn, buf);
}
#else
void td_log(int is_warn, const char* msg) { print_log_line(is_warn, msg); }
void td_panic(const char* kind, int32_t file_id, int32_t line) {
  fprintf(stderr, "TieDirect panic: %s at file %d:%d\n", kind,
          (int)file_id, (int)line);
  fflush(stderr); abort();
}
void td_panic_alloc(int32_t file_id, int32_t line) {
  td_panic("allocation failed", file_id, line);
}
#endif
void* td_alloc(int64_t size) {
  if (size <= 0) size = 1;
  return malloc((size_t)size);
}
// R1 string/array shapes (harness-local, identical both sides).
static void* g_strings[1024]; static int g_string_count = 0;
TdString* td_string_from_cstr(const char* s, int64_t len) {
  if (len < 0) len = 0;
  TdString* t = malloc(sizeof(TdString));
  t->vtable = NULL; t->len = len;
  char* d = malloc((size_t)len + 1);
  memcpy(d, s, (size_t)len); d[len] = 0; t->data = d;
  g_strings[g_string_count++] = t;
  return t;
}
TdArray* td_array_new(int64_t elem_size, int64_t count) {
  TdArray* a = malloc(sizeof(TdArray) + (size_t)(elem_size * count));
  a->vtable = NULL; a->len = count;
  memset(a->elems, 0, (size_t)(elem_size * count));
  return a;
}
static TdString* mkstr(const char* s) {
  return td_string_from_cstr(s, (int64_t)strlen(s));
}
// R5 carrier state stubs.
static void* g_activity = NULL;
static void* g_td_activity_handle = NULL;
void* td_activity_jobject(void) { return g_activity; }
void* td_activity_handle(void) { return g_td_activity_handle; }
void td_set_activity_handle(void* handle) {
  // No print: C td_on_destroy clears the global directly, .ast goes
  // through this setter with NULL (same observable state).
  g_td_activity_handle = handle;
}
// R5/R6 table fn-ptr stubs.
void td_activity_destroy(void* e, void* c, void* a) {
  printf("STUB td_activity_destroy(%s)\n", sym(a)); (void)e; (void)c;
}
unsigned char td_on_touch_event(void* e, void* c, int64_t h, void* ev) {
  printf("STUB td_on_touch_event(%lld,%s)\n", (long long)h, sym(ev));
  (void)e; (void)c; return 1;
}
unsigned char td_on_key_event(void* e, void* c, int64_t h, void* ev) {
  printf("STUB td_on_key_event(%lld,%s)\n", (long long)h, sym(ev));
  (void)e; (void)c; return 0;
}
void td_on_debug_log(void* e, void* c, void* m) {
  printf("STUB td_on_debug_log(%s)\n", sym(m)); (void)e; (void)c;
}
void td_on_debug_dispatch_probe(void* e, void* c, void* a, void* ev,
                                int32_t r) {
  printf("STUB td_on_debug_dispatch_probe(%s,%s,%d)\n", sym(a), sym(ev), r);
  (void)e; (void)c;
}
void td_on_task_event(void* e, void* c, int64_t h, int32_t ev, int64_t arg) {
  printf("STUB td_on_task_event(%lld,%d,%lld)\n", (long long)h, ev,
         (long long)arg);
  (void)e; (void)c;
}
void td_on_ui_resume(void) { printf("STUB td_on_ui_resume\n"); }
#ifndef C_REF
void* td_rt_fn_td_activity_destroy(void) { return (void*)td_activity_destroy; }
void* td_rt_fn_td_on_touch_event(void) { return (void*)td_on_touch_event; }
void* td_rt_fn_td_on_key_event(void) { return (void*)td_on_key_event; }
void* td_rt_fn_td_on_task_event(void) { return (void*)td_on_task_event; }
void* td_rt_fn_td_on_ui_resume(void) { return (void*)td_on_ui_resume; }
void* td_rt_fn_td_on_debug_log(void) { return (void*)td_on_debug_log; }
void* td_rt_fn_td_on_debug_dispatch_probe(void) {
  return (void*)td_on_debug_dispatch_probe;
}
#endif
static void* g_task_ptrs[128];
// R6 task stubs: registry + terminal-unregister semantics.
static struct { int64_t handle; void* task; } g_registry[64];
static int g_registry_count = 0;
static int g_task_seq = 0;
static char g_task_names[128][32];
void* td_task_new_platform(void) {
  void* t = malloc(16); memset(t, 0, 16);
  snprintf(g_task_names[g_task_seq], 32, "task%d", g_task_seq + 1);
  g_task_ptrs[g_task_seq] = t;
  g_task_seq++;
  printf("TASK new -> %s\n", sym(t));
  return t;
}
int td_task_registry_register(int64_t handle, void* task) {
  for (int i = 0; i < g_registry_count; i++)
    if (g_registry[i].handle == handle) {
      printf("TASK registry_register(%lld,%s) -> 0 dup\n",
             (long long)handle, sym(task));
      return 0;
    }
  if (g_registry_count >= 32) {
    printf("TASK registry_register(%lld,%s) -> 0 full\n",
           (long long)handle, sym(task));
    return 0;
  }
  g_registry[g_registry_count].handle = handle;
  g_registry[g_registry_count].task = task;
  g_registry_count++;
  printf("TASK registry_register(%lld,%s) -> 1\n", (long long)handle,
         sym(task));
  return 1;
}
void* td_task_registry_lookup(int64_t handle) {
  for (int i = 0; i < g_registry_count; i++)
    if (g_registry[i].handle == handle) {
      printf("TASK registry_lookup(%lld) -> %s\n", (long long)handle,
             sym(g_registry[i].task));
      return g_registry[i].task;
    }
  printf("TASK registry_lookup(%lld) -> NULL\n", (long long)handle);
  return NULL;
}
static void task_terminal(void* task) {
  for (int i = 0; i < g_registry_count; i++)
    if (g_registry[i].task == task) {
      memmove(&g_registry[i], &g_registry[i + 1],
              sizeof(g_registry[0]) * (size_t)(g_registry_count - i - 1));
      g_registry_count--;
      return;
    }
}
void td_task_complete(void* task) {
  printf("TASK complete(%s)\n", sym(task)); task_terminal(task);
}
void td_task_fail(void* task, int32_t code, const TdString* msg) {
  printf("TASK fail(%s,code=%d,msg=%s)\n", sym(task), code,
         msg ? "str" : "NULL");
  task_terminal(task);
}
void td_task_complete_with_result(void* task, int64_t bits) {
  if (bits == 0) printf("TASK complete_with_result(%s,0)\n", sym(task));
  else {
    unsigned char* b = (unsigned char*)(intptr_t)bits;
    printf("TASK complete_with_result(%s,obj[8]=%d,obj[9]=%d)\n",
           sym(task), b[8], b[9]);
  }
  task_terminal(task);
}
static int g_on_ui = 1;
int32_t td_task_on_ui_thread(void) {
  printf("TASK on_ui -> %d\n", g_on_ui); return g_on_ui;
}
int32_t td_task_drain_ui_resumes(void) { printf("TASK drain\n"); return 0; }
static int g_bridge_completed = 0;
int td_bridge_complete(void* handle, int32_t event_no, void* args) {
  printf("BRIDGE complete handle=%s event=%d args=%s -> %d\n",
         sym(handle), event_no, args ? "pack" : "null", g_bridge_completed);
  return g_bridge_completed;
}
#ifdef C_REF
static void td_bridge_fail_handle(void* handle) {
  printf("STUB td_bridge_fail_handle(%s)\n", sym(handle));
}
#else
void td_bridge_fail_handle(void* handle) {
  printf("STUB td_bridge_fail_handle(%s)\n", sym(handle));
}
#endif
void td_test_set_ui_post_fn(TdUiPostFn fn) {
  printf("STUB td_test_set_ui_post_fn(%s)\n", fn ? "fn" : "NULL");
}
#ifdef C_REF
static pthread_mutex_t g_td_sched_lock = PTHREAD_MUTEX_INITIALIZER;
static void* g_td_ui_handler = NULL;
static int harness_mutex_lock(pthread_mutex_t* m) {
  if (m == &g_td_sched_lock) printf("STUB sched_lock\n");
  return pthread_mutex_lock(m);
}
static int harness_mutex_unlock(pthread_mutex_t* m) {
  if (m == &g_td_sched_lock) printf("STUB sched_unlock\n");
  return pthread_mutex_unlock(m);
}
#else
static void* g_td_ui_handler = NULL;
void td_rt_clear_ui_handler(void) {
  printf("STUB sched_lock\n");
  g_td_ui_handler = NULL;
  printf("STUB sched_unlock\n");
}
/* R8: td_test_reset_jni calls both reset halves; the R5 half is
   stubbed here (R7 half is the real one under test). */
void td_rt_reset_carrier_jni_state(void) {}
#endif
// Backend cache slots.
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
#ifndef NO_JS_TABLE
static void js_trampoline_a(void) {}
static void js_trampoline_b(void) {}
const TdJsMethodEntry __td_js_methods[] = {
  {"com.example.demo.JsBridge", "nativeJs_hello",
   "(JLjava/lang/String;)Ljava/lang/String;", (void*)js_trampoline_a},
  {"com.example.demo.JsBridge", "nativeJs_ping", "(J)V",
   (void*)js_trampoline_b},
  {NULL, "nativeJs_broken", "(J)V", (void*)js_trampoline_a},
};
const int64_t __td_js_method_count = 3;
#endif
// Symbolic tokens.
typedef struct { char name[160]; char str[256]; char sig[256]; } Token;
static Token g_tokens[1024]; static int g_token_count = 0;
static void* token_for(const char* name) {
  for (int i = 0; i < g_token_count; i++)
    if (strcmp(g_tokens[i].name, name) == 0) return &g_tokens[i];
  Token* t = &g_tokens[g_token_count++];
  snprintf(t->name, sizeof(t->name), "%s", name);
  t->str[0] = 0; t->sig[0] = 0;
  return t;
}
static Token* as_token(void* p) {
  for (int i = 0; i < g_token_count; i++)
    if ((void*)&g_tokens[i] == p) return &g_tokens[i];
  return NULL;
}
static const char* sym(void* p) {
  if (!p) return "NULL";
  Token* t = as_token(p);
  if (t) return t->name;
  for (int i = 0; i < g_string_count; i++)
    if (g_strings[i] == p) {
      static char buf[300];
      snprintf(buf, sizeof(buf), "tdstr(%s)", ((TdString*)p)->data);
      return buf;
    }
  for (int i = 0; i < g_task_seq; i++)
    if (g_task_ptrs[i] == p) return g_task_names[i];
  return "UNKNOWN-PTR";
}
static char g_symbufs[8][320];
static int g_symbuf_next = 0;
static const char* sym_or_int(void* p) {
  char* buf = g_symbufs[g_symbuf_next++ & 7];
  const char* s = sym(p);
  if (strcmp(s, "UNKNOWN-PTR") != 0) {
    snprintf(buf, 320, "%s", s);
    return buf;
  }
  snprintf(buf, 320, "%lld", (long long)(intptr_t)p);
  return buf;
}

// ---- fake JNI environment (configurable failure/return modes)
static void* g_pending_exc = NULL;
static const char* g_fail_method = NULL;
static const char* g_fail_find_class = NULL;
static const char* g_fail_load_class = NULL;
static const char* g_fail_new_string = NULL;
static const char* g_fail_new_object = NULL;
static const char* g_throw_void = NULL;
static const char* g_throw_object = NULL;
static const char* g_null_object = NULL;
static int g_fail_global_ref = 0;
static int g_register_rc = 0;
static int32_t g_check_perm = -1;
static int g_rationale = 1;
static int32_t g_speak_rc = 0;
static int32_t g_action = 0;
static int32_t g_sdk = 35;
static int32_t g_icon = 17301659;
static int32_t g_array_len = 1;
static int32_t g_grant = 0;
static const char* g_class_name = "com.example.demo.TieDirectActivity";
static void* make_jstring(const char* s) {
  char name[300];
  snprintf(name, sizeof(name), "jstr(%s)", s);
  void* t = token_for(name);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", s);
  return t;
}
static void* method_token(void* clazz, const char* name, const char* sig) {
  char buf[400];
  snprintf(buf, sizeof(buf), "mid(%s.%s%s)", sym(clazz), name, sig);
  void* t = token_for(buf);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", name);
  snprintf(as_token(t)->sig, sizeof(as_token(t)->sig), "%s", sig);
  return t;
}
static int arity_of_sig(const char* sig) {
  int n = 0; const char* p = sig;
  if (!p || *p != '(') return 0;
  p++;
  while (*p && *p != ')') {
    while (*p == '[') p++;
    if (*p == 'L') { while (*p && *p != ';') p++; if (*p) p++; }
    else if (*p) p++;
    n++;
  }
  return n;
}
static void* fake_FindClass(void* env, const char* name) {
  (void)env;
  printf("JNI FindClass(%s)\n", name);
  if (g_fail_find_class && strcmp(g_fail_find_class, name) == 0) {
    g_pending_exc = token_for("exc"); return NULL;
  }
  char buf[200];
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
  (void)env; printf("JNI ExceptionClear\n"); g_pending_exc = NULL;
}
static void* fake_NewGlobalRef(void* env, void* obj) {
  (void)env;
  printf("JNI NewGlobalRef(%s)\n", sym(obj));
  if (g_fail_global_ref) { g_pending_exc = token_for("exc"); return NULL; }
  char buf[220];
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
  char buf[220];
  snprintf(buf, sizeof(buf), "global(%s)", sym(a));
  if (strcmp(sym(b), buf) == 0) return 1;
  snprintf(buf, sizeof(buf), "global(%s)", sym(b));
  if (strcmp(sym(a), buf) == 0) return 1;
  return a == b ? 1 : 0;
}
static void* fake_NewObject(void* env, void* clazz, void* method,
                            void* a0, void* a1, void* a2) {
  (void)env;
  Token* m = as_token(method);
  int arity = m ? arity_of_sig(m->sig) : 0;
  printf("JNI NewObject(%s,%s,%s,%s,%s)\n", sym(clazz), sym(method),
         arity >= 1 ? sym_or_int(a0) : "-",
         arity >= 2 ? sym_or_int(a1) : "-",
         arity >= 3 ? sym_or_int(a2) : "-");
  if (g_fail_new_object && strstr(sym(clazz), g_fail_new_object)) {
    g_pending_exc = token_for("exc"); return NULL;
  }
  char buf[240];
  snprintf(buf, sizeof(buf), "newObject(%s)", sym(clazz));
  return token_for(buf);
}
static void* fake_GetObjectClass(void* env, void* obj) {
  (void)env;
  printf("JNI GetObjectClass(%s)\n", sym(obj));
  char buf[220];
  snprintf(buf, sizeof(buf), "classOf(%s)", sym(obj));
  return token_for(buf);
}
static void* get_mid_common(const char* what, void* clazz,
                            const char* name, const char* sig) {
  printf("JNI %s(%s,%s,%s)\n", what, sym(clazz), name, sig);
  if (g_fail_method && strcmp(g_fail_method, name) == 0) {
    g_pending_exc = token_for("exc"); return NULL;
  }
  return method_token(clazz, name, sig);
}
static void* fake_GetMethodID(void* e, void* c, const char* n, const char* s) {
  (void)e; return get_mid_common("GetMethodID", c, n, s);
}
static void* fake_GetStaticMethodID(void* e, void* c, const char* n,
                                    const char* s) {
  (void)e; return get_mid_common("GetStaticMethodID", c, n, s);
}
static void* fake_CallObjectMethod(void* env, void* obj, void* method,
                                   void* a0, void* a1, void* a2) {
  (void)env;
  Token* m = as_token(method);
  const char* mname = m ? m->str : "?";
  int arity = m ? arity_of_sig(m->sig) : 0;
  printf("JNI CallObjectMethod(%s,%s,%s,%s,%s)\n", sym(obj), sym(method),
         arity >= 1 ? sym_or_int(a0) : "-",
         arity >= 2 ? sym_or_int(a1) : "-",
         arity >= 3 ? sym_or_int(a2) : "-");
  if (g_null_object && strcmp(g_null_object, mname) == 0) {
    g_pending_exc = token_for("exc"); return NULL;
  }
  if (g_throw_object && strcmp(g_throw_object, mname) == 0)
    g_pending_exc = token_for("exc");
  if (strcmp(mname, "getName") == 0) return make_jstring(g_class_name);
  if (strcmp(mname, "getClassLoader") == 0) return token_for("loader");
  if (strcmp(mname, "loadClass") == 0) {
    Token* a = as_token(a0);
    const char* nm = a ? a->str : "?";
    if (g_fail_load_class && strstr(nm, g_fail_load_class)) {
      g_pending_exc = token_for("exc"); return NULL;
    }
    char buf[300];
    snprintf(buf, sizeof(buf), "loadedClass(%s)", nm);
    return token_for(buf);
  }
  if (strcmp(mname, "getUrl") == 0) return make_jstring("https://example.com/p");
  if (strcmp(mname, "getData") == 0) return token_for("uri");
  if (strcmp(mname, "toString") == 0) return make_jstring("content://x/1");
  if (strcmp(mname, "getPackageName") == 0) return make_jstring("com.example.demo");
  if (strcmp(mname, "getSystemService") == 0) return token_for("manager");
  if (strcmp(mname, "build") == 0) return token_for("notification");
  if (strcmp(mname, "registerReceiver") == 0) return token_for("stickyIntent");
  if (strcmp(mname, "setPackage") == 0) return obj;
  if (strncmp(mname, "set", 3) == 0) return obj;
  return token_for("callObjectResult");
}
static unsigned char fake_CallBooleanMethod(void* env, void* obj, void* m,
                                            void* a) {
  (void)env;
  Token* mt = as_token(m);
  printf("JNI CallBooleanMethod(%s,%s,%s)\n", sym(obj), sym(m),
         mt && arity_of_sig(mt->sig) >= 1 ? sym(a) : "-");
  if (mt && strcmp(mt->str, "shouldShowRequestPermissionRationale") == 0)
    return (unsigned char)g_rationale;
  return 1;
}
static int32_t fake_CallIntMethod(void* env, void* obj, void* m,
                                  void* a0, void* a1, void* a2, void* a3) {
  (void)env;
  Token* mt = as_token(m);
  int arity = mt ? arity_of_sig(mt->sig) : 0;
  printf("JNI CallIntMethod(%s,%s,%s,%s,%s,%s)\n", sym(obj), sym(m),
         arity >= 1 ? sym_or_int(a0) : "-",
         arity >= 2 ? sym_or_int(a1) : "-",
         arity >= 3 ? sym_or_int(a2) : "-",
         arity >= 4 ? sym_or_int(a3) : "-");
  if (mt && strcmp(mt->str, "checkSelfPermission") == 0) return g_check_perm;
  if (mt && strcmp(mt->str, "speak") == 0) return g_speak_rc;
  if (mt && strcmp(mt->str, "getAction") == 0) return g_action;
  return 4242;
}
static float fake_CallFloatMethod(void* env, void* obj, void* m) {
  (void)env;
  Token* mt = as_token(m);
  printf("JNI CallFloatMethod(%s,%s)\n", sym(obj), sym(m));
  if (mt && strcmp(mt->str, "getX") == 0) return 12.9f;
  if (mt && strcmp(mt->str, "getY") == 0) return -3.2f;
  return 1.5f;
}
static void fake_CallVoidMethod(void* env, void* obj, void* m,
                                void* a0, void* a1) {
  (void)env;
  Token* mt = as_token(m);
  int arity = mt ? arity_of_sig(mt->sig) : 0;
  printf("JNI CallVoidMethod(%s,%s,%s,%s)\n", sym(obj), sym(m),
         arity >= 1 ? sym_or_int(a0) : "-",
         arity >= 2 ? sym_or_int(a1) : "-");
  if (g_throw_void && mt && strcmp(g_throw_void, mt->str) == 0)
    g_pending_exc = token_for("exc");
}
static void* fake_GetFieldID(void* env, void* c, const char* n,
                             const char* s) {
  (void)env;
  printf("JNI GetFieldID(%s,%s,%s)\n", sym(c), n, s);
  if (g_fail_method && strcmp(g_fail_method, n) == 0) {
    g_pending_exc = token_for("exc"); return NULL;
  }
  char buf[260];
  snprintf(buf, sizeof(buf), "fid(%s.%s%s)", sym(c), n, s);
  return token_for(buf);
}
static void fake_SetLongField(void* env, void* o, void* f, int64_t v) {
  (void)env;
  printf("JNI SetLongField(%s,%s,%s)\n", sym(o), sym(f),
         sym_or_int((void*)(intptr_t)v));
}
static void* fake_GetStaticFieldID(void* env, void* c, const char* n,
                                   const char* s) {
  (void)env;
  printf("JNI GetStaticFieldID(%s,%s,%s)\n", sym(c), n, s);
  char buf[260];
  snprintf(buf, sizeof(buf), "sfid(%s.%s%s)", sym(c), n, s);
  void* t = token_for(buf);
  snprintf(as_token(t)->str, sizeof(as_token(t)->str), "%s", n);
  return t;
}
static int32_t fake_GetStaticIntField(void* env, void* c, void* f) {
  (void)env;
  Token* ft = as_token(f);
  printf("JNI GetStaticIntField(%s,%s)\n", sym(c), sym(f));
  if (ft && strcmp(ft->str, "SDK_INT") == 0) return g_sdk;
  if (ft && strcmp(ft->str, "ic_dialog_info") == 0) return g_icon;
  return 35;
}
static void* fake_CallStaticObjectMethod(void* env, void* c, void* m) {
  (void)env;
  printf("JNI CallStaticObjectMethod(%s,%s)\n", sym(c), sym(m));
  return token_for("staticObjectResult");
}
static void* fake_NewStringUTF(void* env, const char* s) {
  (void)env;
  printf("JNI NewStringUTF(%s)\n", s);
  if (g_fail_new_string && strcmp(g_fail_new_string, s) == 0) {
    g_pending_exc = token_for("exc"); return NULL;
  }
  return make_jstring(s);
}
static int32_t fake_GetStringUTFLength(void* env, void* jstr) {
  (void)env;
  Token* t = as_token(jstr);
  printf("JNI GetStringUTFLength(%s)\n", sym(jstr));
  return t ? (int32_t)strlen(t->str) : -1;
}
static const char* fake_GetStringUTFChars(void* env, void* jstr,
                                          unsigned char* is_copy) {
  (void)env;
  Token* t = as_token(jstr);
  printf("JNI GetStringUTFChars(%s,isCopy=%s)\n", sym(jstr),
         is_copy ? "set" : "null");
  return t ? t->str : NULL;
}
static void fake_ReleaseStringUTFChars(void* env, void* jstr,
                                       const char* chars) {
  (void)env;
  printf("JNI ReleaseStringUTFChars(%s,%s)\n", sym(jstr), chars);
}
static int32_t fake_GetArrayLength(void* env, void* a) {
  (void)env;
  printf("JNI GetArrayLength(%s) -> %d\n", sym(a), g_array_len);
  return g_array_len;
}
static void* fake_NewObjectArray(void* env, int32_t len, void* cls,
                                 void* init) {
  (void)env;
  printf("JNI NewObjectArray(%d,%s,%s)\n", len, sym(cls), sym(init));
  return token_for("objectArray");
}
static void* fake_GetObjectArrayElement(void* env, void* a, int32_t i) {
  (void)env;
  printf("JNI GetObjectArrayElement(%s,%d)\n", sym(a), i);
  return make_jstring("android.permission.CAMERA");
}
static void fake_SetObjectArrayElement(void* env, void* a, int32_t i,
                                       void* v) {
  (void)env;
  printf("JNI SetObjectArrayElement(%s,%d,%s)\n", sym(a), i, sym(v));
  if (g_throw_void && strcmp(g_throw_void, "setObjectArrayElement") == 0)
    g_pending_exc = token_for("exc");
}
static int32_t g_int_elems[3] = {0, 0, 0};
static int32_t* fake_GetIntArrayElements(void* env, void* a,
                                         unsigned char* is_copy) {
  (void)env;
  printf("JNI GetIntArrayElements(%s,isCopy=%s)\n", sym(a),
         is_copy ? "set" : "null");
  g_int_elems[0] = g_grant;
  return g_int_elems;
}
static void fake_ReleaseIntArrayElements(void* env, void* a, int32_t* e,
                                         int32_t mode) {
  (void)env;
  printf("JNI ReleaseIntArrayElements(%s,elems=%s,mode=%d)\n", sym(a),
         e == g_int_elems ? "g_int_elems" : "other", mode);
}
static const char* fn_name(void* fn);
static int32_t fake_RegisterNatives(void* env, void* clazz,
                                    const TdJNINativeMethod* methods,
                                    int32_t n) {
  (void)env;
  printf("JNI RegisterNatives(%s,n=%d", sym(clazz), n);
  for (int32_t i = 0; i < n; i++)
    printf(",[%s %s fn=%s]", methods[i].name, methods[i].signature,
           fn_name(methods[i].fn_ptr));
  printf(") -> %d\n", g_register_rc);
  if (g_register_rc != 0) g_pending_exc = token_for("exc");
  return g_register_rc;
}
static void* g_jni_table[233];
static void* g_env_cell;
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
  g_jni_table[187] = (void*)fake_GetIntArrayElements;
  g_jni_table[195] = (void*)fake_ReleaseIntArrayElements;
  g_jni_table[215] = (void*)fake_RegisterNatives;
  g_jni_table[110] = (void*)fake_SetLongField;
  g_env_cell = g_jni_table;
}
static void* g_vm_table[8];
static void* g_vm_cell;
static int32_t fake_GetEnv(void* vm, void** env, int32_t version) {
  printf("VM GetEnv(vm=%s,version=0x%x) -> 0\n",
         vm == (void*)&g_vm_cell ? "vm" : "other", version);
  *env = &g_env_cell;
  return 0;
}
static int32_t fake_Attach(void* vm, void** env, void* args) {
  (void)args;
  printf("VM AttachCurrentThread(vm=%s) -> 0\n",
         vm == (void*)&g_vm_cell ? "vm" : "other");
  *env = &g_env_cell;
  return 0;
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

#ifdef C_REF
static void* td_carrier_class_by_suffix(void*, void*, const char*, int);
static void* td_carrier_receiver_class(void*, void*, int);
#define pthread_mutex_lock harness_mutex_lock
#define pthread_mutex_unlock harness_mutex_unlock
#include "td_ref_fragment.c"
#undef pthread_mutex_lock
#undef pthread_mutex_unlock
#else
// .ast exports used directly (C statics are global in .ast objects).
void td_register_template_natives(void*, void*, const char*, const void*, int64_t);
void td_carrier_class_by_suffix(void*, void*, const char*, int32_t);
void td_register_js_methods(void);
void td_receiver_clear_state(void);
void td_unregister_receiver(void*);
int td_is_current_activity(void*);
void td_on_destroy(void*);
int td_receiver_remove_action(const char*);
void td_make_pack(int64_t);
void* td_text_from_jstr(void*, void*);
void* td_webview_url(void*, void*);
void* td_forwarder_handle(int64_t);
void td_js_result_confirm(void*, void*);
int64_t td_tts_task_seq_from_id(const TdString*);
int32_t td_request_permission_issue(void*, const TdString*, int32_t, int32_t, int*);
void* td_permission_result_new(int32_t, int32_t);
void* td_build_intent_filter(void*, const char**, int);
int td_system_register_receiver(void*, void*, void*, void*, const char**);
int td_system_unregister_receiver(void*, void*, void*);
int td_js_hold_append(void*);
#endif
static const char* fn_name(void* fn) {
#define FN(n) if (fn == (void*)n) return #n;
  FN(td_on_permission_result) FN(td_on_activity_result)
  FN(td_activity_destroy) FN(td_on_touch_event) FN(td_on_key_event)
  FN(td_on_task_event) FN(td_on_ui_resume) FN(td_on_debug_log)
  FN(td_on_debug_dispatch_probe) FN(td_on_broadcast)
  FN(td_on_page_finished) FN(td_on_received_error)
  FN(td_on_should_override_url_loading) FN(td_on_progress_changed)
  FN(td_on_js_alert) FN(td_on_js_confirm) FN(td_on_tts_init)
  FN(td_on_tts_start) FN(td_on_tts_done) FN(td_on_tts_error)
  FN(td_on_tts_stop) FN(td_on_overlay_touch)
#ifndef NO_JS_TABLE
  FN(js_trampoline_a) FN(js_trampoline_b)
#endif
#undef FN
  return fn ? "UNKNOWN-FN" : "NULL";
}
static int64_t g_handler_ret = 0;
static int64_t handler(void* handle, int64_t a0, int64_t a1, int64_t a2,
                       int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
  int64_t slots[7] = {a0, a1, a2, a3, a4, a5, a6};
  printf("HANDLER handle=%s slots=[", sym(handle));
  for (int i = 0; i < 7; i++)
    printf("%s%s", i ? "," : "", sym_or_int((void*)(intptr_t)slots[i]));
  printf("] -> %lld\n", (long long)g_handler_ret);
  return g_handler_ret;
}
#define CASE(name) printf("CASE %s\n", name)
#define P_INT(name, expr) printf("CASE %s -> %lld\n", name, (long long)(expr))
#define P_PTR(name, expr) printf("CASE %s -> %s\n", name, sym(expr))
static void setup_env(int with_cache) {
  JNI_OnLoad(&g_vm_cell, NULL);
  if (with_cache) td_jni_init_cache();
}
static void reset_all(void) {
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_tts();
  g_pending_exc = NULL;
  g_fail_method = NULL; g_fail_find_class = NULL;
  g_fail_load_class = NULL; g_fail_new_string = NULL;
  g_fail_new_object = NULL; g_throw_void = NULL;
  g_throw_object = NULL; g_null_object = NULL;
  g_fail_global_ref = 0; g_register_rc = 0;
  g_check_perm = -1; g_rationale = 1; g_speak_rc = 0;
  g_action = 0; g_sdk = 35; g_icon = 17301659;
  g_array_len = 1; g_grant = 0;
  g_class_name = "com.example.demo.TieDirectActivity";
  g_activity = token_for("activity");
  g_td_activity_handle = NULL;
  g_handler_ret = 0; g_bridge_completed = 0; g_on_ui = 1;
  g_registry_count = 0;
  setup_env(1);
}
int main(int argc, char** argv) {
  const char* mode = argc > 1 ? argv[1] : "r7";
  build_jni_table(); build_vm_table();
  void* env = &g_env_cell;
  void* H = token_for("handle1");
  void* H2 = token_for("handle2");
  if (strcmp(mode, "r7-nojs") == 0) {
    reset_all();
    CASE("register_js_methods/absent-or-present");
    td_register_js_methods();
    CASE("register_js_methods/again-guard");
    td_register_js_methods();
    td_test_reset_jni(); setup_env(1);
    CASE("register_js_methods/after-reset");
    td_register_js_methods();
    return 0;
  }
  reset_all();
  for (int ev = 1; ev <= 19; ev++)
    td_event_register(H, mkstr("com.example.demo.Main"), ev,
                      (void*)handler);
  // 1. RegisterNatives tables.
  CASE("register_carrier_natives/all");
  td_register_carrier_natives();
  CASE("register_carrier_natives/guard");
  td_register_carrier_natives();
  reset_all();
  g_fail_method = "nativeOnTtsDone";
  g_fail_load_class = "TieDirectOverlayListener";
  g_register_rc = -1;
  CASE("register_carrier_natives/miss+fail+no-overlay-class");
  td_register_carrier_natives();
  reset_all();
  g_activity = NULL;
  CASE("register_carrier_natives/no-activity");
  td_register_carrier_natives();
  td_test_reset_jni();
  CASE("register_carrier_natives/no-env");
  td_register_carrier_natives();
  reset_all();
  g_class_name = "com.example.demo.NotCarrier";
  CASE("register_carrier_natives/not-carrier");
  td_register_carrier_natives();
  reset_all();
  // 2. Request/receiver tables direct.
  P_INT("request/register", td_request_register(0, 7, H, 2));
  P_INT("request/upsert", td_request_register(0, 7, H2, 3));
  { void* h = NULL; int32_t ev = 0;
    P_INT("request/lookup", td_request_lookup(0, 7, &h, &ev));
    printf("CASE request/lookup-out -> %s,%d\n", sym(h), ev); }
  P_INT("request/lookup-null-out", td_request_lookup(0, 7, NULL, NULL));
  P_INT("request/lookup-miss", td_request_lookup(1, 7, NULL, NULL));
  P_INT("request/null-handle", td_request_register(0, 8, NULL, 2));
  td_request_remove(0, 7);
  P_INT("request/after-remove", td_request_lookup(0, 7, NULL, NULL));
  for (int i = 0; i < 16; i++) td_request_register(0, 100 + i, H, 2);
  P_INT("request/full", td_request_register(0, 999, H, 2));
  P_INT("request/full-upsert", td_request_register(0, 100, H2, 9));
  for (int i = 0; i < 16; i++) td_request_remove(0, 100 + i);
  P_INT("receiver/register", td_receiver_register(H, 4, "act.A"));
  P_INT("receiver/dup", td_receiver_register(H, 4, "act.A"));
  P_INT("receiver/second", td_receiver_register(H2, 5, "act.B"));
  P_INT("receiver/null-handle", td_receiver_register(NULL, 4, "act.C"));
  P_INT("receiver/count", td_receiver_action_count());
  { void* h = NULL; int32_t ev = 0;
    P_INT("receiver/lookup", td_receiver_lookup("act.B", &h, &ev));
    printf("CASE receiver/lookup-out -> %s,%d\n", sym(h), ev); }
  P_INT("receiver/lookup-miss", td_receiver_lookup("act.Z", NULL, NULL));
  P_INT("receiver/remove", td_receiver_remove_action("act.A"));
  P_INT("receiver/remove-miss", td_receiver_remove_action("act.A"));
  td_test_reset_receiver();
  P_INT("receiver/count-after-reset", td_receiver_action_count());
  for (int i = 0; i < 16; i++) {
    char a[16]; snprintf(a, sizeof(a), "act.%d", i);
    td_receiver_register(H, 4, a);
  }
  P_INT("receiver/full", td_receiver_register(H, 4, "act.extra"));
  td_test_reset_receiver();
  // 3. Permission/activity/broadcast forwarders.
  CASE("on_permission_result/unknown");
  td_on_permission_result(env, NULL, 0, 42, token_for("perms"),
                          token_for("grants"));
  td_request_register(0, 42, H, 2);
  g_grant = 0;
  CASE("on_permission_result/granted");
  td_on_permission_result(env, NULL, 0, 42, token_for("perms"),
                          token_for("grants"));
  td_request_register(0, 43, H, 2);
  g_grant = -1; g_rationale = 1;
  CASE("on_permission_result/denied-rationale");
  td_on_permission_result(env, NULL, 0, 43, token_for("perms"),
                          token_for("grants"));
  td_request_register(0, 44, H, 2);
  g_rationale = 0;
  CASE("on_permission_result/permanent");
  td_on_permission_result(env, NULL, 0, 44, token_for("perms"),
                          token_for("grants"));
  td_request_register(0, 45, H, 2);
  g_array_len = 0;
  CASE("on_permission_result/empty-arrays");
  td_on_permission_result(env, NULL, 0, 45, token_for("perms"),
                          token_for("grants"));
  g_array_len = 1;
  CASE("on_permission_result/null-env");
  td_on_permission_result(NULL, NULL, 0, 45, NULL, NULL);
  CASE("on_activity_result/unknown");
  td_on_activity_result(env, NULL, 0, 9, -1, token_for("intent"));
  td_request_register(1, 9, H, 3);
  CASE("on_activity_result/with-uri");
  td_on_activity_result(env, NULL, 0, 9, -1, token_for("intent"));
  td_request_register(1, 10, H, 3);
  CASE("on_activity_result/null-data");
  td_on_activity_result(env, NULL, 0, 10, 0, NULL);
  td_request_register(1, 11, H, 3);
  g_null_object = "getData";
  CASE("on_activity_result/getdata-throws");
  td_on_activity_result(env, NULL, 0, 11, 0, token_for("intent"));
  g_null_object = NULL; g_pending_exc = NULL;
  CASE("on_broadcast/no-receiver");
  td_on_broadcast(env, NULL, 0, make_jstring("act.PING"),
                  token_for("intent"));
  td_receiver_register(H, 4, "act.PING");
  CASE("on_broadcast/hit");
  td_on_broadcast(env, NULL, 0, make_jstring("act.PING"),
                  token_for("intent"));
  g_td_activity_handle = H2;
  td_event_register(H2, mkstr("com.example.demo.Main"), 4, (void*)handler);
  CASE("on_broadcast/current-handle-override");
  td_on_broadcast(env, NULL, 0, make_jstring("act.PING"),
                  token_for("intent"));
  g_td_activity_handle = NULL;
  td_test_reset_receiver();
  // 4. WebView/JS-dialog/overlay forwarders.
  CASE("on_page_finished");
  td_on_page_finished(env, NULL, (int64_t)(intptr_t)H, token_for("webview"),
                      make_jstring("https://example.com/"));
  CASE("on_page_finished/null-url-handle0");
  td_on_page_finished(env, NULL, 0, token_for("webview"), NULL);
  CASE("on_received_error");
  td_on_received_error(env, NULL, (int64_t)(intptr_t)H, token_for("webview"),
                       -2, make_jstring("host lookup"),
                       make_jstring("https://bad.example/"));
  P_INT("on_should_override", td_on_should_override_url_loading(
      env, NULL, 0, token_for("webview"), make_jstring("https://x/")));
  CASE("on_progress_changed");
  td_on_progress_changed(env, NULL, (int64_t)(intptr_t)H,
                         token_for("webview"), 80);
  g_handler_ret = 0;
  P_INT("on_js_alert/dismiss", td_on_js_alert(
      env, NULL, (int64_t)(intptr_t)H, token_for("webview"),
      make_jstring("https://example.com/"), make_jstring("hi"),
      token_for("jsResult")));
  g_handler_ret = 1;
  P_INT("on_js_alert/confirm", td_on_js_alert(
      env, NULL, (int64_t)(intptr_t)H, token_for("webview"),
      make_jstring("https://example.com/"), make_jstring("hi"),
      token_for("jsResult")));
  P_INT("on_js_confirm/confirm-null-result", td_on_js_confirm(
      env, NULL, (int64_t)(intptr_t)H, token_for("webview"), NULL,
      make_jstring("sure?"), NULL));
  g_handler_ret = 0;
  g_action = 0;
  P_INT("on_overlay_touch/subscribed", td_on_overlay_touch(
      env, NULL, (int64_t)(intptr_t)H, token_for("view"),
      token_for("motion")));
  P_INT("on_overlay_touch/unsubscribed", td_on_overlay_touch(
      env, NULL, (int64_t)(intptr_t)H2, token_for("view"),
      token_for("motion")));
  g_fail_method = "getX";
  P_INT("on_overlay_touch/getx-missing", td_on_overlay_touch(
      env, NULL, (int64_t)(intptr_t)H, token_for("view"),
      token_for("motion")));
  g_fail_method = NULL; g_pending_exc = NULL;
  // 5. TTS forwarders + seq parsing.
  CASE("on_tts_init/ready");
  td_on_tts_init(env, NULL, (int64_t)(intptr_t)H, 0);
  CASE("on_tts_start");
  td_on_tts_start(env, NULL, (int64_t)(intptr_t)H, make_jstring("u1"));
  CASE("on_tts_done/user-id");
  td_on_tts_done(env, NULL, (int64_t)(intptr_t)H, make_jstring("u1"));
  CASE("on_tts_error/user-id");
  td_on_tts_error(env, NULL, (int64_t)(intptr_t)H, make_jstring("u1"));
  CASE("on_tts_stop/user-id");
  td_on_tts_stop(env, NULL, (int64_t)(intptr_t)H, make_jstring("u1"), 1);
  P_INT("tts_seq/plain", td_tts_task_seq_from_id(mkstr("td-tts-123")));
  P_INT("tts_seq/prefix-only", td_tts_task_seq_from_id(mkstr("td-tts-")));
  P_INT("tts_seq/nondigit", td_tts_task_seq_from_id(mkstr("td-tts-12a")));
  P_INT("tts_seq/overflow", td_tts_task_seq_from_id(
      mkstr("td-tts-99999999999999999999999")));
  P_INT("tts_seq/null", td_tts_task_seq_from_id(NULL));

  // 6. Permission request/check/rationale + task form.
  reset_all();
  for (int ev = 1; ev <= 19; ev++)
    td_event_register(H, mkstr("com.example.demo.Main"), ev, (void*)handler);
  g_check_perm = 0;
  P_INT("request_permission/granted-sync", td_request_permission(
      H, mkstr("android.permission.CAMERA"), 2, 50));
  g_check_perm = -1;
  P_INT("request_permission/issue", td_request_permission(
      H, mkstr("android.permission.CAMERA"), 2, 51));
  g_throw_void = "requestPermissions";
  P_INT("request_permission/throw", td_request_permission(
      H, mkstr("android.permission.CAMERA"), 2, 52));
  g_throw_void = NULL; g_pending_exc = NULL;
  P_INT("request_permission/null", td_request_permission(NULL, NULL, 2, 53));
  P_INT("check_permission/granted", (g_check_perm = 0,
        td_check_permission(mkstr("android.permission.CAMERA"))));
  P_INT("check_permission/denied", (g_check_perm = -1,
        td_check_permission(mkstr("android.permission.CAMERA"))));
  P_INT("rationale/yes", (g_rationale = 1,
        td_should_show_rationale(mkstr("android.permission.CAMERA"))));
  P_INT("rationale/no", (g_rationale = 0,
        td_should_show_rationale(mkstr("android.permission.CAMERA"))));
  g_check_perm = 0;
  P_PTR("permission_task/granted", td_request_permission_task(
      H, mkstr("android.permission.CAMERA"), 2, 60));
  g_check_perm = -1;
  P_PTR("permission_task/pending", td_request_permission_task(
      H, mkstr("android.permission.CAMERA"), 2, 61));
  g_grant = -1; g_rationale = 0;
  CASE("permission_task/dispatch-via-callback");
  td_on_permission_result(env, NULL, 0, 61, token_for("perms"),
                          token_for("grants"));
  CASE("permission_task/dispatch-stale");
  td_task_dispatch_permission_result(61, 1, 0);
  P_PTR("permission_task/null", td_request_permission_task(NULL, NULL, 2, 62));
  td_test_reset_jni();
  P_INT("request_permission/no-env", td_request_permission(
      H, mkstr("android.permission.CAMERA"), 2, 63));
  P_INT("check_permission/no-env",
        td_check_permission(mkstr("android.permission.CAMERA")));
  setup_env(0);
  P_INT("request_permission/cache-empty", td_request_permission(
      H, mkstr("android.permission.CAMERA"), 2, 64));
  reset_all();
  g_activity = NULL;
  P_INT("request_permission/no-activity", td_request_permission(
      H, mkstr("android.permission.CAMERA"), 2, 65));
  reset_all();
  for (int ev = 1; ev <= 19; ev++)
    td_event_register(H, mkstr("com.example.demo.Main"), ev, (void*)handler);
  // 7. TTS speak task.
  P_PTR("tts_speak/not-ready-never", td_tts_speak_task(
      token_for("tts"), mkstr("hello")));
  td_on_tts_init(env, NULL, (int64_t)(intptr_t)H, -1);
  P_PTR("tts_speak/not-ready-status", td_tts_speak_task(
      token_for("tts"), mkstr("hello")));
  td_on_tts_init(env, NULL, (int64_t)(intptr_t)H, 0);
  P_PTR("tts_speak/ok", td_tts_speak_task(token_for("tts"), mkstr("hello")));
  CASE("tts_speak/dispatch-done");
  td_task_dispatch_tts_done((1LL << 60) + 1);
  P_PTR("tts_speak/ok2", td_tts_speak_task(token_for("tts"), mkstr("again")));
  CASE("tts_speak/dispatch-error");
  td_task_dispatch_tts_error((1LL << 60) + 2);
  P_PTR("tts_speak/ok3", td_tts_speak_task(token_for("tts"), mkstr("third")));
  CASE("tts_speak/dispatch-stop");
  td_task_dispatch_tts_stop((1LL << 60) + 3);
  g_speak_rc = -1;
  P_PTR("tts_speak/rc-error", td_tts_speak_task(token_for("tts"),
                                                mkstr("boom")));
  g_speak_rc = 0; g_throw_object = NULL;
  g_fail_method = "speak";
  P_PTR("tts_speak/no-method", td_tts_speak_task(token_for("tts"),
                                                 mkstr("boom")));
  g_fail_method = NULL; g_pending_exc = NULL;
  P_PTR("tts_speak/null", td_tts_speak_task(NULL, NULL));
  td_test_reset_tts();
  td_on_tts_init(env, NULL, (int64_t)(intptr_t)H, 0);
  P_PTR("tts_speak/after-reset-seq", td_tts_speak_task(
      token_for("tts"), mkstr("reset")));
  td_task_dispatch_tts_done((1LL << 60) + 1);
  // 8. Notify.
  g_check_perm = 0; g_sdk = 35;
  P_PTR("notify/ok-sdk35", td_notify_post_task(H, mkstr("Title"),
                                               mkstr("Body")));
  g_check_perm = -1;
  P_PTR("notify/denied", td_notify_post_task(H, mkstr("Title"),
                                             mkstr("Body")));
  g_sdk = 32;
  P_PTR("notify/ok-sdk32-skip-perm", td_notify_post_task(
      H, mkstr("Title"), mkstr("Body")));
  g_sdk = -1; g_check_perm = 0;
  P_PTR("notify/sdk-unknown", td_notify_post_task(H, mkstr("Title"),
                                                  mkstr("Body")));
  g_sdk = 35;
  g_fail_find_class = "android/app/NotificationChannel";
  P_PTR("notify/channel-missing", td_notify_post_task(H, mkstr("Title"),
                                                      mkstr("Body")));
  g_fail_find_class = NULL; g_pending_exc = NULL;
  g_icon = -1;
  P_PTR("notify/icon-missing", td_notify_post_task(H, mkstr("Title"),
                                                   mkstr("Body")));
  g_icon = 17301659;
  g_fail_method = "createNotificationChannel";
  P_PTR("notify/create-missing", td_notify_post_task(H, mkstr("Title"),
                                                     mkstr("Body")));
  g_fail_method = NULL; g_pending_exc = NULL;
  g_throw_void = "notify";
  P_PTR("notify/throw", td_notify_post_task(H, mkstr("Title"),
                                            mkstr("Body")));
  g_throw_void = NULL; g_pending_exc = NULL;
  P_PTR("notify/null", td_notify_post_task(NULL, NULL, NULL));
  // 9. Start activity for result.
  P_INT("start_for_result/ok", td_start_activity_for_result(
      H, token_for("intent"), 3, 70));
  g_throw_void = "startActivityForResult";
  P_INT("start_for_result/throw", td_start_activity_for_result(
      H, token_for("intent"), 3, 71));
  g_throw_void = NULL; g_pending_exc = NULL;
  P_INT("start_for_result/null", td_start_activity_for_result(
      NULL, NULL, 3, 72));
  // 10. JS: register-for-class, hold, arg/result, wrap, methods.
  { TdJNINativeMethod ms[2] = {
      {"nativeJs_hello", "(JLjava/lang/String;)Ljava/lang/String;",
       (void*)td_on_page_finished},
      {"nativeJs_missing", "(J)V", (void*)td_on_tts_init}};
    g_fail_method = "nativeJs_missing";
    P_INT("register_for_class/mixed", td_register_natives_for_class(
        "com.example.demo.JsBridge", ms, 2));
    g_fail_method = NULL; g_pending_exc = NULL;
    P_INT("register_for_class/bad-args",
          td_register_natives_for_class(NULL, NULL, 0));
    g_fail_load_class = "JsBridge";
    P_INT("register_for_class/load-fail", td_register_natives_for_class(
        "com.example.demo.JsBridge", ms, 1));
    g_fail_load_class = NULL; g_pending_exc = NULL;
  }
  P_INT("js_hold/ok", td_js_interface_hold(token_for("jsObj")));
  P_INT("js_hold/count", td_js_interface_hold_count());
  P_INT("js_hold/null", td_js_interface_hold(NULL));
  g_fail_global_ref = 1;
  P_INT("js_hold/global-fail", td_js_interface_hold(token_for("jsObj2")));
  g_fail_global_ref = 0; g_pending_exc = NULL;
  CASE("js_release_all");
  td_js_interface_release_all();
  P_INT("js_hold/count-after-release", td_js_interface_hold_count());
  for (int i = 0; i < 16; i++) {
    char nm[32]; snprintf(nm, sizeof(nm), "jsObj%d", i);
    td_js_interface_hold(token_for(nm));
  }
  P_INT("js_hold/full", td_js_interface_hold(token_for("jsObjExtra")));
  td_js_interface_release_all();
  P_PTR("js_arg_string", td_js_arg_string(env, make_jstring("from js")));
  P_PTR("js_arg_string/null", td_js_arg_string(env, NULL));
  P_PTR("js_result_string", td_js_result_string(env, mkstr("to js")));
  P_PTR("js_result_string/null", td_js_result_string(env, NULL));
  P_PTR("js_wrap/ok", td_js_interface_wrap(H, mkstr("JsBridge")));
  P_INT("js_wrap/count", td_js_interface_hold_count());
  P_PTR("js_wrap/null", td_js_interface_wrap(NULL, NULL));
  { char longname[300]; memset(longname, 'A', 299); longname[299] = 0;
    P_PTR("js_wrap/too-long", td_js_interface_wrap(H, mkstr(longname))); }
  td_js_interface_release_all();
  CASE("register_js_methods");
  td_register_js_methods();
  CASE("register_js_methods/guard");
  td_register_js_methods();
  // 11. Receiver system register/unregister/broadcast/destroy.
  P_INT("register_receiver/first", td_register_receiver(
      H, mkstr("act.ONE"), 4));
  P_INT("register_receiver/second", td_register_receiver(
      H, mkstr("act.TWO"), 4));
  P_INT("register_receiver/dup", td_register_receiver(
      H, mkstr("act.ONE"), 4));
  P_INT("unregister_action/one", td_unregister_receiver_action(
      H, mkstr("act.ONE")));
  P_INT("unregister_action/unknown", td_unregister_receiver_action(
      H, mkstr("act.NOPE")));
  P_INT("broadcast_send/ok", td_broadcast_send(H, mkstr("act.TWO")));
  g_throw_void = "sendBroadcast";
  P_INT("broadcast_send/throw", td_broadcast_send(H, mkstr("act.TWO")));
  g_throw_void = NULL; g_pending_exc = NULL;
  P_INT("broadcast_send/null", td_broadcast_send(H, NULL));
  CASE("on_destroy/other-owner");
  td_on_destroy(token_for("activity2"));
  P_INT("receiver/count-after-other-destroy", td_receiver_action_count());
  g_td_activity_handle = H;
  CASE("on_destroy/owner");
  td_on_destroy(token_for("activity"));
  P_INT("receiver/count-after-destroy", td_receiver_action_count());
  P_INT("register_receiver/again", td_register_receiver(
      H, mkstr("act.THREE"), 4));
  P_INT("unregister_action/last", td_unregister_receiver_action(
      H, mkstr("act.THREE")));
  // 12. reset_jni extension: guards + JS hold + UI handler.
  reset_all();
  td_js_interface_hold(token_for("jsHeld"));
  td_register_carrier_natives();
  td_register_js_methods();
  g_td_ui_handler = token_for("uiHandler");
  printf("CASE reset_jni/before hold=%d ui=%s\n",
         td_js_interface_hold_count(), sym(g_td_ui_handler));
  td_test_reset_jni();
  printf("CASE reset_jni/after hold=%d ui=%s\n",
         td_js_interface_hold_count(), sym(g_td_ui_handler));
  setup_env(1);
  CASE("reset_jni/carrier-reregister");
  td_register_carrier_natives();
  CASE("reset_jni/js-reregister");
  td_register_js_methods();
  return 0;
}
