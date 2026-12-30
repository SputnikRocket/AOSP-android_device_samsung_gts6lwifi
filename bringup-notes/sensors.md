# Sensors

hexagonrpcd serves the SLPI its registry and files from the persist partition,
and a sensors sub-HAL talks to Qualcomm's sensor core over QMI: accelerometer,
gyroscope, magnetometer and light, restarting with the SLPI, with batching,
flushes, direct channels, and lift to wake. A
second sub-HAL has the two grip sensors, from the kernel's IIO driver.

On 2026-12-27, with kernel build 161, all of the sensors were there and both
grip chips had values. VTS (VtsAidlHalSensorsTargetTest) passed 11 of 14
tests. The commits of that day fix the other three, NoStaleEvents,
DirectChannelAshmem and DirectChannelGralloc. On 2026-12-29, with kernel build
181, 13 passed; DirectChannelAshmem failed for the Dynamic Sensor Manager's
handle, since fixed. **To be tested**: run it again.

Only wake-up sensors (significant motion, tilt, lift to wake, and the vendor
gestures) wake the tablet. The others' events wait in the sensor core while it
sleeps, which the kernel's `qcom_smp2p_sleepstate` driver tells the SLPI.
**To be tested**: with a step counter app running and the tablet unplugged,
steps don't wake it, and are all counted once it wakes. "dumpsys
sensorservice" says of each stream whether it wakes the tablet. Up to build
181 every sensor's events did, as the HAL failed to see the driver: if events
go missing after a sleep, suspect this first.

Lift to wake goes by Samsung's `auto_rotation`, as does the screen's rotation:
the tablet is lifted when it is held up after it lay flat. The sensor core
sent nothing for Samsung's own gesture, `pickup`, in the tests of build 181,
though the request is stock's; it is left as a vendor sensor. A tablet that
already stands doesn't turn on when it is picked up. **To be tested**.

Android rotates the screen by Samsung's `auto_rotation` algorithm on the SLPI,
as on stock, rather than by the accelerometer. On the tablet, Android uses it
and gets its first event. **To be tested**: turn the tablet to each of its
four sides, with auto-rotate on, and see that the screen follows. "dumpsys
window" names the sensor (`mSensorType`), and the log has "auto_rotation:
streaming" and its first event. The request and the events are as in stock's
`sensors.ssc.so` and `libsnsapi.so`. That the values are Android's, in the
sensor core's frame, is inferred: if the screen turns to the wrong side,
correct `ToAndroidOrientation()` in `SensorsSubHal.cpp`. If it doesn't turn at
all, take the `auto_rotation` line out of `kStandard` there: Android then goes
back to the accelerometer.

Since 2026-12-28, all **to be tested**:
- `psmd` is Android's stationary and motion detectors. It refused every
  request on the tablet before (error 0802), as it has to be told which. The
  log has "psmd: first event 768" once an app has asked for one of them, and
  the tablet has lain still for a while. Nothing in Android asks by itself.
- `light_cct` has the light's colour temperature in its second value (3624 K
  in the log of 2026-12-27). It is also a sensor of its own,
  `org.gts6lwifi.sensor.color_temperature`, by which Android matches the
  screen's white to the light, once turned on in Settings, Display.
- The accelerometer has its uncalibrated variant.
- Headphones with a head tracker, and other Bluetooth or USB HID devices with
  sensors, add theirs while they are connected, by AOSP's dynamic sensors HAL.
  Sound that follows the head needs a spatializer in the audio HAL as well.

The S Pen's sensors are in [S Pen](s-pen.md).

What stock's grip library (sensors.grip.so) does, next to `sensors/grip`:
- Its sensors are com.samsung.sensor.grip (type 65560) and
  com.samsung.sensor.grip_wifi (type 65575), for Samsung's framework. Nothing
  in AOSP asks for them, so ours keep types of their own.
- Its events have, for each electrode, 0 for near and 5 for far, in data[0]
  and data[1]. Ours have 1 for near and 0 for far.
- data[2] is which hand holds the device, which stock's driver for this chip
  never reports.
- data[3] and data[4] are 300 while an electrode's state isn't to be trusted
  after a reset, and 1 otherwise. Stock's driver only enters that state once
  its noti_enable is written, which the library doesn't do, and its Wi-Fi
  counterpart has no such state.
- Its sensors wake the tablet. Ours don't, on purpose, for the battery.

See also: the kernel tree's bringup-notes/sensors.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-12-01 `1aeef35` **Sensors: Serve the SLPI's sensor core its files with hexagonrpcd**
  The sensors are on the SLPI's own buses, driven by Qualcomm's sensor core in
  its sensor protection domain, which reads its configuration from the
  application processor over FastRPC: stock's sscrpcd. Use hexagonrpcd (linux-
  msm/hexagonrpc, added to the local manifest) instead, attached to the sensor
  domain on the SLPI's channel, as its own init script does.

- 2026-12-01 `679c615` **Sensors: Run hexagonrpcd with its output in the kernel log**
  hexagonrpcd's own init script sends its output nowhere: use one of the
  device's, the same but for stdio_to_kmsg, to see the SLPI's sensor domain
  come up.

- 2026-12-02 `c0db6ac` **hexagonrpc: Build hexagonrpcd from its sources here**
  Upstream hexagonrpc's Android.bp files list sources it renamed or removed
  long ago, and Soong checks every module it parses: a checkout of it in
  external/ broke the build, and no commit of it since 435ed1c builds. Carry
  its library and daemon, at the commit the local manifest pinned (da7a374),
  with their license (GPL-3.0-or-later), and build them as its meson.build
  does.

- 2026-12-02 `efe2ec6` **Use the device's hexagonrpcd, and don't start it at boot**
  Build hexagonrpcd from hexagonrpc/ and drop the checkout of upstream from
  the local manifest: a tree synced with it has to remove external/hexagonrpc.

- 2026-12-06 `6974324` **sensors: Note why attaching to the sensor domain crashed it**
  The kernel mapped the SLPI's FastRPC buffers at addresses without the
  session's ID, which the SLPI's path to the SMMU keeps on SM8150. The kernel
  now maps them where the SLPI looks, to be tried before hexagonrpcd starts at
  boot.

- 2026-12-07 `96731d8` **hexagonrpc: Keep listening after a request the daemon can't serve**
  When hexagonrpcd attached to the sensor PD a second time, the PD's first
  request had handle -1, which the daemon has no interface for, and the
  listener exited at once. Answer such a request with its error and no output
  buffers, and wait for the next one, as Qualcomm's listener does.

- 2026-12-07 `960df00` **sensors: Serve the SLPI the registry's version, platform and revision**
  Samsung's sns_reg_config names files hexagonrpcd's tree didn't have, so the
  SLPI generated the registry again and couldn't write it: the registry's
  version file (sns_reg_version), which tells it the registry on persist is
  current; /sys/devices/soc0/hw_platform, which picks the configurations (MTP,
  as stock's registry is); and Samsung's /sys/class/sensors/ssc_core
  (ssc_hw_rev, ssc_mode), which the configurations filter by revision with.
  hexagonrpcd's tree now has all three.

- 2026-12-07 `87b620e` **sensors: Add a sensors HAL for the SLPI's sensor core**
  AOSP's sensors multi-HAL, with a sub-HAL (sensors/hal) that is a QMI client
  of Qualcomm's sensor core on the SLPI, over QRTR, as stock's HAL is: the
  sensor core's service (400), its Protocol Buffers requests and events, as
  libqmi and libssc document them from mainline devices.

- 2026-12-07 `838ba45` **sensors: Start hexagonrpcd at boot**
  Attached to the sensor domain by hand, with the kernel's FastRPC mapping
  fixed, hexagonrpcd served the SLPI its files with no fault or crash. The
  sensors HAL needs it: the sensor core sets up its sensors from the registry
  it reads through it.

- 2026-12-07 `6b3f0ac` **sensors: Serve the SLPI its platform, and don't hold up boot**
  The tablet had no accelerometer or gyroscope, and booted 10 s slower: the
  SLPI couldn't open /sys/devices/soc0/hw_platform, so it took the
  configurations for no platform, generated its registry again (about 1500
  refused writes to the read-only persist partition) and came up with the
  magnetometer and the light sensor only; hexagonrpcd's tree now has
  hw_platform in soc0/; hexagonrpcd logged every refused write: it now logs
  20, then no more; the HAL waited up to 15 s for the accelerometer, holding
  up boot: it now stops once the sensor core's list stays the same for 3 s,
  and at 10 s; the sensor core's strings carry their terminating NUL, which
  cut each name short: the decoder drops it.

- 2026-12-07 `ba526ee` **sensors: Install the SLPI's platform type under its name**
  prebuilt_etc installs a file under its module's name unless told otherwise:
  the build put the platform type hexagonrpcd serves the SLPI at
  soc0/gts6lwifi_hexagonrpcd_hw_platform, where the SLPI looks for
  soc0/hw_platform.

- 2026-12-07 `e741d8d` **sensors: Come back after the SLPI restarts**
  When the SLPI crashed, the sensors stayed dead until a reboot: hexagonrpcd
  exits when its FastRPC channel goes away with the SLPI, and was a oneshot
  service, so the restarted SLPI had no one to serve it its registry: let init
  restart it; the HAL asked for its streams again as soon as the sensor core's
  service was back, before the core had its sensors again, and they were
  refused: look the sensors up again instead, by data type, once a second
  until all are back or 30 s have passed, then stream again what was
  streaming.

- 2026-12-07 `7b7ad60` **sensors: Report motion in Android's frame**
  Automatic rotation was a quarter turn off: held in each of the four
  orientations, the accelerometer reported Android's y as its x and Android's
  -x as its y. The sensor core reports in stock's frame, for the panel's
  native portrait orientation, which stock's SurfaceFlinger turns by 270
  degrees. Here Android's natural orientation is the panel's landscape, the
  camera on top: its x is the core's -y and its y the core's x. Turn the
  motion sensors' vectors and biases a quarter turn about z, and the rotation
  vectors' quaternions with them.

- 2026-12-08 `6b79fb9` **sensors: Stream again what the sensor core refused after the SLPI restarted**
  The SLPI's sensor process crashed on resume, and each time the HAL logged
  "Sensor core back with 30 of 30 sensors", yet the accelerometer never sent
  another event, and auto-rotate stayed dead until a reboot. The window
  manager asked for the accelerometer 3 ms after the service came back, before
  the sensor core had its sensors: the HAL streamed at once and took the
  stream for active, the sensor core refused it, and once the sensors were
  back the stream wasn't asked for again. While the sensors are looked up
  again, leave streams to Rediscover(); when the sensor core refuses a
  stream's request, take the stream for inactive and look the sensors up again
  before asking again, three times in a row at most.

- 2026-12-08 `a287d90` **sensors: Ask again as many times after each restart of the sensor core**
  A stream's count of refused requests only went back to 0 with its next
  event: after a restart of the sensor core, the refusals from before it
  counted against the requests after it. Start the count again when the
  service comes back.

- 2026-12-15 `d90b5b1` **Comments give reasons, not the history that found them**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice, without the history of
  how it was found. Comments only.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.

- 2026-12-15 `1885969` **sensors: Decode events into kept buffers, and find their sensors directly**
  Each event from the sensor core allocated its sample anew (about six
  vectors: one per field, the fields' list and all the values), and was
  matched against every Android sensor twice, to find whether its stream is a
  calibration and which sensors it makes events for.

- 2026-12-16 `06bdfae` **sensors: Batching, real flushes, direct channels, and lift to wake**
  The sensor core batches, but the HAL asked it to send every sample at once
  and advertised no FIFO, so apps' report latencies did nothing and each
  sample woke the processor; flushes completed before the samples still in
  flight; apps couldn't read sensors through direct channels; and the lift
  gesture was only a vendor sensor.

- 2026-12-16 `cb0e070` **overlay: Lift to wake starts off**
  The lift gesture is now Android's wake gesture, and Settings offers Lift to
  wake. How the sensor core's gesture behaves on this tablet is untried, so it
  starts off, from a vendor overlay of SettingsProvider's defaults, until the
  user turns it on.

- 2026-12-24 `9ce019b` **README: Format the sources as AOSP does**
  The lines that had grown past 100 columns, and some alignment. Only white
  space changes.

- 2026-12-24 `0f2ed49` **sensors: Close direct channels on a restart, and keep the step count**
  After a restart of Android's framework, direct channels stayed open, and
  kept their sensors running. And the step counter's total went back when the
  SLPI had restarted.

- 2026-12-25 `d38f028` **boot: Leave out what Android 17 has as its default**
  With the launch level at 37, more is Android's default, and nothing here has
  to ask for it: device features, properties, and build variables.

- 2026-12-26 `7afeadc` **sensors: Add a sub-HAL for the grip sensors**
  The kernel drives the tablet's two grip sensors, as IIO devices. Each
  becomes a vendor sensor (com.abov.sensor.grip and com.abov.sensor.grip_wifi)
  that reports, on a change, 1 or 0 for each of its two electrodes: something
  is close, or not. When the cover closes, the sub-HAL has them calibrate
  themselves, as stock's driver does. To check them on the tablet: "dumpsys
  sensorservice" lists both.

- 2026-12-27 `752985d` **sensors: Refuse to flush a sensor that isn't enabled**
  The sensors HAL's interface asks for BAD_VALUE then, and VTS checks it
  (FlushInactiveSensor). The grip sensors' sub-HAL does so already.

- 2026-12-27 `71b97fe` **sensors: Batch again after the SLPI restarted**
  A stream whose request was refused stops asking for a batch period, in
  case that was the reason. After the SLPI restarts, the sensor core refuses
  any request until it has its sensors, so a restart could end batching, and
  the power it saves, until the next boot. Ask for it again once the service
  is back.

- 2026-12-27 `46d91eb` **sensors: Ask for permissions for vendor sensors that need them**
  Android protects its step and heart rate sensors by the permissions of
  their types. The sensor core has sensors that tell the same, or what the
  user is doing, under types of its own, which any app could read. Name the
  same permissions for them, which the framework then checks.

- 2026-12-27 `c578880` **sensors: Stay awake until a wake-up sensor's event is handed on**
  An event of a wake-up sensor woke the tablet, but nothing kept it awake
  until the HAL had read the event and taken a wakelock: the tablet could
  suspend again first, and the event, such as the lift that is to turn the
  screen on, came with the next wakeup. Poll with epoll, whose EPOLLWAKEUP
  closes that gap, for the streams of enabled wake-up sensors.

  It also spares setting up the list of sockets again for every event. Take
  the opportunity to split the loop into a function per source.

- 2026-12-27 `cc5899b` **sensors: Let other sensors' events wait while the tablet sleeps**
  Each request asked for delivery that wakes the tablet, for all sensors. An
  app that counts steps in the background thus woke it with every step.
  Android wants that of wake-up sensors only. Ask for the other delivery for
  the rest: the sensor core holds their events until the tablet is awake.

  It has to know when the tablet sleeps, which the kernel's
  qcom_smp2p_sleepstate driver tells it. Keep to the old delivery with a
  kernel that doesn't have it.

- 2026-12-27 `8e67d95` **sepolicy: Label the sensor sleep state's wakeup source**
  system_suspend reads the names of all wakeup sources. This one is of the
  kernel's new qcom_smp2p_sleepstate device.

- 2026-12-27 `db7d26f` **sepolicy: Quieten two harmless denials**
  The grip sensors' sub-HAL reads the names of all IIO devices, among them the
  PMICs' ADCs, which it may not and needn't.

- 2026-12-27 `c3fecdd` **sensors: Ask for stock's algorithms as stock does**
  Samsung's motion algorithms on the SLPI (flat, putdown, movement, free
  fall, the activity tracker and others) don't take the requests of
  Qualcomm's sensors. As stock's sensors.ssc.so has it, theirs has an ID of
  its own, with the rate that the algorithm runs at, which is fixed for
  each. Their events have a byte for each value, which were read as floats.

- 2026-12-27 `c1d5c54` **sensors: Find the tilt detector, and take linear acceleration from the SLPI**
  The tilt detector's data type is tilt_ss on stock. And the sensor core has
  no sensor for linear acceleration: it comes after gravity, in the events
  of that sensor. Android computed it on the processor instead.

- 2026-12-27 `2bb4451` **sensors: Let the SLPI tell the screen's orientation**
  Android rotates the screen by the accelerometer, whose events it goes
  through on the processor for as long as the screen is on. Samsung's
  auto_rotation algorithm does that on the SLPI, and has an event only when
  the tablet is turned. Report it as Android's device orientation sensor, as
  stock's HAL does, which Android then uses instead.

  Its values count quarter turns in the sensor core's frame, which is a
  quarter turn from Android's here.

- 2026-12-27 `931b00f` **sensors: Give the grip sensors the power stock's library has**
  The power was a guess. Stock's sensors.grip.so gives 0.75 mA for each of
  the A96T3X6's two sensors.

- 2026-12-27 `cd236c9` **sensors: Keep a stream's delivery when it is flushed**
  Every request says whether the client's events are to wake the tablet, and
  a flush said that they are. Android flushes a sensor as it starts it, so a
  batched sensor that isn't a wake-up one went back to waking the tablet.
  Stock has its flushes say the same as the sensor's request.

- 2026-12-27 `b74ac2b` **sensors: Drop events from before a sensor was activated**
  An activated accelerometer's first event could be one the sensor core
  still had from the last time it streamed: VTS' NoStaleEvents found one
  measured 19 ms after the last event of before, over a second old. A sensor
  that streams now only has events measured since it was activated. A direct
  report likewise starts with events measured after it was asked for.

- 2026-12-27 `a6c4185` **sensors: Register direct channels as the interface asks**
  A channel's memory is to be zeroed as it is registered: the reader takes a
  counter left in it for an event. Memory of a kind no sensor takes is an
  illegal argument, as others are supported, and unregistering a channel
  that isn't there is no error. VTS' DirectChannelAshmem and
  DirectChannelGralloc failed for these.

- 2026-12-27 `d8dc849` **sensors: grip: Take handles that the sensor core's sensors don't have**
  The multi-HAL hands a direct report request to the one sub-HAL that has
  direct channels, with the sub-HAL's index cleared from the handle. One for
  a grip sensor would have been taken for the accelerometer or the
  gyroscope, rather than refused as VTS' direct channel tests expect.

- 2026-12-27 `41e7510` **sepolicy: Quieten the sensors HAL on the charger's thermistor**
  Another IIO device whose name the grip sensors' sub-HAL reads and needn't.

- 2026-12-27 `594740f` **sepolicy: Quieten the sensors HAL on the processor's thermistor too**
  The logs of build 163 name it, those of build 161 only the charger's.

- 2026-12-28 `f304b49` **sensors: Expose the S Pen as sensors**
  The pen writes, but the rest of what the hardware knows of it was nowhere
  to be found: Android drops the switch for the pen on the tablet's back,
  and has no place for the pen's battery.

  Add a sub-HAL to the sensors HAL with four sensors: whether the pen is on
  the back, its battery's level and whether it is charged, its button, and
  its movement in the air while the button is held. The kernel's digitizer
  knows the first and the charging. The rest comes from the pen over
  Bluetooth, for which the sub-HAL has a service,
  vendor.gts6lwifi.spen.ISPen. The service also sets whether the pen may be
  charged, and whether it may wake the tablet.

  The pen's position, pressure and tilt stay input events, for the app that
  is written in: as sensors, any app could read along.

- 2026-12-28 `8303242` **sensors: Detect rest and motion, and tell the light's colour temperature**
  Qualcomm's persistent motion detector refused the plain request it got:
  stock names what to detect in it. With that it is Android's stationary and
  motion detectors, each with a request of its own. After a restart of the
  SLPI, two streams can now be of one data type.

  The light sensor's colour temperature becomes a sensor of its own, one
  value in kelvins that is reported as it changes, for the display's white
  balance. Add the uncalibrated accelerometer, which stock has, too.

- 2026-12-28 `0dbe3ce` **overlay: Offer to match the screen's white to the light around it**
  The ambient light sensor tells the light's colour temperature, which is
  all that Android's display white balance needs. It stays off until turned
  on in Settings.

- 2026-12-28 `fbc6faf` **sensors: Take the sensors of Bluetooth and USB devices**
  Add AOSP's dynamic sensors HAL to the multi-HAL. Headphones with a head
  tracker, and other HID devices with sensors, then appear as Android
  sensors while they are connected.

- 2026-12-30 `04e4227` **sensors: See that the SLPI is told when the tablet sleeps**
  Android's C library refuses faccessat() with AT_SYMLINK_NOFOLLOW, so that
  the HAL never found the kernel's sleep state device: its log said at each
  start that the SLPI isn't told when the tablet sleeps, and all sensors'
  events woke the tablet. Use access(): the link's target is always there
  with the link.

- 2026-12-30 `64a6aff` **sensors: Keep the handles apart from the dynamic sensors'**
  AOSP's HAL proxy passes direct reports for any sub-HAL's sensor to the one
  sub-HAL that has direct channels, without the sub-HAL's index. The Dynamic
  Sensor Manager's handle was then the accelerometer's, whose report it
  started, where VTS (DirectChannelAshmem) wants an error. Start the
  sensors' handles where no other sub-HAL has any.

- 2026-12-30 `44cee0c` **sensors: Wake on lifting by the tablet's orientation**
  Lift to wake did nothing. It waited for Samsung's pickup gesture, asked
  for as stock's HAL does, but the sensor core has sent none in any test so
  far, also not while the tablet was picked up to put the pen on its back.
  Samsung's auto_rotation algorithm, by which the screen turns, does work,
  and says when the tablet lies flat: being held up after that is the lift.
  The pickup gesture stays, as a vendor sensor.
