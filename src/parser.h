// parser.h: парсер, строит дерево команд из токенов (рекурсивный спуск).
//
// Грамматика:
//   input       = linebreak list?
//   list        = and-or ( separator linebreak and-or? )*
//   separator   = ";" | "&" | NEWLINE
//   and-or      = pipeline ( ( "&&" | "||" ) linebreak pipeline )*
//   pipeline    = command ( ( "|" | "|&" ) linebreak command )*
//   command     = simple | subshell
//   subshell    = "(" linebreak list ")" redirection*
//   simple      = redirection* WORD ( WORD | redirection )*
//               | redirection+          -- как в bash, можно просто "> file"
//   redirection = ( "<" | ">" | ">>" | "<>" | "&>" | "&>>" ) WORD
//   linebreak   = NEWLINE*
// Какое получается дерево:
//   a; b; c  ->  SEQ(a, SEQ(b, c))
//   a & b    ->  BACKGROUND(a, b),  a &  ->  BACKGROUND(a, NULL)
//   a;       ->  просто a
//   && и || группируются слева: a && b || c  ->  OR(AND(a, b), c)
//   Перенаправления оборачивают команду узлами AST_REDIR, левое снаружи.
// Слова копируются в дерево, сам список токенов не меняется.

#ifndef MYSH_PARSER_H
#define MYSH_PARSER_H

#include "ast.h"
#include "token.h"

enum { PARSER_ERRBUF_SIZE = 256 };

typedef enum {
    PARSE_OK,
    PARSE_INCOMPLETE,  // команда не дописана, нужна ещё строка
    PARSE_ERROR,       // синтаксическая ошибка, код 2
} parse_status_t;

// Разбирает токены до TOK_EOF. При PARSE_OK в *out корень дерева
// (NULL, если ввод пустой), освобождать через ast_free.
// При ошибке *out == NULL, а в errbuf сообщение (без '\n').
parse_status_t parser_parse(const token_list_t *tokens, ast_node_t **out,
                            char errbuf[PARSER_ERRBUF_SIZE]);

#endif  // MYSH_PARSER_H
