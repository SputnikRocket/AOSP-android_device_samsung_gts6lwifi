# Battery and charging

AOSP's health HAL, with the battery's charge cycles counted, its health in
percent, how long the charge takes, stock's ageing compensation and stock's
charge limit (Android's long life charging policy, also in Settings), and
the off-mode charger with AOSP's images.

See also: the kernel tree's bringup-notes/battery-and-charging.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-12-01 `663020d` **Fix the build, and replace the made-up HALs: health, thermal, power stats**
  Two build failures: the audio APEX couldn't list AOSP's effect libraries,
  which only AOSP's own audio APEX may see, so AOSP's APEX stays whole and
  this device's core service is installed in /vendor under the same init
  service name, which init runs in place of the APEX's; and tqftpserv's
  decompression stubs left a parameter unused. The HALs that reported made-up
  values are replaced: health by AOSP's HAL, which reads the fuel gauge and
  the USB port; thermal by this device's HAL over the kernel's thermal zones
  and cooling devices; and the power statistics HAL, with no rail monitors to
  read, is left out.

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
  when the colour isn't one memset can do, such as opaque black. The charger
  screen showed white bars and then crashed in gr_clear, having written past
  the end of the buffer, and the tablet rebooted. RGBX_8888 makes minui use
  DRM_FORMAT_XBGR8888, 4 bytes a pixel.

- 2026-12-07 `3a5906e` **health: Report a wall charger as AC**
  The SM5705's power supply is of type USB whatever the port, with the port it
  detected in usb_type, which AOSP's BatteryMonitor doesn't read: a wall
  charger ([DCP]) showed as "USB powered", not "AC powered". Report the wall
  chargers' port types as AC, as AOSP does for its own USB_DCP power supply
  type. Computers' ports (SDP, CDP) stay USB.

- 2026-12-07 `604a310` **overlay: Give the framework the battery's capacity**
  There was no power profile, so the framework had AOSP's default battery
  capacity, 1000 mAh. Add AOSP's default profile with the battery's 7040 mAh;
  its currents stay AOSP's placeholders.

- 2026-12-08 `a540377` **health: Install the charger screen's images**
  The off-mode charger (this HAL with --charger) draws its battery from AOSP's
  images in /vendor/etc/res/images/default/charger, or from a vendor
  animation, and the tree installed neither: the charger took the display,
  cleared it to black, had no battery to draw, and switched the screen off
  after its animation's time. Require AOSP's images
  (charger_res_images_vendor), as AOSP's example HAL does.

- 2026-12-08 `dd4a4f0` **sepolicy: Label the charger's and Wi-Fi's wakeup sources**
  system_suspend was denied reading the names of two wakeup sources: the
  charger's own (1-0049), which wakes the tablet every 30 s while plugged in
  to check the battery's temperature, and the Wi-Fi controller's, which its
  driver made again when the firmware restarted. Label both sysfs_wakeup, as
  the others are.

- 2026-12-14 `34a769e` **sepolicy: Let the off-mode charger find the display**
  The off-mode charger (charger_vendor) draws with minui, which looks for the
  display's DRM device in /dev/dri: it was denied searching the directory.

- 2026-12-15 `d90b5b1` **Comments give reasons, not the history that found them**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice, without the history of
  how it was found. Comments only.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.

- 2026-12-15 `80c997d` **health: Stock's charge limit, as Android's long life charging policy**
  Stock's "Protect battery" stops the charging at 85 %. The health HAL now
  does the same when Android sets its long life charging policy: at 85 % it
  holds the charging off through the charger driver's charge_behaviour, which
  keeps the port powering the tablet, and lets it go again once the level is
  below 80 %. A new plug-in charges up to the limit. The setting is kept in
  /data/vendor/health; charger mode, without /data, has no limit. Health info
  reports the policy, and the long life charging state while the charging is
  held off.

- 2026-12-15 `78014c3` **health: Stock's ageing compensation, and the battery's measured health**
  As the battery's charge cycles add up, stock charges it to a lower float
  voltage: 4.35 V, then 4.33 V from 300 cycles, 4.31, 4.29 and 4.24 V from
  1000 (its battery,age_data). The health HAL now does the same, through the
  charger driver's constant_charge_voltage, a cap. Stock also rescales its
  fuel gauge's model at each step (battery0,q_max_table), so that the lower
  full charge reads 100 %; the gauge's driver here doesn't write the model, so
  the HAL rescales the level by the same ratio, and takes "full" from the
  charger, which knows when it is done.

- 2026-12-16 `7d5940b` **thermal: Charge less when the skin or the charger is hot, as stock**
  Faster charging heats the tablet more. Stock limits the charging for the
  screen's or an app's heat, and when its charger thermistor passes 80 degrees
  (chg_high_temp, back below 77).

- 2026-12-16 `b7f09a6` **settings: Sunlight boost and charge limit, in Settings**
  The panel's sunlight boost and the health HAL's charge limit had no switch
  in Settings: Android has none for either.

- 2026-12-22 `f8f79f1` **settings: Keep the pages clear of the title bar**
  The switches for the sunlight boost and the charge limit were behind it.

- 2026-12-22 `af62299` **settings: Start the pages below the title bar**
  The insets a page is given leave room for the status bar only, and the title
  bar lies on top of the page: measure where it ends.

- 2026-12-22 `2198e85` **settings: Material 3 Expressive pages**
  The two pages had the framework's old preference list, next to Settings' own
  Material 3 Expressive ones. Build them of SettingsLib's parts, as Settings
  does its own.

- 2026-12-22 `8540aa1` **graphics: Wait for the display before the charging screen**
  Plugged in while off, the tablet showed the kernel's log and no battery: the
  charger looks for a display once, as it starts, before the module had
  loaded.

- 2026-12-24 `2e4acf5` **health: Count the battery's way down while the charge limit holds**
  While the charge limit holds the charging off, the battery runs down to 80 %
  and charges again. The kernel calls all of it charging, so neither the cycle
  count nor the measured capacity took it into account.

- 2026-12-24 `9ce019b` **README: Format the sources as AOSP does**
  The lines that had grown past 100 columns, and some alignment. Only white
  space changes.

- 2026-12-25 `af021dd` **settings: Run the tablet's settings app as itself, not as the system user**
  The settings app ran as the system user, for two things: the charging policy
  and three properties. It has a user ID and an SELinux domain of its own now.

- 2026-12-27 `698e28e` **overlay: Give battery usage stock's currents**
  The power profile was AOSP's default but for the battery's capacity: its
  currents are placeholders, 0.1 mA for the screen and for a core at any
  frequency. Android's battery usage, and what it blames on each app, came out
  of those. Take stock's values, which LineageOS's tree has from the stock
  framework overlay, under Android 17's names: the CPU's are by cpufreq's
  policy now.

- 2026-12-27 `2aeb151` **health: Keep the settings and the capacity through a power cut**
  The charge limit's setting and the measured capacity were written in place, so
  a power cut (a crash, or the power key held) at the wrong moment left an empty
  file: the limit went off, and the capacity had to be measured again over
  several charges. The charge cycles were safe already: write all three the same
  way, to a new file that replaces the old one.

- 2026-12-27 `c597c8d` **thermal: Call the battery hot from 50 degrees**
  The configuration had the battery's severe heat at 80 degrees and its critical
  one at 90. The charger stops charging it at 50, as stock's does, and
  LineageOS's tree for the LTE model has 50 and 80. These are what the HAL
  reports as the thresholds: Android itself shuts the tablet down for the
  battery's heat, by the health HAL's temperature.

- 2026-12-27 `6ef1e30` **sepolicy: Label the fuel gauge's own wakeup source**
  The kernel now wakes the tablet for a low battery voltage, through a wakeup
  source of the fuel gauge itself, next to its power supply's. system_suspend
  reads its name.

- 2026-12-28 `c9f64b6` **health: Wake up once an hour in suspend**
  AOSP's health HAL wakes the tablet every ten minutes on battery, to see
  whether it runs empty. Stock looks once an hour. The kernel now has the
  fuel gauge wake the tablet at 15%, at each percent below, and for a low
  voltage, so the HAL needn't look more often than stock.

- 2026-12-28 `3c2e59e` **health: Tell of a charging dock and of too high a voltage**
  The kernel's charger driver now has a supply of its own for a charging
  dock on the pogo pins, of the type that Android takes for a wall charger.
  Report it as a dock.
  When the charger turns down a port or a dock for its voltage, report the
  battery's health as over voltage, as stock does, for the user to know why
  it doesn't charge.

- 2026-12-28 `803c597` **health: Tell how long the charge takes**
  Android otherwise only guesses it, from how long the last percents took,
  and says nothing for the first ones. Stock works it out from a table of
  how the charge current falls at the end, and the current that the
  charger's type should give. Take the measured current instead, which also
  tells of a weak charger, heat, or what the tablet draws meanwhile. With
  the charge limit on, the time is to the limit, as stock's.

- 2026-12-28 `121eb74` **power: Charge slower while the tablet is warm and its screen on**
  Stock's heat policy charges with 1 A from 38 degrees at the skin while the
  screen is on, and doesn't hold back with the screen off. Only the steps at
  41 and 43 degrees were there, as the thermal HAL doesn't know of the
  screen. The power HAL knows of both, so have it lower the charger's
  current.
