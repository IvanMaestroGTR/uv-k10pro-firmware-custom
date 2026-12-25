/* Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 *     Unless required by applicable law or agreed to in writing, software
 *     distributed under the License is distributed on an "AS IS" BASIS,
 *     WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *     See the License for the specific language governing permissions and
 *     limitations under the License.
 */

/*
 * UV-K10 Pro GNSS receiver (ATGM336H-5N on USART1, PA9/PA10, NMEA 9600 8N1).
 *
 * Some radios (K10 Basic) have no GNSS module: the driver never waits on it.
 * A background presence probe listens at the three stock baud rates, even if
 * GPS is set to OFF; the menu layer displays N/A when none is received.
 */

#ifndef APP_GPS_H
#define APP_GPS_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/keyboard.h"

enum {
    GPS_STATE_OFF = 0,  // disabled in the menu
    GPS_STATE_WAIT,     // enabled, nothing heard yet
    GPS_STATE_SEARCH,   // NMEA received, no position fix
    GPS_STATE_FIX,      // position fix
    GPS_STATE_ABSENT    // enabled but no valid NMEA: no module, or module dead
};

// GPS_TZ_COUNT, GPS_TZ_UTC and GPS_TZ_DEFAULT: settings.h, with the record.

typedef struct {
    // settings (saved at K10_GPS_ADDR)
    uint8_t  enabled;
    uint8_t  tz;        // index in the UTC offset table
    uint8_t  dst;       // manual summer time: +1 h when set
    // live data
    uint8_t  state;
    bool     timeValid; // UTC date and time received
    uint8_t  sats;
    uint8_t  hour, min, sec, day, month;
    uint16_t year;
    int32_t  lat, lon;  // micro-degrees, north and east positive
    int16_t  alt;       // metres above mean sea level (GGA), valid with a fix
} gps_t;

extern gps_t gGps;

void GPS_Init(void);              // load settings and start the presence probe
void GPS_SetEnabled(bool on);     // menu / side key, saved
void GPS_SaveSettings(void);
void GPS_Poll(void);              // every 10 ms: drain the DMA ring, parse NMEA
void GPS_Tick500ms(void);         // silence watchdog
bool GPS_IsPresent(void);         // valid NMEA seen since boot (false on K10 Basic)
bool GPS_IsAbsent(void);          // probe completed without valid NMEA
/* Poll the receiver and return only a recent onboard fix, in micro-degrees.
 * This remains reliable while an overlay owns the foreground loop and the
 * normal 10 ms / 500 ms application slices are suspended. After a long gap it
 * discards the untimestamped DMA backlog and waits up to one RMC period (1.2 s)
 * for a newly received position, which also lets a module still undetected
 * be recognised by an overlay that asks rarely. */
bool GPS_GetPosition(int32_t *lat, int32_t *lon);

/* Raw NMEA for an overlay (radio_ctl APP_RADIO_GNSS_LINE, GPS Info).
 * GPS_ReadLine drains the receiver like GPS_Poll but stops after the next
 * sentence with a valid checksum, copied without its '$' into line
 * (GPS_LINE_MAX bytes): it returns the sentence length, 0 when none is
 * waiting, or -1 when the GNSS is off or absent. sky adds GSA and GSV to the
 * module's sentence filter; GPS_SetSky(false) restores GGA + RMC (the loader
 * also calls it after every app). */
#define GPS_LINE_MAX 84
int16_t GPS_ReadLine(char *line, bool sky);
void GPS_SetSky(bool sky);

/* Temporarily lend USART1 + DMA channel 2 to an overlay app's K-plug serial
 * port.  This is deliberately not GPS_SetEnabled(false): the saved setting,
 * live fix and presence-probe state stay untouched.  Acquire powers the GNSS
 * module down before reconfiguring the shared pins; Release restores the
 * exact previous hardware-running state.  A zero baud keeps the current rate
 * when already borrowed, or selects 38400 on the first acquire. */
bool GPS_SerialAcquire(uint32_t baud);
uint16_t GPS_SerialRead(void *buffer, uint16_t size);
bool GPS_SerialWrite(const void *buffer, uint16_t size);
void GPS_SerialRelease(void);

// Status bar marker: none (GNSS off), filled (fix), or outline (no fix).
enum { GPS_ICON_NONE = 0, GPS_ICON_FIX, GPS_ICON_NO_FIX };
uint8_t GPS_StatusIcon(void);

/* UTC offset of the GpsTZ menu in minutes, without the GpsDST hour; the
 * GPS INFO action opens the GPS Info app, which reads it through radio_ctl
 * (APP_RADIO_GNSS_TZ). */
int16_t GPS_TzMinutes(void);

#endif
