/* Copyright 2026 Armel F4HWN
 * https://github.com/armel
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's Broadcast FM app (UI_DisplayFM) and
 * F4WAT's si4732test (RDS poll).
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. (Apache-2.0)
 *
 * Broadcast Radio UI leaf: the whole screen for the active page (FM, AM or
 * SI4732 ABSENT) and the Si4732 RDS poll. No tuning logic: it only reads
 * g.ctx / g.store and draws. Loaded for a redraw and for the idle RDS poll, so
 * polling and drawing never cost a second leaf swap.
 */

#include "broadcastradio_app.h"

/* ---- RDS (Si4732 FM only) ---- */
/* Two RDS characters from s into p: the accented letters and symbols
 * (0x80..0xFF) as their ASCII look-alike (RDS_CHARS), the rest as spaces. */
static bool put2(uint8_t *p, const uint8_t *s)
{
    bool changed=false;
    for(uint8_t k=0;k<2u;k++){
        uint8_t ch=s[k];
        if(ch>=0x80u) A->asset_read((uint16_t)(RDS_CHARS-0x80u+ch),&ch,1);
        if(ch<' '||ch>'~') ch=' ';
        if(p[k]!=ch){ p[k]=ch; changed=true; }
    }
    return changed;
}
/* Drain the RDS FIFO (FM_RDS_STATUS 0x24 with INTACK). 0A/0B: 2 of the 8 PS
 * name characters. 2A: 4 of the 64 RadioText characters, a new A/B flag wiping
 * the old text. True when what is shown changed. */
static bool rdsPoll(void)
{
    uint8_t c[2]={0x24,0x01}, r[13];
    bool ps=false, rt=false;
    for(uint8_t n=0;n<8u;n++){
        if(!si_cmd(c,2,r,13) || !r[3]) break;
        uint8_t type=(uint8_t)(r[6]>>3), e=r[12];
        if(((e>>4)&3u)<=1u){
            if(type<=1u && (e&3u)<=1u){
                uint8_t seg=(uint8_t)(r[7]&3u);
                ps|=put2((uint8_t *)g.ps+seg*2u,r+10);
                if(!(g.psMask&(1u<<seg))){ g.psMask=(uint8_t)(g.psMask|(1u<<seg)); ps=true; }
            } else if(type==4u){
                uint8_t ab=(uint8_t)(((r[7]>>4)&1u)+1u), *p=(uint8_t *)g.rt+(r[7]&0x0Fu)*4u;
                if(ab!=g.rtAB){ g.rtAB=ab; for(uint8_t k=0;k<64u;k++) g.rt[k]=' '; rt=true; }
                if(((e>>2)&3u)<=1u) rt|=put2(p,r+8);
                if((e&3u)<=1u)      rt|=put2(p+2,r+10);
            }
        }
        if(r[3]<=1u) break;
    }
    return (ps && g.psMask==0x0Fu) || rt;
}
bool br_rds(void)
{
    return (!g.ctx.is_am && g.store.fm_rx && g.siOn) ? rdsPoll() : false;
}

/* ---- drawing ---- */
static char *num2(char *o, uint8_t n){ if(n<10)*o++='0'; return br_putu(o,n); }
static void numParen(char *o, uint8_t n, bool pad){ o=pad?num2(o,n):br_putu(o,n); *o++=')'; *o='\0'; }

/* A frequency in the big digits (13 px each, the point 3 px) at x, then its
 * unit ("MHz" / "kHz") in the small font on their bottom line, at ux. s needs
 * room for TEXT_MAX (br_put_t reads that much). Placed so that digits + unit
 * are centred on the screen:
 *   FM  "ddd.d" 25..80, MHz 82..103; " dd.d" (center) 32..74, MHz 76..97
 *   AM  n digits from 55 - 7n to 55 + 6n, kHz from 57 + 6n */
static void bigUnit(char *s, uint8_t x, uint8_t ux, uint16_t unit, bool center)
{
    A->display_freq(s,x,0,center);
    br_put_t(s,unit);
    A->print_normal(s,ux,0,1);
}
static void amBig(char *s, uint8_t n)
{
    s[n]='\0';
    bigUnit(s,(uint8_t)(55u-7u*n),(uint8_t)(57u+6u*n),T_KHZ,false);
}

/* the big frequency: FM "ddd.d" MHz, AM the integer kHz, both in the big
 * digits with their unit. */
static void freqBig(void)
{
    char s[6u+TEXT_MAX], *o;
    if(g.ctx.is_am){
        o=br_putu(s,g.ctx.freq);
        amBig(s,(uint8_t)(o-s));
    } else {
        bool low=g.ctx.freq<1000u;                   /* below 100 MHz: one digit less */
        o=s;
        if(low)*o++=' ';
        o=br_putu(o,g.ctx.freq);
        o[0]=o[-1]; o[-1]='.'; o[1]='\0';
        bigUnit(s,25,low?76u:82u,T_MHZ,true);
    }
}

#define F_X 70u                      /* F icon, as the resident apps */

/* The FM receiver capsule ("BK1080" / "SI4732") sits in the status bar between
 * the title capsule and the battery text (x >= BATT_X). Centre it in that gap
 * and refuse to build if it would reach the battery voltage / percentage. */
#define BATT_X       83u
#define RX_CHARS     (RX_NAME_STRIDE-1u)
#define TITLE_END_FM (2u + T_TITLE_FM_CHARS*4u)
#define RX_X         (TITLE_END_FM+1u+((BATT_X-TITLE_END_FM-1u)-(RX_CHARS*4u+3u))/2u+2u)
#define RX_END       (RX_X+RX_CHARS*4u)
_Static_assert(RX_X-2u>TITLE_END_FM+1u && RX_END<BATT_X,
               "the receiver capsule must not overlap the battery voltage/percent");

void br_draw(void)
{
    char b[6u+TEXT_MAX], *o;         /* br_put_t() at b + 6 at most (AM entry) */
    bool am=g.ctx.is_am;

    A->display_clear();
    br_status(am?T_TITLE_AM:T_TITLE_FM, am?T_TITLE_AM_CHARS:T_TITLE_FM_CHARS);

    /* AM page without a Si4732: say so, draw nothing else. */
    if(am && !g.siOk){
        br_put_t(b,T_NOSI);  A->print_bold(b,0,127,2);
        br_put_t(b,T_NOSI2); A->print_tiny(b,2,32,false,true);
        return;
    }

    /* status line extras: the F icon while armed, else (FM only) the active
     * receiver capsule when a Si4732 answered. */
    if(g.fArm) A->asset_read(BMP_F,A->status_line+F_X,BMP_F_LEN);
    else if(!am && g.siOk){
        br_put_t(b,RX_NAME+g.store.fm_rx*RX_NAME_STRIDE);
        A->print_inverse(b,RX_X,0,true,true,RX_END);
    }

    o=br_put_t(b,am?T_AM:T_FM); A->print_string(b,2,0,0,8); (void)o;

    /* RDS (Si4732 FM): RadioText on lines 4-5, station name right of the band */
    if(!am){
        if(g.rtAB){
            char t[33]; t[32]='\0';
            for(uint8_t h=0;h<64u;h=(uint8_t)(h+32u)){
                for(uint8_t k=0;k<32u;k++) t[k]=g.rt[h+k];
                A->print_tiny(t,0,(uint8_t)(32u+h/4u),false,true);
            }
        }
        if(g.psMask==0x0Fu) A->print_bold(g.ps,72,0,6);
    }

    /* band capsule, bottom left */
    o=br_put_t(b, (am?AM_BAND_NAME:BAND_NAME) + g.ctx.band*(am?AM_BAND_NAME_STRIDE:BAND_NAME_STRIDE));
    if(am){ *o++=' '; o=br_putu(o,g.ctx.step); *o++='k'; *o='\0'; }  /* AM: band + step, e.g. "PO 9k" */
    A->print_inverse(b,2,6,false,true,(uint8_t)(2u+(unsigned)(o-b)*4u));

    /* status (line 2) */
    if(g.askSave)        br_put_t(b,T_SAVE);
    else if(g.askDelete) br_put_t(b,T_DEL);
    else if(g.scanState){ if(g.autoScan) numParen(br_put_t(b,T_ASCAN),g.chPos,false); else br_put_t(b,T_MSCAN); }
    else if(g.ctx.is_mr) numParen(br_put_t(b,T_MR_CH),(uint8_t)(g.ctx.sel_ch+1),true);
    else {
        br_put_t(b,T_VFO);
        for(uint8_t i=0;i<BR_CH_MAX;i++) if(g.ctx.ch[i]==g.ctx.freq){ numParen(br_put_t(b,T_VFO_CH),(uint8_t)(i+1),true); break; }
    }
    A->print_string(b,0,127,2,10);

    /* line 0: input in progress / channel prompt / the frequency */
    if(g.inIdx>0){
        if(g.ctx.is_mr||g.askSave){                      /* channel number: "CH-XX" */
            o=br_put_t(b,T_CH);
            *o++=(char)('0'+g.inBox[0]);
            *o++=(g.inIdx>1)?(char)('0'+g.inBox[1]):'-';
            *o='\0';
            A->print_string(b,0,127,0,10);
        } else if(am){                                   /* AM kHz entry, left to right */
            for(uint8_t k=0;k<g.inIdx;k++) b[k]=(char)('0'+g.inBox[k]);
            amBig(b,g.inIdx);
        } else {                                         /* FM "ddd.d" */
            for(uint8_t k=0;k<4u;k++) b[k+(k==3u)]=(k<g.inIdx)?(char)('0'+g.inBox[k]):'-';
            b[3]='.'; b[5]='\0';
            bigUnit(b,25,82,T_MHZ,false);
        }
    } else if(g.askSave||g.askDelete){
        o=br_put_t(b,T_CH); o=num2(o,(uint8_t)((g.askSave?g.savePos:g.ctx.sel_ch)+1)); *o='\0';
        A->print_string(b,0,127,0,10);
    } else {
        freqBig();
    }
}
