// История команд. Файл ~/.mysh_history читается при запуске, новые строки
// сразу дописываются через O_APPEND, поэтому несколько mysh не мешают друг другу.

#ifndef MYSH_HISTORY_H
#define MYSH_HISTORY_H

#include <stdbool.h>
#include <stddef.h>

enum { HISTORY_MAX = 1000 };  // ограничение из ТЗ

typedef struct {
    char *entries[HISTORY_MAX];  // entries[0] самая старая
    size_t count;
    int fd;  // -1, если файла нет
} history_t;

// читает файл и открывает его на дописывание, лишние строки обрезает.
// path == NULL: история только в памяти
history_t *history_open(const char *path);
void history_close(history_t *history);

// пустые строки не добавляются
void history_add(history_t *history, const char *line);

// поиск назад для Ctrl-R: последняя строка до before, содержащая query
bool history_find(const history_t *history, const char *query, size_t before, size_t *found);

#endif  // MYSH_HISTORY_H
