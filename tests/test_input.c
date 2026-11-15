#include "input.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static InputResult event(InputState *s, int type, int state, unsigned value, int source) {
    InputResult result;
    input_native(s, type, state, 0, value, source, &result);
    return result;
}
int main(void) {
    InputState s; memset(&s, 0, sizeof(s));
    InputResult r = event(&s, 1, 1, 'a', 0);
    assert(r.action == IA_TEXT && r.value == 'a' && !r.modifiers);
    r = event(&s, 2, 255, 57, 0); /* QWERTY Space is a combination */
    assert(r.action == IA_TEXT && r.value == ' ' && !r.modifiers);
    r = event(&s, 2, 255, 57 | (1 << 14), 0);
    assert(r.action == IA_TEXT && r.value == ' ' && r.modifiers == SM_SHIFT);
    r = event(&s, 1, 1, ' ', 0); /* external keyboards may emit Unicode */
    assert(r.action == IA_TEXT && r.value == ' ' && !r.modifiers);
    r = event(&s, 2, 255, 0xf800, 1); /* braille Space */
    assert(r.action == IA_TEXT && r.value == ' ' && !r.modifiers);
    r = event(&s, 0, 1, 57, 0); /* don't duplicate the raw event */
    assert(r.action == IA_NONE);
    r = event(&s, 1, 1, 0x2809, 1);
    assert(r.action == IA_BRAILLE && r.value == 9);
    r = event(&s, 2, 255, 0xf801, 1);
    assert(r.action == IA_KEY && r.key == SK_UP);
    r = event(&s, 2, 255, 0xf808, 1);
    assert(r.action == IA_KEY && r.key == SK_DOWN);
    r = event(&s, 2, 255, 0xf802, 1);
    assert(r.action == IA_REVIEW && r.review == SR_PREVIOUS);
    r = event(&s, 2, 255, 0xf810, 1);
    assert(r.action == IA_REVIEW && r.review == SR_NEXT);
    r = event(&s, 2, 255, 0xf828, 1);
    assert(r.action == IA_KEY && r.key == SK_ENTER);
    r = event(&s, 2, 255, 0xf803, 1);
    assert(r.action == IA_KEY && r.key == SK_BACKSPACE);
    r = event(&s, 2, 255, 0xf818, 1);
    assert(r.action == IA_KEY && r.key == SK_TAB);
    r = event(&s, 2, 255, 0xf811, 1);
    assert(r.action == IA_KEY && r.key == SK_ESCAPE);
    r = event(&s, 2, 255, 0xf807, 1);
    assert(r.action == IA_REVIEW && r.review == SR_LIVE);
    r = event(&s, 2, 255, 0xf813, 1);
    assert(r.action == IA_HOME);
    r = event(&s, 2, 255, 0xf81f, 1);
    assert(r.action == IA_HELP);
    r = event(&s, 2, 255, 0xf83f, 1);
    assert(r.action == IA_HOME); /* native reserved Home chord */
    r = event(&s, 2, 255, 0xf809, 1); /* control prefix */
    assert(r.action == IA_NONE);
    r = event(&s, 1, 1, 'x', 0); /* different keyboard source */
    assert(r.action == IA_TEXT && !r.modifiers);
    r = event(&s, 1, 1, 0x2809, 1);
    assert(r.action == IA_BRAILLE && r.value == 9 && r.modifiers == SM_CTRL);
    r = event(&s, 1, 1, 'x', 1);
    assert(!r.modifiers);
    r = event(&s, 2, 255, 46 | (1 << 15), 0); /* native Ctrl+C */
    assert(r.action == IA_TEXT && r.value == 'c' && r.modifiers == SM_CTRL);
    r = event(&s, 2, 255, 26 | (1 << 15), 0); /* Ctrl+[ is terminal Escape. */
    assert(r.action == IA_TEXT && r.value == '[' && r.modifiers == SM_CTRL);
    r = event(&s, 2, 255, 43 | (1 << 15), 0); /* Ctrl+backslash sends SIGQUIT. */
    assert(r.action == IA_TEXT && r.value == '\\' && r.modifiers == SM_CTRL);
    r = event(&s, 2, 255, 2 | (1 << 12), 0); /* Alt+1 readline numeric argument. */
    assert(r.action == IA_TEXT && r.value == '1' && r.modifiers == SM_ALT);
    r = event(&s, 2, 255, 26, 0); /* Unmodified printable arrives as Unicode. */
    assert(r.action == IA_NONE);
    r = event(&s, 2, 255, 0xf81d, 1); /* six-dot numeric prefix */
    assert(r.action == IA_NONE);
    r = event(&s, 1, 1, 0x2801, 1);
    assert(r.action == IA_BRAILLE && r.number);
    r = event(&s, 2, 255, 1u << 20, 1);
    assert(r.action == IA_REVIEW && r.review == SR_PAN_LEFT);
    r = event(&s, 2, 255, 1u << 21, 1);
    assert(r.action == IA_REVIEW && r.review == SR_PREVIOUS);
    r = event(&s, 2, 255, 103, 0); /* native Up */
    assert(r.action == IA_KEY && r.key == SK_UP);
    r = event(&s, 2, 255, 103 | (1 << 14), 0);
    assert(r.action == IA_REVIEW && r.review == SR_PREVIOUS);
    r = event(&s, 2, 3, 103, 0); /* held release isn't a second press */
    assert(r.action == IA_NONE);
    r = event(&s, 0, 1, 30, 0); /* raw duplicates ignored */
    assert(r.action == IA_NONE);
    r = event(&s, 2, 255, (1u << 17) | (20u << 24), 1);
    assert(r.action == IA_ROUTE && r.value == 19);
    r = event(&s, 2, 255, (1u << 17), 1);
    assert(r.action == IA_NONE);
    r = event(&s, 1, 1, 0x110000, 0);
    assert(r.action == IA_NONE);
    input_reset(&s);
    r = event(&s, 1, 1, 'x', 1);
    assert(!r.modifiers);
    puts("Universal native input and six-dot chord checks passed");
    return 0;
}
