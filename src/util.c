// util.c: выделение памяти и strbuf_t.

#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    INITIAL_CAPACITY = 16,  // размер массива при первом выделении
    GROWTH_FACTOR = 2,      // при нехватке места размер удваивается
};

[[noreturn]] static void out_of_memory(void);

void *xmalloc(size_t size)
{
    void *ptr = malloc(size == 0 ? 1 : size);
    if (ptr == NULL) {
        out_of_memory();
    }
    return ptr;
}

void *xrealloc(void *ptr, size_t size)
{
    void *result = realloc(ptr, size == 0 ? 1 : size);
    if (result == NULL) {
        out_of_memory();
    }
    return result;
}

void *xcalloc(size_t count, size_t size)
{
    void *ptr = calloc(count == 0 ? 1 : count, size == 0 ? 1 : size);
    if (ptr == NULL) {
        out_of_memory();
    }
    return ptr;
}

char *xstrdup(const char *text)
{
    size_t len = strlen(text);
    char *copy = xmalloc(len + 1);
    memcpy(copy, text, len + 1);
    return copy;
}

void grow_array(void **items, size_t count, size_t *cap, size_t item_size)
{
    if (count < *cap) {
        return;
    }
    size_t new_cap = (*cap == 0) ? INITIAL_CAPACITY : *cap * GROWTH_FACTOR;
    *items = xrealloc(*items, new_cap * item_size);
    *cap = new_cap;
}

void flush_all(void)
{
    if (fflush(NULL) != 0) {
        fprintf(stderr, "mysh: write: %s\n", strerror(errno));
        clearerr(stdout);
    }
}

void strbuf_push(strbuf_t *buf, char c)
{
    // +1 под '\0', его добавит strbuf_take
    if (buf->len + 1 >= buf->cap) {
        size_t new_cap = (buf->cap == 0) ? INITIAL_CAPACITY : buf->cap * GROWTH_FACTOR;
        buf->data = xrealloc(buf->data, new_cap);
        buf->cap = new_cap;
    }
    buf->data[buf->len++] = c;
}

void strbuf_append(strbuf_t *buf, const char *text)
{
    strbuf_append_n(buf, text, strlen(text));
}

void strbuf_append_n(strbuf_t *buf, const char *text, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        strbuf_push(buf, text[i]);
    }
}

char *strbuf_take(strbuf_t *buf)
{
    strbuf_push(buf, '\0');
    char *result = buf->data;
    *buf = (strbuf_t){0};
    return result;
}

void strbuf_free(strbuf_t *buf)
{
    free(buf->data);
    *buf = (strbuf_t){0};
}

static void out_of_memory(void)
{
    fputs("mysh: malloc: Cannot allocate memory\n", stderr);
    exit(EXIT_FAILURE);
}
