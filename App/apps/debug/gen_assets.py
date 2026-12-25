#!/usr/bin/env python3
"""Debug UI texts."""
import os, sys
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from app_assets import Assets

a = Assets("DEBUG")
# Status-line titles, one per page.
a.table("T_TITLE", ["LAST", "WORST", "RAM"])
# Row capsules (tiny font, 12 characters at most before the values).
a.table("T_KEY", ["DEPTH", "LAUNCH", "TOTAL", "BUDGET", "MARGIN",
                  "RX OFF", "RX ON",
                  "STATIC", "APRS BUF", "STACK RX", "STACK",
                  "FREE NOW", "PROBE"])
a.text("T_NONE", "NO LAUNCH YET")
a.text("T_PROBE_OFF", "NO STACK PROBE")
a.text("T_NO_DEBUG", "NO DEBUG INFO")
a.text("T_REACHED", "REACHED")
a.text("T_SLOT", "SLOT ")
a.text("T_RX_ON", "   RX ON")
a.text("T_RX_OFF", "   RX OFF")
a.text("T_DASH", "--")
a.text("T_OFF", "OFF")
a.text("T_ON", "ON ")
a.main()
