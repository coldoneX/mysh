// token.h: токены и список токенов.
// Список заполняет лексер, потом его читает парсер.

#ifndef MYSH_TOKEN_H
#define MYSH_TOKEN_H

#include <stddef.h>
#include <stdio.h>

#include "word.h"

typedef enum {
    TOK_WORD,        // слово (команда, аргумент или имя файла)
    TOK_PIPE,        // |
    TOK_PIPE_AMP,    // |&
    TOK_AND_IF,      // &&
    TOK_OR_IF,       // ||
    TOK_SEMI,        // ;
    TOK_AMP,         // &
    TOK_LPAREN,      // (
    TOK_RPAREN,      // )
    TOK_LESS,        // <
    TOK_GREAT,       // >
    TOK_DGREAT,      // >>
    TOK_LESSGREAT,   // <>
    TOK_AND_GREAT,   // &>
    TOK_AND_DGREAT,  // &>>
    TOK_NEWLINE,     // перевод строки вне кавычек
    TOK_EOF,         // конец ввода
} token_type_t;

typedef struct {
    token_type_t type;
    word_t word;  // заполнено только у TOK_WORD
    size_t line;  // номер строки во вводе
} token_t;

typedef struct {
    token_t *items;
    size_t count;
    size_t capacity;
} token_list_t;

// Добавить токен в конец. Слово дальше освобождает сам список.
void token_list_push(token_list_t *list, token_type_t type, word_t word, size_t line);

// Освободить список вместе со словами.
void token_list_free(token_list_t *list);

// Вывод для --dump-tokens, по токену на строку.
void token_list_dump(const token_list_t *list, FILE *out);

// Как токен выглядит в тексте ("&&") или его имя (WORD, NEWLINE, EOF).
const char *token_type_name(token_type_t type);

#endif  // MYSH_TOKEN_H
