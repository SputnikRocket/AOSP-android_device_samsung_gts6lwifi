# USB-C and DisplayPort

An AIDL USB HAL of the tablet's own (usb/), with the USB host feature and the
sysfs ownership and labels it needs. It follows the kernel's Type-C port, swaps
its roles, turns USB data off while charging goes on, stops the tablet from
drawing power from the port, and tells Android of moisture in the connector, bad
cables, the power profiles of both ends, DisplayPort alternate mode, the
partner's identity, analog headphone adapters (which the tablet can't play
through) and the USB devices behind the port. All but the roles are untested. A
display's speakers over DisplayPort are an HDMI device. USB headphones and DACs
play through AOSP's USB audio module. Data role swaps need a USB PD partner, so
with a PC they can't happen, as on stock.

What the tablet is to a computer is the USB gadget HAL's (usb/gadget/): adb,
MTP, PTP, MIDI, tethering (NCM), a webcam (UVC) and accessory mode, over the
functions that init.gts6lwifi.usb.rc sets up. The programs behind adb, MTP, PTP
and accessory mode write their descriptors to functionfs, and the HAL only shows
the tablet to the computer once they have, and again after one restarted. Each
function was tested against this kernel in a virtual machine, not on the tablet.
If the tablet doesn't show up on a computer, look at `adb logcat -b all -s
usb-gadget-gts6lwifi` (over Wi-Fi), and at /config/usb_gadget/g1/UDC, which
names the controller while the tablet is on.

Accessory mode is Android 17's aoad, which its release configuration doesn't
turn on: patches/build/release does. aoad adds an interface of its own ("Android
Control Interface") to every function, which Windows may show as a device
without a driver. As root, `setprop persist.sys.usb.force_disable_userspace_aoa
true`, with a restart, turns it off. Its audio half (AOA 2.0) needs a kernel
function that is gone, and Android dropped it long ago.

As the tablet leaves webcam mode, the kernel waits for the app to close the
video device: if it hangs, so does the change, until the app is stopped.

While nothing is plugged in, the USB controller sleeps. This needs the kernel
with the controller at /devices/platform/soc@0/a600000.usb: with an older one, it
stays awake, and USB sticks aren't mounted. It worked on the tablet with build
181, but for displays, which stayed dark after an unplug until a restart. The
kernel's fix puts the PHY in the controller's power domain, so the PHY has to be
allowed to sleep as well (88e8000.phy). Not tested yet.

While the tablet is a USB host, the gadget HAL has adbd wait, through
vendor.sys.usb.adb.disabled. If adb doesn't come back on the cable after an
adapter was in, look at that property: it should be 0.

VTS: dpAltModeValues may fail with a display on two lanes, or on pins C to E, as
the test compares the pin assignment with the link training's values.

See also: the kernel tree's bringup-notes/usb-c-and-displayport.md, for the other tree's side, where it has one.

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

- 2026-11-25 `1ca05a0` **Trust build-time adb keys, and note Samsung's boot image trailer**
  A userdebug build asks on the screen whether to trust a computer for adb,
  and the screen does not work yet, which would leave adb locked. Trust the
  keys in device/samsung/gts6lwifi-local/adb_keys, when that file exists
  (PRODUCT_ADB_KEYS); keys stay out of the repository.

- 2026-12-14 `a17daf7` **usb: The USB HAL and the USB host feature**
  With the kernel's S2MM005 driver, the USB-C port has a Type-C class port and
  a host mode. Declare the USB host feature, for apps, and add AOSP's AIDL USB
  HAL, which follows the Type-C port in sysfs, for Settings' USB preferences
  and role switching. AOSP's sepolicy covers it.

- 2026-12-14 `30a1575` **sepolicy: The USB-C controller's power supply, and its roles for the USB HAL**
  Label the S2MM005's power supply for the health HAL, and its wakeup sources
  for system_suspend, on the I2C bus the kernel now numbers 5. Hand the Type-C
  port's role files to the USB HAL, which runs as system.

- 2026-12-15 `2d286e1` **sepolicy: Let the USB HAL search the Type-C power supply's directory**
  hal_usb_default was denied, many times over, searching sysfs_batteryinfo:
  the Type-C controller's power supply, under the port's sysfs directory.

- 2026-12-20 `b1a9bca` **audio: Play an external display's speakers over DisplayPort**
  A display on the USB-C port played no sound: the audio HAL had no output for
  it, and Android didn't know it was there.

- 2026-12-21 `893bfe0` **audio: USB headphones and DACs, with AOSP's USB module**
  AOSP's default HAL serves the USB module from the audio policy's
  configuration: include AOSP's, so that Android plays to USB headsets,
  headphones and DACs as it connects them, as it does to Bluetooth ones,
  without the speakers' tuning.

- 2026-12-22 `6cb438e` **usb: Name the USB controller in the init script, not on the command line**
  The bootloader reads 511 bytes of the boot image's command line, and logical
  partitions add 34 to it: with a diagnostic build's options, it no longer
  fits. Only this script reads the controller's name.

- 2026-12-24 `74811f8` **usb: Tether over NCM, and drop what the kernel doesn't have**
  USB tethering asked for RNDIS, which the kernel doesn't have, and left the
  port without any function, adb included. It now uses NCM. The accessory and
  audio source functions, which the kernel doesn't have either, are gone, and
  so is the accessory feature.

- 2026-12-24 `6e4a89c` **sepolicy: The USB switch's wakeup source**
  With which the kernel now keeps the tablet awake while a computer is on the
  USB port.

- 2026-12-24 `91e93fa` **usb: A name of its own for the tethering interface**
  Android's Ethernet service took it for a wired network, and the tethering
  started twice.

- 2026-12-25 `12e2cb0` **audio: Let Android connect an external display's speakers**
  The kernel's jack and Android's connection were right; the refusal was in
  the HAL's base class.

- 2026-12-25 `302447e` **audio: Play on in silence if the display's port doesn't start**
  The stream is now prepared as it starts, so that a port that doesn't start
  is found out there.

- 2026-12-27 `37f5109` **device: Declare MIDI support**
  Android starts its MIDI service, and hands it the USB devices, only with
  android.software.midi, which AOSP's list for tablets doesn't have: a MIDI
  keyboard on USB-C or Bluetooth LE didn't reach any app, nor did the USB MIDI
  mode in Settings. The kernel has the USB drivers for both ends. Stock
  declares it too, by LineageOS's tree.

- 2026-12-27 `ddddacb` **usb: A USB HAL that turns USB data off, and tells of moisture**
  AOSP's example HAL has no way to turn the port's USB data off, which device
  policies and Advanced Protection ask for: a computer reached the kernel's USB
  code all the same. This one does, with the kernel's new attributes. It also
  reports moisture and bad cables, and only tells the framework of changes.

- 2026-12-27 `3c5a895` **sepolicy: Label the USB port's extcon device**
  system_server was denied its state and its cables' names.

- 2026-12-28 `01da6b0` **usb: Report power profiles, DisplayPort and devices, limit the power**
  What version 4 of the interface has and the kernel now tells. limitPowerTransfer
  keeps the tablet from drawing power, not from giving it.

- 2026-12-28 `95ffb33` **usb: Add a USB gadget HAL**
  In place of init's property triggers, with which Android couldn't tell whether
  a change took, and which lost the functions set while the port was a host's.

- 2026-12-28 `2362763` **usb: Turn the webcam and accessory mode on**
  AOSP has both as programs; accessory mode takes a patch to its release flags.

- 2026-12-28 `f476627` **usb: Set the gadget up before the USB gadget HAL starts**
  init starts the HALs before it runs this script's boot trigger.

- 2026-12-28 `ea71ec9` **usb: Let the USB controller sleep while nothing is plugged in**
  To save power while the tablet is awake. The controller's path is another now.

- 2026-12-29 `6fc2232` **usb: Declare version 2 of the USB gadget interface**
  The HAL didn't build: accessory mode's control function is new in version 2.

- 2026-12-29 `cd49810` **sepolicy: Let the USB gadget HAL find the USB device controller**
  With SELinux enforcing, the tablet never showed up on a computer.

- 2026-12-30 `3a4cc7d` **usb: Have adbd wait while the tablet is a USB host**
  It set its USB function up again every second with an adapter plugged in.

- 2026-12-30 `2fd3944` **usb: Let the USB PHY sleep with the controller**
  The kernel now has the PHY in the controller's power domain.

- 2026-12-30 `28532f5` **sepolicy: Label the devices on the USB port**
  system_server was denied the numbers of the devices plugged in on build 181.
  Not run on the tablet yet.
