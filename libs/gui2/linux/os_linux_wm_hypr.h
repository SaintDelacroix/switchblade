// Hyprland socket1 command formatting, IPC helpers, and [[BATCH]] reply validation.
// Kept standalone so os_linux_wm.c, os_linux_paste.h, and unit tests can share it
// without extra cross-module linker dependencies.
#pragma once

#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef WM_OP_SET_FRAME
#define WM_OP_SET_FRAME 0u
#define WM_OP_EXIT_FS   1u
#define WM_OP_ENTER_FS  2u
#endif

static inline bool wm_hypr_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static inline const char *wm_hypr_find_bytes(const char *hay, size_t hlen,
                                             const char *needle, size_t nlen) {
    if (!hay || !needle || nlen == 0 || hlen < nlen) return NULL;
    for (size_t i = 0; i <= hlen - nlen; i++) {
        if (memcmp(hay + i, needle, nlen) == 0) return hay + i;
    }
    return NULL;
}

// Hyprland's socket1 joins [[BATCH]] replies with "\n\n\n" (src/ipc/s1/S1.cpp).
// Require every command's trimmed reply to be literally "ok".
static inline bool wm_hypr_reply_ok(const char *reply, size_t len, size_t expected_cmds) {
    if (!reply || len == 0 || expected_cmds == 0) return false;
    size_t pos = 0;
    size_t count = 0;
    for (;;) {
        const char *sep = wm_hypr_find_bytes(reply + pos, len - pos, "\n\n\n", 3u);
        size_t seg_end = sep ? (size_t)(sep - reply) : len;
        size_t a = pos;
        size_t b = seg_end;
        while (a < b && wm_hypr_is_space(reply[a])) a++;
        while (b > a && wm_hypr_is_space(reply[b - 1u])) b--;
        if (b - a != 2u || reply[a] != 'o' || reply[a + 1u] != 'k') return false;
        count++;
        if (!sep) break;
        pos = seg_end + 3u;
    }
    return count == expected_cmds;
}

// Hyprland's Lua config provider evaluates `dispatch <in>` as `return hl.dispatch(<in>)`
// (src/ipc/s1/Commands.cpp). Legacy commands fail luaL_loadstring before running, so they
// have no side effects and report `hl.dispatch(` in the syntax error and hint note.
static inline bool wm_hypr_reply_is_lua_mode(const char *reply, size_t len) {
    static const char marker[] = "hl.dispatch(";
    return wm_hypr_find_bytes(reply, len, marker, sizeof(marker) - 1u) != NULL;
}

// Format a [[BATCH]] request for either legacy hyprlang dispatchers or Hyprland's Lua
// dispatchers (verified against Hyprland v0.57.2 LuaBindingsDispatchers.cpp and
// LuaBindingsInternal.cpp). Only hex window addresses and integer coordinates are
// interpolated. Returns the number of batched commands, or 0 on invalid op or truncation.
static inline size_t wm_hypr_format_cmd(char *out, size_t cap, bool lua,
                                        uint64_t addr, int32_t x, int32_t y,
                                        int32_t w, int32_t h, uint64_t op) {
    if (!out || cap == 0) return 0;
    int n = 0;
    size_t expected = 0;
    if (op == WM_OP_SET_FRAME) {
        if (lua) {
            expected = 4u;
            // Clear maximized (1) and fullscreen (2) first; Hyprland refuses resize/move while
            // fullscreen. float uses parseToggleStr ("enable"/"on"), not "set" (which toggles).
            n = snprintf(out, cap,
                         "[[BATCH]]dispatch hl.dsp.window.fullscreen_state({ internal = 0, client = 0, action = \"set\", window = \"address:0x%" PRIx64 "\" })"
                         ";dispatch hl.dsp.window.float({ action = \"enable\", window = \"address:0x%" PRIx64 "\" })"
                         ";dispatch hl.dsp.window.resize({ x = %" PRId32 ", y = %" PRId32 ", relative = false, window = \"address:0x%" PRIx64 "\" })"
                         ";dispatch hl.dsp.window.move({ x = %" PRId32 ", y = %" PRId32 ", relative = false, window = \"address:0x%" PRIx64 "\" })",
                         addr, addr, w, h, addr, x, y, addr);
        } else {
            expected = 5u;
            // Legacy fullscreenstate targets the active window, so focus the target first.
            n = snprintf(out, cap,
                         "[[BATCH]]dispatch focuswindow address:0x%" PRIx64
                         ";dispatch fullscreenstate 0 0"
                         ";dispatch setfloating address:0x%" PRIx64
                         ";dispatch resizewindowpixel exact %" PRId32 " %" PRId32 ",address:0x%" PRIx64
                         ";dispatch movewindowpixel exact %" PRId32 " %" PRId32 ",address:0x%" PRIx64,
                         addr, addr, w, h, addr, x, y, addr);
        }
    } else if (op == WM_OP_EXIT_FS || op == WM_OP_ENTER_FS) {
        int fs_state = (op == WM_OP_ENTER_FS) ? 2 : 0;
        expected = 2u;
        if (lua) {
            // focus is hl.dsp.focus (not hl.dsp.window.focus) and warns when the target is missing.
            // fullscreen_state with action = "set" is idempotent and clears both FSMODE_MAXIMIZED (1)
            // and FSMODE_FULLSCREEN (2) when exiting to FSMODE_NONE (0).
            n = snprintf(out, cap,
                         "[[BATCH]]dispatch hl.dsp.focus({ window = \"address:0x%" PRIx64 "\" })"
                         ";dispatch hl.dsp.window.fullscreen_state({ internal = %d, client = %d, action = \"set\", window = \"address:0x%" PRIx64 "\" })",
                         addr, fs_state, fs_state, addr);
        } else {
            n = snprintf(out, cap,
                         "[[BATCH]]dispatch focuswindow address:0x%" PRIx64 ";dispatch fullscreenstate %d %d",
                         addr, fs_state, fs_state);
        }
    } else {
        return 0;
    }
    if (n <= 0 || (size_t)n >= cap) return 0;
    return expected;
}

// ---- Standalone Hyprland socket1 IPC helpers (shared by os_linux_paste.h & tests) ----

static inline int wm_hypr_ipc_connect(void) {
    const char *sig = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!sig || !sig[0] || strchr(sig, '/')) return -1;
    char path[512];
    const char *rt = getenv("XDG_RUNTIME_DIR");
    for (int pass = 0; pass < 2; pass++) {
        int n = 0;
        if (pass == 0) {
            if (!rt || !rt[0]) continue;
            n = snprintf(path, sizeof(path), "%s/hypr/%s/.socket.sock", rt, sig);
        } else {
            n = snprintf(path, sizeof(path), "/tmp/hypr/%s/.socket.sock", sig);
        }
        if (n <= 0 || (size_t)n >= sizeof(path)) continue;
        struct sockaddr_un sa;
        memset(&sa, 0, sizeof(sa));
        sa.sun_family = AF_UNIX;
        if ((size_t)n >= sizeof(sa.sun_path)) continue;
        memcpy(sa.sun_path, path, (size_t)n + 1u);
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) continue;
        struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) return fd;
        close(fd);
    }
    return -1;
}

static inline bool wm_hypr_socket_reachable(void) {
    int fd = wm_hypr_ipc_connect();
    if (fd < 0) return false;
    close(fd);
    return true;
}

static inline size_t wm_hypr_ipc_exchange(const char *req, char *out, size_t cap) {
    if (!req || !out || cap == 0u) return 0u;
    int fd = wm_hypr_ipc_connect();
    if (fd < 0) return 0u;
    const uint8_t *p = (const uint8_t *)req;
    size_t rem = strlen(req);
    bool ok = true;
    while (rem > 0u) {
        ssize_t w = send(fd, p, rem, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { ok = false; break; }
        p += (size_t)w;
        rem -= (size_t)w;
    }
    size_t len = 0u;
    if (ok) {
        while (len < cap) {
            ssize_t r = read(fd, out + len, cap - len);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            len += (size_t)r;
        }
    }
    close(fd);
    return len;
}

// Format a Hyprland key-chord dispatch for either legacy hyprlang (`dispatch sendshortcut`)
// or Lua config mode (`/eval hl.dispatch(hl.dsp.send_key_state(...))` + 50 ms oneshot up).
// `mods` and `key` are restricted to static ASCII chord tokens ("CTRL", "CTRL SHIFT", "SHIFT",
// "V", "Insert", "Left").
static inline bool wm_hypr_format_key_cmd(char *out, size_t cap, bool lua,
                                          uint64_t addr, const char *mods, const char *key) {
    if (!out || cap == 0u || !mods || !key || !key[0]) return false;
    int n = 0;
    if (lua) {
        n = snprintf(
            out, cap,
            "/eval hl.dispatch(hl.dsp.send_key_state({ mods = \"%s\", key = \"%s\", state = \"down\" })) "
            "hl.timer(function() hl.dispatch(hl.dsp.send_key_state({ mods = \"%s\", key = \"%s\", state = \"up\" })) end, "
            "{ timeout = 50, type = \"oneshot\" })",
            mods, key, mods, key);
    } else if (addr != 0uLL) {
        n = snprintf(out, cap, "dispatch sendshortcut %s, %s, address:0x%" PRIx64, mods, key, addr);
    } else {
        n = snprintf(out, cap, "dispatch sendshortcut %s, %s, activewindow", mods, key);
    }
    return n > 0 && (size_t)n < cap;
}

// Format a focus request for a hex window address without warping the cursor.
static inline bool wm_hypr_format_focus_cmd(char *out, size_t cap, bool lua, uint64_t addr) {
    if (!out || cap == 0u || addr == 0uLL) return false;
    int n = 0;
    if (lua) {
        n = snprintf(
            out, cap,
            "/eval local warps = hl.get_config(\"cursor.no_warps\") "
            "hl.config({ cursor = { no_warps = true } }) "
            "pcall(hl.dispatch, hl.dsp.focus({ window = \"address:0x%" PRIx64 "\" })) "
            "hl.config({ cursor = { no_warps = warps } })",
            addr);
    } else {
        n = snprintf(out, cap, "dispatch focuswindow address:0x%" PRIx64, addr);
    }
    return n > 0 && (size_t)n < cap;
}

static inline bool wm_hypr_dispatch_key(uint64_t addr, const char *mods, const char *key) {
    static _Atomic bool s_key_lua = false;
    bool lua = atomic_load_explicit(&s_key_lua, memory_order_relaxed);
    char cmd[512];
    char reply[512];
    if (!wm_hypr_format_key_cmd(cmd, sizeof(cmd), lua, addr, mods, key)) return false;
    size_t rlen = wm_hypr_ipc_exchange(cmd, reply, sizeof(reply));
    if (wm_hypr_reply_ok(reply, rlen, 1u)) return true;
    if (!lua && wm_hypr_reply_is_lua_mode(reply, rlen)) {
        atomic_store_explicit(&s_key_lua, true, memory_order_relaxed);
        if (!wm_hypr_format_key_cmd(cmd, sizeof(cmd), true, addr, mods, key)) return false;
        rlen = wm_hypr_ipc_exchange(cmd, reply, sizeof(reply));
        return wm_hypr_reply_ok(reply, rlen, 1u);
    }
    return false;
}

static inline bool wm_hypr_focus_window_quiet(uint64_t addr) {
    static _Atomic bool s_focus_lua = false;
    if (addr == 0uLL) return false;
    bool lua = atomic_load_explicit(&s_focus_lua, memory_order_relaxed);
    char cmd[512];
    char reply[512];
    if (!wm_hypr_format_focus_cmd(cmd, sizeof(cmd), lua, addr)) return false;
    size_t rlen = wm_hypr_ipc_exchange(cmd, reply, sizeof(reply));
    if (wm_hypr_reply_ok(reply, rlen, 1u)) return true;
    if (!lua && wm_hypr_reply_is_lua_mode(reply, rlen)) {
        atomic_store_explicit(&s_focus_lua, true, memory_order_relaxed);
        if (!wm_hypr_format_focus_cmd(cmd, sizeof(cmd), true, addr)) return false;
        rlen = wm_hypr_ipc_exchange(cmd, reply, sizeof(reply));
        return wm_hypr_reply_ok(reply, rlen, 1u);
    }
    return false;
}
