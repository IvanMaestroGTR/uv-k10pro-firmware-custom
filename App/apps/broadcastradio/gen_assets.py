#!/usr/bin/env python3
# Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
# Derived in part from Armel F4HWN's Broadcast FM assets.
#
# Broadcast Radio read-only assets: the shared texts, FM/AM band names, the
# receiver names, the Si4732 FM and AM start-up scripts, the RDS character
# table and the F icon. The FM and AM memories are not assets: they live in the
# app's own record log (rec_log), see broadcastradio_app.h.
#
#   ./gen_assets.py broadcastradio_assets.bin broadcastradio_assets.h
import os, sys, unicodedata
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from app_assets import Assets

TITLE_FM = "BROADCAST FM"
TITLE_AM = "BROADCAST AM"

a = Assets("BROADCASTRADIO")

# ---- shared / FM / AM texts ----
a.text("T_TITLE_FM", TITLE_FM)
a.text("T_TITLE_AM", TITLE_AM)
a.text("T_FM", "FM")
a.text("T_AM", "AM")
a.text("T_SAVE", "SAVE?")
a.text("T_DEL", "DEL?")
a.text("T_ASCAN", "A-SCAN(")
a.text("T_MSCAN", "M-SCAN")
a.text("T_MR_CH", "MR(CH")
a.text("T_VFO", "VFO")
a.text("T_VFO_CH", "VFO(CH")
a.text("T_CH", "CH-")
a.text("T_KHZ", "kHz")
a.text("T_MHZ", "MHz")
a.text("T_NOSI", "SI4732 ABSENT")
a.text("T_NOSI2", "AM UNAVAIL")
a.table("BAND_NAME", ["87.5-108M", "76-108M", "76-90M", "64-76M"])  # FM band 0..3
a.table("AM_BAND_NAME", ["LW", "MW", "SW"])                          # AM band 0..2
a.table("RX_NAME", ["BK1080", "SI4732"])                             # FM receiver 0..1

# ---- Si4732 start-up scripts: entries of [length, command...], 0 ends.
# POWER_UP is first; si_power_up() checks GET_REV right after it, then runs the
# rest. ----
a.u8("SI_INIT_FM", [
    3, 0x01, 0x10, 0x05,                    # POWER_UP: FM, 32.768 kHz crystal, analog audio
    6, 0x12, 0x00, 0x40, 0x00, 0x00, 63,    # RX_VOLUME = 63
    6, 0x12, 0x00, 0x11, 0x00, 0x00, 0x01,  # FM_DEEMPHASIS = 50 us (Europe)
    6, 0x12, 0x00, 0x15, 0x02, 0xAA, 0x01,  # FM_RDS_CONFIG: RDS on, block error thresholds
    2, 0x80, 0x04,                          # GPIO_CTL: GPO2 as an output
    2, 0x81, 0x00,                          # GPIO_SET: GPO2 low (no AM amplifier in FM)
    0,
])
a.u8("SI_INIT_AM", [
    3, 0x01, 0x11, 0x05,                    # POWER_UP: AM, 32.768 kHz crystal, analog audio
    6, 0x12, 0x00, 0x40, 0x00, 0x00, 63,    # RX_VOLUME = 63
    6, 0x12, 0x00, 0x33, 0x02, 0x00, 0x00,  # AM_SOFT_MUTE_MAX_ATTENUATION = 0 (stock)
    6, 0x12, 0x00, 0x31, 0x03, 0x78, 0x00,  # AM_AVC_MAX_GAIN = 0x7800 (stock)
    2, 0x80, 0x04,                          # GPIO_CTL: GPO2 as an output
    2, 0x81, 0x04,                          # GPIO_SET: GPO2 high (AM amplifier on)
    0,
])

# ---- RDS character set (IEC 62106 Annex E), codes 0x80..0xFF, folded to ASCII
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
a.u8("BMP_F", [0x3e, 0x7f, 0x41, 0x75, 0x75, 0x75, 0x7d, 0x7f, 0x3e])
a.const("T_TITLE_FM_CHARS", len(TITLE_FM))
a.const("T_TITLE_AM_CHARS", len(TITLE_AM))
a.main()
