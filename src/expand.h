// expand.h: превращает слова из дерева в аргументы для команды.
// Пока (база) здесь только склеиваются части слова, одно слово = один аргумент.
// Переменные, $(...) и шаблоны * ? [ из допов потом добавятся сюда.

#ifndef MYSH_EXPAND_H
#define MYSH_EXPAND_H

#include <stddef.h>

#include "word.h"

// Слова -> argv с NULL в конце, в *argc число аргументов.
// Освобождать через expand_free.
char **expand_words(const word_t *words, size_t count, size_t *argc);

// Одно слово (имя файла для перенаправления). Освобождать через free.
char *expand_word(const word_t *word);

void expand_free(char **argv);

#endif  // MYSH_EXPAND_H
