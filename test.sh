#!/bin/sh
set -eu
cd "$(dirname "$0")"
output=$(CDPATH= cd ../.. && pwd)/dist/braille-shell
mkdir -p "$output"
engine=../../runtime/braille-shell/source
inc='-Ivendor/libvterm-0.3.3/include -Ivendor/libvterm-0.3.3/src'
dbus_inc=$(pkg-config --cflags dbus-1)
gcc -std=c99 -O2 -w $inc -r vendor/libvterm-0.3.3/src/*.c -o "$output"/vterm-host.o
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$engine" -Isource $inc "$engine/session.c" tests/test_session.c "$output"/vterm-host.o -o "$output"/test-session
"$output"/test-session
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$engine" -Isource "$engine/input.c" tests/test_input.c -o "$output"/test-input
"$output"/test-input
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -I"$engine" -Isource "$engine/input.c" tests/test_queue.c -Wl,--gc-sections -o "$output"/test-queue
"$output"/test-queue
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -I"$engine" -Isource $inc $dbus_inc source/main.c "$engine/input.c" source/platform.c "$engine/session.c" "$output"/vterm-host.o -ldl -o "$output"/shell-host
"$output"/shell-host --self-test
gcc -std=gnu11 -O2 -Wall -Wextra -Werror -DBRAILLE_SHELL_PLATFORM_TEST \
    -I"$engine" -Isource $inc $dbus_inc source/main.c "$engine/input.c" source/platform.c "$engine/session.c" "$output"/vterm-host.o -ldl -o "$output"/shell-mockable
sh tests/run_platform.sh "$output/shell-mockable"
arm_flags='-mcpu=cortex-a5 -mfpu=vfpv3-d16 -mfloat-abi=hard -fno-tree-vectorize'
imports=$(mktemp -d)
trap 'rm -rf -- "$imports"' EXIT
python3 -I ../../build/target-imports.py "$imports"
arm-linux-gnueabihf-gcc -std=c99 -O2 -w $arm_flags $inc -r vendor/libvterm-0.3.3/src/*.c -o "$output"/vterm-arm.o
arm-linux-gnueabihf-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -no-pie $arm_flags \
    -I"$engine" -Isource $inc $dbus_inc source/main.c "$engine/input.c" source/platform.c "$engine/session.c" "$output"/vterm-arm.o \
    ../compat/glibc-compat.c \
    -Wl,--wrap=__libc_start_main,--wrap=dlopen,--wrap=dlsym,--wrap=dlclose,--wrap=dlerror \
    -L"$imports" -Wl,--no-as-needed -l:libdl.so.2 -Wl,--as-needed -o "$output"/braille-shell
arm-linux-gnueabihf-readelf -h -A -d --version-info "$output"/braille-shell > "$output"/braille-shell.elf.txt
python3 -I ../../build/check-target-abi.py "$output"/braille-shell
echo 'Built host tests and Cortex-A5 app.'
