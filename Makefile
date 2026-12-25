CFLAGS ?= -O2 -Wall -Wextra -Wno-missing-field-initializers
SRC = src/replay_freecam.c

replay_freecam.so: $(SRC)
	$(CC) $(CFLAGS) -shared -fPIC -o $@.tmp $< -lm -lpthread
	mv $@.tmp $@  # replace, never rewrite a file a running game has mapped

# Release archives for Linux and Windows, built on Linux with zig as cross compiler:
#   pip install ziglang==0.17.1 && make dist VERSION=v1.0
VERSION ?= dev
ZIG ?= python3 -m ziglang
L = dist/factorio-replay-freecam-$(VERSION)-linux
W = dist/factorio-replay-freecam-$(VERSION)-windows
dist:
	rm -rf dist && mkdir -p $(L) $(W)
	$(ZIG) cc -target x86_64-linux-gnu.2.17 $(CFLAGS) -s -shared -fPIC -o $(L)/replay_freecam.so $(SRC) -lm -lpthread -ldl
	$(ZIG) cc -target x86_64-windows-gnu $(CFLAGS) -s -shared -Wl,--out-implib,dist/unused.lib -o $(W)/replay_freecam.dll $(SRC)
	$(ZIG) cc -target x86_64-windows-gnu $(CFLAGS) -s -municode -Wl,--subsystem,windows -o $(W)/factorio-freecam.exe src/launcher.c -lcomdlg32
	cp factorio-freecam README.md LICENSE $(L)
	cp README.md LICENSE $(W)
	cd dist && tar --owner=0 --group=0 -czf $(notdir $(L)).tar.gz $(notdir $(L)) && python3 -m zipfile -c $(notdir $(W)).zip $(notdir $(W))

clean:
	rm -rf replay_freecam.so dist
.PHONY: dist clean
