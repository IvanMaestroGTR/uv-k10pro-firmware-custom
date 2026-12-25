#!/usr/bin/env bash
# Paged GPS Map Big App. Armel owns compilation and hardware validation.
set -euo pipefail

APP="$(basename "$PWD")"
APP_NAME="GPSMap"
APP_VER="1.0"
APP_API_MIN=5
APP_VMA=${APP_VMA:-0x20000280}
LEAF_WIN_SIZE=0x814                 # 2068 B: balanced margin for root and decoder
NLEAF=7
LEAF_NAMES="geometry background navigation labels trail loader decoder"
OUT="${APP_NAME// /}"

CC=/opt/toolchain/bin/arm-none-eabi-gcc
OBJCOPY=/opt/toolchain/bin/arm-none-eabi-objcopy
command -v arm-none-eabi-gcc >/dev/null 2>&1 && { CC=arm-none-eabi-gcc; OBJCOPY=arm-none-eabi-objcopy; }

CFLAGS="-mcpu=cortex-m0plus -mthumb -Os -fno-jump-tables -fno-tree-loop-distribute-patterns -std=gnu11 \
  -ffreestanding -fno-builtin -fno-common \
  -fomit-frame-pointer -ffunction-sections -fdata-sections -Wall -Wextra"
LDFLAGS="-nostdlib -nostartfiles -T app.ld -Wl,--defsym,APP_VMA=${APP_VMA} \
  -Wl,--defsym,LEAF_WIN_SIZE=${LEAF_WIN_SIZE} \
  -Wl,--gc-sections -Wl,-Map=${APP}.map -Wl,--build-id=none -Wl,--no-warn-rwx-segments"

rm -f ./*.app ./*.elf ./*.bin ./*.o

step() { printf '\r  🔨 %-13s [%d/5] %-8s' "$APP_NAME" "$1" "$2"; }
trap 'printf "\r  ❌ %-13s build failed            \n" "$APP_NAME"' ERR

step 1 assets
python3 ./gen_assets.py "${APP}_assets.bin" "${APP}_assets.h"

step 2 compile
"$CC" $CFLAGS -c "${APP}_app.c" -o "${APP}_root.o"
"$CC" $CFLAGS -c leaf0.c -o leaf0.o
"$CC" $CFLAGS -c leaf1.c -o leaf1.o
"$CC" $CFLAGS -c leaf2.c -o leaf2.o
"$CC" $CFLAGS -c leaf3.c -o leaf3.o
"$CC" $CFLAGS -c leaf4.c -o leaf4.o
"$CC" $CFLAGS -c leaf5.c -o leaf5.o
"$CC" $CFLAGS -c leaf6.c -o leaf6.o

step 3 link
"$CC" $CFLAGS $LDFLAGS "${APP}_root.o" leaf0.o leaf1.o leaf2.o leaf3.o leaf4.o leaf5.o leaf6.o -lgcc -o "${APP}.elf"
if grep -Eq 'libgcc\.a\(_(u)?divsi3\.o\)' "${APP}.map"; then
    printf 'GPS Map linked a libgcc division routine\n'; exit 1
fi

step 4 objcopy
"$OBJCOPY" -O binary -j .app "${APP}.elf" "${APP}.bin"
"$OBJCOPY" -O binary -j .leaf0 "${APP}.elf" leaf0.bin
"$OBJCOPY" -O binary -j .leaf1 "${APP}.elf" leaf1.bin
"$OBJCOPY" -O binary -j .leaf2 "${APP}.elf" leaf2.bin
"$OBJCOPY" -O binary -j .leaf3 "${APP}.elf" leaf3.bin
"$OBJCOPY" -O binary -j .leaf4 "${APP}.elf" leaf4.bin
"$OBJCOPY" -O binary -j .leaf5 "${APP}.elf" leaf5.bin
"$OBJCOPY" -O binary -j .leaf6 "${APP}.elf" leaf6.bin

step 5 pack
python3 ../pack_app.py "${APP}.bin" "${OUT}.app" \
    --name "$APP_NAME" --ver "$APP_VER" --api-min "$APP_API_MIN" \
    --vma "${APP_VMA}" --win-size "$LEAF_WIN_SIZE" \
    --leaf leaf0.bin --leaf leaf1.bin --leaf leaf2.bin --leaf leaf3.bin --leaf leaf4.bin --leaf leaf5.bin --leaf leaf6.bin \
    --require sysinfo --assets "${APP}_assets.bin" >/dev/null
trap - ERR

# Its size class, root and largest leaf (app_report.sh).
. ../app_report.sh
app_report "$APP_NAME" "${OUT}.app" "${APP}.bin"
