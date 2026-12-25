# GPS Info

GPS Info shows what the UV-K10 Pro GNSS receiver (ATGM336H) knows: the local
date and time, the position and altitude, then the satellites it sees, where
they are in the sky, how strong they are and which ones make the fix. It
helps to find a spot with enough open sky, to follow a cold start, and to
spot jamming (every signal falling at once).

The **GPS INFO** side-key action opens it (shortcut `gpsinfo`). When GPS Info
is not installed, the action shows `N/A`, as when the GPS is OFF or absent.

The data are the NMEA sentences of the receiver. The firmware normally keeps
only GGA and RMC; while GPS Info runs it adds GSA (the satellites of the fix)
and GSV (every satellite in view), and it restores the filter when the app
returns. The app reads the sentences through
`radio_ctl(APP_RADIO_GNSS_LINE)` (API level 5), and the GpsTZ and GpsDST
settings through `radio_ctl(APP_RADIO_GNSS_TZ)`; on a firmware without that
service the times are UTC.

A positive GGA quality or an active RMC confirms a position; GSA refines that
state to `2D FIX` or `3D FIX` and supplies the satellites used. This keeps fix
detection working if GSA is temporarily missing. A fix expires after three
seconds without a new GGA, GSA or RMC confirmation, independently of GSV
traffic. Losing the fix also clears the old used-satellite markers and the
position immediately.

## Screens

**Position** (the first page). The local date and time on top (RMC moved to
the GpsTZ offset, one hour more with GpsDST, the date following across
midnight), then `LAT`, `LON` and `ALT` from the last GGA with a fix
(`48.85390N`, `002.35946E`, `52 M`; `--` without a fix), then the time zone
(`UTC+01:00 DST`) and the satellites in the fix / in view (`12/17 SAT`).

The layout follows GeoNav: big digits with their unit, an inverse tag with a
bold value, a dotted rule, then label / value rows.

**Sky.** The dial is the sky seen from below, north up: the ring is the
horizon (ticks every 30 degrees, N/E/S/W inside), the dotted rings are 30
and 60 degrees of elevation and the centre dot is the zenith. Its vertical
radius is scaled as GeoNav's dial (22 for 27), which is round on the glass.
Each satellite is a 5 x 5 marker: a square for GPS or QZSS and a diamond for
BeiDou; filled when it is used in the fix, hollow when it is only in view. The
right column shows the
satellites in the fix in big digits over those in view (`12/17`), `HDOP`
with a fix or `WAIT` and the time spent searching without one, then each
system (fix / view) and UTC. The status line shows `3D FIX`, `2D FIX`, plain
`FIX` while the position is valid but its GSA dimension is unavailable,
`NO FIX`, or `NO DATA` when no valid sentence arrived for 3 s.

**Satellite.** `UP` / `DOWN` select a satellite: a frame marks it on the
dial and the column shows, as GeoNav, its PRN in big digits with its system,
`AZ` with the 16-point direction, then elevation, SNR (dB-Hz) and whether it
is in the fix.

**Systems.** `MENU` or `*` goes from the position to the dial, then to one
page per system in view (GPS, then BeiDou), then back to the position. One bar per satellite, filled
when it is in the fix, its SNR above it (up to 11 bars) and its PRN below,
with dotted lines every 10 dB-Hz. A bar on the base line is a satellite in
view but not tracked. The status line shows the system and its satellites
in the fix / in view. `UP` / `DOWN` select among that system's satellites,
whose PRN turns inverse.

`EXIT` drops the selection, then goes back to the position, then leaves the
app. `UP` / `DOWN` do nothing on the position page.

## Use

1. On an UV-K10 Pro, set **GPS** to ON in the menu.
2. Open GPSInfo from the Apps menu, or with a side key set to GPS INFO.
3. `MENU` or `*` for the sky and the system pages, `EXIT` to go back and
   leave.

Without a GNSS (GPS OFF, UV-K10 Basic, UV-K1, or a firmware without the
service), the app shows `NO GNSS`.

## Notes

- GPS + BeiDou with GSA and GSV is about 650 B/s, within the 960 B/s of the
  module's 9600 baud.
- Up to 24 satellites are kept. The parser accepts the CASIC talkers (GP,
  BD) and the NMEA 4.1 ones (GB, GN GSA with a system ID).
- GLONASS and Galileo talkers are intentionally omitted: the UV-K10 Pro's
  ATGM336H-5N31 hardware receives GPS/QZSS + BeiDou only.
- The search timer starts again when a fix is lost instead of continuing from
  the time GPS Info was opened.
- GPS Info is a paged app (API level 5): the root (`gpsinfo_app.c`) keeps
  the loop, the NMEA parser, the state and the drawing helpers; each page
  draws from its leaves, loaded into the overlay window on demand:
  `leaf0.c` the sky dial, `leaf1.c` the signal bars, `leaf2.c` the
  position, `leaf3.c` and `leaf4.c` the right column of the sky page
  (overview or selected satellite). The sky page loads the dial, then its
  column; their shared helpers are in `gpsinfo_sky.h`.
- The position comes from GGA, parsed by the app itself: the resident
  `gps_position` would read the same NMEA ring.
- The dial bitmap, the sine and elevation-radius tables, the marker shapes
  and the texts are assets (`gen_assets.py`); `test/model.py` runs the
  parser and the drawing of the root and its leaves in Python on sample
  NMEA.
