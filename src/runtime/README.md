# src/runtime — TieDirect runtime rewritten in .ast (P5b)

`td_runtime.c` (8,392 lines, TieDirect repo) is rewritten in
`.ast` in batches R1–R8 (MASTER-PLAN §3 P5b, S4-AT-23/25/26);
R8 integrated them into one whole-package runtime. The C source
stays as the read-only differential reference (deleting it needs
a separate user decision); no prebuilt `.a` is shipped. Each
batch passes its differential check against the extracted C
reference; `tools/check-p5-r8.sh` covers the gap batch, the
amalgamated `.so` symbol audit and the greeting APKs.

| Batch | File | Scope | Check |
|---|---|---|---|
| R1 | `td_runtime_r1.ast` | memory/strings/arrays + panic (13 `td_*` exports) | `tools/check-p5-r1.sh` |
| R2 | `td_runtime_r2.ast` | `td_log` fixed-arity + three output routes (logcat/stderr/test-log.txt), `td_print`, integer-to-text, clock/deadline shapes | `tools/check-p5-r2.sh` |
| R3 | `td_runtime_r3.ast` | JNI cache + table wrappers, `JNI_OnLoad`, `td_jni_env` | `tools/check-p5-r3.sh` |
| R4 | `td_runtime_r4.ast` | event registry register/fire/has_handler | `tools/check-p5-r4.sh` |
| R5 | `td_runtime_r5.ast` | carriers (`td_input_init`/`td_activity_init`), input pump, native-window first frame, destroy/reset carrier state; libandroid via dlopen probe | `tools/check-p5-r5.sh` |
| R6 | `td_runtime_r6.ast` | TdTask/coroutine scheduler, timer thread, worker pool, dedicated channels, UI resume queue, bridge table + `td_bridge_complete`, task groups | `tools/check-p5-r6.sh` |
| R7 | `td_runtime_r7.ast` | bridge/JS, permission/broadcast/activity-result, TTS/WebView/Overlay/notification, 7 RegisterNatives tables | `tools/check-p5-r7.sh` |
| R8 | `td_runtime_r8.ast` + `td_runtime_common.ast` | gap batch (bridge_next/result, activity fields, debug log/probe, task event) + deduped common functions; whole-package splice | `tools/check-p5-r8.sh` |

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

## R8 splice rule (whole-package swap)

The runtime ships as **one amalgamated source**: `td_runtime_common.ast`
+ `td_runtime_r1..r8.ast` concatenated with duplicate
`extern fn`/`extern let`/`const` declarations stripped, parsed and
compiled once as its own translation unit
(`tools/p5-r8/amalgamate.py`; `build-t-apk` does the same
in-process, then links the runtime object with the app object
through Aster's own `link-so`, which renames `__aster_string_*`
per object. The generated bootstrap defines the 26
`__td_jni_class/method` cache slots. Merging the runtime into the
app TU instead was tried first and rejected: struct-type indices
collide between the lowering result and the runtime
(`TdRt6Bits` vs the app classes).

Why not the alternatives:

- *Separate objects + linker*: `.ast` has no private symbols, and
  two objects collide on `__aster_string_<n>` under GNU ld; the
  custom relocations `build-obj` emits are not GNU-ld consumable.
  Aster's own `link-so` renames strings per object, but internal
  symbols still all export and cross-object duplicate definitions
  (the R2/R3, R5/R7 overlaps) had to be deduped anyway.
- *Symbol localization*: no `.ast` visibility control exists;
  post-hoc `objcopy --localize-symbols` on the final `.so` would
  need a GNU toolchain step the self-contained build avoids, and
  RegisterNatives/dlsym probes rely on some internal names.
  Internal symbols therefore stay exported — counted and recorded
  by `check-p5-r8.sh`, not hidden.
- *Single-source merge* (chosen): one string namespace, one
  definition per function, no linker cooperation needed. Cost:
  the whole runtime recompiles with every app (seconds), and
  unused runtime code is not GC'd out of the app `.so` yet.

Undefined symbols of the amalgamated runtime are bionic system
libraries only (`libc`/`libdl`, `__android_log_print` probed from
`liblog`, libandroid probed — no libandroid/libm `DT_NEEDED`) plus
the 26 app-provided `__td_jni_*` cache slots. errno is resolved by
dlsym probe (`__errno` on bionic, `__errno_location` on glibc).

`build-t-apk` splices the runtime by default
(`--runtime-dir <dir>` / `$ASTER_RUNTIME_DIR` / `<exe>/src/runtime`
/ `./src/runtime`; `--no-runtime` keeps the P4 log-only bootstrap).
Carrier entries forward to `td_input_init` （安卓原生窗口） /
`td_activity_init` （安卓窗口）; the generated `Java_*` symbols are
fallbacks when RegisterNatives probing misses.
