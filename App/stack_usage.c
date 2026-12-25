/* Copyright 2026 Armel F4HWN
 * Licensed under the Apache License, Version 2.0.
 */

#include <stdint.h>
#include "py32f0xx.h"
#include "stack_usage.h"

#define STACK_WATERMARK 0xA5A5A5A5u

/* Linker symbols: only their addresses matter. Declared uint8_t as in
 * welcome.c and app_overlay.c, so LTO sees a single type for _ebss. */
extern uint8_t _ebss;
extern uint8_t _estack;

void STACK_WatermarkInit(void)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();

    /* The active frame starts at MSP. Only paint the unused gap below it. */
    volatile uint32_t *cursor = (volatile uint32_t *)&_ebss;
    uintptr_t stack_pointer = (uintptr_t)__get_MSP() & ~(uintptr_t)3u;
    if (stack_pointer > (uintptr_t)&_estack)
        stack_pointer = (uintptr_t)&_estack;
    while ((uintptr_t)cursor < stack_pointer)
        *cursor++ = STACK_WATERMARK;

    __set_PRIMASK(primask);
}

uint32_t STACK_FreeNow(void)
{
    const uintptr_t bottom = (uintptr_t)&_ebss;
    const uintptr_t stack_pointer = (uintptr_t)__get_MSP();
    return stack_pointer > bottom ? (uint32_t)(stack_pointer - bottom) : 0u;
}

uint32_t STACK_FreeMinimum(void)
{
    /* The first changed word is the lowest stack address observed since init. */
    const volatile uint32_t *cursor = (volatile uint32_t *)&_ebss;
    const volatile uint32_t *const end = (const volatile uint32_t *)&_estack;
    while (cursor < end && *cursor == STACK_WATERMARK)
        cursor++;
    return (uint32_t)((uintptr_t)cursor - (uintptr_t)&_ebss);
}

#ifdef ENABLE_STACK_PROBE
/* Start of the APRS RX buffers, the end of the static RAM the stack must never
 * reach (Core/py32f071xb.ld). Equal to _ebss in a build without them. */
extern uint8_t __aprs_shared_start;

app_probe_t gStackProbe;

void STACK_ProbeArm(void)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();

    /* Up to this frame: what lies below it is free until app_main is called.
     * The boot watermark is repainted too, so in a probe build
     * STACK_FreeMinimum() counts from the last launch, not from power-on. */
    volatile uint32_t *cursor = (volatile uint32_t *)&__aprs_shared_start;
    const uintptr_t stack_pointer = (uintptr_t)__get_MSP() & ~(uintptr_t)3u;
    while ((uintptr_t)cursor < stack_pointer)
        *cursor++ = STACK_WATERMARK;

    __set_PRIMASK(primask);
}

void STACK_ProbeRecord(uint8_t slot, uintptr_t entry_sp, bool rx_used)
{
    const uintptr_t limit = rx_used ? (uintptr_t)&_ebss
                                    : (uintptr_t)&__aprs_shared_start;

    /* The first changed word from the limit up is the lowest the stack wrote.
     * When it is the limit itself, the stack reached it and may have gone
     * past: below it lies RAM this probe did not paint. Two limits of the
     * method: a buffer reserved but not written looks free, even across the
     * limit, and with rx_used the whole run is judged against _ebss, the part
     * before RX started included, when the RX buffers were still free. */
    const volatile uint32_t *cursor = (const volatile uint32_t *)limit;
    while ((uintptr_t)cursor < entry_sp && *cursor == STACK_WATERMARK)
        cursor++;
    const uintptr_t lowest = (uintptr_t)cursor;

    app_probe_rec_t rec;
    rec.slot   = slot;
    rec.flags  = (uint8_t)(APP_PROBE_VALID |
                           (rx_used ? APP_PROBE_RX : 0u) |
                           (lowest == limit ? APP_PROBE_LIMIT : 0u));
    rec.launch = (uint16_t)((uintptr_t)&_estack - entry_sp);
    rec.depth  = (uint16_t)(entry_sp - lowest);
    rec.margin = (uint16_t)(lowest - limit);

    app_probe_t *const probe = &gStackProbe;
    probe->last[probe->seq & (APP_PROBE_RECS - 1u)] = rec;
    probe->seq++;

    app_probe_rec_t *const worst = &probe->worst[rx_used ? 1u : 0u];
    if (!(worst->flags & APP_PROBE_VALID) || rec.margin <= worst->margin)
        *worst = rec;
}
#endif
