#!/usr/bin/env bash
# Builds doom.exe for Windows x64 in the MSYS2 UCRT64 shell
set -euo pipefail

# UCRT64 compiler and libraries only
if [ "${MSYSTEM:-}" != "UCRT64" ]; then
    echo "Run this in the MSYS2 UCRT64 shell (MSYSTEM=UCRT64)." >&2
    exit 1
fi

# Extra arguments go to make
cd "$(dirname "$0")/linuxdoom-1.10"
make -f Makefile.win "$@"

# Nothing more to do when make removed or didn't build the exe, e.g. "clean"
[ -f doom.exe ] || exit 0

# DLLs for doom.exe plus SDL3.dll loaded at run time by sdl2-compat
SDL3="$MSYSTEM_PREFIX/bin/SDL3.dll"
for dll in $(ldd doom.exe "$SDL3" | awk '$3 ~ /ucrt64/ {print $3}' | sort -u) "$SDL3"; do
    cp -u "$dll" .
done

echo "built: $(pwd)/doom.exe"

# Reminder when no IWAD is present
if ! ls *.wad >/dev/null 2>&1; then
    echo "No IWAD here yet: copy one into $(pwd) (see README.win-x64.md)."
fi
