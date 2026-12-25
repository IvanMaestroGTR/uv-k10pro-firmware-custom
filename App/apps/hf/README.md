# HF (hf)

Overlay app for the UV-K10 Pro: a continuous **AM / USB / LSB / CW receiver on the Si4732**, 150 - 26100 kHz.

- **AM**: whole-kHz tuning, the Si4732 AM receiver as shipped.
- **USB / LSB**: Si4732 SSB mode, using the Silicon Labs SSB patch loaded into the chip at startup (see [SSB patch](#ssb-patch)). Fine tuning down to 10 Hz.
- **CW**: SSB mode with a 700 Hz BFO offset and narrow filters, so a zero-beat CW signal is heard as a 700 Hz tone. Aural copy only (see [CW decoder](#cw-decoder-deactivated)).

AM and SSB use the Si4732 AM antenna input (AMI). The app forces the BK4829 VHF LNA off (REG_33 bit 0x04) so the BK front end does not inject into that path, and mutes the BK4829 AF output while the Si4732 plays. REG_33 and the BK4829 AF register are restored on exit. The screen saver is disabled while the app runs.

## Screen

```
HF [USB] 40m HAM            battery
     7.074 00  MHz          frequency, the stepped digit underlined
S ||||||||||||.........     S-meter
     5   7   9   +20
 22 dBuV   SNR  9 dB        signal level and signal-to-noise ratio
[BW 2.2k] [SM1] [AVC1]  STEP 1k
```

- **Status bar**: the mode (inverted), then the name of the band you are in when there is one: amateur bands (IARU Region 1) as `40m HAM`, broadcast bands as `41m BC`, `MW BC`, `LW BC`. Outside a listed band it stays empty.
- **Frequency**: in MHz, in the big digits of the radio's main screen. In USB/LSB/CW the two small digits after the kHz are the hundreds and tens of Hz; AM shows whole kHz. The digit that `UP`/`DOWN` changes is underlined (for the 5 / 25 / 50 / 500 steps, the digit they act on).
- **S-meter**: the Si4732 RSSI, read every 300 ms. S9 = 34 dBuV (50 uV), 6 dB per S unit below, then the bar continues past +20 dB. The line below gives the level in dBuV and the SNR in dB. On the K10 the Si4732 sees the signal after the radio's own RF gain, so 49 dB is subtracted (`HF_RSSI_OFS` in `leaf_ctl.c`) to show the level at the antenna. That offset was measured with a tinySA: -73 dBm injected at the antenna reads 83 dBuV at the chip, flat from 3.5 to 14.2 MHz. The chip reading saturates at 99 dBuV, so the meter tops out near S9+16. The SNR is capped around 25 dB by the chip.
- **Bottom line**: bandwidth, soft mute and (USB/LSB/CW) AVC. A setting is shown inverted when it is active, plain when it is off. The current step is on the right.

## Keys

| Key | Action |
|-----|--------|
| `0` | cycle the mode: AM -> USB -> LSB -> CW -> AM |
| `MENU` | help: numbered pages listing every key (`MENU`/`UP` next page, `DOWN` previous, `EXIT` closes; `MENU` on the last page closes too) |
| `UP` / `DOWN` | tune by the step (hold to repeat) |
| `F` | cycle the step |
| `BAND` | cycle the receive bandwidth |
| blue `SIDE3` | cycle the soft mute: off / 10 dB / 20 dB |
| `A/B` | SSB/CW AVC on / off |
| `*` | direct frequency entry in kHz (type, then `*` to validate, `EXIT` to cancel) |
| `EXIT` / `PTT` | quit (cancels a direct entry first) |

## Step

`F` cycles six step positions. The meaning depends on the mode:

| Position | AM | USB / LSB / CW |
|---------:|----|----------------|
| 1 | 1 kHz | 10 Hz |
| 2 | 5 kHz | 50 Hz |
| 3 | 10 kHz | 100 Hz |
| 4 | 25 kHz | 500 Hz |
| 5 | 50 kHz | 1 kHz |
| 6 | 100 kHz | 5 kHz |

In USB/LSB/CW the fine part of the frequency is the Si4732 BFO; the tuner itself stays on a 1 kHz grid. The BFO covers up to 15 kHz either side of the tuner before whole kHz are carried into it and the chip retunes. The retune places the BFO about 10 kHz on the other side, so after it you can keep tuning about 25 kHz in the same direction, or turn back about 5 kHz, before the next one. The retune itself is muted: you hear a very short gap, then, with AVC on, a brief swell (see [AVC](#avc-ab)).

## Bandwidth, soft mute, AVC

The bottom line of the screen shows `BW x.xk`, `SMn` and, in USB/LSB/CW, `AVCn`. These three settings shape what you hear; none of them changes the frequency. The receiver's RF gain control (AGC) is separate and always active.

### Bandwidth (`BAND`)

The width of the receive filter: how much spectrum around the tuned frequency reaches the speaker.

| Mode | Choices |
|------|---------|
| AM | 1.0 / 2.0 / 3.0 / 4.0 kHz |
| USB / LSB | 1.2 / 2.2 / 3.0 kHz |
| CW | 0.5 / 1.0 kHz |

- **Wider** sounds more natural and easier to understand, but lets in more noise and more of the stations next door.
- **Narrower** cuts noise and adjacent stations, but the audio gets duller and muffled.

What to use: in AM, 3 to 4 kHz for a strong broadcast station, 1 to 2 kHz when a neighbour splatters over it. In USB/LSB, 2.2 or 3.0 kHz for normal voice, 1.2 kHz on a crowded band. In CW, 0.5 kHz to isolate one signal among several, 1.0 kHz to find signals while tuning. 0.5 kHz is the narrowest filter the Si4732 offers.

### Soft mute (blue `SIDE3`)

Automatically turns the audio down when the signal becomes weak and noisy, so you hear less hiss.

- `SM0`: off, the audio is never turned down.
- `SM1`: up to 10 dB down, when the signal-to-noise ratio drops below about 4 dB.
- `SM2`: up to 20 dB down, when it drops below about 8 dB (acts sooner and harder).

What to use: SM1 or SM2 for relaxed listening or tuning across the band, where it quiets the hiss between stations. SM0 when you are trying to copy a weak station: soft mute cannot tell a weak signal from noise, so it turns down the station you want along with the hiss.

### AVC (`A/B`)

Automatic volume control: keeps the audio at a similar level whether the station is strong or weak, and smooths out fading.

- `AVC1` (on, the default): weak and fading stations come out louder and steadier. Drawback: each retune makes the volume swell loud for a moment, then settle (the AVC overreacts to the short retune gap). Since 2.11 a retune only happens every 15 to 25 kHz of tuning (see [Step](#step)), so you rarely hear it.
- `AVC0` (off): no swell at all, but weak stations come out much quieter: the Si4732 audio is a low-level analog output, and without AVC nothing makes up for a weak signal.

What to use: leave it on. Switch it off only if the swell bothers you while sweeping a whole band.

In USB/LSB/CW, switching AVC causes one short retune, because the chip only applies its SSB settings at a tune. In AM the key only stores the preference for USB/LSB/CW: AM has its own AVC, which is always on.

## SSB patch

USB, LSB and CW need the Silicon Labs SSB patch, which is loaded into the Si4732 RAM each time the app enters a sideband mode from AM (an `SSB INIT / LOADING PATCH` screen shows during the load, which takes a moment).

The patch is Silicon Labs proprietary firmware, redistributed by the community through [pu2clr/SI4735](https://github.com/pu2clr/SI4735), and it is **not** covered by the MIT license of the pu2clr library. It is never stored in this repository: `fetch_patch.py` downloads it at build time from a pinned upstream commit and checks its SHA-256, and the generated files are git-ignored. It is included in this app for **non-commercial use only**.

## CW decoder (deactivated)

An on-screen Morse decoder (`leaf_cw.c`: Goertzel tone detector at 700 Hz, adaptive envelope, dit/dah timing) was built and tested on air, then deactivated in 2.1: the CW signals heard on this receiver sit too deep in the noise to be decoded reliably. The Si4732 offers no audio filter below 500 Hz and the receive audio is analog (Si4732 to the audio amplifier), so the MCU cannot filter what it decodes or what you hear.

`leaf_cw.c` stays in the tree but is not built. Restoring it is documented in `build.sh` and `hf_app.h`; note that the patch data leaves follow the code leaves, so `PATCH_FIRST_LEAF_ID` in `gen_assets.py` must go to 3 when CW comes back as leaf 2.

## Persistence

The mode, the last frequency, the step position, the bandwidth, the soft mute level and the AVC setting are saved through the config proxy (7 bytes) and restored on the next launch.

## Build

From the repository root, inside the `uvk1-uvk5v3` toolchain image:

```sh
./compile-app.sh hf
```

Output `HF.app` in `build/Apps/`. It is a **paged** app: a resident root (I2C driver, tuning, patch loader, key loop) plus two code leaves swapped into a shared overlay window:

- `leaf_ui.c` (id 0): the screen, drawn on each key press;
- `leaf_ctl.c` (id 1): bandwidth / soft mute / AVC, direct entry, the S-meter and the config. It is the leaf that stays loaded while the receiver idles, so the 300 ms S-meter refresh reloads nothing.

The band table (25 entries, 300 B) and the help text (2 pages of 6 lines, 384 B) sit at the start of the asset area. The SSB patch follows them, then continues in four raw data leaves (ids 2 to 5) that the root streams through the same window.

Current footprint (2.13): HF.app 9711 B plus 3839 B of assets. Root 2684 / 2896 B, UI leaf 1185 / 1200 B (window `LEAF_WIN_SIZE` 0x4B0, tight), CTL leaf 1047 / 1200 B.

---

Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
Derived in part from F4WAT's si4732test and Armel F4HWN's UV-K10 overlay framework. Licensed under the Apache License, Version 2.0. The Si4732 SSB patch is not part of this license (see [SSB patch](#ssb-patch)).
