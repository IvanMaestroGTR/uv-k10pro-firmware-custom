/* GPS Map v13 lossless Flash bitstream decoder. */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

typedef struct {
    uint32_t address;
    uint16_t bit_length, position, byte_length, cache_base;
    uint8_t cache_size, cache[16];
} reader_t;

static int bit(reader_t *reader)
{
    if (reader->position >= reader->bit_length) return -1;
    const uint16_t byte = reader->position >> 3;
    if (byte < reader->cache_base || byte >= reader->cache_base + reader->cache_size) {
        uint16_t left = reader->byte_length - byte;
        if (left > sizeof(reader->cache)) left = sizeof(reader->cache);
        reader->cache_base = byte;
        reader->cache_size = (uint8_t)left;
        gpsmap_flash_read(reader->address + byte, reader->cache, left);
    }
    const uint8_t value =
        (reader->cache[byte - reader->cache_base] >> (reader->position & 7u)) & 1u;
    reader->position++;
    return value;
}

static bool bits(reader_t *reader, uint8_t count, uint16_t *value)
{
    uint16_t result = 0u;
    for (uint8_t index = 0u; index < count; index++) {
        const int one = bit(reader);
        if (one < 0) return false;
        result |= (uint16_t)one << index;
    }
    *value = result;
    return true;
}

static bool huffman(reader_t *reader, const uint8_t *counts,
                    const uint8_t *ordered, uint8_t *symbol)
{
    uint16_t code = 0u, first = 0u;
    uint8_t previous_count = 0u, offset = 0u;
    for (uint8_t length = 1u; length <= 15u; length++) {
        first = (uint16_t)((first + previous_count) << 1);
        const int one = bit(reader);
        if (one < 0) return false;
        code = (uint16_t)((code << 1) | one);
        const uint8_t count = counts[length];
        if (code >= first && code - first < count) {
            *symbol = ordered[offset + code - first];
            return true;
        }
        offset += count;
        previous_count = count;
    }
    return false;
}

static bool put(uint16_t value)
{
    if (tile_size >= GPS_MAP_VECTOR_TILE_MAX - 1u) return false;
    tile_commands[tile_size++] = (uint8_t)value;
    return true;
}

bool gpsmap_decode_tile(uint32_t tile_index)
{
    const level_t *const map = &levels[level];
    const uint32_t count = (uint32_t)map->columns * map->rows;
    if (tile_index >= count) return false;
    const uint64_t qr = A->uidivmod(tile_index, map->columns);
    const uint16_t row = (uint16_t)(uint32_t)qr;
    const uint16_t column = (uint16_t)(uint32_t)(qr >> 32);
    if (row >= map->rows || column >= map->columns) return false;

    const uint32_t base = GPS_MAP_HEADER_ADDRESS + map->data_offset;
    const uint32_t directory_size = (uint32_t)map->rows * 4u + count * 2u;
    uint8_t index_bytes[16];
    gpsmap_flash_read(base + (uint32_t)row * 4u, index_bytes, 4u);
    const uint32_t row_start = get32(index_bytes);
    gpsmap_flash_read(base + (uint32_t)map->rows * 4u + tile_index * 2u,
                      index_bytes, 2u);
    const uint16_t bit_length = get16(index_bytes);
    uint32_t start = row_start;
    uint16_t before = 0u;
    while (before < column) {
        uint8_t batch = (uint8_t)(column - before);
        if (batch > 8u) batch = 8u;
        const uint32_t first = (uint32_t)row * map->columns + before;
        gpsmap_flash_read(base + (uint32_t)map->rows * 4u + first * 2u,
                          index_bytes, (uint16_t)batch * 2u);
        for (uint8_t index = 0u; index < batch; index++)
            start += ((uint32_t)get16(index_bytes + index * 2u) + 7u) >> 3;
        before += batch;
    }
    uint32_t row_end = map->data_end - map->data_offset;
    if (row + 1u < map->rows) {
        gpsmap_flash_read(base + (uint32_t)(row + 1u) * 4u, index_bytes, 4u);
        row_end = get32(index_bytes);
    }
    const uint16_t byte_length = (uint16_t)((bit_length + 7u) >> 3);
    if (row_start < directory_size || start < row_start || start + byte_length > row_end ||
        row_end > map->data_end - map->data_offset) return false;

    reader_t reader;
    reader.address = base + start;
    reader.bit_length = bit_length;
    reader.position = 0u;
    reader.byte_length = byte_length;
    reader.cache_base = 0xffffu;
    reader.cache_size = 0u;
    tile_size = 0u;
    tile_layers = 0u;
    while (reader.position < reader.bit_length) {
        uint8_t op;
        if (!huffman(&reader, opcode_length_counts, opcode_symbols, &op)) return false;
        if (op <= GPSMAP_OP_MAJOR ||
            (op >= GPSMAP_OP_POLYLINE_BASE && op <= GPSMAP_OP_POLYLINE_LAST))
            tile_layers |= GPSMAP_LAYER_GEOMETRY;
        else if (op == GPSMAP_OP_BUILDING || op == GPSMAP_OP_BUILDING_DELTA ||
                 op == GPSMAP_OP_WATER_AREA)
            tile_layers |= GPSMAP_LAYER_BACKGROUND;
        else
            tile_layers |= GPSMAP_LAYER_OVERLAY;
        if (op <= GPSMAP_OP_MAJOR) {
            uint16_t x0, y0, x1, y1;
            if (!bits(&reader, 7u, &x0) || !bits(&reader, 6u, &y0) ||
                !bits(&reader, 7u, &x1) || !bits(&reader, 6u, &y1) ||
                !put(op) || !put(x0) || !put(y0) || !put(x1) || !put(y1)) return false;
            continue;
        }
        if (op == GPSMAP_OP_BUILDING || op == GPSMAP_OP_WATER_AREA) {
            uint8_t points;
            if (!huffman(&reader, point_count_length_counts, point_count_symbols, &points) ||
                points < 3u || points > GPSMAP_POLYGON_POINTS_MAX || !put(op) || !put(points))
                return false;
            for (uint8_t index = 0u; index < points; index++) {
                uint16_t x, y;
                if (!bits(&reader, 7u, &x) || !bits(&reader, 6u, &y) || !put(x) || !put(y))
                    return false;
            }
            continue;
        }
        if (op == GPSMAP_OP_BUILDING_DELTA ||
            (op >= GPSMAP_OP_POLYLINE_BASE && op <= GPSMAP_OP_POLYLINE_LAST)) {
            uint8_t points;
            uint16_t first_x, first_y;
            if (!huffman(&reader, point_count_length_counts, point_count_symbols, &points) ||
                points < (op == GPSMAP_OP_BUILDING_DELTA ? 3u : 2u) ||
                points > (op == GPSMAP_OP_BUILDING_DELTA ? GPSMAP_POLYGON_POINTS_MAX :
                                                           GPSMAP_POLYLINE_POINTS_MAX) ||
                !bits(&reader, 7u, &first_x) || !bits(&reader, 6u, &first_y) ||
                !put(op) || !put(points) || !put(first_x) || !put(first_y)) return false;
            int16_t x = (int16_t)first_x, y = (int16_t)first_y;
            for (uint8_t index = 1u; index < points; index++) {
                uint16_t kind, a, b;
                if (!bits(&reader, 2u, &kind)) return false;
                int16_t next_x, next_y;
                if (kind < 3u) {
                    const uint8_t width = kind == 0u ? 3u : kind == 1u ? 4u : 6u;
                    const int16_t bias = kind == 0u ? 3 : kind == 1u ? 7 : 31;
                    if (!bits(&reader, width, &a) || !bits(&reader, width, &b) ||
                        a > (uint16_t)(bias * 2) || b > (uint16_t)(bias * 2)) return false;
                    next_x = x + (int16_t)a - bias;
                    next_y = y + (int16_t)b - bias;
                } else {
                    if (!bits(&reader, 7u, &a) || !bits(&reader, 6u, &b)) return false;
                    next_x = (int16_t)a;
                    next_y = (int16_t)b;
                }
                if (next_x < 0 || next_x > 127 || next_y < 0 || next_y > 63) return false;
                if (kind <= 1u) {
                    if (!put((uint16_t)(next_x - x + 7) * 16u +
                             (uint16_t)(next_y - y + 7))) return false;
                } else if (!put(GPSMAP_POLYLINE_ESCAPE) || !put((uint16_t)next_x) ||
                           !put((uint16_t)next_y)) return false;
                x = next_x;
                y = next_y;
            }
            continue;
        }
        if (op == GPSMAP_OP_POI) {
            uint16_t type, x, y;
            if (!bits(&reader, 3u, &type) || type >= 6u || !bits(&reader, 7u, &x) ||
                !bits(&reader, 6u, &y) || !put(op) || !put(type + 1u) || !put(x) || !put(y))
                return false;
            continue;
        }
        if (op == GPSMAP_OP_LABEL_ROAD_REF || op == GPSMAP_OP_LABEL_PLACE_REF) {
            uint16_t id, x, y;
            if (!bits(&reader, dictionary_id_bits, &id) || id >= dictionary_count ||
                !bits(&reader, 7u, &x) || !bits(&reader, 6u, &y) || !put(op) ||
                !put(id & 0xffu) || !put(id >> 8) || !put(x) || !put(y)) return false;
            continue;
        }
        if (op == 19u || op == 20u) {
            uint16_t encoded_length, x, y;
            if (!bits(&reader, 4u, &encoded_length) || !bits(&reader, 7u, &x) ||
                !bits(&reader, 6u, &y)) return false;
            const uint8_t length = (uint8_t)encoded_length + 1u;
            if (!put((op == 19u ? GPSMAP_LABEL_ROAD_BASE : GPSMAP_LABEL_PLACE_BASE) + length) ||
                !put(x) || !put(y)) return false;
            for (uint8_t index = 0u; index < length; index++) {
                uint16_t code;
                if (!bits(&reader, 6u, &code)) return false;
                const uint8_t value = gpsmap_character(code);
                if (!value || !put(value)) return false;
            }
            continue;
        }
        return false;
    }
    if (tile_size >= GPS_MAP_VECTOR_TILE_MAX) return false;
    tile_commands[tile_size++] = 0u;
    return true;
}
