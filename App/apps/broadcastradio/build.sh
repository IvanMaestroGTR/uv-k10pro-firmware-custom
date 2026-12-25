#!/usr/bin/env bash
# Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
# Paged Broadcast Radio bigapp (FM + AM). Armel owns compilation and hardware
# validation. Invoked by ../../../compile-app.sh inside the uvk1-uvk5v3 image.
set -euo pipefail

APP="$(basename "$PWD")"
APP_NAME="FM/AM Radio"              # menu display name (<= 11 chars); slug/dir stays broadcastradio
APP_VER="0.4"
APP_API_MIN=5
APP_VMA=${APP_VMA:-0x20000280}
LEAF_WIN_SIZE=0x680                 # 1664 B leaf window; root budget = 4096 - this (2432 B)
NLEAF=4
LEAF_NAMES="ui keys scan life"      # compile-app.sh's report, leaf order (LEAF_UI/KEYS/SCAN/LIFE)
OUT="$APP"                          # output file name (APP_NAME may hold spaces or '/')

CC=/opt/toolchain/bin/arm-none-eabi-gcc
OBJCOPY=/opt/toolchain/bin/arm-none-eabi-objcopy
command -v arm-none-eabi-gcc >/dev/null 2>&1 && { CC=arm-none-eabi-gcc; OBJCOPY=arm-none-eabi-objcopy; }

CFLAGS="-mcpu=cortex-m0plus -mthumb -Oz -fno-jump-tables -std=gnu11 -ffreestanding -fno-builtin -fno-common \
  -fomit-frame-pointer -ffunction-sections -fdata-sections -Wall -Wextra"
LDFLAGS="-nostdlib -nostartfiles -T app.ld -Wl,--defsym,APP_VMA=${APP_VMA} \
  -Wl,--defsym,LEAF_WIN_SIZE=${LEAF_WIN_SIZE} -Wl,--gc-sections -Wl,-Map=${APP}.map \
  -Wl,--build-id=none -Wl,--no-warn-rwx-segments"

rm -f ./*.app ./*.elf ./*.bin ./*.o

step() { printf '\r  🔨 %-13s [%d/5] %-8s' "$APP_NAME" "$1" "$2"; }
trap 'printf "\r  ❌ %-13s build failed            \n" "$APP_NAME"' ERR

step 1 assets
python3 ./gen_assets.py "${APP}_assets.bin" "${APP}_assets.h"

step 2 compile
"$CC" $CFLAGS -c "${APP}_app.c" -o "${APP}_root.o"
"$CC" $CFLAGS -c leaf_ui.c   -o leaf0.o
"$CC" $CFLAGS -c leaf_keys.c -o leaf1.o
"$CC" $CFLAGS -c leaf_scan.c -o leaf2.o
"$CC" $CFLAGS -c leaf_life.c -o leaf3.o

step 3 link
"$CC" $CFLAGS $LDFLAGS "${APP}_root.o" leaf0.o leaf1.o leaf2.o leaf3.o -lgcc -o "${APP}.elf"

step 4 objcopy
"$OBJCOPY" -O binary -j .app "${APP}.elf" "${APP}.bin"
leaves=()
for ((i = 0; i < NLEAF; i++)); do
    "$OBJCOPY" -O binary -j ".leaf${i}" "${APP}.elf" "leaf${i}.bin"
    leaves+=(--leaf "leaf${i}.bin")
done

step 5 pack
python3 ../pack_app.py "${APP}.bin" "${OUT}.app" --name "$APP_NAME" --ver "$APP_VER" \
    --api-min "$APP_API_MIN" --vma "$APP_VMA" --win-size "$LEAF_WIN_SIZE" \
    --assets "${APP}_assets.bin" --shortcut fm --log-sectors 2 --require fm \
    "${leaves[@]}" >/dev/null
trap - ERR

# --log-sectors 2: the record log (the FM/AM store) takes two sectors of its
# own, past the code. Two, so that the ring erase never drops the only copy.
# Its size class, root and largest leaf (app_report.sh).
. ../app_report.sh
app_report "$APP_NAME" "${OUT}.app" "${APP}.bin"
