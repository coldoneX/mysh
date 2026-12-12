// lexer.c — реализация лексического анализатора mysh.
//
// Разбор идёт по всему буферу сразу (а не по строке): '\' + перевод строки
// и многострочные кавычки просто оказываются внутри одного буфера, который
// драйвер дополняет новой строкой при LEX_NEED_MORE.

#include "lexer.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    const char *input;
    size_t pos;
    size_t line;  // номер текущей строки, с 1
} scanner_t;

typedef struct {
    token_type_t type;
    const char *text;
} operator_t;

// Длинные операторы раньше коротких: правило максимального совпадения.
static const operator_t OPERATORS[] = {
    {TOK_AND_DGREAT, "&>>"}, {TOK_AND_IF, "&&"}, {TOK_AND_GREAT, "&>"}, {TOK_OR_IF, "||"},
    {TOK_PIPE_AMP, "|&"},    {TOK_DGREAT, ">>"}, {TOK_LESSGREAT, "<>"}, {TOK_AMP, "&"},
    {TOK_PIPE, "|"},         {TOK_SEMI, ";"},    {TOK_LPAREN, "("},     {TOK_RPAREN, ")"},
    {TOK_GREAT, ">"},        {TOK_LESS, "<"},
};

enum { OPERATOR_COUNT = sizeof OPERATORS / sizeof OPERATORS[0] };

static bool scan_token(scanner_t *s, token_list_t *tokens);
static bool scan_operator(scanner_t *s, token_list_t *tokens);
static bool scan_word(scanner_t *s, word_t *word);
static bool scan_single_quoted(scanner_t *s, word_t *word);
static bool scan_double_quoted(scanner_t *s, word_t *word);
static bool scan_backslash(scanner_t *s, word_t *word);

static bool skip_blanks(scanner_t *s);
static bool is_metachar(char c);
static char peek(const scanner_t *s, size_t offset);
static void advance(scanner_t *s, size_t count);

lex_status_t lexer_tokenize(const char *input, token_list_t *out, char errbuf[LEXER_ERRBUF_SIZE])
{
    scanner_t scanner = {.input = input, .pos = 0, .line = 1};
    token_list_t tokens = {0};

    *out = (token_list_t){0};

    for (;;) {
        bool complete = skip_blanks(&scanner);

        if (complete && peek(&scanner, 0) == '\0') {
            token_list_push(&tokens, TOK_EOF, (word_t){0}, scanner.line);
            break;
        }
        if (!complete || !scan_token(&scanner, &tokens)) {
            token_list_free(&tokens);
            snprintf(errbuf, LEXER_ERRBUF_SIZE,
                     "mysh: синтаксическая ошибка: неожиданный конец ввода");
            return LEX_NEED_MORE;
        }
    }

    *out = tokens;
    return LEX_OK;
}

// Один токен: перевод строки, комментарий, оператор или слово.
// false — ввод оборвался посреди слова.
static bool scan_token(scanner_t *s, token_list_t *tokens)
{
    char c = peek(s, 0);

    if (c == '\n') {
        token_list_push(tokens, TOK_NEWLINE, (word_t){0}, s->line);
        advance(s, 1);
        return true;
    }
    if (c == '#') {
        // пробелы уже пропущены, значит '#' стоит в начале слова
        while (peek(s, 0) != '\0' && peek(s, 0) != '\n') {
            advance(s, 1);
        }
        return true;
    }
    if (scan_operator(s, tokens)) {
        return true;
    }

    size_t line = s->line;
    word_t word = {0};
    if (!scan_word(s, &word)) {
        word_free(&word);
        return false;
    }
    // слово могло состоять из одного продолжения строки: "\<перевод строки>"
    if (word.count == 0) {
        return true;
    }
    token_list_push(tokens, TOK_WORD, word, line);
    return true;
}

static bool scan_operator(scanner_t *s, token_list_t *tokens)
{
    for (size_t i = 0; i < OPERATOR_COUNT; i++) {
        size_t len = strlen(OPERATORS[i].text);

        if (strncmp(s->input + s->pos, OPERATORS[i].text, len) == 0) {
            token_list_push(tokens, OPERATORS[i].type, (word_t){0}, s->line);
            advance(s, len);
            return true;
        }
    }
    return false;
}

// Слово продолжается до метасимвола вне кавычек; a"b c"d — одно слово.
static bool scan_word(scanner_t *s, word_t *word)
{
    for (;;) {
        char c = peek(s, 0);
        bool ok = true;

        if (c == '\0' || is_metachar(c)) {
            return true;
        }
        if (c == '\'') {
            ok = scan_single_quoted(s, word);
        } else if (c == '"') {
            ok = scan_double_quoted(s, word);
        } else if (c == '\\') {
            ok = scan_backslash(s, word);
        } else {
            word_push(word, PART_PLAIN, c);
            advance(s, 1);
        }
        if (!ok) {
            return false;
        }
    }
}

// '...' — все символы буквальны, включая '\' и перевод строки.
static bool scan_single_quoted(scanner_t *s, word_t *word)
{
    advance(s, 1);
    word_begin_part(word, PART_LITERAL);

    for (char c = peek(s, 0); c != '\''; c = peek(s, 0)) {
        if (c == '\0') {
            return false;
        }
        word_push(word, PART_LITERAL, c);
        advance(s, 1);
    }
    advance(s, 1);
    return true;
}

// "..." — '\' экранирует только ", '\' и перевод строки (склейка),
// перед другим символом остаётся обычным: "a\tb" даёт a\tb.
static bool scan_double_quoted(scanner_t *s, word_t *word)
{
    advance(s, 1);
    word_begin_part(word, PART_DQUOTED);

    for (char c = peek(s, 0); c != '"'; c = peek(s, 0)) {
        char next = peek(s, 1);

        if (c == '\0') {
            return false;
        }
        if (c == '\\' && next == '\n') {
            advance(s, 2);
        } else if (c == '\\' && (next == '"' || next == '\\')) {
            word_push(word, PART_DQUOTED, next);
            advance(s, 2);
        } else {
            word_push(word, PART_DQUOTED, c);
            advance(s, 1);
        }
    }
    advance(s, 1);
    return true;
}

// '\' вне кавычек делает следующий символ буквальным; '\' + перевод
// строки — продолжение команды, в слово ничего не попадает.
static bool scan_backslash(scanner_t *s, word_t *word)
{
    char next = peek(s, 1);

    if (next == '\0') {
        return false;
    }
    if (next != '\n') {
        word_push(word, PART_LITERAL, next);
    }
    advance(s, 2);
    // ввод оборвался сразу после продолжения строки: ждём следующую
    return next != '\n' || peek(s, 0) != '\0';
}

// Пробелы, табуляции и продолжения строк между токенами. false —
// ввод оборвался сразу после продолжения строки.
static bool skip_blanks(scanner_t *s)
{
    for (;;) {
        char c = peek(s, 0);

        if (c == ' ' || c == '\t') {
            advance(s, 1);
        } else if (c == '\\' && peek(s, 1) == '\n') {
            advance(s, 2);
            if (peek(s, 0) == '\0') {
                return false;
            }
        } else {
            return true;
        }
    }
}

static bool is_metachar(char c)
{
    return c != '\0' && strchr(" \t\n|&;()<>", c) != NULL;
}

// За концом ввода возвращает '\0'.
static char peek(const scanner_t *s, size_t offset)
{
    for (size_t i = 0; i < offset; i++) {
        if (s->input[s->pos + i] == '\0') {
            return '\0';
        }
    }
    return s->input[s->pos + offset];
}

static void advance(scanner_t *s, size_t count)
{
    for (size_t i = 0; i < count && s->input[s->pos] != '\0'; i++) {
        if (s->input[s->pos] == '\n') {
            s->line++;
        }
        s->pos++;
    }
}