// LogMac tray popover and tray icon. Needs gdi32 and user32 only.
// The includer defines TrayView first. GDI cannot antialias shapes, so shapes are rasterised
// here into a 32bpp buffer (distance fields) and GDI only draws the ClearType text on top.
#ifndef LOGMAC_TRAY_PAINT_H
#define LOGMAC_TRAY_PAINT_H

#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <wchar.h>

// Panel layout in DIPs. The button rectangles are the two click targets.
#define TP_W 356
#define TP_H 360
#define TP_PAD 16
#define TP_RIGHT (TP_W - TP_PAD)
#define TP_CARD_Y 66
#define TP_ROW_H 62
#define TP_IN_L 30
#define TP_IN_R 326
#define TP_BTN_Y 304
#define TP_BTN_H 42
#define TP_DEV_X 16
#define TP_DEV_W 170
#define TP_PAIR_X 196
#define TP_PAIR_W 144

// Colours are 0xRRGGBB.
#define TP_BG_TOP 0x1C1F26
#define TP_BG_BOTTOM 0x14161B
#define TP_CARD 0x262A32
#define TP_LINE 0x363B45
#define TP_TRACK 0x3A404B
#define TP_TEXT 0xF4F6F9
#define TP_TEXT_2 0xA9B1BE
#define TP_BLUE 0x3B9BFF
#define TP_TEAL 0x22C7D6
#define TP_GREEN 0x4ADE80
#define TP_FOCUS 0xA5CDFF

typedef struct {
    uint32_t *px; // top-down 0xAARRGGBB, straight alpha
    int w, h;
} TpCanvas;

enum { TP_F_TITLE, TP_F_VALUE, TP_F_LABEL, TP_F_BUTTON, TP_F_STRONG, TP_F_SMALL, TP_F_TINY, TP_F_COUNT };

typedef struct {
    HDC dc;
    int dpi;
    HFONT font[TP_F_COUNT];
} TpText;

typedef struct {
    const WCHAR *label;
    double pct; // 0..100, or -1 when there is no reading
    WCHAR detail[64];
    uint32_t from, to;
} TpMetric;

// ---- Shapes ----

static void tp_blend(uint32_t *p, uint32_t rgb, float a) {
    if (a <= 0.0f) return;
    if (a > 1.0f) a = 1.0f;
    float da = (float)(*p >> 24) / 255.0f;
    float oa = a + da * (1.0f - a), k = a / oa;
    uint32_t out = (uint32_t)(oa * 255.0f + 0.5f) << 24;
    for (int s = 0; s <= 16; s += 8) {
        float d = (float)((*p >> s) & 255), c = (float)((rgb >> s) & 255);
        out |= (uint32_t)(d + (c - d) * k + 0.5f) << s;
    }
    *p = out;
}

static uint32_t tp_mix(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0;
    for (int s = 0; s <= 16; s += 8) {
        float x = (float)((a >> s) & 255), y = (float)((b >> s) & 255);
        out |= (uint32_t)(x + (y - x) * t + 0.5f) << s;
    }
    return out;
}

// Rounded rectangle in pixels, blended left to right from c0 to c1.
// stroke 0 fills it; otherwise an outline of that width is drawn inside the edge.
static void tp_rect(TpCanvas *c, float x, float y, float w, float h, float r,
                    uint32_t c0, uint32_t c1, float stroke) {
    if (!c->px || w <= 0.0f || h <= 0.0f) return;
    float hw = w * 0.5f, hh = h * 0.5f, limit = hw < hh ? hw : hh;
    if (r > limit) r = limit;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    int x1 = (int)ceilf(x + w), y1 = (int)ceilf(y + h);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    for (int j = y0; j < y1; j++) {
        float qy = fabsf((float)j + 0.5f - y - hh) - hh + r;
        for (int i = x0; i < x1; i++) {
            float qx = fabsf((float)i + 0.5f - x - hw) - hw + r;
            float d;
            if (qx > 0.0f && qy > 0.0f) d = sqrtf(qx * qx + qy * qy) - r;
            else d = (qx > qy ? qx : qy) - r;
            if (stroke > 0.0f) d = fabsf(d + stroke * 0.5f) - stroke * 0.5f;
            if (d >= 0.5f) continue;
            float at = ((float)i + 0.5f - x) / w;
            uint32_t rgb = c0 == c1 ? c0 : tp_mix(c0, c1, at < 0.0f ? 0.0f : at > 1.0f ? 1.0f : at);
            tp_blend(&c->px[(size_t)j * (size_t)c->w + (size_t)i], rgb, 0.5f - d);
        }
    }
}

// Round-capped line in pixels.
static void tp_stroke(TpCanvas *c, float ax, float ay, float bx, float by, float width, uint32_t rgb) {
    if (!c->px) return;
    float r = width * 0.5f, dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    int x0 = (int)floorf((ax < bx ? ax : bx) - r - 1.0f), x1 = (int)ceilf((ax > bx ? ax : bx) + r + 1.0f);
    int y0 = (int)floorf((ay < by ? ay : by) - r - 1.0f), y1 = (int)ceilf((ay > by ? ay : by) + r + 1.0f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    for (int j = y0; j < y1; j++) {
        for (int i = x0; i < x1; i++) {
            float px = (float)i + 0.5f - ax, py = (float)j + 0.5f - ay;
            float t = len2 > 0.0f ? (px * dx + py * dy) / len2 : 0.0f;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            float ex = px - dx * t, ey = py - dy * t;
            tp_blend(&c->px[(size_t)j * (size_t)c->w + (size_t)i], rgb, 0.5f + r - sqrtf(ex * ex + ey * ey));
        }
    }
}

// The LogMac mark: a monitor whose screen is a rising blue-to-green bar chart.
// Every edge lands on a whole pixel, so it stays sharp at 16 px.
static void tp_mark(TpCanvas *c, int left, int top, int size) {
    float x = (float)left, y = (float)top, u = (float)size / 16.0f;
    float edge = floorf(u + 0.5f);
    if (edge < 1.0f) edge = 1.0f;
    float body_y = floorf(u + 0.5f), body_h = floorf(12.0f * u + 0.5f);
    float body_b = body_y + body_h;

    // Bar width matches the parity of the icon so the group is centred without half pixels.
    int bw = (int)(2.0f * u + 0.5f);
    if ((bw ^ size) & 1) bw += size >= 24 ? 1 : -1;
    if (bw < 1) bw = 1;
    int gap = ((int)(8.0f * u + 0.5f) - 3 * bw + 1) / 2, least = (size + 10) / 20;
    if (gap < least) gap = least;
    if (gap < 1) gap = 1;
    int bx = (size - 3 * bw - 2 * gap) / 2;

    int neck = 2 * bw, foot = (int)(6.0f * u + 0.5f);
    if ((neck ^ size) & 1) neck++;
    if ((foot ^ size) & 1) foot++;
    float base_h = edge, base_y = floorf(15.0f * u + 0.5f) - base_h;
    if (base_y < body_b) base_y = body_b;
    tp_rect(c, x + (float)((size - neck) / 2), y + body_b, (float)neck, base_y - body_b, 0.0f, TP_BLUE, TP_BLUE, 0.0f);
    tp_rect(c, x + (float)((size - foot) / 2), y + base_y, (float)foot, base_h, base_h * 0.4f, TP_TEAL, TP_TEAL, 0.0f);

    tp_rect(c, x, y + body_y, (float)size, body_h, 2.6f * u, 0x0B1424, 0x0B1424, 0.0f);
    tp_rect(c, x, y + body_y, (float)size, body_h, 2.6f * u, TP_BLUE, TP_TEAL, edge);

    static const uint32_t bar[3] = { TP_BLUE, TP_TEAL, TP_GREEN };
    float bottom = body_b - 2.0f * edge;
    for (int i = 0; i < 3; i++) {
        float bh = floorf((3.0f + 2.0f * (float)i) * u + 0.5f);
        tp_rect(c, x + (float)(bx + i * (bw + gap)), y + bottom - bh, (float)bw, bh,
                size >= 28 ? (float)bw * 0.25f : 0.0f, bar[i], bar[i], 0.0f);
    }
}

// ---- Panel shapes ----

static float tp_f(int dpi, int v) { return (float)MulDiv(v, dpi, 96); }

// DIP rectangle with both edges snapped to pixels.
static void tp_box(TpCanvas *c, int dpi, int x, int y, int w, int h, float r, uint32_t rgb, float stroke) {
    float l = tp_f(dpi, x), t = tp_f(dpi, y);
    tp_rect(c, l, t, tp_f(dpi, x + w) - l, tp_f(dpi, y + h) - t, r, rgb, rgb, stroke);
}

// 16 DIP row glyphs: 0 processor, 1 memory module, 2 drive.
static void tp_glyph(TpCanvas *c, int dpi, int kind, int x, int y) {
    float line = tp_f(dpi, 1), r = tp_f(dpi, 2);
    uint32_t rgb = TP_TEXT_2;
    if (kind == 0) {
        for (int i = 0; i < 3; i++) {
            int at = 4 + i * 3;
            tp_box(c, dpi, x + at + 1, y, 1, 2, 0.0f, rgb, 0.0f);
            tp_box(c, dpi, x + at + 1, y + 14, 1, 2, 0.0f, rgb, 0.0f);
            tp_box(c, dpi, x, y + at + 1, 2, 1, 0.0f, rgb, 0.0f);
            tp_box(c, dpi, x + 14, y + at + 1, 2, 1, 0.0f, rgb, 0.0f);
        }
        tp_box(c, dpi, x + 2, y + 2, 12, 12, r, rgb, line);
        tp_box(c, dpi, x + 6, y + 6, 4, 4, 0.0f, rgb, 0.0f);
    } else if (kind == 1) {
        tp_box(c, dpi, x, y + 3, 16, 9, r, rgb, line);
        for (int i = 0; i < 3; i++) tp_box(c, dpi, x + 3 + i * 4, y + 6, 2, 3, 0.0f, rgb, 0.0f);
        for (int i = 0; i < 4; i++) tp_box(c, dpi, x + 2 + i * 3 + (i > 1), y + 12, 2, 2, 0.0f, rgb, 0.0f);
    } else {
        tp_box(c, dpi, x, y + 2, 16, 12, r, rgb, line);
        tp_box(c, dpi, x, y + 8, 16, 1, 0.0f, rgb, 0.0f);
        tp_box(c, dpi, x + 11, y + 10, 2, 2, 0.0f, rgb, 0.0f);
    }
}

static void tp_button(TpCanvas *c, int dpi, int x, int w, uint32_t fill, int focused) {
    float line = tp_f(dpi, 2);
    tp_box(c, dpi, x, TP_BTN_Y, w, TP_BTN_H, tp_f(dpi, 10), fill, 0.0f);
    if (focused) tp_box(c, dpi, x - 4, TP_BTN_Y - 4, w + 8, TP_BTN_H + 8, tp_f(dpi, 14), TP_FOCUS, line);
}

static void tp_shapes(TpCanvas *c, int dpi, const TrayView *v, const TpMetric *m, int hover, int focus) {
    for (int j = 0; j < c->h; j++) {
        uint32_t rgb = 0xFF000000u | tp_mix(TP_BG_TOP, TP_BG_BOTTOM, (float)j / (float)c->h);
        for (int i = 0; i < c->w; i++) c->px[(size_t)j * (size_t)c->w + (size_t)i] = rgb;
    }

    tp_mark(c, MulDiv(TP_PAD, dpi, 96), MulDiv(15, dpi, 96), MulDiv(36, dpi, 96));

    tp_box(c, dpi, TP_PAD, TP_CARD_Y, TP_RIGHT - TP_PAD, 3 * TP_ROW_H, tp_f(dpi, 12), TP_CARD, 0.0f);
    for (int i = 0; i < 3; i++) {
        int y = TP_CARD_Y + i * TP_ROW_H;
        if (i) tp_box(c, dpi, TP_IN_L, y, TP_IN_R - TP_IN_L, 1, 0.0f, TP_LINE, 0.0f);
        tp_glyph(c, dpi, i, TP_IN_L, y + 14);
        tp_box(c, dpi, TP_IN_L, y + 39, TP_IN_R - TP_IN_L, 8, tp_f(dpi, 4), TP_TRACK, 0.0f);
        if (m[i].pct > 0.0) {
            float l = tp_f(dpi, TP_IN_L), t = tp_f(dpi, y + 39), least = tp_f(dpi, 3);
            float w = (tp_f(dpi, TP_IN_R) - l) * (float)(m[i].pct / 100.0);
            tp_rect(c, l, t, w < least ? least : w, tp_f(dpi, y + 47) - t, tp_f(dpi, 4), m[i].from, m[i].to, 0.0f);
        }
    }

    tp_box(c, dpi, TP_PAD + 2, 274, 8, 8, tp_f(dpi, 4), v->address[0] ? TP_GREEN : 0x6B7280, 0.0f);

    tp_button(c, dpi, TP_DEV_X, TP_DEV_W, hover == 1 ? 0x3A404C : 0x2C313A, focus == 1);
    float cx = tp_f(dpi, TP_DEV_X + TP_DEV_W - 18), cy = tp_f(dpi, TP_BTN_Y + TP_BTN_H / 2);
    float arm = tp_f(dpi, 4), pen = 1.6f * (float)dpi / 96.0f;
    uint32_t chevron = hover == 1 ? TP_TEXT : TP_TEXT_2;
    tp_stroke(c, cx, cy - arm, cx + arm, cy, pen, chevron);
    tp_stroke(c, cx + arm, cy, cx, cy + arm, pen, chevron);

    uint32_t pair = v->pairing ? (hover == 2 ? 0x573038 : 0x432830) : (hover == 2 ? 0x3670EE : 0x2563EB);
    tp_button(c, dpi, TP_PAIR_X, TP_PAIR_W, pair, focus == 2);
}

// ---- Text ----

static COLORREF tp_ref(uint32_t rgb) { return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255); }

static void tp_fonts(TpText *t) {
    static const struct { int size, weight; } spec[TP_F_COUNT] = {
        { 19, FW_SEMIBOLD }, { 19, FW_SEMIBOLD }, { 14, FW_SEMIBOLD }, { 14, FW_SEMIBOLD },
        { 12, FW_SEMIBOLD }, { 12, FW_NORMAL },   { 11, FW_NORMAL },
    };
    for (int i = 0; i < TP_F_COUNT; i++)
        t->font[i] = CreateFontW(-MulDiv(spec[i].size, t->dpi, 96), 0, 0, 0, spec[i].weight, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

// One ellipsised line between x0 and x1 (DIPs), sitting on `baseline` so sizes align on a row.
static void tp_text(TpText *t, int font, uint32_t rgb, int x0, int x1, int baseline, UINT align, const WCHAR *s) {
    TEXTMETRICW tm;
    if (t->font[font]) SelectObject(t->dc, t->font[font]);
    if (!GetTextMetricsW(t->dc, &tm)) return;
    RECT r;
    r.left = MulDiv(x0, t->dpi, 96);
    r.right = MulDiv(x1, t->dpi, 96);
    r.top = MulDiv(baseline, t->dpi, 96) - tm.tmAscent;
    r.bottom = r.top + tm.tmHeight;
    SetTextColor(t->dc, tp_ref(rgb));
    DrawTextW(t->dc, s, -1, &r, align | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

// Width in DIPs, rounded up.
static int tp_width(TpText *t, int font, const WCHAR *s) {
    SIZE size = { 0, 0 };
    if (t->font[font]) SelectObject(t->dc, t->font[font]);
    GetTextExtentPoint32W(t->dc, s, (int)wcslen(s), &size);
    return MulDiv(size.cx, 96, t->dpi) + 1;
}

static void tp_amount(WCHAR *out, size_t n, double v) {
    if (v >= 99.95 || fabs(v - floor(v + 0.5)) < 0.05) swprintf(out, n, L"%.0f", v);
    else swprintf(out, n, L"%.1f", v);
}

// "8.6 of 16 GB", or "120 GB of 1.8 TB" when the units differ. Binary units, as Windows shows them.
static void tp_usage(TpMetric *m, uint64_t used, uint64_t total) {
    if (!total) {
        m->pct = -1.0;
        swprintf(m->detail, 64, L"Unavailable");
        return;
    }
    if (used > total) used = total;
    m->pct = 100.0 * (double)used / (double)total;
    double u = (double)used / 1073741824.0, w = (double)total / 1073741824.0;
    int ut = u >= 1000.0, wt = w >= 1000.0;
    WCHAR a[32], b[32];
    tp_amount(a, 32, ut ? u / 1024.0 : u);
    tp_amount(b, 32, wt ? w / 1024.0 : w);
    if (ut == wt) swprintf(m->detail, 64, L"%ls of %ls %ls", a, b, wt ? L"TB" : L"GB");
    else swprintf(m->detail, 64, L"%ls GB of %ls TB", a, b);
}

static void tp_labels(TpText *t, const TrayView *v, const TpMetric *m) {
    WCHAR s[64];
    tp_text(t, TP_F_TITLE, TP_TEXT, 64, TP_RIGHT, 32, DT_LEFT, L"LogMac");

    // The computer name takes at most 60% of the line when a chip follows it.
    int left = 64, room = TP_RIGHT - left;
    int name_w = v->name[0] ? tp_width(t, TP_F_STRONG, v->name) : 0;
    if (v->chip[0] && name_w > room * 3 / 5) name_w = room * 3 / 5;
    if (name_w > room) name_w = room;
    if (name_w) tp_text(t, TP_F_STRONG, 0xD5DAE2, left, left + name_w, 49, DT_LEFT, v->name);
    if (v->chip[0]) tp_text(t, TP_F_SMALL, TP_TEXT_2, left + name_w + (name_w ? 8 : 0), TP_RIGHT, 49, DT_LEFT, v->chip);

    for (int i = 0; i < 3; i++) {
        int base = TP_CARD_Y + i * TP_ROW_H + 27;
        if (m[i].pct < 0.0) swprintf(s, 64, L"\u2013");
        else swprintf(s, 64, L"%d%%", (int)(m[i].pct + 0.5));
        tp_text(t, TP_F_LABEL, TP_TEXT, TP_IN_L + 26, TP_IN_L + 96, base, DT_LEFT, m[i].label);
        tp_text(t, TP_F_SMALL, TP_TEXT_2, TP_IN_L + 96, TP_IN_R - 58, base, DT_RIGHT, m[i].detail);
        tp_text(t, TP_F_VALUE, m[i].pct < 0.0 ? TP_TEXT_2 : TP_TEXT, TP_IN_R - 56, TP_IN_R, base, DT_RIGHT, s);
    }

    if (v->address[0]) {
        tp_text(t, TP_F_SMALL, TP_TEXT_2, 34, 110, 282, DT_LEFT, L"Sharing at");
        tp_text(t, TP_F_STRONG, TP_TEXT, 110, TP_RIGHT, 282, DT_RIGHT, v->address);
    } else {
        tp_text(t, TP_F_SMALL, TP_TEXT_2, 34, TP_RIGHT, 282, DT_LEFT, L"No network address");
    }

    int dev_l = TP_DEV_X + 14, dev_r = TP_DEV_X + TP_DEV_W - 24;
    if (v->paired > 0 || v->online > 0) swprintf(s, 64, L"%d connected \u00B7 %d paired", v->online, v->paired);
    else swprintf(s, 64, L"None paired yet");
    tp_text(t, TP_F_BUTTON, TP_TEXT, dev_l, dev_r, TP_BTN_Y + 18, DT_LEFT, L"Devices");
    tp_text(t, TP_F_TINY, v->online > 0 ? TP_GREEN : TP_TEXT_2, dev_l, dev_r, TP_BTN_Y + 33, DT_LEFT, s);
    tp_text(t, TP_F_BUTTON, v->pairing ? 0xFFB4B4 : 0xFFFFFF, TP_PAIR_X + 8, TP_PAIR_X + TP_PAIR_W - 8,
            TP_BTN_Y + 26, DT_CENTER, v->pairing ? L"Stop pairing" : L"Pair device");
}

// ---- Entry points ----

static void tp_header(BITMAPINFO *bi, int w, int h) {
    ZeroMemory(bi, sizeof *bi);
    bi->bmiHeader.biSize = sizeof bi->bmiHeader;
    bi->bmiHeader.biWidth = w;
    bi->bmiHeader.biHeight = -h; // top-down
    bi->bmiHeader.biPlanes = 1;
    bi->bmiHeader.biBitCount = 32;
    bi->bmiHeader.biCompression = BI_RGB;
}

// Paints the whole 356x360 DIP client area. hover and focus: 0 none, 1 Devices, 2 Pair device.
static void tray_paint(HDC dc, int dpi, const TrayView *v, int hover, int focus) {
    if (!dc || !v) return;
    if (dpi <= 0) dpi = 96;

    TpMetric m[3];
    ZeroMemory(m, sizeof m);
    m[0].label = L"CPU";
    m[0].from = 0x2F7BFF;
    m[0].to = 0x58B0FF;
    if (v->cpu >= 0.0) m[0].pct = v->cpu > 100.0 ? 100.0 : v->cpu;
    else {
        m[0].pct = -1.0;
        swprintf(m[0].detail, 64, L"Measuring\u2026");
    }
    m[1].label = L"Memory";
    m[1].from = 0x22C55E;
    m[1].to = 0x5BEA92;
    tp_usage(&m[1], v->mem_used, v->mem_total);
    m[2].label = L"Disk";
    m[2].from = 0x0FB2CC;
    m[2].to = 0x3FE0E6;
    tp_usage(&m[2], v->disk_used, v->disk_total);
    for (int i = 0; i < 3; i++) {
        if (m[i].pct >= 95.0) m[i].from = 0xF04452, m[i].to = 0xFF7A7A;
        else if (m[i].pct >= 85.0) m[i].from = 0xF59E0B, m[i].to = 0xFFC94D;
    }

    int saved = SaveDC(dc);
    TpCanvas c = { NULL, MulDiv(TP_W, dpi, 96), MulDiv(TP_H, dpi, 96) };
    c.px = (uint32_t *)HeapAlloc(GetProcessHeap(), 0, (size_t)c.w * (size_t)c.h * 4);
    if (c.px) {
        BITMAPINFO bi;
        tp_header(&bi, c.w, c.h);
        tp_shapes(&c, dpi, v, m, hover, focus);
        SetDIBitsToDevice(dc, 0, 0, (DWORD)c.w, (DWORD)c.h, 0, 0, 0, (UINT)c.h, c.px, &bi, DIB_RGB_COLORS);
        HeapFree(GetProcessHeap(), 0, c.px);
    } else {
        // Out of memory: plain background, text still readable.
        RECT all = { 0, 0, c.w, c.h };
        SetDCBrushColor(dc, tp_ref(TP_BG_TOP));
        FillRect(dc, &all, (HBRUSH)GetStockObject(DC_BRUSH));
    }

    TpText t = { dc, dpi, { NULL } };
    tp_fonts(&t);
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    tp_labels(&t, v, m);
    if (saved) RestoreDC(dc, saved);
    else SelectObject(dc, GetStockObject(SYSTEM_FONT));
    for (int i = 0; i < TP_F_COUNT; i++)
        if (t.font[i]) DeleteObject(t.font[i]);
}

// Square alpha icon. The caller frees it with DestroyIcon. NULL on failure.
static HICON tray_icon(int pixels) {
    if (pixels < 16) pixels = 16;
    if (pixels > 256) pixels = 256;
    BITMAPINFO bi;
    void *bits = NULL;
    HICON icon = NULL;
    tp_header(&bi, pixels, pixels);
    HBITMAP color = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!color || !bits) {
        if (color) DeleteObject(color);
        return NULL;
    }
    TpCanvas c = { (uint32_t *)bits, pixels, pixels };
    ZeroMemory(bits, (size_t)pixels * (size_t)pixels * 4);
    tp_mark(&c, 0, 0, pixels);

    // The mask covers fully transparent pixels, for anything that ignores the alpha channel.
    BYTE mask_bits[256 / 8 * 256];
    int stride = (pixels + 15) / 16 * 2;
    ZeroMemory(mask_bits, sizeof mask_bits);
    for (int j = 0; j < pixels; j++)
        for (int i = 0; i < pixels; i++)
            if (!(c.px[j * pixels + i] >> 24)) mask_bits[j * stride + i / 8] |= (BYTE)(0x80 >> (i & 7));
    HBITMAP mask = CreateBitmap(pixels, pixels, 1, 1, mask_bits);
    if (mask) {
        ICONINFO info;
        ZeroMemory(&info, sizeof info);
        info.fIcon = TRUE;
        info.hbmMask = mask;
        info.hbmColor = color;
        icon = CreateIconIndirect(&info);
        DeleteObject(mask);
    }
    DeleteObject(color);
    return icon;
}

#endif
