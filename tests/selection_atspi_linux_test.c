// Unit & fake-socket tests for Linux selection span tracking, Wayland MIME filtering,
// Hyprland IPC key dispatch & quiet focus, Hyprland window tags/title parsing, and AI toast.
#define _GNU_SOURCE
#include "os_linux_internal.h"
#include "os_linux_paste.h"
#include "os_linux_sel_wl.h"
#include <ftw.h>
#include <sys/socket.h>
#include <sys/un.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv = PTHREAD_COND_INITIALIZER;
static int             g_paste_events = 0;
static int32_t         g_last_paste_val = 0;
static bool            g_headless = false;

static OsLinActiveTarget g_target = { 0 };
static bool              g_target_ok = false;

bool gui2_linux_shell_is_headless(uint64_t host) { (void)host; return g_headless; }
uint64_t gui2_linux_shell_set_panel_height(uint64_t h, uint64_t pt, bool s) {
    (void)h; (void)pt; (void)s; return 1uLL;
}
void gui2_linux_shell_post_menu(uint64_t host, int32_t menu_id, int32_t val) {
    (void)host;
    if (menu_id == SWITCHBLADE_MENU_PASTE_DISPATCHED) {
        pthread_mutex_lock(&g_mu);
        g_last_paste_val = val;
        g_paste_events++;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_mu);
    }
}
void switchblade_http_shutdown(uint64_t host) { (void)host; }

bool os_lin_active_target(OsLinActiveTarget *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    pthread_mutex_lock(&g_mu);
    bool ok = g_target_ok;
    if (ok) *out = g_target;
    pthread_mutex_unlock(&g_mu);
    return ok;
}

bool os_lin_active_app(char *id_out, size_t id_sz, char *name_out, size_t name_sz) {
    OsLinActiveTarget t;
    if (!os_lin_active_target(&t)) return false;
    snprintf(id_out, id_sz, "%s", t.app_id);
    snprintf(name_out, name_sz, "%s", t.app_name);
    return true;
}

static void set_target(const char *id, const char *name, const char *title,
                       uint64_t pid, uint64_t win, bool term_tag) {
    pthread_mutex_lock(&g_mu);
    memset(&g_target, 0, sizeof(g_target));
    g_target_ok = (id != NULL);
    if (id) {
        snprintf(g_target.app_id, sizeof(g_target.app_id), "%s", id);
        snprintf(g_target.app_name, sizeof(g_target.app_name), "%s", name ? name : id);
        if (title) snprintf(g_target.window_title, sizeof(g_target.window_title), "%s", title);
        g_target.pid = pid;
        g_target.window_id = win;
        g_target.is_terminal_tag = term_tag;
    }
    pthread_mutex_unlock(&g_mu);
}

static int32_t wait_paste(int prev, int timeout_ms) {
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_REALTIME, &ts) == 0);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&g_mu);
    while (g_paste_events == prev) {
        CHECK(pthread_cond_timedwait(&g_cv, &g_mu, &ts) != ETIMEDOUT);
    }
    int32_t v = g_last_paste_val;
    pthread_mutex_unlock(&g_mu);
    return v;
}

static int rm_cb(const char *p, const struct stat *sb, int tf, struct FTW *fb) {
    (void)sb; (void)tf; (void)fb;
    return remove(p);
}

static void write_script(const char *dir, const char *name, const char *body) {
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", dir, name);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    CHECK(fd >= 0);
    CHECK(write(fd, body, strlen(body)) == (ssize_t)strlen(body));
    CHECK(fchmod(fd, 0755) == 0);
    close(fd);
}

static size_t read_file_str(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0u;
    ssize_t n = read(fd, out, cap - 1u);
    close(fd);
    if (n < 0) return 0u;
    out[n] = '\0';
    return (size_t)n;
}

// ---- 1. Pure Unicode visibility, normalization, and span-tracking tests ----

static void test_span_and_visibility(void) {
    CHECK(!os_lin_sel_has_visible_text((const uint8_t *)"", 0u));
    CHECK(!os_lin_sel_has_visible_text((const uint8_t *)" \t\r\n", 4u));
    const char *invis = "\xC2\xA0\xC2\xAD\xE2\x80\x8B\xEF\xBB\xBF\xEF\xBF\xBC";
    CHECK(!os_lin_sel_has_visible_text((const uint8_t *)invis, strlen(invis)));
    CHECK(os_lin_sel_has_visible_text((const uint8_t *)"  a  ", 5u));
    CHECK(os_lin_sel_has_visible_text((const uint8_t *)"\xF0\x9F\x94\xA5", 4u));

    // Qt U+2028/U+2029 -> '\n', NBSP U+00A0 -> ' '.
    const char *qt = "a\xE2\x80\xA8" "b\xE2\x80\xA9" "c\xC2\xA0" "d";
    uint32_t norm[16];
    size_t nn = os_lin_atspi_normalize_utf8((const uint8_t *)qt, strlen(qt), norm, 16u);
    CHECK(nn == 7u && norm[0] == 'a' && norm[1] == '\n' && norm[2] == 'b' &&
          norm[3] == '\n' && norm[4] == 'c' && norm[5] == ' ' && norm[6] == 'd');

    // Span tracking: "Hello world!" with "world" selected at [6..11).
    uint32_t before[64], now[64];
    size_t bl = os_lin_atspi_normalize_utf8((const uint8_t *)"Hello world!", 12u, before, 64u);
    size_t nf = 0u, nt = 0u;

    // Unchanged document -> SAME [6..11).
    CHECK(os_lin_atspi_find_span(before, bl, before, bl, 6u, 11u, &nf, &nt) == OS_LIN_SPAN_SAME);
    CHECK(nf == 6u && nt == 11u);

    // Edit before span ("Hi, Hello world!") -> SAME shifted [10..15).
    size_t nl = os_lin_atspi_normalize_utf8((const uint8_t *)"Hi, Hello world!", 16u, now, 64u);
    CHECK(os_lin_atspi_find_span(before, bl, now, nl, 6u, 11u, &nf, &nt) == OS_LIN_SPAN_SAME);
    CHECK(nf == 10u && nt == 15u);

    // Edit after span ("Hello world? Yes.") -> SAME [6..11).
    nl = os_lin_atspi_normalize_utf8((const uint8_t *)"Hello world? Yes.", 17u, now, 64u);
    CHECK(os_lin_atspi_find_span(before, bl, now, nl, 6u, 11u, &nf, &nt) == OS_LIN_SPAN_SAME);
    CHECK(nf == 6u && nt == 11u);

    // Edit inside span ("Hello planet!") -> CHANGED [6..12).
    nl = os_lin_atspi_normalize_utf8((const uint8_t *)"Hello planet!", 13u, now, 64u);
    CHECK(os_lin_atspi_find_span(before, bl, now, nl, 6u, 11u, &nf, &nt) == OS_LIN_SPAN_CHANGED);
    CHECK(nf == 6u && nt == 12u);

    // Edit crossing boundary -> LOST.
    nl = os_lin_atspi_normalize_utf8((const uint8_t *)"Completely different", 20u, now, 64u);
    CHECK(os_lin_atspi_find_span(before, bl, now, nl, 6u, 11u, &nf, &nt) == OS_LIN_SPAN_LOST);

    // Ambiguous repeated-character insertion ("aaa" -> "aaaa", span [1..2)) -> LOST.
    bl = os_lin_atspi_normalize_utf8((const uint8_t *)"aaa", 3u, before, 64u);
    nl = os_lin_atspi_normalize_utf8((const uint8_t *)"aaaa", 4u, now, 64u);
    CHECK(os_lin_atspi_find_span(before, bl, now, nl, 1u, 2u, &nf, &nt) == OS_LIN_SPAN_LOST);

    printf("PASS test_span_and_visibility\n");
}

// ---- 2. Direct Wayland MIME ranking & concealment helpers ----

static void test_wl_sel_mime_helpers(void) {
    CHECK(os_lin_wsel_is_concealed_mime("x-kde-passwordManagerHint"));
    CHECK(os_lin_wsel_is_concealed_mime("X-KDE-PASSWORDMANAGERHINT"));
    CHECK(os_lin_wsel_is_concealed_mime("org.nspasteboard.ConcealedType"));
    CHECK(os_lin_wsel_is_concealed_mime("org.nspasteboard.TransientType"));
    CHECK(os_lin_wsel_is_concealed_mime("org.nspasteboard.AutoGeneratedType"));
    CHECK(!os_lin_wsel_is_concealed_mime("text/plain;charset=utf-8"));
    CHECK(os_lin_wsel_text_mime_rank("text/plain;charset=utf-8") > os_lin_wsel_text_mime_rank("UTF8_STRING"));
    CHECK(os_lin_wsel_text_mime_rank("UTF8_STRING") > os_lin_wsel_text_mime_rank("text/plain"));
    CHECK(os_lin_wsel_text_mime_rank("text/plain") > os_lin_wsel_text_mime_rank("TEXT"));
    CHECK(os_lin_wsel_text_mime_rank("TEXT") > os_lin_wsel_text_mime_rank("STRING"));
    CHECK(os_lin_wsel_text_mime_rank("image/png") == 0);
    printf("PASS test_wl_sel_mime_helpers\n");
}

// ---- 3. Fake Hyprland socket1 server for native key dispatch & quiet focus ----

typedef struct {
    int             listen_fd;
    pthread_t       thread;
    pthread_mutex_t mu;
    bool            stop;
    bool            lua_mode;
    char            reqs[16][512];
    size_t          req_count;
} FakeHyprKeySrv;

static void *fake_hypr_srv_main(void *arg) {
    FakeHyprKeySrv *s = (FakeHyprKeySrv *)arg;
    for (;;) {
        int cfd = accept(s->listen_fd, NULL, NULL);
        if (cfd < 0) { if (errno == EINTR) continue; break; }
        pthread_mutex_lock(&s->mu);
        bool stopping = s->stop;
        bool lua = s->lua_mode;
        pthread_mutex_unlock(&s->mu);
        if (stopping) { close(cfd); break; }
        char buf[512];
        ssize_t r = read(cfd, buf, sizeof(buf) - 1u);
        if (r < 0) r = 0;
        buf[r] = '\0';
        const char *rep = "ok";
        pthread_mutex_lock(&s->mu);
        if (s->req_count < 16u) {
            memcpy(s->reqs[s->req_count], buf, (size_t)r + 1u);
            s->req_count++;
        }
        if (lua && strncmp(buf, "dispatch ", 9) == 0) {
            rep = "Invalid dispatcher, use hl.dispatch(...)";
        }
        pthread_mutex_unlock(&s->mu);
        ssize_t w = send(cfd, rep, strlen(rep), MSG_NOSIGNAL);
        (void)w;
        close(cfd);
    }
    return NULL;
}

static void test_hyprland_native_paste_and_focus(const char *root) {
    char hypr_dir[256], inst_dir[320], sock_path[384], bin[256], clog[320], script[512];
    snprintf(hypr_dir, sizeof(hypr_dir), "%s/hypr", root);
    snprintf(inst_dir, sizeof(inst_dir), "%s/hypr/test-sig", root);
    snprintf(sock_path, sizeof(sock_path), "%s/hypr/test-sig/.socket.sock", root);
    snprintf(bin, sizeof(bin), "%s/bin_hypr", root);
    snprintf(clog, sizeof(clog), "%s/hypr_clip.log", root);
    CHECK(mkdir(hypr_dir, 0700) == 0);
    CHECK(mkdir(inst_dir, 0700) == 0);
    CHECK(mkdir(bin, 0700) == 0);

    // Install only wl-copy (no wtype, no ydotool) so pick_paste_tool selects PASTE_TOOL_HYPRLAND.
    snprintf(script, sizeof(script), "#!/bin/sh\n/bin/cat > '%s'\nexit 0\n", clog);
    write_script(bin, "wl-copy", script);

    FakeHyprKeySrv srv;
    memset(&srv, 0, sizeof(srv));
    CHECK(pthread_mutex_init(&srv.mu, NULL) == 0);
    srv.listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    CHECK(srv.listen_fd >= 0);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock_path);
    CHECK(bind(srv.listen_fd, (const struct sockaddr *)&sa, sizeof(sa)) == 0);
    CHECK(listen(srv.listen_fd, 8) == 0);
    CHECK(pthread_create(&srv.thread, NULL, fake_hypr_srv_main, &srv) == 0);

    setenv("XDG_RUNTIME_DIR", root, 1);
    setenv("HYPRLAND_INSTANCE_SIGNATURE", "test-sig", 1);
    setenv("WAYLAND_DISPLAY", "wayland-test-0", 1);
    unsetenv("DISPLAY");
    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("XDG_SESSION_DESKTOP");
    setenv("PATH", bin, 1);

    CHECK(wm_hypr_socket_reachable());
    CHECK(pick_paste_tool() == PASTE_TOOL_HYPRLAND);

    // Legacy mode: normal app -> CTRL, V; terminal-tagged app -> CTRL SHIFT, V.
    set_target("code", "Code", "main.blood", 1001u, 0xabcdu, false);
    CHECK(switchblade_mac_ai_pin_target(1u) == 1u);
    int prev = g_paste_events;
    uint64_t t = switchblade_mac_ai_paste_back(1u, (const uint8_t *)"hello", 5u);
    CHECK(t >= 2u && wait_paste(prev, 2000) == (int32_t)t);
    pthread_mutex_lock(&srv.mu);
    CHECK(srv.req_count >= 1u);
    CHECK(strcmp(srv.reqs[srv.req_count - 1u], "dispatch sendshortcut CTRL, V, address:0xabcd") == 0);
    pthread_mutex_unlock(&srv.mu);

    // Hyprland terminal tag overrides non-terminal app_id -> CTRL SHIFT, V.
    set_target("com.example.tui", "MyTUI", "lazygit", 1002u, 0xbeefu, true);
    CHECK(switchblade_mac_ai_pin_target(1u) == 1u);
    prev = g_paste_events;
    t = switchblade_mac_ai_paste_back(1u, (const uint8_t *)"git", 3u);
    CHECK(t >= 2u && wait_paste(prev, 2000) == (int32_t)t);
    pthread_mutex_lock(&srv.mu);
    CHECK(strcmp(srv.reqs[srv.req_count - 1u], "dispatch sendshortcut CTRL SHIFT, V, address:0xbeef") == 0);

    // Switch server to Lua mode: legacy dispatch fails with hl.dispatch( hint -> retries Lua eval.
    srv.lua_mode = true;
    srv.req_count = 0u;
    pthread_mutex_unlock(&srv.mu);

    CHECK(wm_hypr_dispatch_key(0x1234u, "CTRL", "V"));
    pthread_mutex_lock(&srv.mu);
    CHECK(srv.req_count == 2u);
    CHECK(strstr(srv.reqs[1], "/eval hl.dispatch(hl.dsp.send_key_state({ mods = \"CTRL\", key = \"V\"") != NULL);

    // Quiet focus in Lua mode saves/restores cursor.no_warps.
    srv.req_count = 0u;
    pthread_mutex_unlock(&srv.mu);
    CHECK(wm_hypr_focus_window_quiet(0x5678u));
    pthread_mutex_lock(&srv.mu);
    CHECK(srv.req_count == 2u);
    CHECK(strstr(srv.reqs[1], "cursor.no_warps") != NULL);
    CHECK(strstr(srv.reqs[1], "address:0x5678") != NULL);
    srv.stop = true;
    pthread_mutex_unlock(&srv.mu);

    // Wake accept() cleanly.
    int wake = wm_hypr_ipc_connect();
    if (wake >= 0) close(wake);
    pthread_join(srv.thread, NULL);
    close(srv.listen_fd);
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    printf("PASS test_hyprland_native_paste_and_focus\n");
}

// ---- 4. Linux AI toast notification tests ----

static void test_ai_toast_notify(const char *root) {
    char bin[256], logp[320], script[512], out[512];
    snprintf(bin, sizeof(bin), "%s/bin_notify", root);
    snprintf(logp, sizeof(logp), "%s/notify.log", root);
    CHECK(mkdir(bin, 0700) == 0);
    snprintf(script, sizeof(script), "#!/bin/sh\nprintf '%%s\\n' \"$*\" > '%s'\n", logp);
    write_script(bin, "notify-send", script);
    setenv("PATH", bin, 1);

    g_headless = true;
    CHECK(switchblade_mac_ai_toast(1u, (const uint8_t *)"Replaced", 8u, 1800u) == 0u);
    g_headless = false;
    CHECK(switchblade_mac_ai_toast(1u, (const uint8_t *)"", 0u, 1800u) == 0u);
    CHECK(switchblade_mac_ai_toast(1u, (const uint8_t *)"Replaced", 8u, 1800u) == 1u);

    // Wait briefly for detached notify-send stub to write its log.
    for (int i = 0; i < 40; i++) {
        if (read_file_str(logp, out, sizeof(out)) > 0u) break;
        os_lin_sleep_ns(10000000L);
    }
    CHECK(strstr(out, "--app-name=Switchblade") != NULL);
    CHECK(strstr(out, "-t 1800") != NULL);
    CHECK(strstr(out, "int:transient:1") != NULL);
    CHECK(strstr(out, "x-canonical-private-synchronous:switchblade-ai") != NULL);
    CHECK(strstr(out, "Replaced") != NULL);
    printf("PASS test_ai_toast_notify\n");
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    char root[] = "/tmp/sb-sel-atspi-XXXXXX";
    CHECK(mkdtemp(root) != NULL);

    test_span_and_visibility();
    test_wl_sel_mime_helpers();
    test_hyprland_native_paste_and_focus(root);
    test_ai_toast_notify(root);

    (void)nftw(root, rm_cb, 32, FTW_DEPTH | FTW_PHYS);
    printf("selection_atspi_linux_test: OK\n");
    return 0;
}
