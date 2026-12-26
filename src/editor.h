// editor.h: редактор строки для интерактивного режима.
// Терминал в raw mode, поэтому символы приходят сразу и без эха, строку
// рисуем сами. Что умеет:
//   обычный символ вставляется под курсор
//   стрелки влево/вправо, Backspace, Enter
//   Ctrl-C сбрасывает строку, Ctrl-D на пустой строке это выход
//   стрелки вверх/вниз и Ctrl-R для истории
//   Home/Ctrl-A, End/Ctrl-E, Delete, Ctrl-W, Ctrl-U, Ctrl-K, Ctrl-L
// Остальные управляющие клавиши игнорируются.
// Приглашение и сама строка печатаются в stderr через write.

#ifndef MYSH_EDITOR_H
#define MYSH_EDITOR_H

#include "history.h"
#include "terminal.h"

typedef enum {
    EDIT_OK,         // строка введена (может быть пустой)
    EDIT_EOF,        // Ctrl-D на пустой строке или ввод закончился
    EDIT_INTERRUPT,  // нажали Ctrl-C
} edit_status_t;

// Показать prompt и прочитать строку. При EDIT_OK в *line строка без '\n'
// (освободить free). Включает raw, если он ещё не включён, и оставляет его;
// канонический режим потом включит terminal_give.
// history может быть NULL
edit_status_t editor_read_line(terminal_t *terminal, const history_t *history, const char *prompt,
                               char **line);

#endif  // MYSH_EDITOR_H