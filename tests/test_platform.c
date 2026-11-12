#define _GNU_SOURCE
#include <dbus/dbus.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Run only under tests/run_platform.sh: the bus and display are private fakes,
 * but main, platform, input, terminal emulator, Bash, and PTY are the real app. */
static DBusConnection *bus;
static pid_t app;
static int cells, display_fd = -1, registrations, homes, forwards, backwards;
static int tables, cleaning;
static volatile sig_atomic_t interrupted;
static char directory[256], display_path[320], log_path[320];
static const char *stage = "setup";
static const char *app_name = "com.humanware.app.braille_shell";

static int64_t now_ms(void) {
    struct timespec value;
    clock_gettime(CLOCK_MONOTONIC, &value);
    return (int64_t)value.tv_sec * 1000 + value.tv_nsec / 1000000;
}
static void fail(const char *reason) {
    fprintf(stderr, "FAIL (%d cells, %s): %s\n", cells, stage, reason);
    if (display_fd >= 0) {
        struct stat st;
        unsigned char line[80];
        if (!fstat(display_fd, &st) && st.st_size >= cells &&
            pread(display_fd, line, (size_t)cells, st.st_size - cells) == cells) {
            fprintf(stderr, "last frame: ");
            for (int i = 0; i < cells; ++i) fputc(line[i] >= 32 && line[i] < 127 ? line[i] : '.', stderr);
            fputc('\n', stderr);
        }
    }
    if (*log_path) {
        FILE *file = fopen(log_path, "r");
        if (file) { char line[512]; while (fgets(line, sizeof(line), file)) fputs(line, stderr); fclose(file); }
    }
    exit(1);
}
#define CHECK(condition, message) do { if (!(condition)) fail(message); } while (0)

static void send_message(DBusConnection *connection, DBusMessage *message) {
    CHECK(message && dbus_connection_send(connection, message, NULL), "send D-Bus message");
    dbus_message_unref(message);
    dbus_connection_flush(connection);
}
static void focus_on(DBusConnection *connection, const char *member) {
    DBusMessage *message = dbus_message_new_method_call(app_name, "/appFocusManagement", "hwcommon.appFocusManagement", member);
    CHECK(message, "allocate focus message");
    dbus_message_set_no_reply(message, TRUE);
    if (!strcmp(member, "onResume")) {
        const char *argument = "";
        CHECK(dbus_message_append_args(message, DBUS_TYPE_STRING, &argument, DBUS_TYPE_INVALID), "resume arguments");
    } else {
        dbus_int32_t argument = 0;
        CHECK(dbus_message_append_args(message, DBUS_TYPE_INT32, &argument, DBUS_TYPE_INVALID), "pause arguments");
    }
    send_message(connection, message);
}
static void focus_message(const char *member) { focus_on(bus, member); }
static void key_on(DBusConnection *connection, unsigned char type, uint32_t value) {
    unsigned char state = type == 1 ? 1 : 255, auxiliary = 0, source = 1;
    DBusMessage *message = dbus_message_new_method_call(app_name, "/key_event", "hwcommon.key_event", "onKeyEvent");
    CHECK(message, "allocate key message");
    dbus_message_set_no_reply(message, TRUE);
    CHECK(dbus_message_append_args(message, DBUS_TYPE_BYTE, &type, DBUS_TYPE_BYTE, &state,
        DBUS_TYPE_BYTE, &auxiliary, DBUS_TYPE_UINT32, &value, DBUS_TYPE_BYTE, &source,
        DBUS_TYPE_INVALID), "key arguments");
    send_message(connection, message);
}
static void uint_array(DBusMessageIter *fields, const dbus_uint32_t *data, int count) {
    DBusMessageIter array;
    CHECK(dbus_message_iter_open_container(fields, DBUS_TYPE_ARRAY, "u", &array), "open uint array");
    if (count) CHECK(dbus_message_iter_append_fixed_array(&array, DBUS_TYPE_UINT32, &data, count), "append uint array");
    CHECK(dbus_message_iter_close_container(fields, &array), "close uint array");
}
static void translator_reply(DBusMessage *request, int back) {
    const char *identifier;
    dbus_uint32_t *input;
    dbus_int32_t cursor;
    int length;
    CHECK(dbus_message_get_args(request, NULL, DBUS_TYPE_STRING, &identifier,
        DBUS_TYPE_ARRAY, DBUS_TYPE_UINT32, &input, &length,
        DBUS_TYPE_INT32, &cursor, DBUS_TYPE_INVALID), "translator request signature");
    CHECK(!strcmp(identifier, "test-computer") && length >= 0 && length <= 80, "translator request table/length");
    dbus_uint32_t output[80];
    for (int i = 0; i < length; ++i) {
        /* A deliberately transparent computer table makes display frames
         * readable. Braille c (dots 14) also exercises real backtranslation. */
        output[i] = back ? (input[i] == 0x2809 ? 'c' : '?') : 0x2800 + (input[i] < 128 ? input[i] : '?');
    }
    DBusMessage *reply = dbus_message_new_method_return(request);
    DBusMessageIter top, fields, array;
    dbus_bool_t success = !back; /* Native flag is getIsForward(), not success. */
    dbus_int32_t position = 0;
    const char *empty = "";
    CHECK(reply, "allocate translator reply");
    dbus_message_iter_init_append(reply, &top);
    CHECK(dbus_message_iter_open_container(&top, DBUS_TYPE_STRUCT, NULL, &fields), "open translation struct");
    CHECK(dbus_message_iter_append_basic(&fields, DBUS_TYPE_BOOLEAN, &success) &&
        dbus_message_iter_append_basic(&fields, DBUS_TYPE_INT32, &position), "translation status");
    CHECK(dbus_message_iter_open_container(&fields, DBUS_TYPE_ARRAY, "i", &array) &&
        dbus_message_iter_close_container(&fields, &array), "translation positions");
    CHECK(dbus_message_iter_open_container(&fields, DBUS_TYPE_ARRAY, "b", &array) &&
        dbus_message_iter_close_container(&fields, &array), "translation flags");
    uint_array(&fields, output, length);
    uint_array(&fields, NULL, 0);
    CHECK(dbus_message_iter_append_basic(&fields, DBUS_TYPE_STRING, &empty) &&
        dbus_message_iter_close_container(&top, &fields), "close translation struct");
    CHECK(!strcmp(dbus_message_get_signature(reply), "(biaiabauaus)"), "translation reply signature");
    send_message(bus, reply);
    if (back) ++backwards; else ++forwards;
}
static void service(DBusMessage *request) {
    if (dbus_message_get_type(request) != DBUS_MESSAGE_TYPE_METHOD_CALL) return;
    if (dbus_message_is_method_call(request, "hwcommon.activityMngr", "registerApplication")) {
        const char *name;
        dbus_int32_t activity, event;
        CHECK(dbus_message_get_args(request, NULL, DBUS_TYPE_INT32, &activity,
            DBUS_TYPE_STRING, &name, DBUS_TYPE_INT32, &event, DBUS_TYPE_INVALID) &&
            activity == 77 && !strcmp(name, app_name) && event == 0, "native registration contract");
        ++registrations;
        send_message(bus, dbus_message_new_method_return(request));
    } else if (dbus_message_is_method_call(request, "hwcommon.activityMngr", "requestFocusChangeWithArgument")) {
        dbus_int32_t activity;
        const char *argument;
        CHECK(dbus_message_get_args(request, NULL, DBUS_TYPE_INT32, &activity,
            DBUS_TYPE_STRING, &argument, DBUS_TYPE_INVALID) && activity == 0 && !*argument,
            "Home focus contract");
        ++homes;
        /* Pause before replying also exercises platform_home's dispatch loop. */
        focus_message("onPause");
        send_message(bus, dbus_message_new_method_return(request));
    } else if (dbus_message_is_method_call(request, "braille.translator", "getComputerBrailleTranslator")) {
        DBusMessage *reply = dbus_message_new_method_return(request);
        DBusMessageIter top, fields;
        dbus_int32_t id = 1;
        dbus_bool_t computer = TRUE;
        const char *name = "test computer", *identifier = "test-computer";
        CHECK(reply && !*dbus_message_get_signature(request), "computer table request");
        dbus_message_iter_init_append(reply, &top);
        CHECK(dbus_message_iter_open_container(&top, DBUS_TYPE_STRUCT, NULL, &fields) &&
            dbus_message_iter_append_basic(&fields, DBUS_TYPE_INT32, &id) &&
            dbus_message_iter_append_basic(&fields, DBUS_TYPE_STRING, &name) &&
            dbus_message_iter_append_basic(&fields, DBUS_TYPE_BOOLEAN, &computer) &&
            dbus_message_iter_append_basic(&fields, DBUS_TYPE_STRING, &identifier) &&
            dbus_message_iter_close_container(&top, &fields), "computer table reply");
        send_message(bus, reply);
        ++tables;
    } else if (dbus_message_is_method_call(request, "braille.translator", "forwardW")) translator_reply(request, 0);
    else if (dbus_message_is_method_call(request, "braille.translator", "backW")) translator_reply(request, 1);
    else fail("unexpected method addressed to fake services");
}
static void pump(int milliseconds) {
    int64_t deadline = now_ms() + milliseconds;
    do {
        CHECK(!interrupted || cleaning, "test interrupted");
        CHECK(dbus_connection_read_write(bus, 5), "private bus disconnected");
        DBusMessage *message;
        while ((message = dbus_connection_pop_message(bus))) { service(message); dbus_message_unref(message); }
    } while (now_ms() < deadline);
}
static void text(const char *value) {
    /* Native Mantis sends Space as KEY_SPACE, rather than Unicode. */
    for (; *value; ++value) {
        key_on(bus, *value == ' ' ? 2 : 1, *value == ' ' ? 57 : (unsigned char)*value);
        pump(4);
    }
    pump(40);
}
static void key(uint32_t value) { key_on(bus, 2, value); pump(70); }
static off_t display_size(void) {
    struct stat st;
    CHECK(!fstat(display_fd, &st), "stat fake display");
    return st.st_size;
}
static int frame_contains(const char *expected) {
    unsigned char raw[80];
    char line[81];
    off_t length = display_size();
    if (length < cells) return 0;
    CHECK(pread(display_fd, raw, (size_t)cells, length - cells) == cells, "read fake display");
    for (int i = 0; i < cells; ++i) line[i] = (char)(raw[i] >= 0xc0 ? raw[i] & 0x3f : raw[i]);
    line[cells] = 0;
    return strstr(line, expected) != NULL;
}
static void await_frame(const char *expected, off_t after) {
    int64_t deadline = now_ms() + 5000;
    while (now_ms() < deadline) {
        pump(10);
        if (display_size() > after && frame_contains(expected)) return;
    }
    fail(expected);
}
static void review_find(const char *expected) {
    key(107); /* End: follow live cursor and reset horizontal pan. */
    for (int i = 0; i < 8; ++i) {
        off_t before = display_size();
        key(i & 1 ? 0xf802 : 1u << 21); /* Space+2 and previous thumb. */
        int64_t deadline = now_ms() + 500;
        do {
            pump(10);
            if (display_size() > before && frame_contains(expected)) return;
        } while (now_ms() < deadline);
    }
    fail(expected);
}
/* With subreaping, even a failure while the app is wedged cannot leave Bash
 * or its foreground job alive. This only enumerates this test's descendants. */
static void kill_descendants(pid_t parent) {
    char path[128];
    snprintf(path, sizeof(path), "/proc/%ld/task/%ld/children", (long)parent, (long)parent);
    FILE *file = fopen(path, "r");
    if (!file) {
        /* Fall back to PPid when the children file is unavailable. */
        DIR *processes = opendir("/proc");
        if (!processes) return;
        struct dirent *entry;
        while ((entry = readdir(processes))) {
            char *end;
            long candidate = strtol(entry->d_name, &end, 10);
            if (candidate <= 0 || *end) continue;
            snprintf(path, sizeof(path), "/proc/%ld/status", candidate);
            FILE *status = fopen(path, "r");
            if (!status) continue;
            char line[256];
            long ppid = -1;
            while (fgets(line, sizeof(line), status)) if (sscanf(line, "PPid: %ld", &ppid) == 1) break;
            fclose(status);
            if (ppid != parent) continue;
            kill((pid_t)candidate, SIGSTOP);
            kill_descendants((pid_t)candidate);
            kill((pid_t)candidate, SIGKILL);
        }
        closedir(processes);
        return;
    }
    long child;
    while (fscanf(file, "%ld", &child) == 1) {
        /* Stop a child before walking it so it cannot create another process
         * between the enumeration and termination steps. */
        kill((pid_t)child, SIGSTOP);
        kill_descendants((pid_t)child);
        kill((pid_t)child, SIGKILL);
    }
    fclose(file);
}
static void stop_app(void) {
    if (app <= 0) return;
    kill(app, SIGTERM);
    int64_t deadline = now_ms() + 2500;
    while (now_ms() < deadline) {
        int status;
        pid_t result = waitpid(app, &status, WNOHANG);
        if (result == app) {
            app = 0;
            CHECK(cleaning || (WIFEXITED(status) && WEXITSTATUS(status) == 0), "native app failed during shutdown");
            return;
        }
        if (result < 0 && errno == ECHILD) { app = 0; return; }
        pump(10);
    }
    kill_descendants(getpid());
    while (waitpid(app, NULL, 0) < 0 && errno == EINTR) {}
    app = 0;
    CHECK(cleaning, "native app did not shut down within deadline");
}
static void cleanup(void) {
    cleaning = 1;
    stop_app();
    kill_descendants(getpid());
    while (waitpid(-1, NULL, 0) > 0 || errno == EINTR) {}
    if (display_fd >= 0) close(display_fd);
    if (*display_path) unlink(display_path);
    if (*log_path) unlink(log_path);
    if (*directory) rmdir(directory);
    if (bus) { dbus_connection_close(bus); dbus_connection_unref(bus); }
}
static void signal_handler(int number) { (void)number; interrupted = 1; }

static int outsider_main(int ready_fd, int release_fd) {
    /* Executing this helper gives it a distinct process identity without ever
     * touching the parent's inherited libdbus connection after fork. Keep the
     * new connection alive until the parent has pumped the app's PID lookup. */
    DBusConnection *connection = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    CHECK(connection, "create different-process connection");
    dbus_connection_set_exit_on_disconnect(connection, FALSE);
    key_on(connection, 1, 'X'); key_on(connection, 2, 28);
    char ready = 'R', release;
    CHECK(write(ready_fd, &ready, 1) == 1, "outsider ready handshake");
    CHECK(read(release_fd, &release, 1) == 1, "outsider release handshake");
    dbus_connection_close(connection); dbus_connection_unref(connection);
    close(ready_fd); close(release_fd);
    return 0;
}
static void reject_outsider(void) {
    /* A key first makes main dirty, then the PTY echo can schedule a second
     * frame. Wait for that ordinary work before counting outsider frames. */
    int64_t deadline = now_ms() + 5000, quiet_since = now_ms();
    off_t before = display_size();
    while (now_ms() < deadline && now_ms() - quiet_since < 200) {
        pump(10);
        off_t current = display_size();
        if (current != before) { before = current; quiet_since = now_ms(); }
    }
    CHECK(now_ms() - quiet_since >= 200, "display did not become idle before outsider test");
    int ready[2], release[2];
    CHECK(!pipe(ready) && !pipe(release), "create outsider handshake pipes");
    pid_t child = fork();
    CHECK(child >= 0, "fork different-process sender");
    if (!child) {
        char ready_argument[32], release_argument[32];
        close(ready[0]); close(release[1]);
        snprintf(ready_argument, sizeof(ready_argument), "%d", ready[1]);
        snprintf(release_argument, sizeof(release_argument), "%d", release[0]);
        execl("/proc/self/exe", "test-platform", "--outsider", ready_argument, release_argument, (char *)NULL);
        _exit(127);
    }
    close(ready[1]); close(release[0]);
    CHECK(fcntl(ready[0], F_SETFL, O_NONBLOCK) >= 0, "nonblocking outsider handshake");
    deadline = now_ms() + 5000;
    char value = 0;
    while (now_ms() < deadline) {
        pump(10);
        if (read(ready[0], &value, 1) == 1) break;
    }
    CHECK(value == 'R', "different-process sender did not become ready");
    pump(200);
    CHECK(display_size() == before, "different-process keys changed shell display");
    value = 'Q';
    CHECK(write(release[1], &value, 1) == 1, "release different-process sender");
    close(ready[0]); close(release[1]);
    deadline = now_ms() + 5000;
    while (now_ms() < deadline) {
        int status;
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child) {
            CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "different-process sender failed");
            return;
        }
        CHECK(result == 0 || (result < 0 && errno == EINTR), "reap different-process sender");
        pump(10);
    }
    fail("different-process sender did not exit");
}

static void run_width(const char *binary, int width) {
    cells = width;
    char number[16];
    snprintf(number, sizeof(number), "%d", cells);
    CHECK(!ftruncate(display_fd, 0), "truncate fake display");
    CHECK(!setenv("BRAILLE_SHELL_TEST_DISPLAY", display_path, 1) &&
        !setenv("BRAILLE_SHELL_TEST_CELLS", number, 1), "test environment");
    int registered = registrations, home = homes, forward = forwards, back = backwards;
    stage = "register and resume";
    app = fork();
    CHECK(app >= 0, "fork native app");
    if (!app) {
        int log = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (log >= 0) { dup2(log, STDERR_FILENO); if (log > 2) close(log); }
        execl(binary, binary, "--activity", "77", (char *)NULL);
        _exit(127);
    }
    int64_t deadline = now_ms() + 5000;
    while (registrations == registered && now_ms() < deadline) pump(10);
    CHECK(registrations == registered + 1, "app did not register");
    pump(50);
    CHECK(display_size() == 0, "display written before focus");
    focus_message("onResume");
    await_frame("# ", 0);

    stage = "trust Baker focus proxy from same process";
    DBusConnection *proxy = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    CHECK(proxy, "create Baker focus proxy connection");
    dbus_connection_set_exit_on_disconnect(proxy, FALSE);
    CHECK(strcmp(dbus_bus_get_unique_name(proxy), dbus_bus_get_unique_name(bus)), "proxy must have a distinct connection identity");
    focus_on(proxy, "onPause"); pump(100);
    off_t before = display_size();
    key_on(bus, 1, 'Z'); pump(100);
    CHECK(display_size() == before, "same-process focus proxy did not pause app");
    focus_on(proxy, "onResume"); await_frame("# ", before);
    before = display_size();
    key_on(proxy, 1, 'P'); await_frame("P", before);
    before = display_size();
    key_on(proxy, 2, 14); await_frame("# ", before); /* Backspace removes P. */
    dbus_connection_close(proxy); dbus_connection_unref(proxy);

    stage = "reject sender from different process";
    reject_outsider();

    stage = "command output and terminal review";
    text("printf 'IT-%s\\n' OK"); key(28);
    pump(150); review_find("IT-OK");

    stage = "native Up recalls Bash history";
    key(107); before = display_size(); key(103);
    await_frame("%s", before);
    key(0xf828); /* Space+46 sends Enter into the PTY. */
    pump(150); review_find("IT-OK");

    stage = "braille entry and Enter chord reach PTY";
    key(0xf807); /* Space+l follows cursor. */
    text("printf 'BR%s\\n' ");
    key_on(bus, 1, 0x2809); pump(80); key(0xf828);
    pump(150); review_find("BRc");
    CHECK(backwards > back, "braille entry bypassed translator");

    stage = "braille Ctrl+C interrupts foreground job";
    key(107); text("sleep 30"); key(28); pump(150);
    before = display_size();
    key(0xf809); key_on(bus, 1, 0x2809);
    await_frame("# ", before);
    CHECK(backwards >= back + 2, "Ctrl+C did not use braille backtranslation");
    text("printf 'INT%s\\n' OK"); key(28);
    pump(150); review_find("INTOK");

    stage = "Home pauses display and input while PTY continues";
    /* Keep the expected result absent from command echo and older history. */
    key(107); text("keep=sur; keep=${keep}vived"); key(28); pump(100);
    text("sleep 1; printf 'BG%s\\n' OK"); key(28);
    key(0x01000000); /* Native Circle/Home. */
    deadline = now_ms() + 5000;
    while (homes == home && now_ms() < deadline) pump(10);
    CHECK(homes == home + 1, "Home did not request native menu focus");
    pump(100); before = display_size();
    text("keep=corrupt"); key(28); pump(1200);
    CHECK(display_size() == before, "paused app wrote display");

    stage = "resume preserves shell and hidden output";
    focus_message("onResume"); await_frame("# ", before);
    review_find("BGOK");
    key(107); text("printf '%s\\n' \"$keep\""); key(28);
    pump(150); review_find("survived");
    CHECK(forwards > forward && tables >= forwards + backwards, "rendering did not use computer braille service");
    CHECK(display_size() > 0 && display_size() % cells == 0, "display writes do not match physical width");

    stage = "shutdown";
    key(107);
    stop_app();
    pump(50);
    printf("PASS: %d cells: registration, focus proxy, sender PID authentication, PTY output/history, braille entry/chords, Ctrl+C, Home/resume\n", cells);
}
int main(int argc, char **argv) {
    if (argc == 4 && !strcmp(argv[1], "--outsider")) return outsider_main(atoi(argv[2]), atoi(argv[3]));
    if (argc != 2 || !getenv("DBUS_SESSION_BUS_ADDRESS") ||
        !getenv("DBUS_SYSTEM_BUS_ADDRESS")) {
        fputs("Usage: tests/run_platform.sh [path/to/shell-mockable]\n", stderr);
        return 2;
    }
    CHECK(!prctl(PR_SET_CHILD_SUBREAPER, 1), "enable child cleanup");
    strcpy(directory, "/tmp/braille-shell-platform-XXXXXX");
    CHECK(mkdtemp(directory), "create temporary directory");
    snprintf(display_path, sizeof(display_path), "%s/display", directory);
    snprintf(log_path, sizeof(log_path), "%s/app.log", directory);
    atexit(cleanup);
    signal(SIGINT, signal_handler); signal(SIGTERM, signal_handler);
    display_fd = open(display_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    CHECK(display_fd >= 0, "create regular fake display");
    bus = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
    CHECK(bus, "connect private test bus");
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    CHECK(dbus_bus_request_name(bus, "com.humanware.service.baker", DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER &&
        dbus_bus_request_name(bus, "com.humanware.service.brailletranslator", DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL) == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER,
        "register fake service names");
    run_width(argv[1], 20);
    run_width(argv[1], 40);
    return 0;
}
