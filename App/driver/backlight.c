/* Copyright 2025 muzkr https://github.com/muzkr
 * Copyright 2023 Dual Tachyon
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

#include "driver/backlight.h"
#include "py32f071_ll_system.h"
#include "py32f071_ll_dma.h"
#include "py32f071_ll_bus.h"
#include "py32f071_ll_tim.h"
#include "driver/gpio.h"
#include "driver/systick.h"
#include "settings.h"
#include "external/printf/printf.h"

#ifdef ENABLE_FEAT_F4HWN
    #include "driver/system.h"
    #include "audio.h"
    #include "misc.h"
#endif

// this is decremented once every 500ms
uint16_t gBacklightCountdown_500ms = 0;
bool gUpdateBacklight = false;
bool backlightOn;

static uint8_t currentIndex = 0;
static int16_t currentBrightness = 0;
static int16_t targetBrightness = 0;
static int16_t fadeStep = 0;

static void BACKLIGHT_SetHardwareBrightness(uint8_t brightness);
static void K10_RGB_Set(uint8_t brightness);

// UV-K10 Pro RGB LCD backlight, mirrored from the stock firmware:
//   red   = PB6  -> TIM1_CH3 (AF11)
//   green = PA15 -> TIM2_CH1 (AF2)
//   blue  = PB5  -> TIM3_CH2 (AF1)
// PWM: PSC 15 (48 MHz -> 3 MHz), ARR 2499 (~1.2 kHz).
#define K10_RGB_PERIOD 2500u
/* A single K10 colour channel first becomes reliably visible around the old
 * BLMax 8 value (150/255).  Unlike the UV-K1 backlight, lower PWM duties do
 * not produce useful light on this panel. */
#define K10_RGB_VISIBLE_MIN 150u

static uint8_t k10RgbRed   = 255u;
static uint8_t k10RgbGreen = 255u;
static uint8_t k10RgbBlue  = 0u;

static void K10_RGB_PinAF(GPIO_TypeDef *port, uint32_t pin, uint32_t af)
{
    LL_GPIO_SetPinMode(port, pin, LL_GPIO_MODE_ALTERNATE);
    LL_GPIO_SetPinOutputType(port, pin, LL_GPIO_OUTPUT_PUSHPULL);
    LL_GPIO_SetPinSpeed(port, pin, LL_GPIO_SPEED_FREQ_VERY_HIGH);
    if (pin <= LL_GPIO_PIN_7)
        LL_GPIO_SetAFPin_0_7(port, pin, af);
    else
        LL_GPIO_SetAFPin_8_15(port, pin, af);
}

static void K10_RGB_TimerInit(TIM_TypeDef *tim, uint32_t channel)
{
    LL_TIM_SetPrescaler(tim, 15u);
    LL_TIM_SetAutoReload(tim, K10_RGB_PERIOD - 1u);
    LL_TIM_EnableARRPreload(tim);
    LL_TIM_OC_SetMode(tim, channel, LL_TIM_OCMODE_PWM1);
    LL_TIM_OC_EnablePreload(tim, channel);
    LL_TIM_CC_EnableChannel(tim, channel);
    LL_TIM_GenerateEvent_UPDATE(tim);
    LL_TIM_EnableCounter(tim);
}

static void K10_RGB_Init(void)
{
    LL_IOP_GRP1_EnableClock(LL_IOP_GRP1_PERIPH_GPIOA | LL_IOP_GRP1_PERIPH_GPIOB);
    LL_APB1_GRP2_EnableClock(LL_APB1_GRP2_PERIPH_TIM1);
    LL_APB1_GRP1_EnableClock(LL_APB1_GRP1_PERIPH_TIM2 | LL_APB1_GRP1_PERIPH_TIM3);

    K10_RGB_PinAF(GPIOB, LL_GPIO_PIN_6,  LL_GPIO_AF_11);
    K10_RGB_PinAF(GPIOA, LL_GPIO_PIN_15, LL_GPIO_AF_2);
    K10_RGB_PinAF(GPIOB, LL_GPIO_PIN_5,  LL_GPIO_AF_1);

    K10_RGB_TimerInit(TIM1, LL_TIM_CHANNEL_CH3);
    LL_TIM_EnableAllOutputs(TIM1);
    K10_RGB_TimerInit(TIM2, LL_TIM_CHANNEL_CH1);
    K10_RGB_TimerInit(TIM3, LL_TIM_CHANNEL_CH2);
}

static uint32_t K10_RGB_Compare(uint8_t component, uint8_t dominant,
                                uint8_t brightness)
{
    if (component == 0u || dominant == 0u || brightness == 0u)
        return 0u;

    /* RGB selects the hue, BLMax selects the intensity.  Normalising against
     * the dominant component preserves the requested colour ratios without
     * attenuating the backlight a second time. */
    const uint32_t numerator = (uint32_t)component * brightness * K10_RGB_PERIOD;
    const uint32_t denominator = (uint32_t)dominant * 255u;
    return (numerator + denominator / 2u) / denominator;
}

static void K10_RGB_Set(uint8_t brightness)
{
    uint8_t dominant = k10RgbRed;
    if (k10RgbGreen > dominant)
        dominant = k10RgbGreen;
    if (k10RgbBlue > dominant)
        dominant = k10RgbBlue;

    uint8_t physicalBrightness = 0u;
    if (brightness != 0u && dominant != 0u)
    {
        physicalBrightness = (uint8_t)(K10_RGB_VISIBLE_MIN +
            (((255u - K10_RGB_VISIBLE_MIN) * brightness + 127u) / 255u));
    }

    LL_TIM_OC_SetCompareCH3(TIM1, K10_RGB_Compare(
        k10RgbRed, dominant, physicalBrightness));
    LL_TIM_OC_SetCompareCH1(TIM2, K10_RGB_Compare(
        k10RgbGreen, dominant, physicalBrightness));
    LL_TIM_OC_SetCompareCH2(TIM3, K10_RGB_Compare(
        k10RgbBlue, dominant, physicalBrightness));
}

void BACKLIGHT_K10_HardOff(void)
{
    K10_RGB_Set(0u);
    GPIO_TurnOffBacklight();
}

#ifdef ENABLE_FEAT_F4HWN
    // Power-on fade-in tuning.
    // STEPS  = number of intermediate brightness stops (smoothness).
    // STEP_MS = pacing between stops.
    // STEPS * STEP_MS ~= total fade duration in ms.
    #define BL_STARTUP_FADE_STEPS   40
    #define BL_STARTUP_FADE_STEP_MS 12
    // The RGB timer has enough resolution below this value, but the LCD
    // backlight is not visibly lit there during the first boot frames.
    #define BL_STARTUP_VISIBLE_MIN  8
#endif

#ifdef ENABLE_FEAT_F4HWN
    const uint8_t value[] = {
        0,    // 0 off
        8,    // 1 visible in the dark
        16,   // 2
        24,   // 3
        32,   // 4
        48,   // 5
        72,   // 6
        104,  // 7
        150,  // 8
        200,  // 9
        255   // 10 max
    };
#endif

#ifdef ENABLE_FEAT_F4HWN_SLEEP
    uint16_t gSleepModeCountdown_500ms = 0;
#endif

void BACKLIGHT_InitHardware()
{
    K10_RGB_Init();
    K10_RGB_Set(0u);
}

static void BACKLIGHT_Sound(void)
{
    if (gEeprom.POWER_ON_DISPLAY_MODE == POWER_ON_DISPLAY_MODE_SOUND ||
        gEeprom.POWER_ON_DISPLAY_MODE == POWER_ON_DISPLAY_MODE_ALL
#ifdef ENABLE_FEAT_F4HWN_LOGO
        || gEeprom.POWER_ON_DISPLAY_MODE == POWER_ON_DISPLAY_MODE_LOGO
#endif
    )
    {
        AUDIO_PlayBeep(BEEP_880HZ_60MS_TRIPLE_BEEP);
        AUDIO_PlayBeep(BEEP_880HZ_60MS_TRIPLE_BEEP);
    }

    gK5startup = false;
}

void BACKLIGHT_UpdateTickless(void) {
    while(gUpdateBacklight) {
        BACKLIGHT_Update();
        SYSTEM_DelayMs(10);
    }
}

#ifdef ENABLE_FEAT_F4HWN
// Soft, progressive power-on fade-in.
// Starts at the first visible PWM level, then ramps to targetBrightness using
// a smoothstep (3x^2 - 2x^3) easing curve. Avoiding sub-PWM values removes the
// apparent pause between drawing the welcome screen and lighting it.
static void BACKLIGHT_FadeInStartup(void)
{
    const int16_t from = targetBrightness < BL_STARTUP_VISIBLE_MIN
        ? targetBrightness
        : BL_STARTUP_VISIBLE_MIN;
    const int16_t span = targetBrightness - from;

    currentBrightness = from;
    BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);

    if (span <= 0) {
        gUpdateBacklight = false;
        return;
    }

    for (uint16_t s = 1; s < BL_STARTUP_FADE_STEPS; s++) {
        // x in Q8 (0..256), e = smoothstep(x) in Q16 (0..65536)
        uint32_t x = (uint32_t)s * 256 / BL_STARTUP_FADE_STEPS;
        uint32_t e = (x * x * (768 - 2 * x)) >> 8;
        currentBrightness = from + (int16_t)(((uint32_t)span * e) >> 16);
        BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);
        SYSTEM_DelayMs(BL_STARTUP_FADE_STEP_MS);
    }

    currentBrightness = targetBrightness;
    BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);
    gUpdateBacklight = false;
}
#endif

void BACKLIGHT_TurnOn(void)
{
    #ifdef ENABLE_FEAT_F4HWN_SLEEP
        gSleepModeCountdown_500ms = gSetting_set_off * 120;
    #endif

    #ifdef ENABLE_FEAT_F4HWN
        gBacklightBrightnessOld = BACKLIGHT_GetBrightness();
    #endif

    if (gEeprom.BACKLIGHT_TIME == 0) {
        BACKLIGHT_TurnOff();
        #ifdef ENABLE_FEAT_F4HWN
            /* Multiboot can request a progress backlight before settings have
             * been loaded, while gEeprom is still all zero.  Do not consume
             * the one-shot startup fade/sound in that bootstrap state: the
             * real call after SETTINGS_InitEEPROM must still perform it. */
            if (gK5startup == true && gEeprom.BACKLIGHT_MAX != 0)
            {
                BACKLIGHT_Sound();
            }
        #endif
        return;
    }

    backlightOn = true;

    BACKLIGHT_SetBrightness(gEeprom.BACKLIGHT_MAX);

#ifdef ENABLE_FEAT_F4HWN
    if(gK5startup == true)
#else
    static bool startup = true;
    
    if(startup)
#endif
    {
#ifdef ENABLE_FEAT_F4HWN
        BACKLIGHT_FadeInStartup();
        BACKLIGHT_Sound();
#else
        BACKLIGHT_UpdateTickless();
        startup = false;
#endif
    }

    switch (gEeprom.BACKLIGHT_TIME) {
        default:
        case 1 ... 60:  // 5 sec * value
            gBacklightCountdown_500ms = 1 + (gEeprom.BACKLIGHT_TIME * 5) * 2;
            break;
        case 61:    // always on
            gBacklightCountdown_500ms = 0;
            break;
    }
}

void BACKLIGHT_TurnOff()
{
    BACKLIGHT_SetBrightness(gEeprom.BACKLIGHT_MIN);
    gBacklightCountdown_500ms = 0;
    backlightOn = false;
}

bool BACKLIGHT_IsOn()
{
    return backlightOn;
}

static void BACKLIGHT_SetHardwareBrightness(uint8_t brightness)
{
    K10_RGB_Set(brightness);
}

void BACKLIGHT_SetRGB(uint8_t red, uint8_t green, uint8_t blue)
{
    k10RgbRed   = red;
    k10RgbGreen = green;
    k10RgbBlue  = blue;
    BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);
}

void BACKLIGHT_PreviewRGB(uint8_t red, uint8_t green, uint8_t blue)
{
    k10RgbRed   = red;
    k10RgbGreen = green;
    k10RgbBlue  = blue;

    /* Preview at the configured BLMax, using the exact same PWM path as the
     * colour that remains after leaving SetRGB. */
    BACKLIGHT_SetBrightness(gEeprom.BACKLIGHT_MAX);
    BACKLIGHT_UpdateTickless();
}

void BACKLIGHT_GetRGB(uint8_t *red, uint8_t *green, uint8_t *blue)
{
    if (red != NULL)
        *red = k10RgbRed;
    if (green != NULL)
        *green = k10RgbGreen;
    if (blue != NULL)
        *blue = k10RgbBlue;
}

void BACKLIGHT_Update(void)
{
    if (gUpdateBacklight) {
        currentBrightness += fadeStep;

        if ((fadeStep > 0 && currentBrightness >= targetBrightness) || 
            (fadeStep < 0 && currentBrightness <= targetBrightness)) {
            currentBrightness = targetBrightness;
            gUpdateBacklight = false;
        }

        BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);
    }
}

void BACKLIGHT_SetBrightness(uint8_t targetIndex)
{
    const int16_t requestedBrightness = value[targetIndex];

    if (currentIndex == targetIndex)
    {
        targetBrightness = requestedBrightness;

        /* RGB preview and the K10 hard-off path can alter the physical PWM
         * without changing the logical brightness index.  When no fade is in
         * progress, make the logical value authoritative again instead of
         * returning with a stale (often zero) currentBrightness. */
        if (!gUpdateBacklight)
        {
            currentBrightness = targetBrightness;
            BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);
        }
        return;
    }

    currentIndex = targetIndex;
    targetBrightness = requestedBrightness;

    int16_t diff = targetBrightness - currentBrightness;

    if (diff == 0) {
        gUpdateBacklight = false;
        BACKLIGHT_SetHardwareBrightness((uint8_t)currentBrightness);
        return;
    }
    
    fadeStep = diff > 0 ? -(-diff >> 4) : diff >> 4;

    gUpdateBacklight = true;
}

uint8_t BACKLIGHT_GetBrightness(void)
{
    return currentIndex;
}
