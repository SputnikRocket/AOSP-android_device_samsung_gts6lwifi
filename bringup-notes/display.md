# Display

drm_hwcomposer on the kernel's display, with stock's brightness curve over
Samsung's levels, the high brightness mode in bright light, and the display's
own configuration (display_port_0.xml). A display over USB-C can be a desktop
of its own: desktop windowing on external displays, with freeform windows; the
tablet's own display stays a tablet.

See also: the kernel tree's bringup-notes/display.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, with what its message says it does.

- 2026-11-26 `7ff305b` **Let the composer set the backlight**
  The brightness slider did nothing. drm_hwcomposer finds the panel's
  backlight in /sys/class/backlight and tells Android it can set the
  brightness, so Android sends it there rather than to a lights HAL. It runs
  as system, though, and the brightness and bl_power files belong to root, so
  every write failed. Give both to system in ueventd.

- 2026-11-26 `1b7a454` **Label the backlight for the composer**
  drm_hwcomposer writes the panel's brightness and bl_power, which were
  labelled sysfs_gpu with the rest of the display subsystem, and SELinux
  denied the writes (only logged while permissive). Give the backlight device
  its own type and let the composer read and write it.

- 2026-12-01 `dc0b903` **Display: The panel's brightness in nits, with stock's defaults and limits**
  Tell the display manager how bright the panel is (display_port_0.xml:
  drm_hwcomposer reports no EDID for it, so SurfaceFlinger knows the primary
  display by its port, 0). The kernel's panel driver sets the brightness
  linearly in nits, from 2 (0.0) to 360 (1.0).

- 2026-12-07 `87f06ab` **display: Add automatic brightness, with stock's curve**
  From the light sensor, which the sensors HAL now provides: stock's curve
  (its framework overlay's levels, as LineageOS's tree for the LTE model has
  them) on this panel driver's scale, 2 to 360 nits. It reaches the panel's
  maximum at 2000 lux, where stock goes on into its high brightness mode,
  which the driver doesn't have.

- 2026-12-07 `bdb6e7f` **display: Use stock's brightness levels and curves**
  The kernel's panel driver now has Samsung's 256 brightness levels, as
  stock's driver does (kernel run 82 on; earlier kernels count tenths of a nit
  and don't match this). Give the display manager stock's brightness as
  LineageOS's tree for the LTE model has it: each level's nits from stock's
  framework overlay, its default (level 125), dim level (17) and thermal
  limits (206 and 140), and its automatic brightness curve, level for level.
  drm_hwcomposer sets level int(255 * brightness), so each level's brightness
  is the middle of its range.

- 2026-12-07 `0014ed5` **sepolicy: X8's denials**
  * Upstream Mesa's drivers load libaconfig_storage_read_api_cc from the
  vendor partition into SurfaceFlinger, apps and the boot animation: label it
  a same-process HAL library, as the drivers are; The media codecs map
  graphics buffers through minigbm, which reads its option
  (vendor.minigbm.debug): let mediaswcodec and mediaserver read it, as
  minigbm's policy lets the other graphics clients; The composer finds the
  panel's backlight through /sys/class/backlight, whose entries are links:
  label the class directory and let it read them; system_suspend reads the
  keys' wakeup source; installd asks every mounted filesystem for its quotas:
  not the read-only firmware, persist and EFS partitions, which ...

- 2026-12-08 `dfa88fc` **README: The white bars' cause and the charging screen's fix**
  The video codecs need kernel run 85, which resets Venus's bridge as stock
  does.

- 2026-12-08 `df36962` **README: X9's results, and this round's fixes**
  The white bars' cause and the charging screen, touch at boot, the video
  codecs' missing clock controller and the store's listing, the sensors after
  the SLPI's restarts, the vibrator's effects back to X7's, the PC port's
  type, and the kernel run to build with (86).

- 2026-12-08 `990b62e` **gts6lwifi: display: Add the panel's high brightness mode**
  Stock goes on above 360 nits into the panel's high brightness mode, up to
  500 nits, in bright light only. The kernel's panel driver now has it, on
  Samsung's platform levels 256 to 355: rescale the brightness map, the
  default, the dim and doze levels, the thermal limits and the automatic
  brightness curve to 355 levels, add the 8 HBM steps, and stock's ambient
  light points for them (config_autoBrightnessHbmAmbientLux, as LineageOS has
  them), with the HBM transition point at level 255 and 3000 lux.

- 2026-12-14 `34a769e` **sepolicy: Let the off-mode charger find the display**
  The off-mode charger (charger_vendor) draws with minui, which looks for the
  display's DRM device in /dev/dri: X10's charger log has it denied searching
  the directory.

- 2026-12-15 `bb1edb6` **display: Desktop windowing on an external display**
  Android 17's display manager forces a display on USB-C to mirror the tablet
  unless the device supports desktop mode. X12 showed exactly that:
  mMirrorBuiltInDisplaySetting was forced on and the external display could
  not host tasks.
