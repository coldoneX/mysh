// expand.c: раскрытие слов в аргументы.

#include "expand.h"

#include <stdlib.h>

char **expand_words(const word_t *words, size_t count, size_t *argc)
{
    char **argv = xcalloc(count + 1, sizeof(char *));  // +1 под NULL в конце

    for (size_t i = 0; i < count; i++) {
        argv[i] = expand_word(&words[i]);
    }
    *argc = count;
    return argv;
}

char *expand_word(const word_t *word)
{
    strbuf_t text = {0};
    for (size_t i = 0; i < word->count; i++) {
        strbuf_append(&text, word->parts[i].text);
    }
    return strbuf_take(&text);
}

void expand_free(char **argv)
{
    if (argv == NULL) {
        return;
    }
    for (size_t i = 0; argv[i] != NULL; i++) {
        free(argv[i]);
    }
    free(argv);
}
