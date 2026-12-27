// executor.h: исполнитель, проходит по дереву команд и выполняет его.
// Здесь запускаются программы и встроенные команды, делаются перенаправления,
// конвейеры, списки и подоболочки. В интерактивном режиме ещё и управление
// заданиями: группы процессов, передача терминала, Ctrl-Z.

#ifndef MYSH_EXECUTOR_H
#define MYSH_EXECUTOR_H

#include <stdbool.h>

#include "ast.h"
#include "history.h"
#include "jobs.h"
#include "terminal.h"
#include "vars.h"

// Создаётся как {0}, потом executor_init, в конце executor_state_free.
typedef struct {
    int last_status;      // код последней команды
    bool exit_requested;  // exit попросил завершиться
    bool exit_warned;     // exit уже предупредил про остановленные задания
    bool interactive;     // работаем с терминалом, есть управление заданиями
    terminal_t terminal;
    job_table_t jobs;
    vars_t vars;
    history_t *history;  // NULL, если не интерактивный режим
} exec_state_t;

// В интерактивном режиме забирает терминал себе (terminal.h).
// false при ошибке.
bool executor_init(exec_state_t *state, bool interactive);

// Выполнить дерево, код попадает в state->last_status.
// Если после этого стоит exit_requested, main завершает работу.
void executor_run(const ast_node_t *root, exec_state_t *state);

void executor_state_free(exec_state_t *state);

#endif
