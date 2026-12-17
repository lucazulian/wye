// app/containers: what containers.c and container_detail.c share, and nothing else includes.
//
// One Containers per window, made when the Containers tab first opens. The engine (and so every
// request to the Docker socket) lives exactly as long as that tab: closing it frees the engine,
// opening it again starts a new one. The graph is rebuilt from the machine whenever its
// generation changes: the topology (projects, links), then the layout, where a box whose set of
// cards did not change keeps its positions and a card dragged by the person keeps its pin.
#ifndef WYE_APP_CONTAINERS_H
#define WYE_APP_CONTAINERS_H

#include "app/app.h"
#include "docker/endpoint.h"
#include "docker/engine.h"
#include "docker/layout.h"
#include "docker/model.h"
#include "docker/topology.h"

#define CONTAINER_KEY 192 // "project/service", or "project/service/name" when a service has several

// A card of the graph, for one container shown.
typedef struct CCard {
    DockerEntry *entry; // valid until the next poll; refreshed with the graph
    u32 node;           // index into the topology
    u32 box;            // index into Containers.boxes
    char key[CONTAINER_KEY];
    LayoutRect rect; // world units
    bool dimmed;     // the filter does not match it
    bool locked;     // the "actions" setting does not allow changing it
} CCard;

// A box: one Compose project shown.
typedef struct CBox {
    u32 project; // index into the topology
    LayoutRect rect;
    Color tint;
} CBox;

typedef struct CLink {
    u32 from, to; // cards
    DockerKind kind;
    char label[64];
} CLink;

// Where a box's cards were, to keep them there while its set of cards does not change.
typedef struct CBoxMemory {
    char project[128];
    u64 cards_hash;
    Array(LayoutPoint) pos; // in the order of the box's cards when it was laid out
} CBoxMemory;

typedef struct CPin {
    char key[CONTAINER_KEY];
    f32 x, y; // relative to the box's content origin
} CPin;

typedef struct ContainerDetail ContainerDetail;

typedef struct Containers {
    bool hides_stopped;   // the scene was built without the stopped ones
    DockerEngine *engine; // while the tab is open
    DockerEndpoint endpoint;
    bool endpoint_found;
    DockerMachine bench_machine; // --bench: a generated scene, no engine
    bool bench;
    Tab *tab; // the graph tab; NULL when closed
    // The graph, rebuilt when the machine's generation (or a setting, a pin, the projects
    // shown) changes.
    u64 built_generation;
    bool rebuild;
    Arena *topo_arena;
    DockerTopology topo;
    Array(DockerEntry *) nodes; // the entries the topology was built over
    Arena *layout_arena;
    LayoutResult layout;
    Array(CCard) cards;
    Array(CBox) boxes;
    Array(CLink) links;
    Array(LayoutPoint) points; // the routes of the links, world units
    Array(LayoutRoute) routes; // per link
    Array(CBoxMemory) memory;
    Array(CPin) pins;
    bool pins_loaded;
    Array(char *) hidden; // projects not shown (Choose Projects…)
    // The view.
    char selected[80];     // the id of the selected container; "" for none
    char ctx_project[128]; // the box a context menu was opened on; empty: the selection's
    bool ctx_box;
    char filter[64];
    bool locked;
    bool fitted; // the first fit after the graph was first built
    bool panning, dragging_card, minimap_drag;
    i32 drag_card; // -1
    f32 press_x, press_y, card_x0, card_y0;
    u64 last_click_ns;
    i32 last_click_card;
    RectF area, minimap, minimap_world_rect;
    RectF buttons[4]; // zoom in, zoom out, fit, lock
    RectF projects_button;
    f32 minimap_scale;
    // The detail tabs in the dock.
    Array(Tab *) details;
} Containers;

Containers *containers_of(App *app);
// The card of a container, or -1.
i32 containers_card_of(Containers *c, Str id);
DockerEntry *containers_entry(Containers *c, Str id);
// The project of a container (its topology index), or -1.
i32 containers_project_of(Containers *c, const DockerEntry *e);
// Whether the "actions" setting lets the person change this container, and why not.
bool containers_may_change(App *app, const DockerEntry *e, const char **why);
// The docker program, absolute, or NULL when it is not installed.
char *containers_docker_path(App *app, Arena *arena);
// The environment a docker program run in a terminal gets: DOCKER_HOST at the endpoint used.
char **containers_docker_env(App *app, Arena *arena);
// Shell quoting.
Str containers_quote(Arena *arena, Str s);
// `docker logs --follow` (or `docker exec -it ... sh`) for a container, in a terminal tab.
void containers_open_logs(App *app, const DockerEntry *e, bool shell);

// container_detail.c
void detail_open(App *app, const DockerEntry *e, bool logs);
void detail_tick(App *app);
void detail_free(App *app, Tab *t);
void detail_draw(App *app, Tab *t, RectF area, bool focused);
void detail_mouse_down(App *app, Tab *t, const Event *ev);
void detail_scroll(App *app, Tab *t, const Event *ev);
// The container a container-* action is about: the active detail's, else the selection's.
DockerEntry *detail_target(App *app);
// Whether a detail tab in the dock, shown now, is about this container.
bool detail_showing(App *app, const DockerEntry *e);
// Shows a view of the active detail (or the one that follows the selection): VIEW_*.
void detail_set_view(App *app, int view);
Str detail_state_text(App *app, Arena *arena);

#endif
