# Power and thermal

Google's Pixel power HAL (libperfmgr) and thermal HAL, adapted and configured
for this tablet's CPU clusters, GPU and thermistors.

See also: the kernel tree's bringup-notes/power-and-thermal.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-11-27 `8527e48` **Label the remote processors' wakeup sources, let set_bdaddr stat cmdline**
  system_suspend reads the names of all wakeup sources, and those of the
  remote processors were labeled sysfs_remoteproc with the rest of their
  devices; label them sysfs_wakeup as db845c does. set_bdaddr.sh greps the
  serial number from /proc/cmdline, and grep stats the file before reading it,
  which db845c's policy doesn't allow.

- 2026-12-01 `663020d` **Fix the build, and replace the made-up HALs: health, thermal, power stats**
  X2's build failed twice: The audio APEX couldn't list AOSP's effect
  libraries, which are only visible to AOSP's own audio APEX. Keep AOSP's APEX
  whole (its effects, their service, Bluetooth audio, the VINTF declarations),
  and install this device's core service in /vendor instead, under the same
  init service name: init reads /vendor/etc/init before the APEXes' scripts
  and ignores their later definition, so it runs in place of the APEX's.;
  tqftpserv's decompression stubs (built without liblzma and libzstd) leave a
  parameter unused.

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
  The configuration passes upstream's schema. The HAL doesn't start if one of
  its zones is missing: it needs kernel run 73 on.

- 2026-12-02 `07bf67f` **thermal: Drop the zones the kernel doesn't have**
  The Pixel thermal HAL aborts when a zone of its configuration is missing,
  and system_server then blocks on it until its watchdog restarts it: X4
  didn't finish booting. The kernel has no gpu-bottom-thermal (only gpu-top-
  thermal) and no npu-thermal. Every other sensor matches a zone the tablet
  reports.

- 2026-12-02 `5c5604b` **power, sepolicy: Fix X4's denials**
  - The power HAL turned energy-aware scheduling off while an app launched,
  but its sysctl needs CAP_SYS_ADMIN, too much to grant it, and each switch
  rebuilds the scheduling domains: drop it, the launch boost keeps the CPUs'
  minimum frequencies; The thermal HAL lists /sys/class/powercap at its start:
  label it; init limits the UFS disk's discards to 128 MB (AOSP's init.rc),
  which needs a vendor label for the disk's queue.

- 2026-12-07 `0014ed5` **sepolicy: X8's denials**
  * Upstream Mesa's drivers load libaconfig_storage_read_api_cc from the
  vendor partition into SurfaceFlinger, apps and the boot animation: label it
  a same-process HAL library, as the drivers are; The media codecs map
  graphics buffers through minigbm, which reads its option
  (vendor.minigbm.debug): let mediaswcodec and mediaserver read it, as
  minigbm's policy lets the other graphics clients; The composer finds the
  panel's backlight through /sys/class/backlight, whose entries are links:
  label the class directory and let it read them; system_suspend reads the
  keys' wakeup source; installd asks every mounted filesystem for its quotas:
  not the read-only firmware, persist and EFS partitions, which ...

- 2026-12-08 `dd4a4f0` **sepolicy: Label the charger's and Wi-Fi's wakeup sources**
  system_suspend was denied reading the names of two wakeup sources in X9: the
  charger's own (1-0049), which from kernel run 84 wakes the tablet every 30 s
  while plugged in to check the battery's temperature, and the Wi-Fi
  controller's, which its driver made again when the firmware restarted. Label
  both sysfs_wakeup, as the others are.

- 2026-12-08 `cc9a3fd` **Wake on a double tap, as stock**
  From kernel run 88, the touchscreen follows the panel: with the panel off,
  and the touchscreen a wakeup source (power/wakeup), its controller watches
  for a double tap in its low power mode, as stock's does, and the kernel
  reports one as KEY_WAKEUP, which wakes the tablet.

- 2026-12-08 `8203747` **Let the tablet suspend: drop the dragonboard's suspend blocker**
  suspend_blocker, from device/linaro/dragonboard, holds a wakelock from boot
  on, for boards that can't suspend: the tablet never suspended with the
  screen off, as it does on stock. X8's and X9's suspend tests, with it
  stopped, showed suspend and resume working: the power key and the charger's
  alarm woke it, and touch, Wi-Fi and adb came back. Each resume crashed the
  SLPI's sensor process, which the kernel's FastRPC now avoids (it no longer
  restarts a remote call that a suspend interrupted), and the sensors HAL
  streams again after it if it ever does.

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
