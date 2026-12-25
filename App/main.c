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

#include <stdint.h>
#include <string.h>
#include <stdio.h>     // NULL

#include "audio.h"
#include "board.h"
#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG
    #include "app/rxtx_log.h"
#endif
#include "misc.h"
#include "radio.h"
#include "settings.h"
#include "version.h"
#ifdef ENABLE_FEAT_F4HWN_OVERLAY_INFO
    #include "stack_usage.h"
#endif

#ifdef ENABLE_FEAT_F4HWN
    #ifdef ENABLE_FMRADIO
        #include "app/action.h"
        #include "ui/ui.h"
    #endif
    #ifdef ENABLE_SPECTRUM
        #include "app/spectrum.h"
    #endif
    #include "app/chFrScanner.h"
#endif

#include "app/app.h"
#include "app/aprs.h"
#include "app/dtmf.h"

#include "driver/backlight.h"
#include "driver/bk4819.h"
#include "driver/gpio.h"
#include "driver/st7565.h"
#include "driver/system.h"
#include "driver/systick.h"
#include "driver/py25q16.h"
#ifdef ENABLE_FEAT_F4HWN_MULTIBOOT
    #include "driver/mb_flash.h"
    #include "ui/multiboot.h"
#endif
#ifdef ENABLE_FEAT_F4HWN_FW_ASSETS
    #include "fw_assets.h"
#endif
#ifdef ENABLE_FEAT_F4HWN_OVERLAY_APPS
    #include "apps/app_menu.h"
    #include "apps/app_overlay.h"
#endif
#ifdef ENABLE_UART
    #include "driver/uart.h"
#endif
#ifdef ENABLE_USB
    #include "app/uart.h"
    #include "driver/vcp.h"
#endif
#include "helper/battery.h"
#include "helper/boot.h"

#include "ui/lock.h"
#include "ui/welcome.h"
#include "ui/menu.h"
#ifdef ENABLE_FEAT_K10_GPS
    #include "app/gps.h"
#endif

#include "external/printf/printf.h"

void _putchar(__attribute__((unused)) char c)
{

#ifdef ENABLE_UART
    UART_Send((uint8_t *)&c, 1);
#endif

}

/* K10: does the SPI flash hold an F4HWN config? F4HWN keeps its version
 * string at 0xA160: "v<digit>...", at least one '.', zero padded to 16 bytes
 * (written with strncpy). The stock firmware keeps 999 x 64-byte channels from
 * 0x000000, so 0xA160 is either erased (0xFF) or the middle of channel 645
 * (name tail, then non-zero channel data): neither matches. Only the version
 * format is checked, not its value, so a config written by another F4HWN
 * version (firmware update, CHIRP upload) is recognised. */
static bool K10_HasF4hwnConfig(void)
{
    char v[16];
    bool dot = false;
    uint8_t i = 2;

    PY25Q16_ReadBuffer(0x00A160, v, sizeof(v));

    if (v[0] != 'v' || v[1] < '0' || v[1] > '9')
        return false;

    for (; i < sizeof(v) && v[i] != '\0'; i++)
    {
        if (v[i] < 0x20 || v[i] > 0x7E)
            return false;
        if (v[i] == '.')
            dot = true;
    }

    for (; i < sizeof(v); i++)
        if (v[i] != '\0')
            return false;

    return dot;
}

void Main(void)
{
#ifdef ENABLE_FEAT_F4HWN_OVERLAY_INFO
    STACK_WatermarkInit();
#endif
    SYSTICK_Init();
    BOARD_Init();

    // K10 bring-up: clear any leftover bootloader content before the app draws.
    // OPEN ISSUE: on the K10 LCD only one 8 px page renders (bottom of the
    // panel) although 8 pages are written: the 0xB0|page page-select does not
    // advance the physical page as the ST7565 driver assumes. Page/row
    // addressing must be adapted to the K10 controller (extract the stock blit).
    ST7565_FillScreen(0x00);
    ST7565_BlitFullScreen();

#ifdef ENABLE_FEAT_F4HWN_MULTIBOOT
#if defined(BOARD_UV_K10_PRO)
    /* Finish a power-interrupted K10 calibration restore before any code reads
     * RFPARA. A valid journal marker always points to a fully CRC-checked copy. */
    (void)MB_K10CalibrationRecover();
#endif

    /* Resolve the active settings bank BEFORE any EEPROM/settings access
     * below. This also adopts a normally-flashed firmware as slot 0 (discreet
     * self-backup) when the running image isn't the slot the marker points to.
     * Calibration stays shared regardless of the selected bank. */
    PY25Q16_SetBankBase(MB_BankBase(MB_BootResolveState()));
#endif
#ifdef ENABLE_FEAT_F4HWN_FW_ASSETS
    /* Fonts and menu texts come from the asset zone of the running slot.
     * Screens drawn before this point (multiboot backup / state error) are
     * blank: the assets of a freshly flashed firmware are written by UV Studio
     * once it runs. */
    FW_ASSETS_Init(MB_GetRunningSlot());
#endif

#ifdef ENABLE_UART
    UART_Init();
    UART_Send(UART_Version, strlen(UART_Version));
#endif
#ifdef ENABLE_USB
    VCP_Init();
#endif

#if defined(ENABLE_USB) && defined(ENABLE_FEAT_F4HWN_FW_ASSETS)
    /* A freshly flashed firmware has no matching assets yet.  UV Studio sends
     * them over VCP immediately after the DFU reboot, but the normal command
     * service only starts once all radio initialisation has completed.  Give
     * the installer an early service window so a reset or a slow peripheral
     * cannot make the host time out before the main loop is reached. */
    if (!FW_ASSETS_IsValid())
    {
        for (uint32_t waitMs = 0; waitMs < 30000u && !FW_ASSETS_IsValid(); waitMs++)
        {
            UART_ServiceCommands();
            SYSTEM_DelayMs(1);
        }
    }
#endif

    // Not implementing authentic device checks

    memset(gDTMF_String, '-', sizeof(gDTMF_String));
    gDTMF_String[sizeof(gDTMF_String) - 1] = 0;

    BK4819_Init();

    BOARD_ADC_GetBatteryInfo(&gBatteryCurrentVoltage, &gBatteryCurrent);

    /* K10: checked BEFORE SETTINGS_InitEEPROM, which writes the version string
     * at 0xA160 whenever it differs from this firmware's. */
    const bool k10StockFlash = !K10_HasF4hwnConfig();

#ifdef ENABLE_FEAT_F4HWN_MULTIBOOT_HOT_CFG
    SETTINGS_InitEEPROM(false);
#else
    SETTINGS_InitEEPROM();
#endif

    /* K10 coming from the stock firmware (or erased config): F4HWN would read
     * the stock codeplug as garbage, so write clean F4HWN defaults once. The
     * factory reset erases the 0xA000 sector, version string included, so write
     * it back (otherwise the next boot would reset again), then reboot to load
     * the defaults like the menu reset does. An F4HWN config of any version is
     * kept, as on the UV-K1: SETTINGS_InitEEPROM above handles the version
     * change. */
    if (k10StockFlash)
    {
        SETTINGS_FactoryReset(true);

        char newVersion[16] = {0};
        strncpy(newVersion, VERSION_STRING_2, sizeof(newVersion));
        PY25Q16_WriteBuffer(0x00A160, newVersion, sizeof(newVersion), false);

        NVIC_SystemReset();
    }

#ifdef ENABLE_FEAT_K10_GPS
    GPS_Init();   // non-blocking presence probe also distinguishes K10 Basic
#endif

#ifdef ENABLE_FEAT_F4HWN_APRS
    APRS_Init();  // AprsRx setting and APRS log, before an app resumes; the main loop starts RX when AprsRx is on
#endif

#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG
    RXTX_LOG_Init();
#endif

    #ifdef ENABLE_FEAT_F4HWN
        gDW = gEeprom.DUAL_WATCH;
        gCB = gEeprom.CROSS_BAND_RX_TX;
    #endif

    SETTINGS_LoadCalibration();

    RADIO_ConfigureChannel(0, VFO_CONFIGURE_RELOAD);
    RADIO_ConfigureChannel(1, VFO_CONFIGURE_RELOAD);

    RADIO_SelectVfos();

    RADIO_SetupRegisters(true);

    for (unsigned int i = 0; i < ARRAY_SIZE(gBatteryVoltages); i++)
        BOARD_ADC_GetBatteryInfo(&gBatteryVoltages[i], &gBatteryCurrent);

    BATTERY_GetReadings(false);

    BOOT_Mode_t  BootMode = BOOT_GetMode();

#ifdef ENABLE_FEAT_F4HWN_OVERLAY_APPS
    /* Settle a run cut by switching the radio off inside an app now, before a
     * boot mode or the multiboot selector: its config is committed, and the
     * app starts again at the end of the boot, unless a key or PTT is held
     * (EXIT, or a boot mode). */
    const bool    AppKeyHeld    = KEYBOARD_Poll() != KEY_INVALID || GPIO_IsPttPressed();
    const uint8_t AppResumeSlot = APP_ResumeOverlay();
#endif

#ifdef ENABLE_FEAT_F4HWN_MULTIBOOT
    /* Run before the welcome screen and the normal application UI. EXIT from
     * the selector simply resumes this boot as if no special mode was held. */
    if (BootMode == BOOT_MODE_MULTIBOOT)
    {
        BOOT_ProcessMode(BootMode);
        BootMode = BOOT_MODE_NORMAL;
    }
#endif

#ifdef ENABLE_FEAT_F4HWN_RESCUE_OPS
    if (BootMode == BOOT_MODE_RESCUE_OPS)
    {
        gEeprom.MENU_LOCK = !gEeprom.MENU_LOCK;
        SETTINGS_SaveSettings();
    }

    /*
    if(gEeprom.MENU_LOCK == true) // Force Main Only
    {
        gEeprom.DUAL_WATCH = 0;
        gEeprom.CROSS_BAND_RX_TX = 0;
        //gFlagReconfigureVfos = true;
        //gUpdateStatus        = true;
    }
    */
#endif

#ifdef ENABLE_FEAT_F4HWN_RESCUE_OPS
    if (BootMode == BOOT_MODE_F_LOCK && gEeprom.MENU_LOCK == true)
    {
        BootMode = BOOT_MODE_NORMAL;
    }
#endif

    if (BootMode == BOOT_MODE_F_LOCK)
    {

        gF_LOCK = true;            // flag to say include the hidden menu items
        #ifdef ENABLE_FEAT_F4HWN
            gEeprom.KEY_LOCK = 0;
            SETTINGS_SaveSettings();
            #ifdef ENABLE_FEAT_F4HWN_MENU_CAT
                gMenuLevel    = MENU_LEVEL_ITEMS;
                gMenuCategory = CAT_ALL;
            #endif
            gMenuCursor = UI_MENU_GetMenuIdx(FIRST_HIDDEN_MENU_ITEM);
            gSubMenuSelection = gSetting_F_LOCK;
        #endif
    }

    // build the current menu view (Etape 1: vue = All, identite)
    UI_MENU_BuildView();

    // wait for user to release all butts before moving on
    if (GPIO_IsPttPressed() ||
         KEYBOARD_Poll() != KEY_INVALID ||
         BootMode != BOOT_MODE_NORMAL)
    {   // keys are pressed
        UI_DisplayReleaseKeys();
        BACKLIGHT_TurnOn();

        // 500ms
        for (int i = 0; i < 50;)
        {
            i = (!GPIO_IsPttPressed() && KEYBOARD_Poll() == KEY_INVALID) ? i + 1 : 0;
            SYSTEM_DelayMs(10);
        }
        gKeyReading0 = KEY_INVALID;
        gKeyReading1 = KEY_INVALID;
        gDebounceCounter = 0;
    }

#ifdef K10_KNOB_POWER_SWITCH
    // K10: the knob is on here (K10_KnobInit sleeps otherwise), but after a
    // quick OFF/ON the switched rail can still be ramping up. Checked before
    // the battery level: that reading is not a flat battery.
    if (gBatteryVoltageAverage < K10_MAIN_POWER_OFF_VOLTAGE)
        K10_RestartWhenRailUp();
#endif
    if (!gChargingWithTypeC && gBatteryDisplayLevel == 0)
    {
        FUNCTION_Select(FUNCTION_POWER_SAVE);

        if (gEeprom.BACKLIGHT_TIME < 61) // backlight is not set to be always on
            BACKLIGHT_TurnOff();    // turn the backlight OFF
        else
            BACKLIGHT_TurnOn();     // turn the backlight ON

        gReducedService = true;
    }
    else
    {
        /* Start the welcome timeout when the welcome screen is actually
         * drawn.  K10 initialisation is long enough to consume a counter
         * started near the beginning of Main(), leaving no time for the logo. */
        boot_counter_10ms = 250;   // 2.5 sec
        UI_DisplayWelcome();

        BACKLIGHT_TurnOn();

#ifdef ENABLE_FEAT_F4HWN
        if (gEeprom.POWER_ON_DISPLAY_MODE != POWER_ON_DISPLAY_MODE_NONE && gEeprom.POWER_ON_DISPLAY_MODE != POWER_ON_DISPLAY_MODE_SOUND)
#else
        if (gEeprom.POWER_ON_DISPLAY_MODE != POWER_ON_DISPLAY_MODE_NONE)
#endif
        {   // 2.55 second boot-up screen
            while (boot_counter_10ms > 0)
            {
                if (KEYBOARD_Poll() != KEY_INVALID)
                {   // halt boot beeps
                    boot_counter_10ms = 0;
                    break;
                }
            }
            RADIO_SetupRegisters(true);
        }

#ifdef ENABLE_PWRON_PASSWORD
        if (gEeprom.POWER_ON_PASSWORD < 1000000)
        {
            bIsInLockScreen = true;
            UI_DisplayLock();
            bIsInLockScreen = false;

            // 500ms
            for (int i = 0; i < 50;)
            {
                i = (GPIO_CheckBit(&GPIOC->DATA, GPIOC_PIN_PTT) && KEYBOARD_Poll() == KEY_INVALID) ? i + 1 : 0;
                SYSTEM_DelayMs(10);
            }
            gKeyReading0 = KEY_INVALID;
            gKeyReading1 = KEY_INVALID;
            gDebounceCounter = 0;
        }
#endif

        BOOT_ProcessMode(BootMode);

        if (gEeprom.AUTO_KEYPAD_LOCK && !gEeprom.KEY_LOCK)
            gKeyLockCountdown = gEeprom.AUTO_KEYPAD_LOCK * 30; // 15 seconds step

        // GPIO_ClearBit(&GPIOA->DATA, GPIOA_PIN_VOICE_0);

        gUpdateStatus = true;

#ifdef ENABLE_VOICE
        {
            uint16_t Channel;

            AUDIO_SetVoiceID(0, VOICE_ID_WELCOME);

            Channel = gEeprom.ScreenChannel[gEeprom.TX_VFO];
            if (IS_MR_CHANNEL(Channel))
            {
                AUDIO_SetVoiceID(1, VOICE_ID_CHANNEL_MODE);
                AUDIO_SetDigitVoice(2, Channel + 1);
            }
            else if (IS_FREQ_CHANNEL(Channel))
                AUDIO_SetVoiceID(1, VOICE_ID_FREQUENCY_MODE);

            AUDIO_PlaySingleVoice(0);
        }
#endif

#ifdef ENABLE_NOAA
        RADIO_ConfigureNOAA();
#endif
    }

    #ifdef ENABLE_FEAT_F4HWN_RESUME_STATE
        if (gEeprom.CURRENT_STATE == 2 || gEeprom.CURRENT_STATE == 5)
            CHFRSCANNER_ScanRange();

        switch (gEeprom.CURRENT_STATE) {
            case 1:
                gEeprom.SCAN_LIST_DEFAULT = gEeprom.CURRENT_LIST;
                CHFRSCANNER_Start(true, SCAN_FWD);
                break;

            case 2:
                CHFRSCANNER_Start(true, SCAN_FWD);
                break;

            #ifdef ENABLE_FMRADIO
                case 3:
                    ACTION_FM();
                    GUI_SelectNextDisplay(gRequestDisplayScreen);
                    break;
            #endif

            #ifdef ENABLE_SPECTRUM
                case 4:
                case 5:
                    APP_RunSpectrum();
                    break;
            #endif

            default:
                // No action for CURRENT_STATE == 0 or other unexpected values
                break;
        }
    #endif

#ifdef ENABLE_FEAT_F4HWN_OVERLAY_APPS
    // Back into the overlay app the radio was switched off in. Not on a new
    // firmware whose assets are not written yet: UV Studio, which writes them
    // right after the flash, waits for the main loop to answer it, and the
    // app would draw blank text.
    if (AppResumeSlot < APP_SLOT_COUNT && !AppKeyHeld && !gReducedService
#ifdef ENABLE_FEAT_F4HWN_FW_ASSETS
        && FW_ASSETS_IsValid()
#endif
       )
    {
        // From the Apps menu, as if launched there: its EXIT comes back to it
        APP_MenuOpen(AppResumeSlot);
        gUpdateStatus  = true;
        gUpdateDisplay = true;
    }
#endif

    while (true) {
        APP_Update();

        APRS_BgPoll();   /* background Bell 202 APRS decode (no-op unless armed) */

        if (gNextTimeslice) {

            APP_TimeSlice10ms();

            if (gNextTimeslice_500ms) {
                APP_TimeSlice500ms();
            }
        }
    }
}
