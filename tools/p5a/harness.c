/* Host harness: dlopen the Aster-built p5a_case .so and run it. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char** argv) {
    if (argc != 3) { fprintf(stderr, "usage: harness <so> <log-path>\n"); return 2; }
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 3; }
    int (*run)(const char*) = (int (*)(const char*))dlsym(h, "p5a_run");
    int (*probe)(void) = (int (*)(void))dlsym(h, "p5a_probe_android_missing");
    if (!run || !probe) { fprintf(stderr, "dlsym: %s\n", dlerror()); return 4; }
    int rc = run(argv[2]);
    printf("p5a_run=%d probe_android_missing=%d\n", rc, probe());
    return rc == 0 && probe() == 1 ? 0 : 5;
}
