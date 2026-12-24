# Boot and diagnostics

init scripts, the module load order, and ueventd rules for the device.

See also: the kernel tree's bringup-notes/boot-and-diagnostics.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-25 `1ca05a0` **Trust build-time adb keys, and note Samsung's boot image trailer**
  A userdebug build asks on the screen whether to trust a computer for adb,
  and the screen does not work yet, which would leave adb locked. Trust the
  keys in device/samsung/gts6lwifi-local/adb_keys, when that file exists
  (PRODUCT_ADB_KEYS); keys stay out of the repository.

- 2026-11-26 `19e8e69` **Update the status: the tablet boots to the lock screen**
  The tablet boots to the lock screen: the display works with the kernel's
  command-mode panel support, and SurfaceFlinger renders through Mesa now that
  its libraries are installed. Say which kernel to take, and note the
  bootloader's 511-byte command line limit by the command line.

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

- 2026-12-22 `3021d85` **boot: Let a dynamic system update start, and restart into TWRP on failure**
  Restarting into a dynamic system update (DSU) ended in download mode. For a
  DSU's system, init opens vbmeta, to check the image against it or to see
  that verification is disabled, and gives up the boot if it can't. In its
  first stage it makes device nodes only for the partitions the fstab names
  and, with a partition that has the avb flag, for vbmeta; none has it here,
  so there was no node to open. List vbmeta in the fstab, as a partition that
  isn't mounted: a normal boot doesn't read it, and doesn't come to depend on
  what is in it. When init gives up, it restarts into the bootloader by
  default, which is download mode on Samsung's. Restart into TWRP instead,
  where there is adb and a way to restart into the installed system.

- 2026-12-22 `6cb438e` **usb: Name the USB controller in the init script, not on the command line**
  The bootloader reads 511 bytes of the boot image's command line, and logical
  partitions add 34 to it: with a diagnostic build's options, it no longer
  fits. Only this script reads the controller's name.

- 2026-12-24 `3936e15` **boot: Mount debugfs on debuggable builds only**
  db845c's script mounted it on every build, and let everyone write the
  kernel's test interface for fences.
