// main.c: разбор аргументов и главный цикл.
// Запуск:
//   mysh               интерактивно (если stdin это терминал)
//   mysh -c 'команда'  выполнить одну строку
//   mysh < файл        команды из stdin
//   --dump-tokens / --dump-ast  напечатать токены или дерево и выйти
// Цикл: прочитать строку, если команда не закончена, дочитать ещё (с "> "),
// потом лексер, парсер и исполнитель.

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "editor.h"
#include "executor.h"
#include "lexer.h"
#include "parser.h"
#include "signals.h"

enum {
    EXIT_SYNTAX_ERROR = 2,   // синтаксическая ошибка
    EXIT_INTERRUPTED = 130,  // Ctrl-C на вводе, 128 + SIGINT
};

static const char SECONDARY_PROMPT[] = "> ";
#define HISTORY_FILE_NAME ".mysh_history"

typedef enum {
    MODE_RUN,
    MODE_DUMP_TOKENS,
    MODE_DUMP_AST,
} run_mode_t;

typedef struct {
    run_mode_t mode;
    const char *command;  // строка после -c, иначе NULL
} options_t;

// Откуда читаем команды.
typedef struct {
    exec_state_t *state;
    const char *command;  // для -c: строка отдаётся один раз
    bool command_done;
} input_t;

typedef enum {
    READ_LINE,       // есть строка
    READ_EOF,        // ввод кончился
    READ_INTERRUPT,  // Ctrl-C, команду выбрасываем
} read_status_t;

static bool parse_options(int argc, char **argv, options_t *options);
static int run_dump(const options_t *options);
static int run_shell(const options_t *options);
static bool run_one_command(input_t *input, exec_state_t *state);
static bool handle_eof(exec_state_t *state, bool in_command);
static read_status_t read_line(input_t *input, bool continuation, char **line);
static read_status_t read_interactive(input_t *input, bool continuation, char **line);
static char *read_fd_line(int fd);
static char *make_prompt(void);
static void open_history(exec_state_t *state);
static char *read_all_input(const options_t *options);

int main(int argc, char **argv)
{
    options_t options;
    if (!parse_options(argc, argv, &options)) {
        fprintf(stderr, "mysh: usage: mysh [--dump-tokens | --dump-ast] [-c command]\n");
        return EXIT_SYNTAX_ERROR;
    }
    if (options.mode != MODE_RUN) {
        return run_dump(&options);
    }
    return run_shell(&options);
}

static int run_shell(const options_t *options)
{
    exec_state_t state = {0};
    bool interactive = options->command == NULL && isatty(STDIN_FILENO);

    if (!executor_init(&state, interactive)) {
        executor_state_free(&state);
        return EXIT_FAILURE;
    }

    if (interactive) {
        open_history(&state);
    }

    input_t input = {.state = &state, .command = options->command};
    while (run_one_command(&input, &state) && !state.exit_requested) {
    }

    if (interactive) {
        jobs_hangup(&state.jobs);
        terminal_restore(&state.terminal);
    }
    int status = state.last_status;
    history_close(state.history);
    executor_state_free(&state);
    return status;
}

// Прочитать одну команду (может занять несколько строк) и выполнить.
// false, когда пора выходить.
static bool run_one_command(input_t *input, exec_state_t *state)
{
    strbuf_t text = {0};
    bool continuation = false;

    for (;;) {
        char *line;
        read_status_t status = read_line(input, continuation, &line);

        if (status == READ_INTERRUPT) {
            state->last_status = EXIT_INTERRUPTED;
            strbuf_free(&text);
            return true;
        }
        if (status == READ_EOF) {
            strbuf_free(&text);
            return handle_eof(state, continuation);
        }
        // разбираем вместе с '\n', иначе парсер не отличит "> f" от "echo a |"
        strbuf_append(&text, line);
        strbuf_push(&text, '\n');
        free(line);
        char *source = strbuf_take(&text);
        strbuf_append(&text, source);  // оставляем, вдруг придётся дочитывать

        token_list_t tokens;
        char errbuf[PARSER_ERRBUF_SIZE];
        ast_node_t *tree = NULL;
        parse_status_t parsed = PARSE_INCOMPLETE;
        if (lexer_tokenize(source, &tokens, errbuf) == LEX_OK) {
            parsed = parser_parse(&tokens, &tree, errbuf);
            token_list_free(&tokens);
        }
        free(source);

        if (parsed == PARSE_INCOMPLETE && input->command == NULL) {
            continuation = true;  // команда не закончена, читаем дальше
            continue;
        }
        strbuf_free(&text);

        if (parsed != PARSE_OK) {
            fprintf(stderr, "%s\n", errbuf);
            state->last_status = EXIT_SYNTAX_ERROR;
            return state->interactive;  // из скрипта при ошибке выходим
        }
        executor_run(tree, state);
        ast_free(tree);
        return true;
    }
}

// Конец ввода посреди команды это синтаксическая ошибка. Ctrl-D при
// остановленных заданиях сначала только предупреждает, как и exit.
static bool handle_eof(exec_state_t *state, bool in_command)
{
    if (in_command) {
        fprintf(stderr, "mysh: syntax error: unexpected end of file\n");
        state->last_status = EXIT_SYNTAX_ERROR;
        return false;
    }
    if (state->interactive && jobs_has_stopped(&state->jobs) && !state->exit_warned) {
        fprintf(stderr, "mysh: there are stopped jobs\n");
        state->exit_warned = true;
        return true;
    }
    if (state->interactive) {
        fprintf(stderr, "exit\n");
    }
    return false;
}

static read_status_t read_line(input_t *input, bool continuation, char **line)
{
    if (input->command != NULL) {
        if (input->command_done) {
            return READ_EOF;
        }
        input->command_done = true;
        *line = xstrdup(input->command);
        return READ_LINE;
    }
    if (input->state->interactive) {
        return read_interactive(input, continuation, line);
    }
    jobs_update(&input->state->jobs);
    *line = read_fd_line(STDIN_FILENO);
    return (*line != NULL) ? READ_LINE : READ_EOF;
}

// Перед приглашением печатаем, что случилось с фоновыми заданиями.
static read_status_t read_interactive(input_t *input, bool continuation, char **line)
{
    exec_state_t *state = input->state;

    if (signals_take_sigchld() || !continuation) {
        jobs_update(&state->jobs);
        jobs_report(&state->jobs, stderr);
    }

    char *prompt = continuation ? xstrdup(SECONDARY_PROMPT) : make_prompt();
    edit_status_t status = editor_read_line(&state->terminal, state->history, prompt, line);
    free(prompt);

    switch (status) {
        case EDIT_OK:
            history_add(state->history, *line);
            return READ_LINE;
        case EDIT_INTERRUPT:
            return READ_INTERRUPT;
        case EDIT_EOF:
            break;
    }
    return READ_EOF;
}

// Прочитать строку из fd (без '\n'), NULL в конце ввода. Читаем по байту,
// чтобы не забрать лишнее: следующие строки скрипта может читать запущенная
// команда, например cat.
static char *read_fd_line(int fd)
{
    strbuf_t text = {0};
    bool any = false;

    for (;;) {
        char c;
        ssize_t got = read(fd, &c, 1);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got < 0) {
            fprintf(stderr, "mysh: read: %s\n", strerror(errno));
        }
        if (got <= 0) {
            break;
        }
        any = true;
        if (c == '\n') {
            break;
        }
        strbuf_push(&text, c);
    }
    if (!any) {
        strbuf_free(&text);
        return NULL;
    }
    return strbuf_take(&text);
}

// Приглашение вида "/home/user$ ".
// без HOME история только в памяти
static void open_history(exec_state_t *state)
{
    const char *home = vars_get(&state->vars, "HOME");
    if (home == NULL || home[0] == '\0') {
        state->history = history_open(NULL);
        return;
    }
    strbuf_t path = {0};
    strbuf_append(&path, home);
    strbuf_append(&path, "/" HISTORY_FILE_NAME);
    char *file = strbuf_take(&path);
    state->history = history_open(file);
    free(file);
}

static char *make_prompt(void)
{
    char cwd[PATH_MAX];
    strbuf_t prompt = {0};

    strbuf_append(&prompt, getcwd(cwd, sizeof cwd) != NULL ? cwd : "mysh");
    strbuf_append(&prompt, "$ ");
    return strbuf_take(&prompt);
}

static bool parse_options(int argc, char **argv, options_t *options)
{
    *options = (options_t){.mode = MODE_RUN};

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump-tokens") == 0) {
            options->mode = MODE_DUMP_TOKENS;
        } else if (strcmp(argv[i], "--dump-ast") == 0) {
            options->mode = MODE_DUMP_AST;
        } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            options->command = argv[++i];
        } else {
            return false;
        }
    }
    return true;
}

// --dump-tokens и --dump-ast: разобрать весь ввод и напечатать.
static int run_dump(const options_t *options)
{
    char *source = read_all_input(options);
    token_list_t tokens;
    char errbuf[PARSER_ERRBUF_SIZE];
    int status = EXIT_SUCCESS;

    if (lexer_tokenize(source, &tokens, errbuf) != LEX_OK) {
        fprintf(stderr, "%s\n", errbuf);
        free(source);
        return EXIT_SYNTAX_ERROR;
    }

    if (options->mode == MODE_DUMP_TOKENS) {
        token_list_dump(&tokens, stdout);
    } else {
        ast_node_t *tree = NULL;
        if (parser_parse(&tokens, &tree, errbuf) != PARSE_OK) {
            fprintf(stderr, "%s\n", errbuf);
            status = EXIT_SYNTAX_ERROR;
        } else if (tree != NULL) {
            ast_dump(tree, stdout);
        }
        ast_free(tree);
    }
    token_list_free(&tokens);
    free(source);
    return status;
}

static char *read_all_input(const options_t *options)
{
    if (options->command != NULL) {
        return xstrdup(options->command);
    }

    strbuf_t text = {0};
    for (char *line = read_fd_line(STDIN_FILENO); line != NULL; line = read_fd_line(STDIN_FILENO)) {
        strbuf_append(&text, line);
        strbuf_push(&text, '\n');
        free(line);
    }
    return strbuf_take(&text);
}