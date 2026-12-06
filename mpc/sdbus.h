/* sdbus.h: the part of systemd's sd-bus API that lrbt uses, loaded from the MPC's own libsystemd.so.0 at run time
 * (dlopen): no systemd headers or libraries are needed to build, and an MPC without it only has no Bluetooth.
 * The prototypes are those of systemd's public API (sd-bus.h, LGPL-2.1-or-later), declared here; nothing of systemd is
 * copied or linked into lrbt. */
#ifndef SDBUS_H
#define SDBUS_H
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>

typedef struct sd_bus sd_bus;
typedef struct sd_bus_message sd_bus_message;
typedef struct sd_bus_slot sd_bus_slot;
typedef struct { const char *name, *message; int _need_free; } sd_bus_error;
#define SD_BUS_ERROR_NULL {NULL, NULL, 0}
typedef int (*sd_bus_message_handler_t)(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);

#define SDBUS_FUNCS \
    X(int, sd_bus_open_system, (sd_bus **)) \
    X(sd_bus *, sd_bus_flush_close_unref, (sd_bus *)) \
    X(int, sd_bus_get_fd, (sd_bus *)) \
    X(int, sd_bus_get_events, (sd_bus *)) \
    X(int, sd_bus_get_timeout, (sd_bus *, uint64_t *)) \
    X(int, sd_bus_process, (sd_bus *, sd_bus_message **)) \
    X(int, sd_bus_flush, (sd_bus *)) \
    X(int, sd_bus_add_object, (sd_bus *, sd_bus_slot **, const char *, sd_bus_message_handler_t, void *)) \
    X(int, sd_bus_add_match, (sd_bus *, sd_bus_slot **, const char *, sd_bus_message_handler_t, void *)) \
    X(int, sd_bus_call_method, (sd_bus *, const char *, const char *, const char *, const char *, sd_bus_error *, sd_bus_message **, const char *, ...)) \
    X(int, sd_bus_call_method_async, (sd_bus *, sd_bus_slot **, const char *, const char *, const char *, const char *, sd_bus_message_handler_t, void *, const char *, ...)) \
    X(int, sd_bus_message_new_method_call, (sd_bus *, sd_bus_message **, const char *, const char *, const char *, const char *)) \
    X(int, sd_bus_call, (sd_bus *, sd_bus_message *, uint64_t, sd_bus_error *, sd_bus_message **)) \
    X(int, sd_bus_call_async, (sd_bus *, sd_bus_slot **, sd_bus_message *, sd_bus_message_handler_t, void *, uint64_t)) \
    X(int, sd_bus_message_append, (sd_bus_message *, const char *, ...)) \
    X(int, sd_bus_message_append_array, (sd_bus_message *, char, const void *, size_t)) \
    X(int, sd_bus_message_open_container, (sd_bus_message *, char, const char *)) \
    X(int, sd_bus_message_close_container, (sd_bus_message *)) \
    X(int, sd_bus_message_read, (sd_bus_message *, const char *, ...)) \
    X(int, sd_bus_message_read_array, (sd_bus_message *, char, const void **, size_t *)) \
    X(int, sd_bus_message_enter_container, (sd_bus_message *, char, const char *)) \
    X(int, sd_bus_message_exit_container, (sd_bus_message *)) \
    X(int, sd_bus_message_peek_type, (sd_bus_message *, char *, const char **)) \
    X(int, sd_bus_message_skip, (sd_bus_message *, const char *)) \
    X(const char *, sd_bus_message_get_member, (sd_bus_message *)) \
    X(const char *, sd_bus_message_get_interface, (sd_bus_message *)) \
    X(const char *, sd_bus_message_get_path, (sd_bus_message *)) \
    X(const char *, sd_bus_message_get_sender, (sd_bus_message *)) \
    X(int, sd_bus_message_is_method_call, (sd_bus_message *, const char *, const char *)) \
    X(int, sd_bus_message_is_method_error, (sd_bus_message *, const char *)) \
    X(const sd_bus_error *, sd_bus_message_get_error, (sd_bus_message *)) \
    X(int, sd_bus_reply_method_return, (sd_bus_message *, const char *, ...)) \
    X(int, sd_bus_reply_method_errorf, (sd_bus_message *, const char *, const char *, ...)) \
    X(int, sd_bus_message_new_method_return, (sd_bus_message *, sd_bus_message **)) \
    X(int, sd_bus_send, (sd_bus *, sd_bus_message *, uint64_t *)) \
    X(sd_bus_message *, sd_bus_message_ref, (sd_bus_message *)) \
    X(sd_bus_message *, sd_bus_message_unref, (sd_bus_message *)) \
    X(sd_bus_slot *, sd_bus_slot_unref, (sd_bus_slot *)) \
    X(void, sd_bus_error_free, (sd_bus_error *))

#define X(r, n, a) static r(*n) a;
SDBUS_FUNCS
#undef X

/* 0 when every function was found */
static int sdbus_load(void) {
    void *h = dlopen("libsystemd.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "lrbt: no libsystemd.so.0: %s\n", dlerror()); return -1; }
    int bad = 0;
#define X(r, n, a) if (!(*(void **)&n = dlsym(h, #n))) { fprintf(stderr, "lrbt: libsystemd lacks %s\n", #n); bad = 1; }
    SDBUS_FUNCS
#undef X
    return bad ? -1 : 0;
}
#endif
