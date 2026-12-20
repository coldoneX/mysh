// parser.c: парсер. Грамматика описана в parser.h.
// На каждое правило грамматики своя функция parse_*. Она возвращает узел
// или NULL при ошибке, а саму ошибку записывает в p->status и p->errbuf.

#include "parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_NESTING = 512 };  // больше скобок не разбираем, чтобы рекурсия не переполнила стек

typedef struct {
    const token_list_t *tokens;
    size_t pos;    // текущий токен
    size_t depth;  // сколько скобок сейчас открыто
    parse_status_t status;
    char errbuf[PARSER_ERRBUF_SIZE];
} parser_t;

// Сюда складываются элементы списка, пока он разбирается.
typedef struct {
    ast_node_t **items;
    token_type_t *separators;  // разделитель после элемента, TOK_EOF если его нет
    size_t count;
    size_t cap;
    size_t sep_cap;
} list_buf_t;

static ast_node_t *parse_list(parser_t *p);
static ast_node_t *parse_and_or(parser_t *p);
static ast_node_t *parse_pipeline(parser_t *p);
static ast_node_t *parse_command(parser_t *p);
static ast_node_t *parse_subshell(parser_t *p);
static ast_node_t *parse_simple(parser_t *p);
static ast_node_t *parse_redirections(parser_t *p, ast_node_t *command);
static bool parse_redirection(parser_t *p, redir_kind_t *kind, word_t *target);

static ast_node_t *build_list(list_buf_t *list);
static void list_buf_push(list_buf_t *list, ast_node_t *item, token_type_t separator);
static bool is_separator(token_type_t type);
static bool is_list_end(const parser_t *p);
static bool is_redirection(token_type_t type, redir_kind_t *kind);

static const token_t *peek(const parser_t *p);
static void advance(parser_t *p);
static void skip_newlines(parser_t *p);
static void fail(parser_t *p);

parse_status_t parser_parse(const token_list_t *tokens, ast_node_t **out,
                            char errbuf[PARSER_ERRBUF_SIZE])
{
    parser_t parser = {.tokens = tokens, .status = PARSE_OK};
    parser_t *p = &parser;
    ast_node_t *root = NULL;

    skip_newlines(p);
    if (peek(p)->type != TOK_EOF) {
        root = parse_list(p);
        if (root != NULL && peek(p)->type != TOK_EOF) {
            fail(p);
        }
    }

    if (p->status != PARSE_OK) {
        ast_free(root);
        root = NULL;
        memcpy(errbuf, p->errbuf, PARSER_ERRBUF_SIZE);
    }
    *out = root;
    return p->status;
}

// Список заканчивается на EOF или ')', их обрабатывает вызывающая функция.
static ast_node_t *parse_list(parser_t *p)
{
    list_buf_t list = {0};

    for (;;) {
        ast_node_t *item = parse_and_or(p);
        if (item == NULL) {
            list_buf_push(&list, NULL, TOK_EOF);
            build_list(&list);  // освободить то, что уже разобрали
            return NULL;
        }

        token_type_t separator = peek(p)->type;
        if (!is_separator(separator)) {
            list_buf_push(&list, item, TOK_EOF);
            break;
        }
        advance(p);
        skip_newlines(p);
        list_buf_push(&list, item, separator);

        if (is_list_end(p)) {
            break;
        }
    }
    return build_list(&list);
}

static ast_node_t *parse_and_or(parser_t *p)
{
    ast_node_t *left = parse_pipeline(p);

    while (left != NULL && (peek(p)->type == TOK_AND_IF || peek(p)->type == TOK_OR_IF)) {
        ast_kind_t kind = (peek(p)->type == TOK_AND_IF) ? AST_AND : AST_OR;
        advance(p);
        skip_newlines(p);

        ast_node_t *right = parse_pipeline(p);
        if (right == NULL) {
            ast_free(left);
            return NULL;
        }
        left = ast_binary_new(kind, left, right);
    }
    return left;
}

// Если команда одна, возвращается она сама, а не PIPELINE из одной команды.
static ast_node_t *parse_pipeline(parser_t *p)
{
    ast_node_t **commands = NULL;
    bool *with_stderr = NULL;
    size_t count = 0;
    size_t cap = 0;
    size_t flags_cap = 0;

    for (;;) {
        ast_node_t *command = parse_command(p);
        if (command == NULL) {
            break;
        }
        grow_array((void **)&commands, count, &cap, sizeof(ast_node_t *));
        grow_array((void **)&with_stderr, count, &flags_cap, sizeof *with_stderr);
        commands[count] = command;
        with_stderr[count] = (peek(p)->type == TOK_PIPE_AMP);
        count++;

        if (peek(p)->type != TOK_PIPE && peek(p)->type != TOK_PIPE_AMP) {
            if (count == 1) {
                free(with_stderr);
                free(commands);
                return command;
            }
            return ast_pipeline_new(commands, with_stderr, count);
        }
        advance(p);
        skip_newlines(p);
    }

    for (size_t i = 0; i < count; i++) {
        ast_free(commands[i]);
    }
    free(commands);
    free(with_stderr);
    return NULL;
}

static ast_node_t *parse_command(parser_t *p)
{
    if (peek(p)->type == TOK_LPAREN) {
        return parse_subshell(p);
    }
    return parse_simple(p);
}

// ( список ) и перенаправления после скобки.
static ast_node_t *parse_subshell(parser_t *p)
{
    if (p->depth >= MAX_NESTING) {
        snprintf(p->errbuf, PARSER_ERRBUF_SIZE, "mysh: syntax error: nesting too deep");
        p->status = PARSE_ERROR;
        return NULL;
    }
    p->depth++;
    advance(p);  // '('
    skip_newlines(p);

    ast_node_t *body = NULL;
    if (peek(p)->type == TOK_RPAREN) {
        fail(p);  // () без команд нельзя
    } else {
        body = parse_list(p);
    }
    p->depth--;
    if (body == NULL) {
        return NULL;
    }

    if (peek(p)->type != TOK_RPAREN) {
        fail(p);
        ast_free(body);
        return NULL;
    }
    advance(p);
    return parse_redirections(p, ast_subshell_new(body));
}

static ast_node_t *parse_simple(parser_t *p)
{
    word_t *words = NULL;
    size_t count = 0;
    size_t cap = 0;
    ast_node_t *node = ast_simple_new(NULL, 0);
    ast_node_t *redirs = NULL;  // цепочка REDIR, первое перенаправление снаружи
    ast_node_t **tail = &redirs;

    for (;;) {
        redir_kind_t kind;
        if (is_redirection(peek(p)->type, &kind)) {
            word_t target;
            if (!parse_redirection(p, &kind, &target)) {
                break;
            }
            *tail = ast_redir_new(kind, target, NULL);
            tail = &(*tail)->unary.child;
        } else if (peek(p)->type == TOK_WORD) {
            grow_array((void **)&words, count, &cap, sizeof *words);
            words[count++] = word_copy(&peek(p)->word);
            advance(p);
        } else {
            break;
        }
    }

    node->simple.words = words;
    node->simple.count = count;
    *tail = node;

    // нет ни слов, ни перенаправлений, значит команды нет вообще.
    // Одни перенаправления ("> file") разрешаем, как в bash
    if (p->status == PARSE_OK && count == 0 && redirs == node) {
        fail(p);
    }
    if (p->status != PARSE_OK) {
        ast_free(redirs);
        return NULL;
    }
    return redirs;
}

static ast_node_t *parse_redirections(parser_t *p, ast_node_t *command)
{
    ast_node_t *redirs = NULL;
    ast_node_t **tail = &redirs;
    redir_kind_t kind;

    while (is_redirection(peek(p)->type, &kind)) {
        word_t target;
        if (!parse_redirection(p, &kind, &target)) {
            *tail = command;
            ast_free(redirs);
            return NULL;
        }
        *tail = ast_redir_new(kind, target, NULL);
        tail = &(*tail)->unary.child;
    }
    *tail = command;
    return redirs;
}

// После оператора перенаправления обязательно идёт имя файла.
static bool parse_redirection(parser_t *p, redir_kind_t *kind, word_t *target)
{
    is_redirection(peek(p)->type, kind);
    advance(p);

    if (peek(p)->type != TOK_WORD) {
        fail(p);
        return false;
    }
    *target = word_copy(&peek(p)->word);
    advance(p);
    return true;
}

// Собирает дерево с конца: a; b; c -> SEQ(a, SEQ(b, c)).
// Если последний элемент NULL, была ошибка: всё освобождаем и вернём NULL.
static ast_node_t *build_list(list_buf_t *list)
{
    ast_node_t *rest = NULL;
    bool failed = list->count > 0 && list->items[list->count - 1] == NULL;

    for (size_t i = list->count; i-- > 0;) {
        ast_node_t *item = list->items[i];

        if (failed) {
            ast_free(item);
        } else if (list->separators[i] == TOK_AMP) {
            rest = ast_binary_new(AST_BACKGROUND, item, rest);
        } else if (rest != NULL) {
            rest = ast_binary_new(AST_SEQ, item, rest);
        } else {
            rest = item;
        }
    }
    free(list->items);
    free(list->separators);
    return failed ? NULL : rest;
}

static void list_buf_push(list_buf_t *list, ast_node_t *item, token_type_t separator)
{
    grow_array((void **)&list->items, list->count, &list->cap, sizeof(ast_node_t *));
    grow_array((void **)&list->separators, list->count, &list->sep_cap, sizeof *list->separators);
    list->items[list->count] = item;
    list->separators[list->count] = separator;
    list->count++;
}

static bool is_separator(token_type_t type)
{
    return type == TOK_SEMI || type == TOK_AMP || type == TOK_NEWLINE;
}

static bool is_list_end(const parser_t *p)
{
    token_type_t type = peek(p)->type;
    return type == TOK_EOF || type == TOK_RPAREN;
}

static bool is_redirection(token_type_t type, redir_kind_t *kind)
{
    switch (type) {
        case TOK_LESS:
            *kind = REDIR_IN;
            return true;
        case TOK_GREAT:
            *kind = REDIR_OUT;
            return true;
        case TOK_DGREAT:
            *kind = REDIR_APPEND;
            return true;
        case TOK_LESSGREAT:
            *kind = REDIR_READ_WRITE;
            return true;
        case TOK_AND_GREAT:
            *kind = REDIR_OUT_ERR;
            return true;
        case TOK_AND_DGREAT:
            *kind = REDIR_APPEND_ERR;
            return true;
        default:
            return false;
    }
}

// В конце списка всегда TOK_EOF, дальше него не сдвигаемся.
static const token_t *peek(const parser_t *p)
{
    return &p->tokens->items[p->pos];
}

static void advance(parser_t *p)
{
    if (peek(p)->type != TOK_EOF) {
        p->pos++;
    }
}

static void skip_newlines(parser_t *p)
{
    while (peek(p)->type == TOK_NEWLINE) {
        advance(p);
    }
}

// Ошибка на текущем токене. Если это EOF, команда просто не дописана
// и её можно продолжить на следующей строке.
static void fail(parser_t *p)
{
    const token_t *token = peek(p);

    if (p->status != PARSE_OK) {
        return;  // уже есть ошибка, оставляем первую
    }
    if (token->type == TOK_EOF) {
        p->status = PARSE_INCOMPLETE;
        snprintf(p->errbuf, PARSER_ERRBUF_SIZE, "mysh: syntax error: unexpected end of file");
        return;
    }

    const char *text = token_type_name(token->type);
    if (token->type == TOK_WORD) {
        text = token->word.count > 0 ? token->word.parts[0].text : "";
    } else if (token->type == TOK_NEWLINE) {
        text = "newline";
    }
    p->status = PARSE_ERROR;
    snprintf(p->errbuf, PARSER_ERRBUF_SIZE, "mysh: syntax error near unexpected token `%s'", text);
}
