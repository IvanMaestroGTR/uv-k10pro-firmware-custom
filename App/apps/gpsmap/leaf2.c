/* GPS Map v13 navigation leaf: movement, zoom, follow and display modes. */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"

static int32_t map_position(int32_t value, int32_t minimum, int32_t maximum,
                            uint32_t pixels)
{
    if (value <= minimum) return 0;
    if (value >= maximum) return (int32_t)pixels - 1;
    uint32_t offset = (uint32_t)(value - minimum);
    uint32_t span = (uint32_t)(maximum - minimum);
    while (offset > 50000u) {
        span >>= 1;
        offset >>= 1;
    }
    return (int32_t)(uint32_t)A->uidivmod(offset * (pixels - 1u), span);
}

/* Zoom keeps the point under the screen centre, which is the left/top edge of
 * pixel view_x/view_y: a level of n pixels maps its edges to 0 and n. */
static int32_t ground_position(int32_t view, int32_t minimum, int32_t maximum,
                               uint32_t pixels)
{
    if (view <= 0) return minimum;
    if ((uint32_t)view >= pixels) return maximum;
    uint32_t scale = pixels;
    uint32_t offset = (uint32_t)view;
    while (scale > 0x7fffu) {
        scale >>= 1;
        offset >>= 1;
    }
    /* Quotient and remainder keep every product in 32 bits. */
    const uint64_t qr = A->uidivmod((uint32_t)(maximum - minimum), scale);
    const uint32_t remainder = (uint32_t)(qr >> 32);
    return minimum + (int32_t)((uint32_t)qr * offset +
                               (uint32_t)A->uidivmod(remainder * offset, scale));
}

static int32_t view_position(int32_t value, int32_t minimum, int32_t maximum,
                             uint32_t pixels)
{
    if (value <= minimum) return 0;
    if (value >= maximum) return (int32_t)pixels;
    uint32_t offset = (uint32_t)(value - minimum);
    uint32_t span = (uint32_t)(maximum - minimum);
    while (offset > 50000u) {
        span >>= 1;
        offset >>= 1;
    }
    return (int32_t)(uint32_t)A->uidivmod(offset * pixels + (span >> 1), span);
}

static void clamp_view(void)
{
    const int32_t left = 64;
    const int32_t right = (int32_t)columns * 128 - left;
    const int32_t top = 32;
    const int32_t bottom = (int32_t)rows * 64 - top;
    if (view_x < left) view_x = left;
    if (view_x > right) view_x = right;
    if (view_y < top) view_y = top;
    if (view_y > bottom) view_y = bottom;
}

static void center_home(void)
{
    const level_t *const map = &levels[level];
    view_x = map->home_x;
    view_y = map->home_y;
    clamp_view();
}

bool gpsmap_follow(void)
{
    app_gps_position_t position;
    if (A->api_level < APP_API_GPS || A->gps_position == 0 ||
        !A->gps_position(&position)) {
        return false;
    }
    const uint8_t previous = trail_count
        ? (uint8_t)((trail_head + GPSMAP_TRAIL_POINTS - 1u) % GPSMAP_TRAIL_POINTS) : 0u;
    if (!trail_count || trail_lat[previous] != position.lat_cas ||
        trail_lon[previous] != position.lon_cas) {
        trail_lat[trail_head] = position.lat_cas;
        trail_lon[trail_head] = position.lon_cas;
        trail_head = (uint8_t)((trail_head + 1u) % GPSMAP_TRAIL_POINTS);
        if (trail_count < GPSMAP_TRAIL_POINTS) trail_count++;
    }
    const level_t *const map = &levels[level];
    view_x = map_position(position.lon_cas, map->west, map->east,
                          (uint32_t)map->columns * 128u);
    view_y = (int32_t)map->rows * 64 - 1 -
             map_position(position.lat_cas, map->south, map->north,
                          (uint32_t)map->rows * 64u);
    clamp_view();
    return true;
}

/* Keep the same place under the screen centre across zoom levels. Going
 * through latitude and longitude holds even when two levels are not centred
 * on the same pixel, or do not cover the same area. */
static void select_level(uint8_t next)
{
    const level_t *map = &levels[level];
    const int32_t lon = ground_position(view_x, map->west, map->east,
                                        (uint32_t)map->columns * 128u);
    const int32_t lat = ground_position((int32_t)map->rows * 64 - view_y,
                                        map->south, map->north, (uint32_t)map->rows * 64u);
    level = next;
    map = &levels[level];
    columns = map->columns;
    rows = map->rows;
    view_x = view_position(lon, map->west, map->east, (uint32_t)columns * 128u);
    view_y = (int32_t)rows * 64 -
             view_position(lat, map->south, map->north, (uint32_t)rows * 64u);
    clamp_view();
}

bool gpsmap_navigate(uint8_t key, bool reverse)
{
    int8_t dx = 0;
    int8_t dy = 0;
    if (key == APP_KEY_K10_AB) {
        display_options ^= GPSMAP_OPT_BUILDINGS;
        return true;
    }
    if (key == APP_KEY_K10_VM) {
        const uint8_t mode = (display_options & GPSMAP_OPT_NETWORK_MASK) >>
                             GPSMAP_OPT_NETWORK_SHIFT;
        const uint8_t next = mode < 2u ? mode + 1u : 0u;
        display_options = (display_options & (uint8_t)~GPSMAP_OPT_NETWORK_MASK) |
                          (uint8_t)(next << GPSMAP_OPT_NETWORK_SHIFT);
        return true;
    }
    if (key == APP_KEY_K10_BAND) {
        display_options = (display_options & (uint8_t)~GPSMAP_OPT_LABEL_MASK) |
                          ((display_options + (1u << GPSMAP_OPT_LABEL_SHIFT)) &
                           GPSMAP_OPT_LABEL_MASK);
        return true;
    }
    if (key == APP_KEY_STAR) {
        if (reverse)
            select_level(level > 0u ? level - 1u : level_count - 1u);
        else
            select_level(level + 1u < level_count ? level + 1u : 0u);
        if (display_options & GPSMAP_OPT_FOLLOW) gpsmap_follow();
        return true;
    }
    if (key == APP_KEY_5) {
        display_options ^= GPSMAP_OPT_FOLLOW;
        if (display_options & GPSMAP_OPT_FOLLOW) {
            if (!gpsmap_follow()) {
                display_options &= (uint8_t)~GPSMAP_OPT_FOLLOW;
                center_home();
            }
        }
        return true;
    }
    /* The keypad is a compass rose around 5: 2/4/6/8 scroll straight and
     * 1/3/7/9 diagonally. */
    if (key == APP_KEY_1 || key == APP_KEY_4 || key == APP_KEY_7) dx = -1;
    else if (key == APP_KEY_3 || key == APP_KEY_6 || key == APP_KEY_9) dx = 1;
    else if (key != APP_KEY_2 && key != APP_KEY_8) return false;
    if (key <= APP_KEY_3) dy = -1;
    else if (key >= APP_KEY_7) dy = 1;

    display_options &= (uint8_t)~GPSMAP_OPT_FOLLOW;
    view_x += dx * 2;
    view_y += dy * 2;
    clamp_view();
    return true;
}
