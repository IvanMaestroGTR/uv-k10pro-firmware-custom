#!/usr/bin/env python3
"""GPS Info UI texts, the sky dial bitmap, the trigonometry and elevation
tables and the satellite marker shapes."""
import math
import os
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
from app_assets import Assets
from af_lcd import TINY

TITLE = "GPS INFO"
UI = [
    ("T_TITLE", TITLE),
    ("T_NO_GNSS", "NO GNSS"),
    ("T_SET_ON", "Set GPS ON in menu"),        # 18 normal-font chars: the full width
    ("T_K10_ONLY", "UV-K10 PRO GNSS ONLY"),
    ("T_HDOP", "HDOP"),                        # inverse tags, GeoNav's AZ style
    ("T_WAIT", "WAIT"),
    ("T_AZ", "AZ"),
    ("T_UTC", "UTC"),                          # tiny rows
    ("T_EL", "EL"),
    ("T_SNR", "SNR"),
    ("T_FIX", "FIX"),
    ("T_USED", "USED"),
    ("T_NO", "NO"),
    ("T_DASH", "--"),
    ("T_DB", " dB"),
    ("T_LAT", "LAT"),                          # position page (leaf2)
    ("T_LON", "LON"),
    ("T_ALT", "ALT"),
    ("T_M", " M"),
    ("T_SAT", " SAT"),
    ("T_DST", " DST"),
    ("T_NO_TIME", "--/--/-- --:--:--"),        # 17 normal-font chars
    ("T_NO_DATE", "--/--/--"),
]
# NMEA 4.1 system-ID slots. GLO/GAL stay as unreachable placeholders so BDS
# and QZSS retain their protocol IDs; the 5N31 parser accepts GPS/BDS/QZSS.
SYSTEMS = ["GPS", "GLO", "GAL", "BDS", "QZS"]
# Status-line tag: no data, then the GSA fix type 1..3.
TAGS = ["NO DATA", "NO FIX", "2D FIX", "3D FIX"]

# 16-point compass directions, for the azimuth of the selected satellite.
DIRS = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
        "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]

# Sky dial, north up: horizon ring with ticks every 30 degrees (longer at
# the cardinal points), N/E/S/W inside the ring, dotted 30 and 60 degree
# elevation rings and the zenith dot. The largest dial under the status
# line: 7 pages of 65 columns. LCD pixels are taller than wide: GeoNav's
# dial, vertical radius 22 for a horizontal 27, is round on the UV-K10 Pro
# glass, so every vertical radius is scaled by Y_NUM / Y_DEN.
DIAL_R = 32                    # horizontal radius; the centre is (DIAL_R, DIAL_CY)
Y_NUM, Y_DEN = 22, 27
DIAL_RY = round(DIAL_R * Y_NUM / Y_DEN)
DIAL_CY = 27
DIAL_W = 2 * DIAL_R + 1
DIAL_PAGES = 7
if DIAL_CY - DIAL_RY < 0 or DIAL_CY + DIAL_RY >= DIAL_PAGES * 8:
    sys.exit("sky dial taller than the frame buffer")


def polar(cx, cy, r, deg):
    a = math.radians(deg)
    return round(cx + r * math.sin(a)), round(cy - r * Y_NUM / Y_DEN * math.cos(a))


def segment(px, x0, y0, x1, y1):
    dx, dy = abs(x1 - x0), -abs(y1 - y0)
    sx, sy = (1 if x0 < x1 else -1), (1 if y0 < y1 else -1)
    err = dx + dy
    while True:
        px.add((x0, y0))
        if x0 == x1 and y0 == y1:
            return
        e2 = 2 * err
        if e2 >= dy:
            err += dy
            x0 += sx
        if e2 <= dx:
            err += dx
            y0 += sy


def circle(px, cx, cy, r, dotted=0):
    """Ellipse of horizontal radius r, vertical r * Y_NUM / Y_DEN; dotted =
    keep one point in `dotted`."""
    rx, ry = r, r * Y_NUM / Y_DEN
    pts = set()
    for k in range(720):
        a = math.radians(k / 2)
        pts.add((round(cx + rx * math.sin(a)), round(cy - ry * math.cos(a))))
    pts = sorted(pts, key=lambda q: math.atan2(q[1] - cy, q[0] - cx))
    px.update(p for i, p in enumerate(pts) if not dotted or i % dotted == 0)


def tiny(px, s, x, y):
    for ch in s:
        g = TINY[ord(ch) - 32]
        for i in range(3):
            for j in range(6):
                if g[i] >> j & 1:
                    px.add((x + i, y + j))
        x += 4


def pages(px, width, count):
    """Column bytes, LSB = top row, one block of `width` bytes per page."""
    out = bytearray()
    for page in range(count):
        for x in range(width):
            out.append(sum(1 << bit for bit in range(8) if (x, page * 8 + bit) in px))
    return bytes(out)


def el_radius(el):
    """Horizontal radius of elevation el: the horizon on the ring, the zenith
    at the centre."""
    return DIAL_R * (90 - el) / 90


def dial_pixels():
    px, cx, cy = set(), DIAL_R, DIAL_CY
    circle(px, cx, cy, DIAL_R)
    for el in (30, 60):
        circle(px, cx, cy, round(el_radius(el)), dotted=3)
    for k in range(0, 360, 30):
        segment(px, *polar(cx, cy, DIAL_R, k),
                *polar(cx, cy, DIAL_R - (3 if k % 90 == 0 else 2), k))
    px.add((cx, cy))
    for k, ch in ((0, "N"), (90, "E"), (180, "S"), (270, "W")):
        x, y = polar(cx, cy, DIAL_R - 7, k)
        tiny(px, ch, x - 1, y - 2)
    return px


def dial():
    return pages(dial_pixels(), DIAL_W, DIAL_PAGES)


# Satellite markers, 5 x 5 around the satellite: per system a filled shape
# (in the fix) and its outline (in view only). Column bytes, LSB = top row.
def shape(test):
    cols = []
    for i in range(5):
        cols.append(sum(1 << j for j in range(5) if test(i - 2, j - 2)))
    return cols


SQUARE = (lambda x, y: True, lambda x, y: abs(x) == 2 or abs(y) == 2)
DIAMOND = (lambda x, y: abs(x) + abs(y) <= 2, lambda x, y: abs(x) + abs(y) == 2)
ROUND = (lambda x, y: not (abs(x) == 2 and abs(y) == 2),
         lambda x, y: (abs(x) == 2) != (abs(y) == 2))
TRIANGLE = (lambda x, y: abs(x) <= (y + 3) // 2,
            lambda x, y: abs(x) <= (y + 3) // 2 and (y == 2 or abs(x) == (y + 3) // 2))
SHAPES = [SQUARE, ROUND, TRIANGLE, DIAMOND, SQUARE]   # GPS, GLO, GAL, BDS, QZS
SHAPE_STRIDE = 10


def shapes():
    out = []
    for fill, outline in SHAPES:
        out += shape(fill) + shape(outline)
    return out


# Hot tables, copied once onto the stack: the sine of 0..449 degrees in signed
# Q127 (the cosine of az is the sine of az + 90, no quadrant code), then the
# horizontal and vertical radius of each elevation 0..90 in pixels, then the
# marker shapes.
SIN_Q127 = [round(127 * math.sin(math.radians(d))) & 0xFF for d in range(450)]
EL_RX = [round(el_radius(el)) for el in range(91)]
EL_RY = [round(el_radius(el) * Y_NUM / Y_DEN) for el in range(91)]
TAB = SIN_Q127 + EL_RX + EL_RY + shapes()

a = Assets("GPSINFO")
ui_size = 0
for name, value in UI:
    a.text(name, value)
    ui_size += len(value) + 1
a.table("T_SYS", SYSTEMS, stride=4)
a.table("T_TAG", TAGS, stride=8)
a.table("T_DIR", DIRS, stride=4)
ui_size += 4 * len(SYSTEMS) + 8 * len(TAGS) + 4 * len(DIRS)
a.const("UI_SIZE", ui_size)
a.const("T_TITLE_CHARS", len(TITLE))
a.const("SYS_COUNT", len(SYSTEMS))
a.raw("DIAL", dial())
a.const("DIAL_R", DIAL_R)
a.const("DIAL_CY", DIAL_CY)
a.const("DIAL_W", DIAL_W)
a.const("DIAL_PAGES", DIAL_PAGES)
a.u8("TAB", TAB)
a.const("TAB_SIN", 0)
a.const("TAB_RX", 450)
a.const("TAB_RY", 541)
a.const("TAB_SHAPE", 632)
a.const("K10_ONLY_X", (128 - len(dict(UI)["T_K10_ONLY"]) * 4) // 2)
a.const("SHAPE_STRIDE", SHAPE_STRIDE)

if __name__ == "__main__":
    a.main()
