/* Copyright 2026 — Apache-2.0
 * GPS Info leaf 0: the sky dial, its satellites and the selection frame.
 * The right column comes from leaf3 (overview) or leaf4 (details).
 */
#include "gpsinfo_sky.h"

/* Dial point of a satellite: its elevation radius on its azimuth (0..359),
 * north up. Pixels are taller than wide: the vertical radii come from their
 * own table. Signed Q127 sine; the cosine is the sine 90 degrees on. */
static void sky_xy(const sat_t *s, int16_t *x, int16_t *y)
{
    const int32_t sn = (int8_t)g->tab[TAB_SIN + s->az];
    const int32_t cs = (int8_t)g->tab[TAB_SIN + 90u + s->az];
    *x = (int16_t)(CX + ((g->tab[TAB_RX + s->el] * sn + 64) >> 7));
    *y = (int16_t)(CY - ((g->tab[TAB_RY + s->el] * cs + 64) >> 7));
}

void draw_dial(int8_t sel)
{
    int16_t x, y;
    for (uint8_t page = 0u; page < DIAL_PAGES; page++)
        A->asset_read((uint16_t)(DIAL + page * DIAL_W), A->fb[page], DIAL_W);
    for (uint8_t i = 0u; i < g->nsat; i++) {
        const sat_t *s = &g->sat[i];
        if (s->el == EL_NONE) continue;
        sky_xy(s, &x, &y);
        marker(x, y, s->sys, is_used(s));
    }
    if (sel < 0)
        return;
    const sat_t *s = &g->sat[sel];
    if (s->el != EL_NONE) {
        sky_xy(s, &x, &y);
        frame(x - 3, y - 3, x + 3, y + 3, false);
        frame(x - 4, y - 4, x + 4, y + 4, true);
    }
}
