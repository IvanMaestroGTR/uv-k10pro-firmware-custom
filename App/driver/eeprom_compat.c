/* Copyright 2025 muzkr https://github.com/muzkr
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 *     Unless required by applicable law or agreed to in writing, software
 *     distributed under the License is distributed on an "AS IS" BASIS,
 *     WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *     See the License for the specific language governing permissions and
 *     limitations under the License.
 */

/**
 * -----------------------------------
 * Note:
 *
 *    Write operations are inherently inefficient; use this module very wisely!!
 *
 * ------------------------------------
 */

#include "driver/eeprom.h"
#include "driver/py25q16.h"
#include <string.h>

#define HOLE_ADDR 0x1000000

typedef struct
{
    uint32_t PY25Q16_Addr; // Sector address
    uint16_t EEPROM_Addr;
    uint16_t Size;
} AddrMapping_t;

#define _MK_MAPPING(PY25Q16_Addr, EEPROM_From, EEPROM_To) {PY25Q16_Addr, EEPROM_From, EEPROM_To - EEPROM_From}

static const AddrMapping_t ADDR_MAPPINGS[] = {
    _MK_MAPPING(0x000000, 0x000000, 0x001000),  // 256 MR Freq * 16 Bytes (ex 0x000000)
    _MK_MAPPING(0x001000, 0x001000, 0x002000),  // 256 MR Freq * 16 Bytes
    _MK_MAPPING(0x002000, 0x002000, 0x003000),  // 256 MR Freq * 16 Bytes
    _MK_MAPPING(0x003000, 0x003000, 0x004000),  // 256 MR Freq * 16 Bytes

    _MK_MAPPING(0x004000, 0x004000, 0x005000),  // 256 MR Name * 16 Bytes (ex 0x00e000)
    _MK_MAPPING(0x005000, 0x005000, 0x006000),  // 256 MR Name * 16 Bytes
    _MK_MAPPING(0x006000, 0x006000, 0x007000),  // 256 MR Name * 16 Bytes
    _MK_MAPPING(0x007000, 0x007000, 0x008000),  // 256 MR Name * 16 Bytes

    _MK_MAPPING(0x008000, 0x008000, 0x00886E),  // 1024 MR  + 7 VFO Attributes * 2 Bytes (ex 0x002000) 0x008000 -> 0x00880E
                                                // List name * 4 Bytes 0x00880E -> 0x00886E

    _MK_MAPPING(0x009000, 0x009000, 0x0090E9),  // 14 VFO * 16 Bytes = 0x9000 -> 0x90E0 (the old
                                                // 0x90D6 bound was 10 B short: it truncated the
                                                // 470 MHz VFO1 record at 0x90D0 -> 0x90DF)
                                                // Fox Hunt / Beacon settings * 9 Bytes 0x90E0 -> 0x90E9
                                                // (written directly by app/foxhunt.c; concatenated
                                                // here so aircopy clones them with the VFOs)

    _MK_MAPPING(0x00A000, 0x00A000, 0x00A18B),  // Settings * 16 Bytes (ex 0x004000)        0x00A000 -> 0x00A010
                                                // Settings * 16 Bytes (ex 0x005000)        0x00A010 -> 0x00A020
                                                // Settings FM * 8 Bytes (0x006000)         0x00A020 -> 0x00A028
                                                // MR FM * 128 Bytes (0x003000)             0x00A028 -> 0x00A0A8
                                                // Settings * 80 Bytes (0x007000)           0x00A0A8 -> 0x00A0F8
                                                // Settings * 56 Bytes (0x008000)           0x00A0F8 -> 0x00A130
                                                // Settings Scanlist * 8 Bytes (0x009000)   0x00A130 -> 0x00A138
                                                // Settings AES * 16 Bytes (0x00A000)       0x00A138 -> 0x00A148
                                                // Settings Spectrum * 8 Bytes              0x00A148 -> 0x00A150
                                                // Settings * 8 Bytes (0x00B000)            0x00A150 -> 0x00A158
                                                // Settings F4HWN * 8 Bytes (0x00C000)      0x00A158 -> 0x00A160
                                                // Settings Version * 16 Bytes              0x00A160 -> 0x00A170
                                                // Settings Mixed Scan Lists * 8 Bytes      0x00A170 -> 0x00A178
                                                // UV-K10 Pro blue key F3 short/long         0x00A180 -> 0x00A182
                                                // UV-K10 Pro RGB backlight + format marker  0x00A182 -> 0x00A186
                                                // UV-K10 Pro GNSS settings + format marker  0x00A186 -> 0x00A18A
                                                // UV-K10 Pro keypad mapping profile         0x00A18A -> 0x00A18B

    // UV-K10 Pro resident APRS options + format marker (K10_APRS_ADDR,
    // app/aprs.c) 0x00A18E -> 0x00A190, the MyCall station callsign
    // (SETTINGS_MY_CALL_ADDR) 0x00A190 -> 0x00A19A, then RfLog + format
    // marker (SETTINGS_RF_LOG_ADDR) 0x00A19A -> 0x00A19C. Mapped on their own
    // so the BatCal record right before them (0x00A18B -> 0x00A18E) stays out
    // of the view. CHIRP (its K10 driver uploads through 0x00A1A0) and
    // AirCopy (its settings block at 0x00A180) carry them.
    _MK_MAPPING(0x00A18E, 0x00A18E, 0x00A19C),

    // UV-K10 Pro: the factory calibration is the stock sector 0x020000 (0x010000
    // holds the stock VFOs). Keep this historical 512-byte read window for old
    // tools only. UV Studio uses the dedicated 4 KiB RFPARA protocol;
    // writes through EEPROM remain refused by the SPI driver guard.
    _MK_MAPPING(0x020000, 0x00B000, 0x00B200),

    _MK_MAPPING(0x200000, 0x00C000, 0x00D000),  // Boot Logo sector (4 KB), UV-K10 Pro compact map
                                                // [0x00..0x07] 8-byte header (reserved)
                                                // [0x08..0x407] 128x64 monochrome bitmap, 1024 Bytes
                                                // ST7565-native: 8 pages * 128 columns, column-major LSB-top

    // Not mapped, for documentation only (the EEPROM API uses 16-bit
    // addresses and could not reach a 32 KB window anyway):
    //
    // 0x00A18B -> 0x00A18E (UV-K10 Pro): BatCal divisor + format marker
    //                       (K10_BATCAL_ADDR). Per radio: kept out of the
    //                       settings window so backups and AirCopy do not
    //                       carry it to another radio.
    //
    // 0x0DE000 -> 0x0E0000 (UV-K10 Pro): APRS RX log * 8 KB / 2 sectors
    //                       (ENABLE_FEAT_F4HWN_APRS, accessed directly by
    //                       app/aprs.c, not through this layer)
    //
    // 0x201000 -> 0x209000 (UV-K10 Pro): RX/TX append-only log * 32 KB / 8 sectors
    //                       (ENABLE_FEAT_F4HWN_RXTX_LOG, accessed directly
    //                       by app/rxtx_log.c, not through this layer)
};

static void AddrTranslate(uint16_t EEPROM_Addr, uint16_t Size, uint32_t *PY25Q16_Addr_out, uint16_t *Size_out, bool *End_out);

void EEPROM_ReadBuffer(uint16_t Address, void *pBuffer, uint8_t Size)
{
    while (Size)
    {
        uint32_t PY_Addr;
        uint16_t PY_Size;
        AddrTranslate(Address, Size, &PY_Addr, &PY_Size, NULL);
        if (PY_Addr >= HOLE_ADDR)
        {
            memset(pBuffer, 0xff, PY_Size);
        }
        else
        {
            PY25Q16_ReadBuffer(PY_Addr, pBuffer, PY_Size);
        }
        Address += PY_Size;
        pBuffer += PY_Size;
        Size -= PY_Size;
    }
}

void EEPROM_WriteBuffer(uint16_t Address, const void *pBuffer, uint8_t Size)
{
    while (Size)
    {
        uint32_t PY_Addr;
        uint16_t PY_Size;
        bool AppendFlag;
        AddrTranslate(Address, Size, &PY_Addr, &PY_Size, &AppendFlag);
        if (PY_Addr < HOLE_ADDR)
        {
            PY25Q16_WriteBuffer(PY_Addr, pBuffer, PY_Size, AppendFlag);
        }
        Address += PY_Size;
        pBuffer += PY_Size;
        Size -= PY_Size;
    }
}

static void AddrTranslate(uint16_t EEPROM_Addr, uint16_t Size, uint32_t *PY25Q16_Addr_out, uint16_t *Size_out, bool *End_out)
{
    const AddrMapping_t *p = NULL;
    for (uint32_t i = 0, N = sizeof(ADDR_MAPPINGS) / sizeof(AddrMapping_t); i < N; i++)
    {
        p = ADDR_MAPPINGS + i;
        if (p->EEPROM_Addr <= EEPROM_Addr && EEPROM_Addr < (p->EEPROM_Addr + p->Size))
        {
            goto HIT;
        }
    }

    // A hole ends where the next mapping starts: clip it there, so a read or
    // write that crosses the hole still reaches that mapping (e.g. a CHIRP
    // block at 0x00A180 must reach the APRS record at 0x00A18E).
    uint32_t HoleEnd = (uint32_t)EEPROM_Addr + Size;
    for (uint32_t i = 0, N = sizeof(ADDR_MAPPINGS) / sizeof(AddrMapping_t); i < N; i++)
    {
        const uint32_t From = ADDR_MAPPINGS[i].EEPROM_Addr;
        if (From > EEPROM_Addr && From < HoleEnd)
        {
            HoleEnd = From;
        }
    }

    *PY25Q16_Addr_out = HOLE_ADDR;
    *Size_out = (uint16_t)(HoleEnd - EEPROM_Addr);
    return;

HIT:
    const uint16_t Off = EEPROM_Addr - p->EEPROM_Addr;
    const uint16_t Rem = p->Size - Off;
    if (Size > Rem)
    {
        Size = Rem;
    }

    *PY25Q16_Addr_out = HOLE_ADDR == p->PY25Q16_Addr ? HOLE_ADDR : (p->PY25Q16_Addr + Off);
    *Size_out = Size;

    if (End_out && HOLE_ADDR != p->PY25Q16_Addr)
    {
        // A write that ends a mapping may erase the rest of its sector only
        // when the mapping ends with that sector. The settings mapping ends
        // at 0x00A18B, and BatCal, the APRS options and MyCall follow it in
        // the same sector: a CHIRP block ending there must keep them.
        *End_out = (Size == Rem) &&
                   ((p->PY25Q16_Addr + p->Size) & 0xFFFu) == 0u;
    }
}
