// P5 R6 differential harness. One main, two builds:
//   C reference: gcc -DC_REF (extracted td_runtime.c fragment)
//   .ast version: aarch64 gcc -DAST_BUILD, linked against
//     libtd_r6.so (td_runtime_r6.ast), run under qemu-aarch64.
// Same input sequence; stdout+stderr+exit code must match per mode.
// Timing assertions are bucketed (elapsed >= deadline, never exact
// milliseconds); pool size is range-checked, not printed raw.
//
// Mutex size handling: the .ast runtime lays TdDedicatedChan /
// TdPoolWorker out at bionic sizes (mutex 40B at +16, cond 48B at
// +56). glibc's pthread_mutex_t is 48B, so a direct glibc init
// would write past the 40B slot into the cond. The AST build
// therefore interposes pthread_mutex_*/pthread_cond_* in this
// executable (--export-dynamic): each bionic-sized storage address
// maps to a side-allocated real glibc object, and the wrapper
// never writes into the storage itself. The C reference uses real
// pthread objects at glibc sizes. Observable behaviour must match.
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <sys/eventfd.h>
#ifdef AST_BUILD
#include <dlfcn.h>
#endif
#include "td_runtime.h"
#include "td_jni_cache.h"
#define TD_EVENT_MAX_ARGS 7

static int g_case = 0;
#define CASE(...) do { printf("CASE %d ", ++g_case); printf(__VA_ARGS__); \
                       printf("\n"); fflush(stdout); } while (0)
static void print_log_line(int is_warn, const char* msg) {
  printf("LOG %s %s\n", is_warn ? "warn" : "info", msg);
  fflush(stdout);
}

// ---- cross-batch stubs, identical both sides
void* td_alloc(int64_t size) {
  if (size <= 0) size = 1;
  return malloc((size_t)size);
}
void td_panic_alloc(int32_t file_id, int32_t line) {
  fprintf(stderr, "TieDirect panic: allocation failed at file %d:%d\n",
          (int)file_id, (int)line);
  fflush(stderr);
  abort();
}
int32_t td_string_eq(const TdString* a, const TdString* b) {
  if (a == b) return 1;
  if (!a || !b) return 0;
  if (a->len != b->len) return 0;
  if (a->len == 0) return 1;
  if (!a->data || !b->data) return 0;
  return memcmp(a->data, b->data, (size_t)a->len) == 0;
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
static void td_log_variadic(int is_warn, const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  print_log_line(is_warn, buf);
}
int td_log_buf_str(char* buf, int pos, const char* s) {
  if (!s) s = "(null)";
  while (*s) {
    if (pos < 511) buf[pos++] = *s;
    s++;
  }
  buf[pos] = 0;
  return pos;
}
int td_log_buf_int(char* buf, int pos, int32_t v) {
  char tmp[32];
  snprintf(tmp, sizeof(tmp), "%d", (int)v);
  return td_log_buf_str(buf, pos, tmp);
}
void td_log_buf_flush(int is_warn, char* buf) { td_log(is_warn, buf); }
void* td_rt_log_print_fn(void) { return NULL; }
#endif
static void* g_handler = NULL;
static void* g_activity = NULL;
#ifdef C_REF
static void* g_td_ui_handler = NULL;
static void* g_td_activity_jobject = NULL;
#endif
void* td_ui_handler(void) { return g_handler; }
void* td_activity_jobject(void) { return g_activity; }
static int g_post_count = 0;
static int g_post_result = 1;
void* td_jni_env(void) { return (void*)(intptr_t)0xE17; }
void* td_jni_cached_method(int32_t slot) {
  return slot == 11 ? (void*)(intptr_t)0x9057 : NULL;
}
unsigned char td_jni_call_boolean_method(void* env, void* obj,
                                         void* method, void* arg) {
  (void)env; (void)obj; (void)method; (void)arg;
  g_post_count++;
  return g_post_result ? 1 : 0;
}
int td_jni_check_exception(void* env) { (void)env; return 0; }
void td_jni_detach_current_thread(void) {}
typedef struct ALooper ALooper;
__attribute__((weak)) ALooper* ALooper_forThread(void);
__attribute__((weak)) int ALooper_addFd(ALooper*, int, int, int,
                                        int (*)(int, int, void*), void*);
__attribute__((weak)) int ALooper_removeFd(ALooper*, int);

#ifdef AST_BUILD
// ---- pthread interposition (see header): side-table real objects.
typedef struct Wrap {
  void* addr;
  int is_cond;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  struct Wrap* next;
} Wrap;
static Wrap* g_wraps = NULL;
static volatile int g_wrap_lock = 0;
static void wrap_lock(void) {
  while (__sync_lock_test_and_set(&g_wrap_lock, 1)) { }
}
static void wrap_unlock(void) { __sync_lock_release(&g_wrap_lock); }
static int (*real_mutex_init)(pthread_mutex_t*, const pthread_mutexattr_t*);
static int (*real_mutex_lock)(pthread_mutex_t*);
static int (*real_mutex_unlock)(pthread_mutex_t*);
static int (*real_mutex_destroy)(pthread_mutex_t*);
static int (*real_cond_init)(pthread_cond_t*, const pthread_condattr_t*);
static int (*real_cond_destroy)(pthread_cond_t*);
static int (*real_cond_wait)(pthread_cond_t*, pthread_mutex_t*);
static int (*real_cond_timedwait)(pthread_cond_t*, pthread_mutex_t*,
                                  const struct timespec*);
static int (*real_cond_signal)(pthread_cond_t*);
static int (*real_cond_broadcast)(pthread_cond_t*);
static void resolve_real(void) {
  if (real_mutex_init) return;
  real_mutex_init = dlsym(RTLD_NEXT, "pthread_mutex_init");
  real_mutex_lock = dlsym(RTLD_NEXT, "pthread_mutex_lock");
  real_mutex_unlock = dlsym(RTLD_NEXT, "pthread_mutex_unlock");
  real_mutex_destroy = dlsym(RTLD_NEXT, "pthread_mutex_destroy");
  real_cond_init = dlsym(RTLD_NEXT, "pthread_cond_init");
  real_cond_destroy = dlsym(RTLD_NEXT, "pthread_cond_destroy");
  real_cond_wait = dlsym(RTLD_NEXT, "pthread_cond_wait");
  real_cond_timedwait = dlsym(RTLD_NEXT, "pthread_cond_timedwait");
  real_cond_signal = dlsym(RTLD_NEXT, "pthread_cond_signal");
  real_cond_broadcast = dlsym(RTLD_NEXT, "pthread_cond_broadcast");
}
static Wrap* wrap_for(void* addr, int is_cond, const void* attr,
                      int create) {
  resolve_real();
  wrap_lock();
  for (Wrap* w = g_wraps; w; w = w->next) {
    if (w->addr == addr && w->is_cond == is_cond) {
      wrap_unlock();
      return w;
    }
  }
  if (!create) { wrap_unlock(); return NULL; }
  Wrap* w = calloc(1, sizeof(Wrap));
  w->addr = addr;
  w->is_cond = is_cond;
  if (is_cond) real_cond_init(&w->cond, attr);
  else real_mutex_init(&w->mutex, attr);
  w->next = g_wraps;
  g_wraps = w;
  wrap_unlock();
  return w;
}
int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* a) {
  wrap_for(m, 0, a, 1);
  return 0;
}
int pthread_mutex_lock(pthread_mutex_t* m) {
  Wrap* w = wrap_for(m, 0, NULL, 1);
  return real_mutex_lock(&w->mutex);
}
int pthread_mutex_unlock(pthread_mutex_t* m) {
  Wrap* w = wrap_for(m, 0, NULL, 1);
  return real_mutex_unlock(&w->mutex);
}
int pthread_mutex_destroy(pthread_mutex_t* m) {
  resolve_real();
  wrap_lock();
  Wrap** p = &g_wraps;
  while (*p) {
    if ((*p)->addr == (void*)m && !(*p)->is_cond) {
      Wrap* dead = *p;
      *p = dead->next;
      wrap_unlock();
      real_mutex_destroy(&dead->mutex);
      free(dead);
      return 0;
    }
    p = &(*p)->next;
  }
  wrap_unlock();
  return 0;
}
int pthread_cond_init(pthread_cond_t* c, const pthread_condattr_t* a) {
  wrap_for(c, 1, a, 1);
  return 0;
}
int pthread_cond_destroy(pthread_cond_t* c) {
  resolve_real();
  wrap_lock();
  Wrap** p = &g_wraps;
  while (*p) {
    if ((*p)->addr == (void*)c && (*p)->is_cond) {
      Wrap* dead = *p;
      *p = dead->next;
      wrap_unlock();
      real_cond_destroy(&dead->cond);
      free(dead);
      return 0;
    }
    p = &(*p)->next;
  }
  wrap_unlock();
  return 0;
}
int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) {
  Wrap* cw = wrap_for(c, 1, NULL, 1);
  Wrap* mw = wrap_for(m, 0, NULL, 1);
  return real_cond_wait(&cw->cond, &mw->mutex);
}
int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m,
                           const struct timespec* t) {
  Wrap* cw = wrap_for(c, 1, NULL, 1);
  Wrap* mw = wrap_for(m, 0, NULL, 1);
  return real_cond_timedwait(&cw->cond, &mw->mutex, t);
}
int pthread_cond_signal(pthread_cond_t* c) {
  Wrap* w = wrap_for(c, 1, NULL, 1);
  return real_cond_signal(&w->cond);
}
int pthread_cond_broadcast(pthread_cond_t* c) {
  Wrap* w = wrap_for(c, 1, NULL, 1);
  return real_cond_broadcast(&w->cond);
}
#endif // AST_BUILD

#ifdef C_REF
#include "td_ref_fragment.c"
#else
#define td_log td_log_variadic
#include "td_ref_ctors.c"
#undef td_log
void td_timer_register(void* task, int32_t deadline_ms);
void td_bridge_fail_handle(void* handle);
/* R8: sched/TTS lock storage is single-definition in R5/R7; the
   R6-only subset build provides the zero storage here. */
char g_td_sched_lock[64] __attribute__((aligned(8)));
char g_td_tts_lock[64] __attribute__((aligned(8)));
void* td_task_delay_ms(int32_t deadline_ms);
int32_t td_rt_await_suspend(void* awaited, void* waiter, int32_t next);
void* td_task_new_await(void* frame, void* entry);
int32_t td_task_await_pool_live_workers(void);
/* Slim-round rearm slots (R5/R7/R8 owners absent in the
   R6-only subset build; same stubs as demo_main.c). */
void td_rt7_permission_rearm(void) {}
void td_rt5_rearm_touch(void) {}
void td_rt7_rearm_activity_result(void) {}
void td_rt8_rearm_task_event(void) {}
#endif

// ---- shared test helpers
static TdString* mk_str(const char* s) {
  TdString* out = calloc(1, sizeof(TdString));
  out->len = (int64_t)strlen(s);
  out->data = s;
  return out;
}
static void* mk_frame(void) { return calloc(1, 128); }
static int g_entry_runs = 0;
static int g_entry_order[64];
static int g_entry_order_n = 0;
static pthread_mutex_t g_order_lock = PTHREAD_MUTEX_INITIALIZER;
static void record(int v) {
  pthread_mutex_lock(&g_order_lock);
  if (g_entry_order_n < 64) g_entry_order[g_entry_order_n++] = v;
  pthread_mutex_unlock(&g_order_lock);
}
static void print_order(const char* what) {
  printf("%s order=", what);
  for (int i = 0; i < g_entry_order_n; i++)
    printf("%s%d", i ? "," : "", g_entry_order[i]);
  printf("\n");
  fflush(stdout);
}
// Entry that completes with result = frame slot +56 (test arg).
static void entry_complete(void* frame) {
  __sync_add_and_fetch(&g_entry_runs, 1);
  int64_t v;
  memcpy(&v, (char*)frame + 56, 8);
  record((int)v);
  memcpy((char*)frame + 48, &v, 8);
  void* task;
  memcpy(&task, (char*)frame + 16, 8);
  td_task_complete(task);
}
// Entry that suspends (returns without completing); second run
// (state already 1) completes.
static void entry_suspend_once(void* frame) {
  __sync_add_and_fetch(&g_entry_runs, 1);
  int32_t state;
  memcpy(&state, (char*)frame + 8, 4);
  record(100 + state);
  if (state == 0) {
    state = 1;
    memcpy((char*)frame + 8, &state, 4);
    return;
  }
  int64_t v = 77;
  memcpy((char*)frame + 48, &v, 8);
  void* task;
  memcpy(&task, (char*)frame + 16, 8);
  td_task_complete(task);
}
static void wait_done(void* task) {
  for (int i = 0; i < 5000 && !td_task_is_done(task); i++) {
    td_task_drain_ui_resumes();
    usleep(1000);
  }
}
static int64_t now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void* framed_task(void (*entry)(void*), int64_t arg) {
  void* frame = mk_frame();
  memcpy((char*)frame + 56, &arg, 8);
  return td_task_new(frame, (void*)entry);
}
static void* platform_result(int64_t v) {
  void* t = td_task_new_platform();
  td_task_complete_with_result(t, v);
  return t;
}
static int64_t result_of(void* t) {
  void* w = td_task_new_platform();
  return td_task_await_register(t, w);
}
static int mode_core(void) {
  int done = td_task_is_done(NULL);
  int state = td_task_state(NULL);
  int home = td_task_home_sched(NULL);
  int err = td_task_error_code(NULL);
  int msgnull = td_task_error_message(NULL) == NULL;
  CASE("nulls done=%d state=%d home=%d err=%d msg=%d", done, state, home, err, msgnull);
  int on_ui_before = td_task_on_ui_thread();
  CASE("on_ui before=%d", on_ui_before);
  void* a = framed_task(entry_complete, 41);
  int on_ui_after = td_task_on_ui_thread();
  CASE("new state=%d home=%d done=%d on_ui=%d", td_task_state(a),
       td_task_home_sched(a), td_task_is_done(a), on_ui_after);
  td_task_resume(a);
  CASE("after resume queued depth=%d runs=%d state=%d",
       td_task_ui_queue_depth(), g_entry_runs, td_task_state(a));
  int drained = td_task_drain_ui_resumes();
  CASE("drain=%d state=%d runs=%d", drained, td_task_state(a), g_entry_runs);
  void* waiter = td_task_new_platform();
  int64_t awaited = td_task_await_register(a, waiter);
  CASE("await ok result=%lld waiter_state=%d", (long long)awaited,
       td_task_state(waiter));
  td_task_finish(a);
  int cancel_terminal = td_task_cancel(a);
  CASE("finish terminal state=%d cancel=%d", td_task_state(a), cancel_terminal);
  TdString* msg = mk_str("boom");
  void* f = td_task_new_platform();
  td_task_fail(f, 7, msg);
  void* w2 = framed_task(entry_complete, 99);
  int64_t fail_ret = td_task_await_register(f, w2);
  CASE("await failed ret=%lld waiter_state=%d err=%d msg_same=%d",
       (long long)fail_ret, td_task_state(w2), td_task_error_code(w2),
       td_task_error_message(w2) == msg);
  void* c = td_task_new_platform();
  int cancel1 = td_task_cancel(c);
  int cancel2 = td_task_cancel(c);
  CASE("cancel pending=%d state=%d err=%d again=%d", cancel1,
       td_task_state(c), td_task_error_code(c), cancel2);
  void* w3 = td_task_new_platform();
  int64_t cancel_ret = td_task_await_register(c, w3);
  CASE("await cancelled ret=%lld waiter_state=%d err=%d",
       (long long)cancel_ret, td_task_state(w3), td_task_error_code(w3));
  void* self = td_task_new_platform();
  int64_t self_ret = td_task_await_register(self, self);
  CASE("await self ret=%lld state=%d", (long long)self_ret, td_task_state(self));
  int64_t null_ret = td_task_await_register(NULL, self);
  CASE("await null ret=%lld", (long long)null_ret);
  void* pend = td_task_new_platform();
  void* w4 = framed_task(entry_suspend_once, 0);
  td_task_resume(w4);
  td_task_drain_ui_resumes();
  CASE("suspended runs=%d state=%d", g_entry_runs, td_task_state(w4));
  int64_t pend_ret = td_task_await_register(pend, w4);
  CASE("await pending ret=%lld waiter_state=%d", (long long)pend_ret,
       td_task_state(w4));
  int64_t pend_ret2 = td_task_await_register(pend, w4);
  CASE("await pending again ret=%lld", (long long)pend_ret2);
  td_task_complete_with_result(pend, 123);
  CASE("complete waiter queued depth=%d state=%d", td_task_ui_queue_depth(),
       td_task_state(w4));
  int drained2 = td_task_drain_ui_resumes();
  CASE("drain waiter=%d state=%d", drained2, td_task_state(w4));
  int64_t waiter_result = result_of(w4);
  CASE("waiter result=%lld", (long long)waiter_result);
  void* pend2 = td_task_new_platform();
  void* w5 = framed_task(entry_suspend_once, 0);
  td_task_resume(w5); td_task_drain_ui_resumes();
  td_task_await_register(pend2, w5);
  int runs_before = g_entry_runs;
  int cancel_waiter = td_task_cancel(w5);
  CASE("cancel waiter=%d state=%d", cancel_waiter, td_task_state(w5));
  td_task_complete_with_result(pend2, 5);
  CASE("after awaited complete depth=%d extra_runs=%d",
       td_task_ui_queue_depth(), g_entry_runs - runs_before);
  td_task_drain_ui_resumes();
  CASE("after drain extra_runs=%d", g_entry_runs - runs_before);
  union { float f; int32_t i; } fu; fu.f = 1.5f;
  void* ft = platform_result(fu.i);
  void* fw = td_task_new_platform();
  float fv = td_task_await_register_f32(ft, fw);
  CASE("await f32 %.3f", (double)fv);
  union { double d; int64_t i; } du; du.d = -2.25;
  void* dt = platform_result(du.i);
  void* dw = td_task_new_platform();
  double dv = td_task_await_register_f64(dt, dw);
  CASE("await f64 %.3f", dv);
  void* r1 = td_task_new_platform();
  int reg1 = td_task_registry_register(1001, r1);
  int lookup_same = td_task_registry_lookup(1001) == r1;
  int reg_dup = td_task_registry_register(1001, r1);
  CASE("registry add=%d lookup_same=%d dup=%d", reg1, lookup_same, reg_dup);
  td_task_complete_with_result(r1, 1);
  int lookup_null = td_task_registry_lookup(1001) == NULL;
  CASE("registry terminal lookup_null=%d", lookup_null);
  int added = 0;
  for (int i = 0; i < 40; i++) {
    void* t = td_task_new_platform();
    if (td_task_registry_register(2000 + i, t)) added++;
  }
  CASE("registry capacity added=%d", added);
  td_task_registry_remove(2000);
  void* r2 = td_task_new_platform();
  int reg2 = td_task_registry_register(3000, r2);
  int lookup2 = td_task_registry_lookup(3000) == r2;
  CASE("registry after remove add=%d lookup_same=%d", reg2, lookup2);
  print_order("core");
  return 0;
}

static struct { void* vtable; int64_t len; int64_t elems[8]; } pack_array;
static void* pack(int64_t a, int64_t b, int64_t c, int64_t d) {
  pack_array.vtable = NULL;
  pack_array.len = 4;
  pack_array.elems[0] = a; pack_array.elems[1] = b;
  pack_array.elems[2] = c; pack_array.elems[3] = d;
  return &pack_array;
}
static void* bridge_task(void* handle, int event, TdString* filter,
                         int kind, int fail_event, int filter_int, int alt) {
  void* t = td_task_new_platform();
  int ok = td_bridge_register(handle, event, filter, t, kind, fail_event,
                              filter_int, alt);
  CASE("bridge register event=%d kind=%d ok=%d", event, kind, ok);
  return t;
}
static int mode_bridge(void) {
  void* h = (void*)(intptr_t)0xB001;
  TdString* act = mk_str("com.example.ACT");
  TdString* other = mk_str("com.example.OTHER");
  void* key = bridge_task(h, TD_EVENT_KEY_DOWN, NULL, TD_BRIDGE_RESULT_INT, 0, 0, 0);
  int lookup_same = td_bridge_lookup(h, TD_EVENT_KEY_DOWN, NULL) == key;
  CASE("lookup key same=%d", lookup_same);
  int wrong = td_bridge_complete((void*)(intptr_t)0xB002, TD_EVENT_KEY_DOWN, pack(65,0,0,0));
  CASE("complete wrong handle=%d state=%d", wrong, td_task_state(key));
  int completed = td_bridge_complete(h, TD_EVENT_KEY_DOWN, pack(65,0,0,0));
  int64_t key_result = result_of(key);
  CASE("complete key=%d state=%d result=%lld", completed, td_task_state(key),
       (long long)key_result);
  void* bc = bridge_task(h, TD_EVENT_BROADCAST, act, TD_BRIDGE_RESULT_BROADCAST, 0, 0, 0);
  int mismatch = td_bridge_complete(h, TD_EVENT_BROADCAST,
      pack((int64_t)(intptr_t)other, 0x1234, 0, 0));
  CASE("broadcast mismatch=%d state=%d", mismatch, td_task_state(bc));
  int matched = td_bridge_complete(h, TD_EVENT_BROADCAST,
      pack((int64_t)(intptr_t)act, 0x1234, 0, 0));
  int bc_nonnull = result_of(bc) != 0;
  CASE("broadcast match=%d state=%d result_nonnull=%d", matched,
       td_task_state(bc), bc_nonnull);
  void* empty = bridge_task(h, TD_EVENT_BROADCAST, mk_str(""),
                            TD_BRIDGE_RESULT_BROADCAST, 0, 0, 0);
  int empty_completed = td_bridge_complete(h, TD_EVENT_BROADCAST,
      pack((int64_t)(intptr_t)mk_str(""), 0x1234, 0, 0));
  CASE("broadcast empty filter complete=%d state=%d", empty_completed,
       td_task_state(empty));
  td_bridge_remove_task(empty);
  int empty_lookup_null = td_bridge_lookup(h, TD_EVENT_BROADCAST, mk_str("")) == NULL;
  CASE("lookup after remove null=%d", empty_lookup_null);
  void* touch = bridge_task(h, TD_EVENT_TOUCH_DOWN, NULL, TD_BRIDGE_RESULT_TOUCH, 0, 0, 0);
  int touch_completed = td_bridge_complete(h, TD_EVENT_TOUCH_DOWN, pack(10,20,0,0));
  int touch_nonnull = result_of(touch) != 0;
  CASE("touch complete=%d state=%d result_nonnull=%d", touch_completed,
       td_task_state(touch), touch_nonnull);
  TdString* url = mk_str("https://example.invalid/");
  void* page = bridge_task(h, TD_EVENT_PAGE_FINISHED, NULL, TD_BRIDGE_RESULT_TEXT,
                           TD_EVENT_PAGE_ERROR, 0, 0);
  int page_completed = td_bridge_complete(h, TD_EVENT_PAGE_FINISHED,
      pack((int64_t)(intptr_t)url,0,0,0));
  int page_is_url = result_of(page) == (int64_t)(intptr_t)url;
  CASE("page complete=%d state=%d result_is_url=%d", page_completed,
       td_task_state(page), page_is_url);
  void* page_fail = bridge_task(h, TD_EVENT_PAGE_FINISHED, NULL, TD_BRIDGE_RESULT_TEXT,
                                TD_EVENT_PAGE_ERROR, 0, 0);
  TdString* emsg = mk_str("net down");
  int fail_completed = td_bridge_complete(h, TD_EVENT_PAGE_ERROR,
      pack((int64_t)(intptr_t)url, 404, (int64_t)(intptr_t)emsg, 0));
  CASE("page fail event=%d state=%d err=%d msg_same=%d", fail_completed,
       td_task_state(page_fail), td_task_error_code(page_fail),
       td_task_error_message(page_fail) == emsg);
  void* actres = bridge_task(h, TD_EVENT_ACTIVITY_RESULT, NULL,
                             TD_BRIDGE_RESULT_ACTIVITY_RESULT, 0, 42, 0);
  int act_mismatch = td_bridge_complete(h, TD_EVENT_ACTIVITY_RESULT, pack(41,1,0x55,0x66));
  CASE("activity mismatch=%d state=%d", act_mismatch, td_task_state(actres));
  int act_match = td_bridge_complete(h, TD_EVENT_ACTIVITY_RESULT, pack(42,1,0x55,0x66));
  int act_nonnull = result_of(actres) != 0;
  CASE("activity match=%d state=%d result_nonnull=%d", act_match,
       td_task_state(actres), act_nonnull);
  void* overlay = bridge_task(h, TD_EVENT_OVERLAY_TOUCH, NULL,
                              TD_BRIDGE_RESULT_OVERLAY_TOUCH, 0, 0, 0);
  int overlay_completed = td_bridge_complete(h, TD_EVENT_OVERLAY_TOUCH, pack(1,30,40,0));
  int overlay_nonnull = result_of(overlay) != 0;
  CASE("overlay complete=%d state=%d result_nonnull=%d", overlay_completed,
       td_task_state(overlay), overlay_nonnull);
  void* prog = bridge_task(h, TD_EVENT_PAGE_PROGRESS, NULL, TD_BRIDGE_RESULT_PROGRESS,
                           0, 80, TD_EVENT_PAGE_FINISHED);
  int below = td_bridge_complete(h, TD_EVENT_PAGE_PROGRESS,
      pack((int64_t)(intptr_t)url, 50, 0, 0));
  CASE("progress below=%d state=%d", below, td_task_state(prog));
  int reached = td_bridge_complete(h, TD_EVENT_PAGE_PROGRESS,
      pack((int64_t)(intptr_t)url, 80, 0, 0));
  int prog_nonnull = result_of(prog) != 0;
  CASE("progress reach=%d state=%d result_nonnull=%d", reached,
       td_task_state(prog), prog_nonnull);
  void* prog2 = bridge_task(h, TD_EVENT_PAGE_PROGRESS, NULL, TD_BRIDGE_RESULT_PROGRESS,
                            0, 80, TD_EVENT_PAGE_FINISHED);
  int alt = td_bridge_complete(h, TD_EVENT_PAGE_FINISHED,
      pack((int64_t)(intptr_t)url,0,0,0));
  CASE("progress alt finished=%d state=%d", alt, td_task_state(prog2));
  void* term = bridge_task(h, TD_EVENT_KEY_UP, NULL, TD_BRIDGE_RESULT_INT, 0, 0, 0);
  td_task_cancel(term);
  int term_completed = td_bridge_complete(h, TD_EVENT_KEY_UP, pack(66,0,0,0));
  int term_lookup_null = td_bridge_lookup(h, TD_EVENT_KEY_UP, NULL) == NULL;
  CASE("complete cancelled entry=%d lookup_null=%d", term_completed, term_lookup_null);
  void* d1 = bridge_task(h, TD_EVENT_KEY_DOWN, NULL, TD_BRIDGE_RESULT_INT, 0, 0, 0);
  void* d2 = bridge_task(h, TD_EVENT_KEY_DOWN, NULL, TD_BRIDGE_RESULT_INT, 0, 0, 0);
  int dup_completed = td_bridge_complete(h, TD_EVENT_KEY_DOWN, pack(67,0,0,0));
  int64_t d1_result = result_of(d1);
  int64_t d2_result = result_of(d2);
  CASE("duplicate complete=%d states=%d,%d results=%lld,%lld", dup_completed,
       td_task_state(d1), td_task_state(d2), (long long)d1_result,
       (long long)d2_result);
  void* fh = bridge_task(h, TD_EVENT_TOUCH_UP, NULL, TD_BRIDGE_RESULT_TOUCH, 0, 0, 0);
  td_bridge_fail_handle(h);
  CASE("fail_handle state=%d err=%d", td_task_state(fh), td_task_error_code(fh));
  td_test_reset_bridge();
  int added = 0;
  for (int i = 0; i < 40; i++) {
    void* t = td_task_new_platform();
    if (td_bridge_register(h, TD_EVENT_KEY_DOWN, NULL, t,
                           TD_BRIDGE_RESULT_INT, 0, 0, 0)) added++;
  }
  CASE("bridge capacity added=%d", added);
  td_test_reset_bridge();
  int reset_lookup_null = td_bridge_lookup(h, TD_EVENT_KEY_DOWN, NULL) == NULL;
  CASE("after reset lookup_null=%d", reset_lookup_null);
  return 0;
}

static int mode_timer(void) {
  int started_before = td_test_timer_started();
  CASE("timer started before=%d", started_before);
  void* t = td_task_new_platform();
  int64_t start = now_ms();
  td_timer_register(t, 150);
  int started_after = td_test_timer_started();
  CASE("timer started after=%d state=%d", started_after, td_task_state(t));
  usleep(20000);
  CASE("before deadline state=%d", td_task_state(t));
  wait_done(t);
  int64_t elapsed = now_ms() - start;
  CASE("after deadline state=%d err=%d elapsed_ge_120=%d", td_task_state(t),
       td_task_error_code(t), elapsed >= 120);
  void* t2 = td_task_new_platform();
  td_timer_register(t2, 50);
  td_task_complete_with_result(t2, 9);
  usleep(80000);
  int64_t t2_result = result_of(t2);
  CASE("completed before deadline state=%d result=%lld", td_task_state(t2),
       (long long)t2_result);
  void* t3 = td_task_new_platform();
  td_timer_register(t3, 50);
  td_test_reset_timer();
  usleep(80000);
  CASE("reset clears state=%d", td_task_state(t3));
  td_task_cancel(t3);
  void* t4 = td_task_new_platform();
  td_timer_register(t4, 0);
  usleep(30000);
  CASE("zero deadline state=%d", td_task_state(t4));
  td_task_cancel(t4);
  return 0;
}

static int mode_group(void) {
  void* g = calloc(1, 16);
  void* empty_done = td_task_group_all_done(g);
  CASE("empty all_done state=%d", td_task_state(empty_done));
  void* a = td_task_new_platform();
  void* b = td_task_new_platform();
  td_task_group_start(g, a);
  td_task_group_start(g, b);
  void* done = td_task_group_all_done(g);
  CASE("pending all_done state=%d", td_task_state(done));
  td_task_complete_with_result(a, 1);
  CASE("one done all_done state=%d", td_task_state(done));
  TdString* msg = mk_str("group boom");
  td_task_fail(b, 12, msg);
  CASE("all done state=%d err=%d msg_same=%d", td_task_state(done),
       td_task_error_code(done), td_task_error_message(done) == msg);
  void* g2 = calloc(1, 16);
  void* c = td_task_new_platform();
  void* d = td_task_new_platform();
  td_task_group_start(g2, c);
  td_task_group_start(g2, d);
  td_task_cancel(c);
  td_task_fail(d, 13, msg);
  void* done2 = td_task_group_all_done(g2);
  CASE("first outcome cancel state=%d err=%d", td_task_state(done2),
       td_task_error_code(done2));
  void* g3 = calloc(1, 16);
  void* e = td_task_new_platform();
  td_task_group_start(g3, e);
  td_task_group_start(g, e);
  void* done3 = td_task_group_all_done(g3);
  td_task_group_cancel_all(g3);
  CASE("cancel_all member state=%d done state=%d err=%d", td_task_state(e),
       td_task_state(done3), td_task_error_code(done3));
  void* g4 = calloc(1, 16);
  void* f = platform_result(3);
  td_task_group_start(g4, f);
  void* done4 = td_task_group_all_done(g4);
  CASE("terminal member all_done state=%d", td_task_state(done4));
  return 0;
}

static void* unknown_thread_main(void* arg) {
  void** out = arg;
  void* frame = mk_frame();
  int64_t v = 55;
  memcpy((char*)frame + 56, &v, 8);
  *out = td_task_new(frame, (void*)entry_complete);
  return NULL;
}
static int mode_pool(void) {
  void* ui_task = td_task_new_platform();
  (void)ui_task;
  int32_t size = td_task_pool_size();
  int live_before = td_task_pool_live_workers();
  CASE("pool size in range=%d live_before=%d", size >= 1 && size <= 64, live_before);
  void* task = NULL;
  pthread_t th;
  pthread_create(&th, NULL, unknown_thread_main, &task);
  pthread_join(th, NULL);
  int32_t home = td_task_home_sched(task);
  CASE("unknown thread home in pool=%d", home >= 1 && home <= size);
  td_task_resume(task);
  wait_done(task);
  int64_t result = result_of(task);
  int live_after = td_task_pool_live_workers() > 0;
  CASE("pool task state=%d result=%lld live_after=%d", td_task_state(task),
       (long long)result, live_after);
  print_order("pool");
  td_task_pool_stop();
  td_task_pool_wait_stopped();
  CASE("pool stopped live=%d", td_task_pool_live_workers());
  void* task2 = NULL;
  pthread_create(&th, NULL, unknown_thread_main, &task2);
  pthread_join(th, NULL);
  int runs_before = g_entry_runs;
  td_task_resume(task2);
  CASE("stopped pool inline state=%d runs_delta=%d", td_task_state(task2),
       g_entry_runs - runs_before);
  td_test_reset_tasks();
  CASE("after reset live=%d depth=%d", td_task_pool_live_workers(),
       td_task_ui_queue_depth());
  return 0;
}

static int mode_dedicated(void) {
  int live_before = td_task_dedicated_live_count();
  CASE("dedicated live before=%d", live_before);
  void* frame = mk_frame();
  int64_t v = 66;
  memcpy((char*)frame + 56, &v, 8);
  void* task = td_task_new_dedicated(frame, (void*)entry_complete);
  int home_above = td_task_home_sched(task) > td_task_pool_size();
  CASE("dedicated home above pool=%d state=%d", home_above, td_task_state(task));
  td_task_resume(task);
  wait_done(task);
  for (int i = 0; i < 2000 && td_task_dedicated_live_count() != 0; i++) usleep(1000);
  int64_t result = result_of(task);
  CASE("dedicated state=%d result=%lld live_after=%d", td_task_state(task),
       (long long)result, td_task_dedicated_live_count());
  print_order("dedicated");
  void* frame2 = mk_frame();
  void* task2 = td_task_new_dedicated(frame2, (void*)entry_suspend_once);
  td_task_resume(task2);
  for (int i = 0; i < 2000 && g_entry_runs < 2; i++) usleep(1000);
  CASE("dedicated suspended state=%d runs=%d", td_task_state(task2), g_entry_runs);
  td_task_resume(task2);
  wait_done(task2);
  for (int i = 0; i < 2000 && td_task_dedicated_live_count() != 0; i++) usleep(1000);
  int64_t result2 = result_of(task2);
  CASE("dedicated resumed state=%d result=%lld live=%d", td_task_state(task2),
       (long long)result2, td_task_dedicated_live_count());
  print_order("dedicated2");
  return 0;
}

static int fake_post(void* env, void* handler, void* mid, void* runnable) {
  (void)env; (void)handler; (void)mid; (void)runnable;
  g_post_count++;
  return g_post_result;
}
static int mode_ui(void) {
  td_test_set_ui_post_fn(fake_post);
  g_handler = (void*)(intptr_t)0xAA11;
  g_activity = (void*)(intptr_t)0xAC71;
#ifdef C_REF
  g_td_ui_handler = g_handler;
  g_td_activity_jobject = g_activity;
#endif
  void* a = framed_task(entry_complete, 21);
  void* b = framed_task(entry_complete, 22);
  td_task_resume(a);
  td_task_resume(b);
  CASE("ui queued depth=%d posts=%d runs=%d", td_task_ui_queue_depth(),
       g_post_count, g_entry_runs);
  td_on_ui_resume();
  CASE("ui after tick depth=%d states=%d,%d", td_task_ui_queue_depth(),
       td_task_state(a), td_task_state(b));
  print_order("ui");
  td_on_ui_resume();
  CASE("ui empty tick posts=%d", g_post_count);
  g_post_result = 0;
  void* c = framed_task(entry_complete, 23);
  td_task_resume(c);
  CASE("ui post fail depth=%d posts=%d", td_task_ui_queue_depth(), g_post_count);
  int drained = td_task_drain_ui_resumes();
  CASE("ui drain after post fail=%d state=%d", drained, td_task_state(c));
  g_post_result = 1;
  g_handler = NULL;
  g_activity = NULL;
#ifdef C_REF
  g_td_ui_handler = NULL;
  g_td_activity_jobject = NULL;
#endif
  void* d = framed_task(entry_complete, 24);
  td_task_resume(d);
  CASE("ui no handler depth=%d posts=%d", td_task_ui_queue_depth(), g_post_count);
  int drained2 = td_task_drain_ui_resumes();
  CASE("ui no handler drain=%d state=%d", drained2, td_task_state(d));
  td_test_set_ui_post_fn(NULL);
  return 0;
}

#ifdef AST_BUILD
static int mode_delay(void) {
  int64_t start = now_ms();
  void* t = td_task_delay_ms(150);
  CASE("delay state=%d", td_task_state(t));
  usleep(20000);
  CASE("delay before state=%d", td_task_state(t));
  wait_done(t);
  int elapsed_ok = now_ms() - start >= 120;
  CASE("delay after state=%d elapsed_ge_120=%d", td_task_state(t), elapsed_ok);
  void* t2 = td_task_delay_ms(0);
  CASE("delay zero state=%d", td_task_state(t2));
  void* pend = td_task_delay_ms(5000);
  void* waiter = framed_task(entry_suspend_once, 0);
  td_task_resume(waiter); td_task_drain_ui_resumes();
  int suspend_rc = td_rt_await_suspend(pend, waiter, 1);
  CASE("await_suspend pending=%d", suspend_rc);
  int cancel_rc = td_task_cancel(waiter);
  CASE("cancel waiter=%d", cancel_rc);
  td_task_cancel(pend);
  void* done = platform_result(4242);
  void* waiter2 = framed_task(entry_complete, 1);
  int done_rc = td_rt_await_suspend(done, waiter2, 1);
  CASE("await_suspend done=%d", done_rc);
  return 0;
}
/* Await-pool scheduling (2026-12-15 bench coroutine): the
   dedicated==2 branch in td_rt6_task_new_impl was dead
   (`dedicated != 0` matched first), so every awaited
   synchronous call spawned a dedicated thread (home above
   pool) instead of using the fixed 4-worker await pool
   (home -(idx+1)). Old runtime fails the home case. */
static int mode_awaitpool(void) {
  void* frame = mk_frame();
  int64_t v = 77;
  memcpy((char*)frame + 56, &v, 8);
  void* task = td_task_new_await(frame, (void*)entry_complete);
  int32_t home = td_task_home_sched(task);
  CASE("awaitpool home in await range=%d", home >= -4 && home <= -1);
  td_task_resume(task);
  wait_done(task);
  int64_t result = result_of(task);
  CASE("awaitpool state=%d result=%lld live_workers=%d dedicated_live=%d",
       td_task_state(task), (long long)result,
       td_task_await_pool_live_workers() > 0,
       td_task_dedicated_live_count());
  return 0;
}
static int mode_canary(void) {
  char storage[64];
  memset(storage, 0x5A, sizeof(storage));
  pthread_mutex_t* m = (pthread_mutex_t*)storage;
  pthread_mutex_init(m, NULL);
  pthread_mutex_lock(m);
  pthread_mutex_unlock(m);
  pthread_mutex_destroy(m);
  int untouched = 1;
  for (size_t i = 0; i < sizeof(storage); i++)
    if ((unsigned char)storage[i] != 0x5A) untouched = 0;
  CASE("mutex storage untouched=%d", untouched);
  memset(storage, 0xA5, sizeof(storage));
  pthread_cond_t* c = (pthread_cond_t*)storage;
  pthread_cond_init(c, NULL);
  pthread_cond_signal(c);
  pthread_cond_broadcast(c);
  pthread_cond_destroy(c);
  untouched = 1;
  for (size_t i = 0; i < sizeof(storage); i++)
    if ((unsigned char)storage[i] != 0xA5) untouched = 0;
  CASE("cond storage untouched=%d", untouched);
  return 0;
}
#endif

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  const char* mode = argv[1];
  int rc = 2;
  if (!strcmp(mode, "core")) rc = mode_core();
  else if (!strcmp(mode, "bridge")) rc = mode_bridge();
  else if (!strcmp(mode, "timer")) rc = mode_timer();
  else if (!strcmp(mode, "group")) rc = mode_group();
  else if (!strcmp(mode, "pool")) rc = mode_pool();
  else if (!strcmp(mode, "dedicated")) rc = mode_dedicated();
  else if (!strcmp(mode, "ui")) rc = mode_ui();
#ifdef AST_BUILD
  else if (!strcmp(mode, "delay")) rc = mode_delay();
  else if (!strcmp(mode, "awaitpool")) rc = mode_awaitpool();
  else if (!strcmp(mode, "canary")) rc = mode_canary();
#endif
  printf("DONE %s cases=%d\n", mode, g_case);
  fflush(stdout);
  return rc;
}
