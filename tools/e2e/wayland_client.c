// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The b3ed Authors
// Вспомогательный клиент изолированного KWin: ввод, обмен текстом и тестовый IME.
// В редактор не линкуется. Заголовки стандартных протоколов генерирует wayland.py.
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#ifdef __FreeBSD__
#include <dev/evdev/input-event-codes.h>
#else
#include <linux/input-event-codes.h>
#endif
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <uchar.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "data-control.h"
#include "input-method.h"

// Wire-схема тестового расширения KWin, версия 4 (без зависимости от KDE SDK):
// https://invent.kde.org/libraries/plasma-wayland-protocols/-/blob/master/src/protocols/fake-input.xml
static const struct wl_message input_requests[] = {
    {"authenticate", "ss", NULL},  {"pointer_motion", "ff", NULL},
    {"button", "uu", NULL},        {"axis", "uf", NULL},
    {"touch_down", "2uff", NULL},  {"touch_motion", "2uff", NULL},
    {"touch_up", "2u", NULL},      {"touch_cancel", "2", NULL},
    {"touch_frame", "2", NULL},    {"pointer_motion_absolute", "3ff", NULL},
    {"keyboard_key", "4uu", NULL},
};
static const struct wl_interface input_interface = {
    "org_kde_kwin_fake_input", 4, 11, input_requests, 0, NULL,
};

static struct wl_display* display;
static struct wl_proxy* input;
static struct wl_seat* seat;
static struct ext_data_control_manager_v1* data_manager;
static struct zwp_input_method_v1* input_method;
static struct zwp_input_method_context_v1* ime_context;
static uint32_t ime_serial;
static struct ext_data_control_offer_v1 *clipboard_offer, *primary_offer;
static const char* offered_text;

_Noreturn static void fail(const char* message) {
    fprintf(stderr, "wayland_client: %s\n", message);
    exit(1);
}

static void sync_display(void) {
    if (wl_display_roundtrip(display) < 0) fail("Wayland connection failed");
}

static void pause_ms(long milliseconds) {
    struct timespec delay = {milliseconds / 1000, (milliseconds % 1000) * 1000000};
    while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {
    }
}

static void global(void* data, struct wl_registry* registry, uint32_t name, const char* interface,
                   uint32_t version) {
    if (!strcmp(interface, input_interface.name) && version >= 4)
        input = wl_registry_bind(registry, name, &input_interface, 4);
    else if (!strcmp(interface, "wl_seat"))
        seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    else if (!strcmp(interface, "ext_data_control_manager_v1"))
        data_manager = wl_registry_bind(registry, name, &ext_data_control_manager_v1_interface, 1);
    else if (!strcmp(interface, "zwp_input_method_v1"))
        input_method = wl_registry_bind(registry, name, &zwp_input_method_v1_interface, 1);
}

static void global_remove(void* data, struct wl_registry* registry, uint32_t name) {}

static void key(uint32_t code, uint32_t state) {
    wl_proxy_marshal(input, 10, code, state);
    sync_display();
    pause_ms(20);
}

static uint32_t keycode(struct xkb_keymap* map, xkb_keysym_t symbol, bool* shift) {
    for (xkb_keycode_t code = xkb_keymap_min_keycode(map); code <= xkb_keymap_max_keycode(map);
         ++code) {
        for (xkb_level_index_t level = 0; level < 2; ++level) {
            const xkb_keysym_t* symbols;
            int count = xkb_keymap_key_get_syms_by_level(map, code, 0, level, &symbols);
            if (count == 1 && symbols[0] == symbol) {
                *shift = level != 0;
                return code - 8;  // XKB → evdev
            }
        }
    }
    fail("symbol is absent from the test keyboard layout");
    return 0;
}

static void tap(struct xkb_keymap* map, xkb_keysym_t symbol) {
    bool shift = false;
    uint32_t code = keycode(map, symbol, &shift);
    if (shift) key(KEY_LEFTSHIFT, 1);
    key(code, 1);
    key(code, 0);
    if (shift) key(KEY_LEFTSHIFT, 0);
}

static void keys(int argc, char** argv) {
    if (!input) fail("KWin fake-input v4 is unavailable");
    wl_proxy_marshal(input, 0, "b3ed e2e", "input in a private virtual compositor");
    struct xkb_context* context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    const struct xkb_rule_names names = {.layout = "us"};
    struct xkb_keymap* map =
        xkb_keymap_new_from_names(context, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!map) fail("cannot load the test keyboard layout");
    for (int i = 0; i < argc; ++i) {
        const char* step = argv[i];
        if (!strncmp(step, "sleep:", 6)) {
            pause_ms((long)(atof(step + 6) * 1000));
        } else if (!strncmp(step, "text:", 5)) {
            const char* text = step + 5;
            mbstate_t state = {0};
            while (*text) {
                char32_t cp;
                size_t length = mbrtoc32(&cp, text, strlen(text), &state);
                if (length == (size_t)-1 || length == (size_t)-2) fail("invalid UTF-8 text");
                tap(map, cp == '\n' ? XKB_KEY_Return : xkb_utf32_to_keysym(cp));
                text += length;
            }
        } else if (!strncmp(step, "click:", 6)) {
            int x, y, button;
            if (sscanf(step + 6, "%d,%d,%d", &x, &y, &button) != 3 || button < 1 || button > 3)
                fail("expected click:x,y,button (1=left, 2=middle, 3=right)");
            wl_proxy_marshal(input, 9, wl_fixed_from_int(x), wl_fixed_from_int(y));
            sync_display();
            const uint32_t buttons[] = {BTN_LEFT, BTN_MIDDLE, BTN_RIGHT};
            wl_proxy_marshal(input, 2, buttons[button - 1], 1U);
            sync_display();
            wl_proxy_marshal(input, 2, buttons[button - 1], 0U);
            sync_display();
        } else {
            char* combo = strdup(step);
            char* part = strtok(combo, "+");
            uint32_t modifiers[4];
            size_t count = 0;
            while (part) {
                char* next = strtok(NULL, "+");
                if (next) {
                    if (count == 4) fail("too many modifiers");
                    uint32_t code;
                    if (!strcmp(part, "ctrl"))
                        code = KEY_LEFTCTRL;
                    else if (!strcmp(part, "shift"))
                        code = KEY_LEFTSHIFT;
                    else if (!strcmp(part, "alt"))
                        code = KEY_LEFTALT;
                    else if (!strcmp(part, "super"))
                        code = KEY_LEFTMETA;
                    else
                        fail("unknown modifier");
                    modifiers[count++] = code;
                    key(code, 1);
                } else {
                    xkb_keysym_t symbol = xkb_keysym_from_name(part, XKB_KEYSYM_NO_FLAGS);
                    if (!symbol) fail("unknown key");
                    tap(map, symbol);
                }
                part = next;
            }
            while (count) key(modifiers[--count], 0);
            free(combo);
        }
    }
    xkb_keymap_unref(map);
    xkb_context_unref(context);
}

static void offer_mime(void* data, struct ext_data_control_offer_v1* offer, const char* mime) {}
static const struct ext_data_control_offer_v1_listener offer_listener = {offer_mime};
static void data_offer(void* data, struct ext_data_control_device_v1* device,
                       struct ext_data_control_offer_v1* offer) {
    ext_data_control_offer_v1_add_listener(offer, &offer_listener, NULL);
}
static void selection(void* data, struct ext_data_control_device_v1* device,
                      struct ext_data_control_offer_v1* offer) {
    clipboard_offer = offer;
}
static void primary(void* data, struct ext_data_control_device_v1* device,
                    struct ext_data_control_offer_v1* offer) {
    primary_offer = offer;
}
static void finished(void* data, struct ext_data_control_device_v1* device) {
    fail("data device finished");
}
static const struct ext_data_control_device_v1_listener data_listener = {
    data_offer,
    selection,
    finished,
    primary,
};

static void source_send(void* data, struct ext_data_control_source_v1* source, const char* mime,
                        int32_t fd) {
    size_t offset = 0, size = strlen(offered_text);
    while (offset < size) {
        ssize_t written = write(fd, offered_text + offset, size - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) break;
        offset += (size_t)written;
    }
    close(fd);
}
static void source_cancelled(void* data, struct ext_data_control_source_v1* source) {}
static const struct ext_data_control_source_v1_listener source_listener = {source_send,
                                                                           source_cancelled};

static void clipboard(bool is_primary, const char* text) {
    if (!data_manager || !seat) fail("ext-data-control v1 is unavailable");
    struct ext_data_control_device_v1* device =
        ext_data_control_manager_v1_get_data_device(data_manager, seat);
    ext_data_control_device_v1_add_listener(device, &data_listener, NULL);
    sync_display();
    if (text) {
        if (strlen(text) > 4096) fail("test clipboard text is too large");
        offered_text = text;
        struct ext_data_control_source_v1* source =
            ext_data_control_manager_v1_create_data_source(data_manager);
        ext_data_control_source_v1_add_listener(source, &source_listener, NULL);
        ext_data_control_source_v1_offer(source, "text/plain;charset=utf-8");
        ext_data_control_source_v1_offer(source, "text/plain");
        if (is_primary)
            ext_data_control_device_v1_set_primary_selection(device, source);
        else
            ext_data_control_device_v1_set_selection(device, source);
        sync_display();
        puts("ready");
        fflush(stdout);
        while (wl_display_dispatch(display) >= 0) {
        }
        fail("clipboard server lost its connection");
    } else {
        struct ext_data_control_offer_v1* offer = is_primary ? primary_offer : clipboard_offer;
        if (!offer) fail("selection is empty");
        int pipe_fds[2];
        if (pipe(pipe_fds) < 0) fail("cannot create clipboard pipe");
        ext_data_control_offer_v1_receive(offer, "text/plain;charset=utf-8", pipe_fds[1]);
        close(pipe_fds[1]);
        sync_display();
        char buffer[4096];
        ssize_t count;
        while ((count = read(pipe_fds[0], buffer, sizeof(buffer))) > 0)
            if (fwrite(buffer, 1, (size_t)count, stdout) != (size_t)count)
                fail("cannot write clipboard text");
        close(pipe_fds[0]);
    }
}

static void surrounding(void* data, struct zwp_input_method_context_v1* context, const char* text,
                        uint32_t cursor, uint32_t anchor) {}
static void reset(void* data, struct zwp_input_method_context_v1* context) {}
static void content_type(void* data, struct zwp_input_method_context_v1* context, uint32_t hint,
                         uint32_t purpose) {}
static void invoke(void* data, struct zwp_input_method_context_v1* context, uint32_t button,
                   uint32_t index) {}
static void commit_state(void* data, struct zwp_input_method_context_v1* context, uint32_t serial) {
    ime_serial = serial;
}
static void language(void* data, struct zwp_input_method_context_v1* context,
                     const char* language) {}
static const struct zwp_input_method_context_v1_listener context_listener = {
    surrounding, reset, content_type, invoke, commit_state, language,
};
static void activate(void* data, struct zwp_input_method_v1* method,
                     struct zwp_input_method_context_v1* context) {
    ime_context = context;
    zwp_input_method_context_v1_add_listener(context, &context_listener, NULL);
}
static void deactivate(void* data, struct zwp_input_method_v1* method,
                       struct zwp_input_method_context_v1* context) {
    if (ime_context == context) ime_context = NULL;
    zwp_input_method_context_v1_destroy(context);
}
static const struct zwp_input_method_v1_listener method_listener = {activate, deactivate};

static void ime(const char* path) {
    if (!input_method) fail("input-method v1 is unavailable on the trusted connection");
    zwp_input_method_v1_add_listener(input_method, &method_listener, NULL);
    sync_display();
    int server = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (strlen(path) >= sizeof(address.sun_path)) fail("IME control path is too long");
    strcpy(address.sun_path, path);
    if (server < 0 || bind(server, (struct sockaddr*)&address, sizeof(address)) < 0 ||
        listen(server, 4) < 0)
        fail("cannot create IME control socket");
    for (;;) {
        wl_display_dispatch_pending(display);
        wl_display_flush(display);
        struct pollfd fds[] = {{wl_display_get_fd(display), POLLIN, 0}, {server, POLLIN, 0}};
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            fail("IME poll failed");
        }
        if (fds[0].revents && wl_display_dispatch(display) < 0) fail("IME connection failed");
        if (fds[1].revents) {
            int client = accept(server, NULL, NULL);
            if (client < 0) fail("IME accept failed");
            char command[4096];
            ssize_t count = recv(client, command, sizeof(command) - 1, 0);
            if (count > 0) {
                command[count] = 0;
                sync_display();
                const char* reply = "inactive";
                if (ime_context) {
                    reply = "ok";
                    if (!strncmp(command, "preedit:", 8)) {
                        zwp_input_method_context_v1_preedit_cursor(ime_context,
                                                                   (int32_t)strlen(command + 8));
                        zwp_input_method_context_v1_preedit_string(ime_context, ime_serial,
                                                                   command + 8, "");
                    } else if (!strncmp(command, "commit:", 7)) {
                        zwp_input_method_context_v1_commit_string(ime_context, ime_serial,
                                                                  command + 7);
                    } else if (strcmp(command, "status"))
                        reply = "unknown command";
                    sync_display();
                }
                send(client, reply, strlen(reply), MSG_NOSIGNAL);
            }
            close(client);
        }
    }
}

int main(int argc, char** argv) {
    const char* private_runtime = getenv("B3ED_E2E_WAYLAND_RUNTIME");
    const char* runtime = getenv("XDG_RUNTIME_DIR");
    if (!private_runtime || !runtime || strcmp(private_runtime, runtime))
        fail("run through wayland.py in its private compositor");
    setlocale(LC_CTYPE, "C.UTF-8");
    signal(SIGPIPE, SIG_IGN);
    alarm(60);  // Зависший обмен не удерживает прогон навсегда.
    display = wl_display_connect(NULL);
    if (!display) fail("cannot connect to the private compositor");
    struct wl_registry* registry = wl_display_get_registry(display);
    const struct wl_registry_listener listener = {global, global_remove};
    wl_registry_add_listener(registry, &listener, NULL);
    sync_display();
    if (argc >= 2 && !strcmp(argv[1], "keys"))
        keys(argc - 2, argv + 2);
    else if (argc >= 3 && !strcmp(argv[1], "clipboard"))
        clipboard(!strcmp(argv[2], "primary"), argc > 3 ? argv[3] : NULL);
    else if (argc == 3 && !strcmp(argv[1], "ime")) {
        alarm(0);
        ime(argv[2]);
    } else
        fail("expected keys STEPS... | clipboard clipboard/primary [TEXT] | ime SOCKET");
    wl_display_disconnect(display);
    return 0;
}
