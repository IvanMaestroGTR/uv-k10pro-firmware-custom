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

#include <assert.h>

#include "battery.h"
#include "board.h"
#include "driver/backlight.h"
#include "driver/st7565.h"
#include "functions.h"
#include "misc.h"
#include "settings.h"
#include "ui/battery.h"
#include "ui/menu.h"
#include "ui/ui.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "driver/systick.h"
#include "py32f0xx.h"
#include "py32f071_ll_gpio.h"
#include "py32f071_ll_exti.h"
#include "py32f071_ll_pwr.h"
#include "py32f071_ll_cortex.h"

#ifdef K10_KNOB_POWER_SWITCH
// UV-K10 Pro power switch, as in the stock firmware.
//
// The volume-knob switch only cuts the switched rail (buck and 3.3 V LDO: LCD,
// BK4829, audio). The MCU stays powered from the pack through its own LDO, so
// "off" is a STOP-mode sleep, exactly as in the stock firmware:
// - boot (stock FUN_080196b8): PB7, the knob sense, is an input with
//   pull-down; low = knob off, sleep at once. Otherwise EXTI line 7 (port B,
//   falling edge) is armed with the highest priority;
// - knob turned off (stock FUN_0801aad8, EXTI4_15): PB7 is read 7 times,
//   500 us apart, and the power-off then runs from the interrupt itself, so
//   no main-loop path can delay it while the switched rail collapses;
// - power-off (stock FUN_08018864): K10_MainPowerOff(). It never returns: the
//   knob turned on (PB7 rising) resets the MCU, and the stock bootloader
//   checks PB7 again at every reset (FUN_08000afc, FUN_080006ac).
// There is no PTT escape while off: DFU is entered by turning the knob on with
// PTT held.

#define K10_KNOB_PIN              LL_GPIO_PIN_7
#define K10_KNOB_EXTI_LINE        LL_EXTI_LINE_7
#define K10_KNOB_DEBOUNCE_SAMPLES 7u
#define K10_KNOB_DEBOUNCE_US      500u

// Peripherals the stock power-off stops and holds in reset (FUN_08018864):
// GPIOA, GPIOC and GPIOF (every pin back to its reset state: analog, high
// impedance, so nothing drives or back-powers the unpowered LCD, BK4829,
// flash or GNSS), DMA, TIM2/TIM3 (backlight), SPI2 (flash), USB (the host sees
// the radio disconnect), DAC, ADC, TIM1 (backlight), SPI1 (LCD), USART1
// (GNSS), TIM15 and TIM16. GPIOB and PWR keep their clocks.
#define K10_OFF_IOPENR   (RCC_IOPENR_GPIOAEN | RCC_IOPENR_GPIOCEN | RCC_IOPENR_GPIOFEN)
#define K10_OFF_IOPRSTR  (RCC_IOPRSTR_GPIOARST | RCC_IOPRSTR_GPIOCRST | RCC_IOPRSTR_GPIOFRST)
#define K10_OFF_APBENR1  (RCC_APBENR1_TIM2EN | RCC_APBENR1_TIM3EN | RCC_APBENR1_SPI2EN \
                          | RCC_APBENR1_USBEN | RCC_APBENR1_DACEN)
#define K10_OFF_APBRSTR1 (RCC_APBRSTR1_TIM2RST | RCC_APBRSTR1_TIM3RST | RCC_APBRSTR1_SPI2RST \
                          | RCC_APBRSTR1_USBDRST | RCC_APBRSTR1_DACRST)
#define K10_OFF_APBENR2  (RCC_APBENR2_ADCEN | RCC_APBENR2_TIM1EN | RCC_APBENR2_SPI1EN \
                          | RCC_APBENR2_USART1EN | RCC_APBENR2_TIM15EN | RCC_APBENR2_TIM16EN)
#define K10_OFF_APBRSTR2 (RCC_APBRSTR2_ADCRST | RCC_APBRSTR2_TIM1RST | RCC_APBRSTR2_SPI1RST \
                          | RCC_APBRSTR2_USART1RST | RCC_APBRSTR2_TIM15RST | RCC_APBRSTR2_TIM16RST)

static bool K10_KnobIsOn(void)
{
    return LL_GPIO_IsInputPinSet(GPIOB, K10_KNOB_PIN) != 0u;
}

// Stock FUN_0801aad8: the knob is off once PB7 reads low 7 times, 500 us
// apart. SYSTICK_DelayUs only polls the SysTick counter, so this also works
// from an interrupt handler.
static bool K10_KnobConfirmedOff(void)
{
    for (uint8_t sample = 0; sample < K10_KNOB_DEBOUNCE_SAMPLES; sample++)
    {
        if (K10_KnobIsOn())
            return false;
        SYSTICK_DelayUs(K10_KNOB_DEBOUNCE_US);
    }
    return true;
}

void K10_KnobInit(void)
{
    // Stock FUN_080196b8: PB7 input with pull-down, read once.
    LL_GPIO_SetPinMode(GPIOB, K10_KNOB_PIN, LL_GPIO_MODE_INPUT);
    LL_GPIO_SetPinPull(GPIOB, K10_KNOB_PIN, LL_GPIO_PULL_DOWN);
    if (!K10_KnobIsOn())
        K10_MainPowerOff();

    // Knob turned off later: falling edge, EXTI4_15 interrupt, top priority.
    // The stock bootloader leaves line 7 armed (FUN_08000afc) and only masks
    // IRQ 7 in the NVIC before the jump (FUN_0800092c): stale flags go first.
    LL_EXTI_SetEXTISource(LL_EXTI_CONFIG_PORTB, LL_EXTI_CONFIG_LINE7);
    LL_EXTI_DisableEvent(K10_KNOB_EXTI_LINE);
    LL_EXTI_DisableRisingTrig(K10_KNOB_EXTI_LINE);
    LL_EXTI_EnableFallingTrig(K10_KNOB_EXTI_LINE);
    LL_EXTI_ClearFlag(K10_KNOB_EXTI_LINE);
    LL_EXTI_EnableIT(K10_KNOB_EXTI_LINE);
    NVIC_SetPriority(EXTI4_15_IRQn, 0);
    NVIC_ClearPendingIRQ(EXTI4_15_IRQn);
    NVIC_EnableIRQ(EXTI4_15_IRQn);

    // A knob turned off between the read above and the arming left no edge.
    if (K10_KnobConfirmedOff())
        K10_MainPowerOff();
}

// Knob on, but the switched rail still ramping up (quick OFF/ON: the knob-on
// edge restarts the MCU at once). Wait for the rail, then restart so the whole
// boot runs with the LCD, BK4829 and flash powered. Turning the knob off in
// the meantime still powers the radio off through the PB7 interrupt.
void K10_RestartWhenRailUp(void)
{
    uint8_t railOnSamples = 0;

    for (;;)
    {
        SYSTEM_DelayMs(100);

        uint16_t voltage, current;
        BOARD_ADC_GetBatteryInfo(&voltage, &current);
        if ((uint32_t)voltage * 760u / gBatteryCalibration[3] >= K10_MAIN_POWER_ON_VOLTAGE)
        {
            /* Do not restart on the first sample: while the rail is ramping
             * it briefly reports a nearly empty battery. */
            if (++railOnSamples >= 3u)
                NVIC_SystemReset();
        }
        else
            railOnSamples = 0;
    }
}

void EXTI4_15_IRQHandler(void)
{
    if (!LL_EXTI_IsActiveFlag(K10_KNOB_EXTI_LINE))
        return;

    LL_EXTI_ClearFlag(K10_KNOB_EXTI_LINE);

    // A bounce that ends low raises the flag again, so this runs once more.
    if (K10_KnobConfirmedOff())
        K10_MainPowerOff();
}

void K10_MainPowerOff(void)
{
    // Also runs from the EXTI interrupt: nothing may preempt it from here on,
    // and nothing below waits for an interrupt. Nothing is saved either (the
    // stock firmware saves nothing at this point): the flash may already be
    // losing its supply.
    __disable_irq();

    // Stock first step, while the collapsing rail still feeds the BK4829:
    // every BK4829 GPIO output low, so GPS_EN and BT_EN drop at once.
    BK4819_K10AllSuppliesOff();

    // Stop the peripherals and hold them in reset, as the stock firmware does.
    // The backlight PWM, the audio PA enable, the LCD, flash, BK4829 and GNSS
    // lines and the USB pull-up all end up released.
    RCC->IOPENR  &= ~K10_OFF_IOPENR;
    RCC->AHBENR  &= ~RCC_AHBENR_DMAEN;
    RCC->APBENR1 &= ~K10_OFF_APBENR1;
    RCC->APBENR2 &= ~K10_OFF_APBENR2;
    RCC->IOPRSTR  |= K10_OFF_IOPRSTR;
    RCC->AHBRSTR  |= RCC_AHBRSTR_DMARST;
    RCC->APBRSTR1 |= K10_OFF_APBRSTR1;
    RCC->APBRSTR2 |= K10_OFF_APBRSTR2;

    SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;

    // Stock: every GPIOB pin becomes an input without pull (LCD CS, keypad,
    // I2C, BLE UART and backlight lines). PB7 keeps its pull-down, so it
    // cannot float while asleep.
    for (uint32_t pin = LL_GPIO_PIN_0; pin <= LL_GPIO_PIN_15; pin <<= 1)
    {
        if (pin == K10_KNOB_PIN)
            continue;
        LL_GPIO_SetPinMode(GPIOB, pin, LL_GPIO_MODE_INPUT);
        LL_GPIO_SetPinPull(GPIOB, pin, LL_GPIO_PULL_NO);
    }
    LL_GPIO_SetPinMode(GPIOB, K10_KNOB_PIN, LL_GPIO_MODE_INPUT);
    LL_GPIO_SetPinPull(GPIOB, K10_KNOB_PIN, LL_GPIO_PULL_DOWN);

    // Wake-up source: EXTI line 7 on port B, rising edge (knob on), as an
    // event, not an interrupt: no handler runs and IRQs stay masked.
    LL_EXTI_SetEXTISource(LL_EXTI_CONFIG_PORTB, LL_EXTI_CONFIG_LINE7);
    LL_EXTI_DisableIT(K10_KNOB_EXTI_LINE);
    LL_EXTI_DisableFallingTrig(K10_KNOB_EXTI_LINE);
    LL_EXTI_EnableRisingTrig(K10_KNOB_EXTI_LINE);
    LL_EXTI_EnableEvent(K10_KNOB_EXTI_LINE);
    LL_EXTI_ClearFlag(K10_KNOB_EXTI_LINE);

    // Stock regulator setup for STOP: VOS scale 4 (0.8 V) and the low-power
    // regulator.
    RCC->APBENR1 |= RCC_APBENR1_PWREN;
    LL_PWR_SetRegulVoltageScaling(LL_PWR_REGU_VOLTAGE_SCALE4);
    LL_PWR_EnableLowPowerRunMode();
    LL_LPM_EnableDeepSleep();

    // Clear the core event latch, then look at the pin: an edge that comes
    // after this point stays latched and ends the next WFE at once. The stock
    // firmware resets after any wake-up and lets the bootloader re-check PB7;
    // checking it here first only skips the reset on a spurious wake-up.
    __SEV();
    __WFE();

    for (;;)
    {
        if (K10_KnobIsOn())
            NVIC_SystemReset();
        __WFE();
    }
}
#endif
//#include "debugging.h"

uint16_t          gBatteryCalibration[6];
uint16_t          gBatteryCurrentVoltage;
uint16_t          gBatteryCurrent;
uint16_t          gBatteryVoltages[4];
uint16_t          gBatteryVoltageAverage;
uint8_t           gBatteryDisplayLevel;
bool              gChargingWithTypeC;
bool              gLowBatteryBlink;
bool              gLowBattery;
bool              gLowBatteryConfirmed;
uint16_t          gBatteryCheckCounter;

typedef enum {
    BATTERY_LOW_INACTIVE,
    BATTERY_LOW_ACTIVE,
    BATTERY_LOW_CONFIRMED
} BatteryLow_t;

uint16_t          lowBatteryCountdown;
const uint16_t    lowBatteryPeriod = 30;

volatile uint16_t gPowerSave_10ms;

#define BATTERY_CURVE_POINTS 7u

#if defined(BOARD_UV_K10_PRO)
_Static_assert(BATTERY_TYPE_MENU_MIN == BATTERY_TYPE_MENU_MAX,
               "add K10 curve selection when supporting another K10 battery");

// UV-K10 Pro BP1826SA (2S Li-ion, 7.4 V, 2600 mAh, 8.4 V charged).
// Typical Li-ion resting curve (per cell: 4.20 V 100 %, 3.95 V 70 %,
// 3.80 V 42 %, 3.70 V 22 %, 3.60 V 10 %, 3.45 V 5 %), slightly
// conservative. With the F4HWN bar boundaries (5 / 17 / 41 / 65 / 88 %)
// the icon shows 0 / 1 / 2 / 3 / 4 bars from 6.93 / 7.34 / 7.60 / 7.86 /
// 8.22 V, low battery below: the lower three match the stock thresholds
// read at 0x20118 (cal[1..3] = 6.90 / 7.31 / 7.60 V).
// The stock icon has 5 bars, F4HWN 4: the stock firmware shows a full
// battery down to 8.01 V (cal[4]), F4HWN down to 8.22 V (88 %).
// Refine with a measured discharge curve.
static const uint16_t Voltage2PercentageCurve[BATTERY_CURVE_POINTS][2] = {
    {840, 100},  // Charge limit 8.40 V
    {790, 70 },  // 3.95 V per cell
    {760, 42 },  // 3.80 V per cell (stock: 4 bars above 7.60 V)
    {740, 22 },  // 3.70 V per cell
    {720, 10 },  // 3.60 V per cell, knee of the curve
    {690, 5  },  // Stock: low battery below 6.90 V
    {640, 0  },  // 3.20 V per cell, critical
};
#else
static const uint16_t Voltage2PercentageTable[][BATTERY_CURVE_POINTS][2] = {
    [BATTERY_TYPE_1600_MAH] = {
        {828, 100},
        {814, 97 },
        {760, 25 },
        {729, 6  },
        {630, 0  },
        {0,   0  },
        {0,   0  },
    },

    [BATTERY_TYPE_2200_MAH] = {
        {832, 100},
        {813, 95 },
        {740, 60 },
        {707, 21 },
        {682, 5  },
        {630, 0  },
        {0,   0  },
    },

    [BATTERY_TYPE_3500_MAH] = {
        {837, 100},
        {826, 95 },
        {750, 50 },
        {700, 25 },
        {620, 5  },
        {600, 0  },
        {0,   0  },
    },

    // Estimated discharge curve for 1400 mAh K1 battery (improve this)
    [BATTERY_TYPE_1400_MAH] = {
        {828, 100},  // Fully charged (measured ~8.28V)
        {813, 97 },  // Top end
        {758, 25 },  // Mid level
        {726, 6  },  // Almost empty
        {630, 0  },  // Fully discharged (conservative)
        {0,   0  },
        {0,   0  },
    },

    // Estimated discharge curve for 2500 mAh K1 battery (improve this)
    [BATTERY_TYPE_2500_MAH] = {
        {839, 100},  // Fully charged (measured ~8.39V)
        {818, 95 },  // Top end (slightly raised vs 816)
        {745, 55 },  // Mid range
        {703, 25 },  // Low level
        {668, 5  },  // Almost empty
        {623, 0  },  // Fully discharged (between 630 and 600)
        {0,   0  },
    },

};
_Static_assert(ARRAY_SIZE(Voltage2PercentageTable) == BATTERY_TYPE_MENU_MAX + 1u,
               "one discharge curve is required per selectable battery type");
#endif

unsigned int BATTERY_VoltsToPercent(const unsigned int voltage_10mV)
{
#if defined(BOARD_UV_K10_PRO)
    const uint16_t (*crv)[2] = Voltage2PercentageCurve;
#else
    const uint16_t (*crv)[2] = Voltage2PercentageTable[gEeprom.BATTERY_TYPE];
#endif
    const int mulipl = 1000;
    for (unsigned int i = 1; i < BATTERY_CURVE_POINTS; i++) {
        if (voltage_10mV > crv[i][0]) {
            const int a = (crv[i - 1][1] - crv[i][1]) * mulipl / (crv[i - 1][0] - crv[i][0]);
            const int b = crv[i][1] - a * crv[i][0] / mulipl;
            const int p = a * voltage_10mV / mulipl + b;
            return MIN(MAX(p, 0), 100);
        }
    }

    return 0;
}

#if defined(ENABLE_FEAT_F4HWN_OVERLAY_APPS) || defined(ENABLE_FEAT_F4HWN_FOXHUNT) || defined(ENABLE_FEAT_F4HWN_BEACON)
void BATTERY_Sample(const bool bDisplayBatteryLevel)
{
    BOARD_ADC_GetBatteryInfo(&gBatteryVoltages[gBatteryVoltageIndex++], &gBatteryCurrent);
    if (gBatteryVoltageIndex > 3u)
        gBatteryVoltageIndex = 0u;
    BATTERY_GetReadings(bDisplayBatteryLevel);
}
#endif

void BATTERY_GetReadings(const bool bDisplayBatteryLevel)
{
    const uint8_t  PreviousBatteryLevel = gBatteryDisplayLevel;
    const uint16_t Voltage              = (gBatteryVoltages[0] + gBatteryVoltages[1] + gBatteryVoltages[2] + gBatteryVoltages[3]) / 4;

    gBatteryVoltageAverage = (Voltage * 760) / gBatteryCalibration[3];

#ifdef K10_KNOB_POWER_SWITCH
    // Knob off: the switched rail reads about 0 V. That is not a flat battery,
    // so keep the last level (no low-battery popup); the PB7 knob sense powers
    // the radio off.
    if (gBatteryVoltageAverage < K10_MAIN_POWER_OFF_VOLTAGE)
        return;
#endif

    if(gBatteryVoltageAverage > 890)
        gBatteryDisplayLevel = 7; // battery overvoltage
#if defined(BOARD_UV_K10_PRO)
    else if(gBatteryVoltageAverage < 640)
        gBatteryDisplayLevel = 0; // battery critical (3.20 V per cell)
#else
    else if(gBatteryVoltageAverage < 630 && (gEeprom.BATTERY_TYPE == BATTERY_TYPE_1600_MAH || gEeprom.BATTERY_TYPE == BATTERY_TYPE_2200_MAH))
        gBatteryDisplayLevel = 0; // battery critical
    else if(gBatteryVoltageAverage < 600 && (gEeprom.BATTERY_TYPE == BATTERY_TYPE_3500_MAH))
        gBatteryDisplayLevel = 0; // battery critical
#endif
    else {
        gBatteryDisplayLevel = 1;
        const uint8_t levels[] = {5,17,41,65,88};
        uint8_t perc = BATTERY_VoltsToPercent(gBatteryVoltageAverage);
        //char str[64];
        //LogUart("----------\n");
        //sprintf(str, "%d %d %d %d %d %d %d\n", gBatteryVoltages[0], gBatteryVoltages[1], gBatteryVoltages[2], gBatteryVoltages[3], Voltage, gBatteryVoltageAverage, perc);
        //LogUart(str);

        for(uint8_t i = 6; i >= 2; i--){
            //sprintf(str, "%d %d %d\n", perc, levels[i-2], i);
            //LogUart(str);
            if (perc > levels[i-2]) {
                gBatteryDisplayLevel = i;
                break;
            }
        }
    }


    if ((gScreenToDisplay == DISPLAY_MENU) && UI_MENU_GetCurrentMenuId() == MENU_VOL)
        gUpdateDisplay = true;

    if (gBatteryCurrent < 501)
    {
        if (gChargingWithTypeC)
        {
            gUpdateStatus  = true;
            gUpdateDisplay = true;
        }

        gChargingWithTypeC = false;
    }
    else
    {
        if (!gChargingWithTypeC)
        {
            gUpdateStatus  = true;
            gUpdateDisplay = true;
            BACKLIGHT_TurnOn();
        }

        gChargingWithTypeC = true;
    }

    if (PreviousBatteryLevel != gBatteryDisplayLevel)
    {
        if(gBatteryDisplayLevel > 2)
            gLowBatteryConfirmed = false;
        else if (gBatteryDisplayLevel < 2)
        {
            gLowBattery = true;
        }
        else
        {
            gLowBattery = false;

            if (bDisplayBatteryLevel)
                UI_DisplayBattery(gBatteryDisplayLevel, gLowBatteryBlink);
        }

        if(!gLowBatteryConfirmed)
            gUpdateDisplay = true;

        lowBatteryCountdown = 0;
    }
}

void BATTERY_TimeSlice500ms(void)
{
#ifdef K10_KNOB_POWER_SWITCH
    /* Backup for the PB7 falling-edge interrupt: the knob is read here too,
     * with the same debounce.  PB7 high costs a single read. */
    if (K10_KnobConfirmedOff())
        K10_MainPowerOff(); // knob switched off: does not return
#endif

    if (!gLowBattery) {
        return;
    }

    gLowBatteryBlink = ++lowBatteryCountdown & 1;

    UI_DisplayBattery(0, gLowBatteryBlink);

    if (gCurrentFunction == FUNCTION_TRANSMIT) {
        return;
    }

    // not transmitting

    if (lowBatteryCountdown < lowBatteryPeriod) {
        if (lowBatteryCountdown == lowBatteryPeriod-1 && !gChargingWithTypeC && !gLowBatteryConfirmed) {
            AUDIO_PlayBeep(BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL);
        }
        return;
    }

    lowBatteryCountdown = 0;

    if (gChargingWithTypeC) {
        return;
    }

    // not on charge
    if (!gLowBatteryConfirmed) {
        AUDIO_PlayBeep(BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL);
#ifdef ENABLE_VOICE
        AUDIO_SetVoiceID(0, VOICE_ID_LOW_VOLTAGE);
#endif
    }

    if (gBatteryDisplayLevel != 0) {
#ifdef ENABLE_VOICE
        AUDIO_PlaySingleVoice(false);
#endif
        return;
    }

#ifdef ENABLE_VOICE
    AUDIO_PlaySingleVoice(true);
#endif

    gReducedService = true;

    FUNCTION_Select(FUNCTION_POWER_SAVE);

    ST7565_HardwareReset();

    if (gEeprom.BACKLIGHT_TIME < 61) {
        BACKLIGHT_TurnOff();
    }
}
