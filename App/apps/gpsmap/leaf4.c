/* GPS Map v12 live GPS leaf: breadcrumb trail and inferred heading marker. */
#include <stdint.h>
#include "gpsmap_app.h"

static void pixel(int16_t x, int16_t y)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    uint8_t *const row = y < 8 ? A->status_line : A->fb[(y >> 3) - 1u];
    row[x] |= (uint8_t)(1u << (y & 7));
}

/* Preserve the 9 x 9 map area under the marker so hiding it restores the
 * exact map pixels instead of clearing a halo around the cross/arrow. */
static uint16_t marker_background[9];
static uint8_t marker_x, marker_y;
static bool marker_visible = true;

static uint8_t *pixel_byte(int16_t x, int16_t y)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return 0;
    return y < 8 ? &A->status_line[x] : &A->fb[(y >> 3) - 1u][x];
}

static void save_marker_background(int16_t cx, int16_t cy)
{
    marker_x = cx;
    marker_y = cy;
    for (uint8_t column = 0u; column < 9u; column++) {
        uint16_t saved = 0u;
        const int16_t x = (int16_t)(cx + column - 4);
        for (uint8_t row = 0u; row < 9u; row++) {
            const int16_t y = (int16_t)(cy + row - 4);
            const uint8_t *const byte = pixel_byte(x, y);
            if (byte && (*byte & (uint8_t)(1u << (y & 7))))
                saved |= (uint16_t)1u << row;
        }
        marker_background[column] = saved;
    }
}

static void restore_marker_background(void)
{
    for (uint8_t column = 0u; column < 9u; column++) {
        const int16_t x = (int16_t)(marker_x + column - 4);
        for (uint8_t row = 0u; row < 9u; row++) {
            const int16_t y = (int16_t)(marker_y + row - 4);
            uint8_t *const byte = pixel_byte(x, y);
            if (!byte) continue;
            const uint8_t bit = (uint8_t)(1u << (y & 7));
            if (marker_background[column] & ((uint16_t)1u << row))
                *byte |= bit;
            else
                *byte &= (uint8_t)~bit;
        }
    }
}

static void line(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
    const int16_t adx = x1 >= x0 ? x1 - x0 : x0 - x1;
    const int16_t ady = y1 >= y0 ? y1 - y0 : y0 - y1;
    const int16_t sx = x0 < x1 ? 1 : -1;
    const int16_t sy = y0 < y1 ? 1 : -1;
    const int16_t dy = (int16_t)-ady;
    int16_t error = adx + dy;
    for (;;) {
        pixel(x0, y0);
        if (x0 == x1 && y0 == y1) break;
        const int16_t twice = (int16_t)(error + error);
        if (twice >= dy) { error += dy; x0 += sx; }
        if (twice <= adx) { error += adx; y0 += sy; }
    }
}

static int32_t map_position(int32_t value, int32_t minimum, int32_t maximum,
                            uint32_t pixels)
{
    if (value <= minimum) return 0;
    if (value >= maximum) return (int32_t)pixels - 1;
    uint32_t offset = (uint32_t)(value - minimum);
    uint32_t span = (uint32_t)(maximum - minimum);
    while (offset > 50000u) { span >>= 1; offset >>= 1; }
    return (int32_t)(uint32_t)A->uidivmod(offset * (pixels - 1u), span);
}

static void marker_position(int16_t *last_x, int16_t *last_y,
                            int16_t *previous_x, int16_t *previous_y,
                            bool render_trail)
{
    *last_x = 64;
    *last_y = 32;
    *previous_x = 64;
    *previous_y = 32;
    if ((display_options & GPSMAP_OPT_FOLLOW) && trail_count) {
        const level_t *const map = &levels[level];
        const uint8_t oldest = (uint8_t)((trail_head + GPSMAP_TRAIL_POINTS - trail_count) &
                                         (GPSMAP_TRAIL_POINTS - 1u));
        for (uint8_t index = 0u; index < trail_count; index++) {
            const uint8_t slot = (uint8_t)((oldest + index) & (GPSMAP_TRAIL_POINTS - 1u));
            const int32_t map_x = map_position(trail_lon[slot], map->west, map->east,
                                               (uint32_t)map->columns * 128u);
            const int32_t map_y = (int32_t)map->rows * 64 - 1 -
                map_position(trail_lat[slot], map->south, map->north,
                             (uint32_t)map->rows * 64u);
            *previous_x = *last_x;
            *previous_y = *last_y;
            *last_x = (int16_t)(map_x - view_x + 64);
            *last_y = (int16_t)(map_y - view_y + 32);
            if (render_trail) {
                pixel(*last_x, *last_y);
                if (index + 1u < trail_count && (index & 1u) == 0u)
                    pixel(*last_x + 1, *last_y);
            }
        }
    }
}

static void draw_marker(int16_t last_x, int16_t last_y,
                        int16_t previous_x, int16_t previous_y)
{
    int16_t dx = last_x - previous_x, dy = last_y - previous_y;
    if (!(display_options & GPSMAP_OPT_FOLLOW) || (!dx && !dy)) {
        line(last_x - 3, last_y, last_x + 3, last_y);
        line(last_x, last_y - 3, last_x, last_y + 3);
        return;
    }
    if (dx > 1) dx = 1; else if (dx < -1) dx = -1;
    if (dy > 1) dy = 1; else if (dy < -1) dy = -1;
    const int16_t tip_x = last_x + dx * 4, tip_y = last_y + dy * 4;
    line(last_x - dx * 3, last_y - dy * 3, tip_x, tip_y);
    line(tip_x, tip_y, last_x - dy * 2, last_y + dx * 2);
    line(tip_x, tip_y, last_x + dy * 2, last_y - dx * 2);
}

void gpsmap_render_trail(void)
{
    int16_t last_x, last_y, previous_x, previous_y;
    marker_position(&last_x, &last_y, &previous_x, &previous_y, true);
    if (!marker_visible) return;
    save_marker_background(last_x, last_y);
    draw_marker(last_x, last_y, previous_x, previous_y);
}

void gpsmap_toggle_marker(void)
{
    if (marker_visible) {
        restore_marker_background();
    } else {
        int16_t last_x, last_y, previous_x, previous_y;
        marker_position(&last_x, &last_y, &previous_x, &previous_y, false);
        save_marker_background(last_x, last_y);
        draw_marker(last_x, last_y, previous_x, previous_y);
    }
    marker_visible = !marker_visible;
    A->blit_full();
}
