// Where things are in this build of Factorio: functions by name, and offsets in the game's structures read from the code of
// functions that use them. Tested with 2.0.64 ... 2.1.28.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <elf.h>
#include <string>
#include <unordered_map>
#include "join.h"

struct Fn { uint8_t *p = nullptr; size_t size = 0; explicit operator bool() const { return p; } };

struct Layout {
  uint8_t *base = nullptr; std::string error;
  Fn process, load_replay, scenario_dtor, op_new, op_delete, to_main_menu, push_state, save_as, add_watch, signal, post_update,
     update_input, update_handler, update_step, logic, prepare, fill_rect, text_lines, text_width, scaled, run_replay, quit, label_style, load_factory, connect, quick_bars, select_player, set_index;
  Fn join; int join_reset = 0;                                  // the instruction, see join.h, and its length
  Fn eh_personality, eh_resume, eh_begin, eh_end;               // the game's own exception handling
  Fn fmain_, clean_garbage, global, vt_ingame, vt_input, vt_replay_gui, gui, premultiply, ticks_ns;
  Fn save_picture, sprite, sprite_dtor, package_path, draw_image, vt_image;    // pictures of the checkpoints; not important
  Fn set_volume, get_volume, is_muted, vt_sound, vt_cutscene;        // the master volume; a player who watches the intro; not important
  Fn loading_box, loading_box_dtor, app_process, read_paused, read_command_used, name_with_tag;     // to play on from a moment of the replay; not important
  Fn start_text, text_active, focus;                 // SDL 3: text events; not important
  bool sdl3 = false, picture_of_game = false;
  // offsets
  int g_scenario = -1, g_paths = -1, p_temp = -1, g_garbage = -1, scenario_size = -1, s_game = -1, s_input = -1, s_flag_if = -1, s_flag = -1,
      game_handler = -1, game_speed = -1, game_map = -1, m_tick = -1, speed_paused = -1, speed_value = -1, gui_game = -1, gui_label = -1,
      label_style_at = -1, game_player = -1, map_players = -1,
      loading_box_size = -1, m_paused = -1, paused_flag = -1, paused_ticks = -1, s_autosave = -1, s_force_autosave = -1, app_states = -1, m_command_used = -1, g_auth = -1, auth_name = 0x28, player_name = -1,      // not important, as the functions for them
      gui_players = -1, g_settings = -1, quick_rows = -1;                          // the number of rows of the quickbar; -1: not found, not important
  // (these were the same in every version so far)
  int r_queue = 0x250, style_font = 0x68, style_parent = 8, gui_graphics = 0x68, graphics_queue = 0x58, graphics_offset = 0x30;

  template <class F> F as(const Fn &f) const { return (F)f.p; }

  // First place from `from` on that matches: hex bytes, ".." = any, "{1}" / "{4}" = a signed number of 1 / 4 bytes, returned in v[].
  // Returns the position after it, or -1.
  static int find(const Fn &f, int from, const char *pattern, int *v = nullptr) {
    for (int i = from; f.p && i >= 0 && i < (int)f.size; i++) {
      int n = i, k = 0; const char *c = pattern; bool ok = true;
      while (ok && *c) {
        if (*c == ' ') { c++; continue; }
        if (n >= (int)f.size) { ok = false; break; }
        if (*c == '{') {
          int len = c[1] - '0', x = 0;
          if (len == 1) x = (int8_t)f.p[n]; else memcpy(&x, f.p + n, 4);
          if (v) v[k++] = x;
          n += len; c += 3;
        } else { ok = *c == '.' || f.p[n] == strtoul(std::string(c, 2).c_str(), nullptr, 16); n++; c += 2; }
      }
      if (ok) return n;
    }
    return -1;
  }
  // First call of `to`: the position of the call instruction, or -1.
  static int call(const Fn &f, int from, const Fn &to) {
    for (int i = from; f.p && to.p && i >= 0 && i + 5 <= (int)f.size; i++) {
      int32_t rel; if (f.p[i] != 0xe8) continue;
      memcpy(&rel, f.p + i + 1, 4); if (f.p + i + 5 + rel == to.p) return i;
    }
    return -1;
  }
  bool can_borrow_name() const { return g_auth > 0 && g_auth < 0x1000 && auth_name > 0 && player_name > 0 && player_name < 0x4000; }
  bool can_play() const { return loading_box && loading_box_size > 0 && m_paused > 0 && paused_flag > 0 && s_autosave > 0 && s_force_autosave > 0 && app_states > 0 && m_command_used > 0 && update_step; }
  bool fail(const char *what) { error = what; return false; }

  // `file`: the mapped executable; `at`: where it is loaded.
  bool init(const uint8_t *file, size_t len, uint8_t *at) {
    base = at;
    std::unordered_map<std::string, Fn *> names = {
      {"_ZN6InGame7processEP10AppManager", &process}, {"_ZN8Scenario17loadReplayFactoryERKN10Filesystem4PathES3_", &load_replay},
      {"_ZN8ScenarioD2Ev", &scenario_dtor}, {"_Znwm", &op_new}, {"_ZdlPvm", &op_delete},
      {"_ZN10AppManager18popStateToMainMenuEv", &to_main_menu}, {"_ZN10AppManager9pushStateEP15AppManagerState", &push_state},
      {"_ZN8Scenario6saveAsERKN10Filesystem4PathEbP16ProgressObserver", &save_as}, {"SDL_AddEventWatch_REAL", &add_watch}, {"SDL_AddEventWatch", &add_watch},
      {"_ZN6SignalIJEEclEv", &signal}, {"_ZN4Game10postUpdateEv", &post_update}, {"_ZN4Game17updateInputSourceESt8functionIFvvEE", &update_input},
      {"_ZN17GameActionHandler6updateESt8functionIFvvEE", &update_handler}, {"_ZN8Scenario10updateStepEv", &update_step},
      {"_ZN9ReplayGui5logicEd", &logic}, {"_ZN11GuiRenderer7prepareEv", &prepare},
      {"_ZN11GuiGraphics19drawFilledRectangleERKN4agui9RectangleERKNS0_5ColorE", &fill_rect},
      {"_ZN11GuiGraphics13drawTextLinesERKN4agui5PointESt17basic_string_viewIcSt11char_traitsIcEERKNS0_5ColorEPKNS0_4FontENS0_15RichTextSettingENS0_15HorizontalAlignE", &text_lines},
      {"_ZNK11WrappedFont12getTextWidthESt17basic_string_viewIcSt11char_traitsIcEEN4agui15RichTextSettingEd", &text_width},
      {"_ZN12GuiConstants9getScaledIiEET_S1_", &scaled}, {"_ZN9MainTasks9runReplayERK13ParsedOptions", &run_replay}, {"_Z5fmainiPPc", &fmain_}, {"_ZN16GarbageCollector12cleanGarbageEv", &clean_garbage},
      {"_ZN10AppManager23quitGameAndGoToMainMenuESt8functionIFvvEE", &quit}, {"_ZN4agui5Label8getStyleEv", &label_style},
      {"_ZN4Game15connectToPlayerEP6Playerb", &connect}, {"_ZN9ReplayGui20updateSelectedPlayerEv", &select_player}, {"_ZN4agui8DropDown16setSelectedIndexEi", &set_index}, {"_ZN11QuickBarGui16rebuildMainSlotsEv", &quick_bars},
      {"_ZN16BlueprintLibrary16onPlayerJoinGameEP6PlayerNS_15SynchronizeRuleE", &join}, {"__gxx_personality_v0", &eh_personality}, {"_Unwind_Resume", &eh_resume}, {"__cxa_begin_catch", &eh_begin}, {"__cxa_end_catch", &eh_end}, {"_ZN8Scenario11loadFactoryE", &load_factory},      // (the latter: only the start of its name)
      {"global", &global}, {"_ZTV6InGame", &vt_ingame}, {"_ZTV17ReplayInputSource", &vt_input}, {"_ZTV9ReplayGui", &vt_replay_gui},
      {"_ZN4agui3Gui8instanceE", &gui}, {"_ZN4agui5Color16premultiplyAlphaE", &premultiply},
      {"SDL_GetTicksNS_REAL", &ticks_ns}, {"SDL_GetTicksNS", &ticks_ns},
      {"_ZN8Scenario18savePreviewPictureERKN10Filesystem4PathEP6Player", &save_picture}, {"_ZN6SpriteC2ERK11PackagePathRK13BitmapOptions", &sprite}, {"_ZN11PackagePathC2EON10Filesystem4PathE", &package_path}, {"_ZN6SpriteD2Ev", &sprite_dtor},
      {"_ZN11GuiGraphics21drawScaledImageRegionEPKN4agui5ImageERKNS0_5PointERKNS0_9DimensionERKNS0_9RectangleERKf9NamedBoolI15InvertColorsTagE", &draw_image}, {"_ZTV8GuiImage", &vt_image},
      {"_ZN17SoundInterfaceSDL15setMasterVolumeEfb", &set_volume}, {"_ZNK17SoundInterfaceSDL15getMasterVolumeEv", &get_volume}, {"_ZNK17SoundInterfaceSDL13isMasterMutedEv", &is_muted}, {"_ZTV17SoundInterfaceSDL", &vt_sound}, {"_ZTV18CutsceneController", &vt_cutscene},
      {"_ZN16InLoadingGameBoxC2ERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERKN10Filesystem4PathE8LoadTypeb9NamedBoolI18DoSpaceAgeFixUpTagE", &loading_box}, {"_ZN16InLoadingGameBoxD0Ev", &loading_box_dtor},
      {"_ZN13LuaGameScript17luaReadTickPausedEP9lua_State", &read_paused}, {"_ZN10AppManager7processEv", &app_process}, {"_ZN13LuaGameScript25luaReadConsoleCommandUsedEP9lua_State", &read_command_used}, {"_ZNK6Player18getUsernameWithTagB5cxx11Ev", &name_with_tag},
      {"SDL_StartTextInput_REAL", &start_text}, {"SDL_TextInputActive_REAL", &text_active}, {"SDL_GetKeyboardFocus_REAL", &focus}};
    auto *eh = (const Elf64_Ehdr *)file;
    if (len < sizeof *eh || memcmp(eh->e_ident, ELFMAG, SELFMAG) || eh->e_ident[EI_CLASS] != ELFCLASS64 || !eh->e_shoff ||
        eh->e_shoff + eh->e_shnum * sizeof(Elf64_Shdr) > len) return fail("not a 64 bit program");
    auto *sh = (const Elf64_Shdr *)(file + eh->e_shoff);
    for (int i = 0; i < eh->e_shnum; i++) {
      if (sh[i].sh_type != SHT_SYMTAB) continue;
      const char *str = (const char *)file + sh[sh[i].sh_link].sh_offset;
      auto *sy = (const Elf64_Sym *)(file + sh[i].sh_offset);
      std::string s;
      for (size_t k = 0; k < sh[i].sh_size / sizeof *sy; k++) {
        int type = ELF64_ST_TYPE(sy[k].st_info);
        const char *n = str + sy[k].st_name;
        if ((type != STT_FUNC && type != STT_OBJECT) || !sy[k].st_value || (n[0] != '_' && n[0] != 'S' && n[0] != 'g')) continue;
        s = n; if (!s.compare(0, 26, "_ZN8Scenario11loadFactoryE") && s.find('.') == s.npos) s.resize(26);
        auto it = names.find(s);
        if (it != names.end() && !it->second->p) *it->second = {base + sy[k].st_value, sy[k].st_size};
      }
    }
    for (auto &[n, f] : names)
      if (!f->p && f != &loading_box && f != &loading_box_dtor && f != &read_paused && f != &app_process && f != &read_command_used && f != &name_with_tag && f != &start_text && f != &text_active && f != &focus && f != &update_input && f != &update_handler && f != &ticks_ns && f != &add_watch && f != &fmain_ && f != &clean_garbage && f != &run_replay && f != &quick_bars && f != &select_player && f != &set_index && f != &eh_personality && f != &eh_resume && f != &eh_begin && f != &eh_end && f != &save_picture && f != &set_volume && f != &get_volume && f != &is_muted && f != &vt_sound && f != &vt_cutscene && f != &sprite && f != &sprite_dtor && f != &package_path && f != &draw_image && f != &vt_image) { error = "no " + n; return false; }
    if (!run_replay) run_replay = fmain_;                                         // before 2.0.7x the compiler put it in there
    if (!run_replay) return fail("no MainTasks::runReplay");
    if (!add_watch) return fail("no SDL_AddEventWatch");
    sdl3 = (bool)ticks_ns;
    int v[4], i, j;

    // MainTasks::runReplay: how the game itself loads a replay and makes its ticks
    const Fn &r = run_replay;
    if ((i = call(r, 0, load_replay)) < 0) return fail("runReplay: loading");
    for (int k = 60; k > 4 && p_temp < 0; k--)                                    // mov $temp,%esi; add paths(%rax),%rsi
      if (i > k && find({r.p + i - k, 5}, 0, "be {4}", v) == 5 && v[0] > 0 && v[0] < 0x2000) p_temp = v[0];
    for (int k = 60; k > 4 && g_paths < 0; k--)
      if (i > k && find({r.p + i - k, 7}, 0, "48 03 .. {4}", v) == 7) g_paths = v[0];
    if (p_temp < 0 || g_paths < 0) return fail("runReplay: folder for temporary files");
    if ((j = find(r, i + 5, "48 8b 05 .. .. .. .. 48 89 58 {1}", v)) < 0 || j > i + 40) return fail("runReplay: scenario");
    g_scenario = v[0];
    if ((j = call(r, i, post_update)) < 7 || find({r.p + j - 7, 7}, 0, "48 8b bb {4}", v) != 7) return fail("runReplay: game");
    s_game = v[0];
    if (find(r, i, "48 8b bb {4} 48 8b 07 ff 50 20", v) < 0) return fail("runReplay: input");
    s_input = v[0];
    if (!update_input || call(r, i, update_input) < 0) {                          // 2.0: through an object of its own
      update_input = {};
      if (!update_handler || (j = call(r, i, update_handler)) < 0) return fail("runReplay: updating the input");
      while (j > i && find({r.p + j, 7}, 0, "48 8b b8 {4}", v) != 7) j--;
      if (j <= i) return fail("runReplay: input handler");
      game_handler = v[0];
    }
    if (find(r, i, "80 bb {4} 01 75 .. 80 bb {4} 00 75 .. c6 83 {4} 01", v) >= 0 && v[1] == v[2]) s_flag_if = v[0], s_flag = v[1]; else if (update_input) return fail("runReplay: a flag");
    if ((j = call(r, i, update_step)) < 0 || (find(r, j, "48 8b 05 .. .. .. .. 4c 8b .. {4}", v) != j + 19 &&
        find(r, j, "48 8b 05 .. .. .. .. 48 8b b8 {4}", v) != j + 19)) return fail("runReplay: garbage collector");
    g_garbage = v[0];

    // ReplayGui::logic: the texts of the replay's panel
    const Fn &l = logic;
    if ((i = find(l, 0, "48 8b 87 {4}", v)) < 0 || i > 60) return fail("ReplayGui: game");
    gui_game = v[0];
    if (find({l.p + i, 4}, 0, "48 8b 40 {1}", v) != 4 && find({l.p + i, 7}, 0, "48 8b 80 {4}", v) != 7) return fail("ReplayGui: speed");
    game_speed = v[0];
    if ((j = find(l, i, "80 78 {1} 01", v)) < 0 || j > i + 20) return fail("ReplayGui: paused");
    speed_paused = v[0];
    if ((j = find(l, j, "f2 0f 10 40 {1}", v)) < 0 || j > i + 60) return fail("ReplayGui: speed value");
    speed_value = v[0];
    if ((j = find(l, j, "48 8d bb {4} 48 8d 75", v)) < 0) return fail("ReplayGui: label");
    gui_label = v[0];
    if ((i = find(l, j, "f2 0f 10 81 {4}", v)) < 0) return fail("ReplayGui: tick");
    m_tick = v[0];
    for (int k = i - 8; k > i - 48 && game_map < 0; k--)
      if (find({l.p + k, 4}, 0, "48 8b 48 {1}", v) == 4 || find({l.p + k, 7}, 0, "48 8b 88 {4}", v) == 7) game_map = v[0];
    if (game_map < 0) return fail("ReplayGui: map");

    if ((i = call(quit, 0, scenario_dtor)) < 0 || (i = find(quit, i, "be {4}", v)) < 0 || v[0] < 0x100 || v[0] > 0x4000) return fail("size of a scenario");
    scenario_size = v[0];
    if (find(label_style, 0, "48 8d 87 {4}", v) < 0) return fail("style of a label");
    label_style_at = v[0];
    // Scenario::loadFactory: how the game connects the user's side to the only player
    if (find(connect, 0, "48 89 b7 {4}", v) < 0) return fail("the user's player");
    game_player = v[0];
    if ((i = call(load_factory, 0, connect)) < 0 || (j = find(load_factory, i - 64, "48 8b 81 {4} 48 8b 89 {4} 48 29 c1", v)) < 0 || j > i || v[1] != v[0] + 8) return fail("the list of players");
    map_players = v[0];
    if (find(select_player, 0, "4c 8b b7 {4} 49 8b 06 4c 89 f7 ff 90", v) >= 0) gui_players = v[0];                         // the panel's list of players
    if (find(quick_bars, 0, "49 8b 8f {4} 4c 8d 89 {4} 0f b6", v) >= 0) g_settings = v[0], quick_rows = v[1];             // 2.0
    else if (find(quick_bars, 0, "be {4} 48 03 b2 {4} 80 78 .. 00", v) >= 0) g_settings = v[1], quick_rows = v[0];         // 2.1
    if (!(join_reset = find_reset(join.p, join.size, 0x38))) return fail("the blueprint library");
    // The compiler changed what savePreviewPicture gets: the game instead of the scenario. Its first field shows which one it is.
    if (find(save_picture, 0, "48 8b 9f {4}", v) < 0 || (v[0] != game_player && v[0] != s_game)) save_picture = {}; else picture_of_game = v[0] == game_player;
    // To play on from a moment of the replay: the size of the box, and what `game.tick_paused` and `game.console_command_used` read,
    // and where the game looks whether it is time for an autosave, just after it looked at the last of its open windows.
    if (find(loading_box_dtor, 0, "be {4} 48 89 df", v) >= 0 && v[0] >= 0x20 && v[0] < 0x400) loading_box_size = v[0];
    if ((i = find(read_paused, 0, "48 8b 47 38 48 8b 80 {4} 0f b6 58 {1}", v)) > 0 && i < 60) m_paused = v[0], paused_flag = v[1], paused_ticks = v[1] + 4;
    if ((i = find(app_process, 0, "80 .. .. .. .. .. 01 0f 85 .. .. .. .. 83 .. {4} 00 75 .. 80 .. {4} 01", v)) > 0) {
      int a = v[0], b = v[1]; if ((j = find(app_process, i - 100, ".. 8b .. {4} 48 8b 78 f8 48 8b 07", v)) > 0 && j < i) s_autosave = a, s_force_autosave = b, app_states = v[0] - 8;
    }
    if ((i = find(read_command_used, 0, "48 8b 47 38 0f b6 98 {4}", v)) > 0 && i < 60) m_command_used = v[0];
    // In a multiplayer save the game joins under the user's name (Scenario::loadFactory); and where a player's name is.
    if (find(load_factory, 0, "48 8b .. {4} 66 c7 85 .. .. .. .. 00 00 66 89 .. .. .. .. .. c6 85 .. .. .. .. 01", v) >= 0) g_auth = v[0];
    if ((i = find(name_with_tag, 0, "48 83 be {4} 00", v)) > 0 && i < 60) player_name = v[0] - 0x48;      // this looks at the length of the tag, which comes after the name
    if (!eh_resume || !eh_begin || !eh_end) eh_personality = {};
    for (int o : {game_player, map_players, g_scenario, g_paths, s_game, s_input, g_garbage, gui_game, game_speed, speed_paused, speed_value, gui_label, m_tick, game_map})
      if (o <= 0 || o > 0x4000) return fail("an offset is out of range");
    return true;
  }
};
