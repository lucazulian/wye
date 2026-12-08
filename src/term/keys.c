#include "term/keys.h"

#include "platform/window.h"

#include <stdio.h>

u32 term_encode_key(u32 key, u32 mods, bool app_cursor, char out[TERM_KEY_MAX]) {
    bool shift = mods & MOD_SHIFT, alt = mods & MOD_ALT, ctrl = mods & MOD_CTRL;
    u32 m = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    u32 n = 0;
    // Arrows, Home, End: a letter. Others: a number and a tilde.
    char letter = 0;
    u32 number = 0;
    switch (key) {
    case KEY_UP:
        letter = 'A';
        break;
    case KEY_DOWN:
        letter = 'B';
        break;
    case KEY_RIGHT:
        letter = 'C';
        break;
    case KEY_LEFT:
        letter = 'D';
        break;
    case KEY_HOME:
        letter = 'H';
        break;
    case KEY_END:
        letter = 'F';
        break;
    case KEY_DELETE:
        number = 3;
        break;
    case KEY_PAGE_UP:
        number = 5;
        break;
    case KEY_PAGE_DOWN:
        number = 6;
        break;
    case KEY_ENTER:
    case KEY_ESCAPE:
    case KEY_BACKSPACE:
    case KEY_TAB:
        if (key == KEY_TAB && shift) return (u32)snprintf(out, TERM_KEY_MAX, "\x1b[Z");
        if (alt) out[n++] = 0x1b;
        out[n++] = key == KEY_ENTER       ? '\r'
                   : key == KEY_ESCAPE    ? 0x1b
                   : key == KEY_BACKSPACE ? (ctrl ? 0x08 : 0x7f)
                                          : '\t';
        return n;
    default:
        break;
    }
    if (letter) {
        // Word motion the way shells understand it.
        if (m == 3 && (letter == 'C' || letter == 'D'))
            return (u32)snprintf(out, TERM_KEY_MAX, "\x1b%c", letter == 'C' ? 'f' : 'b');
        if (m > 1) return (u32)snprintf(out, TERM_KEY_MAX, "\x1b[1;%u%c", m, letter);
        return (u32)snprintf(out, TERM_KEY_MAX, "\x1b%c%c", app_cursor ? 'O' : '[', letter);
    }
    if (key >= KEY_F1 && key <= KEY_F4) {
        char c = (char)('P' + (key - KEY_F1));
        if (m > 1) return (u32)snprintf(out, TERM_KEY_MAX, "\x1b[1;%u%c", m, c);
        return (u32)snprintf(out, TERM_KEY_MAX, "\x1bO%c", c);
    }
    if (key >= KEY_F5 && key <= KEY_F12) {
        static const u8 codes[] = {15, 17, 18, 19, 20, 21, 23, 24};
        number = codes[key - KEY_F5];
    }
    if (number) {
        if (m > 1) return (u32)snprintf(out, TERM_KEY_MAX, "\x1b[%u;%u~", number, m);
        return (u32)snprintf(out, TERM_KEY_MAX, "\x1b[%u~", number);
    }
    if (key < 32 || key > 126) return 0;
    if (ctrl) {
        char c = 0;
        bool known = true;
        if (key >= 'a' && key <= 'z')
            c = (char)(key - 'a' + 1);
        else if (key >= '[' && key <= '_')
            c = (char)(key - '@');
        else if (key == ' ' || key == '2')
            c = 0;
        else if (key == '/' || key == '-')
            c = 0x1f;
        else
            known = false;
        if (!known) return 0;
        if (alt) out[n++] = 0x1b;
        out[n++] = c;
        return n;
    }
#ifndef __APPLE__
    // On macOS Option types characters of its own.
    if (alt) {
        out[n++] = 0x1b;
        out[n++] = (char)(shift && key >= 'a' && key <= 'z' ? key - 32 : key);
        return n;
    }
#endif
    return 0;
}

u32 term_encode_mouse(u32 button, bool press, u32 mods, u32 col, u32 row, bool sgr, char out[32]) {
    u32 b =
        button | (mods & MOD_SHIFT ? 4 : 0) | (mods & MOD_ALT ? 8 : 0) | (mods & MOD_CTRL ? 16 : 0);
    if (sgr)
        return (u32)snprintf(out, 32, "\x1b[<%u;%u;%u%c", b, col + 1, row + 1, press ? 'M' : 'm');
    if (col > 222 || row > 222) return 0; // the old form cannot say it
    if (!press) b |= 3;
    out[0] = 0x1b, out[1] = '[', out[2] = 'M';
    out[3] = (char)(32 + b), out[4] = (char)(33 + col), out[5] = (char)(33 + row);
    return 6;
}
