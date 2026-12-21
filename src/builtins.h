// builtins.h: встроенные команды cd, pwd, echo, help, exit, exec, umask,
// jobs, fg, bg, kill, wait, disown, а также set, unset, export (доп 1).
// exec обрабатывается в executor.c, потому что ему нужны перенаправления.
// Командам передаётся exec_state_t: там таблица заданий, терминал
// и флаг exit_requested для exit.

#ifndef MYSH_BUILTINS_H
#define MYSH_BUILTINS_H

#include <stdbool.h>
#include <stddef.h>

#include "executor.h"

bool builtin_exists(const char *name);

// Выполнить встроенную команду argv[0]. Возвращает её код.
int builtin_run(char *const argv[], exec_state_t *state);

#endif
