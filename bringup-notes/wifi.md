# Wi-Fi

wpa_supplicant and hostapd over nl80211, with a Wi-Fi HAL and overlays for
station, hotspot and Wi-Fi Direct. The HAL sets wake on WLAN, so the tablet
stays connected while it sleeps.

See also: the kernel tree's bringup-notes/wifi.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

- 2026-11-26 `ff6c24e` **Add Wi-Fi, hotspot, Wi-Fi Direct and Bluetooth for the WCN3998**
  The WCN3998's WLAN is on the upstream ath10k_snoc driver, so, as on db845c,
  wpa_supplicant (with its own AIDL init service) and hostapd drive it over
  nl80211, with their stub libraries and no vendor Wi-Fi HAL. android17 no
  longer defines wpa_supplicant.conf for an upstream driver: generate it as
  the SoC vendors' trees do. Wi-Fi Direct goes through wpa_supplicant's P2P
  device (p2p-dev-wlan0); P2P stays enabled, unlike db845c's overlay.

- 2026-11-26 `dde84fe` **Install the modem's firmware next to the WLAN firmware**
  The modem, which runs the WCN3998's WLAN firmware, never started: its
  firmware isn't on the firmware partition (apnhlos) the other remote
  processors load from, but on its own modem partition. It fetches the WLAN
  firmware, wlanmdsp.mbn, over QRTR from tqftpserv, which looks for it next to
  the modem's own firmware only, and Samsung's is on neither partition but on
  the stock vendor one: the two have to share a directory.

- 2026-11-26 `d7de272` **Take the stock supplicant settings that apply to an upstream driver**
  Allow protected management frames (pmf=1), which WPA3 transition networks
  use, and keep Samsung's Wi-Fi Direct channels: listen on 2.4 GHz channel 1,
  operate on 5 GHz channel 149, and let clients join on any channel.

- 2026-11-30 `63fbfc8` **Load the Wi-Fi stack's kernel modules from /vendor**
  The kernel now builds cfg80211, mac80211 and ath10k as modules, so that
  cfg80211 reads its regulatory database from /vendor/firmware as it loads:
  built in, it asked at 0.4 s, before /vendor was mounted, and no country's
  rules (and no 5 GHz access point channel) ever applied. Take the modules
  from the kernel build's modules artifact, in $(TARGET_KERNEL_DIR)/modules,
  install them in /vendor/lib/modules, and modprobe them in post-fs.

- 2026-11-30 `e6316e9` **Tell the Wi-Fi service the chip does 5 GHz**
  The kernel now opens the 5 GHz access point channels (36-48, 149-165), but
  Settings still offered no 5 GHz hotspot ("Can not start softAp with band
  5Ghz not supported"): the Wi-Fi service's config_wifi5ghzSupport defaults to
  false. Overlay the Wi-Fi service's resources: dual band, 802.11ac for the
  access point, and, with no telephony to take a country from, the country
  from the access points around, which a 5 GHz access point needs.

- 2026-11-30 `4ffbccc` **Keep the kernel modules' signatures**
  The vendor build stripped the Wi-Fi stack's modules again, which drops the
  signature the kernel CI appends ("module verification failed: signature
  and/or required key missing - tainting kernel"). They come stripped from the
  CI already.

- 2026-11-30 `5c12b53` **Load Bluetooth's UART driver from /vendor with the Wi-Fi stack**
  The kernel builds hci_uart (with btqca) as a module: install it with the Wi-
  Fi stack's modules and modprobe it in post-fs, so that hci_qca's first
  setup, which was at 0.6 s, finds the controller's firmware in
  /vendor/firmware/qca and a UART that has settled since its probe.

- 2026-11-30 `8813338` **Add AOSP's Wi-Fi HAL, with a vendor library over nl80211**
  Android sets the country code through the Wi-Fi HAL's access point interface
  before it starts an access point, and refuses to start one on 5 GHz if it
  can't: without a Wi-Fi HAL the hotspot only ran on 2.4 GHz.

- 2026-12-01 `1a726cc` **Wi-Fi: Report the usable channels, and keep the hotspot off channel 165**
  With the station stopped, Android may have no country to give the access
  point, and the regulatory domain is the world's, where no 5 GHz channel
  allows an access point. A hotspot on "2.4 and 5 GHz" then failed: with no
  list of usable channels from the HAL, hostapd was set up on channel 165, 40
  MHz wide, which isn't allowed.

- 2026-12-01 `758f981` **Wi-Fi and modem: Wait longer for the WLAN firmware, log rmtfs's requests**
  The modem could restart once at boot, 40 s after it started, and wlan0 then
  appeared after the Wi-Fi HAL had given up waiting (three times 10 s): Wi-Fi
  stayed off until turned off and on. Wait 20 s each time, about a minute in
  all. rmtfs, which serves the modem its file system, logged nothing during
  the modem's failed starts: run it with -v, which logs each request. Let
  rmtfs and tqftpserv write to the kernel log, and tqftpserv reach the
  firmware partition through its link, which it was denied.

- 2026-12-02 `c4b197d` **wifi: Set the country code from wpa_supplicant**
  Android sets the country code through wpa_supplicant too
  (ISupplicantStaIface.setCountryCode), which sends the driver command
  "COUNTRY <alpha2>". Without a vendor library, wpa_supplicant has no driver
  commands, and every attempt failed ("Failed to set country code"). Give it a
  library of this device's, from Cuttlefish's: COUNTRY sets the regulatory
  domain through nl80211 (NL80211_CMD_REQ_SET_REG), as the driver's
  set_country does.

- 2026-12-02 `540e5df` **wifi: Build the driver commands with wpa_supplicant's driver flags**
  The build failed: wpa_driver_nl80211_ops is declared only with
  CONFIG_DRIVER_NL80211, which the library didn't have. Take wpa_supplicant's
  own driver flags (wpa_supplicant_driver_cflags_default), so that its headers
  declare it and lay out its driver's data as in wpa_supplicant itself.

- 2026-12-08 `dd4a4f0` **sepolicy: Label the charger's and Wi-Fi's wakeup sources**
  system_suspend was denied reading the names of two wakeup sources: the
  charger's own (1-0049), which wakes the tablet every 30 s while plugged in
  to check the battery's temperature, and the Wi-Fi controller's, which its
  driver made again when the firmware restarted. Label both sysfs_wakeup, as
  the others are.

- 2026-12-08 `52f1376` **WifiOverlay: Offer WPA3 for the access point**
  Stock offers WPA2 only. hostapd does SAE, and with the kernel's PMF peer
  flag for WCN3990 the WLAN firmware handles WPA3 peers' protected management
  frames: declare SAE support for the access point.

- 2026-12-15 `15f5509` **Format the C++ sources in AOSP's clang-format style**
  Ran clang-format with the style of AOSP's hardware/interfaces (Google,
  4-space indent, 100 columns, left-aligned pointers), with include order left
  alone. It rewrapped lines in the HALs and tests.

- 2026-12-16 `61eccff` **wifi: Wake on WLAN, so the tablet stays connected while it sleeps**
  Without wake on WLAN triggers, cfg80211 leaves the network at every suspend
  (and stops an access point), so the tablet reconnected at every wake and
  missed what came in between. ath10k's firmware for the WCN3998 supports wake
  on WLAN, but nothing set it.

- 2026-12-22 `af939a6` **sepolicy: Let the Wi-Fi HAL ask for its interface on Linux 6.13 and later**
  Since Linux 6.13, SELinux checks the messages on a netlink route socket
  themselves (the "nlmsg" permission, by message type), no longer nlmsg_read
  and nlmsg_readpriv. The Wi-Fi HAL's library follows the interface's MAC and
  IPv4 addresses for wake on WLAN, and its question for the interface
  (RTM_GETLINK) was denied: only logged while SELinux is permissive, but a
  user build of a GSI enforces it. Allow the two messages it sends.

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

- 2026-12-25 `d38f028` **boot: Leave out what Android 17 has as its default**
  With the launch level at 37, more is Android's default, and nothing here has
  to ask for it: device features, properties, and build variables.

- 2026-12-27 `41d23f9` **wifi: Use a random MAC address for each network**
  Android's default for new devices, which AOSP leaves off unless the device
  asks for it. To be tested.

- 2026-12-27 `bd43e4d` **wifi: Use the factory's MAC address**
  The tablet's own address, from wifi/.mac.info on stock's efs partition, as
  stock's macloader gives it to stock's driver. It had the WLAN firmware's, or
  a random one at each boot. Needs the kernel's `mac_address` parameter. To be
  tested.

- 2026-12-28 `2587ec3` **wifi/hal: Move the nl80211 requests to a file of their own**
  For the files that come next. Nothing changes.

- 2026-12-28 `2d14faa` **wifi: Let the hotspot run while connected to a network**
  The hotspot gets an interface of its own, wlan1. Whether it can be on
  another channel than the network depends on the firmware. To be tested; to
  go back without a build, set
  `persist.vendor.debug.wifi.hal.preset_interface_combination_idx` to 0 and
  restart.

- 2026-12-28 `0e17ba6` **wifi/hal: Offer the firmware's packet filter to Android**
  Android's network stack installs it by itself when the HAL says that there
  is one. Needs the kernel's vendor command. To be tested.

- 2026-12-28 `89fd890` **wifi/hal: Report statistics of the link and the radio**
  From nl80211's station and survey records. Tried on simulated radios
  (mac80211_hwsim); to be tested on the tablet.

- 2026-12-28 `8d4a8fc` **wifi/hal: Tell Android when the signal leaves a range**
  With nl80211's connection quality monitor. Tried on simulated radios; to be
  tested on the tablet.

- 2026-12-28 `df3b471` **wifi: Let the firmware look for the saved networks**
  Needs the kernel's scheduled scans. To be tested.

- 2026-12-28 `df9de40` **wifi: Connect and roam faster**
  802.11r, WPA3's hash to element, Easy Connect's key exchange, a first scan
  of the last networks' channels only, and stock's 72 hours for enterprise
  networks' keys. To be tested.

- 2026-12-28 `639e239` **wifi: Pick the hotspot's channel by how busy it is, and offer OWE**
  If the hotspot doesn't start any more, look for "ACS" in hostapd's log: it
  needs the survey of every channel. To be tested.

- 2026-12-28 `c9fcb4b` **wifi: Use a random address for each Wi-Fi Direct group**
  The address used to find other devices stays the factory's. To be tested.

- 2026-12-28 `8e0c2ae` **wifi/hal: Measure the distance to access points**
  Android's Wi-Fi RTT, which stock didn't offer to apps, with access points
  that support 802.11mc. Tried on simulated radios (mac80211_hwsim); to be
  tested on the tablet. All distances may be off by the same amount, as the
  radio's own delay isn't calibrated here: an app that ranges two known
  distances shows it.

- 2026-12-28 `c8c935f` **wifi/hal: Add Wi-Fi Aware: discovery and messages**
  As stock has it, one at a time with Wi-Fi Direct, and next to the station.
  No data connections between the devices yet. Tried against a simulated
  firmware in mac80211_hwsim; to be tested on the tablet, with a second device
  that has Wi-Fi Aware. "Wi-Fi Aware: request N failed" in the log has the
  firmware's reason.

- 2026-12-28 `f8f8b73` **wifi/hal: Log how many Wi-Fi Aware data connections the firmware can have**
  In the log as Aware starts: "Wi-Fi Aware: the firmware could have N data
  interfaces". If N isn't 0, the data connections can be added to ath10k.

- 2026-12-30 `c693731` **firmware: Take the WLAN description for firmware with one channel report each**
  The survey had numbers for the channel in use only, and hostapd couldn't
  compare the channels for the hotspot. To be tested: `iw dev wlan0 survey
  dump` after a scan has noise and times for every scanned channel, and "chan
  info: invalid frequency 0" is gone from the kernel's log.

- 2026-12-30 `e600aea` **wifi/hal: Take Wi-Fi Aware's session numbers as the bytes that they are**
  No subscription could be ended, as numbers from 128 on reached the firmware
  with their sign extended. VTS's StartSubscribeRequest should pass now.

- 2026-12-30 `d68976f` **wifi/hal: Only watch the signal of a connection**
  Android expects an error without one: VTS's RSSIMonitoring should pass now.

- 2026-12-30 `d23da1d` **sepolicy: Don't log the Wi-Fi HAL's looks for interfaces that aren't there**
  Nothing was broken: the kernel looks for a module named like the interface.

- 2026-12-30 `5b28311` **patches: Fix hostapd's crash with both bands allowed**
  The hotspot on "2.4 and 5 GHz" took Wi-Fi down with it. It happened without
  survey data for the channels, which there is now, too. Tried on simulated
  radios; to be tested on the tablet.

- 2026-12-30 `f5dd028` **patches: Put the hotspot on the channel of the Wi-Fi connection**
  Build 181's hotspot was invisible next to a connection on another channel.
  Now it shares the connection's channel, as on stock, except for radar
  channels, where it reports an error. Tried on simulated radios; to be tested
  on the tablet: another device finds the hotspot while the tablet is
  connected, and again after the tablet changes networks.
