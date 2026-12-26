CFLAGS ?= -O2 -Wall -Wextra -Wno-missing-field-initializers
CXXFLAGS ?= -O2 -Wall -Wextra
SRC = src/replay_freecam.c
SEEK = src/seek
all: replay_freecam.so replay_seek.so

replay_freecam.so: $(SRC)
	$(CC) $(CFLAGS) -shared -fPIC -o $@.tmp $< -lm -lpthread
	mv $@.tmp $@  # replace, never rewrite a file a running game has mapped

# The timeline. The game exports nothing of its C++ library, so this has its own copy; see the start of jump.cpp about exceptions.
WRAP = -Wl,--exclude-libs,ALL,--wrap=__gxx_personality_v0,--wrap=_Unwind_Resume,--wrap=__cxa_begin_catch,--wrap=__cxa_end_catch
ZSTD = -O2 -w -fvisibility=hidden -DZSTDLIB_VISIBLE= -DZSTDERRORLIB_VISIBLE= -DZSTDLIB_STATIC_API=
replay_seek.so: $(wildcard $(SEEK)/*.h) $(SEEK)/jump.cpp $(SEEK)/zstd/zstd.c
	$(CC) $(ZSTD) -fPIC -c -o zstd.o $(SEEK)/zstd/zstd.c
	$(CXX) -std=c++17 $(CXXFLAGS) -shared -fPIC -static-libstdc++ -static-libgcc $(WRAP) -o $@.tmp $(SEEK)/jump.cpp zstd.o -lpthread -ldl
	mv $@.tmp $@

# Release archives for Linux and Windows, built on Linux with zig as cross compiler:
#   pip install ziglang==0.17.1 && make dist VERSION=v1.0
# replay_seek.so needs gcc, as the game uses its C++ library (libstdc++). It runs with the glibc of the system it was built on, or a newer one:
# build releases on Ubuntu 22.04 (2.35, which Factorio 2.1 needs too).
VERSION ?= dev
ZIG ?= python3 -m ziglang
L = dist/factorio-replay-freecam-$(VERSION)-linux
W = dist/factorio-replay-freecam-$(VERSION)-windows
dist:
	rm -rf dist && mkdir -p $(L) $(W)
	$(ZIG) cc -target x86_64-linux-gnu.2.17 $(CFLAGS) -s -shared -fPIC -o $(L)/replay_freecam.so $(SRC) -lm -lpthread -ldl
	rm -f replay_seek.so && $(MAKE) replay_seek.so && strip -o $(L)/replay_seek.so replay_seek.so
	mkdir -p dist/o
	$(ZIG) cc -target x86_64-windows-gnu $(CFLAGS) -c -o dist/o/freecam.o $(SRC)
	$(ZIG) cc -target x86_64-windows-gnu $(CFLAGS) -fms-extensions -c -o dist/o/guard.o $(SEEK)/guard.c
	$(ZIG) cc -target x86_64-windows-gnu $(ZSTD) -c -o dist/o/zstd.o $(SEEK)/zstd/zstd.c
	$(ZIG) c++ -target x86_64-windows-gnu -std=c++17 $(CXXFLAGS) -Wno-missing-field-initializers -c -o dist/o/seek.o $(SEEK)/jump.cpp
	$(ZIG) c++ -target x86_64-windows-gnu -s -shared -Wl,--out-implib,dist/unused.lib -o $(W)/replay_freecam.dll dist/o/*.o
	$(ZIG) cc -target x86_64-windows-gnu $(CFLAGS) -s -municode -Wl,--subsystem,windows -o $(W)/factorio-freecam.exe src/launcher.c -lcomdlg32 -lshell32 -ladvapi32
	cp factorio-freecam README.md LICENSE $(L)
	cp README.md LICENSE $(W)
	cp $(SEEK)/zstd/LICENSE $(L)/LICENSE-zstd && cp $(SEEK)/zstd/LICENSE $(W)/LICENSE-zstd
	cd dist && tar --owner=0 --group=0 -czf $(notdir $(L)).tar.gz $(notdir $(L)) && python3 -m zipfile -c $(notdir $(W)).zip $(notdir $(W))

clean:
	rm -rf replay_freecam.so replay_seek.so zstd.o dist
.PHONY: all dist clean
