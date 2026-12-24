# Display

drm_hwcomposer on the kernel's display, with stock's brightness curve over
Samsung's levels (from the second darkest on, 3 nits: drm_hwcomposer doesn't
set the darkest, 2 nits), the high brightness mode in bright light and as a
manual sunlight boost in Settings, Android's colour modes (Natural, Boosted,
Saturated) on Samsung's, and the display's own configuration
(display_port_0.xml). A display over USB-C can be a desktop of its own:
desktop windowing on external displays, with freeform windows. On the tablet's
own display, apps open full screen, and can go into windows, too. With a
display as a desktop, or a keyboard and a touchpad, Android opens them in
windows there.

The tablet draws up to 60 frames per second, Android's default, also in Battery
Saver, where Android's limit is 60, too. When it is critically hot, from 45
degrees at the skin on, the display's configuration limits it to 30.

See also: the kernel tree's bringup-notes/display.md, for the other tree's side, where it has one.

## Changelog

Every commit in this tree that adds or fixes it, oldest first, and what it adds or fixes.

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
  stock's driver does (earlier kernels counted tenths of a nit, which this
  doesn't match). Give the display manager stock's brightness as LineageOS's
  tree for the LTE model has it: each level's nits from stock's framework
  overlay, its default (level 125), dim level (17) and thermal limits (206 and
  140), and its automatic brightness curve, level for level. drm_hwcomposer
  sets level int(255 * brightness), so each level's brightness is the middle
  of its range.

- 2026-12-07 `0014ed5` **sepolicy: Mesa's flags library, the codecs' minigbm option, the backlight class, quotas**
  Upstream Mesa's drivers load libaconfig_storage_read_api_cc from the vendor
  partition into SurfaceFlinger, apps and the boot animation: label it a same-
  process HAL library, as the drivers are; the media codecs map graphics
  buffers through minigbm, which reads its option (vendor.minigbm.debug): let
  mediaswcodec and mediaserver read it; the composer finds the panel's
  backlight through /sys/class/backlight, whose entries are links: label the
  class directory and let it read them; system_suspend reads the keys' wakeup
  source; installd asks every mounted filesystem for its quotas: not the read-
  only firmware, persist and EFS partitions, which have none.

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
  display's DRM device in /dev/dri: it was denied searching the directory.

- 2026-12-15 `bb1edb6` **display: Desktop windowing on an external display**
  Android 17's display manager forces a display on USB-C to mirror the tablet
  unless the device supports desktop mode, and so it did:
  mMirrorBuiltInDisplaySetting was forced on, and the external display could
  not host tasks. The framework overlay now says that desktop mode is
  supported, but not on the tablet's own display, and the device declares
  freeform windows, which the window manager needs before a display may host a
  desktop. Settings, Connected devices, External display then offers the
  display as a desktop of its own, with a taskbar and freeform windows, as
  well as mirroring.

- 2026-12-16 `660578c` **display: Colour modes: Natural, Boosted and Saturated**
  The panel showed the stock calibration's sRGB mode only, with no choice of
  colour modes in Settings.

- 2026-12-16 `b7f09a6` **settings: Sunlight boost and charge limit, in Settings**
  The panel's sunlight boost and the health HAL's charge limit had no switch
  in Settings: Android has none for either.

- 2026-12-20 `b1a9bca` **audio: Play an external display's speakers over DisplayPort**
  A display on the USB-C port played no sound: the audio HAL had no output for
  it, and Android didn't know it was there.

- 2026-12-21 `ea4ac4e` **graphics: Load the MSM display driver as a module**
  For a kernel that sets the display up itself early in the boot, and has the
  MSM driver as a module. Taken back below.

- 2026-12-21 `ad72c54` **graphics: The MSM display driver is card1 again**
  That early setup is gone from the kernel: simpledrm is card0 again until the
  MSM driver, still a module, replaces it.

- 2026-12-22 `f8f79f1` **settings: Keep the pages clear of the title bar**
  The switches for the sunlight boost and the charge limit were behind it.

- 2026-12-22 `af62299` **settings: Start the pages below the title bar**
  The insets a page is given leave room for the status bar only, and the title
  bar lies on top of the page: measure where it ends.

- 2026-12-22 `2198e85` **settings: Material 3 Expressive pages**
  The two pages had the framework's old preference list, next to Settings' own
  Material 3 Expressive ones. Build them of SettingsLib's parts, as Settings
  does its own.

- 2026-12-22 `8540aa1` **graphics: Wait for the display before the charging screen**
  Plugged in while off, the tablet showed the kernel's log and no battery: the
  charger looks for a display once, as it starts, before the module had
  loaded.

- 2026-12-22 `34345b3` **graphics: The MSM display driver is built in again**
  As a module it took the display over later in the boot, and no more cleanly.
  The charging screen finds the display again without waiting.

- 2026-12-23 `c90a10b` **sepolicy: A property type for the user's choices in the settings app**
  Init's read of the sunlight boost's property was denied, and only went
  through as SELinux is permissive.

- 2026-12-24 `11b85f5` **display: Room for the panel's 60.39 Hz in Android's frame rate limits**
  Android's limit of 60, by default and when critically hot, would have halved
  the frame rate.

- 2026-12-24 `1d53d5a` **settings: Keep to the panel's refresh rate**
  Also in Battery Saver, whose limit is fixed.

- 2026-12-24 `fe6417d` **Revert "settings: Keep to the panel's refresh rate"**
  Battery Saver is to draw less: 30 frames per second.

- 2026-12-24 `ec618e0` **display: Leave Android's limit for a critically hot tablet at 60**
  30 frames per second there as well.

- 2026-12-24 `6faae92` **display: Fit the brightness to Android 17 QPR2's drm_hwcomposer**
  It sets level 1 + int(354 * brightness): each level's value is the middle of
  its new range.

- 2026-12-24 `7542071` **boot: Leave the console on until Android draws**
  The new drm_hwcomposer starts seconds earlier, and would turn the panel off as
  it does.

- 2026-12-24 `0a7e055` **Revert "boot: Leave the console on until Android draws"**
  Android's default again: the console until drm_hwcomposer starts, then the boot
  animation. It needs the kernel's fix for the vblank interrupt.

- 2026-12-24 `f726509` **display: Back to Android's own frame rate limit**
  60 frames per second. It needs a kernel with the panel's mode at 60 Hz again.

- 2026-12-24 `ab501c4` **display: 30 frames per second when critically hot**
  In the display's configuration. Android's own limit there, 60, is what the panel
  does anyway.

- 2026-12-24 `f94a78f` **display: Freeform windows on the tablet's own display**
  As on an external one. Apps still open full screen.
