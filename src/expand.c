// expand.c: раскрытие слов в аргументы.
// Идём по символам слова и собираем текущее поле. Для каждого символа
// знаем, был ли он в кавычках: пробел из $x вне кавычек заканчивает поле,
// а в кавычках остаётся обычным символом.

#include "expand.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { STATUS_TEXT_SIZE = 16 };  // под код возврата в виде текста

// Поле, которое собирается сейчас.
typedef struct {
    strbuf_t text;
    bool started;  // поле есть, даже если пустое ("" или '')
} field_t;

// Готовые поля всех слов команды.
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
static void add_char(builder_t *b, char c);
static void finish_field(builder_t *b);
static void push_field(fields_t *fields, char *text);

char **expand_words(const word_t *words, size_t count, const exec_state_t *state, size_t *argc)
{
    fields_t fields = {0};
    builder_t b = {.fields = &fields, .state = state};

    for (size_t i = 0; i < count; i++) {
        expand_one(&words[i], &b);
    }
    push_field(&fields, NULL);  // NULL в конце для execvp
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
            b->field.started = true;  // кавычки дают поле, даже пустое
        }
        if (part->kind == PART_LITERAL) {
            for (const char *p = part->text; *p != '\0'; p++) {
                add_char(b, *p);  // в '...' и после \ ничего не подставляем
            }
        } else {
            expand_text(part->text, part->kind == PART_DQUOTED, b);
        }
    }
    finish_field(b);
}

// Часть без кавычек или в "...": обычные символы и $.
static void expand_text(const char *text, bool quoted, builder_t *b)
{
    size_t pos = 0;
    while (text[pos] != '\0') {
        if (text[pos] == '$') {
            pos = expand_dollar(text, pos, quoted, b);
        } else {
            add_char(b, text[pos]);
            pos++;
        }
    }
}

// text[pos] это '$'. Возвращает позицию после подстановки.
// Если после $ нет ни имени, ни '?', то $ обычный символ.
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
        add_char(b, '$');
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

// Значение подстановки. Вне кавычек пробелы делят его на поля.
static void add_value(const char *value, bool quoted, builder_t *b)
{
    for (const char *p = value; *p != '\0'; p++) {
        bool blank = (*p == ' ' || *p == '\t' || *p == '\n');
        if (!quoted && blank) {
            finish_field(b);
        } else {
            add_char(b, *p);
        }
    }
}

static void add_char(builder_t *b, char c)
{
    strbuf_push(&b->field.text, c);
    b->field.started = true;
}

// Поле готово: кладём в список. Пустое без кавычек не кладём.
static void finish_field(builder_t *b)
{
    if (b->field.started) {
        push_field(b->fields, strbuf_take(&b->field.text));
    }
    strbuf_free(&b->field.text);
    b->field = (field_t){0};
}

static void push_field(fields_t *fields, char *text)
{
    grow_array((void **)&fields->items, fields->count, &fields->cap, sizeof(char *));
    fields->items[fields->count++] = text;
}