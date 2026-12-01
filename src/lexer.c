/*
 * lexer.c — лексический анализатор mysh.
 *
 * Разбирает весь буфер целиком. При LEX_NEED_MORE драйвер дописывает ввод
 * и вызывает разбор заново с начала.
 */

#include "lexer.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    STRBUF_INITIAL_CAP = 16, /* хватает на типичное слово */
    TOKVEC_INITIAL_CAP = 8   /* хватает на короткую команду */
};

/* realloc, который при нехватке памяти завершает программу */
static void *xrealloc(void *p, size_t n)
{
    void *r = realloc(p, n);
    if (r == NULL) {
        fprintf(stderr, LEXER_ERR_PREFIX "не удалось выделить память\n");
        exit(1);
    }
    return r;
}

/* буфер символов (текст слова) */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} strbuf_t;

static void strbuf_init(strbuf_t *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void strbuf_push(strbuf_t *b, char c)
{
    if (b->len + 1 > b->cap) {
        b->cap = b->cap == 0 ? STRBUF_INITIAL_CAP : b->cap * 2;
        b->data = xrealloc(b->data, b->cap);
    }
    b->data[b->len++] = c;
}

/* Отдаёт содержимое как C-строку, владение переходит вызывающему; буфер пуст */
static char *strbuf_take(strbuf_t *b)
{
    strbuf_push(b, '\0');
    char *result = b->data;
    strbuf_init(b);
    return result;
}

static void strbuf_free(strbuf_t *b)
{
    free(b->data);
    strbuf_init(b);
}

/* массив токенов */

typedef struct {
    token_t *data;
    size_t len;
    size_t cap;
} tokvec_t;

static void tokvec_push(tokvec_t *v, token_type_t type, char *text, size_t line)
{
    if (v->len + 1 > v->cap) {
        v->cap = v->cap == 0 ? TOKVEC_INITIAL_CAP : v->cap * 2;
        v->data = xrealloc(v->data, v->cap * sizeof(token_t));
    }
    v->data[v->len++] = (token_t){ .type = type, .text = text, .line = line };
}

static bool is_metachar(char c)
{
    return c == ' '  || c == '\t' || c == '\n' ||
           c == '|'  || c == '&'  || c == ';'  ||
           c == '('  || c == ')'  ||
           c == '<'  || c == '>';
}

/* сканер: позиция на входной строке */

typedef struct {
    const char *input;
    size_t pos;
    size_t len;
    size_t line;
    char errbuf[LEXER_ERRBUF_SIZE];
} scanner_t;

static bool at_end(const scanner_t *s)
{
    return s->pos >= s->len;
}

static char peek(const scanner_t *s)
{
    return at_end(s) ? '\0' : s->input[s->pos];
}

static char peek_at(const scanner_t *s, size_t offset)
{
    size_t idx = s->pos + offset;
    return idx >= s->len ? '\0' : s->input[idx];
}

static void advance(scanner_t *s)
{
    if (!at_end(s)) {
        if (s->input[s->pos] == '\n') {
            s->line++;
        }
        s->pos++;
    }
}

static void set_error(scanner_t *s, const char *msg)
{
    snprintf(s->errbuf, LEXER_ERRBUF_SIZE, LEXER_ERR_PREFIX "%s", msg);
}

/*
 * Сканирует одно слово. Текущий символ — не пробел, не '\n' и не оператор
 * (их разбирает lexer_tokenize), поэтому цикл всегда продвигается вперёд.
 * Возвращает false, если ввод оборвался внутри слова (нужно дописать).
 */
static bool scan_word(scanner_t *s, strbuf_t *out, bool *quoted)
{
    while (!at_end(s)) {
        char c = peek(s);

        if (c == '\'') {
            /* '...': всё буквально, включая '\' */
            *quoted = true;
            advance(s);
            while (peek(s) != '\'') {
                if (at_end(s)) {
                    set_error(s, "синтаксическая ошибка: незакрытая одинарная кавычка");
                    return false;
                }
                strbuf_push(out, peek(s));
                advance(s);
            }
            advance(s);
        } else if (c == '"') {
            *quoted = true;
            advance(s);
            while (peek(s) != '"') {
                if (at_end(s)) {
                    set_error(s, "синтаксическая ошибка: незакрытая двойная кавычка");
                    return false;
                }
                char qc = peek(s);
                if (qc == '\\') {
                    char nc = peek_at(s, 1);
                    if (nc == '\n') { /* продолжение строки: в слово ничего не идёт */
                        advance(s);
                        advance(s);
                        continue;
                    }
                    if (nc == '"' || nc == '\\') {
                        advance(s); /* '\' пропускаем, в слово пойдёт nc */
                        qc = nc;
                    }
                }
                strbuf_push(out, qc);
                advance(s);
            }
            advance(s);
        } else if (c == '\\') {
            if (s->pos + 1 >= s->len) { /* '\' — последний символ буфера */
                set_error(s, "синтаксическая ошибка: ожидается продолжение команды");
                return false;
            }
            char nc = peek_at(s, 1);
            advance(s);
            if (nc == '\n') {
                advance(s);
                if (at_end(s)) { /* неизвестно, продолжится ли слово */
                    set_error(s, "синтаксическая ошибка: ожидается продолжение команды");
                    return false;
                }
            } else {
                *quoted = true;
                strbuf_push(out, nc);
                advance(s);
            }
        } else if (is_metachar(c)) {
            break;
        } else {
            strbuf_push(out, c);
            advance(s);
        }
    }

    return true;
}

static void skip_blanks(scanner_t *s)
{
    while (!at_end(s) && (peek(s) == ' ' || peek(s) == '\t')) {
        advance(s);
    }
}

/* Пропускает комментарий до конца строки; сам '\n' остаётся токеном. */
static void skip_comment(scanner_t *s)
{
    while (!at_end(s) && peek(s) != '\n') {
        advance(s);
    }
}

/* Оператор по правилу максимального совпадения (&& раньше &, >> раньше >). */
static bool scan_operator(scanner_t *s, token_type_t *type)
{
    char next = peek_at(s, 1);
    token_type_t t = TOK_EOF;
    size_t length = 1;

    switch (peek(s)) {
    case '&':
        if (next == '&') { t = TOK_AND_IF; length = 2; } else { t = TOK_AMP; }
        break;
    case '|':
        if (next == '|') { t = TOK_OR_IF; length = 2; } else { t = TOK_PIPE; }
        break;
    case '>':
        if (next == '>') { t = TOK_DGREAT; length = 2; } else { t = TOK_GREAT; }
        break;
    case '<':
        t = TOK_LESS;
        break;
    case ';':
        t = TOK_SEMI;
        break;
    case '(':
        t = TOK_LPAREN;
        break;
    case ')':
        t = TOK_RPAREN;
        break;
    default:
        return false;
    }

    for (size_t i = 0; i < length; i++) {
        advance(s);
    }
    *type = t;
    return true;
}

/* Слово из одних цифр (число перед < или > — номер дескриптора). */
static bool is_number(const char *w)
{
    if (*w == '\0') {
        return false;
    }
    for (; *w != '\0'; w++) {
        if (!isdigit((unsigned char)*w)) {
            return false;
        }
    }
    return true;
}

/* публичный интерфейс */

lex_status_t lexer_tokenize(const char *input,
                            token_t **out_tokens,
                            size_t *out_count,
                            char errbuf[LEXER_ERRBUF_SIZE])
{
    scanner_t s = {
        .input = input,
        .pos = 0,
        .len = strlen(input),
        .line = 1,
        .errbuf = {0},
    };

    tokvec_t tokens = { .data = NULL, .len = 0, .cap = 0 };
    strbuf_t word; /* общий буфер слова, после strbuf_take снова пуст */
    strbuf_init(&word);

    lex_status_t status = LEX_OK;

    while (status == LEX_OK) {
        skip_blanks(&s);

        if (at_end(&s)) {
            tokvec_push(&tokens, TOK_EOF, NULL, s.line);
            break;
        }

        char c = peek(&s);
        size_t tok_line = s.line;

        if (c == '\n') {
            advance(&s);
            tokvec_push(&tokens, TOK_NEWLINE, NULL, tok_line);
            continue;
        }

        /* Здесь начало нового токена, значит '#' — начало комментария
           (внутри слова '#' разбирает scan_word как обычный символ). */
        if (c == '#') {
            skip_comment(&s);
            continue;
        }

        token_type_t op;
        if (scan_operator(&s, &op)) {
            tokvec_push(&tokens, op, NULL, tok_line);
            continue;
        }

        bool quoted = false;
        if (!scan_word(&s, &word, &quoted)) {
            status = LEX_NEED_MORE;
            break;
        }

        if (word.len == 0 && !quoted) {
            continue; /* была только склейка строк */
        }

        char *text = strbuf_take(&word);
        char next = peek(&s);

        if (!quoted && (next == '<' || next == '>') && is_number(text)) {
            free(text);
            set_error(&s, "синтаксическая ошибка: перенаправление с номером "
                          "дескриптора не поддерживается");
            status = LEX_ERROR;
            break;
        }

        tokvec_push(&tokens, TOK_WORD, text, tok_line);
    }

    strbuf_free(&word);

    if (status == LEX_OK) {
        *out_tokens = tokens.data;
        *out_count = tokens.len;
        return LEX_OK;
    }

    lexer_free_tokens(tokens.data, tokens.len);
    if (errbuf != NULL) {
        snprintf(errbuf, LEXER_ERRBUF_SIZE, "%s", s.errbuf);
    }
    *out_tokens = NULL;
    *out_count = 0;
    return status;
}

void lexer_free_tokens(token_t *tokens, size_t count)
{
    if (tokens == NULL) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        free(tokens[i].text);
    }
    free(tokens);
}

const char *token_type_name(token_type_t type)
{
    switch (type) {
        case TOK_WORD:    return "WORD";
        case TOK_PIPE:    return "PIPE";
        case TOK_AND_IF:  return "AND_IF";
        case TOK_OR_IF:   return "OR_IF";
        case TOK_SEMI:    return "SEMI";
        case TOK_AMP:     return "AMP";
        case TOK_LPAREN:  return "LPAREN";
        case TOK_RPAREN:  return "RPAREN";
        case TOK_LESS:    return "LESS";
        case TOK_GREAT:   return "GREAT";
        case TOK_DGREAT:  return "DGREAT";
        case TOK_NEWLINE: return "NEWLINE";
        case TOK_EOF:     return "EOF";
    }
    return "?";
}