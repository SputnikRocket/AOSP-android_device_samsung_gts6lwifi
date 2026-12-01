# SELinux policy

- `.` (this directory): the tablet's own labels and rules.
- `dragonboard/`: `device/linaro/dragonboard/sepolicy` (android17-release,
  57c0fe5), the policy for db845c's Qualcomm userspace (rmtfs, tqftpserv,
  pd-mapper, qrtr) and graphics, without `tinymix.te` and the
  `/system/bin/tinymix` label.
- `minigbm_msm/`: `device/linaro/dragonboard/shared/graphics/minigbm_msm/sepolicy`,
  without the label for `/system/lib*/libdrm.so`; `dragonboard/` labels the
  vendor copy.
- `pixel-power-libperfmgr/`: `hardware/google/pixel-sepolicy/power-libperfmgr`
  (android16-qpr2-release, a40de68), the policy for the power HAL
  ([`../pixel`](../pixel)), without what Pixel's own hardware needs (its
  display daemon's socket, `vendor_sched`) and the statsd client; with the
  GPU's frequency limits, the energy-aware scheduling switch and the thermal
  HAL's client.
- `pixel-thermal/`: `device/google/gs-common/thermal/sepolicy/thermal_hal`
  (main, 755a64e), the policy for the thermal HAL, without the logging and
  control scripts, Tensor's debugfs and the statsd client; it may read
  `vendor.thermal.config`, which `dragonboard/` labels.

What was left out fails AOSP's Treble labeling check, enforced from board
API level 202604: vendor policy must not use `coredomain` or label files on
the system partition. The device uses neither tinymix nor a system libdrm.
