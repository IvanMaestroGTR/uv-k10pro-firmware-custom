/* Copyright 2026 Armel F4HWN
 * Licensed under the Apache License, Version 2.0.
 *
 * Debug overlay app: how deep the last overlay apps took the stack, measured
 * by the firmware's stack probe (ENABLE_STACK_PROBE), and the RAM layout
 * those figures depend on (sys_debug, API level 5).
 */

#include <stdint.h>
#include <stdbool.h>
#include "../app_api.h"
#include "debug_assets.h"

#define INPUT_TICK_MS 15u
#define REFRESH_TICKS 67u           /* about 1 s of INPUT_TICK_MS */
#define CHAR_W        7u            /* print_normal pitch, px     */
#define TEXT_BUF      24u
#define NAME_SHORT    10u           /* a name beside a capsule    */

/* App pool geometry and blob header (App/apps/app_overlay.h), for the app
 * names: slot n is the app whose header is page n of the pool. */
#define APP_POOL_LOW_BASE   0x002EC000u
#define APP_SECTOR_SIZE     0x00001000u
#define APP_SLOT_COUNT      192u
#define APP_MAGIC           0x31504146u
#define APP_HDR_NAME_OFF    20u     /* offsetof(app_header_t, name) */

_Static_assert(TEXT_MAX <= TEXT_BUF, "a text does not fit the text buffer");

enum { PAGE_LAST, PAGE_WORST, PAGE_RAM, PAGE_COUNT };

/* Rows of T_KEY. */
enum {
    K_DEPTH, K_LAUNCH, K_TOTAL, K_BUDGET, K_MARGIN, K_RX_OFF, K_RX_ON,
    K_STATIC, K_APRS_BUF, K_STACK_RX, K_STACK, K_FREE_NOW, K_PROBE,
};

static struct {
    const app_api_t   *api;
    const app_debug_t *dbg;     /* NULL: a firmware without sys_debug        */
    app_probe_t       *probe;   /* NULL: built without ENABLE_STACK_PROBE    */
    uint8_t page;
    uint8_t index;              /* LAST page: 0 = the newest launch          */
    bool    running;
    bool    dirty;
    bool    suspended;
} g;
#define A (g.api)

/* The resident formatter. One local stub keeps every call a plain bl: the
 * service lies past the ldr immediate range of the table. */
__attribute__((noinline))
static char *put_u32(char *out, uint32_t value)
{
    out = A->append_u32(out, value);
    *out = '\0';
    return out;
}

static char *put_text(char *out, uint16_t asset, uint16_t len)
{
    *out = '\0';
    A->asset_read(asset, out, len);
    while (*out)
        out++;
    return out;
}

static uint8_t text_length(const char *text)
{
    uint8_t length = 0u;
    while (text[length])
        length++;
    return length;
}

/* ---- rows: a tiny capsule on the left, a value right-aligned ---- */

static void capsule(uint8_t key, uint8_t line)
{
    char text[TEXT_BUF];
    put_text(text, T_KEY + key * T_KEY_STRIDE, T_KEY_STRIDE);
    A->print_inverse(text, 2u, line, false, true,
                     (uint8_t)(2u + text_length(text) * 4u));
}

static void value(const char *text, uint8_t line)
{
    A->print_normal(text, (uint8_t)(128u - text_length(text) * CHAR_W), 0u, line);
}

static void message(uint16_t asset, uint16_t len, uint8_t line)
{
    char text[TEXT_BUF];
    put_text(text, asset, len);
    A->print_normal(text, 0u, 127u, line);
}

static void row_bytes(uint8_t key, uint32_t bytes, uint8_t line)
{
    char text[TEXT_BUF];
    char *end = put_u32(text, bytes);
    end[0] = ' ';
    end[1] = 'B';
    end[2] = '\0';
    capsule(key, line);
    value(text, line);
}

/* ---- the probe's records ---- */

static uint8_t record_count(void)
{
    const uint16_t seq = g.probe->seq;
    return seq < APP_PROBE_RECS ? (uint8_t)seq : (uint8_t)APP_PROBE_RECS;
}

static const app_probe_rec_t *record(uint8_t index)    /* 0 = the newest */
{
    if (index >= record_count())
        return 0;
    const app_probe_rec_t *rec =
        &g.probe->last[(uint16_t)(g.probe->seq - 1u - index) & (APP_PROBE_RECS - 1u)];
    return (rec->flags & APP_PROBE_VALID) ? rec : 0;
}

static void clear_probe(void)
{
    app_probe_t *const probe = g.probe;
    probe->seq = 0u;
    for (uint8_t i = 0u; i < APP_PROBE_RECS; i++)
        probe->last[i].flags = 0u;
    probe->worst[0].flags = 0u;
    probe->worst[1].flags = 0u;
}

/* The name of the app now in the slot, or "SLOT n" if it is empty. The record
 * keeps only the slot: an app installed there since gives its own name. */
static void slot_name(uint8_t slot, char *out)    /* out: TEXT_BUF bytes */
{
    if (slot < APP_SLOT_COUNT) {
        const uint32_t base = APP_POOL_LOW_BASE + (uint32_t)slot * APP_SECTOR_SIZE;
        uint32_t magic = 0u;
        A->sys_storage_read(base, &magic, sizeof(magic));
        if (magic == APP_MAGIC) {
            A->sys_storage_read(base + APP_HDR_NAME_OFF, out, APP_NAME_LEN);
            out[APP_NAME_LEN] = '\0';
            return;
        }
    }
    put_u32(put_text(out, T_SLOT, T_SLOT_LEN), slot);
}

/* The stack the app had: from the top of RAM down to its limit. */
static uint32_t budget(const app_probe_rec_t *rec)
{
    const void *limit = (rec->flags & APP_PROBE_RX) ? g.dbg->shared_end
                                                    : g.dbg->static_end;
    return (uint32_t)((uintptr_t)g.dbg->stack_top - (uintptr_t)limit);
}

static void row_margin(const app_probe_rec_t *rec, uint8_t line)
{
    if (rec->flags & APP_PROBE_LIMIT) {
        char text[TEXT_BUF];
        put_text(text, T_REACHED, T_REACHED_LEN);
        capsule(K_MARGIN, line);
        value(text, line);
    } else {
        row_bytes(K_MARGIN, rec->margin, line);
    }
}

/* ---- pages ---- */

static void draw_last(void)
{
    const app_probe_rec_t *rec = record(g.index);
    if (!rec) {
        message(T_NONE, T_NONE_LEN, 3u);
        return;
    }

    char text[TEXT_BUF];
    slot_name(rec->slot, text);
    A->print_bold(text, 0u, 0u, 0u);

    char *end = put_u32(put_text(text, T_SLOT, T_SLOT_LEN), rec->slot);
    if (rec->flags & APP_PROBE_RX)
        put_text(end, T_RX_ON, T_RX_ON_LEN);
    else
        put_text(end, T_RX_OFF, T_RX_OFF_LEN);
    A->print_tiny(text, 0u, 9u, false, true);

    row_bytes(K_DEPTH,  rec->depth, 2u);
    row_bytes(K_LAUNCH, rec->launch, 3u);
    row_bytes(K_TOTAL,  (uint32_t)rec->launch + rec->depth, 4u);
    row_bytes(K_BUDGET, budget(rec), 5u);
    row_margin(rec, 6u);
}

static void draw_worst_block(uint8_t rx, uint8_t line)
{
    const app_probe_rec_t *rec = &g.probe->worst[rx];
    char text[TEXT_BUF];

    capsule(rx ? K_RX_ON : K_RX_OFF, line);
    if (!(rec->flags & APP_PROBE_VALID)) {
        put_text(text, T_DASH, T_DASH_LEN);
        value(text, line);
        return;
    }
    slot_name(rec->slot, text);
    text[NAME_SHORT] = '\0';
    value(text, line);
    row_bytes(K_TOTAL, (uint32_t)rec->launch + rec->depth, line + 1u);
    row_margin(rec, line + 2u);
}

static void draw_worst(void)
{
    draw_worst_block(0u, 0u);
    draw_worst_block(1u, 4u);
}

static void draw_ram(void)
{
    /* Counted down to _ebss. Debug leaves APRS RX off, so its stack may also
     * use the RX buffers below. */
    uint32_t free_now = A->sys_stack_free_now();

    if (g.dbg) {
        const uintptr_t ram   = (uintptr_t)g.dbg->ram_start;
        const uintptr_t stat  = (uintptr_t)g.dbg->static_end;
        const uintptr_t share = (uintptr_t)g.dbg->shared_end;
        const uintptr_t top   = (uintptr_t)g.dbg->stack_top;
        row_bytes(K_STATIC,   stat - ram, 0u);
        row_bytes(K_APRS_BUF, share - stat, 1u);
        row_bytes(K_STACK_RX, top - share, 2u);
        row_bytes(K_STACK,    top - stat, 3u);
        free_now += share - stat;
    } else {
        message(T_NO_DEBUG, T_NO_DEBUG_LEN, 1u);
    }
    row_bytes(K_FREE_NOW, free_now, 4u);

    char text[TEXT_BUF];
    capsule(K_PROBE, 5u);
    if (g.probe)
        put_u32(put_text(text, T_ON, T_ON_LEN), g.probe->seq);
    else
        put_text(text, T_OFF, T_OFF_LEN);
    value(text, 5u);
}

static void draw_status(void)
{
    char title[TEXT_BUF];
    char *end = put_text(title, T_TITLE + g.page * T_TITLE_STRIDE, T_TITLE_STRIDE);
    if (g.page == PAGE_LAST && g.probe && record_count() != 0u) {
        *end++ = ' ';
        end = put_u32(end, g.index + 1u);
        *end++ = '/';
        put_u32(end, record_count());
    }

    A->status_clear();
    A->print_inverse(title, 2u, 0u, true, true,
                     (uint8_t)(2u + text_length(title) * 4u));
    A->draw_battery();
    A->blit_status();
}

static void draw(void)
{
    draw_status();
    A->display_clear();
    if (g.page == PAGE_RAM)
        draw_ram();
    else if (!g.probe)
        message(g.dbg ? T_PROBE_OFF : T_NO_DEBUG,
                g.dbg ? T_PROBE_OFF_LEN : T_NO_DEBUG_LEN, 3u);
    else if (g.page == PAGE_LAST)
        draw_last();
    else
        draw_worst();
    A->blit_full();
}

/* ---- keys ----
 * MENU: next page; 1, 2, 3: a page; UP / DOWN: a newer / older launch on
 * LAST; 0: clear the probe (records and worst cases); EXIT: quit. */
static void on_key(uint8_t key)
{
    const int8_t direction = (int8_t)((key == APP_KEY_DOWN) - (key == APP_KEY_UP));

    if (key == APP_KEY_EXIT) {
        g.running = false;
        return;
    }
    if (key == APP_KEY_MENU) {
        g.page = g.page + 1u < PAGE_COUNT ? (uint8_t)(g.page + 1u) : 0u;
    } else if (key >= APP_KEY_1 && key < APP_KEY_1 + PAGE_COUNT) {
        g.page = (uint8_t)(key - APP_KEY_1);
    } else if (direction != 0 && g.page == PAGE_LAST && g.probe) {
        if (direction > 0 && g.index + 1u < record_count())
            g.index++;
        else if (direction < 0 && g.index != 0u)
            g.index--;
        else {
            A->play_tone(500u, 60u);
            return;
        }
    } else if (key == APP_KEY_0 && g.probe) {
        clear_probe();
        g.index = 0u;
        A->play_tone(1000u, 60u);
    } else {
        if (key != APP_KEY_PTT)
            A->play_tone(500u, 60u);
        return;
    }
    g.dirty = true;
}

__attribute__((section(".text.entry"), used))
void app_main(const app_api_t *api)
{
    A = api;
    /* sys_debug came within API level 5: a firmware built before it has a
     * shorter table. */
    if (A->api_size >= offsetof(app_api_t, sys_debug) + sizeof(void *) &&
        A->sys_debug && A->sys_debug->size >= sizeof(app_debug_t))
        g.dbg = A->sys_debug;
    g.probe = g.dbg ? g.dbg->probe : 0;
    g.running = true;
    g.dirty = true;
    A->backlight_on();

    uint8_t previous = APP_KEY_INVALID;
    uint8_t ticks = 0u;
    while (g.running) {
        const uint8_t key = A->get_key();
        if (key == APP_KEY_SAVER) {
            previous = APP_KEY_INVALID;
            g.suspended = true;
        } else if (key == APP_KEY_WAKE) {
            previous = APP_KEY_INVALID;
            g.suspended = false;
            g.dirty = true;
        } else if (key != previous) {
            previous = key;
            if (key != APP_KEY_INVALID) {
                A->backlight_on();
                on_key(key);
            }
        }

        if (!g.suspended && g.dirty) {
            draw();
            g.dirty = false;
        }

        A->delay_ms(INPUT_TICK_MS);
        if (!g.suspended && ++ticks >= REFRESH_TICKS) {
            ticks = 0u;
            A->battery_sample();
            if (g.page == PAGE_RAM)
                g.dirty = true;     /* FREE NOW moves */
            else
                draw_status();
        }
        A->backlight_update();
    }
}
