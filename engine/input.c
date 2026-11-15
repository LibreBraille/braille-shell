#include "input.h"
#include <linux/input.h>
#include <string.h>

void input_reset(InputState *s) { memset(s, 0, sizeof(*s)); }
static void prefix(InputState *s, unsigned source, InputResult *r) {
    r->modifiers |= s->modifiers[source];
    r->number = s->number[source];
    s->modifiers[source] = 0;
    s->number[source] = 0;
}
static void key(InputResult *r, ShellKey k) { r->action = IA_KEY; r->key = k; }
static void review(InputResult *r, ShellReview a) { r->action = IA_REVIEW; r->review = a; }
static void chord(InputState *s, unsigned dots, unsigned source, InputResult *r) {
    switch (dots) {
    case 0: r->action = IA_TEXT; r->value = ' '; break;
    case 0x01: key(r, SK_UP); break;       /* space+1 */
    case 0x08: key(r, SK_DOWN); break;     /* space+4 */
    case 0x04: key(r, SK_LEFT); break;     /* space+3 */
    case 0x20: key(r, SK_RIGHT); break;    /* space+6 */
    case 0x02: review(r, SR_PREVIOUS); break;
    case 0x10: review(r, SR_NEXT); break;
    case 0x06: review(r, SR_PAN_LEFT); break;
    case 0x30: review(r, SR_PAN_RIGHT); break;
    case 0x07: review(r, SR_LIVE); break;  /* space+l */
    case 0x28: key(r, SK_ENTER); break;   /* space+46 */
    case 0x40: key(r, SK_BACKSPACE); break; /* native dot7 */
    case 0x80: key(r, SK_ENTER); break;     /* native dot8 */
    case 0x03: key(r, SK_BACKSPACE); break;
    case 0x18: key(r, SK_TAB); break;
    case 0x11: key(r, SK_ESCAPE); break;
    case 0x13: r->action = IA_HOME; break; /* space+h */
    case 0x3f: r->action = IA_HOME; break; /* native reserved Home chord */
    case 0x1f: r->action = IA_HELP; break; /* space+q */
    case 0x09: s->modifiers[source] ^= SM_CTRL; return; /* space+c */
    case 0x24: s->modifiers[source] ^= SM_ALT; return;  /* space+36; space+m is native NLS Home */
    case 0x0e: s->modifiers[source] ^= SM_SHIFT; return; /* space+s */
    case 0x1d: s->number[source] ^= 1; return;          /* space+n */
    default: return;
    }
    prefix(s, source, r);
}
void input_native(InputState *s, unsigned char type, unsigned char key_state,
    unsigned char auxiliary, uint32_t value, unsigned char source, InputResult *r) {
    (void)auxiliary;
    memset(r, 0, sizeof(*r));
    /* Type0 raw evdev reports duplicate the normalized events. States2/3 are
     * held/held-release notifications, not another ordinary key press. */
    if (key_state != 1 && key_state != 255) return;
    if (type == 1) {
        if (value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return;
        if (value >= 0x2800 && value <= 0x28ff) {
            unsigned dots = value - 0x2800;
            if (!dots) { r->action = IA_TEXT; r->value = ' '; }
            else if (dots == 0x40) key(r, SK_BACKSPACE);
            else if (dots == 0x80) key(r, SK_ENTER);
            else { r->action = IA_BRAILLE; r->value = dots; }
        } else { r->action = IA_TEXT; r->value = value; }
        prefix(s, source, r);
        return;
    }
    if (type != 2) return;
    if ((value & 0xff00) == 0xf800) { chord(s, value & 255, source, r); return; }
    if (value == 0x01000000) { r->action = IA_HOME; return; }
    if (value & (1u << 17)) {
        unsigned index = (value >> 24) & 127;
        if (index) { r->action = IA_ROUTE; r->value = index - 1; }
        return;
    }
    if (value & (15u << 20)) {
        const unsigned thumb = (value >> 20) & 15;
        if (thumb == 1) review(r, SR_PAN_LEFT);
        if (thumb == 2) review(r, SR_PREVIOUS);
        if (thumb == 4) review(r, SR_NEXT);
        if (thumb == 8) review(r, SR_PAN_RIGHT);
        return;
    }
    if (value & (1u << 15)) r->modifiers |= SM_CTRL;
    if (value & (1u << 14)) r->modifiers |= SM_SHIFT;
    if (value & (1u << 12)) r->modifiers |= SM_ALT;
    unsigned code = value & 1023;
    switch (code) {
    case KEY_UP: if (r->modifiers & SM_SHIFT) review(r, SR_PREVIOUS); else key(r, SK_UP); break;
    case KEY_DOWN: if (r->modifiers & SM_SHIFT) review(r, SR_NEXT); else key(r, SK_DOWN); break;
    case KEY_LEFT: if (r->modifiers & SM_SHIFT) review(r, SR_PAN_LEFT); else key(r, SK_LEFT); break;
    case KEY_RIGHT: if (r->modifiers & SM_SHIFT) review(r, SR_PAN_RIGHT); else key(r, SK_RIGHT); break;
    case KEY_HOME: case KEY_SELECT: r->action = IA_HOME; break;
    case KEY_END: review(r, SR_LIVE); break;
    case KEY_PAGEUP: review(r, SR_PREVIOUS); break;
    case KEY_PAGEDOWN: review(r, SR_NEXT); break;
    case KEY_SPACE: r->action = IA_TEXT; r->value = ' '; break;
    case KEY_ENTER: key(r, SK_ENTER); break;
    case KEY_TAB: key(r, SK_TAB); break;
    case KEY_BACKSPACE: key(r, SK_BACKSPACE); break;
    case KEY_DELETE: key(r, SK_DELETE); break;
    case KEY_ESC: key(r, SK_ESCAPE); break;
    case KEY_F1: r->action = IA_HELP; break;
    default:
        /* Native printable events already carry Unicode. Linux key codes
         * are needed here only for Ctrl/Alt combinations such as Ctrl+C or
         * Ctrl+[ (Escape); punctuation and digits also have terminal bindings. */
        if (r->modifiers & (SM_CTRL | SM_ALT)) {
            static const unsigned codes[] = {KEY_A,KEY_B,KEY_C,KEY_D,KEY_E,KEY_F,KEY_G,KEY_H,KEY_I,KEY_J,KEY_K,KEY_L,KEY_M,KEY_N,KEY_O,KEY_P,KEY_Q,KEY_R,KEY_S,KEY_T,KEY_U,KEY_V,KEY_W,KEY_X,KEY_Y,KEY_Z};
            for (unsigned i = 0; i < 26; ++i)
                if (codes[i] == code) { r->action = IA_TEXT; r->value = 'a' + i; break; }
            static const unsigned symbols[] = {KEY_1,KEY_2,KEY_3,KEY_4,KEY_5,KEY_6,KEY_7,KEY_8,KEY_9,KEY_0,
                KEY_MINUS,KEY_EQUAL,KEY_LEFTBRACE,KEY_RIGHTBRACE,KEY_BACKSLASH,KEY_SEMICOLON,
                KEY_APOSTROPHE,KEY_COMMA,KEY_DOT,KEY_SLASH,KEY_GRAVE};
            static const char characters[] = "1234567890-=[]\\;',./`";
            for (unsigned i = 0; i < sizeof(symbols) / sizeof(symbols[0]); ++i)
                if (symbols[i] == code) { r->action = IA_TEXT; r->value = (unsigned char)characters[i]; break; }
        }
        break;
    }
    if (r->action != IA_NONE) prefix(s, source, r);
}
