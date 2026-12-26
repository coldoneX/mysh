// builtins.c: встроенные команды.
// Сверху таблица команд и builtin_run, потом сами команды, внизу общие
// функции (поиск задания, разбор сигнала и т.п.).

#include "builtins.h"
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define EXIT_STATUS_MASK 0xFF  // код выхода берётся по модулю 256
#define UMASK_MAX 07777        // максимум 4 восьмеричные цифры
#define PERMISSION_BITS 0777   // rwxrwxrwx
#define OCTAL_BASE 8
#define EXIT_NO_SUCH_JOB 127  // wait: такого задания или процесса нет
#define EXIT_USAGE_ERROR 2
#define MAX_SIGNAL_NUMBER 64
#define HELP_USAGE_WIDTH 30  // ширина первой колонки в help
#define UTF8_CONT_MASK 0xC0  // два старших бита байта
#define UTF8_CONT_BITS 0x80  // у второго байта русской буквы они 10
#define JOB_SPEC_SIZE 64     // буфер под строку вида %n

typedef int (*builtin_fn)(char *const argv[], exec_state_t *state);

typedef struct {
    const char *name;
    builtin_fn run;
    const char *usage;
    const char *summary;
} builtin_t;

typedef struct {
    const char *name;
    int number;
} signal_name_t;

static int builtin_cd(char *const argv[], exec_state_t *state);
static int builtin_pwd(char *const argv[], exec_state_t *state);
static int builtin_echo(char *const argv[], exec_state_t *state);
static int builtin_help(char *const argv[], exec_state_t *state);
static int builtin_exit(char *const argv[], exec_state_t *state);
static int builtin_jobs(char *const argv[], exec_state_t *state);
static int builtin_fg(char *const argv[], exec_state_t *state);
static int builtin_bg(char *const argv[], exec_state_t *state);
static int builtin_kill(char *const argv[], exec_state_t *state);
static int builtin_wait(char *const argv[], exec_state_t *state);
static int builtin_disown(char *const argv[], exec_state_t *state);
static int builtin_umask(char *const argv[], exec_state_t *state);
static int builtin_set(char *const argv[], exec_state_t *state);
static int builtin_unset(char *const argv[], exec_state_t *state);
static int builtin_export(char *const argv[], exec_state_t *state);
static int builtin_history(char *const argv[], exec_state_t *state);

static const builtin_t BUILTINS[] = {
    {"cd", builtin_cd, "cd [каталог]", "сменить текущий каталог"},
    {"pwd", builtin_pwd, "pwd", "вывести текущий каталог"},
    {"echo", builtin_echo, "echo [-n] [текст]", "вывести аргументы"},
    {"help", builtin_help, "help", "список встроенных команд"},
    {"exit", builtin_exit, "exit [код]", "завершить работу интерпретатора"},
    {"exec", NULL, "exec [команда [арг]]", "заменить интерпретатор программой"},
    {"umask", builtin_umask, "umask [маска]", "вывести или установить маску прав"},
    {"jobs", builtin_jobs, "jobs", "список заданий"},
    {"fg", builtin_fg, "fg [%n]", "вернуть задание на передний план"},
    {"bg", builtin_bg, "bg [%n]", "продолжить остановленное задание в фоне"},
    {"kill", builtin_kill, "kill [-s сигнал] цель ...", "послать сигнал процессу или заданию"},
    {"wait", builtin_wait, "wait [pid|%n]", "дождаться завершения заданий"},
    {"disown", builtin_disown, "disown [%n]", "убрать задание из таблицы заданий"},
    {"set", builtin_set, "set имя значение", "задать переменную"},
    {"unset", builtin_unset, "unset имя", "удалить переменную"},
    {"export", builtin_export, "export имя", "передавать переменную программам"},
    {"history", builtin_history, "history", "вывести историю команд"},
};

#define BUILTIN_COUNT (sizeof BUILTINS / sizeof BUILTINS[0])

static const signal_name_t SIGNAL_NAMES[] = {
    {"HUP", SIGHUP},   {"INT", SIGINT},   {"QUIT", SIGQUIT}, {"ILL", SIGILL},   {"TRAP", SIGTRAP},
    {"ABRT", SIGABRT}, {"BUS", SIGBUS},   {"FPE", SIGFPE},   {"KILL", SIGKILL}, {"USR1", SIGUSR1},
    {"SEGV", SIGSEGV}, {"USR2", SIGUSR2}, {"PIPE", SIGPIPE}, {"ALRM", SIGALRM}, {"TERM", SIGTERM},
    {"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP}, {"TSTP", SIGTSTP}, {"TTIN", SIGTTIN},
    {"TTOU", SIGTTOU},
};

#define SIGNAL_NAME_COUNT (sizeof SIGNAL_NAMES / sizeof SIGNAL_NAMES[0])

static const builtin_t *find_builtin(const char *name);
static size_t count_args(char *const argv[]);
static bool parse_long(const char *text, long *value);
static bool is_echo_option(const char *arg);
static bool check_name(const char *command, const char *name);

static job_t *resolve_job(const char *command, const char *arg, const exec_state_t *state);
static bool require_job_control(const char *command, const exec_state_t *state);
static int parse_signal(const char *text);
static bool kill_target(const char *target, int sig, const exec_state_t *state);
static int wait_for_target(const char *target, exec_state_t *state);

bool builtin_exists(const char *name)
{
    return find_builtin(name) != NULL;
}

int builtin_run(char *const argv[], exec_state_t *state)
{
    const builtin_t *builtin = find_builtin(argv[0]);
    return builtin->run(argv, state);
}

static int builtin_cd(char *const argv[], exec_state_t *state)
{
    size_t argc = count_args(argv);
    if (argc > 2) {
        fprintf(stderr, "mysh: cd: too many arguments\n");
        return EXIT_FAILURE;
    }

    const char *dir;
    if (argc == 2) {
        dir = argv[1];
    } else {
        dir = vars_get(&state->vars, "HOME");
        if (dir == NULL) {
            fprintf(stderr, "mysh: cd: HOME not set\n");
            return EXIT_FAILURE;
        }
        if (dir[0] == '\0') {
            return EXIT_SUCCESS;  // в bash при пустом HOME cd ничего не делает
        }
    }

    if (chdir(dir) < 0) {
        fprintf(stderr, "mysh: cd: %s: %s\n", dir, strerror(errno));
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

static int builtin_pwd(char *const argv[], exec_state_t *state)
{
    (void)argv;
    (void)state;

    char path[PATH_MAX];
    if (getcwd(path, sizeof path) == NULL) {
        fprintf(stderr, "mysh: pwd: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    printf("%s\n", path);
    return EXIT_SUCCESS;
}

static int builtin_echo(char *const argv[], exec_state_t *state)
{
    (void)state;

    // -n в начале, как в bash можно и "-n -n", и "-nn"
    size_t first = 1;
    bool newline = true;
    while (argv[first] != NULL && is_echo_option(argv[first])) {
        newline = false;
        first++;
    }

    for (size_t i = first; argv[i] != NULL; i++) {
        if (i > first) {
            putchar(' ');
        }
        fputs(argv[i], stdout);
    }

    if (newline) {
        putchar('\n');
    }
    return EXIT_SUCCESS;
}

static int builtin_help(char *const argv[], exec_state_t *state)
{
    (void)argv;
    (void)state;

    printf("Встроенные команды mysh:\n");
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        // считаем символы, а не байты: русская буква в UTF-8 занимает 2 байта,
        // второй байт не считаем
        const char *usage = BUILTINS[i].usage;
        size_t width = 0;
        for (const char *p = usage; *p != '\0'; p++) {
            width += ((unsigned char)*p & UTF8_CONT_MASK) != UTF8_CONT_BITS;
        }
        printf("  %s%*s %s\n", usage,
               (int)(width < HELP_USAGE_WIDTH ? HELP_USAGE_WIDTH - width : 0), "",
               BUILTINS[i].summary);
    }
    return EXIT_SUCCESS;
}

// Если есть остановленные задания, первый exit только предупреждает,
// второй выходит.
static int builtin_exit(char *const argv[], exec_state_t *state)
{
    size_t argc = count_args(argv);
    long code = state->last_status;
    bool bad_argument = false;

    if (argc >= 2 && !parse_long(argv[1], &code)) {
        fprintf(stderr, "mysh: exit: %s: numeric argument required\n", argv[1]);
        code = EXIT_USAGE_ERROR;
        bad_argument = true;
    } else if (argc > 2) {
        fprintf(stderr, "mysh: exit: too many arguments\n");
        return EXIT_FAILURE;  // как в bash, не выходим
    }

    if (!bad_argument && jobs_has_stopped(&state->jobs) && !state->exit_warned) {
        fprintf(stderr, "mysh: exit: there are stopped jobs\n");
        state->exit_warned = true;
        return EXIT_FAILURE;
    }

    state->exit_requested = true;
    return (int)(((code % 256) + 256) % 256) & EXIT_STATUS_MASK;
}

static int builtin_jobs(char *const argv[], exec_state_t *state)
{
    (void)argv;

    jobs_update(&state->jobs);
    jobs_print(&state->jobs, stdout);
    return EXIT_SUCCESS;
}

static int builtin_fg(char *const argv[], exec_state_t *state)
{
    if (!require_job_control("fg", state)) {
        return EXIT_FAILURE;
    }
    if (count_args(argv) > 2) {
        fprintf(stderr, "mysh: fg: too many arguments\n");
        return EXIT_FAILURE;
    }

    job_t *job = resolve_job("fg", argv[1], state);
    if (job == NULL) {
        return EXIT_FAILURE;
    }
    if (job_state(job) == JOB_DONE) {
        fprintf(stderr, "mysh: fg: job has terminated\n");
        return EXIT_FAILURE;
    }

    printf("%s\n", job->command != NULL ? job->command : "");
    flush_all();

    // сначала отдаём терминал, потом SIGCONT, иначе процесс может сразу
    // попробовать читать и получить SIGTTIN
    job->background = false;
    jobs_promote(&state->jobs, job->id);
    terminal_give(&state->terminal, job->pgid);

    if (!job_continue(job)) {
        fprintf(stderr, "mysh: fg: %s\n", strerror(errno));
    }
    return jobs_wait_foreground(&state->jobs, job, &state->terminal);
}

static int builtin_bg(char *const argv[], exec_state_t *state)
{
    if (!require_job_control("bg", state)) {
        return EXIT_FAILURE;
    }
    if (count_args(argv) > 2) {
        fprintf(stderr, "mysh: bg: too many arguments\n");
        return EXIT_FAILURE;
    }

    job_t *job = resolve_job("bg", argv[1], state);
    if (job == NULL) {
        return EXIT_FAILURE;
    }

    job_state_t status = job_state(job);
    if (status == JOB_DONE) {
        fprintf(stderr, "mysh: bg: job has terminated\n");
        return EXIT_FAILURE;
    }
    if (status == JOB_RUNNING) {
        fprintf(stderr, "mysh: bg: job %d already in background\n", job->id);
        return EXIT_SUCCESS;
    }

    job->background = true;
    job->reported = JOB_RUNNING;
    jobs_promote(&state->jobs, job->id);

    if (!job_continue(job)) {
        fprintf(stderr, "mysh: bg: %s\n", strerror(errno));
        return EXIT_FAILURE;
    }

    printf("[%d]+ %s &\n", job->id, job->command != NULL ? job->command : "");
    return EXIT_SUCCESS;
}

// kill [-s СИГНАЛ | -СИГНАЛ] цель ...
static int builtin_kill(char *const argv[], exec_state_t *state)
{
    int sig = SIGTERM;
    size_t i = 1;

    if (argv[i] != NULL && strcmp(argv[i], "-s") == 0) {
        if (argv[i + 1] == NULL) {
            fprintf(stderr, "mysh: kill: -s: option requires an argument\n");
            return EXIT_USAGE_ERROR;
        }
        sig = parse_signal(argv[i + 1]);
        if (sig < 0) {
            fprintf(stderr, "mysh: kill: %s: invalid signal specification\n", argv[i + 1]);
            return EXIT_FAILURE;
        }
        i += 2;
    } else if (argv[i] != NULL && argv[i][0] == '-' && argv[i][1] != '\0' &&
               strcmp(argv[i], "--") != 0) {
        sig = parse_signal(argv[i] + 1);
        if (sig < 0) {
            fprintf(stderr, "mysh: kill: %s: invalid signal specification\n", argv[i] + 1);
            return EXIT_FAILURE;
        }
        i++;
    }

    if (argv[i] != NULL && strcmp(argv[i], "--") == 0) {
        i++;
    }
    if (argv[i] == NULL) {
        fprintf(stderr, "mysh: kill: usage: kill [-s sigspec | -sigspec] pid | %%n ...\n");
        return EXIT_USAGE_ERROR;
    }

    int status = EXIT_SUCCESS;
    for (; argv[i] != NULL; i++) {
        if (!kill_target(argv[i], sig, state)) {
            status = EXIT_FAILURE;
        }
    }
    return status;
}

// Без аргументов ждёт все задания и возвращает 0, с аргументом
// возвращает код этого задания.
static int builtin_wait(char *const argv[], exec_state_t *state)
{
    if (argv[1] == NULL) {
        return jobs_wait_all(&state->jobs);
    }

    int status = EXIT_SUCCESS;
    for (size_t i = 1; argv[i] != NULL; i++) {
        status = wait_for_target(argv[i], state);
    }
    return status;
}

// по ТЗ set имя значение (в bash имя=значение)
static int builtin_set(char *const argv[], exec_state_t *state)
{
    if (count_args(argv) != 3) {
        fprintf(stderr, "mysh: set: usage: set name value\n");
        return EXIT_USAGE_ERROR;
    }
    if (!check_name("set", argv[1])) {
        return EXIT_FAILURE;
    }
    vars_set(&state->vars, argv[1], argv[2]);
    return EXIT_SUCCESS;
}

static int builtin_unset(char *const argv[], exec_state_t *state)
{
    int status = EXIT_SUCCESS;
    for (size_t i = 1; argv[i] != NULL; i++) {
        if (check_name("unset", argv[i])) {
            vars_unset(&state->vars, argv[i]);
        } else {
            status = EXIT_FAILURE;
        }
    }
    return status;
}

static int builtin_export(char *const argv[], exec_state_t *state)
{
    int status = EXIT_SUCCESS;
    for (size_t i = 1; argv[i] != NULL; i++) {
        if (check_name("export", argv[i])) {
            vars_export(&state->vars, argv[i]);
        } else {
            status = EXIT_FAILURE;
        }
    }
    return status;
}

// номера с 1, формат как в bash
static int builtin_history(char *const argv[], exec_state_t *state)
{
    (void)argv;
    if (state->history == NULL) {
        return EXIT_SUCCESS;  // без терминала истории нет
    }
    for (size_t i = 0; i < state->history->count; i++) {
        printf("%5zu  %s\n", i + 1, state->history->entries[i]);
    }
    return EXIT_SUCCESS;
}

static bool check_name(const char *command, const char *name)
{
    if (vars_valid_name(name)) {
        return true;
    }
    fprintf(stderr, "mysh: %s: `%s': not a valid identifier\n", command, name);
    return false;
}

static const builtin_t *find_builtin(const char *name)
{
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        if (strcmp(BUILTINS[i].name, name) == 0) {
            return &BUILTINS[i];
        }
    }
    return NULL;
}

static size_t count_args(char *const argv[])
{
    size_t count = 0;
    while (argv[count] != NULL) {
        count++;
    }
    return count;
}

// Число целиком, без лишних символов после него.
static bool parse_long(const char *text, long *value)
{
    char *end;

    errno = 0;
    long parsed = strtol(text, &end, 10);
    if (text[0] == '\0' || *end != '\0' || errno == ERANGE) {
        return false;
    }

    *value = parsed;
    return true;
}

static bool require_job_control(const char *command, const exec_state_t *state)
{
    if (!state->interactive) {
        fprintf(stderr, "mysh: %s: no job control\n", command);
        return false;
    }
    return true;
}

// Без аргумента текущее задание, иначе по номеру ("%n" или "n").
static job_t *resolve_job(const char *command, const char *arg, const exec_state_t *state)
{
    job_t *job;

    if (arg == NULL) {
        job = jobs_current(&state->jobs);
        if (job == NULL) {
            fprintf(stderr, "mysh: %s: current: no such job\n", command);
        }
        return job;
    }

    char spec[JOB_SPEC_SIZE];
    snprintf(spec, sizeof spec, "%s%s", arg[0] == '%' ? "" : "%", arg);

    job = jobs_find_spec(&state->jobs, spec);
    if (job == NULL) {
        fprintf(stderr, "mysh: %s: %s: no such job\n", command, arg);
    }
    return job;
}

// Сигнал по номеру или имени (TERM, SIGTERM, term). -1, если не понятно.
static int parse_signal(const char *text)
{
    if (isdigit((unsigned char)text[0])) {
        long number;
        if (!parse_long(text, &number) || number > MAX_SIGNAL_NUMBER) {
            return -1;
        }
        return (int)number;
    }

    if (strncasecmp(text, "SIG", 3) == 0) {
        text += 3;
    }
    for (size_t i = 0; i < SIGNAL_NAME_COUNT; i++) {
        if (strcasecmp(SIGNAL_NAMES[i].name, text) == 0) {
            return SIGNAL_NAMES[i].number;
        }
    }
    return -1;
}

static bool kill_target(const char *target, int sig, const exec_state_t *state)
{
    if (target[0] == '%') {
        job_t *job = jobs_find_spec(&state->jobs, target);
        if (job == NULL) {
            fprintf(stderr, "mysh: kill: %s: no such job\n", target);
            return false;
        }

        bool was_stopped = (job_state(job) == JOB_STOPPED);
        if (!job_signal(job, sig)) {
            fprintf(stderr, "mysh: kill: %s: %s\n", target, strerror(errno));
            return false;
        }

        // остановленный процесс SIGTERM не получит, пока его не продолжить
        if (was_stopped && (sig == SIGTERM || sig == SIGHUP)) {
            job_signal(job, SIGCONT);
        }
        return true;
    }

    long pid;
    if (!parse_long(target, &pid)) {
        fprintf(stderr, "mysh: kill: %s: arguments must be process or job IDs\n", target);
        return false;
    }
    if (kill((pid_t)pid, sig) < 0) {
        fprintf(stderr, "mysh: kill: (%ld) - %s\n", pid, strerror(errno));
        return false;
    }
    return true;
}

static int wait_for_target(const char *target, exec_state_t *state)
{
    job_t *job;

    if (target[0] == '%') {
        job = jobs_find_spec(&state->jobs, target);
        if (job == NULL) {
            fprintf(stderr, "mysh: wait: %s: no such job\n", target);
            return EXIT_NO_SUCH_JOB;
        }
    } else {
        long pid;
        if (!parse_long(target, &pid)) {
            fprintf(stderr, "mysh: wait: `%s': not a pid or valid job spec\n", target);
            return EXIT_FAILURE;
        }

        job = jobs_find_by_pid(&state->jobs, (pid_t)pid);
        if (job == NULL) {
            fprintf(stderr, "mysh: wait: pid %ld is not a child of this shell\n", pid);
            return EXIT_NO_SUCH_JOB;
        }
    }

    bool interrupted;
    int code = jobs_wait_job(&state->jobs, job, &interrupted);
    if (interrupted) {
        fputc('\n', stderr);
        return code;
    }

    if (job_state(job) == JOB_DONE) {
        jobs_remove(&state->jobs, job);
    }
    return code;
}

// disown [%n], без аргумента берётся текущее задание.
static int builtin_disown(char *const argv[], exec_state_t *state)
{
    if (count_args(argv) > 2) {
        fprintf(stderr, "mysh: disown: too many arguments\n");
        return EXIT_FAILURE;
    }

    jobs_update(&state->jobs);
    job_t *job = resolve_job("disown", argv[1], state);
    if (job == NULL) {
        return EXIT_FAILURE;
    }
    jobs_disown(&state->jobs, job);
    return EXIT_SUCCESS;
}

// umask без аргумента печатает маску как 0022.
static int builtin_umask(char *const argv[], exec_state_t *state)
{
    (void)state;

    if (argv[1] == NULL) {
        // umask не бывает с ошибкой. Узнать маску можно только поставив новую
        mode_t mask = umask(0);
        umask(mask);
        printf("%04o\n", (unsigned)mask);
        return EXIT_SUCCESS;
    }
    char *end;
    errno = 0;
    long mask = strtol(argv[1], &end, OCTAL_BASE);
    if (argv[1][0] == '\0' || *end != '\0' || errno != 0 || mask < 0 || mask > UMASK_MAX) {
        fprintf(stderr, "mysh: umask: %s: invalid octal number\n", argv[1]);
        return EXIT_FAILURE;
    }
    // как в bash: 4-я цифра разрешена, но на права не влияет
    umask((mode_t)mask & PERMISSION_BITS);
    return EXIT_SUCCESS;
}

// "-n", "-nn" это опция, а "-", "-x", "-ne" обычный текст.
static bool is_echo_option(const char *arg)
{
    if (arg[0] != '-' || arg[1] == '\0') {
        return false;
    }
    for (size_t i = 1; arg[i] != '\0'; i++) {
        if (arg[i] != 'n') {
            return false;
        }
    }
    return true;
}