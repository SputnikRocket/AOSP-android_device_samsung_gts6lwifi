# Power and thermal

Google's Pixel power HAL (libperfmgr) and thermal HAL, adapted and configured
for this tablet's CPU clusters, GPU and thermistors: stock's touch, launch, rotation and
game loading boosts, sustained performance mode, the touchscreen's game mode,
and the charger slowed for heat. The skin temperature is light from 38 degrees,
moderate from 41 and severe from 43, as stock's steps, and critical from 45, two
above severe as on the Pixel 4: the tablet then draws at most 30 frames per
second. It is an emergency from 52, and Android shuts the tablet down from 56,
both as on the Pixel 4 XL.

For the skin's heat, stock's policy (`res/raw/siop_gts6lwifi_sm8150p.xml` in
its SamsungDeviceHealthManagerService.apk) keeps the big and prime cores at
1.71 GHz and the GPU at 427 MHz from 38 degrees until below 35, but while an
app starts. While the screen is on, it charges with 1 A at most from 38
degrees. So does ours.

A game in front has stock's limits for games instead:

| | From | Until below |
| --- | --- | --- |
| Big and prime cores at 1.80 GHz, GPU at 499 MHz | 38 degrees | 37 degrees |
| Big and prime cores at 1.71 GHz, GPU at 427 MHz | 40 degrees | 38 degrees |
| Charging with 1 A | skin 33 and battery 36 degrees | battery 34 degrees |

The thermal HAL's hidden sensors `skin-game` and `game-charging` follow these
temperatures all the time, and the power HAL applies them while Android's
GAME mode is on, which an app of the category "game" turns on. Not as stock:

* Stock lifts the limits for some other uses, and lets the user choose
  another speed for each game; ours has neither.
* Ours also slows the charging in two steps at 41 and 43 degrees, screen on
  or off.

[`powerstats/`](../powerstats) is the power statistics HAL. Left out of the
rest of stock's settings, with the reason:

* memlat (memory speed by cache misses), core_ctl, WALT and hispeed_freq:
  parts of Qualcomm's kernel. The bandwidth monitors and schedutil stand in.
* msm_irqbalance, which spreads interrupts over the small cores: core 0 takes
  the devices' interrupts here, but they were only some 530 a second in the
  first nine minutes after a start (build 181). Spreading them would mostly
  wake more cores.
* GPU headroom: the kernel tells how busy the GPU is only in debugfs.

See also: the kernel tree's bringup-notes/power-and-thermal.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-27 `8527e48` **Label the remote processors' wakeup sources, let set_bdaddr stat cmdline**
  system_suspend reads the names of all wakeup sources, and those of the
  remote processors were labeled sysfs_remoteproc with the rest of their
  devices; label them sysfs_wakeup as db845c does. set_bdaddr.sh greps the
  serial number from /proc/cmdline, and grep stats the file before reading it,
  which db845c's policy doesn't allow.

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

- 2026-12-01 `0d9e504` **thermal: Estimate the skin temperature as the stock firmware does**
  Android throttles by the skin temperature, which no sensor measures: the
  stock firmware estimates it from the board's thermistors, near the AP and
  the Wi-Fi power amplifier, the charger's and the battery's. The kernel now
  has them as thermal zones (ap-, pa- and charger-thermal) and the battery's
  as the fuel gauge's.

- 2026-12-01 `245baa6` **thermal: Credit the skin model to LineageOS, not to stock**
  The weights of the skin temperature model come from LineageOS's tree for the
  LTE model, which doesn't say where it got them; they aren't in the stock
  thermal HAL, which reads the same thermistors. Only the 41 and 43 degree
  thresholds are stock's (its thermal policy, by that tree's notes). Say so.

- 2026-12-01 `806dd85` **pixel: Import the Pixel thermal and power HALs from AOSP**
  The thermal HAL (android.hardware.thermal-service.pixel) and the power HAL
  on libperfmgr (android.hardware.power-service.pixel-libperfmgr), which
  LineageOS uses on this tablet and on many others: configured by JSON files,
  not by code. AOSP published them in hardware/google/pixel until its Android
  16 releases; Android 17's manifest no longer has the project.

- 2026-12-01 `3907aed` **pixel: Adapt the thermal and power HALs to Android 17**
  Both HALs reported to statsd with Pixel's own atoms (pixelstats,
  pixelatoms), which went with hardware/google/pixel: power: remove the metric
  uploader, as LineageOS's fork for Android 17
  (LineageOS/android_hardware_google_pixel, lineage-24.0) does.; thermal: keep
  the residency stats, for the HAL's dump, and the checks for abnormal
  sensors, which are now logged; define the abnormality kinds as Pixel's atom
  numbers them. Drop the reporting functions and what only they used, which
  -Wunused would catch.

- 2026-12-01 `555bbdd` **sepolicy: The Pixel thermal and power HALs' policy**
  From hardware/google/pixel-sepolicy/power-libperfmgr (android16-qpr2-
  release, a40de68) and device/google/gs-common/thermal/sepolicy/ thermal_hal
  (main, 755a64e), the policy these HALs come with on Pixels, less what only
  Pixel hardware has (its display daemon's socket, vendor_sched, Tensor's
  debugfs), the thermal logging and control scripts, and the statsd clients.

- 2026-12-01 `f6ebec6` **Use the Pixel thermal and power HALs**
  Thermal: the Pixel HAL replaces this device's own, with the same result as
  configuration (thermal/thermal_info_config.json): the SoC's zones, at the
  kernel's trip points; the board's thermistors and the battery's; and the
  skin temperature as the hotter of LineageOS's front and back estimates,
  moderate from 41 degrees and severe from 43, with 2 degrees of hysteresis.
  The HAL doesn't start if one of its zones is missing, so it needs a kernel
  that has all of them, the board's thermistors included. Power: the Pixel HAL
  on libperfmgr replaces AOSP's example, which did nothing with Android's
  hints; power/powerhint.json takes the Pixel 4's SM8150 values onto
  mainline's nodes (cpufreq, the GPU's devfreq).

- 2026-12-02 `07bf67f` **thermal: Drop the zones the kernel doesn't have**
  The Pixel thermal HAL aborts when a zone of its configuration is missing,
  and system_server then blocks on it until its watchdog restarts it: the
  tablet didn't finish booting. The kernel has no gpu-bottom-thermal (only
  gpu-top-thermal) and no npu-thermal. Every other sensor matches a zone the
  tablet reports.

- 2026-12-02 `5c5604b` **power, sepolicy: Fix the power and thermal HALs' denials**
  The power HAL turned energy-aware scheduling off while an app launched, but
  its sysctl needs CAP_SYS_ADMIN, too much to grant it, and each switch
  rebuilds the scheduling domains: drop it, the launch boost keeps the CPUs'
  minimum frequencies; the thermal HAL lists /sys/class/powercap at its start:
  label it; init limits the UFS disk's discards to 128 MB (AOSP's init.rc),
  which needs a vendor label for the disk's queue.

- 2026-12-07 `0014ed5` **sepolicy: Mesa's flags library, the codecs' minigbm option, the backlight class, quotas**
  Upstream Mesa's drivers load libaconfig_storage_read_api_cc from the vendor
  partition into SurfaceFlinger, apps and the boot animation: label it a same-
  process HAL library, as the drivers are; the media codecs map graphics
  buffers through minigbm, which reads its option (vendor.minigbm.debug): let
  mediaswcodec and mediaserver read it; the composer finds the panel's
  backlight through /sys/class/backlight, whose entries are links: label the
  class directory and let it read them; system_suspend reads the keys' wakeup
  source; installd asks every mounted filesystem for its quotas: not the read-
  only firmware, persist and EFS partitions, which have none.

- 2026-12-08 `dd4a4f0` **sepolicy: Label the charger's and Wi-Fi's wakeup sources**
  system_suspend was denied reading the names of two wakeup sources: the
  charger's own (1-0049), which wakes the tablet every 30 s while plugged in
  to check the battery's temperature, and the Wi-Fi controller's, which its
  driver made again when the firmware restarted. Label both sysfs_wakeup, as
  the others are.

- 2026-12-08 `cc9a3fd` **Wake on a double tap, as stock**
  The kernel's touchscreen driver now follows the panel: with the panel off,
  and the touchscreen a wakeup source (power/wakeup), its controller watches
  for a double tap in its low power mode, as stock's does, and the kernel
  reports one as KEY_WAKEUP, which wakes the tablet. Wire AOSP's setting to
  it: config_supportDoubleTapWake shows "Tap to wake" in Settings, on by
  default, and the power manager passes it to the power HAL as its
  DOUBLE_TAP_TO_WAKE mode, which, through powerhint.json, enables the
  touchscreen as a wakeup source while set.

- 2026-12-08 `8203747` **Let the tablet suspend: drop the dragonboard's suspend blocker**
  suspend_blocker, from device/linaro/dragonboard, holds a wakelock from boot
  on, for boards that can't suspend: the tablet never suspended with the
  screen off, as it does on stock. With it stopped, suspend and resume worked:
  the power key and the charger's alarm woke the tablet, and touch, Wi-Fi and
  adb came back. Each resume crashed the SLPI's sensor process, which the
  kernel's FastRPC now avoids, and the sensors HAL streams again after it if
  it ever does.

- 2026-12-08 `cd0a4db` **pixel: Drop the unused HIDL libraries**
  The power HAL talks to the thermal HAL over AIDL only, and the virtual
  temperature estimator's test uses no HIDL: drop android.hardware.thermal@2.0
  and libhidlbase, which they linked for nothing.

- 2026-12-15 `0557495` **overlay: Turn Doze on**
  AOSP leaves the device idle controller off unless a device turns it on, so
  with the screen off, apps' jobs, alarms and network access ran as they
  asked. With it on, they wait for maintenance windows, which are spaced
  further apart once the tablet has been still for a while: the sensors HAL's
  significant motion sensor says when it moves.

- 2026-12-15 `9920be6` **power: Stock's restricted cpuset and swappiness, and a quiet console**
  Three of stock's settings that were missing: The restricted cpuset, where
  Android puts the system tasks it throttles while the screen is off, was left
  on all eight cores. It is on the small ones now, with system-background, as
  stock has it.; Stock's swappiness, 130: unused apps' memory goes to zram
  sooner, rather than code and data that would have to be read back from
  storage.; Once boot completes, the kernel's console prints errors only. It
  sits behind Android's display from then on, but kept drawing every message,
  init's and the kernel's, a whole screen for each line it scrolled. An oops
  or a panic still prints in full, and dmesg keeps everything.

- 2026-12-15 `01a0723` **power: Stock's touch and launch boosts, game loading, sustained performance**
  - Touch: stock's input booster holds every cluster at 1132.8 MHz or more
  while the screen is touched (its "touch" booster's first stage). The
  interaction hint takes that for all three clusters, in place of the Pixel
  4's 1113.6 and 1286.4 MHz.

- 2026-12-15 `4760b9c` **power: The touchscreen's game mode while a game is in front**
  Samsung's software puts the touchscreen in its game mode, quicker touch
  reports at more power, while a game is in front; LineageOS offers it as the
  high touch polling rate. The kernel driver now has it (game_mode). Android
  tells the power HAL when a game is in front with its GAME mode: the power
  HAL sets the touchscreen's game mode for as long as it lasts.

- 2026-12-16 `7d5940b` **thermal: Charge less when the skin or the charger is hot, as stock**
  Faster charging heats the tablet more. Stock limits the charging for the
  screen's or an app's heat, and when its charger thermistor passes 80 degrees
  (chg_high_temp, back below 77).

- 2026-12-24 `58bd281` **thermal: A critical skin temperature, at 45 degrees**
  Android limits the frame rate from critical on, which the skin never was.

- 2026-12-24 `091f91b` **Include the C++ headers for what is used**
  The thermal HAL didn't build with Android 17 QPR2's C++ library.

- 2026-12-25 `f7fa8b8` **sepolicy: Only what this tablet needs of db845c's policy, and what QPR2 needs**
  db845c's policy had come as a whole, with domains of tools that aren't here
  and permissions that this tablet has no use for. What Android 17 QPR2 needs
  is added: minigbm's new options, the disk's discard limit whatever the
  disk's name, servicemanager's calls back to the HALs that wait for another
  one, and KeyMint's look at the serial number.

- 2026-12-25 `b092f14` **boot: Limit the root services to the capabilities they need**
  rmtfs, tqftpserv and the power HAL ran as root with every capability.

- 2026-12-25 `ef99cd5` **storage: Leave the compressed swap to Android's memory management daemon**
  Android 17's memory management daemon (mmd) sets zram up, from properties,
  in place of the fstab and swapon_all.

- 2026-12-25 `5c6df5f` **display: Light the screen for notifications**
  At 28 nits, for some seconds, and not with the cover closed.

- 2026-12-25 `40e456b` **sepolicy: Android 17's class for shared memory files**
  Most of the denials since launch level 37: shared memory between apps, the
  framework and the HALs. SELinux is permissive, so nothing had failed.

- 2026-12-27 `21aa760` **storage: Compress long unused swap again, with zstd**
  Unused apps' memory stays in the compressed swap, in RAM, for as long as
  they are cached. Have Android's memory management daemon compress what has
  not been used for 2 to 4 hours, and what lz4 hardly could, again with zstd,
  which makes it smaller: more apps stay cached. It does so at most once an
  hour, only while the tablet is idle and its battery isn't low. The kernel
  has what it needs (CONFIG_ZRAM_MULTI_COMP, CONFIG_ZRAM_BACKEND_ZSTD).

- 2026-12-27 `fd86a9d` **power: Let the kernel turn off the clocks nobody uses**
  Not run on the tablet yet. If something stops working with it, or the screen
  stays black, boot with `clk_ignore_unused` again: a driver then lacks a
  clock that the bootloader had left on. `/sys/kernel/debug/clk/clk_summary`
  lists the clocks that are on.

- 2026-12-27 `9c1505b` **power: Don't run the small cores below 672 MHz, as stock**
  This and the next two are from stock's `/vendor/bin/init.qcom.post_boot.sh`.
  Not run on the tablet yet.

- 2026-12-27 `05a15e3` **power: Let background tasks use all four small cores, as stock**

- 2026-12-27 `160249f` **power: Read one page at a time from the compressed swap, as stock**

- 2026-12-27 `e0f0c3d` **BoardConfig: Two of GKI's kernel options**
  Less accounting on each task switch, and a few MB of memory.

- 2026-12-27 `71ee20b` **thermal: Take the skin temperature's weights from this tablet's stock**
  They were LineageOS's for the LTE model, with the Wi-Fi power amplifier's
  thermistor among them. This model's stock has its own in
  /vendor/etc/mercury.json, for the front and the back, from the AP's, the
  battery's and the charger's temperatures. Not run on the tablet yet.

- 2026-12-27 `10d1dff` **power, thermal: Slow the CPU and the GPU for the skin's heat, as stock**
  Only the charger was slowed for it, so a long load could heat the tablet's
  surface well past stock's. Not run on the tablet yet.

- 2026-12-27 `ae92186` **thermal: Drop the power amplifier's temperature**
  Its thermistor has read -20 degrees, the end of its table, in every boot, as
  if nothing were connected, and this model's skin temperature doesn't use it.
  The kernel drops its zone, too, and the HAL doesn't start if a zone of its
  configuration is missing: this change has to come first.

- 2026-12-27 `53e241b` **thermal: Set all of the skin's thresholds, as Android's tests want**
  VTS's SkinTemperatureThresholdsTest wants each one, from light to shutdown.
  From 38 degrees on, apps and Android's job scheduler are now told, too: it
  holds back the least important background jobs. The limits at 38 degrees
  worked on the tablet with a sensor of their own; not run on the tablet with
  the skin's yet.

- 2026-12-27 `2126fde` **power: Add the fixed performance mode**
  The power HAL's test failed for want of it on the tablet (build 161). Not
  run again yet.

- 2026-12-28 `e45c29f` **powerstats: Add a power statistics HAL**
  `dumpsys powerstats` lists the times. The SoC's and the DSPs' need the
  kernel's `soc: qcom: stats: Add the sleep statistics to sysfs`; the rest is
  there without it. Its reading is unit tested; not run on the tablet yet.

- 2026-12-28 `854199e` **pixel: power: Tell how much of the CPUs' speed is left**
  Its calculation is unit tested; not run on the tablet yet.

- 2026-12-28 `fcaea15` **power: Raise the CPUs' speed while the screen turns, as stock**

- 2026-12-28 `c11fc80` **power: Slow the CPUs down while the screen is off**
  Not as stock. Its gain isn't measured yet. If music stutters or the tablet
  is slow to wake with the screen off, look here first.

- 2026-12-28 `c9f64b6` **health: Wake up once an hour in suspend**
  AOSP's health HAL wakes the tablet every ten minutes on battery, to see
  whether it runs empty. Stock looks once an hour. The kernel now has the
  fuel gauge wake the tablet at 15%, at each percent below, and for a low
  voltage, so the HAL needn't look more often than stock.

- 2026-12-28 `121eb74` **power: Charge slower while the tablet is warm and its screen on**
  Stock's heat policy charges with 1 A from 38 degrees at the skin while the
  screen is on, and doesn't hold back with the screen off. Only the steps at
  41 and 43 degrees were there, as the thermal HAL doesn't know of the
  screen. The power HAL knows of both, so have it lower the charger's
  current.

- 2026-12-28 `b38a7d5` **pixel: power: Let a hint's actions depend on another hint**
  libperfmgr's own MaskHint only holds back hints that start later, so a game
  started on a warm tablet would have kept the other apps' limits. The
  library's tests pass on a PC, with two new ones; not run on the tablet yet.

- 2026-12-28 `ff8c3c2` **power, thermal: Add stock's heat limits for games**
  The configuration was replayed on a PC through the library, warming up and
  cooling down in and out of a game; not run on the tablet yet.

- 2026-12-30 `21f0732` **pixel: power: Skip the tests that override flags where they are read-only**

- 2026-12-30 `af327e3` **pixel: power: Let libadpf_test run on a device that isn't a Pixel**
  Both only change tests. The tests after the abort have never run on the
  tablet yet.
