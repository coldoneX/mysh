// lexer.h: лексер, превращает текст команды в список токенов.
// Здесь же обрабатываются кавычки, \, комментарии и продолжение строки.
// Кавычки из слова убираются, но в word_t остаётся отметка, какая часть
// была в кавычках.

#ifndef MYSH_LEXER_H
#define MYSH_LEXER_H

#include "token.h"

enum { LEXER_ERRBUF_SIZE = 256 };

typedef enum {
    LEX_OK,         // всё разобрано, в конце TOK_EOF
    LEX_NEED_MORE,  // не закрыта кавычка или строка кончается на \,
                    // нужно дочитать ещё строку
} lex_status_t;

// Разбирает весь input. При LEX_OK out потом освобождается token_list_free,
// иначе out пустой, а в errbuf лежит сообщение.
lex_status_t lexer_tokenize(const char *input, token_list_t *out, char errbuf[LEXER_ERRBUF_SIZE]);

#endif  // MYSH_LEXER_H
