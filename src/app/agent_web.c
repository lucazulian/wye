// The web for the agents, as the application keeps it: the rules about sites (the person's from
// their settings, the project's from web_rules.json in the configuration folder), the choices
// of the question about a site and what each does, and the list of rules with removal.
#include "app/app.h"

#include "ai/web.h"
#include "browser/browser.h"
#include "platform/os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct AgentWeb {
    SiteRules own;     // ai.web.allowed_sites and ai.web.denied_sites
    SiteRules project; // the project's allow rules
    SiteRules rules;   // both: what the tools are given
    // ai.web.search, ai.web.search_url and the providers of the extensions.
    WebSearchConfig search;
    // ai.browser.*: the program found for it, or why there is none.
    struct {
        char program[1024];
        char why[300];
        u32 width, height;
        bool record, offered_out;
        u32 idle_close; // seconds; 0: never
    } browser;
};

static struct AgentWeb *web_of(App *app) {
    if (!app->agent_web) {
        app->agent_web = calloc(1, sizeof *app->agent_web);
        ASSERT(app->agent_web);
    }
    return app->agent_web;
}

// Where the projects' allow rules are kept: in the configuration folder, never in the project,
// which an agent can write.
static char *rules_file(Arena *arena) {
    return str_cstr(arena, str_fmt(arena, "%.*s/web_rules.json", STR_ARG(config_dir(arena))));
}

static void merge(struct AgentWeb *w) {
    site_rules_clear(&w->rules);
    for (usize i = 0; i < w->own.allow.len; i++) array_push(&w->rules.allow, w->own.allow.items[i]);
    for (usize i = 0; i < w->project.allow.len; i++)
        array_push(&w->rules.allow, w->project.allow.items[i]);
    for (usize i = 0; i < w->own.deny.len; i++) array_push(&w->rules.deny, w->own.deny.items[i]);
}

static void configure_browser(App *app, struct AgentWeb *w, const JsonValue *settings);

void agent_web_configure(App *app, const JsonValue *settings) {
    struct AgentWeb *w = web_of(app);
    site_rules_clear(&w->own);
    site_rules_clear(&w->project);
    u32 bad = site_rules_add_json(&w->own, false, json_path(settings, "ai.web.allowed_sites")) +
              site_rules_add_json(&w->own, true, json_path(settings, "ai.web.denied_sites"));
    if (bad)
        app_set_status(app,
                       "ai.web.allowed_sites and ai.web.denied_sites are lists of sites, such "
                       "as \"docs.python.org\" or \"localhost:5173\": %u left out",
                       bad);
    if (!app->no_project) {
        ArenaMark scratch = scratch_begin(NULL);
        if (!site_rules_load_project(&w->project, rules_file(scratch.arena),
                                     str_from_cstr(app->root)))
            app_set_status(app, "%s is not a JSON object of folders and lists of sites",
                           rules_file(scratch.arena));
        scratch_end(scratch);
    }
    merge(w);

    w->search = (WebSearchConfig){0};
    const JsonValue *service = json_path(settings, "ai.web.search");
    const JsonValue *url = json_path(settings, "ai.web.search_url");
    bool named = service && service->type == JSON_STRING && service->string.len &&
                 service->string.len < sizeof w->search.service;
    snprintf(w->search.service, sizeof w->search.service, "%.*s",
             STR_ARG(named ? service->string : S("none")));
    if (url && url->type == JSON_STRING && url->string.len < sizeof w->search.url)
        snprintf(w->search.url, sizeof w->search.url, "%.*s", STR_ARG(url->string));
    w->search.provider_count =
        ext_search_providers(app, w->search.providers, WEB_SEARCH_PROVIDERS_MAX);
    // A service that is named and cannot search is a mistake worth a line: which, and why.
    const char *why = NULL;
    if (!web_search_offered(&w->search, &why) && why && why[0])
        app_set_status(app, "ai.web.search: %s", why);
    configure_browser(app, w, settings);
}

// ai.browser.*. The program is looked for once a change of the settings, not at every call.
static void configure_browser(App *app, struct AgentWeb *w, const JsonValue *settings) {
    const JsonValue *b = json_path(settings, "ai.browser");
    char named[1024] = "";
    Str program = json_str(json_get(b, "program"), S(""));
    if (program.len < sizeof named) snprintf(named, sizeof named, "%.*s", STR_ARG(program));
    w->browser.program[0] = w->browser.why[0] = 0;
    w->browser.width = 1280, w->browser.height = 800;
    const JsonValue *viewport = json_get(b, "viewport");
    if (viewport && viewport->type == JSON_ARRAY && viewport->item_count == 2) {
        w->browser.width = (u32)CLAMP(json_int(viewport->items[0], 1280), 320, 3840);
        w->browser.height = (u32)CLAMP(json_int(viewport->items[1], 800), 240, 2160);
    }
    w->browser.record = json_bool(json_get(b, "record"), false);
    w->browser.offered_out = json_bool(json_get(b, "offer_to_external_agents"), true);
    w->browser.idle_close = (u32)CLAMP(json_int(json_get(b, "idle_close"), 600), 60, 86400);
    if (!json_bool(json_get(b, "enabled"), true)) {
        snprintf(w->browser.why, sizeof w->browser.why, "ai.browser.enabled is false");
    } else if (!named[0] && (app->opt.script || app->opt.test)) {
        // A scripted run drives the browser its settings name, never the person's own.
        snprintf(w->browser.why, sizeof w->browser.why, "a scripted run names its browser");
    } else if (!browser_find(named, w->browser.program, sizeof w->browser.program, w->browser.why,
                             sizeof w->browser.why)) {
        w->browser.program[0] = 0;
        // Named and not there is a mistake worth a line; none installed is said when asked.
        if (named[0]) app_set_status(app, "%s", w->browser.why);
    }
}

const char *agent_web_browser(App *app, u32 *width, u32 *height) {
    struct AgentWeb *w = web_of(app);
    *width = w->browser.width;
    *height = w->browser.height;
    return w->browser.program[0] ? w->browser.program : NULL;
}

const char *agent_web_browser_why(App *app) {
    return web_of(app)->browser.why;
}

bool agent_web_browser_records(App *app) {
    return web_of(app)->browser.record;
}

u32 agent_web_browser_idle_close(App *app) {
    return web_of(app)->browser.idle_close;
}

bool agent_web_browser_offered_out(App *app) {
    return web_of(app)->browser.offered_out;
}

const WebSearchConfig *agent_web_search(App *app) {
    return &web_of(app)->search;
}

void agent_web_shutdown(App *app) {
    struct AgentWeb *w = app->agent_web;
    if (!w) return;
    site_rules_free(&w->own);
    site_rules_free(&w->project);
    site_rules_free(&w->rules);
    free(w);
    app->agent_web = NULL;
}

const SiteRules *agent_web_rules(App *app) {
    return &web_of(app)->rules;
}

// --- the question about a site ---------------------------------------------------------------

enum { SITE_DENY, SITE_ONCE, SITE_PROJECT, SITE_ALWAYS };

u32 agent_web_site_choices(App *app, const char **choices) {
    // "Deny" comes first: an Enter meant for something else must not say yes.
    choices[SITE_DENY] = "Deny";
    choices[SITE_ONCE] = "Allow Once";
    choices[SITE_PROJECT] = "Always for This Project";
    choices[SITE_ALWAYS] = "Always";
    // In a folder that is not trusted no allow rule applies: none is offered.
    return agent_trusted(app) ? 4 : 2;
}

// The person's own list of allowed or denied sites, written to their settings.
static void write_own(App *app, bool deny) {
    struct AgentWeb *w = web_of(app);
    ArenaMark scratch = scratch_begin(NULL);
    Str lines = S("");
    usize count = deny ? w->own.deny.len : w->own.allow.len;
    const SiteRule *items = deny ? w->own.deny.items : w->own.allow.items;
    for (usize i = 0; i < count; i++) {
        Str rule = site_rule_print(scratch.arena, &items[i]);
        lines = str_fmt(scratch.arena, "%.*s%s%.*s", STR_ARG(lines), i ? "\n" : "", STR_ARG(rule));
    }
    settings_view_set(app, deny ? "ai.web.denied_sites" : "ai.web.allowed_sites", lines);
    scratch_end(scratch);
}

bool agent_web_site_chosen(App *app, Str site, u32 choice) {
    struct AgentWeb *w = web_of(app);
    if (choice == SITE_DENY || choice > SITE_ALWAYS) return false;
    if (choice == SITE_ONCE || !agent_trusted(app)) return true;
    ArenaMark scratch = scratch_begin(NULL);
    Str why = S("");
    if (choice == SITE_ALWAYS) {
        if (site_rules_add(&w->own, false, site)) write_own(app, false);
        app_set_status(app, "agents now reach %.*s without asking", STR_ARG(site));
    } else if (app->no_project || !site_rules_save_project(scratch.arena, rules_file(scratch.arena),
                                                           str_from_cstr(app->root), site, &why)) {
        app_set_status(app, "the rule is not kept: %.*s", STR_ARG(why));
    } else {
        site_rules_add(&w->project, false, site);
        app_set_status(app, "agents now reach %.*s without asking in this project", STR_ARG(site));
    }
    merge(w);
    scratch_end(scratch);
    return true;
}

// --- the list of rules -----------------------------------------------------------------------

enum { RULE_PROJECT, RULE_ALLOWED, RULE_DENIED, RULE_NONE };

static void add_row(App *app, const SiteRule *rule, u32 kind) {
    static const char *const k_details[] = {"allowed in this project", "allowed everywhere",
                                            "denied everywhere"};
    ArenaMark scratch = scratch_begin(NULL);
    PickItem item = {.ref = kind};
    Str text = site_rule_print(scratch.arena, rule);
    snprintf(item.label, sizeof item.label, "%.*s", STR_ARG(text));
    snprintf(item.detail, sizeof item.detail, "%s", k_details[kind]);
    array_push(&app->win->picker.all, item);
    scratch_end(scratch);
}

static void rule_removed(App *app, const PickItem *item, Str text) {
    UNUSED(text);
    struct AgentWeb *w = web_of(app);
    Str rule = str_from_cstr(item->label);
    if (item->ref == RULE_NONE) return;
    ArenaMark scratch = scratch_begin(NULL);
    Str why = S("");
    if (item->ref == RULE_PROJECT) {
        if (site_rules_remove_project(scratch.arena, rules_file(scratch.arena),
                                      str_from_cstr(app->root), rule, &why)) {
            site_rules_remove(&w->project, false, rule);
            app_set_status(app, "%.*s is asked about again in this project", STR_ARG(rule));
        } else {
            app_set_status(app, "the rule is not removed: %.*s", STR_ARG(why));
        }
    } else if (site_rules_remove(&w->own, item->ref == RULE_DENIED, rule)) {
        write_own(app, item->ref == RULE_DENIED);
        app_set_status(app, "%.*s is no longer %s: it is asked about", STR_ARG(rule),
                       item->ref == RULE_DENIED ? "denied" : "allowed");
    }
    merge(w);
    scratch_end(scratch);
}

void act_agent_web_rules(App *app, int a, int b) {
    UNUSED(a);
    UNUSED(b);
    struct AgentWeb *w = web_of(app);
    array_clear(&app->win->picker.all);
    for (usize i = 0; i < w->project.allow.len; i++)
        add_row(app, &w->project.allow.items[i], RULE_PROJECT);
    for (usize i = 0; i < w->own.allow.len; i++) add_row(app, &w->own.allow.items[i], RULE_ALLOWED);
    for (usize i = 0; i < w->own.deny.len; i++) add_row(app, &w->own.deny.items[i], RULE_DENIED);
    if (!app->win->picker.all.len) {
        PickItem none = {.ref = RULE_NONE};
        snprintf(none.label, sizeof none.label, "No site rules: every site is asked about");
        array_push(&app->win->picker.all, none);
    }
    picker_open_list(app, "Site rules of the agents: choose one to remove it", rule_removed);
}

Str agent_web_search_state(App *app, Arena *arena) {
    const WebSearchConfig *c = &web_of(app)->search;
    const char *why = NULL;
    Str out = str_fmt(arena, "%s", c->service);
    if (!web_search_offered(c, &why) && why[0]) out = str_fmt(arena, "%s (not there)", c->service);
    for (u32 i = 0; i < c->provider_count; i++)
        out = str_fmt(arena, "%.*s%s%s", STR_ARG(out), i ? "," : " providers:", c->providers[i].id);
    return out;
}

Str agent_web_state(App *app, Arena *arena) {
    struct AgentWeb *w = web_of(app);
    Str out = S("");
    const struct {
        const char *name;
        const SiteRule *items;
        usize count;
    } lists[] = {{"project", w->project.allow.items, w->project.allow.len},
                 {"allowed", w->own.allow.items, w->own.allow.len},
                 {"denied", w->own.deny.items, w->own.deny.len}};
    for (usize k = 0; k < ARRAY_LEN(lists); k++) {
        out = str_fmt(arena, "%.*s%s%s:", STR_ARG(out), k ? " " : "", lists[k].name);
        for (usize i = 0; i < lists[k].count; i++) {
            Str rule = site_rule_print(arena, &lists[k].items[i]);
            out = str_fmt(arena, "%.*s%s%.*s", STR_ARG(out), i ? "," : "", STR_ARG(rule));
        }
    }
    return out;
}
