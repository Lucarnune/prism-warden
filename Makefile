# Build Prism Warden on macOS using the raylib copy in ./raylib
RAYLIB_TAG = 6.2
CC        = clang
CFLAGS    = -std=c99 -O2 -Wall -Wextra -Iraylib/src
LDFLAGS   = raylib/src/libraylib.a -framework Cocoa -framework IOKit -framework CoreVideo -framework QuartzCore \
            -framework OpenGL -framework CoreAudio -framework AudioToolbox -lm

prism-warden: main.c raylib/src/libraylib.a
	$(CC) $(CFLAGS) main.c -o $@ $(LDFLAGS)

# Download raylib source (pinned tag) if it is missing
raylib/src/raylib.h:
	git clone --depth 1 --branch $(RAYLIB_TAG) https://github.com/raysan5/raylib.git raylib

raylib/src/libraylib.a: raylib/src/raylib.h
	$(MAKE) -C raylib/src PLATFORM=PLATFORM_DESKTOP

run: prism-warden
	./prism-warden

clean:
	rm -f prism-warden

.PHONY: run clean
