# Bluetooth

The default AIDL Bluetooth HAL over the kernel's HCI user channel, with the
device's address set at boot. The stack encodes music on the CPU: SBC, AAC,
Opus, aptX, aptX HD, aptX Low Latency, aptX Adaptive and Samsung's SSC
(patches), LDAC and LHDC 5. Calls take their sound over HCI, in CVSD, mSBC or
LC3 (to be tested). No LE Audio: by the log of build 163, the controller has no
isochronous channels. Off at first, in the tablet's settings: SBC at a higher
bit rate (works on build 181), music on two headphones at once, and the tablet as
a speaker for other devices (both to be tested).

See also: the kernel tree's bringup-notes/bluetooth.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-26 `ff6c24e` **Add Wi-Fi, hotspot, Wi-Fi Direct and Bluetooth for the WCN3998**
  The WCN3998's WLAN is on the upstream ath10k_snoc driver, so, as on db845c,
  wpa_supplicant (with its own AIDL init service) and hostapd drive it over
  nl80211, with their stub libraries and no vendor Wi-Fi HAL. android17 no
  longer defines wpa_supplicant.conf for an upstream driver: generate it as
  the SoC vendors' trees do. Wi-Fi Direct goes through wpa_supplicant's P2P
  device (p2p-dev-wlan0); P2P stays enabled, unlike db845c's overlay.

- 2026-11-26 `52adaa9` **Stop exporting the Linaro linux-firmware namespace**
  The build failed in kati with two rules for vendor/firmware/qca/crbtfw21.tlv
  (and qca/crnv21.bin): Soong makes install rules for every module of an
  exported namespace, not only for those in PRODUCT_PACKAGES, and the Linaro
  package's linux-firmware has its own Bluetooth files at the paths Samsung's
  go to.

- 2026-11-27 `8527e48` **Label the remote processors' wakeup sources, let set_bdaddr stat cmdline**
  system_suspend reads the names of all wakeup sources, and those of the
  remote processors were labeled sysfs_remoteproc with the rest of their
  devices; label them sysfs_wakeup as db845c does. set_bdaddr.sh greps the
  serial number from /proc/cmdline, and grep stats the file before reading it,
  which db845c's policy doesn't allow.

- 2026-11-30 `859e2d0` **Enable the Bluetooth profiles**
  The Bluetooth stack only enables the profiles it's told to, and none were:
  pairing worked, but A2DP never connected and audio stayed on the speaker.
  Enable db845c's set, less the ones that need a SIM or telephony (SIM access,
  the message server), keep LE Audio off as db845c does, and give the tablet a
  computer/tablet class of device.

- 2026-11-30 `5c12b53` **Load Bluetooth's UART driver from /vendor with the Wi-Fi stack**
  The kernel builds hci_uart (with btqca) as a module: install it with the Wi-
  Fi stack's modules and modprobe it in post-fs, so that hci_qca's first
  setup, which was at 0.6 s, finds the controller's firmware in
  /vendor/firmware/qca and a UART that has settled since its probe.

- 2026-11-30 `0fb7fb3` **Keep the framework and Bluetooth settings on /vendor**
  The framework settings were a static overlay (DEVICE_PACKAGE_OVERLAYS),
  compiled into the system's framework-res, and the Bluetooth profiles product
  properties: a generic system image (GSI) has neither. Put the framework
  settings in a runtime resource overlay on /vendor, as the Wi-Fi ones already
  are, and the Bluetooth profiles and class of device in vendor properties
  (bluetooth_config_prop, which vendor init sets).

- 2026-11-30 `d509d32` **Tidy set_bdaddr.sh and a few comments**
  Use $(...) in set_bdaddr.sh, as shellcheck suggests; the fstab says the data
  partitions have to be blank, not formatted in TWRP (README.md explains why),
  and the command line's limit no longer mentions a kernel CI boot image.

- 2026-12-01 `b8b9ad8` **device: Turn on the Bluetooth battery service client**
  It shows the battery level of Bluetooth LE devices (keyboards, mice,
  earbuds), and isn't LE Audio, which stays off: it was off only as part of
  db845c's set. LineageOS's tree for the LTE model turns it on too.

- 2026-12-23 `81eb3ab` **audio: Surround sound, for media on the speakers and for Bluetooth**
  See audio.md: it is applied to what goes to headphones and speakers over
  A2DP.

- 2026-12-25 `d38f028` **boot: Leave out what Android 17 has as its default**
  With the launch level at 37, more is Android's default, and nothing here has
  to ask for it: device features, properties, and build variables.

- 2026-12-26 `879486d` **storage: Mount stock's efs partition read-only**
  Samsung's factory left the tablet's Bluetooth address on efs, which stock
  mounts at /mnt/vendor/efs, not on sec_efs (stock's /efs), which is mounted
  already. Mount it as sec_efs is: read-only, without replaying its journal,
  never written, and nofail, as nothing needs it to boot. It has a label of
  its own, so that the services that read sec_efs can't read it.

- 2026-12-26 `d78a1dc` **bluetooth: Don't run set_bdaddr.sh as root**
  db845c's service runs it as root. All it needs is NET_ADMIN, for the
  kernel's Bluetooth management interface, and the group system, for
  /proc/cmdline. Run it as bluetooth instead, whose group also owns the
  factory's Bluetooth address on stock's efs partition: root without
  DAC_OVERRIDE couldn't read that.

- 2026-12-26 `b276f5c` **bluetooth: Use the factory's Bluetooth address**
  The controller got a random static address, derived from the serial number.
  Give it the one Samsung's factory assigned to the tablet, from
  bluetooth/bt_addr on stock's efs partition, which stock and LineageOS use
  (ro.bt.bdaddr_path). If it is missing, malformed, or all zeros or ones, fall
  back to the address from the serial number.

- 2026-12-27 `37f5109` **device: Declare MIDI support**
  Android starts its MIDI service, and hands it the USB devices, only with
  android.software.midi, which AOSP's list for tablets doesn't have: a MIDI
  keyboard on USB-C or Bluetooth LE didn't reach any app, nor did the USB MIDI
  mode in Settings. The kernel has the USB drivers for both ends. Stock
  declares it too, by LineageOS's tree.

- 2026-12-27 `af8044f` **sepolicy: Label the Bluetooth UART's wakeup source**
  The kernel lets the controller wake the tablet, to be tested; system_suspend
  reads its wakeup source.

- 2026-12-27 `7d5677f` **bluetooth: Let the Bluetooth HAL use rfkill**
  AOSP's HAL blocks Bluetooth through /dev/rfkill while it's off, which only
  root could open ("unable to open /dev/rfkill: Permission denied"). Bluetooth
  worked without. To be tested.

- 2026-12-28 `d694f63` **audio: Surround sound for the 24-bit Bluetooth codecs, too**
  It was only applied to 16-bit sound: with aptX HD, LDAC and LHDC the setting
  did nothing. Tried on a PC with the module on a made-up port.

- 2026-12-28 `25f1134` **bluetooth: Calls and the microphone over Bluetooth headsets**
  The hands-free profile had no ports in the audio policy, and its sound was
  left to a link between the controller and the ADSP that nothing sets up. It
  goes over HCI now. To be tested with a headset, first that the controller's
  firmware sends the sound that way.

- 2026-12-28 `b926632` **bluetooth: Turn on Opus**
  Off by default in Android, which also dropped it whenever sound started that
  didn't ask for low latency: a patch keeps it if the user picked it.

- 2026-12-28 `b039ca1` **bluetooth: Add aptX Low Latency**
  A patch to the Bluetooth stack: aptX's encoder with the codec's own IDs,
  smaller packets and the setting of the headphones' buffer. Tried on a PC with
  the stack's codec sources. To be tested with headphones that have it.

- 2026-12-28 `aba7ece` **bluetooth: Add Samsung's Scalable codec**
  The codec of the Galaxy Buds (SSC), with a free encoder: a patch to the
  Bluetooth stack. Tried on a PC, where its sound is within 0.2 dB of stock's
  encoder's at 44.1 and 48 kHz. To be tested with earbuds.

- 2026-12-28 `96efffe` **bluetooth: Add aptX Adaptive**
  The codec's first release, with an encoder of our own: a patch to the
  Bluetooth stack. Tried on a PC, where its frames were compared to the bit with
  those of stock's encoder. To be tested with headphones.

- 2026-12-28 `559facb` **bluetooth: Offer high quality SBC**
  SBC's Dual Channel mode, at up to 552 kbit/s instead of 328, for devices with
  nothing better: a patch to the Bluetooth stack and a switch in the tablet's
  settings. Tried on a PC with the stack's SBC sources: 14 dB less noise with
  pink noise in stereo. To be tested with headphones, as some don't cope.

- 2026-12-28 `814ff70` **bluetooth: Let the tablet be a Bluetooth speaker**
  AOSP's A2DP sink and AVRCP controller, off unless turned on in the tablet's
  settings, with the audio focus taken as the sound starts. To be tested. If the
  sound stays silent, suspect the overlay for the focus
  (rro_overlays/BluetoothOverlay).

- 2026-12-28 `57beaaf` **bluetooth: Play to two headphones at once**
  Stock's Dual Audio, off unless turned on in the tablet's settings: a patch to
  the Bluetooth stack. Only its check of which devices can share a stream was
  tried on a PC. To be tested with two headphones: if the second stays silent,
  look for "active_peer" and "Dual Audio" in the log. It isn't started if its
  highest bitpool is below the active one's.

- 2026-12-29 `da80daf` **bluetooth: Fix the build of the codec patches' tests**
  net_test_stack_a2dp_codecs_native didn't build with build 179, by a comparison
  in SSC's test. Two more errors of that kind were found with Android's warnings
  turned on on a PC. Only tests change.

- 2026-12-30 `243d466` **bluetooth: Play a phone's sound, and show its media controls**
  As a Bluetooth speaker, build 181 paused the phone at once: Android 17's new
  MediaAudioServer doesn't read the overlay's setting for the audio focus. A
  patch has it read that, and posts a notification, from which SystemUI makes
  the media controls. To be tested: "canAutomaticallyRequestFocus(): true" in
  the log, sound, and the controls in the quick settings.
