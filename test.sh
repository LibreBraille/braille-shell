#!/bin/sh
# Host tests for the terminal engine and the standalone frontend.
# Usage: sh test.sh [OUTPUT-DIR]   (default: build/)
set -eu
cd "$(dirname "$0")"
output=${1:-build}
mkdir -p "$output"
output=$(CDPATH= cd "$output" && pwd)
inc='-Iengine -Istandalone -Ivendor/libvterm-0.3.3/include -Ivendor/libvterm-0.3.3/src'
dbus_inc=$(pkg-config --cflags dbus-1)
gcc -std=c99 -O2 -w $inc -r vendor/libvterm-0.3.3/src/*.c -o "$output"/vterm-host.o
gcc -std=gnu11 -O2 -Wall -Wextra -Werror $inc engine/session.c tests/test_session.c "$output"/vterm-host.o -o "$output"/test-session
"$output"/test-session
gcc -std=gnu11 -O2 -Wall -Wextra -Werror $inc engine/input.c tests/test_input.c -o "$output"/test-input
"$output"/test-input
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    $inc engine/input.c tests/test_queue.c -Wl,--gc-sections -o "$output"/test-queue
"$output"/test-queue
gcc -std=gnu11 -O2 -Wall -Wextra -Werror $inc $dbus_inc standalone/main.c engine/input.c standalone/platform.c engine/session.c "$output"/vterm-host.o -ldl -o "$output"/shell-host
"$output"/shell-host --self-test
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -DBRAILLE_SHELL_PLATFORM_TEST \
    $inc $dbus_inc standalone/main.c engine/input.c standalone/platform.c engine/session.c "$output"/vterm-host.o -ldl -o "$output"/shell-mockable
sh tests/run_platform.sh "$output/shell-mockable"
echo 'Host tests passed.'
