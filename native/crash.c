#define _GNU_SOURCE
#include "crash.h"

#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#define CRASH_LOG "/tmp/phasmosdk-crash.log"

volatile const char *g_crash_phase = "startup";
static __thread const char *t_crash_phase = NULL;

static struct sigaction g_previous[NSIG];
static int g_installed = 0;
static int g_in_handler = 0;

void crash_set_phase(const char *phase) {
    t_crash_phase = phase;
    g_crash_phase = phase;
}

static void put(int fd, const char *text) {
    if (text == NULL) {
        return;
    }
    size_t left = strlen(text);
    while (left > 0) {
        const ssize_t written = write(fd, text, left);
        if (written <= 0) {
            return;
        }
        text += written;
        left -= (size_t)written;
    }
}

static void put_hex(int fd, uint64_t value) {
    static const char digits[] = "0123456789abcdef";
    char buffer[19];
    buffer[0] = '0';
    buffer[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        buffer[2 + i] = digits[(value >> ((15 - i) * 4)) & 0xF];
    }
    buffer[18] = 0;
    put(fd, buffer);
}

static void put_dec(int fd, long value) {
    char buffer[24];
    int i = (int)sizeof(buffer) - 1;
    buffer[i] = 0;
    const int negative = value < 0;
    unsigned long magnitude = negative ? (unsigned long)(-value) : (unsigned long)value;
    do {
        buffer[--i] = (char)('0' + (magnitude % 10));
        magnitude /= 10;
    } while (magnitude != 0);
    if (negative) {
        buffer[--i] = '-';
    }
    put(fd, &buffer[i]);
}

static const char *signal_name(int signal_number) {
    switch (signal_number) {
        case SIGSEGV:
            return "SIGSEGV";
        case SIGBUS:
            return "SIGBUS";
        case SIGILL:
            return "SIGILL";
        case SIGFPE:
            return "SIGFPE";
        case SIGABRT:
            return "SIGABRT";
        case SIGTRAP:
            return "SIGTRAP";
        default:
            return "signal";
    }
}

static void crash_handler(int signal_number, siginfo_t *info, void *context) {
    if (g_in_handler) {
        // Something faulted inside the dump itself: die quickly instead of looping.
        signal(signal_number, SIG_DFL);
        raise(signal_number);
        _exit(128 + signal_number);
    }
    g_in_handler = 1;

    const int fd = open(CRASH_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        put(fd, "\n=== crash: ");
        put(fd, signal_name(signal_number));
        put(fd, "  phase=");
        put(fd, (const char *)(t_crash_phase != NULL ? t_crash_phase : g_crash_phase));
        put(fd, "  tid=");
        put_dec(fd, (long)syscall(SYS_gettid));
        if (info != NULL) {
            put(fd, "  addr=");
            put_hex(fd, (uint64_t)(uintptr_t)info->si_addr);
            put(fd, "  code=");
            put_dec(fd, (long)info->si_code);
        }
        put(fd, "\n");

        ucontext_t *uc = (ucontext_t *)context;
        if (uc != NULL) {
            const greg_t *regs = uc->uc_mcontext.gregs;
            put(fd, "  rip=");
            put_hex(fd, (uint64_t)regs[REG_RIP]);
            put(fd, " rsp=");
            put_hex(fd, (uint64_t)regs[REG_RSP]);
            put(fd, " rbp=");
            put_hex(fd, (uint64_t)regs[REG_RBP]);
            put(fd, " rax=");
            put_hex(fd, (uint64_t)regs[REG_RAX]);
            put(fd, " rbx=");
            put_hex(fd, (uint64_t)regs[REG_RBX]);
            put(fd, " rdi=");
            put_hex(fd, (uint64_t)regs[REG_RDI]);
            put(fd, " rsi=");
            put_hex(fd, (uint64_t)regs[REG_RSI]);
            put(fd, "\n");
        }

        void *frames[64];
        const int frame_count = backtrace(frames, 64);
        put(fd, "--- backtrace ---\n");
        backtrace_symbols_fd(frames, frame_count, fd);
        put(fd, "=== end\n");
        close(fd);
    }

    // Let Wine's own handler run; its crash dialog / dump is still useful.
    struct sigaction *previous = &g_previous[signal_number];
    if ((previous->sa_flags & SA_SIGINFO) != 0 && previous->sa_sigaction != NULL) {
        previous->sa_sigaction(signal_number, info, context);
    } else if (previous->sa_handler != SIG_DFL && previous->sa_handler != SIG_IGN &&
               previous->sa_handler != NULL) {
        previous->sa_handler(signal_number);
    }
    signal(signal_number, SIG_DFL);
    raise(signal_number);
}

void crash_install(void) {
    if (g_installed) {
        return;
    }
    g_installed = 1;
    const int signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
    static char alternate_stack[64 * 1024];
    stack_t stack;
    memset(&stack, 0, sizeof(stack));
    stack.ss_sp = alternate_stack;
    stack.ss_size = sizeof(alternate_stack);
    // A stack overflow inside our own code still needs room to run the handler.
    sigaltstack(&stack, NULL);
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); ++i) {
        struct sigaction action;
        memset(&action, 0, sizeof(action));
        action.sa_sigaction = crash_handler;
        action.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&action.sa_mask);
        sigaction(signals[i], &action, &g_previous[signals[i]]);
    }
    const int fd = open(CRASH_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        put(fd, "=== crash handler installed ===\n");
        close(fd);
    }
}

__attribute__((constructor)) static void crash_constructor(void) { crash_install(); }
