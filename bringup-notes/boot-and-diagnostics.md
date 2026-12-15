# Boot and diagnostics

init scripts, the module load order, and ueventd rules for the device.

See also: the kernel tree's bringup-notes/boot-and-diagnostics.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-11-25 `1ca05a0` **Trust build-time adb keys, and note Samsung's boot image trailer**
  A userdebug build asks on the screen whether to trust a computer for adb,
  and the screen does not work yet, which would leave adb locked. Trust the
  keys in device/samsung/gts6lwifi-local/adb_keys, when that file exists
  (PRODUCT_ADB_KEYS); keys stay out of the repository.

- 2026-11-26 `19e8e69` **Update the status: the tablet boots to the lock screen**
  The display works with kernel run 42 or later, and SurfaceFlinger renders
  through Mesa now that its libraries are installed. Say which kernel to take,
  and note the bootloader's 511-byte command line limit by the command line.

- 2026-11-26 `3e22511` **Add misc to the fstab, for restarts into recovery**
  "adb reboot recovery" did nothing: for a restart into recovery, init first
  writes "boot-recovery" to the bootloader message on misc, and it gives up
  the restart when it cannot find misc in the fstab: init: Failed to set
  bootloader message: failed to find /misc partition

- 2026-11-27 `8527e48` **Label the remote processors' wakeup sources, let set_bdaddr stat cmdline**
  system_suspend reads the names of all wakeup sources, and those of the
  remote processors were labeled sysfs_remoteproc with the rest of their
  devices; label them sysfs_wakeup as db845c does. set_bdaddr.sh greps the
  serial number from /proc/cmdline, and grep stats the file before reading it,
  which db845c's policy doesn't allow.

- 2026-12-02 `efe2ec6` **Use the device's hexagonrpcd, and don't start it at boot**
  Build hexagonrpcd from hexagonrpc/ and drop the checkout of upstream from
  the local manifest: a tree synced with it has to remove external/hexagonrpc.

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

- 2026-12-08 `df36962` **README: X9's results, and this round's fixes**
  The white bars' cause and the charging screen, touch at boot, the video
  codecs' missing clock controller and the store's listing, the sensors after
  the SLPI's restarts, the vibrator's effects back to X7's, the PC port's
  type, and the kernel run to build with (86).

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
