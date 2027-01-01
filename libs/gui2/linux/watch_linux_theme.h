// Live inotify watching for Switchblade's `theme.toml` and Omarchy's active theme directories.
// Included only by watch_linux_scan.c after watch_add/watch_drop_index are defined.
#pragma once

#include "watch_linux_internal.h"
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>

// Follow symlinks on theme roots so legacy `~/.config/omarchy/current/theme` symlinks
// and user symlinked config directories receive direct file events.
static uint32_t theme_dir_mask(void) {
    return IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE |
           IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;
}

static uint32_t theme_ancestor_mask(void) {
    return IN_CREATE | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;
}

static void watch_drop_or_demote(LinuxWatch *w, int ix) {
    WatchEnt *e = &w->ents[ix];
    if (e->app_anc_for != 0u) {
        watch_count_adjust(w, e->kind, -1);
        e->kind = WATCH_APP_ANCESTOR;
        e->app_index = -1;
    } else if (e->theme_for != 0u || e->theme_anc_for != 0u) {
        watch_count_adjust(w, e->kind, -1);
        e->kind = WATCH_THEME_DIR;
        e->app_index = -1;
    } else {
        (void)inotify_rm_watch(w->ino_fd, e->wd);
        watch_drop_index(w, ix);
    }
}

static int theme_push_dir(LinuxWatch *w, const char *path, uint8_t kind) {
    if (!path || !path[0] || w->theme_dir_count >= WL_THEME_DIRS) return -1;
    for (int i = 0; i < w->theme_dir_count; i++) {
        if (w->theme_kind[i] == kind && strcmp(w->theme_dir[i], path) == 0) return i;
    }
    int idx = w->theme_dir_count++;
    snprintf(w->theme_dir[idx], WL_PATH_CAP, "%s", path);
    w->theme_kind[idx] = kind;
    w->theme_child[idx] = -1;
    w->theme_wd[idx] = -1;
    w->theme_anchor_wd[idx] = -1;
    return idx;
}

static void theme_trim_slash(char *s) {
    size_t n = strlen(s);
    while (n > 1u && s[n - 1u] == '/') s[--n] = '\0';
}

static bool theme_xdg_base(const char *env_val, const char *home, const char *fallback_rel, char out[WL_PATH_CAP]) {
    if (env_val && env_val[0] == '/') {
        int n = snprintf(out, WL_PATH_CAP, "%s", env_val);
        if (n > 0 && (size_t)n < WL_PATH_CAP) {
            theme_trim_slash(out);
            return true;
        }
    }
    if (!home || !home[0]) return false;
    char h[WL_PATH_CAP];
    snprintf(h, sizeof(h), "%s", home);
    theme_trim_slash(h);
    int n = snprintf(out, WL_PATH_CAP, "%s/%s", h, fallback_rel);
    return n > 0 && (size_t)n < WL_PATH_CAP;
}

static void theme_add_omarchy_pair(LinuxWatch *w, const char *base) {
    char cur[WL_PATH_CAP];
    char dir[WL_PATH_CAP];
    int cn = snprintf(cur, sizeof(cur), "%s/omarchy/current", base);
    int dn = snprintf(dir, sizeof(dir), "%s/omarchy/current/theme", base);
    if (cn <= 0 || (size_t)cn >= sizeof(cur) || dn <= 0 || (size_t)dn >= sizeof(dir)) return;
    int pidx = theme_push_dir(w, cur, WL_THEME_OMARCHY_CURRENT);
    int cidx = theme_push_dir(w, dir, WL_THEME_OMARCHY_DIR);
    if (pidx >= 0 && cidx >= 0) w->theme_child[pidx] = cidx;
}

void sb_watch_theme_dirs_init_with_xdg(LinuxWatch *w, const char *xdg_state, const char *xdg_cfg) {
    w->theme_dir_count = 0;
    for (int k = 0; k < WL_THEME_DIRS; k++) {
        w->theme_dir[k][0] = 0;
        w->theme_kind[k] = 0;
        w->theme_child[k] = -1;
        w->theme_wd[k] = -1;
        w->theme_anchor_wd[k] = -1;
    }

    // Switchblade's own config dir: `$SWITCHBLADE_HOME/config` (derived from `cache_path`
    // ending in `/share/catalog.tsv`) or `~/.config/switchblade`.
    static const char kCustomSuffix[] = "/share/catalog.tsv";
    size_t slen = sizeof(kCustomSuffix) - 1u;
    size_t clen = strlen(w->cache_path);
    char sb_cfg[WL_PATH_CAP] = { 0 };
    if (clen > slen && strcmp(w->cache_path + clen - slen, kCustomSuffix) == 0) {
        size_t plen = clen - slen;
        if (plen + 8u < sizeof(sb_cfg)) {
            memcpy(sb_cfg, w->cache_path, plen);
            memcpy(sb_cfg + plen, "/config", 8u);
        }
    } else if (w->home[0]) {
        char h[WL_PATH_CAP];
        snprintf(h, sizeof(h), "%s", w->home);
        theme_trim_slash(h);
        int n = snprintf(sb_cfg, sizeof(sb_cfg), "%s/.config/switchblade", h);
        if (n <= 0 || (size_t)n >= sizeof(sb_cfg)) sb_cfg[0] = 0;
    }
    if (sb_cfg[0]) (void)theme_push_dir(w, sb_cfg, WL_THEME_SWITCHBLADE_CFG);

    char state_base[WL_PATH_CAP] = { 0 };
    char cfg_base[WL_PATH_CAP] = { 0 };
    if (theme_xdg_base(xdg_state, w->home, ".local/state", state_base)) {
        theme_add_omarchy_pair(w, state_base);
    }
    if (theme_xdg_base(xdg_cfg, w->home, ".config", cfg_base) && strcmp(cfg_base, state_base) != 0) {
        theme_add_omarchy_pair(w, cfg_base);
    }
}

void sb_watch_theme_dirs_init(LinuxWatch *w) {
    sb_watch_theme_dirs_init_with_xdg(w, getenv("XDG_STATE_HOME"), getenv("XDG_CONFIG_HOME"));
}

static void theme_wd_release(LinuxWatch *w, int i, bool is_anchor) {
    int wd = is_anchor ? w->theme_anchor_wd[i] : w->theme_wd[i];
    if (is_anchor) w->theme_anchor_wd[i] = -1;
    else w->theme_wd[i] = -1;
    int ix = sb_watch_wd_find(w, wd);
    if (ix < 0) return;
    WatchEnt *e = &w->ents[ix];
    uint8_t bit = (uint8_t)(1u << (unsigned)i);
    if (is_anchor) e->theme_anc_for &= (uint8_t)~bit;
    else e->theme_for &= (uint8_t)~bit;
    if (e->kind == WATCH_THEME_DIR && e->theme_for == 0u && e->theme_anc_for == 0u) {
        if (e->app_anc_for != 0u) {
            e->kind = WATCH_APP_ANCESTOR;
        } else {
            (void)inotify_rm_watch(w->ino_fd, wd);
            watch_drop_index(w, ix);
        }
    }
}

static int theme_watch_bind(LinuxWatch *w, const char *path, int i, bool is_anchor, uint32_t mask, int *err_out) {
    int wd = watch_add(w, path, WATCH_THEME_DIR, -1, 0, mask, err_out, NULL);
    if (wd < 0) return -1;
    int ix = sb_watch_wd_find(w, wd);
    if (ix >= 0) {
        uint8_t bit = (uint8_t)(1u << (unsigned)i);
        if (is_anchor) w->ents[ix].theme_anc_for |= bit;
        else w->ents[ix].theme_for |= bit;
    }
    return wd;
}

// Attach a theme directory watch, or land on its nearest existing ancestor so creating
// `theme.toml` or switching Omarchy themes later attaches automatically.
void sb_watch_theme_attach(LinuxWatch *w, int i) {
    if (i < 0 || i >= w->theme_dir_count || !w->theme_dir[i][0]) return;
    for (int attempt = 0; attempt < 4; attempt++) {
        int err = 0;
        int wd = theme_watch_bind(w, w->theme_dir[i], i, false, theme_dir_mask(), &err);
        if (wd >= 0) {
            if (w->theme_wd[i] >= 0 && w->theme_wd[i] != wd) theme_wd_release(w, i, false);
            w->theme_wd[i] = wd;
            if (w->theme_anchor_wd[i] >= 0) theme_wd_release(w, i, true);
            return;
        }
        if (err != ENOENT && err != ENOTDIR) return;
        if (w->theme_wd[i] >= 0) theme_wd_release(w, i, false);

        char anc[WL_PATH_CAP];
        snprintf(anc, sizeof(anc), "%s", w->theme_dir[i]);
        for (;;) {
            char *sl = strrchr(anc, '/');
            if (!sl) return;
            if (sl == anc) anc[1] = 0;
            else *sl = 0;
            if (!anc[0]) return;
            struct stat st;
            if (stat(anc, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            int awd = theme_watch_bind(w, anc, i, true, theme_ancestor_mask(), NULL);
            if (awd >= 0) {
                if (w->theme_anchor_wd[i] >= 0 && w->theme_anchor_wd[i] != awd) theme_wd_release(w, i, true);
                w->theme_anchor_wd[i] = awd;
            }
            break;
        }
        struct stat dst;
        if (stat(w->theme_dir[i], &dst) != 0 || !S_ISDIR(dst.st_mode)) return;
    }
}

static void sb_watch_theme_on_gone(LinuxWatch *w, uint8_t tfor, uint8_t tanc) {
    if (tfor == 0u && tanc == 0u) return;
    for (int i = 0; i < w->theme_dir_count; i++) {
        uint8_t bit = (uint8_t)(1u << (unsigned)i);
        bool was_dir = (tfor & bit) != 0u;
        bool was_anc = (tanc & bit) != 0u;
        if (was_dir) {
            w->theme_wd[i] = -1;
            w->theme_dirty = true;
        }
        if (was_anc) w->theme_anchor_wd[i] = -1;
        if (was_dir || was_anc) sb_watch_theme_attach(w, i);
    }
}

// Handle theme ancestor creation and filename-filtered theme file updates; returns the
// refreshed `WatchEnt` index (or -1 if this watch was released while re-attaching).
static int sb_watch_theme_event(LinuxWatch *w, const struct inotify_event *ev, int ix) {
    WatchEnt *e = &w->ents[ix];
    if (ev->len == 0 || ev->name[0] == 0) return ix;

    if (e->theme_anc_for != 0u && (ev->mask & (IN_CREATE | IN_MOVED_TO))) {
        uint8_t tanc = e->theme_anc_for;
        char anc_path[WL_PATH_CAP];
        snprintf(anc_path, sizeof(anc_path), "%s", e->path);
        bool matched = false;
        for (int i = 0; i < w->theme_dir_count; i++) {
            if ((tanc & (uint8_t)(1u << (unsigned)i)) &&
                sb_watch_anc_matches(anc_path, w->theme_dir[i], ev->name)) {
                sb_watch_theme_attach(w, i);
                matched = true;
            }
        }
        if (matched) {
            w->theme_dirty = true;
            ix = sb_watch_wd_find(w, ev->wd);
            if (ix < 0) return -1;
            e = &w->ents[ix];
        }
    }

    if (e->theme_for != 0u) {
        uint8_t tfor = e->theme_for;
        for (int i = 0; i < w->theme_dir_count; i++) {
            if (!(tfor & (uint8_t)(1u << (unsigned)i))) continue;
            uint8_t tk = w->theme_kind[i];
            if (tk == WL_THEME_SWITCHBLADE_CFG) {
                if (strcmp(ev->name, "theme.toml") == 0) w->theme_dirty = true;
            } else if (tk == WL_THEME_OMARCHY_CURRENT) {
                if (strcmp(ev->name, "theme") == 0) {
                    w->theme_dirty = true;
                    int child = w->theme_child[i];
                    if (child >= 0 && (ev->mask & (IN_CREATE | IN_MOVED_TO))) {
                        sb_watch_theme_attach(w, child);
                        ix = sb_watch_wd_find(w, ev->wd);
                        if (ix < 0) return -1;
                    }
                } else if (strcmp(ev->name, "theme.generation") == 0 ||
                           strcmp(ev->name, "theme.name") == 0) {
                    w->theme_dirty = true;
                }
            } else if (tk == WL_THEME_OMARCHY_DIR) {
                if (strcmp(ev->name, "colors.toml") == 0 ||
                    strcmp(ev->name, "switchblade.toml") == 0) {
                    w->theme_dirty = true;
                }
            }
        }
    }
    return ix;
}
