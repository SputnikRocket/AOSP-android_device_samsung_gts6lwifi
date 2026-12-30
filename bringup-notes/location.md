# Location (GNSS)

The GNSS receiver is part of the SM8150: its engine runs in the modem's
firmware, which even the Wi-Fi model has, and there is no chip, regulator or
switch of its own for the kernel to drive (stock's kernel has none either).
The modem's location service (QMI service 16, over QRTR) controls it.

This device's GNSS HAL ([`gnss`](../gnss)) is a client of that service, as
Qualcomm's stack on stock is (`libloc_api_v02`). It has none of Qualcomm's
code. Most messages are those in the copies of `location_service_v02.h` that
AOSP published for the Nexus 5X and Code Aurora with Android 9, older versions
of the same service. What came later is from stock's library itself (version
2.0x81), which has tables of every message's fields and their types; what the
fields are for is from what its code puts in them.

The service runs on the tablet and answers, but the tablet was indoors so far:
**nothing with satellites is tested**. What isn't known:

* whether a position wakes the tablet from suspend: mainline's link to the
  modem has no wakeup source as stock's has. While it's awake, the HAL holds
  it so until a position is handed on. Geofences and full batches only help a
  sleeping tablet if they do wake it;
* whether this model's antenna and receiver take a second band, such as L5.
  That's up to the modem's firmware, see below. The first satellite received
  on such a signal adds it to those that Android is told of;
* whether the modem reports where the satellites are. Android is only told
  that it does once it did;
* whether the low power mode and intervals under a second do anything. The
  modem would get a session without them if it refused them;
* whether it fills in the carrier's phase, and with which sign: it's taken to
  grow with the distance, like the pseudorange, so it should change at the
  rate of `PseudorangeRateMetersPerSecond`. Stock's open source HAL doesn't
  report it. Once it's seen, `CAPABILITY_ACCUMULATED_DELTA_RANGE` can be
  declared.

As stock does it:

* The engine is locked while location is off in Settings. While it's on, it's
  locked for the mobile network, unless the user allowed that to an app that
  stands for it. This model has none, but the modem's firmware is the same.
* A session runs while there are positions or raw measurements to report, at
  the shorter of the two intervals (100 ms or more), in standalone mode. If
  Android asks for low power, it's in the engine's mode for the background,
  for intervals of up to 8 minutes.
* It sends requests one at a time, each after the one before it is done, and
  sets everything up again after a restart of the modem.
* The receiver's gain (AGC) and how far apart it measures the systems' and
  bands' signals come with the raw measurements.
* The time and a rough position go to the engine when it asks, from the
  framework. So does a file with predicted orbits (XTRA) for a faster first
  fix, which the framework downloads from Qualcomm's servers. The addresses
  are in [`gnss/gps_debug.conf`](../gnss/gps_debug.conf): without them, there
  is no download, and a first fix takes longer. The modem's file system is
  read only here, so it may need the file again after each boot. The modem
  sometimes refuses a file with "invalid parameter" after the last part: the
  HAL then has the framework try the next server, twice at most. On 2026-12-29,
  it took most (about 48000 bytes) at the first try.
* Raw measurements can be asked for with full tracking, for which the receiver
  stays on between them.
* Satellites, or whole systems, can be blocklisted, and the engine then does
  without them. It can't do without GPS's.
* The signals' strength is the engine's figure plus 5 dB for what's lost
  between the antenna and it.

Beyond stock:

* Raw measurements have each satellite's position, velocity and clock with
  them, worked out from the polynomials that the engine makes for its own use
  (message 0x0087). Stock only gives those to Qualcomm's sensor fusion.
* Android learns which signals the tablet really receives.

The modem reports satellites and raw measurements every second, even in a
session with a longer interval. The HAL only passes on those that are due.

The modem also works by itself while the tablet sleeps, if Android asks:

* It watches geofences, and reports when the tablet enters or leaves one. It
  has no word for Android's "uncertain", and only says when it can't watch
  them at all. They survive a restart of the modem and location being off.
* It gathers a batch of positions, 20 at most as on stock, and hands them over
  when asked or when the batch is full.

Not there, and why:

* **Navigation messages**: Android wants the bits as the satellites send them,
  and the service doesn't pass those on. It only has what it read from them:
  stock's library, whose tables have all the messages it knows, has the orbits
  and clocks of the satellites as numbers. Putting messages together from
  those would be to make them up.
* **Assistance over the mobile network (SUPL)**: the messages are known, but
  the modem reaches the server over its own mobile data connection, which this
  model doesn't have. The predicted orbits do the job over Wi-Fi.
* **Turning on the second band**: stock's library has messages for it (0x00e0
  and 0x00e1), but this modem refuses them (QMI error 57).
* **The energy that the engine uses**: this modem doesn't support the message
  for it (0x00cc, QMI error 94).
* **Measurement corrections**: this modem doesn't take them. Its features
  (message 0x00a9) are those of the bits 0 to 2 and 4 to 8, and this is bit 11.
* **Correlation vectors**: the service has none.
* **Antenna information**: Android wants measurements of this model's antenna.
  Stock's file only has examples.
* **Sensors in the positioning**: off on stock, so whether it works isn't
  known, and only driving around with the tablet would tell.

To check:

* `adb logcat -s gnss-gts6lwifi` has "Location service at 0:<port>" once the
  modem is up, and a line for each request the modem refuses. A start of
  Android fills the log and pushes these lines out: `adb shell stop
  vendor.gnss-gts6lwifi` and `start` bring them back.
* With the sky in view, whether blocklisted satellites stay out of the fix, and
  whether full tracking (field 0x1a of 0x0022) keeps the carrier's phase
  continuous. The modem accepts the blocklist (0x00b6). Its own list of
  supported messages and fields has neither, but isn't reliable: it also has
  0x0035, which the modem refuses.
* `adb shell dumpsys location` has the HAL's capabilities, and what the engine
  last reported; the first fix needs the open sky, and may take minutes
  without the orbits.
* `adb shell dumpsys location` has the signal types and the capabilities
  (`SATELLITE_PVT` once an app for raw measurements ran with the sky in view).
* `adb logcat -s gnss-gts6lwifi` has "The modem batches up to <n> positions":
  with 0, the framework does without batching.
* `atest VtsHalGnssTargetTest`, with the sky in view. Without satellites, the
  18 tests that need a position or measurements fail or wait forever.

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

- 2026-12-26 `aad7b9b` **gnss: Correct the GLONASS channels**
  They were one too high, and so were the carrier frequencies: the published
  header has the wrong offset.

- 2026-12-26 `c0ea7e6` **gnss: Report the signals' strength at the antenna**
  With the 5 dB that stock adds for the losses on the way from it.

- 2026-12-26 `703d7ec` **gnss: Add full tracking**
  Raw measurements with the receiver on all the time, for those who ask.

- 2026-12-26 `82b7825` **gnss: Tell the signals of a satellite apart**
  Satellites, those in use and raw measurements for each signal, such as L1 and
  L5, if the receiver takes more than one.

- 2026-12-26 `44322f3` **gnss: Add the satellite blocklist**
  The engine does without the satellites that Android blocklists.

- 2026-12-26 `de49b8f` **gnss: Stop the engine before what it reports to**
  The HAL's parts went in the wrong order if it was ever destroyed, which only
  tests do.

- 2026-12-27 `1349f60` **gnss: Try the next server's orbit data if the modem refuses one's**
  The modem refuses some of the files, which left the engine without orbits.

- 2026-12-28 `109987e` **gnss: Delete Galileo's assistance data too**
  All of it is now deleted if Android asks, not only the other systems'.

- 2026-12-28 `58951a0` **gnss: Turn on the second band**
  The modem may have it off. Android is told of each signal that is received.

- 2026-12-28 `3a3d7ff` **gnss: Report the energy that the engine uses**
  For Android's battery statistics, once the modem has reported any.

- 2026-12-28 `d718106` **gnss: Add the low power mode and shorter intervals**
  The engine's mode for the background if no app needs the best accuracy, and
  up to ten reports per second.

- 2026-12-28 `4ae8fb5` **gnss: Refuse positions to the mobile network**
  The engine is only open to Android, unless the user allowed more.

- 2026-12-28 `b4fc832` **gnss: Report the receiver's gain and the signals' biases**
  With the raw measurements: the gain drops if there's jamming, and the biases
  help to use several systems and bands together.

- 2026-12-28 `ff3b0ad` **gnss: Report where the satellites are**
  Their positions, velocities and clocks with the raw measurements, from the
  engine's own polynomials.

- 2026-12-28 `c311e44` **gnss: Get the predicted orbits of all systems**
  From stock's servers, whose file has Galileo and QZSS too. The next server
  is also tried if a file is too large.

- 2026-12-30 `fdf3e97` **gnss: Don't ask for the energy that the engine uses**
  The modem doesn't support it.

- 2026-12-30 `2c13615` **gnss: Don't try to turn on the second band**
  The modem refuses the messages. Android is still told of the signals
  received.

- 2026-12-30 `1902fd3` **gnss: Report satellites as often as asked for**
  The modem reports satellites and measurements every second, even if Android
  asked for longer intervals.

- 2026-12-30 `e1d6e4a` **gnss: Only use stock's servers for the predicted orbits**
  The modem takes stock's file. The older one, without Galileo and QZSS, was
  often used instead.
