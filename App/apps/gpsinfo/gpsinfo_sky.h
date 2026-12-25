/* Copyright 2026 — Apache-2.0
 * GPS Info: the drawing helpers of the sky page, compiled into each of its
 * leaves (leaf0 the dial, leaf3 the overview, leaf4 the details): a leaf
 * cannot call another, and the root has no room left for them.
 */
#ifndef GPSINFO_SKY_H
#define GPSINFO_SKY_H

#include "gpsinfo_app.h"

static __attribute__((unused)) void frame(int16_t x0, int16_t y0, int16_t x1, int16_t y1, bool black)
{
    for (int16_t x = x0; x <= x1; x++) { plot(x, y0, black); plot(x, y1, black); }
    for (int16_t y = y0; y <= y1; y++) { plot(x0, y, black); plot(x1, y, black); }
}

/* Big digits on pages 0-1 and their unit in the normal font beside them. */
static __attribute__((unused)) void headline(const char *big, const char *unit)
{
    A->display_freq(big, BIG_X, 0u, false);
    A->print_normal(unit, (uint8_t)(BIG_X + 2 + slen(big) * 13u), 0u, 1u);
}

/* GeoNav's AZ row: an inverse tag on page 2. */
static __attribute__((unused)) void tag(uint16_t text)
{
    A->print_inverse(UI(text), TAG_X, 2u, false, true,
                     (uint8_t)(TAG_X + slen(UI(text)) * 4u));
}

/* One tiny row below the rule: label at x, value ending at right - 2. */
static __attribute__((unused)) void row(const char *label, int16_t x, const char *value, uint8_t right)
{
    if (g->row_y > ROW_LAST) return;
    tiny(label, x, g->row_y);
    tiny(value, (int16_t)(right - slen(value) * 4u), g->row_y);
    g->row_y = (uint8_t)(g->row_y + 8u);
}

/* 5 x 5 marker of a system: filled when the satellite is in the fix, its
 * outline over a cleared inside when it is only in view. */
static __attribute__((unused)) void marker(int16_t x, int16_t y, uint8_t sys, bool used)
{
    const uint8_t *shape = g->tab + TAB_SHAPE + sys * SHAPE_STRIDE;
    for (uint8_t i = 0u; i < 5u; i++) {
        const uint8_t fill = shape[i], ink = used ? fill : shape[i + 5u];
        for (uint8_t j = 0u; j < 5u; j++)
            if (fill >> j & 1u)
                plot((int16_t)(x - 2 + i), (int16_t)(y - 2 + j), (ink >> j & 1u) != 0u);
    }
}

#endif /* GPSINFO_SKY_H */
