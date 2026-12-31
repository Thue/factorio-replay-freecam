#include <windows.h>
/* Runs f(a). Returns 0 if a C++ exception of Microsoft's compiler came out of it (the game's: the library's own compiler cannot catch those). */
int guarded(void (*f)(void *), void *a) {
  __try { f(a); return 1; } __except (GetExceptionCode() == 0xE06D7363 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return 0; }
}
/* Runs f(a) and then `then`, also if such an exception goes through: destructors of the library do not run then. */
void and_then(void (*f)(void *), void *a, void (*then)(void)) { __try { f(a); } __finally { then(); } }
