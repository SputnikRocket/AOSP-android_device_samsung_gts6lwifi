# Display

drm_hwcomposer on the kernel's display, with stock's brightness curve over
Samsung's levels, down to the darkest, 2 nits (a patch to drm_hwcomposer), the
high brightness mode in bright light and as a manual sunlight boost in
Settings, Android's colour modes (Natural, Boosted, Saturated) on Samsung's,
and the display's own configuration (display_port_0.xml). A display over USB-C
can be a desktop of its own: desktop windowing on external displays, with
freeform windows. On the tablet's own display, apps open full screen, and can
go into windows, too. With a display as a desktop, or a keyboard and a
touchpad, Android opens them in windows there.

HDR10 and HLG, and wide-gamut content in Display P3. The panel takes no HDR
signal: its link has 8 bits per colour, and stock's HDR modes of the panel's
colour engine leave the gamut as the panel has it, as its Vivid does. Stock
tone-maps before that, in the display controller, and so does this tree: the
kernel offers its lookup tables, and the composer (patched) sets them up for
each window, with SurfaceFlinger's own curves (libtonemap), so that a picture
looks the same whichever of the two draws it. The composer (patched) tells
Android the panel's luminance range, stock's, and switches the panel between
the stock calibration's sRGB and its native gamut, which is Display P3 to
within a few percent. White is the same in both. What this costs, or leaves
open:

- The GPU still draws what the planes can't, as a blurred window, or HDR while
  other windows have the planes with the tables for it.
- The tables have 256 entries and 17 steps for each colour. Compared with
  libtonemap on a PC, greys are off by up to 1.3 of 255 steps, and 99% of
  natural colours by up to 3; very saturated, bright ones by more.
- The panel switches its colour mode with a command of its own, not with a
  frame: saturated colours can be off for a frame then, whites and greys not.
- HDR10+ plays as HDR10: Android's tone mapping makes no use of its dynamic
  metadata, so neither does the composer.
- With the sunlight boost on, and the brightness at its maximum, the interface
  is at the panel's 500 nits already, and HDR gets no brighter than it. The
  panel's driver does the boost, and Android, not knowing of it, would dim the
  interface to 360 nits while HDR is on the screen; a plugin for Android's
  display service ([`display/plugin`](../display/plugin)) has it leave the
  brightness as it is. Not while an app sets the brightness of its window
  itself: the interface still gets darker then.

To test: `dumpsys SurfaceFlinger` lists the HDR types and colour modes, and
`/sys/bus/mipi-dsi/devices/ae94000.dsi.0/screen_mode` reads `auto` while HDR or
wide-gamut content is on the screen, `srgb` otherwise (with Natural or Boosted).
`dumpsys display` lists the plugin, with `mHdrBoostOff=true` at full brightness
with the sunlight boost on.

The conversion in the display controller is new, and to be tested. While an HDR
video plays, `dumpsys SurfaceFlinger` lists its layer as `DEVICE`, not
`CLIENT`. To compare, take `ro.vendor.hwc.drm.convert_layer_colors` out of
device.mk: the GPU does all of it then.

On the tablet, with kernel build 161 (2026-12-27), the HDR types and colour
modes are listed, the panel goes to `auto` for HDR10 and HLG videos and back,
the plugin is loaded, and the brightness and 20 switches off and on are right.
Wide-gamut content, and HDR with the sunlight boost on, are still to be tested.
Of the composer's VTS (`VtsHalGraphicsComposer3_TargetTest`), only
`GraphicsCompositionTest.ClientComposition` failed: the composer offered to
read the screen's picture back, which the display controller can't do while it
drives the panel. A patch has it no longer offer that (to be tested). Android
doesn't need it: the GPU draws screenshots and recordings. When the composer's
client goes away, as after each of these tests, the log has fence timeouts of
500 ms: the composer clears its colour matrix then, for which the kernel
restarts the panel. Switching the screen on and off doesn't do that.

With build 181, the display controller converts the colours, and they are right
on the panel. Two things were not:

- The circles that show touches (Developer options) had a white square around
  them, unless the GPU drew them. Why isn't known. The GPU draws them now, and
  the mouse pointer (a patch to drm_hwcomposer, and
  `vendor.hwc.drm.compose_cursor_with_gpu`; to be tested). To look into it, see
  the kernel tree's notes.
- An HDR10 video was oversaturated on an external monitor with a wide gamut
  (Samsung LS49AG95), and right on the panel. The composer tells Android nothing
  about a monitor's colours, so Android converts everything to sRGB for it, HDR
  as well, and by the code it does so correctly. A monitor that shows sRGB in
  its own wide gamut makes all colours too strong, unless it is set to sRGB in
  its menu. To be confirmed, with a photo or an SDR video on both.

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

- 2026-12-25 `e693433` **graphics: Start the composer when the graphics mapper can be loaded**
  The composer started before the APEXes on /data were mounted, as AOSP has it
  from Android 17 QPR2 on, where it can't load the graphics mapper from the
  vendor partition, and Android never got a display. AOSP means that early
  start for devices that mount all APEXes at once. Start it with the other
  HALs, as before.

- 2026-12-25 `f7fa8b8` **sepolicy: Only what this tablet needs of db845c's policy, and what QPR2 needs**
  db845c's policy had come as a whole, with domains of tools that aren't here
  and permissions that this tablet has no use for. What Android 17 QPR2 needs
  is added: minigbm's new options, the disk's discard limit whatever the
  disk's name, servicemanager's calls back to the HALs that wait for another
  one, and KeyMint's look at the serial number.

- 2026-12-25 `d5f58ce` **boot: Launch level 37, as the vendor partition is Android 17's own**
  With the level of the stock software (Android 9), Android 17 treated the
  vendor partition as an old one: HIDL's service managers came back, the build
  left out checks, and Android turned off 10-bit video formats and stable
  identities for monitors. The vendor partition is Android 17's own, so say
  so. wificond is gone with it: the framework scans for Wi-Fi networks itself.
  A microSD card adopted before has to be formatted again: adopted storage is
  encrypted with dm-default-key now, not dm-crypt. /data's encryption is the
  same.

- 2026-12-25 `af021dd` **settings: Run the tablet's settings app as itself, not as the system user**
  The settings app ran as the system user, for two things: the charging policy
  and three properties. It has a user ID and an SELinux domain of its own now.

- 2026-12-25 `d38f028` **boot: Leave out what Android 17 has as its default**
  With the launch level at 37, more is Android's default, and nothing here has
  to ask for it: device features, properties, and build variables.

- 2026-12-25 `734e8d0` **display: Night Light and Extra dim**
  They were missing from Settings: Android has to be told that the display
  controller applies the colour matrix by itself.

- 2026-12-25 `4fc219d` **settings: Two panes, as on AOSP's large screens**
  The list on the left, the page on the right: AOSP's setup for large screens.

- 2026-12-25 `c3f6037` **settings: Wallpaper & style**
  There was no app for the colours and the lock screen, only for live
  wallpapers.

- 2026-12-25 `03e1d22` **display: Blur the background of windows that ask for it**
  The notification shade, the power menu and others; the GPU draws it.

- 2026-12-25 `c95e0ef` **settings: Several users, and a guest**
  Up to four, and a guest.

- 2026-12-25 `662113d` **settings: Widgets on the lock screen**
  A page of widgets, with a swipe from the lock screen's edge.

- 2026-12-25 `5c6df5f` **display: Light the screen for notifications**
  At 28 nits, for some seconds, and not with the cover closed.

- 2026-12-25 `62e46ef` **graphics: Leave the composition to the display controller again**
  The GPU drew nearly every frame since Android 17 QPR2, which looked right,
  but costs power. A patch to AOSP, upstream's own.

- 2026-12-25 `a204061` **settings: Desktop mode for the tablet's display, in Developer options**
  On the home screen, the launcher's own row of apps takes the taskbar's
  place, unless the display is in desktop mode. Off by default.

- 2026-12-25 `b0420e9` **graphics: Draw the interface with Vulkan**
  The display controller can flip and turn a picture by 180 degrees, but not
  by 90, and the panel is a landscape one.

- 2026-12-26 `ae82c12` **graphics: Patch the composer for a panel with HDR and wide colour**
  drm_hwcomposer only reports HDR and colour modes for displays with an EDID,
  behind a display controller with a colour pipeline.

- 2026-12-26 `e336faa` **display: HDR10 and HLG, and wide colour**
  Android showed wide-gamut content in sRGB, and told apps that the display
  can't show HDR. The composer now switches the panel's colour mode, which
  init did.

- 2026-12-26 `728f14c` **display: Show HDR content brighter than SDR**
  Up to four times, and at most 500 nits; not in Battery Saver, or when warm.

- 2026-12-26 `a999746` **display: Keep the interface's brightness under HDR with the sunlight boost**
  Android dimmed it from 500 to 360 nits, as it doesn't know of the boost.

- 2026-12-27 `d656249` **graphics: Don't offer readback that the display controller can't do**
  The kernel refused the frames that were to be read back, which failed a test
  of the composer's VTS.

- 2026-12-28 `440c92f` **graphics: Tone-map HDR and convert colours in the display controller**
  The GPU drew the whole screen for each frame of an HDR video. A patch to
  AOSP.

- 2026-12-28 `1245bba` **display: Go down to the panel's darkest level, 2 nits**
  The slider ended at 3 nits.

- 2026-12-28 `343f947` **overlay: Offer to turn the screen off with a double tap**
  Settings, System, Gestures.

- 2026-12-29 `0f280cb` **graphics: Build the composer without the library of the tone curves**
  The build stopped at two versions of the composer's interface.

- 2026-12-30 `86d15e4` **graphics: Have the GPU draw the circles that show touches**
  They had a white square around them.
