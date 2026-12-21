// vars.h: переменные интерпретатора (доп 1).
// Таблица лежит в exec_state_t, глобальной переменной нет. При старте в неё
// копируется окружение процесса, такие переменные сразу помечены export.
// Дочернему процессу передаются только помеченные export.

#ifndef MYSH_VARS_H
#define MYSH_VARS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *name;
    char *value;  // NULL, если сделали export, а значения ещё нет
    bool exported;
} var_t;

typedef struct {
    var_t *items;
    size_t count;
    size_t cap;
} vars_t;

// Скопировать переменные из массива "ИМЯ=значение" (из environ).
void vars_import(vars_t *vars, char *const *environment);

// Значение или NULL, если переменной нет.
const char *vars_get(const vars_t *vars, const char *name);
void vars_set(vars_t *vars, const char *name, const char *value);
void vars_unset(vars_t *vars, const char *name);
void vars_export(vars_t *vars, const char *name);

// Имя по ТЗ: [A-Za-z_][A-Za-z0-9_]*
bool vars_valid_name(const char *name);

// Массив "ИМЯ=значение" для exec, в конце NULL. Освобождать vars_environ_free.
char **vars_environ(const vars_t *vars);
void vars_environ_free(char **environment);

void vars_free(vars_t *vars);

#endif  // MYSH_VARS_H