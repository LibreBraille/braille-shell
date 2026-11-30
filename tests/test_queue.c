#define main shell_application_main
#include "../standalone/main.c"
#undef main
#include <assert.h>

static int test_active = 1;
static unsigned long test_epoch = 1;
static int text_sent, enter_sent;
static int keys_sent;
static uint32_t last_character;
static int last_modifiers;
int platform_active(void) { return test_active; }
unsigned long platform_generation(void) { return test_epoch; }
int platform_pump(int ms) { (void)ms; return 1; }
void platform_home(void) { test_active = 0; ++test_epoch; focus_changed(0); }
int platform_backtranslate(unsigned dots, uint32_t *text, int capacity) {
    (void)capacity;
    if (dots == 9) { text[0] = 'c'; return 1; }
    text[0] = 'a'; return 1;
}
void shell_text(ShellSession *s, uint32_t character, int modifiers) {
    (void)s; last_character = character; last_modifiers = modifiers; ++text_sent;
}
void shell_key(ShellSession *s, ShellKey key, int modifiers) {
    (void)s; (void)modifiers;
    ++keys_sent;
    if (key == SK_ENTER) ++enter_sent;
}
void shell_review(ShellSession *s, ShellReview action, int columns) { (void)s; (void)action; (void)columns; }
void shell_view(ShellSession *s, uint32_t *out, int columns, int *cursor, int *reviewing) {
    (void)s; (void)out; (void)columns; *cursor = 0; *reviewing = 0;
}
static void drain(void) {
    while (pending_read != pending_write) {
        PendingKey event = pending[pending_read++ % 64]; dispatch(&event);
    }
}
int main(void) {
    key_received(1, 1, 0, 'p', 0); drain();
    assert(text_sent == 1);
    for (int i = 0; i < 100; ++i) key_received(1, 1, 0, 'x', 0);
    key_received(2, 255, 0, 28, 0); drain();
    assert(input_fault && text_sent == 1 && enter_sent == 0);
    /* Home and reopening don't silently permit execution of a damaged line. */
    key_received(2, 255, 0, 102, 0); drain();
    test_active = 1; ++test_epoch; focus_changed(1);
    key_received(2, 255, 0, 28, 0); drain();
    assert(input_fault && enter_sent == 0);
    /* Six-dot control prefix + c is explicit user recovery. */
    key_received(2, 255, 0, 0xf81d, 1); /* numeric prefix must not turn c into3 */
    key_received(2, 255, 0, 0xf809, 1);
    key_received(1, 1, 0, 0x2809, 1); drain();
    assert(!input_fault && text_sent == 2);
    assert(last_character == 'c' && last_modifiers == SM_CTRL);
    key_received(2, 255, 0, 28, 0); drain();
    assert(enter_sent == 1);
    /* Successive routing presses need a fresh PTY redraw between moves. */
    width = 40; routing_valid = 1;
    int before = keys_sent;
    key_received(2, 255, 0, (6u << 24) | (1u << 17), 1);
    key_received(2, 255, 0, (8u << 24) | (1u << 17), 1); drain();
    assert(keys_sent - before == 5 && !routing_valid);
    /* A queued key after Home must not be delivered to the hidden shell. */
    key_received(2, 255, 0, 102, 0);
    key_received(1, 1, 0, 'x', 0); drain();
    assert(text_sent == 2 && !test_active);
    puts("Queue overflow recovery and Home focus checks passed");
    return 0;
}
