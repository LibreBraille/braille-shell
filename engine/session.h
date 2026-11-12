#ifndef BRAILLE_SHELL_SESSION_H
#define BRAILLE_SHELL_SESSION_H
#include <stddef.h>
#include <stdint.h>
typedef struct ShellSession ShellSession;
typedef enum { SK_ENTER, SK_TAB, SK_BACKSPACE, SK_DELETE, SK_ESCAPE,
    SK_LEFT, SK_RIGHT, SK_UP, SK_DOWN, SK_HOME, SK_END, SK_PAGEUP,
    SK_PAGEDOWN } ShellKey;
enum { SM_SHIFT = 1, SM_CTRL = 2, SM_ALT = 4 };
typedef enum { SR_PREVIOUS, SR_NEXT, SR_PAN_LEFT, SR_PAN_RIGHT, SR_LIVE,
    SR_TOP, SR_BOTTOM } ShellReview;
ShellSession *shell_new(int cols, int rows, int history_limit);
/* Returns 0 on success, -1 with errno on failure. Starts an interactive shell. */
int shell_start(ShellSession *, const char *program, const char *directory);
/* Polls PTY output; returns bytes read, 0 if idle, or -1 on error. */
int shell_poll(ShellSession *, int timeout_ms);
void shell_text(ShellSession *, uint32_t unicode, int modifiers);
void shell_key(ShellSession *, ShellKey key, int modifiers);
void shell_review(ShellSession *, ShellReview action, int width);
/* Exactly width Unicode cells, space padded; cursor -1 if absent/in review. */
void shell_view(ShellSession *, uint32_t *out, int width, int *cursor_out,
                int *reviewing_out);
int shell_alive(ShellSession *);
void shell_free(ShellSession *);
/* Feed captured terminal output, or write input bytes to the child PTY. */
void shell_feed(ShellSession *, const char *bytes, size_t length);
int shell_write(ShellSession *, const char *bytes, size_t length);
#endif
