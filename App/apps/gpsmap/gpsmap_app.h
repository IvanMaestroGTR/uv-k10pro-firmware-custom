#ifndef GPSMAP_APP_H
#define GPSMAP_APP_H

#include <stdint.h>
#include <stdbool.h>
#include "../app_api.h"
#include "../gpsmap_format.h"

#define GPSMAP_LEAF_RENDER 0u
#define GPSMAP_LEAF_BUILDINGS 1u
#define GPSMAP_LEAF_NAVIGATION 2u
#define GPSMAP_LEAF_OVERLAY 3u
#define GPSMAP_LEAF_TRAIL 4u
#define GPSMAP_LEAF_LOADER 5u
#define GPSMAP_LEAF_DECODER 6u
#define GPSMAP_OPT_BUILDINGS    0x01u
#define GPSMAP_OPT_NETWORK_MASK 0x06u
#define GPSMAP_OPT_NETWORK_SHIFT 1u
#define GPSMAP_OPT_LABEL_MASK   0x18u
#define GPSMAP_OPT_LABEL_SHIFT  3u
#define GPSMAP_OPT_FOLLOW       0x20u
#define GPSMAP_LAYER_BACKGROUND 0x01u
#define GPSMAP_LAYER_GEOMETRY   0x02u
#define GPSMAP_LAYER_OVERLAY    0x04u

#define GPSMAP_OP_WATER          1u
#define GPSMAP_OP_PATH           2u
#define GPSMAP_OP_RAILWAY        3u
#define GPSMAP_OP_MINOR          4u
#define GPSMAP_OP_MEDIUM         5u
#define GPSMAP_OP_MAJOR          6u
#define GPSMAP_OP_BUILDING       7u
#define GPSMAP_OP_POLYLINE_BASE  8u
#define GPSMAP_OP_POLYLINE_LAST  13u
#define GPSMAP_OP_LABEL_ROAD_REF 14u
#define GPSMAP_OP_LABEL_PLACE_REF 15u
#define GPSMAP_OP_BUILDING_DELTA 16u
#define GPSMAP_OP_POI            17u
#define GPSMAP_OP_WATER_AREA     18u
#define GPSMAP_POLYLINE_POINTS_MAX 12u
#define GPSMAP_POLYLINE_ESCAPE   0xffu
#define GPSMAP_POLYGON_POINTS_MAX 16u
#define GPSMAP_LABEL_ROAD_BASE   0x80u
#define GPSMAP_LABEL_PLACE_BASE  0xa0u
#define GPSMAP_LABEL_LENGTH_MAX  16u
#define GPSMAP_TRAIL_POINTS      8u

typedef struct {
    uint32_t data_offset, data_end;
    int32_t home_x, home_y;
    int32_t north, west, south, east;
    uint16_t columns, rows, meters_per_pixel;
} level_t;

extern const app_api_t *A;
extern level_t levels[GPS_MAP_LEVEL_COUNT_MAX];
extern uint16_t columns, rows;
extern int32_t view_x, view_y;
extern uint8_t level, level_count;
extern uint8_t display_options;
extern uint16_t dictionary_size;
extern uint16_t dictionary_count;
extern uint8_t opcode_symbols[GPS_MAP_OPCODE_SYMBOLS];
extern uint8_t point_count_symbols[GPS_MAP_POINT_COUNT_SYMBOLS];
extern uint8_t opcode_length_counts[16];
extern uint8_t point_count_length_counts[16];
extern uint8_t dictionary_id_bits;
extern uint8_t tile_commands[GPS_MAP_VECTOR_TILE_MAX];
extern uint16_t tile_size;
extern uint8_t tile_layers;
extern int32_t trail_lat[GPSMAP_TRAIL_POINTS], trail_lon[GPSMAP_TRAIL_POINTS];
extern uint8_t trail_count, trail_head;

void gpsmap_flash_read(uint32_t address, void *buffer, uint16_t size);
uint8_t gpsmap_character(uint16_t code);
bool gpsmap_render_geometry_tile(int32_t tile_left, int32_t tile_top,
                                 int32_t screen_left, int32_t screen_top);
void gpsmap_render_finish(void);
bool gpsmap_render_buildings_tile(int32_t tile_left, int32_t tile_top,
                                  int32_t screen_left, int32_t screen_top);
bool gpsmap_render_overlay_tile(int32_t tile_left, int32_t tile_top,
                                int32_t screen_left, int32_t screen_top);
void gpsmap_render_trail(void);
void gpsmap_toggle_marker(void);
bool gpsmap_navigate(uint8_t key, bool reverse);
bool gpsmap_follow(void);
bool gpsmap_load_map(void);
bool gpsmap_decode_tile(uint32_t tile_index);

#endif
