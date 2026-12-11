// stub_liblog.c — host stub of Android's liblog for the R2 logcat
// differential. Captures __android_log_print(prio, tag, fmt, ...)
// after formatting (vsnprintf, exactly what logd would receive) as
// "prio|tag|message\n" appended to $TD_STUB_LOG. The C reference
// (compiled with __ANDROID__) links this directly; the .ast
// runtime dlopen("liblog.so")s it — same capture file shape both
// ways, so the check script diffs the two captures byte for byte.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

int __android_log_print(int prio, const char* tag, const char* fmt, ...) {
  char buf[8192];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  const char* path = getenv("TD_STUB_LOG");
  if (path != NULL) {
    FILE* f = fopen(path, "a");
    if (f != NULL) {
      fprintf(f, "%d|%s|%s\n", prio, tag, buf);
      fclose(f);
    }
  }
  return 0;
}
