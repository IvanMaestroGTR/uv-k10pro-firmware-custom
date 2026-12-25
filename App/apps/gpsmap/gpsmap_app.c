/* Copyright 2026 Armel F4HWN — Apache-2.0
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"
#include "gpsmap_assets.h"

#define INPUT_TICK_MS       20u
#define NAV_REPEAT_DELAY_MS 280u
#define NAV_REPEAT_MS        60u
#define MARKER_BLINK_MS     800u
#define MAX_METERS_PER_PIXEL 1000u

const app_api_t *A;
level_t levels[GPS_MAP_LEVEL_COUNT_MAX];
uint16_t columns, rows;
int32_t view_x, view_y;
uint8_t level, level_count;
uint8_t display_options;
uint16_t dictionary_size;
uint16_t dictionary_count;
uint8_t opcode_symbols[GPS_MAP_OPCODE_SYMBOLS];
uint8_t point_count_symbols[GPS_MAP_POINT_COUNT_SYMBOLS];
uint8_t opcode_length_counts[16];
uint8_t point_count_length_counts[16];
uint8_t dictionary_id_bits;
uint8_t tile_commands[GPS_MAP_VECTOR_TILE_MAX];
uint16_t tile_size;
uint8_t tile_layers;
int32_t trail_lat[GPSMAP_TRAIL_POINTS], trail_lon[GPSMAP_TRAIL_POINTS];
uint8_t trail_count, trail_head;

/* Keep any division GCC may introduce on the resident API helpers. This is
 * the same ABI bridge used by the larger overlay apps and prevents libgcc's
 * Cortex-M0 division routines from entering the 4 KiB overlay. */
__attribute__((noinline))
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) { return A->uidivmod(n, d); }
uint64_t __aeabi_uidiv(uint32_t n, uint32_t d)
    __attribute__((alias("__aeabi_uidivmod")));
__attribute__((noinline))
uint64_t __aeabi_idivmod(int32_t n, int32_t d) { return A->idivmod(n, d); }
uint64_t __aeabi_idiv(int32_t n, int32_t d)
    __attribute__((alias("__aeabi_idivmod")));

__attribute__((noinline))
static void asset(uint16_t offset, void *buffer, uint16_t size)
{
    A->asset_read(offset, buffer, size);
}

/* Small resident helpers keep the decoder leaf comfortably below its window
 * without duplicating the indirect API access or character conversion. */
__attribute__((noinline))
void gpsmap_flash_read(uint32_t address, void *buffer, uint16_t size)
{
    A->sys_storage_read(address, buffer, size);
}

__attribute__((noinline))
uint8_t gpsmap_character(uint16_t code)
{
    if (!code) return ' ';
    if (code <= 26u) return (uint8_t)('A' + code - 1u);
    if (code <= 36u) return (uint8_t)('0' + code - 27u);
    if (code == 37u) return '\'';
    if (code == 38u) return '-';
    if (code == 39u) return '.';
    if (code == 40u) return '/';
    return 0u;
}

#if 0 /* The shared v13 decoder is compiled as leaf6. */
static uint16_t packed16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t packed32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

typedef struct {
    uint32_t address;
    uint16_t bit_length, position, byte_length, cache_base;
    uint8_t cache_size;
    uint8_t cache[16];
} bit_reader_t;

static bool read_bit(bit_reader_t *reader, uint8_t *value)
{
    if (reader->position >= reader->bit_length) return false;
    const uint16_t byte = reader->position >> 3;
    if (byte < reader->cache_base || byte >= reader->cache_base + reader->cache_size) {
        uint16_t left = reader->byte_length - byte;
        if (left > sizeof(reader->cache)) left = sizeof(reader->cache);
        reader->cache_base = byte;
        reader->cache_size = (uint8_t)left;
        A->sys_storage_read(reader->address + byte, reader->cache, left);
    }
    *value = (reader->cache[byte - reader->cache_base] >> (reader->position & 7u)) & 1u;
    reader->position++;
    return true;
}

static bool read_bits(bit_reader_t *reader, uint8_t count, uint16_t *value)
{
    uint16_t result = 0u;
    for (uint8_t bit = 0u; bit < count; bit++) {
        uint8_t one;
        if (!read_bit(reader, &one)) return false;
        result |= (uint16_t)one << bit;
    }
    *value = result;
    return true;
}

static bool read_huffman(bit_reader_t *reader, const uint8_t *lengths,
                         uint8_t symbols, uint8_t first_symbol, uint8_t *symbol)
{
    uint16_t code = 0u, first = 0u;
    uint8_t previous_count = 0u;
    for (uint8_t length = 1u; length <= 15u; length++) {
        first = (uint16_t)((first + previous_count) << 1);
        uint8_t bit;
        if (!read_bit(reader, &bit)) return false;
        code = (uint16_t)((code << 1) | bit);
        uint8_t count = 0u;
        for (uint8_t index = 0u; index < symbols; index++)
            if (lengths[index] == length) count++;
        if (code >= first && code - first < count) {
            uint8_t wanted = (uint8_t)(code - first);
            for (uint8_t index = 0u; index < symbols; index++) {
                if (lengths[index] != length) continue;
                if (!wanted--) {
                    *symbol = (uint8_t)(first_symbol + index);
                    return true;
                }
            }
        }
        previous_count = count;
    }
    return false;
}

static bool command_byte(uint8_t *commands, uint16_t *size, uint16_t value)
{
    if (*size >= GPS_MAP_VECTOR_TILE_MAX - 1u) return false;
    commands[(*size)++] = (uint8_t)value;
    return true;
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

bool gpsmap_load_tile(uint32_t tile_index, uint8_t *commands, uint16_t *size)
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
    uint8_t bytes[16];
    A->sys_storage_read(base + (uint32_t)row * 4u, bytes, 4u);
    const uint32_t row_start = packed32(bytes);
    A->sys_storage_read(base + (uint32_t)map->rows * 4u + tile_index * 2u, bytes, 2u);
    const uint16_t bit_length = packed16(bytes);
    uint32_t start = row_start;
    uint16_t before = 0u;
    while (before < column) {
        uint8_t batch = (uint8_t)(column - before);
        if (batch > 8u) batch = 8u;
        const uint32_t first = (uint32_t)row * map->columns + before;
        A->sys_storage_read(base + (uint32_t)map->rows * 4u + first * 2u,
                            bytes, (uint16_t)batch * 2u);
        for (uint8_t index = 0u; index < batch; index++)
            start += ((uint32_t)packed16(bytes + index * 2u) + 7u) >> 3;
        before += batch;
    }
    uint32_t row_end = map->data_end - map->data_offset;
    if (row + 1u < map->rows) {
        A->sys_storage_read(base + (uint32_t)(row + 1u) * 4u, bytes, 4u);
        row_end = packed32(bytes);
    }
    const uint16_t byte_length = (uint16_t)((bit_length + 7u) >> 3);
    if (row_start < directory_size || start < row_start || start + byte_length > row_end ||
        row_end > map->data_end - map->data_offset) return false;

    bit_reader_t reader = {
        .address = base + start,
        .bit_length = bit_length,
        .position = 0u,
        .byte_length = byte_length,
        .cache_base = 0xffffu,
        .cache_size = 0u
    };
    *size = 0u;
    while (reader.position < reader.bit_length) {
        uint8_t op;
        if (!read_huffman(&reader, opcode_lengths, GPS_MAP_OPCODE_SYMBOLS, 1u, &op))
            return false;
        if (op <= GPSMAP_OP_MAJOR) {
            uint16_t x0, y0, x1, y1;
            if (!read_bits(&reader, 7u, &x0) || !read_bits(&reader, 6u, &y0) ||
                !read_bits(&reader, 7u, &x1) || !read_bits(&reader, 6u, &y1) ||
                !command_byte(commands, size, op) || !command_byte(commands, size, x0) ||
                !command_byte(commands, size, y0) || !command_byte(commands, size, x1) ||
                !command_byte(commands, size, y1)) return false;
            continue;
        }
        if (op == GPSMAP_OP_BUILDING || op == GPSMAP_OP_WATER_AREA) {
            uint8_t points;
            if (!read_huffman(&reader, point_count_lengths, GPS_MAP_POINT_COUNT_SYMBOLS,
                              GPS_MAP_POINT_COUNT_MIN, &points) ||
                points < 3u || points > GPSMAP_POLYGON_POINTS_MAX ||
                !command_byte(commands, size, op) || !command_byte(commands, size, points))
                return false;
            for (uint8_t index = 0u; index < points; index++) {
                uint16_t x, y;
                if (!read_bits(&reader, 7u, &x) || !read_bits(&reader, 6u, &y) ||
                    !command_byte(commands, size, x) || !command_byte(commands, size, y))
                    return false;
            }
            continue;
        }
        if (op == GPSMAP_OP_BUILDING_DELTA ||
            (op >= GPSMAP_OP_POLYLINE_BASE && op <= GPSMAP_OP_POLYLINE_LAST)) {
            uint8_t points;
            uint16_t first_x, first_y;
            if (!read_huffman(&reader, point_count_lengths, GPS_MAP_POINT_COUNT_SYMBOLS,
                              GPS_MAP_POINT_COUNT_MIN, &points) ||
                points < (op == GPSMAP_OP_BUILDING_DELTA ? 3u : 2u) ||
                points > (op == GPSMAP_OP_BUILDING_DELTA ? GPSMAP_POLYGON_POINTS_MAX :
                                                            GPSMAP_POLYLINE_POINTS_MAX) ||
                !read_bits(&reader, 7u, &first_x) || !read_bits(&reader, 6u, &first_y) ||
                !command_byte(commands, size, op) || !command_byte(commands, size, points) ||
                !command_byte(commands, size, first_x) || !command_byte(commands, size, first_y))
                return false;
            int16_t x = (int16_t)first_x, y = (int16_t)first_y;
            for (uint8_t index = 1u; index < points; index++) {
                uint16_t kind, dx_value, dy_value;
                if (!read_bits(&reader, 2u, &kind)) return false;
                int16_t next_x, next_y;
                if (kind < 3u) {
                    const uint8_t field = kind == 0u ? 3u : kind == 1u ? 4u : 6u;
                    const int16_t bias = kind == 0u ? 3 : kind == 1u ? 7 : 31;
                    if (!read_bits(&reader, field, &dx_value) ||
                        !read_bits(&reader, field, &dy_value) ||
                        dx_value > (uint16_t)(bias * 2) || dy_value > (uint16_t)(bias * 2))
                        return false;
                    next_x = x + (int16_t)dx_value - bias;
                    next_y = y + (int16_t)dy_value - bias;
                } else {
                    if (!read_bits(&reader, 7u, &dx_value) || !read_bits(&reader, 6u, &dy_value))
                        return false;
                    next_x = (int16_t)dx_value;
                    next_y = (int16_t)dy_value;
                }
                if (next_x < 0 || next_x > 127 || next_y < 0 || next_y > 63) return false;
                if (kind <= 1u) {
                    if (!command_byte(commands, size,
                        (uint16_t)(next_x - x + 7) * 16u + (uint16_t)(next_y - y + 7)))
                        return false;
                } else if (!command_byte(commands, size, GPSMAP_POLYLINE_ESCAPE) ||
                           !command_byte(commands, size, (uint16_t)next_x) ||
                           !command_byte(commands, size, (uint16_t)next_y)) return false;
                x = next_x;
                y = next_y;
            }
            continue;
        }
        if (op == GPSMAP_OP_POI) {
            uint16_t type, x, y;
            if (!read_bits(&reader, 3u, &type) || type >= 6u ||
                !read_bits(&reader, 7u, &x) || !read_bits(&reader, 6u, &y) ||
                !command_byte(commands, size, op) || !command_byte(commands, size, type + 1u) ||
                !command_byte(commands, size, x) || !command_byte(commands, size, y)) return false;
            continue;
        }
        if (op == GPSMAP_OP_LABEL_ROAD_REF || op == GPSMAP_OP_LABEL_PLACE_REF) {
            uint16_t id, x, y;
            if (!read_bits(&reader, dictionary_id_bits, &id) || id >= dictionary_count ||
                !read_bits(&reader, 7u, &x) || !read_bits(&reader, 6u, &y) ||
                !command_byte(commands, size, op) || !command_byte(commands, size, id & 0xffu) ||
                !command_byte(commands, size, id >> 8) || !command_byte(commands, size, x) ||
                !command_byte(commands, size, y)) return false;
            continue;
        }
        if (op == 19u || op == 20u) {
            uint16_t encoded_length, x, y;
            if (!read_bits(&reader, 4u, &encoded_length) ||
                !read_bits(&reader, 7u, &x) || !read_bits(&reader, 6u, &y)) return false;
            const uint8_t length = (uint8_t)encoded_length + 1u;
            const uint8_t old_op = (uint8_t)((op == 19u ? GPSMAP_LABEL_ROAD_BASE :
                                                         GPSMAP_LABEL_PLACE_BASE) + length);
            if (!command_byte(commands, size, old_op) || !command_byte(commands, size, x) ||
                !command_byte(commands, size, y)) return false;
            for (uint8_t index = 0u; index < length; index++) {
                uint16_t code;
                if (!read_bits(&reader, 6u, &code)) return false;
                const char character = packed_character((uint8_t)code);
                if (!character || !command_byte(commands, size, (uint8_t)character)) return false;
            }
            continue;
        }
        return false;
    }
    if (*size >= GPS_MAP_VECTOR_TILE_MAX) return false;
    commands[(*size)++] = 0u;
    return true;
}

bool gpsmap_dictionary_label(uint16_t id, char *text, uint8_t *length)
{
    if (!dictionary_size || id >= dictionary_count) return false;
    uint8_t offsets[4];
    A->sys_storage_read(GPS_MAP_TILE_ADDRESS + 2u + (uint32_t)id * 2u, offsets, 4u);
    const uint16_t start = packed16(offsets), end = packed16(offsets + 2u);
    if (end <= start || end - start > GPSMAP_LABEL_LENGTH_MAX) return false;
    const uint32_t text_offset = 2u + ((uint32_t)dictionary_count + 1u) * 2u;
    const uint32_t first_bit = (uint32_t)start * 6u;
    const uint8_t shift = (uint8_t)(first_bit & 7u);
    const uint8_t bytes_needed = (uint8_t)((shift + (uint32_t)(end - start) * 6u + 7u) >> 3);
    uint8_t packed[13];
    if (bytes_needed > sizeof(packed)) return false;
    A->sys_storage_read(GPS_MAP_TILE_ADDRESS + text_offset + (first_bit >> 3),
                        packed, bytes_needed);
    *length = (uint8_t)(end - start);
    for (uint8_t index = 0u; index < *length; index++) {
        const uint16_t bit = shift + (uint16_t)index * 6u;
        uint16_t value = packed[bit >> 3] >> (bit & 7u);
        if ((bit & 7u) > 2u) value |= (uint16_t)packed[(bit >> 3) + 1u] << (8u - (bit & 7u));
        const char character = packed_character((uint8_t)(value & 0x3fu));
        if (!character) return false;
        text[index] = character;
    }
    text[*length] = 0;
    return true;
}
#endif

#if 0 /* v12 header loading lives in leaf5 to keep a generous resident margin. */
static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint16_t size)
{
    while (size--) {
        crc ^= *data++;
        for (uint8_t bit = 0u; bit < 8u; bit++)
            crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return crc;
}

static int32_t map_position(int32_t value, int32_t minimum, int32_t maximum,
                            uint32_t pixels);

static bool load_map(void)
{
    uint8_t header[GPS_MAP_HEADER_SIZE];
    A->sys_storage_read(GPS_MAP_HEADER_ADDRESS, header, sizeof(header));
    const uint32_t header_crc = get32(header + 40u);
    header[40] = header[41] = header[42] = header[43] = 0u;
    const uint32_t payload_size = get32(header + 68u);
    const uint32_t payload_end = GPS_MAP_SECTOR_SIZE + payload_size;
    const uint16_t stored_level_count = get16(header + 72u);
    dictionary_size = get16(header + 74u);
    if (get32(header) != GPS_MAP_MAGIC || get16(header + 4u) != GPS_MAP_FORMAT_VERSION ||
        get16(header + 6u) != GPS_MAP_HEADER_SIZE ||
        (get32(header + 8u) & GPS_MAP_COMMITTED) == 0u ||
        stored_level_count == 0u || stored_level_count > GPS_MAP_LEVEL_COUNT_MAX ||
        get16(header + 22u) != 128u || get16(header + 24u) != 64u ||
        get16(header + 26u) != GPS_MAP_FORMAT_VECTOR_COMMANDS ||
        get32(header + 28u) != GPS_MAP_SECTOR_SIZE ||
        get32(header + 32u) != GPS_MAP_VECTOR_TILE_MAX ||
        get16(header + 76u) != GPS_MAP_LEVELS_OFFSET ||
        get16(header + 78u) != GPS_MAP_LEVEL_SIZE ||
        payload_size == 0u || payload_size > GPS_MAP_REGION_SIZE - GPS_MAP_SECTOR_SIZE ||
        (dictionary_size && dictionary_size < 4u) ||
        dictionary_size > payload_size ||
        (crc32_update(0xffffffffu, header, sizeof(header)) ^ 0xffffffffu) != header_crc)
        return false;

    level_count = (uint8_t)stored_level_count;
    const int32_t home_lat = (int32_t)get32(header + 12u);
    const int32_t home_lon = (int32_t)get32(header + 16u);
    uint32_t total_tiles = 0u;
    for (uint8_t index = 0u; index < level_count; index++) {
        const uint8_t *record = header + GPS_MAP_LEVELS_OFFSET + index * GPS_MAP_LEVEL_SIZE;
        level_t *const map = &levels[index];
        map->meters_per_pixel = get16(record);
        map->columns = get16(record + 2u);
        map->rows = get16(record + 4u);
        const uint16_t compression = get16(record + 6u);
        map->data_offset = get32(record + 8u);
        const uint32_t count = get32(record + 12u);
        const int32_t north = (int32_t)get32(record + 16u);
        const int32_t west = (int32_t)get32(record + 20u);
        const int32_t south = (int32_t)get32(record + 24u);
        const int32_t east = (int32_t)get32(record + 28u);
        if (!map->meters_per_pixel || map->meters_per_pixel > MAX_METERS_PER_PIXEL ||
            (index > 0u && map->meters_per_pixel <= levels[index - 1u].meters_per_pixel) ||
            !map->columns || !map->rows ||
            compression != GPS_MAP_COMPRESSION_VECTOR_COMMANDS ||
            map->data_offset < GPS_MAP_SECTOR_SIZE || map->data_offset >= payload_end ||
            (index == 0u && map->data_offset != GPS_MAP_SECTOR_SIZE + dictionary_size) ||
            (index > 0u && map->data_offset <= levels[index - 1u].data_offset) ||
            count != (uint32_t)map->columns * map->rows ||
            count > (GPS_MAP_REGION_SIZE - GPS_MAP_SECTOR_SIZE - 4u) / 5u ||
            north <= south || east <= west)
            return false;
        map->north = north;
        map->west = west;
        map->south = south;
        map->east = east;
        map->home_x = map_position(home_lon, west, east,
                                   (uint32_t)map->columns * 128u);
        map->home_y = (int32_t)map->rows * 64 - 1 -
                      map_position(home_lat, south, north,
                                   (uint32_t)map->rows * 64u);
        total_tiles += count;
    }
    for (uint8_t index = 0u; index < level_count; index++) {
        level_t *const map = &levels[index];
        map->data_end = index + 1u < level_count ? levels[index + 1u].data_offset : payload_end;
        const uint32_t count = (uint32_t)map->columns * map->rows;
        const uint32_t minimum_size = (count + 1u) * 4u + count;
        if (map->data_end <= map->data_offset ||
            map->data_end - map->data_offset < minimum_size)
            return false;
    }
    if (get32(header + 64u) != total_tiles ||
        get16(header + 20u) != levels[0].meters_per_pixel ||
        get16(header + 44u) != levels[0].columns || get16(header + 46u) != levels[0].rows)
        return false;
    level = 0u;
    columns = levels[0].columns;
    rows = levels[0].rows;
    view_x = (int32_t)columns * 64;
    view_y = (int32_t)rows * 32;
    return true;
}
#endif

#if 0 /* The v7 bitmap renderer is kept out of the v8 binary. */
static bool load_tile_page(uint32_t tile_index, uint8_t page)
{
    const level_t *const map = &levels[level];
    const uint32_t count = (uint32_t)map->columns * map->rows;
    const uint32_t directory_size = (count + 1u) * 4u;
    uint8_t offsets[8];
    uint8_t descriptors[GPS_MAP_PAGES_PER_TILE];
    if (tile_index >= count || page >= GPS_MAP_PAGES_PER_TILE) return false;
    const uint32_t base = GPS_MAP_HEADER_ADDRESS + map->data_offset;
    A->sys_storage_read(base + tile_index * 4u, offsets, sizeof(offsets));
    const uint32_t start = get32(offsets);
    const uint32_t end = get32(offsets + 4u);
    if (start < directory_size || end <= start || end > map->data_end - map->data_offset)
        return false;
    A->sys_storage_read(base + start, descriptors, sizeof(descriptors));
    uint16_t stored_size = 0u;
    uint16_t page_offset = 0u;
    for (uint8_t index = 0u; index < GPS_MAP_PAGES_PER_TILE; index++) {
        const uint8_t descriptor = descriptors[index];
        const uint8_t size = descriptor == GPS_MAP_PAGE_DESCRIPTOR_RAW
            ? GPS_MAP_PAGE_SIZE
            : descriptor > GPS_MAP_PAGE_DESCRIPTOR_RAW
            ? descriptor - GPS_MAP_PAGE_DESCRIPTOR_BIT_RUN
            : descriptor;
        if (index < page) page_offset += size;
        stored_size += size;
    }
    if (end - start != GPS_MAP_PAGES_PER_TILE + stored_size) return false;
    const uint8_t descriptor = descriptors[page];
    const uint8_t size = descriptor == GPS_MAP_PAGE_DESCRIPTOR_RAW
        ? GPS_MAP_PAGE_SIZE
        : descriptor > GPS_MAP_PAGE_DESCRIPTOR_RAW
        ? descriptor - GPS_MAP_PAGE_DESCRIPTOR_BIT_RUN
        : descriptor;
    const uint32_t address = base + start + GPS_MAP_PAGES_PER_TILE + page_offset;
    if (descriptor == 0u) {
        for (uint8_t index = 0u; index < GPS_MAP_PAGE_SIZE; index++) strip[index] = 0u;
        return true;
    }
    if (descriptor == GPS_MAP_PAGE_DESCRIPTOR_RAW) {
        A->sys_storage_read(address, strip, GPS_MAP_PAGE_SIZE);
        return true;
    }
    A->sys_storage_read(address, packed, size);
    if (descriptor > GPS_MAP_PAGE_DESCRIPTOR_RAW) {
        if (size < 2u || packed[0] > 1u) return false;
        for (uint8_t index = 0u; index < GPS_MAP_PAGE_SIZE; index++) strip[index] = 0u;
        uint16_t input = 1u;
        uint16_t pixel = 0u;
        uint8_t value = packed[0];
        while (input < size && pixel < GPS_MAP_PAGE_SIZE * 8u) {
            uint32_t run = 0u;
            uint8_t shift = 0u;
            uint8_t byte;
            do {
                if (input >= size || shift > 14u) return false;
                byte = packed[input++];
                run |= (uint32_t)(byte & 0x7fu) << shift;
                shift += 7u;
            } while (byte & 0x80u);
            if (!run || pixel + run > GPS_MAP_PAGE_SIZE * 8u) return false;
            if (value) {
                while (run) {
                    const uint8_t row = (uint8_t)(pixel >> 7);
                    const uint8_t column = (uint8_t)(pixel & 0x7fu);
                    uint16_t count = GPS_MAP_PAGE_SIZE - column;
                    if (count > run) count = (uint16_t)run;
                    const uint8_t mask = (uint8_t)(1u << row);
                    for (uint16_t index = 0u; index < count; index++)
                        strip[column + index] |= mask;
                    pixel += count;
                    run -= count;
                }
            } else {
                pixel += (uint16_t)run;
            }
            value ^= 1u;
        }
        return input == size && pixel == GPS_MAP_PAGE_SIZE * 8u;
    }
    uint16_t input = 0u;
    uint16_t output = 0u;
    while (input < size && output < GPS_MAP_PAGE_SIZE) {
        const uint8_t control = packed[input++];
        if (control <= 127u) {
            const uint16_t literal = (uint16_t)control + 1u;
            if (input + literal > size || output + literal > GPS_MAP_PAGE_SIZE) return false;
            for (uint16_t index = 0u; index < literal; index++) strip[output++] = packed[input++];
        } else if (control >= 129u) {
            const uint16_t run = 257u - control;
            if (input >= size || output + run > GPS_MAP_PAGE_SIZE) return false;
            const uint8_t value = packed[input++];
            for (uint16_t index = 0u; index < run; index++) strip[output++] = value;
        } else {
            return false;
        }
    }
    return input == size && output == GPS_MAP_PAGE_SIZE;
}

static bool render_map(void)
{
    char text[TEXT_MAX];
    char zoom_text[7];
    A->display_clear();
    A->status_clear();
    const int32_t left = view_x - 64;
    const int32_t right = view_x + 63;
    const int32_t top = view_y - 32;
    const int32_t bottom = view_y + 31;
    for (uint16_t tile_row = (uint16_t)(top >> 6);
         tile_row <= (uint16_t)(bottom >> 6); tile_row++) {
        const int32_t tile_top = (int32_t)tile_row << 6;
        const uint8_t first_page = (uint8_t)(((top > tile_top ? top : tile_top) - tile_top) >> 3);
        const uint8_t last_page = (uint8_t)(((bottom < tile_top + 63 ? bottom : tile_top + 63) - tile_top) >> 3);
        for (uint16_t tile_column = (uint16_t)(left >> 7);
             tile_column <= (uint16_t)(right >> 7); tile_column++) {
            const int32_t tile_left = (int32_t)tile_column << 7;
            const int32_t x0 = left > tile_left ? left : tile_left;
            const int32_t x1 = right < tile_left + 127 ? right : tile_left + 127;
            const uint16_t count = (uint16_t)(x1 - x0 + 1);
            const uint8_t source_x = (uint8_t)(x0 - tile_left);
            const uint32_t tile_index = (uint32_t)tile_row * columns + tile_column;
            for (uint8_t page = first_page; page <= last_page; page++) {
                if (!load_tile_page(tile_index, page)) return false;
                for (uint8_t bit = 0u; bit < 8u; bit++) {
                    const int32_t sy = tile_top + (int32_t)page * 8 + bit;
                    if (sy < top || sy > bottom) continue;
                    const uint8_t y = (uint8_t)(sy - top);
                    uint8_t *dst = y < 8u ? A->status_line : A->fb[(y >> 3) - 1u];
                    const uint8_t dst_mask = (uint8_t)(1u << (y & 7u));
                    const uint8_t src_mask = (uint8_t)(1u << bit);
                    for (uint16_t x = 0u; x < count; x++)
                        if (strip[source_x + x] & src_mask) dst[x0 - left + x] |= dst_mask;
                }
            }
        }
    }

    /* Clear a small window, then draw the position marker over the map. */
    for (uint8_t x = 60u; x <= 68u; x++) {
        A->fb[2][x] &= 0x0fu;
        A->fb[3][x] &= 0xe0u;
    }
    for (uint8_t x = 61u; x <= 67u; x++) A->fb[3][x] |= 1u;
    A->fb[2][64] |= 0xe0u;
    A->fb[3][64] |= 0x0fu;
    /* print_inverse() XORs its capsule into the existing pixels. Clear only
     * the two capsule footprints first so the map cannot show through them. */
    /* "GPS MAP" (7 tiny characters) ends at x = 30; the zoom capsule after a
     * 3-pixel gap, 1000 m/px as 1km (as leaf0's status pass). */
    for (uint8_t x = 0u; x <= 30u; x++) A->status_line[x] = 0u;
    uint16_t zoom = levels[level].meters_per_pixel;
    const bool km = zoom >= 1000u;
    if (km) zoom = (uint16_t)(uint32_t)A->uidivmod(zoom, 1000u);
    char digits[5];
    uint8_t digit_count = 0u;
    do {
        const uint64_t qr = A->uidivmod(zoom, 10u);
        digits[digit_count++] = (char)('0' + (uint32_t)(qr >> 32));
        zoom = (uint16_t)(uint32_t)qr;
    } while (zoom);
    for (uint8_t i = 0u; i < digit_count; i++)
        zoom_text[i] = digits[digit_count - 1u - i];
    uint8_t zoom_len = digit_count;
    if (km) zoom_text[zoom_len++] = 'k';
    zoom_text[zoom_len++] = 'm';
    zoom_text[zoom_len] = 0;
    const uint8_t zoom_end = (uint8_t)(36u + zoom_len * 4u);
    for (uint8_t x = 34u; x <= zoom_end; x++) A->status_line[x] = 0u;
    asset(T_TITLE, text, T_TITLE_LEN);
    A->print_inverse(text, 2u, 0u, true, true, 30u);
    A->print_inverse(zoom_text, 36u, 0u, true, true, zoom_end);
    /* The resident may add a four-character voltage/percentage before the
     * 17-pixel icon. Clear its maximum footprint so neither can mix with map. */
    for (uint8_t x = 83u; x < 128u; x++) A->status_line[x] = 0u;
    A->draw_battery();
    A->blit_status();
    A->blit_full();
    return true;
}
#endif

/* Decode each visible tile once. Rendering bottom-right to top-left keeps the
 * usual rightward/downward label spill above the neighbouring tile that was
 * already drawn, while avoiding the former three complete decoding passes. */
static bool render_tiles(int32_t left, int32_t top)
{
    const int32_t right = left + 127;
    const int32_t bottom = top + 63;
    const uint16_t first_row = (uint16_t)(top >> 6);
    const uint16_t last_row = (uint16_t)(bottom >> 6);
    const uint16_t first_column = (uint16_t)(left >> 7);
    const uint16_t last_column = (uint16_t)(right >> 7);
    for (uint16_t row = last_row;; row--) {
        const int32_t tile_top = (int32_t)row << 6;
        for (uint16_t column = last_column;; column--) {
            const int32_t tile_left = (int32_t)column << 7;
            if (!A->leaf_load(GPSMAP_LEAF_DECODER) ||
                !gpsmap_decode_tile((uint32_t)row * columns + column)) return false;
            if ((tile_layers & GPSMAP_LAYER_BACKGROUND) &&
                (!A->leaf_load(GPSMAP_LEAF_BUILDINGS) ||
                 !gpsmap_render_buildings_tile(tile_left, tile_top, left, top))) return false;
            if ((tile_layers & GPSMAP_LAYER_GEOMETRY) &&
                (!A->leaf_load(GPSMAP_LEAF_RENDER) ||
                 !gpsmap_render_geometry_tile(tile_left, tile_top, left, top))) return false;
            if ((tile_layers & GPSMAP_LAYER_OVERLAY) &&
                (!A->leaf_load(GPSMAP_LEAF_OVERLAY) ||
                 !gpsmap_render_overlay_tile(tile_left, tile_top, left, top))) return false;
            if (column == first_column) break;
        }
        if (row == first_row) break;
    }
    return true;
}

static bool render_map(void)
{
    const int32_t left = view_x - 64, top = view_y - 32;
    A->display_clear();
    A->status_clear();
    return render_tiles(left, top) &&
           A->leaf_load(GPSMAP_LEAF_TRAIL) && (gpsmap_render_trail(), true) &&
           A->leaf_load(GPSMAP_LEAF_RENDER) && (gpsmap_render_finish(), true);
}

/* Return a pixel position without pulling 64-bit division code into the app. */
#if 0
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
#endif

static bool navigate(uint8_t key, bool reverse)
{
    return A->leaf_load(GPSMAP_LEAF_NAVIGATION) && gpsmap_navigate(key, reverse);
}

static void show_error(void)
{
    char text[TEXT_MAX];
    A->display_clear();
    A->status_clear();
    asset(T_TITLE, text, T_TITLE_LEN);
    A->print_inverse(text, 2u, 0u, true, true, 30u);
    asset(T_NO_MAP, text, T_NO_MAP_LEN);
    A->print_bold(text, 0u, 127u, 2u);
    A->draw_battery();
}

static void display_error(void)
{
    show_error();
    A->blit_status();
    A->blit_full();
}

__attribute__((section(".text.entry"), used))
void app_main(const app_api_t *api)
{
    A = api;
    display_options = GPSMAP_OPT_BUILDINGS;
    trail_count = trail_head = 0u;
    A->backlight_on();
    A->battery_sample();
    bool loaded = A->leaf_load(GPSMAP_LEAF_LOADER) && gpsmap_load_map();
    if (loaded) loaded = render_map();
    if (!loaded) display_error();

    uint8_t previous = APP_KEY_INVALID;
    uint8_t battery_ticks = 0u;
    uint8_t marker_ticks = 0u;
    uint16_t repeat_ms = 0u;
    uint8_t follow_ticks = 0u;
    bool f_armed = false;
    for (;;) {
        const uint8_t key = A->get_key();
        /* 1-9 except 5: straight and diagonal scrolling keys repeat. */
        const bool scroll = key >= APP_KEY_1 && key <= APP_KEY_9 && key != APP_KEY_5;
        if (key == APP_KEY_INVALID) {
            repeat_ms = 0u;
        } else if (key != previous) {
            if (key == APP_KEY_EXIT || key == APP_KEY_K10_SIDE3) return;
            if (key == APP_KEY_F) {
                f_armed = !f_armed;
                repeat_ms = 0u;
            } else {
                const bool reverse = f_armed;
                f_armed = false;
                if (loaded && navigate(key, reverse) && !render_map()) {
                    loaded = false;
                    display_error();
                }
                repeat_ms = scroll ? NAV_REPEAT_DELAY_MS : 0u;
            }
        } else if (loaded && scroll) {
            if (repeat_ms > INPUT_TICK_MS)
                repeat_ms -= INPUT_TICK_MS;
            else {
                navigate(key, false);
                if (!render_map()) {
                    loaded = false;
                    display_error();
                }
                repeat_ms = NAV_REPEAT_MS;
            }
        }
        previous = key;
        if (loaded && (display_options & GPSMAP_OPT_FOLLOW) &&
            ++follow_ticks >= (1000u / INPUT_TICK_MS)) {
            follow_ticks = 0u;
            if (A->leaf_load(GPSMAP_LEAF_NAVIGATION) && gpsmap_follow() && !render_map()) {
                loaded = false;
                display_error();
            }
        }
        if (++battery_ticks >= 250u) {
            battery_ticks = 0u;
            A->battery_sample();
            A->draw_battery();
            A->blit_status();
        }
        if (loaded && ++marker_ticks >= (MARKER_BLINK_MS / INPUT_TICK_MS)) {
            marker_ticks = 0u;
            if (A->leaf_load(GPSMAP_LEAF_TRAIL)) gpsmap_toggle_marker();
        }
        A->backlight_update();
        A->delay_ms(INPUT_TICK_MS);
    }
}
