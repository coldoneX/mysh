// Слово разбирается посимвольно и собирается в поле (аргумент). Для каждого
// символа учитывается, был ли он в кавычках: от этого зависят разбиение
// по пробелам и шаблоны.

#include "expand.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pattern.h"

enum { STATUS_TEXT_SIZE = 16 };  // буфер под $?

typedef struct {
    strbuf_t text;
    strbuf_t pattern;  // текст для pattern.c, символы из кавычек экранированы
    bool started;      // поле есть, даже если пустое ("")
    bool has_glob;     // есть * ? или [ не в кавычках
} field_t;

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} fields_t;

typedef struct {
    field_t field;
    fields_t *fields;
    const exec_state_t *state;
} builder_t;

static void expand_one(const word_t *word, builder_t *b);
static void expand_text(const char *text, bool quoted, builder_t *b);
static size_t expand_dollar(const char *text, size_t pos, bool quoted, builder_t *b);
static void add_value(const char *value, bool quoted, builder_t *b);
static void add_char(builder_t *b, char c, bool quoted);
static void finish_field(builder_t *b);
static void push_field(fields_t *fields, char *text);

char **expand_words(const word_t *words, size_t count, const exec_state_t *state, size_t *argc)
{
    fields_t fields = {0};
    builder_t b = {.fields = &fields, .state = state};

    for (size_t i = 0; i < count; i++) {
        expand_one(&words[i], &b);
    }
    push_field(&fields, NULL);  // execvp нужен NULL в конце
    *argc = fields.count - 1;
    return fields.items;
}

char *expand_redirect_target(const word_t *word, const exec_state_t *state)
{
    size_t argc;
    char **argv = expand_words(word, 1, state, &argc);

    if (argc != 1) {
        strbuf_t original = {0};
        word_format(word, &original);
        char *text = strbuf_take(&original);
        fprintf(stderr, "mysh: %s: ambiguous redirect\n", text);
        free(text);
        expand_free(argv);
        return NULL;
    }

    char *target = argv[0];
    free(argv);
    return target;
}

void expand_free(char **argv)
{
    if (argv == NULL) {
        return;
    }
    for (size_t i = 0; argv[i] != NULL; i++) {
        free(argv[i]);
    }
    free(argv);
}

static void expand_one(const word_t *word, builder_t *b)
{
    for (size_t i = 0; i < word->count; i++) {
        const word_part_t *part = &word->parts[i];

        if (part->kind != PART_PLAIN) {
            b->field.started = true;
        }
        if (part->kind == PART_LITERAL) {
            for (const char *p = part->text; *p != '\0'; p++) {
                add_char(b, *p, true);  // без подстановок
            }
        } else {
            expand_text(part->text, part->kind == PART_DQUOTED, b);
        }
    }
    finish_field(b);
}

// часть без кавычек или в "...", тут может быть $
static void expand_text(const char *text, bool quoted, builder_t *b)
{
    size_t pos = 0;
    while (text[pos] != '\0') {
        if (text[pos] == '$') {
            pos = expand_dollar(text, pos, quoted, b);
        } else {
            add_char(b, text[pos], quoted);
            pos++;
        }
    }
}

// text[pos] это $. Если за ним не имя и не ?, то это просто символ $
static size_t expand_dollar(const char *text, size_t pos, bool quoted, builder_t *b)
{
    if (text[pos + 1] == '?') {
        char status[STATUS_TEXT_SIZE];
        snprintf(status, sizeof status, "%d", b->state->last_status);
        add_value(status, quoted, b);
        return pos + 2;
    }

    size_t end = pos + 1;
    if (isalpha((unsigned char)text[end]) || text[end] == '_') {
        while (isalnum((unsigned char)text[end]) || text[end] == '_') {
            end++;
        }
    }
    if (end == pos + 1) {
        add_char(b, '$', quoted);
        return pos + 1;
    }

    size_t name_len = end - pos - 1;
    char *name = xmalloc(name_len + 1);
    memcpy(name, text + pos + 1, name_len);
    name[name_len] = '\0';

    const char *value = vars_get(&b->state->vars, name);
    free(name);
    add_value((value != NULL) ? value : "", quoted, b);
    return end;
}

// вне кавычек значение делится по пробелам
static void add_value(const char *value, bool quoted, builder_t *b)
{
    for (const char *p = value; *p != '\0'; p++) {
        bool blank = (*p == ' ' || *p == '\t' || *p == '\n');
        if (!quoted && blank) {
            finish_field(b);
        } else {
            add_char(b, *p, quoted);
        }
    }
}

static void add_char(builder_t *b, char c, bool quoted)
{
    field_t *field = &b->field;

    // экранируем, чтобы pattern.c не принял это за шаблон
    if (quoted || c == '\\') {
        strbuf_push(&field->pattern, '\\');
    }
    strbuf_push(&field->pattern, c);
    strbuf_push(&field->text, c);
    field->started = true;
    if (!quoted && (c == '*' || c == '?' || c == '[')) {
        field->has_glob = true;
    }
}

// шаблон заменяется найденными файлами, если они есть
static void finish_field(builder_t *b)
{
    field_t *field = &b->field;

    if (field->started) {
        char **matches = NULL;
        size_t count = 0;
        if (field->has_glob) {
            char *pattern = strbuf_take(&field->pattern);
            pattern_expand(pattern, &matches, &count);
            free(pattern);
        }

        if (count > 0) {
            for (size_t i = 0; i < count; i++) {
                push_field(b->fields, matches[i]);
            }
            free(matches);  // строки перешли в список полей
        } else {
            push_field(b->fields, strbuf_take(&field->text));
            pattern_free(matches, count);
        }
    }
    strbuf_free(&field->text);
    strbuf_free(&field->pattern);
    *field = (field_t){0};
}

static void push_field(fields_t *fields, char *text)
{
    grow_array((void **)&fields->items, fields->count, &fields->cap, sizeof(char *));
    fields->items[fields->count++] = text;
}
