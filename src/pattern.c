// Шаблон делим по /. Кусок без * ? [ просто приписываем к пути, а для куска
// с шаблоном открываем каталог и проверяем каждое имя.

#include "pattern.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "util.h"

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} list_t;

static const char *bracket_end(const char *open);
static bool in_brackets(const char *open, const char *close, unsigned char c);
static unsigned char read_set_char(const char **p);
static bool has_wildcards(const char *pattern, size_t len);
static void walk(const char *pattern, const char *path, list_t *found);
static void walk_directory(const char *part, const char *sep, size_t slashes, const char *path,
                           list_t *found);
static char *join(const char *path, const char *name, size_t name_len, bool unescape);
static bool exists(const char *path, bool dir_only);
static bool is_directory(const char *path);
static void add(list_t *found, char *path);
static int compare(const void *a, const void *b);

bool pattern_match(const char *pattern, const char *name)
{
    const char *p = pattern;
    const char *n = name;

    while (*p != '\0') {
        if (*p == '*') {
            while (*p == '*') {
                p++;  // несколько * подряд это одна *
            }
            // * совпадает с любым числом символов, перебираем
            for (const char *rest = n;; rest++) {
                if (pattern_match(p, rest)) {
                    return true;
                }
                if (*rest == '\0') {
                    return false;
                }
            }
        }
        if (*n == '\0') {
            return false;
        }

        const char *close = (*p == '[') ? bracket_end(p) : NULL;
        if (*p == '?') {
            p++;
        } else if (close != NULL) {
            if (!in_brackets(p, close, (unsigned char)*n)) {
                return false;
            }
            p = close + 1;
        } else {
            if (*p == '\\' && p[1] != '\0') {
                p++;
            }
            if (*p != *n) {
                return false;
            }
            p++;
        }
        n++;
    }
    return *n == '\0';
}

void pattern_expand(const char *pattern, char ***matches, size_t *count)
{
    list_t found = {0};

    // начальные / оставляем как написаны
    size_t slashes = strspn(pattern, "/");
    char *root = xmalloc(slashes + 1);
    memcpy(root, pattern, slashes);
    root[slashes] = '\0';
    walk(pattern + slashes, root, &found);
    free(root);

    if (found.count > 1) {
        qsort(found.items, found.count, sizeof(char *), compare);
    }
    *matches = found.items;
    *count = found.count;
}

void pattern_free(char **matches, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        free(matches[i]);
    }
    free(matches);
}

// где закрывается [ ... ]. Если не закрывается, то [ просто символ.
// ] сразу после [ или [! входит в набор
static const char *bracket_end(const char *open)
{
    const char *p = open + 1;
    if (*p == '!' || *p == '^') {
        p++;
    }
    if (*p == ']') {
        p++;
    }
    while (*p != '\0' && *p != ']') {
        p += (*p == '\\' && p[1] != '\0') ? 2 : 1;
    }
    return (*p == ']') ? p : NULL;
}

static bool in_brackets(const char *open, const char *close, unsigned char c)
{
    const char *p = open + 1;
    bool negate = (*p == '!' || *p == '^');
    if (negate) {
        p++;
    }

    bool found = false;
    while (p < close) {
        unsigned char low = read_set_char(&p);
        unsigned char high = low;
        if (*p == '-' && p + 1 < close) {
            p++;
            high = read_set_char(&p);
        }
        if (low <= c && c <= high) {
            found = true;
        }
    }
    return found != negate;
}

static unsigned char read_set_char(const char **p)
{
    if (**p == '\\' && (*p)[1] != '\0') {
        (*p)++;
    }
    return (unsigned char)*(*p)++;
}

static bool has_wildcards(const char *pattern, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = pattern[i];
        if (c == '\\') {
            i++;
        } else if (c == '*' || c == '?') {
            return true;
        } else if (c == '[') {
            const char *close = bracket_end(pattern + i);
            if (close != NULL && close < pattern + len) {
                return true;
            }
        }
    }
    return false;
}

// path это уже собранное начало пути, pattern то, что осталось
static void walk(const char *pattern, const char *path, list_t *found)
{
    const char *slash = strchr(pattern, '/');
    size_t part_len = (slash != NULL) ? (size_t)(slash - pattern) : strlen(pattern);

    const char *rest = pattern + part_len;
    while (*rest == '/') {
        rest++;
    }
    bool dir_only = (slash != NULL && *rest == '\0');  // в конце /, нужны только каталоги
    size_t slashes = (size_t)(rest - pattern) - part_len;

    char *part = xmalloc(part_len + 1);
    memcpy(part, pattern, part_len);
    part[part_len] = '\0';

    if (has_wildcards(part, part_len)) {
        walk_directory(part, pattern + part_len, slashes, path, found);
    } else {
        char *next = join(path, part, part_len, true);
        if (*rest != '\0') {
            strbuf_t with_slash = {0};
            strbuf_append(&with_slash, next);
            strbuf_append_n(&with_slash, pattern + part_len, slashes);
            char *dir = strbuf_take(&with_slash);
            walk(rest, dir, found);
            free(dir);
        } else if (exists(next, dir_only)) {
            add(found, xstrdup(next));
        }
        free(next);
    }
    free(part);
}

// sep указывает на / после этого куска, их slashes штук
static void walk_directory(const char *part, const char *sep, size_t slashes, const char *path,
                           list_t *found)
{
    const char *rest = sep + slashes;
    bool dir_only = (slashes > 0 && *rest == '\0');

    DIR *dir = opendir(path[0] != '\0' ? path : ".");
    if (dir == NULL) {
        return;  // каталога нет или нельзя читать
    }

    // скрытые файлы только при явной точке в шаблоне
    bool dot_allowed = (part[0] == '.' || (part[0] == '\\' && part[1] == '.'));

    for (struct dirent *entry = readdir(dir); entry != NULL; entry = readdir(dir)) {
        const char *name = entry->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        if ((name[0] == '.' && !dot_allowed) || !pattern_match(part, name)) {
            continue;
        }

        char *next = join(path, name, strlen(name), false);
        if (*rest != '\0' || dir_only) {
            if (is_directory(next)) {
                strbuf_t with_slash = {0};
                strbuf_append(&with_slash, next);
                // в конце одна /, как в bash
                strbuf_append_n(&with_slash, sep, dir_only ? 1 : slashes);
                char *sub = strbuf_take(&with_slash);
                if (*rest != '\0') {
                    walk(rest, sub, found);
                    free(sub);
                } else {
                    add(found, sub);
                }
            }
        } else {
            add(found, xstrdup(next));
        }
        free(next);
    }
    closedir(dir);
}

static char *join(const char *path, const char *name, size_t name_len, bool unescape)
{
    strbuf_t buf = {0};
    strbuf_append(&buf, path);
    for (size_t i = 0; i < name_len; i++) {
        if (unescape && name[i] == '\\' && i + 1 < name_len) {
            i++;
        }
        strbuf_push(&buf, name[i]);
    }
    return strbuf_take(&buf);
}

static bool exists(const char *path, bool dir_only)
{
    struct stat st;
    if (lstat(path, &st) < 0) {
        return false;
    }
    return !dir_only || is_directory(path);
}

static bool is_directory(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void add(list_t *found, char *path)
{
    grow_array((void **)&found->items, found->count, &found->cap, sizeof(char *));
    found->items[found->count++] = path;
}

// strcmp сравнивает как unsigned char, получается порядок LC_ALL=C
static int compare(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}
