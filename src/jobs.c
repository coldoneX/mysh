// jobs.c: задания. Сначала создание заданий, потом таблица, обновление
// состояний, сообщения и ожидание.

#include "jobs.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "signals.h"
#include "util.h"

#define EXIT_SIGNAL_BASE 128   // процесс убит или остановлен сигналом N: код 128 + N
#define STATE_COLUMN_WIDTH 24  // ширина колонки Running/Stopped в jobs
#define STATE_TEXT_SIZE 64

static proc_t *find_proc(job_t *job, pid_t pid);
static proc_t *first_running(job_t *job);
static void apply_status(proc_t *proc, int wstatus);
static void mark_lost(proc_t *proc);
static pid_t waitpid_retry(pid_t pid, int *wstatus, int flags, bool interruptible);
static int proc_code(const proc_t *proc);

static int lowest_free_id(const job_table_t *table);
static int highest_id_except(const job_table_t *table, int excluded);
static size_t index_of(const job_table_t *table, const job_t *job);
static char marker_of(const job_table_t *table, const job_t *job);

static bool wait_until_not_running(job_t *job, bool interruptible);
static void reap_disowned(job_table_t *table);
static void print_job_line(const job_table_t *table, const job_t *job, FILE *out);
static void describe_state(const job_t *job, char *text, size_t size);
static void remove_done_reported(job_table_t *table);

int wait_status_to_code(int wstatus)
{
    if (WIFEXITED(wstatus)) {
        return WEXITSTATUS(wstatus);
    }
    if (WIFSIGNALED(wstatus)) {
        return EXIT_SIGNAL_BASE + WTERMSIG(wstatus);
    }
    if (WIFSTOPPED(wstatus)) {
        return EXIT_SIGNAL_BASE + WSTOPSIG(wstatus);
    }
    return EXIT_FAILURE;
}

job_t *job_new(char *command, bool background)
{
    job_t *job = xcalloc(1, sizeof(job_t));

    job->command = command;
    job->background = background;
    job->reported = JOB_RUNNING;
    return job;
}

void job_add_process(job_t *job, pid_t pid)
{
    job->procs = xrealloc(job->procs, (job->proc_count + 1) * sizeof(proc_t));
    job->procs[job->proc_count] = (proc_t){.pid = pid, .state = PROC_RUNNING};
    job->proc_count++;
}

void job_free(job_t *job)
{
    if (job == NULL) {
        return;
    }
    free(job->procs);
    free(job->command);
    free(job);
}

job_state_t job_state(const job_t *job)
{
    bool any_stopped = false;

    for (size_t i = 0; i < job->proc_count; i++) {
        if (job->procs[i].state == PROC_RUNNING) {
            return JOB_RUNNING;
        }
        if (job->procs[i].state == PROC_STOPPED) {
            any_stopped = true;
        }
    }
    return any_stopped ? JOB_STOPPED : JOB_DONE;
}

int job_code(const job_t *job)
{
    if (job->proc_count == 0) {
        return EXIT_FAILURE;
    }
    return proc_code(&job->procs[job->proc_count - 1]);
}

bool job_signal(const job_t *job, int sig)
{
    if (job->pgid > 0) {
        return kill(-job->pgid, sig) == 0;
    }

    bool ok = true;
    int saved_errno = 0;
    for (size_t i = 0; i < job->proc_count; i++) {
        if (job->procs[i].state != PROC_DONE && kill(job->procs[i].pid, sig) < 0) {
            ok = false;
            saved_errno = errno;
        }
    }

    errno = saved_errno;
    return ok;
}

bool job_continue(job_t *job)
{
    for (size_t i = 0; i < job->proc_count; i++) {
        if (job->procs[i].state == PROC_STOPPED) {
            job->procs[i].state = PROC_RUNNING;
        }
    }
    return job_signal(job, SIGCONT);
}

int jobs_insert(job_table_t *table, job_t *job)
{
    grow_array((void **)&table->items, table->count, &table->capacity, sizeof(job_t *));

    job->id = lowest_free_id(table);
    job->reported = job_state(job);

    // держим таблицу по порядку номеров
    size_t position = table->count;
    while (position > 0 && table->items[position - 1]->id > job->id) {
        table->items[position] = table->items[position - 1];
        position--;
    }
    table->items[position] = job;
    table->count++;

    jobs_promote(table, job->id);
    return job->id;
}

void jobs_remove(job_table_t *table, job_t *job)
{
    int id = job->id;

    size_t index = index_of(table, job);
    memmove(&table->items[index], &table->items[index + 1],
            (table->count - index - 1) * sizeof(job_t *));
    table->count--;
    job_free(job);

    if (id == table->current) {
        table->current = table->previous;
        table->previous = highest_id_except(table, table->current);
    } else if (id == table->previous) {
        table->previous = highest_id_except(table, table->current);
    }
}

void jobs_promote(job_table_t *table, int id)
{
    if (id == table->current) {
        return;
    }
    table->previous = table->current;
    table->current = id;
}

job_t *jobs_find(const job_table_t *table, int id)
{
    for (size_t i = 0; i < table->count; i++) {
        if (table->items[i]->id == id) {
            return table->items[i];
        }
    }
    return NULL;
}

job_t *jobs_find_by_pid(const job_table_t *table, pid_t pid)
{
    for (size_t i = 0; i < table->count; i++) {
        job_t *job = table->items[i];
        for (size_t k = 0; k < job->proc_count; k++) {
            if (job->procs[k].pid == pid) {
                return job;
            }
        }
    }
    return NULL;
}

job_t *jobs_find_spec(const job_table_t *table, const char *spec)
{
    if (spec[0] != '%') {
        return NULL;
    }

    const char *name = spec + 1;
    if (name[0] == '\0' || strcmp(name, "%") == 0 || strcmp(name, "+") == 0) {
        return jobs_find(table, table->current);
    }
    if (strcmp(name, "-") == 0) {
        return jobs_find(table, table->previous);
    }

    char *end;
    long id = strtol(name, &end, 10);
    if (*end != '\0' || id <= 0 || id > INT_MAX) {
        return NULL;
    }
    return jobs_find(table, (int)id);
}

job_t *jobs_current(const job_table_t *table)
{
    return jobs_find(table, table->current);
}

bool jobs_has_stopped(const job_table_t *table)
{
    for (size_t i = 0; i < table->count; i++) {
        if (job_state(table->items[i]) == JOB_STOPPED) {
            return true;
        }
    }
    return false;
}

void jobs_update(job_table_t *table)
{
    // WUNTRACED, чтобы узнать об остановке, WCONTINUED, чтобы узнать,
    // что задание продолжили снаружи (kill -CONT)
    int flags = WNOHANG;
    if (table->job_control) {
        flags |= WUNTRACED | WCONTINUED;
    }

    for (size_t i = 0; i < table->count; i++) {
        job_t *job = table->items[i];

        for (size_t k = 0; k < job->proc_count; k++) {
            proc_t *proc = &job->procs[k];
            if (proc->state == PROC_DONE) {
                continue;
            }

            int wstatus;
            pid_t result = waitpid_retry(proc->pid, &wstatus, flags, false);
            if (result == proc->pid) {
                apply_status(proc, wstatus);
            } else if (result < 0) {
                mark_lost(proc);
            }  // 0: с процессом ничего не произошло
        }
    }
    reap_disowned(table);
}

void jobs_report(job_table_t *table, FILE *out)
{
    for (size_t i = 0; i < table->count; i++) {
        job_t *job = table->items[i];
        job_state_t state = job_state(job);

        if (state != job->reported) {
            print_job_line(table, job, out);
            job->reported = state;
        }
    }

    remove_done_reported(table);
    flush_all();
}

void jobs_print(job_table_t *table, FILE *out)
{
    for (size_t i = 0; i < table->count; i++) {
        job_t *job = table->items[i];

        print_job_line(table, job, out);
        job->reported = job_state(job);
    }

    remove_done_reported(table);
}

int jobs_wait_job(job_table_t *table, job_t *job, bool *interrupted)
{
    (void)table;

    signals_take_sigint();  // сбросить старый Ctrl-C, если он был
    *interrupted = !wait_until_not_running(job, true);
    return *interrupted ? EXIT_SIGNAL_BASE + SIGINT : job_code(job);
}

int jobs_wait_all(job_table_t *table)
{
    signals_take_sigint();

    for (size_t i = 0; i < table->count; i++) {
        job_t *job = table->items[i];
        if (job_state(job) == JOB_RUNNING && !wait_until_not_running(job, true)) {
            return EXIT_SIGNAL_BASE + SIGINT;
        }
        job->reported = job_state(job);
    }

    remove_done_reported(table);
    return 0;
}

void jobs_disown(job_table_t *table, job_t *job)
{
    for (size_t i = 0; i < job->proc_count; i++) {
        if (job->procs[i].state != PROC_DONE) {
            grow_array((void **)&table->disowned, table->disowned_count, &table->disowned_cap,
                       sizeof(pid_t));
            table->disowned[table->disowned_count++] = job->procs[i].pid;
        }
    }
    jobs_remove(table, job);
}

void jobs_hangup(job_table_t *table)
{
    for (size_t i = 0; i < table->count; i++) {
        job_t *job = table->items[i];
        job_state_t state = job_state(job);

        if (state == JOB_DONE) {
            continue;
        }
        job_signal(job, SIGHUP);
        if (state == JOB_STOPPED) {
            job_signal(job, SIGCONT);
        }
    }
}

int jobs_wait_foreground(job_table_t *table, job_t *job, terminal_t *terminal)
{
    if (terminal->enabled) {
        terminal_give(terminal, job->pgid);
    }

    wait_until_not_running(job, false);

    if (terminal->enabled) {
        terminal_take(terminal);
    }

    int code = job_code(job);

    if (job_state(job) == JOB_STOPPED) {
        // остановленное задание кладём в таблицу как текущее
        if (job->id == 0) {
            jobs_insert(table, job);
        } else {
            jobs_promote(table, job->id);
        }
        job->background = false;
        job->reported = JOB_STOPPED;

        fputc('\n', stderr);
        print_job_line(table, job, stderr);
        flush_all();
        return code;
    }

    // после Ctrl-C терминал напечатал ^C, переводим строку сами
    if (terminal->enabled && job->proc_count > 0) {
        const proc_t *last = &job->procs[job->proc_count - 1];
        if (WIFSIGNALED(last->wstatus) && WTERMSIG(last->wstatus) == SIGINT) {
            fputc('\n', stderr);
        }
    }

    if (job->id != 0) {
        jobs_remove(table, job);
    } else {
        job_free(job);
    }
    return code;
}

void jobs_free(job_table_t *table)
{
    for (size_t i = 0; i < table->count; i++) {
        job_free(table->items[i]);
    }
    free(table->items);
    free(table->disowned);
    table->disowned = NULL;
    table->disowned_count = 0;
    table->disowned_cap = 0;

    table->items = NULL;
    table->count = 0;
    table->capacity = 0;
    table->current = 0;
    table->previous = 0;
}

static proc_t *find_proc(job_t *job, pid_t pid)
{
    for (size_t i = 0; i < job->proc_count; i++) {
        if (job->procs[i].pid == pid) {
            return &job->procs[i];
        }
    }
    return NULL;
}

static proc_t *first_running(job_t *job)
{
    for (size_t i = 0; i < job->proc_count; i++) {
        if (job->procs[i].state == PROC_RUNNING) {
            return &job->procs[i];
        }
    }
    return NULL;
}

static void apply_status(proc_t *proc, int wstatus)
{
    if (WIFSTOPPED(wstatus)) {
        proc->state = PROC_STOPPED;
        proc->wstatus = wstatus;
    } else if (WIFCONTINUED(wstatus)) {
        proc->state = PROC_RUNNING;
    } else {
        proc->state = PROC_DONE;
        proc->wstatus = wstatus;
    }
}

// waitpid вернул ECHILD, кода мы уже не узнаем.
static void mark_lost(proc_t *proc)
{
    proc->state = PROC_DONE;
    proc->wstatus = EXIT_FAILURE << 8;  // как будто exit(1): код хранится во втором байте статуса
}

// waitpid с повтором при EINTR. Если interruptible и нажали Ctrl-C,
// возвращает -1 и errno == EINTR.
static pid_t waitpid_retry(pid_t pid, int *wstatus, int flags, bool interruptible)
{
    for (;;) {
        pid_t result = waitpid(pid, wstatus, flags);
        if (result >= 0 || errno != EINTR) {
            return result;
        }
        if (interruptible && signals_take_sigint()) {
            errno = EINTR;
            return -1;
        }
    }
}

// Тихо собрать процессы, которые были убраны через disown.
static void reap_disowned(job_table_t *table)
{
    size_t kept = 0;

    for (size_t i = 0; i < table->disowned_count; i++) {
        int wstatus;
        pid_t result = waitpid_retry(table->disowned[i], &wstatus, WNOHANG, false);
        if (result == 0) {
            table->disowned[kept++] = table->disowned[i];
        }
    }
    table->disowned_count = kept;
}

static int proc_code(const proc_t *proc)
{
    return wait_status_to_code(proc->wstatus);
}

static int lowest_free_id(const job_table_t *table)
{
    for (int id = 1;; id++) {
        if (jobs_find(table, id) == NULL) {
            return id;
        }
    }
}

static int highest_id_except(const job_table_t *table, int excluded)
{
    int best = 0;
    for (size_t i = 0; i < table->count; i++) {
        int id = table->items[i]->id;
        if (id != excluded && id > best) {
            best = id;
        }
    }
    return best;
}

static size_t index_of(const job_table_t *table, const job_t *job)
{
    for (size_t i = 0; i < table->count; i++) {
        if (table->items[i] == job) {
            return i;
        }
    }
    return table->count;
}

static char marker_of(const job_table_t *table, const job_t *job)
{
    if (job->id == table->current) {
        return '+';
    }
    if (job->id == table->previous) {
        return '-';
    }
    return ' ';
}

// Ждём всю группу через waitpid(-pgid) с WUNTRACED, чтобы заметить и
// остановку. Без групп ждём каждый pid по очереди.
// false, если ожидание прервали Ctrl-C.
static bool wait_until_not_running(job_t *job, bool interruptible)
{
    while (job_state(job) == JOB_RUNNING) {
        pid_t target;
        int flags = 0;

        if (job->pgid > 0) {
            target = -job->pgid;
            flags = WUNTRACED;
        } else {
            target = first_running(job)->pid;
        }

        int wstatus;
        pid_t result = waitpid_retry(target, &wstatus, flags, interruptible);

        if (result < 0 && errno == EINTR) {
            return false;
        }
        if (result > 0) {
            proc_t *proc = find_proc(job, result);
            if (proc != NULL) {
                apply_status(proc, wstatus);
            }
        } else {
            // ECHILD: процессов уже нет
            for (size_t i = 0; i < job->proc_count; i++) {
                if (job->procs[i].state == PROC_RUNNING) {
                    mark_lost(&job->procs[i]);
                }
            }
        }
    }
    return true;
}

// Строка как в bash: "[1]+  Running                 sleep 10 &"
static void print_job_line(const job_table_t *table, const job_t *job, FILE *out)
{
    char state_text[STATE_TEXT_SIZE];
    describe_state(job, state_text, sizeof state_text);

    const char *command = (job->command != NULL) ? job->command : "";
    const char *suffix = (job_state(job) == JOB_RUNNING && job->background) ? " &" : "";

    fprintf(out, "[%d]%c  %-*s%s%s\n", job->id, marker_of(table, job), STATE_COLUMN_WIDTH,
            state_text, command, suffix);
}

static void describe_state(const job_t *job, char *text, size_t size)
{
    const proc_t *last = (job->proc_count > 0) ? &job->procs[job->proc_count - 1] : NULL;

    switch (job_state(job)) {
        case JOB_RUNNING:
            snprintf(text, size, "Running");
            break;

        case JOB_STOPPED:
            snprintf(text, size, "Stopped");
            for (size_t i = 0; i < job->proc_count; i++) {
                if (job->procs[i].state != PROC_STOPPED) {
                    continue;
                }
                int sig = WSTOPSIG(job->procs[i].wstatus);
                if (sig == SIGTTIN) {
                    snprintf(text, size, "Stopped (tty input)");
                } else if (sig == SIGTTOU) {
                    snprintf(text, size, "Stopped (tty output)");
                }
            }
            break;

        case JOB_DONE:
            if (last != NULL && WIFSIGNALED(last->wstatus)) {
                snprintf(text, size, "%s", strsignal(WTERMSIG(last->wstatus)));
            } else if (last == NULL || WEXITSTATUS(last->wstatus) == 0) {
                snprintf(text, size, "Done");
            } else {
                snprintf(text, size, "Exit %d", WEXITSTATUS(last->wstatus));
            }
            break;
    }
}

// Удалить завершившиеся задания, о которых уже сообщили.
static void remove_done_reported(job_table_t *table)
{
    size_t i = 0;
    while (i < table->count) {
        job_t *job = table->items[i];
        if (job_state(job) == JOB_DONE && job->reported == JOB_DONE) {
            jobs_remove(table,
                        job);  // после удаления элементы сдвинулись, i не увеличиваем
        } else {
            i++;
        }
    }
}
