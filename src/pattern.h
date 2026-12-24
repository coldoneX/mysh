// Шаблоны имён файлов: * ? [abc] [a-z] [!abc]. fnmatch и glob не используем.
// Символ после \ считается обычным. Так expand отмечает то, что было
// в кавычках, например "*".c приходит сюда как \*.c

#ifndef MYSH_PATTERN_H
#define MYSH_PATTERN_H

#include <stdbool.h>
#include <stddef.h>

// подходит ли name под pattern (оба без /)
bool pattern_match(const char *pattern, const char *name);

// все пути под шаблон, отсортированные побайтово (как bash при LC_ALL=C)
void pattern_expand(const char *pattern, char ***matches, size_t *count);

void pattern_free(char **matches, size_t count);

#endif  // MYSH_PATTERN_H