# Location (GNSS)

The GNSS receiver is part of the SM8150: its engine runs in the modem's
firmware, which even the Wi-Fi model has, and there is no chip, regulator or
switch of its own for the kernel to drive (stock's kernel has none either).
The modem's location service (QMI service 16, over QRTR) controls it.

This device's GNSS HAL ([`gnss`](../gnss)) is a client of that service, as
Qualcomm's stack on stock is (`libloc_api_v02`). It has none of Qualcomm's
code: the messages are those in the copy of `location_service_v02.h` that AOSP
published for the Nexus 5X, an older version of the same service.

**Untested on the tablet** so far. What isn't known until it has run there:

* whether this modem starts the location service with mainline's boot: stock's
  modem is up before its framework too, but nothing here has asked it yet;
* whether it keeps to the older version of the messages. New fields have types
  of their own, so it should;
* whether a position wakes the tablet from suspend: mainline's link to the
  modem has no wakeup source as stock's has. While it's awake, the HAL holds
  it so until a position is handed on.

As stock does it:

* The engine is locked while location is off in Settings.
* A session runs while there are positions or raw measurements to report, at
  the shorter of the two intervals (1 s or more), in standalone mode.
* It sends requests one at a time, each after the one before it is done, and
  sets everything up again after a restart of the modem.
* The time and a rough position go to the engine when it asks, from the
  framework. So does a file with predicted orbits (XTRA) for a faster first
  fix, which the framework downloads from Qualcomm's servers. The addresses
  are in [`gnss/gps_debug.conf`](../gnss/gps_debug.conf): without them, there
  is no download, and a first fix takes longer. The modem's file system is
  read only here, so it may need the file again after each boot.

Not there: geofences and batching in the modem, navigation messages, carrier
phases (stock reports none with these messages either), full tracking on
request (`GnssData.isFullTracking` is always false, which one VTS test
minds), signals other than L1's, a satellite blocklist, and assistance over
the mobile network, which this model doesn't have.

To check:

* `adb logcat -s gnss-gts6lwifi` has "Location service at 0:<port>" once the
  modem is up, and a line for each request the modem refuses.
* `adb shell dumpsys location` has the HAL's capabilities, and what the engine
  last reported; the first fix needs the open sky, and may take minutes
  without the orbits.
* `atest VtsHalGnssTargetTest`, with the sky in view.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-12-26 `782d64f` **gnss: Add a client of the modem's location service**
  The GNSS engine runs in the modem's firmware, and the modem's location
  service (QMI service 16, over QRTR) controls it. The client sends it
  requests one at a time, as stock does, and sets the engine up again after
  the modem restarts.

- 2026-12-26 `36424ee` **gnss: Add a GNSS HAL**
  An AIDL HAL (android.hardware.gnss V7) over that client: positions,
  satellites, NMEA, raw measurements, and the time, a rough position and
  predicted orbits for the engine.

- 2026-12-26 `2db3e94` **gnss: Download predicted orbits**
  The framework downloads them from Qualcomm's servers, as on stock, for a
  faster first fix.
