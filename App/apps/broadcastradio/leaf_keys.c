/* Copyright 2026 Armel F4HWN
 * https://github.com/armel
 * Copyright 2026 Johan Denoyer (F4WAT) - https://github.com/jdenoy
 * Derived in part from Armel F4HWN's Broadcast FM app.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. (Apache-2.0)
 *
 * Broadcast Radio keys leaf: one key event for the active page. The root has
 * already resolved F-arm / long-press into a kind, and intercepts F + BAND
 * (page switch) before calling here. On the AM page without a Si4732, only
 * EXIT / F+0 (quit) are accepted. All the work is the shared engine.
 */

#include "broadcastradio_engine.h"

void br_key(uint8_t key, uint8_t kind)
{
    if(g.ctx.is_am && !g.siOk){                      /* AM unavailable: quit only */
        if(key==APP_KEY_EXIT || (kind==BR_FKEY && key==APP_KEY_0)) g.running=false;
        return;
    }
    if(kind==BR_FKEY || kind==BR_LONG){ func(key); return; }
    if(key<=APP_KEY_9){ digit(key); return; }
    switch(key){                                     /* STAR, BAND, A/B and scan-direction
                                                        UP/DOWN are routed by the root
                                                        to the scan / life leaves */
        case APP_KEY_UP:
        case APP_KEY_DOWN:     upDown(A->nav_dir(key)); break;
        case APP_KEY_MENU:     menu(); break;
        case APP_KEY_K10_VM:   toggleMr(); break;
        case APP_KEY_EXIT:
            if(g.inIdx) g.inIdx--;
            else if(g.askSave||g.askDelete) g.askSave=g.askDelete=false;
            else g.running=false;
            break;
        default: break;
    }
}
