/* factorio-freecam.exe - starts Factorio with replay_freecam.dll loaded. Nothing in the game's folder is
 * changed: the library only exists in the memory of the game started here.
 *
 * factorio-freecam.exe [path of factorio.exe or of the game's folder] [Factorio options...]
 * Without a path it uses the one from last time (factorio-path.txt), or asks. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define LEN 32768
#define TITLE L"Factorio replay free camera"
static wchar_t dir[LEN], game[LEN], file[LEN], cmd[LEN];

static int fail(const wchar_t *text) { MessageBoxW(NULL, text, TITLE, MB_ICONERROR); return 1; }
static const wchar_t *here(const wchar_t *name) { _snwprintf(file, LEN - 1, L"%ls%ls", dir, name); return file; }
static bool is_file(const wchar_t *p) { DWORD a = GetFileAttributesW(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }

/* Accepts factorio.exe itself or a folder containing it. */
static bool set_game(const wchar_t *p) {
  static const wchar_t *const sub[] = {L"", L"\\bin\\x64\\factorio.exe", L"\\factorio.exe"};
  for (int i = 0; i < 3; i++) {
    _snwprintf(game, LEN - 1, L"%ls%ls", p, sub[i]);
    if (is_file(game)) return true;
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

  wchar_t *rest = skip_arg(GetCommandLineW());
  if (*rest && *rest != '-') {
    wchar_t *next = skip_arg(rest), *d = first;
    for (wchar_t *p = rest; p < next; p++) if (*p != '"') *d++ = *p;
    while (d > first && (d[-1] == ' ' || d[-1] == '\\')) d--;
    *d = 0; rest = next;
    if (!set_game(first)) return fail(L"There is no factorio.exe at the given place.");
  } else if (!remembered() && !ask()) return 1;
  remember();
  if (!is_file(here(L"replay_freecam.dll"))) return fail(L"replay_freecam.dll must be in the same folder as this program.");
  DeleteFileW(here(L"replay_freecam.log"));

  /* Otherwise a Steam copy would close and have Steam start it again, without the library. */
  SetEnvironmentVariableW(L"SteamAppId", L"427520");
  _snwprintf(cmd, LEN - 1, L"\"%ls\" %ls", game, rest);
  STARTUPINFOW si = {.cb = sizeof si};
  PROCESS_INFORMATION pi;
  if (!CreateProcessW(game, cmd, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, NULL, &si, &pi)) return fail(L"Could not start Factorio.");
  bool loaded = inject(pi.hProcess, here(L"replay_freecam.dll")), ready = false;
  char text[1024] = "";
  FILE *f = _wfopen(here(L"replay_freecam.log"), L"rb");
  if (f) { size_t k = fread(text, 1, sizeof text - 1, f); fclose(f); text[k] = 0; ready = !strncmp(text, "ready", 5); }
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
