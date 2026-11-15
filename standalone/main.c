#define _GNU_SOURCE
#include "input.h"
#include "platform.h"
#include "session.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ShellSession *session;
static InputState keyboard;
static volatile sig_atomic_t stopping;
static int dirty = 1, width, help_page = -1, help_offset, input_fault, routing_valid;
static unsigned long revision;
#ifdef BRAILLE_SHELL_EMBEDDED
static int frame_seen;
#endif
typedef struct { unsigned char type, state, auxiliary, source; uint32_t value; unsigned long epoch; } PendingKey;
static PendingKey pending[64];
static unsigned pending_read, pending_write;
static const char *help[] = {
    "help: up/down; pan",
    "up/down: command history",
    "shift+arrows: review and pan",
    "thumbs: pan, previous, next, pan",
    "space+1/4: history up/down",
    "space+3/6: cursor left/right",
    "space+2/5: review previous/next",
    "space+23/56: pan left/right",
    "space+l or end: live cursor",
    "dot8 or space+46: enter",
    "dot7 or space+12: backspace",
    "space+45: tab; space+e: escape",
    "space+c: next character control",
    "space+c then c: interrupt",
    "space+36: next character alt",
    "space+s: next character shift",
    "space+n then a-j: digit 1-0",
    "home/select or space+h: menu",
    "f1 or space+q: help",
    "escape/enter: leave help",
    "review uses computer braille"
};
#ifndef BRAILLE_SHELL_EMBEDDED
static void signal_stop(int number) { (void)number; stopping = 1; }
#endif
static void focus_changed(int active) {
    input_reset(&keyboard);
    pending_read = pending_write = 0;
    dirty = 1; ++revision;
    routing_valid = 0;
    fprintf(stderr, "shell %s\n", active ? "resumed" : "paused");
}
static void key_received(unsigned char type, unsigned char state, unsigned char auxiliary,
    uint32_t value, unsigned char source) {
    if (pending_write - pending_read >= 64) {
        pending_read = pending_write; input_reset(&keyboard);
        input_fault = 1; dirty = 1; ++revision;
        fputs("shell key queue reset after overflow\n", stderr);
        return;
    }
    PendingKey *key = &pending[pending_write++ % 64];
    *key = (PendingKey){type, state, auxiliary, source, value, platform_generation()};
    dirty = 1; ++revision;
}
static void type_character(uint32_t character, int modifiers, int number) {
    if (number && character >= 'a' && character <= 'j') character = character == 'j' ? '0' : '1' + character - 'a';
    if (modifiers & SM_SHIFT) {
        if (character >= 'a' && character <= 'z') character -= 'a' - 'A';
        else {
            const char *plain = "1234567890-=[]\\;',./`", *shifted = "!@#$%^&*()_+{}|:\"<>?~";
            const char *found = character && character < 128 ? strchr(plain, (int)character) : NULL;
            if (found) character = (unsigned char)shifted[found - plain];
        }
        modifiers &= ~SM_SHIFT;
    }
    shell_text(session, character, modifiers);
}
static void dispatch(const PendingKey *event) {
    if (!platform_active() || event->epoch != platform_generation()) return;
    InputResult result;
    input_native(&keyboard, event->type, event->state, event->auxiliary, event->value, event->source, &result);
    if (result.action == IA_NONE) return;
    if (result.action != IA_ROUTE) routing_valid = 0;
    if (result.action == IA_HOME) { platform_home(); return; }
    if (result.action == IA_HELP) { help_page = help_page < 0 ? 0 : -1; help_offset = 0; return; }
    if (help_page >= 0) {
        if (result.action == IA_KEY && (result.key == SK_ESCAPE || result.key == SK_ENTER || result.key == SK_BACKSPACE)) help_page = -1;
        else if ((result.action == IA_KEY && result.key == SK_UP) ||
                 (result.action == IA_REVIEW && result.review == SR_PREVIOUS)) {
            if (help_page > 0) --help_page;
            help_offset = 0;
        } else if ((result.action == IA_KEY && result.key == SK_DOWN) ||
                   (result.action == IA_REVIEW && result.review == SR_NEXT)) {
            if (help_page + 1 < (int)(sizeof(help)/sizeof(help[0]))) ++help_page;
            help_offset = 0;
        } else if ((result.action == IA_KEY && result.key == SK_LEFT) ||
                   (result.action == IA_REVIEW && result.review == SR_PAN_LEFT)) {
            help_offset = help_offset > width ? help_offset - width : 0;
        } else if ((result.action == IA_KEY && result.key == SK_RIGHT) ||
                   (result.action == IA_REVIEW && result.review == SR_PAN_RIGHT)) {
            if (help_offset + width < (int)strlen(help[help_page])) help_offset += width;
        }
        return;
    }
    if (input_fault && result.action != IA_BRAILLE && result.action != IA_TEXT) return;
    if (result.action == IA_TEXT) {
        if (input_fault) {
            if (result.value != 3 && (!(result.modifiers & SM_CTRL) || (result.value != 'c' && result.value != 'C'))) return;
            shell_text(session, 'c', SM_CTRL);
            input_reset(&keyboard);
            input_fault = 0;
            return;
        }
        type_character(result.value, result.modifiers, result.number);
    }
    else if (result.action == IA_BRAILLE) {
        uint32_t text[16];
        unsigned long epoch = platform_generation();
        int count = platform_backtranslate(result.value, text, 16);
        /* Translation can queue a pause; do not type into a hidden session. */
        if (!platform_pump(0) || !platform_active() || epoch != platform_generation()) return;
        if (input_fault) {
            if (count != 1 || !(result.modifiers & SM_CTRL) || (text[0] != 'c' && text[0] != 'C')) return;
            shell_text(session, 'c', SM_CTRL);
            input_reset(&keyboard);
            input_fault = 0;
            return;
        }
        for (int i = 0; i < count; ++i) type_character(text[i], result.modifiers, result.number && i == 0);
        if (count < 0) fputs("braille entry translation unavailable\n", stderr);
    } else if (result.action == IA_KEY) shell_key(session, result.key, result.modifiers);
    else if (result.action == IA_REVIEW) shell_review(session, result.review, width);
    else if (result.action == IA_ROUTE && routing_valid && result.value < (unsigned)width) {
        routing_valid = 0;
        uint32_t text[80]; int cursor, reviewing;
        shell_view(session, text, width, &cursor, &reviewing);
        if (reviewing || cursor < 0) shell_review(session, SR_LIVE, width);
        else {
            int difference = (int)result.value - cursor;
            for (int i = 0; i < abs(difference); ++i) shell_key(session, difference < 0 ? SK_LEFT : SK_RIGHT, 0);
        }
    }
}
static int self_test(void) {
    setenv("HISTFILE", "/dev/null", 1);
    ShellSession *test = shell_new(80, 24, 200);
    if (!test || shell_start(test, "/bin/bash", "/") != 0) { shell_free(test); return 1; }
    const char *command = "printf '%s%s\\n' braille-shell- pty-ok\n";
    if (shell_write(test, command, strlen(command)) != 0) { shell_free(test); return 1; }
    int seen = 0;
    for (int i = 0; i < 100; ++i) {
        shell_poll(test, 20);
        shell_review(test, SR_PREVIOUS, 40);
        uint32_t line[40]; int cursor, reviewing;
        shell_view(test, line, 40, &cursor, &reviewing);
        char ascii[41]; for (int j = 0; j < 40; ++j) ascii[j] = line[j] < 128 ? (char)line[j] : '?'; ascii[40] = 0;
        if (strstr(ascii, "braille-shell-pty-ok")) { seen = 1; break; }
        shell_review(test, SR_LIVE, 40);
    }
    shell_free(test);
    if (seen) puts("PTY shell and terminal review passed");
    return !seen;
}
static void session_tick(void) {
    if (platform_active() && !session) {
        setenv("HISTFILE", "/dev/null", 1);
        setenv("PS1", "\\w # ", 1);
        session = shell_new(80, 24, 500);
        const char *directory = "/mnt/user";
#ifdef BRAILLE_SHELL_PLATFORM_TEST
        directory = "/tmp";
#endif
        if (!session || shell_start(session, "/bin/bash", directory) != 0) { perror("start shell"); stopping = 1; return; }
    }
    if (session) {
        int changed = shell_poll(session, 0);
        if (changed < 0) { perror("shell I/O"); stopping = 1; return; }
        if (changed > 0) { dirty = 1; routing_valid = 0; ++revision; }
        while (pending_read != pending_write) { PendingKey event = pending[pending_read++ % 64]; dispatch(&event); }
        if (!shell_alive(session)) {
            shell_free(session); session = NULL; platform_home(); dirty = 1;
        }
    }
    if (dirty && platform_active() && session) {
        unsigned long epoch = platform_generation(), version = revision;
        uint32_t text[80]; int cursor = -1, reviewing;
        if (input_fault && help_page < 0) {
            const char *warning = "lost keys: ctrl+c"; size_t length = strlen(warning);
            for (int i = 0; i < width; ++i) text[i] = i < (int)length ? (unsigned char)warning[i] : ' ';
        }
        else if (help_page < 0) shell_view(session, text, width, &cursor, &reviewing);
        else {
            const char *line = help[help_page] + help_offset; size_t length = strlen(line);
            for (int i = 0; i < width; ++i) text[i] = i < (int)length ? (unsigned char)line[i] : ' ';
        }
        routing_valid = 0;
        if (platform_frame(text, width, cursor, epoch) && epoch == platform_generation() && version == revision) {
            dirty = 0; routing_valid = help_page < 0 && !input_fault;
#ifdef BRAILLE_SHELL_EMBEDDED
            frame_seen = 1;
#endif
        }
    }
}

#ifdef BRAILLE_SHELL_EMBEDDED
#include "ui.h"
int shell_ui_open(int cells) {
    if (cells < 1 || cells > 80) return 0;
    static int path_ready;
    if (!path_ready) {
        const char *old = getenv("PATH");
        char *path;
        if (asprintf(&path, "/opt/bin:/opt/sbin:%s", old ? old : "/usr/sbin:/usr/bin:/sbin:/bin") < 0) return 0;
        int result = setenv("PATH", path, 1);
        free(path);
        if (result) return 0;
        path_ready = 1;
    }
    width = cells; stopping = 0; help_page = -1; help_offset = 0;
    shell_ui_focus(1);
    return 1;
}
void shell_ui_focus(int active) { frame_seen = 0; focus_changed(active); }
void shell_ui_key(unsigned char type, unsigned char state, unsigned char auxiliary,
                  uint32_t value, unsigned char source) {
    if (!frame_seen) {
        InputState check = {0}; InputResult result;
        input_native(&check, type, state, auxiliary, value, source, &result);
        if (result.action != IA_HOME) return;
    }
    key_received(type, state, auxiliary, value, source);
}
int shell_ui_tick(void) { session_tick(); return !stopping; }
void shell_ui_close(void) { shell_free(session); session = NULL; shell_ui_focus(0); }
int shell_ui_self_test(void) { return self_test(); }
#endif

#ifndef BRAILLE_SHELL_EMBEDDED
static int translation_probe(void) {
    if (!platform_connect()) return 1;
    const char *sample = "abc ABC 123 / -_|~";
    uint32_t unicode[80]; unsigned char cells[160];
    int length = (int)strlen(sample);
    for (int i = 0; i < length; ++i) unicode[i] = (unsigned char)sample[i];
    int count = platform_translate(unicode, length, cells, 160);
    uint32_t back[16]; int decoded = platform_backtranslate(0x09, back, 16);
    int cell_count = platform_cells();
    printf("display cells: %d; computer translation cells: %d; braille c: %u\n", cell_count, count, decoded == 1 ? back[0] : 0);
    platform_close();
    return !(cell_count > 0 && count == length && decoded == 1 && back[0] == 'c');
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--self-test")) return self_test();
    if (argc == 2 && !strcmp(argv[1], "--probe")) return translation_probe();
    int activity = -1, daemon = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--daemon")) daemon = 1;
        else if (!strcmp(argv[i], "--activity") && i + 1 < argc) {
            const char *argument = argv[++i]; int value = 0;
            if (!*argument) return 2;
            while (*argument >= '0' && *argument <= '9' && value <= 100) value = value * 10 + *argument++ - '0';
            if (*argument || value < 1 || value > 100) return 2;
            activity = (int)value;
        } else return 2;
    }
    if (activity < 1) return 2;
    if (daemon) {
        pid_t child = fork(); if (child < 0) return 2; if (child) return 0;
        if (setsid() < 0) return 2;
        int null = open("/dev/null", O_RDWR), log = open("/run/braille-shell.log", O_WRONLY | O_APPEND | O_CREAT, 0600);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); if (null > 2) close(null); }
        if (log >= 0) { dup2(log, 2); if (log > 2) close(log); }
    }
    signal(SIGINT, signal_stop); signal(SIGTERM, signal_stop); signal(SIGHUP, signal_stop);
    width = platform_cells();
    if (!width || !platform_connect() || !platform_register(activity, key_received, focus_changed)) { platform_close(); return 3; }
    FILE *pid = fopen("/run/braille-shell.pid", "w");
    if (pid) { fprintf(pid, "%ld\n", (long)getpid()); fclose(pid); }
    fprintf(stderr, "shell registered activity %d, %d cells\n", activity, width);
    while (!stopping && platform_pump(15)) session_tick();
    if (platform_active()) {
        platform_home();
        for (int i = 0; i < 20 && platform_active(); ++i) if (!platform_pump(10)) break;
    }
    shell_free(session);
    platform_close();
    unlink("/run/braille-shell.pid");
    return 0;
}

#endif
