// util.h: общие функции для всех модулей.
// x-версии malloc/realloc/calloc/strdup при нехватке памяти пишут ошибку
// и завершают программу, чтобы не проверять NULL после каждого вызова.
// strbuf_t это строка, которая растёт по мере добавления символов.

#ifndef MYSH_UTIL_H
#define MYSH_UTIL_H

#include <stddef.h>

typedef struct {
    char *data;  // NULL, пока ничего не добавили
    size_t len;
    size_t cap;
} strbuf_t;

void *xmalloc(size_t size);
void *xrealloc(void *ptr, size_t size);
void *xcalloc(size_t count, size_t size);
char *xstrdup(const char *text);

// Расширить массив *items, если в нём не осталось места под ещё один элемент.
void grow_array(void **items, size_t count, size_t *cap, size_t item_size);

// fflush(NULL), при ошибке пишет "mysh: write: ...".
void flush_all(void);

void strbuf_push(strbuf_t *buf, char c);
void strbuf_append(strbuf_t *buf, const char *text);
void strbuf_append_n(strbuf_t *buf, const char *text, size_t len);

// Забрать текст как обычную строку (не NULL), буфер после этого пустой.
char *strbuf_take(strbuf_t *buf);
void strbuf_free(strbuf_t *buf);

#endif  // MYSH_UTIL_H
