// Linux AT-SPI2 selection fallback, password-field guard, editable range tracking, and
// caret-preserving re-selection (reuses runtime-loaded libdbus-1 via a11y_linux_dbus.h so
// Switchblade carries zero build-time or DT_NEEDED dependency on libdbus-1).
#pragma once

#include "os_linux_internal.h"
#include "os_linux_span.h"
#include "a11y_linux_dbus.h"

#ifndef OS_LIN_SEL_MAX_BYTES
#define OS_LIN_SEL_MAX_BYTES 16384u
#endif

#define OS_LIN_ATSPI_STATE_ACTIVE   (1u << 1)
#define OS_LIN_ATSPI_STATE_EDITABLE (1u << 7)
#define OS_LIN_ATSPI_STATE_FOCUSED  (1u << 12)
#define OS_LIN_ATSPI_ROLE_PASSWORD  40u

#define OS_LIN_ATSPI_MAX_NODES      512u
#define OS_LIN_ATSPI_MAX_DOC_BYTES  131072u
#define OS_LIN_ATSPI_BUDGET_MS      180u
#define OS_LIN_ATSPI_CALL_MS        120

typedef enum {
    OS_LIN_ATSPI_PREP_FALLBACK = 0, // no tracked node or node unreachable -> fall back to plain pinned paste
    OS_LIN_ATSPI_PREP_READY    = 1, // selection intact and re-selected -> proceed with paste
    OS_LIN_ATSPI_PREP_ABORT    = 2, // user edited/deleted the selected span -> fail closed
} OsLinAtspiPrepRes;

typedef struct {
    bool     active;
    bool     restore_caret;
    char     bus_name[128];
    char     obj_path[256];
    size_t   old_doc_len;
    uint64_t old_doc_hash;
    size_t   from_cp;
    size_t   to_cp;
    int32_t  saved_caret;
} OsLinAtspiReplaceCtx;

// ---- Runtime-loaded AT-SPI2 D-Bus client (zero build-time libdbus-1 dependency) ----

static pthread_mutex_t g_atspi_dbus_mu     = PTHREAD_MUTEX_INITIALIZER;
static bool            g_atspi_dbus_tried  = false;
static SbDBusApi       g_atspi_dbus        = { 0 };

static inline const SbDBusApi *os_lin_atspi_dbus_api(void) {
    pthread_mutex_lock(&g_atspi_dbus_mu);
    if (!g_atspi_dbus_tried) {
        g_atspi_dbus_tried = true;
        (void)sb_dbus_load(&g_atspi_dbus, "libdbus-1.so.3");
    }
    bool ok = g_atspi_dbus.ready;
    pthread_mutex_unlock(&g_atspi_dbus_mu);
    return ok ? &g_atspi_dbus : NULL;
}

static inline bool os_lin_atspi_session_addr(char *out, size_t cap) {
    const char *env = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (env && env[0]) {
        int n = snprintf(out, cap, "%s", env);
        return n > 0 && (size_t)n < cap;
    }
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (!rt || !rt[0]) return false;
    int n = snprintf(out, cap, "unix:path=%s/bus", rt);
    return n > 0 && (size_t)n < cap;
}

static inline int os_lin_atspi_rem_ms(uint64_t deadline_ns) {
    uint64_t now = os_lin_mono_ns();
    if (now >= deadline_ns) return 0;
    int rem = (int)((deadline_ns - now + 999999uLL) / 1000000uLL);
    return rem > OS_LIN_ATSPI_CALL_MS ? OS_LIN_ATSPI_CALL_MS : rem;
}

static inline SbDBusConnection *os_lin_atspi_connect(const SbDBusApi *d, uint64_t deadline_ns) {
    if (!d) return NULL;
    char a11y_addr[512] = { 0 };
    const char *direct = getenv("SWITCHBLADE_ATSPI_BUS_ADDRESS");
    if (direct && direct[0]) {
        snprintf(a11y_addr, sizeof(a11y_addr), "%s", direct);
    } else {
        char sess_addr[512];
        if (!os_lin_atspi_session_addr(sess_addr, sizeof(sess_addr))) return NULL;
        SbDBusError err;
        d->error_init(&err);
        SbDBusConnection *sess = d->connection_open_private(sess_addr, &err);
        if (!sess || d->error_is_set(&err)) {
            d->error_free(&err);
            sb_dbus_close_private(d, &sess);
            return NULL;
        }
        d->connection_set_exit_on_disconnect(sess, 0);
        if (!d->bus_register(sess, &err) || d->error_is_set(&err)) {
            d->error_free(&err);
            sb_dbus_close_private(d, &sess);
            return NULL;
        }
        SbDBusMessage *msg = d->message_new_method_call(
            "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
        int ms = os_lin_atspi_rem_ms(deadline_ns);
        SbDBusMessage *rep = (msg && ms > 0)
            ? d->connection_send_with_reply_and_block(sess, msg, ms, &err)
            : NULL;
        if (msg) d->message_unref(msg);
        if (rep && !d->error_is_set(&err)) {
            SbDBusMessageIter it;
            if (d->message_iter_init(rep, &it) &&
                d->message_iter_get_arg_type(&it) == SB_DBUS_TYPE_STRING) {
                const char *s = NULL;
                d->message_iter_get_basic(&it, &s);
                if (s && s[0]) snprintf(a11y_addr, sizeof(a11y_addr), "%s", s);
            }
        }
        if (rep) d->message_unref(rep);
        d->error_free(&err);
        sb_dbus_close_private(d, &sess);
        if (!a11y_addr[0]) return NULL;
    }

    SbDBusError err;
    d->error_init(&err);
    SbDBusConnection *a11y = d->connection_open_private(a11y_addr, &err);
    if (!a11y || d->error_is_set(&err)) {
        d->error_free(&err);
        sb_dbus_close_private(d, &a11y);
        return NULL;
    }
    d->connection_set_exit_on_disconnect(a11y, 0);
    if (!d->bus_register(a11y, &err) || d->error_is_set(&err)) {
        d->error_free(&err);
        sb_dbus_close_private(d, &a11y);
        return NULL;
    }
    d->error_free(&err);
    return a11y;
}

typedef struct {
    char bus[128];
    char path[256];
} OsLinAtspiRef;

static inline size_t os_lin_atspi_get_children(const SbDBusApi *d, SbDBusConnection *conn,
                                               const char *bus, const char *path,
                                               uint64_t deadline_ns,
                                               OsLinAtspiRef *out, size_t cap) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0 || !out || cap == 0u) return 0u;
    SbDBusMessage *msg = d->message_new_method_call(bus, path, "org.a11y.atspi.Accessible", "GetChildren");
    if (!msg) return 0u;
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    size_t count = 0u;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter it;
        if (d->message_iter_init(rep, &it) &&
            d->message_iter_get_arg_type(&it) == SB_DBUS_TYPE_ARRAY) {
            SbDBusMessageIter arr;
            d->message_iter_recurse(&it, &arr);
            while (d->message_iter_get_arg_type(&arr) == SB_DBUS_TYPE_STRUCT && count < cap) {
                const char *cb = NULL, *cp = NULL;
                if (sb_dbus_read_ref(d, &arr, &cb, &cp) && cp[0] &&
                    strcmp(cp, "/org/a11y/atspi/null") != 0) {
                    snprintf(out[count].bus, sizeof(out[count].bus), "%s", cb);
                    snprintf(out[count].path, sizeof(out[count].path), "%s", cp);
                    count++;
                }
                if (!d->message_iter_next(&arr)) break;
            }
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return count;
}

static inline uint32_t os_lin_atspi_conn_pid(const SbDBusApi *d, SbDBusConnection *conn,
                                             const char *bus_name, uint64_t deadline_ns) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0 || !bus_name || !bus_name[0]) return 0u;
    SbDBusMessage *msg = d->message_new_method_call(
        "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "GetConnectionUnixProcessID");
    if (!msg) return 0u;
    SbDBusMessageIter it;
    d->message_iter_init_append(msg, &it);
    (void)sb_dbus_append_str(d, &it, bus_name);
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    uint32_t pid = 0u;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter rit;
        if (d->message_iter_init(rep, &rit) &&
            d->message_iter_get_arg_type(&rit) == SB_DBUS_TYPE_UINT32) {
            d->message_iter_get_basic(&rit, &pid);
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return pid;
}

static inline uint32_t os_lin_atspi_get_state0(const SbDBusApi *d, SbDBusConnection *conn,
                                               const char *bus, const char *path,
                                               uint64_t deadline_ns) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0) return 0u;
    SbDBusMessage *msg = d->message_new_method_call(bus, path, "org.a11y.atspi.Accessible", "GetState");
    if (!msg) return 0u;
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    uint32_t st0 = 0u;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter it;
        if (d->message_iter_init(rep, &it) &&
            d->message_iter_get_arg_type(&it) == SB_DBUS_TYPE_ARRAY) {
            SbDBusMessageIter arr;
            d->message_iter_recurse(&it, &arr);
            if (d->message_iter_get_arg_type(&arr) == SB_DBUS_TYPE_UINT32) {
                d->message_iter_get_basic(&arr, &st0);
            }
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return st0;
}

static inline uint32_t os_lin_atspi_get_role(const SbDBusApi *d, SbDBusConnection *conn,
                                             const char *bus, const char *path,
                                             uint64_t deadline_ns) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0) return 0u;
    SbDBusMessage *msg = d->message_new_method_call(bus, path, "org.a11y.atspi.Accessible", "GetRole");
    if (!msg) return 0u;
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    uint32_t role = 0u;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter it;
        if (d->message_iter_init(rep, &it) &&
            d->message_iter_get_arg_type(&it) == SB_DBUS_TYPE_UINT32) {
            d->message_iter_get_basic(&it, &role);
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return role;
}

static inline bool os_lin_atspi_get_selection(const SbDBusApi *d, SbDBusConnection *conn,
                                              const char *bus, const char *path,
                                              uint64_t deadline_ns,
                                              size_t *out_from, size_t *out_to) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0) return false;
    SbDBusMessage *msg = d->message_new_method_call(bus, path, "org.a11y.atspi.Text", "GetSelection");
    if (!msg) return false;
    int32_t idx = 0;
    SbDBusMessageIter it;
    d->message_iter_init_append(msg, &it);
    (void)d->message_iter_append_basic(&it, SB_DBUS_TYPE_INT32, &idx);
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    bool ok = false;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter rit;
        int32_t a = -1, b = -1;
        if (d->message_iter_init(rep, &rit) &&
            d->message_iter_get_arg_type(&rit) == SB_DBUS_TYPE_INT32) {
            d->message_iter_get_basic(&rit, &a);
            if (d->message_iter_next(&rit) &&
                d->message_iter_get_arg_type(&rit) == SB_DBUS_TYPE_INT32) {
                d->message_iter_get_basic(&rit, &b);
                if (a >= 0 && b >= 0 && a != b) {
                    if (out_from) *out_from = (size_t)(a < b ? a : b);
                    if (out_to) *out_to = (size_t)(a < b ? b : a);
                    ok = true;
                }
            }
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return ok;
}

static inline char *os_lin_atspi_get_text(const SbDBusApi *d, SbDBusConnection *conn,
                                          const char *bus, const char *path,
                                          int32_t start, int32_t end,
                                          size_t max_bytes, uint64_t deadline_ns,
                                          size_t *out_len) {
    if (out_len) *out_len = 0u;
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0) return NULL;
    SbDBusMessage *msg = d->message_new_method_call(bus, path, "org.a11y.atspi.Text", "GetText");
    if (!msg) return NULL;
    SbDBusMessageIter it;
    d->message_iter_init_append(msg, &it);
    (void)d->message_iter_append_basic(&it, SB_DBUS_TYPE_INT32, &start);
    (void)d->message_iter_append_basic(&it, SB_DBUS_TYPE_INT32, &end);
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    char *out = NULL;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter rit;
        if (d->message_iter_init(rep, &rit) &&
            d->message_iter_get_arg_type(&rit) == SB_DBUS_TYPE_STRING) {
            const char *s = NULL;
            d->message_iter_get_basic(&rit, &s);
            if (s) {
                size_t len = strlen(s);
                if (len <= max_bytes) {
                    out = (char *)malloc(len + 1u);
                    if (out) {
                        memcpy(out, s, len + 1u);
                        if (out_len) *out_len = len;
                    }
                }
            }
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return out;
}

static inline int32_t os_lin_atspi_get_caret(const SbDBusApi *d, SbDBusConnection *conn,
                                             const char *bus, const char *path,
                                             uint64_t deadline_ns) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0) return -1;
    SbDBusMessage *msg = d->message_new_method_call(
        bus, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return -1;
    SbDBusMessageIter it;
    d->message_iter_init_append(msg, &it);
    (void)sb_dbus_append_str(d, &it, "org.a11y.atspi.Text");
    (void)sb_dbus_append_str(d, &it, "CaretOffset");
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    int32_t caret = -1;
    if (rep && !d->error_is_set(&err)) {
        SbDBusMessageIter rit;
        if (d->message_iter_init(rep, &rit) &&
            d->message_iter_get_arg_type(&rit) == SB_DBUS_TYPE_VARIANT) {
            SbDBusMessageIter v;
            d->message_iter_recurse(&rit, &v);
            if (d->message_iter_get_arg_type(&v) == SB_DBUS_TYPE_INT32) {
                d->message_iter_get_basic(&v, &caret);
            }
        }
    }
    if (rep) d->message_unref(rep);
    d->error_free(&err);
    return caret;
}

static inline void os_lin_atspi_call_void_i32(const SbDBusApi *d, SbDBusConnection *conn,
                                              const char *bus, const char *path,
                                              const char *iface, const char *method,
                                              const int32_t *args, size_t nargs,
                                              uint64_t deadline_ns) {
    int ms = os_lin_atspi_rem_ms(deadline_ns);
    if (ms <= 0) return;
    SbDBusMessage *msg = d->message_new_method_call(bus, path, iface, method);
    if (!msg) return;
    SbDBusMessageIter it;
    d->message_iter_init_append(msg, &it);
    for (size_t i = 0; i < nargs; i++) {
        (void)d->message_iter_append_basic(&it, SB_DBUS_TYPE_INT32, &args[i]);
    }
    SbDBusError err;
    d->error_init(&err);
    SbDBusMessage *rep = d->connection_send_with_reply_and_block(conn, msg, ms, &err);
    d->message_unref(msg);
    if (rep) d->message_unref(rep);
    d->error_free(&err);
}

typedef struct {
    bool            is_password;
    bool            has_text;
    size_t          text_len;
    uint8_t         text[OS_LIN_SEL_MAX_BYTES + 1u];
    OsLinAtspiPlace place;
} OsLinAtspiProbe;

// Probe AT-SPI2 for `pid`:
// - Detects focused password fields (ATSPI_ROLE_PASSWORD_TEXT) so selection capture fails closed.
// - When `want_utf8 == NULL` (PRIMARY was empty), reads selected text from the focused text node.
// - Records an editable `OsLinAtspiPlace` when the selected text lives in an editable node so
//   subsequent AI replace-selected-text can detect edits, re-select, and restore the caret.
static inline void os_lin_atspi_probe_selection(uint64_t pid, const uint8_t *want_utf8,
                                                size_t want_len, OsLinAtspiProbe *out) {
    memset(out, 0, sizeof(*out));
    if (pid == 0uLL) return;
    const SbDBusApi *d = os_lin_atspi_dbus_api();
    if (!d) return;

    uint64_t deadline_ns = os_lin_mono_ns() + (uint64_t)OS_LIN_ATSPI_BUDGET_MS * 1000000uLL;
    SbDBusConnection *conn = os_lin_atspi_connect(d, deadline_ns);
    if (!conn) return;

    OsLinAtspiRef apps[64];
    size_t napps = os_lin_atspi_get_children(
        d, conn, "org.a11y.atspi.Registry", "/org/a11y/atspi/accessible/root",
        deadline_ns, apps, 64u);

    OsLinAtspiRef *queue = (OsLinAtspiRef *)calloc(OS_LIN_ATSPI_MAX_NODES, sizeof(OsLinAtspiRef));
    uint8_t *flags = (uint8_t *)calloc(OS_LIN_ATSPI_MAX_NODES, sizeof(uint8_t));
    if (!queue || !flags) {
        free(queue);
        free(flags);
        sb_dbus_close_private(d, &conn);
        return;
    }

    size_t qlen = 0u;
    for (size_t i = 0; i < napps && os_lin_mono_ns() < deadline_ns; i++) {
        if ((uint64_t)os_lin_atspi_conn_pid(d, conn, apps[i].bus, deadline_ns) != pid) continue;
        qlen = os_lin_atspi_get_children(d, conn, apps[i].bus, apps[i].path,
                                         deadline_ns, queue, OS_LIN_ATSPI_MAX_NODES);
        break;
    }

    uint32_t *want_cp = NULL;
    size_t want_cp_len = 0u;
    if (want_utf8 && want_len > 0u) {
        want_cp = (uint32_t *)malloc((want_len + 1u) * sizeof(uint32_t));
        if (want_cp) want_cp_len = os_lin_atspi_normalize_utf8(want_utf8, want_len, want_cp, want_len);
    }

    int best_score = -1;
    for (size_t qi = 0; qi < qlen && os_lin_mono_ns() < deadline_ns; qi++) {
        uint32_t st0 = os_lin_atspi_get_state0(d, conn, queue[qi].bus, queue[qi].path, deadline_ns);
        bool focused = (st0 & OS_LIN_ATSPI_STATE_FOCUSED) != 0u || (flags[qi] & 2u) != 0u;
        bool active = (st0 & OS_LIN_ATSPI_STATE_ACTIVE) != 0u || (flags[qi] & 1u) != 0u;
        bool editable = (st0 & OS_LIN_ATSPI_STATE_EDITABLE) != 0u;
        uint8_t child_flag = (uint8_t)((active ? 1u : 0u) | (focused ? 2u : 0u));

        if (focused || editable) {
            uint32_t role = os_lin_atspi_get_role(d, conn, queue[qi].bus, queue[qi].path, deadline_ns);
            if (role == OS_LIN_ATSPI_ROLE_PASSWORD && focused) {
                out->is_password = true;
                os_lin_atspi_place_clear(&out->place);
                explicit_bzero(out->text, sizeof(out->text));
                out->has_text = false;
                out->text_len = 0u;
                break;
            }
            if (role != OS_LIN_ATSPI_ROLE_PASSWORD) {
                size_t s_from = 0u, s_to = 0u;
                if (os_lin_atspi_get_selection(d, conn, queue[qi].bus, queue[qi].path,
                                               deadline_ns, &s_from, &s_to)) {
                    int score = (focused ? 4 : 0) + (editable ? 2 : 0) + (active ? 1 : 0);
                    if (want_cp && want_cp_len > 0u) {
                        if (editable && s_to - s_from == want_cp_len && score > best_score) {
                            size_t dlen = 0u;
                            char *doc = os_lin_atspi_get_text(
                                d, conn, queue[qi].bus, queue[qi].path, 0, -1,
                                OS_LIN_ATSPI_MAX_DOC_BYTES, deadline_ns, &dlen);
                            if (doc) {
                                uint32_t *dcp = (uint32_t *)malloc((dlen + 1u) * sizeof(uint32_t));
                                if (dcp) {
                                    size_t ncp = os_lin_atspi_normalize_utf8((const uint8_t *)doc, dlen, dcp, dlen);
                                    if (s_to <= ncp && memcmp(dcp + s_from, want_cp, want_cp_len * sizeof(uint32_t)) == 0) {
                                        os_lin_atspi_place_clear(&out->place);
                                        out->place.valid = true;
                                        out->place.pid = pid;
                                        snprintf(out->place.bus_name, sizeof(out->place.bus_name), "%s", queue[qi].bus);
                                        snprintf(out->place.obj_path, sizeof(out->place.obj_path), "%s", queue[qi].path);
                                        out->place.from_cp = s_from;
                                        out->place.to_cp = s_to;
                                        out->place.doc_cp = dcp;
                                        out->place.doc_len = ncp;
                                        dcp = NULL;
                                        best_score = score;
                                    }
                                    if (dcp) { explicit_bzero(dcp, ncp * sizeof(uint32_t)); free(dcp); }
                                }
                                explicit_bzero(doc, dlen);
                                free(doc);
                            }
                        }
                    } else if (score > best_score) {
                        size_t slen = 0u;
                        char *sel = os_lin_atspi_get_text(
                            d, conn, queue[qi].bus, queue[qi].path,
                            (int32_t)s_from, (int32_t)s_to,
                            OS_LIN_SEL_MAX_BYTES, deadline_ns, &slen);
                        if (sel && slen > 0u && os_lin_sel_has_visible_text((const uint8_t *)sel, slen)) {
                            memcpy(out->text, sel, slen);
                            out->text[slen] = '\0';
                            out->text_len = slen;
                            out->has_text = true;
                            best_score = score;
                            os_lin_atspi_place_clear(&out->place);
                            if (editable) {
                                size_t dlen = 0u;
                                char *doc = os_lin_atspi_get_text(
                                    d, conn, queue[qi].bus, queue[qi].path, 0, -1,
                                    OS_LIN_ATSPI_MAX_DOC_BYTES, deadline_ns, &dlen);
                                if (doc) {
                                    uint32_t *dcp = (uint32_t *)malloc((dlen + 1u) * sizeof(uint32_t));
                                    if (dcp) {
                                        size_t ncp = os_lin_atspi_normalize_utf8((const uint8_t *)doc, dlen, dcp, dlen);
                                        if (s_to <= ncp) {
                                            out->place.valid = true;
                                            out->place.pid = pid;
                                            snprintf(out->place.bus_name, sizeof(out->place.bus_name), "%s", queue[qi].bus);
                                            snprintf(out->place.obj_path, sizeof(out->place.obj_path), "%s", queue[qi].path);
                                            out->place.from_cp = s_from;
                                            out->place.to_cp = s_to;
                                            out->place.doc_cp = dcp;
                                            out->place.doc_len = ncp;
                                            dcp = NULL;
                                        }
                                        if (dcp) { explicit_bzero(dcp, ncp * sizeof(uint32_t)); free(dcp); }
                                    }
                                    explicit_bzero(doc, dlen);
                                    free(doc);
                                }
                            }
                        }
                        if (sel) { explicit_bzero(sel, slen); free(sel); }
                    }
                }
            }
        }

        if (qlen < OS_LIN_ATSPI_MAX_NODES) {
            size_t room = OS_LIN_ATSPI_MAX_NODES - qlen;
            size_t got = os_lin_atspi_get_children(d, conn, queue[qi].bus, queue[qi].path,
                                                   deadline_ns, queue + qlen, room);
            for (size_t k = 0; k < got; k++) flags[qlen + k] = child_flag;
            qlen += got;
        }
    }

    if (want_cp) { explicit_bzero(want_cp, want_cp_len * sizeof(uint32_t)); free(want_cp); }
    free(queue);
    free(flags);
    sb_dbus_close_private(d, &conn);
}

// Verify the tracked editable span is unchanged and re-select it before dispatching paste.
static inline OsLinAtspiPrepRes os_lin_atspi_prepare_replace(const OsLinAtspiPlace *place,
                                                             OsLinAtspiReplaceCtx *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    if (!place || !place->valid || !place->doc_cp || place->doc_len == 0u) {
        return OS_LIN_ATSPI_PREP_FALLBACK;
    }
    const SbDBusApi *d = os_lin_atspi_dbus_api();
    if (!d) return OS_LIN_ATSPI_PREP_FALLBACK;

    uint64_t deadline_ns = os_lin_mono_ns() + 350000000uLL;
    SbDBusConnection *conn = os_lin_atspi_connect(d, deadline_ns);
    if (!conn) return OS_LIN_ATSPI_PREP_FALLBACK;

    size_t dlen = 0u;
    char *doc = os_lin_atspi_get_text(d, conn, place->bus_name, place->obj_path,
                                      0, -1, OS_LIN_ATSPI_MAX_DOC_BYTES, deadline_ns, &dlen);
    if (!doc) {
        sb_dbus_close_private(d, &conn);
        return OS_LIN_ATSPI_PREP_FALLBACK;
    }
    uint32_t *now_cp = (uint32_t *)malloc((dlen + 1u) * sizeof(uint32_t));
    if (!now_cp) {
        explicit_bzero(doc, dlen);
        free(doc);
        sb_dbus_close_private(d, &conn);
        return OS_LIN_ATSPI_PREP_FALLBACK;
    }
    size_t now_len = os_lin_atspi_normalize_utf8((const uint8_t *)doc, dlen, now_cp, dlen);
    uint64_t now_hash = os_lin_fnv1a_bytes((const uint8_t *)doc, dlen);
    explicit_bzero(doc, dlen);
    free(doc);

    size_t new_from = 0u, new_to = 0u;
    OsLinSpanMatch m = os_lin_atspi_find_span(place->doc_cp, place->doc_len, now_cp, now_len,
                                              place->from_cp, place->to_cp, &new_from, &new_to);
    explicit_bzero(now_cp, now_len * sizeof(uint32_t));
    free(now_cp);

    if (m != OS_LIN_SPAN_SAME || new_from >= new_to) {
        sb_dbus_close_private(d, &conn);
        return OS_LIN_ATSPI_PREP_ABORT;
    }

    int32_t caret = os_lin_atspi_get_caret(d, conn, place->bus_name, place->obj_path, deadline_ns);
    size_t cur_a = 0u, cur_b = 0u;
    bool already = os_lin_atspi_get_selection(d, conn, place->bus_name, place->obj_path,
                                              deadline_ns, &cur_a, &cur_b) &&
                   cur_a == new_from && cur_b == new_to;
    if (!already) {
        os_lin_atspi_call_void_i32(d, conn, place->bus_name, place->obj_path,
                                   "org.a11y.atspi.Component", "GrabFocus", NULL, 0u, deadline_ns);
        int32_t set_args[3] = { 0, (int32_t)new_from, (int32_t)new_to };
        os_lin_atspi_call_void_i32(d, conn, place->bus_name, place->obj_path,
                                   "org.a11y.atspi.Text", "SetSelection", set_args, 3u, deadline_ns);
        already = os_lin_atspi_get_selection(d, conn, place->bus_name, place->obj_path,
                                             deadline_ns, &cur_a, &cur_b) &&
                  cur_a == new_from && cur_b == new_to;
        if (!already) {
            int32_t add_args[2] = { (int32_t)new_from, (int32_t)new_to };
            os_lin_atspi_call_void_i32(d, conn, place->bus_name, place->obj_path,
                                       "org.a11y.atspi.Text", "AddSelection", add_args, 2u, deadline_ns);
            already = os_lin_atspi_get_selection(d, conn, place->bus_name, place->obj_path,
                                                 deadline_ns, &cur_a, &cur_b) &&
                      cur_a == new_from && cur_b == new_to;
        }
    }
    sb_dbus_close_private(d, &conn);
    if (!already) return OS_LIN_ATSPI_PREP_FALLBACK;

    ctx->active = true;
    snprintf(ctx->bus_name, sizeof(ctx->bus_name), "%s", place->bus_name);
    snprintf(ctx->obj_path, sizeof(ctx->obj_path), "%s", place->obj_path);
    ctx->old_doc_len = now_len;
    ctx->old_doc_hash = now_hash;
    ctx->from_cp = new_from;
    ctx->to_cp = new_to;
    ctx->saved_caret = caret;
    ctx->restore_caret = (caret >= 0 && ((size_t)caret <= new_from || (size_t)caret >= new_to));
    return OS_LIN_ATSPI_PREP_READY;
}

// If the user's caret had moved outside the replaced span while AI was running, restore it
// adjusted by the new document length delta once the paste lands.
static inline void os_lin_atspi_finish_replace(const OsLinAtspiReplaceCtx *ctx) {
    if (!ctx || !ctx->active || !ctx->restore_caret) return;
    const SbDBusApi *d = os_lin_atspi_dbus_api();
    if (!d) return;

    uint64_t deadline_ns = os_lin_mono_ns() + 300000000uLL;
    SbDBusConnection *conn = os_lin_atspi_connect(d, deadline_ns);
    if (!conn) return;

    size_t new_len = ctx->old_doc_len;
    bool changed = false;
    while (os_lin_mono_ns() < deadline_ns) {
        struct timespec req = { .tv_sec = 0, .tv_nsec = 20000000L };
        nanosleep(&req, NULL);
        size_t dlen = 0u;
        char *doc = os_lin_atspi_get_text(d, conn, ctx->bus_name, ctx->obj_path,
                                          0, -1, OS_LIN_ATSPI_MAX_DOC_BYTES, deadline_ns, &dlen);
        if (!doc) break;
        uint32_t *cp = (uint32_t *)malloc((dlen + 1u) * sizeof(uint32_t));
        if (!cp) { explicit_bzero(doc, dlen); free(doc); break; }
        uint64_t h = os_lin_fnv1a_bytes((const uint8_t *)doc, dlen);
        new_len = os_lin_atspi_normalize_utf8((const uint8_t *)doc, dlen, cp, dlen);
        explicit_bzero(cp, new_len * sizeof(uint32_t));
        free(cp);
        explicit_bzero(doc, dlen);
        free(doc);
        if (new_len != ctx->old_doc_len || h != ctx->old_doc_hash) { changed = true; break; }
    }
    if (changed) {
        size_t back = (size_t)ctx->saved_caret;
        if (back >= ctx->to_cp) {
            back = (back + new_len >= ctx->old_doc_len) ? (back + new_len - ctx->old_doc_len) : 0u;
        }
        int32_t arg = (int32_t)back;
        os_lin_atspi_call_void_i32(d, conn, ctx->bus_name, ctx->obj_path,
                                   "org.a11y.atspi.Text", "SetCaretOffset", &arg, 1u, deadline_ns);
    }
    sb_dbus_close_private(d, &conn);
}
