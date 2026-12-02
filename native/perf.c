#define _GNU_SOURCE
#include "perf.h"

#include <errno.h>
#include <stdarg.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

static int perf_enabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char *value = getenv("PHASMO_PERF");
        enabled = (value == NULL || value[0] != '0') ? 1 : 0;
    }
    return enabled;
}

static void log_perf(const char *format, ...) {
    FILE *file = fopen("/tmp/phasmosdk-vk.log", "a");
    if (file == NULL) {
        return;
    }
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

static int online_cpu_count(void) {
    const long count = sysconf(_SC_NPROCESSORS_ONLN);
    return count > 0 && count < 256 ? (int)count : 0;
}

void perf_apply_process(void) {
    static int applied = 0;
    if (applied || !perf_enabled()) {
        return;
    }
    applied = 1;

    // Affinity: the game should be allowed on every core. Steam sometimes starts
    // a process with a mask, and a narrow mask is the most common source of
    // stutter on this kind of CPU.
    const int cpus = online_cpu_count();
    if (cpus > 0) {
        cpu_set_t current;
        CPU_ZERO(&current);
        if (sched_getaffinity(0, sizeof(current), &current) == 0) {
            int allowed = 0;
            for (int i = 0; i < cpus; ++i) {
                if (CPU_ISSET(i, &current)) {
                    ++allowed;
                }
            }
            if (allowed > 0 && allowed < cpus) {
                cpu_set_t all;
                CPU_ZERO(&all);
                for (int i = 0; i < cpus; ++i) {
                    CPU_SET(i, &all);
                }
                if (sched_setaffinity(0, sizeof(all), &all) == 0) {
                    log_perf("perf: affinity widened from %d to %d CPUs", allowed, cpus);
                } else {
                    log_perf("perf: affinity widening failed (%s)", strerror(errno));
                }
            } else {
                log_perf("perf: affinity already covers %d CPUs", allowed);
            }
        }
    }

    // Negative nice: games compete with the browser and the compositor. The
    // limit comes from RLIMIT_NICE; if it is not allowed the call just fails.
    errno = 0;
    const int previous = getpriority(PRIO_PROCESS, 0);
    if (setpriority(PRIO_PROCESS, 0, -10) == 0) {
        log_perf("perf: nice %d -> %d", previous, getpriority(PRIO_PROCESS, 0));
    } else {
        log_perf("perf: nice change refused (%s)", strerror(errno));
    }
}

void perf_apply_thread(void) {
    static int applied = 0;
    static int rt_enabled = -1;
    if (rt_enabled < 0) {
        // Off by default: a real-time presenting thread turns brief lock
        // contention with the main thread (GC, scene load) into a full hang.
        const char *value = getenv("PHASMO_RT");
        rt_enabled = (value != NULL && value[0] == '1') ? 1 : 0;
    }
    if (applied || !perf_enabled() || !rt_enabled) {
        return;
    }
    applied = 1;

    struct sched_param param;
    memset(&param, 0, sizeof(param));
    param.sched_priority = 5;
    const int previous_policy = sched_getscheduler(0);
    if (sched_setscheduler(0, SCHED_FIFO, &param) == 0) {
        log_perf("perf: presenting thread SCHED_FIFO 5 (was policy %d)", previous_policy);
    } else {
        log_perf("perf: SCHED_FIFO refused (%s), keeping policy %d", strerror(errno),
                 previous_policy);
    }
}
