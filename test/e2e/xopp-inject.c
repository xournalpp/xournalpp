/*
 * xopp-inject - real input injection for the Xournal++ end-to-end suite.
 *
 * Speaks zwlr_virtual_pointer_v1 and zwp_virtual_keyboard_v1 to a wlroots compositor (cage). Events injected this
 * way travel the *real* path: compositor -> wl_pointer / wl_keyboard -> GDK Wayland backend -> GdkEvent ->
 * GtkEventControllers/Gestures -> application handlers. Nothing is emitted in-process.
 *
 * Line protocol on stdin (one command per line, every command answers one line on stdout: "ok" or "err <why>"):
 *   m X Y          absolute pointer motion (surface/output pixels)
 *   b BTN 0|1      button release/press; BTN = left|right|middle|<evdev code>
 *   s AXIS VALUE   scroll, AXIS = v|h, VALUE in wheel steps (negative = up/left). Sends axis + axis_discrete.
 *   sc AXIS VALUE  smooth (finger/touchpad style) scroll, VALUE in pixels, no discrete steps
 *   kd NAME        key down by keysym name (e.g. Control_L, a, Return, F5). No implicit modifiers.
 *   ku NAME        key up
 *   k NAME         press+release; if the keysym needs Shift in the US layout, Shift is wrapped around it
 *   type TEXT...   type TEXT (rest of the line); each char via "k"
 *   sync           wl_display_roundtrip
 *   sleep MS       wait MS milliseconds (processing wayland events meanwhile)
 *   quit
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "virtual-keyboard-unstable-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct wl_display* display;
static struct wl_seat* seat;
static struct zwlr_virtual_pointer_manager_v1* pmgr;
static struct zwp_virtual_keyboard_manager_v1* kmgr;
static struct zwlr_virtual_pointer_v1* ptr;
static struct zwp_virtual_keyboard_v1* kbd;
static uint32_t ext_w = 1280, ext_h = 720;

static struct xkb_context* xctx;
static struct xkb_keymap* xmap;
static struct xkb_state* xstate;
static uint32_t last_dep, last_lat, last_lock, last_grp;

static void reg_global(void* data, struct wl_registry* r, uint32_t name, const char* iface, uint32_t ver) {
    if (!strcmp(iface, wl_seat_interface.name)) {
        seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    } else if (!strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name)) {
        pmgr = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, ver < 2 ? ver : 2);
    } else if (!strcmp(iface, zwp_virtual_keyboard_manager_v1_interface.name)) {
        kmgr = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    }
}
static void reg_remove(void* d, struct wl_registry* r, uint32_t n) {}
static const struct wl_registry_listener reg_listener = {reg_global, reg_remove};

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void sleep_ms(int ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

static int setup_keymap(void) {
    xctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names names = {.rules = "evdev", .model = "pc105", .layout = "us", .variant = "", .options = ""};
    xmap = xkb_keymap_new_from_names(xctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!xmap)
        return -1;
    char* str = xkb_keymap_get_as_string(xmap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!str)
        return -1;
    size_t len = strlen(str) + 1;
    int fd = memfd_create("xopp-inject-keymap", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, (off_t)len) < 0)
        return -1;
    void* m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED)
        return -1;
    memcpy(m, str, len);
    munmap(m, len);
    free(str);
    xstate = xkb_state_new(xmap);
    zwp_virtual_keyboard_v1_keymap(kbd, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)len);
    close(fd);
    return 0;
}

/* Find the evdev keycode + level for a keysym in layout 0. */
static int find_key(xkb_keysym_t sym, uint32_t* evcode, int* level) {
    xkb_keycode_t min = xkb_keymap_min_keycode(xmap), max = xkb_keymap_max_keycode(xmap);
    for (xkb_keycode_t kc = min; kc <= max; kc++) {
        xkb_level_index_t nl = xkb_keymap_num_levels_for_key(xmap, kc, 0);
        for (xkb_level_index_t l = 0; l < nl; l++) {
            const xkb_keysym_t* syms;
            int n = xkb_keymap_key_get_syms_by_level(xmap, kc, 0, l, &syms);
            for (int i = 0; i < n; i++) {
                if (syms[i] == sym) {
                    *evcode = kc - 8;
                    *level = (int)l;
                    return 0;
                }
            }
        }
    }
    return -1;
}

static xkb_keysym_t sym_from_name(const char* name) {
    xkb_keysym_t s = xkb_keysym_from_name(name, XKB_KEYSYM_NO_FLAGS);
    if (s == XKB_KEY_NoSymbol && strlen(name) == 1) {
        s = xkb_utf32_to_keysym((unsigned char)name[0]);
    }
    return s;
}


/* A wlroots virtual keyboard does not derive wl_keyboard.modifiers from raw key events: track the modifier state
 * ourselves with xkbcommon and push it explicitly, exactly like a physical keyboard's compositor would. */
static void send_key(uint32_t evcode, int down) {
    zwp_virtual_keyboard_v1_key(kbd, now_ms(), evcode,
                                down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
    xkb_state_update_key(xstate, evcode + 8, down ? XKB_KEY_DOWN : XKB_KEY_UP);
    uint32_t dep = xkb_state_serialize_mods(xstate, XKB_STATE_MODS_DEPRESSED);
    uint32_t lat = xkb_state_serialize_mods(xstate, XKB_STATE_MODS_LATCHED);
    uint32_t lock = xkb_state_serialize_mods(xstate, XKB_STATE_MODS_LOCKED);
    uint32_t grp = xkb_state_serialize_layout(xstate, XKB_STATE_LAYOUT_EFFECTIVE);
    if (dep != last_dep || lat != last_lat || lock != last_lock || grp != last_grp) {
        zwp_virtual_keyboard_v1_modifiers(kbd, dep, lat, lock, grp);
        last_dep = dep;
        last_lat = lat;
        last_lock = lock;
        last_grp = grp;
    }
}

static int key_event(const char* name, int down) {
    xkb_keysym_t s = sym_from_name(name);
    uint32_t code;
    int lvl;
    if (s == XKB_KEY_NoSymbol || find_key(s, &code, &lvl))
        return -1;
    send_key(code, down);
    wl_display_flush(display);
    return 0;
}

static int key_tap(const char* name) {
    xkb_keysym_t s = sym_from_name(name);
    uint32_t code, shift;
    int lvl, shiftlvl;
    if (s == XKB_KEY_NoSymbol || find_key(s, &code, &lvl))
        return -1;
    int needShift = lvl == 1;
    if (needShift) {
        find_key(XKB_KEY_Shift_L, &shift, &shiftlvl);
        send_key(shift, 1);
    }
    send_key(code, 1);
    wl_display_flush(display);
    sleep_ms(8);
    send_key(code, 0);
    if (needShift)
        send_key(shift, 0);
    wl_display_flush(display);
    return 0;
}

static const char* utf8_name(const char** p, char* buf) {
    /* single (possibly multibyte) character -> keysym name buffer */
    unsigned char c = (unsigned char)**p;
    if (c < 0x80) {
        buf[0] = (char)c;
        buf[1] = 0;
        (*p)++;
        return buf;
    }
    /* decode utf8 to codepoint -> "Uxxxx" name */
    uint32_t cp = 0;
    int n = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : 1;
    cp = c & (0x3F >> n);
    (*p)++;
    for (int i = 0; i < n; i++, (*p)++) cp = (cp << 6) | ((unsigned char)**p & 0x3F);
    snprintf(buf, 16, "U%04X", cp);
    return buf;
}

static int parse_btn(const char* s) {
    if (!strcmp(s, "left"))
        return 0x110;
    if (!strcmp(s, "right"))
        return 0x111;
    if (!strcmp(s, "middle"))
        return 0x112;
    return (int)strtol(s, NULL, 0);
}

static void handle(char* line) {
    char* nl = strchr(line, '\n');
    if (nl)
        *nl = 0;
    char cmd[32] = {0};
    char a1[256] = {0}, a2[64] = {0};
    int n = sscanf(line, "%31s %255s %63s", cmd, a1, a2);
    if (n < 1) {
        printf("ok\n");
        return;
    }
    if (!strcmp(cmd, "m") && n >= 3) {
        double x = atof(a1), y = atof(a2);
        zwlr_virtual_pointer_v1_motion_absolute(ptr, now_ms(), (uint32_t)x, (uint32_t)y, ext_w, ext_h);
        zwlr_virtual_pointer_v1_frame(ptr);
    } else if (!strcmp(cmd, "b") && n >= 3) {
        zwlr_virtual_pointer_v1_button(ptr, now_ms(), (uint32_t)parse_btn(a1),
                                       atoi(a2) ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
        zwlr_virtual_pointer_v1_frame(ptr);
    } else if ((!strcmp(cmd, "s") || !strcmp(cmd, "sc")) && n >= 3) {
        uint32_t axis = a1[0] == 'h' ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : WL_POINTER_AXIS_VERTICAL_SCROLL;
        double v = atof(a2);
        if (!strcmp(cmd, "s")) {
            zwlr_virtual_pointer_v1_axis_source(ptr, WL_POINTER_AXIS_SOURCE_WHEEL);
            zwlr_virtual_pointer_v1_axis_discrete(ptr, now_ms(), axis, wl_fixed_from_double(v * 15.0),
                                                  (int32_t)(v < 0 ? -1 : 1) * (int32_t)(v < 0 ? -v : v));
        } else {
            zwlr_virtual_pointer_v1_axis_source(ptr, WL_POINTER_AXIS_SOURCE_FINGER);
            zwlr_virtual_pointer_v1_axis(ptr, now_ms(), axis, wl_fixed_from_double(v));
        }
        zwlr_virtual_pointer_v1_frame(ptr);
    } else if (!strcmp(cmd, "kd") && n >= 2) {
        if (key_event(a1, 1)) {
            printf("err keysym %s\n", a1);
            fflush(stdout);
            return;
        }
    } else if (!strcmp(cmd, "ku") && n >= 2) {
        if (key_event(a1, 0)) {
            printf("err keysym %s\n", a1);
            fflush(stdout);
            return;
        }
    } else if (!strcmp(cmd, "k") && n >= 2) {
        if (key_tap(a1)) {
            printf("err keysym %s\n", a1);
            fflush(stdout);
            return;
        }
    } else if (!strcmp(cmd, "type")) {
        const char* p = line + 4;
        if (*p == ' ')
            p++;
        while (*p) {
            char nm[16];
            const char* name = utf8_name(&p, nm);
            if (!strcmp(name, " "))
                name = "space";
            else if (!strcmp(name, "\t"))
                name = "Tab";
            if (key_tap(name)) {
                printf("err keysym %s\n", name);
                fflush(stdout);
                return;
            }
            sleep_ms(6);
        }
    } else if (!strcmp(cmd, "sync")) {
        wl_display_roundtrip(display);
    } else if (!strcmp(cmd, "sleep") && n >= 2) {
        sleep_ms(atoi(a1));
    } else if (!strcmp(cmd, "quit")) {
        printf("ok\n");
        fflush(stdout);
        exit(0);
    } else {
        printf("err unknown command\n");
        fflush(stdout);
        return;
    }
    wl_display_flush(display);
    printf("ok\n");
    fflush(stdout);
}

int main(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "-W"))
            ext_w = (uint32_t)atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "-H"))
            ext_h = (uint32_t)atoi(argv[i + 1]);
    }
    display = wl_display_connect(NULL);
    if (!display) {
        fprintf(stderr, "xopp-inject: cannot connect to wayland display\n");
        return 1;
    }
    struct wl_registry* reg = wl_display_get_registry(display);
    wl_registry_add_listener(reg, &reg_listener, NULL);
    wl_display_roundtrip(display);
    if (!seat || !pmgr || !kmgr) {
        fprintf(stderr, "xopp-inject: compositor lacks seat/virtual-pointer/virtual-keyboard (seat=%p ptr=%p kbd=%p)\n",
                (void*)seat, (void*)pmgr, (void*)kmgr);
        return 1;
    }
    ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(pmgr, seat);
    kbd = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(kmgr, seat);
    if (setup_keymap()) {
        fprintf(stderr, "xopp-inject: keymap setup failed\n");
        return 1;
    }
    wl_display_roundtrip(display);
    printf("ready\n");
    fflush(stdout);

    char* line = NULL;
    size_t cap = 0;
    while (getline(&line, &cap, stdin) > 0) handle(line);
    return 0;
}
