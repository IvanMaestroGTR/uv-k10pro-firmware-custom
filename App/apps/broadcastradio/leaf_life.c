/* Copyright 2026 Armel F4HWN
 * https://github.com/armel
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's Broadcast FM app and F4WAT's si4732test.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. (Apache-2.0)
 *
 * Broadcast Radio life leaf: enter and leave a page. The root has already run
 * fm_enter() once at launch (BK1080 + audio path + VHF preamp); these two load
 * the page context and switch the audio between the BK1080, the Si4732 in FM,
 * and the Si4732 in AM, without ever re-entering the resident FM. Only called
 * at launch, on a page switch and at exit.
 */

#include "broadcastradio_engine.h"

/* BK4819 registers the AM path changes, saved so the FM page / exit can restore
 * them (these are leaf .bss, which the linker keeps in the persistent root). */
static uint16_t r47save, r33save;

void br_enter(void)
{
    ctx_load(g.page);
    if(g.ctx.freq<g.ctx.lo || g.ctx.freq>g.ctx.hi) g.ctx.freq=g.ctx.lo;
    if(g.ctx.sel_freq<g.ctx.lo || g.ctx.sel_freq>g.ctx.hi) g.ctx.sel_freq=g.ctx.freq;
    g.askSave=g.askDelete=false; g.inIdx=0; g.scanState=0; g.autoScan=false;

    if(g.ctx.is_am){
        if(!g.siOk) return;                          /* AM page draws SI4732 ABSENT */
        r47save=A->bk_read(0x47);
        r33save=A->bk_read(0x33);
        A->set_af(APP_AF_MUTE);                      /* mute the BK4819 AF */
        vhf_lna(false);                              /* AM uses its own antenna path */
        A->fm_mute(true);                            /* mute the BK1080 */
        if(!si_power_up(1)){                          /* Si4732 failed in AM: treat as absent */
            g.siOk=false;
            A->bk_write(0x47,r47save); A->bk_write(0x33,r33save);
            A->fm_mute(false);
            return;
        }
        A->audio_path(true);
    } else {
        if(g.store.fm_rx && g.siOk){                  /* FM via the Si4732 */
            A->fm_mute(true);
            if(!si_power_up(0)){ g.store.fm_rx=0; A->fm_mute(false); }
        } else {                                      /* FM via the BK1080 */
            A->fm_mute(false);
        }
    }
    if(g.ctx.is_mr) configChannel();
    radio_tune();
}

/* BAND or F+1 (long 1): the next sub-band. A/B or F+2 (long 2): the FM page
 * switches the demodulator; the AM page cycles the tuning / scan step
 * 1 -> 5 -> 9 -> 10 kHz, persisted in am_band bits 4-5, and puts the VFO on
 * the new step's raster. On the AM page without a Si4732, nothing. */
void br_life_key(uint8_t key)
{
    if(g.ctx.is_am && !g.siOk) return;
    if(key==APP_KEY_1 || key==APP_KEY_K10_BAND){ cycleBand(); return; }
    if(g.ctx.is_am){
        if(g.scanState) return;
        uint8_t s=(uint8_t)((AM_STEPSEL(g.store.am_band)+1u)&3u);
        g.store.am_band=(uint8_t)((g.store.am_band&0x0Fu)|(uint8_t)(s<<4));
        ctx_limits();            /* the new step and its band limits at once */
        if(!g.ctx.is_mr){
            uint16_t f=amFloor(g.ctx.freq,g.ctx.step);
            if(f<g.ctx.lo) f=g.ctx.lo;
            g.ctx.freq=g.ctx.sel_freq=f; radio_tune();
        }
        br_store_save();
        return;
    }
    swapKey();
}

void br_leave(void)
{
    if(g.scanState) stopScan();
    if(!g.ctx.is_mr) g.ctx.sel_freq=g.ctx.freq;
    ctx_save();
    if(g.ctx.is_am){
        if(!g.siOk) return;
        if(g.siOn) si_power_down();
        A->bk_write(0x47,r47save);
        A->bk_write(0x33,r33save);                   /* restore the FM / exit path */
    } else {
        if(g.store.fm_rx && g.siOn) si_power_down();  /* was Si4732 FM */
    }
}
