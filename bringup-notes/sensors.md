# Sensors

hexagonrpcd serves the SLPI its registry and files from the persist partition,
and a sensors sub-HAL talks to Qualcomm's sensor core over QMI: accelerometer,
gyroscope, magnetometer and light, restarting with the SLPI.

See also: the kernel tree's bringup-notes/sensors.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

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
  long ago (context.c, fastrpc.c, interfaces.c, aee_error.c), and Soong checks
  every module it parses: a checkout of it in external/ broke the build (X3),
  and no commit of it since 435ed1c builds.

- 2026-12-02 `efe2ec6` **Use the device's hexagonrpcd, and don't start it at boot**
  Build hexagonrpcd from hexagonrpc/ and drop the checkout of upstream from
  the local manifest: a tree synced with it has to remove external/hexagonrpc.

- 2026-12-06 `6974324` **sensors: Note why attaching to the sensor domain crashed it**
  The kernel mapped the SLPI's FastRPC buffers at addresses without the
  session's ID, which the SLPI's path to the SMMU keeps on SM8150. Kernel run
  80 maps them where the SLPI looks; X6 tests it before hexagonrpcd starts at
  boot.

- 2026-12-07 `96731d8` **hexagonrpc: Keep listening after a request the daemon can't serve**
  When hexagonrpcd attached to the sensor PD a second time in X6, the PD's
  first request had handle -1, which the daemon has no interface for, and the
  listener exited at once.

- 2026-12-07 `960df00` **sensors: Serve the SLPI the registry's version, platform and revision**
  Samsung's sns_reg_config names files hexagonrpcd's tree didn't have, so in
  X6 the SLPI generated the registry again and couldn't write it:
  /mnt/vendor/persist/sensors/registry/sns_reg_version, which tells it the
  registry on persist is current: now in the registry directory, from
  sensors/sns_reg_version in the -R directory.; /sys/devices/soc0/hw_platform,
  which picks the configs: soc0 had no hw_platform for the daemon to read.

- 2026-12-07 `87b620e` **sensors: Add a sensors HAL for the SLPI's sensor core**
  AOSP's sensors multi-HAL, with a sub-HAL (sensors/hal) that is a QMI client
  of Qualcomm's sensor core on the SLPI, over QRTR, as stock's HAL is: the
  sensor core's service (400), its Protocol Buffers requests and events, as
  libqmi and libssc document them from mainline devices.

- 2026-12-07 `838ba45` **sensors: Start hexagonrpcd at boot**
  X6 attached it to the sensor domain with kernel run 80, by hand, and it
  served the SLPI its files with no fault or crash. The sensors HAL needs it:
  the sensor core sets up its sensors from the registry it reads through it.

- 2026-12-07 `6b3f0ac` **sensors: Serve the SLPI its platform, and don't hold up boot**
  X7 had no accelerometer or gyroscope, and booted 10 s slower: The SLPI
  couldn't open /sys/devices/soc0/hw_platform, so it took the configurations
  for no platform, generated its registry again (about 1500 refused writes to
  the read-only persist partition) and came up with the magnetometer and the
  light sensor only. X7's build tree still had X6's socinfo link where the
  directory with hw_platform goes, which likely kept it out of the image.

- 2026-12-07 `ba526ee` **sensors: Install the SLPI's platform type under its name**
  prebuilt_etc installs a file under its module's name unless told otherwise:
  X8's build put the platform type hexagonrpcd serves the SLPI at
  soc0/gts6lwifi_hexagonrpcd_hw_platform, where the SLPI looks for
  soc0/hw_platform.

- 2026-12-07 `e741d8d` **sensors: Come back after the SLPI restarts**
  In X8 the SLPI crashed once, and the sensors stayed dead until a reboot:
  hexagonrpcd exits when its FastRPC channel goes away with the SLPI, and was
  a oneshot service: the restarted SLPI had no one to serve it its registry
  and configurations. Let init restart it.; The HAL asked for its streams
  again as soon as the sensor core's service was back, before the core had its
  sensors again, and they were refused. Look the sensors up again instead, by
  data type, as their SUIDs may change, once a second until all are back or 30
  s have passed, then stream again what was streaming.

- 2026-12-07 `7b7ad60` **sensors: Report motion in Android's frame**
  In X8 automatic rotation was a quarter turn off: held in each of the four
  orientations, the accelerometer reported Android's y as its x and Android's
  -x as its y. The sensor core reports in stock's frame, for the panel's
  native portrait orientation, which stock's SurfaceFlinger turns by 270
  degrees (LineageOS sets primary_display_orientation for it). Here Android's
  natural orientation is the panel's landscape, the camera on top: its x is
  the core's -y and its y the core's x.

- 2026-12-08 `6b79fb9` **sensors: Stream again what the sensor core refused after the SLPI restarted**
  In X9 the SLPI's sensor process crashed on resume three times, and each time
  the HAL logged "Sensor core back with 30 of 30 sensors", yet the
  accelerometer never sent another event, and auto-rotate stayed dead until a
  reboot. The window manager's listener asked for the accelerometer 3 ms after
  the service came back, before the sensor core had its sensors: the HAL
  streamed at once and took the stream for active, the sensor core refused it
  (error 5), and once the sensors were back the stream, active at the same
  rate, wasn't asked for again.

- 2026-12-08 `df36962` **README: X9's results, and this round's fixes**
  The white bars' cause and the charging screen, touch at boot, the video
  codecs' missing clock controller and the store's listing, the sensors after
  the SLPI's restarts, the vibrator's effects back to X7's, the PC port's
  type, and the kernel run to build with (86).

- 2026-12-08 `a287d90` **sensors: Ask again as many times after each restart of the sensor core**
  A stream's count of refused requests only went back to 0 with its next
  event: after a restart of the sensor core, the refusals from before it
  counted against the requests after it. Start the count again when the
  service comes back.

- 2026-12-15 `d90b5b1` **Drop test-round and kernel-run references from comments**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice. They no longer cite the
  test rounds or kernel CI runs that found it.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.

- 2026-12-15 `1885969` **sensors: Decode events into kept buffers, and find their sensors directly**
  Each event from the sensor core allocated its sample anew (about six
  vectors: one per field, the fields' list and all the values), and was
  matched against every Android sensor twice, to find whether its stream is a
  calibration and which sensors it makes events for.
