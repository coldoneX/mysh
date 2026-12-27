// Из слов дерева делаем argv. Подставляем $name и $?, значение без кавычек
// режем по пробелам, а слово с * ? [ заменяем на подходящие файлы.
// Пустое слово без кавычек пропадает, а "" остаётся пустым аргументом.

#ifndef MYSH_EXPAND_H
#define MYSH_EXPAND_H

#include <stddef.h>

#include "executor.h"
#include "word.h"

// argv с NULL в конце, освобождать через expand_free
char **expand_words(const word_t *words, size_t count, const exec_state_t *state, size_t *argc);

// имя файла для > < и т.д. Если вышло не одно слово, ошибка ambiguous redirect
char *expand_redirect_target(const word_t *word, const exec_state_t *state);

void expand_free(char **argv);

#endif  // MYSH_EXPAND_H
