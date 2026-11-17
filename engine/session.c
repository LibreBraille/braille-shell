#define _XOPEN_SOURCE 600
#include "session.h"
#include "vterm.h"
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include "target_compat.h"

struct ShellSession {
    VTerm *vt;
    VTermScreen *screen;
    int cols, rows, limit, count, head;
    uint32_t *history;
    int64_t base, review_row;
    int reviewing, pan, cursor_visible;
    int master;
    pid_t child, group;
    char pending[65536];
    size_t pending_len;
    int write_error;
};
static void terminal_output(const char *bytes, size_t length, void *user)
{
    (void)shell_write(user, bytes, length);
}
static uint32_t cell_char(const VTermScreenCell *cell)
{
    uint32_t c = cell->chars[0];
    return c && c != UINT32_MAX ? c : ' ';
}
static int pushline(int cols, const VTermScreenCell *cells, void *user)
{
    ShellSession *s = user;
    int i, slot;
    if (s->limit) {
        if (s->count == s->limit) {
            slot = s->head;
            s->head = (s->head + 1) % s->limit;
        } else {
            slot = (s->head + s->count++) % s->limit;
        }
        for (i = 0; i < s->cols; i++)
            s->history[(size_t)slot * s->cols + i] = i < cols ? cell_char(&cells[i]) : ' ';
    }
    s->base++;
    if (s->review_row < s->base - s->count)
        s->review_row = s->base - s->count;
    return 1;
}
static int setprop(VTermProp prop, VTermValue *val, void *user)
{
    ShellSession *s = user;
    if (prop == VTERM_PROP_CURSORVISIBLE) s->cursor_visible = val->boolean;
    return 1;
}
static const VTermScreenCallbacks callbacks = { .settermprop = setprop, .sb_pushline = pushline };
ShellSession *shell_new(int cols, int rows, int history_limit)
{
    ShellSession *s;
    if (cols < 1 || cols > 4096 || rows < 1 || rows > 1024 ||
        history_limit < 0 || history_limit > 100000 ||
        (size_t)cols * (rows + (size_t)history_limit) > 4000000) {
        errno = EINVAL; return NULL;
    }
    s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->master = -1;
    s->cols = cols; s->rows = rows; s->limit = history_limit; s->cursor_visible = 1;
    if (history_limit) {
        s->history = calloc((size_t)cols * history_limit, sizeof(uint32_t));
        if (!s->history) { free(s); return NULL; }
    }
    s->vt = vterm_new(rows, cols);
    if (!s->vt) { free(s->history); free(s); return NULL; }
    vterm_set_utf8(s->vt, 1);
    vterm_output_set_callback(s->vt, terminal_output, s);
    s->screen = vterm_obtain_screen(s->vt);
    vterm_screen_set_callbacks(s->screen, &callbacks, s);
    vterm_screen_enable_altscreen(s->screen, 1);
    vterm_screen_reset(s->screen, 1);
    return s;
}
void shell_feed(ShellSession *s, const char *bytes, size_t length)
{
    if (!s || (!bytes && length)) return;
    vterm_input_write(s->vt, bytes, length);
    vterm_screen_flush_damage(s->screen);
}
void shell_review(ShellSession *s, ShellReview action, int width)
{
    VTermPos pos;
    if (!s || width <= 0) return;
    vterm_state_get_cursorpos(vterm_obtain_state(s->vt), &pos);
    if (action == SR_LIVE) { s->reviewing = 0; s->pan = 0; return; }
    if (!s->reviewing) { s->review_row = s->base + pos.row; s->reviewing = 1; }
    switch (action) {
    case SR_PREVIOUS: s->review_row--; s->pan = 0; break;
    case SR_NEXT: s->review_row++; s->pan = 0; break;
    case SR_TOP: s->review_row = s->base - s->count; s->pan = 0; break;
    case SR_BOTTOM: s->review_row = s->base + pos.row; s->pan = 0; break;
    case SR_PAN_LEFT: s->pan = s->pan > width ? s->pan - width : 0; break;
    case SR_PAN_RIGHT: s->pan = width < s->cols - s->pan ? s->pan + width : s->cols - 1; break;
    default: break;
    }
    if (s->review_row < s->base - s->count) s->review_row = s->base - s->count;
    if (s->review_row > s->base + s->rows - 1) s->review_row = s->base + s->rows - 1;
}
void shell_view(ShellSession *s, uint32_t *out, int width, int *cursor_out, int *reviewing_out)
{
    VTermPos pos;
    int i; int64_t row;
    if (cursor_out) *cursor_out = -1;
    if (reviewing_out) *reviewing_out = s ? s->reviewing : 0;
    if (!s || !out || width <= 0) return;
    vterm_state_get_cursorpos(vterm_obtain_state(s->vt), &pos);
    row = s->reviewing ? s->review_row : s->base + pos.row;
    if (!s->reviewing) {
        if (pos.col < s->pan) s->pan = pos.col >= width ? pos.col - width + 1 : 0;
        if (pos.col - s->pan >= width) s->pan = pos.col - width + 1;
        if (cursor_out && s->cursor_visible) *cursor_out = pos.col - s->pan;
    }
    for (i = 0; i < width; i++) {
        int col = i < s->cols - s->pan ? s->pan + i : s->cols;
        out[i] = ' ';
        if (col >= s->cols) continue;
        if (row < s->base) {
            int slot = (s->head + (int)(row - (s->base - s->count))) % (s->limit ? s->limit : 1);
            if (s->count && row >= s->base - s->count)
                out[i] = s->history[(size_t)slot * s->cols + col];
        } else {
            VTermScreenCell cell;
            VTermPos p = { (int)(row - s->base), col };
            if (vterm_screen_get_cell(s->screen, p, &cell)) out[i] = cell_char(&cell);
        }
    }
}
void shell_free(ShellSession *s)
{
    int i;
    pid_t foreground = 0;
    if (!s) return;
    if (s->master >= 0) foreground = tcgetpgrp(s->master);
    if (foreground > 0 && foreground != getpgrp()) kill(-foreground, SIGHUP);
    if (s->group > 0) kill(-s->group, SIGHUP);
    if (s->master >= 0) close(s->master);
    for (i = 0; i < 20 && shell_alive(s); i++) poll(NULL, 0, 10);
    if (foreground > 0 && foreground != getpgrp()) kill(-foreground, SIGKILL);
    if (s->group > 0) kill(-s->group, SIGKILL);
    if (s->child > 0) {
        while (waitpid(s->child, NULL, 0) < 0 && errno == EINTR) {}
    }
    vterm_free(s->vt); free(s->history); free(s);
}
int shell_alive(ShellSession *s)
{
    pid_t result;
    if (!s || s->child <= 0) return 0;
    do { result = waitpid(s->child, NULL, WNOHANG); } while (result < 0 && errno == EINTR);
    if (result == s->child || (result < 0 && errno == ECHILD)) s->child = 0;
    return s->child > 0;
}
int shell_start(ShellSession *s, const char *program, const char *directory)
{
    int master = -1, errors[2] = {-1, -1}, saved_errno, child_errno = 0;
    char slave_name[128]; const char *name;
    ssize_t got; pid_t child;
    if (!s || !program || !*program) { errno = EINVAL; return -1; }
    if (s->master >= 0 || s->child > 0) { errno = EBUSY; return -1; }
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) goto fail;
    name = ptsname(master);
    if (!name || strlen(name) >= sizeof(slave_name)) { errno = ENAMETOOLONG; goto fail; }
    strcpy(slave_name, name);
    if (fcntl(master, F_SETFD, FD_CLOEXEC) < 0 ||
        fcntl(master, F_SETFL, O_NONBLOCK) < 0 || pipe(errors) < 0) goto fail;
    if (fcntl(errors[1], F_SETFD, FD_CLOEXEC) < 0) goto fail;
    child = fork();
    if (child < 0) goto fail;
    if (child == 0) {
        int slave, fd; long maxfd;
        struct winsize size;
        sigset_t mask;
        close(errors[0]); close(master);
        if (setsid() < 0) goto child_fail;
        slave = open(slave_name, O_RDWR);
        if (slave < 0) goto child_fail;
        memset(&size, 0, sizeof(size)); size.ws_col = s->cols; size.ws_row = s->rows;
        if (ioctl(slave, TIOCSWINSZ, &size) < 0) goto child_fail;
        if (dup2(slave, 0) < 0 || dup2(slave, 1) < 0 || dup2(slave, 2) < 0) goto child_fail;
        maxfd = sysconf(_SC_OPEN_MAX);
        if (maxfd < 0) maxfd = 1024;
        for (fd = 3; fd < maxfd; fd++) if (fd != errors[1]) close(fd);
        sigemptyset(&mask); sigprocmask(SIG_SETMASK, &mask, NULL);
        signal(SIGINT, SIG_DFL); signal(SIGQUIT, SIG_DFL); signal(SIGHUP, SIG_DFL);
        signal(SIGTERM, SIG_DFL); signal(SIGPIPE, SIG_DFL); signal(SIGCHLD, SIG_DFL);
        signal(SIGTSTP, SIG_DFL); signal(SIGTTIN, SIG_DFL); signal(SIGTTOU, SIG_DFL);
        if (directory && *directory && chdir(directory) < 0) goto child_fail;
        if (setenv("TERM", "xterm", 1) < 0) goto child_fail;
        /* The app's speech and audio adapters must not load into shell commands. */
        if (unsetenv("LD_PRELOAD") < 0) goto child_fail;
        name = strrchr(program, '/'); name = name ? name + 1 : program;
        if (!strcmp(name, "bash")) execlp(program, name, "--noprofile", "--norc", "-i", (char *)NULL);
        else execlp(program, name, "-i", (char *)NULL);
child_fail:
        child_errno = errno;
        (void)write(errors[1], &child_errno, sizeof(child_errno)); _exit(127);
    }
    close(errors[1]); errors[1] = -1;
    do { got = read(errors[0], &child_errno, sizeof(child_errno)); } while (got < 0 && errno == EINTR);
    if (got != 0) {
        saved_errno = got > 0 ? child_errno : errno;
        kill(child, SIGKILL);
        while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {}
        errno = saved_errno; goto fail;
    }
    close(errors[0]);
    s->master = master; s->child = child; s->group = child;
    return 0;
fail:
    saved_errno = errno;
    if (master >= 0) close(master);
    if (errors[0] >= 0) close(errors[0]);
    if (errors[1] >= 0) close(errors[1]);
    errno = saved_errno; return -1;
}
static int flush_pending(ShellSession *s)
{
    while (s->pending_len) {
        ssize_t count = write(s->master, s->pending, s->pending_len);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
        if (count <= 0) return -1;
        s->pending_len -= count;
        memmove(s->pending, s->pending + count, s->pending_len);
    }
    return 0;
}
int shell_write(ShellSession *s, const char *bytes, size_t length)
{
    if (!s || s->master < 0 || (!bytes && length)) { errno = EINVAL; return -1; }
    if (s->write_error) { errno = s->write_error; return -1; }
    /* Once input is lost, never transmit later bytes (especially Enter) into
     * the damaged command. The void libvterm callback reports this via poll. */
    if (length > sizeof(s->pending) - s->pending_len) {
        s->write_error = errno = ENOBUFS; return -1;
    }
    memcpy(s->pending + s->pending_len, bytes, length); s->pending_len += length;
    int result = flush_pending(s);
    if (result < 0) s->write_error = errno ? errno : EIO;
    return result;
}
int shell_poll(ShellSession *s, int timeout_ms)
{
    struct pollfd p; int result, total = 0;
    if (!s) { errno = EINVAL; return -1; }
    if (s->write_error) { errno = s->write_error; return -1; }
    if (s->master < 0) { shell_alive(s); return 0; }
    p.fd = s->master; p.events = POLLIN | (s->pending_len ? POLLOUT : 0); p.revents = 0;
    do { result = poll(&p, 1, timeout_ms); } while (result < 0 && errno == EINTR);
    if (result < 0) return -1;
    if (p.revents & POLLOUT) if (flush_pending(s) < 0) {
        s->write_error = errno ? errno : EIO; return -1;
    }
    if (p.revents & (POLLIN | POLLHUP | POLLERR)) {
        /* Limit each iteration so a continuously writing child cannot starve input. */
        while (total < 65536) {
            char buffer[4096]; ssize_t count = read(s->master, buffer, sizeof(buffer));
            if (count > 0) { shell_feed(s, buffer, count); total += count; continue; }
            if (count < 0 && errno == EINTR) continue;
            if (count == 0 || (count < 0 && errno == EIO)) {
                close(s->master); s->master = -1; s->pending_len = 0; break;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            return -1;
        }
    }
    shell_alive(s);
    if (s->write_error) { errno = s->write_error; return -1; }
    return total;
}
static VTermModifier modifiers(int mods)
{
    return (VTermModifier)(((mods & SM_SHIFT) ? VTERM_MOD_SHIFT : 0) |
        ((mods & SM_CTRL) ? VTERM_MOD_CTRL : 0) | ((mods & SM_ALT) ? VTERM_MOD_ALT : 0));
}
void shell_text(ShellSession *s, uint32_t unicode, int mods)
{
    if (!s || unicode > 0x10ffff || (unicode >= 0xd800 && unicode <= 0xdfff)) return;
    s->reviewing = 0;
    vterm_keyboard_unichar(s->vt, unicode, modifiers(mods));
}
void shell_key(ShellSession *s, ShellKey key, int mods)
{
    static const VTermKey keys[] = { VTERM_KEY_ENTER, VTERM_KEY_TAB, VTERM_KEY_BACKSPACE,
        VTERM_KEY_DEL, VTERM_KEY_ESCAPE, VTERM_KEY_LEFT, VTERM_KEY_RIGHT, VTERM_KEY_UP,
        VTERM_KEY_DOWN, VTERM_KEY_HOME, VTERM_KEY_END, VTERM_KEY_PAGEUP, VTERM_KEY_PAGEDOWN };
    if (!s || key < 0 || (size_t)key >= sizeof(keys) / sizeof(keys[0])) return;
    s->reviewing = 0;
    vterm_keyboard_key(s->vt, keys[key], modifiers(mods));
}
