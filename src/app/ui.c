// Theme, text drawing and the frame-time meter.
#include "app/app.h"

#include "platform/os.h"

#include <math.h>
#include <stdio.h>

Theme g_theme;
ThemeSpec g_theme_spec;
Look g_look = {.cursor_blink = true,
               .cursor_width = 1.5f,
               .line_numbers = true,
               .current_line_highlight = LINE_HIGHLIGHT_ALL,
               .row_padding = 4};

static Color color_from_rgba(u32 v) {
    return (Color){(f32)(v >> 24) / 255.0f, (f32)((v >> 16) & 0xFF) / 255.0f,
                   (f32)((v >> 8) & 0xFF) / 255.0f, (f32)(v & 0xFF) / 255.0f};
}

void theme_apply(const ThemeSpec *spec) {
    Color *colors = (Color *)&g_theme;
    for (u32 i = 0; i < THEME_COLOR_COUNT; i++) colors[i] = color_from_rgba(spec->colors[i]);
    if (spec != &g_theme_spec) g_theme_spec = *spec;
}

// The theme's slot of a syntax style.
static const Color *syntax_slot(u8 style) {
    switch (style) {
    case SYN_keyword:
        return &g_theme.syn_keyword;
    case SYN_string:
        return &g_theme.syn_string;
    case SYN_comment:
        return &g_theme.syn_comment;
    case SYN_number:
        return &g_theme.syn_number;
    case SYN_function:
        return &g_theme.syn_function;
    case SYN_type:
        return &g_theme.syn_type;
    case SYN_constant:
        return &g_theme.syn_constant;
    case SYN_property:
        return &g_theme.syn_property;
    case SYN_operator:
        return &g_theme.syn_operator;
    case SYN_punctuation:
        return &g_theme.syn_punctuation;
    case SYN_escape:
        return &g_theme.syn_escape;
    case SYN_label:
        return &g_theme.syn_label;
    case SYN_tag:
        return &g_theme.syn_tag;
    case SYN_attribute:
        return &g_theme.syn_attribute;
    case SYN_title:
        return &g_theme.syn_title;
    case SYN_emphasis:
        return &g_theme.syn_emphasis;
    case SYN_strong:
        return &g_theme.syn_strong;
    case SYN_link:
        return &g_theme.syn_link;
    case SYN_literal:
        return &g_theme.syn_literal;
    case SYN_inserted:
        return &g_theme.git_added;
    case SYN_deleted:
        return &g_theme.git_deleted;
    default:
        return &g_theme.text;
    }
}

Color theme_syntax(u8 style) {
    return *syntax_slot(style);
}

f32 text_width(FontSet *fonts, Str text) {
    return text.len ? fontset_shape(fonts, text)->width : 0;
}

Str text_fit(Arena *arena, FontSet *fonts, Str text, f32 room) {
    if (text_width(fonts, text) <= room) return text;
    Str dots = S("\xe2\x80\xa6");
    room -= text_width(fonts, dots);
    if (room <= 0) return S("");
    // The longest prefix that fits, found by halving, then moved back to a character's start
    // (the whole text does not fit, so the prefix is shorter than it).
    usize lo = 0, hi = text.len;
    while (lo < hi) {
        usize mid = lo + (hi - lo + 1) / 2;
        if (text_width(fonts, str_sub(text, 0, mid)) <= room)
            lo = mid;
        else
            hi = mid - 1;
    }
    while (lo > 0 && (text.ptr[lo] & 0xc0) == 0x80) lo--;
    // No space before the ellipsis: "a long path …" reads as two words.
    while (lo > 0 && text.ptr[lo - 1] == ' ') lo--;
    return str_concat(arena, str_sub(text, 0, lo), dots);
}

f32 digit_width(FontSet *fonts) {
    return text_width(fonts, S("0"));
}

void draw_cross(Renderer *r, f32 cx, f32 cy, f32 half, f32 thick, Color color) {
    cx = roundf(cx), cy = roundf(cy), half = roundf(half);
    thick = MAX(1, roundf(thick));
    f32 off = floorf(thick * 0.5f);
    for (f32 o = -half; o <= half; o += 1) {
        gfx_rect(r, (RectF){cx + o - off, cy + o - off, thick, thick}, color);
        gfx_rect(r, (RectF){cx + o - off, cy - o - off, thick, thick}, color);
    }
}

f32 draw_text(Renderer *r, FontSet *fonts, Str text, f32 x, f32 baseline, Color color,
              f32 clip_left, f32 clip_right) {
    return draw_text_styled(r, fonts, text, x, baseline, color, clip_left, clip_right,
                            FONT_REGULAR);
}

u32 theme_font_style(u8 style) {
    // A style the theme gives this color wins.
    u32 slot = (u32)(syntax_slot(style) - (const Color *)&g_theme);
    u8 own = slot < THEME_COLOR_COUNT ? g_theme_spec.styles[slot] : 0;
    if (own & THEME_STYLE_SET)
        return ((own & THEME_STYLE_BOLD) ? FONT_BOLD : 0) |
               ((own & THEME_STYLE_ITALIC) ? FONT_ITALIC : 0);
    switch (style) {
    case SYN_emphasis:
        return FONT_ITALIC;
    case SYN_strong:
    case SYN_title:
        return FONT_BOLD;
    default:
        return FONT_REGULAR;
    }
}

f32 draw_text_styled(Renderer *r, FontSet *fonts, Str text, f32 x, f32 baseline, Color color,
                     f32 clip_left, f32 clip_right, u32 font_style) {
    if (text.len == 0) return x;
    const ShapedLine *line = fontset_shape_styled(fonts, text, font_style);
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
    m->period_frames++;
    m->period_work_ms += work_ms;
    m->period_max_ms = MAX(m->period_max_ms, work_ms);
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

bool usage_sample(UsageMeter *u, FrameMeter *frames, u64 now_ns) {
    if (u->last_ns && now_ns - u->last_ns < (u64)(USAGE_PERIOD_S * 1e9)) return false;
    OsUsage now;
    if (!os_process_usage(&now)) return false;
    if (u->last_ns) {
        f64 wall = (f64)(now_ns - u->last_ns);
        f64 cpu = now.cpu_ns > u->last_cpu_ns ? (f64)(now.cpu_ns - u->last_cpu_ns) : 0;
        u->cpu[u->head] = (f32)(cpu / wall * 100.0);
        u->memory[u->head] = (f32)((f64)now.memory / (1024.0 * 1024.0));
        u32 n = frames->period_frames;
        u->fps[u->head] = (f32)((f64)n / (wall / 1e9));
        u->frame_ms[u->head] = n ? frames->period_work_ms / (f32)n : 0;
        u->frame_max_ms[u->head] = frames->period_max_ms;
        u->head = (u->head + 1) % USAGE_HISTORY;
        if (u->count < USAGE_HISTORY) u->count++;
    }
    frames->period_frames = 0;
    frames->period_work_ms = frames->period_max_ms = 0;
    u->last_ns = now_ns;
    u->last_cpu_ns = now.cpu_ns;
    u->last_memory = now.memory;
    return true;
}

void usage_parts_reset(UsageMeter *u) {
    u->parts_head = u->parts_count = u->share_count = u->memory_count = 0;
    u->wye_percent = u->processes_percent = 0;
    u->memory_programs = 0;
}

void usage_sample_parts(UsageMeter *u, ThreadPool *pool, u64 now_ns) {
    CpuSample *s = &u->parts[u->parts_head];
    *s = (CpuSample){.at_ns = now_ns};
    // Wye's main thread: drawing, and everything else it does (input, messages, the agent).
    u64 main_ns = os_thread_cpu_ns(), draw_ns = MIN(u->draw_cpu_ns, main_ns);
    cpu_sample_add(s, CPU_WYE, "Drawing", draw_ns);
    cpu_sample_add(s, CPU_WYE, "Main thread", main_ns - draw_ns);
    // The thread pool's jobs, by what they are for.
    PoolCpu jobs[POOL_CPU_NAMES];
    u32 n = pool ? pool_cpu(pool, jobs, ARRAY_LEN(jobs)) : 0;
    u64 pool_ns = 0;
    for (u32 i = 0; i < n; i++) {
        cpu_sample_add(s, CPU_WYE, jobs[i].name, jobs[i].cpu_ns);
        pool_ns += jobs[i].cpu_ns;
    }
    // The rest of the process's time: threads of its own that are not the pool's (watching
    // files, the network, servers' pipes, the database).
    u64 known = main_ns + pool_ns;
    cpu_sample_add(s, CPU_WYE, "Other threads",
                   u->last_cpu_ns > known ? u->last_cpu_ns - known : 0);
    // The programs it started, each with what they started in turn.
    OsChildUsage *kids = u->children;
    u32 k = u->child_count = os_children_usage(kids, ARRAY_LEN(u->children));
    for (u32 i = 0; i < k; i++)
        cpu_sample_add_process(s, kids[i].pid, kids[i].name, kids[i].cpu_ns);
    // The shares since the oldest sample kept.
    u32 ring = ARRAY_LEN(u->parts);
    if (u->parts_count < ring) u->parts_count++;
    const CpuSample *oldest = &u->parts[(u->parts_head + ring - (u->parts_count - 1)) % ring];
    u->parts_head = (u->parts_head + 1) % ring;
    u->share_count = u->parts_count > 1 ? cpu_shares(oldest, s, u->shares, CPU_PARTS_MAX) : 0;
    u->wye_percent = u->processes_percent = 0;
    for (u32 i = 0; i < u->share_count; i++)
        *(u->shares[i].group == CPU_PROCESS ? &u->processes_percent : &u->wye_percent) +=
            u->shares[i].percent;
}

f32 usage_at(const UsageMeter *u, const f32 *series, u32 n, u32 i) {
    return series[(u->head + USAGE_HISTORY - n + i) % USAGE_HISTORY];
}

// The last USAGE_SAMPLES samples, one bar each, oldest on the left, scaled to `full`.
static void sparkline(Renderer *r, const UsageMeter *u, const f32 *values, f32 full, f32 x,
                      f32 base, f32 h, f32 bar_w, Color c) {
    u32 n = MIN(u->count, USAGE_SAMPLES);
    for (u32 i = 0; i < n; i++) {
        f32 v = usage_at(u, values, n, i);
        f32 bh = MAX(1, roundf(h * CLAMP(v / full, 0.04f, 1.0f)));
        gfx_rect(r, (RectF){x + (f32)(USAGE_SAMPLES - n + i) * bar_w, base - bh, bar_w, bh}, c);
    }
}

f32 usage_draw(const UsageMeter *u, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale) {
    FontMetrics fm = fontset_metrics(fonts);
    f32 pad = roundf(6 * scale);
    f32 bar_w = MAX(1, roundf(scale * 0.75f));
    f32 graph_w = bar_w * USAGE_SAMPLES;
    // Before the first sample the box is there already, with its names alone: the bar does
    // not move when the first reading comes.
    f32 cpu = u->count ? usage_at(u, u->cpu, 1, 0) : 0;
    f32 mem = u->count ? usage_at(u, u->memory, 1, 0) : 0;
    char cpu_label[32], mem_label[32];
    int nc = !u->count ? snprintf(cpu_label, sizeof cpu_label, "CPU")
                       : snprintf(cpu_label, sizeof cpu_label, "CPU %.0f%%", (double)cpu);
    int nm = !u->count ? snprintf(mem_label, sizeof mem_label, "RAM")
             : mem >= 1024
                 ? snprintf(mem_label, sizeof mem_label, "RAM %.2f GB", (double)mem / 1024)
                 : snprintf(mem_label, sizeof mem_label, "RAM %.0f MB", (double)mem);
    Str cs = {cpu_label, (usize)nc}, ms = {mem_label, (usize)nm};
    // As wide as the widest values in their usual range, so the box and the items left of it
    // stay still while the numbers change: a proportional font draws "1" narrower than "8".
    f32 cw =
        ceilf(MAX(fontset_shape(fonts, cs)->width, fontset_shape(fonts, S("CPU 888%"))->width));
    f32 mw = ceilf(
        MAX(fontset_shape(fonts, ms)->width, MAX(fontset_shape(fonts, S("RAM 888 MB"))->width,
                                                 fontset_shape(fonts, S("RAM 88.88 GB"))->width)));
    f32 w = cw + mw + 2 * graph_w + 6 * pad;
    f32 h = fm.line_height + pad;
    f32 x = right - w, y = top;
    f32 baseline = y + pad * 0.5f + fm.baseline, base = y + h - pad, gh = h - 2 * pad;
    // CPU on a scale of one core, or of the highest sample when more were busy.
    f32 cpu_full = 100, mem_full = 1;
    for (u32 i = 0, n = MIN(u->count, USAGE_SAMPLES); i < n; i++) {
        cpu_full = MAX(cpu_full, usage_at(u, u->cpu, n, i));
        mem_full = MAX(mem_full, usage_at(u, u->memory, n, i));
    }
    f32 cx = x + pad;
    draw_text(r, fonts, cs, cx, baseline, cpu >= 90 ? g_theme.warn : g_theme.text, x, x + w);
    cx += cw + pad;
    sparkline(r, u, u->cpu, cpu_full, cx, base, gh, bar_w, g_theme.accent);
    cx += graph_w + 2 * pad;
    draw_text(r, fonts, ms, cx, baseline, g_theme.text, x, x + w);
    cx += mw + pad;
    // Memory relative to the most it reached, so growth shows.
    sparkline(r, u, u->memory, mem_full, cx, base, gh, bar_w, color_alpha(g_theme.good, 0.9f));
    return x;
}

f32 meter_draw(const FrameMeter *m, Renderer *r, FontSet *fonts, f32 right, f32 top, f32 scale,
               f32 budget_ms) {
    FontMetrics fm = fontset_metrics(fonts);
    f32 pad = roundf(6 * scale);
    f32 bar_w = MAX(1, roundf(scale * 0.5f));
    f32 graph_w = bar_w * METER_SAMPLES;
    char label[64];
    int n = snprintf(label, sizeof label, "%.2f ms %3.0f fps", (double)m->shown_work_ms,
                     (double)m->shown_fps);
    // As wide as the widest usual reading, so the box does not move as the numbers change.
    f32 label_w = ceilf(MAX(fontset_shape(fonts, (Str){label, (usize)n})->width,
                            fontset_shape(fonts, S("88.88 ms 888 fps"))->width));
    f32 w = graph_w + label_w + 3 * pad;
    f32 h = fm.line_height + pad;
    f32 x = right - w, y = top;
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
    return x;
}
