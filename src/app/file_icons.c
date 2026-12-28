// The icons of files and folders, and the interface's own. Which icon a name
// gets, and an icon theme's drawings, are workspace/icon_theme's; here they are
// drawn. Each kind has a color of its own, and so have the folders with a known
// role (src, tests, docs...); "file_icon_colors": false draws them all like the
// text beside them. Wye's drawings are icons/*.svg, embedded at build time.
#include "app/app.h"

#include "base/svg.h"

#include <math.h>
#include <stdlib.h>

// CMake embeds every icon, and lists them as X(name).
#include "file_icons.h"

#define X(name) extern const char k_icon_##name[];
FILE_ICONS(X)
#undef X
static const struct {
    const char *kind;
    const char *svg;
} k_builtin[] = {
#define X(name) {#name, k_icon_##name},
    FILE_ICONS(X)
#undef X
};

// Wye's drawing of a kind, or NULL.
static const char *builtin_svg(Str kind) {
    for (usize i = 0; i < ARRAY_LEN(k_builtin); i++)
        if (str_eq(kind, str_from_cstr(k_builtin[i].kind))) return k_builtin[i].svg;
    return NULL;
}

// The drawing of a kind: the icon theme's, else Wye's, else a plain file.
static Str kind_svg(const App *app, Str kind) {
    Str svg = icon_theme_svg(app->icon_theme, kind);
    if (svg.len) return svg;
    const char *own = builtin_svg(kind);
    return str_from_cstr(own ? own : builtin_svg(S("file")));
}

// Colors chosen to read on a dark background; a light theme darkens them.
static const struct {
    const char *kind;
    u32 color;
} k_kind_colors[] = {
    {"c", 0x5c9df5},          {"cplusplus", 0x5c9df5},    {"rust", 0xe0875a},
    {"javascript", 0xe6c34a}, {"typescript", 0x4f9be8},   {"react", 0x5ccfe6},
    {"python", 0x5aa7d8},     {"jupyter", 0xe6915a},      {"elixir", 0xa780d6},
    {"erlang", 0xd9607a},     {"gleam", 0xf0a6e0},        {"terminal", 0x8bc34a},
    {"json", 0xe0b050},       {"yaml", 0xd97575},         {"toml", 0xb5895a},
    {"markdown", 0x5fa8e8},   {"html5", 0xe5714e},        {"css", 0x6f8fe8},
    {"sass", 0xd977a6},       {"vuedotjs", 0x5cc49a},     {"svelte", 0xf0683c},
    {"astro", 0xd98ae0},      {"coffeescript", 0xb08968}, {"go", 0x5ac8d8},
    {"ruby", 0xdb5a5a},       {"php", 0x8a93d6},          {"swift", 0xf08a4b},
    {"kotlin", 0xa78bfa},     {"openjdk", 0xe0875a},      {"gradle", 0x5cb8a7},
    {"scala", 0xdb5a5a},      {"clojure", 0x7fb85a},      {"dart", 0x5ab8e6},
    {"lua", 0x6f8fe8},        {"zig", 0xf0a640},          {"nim", 0xe6d05a},
    {"haskell", 0xa78bca},    {"ocaml", 0xe89a4b},        {"fsharp", 0x5ab0d8},
    {"dotnet", 0x9a7fe0},     {"elm", 0x5ac0d8},          {"r", 0x5a8fd8},
    {"julia", 0xb07fd6},      {"perl", 0x7f9fc8},         {"nixos", 0x7fb0e6},
    {"terraform", 0x9a7fe0},  {"graphql", 0xe05aa6},      {"webassembly", 0x8a7ff0},
    {"latex", 0x5fb8a0},      {"cmake", 0x6fb86f},        {"build", 0xe07a5a},
    {"settings", 0x6fa8dc},   {"lock", 0xd8b45a},         {"image", 0x5fbf9f},
    {"audio", 0xd98ae0},      {"video", 0xe0875a},        {"font", 0xd97575},
    {"archive", 0xc9a15a},    {"database", 0xe0a8d0},     {"table", 0x6fbf7f},
    {"lean", 0x7fa8e0},       {"docker", 0x4fa8e8},       {"git", 0xe5704b},
    {"npm", 0xd95a5a},        {"eslint", 0x8a7ff0},       {"prettier", 0x5fc0b0},
    {"vite", 0xb48af0},       {"deno", 0x7fc8a0},         {"bun", 0xe6c8a0},
    {"code", 0x8fb0c8},       {"text", 0x8fa8c8},         {"file", 0x8f9bab},
    {"folder", 0x8fa3b8},     {"folder_open", 0x8fa3b8},  {"racket", 0xd9607a},
};

// Folders known by their name, ignoring case.
static const struct {
    u32 color;
    const char *words;
} k_folders[] = {
    {0x7ec27e, "src source sources lib app"},
    {0x4fc1b0, "test tests spec specs __tests__ fuzz bench benches"},
    {0x5b9bf0, "doc docs documentation"},
    {0xe5704b, ".git"},
    {0xb8c0cc, ".github .gitlab .circleci"},
    {0xd9737d, "build dist out target node_modules _build deps .cache .venv venv __pycache__"},
    {0x5fbf9f, "icons images img assets media static public"},
    {0x5aa9e6, "tools scripts bin cmake"},
    {0xc792ea, "packaging packages pkg"},
    {0xd8b45a, "third_party vendor external"},
    {0xe0a458, "config configs .wye .vscode .claude .idea"},
    {0xe6915a, "queries examples extensions"},
};

static bool has_word(const char *words, Str word) {
    for (Str rest = str_from_cstr(words); rest.len;) {
        usize n = MIN(str_find_char(rest, ' '), rest.len);
        usize i = 0;
        while (n == word.len && i < n &&
               (word.ptr[i] >= 'A' && word.ptr[i] <= 'Z' ? word.ptr[i] + 32 : word.ptr[i]) ==
                   rest.ptr[i])
            i++;
        if (n == word.len && i == n) return true;
        rest = str_sub(rest, n + 1, rest.len);
    }
    return false;
}

f32 file_icon_width(const App *app) {
    return app->settings.file_icons ? roundf(app->settings.font_size * app->win->scale * 1.6f) : 0;
}

// Drawings already in the atlas, a few sizes each: a zoom in progress asks for
// many sizes, and each would otherwise stay. A drawing is known by where its
// text is, so the cache is emptied whenever the icon theme is loaded again.
#define CACHE_SLOTS 512
#define SIZES_PER_DRAWING 4

// The drawings made so far, in the atlas of the window's fonts.
typedef struct IconCache {
    struct {
        const char *svg;
        int size;
        u32 used;
        AtlasGlyph glyph;
    } slots[CACHE_SLOTS];
    u32 len, tick, atlas, theme;
} IconCache;

static AtlasGlyph drawing(App *app, Str svg, int size) {
    IconCache *ic = app_font_part(app, FONT_PART_ICONS, sizeof(IconCache), NULL);
    u32 atlas = fontset_atlas_generation(app->win->fonts);
    if (atlas != ic->atlas || app->icon_theme_generation != ic->theme) {
        ic->len = 0;
        ic->atlas = atlas;
        ic->theme = app->icon_theme_generation;
    }
    ic->tick++;
    u32 sizes = 0, oldest = CACHE_SLOTS;
    for (u32 i = 0; i < ic->len; i++) {
        if (ic->slots[i].svg != svg.ptr) continue;
        if (ic->slots[i].size == size) {
            ic->slots[i].used = ic->tick;
            return ic->slots[i].glyph;
        }
        sizes++;
        if (oldest == CACHE_SLOTS || ic->slots[i].used < ic->slots[oldest].used) oldest = i;
    }
    u32 at = sizes >= SIZES_PER_DRAWING ? oldest : ic->len;
    if (at == CACHE_SLOTS) at = ic->len = 0; // full: start again
    if (at == ic->len) ic->len++;
    usize n = (usize)size * (usize)size;
    u8 *alpha = malloc(n), *rgba = malloc(n * 4);
    ASSERT(alpha && rgba);
    svg_render(svg, size, alpha);
    for (usize i = 0; i < n; i++) memset(rgba + i * 4, alpha[i], 4);
    ic->slots[at].svg = svg.ptr;
    ic->slots[at].size = size;
    ic->slots[at].used = ic->tick;
    ic->slots[at].glyph = fontset_add_image(app->win->fonts, rgba, size, size);
    free(alpha);
    free(rgba);
    return ic->slots[at].glyph;
}

static int icon_size(const App *app) {
    return (int)roundf(app->settings.font_size * app->win->scale * 1.12f);
}

// Centred vertically in a row of height h, starting at x.
static void draw_svg(App *app, Str svg, f32 x, f32 y, f32 h, Color color) {
    int size = icon_size(app);
    AtlasGlyph g = drawing(app, svg, size);
    if (g.w)
        gfx_glyph(app->win->renderer, roundf(x), roundf(y + (h - (f32)size) * 0.5f), g.w, g.h, g.x,
                  g.y, color, false);
}

void preview_icon_draw(App *app, bool editing, RectF box, Color color) {
    f32 size = (f32)icon_size(app);
    draw_svg(app, kind_svg(app, editing ? S("eye") : S("pencil")), box.x + (box.w - size) * 0.5f,
             box.y, box.h, color);
}

static bool same_color(Color a, Color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// A color the theme gives an icon: by the folder's own name, else by kind
// ("folder" for every folder).
static bool theme_icon(Str name, Str kind, bool is_dir, u32 *out) {
    const ThemeSpec *t = &g_theme_spec;
    for (int pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < t->icon_count; i++) {
            Str key = str_from_cstr(t->icons[i].name);
            bool hit = pass == 0 ? is_dir && str_eq(key, name)
                                 : str_eq(key, kind) || (is_dir && str_eq(key, S("folder")));
            if (hit) {
                *out = t->icons[i].color;
                return true;
            }
        }
    return false;
}

// The icon's own color. `asked` is the color the caller would have used: it
// still says how much the row stands out, and a warning stays a warning.
static Color icon_color(App *app, Str kind, Str name, bool is_dir, Color asked) {
    if (!app->settings.file_icon_colors || same_color(asked, g_theme.warn)) return asked;
    u32 own;
    if (theme_icon(name, kind, is_dir, &own)) {
        Color c = color_alpha(color_rgb(own >> 8), (f32)(own & 0xFF) / 255.0f);
        if (same_color(asked, g_theme.dim)) c.a *= 0.6f;
        return c;
    }
    u32 hex = 0;
    for (usize i = 0; i < ARRAY_LEN(k_kind_colors) && !hex; i++)
        if (str_eq(kind, str_from_cstr(k_kind_colors[i].kind))) hex = k_kind_colors[i].color;
    if (!hex) hex = 0x8f9bab; // a kind of the icon theme's own: like a file
    for (usize i = 0; is_dir && i < ARRAY_LEN(k_folders); i++)
        if (has_word(k_folders[i].words, name)) hex = k_folders[i].color;
    Color c = color_rgb(hex);
    Color bg = g_theme.sidebar;
    if (bg.r * 0.299f + bg.g * 0.587f + bg.b * 0.114f > 0.5f) {
        // On a light theme the same hues, darker.
        c.r *= 0.72f;
        c.g *= 0.72f;
        c.b *= 0.72f;
    }
    if (same_color(asked, g_theme.dim)) c.a = 0.6f; // a tab in the background
    return c;
}

// The icon of a file or folder, and its color: `path` becomes its last name.
static Str file_icon_svg(App *app, Str *path, bool is_dir, bool open, Color *color) {
    for (usize i = path->len; i-- > 0;) {
        if (path->ptr[i] != '/') continue;
        *path = str_sub(*path, i + 1, path->len);
        break;
    }
    IconPick pick = icon_theme_pick(app->icon_theme, *path, is_dir, open);
    *color = icon_color(app, pick.kind, *path, is_dir, *color);
    return pick.svg.len ? pick.svg : kind_svg(app, pick.kind);
}

f32 file_icon_draw(App *app, Str path, bool is_dir, bool open, f32 x, f32 y, f32 h, Color color) {
    if (!app->settings.file_icons) return 0;
    Str svg = file_icon_svg(app, &path, is_dir, open, &color);
    draw_svg(app, svg, x, y, h, color);
    return file_icon_width(app);
}

void file_icon_draw_px(App *app, Str path, f32 x, f32 y, f32 size, Color color) {
    if (!app->settings.file_icons) return;
    Str svg = file_icon_svg(app, &path, false, false, &color);
    AtlasGlyph g = drawing(app, svg, (int)CLAMP(roundf(size), 4, 256));
    if (g.w) gfx_glyph(app->win->renderer, roundf(x), roundf(y), g.w, g.h, g.x, g.y, color, false);
}

// In the order of UiIcon.
static const char *const k_ui_icons[] = {
    "ui_sidebar", "ui_tree", "ui_branch", "ui_search", "ui_bolt", "ui_error", "ui_warning",
    "ui_check", "terminal", "ui_bug", "ui_people", "ui_spark", "ui_puzzle", "ui_database",
    // The container graph's.
    "container", "database", "cache", "broker", "proxy", "worker", "key", "server", "lock", "fit",
    // The branch picker's.
    "archive",
    // Zen mode's, in the status bar.
    "ui_zen",
    // The on/off controls under the agent's message box.
    "ui_follow", "ui_agents",
    // Screen recording's, in the status bar.
    "ui_record", "ui_pause", "ui_play", "ui_stop",
    // A pinned tab's.
    "ui_pin",
    // Voice input's, in the status bar.
    "ui_mic"};

void ui_icon_draw(App *app, UiIcon icon, RectF box, Color color) {
    if ((u32)icon >= ARRAY_LEN(k_ui_icons)) return;
    f32 size = (f32)icon_size(app);
    draw_svg(app, kind_svg(app, str_from_cstr(k_ui_icons[icon])), box.x + (box.w - size) * 0.5f,
             box.y, box.h, color);
}

void ui_icon_draw_px(App *app, UiIcon icon, f32 x, f32 y, f32 size, Color color) {
    if ((u32)icon >= ARRAY_LEN(k_ui_icons)) return;
    int want = (int)CLAMP(roundf(size), 4, 256);
    AtlasGlyph g = drawing(app, kind_svg(app, str_from_cstr(k_ui_icons[icon])), want);
    if (g.w) gfx_glyph(app->win->renderer, roundf(x), roundf(y), g.w, g.h, g.x, g.y, color, false);
}
