#!/bin/sh
# Build cutefish-snip. Needs only gcc and the GTK 3 / json-glib dev packages.
set -e
cd "$(dirname "$0")"
mkdir -p build
gcc -O2 -Wall -Wextra -Wno-unused-parameter -std=gnu11 \
    -DSNIP_SOURCE_ICONS="\"$(pwd)/data/icons\"" \
    src/main.c src/capture.c src/editor.c src/style.c \
    -o build/cutefish-snip \
    $(pkg-config --cflags --libs gtk+-3.0 json-glib-1.0 gio-unix-2.0) -lm
echo "built build/cutefish-snip"
