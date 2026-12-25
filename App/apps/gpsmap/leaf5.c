/* GPS Map v13 loader leaf: validate the bit tables, dictionary and levels. */
#include <stdint.h>
#include <stdbool.h>
#include "gpsmap_app.h"

#define MAX_METERS_PER_PIXEL 1000u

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

static uint8_t bits_for_count(uint16_t count)
{
    uint8_t bits = 1u;
    uint16_t limit = 2u;
    while (count > limit && bits < 16u) { bits++; limit <<= 1; }
    return bits;
}

/* Validate a canonical Huffman table once, then replace the code lengths with
 * symbols ordered by length. The decoder can thereafter use one count lookup
 * per bit instead of rescanning every symbol. */
static bool prepare_codebook(const uint8_t *lengths, uint8_t symbols,
                             uint8_t first_symbol, uint8_t *counts,
                             uint8_t *ordered)
{
    int32_t slots = 1;
    for (uint8_t length = 1u; length <= 15u; length++) {
        slots <<= 1;
        uint8_t count = 0u;
        for (uint8_t index = 0u; index < symbols; index++)
            if (lengths[index] == length) count++;
        counts[length] = count;
        slots -= count;
        if (slots < 0) return false;
    }
    counts[0] = 0u;
    uint8_t output = 0u;
    for (uint8_t length = 1u; length <= 15u; length++)
        for (uint8_t index = 0u; index < symbols; index++)
            if (lengths[index] == length)
                ordered[output++] = (uint8_t)(first_symbol + index);
    return true;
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

bool gpsmap_load_map(void)
{
    uint8_t header[GPS_MAP_HEADER_SIZE];
    A->sys_storage_read(GPS_MAP_HEADER_ADDRESS, header, sizeof(header));
    const uint32_t header_crc = get32(header + 40u);
    header[40] = header[41] = header[42] = header[43] = 0u;
    const uint32_t payload_size = get32(header + 68u);
    const uint32_t payload_end = GPS_MAP_SECTOR_SIZE + payload_size;
    const uint16_t stored_level_count = get16(header + 72u);
    dictionary_size = get16(header + 74u);
    dictionary_count = get16(header + GPS_MAP_DICTIONARY_COUNT_OFFSET);
    dictionary_id_bits = header[GPS_MAP_DICTIONARY_BITS_OFFSET];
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
        header[GPS_MAP_CHARACTER_CODEC_OFFSET] != GPS_MAP_CHARACTER_CODEC_6BIT ||
        dictionary_id_bits != bits_for_count(dictionary_count) ||
        payload_size == 0u || payload_size > GPS_MAP_REGION_SIZE - GPS_MAP_SECTOR_SIZE ||
        (dictionary_size && dictionary_size < 4u) || dictionary_size > payload_size ||
        ((dictionary_size != 0u) != (dictionary_count != 0u)) ||
        (crc32_update(0xffffffffu, header, sizeof(header)) ^ 0xffffffffu) != header_crc)
        return false;

    uint8_t lengths[GPS_MAP_OPCODE_SYMBOLS];
    for (uint8_t index = 0u; index < GPS_MAP_OPCODE_SYMBOLS; index++) {
        const uint8_t packed = header[GPS_MAP_HUFFMAN_OFFSET + (index >> 1)];
        lengths[index] = index & 1u ? packed >> 4 : packed & 15u;
    }
    if (!prepare_codebook(lengths, GPS_MAP_OPCODE_SYMBOLS, 1u,
                          opcode_length_counts, opcode_symbols)) return false;
    for (uint8_t index = 0u; index < GPS_MAP_POINT_COUNT_SYMBOLS; index++) {
        const uint8_t packed = header[GPS_MAP_HUFFMAN_OFFSET + GPS_MAP_OPCODE_LENGTH_BYTES +
                                      (index >> 1)];
        lengths[index] = index & 1u ? packed >> 4 : packed & 15u;
    }
    if (!prepare_codebook(lengths, GPS_MAP_POINT_COUNT_SYMBOLS,
                          GPS_MAP_POINT_COUNT_MIN, point_count_length_counts,
                          point_count_symbols)) return false;

    if (dictionary_size) {
        uint8_t bytes[2];
        A->sys_storage_read(GPS_MAP_TILE_ADDRESS, bytes, 2u);
        const uint16_t count = get16(bytes);
        if (count != dictionary_count) return false;
        const uint32_t offsets_size = 2u + ((uint32_t)count + 1u) * 2u;
        if (offsets_size > dictionary_size) return false;
        A->sys_storage_read(GPS_MAP_TILE_ADDRESS + 2u + (uint32_t)count * 2u, bytes, 2u);
        const uint32_t characters = get16(bytes);
        if (offsets_size + ((characters * 6u + 7u) >> 3) != dictionary_size) return false;
    }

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
            (index && map->meters_per_pixel <= levels[index - 1u].meters_per_pixel) ||
            !map->columns || !map->rows || compression != GPS_MAP_COMPRESSION_VECTOR_COMMANDS ||
            map->data_offset < GPS_MAP_SECTOR_SIZE || map->data_offset >= payload_end ||
            (!index && map->data_offset != GPS_MAP_SECTOR_SIZE + dictionary_size) ||
            (index && map->data_offset <= levels[index - 1u].data_offset) ||
            count != (uint32_t)map->columns * map->rows ||
            count > (GPS_MAP_REGION_SIZE - GPS_MAP_SECTOR_SIZE - 4u) / 2u ||
            north <= south || east <= west) return false;
        map->north = north; map->west = west; map->south = south; map->east = east;
        map->home_x = map_position(home_lon, west, east, (uint32_t)map->columns * 128u);
        map->home_y = (int32_t)map->rows * 64 - 1 -
            map_position(home_lat, south, north, (uint32_t)map->rows * 64u);
        total_tiles += count;
    }
    for (uint8_t index = 0u; index < level_count; index++) {
        level_t *const map = &levels[index];
        map->data_end = index + 1u < level_count ? levels[index + 1u].data_offset : payload_end;
        const uint32_t count = (uint32_t)map->columns * map->rows;
        if (map->data_end <= map->data_offset ||
            map->data_end - map->data_offset < (uint32_t)map->rows * 4u + count * 2u)
            return false;
    }
    if (get32(header + 64u) != total_tiles ||
        get16(header + 20u) != levels[0].meters_per_pixel ||
        get16(header + 44u) != levels[0].columns || get16(header + 46u) != levels[0].rows)
        return false;
    level = 0u;
    columns = levels[0].columns;
    rows = levels[0].rows;
    /* Open on the stored home point, kept inside the map like clamp_view(). */
    const int32_t right = (int32_t)columns * 128 - 64;
    const int32_t bottom = (int32_t)rows * 64 - 32;
    view_x = levels[0].home_x;
    view_y = levels[0].home_y;
    if (view_x > right) view_x = right;
    if (view_x < 64) view_x = 64;
    if (view_y > bottom) view_y = bottom;
    if (view_y < 32) view_y = 32;
    return true;
}
