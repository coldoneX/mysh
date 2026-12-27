// Поиск вариантов для Tab.

#include "complete.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "builtins.h"
#include "util.h"

static const char DELIMITERS[] = " \t|&;()<>";             // разделители слов
static const char COMMAND_START[] = "|&;(";                // после них идёт команда
static const char NEED_ESCAPE[] = " \t\\'\"|&;()<>$*?[#";  // экранируются при вставке

static size_t word_begin(const char *line, size_t cursor);
static bool is_command_word(const char *line, size_t start);
static char *unescape(const char *text, size_t len);
static char *copy_n(const char *text, size_t len);
static void add_files(const char *dir, const char *prefix, completion_t *result);
static void add_programs(const char *path, const char *prefix, completion_t *result);
static void add_name(completion_t *result, const char *name, bool is_dir);
static bool is_directory(const char *path);
static bool is_program(const char *path);
static int compare(const void *a, const void *b);
static size_t common_length(const completion_t *result);

void completion_find(const char *line, size_t cursor, const char *path, completion_t *result)
{
    *result = (completion_t){0};
    result->start = word_begin(line, cursor);

    char *word = unescape(line + result->start, cursor - result->start);
    const char *slash = strrchr(word, '/');
    const char *prefix = (slash != NULL) ? slash + 1 : word;

    if (is_command_word(line, result->start) && slash == NULL) {
        for (size_t i = 0; i < builtin_count(); i++) {
            if (strncmp(builtin_name(i), prefix, strlen(prefix)) == 0) {
                add_name(result, builtin_name(i), false);
            }
        }
        add_programs(path, prefix, result);
    } else {
        char *dir = (slash != NULL) ? copy_n(word, (size_t)(slash - word) + 1) : xstrdup(".");
        add_files(dir, prefix, result);
        free(dir);
    }
    free(word);

    if (result->count == 0) {
        return;
    }

    // сортировка и удаление повторов
    qsort(result->names, result->count, sizeof(char *), compare);
    size_t unique = 1;
    for (size_t i = 1; i < result->count; i++) {
        if (strcmp(result->names[i], result->names[unique - 1]) == 0) {
            free(result->names[i]);
        } else {
            result->names[unique++] = result->names[i];
        }
    }
    result->count = unique;

    // каталог как набран и общее начало вариантов
    strbuf_t text = {0};
    const char *raw_slash = NULL;
    for (size_t i = result->start; i < cursor; i++) {
        if (line[i] == '/') {
            raw_slash = line + i;
        }
    }
    if (raw_slash != NULL) {
        strbuf_append_n(&text, line + result->start,
                        (size_t)(raw_slash - line) + 1 - result->start);
    }
    size_t common = common_length(result);
    for (size_t i = 0; i < common; i++) {
        char c = result->names[0][i];
        if (strchr(NEED_ESCAPE, c) != NULL) {
            strbuf_push(&text, '\\');
        }
        strbuf_push(&text, c);
    }
    // один вариант, после файла пробел
    const char *only = result->names[0];
    if (result->count == 1 && only[strlen(only) - 1] != '/') {
        strbuf_push(&text, ' ');
    }
    result->text = strbuf_take(&text);
}

void completion_free(completion_t *result)
{
    for (size_t i = 0; i < result->count; i++) {
        free(result->names[i]);
    }
    free(result->names);
    free(result->text);
    *result = (completion_t){0};
}

// начало слова перед курсором, \ перед пробелом учитывается
static size_t word_begin(const char *line, size_t cursor)
{
    size_t start = cursor;
    while (start > 0 && strchr(DELIMITERS, line[start - 1]) == NULL) {
        start--;
    }
    while (start > 1 && line[start - 2] == '\\' && strchr(DELIMITERS, line[start - 1]) != NULL) {
        start--;
        while (start > 0 && strchr(DELIMITERS, line[start - 1]) == NULL) {
            start--;
        }
    }
    return start;
}

// в начале строки или после | & ; (
static bool is_command_word(const char *line, size_t start)
{
    size_t i = start;
    while (i > 0 && (line[i - 1] == ' ' || line[i - 1] == '\t')) {
        i--;
    }
    return i == 0 || strchr(COMMAND_START, line[i - 1]) != NULL;
}

static char *unescape(const char *text, size_t len)
{
    strbuf_t buf = {0};
    for (size_t i = 0; i < len; i++) {
        if (text[i] == '\\' && i + 1 < len) {
            i++;
        }
        strbuf_push(&buf, text[i]);
    }
    return strbuf_take(&buf);
}

static char *copy_n(const char *text, size_t len)
{
    strbuf_t buf = {0};
    strbuf_append_n(&buf, text, len);
    return strbuf_take(&buf);
}

// скрытые файлы только если prefix начинается с точки
static void add_files(const char *dir, const char *prefix, completion_t *result)
{
    DIR *d = opendir(dir);
    if (d == NULL) {
        return;
    }
    size_t prefix_len = strlen(prefix);
    for (struct dirent *entry = readdir(d); entry != NULL; entry = readdir(d)) {
        const char *name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        if ((name[0] == '.' && prefix[0] != '.') || strncmp(name, prefix, prefix_len) != 0) {
            continue;
        }
        strbuf_t full = {0};
        strbuf_append(&full, dir);
        strbuf_push(&full, '/');
        strbuf_append(&full, name);
        char *full_path = strbuf_take(&full);
        add_name(result, name, is_directory(full_path));
        free(full_path);
    }
    closedir(d);
}

// исполняемые файлы из каталогов PATH
static void add_programs(const char *path, const char *prefix, completion_t *result)
{
    if (path == NULL) {
        return;
    }
    size_t prefix_len = strlen(prefix);
    const char *p = path;
    for (;;) {
        size_t len = strcspn(p, ":");
        char *dir = (len > 0) ? copy_n(p, len) : xstrdup(".");  // пустой элемент = .

        DIR *d = opendir(dir);
        if (d != NULL) {
            for (struct dirent *entry = readdir(d); entry != NULL; entry = readdir(d)) {
                const char *name = entry->d_name;
                if (name[0] == '.' || strncmp(name, prefix, prefix_len) != 0) {
                    continue;
                }
                strbuf_t full = {0};
                strbuf_append(&full, dir);
                strbuf_push(&full, '/');
                strbuf_append(&full, name);
                char *full_path = strbuf_take(&full);
                if (is_program(full_path)) {
                    add_name(result, name, false);
                }
                free(full_path);
            }
            closedir(d);
        }
        free(dir);

        if (p[len] == '\0') {
            break;
        }
        p += len + 1;
    }
}

static void add_name(completion_t *result, const char *name, bool is_dir)
{
    strbuf_t buf = {0};
    strbuf_append(&buf, name);
    if (is_dir) {
        strbuf_push(&buf, '/');
    }
    grow_array((void **)&result->names, result->count, &result->cap, sizeof(char *));
    result->names[result->count++] = strbuf_take(&buf);
}

static bool is_directory(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_program(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

static int compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// длина общего начала всех вариантов
static size_t common_length(const completion_t *result)
{
    size_t len = strlen(result->names[0]);
    for (size_t i = 1; i < result->count; i++) {
        size_t same = 0;
        while (same < len && result->names[i][same] == result->names[0][same]) {
            same++;
        }
        len = same;
    }
    return len;
}
