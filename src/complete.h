// Варианты для Tab. Первое слово дополняется встроенными командами
// и программами из PATH, остальные именами файлов.

#ifndef MYSH_COMPLETE_H
#define MYSH_COMPLETE_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    size_t start;  // слово это line[start, cursor)
    char *text;    // на что заменить слово, NULL если вариантов нет
    char **names;  // по алфавиту, у каталогов / в конце
    size_t count;
    size_t cap;
} completion_t;

// path это значение PATH
void completion_find(const char *line, size_t cursor, const char *path, completion_t *result);
void completion_free(completion_t *result);

#endif
