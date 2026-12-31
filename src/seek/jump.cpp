// The timeline: seeking inside a running replay, Factorio 2.0.64 ... 2.1.x. On Linux a library of its own, on Windows part of the free camera's.
// Checkpoints are made while it plays. A click on the timeline loads the last one before the wanted time and simulates the rest.
// F7 marks this moment: a checkpoint exactly here, with a name (Shift+F7 removes the mark). F8 hides the timeline, F9 / F10 go 10 s (with Shift 1 minute, with Ctrl one checkpoint, with Ctrl and Shift one mark).
// After a slow seek the replay waits for a click or Space, as the user may look elsewhere.
// For tests: if there is a file with the name in SEEK_JUMP, it contains a tick to go to.
#include "save.h"
#include <cmath>
#include <fstream>
#include <chrono>
#include <memory>
#include <atomic>
#include <mutex>
#include <utility>
#include <thread>
#include <string_view>
typedef std::filesystem::path Path;
#ifdef _WIN32
#include "layout_win.h"
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
#define LOG(...) do { char line_[1024]; snprintf(line_, sizeof line_, "[seek] " __VA_ARGS__); seek_log(line_); } while (0)
enum { V_ENDED = 0x18 };                         // place in the vtable of ReplayInputSource
struct GamePath {                                // the game's paths are a std::wstring of Microsoft's library
  union { wchar_t in[8]; const wchar_t *p; }; size_t size, room;
  explicit GamePath(const std::wstring &s) : p(s.c_str()), size(s.size()), room(std::max<size_t>(s.size(), 8)) {}   // (the game only reads it)
  Path get() const { return std::wstring(room > 7 ? p : in, size); }
};
struct GameString {                              // and its std::string
  union { char in[16]; const char *p; }; size_t size, room;
  explicit GameString(const std::string &s) : p(s.c_str()), size(s.size()), room(std::max<size_t>(s.size(), 16)) {}
};
typedef double Scaled;                           // GuiConstants::getScaled
#else
#include "layout.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <link.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
#define LOG(...) (fprintf(stderr, "[seek] " __VA_ARGS__), fputc('\n', stderr))
enum { V_ENDED = 0x20 };
struct GamePath : Path { explicit GamePath(const Path &p) : Path(p) {} const Path &get() const { return *this; } };
typedef std::string GameString;
typedef int Scaled;
#endif
typedef unsigned long long ull;
// Calls f, which calls the game. Returns whether the game threw an exception.
#ifdef _WIN32
extern "C" int guarded(void (*f)(void *), void *);          // guard.c
template <class F> static bool caught(F f) { return !guarded([](void *f) { (*(F *)f)(); }, &f); }
extern "C" void and_then(void (*f)(void *), void *, void (*)(void));
template <class F> static void finally(F f, void (*then)()) { and_then([](void *f) { (*(F *)f)(); }, &f, then); }
#else
template <class F> static bool caught(F f) { try { f(); return false; } catch (...) { return true; } }
template <class F> static void finally(F f, void (*then)()) { struct End { void (*f)(); ~End() { f(); } } end{then}; f(); }
#endif

// ---- the game ----
#ifdef _WIN32
enum { VT = 0 };                                 // from the start of a vtable's symbol to its functions
#else
enum { VT = 16 };
#endif
static Layout *L;                                // where things are in this version
#ifndef _WIN32
// This library has its own copy of the C++ runtime. It does not fit to the game's: an exception thrown by the game that comes through functions
// of this library must be handled by the game's copy. These are linked in place of the originals (ld --wrap).
#include <unwind.h>
static thread_local void *theirs;                // the last exception for which the game's runtime asked
static thread_local uint64_t catches;            // one bit for each "catch" that is active: is it theirs?
typedef _Unwind_Reason_Code Personality(int, _Unwind_Action, _Unwind_Exception_Class, _Unwind_Exception *, _Unwind_Context *);
extern "C" {
Personality __real___gxx_personality_v0, __wrap___gxx_personality_v0;
void __real__Unwind_Resume(_Unwind_Exception *), __wrap__Unwind_Resume(_Unwind_Exception *), *__real___cxa_begin_catch(void *) noexcept, *__wrap___cxa_begin_catch(void *) noexcept,
  __real___cxa_end_catch(), __wrap___cxa_end_catch();
_Unwind_Reason_Code __wrap___gxx_personality_v0(int v, _Unwind_Action a, _Unwind_Exception_Class c, _Unwind_Exception *e, _Unwind_Context *x) {
  static const uint8_t *own = [] { Dl_info i; return dladdr((void *)&__wrap__Unwind_Resume, &i) ? (const uint8_t *)i.dli_fbase : nullptr; }();
  Dl_info i; bool ours = !L || !L->eh_personality || !dladdr(__builtin_return_address(0), &i) || i.dli_fbase == own;
  if (ours) { if (theirs == e) theirs = nullptr; return __real___gxx_personality_v0(v, a, c, e, x); }
  theirs = e; return ((Personality *)L->eh_personality.p)(v, a, c, e, x);
}
void __wrap__Unwind_Resume(_Unwind_Exception *e) { if (e == theirs) ((void (*)(void *))L->eh_resume.p)(e); __real__Unwind_Resume(e); __builtin_trap(); }
void *__wrap___cxa_begin_catch(void *e) noexcept { bool t = e == theirs; catches = catches << 1 | t; return t ? ((void *(*)(void *))L->eh_begin.p)(e) : __real___cxa_begin_catch(e); }
void __wrap___cxa_end_catch() { bool t = catches & 1; catches >>= 1; if (t) { theirs = nullptr; ((void (*)())L->eh_end.p)(); } else __real___cxa_end_catch(); }
}
#endif
template <class T> static T &field(void *o, int off) { return *(T *)((uint8_t *)o + off); }
template <class F> static F virt(void *o, int off) { return *(F *)(*(uint8_t **)o + off); }
static uint8_t *global() { return *(uint8_t **)L->global.p; }
static uint8_t *game_of(uint8_t *scenario) { return field<uint8_t *>(scenario, L->s_game); }
static uint8_t *speed_of(uint8_t *scenario) { return field<uint8_t *>(game_of(scenario), L->game_speed); }
static void *input_of(uint8_t *scenario) { return field<void *>(scenario, L->s_input); }
static bool is_replay(uint8_t *scenario) { auto *i = (uint8_t **)input_of(scenario); return i && *i == L->vt_input.p + VT; }
static uint64_t tick(uint8_t *scenario) { return field<uint64_t>(field<uint8_t *>(game_of(scenario), L->game_map), L->m_tick); }
static uint8_t **&players(uint8_t *scenario, int end = 0) { return field<uint8_t **>(field<uint8_t *>(game_of(scenario), L->game_map), L->map_players + end); }
#ifdef _WIN32
static uint64_t end_tick(uint8_t *scenario) { return field<uint64_t>(input_of(scenario), L->i_end); }
#else
static uint64_t end_tick(uint8_t *scenario) { void *i = input_of(scenario); return virt<uint64_t (*)(void *)>(i, 0x28)(i); }
#endif
static void (*orig_process)(void *, void *);
static uint8_t *(*orig_load)(const GamePath &, const GamePath &);
static void (*orig_prepare)(uint8_t *);
// Scenario::loadFactory(MapInterface, Path const *file, Path const &, ScenarioExecutionContext, ... 8 more: pointers and numbers). MapInterface (0x78 bytes) is
// passed as a pointer to it on Windows. On Linux it is itself on the stack, before the last three; a bit more is passed on in case it grows.
#ifdef _WIN32
#define LOAD_ANY(f) uint8_t *f(uint64_t m, const GamePath *file, const GamePath &p, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t g, uint64_t h, uint64_t i, uint64_t j)
#define LOAD_ARGS m, file, p, a, b, c, d, e, g, h, i, j
#else
struct OnStack { uint64_t word[24]; };
#define LOAD_ANY(f) uint8_t *f(const GamePath *file, const GamePath &p, uint64_t a, uint64_t b, uint64_t c, uint64_t d, OnStack s)
#define LOAD_ARGS file, p, a, b, c, d, s
#endif
static LOAD_ANY((*orig_load_any));
static void (*orig_step)(uint8_t *);              // Scenario::updateStep; null: no "play from here"
static void (*orig_logic)(uint8_t *, double);

static void set_speed(uint8_t *scenario, bool paused, double speed) {
  uint8_t *s = speed_of(scenario);
  s[L->speed_paused] = paused;
  if (field<double>(s, L->speed_value) != speed) { field<double>(s, L->speed_value) = speed; L->as<void (*)(void *)>(L->signal)(s); }
}

// One tick, as MainTasks::runReplay does it. Returns false at the end of the replay.
static bool step(uint8_t *scenario, bool post) {
  void *game = game_of(scenario), *input = input_of(scenario), *none[8] = {};      // none: an empty std::function
  if (post) L->as<void (*)(void *)>(L->post_update)(game);
  if (virt<bool (*)(void *)>(input, V_ENDED)(input)) return false;
  if (L->update_input) L->as<void (*)(void *, void *)>(L->update_input)(game, none);
  else L->as<void (*)(void *, void *)>(L->update_handler)(field<void *>(game, L->game_handler), none);
  if (L->s_flag >= 0 && scenario[L->s_flag_if] == 1 && !scenario[L->s_flag]) scenario[L->s_flag] = 1;
  L->as<void (*)(void *)>(L->update_step)(scenario);
  auto *l = field<uint8_t *>(global(), L->g_garbage);         // things that must be destroyed on this thread
  if (L->clean_garbage) { L->as<void (*)(void *)>(L->clean_garbage)(l); return true; }
#ifndef _WIN32
  pthread_mutex_lock((pthread_mutex_t *)l);
  void **b = field<void **>(l, 0x28), **e = field<void **>(l, 0x30), **c = field<void **>(l, 0x38); memset(l + 0x28, 0, 24);
  pthread_mutex_unlock((pthread_mutex_t *)l);
  for (void **p = b; p != e; p++) if (*p) virt<void (*)(void *)>(*p, 0x18)(*p);
  if (b) L->as<void (*)(void *, size_t)>(L->op_delete)(b, (uint8_t *)c - (uint8_t *)b);
#endif
  return true;
}

// ---- where we are, and where to go ----
static Path folder;                              // of the checkpoints; empty: "replay-checkpoints" in the game's own folder
static bool planned, enough_space, no_space;     // planned: `distance` is known; no_space: the disk is the reason, so try again later
static bool bad_state; static uint64_t last_made;  // the replay had an error, so what is there now must not be kept; tick of the last new checkpoint
static uint64_t every, max_bytes, free_bytes;    // ticks between checkpoints; for the checkpoints of one replay; what stays free on the disk
static std::unique_ptr<seek::Replay> replay;     // the one that was opened
static uint64_t distance, last_save;             // distance: `every`, or more if there is too little space
static uint64_t shown_tick, shown_end, before;   // for drawing; tick at the last frame
static double gui_seen;                          // last time the replay's own panel was updated
static int frames_without;                       // painted since then. Time alone is not enough: what is pressed while the game stands still (saving, loading) comes before the next frame
static void *font;

enum { NONE, WANTED, DRAWN, STEPPING };          // WANTED: until "Going to ..." is on the screen, as loading blocks the game
static int state; static bool noted;             // noted: was_paused and was_speed are set
static uint64_t target; static double started;
static double processed;                         // when process() ended: the game does not call it while a window of its own waits, such as "Victory!"
static uint64_t step_from; static bool loading;            // for the progress bar: first tick to simulate; before a checkpoint is loaded
static bool waiting; static double wait_after;             // waiting: paused after a seek that took longer than this (s)
static size_t player, connected;                 // which player the user wants to see; which one is shown (another one if the wanted one has not joined yet)
static int settling;                             // frames until the game's view of the first player exists, after loading
static std::vector<uint64_t> refused;            // checkpoints that the game could not load. Their fault only if it can load another one
static int failures;                                       // checkpoints that could not be saved, in a row
static bool was_paused, at_end, play_clicked; static double was_speed;   // at_end: paused by us, not by the user; play_clicked: during a jump
static uint64_t start_for(uint64_t t) {                     // the checkpoint for it
  auto p = replay->points.upper_bound(t); uint64_t c = p == replay->points.begin() ? 0 : *--p; return replay->near_tick <= t ? std::max(c, replay->near_tick) : c;
}
static const uint64_t JUST_OPENED = -1; static uint64_t first_tick;      // where the replay starts: later than 0 if it was recorded from a save
static bool from_here(uint64_t t) { return t >= shown_tick && start_for(t) <= shown_tick + 300; }                    // on without loading one
static void go(int64_t t, bool exact = false) {             // to a whole second, or exactly there: a checkpoint is useless for the ticks before it
  if (!shown_end) return;
  target = std::max<int64_t>(0, std::min<int64_t>(t, (int64_t)shown_end - (exact ? 1 : 60))); if (!exact) target = target / 60 * 60;
  noted = noted || state == STEPPING; loading = !from_here(target); play_clicked = false;
  if (state != DRAWN || loading) state = WANTED;              // (otherwise a key that is held down could keep it from ever moving on)
}
static uint64_t stepping_back;                              // going back in small steps: a temporary checkpoint so many ticks before makes the next ones quick. 0: not
// "Prepare all": checkpoints for the whole replay, then back to where the user was.
static struct { bool on; uint64_t back, gap; double started, was_speed; std::vector<std::pair<double, uint64_t>> pace; } prepare_all;      // gap: where the current part ends; pace: time and tick in the last seconds
// "Play from here": a copy of this moment, opened as a real game, and back. scenario: the game that is played, null until it is loaded; want: as `state`, to go there or back.
static struct { bool on, running, seen, menu; int want; uint8_t *scenario; uint64_t tick; double speed; Path file; void *app, *box; std::string why; double why_until; } visit;
static std::atomic<uint8_t *> the_copy;          // what the game made of our file, as soon as it is loaded
static struct { int x, y, w, h; } visit_box;
static bool in_visit() { return visit.scenario && !visit.menu && now() - processed < 1; }      // (and no menu of the game is open)
// No sound while it goes somewhere: it would only be noise. As the game's own "mute" for everything, but its settings do not change.
static void mute(bool left = false) {                        // left: the user went to the main menu meanwhile
  static bool muted; bool want = !left && (prepare_all.on || state); if (!want && !muted) return;
  void *sound = field<void *>(global(), 0x10);                // the SoundInterface, in all versions; checked, as there may be none
  if (!L->set_volume || !L->get_volume || !L->is_muted || !L->vt_sound || !sound || field<void *>(sound, 0) != L->vt_sound.p + VT) { static bool said; if (!said) LOG("cannot turn the sound off"); said = true; return; }
  bool is = L->as<bool (*)(void *)>(L->is_muted)(sound); if (is == want) { if (!want) muted = false; return; }      // (perhaps the user's own setting: then it stays)
  static float volume; if (want) volume = L->as<float (*)(void *)>(L->get_volume)(sound);      // before: it is 0 while the sound is off
  L->as<void (*)(void *, float, bool)>(L->set_volume)(sound, volume, want); muted = want; if (getenv("SEEK_JUMP")) LOG("%s", want ? "sound off" : "sound on");
}
static int64_t position() { return state ? target : shown_tick; }
static void to_next(const std::set<uint64_t> &c, int dir) {
  int64_t t = position();
  if (dir < 0) { auto p = c.lower_bound(t > 180 ? t - 180 : 0); go(p != c.begin() ? *--p : 0, true); }  // 3 s back, so that pressing it again goes on
  else if (auto p = c.upper_bound(t); p != c.end()) go(*p, true);
}
static std::set<uint64_t> mark_ticks() { std::set<uint64_t> s; for (auto &m : replay->marks) s.insert(m.first); return s; }

// ---- input ----
// What the user asks for. Events come at any time, perhaps from another thread, so process() does it, at the start of a frame.
enum Ask { CLICK, FORWARD, TO_CHECKPOINT, TO_MARK, RESUME, OPEN_FOLDER, MARK, UNMARK, LETTER, NAMED, SHARE, SHARE_MORE, SHARE_SAVE, SHARE_FOLDER, SHARE_CLOSE, FRAMES, PREPARE, STOP, PLAY, RUN, BACK };
static std::mutex asked_mutex; static std::vector<std::pair<Ask, int64_t>> asked;
static void ask(Ask what, int64_t value = 0) { std::lock_guard<std::mutex> l(asked_mutex); asked.push_back({what, value}); }
static auto take_asked() { std::lock_guard<std::mutex> l(asked_mutex); return std::exchange(asked, {}); }
static bool visible = true, frames_row = true;           // frames_row: the buttons for single ticks
static const bool testing = getenv("SEEK_JUMP"); static std::string told;       // the log says where things are on the screen
static struct { float x, y; } mouse;
static struct { int x, y, w, h, hit0, hit1; } bar;         // on the screen; hit: rows that react to the mouse
static std::string notice; static double notice_until;       // shown above the timeline for some seconds; 0: not shown yet
static struct { int x, y, w, h; } disk; static double disk_until;   // the line about disk space
static struct { int x, y, w, h; } hint;                      // "Ready: ..." on the screen
// The dialog for sharing: a copy of the replay with checkpoints in it. Another thread writes it, with its own copy of what it needs.
struct Job { std::atomic<size_t> done{0}; std::atomic<bool> cancel{false}, finished{false}; size_t count = 0; std::string error; Path file; uint64_t size = 0; };      // the last three: when finished
static struct { bool open; size_t count = 10; std::vector<uint64_t> chosen; uint64_t size; std::shared_ptr<Job> job; } sharing;
static struct Button { int x, y, w, h; Ask what; int value; } buttons[16]; static int button_count;         // on the screen
static struct { int value; double since, last; } held;       // the mouse button is down on - or +
static struct { int x, y, w, h; } share_box;
static bool watching_replay() { return replay && shown_end && (now() - gui_seen < 1 || frames_without < 10); }
static bool shown() { return visible && watching_replay(); }
static bool over_bar() { return shown() && bar.w && mouse.x >= bar.x - 8 && mouse.x < bar.x + bar.w + 8 && mouse.y >= bar.hit0 && mouse.y < bar.hit1; }
static bool over_hint() { return shown() && waiting && !state && mouse.x >= hint.x && mouse.x < hint.x + hint.w && mouse.y >= hint.y && mouse.y < hint.y + hint.h; }
static bool over_disk() { return shown() && disk.w && mouse.x >= disk.x && mouse.x < disk.x + disk.w && mouse.y >= disk.y && mouse.y < disk.y + disk.h; }
template <class T> static bool over(const T &r) { return r.w && mouse.x >= r.x && mouse.x < r.x + r.w && mouse.y >= r.y && mouse.y < r.y + r.h; }
static std::atomic<bool> naming;                              // the user types the name of a mark: keys are not for the game
static bool text_events, key_letter;                          // text events arrive, so keys are not needed; the last key gave a letter
static bool new_mark; static uint64_t named; static std::string name; static bool pause_after;       // its tick; the text so far; pause_after: it was paused before
static uint64_t tick_at(float x) { return (uint64_t)(std::max(0., std::min(1., (x - bar.x) / (double)bar.w)) * shown_end); }
// SDL 3 sends the typed text only when this is on. The game turns it off in every frame in which none of its own text boxes is used.
static void want_text() {
  if (!L->sdl3 || !L->start_text || !L->text_active || !L->focus) return;
  if (void *w = L->as<void *(*)()>(L->focus)(); w && !L->as<bool (*)(void *)>(L->text_active)(w)) L->as<bool (*)(void *)>(L->start_text)(w);
}
// This sees SDL events before they are queued; a changed type keeps the game from seeing a click on the timeline.
static int on_event(void *, uint8_t *e) {
  bool sdl3 = L->sdl3; uint32_t type = field<uint32_t>(e, 0), ignored = 0x8000;
  static bool pressed;
  auto move = [&](int at3, int at2) { if (sdl3) mouse = {field<float>(e, at3), field<float>(e, at3 + 4)}; else mouse = {(float)field<int32_t>(e, at2), (float)field<int32_t>(e, at2 + 4)}; };
  if (type == 0x300 && watching_replay()) {
    uint32_t key = field<uint32_t>(e, sdl3 ? 24 : 16); uint16_t mod = field<uint16_t>(e, sdl3 ? 32 : 24); bool repeat = e[sdl3 ? 37 : 13];
    if (naming) {
      key_letter = false; want_text();
      uint32_t c = field<uint32_t>(e, sdl3 ? 28 : 20);      // what is on the key, in the user's keyboard layout
      if (key == 40 || key == 88 || key == 41 || key == 64) { if (!repeat) { ask(NAMED, key == 41); naming = false; } }      // Enter, Escape (as if nothing had happened), F7
      else if (key == 42) ask(LETTER, 8);
      else if (!text_events && c >= 32 && c < 0x2000 && c != 127 && !(mod & 0xc0)) key_letter = true, ask(LETTER, (mod & 0x2003) && ((c >= 'a' && c <= 'z') || (c >= 0xe0 && c < 0xff && c != 0xf7)) ? c - 32 : c);
      if (key != 66 && key != 67) { memcpy(e, &ignored, 4); return 1; }
    }
    if (key == 64) { if (!repeat && !state) { if (mod & 3) ask(UNMARK); else { naming = visible = true; ask(MARK); } } memcpy(e, &ignored, 4); }
    if (key == 41 && sharing.open && !repeat) { ask(SHARE_CLOSE); memcpy(e, &ignored, 4); }
    int d = key == 66 ? -1 : key == 67 ? 1 : 0;
    if (key == 65 && !repeat) { if (!(mod & 3)) visible = !visible; else { frames_row = !frames_row || !visible; visible = true; } }
    if ((key == 54 || key == 55) && !(mod & 0xf00)) { ask(FRAMES, (key == 54 ? -1 : 1) * (mod & 0xc0 ? 60 : mod & 3 ? 5 : 1)); memcpy(e, &ignored, 4); }      // the keys right of M: , and .
    if (key == 44 && !repeat && waiting && !state) { ask(RESUME); memcpy(e, &ignored, 4); }
    if (d && (mod & 0xc0)) { if (!repeat) ask(mod & 3 ? TO_MARK : TO_CHECKPOINT, d); }
    else if (d) ask(FORWARD, d * (mod & 3 ? 3600 : 600));
    if (d || key == 65) memcpy(e, &ignored, 4);              // the game's list of players in a multiplayer replay reacts to F10
  } else if (type == 0x303 && naming && watching_replay()) {  // the typed text, with everything that the keyboard can do
    if (!text_events && key_letter) ask(LETTER, 8);          // the first one: instead of what was on the key
    text_events = true; const char *t = sdl3 ? field<const char *>(e, 24) : (const char *)e + 12;
    std::string s = t ? seek::Replay::clean(std::string(t, strnlen(t, 200)), 200) : "";
    for (size_t i = 0; i < s.size();) {
      uint8_t b = s[i]; int n = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4; uint32_t c = n == 1 ? b : b & (0xff >> (n + 1));
      for (int k = 1; k < n; k++) c = c << 6 | (s[i + k] & 63);
      ask(LETTER, c); i += n;
    }
    memcpy(e, &ignored, 4);                                  // not for the game
  }
  else if (type == 0x400) move(28, 20);
  else if (type == 0x401 && e[sdl3 ? 24 : 16] == 1) {
    move(28, 20); const Button *b = nullptr; if (shown() || in_visit()) for (int i = 0; i < button_count; i++) if (over(buttons[i])) b = &buttons[i];
    if (b || (shown() && (sharing.open || prepare_all.on) && over(share_box))) {
      if (b) ask(b->what, b->value);
      if (b && b->what == SHARE_MORE) held = {b->value, now(), 0};
      pressed = true; memcpy(e, &ignored, 4);
    } else if (in_visit() && over(visit_box)) { pressed = true; memcpy(e, &ignored, 4); }
    else if (over_bar()) { ask(CLICK, (int64_t)mouse.x); pressed = true; memcpy(e, &ignored, 4); }
    else if (over_disk()) { pressed = true; memcpy(e, &ignored, 4); }
    else if (over_hint()) { ask(RESUME); pressed = true; memcpy(e, &ignored, 4); }
  } else if (type == 0x402 && e[sdl3 ? 24 : 16] == 1 && pressed) { pressed = false; held.value = 0; memcpy(e, &ignored, 4); }
  return 1;
}

// The mark that is drawn at this place, or the end
static auto mark_at(float x) {
  auto best = replay->marks.end(); double closest = std::max(5, bar.h / 2);
  for (auto m = replay->marks.begin(); m != replay->marks.end(); ++m) if (double d = std::abs(bar.x + (double)bar.w * m->first / shown_end - x); d <= closest) closest = d, best = m;
  return best;
}

// ---- pictures of the checkpoints ----
// The game makes and shows them as it does for its own saves (<tick>.jpg, 1920 x 1080, what the player saw). One for each checkpoint, without the panels.
struct Picture { void *image[3]; void *sprite; uint64_t tick; int w, h; double used; };      // image: a GuiImage (vtable, sprite, owner of it?)
static std::vector<Picture> pictures; static std::vector<std::pair<int, void *>> old_sprites;      // old: deleted some frames later, as the last ones may still be drawn
static bool with_pictures; struct Broken { int tries; double again; }; static std::map<uint64_t, Broken> broken; static const uint64_t NO_PICTURE = -1; static uint64_t wanted_picture = NO_PICTURE;      // wanted: drawing asks for it, process() loads it
static const size_t SPRITE = 1024;                          // more than a Sprite needs in any version
static bool take_picture(uint8_t *scenario, bool start = false) {      // start: the picture of the start, where no checkpoint is needed
  uint64_t t = start ? 0 : tick(scenario); std::error_code ec; void *p = field<void *>(game_of(scenario), L->game_player); if (!with_pictures || !p || bad_state) return false;
  if (replay->good_picture(t)) { replay->pictures.insert(t); return true; }
  double t0 = now(); std::filesystem::create_directories(replay->store, ec);
  if (caught([&] { L->as<void (*)(void *, const GamePath &, void *)>(L->save_picture)(L->picture_of_game ? game_of(scenario) : scenario, GamePath(replay->picture(t)), p); })) { LOG("cannot make pictures"); return with_pictures = false; }
  replay->pictures.insert(t); broken.erase(t); static double sum; static int n; sum += now() - t0; if (++n % 10 == 1) LOG("picture at tick %llu, %.3f s (average %.3f s)", (ull)t, now() - t0, sum / n);
  return true;
}
static bool readable(const void *from, void *to, size_t n) {   // copies memory that may not exist
#ifdef _WIN32
  SIZE_T got = 0; return ReadProcessMemory(GetCurrentProcess(), from, to, n, &got) && got == n;
#else
  iovec a{to, n}, b{(void *)from, n}; return process_vm_readv(getpid(), &a, 1, &b, 1, 0) == (ssize_t)n;
#endif
}
static bool is_cutscene(const uint8_t *vtable) {
#ifdef _WIN32
  if (L->vt_cutscene2 && vtable == L->vt_cutscene2.p + VT) return true;
#endif
  return L->vt_cutscene && vtable == L->vt_cutscene.p + VT;
}
// The picture of the start. In the intro the camera moves to the crashed ship in the first 7.5 s, so it is taken then, or when the player skips the intro (and stands next to the ship).
// Without an intro, as with many mods: at once. The Player has a pointer to its controller; where, is found by looking at everything in it.
static void start_picture(uint8_t *scenario) {
  uint64_t t = tick(scenario); static size_t at; static uint8_t *of; if (t > 660 || !with_pictures || !max_bytes || !enough_space || settling || bad_state || replay->pictures.count(0)) return;
  auto *p = field<uint8_t *>(game_of(scenario), L->game_player); if (!p) return;
  if (of != p || t < 2) {
    of = p; at = 0; const uint8_t *in[0x300], *vtable;
    for (size_t n = sizeof in; n >= 0x800 && !at; n -= 0x400) if (readable(p, in, n)) {
      for (size_t i = 1; i < n / 8 && !at; i++) if ((uintptr_t)in[i] > 0x10000 && !((uintptr_t)in[i] & 7) && readable(in[i], &vtable, 8) && is_cutscene(vtable)) at = i * 8;
      break; }
    if (testing) LOG("the intro: %s", at ? "yes" : "no");
  }
  const uint8_t *vtable; if (t < 460 && at && readable(field<void *>(p, at), &vtable, 8) && is_cutscene(vtable)) return;
  if (t < 60 || at) { take_picture(scenario, true); LOG("picture of the start at tick %llu", (ull)t); }
}
static void forget_pictures() { for (auto &p : pictures) old_sprites.push_back({5, p.sprite}); pictures.clear(); broken.clear(); wanted_picture = NO_PICTURE; }
static void load_picture() {                                 // once a frame, not while drawing
  for (auto &o : old_sprites) if (!--o.first) { L->as<void (*)(void *)>(L->sprite_dtor)(o.second); L->as<void (*)(void *, size_t)>(L->op_delete)(o.second, SPRITE); }
  old_sprites.erase(std::remove_if(old_sprites.begin(), old_sprites.end(), [](auto &o) { return !o.first; }), old_sprites.end());
  for (size_t i = pictures.size(); i--;) if (!replay->pictures.count(pictures[i].tick)) { old_sprites.push_back({5, pictures[i].sprite}); pictures.erase(pictures.begin() + i); }      // its checkpoint was wrong, or the file is gone
  uint64_t t = std::exchange(wanted_picture, NO_PICTURE); if (t == NO_PICTURE || !with_pictures) return;
  if (auto b = broken.find(t); b != broken.end() && (b->second.tries >= 4 || now() < b->second.again)) return;
  auto failed = [&] { auto &b = broken[t]; b.tries++; b.again = now() + 1; };      // tried again: the game may still be writing it
  int w, h; if (!replay->good_picture(t, &w, &h)) return failed();
  void *sprite = L->as<void *(*)(size_t)>(L->op_new)(SPRITE); memset(sprite, 0, SPRITE);
  struct { uint8_t type, levels; uint16_t zero; uint32_t format; uint64_t flags; } options{0, 1, 0, 0, 0};      // levels: 1, no smaller copies
  // The game's PackagePath: where the file is (a mod, or the disk), and its path. The first part comes from one that the game makes; the path in it is so short that nothing needs to be freed.
  static void *disk = [] { void *p[12] = {}; const Path x = "x"; GamePath g(x.native()); L->as<void (*)(void *, GamePath &)>(L->package_path)(p, g); return p[0]; }();
  const Path file = replay->picture(t); const struct { void *where; GamePath path; } from{disk, GamePath(file.native())};      // native: on Windows a GamePath points to the text in it
  if (caught([&] {
#ifdef _WIN32
    L->as<void (*)(void *)>(L->sprite)(sprite); L->as<void (*)(void *, const void *, const void *)>(L->sprite_load)(sprite, &from, &options);
#else
    L->as<void (*)(void *, const void *, const void *)>(L->sprite)(sprite, &from, &options);
#endif
  })) {
    LOG("cannot show the picture of %llu", (ull)t); failed(); L->as<void (*)(void *, size_t)>(L->op_delete)(sprite, SPRITE); return;
  }
  if (pictures.size() >= 8) { auto o = std::min_element(pictures.begin(), pictures.end(), [](auto &a, auto &b) { return a.used < b.used; }); old_sprites.push_back({5, o->sprite}); pictures.erase(o); }
  Picture p{{L->vt_image.p + VT, sprite, nullptr}, sprite, t, w, h, now()}; pictures.push_back(p); LOG("showing the picture of tick %llu", (ull)t);
}
static const Picture *picture_for(uint64_t t) {              // the closest one, if it is not far away
  auto &all = replay->pictures; if (all.empty() || !with_pictures) return nullptr;
  auto b = all.lower_bound(t); uint64_t best = b == all.end() ? *std::prev(b) : *b; if (b != all.begin()) if (uint64_t a = *std::prev(b); best < t || t - a < best - t) best = a;
  if ((best > t ? best - t : t - best) > distance * 3 / 2) return nullptr;
  for (auto &p : pictures) if (p.tick == best) { p.used = now(); return &p; }
  wanted_picture = best; const Picture *last = nullptr; for (auto &p : pictures) if (!last || p.used > last->used) last = &p;
  return last && now() - last->used < .2 && !broken.count(best) ? last : nullptr;      // the one before stays until then: no flicker
}
static void draw_picture(uint8_t *g, const Picture &p, int x, int y, int w, int h) {
  // Each pixel stands for about 5 x 5 of the picture's, but the graphics card looks at 2 x 2 only. So: the average of four, with other ones each time.
  int at[2] = {x, y}, size[2] = {w, h}, d = std::max(1, p.w / w / 2);
  for (int i = 0; i < 4; i++) {
    int part[4] = {i % 2 * d, i / 2 * d, p.w - d, p.h - d}; float opacity = 1.f / (i + 1);
    L->as<void (*)(void *, const void *, const int *, const int *, const int *, const float *, bool)>(L->draw_image)(g, p.image, at, size, part, &opacity, false);
  }
}
// The first part without checkpoints: its end, or 0.
static uint64_t first_gap() {
  uint64_t last = first_tick; if (!enough_space || !shown_end || shown_end < distance + 120) return 0;
  for (uint64_t p : replay->points) { if (p > last + distance * 2) return p; last = p; }
  return shown_end > last + distance * 2 ? shown_end - 60 : 0;
}

// ---- drawing ----
static std::string shown_name(const Path &p) { return seek::Replay::clean(p.filename().u8string(), 200); }      // it may be a stranger's file
struct Color { float r, g, b, a; }; struct Rect { int x, y, w, h; }; struct Point { int x, y; };
static Color color(float r, float g, float b, float a = 1) { if (*L->premultiply.p) { r *= a; g *= a; b *= a; } return {r, g, b, a}; }
static std::string clock_text(uint64_t t) {
  char b[32]; unsigned s = t / 60;
  if (shown_end >= 216000) snprintf(b, sizeof b, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60); else snprintf(b, sizeof b, "%02u:%02u", s / 60, s % 60);
  return b;
}
static std::string gb(uint64_t n) { char b[32]; snprintf(b, sizeof b, n < 95000000 ? "%.0f MB" : "%.1f GB", n < 95000000 ? n / 1e6 : n / 1e9); return b; }
static int quick_bar_rows() {
  uint8_t *s = L->g_settings > 0 && L->quick_rows > 0 ? field<uint8_t *>(global(), L->g_settings) : nullptr; int n = s ? s[L->quick_rows] : 2;
  return n > 2 && n <= 4 ? n : 2;                            // the shortcuts next to it have two
}
static void draw(uint8_t *g) {
  int W = field<int16_t>(global(), 0), H = field<int16_t>(global(), 4);
  auto S = [](int v) { return (int)L->as<Scaled (*)(Scaled)>(L->scaled)(v); };
  auto rect = [&](int x, int y, int w, int h, Color c) { Rect r{x, y, w, h}; if (w > 0) L->as<void (*)(void *, const Rect *, const Color *)>(L->fill_rect)(g, &r, &c); };
  auto text = [&](int x, int y, const std::string &s, Color c) {
    Point p{x, y}; L->as<void (*)(void *, const Point *, std::string_view, const Color *, void *, int, int)>(L->text_lines)(g, &p, s, &c, font, 0, 0); };      // the first 0: agui::RichTextSetting, no [color=...] or [img=...]: names come from other people too
  auto width = [&](const std::string &s) { return L->as<int (*)(void *, std::string_view, int, double)>(L->text_width)(font, s, 0, 1); };
  auto centered = [&](int x, int y, const std::string &s, Color c) { text(x - width(s) / 2, y, s, c); };
  field<uint64_t>(g, L->graphics_offset) = 0;                                // offset of the last drawn widget
  int line = virt<int (*)(void *)>(font, 8)(font), side = width("0:00:00") + S(24);
  bar.x = S(12) + side; bar.w = W - 2 * bar.x; bar.h = S(16);
  int panel_h = S(8) + bar.h + S(4) + line + S(4), top = H - S(32 + 40 * quick_bar_rows()) - panel_h;
  bar.y = top + S(8); bar.hit0 = top; bar.hit1 = top + panel_h;
  auto X = [&](uint64_t t) { return bar.x + (int)((double)bar.w * std::min(t, shown_end) / shown_end); };
  Color white = color(1, 1, 1), grey = color(.7, .7, .7), orange = color(1, .63, .2), blue = color(.35, .8, 1);
  rect(S(12), top, W - S(24), panel_h, color(.1, .1, .1, .85));
  rect(bar.x, bar.y, bar.w, bar.h, color(.25, .25, .25));
  // parts that have checkpoints, so that going there is quick
  uint64_t from = 0, to = 0; auto &points = replay->points;
  auto part = [&] { rect(X(from), bar.y, X(to) - X(from), bar.h, color(.42, .42, .42)); };
  for (uint64_t p : points) { if (p > to + distance * 3 / 2) { part(); from = p; } to = p + distance; }
  part();
  uint64_t at = state && !prepare_all.on ? target : shown_tick;
  rect(bar.x, bar.y + bar.h / 4, X(shown_tick) - bar.x, bar.h - bar.h / 4 * 2, orange);
  if (points.size() * S(4) < (size_t)bar.w) for (uint64_t p : points) rect(X(p), bar.y + bar.h - S(4), 1, S(4), grey);
  static const int steps[] = {5, 10, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 18000, 36000};
  for (int s : steps) {
    if ((double)bar.w * s * 60 / shown_end < width("0:00:00") * 2 && s != 36000) continue;
    for (uint64_t t = 0; t <= shown_end; t += s * 60) { rect(X(t), bar.y + bar.h, 1, S(4), grey); centered(X(t), bar.y + bar.h + S(4), clock_text(t), grey); }
    break;
  }
  for (auto &m : replay->marks) { int x = X(m.first); rect(x - S(1), bar.y - S(2), S(3), bar.h + S(2), blue); rect(x - S(3), bar.y - S(6), S(7), S(4), blue); }
  rect(X(at) - S(1), bar.y - S(3), S(3), bar.h + S(6), white);
  int ty = bar.y + (bar.h - line) / 2;
  centered(S(12) + side / 2, ty, clock_text(at), white);
  centered(W - S(12) - side / 2, ty, clock_text(shown_end), grey);
  int row = frames_row ? line + S(10) : 0, raised = 0, left_raised = 0;       // the buttons for single ticks are directly above the timeline, in the middle; raised: what is at the right (the disk) or left is above them, in a narrow window
  auto bw = [&](const char *s) { return width(s) + S(20); };
  int half = width("tick 00,000,000   0:00:00 +00") / 2 + S(12), frames_half = half + std::max(bw("-1") + bw("-5") + bw("-60"), bw("+1") + bw("+5") + bw("+60")) + S(18);
  auto bubble = [&](int x, const std::string &s, int up = 0, const Picture *p = nullptr) {      // with a picture above the text
    int pw = p ? S(384) : 0, ph = p ? pw * p->h / p->w : 0, w = std::max(width(s) + S(16), p ? pw + S(8) : 0), h = line + S(8) + (p ? ph + S(4) : 0), y = top - up - h - S(2), l = std::max(S(12), std::min(x - w / 2, W - S(12) - w));
    rect(l, y, w, h, color(.1, .1, .1, .92)); if (p) draw_picture(g, *p, l + (w - pw) / 2, y + S(4), pw, ph);
    if (p) centered(l + w / 2, y + h - line - S(4), s, white); else text(l + S(8), y + S(4), s, white); };
  // How much disk space the checkpoints use, as the program never deletes any: at the start, with the mouse on the timeline, or when it is much
  bool much = replay->bytes > replay->limit / 5 * 4 || replay->available < replay->keep_free * 2, near_it = over_disk() || sharing.open || std::any_of(buttons, buttons + button_count, [](auto &b) { return (b.what == SHARE || b.what == PREPARE || b.what == PLAY) && over(b); }) || (mouse.x >= S(12) && mouse.x < W - S(12) && mouse.y >= top && mouse.y < top + panel_h);
  if (!disk_until) disk_until = now() + 20;
  if (near_it) disk_until = std::max(disk_until, now() + 1.5);                // time to reach it with the mouse
  disk.w = 0; button_count = 0; share_box.w = 0;
  std::string on_screen = "timeline " + std::to_string(bar.x) + "," + std::to_string(bar.y + bar.h / 2) + "," + std::to_string(bar.w);
  auto button = [&](int x, int y, const std::string &s, Ask what, int value = 0) {                 // returns its right side
    Button b{x, y, width(s) + S(20), line + S(8), what, value}; bool on = over(b);
    rect(b.x, b.y, b.w, b.h, on ? color(1, .63, .2) : color(.4, .4, .4)); text(x + S(10), y + S(4), s, on ? color(0, 0, 0) : white); buttons[button_count++] = b;
    if (testing) on_screen += "|" + s + " " + std::to_string(b.x + b.w / 2) + "," + std::to_string(b.y + b.h / 2);
    return x + b.w; };
  if (much || now() < disk_until) {
    std::string s = "Checkpoints: this replay " + gb(replay->bytes) + ", all replays " + gb(replay->all) + (replay->available == replay->unknown ? "" : "; " + gb(replay->available) + " free on the disk"), o = "Open folder", t = "Share...", p = "Prepare all...", l = "Play from here";
    bool share = !points.empty() && !prepare_all.on, prepare = !prepare_all.on && max_bytes && first_gap(), play = !prepare_all.on && orig_step;
    int w = width(s) + S(20) + bw(o.c_str()), h = line + S(8), left = S(12) + (prepare ? bw(p.c_str()) + S(4) : 0) + (share ? bw(t.c_str()) + S(4) : 0) + (play ? bw(l.c_str()) : 0);
    if (W - S(12) - w < W / 2 + frames_half + S(6)) raised = row;
    if (left > W / 2 - frames_half - S(6)) left_raised = row;
    disk = {W - S(12) - w, top - h - S(2) - raised, w, h};
    rect(disk.x, disk.y, w, h, color(.1, .1, .1, .92)); text(disk.x + S(8), disk.y + S(4), s, much ? orange : grey);
    button(disk.x + w - bw(o.c_str()), disk.y, o, OPEN_FOLDER);
    int x = S(12), y = top - h - S(2) - left_raised; if (prepare) x = button(x, y, p, PREPARE) + S(4);
    if (share) x = button(x, y, t, SHARE) + S(4);
    if (play) button(x, y, l, PLAY);
  }
  if (frames_row) {
    uint64_t t = at; std::string n = std::to_string(t), s; for (size_t i = 0; i < n.size(); i++) { if (i && (n.size() - i) % 3 == 0) s += ','; s += n[i]; }
    s = "tick " + s + "   " + clock_text(t) + " +" + std::to_string(t % 60); int y = top - line - S(10), l = W / 2 - half, r = W / 2 + half;
    rect(W / 2 - frames_half, y - S(2), 2 * frames_half, line + S(12), color(.1, .1, .1, .92)); centered(W / 2, y + S(4), s, white);
    for (int v : {1, 5, 60}) { std::string b = "-" + std::to_string(v), f = "+" + std::to_string(v); l -= bw(b.c_str()); button(l, y, b, FRAMES, -v); l -= S(6); r = button(r, y, f, FRAMES, v) + S(6); }
  }
  // A larger box in the middle: how far the seek is, or that it is ready
  auto box = [&](const std::string &s, double part) {
    int w = std::max(width(s) + S(32), S(260)), h = line + S(24) + (part >= 0 ? S(14) : 0), x = (W - w) / 2, y = top - h - S(40) - raised;
    rect(x, y, w, h, color(.1, .1, .1, .92)); centered(W / 2, y + S(10), s, white);
    if (part >= 0) { rect(x + S(16), y + line + S(16), w - S(32), S(8), color(.25, .25, .25)); rect(x + S(16), y + line + S(16), (int)((w - S(32)) * std::min(part, 1.)), S(8), orange); }
    hint = {x, y, w, h}; };
  auto dialog = [&] {
    auto job = sharing.job; std::string a, b; double part = -1; bool finished = job && job->finished;
    if (!job) {
      a = "Save a copy of this replay with checkpoints in it: others can go there at once"; b = "About " + gb(sharing.size) + ". The moments that you marked (F7) are always included";
    } else if (!finished) { a = "Saving checkpoint " + std::to_string(std::min(job->done + 1, job->count)) + " of " + std::to_string(job->count); part = (double)job->done / job->count; }
    else if (!job->error.empty()) a = "Could not save it: " + job->error;
    else { a = "Saved, " + gb(job->size) + ". It is in your saves, and works like any other save:"; b = shown_name(job->file); }
    int bh = line + S(8), w = std::min(std::max({width(a), width(b), S(300)}) + S(32), W - S(24)), h = S(10) + line + S(10) + (job ? 0 : bh + S(8)) + (part >= 0 ? S(18) : 0) + (b.empty() ? 0 : line + S(10)) + bh + S(12), x = (W - w) / 2, y = top - h - S(40) - raised;
    share_box = {x, y, w, h}; rect(x, y, w, h, color(.1, .1, .1, .95)); y += S(10); centered(W / 2, y, a, white); y += line + S(10);
    if (!job) {
      std::string n = std::to_string(sharing.chosen.size()) + (sharing.chosen.size() == 1 ? " checkpoint" : " checkpoints"); int half = width("0000 checkpoints") / 2 + S(12);
      button(W / 2 - half - S(20) - width("-"), y, "-", SHARE_MORE, -1); centered(W / 2, y + S(4), n, orange); button(W / 2 + half, y, "+", SHARE_MORE, 1); y += bh + S(8);
    }
    if (part >= 0) { rect(x + S(16), y, w - S(32), S(8), color(.25, .25, .25)); rect(x + S(16), y, (int)((w - S(32)) * part), S(8), orange); y += S(18); }
    if (!b.empty()) { centered(W / 2, y, b, job ? white : grey); y += line + S(10); }
    std::string yes = !job ? "Save" : finished && job->error.empty() ? "Open folder" : "", no = finished ? "Close" : "Cancel";
    int l = W / 2 - (width(no) + S(20) + (yes.empty() ? 0 : width(yes) + S(32))) / 2;
    if (!yes.empty()) l = button(l, y, yes, job ? SHARE_FOLDER : SHARE_SAVE) + S(12);
    button(l, y, no, SHARE_CLOSE); };
  if (sharing.open && !sharing.job) for (uint64_t p : sharing.chosen) rect(X(p) - S(1), bar.y, S(2), bar.h, color(.4, 1, .4));      // which ones
  auto preparing = [&] {                                                     // what is done, and how fast it goes
    auto &p = prepare_all.pace; std::string b, a = "Preparing the replay: " + clock_text(shown_tick) + " of " + clock_text(shown_end); double part = (double)shown_tick / shown_end;
    if (p.size() > 1 && p.back().second > p[0].second) {
      double speed = (p.back().second - p[0].second) / 60. / (p.back().first - p[0].first), left = (shown_end - shown_tick) / 60. / speed / 60; char c[100];
      snprintf(c, sizeof c, "%.*fx speed; at this speed %.0f min left. Later parts of a run are slower", speed < 10 ? 1 : 0, speed, std::ceil(left)); b = c;
    }
    if (b.empty()) b = "You can leave it alone. It stops if you go somewhere else";
    int bh = line + S(8), w = std::min(std::max({width(a), width(b), S(300)}) + S(32), W - S(24)), h = S(10) + line + S(10) + S(18) + line + S(10) + bh + S(12), x = (W - w) / 2, y = top - h - S(40) - raised;
    share_box = {x, y, w, h}; rect(x, y, w, h, color(.1, .1, .1, .95)); y += S(10); centered(W / 2, y, a, white); y += line + S(10);
    rect(x + S(16), y, w - S(32), S(8), color(.25, .25, .25)); rect(x + S(16), y, (int)((w - S(32)) * std::min(part, 1.)), S(8), orange); y += S(18); centered(W / 2, y, b, grey); y += line + S(10);
    button(W / 2 - width("Stop") / 2 - S(10), y, "Stop", STOP); };
  if (visit.want) box("Saving a copy of this moment, to play from here", -1);
  else if (sharing.open && !state && !naming) dialog();
  else if (state == STEPPING && now() - processed > 1) box("Factorio waits until you close its window (\"Continue\"), then it goes on to " + clock_text(target), -1);
  else if (prepare_all.on) preparing();
  else if (naming && !state) box("Name of this moment: " + name + "_    (Enter; Escape: cancel)", -1);
  else if (state && loading) box("Going to " + clock_text(target) + ": loading", 0);
  else if (state == STEPPING && target > step_from && now() - started > .4) {
    double part = shown_tick > step_from ? (double)(shown_tick - step_from) / (target - step_from) : 0;
    box("Going to " + clock_text(target) + ": " + std::to_string((int)(part * 100)) + " %", part);
  } else if (waiting && !state) box("Ready: click here or press Space to play", -1);
  if (over_bar()) {
    if (auto m = mark_at(mouse.x); m != replay->marks.end()) bubble(X(m->first), clock_text(m->first) + (m->second.empty() ? "" : "  " + m->second), row, picture_for(m->first));
    else { rect(std::max(bar.x, std::min((int)mouse.x, bar.x + bar.w)), bar.y - S(3), 1, bar.h + S(6), white); bubble(mouse.x, clock_text(tick_at(mouse.x)), row, picture_for(tick_at(mouse.x))); }
  } else if (!notice.empty()) {
    if (!notice_until) notice_until = now() + 20;
    int up = 0, step = line + S(10), end = S(12) + width(notice) + S(24);      // above the buttons at the left, and what is at the right if it is long
    auto free = [&](int up) { int x = disk.w && raised == up ? disk.x : W; for (int i = 0; i < button_count; i++) if (auto &b = buttons[i]; ((b.what == SHARE || b.what == PREPARE || b.what == PLAY) && left_raised == up) || (b.what == FRAMES && !up)) x = std::min(x, b.x - S(10)); return x; };
    while (up < 2 * step && end > free(up)) up += step;
    if (now() < notice_until) bubble(0, notice, up); else notice.clear();
  }
  if (testing && on_screen != told) { told = on_screen; LOG("on the screen: %s", told.c_str()); }      // where a test can click
}
// In the real game: two buttons at the top, where the game has nothing.
static void draw_visit(uint8_t *g) {
  int W = field<int16_t>(global(), 0);
  auto S = [](int v) { return (int)L->as<Scaled (*)(Scaled)>(L->scaled)(v); };
  auto rect = [&](int x, int y, int w, int h, Color c) { Rect r{x, y, w, h}; L->as<void (*)(void *, const Rect *, const Color *)>(L->fill_rect)(g, &r, &c); };
  auto text = [&](int x, int y, const std::string &s, Color c) { Point p{x, y}; L->as<void (*)(void *, const Point *, std::string_view, const Color *, void *, int, int)>(L->text_lines)(g, &p, s, &c, font, 0, 0); };
  auto width = [&](const std::string &s) { return L->as<int (*)(void *, std::string_view, int, double)>(L->text_width)(font, s, 0, 1); };
  field<uint64_t>(g, L->graphics_offset) = 0; button_count = 0; std::string on_screen = "playing from " + std::to_string(visit.tick);
  int line = virt<int (*)(void *)>(font, 8)(font); Color white = color(1, 1, 1);
  std::string a = now() < visit.why_until ? visit.why : visit.want ? "Going back to the replay" : "A copy of the replay at " + clock_text(visit.tick) + (visit.running ? ": you play" : ": time stands still"), b[] = {visit.running ? "Stop time" : "Let time run", "Back to the replay"}; Ask what[] = {RUN, BACK};
  auto bw = [&](const std::string &s) { return width(s) + S(20); };
  int h = line + S(20), w = S(12) + width(a) + S(12) + (visit.want ? 0 : bw(b[0]) + S(6) + bw(b[1]) + S(6)), x = (W - w) / 2, y = S(6); visit_box = {x, y, w, h};
  rect(x, y, w, h, color(.1, .1, .1, .92)); text(x + S(12), y + S(10), a, white); x += S(12) + width(a) + S(12);
  if (!visit.want) for (int i = 0; i < 2; i++) {
    Button u{x, y + S(6), bw(b[i]), line + S(8), what[i], 0}; bool on = over(u); buttons[button_count++] = u;
    rect(u.x, u.y, u.w, u.h, on ? color(1, .63, .2) : color(.4, .4, .4)); text(x + S(10), y + S(10), b[i], on ? color(0, 0, 0) : white); x += u.w + S(6);
    on_screen += "|" + b[i] + " " + std::to_string(u.x + u.w / 2) + "," + std::to_string(u.y + u.h / 2);
  }
  if (testing && on_screen != told) { told = on_screen; LOG("on the screen: %s", told.c_str()); }
}
static void end_visit(); static bool box_is_open();
static void prepare(uint8_t *renderer) {
  orig_prepare(renderer); if (now() - processed > 3) mute(true);
  if (visit.scenario && field<uint8_t *>(global(), L->g_scenario) != visit.scenario) end_visit();      // the user left it: to the main menu, or to another game
  if (visit.on && !visit.scenario && !field<uint8_t *>(global(), L->g_scenario) && !box_is_open()) { LOG("the game could not open the copy"); end_visit(); }      // the user is in the main menu
  static int unseen; if (visit.seen) unseen = 0; else if (visit.scenario && unseen < 2) unseen++;
  visit.menu = unseen == 2;                                  // a menu of the game is open
  visit.seen = false;
  uint8_t *g = field<uint8_t *>(*(void **)L->gui.p, L->gui_graphics);
  if (field<uint8_t *>(g, L->graphics_queue) != renderer + L->r_queue) return;  // drawing something else, such as a screenshot
  if (frames_without < 1000) frames_without++;
  if (in_visit() && font) draw_visit(g); else if (shown() && font) draw(g); else if (testing && told != "nothing") LOG("on the screen: %s", (told = "nothing").c_str());
  if (settling) settling--;
  if (state == WANTED) state = DRAWN;
  if (visit.want == WANTED) visit.want = DRAWN;
}

// The replay's own panel: tells that a replay is on the screen, and has a font.
static void logic(uint8_t *gui, double dt) {
  gui_seen = now(); frames_without = 0;
  for (uint8_t *style = gui + L->gui_label + L->label_style_at; style; style = field<uint8_t *>(style, L->style_parent)) if ((font = field<void *>(style, L->style_font))) break;
  orig_logic(gui, dt);
  // After a checkpoint was loaded, this new panel shows the first player. Choose the one from before in its list, as the user would.
  auto *scenario = field<uint8_t *>(global(), L->g_scenario);
  if (settling || !scenario || !replay || L->gui_players < 0 || !L->set_index || !L->select_player || !is_replay(scenario)) return;
  auto **b = players(scenario), **e = players(scenario, 8), **p = std::find(b, e, field<uint8_t *>(game_of(scenario), L->game_player));
  if (p == e) return;
  static size_t seen = -1;                                                            // for the tests
  if ((size_t)(p - b) != seen) { seen = p - b; LOG("watching player %zu of %zu", seen, (size_t)(e - b)); }
  if ((size_t)(p - b) != connected) player = connected = p - b;                       // the user chose this one
  else if (player != connected && player < (size_t)(e - b)) {
    connected = player; L->as<void (*)(void *, int)>(L->set_index)(field<void *>(gui, L->gui_players), (int)player);     // only the text
    L->as<void (*)(void *)>(L->select_player)(gui);
  }
}
// Hooked through its vtable, as the free camera hooks the function itself and must find it unchanged.
static void hook_logic() {
  auto **v = (uint8_t **)L->vt_replay_gui.p;
  const size_t n = L->vt_replay_gui.size ? L->vt_replay_gui.size / 8 : 200;      // (Windows does not tell the size)
  for (size_t i = VT / 8; i < n; i++) if (v[i] == L->logic.p) {
#ifdef _WIN32
    DWORD old; if (!VirtualProtect(v + i, 8, PAGE_READWRITE, &old)) break;
    orig_logic = (decltype(orig_logic))v[i]; v[i] = (uint8_t *)logic; VirtualProtect(v + i, 8, old, &old); return;
#else
    auto *pg = (void *)((uintptr_t)(v + i) & ~4095ul); mprotect(pg, 8192, PROT_READ | PROT_WRITE);
    orig_logic = (decltype(orig_logic))v[i]; v[i] = (uint8_t *)logic; mprotect(pg, 8192, PROT_READ); return;
#endif
  }
  LOG("the replay's panel was not found: no timeline");
}

// ---- seeking ----
static void tell(const std::string &s) { LOG("%s", s.c_str()); notice = s; notice_until = 0; }
#ifndef _WIN32
// Starts another program, without this library.
static void run(std::vector<std::string> args) {
  // Not our open files: the game knows by a lock on one of them that it is running, and the file manager would keep that.
  std::error_code ec; for (auto &d : std::filesystem::directory_iterator("/proc/self/fd", ec)) if (int fd = atoi(d.path().filename().c_str()); fd > 2) fcntl(fd, F_SETFD, FD_CLOEXEC);
  std::vector<std::string> keep; std::vector<char *> env, argv;
  for (char **e = environ; *e; e++) if (strncmp(*e, "LD_PRELOAD=", 11)) keep.push_back(*e);
  for (auto &k : keep) env.push_back(k.data());
  for (auto &a : args) argv.push_back(a.data());
  env.push_back(nullptr); argv.push_back(nullptr); pid_t pid;
  if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), env.data()) == 0) std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
}
#endif
// In the file manager, so that the user can delete what is not needed any more.
static void open_folder(const Path &p) {
#ifdef _WIN32
  Path q = p / ""; q.make_preferred();       // (with a \\ at the end it can only be a folder)
  ShellExecuteW(nullptr, L"open", q.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
  run({"xdg-open", p.string()});
#endif
  LOG("opening %s", p.u8string().c_str());
}
#ifdef _WIN32
static unsigned long process_id() { return GetCurrentProcessId(); }
#else
static unsigned long process_id() { return getpid(); }
#endif
// Two games may show the same replay. The end must be ".zip", otherwise the game adds it when it saves.
static Path temporary(const char *what) { return replay->store / (std::string(what) + "-" + std::to_string(process_id()) + ".zip"); }
// Autosaves and other saves of this run become checkpoints, in the background: copying many of them takes some seconds.
static std::shared_ptr<Job> finding; static std::string found_text;
static void find_saves(const Path &saves) {
  auto job = std::make_shared<Job>(); auto r = std::make_shared<seek::Replay>(*replay); std::vector<Path> folders{r->path.parent_path()}; if (!saves.empty()) folders.push_back(saves);
  auto tmp = temporary("found"); finding = job;
  std::thread([job, r, folders, tmp] {
    double t0 = now(); size_t n = 0;
    try { n = r->adopt(folders, tmp, job->count, job->cancel); } catch (const std::exception &e) { LOG("looking for saves of this run: %s", e.what()); }
    job->done = n; LOG("saves of this run: %zu used as checkpoints, %zu without space for them, %.2f s", n, job->count, now() - t0); job->finished = true;
  }).detach();
}
static void look_at_found() {
  if (finding && finding->finished) {
    size_t n = finding->done, left = finding->count; finding.reset(); if (n) replay->count();
    if (n) found_text = "Found " + std::to_string(n) + (n == 1 ? " save" : " saves") + " of this run: you can jump there at once"; else if (left) found_text = "Found saves of this run";
    if (left) found_text += ". No space for " + std::to_string(left) + " of them";
  }
  if (!found_text.empty() && notice.empty()) { tell(found_text); found_text.clear(); }       // one message after the other
}
// The user opens a replay.
static void forget_near(); static void drop_copy(); static void look_at_copy(bool);
static uint64_t loaded_from;                     // the checkpoint with which the running game began
static uint8_t *load(const GamePath &path, const GamePath &temp) {
  static bool first = true;
  if (first) {                                   // before the free camera does it, to see clicks first
    first = false; hook_logic(); atexit([] { try { end_visit(); forget_near(); } catch (...) {} });      // (registered now, it runs before `replay` is destroyed)
#ifndef _WIN32
    L->as<bool (*)(int (*)(void *, uint8_t *), void *)>(L->add_watch)(on_event, nullptr);
#endif
  }
  if (finding) { finding->cancel = true; finding.reset(); }
  found_text.clear(); look_at_copy(false); drop_copy(); visit.want = NONE; end_visit(); forget_near(); forget_pictures(); prepare_all.on = false; stepping_back = 0; sharing.open = false; naming = false; take_asked(); state = NONE; shown_end = 0; before = JUST_OPENED; noted = at_end = waiting = loading = bad_state = no_space = false; failures = 0; last_made = named = loaded_from = 0; player = connected = 0; refused.clear(); take_asked(); disk_until = 0; replay.reset();
#ifndef _WIN32
  if (const char *s = getenv("SEEK_DIR")) folder = s;
#endif
  Path where = folder, saves, t = temp.get();     // next to "saves"; `temp` is <the game's own folder>/temp/...
  for (Path p = t; p.has_relative_path(); p = p.parent_path()) if (p.filename() == "temp") { saves = p.parent_path() / "saves"; if (where.empty()) where = p.parent_path() / "replay-checkpoints"; break; }
  uint8_t *s = orig_load(path, temp);
  try {
    replay.reset(); if (where.empty()) throw std::runtime_error("no folder for checkpoints found (SEEK_DIR sets one)");
    replay = std::make_unique<seek::Replay>(path.get(), where, max_bytes, free_bytes); distance = every; last_save = 0; planned = false; enough_space = max_bytes > 0; notice.clear(); bool first_use = !replay->all;
    try {
      size_t left_out; double t0 = now(); if (size_t n = replay->unpack_shared(left_out); n || left_out) {
        LOG("unpacked the checkpoints in the save, %.1f s", now() - t0);
        tell("This replay came with " + std::to_string(n + left_out) + " checkpoints" + (left_out ? ", but there is too little disk space for " + std::to_string(left_out) + " of them" : ""));
      }
    } catch (const std::exception &e) { replay->count(); tell(std::string("Cannot use the checkpoints in this save: ") + e.what()); }
    LOG("%s: %zu checkpoints, %llu MB in %s", shown_name(path.get()).c_str(), replay->points.size(), (ull)replay->bytes / 1000000, replay->store.u8string().c_str());
    if (first_use && notice.empty() && max_bytes) tell("Seeking saves checkpoints on your disk, up to " + gb(max_bytes) + " for each replay. They are never deleted automatically");
    if (max_bytes) find_saves(saves);
  } catch (const std::exception &e) { LOG("no seeking in this replay: %s", e.what()); }
  return s;
}

static void no_more(const char *why) {
  enough_space = false;
  tell(std::string(why) + ": no more checkpoints. They use " + gb(replay->all) + " in " + replay->store.parent_path().u8string());
}
static uint64_t checkpoint_size() {
  std::error_code ec; uint64_t size = replay->save_size;
  if (!replay->points.empty()) if (auto n = std::filesystem::file_size(replay->file(*replay->points.rbegin()), ec); !ec) size = std::max<uint64_t>(size, n);
  return size * 4 / 3 + 1;
}
// The distance between checkpoints for which there is space until the end. The save itself is about as large as the largest checkpoint.
static void plan() {
  uint64_t d = replay->plan(shown_end, every, checkpoint_size());
  bool limit = replay->limited(); std::string size = gb(replay->limit) + " for this replay";
  no_space = !d; if (!d) return no_more((limit ? "The limit of " + size + " (SEEK_MAX_GB) is reached" : planned ? "Too little disk space" : "No disk space").c_str());
  if (d > distance) { distance = d; tell((limit ? "To stay below " + size + " (SEEK_MAX_GB): a checkpoint only every " : "Little disk space: a checkpoint only every ") + clock_text(d)); }
  planned = true;
}
static bool for_now;                             // the checkpoint that is being saved is the temporary one
static void forget_near() { std::error_code ec; if (replay && replay->near_tick) { replay->near_tick = 0; std::filesystem::remove(replay->near_file, ec); } }
static bool keep_file(const Path &tmp, uint64_t t, std::error_code &ec) {
  if (for_now) {
    forget_near(); replay->near_file = temporary("near"); std::filesystem::rename(tmp, replay->near_file, ec); if (!ec) replay->near_tick = t;
    return !ec;
  }
  for (int i = 0; std::filesystem::rename(tmp, replay->file(t), ec), ec && i < 5; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));    // a virus scanner?
  if (ec) return false;
  replay->add(t); last_made = t; return true;
}
// Linux: a copy of the game (fork) saves while the game goes on, as the game itself does with its setting non-blocking-saving. If a copy
// crashes or hangs, the next one is saved in the normal way; after the second time all of them. SEEK_FORK=0: always in the normal way. Not on Windows: only 2.1 can
// do it there, "extremely experimental" and off by default.
static struct { int pid, from; uint64_t tick; double started, blocked; Path tmp; bool for_now; } copy;      // pid: 0 if there is none
#ifdef _WIN32
static void drop_copy() {}
static void look_at_copy(bool) {}
static bool save_in_copy(uint8_t *, const Path &) { return false; }
#else
static int copy_failures; static bool skip_copy;
// The game waits for all of its children now and then. If it has seen the end of this one, the number may already belong to another process.
static void end_copy() { if (!waitpid(copy.pid, nullptr, WNOHANG)) { kill(copy.pid, SIGKILL); while (waitpid(copy.pid, nullptr, 0) < 0 && errno == EINTR) {} } close(copy.from); copy.pid = 0; }
static void remove_copy_files() { std::error_code ec; Path p = copy.tmp; std::filesystem::remove(p, ec); std::filesystem::remove(p.replace_extension(".tmp.zip"), ec); }      // the game writes to the second one first
static void drop_copy() { if (!copy.pid) return; end_copy(); remove_copy_files(); }
static void look_at_copy(bool wait) {                         // is it ready?
  if (!copy.pid) return;
  pollfd p{copy.from, POLLIN, 0}; double most = 40; int n; char c = 0;
  do n = poll(&p, 1, wait ? (int)(std::max(0., copy.started + most - now()) * 1000) : 0); while (n < 0 && errno == EINTR);
  if (!n && !wait && now() - copy.started < most) return;     // (with `wait` there is none afterwards)
  bool ok = n > 0 && read(copy.from, &c, 1) == 1 && c == 'k'; end_copy(); std::error_code ec;
  for_now = copy.for_now; bool kept = ok && keep_file(copy.tmp, copy.tick, ec); for_now = false;
  if (kept) { failures = copy_failures = 0; LOG("checkpoint at tick %llu, %.3f s, in the background %.2f s", (ull)copy.tick, copy.blocked, now() - copy.started); return; }
  remove_copy_files(); copy_failures++; skip_copy = true; last_save = std::min(last_save, copy.tick > distance ? copy.tick - distance : 0);             // soon again
  LOG("checkpoint at tick %llu: not saved in the background, so the next one in the normal way", (ull)copy.tick);
}
// The copy shares the memory of the game, but what the game changes meanwhile exists twice. At worst that is everything.
static bool enough_memory() {
  auto kb = [](const char *file, const char *name) { std::ifstream f(file); std::string s; while (std::getline(f, s)) if (!s.compare(0, strlen(name), name)) return atoll(s.c_str() + strlen(name)); return 0ll; };
  long long free = kb("/proc/meminfo", "MemAvailable:"), game = kb("/proc/self/status", "RssAnon:"); bool ok = !free || free > game / 2 + 1000000;
  static bool was = true; if (ok != was) LOG("%s memory for saving in the background: %.1f GB free, the game uses %.1f GB", ok ? "enough" : "too little", free / 1e6, game / 1e6);
  return was = ok;
}
static bool save_in_copy(uint8_t *scenario, const Path &tmp) {
  static const bool wanted = [] { const char *s = getenv("SEEK_FORK"); return !s || strcmp(s, "0"); }(); int p[2];
  if (std::exchange(skip_copy, false) || copy_failures > 1 || !wanted || !enough_memory() || pipe2(p, O_CLOEXEC)) return false;
  double t0 = now(); pid_t parent = getpid(), pid = fork();
  if (pid < 0) { close(p[0]); close(p[1]); return false; }
  if (!pid) {                                                // the copy: only this thread exists here
    prctl(PR_SET_PDEATHSIG, SIGKILL); if (getppid() != parent) _exit(1);
    for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE, SIGTERM, SIGINT}) signal(s, SIG_DFL);     // not the game's crash report
    if (nice(5)) {}
    if (int f = open("/proc/self/oom_score_adj", O_WRONLY | O_CLOEXEC); f >= 0) { if (write(f, "1000", 4)) {} close(f); }      // if the memory runs out: this process, not the game
    bool bad = caught([&] { L->as<void (*)(void *, const GamePath &, bool, void *)>(L->save_as)(scenario, GamePath(tmp), false, nullptr); });
    _exit(bad || write(p[1], "k", 1) != 1);
  }
  close(p[1]); copy = {pid, p[0], tick(scenario), t0, now() - t0, tmp, for_now}; return true;
}
#endif
// Saves the game as it is now. Returns what went wrong, or nothing, also if the copy is still at it.
static std::string save(uint8_t *scenario) {
  look_at_copy(true); uint64_t t = tick(scenario); double t0 = now(); Path tmp = temporary("saving"); std::error_code ec; std::string why = "the game cannot save";
  std::filesystem::create_directories(replay->store, ec);    // (the user may have deleted it)
  if (!for_now && save_in_copy(scenario, tmp)) { take_picture(scenario); return ""; }
  if (!caught([&] { L->as<void (*)(void *, const GamePath &, bool, void *)>(L->save_as)(scenario, GamePath(tmp), false, nullptr); })) {
    if (keep_file(tmp, t, ec)) why.clear(); else why = ec.message();
  }
  if (!why.empty()) { LOG("checkpoint at tick %llu: %s", (ull)t, why.c_str()); std::filesystem::remove(tmp, ec); return why; }
  failures = 0; LOG("%scheckpoint at tick %llu, %.2f s", for_now ? "temporary " : "", (ull)t, now() - t0); if (!for_now) take_picture(scenario);
  return why;
}
static void save_near(uint8_t *scenario) {
  uint64_t t = tick(scenario); if (t < 60 || bad_state || !max_bytes || !replay->usable(t)) return;
  replay->count(); if (replay->available < replay->keep_free + checkpoint_size()) return;
  look_at_copy(true); for_now = true; save(scenario); for_now = false; look_at_copy(true);
}
// The checkpoint of a mark: also when there is another one nearby, but not without disk space.
static std::string save_mark(uint8_t *scenario) {
  uint64_t t = tick(scenario); replay->count();
  if (t < 60 || replay->points.count(t) || (copy.pid && copy.tick == t)) return "";
  if (bad_state) return "the replay had an error before this";
  if (!replay->usable(t)) return "";                          // at the very end: going there starts from an earlier one
  return replay->room() < replay->bytes + checkpoint_size() ? replay->limited() ? "the limit for this replay is reached" : "too little disk space" : save(scenario);
}
static void checkpoint(uint8_t *scenario) {
  uint64_t t = tick(scenario); if (bad_state) return;
  if (!planned && enough_space) plan();
  if (!enough_space || t < 60 || t < last_save + distance || (state == STEPPING && t % 60)) return;
  look_at_copy(t >= last_save + distance * 3 / 2); if (copy.pid) return;      // still at the last one: a bit later then
  last_save = t; auto p = replay->points.lower_bound(t - std::min(t, distance / 2));
  if ((p != replay->points.end() && *p <= t + distance / 2) || !replay->usable(t)) return;
  replay->count(); uint64_t d = distance; plan(); if (!enough_space || distance != d) return;
  if (std::string why = save(scenario); !why.empty()) { if (++failures >= 3) no_more(("Cannot save there (" + why + ")").c_str()); }
}

// Leaves out one instruction of the game while a checkpoint is loaded: see join.h.
struct KeepLibrary {
  uint8_t was[8], *p = L->join.p; int n = L->join_reset; bool on;
  void write(const uint8_t *b) {
#ifdef _WIN32
    DWORD old; if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) throw std::runtime_error("cannot patch the game");
    memcpy(p, b, n); VirtualProtect(p, n, old, &old); FlushInstructionCache(GetCurrentProcess(), p, n);
#else
    auto *pg = (void *)((uintptr_t)p & ~4095ul); if (mprotect(pg, 8192, PROT_READ | PROT_WRITE | PROT_EXEC)) throw std::runtime_error("cannot patch the game");
    memcpy(p, b, n); mprotect(pg, 8192, PROT_READ | PROT_EXEC);
#endif
  }
  explicit KeepLibrary(bool on) : on(on) { static const uint8_t nothing[8] = {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90}; memcpy(was, p, n); if (on) write(nothing); }
  ~KeepLibrary() { if (on) try { write(was); } catch (const std::exception &) {} }
};

// Replaces the running game by a checkpoint (0: the start of the replay). First everything that can go wrong with the files,
// then the current game is closed. BAD: try another one, with or without a running game. FAILED: the game goes on unchanged.
enum Loaded { OK, BAD, FAILED };
static Loaded load_checkpoint(void *app, uint8_t *&scenario, uint64_t to) {
  double t0 = now(); Path save = replay->path;
  bool near_one = to && to == replay->near_tick;
  try {
    if (to) {
      std::error_code ec; std::filesystem::create_directories(replay->store, ec); save = temporary("start"); replay->start_at(to, save);
      auto size = std::filesystem::file_size(save, ec); auto s = std::filesystem::space(replay->store, ec);      // the game unpacks it once more
      if (!ec && s.available < size * 2) throw std::runtime_error("too little disk space");
    } else replay->check();
  }
  catch (const seek::BadCheckpoint &e) { LOG("checkpoint %llu: %s", (ull)to, e.what()); if (near_one) { forget_near(); return load_checkpoint(app, scenario, start_for(target)); } return BAD; }
  catch (const std::exception &e) { std::error_code ec; if (to) std::filesystem::remove(save, ec); tell(std::string("Cannot go there: ") + e.what()); return scenario ? FAILED : BAD; }
  double t1 = now();
#ifdef _WIN32
  int *keep_camera = &freecam_keep_view;
#else
  static int *keep_camera = (int *)dlsym(RTLD_DEFAULT, "freecam_keep_view");
#endif
  if (keep_camera) *keep_camera = 1;
  if (scenario) {                                // as AppManager::quitGameAndGoToMainMenu ...
    uint8_t *old = scenario;
    L->as<void (*)(void *)>(L->scenario_dtor)(old); L->as<void (*)(void *, size_t)>(L->op_delete)(old, L->scenario_size);
    scenario = nullptr;
    L->as<void (*)(void *)>(L->to_main_menu)(app);
  }
  double t2 = now();
  if (caught([&] { KeepLibrary k(to); scenario = orig_load(GamePath(save), field<GamePath>(field<void *>(global(), L->g_paths), L->p_temp)); })) {      // ... and as InLoadGameDialog::process
    LOG("the game cannot load checkpoint %llu", (ull)to); scenario = nullptr; if (keep_camera) *keep_camera = 0;
    std::error_code ec; if (to) { std::filesystem::remove(save, ec); if (near_one) forget_near(); else refused.push_back(to); }
    return BAD;
  }
  for (uint64_t t : refused) replay->refuse(t);
  refused.clear(); bad_state = false; connected = 0; settling = 5;
  // In the replay the first "player joins" does this. Without it the game crashes when the mouse is on an inventory.
  // Always the first player here, like the new panel; logic() then selects the right one.
  if (auto **b = players(scenario), **e = players(scenario, 8); b != e && !field<void *>(game_of(scenario), L->game_player)) {
    if (caught([&] { L->as<void (*)(void *, void *, bool)>(L->connect)(game_of(scenario), b[0], true); })) LOG("cannot connect to the player");
  }
  auto **s = L->as<void **(*)(size_t)>(L->op_new)(16); s[0] = L->vt_ingame.p + VT; s[1] = nullptr;
  L->as<void (*)(void *, void *)>(L->push_state)(app, s);
  if (to) { std::error_code ec; std::filesystem::remove(save, ec); }
  LOG("loaded tick %llu: %.2f s files, %.2f s closing, %.2f s loading", (ull)tick(scenario), t1 - t0, t2 - t1, now() - t2);
  last_save = loaded_from = to; if (to && !near_one && !player && replay->points.count(to)) take_picture(scenario);      // (now the first player is shown)
  gui_seen = now();              // gui_seen: for clicks made during the loading
  return OK;
}

static std::string mark_text(uint64_t t) { auto m = replay->marks.find(t); return clock_text(t) + (m == replay->marks.end() || m->second.empty() ? "" : " (" + m->second + ")"); }
static auto near_mark(uint64_t t, uint64_t distance) {        // the closest one
  auto best = replay->marks.end();
  for (auto m = replay->marks.begin(); m != replay->marks.end(); ++m) if (uint64_t d = m->first > t ? m->first - t : t - m->first; d <= distance) distance = d, best = m;
  return best;
}
// F7: the game waits for a name, then makes a checkpoint here. (Not before: Windows forgets what is typed while the game saves.) A mark under the mouse, or less than a second away, gets a new name instead.
static void mark(uint8_t *scenario) {
  uint64_t t = tick(scenario); new_mark = false;
  auto m = over_bar() ? mark_at(mouse.x) : replay->marks.end(); if (m == replay->marks.end()) m = near_mark(t, 60);
  if (m != replay->marks.end()) t = m->first;
  else {
    replay->marks[t] = ""; new_mark = true;
    if (!replay->write_marks()) { replay->marks.erase(t); naming = false; return tell("Cannot save the mark in " + replay->store.u8string()); }
  }
  LOG("mark at %llu", (ull)t);
  named = t; name = replay->marks[t]; naming = true; uint8_t *s = speed_of(scenario); pause_after = s[L->speed_paused]; set_speed(scenario, true, field<double>(s, L->speed_value));
}
static void end_naming(uint8_t *scenario, bool cancel = false) {
  naming = false; if (!named) return;
  replay->count();                                            // (reads the file again)
  while (!name.empty() && name.back() == ' ') name.pop_back();
  if (!cancel) replay->marks[named] = name; else if (new_mark) replay->marks.erase(named);
  if (!replay->write_marks()) tell("Cannot save the name in " + replay->store.u8string());
  if (cancel) LOG("not named"); else LOG("named %llu: %s", (ull)named, name.c_str());
  if (!cancel && new_mark && tick(scenario) == named) if (std::string why = save_mark(scenario); !why.empty()) tell("Marked, but without a checkpoint: " + why);
  named = 0; if (!pause_after) set_speed(scenario, false, field<double>(speed_of(scenario), L->speed_value));
}
static void unmark() {
  auto m = over_bar() ? mark_at(mouse.x) : replay->marks.end(); if (m == replay->marks.end()) m = near_mark(shown_tick, 300);
  if (m == replay->marks.end()) return tell("There is no mark here. Shift+F7 removes the mark under the mouse, or at this time");
  std::string what = mark_text(m->first); replay->marks.erase(m);
  tell(replay->write_marks() ? "Removed the mark at " + what : "Cannot save the marks in " + replay->store.u8string());
}
static void letter(uint32_t c) {
  if (c == 8) { while (!name.empty() && (name.back() & 0xc0) == 0x80) name.pop_back(); if (!name.empty()) name.pop_back(); return; }
  if (name.size() > 60) return;
  if (c < 0x80) name += (char)c; else if (c < 0x800) { name += (char)(0xc0 | c >> 6); name += (char)(0x80 | (c & 63)); }
  else if (c >= 0x10000) { name += (char)(0xf0 | c >> 18); for (int k : {12, 6, 0}) name += (char)(0x80 | (c >> k & 63)); }
  else { name += (char)(0xe0 | c >> 12); name += (char)(0x80 | (c >> 6 & 63)); name += (char)(0x80 | (c & 63)); }
}

// ---- sharing ----
static void choose_shared() { sharing.chosen = replay->choose(sharing.count); sharing.count = sharing.chosen.size(); sharing.size = replay->shared_size(sharing.chosen); }
static const uint64_t most_shared = 2000000000;               // it is put together in the memory, and nobody can download more
static void change_shared(int by) {
  if (!sharing.open || sharing.job) return;
  size_t n = std::max<int64_t>(1, std::min<int64_t>(replay->points.size(), (int64_t)sharing.chosen.size() + by)); if (n == sharing.chosen.size()) return;
  auto was = sharing.chosen; auto size = sharing.size; sharing.count = n; choose_shared();
  if (by > 0 && sharing.size > most_shared) { sharing.chosen = was; sharing.count = was.size(); sharing.size = size; }
}
static void save_shared() {
  if (sharing.job || sharing.chosen.empty()) return;
  auto job = std::make_shared<Job>(); job->count = sharing.chosen.size(); if (sharing.size > most_shared * 2) { job->error = "too large, over " + gb(most_shared * 2); job->finished = true; sharing.job = job; return; }
  auto r = std::make_shared<seek::Replay>(*replay); auto chosen = sharing.chosen; auto tmp = temporary("share");
  uint64_t need = sharing.size;
  sharing.job = job;
  try {
    std::thread([job, r, chosen, tmp, need] {
      double t0 = now(); std::error_code ec; Path there;
      try {
        r->count(); if (r->available < r->keep_free + need * 2) throw std::runtime_error("too little disk space");
        std::filesystem::create_directories(r->store, ec);
        r->share(tmp, chosen, [&](size_t i) { job->done = i; if (job->cancel) throw std::runtime_error("cancelled"); });
        if (job->cancel) throw std::runtime_error("cancelled");
        job->size = std::filesystem::file_size(tmp); job->file = r->shared_name(chosen.size());
        std::filesystem::rename(tmp, job->file, ec);
        if (ec) {                                             // another disk: under its name only when it is complete
          there = job->file; there += "." + std::to_string(process_id()) + ".tmp"; std::filesystem::copy_file(tmp, there); std::filesystem::rename(there, job->file); std::filesystem::remove(tmp, ec);
        }
        LOG("shared %zu checkpoints, %llu MB, %.1f s: %s", chosen.size(), (ull)job->size / 1000000, now() - t0, job->file.u8string().c_str());
      } catch (const std::exception &e) { job->error = e.what(); std::filesystem::remove(tmp, ec); if (!there.empty()) std::filesystem::remove(there, ec); LOG("not shared: %s", e.what()); }
      job->finished = true;
    }).detach();
  } catch (const std::exception &e) { job->error = e.what(); job->finished = true; }
}
static void sharing_asked(Ask what, int value) {
  auto &j = sharing.job;
  if (what == SHARE) {
    if (sharing.open) { if (!j || j->finished) sharing.open = false; return; }
    if (j && j->finished) j.reset();
    if (!j) { replay->count(); if (replay->points.empty()) return; choose_shared(); }
    sharing.open = true;
  } else if (what == SHARE_MORE) change_shared(value);
  else if (what == SHARE_SAVE) save_shared();
  else if (what == SHARE_FOLDER) { if (j && j->finished) open_folder(j->file.parent_path()); }
  else { if (j && !j->finished) j->cancel = true; sharing.open = false; }
}
static void sharing_frame() {                                 // held down: faster and faster; and the result, if the dialog was closed
  if (held.value && now() - held.since > .4 && now() - held.last > .05) { held.last = now(); change_shared(held.value * (now() - held.since > 3 ? 5 : 1)); }
  auto &j = sharing.job; if (!j || !j->finished || sharing.open) return;
  if (!j->cancel) tell(j->error.empty() ? "Saved with checkpoints: " + shown_name(j->file) : "Could not save the replay with checkpoints: " + j->error);
  j.reset();
}

// What the user had before a seek: paused or not, and the speed.
static void note(uint8_t *scenario) {
  if (!noted) { uint8_t *s = speed_of(scenario); was_paused = s[L->speed_paused] && !at_end && !waiting; at_end = waiting = false; was_speed = field<double>(s, L->speed_value); }
  noted = true;
}
static void next_part() {                                    // of "prepare all"
  auto &p = prepare_all;
  if (uint64_t t = first_gap(); t && !bad_state && t != p.gap) { p.gap = t; p.pace.clear(); go(t - 60, true); return; }
  p.on = false; replay->count(); double m = (now() - p.started) / 60; char c[200]; snprintf(c, sizeof c, m < 2 ? "Prepared: %zu checkpoints" : "Prepared: %zu checkpoints, in %.0f min", replay->points.size(), m);
  if (!bad_state && enough_space) { if (!first_gap()) tell(c); else if (notice.empty()) tell("Some parts of the replay could not be prepared"); }      // (or it says why)
  was_speed = p.was_speed; go(p.back, true); noted = was_paused = true;
}
static void arrived(uint8_t *scenario) {
  waiting = !was_paused && !play_clicked && now() - started > wait_after; play_clicked = false;
  set_speed(scenario, was_paused || waiting, was_speed); state = NONE; noted = loading = false; before = tick(scenario);
  LOG("arrived at %llu, wanted %llu, %.2f s", (ull)tick(scenario), (ull)target, now() - started);
  stepping_back = 0; if (prepare_all.on) { waiting = false; look_at_copy(true); return next_part(); }
  // Its checkpoint is missing: deleted, or somebody else's marks.txt. The next time it goes there at once.
  if (replay->marks.count(before) && !replay->points.count(before) && !bad_state) save_mark(scenario);
}

// Loads what is needed for `target`, if it is needed. Afterwards there is no game if the user is in the main menu.
static bool load_for_target(void *app, uint8_t *&scenario) {      // returns whether InGame was replaced
  bool replaced = false;
  for (;;) {                                                 // a checkpoint, or on from here?
    uint64_t c = refused.size() < 2 ? start_for(target) : 0;
    if (scenario && !visit.on && from_here(target)) break;
    replaced = replaced || !scenario;
    Loaded r = load_checkpoint(app, scenario, c);
    if (r == OK) return true;
    if (scenario && (r == FAILED || !c)) { target = shown_tick; break; }
    if (!c) { state = NONE; noted = prepare_all.on = false; mute(); return true; }       // now in the main menu
    replay->ignore(c);
  }
  return replaced;
}

// ---- a real game from here, and back ----
// A game with several players is joined under the user's own name: as a new player, if nobody has this name. So while the game loads it, the user has the name
// of the player who was shown. Only in the memory, and only while `Scenario::loadFactory` runs (in another thread; the game waits for it before it ends).
static struct { uint8_t was[32]; void *mine; } lent;
static_assert(sizeof(GameString) == 32, "a string of the game");
static std::string shown_player;
static uint8_t *own_name() { auto *a = L->can_borrow_name() && global() ? field<uint8_t *>(global(), L->g_auth) : nullptr; return a ? a + L->auth_name : nullptr; }
#ifdef _WIN32
static std::string text_of(uint8_t *s) { size_t n = field<size_t>(s, 16); return n < 100 ? std::string(field<size_t>(s, 24) > 15 ? field<const char *>(s, 0) : (const char *)s, n) : ""; }
#else
static std::string text_of(uint8_t *s) { size_t n = field<size_t>(s, 8); return n < 100 ? std::string(field<const char *>(s, 0), n) : ""; }
#endif
static void lend_name(const std::string &name) {
  uint8_t *s = own_name(); if (!s || lent.mine || name.empty() || name == text_of(s)) return;
  const size_t room = 127; char *m = (char *)L->as<void *(*)(size_t)>(L->op_new)(room + 1); memcpy(m, name.c_str(), name.size() + 1); memcpy(lent.was, s, 32); lent.mine = m;      // (the game's own memory: it may free it)
#ifdef _WIN32
  field<char *>(s, 0) = m; field<size_t>(s, 16) = name.size(); field<size_t>(s, 24) = room;
#else
  field<char *>(s, 0) = m; field<size_t>(s, 8) = name.size(); field<size_t>(s, 16) = room;
#endif
  LOG("joining as the player who was shown");
}
static void return_name() {
  void *m = std::exchange(lent.mine, nullptr); uint8_t *s = m ? own_name() : nullptr; if (!s || field<void *>(s, 0) != m) return;      // (the user logged in meanwhile: then it is right already)
  LOG("the user has the own name again"); memcpy(s, lent.was, 32); L->as<void (*)(void *, size_t)>(L->op_delete)(m, 128);
}
// The game that is played stands still while the user looks at things, as with `game.tick_paused`. Only while the game makes a tick: between them it handles the clicks, and
// does not let anybody open the inventory while it is paused. And nobody gets achievements for the factory of somebody else, also not later in a saved copy: it counts as
// a game with commands. It also saves nothing by itself, as its autosaves would replace the user's own: a tick only notes that it is time for one, AppManager::process makes it later.
static void one_tick(uint8_t *scenario) {
  if (!visit.on || scenario != the_copy) return orig_step(scenario);
  auto *map = field<uint8_t *>(game_of(scenario), L->game_map), *p = field<uint8_t *>(map, L->m_paused); uint8_t paused = p[L->paused_flag];
  if (!visit.running) p[L->paused_flag] = 1;
  map[L->m_command_used] = 1;
  orig_step(scenario);
  if (!visit.running) p[L->paused_flag] = paused;
  field<uint32_t>(scenario, L->s_autosave) = 0; scenario[L->s_force_autosave] = 0;
}
// (simulations in the menus are loaded with it too)
static LOAD_ANY(load_any) {
  uint8_t *loaded = nullptr;
  if (!visit.on || visit.scenario || !file || file->get() != visit.file) {
    loaded = orig_load_any(LOAD_ARGS); if (loaded && loaded == the_copy) the_copy = nullptr;      // at the place of a copy that is gone
    return loaded;
  }
  lend_name(shown_player);                                   // (it also comes back if the game throws an exception)
  finally([&] { loaded = orig_load_any(LOAD_ARGS); }, return_name); the_copy = loaded; return loaded;
}
static bool box_is_open() {
  auto *p = field<void **>(visit.app, L->app_states), *end = field<void **>(visit.app, L->app_states + 8);
  return std::find(p, end, visit.box) != end;
}
static void end_visit() {
  if (!visit.on) return;
  std::error_code ec; Path f = visit.file; visit = {}; the_copy = nullptr; if (replay && replay->near_file == f) forget_near(); std::filesystem::remove(f, ec); LOG("no longer in a copy of the replay");
}
static bool start_visit(void *app, uint8_t *&scenario) {      // returns whether InGame was replaced
  std::error_code ec; uint64_t t = shown_tick; double t0 = now(), speed = field<double>(speed_of(scenario), L->speed_value); visit.want = NONE; look_at_copy(true);
  std::filesystem::create_directories(replay->store, ec); replay->count(); forget_near(); Path file = temporary("play");
  if (replay->available < checkpoint_size() * 2) { tell("Too little disk space for a copy of this moment"); return false; }
  if (caught([&] { L->as<void (*)(void *, const GamePath &, bool, void *)>(L->save_as)(scenario, GamePath(file), false, nullptr); })) { tell("The game cannot save this moment"); std::filesystem::remove(file, ec); std::filesystem::remove(file.replace_extension(".tmp.zip"), ec); return false; }
  if (t >= 60 && !bad_state && replay->usable(t)) replay->near_tick = t, replay->near_file = file;      // the way back is quick then
  shown_player.clear(); if (auto *p = field<uint8_t *>(game_of(scenario), L->game_player); p && L->can_borrow_name()) shown_player = text_of(p + L->player_name);
  double t1 = now(); uint8_t *old = scenario;                  // as in load_checkpoint
  L->as<void (*)(void *)>(L->scenario_dtor)(old); L->as<void (*)(void *, size_t)>(L->op_delete)(old, L->scenario_size); scenario = nullptr;
  L->as<void (*)(void *)>(L->to_main_menu)(app); visit = {}; visit.on = true; visit.tick = t; visit.speed = speed; visit.file = file; visit.app = app; the_copy = nullptr; shown_end = 0;
  // ... and as InLoadGameDialog::process: this box of the game loads it, and then starts it
  void *box = L->as<void *(*)(size_t)>(L->op_new)(L->loading_box_size); std::string name = shown_name(replay->path) + ", " + clock_text(t);
  if (caught([&] { L->as<void (*)(void *, const GameString &, const GamePath &, int, bool, bool)>(L->loading_box)(box, GameString(name), GamePath(file), 0, false, false); })) {
    L->as<void (*)(void *, size_t)>(L->op_delete)(box, L->loading_box_size); LOG("the game cannot open the copy"); end_visit(); return true;
  }
  L->as<void (*)(void *, void *)>(L->push_state)(app, box); visit.box = box; LOG("a copy of tick %llu: %.2f s saving, %.2f s closing", (ull)t, t1 - t0, now() - t1); return true;
}
// A frame of it. Returns false if this is something else.
static bool in_copy(void *self, void *app, uint8_t *&scenario) {
  if (!visit.on) return false;
  if (!visit.scenario) {
    if (scenario != the_copy) { end_visit(); return false; }
    visit.scenario = scenario; LOG("playing from tick %llu", (ull)tick(scenario));
  } else if (visit.scenario != scenario) { end_visit(); return false; }
  state = NONE; prepare_all.on = false; mute(); shown_end = 0; visit.seen = true;
  for (auto &[what, value] : take_asked()) if (what == RUN) visit.running = !visit.running; else if (what == BACK && !visit.want) visit.want = WANTED;
  if (visit.want == DRAWN) {
    visit.want = NONE; double t0 = now(); target = visit.tick; auto was = visit; visit.scenario = nullptr; shown_tick = tick(scenario);
    load_for_target(app, scenario);
    if (scenario && !is_replay(scenario)) { visit = was; visit.why = notice.empty() ? "Cannot go back to the replay" : notice; visit.why_until = now() + 10; LOG("still in the copy: the replay could not be opened"); orig_process(self, app); processed = now(); return true; }
    if (!scenario) { end_visit(); return true; }
    if (!replay->near_tick || replay->near_file != was.file) { std::error_code ec; std::filesystem::remove(was.file, ec); }
    visit = {}; the_copy = nullptr; state = STEPPING; noted = was_paused = true; was_speed = was.speed; play_clicked = waiting = at_end = false; started = t0; step_from = tick(scenario); set_speed(scenario, true, 1);
    if (!target) target = 1;                                 // before the first tick the game shows nothing
    processed = gui_seen = now(); return true;
  }
  orig_process(self, app); processed = now(); return true;
}

// Every frame, between two ticks: InGame::process. Loading a checkpoint replaces the InGame object by a new one.
static void process(void *self, void *app) {
  static bool played;                                        // before "Play from here" paused it
  auto &scenario = field<uint8_t *>(global(), L->g_scenario);
  if (scenario && replay && !is_replay(scenario) && in_copy(self, app, scenario)) return;
  if (!scenario || !replay || !is_replay(scenario)) { prepare_all.on = false; state = NONE; mute(); noted = waiting = false; shown_end = 0; return orig_process(self, app); }
  shown_tick = tick(scenario); shown_end = end_tick(scenario); if (before == JUST_OPENED) first_tick = before = shown_tick;
  if (auto &p = prepare_all; p.on && state == STEPPING && !speed_of(scenario)[L->speed_paused]) {      // "play" was clicked: that ends it too
    p.on = false; tell("Stopped. \"Prepare all\" goes on from here later"); set_speed(scenario, true, 1); was_speed = p.was_speed; go(p.back, true); noted = play_clicked = true; was_paused = false;
  }
  if (shown_end >> 33) { LOG("no timeline: the end of this replay is not a real time"); replay.reset(); shown_end = 0; return orig_process(self, app); }      // over 4 years
  static const char *request = getenv("SEEK_JUMP");          // for tests: a file with a tick
  if (request) { bool ok; uint64_t want = 0; { std::ifstream f(request); ok = (bool)(f >> want); } if (ok) { remove(request); go(want); } }
  for (auto &[what, value] : take_asked()) {
    if (what == LETTER) { if (named) letter(value); continue; }
    if (what == NAMED) { end_naming(scenario, value); continue; }
    if (named && what != MARK) end_naming(scenario);          // a click elsewhere: the name is what there is so far
    if (prepare_all.on && what != MARK && what != UNMARK && what != RESUME && what != OPEN_FOLDER) {      // a click elsewhere ends it, and so does "Stop"
      auto &p = prepare_all; if (what == PREPARE || what == SHARE_MORE) continue;
      p.on = false; tell("Stopped. \"Prepare all\" goes on from here later"); was_speed = p.was_speed; was_paused = noted = true; go(p.back, true); if (what == STOP) continue;      // (F9 and others count from there)
    }
    if (what == PREPARE) {
      if (named || !shown_end) continue;
      if (bad_state) { tell("The replay has an error here: first go to a moment before it"); continue; }
      auto &p = prepare_all; note(scenario); forget_near(); sharing.open = false; if (!planned && enough_space) plan(); replay->count();
      p.on = true; p.back = position(); p.gap = 0; p.started = now(); p.was_speed = was_speed; LOG("preparing the whole replay"); next_part();
      continue;
    }
    if (what == FRAMES) {                                     // always from an exact tick: it stands still first
      note(scenario); was_paused = true; if (!state) set_speed(scenario, true, was_speed); stepping_back = value >= 0 ? 0 : value > -60 ? 120 : 300; go(position() + value, true); noted = true; continue;
    }
    stepping_back = 0;
    if (what == CLICK) { if (auto m = mark_at(value); m != replay->marks.end()) go(m->first, true); else go(tick_at(value)); }
    else if (what == FORWARD) go(position() + value);
    else if (what == TO_CHECKPOINT) to_next(replay->points, value); else if (what == TO_MARK) to_next(mark_ticks(), value);
    else if (what == MARK) { if (!state && !named) mark(scenario); else if (state) naming = false; } else if (what == UNMARK) unmark();
    else if (what >= SHARE && what <= SHARE_CLOSE) sharing_asked(what, value);
    else if (what == PLAY) { if (!state && !visit.want) { visit.want = WANTED; played = false; if (uint8_t *s = speed_of(scenario); waiting || !s[L->speed_paused]) { played = !waiting; waiting = false; set_speed(scenario, true, field<double>(s, L->speed_value)); } } }
    else if (what == OPEN_FOLDER) { open_folder(replay->store.parent_path()); tell("Opening the folder with the checkpoints..."); }
    else if (waiting && !state) set_speed(scenario, false, was_speed);
  }
  if (visit.want && state) visit.want = NONE;                 // something else was clicked meanwhile
  if (visit.want == DRAWN) {
    if (start_visit(app, scenario)) { processed = now(); return; }
    if (played) set_speed(scenario, false, field<double>(speed_of(scenario), L->speed_value));      // no copy: the replay goes on
  }
  if (!state) start_picture(scenario);
  mute(); look_at_copy(false); load_picture(); sharing_frame(); if (naming) want_text();
  if (uint8_t *s = speed_of(scenario); named && !s[L->speed_paused]) { pause_after = false; set_speed(scenario, true, field<double>(s, L->speed_value)); }      // "play" was clicked: after the name
  if (waiting && !state) waiting = speed_of(scenario)[L->speed_paused];             // (or the user clicked on "play")
  if (state) gui_seen = now();
  static double marks_read; if (now() - marks_read > 5 && !named) { marks_read = now(); replay->read_marks(); }      // the user may edit them
  look_at_found();
  static double counted;                                      // the user may delete files, or make space
  if (now() - counted > 10 && !state && (no_space || over_disk())) {
    counted = now(); replay->count();
    if (no_space && replay->plan(shown_end, every, checkpoint_size() * 3)) { no_space = false; enough_space = true; planned = false; distance = every; notice.clear(); }
  }
  bool replaced = false;
  if (state == DRAWN) {
    note(scenario); started = now(); state = STEPPING;
    replaced = load_for_target(app, scenario); if (!scenario) return;
    loading = false; step_from = tick(scenario);
    set_speed(scenario, true, 1);                            // the game must not make ticks of its own
  }
  if (state == STEPPING) {
    if (uint8_t *s = speed_of(scenario); !s[L->speed_paused]) { was_paused = false; play_clicked = true; set_speed(scenario, true, 1); }      // "play" was clicked meanwhile: it plays from there, not now
    // At first a frame every 50 ms, as most seeks are short. In a long one more would only cost time: each can wait for the screen, and shows nothing new.
    double t0 = now(), part = t0 - started > 2 ? .25 : .05; bool more = true;
    if (caught([&] {
      for (bool post = false; tick(scenario) < target && now() - t0 < part; post = true) {
        if (!(more = step(scenario, post))) break;
        start_picture(scenario); checkpoint(scenario);
        if (prepare_all.on && !enough_space) { more = false; break; }      // no more checkpoints: the rest would be for nothing
        if (stepping_back && tick(scenario) + stepping_back == target && start_for(target) + stepping_back * 4 < target) save_near(scenario);
      }
    })) {                                                    // desynchronised, or an error in a mod
      more = false; was_paused = bad_state = true;
      if (copy.pid && tick(scenario) >= copy.tick && tick(scenario) <= copy.tick + 60) drop_copy();
      if (loaded_from && tick(scenario) <= loaded_from + 60) { if (loaded_from == replay->near_tick) forget_near(); else replay->refuse(loaded_from); loaded_from = 0; }      // not the state that it should have been
      if (last_made && tick(scenario) >= last_made && tick(scenario) <= last_made + 60) { replay->refuse(last_made); last_made = 0; }      // the checksum that failed is about the tick before
      tell("The replay has an error here, so it does not go on exactly as it was played");
    }
    shown_tick = tick(scenario);
    if (auto &p = prepare_all.pace; prepare_all.on && (p.empty() || now() - p.back().first > 1)) { p.push_back({now(), shown_tick}); if (p.size() > 15) p.erase(p.begin()); }
    if (shown_tick >= target || !more) arrived(scenario);
  } else if (!state) {
    checkpoint(scenario);
    // The game goes to the main menu at the end. Pause on the last tick, so that one can still go back; "play" then ends it.
    static bool stopped;
    uint64_t t = shown_tick, margin = 3 + (t > before ? (t - before) * 2 : 0); before = t;   // a frame can be many ticks
    if (double v = field<double>(speed_of(scenario), L->speed_value); v > 1) margin = std::max(margin, 3 + (uint64_t)(5 * std::min(v, 1000.)));      // at most so many
    if (t + margin < shown_end) stopped = false;
    else if (!stopped && t + 1 < shown_end && !speed_of(scenario)[L->speed_paused]) {      // (paused: the user looks at single ticks)
      stopped = at_end = noted = true; target = shown_end - 1; was_paused = true; was_speed = field<double>(speed_of(scenario), L->speed_value); state = DRAWN;
      LOG("end of the replay");
    }
  }
  if (!replaced) orig_process(self, app);
  processed = now();
}

// ---- start ----
static void settings() {
  const char *w = getenv("SEEK_WAIT"); wait_after = !w ? 3 : !strcmp(w, "never") ? INFINITY : !strcmp(w, "always") ? -1 : atof(w);
  auto number = [](const char *name, double standard) { const char *s = getenv(name); return s && atof(s) > 0 ? atof(s) : standard; };
  every = 60 * (uint64_t)std::max(1., number("SEEK_EVERY", 60)); 
  auto size = [](const char *name, double standard) { const char *s = getenv(name); return (uint64_t)((s && *s ? std::max(0., atof(s)) : standard) * 1e9); };
  const char *p = getenv("SEEK_PICTURES"); with_pictures = L->save_picture && L->sprite && L->sprite_dtor && L->package_path && L->draw_image && L->vt_image &&
#ifdef _WIN32
    L->sprite_load &&
#endif
    !(p && !strcmp(p, "0"));
  max_bytes = size("SEEK_MAX_GB", 20); free_bytes = size("SEEK_FREE_GB", 5);          // 0: no new checkpoints; use the whole disk
}
static void ready() {
  LOG("ready: click the timeline, or F9 / F10 (10 s; Shift 1 min, Ctrl a checkpoint, Ctrl+Shift a mark); F7 marks a moment; F8 hides it; , and . one tick (Shift 5, Ctrl 60; Shift+F8 buttons); a checkpoint every %llu s, at most %.1f GB for a replay, %.1f GB of the disk stay free", (ull)every / 60, max_bytes / 1e9, free_bytes / 1e9);
}
#ifdef _WIN32
// The free camera calls these: after it has started, and for every event before it looks at it itself.
extern "C" void seek_event(const uint8_t *e) { if (L && orig_logic) on_event(nullptr, (uint8_t *)e); }
extern "C" void seek_init(void) {
  if (const wchar_t *s = _wgetenv(L"SEEK_DIR")) folder = s;
  auto *l = new Layout; if (!l->init()) { LOG("this version of Factorio is not supported, no timeline (%s)", l->error.c_str()); return; }
  if (l->process.shared || l->load_replay.shared || l->prepare.shared) { LOG("this version of Factorio is not supported, no timeline (shared)"); return; }
  L = l; settings();
  bool ok = (orig_process = (decltype(orig_process))seek_hook(L->process.p, (void *)process)) && (orig_prepare = (decltype(orig_prepare))seek_hook(L->prepare.p, (void *)prepare)) &&
            (orig_load = (decltype(orig_load))seek_hook(L->load_replay.p, (void *)load));      // last: without it the others do nothing
  if (ok && L->can_play() && !L->update_step.shared && !L->load_factory.shared && (orig_load_any = (decltype(orig_load_any))seek_hook(L->load_factory.p, (void *)load_any))) orig_step = (decltype(orig_step))seek_hook(L->update_step.p, (void *)one_tick);
  if (ok) ready(); else LOG("could not patch the game, no timeline");
}
#else
// Moves the start of a function, up to and including "sub rsp", to a new page and jumps from there. Null if it does not start like that.
static void *hook(const Fn &fn, void *to) {
  static const uint8_t start[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48};
  uint8_t *f = fn.p; int n = f[14] == 0x81 ? 20 : 17;                          // sub rsp, imm32 / imm8
  if (memcmp(f, start, sizeof start) || (f[14] != 0x81 && f[14] != 0x83) || f[15] != 0xec) return nullptr;
  if (!to) return f;                                                          // only the question whether it is possible
  auto jump = [](uint8_t *p, void *to) { static const uint8_t op[] = {0xff, 0x25, 0, 0, 0, 0}; memcpy(p, op, 6); memcpy(p + 6, &to, 8); };
  auto *t = (uint8_t *)mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (t == MAP_FAILED) return nullptr;
  memcpy(t, f, n); jump(t + n, f + n); mprotect(t, 4096, PROT_READ | PROT_EXEC);
  auto *pg = (void *)((uintptr_t)f & ~4095ul);
  if (mprotect(pg, 8192, PROT_READ | PROT_WRITE)) return nullptr;
  jump(f, to); mprotect(pg, 8192, PROT_READ | PROT_EXEC);
  return t;
}
static bool can_hook(const Fn &f) { return hook(f, nullptr); }
// The free camera works in more versions. The text is in the terminal; who did not start it there sees it as a message of the desktop.
static void unsupported(const char *why) {
  LOG("this version of Factorio is not supported, no timeline (%s)", why);
  if (!isatty(1)) run({"notify-send", "-a", "Factorio replay free camera", "No timeline in this version of Factorio", "Only the free camera works. Is there a newer version of it?"});
}

__attribute__((constructor)) static void init() {            // (global C++ objects of this file are only constructed after it)
  char exe[4096] = {}; if (readlink("/proc/self/exe", exe, 4095) < 0 || !strrchr(exe, '/') || strcmp(strrchr(exe, '/'), "/factorio")) return;
  int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC); struct stat st;
  if (fd < 0 || fstat(fd, &st)) return;
  auto *f = (uint8_t *)mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0); close(fd);
  if (f == MAP_FAILED) return;
  uint8_t *base = nullptr;
  dl_iterate_phdr([](dl_phdr_info *i, size_t, void *b) { *(uint8_t **)b = (uint8_t *)i->dlpi_addr; return 1; }, &base);
  L = new Layout; bool ok = L->init(f, st.st_size, base); munmap(f, st.st_size);
  if (!ok) return unsupported(L->error.c_str());
  settings();
  if (!can_hook(L->process) || !can_hook(L->load_replay) || !can_hook(L->prepare)) return unsupported("hooks");
  if (!L->eh_personality) LOG("exceptions of the game cannot be caught in this version");
  orig_process = (decltype(orig_process))hook(L->process, (void *)process); orig_load = (decltype(orig_load))hook(L->load_replay, (void *)load);
  orig_prepare = (decltype(orig_prepare))hook(L->prepare, (void *)prepare);
  if (!orig_process || !orig_load || !orig_prepare) { LOG("could not patch the game"); _exit(1); }
  if (L->can_play() && can_hook(L->update_step) && (orig_load_any = (decltype(orig_load_any))hook(L->load_factory, (void *)load_any))) orig_step = (decltype(orig_step))hook(L->update_step, (void *)one_tick);
  if (!orig_step) LOG("no \"play from here\" in this version");
  ready();
}
#endif
