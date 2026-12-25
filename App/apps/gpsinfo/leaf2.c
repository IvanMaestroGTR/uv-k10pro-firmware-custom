/* Copyright 2026 — Apache-2.0
 * GPS Info leaf 2: the position page. The local date and time on top, the
 * latitude, longitude and altitude of the last GGA fix, then the time zone
 * of the GPS menu and the satellites in the fix / in view. Normal font = 7
 * pixels a character, the tags in the tiny font, as the former resident
 * GPS INFO screen.
 */
#include "gpsinfo_app.h"

#define VALUE_RIGHT 128u

/* Inverse tiny tag on a frame page. */
static void label(const char *s, uint8_t x, uint8_t page)
{
    A->print_inverse(s, x, page, false, true, (uint8_t)(x + slen(s) * 4u));
}

/* v as exactly n digits, leading zeros kept. */
static char *digits(char *o, uint32_t v, uint8_t n)
{
    for (uint8_t i = n; i-- > 0u; ) {
        o[i] = (char)('0' + v % 10u);
        v /= 10u;
    }
    return o + n;
}

/* "48.85837N", "002.29448E": degrees in deg_digits, five decimals. */
static void coordinate(char *o, int32_t v, uint8_t deg_digits, char pos, char neg)
{
    const uint32_t a = (uint32_t)(v < 0 ? -v : v);
    o = digits(o, a / 100000u, deg_digits);
    *o++ = '.';
    o = digits(o, a % 100000u, 5u);
    *o++ = v < 0 ? neg : pos;
    *o = '\0';
}

/* Value of one row, right-aligned on its frame page, after its tag. */
static void value_row(uint16_t text, const char *v, uint8_t page)
{
    label(UI(text), 2u, page);
    A->print_normal(v, (uint8_t)(VALUE_RIGHT - slen(v) * 7u), 0u, page);
}

static uint8_t month_days(uint8_t m, uint8_t yy)
{
    if (m == 2u)
        return (uint8_t)(28u + ((yy & 3u) == 0u));          /* 2000..2099 */
    return (uint8_t)(30u + ((m + (m > 7u)) & 1u));
}

/* "15/12/26 14:32:05": the RMC UTC time and date moved to the GPS menu's
 * time zone (+1 h with GpsDST). The offset stays within -12 h .. +15 h, so
 * the date moves by one day at most. Without a date, the time alone. */
static void local_time(char *o)
{
    const char *u = g->utc;                        /* "hh:mm:ss" */
    const uint8_t hh = (uint8_t)((u[0] - '0') * 10 + (u[1] - '0'));
    const uint8_t mm = (uint8_t)((u[3] - '0') * 10 + (u[4] - '0'));
    int16_t minutes = (int16_t)(hh * 60 + mm);
    uint8_t d = g->date[0], m = g->date[1], y = g->date[2];
    if (g->tz_ok)
        minutes = (int16_t)(minutes + g->zone_min + (g->dst ? 60 : 0));
    if (minutes < 0) {
        minutes = (int16_t)(minutes + 1440);
        if (d && --d == 0u) {
            if (--m == 0u) { m = 12u; y = (uint8_t)(y ? y - 1u : 99u); }
            d = month_days(m, y);
        }
    } else if (minutes >= 1440) {
        minutes = (int16_t)(minutes - 1440);
        if (d && ++d > month_days(m, y)) {
            d = 1u;
            if (++m > 12u) { m = 1u; y = (uint8_t)(y < 99u ? y + 1u : 0u); }
        }
    }
    if (d) {
        o = digits(o, d, 2u);
        *o++ = '/';
        o = digits(o, m, 2u);
        *o++ = '/';
        o = digits(o, y, 2u);
    } else {
        o = put(o, UI(T_NO_DATE));
    }
    *o++ = ' ';
    o = digits(o, (uint32_t)minutes / 60u, 2u);
    *o++ = ':';
    o = digits(o, (uint32_t)minutes % 60u, 2u);
    *o++ = ':';
    *o++ = u[6];
    *o++ = u[7];
    *o = '\0';
}

/* "UTC+05:45 DST", or "UTC" when the firmware does not give the zone. */
static void zone(char *o)
{
    o = put(o, UI(T_UTC));
    if (g->tz_ok) {
        const int16_t z = g->zone_min;
        const uint16_t a = (uint16_t)(z < 0 ? -z : z);
        *o++ = z < 0 ? '-' : '+';
        o = digits(o, a / 60u, 2u);
        *o++ = ':';
        o = digits(o, a % 60u, 2u);
        if (g->dst)
            o = put(o, UI(T_DST));
    }
    *o = '\0';
}

void draw_position(void)
{
    char s[20];

    if (g->utc[0])
        local_time(s);
    else
        put(s, UI(T_NO_TIME))[0] = '\0';
    A->print_normal(s, 0u, 127u, 0u);

    const bool ok = g->fix && g->pos_ok;
    if (ok) coordinate(s, g->lat, 2u, 'N', 'S');
    value_row(T_LAT, ok ? s : UI(T_DASH), 2u);
    if (ok) coordinate(s, g->lon, 3u, 'E', 'W');
    value_row(T_LON, ok ? s : UI(T_DASH), 3u);
    if (ok) put(A->append_i32(s, g->alt), UI(T_M))[0] = '\0';
    value_row(T_ALT, ok ? s : UI(T_DASH), 4u);

    zone(s);
    label(s, 2u, 6u);
    uint8_t used;
    const uint8_t seen = count(SYS_ANY, &used);
    put(fraction(s, used, seen), UI(T_SAT))[0] = '\0';
    label(s, (uint8_t)(126u - slen(s) * 4u), 6u);
}
