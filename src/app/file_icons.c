// The icon of a file or folder, chosen by name and drawn in one color like the
// text beside it. Language logos come from Simple Icons, the rest are Wye's.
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
    {ICON_latex, "tex bib sty"},
    {ICON_cmake, "cmake"},
    {ICON_build, "mk ninja"},
    {ICON_settings, "ini cfg conf config env properties plist editorconfig"},
    {ICON_lock, "lock pem key crt cer p12 gpg asc"},
    {ICON_image, "png jpg jpeg gif webp bmp tif tiff ico icns heic avif svg psd"},
    {ICON_audio, "mp3 wav flac ogg m4a aac opus"},
    {ICON_video, "mp4 mov mkv webm avi m4v"},
    {ICON_font, "ttf otf ttc woff woff2"},
    {ICON_archive, "zip tar gz tgz bz2 xz zst 7z rar dmg iso"},
    {ICON_database, "sql db sqlite sqlite3"},
    {ICON_table, "csv tsv xls xlsx parquet"},
    {ICON_lean, "lean"},
    {ICON_docker, "dockerfile"},
    {ICON_code, "roc xml scm m mm s asm proto vim el lisp v vhd glsl frag vert wgsl"},
    {ICON_text, "txt log rst adoc org pdf doc docx rtf"},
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

f32 file_icon_draw(App *app, Str path, bool is_dir, bool open, f32 x, f32 y, f32 h, Color color) {
    if (!app->settings.file_icons) return 0;
    for (usize i = path.len; i-- > 0;) {
        if (path.ptr[i] != '/') continue;
        path = str_sub(path, i + 1, path.len);
        break;
    }
    u8 icon = is_dir ? (open ? ICON_folder_open : ICON_folder) : icon_for(path);
    draw_icon(app, icon, x, y, h, color);
    return file_icon_width(app);
}

void ui_icon_draw(App *app, UiIcon icon, RectF box, Color color) {
    static const u8 icons[] = {ICON_ui_sidebar, ICON_ui_tree,  ICON_ui_branch,
                               ICON_ui_search,  ICON_ui_bolt,  ICON_ui_error,
                               ICON_ui_warning, ICON_ui_check, ICON_terminal};
    f32 size = roundf(app->settings.font_size * app->scale * 1.12f);
    draw_icon(app, icons[icon], box.x + (box.w - size) * 0.5f, box.y, box.h, color);
}
