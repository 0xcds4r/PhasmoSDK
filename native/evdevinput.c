#include "evdevinput.h"

#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEVICES 32

static int g_fds[MAX_DEVICES];
static int g_count;
#define WATCHED_KEYS 16
static int g_watched[WATCHED_KEYS];
static volatile int g_watched_pending[WATCHED_KEYS];
static int g_watched_count;
static volatile int g_f8;
static volatile int g_click;
static volatile int g_dx;
static volatile int g_dy;
static int g_started;

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void *reader_thread(void *argument) {
    (void)argument;
    struct pollfd fds[MAX_DEVICES];
    for (;;) {
        for (int i = 0; i < g_count; ++i) {
            fds[i].fd = g_fds[i];
            fds[i].events = POLLIN;
            fds[i].revents = 0;
        }
        const int ready = poll(fds, (nfds_t)g_count, 100);
        if (ready <= 0) {
            continue;
        }
        for (int i = 0; i < g_count; ++i) {
            // A device that went away (unplugged, permissions revoked) keeps
            // signalling POLLERR/POLLHUP and spun this thread at 100% CPU. Drop it.
            if ((fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                close(g_fds[i]);
                g_fds[i] = g_fds[g_count - 1];
                --g_count;
                --i;
                continue;
            }
            if ((fds[i].revents & POLLIN) == 0) {
                continue;
            }
            struct input_event events[64];
            const ssize_t bytes = read(g_fds[i], events, sizeof(events));
            if (bytes <= 0) {
                close(g_fds[i]);
                g_fds[i] = g_fds[g_count - 1];
                --g_count;
                --i;
                continue;
            }
            const size_t count = (size_t)bytes / sizeof(events[0]);
            for (size_t k = 0; k < count; ++k) {
                const struct input_event *event = &events[k];
                if (event->type == EV_KEY) {
                    // Several devices can report the same key (physical
                    // keyboard + virtual), so presses are debounced.
                    static long last_f8 = 0;
                    static long last_click = 0;
                    static long last_key[WATCHED_KEYS];
                    if (event->value == 1) {
                        for (int w = 0; w < g_watched_count; ++w) {
                            if (g_watched[w] != event->code) {
                                continue;
                            }
                            const long stamp = now_ms();
                            if (stamp - last_key[w] > 300) {
                                last_key[w] = stamp;
                                g_watched_pending[w] = 1;
                            }
                        }
                    }
                    if (event->code == KEY_F8 && event->value == 1) {
                        const long stamp = now_ms();
                        if (stamp - last_f8 > 300) {
                            last_f8 = stamp;
                            g_f8 = 1;
                        }
                    } else if (event->code == BTN_LEFT && event->value == 1) {
                        const long stamp = now_ms();
                        if (stamp - last_click > 200) {
                            last_click = stamp;
                            g_click = 1;
                        }
                    }
                } else if (event->type == EV_REL) {
                    if (event->code == REL_X) {
                        g_dx += event->value;
                    } else if (event->code == REL_Y) {
                        g_dy += event->value;
                    }
                }
            }
        }
    }
    return NULL;
}

int evdevinput_init(void) {
    if (g_started) {
        return 1;
    }
    g_started = 1;
    for (int index = 0; index < MAX_DEVICES && g_count < MAX_DEVICES; ++index) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", index);
        const int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            continue;
        }
        unsigned long capabilities[(EV_MAX + 8 * sizeof(unsigned long)) /
                                   (8 * sizeof(unsigned long))] = {0};
        if (ioctl(fd, EVIOCGBIT(0, sizeof(capabilities)), capabilities) < 0) {
            close(fd);
            continue;
        }
        const int has_key = (capabilities[EV_KEY / (8 * sizeof(unsigned long))] >>
                             (EV_KEY % (8 * sizeof(unsigned long)))) & 1;
        const int has_rel = (capabilities[EV_REL / (8 * sizeof(unsigned long))] >>
                             (EV_REL % (8 * sizeof(unsigned long)))) & 1;
        if (!has_key && !has_rel) {
            close(fd);
            continue;
        }
        g_fds[g_count++] = fd;
    }
    FILE *log = fopen("/tmp/phasmosdk-vk.log", "a");
    if (log != NULL) {
        fprintf(log, "evdevinput: %d devices\n", g_count);
        fclose(log);
    }
    if (g_count == 0) {
        return 0;
    }
    pthread_t thread;
    if (pthread_create(&thread, NULL, reader_thread, NULL) == 0) {
        pthread_detach(thread);
    }
    return 1;
}

void evdevinput_watch(int code) {
    if (g_watched_count >= WATCHED_KEYS) {
        return;
    }
    g_watched[g_watched_count++] = code;
}

int evdevinput_take(int code) {
    for (int w = 0; w < g_watched_count; ++w) {
        if (g_watched[w] == code && g_watched_pending[w]) {
            g_watched_pending[w] = 0;
            return 1;
        }
    }
    return 0;
}

void evdevinput_take_mouse(int *dx, int *dy, int *clicked) {
    if (dx != NULL) {
        *dx = g_dx;
        g_dx = 0;
    }
    if (dy != NULL) {
        *dy = g_dy;
        g_dy = 0;
    }
    if (clicked != NULL) {
        *clicked = 0;
        if (g_click) {
            g_click = 0;
            *clicked = 1;
        }
    }
}
