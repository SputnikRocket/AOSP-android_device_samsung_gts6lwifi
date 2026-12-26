# Keys and cover

The keys need no HAL; the cover's hall sensor puts the tablet to sleep and
wakes it, as on stock.

See also: the kernel tree's bringup-notes/keys-and-cover.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-25 `1ca05a0` **Trust build-time adb keys, and note Samsung's boot image trailer**
  A userdebug build asks on the screen whether to trust a computer for adb,
  and the screen does not work yet, which would leave adb locked. Trust the
  keys in device/samsung/gts6lwifi-local/adb_keys, when that file exists
  (PRODUCT_ADB_KEYS); keys stay out of the repository.

- 2026-11-26 `d62cab8` **Use the version 2 dm-default-key format; label the hwc properties**
  The first AOSP boot stopped at /data: vold built the userdata default-key
  table in the legacy format (no iv_offset), which it picks for devices that
  launched with Android 10 or earlier, and the kernel's dm-default-key 2.1
  refused it ("Not enough arguments"). init then gave up on encryption and
  rebooted into the bootloader (download mode). Set
  ro.crypto.dm_default_key.options_format.version to 2.

- 2026-11-26 `3e22511` **Add misc to the fstab, for restarts into recovery**
  "adb reboot recovery" did nothing: for a restart into recovery, init first
  writes "boot-recovery" to the bootloader message on misc, and it gives up
  the restart when it cannot find misc in the fstab: init: Failed to set
  bootloader message: failed to find /misc partition

- 2026-11-30 `4ffbccc` **Keep the kernel modules' signatures**
  The vendor build stripped the Wi-Fi stack's modules again, which drops the
  signature the kernel CI appends ("module verification failed: signature
  and/or required key missing - tainting kernel"). They come stripped from the
  CI already.

- 2026-12-01 `df294dc` **FrameworkOverlay: Sleep and wake with the book cover**
  The cover's magnet is the kernel's lid switch (the hall sensor, SW_LID, 1
  when closed). As on stock, and as LineageOS's tree for the LTE model has it,
  closing the cover puts the tablet to sleep and opening it wakes it.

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
