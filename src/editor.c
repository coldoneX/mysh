// editor.c: редактор строки. Сделан на основе моего terminal.c.
// Строка лежит в strbuf_t, cursor это позиция в ней. После изменения
// перерисовываем строку от курсора до конца и возвращаем курсор назад
// escape-последовательностью \x1b[<n>D.

#include "editor.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "signals.h"
#include "util.h"

// Коды клавиш: 0..255 обычные байты, дальше стрелки и прочее.
enum {
    KEY_CTRL_C = 0x03,
    KEY_CTRL_D = 0x04,
    KEY_BACKSPACE_CTRL_H = 0x08,
    KEY_ENTER = '\n',
    KEY_ESCAPE = 0x1b,
    KEY_DELETE_CHAR = 0x7f,  // так Backspace приходит почти во всех терминалах
    KEY_FIRST_PRINTABLE = 0x20,
    KEY_LAST_PRINTABLE = 0x7e,

    KEY_EOF = -1,        // конец ввода
    KEY_INTERRUPT = -2,  // Ctrl-C (пришёл SIGINT)
    KEY_LEFT = 256,      // ESC [ D
    KEY_RIGHT,           // ESC [ C
    KEY_UNKNOWN,         // другие ESC-последовательности, их пропускаем
};

enum {
    ESCAPE_TIMEOUT_MS = 50,  // сколько ждать продолжения после ESC
    CSI_FINAL_MIN = 0x40,    // ESC [ ... заканчивается байтом из 0x40..0x7e
    CSI_FINAL_MAX = 0x7e,
    MOVE_TEXT_SIZE = 32,  // под строку "\x1b[<n>D"
};

typedef struct {
    strbuf_t text;
    size_t cursor;  // от 0 до text.len
} line_t;

static int read_key(int fd);
static int read_escape(int fd);
static int read_byte(int fd, int timeout_ms);
static void insert_char(line_t *line, char c);
static void delete_before_cursor(line_t *line);
static void redraw_tail(const line_t *line, size_t erase);
static void move_left(size_t count);
static void write_text(const char *text, size_t len);
static void write_str(const char *text);

edit_status_t editor_read_line(terminal_t *terminal, const char *prompt, char **result)
{
    line_t line = {0};

    terminal_set_raw(terminal, true);
    signals_take_sigint();  // старый Ctrl-C не должен сбросить новую строку
    write_str(prompt);

    for (;;) {
        int key = read_key(terminal->fd);

        if (key == KEY_ENTER) {
            write_str("\n");
            *result = strbuf_take(&line.text);
            return EDIT_OK;
        }
        if (key == KEY_CTRL_C || key == KEY_INTERRUPT) {
            write_str("^C\n");
            strbuf_free(&line.text);
            return EDIT_INTERRUPT;
        }
        if (key == KEY_EOF || (key == KEY_CTRL_D && line.text.len == 0)) {
            strbuf_free(&line.text);
            return EDIT_EOF;
        }

        if (key == KEY_LEFT && line.cursor > 0) {
            line.cursor--;
            write_str("\x1b[D");
        } else if (key == KEY_RIGHT && line.cursor < line.text.len) {
            line.cursor++;
            write_str("\x1b[C");
        } else if (key == KEY_DELETE_CHAR || key == KEY_BACKSPACE_CTRL_H) {
            delete_before_cursor(&line);
        } else if (key >= KEY_FIRST_PRINTABLE && key <= KEY_LAST_PRINTABLE) {
            insert_char(&line, (char)key);
        }
        // всё остальное (Ctrl-\, Ctrl-Z и т.п.) просто пропускаем
    }
}

// Прочитать клавишу. Ctrl-C сюда приходит не байтом, а сигналом SIGINT
// (ISIG включён), тогда возвращаем KEY_INTERRUPT.
static int read_key(int fd)
{
    int byte = read_byte(fd, -1);
    if (byte == KEY_ESCAPE) {
        return read_escape(fd);
    }
    return byte;
}

// После ESC: ESC [ D и ESC [ C это стрелки. Другие последовательности
// дочитываем до конца и пропускаем. Если после ESC ничего не пришло,
// тоже пропускаем, долго не ждём.
static int read_escape(int fd)
{
    int next = read_byte(fd, ESCAPE_TIMEOUT_MS);
    if (next != '[') {
        return (next < 0 && next != KEY_EOF) ? next : KEY_UNKNOWN;
    }

    int final = read_byte(fd, ESCAPE_TIMEOUT_MS);
    while (final >= 0 && (final < CSI_FINAL_MIN || final > CSI_FINAL_MAX)) {
        final = read_byte(fd, ESCAPE_TIMEOUT_MS);
    }
    if (final == 'D') {
        return KEY_LEFT;
    }
    if (final == 'C') {
        return KEY_RIGHT;
    }
    return (final == KEY_INTERRUPT) ? KEY_INTERRUPT : KEY_UNKNOWN;
}

// Прочитать один байт. timeout_ms < 0 значит ждать сколько угодно,
// по таймауту KEY_UNKNOWN. Ждём через signals_wait_readable, чтобы
// не пропустить Ctrl-C.
static int read_byte(int fd, int timeout_ms)
{
    for (;;) {
        switch (signals_wait_readable(fd, timeout_ms)) {
            case WAIT_READY:
                break;
            case WAIT_TIMEOUT:
                return KEY_UNKNOWN;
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

// Вставка символа под курсор, остаток строки сдвигается вправо.
static void insert_char(line_t *line, char c)
{
    strbuf_push(&line->text, c);  // чтобы в буфере было место ещё под один символ
    memmove(line->text.data + line->cursor + 1, line->text.data + line->cursor,
            line->text.len - 1 - line->cursor);
    line->text.data[line->cursor] = c;
    line->cursor++;

    // печатаем символ и остаток строки, курсор возвращаем
    write_text(line->text.data + line->cursor - 1, 1);
    redraw_tail(line, 0);
}

static void delete_before_cursor(line_t *line)
{
    if (line->cursor == 0) {
        return;
    }
    memmove(line->text.data + line->cursor - 1, line->text.data + line->cursor,
            line->text.len - line->cursor);
    line->text.len--;
    line->cursor--;

    write_str("\x1b[D");
    redraw_tail(line, 1);
}

// Перерисовать строку от курсора до конца. Если erase > 0, ещё стереть
// хвост после неё (\x1b[K). Потом вернуть курсор на место.
static void redraw_tail(const line_t *line, size_t erase)
{
    size_t tail = line->text.len - line->cursor;

    write_text(line->text.data + line->cursor, tail);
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

// Записать всё в stderr. write может записать не всё или прерваться (EINTR).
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
