#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
binary=${1:-../../dist/braille-shell/shell-mockable}
case "$binary" in /*) ;; *) binary=$PWD/$binary ;; esac
output=$(dirname "$binary")
if [ ! -x "$binary" ]; then
    echo "Missing test-hook app: run sh build.sh first (or supply its path)." >&2
    exit 2
fi
if ! grep -aq BRAILLE_SHELL_TEST_DISPLAY "$binary" || ! grep -aq BRAILLE_SHELL_TEST_CELLS "$binary"; then
    echo "Refusing app without BRAILLE_SHELL_PLATFORM_TEST hooks: $binary" >&2
    exit 2
fi
mkdir -p "$output"
gcc -std=gnu11 -O2 -Wall -Wextra -Werror $(pkg-config --cflags dbus-1) \
    tests/test_platform.c $(pkg-config --libs dbus-1) -o "$output/test-platform"
# The production platform uses DBUS_BUS_SYSTEM. Point that at an isolated daemon,
# never the host system bus, and keep the fake services on the very same daemon.
exec dbus-run-session -- sh -c '
    export DBUS_SYSTEM_BUS_ADDRESS="$DBUS_SESSION_BUS_ADDRESS"
    exec "$1/test-platform" "$2"
' sh "$output" "$binary"
