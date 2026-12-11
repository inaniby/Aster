// P5 R8 differential harness: gap-batch functions (debug log/probe,
// task event, activity fields, bridge_next_*, bridge_result_*).
// Same harness both sides: C_REF includes the verbatim-extracted
// td_runtime.c ranges; AST_BUILD links libtd_r8.so (td_runtime_r8.ast
// only). Cross-batch deps are identical recording stubs on both
// sides. Pointer values are symbolized through a token table.
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "td_runtime.h"
#include "td_jni_cache.h"

// ---- tokens -------------------------------------------------------
typedef struct Token {
  char name[96];
  char str[96];
  int32_t state;
  int32_t fail_code;
  int64_t result;
} Token;
static Token g_tokens[256];
static int g_token_count = 0;
static void* token_for(const char* name) {
  for (int i = 0; i < g_token_count; i++)
    if (strcmp(g_tokens[i].name, name) == 0) return &g_tokens[i];
  Token* t = &g_tokens[g_token_count++];
  memset(t, 0, sizeof *t);
  snprintf(t->name, sizeof t->name, "%s", name);
  return t;
}
static const char* sym(const void* p) {
  if (!p) return "NULL";
  for (int i = 0; i < g_token_count; i++)
    if ((const void*)&g_tokens[i] == p) return g_tokens[i].name;
  return "UNKNOWN-PTR";
}
static TdString* mk_tdstr(const char* s) {
  char name[96];
  snprintf(name, sizeof name, "tdstr(%s)", s ? s : "NULL");
  Token* t = token_for(name);
  static TdString pool[64];
  static int pool_n = 0;
  TdString* out = &pool[pool_n++];
  out->vtable = NULL;
  out->len = s ? (int64_t)strlen(s) : 0;
  out->data = s;
  (void)t;
  return out;
}

// ---- string table (both sides; NO_STRTAB variant omits it) --------
#ifndef NO_STRTAB
static const char* const kNames[] = {
    "count", "I", "title", "Ljava/lang/String;", "ratio", "F",
    "big", "J", "flag", "Z", "obj", "Ljava/lang/Object;",
    "bad", "Q", "", "arr", "[I", "byte", "B", "ch", "C",
    "sh", "S", "dbl", "D",
};
#define NSTRTAB (sizeof(kNames) / sizeof(kNames[0]))
TdStringEntry __td_string_table[NSTRTAB];
int64_t __td_string_table_count = (int64_t)NSTRTAB;
static void init_strtab(void) {
  for (size_t i = 0; i < NSTRTAB; i++) {
    __td_string_table[i].data = kNames[i];
    __td_string_table[i].len = (int64_t)strlen(kNames[i]);
  }
}
#else
static void init_strtab(void) {}
#ifdef C_REF
extern TdStringEntry __td_string_table[] __attribute__((weak));
extern int64_t __td_string_table_count __attribute__((weak));
#endif
#endif
enum {
  ID_COUNT = 0, ID_I = 1, ID_TITLE = 2, ID_LSTR = 3, ID_RATIO = 4,
  ID_F = 5, ID_BIG = 6, ID_J = 7, ID_FLAG = 8, ID_Z = 9, ID_OBJ = 10,
  ID_LOBJ = 11, ID_BAD = 12, ID_Q = 13, ID_EMPTY = 14, ID_ARR = 15,
  ID_ARRI = 16, ID_BYTE = 17, ID_B = 18, ID_CH = 19, ID_C = 20,
  ID_SH = 21, ID_S = 22, ID_DBL = 23, ID_D = 24,
};

// ---- controllable stub state --------------------------------------
static int g_exc = 0;               // pending JNI exception
static const char* g_fail_method = NULL;
static const char* g_fail_field = NULL;
static int g_fail_object_class = 0;
static int g_copy_string_null = 0;
static int g_cached_method = 1;
static int32_t g_action = 0;
static float g_fx = 10.9f, g_fy = -3.2f;
static int g_exc_on_float = 0;
static int g_ribbon_present = 0;
static int g_loc_elems_null = 0;
static void* g_env_ret = NULL;
static void* g_activity_ret = NULL;
static int g_bridge_register_ok = 1;
static int g_task_new_null = 0;
static int g_receiver_found = 1;
static int g_request_busy = 0;
static int g_start_ok = 1;
static void* g_registry_task = NULL;
int32_t g_td_tts_init_seen = 0;
int32_t g_td_tts_init_status = 0;

// field value presets
static int64_t g_field_long = -5000000000LL;
static int32_t g_field_int = 424242;

// ---- log stubs -----------------------------------------------------
#ifdef C_REF
static void td_log(int is_warn, const char* fmt, ...) {
  char buf[600];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  printf("LOG %s %s\n", is_warn ? "warn" : "info", buf);
  fflush(stdout);
}
#else
void td_log(int is_warn, const char* msg) {
  printf("LOG %s %s\n", is_warn ? "warn" : "info", msg ? msg : "(null)");
  fflush(stdout);
}
int td_log_buf_str(char* b, int p, const char* s) {
  if (!s) s = "(null)";
  while (*s && p < 511) b[p++] = *s++;
  b[p] = 0;
  return p;
}
int td_log_buf_int(char* b, int p, int32_t v) {
  char t[32];
  snprintf(t, sizeof t, "%d", v);
  return td_log_buf_str(b, p, t);
}
void td_log_buf_flush(int is_warn, char* b) { td_log(is_warn, b); }
#endif

// ---- alloc / panic -------------------------------------------------
void* td_alloc(int64_t n) { return calloc(1, n > 0 ? (size_t)n : 1); }
void td_panic_alloc(int32_t f, int32_t l) {
  printf("PANIC-ALLOC %d:%d\n", f, l);
  fflush(stdout);
  abort();
}

// ---- JNI stubs -----------------------------------------------------
static void* g_env_cell;
void* td_jni_env(void) { return g_env_ret; }
void* td_activity_jobject(void) { return g_activity_ret; }
void* td_jni_cached_method(int32_t slot) {
  printf("STUB cached_method slot=%d -> %s\n", slot,
         g_cached_method ? "mid" : "NULL");
  return g_cached_method ? token_for("mid:getAction") : NULL;
}
char* td_jni_copy_string(void* env, void* jstr, int64_t* len_out) {
  (void)env;
  printf("STUB copy_string %s\n", sym(jstr));
  if (g_copy_string_null) return NULL;
  const char* s = ((Token*)jstr)->str;
  if (len_out) *len_out = (int64_t)strlen(s);
  char* out = malloc(strlen(s) + 1);
  strcpy(out, s);
  return out;
}
int td_jni_check_exception(void* env) {
  (void)env;
  int r = g_exc;
  g_exc = 0;
  printf("STUB check_exception -> %d\n", r);
  return r;
}
void td_jni_clear_exception(void* env) {
  (void)env;
  printf("STUB clear_exception (was %d)\n", g_exc);
  g_exc = 0;
}
int td_jni_check_exception_logged(void* env, const char* what) {
  (void)env;
  int r = g_exc;
  g_exc = 0;
  printf("STUB check_exception_logged %s -> %d\n", what, r);
  return r;
}
int td_jni_failed(void* env, void* value, const char* what) {
  (void)env;
  int r = (value == NULL);
  if (g_exc) r = 1;
  g_exc = 0;
  printf("STUB failed %s value=%s -> %d\n", what, sym(value), r);
  return r;
}
void* td_jni_get_object_class(void* env, void* obj) {
  (void)env;
  printf("STUB get_object_class %s\n", sym(obj));
  if (g_fail_object_class) { g_exc = 1; return NULL; }
  char name[96];
  snprintf(name, sizeof name, "cls(%s)", sym(obj));
  return token_for(name);
}
void* td_jni_get_method_id(void* env, void* cls, const char* name,
                           const char* sig) {
  (void)env;
  printf("STUB get_method_id %s %s %s\n", sym(cls), name, sig);
  if (g_fail_method && strcmp(g_fail_method, name) == 0) {
    g_exc = 1;
    return NULL;
  }
  char tok[96];
  snprintf(tok, sizeof tok, "mid:%s", name);
  return token_for(tok);
}
void* td_jni_get_field_id(void* env, void* cls, const char* name,
                          const char* sig) {
  (void)env;
  printf("STUB get_field_id %s %s %s\n", sym(cls), name, sig);
  if (strcmp(name, "__td_dbg_ribbon_sv") == 0 && !g_ribbon_present) {
    g_exc = 1;
    return NULL;
  }
  if (g_fail_field && strcmp(g_fail_field, name) == 0) {
    g_exc = 1;
    return NULL;
  }
  char tok[96];
  snprintf(tok, sizeof tok, "fid:%s", name);
  return token_for(tok);
}
void td_jni_delete_local_ref(void* env, void* obj) {
  (void)env;
  printf("STUB delete_local_ref %s\n", sym(obj));
}
int32_t td_jni_call_int_method0(void* env, void* obj, void* mid) {
  (void)env;
  const char* m = sym(mid);
  int32_t r = 0;
  if (strstr(m, "getAction")) r = g_action;
  else if (strstr(m, "getWidth")) r = 288;
  else if (strstr(m, "getHeight")) r = 64;
  else if (strstr(m, "getVisibility")) r = 0;
  printf("STUB call_int0 %s %s -> %d\n", sym(obj), m, r);
  return r;
}
float td_jni_call_float_method(void* env, void* obj, void* mid) {
  (void)env;
  float r = strstr(sym(mid), "getX") ? g_fx : g_fy;
  printf("STUB call_float %s %s -> %.1f\n", sym(obj), sym(mid),
         (double)r);
  if (g_exc_on_float) { g_exc = 1; g_exc_on_float = 0; }
  return r;
}
unsigned char td_jni_call_boolean_method0(void* env, void* obj,
                                          void* mid) {
  (void)env;
  unsigned char r = strstr(sym(mid), "isClickable") ? 1 : 0;
  printf("STUB call_bool0 %s %s -> %d\n", sym(obj), sym(mid), r);
  return r;
}
void td_jni_call_void_method1(void* env, void* obj, void* mid,
                              void* arg) {
  (void)env;
  printf("STUB call_void1 %s %s arg=%s\n", sym(obj), sym(mid), sym(arg));
}
void* td_jni_new_int_array(void* env, int32_t n) {
  (void)env;
  printf("STUB new_int_array %d\n", n);
  return token_for("intarr");
}
static int32_t g_loc[2] = {12, 340};
int32_t* td_jni_get_int_array_elements(void* env, void* arr) {
  (void)env;
  printf("STUB get_int_array_elements %s\n", sym(arr));
  return g_loc_elems_null ? NULL : g_loc;
}
void td_jni_release_int_array_elements(void* env, void* arr,
                                       int32_t* elems, int32_t mode) {
  (void)env; (void)elems;
  printf("STUB release_int_array_elements %s mode=%d\n", sym(arr), mode);
}
void* td_jni_get_object_field(void* env, void* obj, void* fid) {
  (void)env;
  printf("STUB get_object_field %s %s\n", sym(obj), sym(fid));
  if (strstr(sym(fid), "ribbon")) return token_for("ribbon");
  if (strstr(sym(fid), "title")) {
    Token* t = token_for("jstr(hello)");
    snprintf(t->str, sizeof t->str, "hello");
    return t;
  }
  return token_for("fieldobj");
}
#define GET_FIELD(type, name, val)                                       \
  type td_jni_get_##name##_field(void* env, void* obj, void* fid) {     \
    (void)env;                                                           \
    printf("STUB get_" #name "_field %s %s\n", sym(obj), sym(fid));      \
    return (val);                                                        \
  }
GET_FIELD(int32_t, boolean, 1)
GET_FIELD(int32_t, byte, -7)
GET_FIELD(int32_t, char, 65)
GET_FIELD(int32_t, short, -1234)
GET_FIELD(int32_t, int, g_field_int)
GET_FIELD(int64_t, long, g_field_long)
GET_FIELD(float, float, 1.5f)
GET_FIELD(double, double, -2.25)
#define SET_FIELD(type, name, fmt)                                       \
  void td_jni_set_##name##_field(void* env, void* obj, void* fid,       \
                                 type v) {                               \
    (void)env;                                                           \
    printf("STUB set_" #name "_field %s %s " fmt "\n", sym(obj),         \
           sym(fid), (long long)v);                                      \
  }
void td_jni_set_object_field(void* env, void* obj, void* fid, void* v) {
  (void)env;
  printf("STUB set_object_field %s %s %s\n", sym(obj), sym(fid), sym(v));
}
SET_FIELD(int32_t, boolean, "%lld")
SET_FIELD(int32_t, byte, "%lld")
SET_FIELD(int32_t, char, "%lld")
SET_FIELD(int32_t, short, "%lld")
SET_FIELD(int32_t, int, "%lld")
SET_FIELD(int64_t, long, "%lld")
void td_jni_set_float_field(void* env, void* obj, void* fid, float v) {
  (void)env;
  uint32_t bits;
  memcpy(&bits, &v, 4);
  printf("STUB set_float_field %s %s bits=%08x\n", sym(obj), sym(fid),
         bits);
}
void td_jni_set_double_field(void* env, void* obj, void* fid, double v) {
  (void)env;
  uint64_t bits;
  memcpy(&bits, &v, 8);
  printf("STUB set_double_field %s %s bits=%016llx\n", sym(obj),
         sym(fid), (unsigned long long)bits);
}
void* td_jni_new_string_utf(void* env, const char* s) {
  (void)env;
  printf("STUB new_string_utf %s\n", s ? s : "(null)");
  char name[96];
  snprintf(name, sizeof name, "jstr(%s)", s ? s : "null");
  Token* t = token_for(name);
  snprintf(t->str, sizeof t->str, "%s", s ? s : "");
  return t;
}
char* td_cstr_from_td(const TdString* s) {
  printf("STUB cstr_from_td %s\n", s ? (s->data ? s->data : "(null-data)")
                                   : "NULL");
  if (!s || !s->data) return NULL;
  return (char*)s->data;
}
TdString* td_text_from_jstr(void* env, void* jstr) {
  (void)env;
  printf("STUB text_from_jstr %s\n", sym(jstr));
  if (!jstr) return NULL;
  return mk_tdstr(((Token*)jstr)->str);
}

// ---- task / bridge stubs -------------------------------------------
static int g_task_seq = 0;
void* td_task_new_platform(void) {
  if (g_task_new_null) {
    printf("STUB task_new_platform -> NULL\n");
    return NULL;
  }
  char name[32];
  snprintf(name, sizeof name, "task%d", ++g_task_seq);
  Token* t = token_for(name);
  t->state = 0;
  t->fail_code = 0;
  printf("STUB task_new_platform -> %s\n", name);
  return t;
}
void td_task_fail(void* task, int32_t code, const TdString* msg) {
  Token* t = task;
  t->state = 2;
  t->fail_code = code;
  printf("STUB task_fail %s code=%d msg=%s\n", sym(task), code,
         msg ? "set" : "NULL");
}
int32_t td_task_state(void* task) {
  int32_t s = task ? ((Token*)task)->state : -1;
  printf("STUB task_state %s -> %d\n", sym(task), s);
  return s;
}
void td_task_complete_with_result(void* task, int64_t bits) {
  Token* t = task;
  t->state = 1;
  t->result = bits;
  printf("STUB task_complete %s bits=%lld\n", sym(task),
         (long long)bits);
}
void* td_task_registry_lookup(int64_t handle) {
  printf("STUB registry_lookup %lld -> %s\n", (long long)handle,
         sym(g_registry_task));
  return g_registry_task;
}
void td_task_resume(void* task) {
  printf("STUB task_resume %s\n", sym(task));
}
int32_t td_bridge_register(void* handle, int32_t event_no,
                           const TdString* filter, void* task,
                           int32_t result_kind, int32_t fail_event_no,
                           int32_t filter_int,
                           int32_t alt_success_event) {
  printf("STUB bridge_register handle=%s event=%d filter=%s task=%s "
         "kind=%d fail_event=%d filter_int=%d alt=%d -> %d\n",
         sym(handle), event_no,
         filter ? (filter->data ? filter->data : "(null-data)") : "NULL",
         sym(task), result_kind, fail_event_no, filter_int,
         alt_success_event, g_bridge_register_ok);
  return g_bridge_register_ok;
}
void td_bridge_remove_task(void* task) {
  printf("STUB bridge_remove_task %s\n", sym(task));
}
void td_timer_register(void* task, int32_t deadline_ms) {
  printf("STUB timer_register %s deadline=%d\n", sym(task), deadline_ms);
}
int32_t td_receiver_lookup(const char* action, void** h, int32_t* e) {
  (void)h; (void)e;
  printf("STUB receiver_lookup %s -> %d\n", action ? action : "NULL",
         g_receiver_found);
  return g_receiver_found;
}
int32_t td_request_lookup(int32_t kind, int32_t code, void** h,
                          int32_t* e) {
  (void)h; (void)e;
  printf("STUB request_lookup kind=%d code=%d -> %d\n", kind, code,
         g_request_busy);
  return g_request_busy;
}
int32_t td_start_activity_for_result(void* handle, void* intent,
                                     int32_t event_no,
                                     int32_t request_code) {
  printf("STUB start_for_result handle=%s intent=%s event=%d code=%d "
         "-> %d\n",
         sym(handle), sym(intent), event_no, request_code, g_start_ok);
  return g_start_ok;
}

#ifdef C_REF
#include "td_ref_fragment.c"
#else
void td_on_debug_log(void*, void*, void*);
void td_on_debug_dispatch_probe(void*, void*, void*, void*, int32_t);
void td_on_task_event(void*, void*, int64_t, int32_t, int64_t);
int64_t td_activity_field_get(int32_t, int32_t);
void td_activity_field_set(int32_t, int32_t, int64_t);
int64_t td_activity_field_get_text(int32_t, int32_t);
void td_activity_field_set_text(int32_t, int32_t, int64_t);
void* td_bridge_next_key_down(void*, int32_t);
void* td_bridge_next_key_up(void*, int32_t);
void* td_bridge_next_touch_down(void*, int32_t);
void* td_bridge_next_touch_up(void*, int32_t);
void* td_bridge_next_broadcast(void*, const TdString*, int32_t);
void* td_bridge_next_page_finished(void*, int32_t);
void* td_bridge_next_tts_stop(void*, int32_t);
void* td_bridge_next_activity_result(void*, void*, int32_t, int32_t);
void* td_bridge_next_overlay_touch(void*, int32_t);
void* td_bridge_next_tts_ready(void*, int32_t);
void* td_bridge_next_page_progress(void*, int32_t, int32_t);
int64_t td_bridge_result_key(int64_t);
void* td_bridge_result_touch(int64_t, int64_t);
void* td_bridge_result_broadcast(const TdString*, void*);
int64_t td_bridge_result_page(const TdString*);
void* td_bridge_result_activity_result(int32_t, int32_t,
                                       const TdString*, void*);
void* td_bridge_result_overlay_touch(int32_t, int32_t, int32_t);
void* td_bridge_result_progress(const TdString*, int32_t);
#endif

#define CASE(name) printf("CASE %s\n", name)
#define P_I64(name, expr)                                                \
  printf("CASE %s -> %lld\n", name, (long long)(expr))
#define P_PTR(name, expr) printf("CASE %s -> %s\n", name, sym(expr))
#define P_VOID(name, expr)                                               \
  do {                                                                   \
    expr;                                                                \
    printf("CASE %s -> void\n", name);                                   \
  } while (0)

static void reset_state(void) {
  g_exc = 0;
  g_fail_method = NULL;
  g_fail_field = NULL;
  g_fail_object_class = 0;
  g_copy_string_null = 0;
  g_cached_method = 1;
  g_action = 0;
  g_exc_on_float = 0;
  g_ribbon_present = 0;
  g_loc_elems_null = 0;
  g_env_ret = &g_env_cell;
  g_activity_ret = token_for("activity");
  g_bridge_register_ok = 1;
  g_task_new_null = 0;
  g_receiver_found = 1;
  g_request_busy = 0;
  g_start_ok = 1;
  g_registry_task = NULL;
  g_td_tts_init_seen = 0;
  g_td_tts_init_status = 0;
  printf("RESET\n");
}

int main(int argc, char** argv) {
  const char* mode = argc > 1 ? argv[1] : "r8";
  init_strtab();
  void* env = &g_env_cell;
  void* activity = token_for("activity");
  void* event = token_for("event");
  void* handle = token_for("handle");
  if (strcmp(mode, "nostrtab") == 0) {
    reset_state();
    P_I64("field/get-nostrtab", td_activity_field_get(ID_COUNT, ID_I));
    P_VOID("field/set-nostrtab",
           td_activity_field_set(ID_COUNT, ID_I, 1));
    return 0;
  }

  // ---- debug log
  reset_state();
  Token* msg = token_for("jstr(debug hello)");
  snprintf(msg->str, sizeof msg->str, "debug hello");
  P_VOID("debuglog/ok", td_on_debug_log(env, NULL, msg));
  P_VOID("debuglog/null-env", td_on_debug_log(NULL, NULL, msg));
  P_VOID("debuglog/null-msg", td_on_debug_log(env, NULL, NULL));
  g_exc = 1;
  P_VOID("debuglog/exception", td_on_debug_log(env, NULL, msg));
  g_copy_string_null = 1;
  P_VOID("debuglog/copy-null", td_on_debug_log(env, NULL, msg));
  g_copy_string_null = 1;
  g_exc = 1;
  P_VOID("debuglog/copy-null-exc", td_on_debug_log(env, NULL, msg));

  // ---- dispatch probe
  reset_state();
  g_action = 0;
  P_VOID("probe/down-noribbon",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 1));
  g_action = 1;
  P_VOID("probe/up-noribbon",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 0));
  g_action = 2;
  P_VOID("probe/move-skipped",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 1));
  reset_state();
  g_ribbon_present = 1;
  g_action = 0;
  P_VOID("probe/ribbon",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 1));
  g_loc_elems_null = 1;
  P_VOID("probe/ribbon-loc-null",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 0));
  reset_state();
  g_cached_method = 0;
  g_action = 1;
  P_VOID("probe/uncached",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 1));
  g_fail_method = "getAction";
  P_VOID("probe/no-getaction",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 1));
  reset_state();
  g_exc_on_float = 1;
  P_VOID("probe/float-exc",
         td_on_debug_dispatch_probe(env, NULL, activity, event, 1));
  P_VOID("probe/nulls",
         td_on_debug_dispatch_probe(NULL, NULL, activity, event, 1));
  P_VOID("probe/null-event",
         td_on_debug_dispatch_probe(env, NULL, activity, NULL, 1));

  // ---- task event
  reset_state();
  P_VOID("taskevent/unknown", td_on_task_event(env, NULL, 7, 99, 5));
  P_VOID("taskevent/arg0", td_on_task_event(env, NULL, 7, 2, 0));
  P_VOID("taskevent/miss", td_on_task_event(env, NULL, 7, 14, 5));
  g_registry_task = token_for("regtask");
  P_VOID("taskevent/hit", td_on_task_event(env, NULL, 7, 16, 5));
  P_VOID("taskevent/null-env", td_on_task_event(NULL, NULL, 7, 99, 5));

  // ---- activity fields
  reset_state();
  P_I64("field/get-int", td_activity_field_get(ID_COUNT, ID_I));
  P_I64("field/get-long", td_activity_field_get(ID_BIG, ID_J));
  P_I64("field/get-bool", td_activity_field_get(ID_FLAG, ID_Z));
  P_I64("field/get-byte", td_activity_field_get(ID_BYTE, ID_B));
  P_I64("field/get-char", td_activity_field_get(ID_CH, ID_C));
  P_I64("field/get-short", td_activity_field_get(ID_SH, ID_S));
  P_I64("field/get-float-bits", td_activity_field_get(ID_RATIO, ID_F));
  P_I64("field/get-double-bits", td_activity_field_get(ID_DBL, ID_D));
  P_PTR("field/get-object",
        (void*)(intptr_t)td_activity_field_get(ID_OBJ, ID_LOBJ));
  P_PTR("field/get-array",
        (void*)(intptr_t)td_activity_field_get(ID_ARR, ID_ARRI));
  P_I64("field/get-bad-sig", td_activity_field_get(ID_BAD, ID_Q));
  P_I64("field/get-neg-id", td_activity_field_get(-1, ID_I));
  P_I64("field/get-over-id", td_activity_field_get(999, ID_I));
  P_I64("field/get-empty-name", td_activity_field_get(ID_EMPTY, ID_I));
  g_env_ret = NULL;
  P_I64("field/get-no-env", td_activity_field_get(ID_COUNT, ID_I));
  reset_state();
  g_activity_ret = NULL;
  P_I64("field/get-no-activity", td_activity_field_get(ID_COUNT, ID_I));
  reset_state();
  g_fail_object_class = 1;
  P_I64("field/get-class-fail", td_activity_field_get(ID_COUNT, ID_I));
  reset_state();
  g_fail_field = "count";
  P_I64("field/get-field-fail", td_activity_field_get(ID_COUNT, ID_I));
  reset_state();
  g_exc = 1;
  // exception already pending before resolve: failed() consumes it
  P_I64("field/get-pending-exc", td_activity_field_get(ID_COUNT, ID_I));

  reset_state();
  P_VOID("field/set-int", td_activity_field_set(ID_COUNT, ID_I, -9));
  P_VOID("field/set-long",
         td_activity_field_set(ID_BIG, ID_J, 5000000000LL));
  P_VOID("field/set-bool", td_activity_field_set(ID_FLAG, ID_Z, 1));
  P_VOID("field/set-byte", td_activity_field_set(ID_BYTE, ID_B, 200));
  P_VOID("field/set-char", td_activity_field_set(ID_CH, ID_C, 66));
  P_VOID("field/set-short", td_activity_field_set(ID_SH, ID_S, -2));
  float f = 2.5f;
  uint32_t fbits;
  memcpy(&fbits, &f, 4);
  P_VOID("field/set-float",
         td_activity_field_set(ID_RATIO, ID_F, (int64_t)fbits));
  double d = 3.5;
  uint64_t dbits;
  memcpy(&dbits, &d, 8);
  P_VOID("field/set-double",
         td_activity_field_set(ID_DBL, ID_D, (int64_t)dbits));
  P_VOID("field/set-object",
         td_activity_field_set(ID_OBJ, ID_LOBJ,
                               (int64_t)(intptr_t)token_for("fieldobj")));
  P_VOID("field/set-bad-sig", td_activity_field_set(ID_BAD, ID_Q, 1));

  reset_state();
  {
    int64_t raw = td_activity_field_get_text(ID_TITLE, ID_LSTR);
    TdString* t = (TdString*)(intptr_t)raw;
    printf("CASE field/get-text -> len=%lld data=%s\n",
           (long long)(t ? t->len : -1), t ? t->data : "NULL");
  }
  g_field_int = 0;
  // title get_object_field still returns jstr; use obj field whose
  // stub returns fieldobj (str empty) -- instead test NULL via
  // resolve failure:
  g_fail_field = "title";
  P_I64("field/get-text-fail",
        td_activity_field_get_text(ID_TITLE, ID_LSTR));
  reset_state();
  P_VOID("field/set-text",
         td_activity_field_set_text(
             ID_TITLE, ID_LSTR,
             (int64_t)(intptr_t)mk_tdstr("world")));
  P_VOID("field/set-text-null",
         td_activity_field_set_text(ID_TITLE, ID_LSTR, 0));
  g_env_ret = NULL;
  P_VOID("field/set-text-no-env",
         td_activity_field_set_text(
             ID_TITLE, ID_LSTR,
             (int64_t)(intptr_t)mk_tdstr("world")));
  reset_state();
  {
    TdString* nodata = mk_tdstr(NULL);
    P_VOID("field/set-text-nodata",
           td_activity_field_set_text(ID_TITLE, ID_LSTR,
                                      (int64_t)(intptr_t)nodata));
  }

  // ---- bridge next
  reset_state();
  P_PTR("next/key-down", td_bridge_next_key_down(handle, 0));
  P_PTR("next/key-up", td_bridge_next_key_up(handle, 250));
  P_PTR("next/touch-down", td_bridge_next_touch_down(handle, 0));
  P_PTR("next/touch-up", td_bridge_next_touch_up(handle, 0));
  P_PTR("next/page-finished", td_bridge_next_page_finished(handle, 0));
  P_PTR("next/tts-stop", td_bridge_next_tts_stop(handle, 0));
  P_PTR("next/overlay", td_bridge_next_overlay_touch(handle, 0));
  P_PTR("next/null-handle", td_bridge_next_key_down(NULL, 0));
  g_task_new_null = 1;
  P_PTR("next/task-null", td_bridge_next_key_down(handle, 0));
  reset_state();
  g_bridge_register_ok = 0;
  {
    void* t = td_bridge_next_key_down(handle, 100);
    printf("CASE next/register-fail -> %s state=%d code=%d\n", sym(t),
           ((Token*)t)->state, ((Token*)t)->fail_code);
  }
  reset_state();
  P_PTR("next/broadcast-ok",
        td_bridge_next_broadcast(handle, mk_tdstr("com.example.X"), 0));
  g_receiver_found = 0;
  {
    void* t = td_bridge_next_broadcast(handle, mk_tdstr("com.example.Y"),
                                       0);
    printf("CASE next/broadcast-unregistered -> %s state=%d code=%d\n",
           sym(t), ((Token*)t)->state, ((Token*)t)->fail_code);
  }
  reset_state();
  g_receiver_found = 0;
  P_PTR("next/broadcast-null-action",
        td_bridge_next_broadcast(handle, NULL, 0));
  reset_state();
  P_PTR("next/activity-result-ok",
        td_bridge_next_activity_result(handle, token_for("intent"), 42,
                                       0));
  g_request_busy = 1;
  {
    void* t = td_bridge_next_activity_result(
        handle, token_for("intent"), 42, 0);
    printf("CASE next/activity-result-busy -> %s state=%d code=%d\n",
           sym(t), ((Token*)t)->state, ((Token*)t)->fail_code);
  }
  reset_state();
  g_start_ok = 0;
  {
    void* t = td_bridge_next_activity_result(
        handle, token_for("intent"), 43, 0);
    printf("CASE next/activity-result-start-fail -> %s state=%d "
           "code=%d\n",
           sym(t), ((Token*)t)->state, ((Token*)t)->fail_code);
  }
  reset_state();
  P_PTR("next/activity-result-null",
        td_bridge_next_activity_result(NULL, token_for("intent"), 1, 0));
  reset_state();
  P_PTR("next/tts-ready-not-seen", td_bridge_next_tts_ready(handle, 0));
  g_td_tts_init_seen = 1;
  g_td_tts_init_status = -3;
  {
    void* t = td_bridge_next_tts_ready(handle, 0);
    printf("CASE next/tts-ready-seen -> %s state=%d result=%lld\n",
           sym(t), ((Token*)t)->state, (long long)((Token*)t)->result);
  }
  reset_state();
  {
    void* t = td_bridge_next_page_progress(handle, -1, 0);
    printf("CASE next/progress-neg -> %s state=%d code=%d\n", sym(t),
           ((Token*)t)->state, ((Token*)t)->fail_code);
  }
  {
    void* t = td_bridge_next_page_progress(handle, 101, 0);
    printf("CASE next/progress-over -> %s state=%d code=%d\n", sym(t),
           ((Token*)t)->state, ((Token*)t)->fail_code);
  }
  P_PTR("next/progress-0", td_bridge_next_page_progress(handle, 0, 0));
  P_PTR("next/progress-100",
        td_bridge_next_page_progress(handle, 100, 500));
  P_PTR("next/progress-null", td_bridge_next_page_progress(NULL, 50, 0));

  // ---- result constructors
  reset_state();
  P_I64("result/key", td_bridge_result_key(-123));
  {
    void* o = td_bridge_result_touch(3000000000LL, -45);
    int32_t x, y;
    memcpy(&x, (char*)o + 8, 4);
    memcpy(&y, (char*)o + 12, 4);
    printf("CASE result/touch -> vtable=%s x=%d y=%d\n",
           sym(*(void**)o), x, y);
  }
  {
    TdString* act = mk_tdstr("com.example.Z");
    void* o = td_bridge_result_broadcast(act, token_for("intent"));
    printf("CASE result/broadcast -> action=%s intent=%s\n",
           ((TdString*)*(void**)((char*)o + 8))->data,
           sym(*(void**)((char*)o + 16)));
  }
  {
    TdString* url = mk_tdstr("https://example.com/");
    printf("CASE result/page -> same=%d\n",
           td_bridge_result_page(url) == (int64_t)(intptr_t)url);
  }
  {
    TdString* data = mk_tdstr("payload");
    void* o = td_bridge_result_activity_result(7, -1, data,
                                               token_for("intent"));
    int32_t rc, res;
    memcpy(&rc, (char*)o + 8, 4);
    memcpy(&res, (char*)o + 12, 4);
    printf("CASE result/activity -> req=%d res=%d data=%s intent=%s\n",
           rc, res, ((TdString*)*(void**)((char*)o + 16))->data,
           sym(*(void**)((char*)o + 24)));
  }
  {
    void* o = td_bridge_result_overlay_touch(2, 111, 222);
    int32_t a, x, y;
    memcpy(&a, (char*)o + 8, 4);
    memcpy(&x, (char*)o + 12, 4);
    memcpy(&y, (char*)o + 16, 4);
    printf("CASE result/overlay -> action=%d x=%d y=%d\n", a, x, y);
  }
  {
    TdString* url = mk_tdstr("https://example.com/a");
    void* o = td_bridge_result_progress(url, 55);
    int32_t p;
    memcpy(&p, (char*)o + 16, 4);
    printf("CASE result/progress -> url=%s progress=%d\n",
           ((TdString*)*(void**)((char*)o + 8))->data, p);
  }
  return 0;
}
