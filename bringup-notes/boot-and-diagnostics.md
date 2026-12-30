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

- 2026-12-25 `49392c2` **boot: Patch netd's BPF programs in for Linux 7.3 on Android 17 QPR2**
  The tablet restarted at each boot. netd's BPF programs, which count and
  filter the network's traffic, are written for the kernels that an Android
  release supports: Android 17's know 7.3 as a kernel for Android 18 only, so
  three that must be there had no version to load. patches/apply.sh lets them
  load, and the build stops if it wasn't run. Android 17 supports kernels up
  to 6.18.

- 2026-12-25 `e693433` **graphics: Start the composer when the graphics mapper can be loaded**
  The composer started before the APEXes on /data were mounted, as AOSP has it
  from Android 17 QPR2 on, where it can't load the graphics mapper from the
  vendor partition, and Android never got a display. AOSP means that early
  start for devices that mount all APEXes at once. Start it with the other
  HALs, as before.

- 2026-12-25 `f7fa8b8` **sepolicy: Only what this tablet needs of db845c's policy, and what QPR2 needs**
  db845c's policy had come as a whole, with domains of tools that aren't here
  and permissions that this tablet has no use for. What Android 17 QPR2 needs
  is added: minigbm's new options, the disk's discard limit whatever the
  disk's name, servicemanager's calls back to the HALs that wait for another
  one, and KeyMint's look at the serial number.

- 2026-12-25 `3809718` **boot: A switch for enforcing SELinux**
  A build that enforces the policy on userdebug, too, without editing the
  kernel command line.

- 2026-12-25 `b092f14` **boot: Limit the root services to the capabilities they need**
  rmtfs, tqftpserv and the power HAL ran as root with every capability.

- 2026-12-25 `d5f58ce` **boot: Launch level 37, as the vendor partition is Android 17's own**
  With the level of the stock software (Android 9), Android 17 treated the
  vendor partition as an old one: HIDL's service managers came back, the build
  left out checks, and Android turned off 10-bit video formats and stable
  identities for monitors. The vendor partition is Android 17's own, so say
  so. wificond is gone with it: the framework scans for Wi-Fi networks itself.
  A microSD card adopted before has to be formatted again: adopted storage is
  encrypted with dm-default-key now, not dm-crypt. /data's encryption is the
  same.

- 2026-12-25 `ef99cd5` **storage: Leave the compressed swap to Android's memory management daemon**
  Android 17's memory management daemon (mmd) sets zram up, from properties,
  in place of the fstab and swapon_all.

- 2026-12-25 `926ce3a` **boot: Give the vendor partition its security patch level**
  Without the vendor partition's patch level, the software KeyMint marked no
  key with Android's version or patch levels.

- 2026-12-25 `d38f028` **boot: Leave out what Android 17 has as its default**
  With the launch level at 37, more is Android's default, and nothing here has
  to ask for it: device features, properties, and build variables.

- 2026-12-25 `20b300d` **boot: Print only critical kernel messages behind Android's display**
  The console shows again at shutdown, with messages that Android's services
  had printed as errors, but aren't: a process group's cgroup.kill, or a USB
  driver's place in /sys, that was already gone.

- 2026-12-25 `611f406` **boot: Log privileged apps' permissions that no list gives them**
  To see whether any is missing before Android refuses them.

- 2026-12-25 `40e456b` **sepolicy: Android 17's class for shared memory files**
  Most of the denials since launch level 37: shared memory between apps, the
  framework and the HALs. SELinux is permissive, so nothing had failed.

- 2026-12-25 `facc73d` **sepolicy: Three libraries and a directory that are needed after all**
  Labels that the cleanup of db845c's policy had taken out: apps couldn't have
  loaded Mesa with SELinux enforcing.

- 2026-12-27 `6a1de9f` **init: Restart the tablet when the kernel hangs**
  After 20 to 30 s, by the hardware watchdog. Not seen on the tablet yet. To
  test it, stop what feeds it, as root: `kill -STOP $(pidof watchdogd)`.

- 2026-12-27 `8526f32` **BoardConfig: Enforce the SELinux policy**
  Permissive until now. The tests on the tablet passed with `setenforce 1`,
  but it hasn't been started this way yet. If it doesn't start, a boot.img
  built with `TARGET_SELINUX_PERMISSIVE=true` goes back.

- 2026-12-30 `1f259c3` **device.mk: Tell Android what the software KeyMint can attest**
  VtsAidlKeyMintTargetTest failed 30 of its 355 tests on build 181, all for the
  lack of attestation keys. To be tested again. VbmetaDigest may still fail:
  Samsung's bootloader doesn't tell Android the digest.

  Expected to fail on this tablet, as Android 17 knows kernels up to 6.18 only:
  vts_treble_vintf_framework_test's KernelCompatibility and
  VendorFrameworkCompatibility.
