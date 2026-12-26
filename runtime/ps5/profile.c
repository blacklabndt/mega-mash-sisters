/* Guest thread stack samples for the developer menu, serialized by one
 * worker. The game timer and renderer run independently of the dump. */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "../debug_profile.h"

void kernel_thread_stacks(void (*line)(const char *text));
static atomic_int active;
static double duration;
static FILE *report;

static void write_line(const char *text) { fputs(text, report); }
int profile_running(void) { return atomic_load(&active); }
int profile_dump_threads(void (*line)(const char *text)) {
    if (profile_running()) return 0;
    kernel_thread_stacks(line);
    return 1;
}
static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
/* Present callbacks run under the renderer lock. The profiling worker never
 * performs I/O or sorting while holding this short sampling lock. */
enum { MAX_INTERVALS = 16384 };
static pthread_mutex_t interval_lock = PTHREAD_MUTEX_INITIALIZER;
static double intervals[MAX_INTERVALS], previous_present;
static size_t interval_count, successes, failures, statuses;
static double window_start, first_present;
static int collecting;

static int compare_ms(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
static void finish_intervals(FILE *file) {
    pthread_mutex_lock(&interval_lock);
    double end = seconds();
    collecting = 0;
    size_t n = interval_count;
    pthread_mutex_unlock(&interval_lock);
    double elapsed = end - window_start;
    fprintf(file, "Swap-chain returns: ok=%zu failed=%zu other_status=%zu window_s=%.6f window_fps=%.3f first_gap_ms=%.3f final_gap_ms=%.3f\n",
            successes, failures, statuses, elapsed, elapsed > 0 ? successes / elapsed : 0,
            1000 * ((successes ? first_present : end) - window_start),
            1000 * (end - (successes ? previous_present : window_start)));
    if (!n) { fputs("No present intervals during profile.\n", file); return; }
    double sum = 0;
    size_t late = 0, missed = 0;
    for (size_t i = 0; i < n; ++i) {
        sum += intervals[i];
        late += intervals[i] > 1000.0 / 60;
        missed += intervals[i] > 1000.0 / 30;
    }
    qsort(intervals, n, sizeof intervals[0], compare_ms);
    fprintf(file, "Successful swap-chain return intervals: n=%zu%s fps=%.2f p50=%.2f ms p95=%.2f ms p99=%.2f ms >16.67ms=%zu >33.33ms=%zu\n",
            n, n == MAX_INTERVALS ? " (sample limit)" : "", n * 1000.0 / sum,
            intervals[(n*50+99)/100-1], intervals[(n*95+99)/100-1],
            intervals[(n*99+99)/100-1], late, missed);
}

static void *sample(void *arg) {
    (void)arg;
    char path[128];
    snprintf(path, sizeof path, "reports/profile_%lld.txt", (long long)time(NULL));
    report = fopen(path, "w");
    if (!report) {
        perror("open application profile");
    } else {
        const char *mode = getenv("SSBU_TIMING_ONLY");
        const int timing_only = mode && atoi(mode) == 1;
        fprintf(report, "Mode: %s\n", timing_only ? "frame timing only" : "frame timing and stacks");
        pthread_mutex_lock(&interval_lock);
        interval_count = successes = failures = statuses = 0;
        window_start = seconds();
        previous_present = 0;
        collecting = 1;
        pthread_mutex_unlock(&interval_lock);
        const double end = window_start + duration;
        do {
            if (!timing_only) {
                fprintf(report, "Application threads at %.6f seconds\n", seconds());
                kernel_thread_stacks(write_line);
                fflush(report);
            }
            double remaining = end - seconds();
            if (remaining > 0)
                usleep((unsigned)(remaining < 0.25 ? remaining * 1e6 : 250000));
        } while (seconds() < end);
        finish_intervals(report);
        fclose(report);
    }
    atomic_store(&active, 0);
    return NULL;
}
void profile_start(double period) {
    if (period <= 0 || atomic_exchange(&active, 1)) return;
    duration = period;
    pthread_t thread;
    if (pthread_create(&thread, NULL, sample, NULL)) atomic_store(&active, 0);
    else pthread_detach(thread);
}
void profile_present_result(int result) {
    static double last;
    static long threshold = -1;
    if (threshold < 0) {
        const char *option = getenv("SSBU_HITCH");
        threshold = option ? atol(option) : 0;
        if (threshold < 0) threshold = 0;
    }
    if (atomic_load_explicit(&active, memory_order_relaxed)) {
        pthread_mutex_lock(&interval_lock);
        if (collecting && result < 0) ++failures;
        else if (collecting && result > 0) ++statuses;
        else if (collecting) {
            double stamp = seconds();
            if (!successes++) first_present = stamp;
            if (interval_count < MAX_INTERVALS && previous_present && stamp > previous_present)
                intervals[interval_count++] = (stamp - previous_present) * 1000;
            previous_present = stamp;
        }
        pthread_mutex_unlock(&interval_lock);
    }
    if (result || !threshold) return;
    double now = seconds(), elapsed = (now - last) * 1000;
    if (last && elapsed >= threshold) fprintf(stderr, "[gfx] frame %.1f ms\n", elapsed);
    last = now;
}
