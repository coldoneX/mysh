// signals.c: обработчики сигналов и всё, что связано с масками.
// Два флага ниже меняются из обработчиков, других глобальных переменных нет.

#include "signals.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>

static volatile sig_atomic_t sigint_seen;
static volatile sig_atomic_t sigchld_seen;

static const int IGNORED_SIGNALS[] = {
    SIGQUIT,
    SIGTSTP,
    SIGTTIN,
    SIGTTOU,
};

static const int RESET_SIGNALS[] = {
    SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU, SIGCHLD,
};

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

enum {
    MSEC_PER_SEC = 1000,
    NSEC_PER_MSEC = 1000000,
};

static void on_sigint(int sig);
static void on_sigchld(int sig);
static bool set_handler(int sig, void (*handler)(int), int flags);
static void report_errno(const char *what);

bool signals_init_shell(void)
{
    bool ok = true;

    for (size_t i = 0; i < COUNT_OF(IGNORED_SIGNALS); i++) {
        ok = set_handler(IGNORED_SIGNALS[i], SIG_IGN, 0) && ok;
    }
    // без SA_RESTART, чтобы read и waitpid вернули EINTR и мы заметили Ctrl-C
    ok = set_handler(SIGINT, on_sigint, 0) && ok;
    ok = set_handler(SIGCHLD, on_sigchld, SA_RESTART) && ok;
    return ok;
}

bool signals_reset_child(void)
{
    bool ok = true;

    for (size_t i = 0; i < COUNT_OF(RESET_SIGNALS); i++) {
        ok = set_handler(RESET_SIGNALS[i], SIG_DFL, 0) && ok;
    }

    sigset_t empty;
    sigemptyset(&empty);
    if (sigprocmask(SIG_SETMASK, &empty, NULL) < 0) {
        report_errno("sigprocmask");
        ok = false;
    }
    return ok;
}

bool signals_take_sigint(void)
{
    bool seen = sigint_seen != 0;
    sigint_seen = 0;
    return seen;
}

bool signals_take_sigchld(void)
{
    bool seen = sigchld_seen != 0;
    sigchld_seen = 0;
    return seen;
}

wait_result_t signals_wait_readable(int fd, int timeout_ms)
{
    // пока проверяем флаг, SIGINT заблокирован. pselect разблокирует его
    // только на время ожидания, так сигнал не проскочит между проверкой и
    // ожиданием
    sigset_t block;
    sigset_t old;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    if (sigprocmask(SIG_BLOCK, &block, &old) < 0) {
        report_errno("sigprocmask");
        return WAIT_ERROR;
    }
    sigset_t during = old;
    sigdelset(&during, SIGINT);

    struct timespec timeout = {
        .tv_sec = timeout_ms / MSEC_PER_SEC,
        .tv_nsec = (long)(timeout_ms % MSEC_PER_SEC) * NSEC_PER_MSEC,
    };
    wait_result_t result = WAIT_ERROR;

    for (;;) {
        if (signals_take_sigint()) {
            result = WAIT_INTERRUPTED;
            break;
        }
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(fd, &readable);
        int ready =
            pselect(fd + 1, &readable, NULL, NULL, timeout_ms < 0 ? NULL : &timeout, &during);
        if (ready < 0 && errno == EINTR) {
            continue;  // флаг проверим в начале цикла
        }
        if (ready < 0) {
            report_errno("pselect");
        }
        result = (ready > 0) ? WAIT_READY : (ready == 0) ? WAIT_TIMEOUT : WAIT_ERROR;
        break;
    }

    int saved_errno = errno;
    if (sigprocmask(SIG_SETMASK, &old, NULL) < 0) {
        report_errno("sigprocmask");
    }
    errno = saved_errno;
    return result;
}

// В обработчиках только ставим флаг, errno сохраняем на всякий случай.
static void on_sigint(int sig)
{
    (void)sig;
    int saved_errno = errno;
    sigint_seen = 1;
    errno = saved_errno;
}

static void on_sigchld(int sig)
{
    (void)sig;
    int saved_errno = errno;
    sigchld_seen = 1;
    errno = saved_errno;
}

static bool set_handler(int sig, void (*handler)(int), int flags)
{
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = handler;
    action.sa_flags = flags;
    sigemptyset(&action.sa_mask);

    if (sigaction(sig, &action, NULL) < 0) {
        report_errno("sigaction");
        return false;
    }
    return true;
}

static void report_errno(const char *what)
{
    fprintf(stderr, "mysh: %s: %s\n", what, strerror(errno));
}
