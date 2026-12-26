/* factorio-freecam.exe - starts Factorio with replay_freecam.dll loaded. Nothing in the game's folder is
 * changed: the library only exists in the memory of the game started here.
 *
 * factorio-freecam.exe [replay.zip] [path of factorio.exe or of the game's folder] [Factorio options...]
 * Without a path it uses the one from last time (factorio-path.txt), or finds the one in Steam, or asks.
 * With a replay (one can drop it on the program) it looks whether it is for this version, and puts it in the saves. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "replay_version.h"

#define LEN 32768
#define TITLE L"Factorio replay free camera"
static wchar_t dir[LEN], game[LEN], file[LEN], cmd[LEN];

static int fail(const wchar_t *text) { MessageBoxW(NULL, text, TITLE, MB_ICONERROR | MB_SETFOREGROUND); return 1; }
static const wchar_t *here(const wchar_t *name) { _snwprintf(file, LEN - 1, L"%ls%ls", dir, name); return file; }
static bool is_file(const wchar_t *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }

/* Accepts factorio.exe itself or a folder containing it. No other file: it would be run, and people drop files of strangers on this program. */
static bool set_game(const wchar_t *p) {
  static const wchar_t *const sub[] = {L"", L"\\bin\\x64\\factorio.exe", L"\\factorio.exe"};
  for (int i = 0; i < 3; i++) {
    _snwprintf(game, LEN - 1, L"%ls%ls", p, sub[i]);
    const wchar_t *name = wcsrchr(game, '\\');
    if (!_wcsicmp(name ? name + 1 : game, L"factorio.exe") && is_file(game)) return true;
  }
  return false;
}
static bool ask(void) {
  OPENFILENAMEW o = {.lStructSize = sizeof o, .lpstrFile = game, .nMaxFile = LEN, .lpstrTitle = L"Where is factorio.exe? (bin\\x64 in the Factorio folder)",
                     .lpstrFilter = L"factorio.exe\0factorio.exe\0", .Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY};
  game[0] = 0;
  return GetOpenFileNameW(&o);
}
static bool remembered(void) {
  char u[LEN]; wchar_t w[LEN];
  FILE *f = _wfopen(here(L"factorio-path.txt"), L"rb");
  if (!f) return false;
  size_t n = fread(u, 1, sizeof u - 1, f);
  fclose(f); u[n] = 0; u[strcspn(u, "\r\n")] = 0;
  return MultiByteToWideChar(CP_UTF8, 0, u, -1, w, LEN) && w[0] && set_game(w);
}
static void remember(void) {
  char u[LEN];
  FILE *f = _wfopen(here(L"factorio-path.txt"), L"wb");
  if (!f) return;
  if (WideCharToMultiByte(CP_UTF8, 0, game, -1, u, LEN, NULL, NULL)) fprintf(f, "%s\r\n", u);
  fclose(f);
}

/* The game's folder in Steam, on any disk. */
static bool find_steam(void) {
  static wchar_t steam[1024], p[LEN], w[LEN]; static char t[65536]; DWORD n = sizeof steam;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, NULL, steam, &n)) return false;
  _snwprintf(p, LEN - 1, L"%ls\\steamapps\\common\\Factorio", steam); if (set_game(p)) return true;
  _snwprintf(p, LEN - 1, L"%ls\\steamapps\\libraryfolders.vdf", steam);           /* other places: "path"  "E:\\SteamLibrary" */
  FILE *f = _wfopen(p, L"rb"); if (!f) return false;
  t[fread(t, 1, sizeof t - 1, f)] = 0; fclose(f);
  for (char *q = t; (q = strstr(q, "\"path\"")); ) {
    char u[4096]; size_t k = 0; q = strchr(q + 6, '"'); if (!q) break;
    for (q++; *q && *q != '"' && k < sizeof u - 1; q++) { if (*q == '\\' && q[1] == '\\') q++; u[k++] = *q; }
    u[k] = 0; if (!MultiByteToWideChar(CP_UTF8, 0, u, -1, w, LEN)) continue;
    _snwprintf(p, LEN - 1, L"%ls\\steamapps\\common\\Factorio", w); if (set_game(p)) return true;
  }
  return false;
}

/* The game's folder with the saves: its own one if it was unpacked from the zip file, otherwise in the user's AppData. */
static bool saves_folder(wchar_t *to) {
  wcscpy(to, game); for (int i = 0; i < 3; i++) { wchar_t *s = wcsrchr(to, '\\'); if (!s) return false; *s = 0; }      /* bin\x64\factorio.exe */
  size_t n = wcslen(to); char t[8192] = ""; _snwprintf(to + n, LEN - 1 - n, L"\\config-path.cfg");
  FILE *f = _wfopen(to, L"rb"); if (f) { t[fread(t, 1, sizeof t - 1, f)] = 0; fclose(f); }
  if (strstr(t, "use-system-read-write-data-directories=false")) wcscpy(to + n, L"\\saves");
  else { const wchar_t *a = _wgetenv(L"APPDATA"); if (!a) return false; _snwprintf(to, LEN - 1, L"%ls\\Factorio\\saves", a); }
  return GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES;
}
/* The version of the game. Read from the file itself: version.dll could be somebody else's, if it is next to this program. */
static bool game_version(unsigned v[3]) {
  HMODULE m = LoadLibraryExW(game, NULL, LOAD_LIBRARY_AS_DATAFILE); if (!m) return false;
  HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), (LPCWSTR)RT_VERSION); HGLOBAL g = r ? LoadResource(m, r) : NULL; const uint8_t *b = g ? LockResource(g) : NULL;
  VS_FIXEDFILEINFO i; bool ok = b && SizeofResource(m, r) >= 40 + sizeof i;           /* it follows a header of 40 bytes */
  if (ok) { memcpy(&i, b + 40, sizeof i); ok = i.dwSignature == 0xfeef04bd; }
  if (ok) { v[0] = HIWORD(i.dwFileVersionMS); v[1] = LOWORD(i.dwFileVersionMS); v[2] = HIWORD(i.dwFileVersionLS); }
  FreeLibrary(m); return ok;
}
static bool same_contents(const wchar_t *a, const wchar_t *b) {
  static char x[1 << 16], y[1 << 16]; FILE *f = _wfopen(a, L"rb"), *g = _wfopen(b, L"rb"); bool same = f && g;
  while (same) { size_t n = fread(x, 1, sizeof x, f), k = fread(y, 1, sizeof y, g); same = n == k && !memcmp(x, y, n); if (n < sizeof x) break; }
  if (f) fclose(f);
  if (g) fclose(g);
  return same;
}
/* Is this the version for the replay? If so, puts it in the saves. False: do not start the game. */
static bool open_replay(const wchar_t *replay) {
  static wchar_t to[LEN], msg[4096], full[LEN]; unsigned v[3], h[3]; int n;
  FILE *f = _wfopen(replay, L"rb"); bool ok = f && replay_version(f, v); if (f) fclose(f);
  if (!ok) { fail(L"This file is not a save with a replay."); return false; }
  if (game_version(h)) {
    if (memcmp(h, v, sizeof h)) {
      bool steam = wcsstr(game, L"steamapps") != NULL;
      n = _snwprintf(msg, 4000, L"This replay needs Factorio %u.%u.%u, and you have %u.%u.%u now.\n\n", v[0], v[1], v[2], h[0], h[1], h[2]);
      if (steam) _snwprintf(msg + n, 4000 - n, L"Click OK, and Steam opens the settings of Factorio. There:\n\n1. Click \"Game Versions & Betas\" on the left.\n2. Scroll down in the list and choose %u.%u.%u.\n"
        L"3. Wait until Steam has downloaded it.\n4. Open the replay with this program again.\n\nAfterwards you can go back to \"Default Public Version\" in the same way.\n\nSteam has only some of the old versions. If it is not in the list: factorio.com has all of them (log in there with Steam).", v[0], v[1], v[2]);
      else _snwprintf(msg + n, 4000 - n, L"Old versions are on factorio.com (the zip file). Unpack it, and drop its folder on this program: it uses that one from then on. Then open the replay again.");
      if (MessageBoxW(NULL, msg, TITLE, (steam ? MB_OKCANCEL : MB_OK) | MB_ICONINFORMATION | MB_SETFOREGROUND) == IDOK && steam) ShellExecuteW(NULL, L"open", L"steam://gameproperties/427520", NULL, NULL, SW_SHOWNORMAL);
      return false;
    }
  }
  const wchar_t *name = wcsrchr(replay, '\\'); name = name ? name + 1 : replay;
  if (!saves_folder(to)) { fail(L"The folder with the saves was not found. Please start Factorio once, or copy the replay there yourself."); return false; }
  size_t k = wcslen(to); _snwprintf(to + k, LEN - 1 - k, L"\\%ls", name); GetFullPathNameW(replay, LEN, full, NULL);
  int len = (int)wcslen(name) - 4; bool there = false;
  for (int c = 2; is_file(to) && !(there = !_wcsicmp(to, full) || same_contents(to, full)); c++)
    _snwprintf(to + k, LEN - 1 - k, L"\\%.*ls (%d).zip", len, name, c);              /* never replaces another save */
  if (!there && !CopyFileW(full, to, TRUE)) { fail(L"Could not copy the replay to the saves. Is the disk full?"); return false; }
  _snwprintf(msg, 4000, L"The replay is in your saves. When Factorio has started:\n\nSingle player > Load game > %.*ls\n\nThen click the small play button above the picture, at the right.", (int)wcslen(to + k + 1) - 4, to + k + 1);
  MessageBoxW(NULL, msg, TITLE, MB_ICONINFORMATION | MB_SETFOREGROUND); return true;
}

/* Skips one argument of a command line. */
static wchar_t *skip_arg(wchar_t *p) {
  bool q = false;
  for (; *p && (q || (*p != ' ' && *p != '\t')); p++) if (*p == '"') q = !q;
  while (*p == ' ' || *p == '\t') p++;
  return p;
}

/* Loads the library in the not yet running game. */
static bool inject(HANDLE process, const wchar_t *dll) {
  size_t n = (wcslen(dll) + 1) * sizeof *dll;
  DWORD ok = 0;
  void *mem = VirtualAllocEx(process, NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
  if (!mem || !WriteProcessMemory(process, mem, dll, n, NULL)) return false;
  FARPROC load = GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");   /* same address in every process */
  HANDLE t = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)(void *)load, mem, 0, NULL);
  if (!t) return false;
  WaitForSingleObject(t, 60000);
  GetExitCodeThread(t, &ok);
  CloseHandle(t);
  VirtualFreeEx(process, mem, 0, MEM_RELEASE);
  return ok && ok != STILL_ACTIVE;
}

int WINAPI wWinMain(HINSTANCE self, HINSTANCE prev, LPWSTR unused, int show) {
  (void)prev; (void)unused; (void)show;
  static wchar_t first[LEN], msg[2048], line[1024];
  DWORD n = GetModuleFileNameW(self, dir, LEN - 1);
  while (n && dir[n-1] != '\\') n--;
  dir[n] = 0;

  wchar_t *rest = skip_arg(GetCommandLineW()); static wchar_t replay[LEN]; static wchar_t from[LEN]; bool given = false;
  while (*rest && *rest != '-') {
    wchar_t *next = skip_arg(rest), *d = first;
    for (wchar_t *p = rest; p < next; p++) if (*p != '"') *d++ = *p;
    while (d > first && (d[-1] == ' ' || d[-1] == '\\')) d--;
    *d = 0; rest = next;
    if (d - first > 4 && !_wcsicmp(d - 4, L".zip")) {
      if (replay[0]) return fail(L"Please open only one replay at a time.");
      if (!is_file(first)) return fail(L"There is no such replay file.");
      wcscpy(replay, first); continue;
    }
    if (given) return fail(L"Please open only one thing at a time: a replay (.zip), or the folder of Factorio.");
    wcscpy(from, first); given = true;
  }
  if (given) {
    static wchar_t last[LEN]; if (remembered()) wcscpy(last, game);
    if (!set_game(from)) return fail(L"This is neither a replay (.zip) nor the folder of Factorio.");
    if (!*rest && _wcsicmp(last, game)) {                                              /* dropped on it, for example: a stranger's folder may have a factorio.exe too */
      _snwprintf(msg, 2047, L"Use this Factorio from now on?\n\n%.1500ls", game);
      if (MessageBoxW(NULL, msg, TITLE, MB_ICONQUESTION | MB_OKCANCEL | MB_SETFOREGROUND) != IDOK) return 1;
    }
  }
  if (!given && !remembered() && !find_steam() && !ask()) return 1;
  if (!is_file(here(L"replay_freecam.dll"))) return fail(L"Please unpack the whole zip file first: replay_freecam.dll must be in the same folder as this program.");
  remember();
  if (replay[0] && !open_replay(replay)) return 1;
  DeleteFileW(here(L"replay_freecam.log"));

  /* Otherwise a Steam copy would close and have Steam start it again, without the library. */
  SetEnvironmentVariableW(L"SteamAppId", L"427520");
  _snwprintf(cmd, LEN - 1, L"\"%ls\" %ls", game, rest);
  STARTUPINFOW si = {.cb = sizeof si};
  PROCESS_INFORMATION pi;
  static wchar_t folder[LEN]; wcscpy(folder, game); wchar_t *end = wcsrchr(folder, '\\'); if (end) *end = 0;      /* not the folder of a dropped file: Windows looks for libraries there */
  if (!CreateProcessW(game, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, replay[0] && end ? folder : NULL, &si, &pi)) return fail(L"Could not start Factorio.");
  bool loaded = inject(pi.hProcess, here(L"replay_freecam.dll")), ready = false;
  char text[4096] = "";
  FILE *f = _wfopen(here(L"replay_freecam.log"), L"rb");
  if (f) { size_t k = fread(text, 1, sizeof text - 1, f); fclose(f); text[k] = 0; ready = !strncmp(text, "ready", 5); }
  if (ready && strstr(text, "no timeline") && !is_file(here(L"no-timeline.txt"))) {                       /* says it once */
    MessageBoxW(NULL, L"The timeline does not work with this version of Factorio, only the free camera.\n\nPerhaps there is a newer version of this program.", TITLE, MB_ICONINFORMATION | MB_SETFOREGROUND);
    if ((f = _wfopen(here(L"no-timeline.txt"), L"w"))) { fputs("The message about the timeline was shown. Without this file it is shown again.\n", f); fclose(f); }
  }
  if (!loaded || !ready) {
    text[strcspn(text, "\r\n")] = 0;
    MultiByteToWideChar(CP_UTF8, 0, loaded && text[0] ? text : "the library could not be loaded (blocked by an antivirus program?)", -1, line, 1024);
    _snwprintf(msg, 2047, L"The free camera does not work with this Factorio:\n%ls\n\nStart Factorio without it?", line);
    if (MessageBoxW(NULL, msg, TITLE, MB_ICONWARNING | MB_YESNO) != IDYES) { TerminateProcess(pi.hProcess, 1); return 1; }
  }
  ResumeThread(pi.hThread);
  CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
  return 0;
}
