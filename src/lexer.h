// lexer.h — лексический анализатор mysh: текст → список токенов.
//
// Лексер разбирает операторы, слова, кавычки, экранирование, комментарии
// и продолжение строки (\ + перевод строки). Кавычки снимаются здесь, но
// каждое слово помнит, какие его части были в кавычках (word.h).
// Модуль не делает системных вызовов.

#ifndef MYSH_LEXER_H
#define MYSH_LEXER_H

#include "token.h"

enum { LEXER_ERRBUF_SIZE = 256 };

typedef enum {
    LEX_OK,         // токены получены, последний — TOK_EOF
    LEX_NEED_MORE,  // ввод оборвался внутри кавычек или после '\':
                    // нужна следующая строка (в конце ввода — ошибка)
} lex_status_t;

// Разбирает input целиком. При LEX_OK список out нужно освободить
// token_list_free; иначе out пуст, а в errbuf — текст сообщения.
lex_status_t lexer_tokenize(const char *input, token_list_t *out, char errbuf[LEXER_ERRBUF_SIZE]);

#endif  // MYSH_LEXER_H