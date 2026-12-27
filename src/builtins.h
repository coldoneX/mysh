// builtins.h: встроенные команды cd, pwd, echo, help, exit, exec, umask,
// jobs, fg, bg, kill, wait, disown, set, unset, export, history.
// exec обрабатывается в executor.c, потому что ему нужны перенаправления.

#ifndef MYSH_BUILTINS_H
#define MYSH_BUILTINS_H

#include <stdbool.h>
#include <stddef.h>

#include "executor.h"

bool builtin_exists(const char *name);

// для Tab
size_t builtin_count(void);
const char *builtin_name(size_t index);

// Выполнить встроенную команду argv[0], возвращает её код
int builtin_run(char *const argv[], exec_state_t *state);

#endif
