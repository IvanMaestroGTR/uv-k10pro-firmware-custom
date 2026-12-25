/* Copyright 2026 — Apache-2.0
 * GPS Info leaf 4: the right column of the sky page for the selected
 * satellite.
 */
#include "gpsinfo_sky.h"

/* A small degree ring, as GeoNav's. */
static void degree(int16_t x, int16_t y)
{
    frame(x, y, (int16_t)(x + 2), (int16_t)(y + 2), true);
}

/* Right column with a selected satellite, as GeoNav's: the PRN in big digits
 * and its system, the azimuth with its 16-point direction, then elevation,
 * SNR and whether it is in the fix. */
void draw_details(const sat_t *s)
{
    char t[8];
    two_digits(t, s->prn);
    headline(t, UI(T_SYS) + s->sys * T_SYS_STRIDE);
    tag(T_AZ);
    const bool known = s->el != EL_NONE;
    if (known) {
        *A->append_u32(t, s->az) = '\0';
        A->print_bold(t, AZ_X, 0u, 2u);
        const uint8_t x = (uint8_t)(AZ_X + slen(t) * 7u);
        degree(x, 16);
        A->print_normal(UI(T_DIR) + (((uint32_t)s->az * 2u + 22u) / 45u & 15u) * T_DIR_STRIDE,
                        (uint8_t)(x + 5u), 0u, 2u);
    } else {
        A->print_bold(UI(T_DASH), AZ_X, 0u, 2u);
    }
    dots(TAG_X, 2u, RULE_Y);

    g->row_y = ROW_Y;
    *A->append_u32(t, s->el) = '\0';
    if (known) degree(124, g->row_y);
    row(UI(T_EL), TAG_X, known ? t : UI(T_DASH), known ? 123u : 128u);
    if (s->snr)
        *put(A->append_u32(t, s->snr), UI(T_DB)) = '\0';
    row(UI(T_SNR), TAG_X, s->snr ? t : UI(T_DASH), 128u);
    row(UI(T_FIX), TAG_X, is_used(s) ? UI(T_USED) : UI(T_NO), 128u);
}
