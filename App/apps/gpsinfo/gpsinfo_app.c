/* Copyright 2026 — Apache-2.0
 * GPS Info: what the UV-K10 Pro GNSS receiver knows. A position page (local
 * date and time, latitude, longitude, altitude), the satellites on a sky
 * dial (azimuth around, elevation inward, north up) and as signal bars, one
 * page per system, from the NMEA GSV, GSA, GGA and RMC sentences the resident
 * driver passes through radio_ctl(APP_RADIO_GNSS_LINE). The GPS INFO side-key
 * action opens it (shortcut gpsinfo).
 *
 * Paged app (API level 5): this root keeps the loop, the parser and the
 * state; each page draws from its leaf (gpsinfo_app.h).
 */
#include "gpsinfo_app.h"

#define LOOP_MS       20u
#define DRAW_MS     1100u      /* redraw at least this often without RMC    */
#define SILENT_MS   3000u      /* no valid sentence for this long: NO DATA  */
#define BATTERY_MS  5000u
#define T3(a, b, c) ((uint32_t)(a) << 16 | (uint32_t)(b) << 8 | (uint32_t)(c))

const app_api_t *A;
state_t *g;

uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) { return A->uidivmod(n, d); }
uint64_t __aeabi_uidiv(uint32_t n, uint32_t d) __attribute__((alias("__aeabi_uidivmod")));
uint64_t __aeabi_idivmod(int32_t n, int32_t d) { return A->idivmod(n, d); }
uint64_t __aeabi_idiv(int32_t n, int32_t d) __attribute__((alias("__aeabi_idivmod")));

/* GCC may turn the state clear and the satellite copies into calls. */
void *memset(void *d, int c, size_t n)
{
    uint8_t *p = d;
    while (n--) *p++ = (uint8_t)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *p = d;
    const uint8_t *q = s;
    while (n--) *p++ = *q++;
    return d;
}

uint8_t slen(const char *s)
{
    uint8_t n = 0u;
    while (s[n]) n++;
    return n;
}

char *put(char *o, const char *s)
{
    while (*s) *o++ = *s++;
    return o;
}

static bool digit(char c)
{
    return (uint8_t)(c - '0') <= 9u;
}

/* ---- NMEA ---- */

/* Start of field n of the sentence (0 = "GPGSV"); an empty field points at
 * its ',' or '*'; NULL past the last field. */
static const char *field(uint8_t n)
{
    const char *p = g->line;
    while (n) {
        const char c = *p++;
        if (c == '\0' || c == '*') return NULL;
        if (c == ',') n--;
    }
    return p;
}

/* Field n as a whole number (decimals dropped), or NONE. */
static int32_t value(uint8_t n)
{
    const char *p = field(n);
    if (p == NULL || !digit(*p)) return NONE;
    int32_t v = 0;
    while (digit(*p)) v = v * 10 + (*p++ - '0');
    return v;
}

/* Two digits at p ("05" -> 5), 0xFF when they are not digits. */
static uint8_t num2(const char *p)
{
    if (p == NULL || !digit(p[0]) || !digit(p[1])) return 0xFFu;
    return (uint8_t)((p[0] - '0') * 10 + (p[1] - '0'));
}

/* ATGM336H-5N31 talkers: GP, GB / BD, GQ; GN gives SYS_ANY. */
static uint8_t talker(void)
{
    const char a = g->line[0], b = g->line[1];
    if (a == 'B' && b == 'D') return SYS_BDS;
    if (a != 'G') return SYS_ANY;
    if (b == 'P') return SYS_GPS;
    if (b == 'B') return SYS_BDS;
    if (b == 'Q') return SYS_QZS;
    return SYS_ANY;
}

static int8_t find(uint8_t sys, uint8_t prn)
{
    for (uint8_t i = 0u; i < g->nsat; i++)
        if (g->sat[i].sys == sys && g->sat[i].prn == prn) return (int8_t)i;
    return -1;
}

/* GGA and RMC confirm that a solution exists; GSA additionally says whether
 * it is 2D or 3D.  Keep the two facts separate so a valid RMC still produces
 * FIX when GSA is missing, and discard every satellite and the position of a
 * lost/stale fix. */
static void set_fix(uint8_t fix)
{
    const uint32_t now = A->ticks_ms();
    if (fix) {
        g->fix_ms = now;
        if (fix <= 3u || !g->fix)
            g->fix = fix;
    } else {
        if (g->fix) g->search_ms = now;
        g->fix = 0u;
        g->nused = 0u;
        g->hdop[0] = '\0';
        g->pos_ok = false;
    }
    /* No redraw here: GGA and GSA come mid-second, and a screen drawn
     * between the GPS and the BeiDou GSA would show BeiDou out of the fix. */
}

/* GSV: up to four satellites (PRN, elevation, azimuth, SNR) per sentence.
 * The first sentence of a system's group starts its list again, so a
 * satellite that set disappears within a second. */
static void parse_gsv(uint8_t sys)
{
    if (sys == SYS_ANY) return;
    if (value(2u) == 1) {
        uint8_t n = 0u;
        for (uint8_t i = 0u; i < g->nsat; i++)
            if (g->sat[i].sys != sys) g->sat[n++] = g->sat[i];
        g->nsat = n;
    }
    /* A group needs its SNR field (empty or not): NMEA 4.1 ends GSV with a
     * lone signal ID, which must not read as a satellite. */
    for (uint8_t f = 4u; f <= 16u && field((uint8_t)(f + 3u)); f += 4u) {
        const int32_t prn = value(f);
        if (prn <= 0 || prn > 255) continue;
        int8_t i = find(sys, (uint8_t)prn);
        if (i < 0) {
            if (g->nsat >= SAT_MAX) return;
            i = (int8_t)g->nsat++;
        }
        sat_t *s = &g->sat[i];
        const int32_t el = value((uint8_t)(f + 1u)), az = value((uint8_t)(f + 2u));
        const int32_t snr = value((uint8_t)(f + 3u));
        s->sys = sys;
        s->prn = (uint8_t)prn;
        s->el  = (el < 0 || el > 90 || az < 0 || az > 359) ? EL_NONE : (uint8_t)el;
        s->az  = (uint16_t)az;
        s->snr = snr <= 0 ? 0u : snr > 99 ? 99u : (uint8_t)snr;
    }
}

/* GSA: fix type and up to twelve PRNs of the fix, one sentence per system.
 * The first GSA after another sentence starts the list of this second. */
static void parse_gsa(uint8_t sys)
{
    if (!g->prev_gsa) g->nused = 0u;
    if (sys == SYS_ANY) {
        const int32_t id = value(18u);              /* NMEA 4.1 system ID */
        if (id >= 1 && id <= (int32_t)SYS_COUNT) sys = (uint8_t)(id - 1);
    }
    const int32_t fix = value(2u);
    if (fix == 1) set_fix(0u);
    else if (fix == 2 || fix == 3) set_fix((uint8_t)fix);
    for (uint8_t f = 3u; f <= 14u; f++) {
        const int32_t prn = value(f);
        if (prn > 0 && prn <= 255 && g->nused < USED_MAX) {
            g->used_sys[g->nused] = sys;
            g->used_prn[g->nused++] = (uint8_t)prn;
        }
    }
}

/* GGA latitude or longitude, "ddmm.mmmmm" / "dddmm.mmmmm" with its hemisphere
 * in the next field, in 1e-5 degree; NONE when the field is empty. */
static int32_t coordinate(uint8_t n)
{
    const int32_t ip = value(n);                     /* degrees x 100 + minutes */
    const char *p = field(n);
    const char *h = field((uint8_t)(n + 1u));
    if (ip < 0 || h == NULL) return NONE;
    while (digit(*p)) p++;
    uint32_t frac = 0u;                              /* minutes' decimals, 5 digits */
    if (*p == '.') p++;
    for (uint8_t i = 0u; i < 5u; i++) {
        frac *= 10u;
        if (digit(*p)) frac += (uint32_t)(*p++ - '0');
    }
    const uint32_t min_e5 = (uint32_t)(ip % 100) * 100000u + frac;
    const int32_t v = (int32_t)((uint32_t)(ip / 100) * 100000u + min_e5 / 60u);
    return (*h == 'S' || *h == 'W') ? -v : v;
}

/* GGA altitude above mean sea level, whole metres ("-12.3" -> -12), or NONE. */
static int32_t altitude(void)
{
    const char *p = field(9u);
    if (p == NULL) return NONE;
    const bool below = *p == '-';
    if (below) p++;
    if (!digit(*p)) return NONE;
    int32_t v = 0;
    while (digit(*p)) v = v * 10 + (*p++ - '0');
    return below ? -v : v;
}

/* GGA: fix quality, HDOP kept as the module writes it ("0.9", "12.3"), and
 * with a fix the position and the altitude. */
static void parse_gga(void)
{
    const int32_t quality = value(6u);       /* 0 invalid, positive = solution */
    const char *p = field(8u);
    uint8_t i = 0u;
    while (p && i < 4u && (digit(*p) || *p == '.')) g->hdop[i++] = *p++;
    g->hdop[i] = '\0';
    if (quality == 0) {
        set_fix(0u);
    } else if (quality > 0) {
        set_fix(4u);
        g->lat = coordinate(2u);
        g->lon = coordinate(4u);
        const int32_t metres = altitude();
        g->alt = (int16_t)metres;
        g->pos_ok = g->lat != NONE && g->lon != NONE && metres != NONE;
    }
}

/* RMC closes each second of the module's output: UTC time ("hhmmss.sss",
 * kept as "hh:mm:ss"), status and date ("ddmmyy"). */
static void parse_rmc(void)
{
    const char *p = field(1u);
    char *o = g->utc;
    for (uint8_t i = 0u; p && i < 6u && digit(p[i]); i++) {
        if (i == 2u || i == 4u) *o++ = ':';
        *o++ = p[i];
    }
    *o = '\0';
    if (o != g->utc + 8) g->utc[0] = '\0';
    p = field(9u);
    g->date[0] = 0u;
    if (num2(p) != 0xFFu && num2(p + 2) != 0xFFu && num2(p + 4) != 0xFFu) {
        g->date[0] = num2(p);
        g->date[1] = num2(p + 2);
        g->date[2] = num2(p + 4);
    }
    p = field(2u);
    if (p && *p == 'A') set_fix(4u);
    else if (p && *p == 'V') set_fix(0u);
    g->dirty = true;                     /* the second is complete: redraw */
}

static void parse(void)
{
    const uint8_t sys = talker();
    const uint32_t type = T3(g->line[2], g->line[3], g->line[4]);
    if (type == T3('G', 'S', 'V')) parse_gsv(sys);
    else if (type == T3('G', 'S', 'A')) parse_gsa(sys);
    else if (type == T3('G', 'G', 'A')) parse_gga();
    else if (type == T3('R', 'M', 'C')) parse_rmc();
    g->prev_gsa = type == T3('G', 'S', 'A');
}

bool is_used(const sat_t *s)
{
    for (uint8_t i = 0u; i < g->nused; i++)
        if (g->used_prn[i] == s->prn &&
            (g->used_sys[i] == s->sys || g->used_sys[i] == SYS_ANY))
            return true;
    return false;
}

/* Satellites in view of a system (SYS_ANY: all), and how many are in the fix. */
uint8_t count(uint8_t sys, uint8_t *used)
{
    uint8_t seen = 0u, fixed = 0u;
    for (uint8_t i = 0u; i < g->nsat; i++) {
        const sat_t *s = &g->sat[i];
        if (sys == SYS_ANY || s->sys == sys) {
            seen++;
            fixed += is_used(s);
        }
    }
    *used = fixed;
    return seen;
}

/* ---- drawing helpers, shared with the leaves ---- */

void plot(int16_t x, int16_t y, bool black)
{
    if ((uint16_t)x >= 128u || (uint16_t)y >= 56u)
        return;
    uint8_t *b = &A->fb[y >> 3][x];
    const uint8_t mask = (uint8_t)(1u << (y & 7));
    *b = black ? (uint8_t)(*b | mask) : (uint8_t)(*b & ~mask);
}

void tiny(const char *s, int16_t x, uint8_t y)
{
    A->print_tiny(s, (uint8_t)x, y, false, true);
}

/* A dotted horizontal line from x0 to the right edge. */
void dots(int16_t x0, uint8_t step, int16_t y)
{
    for (int16_t x = x0; x < 128; x += step) plot(x, y, true);
}

char *fraction(char *o, uint32_t a, uint32_t b)
{
    o = A->append_u32(o, a);
    *o++ = '/';
    o = A->append_u32(o, b);
    *o = '\0';
    return o;
}

/* Two digits at least ("05"), for the PRNs. */
void two_digits(char *o, uint8_t v)
{
    if (v < 10u) *o++ = '0';
    *A->append_u32(o, v) = '\0';
}

/* Status line: the title tag, then the fix (position and dial) or the system
 * with its satellites in the fix / in view (bars), then the battery. */
static void status(void)
{
    char s[12];
    const char *t = s;
    uint8_t used;
    if (g->page >= PAGE_SYS) {
        const uint8_t sys = (uint8_t)(g->page - PAGE_SYS);
        const uint8_t seen = count(sys, &used);
        char *o = put(s, UI(T_SYS) + sys * T_SYS_STRIDE);
        *o++ = ' ';
        fraction(o, used, seen);
    } else {
        const uint32_t now = A->ticks_ms();
        t = UI(T_TAG);                               /* NO DATA */
        if (g->heard_ms && now - g->heard_ms < SILENT_MS) {
            if (!g->fix)
                t += T_TAG_STRIDE;                   /* NO FIX */
            else if (g->fix <= 3u)
                t += g->fix * T_TAG_STRIDE;          /* 2D / 3D FIX */
            else
                t = UI(T_FIX);                       /* valid, dimension unknown */
        }
    }
    A->status_clear();
    A->print_inverse(UI(T_TITLE), 2u, 0u, true, true,
                     (uint8_t)(2u + T_TITLE_CHARS * 4u));
    if (g->avail)
        A->print_tiny(t, (uint8_t)(STATUS_MID - slen(t) * 4u), 1u, true, true);
    A->draw_battery();
}

static void no_gnss(void)
{
    A->print_bold(UI(T_NO_GNSS), 0u, 127u, 2u);
    A->print_normal(UI(T_SET_ON), 0u, 127u, 4u);
    tiny(UI(T_K10_ONLY), K10_ONLY_X, 50u);
}

static int8_t selected(void)
{
    return g->sel_prn ? find(g->sel_sys, g->sel_prn) : -1;
}

/* The page, from its leaf; a leaf that does not load leaves its part blank.
 * The sky page is the dial, then the column of the overview or the details. */
static void draw(void)
{
    const int8_t sel = selected();
    status();
    A->display_clear();
    if (!g->avail)
        no_gnss();
    else if (g->page >= PAGE_SYS) {
        if (A->leaf_load(GPSINFO_LEAF_BARS))
            draw_bars((uint8_t)(g->page - PAGE_SYS), sel);
    } else if (g->page == PAGE_SKY) {
        if (A->leaf_load(GPSINFO_LEAF_DIAL))
            draw_dial(sel);
        if (sel < 0) {
            if (A->leaf_load(GPSINFO_LEAF_OVERVIEW))
                draw_overview();
        } else if (A->leaf_load(GPSINFO_LEAF_DETAILS)) {
            draw_details(&g->sat[sel]);
        }
    } else if (A->leaf_load(GPSINFO_LEAF_POS)) {
        draw_position();
    }
    A->blit_status();
    A->blit_full();
    g->drawn_ms = A->ticks_ms();
    g->dirty = false;
}

/* MENU / *: the position, the dial, then the page of each system in view,
 * then the position again. */
static void next_page(void)
{
    uint8_t used;
    if (g->page == PAGE_POS) {
        g->page = PAGE_SKY;
        return;
    }
    for (uint8_t sys = (uint8_t)(g->page - PAGE_SKY); sys < SYS_COUNT; sys++)
        if (count(sys, &used)) {
            g->page = (uint8_t)(PAGE_SYS + sys);
            return;
        }
    g->page = PAGE_POS;
}

/* UP / DOWN: the next or previous satellite, wrapping; on a system page,
 * among that system's satellites only. Nothing to select on the position. */
static void move(int8_t d)
{
    const int8_t n = (int8_t)g->nsat;
    int8_t i = selected();
    if (g->page == PAGE_POS) return;
    if (i < 0) i = d > 0 ? (int8_t)-1 : n;
    for (int8_t k = 0; k < n; k++) {
        i = (int8_t)(i + d);
        if (i < 0) i = (int8_t)(n - 1);
        else if (i >= n) i = 0;
        if (g->page == PAGE_SKY || g->sat[i].sys == g->page - PAGE_SYS) {
            g->sel_sys = g->sat[i].sys;
            g->sel_prn = g->sat[i].prn;
            return;
        }
    }
}

__attribute__((section(".text.entry"), used))
void app_main(const app_api_t *api)
{
    state_t state;
    app_gnss_tz_t tz;
    A = api;
    g = &state;
    memset(g, 0, sizeof(*g));
    A->asset_read(T_TITLE, g->ui, UI_SIZE);
    A->asset_read(TAB, g->tab, TAB_LEN);
    /* The GpsTZ and GpsDST menus; UTC from a firmware without them. */
    if (A->radio_ctl(APP_RADIO_GNSS_TZ, 0u, &tz) == 0) {
        g->tz_ok = true;
        g->zone_min = tz.zone_min;
        g->dst = tz.dst;
    }
    A->backlight_on();
    A->battery_sample();
    g->search_ms = A->ticks_ms();
    g->dirty = true;                    /* first screen after the first drain */

    uint8_t previous = APP_KEY_INVALID;
    uint32_t battery_at = g->search_ms;
    for (;;) {
        const uint8_t key = A->get_key();
        if (key != previous) {
            if (key == APP_KEY_EXIT) {
                /* EXIT drops the selection, then goes back to the position,
                 * then leaves the app. */
                if (selected() >= 0) g->sel_prn = 0u;
                else if (g->page != PAGE_POS) g->page = PAGE_POS;
                else break;
                g->dirty = true;
            } else if (key == APP_KEY_MENU || key == APP_KEY_STAR) {
                next_page();
                g->dirty = true;
            } else {
                const int8_t d = A->nav_dir(key);
                if (d) {
                    move(d);
                    g->dirty = true;
                }
            }
        }
        previous = key;

        /* Drain the receiver: the driver ring holds about half a second and
         * hands over checksum-valid sentences only. The first request also
         * switches the module to GSA + GSV; a negative answer means no GNSS
         * (GPS OFF, no module, or a firmware without the service). */
        int32_t n;
        while ((n = A->radio_ctl(APP_RADIO_GNSS_LINE, APP_RADIO_GNSS_SKY, g->line)) > 0) {
            parse();
            /* Never 0 once an app runs; no "| 1": ticks_ms() steps by 10 ms,
             * so that would date the sentence after the redraw that follows. */
            g->heard_ms = A->ticks_ms();
        }
        g->avail = n >= 0;

        const uint32_t now = A->ticks_ms();
        if (g->fix && now - g->fix_ms >= SILENT_MS) {
            set_fix(0u);
            g->dirty = true;
        }
        if (g->dirty || now - g->drawn_ms >= DRAW_MS)
            draw();
        if (now - battery_at >= BATTERY_MS) {
            battery_at = now;
            A->battery_sample();
        }
        A->backlight_update();
        A->delay_ms(LOOP_MS);
    }
    /* The loader puts the module back to GGA + RMC after every app. */
}
