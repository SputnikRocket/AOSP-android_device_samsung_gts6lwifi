# Keys and cover

The keys need no HAL; the cover's hall sensor puts the tablet to sleep and
wakes it, as on stock.

The keyboard cover (EF-DT860) needs none either: its keys and touchpad are
standard input devices of the kernel's driver, which come and go with it.
What Android needs for them is the driver's module, the image of the FPGA the
cover is behind, and that they are marked as external, for a key to wake the
tablet. Not yet tested on the tablet.

Its keys with no code in Android have one from the key layout
(`input/Vendor_04e8_Product_a035.kl`) or the kernel's driver:
- DeX switches the app in front between full screen and a desktop window.
- The on-screen keyboard key shows or hides it next to the cover's keys. It
  is a custom key gesture (F14) of the tablet's settings app.
- The touchpad key turns the touchpad off and on, in the driver.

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

- 2026-12-26 `ea18b58` **input: Load the keyboard cover's driver, with its FPGA's image**
  The keyboard cover (EF-DT860) is on the tablet's pogo pins, behind an FPGA
  that the kernel's driver configures from an image. The image is Samsung's,
  from the SM-T860 kernel source, where it is part of the kernel
  (firmware/fpga/pogo_gts5l.fw.ihex): the stock partitions don't have it as a
  file. Install it, and load the driver with the others that load firmware
  from /vendor.

- 2026-12-26 `0042734` **input: Treat the keyboard cover as a detachable keyboard**
  Android takes an input device on an I2C bus as built in, and then ignores
  its keys while the tablet sleeps. The cover comes off: mark its keyboard and
  touchpad as external, so that a key wakes the tablet, as on stock. Label the
  driver's wakeup source for system_suspend.

  No key layout is needed: the kernel reports the keys with their standard
  codes, which AOSP's generic layout has.

- 2026-12-27 `db433a4` **README: Copy the keyboard cover's modules too**
  The loop that copies the kernel's modules left out samsung-ef-dt860 and
  matrix-keymap, which BoardConfig.mk lists: a build that followed it had no
  keyboard cover.

- 2026-12-28 `52dac41` **input: Use the keyboard cover's DeX and on-screen keyboard keys**
  Android's generic key layout has neither. DeX, Samsung's desktop mode,
  becomes the full screen key, with which Android has the app in front go to
  a desktop window and back. The on-screen keyboard key opens an activity of
  the tablet's settings app that shows or hides the on-screen keyboard next
  to the cover's, through Android's custom key gestures: it has no key for
  that.
