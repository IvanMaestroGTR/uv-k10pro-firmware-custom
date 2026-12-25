/* Copyright 2026 Armel F4HWN
 * https://github.com/armel
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's Broadcast FM app and F4WAT's si4732test.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. (Apache-2.0)
 *
 * Broadcast Radio root (resident): the Si4732 bit-bang I2C driver, the unified
 * FM+AM memory store (one rec_log record in the app's own log sectors), the shared
 * display primitives and the key loop that pages the ui / keys / scan / life
 * leaves into the overlay window. F + BAND switches the FM and AM pages.
 */

#include "broadcastradio_app.h"

br_globals_t g;
const app_api_t *A;

/* ======================================================================
 * Si4732 bit-bang I2C (UV-K10 Pro), same bus as the BK1080: PB8 = SCL,
 * PB9 = SDA, address 0x22 write / 0x23 read. Open-drain so the chip can
 * stretch SCL; every transaction leaves both lines push-pull high, as the
 * resident BK1080 driver expects. (Armel's fm_app / F4WAT's si4732test.)
 * ====================================================================== */
#define GPIOB(o)  (*(volatile uint32_t *)(0x50000400u + (o)))
#define G_MODER   0x00u
#define G_IDR     0x10u
#define G_BSRR    0x18u
#define G_BRR     0x28u
#define SCL       (1u << 8)
#define SDA       (1u << 9)
#define SCL_OUT   (1u << 16)
#define SDA_OUT   (1u << 18)
#define SI_WRITE  0x22u
#define SI_READ   0x23u
#define SI_CTS    0x80u

static void dly(void){ for(volatile unsigned i=0;i<40u;i++); }
static void line(uint8_t n, bool high)
{
    uint32_t m=GPIOB(G_MODER)&~(3u<<(2u*n));
    if(high){
        GPIOB(G_MODER)=m;
        dly();
        if(n==8u) for(unsigned t=0;t<4000u && !(GPIOB(G_IDR)&SCL);t++);
    } else {
        GPIOB(G_BRR)=1u<<n;
        GPIOB(G_MODER)=m|(1u<<(2u*n));
        dly();
    }
}
#define scl(h) line(8u,(h))
#define sda(h) line(9u,(h))
static void i2cStart(void){ sda(1); scl(1); sda(0); scl(0); }
static void i2cStop(void)
{
    sda(0); scl(1); sda(1);
    GPIOB(G_BSRR)=SCL|SDA;
    GPIOB(G_MODER)|=SCL_OUT|SDA_OUT;
}
static uint16_t xfer(uint16_t w)
{
    uint16_t in=0;
    for(uint8_t i=0;i<9u;i++){
        sda(w&0x100u); scl(1);
        in=(uint16_t)((in<<1)|((GPIOB(G_IDR)&SDA)?1u:0u));
        scl(0); w=(uint16_t)(w<<1);
    }
    return in;
}
static bool wr(uint8_t b){ return !(xfer((uint16_t)((b<<1)|1u))&1u); }
static bool siRead(uint8_t *r, uint8_t n)
{
    i2cStart();
    bool ok=wr(SI_READ);
    if(ok) for(uint8_t i=0;i<n;i++) r[i]=(uint8_t)(xfer((uint16_t)(0x1FEu|((uint8_t)(i+1u)==n)))>>1);
    i2cStop();
    return ok;
}
static bool siWaitCts(void)
{
    uint8_t s;
    for(uint16_t ms=0;ms<1000u;ms++){
        if(!siRead(&s,1)) return false;
        if(s&SI_CTS) return true;
        A->delay_ms(1);
    }
    return false;
}
bool si_cmd(const uint8_t *c, uint8_t n, uint8_t *r, uint8_t rn)
{
    if(!siWaitCts()) return false;
    i2cStart();
    bool ok=wr(SI_WRITE);
    for(uint8_t i=0;ok && i<n;i++) ok=wr(c[i]);
    i2cStop();
    if(!ok || !siWaitCts()) return false;
    return rn ? siRead(r,rn) : true;
}
/* POWER_UP (am: 0 FM, 1 AM) from the matching script, check GET_REV's part
 * number (0x20 = Si4732), then run the rest of the script. */
bool si_power_up(uint8_t am)
{
    uint8_t s[(SI_INIT_FM_LEN > SI_INIT_AM_LEN) ? SI_INIT_FM_LEN : SI_INIT_AM_LEN];
    uint8_t r[2], getRev=0x10;
    const uint8_t *p=s;
    A->asset_read(am?SI_INIT_AM:SI_INIT_FM, s, am?SI_INIT_AM_LEN:SI_INIT_FM_LEN);
    if(!si_cmd(p+1,*p,NULL,0)) return false;
    if(!si_cmd(&getRev,1,r,2) || r[1]!=0x20u) return false;
    while(*(p+=1u+*p)) if(!si_cmd(p+1,*p,NULL,0)) return false;
    A->delay_ms(500);
    g.siOn=true; g.siMode=am;
    return true;
}
void si_power_down(void){ uint8_t c=0x11; si_cmd(&c,1,NULL,0); g.siOn=false; }
void si_mute(bool on)
{
    uint8_t c[6]={0x12,0,0x40,0x01,0,(uint8_t)(on?3u:0u)};   /* RX_HARD_MUTE both channels */
    si_cmd(c,6,NULL,0);
}
bool si_detect(void){ uint8_t s; g.siOk=siRead(&s,1); return g.siOk; }

/* ======================================================================
 * shared display primitives
 * ====================================================================== */
__attribute__((noinline))
char *br_putu(char *o, uint16_t v){ return A->append_u32(o,v); }
char *br_put_t(char *o, uint16_t off){ A->asset_read(off,o,TEXT_MAX); while(*o)o++; return o; }
void br_status(uint16_t title_off, uint8_t title_chars)
{
    char b[16];
    A->status_clear();
    br_put_t(b,title_off);
    A->print_inverse(b,2,0,true,true,(uint8_t)(2u+title_chars*4u));
    A->draw_battery();
}

/* ======================================================================
 * unified store: one rec_log record holding both memory banks and the
 * last page / frequency / mode, so the app resumes exactly where it was.
 * The queue stays here (rec_log keeps it until app_main returns); loading
 * the store at launch is the scan leaf's br_boot().
 * ====================================================================== */
static void *const br_qrec[1] = { &g.store };
static uint8_t      br_qcount;
app_log_queue_t     br_queue = { br_qrec, &br_qcount };

void br_store_save(void)
{
    br_qcount=1;                            /* the queue's one record is &g.store */
    A->rec_log(APP_LOG_FLUSH, 0, NULL);     /* append it to the log (count now 0) */
}

/* ======================================================================
 * key loop + leaf dispatch
 * ====================================================================== */
static void onKey(uint8_t key, uint8_t longPress)
{
    if(!longPress && key==APP_KEY_F){ g.fArm=!g.fArm; return; }
    bool armed=g.fArm; g.fArm=false;
    if(armed && key==APP_KEY_K10_BAND){ g.switchReq=true; return; }   /* F + BAND = page switch */

    /* scan, band and receiver swap run in the scan / life leaves, so the keys
     * leaf stays small enough to fit the overlay window beside the root. */
    if(key==APP_KEY_K10_AB || key==APP_KEY_K10_BAND ||
       ((armed||longPress) && (key==APP_KEY_1||key==APP_KEY_2))){
        A->leaf_load(LEAF_LIFE); br_life_key(key); return;            /* band, receiver, AM step */
    }
    if(key==APP_KEY_STAR){
        A->leaf_load(LEAF_SCAN); br_scan(armed||longPress); return;   /* STAR manual, F+STAR auto */
    }
    if(!armed && g.scanState && (key==APP_KEY_UP||key==APP_KEY_DOWN)){
        A->leaf_load(LEAF_SCAN); br_scan_dir(A->nav_dir(key)); return;
    }

    A->leaf_load(LEAF_KEYS);
    br_key(key, longPress?BR_LONG:(armed?BR_FKEY:BR_SHORT));
}
static void doSwitch(void)
{
    A->leaf_load(LEAF_LIFE); br_leave();
    g.page^=1u;
    A->leaf_load(LEAF_LIFE); br_enter();
    g.switchReq=false;
}

__attribute__((section(".text.entry"),used))
void app_main(const app_api_t *api)
{
    A=api; g.api=api;
    A->backlight_on();

    A->leaf_load(LEAF_SCAN); br_boot();                       /* the store, the page */

    A->fm_enter(g.store.fm_freq_playing, g.store.fm_band);   /* BK1080 + audio + VHF preamp */
    si_detect();
    A->leaf_load(LEAF_LIFE); br_enter();

    g.running=true;
    uint8_t  held=APP_KEY_INVALID;
    uint16_t heldMs=0;
    bool     firedLong=false;
    bool     dirty=true;
    bool     ignoreEntryKey=true;

    while(g.running){
        uint8_t key=A->get_key();
        bool rep=(key==APP_KEY_UP||key==APP_KEY_DOWN);

        if(ignoreEntryKey){
            if(key==APP_KEY_INVALID) ignoreEntryKey=false;
        } else if(key==APP_KEY_SAVER){
            held=APP_KEY_INVALID; heldMs=0; firedLong=false;
            A->delay_ms(10); A->backlight_update();
            continue;
        } else if(key==APP_KEY_WAKE||key==APP_KEY_PTT){
            held=APP_KEY_INVALID; heldMs=0; firedLong=false; dirty=true;
        } else if(key==APP_KEY_INVALID){
            if(held!=APP_KEY_INVALID && !firedLong &&
               held!=APP_KEY_UP && held!=APP_KEY_DOWN){
                onKey(held,0); dirty=true;
            }
            held=APP_KEY_INVALID; heldMs=0; firedLong=false;
        } else if(key!=held){
            A->backlight_on();
            held=key; heldMs=0; firedLong=false;
            if(rep){ onKey(key,0); dirty=true; }
        } else {
            heldMs=(uint16_t)(heldMs+50u);
            if(rep){
                if(heldMs>=300){ onKey(held,0); dirty=true; }
            } else if(!firedLong && heldMs>=400){
                firedLong=true; onKey(held,1); dirty=true;
            }
        }

        if(g.switchReq){ doSwitch(); dirty=true; }

        if(g.scanState){
            A->leaf_load(LEAF_SCAN);
            if(br_tick()) dirty=true;
        } else {
            A->leaf_load(LEAF_UI);
            if(br_rds()) dirty=true;
        }

        if(dirty){
            A->leaf_load(LEAF_UI);
            br_draw();
            A->blit_status();
            A->blit_full();
            dirty=false;
        }
        for(uint8_t i=0;i<5u;i++){
            A->delay_ms(10);
            A->backlight_update();
        }
    }

    A->leaf_load(LEAF_LIFE); br_leave();
    g.store.page=g.page;
    br_store_save();
    if(g.siOn) si_power_down();
    A->fm_exit();
}
