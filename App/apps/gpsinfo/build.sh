#!/usr/bin/env bash
# Paged GPS Info: root plus the dial, bars, position, overview and details leaves.
# Armel owns compilation and hardware validation.
set -euo pipefail

APP="$(basename "$PWD")"
APP_NAME="GPSInfo"
APP_VER="1.0"
APP_API_MIN=5                       # radio_ctl: APP_RADIO_GNSS_LINE; leaf_load
APP_VMA=${APP_VMA:-0x20000280}
LEAF_WIN_SIZE=0x460                 # 1120 B: the position leaf is the largest
LEAVES="leaf0 leaf1 leaf2 leaf3 leaf4"
LEAF_NAMES="dial bars position overview details"   # compile-app.sh labels, in leaf order
OUT="GPSInfo"

CC=/opt/toolchain/bin/arm-none-eabi-gcc
OBJCOPY=/opt/toolchain/bin/arm-none-eabi-objcopy
command -v arm-none-eabi-gcc >/dev/null 2>&1 && { CC=arm-none-eabi-gcc; OBJCOPY=arm-none-eabi-objcopy; }

CFLAGS="-mcpu=cortex-m0plus -mthumb -Oz -fno-jump-tables -fno-tree-loop-distribute-patterns -std=gnu11 \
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
for leaf in $LEAVES; do "$CC" $CFLAGS -c "$leaf.c" -o "$leaf.o"; done

step 3 link
"$CC" $CFLAGS $LDFLAGS "${APP}_root.o" $(for leaf in $LEAVES; do printf '%s.o ' "$leaf"; done) \
    -lgcc -o "${APP}.elf"
if grep -Eq 'libgcc\.a\(_(u)?divsi3\.o\)' "${APP}.map"; then
    printf 'GPS Info linked a libgcc division routine\n'; exit 1
fi

step 4 objcopy
"$OBJCOPY" -O binary -j .app "${APP}.elf" "${APP}.bin"
LEAF_ARGS=()
LEAF=0
for leaf in $LEAVES; do
    "$OBJCOPY" -O binary -j ".$leaf" "${APP}.elf" "$leaf.bin"
    LEAF_ARGS+=(--leaf "$leaf.bin")
    SIZE=$(wc -c < "$leaf.bin")
    LEAF=$(( SIZE > LEAF ? SIZE : LEAF ))
done

step 5 pack
python3 ../pack_app.py "${APP}.bin" "${OUT}.app" \
    --name "$APP_NAME" --ver "$APP_VER" --api-min "$APP_API_MIN" \
    --vma "${APP_VMA}" --win-size "$LEAF_WIN_SIZE" "${LEAF_ARGS[@]}" \
    --shortcut gpsinfo --assets "${APP}_assets.bin" >/dev/null
trap - ERR

# Its size class, root and largest leaf (app_report.sh).
. ../app_report.sh
app_report "$APP_NAME" "${OUT}.app" "${APP}.bin"
