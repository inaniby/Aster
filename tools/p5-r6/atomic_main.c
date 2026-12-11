#include <dlfcn.h>
#include <stdio.h>
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  void* lib = dlopen(argv[1], RTLD_NOW);
  if (!lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }
  int (*fn)(void) = (int (*)(void))dlsym(lib, "main");
  if (!fn) { fprintf(stderr, "dlsym main failed\n"); return 1; }
  return fn();
}
