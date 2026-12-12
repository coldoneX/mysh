// word.h — слово командной строки со сведениями о кавычках.
//   PART_PLAIN   — вне кавычек;
//   PART_DQUOTED — внутри "...";
//   PART_LITERAL — внутри '...' или экранированный символ (\x).
// Пустая пара кавычек оставляет в слове пустую часть: "" — это аргумент.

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

typedef struct {
    word_part_t *parts;
    size_t count;
    size_t cap;
} word_t;

// Начинает часть данного вида, если последняя часть другого вида.
// Так пустая пара кавычек оставляет в слове пустую часть: "" — это слово.
void word_begin_part(word_t *word, part_kind_t kind);

// Дописывает символ в часть данного вида (начиная её при необходимости).
void word_push(word_t *word, part_kind_t kind, char c);
void word_free(word_t *word);
word_t word_copy(const word_t *word);

// Записывает слово так, как его можно ввести снова (с кавычками).
void word_format(const word_t *word, strbuf_t *out);

#endif  // MYSH_WORD_H