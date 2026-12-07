// Theme, text drawing and the frame-time meter.
#include "app/app.h"

#include <math.h>
#include <stdio.h>

Theme g_theme;

static Color color_from_rgba(u32 v) {
    return (Color){(f32)(v >> 24) / 255.0f, (f32)((v >> 16) & 0xFF) / 255.0f,
                   (f32)((v >> 8) & 0xFF) / 255.0f, (f32)(v & 0xFF) / 255.0f};
}

void theme_apply(const ThemeSpec *spec) {
    Color *colors = (Color *)&g_theme;
    for (u32 i = 0; i < THEME_COLOR_COUNT; i++) colors[i] = color_from_rgba(spec->colors[i]);
}

f32 text_width(FontSet *fonts, Str text) {
    return text.len ? fontset_shape(fonts, text)->width : 0;
}

f32 draw_text(Renderer *r, FontSet *fonts, Str text, f32 x, f32 baseline, Color color,
              f32 clip_left, f32 clip_right) {
    if (text.len == 0) return x;
    const ShapedLine *line = fontset_shape(fonts, text);
    for (u32 i = 0; i < line->count; i++) {
        const ShapedGlyph *g = &line->glyphs[i];
        f32 gx = x + g->x;
        if (gx > clip_right) break;
        if (gx + g->advance + 64 < clip_left) continue;
        // Subpixel positioning: snap to a quarter pixel and use the glyph
        // rasterised at that offset.
        f32 whole = floorf(gx);
        u32 bin = (u32)((gx - whole) * FONT_SUBPIXEL_BINS + 0.5f);
        if (bin >= FONT_SUBPIXEL_BINS) {
            bin = 0;
            whole += 1;
        }
        AtlasGlyph ag = fontset_glyph(fonts, g->font, g->glyph_id, bin);
        if (ag.w == 0) continue;
        gfx_glyph(r, whole + (f32)ag.left, roundf(baseline + g->y) - (f32)ag.top, (f32)ag.w,
                  (f32)ag.h, (f32)ag.x, (f32)ag.y, color, ag.color);
    }
    return x + line->width;
}

void meter_push(FrameMeter *m, f32 work_ms, f32 interval_ms) {
    m->work_ms[m->head] = work_ms;
    m->head = (m->head + 1) % METER_SAMPLES;
    if (m->count < METER_SAMPLES) m->count++;
    m->interval_sum_ms += interval_ms;
    if (++m->frames_since_refresh >= 12 || m->shown_fps == 0) {
        // Show the average over the window, not a flickering instant value.
        f32 sum = 0;
        for (u32 i = 0; i < m->count; i++) sum += m->work_ms[i];
        m->shown_work_ms = sum / (f32)m->count;
        f64 mean_interval = m->interval_sum_ms / (f64)m->frames_since_refresh;
        m->shown_fps = mean_interval > 0 ? (f32)(1000.0 / mean_interval) : 0;
        m->frames_since_refresh = 0;
        m->interval_sum_ms = 0;
    }
}

void meter_draw(const FrameMeter *m, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale,
                f32 budget_ms) {
    FontMetrics fm = fontset_metrics(fonts);
    f32 pad = roundf(6 * scale);
    f32 bar_w = MAX(1, roundf(scale * 0.5f));
    f32 graph_w = bar_w * METER_SAMPLES;
    char label[64];
    int n = snprintf(label, sizeof label, "%.2f ms %3.0f fps", (double)m->shown_work_ms,
                     (double)m->shown_fps);
    f32 label_w = ceilf(fontset_shape(fonts, (Str){label, (usize)n})->width);
    f32 w = graph_w + label_w + 3 * pad;
    f32 h = fm.line_height + pad;
    f32 x = right - w, y = top;
    gfx_rect_styled(r, (RectF){x, y, w, h}, g_theme.panel, roundf(5 * scale), MAX(1, roundf(scale)),
                    g_theme.panel_border);
    Color label_color = m->shown_work_ms <= budget_ms ? g_theme.good : g_theme.bad;
    draw_text(r, fonts, (Str){label, (usize)n}, x + pad, y + pad * 0.5f + fm.baseline, label_color,
              x, x + w);

    // One bar per frame, oldest on the left; full height is twice the budget.
    f32 graph_x = x + 2 * pad + label_w;
    f32 graph_h = h - 2 * pad;
    f32 base = y + h - pad;
    for (u32 i = 0; i < m->count; i++) {
        u32 idx = (m->head + METER_SAMPLES - m->count + i) % METER_SAMPLES;
        f32 ms = m->work_ms[idx];
        f32 frac = CLAMP(ms / (budget_ms * 2), 0.06f, 1.0f);
        Color c = ms <= budget_ms * 0.5f ? g_theme.good
                  : ms <= budget_ms      ? g_theme.warn
                                         : g_theme.bad;
        f32 bh = MAX(1, roundf(graph_h * frac));
        gfx_rect(
            r, (RectF){graph_x + (f32)(METER_SAMPLES - m->count + i) * bar_w, base - bh, bar_w, bh},
            c);
    }
    gfx_rect(r, (RectF){graph_x, base - roundf(graph_h * 0.5f), graph_w, MAX(1, roundf(scale))},
             g_theme.panel_border);
}
