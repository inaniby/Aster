# src/runtime — TieDirect runtime rewritten in .ast (P5b)

`td_runtime.c` (8,392 lines, TieDirect repo) is being rewritten in
`.ast` in batches R1–R8 (MASTER-PLAN §3 P5b, S4-AT-23/25/26). The
C source stays as the read-only differential reference until R8;
no prebuilt `.a` is shipped. Each batch must pass its differential
check against the extracted C reference before the next starts;
a failing batch rolls back alone (its functions stay on the C
version), earlier batches are untouched.

| Batch | File | Scope | Check |
|---|---|---|---|
| R1 | `td_runtime_r1.ast` | memory/strings/arrays + panic (13 `td_*` exports) | `tools/check-p5-r1.sh` |
| R2 | `td_runtime_r2.ast` | `td_log` fixed-arity + three output routes (logcat/stderr/test-log.txt), `td_print`, integer-to-text, clock/deadline shapes | `tools/check-p5-r2.sh` |
| R3 | `td_runtime_r3.ast` | JNI cache + table wrappers, `JNI_OnLoad`, `td_jni_env` | `tools/check-p5-r3.sh` |
| R4 | `td_runtime_r4.ast` | event registry register/fire/has_handler | `tools/check-p5-r4.sh` |
| R5 | `td_runtime_r5.ast` | carriers (`td_input_init`/`td_activity_init`), input pump, native-window first frame, destroy/reset carrier state; libandroid via dlopen probe | `tools/check-p5-r5.sh` |
| R6 | `td_runtime_r6.ast` | TdTask/coroutine scheduler, timer thread, worker pool, dedicated channels, UI resume queue, bridge table + `td_bridge_complete`, task groups | `tools/check-p5-r6.sh` |
| R7 | `td_runtime_r7.ast` | bridge/JS, permission/broadcast/activity-result, TTS/WebView/Overlay/notification, 7 RegisterNatives tables | `tools/check-p5-r7.sh` |
| R8 | not yet | whole-package swap | — |

Conventions for later batches:

- File per batch pair: `td_runtime_r3r4.ast`, etc. Do not grow
  R1/R2 files with later-batch functions.
- `.ast` has no private symbols: internal helpers carry the
  `td_rt_` prefix, internal globals `g_td_rt_`. They are exported
  from the `.so` today; that is recorded, not hidden.
- Pointer arithmetic in runtime code uses integer addresses +
  `ptr(...)` (`td_rt_at`) and `load_*`/`store_*`, so the runtime
  does not depend on the P5a `ptr +/- i32` syntax.
- Weak symbols do not exist in `.ast` (S4-AT-24): optional
  facilities are runtime probes — `__td_string_table` via
  `dlsym(RTLD_DEFAULT)`, `__android_log_print` via
  `dlopen("liblog.so")` + `dlsym` (absent = host route, mirroring
  the C `#ifdef __ANDROID__` split). R5's libandroid probe follows
  the same shape: `dlopen("libandroid.so")` once, 20-slot table,
  all-or-nothing availability per family as in C; the `.so` has no
  libandroid `DT_NEEDED`.
- `td_log(is_warn, msg)` is the fixed-arity replacement for the C
  variadic `td_log(is_warn, fmt, ...)` (S4-AT-24, no varargs).
  Callers format first; `td_i64_to_text` is the integer piece.
  The C 512-byte line cap (511 bytes of message) is preserved.
- Differential harness: `tools/p5-r1r2/` (verbatim C extraction
  with anchor assertions, shared `diff_main.c`, stub `liblog.so`).
  The same inputs run on both sides under qemu-aarch64; stdout,
  stderr, exit codes, logcat captures, and `test-log.txt` must
  match byte for byte (mirror timestamps normalized).

R6 notes: layouts use bionic sizes (`pthread_mutex_t` 40 bytes,
`pthread_cond_t` 48; P5a offsetof probe). The host differential
harness interposes `pthread_mutex_*`/`pthread_cond_*` with a
side table mapping each bionic-sized storage address to a real
glibc object, so glibc's 48-byte mutex never writes into a 40-byte
slot. New R6 surfaces not in the C reference: `td_task_delay_ms`
(the `.t` `延迟任务` leaf) and `td_rt_await_suspend` (race-free
await registration for the generated state machine).
