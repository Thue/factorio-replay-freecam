#include <windows.h>
/* Runs f(a). Returns 0 if a C++ exception of Microsoft's compiler came out of it (the game's: the library's own compiler cannot catch those). */
int guarded(void (*f)(void *), void *a) {
  __try { f(a); return 1; } __except (GetExceptionCode() == 0xE06D7363 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return 0; }
}
