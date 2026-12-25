/* GPS Map v13 background pass: water and buildings before roads and labels. */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"

static void pixel(int16_t x, int16_t y)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    uint8_t *const row = y < 8 ? A->status_line : A->fb[(y >> 3) - 1];
    row[x] |= (uint8_t)(1u << (y & 7));
}

static void outline(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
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

static void pattern_polygon(const uint8_t *points, uint8_t count,
                            int16_t offset_x, int16_t offset_y, bool water)
{
    int16_t minimum_y = 64;
    int16_t maximum_y = -1;
    for (uint8_t index = 0u; index < count; index++) {
        const int16_t y = offset_y + points[index * 2u + 1u];
        if (y < minimum_y) minimum_y = y;
        if (y > maximum_y) maximum_y = y;
    }
    if (minimum_y < 0) minimum_y = 0;
    if (maximum_y > 63) maximum_y = 63;
    for (int16_t y = minimum_y; y <= maximum_y; y++) {
        int16_t intersections[GPSMAP_POLYGON_POINTS_MAX];
        uint8_t hits = 0u;
        for (uint8_t index = 0u; index < count; index++) {
            const uint8_t next = (uint8_t)(index + 1u == count ? 0u : index + 1u);
            const int16_t x0 = offset_x + points[index * 2u];
            const int16_t y0 = offset_y + points[index * 2u + 1u];
            const int16_t x1 = offset_x + points[next * 2u];
            const int16_t y1 = offset_y + points[next * 2u + 1u];
            if (!((y0 <= y && y1 > y) || (y1 <= y && y0 > y))) continue;
            const int32_t numerator = (int32_t)(y - y0) * (x1 - x0);
            intersections[hits++] = (int16_t)(x0 +
                (int32_t)(uint32_t)A->idivmod(numerator, y1 - y0));
        }
        for (uint8_t index = 1u; index < hits; index++) {
            const int16_t value = intersections[index];
            uint8_t cursor = index;
            while (cursor && intersections[cursor - 1u] > value) {
                intersections[cursor] = intersections[cursor - 1u];
                cursor--;
            }
            intersections[cursor] = value;
        }
        for (uint8_t index = 0u; index + 1u < hits; index += 2u) {
            int16_t start = intersections[index];
            int16_t end = intersections[index + 1u];
            if (start < 0) start = 0;
            if (end > 127) end = 127;
            for (int16_t x = start; x <= end; x++) {
                const uint16_t phase = water ? (uint16_t)x + (uint16_t)y * 2u :
                                               (uint16_t)x + (uint16_t)y;
                if ((phase & (water ? 7u : 3u)) == 0u) pixel(x, y);
            }
        }
    }
    for (uint8_t index = 0u; index < count; index++) {
        const uint8_t next = (uint8_t)(index + 1u == count ? 0u : index + 1u);
        const uint8_t x0 = points[index * 2u];
        const uint8_t y0 = points[index * 2u + 1u];
        const uint8_t x1 = points[next * 2u];
        const uint8_t y1 = points[next * 2u + 1u];
        /* Clipping a polygon to a 128 x 64 storage tile creates edges on
         * x=0/127 or y=0/63 which are not part of the real feature. Drawing
         * them from both adjacent tiles produced the thick horizontal and
         * vertical seams visible while panning the map. */
        if ((x0 == 0u && x1 == 0u) || (x0 == 127u && x1 == 127u) ||
            (y0 == 0u && y1 == 0u) || (y0 == 63u && y1 == 63u)) continue;
        outline((int16_t)(offset_x + x0), (int16_t)(offset_y + y0),
                (int16_t)(offset_x + x1), (int16_t)(offset_y + y1));
    }
}

static bool read_absolute(const uint8_t *commands, uint16_t size, uint16_t *cursor,
                          uint8_t *points, uint8_t *point_count)
{
    if (*cursor >= size) return false;
    *point_count = commands[(*cursor)++];
    const uint16_t bytes = (uint16_t)*point_count * 2u;
    if (*point_count < 3u || *point_count > GPSMAP_POLYGON_POINTS_MAX ||
        *cursor + bytes > size) return false;
    for (uint16_t index = 0u; index < bytes; index += 2u) {
        if (commands[*cursor + index] > 127u || commands[*cursor + index + 1u] > 63u)
            return false;
        points[index] = commands[*cursor + index];
        points[index + 1u] = commands[*cursor + index + 1u];
    }
    *cursor += bytes;
    return true;
}

static bool read_delta(const uint8_t *commands, uint16_t size, uint16_t *cursor,
                       uint8_t *points, uint8_t *point_count)
{
    if (*cursor + 3u > size) return false;
    *point_count = commands[(*cursor)++];
    int16_t x = commands[(*cursor)++], y = commands[(*cursor)++];
    if (*point_count < 3u || *point_count > GPSMAP_POLYGON_POINTS_MAX || x > 127 || y > 63)
        return false;
    points[0] = (uint8_t)x;
    points[1] = (uint8_t)y;
    for (uint8_t index = 1u; index < *point_count; index++) {
        if (*cursor >= size) return false;
        const uint8_t delta = commands[(*cursor)++];
        if (delta == GPSMAP_POLYLINE_ESCAPE) {
            if (*cursor + 2u > size) return false;
            x = commands[(*cursor)++];
            y = commands[(*cursor)++];
        } else {
            const uint8_t encoded_x = delta >> 4;
            const uint8_t encoded_y = delta & 0x0fu;
            if (encoded_x > 14u || encoded_y > 14u) return false;
            x += (int16_t)encoded_x - 7;
            y += (int16_t)encoded_y - 7;
        }
        if (x < 0 || x > 127 || y < 0 || y > 63) return false;
        points[index * 2u] = (uint8_t)x;
        points[index * 2u + 1u] = (uint8_t)y;
    }
    return true;
}

static bool draw_background(int32_t tile_left, int32_t tile_top,
                            int32_t screen_left, int32_t screen_top)
{
    const uint8_t *const commands = tile_commands;
    const uint16_t size = tile_size;

    uint16_t cursor = 0u;
    while (cursor < size) {
        const uint8_t op = commands[cursor++];
        if (op == 0u) return cursor == size;
        if (op != GPSMAP_OP_WATER_AREA && op != GPSMAP_OP_BUILDING &&
            op != GPSMAP_OP_BUILDING_DELTA) return true;
        uint8_t points[GPSMAP_POLYGON_POINTS_MAX * 2u], point_count;
        const bool valid = op == GPSMAP_OP_BUILDING_DELTA
            ? read_delta(commands, size, &cursor, points, &point_count)
            : read_absolute(commands, size, &cursor, points, &point_count);
        if (!valid) return false;
        const bool water = op == GPSMAP_OP_WATER_AREA;
        if (water || (display_options & GPSMAP_OPT_BUILDINGS))
            pattern_polygon(points, point_count,
                            (int16_t)(tile_left - screen_left),
                            (int16_t)(tile_top - screen_top), water);
    }
    return false;
}

bool gpsmap_render_buildings(void)
{
    A->display_clear();
    A->status_clear();
    const int32_t left = view_x - 64;
    const int32_t right = view_x + 63;
    const int32_t top = view_y - 32;
    const int32_t bottom = view_y + 31;
    for (uint16_t tile_row = (uint16_t)(top >> 6);
         tile_row <= (uint16_t)(bottom >> 6); tile_row++) {
        const int32_t tile_top = (int32_t)tile_row << 6;
        for (uint16_t tile_column = (uint16_t)(left >> 7);
             tile_column <= (uint16_t)(right >> 7); tile_column++) {
            const int32_t tile_left = (int32_t)tile_column << 7;
            if (!draw_background(tile_left, tile_top, left, top)) return false;
        }
    }
    return true;
}

bool gpsmap_render_buildings_tile(int32_t tile_left, int32_t tile_top,
                                  int32_t screen_left, int32_t screen_top)
{
    return draw_background(tile_left, tile_top, screen_left, screen_top);
}
