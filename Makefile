CFLAGS ?= -O2 -Wall -Wextra -Wno-missing-field-initializers
CXXFLAGS ?= -O2 -Wall -Wextra
SRC = src/replay_freecam.c
SEEK = src/seek
TIMELINE = $(wildcard $(SEEK)/*.h $(SEEK)/zstd/*.h) $(SEEK)/jump.cpp
all: replay_freecam.so replay_seek.so

replay_freecam.so: $(SRC)
	$(CC) $(CFLAGS) -shared -fPIC -o $@.tmp $< -lm -lpthread
	mv $@.tmp $@  # replace, never rewrite a file a running game has mapped

# The timeline. The game exports nothing of its C++ library, so this has its own copy; see the start of jump.cpp about exceptions.
WRAP = -Wl,--exclude-libs,ALL,--wrap=__gxx_personality_v0,--wrap=_Unwind_Resume,--wrap=__cxa_begin_catch,--wrap=__cxa_end_catch
ZSTD = -O2 -w -fvisibility=hidden -DZSTDLIB_VISIBLE= -DZSTDERRORLIB_VISIBLE= -DZSTDLIB_STATIC_API=
build/zstd.o: $(SEEK)/zstd/zstd.c
	mkdir -p build && $(CC) $(ZSTD) -fPIC -c -o $@ $<
replay_seek.so: $(TIMELINE) build/zstd.o
	$(CXX) -std=c++17 $(CXXFLAGS) -shared -fPIC -static-libstdc++ -static-libgcc $(WRAP) -o $@.tmp $(SEEK)/jump.cpp build/zstd.o -lpthread -ldl
	mv $@.tmp $@

# Release archives for Linux and Windows, built on Linux with zig as cross compiler:
#   pip install ziglang==0.17.1 && make -j4 dist VERSION=v1.0
# replay_seek.so needs gcc, as the game uses its C++ library (libstdc++). It runs with the glibc of the system it was built on, or a newer one:
# build releases on Ubuntu 22.04 (2.35, which Factorio 2.1 needs too).
VERSION ?= dev
ZIG ?= python3 -m ziglang
WIN = -target x86_64-windows-gnu
L = dist/factorio-replay-freecam-$(VERSION)-linux
W = dist/factorio-replay-freecam-$(VERSION)-windows

build/linux/replay_freecam.so: $(SRC)
	mkdir -p build/linux && $(ZIG) cc -target x86_64-linux-gnu.2.17 $(CFLAGS) -s -shared -fPIC -o $@ $< -lm -lpthread -ldl

windows: build/win/replay_freecam.dll build/win/factorio-freecam.exe
build/win/freecam.o: $(SRC) src/win_init.h $(SEEK)/win_seek.h
	mkdir -p build/win && $(ZIG) cc $(WIN) $(CFLAGS) -c -o $@ $<
build/win/guard.o: $(SEEK)/guard.c
	mkdir -p build/win && $(ZIG) cc $(WIN) $(CFLAGS) -fms-extensions -c -o $@ $<
build/win/zstd.o: $(SEEK)/zstd/zstd.c
	mkdir -p build/win && $(ZIG) cc $(WIN) $(ZSTD) -c -o $@ $<
build/win/seek.o: $(TIMELINE)
	mkdir -p build/win && $(ZIG) c++ $(WIN) -std=c++17 $(CXXFLAGS) -Wno-missing-field-initializers -c -o $@ $(SEEK)/jump.cpp
build/win/replay_freecam.dll: build/win/freecam.o build/win/guard.o build/win/zstd.o build/win/seek.o
	$(ZIG) c++ $(WIN) -s -shared -Wl,--out-implib,build/win/unused.lib -o $@ $^
build/win/factorio-freecam.exe: src/launcher.c src/replay_version.h
	mkdir -p build/win && $(ZIG) cc $(WIN) $(CFLAGS) -s -municode -Wl,--subsystem,windows -o $@ $< -lcomdlg32 -lshell32 -ladvapi32

dist: replay_seek.so build/linux/replay_freecam.so windows
	rm -rf dist && mkdir -p $(L) $(W)
	cp build/linux/replay_freecam.so factorio-freecam README.md LICENSE $(L)
	strip -o $(L)/replay_seek.so replay_seek.so
	cp build/win/replay_freecam.dll build/win/factorio-freecam.exe README.md LICENSE $(W)
	cp $(SEEK)/zstd/LICENSE $(L)/LICENSE-zstd && cp $(SEEK)/zstd/LICENSE $(W)/LICENSE-zstd
	cd dist && tar --owner=0 --group=0 -czf $(notdir $(L)).tar.gz $(notdir $(L)) && python3 -m zipfile -c $(notdir $(W)).zip $(notdir $(W))

clean:
	rm -rf replay_freecam.so replay_seek.so build dist
.PHONY: all windows dist clean
