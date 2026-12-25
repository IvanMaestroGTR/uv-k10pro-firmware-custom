#!/usr/bin/env python3
import os, sys
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from app_assets import Assets

a = Assets("FLASHMAP")
a.text("T_TITLE", "FLASH MAP")
a.table("T_ZONE", [
    "CONFIG 0", "STOCK DATA", "CALIBRATION", "STOCK APRS", "STOCK FONTS",
    "EMPTY (STOCK)", "CAL STAGING", "RESERVE", "APRS LOG",
    "POOL 256-383", "GPS MAP", "BOOT LOGO", "RX/TX LOG", "FREE SECTOR",
    "CONFIG 1", "CONFIG 2", "CONFIG 3", "CONFIG 4",
    "STATE A", "STATE B",
    "POOL 192-255",
    "FW0 ASSETS", "FW1 ASSETS", "FW2 ASSETS", "FW3 ASSETS", "FW4 ASSETS",
    "SECURITY 1", "SECURITY 2", "SECURITY 3",
])
a.table("T_DESC", [
    "Main channels + settings",
    "Factory radio data",
    "Factory calibration, protected",
    "Factory APRS data + blanks",
    "Factory display fonts",
    "Blank stock reserve",
    "Calibration restore staging",
    "Blank reserve, grows the pool",
    "Resident APRS log, 2 sectors",
    "App pages, numbered downward",
    "10/20/50/100/250 m, 640 KiB",
    "128 x 64 startup bitmap",
    "RX/TX log, 1024 records",
    "Free sector",
    "Multiboot slot, 128 KB",
    "Private channels + settings",
    "Free, or another app's page",
    "Firmware fonts + UI data",
    "App pages: code, assets, logs",
    "Blank, all bytes FF",
])
a.table("T_HEADER_STATE", ["EMPTY", "NO HEADER", "UNNAMED"])
a.table("T_TYPE", ["CONF", "CAL", "STOCK", "LOGO", "FREE", "LOG", "FW", "MB",
                   "APP", "ASSET", "LIVE", "SEC", "LOCK"])

# Multiboot state sector verdicts, indexed by MARK_* in flashmap_app.c.
a.table("T_STATE", ["Erased", "Corrupt record", "Legacy", "Gen "])
pair = "FW0, CONFIG 0"
a.text("T_LIVE_PAIR", pair)
a.const("LIVE_PAIR_FW", pair.index("FW") + 2)
a.const("LIVE_PAIR_CFG", pair.index("CONFIG ") + 7)

a.text("T_FW_MAX", "/118 KB")
a.table("T_UNIT", [" code", " assets"])
a.text("T_SEC_USED", " bytes written")
# The break before them; the note is the longer: its length sizes the buffer.
a.text("T_BREAK_TITLE", "SECURITY REGISTERS")
a.text("T_BREAK_NOTE", "3 x 1 KB, OUTSIDE MAIN ARRAY")

a.table("T_DUMP_MODE", ["HEX", "TEXT"])
a.u8("BMP_F", [0x3e, 0x7f, 0x41, 0x75, 0x75, 0x75, 0x7d, 0x7f, 0x3e])
a.main()
