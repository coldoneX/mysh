// word.h: слово из командной строки.
// Слово хранится по частям, у каждой части отмечено, была ли она в кавычках
// (по ТЗ это нужно хранить в дереве):
//   PART_PLAIN    без кавычек
//   PART_DQUOTED  в "..."
//   PART_LITERAL  в '...' или экранированный символ (\x)
// От "" остаётся пустая часть, поэтому "" тоже считается аргументом.

#ifndef MYSH_WORD_H
#define MYSH_WORD_H

#include <stdbool.h>
#include <stddef.h>

#include "util.h"

typedef enum {
    PART_PLAIN,
    PART_DQUOTED,
    PART_LITERAL,
} part_kind_t;

typedef struct {
    part_kind_t kind;
    char *text;
} word_part_t;

// parts увеличиваем через realloc на одну часть, ёмкость не храним.
typedef struct {
    word_part_t *parts;
    size_t count;
} word_t;

// Начать новую часть, если последняя часть другого вида.
// Нужно для "": часть создаётся, даже если в неё ничего не попадёт.
void word_begin_part(word_t *word, part_kind_t kind);

// Добавить символ в часть нужного вида (если надо, начать новую).
void word_push(word_t *word, part_kind_t kind, char c);
void word_free(word_t *word);
word_t word_copy(const word_t *word);

// Записать слово обратно с кавычками, как его можно было бы ввести.
void word_format(const word_t *word, strbuf_t *out);

#endif  // MYSH_WORD_H
