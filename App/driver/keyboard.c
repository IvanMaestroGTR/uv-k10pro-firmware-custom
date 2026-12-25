/* Copyright 2025 muzkr https://github.com/muzkr
 * Copyright 2023 Manuel Jinger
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

#include "driver/gpio.h"
#include "driver/keyboard.h"
#include "driver/systick.h"
#include "driver/i2c.h"
#include "misc.h"

KEY_Code_t gKeyReading0     = KEY_INVALID;
KEY_Code_t gKeyReading1     = KEY_INVALID;
uint16_t   gDebounceCounter = 0;
bool       gWasFKeyPressed  = false;

#ifdef ENABLE_FEAT_F4HWN_K5VIEWER
#include "k5viewer.h"

// Short press: hold key for SERIAL_KEY_SHORT_POLLS calls.
// Must exceed key_debounce_10ms (2) to trigger ProcessKey(key, true, false).
#define SERIAL_KEY_SHORT_POLLS  5

// Long press: hold key for SERIAL_KEY_LONG_POLLS calls.
// Must exceed key_repeat_delay_10ms (40) to trigger ProcessKey(key, true, true).
#define SERIAL_KEY_LONG_POLLS   45

// Packet types for serial key injection (K5Viewer → radio)
#define SERIAL_KEY_TYPE         0x03
#define SERIAL_KEY_TYPE_LONG    0x04
#define SERIAL_GPS_TYPE         0x07
#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG_K5VIEWER
#define SERIAL_FEATURE_TYPE     0x05
#endif

volatile KEY_Code_t gKeyFromSerial      = KEY_INVALID;
#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG_K5VIEWER
volatile uint8_t    gSerialViewerFeatures = 0;
#endif
static   uint8_t    gSerialKeyHoldCount = 0;
static   uint8_t    gSerialKeyLong      = 0;  // 0 = short press, 1 = long press

// Inject a short or long press from serial (UART or VCP).
// KEY_PTT is explicitly blocked — PTT release cannot be guaranteed over serial.
static inline void KEYBOARD_InjectKey(uint8_t keyCode, bool keyLong)
{
    if (keyCode < KEY_INVALID && keyCode != KEY_PTT) {
        gKeyFromSerial      = (KEY_Code_t)keyCode;
        gSerialKeyHoldCount = 0;
        gSerialKeyLong      = keyLong;
    }
}

static int32_t KEYBOARD_ReadI32Le(const uint8_t *bytes)
{
    const uint32_t value = (uint32_t)bytes[0] |
                           ((uint32_t)bytes[1] << 8) |
                           ((uint32_t)bytes[2] << 16) |
                           ((uint32_t)bytes[3] << 24);
    return (int32_t)value;
}

void KEYBOARD_ResetProtocolParser(ParseState_t *state)
{
    state->state = STATE_IDLE;
    state->payload_pos = 0;
}

bool KEYBOARD_ProcessProtocolByte(ParseState_t *state, uint8_t b)
{
    bool connected = false;

    switch (state->state)
    {
        case STATE_IDLE:
            if      (b == 0x55) state->state = STATE_KA_1;
            else if (b == 0xAA) state->state = STATE_KEY_1;
            break;
            
        case STATE_KA_1:
            state->state = (b == 0xAA) ? STATE_KA_2 : STATE_IDLE;
            break;
            
        case STATE_KA_2:
#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG_K5VIEWER
            if (b == 0x00)
                state->state = STATE_KA_3;
            else if (b == SERIAL_FEATURE_TYPE)
                state->state = STATE_KA_FEATURE;
            else
                state->state = STATE_IDLE;
#else
            state->state = (b == 0x00) ? STATE_KA_3 : STATE_IDLE;
#endif
            break;

        case STATE_KA_3:
            if (b == 0x00) {
#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG_K5VIEWER
                gSerialViewerFeatures = 0;
#endif
                connected = true;
            }
            state->state = STATE_IDLE;
            break;

#ifdef ENABLE_FEAT_F4HWN_RXTX_LOG_K5VIEWER
        case STATE_KA_FEATURE:
            gSerialViewerFeatures = b;
            connected = true;
            state->state = STATE_IDLE;
            break;
#endif
            
        case STATE_KEY_1:
            state->state = (b == 0x55) ? STATE_KEY_2 : STATE_IDLE;
            break;
            
        case STATE_KEY_2:
            if (b == SERIAL_KEY_TYPE) {
                state->state = STATE_KEY_3;
            } else if (b == SERIAL_KEY_TYPE_LONG) {
                state->state = STATE_KEY_3L;
            } else if (b == SERIAL_GPS_TYPE) {
                state->state = STATE_GPS;
                state->payload_pos = 0;
            } else {
                state->state = STATE_IDLE;
            }
            break;
            
        case STATE_KEY_3:
        case STATE_KEY_3L:
            KEYBOARD_InjectKey(b, state->state == STATE_KEY_3L);
            connected = true;
            state->state = STATE_IDLE;
            break;

        case STATE_GPS:
            state->payload[state->payload_pos++] = b;
            if (state->payload_pos == sizeof(state->payload)) {
                uint8_t checksum = SERIAL_GPS_TYPE;
                for (uint8_t i = 0; i < sizeof(state->payload) - 1u; i++)
                    checksum ^= state->payload[i];
                if (checksum == state->payload[sizeof(state->payload) - 1u]) {
                    connected = K5VIEWER_SetGps(
                        KEYBOARD_ReadI32Le(state->payload),
                        KEYBOARD_ReadI32Le(state->payload + 4));
                }
                KEYBOARD_ResetProtocolParser(state);
            }
            break;

        default:
            KEYBOARD_ResetProtocolParser(state);
            break;
    }

    return connected;
}
#endif

// UV-K10 Pro keypad matrix, from the stock scan (FUN_08018ad8, init FUN_08018a18).
// It differs from the UV-K1 (cols PB6:3, rows PB15:12):
//   columns (outputs, active low): PF8, PB4, PB3, PA14
//   rows    (inputs, pull-up)    : PB15, PB14, PB13, PB12, PA8
//   zero column (all columns high): side keys on PB15, PB14, PB13
// PB5/PB6 drive the RGB backlight, PF8 is a column (not a backlight), and PA14
// is SWCLK: with ENABLE_SWD the PA14 column does not work.
typedef struct { GPIO_TypeDef *port; uint32_t pin; } KbdPin_t;

static const KbdPin_t kCols[4] = {
    {GPIOF, LL_GPIO_PIN_8}, {GPIOB, LL_GPIO_PIN_4}, {GPIOB, LL_GPIO_PIN_3}, {GPIOA, LL_GPIO_PIN_14},
};
static const KbdPin_t kRows[5] = {
    {GPIOB, LL_GPIO_PIN_15}, {GPIOB, LL_GPIO_PIN_14}, {GPIOB, LL_GPIO_PIN_13},
    {GPIOB, LL_GPIO_PIN_12}, {GPIOA, LL_GPIO_PIN_8},
};

static inline void cols_all_high(void)
{
    for (unsigned int c = 0; c < 4; c++)
        LL_GPIO_SetOutputPin(kCols[c].port, kCols[c].pin);
}

// Bit i set = row i released (pull-up), clear = pressed.
static inline uint32_t read_rows(void)
{
    uint32_t r = 0;
    for (unsigned int i = 0; i < 5; i++)
        if (LL_GPIO_IsInputPinSet(kRows[i].port, kRows[i].pin))
            r |= 1u << i;
    return r;
}

// Stage 1: matrix position -> stock K10 key code (from FUN_08018ad8).
// 0xFF = no key at this position. Rows: PB15, PB14, PB13, PB12, PA8.
#define K10_NOKEY 0xFFu
static const uint8_t kStockCode[5][5] = {
    { 0x18, 0x17, 0x19, K10_NOKEY, K10_NOKEY },   // zero col (side keys)
    { 0x11, 1,    4,    7,         0x0a      },   // col PF8
    { 0x0c, 2,    5,    8,         0x0b      },   // col PB4
    { 0x0d, 3,    6,    9,         K10_NOKEY },   // col PB3
    { 0x12, 0x0e, 0,    0x0f,      0x10      },   // col PA14
};

// Stage 2: stock code -> F4HWN key. Physical keys identified on the radio
// (30/11/2026, K10_KEYPAD_DIAG build):
//   row PB15: MENU 0x11, LEFT 0x0c, RIGHT 0x0d, EXIT 0x12
//   row PA8 : VFO A/B 0x0a, VFO/MEM 0x0b, BAND 0x10
//   * 0x0e, # 0x0f, digits 0..9, side keys 0x18 / 0x17 / 0x19 (blue)
// Match the UV-K1 logical navigation: LEFT = UP, RIGHT = DOWN, # = F.
// VFO A/B, VFO/MEM, BAND and the blue key (third side key) are K10-only keys.
// Build with K10_KEYPAD_DIAG to re-identify keys: every non-digit key then
// types a distinct digit instead.
static KEY_Code_t K10_StockToKey(uint8_t code)
{
    if (code <= 9)
        return (KEY_Code_t)(KEY_0 + code);

    switch (code)
    {
#ifdef K10_KEYPAD_DIAG
        case 0x0b: return KEY_1;
        case 0x0c: return KEY_2;
        case 0x0e: return KEY_3;
        case 0x0f: return KEY_4;
        case 0x10: return KEY_5;
        case 0x11: return KEY_6;
        case 0x12: return KEY_7;
        case 0x0a: return KEY_8;
        case 0x0d: return KEY_9;
#else
        case 0x11: return KEY_MENU;
        case 0x0c: return KEY_UP;     // LEFT, as on UV-K1
        case 0x0d: return KEY_DOWN;   // RIGHT, as on UV-K1
        case 0x12: return KEY_EXIT;
        case 0x0e: return KEY_STAR;
        case 0x0f: return KEY_F;      // #
        case 0x0a: return KEY_K10_AB;
        case 0x0b: return KEY_K10_VM;
        case 0x10: return KEY_K10_BAND;
#endif
        case 0x18: return KEY_SIDE1;
        case 0x17: return KEY_SIDE2;
        case 0x19: return KEY_K10_SIDE3;   // blue side key
        default:   return KEY_INVALID;
    }
}

KEY_Code_t KEYBOARD_Poll(void)
{
#ifdef ENABLE_FEAT_F4HWN_K5VIEWER
    // Serial-injected key: hold it for SHORT or LONG polls depending on press type,
    // so the debounce counter in app.c reaches the right threshold:
    //   - Short: key_debounce_10ms (2)  → ProcessKey(key, true, false)
    //   - Long:  key_repeat_delay_10ms (40) → ProcessKey(key, true, true)
    // Once the hold count is exhausted we clear it — next call returns KEY_INVALID,
    // which triggers the release path in app.c naturally.
    if (gKeyFromSerial != KEY_INVALID) {
        KEY_Code_t injected  = gKeyFromSerial;
        uint8_t    threshold = gSerialKeyLong ? SERIAL_KEY_LONG_POLLS : SERIAL_KEY_SHORT_POLLS;
        if (++gSerialKeyHoldCount >= threshold) {
            gKeyFromSerial      = KEY_INVALID;
            gSerialKeyHoldCount = 0;
            gSerialKeyLong      = 0;
        }
        return injected;
    }
#endif

    KEY_Code_t Key = KEY_INVALID;

    // Scan all 5 columns - never break early to avoid GPIO state issues
    for (unsigned int j = 0; j < 5; j++)
    {
        uint32_t reg;
        uint32_t match_count = 0;  // Count consecutive matching reads

        // Set all columns high first
        cols_all_high();

        // Clear the specific column we are selecting
        if (j > 0)
        {
            LL_GPIO_ResetOutputPin(kCols[j - 1].port, kCols[j - 1].pin);
        }

        // Debounce: Read rows multiple times and look for stable reads
        // CRITICAL FIX #1: Proper debounce logic (replaces confusing i *= syntax)
        // CRITICAL FIX #2: Increased delay from 1µs to 10µs for real keyboard bounce capture
        // CRITICAL FIX #3: Clear match_count if reads differ (noise detection)
        reg = 0;
        for (unsigned int k = 0; k < 8; k++)
        {
            SYSTICK_DelayUs(10);  // FIX #2: Increased from 1µs to 10µs
            uint32_t reg2 = read_rows();
            
            // FIX #3: Clear match counter if values don't match
            if (reg2 != reg)
            {
                match_count = 0;
                reg = reg2;
            }
            else
            {
                match_count++;
            }
            
            // Success: We have 3 consecutive matching reads = stable signal
            if (match_count >= 2)
            {
                break;  // Debounce complete for this column
            }
        }

        // FIX #1: Do NOT break on noise - continue scanning all columns
        // Only skip key detection if debounce failed, but GPIO state is cleaned
        if (match_count < 2)
        {
            // Debounce failed (too much noise), but continue to next column
            // This prevents GPIO from staying in invalid state and blocking other columns
            continue;
        }

        // Debounce successful, check which row is pressed in this column
        for (unsigned int i = 0; i < 5; i++)
        {
            if (!(reg & (1u << i)) && kStockCode[j][i] != K10_NOKEY)
            {
                Key = K10_StockToKey(kStockCode[j][i]);
                if (Key != KEY_INVALID)
                    break;
            }
        }

        if (Key != KEY_INVALID)
        {
            break;  // Found a valid key, stop scanning
        }
    }

    // CRITICAL FIX #4: Always clean up GPIO state - set all columns high at end
    // This ensures GPIO pins are in a known state even if function exited early due to noise
    cols_all_high();

    return Key;
}

KEY_Code_t KEYBOARD_GetKey(void)
{
    KEY_Code_t btn = KEYBOARD_Poll();
    if (btn == KEY_INVALID && GPIO_IsPttPressed())
    {
        btn = KEY_PTT;
    }
    return btn;
}

void HideFKeyIcon(void) {
    gWasFKeyPressed       = false;
    gUpdateStatus         = true;
}
