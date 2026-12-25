/* Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from F4WAT's si4732test and Armel F4HWN's UV-K10 paged
 * overlay framework. Licensed under the Apache License, Version 2.0 (Apache-2.0).
 *
 * HF: a continuous MW / SW receiver on the Si4732 alone (never the BK1080),
 * covering the whole AM range the chip tunes, 150 - 26100 kHz in one block (no
 * broadcast sub-bands, no gaps), with AM envelope and USB / LSB / CW via the
 * SSB patch. The tuning step is user-selectable: 1 / 5 / 10 / 25 / 50 /
 * 100 kHz in AM, and 10 Hz .. 5 kHz (BFO + VFO carry) in SSB/CW. 0 cycles
 * AM -> USB -> LSB -> CW, UP/DOWN tunes by the step, F cycles the step, * types
 * a frequency, MENU shows the help pages, EXIT/PTT quit. The
 * frequency, mode and step are remembered. (FM was removed: this is not a broadcast app.)
 *
 * Paged form: this file is the resident root (bit-bang I2C driver, receiver
 * engine, key loop, shared state). The screen lives in leaf_ui.c and the
 * BW/SM/AVC, direct-entry, S-meter and config code in leaf_ctl.c, each swapped
 * into the overlay window (leaf_cw.c, the CW decoder, is unbuilt). The split makes room for later leaves (memories, bands) without
 * growing the resident root past the 4 KiB overlay.
 */
#include "hf_app.h"
#include "patch_map.h"   /* generated: patch split (asset + data leaves) + cmd_0x15 */

void *memset(void *p,int c,size_t n){uint8_t *b=p;while(n--)*b++=c;return p;}
void *memcpy(void *p,const void *q,size_t n){uint8_t *d=p;const uint8_t *s=q;while(n--)*d++=*s++;return p;}

/* ---- shared state, resident (declared extern in hf_app.h) ---- */
const app_api_t *A;
uint8_t ssb;                          /* 0 = AM, 1 = USB, 2 = LSB, 3 = CW */
uint16_t freq;                        /* tuned frequency in kHz */
uint8_t stepIdx;                      /* step index 0..5 -> stepKHz[] */
uint8_t entry;                        /* direct-entry mode: 0 off, 1 typing a kHz value */
uint8_t help;                         /* help screen (MENU): 0 off, else the page shown */
uint32_t ekhz;                        /* accumulated kHz value during direct entry */
uint8_t err;                          /* 0 ok, 1 no ACK, 2 CTS timeout, 3 wrong part */
uint8_t st;                           /* last status byte */
const uint8_t stepKHz[6]={1u,5u,10u,25u,50u,100u};
int16_t bfo;                          /* SSB/CW fine-tune offset in Hz (0 in AM); carried into freq at +/-1 kHz */
const uint16_t stepHz[6]={10u,50u,100u,500u,1000u,5000u}; /* SSB/CW tuning steps in Hz (BFO + VFO carry) */
uint8_t bwIdx=1u;                     /* bandwidth index in the current mode's set (narrow->wide), clamped on mode change */
uint8_t smIdx=1u;                     /* soft-mute level: 0 off, 1 (10 dB), 2 (20 dB) */
uint8_t avc=1u;                       /* SSB/CW AVC (A/B key): 1 on (default since 2.11: louder weak signals; its swell now only follows the rare retunes, see BFO_WIN), 0 off */

/* ---- shared state ---- */
uint16_t amFreq=9500;                 /* last tuned frequency in kHz (restored at launch); the UI leaf writes it on direct entry */
/* ---- root-only state ---- */
static uint16_t r33save;              /* BK4829 REG_33 saved on entry (VHF/UHF LNA state) */

__attribute__((noinline))uint64_t __aeabi_uidivmod(uint32_t n,uint32_t d){return A->uidivmod(n,d);}
uint64_t __aeabi_uidiv(uint32_t n,uint32_t d)__attribute__((alias("__aeabi_uidivmod")));

/* ---- bit-bang I2C on GPIOB (PY32: MODER +0x00, IDR +0x10, BSRR +0x18, BRR +0x28) ---- */
#define GB(o)   (*(volatile uint32_t *)(0x50000400u+(o)))
#define SCL     (1u<<8)
#define SDA     (1u<<9)
static void dly(void){for(volatile unsigned i=0;i<40;i++);   /* ~5 us half period, like the stock */}
/* SCL as open-drain so the Si4732 can clock-stretch while it computes RSSI/SNR
 * and fetches RDS blocks; PB8 MODER bits 17:16 (00 input, 01 output). */
static void scl(bool h){
 if(h){
  GB(0)&=~(3u<<16);                                  /* PB8 -> input, pull-up raises SCL */
  dly();
  for(unsigned t=0;t<4000u && !(GB(0x10)&SCL);t++);  /* honor clock stretching (bounded) */
 }else{
  GB(0x28)=SCL;                                      /* ODR low */
  GB(0)=(GB(0)&~(3u<<16))|(1u<<16);                  /* PB8 -> output, drives SCL low */
  dly();
 }
}
static void sda(bool h){if(h)GB(0x18)=SDA;else GB(0x28)=SDA;dly();}
static void sda_out(bool o){uint32_t m=GB(0)&~(3u<<18);GB(0)=o?m|(1u<<18):m;}
static void start(void){sda(1);scl(1);sda(0);scl(0);}
static void stop(void){sda(0);scl(1);sda(1);}
static bool wr(uint8_t b){
 for(unsigned i=0;i<8;i++){sda(b&0x80);scl(1);scl(0);b<<=1;}
 sda_out(false);scl(1);bool ack=false;
 for(unsigned t=0;t<255&&!ack;t++)ack=!(GB(0x10)&SDA);  /* stock polls the ACK up to 255 times */
 scl(0);sda_out(true);return ack;
}
static uint8_t rd(bool more){
 uint8_t b=0;sda_out(false);
 for(unsigned i=0;i<8;i++){scl(1);b=(b<<1)|((GB(0x10)&SDA)?1:0);scl(0);}
 sda_out(true);sda(!more);scl(1);scl(0);return b;
}
static bool rx(uint8_t *r,unsigned n){
 start();if(!wr(0x23)){stop();err=1;return false;}
 for(unsigned i=0;i<n;i++)r[i]=rd(i+1<n);
 stop();st=r[0];return true;
}
static bool wait(uint8_t mask,unsigned ms){
 uint8_t s;
 while(ms--){if(!rx(&s,1))return false;if(s&mask)return true;A->delay_ms(1);}
 err=2;return false;
}
bool cmd(const uint8_t *c,unsigned n,uint8_t *r,unsigned rn){
 if(!wait(0x80,300))return false;
 start();if(!wr(0x22)){stop();err=1;return false;}
 for(unsigned i=0;i<n;i++)if(!wr(c[i])){stop();err=1;return false;}
 stop();
 if(!wait(0x80,1000))return false;
 return rn?rx(r,rn):true;
}

/* Force the BK4829 VHF LNA (REG_33 bit 0x04) off so the BK4819 front end does
 * not inject into the Si4732 AM/SSB antenna path. REG_33 is saved on entry and
 * restored on exit. */
static void vhf_lna_off(void){A->bk_write(0x33,(uint16_t)(A->bk_read(0x33)&~0x04u));}

void prop(uint16_t p,uint16_t v){uint8_t c[]={0x12,0,p>>8,p&0xff,v>>8,v&0xff},r;cmd(c,6,&r,0);}

/* Load the Si4732 SSB patch into chip RAM: PATCH_BLOCKS lines of 8 bytes, each
 * [0x15|0x16][7 payload]. The 7 payload bytes of block b come from the asset
 * area (b < PATCH_ASSET_BLOCKS, read by asset_read) or from a data leaf
 * (leaf_load into the window, then copy). cmd_0x15 lists, sorted, the blocks
 * whose command byte is 0x15 (the rest 0x16). Resident in the root so a
 * leaf_load of a patch leaf never overwrites the running loader.
 * NOTE (project ASM-for-size rule): left in C until a build shows the root
 * overflowing its budget; if so the inner line loop is rewritten in assembly
 * with this C kept as the reference comment and the byte win measured. */
static void hf_stream_patch(void){
 uint8_t line[8];
 uint16_t ci=0,next15=0xffff,loaded=0xffff;
 if(CMD_0X15_SIZE)A->asset_read(CMD15,&next15,2);        /* cmd_0x15 lives in the asset area */
 for(uint16_t b=0;b<PATCH_BLOCKS;b++){
  if(ci<CMD_0X15_SIZE&&b==next15){line[0]=0x15;if(++ci<CMD_0X15_SIZE)A->asset_read((uint16_t)(CMD15+ci*2u),&next15,2);}
  else line[0]=0x16;
  if(b<PATCH_ASSET_BLOCKS){
   A->asset_read((uint16_t)(PATCH_ASSET+b*PATCH_BLOCK_BYTES),&line[1],PATCH_BLOCK_BYTES);
  }else{
   uint16_t rb=(uint16_t)(b-PATCH_ASSET_BLOCKS);
   uint16_t lf=(uint16_t)(rb/PATCH_MAX_LEAF_BLK),in=(uint16_t)(rb%PATCH_MAX_LEAF_BLK);
   if(loaded!=lf){A->leaf_load((uint8_t)(PATCH_FIRST_LEAF_ID+lf));loaded=lf;}
   memcpy(&line[1],__leaf_win+in*PATCH_BLOCK_BYTES,PATCH_BLOCK_BYTES);
  }
  cmd(line,8,0,0);
  if(err)return;
 }
}

static bool stc(void){
 uint8_t r;static const uint8_t gis[]={0x14};
 for(unsigned t=0;;t++){if(!cmd(gis,1,&r,1))return false;if(st&0x01)return true;if(t>=2000){err=2;return false;}A->delay_ms(2);}
}

void tune(void){
 uint8_t r[8];
 /* AM/SSB tune (SSB shares the 0x40 opcode). SSB sets ARG1 = FAST(bit0) | USBLSB<<6.
  * pu2clr USBLSB is 2=USB,1=LSB. ssb: 1=USB, 2=LSB, 3=CW (USB-based); so LSB->1, USB/CW->2. AM: ARG1=0. */
 uint8_t a1=ssb?(uint8_t)(0x01u|(((ssb==2)?1u:2u)<<6)):0x00u;
 uint8_t c[]={0x40,a1,freq>>8,freq&0xff,0,freq>1799};      /* AM_TUNE_FREQ, ANTCAP forced on SW */
 if(!cmd(c,6,r,0))return;
 if(!stc())return;
 uint8_t s[]={0x42,0x01};cmd(s,2,r,8);                     /* AM_TUNE_STATUS, INTACK clears STC */
}

/* Effective BFO sent to the chip = the CW tone offset (CW only) + the fine-tune
 * offset, both in Hz. Resident: the fine-tuning loop and the UI leaf both call it. */
void setbfo(void){prop(0x0100,(uint16_t)(bfo+((ssb==3)?CW_BFO:0)));}

/* Bandwidth + soft mute (BAND / blue SIDE3) live in the CTL leaf: hf_dsp() cycles
 * them and writes the Si4732 properties. Their apply is only needed at power-up
 * and on a key press, so keeping that code out of the resident root saves the
 * scarce overlay space. setbfo stays resident (the fine-tuning loop calls it
 * every step). hf_dsp(0) = clamp bwIdx to the mode + apply both (used by
 * power_up and the mode switch); hf_dsp(BAND|SIDE3) = cycle that control first. */

/* Full redraw: the screen leaf draws everything but the S-meter, then the CTL
 * leaf adds the meter and blits. CTL stays resident afterwards, so the key
 * handlers (hf_dsp / hf_entry) and the periodic meter refresh call it without
 * a reload. */
static void draw(void){A->leaf_load(LEAF_UI);hf_draw();A->leaf_load(LEAF_CTL);hf_meter();}

static void power_up(void){
 GB(0x18)=SCL|SDA;sda_out(true);A->delay_ms(10);       /* bus idle high */
 /* ssb: PATCH(0x20)|XOSCEN(0x10)|FUNC AM-family(1) = 0x31; plain AM = 0x11 */
 uint8_t up[]={0x01,ssb?0x31:0x11,0x05};               /* ARG2: analog audio out */
 static const uint8_t rev[]={0x10};
 uint8_t r[9];
 if(!cmd(up,3,r,0))return;
 A->delay_ms(500);                                     /* 32.768 kHz crystal settling */
 if(ssb){
  A->display_clear();                                  /* the patch load is slow (1105 I2C lines + settle): tell the user to wait */
  A->print_bold("SSB INIT",0,127,2);
  A->print_tiny("LOADING PATCH ...",2,40,false,true);
  A->blit_full();
  hf_stream_patch();                                   /* load the SSB patch into chip RAM */
  if(err)return;
 }else{
  if(!cmd(rev,1,r,9))return;
  if(r[1]!=0x20){err=3;return;}                        /* GET_REV PN must be 0x20 (Si4732) */
 }
 prop(0x4000,63);                                      /* RX_VOLUME = 63 */
 prop(0x3103,0x7800);                                  /* AM_AVC_MAX_GAIN */
 uint8_t gctl[]={0x80,0x04},gset[]={0x81,0x04};        /* GPO2 output, driven high: AM amp fed by GPO2/AM_EN */
 cmd(gctl,2,r,0);cmd(gset,2,r,0);
 A->leaf_load(LEAF_CTL);hf_dsp(0);                     /* reband may have streamed the patch over the window. Clamp bwIdx + apply bandwidth (AM filter / SSB_MODE) + soft mute */
 if(ssb)setbfo();                                      /* BFO for USB/LSB/CW */
 tune();
 A->audio_path(true);
}

static void reband(void){
 static const uint8_t down[]={0x11};uint8_t r;
 cmd(down,1,&r,0);A->delay_ms(10);
 err=0;st=0;
 vhf_lna_off();
 power_up();
}

void clampf(int32_t f){
 if(f<(int32_t)AM_LO)f=AM_LO;else if(f>(int32_t)AM_HI)f=AM_HI;  /* continuous, no gaps */
 amFreq=freq=(uint16_t)f;
}

__attribute__((section(".text.entry"),used))
void app_main(const app_api_t *api){
 A=api;err=0;st=0;
 A->leaf_load(LEAF_CTL);hf_cfg(0);                         /* saved mode / kHz / step / BW / SM / AVC (CTL leaf) */
 A->backlight_on();A->battery_sample();
 A->display_clear();A->print_bold("HF INIT",0,127,3);A->blit_full();
 uint16_t r47=A->bk_read(0x47);A->set_af(APP_AF_MUTE);     /* mute the BK4829 AF while the Si4732 plays */
 r33save=A->bk_read(0x33);
 vhf_lna_off();
 power_up();
 draw();
 uint8_t prev=A->get_key();uint32_t rep=A->ticks_ms()+300,last=A->ticks_ms();
 for(;;){
  A->leaf_load(LEAF_CTL);                                /* CTL leaf resident by default (no-op when it already is); UI swaps in to draw */
  A->delay_ms(30u);uint32_t now=A->ticks_ms();uint8_t k=A->get_key();
  if(k==APP_KEY_SAVER){prev=APP_KEY_INVALID;A->backlight_update();continue;}
  if(k==APP_KEY_WAKE){prev=APP_KEY_INVALID;draw();continue;}
  bool fresh=k!=prev;prev=k;
  if(fresh)rep=now+300;
  if(entry){if(fresh){hf_entry(k);draw();}A->backlight_update();continue;} /* direct kHz entry: handled in the CTL leaf */
  if(help){                                              /* help (MENU): MENU/UP next page (past the last closes), DOWN previous, EXIT/PTT closes */
   if(fresh&&k!=APP_KEY_INVALID){
    if(k==APP_KEY_EXIT||k==APP_KEY_PTT)help=0;
    else if(k==APP_KEY_DOWN){if(help>1u)help--;}
    else if(k==APP_KEY_MENU||k==APP_KEY_UP){if(++help>HELP_PAGES)help=0;}
    draw();}
   A->backlight_update();continue;}
  bool step=(k==APP_KEY_UP||k==APP_KEY_DOWN)&&(fresh||(int32_t)(now-rep)>=0);
  if(step&&!fresh)rep=now+150;
  if(fresh&&(k==APP_KEY_EXIT||k==APP_KEY_PTT))break;
  if(fresh&&k==APP_KEY_STAR){entry=1;ekhz=0;draw();continue;}          /* '*' : direct kHz entry */
  if(fresh&&k==APP_KEY_F){if(++stepIdx>=NSTEP)stepIdx=0;draw();continue;} /* F : cycle the step */
  if(fresh&&(k==APP_KEY_K10_BAND||k==APP_KEY_K10_SIDE3)){hf_dsp(k);draw();continue;} /* BAND bandwidth / blue SIDE3 soft mute (CTL leaf) */
  if(fresh&&k==APP_KEY_K10_AB){avc^=1u;hf_dsp(0);tune();draw();continue;} /* A/B : SSB/CW AVC on/off (in AM it only sets the preference). SSB_MODE latches at the next tune, hence tune() */
  if(fresh&&k==APP_KEY_MENU){help=1;draw();continue;}     /* MENU : help pages */
  if(fresh&&k==APP_KEY_0){                                /* 0 : cycle the mode (MENU until 2.7) */
   uint8_t po=ssb;                                        /* sideband before the change */
   ssb=(uint8_t)((ssb+1)&3u);                             /* AM -> USB -> LSB -> CW -> AM */
   bfo=0;                                                 /* start every mode centered on the kHz grid */
   freq=amFreq;
   if(po&&ssb){hf_dsp(0);setbfo();tune();} /* within SSB family (USB/LSB/CW): reconfig bw/sm + BFO, re-tune, no power-cycle */
   else reband();                                         /* AM<->SSB: power-cycle (reloads the patch and shows SSB INIT when entering SSB) */
   draw();continue;}                                      /* draw() reloads the leaves reband's patch stream clobbered */
  if(step){                                                     /* UP/DOWN by the selected step */
   int32_t dir=(k==APP_KEY_UP?1:-1);err=0;
   if(ssb){                                                     /* SSB/CW: fine via BFO (Hz), carry into the 1 kHz VFO */
    int32_t nb=(int32_t)bfo+dir*(int32_t)stepHz[stepIdx],df=0;
    /* The BFO roams +/- BFO_WIN Hz before the VFO is retuned. Each retune makes
     * the SSB AVC swell loud then settle (2.10 diag on air: fewer retunes is what
     * helps). A retune lands the BFO on the far side, about BFO_LAND Hz the other
     * way, so the next retune in the same direction is ~BFO_WIN+BFO_LAND
     * (25 kHz) away, while turning back leaves BFO_WIN-BFO_LAND (5 kHz). */
    if(nb>=BFO_WIN){while(nb>-BFO_LAND){nb-=1000;df++;}}       /* up: land in -11000..-10000 */
    else if(nb<=-BFO_WIN){while(nb<BFO_LAND){nb+=1000;df--;}}  /* down: land in 10000..11000 */
    bfo=(int16_t)nb;
    if(df){                                                     /* VFO moved: retune (rare, see BFO_WIN). The AVC swell after it was isolated on air in 2.5; an AVC max-gain clamp (2.3), an AGC freeze (2.4) and a longer mute (2.10) did not help, fewer retunes did. */
     prop(0x4000,0);                                           /* RX_VOLUME = 0: mute the retune click */
     clampf((int32_t)freq+df);tune();setbfo();                 /* tune() waits for STC; the new BFO goes in before the unmute */
     prop(0x4000,63);                                          /* RX_VOLUME restored */
    }
    setbfo();                                                   /* always refresh the fine offset */
   }else{clampf((int32_t)freq+dir*(int32_t)STEP_KHZ());tune();} /* AM: whole-kHz VFO step */
   draw();
  }
  if(err==0&&now-last>=300){last=now;hf_meter();}        /* periodic S-meter refresh only (CTL leaf, resident here): reads AM_RSQ_STATUS, redraws the meter rows. (CW decoder deactivated: CW is an aural mode drawn here like AM/USB/LSB; to restore see build.sh + hf_app.h LEAF_CW/hf_cw) */
  A->backlight_update();
 }
 static const uint8_t down[]={0x11};uint8_t r;
 if(err!=1)cmd(down,1,&r,0);
 A->audio_path(false);A->bk_write(0x47,r47);A->bk_write(0x33,r33save);
 A->leaf_load(LEAF_CTL);hf_cfg(1);                         /* save the settings if they changed */
 for(unsigned n=0;n<3;){n=A->get_key()==APP_KEY_INVALID?n+1:0;A->backlight_update();A->delay_ms(10);}
}
