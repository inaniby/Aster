// P5 R6 coroutine demo driver: loads the .t demo .so, starts async
// methods, pumps UI resumes until terminal, prints order/result.
// Symbols are passed by check-p5-r6.sh (discovered via nm).
#define _DEFAULT_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <dlfcn.h>
#include <unistd.h>

void* td_alloc(int64_t n) { return malloc(n > 0 ? (size_t)n : 1); }
void td_panic_alloc(int32_t f, int32_t l) {
  fprintf(stderr, "panic alloc %d:%d\n", f, l); abort();
}
void td_log(int warn, const char* msg) {
  printf("LOG %s %s\n", warn ? "warn" : "info", msg); fflush(stdout);
}
int td_log_buf_str(char* b, int p, const char* s) {
  if (!s) s = "(null)";
  while (*s && p < 511) b[p++] = *s++;
  b[p] = 0; return p;
}
int td_log_buf_int(char* b, int p, int32_t v) {
  char t[32]; snprintf(t, sizeof t, "%d", v);
  return td_log_buf_str(b, p, t);
}
void td_log_buf_flush(int warn, char* b) { td_log(warn, b); }
int32_t td_string_eq(const void* a, const void* b) { return a == b; }
void* td_rt_log_print_fn(void) { return NULL; }
void* td_jni_env(void) { return NULL; }
/* r7 permission completion slot rearm (slim 2026-12-14):
   Android-only, no-op in the host fixture. */
void td_rt7_permission_rearm(void) {}
/* R5 carrier-handler slot rearms (slim 2026-12-14): touch /
   activity-result / task-event impls live in r5/r7/r8, which
   this host fixture does not link; no-op here. */
void td_rt5_rearm_touch(void) {}
void td_rt7_rearm_activity_result(void) {}
void td_rt8_rearm_task_event(void) {}
void* td_jni_cached_method(int32_t s) { (void)s; return NULL; }
unsigned char td_jni_call_boolean_method(void* a, void* b, void* c, void* d) {
  (void)a; (void)b; (void)c; (void)d; return 0;
}
int td_jni_check_exception(void* e) { (void)e; return 0; }
void td_jni_detach_current_thread(void) {}
/* P7g await wrapper deletes the captured throwable ref;
   host has no VM, so this is a no-op (r3 defines the real one). */
void td_jni_delete_global_ref_current(void* o) { (void)o; }
void* td_activity_jobject(void) { return NULL; }
void* td_ui_handler(void) { return NULL; }
void* td_bridge_result_touch(int64_t x, int64_t y) { (void)x; (void)y; return NULL; }
void* td_bridge_result_broadcast(void* a, void* b) { (void)a; (void)b; return NULL; }
int64_t td_bridge_result_key(int64_t c) { return c; }
int64_t td_bridge_result_page(void* u) { return (int64_t)(intptr_t)u; }
void* td_bridge_result_activity_result(int32_t a, int32_t b, void* c, void* d) {
  (void)a; (void)b; (void)c; (void)d; return NULL;
}
void* td_bridge_result_overlay_touch(int32_t a, int32_t x, int32_t y) {
  (void)a; (void)x; (void)y; return NULL;
}
void* td_bridge_result_progress(void* u, int32_t p) { (void)u; (void)p; return NULL; }
int64_t td_strlen(const char* s) { return s ? (int64_t)strlen(s) : 0; }
/* Real signature (R1): wrap NUL-terminated bytes into a TdString.
   The pre-R8 lowering called a nonexistent 2-arg
   td_string_from_utf8, which only this stub made appear to work. */
void* td_string_from_cstr(const char* s, int64_t len) {
  struct { void* vtable; int64_t len; const char* data; }* out =
      calloc(1, 24);
  out->len = len; out->data = s; return out;
}
const char* td_rt_task_error_text(void*);
/* R8: sched/TTS lock storage single-defined in R5/R7. */
char g_td_sched_lock[64] __attribute__((aligned(8)));
char g_td_tts_lock[64] __attribute__((aligned(8)));
int32_t td_task_is_done(void*);
int32_t td_task_state(void*);
int32_t td_task_error_code(void*);
int32_t td_task_cancel(void*);
int32_t td_task_drain_ui_resumes(void);
void* td_task_new_platform(void);
int64_t td_task_await_register(void*, void*);

typedef void* (*StartFn)(void);
typedef int32_t (*OrderFn)(void);
static void pump(void* task) {
  for (int i = 0; i < 5000 && !td_task_is_done(task); i++) {
    td_task_drain_ui_resumes();
    usleep(1000);
  }
  td_task_drain_ui_resumes();
}
int main(int argc, char** argv) {
  if (argc != 5) return 2;
  const char* mode = argv[1];
  void* lib = dlopen(argv[2], RTLD_NOW);
  if (!lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  StartFn start = (StartFn)dlsym(lib, argv[3]);
  OrderFn order = (OrderFn)dlsym(lib, argv[4]);
  if (!start || !order) { fprintf(stderr, "dlsym failed\n"); return 1; }
  void* task = start();
  printf("demo %s after-start order=%d state=%d\n", mode, order(),
         td_task_state(task));
  fflush(stdout);
  if (!strcmp(mode, "cancel")) {
    printf("demo cancel cancel=%d\n", td_task_cancel(task));
    usleep(150000);
    td_task_drain_ui_resumes();
    printf("demo cancel final order=%d state=%d err=%d\n", order(),
           td_task_state(task), td_task_error_code(task));
    return 0;
  }
  pump(task);
  void* probe = td_task_new_platform();
  int64_t result = td_task_await_register(task, probe);
  printf("demo %s final order=%d state=%d err=%d result=%lld\n", mode,
         order(), td_task_state(task), td_task_error_code(task),
         (long long)result);
  if (!strcmp(mode, "fail"))
    printf("demo fail errmsg=%s\n", td_rt_task_error_text(task));
  return td_task_is_done(task) ? 0 : 1;
}
