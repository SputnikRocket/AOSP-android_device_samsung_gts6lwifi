# Samsung Galaxy Tab S6 Wi-Fi (SM-T860, gts6lwifi): AOSP device configuration

AOSP device configuration (`device/samsung/gts6lwifi`) for Android 17
(`android17-release`). It runs on the
[android-mainline kernel port](https://github.com/SputnikRocket/linux-android-gts6lwifi)
with mainline graphics: Mesa freedreno (GL) and turnip (Vulkan),
drm_hwcomposer and minigbm. That is how AOSP's own Qualcomm board, db845c
(`device/linaro/dragonboard`), runs android-mainline, and this tree reuses
its graphics configuration, its Qualcomm userspace helpers and their
SELinux policy.

Everything for this hardware is on the vendor partition (see [GSI](#gsi)).

## Status

**Bring-up.** The tablet boots Android 17. SELinux is permissive
(`androidboot.selinux=permissive`) and still logs denials.

| Area | State |
| --- | --- |
| Storage (UFS, microSD), USB (adb, MTP) | Work; see [Installing](#installing) for adb without the screen |
| Display (AMSA05RB06, dual DSI, command mode) | Works, through drm_hwcomposer, which also sets the brightness (the panel's `/sys/class/backlight` device). Brightness is stock's: kernel run 82 on has Samsung's 256 levels, as stock's driver does, and Android has stock's levels, nits, default, thermal limits and automatic brightness curve, as LineageOS's tree for the LTE model has them, without the panel's high brightness mode. Automatic brightness follows the light sensor (see Sensors). White bars at boot and on the charging screen (X6): the panel showed its memory before the first frame; kernel run 81 switches it on after the first frame, as stock does. The charging screen crashed and the tablet restarted in a loop (X6): minui wrote 32-bit pixels into 16-bit buffers; it has 32-bit buffers now |
| GPU (Adreno 640) | Works: Mesa from the Linaro vendor package; the zap shader comes from the device's firmware partition |
| Touchscreen | Works once the screen has gone off and on: on X6's four boots (soft restarts, a cold boot) the controller raised no interrupt before that, though run 79 starts it as stock does. A forced restart was fine on X5. The touch controller's digital supply is the panel's, and the panel's first power-on is the bootloader's; kernel run 81 powers the panel off before its first power-on |
| Wi-Fi (WCN3998, ath10k) | Station, hotspot (2.4 and 5 GHz) and Wi-Fi Direct work, through wpa_supplicant and hostapd over nl80211, with AOSP's Wi-Fi HAL and this device's library for it ([`wifi/hal`](wifi/hal)). See [Known issues](#known-issues) |
| Bluetooth (WCN3998, hci_qca) | Works, A2DP included: the default Bluetooth HAL over the kernel's HCI user channel, with an address set at boot. The fix for Bluetooth at boot (kernel run 67 on) still has to be tested |
| KeyMint, Gatekeeper | Software implementations: the mainline kernel has no Qualcomm TEE (qseecom) driver |
| Speakers (four CS35L41) | AOSP's audio HAL, with this device's primary module ([`audio`](audio)): stereo on all four, following the screen's rotation, protected by stock's speaker protection on the amplifiers' DSPs, with each speaker's factory calibration (see [Audio](#audio)). All four play, in every rotation (X6, kernel run 79: on X4 and X5 only two did, the kernel giving the amplifiers 16-bit TDM slots where the DSP sends 32-bit ones) |
| Microphones | Not yet: no driver for their codec (CS48L33). The built-in microphone records silence |
| Battery | The fuel gauge works (the kernel's SM5705 driver); AOSP's health HAL reads it, the battery's temperature (from its thermistor, kernel run 73 on), its health (cold, good or overheated, against stock's 0 and 50 degrees, kernel run 74 on) and whether the tablet is plugged in from the MUIC. This device's build of the HAL ([`health`](health)) counts the charge cycles, for apps (`BatteryManager.EXTRA_CYCLE_COUNT`) and `dumpsys battery`: neither the gauge nor stock's kernel counts them. AOSP's Settings has no page for them (its Battery information page is Pixel's). No state of health (capacity left): the gauge doesn't measure it. A wall charger shows as AC (AOSP's HAL ignores the port type, and took X6's for USB), and the charge left comes from kernel run 81 (`charge_counter`, for apps); the framework's power profile has the battery's 7040 mAh. The charger itself has no driver: charging is the hardware's own |
| Temperatures | Google's Pixel thermal HAL ([`pixel`](pixel)), configured by [`thermal/thermal_info_config.json`](thermal/thermal_info_config.json): the kernel's thermal zones (the SoC's sensors, the board's thermistors and the battery's), and the skin temperature, estimated from the thermistors with LineageOS's model, which Android throttles by from 41 degrees (stock's thresholds). The display manager caps the brightness then, as stock does. Needs kernel run 73 on: the HAL doesn't start if a zone of its configuration is missing |
| Performance | Google's Pixel power HAL on libperfmgr ([`pixel`](pixel)), configured by [`power/powerhint.json`](power/powerhint.json): the CPU and GPU frequency floors and caps the Pixel 4 (also SM8150) used for touch, app launches, sustained performance and battery saver, and per-thread boosts for hint sessions (ADPF: games, SurfaceFlinger, the UI renderer) |
| Vibrator | This device's vibrator HAL ([`vibrator`](vibrator)), over the kernel's regulator-haptic: on and off, and click effects. The motor is a coin motor at one strength: the HAL plays a short vibration's amplitude as its length (SystemUI's volume steps, at 4 to 20 %, were too strong played in full, X5), and the motor is on for at least 55 ms, as shorter ticks went unfelt (X4, X6). Needs kernel run 77 on: before, the kernel drove a linear motor this board doesn't have, and nothing moved (X3) |
| Sensors | Qualcomm's sensor core, on the SLPI: hexagonrpcd ([`hexagonrpc`](hexagonrpc)) serves it its files, from boot. Up to X5, attaching to the sensor domain crashed it, and the SLPI with it: on SM8150 the SLPI's buffers have to be mapped at the address with the session's ID in it, which FastRPC does from kernel run 80 (X6: attached, no fault). The sensors HAL is AOSP's multi-HAL with this device's sub-HAL ([`sensors/hal`](sensors/hal)), a QMI client of the sensor core: the accelerometer (rotating the screen), the light sensor (automatic brightness), the gyroscope, the magnetometer, gravity, linear acceleration, the rotation vectors, significant motion (Doze), the step counter and detector and tilt as Android's sensors, and the sensor core's others (Qualcomm's and Samsung's motion and gesture algorithms) as vendor sensors, `com.qti.sensor.<data type>`. Not tested yet (X7) |
| Cameras | Not yet |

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
| `apnhlos` | The stock firmware partition, mounted read-only at `/mnt/vendor/apnhlos` |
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

2. Get the Linaro vendor package, which holds the Mesa build db845c uses:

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
   for m in qcom_pil_info qcom_common qcom_q6v5 qcom_q6v5_pas libarc4 cfg80211 mac80211 ath ath10k_core ath10k_snoc btqca hci_uart; do
     find /tmp/gts6lwifi-modules -name "$m.ko" -exec cp {} device/samsung/gts6lwifi-kernel/modules/ \;
   done
   ```

   They are the drivers that load firmware from `/vendor` (see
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
  * `hci_uart`: hci_qca loads the Bluetooth firmware on its first setup.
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
| `qcom/sm8150/samsung/gts6lwifi/*` | The device's firmware partition: a link to `/mnt/vendor/apnhlos/image`. The ADSP, CDSP and SLPI firmware and the GPU's zap shader (`a640_zap.mdt`, `.b00` to `.b02`), signed for the device |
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
  voice control firmware, for wake words: recording doesn't need it, and the
  codec has no driver yet.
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

* **Station teardown**: the WLAN firmware often crashes when the station
  disconnects (`cmnos_thread.c:4005`), on either band: when it leaves an
  access point, and when it stops for the hotspot. ath10k restarts it and
  Wi-Fi comes back, but a hotspot started at that moment fails, and has to
  be started again. The kernel's README has the details.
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
* No microphones, cameras or S Pen: no drivers yet.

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
