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

#include <string.h>

#ifdef ENABLE_FMRADIO
    #include "app/fm.h"
#endif
#include "board.h"
#ifdef ENABLE_FEAT_F4HWN_OVERLAY_APPS
    #include "apps/app_overlay.h"
#endif
#ifdef ENABLE_FEAT_F4HWN_APRS
    #include "app/aprs.h"
#endif
#include "py32f071_ll_bus.h"
#include "py32f071_ll_gpio.h"
#include "py32f071_ll_rcc.h"
#include "py32f071_ll_adc.h"
#include "driver/voice.h"
#include "driver/backlight.h"
#ifdef ENABLE_FMRADIO
    #include "driver/bk1080.h"
#endif

#include "driver/crc.h"
#include "driver/py25q16.h"
#include "driver/flash.h"
#include "driver/gpio.h"
#include "driver/system.h"
#include "driver/st7565.h"
#include "frequencies.h"
#include "helper/battery.h"
#include "misc.h"
#include "settings.h"
#if defined(ENABLE_OVERLAY)
    #include "sram-overlay.h"
#endif

// UV-K10 Pro clock sanity gate. The bootloader runs SYSCLK = PLL = HSE x 3 and
// hardcodes SystemCoreClock to 48 MHz (confirmed in the stock firmware), so the
// HSE input is 16 MHz. The PY32 CMSIS/HAL default HSE_VALUE is 24 MHz, which would
// make the clock read as 72 MHz (wrong UART BRR / peripheral timings), so it is
// forced to 16 MHz by add_compile_definitions() in the top CMakeLists. If that
// ever stops reaching the clock code the 24 MHz default silently returns; break
// the build loudly rather than ship that. See the uv-k10-pro-clock-48-72 study.
_Static_assert(HSE_VALUE == 16000000U,
    "UV-K10 Pro: HSE input is 16 MHz, not 24 (set HSE_VALUE=16000000U in CMake)");

#if defined(ENABLE_OVERLAY)
    void BOARD_FLASH_Init(void)
    {
        FLASH_Init(FLASH_READ_MODE_1_CYCLE);
        FLASH_ConfigureTrimValues();
        SYSTEM_ConfigureClocks();

        overlay_FLASH_MainClock       = 48000000;
        overlay_FLASH_ClockMultiplier = 48;

        FLASH_Init(FLASH_READ_MODE_2_CYCLE);
    }
#endif

void BOARD_GPIO_Init(void)
{
    LL_IOP_GRP1_EnableClock(
        LL_IOP_GRP1_PERIPH_GPIOA   //
        | LL_IOP_GRP1_PERIPH_GPIOB //
        | LL_IOP_GRP1_PERIPH_GPIOC //
        | LL_IOP_GRP1_PERIPH_GPIOF //
    );

    LL_GPIO_InitTypeDef InitStruct;
    LL_GPIO_StructInit(&InitStruct);
    InitStruct.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
    InitStruct.Speed = LL_GPIO_SPEED_FREQ_VERY_HIGH;

    // Keep every RGB backlight channel dark until the UI turns it on.
    LL_GPIO_ResetOutputPin(GPIOA, LL_GPIO_PIN_15);
    LL_GPIO_ResetOutputPin(GPIOB, LL_GPIO_PIN_6 | LL_GPIO_PIN_5);

    /* Keep the backlight dark from the first possible GPIO write.  Its pin can
     * otherwise float while the rest of the board GPIOs are being configured. */
    LL_GPIO_ResetOutputPin(GPIOF, LL_GPIO_PIN_8);
    InitStruct.Mode = LL_GPIO_MODE_OUTPUT;
    InitStruct.Pull = LL_GPIO_PULL_NO;
    InitStruct.Pin = LL_GPIO_PIN_8;
    LL_GPIO_Init(GPIOF, &InitStruct);

    InitStruct.Pull = LL_GPIO_PULL_UP;

    // ---------------------
    // Input pins

    InitStruct.Mode = LL_GPIO_MODE_INPUT;

    // Keypad rows: PB15:12
    InitStruct.Pin = LL_GPIO_PIN_15 | LL_GPIO_PIN_14 | LL_GPIO_PIN_13 | LL_GPIO_PIN_12;
    LL_GPIO_Init(GPIOB, &InitStruct);

    // Keypad 5th row: PA8 (UV-K10 Pro; PA8 is the audio PA on the UV-K1)
    InitStruct.Pin = LL_GPIO_PIN_8;
    LL_GPIO_Init(GPIOA, &InitStruct);

    // PTT: PC13 (UV-K10 Pro; PB10 is USART3/BLE on the K10). Input, pull-up.
    InitStruct.Pin = LL_GPIO_PIN_13;
    LL_GPIO_Init(GPIOC, &InitStruct);

    // -----------------------
    //  Output pins

    LL_GPIO_SetOutputPin(GPIOF, LL_GPIO_PIN_2); // LCD A0 (UV-K10 Pro: PF2, PA6 on the UV-K1)
    LL_GPIO_SetOutputPin(GPIOB, LL_GPIO_PIN_2); // LCD CS

    InitStruct.Mode = LL_GPIO_MODE_OUTPUT;

    // Keypad cols (UV-K10 Pro): PB4, PB3 here; PF8 is configured above and
    // PA14 below (only without ENABLE_SWD). PB5/PB6 are the RGB backlight.
    InitStruct.Pin = LL_GPIO_PIN_4 | LL_GPIO_PIN_3;
    LL_GPIO_Init(GPIOB, &InitStruct);

    // SPI flash CS: PA3
    // Audio PA enable: PA6 (UV-K10 Pro; PA8 is a keypad row)
    InitStruct.Pin = LL_GPIO_PIN_6 | LL_GPIO_PIN_3 | LL_GPIO_PIN_15;
    LL_GPIO_Init(GPIOA, &InitStruct);

    // UV-K10 Pro: I2C CLK PB8, I2C SDA PB9 (the BK4829 is on PF5/PF6)
    // LCD CS: PB2
    InitStruct.Pin = LL_GPIO_PIN_9 | LL_GPIO_PIN_8 | LL_GPIO_PIN_6 | LL_GPIO_PIN_5 | LL_GPIO_PIN_2;
    LL_GPIO_Init(GPIOB, &InitStruct);

    // UV-K10 Pro: no flashlight. PC13 is the PTT input (configured above), so
    // it is NOT driven as an output here.

#ifdef ENABLE_FMRADIO
    // BK1080 SCK: PF5
    // BK1080 SDA: PF6
    InitStruct.Pin = LL_GPIO_PIN_6 | LL_GPIO_PIN_5;
    LL_GPIO_Init(GPIOF, &InitStruct);
#endif

    // BK4829 CS: PF9, CLK: PF5, SDA: PF6 (UV-K10 Pro)
    // LCD A0: PF2 (UV-K10 Pro, found in the stock blit FUN_08000ac0/FUN_08000998)
    InitStruct.Pin = LL_GPIO_PIN_9 | LL_GPIO_PIN_6 | LL_GPIO_PIN_5 | LL_GPIO_PIN_2;
    LL_GPIO_Init(GPIOF, &InitStruct);

#ifndef ENABLE_SWD
    // A14:13
    InitStruct.Pin = LL_GPIO_PIN_14 | LL_GPIO_PIN_13;
    LL_GPIO_Init(GPIOA, &InitStruct);
#endif // ENABLE_SWD
}

void BOARD_ADC_Init(void)
{
    LL_IOP_GRP1_EnableClock(LL_IOP_GRP1_PERIPH_GPIOB);
    LL_GPIO_SetPinMode(GPIOB, LL_GPIO_PIN_0 | LL_GPIO_PIN_1, LL_GPIO_MODE_ANALOG);

    LL_APB1_GRP2_EnableClock(LL_APB1_GRP2_PERIPH_ADC1);
    LL_RCC_SetADCClockSource(LL_RCC_ADC_CLKSOURCE_PCLK_DIV4);

    LL_ADC_SetCommonPathInternalCh(ADC1_COMMON, LL_ADC_PATH_INTERNAL_NONE);
    LL_ADC_SetResolution(ADC1, LL_ADC_RESOLUTION_12B);
    LL_ADC_SetDataAlignment(ADC1, LL_ADC_DATA_ALIGN_RIGHT);
    LL_ADC_SetSequencersScanMode(ADC1, LL_ADC_SEQ_SCAN_DISABLE);
    LL_ADC_REG_SetTriggerSource(ADC1, LL_ADC_REG_TRIG_SOFTWARE);
    LL_ADC_REG_SetContinuousMode(ADC1, LL_ADC_REG_CONV_SINGLE);
    LL_ADC_REG_SetDMATransfer(ADC1, LL_ADC_REG_DMA_TRANSFER_NONE);
    LL_ADC_REG_SetSequencerLength(ADC1, LL_ADC_REG_SEQ_SCAN_DISABLE);
    LL_ADC_REG_SetSequencerDiscont(ADC1, LL_ADC_REG_SEQ_DISCONT_DISABLE);
    LL_ADC_REG_SetSequencerDiscont(ADC1, LL_ADC_REG_SEQ_DISCONT_DISABLE);
    LL_ADC_REG_SetSequencerRanks(ADC1, LL_ADC_REG_RANK_1, LL_ADC_CHANNEL_8);
    LL_ADC_SetChannelSamplingTime(ADC1, LL_ADC_CHANNEL_8, LL_ADC_SAMPLINGTIME_41CYCLES_5);

    LL_ADC_StartCalibration(ADC1);
    while (LL_ADC_IsCalibrationOnGoing(ADC1))
        ;

    LL_ADC_Enable(ADC1);
}

void BOARD_ADC_GetBatteryInfo(uint16_t *pVoltage, uint16_t *pCurrent)
{
#ifdef ENABLE_FEAT_F4HWN_OVERLAY_APPS
    /* An overlay app may hold the ADC on PA4 (RX audio capture): the battery
     * channel back for this conversion, whoever asks for it. */
    const bool capture = APP_AfCaptureYieldAdc();
#endif
#ifdef ENABLE_FEAT_F4HWN_APRS
    /* Background APRS RX samples PA4 from a 9.6 kHz interrupt: mask it and hand
     * channel 8 back, or the battery would read the audio as a low voltage. */
    const bool aprsCapture = APRS_AdcYield();
#endif
    /* EOS may still be set by an earlier conversion. Clear the regular-group
     * flag before starting, then clear that same flag after reading the value. */
    LL_ADC_ClearFlag_EOS(ADC1);
    LL_ADC_REG_StartConversionSWStart(ADC1);
    while (!LL_ADC_IsActiveFlag_EOS(ADC1))
        ;

    *pVoltage = LL_ADC_REG_ReadConversionData12(ADC1);
    LL_ADC_ClearFlag_EOS(ADC1);
    *pCurrent = 0;
#ifdef ENABLE_FEAT_F4HWN_APRS
    if (aprsCapture)
        APRS_AdcResume();
#endif
#ifdef ENABLE_FEAT_F4HWN_OVERLAY_APPS
    if (capture)
        APP_AfCaptureResumeAdc();
#endif
}

void BOARD_Init(void)
{
    BOARD_GPIO_Init();
#ifdef K10_KNOB_POWER_SWITCH
    /* Stock order (FUN_080189a8 -> FUN_080196b8): the knob is checked and its
     * interrupt armed right after the GPIOs, before anything talks to the
     * switched-rail devices.  Knob off: STOP mode, this does not return. */
    K10_KnobInit();
#endif
    /* Blank and initialise the LCD as soon as its GPIOs are available. */
    ST7565_Init();
    BACKLIGHT_InitHardware();
    BOARD_ADC_Init();
#ifdef ENABLE_VOICE
    VOICE_Init();
#endif
    PY25Q16_Init();
#ifdef ENABLE_FMRADIO
    BK1080_Init0();
#endif

#if defined(ENABLE_UART) || defined(ENABLED_AIRCOPY)
    CRC_Init();
#endif

}
