// ast.c: создание, удаление и печать дерева команд.

#include "ast.h"

#include <stdlib.h>

enum { DUMP_INDENT_STEP = 2 };  // отступ на каждый уровень в --dump-ast

static const char *const KIND_NAMES[] = {
    [AST_SIMPLE] = "SIMPLE",     [AST_PIPELINE] = "PIPELINE",
    [AST_AND] = "AND",           [AST_OR] = "OR",
    [AST_SEQ] = "SEQ",           [AST_BACKGROUND] = "BACKGROUND",
    [AST_SUBSHELL] = "SUBSHELL", [AST_REDIR] = "REDIR",
};

static const char *const REDIR_SYMBOLS[] = {
    [REDIR_IN] = "<",          [REDIR_OUT] = ">",      [REDIR_APPEND] = ">>",
    [REDIR_READ_WRITE] = "<>", [REDIR_OUT_ERR] = "&>", [REDIR_APPEND_ERR] = "&>>",
};

// Как печатать операторы списка, по виду узла.
static const char *const BINARY_SYMBOLS[] = {
    [AST_AND] = " && ",
    [AST_OR] = " || ",
    [AST_SEQ] = "; ",
    [AST_BACKGROUND] = " & ",
};

static ast_node_t *node_alloc(ast_kind_t kind);
static void dump_node(const ast_node_t *node, FILE *out, int depth);
static void dump_words(const word_t *words, size_t count, FILE *out);
static void format_node(const ast_node_t *node, strbuf_t *text);
static void format_pipeline(const ast_node_t *node, strbuf_t *text);
static void format_binary(const ast_node_t *node, strbuf_t *text);
static void format_unary(const ast_node_t *node, strbuf_t *text);
static void format_redirected(const ast_node_t *node, strbuf_t *text);

ast_node_t *ast_simple_new(word_t *words, size_t count)
{
    ast_node_t *node = node_alloc(AST_SIMPLE);
    node->simple.words = words;
    node->simple.count = count;
    return node;
}

ast_node_t *ast_pipeline_new(ast_node_t **commands, bool *with_stderr, size_t count)
{
    ast_node_t *node = node_alloc(AST_PIPELINE);
    node->pipeline.commands = commands;
    node->pipeline.with_stderr = with_stderr;
    node->pipeline.count = count;
    return node;
}

ast_node_t *ast_binary_new(ast_kind_t kind, ast_node_t *left, ast_node_t *right)
{
    ast_node_t *node = node_alloc(kind);
    node->binary.left = left;
    node->binary.right = right;
    return node;
}

ast_node_t *ast_subshell_new(ast_node_t *body)
{
    ast_node_t *node = node_alloc(AST_SUBSHELL);
    node->unary.child = body;
    return node;
}

ast_node_t *ast_redir_new(redir_kind_t kind, word_t target, ast_node_t *child)
{
    ast_node_t *node = node_alloc(AST_REDIR);
    node->unary.child = child;
    node->unary.redir_kind = kind;
    node->unary.target = target;
    return node;
}

void ast_free(ast_node_t *node)
{
    if (node == NULL) {
        return;
    }

    switch (node->kind) {
        case AST_SIMPLE:
            for (size_t i = 0; i < node->simple.count; i++) {
                word_free(&node->simple.words[i]);
            }
            free(node->simple.words);
            break;
        case AST_PIPELINE:
            for (size_t i = 0; i < node->pipeline.count; i++) {
                ast_free(node->pipeline.commands[i]);
            }
            free(node->pipeline.commands);
            free(node->pipeline.with_stderr);
            break;
        case AST_AND:
        case AST_OR:
        case AST_SEQ:
        case AST_BACKGROUND:
            ast_free(node->binary.left);
            ast_free(node->binary.right);
            break;
        case AST_REDIR:
            word_free(&node->unary.target);
            ast_free(node->unary.child);
            break;
        case AST_SUBSHELL:
            ast_free(node->unary.child);
            break;
    }
    free(node);
}

void ast_dump(const ast_node_t *node, FILE *out)
{
    dump_node(node, out, 0);
}

char *ast_to_string(const ast_node_t *node)
{
    strbuf_t text = {0};
    format_node(node, &text);
    return strbuf_take(&text);
}

static ast_node_t *node_alloc(ast_kind_t kind)
{
    ast_node_t *node = xcalloc(1, sizeof *node);
    node->kind = kind;
    return node;
}

static void dump_node(const ast_node_t *node, FILE *out, int depth)
{
    fprintf(out, "%*s%s", depth * DUMP_INDENT_STEP, "", KIND_NAMES[node->kind]);

    switch (node->kind) {
        case AST_SIMPLE:
            dump_words(node->simple.words, node->simple.count, out);
            break;
        case AST_PIPELINE:
            fputc('\n', out);
            for (size_t i = 0; i < node->pipeline.count; i++) {
                dump_node(node->pipeline.commands[i], out, depth + 1);
                if (i + 1 < node->pipeline.count && node->pipeline.with_stderr[i]) {
                    fprintf(out, "%*s|&\n", (depth + 1) * DUMP_INDENT_STEP, "");
                }
            }
            break;
        case AST_AND:
        case AST_OR:
        case AST_SEQ:
        case AST_BACKGROUND:
            fputc('\n', out);
            dump_node(node->binary.left, out, depth + 1);
            if (node->binary.right != NULL) {
                dump_node(node->binary.right, out, depth + 1);
            }
            break;
        case AST_REDIR:
            fprintf(out, " %s", REDIR_SYMBOLS[node->unary.redir_kind]);
            dump_words(&node->unary.target, 1, out);
            dump_node(node->unary.child, out, depth + 1);
            break;
        case AST_SUBSHELL:
            fputc('\n', out);
            dump_node(node->unary.child, out, depth + 1);
            break;
    }
}

static void dump_words(const word_t *words, size_t count, FILE *out)
{
    strbuf_t text = {0};
    for (size_t i = 0; i < count; i++) {
        strbuf_push(&text, ' ');
        word_format(&words[i], &text);
    }
    char *line = strbuf_take(&text);
    fprintf(out, "%s\n", line);
    free(line);
}

static void format_node(const ast_node_t *node, strbuf_t *text)
{
    switch (node->kind) {
        case AST_SIMPLE:
            for (size_t i = 0; i < node->simple.count; i++) {
                if (i > 0) {
                    strbuf_push(text, ' ');
                }
                word_format(&node->simple.words[i], text);
            }
            break;
        case AST_PIPELINE:
            format_pipeline(node, text);
            break;
        case AST_AND:
        case AST_OR:
        case AST_SEQ:
        case AST_BACKGROUND:
            format_binary(node, text);
            break;
        default:
            format_unary(node, text);
            break;
    }
}

static void format_pipeline(const ast_node_t *node, strbuf_t *text)
{
    for (size_t i = 0; i < node->pipeline.count; i++) {
        if (i > 0) {
            strbuf_append(text, node->pipeline.with_stderr[i - 1] ? " |& " : " | ");
        }
        format_node(node->pipeline.commands[i], text);
    }
}

static void format_binary(const ast_node_t *node, strbuf_t *text)
{
    format_node(node->binary.left, text);
    if (node->binary.right == NULL) {
        strbuf_append(text, node->kind == AST_BACKGROUND ? " &" : ";");
        return;
    }
    strbuf_append(text, BINARY_SYMBOLS[node->kind]);
    format_node(node->binary.right, text);
}

static void format_unary(const ast_node_t *node, strbuf_t *text)
{
    switch (node->kind) {
        case AST_SUBSHELL:
            strbuf_push(text, '(');
            format_node(node->unary.child, text);
            strbuf_push(text, ')');
            break;
        default:  // AST_REDIR: команда, а после неё перенаправления
            format_redirected(node, text);
            break;
    }
}

static void format_redirected(const ast_node_t *node, strbuf_t *text)
{
    const ast_node_t *core = node;
    while (core->kind == AST_REDIR) {
        core = core->unary.child;
    }
    format_node(core, text);

    for (; node->kind == AST_REDIR; node = node->unary.child) {
        strbuf_push(text, ' ');
        strbuf_append(text, REDIR_SYMBOLS[node->unary.redir_kind]);
        strbuf_push(text, ' ');
        word_format(&node->unary.target, text);
    }
}
