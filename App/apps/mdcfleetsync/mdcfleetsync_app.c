/* TX-only MDC1200 / FleetSync II overlay app.
 * The same app serves the visible settings UI and the resident silent Roger job.
 * RX decoding is deliberately not part of this application.
 */
#include <stdint.h>
#include <stdbool.h>
#include "../app_api.h"

/* The overlay is linked with -nostdlib. Provide the byte-fill routine
 * required by compiler-generated structure initialization. Use volatile
 * stores so this implementation cannot be folded back into a memset call.
 */
void *memset(void *destination, int value, unsigned int count)
{
    volatile uint8_t *out = (volatile uint8_t *)destination;
    while (count-- != 0u)
        *out++ = (uint8_t)value;
    return destination;
}

#define CFG_MAGIC       0x4D46u
#define PROTO_MDC       0u
#define PROTO_FLEET     1u
#define MDC_FEC_K       7u
#define MDC_TX_GAIN     96u
#define MDC_BIT_TICKS   40000u /* 48 MHz / 1200 baud */
#define REG_TONE1       0x70u
#define REG_TONE1_FREQ  0x71u
#define TONE_1200       12389u
#define TONE_1800       18584u
#define SYST_LOAD       (*(volatile uint32_t *)0xE000E014u)
#define SYST_VAL        (*(volatile uint32_t *)0xE000E018u)

typedef struct {
    uint16_t magic;
    uint8_t protocol;
    uint8_t preamble;
    uint16_t mdc_id;
    uint16_t fleet_id;
    uint16_t unit_id;
} config_t;

_Static_assert(sizeof(config_t) == 10u, "MDC-FleetSync config layout changed");

static const char hex_digits[] = "0123456789ABCDEF";
static const uint8_t preamble_values[] = {0u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};

static uint16_t crc16_xmodem(const uint8_t *data, unsigned int size)
{
    uint16_t crc = 0u;
    for (unsigned int i = 0u; i < size; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t bit = 0u; bit < 8u; bit++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
    }
    return crc;
}

static void mdc_encode_data(uint8_t *data)
{
    uint8_t shift = 0u;
    uint8_t interleaved[112];
    for (unsigned int i = 0u; i < MDC_FEC_K; i++) {
        uint8_t parity = 0u;
        const uint8_t value = data[i];
        for (uint8_t bit = 0u; bit < 8u; bit++) {
            shift = (uint8_t)((shift << 1) | ((value >> bit) & 1u));
            parity |= (uint8_t)((((shift >> 6) ^ (shift >> 5) ^
                                  (shift >> 2) ^ shift) & 1u) << bit);
        }
        data[MDC_FEC_K + i] = parity;
    }

    unsigned int k = 0u;
    for (unsigned int i = 0u; i < MDC_FEC_K * 2u; i++) {
        const uint8_t value = data[i];
        for (uint8_t bit = 0u; bit < 8u; bit++) {
            interleaved[k] = (uint8_t)((value >> bit) & 1u);
            k += 16u;
            if (k >= sizeof(interleaved))
                k -= (unsigned int)sizeof(interleaved) - 1u;
        }
    }

    k = 0u;
    for (unsigned int i = 0u; i < MDC_FEC_K * 2u; i++) {
        uint8_t value = 0u;
        for (int bit = 7; bit >= 0; bit--)
            if (interleaved[k++])
                value |= (uint8_t)(1u << bit);
        data[i] = value;
    }
}

static void mdc_xor_modulation(uint8_t *data, unsigned int size)
{
    uint8_t previous = 0u;
    for (unsigned int i = 0u; i < size; i++) {
        const uint8_t input = data[i];
        uint8_t output = 0u;
        for (int bit = 7; bit >= 0; bit--) {
            const uint8_t current = (uint8_t)((input >> bit) & 1u);
            if (current != previous)
                output |= (uint8_t)(1u << bit);
            previous = current;
        }
        data[i] = (uint8_t)(output ^ 0xFFu);
    }
}

static unsigned int mdc_encode(uint8_t *packet, uint16_t id)
{
    static const uint8_t sync[5] = {0x07u, 0x09u, 0x2Au, 0x44u, 0x6Fu};
    for (uint8_t i = 0u; i < 5u; i++)
        packet[i] = sync[i];

    uint8_t *payload = packet + 5u;
    payload[0] = 0x01u;                 /* MDC1200 post-ID opcode */
    payload[1] = 0x00u;
    payload[2] = (uint8_t)(id >> 8);
    payload[3] = (uint8_t)id;
    const uint16_t crc = crc16_xmodem(payload, 4u);
    payload[4] = (uint8_t)crc;
    payload[5] = (uint8_t)(crc >> 8);
    payload[6] = 0u;
    mdc_encode_data(payload);

    const unsigned int size = 5u + MDC_FEC_K * 2u;
    mdc_xor_modulation(packet, size);
    return size;
}

static uint16_t fleetsync_crc15(const uint8_t *data)
{
    uint16_t crc = 0u;
    for (unsigned int byte = 0u; byte < 6u; byte++) {
        for (int bit = 7; bit >= 0; bit--) {
            const uint16_t input = (uint16_t)((data[byte] >> bit) & 1u);
            const uint16_t feedback = input ^ ((crc >> 15) & 1u);
            if (feedback)
                crc ^= 0x6815u;
            crc <<= 1;
        }
    }
    return (uint16_t)(crc ^ 0x0002u);
}

static uint8_t even_parity(const uint8_t *data, unsigned int size)
{
    uint8_t parity = 0u;
    for (unsigned int i = 0u; i < size; i++) {
        uint8_t value = data[i];
        while (value) {
            parity ^= 1u;
            value &= (uint8_t)(value - 1u);
        }
    }
    return parity;
}

static unsigned int fleetsync_encode(uint8_t *packet, uint16_t fleet,
                                     uint16_t unit, bool eot)
{
    static const uint8_t sync[4] = {0xAAu, 0xAAu, 0x23u, 0xEBu};
    if (fleet < 100u || fleet > 349u || unit < 1000u || unit > 4999u)
        return 0u;
    for (uint8_t i = 0u; i < 4u; i++)
        packet[i] = sync[i];

    uint8_t *block = packet + 4u;
    const uint16_t fleet_raw = (uint16_t)(fleet - 99u);
    const uint16_t unit_raw = (uint16_t)(unit - 999u);
    block[0] = eot ? 0x00u : 0x02u;
    block[1] = 0x80u;
    block[2] = (uint8_t)fleet_raw;
    block[3] = (uint8_t)(unit_raw >> 4);
    block[4] = (uint8_t)(unit_raw << 4);
    block[5] = 0u;

    const uint16_t crc = fleetsync_crc15(block);
    block[6] = (uint8_t)(crc >> 8);
    block[7] = (uint8_t)crc;
    block[7] &= 0xFEu;
    if (even_parity(block, 8u))
        block[7] |= 1u;
    return 12u;
}

/* Symbol timing follows the K5 software modem: 1200 baud, Tone-1 generator,
 * no BK4829 hardware FSK FIFO, preamble or sync insertion. */
static void modem_symbol(const app_api_t *api, uint8_t bit, uint8_t *current,
                         uint32_t *last, uint32_t *acc_q8, uint32_t reload)
{
    if (bit != *current) {
        api->bk_write(REG_TONE1_FREQ, bit ? TONE_1200 : TONE_1800);
        *current = bit;
    }
    const uint32_t bit_ticks_q8 = MDC_BIT_TICKS << 8;
    for (;;) {
        const uint32_t now = SYST_VAL;
        const uint32_t elapsed = (*last >= now) ? (*last - now)
                                                : (*last + reload - now);
        *last = now;
        *acc_q8 += elapsed << 8;
        if (*acc_q8 >= bit_ticks_q8) {
            *acc_q8 -= bit_ticks_q8;
            break;
        }
    }
}

static void modem_send(const app_api_t *api, const uint8_t *packet,
                       unsigned int size, bool mdc, uint8_t preamble)
{
    uint32_t primask;
    uint32_t last;
    uint32_t acc_q8 = 0u;
    uint8_t current = mdc ? 0u : 1u;
    const uint32_t reload = SYST_LOAD + 1u;

    /*
     * Match the K5 FFSK TX start sequence without using tx_tone().
     * tx_tone() is an MCW helper: it keys the PA, emits its own 1200-Hz
     * setup tone, waits 50 ms, and only then returns unmuted. Changing
     * REG_71 after that creates an unwanted tone edge at the start of the
     * data burst. tx_prepare() configures the TX chain with PA disabled;
     * we then set AF mute, load Tone-1 and the first FFSK frequency, key
     * the PA, and unmute only once the modem is ready.
     */
    api->tx_prepare();
    api->tx_mute(true);
    api->set_af(APP_AF_MUTE);
    api->bk_write(REG_TONE1, (uint16_t)(0x8000u | (MDC_TX_GAIN << 8)));
    api->bk_write(REG_TONE1_FREQ, current ? TONE_1200 : TONE_1800);
    api->tx_carrier(true);
    api->tx_mute(false);

    __asm volatile("mrs %0, primask" : "=r"(primask));
    __asm volatile("cpsid i" ::: "memory");
    last = SYST_VAL;

    if (mdc) {
        if (preamble == 0u) {
            /* Normal Motorola-style MDC preamble: 20 x 1800 Hz, then
             * 33 x 1200 Hz, exactly one sequence. */
            for (unsigned int i = 0u; i < 20u; i++)
                modem_symbol(api, 0u, &current, &last, &acc_q8, reload);
            for (unsigned int i = 0u; i < 33u; i++)
                modem_symbol(api, 1u, &current, &last, &acc_q8, reload);
        } else {
            /* Extended settings: repeat 33 x 1800 Hz + 20 x 1200 Hz. */
            for (unsigned int cycle = 0u; cycle < preamble; cycle++) {
                for (unsigned int i = 0u; i < 33u; i++)
                    modem_symbol(api, 0u, &current, &last, &acc_q8, reload);
                for (unsigned int i = 0u; i < 20u; i++)
                    modem_symbol(api, 1u, &current, &last, &acc_q8, reload);
            }
        }
    } else {
        for (unsigned int i = 0u; i < 24u; i++)
            modem_symbol(api, (i & 1u) ? 0u : 1u,
                         &current, &last, &acc_q8, reload);
    }

    for (unsigned int byte = 0u; byte < size; byte++) {
        for (int bit = 7; bit >= 0; bit--)
            modem_symbol(api, (uint8_t)((packet[byte] >> bit) & 1u),
                         &current, &last, &acc_q8, reload);
    }

    __asm volatile("msr primask, %0" :: "r"(primask) : "memory");
    api->tx_mute(true);
    api->bk_write(REG_TONE1, 0u);
    api->tx_carrier(false);
    api->tx_end();
}

static bool transmit(const app_api_t *api, const config_t *cfg)
{
    uint8_t packet[24];
    unsigned int size;
    const bool mdc = cfg->protocol == PROTO_MDC;

    if (!api->tx_state || api->tx_state() != 0u ||
        !api->tx_prepare || !api->tx_mute || !api->tx_carrier ||
        !api->tx_end || !api->set_af || !api->bk_write)
        return false;

    if (mdc)
        size = mdc_encode(packet, cfg->mdc_id);
    else
        size = fleetsync_encode(packet, cfg->fleet_id, cfg->unit_id, false); /* ANI/post-ID, not EOT */
    if (!size)
        return false;

    modem_send(api, packet, size, mdc, cfg->preamble);
    return true;
}

static void defaults(config_t *cfg)
{
    cfg->magic = CFG_MAGIC;
    cfg->protocol = PROTO_MDC;
    cfg->preamble = 0u;
    cfg->mdc_id = 0x0001u;
    cfg->fleet_id = 100u;
    cfg->unit_id = 1000u;
}

static bool valid_preamble(uint8_t value)
{
    for (uint8_t i = 0u; i < sizeof(preamble_values); i++)
        if (preamble_values[i] == value)
            return true;
    return false;
}

static void load_config(const app_api_t *api, config_t *cfg)
{
    api->cfg_load((uint8_t *)cfg, sizeof(*cfg));
    if (cfg->magic != CFG_MAGIC)
        defaults(cfg);
    if (cfg->protocol > PROTO_FLEET)
        cfg->protocol = PROTO_MDC;
    if (!valid_preamble(cfg->preamble))
        cfg->preamble = 0u;
    if (cfg->fleet_id < 100u || cfg->fleet_id > 349u)
        cfg->fleet_id = 100u;
    if (cfg->unit_id < 1000u || cfg->unit_id > 4999u)
        cfg->unit_id = 1000u;
}

static void save_config(const app_api_t *api, const config_t *cfg)
{
    api->cfg_save((const uint8_t *)cfg, sizeof(*cfg));
}

static void make_hex(uint16_t value, char *out)
{
    for (uint8_t i = 0u; i < 4u; i++)
        out[i] = hex_digits[(value >> ((3u - i) * 4u)) & 0x0Fu];
    out[4] = '\0';
}

static uint16_t parse_hex(const char *s)
{
    uint16_t value = 0u;
    for (uint8_t i = 0u; i < 4u; i++) {
        uint8_t digit = 0u;
        for (uint8_t n = 0u; n < 16u; n++)
            if (hex_digits[n] == s[i]) digit = n;
        value = (uint16_t)((value << 4) | digit);
    }
    return value;
}

static void make_decimal(uint16_t value, char *out, uint8_t digits)
{
    for (int i = (int)digits - 1; i >= 0; i--) {
        out[i] = (char)('0' + value % 10u);
        value = (uint16_t)(value / 10u);
    }
    out[digits] = '\0';
}

static uint16_t parse_decimal(const char *s, uint8_t digits)
{
    uint16_t value = 0u;
    for (uint8_t i = 0u; i < digits; i++)
        value = (uint16_t)(value * 10u + (uint16_t)(s[i] - '0'));
    return value;
}

static void draw_text(const app_api_t *api, uint8_t y, const char *text)
{
    api->print_tiny(text, 0u, y, false, true);
}

static void draw(const app_api_t *api, const config_t *cfg, uint8_t selected,
                 bool editing, uint8_t edit_pos, const char *edit_buf)
{
    char line[24];
    char value[6];
    api->display_clear();
    api->status_clear();
    draw_text(api, 0u, "MDC-FleetSync TX");

    line[0] = selected == 0u ? '>' : ' '; line[1] = ' ';
    const char *label = cfg->protocol == PROTO_MDC ? "Protocol: MDC1200"
                                                    : "Protocol: FleetSync";
    uint8_t p = 0u; while (*label) line[p++] = *label++;
    line[p] = '\0'; line[0] = selected == 0u ? '>' : ' ';
    draw_text(api, 8u, line);

    if (editing && selected == 1u) {
        for (uint8_t i = 0u; i < 4u; i++) value[i] = edit_buf[i];
        value[4] = '\0';
    } else make_hex(cfg->mdc_id, value);
    line[0] = selected == 1u ? '>' : ' '; line[1] = ' ';
    label = "MDC ID: "; p = 2u; while (*label) line[p++] = *label++;
    for (uint8_t i = 0u; i < 4u; i++) {
        if (editing && selected == 1u && edit_pos == i) line[p++] = '[';
        line[p++] = value[i];
        if (editing && selected == 1u && edit_pos == i) line[p++] = ']';
    }
    line[p] = '\0'; draw_text(api, 16u, line);

    line[0] = selected == 2u ? '>' : ' '; line[1] = ' ';
    label = "Preamble: "; p = 2u; while (*label) line[p++] = *label++;
    if (cfg->preamble == 0u) {
        label = "Normal"; while (*label) line[p++] = *label++;
    } else {
        line[p++] = (char)('0' + cfg->preamble);
        line[p++] = 'x';
    }
    line[p] = '\0'; draw_text(api, 24u, line);

    if (editing && selected == 3u) {
        for (uint8_t i = 0u; i < 3u; i++) value[i] = edit_buf[i];
        value[3] = '\0';
    } else make_decimal(cfg->fleet_id, value, 3u);
    line[0] = selected == 3u ? '>' : ' '; line[1] = ' ';
    label = "Fleet: "; p = 2u; while (*label) line[p++] = *label++;
    for (uint8_t i = 0u; i < 3u; i++) {
        if (editing && selected == 3u && edit_pos == i) line[p++] = '[';
        line[p++] = value[i];
        if (editing && selected == 3u && edit_pos == i) line[p++] = ']';
    }
    line[p] = '\0'; draw_text(api, 32u, line);

    if (editing && selected == 4u) {
        for (uint8_t i = 0u; i < 4u; i++) value[i] = edit_buf[i];
        value[4] = '\0';
    } else make_decimal(cfg->unit_id, value, 4u);
    line[0] = selected == 4u ? '>' : ' '; line[1] = ' ';
    label = "Unit: "; p = 2u; while (*label) line[p++] = *label++;
    for (uint8_t i = 0u; i < 4u; i++) {
        if (editing && selected == 4u && edit_pos == i) line[p++] = '[';
        line[p++] = value[i];
        if (editing && selected == 4u && edit_pos == i) line[p++] = ']';
    }
    line[p] = '\0'; draw_text(api, 40u, line);

    draw_text(api, 48u, selected == 5u ? "> Test TX" : "  Test TX");
    draw_text(api, 56u, selected == 6u ? "> Exit" : "  Exit");
    api->blit_full();
    api->blit_status();
}

static void begin_edit(const config_t *cfg, uint8_t selected,
                       char *buffer, uint8_t *length, uint8_t *position)
{
    if (selected == 1u) {
        make_hex(cfg->mdc_id, buffer);
        *length = 4u;
    } else if (selected == 3u) {
        make_decimal(cfg->fleet_id, buffer, 3u);
        *length = 3u;
    } else {
        make_decimal(cfg->unit_id, buffer, 4u);
        *length = 4u;
    }
    *position = 0u;
}

static int8_t key_digit(uint8_t key, bool hexadecimal)
{
    if (key <= APP_KEY_9)
        return (int8_t)key;
    if (!hexadecimal)
        return -1;
    switch (key) {
        case APP_KEY_K10_AB:    return 10;
        case APP_KEY_K10_VM:    return 11;
        case APP_KEY_K10_BAND:  return 12;
        case APP_KEY_K10_SIDE3: return 13;
        case APP_KEY_SIDE1:     return 14;
        case APP_KEY_F:         return 15;
        default:                return -1;
    }
}

static void step_edit(char *buffer, uint8_t selected, uint8_t position, int8_t dir)
{
    if (selected == 1u) {
        uint8_t digit = 0u;
        for (uint8_t i = 0u; i < 16u; i++)
            if (hex_digits[i] == buffer[position]) digit = i;
        digit = (uint8_t)((digit + 16u + dir) & 0x0Fu);
        buffer[position] = hex_digits[digit];
    } else {
        uint8_t digit = (uint8_t)(buffer[position] - '0');
        digit = (uint8_t)((digit + 10u + dir) % 10u);
        buffer[position] = (char)('0' + digit);
    }
}

static void finish_edit(config_t *cfg, uint8_t selected, const char *buffer)
{
    if (selected == 1u) {
        cfg->mdc_id = parse_hex(buffer);
    } else if (selected == 3u) {
        uint16_t value = parse_decimal(buffer, 3u);
        if (value < 100u) value = 100u;
        if (value > 349u) value = 349u;
        cfg->fleet_id = value;
    } else {
        uint16_t value = parse_decimal(buffer, 4u);
        if (value < 1000u) value = 1000u;
        if (value > 4999u) value = 4999u;
        cfg->unit_id = value;
    }
}

__attribute__((section(".text.entry"), used))
void app_main(const app_api_t *api)
{
    if (!api || api->api_size < offsetof(app_api_t, mdc_ctl) + sizeof api->mdc_ctl ||
        !api->mdc_ctl || !api->cfg_load || !api->cfg_save)
        return;

    config_t cfg;
    load_config(api, &cfg);

    if (api->mdc_ctl(APP_MDC_TX_JOB, 0u, NULL) > 0) {
        const bool sent = api->mdc_ctl(APP_MDC_TX_GUARD, 0u, NULL) > 0 &&
                          transmit(api, &cfg);
        (void)api->mdc_ctl(APP_MDC_TX_DONE, sent ? 1u : 0u, NULL);
        return;
    }

    uint8_t selected = 0u, last_key = api->get_key();
    uint8_t edit_len = 0u, edit_pos = 0u;
    bool editing = false, running = true;
    char edit_buf[5] = {0};

    api->backlight_on();
    draw(api, &cfg, selected, editing, edit_pos, edit_buf);
    while (running) {
        const uint8_t key = api->get_key();
        if (key != APP_KEY_INVALID && key != last_key &&
            key != APP_KEY_SAVER && key != APP_KEY_WAKE && key != APP_KEY_PTT) {
            api->backlight_on();
            const int8_t dir = api->nav_dir(key);
            if (editing) {
                const int8_t entered = key_digit(key, selected == 1u);
                if (entered >= 0) {
                    edit_buf[edit_pos] = selected == 1u
                        ? hex_digits[(uint8_t)entered]
                        : (char)('0' + entered);
                    if (++edit_pos >= edit_len) {
                        finish_edit(&cfg, selected, edit_buf);
                        editing = false;
                        save_config(api, &cfg);
                    }
                } else if (dir) {
                    step_edit(edit_buf, selected, edit_pos, dir);
                } else if (key == APP_KEY_MENU) {
                    if (++edit_pos >= edit_len) {
                        finish_edit(&cfg, selected, edit_buf);
                        editing = false;
                        save_config(api, &cfg);
                    }
                } else if (key == APP_KEY_STAR) {
                    if (edit_pos) edit_pos--;
                } else if (key == APP_KEY_EXIT) {
                    editing = false;
                }
            } else if (dir) {
                selected = (uint8_t)((selected + 7u + dir) % 7u);
            } else if (key == APP_KEY_MENU) {
                if (selected == 0u) {
                    cfg.protocol ^= 1u;
                    save_config(api, &cfg);
                } else if (selected == 2u) {
                    uint8_t index = 0u;
                    while (index < 7u && preamble_values[index] != cfg.preamble)
                        index++;
                    index = (uint8_t)((index + 1u) & 7u);
                    cfg.preamble = preamble_values[index];
                    save_config(api, &cfg);
                } else if (selected == 1u || selected == 3u || selected == 4u) {
                    begin_edit(&cfg, selected, edit_buf, &edit_len, &edit_pos);
                    editing = true;
                } else if (selected == 5u) {
                    const bool sent = transmit(api, &cfg);
                    api->play_tone(sent ? 1000u : 400u, 100u);
                } else if (selected == 6u) {
                    running = false;
                }
            } else if (key == APP_KEY_EXIT) {
                running = false;
            }
            draw(api, &cfg, selected, editing, edit_pos, edit_buf);
        }
        last_key = key;
        api->battery_sample();
        api->backlight_update();
        api->delay_ms(40u);
    }
    save_config(api, &cfg);
}
