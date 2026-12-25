/* Copyright 2026 — Apache-2.0
 * GPS Info leaf 1: the signal bars of one system.
 */
#include "gpsinfo_app.h"

/* A system page: one bar per satellite, filled when it is in the fix, its
 * SNR above it (up to 11 bars) and its PRN below (inverse when selected);
 * dotted lines every 10 dB-Hz over a solid base line. */
void draw_bars(uint8_t sys, int8_t sel)
{
    for (int16_t y = BAR_BASE - 7; y >= BAR_TOP + 8; y -= 7)   /* 10..40 dB-Hz */
        dots(0, 4u, y);
    dots(0, 1u, BAR_BASE + 1);
    uint8_t used;
    const uint8_t n = count(sys, &used);
    if (!n) return;
    uint8_t pitch = (uint8_t)(126u / n);
    if (pitch > 12u) pitch = 12u;
    const int16_t w = (int16_t)(pitch > 8u ? pitch - 4u : pitch - 2u);
    int16_t x = (int16_t)((128u - pitch * n) / 2u + 2u);
    for (uint8_t i = 0u; i < g->nsat; i++) {
        const sat_t *s = &g->sat[i];
        if (s->sys != sys) continue;
        const bool fixed = is_used(s);
        const int16_t top = (int16_t)(BAR_BASE - (s->snr > 50u ? 50u : s->snr) * BAR_SPAN / 50);
        for (int16_t y = top; y <= BAR_BASE; y++)
            for (int16_t dx = 0; dx < w; dx++)
                plot((int16_t)(x + dx), y, fixed || dx == 0 || dx == w - 1 || y == top);
        char t[4];
        const int16_t lx = (int16_t)(x + ((w - 7) >> 1));
        if (s->snr && pitch > 9u) {             /* values only where they fit */
            two_digits(t, s->snr);
            tiny(t, lx, (uint8_t)(top - 7));
        }
        two_digits(t, s->prn);
        if (i == (uint8_t)sel)
            A->print_inverse(t, (uint8_t)lx, 6u, false, true, (uint8_t)(lx + 7));
        else
            tiny(t, lx, 49u);
        x = (int16_t)(x + pitch);
    }
}
