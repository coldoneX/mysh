// util.h — общие вспомогательные функции: выделение памяти с проверкой
// и растущая строка (strbuf_t), в которой собирается текст по символу.
//
// При нехватке памяти интерпретатор выводит сообщение и завершается:
// продолжать работу без памяти всё равно нельзя.

#ifndef MYSH_UTIL_H
#define MYSH_UTIL_H

#include <stddef.h>

typedef struct {
    char *data;  // NULL, пока строка пуста
    size_t len;
    size_t cap;
} strbuf_t;

void *xmalloc(size_t size);
void *xrealloc(void *ptr, size_t size);
void *xcalloc(size_t count, size_t size);
char *xstrdup(const char *text);

// Увеличивает массив *items, если в нём нет места для ещё одного элемента.
void grow_array(void **items, size_t count, size_t *cap, size_t item_size);

void strbuf_push(strbuf_t *buf, char c);
void strbuf_append(strbuf_t *buf, const char *text);
void strbuf_append_n(strbuf_t *buf, const char *text, size_t len);

// Отдаёт накопленный текст как C-строку (никогда не NULL) и очищает буфер.
char *strbuf_take(strbuf_t *buf);
void strbuf_free(strbuf_t *buf);

#endif  // MYSH_UTIL_H