// Finds what jump.cpp needs in this version of the Windows game: everything has a name in factorio.pdb. Same members as in layout.h.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <windows.h>
#include "join.h"
extern "C" {                                     // in win_seek.h, which is compiled as part of the free camera
bool seek_pdb(const char *const *names, uint8_t **at, bool *shared, int n, const char *const (*members)[2], int *off, int m);
void *seek_hook(uint8_t *fn, void *to);          // returns the original, or null
void seek_log(const char *line);
extern int freecam_keep_view;
}
struct Fn { uint8_t *p = nullptr; size_t size = 0; bool shared = false; explicit operator bool() const { return p; } };
struct Layout {
  std::string error; bool sdl3 = false, picture_of_game = false;
  Fn process, load_replay, scenario_dtor, op_new, op_delete, to_main_menu, push_state, save_as, signal, post_update, update_input, update_handler,
     update_step, load_factory, logic, prepare, fill_rect, text_lines, text_width, scaled, run_replay, clean_garbage, connect, select_player, set_index, global, vt_ingame, vt_input,
     vt_replay_gui, gui, premultiply, ticks_ns, ticks_ns2, join, start_text, text_active, focus, save_picture, sprite, sprite_dtor, sprite_load, package_path, draw_image, vt_image,
     loading_box,                                            // to play on from a moment of the replay; not important
     set_volume, get_volume, is_muted, vt_sound, vt_cutscene, vt_cutscene2;      // the last six: the master volume and the intro, not important; the seven before: pictures, not important; the three before: SDL 3, not important
  int row_value; int join_reset = 0, synchronised;              // the instruction, see join.h, and its length
  int g_scenario, g_paths, p_temp, g_garbage, scenario_size, s_game, s_input, s_flag_if = -1, s_flag = -1, game_handler, game_speed, game_map,
      m_tick, speed_paused, speed_value, gui_game, gui_label, label_style_at, game_player, map_players, gui_players, g_settings, quick_rows, i_end, r_queue, style_font, style_parent,
      gui_graphics, graphics_queue, graphics_offset, loading_box_size, m_paused, paused_flag, paused_ticks, s_autosave, s_force_autosave, app_states, m_command_used, g_auth, auth_name, player_name;      // the last eleven: not important
  template <class F> F as(const Fn &f) const { return (F)f.p; }
  bool can_borrow_name() const { return g_auth > 0 && auth_name > 0 && player_name > 0; }
  bool can_play() const { return loading_box && !loading_box.shared && loading_box_size > 0 && m_paused > 0 && paused_flag > 0 && paused_ticks > 0 && s_autosave > 0 && s_force_autosave > 0 && app_states > 0 && m_command_used > 0 && update_step && load_factory; }
  bool fail(const char *what) { error = what; return false; }

  bool init() {
    struct { const char *name; Fn *f; } fns[] = {
      {"?process@InGame@@UEAAXPEAVAppManager@@@Z", &process}, {"?loadReplayFactory@Scenario@@SAPEAV1@AEBUPath@Filesystem@@0@Z", &load_replay},
      {"??1Scenario@@QEAA@XZ", &scenario_dtor}, {"??2@YAPEAX_K@Z", &op_new}, {"??3@YAXPEAX_K@Z", &op_delete},
      {"?popStateToMainMenu@AppManager@@AEAAXXZ", &to_main_menu}, {"?pushState@AppManager@@QEAAXPEAVAppManagerState@@@Z", &push_state},
      {"?saveAs@Scenario@@QEAAXAEBUPath@Filesystem@@_NPEAVProgressObserver@@@Z", &save_as}, {"??R?$Signal@$$V@@QEAAXXZ", &signal},
      {"?postUpdate@Game@@QEAAXXZ", &post_update}, {"?updateInputSource@Game@@QEAAXV?$function@$$A6AXXZ@std@@@Z", &update_input},
      {"?update@GameActionHandler@@QEAAXV?$function@$$A6AXXZ@std@@@Z", &update_handler}, {"?updateStep@Scenario@@QEAAXXZ", &update_step},
      {"?loadFactory@Scenario@@SAPEAV1@VMapInterface@@PEBUPath@Filesystem@@AEBU34@VScenarioExecutionContext@@W4LoadType@@PEAVMapDeserialiser@@W4InputType@@PEAVInputSource@@PEAVMultiplayerManagerBase@@PEAVProgressObserver@@_NPEAVInputListener@@@Z", &load_factory},
      {"?logic@ReplayGui@@UEAAXN@Z", &logic}, {"?prepare@GuiRenderer@@QEAAXXZ", &prepare},
      {"?drawFilledRectangle@GuiGraphics@@UEAAXAEBVRectangle@agui@@AEBVColor@3@@Z", &fill_rect},
      {"?drawTextLines@GuiGraphics@@UEAAXAEBVPoint@agui@@V?$basic_string_view@DU?$char_traits@D@std@@@std@@AEBVColor@3@PEBVFont@3@W4RichTextSetting@3@W4HorizontalAlign@3@@Z", &text_lines},
      {"?getTextWidth@WrappedFont@@UEBAHV?$basic_string_view@DU?$char_traits@D@std@@@std@@W4RichTextSetting@agui@@N@Z", &text_width},
      {"?getScaled@GuiConstants@@YANN@Z", &scaled}, {"?runReplay@MainTasks@@SAHAEBVParsedOptions@@@Z", &run_replay},
      {"?cleanGarbage@GarbageCollector@@QEAAXXZ", &clean_garbage}, {"?connectToPlayer@Game@@QEAAXPEAVPlayer@@_N@Z", &connect},
      {"?updateSelectedPlayer@ReplayGui@@AEAAXXZ", &select_player}, {"?setSelectedIndex@DropDown@agui@@UEAAXH@Z", &set_index},
      {"?global@@3PEAVGlobalContext@@EA", &global}, {"??_7InGame@@6B@", &vt_ingame}, {"??_7ReplayInputSource@@6B@", &vt_input},
      {"??_7ReplayGui@@6B@", &vt_replay_gui}, {"?instance@Gui@agui@@2PEAV12@EA", &gui}, {"?premultiplyAlpha@Color@agui@@0_NA", &premultiply},
      {"?onPlayerJoinGame@BlueprintLibrary@@QEAAXPEAVPlayer@@W4SynchronizeRule@1@@Z", &join}, {"SDL_GetTicksNS_REAL", &ticks_ns}, {"SDL_GetTicksNS", &ticks_ns2},
      {"SDL_StartTextInput_REAL", &start_text}, {"SDL_TextInputActive_REAL", &text_active}, {"SDL_GetKeyboardFocus_REAL", &focus},
      {"?savePreviewPicture@Scenario@@QEAAXAEBUPath@Filesystem@@PEAVPlayer@@@Z", &save_picture}, {"??0Sprite@@QEAA@XZ", &sprite}, {"?load@Sprite@@QEAAXAEBVPackagePath@@AEBVBitmapOptions@@@Z", &sprite_load}, {"??0PackagePath@@QEAA@$$QEAUPath@Filesystem@@@Z", &package_path}, {"??1Sprite@@QEAA@XZ", &sprite_dtor},
      {"?drawScaledImageRegion@GuiGraphics@@UEAAXPEBVImage@agui@@AEBVPoint@3@AEBVDimension@3@AEBVRectangle@3@AEBMV?$NamedBool@VInvertColorsTag@@@@@Z", &draw_image}, {"??_7GuiImage@@6B@", &vt_image},
      {"??0InLoadingGameBox@@QEAA@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@AEBUPath@Filesystem@@W4LoadType@@_NV?$NamedBool@VDoSpaceAgeFixUpTag@@@@@Z", &loading_box},
      {"?setMasterVolume@SoundInterfaceSDL@@UEAAXM_N@Z", &set_volume}, {"?getMasterVolume@SoundInterfaceSDL@@UEBAMXZ", &get_volume}, {"?isMasterMuted@SoundInterfaceSDL@@UEBA_NXZ", &is_muted}, {"??_7SoundInterfaceSDL@@6B@", &vt_sound}, {"??_7CutsceneController@@6BTargetable@@@", &vt_cutscene}, {"??_7CutsceneController@@6BPostTransferNotifiable@@@", &vt_cutscene2}};
    struct { const char *m[2]; int *off; } mbs[] = {
      {{"GlobalContext", "scenario"}, &g_scenario}, {{"GlobalContext", "paths"}, &g_paths}, {{"Paths", "temp"}, &p_temp},
      {{"GlobalContext", "garbageCollector"}, &g_garbage}, {{"Scenario", nullptr}, &scenario_size}, {{"Scenario", "game"}, &s_game},
      {{"Scenario", "replayInputSource"}, &s_input}, {{"Game", "replaySpeed"}, &game_speed}, {{"Game", "map"}, &game_map},
      {{"Map", "updateTick"}, &m_tick}, {{"GameSpeed", "paused"}, &speed_paused}, {{"GameSpeed", "speed"}, &speed_value},
      {{"ReplayGui", "game"}, &gui_game}, {{"ReplayGui", "currentSpeedInfo"}, &gui_label}, {{"ReplayGui", "playerDropDown"}, &gui_players}, {{"agui::Label", "style"}, &label_style_at},
      {{"Game", "localPlayer"}, &game_player}, {{"Map", "players"}, &map_players}, {{"GlobalContext", "interfaceSettings"}, &g_settings}, {{"InterfaceSettings", "activeQuickBars"}, &quick_rows}, {{"StorageConfigItem<unsigned char>", "value"}, &row_value}, {{"ReplayInputSource", "endTick"}, &i_end},
      {{"GuiRenderer", "drawQueue"}, &r_queue}, {{"agui::LabelStyle", "font"}, &style_font}, {{"agui::Style", "parent"}, &style_parent},
      {{"agui::Gui", "graphicsContext"}, &gui_graphics}, {{"GuiGraphics", "drawQueue"}, &graphics_queue}, {{"agui::Graphics", "offset"}, &graphics_offset},
      {{"BlueprintShelf", "synchronised"}, &synchronised}, {{"Game", "gameActionHandler"}, &game_handler},
      {{"InLoadingGameBox", nullptr}, &loading_box_size}, {{"Map", "entityUpdatePausedState"}, &m_paused}, {{"EntityUpdatePausedState", "pausedSetting"}, &paused_flag}, {{"EntityUpdatePausedState", "ticksToRun"}, &paused_ticks}, {{"Scenario", "autosaveIndex"}, &s_autosave}, {{"Scenario", "forceAutosave"}, &s_force_autosave}, {{"AppManager", "stateStack"}, &app_states}, {{"Map", "consoleCommandUsed"}, &m_command_used},
      {{"GlobalContext", "authServerConnector"}, &g_auth}, {{"AuthServerConnectorInterface", "username"}, &auth_name}, {{"Player", "username"}, &player_name}};
    const int n = sizeof fns / sizeof *fns, m = sizeof mbs / sizeof *mbs;
    const char *names[n], *members[m][2]; uint8_t *at[n] = {}; bool shared[n] = {}; int off[m];
    for (int i = 0; i < n; i++) names[i] = fns[i].name;
    for (int i = 0; i < m; i++) members[i][0] = mbs[i].m[0], members[i][1] = mbs[i].m[1];
    if (!seek_pdb(names, at, shared, n, members, off, m)) return fail("cannot read factorio.pdb");
    for (int i = 0; i < n; i++) {
      Fn *f = fns[i].f; f->p = at[i]; f->shared = shared[i];
      if (!f->p && f != &loading_box && f != &load_factory && f != &start_text && f != &text_active && f != &focus && f != &update_input && f != &update_handler && f != &ticks_ns && f != &ticks_ns2 && f != &save_picture && f != &set_volume && f != &get_volume && f != &is_muted && f != &vt_sound && f != &vt_cutscene && f != &vt_cutscene2 && f != &sprite && f != &sprite_dtor && f != &sprite_load && f != &package_path && f != &draw_image && f != &vt_image) { error = std::string("no ") + names[i]; return false; }
    }
    for (int i = 0; i < m; i++) {
      *mbs[i].off = off[i];
      if ((off[i] < 0 || off[i] > 0x4000) && !(mbs[i].off == &game_handler && update_input) && mbs[i].off != &g_settings && mbs[i].off != &quick_rows && mbs[i].off != &row_value && mbs[i].off != &loading_box_size && mbs[i].off != &m_paused && mbs[i].off != &paused_flag && mbs[i].off != &paused_ticks && mbs[i].off != &m_command_used && mbs[i].off != &s_autosave && mbs[i].off != &s_force_autosave && mbs[i].off != &app_states && mbs[i].off != &g_auth && mbs[i].off != &auth_name && mbs[i].off != &player_name) { error = std::string("no ") + members[i][0] + "." + (members[i][1] ? members[i][1] : "size"); return false; }
    }
    quick_rows = quick_rows < 0 || row_value < 0 ? -1 : quick_rows + row_value;       // the value in the setting
    if (!update_input && !update_handler) return fail("no function for a tick");
    if (!(join_reset = find_reset(join.p, 0x400, synchronised))) return fail("the blueprint library");
    sdl3 = ticks_ns || ticks_ns2;
    // 2.1: cmp byte [rbx+a], 0; je; cmp byte [rbx+b], 0; jne; mov byte [rbx+b], 1
    for (uint8_t *p = run_replay.p; p < run_replay.p + 0x500; p++)
      if (p[0] == 0x80 && p[1] == 0xbb && p[6] == 0 && p[7] == 0x74 && p[9] == 0x80 && p[10] == 0xbb && p[15] == 0 && p[16] == 0x75 && p[18] == 0xc6 && p[19] == 0x83 && p[24] == 1 && !memcmp(p + 11, p + 20, 4)) {
        memcpy(&s_flag_if, p + 2, 4); memcpy(&s_flag, p + 11, 4); break;
      }
    if (update_input && s_flag < 0) return fail("runReplay: flags");
    return true;
  }
};
