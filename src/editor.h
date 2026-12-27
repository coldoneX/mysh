// editor.h: редактор строки для интерактивного режима.
// Терминал в raw mode, поэтому символы приходят сразу и без эха, строку
// рисуем сами. Что умеет:
//   обычный символ вставляется под курсор
//   стрелки влево/вправо, Backspace, Enter
//   Ctrl-C сбрасывает строку, Ctrl-D на пустой строке это выход
//   стрелки вверх/вниз и Ctrl-R для истории
//   Home/Ctrl-A, End/Ctrl-E, Delete, Ctrl-W, Ctrl-U, Ctrl-K, Ctrl-L
//   Tab дополняет слово, второй Tab показывает варианты

#ifndef MYSH_EDITOR_H
#define MYSH_EDITOR_H

#include "history.h"
#include "terminal.h"

// поля могут быть NULL
typedef struct {
    const history_t *history;
    const char *path;  // для Tab
} editor_context_t;

typedef enum {
    EDIT_OK,         // строка введена (может быть пустой)
    EDIT_EOF,        // Ctrl-D на пустой строке или ввод закончился
    EDIT_INTERRUPT,  // нажали Ctrl-C
} edit_status_t;

edit_status_t editor_read_line(terminal_t *terminal, const editor_context_t *context,
                               const char *prompt, char **line);

#endif
