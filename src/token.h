// token.h — лексема (токен) командного интерпретатора mysh.
//
// Модуль описывает, что такое токен, и хранит токены в списке, который
// растёт сам. Токены создаёт лексер, читает парсер.

#ifndef MYSH_TOKEN_H
#define MYSH_TOKEN_H

#include <stddef.h>
#include <stdio.h>

#include "word.h"

typedef enum {
    TOK_WORD,        // слово: имя команды, аргумент, имя файла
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
    TOK_EOF,         // конец входных данных
} token_type_t;

typedef struct {
    token_type_t type;
    word_t word;  // только у TOK_WORD: части слова со сведениями о кавычках
    size_t line;  // номер строки ввода, для сообщений об ошибках
} token_t;

typedef struct {
    token_t *items;
    size_t count;
    size_t capacity;
} token_list_t;

// Добавляет токен в конец списка; слово переходит во владение списка.
void token_list_push(token_list_t *list, token_type_t type, word_t word, size_t line);

// Освобождает слова и массив. После вызова список пуст.
void token_list_free(token_list_t *list);

// Печатает токены по одному в строке (режим --dump-tokens).
void token_list_dump(const token_list_t *list, FILE *out);

// Запись оператора ("&&") или имя токена (WORD, NEWLINE, EOF).
const char *token_type_name(token_type_t type);

#endif  // MYSH_TOKEN_H