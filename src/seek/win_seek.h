/* Included at the end of win_init.h: what jump.cpp uses of the free camera on Windows. */
bool seek_pdb(const char *const *names, uint8_t **at, bool *shared, int n, const char *const (*members)[2], int *off, int m) {
  wchar_t path[32768];
  DWORD k = GetModuleFileNameW(NULL, path, 32760);
  if (k < 4 || k >= 32760) return false;
  wcscpy(path + k - 4, L".pdb");                         /* (init() has checked that it belongs to this .exe) */
  HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size; GetFileSizeEx(h, &size);
  HANDLE map = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
  const uint8_t *f = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : NULL;
  PdbSym *s = calloc(n, sizeof *s); PdbMember *b = calloc(m, sizeof *b); Pdb p = {0};
  for (int i = 0; i < n; i++) s[i].name = names[i];
  for (int i = 0; i < m; i++) { b[i].type = members[i][0]; b[i].member = members[i][1]; }
  bool ok = f && pdb_open(&p, f, size.QuadPart) && pdb_symbols(&p, s, n) && pdb_types(&p, b, m);
  uint8_t *base = (uint8_t *)GetModuleHandleW(NULL);
  for (int i = 0; i < n; i++) { at[i] = s[i].rva ? base + s[i].rva : NULL; shared[i] = s[i].shared; }
  for (int i = 0; i < m; i++) off[i] = b[i].member ? b[i].off : b[i].size ? (int)b[i].size : -1;
  free(p.dir); free(s); free(b);
  if (f) UnmapViewOfFile(f);
  if (map) CloseHandle(map);
  CloseHandle(h);
  return ok;
}
void *seek_hook(uint8_t *fn, void *to) {
  uint8_t *page = prologue_len(fn) ? alloc_near(fn) : NULL, *start = page;
  void *orig = page ? install(fn, to, &page) : NULL;
  DWORD old; if (page) VirtualProtect(start, 4096, PAGE_EXECUTE_READ, &old);
  return orig;
}
void seek_log(const char *line) { LOG("%s", line); }
