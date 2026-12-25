/* GPS Map v13 overlay leaf: labels and POI icons. */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static char packed_character(uint8_t code)
{
    if (!code) return ' ';
    if (code <= 26u) return (char)('A' + code - 1u);
    if (code <= 36u) return (char)('0' + code - 27u);
    if (code == 37u) return '\'';
    if (code == 38u) return '-';
    if (code == 39u) return '.';
    if (code == 40u) return '/';
    return 0;
}

static bool dictionary_label(uint16_t id, char *text, uint8_t *length)
{
    if (!dictionary_size || id >= dictionary_count) return false;
    uint8_t offsets[4];
    A->sys_storage_read(GPS_MAP_TILE_ADDRESS + 2u + (uint32_t)id * 2u, offsets, 4u);
    const uint16_t start = get16(offsets), end = get16(offsets + 2u);
    if (end <= start || (uint16_t)(end - start) > (uint16_t)GPSMAP_LABEL_LENGTH_MAX)
        return false;
    const uint32_t text_offset = 2u + ((uint32_t)dictionary_count + 1u) * 2u;
    const uint32_t first_bit = (uint32_t)start * 6u;
    const uint8_t shift = (uint8_t)(first_bit & 7u);
    const uint8_t bytes_needed = (uint8_t)((shift + (uint32_t)(end - start) * 6u + 7u) >> 3);
    uint8_t packed[13];
    if (bytes_needed > sizeof(packed)) return false;
    A->sys_storage_read(GPS_MAP_TILE_ADDRESS + text_offset + (first_bit >> 3), packed, bytes_needed);
    *length = (uint8_t)(end - start);
    for (uint8_t index = 0u; index < *length; index++) {
        const uint16_t bit = shift + (uint16_t)index * 6u;
        uint16_t value = packed[bit >> 3] >> (bit & 7u);
        if ((bit & 7u) > 2u)
            value |= (uint16_t)packed[(bit >> 3) + 1u] << (8u - (bit & 7u));
        const char decoded = packed_character((uint8_t)(value & 0x3fu));
        if (!decoded) return false;
        text[index] = decoded;
    }
    text[*length] = 0;
    return true;
}

static void pixel(int16_t x, int16_t y)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    uint8_t *const row = y < 8 ? A->status_line : A->fb[(y >> 3) - 1u];
    row[x] |= (uint8_t)(1u << (y & 7));
}

static void clear_pixel(int16_t x, int16_t y)
{
    if (x < 0 || x >= 128 || y < 8 || y >= 64) return;
    A->fb[(y >> 3) - 1u][x] &= (uint8_t)~(1u << (y & 7));
}

/* 3 x 3 glyphs inside the 5 x 5 POI frame, bit 0 at the top left, row by
 * row: 1 fuel pump, 2 hospital cross, 3 parking P, 4 post envelope, 5 cafe
 * cup, 6 town hall or bank pediment. UVStudio draws the same pixels. */
static const uint16_t poi_glyphs[6] = { 0x0fb, 0x0ba, 0x05b, 0x1d5, 0x1ed, 0x17a };

static void poi(uint8_t type, int16_t x, int16_t y)
{
    for (int16_t yy = y - 3; yy <= y + 3; yy++)
        for (int16_t xx = x - 3; xx <= x + 3; xx++) clear_pixel(xx, yy);
    for (int16_t d = -2; d <= 2; d++) {
        pixel(x + d, y - 2);
        pixel(x + d, y + 2);
        pixel(x - 2, y + d);
        pixel(x + 2, y + d);
    }
    uint16_t glyph = poi_glyphs[type - 1u];
    for (int16_t yy = y - 1; yy <= y + 1; yy++)
        for (int16_t xx = x - 1; xx <= x + 1; xx++, glyph >>= 1)
            if (glyph & 1u) pixel(xx, yy);
}

static bool draw_tile(int32_t tile_left, int32_t tile_top,
                      int32_t screen_left, int32_t screen_top)
{
    const uint8_t *const commands = tile_commands;
    const uint16_t size = tile_size;
    const uint8_t label_mode = (display_options & GPSMAP_OPT_LABEL_MASK) >> GPSMAP_OPT_LABEL_SHIFT;

    uint16_t cursor = 0u;
    while (cursor < size) {
        const uint8_t op = commands[cursor++];
        if (op == 0u) return cursor == size;
        if (op >= GPSMAP_OP_WATER && op <= GPSMAP_OP_MAJOR) {
            if (cursor + 4u > size) return false;
            cursor += 4u;
            continue;
        }
        if (op == GPSMAP_OP_BUILDING || op == GPSMAP_OP_WATER_AREA) {
            if (cursor >= size) return false;
            const uint8_t points = commands[cursor++];
            if (points < 3u || points > GPSMAP_POLYGON_POINTS_MAX ||
                cursor + (uint16_t)points * 2u > size) return false;
            cursor += (uint16_t)points * 2u;
            continue;
        }
        if (op == GPSMAP_OP_BUILDING_DELTA ||
            (op >= GPSMAP_OP_POLYLINE_BASE && op <= GPSMAP_OP_POLYLINE_LAST)) {
            if (cursor + 3u > size) return false;
            const uint8_t points = commands[cursor++];
            cursor += 2u;
            if (points < (op == GPSMAP_OP_BUILDING_DELTA ? 3u : 2u) ||
                points > (op == GPSMAP_OP_BUILDING_DELTA ? GPSMAP_POLYGON_POINTS_MAX :
                                                           GPSMAP_POLYLINE_POINTS_MAX)) return false;
            for (uint8_t index = 1u; index < points; index++) {
                if (cursor >= size) return false;
                if (commands[cursor++] == GPSMAP_POLYLINE_ESCAPE) {
                    if (cursor + 2u > size) return false;
                    cursor += 2u;
                }
            }
            continue;
        }
        if (op == GPSMAP_OP_POI) {
            if (cursor + 3u > size) return false;
            const uint8_t type = commands[cursor++];
            const int16_t x = (int16_t)(tile_left - screen_left + commands[cursor++]);
            const int16_t y = (int16_t)(tile_top - screen_top + commands[cursor++]);
            if (!type || type > 6u) return false;
            if (label_mode < 2u) poi(type, x, y);
            continue;
        }

        bool road = op == GPSMAP_OP_LABEL_ROAD_REF;
        bool place = op == GPSMAP_OP_LABEL_PLACE_REF;
        char text[GPSMAP_LABEL_LENGTH_MAX + 1u];
        uint8_t length = 0u;
        int16_t x, y;
        if (road || place) {
            if (cursor + 4u > size) return false;
            const uint16_t id = (uint16_t)commands[cursor] |
                                ((uint16_t)commands[cursor + 1u] << 8);
            cursor += 2u;
            x = (int16_t)(tile_left - screen_left + commands[cursor++]);
            y = (int16_t)(tile_top - screen_top + commands[cursor++]);
            if (!dictionary_label(id, text, &length)) return false;
        } else {
            road = op > GPSMAP_LABEL_ROAD_BASE &&
                   op <= GPSMAP_LABEL_ROAD_BASE + GPSMAP_LABEL_LENGTH_MAX;
            place = op > GPSMAP_LABEL_PLACE_BASE &&
                    op <= GPSMAP_LABEL_PLACE_BASE + GPSMAP_LABEL_LENGTH_MAX;
            length = road ? op - GPSMAP_LABEL_ROAD_BASE :
                     place ? op - GPSMAP_LABEL_PLACE_BASE : 0u;
            if (!length || cursor + 2u + length > size) return false;
            x = (int16_t)(tile_left - screen_left + commands[cursor++]);
            y = (int16_t)(tile_top - screen_top + commands[cursor++]);
            for (uint8_t index = 0u; index < length; index++) {
                const uint8_t character = commands[cursor++];
                if (character < 0x20u || character > 0x5au) return false;
                text[index] = (char)character;
            }
            text[length] = 0;
        }
        const bool visible = label_mode == 0u || (label_mode == 1u && place) ||
                             (label_mode == 2u && road);
        /* Clip a name character by character: a name crossing the screen edge
         * keeps its visible letters instead of vanishing while scrolling. */
        uint8_t first = 0u;
        while (x < 0 && first < length) {
            x += 4;
            first++;
        }
        for (uint8_t index = first; index < length; index++) {
            if (x + (int16_t)(index - first) * 4 > 125) {
                text[index] = 0;
                break;
            }
        }
        if (visible && text[first] && y >= 8 && y <= 59) {
            /* A one-pixel light halo keeps the name readable over the lines,
             * as UVStudio placed it. */
            uint8_t shown = 0u;
            while (text[first + shown]) shown++;
            for (int16_t yy = y - 1; yy <= y + 5; yy++)
                for (int16_t xx = x - 1; xx <= x + (int16_t)shown * 4 - 1; xx++)
                    clear_pixel(xx, yy);
            A->print_tiny(text + first, (uint8_t)x, (uint8_t)(y - 8), false, true);
        }
    }
    return false;
}

bool gpsmap_render_overlay(void)
{
    const int32_t left = view_x - 64, right = view_x + 63;
    const int32_t top = view_y - 32, bottom = view_y + 31;
    for (uint16_t tile_row = (uint16_t)(top >> 6);
         tile_row <= (uint16_t)(bottom >> 6); tile_row++) {
        const int32_t tile_top = (int32_t)tile_row << 6;
        for (uint16_t tile_column = (uint16_t)(left >> 7);
             tile_column <= (uint16_t)(right >> 7); tile_column++) {
            const int32_t tile_left = (int32_t)tile_column << 7;
            if (!draw_tile(tile_left, tile_top, left, top)) return false;
        }
    }
    return true;
}

bool gpsmap_render_overlay_tile(int32_t tile_left, int32_t tile_top,
                                int32_t screen_left, int32_t screen_top)
{
    return draw_tile(tile_left, tile_top, screen_left, screen_top);
}
