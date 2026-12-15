# Samsung Galaxy Tab S6 Wi-Fi (SM-T860, gts6lwifi): AOSP device configuration

AOSP device configuration (`device/samsung/gts6lwifi`) for Android 17
(`android17-release`). It runs on the
[android-mainline kernel port](https://github.com/SputnikRocket/linux-android-gts6lwifi)
with mainline graphics: upstream Mesa's freedreno (OpenGL ES 3.2) and turnip
(Vulkan 1.3), drm_hwcomposer and minigbm. That is how AOSP's own Qualcomm board, db845c
(`device/linaro/dragonboard`), runs android-mainline, and this tree reuses
its graphics configuration, its Qualcomm userspace helpers and their
SELinux policy.

Everything for this hardware is on the vendor partition (see [GSI](#gsi)).

## Status

**Bring-up.** The tablet boots Android 17. SELinux is permissive
(`androidboot.selinux=permissive`) and still logs denials.

| Area | State |
| --- | --- |
| Storage (UFS, microSD), USB (adb, MTP) | Work; see [Installing](#installing) for adb without the screen. The microSD card is adoptable from X8, which makes Android show it to apps (in X7 it was mounted for the system only); formatting it as internal storage left it unreadable (X10: vold encrypted its file names with AES-256-HEH, which the mainline kernel lacks), and adopted storage is now encrypted as `/data` is, AES-256-XTS and AES-256-CTS with v2 policies (`ro.crypto.volume.options`): a card adopted before has to be forgotten and adopted again. `/data` needs the features Android expects (project quotas, extended attributes, case folding, compression), which a format by Android gives it and TWRP's doesn't: on a `/data` without them, apps can't create their `Android/data` folders (X7: the Gallery had "no storage") |
| USB-C: host (OTG), USB DACs, DisplayPort out, role switching | New, with kernel run 100, to be tested. The kernel's S2MM005 driver does the roles, VBUS, USB 3 and the DisplayPort alternate mode itself; Android uses the host mode as is (`android.hardware.usb.host`), and AOSP's USB HAL (`android.hardware.usb-service.example`) follows the kernel's Type-C port (`/sys/class/typec/port0`) for Settings' USB preferences (which device controls USB, which powers the other). An external display comes as a second DRM connector, which the composer takes as a hotplugged display. X12: USB 3 both ways, sink on chargers and a PC, DisplayPort with the plug one way (the other way from kernel run 107). A display on USB-C can be a desktop of its own: desktop windowing on external displays, with freeform windows, is on (Settings, Connected devices, External display), while the tablet's own display stays a tablet. "USB controlled by" can't swap roles with a PC: without USB PD neither side can, as on stock |
| Display (AMSA05RB06, dual DSI, command mode) | Works, through drm_hwcomposer, which also sets the brightness (the panel's `/sys/class/backlight` device). Brightness is stock's: kernel run 82 on has Samsung's 256 levels, as stock's driver does, and Android has stock's levels, nits, default, thermal limits and automatic brightness curve, as LineageOS's tree for the LTE model has them. From kernel run 90, the panel's high brightness mode too, as stock: up to 500 nits in 8 steps from 378, the same levels and nits as LineageOS's display configuration, with automatic brightness from 3000 lux, without a time limit (the thermal limits cap it; LineageOS limits it to 10 minutes in 30); the kernel's levels go to 355, so this tree and older kernels don't go together (the brightness would be off by a third). X10: automatic brightness reached 355 under a torch, brighter and clean. Automatic brightness follows the light sensor (see Sensors). Brightness was smooth over the whole range in X7. White bars at every boot and on the charging screen (X5 to X9), between the bootloader's image and the kernel's text: the panel driver's first power-on held the bootloader's panel in reset, still lit, for over a second. Kernel run 86 goes from the bootloader's panel straight into the power sequence, and the bars stayed (X10). X10's charging screen log traced them to the display driver's IOMMU taking over while the bootloader's refresh still fetched the splash framebuffer, which simpledrm draws the console into: from kernel run 94 the refresh is stopped first, once simpledrm's last frame is on the panel, which then holds it until the display driver drives it (to be tested), and the panel starts at the top of its normal brightness (level 255, 360 nits) until Android sets the user's. The console's text after them was slightly blue (X8, X9): the panel's gamma before Android sets the brightness. The charging screen showed the kernel's text, then black, then went off (X7, X8): the off-mode charger had no images to draw its battery with; this tree installs AOSP's from X9. In X9 the charging screen worked on some boots: AOSP's battery, full at about 90 % (its default animation has no percentage). On other boots, in X8 and X9, it froze on the bars, which kernel run 86's change to the panel's first power-on may fix. That boot's log is lost at the restart into Android; a diagnostics kernel saves it |
| GPU (Adreno 640) | Works, with read faults and hangs in some apps (X5 to X8, with the Linaro package's Mesa and with upstream's, with UBWC off and with the UI on Vulkan). Mesa is upstream's main branch, built with the tree ([Building](#building)): OpenGL ES 3.2 and Vulkan 1.3. The GPU voted for no memory bandwidth of its own: from kernel run 84 it votes stock's DDR rate for each clock. The zap shader comes from the device's firmware partition. The GPU's and display's UBWC settings (highest bank bit 15, UBWC 3.0) and the memory interconnect's bus widths are stock's; UBWC can be turned off for every buffer to compare (`setprop persist.vendor.gts6lwifi.ubwc 0`, then reboot) |
| Touchscreen | Works, but right after boot often only once the screen has gone off and on (X4 to X10; in X9 after every boot, in X10 after four boots of five). Kernel run 86 calibrates the controller each time it starts, as stock's driver does at probe, and no longer powers the panel off at its first power-on. This tree's next kernel starts the controller again when the panel restarted under it unnoticed (its off and on handled together), which matches what the screen's off and on fix: to be tested. Double tap to wake, as stock: Settings' "Tap to wake" (on by default), which the power manager passes to the power HAL, which enables the touchscreen as a wakeup source ([`power/powerhint.json`](power/powerhint.json)); kernel run 88 then has the controller watch for a double tap with the panel off, and reports it as a wake key |
| Wi-Fi (WCN3998, ath10k) | Station, hotspot (2.4 and 5 GHz) and Wi-Fi Direct work, through wpa_supplicant and hostapd over nl80211, with AOSP's Wi-Fi HAL and this device's library for it ([`wifi/hal`](wifi/hal)). See [Known issues](#known-issues) |
| Bluetooth (WCN3998, hci_qca) | Works, A2DP included: the default Bluetooth HAL over the kernel's HCI user channel, with an address set at boot. The fix for Bluetooth at boot (kernel run 67 on) still has to be tested |
| KeyMint, Gatekeeper | Software implementations: the mainline kernel has no Qualcomm TEE (qseecom) driver |
| Speakers (four CS35L41) | AOSP's audio HAL, with this device's primary module ([`audio`](audio)): stereo on all four, following the screen's rotation, protected by stock's speaker protection on the amplifiers' DSPs, with each speaker's factory calibration (see [Audio](#audio)). All four play, in every rotation (X6, kernel run 79: on X4 and X5 only two did, the kernel giving the amplifiers 16-bit TDM slots where the DSP sends 32-bit ones). They rattled above media step 12 of 15, stock's -8 dB (X8), where they were capped until X10; stock's full range is back, as on stock. Stock keeps the top steps clean with its Sound Booster, whose music engine compresses more as the volume rises: the HAL now applies the same tuning (each speaker's equalizer, and dynamics for each volume step), with our own processing written from an analysis of stock's engine (see [Speaker tuning](#speaker-tuning)); to be tested. X12: still strained from step 13 with bass-heavy music; the bass bands are now capped 2, 4 and 6 dB lower at steps 13, 14 and 15, carrying on stock's trend |
| Video codecs (Venus) | The hardware decoders (H.264, HEVC, VP8, VP9) and encoders (H.264, VP8): v4l2_codec2's V4L2 components, as the AIDL Codec2 component store `default` ([`media`](media)), with stock's limits. In X9 the kernel's codec never probed (its clock controller wasn't built; kernel run 86 builds it), and with no device the framework still picked the hardware decoder, which failed, so no video played: the store now lists only the components a V4L2 device can run, and with none, the software codecs play. In X10 Venus probed, but no hardware codec worked. The decoders failed to start: v4l2_codec2 sets up the decoded frames' queue before the stream's header, and Venus refused to give that queue's format until then, though the V4L2 decoder interface allows it (this tree's next kernel gives it); after such a failure, no decoder session started at all. The hardware decoders still rank first, to be tested (`setprop debug.stagefright.ccodec 3` puts AOSP's software codecs first, for comparison). The encoder failed on screen recording's RGB input: v4l2_codec2 converts it on the CPU, but asks for input buffers without CPU access, which minigbm won't lock, so the hardware encoders now rank after the software ones (rank 768, against 0x200), which record the screen and the camera's video, as in X9; apps can still ask for them by name. v4l2_codec2 has no HEVC encoder, and Venus on SM8150 no VP9 one, so those stay in software. The software codecs are AOSP's. X12: the camera subsystem took `/dev/video0`, so the codec service found no Venus; from this round the camera subsystem's module loads after Venus's (kernel run 107) |
| Microphones | The two microphones, on the CS48L33 codec (mainline's CS48L32 driver, kernel run 90 on), recorded by the audio HAL ([`audio/StreamInMics.cpp`](audio/StreamInMics.cpp)) with stock's routing, filter and gains: the main microphone for mono, both for stereo. In X10 the codec and the sound card came up, but recordings were empty: the microphones' device port had no profile, so the HAL refused every configuration Android asked of it (it has one now; to be tested). X10's first boot also hung: a comma in the microphones' channel masks, where the AIDL HAL's schema takes a space, aborted the HAL. With an older kernel the built-in microphone records silence |
| Suspend | Works (X10): the tablet suspends with the screen off, as on stock, and wakes on the power key, a double tap, or the charger's checks, with the sensors, Wi-Fi and sound working after; 18 suspends in a boot, and one of about three minutes on battery with no wake. Up to X9 it never did: the dragonboard's suspend blocker held a wakelock from boot. Each resume used to crash the SLPI's sensor process, which kernel run 90 avoids (FastRPC no longer restarts a remote call a suspend interrupted): none in X10 |
| Battery | The fuel gauge works (the kernel's SM5705 driver); AOSP's health HAL reads it, the battery's temperature (from its thermistor, kernel run 73 on), its health (cold, good or overheated, against stock's 0 and 50 degrees, kernel run 74 on) and whether the tablet is plugged in from the MUIC. This device's build of the HAL ([`health`](health)) counts the charge cycles, for apps (`BatteryManager.EXTRA_CYCLE_COUNT`) and `dumpsys battery`: neither the gauge nor stock's kernel counts them. AOSP's Settings has no page for them (its Battery information page is Pixel's). No state of health (capacity left): the gauge doesn't measure it. A wall charger shows as AC (AOSP's HAL ignores the port type, and took X6's for USB), and the charge left comes from kernel run 81 (`charge_counter`, for apps); the framework's power profile has the battery's 7040 mAh. Charging: kernel run 83's charger driver sets stock's input limits, and the battery charged on a PC and on a wall charger (X8), at the bootloader's 500 mA. Kernel run 84 sets stock's charge current too (2.1 A on a wall charger) and follows the battery's temperature as stock does: no charging outside 0 to 50 degrees, 1.2 A below 15, 1.8 A to 4.15 V above 41; the battery's health is then cool or warm, which Android shows as good. X9: 0.9 to 1.27 A on a wall charger; a PC's port, read as a charging port in X8, read as a standard one in X9 (475 mA, stock's limit), where the battery lost charge with the screen on |
| Temperatures | Google's Pixel thermal HAL ([`pixel`](pixel)), configured by [`thermal/thermal_info_config.json`](thermal/thermal_info_config.json): the kernel's thermal zones (the SoC's sensors, the board's thermistors and the battery's), and the skin temperature, estimated from the thermistors with LineageOS's model, which Android throttles by from 41 degrees (stock's thresholds). The display manager caps the brightness then, as stock does. Needs kernel run 73 on: the HAL doesn't start if a zone of its configuration is missing |
| Performance | Google's Pixel power HAL on libperfmgr ([`pixel`](pixel)), configured by [`power/powerhint.json`](power/powerhint.json): the CPU and GPU frequency floors and caps the Pixel 4 (also SM8150) used for touch, app launches, sustained performance and battery saver, and per-thread boosts for hint sessions (ADPF: games, SurfaceFlinger, the UI renderer) |
| Vibrator | This device's vibrator HAL ([`vibrator`](vibrator)), over the kernel's regulator-haptic: on and off, and click effects. The motor is a coin motor at one strength: the HAL plays a short vibration's amplitude as its length (SystemUI's volume steps, at 4 to 20 %, were too strong played in full, X5). Effects are 55 to 80 ms pulses at full strength, shorter for lighter ones, never under 35 ms (X7: all felt). Stock's HAL plays AOSP's effects as 7 to 15 ms pulses, which on this motor weren't felt at all (X9), nor were 30 ms; One UI's own feedback goes through Samsung's extensions instead. Needs kernel run 77 on: before, the kernel drove a linear motor this board doesn't have, and nothing moved (X3) |
| Sensors | Qualcomm's sensor core, on the SLPI: hexagonrpcd ([`hexagonrpc`](hexagonrpc)) serves it its files, from boot. Up to X5, attaching to the sensor domain crashed it, and the SLPI with it: on SM8150 the SLPI's buffers have to be mapped at the address with the session's ID in it, which FastRPC does from kernel run 80 (X6: attached, no fault). The sensors HAL is AOSP's multi-HAL with this device's sub-HAL ([`sensors/hal`](sensors/hal)), a QMI client of the sensor core: the accelerometer (rotating the screen), the light sensor (automatic brightness), the gyroscope, the magnetometer, gravity, linear acceleration, the rotation vectors, significant motion (Doze), the step counter and detector and tilt as Android's sensors, and the sensor core's others (Qualcomm's and Samsung's motion and gesture algorithms) as vendor sensors, `com.qti.sensor.<data type>`. X7: the light sensor drives automatic brightness and the magnetometer works, but there was no accelerometer or gyroscope: the SLPI couldn't read the platform type (`/sys/devices/soc0/hw_platform`, from hexagonrpcd's tree), so it took another set of configurations, generated its registry again and couldn't write it. X8's tree serves it, from a directory that an old build tree can't shadow. The HAL also held boot up for 15 s waiting for the accelerometer (boot took 28 s, 18 s in X6): it now stops waiting once the sensor list stops changing. The sensor core's names had their terminating NUL, which cut the HAL's labels off ("ak0991x" for both magnetometers). X8: the accelerometer, gyroscope and 30 sensors work, and boot takes 19 s again; the screen rotated a quarter turn off, as the sensor core reports in stock's portrait frame: the HAL turns motion into Android's frame. The SLPI's sensor process crashed on a resume and the sensors stayed dead: hexagonrpcd is restarted now, and the HAL finds the sensors again once the sensor core is back. X9: rotation right in all four positions, the compass holding north. The sensor process still crashed on resumes, three times, and the accelerometer never streamed again: the window manager asked for it as the sensor core came back, before it had its sensors, and the core refused. The HAL now streams only once the sensors are back, and asks again when the core refuses |
| Cameras | Not yet. Stock's ISP tuning is decoded, for libcamera's software ISP: black level, AWB, colour correction and lens shading for the three sensors ([`camera`](camera)); the kernel's camera subsystem for SM8150 and two of the three sensor drivers are still to come |

## Partitions

The device launched with Android 9 and has no `super` partition. This tree
keeps the stock layout:

| Partition | Contents |
| --- | --- |
| `boot` | Kernel (`Image-dtb`: the DTBs appended, as the bootloader wants them) and AOSP's first stage ramdisk, boot image header v1 |
| `dtbo` | The kernel's overlay (the bootloader requires one that applies) |
| `system` | erofs: system, with system_ext and product inside |
| `vendor` | erofs, with the kernel modules |
| `cache` | `/metadata` (ext4, formatted on the first boot). It holds the keys of `/data`: never wipe it on its own (a recovery's "Wipe cache"), or `/data` can't be read any more and has to be formatted. Wiping both together, as a factory reset does, is fine |
| `userdata` | `/data` (f2fs, or ext4) |
| `apnhlos` | The stock firmware partition, mounted read-only at `/vendor/firmware_mnt`, as on stock |
| `persist` | Mounted read-only at `/mnt/vendor/persist`, without replaying its journal: the sensors' registry. Never written |
| `sec_efs` | Samsung's `/efs`, mounted the same way at `/mnt/vendor/sec_efs`: the speakers' calibration. Never written |
| `modem`, `modemst1`, `modemst2`, `fsg`, `fsc` | The modem's firmware and file system, read only (rmtfs `-r`): never written |
| `vbmeta` | Must be one with verification disabled |

`system.img` and `vendor.img` are sized to their contents and written raw,
not sparse. The stock partitions have room: `system` is 6.1 GiB and `vendor`
1.3 GiB.

## Building

You need a Linux machine that can build AOSP: about 400 GB of free disk space
and 64 GB of RAM.

1. Get the Android 17 sources, with this repository as
   `device/samsung/gts6lwifi` (an example
   [local manifest](local_manifests/gts6lwifi.xml)):

   ```bash
   mkdir aosp && cd aosp
   repo init -u https://android.googlesource.com/platform/manifest -b android17-release
   mkdir -p .repo/local_manifests
   curl -o .repo/local_manifests/gts6lwifi.xml https://raw.githubusercontent.com/SputnikRocket/AOSP-android_device_samsung_gts6lwifi/main/local_manifests/gts6lwifi.xml
   repo sync -c -j8
   ```

   A tree synced with an earlier version of the manifest also has
   `external/hexagonrpc`: remove it. Its Android.bp files break the build,
   and this repository carries hexagonrpc itself ([`hexagonrpc`](hexagonrpc)).

2. Mesa is upstream's: the local manifest puts Mesa's main branch, at a
   pinned commit, in `vendor/mesa3d`, next to AOSP's `external/mesa3d`
   (Mesa 20.3, which gfxstream and goldfish build from, and which builds no
   driver here), and the build runs Mesa's own Android.mk
   (`vendor/mesa3d/android`): the build refuses Android.mk files under
   `external/` (X8). It needs,
   on the build machine, meson 1.7 or later (Ubuntu's is older: install it
   with pip or pipx, and remove Ubuntu's, as the build puts `/usr/bin` first
   in its `PATH`), ninja, Python's mako, packaging and PyYAML, flex, bison
   and glslangValidator:

   ```bash
   sudo apt install ninja-build python3-mako python3-packaging python3-yaml flex bison glslang-tools
   ```

   ```bash
   pipx install 'meson>=1.7'
   ```

   A tree synced for X8 has upstream Mesa in `external/mesa3d`: update the
   local manifest, move that checkout (and its
   `.repo/projects/external/mesa3d.git`) aside, then run
   `repo sync -c external/mesa3d vendor/mesa3d` to get AOSP's back and
   upstream's in `vendor/mesa3d`.

   To build with the Mesa prebuilts of the Linaro vendor package instead,
   as up to X7, get the package and build with `TARGET_BUILD_MESA=false`:

   ```bash
   ./device/linaro/dragonboard/fetch-vendor-package.sh
   ```

3. Get the kernel. From one run of the
   [kernel's CI](https://github.com/SputnikRocket/linux-android-gts6lwifi/actions)
   (run 68 or later, without the `-diag` suffix), put `Image-dtb` and
   `dtbo.img`, from `gts6lwifi-mainline-kernel-<run>`, in
   `device/samsung/gts6lwifi-kernel/`, and the modules this device loads,
   from `gts6lwifi-mainline-modules-<run>` of the **same run**, in its
   `modules/` directory. The modules only load into the kernel they were
   built with.

   ```bash
   mkdir -p device/samsung/gts6lwifi-kernel/modules /tmp/gts6lwifi-modules
   tar -xzf modules-*.tar.gz -C /tmp/gts6lwifi-modules
   for m in qcom_pil_info qcom_common qcom_q6v5 qcom_q6v5_pas libarc4 cfg80211 mac80211 ath ath10k_core ath10k_snoc btqca hci_uart venus-core venus-dec venus-enc qcom-camss; do
     find /tmp/gts6lwifi-modules -name "$m.ko" -exec cp {} device/samsung/gts6lwifi-kernel/modules/ \;
   done
   ```

   They are the drivers that load firmware from `/vendor`, and the camera
   subsystem, which loads after the video codec (see
   [How it starts](#how-it-starts)); `BoardConfig.mk` lists them, and the
   build warns if one is missing. To use another directory, set
   `TARGET_KERNEL_DIR`.

4. Copy Samsung's firmware for the modem (which runs the WLAN firmware),
   Wi-Fi and Bluetooth from the tablet's own stock partitions; it can't be
   shared, so it isn't in this repository. You need an image of the stock
   `vendor` partition, taken before this build replaced it (a TWRP backup,
   or `dd` while the stock system runs), and one of the `modem` partition,
   which this build leaves alone, so take it any time with adb as root:

   ```bash
   adb exec-out dd if=/dev/block/by-name/modem > modem.img
   ```

   Then, with `debugfs` (e2fsprogs) and `mcopy` (mtools) installed, or with
   directories holding the two partitions' contents instead of images:

   ```bash
   ./device/samsung/gts6lwifi/extract-files.sh stock-vendor.img modem.img
   ```

   It writes `vendor/samsung/gts6lwifi` (see
   [proprietary-files.txt](proprietary-files.txt)), about 90 MB. Without it
   the build warns, and has no modem, Wi-Fi or Bluetooth.

5. Let adb in without the screen: adb asks to trust a computer on the
   tablet's screen. Put the `adbkey.pub` of each computer you will use (on
   Windows `%UserProfile%\.android\adbkey.pub`, elsewhere
   `~/.android/adbkey.pub`) into `device/samsung/gts6lwifi-local/adb_keys`,
   one per line; the build trusts them (`PRODUCT_ADB_KEYS`). That directory
   is not part of this repository.

6. Build:

   ```bash
   source build/envsetup.sh
   lunch gts6lwifi-cp2a-userdebug
   m
   ```

   `cp2a` is the Android 17 release configuration. With `trunk_staging`, the
   same sources build a development platform (`PLATFORM_VERSION=Baklava`).

   Soong's analysis of the whole tree alone needs about 32 GB of memory; with
   less, it gets killed (`soong bootstrap failed with: exit status 143`). On
   WSL2, which by default gets half of the PC's memory, raise the limit in
   `%UserProfile%\.wslconfig` (for example `memory=48GB` and `swap=32GB`
   under `[wsl2]`), then run `wsl --shutdown` and start the build again.

   The images are in `out/target/product/gts6lwifi/`: `boot.img`,
   `dtbo.img`, `system.img` and `vendor.img`.

## Installing

The bootloader must be unlocked (OEM unlock), and `vbmeta` must have
verification disabled: with it on, the bootloader hands the kernel a verity
table only Samsung's kernel understands. Make one with AOSP's `avbtool`,
and write it to `vbmeta` once, as the images below (add `vbmeta` to the
list in step 2):

```bash
avbtool make_vbmeta_image --flags 2 --padding_size 4096 --output vbmeta.img
```

Then, from TWRP:

1. Samsung's own boot images end with a `SEANDROIDENFORCE` trailer; AOSP's
   `mkbootimg` doesn't write one. Add it to be safe (the bootloader ignores
   what follows the image, apart from this):

   ```bash
   printf SEANDROIDENFORCE >> out/target/product/gts6lwifi/boot.img
   ```

   Then copy the images to the microSD card (TWRP's `/tmp` is in RAM, too
   small for `system.img`):

   ```bash
   adb shell mkdir -p /external_sd/aosp
   ```

   ```bash
   adb push boot.img dtbo.img system.img vendor.img /external_sd/aosp/
   ```

2. Write them:

   ```bash
   adb shell 'cd /external_sd/aosp && for p in boot dtbo system vendor; do dd if=$p.img of=/dev/block/by-name/$p bs=4M || exit 1; done; sync'
   ```

3. Blank `userdata` and `cache` (the metadata partition). The stock data is
   encrypted with keys AOSP does not have, and with metadata encryption
   Android has to format `/data` itself on the first boot; it does so only
   when it finds no file system there. TWRP's Format Data is not enough: it
   leaves an ext4 that Android then cannot open. If `umount /data` fails,
   untick Data under Mount first.

   ```bash
   adb shell 'umount /data; umount /cache; for p in userdata cache; do dd if=/dev/zero of=/dev/block/by-name/$p bs=1M count=64 || exit 1; done; sync'
   ```

4. Reboot. The first boot takes longer: it formats `/metadata` and `/data`.
   To go back to stock, flash the stock firmware with Odin.

A new kernel needs a new `boot.img` and `dtbo.img`, and a new `vendor.img`
for its modules: build again with the files from the new run.

## How it starts

* **First stage** (the ramdisk) mounts `system`, `vendor` and `/metadata`,
  by `/dev/block/by-name` (the kernel command line names the boot device,
  `soc@0/1d84000.ufshc`).
* **`on fs`** mounts the rest of the fstab, the firmware partition
  (`apnhlos`) included. `/vendor/firmware/qcom/sm8150/samsung/gts6lwifi`
  is a link to its `image/` directory.
* **`on post-fs`** loads the kernel modules, the drivers that load firmware
  from `/vendor/firmware` (`firmware_class.path`) when they probe; built
  in, they would probe before it is mounted:
  * `qcom_q6v5_pas`, the remote processors' loader, which starts the ADSP,
    CDSP and SLPI at once;
  * the Wi-Fi stack: cfg80211 reads `regulatory.db` as it loads, ath10k
    its firmware description and board data;
  * `hci_uart`: hci_qca loads the Bluetooth firmware on its first setup;
  * `venus-dec` and `venus-enc`, the video codec, which loads its firmware
    as it probes;
  * then `qcom-camss`, the camera subsystem, which loads no firmware but
    comes after Venus so that Venus gets `/dev/video0` and `1`: Android's
    V4L2 codecs (v4l2_codec2) only look for theirs among `/dev/video0`
    to `9`, and built in, the camera subsystem took `/dev/video0` to `15`
    (X12).
* **`on post-fs-data`** starts rmtfs, which serves the modem its file
  system (read-only) and starts it, and tqftpserv, which serves the modem
  its configuration and the WLAN firmware. The modem then starts the WLAN
  firmware, and ath10k brings `wlan0` up.
* At boot, `set_bdaddr.sh` gives the Bluetooth controller, which has no
  address of its own, a random static address derived from the serial
  number: the same at every boot.
* The kernel command line has `reboot=warm`: the bootloader acts on a
  restart reason (recovery, bootloader) only after a warm reset.

## Firmware

| File under `/vendor/firmware` | From |
| --- | --- |
| `qcom/a630_sqe.fw`, `qcom/a640_gmu.bin` | linux-firmware, in [`firmware/`](firmware) (with its license): the GPU's |
| `qcom/sm8150/samsung/gts6lwifi/*` | The device's firmware partition: a link to `/vendor/firmware_mnt/image`. The ADSP, CDSP and SLPI firmware, the GPU's zap shader (`a640_zap.mdt`, `.b00` to `.b02`) and the video codec's (`venus.mdt`), signed for the device |
| `qcom/sm8150/samsung/gts6lwifi-modem/*` | The modem's firmware, from the stock `modem` partition's `image/`, and `wlanmdsp.mbn`, the WLAN firmware the modem runs, from the stock vendor partition: the modem fetches it through tqftpserv, which only looks next to the modem's firmware (`extract-files.sh`) |
| `ath10k/WCN3990/hw1.0/firmware-5.bin` | linux-firmware, in [`firmware/`](firmware) (with its license): ath10k's description of the WLAN firmware |
| `ath10k/WCN3990/hw1.0/board.bin` | Samsung's `bdwlan.bin`, from the stock vendor partition (`extract-files.sh`): the board's WLAN RF data, for which linux-firmware's `board-2.bin` has no entry |
| `qca/crbtfw21.tlv`, `qca/crnv21.bin` | Samsung's, from the stock vendor partition (`extract-files.sh`): the Bluetooth firmware and its NVM |
| `cirrus/cs35l41-dsp1-spk-prot-samsung-gts6lwifi.wmfw`, `.bin` | Samsung's `cs35l41-dsp1-spk-prot.wmfw` and `.bin`, from the stock vendor partition (`extract-files.sh`): Cirrus's speaker protection for the amplifiers' DSPs, and its tuning for these speakers, named after the amplifiers' subsystem ID |
| `qcom/sm8150/samsung/gts6lwifi-sensors/*` | Samsung's sensor configuration (`/vendor/etc/sensors`), from the stock vendor partition (`extract-files.sh`): hexagonrpcd serves it the SLPI, with the registry stock generated from it, on the persist partition (mounted read-only) |
| `regulatory.db` | [wireless-regdb](https://git.kernel.org/pub/scm/linux/kernel/git/wens/wireless-regdb.git), in [`firmware/`](firmware) (with its license): the regulatory database for cfg80211 |

The rest of the stock vendor partition's `/vendor/firmware` isn't used:

* `a630_sqe.fw`, Qualcomm's downstream build of the GPU's microcode: the
  build is linux-firmware's, which mainline's GPU driver is tested with
  (`a640_gmu.bin` is the same in both). `a612_rgmu.bin`, `a618_gmu.bin` and
  `a630_gmu.bin` are other GPUs'.
* `ipa_fws.*` and `ipa_uc.*`, the IP accelerator's, for the modem's data,
  which this Wi-Fi only tablet doesn't use; mainline's IPA driver doesn't
  support SM8150's either.
* `CAMERA_ICP.elf`, the camera subsystem's image processor, which mainline's
  camera drivers don't use.
* `cs48l32-dsp1-ctrl.wmfw` and `.bin`, the microphone codec's (CS48L33)
  voice control firmware, for wake words: recording doesn't need it.
* `cs35l41-dsp1-spk-prot-calib.bin`, the speaker protection's tuning for
  measuring the speakers at the factory: their measurements are on the EFS
  partition.
* In `wlan/qca_cld/`, besides `bdwlan.bin`: Qualcomm's downstream Wi-Fi
  driver's settings and regulatory database, and other boards' RF data.
* `Data.msc` and `dax_param.bin`: data for stock's own software.

## Audio

The tablet has four speakers, at the corners of its short edges, each with a
CS35L41 amplifier on the secondary TDM interface. The kernel's sound card
has a channel for each. Android plays stereo: this device's primary module
for AOSP's audio HAL ([`audio`](audio)) maps it onto the four speakers as
the screen is turned, the two on the left of the screen playing the left
channel. Android reports the screen's rotation to the HAL
(`ro.audio.monitorRotation`). Samsung's software does the same, in a
post-processing module on the ADSP that mainline's audio drivers can't load.

The HAL is AOSP's service (`hardware/interfaces/audio/aidl/default`) with
that module in place of AOSP's primary one, installed in `/vendor`: it runs
in place of the core service of AOSP's audio APEX, which provides the
effects. The Bluetooth and remote submix modules are AOSP's.

Samsung names the amplifiers for the portrait tablet, front (bottom) and
rear, left and right; turned to the landscape screen, FL is at the bottom
right, FR the top right, RL the bottom left and RR the top left, as the
calibration files' suffixes say ([`SpeakerRouting.cpp`](audio/SpeakerRouting.cpp)).
The tablet agrees: on X4 and X5, when only FL and RL played (RL with FR's
channel), FL's channel came from the bottom right and FR's from the bottom
left, in each rotation (X4's remap, read from that, is undone). `atest
gts6lwifi_speaker_routing_test` checks the routing for each rotation.

The amplifiers' DSPs run Cirrus's speaker protection, as on stock: from a
model of each speaker, it limits how hot the speaker gets and how far its
cone moves. The firmware and its tuning are stock's (see
[Firmware](#firmware)); the HAL ([`SpeakerAmps.h`](audio/SpeakerAmps.h))
preloads it on the DSPs when it starts, routes the speakers through them from
the next stream on, and writes each speaker's calibration to the firmware
each time a stream starts, as stock does: the speaker's resistance and the
temperature it was measured at, by Samsung's factory, on the EFS partition
(`cirrus/rdc_cal*` and `temp_cal`), with stock's defaults if they are
missing. With the protection, the amplifiers play at stock's gain (17.5 dB,
`Analog PCM Volume` 17), which its tuning goes with. At each standby the
HAL logs each speaker's protection status (its state, the calibration's,
the highest temperature and excursion, and how often the firmware went
over its limits or muted the speaker). Without the firmware (no
`extract-files.sh`, or a kernel before run 75), the amplifiers play
unprotected, at their default gain, 17 dB lower: the HAL's log says so ("no
speaker protection").

The HAL gives the amplifiers stock's other settings too, from its mixer
paths: 0 dB of digital volume (`Digital PCM Volume` 817), a 0.5 ms ramp on
volume changes (`PCM Soft Ramp`), and the brownout protection (`VPBR`
controls, from kernel run 82), which turns their volume down while their
supply is below 2.687 V.

The ADSP's route from Android's stream to the speakers' TDM port is the HAL's
too (`SEC_TDM_RX_0 Audio Mixer MultiMedia1`), set before each stream.

Media on the speakers has stock's volume steps
([`audio_policy_volumes.xml`](audio/audio_policy_volumes.xml)), from
Samsung's volume table for them (`ro.vendor.audio.soundbooster.volume_table`):
from -43 dB at step 1 to 0 dB at step 15. The low steps are 6 to 10 dB
louder than AOSP's (-34 dB at step 3, where AOSP's is -40 dB); from step 9
(-15 dB) up, they are within 2.5 dB of AOSP's. The other streams and
devices have AOSP's steps, as on LineageOS.

### Speaker tuning

Stock tunes the speakers with Samsung's Sound Booster, an effect in front of
them that equalizes each speaker and, for media, compresses more as the
volume rises: what keeps the top volume steps loud and clean. The HAL applies
the same tuning, in its own processing
([`SpeakerDsp.cpp`](audio/SpeakerDsp.cpp)), written from a static analysis
of stock's engine (`lib_SoundBooster_ver_Quad_1000.so`, never run): its
structure, curves, detectors and timing, and the tuning it is given for this
tablet, which is in [`SpeakerTuning.cpp`](audio/SpeakerTuning.cpp). Nothing
of Samsung's is needed on the tablet for it. For each speaker, after the
routing, in stock's order:

* its equalizer: eight peaking filters, measured for each speaker;
* a high-pass filter at 75 Hz (Butterworth, 4th order, before the bands and
  again after them);
* a slow boost of quiet passages (up to 3 dB, from the peak over the last
  second);
* twelve bands' dynamics, on 512-point spectra (10.7 ms frames, every
  5.3 ms): a gain at low levels and a level at full scale for each band,
  from crossovers at 175, 376, 800 Hz (stock's low filter bank), then 655,
  900, 1250, 1750, 3000, 5000, 7000, 9000 and 11000 Hz (its spectral bands);
* a full-band RMS compressor (at the top step: 2 dB of gain at low levels,
  -4 dB at full scale), and a peak limiter at full scale, with a 5.3 ms
  lookahead.

The dynamics follow the volume step: AudioFlinger gives the HAL each track's
volume in the stream's metadata, and the step is the loudest track's, by
stock's volume table. At steps 1 and 2 the bands do nothing; from step 3
they hold loud sounds down, more at each step, and from step 4 they also
lift quiet ones a little: at step 15, a full-scale tone comes out of most bands 12 to 16 dB
down, of the top three 7 dB down. The processing delays the speakers by 16 ms
(768 frames, in the latency and the position the HAL reports), and takes
about 3 % of a core for the four. `atest gts6lwifi_speaker_dsp_test` checks
the filters, the curves, the bands and the limiter.

Where the analysis left a choice, it is ours: the spectral bands' overlap (a
third of an octave each side of a crossover), and stock's low bands, which
it splits with IIR filters, done on the same spectra.

## GSI

Everything for this hardware is on the vendor partition, so that a generic
system image can replace `system`:

* the HALs: drm_hwcomposer and minigbm, Mesa (EGL, GLES, Vulkan), audio,
  the default Wi-Fi and Bluetooth HALs, KeyMint and Gatekeeper (software),
  health, power and thermal;
* wpa_supplicant and hostapd, rmtfs, tqftpserv, the firmware and the kernel
  modules;
* the init scripts, the fstab, ueventd's rules and the SELinux policy
  (Treble compliant: no `coredomain`, no labels on system files);
* the framework's and the Wi-Fi service's settings, as runtime resource
  overlays on `/vendor/overlay`, and the properties (display density,
  graphics, Wi-Fi interfaces, Bluetooth profiles) in `vendor/build.prop`.

A GSI has not been tried on the tablet yet. It has to fit the 6.1 GiB
`system` partition and be written raw, as `system.img` above.

[HALS.md](HALS.md) lists the stock vendor partition's HALs, what they
depended on, and the AIDL HALs that replace them here.

## Known issues

* **Protected deauthentication**: the WLAN firmware crashes
  (`cmnos_thread.c:4005`) about 10 ms after it is given a protected
  deauthentication frame: when the station leaves an access point with PMF
  (X10: 9 disconnects of 10, from a WPA3 access point), and when a WPA3
  hotspot stops. ath10k restarts it and Wi-Fi comes back, but a hotspot
  started at that moment fails, and has to be started again. This tree's
  next kernel sends such frames as Qualcomm's driver does (the CCMP header
  left for the firmware to fill, the MIC's room mapped): to be tested. The
  kernel's README has the details.
* **Charging screen**: with the normal kernel it froze on the white bars at
  every try in X9 and X10 (Power and Volume Down to get out); with the
  diagnostics kernel it never did. Not understood yet.
* **5 GHz hotspot**: Android needs a country for it, which a tablet without
  telephony only has from the access points around: right after the
  station stops, it may have none. The library tells Android which channels
  allow an access point under the current regulatory domain (none on
  5 GHz without a country), so that a hotspot on "2.4 and 5 GHz" falls back
  to 2.4 GHz rather than failing; and its 5 GHz channels leave out 165,
  where hostapd can't set up a 40 MHz channel. On X4 it came up once on
  2.4 GHz and once on 5 GHz (channel 40), and a phone joined both times.
  wpa_supplicant's driver command library
  ([`wifi/wpa_supplicant_8_lib`](wifi/wpa_supplicant_8_lib)) passes
  Android's country on to the driver.
* **Modem restarts**: at many boots the modem restarted every 40 s, and the
  WLAN firmware only came up after the last restart. The cause was the
  kernel's QRTR, which dropped the announcement of rmtfs to the modem
  (the kernel's README has the details): fixed from kernel run 77, with
  no restart on X4's three boots, and Wi-Fi up by itself each time.
* **Bluetooth** can't wake the tablet from suspend: the UART's wakeup
  interrupt kept Bluetooth from starting at boot.
* No cameras or S Pen: no drivers yet.

## Diagnostic builds

For a kernel that doesn't boot: run the kernel's CI with `diagnostics`, and
add the boot diagnostics' options to `BOARD_KERNEL_CMDLINE` (at most 511
bytes in all):

```
gts6lwifi_diag.save_every=15 gts6lwifi_diag.reboot_after=60
```

The kernel then saves its log to the `debug` partition every 15 s, and
restarts into TWRP 60 s into the boot, where the log can be read; the
kernel's README says how.
