// Loaded into Hyprland with LD_PRELOAD. Writes to address 0 once /tmp/crash
// exists, as a bug in Hyprland would.
#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

static void* crash(void* unused) {
    while (access("/tmp/crash", F_OK) != 0)
        usleep(100000);
    *(volatile int*)NULL = 1;
    return unused;
}

__attribute__((constructor)) static void prepare(void) {
    pthread_t thread;
    unsetenv("LD_PRELOAD");
    if (pthread_create(&thread, NULL, crash, NULL) != 0)
        abort();
}
