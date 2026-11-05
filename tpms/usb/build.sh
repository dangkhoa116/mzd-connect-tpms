#!/bin/sh
#
# Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
# SPDX-License-Identifier: MIT
#
# build.sh - build tpms-t611 for the car (run in WSL/Linux).
#
# The car has glibc 2.11 on kernel 3.0.35. A static build with a current
# glibc refuses to start there ("kernel too old": it needs 3.2), so this
# links dynamically against the m3 crosstool-ng toolchain's glibc 2.11.
#
#   sh build.sh                    -> tpms-t611 beside this script
#   M3=/path/to/m3-toolchain sh build.sh
#
# Then: python3 ../daemon/test_t611.py with
#   TPMS_T611_BIN="qemu-arm -L <car rootfs> ./tpms-t611"
# runs the same checks on the car binary.

set -e
HERE=`dirname "$0"`
M3=${M3:-$HOME/m3-toolchain}
T=$M3/bin/arm-cortexa9_neon-linux-gnueabi
"$T-gcc" -std=gnu99 -Wall -Wextra -Werror -Os -o "$HERE/tpms-t611" "$HERE/t611.c" -lrt
"$T-strip" "$HERE/tpms-t611"
# nothing newer than the car's glibc
if "$T-objdump" -T "$HERE/tpms-t611" | grep -o 'GLIBC_[0-9.]*' | sort -u | grep -v -x -e GLIBC_2.4 -e 'GLIBC_2\.[0-9]' -e 'GLIBC_2\.1[01]'; then
    echo "needs a newer glibc than the car's 2.11" >&2
    exit 1
fi
ls -l "$HERE/tpms-t611"
