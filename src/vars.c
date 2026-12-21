// vars.c: таблица переменных. Обычный массив, поиск перебором:
// переменных немного, этого хватает.

#include "vars.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

static var_t *find(const vars_t *vars, const char *name);
static var_t *find_or_add(vars_t *vars, const char *name);

void vars_import(vars_t *vars, char *const *environment)
{
    for (size_t i = 0; environment[i] != NULL; i++) {
        const char *equals = strchr(environment[i], '=');
        if (equals == NULL) {
            continue;
        }

        size_t name_len = (size_t)(equals - environment[i]);
        char *name = xmalloc(name_len + 1);
        memcpy(name, environment[i], name_len);
        name[name_len] = '\0';

        // имена не по правилам (бывают и такие) пропускаем
        if (vars_valid_name(name)) {
            vars_set(vars, name, equals + 1);
            vars_export(vars, name);
        }
        free(name);
    }
}

const char *vars_get(const vars_t *vars, const char *name)
{
    const var_t *var = find(vars, name);
    return (var != NULL) ? var->value : NULL;
}

void vars_set(vars_t *vars, const char *name, const char *value)
{
    var_t *var = find_or_add(vars, name);
    free(var->value);
    var->value = xstrdup(value);
}

void vars_unset(vars_t *vars, const char *name)
{
    var_t *var = find(vars, name);
    if (var == NULL) {
        return;
    }
    free(var->name);
    free(var->value);
    *var = vars->items[--vars->count];  // на место удалённой ставим последнюю
}

void vars_export(vars_t *vars, const char *name)
{
    find_or_add(vars, name)->exported = true;
}

bool vars_valid_name(const char *name)
{
    if (!isalpha((unsigned char)name[0]) && name[0] != '_') {
        return false;
    }
    for (size_t i = 1; name[i] != '\0'; i++) {
        if (!isalnum((unsigned char)name[i]) && name[i] != '_') {
            return false;
        }
    }
    return true;
}

char **vars_environ(const vars_t *vars)
{
    char **environment = xcalloc(vars->count + 1, sizeof(char *));
    size_t count = 0;

    for (size_t i = 0; i < vars->count; i++) {
        const var_t *var = &vars->items[i];
        if (!var->exported || var->value == NULL) {
            continue;
        }
        strbuf_t entry = {0};
        strbuf_append(&entry, var->name);
        strbuf_push(&entry, '=');
        strbuf_append(&entry, var->value);
        environment[count++] = strbuf_take(&entry);
    }
    return environment;
}

void vars_environ_free(char **environment)
{
    for (size_t i = 0; environment[i] != NULL; i++) {
        free(environment[i]);
    }
    free(environment);
}

void vars_free(vars_t *vars)
{
    for (size_t i = 0; i < vars->count; i++) {
        free(vars->items[i].name);
        free(vars->items[i].value);
    }
    free(vars->items);
    *vars = (vars_t){0};
}

static var_t *find(const vars_t *vars, const char *name)
{
    for (size_t i = 0; i < vars->count; i++) {
        if (strcmp(vars->items[i].name, name) == 0) {
            return &vars->items[i];
        }
    }
    return NULL;
}

static var_t *find_or_add(vars_t *vars, const char *name)
{
    var_t *var = find(vars, name);
    if (var != NULL) {
        return var;
    }
    grow_array((void **)&vars->items, vars->count, &vars->cap, sizeof(var_t));
    var = &vars->items[vars->count++];
    *var = (var_t){.name = xstrdup(name), .value = NULL, .exported = false};
    return var;
}