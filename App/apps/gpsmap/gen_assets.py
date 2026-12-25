#!/usr/bin/env python3
import os, sys
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from app_assets import Assets

a = Assets("GPSMAP")
a.text("T_TITLE", "GPS MAP")
a.text("T_NO_MAP", "NO MAP")
a.main()
