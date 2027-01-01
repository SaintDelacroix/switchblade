// Linux primary-selection capture for AI Commands, Translate, and {selection} (#747).
// Included at the bottom of os_linux_clip.c so it reuses pick_clip_read_backend,
// clip_parse_types, clip_latin1_to_utf8, and os_linux_paste.h app-id helpers while
// keeping os_linux_clip.c and os_linux.c under the 800-line cap.
//
// Reads ONLY the PRIMARY selection (Wayland `wl-paste --primary`, X11 `xclip -o -selection
// primary`). Never touches CLIPBOARD or g_clip_snap, never sends synthetic Ctrl+C, and fails
// closed when only `xsel` is installed because xsel cannot query X11 TARGETS to verify MIME
// types or password-manager concealment markers.
#pragma once

#include "os_linux_sel_wl.h"
#include "os_linux_atspi_sel.h"

// Matches macOS SWITCHBLADE_AX_SEL_CAP (16 KiB) and fits inside HostReadOp.AxReadContext (20 KiB).
#ifndef OS_LIN_SEL_MAX_BYTES
#define OS_LIN_SEL_MAX_BYTES 16384u
#endif

#ifndef OS_LIN_SEL_TIMEOUT_MS
#define OS_LIN_SEL_TIMEOUT_MS 200
#endif

// Wire status codes matching macOS AxResult and ContextAttachment.parse_wire in src/chat/chat.blood.
enum {
    OS_LIN_AX_NONE       = 0,
    OS_LIN_AX_PENDING    = 1,
    OS_LIN_AX_READY      = 2,
    OS_LIN_AX_EMPTY      = 3,
    OS_LIN_AX_SECURE     = 4,
    OS_LIN_AX_TIMEOUT    = 6,
    OS_LIN_AX_INCOMPLETE = 10,
    OS_LIN_AX_TOO_LARGE  = 11,
};

typedef struct {
    uint64_t        host;
    uint64_t        seq;
    uint8_t         status;
    char            app_id[128];
    char            app_name[128];
    char            window_title[256];
    uint64_t        pid;
    uint64_t        window_id;
    bool            is_terminal_tag;
    size_t          sel_len;
    uint8_t         sel[OS_LIN_SEL_MAX_BYTES + 1u];
    OsLinAtspiPlace atspi_place;
} OsLinSelSnap;

typedef struct {
    uint64_t          host;
    uint64_t          seq;
    bool              has_pre_act;
    OsLinActiveTarget pre_act;
} OsLinSelJob;

static pthread_mutex_t g_sel_mu = PTHREAD_MUTEX_INITIALIZER;
static OsLinSelSnap    g_sel    = { 0 };

// Case-insensitive match against known password-manager app_id / WM_CLASS values
// (aligned with switchblade_mac_util.h and src/clipboard/clip_policy.blood).
static bool os_lin_sel_is_password_manager(const char *app_id) {
    if (!app_id || !app_id[0]) return false;
    size_t len = os_lin_strip_desktop_suffix(app_id);
    static const char *const kExact[] = {
        "1password", "1password7", "1password8", "1password-beta",
        "com.1password", "com.agilebits",
        "bitwarden", "com.bitwarden",
        "keepass", "keepass2", "keepassxc", "keepassxc-proxy", "org.keepassxc",
        "deadbolt", "com.anomaly.deadbolt", "com.kitlangton.deadbolt",
        "ly.anoma.deadbolt", "anomaly.deadbolt",
        "protonpass", "proton-pass", "me.proton.pass",
        "enpass", "in.sinew.enpass",
        "dashlane", "lastpass", "nordpass", "com.nordsec.nordpass",
        "keeper", "keepersecurity", "roboform", "stickypassword",
        "sticky_password", "passwords", "buttercup", "pw.buttercup.desktop", "pass",
        "org.gnome.world.secrets",
        "seahorse", "org.gnome.seahorse.application",
        "kwalletmanager", "kwalletmanager5", "org.kde.kwalletmanager", "org.kde.kwalletmanager5",
        "gcr-prompter", "pinentry", "pinentry-gtk", "pinentry-gtk-2", "pinentry-qt",
        "pinentry-gnome3", "pinentry-curses", "pinentry-tty",
        "hyprpolkitagent", "polkit-gnome-authentication-agent-1", "polkit-kde-authentication-agent-1",
    };
    static const char *const kPrefix[] = {
        "com.1password.", "com.agilebits.", "com.bitwarden.", "org.keepassxc.",
        "anomaly.deadbolt.", "com.anomaly.deadbolt.", "com.kitlangton.deadbolt.", "ly.anoma.deadbolt.",
        "me.proton.pass.", "in.sinew.enpass.", "com.dashlane.", "com.lastpass.",
        "com.keepersecurity.", "com.nordpass.", "com.nordsec.nordpass.", "pw.buttercup.",
        "pinentry-",
    };
    for (size_t i = 0; i < sizeof(kExact) / sizeof(kExact[0]); i++) {
        size_t n = strlen(kExact[i]);
        if (len == n && strncasecmp(app_id, kExact[i], n) == 0) return true;
    }
    for (size_t i = 0; i < sizeof(kPrefix) / sizeof(kPrefix[0]); i++) {
        size_t n = strlen(kPrefix[i]);
        if (len >= n && strncasecmp(app_id, kPrefix[i], n) == 0) return true;
    }
    // Also guard polkit agents and *secrets apps (e.g. org.gnome.World.Secrets).
    char low[128];
    size_t copy_n = len < sizeof(low) - 1u ? len : sizeof(low) - 1u;
    for (size_t i = 0; i < copy_n; i++) low[i] = (char)tolower((unsigned char)app_id[i]);
    low[copy_n] = '\0';
    if (strstr(low, "polkit") != NULL) return true;
    if (copy_n >= 7u && strcmp(low + copy_n - 7u, "secrets") == 0) return true;
    return false;
}

// Strict RFC 3629 UTF-8 validation (rejects overlongs, surrogates, > U+10FFFF, truncated
// trailing sequences, and embedded NUL bytes).
static bool os_lin_sel_utf8_valid(const uint8_t *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        uint8_t b0 = s[i];
        if (b0 == 0x00u) return false;
        if (b0 < 0x80u) { i += 1u; continue; }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (n - i < 2u || (s[i + 1u] & 0xC0u) != 0x80u) return false;
            i += 2u;
        } else if (b0 == 0xE0u) {
            if (n - i < 3u || s[i + 1u] < 0xA0u || s[i + 1u] > 0xBFu ||
                (s[i + 2u] & 0xC0u) != 0x80u) return false;
            i += 3u;
        } else if ((b0 >= 0xE1u && b0 <= 0xECu) || (b0 >= 0xEEu && b0 <= 0xEFu)) {
            if (n - i < 3u || (s[i + 1u] & 0xC0u) != 0x80u ||
                (s[i + 2u] & 0xC0u) != 0x80u) return false;
            i += 3u;
        } else if (b0 == 0xEDu) {
            if (n - i < 3u || s[i + 1u] < 0x80u || s[i + 1u] > 0x9Fu ||
                (s[i + 2u] & 0xC0u) != 0x80u) return false;
            i += 3u;
        } else if (b0 == 0xF0u) {
            if (n - i < 4u || s[i + 1u] < 0x90u || s[i + 1u] > 0xBFu ||
                (s[i + 2u] & 0xC0u) != 0x80u || (s[i + 3u] & 0xC0u) != 0x80u) return false;
            i += 4u;
        } else if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (n - i < 4u || (s[i + 1u] & 0xC0u) != 0x80u ||
                (s[i + 2u] & 0xC0u) != 0x80u || (s[i + 3u] & 0xC0u) != 0x80u) return false;
            i += 4u;
        } else if (b0 == 0xF4u) {
            if (n - i < 4u || s[i + 1u] < 0x80u || s[i + 1u] > 0x8Fu ||
                (s[i + 2u] & 0xC0u) != 0x80u || (s[i + 3u] & 0xC0u) != 0x80u) return false;
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

// Inspect offered MIME types / X11 TARGETS for PRIMARY only (never uses g_clip_snap).
// Returns false on timeout, empty/error, or a truncated TARGETS list (fail closed so a
// trailing concealment marker can never be missed).
static bool os_lin_sel_inspect_primary(ClipBackend be, ClipTypesSnap *out, bool *out_timeout) {
    memset(out, 0, sizeof(*out));
    *out_timeout = false;
    char *argv_wl[] = { (char *)"wl-paste", (char *)"--primary", (char *)"--list-types", NULL };
    char *argv_xc[] = { (char *)"xclip", (char *)"-o", (char *)"-selection", (char *)"primary",
                        (char *)"-t", (char *)"TARGETS", NULL };
    char *const *argv = (be == CLIP_BACKEND_WL) ? argv_wl
                      : (be == CLIP_BACKEND_XCLIP ? argv_xc : NULL);
    if (!argv) return false;

    char lbuf[4096];
    Gui2LinuxChildOpts opts = {
        .timeout_ms = OS_LIN_SEL_TIMEOUT_MS,
        .merge_stderr = false,
        .drain_to_eof = false,
    };
    int code = 127;
    size_t ln = gui2_linux_run_child(argv, &opts, lbuf, sizeof(lbuf), &code);
    if (code == 124) {
        *out_timeout = true;
        return false;
    }
    if (ln + 1u >= sizeof(lbuf)) return false;
    if (ln == 0 || code != 0) {
        if (ln == 0 && (code == 0 || code == 1)) out->empty = true;
        return false;
    }
    clip_parse_types(lbuf, out);
    return out->valid;
}

static void os_lin_sel_decode_payload(OsLinSelSnap *snap, const char *mime,
                                      const uint8_t *raw, size_t got) {
    if (got == 0u) return;
    if (strcmp(mime, "STRING") == 0) {
        if (memchr(raw, 0, got) != NULL) {
            snap->status = OS_LIN_AX_INCOMPLETE;
            return;
        }
        bool conv_trunc = false;
        size_t n = clip_latin1_to_utf8(raw, got, snap->sel, (size_t)OS_LIN_SEL_MAX_BYTES, &conv_trunc);
        if (conv_trunc) {
            explicit_bzero(snap->sel, sizeof(snap->sel));
            snap->status = OS_LIN_AX_TOO_LARGE;
        } else if (n > 0u && os_lin_sel_has_visible_text(snap->sel, n)) {
            snap->sel[n] = '\0';
            snap->sel_len = n;
            snap->status = OS_LIN_AX_READY;
        } else {
            explicit_bzero(snap->sel, sizeof(snap->sel));
            snap->status = OS_LIN_AX_EMPTY;
        }
    } else if (!os_lin_sel_utf8_valid(raw, got)) {
        snap->status = OS_LIN_AX_INCOMPLETE;
    } else if (!os_lin_sel_has_visible_text(raw, got)) {
        snap->status = OS_LIN_AX_EMPTY;
    } else {
        memcpy(snap->sel, raw, got);
        snap->sel[got] = '\0';
        snap->sel_len = got;
        snap->status = OS_LIN_AX_READY;
    }
}

static void os_lin_sel_read_primary(OsLinSelSnap *snap, bool has_pre_act,
                                    const OsLinActiveTarget *pre_act) {
    snap->status = OS_LIN_AX_EMPTY;
    snap->sel_len = 0;
    snap->sel[0] = '\0';

    OsLinActiveTarget act = { 0 };
    bool got_act = false;
    if (has_pre_act && pre_act) {
        act = *pre_act;
        got_act = true;
    } else {
        got_act = os_lin_active_target(&act);
    }
    if (got_act) {
        os_lin_trim_clean(act.app_id);
        os_lin_trim_clean(act.app_name);
        os_lin_trim_clean(act.window_title);
        if (os_lin_target_is_self(&act)) {
            snap->app_id[0] = '\0';
            snap->app_name[0] = '\0';
            snap->window_title[0] = '\0';
            snap->pid = 0u;
            snap->window_id = 0u;
            snap->is_terminal_tag = false;
        } else {
            snprintf(snap->app_id, sizeof(snap->app_id), "%s", act.app_id);
            snprintf(snap->app_name, sizeof(snap->app_name), "%s", act.app_name);
            snprintf(snap->window_title, sizeof(snap->window_title), "%s", act.window_title);
            snap->pid = act.pid;
            snap->window_id = act.window_id;
            snap->is_terminal_tag = act.is_terminal_tag;
        }
    } else {
        snap->app_id[0] = '\0';
        snap->app_name[0] = '\0';
        snap->window_title[0] = '\0';
        snap->pid = 0u;
        snap->window_id = 0u;
        snap->is_terminal_tag = false;
    }
    if (os_lin_sel_is_password_manager(snap->app_id) ||
        os_lin_sel_is_password_manager(snap->app_name)) {
        snap->status = OS_LIN_AX_SECURE;
        return;
    }

    // One sentinel byte past OS_LIN_SEL_MAX_BYTES plus NUL distinguishes exact-fit from oversize.
    const size_t raw_cap = (size_t)OS_LIN_SEL_MAX_BYTES + 2u;
    uint8_t *raw = (uint8_t *)malloc(raw_cap);
    if (!raw) return;

    // Fast path on Wayland: direct ext-data-control-v1 / zwlr-data-control-v1 v2 read (zero subprocesses).
    bool primary_settled = false;
    char wl_mime[64] = { 0 };
    size_t wl_len = 0u;
    uint8_t wl_st = OS_LIN_AX_EMPTY;
    if (os_lin_wl_read_primary_raw(raw, (size_t)OS_LIN_SEL_MAX_BYTES,
                                   &wl_len, wl_mime, sizeof(wl_mime), &wl_st) == OS_LIN_WL_SEL_DONE) {
        primary_settled = true;
        if (wl_st == OS_LIN_AX_READY) {
            os_lin_sel_decode_payload(snap, wl_mime, raw, wl_len);
        } else {
            snap->status = wl_st;
        }
        explicit_bzero(raw, raw_cap);
    }

    if (!primary_settled) {
        ClipBackend be = pick_clip_read_backend();
        if (be != CLIP_BACKEND_NONE) {
            ClipTypesSnap types;
            bool timed_out = false;
            if (!os_lin_sel_inspect_primary(be, &types, &timed_out)) {
                snap->status = timed_out ? OS_LIN_AX_TIMEOUT : OS_LIN_AX_EMPTY;
            } else if (types.concealed) {
                snap->status = OS_LIN_AX_SECURE;
            } else if (types.has_text && types.text_type[0]) {
                char *argv_wl[] = { (char *)"wl-paste", (char *)"--primary", (char *)"--no-newline",
                                    (char *)"--type", types.text_type, NULL };
                char *argv_xc[] = { (char *)"xclip", (char *)"-o", (char *)"-selection", (char *)"primary",
                                    (char *)"-t", types.text_type, NULL };
                char *const *argv = (be == CLIP_BACKEND_WL) ? argv_wl : argv_xc;

                Gui2LinuxChildOpts opts = {
                    .timeout_ms = OS_LIN_SEL_TIMEOUT_MS,
                    .merge_stderr = false,
                    .drain_to_eof = false,
                };
                int code = 127;
                size_t got = gui2_linux_run_child(argv, &opts, (char *)raw, raw_cap, &code);
                if (code == 124) {
                    snap->status = OS_LIN_AX_TIMEOUT;
                } else if (got > (size_t)OS_LIN_SEL_MAX_BYTES) {
                    snap->status = OS_LIN_AX_TOO_LARGE;
                } else if (code == 0) {
                    // TOCTOU guard: re-check PRIMARY targets so a concealed selection published during
                    // the read is discarded instead of surfaced.
                    ClipTypesSnap after;
                    bool after_timeout = false;
                    if (!os_lin_sel_inspect_primary(be, &after, &after_timeout)) {
                        snap->status = after_timeout ? OS_LIN_AX_TIMEOUT : OS_LIN_AX_EMPTY;
                    } else if (after.concealed) {
                        snap->status = OS_LIN_AX_SECURE;
                    } else if (got > 0u) {
                        os_lin_sel_decode_payload(snap, types.text_type, raw, got);
                    }
                }
            }
        }
    }

    explicit_bzero(raw, raw_cap);
    free(raw);

    // AT-SPI2 enrichment & fallback when a non-self external PID is known:
    // - Rejects focused password fields (ATSPI_ROLE_PASSWORD_TEXT) as OS_LIN_AX_SECURE.
    // - Reads keyboard selections (Ctrl+A / Shift+Arrow) when PRIMARY is empty.
    // - Tracks the editable accessible span so AI replace-selected-text can verify/re-select it.
    if (snap->pid > 0uLL &&
        (snap->status == OS_LIN_AX_READY || snap->status == OS_LIN_AX_EMPTY)) {
        OsLinAtspiProbe *probe = (OsLinAtspiProbe *)calloc(1, sizeof(*probe));
        if (probe) {
            bool has_pri = (snap->status == OS_LIN_AX_READY && snap->sel_len > 0u);
            os_lin_atspi_probe_selection(snap->pid, has_pri ? snap->sel : NULL,
                                         has_pri ? snap->sel_len : 0u, probe);
            if (probe->is_password) {
                explicit_bzero(snap->sel, sizeof(snap->sel));
                snap->sel_len = 0u;
                snap->status = OS_LIN_AX_SECURE;
                os_lin_atspi_place_clear(&probe->place);
            } else {
                if (!has_pri && probe->has_text && probe->text_len > 0u &&
                    os_lin_sel_utf8_valid(probe->text, probe->text_len)) {
                    memcpy(snap->sel, probe->text, probe->text_len);
                    snap->sel[probe->text_len] = '\0';
                    snap->sel_len = probe->text_len;
                    snap->status = OS_LIN_AX_READY;
                }
                if (probe->place.valid) {
                    snap->atspi_place = probe->place;
                    memset(&probe->place, 0, sizeof(probe->place));
                }
            }
            explicit_bzero(probe->text, sizeof(probe->text));
            free(probe);
        }
    }
}

static void *os_lin_sel_worker(void *arg) {
    OsLinSelJob *job = (OsLinSelJob *)arg;
    uint64_t host = job->host;
    uint64_t seq = job->seq;
    bool has_pre_act = job->has_pre_act;
    OsLinActiveTarget pre_act = job->pre_act;
    free(job);

    OsLinSelSnap *snap = (OsLinSelSnap *)calloc(1, sizeof(*snap));
    if (!snap) {
        pthread_mutex_lock(&g_sel_mu);
        bool current = (g_sel.host == host && g_sel.seq == seq);
        if (current) g_sel.status = OS_LIN_AX_EMPTY;
        pthread_mutex_unlock(&g_sel_mu);
        if (current) gui2_linux_shell_post_menu(host, GUI2_MENU_CONTEXT_READY, 0);
        return NULL;
    }
    snap->host = host;
    snap->seq = seq;
    os_lin_sel_read_primary(snap, has_pre_act, &pre_act);

    pthread_mutex_lock(&g_sel_mu);
    bool current = (g_sel.host == host && g_sel.seq == seq);
    if (current) {
        os_lin_atspi_place_clear(&g_sel.atspi_place);
        explicit_bzero(&g_sel, sizeof(g_sel));
        g_sel = *snap;
        memset(&snap->atspi_place, 0, sizeof(snap->atspi_place));
    }
    pthread_mutex_unlock(&g_sel_mu);

    os_lin_atspi_place_clear(&snap->atspi_place);
    explicit_bzero(snap, sizeof(*snap));
    free(snap);
    if (current) gui2_linux_shell_post_menu(host, GUI2_MENU_CONTEXT_READY, 0);
    return NULL;
}

uint64_t switchblade_mac_ai_capture_selection(uint64_t host) {
    if (host == 0uLL || gui2_linux_shell_is_headless(host)) return 0;
    OsLinSelJob *job = (OsLinSelJob *)calloc(1, sizeof(*job));
    if (!job) return 0;

    // Capture the active window synchronously before Switchblade maps and takes focus.
    job->has_pre_act = os_lin_active_target(&job->pre_act);

    pthread_mutex_lock(&g_sel_mu);
    uint64_t seq = g_sel.seq + 1uLL;
    if (seq == 0uLL) seq = 1uLL;
    os_lin_atspi_place_clear(&g_sel.atspi_place);
    explicit_bzero(&g_sel, sizeof(g_sel));
    g_sel.host = host;
    g_sel.seq = seq;
    g_sel.status = OS_LIN_AX_PENDING;
    pthread_mutex_unlock(&g_sel_mu);

    job->host = host;
    job->seq = seq;
    pthread_t th;
    if (pthread_create(&th, NULL, os_lin_sel_worker, job) != 0) {
        free(job);
        pthread_mutex_lock(&g_sel_mu);
        if (g_sel.host == host && g_sel.seq == seq) g_sel.status = OS_LIN_AX_NONE;
        pthread_mutex_unlock(&g_sel_mu);
        return 0;
    }
    pthread_detach(th);
    return seq;
}

uint64_t switchblade_mac_ax_read_context(uint64_t host, uint8_t *buf, uint64_t cap) {
    if (host == 0uLL || !buf || cap == 0uLL || gui2_linux_shell_is_headless(host)) return 0;
    pthread_mutex_lock(&g_sel_mu);
    if (g_sel.host != host || g_sel.status == OS_LIN_AX_NONE) {
        pthread_mutex_unlock(&g_sel_mu);
        return 0;
    }
    size_t sel_len = (g_sel.status == OS_LIN_AX_READY) ? g_sel.sel_len : 0u;
    int hdr_len = snprintf(
        (char *)buf,
        (size_t)cap,
        "%u\t%llu\t%s\t%s\t%s\t\t%zu\t%llu\n",
        (unsigned)g_sel.status,
        (unsigned long long)g_sel.pid,
        g_sel.app_name,
        g_sel.app_id,
        g_sel.window_title,
        sel_len,
        (unsigned long long)g_sel.seq
    );
    uint64_t total = 0;
    if (hdr_len > 0 && (uint64_t)hdr_len < cap) {
        total = (uint64_t)hdr_len;
        if (sel_len > 0u) {
            size_t copy_n = gui2_linux_utf8_floor(g_sel.sel, sel_len, (size_t)(cap - total));
            if (copy_n > 0u) memcpy(buf + total, g_sel.sel, copy_n);
            total += (uint64_t)copy_n;
        }
    }
    pthread_mutex_unlock(&g_sel_mu);
    return total;
}
