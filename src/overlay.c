/* Lightweight Win32 layered top-right status indicator (no DX12/DXGI hooks).
   All window and GDI operations run exclusively on the writer thread. */
#include "common.h"
#include "overlay.h"
#include <math.h>
#include <string.h>
#include <wchar.h>

#define OV_HOLD_MS         2200u
#define OV_HOLD_PASSIVE_MS 4000u
#define OV_FADE_MS          500u
#define OV_ALWAYS_HOLD_MS  1500u
#define OV_ALWAYS_ALPHA     210u
#define OV_MARGIN_X          16
#define OV_MARGIN_Y          14
#define OV_HEIGHT            30
#define OV_RADIUS             7.0f
#define OV_MAX_W            240

/* ---------------- pure state machine ---------------- */

void overlay_state_init(overlay_state *s, int mode)
{
    memset(s, 0, sizeof *s);
    s->mode = mode;
}

void overlay_state_notify(overlay_state *s, int status, uint32_t now_ms, int foreground)
{
    if (s->mode == IND_OFF || status == OV_NONE) return;
    s->status = status;
    s->fade_ms = OV_FADE_MS;
    if (s->mode == IND_ALWAYS) {
        s->hold_ms = OV_ALWAYS_HOLD_MS;
    } else {
        s->hold_ms = (status == OV_PASSIVE) ? OV_HOLD_PASSIVE_MS : OV_HOLD_MS;
    }
    if (foreground) {
        s->pending = 0;
        s->start_ms = now_ms;
    } else {
        /* Wait until the game window is visible in the foreground before starting
           the countdown so startup toasts are never missed during splash/loading. */
        s->pending = 1;
        s->start_ms = 0;
    }
}

uint8_t overlay_state_alpha(overlay_state *s, uint32_t now_ms, int foreground)
{
    if (s->mode == IND_OFF || s->status == OV_NONE || !foreground) return 0;
    if (s->pending) {
        s->pending = 0;
        s->start_ms = now_ms;
    }
    uint32_t elapsed = now_ms - s->start_ms;
    if (s->mode == IND_ALWAYS) {
        if (!s->hold_ms || elapsed >= s->hold_ms + s->fade_ms) return (uint8_t)OV_ALWAYS_ALPHA;
        if (elapsed < s->hold_ms) return 255u;
        uint32_t rem = s->fade_ms - (elapsed - s->hold_ms);
        uint32_t boost = ((255u - OV_ALWAYS_ALPHA) * rem) / s->fade_ms;
        return (uint8_t)(OV_ALWAYS_ALPHA + boost);
    }
    /* IND_TOAST */
    if (!s->hold_ms) return 0;
    if (elapsed < s->hold_ms) return 255u;
    if (elapsed < s->hold_ms + s->fade_ms) {
        uint32_t rem = s->fade_ms - (elapsed - s->hold_ms);
        return (uint8_t)((255u * rem) / s->fade_ms);
    }
    s->hold_ms = 0;
    return 0;
}

/* ---------------- Win32 layered window renderer ---------------- */

static volatile LONG g_pending_status;
static volatile LONG g_pending_seq;
static LONG          g_seen_seq;
static overlay_state g_ov;
static int           g_ov_inited;
static int           g_ov_failed;
static HWND          g_hwnd;
static HFONT         g_font;
static int           g_visible;
static int           g_painted_status;
static int           g_cur_w, g_cur_h;
static int           g_last_x, g_last_y;
static uint8_t       g_last_alpha;

/* Persistent premultiplied ARGB surface for the current status label. */
static HDC           g_memdc;
static HBITMAP       g_dib;
static HBITMAP       g_old_bmp;
static uint32_t     *g_bits;

static LRESULT CALLBACK ov_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int ensure_window(void)
{
    if (g_hwnd) return 1;
    if (g_ov_failed) return 0;
    static const wchar_t cls[] = L"Nioh3FpsOverlayClass";
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = ov_wndproc;
    wc.hInstance = g_self ? g_self : GetModuleHandleW(NULL);
    wc.lpszClassName = cls;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        g_ov_failed = 1;
        return 0;
    }
    g_hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        cls, L"", WS_POPUP, 0, 0, 1, 1, NULL, NULL, wc.hInstance, NULL);
    if (!g_hwnd) {
        g_ov_failed = 1;
        return 0;
    }
    g_font = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    if (!g_font) g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    return 1;
}

static float clampf01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/* Blend straight-alpha (r,g,b,a in 0..1) over premultiplied BGRA pixel. */
static uint32_t blend_over(uint32_t dst, float r, float g, float b, float a)
{
    if (a <= 0.0f) return dst;
    float da = (float)((dst >> 24) & 0xFF) / 255.0f;
    float dr = (float)((dst >> 16) & 0xFF) / 255.0f;
    float dg = (float)((dst >> 8) & 0xFF) / 255.0f;
    float db = (float)(dst & 0xFF) / 255.0f;
    float inv = 1.0f - a;
    float oa = a + da * inv;
    float or_ = r * a + dr * inv;
    float og = g * a + dg * inv;
    float ob = b * a + db * inv;
    uint32_t A = (uint32_t)(clampf01(oa) * 255.0f + 0.5f);
    uint32_t R = (uint32_t)(clampf01(or_) * 255.0f + 0.5f);
    uint32_t G = (uint32_t)(clampf01(og) * 255.0f + 0.5f);
    uint32_t B = (uint32_t)(clampf01(ob) * 255.0f + 0.5f);
    return (A << 24) | (R << 16) | (G << 8) | B;
}

/* Signed distance to a rounded rectangle centered at (0,0) with half-extents (hx,hy). */
static float sd_round_box(float px, float py, float hx, float hy, float rad)
{
    float qx = fabsf(px) - (hx - rad);
    float qy = fabsf(py) - (hy - rad);
    float mx = qx > 0.0f ? qx : 0.0f;
    float my = qy > 0.0f ? qy : 0.0f;
    float outside = sqrtf(mx * mx + my * my);
    float inside = qx > qy ? qx : qy;
    if (inside > 0.0f) inside = 0.0f;
    return outside + inside - rad;
}

static void free_surface(void)
{
    if (g_memdc) {
        if (g_old_bmp) SelectObject(g_memdc, g_old_bmp);
        DeleteDC(g_memdc);
        g_memdc = NULL;
    }
    if (g_dib) { DeleteObject(g_dib); g_dib = NULL; }
    g_old_bmp = NULL;
    g_bits = NULL;
}

/* Build a premultiplied 32-bit ARGB pill bitmap for the requested status. */
static int render_badge(int status)
{
    const wchar_t *prefix = L"nioh3fps";
    const wchar_t *tag = status == OV_ON ? L"ON" : status == OV_OFF ? L"OFF" : L"PASSIVE";
    float dot_r, dot_g, dot_b, tag_r, tag_g, tag_b;
    if (status == OV_ON) {
        dot_r = 0.24f; dot_g = 0.85f; dot_b = 0.45f;
        tag_r = 0.35f; tag_g = 0.92f; tag_b = 0.55f;
    } else if (status == OV_OFF) {
        dot_r = 0.58f; dot_g = 0.61f; dot_b = 0.65f;
        tag_r = 0.72f; tag_g = 0.74f; tag_b = 0.78f;
    } else {
        dot_r = 0.95f; dot_g = 0.68f; dot_b = 0.24f;
        tag_r = 0.98f; tag_g = 0.75f; tag_b = 0.32f;
    }

    HDC screen = GetDC(NULL);
    if (!screen) return 0;
    HDC measure_dc = CreateCompatibleDC(screen);
    if (!measure_dc) { ReleaseDC(NULL, screen); return 0; }
    HFONT old_f = (HFONT)SelectObject(measure_dc, g_font);
    SIZE sz_pre = {0}, sz_tag = {0};
    GetTextExtentPoint32W(measure_dc, prefix, (int)wcslen(prefix), &sz_pre);
    GetTextExtentPoint32W(measure_dc, tag, (int)wcslen(tag), &sz_tag);
    SelectObject(measure_dc, old_f);
    DeleteDC(measure_dc);

    int pad_l = 12, dot_area = 15, gap = 7, pad_r = 12;
    int w = pad_l + dot_area + sz_pre.cx + gap + sz_tag.cx + pad_r;
    if (w > OV_MAX_W) w = OV_MAX_W;
    int h = OV_HEIGHT;

    /* Prepare grayscale mask DIB for crisp GDI text without alpha corruption. */
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof bmi);
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader;
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; /* top-down */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    uint32_t *text_bits = NULL;
    HDC text_dc = CreateCompatibleDC(screen);
    HBITMAP text_bmp = text_dc ? CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, (void **)&text_bits, NULL, 0) : NULL;
    if (!text_dc || !text_bmp || !text_bits) {
        if (text_bmp) DeleteObject(text_bmp);
        if (text_dc) DeleteDC(text_dc);
        ReleaseDC(NULL, screen);
        return 0;
    }
    HBITMAP old_tb = (HBITMAP)SelectObject(text_dc, text_bmp);
    memset(text_bits, 0, (size_t)w * (size_t)h * 4);
    SetBkMode(text_dc, TRANSPARENT);
    HFONT old_tf = (HFONT)SelectObject(text_dc, g_font);
    int text_y = (h - sz_pre.cy) / 2;
    int pre_x = pad_l + dot_area;
    int tag_x = pre_x + sz_pre.cx + gap;
    /* Encode prefix in R channel and status tag in G channel on black ground. */
    SetTextColor(text_dc, RGB(255, 0, 0));
    TextOutW(text_dc, pre_x, text_y, prefix, (int)wcslen(prefix));
    SetTextColor(text_dc, RGB(0, 255, 0));
    TextOutW(text_dc, tag_x, text_y, tag, (int)wcslen(tag));
    GdiFlush();
    SelectObject(text_dc, old_tf);
    SelectObject(text_dc, old_tb);
    DeleteDC(text_dc);

    free_surface();
    g_memdc = CreateCompatibleDC(screen);
    g_dib = g_memdc ? CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, (void **)&g_bits, NULL, 0) : NULL;
    ReleaseDC(NULL, screen);
    if (!g_memdc || !g_dib || !g_bits) {
        DeleteObject(text_bmp);
        free_surface();
        return 0;
    }
    g_old_bmp = (HBITMAP)SelectObject(g_memdc, g_dib);
    g_cur_w = w;
    g_cur_h = h;

    float cx = (float)w * 0.5f, cy = (float)h * 0.5f;
    float hx = cx - 0.5f, hy = cy - 0.5f;
    float dot_cx = (float)pad_l + 4.5f, dot_cy = cy, dot_rad = 4.0f;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float px = (float)x + 0.5f - cx;
            float py = (float)y + 0.5f - cy;
            float d = sd_round_box(px, py, hx, hy, OV_RADIUS);
            uint32_t out = 0;
            /* Dark translucent pill background (#12151B at 82% alpha) */
            float fill_cov = clampf01(0.5f - d);
            if (fill_cov > 0.0f) {
                out = blend_over(out, 0.07f, 0.082f, 0.105f, 0.82f * fill_cov);
            }
            /* Subtle 1px light border */
            float border_cov = clampf01(0.5f - fabsf(d + 0.5f));
            if (border_cov > 0.0f) {
                out = blend_over(out, 1.0f, 1.0f, 1.0f, 0.18f * border_cov);
            }
            /* Status indicator dot */
            float dx = (float)x + 0.5f - dot_cx;
            float dy = (float)y + 0.5f - dot_cy;
            float dd = sqrtf(dx * dx + dy * dy) - dot_rad;
            float dot_cov = clampf01(0.5f - dd);
            if (dot_cov > 0.0f) {
                out = blend_over(out, dot_r, dot_g, dot_b, dot_cov);
            }
            /* Anti-aliased text masks from GDI DIB */
            uint32_t tm = text_bits[y * w + x];
            float pre_a = (float)((tm >> 16) & 0xFF) / 255.0f;
            float tag_a = (float)((tm >> 8) & 0xFF) / 255.0f;
            if (pre_a > 0.0f) out = blend_over(out, 0.88f, 0.90f, 0.93f, pre_a);
            if (tag_a > 0.0f) out = blend_over(out, tag_r, tag_g, tag_b, tag_a);
            g_bits[y * w + x] = out;
        }
    }

    DeleteObject(text_bmp);
    g_painted_status = status;
    return 1;
}

static HWND foreground_game_window(void)
{
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w || w == g_hwnd || !IsWindowVisible(w) || IsIconic(w)) return NULL;
    GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId() ? w : NULL;
}

static void pump_messages(void)
{
    MSG msg;
    while (g_hwnd && PeekMessageW(&msg, g_hwnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void overlay_notify(int status)
{
    InterlockedExchange(&g_pending_status, status);
    InterlockedIncrement(&g_pending_seq);
}

void overlay_tick(void)
{
    if (!g_ov_inited) {
        overlay_state_init(&g_ov, g_cfg.indicator);
        g_ov_inited = 1;
    }
    if (g_ov.mode == IND_OFF || g_ov_failed) return;

    pump_messages();

    HWND game = foreground_game_window();
    int fg = game != NULL;
    DWORD now = GetTickCount();

    LONG seq = InterlockedCompareExchange(&g_pending_seq, 0, 0);
    if (seq != g_seen_seq) {
        g_seen_seq = seq;
        int st = (int)InterlockedCompareExchange(&g_pending_status, 0, 0);
        overlay_state_notify(&g_ov, st, now, fg);
    }

    uint8_t alpha = overlay_state_alpha(&g_ov, now, fg);
    if (!alpha || !game) {
        if (g_visible && g_hwnd) {
            ShowWindow(g_hwnd, SW_HIDE);
            g_visible = 0;
            g_last_alpha = 0;
        }
        return;
    }

    RECT rc;
    if (!GetClientRect(game, &rc) || rc.right < 160 || rc.bottom < 80) return;
    POINT tl = { rc.right, 0 };
    if (!ClientToScreen(game, &tl)) return;

    if (!ensure_window()) return;
    int status_changed = (g_painted_status != g_ov.status || !g_memdc);
    if (status_changed && !render_badge(g_ov.status)) return;

    int x = tl.x - g_cur_w - OV_MARGIN_X;
    int y = tl.y + OV_MARGIN_Y;
    if (!g_visible || status_changed || x != g_last_x || y != g_last_y || alpha != g_last_alpha) {
        POINT pt_dst = { x, y };
        POINT pt_src = { 0, 0 };
        SIZE sz = { g_cur_w, g_cur_h };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA };
        if (!g_visible) {
            UpdateLayeredWindow(g_hwnd, NULL, &pt_dst, &sz, g_memdc, &pt_src, 0, &bf, ULW_ALPHA);
            SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);
            g_visible = 1;
        } else {
            UpdateLayeredWindow(g_hwnd, NULL, &pt_dst, &sz, g_memdc, &pt_src, 0, &bf, ULW_ALPHA);
            if (status_changed) {
                SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
            }
        }
        g_last_x = x;
        g_last_y = y;
        g_last_alpha = alpha;
    }
}
