// terminal.c: работа с терминалом через termios и tcsetpgrp.

#include "terminal.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "signals.h"

static bool wait_for_foreground(terminal_t *terminal);
static bool apply_mode(const terminal_t *terminal, const struct termios *mode);
static void report_errno(const char *what);

bool terminal_acquire(terminal_t *terminal)
{
    terminal->fd = STDIN_FILENO;
    terminal->raw = false;

    if (!wait_for_foreground(terminal) || !signals_init_shell()) {
        return false;
    }

    pid_t pid = getpid();
    if (getpgrp() != pid && setpgid(pid, pid) < 0) {
        report_errno("setpgid");
        return false;
    }
    if (tcsetpgrp(terminal->fd, pid) < 0) {
        report_errno("tcsetpgrp");
        return false;
    }
    if (tcgetattr(terminal->fd, &terminal->cooked) < 0) {
        report_errno("tcgetattr");
        return false;
    }

    terminal->shell_pgid = pid;
    terminal->enabled = true;
    return true;
}

bool terminal_set_raw(terminal_t *terminal, bool raw)
{
    if (!terminal->enabled || terminal->raw == raw) {
        return true;
    }

    struct termios mode = terminal->cooked;
    if (raw) {
        mode.c_lflag &= (tcflag_t) ~(ICANON | ECHO);  // ISIG не трогаем, см. terminal.h
        mode.c_iflag &= (tcflag_t)~IXON;              // чтобы Ctrl-S не замораживал вывод
        mode.c_cc[VMIN] = 1;                          // read возвращается после каждого байта
        mode.c_cc[VTIME] = 0;                         // и ждёт без таймаута
    }

    if (!apply_mode(terminal, &mode)) {
        return false;
    }
    terminal->raw = raw;
    return true;
}

bool terminal_give(terminal_t *terminal, pid_t pgid)
{
    terminal_set_raw(terminal, false);

    if (tcsetpgrp(terminal->fd, pgid) < 0) {
        // группы уже нет (задание успело завершиться), это не ошибка
        if (errno != ESRCH && errno != EPERM) {
            report_errno("tcsetpgrp");
        }
        return false;
    }
    return true;
}

bool terminal_take(terminal_t *terminal)
{
    bool ok = true;

    if (tcsetpgrp(terminal->fd, terminal->shell_pgid) < 0) {
        report_errno("tcsetpgrp");
        ok = false;
    }
    terminal->raw = false;  // чтобы set_raw точно применил режим
    return terminal_set_raw(terminal, true) && ok;
}

void terminal_restore(terminal_t *terminal)
{
    terminal_set_raw(terminal, false);
}

// Если нас запустили в фоне, останавливаемся SIGTTIN и ждём, пока не
// выведут на передний план.
static bool wait_for_foreground(terminal_t *terminal)
{
    for (;;) {
        pid_t foreground = tcgetpgrp(terminal->fd);
        if (foreground < 0) {
            report_errno("tcgetpgrp");
            return false;
        }
        if (foreground == getpgrp()) {
            return true;
        }
        if (kill(-getpgrp(), SIGTTIN) < 0) {
            report_errno("kill");
            return false;
        }
    }
}

// tcsetattr может прерваться сигналом, тогда повторяем.
static bool apply_mode(const terminal_t *terminal, const struct termios *mode)
{
    while (tcsetattr(terminal->fd, TCSADRAIN, mode) < 0) {
        if (errno != EINTR) {
            report_errno("tcsetattr");
            return false;
        }
    }
    return true;
}

static void report_errno(const char *what)
{
    fprintf(stderr, "mysh: %s: %s\n", what, strerror(errno));
}
