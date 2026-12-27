// История команд: массив строк в памяти и файл.

#include "history.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "util.h"

enum {
    HISTORY_FILE_MODE = 0600,  // rw только для владельца
    READ_CHUNK = 4096,
};

static void load(history_t *history, const char *path, size_t *total);
static void push(history_t *history, const char *text, size_t len);
static void rewrite(const history_t *history, const char *path);
static bool write_all(int fd, const char *data, size_t len);

history_t *history_open(const char *path)
{
    history_t *history = xcalloc(1, sizeof *history);
    history->fd = -1;
    if (path == NULL) {
        return history;
    }

    size_t total = 0;  // строк в файле до обрезки
    load(history, path, &total);
    if (total > HISTORY_MAX) {
        rewrite(history, path);
    }

    history->fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, HISTORY_FILE_MODE);
    if (history->fd < 0) {
        fprintf(stderr, "mysh: %s: %s\n", path, strerror(errno));
    }
    return history;
}

void history_close(history_t *history)
{
    if (history == NULL) {
        return;
    }
    if (history->fd >= 0) {
        close(history->fd);
    }
    for (size_t i = 0; i < history->count; i++) {
        free(history->entries[i]);
    }
    free(history);
}

void history_add(history_t *history, const char *line)
{
    size_t len = strlen(line);
    if (len == 0) {
        return;
    }
    push(history, line, len);

    if (history->fd < 0) {
        return;
    }
    // одним write, чтобы строки разных mysh не перемешались
    strbuf_t record = {0};
    strbuf_append(&record, line);
    strbuf_push(&record, '\n');
    if (!write_all(history->fd, record.data, record.len)) {
        fprintf(stderr, "mysh: history: %s\n", strerror(errno));
        close(history->fd);
        history->fd = -1;  // дальше без файла
    }
    strbuf_free(&record);
}

bool history_find(const history_t *history, const char *query, size_t before, size_t *found)
{
    size_t i = (before < history->count) ? before : history->count;
    while (i > 0) {
        i--;
        if (strstr(history->entries[i], query) != NULL) {
            *found = i;
            return true;
        }
    }
    return false;
}

// читает файл целиком и делит на строки
static void load(history_t *history, const char *path, size_t *total)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno != ENOENT) {
            fprintf(stderr, "mysh: %s: %s\n", path, strerror(errno));
        }
        return;  // при первом запуске файла нет
    }

    strbuf_t data = {0};
    char chunk[READ_CHUNK];
    for (;;) {
        ssize_t got = read(fd, chunk, sizeof chunk);
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            break;
        }
        strbuf_append_n(&data, chunk, (size_t)got);
    }
    close(fd);

    size_t start = 0;
    for (size_t i = 0; i <= data.len; i++) {
        if (i == data.len || data.data[i] == '\n') {
            if (i > start) {
                push(history, data.data + start, i - start);
                (*total)++;
            }
            start = i + 1;
        }
    }
    strbuf_free(&data);
}

// если места нет, удаляется самая старая
static void push(history_t *history, const char *text, size_t len)
{
    if (history->count == HISTORY_MAX) {
        free(history->entries[0]);
        memmove(history->entries, history->entries + 1,
                (HISTORY_MAX - 1) * sizeof history->entries[0]);
        history->count--;
    }
    char *copy = xmalloc(len + 1);
    memcpy(copy, text, len);
    copy[len] = '\0';
    history->entries[history->count++] = copy;
}

// оставляет в файле последние HISTORY_MAX строк. O_TRUNC, а не новый файл,
// чтобы другие mysh продолжали писать в тот же
static void rewrite(const history_t *history, const char *path)
{
    strbuf_t data = {0};
    for (size_t i = 0; i < history->count; i++) {
        strbuf_append(&data, history->entries[i]);
        strbuf_push(&data, '\n');
    }

    int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0 || !write_all(fd, data.data, data.len)) {
        fprintf(stderr, "mysh: %s: %s\n", path, strerror(errno));
    }
    if (fd >= 0) {
        close(fd);
    }
    strbuf_free(&data);
}

static bool write_all(int fd, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t written = write(fd, data, len);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written < 0) {
            return false;
        }
        data += written;
        len -= (size_t)written;
    }
    return true;
}
