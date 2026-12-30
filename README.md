# Samsung Galaxy Tab S6 Wi-Fi (SM-T860, gts6lwifi): AOSP device configuration

AOSP device configuration (`device/samsung/gts6lwifi`) for Android 17 QPR2
(`android-17.0.0_r2`). It runs on the
[android18-7.3 kernel port](https://github.com/SputnikRocket/linux-android-gts6lwifi)
with mainline graphics: upstream Mesa's freedreno (OpenGL ES 3.2) and turnip
(Vulkan 1.3), drm_hwcomposer and minigbm. That is how AOSP's own Qualcomm
board, db845c (`device/linaro/dragonboard`), runs android-mainline, and this
tree reuses its graphics configuration, its Qualcomm userspace helpers and
their SELinux policy.

Everything for this hardware is on the vendor partition (see [GSI](#gsi)).

## Status

**Bring-up.** The tablet boots Android 17. SELinux enforces its policy (see
[Security](#security)). Each feature's history, commit by commit, is in [bringup-notes](bringup-notes/README.md),
and the kernel tree has its own.

| Area | State | Notes |
| --- | --- | --- |
| Storage (UFS, microSD, USB) | Works. MicroSD cards and USB sticks can be FAT or exFAT (exFAT and USB sticks: to be tested). `/data` is encrypted by the UFS controller's inline crypto engine (ICE), as on stock; the microSD card, adoptable, is encrypted in software as it has none (AES-256-XTS and AES-256-CTS, v2 policies). `/data` needs the features Android formats it with (project quotas, extended attributes, case folding, compression): see [Installing](#installing) | [storage](bringup-notes/storage.md) |
| USB (adb, MTP) and USB-C | Device and host (OTG, USB DACs), USB 3, fast charging (see Battery), DisplayPort out with the plug both ways, and the display's speakers, through a USB HAL (`usb/`) over the kernel's Type-C port. The HAL also turns USB data off when Android asks for it (a device policy, or Advanced Protection), tells of moisture in the connector, can stop the tablet from drawing power from the port, and shows the charger's power profiles, DisplayPort's state and the devices plugged in (`dumpsys usb`; all untested). A USB gadget HAL ([`usb/gadget`](usb/gadget)) picks what the tablet is to a computer: files, photos, MIDI, tethering, a webcam (with AOSP's DeviceAsWebcam) or, for accessories, Android's accessory mode (with a [patch](patches/README.md)), each with adb (tested in a virtual machine only). USB headphones and DACs play through AOSP's USB audio module (to be tested: Android 17 refused the module until it was declared). USB tethering is over NCM, as the kernel has no RNDIS. A display on USB-C mirrors the tablet, or is a desktop of its own (Settings, Connected devices, External display). Role swaps need a USB PD partner: with a PC, "USB controlled by" can't switch, as on stock | [USB-C and DisplayPort](bringup-notes/usb-c-and-displayport.md) |
| Display (AMSA05RB06) | Works, through drm_hwcomposer, which also sets the brightness. Up to 60 frames per second, or 30 when the tablet is critically hot (45 degrees at the skin). Apps open full screen, and can go into windows from the handle at their top or from Recents. Brightness is stock's: Samsung's 256 levels, stock's nits, default, thermal limits and automatic brightness curve, and the high brightness mode in bright light, up to 500 nits, or at full brightness with Settings, Display, Sunlight boost. Colour modes (Settings, Display, Colors): Natural and Boosted (sRGB) and Saturated (the panel's native gamut, stock's Vivid). Wide-gamut content shows in Display P3, and HDR (HDR10 and HLG) tone-mapped to the panel's range, up to 500 nits and up to four times as bright as the interface; HDR10+ plays as HDR10 | [display](bringup-notes/display.md) |
| GPU (Adreno 640) | Works: upstream Mesa's main branch, built with the tree. The interface is drawn with Vulkan, so that the display controller can compose apps in portrait, too; the home screen there still takes the GPU, as its wallpaper has to be rotated | [GPU](bringup-notes/gpu.md) |
| Touchscreen | Works, double tap to wake included, and stock's game mode (faster reports) while a game is in front. To be tested: touches through gloves (Settings, Display, Touch sensitivity), less noise beside a monitor, and a single tap that shows the lock screen (off until turned on in Settings). After most boots it sensed nothing until the screen had been off and on: the kernel now sends the panel's setting for it again once the panel is on, and it has worked after each boot since | [touchscreen](bringup-notes/touchscreen.md) |
| Wi-Fi (WCN3998) | Station (Passpoint included), hotspot (2.4 and 5 GHz, WPA3, also while connected) and Wi-Fi Direct, through wpa_supplicant and hostapd over nl80211, with AOSP's Wi-Fi HAL and this device's library for it, which also keeps the tablet connected while it sleeps (wake on WLAN: for its own traffic, a disconnection or a magic packet), and has the WLAN firmware look for known networks and filter packets by itself. Apps can measure the distance to access points with 802.11mc (Wi-Fi RTT, to be tested), and find devices nearby and exchange messages with them (Wi-Fi Aware, to be tested; no data connections yet). See [Known issues](#known-issues) | [Wi-Fi](bringup-notes/wifi.md) |
| Bluetooth (WCN3998) | Works, A2DP included: the default Bluetooth HAL over the kernel's HCI user channel. Music in SBC, AAC, Opus, aptX, aptX HD, aptX Low Latency, aptX Adaptive, Samsung's SSC, LDAC or LHDC 5, and as a Bluetooth speaker for other devices, if turned on (see [Audio](#audio)). To be tested: the speaker, Dual Audio, calls and recording with a headset, aptX Low Latency, aptX Adaptive, SSC, and the controller's data waking the tablet from suspend | [Bluetooth](bringup-notes/bluetooth.md) |
| Speakers (four CS35L41) | Stereo on all four, following the screen's rotation, with stock's speaker protection, calibration, volume steps and Sound Booster tuning, on a fast output for low-latency apps and a deep buffer one for media (see [Audio](#audio)). Sound with more channels (4.0 to 7.1.4) plays unmixed, each speaker its own part of it, with the same tuning. Compressed offload is for a display's speakers only: on the tablet's, it would skip their routing and tuning. A surround sound of the HAL's own, for media, on the four speakers with a channel each and for Bluetooth, turned on in Settings | [audio](bringup-notes/audio.md) |
| Microphones (CS48L33) | Work: the main microphone for mono, both for stereo, with stock's routing, filter and gains. To be tested: recording in high resolution (24 bits, 96 kHz), which stock didn't have; stock's processing for recordings, which lifts quiet sound and lowers wind and hiss; and hotwords, which the codec listens for while the tablet sleeps, for an app that brings a model | [audio](bringup-notes/audio.md) |
| Video codecs (Venus) | The hardware decoders (H.264, HEVC, VP8, VP9) and encoders (H.264, HEVC, VP8), through v4l2_codec2, with stock's limits, ahead of the software ones; the GPU converts screen recordings' RGB for the encoders ([`Encoder.h`](media/Encoder.h)), or the CPU if it can't. H.264, HEVC, VP8 and VP9 play, with seeking, HEVC at up to 2160p60, and screen recording works. The encoder's firmware lists no RGB input. At the full size, the GPU takes 3.3 ms for a picture, and a recording has 59 to 60 frames per second, with the codecs' service at 63 % of a core instead of 97 % with the CPU's conversion; in desktop mode, where the GPU composes the windows as well, 52 to 53 (`gts6lwifi_gpu_converter_test` checks the result, and says how long it takes). To be tested: 10-bit HEVC (Main 10, HDR10) and VP9 (profile 2) in P010, BT.709 colours for recordings above 720x576, the decoder's clock by the video's frame rate, MPEG-2 in software (it hangs Venus), decoding with a low latency, and the HEVC encoder, with 10 bits per sample for HDR10 and HLG as well, and the decoder's compressed pictures, which are off until then ([`device.mk`](device.mk)) (all but the colours need [`patches/`](patches)) | [video codecs](bringup-notes/video-codecs.md) |
| Cameras | The three cameras, with autofocus on the rear one, over libcamera and its software ISP on the GPU, with stock's decoded tuning and the modules' factory calibration, tap to focus, manual controls, raw photos, 4K video and video stabilisation (see [the HAL](camera/hal/README.md)). On the tablet, the front and ultra wide ones give pictures, the main rear one not yet. Needs libcamera's checkout ([setup](camera/libcamera/README.md#setup)) | [cameras](bringup-notes/cameras.md) |
| Sensors | Accelerometer, gyroscope, magnetometer, light, and the sensor core's virtual sensors, through this device's sensors sub-HAL and hexagonrpcd, with batching in the sensor core, direct channels for apps, and the lift gesture as Android's Lift to wake (off until turned on in Settings). To be tested: rest and motion detection, the light's colour temperature, by which the screen's white can follow the light (Settings, Display), and the sensors of Bluetooth and USB devices, such as head trackers. The two grip sensors, as vendor sensors, through a sub-HAL of their own (to be tested) | [sensors](bringup-notes/sensors.md) |
| Battery | Level, temperature, health (the measured capacity's share of the design's), charge left and charge cycles, through AOSP's health HAL with a cycle counter, and the time to full from stock's charging curve; stock's charge currents, temperature limits and ageing compensation (a lower full voltage as the cycles add up). Fast charging as stock: Samsung AFC and Quick Charge 2.0 at 9 V, and a USB Type-C or Power Delivery charger's current, up to 15 W, less when the tablet or the charger is hot, or the tablet warm with its screen on. A charging dock on the pogo pins, at 1.5 A. Settings, Battery, Protect battery charges to 85%, as stock's battery protection | [battery and charging](bringup-notes/battery-and-charging.md) |
| Suspend, Doze | Works: the tablet suspends with the screen off, and wakes on the power key, a double tap, or the charger's checks. Doze holds apps' background work to maintenance windows, as on stock | [power and thermal](bringup-notes/power-and-thermal.md) |
| Temperatures, performance | Google's Pixel thermal HAL and power HAL (libperfmgr), configured for this tablet: stock's touch, app launch, screen rotation, storage and game loading boosts, CPU headroom for games, sustained and fixed performance modes, and slower CPU and GPU from 38 degrees at the skin, with stock's own limits for games. | [power and thermal](bringup-notes/power-and-thermal.md) |
| Interface | AOSP's for a tablet: Settings in two panes, Wallpaper & style (colours, the lock screen's clock and shortcuts), blurred backgrounds, Night Light and Extra dim, up to four users and a guest, widgets on the lock screen, a notification lights the screen for some seconds, and desktop windows, which Developer options can make the default ("Enable desktop mode for primary display": the taskbar stays on the home screen, and apps open in windows). No always-on display: it would keep the tablet from suspending | [display](bringup-notes/display.md) |
| Vibrator | This device's HAL, over the kernel's regulator-haptic: effects as pulses the coin motor can play | [vibrator](bringup-notes/vibrator.md) |
| Keys and cover | Work; the cover puts the tablet to sleep and wakes it. The keyboard cover (EF-DT860), with its touchpad and its keys for DeX, the on-screen keyboard and the touchpad, is written, to be tested | [keys and cover](bringup-notes/keys-and-cover.md) |
| KeyMint, Gatekeeper | Software implementations: the mainline kernel has no Qualcomm TEE (qseecom) driver (see [Security](#security)) | |
| S Pen (Wacom W9021) | To be tested: position, pressure, tilt, hovering and the side button, through the kernel's input driver; notes and a double tap on the dark screen; the button and its gestures in the air, over Bluetooth, with a page in Settings; and whether the pen is on the back, its battery, button and movement as sensors | [S Pen](bringup-notes/s-pen.md) |
| Location (GNSS) | To be tested: positions, satellites, NMEA, raw measurements (with full tracking, and the satellites' positions), a low power mode, up to 10 reports per second, geofences, batches and a satellite blocklist from the modem's GNSS engine, through this device's HAL, with predicted orbits from Qualcomm's servers for a faster first fix | [location](bringup-notes/location.md) |
| Fingerprint | Not yet | |

## Partitions

The device launched with Android 9 and has no `super` partition. This tree
leaves the tablet's partition table as it is, and makes one out of the stock
`system` and `vendor` partitions: a table at the start of `system` says where
the [logical partitions](#the-super-partition) are.

| Partition | Contents |
| --- | --- |
| `boot` | Kernel (`Image-dtb`: the DTBs appended, as the bootloader wants them) and AOSP's first stage ramdisk, boot image header v1 |
| `dtbo` | The kernel's overlay (the bootloader requires one that applies) |
| `system` | The table of the logical partitions, then the partitions: `system` (erofs, with system_ext and product inside) and `vendor` (erofs, with the kernel modules) |
| `vendor` | Part of the same space, not used yet: the logical partitions fit into `system` |
| `cache` | `/metadata` (ext4, formatted on the first boot). It holds the keys of `/data`: never wipe it on its own (a recovery's "Wipe cache"), or `/data` can't be read any more and has to be formatted. Wiping both together, as a factory reset does, is fine |
| `userdata` | `/data` (f2fs, or ext4) |
| `apnhlos` | The stock firmware partition, mounted read-only at `/vendor/firmware_mnt`, as on stock |
| `persist` | Mounted read-only at `/mnt/vendor/persist`, without replaying its journal: the sensors' registry. Never written |
| `sec_efs` | Samsung's `/efs`, mounted the same way at `/mnt/vendor/sec_efs`: the speakers' calibration. Never written |
| `efs` | Stock's `/mnt/vendor/efs`, mounted the same way at the same place: the factory's Bluetooth and Wi-Fi addresses. Never written |
| `modem`, `modemst1`, `modemst2`, `fsg`, `fsc` | The modem's firmware and file system, read only (rmtfs `-r`): never written |
| `vbmeta` | Must be one with verification disabled. Only read when a [dynamic system update](#trying-a-gsi-first-dsu) starts |

The logical partitions are sized to their contents. `super_system.img` holds
the table and both of them, to be written raw to the stock `system`
partition.

## Building

You need a Linux machine that can build AOSP: about 400 GB of free disk space
and 64 GB of RAM.

1. Get the Android 17 sources, with this repository as
   `device/samsung/gts6lwifi` (an example
   [local manifest](local_manifests/gts6lwifi.xml)):

   ```bash
   mkdir aosp && cd aosp
   repo init -u https://android.googlesource.com/platform/manifest -b android-17.0.0_r2
   mkdir -p .repo/local_manifests
   curl -o .repo/local_manifests/gts6lwifi.xml https://raw.githubusercontent.com/SputnikRocket/AOSP-android_device_samsung_gts6lwifi/main/local_manifests/gts6lwifi.xml
   repo sync -c -j8
   device/samsung/gts6lwifi/patches/apply.sh
   ```

   The last command, to run after every `repo sync`, applies what this tablet
   needs in AOSP itself ([`patches`](patches/README.md)): Android 17 supports
   kernels up to 6.18, and doesn't start on 7.3 without. The others are about
   the GPU's and the CPU's load. The build stops if a patch is missing.

   hexagonrpc is in this repository ([`hexagonrpc`](hexagonrpc)): a tree
   that also has `external/hexagonrpc` doesn't build, so remove that.

2. Mesa is upstream's: the local manifest puts Mesa's main branch, at a
   pinned commit, in `vendor/mesa3d`, and the build runs Mesa's own
   Android.mk (`vendor/mesa3d/android`). AOSP's `external/mesa3d` has turnip
   as well, but no freedreno. As two modules can't have the same name, the
   local manifest puts a file named `.find-ignore` next to that turnip, and
   the build leaves it out. Mesa needs, on the build machine, meson 1.7 or
   later (Ubuntu's is older: install it with pip or pipx, and remove Ubuntu's,
   as the build puts `/usr/bin` first in its `PATH`), ninja, Python's mako,
   packaging and PyYAML, flex, bison and glslangValidator:

   ```bash
   sudo apt install ninja-build python3-mako python3-packaging python3-yaml flex bison glslang-tools
   ```

   ```bash
   pipx install 'meson>=1.7'
   ```

   `TARGET_BUILD_MESA=false` uses the Mesa prebuilts of the Linaro vendor
   package instead, which `./device/linaro/dragonboard/fetch-vendor-package.sh`
   gets.

3. Get the kernel. From one run of the
   [kernel's CI](https://github.com/SputnikRocket/linux-android-gts6lwifi/actions)
   (a recent one, without the `-diag` suffix), put `Image-dtb` and
   `dtbo.img`, from `gts6lwifi-mainline-kernel-<run>`, in
   `device/samsung/gts6lwifi-kernel/`, and the modules this device loads,
   from `gts6lwifi-mainline-modules-<run>` of the **same run**, in its
   `modules/` directory. The modules only load into the kernel they were
   built with.

   ```bash
   mkdir -p device/samsung/gts6lwifi-kernel/modules /tmp/gts6lwifi-modules
   tar -xzf modules-*.tar.gz -C /tmp/gts6lwifi-modules
   for m in qcom_pil_info qcom_common qcom_q6v5 qcom_q6v5_pas libarc4 cfg80211 mac80211 ath ath10k_core ath10k_snoc btqca hci_uart matrix-keymap samsung-ef-dt860 venus-core venus-dec venus-enc qcom-camss; do
     find /tmp/gts6lwifi-modules -name "$m.ko" -exec cp {} device/samsung/gts6lwifi-kernel/modules/ \;
   done
   ```

   `BoardConfig.mk` lists them, and the build warns if one is missing (see
   [How it starts](#how-it-starts) for why each is a module). To use
   another directory, set `TARGET_KERNEL_DIR`.

4. Copy Samsung's firmware for the modem (which runs the WLAN firmware),
   Wi-Fi, Bluetooth, the speakers and the sensors from the tablet's own stock
   partitions; it can't be shared, so it isn't in this repository. You need
   an image of the stock `vendor` partition, taken before this build
   replaced it (a TWRP backup, or `dd` while the stock system runs), and one
   of the `modem` partition, which this build leaves alone, so take it any
   time with adb as root:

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
   the build warns, and has no modem, Wi-Fi, Bluetooth, sensors or speaker
   protection.

5. Let adb in without the screen: adb asks to trust a computer on the
   tablet's screen. Put the `adbkey.pub` of each computer you will use (on
   Windows `%UserProfile%\.android\adbkey.pub`, elsewhere
   `~/.android/adbkey.pub`) into `device/samsung/gts6lwifi-local/adb_keys`,
   one per line; the build trusts them (`PRODUCT_ADB_KEYS`). That directory
   is not part of this repository.

6. Build:

   ```bash
   source build/envsetup.sh
   lunch gts6lwifi-cp4a-userdebug
   export BUILD_NUMBER=$(date +%Y%m%d%H%M%S)
   m
   ```

   The build number tells Android that an update was installed. Without one,
   all builds look the same to it, and apps that an update adds don't get
   their permissions: the S Pen's app then can't use Bluetooth.

   `cp4a` is this release's configuration. With `trunk_staging`, the
   same sources build a development platform.

   Soong's analysis of the whole tree alone needs about 32 GB of memory; with
   less, it gets killed (`soong bootstrap failed with: exit status 143`). On
   WSL2, which by default gets half of the PC's memory, raise the limit in
   `%UserProfile%\.wslconfig` (for example `memory=48GB` and `swap=32GB`
   under `[wsl2]`), then run `wsl --shutdown` and start the build again.

   The images are in `out/target/product/gts6lwifi/`: `boot.img`,
   `dtbo.img` and `super_system.img`, which holds `system.img` and
   `vendor.img`.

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

   Then copy the images to TWRP's `/tmp`, which is in RAM. They take about
   1.1 GiB of its 3.2; with less RAM or larger images, use the microSD card
   (`/external_sd`) instead:

   ```bash
   adb shell mkdir -p /tmp/aosp
   ```

   ```bash
   adb push boot.img dtbo.img super_system.img /tmp/aosp/
   ```

2. Write them, `super_system.img` to `system`:

   ```bash
   adb shell 'cd /tmp/aosp && for p in boot dtbo; do dd if=$p.img of=/dev/block/by-name/$p bs=4M || exit 1; done; dd if=super_system.img of=/dev/block/by-name/system bs=4M && sync'
   ```

   Never write `system.img` or `vendor.img` themselves: `system.img` would
   replace the table, and `boot.img` looks for both partitions in it. TWRP
   can't mount them any more, nor make backups of them.

3. Blank `userdata` and `cache` (the metadata partition). The stock data is
   encrypted with keys AOSP does not have, and with metadata encryption
   Android has to format `/data` itself on the first boot; it does so only
   when it finds no file system there. TWRP's Format Data is not enough: it
   leaves a file system without the features Android expects, on which apps
   can't create their folders. If `umount /data` fails, untick Data under
   Mount first.

   ```bash
   adb shell 'umount /data; umount /cache; for p in userdata cache; do dd if=/dev/zero of=/dev/block/by-name/$p bs=1M count=64 || exit 1; done; sync'
   ```

4. Reboot. The first boot takes longer: it formats `/metadata` and `/data`.
   To go back to stock, flash the stock firmware with Odin.

An update is steps 1, 2 and 4: `/data` is kept, also from a build from
before the logical partitions. Always write the images of one build together.
A new kernel needs all of them, for its modules are in `vendor`: build again
with the files from the new run.

## How it starts

* **First stage** (the ramdisk) mounts `/metadata`, by `/dev/block/by-name`
  (the kernel command line names the boot device, `soc@0/1d84000.ufshc`),
  then sets up the logical partitions from the table in the stock `system`
  partition (`androidboot.super_partition`), and mounts `system` and
  `vendor`.
* **`on fs`** first makes `persist`, `sec_efs` and `efs`, with the factory's
  data, read-only in the kernel, and mounts them
  ([`init.gts6lwifi.rc`](init.gts6lwifi.rc)). They aren't in the fstab, as
  init writes to an ext4 partition that is, read-only or not, if it wasn't
  cleanly unmounted. Then it mounts the rest of the fstab, the firmware
  partition (`apnhlos`) included. `/vendor/firmware/qcom/sm8150/samsung/gts6lwifi`
  is a link to its `image/` directory.
* **`on post-fs`** loads the kernel modules, the drivers that load firmware
  from `/vendor/firmware` (`firmware_class.path`) when they probe; built
  in, they would probe before it is mounted:
  * `qcom_q6v5_pas`, the remote processors' loader, which starts the ADSP,
    CDSP and SLPI at once;
  * the Wi-Fi stack: cfg80211 reads `regulatory.db` as it loads, ath10k
    its firmware description and board data;
  * `hci_uart`: hci_qca loads the Bluetooth firmware on its first setup;
  * `samsung-ef-dt860`, the keyboard cover's driver, which has the FPGA
    between the cover and the tablet configured from its image;
  * `venus-dec` and `venus-enc`, the video codec, which loads its firmware
    as it probes;
  * then `qcom-camss`, the camera subsystem, which loads no firmware but
    comes after Venus so that Venus gets `/dev/video0` and `1`: Android's
    V4L2 codecs (v4l2_codec2) only look for theirs among `/dev/video0` to
    `9`.
* **`on post-fs-data`** starts rmtfs, which serves the modem its file
  system (read-only) and starts it, and tqftpserv, which serves the modem
  its configuration and the WLAN firmware. The modem then starts the WLAN
  firmware, and ath10k brings `wlan0` up. Before that, ath10k gets the MAC
  address Samsung's factory assigned to the tablet (`wifi/.mac.info` on
  `efs`), as stock's macloader gives it to stock's driver. Without a usable
  one there, it has the WLAN firmware's, or a random one at each boot.
* hexagonrpcd serves the SLPI's sensor domain its files from boot, and is
  restarted whenever the SLPI restarts.
* At boot, `set_bdaddr.sh` gives the Bluetooth controller, which has no
  address of its own, the one Samsung's factory assigned to the tablet
  (`bluetooth/bt_addr` on `efs`), as stock does. Without a usable one there,
  it falls back to a random static address derived from the serial number,
  which starts with `C0` and is the same at every boot.
* **`on boot`** sets stock's swappiness, 130: unused apps' memory goes to
  zram sooner, rather than what would have to be read back from storage.
  A page comes back from zram alone, without its neighbours, also as on stock.
* **Once boot completes**, the cpusets narrow (the Kryo 485's cores 0-3 are
  small, 4-6 big, 7 the prime core): background tasks, the system's too, and
  those Android throttles with the screen off, on the small cores, as on
  stock; foreground apps off the prime core. The small cores run at 672 MHz
  or more, also stock's.
  Android's memory management daemon turns zram on (half the RAM, lz4, and
  zstd for what stays unused: `mmd.zram.*` in `device.mk`), and the kernel's
  console prints critical messages only: it is behind Android's display from
  then on, and drawing each message would only cost power. It shows again for
  a moment at shutdown.
* The kernel command line has `reboot=warm`: the bootloader acts on a
  restart reason (recovery, bootloader) only after a warm reset.
* When init can't go on, it restarts into TWRP
  (`androidboot.init_fatal_reboot_target`). Its default is the bootloader,
  Samsung's download mode ("Odin mode"), where there is no adb.

## Firmware

| File under `/vendor/firmware` | From |
| --- | --- |
| `qcom/a630_sqe.fw`, `qcom/a640_gmu.bin` | linux-firmware, in [`firmware/`](firmware) (with its license): the GPU's |
| `qcom/sm8150/samsung/gts6lwifi/*` | The device's firmware partition: a link to `/vendor/firmware_mnt/image`. The ADSP, CDSP and SLPI firmware, the GPU's zap shader (`a640_zap.mdt`, `.b00` to `.b02`) and the video codec's (`venus.mdt`), signed for the device |
| `qcom/sm8150/samsung/gts6lwifi-modem/*` | The modem's firmware, from the stock `modem` partition's `image/`, and `wlanmdsp.mbn`, the WLAN firmware the modem runs, from the stock vendor partition: the modem fetches it through tqftpserv, which only looks next to the modem's firmware (`extract-files.sh`) |
| `ath10k/WCN3990/hw1.0/firmware-5.bin` | linux-firmware, in [`firmware/`](firmware) (with its license): ath10k's description of the WLAN firmware (`ath10k/WCN3990/hw1.0/qcm2290`'s: like this tablet's, that firmware reports each scanned channel once) |
| `ath10k/WCN3990/hw1.0/board.bin` | Samsung's `bdwlan.bin`, from the stock vendor partition (`extract-files.sh`): the board's WLAN RF data, for which linux-firmware's `board-2.bin` has no entry |
| `qca/crbtfw21.tlv`, `qca/crnv21.bin` | Samsung's, from the stock vendor partition (`extract-files.sh`): the Bluetooth firmware and its NVM |
| `cirrus/cs35l41-dsp1-spk-prot-samsung-gts6lwifi.wmfw`, `.bin` | Samsung's `cs35l41-dsp1-spk-prot.wmfw` and `.bin`, from the stock vendor partition (`extract-files.sh`): Cirrus's speaker protection for the amplifiers' DSPs, and its tuning for these speakers, named after the amplifiers' subsystem ID |
| `cirrus/cs48l32-dsp1-ctrl.wmfw`, `.bin` | Samsung's, from the stock vendor partition (`extract-files.sh`): Cirrus's voice control for the microphone codec's DSP, which listens for a hotword, and its tuning |
| `qcom/sm8150/samsung/gts6lwifi-sensors/*` | Samsung's sensor configuration (`/vendor/etc/sensors`), from the stock vendor partition (`extract-files.sh`): hexagonrpcd serves it the SLPI, with the registry stock generated from it, on the persist partition (mounted read-only) |
| `fpga/pogo_gts5l.fw` | Samsung's, from the SM-T860 kernel source (`firmware/fpga/pogo_gts5l.fw.ihex`, GPL-2.0), in [`firmware/`](firmware): the image of the FPGA between the keyboard cover's pogo pins and the I2C bus |
| `regulatory.db` | [wireless-regdb](https://git.kernel.org/pub/scm/linux/kernel/git/wens/wireless-regdb.git), in [`firmware/`](firmware) (with its license): the regulatory database for cfg80211 |

The rest of the stock vendor partition's `/vendor/firmware` isn't used:

* `a630_sqe.fw`, Qualcomm's downstream build of the GPU's microcode: the
  build is linux-firmware's, which mainline's GPU driver is tested with
  (`a640_gmu.bin` is the same in both). `a612_rgmu.bin`, `a618_gmu.bin` and
  `a630_gmu.bin` are other GPUs'.
* `ipa_fws.*` and `ipa_uc.*`, the IP accelerator's, for the modem's data,
  which this Wi-Fi only tablet doesn't use.
* `CAMERA_ICP.elf`, the camera subsystem's image processor, which mainline's
  camera drivers don't use.
* `cs35l41-dsp1-spk-prot-calib.bin`, the speaker protection's tuning for
  measuring the speakers at the factory: their measurements are on the EFS
  partition.
* In `wlan/qca_cld/`, besides `bdwlan.bin`: Qualcomm's downstream Wi-Fi
  driver's settings and regulatory database, and other boards' RF data.
* `Data.msc` and `dax_param.bin`: data for stock's own software.

## Audio

The tablet has four speakers, at the corners of its short edges, each with a
CS35L41 amplifier on the secondary TDM interface. The kernel's sound card
has a channel for each. This device's primary module for AOSP's audio HAL
([`audio`](audio)) puts all sound on the four corners of the screen first, and
then each corner on the speaker that is there as the screen is turned, by the
rotation that Android reports to the HAL (`ro.audio.monitorRotation`). With
stereo, the two corners on the left play the left channel.

The HAL is AOSP's service (`hardware/interfaces/audio/aidl/default`) with
that module in place of AOSP's primary one, in an APEX of its own. The effects
come from AOSP's audio APEX, here without its core service. The Bluetooth
module is AOSP's but for the surround sound (below); the USB module, but for a
switch (below); the remote submix module is AOSP's. Bluetooth and USB
headphones play without the speakers' tuning.

Android's Bluetooth stack encodes the sound for Bluetooth headphones on the
CPU, with the first of these that they have: LHDC 5, LDAC, aptX Adaptive, SSC,
aptX HD, aptX, aptX Low Latency, AAC, Opus, SBC. Patches add aptX Low Latency,
aptX Adaptive and SSC, the "Scalable" codec of Samsung's Galaxy Buds, all to be
tested. aptX Adaptive is its first release, up to 48 kHz and 437 kbit/s: no
96 kHz, and no aptX Lossless. Settings, System, Developer options, Bluetooth
audio codec picks another.

Settings, Connected devices, Connection preferences, Bluetooth audio has three
switches, all off at first. Build 181 passed the test of the first:

* High quality SBC, for headphones and speakers with nothing better than SBC:
  up to 552 kbit/s instead of 328, in SBC's Dual Channel mode (a patch).
* Dual Audio: plays to two headphones or speakers at once, in SBC, as stock
  does (a patch). The volume keys change the active device's volume only.
* Use tablet as a Bluetooth speaker: AOSP's A2DP sink and AVRCP controller.
  Phones and computers send their music in SBC or AAC, and the tablet plays it
  as an app's, shows what is playing and controls the player (a patch, to be
  tested). Calls stay on the phone: Android's hands-free client leaves their
  sound to a link between the controller and the ADSP, which isn't there.

Calls, and apps that record from a headset, use LC3 (32 kHz), mSBC (16 kHz) or
CVSD (8 kHz): the stack gets their sound over HCI, not by way of the ADSP as on
stock. This is to be tested, as it takes the controller's firmware to do so. LE Audio (LC3 for music, Auracast) isn't there:
the controller has no isochronous channels, so no software can add it.

Sound with more channels, such as a film's 5.1, plays without being mixed to
stereo first, on an output for one app at a time: Android gives it 4.0 to
7.1.4 at 48 kHz as the app has it, and mixes anything else to stereo as
before. The front channels play at the top of the screen, and the surround
channels at the bottom, which is nearer with the tablet on a table. The centre
plays from all four corners, so that voices come from the middle of the
screen, and the lows of each side from both of its corners, as one of these
speakers alone has little of them ([`ChannelBed.cpp`](audio/ChannelBed.cpp),
`atest gts6lwifi_channel_bed_test`). AudioFlinger doesn't mix there, so the
HAL applies the volume. It goes through the rotation and the speakers' tuning
like all sound. The surround sound (below) leaves it alone, as it has its
surround already, unless a switch of its own in Settings is on. Apps'
equalizers don't reach this output. An app has to decode the sound to that
many channels: Android here has no decoders for Dolby's and DTS's formats.

The speakers have three outputs, each one of the ADSP's streams, which it
mixes into the speakers' TDM port ([`SoundCard.h`](audio/SoundCard.h)): the
primary output, with three 10 ms periods, the shortest the ADSP takes, where
AudioFlinger's fast mixer plays the tracks apps ask low latency for (about 46
ms with the tuning's lookahead, before the ADSP's share), and a deep buffer
output for music, with two 20 ms periods, which wakes the processor 50 times a
second rather than 100 (the audio policy puts music there with
`audio.deep_buffer.media`). The one for more channels has the same periods.
The microphones are recorded in 20 ms periods too. AudioFlinger mixes (and
reads) a period at a time. Android's low-latency audio feature isn't declared
until the round trip is measured on the tablet.

The speakers get 24 bits a sample, from AudioFlinger's mix in floating point
to the amplifiers, where stock plays 16. The ADSP takes them in the upper bytes
of 32-bit words (S32_LE), and gives them so for recordings in high resolution.

If the ADSP crashes, the kernel restarts it, and the sound card goes and comes
back with it. A stream then plays nothing, or records silence, until it can
open the new card, which it tries each second. The HAL has no device of the
card open without a stream: the ADSP waits for them all to be closed.

A display on the USB-C port plays through its own output
([`StreamOutDisplayPort.cpp`](audio/StreamOutDisplayPort.cpp)), stereo as
Android mixes it, to the ADSP's DisplayPort port. Android connects it as its
HDMI output while the display has audio: the kernel's DisplayPort controller
reports the display's speakers as a jack, and Android takes wired audio
from input switches here (`config_useDevInputEventForAudioJack`).

An app's own sound can go to the display unmixed, through a direct output on a
PCM of its own: 5.1 and 7.1, 16 or 24 bits, 32 to 192 kHz, each if the display
takes it. The HAL reads that from the display's EDID as Android connects it
([`DisplayFormats.cpp`](audio/DisplayFormats.cpp), from the sound card's `ELD`
control) and tells Android, whose players then choose. DisplayPort carries one
format at a time: Android's mixer leaves the port for a moment as the app's
sound starts, so that it sets the format, and the ADSP then converts the
mixer's sounds to it.

Music to the display can be decoded by the ADSP, as Android's compressed
offload ([`StreamOutDisplayPortOffload.cpp`](audio/StreamOutDisplayPortOffload.cpp)):
MP3 goes to the sound card's compressed playback device as the file has
it, into a 256 KiB buffer, seconds of music, so the processor sleeps
between writes rather than decoding and mixing every 20 ms. The ADSP
applies the volume (`MultiMedia5 Playback Volume`), as Android has none to
apply to compressed data, and counts the frames played; tracks follow each
other without a gap. The speakers have no offload output: their tuning and
rotation run on the processor, every period, and the ADSP's firmware is
signed, so they can't run there instead. Music to the speakers is decoded
by Android, on the deep buffer output.

Samsung names the amplifiers for the portrait tablet, front (bottom) and
rear, left and right; turned to the landscape screen, FL is at the bottom
right, FR the top right, RL the bottom left and RR the top left, as the
calibration files' suffixes say
([`SpeakerRouting.cpp`](audio/SpeakerRouting.cpp)). `atest
gts6lwifi_speaker_routing_test` checks the corners for each rotation.

The amplifiers' DSPs run Cirrus's speaker protection, as on stock: from a
model of each speaker, it limits how hot the speaker gets and how far its
cone moves. The firmware and its tuning are stock's (see
[Firmware](#firmware)); the HAL ([`SpeakerAmps.h`](audio/SpeakerAmps.h))
preloads it on the DSPs when it starts, routes the speakers through them,
and writes each speaker's calibration to the firmware each time a stream
starts, as stock does: the speaker's resistance and the temperature it was
measured at, by Samsung's factory, on the EFS partition (`cirrus/rdc_cal*`
and `temp_cal`), with stock's defaults if they are missing. With the
protection, the amplifiers play at stock's gain (17.5 dB, `Analog PCM
Volume` 17). At each standby the HAL logs each speaker's protection status.
Without the firmware, the amplifiers play unprotected, at their default
gain, 17 dB lower, and the HAL's log says "no speaker protection".

The HAL gives the amplifiers stock's other settings too, from its mixer
paths and its device tree: 0 dB of digital volume (`Digital PCM Volume` 817),
a 0.5 ms ramp on volume changes (`PCM Soft Ramp`), the noise gates (`HW Noise
Gate` and `Aux Noise Gate` controls), which turn them down to nothing while
they have nothing to play, and the brownout protection (`VPBR` controls),
which turns their volume down while their supply is below 2.687 V. The ADSP's routes from Android's streams to the speakers' TDM port
are the HAL's too (`SEC_TDM_RX_0 Audio Mixer MultiMedia1`, `MultiMedia4` for
the deep buffer, and `MultiMedia6` for more channels), set before each stream.

Media on the speakers has stock's volume steps
([`audio_policy_volumes.xml`](audio/audio_policy_volumes.xml)), from
Samsung's volume table for them: from -43 dB at step 1 to 0 dB at step 15.
The other streams and devices have AOSP's steps, as on LineageOS.

The two microphones, on the CS48L33 codec, are recorded by the HAL
([`StreamInMics.cpp`](audio/StreamInMics.cpp)) with stock's routing, filter
and gains: the main microphone for mono, both for stereo.

An app that itself asks for 24 bits, floating point or 96 kHz records in high
resolution, which stock didn't have, from a PCM of its own beside the usual one.
All else, calls included, stays at 16 bits and 48 kHz. The high-resolution PCM
is also the one that a display's direct output plays on: the ADSP has no more,
and only one of the two runs at a time.

### Microphone tuning

Stock processes recordings with a library of Samsung's, which makes quiet sound
up to 30 dB louder. The HAL does the same, in its own processing
([`MicTuning.cpp`](audio/MicTuning.cpp)), written from measurements of stock's
library: it was run on a PC, with tones, noise and steps, and the HAL's
processing follows its responses. Nothing of Samsung's is needed on the tablet
for it. In stock's order:

* each microphone's equalizer: four peaking filters, mostly a deep cut at 11
  kHz, where the microphones resonate;
* a high-pass filter at 55 Hz (Butterworth, 4th order);
* noise reduction, on 512-point spectra: up to 14 dB less of low frequencies
  that differ between the two microphones, as wind does, and up to 12 dB less
  of sound as quiet as the microphones' own hiss;
* the level: quiet sound up, by at most 30 dB, and loud sound down, at once; the
  gain rises again after about a second. A peak limiter holds -1 dB.

It is for the recordings that apps make from the `DEFAULT`, `MIC` and
`CAMCORDER` sources. Calls have the echo canceller (below) and Android's noise suppressor,
and speech recognizers and `UNPROCESSED` get the microphones as they are. It
delays a recording by 12 ms (576 frames at 48 kHz), which the HAL reports.
Next to stock's library, tones of 1 kHz from -60 to -10 dB come out within 1 dB,
and noise and wind within a few dB. Two departures from stock: it plays the
sum of the two microphones on both channels, where a stereo recording here stays
stereo; and its limiter lets the first peak of a sudden loud sound reach full
scale.

`atest gts6lwifi_mic_tuning_test` checks the levels, the noise reduction, the
limiter and the delay. `setprop vendor.audio.mic_tuning 0` turns the tuning
off, to compare, from the next recording.

### Echo cancelling

In calls without a headset, the microphones hear the other side from the
speakers. Android gives calls (the `VOICE_COMMUNICATION` source) an echo
canceller, but in the AIDL HALs nothing tells it what the speakers play: AOSP's
takes the microphones' own sound for it. The HAL has one that knows
([`EchoCanceller.h`](audio/EchoCanceller.h)): each output leaves it the frames
that it plays, after the speakers' tuning, with the time they are heard at, and
WebRTC's canceller (AEC3, which AOSP has) takes them out of the recording. It
is for all that the tablet's speakers and a display's play, but music decoded by
the ADSP, and runs only while Android has its echo canceller effect on: the
effect itself is one of AOSP's that does nothing
([`audio_effects_config.xml`](audio/audio_effects_config.xml)). Bluetooth
headsets have their own. `atest gts6lwifi_echo_canceller_test` checks it with a
made-up room.

### Hotwords

The microphones' codec has a DSP of its own, which can listen for a hotword
while the processor and the ADSP sleep, and wakes the tablet when it hears it.
The HAL's service has Android's sound trigger HAL for it
([`SoundTrigger.h`](audio/SoundTrigger.h), `ISoundTriggerHw/default`): it gives
the DSP stock's firmware (Cirrus's voice control) and the app's hotword model,
as stock's library does ([`HotwordDsp.h`](audio/HotwordDsp.h)). After a
detection, the app reads what the DSP heard, the hotword included, from an input
of its own (`hotword input`, 16 kHz mono). Unlike the audio path, none of this
goes through the ADSP, so recordings and hotwords work side by side.

It does nothing by itself: the hotword's model comes from an app that may manage
sound triggers, and neither this build nor stock's vendor partition has one. The
DSP takes one model, in Google's format for DSPs (vendor UUID
`7038ddc8-30f2-11e6-b0ac-40a8f03d3f15`). Its firmware has a second detector, for
Samsung's Bixby, which is left out, as there is no Bixby to use it.

`dumpsys -l | grep soundtrigger3` lists the HAL. `dumpsys
soundtrigger_middleware` shows its models, once an app has asked for it: until
then, "Modules have not yet been enumerated". `atest gts6lwifi_hotword_dsp_test`
checks how the DSP is driven, against a stand-in for it.

### Speaker tuning

Stock tunes the speakers with Samsung's Sound Booster, an effect in front of
them that equalizes each speaker and, for media, compresses more as the
volume rises. The HAL applies the same tuning, in its own processing
([`SpeakerDsp.cpp`](audio/SpeakerDsp.cpp)), written from an analysis of
stock's engine and measurements of it, run on a PC: its structure, curves,
detectors and timing, and the tuning it is given for this tablet, which is in
[`SpeakerTuning.cpp`](audio/SpeakerTuning.cpp). Nothing of Samsung's is
needed on the tablet for it. For each speaker, after the routing, in
stock's order:

* its equalizer: eight peaking filters, measured for each speaker;
* a high-pass filter at 75 Hz (Butterworth, 4th order, before the bands and
  again after them);
* a slow boost of quiet passages (up to 3 dB, from the peak over the last
  second);
* the dynamics of twelve bands, a gain at low levels and a level at full
  scale for each: the three lowest split by steep filters at 175, 376 and
  800 Hz, and each scaled in time, so that loud bass stays clean; the nine
  above, from 655, 900, 1250, 1750, 3000, 5000, 7000, 9000 and 11000 Hz,
  measured on 512-point spectra and scaled by a filter that follows them;
* a full-band RMS compressor, and a peak limiter, with a 5.3 ms lookahead.

The dynamics follow the volume step: AudioFlinger gives the HAL each track's
volume in the stream's metadata, and the step is the loudest track's, by
stock's volume table. At steps 1 and 2 the bands do nothing; from step 3
they hold loud sounds down, more at each step, and from step 4 they also
lift quiet ones a little. The processing delays the speakers by 16 ms (768
frames, in the latency and the position the HAL reports). For the four
speakers it takes about 175 million instructions per second of sound, counted
on a PC.
`atest gts6lwifi_speaker_dsp_test` checks the filters, the curves, the
bands and the limiter. `setprop vendor.audio.speaker_tuning 0` turns the
tuning off, to compare.

Next to stock's engine, on a PC, at the top step: tones from 60 Hz to 9 kHz
come out within 0.4 dB of its level, and full-scale bass tones have its
distortion (0.2 to 0.3 % from 75 to 240 Hz).

### Surround sound

Settings, Sound & vibration, Surround sound, turns on processing of the HAL's
own for media on the speakers and for Bluetooth headphones and speakers
(A2DP), off at first
([`SurroundSound.cpp`](audio/SurroundSound.cpp)). On spectra of 256-sample
blocks, in about 20 bands, it

* takes the stereo apart: what both channels share, and of that what is in the
  middle, where voices are; and the ambience, which is the rest;
* places the sides further out and the ambience beside and behind the listener,
  by a model of what a head does to sound from there. For the tablet's
  speakers, some 14 degrees off the middle, it takes off what the head does to
  their own sound (9 degrees with the tablet upright); the lowest frequencies
  and the sum of the channels stay as they are;
* makes a channel for each of the tablet's four speakers, about as loud as each
  other: the middle is the same at all four corners of the screen, the sides
  are a little louder at the top, and the ambience at the bottom, where it is
  also a little later. They go through the rotation and the speakers' tuning
  like all sound. Bluetooth gets two channels;
* with the switch to follow the tablet's tilt on, goes by how far the top of the
  screen is raised, however it is turned, instead of playing the same in any
  position. Lying flat, the bottom of the screen is nearer to the listener: it
  plays the middle 2 dB quieter and 0.3 ms later (3 dB and 0.5 ms with the screen
  upright), so that voices still come from the middle of the screen. As the
  tablet is raised, that goes away by 50 degrees, where it faces them, and the
  ambience moves from the bottom to the top. Where the listener is, is a guess: 45
  cm away. The accelerometer is read five times a second for this, through
  Android's sensor service, and only while media plays
  ([`GravitySensor.cpp`](audio/GravitySensor.cpp));
* with the switch for sound with 4 or more channels on, takes that as well: the
  centre is in the middle, and the front and the surround channels play at both
  ends of their side, 5 dB louder at their own;
* lifts voices in the middle, while there are any;
* moves the loudness part of the way to -16 LUFS, and the spectrum a little
  towards a recording's typical one, over seconds. The volume that Android has
  applied is taken into account, so it stays the user's;
* keeps the peaks below full scale.

Auto goes by what the app says it plays (a movie, music, speech), and by a
detector for speech; Movie, Music and Voice are fixed. It delays the sound by
16 ms, which the latency and position the HAL reports include. So the
primary output, with games and touch sounds on the speakers, goes without.
It takes about 45 million instructions per second of sound for Bluetooth, 65
million for the speakers and 100 million from 5.1, counted on a PC.
`atest gts6lwifi_surround_sound_test` checks it, and
`gts6lwifi_screen_pitch_test` the tablet's tilt. The settings are
`persist.sys.gts6lwifi.surround` (1 or 0), `.surround_mode` (`auto`, `movie`,
`music`, `voice`), `.surround_pitch` (1 or 0, to follow the tilt) and
`.surround_multichannel` (1 or 0, for sound with 4 or more channels), which take
effect at once.

Stock has Dolby Atmos here: a library of Dolby's, licensed for this model, and
decoders for Dolby's formats (AC-3, E-AC-3 with Atmos, AC-4). Neither is used.
How the library is put together was studied for this one's structure (the
stages and their order, the size of the blocks and bands, what follows what),
but no code, filters or tables of it are here: the methods are published ones,
listed in the source, and the code, the amounts and the detector are this
device's own. It isn't Dolby Atmos, doesn't sound the same, and Android plays
an Atmos track only if the app decodes it. Stock has no Dolby Vision: its HDR
video is HDR10 and HDR10+.

### USB headphones

Android plays on USB headphones and DACs from the processor, in the finest
format they have. Stock leaves that to the ADSP, which drives the USB
controller by itself. Settings, Sound & vibration, USB headphones battery saver
does it here, too ([`UsbModule.h`](audio/UsbModule.h)): the processor then
wakes up 50 times a second to hand over sound, and not for the USB controller.
It is off at first, as the ADSP gets 16-bit stereo at 48 kHz only, about 40 ms
ahead. Headphones without that format, a second pair, and any pair that the
ADSP refuses play as usual. It takes effect as headphones are plugged in; the
setting is `persist.sys.gts6lwifi.usb_dsp` (1 or 0). `logcat -s
AHAL_GtsStreamOutUsb` says who plays. Their microphone is Android's to record
from in either case.

## Security

The vendor partition follows what Android 17 asks of devices that launch with
it (`PRODUCT_SHIPPING_API_LEVEL` 37, interface level 202604), though the tablet
launched with Android 9: nothing here is from then. So there are no HIDL
services, the build checks the vendor's SELinux labels, and debugfs is only
mounted while a debuggable build starts (`setprop
persist.dbg.keep_debugfs_mounted 1`, then a restart, keeps it).

* **Services.** Each runs in a domain of its own, as a user other than root,
  with only the capabilities it needs. The exceptions run as root: rmtfs with
  `NET_ADMIN`, tqftpserv with none, and the power HAL, which schedules other
  processes' threads, with `SYS_NICE`; wpa_supplicant starts as root, and
  becomes `wifi`. The video codecs' service has a seccomp filter as well.
* **SELinux** enforces its policy, which compiles with all of AOSP's neverallow
  rules. If something doesn't work, see if it was denied:

  ```bash
  adb root
  adb logcat -d -b all | grep "avc: "
  ```

  `adb shell setenforce 0` only logs denials until the next restart, on
  `userdebug` and `eng` builds. `TARGET_SELINUX_PERMISSIVE=true` builds a
  `boot.img` that does so from the start (`androidboot.selinux=permissive`),
  for a tablet that doesn't start otherwise.
* **The kernel** runs 64-bit programs alone, and only loads modules signed by
  its own build. It is always at the same address (no KASLR): the bootloader
  gives it no random seed, and the SoC has no instruction for one.
* **Data** is encrypted: files with their own keys, and the file system's
  metadata, by the UFS controller. The keys are protected by software KeyMint
  and Gatekeeper, as the mainline kernel has no driver for Qualcomm's TEE: this
  is weaker than stock.
* **Verified boot** is off: the bootloader is unlocked, and only accepts
  Samsung's keys.

## GSI

Everything for this hardware is on the vendor partition, so that a generic
system image can take the place of `system`:

* the HALs: drm_hwcomposer and minigbm, Mesa (EGL, GLES, Vulkan), audio,
  the Wi-Fi, Bluetooth and USB HALs, KeyMint and Gatekeeper (software),
  health, power, power statistics, thermal, sensors and the vibrator;
* wpa_supplicant and hostapd, rmtfs, tqftpserv, hexagonrpcd, the firmware
  and the kernel modules;
* the init scripts, the fstab, ueventd's rules and the SELinux policy
  (Treble compliant: no `coredomain`, no labels on system files);
* the framework's, the system UI's, Settings', Bluetooth's and the Wi-Fi service's
  configuration, as runtime resource overlays on `/vendor/overlay`, and the properties
  (display density, graphics, Wi-Fi interfaces, Bluetooth profiles) in
  `vendor/build.prop`.

Two parts are on `system_ext`. One is the tablet's settings app
([`settings`](settings)), for Settings' Sunlight boost, Surround sound,
Protect battery, Bluetooth audio and desktop mode switches, which sets system properties and
calls the health HAL,
in an SELinux domain of its own. Its pages are made of SettingsLib's parts, in
Material 3 Expressive as Settings' own. Under a GSI it is absent, and all of them stay off.
The other is a plugin for Android's display service
([`display/plugin`](display/plugin)), which keeps the interface from getting
darker under HDR with the sunlight boost on: not needed where that stays off.

A GSI has not run on the tablet yet. It has to be Android 17 or newer: the
vendor's SELinux policy is Android 17's (202604), and init stops on a system
without a mapping for it. One that is a `user` build ignores
`androidboot.selinux=permissive`: what is only logged here is denied there.

To install one, put it into the `super` image in place of this build's
system. It has to be raw, not sparse, and has 3.6 GiB together with `vendor`:

```bash
cp gsi-system.img $ANDROID_PRODUCT_OUT/system.img
m gts6lwifi-super-nodeps
rm $ANDROID_PRODUCT_OUT/system.img
```

Then write `super_system.img` as in [Installing](#installing), with blank
`userdata` and `cache`. The next `m` makes this build's `system.img` again.

### Trying a GSI first (DSU)

A dynamic system update starts a GSI from files on `/data`, with an empty
`/data` of its own, and leaves the installed system and its data alone: the
logical partitions stay as they are, and `vendor` is used from there. It
starts once: the next restart is back in the installed system, whether the
GSI started or not. If init can't start it, the tablet restarts into TWRP;
"Reboot, System" there leads back to the installed system.

Settings, System, Developer options, DSU Loader offers Google's. For an
image of your own, on the computer (`system.img` raw, not sparse):

```bash
gzip -c system.img > system.img.gz
adb push system.img.gz /sdcard/Download/
adb shell am start-activity \
    -n com.android.dynsystem/com.android.dynsystem.VerificationActivity \
    -a android.os.image.action.START_INSTALL \
    -d file:///storage/emulated/0/Download/system.img.gz \
    --el KEY_SYSTEM_SIZE $(stat -c %s system.img) \
    --el KEY_USERDATA_SIZE 8589934592
```

Then restart from the notification. The GSI uses this build's kernel and
vendor partition, and `vbmeta` has to be the one from
[Installing](#installing): init opens it to see that verification is
disabled, and doesn't start the GSI if it can't.

## Seamless updates

Not there yet: a new build is written from TWRP, as in
[Installing](#installing). Android updates itself in the background when
there are two copies ("slots", A and B) of what it starts from: it writes
the one not in use, tries it at the next restart, and goes back to the other
if it doesn't start. Samsung's bootloader has no slots, so U-Boot, started by
it from the `boot` partition, will choose one:

* `super` holds `boot_a`, `system_a` and `vendor_a`, and the same three for
  slot B: each slot has its own kernel, which goes with its `vendor`;
* the stock `boot` partition holds only U-Boot, which updates never write;
* `recovery` keeps TWRP, to repair things from.

| Part | State |
| --- | --- |
| `super` | In use, with one copy of `system` and `vendor` (below). It has room for two slots of up to 3.6 GiB each, so updates need neither space on `/data` nor snapshots |
| Kernel | Has what logical partitions and updates use (device-mapper's linear, verity and user targets, ublk) |
| U-Boot on this tablet | To do. Upstream has SM8150's clocks, pins, UFS PHY and regulators, and is made to be started by Qualcomm's bootloaders as this tablet's starts a kernel |
| `boot_a` and `boot_b` | To do: U-Boot finds partitions by the tablet's partition table only, and has to learn to read `super`'s |
| Choosing the slot | U-Boot has it: which slot is active, and how many tries it has left, is in `misc`, where Android's reference boot control HAL keeps it as well. To do: that HAL |
| Starting Android | To do: U-Boot has to pass on what Samsung's bootloader tells a kernel (the memory layout, the serial number), and the slot (`androidboot.slot_suffix`). The command line it writes isn't held to the 511 bytes of Samsung's |
| The updates | To do: `AB_OTA_UPDATER`, update_engine, and builds signed with keys of their own |

First, the tablet has to show:

* that U-Boot starts from `boot`, with the `dtbo` partition's overlay applied
  to its device tree, shows text on the bootloader's framebuffer, and reads
  the UFS storage;
* that Samsung's bootloader leaves the slots' place in `misc` alone, 2 KiB
  from its start;
* that a kernel that hangs restarts the tablet (the watchdog): without a
  restart, a slot doesn't run out of tries.

### The super partition

`system` and `vendor` are logical partitions. They share the space of the two
stock partitions, 7.4 GiB, through a table at the start of the stock `system`
partition. They take about 1 GiB of it. The tablet's own partition table does
not change, and `/data` is kept.

Their names have no `_a` or `_b`, unlike on tablets with slots: the build
adds those with `AB_OTA_UPDATER`, and init then needs the slot from the
command line. The build takes that for on when it isn't set, so
[`BoardConfig.mk`](BoardConfig.mk) turns it off, and `trim-super.sh` stops
the build when the names aren't those in the fstab. When there are slots,
`super` has to be written once more, with `/data` kept.

`m` makes `super_system.img` ([`Android.mk`](Android.mk)): what AOSP's
`lpmake` writes for the stock `system` partition, cut off after the last
logical partition ([`trim-super.sh`](trim-super.sh)). The stock `vendor`
partition's part is empty, and isn't written. AOSP's own `super.img` needs a
partition named `super`, so [`device.mk`](device.mk) turns it off.

`export TARGET_USES_SUPER=false` before `m` builds for the stock layout
instead. Write that build's `system.img` and `vendor.img` to the partitions
of the same name, together with its `boot.img`: each `boot.img` finds only
the kind of partitions it was built for.

[HALS.md](HALS.md) lists the stock vendor partition's HALs, what they
depended on, and the AIDL HALs that replace them here.

## Known issues

* **Wi-Fi**: the WLAN firmware crashed when the station left one particular
  access point (Wi-Fi 6, a DFS channel, a hidden SSID, management frame
  protection required); ath10k restarted it and Wi-Fi came back, but once
  the restart didn't complete, and Wi-Fi had to be turned off and on. The
  kernel has fixes for both, to be tested. In one of three sleep tests,
  Wi-Fi was gone until it was turned off and on: fixed in the kernel, to be
  tested. Its README has the details.
* **Hotspot while connected to Wi-Fi**: both share one radio, and other
  devices don't find a hotspot on another channel than the network's. So it
  takes the network's channel, also if that is in the other band than the one
  chosen in the settings, and follows it (a patch to hostapd; to be tested on
  the tablet). On a network in the channels shared with radar (52 to 144),
  the hotspot reports an error: turn Wi-Fi off first. Stock can share those,
  too, but the kernel's regulatory rules don't allow it.
* **5 GHz hotspot**: Android needs a country for it, which a tablet without
  telephony only has from the access points around: right after the
  station stops, it may have none. The Wi-Fi HAL's library tells Android
  which channels allow an access point under the current regulatory domain
  (none on 5 GHz without a country), so that a hotspot on "2.4 and 5 GHz"
  falls back to 2.4 GHz rather than failing; and its 5 GHz channels leave
  out 165, where hostapd can't set up a 40 MHz channel. wpa_supplicant's
  driver command library ([`wifi/wpa_supplicant_8_lib`](wifi/wpa_supplicant_8_lib))
  passes Android's country on to the driver.
* **External displays**: with an adapter or dock that also carries USB 3,
  the display gets two lanes, and one whose native mode needs four gets a
  smaller mode, which Android may stretch to correct for non-square pixels.
  Android remembers the resolution last chosen for a display, and goes back
  to it a few seconds after each connection. A 5120x1440 display drops the
  connection after some seconds. The launcher or System UI may crash and
  restart as a display is plugged in or out, or mirroring is switched: they
  set up or take down the display's taskbar and status bar at
  the wrong time (AOSP's own, not patched here).
* **Untested on the tablet** so far: fast charging, the charge limit, the
  ageing compensation, heat throttling of the charging, the time to full, a
  charging dock,
  a Bluetooth keyboard or mouse waking the tablet,
  sensor batching and direct channels, Lift to wake, the grip sensors,
  wide-gamut content, HDR with the sunlight boost on, HDR and colours converted
  by the display controller, touches through gloves, beside a monitor and with
  the screen off (a single tap), the speakers of a display on USB-C, music decoded by the
  ADSP for them, and USB headphones. The fast audio output (touch sounds,
  notifications, games) was silent: fixed, to be tested.
* **Untested on the tablet**, for Wi-Fi: the packet filter and the search for
  known networks in the WLAN firmware, faster roaming, and the choice of the
  hotspot's channel.
* No fingerprint sensor yet, and the S Pen, the cameras and location are to be
  tested.

## Diagnostic builds

For a kernel that doesn't boot: run the kernel's CI with `diagnostics`, and
add the boot diagnostics' options to `BOARD_KERNEL_CMDLINE` (at most 511
bytes in all, with the 34 that the build adds for the logical partitions):

```
gts6lwifi_diag.save_every=15 gts6lwifi_diag.reboot_after=60
```

The kernel then saves its log to the `debug` partition every 15 s, and
restarts into TWRP 60 s into the boot, where the log can be read; the
kernel's README says how.
