# The stock HALs, and what replaces them

Samsung's Android 12 vendor partition for the SM-T860 serves its hardware
abstraction layers (HALs) mostly over HIDL, from `/vendor/bin/hw` and
`/vendor/lib64/hw`. None of its binaries can be reused here: they are built
for Samsung's 4.14 kernel and its Qualcomm drivers (kgsl, sde, ion, qseecom,
qca_cld3, ...), which the mainline kernel doesn't have. HIDL itself is
deprecated: Android has an AIDL version of every standard HAL, and this
device uses AOSP's, on the mainline drivers.

## Standard HALs

| Stock (HIDL unless noted) | What it depends on | Here (AIDL) |
| --- | --- | --- |
| `android.hardware.wifi@1.4`: AOSP's service with Qualcomm's `libwifi-hal.so` | Qualcomm's nl80211 vendor commands, which only qca_cld3 has | `android.hardware.wifi`: AOSP's service, with this device's vendor library over standard nl80211 ([`wifi/hal`](wifi/hal)) |
| `android.hardware.wifi.hostapd@1.2`, `vendor.samsung.hardware.wifi.hostapd@3.0` (`ISehHostapd`) | | `android.hardware.wifi.hostapd`: AOSP's hostapd |
| `android.hardware.wifi.supplicant@1.3`, `vendor.samsung.hardware.wifi.supplicant@3.1` (`ISehSupplicant`) | | `android.hardware.wifi.supplicant`: AOSP's wpa_supplicant, with this device's driver command library ([`wifi/wpa_supplicant_8_lib`](wifi/wpa_supplicant_8_lib)) for Android's country code |
| `vendor.samsung.hardware.wifi@2.2` (`ISehWifi`) | Qualcomm's `libwifi-hal.so` | Not needed: only Samsung's framework calls it |
| `android.hardware.bluetooth@1.0` (Qualcomm's) | Qualcomm's downstream UART and power driver | `android.hardware.bluetooth`: AOSP's, over the kernel's HCI user channel |
| `android.hardware.bluetooth.audio@2.0`, `vendor.qti.hardware.bluetooth_audio@2.0`, `vendor.samsung.hardware.bluetooth.a2dp@1.0` | Qualcomm's encoders on the ADSP | The audio HAL's Bluetooth module, for music and calls; the Bluetooth stack encodes on the CPU |
| `android.hardware.audio@6.0` and effects (Samsung's `audio.sec_primary`) | Qualcomm's downstream audio drivers on the ADSP, and Samsung's post-processing on it, which maps stereo onto the four speakers by the screen's rotation; Cirrus's speaker protection on the amplifiers' DSPs, calibrated by Samsung's kernel | `android.hardware.audio.core` and `.effect`: AOSP's (its audio APEX), with this device's core service in place of AOSP's ([`audio`](audio)), whose primary module does that mapping, and loads and calibrates the speaker protection through mainline's CS35L41 driver |
| `android.hardware.soundtrigger@2.1` (Samsung's `sound_trigger.primary`) | Cirrus's driver for the CS48L33's DSP, its hotword firmware, through `libscc_sthal` | `android.hardware.soundtrigger3`, in the audio HAL's service ([`SoundTrigger.h`](audio/SoundTrigger.h)): the same firmware, through mainline's CS48L32 driver; Google's kind of hotword model only |
| `android.hardware.graphics.composer@2.4` (`hwcomposer.msmnile`), `vendor.qti.hardware.display.*`, `vendor.display.*` | sde | `android.hardware.graphics.composer3`: drm_hwcomposer |
| `android.hardware.graphics.mapper@3.0`/`4.0`, `vendor.qti.hardware.display.allocator` | ion, kgsl | `android.hardware.graphics.allocator` and the stable-C mapper: minigbm |
| `android.hardware.keymaster@4.0` (and StrongBox) | Keymaster in the TEE, through qseecom | `android.hardware.security.keymint`: software, or on the same trusted app with `GTS6LWIFI_SECURE_KEYS=true` ([keymint/](keymint/README.md)) |
| `android.hardware.gatekeeper@1.0` | qseecom | `android.hardware.gatekeeper`: as KeyMint |
| `android.hardware.health@2.1` (Samsung's) | Samsung's battery and charger drivers; the charge cycles and the battery's capacity left come from Samsung's framework, which writes them back to the driver | `android.hardware.health`: AOSP's, which reads the power supplies (the SM5705's fuel gauge, the USB port, its MUIC, and a charging dock, its charger's second input), built with a charge cycle counter and the time to full ([`health`](health)) |
| `android.hardware.power` (Samsung's, AIDL), `vendor.samsung.hardware.miscpower@2.0` | | `android.hardware.power`: Google's Pixel HAL on libperfmgr ([`pixel`](pixel), as AOSP last released it), configured by [`power/powerhint.json`](power/powerhint.json): CPU and GPU frequency floors and caps for Android's hints, hint sessions (ADPF), and double tap to wake (its DOUBLE_TAP_TO_WAKE mode enables the touchscreen as a wakeup source; stock's touchscreen driver took Samsung's "aot_enable" setting instead). Unlike stock's, it tells games how much of the CPUs' speed is left (CPU headroom) |
| | Stock has no power statistics HAL | `android.hardware.power.stats`: this tablet's own ([`powerstats`](powerstats)): how long the SoC, the DSPs, the CPUs, the GPU, the display, the video codec, the camera, the storage and USB were in their power states, from the kernel. No energy: the tablet has nothing that measures its supplies' |
| `vendor.samsung.hardware.thermal@1.0` | | `android.hardware.thermal`: Google's Pixel HAL ([`pixel`](pixel)), configured by [`thermal/thermal_info_config.json`](thermal/thermal_info_config.json): the kernel's thermal zones, with the skin temperature estimated from the board's thermistors (stock's model); AOSP's example reports made-up temperatures |
| `android.hardware.drm@1.3` (ClearKey, Widevine) | Widevine L1: qseecom | `android.hardware.drm`: ClearKey only |
| `android.hardware.cas@1.2` | | `android.hardware.cas`: AOSP's |
| `android.hardware.media.omx@1.0`, `samsung.software.media.c2@1.0` | Venus's downstream driver | `android.hardware.media.c2`: AOSP's software codecs, and the hardware video codecs ([`media`](media)): v4l2_codec2's V4L2 components over mainline's Venus driver, as the AIDL component store `default`, with stock's codecs' limits, listing only those a V4L2 device can run |
| `vendor.samsung.hardware.camera.provider@4.0`, `vendor.qti.hardware.camera.device@1.0` | The downstream camera drivers | `android.hardware.camera.provider`: this device's ([`camera/hal`](camera/hal)), over upstream libcamera and mainline's CAMSS driver, with stock's decoded tuning for libcamera's software ISP ([`camera`](camera)) |
| `android.hardware.sensors@2.0` (multi-HAL) | The SLPI's sensor core, through Qualcomm's sscrpcd | `android.hardware.sensors`: AOSP's multi-HAL, with this device's sub-HAL ([`sensors/hal`](sensors/hal)), a QMI client of the sensor core, which hexagonrpcd serves its files ([`sensors`](sensors)): Android's standard sensors, and the sensor core's others as vendor sensors; and a sub-HAL for the grip sensors ([`sensors/grip`](sensors/grip)), over the kernel's IIO driver, one for the touchscreen's single tap with the screen off ([`sensors/tap`](sensors/tap)), one for the S Pen ([`sensors/spen`](sensors/spen)), with an AIDL interface for the pen's app, and AOSP's for the sensors of Bluetooth and USB devices |
| `android.hardware.contexthub@1.0` | The SLPI's CHRE | None |
| `android.hardware.gnss@2.1` (Qualcomm's), `vendor.samsung.hardware.gnss@2.0` | The modem's location engine, through Qualcomm's location stack | `android.hardware.gnss`: this device's ([`gnss`](gnss)), a QMI client of the modem's location service |
| `android.hardware.vibrator` (AIDL, sysfs), `vendor.samsung.hardware.vibrator@2.2` | The downstream motor driver (msm_vibrator: a coin motor on a regulator) | `android.hardware.vibrator`: this device's ([`vibrator`](vibrator)), over mainline's regulator-haptic input device |
| `vendor.samsung.hardware.light` | | Not needed: drm_hwcomposer sets the backlight |
| `android.hardware.usb@1.3` | Samsung's CCIC driver's sysfs | `android.hardware.usb`: this tablet's (`usb/`), over the kernel's Type-C port (`/sys/class/typec`) and its two chips' attributes, for Settings' USB preferences, turning USB data or charging off, power profiles, DisplayPort's state, and moisture warnings. `android.hardware.usb.gadget`: this tablet's ([`usb/gadget`](usb/gadget)), over the configfs gadget that init sets up |
| `vendor.samsung.hardware.biometrics.fingerprint@3.0` | The sensor's trusted app, through qseecom; the panel's finger mask in Samsung's display driver | With `GTS6LWIFI_SECURE_KEYS=true`, `android.hardware.biometrics.fingerprint`: this device's ([`fingerprint`](fingerprint)), on the same trusted app, with the light by SystemUI. Unlike stock's, a lockout survives a restart |
| `android.hardware.memtrack@1.0` | kgsl | Not needed (optional) |
| `android.hardware.configstore@1.1`, `android.hardware.atrace@1.0`, `android.hardware.dumpstate@1.1`, `android.hardware.neuralnetworks@1.3` | | Not needed: deprecated, or optional |

## Qualcomm's and Samsung's own HALs

The rest serve Qualcomm's and Samsung's own software, not AOSP's, which calls
none of them:

* `vendor.qti.*`: display colour and post-processing (`vendor.display.*`),
  performance (`perf`, `iop`), the TEE (`qseecom`, `tui_comm`), DSP and data
  services, IMS, location, FM, computer vision (`scve`, `cvp`, `vpp`), and
  configuration stores.
* `vendor.samsung.*`: Samsung's TEE apps (`security.*`, `tlc.*`, `authfw`),
  `snap`, `hqm`, `hyper`, `sysinput`, `media.converter`, and the Wi-Fi
  extensions above.

Converting them to AIDL would give interfaces nothing calls, and no
implementation: what a HAL does has to be written for the mainline drivers
anyway. Should one become useful, its interface can be recovered from its
HIDL library (the descriptor, and the methods in transaction order) and
defined in AIDL for a new implementation.

## Why the hotspot needed a Wi-Fi HAL

Android sets the country code through the Wi-Fi HAL's access point interface
(`IWifiApIface.setCountryCode`) before it starts an access point, and
refuses to start one on 5 GHz if it can't (`SoftApManager`). Without a Wi-Fi
HAL, the hotspot only ran on 2.4 GHz. Samsung's HAL is AOSP's Wi-Fi HAL
around Qualcomm's library, which sets it with Qualcomm's vendor commands;
this device's library sets it with nl80211's `NL80211_CMD_REQ_SET_REG`,
which cfg80211 applies from `regulatory.db`.
