// executor.c: исполнитель.
// Сначала обход дерева, потом команды, которые выполняются в самом shell
// (встроенные и exec), потом запуск процессов, в конце перенаправления
// и вывод ошибок.

#include "executor.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "builtins.h"
#include "expand.h"
#include "signals.h"

extern char **environ;  // окружение процесса, его читает execvp

enum {
    EXIT_CANNOT_EXEC = 126,  // команда есть, но запустить нельзя (нет прав, каталог)
    EXIT_NOT_FOUND = 127,    // команда не найдена
    NO_FD = -1,
    REDIR_FILE_MODE = 0666,  // права для нового файла, umask применится сам
    SAVED_FD_MIN = 10,       // копии stdin/out/err кладём на номера от 10, чтобы не мешали
    STD_FD_COUNT = 3,        // stdin, stdout, stderr
};

// Какие дескрипторы потомок должен поставить себе перед запуском команды.
typedef struct {
    int in;              // будет stdin
    int out;             // будет stdout
    int unused;          // ненужный потомку конец канала, его закрыть
    bool stderr_to_out;  // для |&: stderr туда же, куда stdout
} fd_plan_t;

#define NO_FDS ((fd_plan_t){NO_FD, NO_FD, NO_FD, false})

static void exec_node(const ast_node_t *node, exec_state_t *state);
static int run_command(const ast_node_t *node, exec_state_t *state);
static int run_simple(const ast_node_t *node, exec_state_t *state);
static int run_in_shell(const ast_node_t *node, char **argv, exec_state_t *state);
static int run_exec(const ast_node_t *node, char **argv, size_t argc, exec_state_t *state);
static int run_foreground(const ast_node_t *node, char **argv, exec_state_t *state);
static int run_background(const ast_node_t *node, exec_state_t *state);

static job_t *start_job(const ast_node_t *node, char **argv, exec_state_t *state, bool background,
                        bool *ok);
static bool spawn_pipeline(const ast_node_t *node, exec_state_t *state, job_t *job,
                           bool background);
static bool spawn_process(const ast_node_t *node, char **argv, exec_state_t *state, job_t *job,
                          fd_plan_t fds, bool background);
[[noreturn]] static void child_run(const ast_node_t *node, char **argv, const exec_state_t *state,
                                   fd_plan_t fds, pid_t pgid, bool background);
static int exec_simple_in_child(char **argv, exec_state_t *state);
[[noreturn]] static void run_in_subshell(const ast_node_t *body, exec_state_t *state);
static exec_state_t subprocess_state(const exec_state_t *state);
static void join_process_group(const exec_state_t *state, pid_t pgid, bool foreground);
static int exec_program(char **argv, const exec_state_t *state);

static const ast_node_t *command_core(const ast_node_t *node);
static bool apply_redirects(const ast_node_t *node, const exec_state_t *state);
static bool open_redirect(const ast_node_t *redir, const exec_state_t *state);
static bool save_std_fds(int saved[STD_FD_COUNT]);
static void restore_std_fds(int saved[STD_FD_COUNT]);
static bool move_fd(int from, int to);
static void close_fd(int fd);
static int flush_stdout(int status);

static void report_errno(const char *what);
static void report_exec_failure(const char *name, int err);
static bool is_directory(const char *path);

bool executor_init(exec_state_t *state, bool interactive)
{
    state->interactive = interactive;
    state->jobs.job_control = interactive;
    vars_import(&state->vars, environ);

    if (!interactive) {
        return true;
    }
    return terminal_acquire(&state->terminal);
}

void executor_run(const ast_node_t *root, exec_state_t *state)
{
    if (root == NULL) {
        return;
    }

    // предупреждение от exit действует только до следующей команды
    bool was_warned = state->exit_warned;

    jobs_update(&state->jobs);  // сначала собрать статусы процессов, которые уже
                                // закончились
    exec_node(root, state);

    if (was_warned && !state->exit_requested) {
        state->exit_warned = false;
    }
}

void executor_state_free(exec_state_t *state)
{
    jobs_free(&state->jobs);
    vars_free(&state->vars);
}

// После каждой команды проверяем exit_requested, чтобы в "a; exit; b"
// не выполнилось b. Справа у ; и & может ничего не быть ("a;", "a &").
static void exec_node(const ast_node_t *node, exec_state_t *state)
{
    switch (node->kind) {
        case AST_SIMPLE:
        case AST_SUBSHELL:
        case AST_REDIR:
            state->last_status = run_command(node, state);
            break;
        case AST_PIPELINE:
            state->last_status = run_foreground(node, NULL, state);
            break;
        case AST_BACKGROUND:
            state->last_status = run_background(node->binary.left, state);
            if (node->binary.right != NULL && !state->exit_requested) {
                exec_node(node->binary.right, state);
            }
            break;
        case AST_SEQ:
            exec_node(node->binary.left, state);
            if (node->binary.right != NULL && !state->exit_requested) {
                exec_node(node->binary.right, state);
            }
            break;
        case AST_AND:
        case AST_OR:
            exec_node(node->binary.left, state);
            if (!state->exit_requested && (state->last_status == 0) == (node->kind == AST_AND)) {
                exec_node(node->binary.right, state);
            }
            break;
    }
}

// Одна команда (не конвейер), может быть с перенаправлениями.
static int run_command(const ast_node_t *node, exec_state_t *state)
{
    if (command_core(node)->kind == AST_SIMPLE) {
        return run_simple(node, state);
    }
    return run_foreground(node, NULL,
                          state);  // подоболочка всегда в отдельном процессе
}

// Слова раскрываем здесь же, потому что по первому слову решаем,
// встроенная команда или нет.
static int run_simple(const ast_node_t *node, exec_state_t *state)
{
    const ast_node_t *core = command_core(node);
    size_t argc;
    char **argv = expand_words(core->simple.words, core->simple.count, state, &argc);
    int status;

    if (argc == 0) {
        status = run_in_shell(node, NULL, state);  // команда из одних перенаправлений
    } else if (strcmp(argv[0], "exec") == 0) {
        status = run_exec(node, argv, argc, state);
    } else if (builtin_exists(argv[0])) {
        status = run_in_shell(node, argv, state);
    } else {
        status = run_foreground(node, argv, state);
    }
    expand_free(argv);
    return status;
}

// Встроенная команда без конвейера выполняется прямо в shell. Поэтому
// stdin/out/err сохраняем перед перенаправлениями и потом возвращаем.
// argv == NULL, если команда состоит только из перенаправлений.
static int run_in_shell(const ast_node_t *node, char **argv, exec_state_t *state)
{
    int saved[STD_FD_COUNT];
    if (!save_std_fds(saved)) {
        return EXIT_FAILURE;
    }

    int status = EXIT_SUCCESS;

    if (!apply_redirects(node, state)) {
        status = EXIT_FAILURE;
    } else if (argv != NULL) {
        status = builtin_run(argv, state);
    }

    // сначала сбросить буфер, иначе вывод попадёт уже в старый stdout
    status = flush_stdout(status);
    restore_std_fds(saved);
    return status;
}

// exec без команды: перенаправления остаются у shell насовсем.
// exec с командой: shell заменяется программой. Если запустить не вышло,
// в неинтерактивном режиме shell завершается, в интерактивном работает дальше.
static int run_exec(const ast_node_t *node, char **argv, size_t argc, exec_state_t *state)
{
    if (!apply_redirects(node, state)) {
        state->exit_requested = !state->interactive;
        return EXIT_FAILURE;
    }
    if (argc == 1) {
        return EXIT_SUCCESS;
    }

    terminal_restore(&state->terminal);
    if (state->interactive) {
        signals_reset_child();  // программе нужны обычные обработчики сигналов
    }

    int status = exec_program(argv + 1, state);

    if (state->interactive) {
        signals_init_shell();
    }
    state->exit_requested = !state->interactive;
    return status;
}

// Запустить задание и ждать его. argv уже раскрыт для простой команды,
// иначе NULL и слова раскроет потомок.
static int run_foreground(const ast_node_t *node, char **argv, exec_state_t *state)
{
    bool ok;
    job_t *job = start_job(node, argv, state, false, &ok);
    if (job == NULL) {
        return EXIT_FAILURE;
    }

    int status = jobs_wait_foreground(&state->jobs, job, &state->terminal);
    return ok ? status : EXIT_FAILURE;
}

// a & : запускаем a как задание и не ждём, код 0.
static int run_background(const ast_node_t *node, exec_state_t *state)
{
    bool ok;
    job_t *job = start_job(node, NULL, state, true, &ok);
    if (job == NULL) {
        return EXIT_FAILURE;
    }

    pid_t last_pid = job->procs[job->proc_count - 1].pid;
    int id = jobs_insert(&state->jobs, job);

    if (state->interactive) {
        fprintf(stderr, "[%d] %d\n", id, (int)last_pid);
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

// Создаёт процессы задания: у конвейера по процессу на команду, у всего
// остального один процесс. *ok == false, если запустилось не всё.
// NULL, если не запустилось ничего.
static job_t *start_job(const ast_node_t *node, char **argv, exec_state_t *state, bool background,
                        bool *ok)
{
    // текст команды нужен для jobs, fg и сообщения Stopped
    char *text = (state->interactive || background) ? ast_to_string(node) : NULL;
    job_t *job = job_new(text, background);

    if (node->kind == AST_PIPELINE) {
        *ok = spawn_pipeline(node, state, job, background);
    } else {
        *ok = spawn_process(node, argv, state, job, NO_FDS, background);
    }

    if (job->proc_count == 0) {
        job_free(job);
        return NULL;
    }
    return job;
}

// Запускаем все команды конвейера сразу, соединяя их каналами.
static bool spawn_pipeline(const ast_node_t *node, exec_state_t *state, job_t *job, bool background)
{
    size_t count = node->pipeline.count;
    int prev_read = NO_FD;  // откуда читает следующая команда
    bool ok = true;

    for (size_t i = 0; i < count; i++) {
        bool last = (i + 1 == count);
        int pipe_fds[2] = {NO_FD, NO_FD};

        if (!last && pipe(pipe_fds) < 0) {
            report_errno("pipe");
            ok = false;
            break;
        }

        fd_plan_t plan = {
            .in = prev_read,
            .out = pipe_fds[1],
            .unused = pipe_fds[0],
            .stderr_to_out = !last && node->pipeline.with_stderr[i],
        };
        bool started =
            spawn_process(node->pipeline.commands[i], NULL, state, job, plan, background);

        // в shell эти концы закрываем, иначе следующая команда не дождётся EOF
        close_fd(prev_read);
        close_fd(pipe_fds[1]);
        prev_read = pipe_fds[0];

        if (!started) {
            ok = false;
            break;
        }
    }

    close_fd(prev_read);
    return ok;
}

// fork одного процесса. setpgid вызываем и тут, и в потомке: неизвестно,
// кто после fork успеет первым, а группа должна уже быть.
static bool spawn_process(const ast_node_t *node, char **argv, exec_state_t *state, job_t *job,
                          fd_plan_t fds, bool background)
{
    flush_all();  // иначе потомок напечатает недосброшенный буфер ещё раз

    pid_t pid = fork();
    if (pid < 0) {
        report_errno("fork");
        return false;
    }
    if (pid == 0) {
        child_run(node, argv, state, fds, job->pgid, background);
    }

    if (state->interactive) {
        pid_t pgid = (job->pgid != 0) ? job->pgid : pid;

        // EACCES бывает, если потомок уже сам вызвал setpgid и exec
        if (setpgid(pid, pgid) < 0 && getpgid(pid) != pgid) {
            report_errno("setpgid");
        }
        job->pgid = pgid;
    }

    job_add_process(job, pid);
    return true;
}

// Код потомка. Отсюда не возвращаемся: в конце всегда exec или _exit.
static void child_run(const ast_node_t *node, char **argv, const exec_state_t *state, fd_plan_t fds,
                      pid_t pgid, bool background)
{
    exec_state_t local = subprocess_state(state);

    if (state->interactive) {
        join_process_group(state, pgid, !background);
        signals_reset_child();
    }

    close_fd(fds.unused);
    if (!move_fd(fds.in, STDIN_FILENO) || !move_fd(fds.out, STDOUT_FILENO)) {
        _exit(EXIT_FAILURE);
    }

    // без управления заданиями фоновая команда читает из /dev/null, как в bash
    // (если только у неё нет канала на входе)
    if (background && !state->interactive && fds.in == NO_FD) {
        int null_fd = open("/dev/null", O_RDONLY);
        if (null_fd < 0 || !move_fd(null_fd, STDIN_FILENO)) {
            report_errno("/dev/null");
            _exit(EXIT_FAILURE);
        }
    }

    // сначала каналы, потом перенаправления команды, и только потом |&
    if (!apply_redirects(node, state)) {
        _exit(EXIT_FAILURE);
    }
    if (fds.stderr_to_out && dup2(STDOUT_FILENO, STDERR_FILENO) < 0) {
        report_errno("dup2");
        _exit(EXIT_FAILURE);
    }

    const ast_node_t *core = command_core(node);
    switch (core->kind) {
        case AST_SIMPLE: {
            // если shell не раскрыл слова, делаем это здесь
            char **own = NULL;
            if (argv == NULL) {
                size_t argc;
                own = expand_words(core->simple.words, core->simple.count, &local, &argc);
                argv = own;
            }
            int status = exec_simple_in_child(argv, &local);
            expand_free(own);
            _exit(status);
        }
        case AST_SUBSHELL:
            run_in_subshell(core->unary.child, &local);
        case AST_PIPELINE:
        case AST_AND:
        case AST_OR:
        case AST_SEQ:
        case AST_BACKGROUND:
        case AST_REDIR:
            // например "a && b &": потомок выполняет это как подоболочку
            run_in_subshell(core, &local);
    }
    _exit(EXIT_FAILURE);  // сюда не дойдём, но на всякий случай
}

// Возвращает код, только если это встроенная команда или exec не удался.
static int exec_simple_in_child(char **argv, exec_state_t *state)
{
    // exec в конвейере или в фоне: просто запускаем программу
    if (argv[0] != NULL && strcmp(argv[0], "exec") == 0) {
        argv++;
    }
    if (argv[0] == NULL) {
        return EXIT_SUCCESS;  // слов не осталось
    }
    if (builtin_exists(argv[0])) {
        // exit тут завершит только потомка
        return flush_stdout(builtin_run(argv, state));
    }
    return exec_program(argv, state);
}

// Подоболочка работает со своей копией состояния, поэтому cd и exit внутри
// неё на сам shell не влияют. Код выхода = код последней команды.
static void run_in_subshell(const ast_node_t *body, exec_state_t *state)
{
    exec_node(body, state);
    _exit(flush_stdout(state->last_status));
}

// Копия состояния для потомка: без терминала, без управления заданиями
// и без таблицы заданий родителя.
static exec_state_t subprocess_state(const exec_state_t *state)
{
    exec_state_t local = *state;

    local.exit_requested = false;
    local.exit_warned = false;
    local.interactive = false;
    local.terminal.enabled = false;
    local.jobs = (job_table_t){0};
    return local;
}

static void join_process_group(const exec_state_t *state, pid_t pgid, bool foreground)
{
    // pgid == 0 значит новая группа с номером этого процесса
    if (setpgid(0, pgid) < 0) {
        report_errno("setpgid");
    }
    if (foreground && tcsetpgrp(state->terminal.fd, getpgrp()) < 0) {
        report_errno("tcsetpgrp");
    }
}

// execvp ищет программу по PATH и передаёт ей environ. Поэтому перед ним
// подменяем environ на экспортируемые переменные (доп 1). На macOS нет
// execvpe, а так работает везде.
// Возвращается только при ошибке, с кодом 126 или 127.
static int exec_program(char **argv, const exec_state_t *state)
{
    if (argv[0] == NULL) {
        return EXIT_SUCCESS;
    }

    char **envp = vars_environ(&state->vars);
    char **saved = environ;

    flush_all();
    environ = envp;
    execvp(argv[0], argv);
    int err = errno;

    // exec не удался: возвращаем старое окружение (это важно для exec в shell)
    environ = saved;
    vars_environ_free(envp);

    report_exec_failure(argv[0], err);
    return (err == ENOENT) ? EXIT_NOT_FOUND : EXIT_CANNOT_EXEC;
}

// Пропустить узлы REDIR и дойти до самой команды.
static const ast_node_t *command_core(const ast_node_t *node)
{
    while (node->kind == AST_REDIR) {
        node = node->unary.child;
    }
    return node;
}

// Перенаправления по порядку слева направо (внешний узел первый).
// На первой ошибке останавливаемся, команда тогда не запускается.
static bool apply_redirects(const ast_node_t *node, const exec_state_t *state)
{
    for (; node->kind == AST_REDIR; node = node->unary.child) {
        if (!open_redirect(node, state)) {
            return false;
        }
    }
    return true;
}

static bool open_redirect(const ast_node_t *redir, const exec_state_t *state)
{
    int flags = O_RDONLY;
    int target_fd = STDIN_FILENO;

    switch (redir->unary.redir_kind) {
        case REDIR_IN:
            break;
        case REDIR_READ_WRITE:
            flags = O_RDWR | O_CREAT;
            break;
        case REDIR_OUT:
        case REDIR_OUT_ERR:
            flags = O_WRONLY | O_CREAT | O_TRUNC;
            target_fd = STDOUT_FILENO;
            break;
        case REDIR_APPEND:
        case REDIR_APPEND_ERR:
            flags = O_WRONLY | O_CREAT | O_APPEND;
            target_fd = STDOUT_FILENO;
            break;
    }

    char *path = expand_redirect_target(&redir->unary.target, state);
    if (path == NULL) {
        return false;
    }
    int fd = open(path, flags | O_CLOEXEC, REDIR_FILE_MODE);
    if (fd < 0) {
        report_errno(path);
        free(path);
        return false;
    }
    free(path);

    // у копии от dup2 флага O_CLOEXEC уже нет
    if (!move_fd(fd, target_fd)) {
        return false;
    }
    // &> и &>>: stderr делаем копией stdout, файл открыт один раз
    bool both =
        redir->unary.redir_kind == REDIR_OUT_ERR || redir->unary.redir_kind == REDIR_APPEND_ERR;
    if (both && dup2(STDOUT_FILENO, STDERR_FILENO) < 0) {
        report_errno("dup2");
        return false;
    }
    return true;
}

// Копии с O_CLOEXEC, чтобы они не достались запущенным программам.
// Если дескриптор был закрыт, запоминаем NO_FD.
static bool save_std_fds(int saved[STD_FD_COUNT])
{
    flush_all();
    for (int fd = 0; fd < STD_FD_COUNT; fd++) {
        saved[fd] = fcntl(fd, F_DUPFD_CLOEXEC, SAVED_FD_MIN);
        if (saved[fd] < 0 && errno != EBADF) {
            report_errno("fcntl");
            for (int i = 0; i < fd; i++) {
                close_fd(saved[i]);
            }
            return false;
        }
        if (saved[fd] < 0) {
            saved[fd] = NO_FD;
        }
    }
    return true;
}

static void restore_std_fds(int saved[STD_FD_COUNT])
{
    flush_all();
    for (int fd = 0; fd < STD_FD_COUNT; fd++) {
        if (saved[fd] == NO_FD) {
            // до команды он был закрыт, закрываем обратно (EBADF тут нормально)
            if (close(fd) < 0 && errno != EBADF) {
                report_errno("close");
            }
        } else {
            move_fd(saved[fd], fd);
        }
    }
}

// Перенести from на номер to и закрыть from. Для NO_FD ничего не делаем.
static bool move_fd(int from, int to)
{
    if (from == NO_FD || from == to) {
        return true;
    }
    if (dup2(from, to) < 0) {
        report_errno("dup2");
        return false;
    }
    close_fd(from);
    return true;
}

static void close_fd(int fd)
{
    if (fd != NO_FD && close(fd) < 0) {
        report_errno("close");
    }
}

// fflush(stdout). Если запись не удалась (например, в /dev/full),
// код 0 меняем на 1.
static int flush_stdout(int status)
{
    if (fflush(stdout) != 0) {
        report_errno("write error");
        clearerr(stdout);
        if (status == 0) {
            return EXIT_FAILURE;
        }
    }
    return status;
}

static void report_errno(const char *what)
{
    fprintf(stderr, "mysh: %s: %s\n", what, strerror(errno));
}

// Сообщения как в bash: ENOENT без '/' в имени = нет такой команды в PATH,
// а EACCES на каталоге = "Is a directory".
static void report_exec_failure(const char *name, int err)
{
    const char *message = strerror(err);
    bool has_slash = strchr(name, '/') != NULL;

    if (err == ENOENT && !has_slash) {
        message = "command not found";
    } else if (err == EACCES && has_slash && is_directory(name)) {
        message = "Is a directory";
    }
    fprintf(stderr, "mysh: %s: %s\n", name, message);
}

static bool is_directory(const char *path)
{
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}