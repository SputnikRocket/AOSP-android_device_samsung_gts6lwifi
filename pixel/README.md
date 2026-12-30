# Pixel thermal and power HALs

Google's thermal HAL (`android.hardware.thermal-service.pixel`) and power HAL
on libperfmgr (`android.hardware.power-service.pixel-libperfmgr`), as AOSP
last released them: `platform/hardware/google/pixel`, branch
`android16-qpr2-release`, commit `b38821afd45b12490078d82b1abf7878cfe147fd`.
Android 17's manifest no longer has the project. Both are configured by JSON
files rather than code, and LineageOS uses them on this tablet's LTE model
too.

The layout is upstream's: `thermal/` and `power-libperfmgr/`, without
Google's `OWNERS` and `TEST_MAPPING` files. This tablet's configuration is
outside, in [`../thermal`](../thermal) and [`../power`](../power), and their
SELinux policy in [`../sepolicy`](../sepolicy) (`pixel-thermal/`,
`pixel-power-libperfmgr/`).

## Changes for Android 17

- **No Pixel atoms.** Both HALs reported to statsd with Pixel's own atoms
  (`pixelstats`, `pixelatoms`), which went with the project.
  - Power: `aidl/MetricUploader.*` removed, as LineageOS's fork
    (`LineageOS/android_hardware_google_pixel`, `lineage-24.0`) does.
  - Thermal: `utils/thermal_stats_helper.*` keeps its residency stats (for
    the HAL's dump) and its checks for abnormal sensors, which it now logs;
    the abnormality kinds are defined locally, as Pixel's atom numbers them.
- **`<algorithm>`** included where it is used: the C++ library of Android 17
  QPR2 no longer brings it along with others.
- **Power HAL interface 7**, Android 17's: its `AUDIO_PERFORMANCE` session
  mode is declared and not supported, as in LineageOS's fork.
- **CPU headroom** (`aidl/CpuHeadroom.*`), which the HAL left unsupported: from
  `/proc/stat` and cpufreq's statistics, read five times a second while an app
  asks for it. The GPU's stays unsupported: the kernel doesn't tell how busy
  it is outside debugfs.
- **Hints that depend on another**: a node action in `powerhint.json` can name
  an `EnableHint` or a `DisableHint`, and then only applies while that hint is
  on or off, whichever of the two starts or ends first. The heat limits for
  games need it: libperfmgr's `MaskHint` only holds back hints that start
  later. Neither hint may have a timeout.
- **Tests that expect a Pixel.** `libperfmgr_test` skips what overrides flags,
  which are read-only in this build; `libadpf_test` skips the check of the
  Pixel kernel's `/proc/vendor_sched`, and uses its own ADPF profile rather
  than this device's, which has no heuristic boost.

The power HAL takes `google.hardware.power.extension.pixel` from
`hardware/google/interfaces`, which Android 17 still has (imported by this
device's Soong namespace).

## Updating

Diff against the upstream commit above. The changes are the commits that
follow "pixel: Import the Pixel thermal and power HALs from AOSP" in this
directory's history.
