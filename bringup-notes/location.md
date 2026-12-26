# Location (GNSS)

The GNSS receiver is part of the SM8150: its engine runs in the modem's
firmware, which even the Wi-Fi model has, and there is no chip, regulator or
switch of its own for the kernel to drive (stock's kernel has none either).
The modem's location service (QMI service 16, over QRTR) controls it.

This device's GNSS HAL ([`gnss`](../gnss)) is a client of that service, as
Qualcomm's stack on stock is (`libloc_api_v02`). It has none of Qualcomm's
code: the messages are those in the copies of `location_service_v02.h` that AOSP
published for the Nexus 5X and Code Aurora with Android 9, older versions of
the same service.

**Untested on the tablet** so far. What isn't known until it has run there:

* whether this modem starts the location service with mainline's boot: stock's
  modem is up before its framework too, but nothing here has asked it yet;
* whether it keeps to those older versions of the messages. New fields have types
  of their own, so it should;
* whether a position wakes the tablet from suspend: mainline's link to the
  modem has no wakeup source as stock's has. While it's awake, the HAL holds
  it so until a position is handed on. Geofences and full batches only help a
  sleeping tablet if they do wake it;
* whether it fills in the carrier's phase, and with which sign: it's taken to
  grow with the distance, like the pseudorange, so it should change at the
  rate of `PseudorangeRateMetersPerSecond`. Stock's open source HAL doesn't
  report it. Once it's seen, `CAPABILITY_ACCUMULATED_DELTA_RANGE` can be
  declared.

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

The modem also works by itself while the tablet sleeps, if Android asks:

* It watches geofences, and reports when the tablet enters or leaves one. It
  has no word for Android's "uncertain", and only says when it can't watch
  them at all. They survive a restart of the modem and location being off.
* It gathers a batch of positions, 20 at most as on stock, and hands them over
  when asked or when the batch is full.

Not there, and why:

* **Navigation messages, signals other than L1's, and full tracking on
  request**: the published versions of the service (the later one is Android
  9's, 2.0x4A) have no message for them, and nor do they say how a later one
  would ask. It would take what stock's `libloc_api_v02` sends, captured on
  the tablet or read from the library. Whether this model's antenna and
  receiver take L5 at all isn't known either. `GnssData.isFullTracking` is
  always false, which one VTS test minds.
* **A satellite blocklist**: likewise. The published messages can only clear
  the engine's own list. Hiding a satellite from the reports would be no
  replacement, as positions would still be made with it.
* **Assistance over the mobile network (SUPL)**: the messages are known, but
  the modem reaches the server over its own mobile data connection, which this
  model doesn't have. The predicted orbits do the job over Wi-Fi.

To check:

* `adb logcat -s gnss-gts6lwifi` has "Location service at 0:<port>" once the
  modem is up, and a line for each request the modem refuses.
* `adb shell dumpsys location` has the HAL's capabilities, and what the engine
  last reported; the first fix needs the open sky, and may take minutes
  without the orbits.
* `adb logcat -s gnss-gts6lwifi` has "The modem batches up to <n> positions":
  with 0, the framework does without batching.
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

- 2026-12-26 `2674100` **gnss: Report the carrier's phase**
  From the modem's raw measurements, where it tracks the carrier, as Android's
  accumulated delta range.

- 2026-12-26 `38fb630` **gnss: Add geofences and batching in the modem**
  The modem watches geofences and gathers positions by itself while the tablet
  sleeps.
