/* Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from F4WAT's si4732test and Armel F4HWN's UV-K10 paged
 * overlay framework. Licensed under the Apache License, Version 2.0 (Apache-2.0).
 *
 * HF leaf CTL (2.7): the leaf resident while the receiver idles. It holds the
 * controls that run on a key press or at power up (bandwidth, soft mute, AVC
 * bit, direct kHz entry), the S-meter refreshed every 300 ms, and the config
 * load/save. Split out of leaf_ui so the screen leaf has room for the
 * big-digit VFO, and out of the root to keep it under its budget. It calls only
 * resident root services, never another leaf (OVERLAY NOCROSSREFS).
 */
#include "hf_app.h"

/* ---- bandwidth + soft mute ----
 * bwIdx indexes a per-mode set, narrow -> wide:
 *   AM  : AM_CHANNEL_FILTER (0x3102) AMCHFLT = 4-bwIdx -> 1/2/3/4 kHz (0..3),
 *         plus AMPLFLT (bit 8) = AM power-line noise-rejection filter, kept on.
 *   SSB : SSB_MODE (0x0101) AUDIOBW = bwIdx   -> 1.2/2.2/3.0 kHz (0..2).
 *   CW  : SSB_MODE AUDIOBW = 4+bwIdx          -> 0.5/1.0 kHz    (0..1).
 * SSB_MODE keeps DSP_AFCDIS + SBCUTFLT=1 (0x8010) and AVCEN (bit 12) from the A/B toggle. */
static uint8_t bwN(void){return ssb?(ssb==3?2u:3u):4u;}
static void apply_bw(void){
 if(ssb)prop(0x0101,(uint16_t)(0x8010u|((uint16_t)avc<<12)|(ssb==3?(uint8_t)(4u+bwIdx):bwIdx))); /* AVCEN (bit 12) from the A/B toggle, on by default since 2.11 */
 else   prop(0x3102,(uint16_t)(0x0100u|(uint8_t)(4u-bwIdx)));
}
/* Soft mute: 0x3302 max attenuation (0 disables), 0x3303 SNR threshold to
 * engage. Same property numbers in AM and SSB. */
static void apply_sm(void){
 static const uint8_t att[3]={0u,10u,20u};
 prop(0x3302,att[smIdx]);
 if(smIdx)prop(0x3303,(uint16_t)(smIdx*4u));   /* engage below SNR 4 (lvl1) / 8 (lvl2) */
}
void hf_dsp(uint8_t key){
 if(key==APP_KEY_K10_SIDE3){if(++smIdx>=3u)smIdx=0;}       /* blue SIDE3 : cycle soft mute */
 else if(key==APP_KEY_K10_BAND){if(++bwIdx>=bwN())bwIdx=0;} /* BAND : cycle bandwidth */
 if(bwIdx>=bwN())bwIdx=(uint8_t)(bwN()-1u);                /* clamp to the current mode's step count */
 apply_bw();apply_sm();
}

/* Direct kHz entry, one fresh keypress (root guards with entry && fresh and
 * redraws after). */
void hf_entry(uint8_t k){
 if(k<=APP_KEY_9){if(ekhz<100000u)ekhz=ekhz*10u+k;}
 else if(k==APP_KEY_STAR||k==APP_KEY_MENU){               /* validate the typed kHz */
  entry=0;
  if(ekhz>=AM_LO&&ekhz<=AM_HI){amFreq=freq=(uint16_t)ekhz;tune();} /* patch stays loaded; just retune */
  bfo=0;if(ssb)setbfo();                                  /* a typed frequency recenters the fine offset */
 }
 else if(k==APP_KEY_EXIT||k==APP_KEY_PTT)entry=0;
}

/* Right-justified unsigned decimal into d chars, space padded. */
static void decs(char *p,uint32_t n,unsigned d){do{p[--d]=(char)('0'+n%10u);n/=10u;}while(n&&d);while(d)p[--d]=' ';}

/* S-meter, redrawn alone every 300 ms (and after each hf_draw): line 3 except
 * bit 0 (hf_draw's step underline) and line 5, then the blit. AM_RSQ_STATUS is
 * valid in AM and SSB: RESP4 RSSI dBuV, RESP5 SNR dB. Bar: 38 segments of
 * 3 px from x=7, 3/4 segment per dB up to S9 (34 dBuV = segment 25; S5 =
 * 10 dBuV, S7 = 22, 6 dB per S unit), then 0.3 segment per dB (+20 = 31),
 * matching the scale hf_draw prints on line 4.
 * On the K10 the Si4732 sees the signal after the radio's own RF gain.
 * Measured with a tinySA (2026-12-21): -73 dBm at the
 * antenna reads 83 dBuV, flat 3.5-14.2 MHz, so HF_RSSI_OFS = 49 dB brings it back
 * to antenna level (S9 = 34 dBuV). The chip reading saturates at 99 dBuV, so
 * the meter tops out near S9+16. */
#define HF_RSSI_OFS 49u
void hf_meter(void){
 if(entry|help)return;                                     /* the entry and help screens have no meter (and are already blitted) */
 uint8_t q[]={0x43,0x00},r[6]={0};cmd(q,2,r,6);
 uint8_t rs=(uint8_t)(r[4]>HF_RSSI_OFS?r[4]-HF_RSSI_OFS:0u),L=(uint8_t)(rs<34u?(rs*3u)>>2:25u+(uint8_t)(((rs-34u)*3u)/10u));
 if(L>38u)L=38u;
 for(uint8_t x=0;x<128u;x++){A->fb[3][x]&=0x01u;A->fb[5][x]=0;}
 A->print_tiny("S",1,26,false,true);
 for(uint8_t i=0;i<38u;i++){
  uint8_t *p=&A->fb[3][7u+3u*i];
  if(i<L){uint8_t v=(uint8_t)(i>=25u?0xFCu:0xF8u);p[0]|=v;p[1]|=v;} /* taller above S9 */
  else p[0]|=0x80u;                                                  /* unlit: baseline dot */
 }
 char m[]="000 dBuV   SNR 00 dB";decs(m,rs,3);decs(m+15,r[5],2);
 A->print_tiny(m,2,41,false,true);
 if(err){char e[]="ERR 0";e[4]=(char)('0'+err);A->print_tiny(e,106,41,false,true);}
 A->blit_status();A->blit_full();
}

/* Config, 7 bytes: c[0]=ssb, c[1..2]=amFreq (kHz), c[3]=stepIdx, c[4]=bwIdx,
 * c[5]=smIdx, c[6]=avc. Load (save=0) keeps the defaults for absent or out of
 * range bytes (0xFF past a shorter, older config); save (1) writes only when a
 * byte differs from what is stored, so an unchanged exit costs no flash write. */
void hf_cfg(uint8_t save){
 uint8_t o[7],c[7];A->cfg_load(o,7);
 if(!save){
  if(o[0]!=0xffu){ssb=(uint8_t)(o[0]&3u);amFreq=(uint16_t)(o[1]|(o[2]<<8));if(o[3]<NSTEP)stepIdx=o[3];
   if(o[4]<4u)bwIdx=o[4];                                  /* hf_dsp(0) clamps to the mode's step count */
   if(o[5]<3u)smIdx=o[5];
   if(o[6]<2u)avc=o[6];}
  if(amFreq<AM_LO||amFreq>AM_HI)amFreq=9500;               /* default: 9.5 MHz (31 m) */
  freq=amFreq;return;
 }
 c[0]=ssb;c[1]=(uint8_t)amFreq;c[2]=(uint8_t)(amFreq>>8);c[3]=stepIdx;c[4]=bwIdx;c[5]=smIdx;c[6]=avc;
 for(uint8_t i=0;i<7u;i++)if(c[i]!=o[i]){A->cfg_save(c,7);break;}
}
