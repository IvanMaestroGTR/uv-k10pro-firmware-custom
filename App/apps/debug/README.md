# Debug 0.1

Debug shows how deep the last overlay apps took the stack, and the RAM layout
those figures depend on. The measures come from the firmware's stack probe,
built with `ENABLE_STACK_PROBE` (debug builds; the Fusion preset sets it). The
app reads them through `sys_debug` (API level 5).

## How the probe measures

The static RAM ends with the APRS RX buffers (`.aprs_shared`), right below the
stack, which grows down from the top of RAM:

| Area | From .. to | Stack |
| --- | --- | --- |
| Static RAM | RAM start .. `__aprs_shared_start` | never |
| APRS RX buffers | `__aprs_shared_start` .. `_ebss` | only while APRS RX is off |
| Free | `_ebss` .. `_estack` | always |

Right before `app_main`, the loader fills the RAM below the stack with a
pattern, from `__aprs_shared_start` up (the loader stopped APRS RX for the
app). When the app returns, the lowest word changed is the deepest the stack
wrote: the app, the services it called and the interrupts that came in between.
An app that ran APRS RX (APRS RX) rebuilt those buffers: its limit is `_ebss`.

Two limits of the method:

- `DEPTH` is a lower bound. Stack reserved but never written, such as a buffer
  only partly filled, still looks free, so an overflow can go unseen. A static
  audit of the code gives the upper bound.
- When APRS RX ran, the whole run is judged against `_ebss`. An app that went
  deep before it started RX, while the buffers were still free, can show
  `REACHED` without any overflow.

The probe costs about 96 bytes of RAM and 0.2 ms per launch, with interrupts
off while it paints. It repaints the boot watermark too: in a probe build, the
`sys_stack_free_min` service counts from the last launch, not from power-on.

## Pages

**LAST** (`LAST 1/8` in the status line): one of the last 8 launches, the
newest first. Debug itself is measured when it returns, so it shows the app
run before it.

| Row | Meaning |
| --- | --- |
| Name | The app now in that slot (`SLOT n` if it is empty). After installing another app there, `0` clears the old records |
| `SLOT n RX ON/OFF` | Its slot; whether APRS RX ran, which sets the limit |
| `DEPTH` | Stack the app took below the launcher's frame |
| `LAUNCH` | Stack already in use when `app_main` was called |
| `TOTAL` | `LAUNCH` + `DEPTH` |
| `BUDGET` | Stack the app had: top of RAM down to its limit |
| `MARGIN` | `BUDGET` − `TOTAL`; `REACHED` when the stack hit its limit (it may have gone past it, into RAM the probe cannot see) |

**WORST**: the smallest margin since power-on (or since `0`), APRS RX off
then on: the app, its `TOTAL` and its `MARGIN`.

**RAM**: the layout of this firmware and the live stack figures.

| Row | Meaning |
| --- | --- |
| `STATIC` | `.data` and `.bss`, up to the APRS RX buffers |
| `APRS BUF` | The APRS RX buffers |
| `STACK RX` | Stack while APRS RX runs (down to `_ebss`) |
| `STACK` | Stack while it does not (down to `__aprs_shared_start`) |
| `FREE NOW` | Stack left to Debug now, down to `__aprs_shared_start` (Debug leaves APRS RX off) |
| `PROBE` | `ON` and the launches measured, or `OFF` |

## Keys

| Key | Action |
| --- | --- |
| MENU | Next page |
| 1, 2, 3 | LAST, WORST, RAM |
| UP / DOWN | LAST: a newer / an older launch |
| 0 | Clear the probe: records and worst cases |
| EXIT | Exit |

## A measure

1. `0` in Debug to clear the probe.
2. Run the app in the conditions to measure (UV-Studio and K5Viewer connected,
   every screen of the app, a few minutes).
3. Back in Debug: LAST for that run, WORST for the session.

`DEPTH` depends on the app and the firmware's services, `BUDGET` on the RAM
layout: the same app on two firmwares gives about the same `DEPTH`, and a
`MARGIN` that differs by what their static RAM differs.
