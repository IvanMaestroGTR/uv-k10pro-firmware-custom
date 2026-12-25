/* Copyright 2026 Armel F4HWN
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef APP_SCAN_WORKSPACE_H
#define APP_SCAN_WORKSPACE_H

#include <stdint.h>

#ifdef ENABLE_FEAT_F4HWN_SCAN_PROGRESS
#include "misc.h"

#define SCAN_PROGRESS_MR_CHANNEL_BYTES ((MR_CHANNELS_MAX + 7u) / 8u)
#endif

#if defined(ENABLE_FEAT_F4HWN_FULL_WATCH) && defined(ENABLE_FEAT_F4HWN_SCAN_PROGRESS)
#include "radio.h"

typedef struct {
    uint8_t memory_map[SCAN_PROGRESS_MR_CHANNEL_BYTES];
    uint8_t memory_exclude_ordinal_map[SCAN_PROGRESS_MR_CHANNEL_BYTES];
} ScanProgressWorkspace_t;

// Full Watch is reset before a channel scan starts. Conversely, Scan Progress
// maps are rebuilt when a memory-scan session starts and are disposable once
// the scan stops, so these two payloads never need to coexist.
typedef union {
    VFO_Info_t              full_watch_priority_vfo[2];
    ScanProgressWorkspace_t scan_progress;
} ScanWatchWorkspace_t;

extern ScanWatchWorkspace_t gScanWatchWorkspace;

_Static_assert(sizeof(VFO_Info_t[2]) <= sizeof(ScanProgressWorkspace_t),
               "Scan Progress workspace must contain the Full Watch VFOs");
_Static_assert(sizeof(ScanWatchWorkspace_t) == sizeof(ScanProgressWorkspace_t),
               "Full Watch must not enlarge the shared workspace");
#endif

#endif
