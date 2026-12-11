// diff_main.c — shared differential test main for P5b R1/R2.
//
// The same main is linked twice: once against the extracted C
// reference (ref.c, verbatim td_runtime.c ranges) and once against
// the .ast runtime objects (td_runtime_r1.o + td_runtime_r2.o).
// Identical inputs must produce byte-identical stdout/stderr, exit
// codes, and test-log.txt contents (timestamps normalized by the
// check scripts). Pointer values are never printed; only
// relationships (NULL / equal / distinct / points-at-literal).
//
// Modes (argv[1]): r1 | r2 | strtab | panic:<0-4>:<file>:<line> |
//   allocfail-concat | allocfail-cstr | logcat | threads <dir>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct TdString {
  void* vtable;
  int64_t len;
  const char* data;
} TdString;
typedef struct TdArray {
  void* vtable;
  int64_t len;
  char elems[];
} TdArray;
typedef struct TdStringEntry {
  const char* data;
  int64_t len;
} TdStringEntry;

void* td_alloc(int64_t size);
void td_print(const TdString* text);
int64_t td_strlen(const char* s);
int td_strcmp(const char* a, const char* b);
TdString* td_string_from_utf8(int32_t table_id);
TdString* td_string_concat(const TdString* a, const TdString* b);
int32_t td_string_eq(const TdString* a, const TdString* b);
TdString* td_string_from_cstr(const char* s, int64_t len);
TdArray* td_array_new(int64_t elem_size, int64_t len);
void td_panic_null(int32_t file_id, int32_t line);
void td_panic_bounds(int32_t file_id, int32_t line);
void td_panic_cast(int32_t file_id, int32_t line);
void td_panic_div_zero(int32_t file_id, int32_t line);
void td_panic_alloc(int32_t file_id, int32_t line);
void td_log(int is_warn, const char* msg);
void td_log_code_call_fail(const char* method_name, int32_t reason);
/* td_runtime_common.ast (R8 dedupe) also carries td_on_destroy /
   td_is_current_activity, whose cross-batch deps are not part of
   R1/R2. Weak stubs satisfy the link on the .ast side and yield to
   any real definition on the C side; neither function is called
   by this differential. */
__attribute__((weak)) void* td_jni_env(void) { return NULL; }
__attribute__((weak)) void* td_activity_jobject(void) { return NULL; }
__attribute__((weak)) int32_t td_jni_is_same_object(void* e, void* a,
                                                     void* b) {
  (void)e; return a == b;
}
__attribute__((weak)) void td_unregister_receiver(void* a) { (void)a; }
__attribute__((weak)) void* td_activity_handle(void) { return NULL; }
__attribute__((weak)) void td_set_activity_handle(void* h) { (void)h; }
__attribute__((weak)) void td_js_interface_release_all(void) {}
__attribute__((weak)) void td_bridge_fail_handle(void* h) { (void)h; }
__attribute__((weak)) void* g_td_receiver_owner = NULL;
void td_test_log_init_with_dir(const char* dir);
void td_test_log_close(void);
int64_t td_i64_to_text(int64_t value, char* buf, int64_t cap);
int64_t td_format_log_timestamp(int64_t sec, int64_t nsec, char* buf,
                                int64_t cap);
int32_t td_now_realtime(int64_t* sec, int64_t* nsec);
int32_t td_now_monotonic(int64_t* sec, int64_t* nsec);
void td_deadline_add_ms(int64_t now_sec, int64_t now_nsec,
                        int32_t deadline_ms, int64_t* out_sec,
                        int64_t* out_nsec);
int32_t td_deadline_cmp(int64_t a_sec, int64_t a_nsec, int64_t b_sec,
                        int64_t b_nsec);

// Backend string table fixture. Entry 2 deliberately points into
// the middle of a buffer: data[3] == 'X', proving td_string_from_utf8
// neither copies nor NUL-terminates (len is authoritative).
static const char kNonul[] = "abcXYZ";
#ifndef TD_NO_STRTAB
const TdStringEntry __td_string_table[] = {
    {"", 0},
    {"hello", 5},
    {kNonul, 3},
    {"\xe4\xbd\xa0\xe5\xa5\xbd", 6},
    {"a\0b", 3},
    // Sentinels past the count: with a count symbol id 5+ is NULL;
    // without one there is no bound check and id 5 reads here —
    // the C weak-count semantics, exercised by the variant builds.
    {"sentinel5", 9},
    {"sentinel6", 9},
    {"sentinel7", 9},
};
#ifndef TD_NO_STRTAB_COUNT
const int64_t __td_string_table_count = 5;
#endif
#endif

static int g_cases = 0;

static void hex_bytes(const unsigned char* p, int64_t n) {
  for (int64_t i = 0; i < n; i++) printf("%02x", p[i]);
}

static void show_string(const char* name, const TdString* s,
                        const char* expect_data) {
  g_cases++;
  if (s == NULL) {
    printf("%s null\n", name);
    return;
  }
  printf("%s vtable=%s len=%lld data=%s bytes=", name,
         s->vtable == NULL ? "null" : "set", (long long)s->len,
         s->data == NULL ? "null"
         : expect_data != NULL && s->data == expect_data ? "literal"
                                                         : "copy");
  if (s->data != NULL && s->len > 0 && s->len < 100000)
    hex_bytes((const unsigned char*)s->data, s->len);
  // Terminator/next byte: only read when the fixture guarantees a
  // readable byte at data[len] (all constructors here allocate
  // len+1; the table entries point at literals/buffers).
  if (s->data != NULL && s->len >= 0 && s->len < 100000)
    printf(" next=%02x", (unsigned char)s->data[s->len]);
  printf("\n");
}

static TdString mk(const char* data, int64_t len) {
  TdString s;
  s.vtable = NULL;
  s.len = len;
  s.data = data;
  return s;
}

static void run_r1(void) {
  // td_alloc
  const int64_t sizes[] = {0, -1, -100, 1, 16, 4096};
  for (int i = 0; i < 6; i++) {
    void* p = td_alloc(sizes[i]);
    g_cases++;
    printf("alloc %lld %s", (long long)sizes[i], p ? "ok" : "null");
    if (p) {
      ((char*)p)[0] = 'Q';
      printf(" rw=%c", ((char*)p)[0]);
      free(p);
    }
    printf("\n");
  }
  g_cases++;
  printf("alloc huge %s\n", td_alloc((int64_t)1 << 62) ? "ok" : "null");

  // td_strlen
  g_cases += 5;
  printf("strlen null=%lld empty=%lld a=%lld hello=%lld utf8=%lld\n",
         (long long)td_strlen(NULL), (long long)td_strlen(""),
         (long long)td_strlen("a"), (long long)td_strlen("hello"),
         (long long)td_strlen("\xe4\xbd\xa0\xe5\xa5\xbd"));

  // td_strcmp: the header contract is the sign (glibc aarch64
  // strcmp returns a scaled difference, bionic a byte difference),
  // so compare signs, not magnitudes.
  const char* pairs[][2] = {
      {NULL, NULL}, {NULL, "a"}, {"a", NULL}, {"", ""},
      {"abc", "abc"}, {"abc", "abd"}, {"abd", "abc"},
      {"ab", "abc"}, {"abc", "ab"}, {"", "a"}, {"a", ""},
      {"\x80", "\x7f"}, {"\x7f", "\x80"}, {"a\0x", "a\0y"},
  };
  for (int i = 0; i < 14; i++) {
    g_cases++;
    int r = td_strcmp(pairs[i][0], pairs[i][1]);
    printf("strcmp %d sign=%d\n", i, (r > 0) - (r < 0));
  }

  // td_string_from_utf8
  const int32_t ids[] = {-2, -1, 0, 1, 2, 3, 4, 5, 6, 1000000};
  for (int i = 0; i < 10; i++) {
    char name[32];
    snprintf(name, sizeof(name), "from_utf8 %d", (int)ids[i]);
    const char* expect = NULL;
#ifndef TD_NO_STRTAB
    if (ids[i] >= 0 && ids[i] < 5) expect = __td_string_table[ids[i]].data;
#endif
    show_string(name, td_string_from_utf8(ids[i]), expect);
  }
  {
    TdString* a = td_string_from_utf8(1);
    TdString* b = td_string_from_utf8(1);
    g_cases++;
    printf("from_utf8 fresh=%s same_data=%s eq=%d\n",
           a != b ? "yes" : "no",
           a && b && a->data == b->data ? "yes" : "no",
           td_string_eq(a, b));
  }

  // td_string_concat
  TdString hello = mk("hello", 5), world = mk(" world", 6);
  TdString empty = mk("", 0), nul = mk("a\0b", 3), nonul = mk(kNonul, 3);
  TdString utf8 = mk("\xe4\xbd\xa0", 3);
  show_string("concat null/null", td_string_concat(NULL, NULL), NULL);
  show_string("concat null/hello", td_string_concat(NULL, &hello), NULL);
  show_string("concat hello/null", td_string_concat(&hello, NULL), NULL);
  show_string("concat empty/empty", td_string_concat(&empty, &empty), NULL);
  show_string("concat hello/world", td_string_concat(&hello, &world), NULL);
  show_string("concat nul/nul", td_string_concat(&nul, &nul), NULL);
  show_string("concat nonul/nonul", td_string_concat(&nonul, &nonul), NULL);
  show_string("concat utf8/utf8", td_string_concat(&utf8, &utf8), NULL);
  {
    static char big[10000];
    memset(big, 'x', sizeof(big));
    TdString bigs = mk(big, 10000);
    TdString* r = td_string_concat(&bigs, &bigs);
    g_cases++;
    printf("concat big len=%lld first=%c mid=%c last=%c next=%d\n",
           (long long)r->len, r->data[0], r->data[10000], r->data[19999],
           r->data[20000]);
  }

  // td_string_eq
  TdString hello2 = mk("hello", 5), hellx = mk("hellx", 5);
  TdString nulldata = mk(NULL, 5), nulldata0 = mk(NULL, 0);
  TdString neg = mk("abc", -1), neg2 = mk("xyz", -1);
  TdString nulb = mk("a\0c", 3);
  const struct { const TdString* a; const TdString* b; } eqs[] = {
      {NULL, NULL}, {NULL, &empty}, {&empty, NULL}, {&hello, &hello2},
      {&hello, &hellx}, {&hello, &world}, {&nul, &nul}, {&nul, &nulb},
      {&nulldata, &empty}, {&nulldata0, &empty}, {&nulldata, &hello},
      {&neg, &neg2}, {&neg, &empty}, {&nonul, &nonul},
  };
  for (int i = 0; i < 14; i++) {
    g_cases++;
    printf("eq %d = %d\n", i, td_string_eq(eqs[i].a, eqs[i].b));
  }

  // td_string_from_cstr
  show_string("from_cstr null/0", td_string_from_cstr(NULL, 0), NULL);
  show_string("from_cstr null/5", td_string_from_cstr(NULL, 5), NULL);
  show_string("from_cstr null/-1", td_string_from_cstr(NULL, -1), NULL);
  show_string("from_cstr empty/-1", td_string_from_cstr("", -1), NULL);
  show_string("from_cstr abc/-1", td_string_from_cstr("abc", -1), NULL);
  show_string("from_cstr abc/2", td_string_from_cstr("abc", 2), NULL);
  show_string("from_cstr abc/0", td_string_from_cstr("abc", 0), NULL);
  show_string("from_cstr nul/3", td_string_from_cstr("a\0b", 3), NULL);
  show_string("from_cstr past-nul/5",
              td_string_from_cstr("ab\0cd", 5), NULL);
  show_string("from_cstr nonul/3", td_string_from_cstr(kNonul, 3), NULL);

  // td_array_new
  const struct { int64_t elem; int64_t count; } arrs[] = {
      {8, 0}, {8, 3}, {1, 1}, {0, 3}, {-8, 3}, {8, -1},
      {(int64_t)1 << 60, 16}, {INT64_MAX, 2}, {16, 100000},
      {(INT64_MAX - 16) / 2, 2}, {3, 7},
  };
  for (int i = 0; i < 11; i++) {
    TdArray* a = td_array_new(arrs[i].elem, arrs[i].count);
    g_cases++;
    if (a == NULL) {
      printf("array %d null\n", i);
      continue;
    }
    int64_t total = arrs[i].elem * arrs[i].count;
    int zero = 1;
    for (int64_t j = 0; j < total; j++)
      if (a->elems[j] != 0) zero = 0;
    printf("array %d vtable=%s len=%lld zero=%d\n", i,
           a->vtable == NULL ? "null" : "set", (long long)a->len, zero);
    if (total > 0) {
      a->elems[0] = 1;
      a->elems[total - 1] = 2;
      printf("array %d rw=%d,%d\n", i, a->elems[0], a->elems[total - 1]);
    }
    free(a);
  }
  printf("CASES %d\n", g_cases);
}

static void run_r2(const char* dir) {
  // td_i64_to_text
  const int64_t vals[] = {0, 1, -1, 9, 10, -10, 99, 100, 123456789,
                          -123456789, INT64_MAX, INT64_MIN,
                          1000000007LL, -1000000007LL};
  for (int i = 0; i < 14; i++) {
    char buf[32];
    memset(buf, '#', sizeof(buf));
    int64_t n = td_i64_to_text(vals[i], buf, sizeof(buf));
    g_cases++;
    printf("i64text %lld -> %lld [%s]\n", (long long)vals[i],
           (long long)n, buf);
  }
  {
    char buf[8];
    const int64_t caps[] = {0, 1, 2, 3, 4, 8};
    for (int i = 0; i < 6; i++) {
      memset(buf, '#', sizeof(buf));
      int64_t n = td_i64_to_text(-42, buf, caps[i]);
      g_cases++;
      printf("i64text cap %lld -> %lld [%s] guard=%c\n",
             (long long)caps[i], (long long)n,
             caps[i] > 0 ? buf : "(none)", buf[7]);
    }
    g_cases++;
    printf("i64text nullbuf -> %lld\n",
           (long long)td_i64_to_text(7, NULL, 8));
  }

  // td_format_log_timestamp (TZ is pinned by the check script)
  const struct { int64_t sec; int64_t nsec; } times[] = {
      {0, 0}, {0, 999999999}, {3661, 123456789}, {86399, 1000000},
      {1700000000, 500000000}, {-1, 0}, {-86400, 250000000},
      {253402300799LL, 0}, {0, 1000000000}, {0, 1999999999},
      {4102444800LL, 42000000},
  };
  for (int i = 0; i < 11; i++) {
    char buf[64];
    int64_t n = td_format_log_timestamp(times[i].sec, times[i].nsec,
                                        buf, sizeof(buf));
    g_cases++;
    printf("timestamp %lld.%lld -> %lld [%s]\n",
           (long long)times[i].sec, (long long)times[i].nsec,
           (long long)n, buf);
  }
  {
    char buf[16];
    g_cases += 2;
    printf("timestamp cap -> %lld [%s]\n",
           (long long)td_format_log_timestamp(0, 0, buf, 12), buf);
    printf("timestamp nullbuf -> %lld\n",
           (long long)td_format_log_timestamp(0, 0, NULL, 16));
  }

  // td_deadline_add_ms / td_deadline_cmp
  const struct { int64_t sec; int64_t nsec; int32_t ms; } dls[] = {
      {100, 0, 0}, {100, 0, 1}, {100, 999000000, 1},
      {100, 999999999, 1}, {100, 500000000, 1500},
      {100, 0, 60000}, {0, 0, INT32_MAX}, {100, 0, -1},
      {100, 0, -1500}, {100, 900000000, 200},
  };
  for (int i = 0; i < 10; i++) {
    int64_t os = -9, on = -9;
    td_deadline_add_ms(dls[i].sec, dls[i].nsec, dls[i].ms, &os, &on);
    g_cases++;
    printf("deadline %d -> %lld.%lld\n", i, (long long)os,
           (long long)on);
  }
  const int64_t cmps[][4] = {
      {1, 0, 1, 0}, {1, 0, 2, 0}, {2, 0, 1, 0}, {1, 5, 1, 6},
      {1, 6, 1, 5}, {0, 0, 0, 1}, {-1, 0, 0, 0},
  };
  for (int i = 0; i < 7; i++) {
    g_cases++;
    printf("deadline_cmp %d = %d\n", i,
           td_deadline_cmp(cmps[i][0], cmps[i][1], cmps[i][2],
                           cmps[i][3]));
  }

  // now shapes: sanity booleans only (values differ per run)
  {
    int64_t s1 = 0, n1 = 0, s2 = 0, n2 = 0, rs = 0, rn = 0;
    int32_t rc1 = td_now_monotonic(&s1, &n1);
    int32_t rc2 = td_now_monotonic(&s2, &n2);
    int32_t rcr = td_now_realtime(&rs, &rn);
    struct timespec host;
    clock_gettime(CLOCK_REALTIME, &host);
    int64_t drift = rs - (int64_t)host.tv_sec;
    if (drift < 0) drift = -drift;
    g_cases += 3;
    printf("now monotonic rc=%d,%d ordered=%d nsec_range=%d\n", rc1,
           rc2, td_deadline_cmp(s1, n1, s2, n2) <= 0,
           n1 >= 0 && n1 < 1000000000 && n2 >= 0 && n2 < 1000000000);
    printf("now realtime rc=%d drift_small=%d nsec_range=%d\n", rcr,
           drift <= 5, rn >= 0 && rn < 1000000000);
  }

  // td_log / td_print / mirror. Side-effect streams are diffed by
  // the script; markers on stdout keep the interleave readable.
  td_test_log_init_with_dir(dir);
  printf("-- log/print begin --\n");
  fflush(stdout);
  td_log(0, "hello info");
  td_log(1, "hello warn");
  td_log(2, "warn truthy");
  td_log(0, "");
  td_log(1, "percent %s %d %% literal");
  td_log(0, "\xe4\xbd\xa0\xe5\xa5\xbd utf8");
  {
    static char longmsg[700];
    memset(longmsg, 'y', 699);
    longmsg[699] = '\0';
    td_log(0, longmsg);
    longmsg[511] = '\0';
    td_log(1, longmsg);
    longmsg[512] = 'z';
    longmsg[513] = '\0';
    td_log(0, longmsg);
  }
  td_log_code_call_fail("someMethod", 1);
  td_log_code_call_fail("other", 2);
  td_log_code_call_fail(NULL, 1);
  td_log_code_call_fail("x", 0);
  td_log_code_call_fail("x", -7);
  {
    static char longname[700];
    memset(longname, 'n', 699);
    longname[699] = '\0';
    td_log_code_call_fail(longname, 1);
  }
  TdString hello = mk("hello print", 11), empty = mk("", 0);
  TdString nul = mk("a\0b", 3), nonul = mk(kNonul, 3);
  TdString nulldata = mk(NULL, 5), neglen = mk("abc", -3);
  td_print(&hello);
  td_print(NULL);
  td_print(&empty);
  td_print(&nul);
  td_print(&nonul);
  td_print(&nulldata);
  td_print(&neglen);
  {
    static char big[3000];
    memset(big, 'p', sizeof(big));
    TdString bigs = mk(big, 3000);
    td_print(&bigs);
  }
  printf("-- log/print end --\n");
  td_test_log_close();
  // After close: stderr/stdout still work, mirror stays closed.
  td_log(0, "after close");
  td_print(&hello);
  // Bad dirs are silent no-ops.
  td_test_log_init_with_dir(NULL);
  td_test_log_init_with_dir("");
  td_test_log_init_with_dir("/nonexistent-dir-xyz/sub");
  td_log(1, "no mirror");
  td_test_log_close();
  {
    static char longdir[1200];
    memset(longdir, 'd', 1199);
    longdir[1199] = '\0';
    td_test_log_init_with_dir(longdir);
    td_log(0, "long dir no mirror");
    td_test_log_close();
  }
  // Reopen truncates: the script checks the final file holds only
  // the second session's lines.
  td_test_log_init_with_dir(dir);
  td_log(0, "second session");
  td_print(&hello);
  td_test_log_close();
  g_cases += 31;
  printf("CASES %d\n", g_cases);
}

static void* thread_main(void* arg) {
  (void)arg;
  for (int i = 0; i < 250; i++) td_log(0, "thread line");
  return NULL;
}

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  const char* mode = argv[1];
  if (strcmp(mode, "r1") == 0) {
    run_r1();
    return 0;
  }
  if (strcmp(mode, "strtab") == 0) {
    for (int32_t id = -1; id < 7; id++) {
      char name[32];
      snprintf(name, sizeof(name), "from_utf8 %d", (int)id);
      show_string(name, td_string_from_utf8(id), NULL);
    }
    printf("CASES %d\n", g_cases);
    return 0;
  }
  if (strcmp(mode, "r2") == 0 && argc >= 3) {
    run_r2(argv[2]);
    return 0;
  }
  if (strcmp(mode, "logcat") == 0 && argc >= 3) {
    td_test_log_init_with_dir(argv[2]);
    td_log(0, "logcat info");
    td_log(1, "logcat warn");
    td_log(0, "");
    TdString hello = mk("logcat print", 12), nul = mk("a\0b", 3);
    TdString empty = mk("", 0);
    td_print(&hello);
    td_print(&nul);
    td_print(NULL);
    td_print(&empty);
    td_log_code_call_fail("m", 1);
    td_test_log_close();
    printf("logcat done\n");
    return 0;
  }
  if (strcmp(mode, "threads") == 0 && argc >= 3) {
    td_test_log_init_with_dir(argv[2]);
    pthread_t th[4];
    for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL,
                                               thread_main, NULL);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    td_test_log_close();
    printf("threads done\n");
    return 0;
  }
  if (strncmp(mode, "panic:", 6) == 0) {
    int kind = atoi(mode + 6);
    const char* c1 = strchr(mode + 6, ':');
    const char* c2 = c1 ? strchr(c1 + 1, ':') : NULL;
    int32_t file_id = c1 ? atoi(c1 + 1) : 0;
    int32_t line = c2 ? atoi(c2 + 1) : 0;
    switch (kind) {
      case 0: td_panic_null(file_id, line); break;
      case 1: td_panic_bounds(file_id, line); break;
      case 2: td_panic_cast(file_id, line); break;
      case 3: td_panic_div_zero(file_id, line); break;
      default: td_panic_alloc(file_id, line); break;
    }
    printf("panic returned (BUG)\n");
    return 0;
  }
  if (strcmp(mode, "allocfail-concat") == 0) {
    TdString huge = mk("x", (int64_t)1 << 62);
    TdString* r = td_string_concat(&huge, NULL);
    printf("concat huge returned %p (BUG)\n", (void*)r);
    return 0;
  }
  if (strcmp(mode, "allocfail-cstr") == 0) {
    TdString* r = td_string_from_cstr("x", (int64_t)1 << 62);
    printf("from_cstr huge returned %p (BUG)\n", (void*)r);
    return 0;
  }
  return 2;
}
