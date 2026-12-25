/* Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from F4WAT's si4732test and Armel F4HWN's UV-K10 paged
 * overlay framework. Licensed under the Apache License, Version 2.0 (Apache-2.0).
 *
 * HF: paged overlay bigapp. A continuous MW / SW receiver on the Si4732 alone,
 * AM + USB / LSB / CW (no FM, no broadcast features). The resident root holds
 * the bit-bang I2C driver, the receiver engine, the key loop and the shared
 * state; code leaves (LEAF_UI screen, LEAF_CTL controls) are
 * swapped into the overlay window. More leaves (memories, bands) are meant to
 * be added later without growing the resident root.
 */
#ifndef HF_APP_H
#define HF_APP_H

#include <stddef.h>
#include "../app_api.h"
#include "hf_assets.h"

/* leaf ids, in the order build.sh links them. LEAF_UI/CTL are CODE leaves;
 * the patch data leaves (PATCH_FIRST_LEAF_ID.. in patch_map.h) are raw bytes
 * the resident loader reads with leaf_load, never executed. */
#define LEAF_UI   0u                  /* screen + dec */
#define LEAF_CTL  1u                  /* BW / soft mute / AVC, direct kHz entry, S-meter, config (2.7). Seek (ex leaf 1) removed in 2.9 */
/* CW decoder DEACTIVATED (v2.1): leaf_cw.c kept in tree but unbuilt. Patch data
 * leaves start at PATCH_FIRST_LEAF_ID=2 (UI, CTL). To restore CW: build it as
 * leaf2 in build.sh (+ app.ld .leaf2), set PATCH_FIRST_LEAF_ID to 3 in
 * gen_assets.py, and re-add #define LEAF_CW 2u here plus the hf_cw() call. */

/* Overlay window base: where leaf_load drops a leaf. The resident patch loader
 * reads the patch data leaves here. Provided by app.ld (= LEAF_WIN_VMA). */
extern uint8_t __leaf_win[];

/* CW is USB-based: a BFO offset turns the carrier into an audible tone, with a
 * narrow audio bandwidth. CW_BFO is that tone in Hz (sign may need flipping on
 * air). ssb == 3 selects CW (ssb: 0=AM, 1=USB, 2=LSB, 3=CW). */
#define CW_BFO 700

/* SSB/CW fine tuning: the BFO covers +/- BFO_WIN Hz around the VFO before a
 * retune (2.11; was 1 kHz). 15000 + CW_BFO stays under the chip's 16383 Hz
 * BFO limit. A retune lands the BFO BFO_LAND Hz on the other side (2.12), so
 * tuning on in the same direction gets 25 kHz before the next retune and
 * turning back gets 5 kHz. */
#define BFO_WIN  15000
#define BFO_LAND 10000

/* full Si4732 AM coverage, continuous (kHz) */
#define AM_LO 150u
#define AM_HI 26100u

/* Help pages in the asset area (gen_assets.py): HELP_LINES lines of 32 B each. */
#define HELP_LINES 6u
#define HELP_PAGES ((uint8_t)(HELP_LEN/(HELP_LINES*32u)))

#define NSTEP 6u
#define STEP_KHZ() ((uint16_t)stepKHz[stepIdx])   /* AM step in kHz (applied as-is) */

/* ---- shared state, resident in the root (persists across leaf swaps) ---- */
extern const app_api_t *A;
extern uint8_t  ssb;                  /* 0 = AM, 1 = USB, 2 = LSB, 3 = CW */
extern uint16_t freq;                 /* tuned frequency in kHz */
extern uint8_t  stepIdx;              /* step index 0..5 -> stepKHz[] */
extern uint8_t  entry;                /* direct-entry mode: 0 off, 1 typing */
extern uint8_t  help;                 /* help screen (MENU): 0 off, else the page shown, 1..HELP_PAGES */
extern uint32_t ekhz;                 /* accumulated kHz value during entry */
extern uint8_t  err;                  /* 0 ok, 1 no ACK, 2 CTS timeout, 3 wrong part */
extern uint8_t  st;                   /* last Si4732 status byte */
extern const uint8_t stepKHz[6];
extern int16_t  bfo;                  /* SSB/CW fine-tune offset, Hz (folded into the displayed freq) */
extern const uint16_t stepHz[6];      /* SSB/CW tuning steps, Hz */
extern uint8_t  bwIdx;                /* bandwidth index within the current mode's set */
extern uint8_t  smIdx;                /* soft-mute level: 0 off, 1, 2 */
extern uint8_t  avc;                  /* SSB/CW AVC: 0 off, 1 on (A/B key) */
extern uint16_t amFreq;               /* last tuned frequency in kHz (UI leaf writes it on direct entry) */

/* ---- root services the leaf calls (resident) ---- */
bool      cmd(const uint8_t *c, unsigned n, uint8_t *r, unsigned rn);
void      prop(uint16_t p, uint16_t v);
void      clampf(int32_t f);
void      tune(void);                 /* AM/SSB tune + wait STC (UI leaf direct entry calls it) */
void      setbfo(void);               /* SSB/CW BFO = fine offset + CW tone */

/* ---- leaf entry points (root calls after leaf_load of the matching leaf) ---- */
void hf_draw(void);                   /* LEAF_UI:   full screen but the S-meter (help / entry / AM / USB / LSB / CW); blits only in help and entry */
void hf_dsp(uint8_t key);             /* LEAF_CTL:  cycle (BAND/SIDE3) or just apply (0) bandwidth + soft mute + AVC */
void hf_entry(uint8_t k);             /* LEAF_CTL:  one fresh keypress of direct kHz entry (no drawing) */
void hf_meter(void);                  /* LEAF_CTL:  S-meter (AM_RSQ_STATUS) on lines 3+5 + blit; no-op in entry and help */
void hf_cfg(uint8_t save);            /* LEAF_CTL:  0 = load the 7 config bytes into the state, 1 = save them if changed */
void hf_cw(void);                     /* LEAF_CW:   CW decoder (Goertzel + Morse, draws its own screen) */

#endif /* HF_APP_H */
