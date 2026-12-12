// token.c — реализация списка токенов и их отладочной печати.

#include "token.h"

#include <stdlib.h>

static const char *const TOKEN_NAMES[] = {
    [TOK_WORD] = "WORD",       [TOK_PIPE] = "|",       [TOK_PIPE_AMP] = "|&",
    [TOK_AND_IF] = "&&",       [TOK_OR_IF] = "||",     [TOK_SEMI] = ";",
    [TOK_AMP] = "&",           [TOK_LPAREN] = "(",     [TOK_RPAREN] = ")",
    [TOK_LESS] = "<",          [TOK_GREAT] = ">",      [TOK_DGREAT] = ">>",
    [TOK_LESSGREAT] = "<>",    [TOK_AND_GREAT] = "&>", [TOK_AND_DGREAT] = "&>>",
    [TOK_NEWLINE] = "NEWLINE", [TOK_EOF] = "EOF",
};

static void dump_word(const word_t *word, FILE *out);

void token_list_push(token_list_t *list, token_type_t type, word_t word, size_t line)
{
    grow_array((void **)&list->items, list->count, &list->capacity, sizeof(token_t));
    list->items[list->count++] = (token_t){.type = type, .word = word, .line = line};
}

void token_list_free(token_list_t *list)
{
    for (size_t i = 0; i < list->count; i++) {
        word_free(&list->items[i].word);
    }
    free(list->items);
    *list = (token_list_t){0};
}

void token_list_dump(const token_list_t *list, FILE *out)
{
    for (size_t i = 0; i < list->count; i++) {
        const token_t *token = &list->items[i];

        if (token->type == TOK_WORD) {
            dump_word(&token->word, out);
        } else if (token->type == TOK_NEWLINE || token->type == TOK_EOF) {
            fprintf(out, "%s\n", token_type_name(token->type));
        } else {
            fprintf(out, "OP      %s\n", token_type_name(token->type));
        }
    }
}

const char *token_type_name(token_type_t type)
{
    return TOKEN_NAMES[type];
}

// WORD    [echo] plain   или с частями: WORD    [a b] plain+dquoted
static void dump_word(const word_t *word, FILE *out)
{
    static const char *const PART_NAMES[] = {
        [PART_PLAIN] = "plain",
        [PART_DQUOTED] = "dquoted",
        [PART_LITERAL] = "literal",
    };

    fputs("WORD    [", out);
    for (size_t i = 0; i < word->count; i++) {
        fputs(word->parts[i].text, out);
    }
    fputs("]", out);
    for (size_t i = 0; i < word->count; i++) {
        fprintf(out, "%c%s", i == 0 ? ' ' : '+', PART_NAMES[word->parts[i].kind]);
    }
    fputc('\n', out);
}