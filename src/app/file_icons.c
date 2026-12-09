// The icon of a file or folder, chosen by name. Each kind has a color of its
// own, and so have the folders with a known role (src, tests, docs...);
// "file_icon_colors": false draws them all like the text beside them.
// Language logos come from Simple Icons, the rest are Wye's.
#include "app/app.h"

#include "base/svg.h"

#include <math.h>
#include <stdlib.h>

// CMake embeds every icon, and lists them as X(name).
#include "file_icons.h"

enum {
#define X(name) ICON_##name,
    FILE_ICONS(X)
#undef X
        ICON_COUNT
};
#define X(name) extern const char k_icon_##name[];
FILE_ICONS(X)
#undef X
static const char *const k_svg[ICON_COUNT] = {
#define X(name) k_icon_##name,
    FILE_ICONS(X)
#undef X
};

typedef struct Rule {
    u8 icon;
    const char *words; // extensions, or whole names
} Rule;

// Names win over extensions. Compared without regard to case.
static const Rule k_names[] = {
    {ICON_docker, "dockerfile containerfile docker-compose.yml docker-compose.yaml compose.yml "
                  "compose.yaml .dockerignore"},
    {ICON_git, ".gitignore .gitattributes .gitmodules .gitkeep .mailmap"},
    {ICON_cmake, "cmakelists.txt cmakepresets.json"},
    {ICON_build, "makefile gnumakefile justfile rakefile meson.build build.ninja build.bazel"},
    {ICON_lock, "cargo.lock mix.lock yarn.lock gemfile.lock poetry.lock composer.lock flake.lock "
                "package-lock.json pnpm-lock.yaml rebar.lock go.sum uv.lock bun.lock"},
    {ICON_npm, "package.json .npmrc .npmignore"},
    {ICON_typescript, "tsconfig.json"},
    {ICON_eslint, ".eslintrc .eslintrc.json .eslintrc.js eslint.config.js eslint.config.mjs "
                  "eslint.config.ts .eslintignore"},
    {ICON_prettier, ".prettierrc .prettierrc.json .prettierignore prettier.config.js"},
    {ICON_vite, "vite.config.js vite.config.ts"},
    {ICON_deno, "deno.json deno.jsonc"},
    {ICON_bun, "bun.lockb bunfig.toml"},
    {ICON_go, "go.mod go.work"},
    {ICON_ruby, "gemfile guardfile vagrantfile podfile brewfile .irbrc .pryrc"},
    {ICON_erlang, "rebar.config"},
    {ICON_lean, "lean-toolchain"},
    {ICON_ocaml, "dune dune-project"},
    {ICON_haskell, "cabal.project stack.yaml"},
    {ICON_terminal, ".bashrc .zshrc .profile .bash_profile .zprofile .zshenv"},
    {ICON_settings, ".editorconfig .clang-format .clang-tidy .clangd .env .tool-versions "
                    ".formatter.exs .credo.exs .python-version .nvmrc .node-version"},
    {ICON_text, "license licence copying readme changelog authors notice"},
};

static const Rule k_extensions[] = {
    {ICON_c, "c h"},
    {ICON_cplusplus, "cc cpp cxx hpp hh hxx ino"},
    {ICON_rust, "rs"},
    {ICON_javascript, "js mjs cjs"},
    {ICON_typescript, "ts mts cts"},
    {ICON_react, "jsx tsx"},
    {ICON_python, "py pyi pyw"},
    {ICON_jupyter, "ipynb"},
    {ICON_elixir, "ex exs eex heex leex"},
    {ICON_erlang, "erl hrl escript"},
    {ICON_gleam, "gleam"},
    {ICON_terminal, "sh bash zsh fish ps1 bat cmd"},
    {ICON_json, "json jsonc json5 jsonl"},
    {ICON_yaml, "yml yaml"},
    {ICON_toml, "toml"},
    {ICON_markdown, "md markdown mdx"},
    {ICON_html5, "html htm xhtml"},
    {ICON_css, "css"},
    {ICON_sass, "scss sass less"},
    {ICON_vuedotjs, "vue"},
    {ICON_svelte, "svelte"},
    {ICON_astro, "astro"},
    {ICON_coffeescript, "coffee"},
    {ICON_go, "go"},
    {ICON_ruby, "rb erb gemspec rake ru podspec"},
    {ICON_php, "php"},
    {ICON_swift, "swift"},
    {ICON_kotlin, "kt kts"},
    {ICON_openjdk, "java jar class"},
    {ICON_gradle, "gradle"},
    {ICON_scala, "scala sbt"},
    {ICON_clojure, "clj cljs cljc cljd edn bb"},
    {ICON_dart, "dart"},
    {ICON_lua, "lua luau rockspec"},
    {ICON_zig, "zig zon"},
    {ICON_nim, "nim"},
    {ICON_haskell, "hs lhs hsc cabal"},
    {ICON_ocaml, "ml mli opam"},
    {ICON_fsharp, "fs fsx fsi"},
    {ICON_dotnet, "cs csproj sln fsproj vb"},
    {ICON_elm, "elm"},
    {ICON_r, "r rmd"},
    {ICON_julia, "jl"},
    {ICON_perl, "pl pm"},
    {ICON_nixos, "nix"},
    {ICON_terraform, "tf tfvars hcl"},
    {ICON_graphql, "graphql gql"},
    {ICON_webassembly, "wasm wat"},
    {ICON_latex, "tex bib sty cls ltx dtx"},
    {ICON_cmake, "cmake"},
    {ICON_build, "mk ninja"},
    {ICON_settings, "ini cfg conf config env properties plist editorconfig"},
    {ICON_lock, "lock pem key crt cer p12 gpg asc"},
    {ICON_image, "png jpg jpeg gif webp bmp tif tiff ico icns heic avif svg psd"},
    {ICON_audio, "mp3 wav flac ogg m4a aac opus"},
    {ICON_video, "mp4 mov mkv webm avi m4v"},
    {ICON_font, "ttf otf ttc woff woff2"},
    {ICON_archive, "zip tar gz tgz bz2 xz zst 7z rar dmg iso"},
    {ICON_database, "sql psql pgsql db sqlite sqlite3"},
    {ICON_table, "csv tsv xls xlsx parquet"},
    {ICON_lean, "lean"},
    {ICON_docker, "dockerfile"},
    {ICON_code, "roc xml scm m mm s asm proto vim el lisp v vhd glsl frag vert wgsl"},
    {ICON_text, "txt log rst adoc org pdf doc docx rtf"},
};

// Colors chosen to read on a dark background; a light theme darkens them.
static const u32 k_icon_colors[ICON_COUNT] = {
    [ICON_c] = 0x5c9df5,          [ICON_cplusplus] = 0x5c9df5,    [ICON_rust] = 0xe0875a,
    [ICON_javascript] = 0xe6c34a, [ICON_typescript] = 0x4f9be8,   [ICON_react] = 0x5ccfe6,
    [ICON_python] = 0x5aa7d8,     [ICON_jupyter] = 0xe6915a,      [ICON_elixir] = 0xa780d6,
    [ICON_erlang] = 0xd9607a,     [ICON_gleam] = 0xf0a6e0,        [ICON_terminal] = 0x8bc34a,
    [ICON_json] = 0xe0b050,       [ICON_yaml] = 0xd97575,         [ICON_toml] = 0xb5895a,
    [ICON_markdown] = 0x5fa8e8,   [ICON_html5] = 0xe5714e,        [ICON_css] = 0x6f8fe8,
    [ICON_sass] = 0xd977a6,       [ICON_vuedotjs] = 0x5cc49a,     [ICON_svelte] = 0xf0683c,
    [ICON_astro] = 0xd98ae0,      [ICON_coffeescript] = 0xb08968, [ICON_go] = 0x5ac8d8,
    [ICON_ruby] = 0xdb5a5a,       [ICON_php] = 0x8a93d6,          [ICON_swift] = 0xf08a4b,
    [ICON_kotlin] = 0xa78bfa,     [ICON_openjdk] = 0xe0875a,      [ICON_gradle] = 0x5cb8a7,
    [ICON_scala] = 0xdb5a5a,      [ICON_clojure] = 0x7fb85a,      [ICON_dart] = 0x5ab8e6,
    [ICON_lua] = 0x6f8fe8,        [ICON_zig] = 0xf0a640,          [ICON_nim] = 0xe6d05a,
    [ICON_haskell] = 0xa78bca,    [ICON_ocaml] = 0xe89a4b,        [ICON_fsharp] = 0x5ab0d8,
    [ICON_dotnet] = 0x9a7fe0,     [ICON_elm] = 0x5ac0d8,          [ICON_r] = 0x5a8fd8,
    [ICON_julia] = 0xb07fd6,      [ICON_perl] = 0x7f9fc8,         [ICON_nixos] = 0x7fb0e6,
    [ICON_terraform] = 0x9a7fe0,  [ICON_graphql] = 0xe05aa6,      [ICON_webassembly] = 0x8a7ff0,
    [ICON_latex] = 0x5fb8a0,      [ICON_cmake] = 0x6fb86f,        [ICON_build] = 0xe07a5a,
    [ICON_settings] = 0x6fa8dc,   [ICON_lock] = 0xd8b45a,         [ICON_image] = 0x5fbf9f,
    [ICON_audio] = 0xd98ae0,      [ICON_video] = 0xe0875a,        [ICON_font] = 0xd97575,
    [ICON_archive] = 0xc9a15a,    [ICON_database] = 0xe0a8d0,     [ICON_table] = 0x6fbf7f,
    [ICON_lean] = 0x7fa8e0,       [ICON_docker] = 0x4fa8e8,       [ICON_git] = 0xe5704b,
    [ICON_npm] = 0xd95a5a,        [ICON_eslint] = 0x8a7ff0,       [ICON_prettier] = 0x5fc0b0,
    [ICON_vite] = 0xb48af0,       [ICON_deno] = 0x7fc8a0,         [ICON_bun] = 0xe6c8a0,
    [ICON_code] = 0x8fb0c8,       [ICON_text] = 0x8fa8c8,         [ICON_file] = 0x8f9bab,
    [ICON_folder] = 0x8fa3b8,     [ICON_folder_open] = 0x8fa3b8,
};

// Folders known by their name, compared like file names.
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
    {0xe0a458, "config configs .wye .vscode .zed .claude .idea"},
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

static u8 icon_for(Str name) {
    for (usize i = 0; i < ARRAY_LEN(k_names); i++)
        if (has_word(k_names[i].words, name)) return k_names[i].icon;
    usize dot = STR_NPOS;
    for (usize i = 0; i < name.len; i++)
        if (name.ptr[i] == '.') dot = i;
    Str ext = dot == STR_NPOS ? S("") : str_sub(name, dot + 1, name.len);
    for (usize i = 0; ext.len && i < ARRAY_LEN(k_extensions); i++)
        if (has_word(k_extensions[i].words, ext)) return k_extensions[i].icon;
    // "README.it", "LICENSE-MIT", "Dockerfile.dev": what comes before counts.
    usize stem = 0;
    while (stem < name.len && name.ptr[stem] != '.' && name.ptr[stem] != '-') stem++;
    for (usize i = 0; stem && stem < name.len && i < ARRAY_LEN(k_names); i++)
        if (has_word(k_names[i].words, str_sub(name, 0, stem))) return k_names[i].icon;
    return name.len && name.ptr[0] == '.' ? ICON_settings : ICON_file;
}

f32 file_icon_width(const App *app) {
    return app->settings.file_icons ? roundf(app->settings.font_size * app->scale * 1.6f) : 0;
}

static void draw_icon(App *app, u8 icon, f32 x, f32 y, f32 h, Color color) {
    static AtlasGlyph glyphs[ICON_COUNT];
    static u32 generation;
    static int size;
    int want = (int)roundf(app->settings.font_size * app->scale * 1.12f);
    if (want != size || generation != fontset_atlas_generation(app->fonts)) {
        memset(glyphs, 0, sizeof glyphs);
        size = want;
        generation = fontset_atlas_generation(app->fonts);
    }
    AtlasGlyph *g = &glyphs[icon];
    if (!g->w) {
        usize n = (usize)size * (usize)size;
        u8 *alpha = malloc(n), *rgba = malloc(n * 4);
        ASSERT(alpha && rgba);
        svg_render(str_from_cstr(k_svg[icon]), size, alpha);
        for (usize i = 0; i < n; i++) memset(rgba + i * 4, alpha[i], 4);
        *g = fontset_add_image(app->fonts, rgba, size, size);
        free(alpha);
        free(rgba);
    }
    if (g->w)
        gfx_glyph(app->renderer, roundf(x), roundf(y + (h - (f32)size) * 0.5f), g->w, g->h, g->x,
                  g->y, color, false);
}

void preview_icon_draw(App *app, bool editing, RectF box, Color color) {
    f32 size = roundf(app->settings.font_size * app->scale * 1.12f);
    draw_icon(app, editing ? ICON_eye : ICON_pencil, box.x + (box.w - size) * 0.5f, box.y, box.h,
              color);
}

static bool same_color(Color a, Color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// The icon's own color. `asked` is the color the caller would have used: it
// still says how much the row stands out, and a warning stays a warning.
static const char *const k_icon_names[ICON_COUNT] = {
#define X(name) #name,
    FILE_ICONS(X)
#undef X
};

// A color the theme gives an icon: by the folder's own name, else by kind
// ("folder" for every folder).
static bool theme_icon(Str name, u8 icon, bool is_dir, u32 *out) {
    const ThemeSpec *t = &g_theme_spec;
    for (int pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < t->icon_count; i++) {
            Str key = str_from_cstr(t->icons[i].name);
            bool hit = pass == 0 ? is_dir && str_eq(key, name)
                                 : str_eq(key, str_from_cstr(k_icon_names[icon])) ||
                                       (is_dir && str_eq(key, S("folder")));
            if (hit) {
                *out = t->icons[i].color;
                return true;
            }
        }
    return false;
}

static Color icon_color(App *app, u8 icon, Str name, bool is_dir, Color asked) {
    if (!app->settings.file_icon_colors || same_color(asked, g_theme.warn)) return asked;
    u32 own;
    if (theme_icon(name, icon, is_dir, &own)) {
        Color c = color_alpha(color_rgb(own >> 8), (f32)(own & 0xFF) / 255.0f);
        if (same_color(asked, g_theme.dim)) c.a *= 0.6f;
        return c;
    }
    u32 hex = k_icon_colors[icon] ? k_icon_colors[icon] : k_icon_colors[ICON_file];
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

f32 file_icon_draw(App *app, Str path, bool is_dir, bool open, f32 x, f32 y, f32 h, Color color) {
    if (!app->settings.file_icons) return 0;
    for (usize i = path.len; i-- > 0;) {
        if (path.ptr[i] != '/') continue;
        path = str_sub(path, i + 1, path.len);
        break;
    }
    u8 icon = is_dir ? (open ? ICON_folder_open : ICON_folder) : icon_for(path);
    draw_icon(app, icon, x, y, h, icon_color(app, icon, path, is_dir, color));
    return file_icon_width(app);
}

static const u8 k_ui_icons[] = {ICON_ui_sidebar, ICON_ui_tree, ICON_ui_branch, ICON_ui_search,
                                ICON_ui_bolt, ICON_ui_error, ICON_ui_warning, ICON_ui_check,
                                ICON_terminal, ICON_ui_bug, ICON_ui_people, ICON_ui_spark,
                                ICON_ui_puzzle, ICON_ui_database,
                                // The container graph's, in the order of UiIcon.
                                ICON_container, ICON_database, ICON_cache, ICON_broker, ICON_proxy,
                                ICON_worker, ICON_key, ICON_server, ICON_lock, ICON_fit};

void ui_icon_draw(App *app, UiIcon icon, RectF box, Color color) {
    f32 size = roundf(app->settings.font_size * app->scale * 1.12f);
    draw_icon(app, k_ui_icons[icon], box.x + (box.w - size) * 0.5f, box.y, box.h, color);
}

#define ICON_SLOTS 4

void ui_icon_draw_px(App *app, UiIcon icon, f32 x, f32 y, f32 size, Color color) {
    // A few sizes per icon, the oldest replaced: a zoom in progress asks for many sizes, and
    // each would otherwise stay in the atlas.
    static struct {
        AtlasGlyph glyph;
        int size;
    } slots[ARRAY_LEN(k_ui_icons)][ICON_SLOTS];
    static u8 next[ARRAY_LEN(k_ui_icons)];
    static u32 generation;
    if ((u32)icon >= ARRAY_LEN(k_ui_icons)) return;
    int want = (int)CLAMP(roundf(size), 4, 256);
    if (generation != fontset_atlas_generation(app->fonts)) {
        memset(slots, 0, sizeof slots);
        generation = fontset_atlas_generation(app->fonts);
    }
    AtlasGlyph *g = NULL;
    for (u32 i = 0; i < ICON_SLOTS && !g; i++)
        if (slots[icon][i].size == want && slots[icon][i].glyph.w) g = &slots[icon][i].glyph;
    if (!g) {
        u32 at = next[icon]++ % ICON_SLOTS;
        usize n = (usize)want * (usize)want;
        u8 *alpha = malloc(n), *rgba = malloc(n * 4);
        ASSERT(alpha && rgba);
        svg_render(str_from_cstr(k_svg[k_ui_icons[icon]]), want, alpha);
        for (usize i = 0; i < n; i++) memset(rgba + i * 4, alpha[i], 4);
        slots[icon][at].glyph = fontset_add_image(app->fonts, rgba, want, want);
        slots[icon][at].size = want;
        free(alpha);
        free(rgba);
        g = &slots[icon][at].glyph;
    }
    if (g->w) gfx_glyph(app->renderer, roundf(x), roundf(y), g->w, g->h, g->x, g->y, color, false);
}
