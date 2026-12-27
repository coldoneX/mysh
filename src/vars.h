// Переменные шелла. При запуске сюда копируется окружение, эти переменные
// сразу считаются экспортированными. Программам уходят только экспортированные.

#ifndef MYSH_VARS_H
#define MYSH_VARS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *name;
    char *value;  // NULL, если был export без set
    bool exported;
} var_t;

typedef struct {
    var_t *items;
    size_t count;
    size_t cap;
} vars_t;

// берёт строки вида ИМЯ=значение, обычно из environ
void vars_import(vars_t *vars, char *const *environment);

// NULL, если такой переменной нет
const char *vars_get(const vars_t *vars, const char *name);
void vars_set(vars_t *vars, const char *name, const char *value);
void vars_unset(vars_t *vars, const char *name);
void vars_export(vars_t *vars, const char *name);

// буква или _, дальше буквы, цифры и _
bool vars_valid_name(const char *name);

// окружение для запускаемой программы, в конце NULL
char **vars_environ(const vars_t *vars);
void vars_environ_free(char **environment);

void vars_free(vars_t *vars);

#endif
