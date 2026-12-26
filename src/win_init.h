/* Windows part of replay_freecam.c: finds the game's functions and data offsets with the factorio.pdb next
 * to factorio.exe, and installs the hooks. launcher.c loads the library before the game starts. */
#include "pdb.h"

/* Length of one position-independent instruction as used at the start of functions, or 0. */
static int insn_len(const uint8_t *p) {
  int n = 0, imm = 0;
  bool wide = false, o16 = false;
  for (; p[n] == 0x66 || p[n] == 0xf2 || p[n] == 0xf3; n++) o16 |= p[n] == 0x66;
  if ((p[n] & 0xf0) == 0x40) wide = p[n++] & 8;
  uint8_t op = p[n++];
  if (op >= 0x50 && op <= 0x5f) return n;                                     /* push, pop */
  if (op >= 0xb8 && op <= 0xbf) return n + (wide ? 8 : o16 ? 2 : 4);          /* mov r,imm */
  if (op == 0x0f) {
    op = p[n++];
    if (!(op == 0x10 || op == 0x11 || op == 0x28 || op == 0x29 || op == 0x57 || op == 0x6f || op == 0x7f ||
          op == 0xb6 || op == 0xb7 || op == 0x1f)) return 0;                  /* sse moves, xorps, movzx, nop */
  } else if (op == 0x80 || op == 0x83 || op == 0xc6) imm = 1;
  else if (op == 0x81 || op == 0xc7) imm = o16 ? 2 : 4;
  else if (!((op < 0x40 && (op & 7) < 4) || op == 0x63 || op == 0x84 || op == 0x85 || (op >= 0x88 && op <= 0x8b) || op == 0x8d))
    return 0;
  int mod = p[n] >> 6, rm = p[n] & 7;
  n++;
  if (mod == 0 && rm == 5) return 0;                                          /* relative to the instruction */
  if (mod != 3 && rm == 4) { if (mod == 0 && (p[n] & 7) == 5) n += 4; n++; }
  return n + (mod == 1 ? 1 : mod == 2 ? 4 : 0) + imm;
}
static int prologue_len(const uint8_t *p) {
  int n = 0;
  while (n < 5) { int k = insn_len(p + n); if (!k) return 0; n += k; }
  return n;
}
static uint8_t *put_jmp_abs(uint8_t *p, const void *to) {
  static const uint8_t op[6] = {0xff, 0x25, 0, 0, 0, 0};                      /* jmp [rip+0] */
  memcpy(p, op, 6); memcpy(p + 6, &to, 8); return p + 14;
}
/* stub page (near the target): [trampoline: prologue + jmp back][jmp to hook] ... */
static void *install(uint8_t *fn, void *hook, uint8_t **page) {
  int n = prologue_len(fn);
  uint8_t *tr = *page, *p = tr, patch[32];
  memcpy(p, fn, n); p = put_jmp_abs(p + n, fn + n);
  int32_t rel = (int32_t)(p - (fn + 5));
  *page = put_jmp_abs(p, hook);
  memset(patch, 0x90, sizeof patch);
  patch[0] = 0xe9; memcpy(patch + 1, &rel, 4);
  DWORD old;
  if (!VirtualProtect(fn, n, PAGE_EXECUTE_READWRITE, &old)) return NULL;
  memcpy(fn, patch, n);
  VirtualProtect(fn, n, old, &old);
  FlushInstructionCache(GetCurrentProcess(), fn, n);
  return tr;
}
static uint8_t *alloc_near(uint8_t *target) {
  for (intptr_t d = 1 << 20; d < 0x70000000; d += 1 << 20)
    for (int s = -1; s <= 1; s += 2) {
      uint8_t *p = VirtualAlloc((void *)(((uintptr_t)target + s * d) & ~(uintptr_t)0xffff), 4096,
                                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
      if (p) return p;
    }
  return NULL;
}

enum { F_VIEW, F_LOGIC, F_WATCH, F_WATCH_REAL, F_TICKSNS, F_TICKSNS_REAL, F_LOAD_GUI, F_CLOSE_WINDOW, F_PAD_ITEM,
       F_CURSOR_ITEM, F_CURSOR_TEXT, F_DAMAGE, F_PREVIEW, F_CHART_PREVIEW, F_MM_PAINT, F_MM_SURFACE, F_MM_VT,
       F_L_CTOR, F_L_DTOR, F_L_UPDATE, F_L_LOGIC, F_L_SHOW, F_L_MAP, F_L_NEW, F_ADD_FRONT, F_SET_VISIBLE, F_UNLOAD,
       F_INFO, F_MOUSE_POS, F_IN_GUI, F_FIND_ENTITY, F_FILL, F_HELD_OVERLAY, F_HELD_BLUEPRINT, F_REMOTE_FLAGS,
       F_REMOTE_UPDATE, F_FRAME_VT, F_FULL_SCREEN, F_CHART, F_PUSH_EVENT, F_CURSOR, F_SHOW_MINIMAP, F_GAME_GONE,
       F_UPDATE, F_DANGLING, F_N };
static PdbSym fn[F_N] = {
  [F_VIEW] = {"?calculateAndCacheSurfaceView@GameView@@AEAA?AVSurfaceView@@XZ"},
  [F_LOGIC] = {"?logic@ReplayGui@@UEAAXN@Z"},
  [F_WATCH] = {"SDL_AddEventWatch"}, [F_WATCH_REAL] = {"SDL_AddEventWatch_REAL"},
  [F_TICKSNS] = {"SDL_GetTicksNS"}, [F_TICKSNS_REAL] = {"SDL_GetTicksNS_REAL"},
  [F_LOAD_GUI] = {"?loadGuiForController@GameView@@QEAAXXZ"},
  [F_CLOSE_WINDOW] = {"?closeActiveWindow@GameView@@QEAAX_N@Z"},
  [F_PAD_ITEM] = {"?draw@GameControllerCursorDrawer@@UEBAXAEAVDrawQueue@@VPixelPosition@@@Z"},
  [F_CURSOR_ITEM] = {"?draw@CursorDrawer@@UEBAXAEAVDrawQueue@@VPixelPosition@@@Z"},
  [F_CURSOR_TEXT] = {"?showGuiFlyingText@GameAdapter@@UEBAXAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@@Z"},
  [F_DAMAGE] = {"?render@PlayerDamageRenderer@@UEBAIAEBVRenderParameters@@@Z"},
  [F_PREVIEW] = {"?prepareBuildingInGame@BuildingRenderer@@AEAA?AW4ItemToBuildDrawnType@@PEBVPlayer@@AEBVMapPosition@@AEAVDrawQueue@@@Z"},
  [F_CHART_PREVIEW] = {"?prepare@BlueprintChartRenderer@@QEAAXAEAVDrawQueue@@PEBVPlayer@@AEBVMapPosition@@@Z"},
  [F_MM_PAINT] = {"?paint@MinimapBase@@QEAAXAEBVPaintEvent@agui@@AEBVPoint@3@PEAVWidget@3@AEBVMapPosition@@@Z"},
  [F_MM_SURFACE] = {"?getSurface@MinimapGui@@UEBAPEBVSurface@@XZ"},
  [F_MM_VT] = {"??_7MinimapGui@@6BMinimapBase@@@"},
  [F_L_CTOR] = {"??0SurfaceList@@QEAA@VGuiContext@@@Z"}, [F_L_DTOR] = {"??_GSurfaceList@@UEAAPEAXI@Z"},
  [F_L_UPDATE] = {"?update@SurfaceList@@QEAAX_N@Z"}, [F_L_LOGIC] = {"?logic@SurfaceList@@UEAAXN@Z"},
  [F_L_SHOW] = {"?showSurface@SurfaceList@@AEAAXPEBVSurface@@@Z"},
  [F_L_MAP] = {"?openSpaceMapGui@SurfaceList@@QEAAXXZ"},
  [F_L_NEW] = {"?newSpacePlatformButtonClicked@SurfaceList@@QEAAXXZ"},
  [F_ADD_FRONT] = {"?addFront@Widget@agui@@UEAAXPEAV12@@Z"}, [F_SET_VISIBLE] = {"?setVisible@Widget@agui@@QEAAX_N@Z"},
  [F_UNLOAD] = {"?unloadControllerView@GameView@@QEAAXXZ"},
  [F_INFO] = {"?update@SelectedInfoRenderer@@QEAAXPEBVEntity@@PEBVTile@@UDecorativeResult@@PEBVAsteroidChunk@@_NV?$NamedBool@VCursorEntityPreviewTag@@@@@Z"},
  [F_MOUSE_POS] = {"?getMapPosition@GameView@@QEBA?AVMapPosition@@VPixelPosition@@@Z"},
  [F_IN_GUI] = {"?inGui@InputState@@SA_N_N@Z"},
  [F_FIND_ENTITY] = {"?deduceSelectedEntity@EntitySelector@@QEAAPEAVEntity@@AEAVSurface@@AEBVMapPosition@@V?$NamedBool@VAllowToSelectMyCharacterTag@@@@PEAVLatencyState@@PEAV2@W4EntitySelectionMode@@@Z"},
  [F_FILL] = {"?fill@RenderParametersPlayerContext@@QEAAXAEAVRenderParameters@@@Z"},
  [F_HELD_OVERLAY] = {"?drawLogisticOverlay@ReadAdapter@@QEBA_NXZ"},
  [F_HELD_BLUEPRINT] = {"?getBuildableBlueprint@ReadAdapter@@QEBAPEBVBlueprint@@XZ"},
  [F_REMOTE_FLAGS] = {"?fillRenderParametersShowFlags@RemoteController@@UEBAXAEAVRenderParameters@@@Z"},
  [F_REMOTE_UPDATE] = {"?update@RemoteControllerView@@UEAAX_N@Z"},
  [F_FRAME_VT] = {"??_7FrameAround@RemoteControllerView@@6B@"},
  [F_FULL_SCREEN] = {"?setFullScreen@InteractionArea@@QEAAXXZ"},
  [F_CHART] = {"?prepare@ChartRenderer@@UEAAXAEBVRenderParameters@@@Z"},
  [F_PUSH_EVENT] = {"SDL_PushEvent"},
  [F_CURSOR] = {"?renderPlayerCursor@CursorRenderer@@SAXAEBVSurface@@AEBVPlayer@@AEBVMapPosition@@PEAVEntity@@AEAVDrawQueue@@@Z"},
  [F_UPDATE] = {"?update@GameView@@QEAAX_N@Z"}, [F_DANGLING] = {"?removeDanglingWindow@GameView@@QEAAXXZ"},
  [F_GAME_GONE] = {"??1Game@@QEAA@XZ"},
  [F_SHOW_MINIMAP] = {"?shouldShowMinimap@RemoteControllerView@@UEBA_NXZ"},
};
enum { M_REPLAY_GAME, M_GAME, M_PLAYER, M_CACHED, M_AREA, M_LISTS, M_MAP, M_FLAGS, M_SURFACES, M_SHOWN, M_VIEW, M_ZOOM,
       M_SHOW_FLAGS, M_SEE_ALL, M_NO_FOG, M_HELD, M_HOVERED, M_FRAME, M_SELECTOR, M_CHART_PARAMS, M_SHOW_HELD, M_RENDERER, M_INFO, M_N };
static PdbMember mb[M_N] = {
  [M_REPLAY_GAME] = {"ReplayGui", "game"}, [M_GAME] = {"GameView", "game"}, [M_PLAYER] = {"GameView", "player"},
  [M_CACHED] = {"GameView", "cachedSurfaceView"}, [M_AREA] = {"GameView", "interactionArea"},
  [M_LISTS] = {"GameView", "surfaceListContainer"}, [M_MAP] = {"Game", "map"}, [M_FLAGS] = {"Game", "gameViewFlags"},
  [M_SURFACES] = {"Map", "surfaces"}, [M_SHOWN] = {"SurfaceList", "lastViewedSurface"},
  [M_VIEW] = {"SurfaceView", "surfaceViewData"}, [M_ZOOM] = {"SurfaceViewData", "zoomData"},
  [M_SHOW_FLAGS] = {"RenderParameters", "flags"},
  [M_SEE_ALL] = {"RenderParameters::Flags::Enum", "ShowZoomToWorldOutsideCoverage"},
  [M_NO_FOG] = {"RenderParameters::Flags::Enum", "HideFogOfWar"},
  [M_HELD] = {"RenderParametersPlayerContext", "showElectricityInfo"},
  [M_HOVERED] = {"RenderParametersPlayerContext", "selectedEntity"},
  [M_FRAME] = {"RemoteControllerView", "interactionAreaHolder"},
  [M_SELECTOR] = {"EntitySelector", "player"},
  [M_CHART_PARAMS] = {"RenderParameters", "chartRenderParameters"},
  [M_RENDERER] = {"GameView", "renderer"}, [M_INFO] = {"GameRenderer", "selectedInfoRenderer"},
  [M_SHOW_HELD] = {"ChartRenderParameters", "showCursorStackVisualization"},
};

/* The destructor by itself does not always exist, but this one does: with 0 it leaves the memory alone. */
static void *(*list_deleting_dtor)(void *, unsigned);
static void list_dtor(void *l) { list_deleting_dtor(l, 0); }

/* Factorio 2.0 does not contain SDL_AddEventWatch. There, look at events where SDL adds them to its queue,
 * which is also where it would call the watch. */
static int (*orig_push_event)(uint8_t *);
static int hook_push_event(uint8_t *e) { on_event(NULL, e); return orig_push_event(e); }
static void no_watch(int (*f)(void *, const uint8_t *), void *ud) { (void)f; (void)ud; }

/* In 2.0 the compiler put a copy of SelectedInfoRenderer::update (side panel) into GameView::update, so
 * hook_info is not called there. That copy is skipped when GameRenderer.selectedInfoRenderer is empty. So
 * empty it in removeDanglingWindow, which is called right before, and afterwards update the panel here. */
static void **info_holder, *info;
static bool in_update;
static void (*orig_update)(void *, bool), (*orig_dangling)(void *);
static void hook_dangling(void *gv) {
  orig_dangling(gv);
  if (!in_update || info || gv != replay_gv || !hide_now()) return;
  uint8_t *renderer = *(uint8_t **)((uint8_t *)gv + mb[M_RENDERER].off);
  if (!renderer) return;
  info_holder = (void **)(renderer + mb[M_INFO].off);
  info = *info_holder;
  *info_holder = NULL;
}
static void hook_update(void *gv, bool b) {
  bool outer = in_update;
  in_update = gv == replay_gv;
  orig_update(gv, b);
  in_update = outer;
  if (!info || gv != replay_gv) return;
  void *self = info;
  *info_holder = self;
  info = NULL;
  hook_info(self, NULL, NULL, (Decorative){{0}}, NULL, false, 0);
}
static bool calls(const uint8_t *from, int size, const uint8_t *target) {
  for (int i = 0; i < size; i++) if (from[i] == 0xe8 && from + i + 5 + *(const int32_t *)(from + i + 1) == target) return true;
  return false;
}

static bool read_pdb(HMODULE exe) {
  wchar_t path[32768];
  DWORD n = GetModuleFileNameW(exe, path, 32760);
  if (n < 4 || n >= 32760) return false;
  wcscpy(path + n - 4, L".pdb");
  HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) { LOG("cannot open factorio.pdb, which should be next to factorio.exe"); return false; }
  LARGE_INTEGER size; GetFileSizeEx(h, &size);
  HANDLE map = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
  const uint8_t *f = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : NULL;
  Pdb p = {0};
  uint8_t guid[16], *base = (uint8_t *)exe;
  bool ok = f && pdb_open(&p, f, size.QuadPart) && pdb_guid(&p, guid), same = false;
  if (ok) {                                      /* is it the pdb of this very .exe? */
    IMAGE_NT_HEADERS *nt = (void *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    IMAGE_DEBUG_DIRECTORY *d = (void *)(base + dd.VirtualAddress);
    for (DWORD i = 0; i < dd.Size / sizeof *d; i++)
      if (d[i].Type == IMAGE_DEBUG_TYPE_CODEVIEW && !memcmp(base + d[i].AddressOfRawData, "RSDS", 4))
        same = !memcmp(base + d[i].AddressOfRawData + 4, guid, 16);
  }
  if (!ok) LOG("factorio.pdb is damaged or has an unknown format");
  else if (!same) { LOG("factorio.pdb belongs to another version than factorio.exe"); ok = false; }
  else if (!(ok = pdb_symbols(&p, fn, F_N) && pdb_types(&p, mb, M_N))) LOG("cannot read factorio.pdb");
  free(p.dir);
  if (f) UnmapViewOfFile(f);
  if (map) CloseHandle(map);
  CloseHandle(h);
  return ok;
}

static bool init(void) {
  HMODULE exe = GetModuleHandleW(NULL);
  if (!read_pdb(exe)) return false;
#define AT(i) ((uint8_t *)exe + fn[i].rva)
#define HAS(i) (fn[i].rva != 0)
#define CAN(i) (HAS(i) && !fn[i].shared && prologue_len(AT(i)))
#define OFF(i) (mb[i].off)
#define HOOK(orig, i, hook) (*(void **)&(orig) = install(AT(i), (void *)(hook), &page))
  int watch = HAS(F_WATCH_REAL) ? F_WATCH_REAL : F_WATCH;
  uint8_t *page = NULL;
  if (!CAN(F_VIEW) || !CAN(F_LOGIC) || !(HAS(watch) || CAN(F_PUSH_EVENT)) || OFF(M_REPLAY_GAME) < 0 || OFF(M_CACHED) < 0 || OFF(M_GAME) < 32 ||
      OFF(M_GAME) > 80 || OFF(M_PLAYER) != OFF(M_GAME) + 8 || OFF(M_VIEW) != 8 || OFF(M_ZOOM) != 8 ||
      !(page = alloc_near(AT(F_VIEW)))) {
    LOG("unsupported Factorio version, free camera disabled"); return false;
  }
  uint8_t *start = page;
  sdl3 = HAS(F_TICKSNS) || HAS(F_TICKSNS_REAL);
  if (HAS(watch)) add_watch = (void *)AT(watch);
  else { add_watch = no_watch; HOOK(orig_push_event, F_PUSH_EVENT, hook_push_event); }
  off_replay_game = OFF(M_REPLAY_GAME); off_cached_view = OFF(M_CACHED);
  if (OFF(M_MAP) > 0 && OFF(M_SURFACES) > 0) { off_map = OFF(M_MAP); off_surf_begin = OFF(M_SURFACES); }
  const char *s;
  if ((s = getenv("FREECAM_SPEED")) && atof(s) > 0) base_speed = atof(s);
  if ((s = getenv("FREECAM_DRAG_SCALE")) && atof(s) > 0) drag_scale = atof(s);

  HOOK(orig_view, F_VIEW, hook_view);
  HOOK(orig_logic, F_LOGIC, hook_logic);
  if (CAN(F_GAME_GONE)) HOOK(orig_game_gone, F_GAME_GONE, hook_game_gone);
  close_window = (void *)AT(F_CLOSE_WINDOW);
  if (HAS(F_CLOSE_WINDOW) && CAN(F_LOAD_GUI)) HOOK(orig_load_gui, F_LOAD_GUI, hook_load_gui);
  if (CAN(F_PAD_ITEM)) HOOK(orig_pad_item, F_PAD_ITEM, hook_pad_item);
  if (CAN(F_CURSOR_ITEM)) HOOK(orig_cursor_item, F_CURSOR_ITEM, hook_cursor_item);
  if (CAN(F_CURSOR_TEXT)) HOOK(orig_cursor_text, F_CURSOR_TEXT, hook_cursor_text);
  if (CAN(F_DAMAGE)) HOOK(orig_damage_flash, F_DAMAGE, hook_damage_flash);
  if (CAN(F_PREVIEW)) HOOK(orig_preview, F_PREVIEW, hook_preview);
  if (CAN(F_CHART_PREVIEW)) HOOK(orig_chart_preview, F_CHART_PREVIEW, hook_chart_preview);
  if (off_map >= 0 && CAN(F_MM_PAINT) && CAN(F_MM_SURFACE) && HAS(F_MM_VT)) {
    minimap_vt = AT(F_MM_VT);
    HOOK(orig_mm_surface, F_MM_SURFACE, hook_mm_surface);
    HOOK(orig_mm_paint, F_MM_PAINT, hook_mm_paint);
  }
  sl.set_visible = (void *)AT(F_SET_VISIBLE);
  list_ok = off_map >= 0 && HAS(F_L_CTOR) && HAS(F_L_DTOR) && HAS(F_L_UPDATE) && HAS(F_ADD_FRONT) && HAS(F_SET_VISIBLE) &&
            CAN(F_L_LOGIC) && CAN(F_L_SHOW) && CAN(F_L_MAP) && CAN(F_L_NEW) && CAN(F_UNLOAD) &&
            OFF(M_LISTS) > 0 && OFF(M_SHOWN) > 0 && mb[M_SHOWN].size && mb[M_SHOWN].size <= LIST_ALLOC;
  if (list_ok) {
    sl.ctor = (void *)AT(F_L_CTOR); sl.dtor = list_dtor; list_deleting_dtor = (void *)AT(F_L_DTOR); sl.update = (void *)AT(F_L_UPDATE);
    sl.add_front = (void *)AT(F_ADD_FRONT);
    sl.off_parent = OFF(M_LISTS); sl.off_shown = OFF(M_SHOWN); sl.ctx_by_ref = true;
    HOOK(sl.logic, F_L_LOGIC, hook_list_logic);
    HOOK(sl.show, F_L_SHOW, hook_list_show);
    HOOK(sl.space_map, F_L_MAP, hook_list_space_map);
    HOOK(sl.new_platform, F_L_NEW, hook_list_new_platform);
    HOOK(sl.unload_view, F_UNLOAD, hook_unload_view);
  }
  if (CAN(F_INFO)) HOOK(orig_info, F_INFO, hook_info);
  if (orig_info && list_ok && CAN(F_MOUSE_POS) && HAS(F_IN_GUI) && HAS(F_FIND_ENTITY) && mb[M_SELECTOR].size && mb[M_SELECTOR].size <= 512) {
    in_gui = (void *)AT(F_IN_GUI); find_entity = (void *)AT(F_FIND_ENTITY);
    HOOK(orig_mouse_pos, F_MOUSE_POS, hook_mouse_pos);
  }
  if (orig_info && CAN(F_UPDATE) && CAN(F_DANGLING) && OFF(M_RENDERER) > 0 && OFF(M_INFO) > 0 && !calls(AT(F_UPDATE), 0x2000, AT(F_INFO))) {
    HOOK(orig_dangling, F_DANGLING, hook_dangling);
    HOOK(orig_update, F_UPDATE, hook_update);
  }
  int sf = OFF(M_SHOW_FLAGS);
  if (sf > 0 && OFF(M_SEE_ALL) >= 16 && OFF(M_SEE_ALL) < 24 && OFF(M_NO_FOG) >= 16 && OFF(M_NO_FOG) < 24) {
    show_flags = sf + 2; see_all_bit = 1 << (OFF(M_SEE_ALL) - 16); remote_bit = 1 << (OFF(M_NO_FOG) - 16);
    if (CAN(F_REMOTE_FLAGS)) HOOK(orig_remote_flags, F_REMOTE_FLAGS, hook_remote_flags);
  }
  if (CAN(F_FILL) && CAN(F_HELD_OVERLAY) && CAN(F_HELD_BLUEPRINT) && OFF(M_HELD) == 8 && OFF(M_HOVERED) == 0x60) {
    HOOK(orig_held_overlay, F_HELD_OVERLAY, hook_held_overlay);
    HOOK(orig_held_blueprint, F_HELD_BLUEPRINT, hook_held_blueprint);
    HOOK(orig_fill, F_FILL, hook_fill);
  }
  if (CAN(F_SHOW_MINIMAP)) HOOK(orig_show_minimap, F_SHOW_MINIMAP, hook_show_minimap);
  if (CAN(F_CURSOR)) HOOK(orig_cursor, F_CURSOR, hook_cursor);
  if (CAN(F_CHART) && OFF(M_CHART_PARAMS) > 0 && OFF(M_SHOW_HELD) >= 0) {
    off_show_held = OFF(M_CHART_PARAMS) + OFF(M_SHOW_HELD);
    HOOK(orig_chart, F_CHART, hook_chart);
  }
  if (list_ok && CAN(F_REMOTE_UPDATE) && HAS(F_FRAME_VT) && HAS(F_FULL_SCREEN) && OFF(M_AREA) > 0 && OFF(M_FLAGS) > 0 && OFF(M_FRAME) > 0) {
    rv.full_screen = (void *)AT(F_FULL_SCREEN); rv.set_visible = sl.set_visible;
    rv.off_area = OFF(M_AREA); rv.off_flags = OFF(M_FLAGS); rv.frame_vt = AT(F_FRAME_VT);
    HOOK(orig_remote_update, F_REMOTE_UPDATE, hook_remote_update);
  }
  DWORD old;
  VirtualProtect(start, 4096, PAGE_EXECUTE_READ, &old);
  if (!orig_view || !orig_logic) { LOG("could not patch the game in memory, free camera disabled"); return false; }
  LOG("ready (SDL%d, surface switching %s, minimap %s, surface list %s, info on hover %s; can hide:%s%s%s%s%s%s%s%s%s%s)",
      sdl3 ? 3 : 2, off_map >= 0 ? "on" : "off", orig_mm_paint ? "follows" : "stays", list_ok ? "on" : "off",
      orig_mouse_pos ? "on" : "off", orig_load_gui ? " windows" : "", orig_cursor_item ? " held-item" : "",
      orig_preview ? " build-preview" : "", orig_chart_preview ? " map-preview" : "",
      orig_cursor_text ? " cursor-text" : "", orig_damage_flash ? " damage-flash" : "", orig_info ? " side-panel" : "",
      orig_fill && orig_cursor && orig_chart ? " hover-overlays" : "", orig_remote_update ? " remote-view-frame" : "",
      orig_fill && see_all_bit ? " fog-of-war" : "");
  for (int i = 0; i < F_N; i++)
    if (!HAS(i) && i != F_WATCH && i != F_WATCH_REAL && i != F_TICKSNS && i != F_TICKSNS_REAL && i != F_PUSH_EVENT)
      LOG("note: not found: %s", fn[i].name);
  return true;
}

#include "seek/win_seek.h"
void seek_init(void);

/* The log is next to this library; launcher.c reads the first lines to see whether it worked. */
__attribute__((noinline)) static void attach(HINSTANCE self) {
  wchar_t path[32768];
  DWORD n = GetModuleFileNameW(self, path, 32760);
  if (n > 4 && n < 32760) { wcscpy(path + n - 4, L".log"); logfile = _wfopen(path, L"w"); }
  if (init()) seek_init();                                        /* on failure the game just runs without free camera */
}
/* Called for every thread of the game too: DisableThreadLibraryCalls does nothing for a library with thread-local storage. Some of these threads have
 * a very small stack (of the NVIDIA driver, for example), so nothing large may be here: that would crash the game when it starts. */
BOOL WINAPI DllMain(HINSTANCE self, DWORD why, LPVOID unused) {
  (void)unused;
  if (why == DLL_PROCESS_ATTACH) attach(self);
  return TRUE;
}
