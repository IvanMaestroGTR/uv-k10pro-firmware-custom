#!/usr/bin/env python3
"""Python model of GPS Info (gpsinfo_app.c and its leaves): the same parser
and drawing, line for line,
on the real assets of gen_assets.py and the firmware fonts (af_lcd), fed with
sample NMEA. Checks the parser on the CASIC and NMEA 4.1 talkers and writes
the screens as a PNG with the glass aspect (pixels 5 wide, 6 tall).

    python3 model.py [out.png]
"""
import os
import sys
from functools import reduce

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
sys.path.insert(0, os.path.join(HERE, "..", ".."))
sys.dont_write_bytecode = True
import af_lcd          # noqa: E402
import gen_assets as ga  # noqa: E402

blob, lines, _ = ga.a.build()
OFF = {name: off for name, off, _ in lines}
C = dict(ga.a.extra)
C.update(OFF)
C.update({name + "_LEN": size for name, _, size in lines})

SAT_MAX, USED_MAX = 24, 24
NONE, SYS_ANY, EL_NONE = -32768, 0xFF, 0xFF
SYS_GPS, SYS_GLO, SYS_GAL, SYS_BDS, SYS_QZS = range(5)
PAGE_POS, PAGE_SKY, PAGE_SYS = 0, 1, 2
CX, CY = C["DIAL_R"], C["DIAL_CY"]
BIG_X, TAG_X, HDOP_X, AZ_X, NAME_X = 66, 68, 88, 80, 76
RULE_Y, ROW_Y, ROW_LAST, STATUS_MID = 26, 30, 46, 76
BAR_TOP, BAR_BASE, BAR_SPAN = 9, 45, 36
BIG = af_lcd.parse_font("gFontBigDigitsCompact", 20)[:11]   # Terminus '0'..'9', '-'
TAB = blob[OFF["TAB"]:OFF["TAB"] + C["TAB_LEN"]]


def cstr(off):
    end = blob.index(0, off)
    return blob[off:end].decode()


def ui_sys(sys_):
    return cstr(OFF["T_SYS"] + sys_ * C["T_SYS_STRIDE"])


class App:
    """state_t plus the app's functions."""

    def __init__(self, avail=True, tz=None):
        self.sat = []                    # dicts: sys prn el snr az
        self.used = []                   # (sys, prn)
        self.fix = 0                      # 0 none, 2/3 dimension, 4 generic
        self.page = PAGE_POS
        self.dirty = False
        self.sel = None                  # (sys, prn)
        self.avail = avail
        self.heard = False
        self.silent = False
        self.prev_gsa = False
        self.utc = ""
        self.date = None                 # (day, month, year % 100)
        self.pos = None                  # (lat, lon in 1e-5 degree, alt in m)
        self.tz = tz                     # (zone minutes, dst) or None: UTC
        self.hdop = ""
        self.wait_s = 0
        self.line = ""
        self.lcd = af_lcd.Lcd()

    # ---- NMEA ----
    def field(self, n):
        p = 0
        s = self.line + "\0"
        while n:
            c = s[p]
            p += 1
            if c in "\0*":
                return None
            if c == ",":
                n -= 1
        return p

    def value(self, n):
        p = self.field(n)
        if p is None:
            return NONE
        s = self.line + "\0"
        if not s[p].isdigit():
            return NONE
        v = 0
        while s[p].isdigit():
            v = v * 10 + int(s[p])
            p += 1
        return v

    def valid(self):
        if "*" not in self.line:
            return False
        p = self.line.index("*")
        body, tail = self.line[:p], self.line[p + 1:]
        if p < 6 or len(tail) < 2:
            return False
        return int(tail[:2], 16) == reduce(lambda a, c: a ^ ord(c), body, 0)

    def talker(self):
        a, b = self.line[0], self.line[1]
        if a == "B" and b == "D":
            return SYS_BDS
        if a != "G":
            return SYS_ANY
        return {"P": SYS_GPS, "B": SYS_BDS, "Q": SYS_QZS}.get(b, SYS_ANY)

    def find(self, sys_, prn):
        for i, s in enumerate(self.sat):
            if s["sys"] == sys_ and s["prn"] == prn:
                return i
        return -1

    def set_fix(self, fix):
        if fix:
            if fix <= 3:
                self.fix = fix
            elif self.fix not in (2, 3):
                self.fix = 4
        else:
            self.fix = 0
            self.used = []
            self.hdop = ""
            self.pos = None

    def parse_gsv(self, sys_):
        if sys_ == SYS_ANY:
            return
        if self.value(2) == 1:
            self.sat = [s for s in self.sat if s["sys"] != sys_]
        f = 4
        while f <= 16 and self.field(f + 3) is not None:
            prn = self.value(f)
            if 0 < prn <= 255:
                i = self.find(sys_, prn)
                if i < 0:
                    if len(self.sat) >= SAT_MAX:
                        return
                    self.sat.append({})
                    i = len(self.sat) - 1
                el, az, snr = self.value(f + 1), self.value(f + 2), self.value(f + 3)
                self.sat[i] = dict(sys=sys_, prn=prn,
                                   el=EL_NONE if (el < 0 or el > 90 or az < 0 or az > 359) else el,
                                   az=az & 0xFFFF, snr=0 if snr <= 0 else min(snr, 99))
            f += 4

    def parse_gsa(self, sys_):
        if not self.prev_gsa:
            self.used = []
        if sys_ == SYS_ANY:
            sid = self.value(18)
            if 1 <= sid <= C["SYS_COUNT"]:
                sys_ = sid - 1
        fix = self.value(2)
        if fix == 1:
            self.set_fix(0)
        elif fix in (2, 3):
            self.set_fix(fix)
        for f in range(3, 15):
            prn = self.value(f)
            if 0 < prn <= 255 and len(self.used) < USED_MAX:
                self.used.append((sys_, prn))

    def parse_gga(self):
        s = self.line + "\0"
        quality = self.value(6)
        p = self.field(8)
        h = ""
        while p is not None and len(h) < 4 and (s[p].isdigit() or s[p] == "."):
            h += s[p]
            p += 1
        self.hdop = h
        if quality == 0:
            self.set_fix(0)
        elif quality > 0:
            self.set_fix(4)
            lat, lon, alt = self.coordinate(2), self.coordinate(4), self.altitude()
            self.pos = (lat, lon, alt) if NONE not in (lat, lon, alt) else None

    def coordinate(self, n):
        s = self.line + "\0"
        ip = self.value(n)
        h = self.field(n + 1)
        if ip < 0 or h is None:
            return NONE
        p = self.field(n)
        while s[p].isdigit():
            p += 1
        if s[p] == ".":
            p += 1
        frac = 0
        for _ in range(5):
            frac *= 10
            if s[p].isdigit():
                frac += int(s[p])
                p += 1
        v = (ip // 100) * 100000 + ((ip % 100) * 100000 + frac) // 60
        return -v if s[h] in "SW" else v

    def altitude(self):
        s = self.line + "\0"
        p = self.field(9)
        if p is None:
            return NONE
        below = s[p] == "-"
        p += below
        if not s[p].isdigit():
            return NONE
        v = 0
        while s[p].isdigit():
            v = v * 10 + int(s[p])
            p += 1
        return -v if below else v

    def parse_rmc(self):
        s = self.line + "\0"
        p = self.field(1)
        i = 0
        while p is not None and i < 6 and s[p + i].isdigit():
            i += 1
        self.utc = s[p:p + 2] + ":" + s[p + 2:p + 4] + ":" + s[p + 4:p + 6] if i == 6 else ""
        p = self.field(9)
        d = s[p:p + 6] if p is not None else ""
        self.date = (int(d[0:2]), int(d[2:4]), int(d[4:6])) if len(d) == 6 and d.isdigit() else None
        p = self.field(2)
        if p is not None and s[p] == "A":
            self.set_fix(4)
        elif p is not None and s[p] == "V":
            self.set_fix(0)
        self.dirty = True                 # the C redraws only here

    def parse(self):
        sys_ = self.talker()
        t = self.line[2:5]
        if t == "GSV":
            self.parse_gsv(sys_)
        elif t == "GSA":
            self.parse_gsa(sys_)
        elif t == "GGA":
            self.parse_gga()
        elif t == "RMC":
            self.parse_rmc()
        self.prev_gsa = t == "GSA"

    def feed(self, sentences):
        for s in sentences:
            self.line = s[1:] if s.startswith("$") else s
            if self.valid():
                self.parse()
                self.heard = True

    def is_used(self, s):
        return bool(self.fix) and any(
            p == s["prn"] and (y == s["sys"] or y == SYS_ANY) for y, p in self.used)

    def count(self, sys_):
        sats = [t for t in self.sat if sys_ == SYS_ANY or t["sys"] == sys_]
        return len(sats), sum(self.is_used(t) for t in sats)

    # ---- drawing ----
    def plot(self, x, y, black=True):
        if 0 <= x < 128 and 0 <= y < 56:
            self.lcd.pixel(False, x, y, black)

    def frame(self, x0, y0, x1, y1, black):
        for x in range(x0, x1 + 1):
            self.plot(x, y0, black)
            self.plot(x, y1, black)
        for y in range(y0, y1 + 1):
            self.plot(x0, y, black)
            self.plot(x1, y, black)

    def tiny(self, s, x, y):
        assert 0 <= y <= 50, "tiny text outside the frame buffer"
        self.lcd.print_tiny(s, x & 0xFF, y)

    def degree(self, x, y):
        self.frame(x, y, x + 2, y + 2, True)

    def dots(self, x0, step, y):
        for x in range(x0, 128, step):
            self.plot(x, y)

    def display_freq(self, s, x, line):
        """UI_DisplayFrequency, Terminus compact digits."""
        for ch in s:
            g = BIG[10 if ch == "-" else int(ch)]
            for i in range(10):
                self.lcd.fb[line][x + 2 + i] = g[i]
                self.lcd.fb[line + 1][x + 2 + i] = g[10 + i]
            x += 13

    def marker(self, x, y, sys_, used):
        base = C["TAB_SHAPE"] + sys_ * C["SHAPE_STRIDE"]
        for i in range(5):
            fill, outline = TAB[base + i], TAB[base + 5 + i]
            ink = fill if used else outline
            for j in range(5):
                if fill >> j & 1:
                    self.plot(x - 2 + i, y - 2 + j, bool(ink >> j & 1))

    def sky_xy(self, s):
        a, q = s["az"], 0
        while a >= 90:
            a -= 90
            q += 1
        def i8(v):
            return v - 256 if v > 127 else v
        sn = i8(TAB[C["TAB_SIN"] + s["az"]])
        cs = i8(TAB[C["TAB_SIN"] + 90 + s["az"]])
        x = CX + ((TAB[C["TAB_RX"] + s["el"]] * sn + 64) >> 7)
        y = CY - ((TAB[C["TAB_RY"] + s["el"]] * cs + 64) >> 7)
        return x, y

    def status(self):
        if self.page >= PAGE_SYS:
            sys_ = self.page - PAGE_SYS
            seen, used = self.count(sys_)
            t = "%s %d/%d" % (ui_sys(sys_), used, seen)
        else:
            if not self.heard or self.silent:
                t = cstr(OFF["T_TAG"])                       # NO DATA
            elif not self.fix:
                t = cstr(OFF["T_TAG"] + C["T_TAG_STRIDE"])  # NO FIX
            elif self.fix <= 3:
                t = cstr(OFF["T_TAG"] + self.fix * C["T_TAG_STRIDE"])
            else:
                t = cstr(OFF["T_FIX"])                       # dimension unknown
        self.lcd.status = bytearray(128)
        self.lcd.print_inverse(cstr(OFF["T_TITLE"]), 2, 0, True, 2 + C["T_TITLE_CHARS"] * 4)
        if self.avail:
            self.lcd.print_tiny(t, STATUS_MID - len(t) * 4, 1, True)
        self.lcd.battery()

    def headline(self, big, unit):
        self.display_freq(big, BIG_X, 0)
        self.lcd.print_normal(unit, BIG_X + 2 + len(big) * 13, 0, 1)

    def tag(self, key):
        t = cstr(OFF[key])
        self.lcd.print_inverse(t, TAG_X, 2, False, TAG_X + len(t) * 4)

    def row(self, label, x, value, right):
        if self.row_y > ROW_LAST:
            return
        self.tiny(label, x, self.row_y)
        self.tiny(value, right - len(value) * 4, self.row_y)
        self.row_y += 8

    def overview(self):
        seen, used = self.count(SYS_ANY)
        self.headline(str(used), "/%d" % seen)
        if self.fix:
            self.tag("T_HDOP")
            s = self.hdop or cstr(OFF["T_DASH"])
        else:
            self.tag("T_WAIT")
            sec = self.wait_s
            s = "%d:%d%d" % (sec // 60, sec % 60 // 10, sec % 10)
        self.lcd.print_bold(s, HDOP_X, 0, 2)
        self.dots(TAG_X, 2, RULE_Y)
        self.row_y = ROW_Y
        for sys_ in range(C["SYS_COUNT"]):
            if self.row_y >= ROW_LAST:
                break
            n, used = self.count(sys_)
            if not n:
                continue
            self.marker(TAG_X + 2, self.row_y + 2, sys_, True)
            self.row(ui_sys(sys_), NAME_X, "%d/%d" % (used, n), 128)
        self.row(cstr(OFF["T_UTC"]), TAG_X, self.utc or cstr(OFF["T_DASH"]), 128)

    def details(self, s):
        self.headline("%02d" % s["prn"], ui_sys(s["sys"]))
        self.tag("T_AZ")
        known = s["el"] != EL_NONE
        if known:
            t = str(s["az"])
            self.lcd.print_bold(t, AZ_X, 0, 2)
            x = AZ_X + len(t) * 7
            self.degree(x, 16)
            d = (s["az"] * 2 + 22) // 45 & 15
            self.lcd.print_normal(cstr(OFF["T_DIR"] + d * C["T_DIR_STRIDE"]), x + 5, 0, 2)
        else:
            self.lcd.print_bold(cstr(OFF["T_DASH"]), AZ_X, 0, 2)
        self.dots(TAG_X, 2, RULE_Y)
        self.row_y = ROW_Y
        dash = cstr(OFF["T_DASH"])
        if known:
            self.degree(124, self.row_y)
            self.row(cstr(OFF["T_EL"]), TAG_X, str(s["el"]), 123)
        else:
            self.row(cstr(OFF["T_EL"]), TAG_X, dash, 128)
        self.row(cstr(OFF["T_SNR"]), TAG_X, str(s["snr"]) + cstr(OFF["T_DB"]) if s["snr"] else dash, 128)
        self.row(cstr(OFF["T_FIX"]), TAG_X, cstr(OFF["T_USED"] if self.is_used(s) else OFF["T_NO"]), 128)

    def draw_sky(self, sel):
        dial = blob[OFF["DIAL"]:OFF["DIAL"] + C["DIAL_LEN"]]
        for page in range(C["DIAL_PAGES"]):
            self.lcd.fb[page][0:C["DIAL_W"]] = dial[page * C["DIAL_W"]:(page + 1) * C["DIAL_W"]]
        for s in self.sat:
            if s["el"] != EL_NONE:
                self.marker(*self.sky_xy(s), s["sys"], self.is_used(s))
        if sel < 0:
            self.overview()
            return
        s = self.sat[sel]
        if s["el"] != EL_NONE:
            x, y = self.sky_xy(s)
            self.frame(x - 3, y - 3, x + 3, y + 3, False)
            self.frame(x - 4, y - 4, x + 4, y + 4, True)
        self.details(s)

    def draw_bars(self, sys_, sel):
        for y in range(BAR_BASE - 7, BAR_TOP + 7, -7):     # 10..40 dB-Hz
            self.dots(0, 4, y)
        self.dots(0, 1, BAR_BASE + 1)
        n, _ = self.count(sys_)
        if not n:
            return
        pitch = min(126 // n, 12)
        w = pitch - 4 if pitch > 8 else pitch - 2
        x = (128 - pitch * n) // 2 + 2
        for i, s in enumerate(self.sat):
            if s["sys"] != sys_:
                continue
            fixed = self.is_used(s)
            top = BAR_BASE - min(s["snr"], 50) * BAR_SPAN // 50
            for y in range(top, BAR_BASE + 1):
                for dx in range(w):
                    self.plot(x + dx, y, fixed or dx == 0 or dx == w - 1 or y == top)
            lx = x + ((w - 7) >> 1)
            if s["snr"] and pitch > 9:
                self.tiny("%02d" % s["snr"], lx, top - 7)
            t = "%02d" % s["prn"]
            if i == sel:
                assert lx >= 2 and lx + 7 <= 127, "inverse PRN tag off the page"
                self.lcd.print_inverse(t, lx, 6, False, lx + 7)
            else:
                self.tiny(t, lx, 49)
            x += pitch

    def no_gnss(self):
        self.lcd.print_bold(cstr(OFF["T_NO_GNSS"]), 0, 127, 2)
        self.lcd.print_normal(cstr(OFF["T_SET_ON"]), 0, 127, 4)
        self.tiny(cstr(OFF["T_K10_ONLY"]), C["K10_ONLY_X"], 50)

    def selected(self):
        return self.find(*self.sel) if self.sel else -1

    def draw(self):
        self.lcd = af_lcd.Lcd()
        self.status()
        if not self.avail:
            self.no_gnss()
        elif self.page >= PAGE_SYS:
            self.draw_bars(self.page - PAGE_SYS, self.selected())
        elif self.page == PAGE_SKY:
            self.draw_sky(self.selected())
        else:
            self.draw_position()
        return self.lcd

    # ---- leaf2: the position page ----
    def label(self, s, x, page):
        self.lcd.print_inverse(s, x, page, False, x + len(s) * 4)

    def value_row(self, key, v, page):
        self.label(cstr(OFF[key]), 2, page)
        assert len(v) * 7 <= 128 - 14, "position value runs into its tag"
        self.lcd.print_normal(v, 128 - len(v) * 7, 0, page)

    @staticmethod
    def month_days(m, yy):
        return 28 + (yy % 4 == 0) if m == 2 else 30 + ((m + (m > 7)) & 1)

    def local_time(self):
        hh, mm, ss = int(self.utc[0:2]), int(self.utc[3:5]), self.utc[6:8]
        minutes = hh * 60 + mm
        d, m, y = self.date if self.date else (0, 0, 0)
        if self.tz:
            minutes += self.tz[0] + (60 if self.tz[1] else 0)
        if minutes < 0:
            minutes += 1440
            if d:
                d -= 1
                if d == 0:
                    m -= 1
                    if m == 0:
                        m, y = 12, (y - 1 if y else 99)
                    d = self.month_days(m, y)
        elif minutes >= 1440:
            minutes -= 1440
            if d:
                d += 1
                if d > self.month_days(m, y):
                    d = 1
                    m += 1
                    if m > 12:
                        m, y = 1, (y + 1 if y < 99 else 0)
        date = "%02d/%02d/%02d" % (d, m, y) if d else cstr(OFF["T_NO_DATE"])
        return "%s %02d:%02d:%s" % (date, minutes // 60, minutes % 60, ss)

    def zone(self):
        s = cstr(OFF["T_UTC"])
        if self.tz:
            z, dst = self.tz
            s += "%s%02d:%02d" % ("-" if z < 0 else "+", abs(z) // 60, abs(z) % 60)
            if dst:
                s += cstr(OFF["T_DST"])
        return s

    def draw_position(self):
        s = self.local_time() if self.utc else cstr(OFF["T_NO_TIME"])
        self.lcd.print_normal(s, 0, 127, 0)
        ok = self.fix and self.pos
        dash = cstr(OFF["T_DASH"])

        def coord(v, deg, pos, neg):
            a = abs(v)
            return "%0*d.%05d%s" % (deg, a // 100000, a % 100000, neg if v < 0 else pos)
        self.value_row("T_LAT", coord(self.pos[0], 2, "N", "S") if ok else dash, 2)
        self.value_row("T_LON", coord(self.pos[1], 3, "E", "W") if ok else dash, 3)
        self.value_row("T_ALT", "%d%s" % (self.pos[2], cstr(OFF["T_M"])) if ok else dash, 4)
        z = self.zone()
        self.label(z, 2, 6)
        seen, used = self.count(SYS_ANY)
        t = "%d/%d%s" % (used, seen, cstr(OFF["T_SAT"]))
        assert 2 + len(z) * 4 < 126 - len(t) * 4, "zone and satellite tags overlap"
        self.label(t, 126 - len(t) * 4, 6)

    def next_page(self):
        if self.page == PAGE_POS:
            self.page = PAGE_SKY
            return
        for sys_ in range(self.page - PAGE_SKY, C["SYS_COUNT"]):
            if self.count(sys_)[0]:
                self.page = PAGE_SYS + sys_
                return
        self.page = PAGE_POS

    def move(self, d):
        n = len(self.sat)
        i = self.selected()
        if self.page == PAGE_POS:
            return
        if i < 0:
            i = -1 if d > 0 else n
        for _ in range(n):
            i += d
            i = n - 1 if i < 0 else 0 if i >= n else i
            if self.page == PAGE_SKY or self.sat[i]["sys"] == self.page - PAGE_SYS:
                self.sel = (self.sat[i]["sys"], self.sat[i]["prn"])
                return


# ---- sample NMEA ----
def nmea(body):
    return "$%s*%02X" % (body, reduce(lambda a, c: a ^ ord(c), body, 0))


SKY = [  # (system talker, prn, el, az, snr, used)
    ("GP", 2, 55, 312, 42, True), ("GP", 5, 22, 48, 35, True),
    ("GP", 7, 12, 260, 28, False), ("GP", 13, 68, 175, 45, True),
    ("GP", 15, 41, 95, 40, True), ("GP", 18, 30, 210, 37, True),
    ("GP", 20, 8, 140, 0, False), ("GP", 24, 75, 15, 46, True),
    ("GP", 29, 18, 330, 31, True),
    ("BD", 6, 12, 118, 26, False), ("BD", 11, 34, 70, 38, True),
    ("BD", 12, 47, 290, 39, True), ("BD", 23, 60, 200, 41, True),
    ("BD", 25, 50, 35, 36, True), ("BD", 34, 25, 240, 30, False),
    ("BD", 37, 38, 160, 33, True), ("BD", 43, 5, 355, 0, False),
]


def gsv(talker, sats, signal_id=None):
    out, total = [], (len(sats) + 3) // 4
    for m in range(total):
        part = sats[m * 4:(m + 1) * 4]
        body = "%sGSV,%d,%d,%02d" % (talker, total, m + 1, len(sats))
        for _, prn, el, az, snr, _ in part:
            body += ",%02d,%s,%s,%s" % (prn, "" if el is None else "%02d" % el,
                                        "" if az is None else "%03d" % az,
                                        "%02d" % snr if snr else "")
        if signal_id is not None:
            body += ",%d" % signal_id
        out.append(nmea(body))
    return out


def gsa(talker, prns, fix=3, sysid=None):
    fields = ["%02d" % p for p in prns] + [""] * (12 - len(prns))
    body = "%sGSA,A,%d,%s,1.6,0.9,1.3" % (talker, fix, ",".join(fields))
    if sysid is not None:
        body += ",%d" % sysid
    return nmea(body)


def epoch_casic(sky, fix=True):
    gp = [s for s in sky if s[0] == "GP"]
    bd = [s for s in sky if s[0] == "BD"]
    used_gp = [s[1] for s in gp if s[5]] if fix else []
    used_bd = [s[1] for s in bd if s[5]] if fix else []
    return ([nmea("GNGGA,143207.000,4851.2345,N,00221.5678,E,%d,%02d,0.9,52.8,M,47.3,M,,"
                  % (1 if fix else 0, len(used_gp) + len(used_bd)) if fix else
                  "GNGGA,143207.000,,,,,0,00,25.5,,,,,,")]
            + [gsa("GP", used_gp, 3 if fix else 1), gsa("BD", used_bd, 3 if fix else 1)]
            + gsv("GP", gp) + gsv("BD", bd)
            + [nmea("GNRMC,143207.000,%s,4851.2345,N,00221.5678,E,0.00,0.00,101226,,,A"
                    % ("A" if fix else "V"))])


def epoch_nmea41(sky):
    gp = [s for s in sky if s[0] == "GP"]
    bd = [s for s in sky if s[0] == "BD"]
    return ([nmea("GNGGA,143207.000,4851.2345,N,00221.5678,E,1,12,0.9,52.8,M,47.3,M,,")]
            + [gsa("GN", [s[1] for s in gp if s[5]], 3, 1),
               gsa("GN", [s[1] for s in bd if s[5]], 3, 4)]
            + gsv("GP", gp, 1) + gsv("GB", bd, 1)
            + [nmea("GNRMC,143207.000,A,4851.2345,N,00221.5678,E,0.00,0.00,101226,,,A,V")])


def png(lcds, path, sx=5, sy=6, cols=2, gap=24):
    """af_lcd.png with the glass aspect: each LCD pixel sx wide, sy tall."""
    import struct
    import zlib
    bg, fg, grid, frame = (214, 216, 230), (38, 38, 70), (200, 202, 218), (60, 60, 60)
    rows = (len(lcds) + cols - 1) // cols
    cw, ch = 128 * sx, 64 * sy
    tw, th = cols * cw + (cols + 1) * gap, rows * ch + (rows + 1) * gap
    img = [[frame] * tw for _ in range(th)]
    for n, lcd in enumerate(lcds):
        px = lcd.rows()
        ox, oy = gap + (n % cols) * (cw + gap), gap + (n // cols) * (ch + gap)
        for y in range(ch):
            for x in range(cw):
                g = x % sx == sx - 1 or y % sy == sy - 1
                img[oy + y][ox + x] = fg if px[y // sy][x // sx] else (grid if g else bg)
    raw = b"".join(b"\0" + bytes(c for p in row for c in p) for row in img)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", tw, th, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def check(cond, msg):
    if not cond:
        sys.exit("FAIL: " + msg)
    print("ok   " + msg)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "gpsinfo_model.png"
    screens = []

    a = App()
    a.feed(epoch_casic(SKY))
    check(len(a.sat) == 17, "17 satellites from CASIC GPGSV + BDGSV")
    check(sum(a.is_used(s) for s in a.sat) == 12, "12 satellites in the fix from GPGSA + BDGSA")
    check(a.fix == 3 and a.hdop == "0.9" and a.utc == "14:32:07",
          "3D fix, HDOP 0.9, UTC 14:32:07")
    a.feed(epoch_casic(SKY))
    check(len(a.sat) == 17 and len(a.used) == 12, "a second epoch replaces, no duplicates")
    check(a.pos == (4885390, 235946, 52) and a.date == (10, 12, 26),
          "GGA 4851.2345N 00221.5678E 52.8 M, RMC 101226")
    a.tz = (60, 1)                          # GpsTZ UTC+01:00, GpsDST on
    pos_a = a.draw()
    check(a.local_time() == "10/12/26 16:32:07" and a.zone() == "UTC+01:00 DST",
          "position page: local time UTC+1 with DST")
    screens.append(pos_a)
    a.page = PAGE_SKY
    sky_a = a.draw()
    screens.append(sky_a)

    b = App()
    b.feed(epoch_nmea41(SKY))
    check(len(b.sat) == 17 and sum(b.is_used(s) for s in b.sat) == 12,
          "NMEA 4.1 (GBGSV, GNGSA + system ID, GSV signal ID) gives the same sky")
    b.page = PAGE_SKY
    check(b.draw().rows() == sky_a.rows(), "NMEA 4.1 screen identical to the CASIC one")

    tz = App(tz=(-210, 0))                    # UTC-03:30, across midnight and a year
    tz.feed([nmea("GNGGA,013000.000,3348.1234,S,15112.5000,W,1,08,1.1,-12.4,M,47.3,M,,"),
             nmea("GNRMC,013000.000,A,3348.1234,S,15112.5000,W,0.00,0.00,010127,,,A")])
    check(tz.local_time() == "31/12/26 22:00:00", "UTC-03:30 goes back to 31/12/26")
    check(tz.pos == (-3380205, -15120833, -12), "south, west and below sea level")
    screens.append(tz.draw())
    leap = App(tz=(840, 0))
    leap.feed([nmea("GNRMC,120000.000,A,,,,,0.00,0.00,280228,,,A")])
    check(leap.local_time() == "29/02/28 02:00:00", "UTC+14:00 lands on 29/02 of a leap year")
    leap.tz = None
    check(leap.local_time() == "28/02/28 12:00:00" and leap.zone() == "UTC",
          "no GpsTZ from the firmware: UTC")
    screens.append(App().draw())              # no sentence yet: dashes

    # The loop redraws when dirty, between sentences (each takes ~70 ms at
    # 9600 baud): every redraw of a steady second must show the whole sky.
    shown = []
    for line in epoch_casic(SKY):
        a.dirty = False
        a.feed([line])
        if a.dirty:
            shown.append((a.count(SYS_GPS), a.count(SYS_BDS)))
    check(shown == [((9, 7), (8, 5))], "one redraw per second, never between the two GSA")

    bad = App()
    lines = epoch_casic(SKY)
    lines[3] = lines[3][:-2] + "00"           # corrupt the first GPGSV checksum
    bad.feed(lines)
    check(len(bad.sat) == 13, "a sentence with a bad checksum is dropped")

    fallback = App()
    fallback.feed([
        nmea("GNGGA,143207.000,4851.2345,N,00221.5678,E,1,08,1.1,52.8,M,47.3,M,,"),
        nmea("GNRMC,143207.000,A,4851.2345,N,00221.5678,E,0.00,0.00,101226,,,A"),
    ])
    check(fallback.fix == 4,
          "GGA/RMC confirm a generic fix when GSA is missing")
    screens.append(fallback.draw())

    lost = App()
    lost.feed(epoch_casic(SKY))
    lost.feed([nmea("GNGGA,143208.000,,,,,0,00,25.5,,,,,,")])
    check(not lost.fix and not lost.used and not lost.hdop and not lost.pos,
          "GGA quality 0 clears a previous fix and its used satellites")

    lost_rmc = App()
    lost_rmc.feed(epoch_casic(SKY))
    lost_rmc.feed([nmea("GNRMC,143208.000,V,,,,,,,101226,,,N")])
    check(not lost_rmc.fix and not lost_rmc.used,
          "RMC V clears a previous fix and its used satellites")

    a.page = PAGE_POS
    a.move(+1)
    check(a.sel is None, "nothing to select on the position page")
    a.page = PAGE_SKY
    for _ in range(4):
        a.move(+1)
    check(a.sel == (SYS_GPS, 13), "4 x next (nav_dir +1) selects G13")
    screens.append(a.draw())

    pages = []
    a.page = PAGE_POS
    for _ in range(4):
        a.next_page()
        pages.append(a.page)
    check(pages == [PAGE_SKY, PAGE_SYS + SYS_GPS, PAGE_SYS + SYS_BDS, PAGE_POS],
          "MENU: position -> dial -> GPS -> BDS -> position")
    a.page = PAGE_SYS + SYS_GPS
    screens.append(a.draw())                 # GPS page, G13 selected
    a.page = PAGE_SYS + SYS_BDS
    a.move(+1)
    check(a.sel == (SYS_BDS, 6), "on the BDS page UP moves among BeiDou only")
    a.sel = None
    screens.append(a.draw())

    a.page = PAGE_SKY
    a.sel = (SYS_BDS, 43)
    screens.append(a.draw())                 # a satellite in view, not tracked

    c = App()
    cold = [("GP", 2, 55, 312, 28, False), ("GP", 13, 68, 175, 31, False),
            ("GP", 24, None, None, 22, False), ("BD", 23, 60, 200, 19, False),
            ("BD", 11, None, None, 0, False)]
    c.feed(epoch_casic(cold, fix=False))
    c.wait_s = 42
    c.page = PAGE_SKY
    check(not c.fix and len(c.sat) == 5,
          "cold start: no fix, 5 satellites heard")
    check(sum(s["el"] == EL_NONE for s in c.sat) == 2, "2 satellites without a position")
    screens.append(c.draw())
    c.sel = (SYS_GPS, 24)
    screens.append(c.draw())                 # selected, no position yet

    screens.append(App(avail=False).draw())

    many = App()
    big = [("GP", p, 10 + p, (p * 37) % 360, 20 + p % 25, p % 3 != 0) for p in range(1, 11)] + \
          [("BD", p, 10 + p, (p * 53) % 360, 18 + p % 27, p % 4 != 0) for p in range(1, 17)]
    many.feed(epoch_casic(big))
    check(len(many.sat) == SAT_MAX, "26 in view: the table stops at 24")
    many.page = PAGE_SYS + SYS_BDS
    many.sel = (SYS_BDS, 14)
    screens.append(many.draw())              # 14 BeiDou bars, the narrowest kept

    png(screens, out, sx=9, sy=11)           # the glass: GeoNav's 27:22 is round
    print(out)


if __name__ == "__main__":
    main()
