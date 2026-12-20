// signals.h: сигналы.
// В интерактивном режиме shell игнорирует SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU,
// иначе его самого остановил бы Ctrl-Z или вызов tcsetpgrp.
// SIGINT не игнорируем: обработчик ставит флаг, его смотрят редактор и wait.
// Обработчик SIGCHLD тоже только ставит флаг, процессы собирает waitpid.
// Потомки перед exec возвращают всем сигналам обработку по умолчанию.
//
// Флаги из обработчиков это единственные глобальные переменные в проекте,
// они static в signals.c.

#ifndef MYSH_SIGNALS_H
#define MYSH_SIGNALS_H

#include <stdbool.h>

// Поставить обработчики (sigaction). Один раз при старте интерактивного режима.
bool signals_init_shell(void);

// Для потомка перед exec: обработка по умолчанию и пустая маска
// (sigprocmask). Игнор и маска переживают exec, поэтому сбрасываем.
bool signals_reset_child(void);

// Был ли SIGINT с прошлой проверки (флаг сбрасывается).
bool signals_take_sigint(void);

// Был ли SIGCHLD с прошлой проверки (флаг сбрасывается).
bool signals_take_sigchld(void);

typedef enum {
    WAIT_READY,        // можно читать
    WAIT_TIMEOUT,      // вышло время
    WAIT_INTERRUPTED,  // нажали Ctrl-C
    WAIT_ERROR,        // ошибка pselect
} wait_result_t;

// Ждать, пока в fd появятся данные, не дольше timeout_ms (< 0 без лимита).
// Используется pselect с маской: так Ctrl-C не потеряется, даже если пришёл
// прямо перед началом ожидания.
wait_result_t signals_wait_readable(int fd, int timeout_ms);

#endif  // MYSH_SIGNALS_H
