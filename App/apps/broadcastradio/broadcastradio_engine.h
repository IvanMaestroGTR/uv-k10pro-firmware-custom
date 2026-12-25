/* Copyright 2026 Armel F4HWN
 * https://github.com/armel
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's Broadcast FM app and F4WAT's si4732test.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. (Apache-2.0)
 */

/*
 * Shared radio engine for the Broadcast Radio leaves. One parameterised FM/AM
 * code path (the few differences branch on g.ctx.is_am): band limits, tuning,
 * the 48-memory navigation, save / delete and the non-blocking scan, all
 * working on the active-page context g.ctx. Each leaf includes this header;
 * --gc-sections keeps only the functions that leaf actually calls, so the FM
 * engine is written once and never duplicated between an FM and an AM leaf.
 * The low-level Si4732 driver (si_cmd, power, mute) and the key loop live in
 * the root, not here.
 */

#ifndef BROADCASTRADIO_ENGINE_H
#define BROADCASTRADIO_ENGINE_H

#include "broadcastradio_app.h"

#define BR_SCAN_SETTLE 100u          /* ms the BK1080 needs before its lock reads true */

/* Si4732 datasheet AM bands: LW 153-279, MW 520-1710, SW 2300-26100 kHz. */
static const uint16_t amLo[3]   = {153u, 520u, 2300u};
static const uint16_t amHi[3]   = {279u, 1710u, 26100u};
/* AM tuning / scan step in kHz, user-cycled with A/B (1 -> 5 -> 9 -> 10). The
 * selection index (0..3) is persisted in am_band bits 4-5, so the band stays in
 * the low nibble and the store neither grows nor loses its saved memories. */
static const uint8_t amStepKHz[4] = {1u, 5u, 9u, 10u};
#define AM_BAND(b)     ((uint8_t)((b)&0x0Fu))          /* band out of am_band       */
#define AM_STEPSEL(b)  ((uint8_t)((b)>>4))             /* step index out of am_band */

/* v rounded down to the AM raster, a multiple of the step (the 9 kHz channels
 * are 531, 540 ... and the 10 kHz ones 530, 540 ...), by subtraction: no
 * divide routine in the root. A few ms at worst (SW, 1 kHz). */
static __attribute__((noinline, unused)) uint16_t amFloor(uint16_t v, uint16_t s)
{
    uint16_t r=v;
    while(r>=s) r=(uint16_t)(r-s);
    return (uint16_t)(v-r);
}

/* ---- active-page context <-> store ---- */
/* AM limits on the raster of the step, so that tuning, wrapping and scanning
 * stay on the channels, and an auto scan from lo meets hi and stops. */
static __attribute__((noinline, unused)) void ctx_limits(void)
{
    if(g.ctx.is_am){
        uint16_t s=amStepKHz[AM_STEPSEL(g.store.am_band)];
        g.ctx.step=s; g.ctx.nband=3u;
        g.ctx.lo=amFloor((uint16_t)(amLo[g.ctx.band]+s-1u),s);
        g.ctx.hi=amFloor(amHi[g.ctx.band],s);
    } else {
        g.ctx.lo=A->fm_lo(g.ctx.band); g.ctx.hi=A->fm_hi(g.ctx.band);
        g.ctx.step=1u; g.ctx.nband=4u;
    }
}
static inline void ctx_load(uint8_t page)
{
    if(page==PAGE_AM){
        g.ctx.is_am=true;  g.ctx.ch=g.store.am_ch;
        g.ctx.band=AM_BAND(g.store.am_band); g.ctx.is_mr=g.store.am_is_mr; g.ctx.sel_ch=g.store.am_sel_ch;
        g.ctx.freq=g.store.am_freq_playing; g.ctx.sel_freq=g.store.am_sel_freq;
    } else {
        g.ctx.is_am=false; g.ctx.ch=g.store.fm_ch;
        g.ctx.band=g.store.fm_band; g.ctx.is_mr=g.store.fm_is_mr; g.ctx.sel_ch=g.store.fm_sel_ch;
        g.ctx.freq=g.store.fm_freq_playing; g.ctx.sel_freq=g.store.fm_sel_freq;
    }
    ctx_limits();
}
static inline void ctx_save(void)
{
    if(g.ctx.is_am){
        g.store.am_band=(uint8_t)((g.store.am_band&0xF0u)|AM_BAND(g.ctx.band)); /* keep the step nibble */
        g.store.am_is_mr=g.ctx.is_mr; g.store.am_sel_ch=g.ctx.sel_ch;
        g.store.am_freq_playing=g.ctx.freq; g.store.am_sel_freq=g.ctx.sel_freq;
    } else {
        g.store.fm_band=g.ctx.band; g.store.fm_is_mr=g.ctx.is_mr; g.store.fm_sel_ch=g.ctx.sel_ch;
        g.store.fm_freq_playing=g.ctx.freq; g.store.fm_sel_freq=g.ctx.sel_freq;
    }
}

/* ---- Si4732 tuning (FM_TUNE_FREQ 0x20 in 10 kHz units; AM_TUNE_FREQ 0x40 in
 * kHz), wait for the tune to complete, then TUNE_STATUS with INTACK whose VALID
 * bit drives the scan. Both use the root's si_cmd. ---- */
static inline void si_tune_fm(uint16_t f)
{
    uint8_t c[5], r[2], gis=0x14;
    f=(uint16_t)(f*10u);
    c[0]=0x20; c[1]=0; c[2]=(uint8_t)(f>>8); c[3]=(uint8_t)f; c[4]=0;   /* ANTCAP auto */
    g.siValid=false;
    if(!si_cmd(c,5,NULL,0)) return;
    for(uint8_t t=0;t<100u;t++){ if(!si_cmd(&gis,1,r,1)) return; if(r[0]&0x01u) break; A->delay_ms(2); }
    c[0]=0x22; c[1]=0x01;
    if(si_cmd(c,2,r,2)) g.siValid=(r[1]&0x01u)!=0;
}
static inline void si_tune_am(uint16_t f)
{
    uint8_t c[6], r[2], gis=0x14;
    c[0]=0x40; c[1]=0; c[2]=(uint8_t)(f>>8); c[3]=(uint8_t)f; c[4]=0;
    c[5]=(uint8_t)(f>1799u);                                            /* ANTCAP: forced on SW */
    g.siValid=false;
    if(!si_cmd(c,6,NULL,0)) return;
    for(uint8_t t=0;t<100u;t++){ if(!si_cmd(&gis,1,r,1)) return; if(r[0]&0x01u) break; A->delay_ms(2); }
    c[0]=0x42; c[1]=0x01;
    if(si_cmd(c,2,r,2)) g.siValid=(r[1]&0x01u)!=0;
}
/* BK4829 VHF preamp (REG_33): FM via the Si4732 needs it (fm_enter leaves it
 * on); AM clears it and restores on leave. */
static inline void vhf_lna(bool on)
{
    uint16_t r=A->bk_read(0x33);
    if(on){ r|=0x04u; r&=~0x08u; } else r&=~0x04u;
    A->bk_write(0x33,r);
}

/* ---- the active receiver, mode-agnostic ---- */
static inline void radio_tune(void)
{
    if(g.ctx.is_am){ if(g.siOn) si_tune_am(g.ctx.freq); return; }
    g.psMask=0; g.rtAB=0;                                   /* a new station: no RDS yet */
    if(g.store.fm_rx){ if(g.siOn) si_tune_fm(g.ctx.freq); }
    else A->fm_set_freq(g.ctx.freq,g.ctx.band);
}
static inline void radio_mute(bool m)
{
    if(g.ctx.is_am || g.store.fm_rx){ if(g.siOn) si_mute(m); }
    else A->fm_mute(m);
}
static inline bool radio_locked(void)
{
    if(g.ctx.is_am)    return g.siValid;
    if(g.store.fm_rx)  return g.siValid;
    return A->fm_valid(g.ctx.freq,g.ctx.lo)==0;
}

/* BK1080 <-> Si4732 for the FM page; kept in the store, persisted on exit. */
static inline void swapRx(void)
{
    if(!g.siOk) return;
    if(g.store.fm_rx){ si_power_down(); g.store.fm_rx=0; }
    else {
        A->fm_mute(true);
        if(si_power_up(0)) g.store.fm_rx=1;
        else { si_power_down(); g.siOk=false; }
    }
    if(!g.store.fm_rx) A->fm_mute(false);
    radio_tune();
}
static inline void swapKey(void){ if(g.scanState || g.ctx.is_am) return; swapRx(); }

/* ---- memory navigation ---- */
static inline uint16_t wrapf(int32_t f){ if(f<g.ctx.lo) return g.ctx.hi; if(f>g.ctx.hi) return g.ctx.lo; return (uint16_t)f; }
static inline bool validCh(uint8_t c)
{
    if(c>=BR_CH_MAX) return false;
    uint16_t v=g.ctx.ch[c];
    return v>=g.ctx.lo && (g.ctx.is_am ? v<=g.ctx.hi : v<g.ctx.hi);
}
static inline uint8_t findNext(uint8_t c, int8_t dir)
{
    for(uint8_t i=0;i<BR_CH_MAX;i++){
        if(c==0xFF) c=BR_CH_MAX-1u; else if(c>=BR_CH_MAX) c=0;
        if(validCh(c)) return c;
        c=(uint8_t)(c+dir);
    }
    return 0xFF;
}
static inline int configChannel(void)
{
    g.ctx.freq=g.ctx.sel_freq;
    if(g.ctx.is_mr){
        uint8_t c=findNext(g.ctx.sel_ch,+1);
        if(c==0xFF){ g.ctx.is_mr=false; return -1; }
        g.ctx.sel_ch=c; g.ctx.freq=g.ctx.ch[c];
    }
    return 0;
}

/* ---- non-blocking scan ---- */
static inline void settle(void){ g.scanTimer=g.siOn?0u:BR_SCAN_SETTLE; }   /* Si4732 tune already waited */
static inline void scanTuneNext(void)
{
    radio_mute(true);
    g.ctx.freq=wrapf((int32_t)g.ctx.freq + (int32_t)g.ctx.step*g.scanState);
    radio_tune(); settle();
}
static inline void stopScan(void)
{
    if(g.autoScan){ g.ctx.is_mr=true; g.ctx.sel_ch=0; }
    g.scanState=0; g.autoScan=false;
    configChannel(); radio_tune(); radio_mute(false);
}
static inline void scanStep(void)
{
    if(radio_locked()){
        if(!g.autoScan){
            g.scanState=0;
            if(!g.ctx.is_mr) g.ctx.sel_freq=g.ctx.freq;
            radio_mute(false); return;
        }
        if(g.chPos<BR_CH_MAX) g.ctx.ch[g.chPos++]=g.ctx.freq;
        if(g.chPos>=BR_CH_MAX){ stopScan(); return; }
    }
    if(g.autoScan && g.ctx.freq>=g.ctx.hi){ stopScan(); return; }
    scanTuneNext();
}
static inline void startManual(int8_t dir)
{
    if(g.scanState){ stopScan(); return; }
    g.autoScan=false; g.chPos=0; g.scanState=dir; scanTuneNext();
}
static inline void startAuto(void)
{
    if(g.scanState){ stopScan(); return; }
    g.autoScan=true; g.chPos=0; g.scanState=+1;
    for(uint8_t i=0;i<BR_CH_MAX;i++) g.ctx.ch[i]=0xFFFF;
    g.ctx.freq=g.ctx.lo; radio_mute(true); radio_tune(); settle();
}

/* ---- AM VFO entry in kHz: tune to it once it is in the band and no further
 * digit could keep it there (always so on LW and MW; on SW, 2300-2610 could
 * still become 23000-26100), or on MENU (force). Returns the value typed. ---- */
static __attribute__((noinline, unused)) uint32_t amEntry(bool force)
{
    uint32_t v=0;
    for(uint8_t i=0;i<g.inIdx;i++) v=v*10u+g.inBox[i];
    if(v>=g.ctx.lo && v<=g.ctx.hi && (force || g.inIdx>=5u || v*10u>g.ctx.hi)){
        g.ctx.sel_freq=(uint16_t)v; g.ctx.freq=(uint16_t)v; radio_tune(); g.inIdx=0;
    }
    return v;
}

/* ---- digit entry: 2-digit channel (MR / save), MHz (FM VFO), kHz (AM VFO) ---- */
static inline void digit(uint8_t d)
{
    if(g.askDelete||g.scanState) return;
    if(g.askSave || g.ctx.is_mr){                               /* 2-digit channel */
        if(g.inIdx<2) g.inBox[g.inIdx++]=d;
        if(g.inIdx>=2){
            uint8_t c=(uint8_t)(g.inBox[0]*10+g.inBox[1]-1); g.inIdx=0;
            if(g.askSave){ if(c<BR_CH_MAX) g.savePos=c; }
            else if(validCh(c)){ g.ctx.sel_ch=c; g.ctx.freq=g.ctx.ch[c]; radio_tune(); }
        }
        return;
    }
    if(g.ctx.is_am){                                            /* AM VFO: kHz */
        if(g.inIdx<5) g.inBox[g.inIdx++]=d;
        if(amEntry(false)>g.ctx.hi || g.inIdx>=5u){ g.inBox[0]=d; g.inIdx=1; }  /* past it: restart */
        return;
    }
    /* FM VFO: 4 digits, with the leading-digit>1 zero-pad trick */
    g.inBox[g.inIdx++]=d;
    if(g.inIdx==1 && g.inBox[0]>1){ g.inBox[1]=g.inBox[0]; g.inBox[0]=0; g.inIdx=2; }
    else if(g.inIdx>3){
        uint16_t f=(uint16_t)(g.inBox[0]*1000+g.inBox[1]*100+g.inBox[2]*10+g.inBox[3]); g.inIdx=0;
        if(f>=g.ctx.lo && f<=g.ctx.hi){ g.ctx.sel_freq=f; g.ctx.freq=f; radio_tune(); }
    }
}

/* ---- MENU: save (VFO) / delete (MR), persisted at once to the store. With
 * an AM frequency being typed, MENU tunes to it (in band) or drops it. ---- */
static inline void menu(void)
{
    if(g.ctx.is_am && g.inIdx && !g.ctx.is_mr && !g.askSave){ amEntry(true); g.inIdx=0; return; }
    g.inIdx=0;
    if(!g.ctx.is_mr){
        if(g.askSave){ g.ctx.ch[g.savePos]=g.ctx.freq; ctx_save(); br_store_save(); }
        g.askSave=!g.askSave;
    } else {
        if(g.askDelete){ g.ctx.ch[g.ctx.sel_ch]=0xFFFF; configChannel(); radio_tune(); ctx_save(); br_store_save(); }
        g.askDelete=!g.askDelete;
    }
}

/* ---- UP/DOWN: tune (VFO) or channel step (MR) ---- */
static inline void upDown(int8_t step)
{
    /* direction change while scanning is routed to the scan leaf, not here */
    if(g.askSave){
        if(step>0){ if(++g.savePos>=BR_CH_MAX) g.savePos=0; }
        else g.savePos=g.savePos?(uint8_t)(g.savePos-1u):(uint8_t)(BR_CH_MAX-1u);
        return;
    }
    if(g.ctx.is_mr){
        uint8_t c=findNext((uint8_t)(g.ctx.sel_ch+step),step);
        if(c!=0xFF && c!=g.ctx.sel_ch){ g.ctx.sel_ch=c; g.ctx.freq=g.ctx.ch[c]; radio_tune(); }
    } else {
        g.ctx.sel_freq=wrapf((int32_t)g.ctx.sel_freq + (int32_t)step*g.ctx.step);
        g.ctx.freq=g.ctx.sel_freq; radio_tune();
    }
}
static inline void toggleMr(void)
{
    g.ctx.is_mr=!g.ctx.is_mr;
    configChannel(); radio_tune();
    g.askSave=g.askDelete=false; g.inIdx=0;
}
static inline void cycleBand(void)
{
    g.ctx.band=(uint8_t)((g.ctx.band+1u)%g.ctx.nband);
    ctx_limits();
    if(g.ctx.freq<g.ctx.lo||g.ctx.freq>g.ctx.hi){ g.ctx.freq=g.ctx.lo; g.ctx.sel_freq=g.ctx.lo; }
    radio_tune();
}
/* F+key / long-press. F+1 / BAND (band), F+2 / A/B (swap or AM step) and
 * F+STAR (auto-scan) are routed by the root to the life and scan leaves, so
 * they are not handled here (that keeps the keys leaf from pulling in the band
 * limits, swapRx and the scan machine). */
static inline void func(uint8_t key)
{
    switch(key){
        case APP_KEY_0: g.running=false; break;
        case APP_KEY_3: toggleMr(); break;
        default: break;
    }
}

#endif /* BROADCASTRADIO_ENGINE_H */
