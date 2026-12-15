# Battery and charging

AOSP's health HAL, with the battery's charge cycles counted, and the off-mode
charger with AOSP's images.

See also: the kernel tree's bringup-notes/battery-and-charging.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-12-01 `663020d` **Fix the build, and replace the made-up HALs: health, thermal, power stats**
  X2's build failed twice: The audio APEX couldn't list AOSP's effect
  libraries, which are only visible to AOSP's own audio APEX. Keep AOSP's APEX
  whole (its effects, their service, Bluetooth audio, the VINTF declarations),
  and install this device's core service in /vendor instead, under the same
  init service name: init reads /vendor/etc/init before the APEXes' scripts
  and ignores their later definition, so it runs in place of the APEX's.;
  tqftpserv's decompression stubs (built without liblzma and libzstd) leave a
  parameter unused.

- 2026-12-01 `b8b9ad8` **device: Turn on the Bluetooth battery service client**
  It shows the battery level of Bluetooth LE devices (keyboards, mice,
  earbuds), and isn't LE Audio, which stays off: it was off only as part of
  db845c's set. LineageOS's tree for the LTE model turns it on too.

- 2026-12-01 `a1637c0` **health: AOSP's health HAL, with a charge cycle counter**
  Neither the SM5705's fuel gauge driver nor stock's kernel counts the
  battery's charge cycles: Samsung's framework did, and wrote them back to its
  driver. Build AOSP's health HAL (libhealth_aidl_impl, as its example
  service) with a counter of them in UpdateHealthInfo(): the percents charged,
  added up, in hundreds.

- 2026-12-01 `db0030c` **Use the device's health HAL**
  The device's build of AOSP's health HAL, which counts the charge cycles, in
  place of AOSP's example, with the policy for its count's directory.

- 2026-12-07 `44a1a5e` **device: Give the charger screen 32-bit buffers**
  Without ro.minui.pixel_format, minui's DRM backend makes RGB565 dumb buffers
  (2 bytes a pixel), but gr_clear still writes a 32-bit word for each pixel
  when the colour isn't one memset can do, such as opaque black. In X6 the
  charger screen showed white bars and then crashed in gr_clear, having
  written past the end of the buffer, and the tablet rebooted.

- 2026-12-07 `3a5906e` **health: Report a wall charger as AC**
  The SM5705's power supply is of type USB whatever the port, with the port it
  detected in usb_type, which AOSP's BatteryMonitor doesn't read: in X6, a
  wall charger ([DCP]) showed as "USB powered", not "AC powered".

- 2026-12-07 `604a310` **overlay: Give the framework the battery's capacity**
  There was no power profile, so the framework had AOSP's default battery
  capacity, 1000 mAh. Add AOSP's default profile with the battery's 7040 mAh;
  its currents stay AOSP's placeholders.

- 2026-12-08 `a540377` **health: Install the charger screen's images**
  The off-mode charger (this HAL with --charger) draws its battery from AOSP's
  images in /vendor/etc/res/images/default/charger, or from a vendor
  animation, and the tree installed neither: in X7 and X8 the charger took the
  display, cleared it to black, had no battery to draw, and switched the
  screen off after its animation's time. Require AOSP's images
  (charger_res_images_vendor), as AOSP's example HAL does.

- 2026-12-08 `dfa88fc` **README: The white bars' cause and the charging screen's fix**
  The video codecs need kernel run 85, which resets Venus's bridge as stock
  does.

- 2026-12-08 `dd4a4f0` **sepolicy: Label the charger's and Wi-Fi's wakeup sources**
  system_suspend was denied reading the names of two wakeup sources in X9: the
  charger's own (1-0049), which from kernel run 84 wakes the tablet every 30 s
  while plugged in to check the battery's temperature, and the Wi-Fi
  controller's, which its driver made again when the firmware restarted. Label
  both sysfs_wakeup, as the others are.

- 2026-12-08 `df36962` **README: X9's results, and this round's fixes**
  The white bars' cause and the charging screen, touch at boot, the video
  codecs' missing clock controller and the store's listing, the sensors after
  the SLPI's restarts, the vibrator's effects back to X7's, the PC port's
  type, and the kernel run to build with (86).

- 2026-12-14 `34a769e` **sepolicy: Let the off-mode charger find the display**
  The off-mode charger (charger_vendor) draws with minui, which looks for the
  display's DRM device in /dev/dri: X10's charger log has it denied searching
  the directory.

- 2026-12-15 `d90b5b1` **Drop test-round and kernel-run references from comments**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice. They no longer cite the
  test rounds or kernel CI runs that found it.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.
