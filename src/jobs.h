// jobs.h: задания и таблица заданий.
// Задание = простая команда, подоболочка или целый конвейер, в нём может быть
// несколько процессов. В интерактивном режиме все процессы задания в одной
// группе (pgid = pid первого процесса), сигналы и терминал отдаются группе.
// В неинтерактивном режиме групп нет (pgid == 0), работаем с каждым pid.
//
// Таблица лежит в exec_state_t, глобальной её не делали. Обработчик SIGCHLD
// только ставит флаг, а сами процессы собираются через waitpid с WNOHANG
// перед каждой командой и перед приглашением.

#ifndef MYSH_JOBS_H
#define MYSH_JOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

#include "terminal.h"

typedef enum { PROC_RUNNING, PROC_STOPPED, PROC_DONE } proc_state_t;

typedef struct {
    pid_t pid;
    proc_state_t state;
    int wstatus;  // что вернул waitpid (для остановленного или завершённого)
} proc_t;

typedef enum {
    JOB_RUNNING,  // работает хотя бы один процесс
    JOB_STOPPED,  // все живые процессы остановлены
    JOB_DONE      // все процессы закончились
} job_state_t;

typedef struct {
    int id;      // номер в таблице, 0 если задание ещё не добавлено
    pid_t pgid;  // 0 без управления заданиями
    proc_t *procs;
    size_t proc_count;
    char *command;         // текст для jobs и fg, может быть NULL
    bool background;       // запущено с &, jobs допишет " &"
    job_state_t reported;  // о каком состоянии уже сообщили пользователю
} job_t;

// Пустая таблица = {0}. Задания лежат по возрастанию номеров.
typedef struct {
    job_t **items;
    size_t count;
    size_t capacity;
    int current;            // текущее задание (+), 0 если нет
    int previous;           // предыдущее задание (-), 0 если нет
    bool job_control;       // есть управление заданиями
    pid_t *disowned;        // pid после disown, их всё равно надо
    size_t disowned_count;  // дождаться через waitpid, иначе будут зомби
    size_t disowned_cap;
} job_table_t;

// Код возврата из статуса waitpid: WEXITSTATUS или 128 + номер сигнала.
int wait_status_to_code(int wstatus);

// Новое пустое задание. command потом освободит job_free.
job_t *job_new(char *command, bool background);
void job_add_process(job_t *job, pid_t pid);
void job_free(job_t *job);

job_state_t job_state(const job_t *job);

// Код задания = код его последнего процесса.
int job_code(const job_t *job);

// Сигнал всей группе задания, а если групп нет, каждому живому процессу.
// false при ошибке (errno остаётся от kill).
bool job_signal(const job_t *job, int sig);

// Продолжить остановленное задание (SIGCONT).
bool job_continue(job_t *job);

// Добавить задание в таблицу с самым маленьким свободным номером, сделать
// его текущим. Возвращает номер.
int jobs_insert(job_table_t *table, job_t *job);

// Убрать задание из таблицы и освободить.
void jobs_remove(job_table_t *table, job_t *job);

// Сделать задание текущим, старое текущее станет предыдущим.
void jobs_promote(job_table_t *table, int id);

job_t *jobs_find(const job_table_t *table, int id);
job_t *jobs_find_by_pid(const job_table_t *table, pid_t pid);

// Найти задание по %n, %+, %%, %- или %. NULL, если такого нет.
job_t *jobs_find_spec(const job_table_t *table, const char *spec);
job_t *jobs_current(const job_table_t *table);

bool jobs_has_stopped(const job_table_t *table);

// Собрать статусы процессов без ожидания (WNOHANG).
void jobs_update(job_table_t *table);

// Сообщить о заданиях, у которых поменялось состояние, и удалить
// завершившиеся.
void jobs_report(job_table_t *table, FILE *out);

// Вывод для команды jobs. Завершившиеся после вывода удаляются.
void jobs_print(job_table_t *table, FILE *out);

// Ждать, пока задание не завершится или не остановится. Из таблицы
// не удаляет, возвращает код. По Ctrl-C прерывается, тогда *interrupted ==
// true.
int jobs_wait_job(job_table_t *table, job_t *job, bool *interrupted);

// Дождаться всех заданий (wait без аргументов). Возвращает 0,
// а если прервали Ctrl-C, то 128 + SIGINT.
int jobs_wait_all(job_table_t *table);

// disown: убрать из таблицы, но pid запомнить, чтобы потом сделать
// waitpid и не оставить зомби.
void jobs_disown(job_table_t *table, job_t *job);

// При выходе: SIGHUP всем заданиям. Остановленным ещё SIGCONT, иначе
// они SIGHUP не получат, пока стоят.
void jobs_hangup(job_table_t *table);

// Ждать задание на переднем плане: отдать ему терминал, дождаться, забрать
// терминал обратно. Если задание закончилось, оно удаляется, если остановилось
// (Ctrl-Z), то попадает в таблицу. Возвращает код.
int jobs_wait_foreground(job_table_t *table, job_t *job, terminal_t *terminal);

void jobs_free(job_table_t *table);

#endif  // MYSH_JOBS_H
