#!/usr/bin/env python3
# Broadcast FM read-only assets: texts, band and receiver names, the F icon,
# the Si4732 start-up script and the RDS character table.
#
#   ./gen_assets.py fm_assets.bin fm_assets.h
import os, sys, unicodedata
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from app_assets import Assets

TITLE = "BROADCAST FM"

a = Assets("FM")
a.text("T_TITLE", TITLE)
a.text("T_FM", "FM")
a.text("T_SAVE", "SAVE?")
a.text("T_DEL", "DEL?")
a.text("T_ASCAN", "A-SCAN(")
a.text("T_MSCAN", "M-SCAN")
a.text("T_MR_CH", "MR(CH")
a.text("T_VFO", "VFO")
a.text("T_VFO_CH", "VFO(CH")
a.text("T_CH", "CH-")
a.table("BAND_NAME", ["87.5-108M", "76-108M", "76-90M", "64-76M"])   # by band 0..3
a.table("RX_NAME", ["BK1080", "SI4732"])                              # by receiver 0..1
# Si4732 start-up, as the stock firmware does it in FM: entries of
# [length, command...], 0 ends. POWER_UP comes first (the app checks GET_REV
# right after it).
a.u8("SI_INIT", [
    3, 0x01, 0x10, 0x05,                    # POWER_UP: FM, 32.768 kHz crystal, analog audio
    6, 0x12, 0x00, 0x40, 0x00, 0x00, 63,    # RX_VOLUME = 63 (stock)
    6, 0x12, 0x00, 0x11, 0x00, 0x00, 0x01,  # FM_DEEMPHASIS = 50 us (Europe)
    6, 0x12, 0x00, 0x15, 0x02, 0xAA, 0x01,  # FM_RDS_CONFIG: RDS on, block error thresholds (stock)
    2, 0x80, 0x04,                          # GPIO_CTL: GPO2 as an output
    2, 0x81, 0x00,                          # GPIO_SET: GPO2 low, the AM amplifier off (stock FM)
    0,
])
# RDS character set (IEC 62106 Annex E), codes 0x80..0xFF, row by row. The
# fonts are ASCII only: each one is shown as its letter without the accent,
# else the nearest ASCII character.
RDS_HI = ("áàéèíìóòúùÑÇŞβ¡Ĳ"
          "âäêëîïôöûüñçşğıĳ"
          "ªα©‰Ğěňőπ€£$←↑→↓"
          "º¹²³±İńűµ¿÷°¼½¾§"
          "ÁÀÉÈÍÌÓÒÚÙŘČŠŽÐĿ"
          "ÂÄÊËÎÏÔÖÛÜřčšžđŀ"
          "ÃÅÆŒŷÝÕØÞŊŔĆŚŹŦð"
          "ãåæœŵýõøþŋŕćśźŧ ")
RDS_FOLD = {"β": "s", "¡": "!", "ı": "i", "α": "a", "©": "c", "‰": "%", "π": "p",
            "€": "E", "£": "L", "←": "<", "↑": "^", "→": ">", "↓": "v", "±": "+",
            "µ": "u", "¿": "?", "÷": "/", "°": "o", "¼": " ", "½": " ", "¾": " ",
            "§": "S", "Ð": "D", "đ": "d", "Æ": "A", "Œ": "O", "Ø": "O", "Þ": "P",
            "Ŋ": "N", "Ŧ": "T", "ð": "d", "æ": "a", "œ": "o", "ø": "o", "þ": "p",
            "ŋ": "n", "ŧ": "t"}


def rds_fold(c):
    f = RDS_FOLD.get(c) or unicodedata.normalize("NFKD", c)[0]
    assert " " <= f <= "~", c
    return f


assert len(RDS_HI) == 128
a.raw("RDS_CHARS", "".join(map(rds_fold, RDS_HI)).encode())   # by code - 0x80
a.u8("BMP_F", [0x3e,0x7f,0x41,0x75,0x75,0x75,0x7d,0x7f,0x3e])
a.const("T_TITLE_CHARS", len(TITLE))
a.main()
