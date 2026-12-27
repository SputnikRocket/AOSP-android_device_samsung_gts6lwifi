# Storage

The fstab: UFS partitions, file-based and metadata encryption on the inline
crypto engine, the stock firmware, persist and sec_efs partitions read-only,
and the microSD card as adoptable storage. system and vendor are logical
partitions in a super made of the two stock partitions, with room for a
second copy of each, for seamless updates (see README.md).

See also: the kernel tree's bringup-notes/storage.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-25 `851f4f0` **Add the Android 17 device configuration**
  AOSP (android17-release) for the Galaxy Tab S6 Wi-Fi on the android-mainline
  kernel port, with mainline graphics, the way AOSP's db845c board runs
  android-mainline: Mesa freedreno and turnip from the Linaro vendor package
  (defined here: its own makefile only does so for db845c and sm8x50),
  drm_hwcomposer and minigbm, from device/linaro/dragonboard; Adreno 640
  firmware: the SQE microcode from the Linaro package, the GMU firmware from
  linux-firmware (with its license), and the device-signed zap shader and
  remote processor firmware from the stock firmware partition, linked into
  /vendor/firmware; the stock, non-dynamic partition layout: erofs system
  (with system_ext and product) and vendor, and f2fs /data.

- 2026-11-26 `3e22511` **Add misc to the fstab, for restarts into recovery**
  "adb reboot recovery" did nothing: for a restart into recovery, init first
  writes "boot-recovery" to the bootloader message on misc, and it gives up
  the restart when it cannot find misc in the fstab: init: Failed to set
  bootloader message: failed to find /misc partition

- 2026-11-30 `1cb8d45` **Follow the kernel back to the mainline SoC bus name, soc@0**
  The kernel named the SoC bus "soc", as Qualcomm's kernels do, for Samsung's
  stock vendor partition; it is back to mainline's "soc@0".

- 2026-11-30 `d509d32` **Tidy set_bdaddr.sh and a few comments**
  Use $(...) in set_bdaddr.sh, as shellcheck suggests; the fstab says the data
  partitions have to be blank, not formatted in TWRP (README.md explains why),
  and the command line's limit no longer mentions a kernel CI boot image.

- 2026-12-01 `1aeef35` **Sensors: Serve the SLPI's sensor core its files with hexagonrpcd**
  The sensors are on the SLPI's own buses, driven by Qualcomm's sensor core in
  its sensor protection domain, which reads its configuration from the
  application processor over FastRPC: stock's sscrpcd. Use hexagonrpcd (linux-
  msm/hexagonrpc, added to the local manifest) instead, attached to the sensor
  domain on the SLPI's channel, as its own init script does.

- 2026-12-01 `8686b77` **fstab: Mount as Google's SM8150 device does**
  Take the mount options of the Pixel 4's fstab, the same SoC and UFS:
  /metadata journalled and committed at once (data=journal,commit=1), so that
  a key just written survives a power cut; on /data, online discard, the
  reserved space open to the reserved_disk group (resgid=1065) and 128 MiB of
  it, and fsync without a cache flush of its own. Stock mounts /data the same
  way, with a group of Samsung's.

- 2026-12-01 `b398c78` **Mount Samsung's /efs read-only, for the speakers' calibration**
  Samsung's factory measured each speaker for Cirrus's speaker protection and
  left the measurements on sec_efs (stock's /efs), in cirrus/. Mount it at
  /mnt/vendor/efs as persist is: read-only, without replaying its journal,
  never written; and nofail, as nothing needs it to boot. Its owners and modes
  are stock's: cirrus/ is audioserver's, the rest isn't, so the audio HAL,
  which reads the calibration, can't read the rest.

- 2026-12-02 `d99337b` **Mount Samsung's /efs at /mnt/vendor/sec_efs**
  Stock, and LineageOS, mount sec_efs at /efs and another partition, efs, at
  /mnt/vendor/efs: name the mount point after the partition, so that the path
  doesn't mean another one here.

- 2026-12-07 `f2a8573` **fstab, sepolicy: Firmware owned by root, an adoptable microSD, and wakeup source labels**
  The firmware partition was mounted for system (uid 1000), so the kernel's
  firmware loader, which reads as root, needed a permission override, which
  SELinux forbids the kernel: mount it as stock does, owned by root with group
  system; Android only shows a public volume to apps if its disk is adoptable,
  and the microSD card was mounted for the system only: make it adoptable;
  label the wakeup sources whose names system_suspend reads, the new charger's
  power supply, and the kernel's firmware search path, which tqftpserv reads;
  the Wi-Fi HAL sets the WLAN versions' properties.

- 2026-12-07 `0281b08` **fstab, sepolicy: Mount the firmware partition at /vendor/firmware_mnt**
  The build stopped at the kernel's policy: the platform's processes, the
  kernel included, may not look into /mnt/vendor (a neverallow on
  mnt_vendor_file), and the firmware loader reached the firmware partition
  through /mnt/vendor/apnhlos. Mount it where stock does, at
  /vendor/firmware_mnt: a mount point in the vendor image, labelled as the
  partition is. The firmware link points there, and the kernel needs nothing
  in /mnt/vendor.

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

- 2026-12-13 `b786045` **Encrypt adopted storage as /data is, with v2 policies**
  Formatting a microSD card as internal storage left it unreadable: with no
  ro.crypto.volume.options, vold falls back to its default for devices that
  launched before Android 10, AES-256-HEH for file names, which the mainline
  kernel lacks; the adopted card's filesystem mounts, but fscrypt refuses
  every directory, and vold leaves it unmounted. Take /data's modes,
  AES-256-XTS and AES-256-CTS, with version 2 policies.

- 2026-12-15 `d90b5b1` **Comments give reasons, not the history that found them**
  Comments in the build files, the HALs, sepolicy, the fstab and the media
  configuration now give the reason for each choice, without the history of
  how it was found. Comments only.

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

- 2026-12-22 `1b2e6cc` **storage: Optionally build system and vendor as logical partitions**
  Seamless updates need two copies of system and vendor, and the stock
  partition table has one partition for each. With TARGET_USES_SUPER=true,
  both become logical partitions in a super that spans the two stock
  partitions, 7.4 GiB, whose table is at the start of system: room for two
  copies without a change to the tablet's partition table or to /data. Off by
  default, so the default build's images and command line don't change.

- 2026-12-22 `e502249` **storage: Build system and vendor as logical partitions by default**
  Build for the super that spans the stock system and vendor partitions unless
  TARGET_USES_SUPER=false, whose fstab is now fstab.gts6lwifi.static. m makes
  one image to write, super_system.img: AOSP's super.img target can't, for a
  super of two partitions. lpmake writes an image as large as each partition;
  the logical partitions fit the first, so trim-super.sh cuts that after the
  last one, and stops the build if anything but zeros would be lost. A boot
  image finds only the kind of partitions it was built for: boot, dtbo and
  super_system.img of one build go together. /data is kept. The fstab now also
  takes an ext4 /system: a GSI's is, so that one written in place of system
  could not be mounted. A dynamic system update adds that entry itself. The
  two stock partitions get super's SELinux label, which the system's policy
  lets gsid, lpdump and update_engine open.

- 2026-12-22 `9088270` **storage: Name the logical partitions as the fstab does**
  The build takes AB_OTA_UPDATER for true unless a device sets it, and then
  calls the logical partitions system_a and vendor_a. init looks for the names
  in the fstab, system and vendor, and would have given up the boot: the
  bootloader has no slot suffix to add to them. Turn it off, as there are no
  slots yet. What Android has for slots is installed as before, and only
  starts with a slot suffix. trim-super.sh now compares the names in the table
  with the images', and stops the build if they differ.

- 2026-12-24 `44f8155` **storage: Make the super image as android-17.0.0_r2's build needs it**
  Android 17 QPR2's recipe takes a partition named super for granted, and the
  build failed. The image is made as before.

- 2026-12-25 `d5f58ce` **boot: Launch level 37, as the vendor partition is Android 17's own**
  With the level of the stock software (Android 9), Android 17 treated the
  vendor partition as an old one: HIDL's service managers came back, the build
  left out checks, and Android turned off 10-bit video formats and stable
  identities for monitors. The vendor partition is Android 17's own, so say
  so. wificond is gone with it: the framework scans for Wi-Fi networks itself.
  A microSD card adopted before has to be formatted again: adopted storage is
  encrypted with dm-default-key now, not dm-crypt. /data's encryption is the
  same.

- 2026-12-26 `879486d` **storage: Mount stock's efs partition read-only**
  Samsung's factory left the tablet's Bluetooth address on efs, which stock
  mounts at /mnt/vendor/efs, not on sec_efs (stock's /efs), which is mounted
  already. Mount it as sec_efs is: read-only, without replaying its journal,
  never written, and nofail, as nothing needs it to boot. It has a label of
  its own, so that the services that read sec_efs can't read it.

- 2026-12-27 `db7d26f` **sepolicy: Quieten two harmless denials**
  installd asks each mounted filesystem for its quotas, the efs partition too.

- 2026-12-27 `4278231` **fstab: No setuid files or device nodes on an ext4 /data**
  As f2fs, /data had nosuid and nodev already. persist is noexec now, like the
  efs partitions.

- 2026-12-27 `01c00ad` **storage: Mount exFAT cards**
  vold needs fsck.exfat and mkfs.exfat to take exFAT at all. Not seen on the
  tablet yet.

- 2026-12-27 `2f43b1d` **fstab: Mount USB sticks**
  As portable storage. Not seen on the tablet yet.

- 2026-12-27 `de337a7` **init: Never write to efs, sec_efs and persist**
  init replayed efs's journal and ran e2fsck on it, though the fstab said ro
  and noload. The three are read-only in the kernel now, before init mounts
  them itself. Not seen on the tablet yet.

- 2026-12-27 `39fcad4` **init: Make the factory's partitions read-only one by one**
  The kernel's lock wasn't set: toybox's blockdev refuses more than one device.
  The mounts worked on the tablet: read-only, no journal replayed, no e2fsck,
  and the contents unchanged. The lock is not seen on the tablet yet.
