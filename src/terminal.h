// terminal.h: режимы терминала и передача его заданиям.
// Raw mode: без эха и без ожидания Enter, в нём работает редактор строки.
// Канонический режим: обычный, его получают запущенные программы.
// Пока терминал у shell, включён raw. Перед тем как отдать терминал заданию,
// включаем канонический, а когда забираем обратно, снова raw.
// ISIG в raw оставлен, так что Ctrl-C, Ctrl-\ и Ctrl-Z всё так же шлют
// сигналы. Если на переднем плане сам shell, SIGINT ловит обработчик,
// а SIGQUIT и SIGTSTP игнорируются.

#ifndef MYSH_TERMINAL_H
#define MYSH_TERMINAL_H

#include <stdbool.h>
#include <sys/types.h>
#include <termios.h>

typedef struct {
    bool enabled;           // shell работает с терминалом
    int fd;                 // fd терминала
    pid_t shell_pgid;       // группа самого shell
    bool raw;               // сейчас включён raw
    struct termios cooked;  // настройки терминала при запуске
} terminal_t;

// При старте: своя группа процессов на переднем плане, обработчики сигналов,
// сохранить настройки терминала. Raw включит редактор, когда начнёт читать.
// false при ошибке.
bool terminal_acquire(terminal_t *terminal);

// Включить или выключить raw (выключаются ICANON и ECHO).
// Если режим уже такой или терминала нет, ничего не делает.
bool terminal_set_raw(terminal_t *terminal, bool raw);

// Канонический режим и терминал группе pgid.
bool terminal_give(terminal_t *terminal, pid_t pgid);

// Забрать терминал обратно и включить raw. Режим ставим заново в любом
// случае: программа могла сломать настройки терминала, если упала.
bool terminal_take(terminal_t *terminal);

// Вернуть терминалу настройки как при запуске (при выходе и перед exec).
void terminal_restore(terminal_t *terminal);

#endif  // MYSH_TERMINAL_H
