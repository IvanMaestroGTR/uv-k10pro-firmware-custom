/* Copyright 2026 — Apache-2.0
 * GPS Info: what the root (gpsinfo_app.c) shares with its leaves.
 *
 * The root keeps the loop, the NMEA parser, the state and the small drawing
 * helpers; each page draws from a leaf loaded into the overlay window:
 *   leaf0  the sky dial, its satellites and the selection frame
 *   leaf1  the signal bars of one system
 *   leaf2  the position: local date and time, latitude, longitude, altitude
 *   leaf3  the right column of the sky page: the overview of the fix
 *   leaf4  the right column of the sky page: the selected satellite
 * The sky page takes two leaves one after the other: the dial, then its
 * column, so that the largest leaf leaves the root enough room.
 */
#ifndef GPSINFO_APP_H
#define GPSINFO_APP_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "../app_api.h"
#include "gpsinfo_assets.h"

#define GPSINFO_LEAF_DIAL     0u
#define GPSINFO_LEAF_BARS     1u
#define GPSINFO_LEAF_POS      2u
#define GPSINFO_LEAF_OVERVIEW 3u
#define GPSINFO_LEAF_DETAILS  4u

#define SAT_MAX       24u      /* satellites in view kept, every system     */
#define USED_MAX      24u      /* satellites of the fix (GSA)               */
#define NONE      (-32768L)    /* empty or missing NMEA field               */
#define SYS_ANY     0xFFu      /* GN GSA without a system ID: any system    */
#define EL_NONE     0xFFu      /* satellite heard, no position yet          */
#define CX          ((int16_t)DIAL_R)
#define CY          ((int16_t)DIAL_CY)
#define UI(off) (g->ui + (off) - T_TITLE)

/* Pages: the position first, then the sky dial, then one per system. */
#define PAGE_POS      0u
#define PAGE_SKY      1u
#define PAGE_SYS      2u       /* + system                                  */

/* Right column, GeoNav's layout (signed: they meet int16_t pixel loops):
 * big digits with a normal-font unit on pages 0-1, an inverse tag with a
 * bold value on page 2, a dotted rule, then tiny label / value rows. */
#define BIG_X         66       /* big digits                                */
#define TAG_X         68       /* tags, rule and row labels                 */
#define HDOP_X        88       /* bold value after HDOP / WAIT              */
#define AZ_X          80       /* bold value after AZ                       */
#define NAME_X        76       /* system row: marker, then its name         */
#define RULE_Y        26
#define ROW_Y         30       /* first row, then every 8 pixels            */
#define ROW_LAST      46
#define STATUS_MID    76u      /* status text right edge, clear of the battery text */
/* System pages: 0..50 dB-Hz over 36 rows, the base line just below. */
#define BAR_TOP        9
#define BAR_BASE      45
#define BAR_SPAN      36

/* Systems in the order of the NMEA 4.1 GSA system IDs 1..5 (gen_assets.py). */
enum { SYS_GPS, SYS_GLO, SYS_GAL, SYS_BDS, SYS_QZS };

/* Word-aligned: a satellite is copied as two words, without memcpy. */
typedef struct __attribute__((aligned(4))) {
    uint8_t  sys, prn, el, snr;   /* el EL_NONE: no position; snr 0: not tracked */
    uint16_t az;
} sat_t;

typedef struct {
    sat_t    sat[SAT_MAX];        /* GSV, grouped by system                  */
    uint8_t  used_sys[USED_MAX];  /* GSA: the satellites of the fix          */
    uint8_t  used_prn[USED_MAX];
    uint8_t  nsat, nused;
    uint8_t  fix;                 /* 0 none, 2/3 GSA dimension, 4 generic    */
    uint8_t  page;                /* PAGE_POS, PAGE_SKY, PAGE_SYS + system   */
    uint8_t  sel_sys, sel_prn;    /* selected satellite, sel_prn 0 = none    */
    uint8_t  row_y;               /* next row of the right column            */
    bool     avail;               /* the resident serves the GNSS            */
    bool     prev_gsa;            /* the previous sentence was a GSA         */
    bool     dirty;               /* redraw at the next loop                 */
    bool     pos_ok;              /* lat, lon and alt from the last GGA fix  */
    bool     tz_ok;               /* the resident gave the local time settings */
    uint8_t  dst;                 /* GpsDST: one hour more                   */
    uint8_t  date[3];             /* RMC day, month, year % 100; day 0 unknown */
    char     utc[9];              /* "hh:mm:ss" from RMC, "" unknown          */
    char     hdop[5];             /* GGA's HDOP as sent ("0.9"), "" unknown  */
    int16_t  zone_min;            /* GpsTZ: the UTC offset, in minutes       */
    int16_t  alt;                 /* GGA altitude above mean sea level, m    */
    int32_t  lat, lon;            /* GGA, in 1e-5 degree, south / west < 0   */
    uint32_t search_ms, drawn_ms;
    uint32_t heard_ms;            /* last valid sentence, 0 = none yet       */
    uint32_t fix_ms;              /* last GGA / GSA / RMC fix confirmation   */
    char     line[APP_GNSS_LINE_MAX];
    char     ui[UI_SIZE];
    uint8_t  tab[TAB_LEN];        /* sine, elevation radii, marker shapes    */
} state_t;

extern const app_api_t *A;
extern state_t *g;               /* on app_main's stack: no overlay RAM     */

/* Root helpers, for the leaves. */
uint8_t slen(const char *s);
char *put(char *o, const char *s);
bool is_used(const sat_t *s);
uint8_t count(uint8_t sys, uint8_t *used);
void plot(int16_t x, int16_t y, bool black);
void tiny(const char *s, int16_t x, uint8_t y);
void dots(int16_t x0, uint8_t step, int16_t y);
char *fraction(char *o, uint32_t a, uint32_t b);
void two_digits(char *o, uint8_t v);

/* Leaf entries: call only after leaf_load() of their leaf succeeded. */
void draw_dial(int8_t sel);                /* leaf0 */
void draw_bars(uint8_t sys, int8_t sel);   /* leaf1 */
void draw_position(void);                  /* leaf2 */
void draw_overview(void);                  /* leaf3 */
void draw_details(const sat_t *s);         /* leaf4 */

#endif /* GPSINFO_APP_H */
