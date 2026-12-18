#!/bin/sh
# Builds the web / iPhone version of Prism Warden into the "web" folder.
# Needs Emscripten in ./emsdk (see README) and raylib in ./raylib.
set -e
cd "$(dirname "$0")"
. ./emsdk/emsdk_env.sh > /dev/null 2>&1

mkdir -p build/raylib-web web

# 1. raylib for the browser (only rebuilt when missing)
if [ ! -f build/raylib-web/libraylib.a ]; then
  echo "Building raylib for the web..."
  for f in rcore rshapes rtextures rtext rmodels raudio; do
    emcc -c "raylib/src/$f.c" -o "build/raylib-web/$f.o" -Os -std=gnu99 \
         -DPLATFORM_WEB -DGRAPHICS_API_OPENGL_ES2 -Iraylib/src -Iraylib/src/external/glfw/include
  done
  emar rcs build/raylib-web/libraylib.a build/raylib-web/*.o
fi

# 2. The app icon (drawn by a small Mac program)
if [ ! -f web/icon-180.png ]; then
  echo "Drawing the app icon..."
  clang -std=c99 -O2 -Iraylib/src make_icon.c -o build/make_icon raylib/src/libraylib.a \
        -framework Cocoa -framework IOKit -framework CoreVideo -framework QuartzCore -framework OpenGL \
        -framework CoreAudio -framework AudioToolbox
  ./build/make_icon web
fi

# 3. The game itself
echo "Building the game for the web..."
emcc main.c build/raylib-web/libraylib.a -o web/index.html -Os -std=gnu99 \
     -Iraylib/src -DPLATFORM_WEB -DGRAPHICS_API_OPENGL_ES2 \
     -sUSE_GLFW=3 -sASYNCIFY -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=67108864 -sFORCE_FILESYSTEM=1 \
     --shell-file web_shell.html
cp web_manifest.json web/manifest.json
echo "Done: open web/index.html through a web server (see README)."
