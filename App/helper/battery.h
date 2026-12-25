/* Copyright 2023 Dual Tachyon
 * https://github.com/DualTachyon
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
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

#ifndef BATTERY_H
#define BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#include "board.h"

#if defined(BOARD_UV_K10_PRO)
// UV-K10 Pro: the volume-knob switch only cuts the switched rail (LCD, BK4829,
// audio). The MCU stays powered and sleeps in STOP mode like the stock
// firmware; PB7 is the knob sense (see battery.c). PB0 (ADC IN8) reads about
// 0 V with the knob off: this is not a flat battery.
#define K10_KNOB_POWER_SWITCH

// Switched rail considered off below 5.00 V, back above 6.00 V (units:
// 10 mV): an off reading is kept out of the battery level. No usable 2S pack
// sits below 6 V.
#define K10_MAIN_POWER_OFF_VOLTAGE 500u
#define K10_MAIN_POWER_ON_VOLTAGE  600u
void K10_KnobInit(void);
void K10_RestartWhenRailUp(void);
void K10_MainPowerOff(void);
#endif

extern uint16_t          gBatteryCalibration[6];
extern uint16_t          gBatteryCurrentVoltage;
extern uint16_t          gBatteryCurrent;
extern uint16_t          gBatteryVoltages[4];
extern uint16_t          gBatteryVoltageAverage;
extern uint8_t           gBatteryDisplayLevel;
extern bool              gChargingWithTypeC;
extern bool              gLowBatteryBlink;
extern bool              gLowBattery;
extern bool              gLowBatteryConfirmed;
extern uint16_t          gBatteryCheckCounter;

extern volatile uint16_t gPowerSave_10ms;

typedef enum {
    BATTERY_TYPE_1600_MAH,
    BATTERY_TYPE_2200_MAH,
    BATTERY_TYPE_3500_MAH,
    BATTERY_TYPE_1400_MAH,
    BATTERY_TYPE_2500_MAH,
    BATTERY_TYPE_BP1826SA_2600_K10,     // UV-K10 Pro pack: 2S Li-ion, 7.4 V, 2600 mAh, 8.4 V charged
    BATTERY_TYPE_UNKNOWN
} BATTERY_Type_t;

// Battery types the BatTyp menu offers, and the type used when the stored one
// is not among them. The UV-K1/K5 packs do not fit the UV-K10 Pro: only K10
// packs are offered there. Add future K10 packs right after
// BATTERY_TYPE_BP1826SA_2600_K10 and move BATTERY_TYPE_MENU_MAX.
#if defined(BOARD_UV_K10_PRO)
#define BATTERY_TYPE_MENU_MIN BATTERY_TYPE_BP1826SA_2600_K10
#define BATTERY_TYPE_MENU_MAX BATTERY_TYPE_BP1826SA_2600_K10
#define BATTERY_TYPE_DEFAULT  BATTERY_TYPE_BP1826SA_2600_K10
#else
#define BATTERY_TYPE_MENU_MIN BATTERY_TYPE_1600_MAH
#define BATTERY_TYPE_MENU_MAX BATTERY_TYPE_2500_MAH
#define BATTERY_TYPE_DEFAULT  BATTERY_TYPE_1600_MAH
#endif


unsigned int BATTERY_VoltsToPercent(unsigned int voltage_10mV);
#if defined(ENABLE_FEAT_F4HWN_OVERLAY_APPS) || defined(ENABLE_FEAT_F4HWN_FOXHUNT) || defined(ENABLE_FEAT_F4HWN_BEACON)
void BATTERY_Sample(bool bDisplayBatteryLevel);
#endif
void BATTERY_GetReadings(bool bDisplayBatteryLevel);
void BATTERY_TimeSlice500ms(void);

#endif
