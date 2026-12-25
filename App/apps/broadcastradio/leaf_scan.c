/* Copyright 2026 Armel F4HWN
 * https://github.com/armel
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's Broadcast FM app.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. (Apache-2.0)
 *
 * Broadcast Radio scan leaf: one step of the non-blocking manual / auto scan
 * when the settle timer expires (true = redraw), and, once at launch, the
 * store load (br_boot), for which the root has no room left.
 */

#include "broadcastradio_engine.h"

bool br_tick(void)
{
    if(!g.scanState) return false;
    A->backlight_on();                               /* an active scan keeps the screen awake */
    if(g.scanTimer<=50u) scanStep();
    else g.scanTimer=(uint16_t)(g.scanTimer-50u);
    return true;
}

/* STAR = manual scan, F+STAR = auto scan; both toggle (stop if already running).
 * Not on the AM page without a Si4732: nothing would ever lock, and an auto
 * scan would wipe the 48 AM memories. */
void br_scan(bool autoscan)
{
    if(g.ctx.is_am && !g.siOk) return;
    if(autoscan) startAuto(); else startManual(+1);
}

/* ---- launch: the store, kept out of the root, which is full; this leaf has
 * room and its code only runs once. ---- */
static void store_defaults(void)
{
    g.store.magic=BR_STORE_MAGIC;
    g.store.page=PAGE_FM; g.store.fm_rx=0;
    g.store.fm_band=0; g.store.fm_is_mr=0; g.store.fm_sel_ch=0;
    g.store.am_band=(uint8_t)(1u|(2u<<4)); g.store.am_is_mr=0; g.store.am_sel_ch=0; /* MW, 9 kHz step (bits 4-5) */
    g.store.fm_sel_freq=1000u; g.store.fm_freq_playing=1000u;        /* 100.0 MHz */
    g.store.am_sel_freq=999u;  g.store.am_freq_playing=999u;         /* 999 kHz */
    for(uint8_t i=0;i<BR_CH_MAX;i++){ g.store.fm_ch[i]=0xFFFFu; g.store.am_ch[i]=0xFFFFu; }
}
/* The newest whole record: one cut short by a switch-off (APP_LOG_LOST) reads
 * as zeros, so its magic fails and the one before it is taken. Then the page
 * the app was left on. */
void br_boot(void)
{
    int32_t n=A->rec_log(APP_LOG_OPEN, sizeof(br_store_t), &br_queue);
    int32_t i=0;
    for(;i<n;i++){
        A->rec_log(APP_LOG_READ, (uint32_t)i, &g.store);
        if(g.store.magic==BR_STORE_MAGIC) break;
    }
    if(i>=n) store_defaults();
    g.page = (g.store.page==PAGE_AM) ? PAGE_AM : PAGE_FM;
}

/* UP/DOWN while scanning: change direction and step at once. */
void br_scan_dir(int8_t dir){ if(g.scanState){ g.scanState=dir; scanTuneNext(); } }
