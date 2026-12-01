/*
 * Standalone userspace runner for DroidDeck's KGSL clock sampler.
 * The upstream kgsl_clock.c is fetched at build time from DroidDeck.
 * This process samples the Adreno RBBM ALWAYS_COUNT counter against the
 * 19.2 MHz always-on counter. It does not use rish, root, or sysfs access.
 */
#define KGSL_CLOCK_NO_JNI
#include "app/src/main/cpp/gpuclock/kgsl_clock.c"

#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <signal.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t keep_running = 1;
static void on_signal(int sig) { (void)sig; keep_running = 0; }

static int write_atomic(const char *path, const char *value) {
    char tmp[4096];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    int ok = fprintf(f, "%s\n", value) > 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    chmod(path, 0644);
    return 0;
}

static void write_status(const char *path, const char *status) {
    char p[4096];
    if (snprintf(p, sizeof(p), "%s.status", path) > 0) write_atomic(p, status);
}

int main(int argc, char **argv) {
    const char *out = argc > 1 ? argv[1] : NULL;
    if (!out) {
        fprintf(stderr, "Usage: %s /path/to/cur_freq [interval_ms]\n", argv[0]);
        return 2;
    }
    int interval_ms = argc > 2 ? atoi(argv[2]) : 250;
    if (interval_ms < 100) interval_ms = 100;
    if (interval_ms > 2000) interval_ms = 2000;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    fprintf(stderr, "Opening KGSL device...\n");
    struct sampler *s = NULL;
    int rc = sampler_open(&s);
    if (rc) {
        char msg[96];
        snprintf(msg, sizeof(msg), "open_failed %d", rc);
        write_status(out, msg);
        fprintf(stderr, "KGSL sampler init failed: %d\n", rc);
        return 1;
    }
    fprintf(stderr, "KGSL clock sampler initialized.\n");

    int invalid = 0, last_printed = -1;
    struct timespec last_log = {0, 0};
    while (keep_running) {
        int mhz = sampler_mhz(s);
        if (mhz >= 50 && mhz <= 2000) {
            char hz[64], status[96];
            snprintf(hz, sizeof(hz), "%lld", (long long)mhz * 1000000LL);
            snprintf(status, sizeof(status), "valid %d MHz", mhz);
            write_atomic(out, hz);
            write_status(out, status);
            invalid = 0;

            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (mhz != last_printed || now.tv_sec != last_log.tv_sec) {
                printf("GPU CLOCK: %d MHz\n", mhz);
                fflush(stdout);
                last_printed = mhz;
                last_log = now;
            }
        } else {
            invalid++;
            if (invalid == 1) fprintf(stderr, "Invalid KGSL sample: %d\n", mhz);
            /* A single preempted sample must not blank the reading. Remove it
               only after four consecutive failures (~1 second at 250 ms). */
            if (invalid >= 4) {
                unlink(out);
                write_status(out, "invalid_sample");
            }
        }
        struct timespec delay = { interval_ms / 1000,
                                  (long)(interval_ms % 1000) * 1000000L };
        while (nanosleep(&delay, &delay) && errno == EINTR && keep_running) {}
    }
    sampler_close(s);
    unlink(out);
    write_status(out, "stopped");
    return 0;
}
