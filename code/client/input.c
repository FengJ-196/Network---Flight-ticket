#include "input.h"
#include <signal.h>
#include <stdio.h>

#ifdef _WIN32
#include <windows.h>
static int console_character(void)
{
    static WCHAR last;
    static unsigned repeats;
    while (!repeats) {
        INPUT_RECORD event;
        DWORD count;
        if (!ReadConsoleInputW(GetStdHandle(STD_INPUT_HANDLE), &event, 1, &count) || !count) return EOF;
        if (event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown) continue;
        last = event.Event.KeyEvent.uChar.UnicodeChar;
        if (last) repeats = event.Event.KeyEvent.wRepeatCount;
    }
    --repeats;
    return last;
}
#else
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

/* Return a UTF-8 character, a control key, or EOF. Ignore navigation keys. */
static int terminal_key(char bytes[4], int *length)
{
    *length = 0;
#ifdef _WIN32
    int ch = console_character();
    if (ch < 32 || ch == 127) return ch;
    WCHAR units[2] = {(WCHAR)ch, 0};
    int count = 1;
    if (ch >= 0xd800 && ch <= 0xdbff) { units[1] = (WCHAR)console_character(); count = 2; }
    *length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, units, count, bytes, 4, NULL, NULL);
#else
    static int pending = EOF;
    unsigned char ch;
    if (pending != EOF) { ch = (unsigned char)pending; pending = EOF; }
    else if (read(STDIN_FILENO, &ch, 1) != 1) return EOF;
    if (ch == 27) {
        struct pollfd input = {STDIN_FILENO, POLLIN, 0};
        if (poll(&input, 1, 40) <= 0) return 27;
        /* ANSI cursor/function keys arrive as ESC [ or ESC O and a final byte. */
        if (read(STDIN_FILENO, &ch, 1) != 1) return 27;
        if (ch != '[' && ch != 'O') { pending = ch; return 27; }
        while (poll(&input, 1, 40) > 0 && read(STDIN_FILENO, &ch, 1) == 1)
            if (ch >= 0x40 && ch <= 0x7e) break;
        return 0;
    }
    if (ch < 32 || ch == 127) return ch;
    bytes[0] = (char)ch;
    *length = 1;
#endif
    return 0;
}

InputResult input_line(const char *prompt, bool secret, Buffer *line)
{
    fputs(prompt, stdout);
    fflush(stdout);
#ifdef _WIN32
    DWORD mode;
    bool terminal = GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
#else
    struct termios mode;
    bool terminal = tcgetattr(STDIN_FILENO, &mode) == 0;
    if (terminal) {
        struct termios raw = mode;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG | IEXTEN);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        terminal = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
    }
#endif
    InputResult result = INPUT_OK;
    int key;
    for (;;) {
        char bytes[4];
        int length = 0;
        if (terminal) key = terminal_key(bytes, &length);
        else {
            key = getchar();
            if (key != EOF && key != '\n') { bytes[0] = (char)key; length = 1; }
        }
        if (key == '\n' || (terminal && key == '\r')) break;
        if (key == EOF || (terminal && (key == 3 || key == 4 || key == 26))) {
            if (terminal || !line->length || ferror(stdin)) result = INPUT_END;
            break;
        }
        if (terminal && key == 27) { result = INPUT_BACK; break; }
        if (terminal && (key == 8 || key == 127) && line->length) {
            do { --line->length; }
            while (line->length && ((unsigned char)line->text[line->length] & 0xc0) == 0x80);
            line->text[line->length] = '\0';
            if (!secret) { fputs("\b \b", stdout); fflush(stdout); }
        }
        if (length) {
            buffer_bytes(line, bytes, (size_t)length);
            if (terminal && !secret) { fwrite(bytes, 1, (size_t)length, stdout); fflush(stdout); }
        }
    }
    if (terminal) {
#ifndef _WIN32
        tcsetattr(STDIN_FILENO, TCSANOW, &mode);
#endif
        putchar('\n');
        if (key == 3) raise(SIGINT);
    } else {
        if (line->length && line->text[line->length - 1] == '\r') line->text[--line->length] = '\0';
        if (line->length == 1 && line->text[0] == 27) result = INPUT_BACK;
    }
    return result;
}

InputResult input_text(const char *label, char *value, size_t capacity)
{
    for (;;) {
        Buffer line = {0};
        InputResult result = input_line(label, false, &line);
        bool fits = !line.failed && line.length < capacity;
        if (fits) snprintf(value, capacity, "%s", line.text ? line.text : "");
        buffer_free(&line);
        if (result != INPUT_OK || fits) return result;
        fputs("Input is too long. Try again.\n", stderr);
    }
}
