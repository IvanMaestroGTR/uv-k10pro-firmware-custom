/* Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from F4WAT's si4732test and Armel F4HWN's UV-K10 paged
 * overlay framework. Licensed under the Apache License, Version 2.0 (Apache-2.0).
 *
 * HF leaf UI: the full screen (help / direct entry / AM / USB / LSB / CW). It is
 * swapped into the overlay window and calls only resident root services, never
 * another leaf. The controls (BW/SM/AVC, entry), the S-meter and the config
 * live in leaf_ctl.
 *
 * 2.7 layout ("A", the main-screen VFO look), 128x64:
 *   status : HF [MODE] band name ............ battery
 *   line 1-2 : the frequency in the main screen's big digits (MHz.kHz + 10 Hz
 *              in small digits, SSB/CW only), "MHz"
 *   line 3 : underline under the digit the step moves + S-meter bar (hf_meter)
 *   line 4 : S-meter scale (S5 S7 S9 +20)
 *   line 5 : RSSI dBuV + SNR dB, error code (hf_meter)
 *   line 6 : chips BW / SM / AVC (inverted = active) ...... STEP
 */
#include "hf_app.h"

/* Fixed frequency layout: the decimal point never moves. 2 MHz digits from
 * x=2, 1 MHz digit from x=15: the kHz digit cells then start at 31/44/57
 * (glyph columns +2..+11) and the two small 10 Hz digits at 70/77. */
#define SMALL_X 70u
/* x of the digit the step changes: AM {1,5 | 10,25 | 50,100 kHz} then SSB/CW
 * {10,50 | 100,500 Hz | 1,5 kHz}, indexed by (ssb?3:0)+stepIdx/2. */
static const uint8_t ux[6]={59u,46u,33u,77u,70u,59u};
static const char md[4][4]={"AM","USB","LSB","CW"};

/* inverted chip when on, plain text when off, on line 6 */
static void chip(const char *s,uint8_t x,uint8_t len,bool on){
 if(on)A->print_inverse(s,x,6,false,true,(uint8_t)(x+4u*len));
 else  A->print_tiny(s,x,49,false,true);
}

void hf_draw(void){
 A->display_clear();A->status_clear();A->draw_battery();
 A->print_tiny("HF",2,1,true,true);                            /* label in the status bar */
 if(help){                                                     /* help (MENU): one page of the key list from the assets */
  char t[]="HELP 0/0",l[32];t[5]=(char)(t[5]+help);t[7]=(char)(t[7]+HELP_PAGES);
  A->print_inverse(t,16,0,true,true,48);
  for(uint8_t i=0;i<HELP_LINES;i++){
   A->asset_read((uint16_t)(HELP+((help-1u)*HELP_LINES+i)*32u),l,32u);
   A->print_tiny(l,2,(uint8_t)(1u+8u*i),false,true);
  }
  A->print_tiny("MENU next  DOWN back  EXIT end",2,49,false,true);
  A->blit_status();A->blit_full();return;
 }
 if(entry){                                                    /* direct kHz entry: big typed value + hint */
  char e[12];
  if(ekhz){*A->append_u32(e,ekhz)=0;}else{e[0]='-';e[1]=0;}
  A->print_inverse("FREQ",16,0,true,true,32);
  A->display_freq(e,4,1,false);
  A->print_tiny("kHz",100,17,false,true);
  A->print_tiny("* OK  EXIT ANN",2,49,false,true);
  A->blit_status();A->blit_full();return;
 }
 uint8_t ml=(uint8_t)((ssb==1||ssb==2)?3u:2u);
 A->print_inverse(md[ssb],16,0,true,true,(uint8_t)(16u+4u*ml)); /* mode chip in the status bar */
 {                                                             /* band name from the asset table */
  struct{uint16_t lo,hi;char n[9];}b;b.n[8]=0;
  for(uint16_t o=BANDS;o<BANDS+BANDS_LEN;o+=12u){
   A->asset_read(o,&b,12u);
   if(freq>=b.lo&&freq<=b.hi){A->print_tiny(b.n,34,1,true,true);break;}
  }
 }
 /* frequency in 10 Hz units = kHz + BFO; bfo is a multiple of 10 within
  * +/-15990 (BFO_WIN), shifted positive so the /10 stays unsigned
  * (a signed one pulls in libgcc). */
 A->draw_frequency((uint32_t)freq*100u-2000u+(uint16_t)(bfo+20000)/10u,(uint8_t)(freq>=10000u?2u:15u),1u);
 if(!ssb)for(uint8_t x=SMALL_X;x<SMALL_X+14u;x++)A->fb[2][x]=0; /* AM: no 10 Hz digits */
 A->print_tiny("MHz",90,17,false,true);
 {uint8_t x=ux[(ssb?3u:0u)+(stepIdx>>1)],w=(uint8_t)((ssb&&stepIdx<4u)?6u:10u); /* step cursor */
  while(w--)A->fb[3][x++]|=0x01u;}
 A->print_tiny("5      7      9    +20",28,33,false,true);   /* S-meter scale; the bar (line 3) and RSSI/SNR (line 5) are hf_meter's, in leaf_ctl */
 {char b[]="BW 0.0k";uint16_t t;                               /* bandwidth chip (BAND) */
  static const uint8_t v[3]={12u,22u,30u};                    /* SSB voice: 1.2/2.2/3.0 kHz */
  if(ssb==0)t=(uint16_t)(10u*(bwIdx+1u));                      /* AM: 1.0/2.0/3.0/4.0 */
  else if(ssb==3)t=bwIdx?10u:5u;                              /* CW: 0.5/1.0 */
  else t=v[bwIdx];
  b[3]=(char)('0'+t/10u);b[5]=(char)('0'+t%10u);
  chip(b,3,7,true);}
 {char s[]="SM0";s[2]=(char)(s[2]+smIdx);chip(s,36,3,smIdx!=0);} /* soft mute (blue SIDE3) */
 if(ssb){char s[]="AVC0";s[3]=(char)(s[3]+avc);chip(s,53,4,avc!=0);} /* SSB/CW AVC (A/B); AM's own AVC is separate, always on */
 {char sp[12]="STEP ";uint32_t v=ssb?stepHz[stepIdx]:stepKHz[stepIdx];bool k=!ssb;
  if(v>=1000u){v/=1000u;k=true;}
  char *o=A->append_u32(sp+5,v);if(k)*o++='k';else{*o++='H';*o++='z';}*o=0;
  A->print_tiny(sp,(uint8_t)(128u-4u*(uint8_t)(o-sp)),49,false,true);}
 /* no blit: the root calls hf_meter (leaf_ctl) next, which draws the meter and blits */
}
