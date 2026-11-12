#define _GNU_SOURCE
#include "platform.h"
#include <dbus/dbus.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static DBusConnection *bus;
static int active, dead, display = -1;
static unsigned long generation;
static PlatformKey on_key;
static PlatformFocus on_focus;
static const PlatformEmbedding *embedding;
#ifndef BRAILLE_PLATFORM_BUS_NAME
#define BRAILLE_PLATFORM_BUS_NAME "com.humanware.app.braille_shell"
#endif
static const char *bus_name = BRAILLE_PLATFORM_BUS_NAME;
static char baker_name[128];
static dbus_uint32_t baker_pid;
static char trusted_connections[16][128];
static unsigned trusted_next;
#define DBUS_API(X) \
 X(dbus_bus_get) X(dbus_bus_request_name) X(dbus_bus_add_match) \
 X(dbus_connection_add_filter) X(dbus_connection_register_object_path) \
 X(dbus_connection_set_exit_on_disconnect) X(dbus_connection_send) \
 X(dbus_connection_flush) X(dbus_connection_send_with_reply_and_block) \
 X(dbus_connection_send_with_reply) X(dbus_pending_call_get_completed) \
 X(dbus_pending_call_steal_reply) X(dbus_pending_call_unref) X(dbus_pending_call_cancel) \
 X(dbus_connection_read_write) X(dbus_connection_get_dispatch_status) \
 X(dbus_connection_dispatch) X(dbus_connection_unref) \
 X(dbus_message_new_method_call) X(dbus_message_new_method_return) \
 X(dbus_message_append_args) X(dbus_message_get_args) X(dbus_message_unref) \
 X(dbus_message_set_no_reply) X(dbus_message_get_signature) X(dbus_message_get_error_name) X(dbus_message_get_sender) \
 X(dbus_message_is_method_call) X(dbus_message_is_signal) X(dbus_message_has_sender) \
 X(dbus_message_iter_init) X(dbus_message_iter_next) X(dbus_message_iter_recurse) \
 X(dbus_message_iter_get_basic) X(dbus_message_iter_get_fixed_array)
#define DECLARE(name) static __typeof__(&name) p_##name;
DBUS_API(DECLARE)
#undef DECLARE
static int load(void) {
    void *library = dlopen("libdbus-1.so.3", RTLD_NOW);
    if (!library) return 0;
#define LOAD(name) do { *(void **)(&p_##name) = dlsym(library, #name); if (!p_##name) return 0; } while (0);
    DBUS_API(LOAD)
#undef LOAD
    return 1;
}
static DBusMessage *call(const char *destination, const char *path, const char *interface, const char *method) {
    return p_dbus_message_new_method_call(destination, path, interface, method);
}
static DBusMessage *answer(DBusMessage *request) {
    if (!request) return NULL;
    DBusMessage *result = p_dbus_connection_send_with_reply_and_block(bus, request, 1000, NULL);
    p_dbus_message_unref(request);
    return result;
}
static void reply(DBusMessage *request, const char *text) {
    DBusMessage *response = p_dbus_message_new_method_return(request);
    if (!response) return;
    if (text) p_dbus_message_append_args(response, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID);
    p_dbus_connection_send(bus, response, NULL);
    p_dbus_message_unref(response);
    p_dbus_connection_flush(bus);
}
static void focus(int state) {
    ++generation;
    active = state;
    if (on_focus) on_focus(state);
}
static dbus_uint32_t peer_pid(const char *name) {
    DBusMessage *request = call("org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "GetConnectionUnixProcessID");
    if (!request) return 0;
    p_dbus_message_append_args(request, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
    DBusMessage *response = answer(request);
    if (!response) return 0;
    dbus_uint32_t pid = 0;
    if (p_dbus_message_get_error_name(response) ||
        !p_dbus_message_get_args(response, NULL, DBUS_TYPE_UINT32, &pid, DBUS_TYPE_INVALID)) pid = 0;
    p_dbus_message_unref(response);
    return pid;
}
static int trusted_sender(DBusMessage *message) {
    const char *sender = p_dbus_message_get_sender(message);
    if (!sender || !baker_pid) return 0;
    if (!strcmp(sender, baker_name)) return 1;
    for (unsigned i = 0; i < 16; ++i)
        if (!strcmp(sender, trusted_connections[i])) return 1;
    /* Baker creates separate outgoing proxy connections. Their unique names
     * differ from its service connection, but the bus attests the same PID. */
    if (strlen(sender) >= sizeof(trusted_connections[0]) || peer_pid(sender) != baker_pid) return 0;
    strcpy(trusted_connections[trusted_next++ % 16], sender);
    return 1;
}
static DBusHandlerResult method(DBusConnection *connection, DBusMessage *message, void *data) {
    (void)connection; (void)data;
    /* Only the verified native input/focus manager may drive this root shell.
     * Introspection remains available without accepting injected key events. */
    if (!p_dbus_message_is_method_call(message, "org.freedesktop.DBus.Introspectable", "Introspect") &&
        !trusted_sender(message)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (p_dbus_message_is_method_call(message, "hwcommon.appFocusManagement", "onPause")) {
        focus(0); reply(message, NULL); return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (p_dbus_message_is_method_call(message, "hwcommon.appFocusManagement", "onResume")) {
#ifdef BRAILLE_PLATFORM_RESUME_ARGUMENT
        const char *argument = NULL;
        if (p_dbus_message_get_args(message, NULL, DBUS_TYPE_STRING, &argument, DBUS_TYPE_INVALID))
            BRAILLE_PLATFORM_RESUME_ARGUMENT(argument);
#endif
        focus(1); reply(message, NULL); return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (p_dbus_message_is_method_call(message, "hwcommon.key_event", "onKeyEvent")) {
        unsigned char type, state, auxiliary, source;
        dbus_uint32_t value;
        int valid = p_dbus_message_get_args(message, NULL,
            DBUS_TYPE_BYTE, &type, DBUS_TYPE_BYTE, &state, DBUS_TYPE_BYTE, &auxiliary,
            DBUS_TYPE_UINT32, &value, DBUS_TYPE_BYTE, &source, DBUS_TYPE_INVALID);
        reply(message, NULL);
        if (valid && active && !dead && on_key) on_key(type, state, auxiliary, value, source);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (p_dbus_message_is_method_call(message, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        reply(message, "<node><interface name='hwcommon.appFocusManagement'>"
            "<method name='onPause'><arg type='i' direction='in'/></method>"
            "<method name='onResume'><arg type='s' direction='in'/></method></interface>"
            "<interface name='hwcommon.key_event'><method name='onKeyEvent'>"
            "<arg type='y' direction='in'/><arg type='y' direction='in'/>"
            "<arg type='y' direction='in'/><arg type='u' direction='in'/>"
            "<arg type='y' direction='in'/></method></interface></node>");
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}
static DBusHandlerResult user(DBusConnection *connection, DBusMessage *message, void *data) {
    (void)connection; (void)data;
    if (p_dbus_message_is_signal(message, "org.freedesktop.DBus", "NameOwnerChanged") &&
        p_dbus_message_has_sender(message, "org.freedesktop.DBus")) {
        const char *name, *old, *next;
        if (p_dbus_message_get_args(message, NULL, DBUS_TYPE_STRING, &name,
            DBUS_TYPE_STRING, &old, DBUS_TYPE_STRING, &next, DBUS_TYPE_INVALID) &&
            !strcmp(name, "com.humanware.service.baker") && *old) { dead = 1; focus(0); }
    }
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}
int platform_connect(void) {
    if (!load()) return 0;
    bus = p_dbus_bus_get(DBUS_BUS_SYSTEM, NULL);
    if (!bus) return 0;
    p_dbus_connection_set_exit_on_disconnect(bus, FALSE);
    return 1;
}
static int identify_baker(void) {
    DBusMessage *lookup = call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetNameOwner");
    const char *baker = "com.humanware.service.baker", *unique;
    if (!lookup) return 0;
    p_dbus_message_append_args(lookup, DBUS_TYPE_STRING, &baker, DBUS_TYPE_INVALID);
    DBusMessage *identity = answer(lookup);
    if (!identity) return 0;
    int known = p_dbus_message_get_args(identity, NULL, DBUS_TYPE_STRING, &unique, DBUS_TYPE_INVALID) && strlen(unique) < sizeof(baker_name);
    if (known) strcpy(baker_name, unique);
    p_dbus_message_unref(identity);
    if (!known) return 0;
    baker_pid = peer_pid(baker_name);
    if (!baker_pid) return 0;
    return 1;
}
int platform_embed(void *connection, int display_fd, const PlatformEmbedding *host) {
    if (!connection || display_fd < 0 || !host || !load()) return 0;
    bus = connection;
    if (!identify_baker()) { bus = NULL; return 0; }
    display = display_fd;
    embedding = host;
    return 1;
}
int platform_trusted_message(void *message) { return trusted_sender(message); }
int platform_register(int activity, PlatformKey key, PlatformFocus callback) {
    on_key = key; on_focus = callback;
    if (!identify_baker()) return 0;
    if (p_dbus_bus_request_name(bus, bus_name, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL) != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) return 0;
    if (!p_dbus_connection_add_filter(bus, user, NULL, NULL)) return 0;
    p_dbus_bus_add_match(bus, "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='com.humanware.service.baker'", NULL);
    const DBusObjectPathVTable table = { .message_function = method };
    if (!p_dbus_connection_register_object_path(bus, "/appFocusManagement", &table, NULL) ||
        !p_dbus_connection_register_object_path(bus, "/key_event", &table, NULL)) return 0;
    const char *display_path = "/dev/brailledisplay";
#ifdef BRAILLE_SHELL_PLATFORM_TEST
    display_path = getenv("BRAILLE_SHELL_TEST_DISPLAY");
    if (!display_path) return 0;
#endif
    display = open(display_path, O_WRONLY | O_CLOEXEC);
    if (display < 0) return 0;
    DBusMessage *request = call("com.humanware.service.baker", "/activity_mngr", "hwcommon.activityMngr", "registerApplication");
    dbus_int32_t id = activity, event_type = 0;
    if (!request) return 0;
    p_dbus_message_append_args(request, DBUS_TYPE_INT32, &id, DBUS_TYPE_STRING, &bus_name,
        DBUS_TYPE_INT32, &event_type, DBUS_TYPE_INVALID);
    DBusMessage *response = answer(request);
    int good = response && !p_dbus_message_get_error_name(response);
    if (response) p_dbus_message_unref(response);
    return good;
}
int platform_pump(int milliseconds) {
    if (embedding) return embedding->pump(milliseconds);
    if (!bus || dead) return 0;
    if (!p_dbus_connection_read_write(bus, milliseconds)) { dead = 1; focus(0); return 0; }
    while (p_dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS)
        p_dbus_connection_dispatch(bus);
    return !dead;
}
int platform_active(void) { return embedding ? embedding->active() : active && !dead; }
unsigned long platform_generation(void) { return embedding ? embedding->generation() : generation; }
int platform_cells(void) {
#ifdef BRAILLE_SHELL_PLATFORM_TEST
    const char *value = getenv("BRAILLE_SHELL_TEST_CELLS");
    return value && !strcmp(value, "20") ? 20 : value && !strcmp(value, "40") ? 40 : 0;
#else
    int cells = 0;
    FILE *file = fopen("/sys/class/braille_display/brailledisplay/nb_cells", "r");
    if (file) {
        char line[32];
        if (fgets(line, sizeof(line), file)) {
            int i = 0;
            while (line[i] >= '0' && line[i] <= '9' && cells <= 80) cells = cells * 10 + line[i++] - '0';
            if (line[i] != '\n' && line[i] != 0) cells = 0;
        }
        fclose(file);
    }
    return cells >= 1 && cells <= 80 ? cells : 0;
#endif
}
static int computer_table(char table[256]) {
    DBusMessage *response = answer(call("com.humanware.service.brailletranslator", "/translator",
        "braille.translator", "getComputerBrailleTranslator"));
    if (!response) return 0;
    int good = !strcmp(p_dbus_message_get_signature(response), "(isbs)");
    if (good) {
        DBusMessageIter top, fields;
        p_dbus_message_iter_init(response, &top); p_dbus_message_iter_recurse(&top, &fields);
        for (int i = 0; i < 3; ++i) p_dbus_message_iter_next(&fields);
        const char *name; p_dbus_message_iter_get_basic(&fields, &name);
        good = *name && strlen(name) < 256;
        if (good) strcpy(table, name);
    }
    p_dbus_message_unref(response);
    return good;
}
static int translate(const char *method_name, const uint32_t *input, int length, uint32_t *output, int capacity) {
    if (length < 0 || length > 80 || capacity < 0) return -1;
    char table[256];
    if (!computer_table(table)) return -1;
    DBusMessage *request = call("com.humanware.service.brailletranslator", "/translator", "braille.translator", method_name);
    if (!request) return -1;
    const char *identifier = table;
    dbus_int32_t cursor = 0;
    p_dbus_message_append_args(request, DBUS_TYPE_STRING, &identifier,
        DBUS_TYPE_ARRAY, DBUS_TYPE_UINT32, &input, length, DBUS_TYPE_INT32, &cursor, DBUS_TYPE_INVALID);
    DBusMessage *response = answer(request);
    if (!response) return -1;
    int count = -1;
    if (!strcmp(p_dbus_message_get_signature(response), "(biaiabauaus)")) {
        DBusMessageIter top, fields, array;
        dbus_bool_t is_forward;
        p_dbus_message_iter_init(response, &top); p_dbus_message_iter_recurse(&top, &fields);
        p_dbus_message_iter_get_basic(&fields, &is_forward);
        /* BrlTranslationResult::getIsForward(): backW correctly returns false.
         * This field describes direction, not translation success. */
        if (is_forward == (!strcmp(method_name, "forwardW"))) {
            for (int i = 0; i < 4; ++i) p_dbus_message_iter_next(&fields);
            p_dbus_message_iter_recurse(&fields, &array);
            const dbus_uint32_t *data;
            p_dbus_message_iter_get_fixed_array(&array, &data, &count);
            if (count < 0 || count > capacity) count = -1;
            if (count > 0) memcpy(output, data, (size_t)count * sizeof(*output));
        }
    }
    p_dbus_message_unref(response);
    return count;
}
int platform_translate(const uint32_t *text, int length, unsigned char *cells, int capacity) {
    uint32_t unicode[160];
    if (capacity > 160) return -1;
    int count = translate("forwardW", text, length, unicode, capacity);
    if (count < 0) return -1;
    for (int i = 0; i < count; ++i) {
        if (unicode[i] < 0x2800 || unicode[i] > 0x28ff) return -1;
        cells[i] = (unsigned char)(unicode[i] - 0x2800);
    }
    return count;
}
int platform_backtranslate(unsigned dots, uint32_t *text, int capacity) {
    if (dots > 255) return -1;
    uint32_t unicode = 0x2800 + dots;
    return translate("backW", &unicode, 1, text, capacity);
}
int platform_frame(const uint32_t *text, int width, int cursor, unsigned long expected) {
    unsigned char cells[160] = { 0 };
    if (width < 1 || width > 80) return 0;
    int count = platform_translate(text, width, cells, sizeof(cells));
    if (count < 0) return 0;
    if (count != width) {
        /* Keep one terminal column per displayed cell. Some computer tables
         * expand unsupported Unicode; show '?' in those columns instead. */
        uint32_t plain[80];
        for (int i = 0; i < width; ++i) plain[i] = text[i] < 128 ? text[i] : '?';
        memset(cells, 0, sizeof(cells));
        count = platform_translate(plain, width, cells, sizeof(cells));
    }
    if (count != width) return 0;
    if (cursor >= 0 && cursor < width) cells[cursor] |= 0xc0;
    if (!platform_pump(0) || !platform_active() || expected != platform_generation()) return 0;
    return write(display, cells, (size_t)width) == width;
}
static void platform_focus_activity(int target_id, const char *target_argument) {
    if (!bus || dead) return;
    int previous = active;
    focus(0);
    unsigned long expected = generation;
    DBusMessage *request = call("com.humanware.service.baker", "/activity_mngr", "hwcommon.activityMngr", "requestFocusChangeWithArgument");
    if (!request) { if (!dead && generation == expected) focus(previous); return; }
    dbus_int32_t id = target_id; const char *argument = target_argument;
    p_dbus_message_append_args(request, DBUS_TYPE_INT32, &id, DBUS_TYPE_STRING, &argument, DBUS_TYPE_INVALID);
    DBusPendingCall *pending = NULL;
    int sent = p_dbus_connection_send_with_reply(bus, request, &pending, 1000);
    p_dbus_message_unref(request);
    p_dbus_connection_flush(bus);
    if (!sent || !pending) { if (!dead && generation == expected) focus(previous); return; }
    /* Continue dispatching Baker's onPause while awaiting its reply; a plain
     * blocking call here would prevent the very handshake we are requesting. */
    while (!p_dbus_pending_call_get_completed(pending)) if (!platform_pump(10)) break;
    DBusMessage *response = p_dbus_pending_call_get_completed(pending) ? p_dbus_pending_call_steal_reply(pending) : NULL;
    if (!response) p_dbus_pending_call_cancel(pending);
    if ((!response || p_dbus_message_get_error_name(response)) && !dead && generation == expected) {
        fputs("Home request failed; restoring shell focus\n", stderr);
        focus(previous);
    }
    if (response) p_dbus_message_unref(response);
    p_dbus_pending_call_unref(pending);
}
void platform_home(void) {
    if (embedding) embedding->home();
    else platform_focus_activity(0, "");
}
void platform_close(void) {
    if (embedding) { bus = NULL; display = -1; embedding = NULL; return; }
    if (display >= 0) close(display);
    if (bus) p_dbus_connection_unref(bus);
    bus = NULL; display = -1;
}
