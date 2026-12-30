#include "../src/overlay.c"
#include <stdio.h>
#include <stdarg.h>

HMODULE g_self;
static int g_checks, g_fail, g_bad_logs;
#define CHECK(x, msg) do { g_checks++; if (!(x)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, msg); } } while (0)

void log_printf(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (strstr(buf, "invalid")) g_bad_logs++;
}

static void test_state_machine(void)
{
    overlay_state s;

    /* IND_OFF is always invisible. */
    overlay_state_init(&s, IND_OFF);
    overlay_state_notify(&s, OV_ON, 1000, 1);
    CHECK(overlay_state_alpha(&s, 1000, 1) == 0, "OFF mode stays invisible");

    /* IND_TOAST: startup notification while not foreground waits until foreground. */
    overlay_state_init(&s, IND_TOAST);
    overlay_state_notify(&s, OV_ON, 1000, 0);
    CHECK(overlay_state_alpha(&s, 5000, 0) == 0, "toast hidden while unfocused");
    CHECK(overlay_state_alpha(&s, 9000, 0) == 0, "toast still pending while unfocused");
    CHECK(overlay_state_alpha(&s, 10000, 1) == 255, "pending startup toast starts full alpha on foreground");
    CHECK(overlay_state_alpha(&s, 12199, 1) == 255, "toast stays full alpha through hold window");
    uint8_t mid = overlay_state_alpha(&s, 12450, 1);
    CHECK(mid > 100 && mid < 160, "toast fades smoothly mid-fade");
    CHECK(overlay_state_alpha(&s, 12700, 1) == 0, "toast completes fade to zero");
    CHECK(overlay_state_alpha(&s, 13000, 1) == 0, "toast stays hidden after completion");

    /* Re-trigger mid-fade on F10 toggle. */
    overlay_state_notify(&s, OV_OFF, 20000, 1);
    CHECK(overlay_state_alpha(&s, 22300, 1) < 255, "fading before re-trigger");
    overlay_state_notify(&s, OV_ON, 22300, 1);
    CHECK(overlay_state_alpha(&s, 22300, 1) == 255 && s.status == OV_ON, "re-trigger restores full alpha");
    CHECK(overlay_state_alpha(&s, 22400, 0) == 0, "alt-tab immediately hides active toast");

    /* PASSIVE holds longer than ON/OFF. */
    overlay_state_init(&s, IND_TOAST);
    overlay_state_notify(&s, OV_PASSIVE, 5000, 1);
    CHECK(overlay_state_alpha(&s, 8500, 1) == 255, "PASSIVE toast holds through 3.5s");
    CHECK(overlay_state_alpha(&s, 9600, 1) == 0, "PASSIVE toast finishes after 4.5s");

    /* Wraparound safety across uint32_t millisecond boundary. */
    overlay_state_init(&s, IND_TOAST);
    overlay_state_notify(&s, OV_ON, 0xFFFFFC00u, 1);
    CHECK(overlay_state_alpha(&s, 0x00000100u, 1) == 255, "uint32 wraparound during hold");
    CHECK(overlay_state_alpha(&s, 0x00000600u, 1) < 255 && overlay_state_alpha(&s, 0x00000600u, 1) > 0, "uint32 wraparound during fade");
    CHECK(overlay_state_alpha(&s, 0x00000900u, 1) == 0, "uint32 wraparound completes fade");

    /* IND_ALWAYS: hidden unfocused, steady alpha focused, brief boost on toggle. */
    overlay_state_init(&s, IND_ALWAYS);
    overlay_state_notify(&s, OV_ON, 100, 1);
    CHECK(overlay_state_alpha(&s, 100, 1) == 255, "ALWAYS boosts on notify");
    CHECK(overlay_state_alpha(&s, 100, 0) == 0, "ALWAYS hides when unfocused");
    uint8_t dec = overlay_state_alpha(&s, 1850, 1);
    CHECK(dec > OV_ALWAYS_ALPHA && dec < 255, "ALWAYS decays boost smoothly");
    CHECK(overlay_state_alpha(&s, 3000, 1) == OV_ALWAYS_ALPHA, "ALWAYS settles at steady alpha");
    CHECK(overlay_state_alpha(&s, 999999, 1) == OV_ALWAYS_ALPHA, "ALWAYS stays visible indefinitely");
}

static void test_config(void)
{
    wchar_t path[MAX_PATH];
    config_t c;
    config_defaults(&c);
    CHECK(c.indicator == IND_TOAST, "default Indicator is Toast");

    GetTempPathW(MAX_PATH, path);
    wcsncat(path, L"nioh3fps_test_overlay.ini", MAX_PATH - wcslen(path) - 1);

    const struct { const char *val; int want; int bad; } cases[] = {
        {"Toast", IND_TOAST, 0}, {"Always", IND_ALWAYS, 0}, {"Off", IND_OFF, 0},
        {"0", IND_OFF, 0}, {"1", IND_TOAST, 0}, {"always", IND_ALWAYS, 0},
        {"bogus", IND_TOAST, 1},
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        FILE *f = _wfopen(path, L"w");
        CHECK(f != NULL, "create temp ini");
        if (!f) continue;
        fprintf(f, "[nioh3fps]\nIndicator=%s\n", cases[i].val);
        fclose(f);
        int before = g_bad_logs;
        config_load(path, &c);
        CHECK(c.indicator == cases[i].want, "Indicator parsed expected value");
        CHECK((g_bad_logs > before) == cases[i].bad, "Indicator invalid warning matches");
    }
    const struct { const char *text; int fps,bad; } rates[] = {
        {"", 120, 0}, {"MaxFPS=120", 120, 0}, {"MaxFPS=165", 165, 0}, {"MaxFPS=240 ; comment", 240, 0},
        {"MaxFPS=119", 120, 1}, {"MaxFPS=241", 120, 1}, {"MaxFPS=fast", 120, 1},
        {"MaxFPS=240\nTimingMode=Smooth", 120, 0}, {"MaxFPS=240\nScaleMin=0.8", 150, 0},
        {"MaxFPS=240\nScaleMin=1", 120, 0}, {"CpuJobs=0", 120, 0},
    };
    for (unsigned i = 0; i < sizeof rates / sizeof rates[0]; i++) {
        FILE *f = _wfopen(path, L"w");
        if (!f) continue;
        fprintf(f, "[nioh3fps]\n%s\n", rates[i].text);
        fclose(f);
        int before = g_bad_logs;
        config_load(path, &c);
        CHECK(c.max_fps == rates[i].fps && !c.fc.uncapped, rates[i].text);
        CHECK((g_bad_logs > before) == rates[i].bad, rates[i].text);
        CHECK(c.cpu[0] && c.cpu[1] && c.cpu[2] == (i != 10) && c.cpu[3], "CPU switches default on, set one by one");
    }
    DeleteFileW(path);
}

static void test_render(void)
{
    CHECK(ensure_window(), "create layered overlay window");
    int statuses[] = { OV_ON, OV_OFF, OV_PASSIVE };
    for (unsigned i = 0; i < 3; i++) {
        CHECK(render_badge(statuses[i]), "render badge ARGB surface");
        CHECK(g_cur_w >= 80 && g_cur_w <= OV_MAX_W && g_cur_h == OV_HEIGHT, "badge dimensions valid");
        int premul_ok = 1, opaque_px = 0, corner_clear = 0;
        for (int y = 0; y < g_cur_h; y++) {
            for (int x = 0; x < g_cur_w; x++) {
                uint32_t px = g_bits[y * g_cur_w + x];
                uint8_t a = (uint8_t)(px >> 24);
                uint8_t r = (uint8_t)(px >> 16);
                uint8_t g = (uint8_t)(px >> 8);
                uint8_t b = (uint8_t)(px & 0xFF);
                if (r > a || g > a || b > a) premul_ok = 0;
                if (a > 180) opaque_px++;
            }
        }
        corner_clear = ((g_bits[0] >> 24) == 0) && ((g_bits[g_cur_w - 1] >> 24) == 0);
        CHECK(premul_ok, "every pixel respects premultiplied alpha invariant");
        CHECK(opaque_px > (g_cur_w * g_cur_h) / 2, "pill interior rendered");
        CHECK(corner_clear, "rounded corners transparent");
    }
    free_surface();
    if (g_hwnd) { DestroyWindow(g_hwnd); g_hwnd = NULL; }
}

int main(void)
{
    test_state_machine();
    test_config();
    test_render();
    printf("%d checks, %d failures\nTEST_OVERLAY: %s\n", g_checks, g_fail, g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
