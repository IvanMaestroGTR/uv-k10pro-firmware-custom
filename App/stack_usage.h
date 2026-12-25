/* Copyright 2026 Armel F4HWN
 * Licensed under the Apache License, Version 2.0.
 */

#ifndef STACK_USAGE_H
#define STACK_USAGE_H

#include <stdbool.h>
#include <stdint.h>

void STACK_WatermarkInit(void);
uint32_t STACK_FreeNow(void);
uint32_t STACK_FreeMinimum(void);

#ifdef ENABLE_STACK_PROBE
#include "apps/app_api.h"

/* The stack depth of the last overlay apps (sys_debug, the Debug app). */
extern app_probe_t gStackProbe;

/* Right before app_main: fill the RAM below the stack with the pattern, from
 * the end of the static RAM (the APRS RX buffers included: the loader stopped
 * RX for the app). */
void STACK_ProbeArm(void);

/* Right after app_main returns: find the deepest the stack went below entry_sp
 * (MSP when app_main was called) and record it for slot. rx_used: APRS RX ran
 * during the app, so its buffers are not the stack's and the limit is _ebss. */
void STACK_ProbeRecord(uint8_t slot, uintptr_t entry_sp, bool rx_used);
#endif

#endif
