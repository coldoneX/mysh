// expand.h: превращает слова из дерева в аргументы команды.
// Порядок как в bash:
//   1. подстановки $name и $? (доп 1);
//   2. результат подстановки вне кавычек делится на поля по пробелу,
//      табуляции и переводу строки;
// Кавычки уже сняты лексером, части слова помнят, были ли они в кавычках.
// Пустое поле без кавычек аргументом не становится, а "" становится.

#ifndef MYSH_EXPAND_H
#define MYSH_EXPAND_H

#include <stddef.h>

#include "executor.h"
#include "word.h"

// Слова -> argv с NULL в конце, в *argc число аргументов.
// Освобождать через expand_free.
char **expand_words(const word_t *words, size_t count, const exec_state_t *state, size_t *argc);

// Имя файла для перенаправления: должно получиться ровно одно поле.
// Иначе NULL и сообщение "ambiguous redirect". Освобождать через free.
char *expand_redirect_target(const word_t *word, const exec_state_t *state);

void expand_free(char **argv);

#endif