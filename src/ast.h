// ast.h - дерево команд (AST) mysh: узлы, их создание, освобождение и печать.
// Слова и дочерние узлы, переданные в функции ниже, переходят во владение
// дерева.

#ifndef MYSH_AST_H
#define MYSH_AST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "word.h"

typedef enum {
    AST_SIMPLE,      // простая команда: слова
    AST_PIPELINE,    // a | b |& c
    AST_AND,         // a && b
    AST_OR,          // a || b
    AST_SEQ,         // a ; b
    AST_BACKGROUND,  // a & b: a в фоне, b — следующий элемент списка
    AST_SUBSHELL,    // ( список )
    AST_REDIR,       // одно перенаправление вокруг команды
} ast_kind_t;

typedef enum {
    REDIR_IN,          // <   файл на чтение stdin
    REDIR_OUT,         // >   создать или обрезать stdout
    REDIR_APPEND,      // >>  дописывать stdout
    REDIR_READ_WRITE,  // <>  чтение и запись без обрезки stdin
    REDIR_OUT_ERR,     // &>  как >, stdout и stderr
    REDIR_APPEND_ERR,  // &>> как >>, stdout и stderr
} redir_kind_t;

typedef struct ast_node ast_node_t;

// Какое поле union заполнено, определяет kind.
struct ast_node {
    ast_kind_t kind;
    union {
        struct {  // AST_SIMPLE
            word_t *words;
            size_t count;
        } simple;

        struct {  // AST_PIPELINE
            ast_node_t **commands;
            bool *with_stderr;  // with_stderr[i]: между i и i+1 стоит |&
            size_t count;
        } pipeline;

        struct {  // AST_AND, AST_OR, AST_SEQ, AST_BACKGROUND
            ast_node_t *left;
            ast_node_t *right;  // у SEQ и BACKGROUND может быть NULL ("a;", "a &")
        } binary;

        struct {  // AST_SUBSHELL, AST_REDIR
            ast_node_t *child;
            redir_kind_t redir_kind;  // только у AST_REDIR
            word_t target;            // имя файла, только у AST_REDIR
        } unary;
    };
};

ast_node_t *ast_simple_new(word_t *words, size_t count);

// with_stderr содержит count - 1 элементов.
ast_node_t *ast_pipeline_new(ast_node_t **commands, bool *with_stderr, size_t count);

// kind: AST_AND, AST_OR, AST_SEQ или AST_BACKGROUND.
ast_node_t *ast_binary_new(ast_kind_t kind, ast_node_t *left, ast_node_t *right);

ast_node_t *ast_subshell_new(ast_node_t *body);

// перенаправление оборачивает команду
ast_node_t *ast_redir_new(redir_kind_t kind, word_t target, ast_node_t *child);

// освобождает узел и всё его поддерево
void ast_free(ast_node_t *node);

// печать дерева с отступами для dump.
void ast_dump(const ast_node_t *node, FILE *out);

// текст команды для списка заданий (jobs, fg)
char *ast_to_string(const ast_node_t *node);

#endif  // MYSH_AST_H
