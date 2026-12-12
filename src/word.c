// word.c — реализация слова со сведениями о кавычках (см. word.h).

#include "word.h"

#include <stdlib.h>
#include <string.h>

static void append_part(word_t *word, part_kind_t kind);
static void format_part(const word_part_t *part, strbuf_t *out);
static void format_literal(const char *text, strbuf_t *out);

void word_begin_part(word_t *word, part_kind_t kind)
{
    if (word->count == 0 || word->parts[word->count - 1].kind != kind) {
        append_part(word, kind);
    }
}

// Часть — обычная malloc-строка; символ дописывается через realloc
// (слова короткие, это не критично).
void word_push(word_t *word, part_kind_t kind, char c)
{
    word_begin_part(word, kind);

    word_part_t *part = &word->parts[word->count - 1];
    size_t len = strlen(part->text);
    part->text = xrealloc(part->text, len + 2);
    part->text[len] = c;
    part->text[len + 1] = '\0';
}

void word_free(word_t *word)
{
    for (size_t i = 0; i < word->count; i++) {
        free(word->parts[i].text);
    }
    free(word->parts);
    *word = (word_t){0};
}

word_t word_copy(const word_t *word)
{
    word_t copy = {0};
    for (size_t i = 0; i < word->count; i++) {
        append_part(&copy, word->parts[i].kind);
        free(copy.parts[i].text);
        copy.parts[i].text = xstrdup(word->parts[i].text);
    }
    return copy;
}

void word_format(const word_t *word, strbuf_t *out)
{
    for (size_t i = 0; i < word->count; i++) {
        format_part(&word->parts[i], out);
    }
}

static void append_part(word_t *word, part_kind_t kind)
{
    grow_array((void **)&word->parts, word->count, &word->cap, sizeof(word_part_t));
    word->parts[word->count].kind = kind;
    word->parts[word->count].text = xstrdup("");
    word->count++;
}

static void format_part(const word_part_t *part, strbuf_t *out)
{
    switch (part->kind) {
        case PART_PLAIN:
            strbuf_append(out, part->text);
            break;
        case PART_DQUOTED:
            strbuf_push(out, '"');
            for (const char *p = part->text; *p != '\0'; p++) {
                if (*p == '"' || *p == '\\') {
                    strbuf_push(out, '\\');
                }
                strbuf_push(out, *p);
            }
            strbuf_push(out, '"');
            break;
        case PART_LITERAL:
            format_literal(part->text, out);
            break;
    }
}

// '...' не может содержать ', поэтому ' записывается как \'.
static void format_literal(const char *text, strbuf_t *out)
{
    bool open = false;

    for (const char *p = text; *p != '\0'; p++) {
        if (*p == '\'') {
            if (open) {
                strbuf_push(out, '\'');
                open = false;
            }
            strbuf_append(out, "\\'");
            continue;
        }
        if (!open) {
            strbuf_push(out, '\'');
            open = true;
        }
        strbuf_push(out, *p);
    }
    if (open || *text == '\0') {
        strbuf_push(out, '\'');
        if (*text == '\0') {
            strbuf_push(out, '\'');
        }
    }
}