// автотесты mysh.
// Каждая команда из таблицы запускается как `mysh -c '<команда>'`,
// потом сравниваются вывод (stdout) и код возврата с ожидаемыми.
// Ожидаемые значения взяты из bash. wc -l на macOS печатает число с
// пробелами, поэтому после него стоит tr -d ' '.
//
// Сборка и запуск: make test
// То же под valgrind (утечки памяти): make valgrind

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum {
    OUTPUT_SIZE = 4096,  // больше вывода ни одному тесту не нужно
    VALGRIND_ERROR = 99,  // этот код valgrind вернёт, если найдёт ошибку
    MAX_ARGS = 16,
};

typedef struct {
    const char *name;
    const char *command;
    const char *output;  // ожидаемый stdout
    int code;            // ожидаемый код возврата
} test_case_t;

static const test_case_t TESTS[] = {
    {"echo", "echo hello world", "hello world\n", 0},
    {"echo -n", "echo -n a; echo b", "ab\n", 0},
    {"кавычки", "echo a\"b c\"d 'x  y' \"q\\\"r\"", "ab cd x  y q\"r\n", 0},
    {"пустой аргумент", "printf '[%s]' '' a \"\"; echo", "[][a][]\n", 0},
    {"\\ вне кавычек", "echo a\\ b \\'", "a b '\n", 0},
    {"комментарий", "echo a # b\necho c#d", "a\nc#d\n", 0},
    {"продолжение строки", "echo a\\\nb", "ab\n", 0},
    {"кавычка на две строки", "echo 'a\nb'", "a\nb\n", 0},
    {"конвейер", "echo hello | tr a-z A-Z", "HELLO\n", 0},
    {"длинный конвейер", "echo x | cat | cat | cat | cat | wc -l | tr -d ' '", "1\n", 0},
    {"код конвейера", "true | false", "", 1},
    {"|&", "ls /nonexistent_mysh |& wc -l | tr -d ' '", "1\n", 0},
    {"|& после >", "ls /nonexistent_mysh > /tmp/mysh_t1 |& wc -l | tr -d ' '; rm -f /tmp/mysh_t1",
     "0\n", 0},
    {"перевод строки после |", "echo a |\ncat", "a\n", 0},
    {"&& и ||", "false && echo 1 || echo 2; true && echo 3", "2\n3\n", 0},
    {"перевод строки после &&", "true &&\necho ok", "ok\n", 0},
    {"; в конце", "echo a;", "a\n", 0},
    {"> и >>", "echo x > /tmp/mysh_t2; echo y >> /tmp/mysh_t2; cat < /tmp/mysh_t2; rm /tmp/mysh_t2",
     "x\ny\n", 0},
    {"<>", "echo abc > /tmp/mysh_t3; cat <> /tmp/mysh_t3; rm /tmp/mysh_t3", "abc\n", 0},
    {"&>",
     "ls /nonexistent_mysh &> /tmp/mysh_t4; wc -l < /tmp/mysh_t4 | tr -d ' '; rm /tmp/mysh_t4",
     "1\n", 0},
    {"&>>", "echo a &> /tmp/mysh_t5; echo b &>> /tmp/mysh_t5; cat /tmp/mysh_t5; rm /tmp/mysh_t5",
     "a\nb\n", 0},
    {"порядок перенаправлений",
     "echo a > /tmp/mysh_t6 > /tmp/mysh_t7; cat /tmp/mysh_t6 /tmp/mysh_t7; rm /tmp/mysh_t6 "
     "/tmp/mysh_t7",
     "a\n", 0},
    {"файл не открылся", "cat < /nonexistent_mysh", "", 1},
    {"подоболочка", "(cd /; pwd); (exit 4)", "/\n", 4},
    {"подоболочка в конвейере", "(echo a; echo b) | wc -l | tr -d ' '", "2\n", 0},
    {"перенаправление подоболочки",
     "(echo 1; echo 2) > /tmp/mysh_t8; cat /tmp/mysh_t8; rm /tmp/mysh_t8", "1\n2\n", 0},
    {"фон и wait", "echo bg & wait; echo done", "bg\ndone\n", 0},
    {"wait %1", "sh -c 'exit 3' & wait %1", "", 3},
    {"kill", "sleep 5 & sleep 0.5; kill %1; wait %1", "", 143},
    {"cd и pwd", "cd /; pwd", "/\n", 0},
    {"cd в конвейере не влияет", "cd /; cd /usr | cat; pwd", "/\n", 0},
    {"cd ошибка", "cd /nonexistent_mysh", "", 1},
    {"exit с кодом", "echo a; exit 7; echo b", "a\n", 7},
    {"exit 256+", "exit 300", "", 44},
    {"umask", "umask 0077; umask", "0077\n", 0},
    {"umask ошибка", "umask 999", "", 1},
    {"exec команды", "exec echo replaced; echo never", "replaced\n", 0},
    {"exec перенаправление", "echo abc > /tmp/mysh_t9; exec < /tmp/mysh_t9; cat; rm /tmp/mysh_t9",
     "abc\n", 0},
    {"нет команды", "nonexistent_cmd_mysh", "", 127},
    {"нельзя выполнить", "/etc/passwd", "", 126},
    {"убит сигналом", "sh -c 'kill -9 $$'", "", 137},
    {"синтаксическая ошибка", "echo (", "", 2},
    {"ошибка ;;", "echo a ;; echo b", "", 2},
    {"незакрытая кавычка", "echo 'abc", "", 2},
    {"| в конце", "echo a |", "", 2},

    // доп 1: переменные
    {"set и $", "set x 'a   b'; printf '[%s]' $x \"$x\"; echo", "[a][b][a   b]\n", 0},
    {"$?", "false; echo $?; echo $?", "1\n0\n", 0},
    {"$ без имени", "echo $ a$ \"$\"", "$ a$ $\n", 0},
    {"нет подстановки", "set x 1; echo '$x' \\$x \"\\$x\"", "$x $x $x\n", 0},
    {"пустая переменная", "set e ''; printf '[%s]' $e \"$e\" $nope; echo", "[]\n", 0},
    {"unset", "set x 1; unset x; echo [$x]", "[]\n", 0},
    {"export", "set g hi; export g; sh -c 'echo $g'", "hi\n", 0},
    {"без export", "set h hi; sh -c 'echo [$h]'", "[]\n", 0},
    {"плохое имя", "set 1a b", "", 1},
    {"ambiguous redirect", "set f 'a b'; echo x > $f", "", 1},

    // доп 4: шаблоны имён файлов
#define GLOB_DIR "rm -rf /tmp/mysh_g; mkdir -p /tmp/mysh_g/d; cd /tmp/mysh_g; touch a.c b.c b.h .h.c d/e.c; "
    {"*", GLOB_DIR "echo *.c", "a.c b.c\n", 0},
    {"[ ] и кавычки", GLOB_DIR "echo [ab].h '*.c' \\*.c", "b.h *.c *.c\n", 0},
    {"нет совпадений", GLOB_DIR "echo *.xyz", "*.xyz\n", 0},
    {"? и [!]", GLOB_DIR "echo ?.h [!a].c", "b.h b.c\n", 0},
    {"точка явно", GLOB_DIR "echo .*", ".h.c\n", 0},
    {"по частям пути", GLOB_DIR "echo */*.c", "d/e.c\n", 0},
    {"шаблон из переменной", GLOB_DIR "set p '*.h'; echo $p \"$p\"", "b.h *.h\n", 0},

    // доп 2: без терминала истории нет, history ничего не выводит
    {"history без терминала", "history", "", 0},
};

enum { TEST_COUNT = sizeof TESTS / sizeof TESTS[0] };

static bool run_test(const char *shell, const test_case_t *test, bool valgrind);
static int run_shell(const char *shell, const char *command, bool valgrind, char *output);
static void read_output(int fd, char *output);

int main(int argc, char **argv)
{
    bool valgrind = argc > 1 && strcmp(argv[1], "--valgrind") == 0;
    const char *shell = (argc > 1 + valgrind) ? argv[1 + valgrind] : "./mysh";
    int failed = 0;

    for (size_t i = 0; i < TEST_COUNT; i++) {
        if (!run_test(shell, &TESTS[i], valgrind)) {
            failed++;
        }
    }

    printf("прошло: %d из %d\n", TEST_COUNT - failed, TEST_COUNT);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

static bool run_test(const char *shell, const test_case_t *test, bool valgrind)
{
    char output[OUTPUT_SIZE];
    int code = run_shell(shell, test->command, valgrind, output);

    if (valgrind && code == VALGRIND_ERROR) {
        printf("FAIL %s: valgrind нашёл ошибку памяти\n", test->name);
        return false;
    }
    if (code != test->code || strcmp(output, test->output) != 0) {
        printf("FAIL %s\n  команда:  %s\n", test->name, test->command);
        printf("  ожидали:  код %d, вывод \"%s\"\n", test->code, test->output);
        printf("  получили: код %d, вывод \"%s\"\n", code, output);
        return false;
    }
    printf("ok   %s\n", test->name);
    return true;
}

// Запускает shell -c command (или под valgrind), stdout складывает в output.
// stderr выбрасываем, сообщения об ошибках не сравниваем. Возвращает код.
static int run_shell(const char *shell, const char *command, bool valgrind, char *output)
{
    int fds[2];
    if (pipe(fds) < 0) {
        perror("pipe");
        exit(EXIT_FAILURE);
    }
    fflush(stdout);

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        exit(EXIT_FAILURE);
    }
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        freopen("/dev/null", "w", stderr);
        close(fds[0]);
        close(fds[1]);

        const char *args[MAX_ARGS];
        int n = 0;
        if (valgrind) {
            args[n++] = "valgrind";
            args[n++] = "-q";
            args[n++] = "--leak-check=full";
            args[n++] = "--errors-for-leak-kinds=definite,indirect";
            args[n++] = "--error-exitcode=99";
        }
        args[n++] = shell;
        args[n++] = "-c";
        args[n++] = command;
        args[n] = NULL;
        execvp(args[0], (char **)args);
        _exit(127);
    }

    close(fds[1]);
    read_output(fds[0], output);
    close(fds[0]);

    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("waitpid");
            exit(EXIT_FAILURE);
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static void read_output(int fd, char *output)
{
    size_t len = 0;
    for (;;) {
        ssize_t got = read(fd, output + len, OUTPUT_SIZE - 1 - len);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            break;
        }
        len += (size_t)got;
    }
    output[len] = '\0';
}