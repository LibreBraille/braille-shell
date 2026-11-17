#define _POSIX_C_SOURCE 200809L
#include "session.h"
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void feed(ShellSession *s, const char *p) { shell_feed(s, p, strlen(p)); }
static void expect(ShellSession *s, int width, const char *text, int cursor, int review)
{
    uint32_t cells[160]; int c, r, i;
    assert(width <= 160);
    shell_view(s, cells, width, &c, &r);
    for (i = 0; i < width; i++)
        assert(cells[i] == (i < (int)strlen(text) ? (unsigned char)text[i] : ' '));
    assert(c == cursor); assert(r == review);
}
static void rendering(void)
{
    ShellSession *s = shell_new(80, 4, 5);
    uint32_t cells[40]; int c, r;
    assert(s);
    feed(s, "hello\rXY\033[K"); expect(s, 20, "XY", 2, 0);
    feed(s, "\033[2;1H\033[31mred\033[0m"); expect(s, 20, "red", 3, 0);
    feed(s, "\r\033[K\303\251\342\240\201");
    shell_view(s, cells, 20, &c, &r);
    assert(cells[0] == 0xe9 && cells[1] == 0x2801 && cells[2] == ' ' && c == 2);
    feed(s, "\033[HABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmn");
    expect(s, 20, "VWXYZabcdefghijklmn", 19, 0);
    expect(s, 40, "VWXYZabcdefghijklmn", 19, 0);
    shell_review(s, SR_PAN_LEFT, 20); expect(s, 20, "BCDEFGHIJKLMNOPQRSTU", -1, 1);
    shell_review(s, SR_PAN_RIGHT, 20); expect(s, 20, "VWXYZabcdefghijklmn", -1, 1);
    shell_review(s, SR_LIVE, 40); expect(s, 40, "BCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmn", 39, 0);
    shell_free(s);
}
static void scrollback(void)
{
    ShellSession *s = shell_new(80, 3, 2);
    feed(s, "one\r\ntwo\r\nthree");
    shell_review(s, SR_PREVIOUS, 20); expect(s, 20, "two", -1, 1);
    feed(s, "\r\nfour\r\nfive"); expect(s, 20, "two", -1, 1);
    feed(s, "\r\nsix"); expect(s, 20, "two", -1, 1);
    feed(s, "\r\nseven"); expect(s, 20, "three", -1, 1);
    shell_review(s, SR_TOP, 20); expect(s, 20, "three", -1, 1);
    shell_review(s, SR_NEXT, 20); expect(s, 20, "four", -1, 1);
    shell_review(s, SR_BOTTOM, 20); expect(s, 20, "seven", -1, 1);
    shell_review(s, SR_LIVE, 20); expect(s, 20, "seven", 5, 0);
    shell_free(s);
    s = shell_new(20, 2, 0); feed(s, "a\r\nb\r\nc");
    shell_review(s, SR_TOP, 20); expect(s, 20, "b", -1, 1); shell_free(s);
    assert(!shell_new(0, 2, 10)); assert(!shell_new(80, 0, 10));
    assert(!shell_new(80, 24, -1));
}
static void review_navigation_resets_pan(void)
{
    ShellSession *s = shell_new(80, 4, 5);
    feed(s, "first\r\nsecond\r\nABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmn");
    expect(s, 20, "VWXYZabcdefghijklmn", 19, 0);
    /* Changing review rows starts at the beginning of the destination line. */
    shell_review(s, SR_PREVIOUS, 20); expect(s, 20, "second", -1, 1);
    shell_review(s, SR_PAN_RIGHT, 20); expect(s, 20, "", -1, 1);
    shell_review(s, SR_NEXT, 20); expect(s, 20, "ABCDEFGHIJKLMNOPQRST", -1, 1);
    shell_free(s);
}
static void live_cursor_left_keeps_context(void)
{
    ShellSession *s = shell_new(80, 4, 5);
    feed(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz01234567");
    expect(s, 20, "pqrstuvwxyz01234567", 19, 0);
    /* A cursor move left keeps preceding text visible on the braille display. */
    feed(s, "\033[30G"); expect(s, 20, "KLMNOPQRSTUVWXYZabcd", 19, 0);
    feed(s, "\033[5G"); expect(s, 20, "ABCDEFGHIJKLMNOPQRST", 4, 0);
    shell_free(s);
}
static int current_has(ShellSession *s, const char *text)
{
    uint32_t cells[80]; char line[81]; int i;
    shell_review(s, SR_LIVE, 80);
    shell_view(s, cells, 80, NULL, NULL);
    for (i = 0; i < 80; i++) line[i] = cells[i] < 128 ? (char)cells[i] : '?';
    line[80] = 0; return strstr(line, text) != NULL;
}
static void wait_for(ShellSession *s, const char *text)
{
    int i;
    for (i = 0; i < 200; i++) {
        assert(shell_poll(s, 10) >= 0);
        if (current_has(s, text)) return;
    }
    fprintf(stderr, "timeout waiting for %s\n", text); abort();
}
static void send_text(ShellSession *s, const char *text)
{
    while (*text) shell_text(s, (unsigned char)*text++, 0);
}
static void pty_shell(void)
{
    ShellSession *s = shell_new(80, 12, 100);
    int i; uint32_t cells[80]; int reviewing;
    assert(s && !shell_alive(s));
    assert(setenv("PS1", "TEST> ", 1) == 0);
    assert(setenv("HISTFILE", "/dev/null", 1) == 0);
    assert(shell_start(s, "/bin/bash", "/tmp") == 0);
    assert(shell_alive(s));
    wait_for(s, "TEST> ");
    send_text(s, "echo alpha"); shell_key(s, SK_ENTER, 0); wait_for(s, "TEST> ");
    shell_key(s, SK_UP, 0); wait_for(s, "echo alpha");
    shell_key(s, SK_BACKSPACE, 0); send_text(s, "X"); wait_for(s, "echo alphX");
    shell_key(s, SK_LEFT, 0); shell_key(s, SK_BACKSPACE, 0); send_text(s, "Z");
    wait_for(s, "echo alpZX");
    shell_text(s, 'c', SM_CTRL); wait_for(s, "TEST> ");
    send_text(s, "printf '"); shell_text(s, 0xe9, 0); shell_text(s, 0x2801, 0);
    send_text(s, "\\n'"); shell_key(s, SK_ENTER, 0);
    for (i = 0; i < 30; i++) assert(shell_poll(s, 10) >= 0);
    shell_review(s, SR_PREVIOUS, 80); shell_view(s, cells, 80, NULL, NULL);
    assert(cells[0] == 0xe9 && cells[1] == 0x2801 && cells[2] == ' ');
    shell_review(s, SR_LIVE, 80);
    send_text(s, "printf 'RESULT:%s\\n' \"$PWD\""); shell_key(s, SK_ENTER, 0);
    for (i = 0; i < 30; i++) assert(shell_poll(s, 10) >= 0);
    shell_review(s, SR_PREVIOUS, 80); expect(s, 80, "RESULT:/tmp", -1, 1);
    /* Review arrows must not recall a command into the input line. */
    shell_review(s, SR_PREVIOUS, 80); shell_review(s, SR_NEXT, 80);
    shell_review(s, SR_LIVE, 80); expect(s, 80, "TEST> ", 6, 0);
    shell_review(s, SR_PREVIOUS, 20);
    shell_text(s, 'e', 0); shell_view(s, cells, 80, NULL, &reviewing); assert(!reviewing);
    shell_text(s, 'c', SM_CTRL); wait_for(s, "TEST> ");
    send_text(s, "sleep 30"); shell_key(s, SK_ENTER, 0);
    for (i = 0; i < 10; i++) assert(shell_poll(s, 10) >= 0);
    shell_text(s, 'c', SM_CTRL); wait_for(s, "TEST> "); assert(shell_alive(s));
    send_text(s, "exit"); shell_key(s, SK_ENTER, 0);
    for (i = 0; i < 200 && shell_alive(s); i++) assert(shell_poll(s, 10) >= 0);
    assert(!shell_alive(s)); shell_free(s);
    s = shell_new(80, 4, 10);
    assert(shell_start(s, "/no/such/program", "/tmp") == -1);
    assert(!shell_alive(s));
    assert(shell_start(s, "/bin/bash", "/no/such/directory") == -1);
    assert(!shell_alive(s)); shell_free(s);
}
static void cleanup_running_shell(void)
{
    ShellSession *s = shell_new(80, 12, 10);
    uint32_t cells[80]; char line[81]; int i; pid_t child;
    assert(shell_start(s, "/bin/bash", "/tmp") == 0);
    wait_for(s, "TEST> ");
    assert(shell_start(s, "/bin/bash", "/tmp") == -1 && errno == EBUSY);
    {
        const char *command = "printf '%s\\n' $$\r";
        assert(shell_write(s, command, strlen(command)) == 0);
    }
    for (i = 0; i < 30; i++) assert(shell_poll(s, 10) >= 0);
    shell_review(s, SR_PREVIOUS, 80); shell_view(s, cells, 80, NULL, NULL);
    for (i = 0; i < 80; i++) line[i] = cells[i] < 128 ? (char)cells[i] : '?';
    line[80] = 0; child = (pid_t)strtol(line, NULL, 10);
    assert(child > 1 && kill(child, 0) == 0);
    shell_review(s, SR_LIVE, 80);
    send_text(s, "sleep 30"); shell_key(s, SK_ENTER, 0);
    for (i = 0; i < 10; i++) assert(shell_poll(s, 10) >= 0);
    shell_free(s);
    assert(kill(child, 0) == -1 && errno == ESRCH);
    assert(waitpid(child, NULL, WNOHANG) == -1 && errno == ECHILD);
}
static void shell_drops_preload(void)
{
    ShellSession *s = shell_new(80, 12, 10);
    int i;
    assert(setenv("LD_PRELOAD", "/no/such/adapter.so", 1) == 0);
    assert(shell_start(s, "/bin/bash", "/tmp") == 0);
    wait_for(s, "TEST> ");
    send_text(s, "printf 'PRELOAD:%s\\n' \"${LD_PRELOAD-unset}\""); shell_key(s, SK_ENTER, 0);
    for (i = 0; i < 30; i++) assert(shell_poll(s, 10) >= 0);
    shell_review(s, SR_PREVIOUS, 80); expect(s, 80, "PRELOAD:unset", -1, 1);
    assert(!strcmp(getenv("LD_PRELOAD"), "/no/such/adapter.so"));
    shell_free(s);
    assert(unsetenv("LD_PRELOAD") == 0);
}
int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    rendering(); scrollback(); review_navigation_resets_pan();
    live_cursor_left_keeps_context(); pty_shell(); cleanup_running_shell();
    shell_drops_preload();
    puts("session rendering/review/PTY tests passed");
    return 0;
}
