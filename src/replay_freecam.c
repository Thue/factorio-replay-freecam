/* replay_freecam - free-roaming camera for Factorio replays (Factorio 2.0 / 2.1, Linux and Windows).
 *
 * A library loaded into the game: with LD_PRELOAD on Linux, by launcher.c on Windows. It hooks these
 * functions, found by name in the symbol table (Linux) or in factorio.pdb (Windows, see win_init.h):
 *   ReplayGui::logic(double)                - tells us a replay is running, and for which Game
 *   Game::~Game()                           - that Game is gone
 *   GameView::calculateSurfaceView() const  - returns {surface, position, zoom} to be drawn
 *   GameView::loadGuiForController()        - opens the window for whatever the player opened
 *   CursorDrawer::draw() const                 - draws the item the player holds at the mouse cursor
 *   GameControllerCursorDrawer::draw() const   - same for a gamepad
 *   GameAdapter::showGuiFlyingText() const     - messages at the mouse cursor ("Not enough ingredients")
 *   PlayerDamageRenderer::render() const       - red full-screen flash when the player is hurt
 *   BuildingRenderer::prepareBuildingInGame(), BlueprintChartRenderer::prepare()
 *                                           - held blueprint/building at the mouse (world, map)
 *   MinimapBase::paint(), MinimapGui::getSurface()
 *                                           - position and surface shown by the minimap
 *   SelectedInfoRenderer::update()          - side panel; shows what the viewer hovers, not the player
 *   GameView::getMapPosition() const        - map position of the viewer's mouse
 *   RenderParametersPlayerContext::fill()   - overlays for what the player hovers or holds
 *                                             (roboport networks, ranges, wires)
 *   RemoteControllerView::update(), RemoteController::fillRenderParametersShowFlags()
 *                                           - frame and drawing flags of the player's remote view
 *   SurfaceList::...                           - the clickable list of planets and platforms
 * It replaces the returned view and what the minimap shows, and skips the others while the camera is
 * free. The simulation never reads any of that, so what the replay does (biters, platform hubs, ...) still depends only
 * on the recorded player.
 *
 * Nothing on disk is modified, and outside replays the view is passed through untouched.
 */
#ifndef _WIN32
#define _GNU_SOURCE
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#define LOG(...) do { fprintf(stderr, "[replay-freecam] " __VA_ARGS__); fputc('\n', stderr); } while (0)
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
#define LOCK() pthread_mutex_lock(&mu)
#define UNLOCK() pthread_mutex_unlock(&mu)
#else
static FILE *logfile;
#define LOG(...) do { if (logfile) { fprintf(logfile, __VA_ARGS__); fputc('\n', logfile); fflush(logfile); } } while (0)
static SRWLOCK mu = SRWLOCK_INIT;
#define LOCK() AcquireSRWLockExclusive(&mu)
#define UNLOCK() ReleaseSRWLockExclusive(&mu)
#endif

/* ---- game structures (identical in 2.0.64 .. 2.1.28) ---- */
typedef struct {
  uint32_t surface;           /* index into Map's surface vector */
  uint32_t pad0;
  int32_t x, y;               /* tiles * 256 */
  uint8_t chart;              /* 1 = map view */
  uint8_t pad1[7];
  double zoom;                /* 1.0 = 32 px per tile */
  uint64_t tail;
} SurfaceView;
_Static_assert(sizeof(SurfaceView) == 0x28, "SurfaceView layout");
static int off_replay_game = 0x6f0;     /* Game* in ReplayGui (Linux; read from the pdb on Windows) */

/* ---- state ---- */
__attribute__((visibility("default"))) int freecam_keep_view;   /* the seek library sets it before it replaces the game */
static void *replay_game;     /* Game* of the running replay */
static double replay_seen;    /* last time ReplayGui::logic ran */
static bool active, enter_req, chart;
static uint32_t surface;
static double cx, cy, zoom = 1, last_t;
static double drag_x, drag_y; /* pending drag, pixels */
static double wheel;          /* pending wheel steps */
static int surf_step;
static int64_t surf_click = -1;   /* surface index clicked in the list */
static bool home_req, dragging;
static bool hide_windows = true;  /* user setting: no player windows, held item, placement
                                   * preview, cursor messages or damage flash while the camera is free */
static bool windows_hidden;       /* what is currently in effect */
static bool key[512];
static bool sdl3;
static double base_speed = 1200, drag_scale = 1;   /* px/s ; px multiplier */
#define MAXSURF 4096
static struct { bool set; double x, y; } mem[MAXSURF];

/* offsets recovered from calculateSurfaceView's code; -1 = surface switching disabled */
static int off_map = -1, off_surf_begin = -1;

static double now(void) {
#ifdef _WIN32
  LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
  return (double)t.QuadPart / f.QuadPart;
#else
  struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
#endif
}
static bool in_replay(void) { return replay_game && now() - replay_seen < 3.0; }

/* ---- input ---- */
enum { SC_A=4, SC_D=7, SC_E=8, SC_F=9, SC_M=16, SC_S=22, SC_W=26, SC_HOME=74, SC_PGUP=75, SC_PGDN=78,
       SC_RIGHT=79, SC_LEFT=80, SC_DOWN=81, SC_UP=82, SC_LCTRL=224, SC_LSHIFT=225, SC_LALT=226,
       SC_RCTRL=228, SC_RSHIFT=229, SC_RALT=230 };

static void on_key(uint32_t sc, bool down, bool repeat) {
  if (sc >= 512) return;
  key[sc] = down;
  if (!down || repeat || key[SC_LCTRL] || key[SC_RCTRL] || key[SC_LALT] || key[SC_RALT]) return;
  switch (sc) {
    case SC_W: case SC_A: case SC_S: case SC_D:
    case SC_UP: case SC_DOWN: case SC_LEFT: case SC_RIGHT: enter_req = true; break;
    case SC_F: if (active) { active = false; LOG("following player"); } else enter_req = true; break;
    case SC_M: if (active) chart = !chart; break;
    case SC_E:
      if (active) { hide_windows = !hide_windows; LOG("player windows, held item and messages %s", hide_windows ? "hidden" : "shown"); }
      break;
    case SC_HOME: home_req = true; break;
    case SC_PGUP: surf_step--; enter_req = true; break;
    case SC_PGDN: surf_step++; enter_req = true; break;
  }
}
static void on_button(int b, bool down) { if (b == 2 || b == 3) dragging = down; }
static void on_motion(double dx, double dy) {
  if (dragging) { drag_x += dx; drag_y += dy; enter_req = true; }
}

#define U8(o)  (e[o])
#define U32(o) (*(const uint32_t *)(e + (o)))
#define I32(o) (*(const int32_t *)(e + (o)))
#define F32(o) (*(const float *)(e + (o)))
/* Observes SDL events; never consumes them. SDL2 (Factorio 2.0) and SDL3 (2.1) layouts. */
#ifdef _WIN32
void seek_event(const uint8_t *e);      /* the timeline looks at an event first (src/seek/jump.cpp) */
#else
#define seek_event(e)                   /* there it is a library of its own */
#endif
static int on_event(void *ud, const uint8_t *e) {
  (void)ud; seek_event(e);
  uint32_t t = U32(0);
  if (t != 0x200 && t != 0x20f && (t < 0x300 || t > 0x403)) return 1;
  LOCK();
  if (t == 0x20f || (!sdl3 && t == 0x200 && U8(12) == 13)) {          /* focus lost */
    memset(key, 0, sizeof key); dragging = false;
  } else if (in_replay()) {
    if (t == 0x300 || t == 0x301)
      sdl3 ? on_key(U32(24), t == 0x300, U8(37)) : on_key(U32(16), t == 0x300, U8(13));
    else if (t == 0x400)
      sdl3 ? on_motion(F32(36), F32(40)) : on_motion(I32(28), I32(32));
    else if (t == 0x401 || t == 0x402)
      on_button(U8(sdl3 ? 24 : 16), t == 0x401);
    else if (t == 0x403) {
      double y = sdl3 ? F32(28) : F32(32);
      if (active) wheel += y;
    }
  }
  UNLOCK();
  return 1;
}

/* ---- view ---- */
static bool surface_ok(void *game, uint32_t i, uint32_t *count) {
  if (off_map < 0) return false;
  uint8_t *map = *(uint8_t **)((uint8_t *)game + off_map);
  void **b = *(void ***)(map + off_surf_begin), **e = *(void ***)(map + off_surf_begin + 8);
  uint32_t n = (uint32_t)(e - b);
  if (count) *count = n;
  return i < n && b[i];
}

static void go_to_surface(uint32_t s) {
  if (s == surface) return;
  if (surface < MAXSURF) { mem[surface].set = true; mem[surface].x = cx; mem[surface].y = cy; }
  surface = s;
  bool m = s < MAXSURF && mem[s].set;
  cx = m ? mem[s].x : 0; cy = m ? mem[s].y : 0;
  LOG("surface %u", s);
}

static void apply(void *game, SurfaceView *v) {
  double t = now(), dt = t - last_t;
  last_t = t;
  if (dt > 0.1) dt = 0.1;

  if (enter_req && !active) {
    active = true;
    surface = v->surface; cx = v->x / 256.0; cy = v->y / 256.0;
    zoom = v->chart ? 0.5 : v->zoom;
    chart = false; wheel = 0;
    LOG("free camera (surface %u, %.1f, %.1f)", surface, cx, cy);
  }
  enter_req = false;
  if (!active) { drag_x = drag_y = wheel = 0; surf_step = 0; surf_click = -1; home_req = false; return; }

  if (off_map >= 0 && !surface_ok(game, surface, NULL)) {
    LOG("surface %u is gone, following player", surface);
    active = false; surf_step = 0; return;
  }
  if (surf_step) {
    uint32_t n = 0, s = surface; int dir = surf_step > 0 ? 1 : -1;
    surface_ok(game, 0, &n);
    if (n) {
      for (uint32_t i = 0; i < n; i++) { s = (s + n + dir) % n; if (surface_ok(game, s, NULL)) break; }
      go_to_surface(s);
    }
    surf_step = 0;
  }
  if (surf_click >= 0) { go_to_surface((uint32_t)surf_click); surf_click = -1; }
  if (home_req) { surface = v->surface; cx = v->x / 256.0; cy = v->y / 256.0; home_req = false; }

  if (wheel) { zoom *= pow(1.2, wheel); wheel = 0; }
  double lo = chart ? 0.02 : 0.1, hi = 4;
  zoom = zoom < lo ? lo : zoom > hi ? hi : zoom;

  double ppt = 32 * zoom;                          /* pixels per tile */
  double sp = base_speed * dt / ppt * (key[SC_LSHIFT] || key[SC_RSHIFT] ? 3 : 1);
  double dx = (key[SC_D] || key[SC_RIGHT]) - (key[SC_A] || key[SC_LEFT]);
  double dy = (key[SC_S] || key[SC_DOWN]) - (key[SC_W] || key[SC_UP]);
  if (dx && dy) sp *= M_SQRT1_2;
  cx += dx * sp - drag_x * drag_scale / ppt;
  cy += dy * sp - drag_y * drag_scale / ppt;
  drag_x = drag_y = 0;
  cx = fmin(fmax(cx, -999000), 999000);            /* the map ends at +-1M tiles */
  cy = fmin(fmax(cy, -999000), 999000);

  v->surface = surface;
  v->x = (int32_t)lrint(cx * 256); v->y = (int32_t)lrint(cy * 256);
  v->zoom = zoom; v->chart = chart;
}

/* ---- hooks ---- */
#ifdef _WIN32
/* Here the function to hook is calculateAndCacheSurfaceView, which contains calculateSurfaceView. */
#define VIEW_ARGS void *gv, SurfaceView *out
#define VIEW_PASS gv, out
static int off_cached_view;   /* in GameView; the game reads the view from there later on */
#else
#define VIEW_ARGS SurfaceView *out, void *gv
#define VIEW_PASS out, gv
#endif
static void *(*orig_view)(VIEW_ARGS);
static void (*orig_logic)(void *, double);

static void (*orig_load_gui)(void *);        /* NULL if this build lacks it */
static void (*close_window)(void *, bool);

/* Slot of the Game* in a GameView (the Player* follows it), or -1 if this is not the
 * replay's own view: menu/tooltip simulations have another Game. */
static int replay_view_slot(void **gv) {
  if (in_replay())
    for (int i = 4; i <= 10; i++) if (gv[i] == replay_game) return i;
  return -1;
}

/* Called after the simulation has processed the player's "open" action, to build the window.
 * Not building it is what the game itself does when "Show GUI" is off. */
static void hook_load_gui(void *gv) {
  LOCK();
  bool skip = windows_hidden && replay_view_slot(gv) >= 0;
  UNLOCK();
  if (!skip) orig_load_gui(gv);
}

static bool camera_free(void) {
  LOCK();
  bool f = active && in_replay();
  UNLOCK();
  return f;
}
static bool hide_now(void) {
  LOCK();
  bool h = active && hide_windows && in_replay();
  UNLOCK();
  return h;
}

static void (*orig_cursor_item)(void *, void *, uint64_t);
static void hook_cursor_item(void *self, void *queue, uint64_t pos) {
  if (!hide_now()) orig_cursor_item(self, queue, pos);
}

static void (*orig_pad_item)(void *, void *, uint64_t);
static void hook_pad_item(void *self, void *queue, uint64_t pos) {
  if (!hide_now()) orig_pad_item(self, queue, pos);
}

/* The game only shows this to the player it belongs to, so it cannot affect the simulation. */
static void (*orig_cursor_text)(void *, void *);
static void hook_cursor_text(void *self, void *text) {
  if (!hide_now()) orig_cursor_text(self, text);
}

/* Returns whether it drew anything. */
static uint32_t (*orig_damage_flash)(void *, void *);
static uint32_t hook_damage_flash(void *self, void *params) {
  return hide_now() ? 0 : orig_damage_flash(self, params);
}

/* Placement preview of a held blueprint or building. The game draws it at the mouse of whoever is
 * watching, so it would follow the free camera. Returns whether it drew anything. */
static uint32_t (*orig_preview)(void *, void *, void *, void *);
static uint32_t hook_preview(void *self, void *player, void *pos, void *queue) {
  return hide_now() ? 0 : orig_preview(self, player, pos, queue);
}
static void (*orig_chart_preview)(void *, void *, void *, void *);
static void hook_chart_preview(void *self, void *queue, void *player, void *pos) {
  if (!hide_now()) orig_chart_preview(self, queue, player, pos);
}

/* What is under the viewer's own mouse, for the side panel. GameView::update asks for the map position
 * of the mouse just before it updates the panel; we note the answer. The game finds hovered entities
 * with EntitySelector::deduceSelectedEntity, on one client only, so it does not change the simulation.
 * We give it an empty selector (no player, no filters) instead of the recorded player's. */
static void *replay_gv;                            /* GameView of the replay */
static bool unloading;                             /* the view is going away */
static bool hover_set;
static uint64_t hover_pos;                         /* MapPosition: x, y as int32, tiles * 256 */
static bool (*in_gui)(bool);                       /* mouse is over a panel or button */
static void *(*find_entity)(void *selector, void *surface, uint64_t *pos, bool own_character, void *latency,
                            void *entity, int mode);
#ifdef _WIN32                                       /* returned through a pointer */
static uint64_t *(*orig_mouse_pos)(void *, uint64_t *, uint64_t);
static uint64_t *hook_mouse_pos(void *gv, uint64_t *out, uint64_t pixel) {
  uint64_t *r = orig_mouse_pos(gv, out, pixel);
  if (gv == replay_gv) { hover_pos = *r; hover_set = true; }
  return r;
}
#else
static uint64_t (*orig_mouse_pos)(void *, uint64_t);
static uint64_t hook_mouse_pos(void *gv, uint64_t pixel) {
  uint64_t pos = orig_mouse_pos(gv, pixel);
  if (gv == replay_gv) { hover_pos = pos; hover_set = true; }
  return pos;
}
#endif
static void *hovered_entity(void) {
  static uint64_t selector[64];
  bool set = hover_set;
  hover_set = false;
  if (!orig_mouse_pos || !set || unloading || (int32_t)hover_pos == INT32_MAX || in_gui(false)) return NULL;
  void *surf = NULL;
  LOCK();
  if (!chart && !dragging && surface_ok(replay_game, surface, NULL)) {
    uint8_t *map = *(uint8_t **)((uint8_t *)replay_game + off_map);
    surf = (*(void ***)(map + off_surf_begin))[surface];
  }
  UNLOCK();
  if (!surf) return NULL;
  uint64_t pos = hover_pos;
  memset(selector, 0, sizeof selector);
  return find_entity(selector, surf, &pos, true, NULL, NULL, 0);
}

/* Side panel about the entity under the player's mouse: show the one under the viewer's instead. With
 * nothing there, update it like the game does when it unloads the view. */
typedef struct { uint64_t v[3]; } Decorative;     /* passed by value (a hidden pointer on Windows);
                                                   * all zero = none */
static void (*orig_info)(void *, void *, void *, Decorative, void *, bool, uint64_t);
static void hook_info(void *self, void *entity, void *tile, Decorative deco, void *chunk, bool b, uint64_t tag) {
  if (hide_now()) { entity = hovered_entity(); tile = chunk = NULL; deco = (Decorative){{0}}; b = false; tag = 0; }
  orig_info(self, entity, tile, deco, chunk, b, tag);
}

/* What the player hovers and holds, collected for drawing only: a RenderParametersPlayerContext is a
 * temporary object. Bytes 8..0x57 describe the held item (all zero if none), 0x60 is the hovered entity.
 * The two ReadAdapter functions are also used by the simulation, so override them only inside fill. */
static __thread bool in_fill;
static int show_flags = 0x24a;                     /* byte in RenderParameters; its bits differ per version */
static uint8_t see_all_bit, remote_bit;
static void (*orig_fill)(uint8_t *, void *);
static void hook_fill(uint8_t *ctx, void *params) {
  in_fill = hide_now();
  if (in_fill) { memset(ctx + 8, 0, 0x50); memset(ctx + 0x60, 0, 8); }
  orig_fill(ctx, params);
  in_fill = false;
  /* In remote view the game draws the map instead of the world wherever the player's force cannot see. */
  if (see_all_bit && camera_free()) ((uint8_t *)params)[show_flags] |= see_all_bit;
}
static bool (*orig_held_overlay)(void *);
static bool hook_held_overlay(void *self) { return in_fill ? false : orig_held_overlay(self); }
static void *(*orig_held_blueprint)(void *);
static void *hook_held_blueprint(void *self) { return in_fill ? NULL : orig_held_blueprint(self); }

/* Remote view turns off one drawing flag; keep it, so the picture does not change with the player's view. */
static void (*orig_remote_flags)(void *, uint8_t *);
static void hook_remote_flags(void *self, uint8_t *params) {
  uint8_t before = params[show_flags];
  orig_remote_flags(self, params);
  if (hide_now()) params[show_flags] |= before & remote_bit;
}

/* The game has no minimap while the player has the full map open; the free camera still wants it. */
static bool (*orig_show_minimap)(void *);
static bool hook_show_minimap(void *self) { return camera_free() || orig_show_minimap(self); }

/* Selection brackets around the hovered entity, and tiles or areas at the player's cursor. */
static void (*orig_cursor)(void *, void *, void *, void *, void *, void *);
static void hook_cursor(void *a, void *b, void *c, void *d, void *e, void *f) {
  if (!hide_now()) orig_cursor(a, b, c, d, e, f);
}

/* Overlay on the map and minimap for the held item (roboport coverage, ...). Returns a draw count. */
#ifdef _WIN32
/* Part of ChartRenderer::prepare here, but the drawing parameters have a switch for it. */
static int off_show_held;                    /* bool in RenderParameters */
static void (*orig_chart)(void *, uint8_t *);
static void hook_chart(void *self, uint8_t *params) {
  uint8_t before = params[off_show_held];
  if (hide_now()) params[off_show_held] = 0;
  orig_chart(self, params);
  params[off_show_held] = before;
}
#else
static uint32_t (*orig_chart_held)(void *, void *);
static uint32_t hook_chart_held(void *self, void *params) { return hide_now() ? 0 : orig_chart_held(self, params); }
#endif

/* While the recorded player is in remote view, the game puts all GUI inside a "Remote view" frame. To
 * hide it, make the GUI area full screen, as every other view does, and make the frame invisible. To
 * get it back, ask the game to rebuild the view through its own flag for that. */
static struct {
  void (*full_screen)(void *);
  void (*set_visible)(void *, bool);
  int off_area;                /* InteractionArea in GameView */
  int off_flags;               /* Game: bit 2 = rebuild the view before the next frame */
  void *frame_vt;
} rv;
static void *frame_view;                     /* RemoteControllerView whose frame we have hidden */
static void (*orig_remote_update)(void *, bool);
static void hook_remote_update(void *self, bool b) {
  orig_remote_update(self, b);
  if (frame_view == self || !replay_gv || !hide_now()) return;
  for (int o = 8; o < 0x100; o += 8)         /* the frame is a member of the view */
    if (*(void **)((uint8_t *)self + o) == rv.frame_vt) {
      rv.full_screen((uint8_t *)replay_gv + rv.off_area);
      rv.set_visible((uint8_t *)self + o, false);
      frame_view = self;
      break;
    }
}

/* The minimap follows the free camera. MinimapBase::paint also draws the small maps of trains and
 * stations, so check the class. getSurface is only overridden while that paint is running. */
static void *minimap_vt;                     /* vtable pointer of a MinimapGui object */
static __thread void *mm_gui, *mm_surface;
static void (*orig_mm_paint)(void *, void *, void *, void *, const int32_t *);
static void *(*orig_mm_surface)(void *);
static void *hook_mm_surface(void *self) {
  return mm_gui && self == mm_gui ? mm_surface : orig_mm_surface(self);
}
static void hook_mm_paint(void *self, void *ev, void *pt, void *widget, const int32_t *pos) {
  int32_t p[2];
  void *s = NULL;
  if (*(void **)self == minimap_vt) {
    LOCK();
    if (active && in_replay() && surface_ok(replay_game, surface, NULL)) {
      uint8_t *map = *(uint8_t **)((uint8_t *)replay_game + off_map);
      s = (*(void ***)(map + off_surf_begin))[surface];
      p[0] = (int32_t)lrint(cx * 256); p[1] = (int32_t)lrint(cy * 256);
    }
    UNLOCK();
  }
  if (s) { mm_gui = self; mm_surface = s; }
  orig_mm_paint(self, ev, pt, widget, s ? p : pos);
  mm_gui = NULL;
}

/* ---- surface list ----
 * The game shows a clickable list of planets and platforms only in remote view. We create one of our
 * own for the replay's player, and use it instead of the game's. All of this runs on the main thread. */
static struct {
  void (*ctor)(void *, void *);
  void (*dtor)(void *);
  void (*update)(void *, bool);
  void (*logic)(void *, double);
  void (*show)(void *, void *);
  void (*space_map)(void *);
  void (*new_platform)(void *);
  void (*add_front)(void *, void *);
  void (*set_visible)(void *, bool);
  void (*unload_view)(void *);
  int off_parent;              /* container widget in GameView */
  int off_shown;               /* Surface* highlighted in the list */
  bool ctx_by_ref;             /* how the constructor takes its GuiContext (a Player*) */
} sl;
static bool list_ok;
#define LIST_ALLOC 0x4000      /* the object is about 0x15c0 bytes */
static void *list, *list_view; /* our list, and the GameView it is in */

static void list_remove(void) {
  if (!list) return;
  void *l = list;
  list = list_view = NULL;
  sl.dtor(l);                  /* also takes it out of its parent */
  free(l);
}
static void list_create(void *gv, void *player) {
  void *l = calloc(1, LIST_ALLOC);
  if (!l) return;
  sl.ctor(l, sl.ctx_by_ref ? (void *)&player : player);
  sl.add_front((uint8_t *)gv + sl.off_parent, l);
  list = l; list_view = gv;
}
/* Every frame: shown is the surface on screen. */
static void list_sync(void *gv, void *player, void *shown, bool wanted) {
  if (list && (list_view != gv || !wanted)) list_remove();
  if (!wanted) return;
  if (!list) list_create(gv, player);
  if (!list) return;
  void **hl = (void **)((uint8_t *)list + sl.off_shown);
  if (*hl != shown) { *hl = shown; sl.update(list, false); }
  sl.set_visible(list, true);
}
static void hook_list_logic(void *self, double dt) {
  if (self == list) return;                         /* would follow the player's surface */
  if (list && in_replay()) { sl.set_visible(self, false); return; }
  sl.logic(self, dt);
}
static void hook_list_show(void *self, void *surf) {
  if (self != list) { sl.show(self, surf); return; }
  LOCK();
  uint32_t n = 0;
  if (in_replay()) surface_ok(replay_game, 0, &n);
  for (uint32_t i = 0; i < n; i++) {
    uint8_t *map = *(uint8_t **)((uint8_t *)replay_game + off_map);
    if ((*(void ***)(map + off_surf_begin))[i] == surf) { surf_click = i; enter_req = true; break; }
  }
  UNLOCK();
}
/* The other buttons of our list have no meaning in a replay. */
static void hook_list_space_map(void *self) { if (self != list) sl.space_map(self); }
static void hook_list_new_platform(void *self) { if (self != list) sl.new_platform(self); }
/* The player's GUI is about to go away (also when the replay ends): remove ours first. */
static void hook_unload_view(void *gv) {
  if (gv == list_view) list_remove();
  if (gv == replay_gv) replay_gv = frame_view = NULL;
  unloading = true;
  sl.unload_view(gv);
  unloading = false;
}

static void *hook_view(VIEW_ARGS) {
  void *r = orig_view(VIEW_PASS);
  enum { NONE, CLOSE, OPEN } todo = NONE;
  LOCK();
  int slot = replay_view_slot(gv);
  void *player = NULL, *shown = NULL;
  uint32_t surfaces = 0;
  if (slot >= 0 && out->x != INT32_MAX) {
    apply(replay_game, out);
#ifdef _WIN32
    memcpy((uint8_t *)gv + off_cached_view, out, sizeof *out);
#endif
    player = ((void **)gv)[slot + 1];
    uint32_t n = 0;
    surface_ok(replay_game, 0, &n);
    for (uint32_t i = 0; i < n; i++) surfaces += surface_ok(replay_game, i, NULL);
    if (surface_ok(replay_game, out->surface, NULL)) {
      uint8_t *map = *(uint8_t **)((uint8_t *)replay_game + off_map);
      shown = (*(void ***)(map + off_surf_begin))[out->surface];
    }
    bool want = active && hide_windows;
    replay_gv = gv;
    if (!want && frame_view)                       /* rebuild first, that closes windows */
      *(uint32_t *)((uint8_t *)replay_game + rv.off_flags) |= 4;
    else if (orig_load_gui && want != windows_hidden && ((void **)gv)[slot + 1]) {
      windows_hidden = want;
      todo = want ? CLOSE : OPEN;
    }
  }
  UNLOCK();
  /* We are inside GameView::update, which opens and closes windows itself. */
  if (todo == CLOSE) close_window(gv, true);
  if (todo == OPEN) orig_load_gui(gv);
  if (list_ok && player && shown) list_sync(gv, player, shown, surfaces > 1);
  return r;
}

/* Without this, a game loaded right after the replay would still be taken for the replay. */
static void (*orig_game_gone)(void *);
static void hook_game_gone(void *game) {
  LOCK();
  if (game == replay_game) { replay_game = NULL; if (!freecam_keep_view) active = false; }
  UNLOCK();
  orig_game_gone(game);
}

static void (*add_watch)(int (*)(void *, const uint8_t *), void *);
static void hook_logic(void *gui, double dt) {
  static bool watching;
  LOCK();
  void *g = *(void **)((uint8_t *)gui + off_replay_game);
  if (freecam_keep_view) {                         /* the same replay at another time */
    freecam_keep_view = 0; replay_game = g; windows_hidden = false;
  } else if (g != replay_game || !in_replay()) {   /* a new replay: start by following */
    replay_game = g; active = enter_req = dragging = home_req = windows_hidden = false;
    wheel = drag_x = drag_y = 0; surf_step = 0; surf_click = -1;
    memset(key, 0, sizeof key); memset(mem, 0, sizeof mem);
    LOG("replay started; WASD/arrows/right-drag to move the camera, F to follow the player");
  }
  replay_seen = now();
  bool add = !watching; watching = true;
  UNLOCK();
  if (add) add_watch(on_event, NULL);
  orig_logic(gui, dt);
}

#ifdef _WIN32
#include "win_init.h"
#else
/* Length of a whole-instruction, position-independent prologue of >= 5 bytes, or 0. */
static int prologue_len(const uint8_t *p) {
  if (!p) return 0;
  int n = 0;
  while (n < 5) {
    const uint8_t *q = p + n;
    if (q[0] >= 0x50 && q[0] <= 0x57) n += 1;                              /* push r */
    else if (q[0] == 0x41 && q[1] >= 0x50 && q[1] <= 0x57) n += 2;         /* push r8+ */
    else if ((q[0] & 0xf8) == 0x48 && (q[1] == 0x89 || q[1] == 0x8b) && q[2] >= 0xc0) n += 3; /* mov r,r */
    else if ((q[0] & 0xfb) == 0x48 && q[1] == 0x8b && (q[2] & 0xc7) == 0x47) n += 4; /* mov r,[rdi+i8] */
    else if (q[0] == 0x48 && q[1] == 0x8b && (q[2] & 0xc7) == 0x87) n += 7; /* mov r,[rdi+i32] */
    else if (q[0] == 0x31 && q[1] >= 0xc0) n += 2;                         /* xor r,r */
    else if (q[0] == 0x48 && q[1] == 0x83 && q[2] == 0xec) n += 4;         /* sub rsp,i8 */
    else if (q[0] == 0x48 && q[1] == 0x81 && q[2] == 0xec) n += 7;         /* sub rsp,i32 */
    else return 0;
  }
  return n;
}
static uint8_t *put_jmp_abs(uint8_t *p, const void *to) {
  static const uint8_t op[6] = {0xff, 0x25, 0, 0, 0, 0};                   /* jmp [rip+0] */
  memcpy(p, op, 6); memcpy(p + 6, &to, 8); return p + 14;
}
/* stub page (near the target): [trampoline: prologue + jmp back][jmp to hook] */
static void *install(uint8_t *fn, void *hook, uint8_t **page) {
  int n = prologue_len(fn);
  uint8_t *tr = *page, *p = tr;
  memcpy(p, fn, n); p = put_jmp_abs(p + n, fn + n);
  uint8_t *stub = p; p = put_jmp_abs(p, hook);
  *page = p;
  uint8_t patch[16]; memset(patch, 0x90, sizeof patch);
  int32_t rel = (int32_t)(stub - (fn + 5));
  patch[0] = 0xe9; memcpy(patch + 1, &rel, 4);
  uintptr_t ps = 4096, a = (uintptr_t)fn & ~(ps - 1), b = ((uintptr_t)fn + n + ps - 1) & ~(ps - 1);
  if (mprotect((void *)a, b - a, PROT_READ | PROT_WRITE)) return NULL;
  memcpy(fn, patch, n);
  mprotect((void *)a, b - a, PROT_READ | PROT_EXEC);
  return tr;
}
static uint8_t *alloc_near(uint8_t *target) {
  for (uintptr_t d = 1 << 20; d < 0x70000000; d += 1 << 20)
    for (int s = -1; s <= 1; s += 2) {
      uint8_t *want = (uint8_t *)(((uintptr_t)target + s * (intptr_t)d) & ~0xfffUL);
      uint8_t *p = mmap(want, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
      if (p == want) return p;
      if (p != MAP_FAILED) munmap(p, 4096);
    }
  return NULL;
}

/* Decode "mov disp(%base),%dst" (64-bit); returns its length or 0. */
static int load64(const uint8_t *p, int *dst, int *base, int32_t *disp) {
  if ((p[0] & 0xfa) != 0x48 || p[1] != 0x8b) return 0;
  int mod = p[2] >> 6, rm = p[2] & 7;
  if ((mod != 1 && mod != 2) || rm == 4) return 0;
  *dst = ((p[2] >> 3) & 7) | (p[0] & 4 ? 8 : 0);
  *base = rm | (p[0] & 1 ? 8 : 0);
  if (mod == 1) { *disp = (int8_t)p[3]; return 4; }
  memcpy(disp, p + 3, 4); return 7;
}
/* Recover the Game->Map and Map->surfaces offsets from the function's own code:
 *   this->game->map        two chained loads
 *   map->surfaces.end/begin  two loads, same base, 8 bytes apart */
static void find_surface_offsets(const uint8_t *f, size_t len) {
  int m = -1, s = -1;
  for (size_t i = 0; i + 14 < len; i++) {
    int d1, b1, d2, b2; int32_t o1, o2;
    int n = load64(f + i, &d1, &b1, &o1);
    if (!n || !load64(f + i + n, &d2, &b2, &o2)) continue;
    if (m < 0 && b2 == d1 && o1 >= 0x20 && o1 <= 0x50 && o2 > 0) m = o2;
    if (s < 0 && b1 == b2 && d1 != b2 && abs(o1 - o2) == 8 && o1 > 0x100 && o2 > 0x100) s = o1 < o2 ? o1 : o2;
  }
  if (m >= 0 && s >= 0) { off_map = m; off_surf_begin = s; }
}

/* Target of a "call rel32" at p, or NULL. */
static uint8_t *call_target(uint8_t *p) {
  int32_t rel;
  if (*p != 0xe8) return NULL;
  memcpy(&rel, p + 1, 4); return p + 5 + rel;
}
/* SpectatorController::createView creates a list like we want to: learn from it how the constructor
 * takes its argument and where the list goes. showSurface starts by storing the highlighted surface. */
static bool find_list_layout(uint8_t *create, size_t len, uint8_t *ctor, uint8_t *add_front, const uint8_t *show) {
  bool seen = false;
  sl.off_parent = sl.off_shown = -1;
  for (size_t i = 40; i + 5 <= len; i++) {
    uint8_t *to = call_target(create + i);
    if (to == ctor) {
      seen = true;
      for (int k = 4; k <= 12; k++)
        if (create[i-k] == 0x48 && create[i-k+1] == 0x8d && create[i-k+2] == 0x75) sl.ctx_by_ref = true;
    } else if (to && to == add_front && seen) {
      for (int k = 5; k <= 40 && sl.off_parent < 0; k++) {
        int32_t v = -1;
        if (create[i-k] == 0xbf) memcpy(&v, create + i - k + 1, 4);                    /* mov edi,imm */
        else if (k >= 7 && create[i-k] == 0x48 && create[i-k+1] == 0x81 && create[i-k+2] == 0xc7)
          memcpy(&v, create + i - k + 3, 4);                                           /* add rdi,imm */
        if (v > 0x100 && v < 0x1000) sl.off_parent = v;
      }
      break;
    }
  }
  for (int i = 0; i < 48 && sl.off_shown < 0; i++)
    if (show[i] == 0x48 && show[i+1] == 0x89 && show[i+2] == 0xb7) memcpy(&sl.off_shown, show + i + 3, 4); /* mov [rdi+i32],rsi */
  return sl.off_parent > 0 && sl.off_shown > 0 && sl.off_shown < LIST_ALLOC - 8;
}

/* Offsets for hiding the remote view frame, from SpectatorController::createView ("lea area, call
 * setFullScreen") and Game::prepareRender ("test byte [game + flags], 4"). */
static bool find_frame_layout(uint8_t *create, size_t clen, uint8_t *full_screen, const uint8_t *prep, size_t plen) {
  rv.off_area = rv.off_flags = -1;
  for (size_t i = 24; i + 5 <= clen && rv.off_area < 0; i++) {
    if (call_target(create + i) != full_screen) continue;
    for (int k = 4; k <= 20 && rv.off_area < 0; k++) {
      const uint8_t *q = create + i - k;
      int32_t v = -1;
      if (q[0] == 0xbf) memcpy(&v, q + 1, 4);                                        /* mov edi,imm */
      else if (q[0] == 0x48 && q[1] == 0x83 && q[2] == 0xef) v = -(int8_t)q[3];      /* sub rdi,-imm */
      else if (q[0] == 0x48 && q[1] == 0x81 && q[2] == 0xc7) memcpy(&v, q + 3, 4);   /* add rdi,imm */
      if (v > 0x20 && v < 0x1000) rv.off_area = v;
    }
  }
  for (size_t i = 0; i + 8 <= plen && rv.off_flags < 0; i++)
    if (prep[i] == 0x41 && prep[i+1] == 0xf6 && prep[i+2] == 0x86 && prep[i+7] == 4) memcpy(&rv.off_flags, prep + i + 3, 4);
  return rv.off_area > 0 && rv.off_flags > 0 && rv.off_flags < 0x1000;
}

/* Immediate byte of the first "test/and byte [reg + show_flags], imm" (opcode f6 /0, 80 /4). */
static uint8_t flag_imm(const uint8_t *p, size_t n, uint8_t op, uint8_t ext) {
  for (size_t i = 0; i + 7 <= n; i++)
    if (p[i] == op && (p[i+1] & 0xf8) == (0x80 | ext << 3) && !memcmp(p + i + 2, "\x4a\x02\0\0", 4)) return p[i+6];
  return 0;
}

static int main_base(struct dl_phdr_info *i, size_t s, void *d) { (void)s; *(uintptr_t *)d = i->dlpi_addr; return 1; }

__attribute__((constructor)) static void init(void) {
  int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
  struct stat st;
  if (fd < 0 || fstat(fd, &st) || (size_t)st.st_size < sizeof(Elf64_Ehdr)) { if (fd >= 0) close(fd); return; }
  uint8_t *f = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (f == MAP_FAILED) return;
  Elf64_Ehdr *eh = (Elf64_Ehdr *)f;
  struct { const char *name; uint8_t *addr; size_t size; } want[] = {
    {"_ZNK8GameView20calculateSurfaceViewEv"}, {"_ZN9ReplayGui5logicEd"},
    {"SDL_AddEventWatch_REAL"}, {"SDL_AddEventWatch"}, {"SDL_GetTicksNS_REAL"}, {"SDL_GetTicksNS"},
    {"_ZN8GameView20loadGuiForControllerEv"}, {"_ZN8GameView17closeActiveWindowEb"},
    {"_ZNK26GameControllerCursorDrawer4drawER9DrawQueue13PixelPosition"},
    {"_ZNK11GameAdapter17showGuiFlyingTextERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE"},
    {"_ZNK20PlayerDamageRenderer6renderERK16RenderParameters"},
    {"_ZN16BuildingRenderer21prepareBuildingInGameEPK6PlayerRK11MapPositionR9DrawQueue"},
    {"_ZN22BlueprintChartRenderer7prepareER9DrawQueuePK6PlayerRK11MapPosition"},
    {"_ZNK12CursorDrawer4drawER9DrawQueue13PixelPosition"},
    {"_ZN11MinimapBase5paintERKN4agui10PaintEventERKNS0_5PointEPNS0_6WidgetERK11MapPosition"},
    {"_ZNK10MinimapGui10getSurfaceEv"}, {"_ZTV10MinimapGui"},
    {"_ZN11SurfaceListC2E10GuiContext"}, {"_ZN11SurfaceListD2Ev"}, {"_ZN11SurfaceList6updateEb"},  /* 17.. */
    {"_ZN11SurfaceList5logicEd"}, {"_ZN11SurfaceList11showSurfaceEPK7Surface"},
    {"_ZN11SurfaceList15openSpaceMapGuiEv"}, {"_ZN11SurfaceList29newSpacePlatformButtonClickedEv"},
    {"_ZN4agui6Widget8addFrontEPS0_"}, {"_ZN4agui6Widget10setVisibleEb"},
    {"_ZN8GameView20unloadControllerViewEv"}, {"_ZN19SpectatorController10createViewERK10GuiContext"},
    {"_ZN20SelectedInfoRenderer6updateEPK6EntityPK4Tile16DecorativeResultPK13AsteroidChunkb9NamedBoolI22CursorEntityPreviewTagE"}, /* 28.. */
    {"_ZN29RenderParametersPlayerContext4fillER16RenderParameters"},
    {"_ZNK11ReadAdapter19drawLogisticOverlayEv"}, {"_ZNK11ReadAdapter21getBuildableBlueprintEv"},
    {"_ZNK16RemoteController29fillRenderParametersShowFlagsER16RenderParameters"},
    {"_ZN20RemoteControllerView6updateEb"}, {"_ZTVN20RemoteControllerView11FrameAroundE"},  /* 33.. */
    {"_ZN15InteractionArea13setFullScreenEv"}, {"_ZN4Game13prepareRenderEv"},
    {"_ZNK13ChartRenderer28drawCursorStackVisualizationEv"},
    {"_ZNK13ChartRenderer28drawCursorStackVisualizationERK16RenderParameters"},
    {"_ZN14CursorRenderer18renderPlayerCursorERK7SurfaceRK6PlayerRK11MapPositionP6EntityR9DrawQueue"},
    {"_ZN20CoveredChunkRenderer7prepareERK16RenderParameters"},  /* 40, only read */
    {"_ZNK20RemoteControllerView17shouldShowMinimapEv"},
    {"_ZNK8GameView14getMapPositionE13PixelPosition"}, {"_ZN10InputState5inGuiEb"},   /* 42.. */
    {"_ZN14EntitySelector20deduceSelectedEntityER7SurfaceRK11MapPosition9NamedBoolI27AllowToSelectMyCharacterTagEP12LatencyStateP6Entity19EntitySelectionMode"},
    {"_ZN4GameD2Ev"}};                              /* 45 */
  enum { N = sizeof want / sizeof *want };
  uintptr_t base = 0;
  dl_iterate_phdr(main_base, &base);
  if (!memcmp(eh->e_ident, ELFMAG, SELFMAG) && eh->e_ident[EI_CLASS] == ELFCLASS64 && eh->e_shoff) {
    Elf64_Shdr *sh = (Elf64_Shdr *)(f + eh->e_shoff);
    for (int i = 0; i < eh->e_shnum; i++) {
      if (sh[i].sh_type != SHT_SYMTAB) continue;
      const char *str = (char *)f + sh[sh[i].sh_link].sh_offset;
      Elf64_Sym *sy = (Elf64_Sym *)(f + sh[i].sh_offset);
      for (size_t k = 0; k < sh[i].sh_size / sizeof *sy; k++) {
        int type = ELF64_ST_TYPE(sy[k].st_info);
        if ((type != STT_FUNC && type != STT_OBJECT) || !sy[k].st_value) continue;
        const char *n = str + sy[k].st_name;
        if (n[0] != '_' && n[0] != 'S') continue;
        for (int w = 0; w < N; w++)
          if (!want[w].addr && !strcmp(n, want[w].name)) { want[w].addr = (uint8_t *)base + sy[k].st_value; want[w].size = sy[k].st_size; }
      }
    }
  }
  munmap(f, st.st_size);
  if (!want[0].addr && !want[1].addr) return;      /* not Factorio (shell, crash reporter, ...) */

  uint8_t *view = want[0].addr, *logic = want[1].addr, *page;
  add_watch = (void *)(want[2].addr ? want[2].addr : want[3].addr);
  sdl3 = want[4].addr || want[5].addr;
  if (!view || !logic || !add_watch || !prologue_len(view) || !prologue_len(logic) || !(page = alloc_near(view))) {
    LOG("unsupported Factorio build, free camera disabled"); return;
  }
  find_surface_offsets(view, want[0].size);
  const char *s;
  if ((s = getenv("FREECAM_SPEED")) && atof(s) > 0) base_speed = atof(s);
  if ((s = getenv("FREECAM_DRAG_SCALE")) && atof(s) > 0) drag_scale = atof(s);

  uint8_t *start = page;
  orig_view = install(view, hook_view, &page);
  orig_logic = install(logic, hook_logic, &page);
  if (want[45].addr && prologue_len(want[45].addr)) orig_game_gone = install(want[45].addr, hook_game_gone, &page);
  close_window = (void *)want[7].addr;
  if (close_window && want[6].addr && prologue_len(want[6].addr))
    orig_load_gui = install(want[6].addr, hook_load_gui, &page);
  if (want[8].addr && prologue_len(want[8].addr))
    orig_pad_item = install(want[8].addr, hook_pad_item, &page);
  if (want[13].addr && prologue_len(want[13].addr))
    orig_cursor_item = install(want[13].addr, hook_cursor_item, &page);
  if (want[9].addr && prologue_len(want[9].addr))
    orig_cursor_text = install(want[9].addr, hook_cursor_text, &page);
  if (want[10].addr && prologue_len(want[10].addr))
    orig_damage_flash = install(want[10].addr, hook_damage_flash, &page);
  if (want[11].addr && prologue_len(want[11].addr))
    orig_preview = install(want[11].addr, hook_preview, &page);
  if (want[12].addr && prologue_len(want[12].addr))
    orig_chart_preview = install(want[12].addr, hook_chart_preview, &page);
  if (off_map >= 0 && want[14].addr && want[15].addr && want[16].addr &&
      prologue_len(want[14].addr) && prologue_len(want[15].addr)) {
    minimap_vt = want[16].addr + 16;               /* objects point past the vtable header */
    orig_mm_surface = install(want[15].addr, hook_mm_surface, &page);
    orig_mm_paint = install(want[14].addr, hook_mm_paint, &page);
  }
  list_ok = off_map >= 0;
  for (int i = 17; i <= 27; i++) list_ok = list_ok && want[i].addr;
  static const int hooked[] = {20, 21, 22, 23, 26};
  for (int i = 0; i < 5; i++) list_ok = list_ok && prologue_len(want[hooked[i]].addr);
  if (list_ok && find_list_layout(want[27].addr, want[27].size, want[17].addr, want[24].addr, want[21].addr)) {
    sl.ctor = (void *)want[17].addr; sl.dtor = (void *)want[18].addr; sl.update = (void *)want[19].addr;
    sl.add_front = (void *)want[24].addr; sl.set_visible = (void *)want[25].addr;
    sl.logic = install(want[20].addr, hook_list_logic, &page);
    sl.show = install(want[21].addr, hook_list_show, &page);
    sl.space_map = install(want[22].addr, hook_list_space_map, &page);
    sl.new_platform = install(want[23].addr, hook_list_new_platform, &page);
    sl.unload_view = install(want[26].addr, hook_unload_view, &page);
  } else list_ok = false;
#define CAN(i) (want[i].addr && prologue_len(want[i].addr))
  if (CAN(28)) orig_info = install(want[28].addr, hook_info, &page);
  if (orig_info && list_ok && CAN(42) && want[43].addr && want[44].addr) {
    in_gui = (void *)want[43].addr; find_entity = (void *)want[44].addr;
    orig_mouse_pos = install(want[42].addr, hook_mouse_pos, &page);
  }
  if (CAN(29) && CAN(30) && CAN(31)) {
    orig_held_overlay = install(want[30].addr, hook_held_overlay, &page);
    orig_held_blueprint = install(want[31].addr, hook_held_blueprint, &page);
    orig_fill = install(want[29].addr, hook_fill, &page);
  }
  if (want[40].addr) see_all_bit = flag_imm(want[40].addr, want[40].size < 256 ? want[40].size : 256, 0xf6, 0);
  if (want[32].addr) remote_bit = ~flag_imm(want[32].addr, want[32].size, 0x80, 4);
  if (__builtin_popcount(see_all_bit) != 1) see_all_bit = 0;
  if (__builtin_popcount(remote_bit) != 1) remote_bit = 0;
  if (remote_bit && CAN(32)) orig_remote_flags = install(want[32].addr, hook_remote_flags, &page);
  if (CAN(41)) orig_show_minimap = install(want[41].addr, hook_show_minimap, &page);
  if (CAN(39)) orig_cursor = install(want[39].addr, hook_cursor, &page);
  int ch = want[37].addr ? 37 : 38;              /* 2.1 : 2.0 */
  if (CAN(ch)) orig_chart_held = install(want[ch].addr, hook_chart_held, &page);
  if (list_ok && CAN(33) && want[34].addr && want[35].addr && want[36].addr &&
      find_frame_layout(want[27].addr, want[27].size, want[35].addr, want[36].addr, want[36].size)) {
    rv.full_screen = (void *)want[35].addr; rv.set_visible = sl.set_visible;
    rv.frame_vt = want[34].addr + 16;
    orig_remote_update = install(want[33].addr, hook_remote_update, &page);
  }
  mprotect(start, 4096, PROT_READ | PROT_EXEC);
  if (!orig_view || !orig_logic) { LOG("could not patch code, aborting"); _exit(1); }
  LOG("ready (SDL%d, surface switching %s, minimap %s, surface list %s, info on hover %s; can hide:%s%s%s%s%s%s%s%s%s%s)", sdl3 ? 3 : 2,
      off_map >= 0 ? "on" : "off", orig_mm_paint ? "follows" : "stays", list_ok ? "on" : "off", orig_mouse_pos ? "on" : "off", orig_load_gui ? " windows" : "", orig_cursor_item ? " held-item" : "",
      orig_preview ? " build-preview" : "", orig_chart_preview ? " map-preview" : "",
      orig_cursor_text ? " cursor-text" : "", orig_damage_flash ? " damage-flash" : "",
      orig_info ? " side-panel" : "", orig_fill && orig_cursor && orig_chart_held ? " hover-overlays" : "", orig_remote_update ? " remote-view-frame" : "",
      orig_fill && see_all_bit ? " fog-of-war" : "");
  if (!orig_game_gone) LOG("wait a few seconds after a replay before loading another game");
  if (!orig_show_minimap) LOG("the minimap will disappear while the player has the map open");
}
#endif
