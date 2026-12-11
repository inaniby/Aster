// P5 R5 libandroid stub: one source, two link shapes.
//   C reference: linked into the host harness, providing the strong
//     definitions for td_runtime.c's weak declarations.
//   .ast version: built as libandroid.so (aarch64) so the runtime's
//     dlopen("libandroid.so") probe finds it (success leg); absent
//     from LD_LIBRARY_PATH it is the missing leg. Variants omit
//     AMotionEvent_getY (STUB_OMIT_GETY: input family incomplete)
//     or ANativeWindow_getFormat/setBuffersGeometry
//     (STUB_OMIT_FORMAT: optional window fns absent).
// Every call prints one transcript line; objects are identified by
// the int32 id in their first field (harness convention), never by
// address, so host and qemu transcripts compare byte for byte.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static int oid(const void* p) { return p ? *(const int32_t*)p : -1; }
static void line(void) { fflush(stdout); }

// ---- scripted input events
typedef struct {
  int32_t id;
  int32_t type;
  int32_t action;
  int32_t code;
  float x, y;
  int32_t pre_dispatch;
  int32_t is_null;
} StubEvent;
static StubEvent g_events[64];
static int g_event_head = 0, g_event_tail = 0;
static int g_next_event_id = 1;

// ---- looper / window state
static int32_t g_looper_thread_id = 900;
static int32_t g_looper_prepared_id = 901;
static int g_looper_mode = 0;  // 0 thread ok, 1 prepare, 2 both NULL
static int32_t g_win_w = 4, g_win_h = 3, g_win_format = 1;
static int32_t g_buf_stride = 6;
static int32_t g_lock_rc = 0, g_geom_rc = 0, g_bits_null = 0;
static unsigned char g_pixels[8192];

void td_stub_reset(void) {
  g_event_head = g_event_tail = 0;
  g_next_event_id = 1;
  g_looper_mode = 0;
  g_win_w = 4; g_win_h = 3; g_win_format = 1;
  g_buf_stride = 6; g_lock_rc = 0; g_geom_rc = 0; g_bits_null = 0;
  memset(g_pixels, 0xAA, sizeof(g_pixels));
}
void td_stub_push(int32_t type, int32_t action, int32_t code,
                  double x, double y, int32_t pre_dispatch) {
  StubEvent* e = &g_events[g_event_tail++];
  e->id = g_next_event_id++;
  e->type = type; e->action = action; e->code = code;
  e->x = (float)x; e->y = (float)y;
  e->pre_dispatch = pre_dispatch; e->is_null = 0;
}
void td_stub_push_null(void) {
  StubEvent* e = &g_events[g_event_tail++];
  memset(e, 0, sizeof(*e));
  e->id = g_next_event_id++;
  e->is_null = 1;
}
void td_stub_set_looper(int32_t mode) { g_looper_mode = mode; }
void td_stub_set_window(int32_t w, int32_t h, int32_t format,
                        int32_t stride, int32_t lock_rc,
                        int32_t bits_null, int32_t geom_rc) {
  g_win_w = w; g_win_h = h; g_win_format = format;
  g_buf_stride = stride; g_lock_rc = lock_rc;
  g_bits_null = bits_null; g_geom_rc = geom_rc;
  memset(g_pixels, 0xAA, sizeof(g_pixels));
}
void td_stub_dump_pixels(void) {
  int bpp = g_win_format == 4 ? 2 : g_win_format == 3 ? 3 : 4;
  printf("STUB pixels fmt=%d stride=%d:", (int)g_win_format,
         (int)g_buf_stride);
  for (int32_t y = 0; y < g_win_h; y++) {
    printf(" [");
    for (int32_t i = 0; i < g_buf_stride * bpp; i++)
      printf("%02x", g_pixels[y * g_buf_stride * bpp + i]);
    printf("]");
  }
  printf("\n");
  line();
}

// ---- ALooper / AInputQueue / AInputEvent
void* ALooper_forThread(void) {
  printf("ANDROID ALooper_forThread -> %s\n",
         g_looper_mode == 0 ? "looper900" : "NULL");
  line();
  return g_looper_mode == 0 ? (void*)&g_looper_thread_id : NULL;
}
void* ALooper_prepare(int opts) {
  printf("ANDROID ALooper_prepare(%d) -> %s\n", opts,
         g_looper_mode == 1 ? "looper901" : "NULL");
  line();
  return g_looper_mode == 1 ? (void*)&g_looper_prepared_id : NULL;
}
void AInputQueue_attachLooper(void* queue, void* looper, int ident,
                              int (*callback)(int, int, void*),
                              void* data) {
  printf("ANDROID attachLooper queue=%d looper=%d ident=%d cb=%s data=%s\n",
         oid(queue), oid(looper), ident,
         callback ? "nonnull" : "NULL", data ? "nonnull" : "NULL");
  line();
}
void AInputQueue_detachLooper(void* queue) {
  printf("ANDROID detachLooper queue=%d\n", oid(queue));
  line();
}
int32_t AInputQueue_getEvent(void* queue, void** out) {
  if (g_event_head >= g_event_tail) {
    printf("ANDROID getEvent queue=%d -> -1\n", oid(queue));
    line();
    return -1;
  }
  StubEvent* e = &g_events[g_event_head++];
  if (e->is_null) {
    *out = NULL;
    printf("ANDROID getEvent queue=%d -> 0 NULL\n", oid(queue));
  } else {
    *out = e;
    printf("ANDROID getEvent queue=%d -> 0 ev=%d\n", oid(queue),
           (int)e->id);
  }
  line();
  return 0;
}
int32_t AInputQueue_preDispatchEvent(void* queue, void* event) {
  StubEvent* e = (StubEvent*)event;
  printf("ANDROID preDispatch queue=%d ev=%d -> %d\n", oid(queue),
         oid(event), (int)e->pre_dispatch);
  line();
  return e->pre_dispatch;
}
void AInputQueue_finishEvent(void* queue, void* event, int handled) {
  printf("ANDROID finishEvent queue=%d ev=%d handled=%d\n", oid(queue),
         oid(event), handled);
  line();
}
int32_t AInputEvent_getType(const void* event) {
  const StubEvent* e = (const StubEvent*)event;
  printf("ANDROID getType ev=%d -> %d\n", oid(event), (int)e->type);
  line();
  return e->type;
}
int32_t AKeyEvent_getAction(const void* event) {
  const StubEvent* e = (const StubEvent*)event;
  printf("ANDROID keyAction ev=%d -> %d\n", oid(event), (int)e->action);
  line();
  return e->action;
}
int32_t AKeyEvent_getKeyCode(const void* event) {
  const StubEvent* e = (const StubEvent*)event;
  printf("ANDROID keyCode ev=%d -> %d\n", oid(event), (int)e->code);
  line();
  return e->code;
}
int32_t AMotionEvent_getAction(const void* event) {
  const StubEvent* e = (const StubEvent*)event;
  printf("ANDROID motionAction ev=%d -> %d\n", oid(event),
         (int)e->action);
  line();
  return e->action;
}
float AMotionEvent_getX(const void* event, size_t pointer_index) {
  const StubEvent* e = (const StubEvent*)event;
  printf("ANDROID motionX ev=%d idx=%d -> %d\n", oid(event),
         (int)pointer_index, (int)e->x);
  line();
  return e->x;
}
#ifndef STUB_OMIT_GETY
float AMotionEvent_getY(const void* event, size_t pointer_index) {
  const StubEvent* e = (const StubEvent*)event;
  printf("ANDROID motionY ev=%d idx=%d -> %d\n", oid(event),
         (int)pointer_index, (int)e->y);
  line();
  return e->y;
}
#endif
void ANativeActivity_finish(void* activity) {
  printf("ANDROID ANativeActivity_finish activity=%s\n",
         activity ? "nonnull" : "NULL");
  line();
}

// ---- ANativeWindow
int32_t ANativeWindow_getWidth(void* window) {
  (void)window;  // no print: C log call arg order is unspecified
  return g_win_w;
}
int32_t ANativeWindow_getHeight(void* window) {
  (void)window;  // no print: C log call arg order is unspecified
  return g_win_h;
}
#ifndef STUB_OMIT_FORMAT
int32_t ANativeWindow_getFormat(void* window) {
  (void)window;  // no print: C log call arg order is unspecified
  return g_win_format;
}
int32_t ANativeWindow_setBuffersGeometry(void* window, int32_t w,
                                         int32_t h, int32_t format) {
  printf("ANDROID setBuffersGeometry win=%d %d x %d fmt=%d -> %d\n",
         oid(window), (int)w, (int)h, (int)format, (int)g_geom_rc);
  line();
  if (g_geom_rc == 0) g_win_format = format;
  return g_geom_rc;
}
#endif
typedef struct {
  int32_t width, height, stride, format;
  void* bits;
  uint32_t reserved[6];
} StubWindowBuffer;
int32_t ANativeWindow_lock(void* window, StubWindowBuffer* out,
                           void* dirty) {
  printf("ANDROID lock win=%d dirty=%s -> %d\n", oid(window),
         dirty ? "nonnull" : "NULL", (int)g_lock_rc);
  line();
  if (g_lock_rc != 0) return g_lock_rc;
  out->width = g_win_w;
  out->height = g_win_h;
  out->stride = g_buf_stride;
  out->format = g_win_format;
  out->bits = g_bits_null ? NULL : (void*)g_pixels;
  return 0;
}
void ANativeWindow_unlockAndPost(void* window) {
  printf("ANDROID unlockAndPost win=%d\n", oid(window));
  line();
}
