# SELinux policy

- `.` (this directory): the tablet's own labels and rules.
- `dragonboard/`: from `device/linaro/dragonboard/sepolicy` (android17-release,
  57c0fe5; the same in android-17.0.0_r2), what this tablet needs of db845c's
  policy: rmtfs, tqftpserv, the Bluetooth address, and graphics. Left out:
  the domains of tools that aren't here, db845c's addresses, the camera
  server's access to all of `/dev`, crash_dump's to Bluetooth's data, the
  kernel's to make device nodes, and wpa_supplicant's to the system's Wi-Fi
  data, for which it had to be marked as violating the separation of system
  and vendor.
- `minigbm_msm/`: `device/linaro/dragonboard/shared/graphics/minigbm_msm/sepolicy`,
  without the label for `/system/lib*/libdrm.so`; `dragonboard/` labels the
  vendor copy.
- `pixel-power-libperfmgr/`: `hardware/google/pixel-sepolicy/power-libperfmgr`
  (android16-qpr2-release, a40de68), the policy for the power HAL
  ([`../pixel`](../pixel)), without what Pixel's own hardware needs (its
  display daemon's socket, `vendor_sched`) and the statsd client; with the
  GPU's frequency limits and the thermal HAL's client.
- `pixel-thermal/`: `device/google/gs-common/thermal/sepolicy/thermal_hal`
  (main, 755a64e), the policy for the thermal HAL, without the logging and
  control scripts, Tensor's debugfs and the statsd client.

Vendor policy must not use `coredomain` or label files on the system partition:
AOSP's Treble labeling check rejects db845c's tinymix domain and its label for
the system's libdrm, which this tablet doesn't use.

The tablet's settings app and the S Pen's have their domains in
[`../sepolicy_system_ext`](../sepolicy_system_ext). How to see what would be
denied, and to enforce the policy: [Security](../README.md#security).
