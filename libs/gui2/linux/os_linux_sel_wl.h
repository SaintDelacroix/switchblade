// Direct Wayland ext-data-control-v1 (v1) / zwlr-data-control-v1 (v2) PRIMARY selection reader.
// Included by os_linux_selection.h (and unit tests); avoids spawning wl-paste subprocesses
// when the compositor advertises data-control with primary_selection support, and enforces the
// same concealment, MIME, timeout, size-cap, UTF-8, and TOCTOU guards.
#pragma once

#include "os_linux_internal.h"
#include <wayland-client.h>

#ifndef OS_LIN_SEL_MAX_BYTES
#define OS_LIN_SEL_MAX_BYTES 16384u
#endif

#ifndef OS_LIN_SEL_TIMEOUT_MS
#define OS_LIN_SEL_TIMEOUT_MS 200
#endif

#define OS_LIN_WL_SEL_MAX_OFFERS 16u
#define OS_LIN_WL_SEL_MAX_MIMES  128u

typedef enum {
    OS_LIN_WL_SEL_UNAVAILABLE = 0, // no live Wayland data-control v2/ext -> caller may fall back
    OS_LIN_WL_SEL_DONE        = 1, // authoritative status written to out_status
} OsLinWlSelRes;

typedef struct {
    struct wl_proxy *proxy;
    char             text_type[64];
    int              text_rank;
    uint32_t         mime_count;
    bool             concealed;
    bool             truncated;
} OsLinWlSelOffer;

typedef struct {
    struct wl_display  *dpy;
    struct wl_registry *reg;
    struct wl_seat     *seat;
    struct wl_proxy    *mgr;
    struct wl_proxy    *dev;
    uint32_t            ext_name;
    uint32_t            zwlr_name;
    uint32_t            zwlr_ver;
    uint32_t            seat_name;
    bool                finished;
    struct wl_proxy    *primary;
    uint64_t            primary_seq;
    OsLinWlSelOffer     offers[OS_LIN_WL_SEL_MAX_OFFERS];
    size_t              offer_count;
} OsLinWlSelCtx;

// Self-contained minimal wl_interface descriptors for ext-data-control-v1 (v1) and
// zwlr-data-control-v1 (v2, which adds primary_selection).
static const struct wl_interface os_lin_wsel_ext_dev_if;
static const struct wl_interface os_lin_wsel_ext_offer_if;
static const struct wl_interface os_lin_wsel_ext_src_if;
static const struct wl_interface os_lin_wsel_wlr_dev_if;
static const struct wl_interface os_lin_wsel_wlr_offer_if;
static const struct wl_interface os_lin_wsel_wlr_src_if;

static const struct wl_interface *os_lin_wsel_ext_types[] = {
    NULL, NULL,
    &os_lin_wsel_ext_src_if, &os_lin_wsel_ext_dev_if, &wl_seat_interface,
    &os_lin_wsel_ext_src_if, &os_lin_wsel_ext_src_if, &os_lin_wsel_ext_offer_if,
};
static const struct wl_message os_lin_wsel_ext_mgr_reqs[] = {
    { "create_data_source", "n", os_lin_wsel_ext_types + 2 },
    { "get_data_device", "no", os_lin_wsel_ext_types + 3 },
    { "destroy", "", os_lin_wsel_ext_types + 0 },
};
static const struct wl_interface os_lin_wsel_ext_mgr_if = {
    "ext_data_control_manager_v1", 1, 3, os_lin_wsel_ext_mgr_reqs, 0, NULL,
};
static const struct wl_message os_lin_wsel_ext_dev_reqs[] = {
    { "set_selection", "?o", os_lin_wsel_ext_types + 5 },
    { "destroy", "", os_lin_wsel_ext_types + 0 },
    { "set_primary_selection", "?o", os_lin_wsel_ext_types + 6 },
};
static const struct wl_message os_lin_wsel_ext_dev_evs[] = {
    { "data_offer", "n", os_lin_wsel_ext_types + 7 },
    { "selection", "?o", os_lin_wsel_ext_types + 7 },
    { "finished", "", os_lin_wsel_ext_types + 0 },
    { "primary_selection", "?o", os_lin_wsel_ext_types + 7 },
};
static const struct wl_interface os_lin_wsel_ext_dev_if = {
    "ext_data_control_device_v1", 1, 3, os_lin_wsel_ext_dev_reqs, 4, os_lin_wsel_ext_dev_evs,
};
static const struct wl_message os_lin_wsel_src_reqs[] = {
    { "offer", "s", os_lin_wsel_ext_types + 0 },
    { "destroy", "", os_lin_wsel_ext_types + 0 },
};
static const struct wl_message os_lin_wsel_src_evs[] = {
    { "send", "sh", os_lin_wsel_ext_types + 0 },
    { "cancelled", "", os_lin_wsel_ext_types + 0 },
};
static const struct wl_interface os_lin_wsel_ext_src_if = {
    "ext_data_control_source_v1", 1, 2, os_lin_wsel_src_reqs, 2, os_lin_wsel_src_evs,
};
static const struct wl_message os_lin_wsel_offer_reqs[] = {
    { "receive", "sh", os_lin_wsel_ext_types + 0 },
    { "destroy", "", os_lin_wsel_ext_types + 0 },
};
static const struct wl_message os_lin_wsel_offer_evs[] = {
    { "offer", "s", os_lin_wsel_ext_types + 0 },
};
static const struct wl_interface os_lin_wsel_ext_offer_if = {
    "ext_data_control_offer_v1", 1, 2, os_lin_wsel_offer_reqs, 1, os_lin_wsel_offer_evs,
};

static const struct wl_interface *os_lin_wsel_wlr_types[] = {
    NULL, NULL,
    &os_lin_wsel_wlr_src_if, &os_lin_wsel_wlr_dev_if, &wl_seat_interface,
    &os_lin_wsel_wlr_src_if, &os_lin_wsel_wlr_src_if, &os_lin_wsel_wlr_offer_if,
};
static const struct wl_message os_lin_wsel_wlr_mgr_reqs[] = {
    { "create_data_source", "n", os_lin_wsel_wlr_types + 2 },
    { "get_data_device", "no", os_lin_wsel_wlr_types + 3 },
    { "destroy", "", os_lin_wsel_wlr_types + 0 },
};
static const struct wl_interface os_lin_wsel_wlr_mgr_if = {
    "zwlr_data_control_manager_v1", 2, 3, os_lin_wsel_wlr_mgr_reqs, 0, NULL,
};
static const struct wl_message os_lin_wsel_wlr_dev_reqs[] = {
    { "set_selection", "?o", os_lin_wsel_wlr_types + 5 },
    { "destroy", "", os_lin_wsel_wlr_types + 0 },
    { "set_primary_selection", "?o", os_lin_wsel_wlr_types + 6 },
};
static const struct wl_message os_lin_wsel_wlr_dev_evs[] = {
    { "data_offer", "n", os_lin_wsel_wlr_types + 7 },
    { "selection", "?o", os_lin_wsel_wlr_types + 7 },
    { "finished", "", os_lin_wsel_wlr_types + 0 },
    { "primary_selection", "?o", os_lin_wsel_wlr_types + 7 },
};
static const struct wl_interface os_lin_wsel_wlr_dev_if = {
    "zwlr_data_control_device_v1", 2, 3, os_lin_wsel_wlr_dev_reqs, 4, os_lin_wsel_wlr_dev_evs,
};
static const struct wl_interface os_lin_wsel_wlr_src_if = {
    "zwlr_data_control_source_v1", 2, 2, os_lin_wsel_src_reqs, 2, os_lin_wsel_src_evs,
};
static const struct wl_interface os_lin_wsel_wlr_offer_if = {
    "zwlr_data_control_offer_v1", 2, 2, os_lin_wsel_offer_reqs, 1, os_lin_wsel_offer_evs,
};

static inline void os_lin_wsel_destroy_proxy(struct wl_proxy *p, uint32_t opcode) {
    if (!p) return;
    wl_proxy_marshal_flags(p, opcode, NULL, wl_proxy_get_version(p), WL_MARSHAL_FLAG_DESTROY);
}

static inline bool os_lin_wsel_is_concealed_mime(const char *mime) {
    if (!mime || !mime[0]) return false;
    return strcasecmp(mime, "x-kde-passwordManagerHint") == 0 ||
           strcasecmp(mime, "org.nspasteboard.ConcealedType") == 0 ||
           strcasecmp(mime, "org.nspasteboard.TransientType") == 0 ||
           strcasecmp(mime, "org.nspasteboard.AutoGeneratedType") == 0;
}

static inline int os_lin_wsel_text_mime_rank(const char *mime) {
    if (!mime || !mime[0]) return 0;
    if (strcmp(mime, "text/plain;charset=utf-8") == 0) return 5;
    if (strcmp(mime, "UTF8_STRING") == 0) return 4;
    if (strcmp(mime, "text/plain") == 0) return 3;
    if (strcmp(mime, "TEXT") == 0) return 2;
    if (strcmp(mime, "STRING") == 0) return 1;
    return 0;
}

static inline OsLinWlSelOffer *os_lin_wsel_find_offer(OsLinWlSelCtx *ctx, struct wl_proxy *p) {
    if (!ctx || !p) return NULL;
    for (size_t i = 0; i < ctx->offer_count; i++) {
        if (ctx->offers[i].proxy == p) return &ctx->offers[i];
    }
    return NULL;
}

static inline void os_lin_wsel_remove_offer(OsLinWlSelCtx *ctx, struct wl_proxy *p) {
    if (!ctx || !p) return;
    for (size_t i = 0; i < ctx->offer_count; i++) {
        if (ctx->offers[i].proxy == p) {
            os_lin_wsel_destroy_proxy(p, 1u);
            if (i + 1u < ctx->offer_count) {
                memmove(&ctx->offers[i], &ctx->offers[i + 1u],
                        (ctx->offer_count - i - 1u) * sizeof(ctx->offers[0]));
            }
            ctx->offer_count--;
            return;
        }
    }
    os_lin_wsel_destroy_proxy(p, 1u);
}

static void os_lin_wsel_on_offer_mime(void *data, struct wl_proxy *offer, const char *mime) {
    OsLinWlSelCtx *ctx = (OsLinWlSelCtx *)data;
    OsLinWlSelOffer *slot = os_lin_wsel_find_offer(ctx, offer);
    if (!slot || !mime) return;
    if (os_lin_wsel_is_concealed_mime(mime)) {
        slot->concealed = true;
        return;
    }
    if (slot->mime_count >= OS_LIN_WL_SEL_MAX_MIMES) {
        slot->truncated = true;
        return;
    }
    slot->mime_count++;
    int rank = os_lin_wsel_text_mime_rank(mime);
    if (rank > slot->text_rank && strlen(mime) < sizeof(slot->text_type)) {
        slot->text_rank = rank;
        snprintf(slot->text_type, sizeof(slot->text_type), "%s", mime);
    }
}

static const struct {
    void (*offer)(void *, struct wl_proxy *, const char *);
} kOsLinWselOfferListener = { os_lin_wsel_on_offer_mime };

static void os_lin_wsel_on_data_offer(void *data, struct wl_proxy *dev, struct wl_proxy *id) {
    (void)dev;
    OsLinWlSelCtx *ctx = (OsLinWlSelCtx *)data;
    if (!id) return;
    if (ctx->offer_count >= OS_LIN_WL_SEL_MAX_OFFERS) {
        // Evict the oldest non-primary offer to keep the table bounded.
        size_t evict = 0;
        for (size_t i = 0; i < ctx->offer_count; i++) {
            if (ctx->offers[i].proxy != ctx->primary) { evict = i; break; }
        }
        os_lin_wsel_remove_offer(ctx, ctx->offers[evict].proxy);
    }
    OsLinWlSelOffer *slot = &ctx->offers[ctx->offer_count++];
    memset(slot, 0, sizeof(*slot));
    slot->proxy = id;
    (void)wl_proxy_add_listener(id, (void (**)(void))&kOsLinWselOfferListener, ctx);
}

static void os_lin_wsel_on_selection(void *data, struct wl_proxy *dev, struct wl_proxy *id) {
    (void)dev;
    OsLinWlSelCtx *ctx = (OsLinWlSelCtx *)data;
    // Never read CLIPBOARD; discard clipboard offers immediately unless shared with primary.
    if (id && id != ctx->primary) os_lin_wsel_remove_offer(ctx, id);
}

static void os_lin_wsel_on_finished(void *data, struct wl_proxy *dev) {
    (void)dev;
    ((OsLinWlSelCtx *)data)->finished = true;
}

static void os_lin_wsel_on_primary(void *data, struct wl_proxy *dev, struct wl_proxy *id) {
    (void)dev;
    OsLinWlSelCtx *ctx = (OsLinWlSelCtx *)data;
    if (ctx->primary && ctx->primary != id) os_lin_wsel_remove_offer(ctx, ctx->primary);
    ctx->primary = id;
    ctx->primary_seq++;
}

static const struct {
    void (*data_offer)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*selection)(void *, struct wl_proxy *, struct wl_proxy *);
    void (*finished)(void *, struct wl_proxy *);
    void (*primary_selection)(void *, struct wl_proxy *, struct wl_proxy *);
} kOsLinWselDevListener = {
    os_lin_wsel_on_data_offer,
    os_lin_wsel_on_selection,
    os_lin_wsel_on_finished,
    os_lin_wsel_on_primary,
};

static void os_lin_wsel_reg_global(void *data, struct wl_registry *reg, uint32_t name,
                                   const char *iface, uint32_t ver) {
    (void)reg;
    if (ver == 0 || !iface) return;
    OsLinWlSelCtx *ctx = (OsLinWlSelCtx *)data;
    if (strcmp(iface, "ext_data_control_manager_v1") == 0 && !ctx->ext_name) {
        ctx->ext_name = name;
    } else if (strcmp(iface, "zwlr_data_control_manager_v1") == 0 && ver >= 2u && !ctx->zwlr_name) {
        ctx->zwlr_name = name;
        ctx->zwlr_ver = ver;
    } else if (strcmp(iface, "wl_seat") == 0 && !ctx->seat_name) {
        ctx->seat_name = name;
    }
}

static void os_lin_wsel_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener kOsLinWselRegListener = {
    os_lin_wsel_reg_global,
    os_lin_wsel_reg_remove,
};

static inline void os_lin_wsel_cleanup(OsLinWlSelCtx *ctx) {
    if (!ctx) return;
    for (size_t i = 0; i < ctx->offer_count; i++) {
        os_lin_wsel_destroy_proxy(ctx->offers[i].proxy, 1u);
    }
    ctx->offer_count = 0;
    ctx->primary = NULL;
    if (ctx->dev) { os_lin_wsel_destroy_proxy(ctx->dev, 1u); ctx->dev = NULL; }
    if (ctx->mgr) { os_lin_wsel_destroy_proxy(ctx->mgr, 2u); ctx->mgr = NULL; }
    if (ctx->seat) { wl_seat_destroy(ctx->seat); ctx->seat = NULL; }
    if (ctx->reg) { wl_registry_destroy(ctx->reg); ctx->reg = NULL; }
    if (ctx->dpy) { wl_display_disconnect(ctx->dpy); ctx->dpy = NULL; }
}

// Read the Wayland PRIMARY selection directly over ext-data-control-v1 or zwlr-data-control-v1 v2.
// Writes raw bytes into `raw_out` (up to `max_bytes + 1` so exact-fit vs oversize is preserved)
// and sets `out_mime` to the chosen MIME type. Returns OS_LIN_WL_SEL_UNAVAILABLE if the Wayland
// display cannot be reached or lacks data-control primary_selection support.
static inline OsLinWlSelRes os_lin_wl_read_primary_raw(uint8_t *raw_out, size_t max_bytes,
                                                       size_t *out_len, char *out_mime, size_t mime_cap,
                                                       uint8_t *out_status) {
    if (out_len) *out_len = 0u;
    if (out_mime && mime_cap > 0u) out_mime[0] = '\0';
    if (out_status) *out_status = 3u; // OS_LIN_AX_EMPTY

    const char *env = getenv("WAYLAND_DISPLAY");
    if (!env || !env[0]) return OS_LIN_WL_SEL_UNAVAILABLE;
    if (env[0] != '/') {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        if (!rt || !rt[0]) return OS_LIN_WL_SEL_UNAVAILABLE;
    }

    OsLinWlSelCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.dpy = wl_display_connect(NULL);
    if (!ctx.dpy) return OS_LIN_WL_SEL_UNAVAILABLE;

    ctx.reg = wl_display_get_registry(ctx.dpy);
    if (!ctx.reg || wl_registry_add_listener(ctx.reg, &kOsLinWselRegListener, &ctx) != 0 ||
        wl_display_roundtrip(ctx.dpy) < 0) {
        os_lin_wsel_cleanup(&ctx);
        return OS_LIN_WL_SEL_UNAVAILABLE;
    }
    if ((!ctx.ext_name && !ctx.zwlr_name) || !ctx.seat_name) {
        os_lin_wsel_cleanup(&ctx);
        return OS_LIN_WL_SEL_UNAVAILABLE;
    }

    bool use_ext = (ctx.ext_name != 0u);
    const struct wl_interface *mgr_if = use_ext ? &os_lin_wsel_ext_mgr_if : &os_lin_wsel_wlr_mgr_if;
    const struct wl_interface *dev_if = use_ext ? &os_lin_wsel_ext_dev_if : &os_lin_wsel_wlr_dev_if;
    uint32_t mgr_name = use_ext ? ctx.ext_name : ctx.zwlr_name;
    uint32_t mgr_ver = use_ext ? 1u : 2u;
    ctx.seat = (struct wl_seat *)wl_registry_bind(ctx.reg, ctx.seat_name, &wl_seat_interface, 1u);
    ctx.mgr = (struct wl_proxy *)wl_registry_bind(ctx.reg, mgr_name, mgr_if, mgr_ver);
    if (!ctx.seat || !ctx.mgr) {
        os_lin_wsel_cleanup(&ctx);
        return OS_LIN_WL_SEL_UNAVAILABLE;
    }
    ctx.dev = wl_proxy_marshal_flags(ctx.mgr, 1u, dev_if, mgr_ver, 0, NULL, ctx.seat);
    if (!ctx.dev || wl_proxy_add_listener(ctx.dev, (void (**)(void))&kOsLinWselDevListener, &ctx) != 0 ||
        wl_display_roundtrip(ctx.dpy) < 0) {
        os_lin_wsel_cleanup(&ctx);
        return OS_LIN_WL_SEL_UNAVAILABLE;
    }
    if (ctx.finished) {
        os_lin_wsel_cleanup(&ctx);
        return OS_LIN_WL_SEL_UNAVAILABLE;
    }

    OsLinWlSelOffer *slot = os_lin_wsel_find_offer(&ctx, ctx.primary);
    if (!slot) {
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 3u; // OS_LIN_AX_EMPTY
        return OS_LIN_WL_SEL_DONE;
    }
    if (slot->concealed) {
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 4u; // OS_LIN_AX_SECURE
        return OS_LIN_WL_SEL_DONE;
    }
    if (slot->truncated || !slot->text_type[0]) {
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 3u; // OS_LIN_AX_EMPTY
        return OS_LIN_WL_SEL_DONE;
    }

    char chosen_mime[64];
    snprintf(chosen_mime, sizeof(chosen_mime), "%s", slot->text_type);
    uint64_t seq_before = ctx.primary_seq;

    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC | O_NONBLOCK) != 0) {
        os_lin_wsel_cleanup(&ctx);
        return OS_LIN_WL_SEL_UNAVAILABLE;
    }
    wl_proxy_marshal_flags(slot->proxy, 0u, NULL, wl_proxy_get_version(slot->proxy), 0, chosen_mime, pfd[1]);
    (void)wl_display_flush(ctx.dpy);
    close(pfd[1]);

    uint64_t deadline_ns = os_lin_mono_ns() + (uint64_t)OS_LIN_SEL_TIMEOUT_MS * 1000000uLL;
    size_t got = 0u;
    size_t read_limit = max_bytes + 1u;
    bool timed_out = false;
    bool read_err = false;
    for (;;) {
        uint64_t now = os_lin_mono_ns();
        if (now >= deadline_ns) { timed_out = true; break; }
        int rem_ms = (int)((deadline_ns - now + 999999uLL) / 1000000uLL);
        struct pollfd p = { .fd = pfd[0], .events = POLLIN };
        int pr = poll(&p, 1, rem_ms);
        if (pr < 0 && errno == EINTR) continue;
        if (pr == 0) { timed_out = true; break; }
        if (pr < 0) { read_err = true; break; }
        for (;;) {
            ssize_t r = read(pfd[0], raw_out + got, read_limit - got);
            if (r > 0) {
                got += (size_t)r;
                if (got >= read_limit) break;
                continue;
            }
            if (r == 0) goto eof;
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            read_err = true;
            goto eof;
        }
        if (got >= read_limit) break;
        if (p.revents & (POLLHUP | POLLERR | POLLNVAL)) break;
    }
eof:
    close(pfd[0]);

    if (timed_out) {
        explicit_bzero(raw_out, got);
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 6u; // OS_LIN_AX_TIMEOUT
        return OS_LIN_WL_SEL_DONE;
    }
    if (got > max_bytes) {
        explicit_bzero(raw_out, got);
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 11u; // OS_LIN_AX_TOO_LARGE
        return OS_LIN_WL_SEL_DONE;
    }
    if (read_err) {
        explicit_bzero(raw_out, got);
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 3u; // OS_LIN_AX_EMPTY
        return OS_LIN_WL_SEL_DONE;
    }

    // TOCTOU guard: dispatch any compositor events queued during the read and verify that
    // primary_selection did not switch to a concealed offer mid-transfer.
    if (wl_display_roundtrip(ctx.dpy) < 0 || ctx.finished) {
        explicit_bzero(raw_out, got);
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = 3u;
        return OS_LIN_WL_SEL_DONE;
    }
    if (ctx.primary_seq != seq_before) {
        OsLinWlSelOffer *after = os_lin_wsel_find_offer(&ctx, ctx.primary);
        bool after_secret = after && after->concealed;
        explicit_bzero(raw_out, got);
        os_lin_wsel_cleanup(&ctx);
        if (out_status) *out_status = after_secret ? 4u : 3u;
        return OS_LIN_WL_SEL_DONE;
    }

    os_lin_wsel_cleanup(&ctx);
    if (out_len) *out_len = got;
    if (out_mime && mime_cap > 0u) snprintf(out_mime, mime_cap, "%s", chosen_mime);
    if (out_status) *out_status = (got > 0u) ? 2u : 3u; // READY or EMPTY
    return OS_LIN_WL_SEL_DONE;
}
