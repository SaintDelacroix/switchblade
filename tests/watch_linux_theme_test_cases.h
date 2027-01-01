// Focused regression tests for Linux inotify live theme watching (Omarchy + theme.toml).
// Included by tests/watch_linux_test.c.
#pragma once

static void mkdir_p_one(const char *path) {
    char tmp[WL_PATH_CAP];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            (void)mkdir(tmp, 0700);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0700);
}

static void test_watch_theme_omarchy_swap_and_filtering(void) {
    char base[] = "/tmp/sb-watch-theme-XXXXXX";
    assert(mkdtemp(base) != NULL);

    char home[WL_PATH_CAP];
    char state_cur[WL_PATH_CAP], state_theme[WL_PATH_CAP], next_theme[WL_PATH_CAP];
    char sb_cfg[WL_PATH_CAP], p[WL_PATH_CAP];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(state_cur, sizeof(state_cur), "%s/.local/state/omarchy/current", home);
    snprintf(state_theme, sizeof(state_theme), "%s/theme", state_cur);
    snprintf(next_theme, sizeof(next_theme), "%s/next-theme", state_cur);
    snprintf(sb_cfg, sizeof(sb_cfg), "%s/.config/switchblade", home);
    mkdir_p_one(state_theme);
    mkdir_p_one(sb_cfg);

    LinuxWatch *w = make_test_watch(home, true);
    snprintf(w->home, sizeof(w->home), "%s", home);
    sb_watch_theme_dirs_init_with_xdg(w, NULL, NULL);
    assert(w->theme_dir_count == 5);
    for (int i = 0; i < w->theme_dir_count; i++) sb_watch_theme_attach(w, i);
    // Switchblade config, state/current, and state/current/theme are directly watched.
    assert(w->theme_wd[0] >= 0 && w->theme_wd[1] >= 0 && w->theme_wd[2] >= 0);

    // Unrelated files in ~/.config/switchblade and omarchy/current/theme must not dirty theme.
    w->theme_dirty = false;
    snprintf(p, sizeof(p), "%s/overrides.tsv", sb_cfg);
    write_file(p, "accent\tsapphire\n");
    snprintf(p, sizeof(p), "%s/equibop.css", state_theme);
    write_file(p, "body {}\n");
    snprintf(p, sizeof(p), "%s/.icons.lock", state_cur);
    write_file(p, "");
    sb_watch_read_events(w);
    assert(!w->theme_dirty && !w->files_dirty);

    // Direct edit to colors.toml dirties theme without touching file index.
    snprintf(p, sizeof(p), "%s/colors.toml", state_theme);
    write_file(p, "background = \"#1e1e2e\"\n");
    sb_watch_read_events(w);
    assert(w->theme_dirty && !w->files_dirty);

    // Direct edit to switchblade.toml dirties theme.
    w->theme_dirty = false;
    snprintf(p, sizeof(p), "%s/switchblade.toml", state_theme);
    write_file(p, "accent = \"#fab387\"\n");
    sb_watch_read_events(w);
    assert(w->theme_dirty);

    // Atomic Omarchy theme swap: rm -rf current/theme && mv next-theme current/theme + generation/name.
    w->theme_dirty = false;
    int old_theme_wd = w->theme_wd[2];
    mkdir_p_one(next_theme);
    snprintf(p, sizeof(p), "%s/colors.toml", next_theme);
    write_file(p, "background = \"#eff1f5\"\n");
    rm_rf(state_theme);
    assert(rename(next_theme, state_theme) == 0);
    snprintf(p, sizeof(p), "%s/theme.generation", state_cur);
    write_file(p, "123-456\n");
    snprintf(p, sizeof(p), "%s/theme.name", state_cur);
    write_file(p, "catppuccin-latte\n");
    sb_watch_read_events(w);
    assert(w->theme_dirty);
    assert(w->theme_wd[2] >= 0 && w->theme_wd[2] != old_theme_wd);

    // Subsequent in-place edit inside the newly swapped theme directory still triggers theme_dirty.
    w->theme_dirty = false;
    snprintf(p, sizeof(p), "%s/colors.toml", state_theme);
    write_file(p, "background = \"#171922\"\n");
    sb_watch_read_events(w);
    assert(w->theme_dirty);

    // Switchblade's own theme.toml create, atomic rename, and delete all trigger theme_dirty.
    w->theme_dirty = false;
    char tmp_toml[WL_PATH_CAP], final_toml[WL_PATH_CAP];
    snprintf(tmp_toml, sizeof(tmp_toml), "%s/theme.toml.tmp", sb_cfg);
    snprintf(final_toml, sizeof(final_toml), "%s/theme.toml", sb_cfg);
    write_file(tmp_toml, "accent = \"#a6e3a1\"\n");
    sb_watch_read_events(w);
    assert(!w->theme_dirty);
    assert(rename(tmp_toml, final_toml) == 0);
    sb_watch_read_events(w);
    assert(w->theme_dirty);

    w->theme_dirty = false;
    assert(unlink(final_toml) == 0);
    sb_watch_read_events(w);
    assert(w->theme_dirty);

    free_test_watch(w);
    rm_rf(base);
}

static void test_watch_theme_symlink_swap_and_ancestors(void) {
    char base[] = "/tmp/sb-watch-themesym-XXXXXX";
    assert(mkdtemp(base) != NULL);

    char home[WL_PATH_CAP], t1[WL_PATH_CAP], t2[WL_PATH_CAP];
    char cfg_cur[WL_PATH_CAP], cfg_theme[WL_PATH_CAP], tmp_link[WL_PATH_CAP];
    char p[WL_PATH_CAP];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(t1, sizeof(t1), "%s/themes/one", base);
    snprintf(t2, sizeof(t2), "%s/themes/two", base);
    snprintf(cfg_cur, sizeof(cfg_cur), "%s/.config/omarchy/current", home);
    snprintf(cfg_theme, sizeof(cfg_theme), "%s/theme", cfg_cur);
    snprintf(tmp_link, sizeof(tmp_link), "%s/.theme.tmp", cfg_cur);
    mkdir_p_one(home);
    mkdir_p_one(t1);
    mkdir_p_one(t2);

    // Start before ~/.config/omarchy/current exists: ancestor landing should step down as dirs appear.
    LinuxWatch *w = make_test_watch(home, true);
    snprintf(w->home, sizeof(w->home), "%s", home);
    snprintf(w->cache_path, sizeof(w->cache_path), "%s/custom_sb/share/catalog.tsv", base);
    sb_watch_theme_dirs_init_with_xdg(w, NULL, NULL);
    // Custom SWITCHBLADE_HOME config path derived from cache_path.
    char want_cfg[WL_PATH_CAP];
    snprintf(want_cfg, sizeof(want_cfg), "%s/custom_sb/config", base);
    assert(strcmp(w->theme_dir[0], want_cfg) == 0);
    for (int i = 0; i < w->theme_dir_count; i++) sb_watch_theme_attach(w, i);
    // Indices 3 & 4 are ~/.config/omarchy/current and .../theme (anchored on home initially).
    assert(w->theme_wd[3] < 0 && w->theme_anchor_wd[3] >= 0);
    assert(w->theme_wd[4] < 0 && w->theme_anchor_wd[4] >= 0);

    // Step-by-step creation: .config -> omarchy -> current -> symlink theme -> t1.
    char d_cfg[WL_PATH_CAP], d_om[WL_PATH_CAP];
    snprintf(d_cfg, sizeof(d_cfg), "%s/.config", home);
    snprintf(d_om, sizeof(d_om), "%s/.config/omarchy", home);
    assert(mkdir(d_cfg, 0700) == 0);
    sb_watch_read_events(w);
    assert(mkdir(d_om, 0700) == 0);
    sb_watch_read_events(w);
    assert(mkdir(cfg_cur, 0700) == 0);
    sb_watch_read_events(w);
    assert(w->theme_wd[3] >= 0 && w->theme_anchor_wd[3] < 0);

    w->theme_dirty = false;
    assert(symlink(t1, cfg_theme) == 0);
    sb_watch_read_events(w);
    assert(w->theme_dirty && w->theme_wd[4] >= 0 && w->theme_anchor_wd[4] < 0);
    int wd_t1 = w->theme_wd[4];

    // Atomic symlink swap (like `ln -nsf t2 current/theme`): watch must move to t2 and drop t1.
    w->theme_dirty = false;
    assert(symlink(t2, tmp_link) == 0);
    assert(rename(tmp_link, cfg_theme) == 0);
    sb_watch_read_events(w);
    assert(w->theme_dirty);
    int wd_t2 = w->theme_wd[4];
    assert(wd_t2 >= 0 && wd_t2 != wd_t1);
    assert(sb_watch_wd_find(w, wd_t1) == -1);

    // Editing colors.toml in t2 triggers theme_dirty; editing old t1 does not.
    w->theme_dirty = false;
    snprintf(p, sizeof(p), "%s/colors.toml", t1);
    write_file(p, "background = \"#000000\"\n");
    sb_watch_read_events(w);
    assert(!w->theme_dirty);

    snprintf(p, sizeof(p), "%s/colors.toml", t2);
    write_file(p, "background = \"#222222\"\n");
    sb_watch_read_events(w);
    assert(w->theme_dirty);

    free_test_watch(w);
    rm_rf(base);
}

static void test_watch_theme_thread_posts_menu_event(void) {
    char base[] = "/tmp/sb-watch-themethread-XXXXXX";
    assert(mkdtemp(base) != NULL);

    char home[WL_PATH_CAP], state_cur[WL_PATH_CAP], state_theme[WL_PATH_CAP];
    char colors[WL_PATH_CAP], gen[WL_PATH_CAP];
    snprintf(home, sizeof(home), "%s/home", base);
    snprintf(state_cur, sizeof(state_cur), "%s/.local/state/omarchy/current", home);
    snprintf(state_theme, sizeof(state_theme), "%s/theme", state_cur);
    snprintf(colors, sizeof(colors), "%s/colors.toml", state_theme);
    snprintf(gen, sizeof(gen), "%s/theme.generation", state_cur);
    mkdir_p_one(state_theme);
    write_file(colors, "background = \"#1e1e2e\"\n");

    const char *prev_state = getenv("XDG_STATE_HOME");
    const char *prev_cfg = getenv("XDG_CONFIG_HOME");
    char *saved_state = prev_state ? strdup(prev_state) : NULL;
    char *saved_cfg = prev_cfg ? strdup(prev_cfg) : NULL;
    unsetenv("XDG_STATE_HOME");
    unsetenv("XDG_CONFIG_HOME");

    atomic_store(&g_stub_notify_theme, 0);
    assert(switchblade_mac_watch_start(
        1u, (const uint8_t *)home, (uint64_t)strlen(home),
        (const uint8_t *)home, (uint64_t)strlen(home), NULL, 0u) == 1u);

    // Give the background thread a moment to finish attaching initial watches.
    struct timespec nap = { .tv_sec = 0, .tv_nsec = 30 * 1000 * 1000L };
    nanosleep(&nap, NULL);

    write_file(colors, "background = \"#eff1f5\"\n");
    write_file(gen, "999-111\n");

    // Debounce is 60 ms; wait up to 500 ms for the single coalesced GUI2_MENU_THEME_CHANGED wake.
    for (int iter = 0; iter < 50 && atomic_load(&g_stub_notify_theme) == 0; iter++) {
        struct timespec step = { .tv_sec = 0, .tv_nsec = 10 * 1000 * 1000L };
        nanosleep(&step, NULL);
    }
    assert(atomic_load(&g_stub_notify_theme) >= 1);

    assert(switchblade_mac_watch_stop(1u) == 1u);

    if (saved_state) { setenv("XDG_STATE_HOME", saved_state, 1); free(saved_state); }
    if (saved_cfg) { setenv("XDG_CONFIG_HOME", saved_cfg, 1); free(saved_cfg); }
    rm_rf(base);
}

static void test_watch_theme_live_reload(void) {
    test_watch_theme_omarchy_swap_and_filtering();
    test_watch_theme_symlink_swap_and_ancestors();
    test_watch_theme_thread_posts_menu_event();
}
