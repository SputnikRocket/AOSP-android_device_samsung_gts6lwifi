# Build and CI

The product and board configuration, the local manifest of extra projects, and
the scripts to extract the stock files.

See also: the kernel tree's bringup-notes/build-and-ci.md, for the other tree's side, where it has one.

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

- 2026-11-25 `d7030e9` **Build with the cp2a release configuration**
  On android17-release, trunk_staging builds a development platform
  (PLATFORM_VERSION_CODENAME Baklava); cp2a, the configuration the branch's
  build ID names, is Android 17 itself (REL). Use it in the lunch choices and
  the README, and note the memory Soong needs: on WSL2 the default limit gets
  its analysis killed.

- 2026-11-25 `255406e` **Leave out the HIDL MediaCas service**
  The VINTF check at the end of the build fails:
  android.hardware.cas@1.2::IMediaCasService/default is deprecated at FCM
  202504, the device manifest's target level, but base_vendor.mk adds its
  service for every product with a shipping API level up to 33. The AIDL
  service (com.android.hardware.cas) is in the build already, so opt out of
  the HIDL one, before base_vendor.mk is inherited, where the condition is
  read.

- 2026-11-26 `1f1d641` **Add extract-files.sh for Samsung's WCN3998 firmware**
  The WCN3998 needs Samsung's firmware, which can't be in this repository: the
  WLAN firmware, signed for this device's modem DSP, the WLAN board data for
  its antennas and calibration, and the Bluetooth firmware and its NVM. They
  are on the stock vendor partition. extract-files.sh copies them from an
  image of it (read with debugfs, nothing mounted or written) or from a
  directory with its contents, into vendor/samsung/gts6lwifi with an
  Android.bp that installs them where the kernel and the modem look for them.
  proprietary-files.txt lists them.

- 2026-11-26 `dde84fe` **Install the modem's firmware next to the WLAN firmware**
  The modem, which runs the WCN3998's WLAN firmware, never started: its
  firmware isn't on the firmware partition (apnhlos) the other remote
  processors load from, but on its own modem partition. It fetches the WLAN
  firmware, wlanmdsp.mbn, over QRTR from tqftpserv, which looks for it next to
  the modem's own firmware only, and Samsung's is on neither partition but on
  the stock vendor one: the two have to share a directory.

- 2026-12-01 `1aeef35` **Sensors: Serve the SLPI's sensor core its files with hexagonrpcd**
  The sensors are on the SLPI's own buses, driven by Qualcomm's sensor core in
  its sensor protection domain, which reads its configuration from the
  application processor over FastRPC: stock's sscrpcd. Use hexagonrpcd (linux-
  msm/hexagonrpc, added to the local manifest) instead, attached to the sensor
  domain on the SLPI's channel, as its own init script does.

- 2026-12-01 `f7fad68` **device: AOSP's heap sizes for 6 GiB of RAM**
  The heap sizes were AOSP's for a 10" tablet with 2 GiB of RAM (a growth
  limit of 192 MiB). The Tab S6 has 6 GiB (8 in the 256 GB model): take AOSP's
  sizes for that. Stock (by LineageOS's tree) lets an app's heap grow to 512
  MiB; AOSP's 256 MiB keeps more apps cached.

- 2026-12-01 `9d6dd4f` **device: Name the SoC**
  Set ro.soc.manufacturer and ro.soc.model, which apps read as
  Build.SOC_MANUFACTURER and Build.SOC_MODEL and which were unset: QTI and
  SM8150, as Qualcomm's own vendor trees and LineageOS's tree for the LTE
  model have them.

- 2026-12-01 `634e620` **device: Declare IPsec tunnel support**
  Android's own IKEv2/IPsec VPN and VPN apps using the IPsec tunnel API need
  android.software.ipsec_tunnels, and that needs the kernel's XFRM interfaces
  (CONFIG_XFRM_INTERFACE), which GKI has. LineageOS's tree for the LTE model
  declares it too.

- 2026-12-01 `af0b68c` **Extract the speaker protection's firmware**
  Stock's firmware for the CS35L41 amplifiers' DSPs, Cirrus's speaker
  protection, and its tuning for these speakers, under the name the kernel
  looks for with the amplifiers' subsystem ID: cirrus/cs35l41-dsp1-spk-prot-
  samsung-gts6lwifi.wmfw and .bin.

- 2026-12-02 `efe2ec6` **Use the device's hexagonrpcd, and don't start it at boot**
  Build hexagonrpcd from hexagonrpc/ and drop the checkout of upstream from
  the local manifest: a tree synced with it has to remove external/hexagonrpc.

- 2026-12-07 `531a2f7` **graphics: Build upstream Mesa: OpenGL ES 3.2 and Vulkan 1.3**
  Mesa came from the Linaro vendor package's prebuilts. Build upstream's main
  branch instead, with Mesa's own meson build for Android
  (BOARD_MESA3D_USES_MESON_BUILD): freedreno for OpenGL ES, turnip for Vulkan.
  AOSP's external/mesa3d is Mesa 20.3, so the local manifest puts upstream's
  in its place, pinned to a commit of main. The build machine needs meson 1.7
  or later, mako, flex, bison and glslangValidator. TARGET_BUILD_MESA=false
  takes the prebuilts, as before.

- 2026-12-07 `676f08b` **graphics: Take upstream Mesa from vendor/mesa3d**
  The build stopped at Mesa: the build refuses Android.mk files under
  external/ (only an allowlist of AOSP's own may be there), and Mesa's Android
  build is its Android.mk. Replacing AOSP's external/mesa3d also took away the
  Soong modules gfxstream and goldfish build from it. Put upstream Mesa in
  vendor/mesa3d instead, next to AOSP's external/mesa3d, which builds no
  driver for this device.

- 2026-12-08 `5d9b6e6` **Make /vendor/firmware_mnt as Google's boards make their mount points**
  The mount point was made as a side effect of a FAKE module's timestamp,
  which an installclean could leave in place without the directory. List the
  directory itself among the vendor image's installed files, with a rule that
  makes it, as Google's SM8150 and SDM845 boards do (device/google/coral and
  crosshatch, AndroidBoard.mk).

- 2026-12-08 `50cec09` **sepolicy: Make the firmware partition's type a filesystem type only**
  The build failed at the neverallow check: gts6lwifi_apnhlos_file was both a
  filesystem type and a vendor file type, which broke the rules that a file
  type is never associated with a filesystem, and that no fs_type file is
  executed by the domains vendor files are executable by. Label the empty
  mount point in the vendor image vendor_file, which init may mount on, and
  the mounted partition, through the fstab's context=, gts6lwifi_apnhlos_file,
  a filesystem type only.

- 2026-12-08 `a3822cf` **README: Double tap to wake, and the hardware encoders**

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

- 2026-12-24 `8a7ab0a` **Build for android-17.0.0_r2**
  Android 17 QPR2's tag, and cp4a for its release configuration.

- 2026-12-24 `318a7fb` **graphics: Leave out AOSP's turnip, which has ours' name**
  Android 17 QPR2 has a new Mesa, with a Vulkan driver of the same name as
  ours. The local manifest makes the build skip it.

- 2026-12-24 `44f8155` **storage: Make the super image as android-17.0.0_r2's build needs it**
  Android 17 QPR2's recipe takes a partition named super for granted, and the
  build failed. The image is made as before.

- 2026-12-24 `091f91b` **Include the C++ headers for what is used**
  The thermal HAL didn't build with Android 17 QPR2's C++ library.

- 2026-12-25 `49392c2` **boot: Patch netd's BPF programs in for Linux 7.3 on Android 17 QPR2**
  The tablet restarted at each boot. netd's BPF programs, which count and
  filter the network's traffic, are written for the kernels that an Android
  release supports: Android 17's know 7.3 as a kernel for Android 18 only, so
  three that must be there had no version to load. patches/apply.sh lets them
  load, and the build stops if it wasn't run. Android 17 supports kernels up
  to 6.18.

- 2026-12-25 `d5f58ce` **boot: Launch level 37, as the vendor partition is Android 17's own**
  With the level of the stock software (Android 9), Android 17 treated the
  vendor partition as an old one: HIDL's service managers came back, the build
  left out checks, and Android turned off 10-bit video formats and stable
  identities for monitors. The vendor partition is Android 17's own, so say
  so. wificond is gone with it: the framework scans for Wi-Fi networks itself.
  A microSD card adopted before has to be formatted again: adopted storage is
  encrypted with dm-default-key now, not dm-crypt. /data's encryption is the
  same.

- 2026-12-25 `62e46ef` **graphics: Leave the composition to the display controller again**
  The GPU drew nearly every frame since Android 17 QPR2, which looked right,
  but costs power. A patch to AOSP, upstream's own.

- 2026-12-25 `1e26dac` **patches: One check for all of them, and what they are for**
  The build stops if any of the five patches is missing.

- 2026-12-27 `db433a4` **README: Copy the keyboard cover's modules too**
  The loop that copies the kernel's modules left out samsung-ef-dt860 and
  matrix-keymap, which BoardConfig.mk lists: a build that followed it had no
  keyboard cover.

- 2026-12-27 `f0f81fd` **device: Enforce the privileged apps' permission lists**
  Android 17 expects devices to enforce them, and a missing entry was only
  logged here. The privileged apps are AOSP's, which Cuttlefish enforces the
  lists for, and ThemePicker, whose list (permissions/) has each of the
  privileged permissions in its manifest. The tablet's own settings app isn't
  privileged. If one is missing after all, the tablet restarts at boot, and
  the log names the app and the permission.

- 2026-12-27 `44bddde`, `dd39c2f` **The display plugin isn't a system server jar for the build**
  Soong only looks for those outside of namespaces, and stopped. The display
  service loads it from the path in the overlay all the same.

- 2026-12-27 `7ff2704`, `df2cda9`, `c81dc49` **camera: Fix the build of upstream's libcamera**
  libyaml's visibility, which is a patch to AOSP (run `patches/apply.sh`
  again, and `camera/libcamera/setup.sh`), module names that AOSP's libcamera
  has too, the bindings generator's checks, and two include paths.

- 2026-12-27 `e6dbbb5`, `23fdf0e` **The camera and GNSS HALs' missing library and header**
  With these, the tree builds, and what it built ran on the tablet.
