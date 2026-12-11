// P5c M2-host harness: dlopen the amalgamated runtime+HAL .so
// under qemu-aarch64, run td_hal_m2_run_host for all three targets
// in one process (select switching, accounting back to zero each
// time), then the wrapper/semantics edge checks the M2 steps do
// not cover. PASS lines come from td_log (stderr on host).
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

// The 26 app-provided JNI cache slots the runtime declares extern
// (the bootstrap defines them in an APK; the harness does here).
void *__td_jni_class_0; void *__td_jni_method_0;
void *__td_jni_class_1; void *__td_jni_method_1;
void *__td_jni_class_2; void *__td_jni_method_2;
void *__td_jni_class_3; void *__td_jni_method_3;
void *__td_jni_class_4; void *__td_jni_method_4;
void *__td_jni_class_5; void *__td_jni_method_5;
void *__td_jni_class_6; void *__td_jni_method_6;
void *__td_jni_class_7; void *__td_jni_method_7;
void *__td_jni_class_8; void *__td_jni_method_8;
void *__td_jni_class_9; void *__td_jni_method_9;
void *__td_jni_class_10; void *__td_jni_method_10;
void *__td_jni_class_11; void *__td_jni_method_11;
void *__td_jni_class_12; void *__td_jni_method_12;

static int failures;
#define CHECK(cond, msg)                                                \
    do {                                                                \
        if (cond) {                                                     \
            printf("PASS %s\n", msg);                                   \
        } else {                                                        \
            printf("FAIL %s\n", msg);                                   \
            ++failures;                                                 \
        }                                                               \
    } while (0)

typedef int32_t (*run_host_fn)(const char *);
typedef int32_t (*i32_fn)(void);
typedef int32_t (*select_fn)(const char *);
typedef void *(*alloc_fn)(int64_t, int32_t);
typedef int32_t (*copy_fn)(void *, const void *, int64_t);
typedef int32_t (*wait_fn)(int64_t *, int64_t, int32_t);
typedef int32_t (*free_fn)(void *);
typedef int32_t (*submit_fn)(void *);
typedef int32_t (*fill_fn)(void *, void *);
typedef int32_t (*query_fn)(void *);

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: hal_m2_harness <libtd_hal.so>\n");
        return 2;
    }
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) {
        printf("FAIL dlopen: %s\n", dlerror());
        return 1;
    }
    run_host_fn run_host = (run_host_fn)dlsym(lib, "td_hal_m2_run_host");
    i32_fn last_error = (i32_fn)dlsym(lib, "td_hal_last_error");
    select_fn select_target = (select_fn)dlsym(lib, "td_hal_select_target");
    alloc_fn alloc = (alloc_fn)dlsym(lib, "td_hal_alloc");
    copy_fn copy = (copy_fn)dlsym(lib, "td_hal_copy");
    wait_fn wait_fence = (wait_fn)dlsym(lib, "td_hal_wait_fence");
    free_fn hal_free = (free_fn)dlsym(lib, "td_hal_free");
    submit_fn submit = (submit_fn)dlsym(lib, "td_hal_submit");
    fill_fn fill = (fill_fn)dlsym(lib, "td_hal_fill_launch");
    query_fn query = (query_fn)dlsym(lib, "td_hal_query_info");
    if (!run_host || !last_error || !select_target || !alloc || !copy ||
        !wait_fence || !hal_free || !submit || !fill || !query) {
        printf("FAIL dlsym wrapper: %s\n", dlerror());
        return 1;
    }

    // Wrapper with no target selected: E_NOTIMPL, never a crash.
    CHECK(alloc(64, 0) == NULL && last_error() == 2,
          "wrapper alloc before select -> E_NOTIMPL");
    CHECK(select_target("no-such-target") == 0 && last_error() == 1,
          "select unknown -> E_UNSUPPORTED");

    const char *targets[] = {"android-native-aarch64",
                             "android-activity-aarch64",
                             "linux-elf-aarch64"};
    for (int i = 0; i < 3; ++i) {
        char msg[128];
        snprintf(msg, sizeof msg, "td_hal_m2_run_host %s", targets[i]);
        CHECK(run_host(targets[i]) == 1, msg);
    }

    // Semantics edges on the linux-elf reservation (common impls).
    CHECK(select_target("linux-elf-aarch64") == 1, "reselect linux-elf");
    CHECK(alloc(64, 4) == NULL && last_error() == 5,
          "alloc unknown flag bit -> E_BADARG");
    CHECK(alloc(0, 0) == NULL && last_error() == 5,
          "alloc 0 bytes -> E_BADARG");
    unsigned char *page = alloc(100, 3);  // zero + page align
    CHECK(page != NULL && ((uintptr_t)page & 4095) == 0,
          "alloc flag bit1 page-aligns");
    int zeroed = page != NULL;
    for (int i = 0; page && i < 100; ++i) zeroed &= page[i] == 0;
    CHECK(zeroed, "alloc flag bit0 zeroes");
    unsigned char buf[64];
    memset(buf, 0x5A, sizeof buf);
    CHECK(copy(buf, buf + 8, 32) == 0 && last_error() == 5,
          "copy overlap -> E_BADARG");
    CHECK(copy(NULL, NULL, 0) == 1, "copy 0 bytes is a no-op");
    CHECK(copy(NULL, buf, 8) == 0 && last_error() == 5,
          "copy null dst -> E_BADARG");
    int64_t sem = 0;
    CHECK(wait_fence(&sem, 1, 0) == 0 && last_error() == 4,
          "wait_fence timeout 0 checks once -> E_TIMEOUT");
    CHECK(wait_fence(&sem, 1, 50) == 0 && last_error() == 4,
          "wait_fence 50ms -> E_TIMEOUT (never hangs)");
    CHECK(wait_fence(NULL, 1, 0) == 0 && last_error() == 5,
          "wait_fence null sem -> E_BADARG");
    CHECK(submit(NULL) == 0 && last_error() == 5,
          "submit null work -> E_BADARG");
    unsigned char launch[96] = {0}, prog[64] = {0};
    CHECK(fill(NULL, prog) == 0 && last_error() == 5,
          "fill_launch null out -> E_BADARG");
    CHECK(fill(launch, NULL) == 0 && last_error() == 5,
          "fill_launch null prog -> E_BADARG");
    CHECK(hal_free(buf) == 0 && last_error() == 5,
          "free foreign pointer -> E_BADARG");
    CHECK(page && hal_free(page) == 1, "free releases");
    unsigned char info[128];
    CHECK(query(info) == 1, "query_info ok");
    int64_t alloc_bytes;
    memcpy(&alloc_bytes, info + 72, 8);
    CHECK(alloc_bytes == 0, "query alloc_bytes back to 0");
    const char *tid;
    memcpy(&tid, info, 8);
    CHECK(tid && strcmp(tid, "linux-elf-aarch64") == 0,
          "query target_id");
    int32_t info_last_error;
    memcpy(&info_last_error, info + 80, 4);
    CHECK(info_last_error == 5,
          "query last_error kept (success does not clear)");

    printf(failures ? "HAL-M2-HARNESS FAIL %d\n" : "HAL-M2-HARNESS PASS\n",
           failures);
    return failures ? 1 : 0;
}
