/* Copyright 2026 — Apache-2.0
 * GPS Info leaf 3: the right column of the sky page without a selection.
 */
#include "gpsinfo_sky.h"

/* Right column without a selection: the satellites in the fix in big digits
 * over those in view, HDOP (or the time spent searching), then each system
 * and UTC. */
void draw_overview(void)
{
    char big[6], s[12];
    const char *v = s;
    uint8_t used;
    const uint8_t seen = count(SYS_ANY, &used);
    *A->append_u32(big, used) = '\0';
    s[0] = '/';
    *A->append_u32(s + 1, seen) = '\0';
    headline(big, s);

    if (g->fix) {
        tag(T_HDOP);
        v = g->hdop[0] ? g->hdop : UI(T_DASH);
    } else {
        tag(T_WAIT);
        const uint32_t sec = (A->ticks_ms() - g->search_ms) / 1000u;
        char *o = A->append_u32(s, sec / 60u);
        *o++ = ':';
        *o++ = (char)('0' + sec % 60u / 10u);
        *o++ = (char)('0' + sec % 10u);
        *o = '\0';
    }
    A->print_bold(v, HDOP_X, 0u, 2u);
    dots(TAG_X, 2u, RULE_Y);

    g->row_y = ROW_Y;
    for (uint8_t sys = 0u; sys < SYS_COUNT && g->row_y < ROW_LAST; sys++) {
        const uint8_t n = count(sys, &used);
        if (!n) continue;
        marker(TAG_X + 2, (int16_t)(g->row_y + 2u), sys, true);
        fraction(s, used, n);
        row(UI(T_SYS) + sys * T_SYS_STRIDE, NAME_X, s, 128u);
    }
    row(UI(T_UTC), TAG_X, g->utc[0] ? g->utc : UI(T_DASH), 128u);
}

