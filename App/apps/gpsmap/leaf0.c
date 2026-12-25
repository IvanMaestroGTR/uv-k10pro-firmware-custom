/* GPS Map v13 geometry leaf and final status pass. */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"
#include "gpsmap_assets.h"

#define OP_WATER   1u
#define OP_PATH    2u
#define OP_RAILWAY 3u
#define OP_MINOR   4u
#define OP_MEDIUM  5u
#define OP_MAJOR   6u
#define OP_BUILDING 7u
#define OP_POLYLINE_BASE 8u
#define OP_POLYLINE_LAST 13u
#define POLYLINE_POINTS_MAX 12u
#define POLYLINE_ESCAPE 0xffu
#define LABEL_ROAD_BASE 0x80u
#define LABEL_PLACE_BASE 0xa0u
#define LABEL_LENGTH_MAX 16u
#define OP_LABEL_ROAD_REF 14u
#define OP_LABEL_PLACE_REF 15u
#define OP_BUILDING_DELTA 16u
#define OP_POI 17u
#define OP_WATER_AREA 18u

static void pixel(int16_t x, int16_t y)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    uint8_t *const line = y < 8 ? A->status_line : A->fb[(y >> 3) - 1];
    line[x] |= (uint8_t)(1u << (y & 7));
}

/* Pattern position along the current command. It is reset once per segment
 * or polyline command, so dashes run on across the joints of a winding path
 * instead of restarting (and looking solid) on every short piece. */
static uint8_t phase;

/* River wave, two pixels per step across the line: 0, -1, 0, +1. */
static const int8_t wave[4] = { 0, -1, 0, 1 };

/* A pixel moved across the line: along y for a flat line, along x otherwise. */
static void across(int16_t x, int16_t y, int8_t offset, bool flat)
{
    if (flat) y += offset;
    else x += offset;
    pixel(x, y);
}

/* Line styles: water waves, paths are dashed (2 on, 3 off), railways are a
 * solid line with a sleeper every 4 pixels, major roads a double line, other
 * roads a plain line. */
static void line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t op)
{
    const int16_t adx = x1 >= x0 ? x1 - x0 : x0 - x1;
    const int16_t ady = y1 >= y0 ? y1 - y0 : y0 - y1;
    const int16_t sx = x0 < x1 ? 1 : -1;
    const int16_t sy = y0 < y1 ? 1 : -1;
    const int16_t dy = (int16_t)-ady;
    const bool flat = adx >= ady;
    const uint8_t period = op == OP_PATH ? 5u : op == OP_WATER ? 8u : 4u;
    int16_t error = adx + dy;
    for (;;) {
        if (op == OP_WATER) {
            across(x0, y0, wave[(phase >> 1) & 3u], flat);
        } else if (op == OP_MAJOR) {
            across(x0, y0, -1, flat);
            across(x0, y0, 1, flat);
        } else if (op != OP_PATH || phase < 2u) {
            pixel(x0, y0);
            if (op == OP_RAILWAY && phase == 0u) {
                across(x0, y0, -1, flat);
                across(x0, y0, 1, flat);
            }
        }
        if (x0 == x1 && y0 == y1) break;
        const int16_t twice = (int16_t)(error + error);
        if (twice >= dy) { error += dy; x0 += sx; }
        if (twice <= adx) { error += adx; y0 += sy; }
        if (++phase >= period) phase = 0u;
    }
}

static bool geometry_visible(uint8_t op, uint8_t mode)
{
    if (op == OP_PATH) return mode == 0u;
    if (op == OP_MINOR) return mode < 2u;
    return true;
}

static bool draw_tile(int32_t tile_left, int32_t tile_top,
                      int32_t screen_left, int32_t screen_top)
{
    const uint8_t network_mode = (display_options & GPSMAP_OPT_NETWORK_MASK) >>
                                 GPSMAP_OPT_NETWORK_SHIFT;
    const uint8_t *const commands = tile_commands;
    const uint16_t size = tile_size;

    uint16_t cursor = 0u;
    while (cursor < size) {
        const uint8_t op = commands[cursor++];
        if (op == 0u) return cursor == size;
        if (op >= OP_WATER && op <= OP_MAJOR) {
            if (cursor + 4u > size) return false;
            const int16_t x0 = (int16_t)(tile_left - screen_left + commands[cursor++]);
            const int16_t y0 = (int16_t)(tile_top - screen_top + commands[cursor++]);
            const int16_t x1 = (int16_t)(tile_left - screen_left + commands[cursor++]);
            const int16_t y1 = (int16_t)(tile_top - screen_top + commands[cursor++]);
            phase = 0u;
            if (geometry_visible(op, network_mode)) line(x0, y0, x1, y1, op);
            continue;
        }
        /* Areas, POIs and labels are only skipped here: leaf1 validates the
         * areas it fills and leaf3 the POIs and names it draws. A command that
         * runs past the tile end still ends the loop and fails the tile. */
        if (op == OP_BUILDING || op == OP_WATER_AREA) {
            if (cursor >= size) return false;
            cursor += (uint16_t)commands[cursor] * 2u + 1u;
            continue;
        }
        if (op == OP_BUILDING_DELTA) {
            if (cursor >= size) return false;
            uint8_t point_count = commands[cursor];
            cursor += 3u;
            while (--point_count && cursor < size)
                cursor += commands[cursor] == POLYLINE_ESCAPE ? 3u : 1u;
            continue;
        }
        if (op >= OP_POLYLINE_BASE && op <= OP_POLYLINE_LAST) {
            if (cursor + 3u > size) return false;
            const uint8_t point_count = commands[cursor++];
            int16_t x = commands[cursor++];
            int16_t y = commands[cursor++];
            if (point_count < 2u || point_count > POLYLINE_POINTS_MAX || x > 127 || y > 63)
                return false;
            const uint8_t line_op = (uint8_t)(op - OP_POLYLINE_BASE + OP_WATER);
            phase = 0u;
            for (uint8_t index = 1u; index < point_count; index++) {
                const int16_t previous_x = x;
                const int16_t previous_y = y;
                if (cursor >= size) return false;
                const uint8_t delta = commands[cursor++];
                if (delta == POLYLINE_ESCAPE) {
                    if (cursor + 2u > size) return false;
                    x = commands[cursor++];
                    y = commands[cursor++];
                } else {
                    const uint8_t encoded_x = delta >> 4;
                    const uint8_t encoded_y = delta & 0x0fu;
                    if (encoded_x > 14u || encoded_y > 14u) return false;
                    x += (int16_t)encoded_x - 7;
                    y += (int16_t)encoded_y - 7;
                }
                if (x < 0 || x > 127 || y < 0 || y > 63) return false;
                if (geometry_visible(line_op, network_mode))
                    line((int16_t)(tile_left - screen_left + previous_x),
                         (int16_t)(tile_top - screen_top + previous_y),
                         (int16_t)(tile_left - screen_left + x),
                         (int16_t)(tile_top - screen_top + y), line_op);
            }
            continue;
        }
        if (op == OP_POI) {
            cursor += 3u;
            continue;
        }
        if (op == OP_LABEL_ROAD_REF || op == OP_LABEL_PLACE_REF) {
            cursor += 4u;
            continue;
        }
        const bool road_label = op > LABEL_ROAD_BASE &&
                                op <= LABEL_ROAD_BASE + LABEL_LENGTH_MAX;
        const bool place_label = op > LABEL_PLACE_BASE &&
                                 op <= LABEL_PLACE_BASE + LABEL_LENGTH_MAX;
        if (!road_label && !place_label) return false;
        cursor += 2u + (op & 0x1fu);
    }
    return false;
}

static void status(void)
{
    char text[TEXT_MAX];
    char zoom_text[7];
    char digits[5];
    uint16_t zoom = levels[level].meters_per_pixel;
    /* 1000 m/px (MAX_METERS_PER_PIXEL) reads 1km: at most 4 characters, so
     * the zoom capsule ends before the B/C/A capsules at x = 54. */
    const bool km = zoom >= 1000u;
    if (km) zoom = (uint16_t)(uint32_t)A->uidivmod(zoom, 1000u);
    uint8_t digit_count = 0u;
    do {
        const uint64_t qr = A->uidivmod(zoom, 10u);
        digits[digit_count++] = (char)('0' + (uint32_t)(qr >> 32));
        zoom = (uint16_t)(uint32_t)qr;
    } while (zoom);
    for (uint8_t index = 0u; index < digit_count; index++)
        zoom_text[index] = digits[digit_count - 1u - index];
    uint8_t zoom_len = digit_count;
    if (km) zoom_text[zoom_len++] = 'k';
    zoom_text[zoom_len++] = 'm';
    zoom_text[zoom_len] = 0;

    /* "GPS MAP" (7 tiny characters) ends at x = 30; the zoom capsule after a
     * 3-pixel gap. */
    for (uint8_t x = 0u; x <= 30u; x++) A->status_line[x] = 0u;
    const uint8_t zoom_end = (uint8_t)(36u + zoom_len * 4u);
    for (uint8_t x = 34u; x <= zoom_end; x++) A->status_line[x] = 0u;
    A->asset_read(T_TITLE, text, T_TITLE_LEN);
    A->print_inverse(text, 2u, 0u, true, true, 30u);
    A->print_inverse(zoom_text, 36u, 0u, true, true, zoom_end);
    /* Capsules are composited last. Clear every footprint even when B is off,
     * so map pixels can never leak through or erase B/C/A. */
    for (uint8_t x = 54u; x <= 82u; x++) A->status_line[x] = 0u;
    if (display_options & GPSMAP_OPT_BUILDINGS) {
        text[0] = 'B';
        text[1] = 0;
        A->print_inverse(text, 56u, 0u, true, true, 60u);
    }
    const uint8_t network_mode = (display_options & GPSMAP_OPT_NETWORK_MASK) >>
                                 GPSMAP_OPT_NETWORK_SHIFT;
    text[0] = network_mode == 0u ? 'C' : network_mode == 1u ? 'R' : 'E';
    text[1] = 0;
    A->print_inverse(text, 66u, 0u, true, true, 70u);
    const uint8_t label_mode = (display_options & GPSMAP_OPT_LABEL_MASK) >>
                               GPSMAP_OPT_LABEL_SHIFT;
    text[0] = label_mode == 0u ? 'A' : label_mode == 1u ? 'V' :
              label_mode == 2u ? 'R' : '-';
    A->print_inverse(text, 76u, 0u, true, true, 80u);
    for (uint8_t x = 83u; x < 128u; x++) A->status_line[x] = 0u;
    A->draw_battery();
}

bool gpsmap_render_geometry(void)
{
    const int32_t half_width = 64;
    const int32_t half_height = 32;
    const int32_t left = view_x - half_width;
    const int32_t right = view_x + half_width - 1;
    const int32_t top = view_y - half_height;
    const int32_t bottom = view_y + half_height - 1;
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

bool gpsmap_render_geometry_tile(int32_t tile_left, int32_t tile_top,
                                 int32_t screen_left, int32_t screen_top)
{
    return draw_tile(tile_left, tile_top, screen_left, screen_top);
}

void gpsmap_render_finish(void)
{
    status();
    A->blit_status();
    A->blit_full();
}
