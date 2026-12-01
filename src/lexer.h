/*
 * lexer.h — интерфейс лексического анализатора mysh.
 *
 * Превращает входной текст в массив лексем (слова и операторы).
 * Об ошибках разбора сообщает статусом и текстом в errbuf.
 */

#ifndef MYSH_LEXER_H
#define MYSH_LEXER_H

#include <stdbool.h>
#include <stddef.h>

/* Размер буфера для текста ошибки */
#define LEXER_ERRBUF_SIZE 256

/* Префикс сообщений: имя программы по ТЗ может измениться. */
#define LEXER_ERR_PREFIX "mysh: "

typedef enum {
    TOK_WORD,
    TOK_PIPE,     /* |  */
    TOK_AND_IF,   /* && */
    TOK_OR_IF,    /* || */
    TOK_SEMI,     /* ;  */
    TOK_AMP,      /* &  */
    TOK_LPAREN,   /* (  */
    TOK_RPAREN,   /* )  */
    TOK_LESS,     /* <  */
    TOK_GREAT,    /* >  */
    TOK_DGREAT,   /* >> */
    TOK_NEWLINE,
    TOK_EOF       /* всегда последняя лексема */
} token_type_t;

/* text — только у TOK_WORD (без кавычек, может быть пустой), иначе NULL. */
typedef struct {
    token_type_t type;
    char *text;
    size_t line;    /* строка ввода, с 1 */
} token_t;

typedef enum {
    LEX_OK,
    LEX_NEED_MORE,  /* незакрытая кавычка или '\' в конце: нужно дописать ввод */
    LEX_ERROR       /* перенаправление с номером дескриптора (2>f) */
} lex_status_t;


lex_status_t lexer_tokenize(const char *input,
                            token_t **out_tokens,
                            size_t *out_count,
                            char errbuf[LEXER_ERRBUF_SIZE]);

void lexer_free_tokens(token_t *tokens, size_t count);

const char *token_type_name(token_type_t type);

#endif /* MYSH_LEXER_H */