#!/usr/bin/env bash
set -euo pipefail

APP="$(basename "$PWD")"
APP_NAME="MDC-FleetSync"
APP_VER="0.1"
APP_API_MIN=6
APP_VMA=${APP_VMA:-0x20000280}

CC=/opt/toolchain/bin/arm-none-eabi-gcc
OBJCOPY=/opt/toolchain/bin/arm-none-eabi-objcopy
command -v arm-none-eabi-gcc >/dev/null 2>&1 && { CC=arm-none-eabi-gcc; OBJCOPY=arm-none-eabi-objcopy; }

command -v "$CC" >/dev/null 2>&1 || { echo "ARM compiler not found: $CC"; exit 1; }
command -v "$OBJCOPY" >/dev/null 2>&1 || { echo "ARM objcopy not found: $OBJCOPY"; exit 1; }

CFLAGS="-mcpu=cortex-m0plus -mthumb -Oz -fno-jump-tables -std=gnu11 -ffreestanding -fno-builtin -fno-common \
  -fomit-frame-pointer -ffunction-sections -fdata-sections -Wall -Wextra"
LDFLAGS="-nostdlib -nostartfiles -T app.ld -Wl,--defsym,APP_VMA=${APP_VMA} \
  -Wl,--gc-sections -Wl,-Map=${APP}.map -Wl,--build-id=none -Wl,--no-warn-rwx-segments"

rm -f ./*.app ./*.elf ./*.bin
trap 'echo "MDC-FleetSync build failed"; exit 1' ERR

"$CC" $CFLAGS $LDFLAGS mdcfleetsync_app.c -lgcc -o "${APP}.elf"
"$OBJCOPY" -O binary -j .app "${APP}.elf" "${APP}.bin"
python3 ../pack_app.py "${APP}.bin" "MDC-FleetSync.app" \
    --name "$APP_NAME" --ver "$APP_VER" --api-min "$APP_API_MIN" \
    --vma "${APP_VMA}" --silent-service >/dev/null

BYTES=$(wc -c < "${APP}.bin")
if [ "$BYTES" -gt 4096 ]; then
  echo "MDC-FleetSync overlay overflows 4 KiB: ${BYTES} B"
  exit 1
fi
. ../app_report.sh
app_report "$APP_NAME" "MDC-FleetSync.app"
