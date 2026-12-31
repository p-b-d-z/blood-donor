// Linux desktop glue for Blood Donor: X11 _NET_WM_ICON and a StatusNotifierItem tray icon.
// Kept in the app host layer so the vendored ui package stays app-agnostic.
#define _POSIX_C_SOURCE 200809L
#include "host_icons_dbus.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xcb/xcb.h>

#include "host_icons_data.h"

extern uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b);
extern uint64_t blood_ui_set_visible(uint64_t host, uint64_t visible);
extern uint64_t blood_linux_window_has_csd(uint64_t host);
extern uint64_t blood_linux_window_begin_move(uint64_t host);
extern uint64_t blood_linux_window_begin_resize(uint64_t host, uint32_t edge);
extern uint64_t blood_linux_window_minimize(uint64_t host);
extern uint64_t blood_linux_window_set_maximized(uint64_t host, uint64_t maximized);
extern uint64_t blood_linux_window_is_maximized(uint64_t host);

#define DON_SNI_PATH "/StatusNotifierItem"
#define DON_SNI_IFACE "org.kde.StatusNotifierItem"
#define DON_SNI_WATCHER "org.kde.StatusNotifierWatcher"
#define DON_MENU_PATH "/MenuBar"
#define DON_MENU_IFACE "com.canonical.dbusmenu"
#define DON_EV_QUIT 10u
#define DON_EV_HOTKEY 11u
#define DON_QUIT_APP 1u
#define DON_TRAY_ACTION_SETTINGS 1u
#define DON_TRAY_ACTION_BACKUP 2u
#define DON_TRAY_ACTION_SYNC 3u
#define DON_TRAY_ACTION_RESTORE 4u
#define DON_TRAY_ACTION_SHOW 5u

#define DON_MENU_ID_STATUS 1
#define DON_MENU_ID_SEP1 2
#define DON_MENU_ID_SHOW 3
#define DON_MENU_ID_BACKUP 4
#define DON_MENU_ID_SYNC 5
#define DON_MENU_ID_RESTORE 6
#define DON_MENU_ID_SETTINGS 7
#define DON_MENU_ID_SEP2 8
#define DON_MENU_ID_QUIT 9

typedef struct {
    uint64_t host;
    xcb_window_t xwin;
    char display[256];
    char service[128];
    atomic_bool want_show;
    atomic_bool shutdown;
    pthread_t thread;
    bool thread_started;
} HostIcons;

static HostIcons g_icons;
static uint8_t g_icon32[32u * 32u * 4u];
static uint8_t g_icon64[64u * 64u * 4u];
static pthread_mutex_t g_status_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_status[160] = "Ready";
static uint32_t g_menu_revision = 1u;
static bool g_status_dirty = false;

static void read_status_copy(char *out, size_t cap) {
    if (!out || cap == 0u) return;
    pthread_mutex_lock(&g_status_mu);
    snprintf(out, cap, "%s", g_status);
    pthread_mutex_unlock(&g_status_mu);
}

static uint32_t current_menu_revision(void) {
    pthread_mutex_lock(&g_status_mu);
    uint32_t rev = g_menu_revision;
    pthread_mutex_unlock(&g_status_mu);
    return rev;
}

void donor_host_icons_set_status(const uint8_t *text, uint64_t len) {
    char next[sizeof(g_status)];
    size_t n = text ? (size_t)len : 0u;
    if (n >= sizeof(next)) n = sizeof(next) - 1u;
    if (n > 0u) memcpy(next, text, n);
    next[n] = '\0';
    pthread_mutex_lock(&g_status_mu);
    if (strcmp(g_status, next) != 0) {
        memcpy(g_status, next, n + 1u);
        g_menu_revision++;
        g_status_dirty = true;
    }
    pthread_mutex_unlock(&g_status_mu);
}

static void icon_to_network_bytes(const uint32_t *src, uint8_t *dst, int side) {
    size_t n = (size_t)side * (size_t)side;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = src[i];
        dst[i * 4u + 0u] = (uint8_t)((p >> 24) & 0xffu);
        dst[i * 4u + 1u] = (uint8_t)((p >> 16) & 0xffu);
        dst[i * 4u + 2u] = (uint8_t)((p >> 8) & 0xffu);
        dst[i * 4u + 3u] = (uint8_t)(p & 0xffu);
    }
}

static xcb_atom_t intern_atom(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(
        c, xcb_intern_atom(c, 0u, (uint16_t)strlen(name), name), NULL);
    xcb_atom_t atom = reply ? reply->atom : XCB_ATOM_NONE;
    free(reply);
    return atom;
}

static bool window_has_pid(xcb_connection_t *c, xcb_window_t win, xcb_atom_t pid_atom) {
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        c, xcb_get_property(c, 0u, win, pid_atom, XCB_ATOM_CARDINAL, 0u, 1u), NULL);
    bool match = false;
    if (reply && reply->type == XCB_ATOM_CARDINAL && reply->format == 32 && reply->value_len >= 1u) {
        uint32_t pid = *(const uint32_t *)xcb_get_property_value(reply);
        match = pid == (uint32_t)getpid();
    }
    free(reply);
    return match;
}

static xcb_window_t find_own_window_rec(xcb_connection_t *c, xcb_window_t win, xcb_atom_t pid_atom, int depth) {
    if (window_has_pid(c, win, pid_atom)) return win;
    if (depth <= 0) return XCB_WINDOW_NONE;
    xcb_query_tree_reply_t *tree = xcb_query_tree_reply(c, xcb_query_tree(c, win), NULL);
    if (!tree) return XCB_WINDOW_NONE;
    xcb_window_t found = XCB_WINDOW_NONE;
    int n = xcb_query_tree_children_length(tree);
    xcb_window_t *children = xcb_query_tree_children(tree);
    for (int i = 0; i < n && found == XCB_WINDOW_NONE; i++) {
        found = find_own_window_rec(c, children[i], pid_atom, depth - 1);
    }
    free(tree);
    return found;
}

static xcb_window_t find_own_window(xcb_connection_t *c) {
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    if (!it.rem) return XCB_WINDOW_NONE;
    xcb_atom_t pid_atom = intern_atom(c, "_NET_WM_PID");
    if (pid_atom == XCB_ATOM_NONE) return XCB_WINDOW_NONE;
    xcb_window_t root = it.data->root;
    // A compositor may reparent the client, so walk a few levels below the root.
    return find_own_window_rec(c, root, pid_atom, 3);
}

static bool set_x11_icon_once(HostIcons *st) {
    const char *disp = getenv("DISPLAY");
    if (!disp || !disp[0]) return false;
    if (strlen(disp) >= sizeof(st->display)) return false;
    xcb_connection_t *c = xcb_connect(disp, NULL);
    if (!c || xcb_connection_has_error(c)) {
        if (c) xcb_disconnect(c);
        return false;
    }
    xcb_window_t win = find_own_window(c);
    if (win == XCB_WINDOW_NONE) {
        xcb_disconnect(c);
        return false;
    }
    xcb_atom_t icon_atom = intern_atom(c, "_NET_WM_ICON");
    if (icon_atom == XCB_ATOM_NONE) {
        xcb_disconnect(c);
        return false;
    }
    const struct { int side; const uint32_t *pixels; } sizes[] = {
        { 16, DON_ICON_16_ARGB },
        { 32, DON_ICON_32_ARGB },
        { 64, DON_ICON_64_ARGB },
    };
    size_t words = 0u;
    for (size_t i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        words += 2u + (size_t)sizes[i].side * (size_t)sizes[i].side;
    }
    uint32_t *data = (uint32_t *)malloc(words * sizeof(uint32_t));
    if (!data) {
        xcb_disconnect(c);
        return false;
    }
    size_t at = 0u;
    for (size_t i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        int side = sizes[i].side;
        data[at++] = (uint32_t)side;
        data[at++] = (uint32_t)side;
        memcpy(&data[at], sizes[i].pixels, (size_t)side * (size_t)side * sizeof(uint32_t));
        at += (size_t)side * (size_t)side;
    }
    xcb_void_cookie_t ck = xcb_change_property_checked(
        c, XCB_PROP_MODE_REPLACE, win, icon_atom, XCB_ATOM_CARDINAL, 32u,
        (uint32_t)words, data);
    xcb_generic_error_t *err = xcb_request_check(c, ck);
    free(err);
    free(data);
    st->xwin = win;
    memcpy(st->display, disp, strlen(disp) + 1u);
    xcb_disconnect(c);
    return true;
}

static void set_x11_icon(HostIcons *st) {
    const char *disp = getenv("DISPLAY");
    if (!disp || !disp[0]) return;
    // The window was just created on another connection; retry until the server has it.
    for (int attempt = 0; attempt < 30; attempt++) {
        if (set_x11_icon_once(st)) return;
        struct timespec pause = { 0, 10000000L };
        nanosleep(&pause, NULL);
    }
}

static void post_tray_action(HostIcons *st, uint32_t action) {
    if (st->host != 0u) {
        blood_ui_post_event(st->host, DON_EV_HOTKEY, 0u, (int64_t)action, 0);
    }
}

static void show_window_from_tray(HostIcons *st) {
    atomic_store(&st->want_show, true);
    if (st->host != 0u) blood_ui_set_visible(st->host, 1u);
    post_tray_action(st, DON_TRAY_ACTION_SHOW);
    if (st->xwin == XCB_WINDOW_NONE || st->display[0] == '\0') return;
    xcb_connection_t *c = xcb_connect(st->display, NULL);
    if (!c || xcb_connection_has_error(c)) {
        if (c) xcb_disconnect(c);
        return;
    }
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    if (!screen) {
        xcb_disconnect(c);
        return;
    }
    xcb_atom_t active_atom = intern_atom(c, "_NET_ACTIVE_WINDOW");
    xcb_map_window(c, st->xwin);
    if (active_atom != XCB_ATOM_NONE) {
        xcb_client_message_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.response_type = XCB_CLIENT_MESSAGE;
        ev.format = 32u;
        ev.window = st->xwin;
        ev.type = active_atom;
        ev.data.data32[0] = 2u;
        ev.data.data32[1] = XCB_CURRENT_TIME;
        xcb_send_event(c, 0, screen->root,
                       XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                       (const char *)&ev);
    }
    uint32_t stack = XCB_STACK_MODE_ABOVE;
    xcb_configure_window(c, st->xwin, XCB_CONFIG_WINDOW_STACK_MODE, &stack);
    xcb_flush(c);
    xcb_disconnect(c);
}

// ---------------------------------------------------------------- tray D-Bus service

static void append_icon_pixmaps(DBusMessageIter *iter) {
    DBusMessageIter arr;
    dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "(iiay)", &arr);
    const struct { int side; const uint8_t *data; } icons[] = {
        { 64, g_icon64 },
        { 32, g_icon32 },
    };
    for (size_t i = 0u; i < sizeof(icons) / sizeof(icons[0]); i++) {
        DBusMessageIter st;
        dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
        dbus_int32_t side = (dbus_int32_t)icons[i].side;
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &side);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &side);
        DBusMessageIter bytes;
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "y", &bytes);
        dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &icons[i].data,
                                             (int)((size_t)icons[i].side * (size_t)icons[i].side * 4u));
        dbus_message_iter_close_container(&st, &bytes);
        dbus_message_iter_close_container(&arr, &st);
    }
    dbus_message_iter_close_container(iter, &arr);
}

static const char *const SNI_PROPERTIES[] = {
    "Category", "Id", "Title", "Status", "WindowId", "IconThemePath", "IconName",
    "IconPixmap", "OverlayIconName", "OverlayIconPixmap", "AttentionIconName",
    "AttentionIconPixmap", "AttentionMovieName", "ToolTip", "ItemIsMenu", "Menu",
};

static bool append_sni_property_check(const char *name);

static bool append_sni_property(DBusMessageIter *iter, const char *name) {
    if (strcmp(name, "Category") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "ApplicationStatus";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "Id") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "blood-donor";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "Title") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "Blood Donor";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "Status") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "Active";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "WindowId") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "i", &v);
        dbus_int32_t val = 0;
        dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "IconThemePath") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "IconName") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "blood-donor";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "IconPixmap") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a(iiay)", &v);
        append_icon_pixmaps(&v);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "OverlayIconName") == 0 || strcmp(name, "AttentionIconName") == 0 ||
        strcmp(name, "AttentionMovieName") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &v);
        const char *val = "";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "OverlayIconPixmap") == 0 || strcmp(name, "AttentionIconPixmap") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "a(iiay)", &v);
        DBusMessageIter arr;
        dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "(iiay)", &arr);
        dbus_message_iter_close_container(&v, &arr);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "ToolTip") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &v);
        DBusMessageIter st;
        dbus_message_iter_open_container(&v, DBUS_TYPE_STRUCT, NULL, &st);
        const char *empty = "";
        const char *title = "Blood Donor";
        char status[sizeof(g_status)];
        char desc[224];
        read_status_copy(status, sizeof(status));
        if (status[0]) {
            snprintf(desc, sizeof(desc), "Encrypted incremental backups · %s", status);
        } else {
            snprintf(desc, sizeof(desc), "Encrypted incremental backups");
        }
        const char *desc_ptr = desc;
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &empty);
        append_icon_pixmaps(&st);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &title);
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &desc_ptr);
        dbus_message_iter_close_container(&v, &st);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "ItemIsMenu") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &v);
        dbus_bool_t val = FALSE;
        dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    if (strcmp(name, "Menu") == 0) {
        DBusMessageIter v;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "o", &v);
        const char *val = DON_MENU_PATH;
        dbus_message_iter_append_basic(&v, DBUS_TYPE_OBJECT_PATH, &val);
        dbus_message_iter_close_container(iter, &v);
        return true;
    }
    return false;
}

static void send_reply(DBusConnection *conn, DBusMessage *reply) {
    if (!reply) return;
    dbus_connection_send(conn, reply, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(reply);
}

static void send_empty_reply(DBusConnection *conn, DBusMessage *msg) {
    send_reply(conn, dbus_message_new_method_return(msg));
}

static void handle_properties_get(DBusConnection *conn, DBusMessage *msg, HostIcons *st) {
    (void)st;
    DBusMessageIter it;
    if (!dbus_message_iter_init(msg, &it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
        send_empty_reply(conn, msg);
        return;
    }
    const char *iface = NULL;
    dbus_message_iter_get_basic(&it, &iface);
    if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
        send_empty_reply(conn, msg);
        return;
    }
    const char *prop = NULL;
    dbus_message_iter_get_basic(&it, &prop);
    if (!iface || !prop || (strcmp(iface, DON_SNI_IFACE) != 0 && strcmp(iface, DON_MENU_IFACE) != 0)) {
        send_reply(conn, dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property"));
        return;
    }
    if (strcmp(iface, DON_MENU_IFACE) == 0) {
        DBusMessage *reply = dbus_message_new_method_return(msg);
        DBusMessageIter out, v;
        dbus_message_iter_init_append(reply, &out);
        if (strcmp(prop, "Version") == 0) {
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "u", &v);
            dbus_uint32_t val = 3u;
            dbus_message_iter_append_basic(&v, DBUS_TYPE_UINT32, &val);
        } else if (strcmp(prop, "TextDirection") == 0) {
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &v);
            const char *val = "ltr";
            dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        } else if (strcmp(prop, "Status") == 0) {
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &v);
            const char *val = "normal";
            dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &val);
        } else {
            dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "as", &v);
            DBusMessageIter arr;
            dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &arr);
            dbus_message_iter_close_container(&v, &arr);
        }
        dbus_message_iter_close_container(&out, &v);
        send_reply(conn, reply);
        return;
    }
    if (!append_sni_property_check(prop)) {
        send_reply(conn, dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property"));
        return;
    }
    DBusMessage *reply = dbus_message_new_method_return(msg);
    DBusMessageIter out;
    dbus_message_iter_init_append(reply, &out);
    append_sni_property(&out, prop);
    send_reply(conn, reply);
}

static bool append_sni_property_check(const char *name) {
    for (size_t i = 0u; i < sizeof(SNI_PROPERTIES) / sizeof(SNI_PROPERTIES[0]); i++) {
        if (strcmp(SNI_PROPERTIES[i], name) == 0) return true;
    }
    return false;
}

static void handle_properties_get_all(DBusConnection *conn, DBusMessage *msg) {
    DBusMessageIter it;
    const char *iface = NULL;
    if (dbus_message_iter_init(msg, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
        dbus_message_iter_get_basic(&it, &iface);
    }
    bool menu = iface && strcmp(iface, DON_MENU_IFACE) == 0;
    DBusMessage *reply = dbus_message_new_method_return(msg);
    DBusMessageIter out, dict;
    dbus_message_iter_init_append(reply, &out);
    dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &dict);
    if (menu) {
        const char *version = "Version";
        dbus_uint32_t ver = 3u;
        const char *direction = "TextDirection";
        const char *ltr = "ltr";
        const char *status = "Status";
        const char *normal = "normal";
        const char *iconpath = "IconThemePath";
        DBusMessageIter entry, v, arr;
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &version);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &v);
        dbus_message_iter_append_basic(&v, DBUS_TYPE_UINT32, &ver);
        dbus_message_iter_close_container(&entry, &v);
        dbus_message_iter_close_container(&dict, &entry);
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &direction);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &v);
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &ltr);
        dbus_message_iter_close_container(&entry, &v);
        dbus_message_iter_close_container(&dict, &entry);
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &status);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &v);
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &normal);
        dbus_message_iter_close_container(&entry, &v);
        dbus_message_iter_close_container(&dict, &entry);
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &iconpath);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &v);
        dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "s", &arr);
        dbus_message_iter_close_container(&v, &arr);
        dbus_message_iter_close_container(&entry, &v);
        dbus_message_iter_close_container(&dict, &entry);
    } else {
        for (size_t i = 0u; i < sizeof(SNI_PROPERTIES) / sizeof(SNI_PROPERTIES[0]); i++) {
            DBusMessageIter entry;
            dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
            dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &SNI_PROPERTIES[i]);
            append_sni_property(&entry, SNI_PROPERTIES[i]);
            dbus_message_iter_close_container(&dict, &entry);
        }
    }
    dbus_message_iter_close_container(&out, &dict);
    send_reply(conn, reply);
}

static const char *menu_item_label(int32_t id) {
    switch (id) {
        case DON_MENU_ID_SHOW: return "Show Blood Donor";
        case DON_MENU_ID_BACKUP: return "Backup";
        case DON_MENU_ID_SYNC: return "Sync";
        case DON_MENU_ID_RESTORE: return "Restore";
        case DON_MENU_ID_SETTINGS: return "Settings";
        case DON_MENU_ID_QUIT: return "Quit";
        default: return NULL;
    }
}

static bool menu_item_valid(int32_t id) {
    return id >= 0 && id <= DON_MENU_ID_QUIT;
}

static void append_menu_string_prop(DBusMessageIter *props, const char *key, const char *value) {
    DBusMessageIter entry, v;
    dbus_message_iter_open_container(props, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &value);
    dbus_message_iter_close_container(&entry, &v);
    dbus_message_iter_close_container(props, &entry);
}

static void append_menu_bool_prop(DBusMessageIter *props, const char *key, dbus_bool_t value) {
    DBusMessageIter entry, v;
    dbus_message_iter_open_container(props, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &value);
    dbus_message_iter_close_container(&entry, &v);
    dbus_message_iter_close_container(props, &entry);
}

static void append_menu_item_props(DBusMessageIter *props, int32_t id) {
    if (id == DON_MENU_ID_STATUS) {
        char status[sizeof(g_status)];
        read_status_copy(status, sizeof(status));
        append_menu_string_prop(props, "label", status);
        append_menu_bool_prop(props, "enabled", FALSE);
    } else {
        const char *label = menu_item_label(id);
        if (label) append_menu_string_prop(props, "label", label);
        if (id == DON_MENU_ID_SEP1 || id == DON_MENU_ID_SEP2) {
            append_menu_string_prop(props, "type", "separator");
            append_menu_bool_prop(props, "enabled", FALSE);
        } else {
            append_menu_bool_prop(props, "enabled", TRUE);
        }
    }
    append_menu_bool_prop(props, "visible", TRUE);
    if (id == 0) append_menu_string_prop(props, "children-display", "submenu");
}

static void append_menu_item(DBusMessageIter *iter, int32_t id, bool with_children) {
    DBusMessageIter st, props, children;
    dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, NULL, &st);
    dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &id);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &props);
    append_menu_item_props(&props, id);
    dbus_message_iter_close_container(&st, &props);
    dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "v", &children);
    if (with_children && id == 0) {
        for (int32_t child = DON_MENU_ID_STATUS; child <= DON_MENU_ID_QUIT; child++) {
            DBusMessageIter v;
            dbus_message_iter_open_container(&children, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
            append_menu_item(&v, child, false);
            dbus_message_iter_close_container(&children, &v);
        }
    }
    dbus_message_iter_close_container(&st, &children);
    dbus_message_iter_close_container(iter, &st);
}

static void handle_menu_layout(DBusConnection *conn, DBusMessage *msg) {
    DBusMessageIter it;
    int32_t parent = 0;
    int32_t depth = -1;
    if (dbus_message_iter_init(msg, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_INT32) {
        dbus_message_iter_get_basic(&it, &parent);
        if (dbus_message_iter_next(&it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_INT32) {
            dbus_message_iter_get_basic(&it, &depth);
        }
    }
    if (!menu_item_valid(parent)) {
        send_empty_reply(conn, msg);
        return;
    }
    DBusMessage *reply = dbus_message_new_method_return(msg);
    DBusMessageIter out;
    dbus_message_iter_init_append(reply, &out);
    dbus_uint32_t revision = current_menu_revision();
    dbus_message_iter_append_basic(&out, DBUS_TYPE_UINT32, &revision);
    bool expanded = parent == 0 && depth != 0;
    // The standard DBusMenu GetLayout reply is (u(ia{sv}av)): one root tuple,
    // not an array of tuples. GNOME's AppIndicator extension requires this exact shape.
    append_menu_item(&out, parent, expanded);
    send_reply(conn, reply);
}

static void handle_menu_group_properties(DBusConnection *conn, DBusMessage *msg) {
    DBusMessageIter it;
    DBusMessage *reply = dbus_message_new_method_return(msg);
    DBusMessageIter out, arr;
    dbus_message_iter_init_append(reply, &out);
    dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "(ia{sv})", &arr);
    if (dbus_message_iter_init(msg, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
        DBusMessageIter ids;
        dbus_message_iter_recurse(&it, &ids);
        while (dbus_message_iter_get_arg_type(&ids) == DBUS_TYPE_INT32) {
            int32_t id = 0;
            dbus_message_iter_get_basic(&ids, &id);
            DBusMessageIter st, props;
            dbus_message_iter_open_container(&arr, DBUS_TYPE_STRUCT, NULL, &st);
            dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &id);
            dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &props);
            append_menu_item_props(&props, id);
            dbus_message_iter_close_container(&st, &props);
            dbus_message_iter_close_container(&arr, &st);
            dbus_message_iter_next(&ids);
        }
    }
    dbus_message_iter_close_container(&out, &arr);
    send_reply(conn, reply);
}

static void handle_menu_get_property(DBusConnection *conn, DBusMessage *msg) {
    DBusMessageIter it;
    int32_t id = 0;
    const char *prop = "";
    if (dbus_message_iter_init(msg, &it)) {
        dbus_message_iter_get_basic(&it, &id);
        if (dbus_message_iter_next(&it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&it, &prop);
        }
    }
    DBusMessage *reply = dbus_message_new_method_return(msg);
    DBusMessageIter out, v;
    dbus_message_iter_init_append(reply, &out);
    char status[sizeof(g_status)];
    read_status_copy(status, sizeof(status));
    const char *text = id == DON_MENU_ID_STATUS ? status : menu_item_label(id);
    if (strcmp(prop, "label") == 0 && text) {
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &v);
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &text);
        dbus_message_iter_close_container(&out, &v);
    } else if (strcmp(prop, "type") == 0) {
        const char *kind = (id == DON_MENU_ID_SEP1 || id == DON_MENU_ID_SEP2) ? "separator" : "";
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &v);
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &kind);
        dbus_message_iter_close_container(&out, &v);
    } else if (strcmp(prop, "children-display") == 0 && id == 0) {
        const char *display = "submenu";
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &v);
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &display);
        dbus_message_iter_close_container(&out, &v);
    } else if (strcmp(prop, "enabled") == 0 || strcmp(prop, "visible") == 0) {
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "b", &v);
        dbus_bool_t yes = !(strcmp(prop, "enabled") == 0 &&
                            (id == DON_MENU_ID_STATUS || id == DON_MENU_ID_SEP1 || id == DON_MENU_ID_SEP2));
        dbus_message_iter_append_basic(&v, DBUS_TYPE_BOOLEAN, &yes);
        dbus_message_iter_close_container(&out, &v);
    } else {
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, "s", &v);
        const char *empty = "";
        dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &empty);
        dbus_message_iter_close_container(&out, &v);
    }
    send_reply(conn, reply);
}

static void handle_menu_event(DBusConnection *conn, DBusMessage *msg, HostIcons *st) {
    DBusMessageIter it;
    int32_t id = 0;
    const char *event = "";
    if (dbus_message_iter_init(msg, &it)) {
        dbus_message_iter_get_basic(&it, &id);
        if (dbus_message_iter_next(&it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&it, &event);
        }
    }
    if (strcmp(event, "clicked") == 0) {
        switch (id) {
            case DON_MENU_ID_STATUS:
            case DON_MENU_ID_SEP1:
            case DON_MENU_ID_SEP2:
                break;
            case DON_MENU_ID_SHOW:
                show_window_from_tray(st);
                break;
            case DON_MENU_ID_BACKUP:
                show_window_from_tray(st);
                post_tray_action(st, DON_TRAY_ACTION_BACKUP);
                break;
            case DON_MENU_ID_SYNC:
                show_window_from_tray(st);
                post_tray_action(st, DON_TRAY_ACTION_SYNC);
                break;
            case DON_MENU_ID_RESTORE:
                show_window_from_tray(st);
                post_tray_action(st, DON_TRAY_ACTION_RESTORE);
                break;
            case DON_MENU_ID_SETTINGS:
                show_window_from_tray(st);
                post_tray_action(st, DON_TRAY_ACTION_SETTINGS);
                break;
            case DON_MENU_ID_QUIT:
                if (st->host != 0u) blood_ui_post_event(st->host, DON_EV_QUIT, DON_QUIT_APP, 0, 0);
                break;
            default:
                break;
        }
    }
    send_empty_reply(conn, msg);
}

static const char *INTROSPECT_SNI =
    "<node>"
    "<interface name='org.kde.StatusNotifierItem'>"
    "<method name='Activate'><arg direction='in' type='i' name='x'/><arg direction='in' type='i' name='y'/></method>"
    "<method name='SecondaryActivate'><arg direction='in' type='i' name='x'/><arg direction='in' type='i' name='y'/></method>"
    "<method name='ContextMenu'><arg direction='in' type='i' name='x'/><arg direction='in' type='i' name='y'/></method>"
    "<method name='Scroll'><arg direction='in' type='i' name='delta'/><arg direction='in' type='s' name='orientation'/></method>"
    "<property name='Category' type='s' access='read'/>"
    "<property name='Id' type='s' access='read'/>"
    "<property name='Title' type='s' access='read'/>"
    "<property name='Status' type='s' access='read'/>"
    "<property name='WindowId' type='i' access='read'/>"
    "<property name='IconThemePath' type='s' access='read'/>"
    "<property name='IconName' type='s' access='read'/>"
    "<property name='IconPixmap' type='a(iiay)' access='read'/>"
    "<property name='OverlayIconName' type='s' access='read'/>"
    "<property name='OverlayIconPixmap' type='a(iiay)' access='read'/>"
    "<property name='AttentionIconName' type='s' access='read'/>"
    "<property name='AttentionIconPixmap' type='a(iiay)' access='read'/>"
    "<property name='AttentionMovieName' type='s' access='read'/>"
    "<property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "<property name='ItemIsMenu' type='b' access='read'/>"
    "<property name='Menu' type='o' access='read'/>"
    "<signal name='NewIcon'/><signal name='NewStatus'><arg type='s'/></signal>"
    "</interface>"
    "<interface name='org.freedesktop.DBus.Introspectable'><method name='Introspect'><arg direction='out' type='s'/></method></interface>"
    "<interface name='org.freedesktop.DBus.Properties'>"
    "<method name='Get'><arg direction='in' type='s'/><arg direction='in' type='s'/><arg direction='out' type='v'/></method>"
    "<method name='GetAll'><arg direction='in' type='s'/><arg direction='out' type='a{sv}'/></method>"
    "</interface>"
    "</node>";

static const char *INTROSPECT_MENU =
    "<node>"
    "<interface name='com.canonical.dbusmenu'>"
    "<method name='GetLayout'><arg direction='in' type='i' name='parentId'/><arg direction='in' type='i' name='recursionDepth'/><arg direction='in' type='as' name='propertyNames'/><arg direction='out' type='u' name='revision'/><arg direction='out' type='(ia{sv}av)' name='layout'/></method>"
    "<method name='GetGroupProperties'><arg direction='in' type='ai' name='ids'/><arg direction='in' type='as' name='propertyNames'/><arg direction='out' type='a(ia{sv})' name='properties'/></method>"
    "<method name='GetProperty'><arg direction='in' type='i' name='id'/><arg direction='in' type='s' name='name'/><arg direction='out' type='v' name='value'/></method>"
    "<method name='Event'><arg direction='in' type='i' name='id'/><arg direction='in' type='s' name='eventId'/><arg direction='in' type='v' name='data'/><arg direction='in' type='u' name='timestamp'/></method>"
    "<method name='AboutToShow'><arg direction='in' type='i' name='id'/><arg direction='out' type='b' name='needUpdate'/></method>"
    "<method name='AboutToShowGroup'><arg direction='in' type='ai' name='ids'/><arg direction='out' type='ai' name='updatesNeeded'/><arg direction='out' type='ai' name='idErrors'/></method>"
    "<signal name='LayoutUpdated'><arg type='u' name='revision'/><arg type='i' name='parent'/></signal>"
    "</interface>"
    "<interface name='org.freedesktop.DBus.Introspectable'><method name='Introspect'><arg direction='out' type='s'/></method></interface>"
    "<interface name='org.freedesktop.DBus.Properties'>"
    "<method name='Get'><arg direction='in' type='s'/><arg direction='in' type='s'/><arg direction='out' type='v'/></method>"
    "<method name='GetAll'><arg direction='in' type='s'/><arg direction='out' type='a{sv}'/></method>"
    "</interface>"
    "</node>";

static const char *INTROSPECT_ROOT =
    "<node><node name='StatusNotifierItem'/><node name='MenuBar'/></node>";

static void handle_message(DBusConnection *conn, DBusMessage *msg, HostIcons *st) {
    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL) return;
    const char *path = dbus_message_get_path(msg);
    const char *iface = dbus_message_get_interface(msg);
    const char *member = dbus_message_get_member(msg);
    if (!path || !member) return;
    if (!iface) iface = "";
    if (strcmp(path, DON_SNI_PATH) == 0) {
        if (strcmp(iface, "org.freedesktop.DBus.Properties") == 0) {
            if (strcmp(member, "Get") == 0) handle_properties_get(conn, msg, st);
            else if (strcmp(member, "GetAll") == 0) handle_properties_get_all(conn, msg);
            else send_reply(conn, dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "unknown method"));
            return;
        }
        if (strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 && strcmp(member, "Introspect") == 0) {
            DBusMessage *reply = dbus_message_new_method_return(msg);
            const char *xml = INTROSPECT_SNI;
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
            send_reply(conn, reply);
            return;
        }
        if (strcmp(iface, DON_SNI_IFACE) == 0) {
            if (strcmp(member, "Activate") == 0 || strcmp(member, "SecondaryActivate") == 0) {
                show_window_from_tray(st);
                send_empty_reply(conn, msg);
                return;
            }
            if (strcmp(member, "ContextMenu") == 0 || strcmp(member, "Scroll") == 0) {
                send_empty_reply(conn, msg);
                return;
            }
        }
        if (strcmp(iface, "org.freedesktop.DBus.Peer") == 0 && strcmp(member, "Ping") == 0) {
            send_empty_reply(conn, msg);
            return;
        }
    }
    if (strcmp(path, DON_MENU_PATH) == 0) {
        if (strcmp(iface, "org.freedesktop.DBus.Properties") == 0) {
            if (strcmp(member, "Get") == 0) handle_properties_get(conn, msg, st);
            else if (strcmp(member, "GetAll") == 0) handle_properties_get_all(conn, msg);
            else send_reply(conn, dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "unknown method"));
            return;
        }
        if (strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 && strcmp(member, "Introspect") == 0) {
            DBusMessage *reply = dbus_message_new_method_return(msg);
            const char *xml = INTROSPECT_MENU;
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
            send_reply(conn, reply);
            return;
        }
        if (strcmp(iface, DON_MENU_IFACE) == 0) {
            if (strcmp(member, "GetLayout") == 0) {
                handle_menu_layout(conn, msg);
                return;
            }
            if (strcmp(member, "GetGroupProperties") == 0) {
                handle_menu_group_properties(conn, msg);
                return;
            }
            if (strcmp(member, "GetProperty") == 0) {
                handle_menu_get_property(conn, msg);
                return;
            }
            if (strcmp(member, "Event") == 0) {
                handle_menu_event(conn, msg, st);
                return;
            }
            if (strcmp(member, "AboutToShow") == 0) {
                DBusMessage *reply = dbus_message_new_method_return(msg);
                dbus_bool_t no = FALSE;
                dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &no, DBUS_TYPE_INVALID);
                send_reply(conn, reply);
                return;
            }
            if (strcmp(member, "AboutToShowGroup") == 0) {
                DBusMessage *reply = dbus_message_new_method_return(msg);
                DBusMessageIter out, a1, a2;
                dbus_message_iter_init_append(reply, &out);
                dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &a1);
                dbus_message_iter_close_container(&out, &a1);
                dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "i", &a2);
                dbus_message_iter_close_container(&out, &a2);
                send_reply(conn, reply);
                return;
            }
        }
    }
    if (strcmp(path, "/") == 0 && strcmp(iface, "org.freedesktop.DBus.Introspectable") == 0 &&
        strcmp(member, "Introspect") == 0) {
        DBusMessage *reply = dbus_message_new_method_return(msg);
        const char *xml = INTROSPECT_ROOT;
        dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
        send_reply(conn, reply);
        return;
    }
    send_reply(conn, dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_METHOD, "unknown method"));
}

static void emit_new_icon(DBusConnection *conn) {
    DBusMessage *sig = dbus_message_new_signal(DON_SNI_PATH, DON_SNI_IFACE, "NewIcon");
    if (sig) {
        dbus_connection_send(conn, sig, NULL);
        dbus_message_unref(sig);
    }
    sig = dbus_message_new_signal(DON_SNI_PATH, DON_SNI_IFACE, "NewStatus");
    if (sig) {
        const char *active = "Active";
        dbus_message_append_args(sig, DBUS_TYPE_STRING, &active, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, sig, NULL);
        dbus_message_unref(sig);
    }
    dbus_connection_flush(conn);
}

static bool register_with_watcher(DBusConnection *conn, const char *service) {
    DBusMessage *msg = dbus_message_new_method_call(
        DON_SNI_WATCHER, "/StatusNotifierWatcher", DON_SNI_WATCHER, "RegisterStatusNotifierItem");
    if (!msg) return false;
    if (!dbus_message_append_args(msg, DBUS_TYPE_STRING, &service, DBUS_TYPE_INVALID)) {
        dbus_message_unref(msg);
        return false;
    }
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 1500, &err);
    bool ok = reply != NULL && !dbus_error_is_set(&err);
    if (reply) dbus_message_unref(reply);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    dbus_message_unref(msg);
    return ok;
}

static void emit_menu_update_if_dirty(DBusConnection *conn) {
    uint32_t rev = 0u;
    pthread_mutex_lock(&g_status_mu);
    if (!g_status_dirty) {
        pthread_mutex_unlock(&g_status_mu);
        return;
    }
    g_status_dirty = false;
    rev = g_menu_revision;
    pthread_mutex_unlock(&g_status_mu);
    DBusMessage *sig = dbus_message_new_signal(DON_MENU_PATH, DON_MENU_IFACE, "LayoutUpdated");
    if (!sig) return;
    dbus_uint32_t rev32 = rev;
    dbus_int32_t parent = 0;
    if (dbus_message_append_args(sig, DBUS_TYPE_UINT32, &rev32, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID)) {
        dbus_connection_send(conn, sig, NULL);
        dbus_connection_flush(conn);
    }
    dbus_message_unref(sig);
}

static void *tray_thread_main(void *arg) {
    HostIcons *st = (HostIcons *)arg;
    // The renderer creates its X11 window just after init; retry from this background thread so
    // the UI thread never waits on the window lookup or its 10 ms retry loop.
    set_x11_icon(st);
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (!conn) {
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        return NULL;
    }
    dbus_connection_set_exit_on_disconnect(conn, FALSE);
    snprintf(st->service, sizeof(st->service), "org.kde.StatusNotifierItem-%ld-1", (long)getpid());
    int owned = dbus_bus_request_name(conn, st->service, DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
    if (dbus_error_is_set(&err)) dbus_error_free(&err);
    if (owned != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        dbus_connection_close(conn);
        dbus_connection_unref(conn);
        return NULL;
    }
    bool registered = false;
    time_t last_try = 0;
    while (!atomic_load(&st->shutdown)) {
        if (!dbus_connection_read_write(conn, 100)) break;
        DBusMessage *msg = NULL;
        while ((msg = dbus_connection_pop_message(conn)) != NULL) {
            handle_message(conn, msg, st);
            dbus_message_unref(msg);
        }
        emit_menu_update_if_dirty(conn);
        if (!registered) {
            time_t now = time(NULL);
            if (now != last_try) {
                last_try = now;
                if (register_with_watcher(conn, st->service)) {
                    registered = true;
                    emit_new_icon(conn);
                }
            }
        }
    }
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    return NULL;
}

uint64_t donor_host_icons_init(uint64_t host) {
    HostIcons *st = &g_icons;
    if (st->thread_started) return 1u;
    st->host = host;
    st->xwin = XCB_WINDOW_NONE;
    st->display[0] = '\0';
    atomic_store(&st->want_show, false);
    atomic_store(&st->shutdown, false);
    icon_to_network_bytes(DON_ICON_32_ARGB, g_icon32, 32);
    icon_to_network_bytes(DON_ICON_64_ARGB, g_icon64, 64);
    if (pthread_create(&st->thread, NULL, tray_thread_main, st) == 0) {
        st->thread_started = true;
    }
    return st->thread_started ? 1u : 0u;
}

uint64_t donor_host_icons_poll(void) {
    if (atomic_exchange(&g_icons.want_show, false)) return 1u;
    return 0u;
}

void donor_host_icons_shutdown(void) {
    HostIcons *st = &g_icons;
    atomic_store(&st->shutdown, true);
    if (st->thread_started) {
        pthread_join(st->thread, NULL);
        st->thread_started = false;
    }
}

uint64_t donor_host_icons_has_csd(void) {
    return g_icons.host ? blood_linux_window_has_csd(g_icons.host) : 0u;
}

uint64_t donor_host_icons_begin_move(void) {
    return g_icons.host ? blood_linux_window_begin_move(g_icons.host) : 0u;
}

uint64_t donor_host_icons_begin_resize(uint64_t edge) {
    if (!g_icons.host || edge < 1u || edge > 8u) return 0u;
    return blood_linux_window_begin_resize(g_icons.host, (uint32_t)edge);
}

uint64_t donor_host_icons_minimize(void) {
    return g_icons.host ? blood_linux_window_minimize(g_icons.host) : 0u;
}

uint64_t donor_host_icons_set_maximized(uint64_t on) {
    return g_icons.host ? blood_linux_window_set_maximized(g_icons.host, on) : 0u;
}

uint64_t donor_host_icons_is_maximized(void) {
    return g_icons.host ? blood_linux_window_is_maximized(g_icons.host) : 0u;
}
