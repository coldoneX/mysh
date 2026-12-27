#include "editor.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "complete.h"
#include "signals.h"
#include "util.h"

// Коды клавиш: 0-255 обычные байты, дальше стрелки и прочее.
enum {
    KEY_CTRL_A = 0x01,
    KEY_CTRL_C = 0x03,
    KEY_CTRL_D = 0x04,
    KEY_CTRL_E = 0x05,
    KEY_TAB = '\t',
    KEY_BACKSPACE_CTRL_H = 0x08,
    KEY_ENTER = '\n',
    KEY_CTRL_K = 0x0b,
    KEY_CTRL_L = 0x0c,
    KEY_CTRL_R = 0x12,
    KEY_CTRL_U = 0x15,
    KEY_CTRL_W = 0x17,
    KEY_ESCAPE = 0x1b,
    KEY_DELETE_CHAR = 0x7f,  // так Backspace приходит почти во всех терминалах
    KEY_FIRST_PRINTABLE = 0x20,
    KEY_LAST_PRINTABLE = 0x7e,

    KEY_EOF = -1,        // конец ввода
    KEY_INTERRUPT = -2,  // Ctrl-C (пришёл SIGINT)
    KEY_TIMEOUT = -3,    // за ESC ничего не пришло
    KEY_LEFT = 256,      // ESC [ D
    KEY_RIGHT,           // ESC [ C
    KEY_UP,              // ESC [ A
    KEY_DOWN,            // ESC [ B
    KEY_HOME,            // ESC [ H, ESC [ 1 ~, ESC O H
    KEY_END,             // ESC [ F, ESC [ 4 ~, ESC O F
    KEY_DELETE,          // ESC [ 3 ~
    KEY_ESCAPE_ALONE,    // просто Esc
    KEY_UNKNOWN,         // остальные последовательности
};

enum {
    ESCAPE_TIMEOUT_MS = 50,  // сколько ждать продолжения после ESC
    CSI_FINAL_MIN = 0x40,
    CSI_FINAL_MAX = 0x7e,
    MOVE_TEXT_SIZE = 32,
    CSI_PARAM_HOME = 1,
    CSI_PARAM_HOME_ALT = 7,
    CSI_PARAM_DELETE = 3,
    CSI_PARAM_END = 4,
    CSI_PARAM_END_ALT = 8,
    DECIMAL_BASE = 10,
};

typedef struct {
    strbuf_t text;
    size_t cursor;  // от 0 до text.len
    const char *prompt;
    const history_t *history;
    const char *path;  // PATH для Tab
    size_t hist_pos;   // номер строки истории, count - новая строка
    char *saved;       // набранная строка до перехода в историю
    bool tab_again;    // следующий Tab покажет варианты
} editor_t;

typedef enum {
    SEARCH_ACCEPT,  // Enter
    SEARCH_EDIT,    // Esc или стрелка
} search_result_t;

static int read_key(int fd);
static int read_escape(int fd);
static int read_byte(int fd, int timeout_ms);
static search_result_t search_history(editor_t *ed, int fd);
static void draw_search(const char *query, const char *found);
static const char *as_string(strbuf_t *buf);
static void history_move(editor_t *ed, bool up);
static void complete_word(editor_t *ed);
static void show_variants(const editor_t *ed, const completion_t *variants);
static void set_text(editor_t *ed, const char *text);
static char *copy_text(const editor_t *ed);
static void insert_char(editor_t *ed, char c);
static void delete_before_cursor(editor_t *ed);
static void delete_range(editor_t *ed, size_t from, size_t to);
static size_t word_start(const editor_t *ed);
static void redraw_line(const editor_t *ed);
static void redraw_tail(const editor_t *ed, size_t erase);
static void move_left(size_t count);
static void write_text(const char *text, size_t len);
static void write_str(const char *text);

edit_status_t editor_read_line(terminal_t *terminal, const editor_context_t *context,
                               const char *prompt, char **result)
{
    const history_t *history = context->history;
    editor_t ed = {.prompt = prompt, .history = history, .path = context->path};
    ed.hist_pos = (history != NULL) ? history->count : 0;
    edit_status_t status = EDIT_OK;

    terminal_set_raw(terminal, true);
    signals_take_sigint();  // старый Ctrl-C не должен сбросить новую строку
    write_str(prompt);

    for (;;) {
        int key = read_key(terminal->fd);

        if (key == KEY_CTRL_R && history != NULL) {
            if (search_history(&ed, terminal->fd) == SEARCH_ACCEPT) {
                key = KEY_ENTER;
            } else {
                continue;
            }
        }
        if (key == KEY_ENTER) {
            write_str("\n");
            *result = strbuf_take(&ed.text);
            break;
        }
        if (key == KEY_CTRL_C || key == KEY_INTERRUPT) {
            write_str("^C\n");
            status = EDIT_INTERRUPT;
            break;
        }
        if (key == KEY_EOF || (key == KEY_CTRL_D && ed.text.len == 0)) {
            status = EDIT_EOF;
            break;
        }

        if (key != KEY_TAB) {
            ed.tab_again = false;
        }

        switch (key) {
            case KEY_TAB:
                complete_word(&ed);
                break;
            case KEY_LEFT:
                if (ed.cursor > 0) {
                    ed.cursor--;
                    write_str("\x1b[D");
                }
                break;
            case KEY_RIGHT:
                if (ed.cursor < ed.text.len) {
                    ed.cursor++;
                    write_str("\x1b[C");
                }
                break;
            case KEY_HOME:
            case KEY_CTRL_A:
                move_left(ed.cursor);
                ed.cursor = 0;
                break;
            case KEY_END:
            case KEY_CTRL_E:
                if (ed.cursor < ed.text.len) {
                    write_text(ed.text.data + ed.cursor, ed.text.len - ed.cursor);
                    ed.cursor = ed.text.len;
                }
                break;
            case KEY_UP:
            case KEY_DOWN:
                history_move(&ed, key == KEY_UP);
                break;
            case KEY_DELETE_CHAR:
            case KEY_BACKSPACE_CTRL_H:
                delete_before_cursor(&ed);
                break;
            case KEY_DELETE:
            case KEY_CTRL_D:  // на непустой строке удаляет символ
                if (ed.cursor < ed.text.len) {
                    delete_range(&ed, ed.cursor, ed.cursor + 1);
                }
                break;
            case KEY_CTRL_W:
                delete_range(&ed, word_start(&ed), ed.cursor);
                break;
            case KEY_CTRL_U:
                delete_range(&ed, 0, ed.cursor);
                break;
            case KEY_CTRL_K:
                delete_range(&ed, ed.cursor, ed.text.len);
                break;
            case KEY_CTRL_L:
                write_str("\x1b[H\x1b[2J");  // очистка экрана
                redraw_line(&ed);
                break;
            default:
                if (key >= KEY_FIRST_PRINTABLE && key <= KEY_LAST_PRINTABLE) {
                    insert_char(&ed, (char)key);
                }
                // всё остальное (Ctrl-\, Ctrl-Z и т.п.) просто пропускаем
                break;
        }
    }

    if (status != EDIT_OK) {
        strbuf_free(&ed.text);
    }
    free(ed.saved);
    return status;
}

// Прочитать клавишу

static int read_key(int fd)
{
    int byte = read_byte(fd, -1);
    if (byte == KEY_ESCAPE) {
        return read_escape(fd);
    }
    return byte;
}

// ESC [ <число> <буква> или ESC O <буква>. Без продолжения это просто Esc
static int read_escape(int fd)
{
    int next = read_byte(fd, ESCAPE_TIMEOUT_MS);
    if (next == KEY_TIMEOUT) {
        return KEY_ESCAPE_ALONE;
    }
    if (next == 'O') {
        int final = read_byte(fd, ESCAPE_TIMEOUT_MS);
        return (final == 'H') ? KEY_HOME : (final == 'F') ? KEY_END : KEY_UNKNOWN;
    }
    if (next != '[') {
        return (next == KEY_INTERRUPT || next == KEY_EOF) ? next : KEY_UNKNOWN;
    }

    int param = 0;
    int final = read_byte(fd, ESCAPE_TIMEOUT_MS);
    while (final >= '0' && final <= '9') {
        param = param * DECIMAL_BASE + (final - '0');
        final = read_byte(fd, ESCAPE_TIMEOUT_MS);
    }
    while (final >= 0 && (final < CSI_FINAL_MIN || final > CSI_FINAL_MAX)) {
        final = read_byte(fd, ESCAPE_TIMEOUT_MS);  // остальное пропускаем
    }

    switch (final) {
        case 'A':
            return KEY_UP;
        case 'B':
            return KEY_DOWN;
        case 'C':
            return KEY_RIGHT;
        case 'D':
            return KEY_LEFT;
        case 'H':
            return KEY_HOME;
        case 'F':
            return KEY_END;
        case '~':
            if (param == CSI_PARAM_HOME || param == CSI_PARAM_HOME_ALT) {
                return KEY_HOME;
            }
            if (param == CSI_PARAM_END || param == CSI_PARAM_END_ALT) {
                return KEY_END;
            }
            return (param == CSI_PARAM_DELETE) ? KEY_DELETE : KEY_UNKNOWN;
        case KEY_INTERRUPT:
            return KEY_INTERRUPT;
        default:
            return KEY_UNKNOWN;
    }
}

// Прочитать один байт. timeout_ms < 0 это ждать сколько угодно
static int read_byte(int fd, int timeout_ms)
{
    for (;;) {
        switch (signals_wait_readable(fd, timeout_ms)) {
            case WAIT_READY:
                break;
            case WAIT_TIMEOUT:
                return KEY_TIMEOUT;
            case WAIT_INTERRUPTED:
                return KEY_INTERRUPT;
            case WAIT_ERROR:
                return KEY_EOF;
        }

        unsigned char byte;
        ssize_t got = read(fd, &byte, 1);
        if (got == 1) {
            return byte;
        }
        if (got < 0 && errno == EINTR) {
            continue;  // данные остались, читаем ещё раз
        }
        if (got < 0) {
            fprintf(stderr, "mysh: read: %s\n", strerror(errno));
        }
        return KEY_EOF;
    }
}

// Ctrl-R поиск по истории назад, повторный Ctrl-R ищет дальше
static search_result_t search_history(editor_t *ed, int fd)
{
    strbuf_t query = {0};
    char *original = copy_text(ed);  // на случай отмены
    size_t match = ed->history->count;
    const char *found = "";
    search_result_t result = SEARCH_EDIT;

    for (;;) {
        draw_search(as_string(&query), found);
        int key = read_key(fd);
        size_t before = match;

        if (key == KEY_ENTER || key == KEY_ESCAPE_ALONE || key == KEY_LEFT || key == KEY_RIGHT ||
            key == KEY_UP || key == KEY_DOWN) {
            set_text(ed, (found[0] != '\0') ? found : original);
            result = (key == KEY_ENTER) ? SEARCH_ACCEPT : SEARCH_EDIT;
            break;
        }
        if (key == KEY_CTRL_C || key == KEY_INTERRUPT || key == KEY_EOF) {
            set_text(ed, original);  // отмена
            break;
        }

        if (key == KEY_DELETE_CHAR || key == KEY_BACKSPACE_CTRL_H) {
            if (query.len > 0) {
                query.len--;
            }
            before = ed->history->count;  // запрос изменился, ищем с конца
        } else if (key >= KEY_FIRST_PRINTABLE && key <= KEY_LAST_PRINTABLE) {
            strbuf_push(&query, (char)key);
            before = match + 1;
        } else if (key != KEY_CTRL_R) {
            continue;
        }

        size_t index;
        if (query.len > 0 && history_find(ed->history, as_string(&query), before, &index)) {
            match = index;
            found = ed->history->entries[index];
        }
    }

    free(original);
    strbuf_free(&query);
    return result;
}

// strbuf с '\0' на конце, длина не меняется
static const char *as_string(strbuf_t *buf)
{
    strbuf_push(buf, '\0');
    buf->len--;
    return buf->data;
}

static void draw_search(const char *query, const char *found)
{
    write_str("\r(reverse-i-search)'");
    write_str(query);
    write_str("': ");
    write_str(found);
    write_str("\x1b[K");
}

// стрелки вверх/вниз, набранная строка сохраняется в saved
static void history_move(editor_t *ed, bool up)
{
    const history_t *history = ed->history;
    if (history == NULL || (up && ed->hist_pos == 0) || (!up && ed->hist_pos >= history->count)) {
        return;
    }
    if (ed->hist_pos == history->count) {
        free(ed->saved);
        ed->saved = copy_text(ed);
    }

    ed->hist_pos = up ? ed->hist_pos - 1 : ed->hist_pos + 1;
    if (ed->hist_pos == history->count) {
        set_text(ed, ed->saved);
    } else {
        set_text(ed, history->entries[ed->hist_pos]);
    }
}

// Tab: дописывает общее начало вариантов, второй Tab выводит список
static void complete_word(editor_t *ed)
{
    char *line = copy_text(ed);
    completion_t variants;
    completion_find(line, ed->cursor, ed->path, &variants);

    if (variants.count == 0) {
        free(line);
        completion_free(&variants);
        return;
    }

    size_t old_len = ed->cursor - variants.start;
    bool same = strlen(variants.text) == old_len &&
                strncmp(variants.text, line + variants.start, old_len) == 0;
    free(line);
    if (!same) {
        // старое слово заменяется новым
        strbuf_t rebuilt = {0};
        strbuf_append_n(&rebuilt, ed->text.data, variants.start);
        strbuf_append(&rebuilt, variants.text);
        size_t new_cursor = rebuilt.len;
        strbuf_append_n(&rebuilt, ed->text.data + ed->cursor, ed->text.len - ed->cursor);
        strbuf_free(&ed->text);
        ed->text = rebuilt;
        ed->cursor = new_cursor;
        redraw_line(ed);
        ed->tab_again = (variants.count > 1);
    } else if (ed->tab_again && variants.count > 1) {
        show_variants(ed, &variants);
    } else {
        ed->tab_again = true;
    }
    completion_free(&variants);
}

// список под строкой, потом строка заново
static void show_variants(const editor_t *ed, const completion_t *variants)
{
    write_str("\n");
    for (size_t i = 0; i < variants->count; i++) {
        write_str(variants->names[i]);
        write_str((i + 1 < variants->count) ? "  " : "\n");
    }
    redraw_line(ed);
}

// заменяет строку, курсор в конец
static void set_text(editor_t *ed, const char *text)
{
    ed->text.len = 0;
    strbuf_append(&ed->text, text);
    ed->cursor = ed->text.len;
    redraw_line(ed);
}

static char *copy_text(const editor_t *ed)
{
    char *copy = xmalloc(ed->text.len + 1);
    if (ed->text.len > 0) {
        memcpy(copy, ed->text.data, ed->text.len);
    }
    copy[ed->text.len] = '\0';
    return copy;
}

// Вставка символа под курсор, остаток строки сдвигается вправо.
static void insert_char(editor_t *ed, char c)
{
    strbuf_push(&ed->text, c);  // чтобы в буфере было место ещё под один символ
    memmove(ed->text.data + ed->cursor + 1, ed->text.data + ed->cursor,
            ed->text.len - 1 - ed->cursor);
    ed->text.data[ed->cursor] = c;
    ed->cursor++;

    write_text(ed->text.data + ed->cursor - 1, 1);
    redraw_tail(ed, 0);
}

static void delete_before_cursor(editor_t *ed)
{
    if (ed->cursor == 0) {
        return;
    }
    memmove(ed->text.data + ed->cursor - 1, ed->text.data + ed->cursor, ed->text.len - ed->cursor);
    ed->text.len--;
    ed->cursor--;

    write_str("\x1b[D");
    redraw_tail(ed, 1);
}

// удаляет [from, to), курсор на from
static void delete_range(editor_t *ed, size_t from, size_t to)
{
    if (from >= to) {
        return;
    }
    memmove(ed->text.data + from, ed->text.data + to, ed->text.len - to);
    ed->text.len -= to - from;
    ed->cursor = from;
    redraw_line(ed);
}

// для Ctrl-W начало слова перед курсором
static size_t word_start(const editor_t *ed)
{
    size_t pos = ed->cursor;
    while (pos > 0 && ed->text.data[pos - 1] == ' ') {
        pos--;
    }
    while (pos > 0 && ed->text.data[pos - 1] != ' ') {
        pos--;
    }
    return pos;
}

// \r, приглашение, текст, очистка хвоста, курсор на место
static void redraw_line(const editor_t *ed)
{
    write_str("\r");
    write_str(ed->prompt);
    write_text(ed->text.data, ed->text.len);
    write_str("\x1b[K");
    move_left(ed->text.len - ed->cursor);
}

// Перерисовать строку от курсора до конца
static void redraw_tail(const editor_t *ed, size_t erase)
{
    size_t tail = ed->text.len - ed->cursor;

    write_text(ed->text.data + ed->cursor, tail);
    if (erase > 0) {
        write_str("\x1b[K");
    }
    move_left(tail);
}

static void move_left(size_t count)
{
    if (count == 0) {
        return;
    }
    char text[MOVE_TEXT_SIZE];
    snprintf(text, sizeof text, "\x1b[%zuD", count);
    write_str(text);
}

// Записать всё в stderr. write может записать не всё или прерваться (EINTR)
static void write_text(const char *text, size_t len)
{
    while (len > 0) {
        ssize_t written = write(STDERR_FILENO, text, len);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written < 0) {
            return;  // писать некуда, ошибку всё равно не показать
        }
        text += written;
        len -= (size_t)written;
    }
}

static void write_str(const char *text)
{
    write_text(text, strlen(text));
}
