#define _POSIX_C_SOURCE 200809L

#include "../vt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(void) {
    static Vt vt;
    vt_init(&vt, 24, 80);

    const size_t total = 1024 * 1024;
    char* chunk = malloc(4096);
    memset(chunk, 'a', 4096);
    double start = now();
    for (size_t off = 0; off < total; off += 4096) vt_feed(&vt, chunk, 4096);
    double elapsed = now() - start;
    printf("vt_feed: %.1f MB/s (%.3f s for 1 MiB)\n", total / elapsed / 1e6, elapsed);
    free(chunk);

    vt_init(&vt, 24, 80);
    vt_feed(&vt, "\x1b]9901;PERF\x07", strlen("\x1b]9901;PERF\x07"));
    start = now();
    for (int i = 0; i < 1000; i++) {
        vt_tick(&vt);
        char* frame = vt_render(&vt);
        free(frame);
    }
    elapsed = now() - start;
    printf("vt_render (mark tick): %.1f us/frame\n", elapsed * 1e6 / 1000);

    vt_init(&vt, 24, 80);
    char* bench = malloc(65536);
    memset(bench, 'x', 65536);
    start = now();
    for (int i = 0; i < 100; i++) {
        vt_feed(&vt, bench, 65536);
        char* frame = vt_render(&vt);
        free(frame);
    }
    elapsed = now() - start;
    printf("feed+render 64 KiB: %.1f MB/s\n", 65536.0 * 100 / elapsed / 1e6);
    free(bench);

    return 0;
}
